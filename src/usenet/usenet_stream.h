// The player's input for a video on Usenet: an AVIOContext over it, at "usenet://<number>". open() finds the video
// (it takes a few seconds: for a worker thread) and gives that address, which holds none of the account's details and
// can go to the log.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct AVIOContext;

namespace usenet {
class Release;
}

class UsenetStream {
public:
	static bool is_url(const std::string& url) { return url.compare(0, 9, "usenet://") == 0; }

	// Gets the NZB and opens the release. `servers` as the addon sent them ("nntps://user:pass@host:563/20").
	// Returns the address to play, or "" with *error ("cancelled" when *cancel was set).
	static std::string open(const std::string& nzb_url, const std::vector<std::string>& servers, int season, int episode,
	                        const std::vector<std::string>& must_include, const std::atomic<bool>* cancel, std::string* error);
	// Whether the providers have it, without opening it. *stop is set when the indexer will not give more NZBs.
	enum class There { Yes, No, Unknown };
	static There exists(const std::string& nzb_url, const std::vector<std::string>& servers, int season, int episode,
	                    const std::atomic<bool>* cancel, bool* stop);
	// An opened address that will not be played after all.
	static void discard(const std::string& url);

	static AVIOContext* open_avio(const std::string& url, const std::atomic<bool>* abort, std::string* error);
	static bool is_ours(AVIOContext* pb);
	static UsenetStream* of(AVIOContext* pb);
	static void close_avio(AVIOContext** pb);

	// The first bytes of the file, without moving (waits for them).
	std::string peek(size_t n);
	std::string failure() const;

	int read(uint8_t* buf, int n);
	int64_t seek(int64_t offset, int whence);

private:
	UsenetStream() = default;
	std::shared_ptr<usenet::Release> r_;
	int64_t size_ = 0, pos_ = 0;
	const std::atomic<bool>* abort_ = nullptr;
};
