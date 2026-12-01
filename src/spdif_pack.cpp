#include "spdif_pack.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/mem.h>
}

#include "util.h"

namespace {
const int kIoBufferBytes = 64 * 1024;

// Appends what the muxer writes to the vector pack() points the opaque at (none: dropped). FFmpeg 7 (libavformat
// 61) made the buffer const.
#if LIBAVFORMAT_VERSION_MAJOR >= 61
int write_out(void* opaque, const uint8_t* buf, int size)
#else
int write_out(void* opaque, uint8_t* buf, int size)
#endif
{
	std::vector<uint8_t>* out = *static_cast<std::vector<uint8_t>**>(opaque);
	if (out && size > 0) out->insert(out->end(), buf, buf + size);
	return size;
}
}  // namespace

double SpdifPack::byte_rate(pt_kind kind) {
	const pt_carrier c = pt_carrier_for(kind);
	return double(c.rate) * c.frame_bytes;
}

bool SpdifPack::open(const AVCodecParameters* par, pt_kind kind) {
	close();
	const AVOutputFormat* fmt = av_guess_format("spdif", nullptr, nullptr);
	if (!fmt) {
		dlog("passthrough: this FFmpeg has no spdif muxer");
		return false;
	}
	if (avformat_alloc_output_context2(&oc_, fmt, nullptr, nullptr) < 0 || !oc_) {
		oc_ = nullptr;
		return false;
	}
	AVStream* st = avformat_new_stream(oc_, nullptr);
	if (!st || avcodec_parameters_copy(st->codecpar, par) < 0) {
		close();
		return false;
	}
	st->codecpar->codec_tag = 0;
	st->time_base = AVRational{1, 1000};
	uint8_t* buf = static_cast<uint8_t*>(av_malloc(kIoBufferBytes));
	if (!buf) {
		close();
		return false;
	}
	// The callback's opaque is out_'s address: pack() points it at the caller's vector for each packet.
	io_ = avio_alloc_context(buf, kIoBufferBytes, 1, &out_, nullptr, write_out, nullptr);
	if (!io_) {
		av_free(buf);
		close();
		return false;
	}
	oc_->pb = io_;
	AVDictionary* opts = nullptr;
	// DTS-HD whole (Type IV bursts at 192 kHz), else its core at the stream's rate.
	if (kind == PT_DTSHD) av_dict_set(&opts, "dtshd_rate", "192000", 0);
	int r = avformat_write_header(oc_, &opts);
	av_dict_free(&opts);
	if (r < 0) {
		char err[AV_ERROR_MAX_STRING_SIZE] = {0};
		av_strerror(r, err, sizeof(err));
		dlog("passthrough: the spdif muxer refused %s: %s", avcodec_get_name(par->codec_id), err);
		close();
		return false;
	}
	header_ = true;
	count_ = 0;
	return true;
}

void SpdifPack::close() {
	if (oc_ && header_) {
		out_ = nullptr;  // whatever the trailer flushes is dropped
		av_write_trailer(oc_);
	}
	header_ = false;
	if (io_) {
		av_freep(&io_->buffer);
		avio_context_free(&io_);
	}
	if (oc_) {
		oc_->pb = nullptr;
		avformat_free_context(oc_);
		oc_ = nullptr;
	}
	out_ = nullptr;
}

bool SpdifPack::pack(const AVPacket* pkt, std::vector<uint8_t>& out) {
	if (!oc_ || !header_ || !pkt) return false;
	AVPacket* p = av_packet_clone(pkt);
	if (!p) return false;
	// The muxer only checks that timestamps increase; the player keeps the real ones.
	p->stream_index = 0;
	p->pts = p->dts = count_++;
	p->duration = 0;
	p->pos = -1;
	out_ = &out;
	int r = av_write_frame(oc_, p);
	avio_flush(io_);
	out_ = nullptr;
	av_packet_free(&p);
	return r >= 0;
}
