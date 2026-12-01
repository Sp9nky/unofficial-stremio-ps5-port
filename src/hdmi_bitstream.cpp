// HDMI passthrough, the console side (see hdmi_bitstream.h).
//
// Source: ported from VLC-PS5's platform_ps5.c (the "passthrough" section: bs_close_locked, bs_open_locked,
// plat_bitstream_*), C to C++ with this app's dlog:
//   https://github.com/kevnb/VLC/blob/98da12cce6740b0f483beb101f49cd041493495d/src/platform_ps5.c
// Console calls and sequence: https://github.com/sainsaji/PS5-Audio-Passthrough-Research
#include "hdmi_bitstream.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <time.h>
#include <unistd.h>

#include "util.h"

#ifdef PLATFORM_PS5_NATIVE
extern "C" {
int sceAudioOutInit(void);
int sceAudioOutOutput(int handle, const void* samples);
// Not in the SDK headers, but the payload SDK's libSceAudioOut stub exports them (sce_stubs/libSceAudioOut.c), so
// they link as ordinary imports: a sandboxed app can't look them up with sceKernelDlsym. NIDs and order:
// PS5-Audio-Passthrough-Research.
int sceAudioOutExOpen(int32_t user_id, int32_t mode);                                                   // 6X6dp+07h4U
int sceAudioOutExClose(int32_t handle);                                                                 // 0TfjSulCV2A
int sceAudioOutExConfigureOutput(int32_t zero, uint32_t flags, int32_t mode, int32_t target, uint64_t opt);  // VcE+gXSwFXI
int sceAudioOutSysOpen(int32_t user_id, int32_t mode);                                                  // MGkAS4ncQ90
int sceAudioOutSysClose(int32_t handle);                                                                // pKY2S4K-6Mg
int sceAudioOutSysConfigureOutput(int32_t type, uint32_t flags, int32_t mode, int32_t target, uint64_t opt);  // ktdp5iauPQc
int sceAudioOutSysGetHdmiMonitorInfo(int32_t type, void* out, uint32_t size);                           // Tf9-yOJwF-A
}
#endif

namespace {

std::mutex bs_lock;
pt_kind bs_kind = PT_NONE;  // the HDMI mode now
bool bs_writing = false;  // between hdmi_bitstream_start and _stop
double bs_stopped_at = -1;  // now_seconds() when the last writer stopped

#ifdef PLATFORM_PS5_NATIVE
int bs_port = -1;
int64_t bs_reset_ms = -100000;

// Sony's sequence (citroncore, the Blu-ray player): open the port first, then switch HDMI with target 1; to undo,
// drain, close, then mode 0xFF. Receivers need time to follow a change (they got stuck on the previous format when
// changes came back to back), hence the null data after a switch and the gaps around a reset.
const int kTargetHdmi = 1;
const int kLeadInMs = 400;      // null data after a switch, before the first burst
const int kAfterCloseMs = 250;  // port closed, then the reset
const int kAfterResetMs = 400;  // reset, then PCM again
const int kBeforeOpenMs = 1000;  // at least this long since the last reset
const int kAlreadyInitialized = int(0x8026000e);

int64_t now_ms() {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return int64_t(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

void sleep_ms(int64_t ms) {
	if (ms > 0) usleep(useconds_t(ms * 1000));
}

// With bs_lock held.
void close_locked() {
	if (bs_kind == PT_NONE) return;
	const pt_carrier c = pt_carrier_for(bs_kind);
	if (bs_port >= 0) {
		sceAudioOutOutput(bs_port, nullptr);  // the last grain
		int rc = c.sys_api ? sceAudioOutSysClose(bs_port) : sceAudioOutExClose(bs_port);
		dlog("passthrough: close 0x%08x", unsigned(rc));
		sleep_ms(kAfterCloseMs);
	}
	// The Ex reset also ends a Sys (TrueHD) mode: both configure calls end in the same internal routine
	// (FINDINGS.md section 3).
	int rc = sceAudioOutExConfigureOutput(0, 0, 0xFF, 0xFF, 0);
	dlog("passthrough: %s off, normal output 0x%08x", pt_kind_name(bs_kind), unsigned(rc));
	bs_port = -1;
	bs_kind = PT_NONE;
	bs_reset_ms = now_ms();
	sleep_ms(kAfterResetMs);
}

// With bs_lock held; bs_kind is PT_NONE.
bool open_locked(pt_kind kind) {
	const pt_carrier c = pt_carrier_for(kind);
	sleep_ms(kBeforeOpenMs - (now_ms() - bs_reset_ms));
	int port = c.sys_api ? sceAudioOutSysOpen(0xFF, c.mode) : sceAudioOutExOpen(0xFF, c.mode);
	if (port < 0) {
		dlog("passthrough: %sOpen(%d) 0x%08x", c.sys_api ? "Sys" : "Ex", c.mode, unsigned(port));
		return false;
	}
	// SysConfigureOutput's first argument is the output type (1, HDMI); ExConfigureOutput's must be 0.
	int rc = c.sys_api ? sceAudioOutSysConfigureOutput(1, 0, c.mode, kTargetHdmi, 0)
	                   : sceAudioOutExConfigureOutput(0, 0, c.mode, kTargetHdmi, 0);
	dlog("passthrough: %s on mode %d, port 0x%08x, configure 0x%08x", pt_kind_name(kind), c.mode, unsigned(port),
	     unsigned(rc));
	if (rc < 0) {
		if (c.sys_api)
			sceAudioOutSysClose(port);
		else
			sceAudioOutExClose(port);
		// The switch may have half happened: back to normal for sure.
		sceAudioOutExConfigureOutput(0, 0, 0xFF, 0xFF, 0);
		bs_reset_ms = now_ms();
		return false;
	}
	bs_port = port;
	bs_kind = kind;
	// Null data while the receiver follows the switch.
	const size_t bytes = pt_grain_bytes(kind);
	if (uint8_t* grain = static_cast<uint8_t*>(malloc(bytes))) {
		pt_null_grain(grain, bytes);
		const unsigned grains = unsigned(kLeadInMs) * c.rate / 1000 / c.grain_frames;
		for (unsigned i = 0; i < grains; i++) sceAudioOutOutput(port, grain);
		free(grain);
	}
	return true;
}
#endif

}  // namespace

bool hdmi_bitstream_sink(pt_sink* sink) {
	memset(sink, 0, sizeof(*sink));
#ifdef PLATFORM_PS5_NATIVE
	int init = sceAudioOutInit();
	if (init != 0 && init != kAlreadyInitialized) dlog("passthrough: sceAudioOutInit 0x%08x", unsigned(init));
	static uint8_t info[PT_MONITOR_INFO_SIZE];
	memset(info, 0, sizeof(info));
	int rc = sceAudioOutSysGetHdmiMonitorInfo(1 /* HDMI */, info, sizeof(info));
	if (rc < 0) {
		dlog("passthrough: monitor info 0x%08x", unsigned(rc));
		return false;
	}
	pt_sink_parse(info, sizeof(info), sink);
	char name[14] = {0};
	memcpy(name, info + PT_INFO_NAME_AT, 13);
	for (char* c = name; *c; c++)
		if (*c < 0x20 || *c > 0x7E) *c = 0;
	std::string list;
	for (int i = 0; i < sink->count; i++)
		list += " " + std::to_string(sink->coding[i]) + "/" + std::to_string(sink->channels[i]) + "ch";
	dlog("passthrough: sink \"%s\" lists%s", name, list.c_str());
	return true;
#else
	return false;
#endif
}

bool hdmi_bitstream_start(pt_kind kind) {
	if (kind < 0 || kind >= PT_KINDS) return false;
#ifdef PLATFORM_PS5_NATIVE
	std::lock_guard<std::mutex> lock(bs_lock);
	bool ok = true;
	const pt_step step = pt_plan(bs_kind, kind);
	if (step == PT_SWITCH) close_locked();
	if (step == PT_SWITCH || step == PT_OPEN) ok = open_locked(kind);
	if (step == PT_STAY) dlog("passthrough: %s still on", pt_kind_name(kind));
	bs_writing = ok;
	return ok;
#else
	return false;
#endif
}

void hdmi_bitstream_output(const void* grain) {
#ifdef PLATFORM_PS5_NATIVE
	// No lock: only the writer outputs, and reset is refused while it runs.
	if (bs_port >= 0) sceAudioOutOutput(bs_port, grain);
#else
	(void)grain;
#endif
}

void hdmi_bitstream_stop() {
	std::lock_guard<std::mutex> lock(bs_lock);
	if (bs_writing) bs_stopped_at = now_seconds();
	bs_writing = false;
}

bool hdmi_bitstream_reset() {
	std::lock_guard<std::mutex> lock(bs_lock);
	if (bs_writing) return false;
#ifdef PLATFORM_PS5_NATIVE
	close_locked();
#endif
	return true;
}

bool hdmi_bitstream_on() {
	std::lock_guard<std::mutex> lock(bs_lock);
	return bs_kind != PT_NONE;
}

pt_kind hdmi_bitstream_kind() {
	std::lock_guard<std::mutex> lock(bs_lock);
	return bs_kind;
}

double hdmi_bitstream_idle_seconds() {
	std::lock_guard<std::mutex> lock(bs_lock);
	if (bs_writing) return 0;
	if (bs_stopped_at < 0) return 1e9;
	return now_seconds() - bs_stopped_at;
}
