// Talking to the update helper (updater/main.cpp), which the console's payload loader runs: the app sends the program and
// a question to the loader's port, and the answers come back over the same connection. Test: tools/tests/run_helper_test.sh.
#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <string>

#include "util.h"

namespace helper {

const int kLoaderPort = 9021;
const char* const kAdvice = " Restart the console, run your jailbreak again and try once more.";

// Waits until the socket can be read or written. False with EAGAIN when the time is up. Every wait goes through here: a PS5
// title accepts SO_RCVTIMEO and SO_SNDTIMEO but does not keep them.
inline bool ready(int fd, short what, int seconds) {
	pollfd pf{fd, what, 0};
	const int n = fd < 0 ? -1 : poll(&pf, 1, seconds * 1000);  // poll would sit out the time for a socket that is not there
	if (n == 0) errno = EAGAIN;
	return n > 0;
}

inline bool send_all(int fd, const void* data, size_t size, int seconds = 60) {
	const char* p = static_cast<const char*>(data);
	while (size > 0) {
		if (!ready(fd, POLLOUT, seconds)) return false;
		const ssize_t n = send(fd, p, size < 2048 ? size : 2048, 0);  // no more than there is surely room for, or it would wait
		if (n <= 0) return false;
		p += n;
		size -= size_t(n);
	}
	return true;
}

// False at the end of the connection (errno 0), or with EAGAIN when nothing came in time.
inline bool read_line(int fd, std::string* out, int seconds = 60) {
	out->clear();
	for (;;) {
		char c;
		if (!ready(fd, POLLIN, seconds)) return false;
		errno = 0;
		if (recv(fd, &c, 1, 0) <= 0) return false;
		if (c == '\n') return true;
		if (out->size() > 600) return false;
		*out += c;
	}
}

// Why there was no answer.
struct No {
	std::string why;       // for the user, with what to do about it
	bool refused = false;  // the helper runs and said no itself
};

// Starts the helper, asks once it says "hello", and waits for the answer `expect` ("hello" itself only looks whether it
// starts). The connection, or -1 and why. A helper that ends without a word, which is also how one ends that does not
// know the console's firmware, is started once more: it does nothing to the console before it is told to. A loader
// without a sign of life is not asked again: it serves one caller at a time and can wait for its last one for good.
inline int ask(const std::string& program, const std::string& question, const std::string& expect, No* no, int port = kLoaderPort,
               int start_s = 10, int answer_s = 60, int pause_ms = 2000) {
	*no = No();
	if (program.size() < 64) {
		no->why = "The update helper is missing from the app.";
		return -1;
	}
	for (int attempt = 0; attempt < 2; attempt++) {
		if (attempt) usleep(useconds_t(pause_ms) * 1000);
		const int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0) {
			no->why = "No network connection could be opened.";
			return -1;
		}
		sockaddr_in to{};
		to.sin_family = AF_INET;
		to.sin_port = htons(uint16_t(port));
		to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0) {
			close(fd);
			no->why = std::string("The payload loader (port 9021) is not running.") + kAdvice;
			return -1;
		}
		// The loader reads the program, then hands the rest of this connection to it. When it gives up on the way it says
		// why, so the answer is read also when not everything could be sent.
		errno = 0;
		const bool sent = send_all(fd, program.data(), program.size(), start_s);
		bool late = !sent && errno == EAGAIN, started = false;
		std::string line, said;
		for (int i = 0; i < 20 && !late; i++) {
			const bool more = read_line(fd, &line, started ? answer_s : start_s);
			if (!more) late = errno == EAGAIN;
			if (more && line == expect) return fd;
			if (more && line == "hello") {
				started = true;
				send_all(fd, question.data(), question.size());
				continue;
			}
			if (more && starts_with(line, "fail ")) {
				close(fd);
				no->why = line.substr(5);
				no->refused = true;
				return -1;
			}
			std::string text;  // the loader's, as "[elfldr.elf] Error spawning payload"
			for (const char c : line)
				if (c >= ' ' && c <= '~') text += c;
			if (!trim(text).empty()) said = trim(text);
			if (!more) break;
		}
		close(fd);
		dlog("helper: try %d: %s%s%s%s", attempt + 1, late ? "no answer in time" : "closed without an answer", started ? "" : ", never started", sent ? "" : ", not all was sent",
		     said.empty() ? "" : (", said: " + said).c_str());
		no->why = (!said.empty() ? "The payload loader said \"" + said.substr(0, 60) + "\"." :
		           started       ? "The update helper did not answer." :
		           late          ? "The payload loader does not react." :
		                           "The update helper does not start on this console.") + std::string(kAdvice);
		if (late) break;
	}
	return -1;
}

}  // namespace helper
