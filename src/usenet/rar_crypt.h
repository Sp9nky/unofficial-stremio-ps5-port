// Archives locked with a password: the key from the password (RAR 3/4 and RAR 5 each have their way), and AES-CBC,
// which can be read from any 16 byte boundary, so a locked video is seekable like any other.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace usenet {

struct RarCrypt {  // what an archive says about its encryption
	int version = 0;  // 4, 5; 0 a kind that is not supported
	bool salted = false;
	uint8_t salt[16] = {0};  // RAR 4 uses 8
	int rounds = 0;          // RAR 5: 2 to this power
	uint8_t iv[16] = {0};    // RAR 5; in RAR 4 it comes with the key
	bool has_check = false;  // RAR 5: tells a right password from a wrong one
	uint8_t check[8] = {0};
};

struct RarKey {
	uint8_t key[32] = {0};
	int bits = 0;
	uint8_t iv[16] = {0};
	uint8_t check[8] = {0};
};

// The passwords to try, and the keys made from them (making one is slow on purpose, and volumes share them).
class RarKeys {
public:
	void set(std::vector<std::string> passwords) { passwords_ = std::move(passwords); }
	size_t count() const { return passwords_.size(); }
	// The key by password i; false when the kind is not supported or the archive's check says it is the wrong one.
	bool key(const RarCrypt& c, size_t i, RarKey* out);
	void right(size_t i);  // that one opened something: it is tried first from now on

private:
	std::vector<std::string> passwords_;
	std::map<std::string, RarKey> made_;
};

// In place; n a multiple of 16.
bool rar_decrypt(const RarKey& k, const uint8_t iv[16], uint8_t* data, size_t n);

}  // namespace usenet
