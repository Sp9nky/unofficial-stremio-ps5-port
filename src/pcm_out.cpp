#include "pcm_out.h"

#include <algorithm>
#include <cstring>
#include <time.h>

#include "hdmi_bitstream.h"
#include "util.h"

#ifdef PLATFORM_PS5_NATIVE
extern "C" {
int sceAudioOutInit(void);
int sceAudioOutOpen(int user, int type, int index, unsigned int grain_frames, unsigned int frequency,
                    unsigned int format);
int sceAudioOutOutput(int handle, const void* samples);
int sceAudioOutClose(int handle);
}
#endif

namespace {
const int kGrainFrames = 256;
#ifdef PLATFORM_PS5_NATIVE
const int kAlreadyInitialized = int(0x8026000e);
const int kSystemUser = 0xff;
const int kPortMain = 0;
const unsigned kFormatS16Stereo = 1;
#endif
}  // namespace

std::atomic<bool> AudioPort::player_wants{false};
std::atomic<bool> AudioPort::ui_holds{false};

// The interface may have the port: say we want it, and give it up to 1.5 s to let go.
bool PcmOut::wait_for_port() {
	AudioPort::player_wants = true;
	for (int i = 0; i < 300 && AudioPort::ui_holds.load(); ++i) {
		timespec ts{0, 5 * 1000 * 1000};
		nanosleep(&ts, nullptr);
	}
	return true;
}

bool PcmOut::start_thread() {
	{
		std::lock_guard<std::mutex> lock(m_);
		ring_.clear();
		head_ = 0;
	}
	stop_ = false;
	paused_ = true;
	// Never name the thread: pthread_setname_np hangs on the console.
	if (pthread_create(&thread_, nullptr, &PcmOut::thread_main, this) != 0) {
		dlog("audio: can't start the output thread");
		return false;
	}
	open_ = true;
	return true;
}

bool PcmOut::open() {
	if (open_) return true;
	wait_for_port();
	// PCM is muted while HDMI carries a bitstream (a passthrough file before this one): normal output first.
	if (hdmi_bitstream_on()) {
		dlog("audio: back to normal output from %s", pt_kind_name(hdmi_bitstream_kind()));
		if (!hdmi_bitstream_reset()) dlog("audio: passthrough still writing: PCM may be muted");
	}
	kind_ = PT_NONE;
	bytes_per_sec_ = double(kRate * kBytesPerFrame);
	grain_bytes_ = size_t(kGrainFrames) * kBytesPerFrame;
#ifdef PLATFORM_PS5_NATIVE
	int init = sceAudioOutInit();
	if (init != 0 && init != kAlreadyInitialized) {
		dlog("audio: sceAudioOutInit 0x%08x", unsigned(init));
		AudioPort::player_wants = false;
		return false;
	}
	handle_ = sceAudioOutOpen(kSystemUser, kPortMain, 0, kGrainFrames, kRate, kFormatS16Stereo);
	if (handle_ < 0) {
		dlog("audio: sceAudioOutOpen 0x%08x", unsigned(handle_));
		handle_ = -1;
		AudioPort::player_wants = false;
		return false;
	}
#endif
	if (!start_thread()) {
#ifdef PLATFORM_PS5_NATIVE
		sceAudioOutClose(handle_);
#endif
		handle_ = -1;
		AudioPort::player_wants = false;
		return false;
	}
	return true;
}

bool PcmOut::open_bitstream(pt_kind kind) {
	if (open_) return kind_ == kind;
	if (kind < 0 || kind >= PT_KINDS) return false;
	wait_for_port();
	if (!hdmi_bitstream_start(kind)) {
		dlog("audio: the console refused passthrough %s", pt_kind_name(kind));
		AudioPort::player_wants = false;
		return false;
	}
	kind_ = kind;
	bytes_per_sec_ = double(pt_carrier_for(kind).rate) * pt_carrier_for(kind).frame_bytes;
	grain_bytes_ = pt_grain_bytes(kind);
	if (!start_thread()) {
		hdmi_bitstream_stop();
		kind_ = PT_NONE;
		AudioPort::player_wants = false;
		return false;
	}
	dlog("audio: passthrough %s, %.0f bytes/s", pt_kind_name(kind), bytes_per_sec_.load());
	return true;
}

void PcmOut::close() {
	if (!open_) return;
	stop_ = true;
	pthread_join(thread_, nullptr);
	if (kind_ != PT_NONE) {
		// The HDMI mode stays for the next file (sticky): only PCM or quitting switches it back.
		hdmi_bitstream_stop();
	} else {
#ifdef PLATFORM_PS5_NATIVE
		if (handle_ >= 0) sceAudioOutClose(handle_);
#endif
	}
	handle_ = -1;
	open_ = false;
	kind_ = PT_NONE;
	AudioPort::player_wants = false;  // the interface may have the port back
}

void PcmOut::queue(const void* data, size_t bytes) {
	std::lock_guard<std::mutex> lock(m_);
	// Drop what was played now and then, so the vector does not grow for ever.
	if (head_ > (1u << 20) && head_ * 2 > ring_.size()) {
		ring_.erase(ring_.begin(), ring_.begin() + long(head_));
		head_ = 0;
	}
	const uint8_t* p = static_cast<const uint8_t*>(data);
	ring_.insert(ring_.end(), p, p + bytes);
}

size_t PcmOut::queued_bytes() const {
	std::lock_guard<std::mutex> lock(m_);
	return ring_.size() - head_;
}

void PcmOut::clear() {
	std::lock_guard<std::mutex> lock(m_);
	ring_.clear();
	head_ = 0;
}

void* PcmOut::thread_main(void* self) {
	static_cast<PcmOut*>(self)->run();
	return nullptr;
}

void PcmOut::run() {
	const bool bitstream = kind_ != PT_NONE;
	const size_t grain_bytes = grain_bytes_;
	std::vector<uint8_t> grain(grain_bytes);
	const double grain_seconds = double(grain_bytes) / bytes_per_sec_;
	while (!stop_) {
		size_t got = 0;
		if (!paused_) {
			std::lock_guard<std::mutex> lock(m_);
			got = std::min(grain_bytes, ring_.size() - head_);
			if (got) {
				std::memcpy(grain.data(), ring_.data() + head_, got);
				head_ += got;
				if (head_ == ring_.size()) {
					ring_.clear();
					head_ = 0;
				}
			}
		}
		if (bitstream && got == 0) {
			// Nothing due (paused, buffering, between bursts): null data keeps the receiver locked on.
			pt_null_grain(grain.data(), grain_bytes);
		} else if (got < grain_bytes) {
			// PCM silence, or zeros after the last bursts, which IEC 61937 allows.
			std::memset(grain.data() + got, 0, grain_bytes - got);
		}
#ifdef PLATFORM_PS5_NATIVE
		if (bitstream) {
			hdmi_bitstream_output(grain.data());
		} else if (sceAudioOutOutput(handle_, grain.data()) < 0) {
			struct timespec ts = {0, 5000000};
			nanosleep(&ts, nullptr);
		}
#else
		struct timespec ts = {0, long(1e9 * grain_seconds)};
		nanosleep(&ts, nullptr);
#endif
	}
#ifdef PLATFORM_PS5_NATIVE
	if (!bitstream) sceAudioOutOutput(handle_, nullptr);  // the queued grain plays out
#endif
	(void)grain_seconds;
}
