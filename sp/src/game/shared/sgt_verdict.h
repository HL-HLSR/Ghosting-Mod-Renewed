#ifndef SGT_VERDICT_H
#define SGT_VERDICT_H
// Source Ghosting Tool helpers, the pure part (no SDK, no Win32): %USERPROFILE% for user paths,
// and the bytes plugin_load hands to LoadLibraryExA for a path outside ASCII (sgt review M1).
// The Win32 side (the real code-page calls) is in sgt_host_bridge.cpp.
#include <stddef.h>
#include "sgt_autoload_policy.h"

#define SGT_VERDICT_SHA_HEX_LEN 64
// CPlugin::Load copies the plugin_load argument into a MAX_PATH buffer before LoadLibraryExA.
#define SGT_VERDICT_MAX_LOAD_PATH_BYTES 259
// Wide characters the pure helpers handle in one path (GetModuleFileNameW in the bridge uses 1024).
#define SGT_VERDICT_MAX_PATH_CHARS 1024

inline char SgtVerdict_Lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
inline bool SgtVerdict_IsSep(char c) { return c == '\\' || c == '/'; }

// --- %USERPROFILE% ---------------------------------------------------------------------------------
// Length of the user-profile folder at the start of path (without the separator after it), or 0:
// the real profile when the caller knows it (any drive, any case, '/' or '\'), else the standard
// roots X:\Users\<name> and X:\Documents and Settings\<name>.
inline size_t SgtVerdict_ProfilePrefix(const char* path, const char* profile) {
    if (!path) return 0;
    if (profile && profile[0]) {
        size_t n = 0;
        while (profile[n]) ++n;
        while (n && SgtVerdict_IsSep(profile[n - 1])) --n;
        size_t i = 0;
        while (i < n && path[i] &&
            ((SgtVerdict_IsSep(path[i]) && SgtVerdict_IsSep(profile[i])) ||
             SgtVerdict_Lower(path[i]) == SgtVerdict_Lower(profile[i])))
            ++i;
        if (n && i == n && (!path[n] || SgtVerdict_IsSep(path[n]))) return n;
    }
    const char drive = SgtVerdict_Lower(path[0]);
    if (!(drive >= 'a' && drive <= 'z') || path[1] != ':' || !SgtVerdict_IsSep(path[2])) return 0;
    static const char* const roots[] = { "users", "documents and settings" };
    for (int r = 0; r < 2; ++r) {
        size_t i = 3, k = 0;
        while (roots[r][k] && SgtVerdict_Lower(path[i]) == roots[r][k]) { ++i; ++k; }
        if (roots[r][k] || !SgtVerdict_IsSep(path[i])) continue;
        const size_t name = ++i;
        while (path[i] && !SgtVerdict_IsSep(path[i])) ++i;
        if (i > name) return i;
    }
    return 0;
}

// path with its user-profile folder written as %USERPROFILE%. Cut to outLen - 1 bytes and always
// terminated; returns the length written.
inline size_t SgtVerdict_AnonymizePath(const char* path, const char* profile, char* out, size_t outLen) {
    if (!out || !outLen) return 0;
    out[0] = 0;
    if (!path) return 0;
    const size_t skip = SgtVerdict_ProfilePrefix(path, profile);
    size_t used = 0;
    const char* parts[2] = { skip ? "%USERPROFILE%" : "", path + skip };
    for (int p = 0; p < 2; ++p)
        for (const char* s = parts[p]; *s && used + 1 < outLen; ++s) out[used++] = *s;
    out[used] = 0;
    return used;
}

// --- plugin_load path bytes (sgt review M1) --------------------------------------------------------
// plugin_load hands its argument to LoadLibraryExA, which reads the bytes in the ANSI (file API) code
// page, so the old UTF-8 command never loaded from a non-ASCII folder. The bridge supplies the real
// conversions (WideCharToMultiByte / MultiByteToWideChar on the file-API code page,
// GetShortPathNameW); each returns the count written before the terminator, or -1 when there is no
// exact form or no room.
struct SgtPathCodec {
    void* context;
    int (*ToAnsi)(void* context, const wchar_t* in, char* out, int outLen);
    int (*FromAnsi)(void* context, const char* in, wchar_t* out, int outLen);
    int (*ToShort)(void* context, const wchar_t* in, wchar_t* out, int outLen);
};
enum SgtLoadPath {
    SGT_LOAD_PATH_ANSI = 1,      // the path itself, in the code page
    SGT_LOAD_PATH_SHORT = 2,     // its 8.3 short path, in the code page
    SGT_LOAD_PATH_INVALID = -1,  // the engine rules refuse the path (relative, quote, ';', device name...)
    SGT_LOAD_PATH_NO_ANSI = -2,  // no exact code-page form and no usable short path: report, do not load
    SGT_LOAD_PATH_TOO_LONG = -3  // its exact code-page bytes (or its short path's) pass MAX_PATH: report, do not load
};

// The code-page bytes of path when they decode back to exactly path, fit CPlugin::Load's MAX_PATH copy
// and hold nothing that ends or splits the command. out gets them, terminated. tooLong (optional) is
// set when the bytes are exact and clean but longer than that copy takes.
inline bool SgtVerdict_AnsiRoundTrip(const wchar_t* path, const SgtPathCodec& codec, char* out, int outLen,
    bool* tooLong = NULL) {
    if (tooLong) *tooLong = false;
    if (!codec.ToAnsi || !codec.FromAnsi || !out || outLen <= 0) return false;
    out[0] = 0;
    const int n = codec.ToAnsi(codec.context, path, out, outLen);
    if (n <= 0 || n >= outLen) { out[0] = 0; return false; }
    out[n] = 0;
    for (int i = 0; i < n; ++i) {
        const unsigned char b = (unsigned char)out[i];
        if (!b || b < 32 || b == 127 || b == '"' || b == ';') { out[0] = 0; return false; }
    }
    wchar_t back[SGT_VERDICT_MAX_PATH_CHARS];
    const int m = codec.FromAnsi(codec.context, out, back, SGT_VERDICT_MAX_PATH_CHARS);
    int i = 0;
    if (m >= 0 && m < SGT_VERDICT_MAX_PATH_CHARS)
        while (i <= m && back[i] == path[i] && path[i]) ++i;
    if (m < 0 || m >= SGT_VERDICT_MAX_PATH_CHARS || i != m || path[m] != 0) { out[0] = 0; return false; }
    if (n > SGT_VERDICT_MAX_LOAD_PATH_BYTES) { out[0] = 0; if (tooLong) *tooLong = true; return false; }
    return true;
}

// Writes `plugin_load "<path bytes>"` for the sibling sourceghostingtool.dll: the path itself when it
// converts exactly, else its 8.3 short path when that does, else nothing. Every path that is used
// first passes the old command builder's engine rules (sgt_autoload_policy.h). On failure command is
// empty and nothing must be loaded; the caller reports why: TOO_LONG when the path or its short path
// converts exactly but is longer than MAX_PATH, NO_ANSI when neither has an exact code-page form.
inline SgtLoadPath SgtVerdict_PluginLoadCommand(const wchar_t* path, size_t pathCapacity, const SgtPathCodec& codec,
    char* command, size_t commandCapacity) {
    if (command && commandCapacity) command[0] = 0;
    if (!path || !command || !commandCapacity) return SGT_LOAD_PATH_INVALID;
    // The rules check writes a UTF-8 command into command; it is replaced below.
    if (!sgt::autoload::BuildPluginLoadCommand(path, pathCapacity, command, commandCapacity)) {
        command[0] = 0;
        return SGT_LOAD_PATH_INVALID;
    }
    command[0] = 0;
    char bytes[SGT_VERDICT_MAX_PATH_CHARS * 3];
    SgtLoadPath kind = SGT_LOAD_PATH_NO_ANSI;
    bool tooLong = false, shortTooLong = false;
    if (SgtVerdict_AnsiRoundTrip(path, codec, bytes, (int)sizeof(bytes), &tooLong)) {
        kind = SGT_LOAD_PATH_ANSI;
    } else if (codec.ToShort) {
        wchar_t shortPath[SGT_VERDICT_MAX_PATH_CHARS];
        const int n = codec.ToShort(codec.context, path, shortPath, SGT_VERDICT_MAX_PATH_CHARS);
        if (n > 0 && n < SGT_VERDICT_MAX_PATH_CHARS) {
            shortPath[n] = 0;
            const bool rules = sgt::autoload::BuildPluginLoadCommand(shortPath, SGT_VERDICT_MAX_PATH_CHARS, command, commandCapacity);
            command[0] = 0;
            if (rules && SgtVerdict_AnsiRoundTrip(shortPath, codec, bytes, (int)sizeof(bytes), &shortTooLong)) kind = SGT_LOAD_PATH_SHORT;
        }
    }
    if (kind == SGT_LOAD_PATH_NO_ANSI) return tooLong || shortTooLong ? SGT_LOAD_PATH_TOO_LONG : kind;
    static const char prefix[] = "plugin_load \"";
    size_t length = 0;
    while (bytes[length]) ++length;
    if (sizeof(prefix) - 1 + length + 2 > commandCapacity) return SGT_LOAD_PATH_TOO_LONG;
    size_t used = 0;
    for (size_t i = 0; i < sizeof(prefix) - 1; ++i) command[used++] = prefix[i];
    for (size_t i = 0; i < length; ++i) command[used++] = bytes[i];
    command[used++] = '"';
    command[used] = 0;
    return kind;
}

#endif
