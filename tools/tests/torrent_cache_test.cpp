// The torrent engine's cache in memory: what is kept, what makes room, and what happens when memory runs short.
#undef NDEBUG
#include "../../src/torrent/engine.cpp"

#include <sys/time.h>

#include <cassert>
#include <fstream>

namespace {
int g_live = 0, g_limit = 1 << 30;
bool fake_take(size_t size, bt::MemoryBlock* out) {
	if (g_live >= g_limit) return false;
	g_live++;
	*out = {malloc(size), size, 0};
	return true;
}
void fake_give(const bt::MemoryBlock& b) {
	g_live--;
	free(b.at);
}

const int64_t kPiece = 8 << 20;  // 16 pieces in a 128 MB block

std::unique_ptr<bt::Torrent> make(int pieces, int slots) {
	auto t = std::make_unique<bt::Torrent>();
	t->memory.take = fake_take;
	t->memory.give = fake_give;
	t->hex = "test";
	t->plen = kPiece;
	t->total = pieces * kPiece;
	t->npieces = pieces;
	t->nslots = slots;
	t->memory.set_piece_size(kPiece);
	t->have.assign(size_t(pieces), 0);
	t->ever.assign(size_t(pieces), 0);
	t->slot_of.assign(size_t(pieces), -1);
	t->piece_in_slot.assign(size_t(slots), -1);
	t->slot_touch.assign(size_t(slots), 0);
	t->has_meta = true;
	return t;
}
void store(bt::Torrent* t, int p, double now) { bt::store_piece(t, p, std::string(size_t(kPiece), char('A' + p % 26)), now); }
bool holds(bt::Torrent* t, int p) {
	if (!t->have[size_t(p)]) return false;
	const char* at = t->memory.slot(t->slot_of[size_t(p)]);
	return at[0] == char('A' + p % 26) && at[kPiece - 1] == char('A' + p % 26);
}
}  // namespace

int main() {
	double now = now_seconds();
	{
		// Memory is taken as pieces arrive, and a full cache drops what was watched, not what comes next.
		auto t = make(100, 32);
		assert(g_live == 0);
		store(t.get(), 0, now);
		assert(g_live == 1);
		for (int p = 1; p < 32; p++) store(t.get(), p, now + p);
		assert(g_live == 2);
		t->readers[1] = 16 * kPiece;
		for (int p = 32; p < 40; p++) store(t.get(), p, now + p);
		assert(g_live == 2);
		for (int p = 16; p < 40; p++) assert(holds(t.get(), p));
		for (int p = 0; p < 8; p++) assert(!t->have[size_t(p)]);
		t->active[41];
		bt::drop_pieces(t.get());
		assert(g_live == 0 && t->active.empty() && !t->have[20] && t->wanted_dirty);
		store(t.get(), 50, now + 50);  // watching again
		assert(holds(t.get(), 50) && g_live == 1);
	}
	assert(g_live == 0);
	{
		// The console has one block to give: the cache lives in it and asks for less ahead, then grows when it can.
		g_limit = 1;
		auto t = make(200, 128);
		assert(bt::readahead_bytes(t.get()) == 64 * kPiece);
		t->readers[1] = 0;
		for (int p = 0; p < 17; p++) store(t.get(), p, now);
		assert(g_live == 1 && bt::readahead_bytes(t.get()) == 8 * kPiece);
		for (int p = 0; p < 9; p++) assert(holds(t.get(), p));  // what comes next stays
		g_limit = 4;
		store(t.get(), 17, now + bt::kGrowRetry + 1);
		assert(g_live == 2 && holds(t.get(), 17));
	}
	{
		// No memory at all: nothing is kept and nothing breaks.
		g_limit = 0;
		auto t = make(10, 10);
		store(t.get(), 0, now);
		assert(!t->have[0]);
	}
	assert(g_live == 0);

	g_limit = 1 << 30;
	{
		// The piece playback waits for: a slow peer has it all to itself, and the next peers copy it before anything else.
		// In the first second nobody is known to be slow: they wait as long as fast ones do.
		auto t = make(100, 32);
		t->file = 0;
		t->files.push_back({"film", t->total, 0});
		t->readers[1] = 0;
		t->waiting = 0;
		const int blocks = t->blocks(0);
		const auto peer = [&] {
			auto p = std::make_unique<bt::Peer>();
			p->state = bt::Peer::Active;
			p->peer_choking = false;
			p->has.assign(100, 1);
			p->max_reqs = 250;
			t->peers.push_back(std::move(p));
			return t->peers.back().get();
		};
		const auto head = [](bt::Peer* p) { return std::count_if(p->reqs.begin(), p->reqs.end(), [](auto& r) { return r.piece == 0; }); };
		std::vector<bt::Peer*> slow;
		for (int asked = 0; asked < blocks; asked += 250) {
			slow.push_back(peer());
			bt::pick(t.get(), slow.back(), now);
		}
		assert(head(slow[0]) == 250);
		bt::Peer* early = peer();
		bt::pick(t.get(), early, now + 0.5);  // too soon for copies: it gets on with the rest
		assert(head(early) == 0 && early->reqs.size() == 250);
		for (int i = 0; i < 4; i++) {
			bt::Peer* p = peer();
			bt::pick(t.get(), p, now + 2.1 * (i + 1));
			// Three copies of the first 250 blocks next to the slow peer's own, then no more of those.
			assert(p->reqs.size() == 250);
			if (i < 3) assert(p->reqs[0].piece == 0 && p->reqs[0].begin == 0);
			else assert(p->reqs[0].piece != 0 || p->reqs[0].begin != 0);
		}
		assert(t->active.at(0).asked[0] == bt::kHeadCopies);

		// A fast peer with a full queue of later pieces drops it for the overdue blocks, sooner, and not twice in a row.
		t->active.at(0).asked[0] = 1;
		std::fill(t->active.at(0).asked_at.begin(), t->active.at(0).asked_at.end(), now + 20);
		t->fair_rate = early->rate = 1e6;
		bt::pick(t.get(), early, now + 20.5);
		assert(head(early) == 0);
		const auto before = early->reqs.size();
		bt::pick(t.get(), early, now + 21.3);
		assert(early->reqs[0].piece == 0 && early->reqs[0].begin == 0 && early->reqs.size() == before);
		assert(early->out.size() > 250 * 17);  // told the peer: cancel is 17 bytes
		assert(early->jumped_at == now + 21.3);

		// What has arrived counts block by block, from the reader on.
		std::shared_ptr<bt::Torrent> shared(std::move(t));
		bt::impl().torrents.push_back(shared);
		bt::Engine& e = bt::Engine::get();
		assert(e.file_size("test") == shared->total && e.ready_bytes("test", 32 << 20) == 0);
		shared->active.at(0).got[0] = shared->active.at(0).got[5] = 1;
		assert(e.ready_bytes("test", 32 << 20) == 2 * bt::kBlock);
		store(shared.get(), 1, now);
		assert(e.ready_bytes("test", 32 << 20) == 2 * bt::kBlock + kPiece);
		assert(e.ready_bytes("test", kPiece + 100) == 2 * bt::kBlock + 100);
		shared->readers[1] = kPiece + 1000;
		assert(e.ready_bytes("test", 32 << 20) == kPiece - 1000);
		bt::impl().torrents.clear();
	}
	assert(g_live == 0);

	// Old files go first when a folder is over its limit.
	char dir[] = "/tmp/prune_testXXXXXX";
	assert(mkdtemp(dir));
	for (int i = 0; i < 4; i++) {
		const std::string f = std::string(dir) + "/" + char('a' + i);
		std::ofstream(f) << std::string(100, 'x');
		const timeval when[2] = {{1000 + i, 0}, {1000 + i, 0}};
		utimes(f.c_str(), when);
	}
	prune_files(dir, 250);
	assert(!file_exists(std::string(dir) + "/a") && !file_exists(std::string(dir) + "/b") && file_exists(std::string(dir) + "/c") &&
	       file_exists(std::string(dir) + "/d"));
	prune_files(dir, 0);
	rmdir(dir);
	puts("torrent cache: all checks passed");
}
