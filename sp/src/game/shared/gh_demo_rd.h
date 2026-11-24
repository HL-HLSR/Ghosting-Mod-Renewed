#pragma once
// GHRD v1: Ghosting runtime data embedded in native demos as `_ghrd <chunk>`
// console commands. Format: tools/demo-recording/GHRD_SPEC.md.

#include "gh_crypto.h"
#include <string.h>

namespace GhRd {

enum {
	VERSION = 1,
	CHUNK_HEADER = 7,
	CHUNK_PAYLOAD = 288 - CHUNK_HEADER,
	MAX_PARTS = 32,
	MAX_RECORD = CHUNK_PAYLOAD * MAX_PARTS,
	MAC_BYTES = 16,
	MAX_COMMAND = 400, // "_ghrd " + base64url of a 288-byte chunk + NUL
};

enum RecordType {
	SEGMENT_BEGIN = 0x01,
	SEGMENT_HASH = 0x02,
	HEARTBEAT = 0x03,
	CVAR = 0x04,
	COMMAND = 0x05,
	DETECTION = 0x06,
	TIMER = 0x07,
	RUN_END = 0x08,
};

enum TimerEvent { TIMER_START = 1, TIMER_FINISH = 2, TIMER_MAP = 3, TIMER_LOAD = 4 };
enum HeartbeatFlags { HB_PAUSED = 1, HB_RUNNING = 2, HB_CHEATS = 4 };

// Little-endian body builder with a fixed capacity; overflow marks it invalid.
class Writer {
public:
	Writer() : m_size(0), m_ok(true) {}
	void Bytes(const void* data, size_t length) {
		if (!m_ok || length > sizeof(m_data) - m_size) { m_ok = false; return; }
		memcpy(m_data + m_size, data, length); m_size += length;
	}
	void U8(unsigned v) { unsigned char b = (unsigned char)v; Bytes(&b, 1); }
	void U16(unsigned v) { unsigned char b[2] = { (unsigned char)v, (unsigned char)(v >> 8) }; Bytes(b, 2); }
	void U32(unsigned v) { unsigned char b[4] = { (unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24) }; Bytes(b, 4); }
	void U64(GhCrypto::u64 v) { U32((unsigned)v); U32((unsigned)(v >> 32)); }
	void F32(float v) { Bytes(&v, 4); }
	void F64(double v) { Bytes(&v, 8); }
	void Str8(const char* s) {
		size_t n = s ? strlen(s) : 0; if (n > 255) n = 255;
		U8((unsigned)n); Bytes(s, n);
	}
	void Str16(const char* s) {
		size_t n = s ? strlen(s) : 0; if (n > 4000) n = 4000;
		U16((unsigned)n); Bytes(s, n);
	}
	const unsigned char* Data() const { return m_data; }
	size_t Size() const { return m_size; }
	bool Ok() const { return m_ok; }
private:
	unsigned char m_data[MAX_RECORD - 3 - MAC_BYTES];
	size_t m_size;
	bool m_ok;
};

class Reader {
public:
	Reader(const unsigned char* p, size_t n) : m_p(p), m_n(n), m_ok(true) {}
	bool Bytes(void* out, size_t length) {
		if (!m_ok || length > m_n) { m_ok = false; if (out) memset(out, 0, length); return false; }
		if (out) memcpy(out, m_p, length);
		m_p += length; m_n -= length; return true;
	}
	unsigned U8() { unsigned char b = 0; Bytes(&b, 1); return b; }
	unsigned U16() { unsigned char b[2] = { 0 }; Bytes(b, 2); return b[0] | (b[1] << 8); }
	unsigned U32() { unsigned char b[4] = { 0 }; Bytes(b, 4); return b[0] | (b[1] << 8) | (b[2] << 16) | ((unsigned)b[3] << 24); }
	GhCrypto::u64 U64() { const GhCrypto::u64 lo = U32(); return lo | ((GhCrypto::u64)U32() << 32); }
	float F32() { float v = 0; Bytes(&v, 4); return v; }
	double F64() { double v = 0; Bytes(&v, 8); return v; }
	bool Str(char* out, size_t capacity, bool wide) {
		const size_t n = wide ? U16() : U8();
		if (!m_ok || n > m_n) { m_ok = false; if (capacity) out[0] = 0; return false; }
		const size_t keep = n < capacity ? n : capacity - 1;
		memcpy(out, m_p, keep); out[keep] = 0;
		m_p += n; m_n -= n; return true;
	}
	size_t Remaining() const { return m_n; }
	bool Ok() const { return m_ok; }
private:
	const unsigned char* m_p;
	size_t m_n;
	bool m_ok;
};

// Splits a sealed record into `_ghrd <chunk>` command strings.
inline int ChunkCount(size_t recordLength) { return (int)((recordLength + CHUNK_PAYLOAD - 1) / CHUNK_PAYLOAD); }

inline bool BuildCommand(const unsigned char* record, size_t recordLength, unsigned seq, int part, char* out, size_t capacity) {
	const int parts = ChunkCount(recordLength);
	if (part < 0 || part >= parts || parts > MAX_PARTS) return false;
	unsigned char chunk[CHUNK_HEADER + CHUNK_PAYLOAD];
	const size_t offset = (size_t)part * CHUNK_PAYLOAD;
	const size_t length = recordLength - offset < (size_t)CHUNK_PAYLOAD ? recordLength - offset : (size_t)CHUNK_PAYLOAD;
	chunk[0] = VERSION;
	chunk[1] = (unsigned char)seq; chunk[2] = (unsigned char)(seq >> 8);
	chunk[3] = (unsigned char)(seq >> 16); chunk[4] = (unsigned char)(seq >> 24);
	chunk[5] = (unsigned char)part; chunk[6] = (unsigned char)parts;
	memcpy(chunk + CHUNK_HEADER, record + offset, length);
	static const char prefix[] = "_ghrd ";
	if (capacity < sizeof(prefix)) return false;
	memcpy(out, prefix, sizeof(prefix) - 1);
	return GhCrypto::Base64UrlEncode(chunk, CHUNK_HEADER + length, out + sizeof(prefix) - 1, capacity - (sizeof(prefix) - 1)) != 0;
}

struct Chunk {
	unsigned seq;
	int part, parts;
	const unsigned char* data;
	size_t length;
};

inline bool ParseChunk(const unsigned char* bytes, size_t length, Chunk* chunk) {
	if (length < CHUNK_HEADER + 1 || length > CHUNK_HEADER + CHUNK_PAYLOAD || bytes[0] != VERSION) return false;
	chunk->seq = bytes[1] | (bytes[2] << 8) | (bytes[3] << 16) | ((unsigned)bytes[4] << 24);
	chunk->part = bytes[5];
	chunk->parts = bytes[6];
	chunk->data = bytes + CHUNK_HEADER;
	chunk->length = length - CHUNK_HEADER;
	return chunk->parts >= 1 && chunk->parts <= MAX_PARTS && chunk->part < chunk->parts &&
		(chunk->part == chunk->parts - 1 || chunk->length == (size_t)CHUNK_PAYLOAD);
}

// The chain MAC of one record. The chain key is not part of this source tree:
// the verification module checks it (gh_verify_api.h). 1 = valid, 0 = invalid,
// -1 = not checked (no module).
int CheckMac(const unsigned char prevMac[MAC_BYTES], unsigned seq, const unsigned char* head, size_t headLength, const unsigned char mac[MAC_BYTES]);
// The chain MAC for a record client.dll's recorder seals (gh_demo_provider.cpp), from
// the verification module: 1 = mac written, 0 = no module (the record gets a zero MAC).
int SealMac(const unsigned char prevMac[MAC_BYTES], unsigned seq, const unsigned char* head, size_t headLength, unsigned char mac[MAC_BYTES]);

// Checks a reassembled record's shape and, through CheckMac, its place in the
// chain. `prevMac` moves on to the record's own MAC unless it is invalid.
// *checked (optional) says whether the MAC itself was checked.
inline bool VerifyRecord(unsigned char prevMac[MAC_BYTES], unsigned seq, const unsigned char* record, size_t length, bool* checked = NULL) {
	if (checked) *checked = false;
	if (length < 3 + MAC_BYTES) return false;
	const size_t bodyLength = record[1] | (record[2] << 8);
	if (3 + bodyLength + MAC_BYTES != length) return false;
	const int mac = CheckMac(prevMac, seq, record, 3 + bodyLength, record + 3 + bodyLength);
	if (mac == 0) return false;
	if (checked) *checked = mac > 0;
	memcpy(prevMac, record + 3 + bodyLength, MAC_BYTES);
	return true;
}

} // namespace GhRd
