// Talking to the update helper (updater/main.cpp), which the console's payload loader runs: the app sends the program and
// a question to the loader's port, and the answers come back over the same connection. Test: tools/tests/run_helper_test.sh.
#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <string>

#include "util.h"

namespace helper {

const int kLoaderPort = 9021;
const char* const kAdvice = " Restart the console, run your jailbreak again and try once more.";

inline bool send_all(int fd, const void* data, size_t size) {
	const char* p = static_cast<const char*>(data);
	while (size > 0) {
		const ssize_t n = send(fd, p, size, 0);
		if (n <= 0) return false;
		p += n;
		size -= size_t(n);
	}
	return true;
}

// False at the end of the connection (errno 0), or when nothing came in time.
inline bool read_line(int fd, std::string* out) {
	out->clear();
	for (;;) {
		char c;
		errno = 0;
		if (recv(fd, &c, 1, 0) <= 0) return false;
		if (c == '\n') return true;
		if (out->size() > 600) return false;
		*out += c;
	}
}

// Starts the helper, asks, and waits for the answer `expect`. The connection, or -1 and why. A helper that ends without
// a word, or that the loader could not start, is started once more: it does nothing to the console before it is told to.
inline int ask(const std::string& program, const std::string& question, const std::string& expect, std::string* why, int port = kLoaderPort,
               int wait_s = 60, int pause_ms = 2000) {
	if (program.size() < 64) {
		*why = "The update helper is missing from the app.";
		return -1;
	}
	for (int attempt = 0; attempt < 2; attempt++) {
		if (attempt) usleep(useconds_t(pause_ms) * 1000);
		const int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0) {
			*why = "No network connection could be opened.";
			return -1;
		}
		timeval tv{wait_s, 0};
		setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
		sockaddr_in to{};
		to.sin_family = AF_INET;
		to.sin_port = htons(uint16_t(port));
		to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (connect(fd, reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0) {
			close(fd);
			*why = std::string("The payload loader (port 9021) is not running.") + kAdvice;
			return -1;
		}
		// The loader reads the program, then hands the rest of this connection to it. When it gives up on the way it says
		// why, so the answer is read also when not everything could be sent.
		bool sent = send_all(fd, program.data(), program.size());
		std::string line, said;
		bool late = false, started = false;
		// The question waits for the helper's "hello": a loader that reads too much would swallow its beginning. The second
		// time it goes along at once, for a loader that wants it so.
		const timeval greet{wait_s < 10 ? wait_s : 10, 0};
		if (!attempt)
			setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &greet, sizeof(greet));
		else
			sent = sent && send_all(fd, question.data(), question.size());
		for (int i = 0; i < 20; i++) {
			const bool more = read_line(fd, &line);
			if (!more) late = errno == EAGAIN || errno == EWOULDBLOCK;
			if (more && line == expect) return fd;
			if (more && line == "hello") {
				started = true;
				if (!attempt) {
					setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
					sent = sent && send_all(fd, question.data(), question.size());
				}
				continue;
			}
			if (more && starts_with(line, "fail ")) {
				close(fd);
				*why = line.substr(5);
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
		*why = (!said.empty() ? "The payload loader said \"" + said.substr(0, 60) + "\"." :
		        started       ? "The helper program did not answer." :
		                        "The payload loader could not run the helper program.") + std::string(kAdvice);
		if (late && (started || attempt)) break;  // it may still be busy
	}
	return -1;
}

}  // namespace helper
