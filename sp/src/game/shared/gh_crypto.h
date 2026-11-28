#pragma once
// Self-contained SHA-256, HMAC-SHA256 and base64url for both game DLLs and the
// test tools. Header-only and allocation-free so it can run on worker threads.

#include <string.h>
#include <stddef.h>

namespace GhCrypto {

typedef unsigned int u32;
typedef unsigned long long u64;

struct Sha256 {
	u32 state[8];
	u64 bits;
	unsigned char block[64];
	unsigned int used;

	Sha256() { Reset(); }
	void Reset() {
		static const u32 init[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
			0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
		memcpy(state, init, sizeof(state));
		bits = 0;
		used = 0;
	}
	void Update(const void* data, size_t length) {
		const unsigned char* p = (const unsigned char*)data;
		bits += (u64)length * 8;
		while (length) {
			const size_t take = Min64(64 - used, length);
			memcpy(block + used, p, take);
			used += (unsigned int)take; p += take; length -= take;
			if (used == 64) { Transform(block); used = 0; }
		}
	}
	void Final(unsigned char digest[32]) {
		const u64 total = bits;
		const unsigned char pad = 0x80;
		Update(&pad, 1);
		const unsigned char zero = 0;
		while (used != 56) Update(&zero, 1);
		unsigned char length[8];
		for (int i = 0; i < 8; ++i) length[i] = (unsigned char)(total >> (56 - 8 * i));
		Update(length, 8);
		for (int i = 0; i < 8; ++i) {
			digest[i * 4] = (unsigned char)(state[i] >> 24);
			digest[i * 4 + 1] = (unsigned char)(state[i] >> 16);
			digest[i * 4 + 2] = (unsigned char)(state[i] >> 8);
			digest[i * 4 + 3] = (unsigned char)state[i];
		}
		Wipe(block, sizeof(block));	// the padded tail of the input: a short key hashed whole (Sha256Of) sat here
		Reset();
	}
	// A volatile store the optimiser keeps: what was hashed may be a key or made from one.
	static void Wipe(void* p, size_t n) { volatile unsigned char* v = (volatile unsigned char*)p; while (n--) *v++ = 0; }

private:
	static size_t Min64(size_t a, size_t b) { return a < b ? a : b; }
	static u32 Rotr(u32 x, int n) { return (x >> n) | (x << (32 - n)); }
	void Transform(const unsigned char* d) {
		static const u32 k[64] = {
			0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
			0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
			0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
			0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
			0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
			0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
			0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
			0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
		u32 w[64];
		for (int i = 0; i < 16; ++i)
			w[i] = ((u32)d[i * 4] << 24) | ((u32)d[i * 4 + 1] << 16) | ((u32)d[i * 4 + 2] << 8) | (u32)d[i * 4 + 3];
		for (int i = 16; i < 64; ++i) {
			const u32 s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
			const u32 s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
			w[i] = w[i - 16] + s0 + w[i - 7] + s1;
		}
		u32 a = state[0], b = state[1], c = state[2], e = state[4], f = state[5], g = state[6], h = state[7], dd = state[3];
		for (int i = 0; i < 64; ++i) {
			const u32 t1 = h + (Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
			const u32 t2 = (Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
			h = g; g = f; f = e; e = dd + t1; dd = c; c = b; b = a; a = t1 + t2;
		}
		state[0] += a; state[1] += b; state[2] += c; state[3] += dd;
		state[4] += e; state[5] += f; state[6] += g; state[7] += h;
		Wipe(w, sizeof(w));	// the message schedule: an HMAC pad block's words are the key's
	}
};

inline void Sha256Of(const void* data, size_t length, unsigned char digest[32]) {
	Sha256 h; h.Update(data, length); h.Final(digest);
}

inline void ToHex(const unsigned char* data, size_t length, char* out /* 2*length+1 */) {
	static const char digits[] = "0123456789abcdef";
	for (size_t i = 0; i < length; ++i) {
		out[i * 2] = digits[data[i] >> 4];
		out[i * 2 + 1] = digits[data[i] & 15];
	}
	out[length * 2] = 0;
}

inline bool FromHex(const char* text, unsigned char* out, size_t length) {
	for (size_t i = 0; i < length * 2; ++i) {
		const char c = text[i];
		int v;
		if (c >= '0' && c <= '9') v = c - '0';
		else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
		else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
		else return false;
		if (i & 1) out[i / 2] = (unsigned char)(out[i / 2] | v);
		else out[i / 2] = (unsigned char)(v << 4);
	}
	return text[length * 2] == 0;
}

// HMAC-SHA256 with a key of at most 64 bytes (all GH keys are 32 bytes).
struct HmacSha256 {
	Sha256 inner;
	unsigned char outerPad[64];

	explicit HmacSha256(const unsigned char* key, size_t keyLength) {
		unsigned char k[64] = { 0 };
		if (keyLength > 64) Sha256Of(key, keyLength, k);
		else memcpy(k, key, keyLength);
		unsigned char innerPad[64];
		for (int i = 0; i < 64; ++i) {
			innerPad[i] = (unsigned char)(k[i] ^ 0x36);
			outerPad[i] = (unsigned char)(k[i] ^ 0x5c);
		}
		inner.Update(innerPad, 64);
		Wipe(k, sizeof(k));
		Wipe(innerPad, sizeof(innerPad));
	}
	~HmacSha256() { Wipe(outerPad, sizeof(outerPad)); }
	void Update(const void* data, size_t length) { inner.Update(data, length); }
	void Final(unsigned char mac[32]) {
		unsigned char innerDigest[32];
		inner.Final(innerDigest);
		Sha256 outer;
		outer.Update(outerPad, 64);
		outer.Update(innerDigest, 32);
		outer.Final(mac);
		Wipe(innerDigest, sizeof(innerDigest));
	}
	// The key's copies on the stack: a volatile store the optimiser keeps.
	static void Wipe(unsigned char* p, size_t n) { volatile unsigned char* v = p; while (n--) *v++ = 0; }
};

// base64url without padding.
inline size_t Base64UrlLength(size_t bytes) { return (bytes * 4 + 2) / 3; }

inline size_t Base64UrlEncode(const unsigned char* data, size_t length, char* out, size_t capacity) {
	static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	const size_t needed = Base64UrlLength(length);
	if (capacity < needed + 1) return 0;
	size_t o = 0;
	for (size_t i = 0; i < length; i += 3) {
		const u32 v = ((u32)data[i] << 16) | (i + 1 < length ? (u32)data[i + 1] << 8 : 0) |
			(i + 2 < length ? (u32)data[i + 2] : 0);
		out[o++] = table[(v >> 18) & 63];
		out[o++] = table[(v >> 12) & 63];
		if (i + 1 < length) out[o++] = table[(v >> 6) & 63];
		if (i + 2 < length) out[o++] = table[v & 63];
	}
	out[o] = 0;
	return o;
}

inline int Base64UrlValue(char c) {
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '-') return 62;
	if (c == '_') return 63;
	return -1;
}

// Returns the decoded size, or -1 for invalid input / insufficient capacity.
inline int Base64UrlDecode(const char* text, unsigned char* out, size_t capacity) {
	const size_t length = strlen(text);
	if (length % 4 == 1) return -1;
	size_t o = 0;
	for (size_t i = 0; i < length; i += 4) {
		u32 v = 0;
		const size_t n = length - i < 4 ? length - i : 4;
		for (size_t j = 0; j < 4; ++j) {
			int x = 0;
			if (j < n) { x = Base64UrlValue(text[i + j]); if (x < 0) return -1; }
			v = (v << 6) | (u32)x;
		}
		const size_t bytes = n - 1;
		if (o + bytes > capacity) return -1;
		out[o++] = (unsigned char)(v >> 16);
		if (bytes > 1) out[o++] = (unsigned char)(v >> 8);
		if (bytes > 2) out[o++] = (unsigned char)v;
	}
	return (int)o;
}

} // namespace GhCrypto
