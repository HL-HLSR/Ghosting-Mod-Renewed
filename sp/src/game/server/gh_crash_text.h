#ifndef GH_CRASH_TEXT_H
#define GH_CRASH_TEXT_H
// The pure text of the crash log written by CrashHandler.cpp: the section names, the exception
// names, the access-violation line, address -> module+offset, %USERPROFILE% in every line, the
// console ring, the headline, and the explorer command behind the crash window's Open folder.
// No windows.h, no Source headers, no heap, no CRT calls: the crash path runs it on the faulting
// thread. Every writer cuts at outLen - 1, always terminates (when outLen > 0) and returns the
// length written. Tested by tools/saveload_lab/crash_text_tests.cpp.
#include <stddef.h>
#include "sgt_verdict.h"   // SgtVerdict_ProfilePrefix: the one user-profile matcher

#define GH_CRASH_SECTION_COUNT 14
// Bytes of one path the profile rewrite looks at (profile and candidate copies on the stack).
#define GH_CRASH_PATH_MAX 520
// server.dll's purecall handler raises this (non-continuable); CrashHandler.cpp's vectored handler
// takes it as fatal besides the 0xC0000000 class. Customer bit set, so no system code is ever it.
#define GH_CRASH_PURECALL_CODE 0xE0474801u

// --- section names ----------------------------------------------------------------------------------
// The log's "== NAME ==" sections, in order; NULL outside [0, GH_CRASH_SECTION_COUNT).
inline const char* GhCrash_Section(int i) {
    static const char* const names[GH_CRASH_SECTION_COUNT] = {
        "SUMMARY", "EXCEPTION", "REGISTERS", "CODE", "STACK MEMORY", "CALL STACK (faulting thread)",
        "OTHER THREADS", "GAME", "LAST CONSOLE OUTPUT", "SYSTEM", "MEMORY HISTORY", "MODULES", "BUILD", "FILES",
    };
    return i >= 0 && i < GH_CRASH_SECTION_COUNT ? names[i] : NULL;
}

// --- exception names --------------------------------------------------------------------------------
// The names of CrashHandler.cpp's old ExceptionCodeString (with EXCEPTION_ILLEGAL_INSTRUCTION under
// its own name), the heap / CRT fail-fast codes, and server.dll's pure-call code.
inline const char* GhCrash_ExceptionName(unsigned code) {
    switch (code) {
    case 0xC0000005u: return "EXCEPTION_ACCESS_VIOLATION";
    case 0xC000008Cu: return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case 0x80000003u: return "EXCEPTION_BREAKPOINT";
    case 0x80000002u: return "EXCEPTION_DATATYPE_MISALIGNMENT";
    case 0xC000008Du: return "EXCEPTION_FLT_DENORMAL_OPERAND";
    case 0xC000008Eu: return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case 0xC000008Fu: return "EXCEPTION_FLT_INEXACT_RESULT";
    case 0xC0000090u: return "EXCEPTION_FLT_INVALID_OPERATION";
    case 0xC0000091u: return "EXCEPTION_FLT_OVERFLOW";
    case 0xC0000092u: return "EXCEPTION_FLT_STACK_CHECK";
    case 0xC0000093u: return "EXCEPTION_FLT_UNDERFLOW";
    case 0xC000001Du: return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case 0xC0000006u: return "EXCEPTION_IN_PAGE_ERROR";
    case 0xC0000094u: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case 0xC0000095u: return "EXCEPTION_INT_OVERFLOW";
    case 0xC0000026u: return "EXCEPTION_INVALID_DISPOSITION";
    case 0xC0000008u: return "EXCEPTION_INVALID_HANDLE";
    case 0xC0000025u: return "EXCEPTION_NONCONTINUABLE_EXCEPTION";
    case 0xC0000096u: return "EXCEPTION_PRIV_INSTRUCTION";
    case 0x80000004u: return "EXCEPTION_SINGLE_STEP";
    case 0xC00000FDu: return "EXCEPTION_STACK_OVERFLOW";
    case 0x80000029u: return "STATUS_UNWIND_CONSOLIDATE";
    case 0xC0000374u: return "STATUS_HEAP_CORRUPTION";
    case 0xC0000409u: return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xC0000417u: return "STATUS_INVALID_CRUNTIME_PARAMETER";
    case GH_CRASH_PURECALL_CODE: return "GH_PURE_VIRTUAL_CALL";   // raised by server.dll's purecall handler
    default: return "UNKNOWN_EXCEPTION";
    }
}

// --- the writer ---------------------------------------------------------------------------------------
// Appends into out[0, room); what does not fit is dropped. Done() terminates.
struct GhCrashWriter {
    char* buf;
    int room, used;
    void Put(char c) { if (used < room) buf[used++] = c; }
    void Puts(const char* s) { if (s) while (*s) Put(*s++); }
    // "0x" and upper-case hex digits, at least minDigits of them (at most 8).
    void Hex(unsigned v, int minDigits) {
        static const char digits[] = "0123456789ABCDEF";
        char tmp[8];
        int n = 0;
        do { tmp[n++] = digits[v & 15u]; v >>= 4; } while (v && n < 8);
        while (n < minDigits && n < 8) tmp[n++] = '0';
        Puts("0x");
        while (n) Put(tmp[--n]);
    }
    void Dec(unsigned v) {
        char tmp[10];
        int n = 0;
        do { tmp[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 10);
        while (n) Put(tmp[--n]);
    }
    int Done() { buf[used] = 0; return used; }
};
// The writer over out, or false when there is no room for even the terminator.
inline bool GhCrash_Writer(char* out, int outLen, GhCrashWriter& w) {
    if (!out || outLen <= 0) return false;
    w.buf = out;
    w.room = outLen - 1;
    w.used = 0;
    out[0] = 0;
    return true;
}

// --- the access-violation line -----------------------------------------------------------------------
// ExceptionInformation[0] / [1] of an access violation: "read of address 0x00000010",
// "write of address ...", "execute (DEP) of address ...", else "access kind N of address ...".
inline int GhCrash_DescribeAccess(unsigned avKind, unsigned address, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    if (avKind == 0) w.Puts("read");
    else if (avKind == 1) w.Puts("write");
    else if (avKind == 8) w.Puts("execute (DEP)");
    else { w.Puts("access kind "); w.Dec(avKind); }
    w.Puts(" of address ");
    w.Hex(address, 8);
    return w.Done();
}

// --- modules ------------------------------------------------------------------------------------------
struct GhCrashModule {
    unsigned base;
    unsigned size;
    const char* name;   // the file name ("server.dll")
};

// Index of the first module whose [base, base + size) holds addr, or -1.
inline int GhCrash_FindModule(const GhCrashModule* mods, int count, unsigned addr) {
    if (!mods) return -1;
    for (int i = 0; i < count; ++i)
        if (addr - mods[i].base < mods[i].size) return i;   // unsigned: below base wraps high
    return -1;
}

// "server.dll+0x1A2B3C" inside a named module, else the raw "0x12345678".
inline int GhCrash_FormatAddress(const GhCrashModule* mods, int count, unsigned addr, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    const int m = GhCrash_FindModule(mods, count, addr);
    if (m >= 0 && mods[m].name && mods[m].name[0]) {
        w.Puts(mods[m].name);
        w.Put('+');
        w.Hex(addr - mods[m].base, 1);
    } else {
        w.Hex(addr, 8);
    }
    return w.Done();
}

// --- %USERPROFILE% -------------------------------------------------------------------------------------
inline bool GhCrash_IsWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
// A character no Windows path holds: the path before it has ended (a quoted folder is still a folder).
inline bool GhCrash_EndsPath(char c) {
    return (unsigned char)c < 32 || c == '"' || c == '<' || c == '>' || c == '|' || c == '*' || c == '?';
}

// Length of the user-profile folder at the start of path, or 0, by SgtVerdict_ProfilePrefix.
// masked is the real profile (trailing separators dropped, profileLen long) with its first character
// replaced by '*', or NULL when the profile is unknown. SgtVerdict_ProfilePrefix falls back to any
// X:\Users\<name> when the real profile does not match; with the real profile known only that folder
// may match (C:\Users\Petr is not C:\Users\Ivan), so the first character is compared here, by the
// same rule, and masked in the candidate too: the profile comparison is unchanged and the
// standard-root fallback, which needs a drive letter there, cannot fire. '*' is in no path.
inline int GhCrash_ProfileAt(const char* path, const char* profile, const char* masked, int profileLen) {
    if (masked) {
        const char a = path[0], b = profile[0];
        if (!((SgtVerdict_IsSep(a) && SgtVerdict_IsSep(b)) || SgtVerdict_Lower(a) == SgtVerdict_Lower(b))) return 0;
    } else {
        // The standard roots start with a drive letter and ':'.
        const char drive = SgtVerdict_Lower(path[0]);
        if (!(drive >= 'a' && drive <= 'z') || path[1] != ':') return 0;
    }
    // The candidate: path up to where it must end, and with a real profile one character past it
    // (the separator or end SgtVerdict_ProfilePrefix wants after the folder).
    char candidate[GH_CRASH_PATH_MAX];
    const int cap = masked ? profileLen + 1 : GH_CRASH_PATH_MAX - 1;
    int n = 0;
    while (n < cap && path[n] && !GhCrash_EndsPath(path[n])) { candidate[n] = path[n]; ++n; }
    // The real profile followed by ';' is a whole path too (a ;-separated list such as a symbol
    // search path); "C:\Users\Ivanov" still is not "C:\Users\Ivan".
    if (masked && n == profileLen + 1 && candidate[profileLen] == ';') n = profileLen;
    candidate[n] = 0;
    if (!n) return 0;
    if (masked) candidate[0] = '*';
    return (int)SgtVerdict_ProfilePrefix(candidate, masked);
}

// in with every user-profile folder that starts a path written as %USERPROFILE%. A path starts at the
// line start or after anything but a letter, digit or '_' ("xC:\Users\..." is not one). profile is
// the real folder (any case, '\' or '/', trailing separators ignored); NULL, empty, only separators
// or longer than GH_CRASH_PATH_MAX - 2 means unknown, and then the standard roots
// X:\Users\<name> and X:\Documents and Settings\<name> count as the profile. Pass the real profile
// whenever it is known: the standard-root guess takes everything up to the next separator as the
// name, so it can swallow the rest of a line. in and out must not overlap (out is written while in
// is still being read).
inline int GhCrash_RewriteProfile(const char* in, const char* profile, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    if (!in) return w.Done();
    // The real profile without its trailing separators, when it is there and fits the copies
    // (masked here, candidate + the character after it in GhCrash_ProfileAt).
    char masked[GH_CRASH_PATH_MAX];
    int profileLen = 0;
    bool real = false;
    if (profile) {
        while (profileLen < GH_CRASH_PATH_MAX && profile[profileLen]) ++profileLen;
        if (!profile[profileLen]) {
            while (profileLen && SgtVerdict_IsSep(profile[profileLen - 1])) --profileLen;
            real = profileLen > 0 && profileLen <= GH_CRASH_PATH_MAX - 2;
        }
    }
    if (real) {
        for (int k = 0; k < profileLen; ++k) masked[k] = profile[k];
        masked[0] = '*';
        masked[profileLen] = 0;
    }
    for (int i = 0; in[i]; ) {
        if (i == 0 || !GhCrash_IsWordChar(in[i - 1])) {
            const int n = GhCrash_ProfileAt(in + i, profile, real ? masked : NULL, profileLen);
            if (n > 0) {
                w.Puts("%USERPROFILE%");
                i += n;
                continue;
            }
        }
        w.Put(in[i++]);
    }
    return w.Done();
}

// --- the symbol search path ------------------------------------------------------------------------------
// in, a ';'-separated dbghelp search path, without every element that would make dbghelp reach the
// network: a symbol server or cache (any '*': srv*, symsrv*, cache*), a share (two separators first:
// \\server, //server) or a URL (a ':' anywhere but right after a drive letter). Empty elements go
// too; the rest keep their order, joined by ';'. The crash path must not download symbols.
// dropped (optional) counts the network elements only - a path whose count is 0 needs no change,
// even when empty elements (StackWalker's trailing ';') went.
inline int GhCrash_LocalSearchPath(const char* in, char* out, int outLen, int* dropped = NULL) {
    if (dropped) *dropped = 0;
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    if (!in) return w.Done();
    bool any = false;
    for (int i = 0; in[i]; ) {
        const int start = i;
        bool network = false;
        for (; in[i] && in[i] != ';'; ++i)
            if (in[i] == '*' || (in[i] == ':' && i - start != 1)) network = true;
        const int len = i - start;
        if (len >= 2 && SgtVerdict_IsSep(in[start]) && SgtVerdict_IsSep(in[start + 1])) network = true;
        if (len > 0 && !network) {
            if (any) w.Put(';');
            for (int k = start; k < i; ++k) w.Put(in[k]);
            any = true;
        } else if (len > 0 && dropped) {
            ++*dropped;
        }
        if (in[i] == ';') ++i;
    }
    return w.Done();
}

// --- addresses and accounts in console lines and the command line --------------------------------------
// GhCrash_MaskPrivate's kinds: a LAST CONSOLE OUTPUT line, or the launch command line.
enum { GH_CRASH_MASK_CONSOLE = 0, GH_CRASH_MASK_COMMAND_LINE = 1 };

inline bool GhCrash_IsDigit(char c) { return c >= '0' && c <= '9'; }
inline bool GhCrash_IsBlank(char c) { return c == ' ' || c == '\t'; }
// strlen(word) when s starts with word (exactly / in any ASCII case), else 0.
inline int GhCrash_StartsWith(const char* s, const char* word) {
    int n = 0;
    while (word[n]) { if (s[n] != word[n]) return 0; ++n; }
    return n;
}
inline int GhCrash_StartsWithNoCase(const char* s, const char* word) {
    int n = 0;
    while (word[n]) { if (SgtVerdict_Lower(s[n]) != SgtVerdict_Lower(word[n])) return 0; ++n; }
    return n;
}
// Length of a dotted quad at s (four parts of 1-3 digits, each 0-255) with an optional :port of 1-5
// digits, or 0. Not one when a digit follows a part or '.' and a digit follow the last ("1.0.0.1.5" is a
// version); a sentence's full stop may follow. The caller checks what stands before s.
inline int GhCrash_IPv4At(const char* s) {
    int i = 0;
    for (int part = 0; part < 4; ++part) {
        if (part > 0) {
            if (s[i] != '.') return 0;
            ++i;
        }
        int digits = 0;
        unsigned v = 0;
        while (digits < 3 && GhCrash_IsDigit(s[i])) { v = v * 10u + (unsigned)(s[i] - '0'); ++i; ++digits; }
        if (!digits || v > 255u || GhCrash_IsDigit(s[i])) return 0;
    }
    if (s[i] == '.' && GhCrash_IsDigit(s[i + 1])) return 0;
    if (s[i] == ':' && GhCrash_IsDigit(s[i + 1])) {
        int j = i + 1, digits = 0;
        while (digits < 5 && GhCrash_IsDigit(s[j])) { ++j; ++digits; }
        if (!GhCrash_IsDigit(s[j])) i = j;
    }
    return i;
}
// 17 at a SteamID64 of an individual account (17 digits from 76561197960265728 to 76561202255233023,
// no digit after), else 0. The caller checks before.
inline int GhCrash_SteamIdAt(const char* s) {
    int n = 0;
    while (n < 18 && GhCrash_IsDigit(s[n])) ++n;
    if (n != 17) return 0;
    // Equal-length digit strings: the first difference decides, as for the numbers.
    static const char lo[] = "76561197960265728", hi[] = "76561202255233023";
    int k = 0;
    while (k < 17 && s[k] == lo[k]) ++k;
    if (k < 17 && s[k] < lo[k]) return 0;
    k = 0;
    while (k < 17 && s[k] == hi[k]) ++k;
    if (k < 17 && s[k] > hi[k]) return 0;
    return 17;
}
// Length of a run of digits at s (0 when none).
inline int GhCrash_DigitsAt(const char* s) {
    int n = 0;
    while (GhCrash_IsDigit(s[n])) ++n;
    return n;
}
// Length of "STEAM_X:Y:Z" (the engine's GetNetworkIDString) at s, or 0; STEAM_ID_PENDING / _LAN are no ID.
inline int GhCrash_Steam2At(const char* s) {
    int i = GhCrash_StartsWith(s, "STEAM_");
    if (!i) return 0;
    for (int part = 0; part < 3; ++part) {
        if (part > 0) {
            if (s[i] != ':') return 0;
            ++i;
        }
        const int d = GhCrash_DigitsAt(s + i);
        if (!d) return 0;
        i += d;
    }
    return i;
}
// Length of "[U:<universe>:<account>]" or "[U:<universe>:<account>:<instance>]" (CSteamID::Render of an
// individual account) at s, or 0.
inline int GhCrash_Steam3At(const char* s) {
    if (s[0] != '[' || s[1] != 'U' || s[2] != ':') return 0;
    int i = 3;
    for (int part = 0; part < 3; ++part) {
        if (part > 0) {
            if (s[i] == ']' && part == 2) return i + 1;
            if (s[i] != ':') return 0;
            ++i;
        }
        const int d = GhCrash_DigitsAt(s + i);
        if (!d) return 0;
        i += d;
    }
    return s[i] == ']' ? i + 1 : 0;
}
// Length of a command whose value is an address or an account, at s, or 0 (the caller checks the end).
// Ruling C7: gh_name (the ghost name, shown to everyone online) only counts on the command line.
inline int GhCrash_PrivateCommandAt(const char* s, bool consoleLine) {
    static const char* const names[] = {
        "gh_online_ip", "gh_chat_channel", "gh_chat_connect", "_gh_chat_twitch", "gh_run_name", "gh_demo_name",
        "gh_demo_start", "connect", "gh_name",
    };
    const int count = (int)(sizeof(names) / sizeof(names[0])) - (consoleLine ? 1 : 0);
    for (int k = 0; k < count; ++k) {
        const int n = GhCrash_StartsWithNoCase(s, names[k]);
        if (n) return n;
    }
    return 0;
}
// The span [start, end) of a console line that becomes "(hidden)", or false: the value of an echo
// "] <command> <value>" and of the engine's answer "\"<command>\" = <value>", the two persona lines
// of the old metadata dump, the Twitch channel in the gh_chat lines that print it (gh_presence.cpp,
// gh_chatbridge.cpp: quoted; or after "  twitch:  ", the old chat status line), the YouTube video id
// of "gh_chat_connect: youtube video \"<id>\"" (gh_presence.cpp, quoted), the player name of a
// `status` row (the engine's Host_Status_PrintClient: "#", "%6i" user id, "\"name\"", network id...),
// and the player name in the engine's "Sending full update to Client <name>" and
// "Dropped <name> from server (<reason>)" (baseclient.cpp; ruling C24).
// A second span [start2, end2) (start2 = -1: none) comes after the first: the numeric Twitch channel id
// of "gh_chat: connected to twitch channel \"<channel>\" (id <id>)." (gh_chatbridge.cpp), right after
// the channel's closing quote, up to the ')' (or the end of a line cut short).
inline bool GhCrash_HiddenSpan(const char* in, int& start, int& end, int& start2, int& end2) {
    end = 0;
    while (in[end]) ++end;
    start = -1;
    start2 = -1;
    end2 = -1;
    if (GhCrash_StartsWith(in, "    persona: \"")) {
        start = 13;
    } else if (in[0] == '#' && in[1] == ' ') {
        // A `status` row: "#", the user id ("%6i"), a blank, then the quoted name. Nothing after the
        // name holds a '"', so the name runs to the line's last one (or to its end, when open).
        int i = 1;
        while (in[i] == ' ') ++i;
        const int d = GhCrash_DigitsAt(in + i);
        if (d && in[i + d] == ' ' && in[i + d + 1] == '"') {
            start = i + d + 2;
            for (int k = start; k < end; ++k)
                if (in[k] == '"') {
                    int last = k;
                    for (int j = k + 1; j < end; ++j)
                        if (in[j] == '"') last = j;
                    end = last;
                    break;
                }
        }
    } else if (in[0] == ']' && in[1] == ' ') {
        const int n = GhCrash_PrivateCommandAt(in + 2, true);
        if (n && GhCrash_IsBlank(in[2 + n])) {
            int i = 2 + n;
            while (GhCrash_IsBlank(in[i])) ++i;
            start = i;
        }
    } else if (in[0] == '"') {
        const int n = GhCrash_PrivateCommandAt(in + 1, true);
        if (n && in[1 + n] == '"' && in[2 + n] == ' ' && in[3 + n] == '=' && in[4 + n] == ' ') start = 5 + n;
    } else if (GhCrash_StartsWith(in, "    SteamID64: ")) {
        for (int i = 0; in[i] && start < 0; ++i)
            if (GhCrash_StartsWith(in + i, ", persona \"")) start = i + 10;
    } else if (GhCrash_StartsWith(in, "  twitch:  ")) {
        if (!GhCrash_StartsWith(in + 11, "not connected") || in[11 + 13]) start = 11;
    } else if (GhCrash_StartsWith(in, "Sending full update to Client ")) {
        start = 30;   // C24: the player's name, the rest of the line (baseclient.cpp DevMsg)
    } else if (GhCrash_StartsWith(in, "Dropped ")) {
        // C24: "Dropped <name> from server (<reason>)" (baseclient.cpp ConMsg). The name ends at the
        // line's LAST " from server (": a name holding that text is still hidden whole (the reason
        // never holds it - and if it did, more is hidden, not less).
        int last = -1;
        for (int i = 8; in[i]; ++i)
            if (GhCrash_StartsWith(in + i, " from server (")) last = i;
        if (last >= 0) {
            start = 8;
            end = last;
        }
    } else {
        // The channel (or video id) between the quotes that follow one of these.
        static const char* const quoted[] = {
            "gh_chat: reconnecting to \"", "gh_chat: connected to twitch channel \"", "gh_chat: twitch channel \"",
            "gh_chat: twitch disconnected (\"", "gh_chat_connect: youtube video \"",
        };
        for (int k = 0; k < (int)(sizeof(quoted) / sizeof(quoted[0])) && start < 0; ++k) {
            const int n = GhCrash_StartsWith(in, quoted[k]);
            if (!n) continue;
            int i = n;
            while (in[i] && in[i] != '"') ++i;
            start = n;
            end = i;
            if (k == 1 && in[i] == '"') {
                const int id = GhCrash_StartsWith(in + i + 1, " (id ");
                if (id) {
                    int j = i + 1 + id;
                    while (in[j] && in[j] != ')') ++j;
                    if (j > i + 1 + id) {
                        start2 = i + 1 + id;
                        end2 = j;
                    }
                }
            }
        }
    }
    if (start < 0 || start >= end) {
        // No first span (an empty channel): the id alone is still hidden.
        start = start2;
        end = end2;
        start2 = -1;
        end2 = -1;
    }
    return start >= 0 && start < end;
}

// in with no address or account left: every dotted quad (and its :port) as <ip>, every SteamID64, every
// STEAM_X:Y:Z and every [U:x:y(:z)] as <steamid> (an address or SteamID64 not next to a digit; an
// address not after "digit."); in a console line the spans of
// GhCrash_HiddenSpan as (hidden); in the command line the value after +gh_online_ip,
// +gh_chat_channel, +gh_chat_connect, +_gh_chat_twitch, +gh_run_name, +gh_demo_name, +gh_demo_start,
// +connect, +gh_name (a "quoted value" whole) as (hidden).
inline int GhCrash_MaskPrivate(const char* in, int kind, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    if (!in) return w.Done();
    int end = 0;
    while (in[end]) ++end;
    int hideStart = -1, hideEnd = -1, hideStart2 = -1, hideEnd2 = -1;
    if (kind != GH_CRASH_MASK_CONSOLE || !GhCrash_HiddenSpan(in, hideStart, hideEnd, hideStart2, hideEnd2)) {
        hideStart = end;
        hideEnd = end;
        hideStart2 = -1;
    }
    for (int i = 0; i < end; ) {
        if (i == hideStart && hideEnd > hideStart) {
            w.Puts("(hidden)");
            i = hideEnd;
            // The second span, if any, becomes the next one (it always lies after the first).
            if (hideStart2 >= i && hideEnd2 > hideStart2) {
                hideStart = hideStart2;
                hideEnd = hideEnd2;
            } else {
                hideStart = end;
                hideEnd = end;
            }
            hideStart2 = -1;
            continue;
        }
        const int stop = i < hideStart ? hideStart : end;   // no mask runs into the hidden span
        const char c = in[i];
        if (kind == GH_CRASH_MASK_COMMAND_LINE && c == '+' && (i == 0 || GhCrash_IsBlank(in[i - 1]))) {
            const int n = GhCrash_PrivateCommandAt(in + i + 1, false);
            int j = i + 1 + n;
            if (n && GhCrash_IsBlank(in[j])) {
                while (GhCrash_IsBlank(in[j])) ++j;
                if (in[j]) {
                    for (int k = i; k < j; ++k) w.Put(in[k]);   // the option and its blanks
                    if (in[j] == '"') {
                        ++j;
                        while (in[j] && in[j] != '"') ++j;
                        if (in[j]) ++j;
                    } else {
                        while (in[j] && !GhCrash_IsBlank(in[j])) ++j;
                    }
                    w.Puts("(hidden)");
                    i = j;
                    continue;
                }
            }
        }
        if (c == 'S' || c == '[') {
            const int sid = c == 'S' ? GhCrash_Steam2At(in + i) : GhCrash_Steam3At(in + i);
            if (sid && i + sid <= stop) {
                w.Puts("<steamid>");
                i += sid;
                continue;
            }
        }
        if (GhCrash_IsDigit(c) && (i == 0 || !GhCrash_IsDigit(in[i - 1]))) {
            const int id = GhCrash_SteamIdAt(in + i);
            if (id && i + id <= stop) {
                w.Puts("<steamid>");
                i += id;
                continue;
            }
            const bool afterVersionDot = i > 1 && in[i - 1] == '.' && GhCrash_IsDigit(in[i - 2]);
            const int ip = afterVersionDot ? 0 : GhCrash_IPv4At(in + i);
            if (ip && i + ip <= stop) {
                w.Puts("<ip>");
                i += ip;
                continue;
            }
        }
        w.Put(c);
        ++i;
    }
    return w.Done();
}

// --- the frame-pointer walk ------------------------------------------------------------------------------
// Reads the dword at addr into value; false when it cannot (the caller's VirtualQuery / __try).
typedef bool (*GhCrashReadDword)(void* ctx, unsigned addr, unsigned& value);
// A call stack without dbghelp: frames[0] = eip, then the return address of each EBP frame
// ([ebp] = the caller's ebp, [ebp + 4] = the return address) for as long as the reads work, the return
// address is not 0 and the chain goes strictly up the stack (dword-aligned). At most maxFrames.
inline int GhCrash_FrameWalk(unsigned eip, unsigned ebp, GhCrashReadDword read, void* ctx, unsigned* frames, int maxFrames) {
    if (!frames || maxFrames <= 0) return 0;
    int n = 0;
    frames[n++] = eip;
    if (!read) return n;
    while (n < maxFrames && ebp && !(ebp & 3u) && ebp <= 0xFFFFFFF7u) {
        unsigned next = 0, ret = 0;
        if (!read(ctx, ebp, next) || !read(ctx, ebp + 4, ret) || !ret) break;
        frames[n++] = ret;
        if (next <= ebp) break;
        ebp = next;
    }
    return n;
}

// --- the PE header of a mapped image -------------------------------------------------------------------
// base is a module as the loader mapped it (RVA = offset) and size its SizeOfImage. Every read is
// checked against size; the caller still reads under __try (a page may be gone).
inline bool GhCrash_Read16(const unsigned char* p, unsigned size, unsigned off, unsigned& v) {
    if (off > size || size - off < 2) return false;
    v = (unsigned)p[off] | ((unsigned)p[off + 1] << 8);
    return true;
}
inline bool GhCrash_Read32(const unsigned char* p, unsigned size, unsigned off, unsigned& v) {
    unsigned lo, hi;
    // The first read proves off + 2 <= size, so off + 2 does not wrap.
    if (!GhCrash_Read16(p, size, off, lo) || !GhCrash_Read16(p, size, off + 2, hi)) return false;
    v = lo | (hi << 16);
    return true;
}
// Offset of the "PE\0\0" headers, or 0 when base is not an MZ / PE image.
inline unsigned GhCrash_PeHeaders(const unsigned char* base, unsigned size) {
    unsigned mz, nt, sig;
    if (!base || !GhCrash_Read16(base, size, 0, mz) || mz != 0x5A4Du) return 0;
    if (!GhCrash_Read32(base, size, 0x3C, nt) || !nt || !GhCrash_Read32(base, size, nt, sig) || sig != 0x00004550u) return 0;
    return nt;
}
// The header's TimeDateStamp (link time, seconds since 1970 UTC).
inline bool GhCrash_PeTimeStamp(const unsigned char* base, unsigned size, unsigned& stamp) {
    const unsigned nt = GhCrash_PeHeaders(base, size);
    return nt && nt <= 0xFFFFFFFFu - 8 && GhCrash_Read32(base, size, nt + 8, stamp);
}
// The file version (VS_FIXEDFILEINFO dwFileVersionMS / LS) of the image's version resource: the
// resource directory's RT_VERSION (16), its first name, its first language, and in that
// VS_VERSIONINFO the fixed info's signature 0xFEEF04BD on a 32-bit boundary after the key. Reads the
// mapped image only: no file, no heap, no loader call (GetFileVersionInfo would take all three).
inline bool GhCrash_PeFileVersion(const unsigned char* base, unsigned size, unsigned& ms, unsigned& ls) {
    const unsigned nt = GhCrash_PeHeaders(base, size);
    if (!nt || nt > 0x0FFFFFFFu) return false;
    const unsigned opt = nt + 24;
    unsigned magic, count, resRva, resSize;
    if (!GhCrash_Read16(base, size, opt, magic)) return false;
    unsigned dirs;   // the data directories: PE32 at +96, PE32+ at +112 (the count just before)
    if (magic == 0x10Bu) dirs = opt + 96;
    else if (magic == 0x20Bu) dirs = opt + 112;
    else return false;
    if (!GhCrash_Read32(base, size, dirs - 4, count) || count < 3) return false;
    if (!GhCrash_Read32(base, size, dirs + 16, resRva) || !GhCrash_Read32(base, size, dirs + 20, resSize)) return false;
    if (!resRva || !resSize || resRva > 0x0FFFFFFFu) return false;
    unsigned dir = resRva, entry = 0;
    for (int level = 0; level < 3; ++level) {
        unsigned named, ids, target = 0;
        if (!GhCrash_Read16(base, size, dir + 12, named) || !GhCrash_Read16(base, size, dir + 14, ids)) return false;
        const unsigned first = dir + 16;
        bool found = false;
        if (level == 0) {
            // The ID entries follow the named ones.
            for (unsigned k = 0; k < ids && !found; ++k) {
                unsigned id;
                const unsigned e = first + (named + k) * 8;
                if (!GhCrash_Read32(base, size, e, id)) return false;
                if (id == 16 && GhCrash_Read32(base, size, e + 4, target)) found = true;
            }
        } else if (named + ids > 0) {
            found = GhCrash_Read32(base, size, first + 4, target);
        }
        if (!found) return false;
        const bool subdir = (target & 0x80000000u) != 0;
        if (level < 2) {
            if (!subdir) return false;
            dir = resRva + (target & 0x0FFFFFFFu);
        } else {
            if (subdir) return false;
            entry = resRva + (target & 0x0FFFFFFFu);
        }
    }
    unsigned dataRva, dataSize;
    if (!GhCrash_Read32(base, size, entry, dataRva) || !GhCrash_Read32(base, size, entry + 4, dataSize)) return false;
    if (dataRva > size || size - dataRva < dataSize) return false;
    for (unsigned off = 4; off <= 64 && off + 52 <= dataSize; off += 4) {
        unsigned sig;
        if (!GhCrash_Read32(base, size, dataRva + off, sig)) return false;
        if (sig == 0xFEEF04BDu)
            return GhCrash_Read32(base, size, dataRva + off + 8, ms) && GhCrash_Read32(base, size, dataRva + off + 12, ls);
    }
    return false;
}

// --- the mod folder from server.dll's own path ----------------------------------------------------------
// The crash .txt and .dmp go to the mod's own folder, the one with gameinfo.txt. DLLInit caches it from
// engine->GetGameDir; a crash before that has no cache, and server.dll lives in <mod>\bin\, so the folder
// above its own "bin" is the mod folder. modulePath is server.dll's path (GetModuleFileNameA). Writes that
// folder without trailing separators and returns its length; 0 and "" when the path has no file name, the
// file's folder is not named bin (ASCII, any case, either separator), nothing stands above bin, or out is
// too small (never a cut path).
inline bool GhCrash_IsSlash(char c) { return c == '\\' || c == '/'; }
inline int GhCrash_ModDirFromModulePath(const char* modulePath, char* out, int outLen) {
    if (!out || outLen <= 0) return 0;
    out[0] = 0;
    if (!modulePath) return 0;
    int end = 0;
    while (modulePath[end]) ++end;
    int name = end;                                   // start of the file name
    while (name > 0 && !GhCrash_IsSlash(modulePath[name - 1])) --name;
    if (name == 0 || name == end) return 0;           // no folder, or no file name
    int binEnd = name;
    while (binEnd > 0 && GhCrash_IsSlash(modulePath[binEnd - 1])) --binEnd;
    int bin = binEnd;
    while (bin > 0 && !GhCrash_IsSlash(modulePath[bin - 1])) --bin;
    if (binEnd - bin != 3 || SgtVerdict_Lower(modulePath[bin]) != 'b' || SgtVerdict_Lower(modulePath[bin + 1]) != 'i' ||
        SgtVerdict_Lower(modulePath[bin + 2]) != 'n')
        return 0;
    int mod = bin;
    while (mod > 0 && GhCrash_IsSlash(modulePath[mod - 1])) --mod;
    if (mod == 0 || mod + 1 > outLen) return 0;
    for (int k = 0; k < mod; ++k) out[k] = modulePath[k];
    out[mod] = 0;
    return mod;
}

// --- the console ring -----------------------------------------------------------------------------------
// The last kLines console lines, each cut to kWidth - 1 characters. Append splits on '\n', drops
// '\r' and joins fragments without a newline into one line (the unfinished line is the newest).
// Plain arrays, no heap, no locking (the caller locks). All-zero is the empty ring, so a static one
// is usable before its constructor ran.
// Append(s, true) marks every line s starts or joins as a chat echo (lab finding D15): the report
// prints such a line as GH_CRASH_CHAT_LINE_HIDDEN (GhCrash_RingLineOut). A line stays marked once any
// marked text joined it (more hidden, never less); a new line starts unmarked unless marked text
// starts it.
struct GhCrashRing {
    enum { kLines = 300, kWidth = 256 };
    char text[kLines][kWidth];
    unsigned char hidden[kLines];   // 1 = a chat echo joined this line
    int first;     // slot of the oldest line
    int count;     // lines held, the unfinished one included
    int openLen;   // length of the unfinished line
    bool open;     // the newest line is still unfinished

    GhCrashRing() { Clear(); }
    void Clear() { first = 0; count = 0; openLen = 0; open = false; }
    void Append(const char* s, bool chatEcho = false) {
        if (!s) return;
        for (; *s; ++s) {
            const char c = *s;
            if (c == '\r') continue;
            if (!open) StartLine();
            if (chatEcho) hidden[Newest()] = 1;
            if (c == '\n') { open = false; continue; }
            if (openLen < kWidth - 1) {
                char* line = text[Newest()];
                line[openLen++] = c;
                line[openLen] = 0;
            }
        }
    }
    int Count() const { return count; }
    // 0 = the oldest; "" outside [0, Count()).
    const char* Line(int i) const { return i >= 0 && i < count ? text[(first + i) % kLines] : ""; }
    // Whether line i (0 = the oldest) holds a chat echo; false outside [0, Count()).
    bool Hidden(int i) const { return i >= 0 && i < count && hidden[(first + i) % kLines] != 0; }

private:
    int Newest() const { return (first + count - 1) % kLines; }
    // A new empty, unmarked newest line; a full ring drops its oldest.
    void StartLine() {
        if (count < kLines) ++count;
        else first = (first + 1) % kLines;
        text[Newest()][0] = 0;
        hidden[Newest()] = 0;
        openLen = 0;
        open = true;
    }
};

// What the report prints for a chat echo line: no name, no text, one line for one line.
#define GH_CRASH_CHAT_LINE_HIDDEN "(chat line hidden)"

// Line i of the ring as the report prints it: GH_CRASH_CHAT_LINE_HIDDEN for a chat echo, otherwise
// the line through GhCrash_MaskPrivate (console kind). Returns the length written, like the writer.
inline int GhCrash_RingLineOut(const GhCrashRing& ring, int i, char* out, int outLen) {
    if (ring.Hidden(i)) {
        GhCrashWriter w;
        if (!GhCrash_Writer(out, outLen, w)) return 0;
        w.Puts(GH_CRASH_CHAT_LINE_HIDDEN);
        return w.Done();
    }
    return GhCrash_MaskPrivate(ring.Line(i), GH_CRASH_MASK_CONSOLE, out, outLen);
}

// Where LAST CONSOLE OUTPUT comes from (final review D17). The ring when it holds lines; otherwise
// the console.log tail (-condebug) - but that copy carries no chat marks, so once a chat echo was
// printed this session (GhCrash_ChatEchoBegin) the tail is not used at all and the section says why.
// LOG_TAIL is a try: the caller reports NONE when the file cannot be read.
enum {
    GH_CRASH_CONSOLE_RING = 0,
    GH_CRASH_CONSOLE_LOG_TAIL = 1,
    GH_CRASH_CONSOLE_NONE_CHAT = 2,   // "source: none (console.log carries chat lines without marks)"
    GH_CRASH_CONSOLE_NONE = 3,
};
inline int GhCrash_ConsoleSource(bool ringHasLines, bool condebug, bool chatEchoed) {
    if (ringHasLines) return GH_CRASH_CONSOLE_RING;
    if (!condebug) return GH_CRASH_CONSOLE_NONE;
    return chatEchoed ? GH_CRASH_CONSOLE_NONE_CHAT : GH_CRASH_CONSOLE_LOG_TAIL;
}

// --- the headline ----------------------------------------------------------------------------------------
// "EXCEPTION_ACCESS_VIOLATION in server.dll+0x1A2B3C"; no " in ..." without a place.
inline int GhCrash_HeadlineLine(const char* exceptionName, const char* where, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Puts(exceptionName ? exceptionName : "UNKNOWN_EXCEPTION");
    if (where && where[0]) {
        w.Puts(" in ");
        w.Puts(where);
    }
    return w.Done();
}

// --- the console hook at DLLShutdown and DLLInit (rulings R6, C22) ------------------------------------
// The engine sets tier0's spew function back to tier0's default (SpewOutputFunc(0) at the end of
// Sys_ShutdownGame) BEFORE it calls server.dll's DLLShutdown, so at DLLShutdown the hook is usually out
// of the chain already. Pointers are compared only, never called. tier0Default is NULL when not known.
enum {
    GH_CRASH_SPEW_RESTORE = 0,   // ours is current: put the saved previous function back
    GH_CRASH_SPEW_LEAVE = 1,     // tier0's default, the saved previous one or none is current: none of
                                 // them calls ours (the previous one was there before ours existed)
    GH_CRASH_SPEW_PIN = 2,       // an unknown function is current (it may call ours), or a crash report is
                                 // running server.dll code: server.dll must stay loaded
};
inline int GhCrash_SpewShutdownAction(const void* current, const void* ours, const void* savedPrev,
    const void* tier0Default, bool crashBusy) {
    if (crashBusy) return GH_CRASH_SPEW_PIN;
    if (current && current == ours) return GH_CRASH_SPEW_RESTORE;
    if (!current || current == savedPrev || (tier0Default && current == tier0Default)) return GH_CRASH_SPEW_LEAVE;
    return GH_CRASH_SPEW_PIN;
}
// DLLInit while still marked as hooked (a pinned server.dll initialised again): the ring goes back on
// only while tier0 still reaches ours - ours is current, or the function that was on top of ours when
// the DLL pinned itself (pinnedTop, which calls ours) is. Otherwise ours is installed afresh.
enum { GH_CRASH_SPEW_REENABLE = 0, GH_CRASH_SPEW_INSTALL = 1 };
inline int GhCrash_SpewReinitAction(const void* current, const void* ours, const void* pinnedTop) {
    if (current && (current == ours || (pinnedTop && current == pinnedTop))) return GH_CRASH_SPEW_REENABLE;
    return GH_CRASH_SPEW_INSTALL;
}

// --- SUMMARY's minidump line -----------------------------------------------------------------------------
// Which flags wrote the dump (ruling C20): the full set (R2) on the first try, or MiniDumpNormal on the
// second after the first's error, or no dump with both errors. attempts: 0 = the file was not created,
// 1 = the full set only (it worked, or the file could not be rewound for a second try), 2 = both.
inline int GhCrash_DumpFlagsLine(int attempts, bool written, unsigned fullError, unsigned normalError, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Puts("minidump flags: ");
    if (attempts <= 0) {
        w.Puts("none tried (the file could not be created)");
    } else if (written && attempts == 1) {
        w.Puts("full set");
    } else if (written) {
        w.Puts("MiniDumpNormal after ");
        w.Hex(fullError, 8);
    } else {
        w.Puts("none written (full set ");
        w.Hex(fullError, 8);
        if (attempts >= 2) {
            w.Puts(", MiniDumpNormal ");
            w.Hex(normalError, 8);
            w.Put(')');
        } else {
            w.Puts(", no second try: the file could not be rewound)");
        }
    }
    return w.Done();
}

// --- the Open folder command ---------------------------------------------------------------------------
// X:\... or \\...
inline bool GhCrash_IsAbsoluteW(const wchar_t* p) {
    if (!p) return false;
    if (((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) && p[1] == L':' && p[2] == L'\\') return true;
    return p[0] == L'\\' && p[1] == L'\\';
}
inline int GhCrash_LengthW(const wchar_t* s) {
    int n = 0;
    while (s[n]) ++n;
    return n;
}
inline bool GhCrash_HasQuoteW(const wchar_t* s) {
    for (; *s; ++s) if (*s == L'"') return true;
    return false;
}

// A path Open folder can select: absolute, no '"', not ending in '\' (\" would escape the closing quote;
// a log file never does). The crash window enables the button by it (C22 M6), the command below
// refuses the rest.
inline bool GhCrash_CanSelectW(const wchar_t* path) {
    if (!GhCrash_IsAbsoluteW(path) || GhCrash_HasQuoteW(path)) return false;
    return path[GhCrash_LengthW(path) - 1] != L'\\';
}

// "<windowsDir>\explorer.exe" /select,"<path>" for CreateProcessW. False, and out empty, when windowsDir
// is not absolute or holds a '"', when GhCrash_CanSelectW refuses path, or when the command does not
// fit in outChars (terminator included).
inline bool GhCrash_BuildSelectCommand(const wchar_t* windowsDir, const wchar_t* path, wchar_t* out, int outChars) {
    if (!out || outChars <= 0) return false;
    out[0] = 0;
    if (!GhCrash_IsAbsoluteW(windowsDir) || GhCrash_HasQuoteW(windowsDir) || !GhCrash_CanSelectW(path)) return false;
    const int dirLen = GhCrash_LengthW(windowsDir);
    const wchar_t* sep = windowsDir[dirLen - 1] == L'\\' ? L"" : L"\\";
    const wchar_t* parts[6] = { L"\"", windowsDir, sep, L"explorer.exe\" /select,\"", path, L"\"" };
    int total = 0;
    for (int p = 0; p < 6; ++p) total += GhCrash_LengthW(parts[p]);
    if (total >= outChars) return false;
    int used = 0;
    for (int p = 0; p < 6; ++p)
        for (const wchar_t* s = parts[p]; *s; ++s) out[used++] = *s;
    out[used] = 0;
    return true;
}

// --- the Discord link ----------------------------------------------------------------------------------
// The owner's invite: shown in the crash window (a link), its MessageBoxA fallback and the log's FILES.
#define GH_CRASH_DISCORD_URL "https://discord.com/invite/8Np6brWBuz"
#define GH_CRASH_WIDE_(s) L##s
#define GH_CRASH_WIDE(s) GH_CRASH_WIDE_(s)
#define GH_CRASH_DISCORD_URL_W GH_CRASH_WIDE(GH_CRASH_DISCORD_URL)

// "<windowsDir>\explorer.exe" "https://discord.com/invite/8Np6brWBuz" for CreateProcessW: explorer hands
// a URL to the default browser. The URL is the constant above, never input. False, and out empty, when
// windowsDir is not absolute or holds a '"', or when the command does not fit in outChars (terminator
// included).
inline bool GhCrash_BuildDiscordCommand(const wchar_t* windowsDir, wchar_t* out, int outChars) {
    if (!out || outChars <= 0) return false;
    out[0] = 0;
    if (!GhCrash_IsAbsoluteW(windowsDir) || GhCrash_HasQuoteW(windowsDir)) return false;
    const int dirLen = GhCrash_LengthW(windowsDir);
    const wchar_t* sep = windowsDir[dirLen - 1] == L'\\' ? L"" : L"\\";
    const wchar_t* parts[6] = { L"\"", windowsDir, sep, L"explorer.exe\" \"", GH_CRASH_DISCORD_URL_W, L"\"" };
    int total = 0;
    for (int p = 0; p < 6; ++p) total += GhCrash_LengthW(parts[p]);
    if (total >= outChars) return false;
    int used = 0;
    for (int p = 0; p < 6; ++p)
        for (const wchar_t* s = parts[p]; *s; ++s) out[used++] = *s;
    out[used] = 0;
    return true;
}

#endif
