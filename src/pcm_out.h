// Sound out: 48 kHz stereo 16-bit samples handed over as they are decoded.
//
// On the console it is sceAudioOut, one 256-frame grain at a time from a thread
// of its own (the call blocks for each grain, which paces the thread). Elsewhere
// a thread takes the samples at the same speed and drops them, so the player's
// clock, which is the audio queue, runs the same.
//
// Passthrough (open_bitstream): the queue holds IEC 61937 bursts instead (src/spdif_pack.h) and they go to the
// console's bitstream port for the audio system to decode (src/hdmi_bitstream.h). Same queue, same clock:
// only the grain size, the byte rate and what plays while nothing is queued (null data, which keeps the receiver
// locked on) differ.
//
// Source: the bitstream writer follows VLC-PS5's ps5aout.c Writer() (null data while nothing is due, zeros after
// the last bursts of a grain, the HDMI mode left on at close):
//   https://github.com/kevnb/VLC/blob/98da12cce6740b0f483beb101f49cd041493495d/ps5/modules/ps5aout.c
#pragma once

#include "passthrough.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <pthread.h>
#include <vector>

// The console gives the app one audio port at a time. The interface sounds (gl/ui_sound.cpp) hold it
// while no video plays; the player says it wants it, and they let go.
struct AudioPort {
	static std::atomic<bool> player_wants;
	static std::atomic<bool> ui_holds;
};

class PcmOut {
public:
	static const int kRate = 48000;
	static const int kBytesPerFrame = 4;  // two channels of s16

	PcmOut() = default;
	PcmOut(const PcmOut&) = delete;
	PcmOut& operator=(const PcmOut&) = delete;
	~PcmOut() { close(); }

	// Normal PCM output. A bitstream mode left on by the previous file (sticky) is switched off first, or the PCM
	// would be muted.
	bool open();
	// Passthrough for `kind`. False if the console refused it (open() then, to decode instead).
	bool open_bitstream(pt_kind kind);
	void close();
	bool is_open() const { return open_; }
	// PT_NONE: PCM.
	pt_kind kind() const { return kind_; }
	// What one second of output is in queued bytes.
	double bytes_per_sec() const { return bytes_per_sec_; }

	// Appends samples; the queue grows as needed (the caller keeps it short).
	void queue(const void* data, size_t bytes);
	size_t queued_bytes() const;
	// Paused: silence goes out and the queue stays where it is.
	void pause(bool p) { paused_ = p; }
	void clear();

private:
	static void* thread_main(void* self);
	void run();

	bool start_thread();
	bool wait_for_port();

	std::atomic<bool> open_{false};
	std::atomic<pt_kind> kind_{PT_NONE};
	std::atomic<double> bytes_per_sec_{double(kRate * kBytesPerFrame)};
	size_t grain_bytes_ = 256 * kBytesPerFrame;
	int handle_ = -1;
	pthread_t thread_{};
	std::atomic<bool> stop_{false};
	std::atomic<bool> paused_{true};
	mutable std::mutex m_;
	std::vector<uint8_t> ring_;  // what is queued, oldest first
	size_t head_ = 0;            // bytes of ring_ already played
};
