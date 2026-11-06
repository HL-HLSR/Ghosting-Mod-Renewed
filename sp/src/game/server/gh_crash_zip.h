#ifndef GH_CRASH_ZIP_H
#define GH_CRASH_ZIP_H
// The records of the crash archive. After a crash CrashHandler.cpp packs the .txt and the .dmp into one
// .zip next to them, so a player sends one file (owner, 2026-11-06). Plain ZIP 2.0, the kind Windows opens
// by itself with no other program installed: deflate (8) or stored (0), no encryption, no ZIP64 (both
// files are far below 4 GB), one ASCII file name per entry and no folders. No windows.h, no zlib, no heap:
// the crash path runs it. Tested by tools/saveload_lab/crash_zip_tests.cpp.

#define GH_ZIP_LOCAL_SIZE 30       // a local file header without its name
#define GH_ZIP_CENTRAL_SIZE 46     // a central directory header without its name
#define GH_ZIP_END_SIZE 22         // the end of central directory record (no comment)
#define GH_ZIP_STORED 0
#define GH_ZIP_DEFLATED 8
#define GH_ZIP_NAME_MAX 200        // bytes of an entry name with its terminator

struct GhZipEntry {
    char name[GH_ZIP_NAME_MAX];    // the name in the archive: the file name only
    unsigned short method;         // GH_ZIP_DEFLATED or GH_ZIP_STORED
    unsigned short dosTime, dosDate;
    unsigned crc;                  // CRC-32 of the file's bytes
    unsigned compressedSize, size;
    unsigned offset;               // where its local header starts in the archive
};

inline void GhZip_Put16(unsigned char* p, unsigned v) {
    p[0] = (unsigned char)(v & 0xFFu);
    p[1] = (unsigned char)((v >> 8) & 0xFFu);
}
inline void GhZip_Put32(unsigned char* p, unsigned v) {
    GhZip_Put16(p, v & 0xFFFFu);
    GhZip_Put16(p + 2, v >> 16);
}

// MS-DOS time and date of a local time, from struct tm's fields (tm_year counts from 1900, tm_mon from 0).
// A time before 1980 gives 1980-01-01 00:00:00, one after 2107 gives 2107-12-31 23:59:58.
inline void GhZip_DosTime(int tmYear, int tmMon, int tmMday, int tmHour, int tmMin, int tmSec,
                          unsigned short& dosTime, unsigned short& dosDate) {
    int year = tmYear + 1900;
    if (year < 1980) { year = 1980; tmMon = 0; tmMday = 1; tmHour = 0; tmMin = 0; tmSec = 0; }
    if (year > 2107) { year = 2107; tmMon = 11; tmMday = 31; tmHour = 23; tmMin = 59; tmSec = 58; }
    dosDate = (unsigned short)(((year - 1980) << 9) | ((tmMon + 1) << 5) | tmMday);
    dosTime = (unsigned short)((tmHour << 11) | (tmMin << 5) | (tmSec / 2));
}

// The name inside the archive: the part of path after its last '\', '/' or ':', only when that is 1 to
// GH_ZIP_NAME_MAX - 1 printable ASCII characters (32..126). Else false, and out is empty.
inline bool GhZip_EntryName(const char* path, char* out, int outLen) {
    if (!out || outLen <= 0) return false;
    out[0] = 0;
    if (!path) return false;
    const char* name = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/' || *p == ':') name = p + 1;
    int n = 0;
    for (; name[n]; ++n) {
        const unsigned char c = (unsigned char)name[n];
        if (c < 32 || c > 126 || n >= outLen - 1 || n >= GH_ZIP_NAME_MAX - 1) { out[0] = 0; return false; }
        out[n] = (char)c;
    }
    out[n] = 0;
    return n > 0;
}

inline int GhZip_NameLength(const GhZipEntry& e) {
    int n = 0;
    while (n < GH_ZIP_NAME_MAX && e.name[n]) ++n;
    return n < GH_ZIP_NAME_MAX ? n : 0;
}

// The version an entry needs: 2.0 for deflate, 1.0 for stored.
inline unsigned GhZip_Needs(const GhZipEntry& e) { return e.method == GH_ZIP_DEFLATED ? 20u : 10u; }

// The local file header with the entry's name: 30 + name bytes, 0 when it does not fit or there is no name.
inline int GhZip_LocalHeader(const GhZipEntry& e, unsigned char* out, int outLen) {
    const int name = GhZip_NameLength(e);
    if (!name || !out || outLen < GH_ZIP_LOCAL_SIZE + name) return 0;
    GhZip_Put32(out + 0, 0x04034B50u);
    GhZip_Put16(out + 4, GhZip_Needs(e));
    GhZip_Put16(out + 6, 0);                 // flags: none (the sizes are in this header)
    GhZip_Put16(out + 8, e.method);
    GhZip_Put16(out + 10, e.dosTime);
    GhZip_Put16(out + 12, e.dosDate);
    GhZip_Put32(out + 14, e.crc);
    GhZip_Put32(out + 18, e.compressedSize);
    GhZip_Put32(out + 22, e.size);
    GhZip_Put16(out + 26, (unsigned)name);
    GhZip_Put16(out + 28, 0);                // no extra field
    for (int i = 0; i < name; ++i) out[GH_ZIP_LOCAL_SIZE + i] = (unsigned char)e.name[i];
    return GH_ZIP_LOCAL_SIZE + name;
}

// The central directory header: 46 + name bytes, 0 when it does not fit or there is no name.
inline int GhZip_CentralHeader(const GhZipEntry& e, unsigned char* out, int outLen) {
    const int name = GhZip_NameLength(e);
    if (!name || !out || outLen < GH_ZIP_CENTRAL_SIZE + name) return 0;
    GhZip_Put32(out + 0, 0x02014B50u);
    GhZip_Put16(out + 4, 20);                // made by: 2.0, MS-DOS attributes
    GhZip_Put16(out + 6, GhZip_Needs(e));
    GhZip_Put16(out + 8, 0);
    GhZip_Put16(out + 10, e.method);
    GhZip_Put16(out + 12, e.dosTime);
    GhZip_Put16(out + 14, e.dosDate);
    GhZip_Put32(out + 16, e.crc);
    GhZip_Put32(out + 20, e.compressedSize);
    GhZip_Put32(out + 24, e.size);
    GhZip_Put16(out + 28, (unsigned)name);
    GhZip_Put16(out + 30, 0);                // extra
    GhZip_Put16(out + 32, 0);                // comment
    GhZip_Put16(out + 34, 0);                // disk
    GhZip_Put16(out + 36, 0);                // internal attributes
    GhZip_Put32(out + 38, 0);                // external attributes
    GhZip_Put32(out + 42, e.offset);
    for (int i = 0; i < name; ++i) out[GH_ZIP_CENTRAL_SIZE + i] = (unsigned char)e.name[i];
    return GH_ZIP_CENTRAL_SIZE + name;
}

// The end of central directory record: 22 bytes, 0 when it does not fit.
inline int GhZip_EndRecord(unsigned entries, unsigned centralSize, unsigned centralOffset, unsigned char* out, int outLen) {
    if (!out || outLen < GH_ZIP_END_SIZE || entries > 0xFFFFu) return 0;
    GhZip_Put32(out + 0, 0x06054B50u);
    GhZip_Put16(out + 4, 0);                 // this disk
    GhZip_Put16(out + 6, 0);                 // the disk of the central directory
    GhZip_Put16(out + 8, entries);
    GhZip_Put16(out + 10, entries);
    GhZip_Put32(out + 12, centralSize);
    GhZip_Put32(out + 16, centralOffset);
    GhZip_Put16(out + 20, 0);                // no comment
    return GH_ZIP_END_SIZE;
}

// The archive's path from a crash file's: "...\ghosting_crash-x.txt" -> "...\ghosting_crash-x.zip" (the
// last extension of the file name replaced, ".zip" added when it has none). The length, 0 when it does
// not fit or path is empty.
inline int GhZip_ArchivePath(const char* path, char* out, int outLen) {
    if (!out || outLen <= 0) return 0;
    out[0] = 0;
    if (!path || !path[0]) return 0;
    int len = 0, dot = -1;
    for (; path[len]; ++len) {
        if (path[len] == '.') dot = len;
        else if (path[len] == '\\' || path[len] == '/' || path[len] == ':') dot = -1;
    }
    const int keep = dot >= 0 ? dot : len;
    if (keep + 4 > outLen - 1) return 0;
    for (int i = 0; i < keep; ++i) out[i] = path[i];
    out[keep] = '.'; out[keep + 1] = 'z'; out[keep + 2] = 'i'; out[keep + 3] = 'p'; out[keep + 4] = 0;
    return keep + 4;
}

#endif // GH_CRASH_ZIP_H
