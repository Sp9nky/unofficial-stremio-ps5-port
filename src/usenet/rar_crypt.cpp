#include "rar_crypt.h"

// SHA-1 in pieces, with its state copied on the way: 262144 rounds are a good deal quicker without EVP.
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/evp.h>
#include <openssl/sha.h>

#include <algorithm>
#include <cstring>

namespace usenet {
namespace {

std::vector<uint8_t> utf16le(const std::string& s) {
	std::vector<uint8_t> out;
	const auto put = [&](uint32_t u) {
		out.push_back(uint8_t(u));
		out.push_back(uint8_t(u >> 8));
	};
	for (size_t i = 0; i < s.size();) {
		const uint8_t c = uint8_t(s[i]);
		const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
		uint32_t u = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : c;
		i++;
		for (int k = 0; k < more && i < s.size(); k++, i++) u = (u << 6) | (uint8_t(s[i]) & 63);
		if (u >= 0x10000) {
			u -= 0x10000;
			put(0xD800 | ((u >> 10) & 0x3FF));
			put(0xDC00 | (u & 0x3FF));
		} else put(u);
	}
	return out;
}

// RAR 3/4's SHA-1 writes over the data it is given: each whole block taken straight from it is replaced by the last 16
// words of the block's message schedule. It matters from 29 characters on, as the same buffer is hashed again.
void overwrite(uint8_t* p) {
	uint32_t w[80];
	for (int i = 0; i < 16; i++) w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
	for (int i = 16; i < 80; i++) {
		const uint32_t x = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
		w[i] = x << 1 | x >> 31;
	}
	for (int i = 0; i < 16; i++)
		for (int k = 0; k < 4; k++) p[4 * i + k] = uint8_t(w[64 + i] >> (8 * k));
}

RarKey make4(const RarCrypt& c, const std::string& password) {
	std::vector<uint8_t> raw = utf16le(password);
	if (c.salted) raw.insert(raw.end(), c.salt, c.salt + 8);
	RarKey k;
	k.bits = 128;
	SHA_CTX sha;
	SHA1_Init(&sha);
	const uint32_t rounds = 0x40000;
	uint64_t hashed = 0;
	uint8_t d[20];
	for (uint32_t i = 0; i < rounds; i++) {
		SHA1_Update(&sha, raw.data(), raw.size());
		for (size_t at = 64 - size_t(hashed & 63); at + 63 < raw.size(); at += 64) overwrite(&raw[at]);
		const uint8_t n[3] = {uint8_t(i), uint8_t(i >> 8), uint8_t(i >> 16)};
		SHA1_Update(&sha, n, 3);
		hashed += raw.size() + 3;
		if (i % (rounds / 16) == 0) {
			SHA_CTX now = sha;
			SHA1_Final(d, &now);
			k.iv[i / (rounds / 16)] = d[19];
		}
	}
	SHA1_Final(d, &sha);
	for (int i = 0; i < 4; i++)
		for (int j = 0; j < 4; j++) k.key[4 * i + j] = d[4 * i + 3 - j];
	return k;
}

bool make5(const RarCrypt& c, const std::string& password, RarKey* k) {
	k->bits = 256;
	memcpy(k->iv, c.iv, 16);
	uint8_t v[32];
	const int n = 1 << c.rounds;
	if (!PKCS5_PBKDF2_HMAC(password.data(), int(password.size()), c.salt, 16, n, EVP_sha256(), 32, k->key)) return false;
	if (c.has_check) {
		if (!PKCS5_PBKDF2_HMAC(password.data(), int(password.size()), c.salt, 16, n + 32, EVP_sha256(), 32, v)) return false;
		for (int i = 0; i < 32; i++) k->check[i % 8] ^= v[i];
	}
	return true;
}

}  // namespace

bool RarKeys::key(const RarCrypt& c, size_t i, RarKey* out) {
	if (i >= passwords_.size() || (c.version != 4 && c.version != 5) || c.rounds < 0 || c.rounds > 24) return false;
	std::string id(reinterpret_cast<const char*>(c.salt), 16);
	id += char(c.version);
	id += char(c.salted);
	id += char(c.rounds);
	id += char(c.has_check);
	id += passwords_[i];
	auto it = made_.find(id);
	if (it == made_.end()) {
		RarKey k;
		if (c.version == 4) k = make4(c, passwords_[i]);
		else if (!make5(c, passwords_[i], &k)) return false;
		it = made_.emplace(id, k).first;
	}
	*out = it->second;
	if (c.version == 5) memcpy(out->iv, c.iv, 16);  // each file has its own
	return !c.has_check || !memcmp(out->check, c.check, 8);
}

void RarKeys::right(size_t i) {
	if (i > 0 && i < passwords_.size()) std::rotate(passwords_.begin(), passwords_.begin() + long(i), passwords_.begin() + long(i) + 1);
}

bool rar_decrypt(const RarKey& k, const uint8_t iv[16], uint8_t* data, size_t n) {
	if (n % 16) return false;
	EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
	if (!c) return false;
	int got = 0;
	const bool ok = EVP_DecryptInit_ex(c, k.bits == 256 ? EVP_aes_256_cbc() : EVP_aes_128_cbc(), nullptr, k.key, iv) &&
	                EVP_CIPHER_CTX_set_padding(c, 0) && EVP_DecryptUpdate(c, data, &got, data, int(n)) && got == int(n);
	EVP_CIPHER_CTX_free(c);
	return ok;
}

}  // namespace usenet
