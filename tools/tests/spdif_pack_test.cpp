// Offline test of src/spdif_pack.cpp: packs a file's audio packets the way the player does and checks the output
// against FFmpeg's own spdif muxer (`ffmpeg -c copy -f spdif`), byte for byte, and its byte rate against the
// console port's (src/passthrough.c). tools/tests/run_spdif_pack_test.sh makes the sample files and runs it.
//
//   spdif_pack_test <input> <ac3|eac3|dts|dtshd|truehd> <reference.spdif> <seconds>
extern "C" {
#include <libavformat/avformat.h>
}

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "spdif_pack.h"

void dlog(const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

int main(int argc, char** argv) {
	if (argc != 5) {
		fprintf(stderr, "usage: %s <input> <kind> <reference.spdif> <seconds>\n", argv[0]);
		return 2;
	}
	const std::string k = argv[2];
	const pt_kind kind = k == "ac3" ? PT_AC3 : k == "eac3" ? PT_EAC3 : k == "dts" ? PT_DTS : k == "dtshd" ? PT_DTSHD
	                     : k == "truehd" ? PT_TRUEHD : PT_NONE;
	AVFormatContext* in = nullptr;
	if (kind == PT_NONE || avformat_open_input(&in, argv[1], nullptr, nullptr) < 0 ||
	    avformat_find_stream_info(in, nullptr) < 0) {
		fprintf(stderr, "can't open %s\n", argv[1]);
		return 2;
	}
	const int as = av_find_best_stream(in, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
	SpdifPack pack;
	if (as < 0 || !pack.open(in->streams[as]->codecpar, kind)) {
		fprintf(stderr, "FAIL: can't open the packer\n");
		return 1;
	}
	std::vector<uint8_t> out, chunk;
	AVPacket* pkt = av_packet_alloc();
	int refused = 0;
	while (av_read_frame(in, pkt) >= 0) {
		if (pkt->stream_index == as) {
			chunk.clear();
			if (!pack.pack(pkt, chunk)) refused++;
			out.insert(out.end(), chunk.begin(), chunk.end());
		}
		av_packet_unref(pkt);
	}
	av_packet_free(&pkt);
	pack.close();
	avformat_close_input(&in);

	std::vector<uint8_t> ref;
	if (FILE* f = fopen(argv[3], "rb")) {
		uint8_t buf[65536];
		size_t n;
		while ((n = fread(buf, 1, sizeof(buf), f)) > 0) ref.insert(ref.end(), buf, buf + n);
		fclose(f);
	}
	int failures = 0;
	if (refused) {
		fprintf(stderr, "FAIL %s: %d packets refused\n", argv[2], refused);
		failures++;
	}
	// The muxer's trailer may flush a last partial burst that the player never sends: compare what both have.
	const size_t common = std::min(out.size(), ref.size());
	if (ref.empty() || out.size() + 65536 < ref.size() || memcmp(out.data(), ref.data(), common) != 0) {
		fprintf(stderr, "FAIL %s: %zu bytes, reference %zu, differ\n", argv[2], out.size(), ref.size());
		failures++;
	}
	const double rate = double(out.size()) / atof(argv[4]);
	const double want = SpdifPack::byte_rate(kind);
	if (std::fabs(rate / want - 1) > 0.02) {
		fprintf(stderr, "FAIL %s: %.0f bytes/s, the port takes %.0f\n", argv[2], rate, want);
		failures++;
	}
	if (out.size() < 4 || out[0] != 0x72 || out[1] != 0xF8 || out[2] != 0x1F || out[3] != 0x4E) {
		fprintf(stderr, "FAIL %s: no little-endian IEC 61937 preamble first\n", argv[2]);
		failures++;
	}
	printf("%s %s: %zu bytes, %.0f bytes/s (port %.0f), %s\n", failures ? "FAIL" : "ok", argv[2], out.size(), rate,
	       want, common == ref.size() && out.size() == ref.size() ? "identical to ffmpeg's" : "matches ffmpeg's");
	return failures ? 1 : 0;
}
