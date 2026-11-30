#ifndef GH_CRASH_POSIX_H
#define GH_CRASH_POSIX_H
// The pure text and parsers of the Linux crash handler (gh_crash_posix_handler.h): signal names and
// si_code meanings, the x86 page-fault access kind, /proc/self/maps, /proc/<pid>/status, stat and
// syscall lines, the ELF build id and dynamic symbols of a mapped module, file URIs for the crash
// window and the environment it runs with. No system headers, no syscalls, no heap: the faulting
// thread runs this. Tested by linux/tests/crash_posix_tests.cpp.
#include "gh_crash_text.h"   // GhCrashWriter, GhCrash_Writer

// Linux x86 signal numbers, spelled here so this header needs no system header.
enum { GH_SIG_ILL = 4, GH_SIG_TRAP = 5, GH_SIG_ABRT = 6, GH_SIG_BUS = 7, GH_SIG_FPE = 8, GH_SIG_SEGV = 11, GH_SIG_SYS = 31 };

// What the crash was, as the report and the window name it. A stack overflow is a SIGSEGV next to the
// stack pointer; a pure virtual call is server.so's own __cxa_pure_virtual (it raises SIGABRT).
enum { GH_CRASH_KIND_SIGNAL = 0, GH_CRASH_KIND_STACK_OVERFLOW = 1, GH_CRASH_KIND_PURECALL = 2 };

inline const char* GhCrashPosix_Name(int sig, int kind) {
    if (kind == GH_CRASH_KIND_PURECALL) return "GH_PURE_VIRTUAL_CALL";
    if (kind == GH_CRASH_KIND_STACK_OVERFLOW) return "STACK_OVERFLOW (SIGSEGV)";
    switch (sig) {
    case GH_SIG_SEGV: return "SIGSEGV";
    case GH_SIG_BUS: return "SIGBUS";
    case GH_SIG_FPE: return "SIGFPE";
    case GH_SIG_ILL: return "SIGILL";
    case GH_SIG_ABRT: return "SIGABRT";
    case GH_SIG_TRAP: return "SIGTRAP";
    case GH_SIG_SYS: return "SIGSYS";
    default: return "UNKNOWN_SIGNAL";
    }
}

// What si_code says (siginfo.h values): who sent the signal, or why the CPU raised it.
inline const char* GhCrashPosix_CodeText(int sig, int code) {
    switch (code) {
    case 0: return "sent by kill()";
    case -1: return "sent by sigqueue()";
    case -6: return "sent by tkill() / raise() / abort()";
    case 0x80: return "raised by the kernel (general protection fault)";
    default: break;
    }
    if (sig == GH_SIG_SEGV) {
        switch (code) {
        case 1: return "address not mapped";
        case 2: return "no permission for this access to a mapped page";
        case 3: return "bounds check failed";
        case 4: return "protection key check failed";
        }
    } else if (sig == GH_SIG_BUS) {
        switch (code) {
        case 1: return "misaligned address";
        case 2: return "address with no physical memory behind it";
        case 3: return "hardware error of the object (a mapped file cut short?)";
        }
    } else if (sig == GH_SIG_FPE) {
        switch (code) {
        case 1: return "integer divide by zero";
        case 2: return "integer overflow";
        case 3: return "floating-point divide by zero";
        case 4: return "floating-point overflow";
        case 5: return "floating-point underflow";
        case 6: return "floating-point inexact result";
        case 7: return "floating-point invalid operation";
        case 8: return "subscript out of range";
        }
    } else if (sig == GH_SIG_ILL) {
        switch (code) {
        case 1: return "illegal opcode";
        case 2: return "illegal operand";
        case 3: return "illegal addressing mode";
        case 4: return "illegal trap";
        case 5: return "privileged opcode";
        case 6: return "privileged register";
        case 7: return "coprocessor error";
        case 8: return "internal stack error";
        }
    } else if (sig == GH_SIG_TRAP) {
        switch (code) {
        case 1: return "breakpoint";
        case 2: return "trace trap";
        }
    }
    return "not known";
}

// The access of a SIGSEGV / SIGBUS from the x86 trap number and page-fault error code (REG_TRAPNO,
// REG_ERR): 0 read, 1 write, 8 execute (as Windows' access-violation kinds), -1 not known (no page
// fault: a general protection fault has no fault address of its own).
inline int GhCrashPosix_AccessKind(unsigned trapno, unsigned err, unsigned faultAddr, unsigned eip) {
    if (trapno != 14) return faultAddr && faultAddr == eip ? 8 : -1;
    if ((err & 16u) || faultAddr == eip) return 8;
    return (err & 2u) ? 1 : 0;
}

// "read of address 0x00000010", "write of address ...", "execute of address ...",
// "access of address ... (kind not known)".
inline int GhCrashPosix_DescribeAccess(int kind, unsigned address, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    w.Puts(kind == 0 ? "read" : kind == 1 ? "write" : kind == 8 ? "execute" : "access");
    w.Puts(" of address ");
    w.Hex(address, 8);
    if (kind != 0 && kind != 1 && kind != 8) w.Puts(" (kind not known)");
    return w.Done();
}

// A SIGSEGV within 64 KB below the stack pointer (or just above it): the thread ran out of stack.
inline bool GhCrashPosix_IsStackOverflow(int sig, unsigned faultAddr, unsigned esp) {
    return sig == GH_SIG_SEGV && faultAddr && esp - faultAddr + 64u <= 65536u + 64u;
}

// --- /proc text --------------------------------------------------------------------------------------
inline bool GhCrashPosix_IsHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
inline unsigned GhCrashPosix_HexValue(char c) {
    return c <= '9' ? (unsigned)(c - '0') : (unsigned)((c | 0x20) - 'a' + 10);
}
// Hex digits at s[*i] (an optional 0x first) into v; false when none or when it passes 32 bits.
inline bool GhCrashPosix_ReadHex(const char* s, int len, int* i, unsigned& v) {
    int k = *i;
    if (k + 1 < len && s[k] == '0' && (s[k + 1] == 'x' || s[k + 1] == 'X')) k += 2;
    const int start = k;
    unsigned long long acc = 0;
    while (k < len && GhCrashPosix_IsHex(s[k])) {
        acc = (acc << 4) | GhCrashPosix_HexValue(s[k]);
        if (acc > 0xFFFFFFFFull) return false;
        ++k;
    }
    if (k == start) return false;
    v = (unsigned)acc;
    *i = k;
    return true;
}
inline bool GhCrashPosix_ReadDec(const char* s, int len, int* i, unsigned long long& v) {
    int k = *i;
    const int start = k;
    unsigned long long acc = 0;
    while (k < len && s[k] >= '0' && s[k] <= '9') acc = acc * 10u + (unsigned)(s[k++] - '0');
    if (k == start) return false;
    v = acc;
    *i = k;
    return true;
}

// One /proc/self/maps line: "08048000-08049000 r-xp 00000000 08:02 1234   /path" (the path optional).
// Mappings past 4 GB (a 64-bit process) do not parse. path points into line, pathLen 0 without one.
struct GhMapsLine {
    unsigned start, end, offset;
    char perms[5];
    const char* path;
    int pathLen;
};
inline bool GhCrashPosix_ParseMapsLine(const char* line, int len, GhMapsLine& out) {
    int i = 0;
    if (!GhCrashPosix_ReadHex(line, len, &i, out.start) || i >= len || line[i] != '-') return false;
    ++i;
    if (!GhCrashPosix_ReadHex(line, len, &i, out.end) || out.end <= out.start || i >= len || line[i] != ' ') return false;
    ++i;
    if (i + 4 > len) return false;
    for (int k = 0; k < 4; ++k) out.perms[k] = line[i + k];
    out.perms[4] = 0;
    i += 4;
    if (i >= len || line[i] != ' ') return false;
    ++i;
    if (!GhCrashPosix_ReadHex(line, len, &i, out.offset)) return false;
    // device and inode
    for (int field = 0; field < 2; ++field) {
        while (i < len && line[i] == ' ') ++i;
        while (i < len && line[i] != ' ') ++i;
    }
    while (i < len && line[i] == ' ') ++i;
    out.path = line + i;
    out.pathLen = len - i;
    while (out.pathLen > 0 && (out.path[out.pathLen - 1] == '\n' || out.path[out.pathLen - 1] == ' ')) --out.pathLen;
    return true;
}

// The value of "Key:" in /proc/<pid>/status or /proc/meminfo text (kB there), or -1 when it is not in it.
inline long long GhCrashPosix_Field(const char* text, int len, const char* key) {
    int keyLen = 0;
    while (key[keyLen]) ++keyLen;
    for (int i = 0; i + keyLen <= len; ) {
        // at a line start
        int k = 0;
        while (k < keyLen && text[i + k] == key[k]) ++k;
        if (k == keyLen) {
            int j = i + keyLen;
            while (j < len && (text[j] == ' ' || text[j] == '\t')) ++j;
            unsigned long long v = 0;
            if (GhCrashPosix_ReadDec(text, len, &j, v)) return (long long)v;
            return -1;
        }
        while (i < len && text[i] != '\n') ++i;
        ++i;
    }
    return -1;
}

// Field n (1-based, as proc(5) numbers them) of /proc/<pid>/stat: 3 is the state letter (its
// character code), 14 utime, 15 stime, 22 starttime (clock ticks). The name in field 2 may hold spaces
// and ')' itself, so counting starts after the last ')'. False when the line has no such field.
inline bool GhCrashPosix_StatField(const char* text, int len, int n, unsigned long long& v) {
    int close = -1;
    for (int i = 0; i < len; ++i) if (text[i] == ')') close = i;
    if (close < 0 || n < 3) return false;
    int i = close + 1, field = 2;
    while (i < len) {
        while (i < len && text[i] == ' ') ++i;
        if (i >= len || text[i] == '\n') return false;
        ++field;
        if (field == n) {
            if (n == 3) { v = (unsigned char)text[i]; return true; }
            return GhCrashPosix_ReadDec(text, len, &i, v);
        }
        while (i < len && text[i] != ' ' && text[i] != '\n') ++i;
    }
    return false;
}

// /proc/<pid>/task/<tid>/syscall: "running", or "-1 sp pc" (blocked outside a syscall), or
// "nr a1 a2 a3 a4 a5 a6 sp pc". nr is -2 for "running" (no sp / pc), -1 outside a syscall.
inline bool GhCrashPosix_ParseSyscall(const char* text, int len, int& nr, unsigned& sp, unsigned& pc) {
    nr = -2; sp = 0; pc = 0;
    if (len >= 7 && text[0] == 'r' && text[1] == 'u' && text[2] == 'n') return true;
    int i = 0;
    bool neg = false;
    if (i < len && text[i] == '-') { neg = true; ++i; }
    unsigned long long n = 0;
    if (!GhCrashPosix_ReadDec(text, len, &i, n)) return false;
    nr = neg ? -(int)n : (int)n;
    unsigned values[8];
    int count = 0;
    while (count < 8) {
        while (i < len && text[i] == ' ') ++i;
        if (i >= len || text[i] == '\n') break;
        if (!GhCrashPosix_ReadHex(text, len, &i, values[count])) return false;
        ++count;
    }
    if (count < 2) return false;
    sp = values[count - 2];
    pc = values[count - 1];
    return true;
}

// --- the mapped ELF image ----------------------------------------------------------------------------
// base is where the loader mapped the module's first page (its ELF header), size the span of all its
// mappings. Every read is checked against size; pages inside the span may still be unmapped (the gaps
// between segments), so the caller reads under its fault guard.
inline bool GhCrashPosix_U16(const unsigned char* b, unsigned size, unsigned off, unsigned& v) {
    if (off > size || size - off < 2) return false;
    v = (unsigned)b[off] | ((unsigned)b[off + 1] << 8);
    return true;
}
inline bool GhCrashPosix_U32(const unsigned char* b, unsigned size, unsigned off, unsigned& v) {
    if (off > size || size - off < 4) return false;
    v = (unsigned)b[off] | ((unsigned)b[off + 1] << 8) | ((unsigned)b[off + 2] << 16) | ((unsigned)b[off + 3] << 24);
    return true;
}
// An ELF32 little-endian x86 image: its type (2 = executable, 3 = shared object), else 0.
inline unsigned GhCrashPosix_ElfType(const unsigned char* b, unsigned size) {
    if (size < 52 || b[0] != 0x7F || b[1] != 'E' || b[2] != 'L' || b[3] != 'F' || b[4] != 1 || b[5] != 1) return 0;
    unsigned type = 0, machine = 0;
    if (!GhCrashPosix_U16(b, size, 16, type) || !GhCrashPosix_U16(b, size, 18, machine) || machine != 3) return 0;
    return type == 2 || type == 3 ? type : 0;
}
// An image-relative offset from a virtual address: an executable's addresses are absolute (its
// first page sits at base), a shared object's are relative to base.
inline unsigned GhCrashPosix_Rel(unsigned type, unsigned imageBase, unsigned vaddr) {
    return type == 2 ? vaddr - imageBase : vaddr;
}
// Program header k: type, vaddr, memsz. False past the table.
inline bool GhCrashPosix_Phdr(const unsigned char* b, unsigned size, int k, unsigned& type, unsigned& vaddr, unsigned& memsz) {
    unsigned phoff = 0, phentsize = 0, phnum = 0;
    if (!GhCrashPosix_U32(b, size, 28, phoff) || !GhCrashPosix_U16(b, size, 42, phentsize) ||
        !GhCrashPosix_U16(b, size, 44, phnum) || phentsize < 32 || k < 0 || (unsigned)k >= phnum)
        return false;
    const unsigned at = phoff + (unsigned)k * phentsize;
    return GhCrashPosix_U32(b, size, at, type) && GhCrashPosix_U32(b, size, at + 8, vaddr) &&
           GhCrashPosix_U32(b, size, at + 20, memsz);
}
// The address of the first PT_LOAD (what vaddrs count from in an executable).
inline unsigned GhCrashPosix_FirstLoad(const unsigned char* b, unsigned size) {
    unsigned type = 0, vaddr = 0, memsz = 0;
    for (int k = 0; GhCrashPosix_Phdr(b, size, k, type, vaddr, memsz); ++k)
        if (type == 1) return vaddr & ~0xFFFu;
    return 0;
}

// The GNU build id (NT_GNU_BUILD_ID in a PT_NOTE) as lower-case hex, at most maxBytes of it; 0 and ""
// when the image has none.
inline int GhCrashPosix_BuildId(const unsigned char* b, unsigned size, int maxBytes, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    const unsigned elf = GhCrashPosix_ElfType(b, size);
    if (!elf) return w.Done();
    const unsigned imageBase = GhCrashPosix_FirstLoad(b, size);
    unsigned type = 0, vaddr = 0, memsz = 0;
    for (int k = 0; GhCrashPosix_Phdr(b, size, k, type, vaddr, memsz); ++k) {
        if (type != 4) continue;
        unsigned at = GhCrashPosix_Rel(elf, imageBase, vaddr);
        const unsigned end = at + memsz;
        if (end < at || end > size) continue;
        while (at + 12 <= end) {
            unsigned namesz = 0, descsz = 0, ntype = 0;
            if (!GhCrashPosix_U32(b, size, at, namesz) || !GhCrashPosix_U32(b, size, at + 4, descsz) ||
                !GhCrashPosix_U32(b, size, at + 8, ntype))
                break;
            const unsigned name = at + 12, desc = name + ((namesz + 3u) & ~3u);
            const unsigned next = desc + ((descsz + 3u) & ~3u);
            if (next < at || next > end) break;
            if (ntype == 3 && namesz == 4 && b[name] == 'G' && b[name + 1] == 'N' && b[name + 2] == 'U' && b[name + 3] == 0) {
                static const char digits[] = "0123456789abcdef";
                for (unsigned i = 0; i < descsz && (int)i < maxBytes; ++i) {
                    w.Put(digits[b[desc + i] >> 4]);
                    w.Put(digits[b[desc + i] & 15]);
                }
                return w.Done();
            }
            at = next;
        }
    }
    return w.Done();
}

// The dynamic section's pointer for tag, as an image offset. The loader may have relocated it in
// place (glibc does on i386: the dynamic section is writable), so an address inside the image counts
// as absolute, anything else as image-relative.
inline bool GhCrashPosix_DynPtr(const unsigned char* b, unsigned size, unsigned dyn, unsigned dynSize, unsigned tag, unsigned& off) {
    const unsigned base = (unsigned)(unsigned long)b;
    for (unsigned at = dyn; at + 8 <= dyn + dynSize; at += 8) {
        unsigned t = 0, v = 0;
        if (!GhCrashPosix_U32(b, size, at, t) || !GhCrashPosix_U32(b, size, at + 4, v) || t == 0) return false;
        if (t == tag) {
            off = (v >= base && v - base < size) ? v - base : v;
            return off < size;
        }
    }
    return false;
}

// The function symbol of the dynamic symbol table that holds addr (inside its st_size, or the
// nearest one before it when sizes are 0): its name in *name and addr's offset from it. False when the
// image has no dynamic symbols or none fits.
inline bool GhCrashPosix_Symbol(const unsigned char* b, unsigned size, unsigned addr, const char** name, unsigned* offset) {
    *name = 0; *offset = 0;
    const unsigned base = (unsigned)(unsigned long)b;
    const unsigned elf = GhCrashPosix_ElfType(b, size);
    if (!elf || addr - base >= size) return false;
    const unsigned imageBase = GhCrashPosix_FirstLoad(b, size);
    unsigned type = 0, vaddr = 0, memsz = 0, dyn = 0, dynSize = 0;
    for (int k = 0; GhCrashPosix_Phdr(b, size, k, type, vaddr, memsz); ++k)
        if (type == 2) { dyn = GhCrashPosix_Rel(elf, imageBase, vaddr); dynSize = memsz; }
    if (!dynSize || dyn >= size) return false;
    unsigned symtab = 0, strtab = 0, count = 0, hash = 0, strsz = 0;
    if (!GhCrashPosix_DynPtr(b, size, dyn, dynSize, 6, symtab) || !GhCrashPosix_DynPtr(b, size, dyn, dynSize, 5, strtab))
        return false;
    for (unsigned at = dyn; at + 8 <= dyn + dynSize; at += 8) {   // DT_STRSZ is a size, not a pointer
        unsigned t = 0, v = 0;
        if (!GhCrashPosix_U32(b, size, at, t) || !GhCrashPosix_U32(b, size, at + 4, v) || t == 0) break;
        if (t == 10) strsz = v;
    }
    if (GhCrashPosix_DynPtr(b, size, dyn, dynSize, 4, hash)) {
        GhCrashPosix_U32(b, size, hash + 4, count);                 // DT_HASH: nchain = the symbol count
    } else if (GhCrashPosix_DynPtr(b, size, dyn, dynSize, 0x6ffffef5u, hash)) {
        // DT_GNU_HASH: the highest symbol index any bucket's chain reaches, plus one.
        unsigned nbuckets = 0, symoffset = 0, bloomSize = 0;
        if (!GhCrashPosix_U32(b, size, hash, nbuckets) || !GhCrashPosix_U32(b, size, hash + 4, symoffset) ||
            !GhCrashPosix_U32(b, size, hash + 8, bloomSize))
            return false;
        const unsigned buckets = hash + 16 + bloomSize * 4, chains = buckets + nbuckets * 4;
        unsigned last = 0;
        for (unsigned k = 0; k < nbuckets; ++k) {
            unsigned v = 0;
            if (!GhCrashPosix_U32(b, size, buckets + k * 4, v)) return false;
            if (v > last) last = v;
        }
        if (last >= symoffset) {
            for (unsigned v = 0; GhCrashPosix_U32(b, size, chains + (last - symoffset) * 4, v); ++last)
                if (v & 1u) break;
            count = last + 1;
        } else {
            count = symoffset;
        }
    }
    if (!count || count > 1000000u) return false;
    const unsigned rel = addr - base;
    unsigned best = 0, bestValue = 0;
    bool found = false;
    for (unsigned k = 1; k < count; ++k) {
        const unsigned at = symtab + k * 16;
        unsigned stName = 0, stValue = 0, stSize = 0;
        if (!GhCrashPosix_U32(b, size, at, stName) || !GhCrashPosix_U32(b, size, at + 4, stValue) ||
            !GhCrashPosix_U32(b, size, at + 8, stSize) || at + 13 >= size)
            break;
        const unsigned info = b[at + 12];
        const unsigned shndx = (unsigned)b[at + 14] | ((unsigned)b[at + 15] << 8);
        if ((info & 15u) != 2 || !shndx || !stValue) continue;   // defined functions only
        const unsigned value = GhCrashPosix_Rel(elf, imageBase, stValue);
        if (value > rel) continue;
        if (stSize && rel - value >= stSize) continue;
        if (!found || value > bestValue || (value == bestValue && stSize)) { best = stName; bestValue = value; found = true; }
    }
    if (!found || (strsz && best >= strsz) || strtab + best >= size) return false;
    *name = (const char*)b + strtab + best;
    *offset = rel - bestValue;
    return true;
}

// --- the crash window --------------------------------------------------------------------------------
// path as a file:// URI (every byte but unreserved characters and '/' percent-encoded): what
// org.freedesktop.FileManager1.ShowItems takes to open the folder with the file selected.
inline int GhCrashPosix_FileUri(const char* path, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    if (!path || path[0] != '/') return w.Done();
    w.Puts("file://");
    static const char digits[] = "0123456789ABCDEF";
    for (const unsigned char* p = (const unsigned char*)path; *p; ++p) {
        const unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' || c == '-' ||
            c == '_' || c == '.' || c == '~') {
            w.Put((char)c);
        } else {
            w.Put('%');
            w.Put(digits[c >> 4]);
            w.Put(digits[c & 15]);
        }
    }
    if (w.used >= w.room) { out[0] = 0; return 0; }   // never a cut URI
    return w.Done();
}

// Whether an environment entry ("NAME=value") goes to the crash window's process. The game's own
// library and module paths are 32-bit (LD_LIBRARY_PATH with bin/ and bin/compat32, LOCPATH with its
// locale, GTK / GIO / GdkPixbuf module folders, preloaded overlays): a 64-bit dialog tool must not
// see them.
inline bool GhCrashPosix_KeepEnv(const char* entry) {
    if (!entry) return false;
    static const char* const dropped[] = {
        "LD_", "LOCPATH=", "GIO_MODULE_DIR=", "GIO_EXTRA_MODULES=", "GDK_PIXBUF_MODULE", "GTK_PATH=", "GTK_IM_MODULE_FILE=",
        "GTK_EXE_PREFIX=", "GTK_DATA_PREFIX=", "GTK2_RC_FILES=", "GST_PLUGIN_", "PYTHONHOME=", "PYTHONPATH=",
    };
    for (unsigned k = 0; k < sizeof(dropped) / sizeof(dropped[0]); ++k) {
        const char* p = dropped[k];
        int i = 0;
        while (p[i] && entry[i] == p[i]) ++i;
        if (!p[i]) return false;
    }
    return true;
}

// GhCrash_RewriteProfile writes the user's folder as %USERPROFILE%; on Linux the report says "~".
inline int GhCrashPosix_HomeTilde(const char* in, char* out, int outLen) {
    GhCrashWriter w;
    if (!GhCrash_Writer(out, outLen, w)) return 0;
    static const char token[] = "%USERPROFILE%";
    for (int i = 0; in && in[i]; ) {
        int k = 0;
        while (token[k] && in[i + k] == token[k]) ++k;
        if (!token[k]) { w.Put('~'); i += k; continue; }
        w.Put(in[i++]);
    }
    return w.Done();
}

#endif // GH_CRASH_POSIX_H
