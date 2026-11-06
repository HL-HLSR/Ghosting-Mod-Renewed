#ifndef GH_CRASH_ZIP_WRITER_H
#define GH_CRASH_ZIP_WRITER_H
// Writes the crash archive (gh_crash_zip.h records) through callbacks: CrashHandler.cpp passes Win32 file
// calls, tools/saveload_lab/crash_zip_tests.cpp passes stdio, so the test runs this very code. zlib works
// in a caller-given arena (no heap: the crash path may run with the address space used up, as in a
// player's crash of 2026-11-06); when deflate cannot start in it, the entry is stored instead.
#include "gh_crash_zip.h"
#include "zlib.h"

struct GhZipIo {
    void* ctx;
    bool (*write)(void* ctx, const void* data, unsigned n);
    bool (*seek)(void* ctx, unsigned pos);      // to an absolute position (rewriting a local header)
    bool (*seekEnd)(void* ctx);
};

struct GhZipSource {
    void* ctx;
    bool (*read)(void* ctx, void* data, unsigned cap, unsigned& got);   // got 0 = the end
};

// The work memory: zlib's state in arena (512 KB is plenty for level 6, windowBits 15, memLevel 8),
// in / out buffers of chunk bytes each.
struct GhZipWork {
    unsigned char* arena;
    unsigned arenaSize;
    unsigned used;
    unsigned char* in;
    unsigned char* out;
    unsigned chunk;
};

inline voidpf GhZip_ArenaAlloc(voidpf opaque, uInt items, uInt size) {
    GhZipWork* w = (GhZipWork*)opaque;
    const unsigned long long n = ((unsigned long long)items * size + 15u) & ~15ull;
    if (!w || n > (unsigned long long)(w->arenaSize - w->used)) return Z_NULL;
    voidpf p = w->arena + w->used;
    w->used += (unsigned)n;
    return p;
}
inline void GhZip_ArenaFree(voidpf, voidpf) {}

inline bool GhZip_Out(GhZipIo& io, unsigned& pos, const void* data, unsigned n) {
    if (!n) return true;
    if (!io.write(io.ctx, data, n)) return false;
    pos += n;
    return true;
}

// One entry at pos: its local header, its bytes (deflated, else stored), then the header again with the
// CRC and the sizes. e.name, e.dosTime and e.dosDate are set by the caller; the rest is filled in.
// level: zlib's (6 = its default); a negative level stores. False on any read, write or zlib failure.
inline bool GhZip_AddEntry(GhZipIo& io, unsigned& pos, GhZipSource& src, GhZipEntry& e, GhZipWork& work, int level) {
    e.offset = pos;
    e.crc = 0;
    e.size = 0;
    e.compressedSize = 0;
    z_stream zs;
    for (unsigned k = 0; k < sizeof(zs); ++k) ((unsigned char*)&zs)[k] = 0;
    zs.zalloc = GhZip_ArenaAlloc;
    zs.zfree = GhZip_ArenaFree;
    zs.opaque = &work;
    work.used = 0;
    const bool deflating = level >= 0 && deflateInit2(&zs, level, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK;
    e.method = deflating ? GH_ZIP_DEFLATED : GH_ZIP_STORED;
    unsigned char header[GH_ZIP_LOCAL_SIZE + GH_ZIP_NAME_MAX];
    const int headerLen = GhZip_LocalHeader(e, header, (int)sizeof(header));
    bool ok = headerLen > 0 && GhZip_Out(io, pos, header, (unsigned)headerLen);
    uLong crc = crc32(0L, Z_NULL, 0);
    unsigned total = 0;
    const unsigned dataStart = pos;
    bool finished = false;
    while (ok && !finished) {
        unsigned got = 0;
        if (!src.read(src.ctx, work.in, work.chunk, got)) { ok = false; break; }
        finished = got == 0;
        crc = crc32(crc, work.in, got);
        total += got;
        if (!deflating) {
            ok = GhZip_Out(io, pos, work.in, got);
            continue;
        }
        zs.next_in = work.in;
        zs.avail_in = got;
        const int flush = finished ? Z_FINISH : Z_NO_FLUSH;
        do {
            zs.next_out = work.out;
            zs.avail_out = work.chunk;
            const int rc = deflate(&zs, flush);
            if (rc == Z_STREAM_ERROR) { ok = false; break; }
            ok = GhZip_Out(io, pos, work.out, work.chunk - zs.avail_out);
        } while (ok && zs.avail_out == 0);
        if (ok && zs.avail_in != 0) ok = false;          // deflate takes all input before it leaves out free
    }
    if (deflating) deflateEnd(&zs);
    if (!ok) return false;
    e.crc = (unsigned)crc;
    e.size = total;
    e.compressedSize = pos - dataStart;
    if (GhZip_LocalHeader(e, header, (int)sizeof(header)) != headerLen) return false;
    return io.seek(io.ctx, e.offset) && io.write(io.ctx, header, (unsigned)headerLen) && io.seekEnd(io.ctx);
}

// The central directory of the n entries written so far, and the end record.
inline bool GhZip_Finish(GhZipIo& io, unsigned& pos, const GhZipEntry* entries, int n) {
    if (n <= 0) return false;
    const unsigned centralOffset = pos;
    unsigned char rec[GH_ZIP_CENTRAL_SIZE + GH_ZIP_NAME_MAX];
    for (int i = 0; i < n; ++i) {
        const int len = GhZip_CentralHeader(entries[i], rec, (int)sizeof(rec));
        if (!len || !GhZip_Out(io, pos, rec, (unsigned)len)) return false;
    }
    const int len = GhZip_EndRecord((unsigned)n, pos - centralOffset, centralOffset, rec, (int)sizeof(rec));
    return len && GhZip_Out(io, pos, rec, (unsigned)len);
}

#endif // GH_CRASH_ZIP_WRITER_H
