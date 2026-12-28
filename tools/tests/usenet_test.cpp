// Host test for src/usenet: every kind of release the mock provider has (mock_nntp_server.py) is opened and read
// through the player's own interface, and the bytes compared with the original. Run with run_usenet_test.sh.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <thread>

extern "C" {
#include <libavformat/avformat.h>
}

#include "debrid.h"
#include "http.h"
#include "tasks.h"
#include "stream_json.hpp"
#include "stream_tests.hpp"
#include "stremio.h"
#include "usenet/nntp.h"
#include "usenet/nzb.h"
#include "usenet/release.h"
#include "usenet/usenet_stream.h"
#include "util.h"

static int g_bad = 0;
static std::string g_web, g_video;
static std::vector<std::string> g_servers;

static void check(bool ok, const std::string& what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	if (!ok) g_bad++;
}

static std::string open_it(const std::string& release, std::string* err, int s = -1, int e = -1) {
	err->clear();
	return UsenetStream::open(g_web + "/" + release + ".nzb", g_servers, s, e, {}, nullptr, err);
}

static void plays(const std::string& release, int s = -1, int e = -1, int holes = 0) {
	std::string err;
	const double t0 = now_seconds();
	const std::string url = open_it(release, &err, s, e);
	if (url.empty()) return check(false, release + ": " + err);
	const double opened = now_seconds() - t0;
	std::atomic<bool> abort{false};
	AVIOContext* pb = UsenetStream::open_avio(url, &abort, &err);
	if (!pb) return check(false, release + ": " + err);
	bool ok = avio_size(pb) == int64_t(g_video.size());
	if (!ok) printf("      size %lld, not %zu\n", (long long)avio_size(pb), g_video.size());
	ok = ok && UsenetStream::of(pb)->peek(4) == g_video.substr(0, 4);
	std::string buf(1 << 20, 0);
	size_t wrong = 0;
	const auto part = [&](int64_t at, int n) {
		avio_seek(pb, at, SEEK_SET);
		const int k = avio_read(pb, reinterpret_cast<uint8_t*>(&buf[0]), n);
		const int want = int(std::min<int64_t>(n, int64_t(g_video.size()) - at));
		if (k != want) {
			printf("      read %d of %d at %lld (%s)\n", k, want, (long long)at, UsenetStream::of(pb)->failure().c_str());
			return false;
		}
		for (int i = 0; i < k; i++) wrong += buf[size_t(i)] != g_video[size_t(at + i)];
		return true;
	};
	std::mt19937 rng(7);
	if (!holes)
		for (int i = 0; ok && i < 60; i++) ok = part(int64_t(rng() % g_video.size()), 1 + int(rng() % 60000));
	for (int64_t at = 0; ok && at < int64_t(g_video.size()); at += int64_t(buf.size())) ok = part(at, int(buf.size()));
	ok = ok && (holes ? wrong > 0 && wrong <= size_t(holes) * 100000 : wrong == 0);
	if (wrong && !holes) printf("      %zu bytes differ\n", wrong);
	UsenetStream::close_avio(&pb);
	char t[80];
	snprintf(t, sizeof t, " (opened in %.2f s, all in %.2f s)", opened, now_seconds() - t0);
	check(ok, release + (e >= 0 ? " episode " + std::to_string(e) : "") + t);
}

static void refuses(const std::string& release, const char* why) {
	std::string err;
	const double t0 = now_seconds();
	const std::string url = open_it(release, &err);
	check(url.empty() && err.find(why) != std::string::npos, release + " -> " + (url.empty() ? err : "opened") + " (" + std::to_string(now_seconds() - t0).substr(0, 4) + " s)");
	UsenetStream::discard(url);
}

// The PS5 refuses threads above some number: here too, when asked.
static std::atomic<int> g_threads_left{1 << 30};
#if !defined(__SANITIZE_THREAD__) && !__has_feature(thread_sanitizer) && !__has_feature(address_sanitizer)
#include <dlfcn.h>
extern "C" int pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*f)(void*), void* arg) noexcept {
	static const auto real = reinterpret_cast<int (*)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*)>(dlsym(RTLD_NEXT, "pthread_create"));
	if (g_threads_left.fetch_sub(1) <= 0) return EAGAIN;
	return real(t, a, f, arg);
}
static const bool g_can_limit = true;
#else
static const bool g_can_limit = false;
#endif

static void tasks() {
	g_tasks.start(2);
	Tasks now;
	now.start_on_demand(12);
	std::atomic<int> at_once{0}, peak{0};
	int done = 0;
	const auto wait = [&](int n) {
		for (const double t = now_seconds(); done < n && now_seconds() - t < 10; std::this_thread::sleep_for(std::chrono::milliseconds(5))) {
			now.drain();
			g_tasks.drain();
		}
		return done == n;
	};
	const auto slow = [&] {
		const int k = ++at_once;
		for (int p = peak; k > p && !peak.compare_exchange_weak(p, k);) {
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		at_once--;
		return 1;
	};
	for (int i = 0; i < 30; i++) now.run<int>(slow, [&](int&) { done++; });
	check(wait(30) && peak == 12, "requests run side by side, up to " + std::to_string(peak.load()));
	now.run<int>([]() -> int { throw std::runtime_error("no"); }, [&](int& v) { done += v == 0; });
	check(wait(31), "one that throws still gets its answer");
	std::this_thread::sleep_for(std::chrono::milliseconds(2500));
	if (g_can_limit) {
		g_threads_left = 0;
		now.run<int>(slow, [&](int&) { done++; });
		check(wait(32), "with no thread left the others do it");
		std::string err;
		const std::string none = open_it("plain", &err);
		check(none.empty() && err.find("no threads left") != std::string::npos, "a stream without a thread says so: " + err);
		g_threads_left = 3;
		const std::string url = open_it("plain", &err);
		g_threads_left = 1 << 30;
		check(!url.empty(), "with 3 threads left it plays with fewer connections " + err);
		UsenetStream::discard(url);
	}
	now.stop();
	g_tasks.stop();
}

static void units() {
	usenet::Server s;
	check(usenet::parse_server("nntps://me%40home:p%40ss%2Fw%3Ard%251@news.example.com:563/100", &s) && s.tls && s.port == 563 && s.user == "me@home" &&
	          s.pass == "p@ss/w:rd%1" && s.host == "news.example.com" && s.connections == 100, "server address");
	check(usenet::parse_server("nntp://h", &s) && !s.tls && s.port == 119 && s.user.empty(), "server address without account");
	check(!usenet::parse_server("nntps://a%0D%0AX:b@h", &s) && !usenet::parse_server("http://h", &s) && !usenet::parse_server("nntp://a/b c@", &s), "bad server addresses");
	using usenet::names_episode;
	check(names_episode("Show.S01E02.1080p.mkv", 1, 2) && names_episode("show s1e2", 1, 2) && names_episode("Show.1x02.avi", 1, 2) &&
	          names_episode("Show.S01E01E02.mkv", 1, 2) && names_episode("Show.S01E01-E03.mkv", 1, 2), "episode names");
	check(!names_episode("Show.S01E20.mkv", 1, 2) && !names_episode("Show.S11E02.mkv", 1, 2) && !names_episode("Show.S01E01-1080p.mkv", 1, 2) &&
	          !names_episode("Film.1920x1080.mkv", 1, 2) && !names_episode("Show.S01.mkv", 1, 2), "other episodes' names");
	usenet::Nzb n;
	check(!usenet::parse_nzb("", &n) && !usenet::parse_nzb("<nzb><file subject='a", &n) && !usenet::parse_nzb("<html>no</html>", &n), "not an NZB");
	check(usenet::parse_nzb("<nzb><file subject='x &quot;a b.mkv&quot; yEnc'><segments><segment number='2' bytes='5'>b@c</segment>"
	                        "<segment number=\"99999999\">z</segment><segment number=\"1\">a b\r\nQUIT</segment></segments></file></nzb>", &n) &&
	          n.files[0].name == "a b.mkv" && n.files[0].segments.size() == 2 && n.files[0].segments[0].id.empty() && n.files[0].segments[1].id == "b@c", "NZB with bad ids");
	const json j = json::parse(R"({"streams":[{"name":"A","nzbUrl":"https://x/y","servers":["nntps://a:b@h/1"],"behaviorHints":{"filename":"f.mkv"}},
		{"name":"B","nzbUrl":"https://x/y"},{"name":"C","nzbUrl":"file:///etc/passwd","servers":["nntp://h"]},{"name":"D","url":"https://v"}]})");
	const auto st = parse_streams(j, "addon");
	debrid::Credentials none, torbox, rd;
	torbox.torbox_key = "k";
	rd.realdebrid_key = "k";
	for (const auto& keys : {none, torbox, rd})
		check(debrid::listed(st[0], keys) && debrid::service_for(st[0], keys, 1, 2) == debrid::Service::none, "a Usenet stream is listed, and not sent to a debrid service");
	const Stream again = stream_from_json(json::parse(stream_to_json(st[0]).dump()));
	check(again.usenet() && again.playable() && again.nzb_url == st[0].nzb_url && again.nzb_servers == st[0].nzb_servers, "Continue Watching keeps it");
	check(st.size() == 2 && st[0].usenet() && st[0].filename == "f.mkv" && !st[1].usenet(), "streams from an addon");
}

static std::string stats() { return http_get(g_web + "/stats").body; }

int main(int argc, char** argv) {
	const int nntp = atoi(argv[1]);
	g_web = std::string("http://127.0.0.1:") + argv[2];
	read_file(argv[3], g_video);
	http_init(argv[4]);
	const std::string group = argc > 5 ? argv[5] : "all";  // files, archives, refused, connections
	const auto runs = [&](const char* g) { return group == "all" || group == g; };
	const std::string account = "me%40home:p%40ss%2Fw%3Ard%251@";
	const std::string main_server = "nntps://" + account + "localhost:" + std::to_string(nntp) + "/100";
	const std::string backup = "nntp://" + account + "127.0.0.1:" + std::to_string(nntp + 1) + "/4";
	g_servers = {main_server};
	if (runs("files")) {
	units();
	tasks();
	for (const char* r : {"plain", "plain-odd", "plain-big", "split", "plain-obfuscated", "damaged"}) plays(r);
	plays("pack", 1, 2);
	plays("holes", -1, -1, 3);
	plays("mixed-up");  // now and then the server sends another article than the one asked for
	plays("misplaced", -1, -1, 2);
	g_servers = {"nntps://" + account + "localhost:" + std::to_string(nntp) + "/4"};
	plays("rar4");  // within the account's limit
	g_servers = {main_server};
	}
	if (runs("archives")) {
	for (const char* r : {"rar4", "rar5", "rar5-vary", "rar-single", "rar-obfuscated", "rar4-obfuscated", "yenc-names"}) plays(r);
	if (http_get(g_web + "/real-rar.nzb").ok()) plays("real-rar");
	for (const char* r : {"locked4", "locked4-long", "locked4-names", "locked4-second", "locked4-in-name"}) plays(r);
	if (http_get(g_web + "/real-p.nzb").ok())
		for (const char* r : {"real-p", "real-hp", "real-p-obfuscated", "real-hp-obfuscated"}) plays(r);
	for (const char* r : {"pack-rar", "pack-rars"}) plays(r, 1, 2);
	}
	if (runs("refused")) {
	refuses("compressed", "compressed");
	refuses("encrypted", "password");
	refuses("encrypted4", "password");
	for (const char* r : {"locked4-wrong", "locked4-names-wrong"}) refuses(r, "does not open it");
	refuses("locked4-names-none", "gave no password");
	if (http_get(g_web + "/real-p.nzb").ok()) {
		for (const char* r : {"real-p-wrong", "real-hp-wrong"}) refuses(r, "does not open it");
		for (const char* r : {"real-p-none", "real-hp-none"}) refuses(r, "gave no password");
	}
	plays("password");  // a password that turns out not to be needed
	refuses("seven", "7z");
	refuses("lost-volume", "missing");
	refuses("lost-end", "missing");
	refuses("damaged-first", "files are damaged");
	refuses("dead", "no longer on Usenet");
	refuses("dead-names", "no longer on Usenet");
	refuses("half", "no longer on Usenet");
	refuses("limit", "Request limit reached");
	refuses("nothing", "HTTP 404");
	{
		using There = UsenetStream::There;
		const auto ask = [](const std::string& r, bool* stop, const std::vector<std::string>& servers = g_servers, int s = -1, int e = -1) {
			std::atomic<bool> cancel{false};
			const double t0 = now_seconds();
			const There t = UsenetStream::exists(g_web + "/" + r + ".nzb", servers, s, e, &cancel, stop);
			printf("      %s: %s in %.2f s\n", r.c_str(), t == There::Yes ? "there" : t == There::No ? "gone" : "unknown", now_seconds() - t0);
			return t;
		};
		bool stop = false;
		check(ask("plain", &stop) == There::Yes && ask("rar5", &stop) == There::Yes && ask("holes", &stop) == There::Yes && ask("real-p", &stop) != There::No, "releases that exist");
		check(ask("pack", &stop, g_servers, 1, 2) == There::Yes, "an episode that exists");
		check(ask("dead", &stop) == There::No && ask("dead-names", &stop) == There::No && ask("half", &stop) == There::No, "releases that are gone");
		check(ask("dead", &stop, {g_servers[0], backup}) == There::Yes, "gone from one provider, on the other");
		check(ask("plain", &stop, {"nntps://me:wrong@localhost:" + std::to_string(nntp)}) == There::Unknown && ask("dead", &stop, {"nntp://127.0.0.1:1"}) == There::Unknown &&
		          ask("nothing", &stop) == There::Unknown && !stop, "no answer is not gone");
		check(ask("limit", &stop) == There::Unknown && stop, "the indexer's limit ends the tests");
		using sx::Tested;
		using V = std::vector<std::size_t>;
		const Tested no = Tested::no, there = Tested::there, gone = Tested::gone, easy = Tested::not_needed, busy = Tested::testing, unknown = Tested::unknown;
		check(sx::tests_to_start({no, no, easy, no, no}, 3) == V{0, 1, 3} && sx::tests_to_start({gone, busy, no, no, no}, 3) == V{2, 3} &&
		          sx::tests_to_start({gone, there, no}, 3).empty() && sx::tests_to_start({no, there, no}, 3) == V{0} && sx::tests_to_start({unknown, gone, no}, 3) == V{2} &&
		          sx::tests_to_start({easy, easy}, 3).empty(), "the best are tested until one is there");
	}
	}
	if (runs("connections")) {
	g_servers = {main_server, backup};
	plays("half");
	plays("dead");
	g_servers = {"nntps://" + account + "localhost:1/5", backup};
	plays("rar5");

	g_servers = {main_server};
	plays("busy");  // the last stream's connections are still counted for 5 s
	const json before = json::parse(stats());
	g_servers = {"nntps://me:wrong@localhost:" + std::to_string(nntp) + "/100"};
	refuses("plain", "user name or password");
	const json after = json::parse(stats());
	check(after["refused"].get<int>() - before["refused"].get<int>() == 1, "a wrong password is tried once");
	g_servers = {"nntps://" + account + "127.0.0.1:" + std::to_string(nntp)};  // the certificate says localhost
	{
		std::string err;
		check(open_it("plain", &err).empty() && err.find("ertificate") != std::string::npos, "an address the certificate is not for: " + err);
	}

	// Leaving while it opens, and while it reads.
	g_servers = {main_server};
	{
		std::atomic<bool> cancel{false};
		std::string err;
		std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); cancel = true; });
		const double t0 = now_seconds();
		const std::string url = UsenetStream::open(g_web + "/rar5.nzb", g_servers, -1, -1, {}, &cancel, &err);
		t.join();
		check(url.empty() && err == "cancelled" && now_seconds() - t0 < 2, "cancelled while opening");
		UsenetStream::discard(url);
	}
	{
		std::string err;
		const std::string url = open_it("rar4", &err);
		std::atomic<bool> abort{false};
		AVIOContext* pb = UsenetStream::open_avio(url, &abort, &err);
		uint8_t b[16];
		avio_read(pb, b, 16);
		abort = true;
		const double t0 = now_seconds();
		UsenetStream::close_avio(&pb);
		check(now_seconds() - t0 < 0.1 && UsenetStream::open_avio(url, &abort, &err) == nullptr, "closed at once, and only played once");
	}
	}
	std::this_thread::sleep_for(std::chrono::seconds(3));
	const json end = json::parse(stats());
	check(end["open"].get<int>() == 0, "no connection left open: " + end.dump());
	printf("%s\n", g_bad ? "FAILED" : "all passed");
	return g_bad ? 1 : 0;
}
