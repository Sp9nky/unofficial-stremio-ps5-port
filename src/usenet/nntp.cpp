#include "nntp.h"

#include <curl/curl.h>
#include <poll.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "../http.h"
#include "../util.h"

namespace usenet {
namespace {

const double kTimeout = 25;             // seconds without an answer
const size_t kMaxArticle = 32u << 20;  // an article is about 0.7 MB; far more is not one

std::string percent_decode(const std::string& s) {
	std::string out;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
			out += char(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
			i += 2;
		} else out += s[i];
	}
	return out;
}

// Both go into a command line: a line end inside would start a command of its own.
bool one_line(const std::string& s) { return s.find_first_of(std::string("\r\n\0", 3)) == std::string::npos; }

int on_progress(void* self, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
	return (*static_cast<std::function<bool()>*>(self))() ? 1 : 0;
}

}  // namespace

bool parse_server(const std::string& url, Server* out) {
	Server s;
	size_t i;
	const std::string l = lower(url.substr(0, 8));
	if (starts_with(l, "nntps://")) {
		s.tls = true;
		s.port = 563;
		i = 8;
	} else if (starts_with(l, "nntp://")) i = 7;
	else return false;
	std::string rest = url.substr(i);
	const size_t at = rest.rfind('@');
	if (at != std::string::npos) {
		const std::string auth = rest.substr(0, at);
		rest = rest.substr(at + 1);
		const size_t colon = auth.find(':');
		s.user = percent_decode(auth.substr(0, colon));
		if (colon != std::string::npos) s.pass = percent_decode(auth.substr(colon + 1));
	}
	const size_t slash = rest.find('/');
	if (slash != std::string::npos) {
		const int n = atoi(rest.c_str() + slash + 1);
		if (n > 0) s.connections = n;
		rest = rest.substr(0, slash);
	}
	const size_t colon = rest.find(':');
	if (colon != std::string::npos) {
		s.port = atoi(rest.c_str() + colon + 1);
		rest = rest.substr(0, colon);
	}
	s.host = rest;
	if (s.host.empty() || s.port <= 0 || s.port > 65535 || !one_line(s.user) || !one_line(s.pass)) return false;
	for (unsigned char c : s.host)
		if (!isalnum(c) && c != '.' && c != '-' && c != '_') return false;
	*out = s;
	return true;
}

Nntp Connection::fail(const std::string& why) {
	error_ = why;
	close();
	return Nntp::Failed;
}

void Connection::close() {
	if (curl_) curl_easy_cleanup(static_cast<CURL*>(curl_));
	curl_ = nullptr;
	in_.clear();
}

Nntp Connection::open() {
	close();
	names_ids_ = false;
	error_.clear();
	CURL* c = curl_easy_init();
	if (!c) return fail("curl_easy_init failed");
	char errbuf[CURL_ERROR_SIZE] = {0};
	// "https" only makes curl set up TLS; with CONNECT_ONLY it sends nothing of its own after that.
	const std::string url = (server_.tls ? "https://" : "http://") + server_.host + ":" + std::to_string(server_.port);
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_CONNECT_ONLY, 1L);
	curl_easy_setopt(c, CURLOPT_PROXY, "");
	curl_easy_setopt(c, CURLOPT_SSL_ENABLE_ALPN, 0L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_IPRESOLVE, CURL_IPRESOLVE_V4);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
	curl_easy_setopt(c, CURLOPT_TCP_NODELAY, 1L);
	curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &stop_);
	if (!http_ca_bundle().empty() && file_exists(http_ca_bundle()))
		curl_easy_setopt(c, CURLOPT_CAINFO, http_ca_bundle().c_str());
	http_setup_handle(c);
	const CURLcode rc = curl_easy_perform(c);
	curl_easy_setopt(c, CURLOPT_ERRORBUFFER, nullptr);  // it is about to go out of scope
	curl_ = c;
	if (rc != CURLE_OK) {
		fail(errbuf[0] ? errbuf : curl_easy_strerror(rc));
		return stop_() ? Nntp::Stopped : Nntp::Failed;
	}

	int code = 0;
	std::string text;
	Nntp r = reply(&code, &text);
	if (r != Nntp::Ok) return r;
	const auto refused = [&](const char* what) {
		const std::string l = lower(text);
		const bool busy = code == 400 || l.find("connection") != std::string::npos || l.find("too many") != std::string::npos || l.find("limit") != std::string::npos;
		fail((busy ? "too many connections (" : std::string(what) + " (") + std::to_string(code) + ")");
		return busy ? Nntp::Busy : Nntp::Refused;
	};
	if (code != 200 && code != 201) return refused("the server turned the connection away");
	if (!server_.user.empty()) {
		if ((r = command("AUTHINFO USER " + server_.user, &code, &text)) != Nntp::Ok) return r;
		if (code == 381 && (r = command("AUTHINFO PASS " + server_.pass, &code, &text)) != Nntp::Ok) return r;
		if (code != 281) return refused("the server refused the user name or password");
	}
	return Nntp::Ok;
}

Nntp Connection::send(const std::string& line) {
	if (!curl_) return Nntp::Failed;
	const std::string out = line + "\r\n";
	const double deadline = now_seconds() + kTimeout;
	size_t done = 0;
	while (done < out.size()) {
		size_t n = 0;
		const CURLcode rc = curl_easy_send(static_cast<CURL*>(curl_), out.data() + done, out.size() - done, &n);
		if (rc == CURLE_OK) {
			done += n;
			continue;
		}
		if (rc != CURLE_AGAIN) return fail("the connection was closed");
		if (stop_()) return Nntp::Stopped;
		if (now_seconds() > deadline) return fail("the server stopped answering");
		curl_socket_t s = CURL_SOCKET_BAD;
		curl_easy_getinfo(static_cast<CURL*>(curl_), CURLINFO_ACTIVESOCKET, &s);
		struct pollfd pf = {s, POLLOUT, 0};
		poll(&pf, 1, 100);
	}
	return Nntp::Ok;
}

Nntp Connection::receive(double deadline) {
	char buf[32768];
	for (;;) {
		if (stop_()) return Nntp::Stopped;
		size_t n = 0;
		const CURLcode rc = curl_easy_recv(static_cast<CURL*>(curl_), buf, sizeof(buf), &n);
		if (rc == CURLE_OK) {
			if (n == 0) return fail("the server closed the connection");
			in_.append(buf, n);
			return Nntp::Ok;
		}
		if (rc != CURLE_AGAIN) return fail("the connection was lost");
		if (now_seconds() > deadline) return fail("the server stopped answering");
		curl_socket_t s = CURL_SOCKET_BAD;
		curl_easy_getinfo(static_cast<CURL*>(curl_), CURLINFO_ACTIVESOCKET, &s);
		struct pollfd pf = {s, POLLIN, 0};
		poll(&pf, 1, 100);
	}
}

Nntp Connection::reply(int* code, std::string* text) {
	const double deadline = now_seconds() + kTimeout;
	size_t nl;
	while ((nl = in_.find('\n')) == std::string::npos) {
		if (in_.size() > 8192) return fail("not a Usenet server");
		const Nntp r = receive(deadline);
		if (r != Nntp::Ok) return r;
	}
	*text = trim(in_.substr(0, nl));
	in_.erase(0, nl + 1);
	*code = atoi(text->c_str());
	if (*code < 100 || *code > 599) return fail("not a Usenet server");
	return Nntp::Ok;
}

Nntp Connection::command(const std::string& line, int* code, std::string* text) {
	const Nntp r = send(line);
	return r == Nntp::Ok ? reply(code, text) : r;
}

Nntp Connection::exists(const std::string& id) {
	int code = 0;
	std::string text;
	const Nntp r = command("STAT <" + id + ">", &code, &text);
	if (r != Nntp::Ok) return r;
	if (code == 223) return Nntp::Ok;
	if (code == 430 || code == 423 || code == 420) return Nntp::NotFound;
	return fail("the server answered " + std::to_string(code));
}

Nntp Connection::body(const std::string& id, std::string* out) {
	int code = 0;
	std::string text;
	Nntp r = command("BODY <" + id + ">", &code, &text);
	if (r != Nntp::Ok) return r;
	answer_ = text.substr(0, text.find('<')).substr(0, 80);
	if (code == 430 || code == 423 || code == 420) return Nntp::NotFound;
	if (code != 222) return fail("the server answered " + std::to_string(code));
	// The answer to another request: everything after it on this connection would be wrong too. Some servers never name
	// the article, or not as asked, so only one that has done so is held to it.
	if (text.find("<" + id + ">") != std::string::npos) names_ids_ = true;
	else if (names_ids_ && text.find('<') != std::string::npos) return fail("the server sent another article than the one asked for");
	size_t from = 0;
	double deadline = now_seconds() + kTimeout;
	for (;;) {
		// The end is a line with a single dot.
		size_t end = std::string::npos, len = 0;
		if (in_.compare(0, 3, ".\r\n") == 0) {
			end = 0;
			len = 3;
		} else {
			const size_t p = in_.find("\r\n.\r\n", from);
			if (p != std::string::npos) {
				end = p + 2;
				len = 3;
			}
		}
		if (end != std::string::npos) {
			out->assign(in_, 0, end);
			in_.erase(0, end + len);
			return Nntp::Ok;
		}
		if (in_.size() > kMaxArticle) return fail("an article without an end");
		from = in_.size() > 4 ? in_.size() - 4 : 0;
		if ((r = receive(deadline)) != Nntp::Ok) return r;
		deadline = now_seconds() + kTimeout;
	}
}

}  // namespace usenet
