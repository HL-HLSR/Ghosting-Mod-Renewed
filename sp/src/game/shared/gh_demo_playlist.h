#pragma once
#include "gh_demo_recording.h"
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#include <vector>
#include <stdint.h>

// Display-only data. The encrypted report remains the verifier's authority.
// GHPL v1: magic, version:u8, incomplete:u8, count:u16, total:f32;
// entries: file:str16, map:str8, start:f32, end:f32, size:u64, SHA256:64 ASCII.
namespace GhDemo {
enum { PLAYLIST_BLOCK = 0x28, MAX_PLAYLIST_BYTES = 1024 * 1024 };
struct PlaylistEntry {
    char file[160], map[32], sha256[65];
    float start, end;
    uint64_t size;
};
class PlaylistReader {
public:
    PlaylistReader(const unsigned char* p, size_t n) : p(p), n(n) {}
    bool Read(void* out, size_t bytes) {
        if (bytes > n) return false;
        memcpy(out, p, bytes); p += bytes; n -= bytes; return true;
    }
    bool String(char* out, size_t capacity, bool wide) {
        unsigned char bytes[2] = {};
        if (!Read(bytes, wide ? 2 : 1)) return false;
        size_t length = bytes[0] + (wide ? (size_t)bytes[1] * 256 : 0);
        if (!length || length >= capacity || !Read(out, length) || memchr(out, 0, length)) return false;
        out[length] = 0; return true;
    }
    size_t Remaining() const { return n; }
private:
    const unsigned char* p;
    size_t n;
};
inline bool SameFilename(const char* a, const char* b) {
    while (*a && *b) {
        const char x = *a >= 'A' && *a <= 'Z' ? *a + ('a' - 'A') : *a;
        const char y = *b >= 'A' && *b <= 'Z' ? *b + ('a' - 'A') : *b;
        if (x != y) return false; ++a; ++b;
    }
    return *a == *b;
}
inline bool DecodePlaylist(const unsigned char* bytes, size_t length,
    std::vector<PlaylistEntry>& output, float& total, bool& incomplete) {
    if (!bytes || length < 12 || length > MAX_PLAYLIST_BYTES || memcmp(bytes, "GHPL", 4)
        || bytes[4] != 1 || bytes[5] > 1) return false;
    unsigned count = bytes[6] + (unsigned)bytes[7] * 256;
    if (!count || count > GH_DEMO_MAX_FILES) return false;
    float time; memcpy(&time, bytes + 8, 4);
    if (!GhInput::SaneNumber(time, 31536000.0f) || time < 0) return false;
    PlaylistReader reader(bytes + 12, length - 12);
    std::vector<PlaylistEntry> result;
    for (unsigned i = 0; i < count; ++i) {
        PlaylistEntry e = {};
        if (!reader.String(e.file, sizeof(e.file), true) || !SafeFile(e.file)
            || !reader.String(e.map, sizeof(e.map), false) || !GhInput::SafeIdentifier(e.map, 31)
            || !reader.Read(&e.start, 4) || !reader.Read(&e.end, 4) || !reader.Read(&e.size, 8)
            || !reader.Read(e.sha256, 64) || e.size < 1076 || e.size > (uint64_t)1 << 40
            || !GhInput::SaneNumber(e.start, 31536000.0f) || !GhInput::SaneNumber(e.end, 31536000.0f)
            || e.start < 0 || e.end < e.start || (i && e.start < result.back().start)) return false;
        for (int h = 0; h < 64; ++h)
            if (!((e.sha256[h] >= '0' && e.sha256[h] <= '9') || (e.sha256[h] >= 'a' && e.sha256[h] <= 'f')
                || (e.sha256[h] >= 'A' && e.sha256[h] <= 'F'))) return false;
        for (unsigned k = 0; k < result.size(); ++k)
            if (SameFilename(result[k].file, e.file)) return false;
        result.push_back(e);
    }
    if (reader.Remaining()) return false;
    output.swap(result); total = time; incomplete = bytes[5] != 0; return true;
}
}
