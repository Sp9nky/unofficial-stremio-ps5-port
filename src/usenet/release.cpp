#include "release.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <regex>
#include <system_error>

#include "../util.h"

namespace usenet {
namespace {

// Memory, not the console's storage: reading a cache back from storage starved the player (see netstream.cpp).
const int64_t kAhead = 192ll << 20;  // downloaded ahead of the reader: 25 s of a 60 Mbit/s remux
const int64_t kCache = 256ll << 20;  // with what is behind it, for short steps back
// Of one provider, whatever the account allows. Each is a thread, and the console only allows so many: these are as
// many as netstream.cpp has, so that with the player's own the total is one that is known to work.
const int kMaxConnections = 7;
const int kMaxBackup = 2;
const int kMaxHoles = 8;             // articles nobody has that are played over as zeros, before giving up
const double kOtherEvery = 10;   // seconds between later requests for an article the server mixes up
const int kBadTries = 3;             // a damaged article is asked for again this many times
const double kSpeedLogEvery = 30;

enum class Kind { Video, Rar, Split, SevenZip, Junk, Unknown };

bool digits(const std::string& s) {
	return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return isdigit(c); });
}

bool video_ext(const std::string& e) {
	static const std::set<std::string> k = {"mkv", "mp4", "m4v", "avi", "ts", "m2ts", "mov", "wmv", "mpg", "mpeg", "webm", "vob", "flv"};
	return k.count(e) > 0;
}

Kind classify(const std::string& name, std::string* base, int* volume) {
	const std::string n = lower(name);
	*base = n;
	*volume = 0;
	const size_t dot = n.rfind('.');
	if (dot == std::string::npos) return Kind::Unknown;
	const std::string ext = n.substr(dot + 1), stem = n.substr(0, dot);
	if (video_ext(ext)) return Kind::Video;
	if (ext == "rar") {
		*base = stem;
		const size_t p = stem.rfind(".part");
		if (p != std::string::npos && digits(stem.substr(p + 5))) {
			*base = stem.substr(0, p);
			*volume = std::max(0, atoi(stem.c_str() + p + 5) - 1);
		}
		return Kind::Rar;
	}
	// name.r00, name.r01 ... name.r99, name.s00: the volumes after name.rar
	if (ext.size() == 3 && ext[0] >= 'r' && ext[0] <= 'z' && digits(ext.substr(1))) {
		*base = stem;
		*volume = (ext[0] - 'r') * 100 + atoi(ext.c_str() + 1) + 1;
		return Kind::Rar;
	}
	if (ext == "7z") return Kind::SevenZip;
	if (ext.size() == 3 && digits(ext)) {
		*base = stem;
		*volume = std::max(0, atoi(ext.c_str()) - 1);
		return ends_with(stem, ".7z") || ends_with(stem, ".zip") ? Kind::SevenZip : Kind::Split;
	}
	static const std::set<std::string> junk = {"par2", "nfo", "sfv", "srr", "srs", "nzb", "txt", "jpg", "jpeg", "png", "srt",
	                                          "sub", "idx", "md5", "url", "html", "exe", "diz", "xml", "log"};
	if (junk.count(ext)) return Kind::Junk;
	return Kind::Unknown;
}

bool is_sample(const std::string& name) {
	const std::string n = lower(name);
	const size_t p = n.find("sample");
	if (p == std::string::npos) return false;
	const auto edge = [&](size_t i) { return i >= n.size() || !isalnum((unsigned char)n[i]); };
	return (p == 0 || edge(p - 1)) && edge(p + 6);
}

bool video_magic(const uint8_t* m, size_t n) {
	if (n >= 4 && !memcmp(m, "\x1A\x45\xDF\xA3", 4)) return true;  // Matroska, WebM
	if (n >= 8 && (!memcmp(m + 4, "ftyp", 4) || !memcmp(m + 4, "moov", 4))) return true;
	if (n >= 12 && !memcmp(m, "RIFF", 4) && !memcmp(m + 8, "AVI ", 4)) return true;
	if (n >= 377 && m[0] == 0x47 && m[188] == 0x47 && m[376] == 0x47) return true;  // MPEG-TS
	return n >= 389 && m[4] == 0x47 && m[196] == 0x47 && m[388] == 0x47;            // M2TS
}

bool fits(const std::string& name, const Request& rq) {
	if (rq.episode >= 0 && rq.season >= 0 && !names_episode(name, rq.season, rq.episode)) return false;
	for (const std::string& re : rq.must_include) {
		try {
			if (!std::regex_search(name, std::regex(re, std::regex::icase))) return false;
		} catch (const std::regex_error&) {
		}
	}
	return true;
}

}  // namespace

bool names_episode(const std::string& name, int season, int episode) {
	const std::string n = lower(name);
	const auto number = [&](size_t* i) {
		int v = 0, k = 0;
		while (*i < n.size() && isdigit((unsigned char)n[*i]) && k < 5) {
			v = v * 10 + (n[(*i)++] - '0');
			k++;
		}
		return k ? v : -1;
	};
	for (size_t i = 0; i < n.size(); i++) {
		if (i > 0 && isalnum((unsigned char)n[i - 1])) continue;
		size_t j = i;
		const bool s_form = n[j] == 's';
		if (s_form) j++;
		if (number(&j) != season || j >= n.size()) continue;
		if (s_form)
			while (j < n.size() && (n[j] == '.' || n[j] == ' ' || n[j] == '_' || n[j] == '-')) j++;
		if (j >= n.size() || n[j] != (s_form ? 'e' : 'x')) continue;
		j++;
		// S01E02, S01E02E03, S01E02-E03, S01E02-03
		int e = number(&j), first = e;
		while (e >= 0) {
			if (e == episode) return true;
			size_t k = j;
			const bool dash = k < n.size() && n[k] == '-';
			if (dash) k++;
			if (k < n.size() && n[k] == 'e') k++;
			else if (!dash) break;
			const int next = number(&k);
			if (next <= first || next - first > 30) break;
			if (dash && episode > first && episode < next) return true;
			e = next;
			j = k;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// Connections

Release::~Release() {
	stop();
	for (auto& t : threads_)
		if (t.joinable()) t.join();
}

void Release::stop() {
	{
		std::lock_guard<std::mutex> lock(m_);
		stop_ = true;
	}
	cv_.notify_all();
}

std::string Release::failure() const {
	std::lock_guard<std::mutex> lock(m_);
	return failure_;
}

// A server is asked for an article when all the ones before it do not have it (or are no use).
bool Release::can_ask(uint32_t absent, int server) const {
	if (absent & (1u << server)) return false;
	for (int i = 0; i < server; i++)
		if (!(absent & (1u << i)) && !live_[size_t(i)].dead) return false;
	return true;
}

bool Release::settled(uint32_t absent) const {
	for (size_t i = 0; i < live_.size(); i++)
		if (!(absent & (1u << i)) && !live_[i].dead) return false;
	return true;
}

bool Release::pick(int server, Key* key, bool* check, size_t* check_index) {
	for (size_t i = 0; i < checks_.size(); i++)
		if (checks_[i].state == 0 && can_ask(checks_[i].absent, server)) {
			checks_[i].state = 1;
			*key = checks_[i].key;
			*check = true;
			*check_index = i;
			return true;
		}
	*check = false;
	const auto take = [&](const Key& k) {
		Article& a = articles_[k];
		if (a.state != Article::Empty || !can_ask(a.absent, server) || (a.other >= kBadTries && now_seconds() < a.again_at)) return false;
		a.state = Article::Busy;
		*key = k;
		return true;
	};
	while (!urgent_.empty()) {  // drop what has arrived meanwhile
		const auto s = articles_[urgent_.front()].state;
		if (s != Article::Ready && s != Article::Missing) break;
		urgent_.pop_front();
	}
	for (const Key& k : urgent_)
		if (take(k)) return true;
	for (const Key& k : window_)
		if (take(k)) return true;
	return false;
}

void Release::worker(int server, bool first) {
	Connection conn(servers_[size_t(server)], [this] {
		std::lock_guard<std::mutex> lock(m_);
		return stopping(nullptr);
	});
	std::string raw;
	std::unique_lock<std::mutex> lock(m_);
	Live& live = live_[size_t(server)];
	const auto nap = [&](double seconds) {
		const double until = now_seconds() + seconds;
		while (!stop_ && !live.dead && now_seconds() < until) cv_.wait_for(lock, std::chrono::milliseconds(200));
	};
	bool counted = false, worked = false;
	int turned_away = 0;
	const auto down = [&] {
		if (counted) live.up--;
		counted = false;
	};
	while (!stop_ && !live.dead) {
		// One connection signs in first: a wrong password is then tried once, not twenty times.
		if (!first && !live.ever) {
			cv_.wait_for(lock, std::chrono::milliseconds(100));
			continue;
		}
		Key key;
		bool check = false;
		size_t index = 0;
		if (!pick(server, &key, &check, &index)) {
			cv_.wait_for(lock, std::chrono::milliseconds(100));
			continue;
		}
		const auto put_back = [&] {
			if (check) checks_[index].state = 0;
			else articles_[key].state = Article::Empty;
			cv_.notify_all();
		};
		const std::string id = files_[size_t(key.first)].nzb.segments[size_t(key.second)].id;
		lock.unlock();
		const bool fresh = !conn.is_open();
		Nntp r = fresh ? conn.open() : Nntp::Ok;
		lock.lock();
		if (fresh && r == Nntp::Ok) {
			live.up++;
			counted = worked = true;
			turned_away = 0;
			if (!live.ever) dlog("usenet: signed in to server %d", server + 1);
			live.ever = true;
			live.failures = 0;
		}
		if (r != Nntp::Ok) {
			put_back();
			if (r == Nntp::Stopped) continue;
			live.error = conn.error();
			live.failures++;
			if (live.failures <= 3 || live.failures % 20 == 0)
				dlog("usenet: server %d: %s (%d open)", server + 1, conn.error().c_str(), live.up);
			// "Too many connections" is often the last stream's, which the server has not seen close yet: that passes.
			// With other connections open, this one is over the account's limit: leave it to them for a while. One that
			// had worked is soon back: the server only takes a moment to notice that the old connection has gone.
			if (live.up > 0) nap(worked ? std::min(20.0, 0.5 * (1 << std::min(turned_away++, 6))) : 20);
			else if (!live.ever && (r == Nntp::Refused || live.failures >= (r == Nntp::Busy ? 10 : 4))) {
				live.dead = true;
				cv_.notify_all();
			} else nap(std::min(5.0, 0.5 * live.failures));
			continue;
		}
		const bool no_id = id.empty();  // a piece the NZB lists no article for
		lock.unlock();
		if (no_id) r = Nntp::NotFound;
		else r = check ? conn.exists(id) : conn.body(id, &raw);
		// A connection left alone for a while has often been closed by the server: that is no error.
		if (r == Nntp::Failed && !fresh && (r = conn.open()) == Nntp::Ok) r = check ? conn.exists(id) : conn.body(id, &raw);
		lock.lock();
		if (r == Nntp::Ok) {
			live.failures = 0;
			if (check) checks_[index].state = 2;
			else {
				lock.unlock();
				const bool right = arrived(key, raw, server);
				if (!right) conn.close();  // it may be answering earlier requests: a new one does not
				lock.lock();
			}
		} else if (r == Nntp::NotFound) {
			const uint32_t bits = no_id ? ~0u : 1u << server;
			if (check) {
				checks_[index].absent |= bits;
				checks_[index].state = settled(checks_[index].absent) ? 3 : 0;
			} else {
				if (++refused_ <= 4) dlog("usenet: server %d has not got article %d of file %d: %s", server + 1, key.second + 1, key.first, no_id ? "(the NZB does not list it)" : conn.answer().c_str());
				Article& a = articles_[key];
				a.absent |= bits;
				a.state = settled(a.absent) ? Article::Missing : Article::Empty;
			}
		} else {
			if (check && r != Nntp::Stopped && live.up > 1) checks_[index].state = 2;  // no answer: not known to be absent
			else put_back();
			down();
			if (r != Nntp::Stopped) {
				live.failures++;
				live.error = conn.error();
				if (live.failures <= 3 || live.failures % 20 == 0) dlog("usenet: server %d: %s", server + 1, conn.error().c_str());
				cv_.notify_all();
				nap(live.failures <= 2 ? 0.1 : live.up > 0 ? 2 : std::min(5.0, 0.5 * live.failures));
			}
		}
		if (!conn.is_open()) down();
		cv_.notify_all();
	}
	down();
	lock.unlock();
	conn.close();
}

// False when it was another article than the one asked for.
bool Release::arrived(const Key& key, const std::string& raw, int server) {  // m_ not held
	auto part = std::make_shared<YencPart>();
	const bool yenc = yenc_decode(raw.data(), raw.size(), part.get());
	std::lock_guard<std::mutex> lock(m_);
	Article& a = articles_[key];
	File& f = files_[size_t(key.first)];
	// Is it the piece asked for? Whole and undamaged, another one would still put the wrong bytes into the film.
	bool other = false;
	if (yenc && part->intact && misplaced_ < 20) {
		const bool in_place = f.part > 0 && part->begin == key.second * f.part;
		const bool number_right = part->number == key.second + 1, no_number = part->number <= 0;
		other = (f.size >= 0 && part->file_size > 0 && part->file_size != f.size) || !(in_place || number_right || (no_number && f.part <= 0));
	}
	if (other) {
		if (a.other < kBadTries) dlog("usenet: asked server %d for article %d of file %d (%lld bytes in pieces of %lld), got piece %lld at %lld of %lld bytes", server + 1, key.second + 1,
		     key.first, (long long)f.size, (long long)f.part, (long long)part->number, (long long)part->begin, (long long)part->file_size);
		// A provider was seen to have another article under an id for some minutes, at all its addresses: it is asked
		// again now and then until the reader gets there. When the place is right only the poster's numbers are wrong.
		if (++a.other < kBadTries || !(f.part <= 0 || part->begin == key.second * f.part)) {
			a.again_at = now_seconds() + kOtherEvery;
			a.state = Article::Empty;
			return false;
		}
		misplaced_++;
	}
	if (!yenc || !part->intact) {
		a.bad++;
		if (++unreadable_ <= 4) {
			std::string start;
			for (size_t i = 0; i < std::min<size_t>(raw.size(), 60); i++) start += raw[i] >= 32 && raw[i] < 127 ? raw[i] : '.';
			dlog("usenet: article %d of file %d from server %d is %s: %zu bytes, %zu decoded, begins \"%s\"", key.second + 1, key.first, server + 1,
			     yenc ? "damaged" : "not yEnc", raw.size(), part->data.size(), start.c_str());
		}
		if (a.bad < kBadTries) {
			a.state = Article::Empty;
			return true;
		}
		if (!yenc || part->data.empty()) {  // no copy here is any good
			a.bad = 0;
			a.absent |= 1u << server;
			a.state = settled(a.absent) ? Article::Missing : Article::Empty;
			return true;
		}
		dlog("usenet: article %d of file %d is damaged, used as it is", key.second + 1, key.first);
	}
	if (a.other && !other) dlog("usenet: article %d of file %d is right now, at request %d", key.second + 1, key.first, a.other + 1);
	if (part->file_size > 0 && (!other || f.size < 0)) f.size = part->file_size;
	if (f.name.empty()) f.name = part->name;
	arrived_++;
	if (part->intact && !other) {
		if (key.second > 0 && part->begin > 0 && part->begin % key.second == 0) f.part = part->begin / key.second;
		else if (key.second == 0) f.part = int64_t(part->data.size());
	}
	a.begin = part->begin;
	a.data = std::shared_ptr<const std::vector<uint8_t>>(part, &part->data);
	a.state = Article::Ready;
	a.used = ++clock_;
	const int64_t n = int64_t(part->data.size());
	cached_ += n;
	speed_bytes_ += n;
	const double now = now_seconds();
	if (speed_at_ == 0) speed_at_ = now;
	if (now - speed_at_ >= kSpeedLogEvery) {
		int up = 0;
		for (const Live& l : live_) up += l.up;
		size_t ahead = 0;
		while (ahead < window_.size() && articles_[window_[ahead]].state == Article::Ready) ahead++;
		dlog("usenet: %.2f MB/s over %d connections, %zu of %zu articles ready ahead of the player, %lld MB held",
		     double(speed_bytes_) / (now - speed_at_) / (1 << 20), up, ahead, window_.size(), (long long)(cached_ >> 20));
		speed_at_ = now;
		speed_bytes_ = 0;
	}
	trim_cache();
	return !other;
}

void Release::trim_cache() {  // m_ held
	if (cached_ <= kCache) return;
	std::vector<std::pair<uint64_t, Key>> old;
	for (auto& kv : articles_)
		if (kv.second.state == Article::Ready && !in_window_.count(kv.first)) old.emplace_back(kv.second.used, kv.first);
	std::sort(old.begin(), old.end());
	for (auto& o : old) {
		if (cached_ <= kCache) break;
		if (std::find(urgent_.begin(), urgent_.end(), o.second) != urgent_.end()) continue;  // someone waits for it
		auto it = articles_.find(o.second);
		cached_ -= int64_t(it->second.data->size());
		articles_.erase(it);
	}
}

// ---------------------------------------------------------------------------
// Reading

void Release::want(const std::vector<Key>& keys) {
	{
		std::lock_guard<std::mutex> lock(m_);
		for (const Key& k : keys) urgent_.push_back(k);
	}
	cv_.notify_all();
}

// Waits for an article. Null when nobody has it, or the wait ended (stopping, or failure_ set).
std::shared_ptr<const std::vector<uint8_t>> Release::article(std::unique_lock<std::mutex>& lock, const Key& key, int64_t* begin,
                                                             const std::atomic<bool>* abort) {
	bool asked = false;
	std::shared_ptr<const std::vector<uint8_t>> out;
	while (!stopping(abort)) {
		Article& a = articles_[key];
		if (a.state == Article::Ready) {
			a.used = ++clock_;
			*begin = a.begin;
			out = a.data;
			break;
		}
		if (a.state == Article::Empty && settled(a.absent)) {
			// The last server that could have it is no use: say why, not that the article is missing.
			std::string why;
			for (const Live& l : live_)
				if (l.dead && why.empty()) why = l.error;
			if (a.absent == 0) {
				failure_ = why.empty() ? "no Usenet server" : why;
				break;
			}
			a.state = Article::Missing;
		}
		if (a.state == Article::Missing || (a.state == Article::Empty && a.other >= kBadTries)) break;
		if (std::find(urgent_.begin(), urgent_.end(), key) == urgent_.end()) {  // also when it came and was dropped again
			urgent_.push_front(key);
			asked = true;
			cv_.notify_all();
		}
		cv_.wait_for(lock, std::chrono::milliseconds(100));
	}
	if (asked) urgent_.erase(std::remove(urgent_.begin(), urgent_.end(), key), urgent_.end());
	return out;
}

bool Release::raw_read(int file, int64_t off, void* buf, size_t n) {
	std::unique_lock<std::mutex> lock(m_);
	uint8_t* out = static_cast<uint8_t*>(buf);
	File& f = files_[size_t(file)];
	int turns = 0;
	while (n > 0) {
		if (f.size >= 0 && off >= f.size) return false;
		const int64_t seg = off == 0 ? 0 : f.part > 0 ? off / f.part : 0;
		if (seg >= int64_t(f.nzb.segments.size()) || ++turns > 10000) return false;
		int64_t begin = 0;
		const auto data = article(lock, Key(file, int(seg)), &begin, nullptr);
		if (!data) return false;
		if (off < begin || off >= begin + int64_t(data->size())) {
			// Not where it was expected. The article has corrected f.part if that was why: look again.
			if (f.part <= 0 || off / f.part == seg) return false;
			continue;
		}
		const size_t k = std::min(n, size_t(begin + int64_t(data->size()) - off));
		memcpy(out, data->data() + (off - begin), k);
		out += k;
		off += int64_t(k);
		n -= k;
	}
	return true;
}

const Release::Extent* Release::extent_at(int64_t pos) const {
	auto it = std::upper_bound(extents_.begin(), extents_.end(), pos, [](int64_t p, const Extent& e) { return p < e.at; });
	if (it == extents_.begin()) return nullptr;
	--it;
	return pos < it->at + it->len ? &*it : nullptr;
}

// Moves the download window to the reader.
void Release::follow(int64_t pos) {  // m_ held
	if (window_at_ >= 0 && pos >= window_at_ && pos < window_until_) return;  // still in the window's first article
	window_.clear();
	in_window_.clear();
	window_at_ = pos;
	window_until_ = -1;
	int64_t p = pos;
	size_t i = 0;
	const Extent* e = extent_at(p);
	if (!e) return;
	i = size_t(e - extents_.data());
	while (i < extents_.size() && p - pos < kAhead) {
		const Extent& x = extents_[i];
		const int64_t part = files_[size_t(x.file)].part;
		const int64_t off = x.off + (p - x.at);
		const int64_t seg = off / part;
		if (seg < int64_t(files_[size_t(x.file)].nzb.segments.size())) {
			const Key k(x.file, int(seg));
			if (in_window_.insert(k).second) window_.push_back(k);
		}
		p = std::min(x.at + x.len, p + (seg + 1) * part - off);
		if (window_until_ < 0) window_until_ = p;
		if (p >= x.at + x.len) i++;
	}
	cv_.notify_all();
}

// A locked video: AES in CBC mode, each 16 bytes needing the 16 stored before them.
int Release::read(int64_t pos, uint8_t* buf, int n, const std::atomic<bool>* abort) {
	if (!locked_) return read_stored(pos, buf, n, abort);
	if (pos >= plain_size_ || n <= 0) return 0;
	const int64_t first = pos & ~15ll;
	const size_t skip = size_t(pos - first);
	const size_t want = size_t(std::min<int64_t>((int64_t(skip) + std::min<int64_t>(n, plain_size_ - pos) + 15) & ~15ll, 256 << 10));
	uint8_t iv[16];
	const auto all = [&](int64_t at, uint8_t* out, size_t len) {
		for (size_t got = 0; got < len;) {
			const int k = read_stored(at + int64_t(got), out + got, int(len - got), abort);
			if (k <= 0) return false;
			got += size_t(k);
		}
		return true;
	};
	if (first == 0) memcpy(iv, key_.iv, 16);
	else if (tail_at_ == first) memcpy(iv, tail_, 16);
	else if (!all(first - 16, iv, 16)) return -1;
	std::vector<uint8_t> t(want);
	const int k = read_stored(first, t.data(), int(want), abort);  // up to the end of an article
	if (k <= 0) return -1;
	size_t got = size_t(k);
	if (got % 16) {
		const size_t more = 16 - got % 16;
		if (!all(first + int64_t(got), t.data() + got, more)) return -1;
		got += more;
	}
	memcpy(tail_, t.data() + got - 16, 16);
	tail_at_ = first + int64_t(got);
	if (!rar_decrypt(key_, iv, t.data(), got)) return -1;
	const int out = int(std::min<int64_t>(std::min<int64_t>(int64_t(got - skip), n), plain_size_ - pos));
	memcpy(buf, t.data() + skip, size_t(out));
	return out;
}

int Release::read_stored(int64_t pos, uint8_t* buf, int n, const std::atomic<bool>* abort) {
	std::unique_lock<std::mutex> lock(m_);
	if (pos >= size_ || n <= 0) return 0;
	for (int turn = 0; turn < 4; turn++) {
		if (!failure_.empty()) return -1;
		const Extent* e = extent_at(pos);
		if (!e) {
			failure_ = "the release has a gap";
			return -1;
		}
		follow(pos);
		File& f = files_[size_t(e->file)];
		const int64_t off = e->off + (pos - e->at);
		const int64_t left = std::min(int64_t(n), e->len - (pos - e->at));
		const int64_t part = f.part;
		const int64_t seg = off / part;
		if (seg >= int64_t(f.nzb.segments.size())) {
			failure_ = "the release is incomplete";
			return -1;
		}
		const Key key(e->file, int(seg));
		int64_t begin = 0;
		const auto data = article(lock, key, &begin, abort);
		if (data && off >= begin && off < begin + int64_t(data->size())) {
			const int64_t k = std::min(left, begin + int64_t(data->size()) - off);
			lock.unlock();
			memcpy(buf, data->data() + (off - begin), size_t(k));
			return int(k);
		}
		if (stopping(abort)) return -1;
		if (!failure_.empty()) return -1;
		if (!data || f.part == part) {
			// Nobody has it, or it is not where the others say. A few gaps show as a moment of broken picture, which
			// beats stopping the film.
			if (holes_.insert(key).second)
				dlog("usenet: article %d of file %d is %s (%zu so far)", int(seg) + 1, e->file, data ? "out of place" : articles_[key].other ? "another one at the provider" : "missing", holes_.size());
			if (int(holes_.size()) > kMaxHoles) {
				failure_ = data ? "the release's pieces do not fit together; try another stream" : "parts of this release are no longer on Usenet; try another stream";
				return -1;
			}
			const int64_t k = std::min(left, (seg + 1) * part - off);
			memset(buf, 0, size_t(k));
			return int(k);
		}
		window_at_ = -1;  // the size of the pieces was corrected: work the place out again
	}
	failure_ = "the release's pieces do not fit together";
	return -1;
}

// ---------------------------------------------------------------------------
// Finding the video

bool Release::give_up(std::string* error, const std::string& why) {
	std::lock_guard<std::mutex> lock(m_);
	*error = stopping(nullptr) ? "cancelled" : !failure_.empty() ? failure_ : why;
	return false;
}

std::string Release::gone() {
	std::lock_guard<std::mutex> lock(m_);
	if (unreadable_ > 0 && refused_ == 0) return "this release's articles arrive in a form that can't be read; try another";
	return "this release is no longer on Usenet (your provider does not have it); try another";
}

bool Release::open(const std::string& xml, const Request& rq, const std::atomic<bool>* cancel, std::string* error) {
	const double t0 = now_seconds();
	Nzb nzb;
	if (!parse_nzb(xml, &nzb)) {
		*error = "the indexer did not send a valid NZB";
		return false;
	}
	if (!nzb.passwords.empty()) dlog("usenet: the NZB comes with %zu password(s)", nzb.passwords.size());
	keys_.set(nzb.passwords);
	if (rq.servers.empty()) {
		*error = "the addon gave no Usenet server";
		return false;
	}
	for (NzbFile& f : nzb.files) {
		File x;
		x.name = f.name;
		x.nzb = std::move(f);
		files_.push_back(std::move(x));
	}
	servers_ = rq.servers;
	if (servers_.size() > 8) servers_.resize(8);
	live_.resize(servers_.size());
	cancel_ = cancel;
	for (size_t s = 0; s < servers_.size(); s++)
		for (int i = 0; i < std::min(servers_[s].connections, s ? kMaxBackup : kMaxConnections); i++) {
			try {
				threads_.emplace_back([this, s, i] { worker(int(s), i == 0); });
			} catch (const std::system_error& e) {
				dlog("usenet: no thread for connection %d of server %zu (%d in the app): %s", i + 1, s + 1, threads_running(), e.what());
				if (i > 0) break;  // fewer will do
				if (s == 0) {
					*error = "the console has no threads left for it; close Stremio and open it again";
					stop();
					return false;
				}
				std::lock_guard<std::mutex> lock(m_);
				live_[s].dead = true;
				live_[s].error = "no thread left for it";
			}
		}

	Set set;
	bool ok = choose(rq, &set, error);
	if (ok) {
		uint8_t magic[8] = {0};
		const int first = set.parts.begin()->second;
		if (!raw_read(first, 0, magic, sizeof(magic))) ok = give_up(error, gone());
		else if ((rar_ = rar_version(magic))) ok = map_rar(set, rq, error);
		else if (!memcmp(magic, "7z\xBC\xAF\x27\x1C", 6) || !memcmp(magic, "PK\x03\x04", 4))
			ok = give_up(error, "this release is packed as 7z or ZIP, which can't be streamed");
		else if (set.kind == Set::Rar) ok = give_up(error, "the archive's first part is damaged");
		else ok = map_split(set, error);
	}
	if (ok) ok = check_health(error);
	{
		std::lock_guard<std::mutex> lock(m_);
		cancel_ = nullptr;
		if (ok) dlog("usenet: playing %s (%lld MB in %zu pieces of files), found in %.1f s", name_.c_str(), (long long)(size() >> 20), extents_.size(), now_seconds() - t0);
	}
	if (!ok) stop();
	return ok;
}

bool Release::choose(const Request& rq, Set* out, std::string* error) {
	std::vector<Set> sets;
	int64_t known = 0, unknown = 0, seven = 0;
	std::map<std::pair<int, std::string>, size_t> index;
	const auto add = [&](Kind kind, const std::string& base, int volume, int file) {
		const auto at = index.emplace(std::make_pair(int(kind), base), sets.size());
		if (at.second) {
			sets.emplace_back();
			sets.back().kind = kind == Kind::Video ? Set::Video : kind == Kind::Rar ? Set::Rar : Set::Split;
			sets.back().base = base;
		}
		Set& s = sets[at.first->second];
		const auto slot = s.parts.emplace(volume, file);
		const int64_t bytes = files_[size_t(file)].nzb.bytes;
		if (!slot.second) {  // posted twice: the more complete one
			const int64_t other = files_[size_t(slot.first->second)].nzb.bytes;
			if (bytes <= other) return;
			slot.first->second = file;
			s.bytes -= other;
		}
		s.bytes += bytes;
	};
	for (size_t i = 0; i < files_.size(); i++) {
		std::string base;
		int volume = 0;
		const Kind k = classify(files_[i].name, &base, &volume);
		const int64_t bytes = files_[i].nzb.bytes;
		if (k == Kind::Junk) continue;
		if (k == Kind::Unknown) unknown += bytes;
		else if (k == Kind::SevenZip) seven += bytes;
		else {
			known += bytes;
			add(k, base, volume, int(i));
		}
	}
	if (seven > known && seven > unknown) return give_up(error, "this release is packed as 7z or ZIP, which can't be streamed");
	if (unknown > known && !identify(&sets, error)) return false;
	if (sets.empty()) return give_up(error, "this release has no video");

	const auto best = [&](bool strict) {
		int b = -1;
		for (size_t i = 0; i < sets.size(); i++) {
			if (strict && (is_sample(sets[i].base) || !fits(sets[i].base, rq))) continue;
			if (b < 0 || sets[i].bytes > sets[size_t(b)].bytes) b = int(i);
		}
		return b;
	};
	int b = best(true);
	if (b < 0) b = best(false);
	*out = sets[size_t(b)];
	return true;
}

// The names say nothing: look at how the files begin.
bool Release::identify(std::vector<Set>* sets, std::string* error) {
	std::vector<int> ids;
	int64_t biggest = 0;
	for (size_t i = 0; i < files_.size(); i++) biggest = std::max(biggest, files_[i].nzb.bytes);
	std::string base;
	int volume;
	for (size_t i = 0; i < files_.size(); i++)
		if (classify(files_[i].name, &base, &volume) == Kind::Unknown && files_[i].nzb.bytes * 50 >= biggest) ids.push_back(int(i));
	sets->clear();
	if (ids.size() > 1500) return give_up(error, "this release has too many files");
	dlog("usenet: no usable file names, looking into %zu files", ids.size());

	struct Found {
		int file, volume;
	};
	std::vector<Found> rars;
	std::map<std::string, Set> named;
	bool numbered = true;
	const size_t step = 40;
	for (size_t i = 0; i < ids.size(); i++) {
		if (i % step == 0) {
			std::vector<Key> keys;
			for (size_t k = i; k < std::min(ids.size(), i + step); k++) keys.emplace_back(ids[k], 0);
			want(keys);
		}
		int64_t begin = 0;
		std::shared_ptr<const std::vector<uint8_t>> d;
		std::string real;
		{
			std::unique_lock<std::mutex> lock(m_);
			d = article(lock, Key(ids[i], 0), &begin, nullptr);
			if (!d && (stopping(nullptr) || !failure_.empty())) {
				lock.unlock();
				return give_up(error, "");
			}
			real = files_[size_t(ids[i])].name;
		}
		if (!d || begin != 0 || d->size() < 8) continue;
		const int64_t bytes = files_[size_t(ids[i])].nzb.bytes;
		const Kind k = classify(real, &base, &volume);  // the article itself may carry the real name
		const int rar = rar_version(d->data());
		if (k == Kind::Junk) continue;
		if (k == Kind::Rar || k == Kind::Split) {
			Set& s = named[std::to_string(int(k)) + base];
			s.kind = k == Kind::Rar ? Set::Rar : Set::Split;
			s.base = base;
			if (s.parts.emplace(volume, ids[i]).second) s.bytes += bytes;
		} else if (rar) {
			int v = -1;
			if (rar == 5) {
				RarBlock b;
				const RarRead mem = [&](int64_t off, void* buf, size_t n) {
					if (off < 0 || size_t(off) + n > d->size()) return false;
					memcpy(buf, d->data() + off, n);
					return true;
				};
				RarHeaders h;
				int64_t off = 8;
				for (int t = 0; t < 2 && rar_block(5, mem, off, &b, &h, &keys_); t++) {
					if (b.type == RarBlock::Type::Encrypted) return give_up(error, no_password());
					if (b.type == RarBlock::Type::Main) v = b.volume;
					if (v >= 0) break;
					off = b.next;
				}
			}
			if (v < 0) numbered = false;
			rars.push_back({ids[i], v});
		} else if (k == Kind::Video || video_magic(d->data(), d->size())) {
			Set s;
			s.kind = Set::Video;
			s.base = lower(real);
			s.bytes = bytes;
			s.parts[0] = ids[i];
			sets->push_back(s);
		} else {
			char hex[40];
			for (int h = 0; h < 8; h++) snprintf(hex + 3 * h, 4, "%02x ", (*d)[size_t(h)]);
			dlog("usenet: a file of %lld MB that is no video or archive, starts with %s", (long long)(bytes >> 20), hex);
		}
	}
	{
		std::unique_lock<std::mutex> lock(m_);
		const bool nothing = arrived_ == 0;
		lock.unlock();
		if (nothing) return give_up(error, gone());
	}
	for (auto& n : named) sets->push_back(n.second);
	if (!rars.empty()) {
		// RAR 5 volumes say their number. Older ones do not: they are taken in the order of the NZB.
		Set s;
		s.kind = Set::Rar;
		for (size_t i = 0; i < rars.size(); i++) {
			if (s.parts.emplace(numbered ? rars[i].volume : int(i), rars[i].file).second) s.bytes += files_[size_t(rars[i].file)].nzb.bytes;
		}
		sets->push_back(s);
	}
	return true;
}

// One file, or a file cut in pieces (name.mkv.001, .002...).
bool Release::map_split(const Set& set, std::string* error) {
	std::vector<int> files;
	for (auto& p : set.parts) {
		if (p.first != int(files.size())) return give_up(error, "parts of this release are missing");
		files.push_back(p.second);
	}
	// All pieces have the size of the first, but the last.
	uint8_t b;
	if (!raw_read(files.back(), 0, &b, 1)) return give_up(error, gone());
	std::lock_guard<std::mutex> lock(m_);
	const File& first = files_[size_t(files.front())];
	size_ = 0;
	for (size_t i = 0; i < files.size(); i++) {
		File& f = files_[size_t(files[i])];
		if (f.part <= 0) f.part = first.part;
		const int64_t len = i + 1 == files.size() ? f.size : first.size;
		if (len <= 0 || f.part <= 0) {
			*error = "the release's files are damaged";
			return false;
		}
		extents_.push_back({size_, len, files[i], 0});
		size_ += len;
	}
	name_ = set.base;
	return true;
}

// The first file header of a volume (cached). Null when it can't be read.
const RarBlock* Release::volume_head(const std::vector<int>& vols, int v) {
	const auto it = heads_.find(v);
	if (it != heads_.end()) return &it->second;
	const int file = vols[size_t(v)];
	const RarRead rd = [this, file](int64_t off, void* buf, size_t n) { return raw_read(file, off, buf, n); };
	uint8_t magic[8];
	if (!rd(0, magic, 8) || rar_version(magic) != rar_) return nullptr;
	int64_t off = rar_first_block(rar_);
	for (int i = 0; i < 20; i++) {
		RarBlock b;
		if (!rar_block(rar_, rd, off, &b, &headers_[file], &keys_) || b.type == RarBlock::Type::End || b.type == RarBlock::Type::Encrypted) return nullptr;
		if (b.type == RarBlock::Type::File) return &(heads_[v] = b);
		off = b.next;
	}
	return nullptr;
}

// Where the bytes of a stored file are. The volumes between its first and its last are normally all alike, so only a
// few are looked at: when the two ends of a run agree, so does what is between them (RAR 5 headers grow by a byte
// when the volume number does, and halving the run finds where). The sizes must then add up to the file's; if they
// do not, every volume is looked at.
bool Release::lay_out(const std::vector<int>& vols, const Entry& e, std::vector<Extent>* out, int* end_volume, int64_t* end_off,
                      std::string* error) {
	out->clear();
	const RarBlock& b = e.block;
	out->push_back({0, b.data_size, vols[size_t(e.volume)], b.data_off});
	*end_volume = e.volume;
	*end_off = b.next;
	const int64_t full = b.encrypted ? (b.size + 15) & ~15ll : b.size;  // locked data is padded
	if (!b.split_after) return b.data_size == full || give_up(error, "the archive is damaged");

	const std::string incomplete = "parts of this release are missing";
	const int count = int(vols.size()), first = e.volume + 1;
	const int64_t rest = full - b.data_size;
	if (first >= count || rest <= 0) return give_up(error, incomplete);
	const RarBlock* h1 = volume_head(vols, first);
	if (!h1 || !h1->split_before || h1->data_size <= 0) return give_up(error, incomplete);

	std::vector<std::pair<int64_t, int64_t>> at(size_t(count), {0, 0});  // offset, size in each volume
	const auto same = [&](int x, int y) {
		const RarBlock *p = volume_head(vols, x), *q = volume_head(vols, y);
		return p && q && p->split_before && q->split_before && p->data_off == q->data_off && p->data_size == q->data_size;
	};
	const auto sum_is_right = [&](int last) {
		int64_t sum = 0;
		for (int v = first; v <= last; v++) sum += at[size_t(v)].second;
		return sum == rest;
	};
	int last = first;
	bool ok = false;
	if (!h1->split_after) {
		at[size_t(first)] = {h1->data_off, h1->data_size};
		ok = sum_is_right(first);
	} else {
		const int64_t guess = first + (rest + h1->data_size - 1) / h1->data_size - 1;
		last = int(std::min<int64_t>(guess, count - 1));
		const RarBlock* hl = nullptr;
		for (int t = 0; t < 4; t++) {  // the last volume: one that the file does not go on after
			hl = volume_head(vols, last);
			if (!hl) break;
			if (hl->split_before && !hl->split_after) break;
			last += hl->split_before ? 1 : -1;
			hl = nullptr;
			if (last >= count || last <= first) break;
		}
		if (hl) {
			at[size_t(last)] = {hl->data_off, hl->data_size};
			std::vector<std::pair<int, int>> runs = {{first, last - 1}};
			ok = true;
			while (ok && !runs.empty()) {
				const auto [lo, hi] = runs.back();
				runs.pop_back();
				if (lo > hi) continue;
				if (same(lo, hi)) {
					const RarBlock* h = volume_head(vols, lo);
					for (int v = lo; v <= hi; v++) at[size_t(v)] = {h->data_off, h->data_size};
				} else if (hi - lo <= 1) {
					for (int v : {lo, hi}) {
						const RarBlock* h = volume_head(vols, v);
						if (h) at[size_t(v)] = {h->data_off, h->data_size};
						else ok = false;
					}
				} else {
					const int mid = lo + (hi - lo) / 2;
					runs.push_back({lo, mid});
					runs.push_back({mid + 1, hi});
				}
				// Volumes of all sizes: better read them all at once than one after another.
				if (heads_.size() > 60 && runs.size() > 4) ok = false;
			}
			ok = ok && sum_is_right(last);
		}
	}
	if (!ok) {
		if (count - first > 1500) return give_up(error, "the archive's parts do not fit together");
		dlog("usenet: the volumes differ, looking at all %d", count - first);
		for (int v = first; v < count; v++) {
			if ((v - first) % 40 == 0) {
				std::vector<Key> keys;
				for (int k = v; k < std::min(count, v + 40); k++)
					if (!heads_.count(k)) keys.emplace_back(vols[size_t(k)], 0);
				want(keys);
			}
			const RarBlock* h = volume_head(vols, v);
			if (!h || !h->split_before) return give_up(error, incomplete);
			at[size_t(v)] = {h->data_off, h->data_size};
			last = v;
			if (!h->split_after) break;
		}
		if (!sum_is_right(last)) return give_up(error, incomplete);
	}
	int64_t pos = b.data_size;
	for (int v = first; v <= last; v++) {
		out->push_back({pos, at[size_t(v)].second, vols[size_t(v)], at[size_t(v)].first});
		pos += at[size_t(v)].second;
	}
	*end_volume = last;
	*end_off = at[size_t(last)].first + at[size_t(last)].second;
	return true;
}

std::string Release::no_password() const {
	return keys_.count() ? "this release is locked and the password that came with it does not open it"
	                     : "this release is locked and the indexer gave no password for it; try another";
}

// The key of a locked file: by the archive's own check, or else by whether what comes out is a video.
bool Release::unlock(const std::vector<Extent>& map, const RarBlock& b, bool video, RarKey* key) {
	uint8_t start[400];
	const size_t n = size_t(std::min<int64_t>(sizeof(start), map[0].len)) & ~size_t(15);
	const bool look = !b.crypt.has_check;
	if (look && (n == 0 || !raw_read(map[0].file, map[0].off, start, n))) return false;
	for (size_t i = 0; i < keys_.count(); i++) {
		RarKey k;
		if (!keys_.key(b.crypt, i, &k)) continue;
		if (look) {
			std::vector<uint8_t> t(start, start + n);
			// (With locked headers the password has already been proved.)
			if (!rar_decrypt(k, k.iv, t.data(), n) || !(video_magic(t.data(), n) || (headers_[map[0].file].locked && video))) continue;
		}
		keys_.right(i);
		*key = k;
		return true;
	}
	return false;
}

bool Release::map_rar(const Set& set, const Request& rq, std::string* error) {
	std::vector<int> vols;
	for (auto& p : set.parts) {
		if (p.first != int(vols.size())) return give_up(error, "parts of this release are missing");
		vols.push_back(p.second);
	}
	// The files in the archive, in order; the first that is clearly the one asked for ends the search.
	Entry best;
	std::vector<Extent> best_map;
	RarKey best_key;
	bool best_video = false, found = false, sure = false;
	std::string refused;
	int v = 0;
	int64_t off = rar_first_block(rar_);
	for (int n = 0; n < 2000 && v < int(vols.size()) && !sure; n++) {
		const int file = vols[size_t(v)];
		const RarRead rd = [this, file](int64_t o, void* buf, size_t k) { return raw_read(file, o, buf, k); };
		RarBlock b;
		if (!rar_block(rar_, rd, off, &b, &headers_[file], &keys_) || b.type == RarBlock::Type::End) {
			{
				std::lock_guard<std::mutex> lock(m_);
				if (stopping(nullptr) || !failure_.empty()) break;
			}
			v++;
			off = rar_first_block(rar_);
			continue;
		}
		if (b.type == RarBlock::Type::Encrypted) return give_up(error, no_password());
		if (b.type != RarBlock::Type::File || b.directory || b.size == 0) {
			off = b.next;
			continue;
		}
		if (b.split_before) {
			if (n < 3 && !found) return give_up(error, "the first part of this release is missing");
			off = b.next;
			continue;
		}
		std::string base;
		int number;
		const size_t slash = b.name.find_last_of("/\\");
		const std::string leaf = slash == std::string::npos ? b.name : b.name.substr(slash + 1);
		const Kind kind = classify(leaf, &base, &number);
		const bool video = kind == Kind::Video;
		const bool matters = video || (kind == Kind::Unknown && b.size > (50 << 20));
		if (!b.stored) {
			if (matters) refused = "this release is compressed, which can't be streamed; try another";
			if (b.split_after) {
				if (matters) break;
				return give_up(error, "this release is compressed, which can't be streamed; try another");
			}
			off = b.next;
			continue;
		}
		Entry e{b, v};
		std::vector<Extent> map;
		if (!lay_out(vols, e, &map, &v, &off, error)) return false;
		if (kind == Kind::Junk || (kind == Kind::Rar && !video) || is_sample(leaf)) {
			if (kind == Kind::Rar) refused = "this release is an archive inside an archive, which can't be streamed";
			continue;
		}
		RarKey key;
		if (b.encrypted && !unlock(map, b, video, &key)) {
			if (!matters) continue;
			refused = no_password();
			break;
		}
		sure = video && fits(leaf, rq);
		if (!found || sure || (video && !best_video) || (video == best_video && b.size > best.block.size)) {
			best = e;
			best.block.name = leaf;
			best_map = map;
			best_key = key;
			best_video = video;
			found = true;
		}
	}
	if (!found || (!best_video && !refused.empty())) return give_up(error, refused.empty() ? "this release has no video" : refused);
	std::lock_guard<std::mutex> lock(m_);
	const int64_t part = files_[size_t(vols[0])].part;
	if (part <= 0) {  // its first article only came damaged: the size of the pieces is not known
		*error = "the release's files are damaged";
		return false;
	}
	for (int f : vols)
		if (files_[size_t(f)].part <= 0) files_[size_t(f)].part = part;  // all posted alike; an article corrects it if not
	extents_ = std::move(best_map);
	size_ = plain_size_ = best.block.size;
	locked_ = best.block.encrypted;
	if (locked_) {
		key_ = best_key;
		size_ = (size_ + 15) & ~15ll;
		dlog("usenet: locked, and the password opens it");
	}
	name_ = best.block.name;
	return true;
}

// Old and taken-down releases have articles missing. Asks for some spread over the video, so that it says so now and
// not in the middle of the film.
bool Release::check_health(std::string* error) {
	const size_t n = 40;
	std::unique_lock<std::mutex> lock(m_);
	std::set<Key> keys;
	for (size_t i = 0; i < n; i++) {
		const int64_t pos = std::min(size_ - 1, size_ / int64_t(n) * int64_t(i) + size_ / int64_t(2 * n));
		const Extent* e = extent_at(pos);
		if (!e) continue;
		const File& f = files_[size_t(e->file)];
		const int64_t seg = (e->off + pos - e->at) / f.part;
		if (seg < int64_t(f.nzb.segments.size())) keys.insert(Key(e->file, int(seg)));
	}
	follow(0);  // the start of the film downloads meanwhile
	for (const Key& k : keys) checks_.push_back({k, 0, 0});
	cv_.notify_all();
	const double until = now_seconds() + 15;
	size_t absent = 0, open = 1;
	while (open && !stopping(nullptr) && now_seconds() < until) {
		cv_.wait_for(lock, std::chrono::milliseconds(100));
		absent = open = 0;
		for (Check& c : checks_) {
			if (c.state == 0 && settled(c.absent)) c.state = c.absent ? 3 : 2;
			if (c.state < 2) open++;
			if (c.state == 3) absent++;
		}
	}
	for (Check& c : checks_)
		if (c.state == 0) c.state = 2;  // too slow to matter
	if (stopping(nullptr)) {
		*error = "cancelled";
		return false;
	}
	dlog("usenet: %zu of %zu articles checked are missing", absent, checks_.size());
	if (absent > 1 && absent * 20 > checks_.size()) {
		*error = "parts of this release are no longer on Usenet; try another stream";
		for (const Live& l : live_)
			if (l.dead) *error += " (a provider could not be used: " + l.error + ")";
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------

Exists exists(const std::string& xml, const Request& rq, const std::atomic<bool>* cancel) {
	Nzb nzb;
	if (!parse_nzb(xml, &nzb)) return Exists::Unknown;
	// The files that matter: not the par2 and the like, and of a season the episode.
	std::vector<const NzbFile*> all, wanted;
	for (const NzbFile& f : nzb.files) {
		std::string base;
		int volume;
		if (classify(f.name, &base, &volume) == Kind::Junk || is_sample(f.name)) continue;
		all.push_back(&f);
		if (rq.episode >= 0 && rq.season >= 0 && names_episode(f.name, rq.season, rq.episode)) wanted.push_back(&f);
	}
	if (wanted.empty()) wanted = all;
	if (wanted.empty()) return Exists::Unknown;
	const NzbFile* biggest = *std::max_element(wanted.begin(), wanted.end(), [](const NzbFile* a, const NzbFile* b) { return a->bytes < b->bytes; });
	std::vector<const std::string*> pieces;
	for (const NzbFile* f : wanted)
		for (const NzbSegment& g : f->segments) pieces.push_back(&g.id);
	std::vector<const std::string*> ask = {&biggest->segments.front().id};
	const size_t n = std::min<size_t>(11, pieces.size());
	for (size_t i = 0; i < n; i++) ask.push_back(pieces[(2 * i + 1) * pieces.size() / (2 * n)]);

	std::vector<std::unique_ptr<Connection>> conn(std::min<size_t>(rq.servers.size(), 8));
	std::vector<bool> dead(conn.size(), false);
	int missing = 0, found = 0;
	for (const std::string* id : ask) {
		bool there = false, sure = true;
		for (size_t s = 0; s < conn.size() && !there && !id->empty(); s++) {
			if (dead[s]) {
				sure = false;
				continue;
			}
			if (!conn[s]) conn[s] = std::make_unique<Connection>(rq.servers[s], [cancel] { return cancel && cancel->load(); });
			Nntp r = conn[s]->is_open() ? Nntp::Ok : conn[s]->open();
			if (r == Nntp::Ok) r = conn[s]->exists(*id);
			if (r == Nntp::Stopped) return Exists::Unknown;
			there = r == Nntp::Ok;
			if (!there && r != Nntp::NotFound) {
				dead[s] = true;
				sure = false;
				dlog("usenet: testing: server %zu: %s", s + 1, conn[s]->error().c_str());
			}
		}
		if (there) found++;
		else if (!sure) return Exists::Unknown;
		// Without its first article the video does not open; with two of a dozen gone it would stop on the way.
		else if (id == ask[0] || ++missing >= 2) return Exists::No;
	}
	return found > 0 ? Exists::Yes : Exists::No;
}

}  // namespace usenet
