// yEnc: how a piece of a file is written in a Usenet article.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace usenet {

struct YencPart {
	std::string name;        // the file's name, as the poster's program wrote it
	int64_t file_size = -1;  // of the whole file
	int64_t number = 0;      // which piece it is (from 1), 0 when not given
	int64_t begin = 0;       // where this piece goes in the file (from 0)
	std::vector<uint8_t> data;
	bool intact = false;     // the length and, when given, the checksum are right
};

// `raw` is an article's body as it came over the connection (lines end in CR LF, a leading dot is doubled), without
// the final "." line. False when there is no yEnc data in it.
bool yenc_decode(const char* raw, size_t n, YencPart* out);

uint32_t crc32_of(const uint8_t* p, size_t n);

}  // namespace usenet
