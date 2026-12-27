// One connection to a Usenet provider (NNTP, over TLS or plain). The connection itself is libcurl's: name lookup,
// sockets, TLS and certificates then work on the console exactly as they do for the app's web requests.
#pragma once

#include <functional>
#include <string>

namespace usenet {

struct Server {
	std::string host, user, pass;
	int port = 119;
	bool tls = false;
	int connections = 4;
};

// "nntps://user:pass@host:563/20", as Stremio addons give it: user and password percent-encoded, connections last.
bool parse_server(const std::string& url, Server* out);

enum class Nntp {
	Ok,
	NotFound,  // the provider does not have this article
	Refused,   // signing in was refused; see error()
	Busy,      // too many connections
	Failed,    // the connection failed or was closed
	Stopped    // the caller wants to stop
};

class Connection {
public:
	Connection(const Server& server, std::function<bool()> stop) : server_(server), stop_(std::move(stop)) {}
	~Connection() { close(); }
	Connection(const Connection&) = delete;
	Connection& operator=(const Connection&) = delete;

	Nntp open();  // connects and signs in
	void close();
	bool is_open() const { return curl_ != nullptr; }

	// The article's body as sent (yenc_decode reads it), without the final "." line.
	Nntp body(const std::string& id, std::string* out);
	Nntp exists(const std::string& id);
	// The server's last answer to a request for an article.
	const std::string& answer() const { return answer_; }
	// What went wrong, for messages. Never holds the user name or the password.
	const std::string& error() const { return error_; }

private:
	std::string answer_;
	bool names_ids_ = false;  // its answers name the article asked for
	Nntp send(const std::string& line);
	Nntp receive(double deadline);  // more bytes into in_
	Nntp reply(int* code, std::string* text);
	Nntp command(const std::string& line, int* code, std::string* text);
	Nntp fail(const std::string& why);

	Server server_;
	std::function<bool()> stop_;
	void* curl_ = nullptr;
	std::string in_;  // received, not used yet
	std::string error_;
};

}  // namespace usenet
