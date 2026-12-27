#include "yenc.h"

#include <array>
#include <cstdlib>
#include <cstring>

namespace usenet {
namespace {

std::array<uint32_t, 256> make_table() {
	std::array<uint32_t, 256> t{};
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i;
		for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
		t[i] = c;
	}
	return t;
}

// " key=value" in a =y line; the value ends at the next space ("name" runs to the end of the line).
bool field(const std::string& line, const char* key, std::string* out) {
	const std::string k = std::string(" ") + key + "=";
	const size_t name = line.find(" name=");
	const size_t p = line.find(k);
	if (p == std::string::npos || (name != std::string::npos && p > name)) return false;
	const size_t from = p + k.size();
	const size_t to = !strcmp(key, "name") ? line.size() : line.find(' ', from);
	*out = line.substr(from, to == std::string::npos ? std::string::npos : to - from);
	return true;
}

int64_t number(const std::string& line, const char* key, int64_t def) {
	std::string v;
	return field(line, key, &v) && !v.empty() ? atoll(v.c_str()) : def;
}

}  // namespace

uint32_t crc32_of(const uint8_t* p, size_t n) {
	static const std::array<uint32_t, 256> t = make_table();
	uint32_t c = 0xFFFFFFFFu;
	while (n--) c = t[(c ^ *p++) & 0xFF] ^ (c >> 8);
	return c ^ 0xFFFFFFFFu;
}

bool yenc_decode(const char* raw, size_t n, YencPart* out) {
	*out = YencPart();
	const char *p = raw, *const end = raw + n;
	bool inside = false, ended = false, multipart = false;
	int64_t part_end = -1, yend_size = -1;
	std::string crc;
	while (p < end && !ended) {
		const char* nl = static_cast<const char*>(memchr(p, '\n', size_t(end - p)));
		const char* next = nl ? nl + 1 : end;
		const char* e = nl ? nl : end;
		if (e > p && e[-1] == '\r') e--;
		if (e - p >= 2 && p[0] == '.' && p[1] == '.') p++;  // a doubled leading dot
		if (e - p > 2 && p[0] == '=' && p[1] == 'y') {
			const std::string line(p, size_t(e - p));
			if (line.compare(0, 8, "=ybegin ") == 0 && !inside) {
				inside = true;
				out->number = number(line, "part", 0);
				multipart = out->number > 0;
				out->file_size = number(line, "size", -1);
				field(line, "name", &out->name);
				out->data.reserve(n);
			} else if (line.compare(0, 7, "=ypart ") == 0 && inside) {
				out->begin = number(line, "begin", 1) - 1;
				part_end = number(line, "end", -1);
			} else if (line.compare(0, 6, "=yend ") == 0 && inside) {
				ended = true;
				yend_size = number(line, "size", -1);
				if (!field(line, "pcrc32", &crc) && !multipart) field(line, "crc32", &crc);
			}
			p = next;
			continue;
		}
		if (inside) {
			while (p < e) {
				uint8_t c = uint8_t(*p++);
				if (c == '=') {
					if (p >= e) break;
					c = uint8_t(uint8_t(*p++) - 64);
				}
				out->data.push_back(uint8_t(c - 42));
			}
		}
		p = next;
	}
	if (!inside || out->begin < 0) return false;
	const int64_t got = int64_t(out->data.size());
	out->intact = ended && got > 0 && (yend_size < 0 || yend_size == got) && (part_end < 0 || part_end - out->begin == got);
	if (out->intact && !crc.empty())
		out->intact = uint32_t(strtoul(crc.c_str(), nullptr, 16)) == crc32_of(out->data.data(), out->data.size());
	return true;
}

}  // namespace usenet
