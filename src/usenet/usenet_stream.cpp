#include "usenet_stream.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
}

#include <deque>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>

#include "../http.h"
#include "../util.h"
#include "../small_thread.h"
#include "release.h"

namespace {

std::mutex g_m;
std::map<std::string, std::shared_ptr<usenet::Release>> g_open;  // by address, until played or discarded
int g_serial = 0;

int read_cb(void* opaque, uint8_t* buf, int n) { return static_cast<UsenetStream*>(opaque)->read(buf, n); }
int64_t seek_cb(void* opaque, int64_t offset, int whence) {
	return static_cast<UsenetStream*>(opaque)->seek(offset, whence);
}

std::shared_ptr<usenet::Release> take(const std::string& url) {
	std::lock_guard<std::mutex> lock(g_m);
	const auto it = g_open.find(url);
	if (it == g_open.end()) return nullptr;
	auto r = it->second;
	g_open.erase(it);
	return r;
}

// Ending the connections can take a second (one that is being set up): not on the thread that closes the player.
void let_go(std::shared_ptr<usenet::Release> r) {
	if (!r) return;
	r->stop();
	try {
		SmallThread([r]() mutable { r.reset(); }).detach();
	} catch (const std::system_error&) {
		// No thread to be had: it ends here, a little slower.
	}
}

// The NZBs of the last few releases tested: playing one does not ask the indexer again, which counts downloads.
std::mutex g_nzb_m;
std::deque<std::pair<std::string, std::string>> g_nzbs;

bool fetch_nzb(const std::string& nzb_url, const std::atomic<bool>* cancel, std::string* nzb, std::string* error) {
	{
		std::lock_guard<std::mutex> lock(g_nzb_m);
		for (const auto& k : g_nzbs)
			if (k.first == nzb_url) {
				*nzb = k.second;
				return true;
			}
	}
	// The address has the indexer's key in it, so it is never logged.
	HttpRequest q;
	q.url = nzb_url;
	q.timeout_s = 60;
	q.cancel = cancel;
	const HttpResponse h = http_request(q);
	if (cancel && *cancel) {
		*error = "cancelled";
		return false;
	}
	if (!h.ok()) {
		dlog("usenet: the NZB: HTTP %ld", h.status);
		*error = h.status == 0    ? "the indexer could not be reached"
		         : h.status == 429 ? "the indexer's download limit is reached"
		                           : "the indexer refused the NZB (HTTP " + std::to_string(h.status) + ")";
		return false;
	}
	if (h.body.find("<nzb") == std::string::npos && h.body.find("<error") != std::string::npos) {
		// Newznab: <error code="500" description="Request limit reached"/>
		const size_t d = h.body.find("description=\"");
		const size_t e = d == std::string::npos ? d : h.body.find('"', d + 13);
		*error = "the indexer says: " + (e == std::string::npos ? std::string("error") : h.body.substr(d + 13, std::min<size_t>(e - d - 13, 120)));
		return false;
	}
	*nzb = h.body;
	std::lock_guard<std::mutex> lock(g_nzb_m);
	g_nzbs.emplace_back(nzb_url, h.body);
	size_t held = 0;
	for (const auto& k : g_nzbs) held += k.second.size();
	while (g_nzbs.size() > 1 && (g_nzbs.size() > 6 || held > (48u << 20))) {
		held -= g_nzbs.front().second.size();
		g_nzbs.pop_front();
	}
	return true;
}

}  // namespace

std::string UsenetStream::open(const std::string& nzb_url, const std::vector<std::string>& servers, int season, int episode,
                               const std::vector<std::string>& must_include, const std::atomic<bool>* cancel, std::string* error) {
	usenet::Request rq;
	for (const std::string& s : servers) {
		usenet::Server v;
		if (usenet::parse_server(s, &v)) rq.servers.push_back(v);
	}
	if (rq.servers.empty()) {
		*error = "the addon gave no Usenet server";
		return "";
	}
	rq.season = season;
	rq.episode = episode;
	rq.must_include = must_include;
	std::string nzb;
	if (!fetch_nzb(nzb_url, cancel, &nzb, error)) return "";
	auto r = std::make_shared<usenet::Release>();
	if (!r->open(nzb, rq, cancel, error)) {
		dlog("usenet: %s", error->c_str());
		let_go(r);
		return "";
	}
	std::lock_guard<std::mutex> lock(g_m);
	const std::string url = "usenet://" + std::to_string(++g_serial);
	g_open[url] = r;
	return url;
}

UsenetStream::There UsenetStream::exists(const std::string& nzb_url, const std::vector<std::string>& servers, int season, int episode,
                                         const std::atomic<bool>* cancel, bool* stop) {
	usenet::Request rq;
	for (const std::string& s : servers) {
		usenet::Server v;
		if (usenet::parse_server(s, &v)) rq.servers.push_back(v);
	}
	rq.season = season;
	rq.episode = episode;
	std::string nzb, error;
	if (rq.servers.empty()) return There::Unknown;
	if (!fetch_nzb(nzb_url, cancel, &nzb, &error)) {
		*stop = error.find("limit") != std::string::npos;
		if (error != "cancelled") dlog("usenet: testing: %s", error.c_str());
		return There::Unknown;
	}
	const usenet::Exists e = usenet::exists(nzb, rq, cancel);
	return e == usenet::Exists::Yes ? There::Yes : e == usenet::Exists::No ? There::No : There::Unknown;
}

void UsenetStream::discard(const std::string& url) {
	if (is_url(url)) let_go(take(url));
}

int UsenetStream::read(uint8_t* buf, int n) {
	const int k = r_->read(pos_, buf, n, abort_);
	if (k > 0) {
		pos_ += k;
		return k;
	}
	if (k == 0) return AVERROR_EOF;
	return abort_ && abort_->load() ? AVERROR_EXIT : AVERROR(EIO);
}

int64_t UsenetStream::seek(int64_t offset, int whence) {
	if (whence & AVSEEK_SIZE) return size_;
	whence &= ~AVSEEK_FORCE;
	int64_t target;
	if (whence == SEEK_SET) target = offset;
	else if (whence == SEEK_CUR) target = pos_ + offset;
	else if (whence == SEEK_END) target = size_ + offset;
	else return AVERROR(EINVAL);
	if (target < 0) return AVERROR(EINVAL);
	pos_ = target;
	return target;
}

std::string UsenetStream::peek(size_t n) {
	std::string out(n, '\0');
	size_t got = 0;
	while (got < n) {
		const int k = r_->read(pos_ + int64_t(got), reinterpret_cast<uint8_t*>(&out[got]), int(n - got), abort_);
		if (k <= 0) break;
		got += size_t(k);
	}
	out.resize(got);
	return out;
}

std::string UsenetStream::failure() const { return r_->failure(); }

AVIOContext* UsenetStream::open_avio(const std::string& url, const std::atomic<bool>* abort, std::string* error) {
	auto r = take(url);
	if (!r) {
		if (error) *error = "this Usenet stream is closed";
		return nullptr;
	}
	auto* us = new UsenetStream();
	us->r_ = r;
	us->size_ = r->size();
	us->abort_ = abort;
	const int kBufSize = 256 * 1024;
	auto* buf = static_cast<uint8_t*>(av_malloc(kBufSize));
	AVIOContext* pb = buf ? avio_alloc_context(buf, kBufSize, 0, us, read_cb, nullptr, seek_cb) : nullptr;
	if (!pb) {
		av_free(buf);
		delete us;
		let_go(r);
		if (error) *error = "out of memory";
		return nullptr;
	}
	pb->seekable = AVIO_SEEKABLE_NORMAL;
	return pb;
}

bool UsenetStream::is_ours(AVIOContext* pb) { return pb && pb->read_packet == read_cb; }

UsenetStream* UsenetStream::of(AVIOContext* pb) { return is_ours(pb) ? static_cast<UsenetStream*>(pb->opaque) : nullptr; }

void UsenetStream::close_avio(AVIOContext** pb) {
	if (!pb || !*pb) return;
	if (auto* us = of(*pb)) {
		let_go(std::move(us->r_));
		delete us;
	}
	av_freep(&(*pb)->buffer);
	avio_context_free(pb);
}
