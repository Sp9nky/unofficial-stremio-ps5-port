// The memory a playing torrent's pieces are kept in. A PS5 game title has about 11 GB of direct memory and the malloc
// heap is only 2 GB of it, so this takes its own, block by block as pieces arrive, and gives it all back at the end.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

#ifdef PLATFORM_PS5_NATIVE
extern "C" {
int64_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t*);
int sceKernelMapDirectMemory(void**, size_t, int, int, int64_t, size_t);
int sceKernelReleaseDirectMemory(int64_t, size_t);
int sceKernelAvailableDirectMemorySize(int64_t, int64_t, size_t, int64_t*, size_t*);
int sceKernelMunmap(void*, size_t);
}
#endif

namespace bt {

struct MemoryBlock {
	void* at = nullptr;
	size_t size = 0;
	int64_t start = -1;  // of direct memory
};

// Left free for the rest: the 4K video decoder takes about 850 MB when the video opens, after the first pieces.
constexpr size_t kMemoryReserve = size_t(1536) << 20;

inline bool take_block(size_t size, MemoryBlock* out) {
#ifdef PLATFORM_PS5_NATIVE
	const int64_t total = sceKernelGetDirectMemorySize();
	int64_t at = 0;
	size_t free_run = 0;
	if (sceKernelAvailableDirectMemorySize(0, total, 0x4000, &at, &free_run) != 0 || free_run < size + kMemoryReserve)
		return false;
	int64_t start = -1;
	void* address = nullptr;
	if (sceKernelAllocateDirectMemory(0, total, size, 0x4000, 12, &start) != 0) return false;
	if (sceKernelMapDirectMemory(&address, size, 0x03, 0, start, 0x4000) != 0 || !address) {
		sceKernelReleaseDirectMemory(start, size);
		return false;
	}
	*out = {address, size, start};
#else
	void* address = std::malloc(size);
	if (!address) return false;
	*out = {address, size, -1};
#endif
	return true;
}

inline void give_block(const MemoryBlock& b) {
#ifdef PLATFORM_PS5_NATIVE
	sceKernelMunmap(b.at, b.size);
	sceKernelReleaseDirectMemory(b.start, b.size);
#else
	std::free(b.at);
#endif
}

class PieceMemory {
public:
	bool (*take)(size_t, MemoryBlock*) = take_block;  // replaced by the test
	void (*give)(const MemoryBlock&) = give_block;

	PieceMemory() = default;
	PieceMemory(const PieceMemory&) = delete;
	PieceMemory& operator=(const PieceMemory&) = delete;
	~PieceMemory() { clear(); }

	void set_piece_size(int64_t bytes) {
		clear();
		piece_ = size_t(bytes);
		per_block_ = kBlock / piece_ > 0 ? int(kBlock / piece_) : 1;
	}
	int slots() const { return int(blocks_.size()) * per_block_; }  // that have memory
	int64_t bytes() const { return int64_t(blocks_.size()) * int64_t(block_size()); }
	bool grow() {
		MemoryBlock b;
		if (!take(block_size(), &b)) return false;
		blocks_.push_back(b);
		return true;
	}
	char* slot(int i) { return static_cast<char*>(blocks_[size_t(i / per_block_)].at) + size_t(i % per_block_) * piece_; }
	void clear() {
		for (const MemoryBlock& b : blocks_) give(b);
		blocks_.clear();
	}

private:
	static constexpr size_t kBlock = size_t(128) << 20;
	size_t block_size() const { return (size_t(per_block_) * piece_ + 0x3fff) & ~size_t(0x3fff); }
	size_t piece_ = 1;
	int per_block_ = 1;
	std::vector<MemoryBlock> blocks_;
};

}  // namespace bt
