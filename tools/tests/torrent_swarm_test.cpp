// How soon the torrent engine finds people and gets what the player waits for, against the pretend swarm of mock_swarm.py.
// The groups of checks run as programs of their own, next to each other (run_torrent_swarm_test.sh).
#include <unistd.h>

// A router search that takes three seconds and finds nothing, as most do (HAVE_UPNP, with empty headers).
struct UPNPDev {};
struct UPNPUrls {
	char* controlURL;
};
struct IGDdatas {
	struct {
		char servicetype[8];
	} first;
};
static UPNPDev* upnpDiscover(int, const char*, const char*, int, int, unsigned char, int*) {
	sleep(3);
	return nullptr;
}
static void freeUPNPDevlist(UPNPDev*) {}
static int UPNP_GetValidIGD(UPNPDev*, UPNPUrls*, IGDdatas*, char*, int) { return 0; }
static void FreeUPNPUrls(UPNPUrls*) {}
static int UPNP_AddPortMapping(const char*, const char*, const char*, const char*, const char*, const char*, const char*, const char*, const char*) { return 1; }
static int UPNP_DeletePortMapping(const char*, const char*, const char*, const char*, const char*) { return 1; }
static const char* strupnperror(int) { return ""; }

#include "../../src/torrent/engine.cpp"

#include <fstream>

namespace {

int g_bad = 0;
void check(bool ok, const std::string& what, const std::string& seen) {
	printf("%s  %s (%s)\n", ok ? "ok  " : "FAIL", what.c_str(), seen.c_str());
	fflush(stdout);
	g_bad += !ok;
}
std::string num(double v, const char* unit = " s") {
	char b[40];
	snprintf(b, sizeof(b), "%.1f%s", v, unit);
	return b;
}

std::map<std::string, std::string> g_env;
std::string web(const std::string& path) { return "http://127.0.0.1:" + g_env["web"] + "/" + path; }
std::string udp(const std::string& name) { return "udp://127.0.0.1:" + g_env[name] + "/announce"; }

bt::Engine& engine() { return bt::Engine::get(); }

// Nothing here asks the real trackers or the real DHT.
void offline(const std::string& tracker, const std::string& node_port = "9") {
	static std::string t, ip, port;
	t = tracker, ip = g_env["ip"], port = node_port;
	for (auto& d : bt::kDefaultTrackers) d = t.c_str();
	for (auto& h : bt::kDhtBootstrap) h[0] = ip.c_str(), h[1] = port.c_str();
}

template <typename F>
double seconds_until(double limit, F f) {
	const double from = now_seconds();
	while (now_seconds() - from < limit) {
		if (f()) return now_seconds() - from;
		usleep(5000);
	}
	return limit;
}

// What the trackers told: addresses that are only made up.
bool knows(const std::string& hash, const char* ip) {
	std::lock_guard<std::mutex> lock(bt::impl().mu);
	auto t = bt::find_locked(hash);
	in_addr a{};
	inet_pton(AF_INET, ip, &a);
	return t && std::any_of(t->known.begin(), t->known.end(), [&](auto& k) { return bt::key_ip(k.first) == ntohl(a.s_addr); });
}

const char* kFilm = "00112233445566778899aabbccddeeff00112233";
const char* kOther = "ff112233445566778899aabbccddeeff00112233";

// ---- finding people ----

void trackers() {
	offline(udp("udp"));
	engine().start(kFilm, {udp("dead0"), udp("dead1"), udp("dead2"), web("hang/announce"), web("shy/announce"), web("any/announce"), udp("udp")});
	const double u = seconds_until(8, [] { return knows(kFilm, "192.0.2.201"); });
	check(u < 1, "trackers that never answer do not hold up the others, UDP", num(u));
	const double a = seconds_until(8, [] { return knows(kFilm, "192.0.2.3"); });
	check(u + a < 1.5, "... nor over the web", num(u + a));
	const double b = seconds_until(4, [] { return knows(kFilm, "192.0.2.4"); });
	check(b < 1, "a tracker that turns browsers away answers us", num(b));
}

void router() {
	offline(udp("udp"));
	engine().start(kFilm, {});
	const double t = seconds_until(8, [] { return knows(kFilm, "192.0.2.201"); });
	check(t < 1, "the search for a router does not hold up the trackers", num(t));
}

void change() {
	// Another film while the search for a router is still on: the screen asks for these numbers all the time, and may never wait.
	offline(udp("udp"));
	engine().start(kFilm, {});
	usleep(300 * 1000);
	engine().start(kOther, {});
	double slowest = 0;
	for (const double from = now_seconds(); now_seconds() - from < 3.5;) {
		const double ask = now_seconds();
		engine().stats(kOther);
		slowest = std::max(slowest, now_seconds() - ask);
		usleep(10000);
	}
	check(slowest < 0.2, "choosing another film does not freeze the app", num(slowest));
}

void tries() {
	// More addresses than can be tried at once, none of which answers.
	auto t = std::make_shared<bt::Torrent>();
	t->hex = "tries";
	const double now = now_seconds();
	std::vector<sockaddr_in> v;
	for (int i = 0; i < 400; i++) {
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(0xC0000201u + uint32_t(i % 250));
		a.sin_port = htons(uint16_t(9000 + i));
		v.push_back(a);
	}
	bt::add_candidates(t.get(), v);
	const auto trying = [&] { return int(std::count_if(t->peers.begin(), t->peers.end(), [](auto& p) { return p->state == bt::Peer::Connecting && !p->dead; })); };
	bt::upkeep(t.get(), now);
	const int few = trying();
	if (few == 0) return void(puts("skip  connection tries: no network"));
	check(few == 150, "many are tried at once while people are few", std::to_string(few));
	bt::upkeep(t.get(), now + 2.6);
	const auto live = [&] { return std::count_if(t->peers.begin(), t->peers.end(), [&](auto& p) { return !p->dead && p->since == now; }); };
	check(live() == 0, "who does not answer makes room after two and a half seconds", std::to_string(live()) + " left");
	for (auto& p : t->peers)
		if (p->fd >= 0) close(p->fd);
	t->peers.clear();
	for (int i = 0; i < 40; i++) {
		auto p = std::make_unique<bt::Peer>();
		p->state = bt::Peer::Active;
		p->since = p->last_data = p->last_send = now + 3;
		t->peers.push_back(std::move(p));
	}
	bt::upkeep(t.get(), now + 3);
	check(trying() == 50, "fewer once enough are connected", std::to_string(trying()));
	for (auto& p : t->peers)
		if (p->fd >= 0) close(p->fd);

	// "added" of a peer exchange message: 198.51.100.9:9
	const std::string pex = "d5:added6:" + std::string("\xc6\x33\x64\x09\x00\x09", 6) + "e";
	bt::on_pex(t.get(), pex.data(), pex.size());
	check(!t->candidates.empty() && ntohl(t->candidates.front().sin_addr.s_addr) == 0xC6336409u, "people others are connected to are tried first", "");
}

void dht() {
	offline(udp("dead0"), g_env["node"]);
	engine().start(g_env["dht"], {});
	std::vector<bt::FileInfo> files;
	std::string error;
	const double t = seconds_until(30, [&] { return engine().stats(g_env["dht"]).known_peers > 0; });
	check(t < 6, "the DHT finds people although most of its nodes are silent", num(t));
	check(engine().wait_metadata(g_env["dht"], files, nullptr, 5, &error) && files.size() == 1, "... who send the list of parts", error);
	std::lock_guard<std::mutex> lock(bt::impl().mu);
	bt::dht_poll(false, now_seconds() + 60);
	std::string saved;
	read_file(bt::impl().data_dir + "/dht.dat", saved);
	check(saved.size() >= 20 + 8 * 6, "its nodes are saved within a minute, for the next start", std::to_string(saved.size()) + " bytes");
}

// ---- not waiting for one person ----

void list() {
	offline(udp("dead0"));
	engine().start(g_env["silent"], {web("silent/announce")});
	std::vector<bt::FileInfo> files;
	std::string error;
	const double from = now_seconds();
	const bool ok = engine().wait_metadata(g_env["silent"], files, nullptr, 20, &error);
	check(ok && now_seconds() - from < 4, "the list of parts comes from someone else when the first one stays silent", num(now_seconds() - from));

	// Our place in the queue starts with "interested": it goes out with the first words, before the list is here.
	auto t = std::make_shared<bt::Torrent>();
	bt::Peer p;
	p.state = bt::Peer::Handshaking;
	p.in = std::string("\x13" "BitTorrent protocol") + std::string("\0\0\0\0\0\x10\0\0", 8) + std::string(20, '\0') + std::string(20, 'x');
	bt::process_input(t.get(), &p, now_seconds());
	check(p.state == bt::Peer::Active && p.out.find(std::string("\0\0\0\1\2", 5)) != std::string::npos, "we ask to be let in right away", "");
}

// Reads like the player; false when a byte is not what it should be.
bool read_right(const std::shared_ptr<bt::Torrent>& t, int id, int64_t pos, int64_t n) {
	static uint8_t buf[256 * 1024];
	while (n > 0) {
		const int k = engine().read(t, id, 0, pos, buf, int(std::min<int64_t>(n, sizeof(buf))), nullptr);
		if (k <= 0) return false;
		for (int i = 0; i < k; i++) {
			const uint64_t v = uint64_t((pos + i) / bt::kBlock) * 0x9E3779B97F4A7C15ull + 1;
			if (buf[i] != uint8_t(v >> (56 - 8 * ((pos + i) % 8)))) return false;
		}
		pos += k, n -= k;
	}
	return true;
}

void parts() {
	offline(udp("dead0"));
	const std::string film = g_env["large"];
	engine().start(film, {web("large/announce")});
	std::vector<bt::FileInfo> files;
	std::string error;
	engine().wait_metadata(film, files, nullptr, 10, &error);
	int id = 0;
	int64_t size = 0;
	auto t = engine().open_reader(film, 0, &id, &size, &error);
	double from = now_seconds();
	bool right = read_right(t, id, 100, 1 << 20);  // of a piece that takes eight seconds
	check(right && now_seconds() - from < 2.5, "the start of a large piece can be read before the rest is here", num(now_seconds() - from));
	from = now_seconds();
	right = read_right(t, id, (40 << 20) + 5000, 1 << 20);
	check(right && now_seconds() - from < 2.5, "... and after a jump into the middle of one", num(now_seconds() - from));
	right = read_right(t, id, (47 << 20), 2 << 20);  // across the end of a piece, the first of them whole by then
	check(right, "every byte is right, in whole pieces and in unfinished ones", "");
	engine().close_reader(t, id);
}

// ---- the order ----

const int64_t kPiece = 256 << 10;
std::unique_ptr<bt::Torrent> film(double now) {
	auto t = std::make_unique<bt::Torrent>();
	t->hex = "order";
	t->plen = kPiece;
	t->npieces = 1000;
	t->total = t->npieces * kPiece;
	t->nslots = 1000;
	t->memory.set_piece_size(kPiece);
	t->have.assign(1000, 0);
	t->ever.assign(1000, 0);
	t->slot_of.assign(1000, -1);
	t->piece_in_slot.assign(1000, -1);
	t->slot_touch.assign(1000, 0);
	t->has_meta = true;
	t->file = 0;
	t->files.push_back({"film", t->total, 0});
	t->readers[1] = 0;
	t->rate_at = t->next_log = now;
	return t;
}
bt::Peer* join(bt::Torrent* t, double now, uint16_t port) {
	auto p = std::make_unique<bt::Peer>();
	p->state = bt::Peer::Active;
	p->has.assign(1000, 1);
	p->has_count = 1000;
	p->am_interested = true;
	p->since = p->last_data = p->last_send = p->choked_since = now;
	p->key = port;
	t->peers.push_back(std::move(p));
	return t->peers.back().get();
}
// One second in which each sent what `bytes` says; whoever sends nothing keeps us out meanwhile.
void second(bt::Torrent* t, double& now, const std::vector<std::pair<bt::Peer*, int64_t>>& bytes, int64_t others = 0) {
	t->bytes_window = others;
	for (auto& b : bytes) b.first->bytes_window = b.second, t->bytes_window += b.second;
	now += 1;
	bt::upkeep(t, now);
}
int64_t place(const bt::Peer::Req& r) { return int64_t(r.piece) * kPiece + r.begin; }
int64_t nearest(bt::Peer* p) {
	int64_t at = 1ll << 40;
	for (auto& r : p->reqs) at = std::min(at, place(r));
	return at;
}

void order() {
	double now = now_seconds();
	{
		auto t = film(now);
		bt::Peer* p = join(t.get(), now, 1);
		p->peer_choking = false;
		p->max_reqs = 200;
		bt::pick(t.get(), p, now);
		const size_t asked = p->reqs.size();
		for (int s = 0; s < 8; s++) second(t.get(), now, {{p, 15000}}, 12000000);
		check(asked == 200 && p->reqs.size() <= 12, "who slows down gives back what they can not send soon", std::to_string(asked) + " -> " + std::to_string(p->reqs.size()) + " asked");
		int held = 0;
		for (auto& a : t->active)
			for (uint8_t n : a.second.asked) held += n;
		check(held == int(p->reqs.size()), "... and the others can have it", std::to_string(held) + " held");
	}
	{
		// 12 MB/s together. What a slow one is asked for should be wanted about when it can be here.
		auto t = film(now);
		bt::Peer *fast = join(t.get(), now, 1), *slow = join(t.get(), now, 2);
		for (int s = 0; s < 4; s++) second(t.get(), now, {{fast, 3000000}, {slow, 40000}}, 9000000);
		slow->peer_choking = fast->peer_choking = false;
		bt::pick(t.get(), slow, now);
		check(!slow->reqs.empty() && nearest(slow) > 4 << 20, "slow people work further ahead", num(double(nearest(slow)) / 1048576, " MB ahead"));
		bt::pick(t.get(), fast, now);
		check(!fast->reqs.empty() && place(fast->reqs[0]) == 0, "... fast ones on what comes next", num(double(nearest(fast)) / 1048576, " MB ahead"));
	}
	{
		// Only slow people have the next piece: then it is theirs after all, or nobody would ever ask for it.
		auto t = film(now);
		bt::Peer *fast = join(t.get(), now, 1), *slow = join(t.get(), now, 2);
		fast->has[0] = 0, fast->has_count--;
		for (int s = 0; s < 4; s++) second(t.get(), now, {{fast, 3000000}, {slow, 40000}}, 9000000);
		slow->peer_choking = fast->peer_choking = false;
		bt::pick(t.get(), slow, now);
		check(nearest(slow) == 0, "a piece that only slow people have is asked from them", num(double(nearest(slow)) / 1048576, " MB ahead"));
	}
	{
		// Late blocks all along the next second and a half, not only in the next three pieces.
		auto t = film(now);
		bt::Peer *fast = join(t.get(), now, 1), *late = join(t.get(), now, 2);
		for (int s = 0; s < 4; s++) second(t.get(), now, {{fast, 3000000}}, 9000000);
		late->peer_choking = false;
		late->reqq = 1000, late->max_reqs = 640;  // 40 pieces, 10 MB
		bt::pick(t.get(), late, now);
		// Everything of it but one block of each piece is here.
		for (auto& a : t->active)
			for (size_t b = 0; b < a.second.got.size(); b++)
				if (b != 3) a.second.got[b] = 1, a.second.got_count++;
		fast->peer_choking = false;
		now += 1.3;
		bt::pick(t.get(), fast, now);
		int copies = 0;
		for (auto& r : fast->reqs) copies += r.piece < 40;
		check(copies >= 35, "late blocks are looked for as far as the next seconds need", std::to_string(copies) + " of 40");
	}
	{
		// How much is asked of one at a time: with thirty alike little, or it would hold what the others wait for. With few, as
		// much as the way there and back needs: someone at the other end of the world could not be fast otherwise.
		auto t = film(now);
		std::vector<std::pair<bt::Peer*, int64_t>> alike;
		for (uint16_t i = 0; i < 30; i++) alike.push_back({join(t.get(), now, uint16_t(i + 1)), 400000}), alike.back().first->rtt = 0.3;
		for (int s = 0; s < 4; s++) second(t.get(), now, alike);
		const int many = alike[0].first->max_reqs;
		t = film(now);
		bt::Peer *far = join(t.get(), now, 1), *near = join(t.get(), now, 2);
		far->rtt = 0.3, near->rtt = 0.03;
		for (int s = 0; s < 4; s++) second(t.get(), now, {{far, 400000}, {near, 400000}});
		const auto blocks = [](int n) { return std::to_string(n) + " blocks"; };
		check(many <= 20, "each of many gets little to do at a time", blocks(many));
		check(near->max_reqs <= 20 && far->max_reqs >= 40, "of two, the one far away gets more", blocks(far->max_reqs) + ", the near one " + blocks(near->max_reqs));
	}
	{
		// Someone new was given something to do half a second ago and nothing is here yet. That is no reason to take it away.
		auto t = film(now);
		bt::Peer *other = join(t.get(), now, 1), *fresh = join(t.get(), now, 2);
		for (int s = 0; s < 3; s++) second(t.get(), now, {{other, 300000}});
		fresh->peer_choking = false;
		now += 0.5;
		bt::pick(t.get(), fresh, now);
		const size_t asked = fresh->reqs.size();
		now -= 0.5;
		second(t.get(), now, {{other, 300000}});
		check(asked == 16 && fresh->reqs.size() == asked && fresh->max_reqs == 16, "a newcomer is not judged before an answer can be here", std::to_string(asked) + " -> " + std::to_string(fresh->reqs.size()) + " asked");
		for (int s = 0; s < 4; s++) second(t.get(), now, {{other, 300000}});
		check(fresh->reqs.size() <= 8, "... but when nothing comes for seconds", std::to_string(fresh->reqs.size()) + " asked");
	}
	{
		// The next block is with someone and does not come. With a full line a second request takes the place of something else,
		// with an empty one it costs nothing.
		for (const double rate : {1e6, 9e6}) {
			auto t = film(now);
			bt::Peer *with = join(t.get(), now, 1), *fast = join(t.get(), now, 2);
			for (int s = 0; s < 4; s++) second(t.get(), now, {{fast, int64_t(rate / 2)}}, int64_t(rate / 2));
			with->peer_choking = fast->peer_choking = false;
			t->active.clear();
			with->reqs.clear();
			t->waiting = 0;
			const auto copied = [&](double after) {
				bt::Piece& pc = bt::active_piece(t.get(), 0);
				pc.asked[0] = 1, pc.asked_at[0] = now;
				fast->reqs.clear();
				bt::pick(t.get(), fast, now + after);
				return nearest(fast) == 0;
			};
			const bool early = copied(0.6), soon = copied(0.9), late = copied(1.3);
			check(!early && soon == (rate < 2e6) && late, rate < 2e6 ? "with little coming in a late block is asked again after 0.8 s" : "... with a full line after 1.2", "");
		}
	}
	{
		// The list of parts is here and nobody has said yet which file it will be.
		auto t = film(now);
		bt::Peer* p = join(t.get(), now, 1);
		t->readers.clear();
		t->file = -1;
		p->peer_choking = false;
		t->rate = 1e6;
		bt::pick(t.get(), p, now);
		check(p->reqs.empty(), "nothing is asked before the file is chosen", "");
	}
	{
		// A piece that turns out bad when it is complete. The player had its first blocks by then; from now on it gets this one whole.
		auto t = film(now);
		std::string good(size_t(kPiece), 'g');
		unsigned char digest[20];
		SHA1(reinterpret_cast<const unsigned char*>(good.data()), good.size(), digest);
		t->hashes.assign(reinterpret_cast<const char*>(digest), 20);
		bt::Peer *liar = join(t.get(), now, 1), *p = join(t.get(), now, 2);
		liar->addr.sin_addr.s_addr = htonl(0xC0000207), liar->key = bt::addr_key(liar->addr);
		p->addr.sin_addr.s_addr = htonl(0xC0000208), p->key = bt::addr_key(p->addr);
		std::shared_ptr<bt::Torrent> film(std::move(t));
		std::atomic<bool> stop{false};
		uint8_t buf[32];
		const auto read = [&](int64_t pos) {  // without waiting
			stop = true;
			return engine().read(film, 1, 0, pos, buf, sizeof(buf), &stop);
		};
		const auto send = [&](bt::Peer* from, int block, char c) {
			bt::active_piece(film.get(), 0);
			bt::on_block(film.get(), from, 0, uint32_t(block * bt::kBlock), std::string(bt::kBlock, c).data(), bt::kBlock, now);
		};
		send(liar, 0, 'b');
		check(read(0) == 32, "the first block of a piece goes to the player at once", "");
		for (int b = 1; b < 16; b++) send(b == 9 ? p : liar, b, b == 9 ? 'g' : 'b');
		read(5 * bt::kBlock);  // the player is here
		p->peer_choking = false;
		p->max_reqs = 100;
		bt::pick(film.get(), p, now);
		check(nearest(p) == 0, "a damaged piece is asked again from its beginning", num(double(nearest(p)) / 1024, " KB"));
		for (int b = 5; b < 16; b++) send(p, b, 'g');
		check(read(5 * bt::kBlock) == -1, "... and not given out in parts a second time", "");
		for (int b = 0; b < 5; b++) send(p, b, 'g');
		check(read(5 * bt::kBlock) == 32 && buf[0] == 'g', "... but as soon as it has been checked", "");
		check(film->banned.count(0xC0000207) && !film->banned.count(0xC0000208), "who sent the damage is left out from then on", "");
	}
}

// ---- all of it together ----

void swarm() {
	offline(udp("dead0"));
	const std::string film = g_env["many"];
	engine().start(film, {web("many/announce")});
	std::vector<bt::FileInfo> files;
	std::string error;
	const double from = now_seconds();
	engine().wait_metadata(film, files, nullptr, 10, &error);
	int id = 0;
	int64_t size = 0;
	auto t = engine().open_reader(film, 0, &id, &size, &error);
	const int64_t need = 40 << 20;
	const bool right = t && read_right(t, id, 0, need);
	const double took = now_seconds() - from;
	const double sent = atof(http_get(web("sent/many")).body.c_str());
	check(right, "40 MB from 90 people: every byte is right", num(took));
	check(right && sent < 2.4 * double(need), "... and what comes in is mostly what is needed next", num(sent / 1048576, " MB came in"));
	// On, from another place.
	const double jump = now_seconds();
	check(read_right(t, id, 120 << 20, 10 << 20), "10 MB after a jump: every byte is right", num(now_seconds() - jump));
	engine().close_reader(t, id);
}

}  // namespace

int main(int argc, char** argv) {
	if (argc < 3) return 2;
	std::ifstream in(std::string(argv[1]) + "/env");
	for (std::string k, v; in >> k >> v;) g_env[k] = v;
	http_init("");
	const std::string what = argv[2], dir = std::string(argv[1]) + "/" + what;
	make_dirs(dir);
	engine().configure(dir, 256 << 20);
	const std::map<std::string, void (*)()> groups = {{"trackers", trackers}, {"router", router}, {"change", change}, {"tries", tries}, {"dht", dht}, {"list", list}, {"parts", parts}, {"order", order}, {"swarm", swarm}};
	groups.at(what)();
	engine().shutdown();
	fflush(nullptr);
	_exit(g_bad ? 1 : 0);
}
