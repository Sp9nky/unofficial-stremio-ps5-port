// Packs compressed Dolby / DTS packets as IEC 61937 bursts with FFmpeg's spdif muxer: the bytes the console's
// bitstream ports take (16-bit little-endian frames, 2 channels, or 8 for TrueHD's MAT), at the carrier's rate:
//
//   Dolby Digital, DTS            48 kHz x 4 bytes   =   192 000 bytes/s
//   Dolby Digital Plus, DTS-HD   192 kHz x 4 bytes   =   768 000 bytes/s
//   Dolby TrueHD (MAT)           192 kHz x 16 bytes  = 3 072 000 bytes/s
//
// The output runs at exactly that rate (each burst is padded to its repetition period), so a byte count is a time.
// TrueHD comes out in 20 ms MAT bursts of 24 frames, E-AC-3 in bursts of 6 blocks: a packet can give no bytes.
//
// Source: new for this app. VLC-PS5 lets VLC's own tospdif converter do this packing (see its ps5aout.c and
// docs/adr/0001-ps5aout-replaces-amem.md); here FFmpeg's spdif muxer (libavformat/spdifenc.c) does the same job.
//   https://github.com/kevnb/VLC/blob/98da12cce6740b0f483beb101f49cd041493495d/ps5/modules/ps5aout.c
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "passthrough.h"

struct AVCodecParameters;
struct AVFormatContext;
struct AVIOContext;
struct AVPacket;

class SpdifPack {
public:
	SpdifPack() = default;
	SpdifPack(const SpdifPack&) = delete;
	SpdifPack& operator=(const SpdifPack&) = delete;
	~SpdifPack() { close(); }

	// For a stream going out as `kind`. DTS-HD goes out whole for PT_DTSHD, as its DTS core for PT_DTS. False: this
	// FFmpeg has no spdif muxer, or it refused the stream (decode it instead).
	bool open(const AVCodecParameters* par, pt_kind kind);
	void close();
	bool is_open() const { return oc_ != nullptr; }

	// Packs one packet and appends what came out to `out`. False: the muxer refused the packet (it is skipped).
	bool pack(const AVPacket* pkt, std::vector<uint8_t>& out);

	// Bytes per second of output for `kind` (pt_carrier_for(kind).rate * frame_bytes).
	static double byte_rate(pt_kind kind);

private:
	AVFormatContext* oc_ = nullptr;
	AVIOContext* io_ = nullptr;
	std::vector<uint8_t>* out_ = nullptr;
	int64_t count_ = 0;  // packets written: their timestamps (the muxer only needs them increasing)
	bool header_ = false;
};
