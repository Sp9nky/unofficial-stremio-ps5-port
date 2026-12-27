// A Usenet release being played: finds the video among the files of an NZB (as a file of its own, cut in pieces, or
// stored in RAR volumes) and reads any part of it, downloading the articles just ahead of the reader over several
// connections.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../small_thread.h"
#include "nntp.h"
#include "nzb.h"
#include "rar.h"
#include "yenc.h"

namespace usenet {

struct Request {
	std::vector<Server> servers;  // in order of preference; the later ones are asked for what the first do not have
	int season = -1, episode = -1;
	std::vector<std::string> must_include;  // regexes the file's name must match
};

class Release {
public:
	Release() = default;
	~Release();
	Release(const Release&) = delete;
	Release& operator=(const Release&) = delete;

	// Finds the video and checks that the provider has it. Blocking. False with *error, "cancelled" when *cancel
	// was set.
	bool open(const std::string& nzb, const Request& request, const std::atomic<bool>* cancel, std::string* error);

	const std::string& name() const { return name_; }
	int64_t size() const { return locked_ ? plain_size_ : size_; }

	// Up to n bytes at pos: how many, 0 at the end, -1 when it failed (see failure()) or *abort was set.
	int read(int64_t pos, uint8_t* buf, int n, const std::atomic<bool>* abort);
	std::string failure() const;
	void stop();  // the threads end soon after; reads fail

private:
	using Key = std::pair<int, int>;  // file, segment
	struct File {
		NzbFile nzb;
		std::string name;
		int64_t part = 0;   // bytes in each piece but the last; 0 until known
		int64_t size = -1;  // -1 until an article of it has arrived
	};
	struct Article {
		enum State { Empty, Busy, Ready, Missing } state = Empty;
		uint32_t absent = 0;  // bit per server that does not have it
		int bad = 0;          // times it arrived damaged
		int other = 0;        // times another article came in its place
		double again_at = 0;  // when to ask again after that
		int64_t begin = 0;
		std::shared_ptr<const std::vector<uint8_t>> data;
		uint64_t used = 0;
	};
	struct Check {  // "is this article there?"
		Key key;
		uint32_t absent = 0;
		int state = 0;  // 0 waiting, 1 asking, 2 there (or unknown), 3 absent
	};
	struct Extent {  // a run of the video's bytes in one of the files
		int64_t at, len;
		int file;
		int64_t off;
	};
	struct Live {
		int up = 0;          // open connections
		int failures = 0;    // attempts in a row that failed
		bool ever = false;   // one has worked
		bool dead = false;   // no use: refused, or never reachable
		std::string error;
	};
	struct Set {  // files that belong together: volumes of an archive, or one file
		enum Kind { Video, Rar, Split } kind = Video;
		std::string base;
		std::map<int, int> parts;  // volume -> file
		int64_t bytes = 0;
	};
	struct Entry {  // a file inside an archive
		RarBlock block;
		int volume = 0;
	};

	// Threads
	void worker(int server, bool first);
	bool can_ask(uint32_t absent, int server) const;
	bool settled(uint32_t absent) const;  // no server left to ask
	bool pick(int server, Key* key, bool* check, size_t* check_index);
	bool arrived(const Key& key, const std::string& raw, int server);
	void trim_cache();
	bool stopping(const std::atomic<bool>* abort) const { return stop_ || (abort && *abort) || (cancel_ && *cancel_); }

	// Reading the files of the NZB
	std::shared_ptr<const std::vector<uint8_t>> article(std::unique_lock<std::mutex>& lock, const Key& key, int64_t* begin,
	                                                    const std::atomic<bool>* abort);
	void want(const std::vector<Key>& keys);
	bool raw_read(int file, int64_t off, void* buf, size_t n);
	void follow(int64_t pos);
	int read_stored(int64_t pos, uint8_t* buf, int n, const std::atomic<bool>* abort);  // as it is on Usenet
	const Extent* extent_at(int64_t pos) const;

	// Finding the video
	bool choose(const Request& rq, Set* out, std::string* error);
	bool identify(std::vector<Set>* sets, std::string* error);
	bool map_split(const Set& set, std::string* error);
	bool map_rar(const Set& set, const Request& rq, std::string* error);
	bool lay_out(const std::vector<int>& vols, const Entry& e, std::vector<Extent>* out, int* end_volume, int64_t* end_off, std::string* error);
	const RarBlock* volume_head(const std::vector<int>& vols, int v);
	bool unlock(const std::vector<Extent>& map, const RarBlock& b, bool video, RarKey* key);
	std::string no_password() const;
	bool check_health(std::string* error);
	bool give_up(std::string* error, const std::string& why);
	std::string gone();  // why the articles asked for did not come

	mutable std::mutex m_;
	std::condition_variable cv_;
	std::vector<SmallThread> threads_;
	std::vector<Server> servers_;
	std::vector<Live> live_;
	bool stop_ = false;
	const std::atomic<bool>* cancel_ = nullptr;  // only during open()

	std::vector<File> files_;
	std::map<Key, Article> articles_;
	std::deque<Key> urgent_;
	std::vector<Check> checks_;
	std::vector<Key> window_;  // what comes next for the reader, in order
	std::set<Key> in_window_;
	int64_t window_at_ = -1;  // where the window starts (article boundary), -1 none
	int64_t window_until_ = -1;
	uint64_t clock_ = 0;
	int64_t cached_ = 0;
	std::set<Key> holes_;
	std::string failure_;
	int misplaced_ = 0;  // articles used although they are not the piece they should be
	int refused_ = 0, unreadable_ = 0, arrived_ = 0;  // articles: not there, not yEnc or damaged, good

	std::map<int, RarBlock> heads_;  // volume -> its first file header
	int rar_ = 0;
	RarKeys keys_;
	std::map<int, RarHeaders> headers_;  // file -> whether its headers are locked

	std::vector<Extent> extents_;
	int64_t size_ = 0;  // with the padding, when locked
	bool locked_ = false;
	RarKey key_;
	int64_t plain_size_ = 0;
	int64_t tail_at_ = -1;  // the 16 stored bytes before the reader, which the next ones are decrypted with
	uint8_t tail_[16] = {0};
	std::string name_;
	int64_t speed_bytes_ = 0;
	double speed_at_ = 0;
};

// Whether the providers have a release, by asking for a dozen of its articles over one connection (a second or two).
enum class Exists { Yes, No, Unknown };
Exists exists(const std::string& nzb, const Request& request, const std::atomic<bool>* cancel);

// Is it the episode asked for? By the usual forms: S01E02, 1x02.
bool names_episode(const std::string& name, int season, int episode);

}  // namespace usenet
