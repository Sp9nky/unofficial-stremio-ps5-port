// A stand-in for the console's payload loader: it takes the program and the question, then answers as each case says.
#include "helper_link.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <functional>
#include <thread>

static int bad = 0;
static void check(bool ok, const std::string& what) {
	printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
	bad += !ok;
}

struct Loader {
	int fd = -1, port = 0, calls = 0;
	std::string got;
	std::thread t;
	// `answer(n)` for the n-th connection: "" closes without a word, "[..." is the loader's own message, "-" never starts
	// the helper, "~" starts it and says nothing; anything else is what the helper answers to the question.
	Loader(size_t program, size_t question, int connections, std::function<std::string(int)> answer, size_t reads_too_much = 0) {
		fd = socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		socklen_t n = sizeof(a);
		bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
		listen(fd, 4);
		getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n);
		port = ntohs(a.sin_port);
		t = std::thread([=, this] {
			for (int i = 0; i < connections; i++) {
				const int c = accept(fd, nullptr, nullptr);
				if (c < 0) return;
				calls++;
				const auto take = [&](size_t want) {
					std::string all;
					char b[4096];
					while (all.size() < want) {
						const ssize_t k = recv(c, b, std::min(sizeof(b), want - all.size()), 0);
						if (k <= 0) break;
						all.append(b, size_t(k));
					}
					return all;
				};
				const std::string text = answer(i);
				got = take(program);
				if (reads_too_much) {
					usleep(100 * 1000);
					std::string lost(reads_too_much, 0);
					(void)recv(c, &lost[0], lost.size(), MSG_DONTWAIT);
				}
				if (text == "-") sleep(2);
				else if (text.empty() || text[0] == '[') helper::send_all(c, text.data(), text.size());
				else {
					helper::send_all(c, "hello\n", 6);
					got += take(question);
					if (text == "~") sleep(2);
					else helper::send_all(c, text.data(), text.size());
				}
				close(c);
			}
		});
	}
	~Loader() {
		shutdown(fd, SHUT_RDWR);
		close(fd);
		t.join();
	}
};

int main() {
	std::signal(SIGPIPE, SIG_IGN);
	const std::string elf(300000, 'E'), question = "SXF1\nPPSA77711\n";
	const auto run = [&](int connections, std::function<std::string(int)> answer, std::string* why, int* calls, size_t too_much = 0) {
		Loader l(elf.size(), question.size(), connections, answer, too_much);
		const int fd = helper::ask(elf, question, "saved", why, l.port, 1, 50);
		if (fd >= 0) close(fd);
		*calls = l.calls;
		if (fd >= 0) check(l.got == elf + question, "  the program and the question arrived whole");
		return fd >= 0;
	};
	std::string why;
	int n = 0;
	check(run(1, [](int) { return "saved\n"; }, &why, &n) && n == 1, "answers at once");
	check(run(1, [](int) { return "\x1b[1mhello from the loader\nsaved\n"; }, &why, &n) && n == 1, "a loader that talks first");
	check(run(2, [](int i) { return i ? "saved\n" : ""; }, &why, &n) && n == 2, "ends without a word once: started again");
	check(!run(2, [](int) { return ""; }, &why, &n) && n == 2 && why.find("could not run") != std::string::npos && why.find("jailbreak") != std::string::npos,
	      "never runs: " + why);
	check(!run(2, [](int) { return std::string("[elfldr.elf] Error spawning payload\n\r\0", 38); }, &why, &n) && n == 2 &&
	          why.find("\"[elfldr.elf] Error spawning payload\"") != std::string::npos, "the loader says why: " + why);
	check(run(1, [](int) { return "saved\n"; }, &why, &n, 9) && n == 1, "a loader that reads too much does not swallow the question");
	check(run(2, [](int i) { return i ? "saved\n" : "-"; }, &why, &n) && n == 2, "never started the first time: started again");
	check(!run(1, [](int) { return "fail The app's folder was not found.\n"; }, &why, &n) && n == 1 && why == "The app's folder was not found.",
	      "the helper's own reason, not tried again");
	check(!run(1, [](int) { return "~"; }, &why, &n) && n == 1 && why.find("did not answer") != std::string::npos, "started but silent: not started twice: " + why);
	check(!run(2, [](int) { return "-"; }, &why, &n) && n == 2 && why.find("could not run") != std::string::npos, "never started: " + why);
	check(helper::ask(elf, question, "saved", &why, 1, 1, 50) < 0 && why.find("not running") != std::string::npos, "no loader: " + why);
	check(helper::ask("", question, "saved", &why, 1, 1, 50) < 0 && why.find("missing") != std::string::npos, "no helper in the app");
	printf(bad ? "helper: %d FAILED\n" : "helper: all checks passed\n", bad);
	return bad != 0;
}
