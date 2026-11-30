#ifndef GH_CRASH_POSIX_HANDLER_H
#define GH_CRASH_POSIX_HANDLER_H
// The Linux crash handler: what CrashHandler.cpp's Windows half does, for the native game (2026-11-30).
// A fatal signal (SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT; server.so's own pure virtual call) writes
// <mod>/ghosting_crash-<local time>-<pid>.txt with the Windows log's 14 sections, packs it into a .zip
// next to it, opens the crash window (gh_crash_dialog.cpp) and hands the signal on, so the kernel still
// writes its core dump (the Linux counterpart of the .dmp) or the handler before ours still runs.
//
// The crash path, as on Windows: static memory only (no heap: it may be the heap that broke), files
// through open / write, /proc read through raw syscalls, every section on its own fault guard
// (sigsetjmp: the Linux __try), one report per process. A fault inside the report jumps back to the
// guard; a second thread that faults meanwhile waits for the report to end and then dies with it.
// The handler runs on an alternate stack on the main thread, so a stack overflow there still reports.
//
// Ours first, as on Windows, where the mod's vectored handler runs before the engine's own minidump
// writer: Steam's breakpad (steamclient, once the engine is up) installs its handlers after DLLInit and
// would take every crash past ours. A watch thread puts ours back on top once a second and keeps the
// handler it found as the one the signal is handed on to - so breakpad still writes its minidump, after
// the report. A signal that comes back once that handler is done (breakpad restores what it found:
// ours) goes to the default action.
//
// Header only and included once per binary (CrashHandler.cpp; linux/tests/crash_posix_tests.cpp),
// which defines the game's parts before including it:
//   static void GhCrashGame_Summary();       SUMMARY: map, client in game, load phase, memory
//   static void GhCrashGame_Game();          GAME
//   static void GhCrashGame_Console();       LAST CONSOLE OUTPUT
//   static void GhCrashGame_MemoryHistory(); MEMORY HISTORY
//   static void GhCrashGame_Build();         BUILD (after the build date)
// Only 32-bit x86 (the game is): registers and addresses are 32 bits.
#if !defined(__i386__)
#error gh_crash_posix_handler.h: the native game and its crash handler are 32-bit x86 only
#endif
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <signal.h>
#include <ucontext.h>
#include <setjmp.h>
#include <execinfo.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <dlfcn.h>
#include <dirent.h>
#include <sched.h>
#include <cpuid.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <pthread.h>

#include "gh_crash_posix.h"
#include "gh_crash_zip_writer.h"
#include "gh_crash_dialog.h"

#define GH_CRASH_FAULT_FRAMES_POSIX 64

// --- state ---------------------------------------------------------------------------------------------
// 0 = no report, 1 = a report is being written, 2 = it is done (the signal is being handed on).
static volatile int s_lCrashHandlerBusy = 0;
static volatile int s_nCrashReportTid = 0;
static volatile int s_nCrashPureCall = 0;       // set by server.so's __cxa_pure_virtual before it raises
static int s_nCrashMainTid = 0;
static bool s_bCrashInstalled = false;
static char s_szCrashModDir[1024] = "";
static char s_szCrashHome[GH_CRASH_PATH_MAX] = "";
static const int s_aCrashSignals[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };
enum { GH_CRASH_SIGNAL_COUNT = sizeof(s_aCrashSignals) / sizeof(s_aCrashSignals[0]) };
static struct sigaction s_aCrashPrev[GH_CRASH_SIGNAL_COUNT];
static unsigned char s_aCrashAltStack[256 * 1024] __attribute__((aligned(16)));
static bool s_bCrashAltStackOurs = false;
static struct sigaction s_CrashOurs;
static bool s_bCrashNoChain = false;      // GH_CRASH_NO_CHAIN=1 (developers): the default action after the report
static pthread_t s_CrashWatch;
static bool s_bCrashWatch = false;
static volatile int s_lCrashWatchStop = 0;
static pthread_mutex_t s_CrashWatchMutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_CrashWatchCond = PTHREAD_COND_INITIALIZER;

static inline int GhCrashPosix_Tid() { return (int)syscall(SYS_gettid); }

// --- the fault guard (the Linux __try) ------------------------------------------------------------------
// GhCrashPosix_Guard(f) runs f; a fault inside it (on the reporting thread) comes back here instead of
// killing the report, and the call returns false with the signal in s_nCrashGuardSig. Nests 8 deep.
static sigjmp_buf s_aCrashGuard[8];
static volatile int s_nCrashGuard = 0;
static volatile int s_nCrashGuardSig = 0;
static volatile unsigned s_nCrashGuardAddr = 0;   // the fault address of that signal
static volatile unsigned s_nCrashGuardEip = 0;    // and where it happened
template <class F> static bool GhCrashPosix_Guard(F f) {
    const int k = s_nCrashGuard;
    if (k >= 8) { f(); return true; }
    if (sigsetjmp(s_aCrashGuard[k], 1)) { s_nCrashGuard = k; return false; }
    s_nCrashGuard = k + 1;
    f();
    s_nCrashGuard = k;
    return true;
}

// --- the report's .txt ----------------------------------------------------------------------------------
// open / write through a static buffer; every line through GhCrash_RewriteProfile with $HOME (written
// "~"). While mem is set, lines go to that buffer instead (the call stack is built before SUMMARY).
struct CCrashPosixTxt {
    int fd;
    int nUsed;
    char buf[8192];
    char raw[2048];
    char line[4096];
    char line2[4096];
    char* mem;
    int nMemCap, nMemUsed;
};
static CCrashPosixTxt s_CrashTxt = { -1, 0 };

static void GhCrashPosix_WriteAll(int fd, const char* p, int n) {
    while (n > 0) {
        const ssize_t w = write(fd, p, (size_t)n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        p += w;
        n -= (int)w;
    }
}
static void GhCrashPosix_Flush() {
    if (s_CrashTxt.fd >= 0 && s_CrashTxt.nUsed > 0) GhCrashPosix_WriteAll(s_CrashTxt.fd, s_CrashTxt.buf, s_CrashTxt.nUsed);
    s_CrashTxt.nUsed = 0;
}
static void GhCrashPosix_Raw(const char* s, int n) {
    if (!s || n <= 0) return;
    if (s_CrashTxt.mem) {
        const int room = s_CrashTxt.nMemCap - 1 - s_CrashTxt.nMemUsed;
        if (n > room) n = room;
        if (n > 0) { memcpy(s_CrashTxt.mem + s_CrashTxt.nMemUsed, s, (size_t)n); s_CrashTxt.nMemUsed += n; }
        s_CrashTxt.mem[s_CrashTxt.nMemUsed] = 0;
        return;
    }
    if (s_CrashTxt.fd < 0) return;
    while (n > 0) {
        int chunk = (int)sizeof(s_CrashTxt.buf) - s_CrashTxt.nUsed;
        if (chunk > n) chunk = n;
        memcpy(s_CrashTxt.buf + s_CrashTxt.nUsed, s, (size_t)chunk);
        s_CrashTxt.nUsed += chunk;
        s += chunk;
        n -= chunk;
        if (s_CrashTxt.nUsed == (int)sizeof(s_CrashTxt.buf)) GhCrashPosix_Flush();
    }
}
// One line, never as a format (paths and console text may hold '%').
static void GhCrashPosix_Text(const char* s) {
    GhCrash_RewriteProfile(s ? s : "", s_szCrashHome[0] ? s_szCrashHome : NULL, s_CrashTxt.line, (int)sizeof(s_CrashTxt.line));
    const int n = GhCrashPosix_HomeTilde(s_CrashTxt.line, s_CrashTxt.line2, (int)sizeof(s_CrashTxt.line2));
    GhCrashPosix_Raw(s_CrashTxt.line2, n);
    GhCrashPosix_Raw("\n", 1);
}
static void GhCrashPosix_Line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void GhCrashPosix_Line(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(s_CrashTxt.raw, sizeof(s_CrashTxt.raw), fmt, args);
    va_end(args);
    GhCrashPosix_Text(s_CrashTxt.raw);
}
static void GhCrashPosix_Copy(char* out, int outLen, const char* in) {
    if (!out || outLen <= 0) return;
    int i = 0;
    for (; in && in[i] && i < outLen - 1; ++i) out[i] = in[i];
    out[i] = 0;
}

// A whole small file (/proc text) into buf: its length, -1 when it cannot be read.
static int GhCrashPosix_ReadFile(const char* path, char* buf, int cap) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    int used = 0;
    while (used < cap - 1) {
        const ssize_t r = read(fd, buf + used, (size_t)(cap - 1 - used));
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        used += (int)r;
    }
    close(fd);
    buf[used] = 0;
    return used;
}

// --- memory map and modules -----------------------------------------------------------------------------
// /proc/self/maps, taken once per crash: the readable ranges (the Linux VirtualQuery) and the modules
// (every file mapped from offset 0, spanning to its last mapping).
#define GH_CRASH_MAX_REGIONS 8192
#define GH_CRASH_MAX_MODULES_POSIX 512
struct GhCrashRegion { unsigned start, end; char perms[5]; int line, lineLen; };
static char s_aCrashMaps[1024 * 1024];
static int s_nCrashMapsLen = 0;
static GhCrashRegion s_aCrashRegions[GH_CRASH_MAX_REGIONS];
static int s_nCrashRegions = 0;
static GhCrashModule s_aCrashMods[GH_CRASH_MAX_MODULES_POSIX];
static char s_aCrashModNames[GH_CRASH_MAX_MODULES_POSIX][64];
static char s_aCrashModPaths[GH_CRASH_MAX_MODULES_POSIX][512];
static int s_nCrashMods = 0;

static void GhCrashPosix_SnapshotMaps() {
    s_nCrashRegions = 0;
    s_nCrashMods = 0;
    s_nCrashMapsLen = GhCrashPosix_ReadFile("/proc/self/maps", s_aCrashMaps, (int)sizeof(s_aCrashMaps));
    if (s_nCrashMapsLen <= 0) { s_nCrashMapsLen = 0; return; }
    int lineStart = 0;
    for (int i = 0; i <= s_nCrashMapsLen; ++i) {
        if (i < s_nCrashMapsLen && s_aCrashMaps[i] != '\n') continue;
        GhMapsLine m;
        const int len = i - lineStart;
        if (len > 0 && s_nCrashRegions < GH_CRASH_MAX_REGIONS && GhCrashPosix_ParseMapsLine(s_aCrashMaps + lineStart, len, m)) {
            GhCrashRegion& r = s_aCrashRegions[s_nCrashRegions++];
            r.start = m.start; r.end = m.end;
            memcpy(r.perms, m.perms, 5);
            r.line = lineStart; r.lineLen = len;
            const bool file = m.pathLen > 0 && (m.path[0] == '/' || (m.pathLen == 6 && !memcmp(m.path, "[vdso]", 6)));
            if (file) {
                int k = s_nCrashMods - 1;
                const int pathLen = m.pathLen < 511 ? m.pathLen : 511;
                const bool same = k >= 0 && !strncmp(s_aCrashModPaths[k], m.path, (size_t)pathLen) && !s_aCrashModPaths[k][pathLen];
                if (same && m.end > s_aCrashMods[k].base) {
                    s_aCrashMods[k].size = m.end - s_aCrashMods[k].base;
                } else if (m.offset == 0 && m.perms[0] == 'r' && s_nCrashMods < GH_CRASH_MAX_MODULES_POSIX &&
                           !memcmp((const void*)(unsigned long)m.start, "\177ELF", 4)) {   // a module, not a data file
                    k = s_nCrashMods++;
                    memcpy(s_aCrashModPaths[k], m.path, (size_t)pathLen);
                    s_aCrashModPaths[k][pathLen] = 0;
                    const char* name = s_aCrashModPaths[k];
                    for (const char* p = s_aCrashModPaths[k]; *p; ++p) if (*p == '/') name = p + 1;
                    GhCrashPosix_Copy(s_aCrashModNames[k], (int)sizeof(s_aCrashModNames[k]), name);
                    s_aCrashMods[k].base = m.start;
                    s_aCrashMods[k].size = m.end - m.start;
                    s_aCrashMods[k].name = s_aCrashModNames[k];
                }
            }
        }
        lineStart = i + 1;
    }
}

// Mapped and readable for all of [addr, addr + len).
static bool GhCrashPosix_Readable(unsigned addr, unsigned len) {
    const unsigned end = addr + len;
    if (end < addr) return false;
    unsigned p = addr;
    while (p < end) {
        int k = 0;
        while (k < s_nCrashRegions && !(p >= s_aCrashRegions[k].start && p < s_aCrashRegions[k].end)) ++k;
        if (k == s_nCrashRegions || s_aCrashRegions[k].perms[0] != 'r') return false;
        p = s_aCrashRegions[k].end;
    }
    return true;
}
static int GhCrashPosix_Region(unsigned addr) {
    for (int k = 0; k < s_nCrashRegions; ++k)
        if (addr >= s_aCrashRegions[k].start && addr < s_aCrashRegions[k].end) return k;
    return -1;
}
static bool GhCrashPosix_Executable(unsigned addr) {
    const int k = GhCrashPosix_Region(addr);
    return k >= 0 && s_aCrashRegions[k].perms[2] == 'x';
}

// "server.so+0x1A2B CBaseEntity::Think+0x12" (the symbol when the module's dynamic symbols have it).
static char s_szCrashWhere[640];
static const char* GhCrashPosix_Where(unsigned addr, bool withSymbol) {
    char where[160];
    GhCrash_FormatAddress(s_aCrashMods, s_nCrashMods, addr, where, sizeof(where));
    const int m = GhCrash_FindModule(s_aCrashMods, s_nCrashMods, addr);
    const char* name = NULL;
    unsigned off = 0;
    if (withSymbol && m >= 0) {
        const unsigned char* b = (const unsigned char*)(unsigned long)s_aCrashMods[m].base;
        const unsigned size = s_aCrashMods[m].size;
        const bool ok = GhCrashPosix_Guard([&] {
            if (GhCrashPosix_Readable(s_aCrashMods[m].base, 52) && !GhCrashPosix_Symbol(b, size, addr, &name, &off)) name = NULL;
        });
        if (!ok) name = NULL;
        // the name must be readable too
        if (name && !GhCrashPosix_Readable((unsigned)(unsigned long)name, 1)) name = NULL;
    }
    if (name) {
        char sym[400];
        int n = 0;
        GhCrashPosix_Guard([&] { while (n < (int)sizeof(sym) - 1 && name[n] && GhCrashPosix_Readable((unsigned)(unsigned long)(name + n), 1)) { sym[n] = name[n]; ++n; } });
        sym[n] = 0;
        snprintf(s_szCrashWhere, sizeof(s_szCrashWhere), "%s %s+0x%X", where, sym, off);
    } else {
        GhCrashPosix_Copy(s_szCrashWhere, (int)sizeof(s_szCrashWhere), where);
    }
    return s_szCrashWhere;
}
// "  server.so+0x1A2B" inside a module, else "" (register and stack word columns).
static const char* GhCrashPosix_InModule(unsigned addr, char* out, int outLen) {
    out[0] = 0;
    if (GhCrash_FindModule(s_aCrashMods, s_nCrashMods, addr) < 0 || outLen < 3) return out;
    out[0] = ' ';
    out[1] = ' ';
    GhCrash_FormatAddress(s_aCrashMods, s_nCrashMods, addr, out + 2, outLen - 2);
    return out;
}

// --- the report -----------------------------------------------------------------------------------------
struct CCrashPosixReport {
    int sig;
    int kind;                 // GH_CRASH_KIND_*
    siginfo_t info;
    ucontext_t uc;
    int faultTid;
    time_t when;
    tm local;
    char name[128];           // crash-YYYY-MM-DD-HH-MM-SS-pid
    char txtPath[1200];
    char zipPath[1200];
    char headline[256];
    char faultSymbol[640];
    unsigned frames[GH_CRASH_FAULT_FRAMES_POSIX];
    int nFrames;
    bool unwound;             // frames from the libgcc unwinder (else the EBP chain)
};
static CCrashPosixReport s_CrashReport;
static void* s_aCrashBacktrace[GH_CRASH_FAULT_FRAMES_POSIX + 16];

static unsigned GhCrashPosix_Reg(int r) { return (unsigned)s_CrashReport.uc.uc_mcontext.gregs[r]; }

// Each read on its own guard: a page the memory map calls readable can still fault (glibc puts thread
// stack guard pages in with MADV_GUARD_INSTALL, which /proc/self/maps does not show).
static bool GhCrashPosix_ReadDword(void*, unsigned addr, unsigned& value) {
    if (!GhCrashPosix_Readable(addr, 4)) return false;
    bool ok = false;
    unsigned v = 0;
    GhCrashPosix_Guard([&] { v = *(const volatile unsigned*)(unsigned long)addr; ok = true; });
    if (ok) value = v;
    return ok;
}
// len bytes at addr into out, a dword at a time, up to the first that cannot be read: the count copied.
static unsigned GhCrashPosix_CopyGuarded(void* out, unsigned addr, unsigned len) {
    unsigned done = 0;
    while (done + 4 <= len) {
        unsigned v = 0;
        if (!GhCrashPosix_ReadDword(NULL, addr + done, v)) break;
        memcpy((char*)out + done, &v, 4);
        done += 4;
    }
    return done;
}

// The faulting thread's frames: libgcc's unwinder walks from this handler through the signal frame
// (the kernel's sigreturn trampoline carries unwind info) into the code that faulted; the frames
// before the faulting EIP are the handler's own and are left out. Without it (no EIP among them), the
// EBP chain from the signal context.
static void GhCrashPosix_PrepareStack() {
    CCrashPosixReport& r = s_CrashReport;
    r.nFrames = 0;
    r.unwound = false;
    const unsigned eip = GhCrashPosix_Reg(REG_EIP);
    int n = 0;
    GhCrashPosix_Guard([&] { n = backtrace(s_aCrashBacktrace, (int)(sizeof(s_aCrashBacktrace) / sizeof(s_aCrashBacktrace[0]))); });
    for (int k = 0; k < n; ++k) {
        if ((unsigned)(unsigned long)s_aCrashBacktrace[k] != eip) continue;
        for (int j = k; j < n && r.nFrames < GH_CRASH_FAULT_FRAMES_POSIX; ++j)
            r.frames[r.nFrames++] = (unsigned)(unsigned long)s_aCrashBacktrace[j];
        r.unwound = true;
        break;
    }
    if (r.nFrames < 2) {
        GhCrashPosix_Guard([&] {
            r.nFrames = GhCrash_FrameWalk(eip, GhCrashPosix_Reg(REG_EBP), GhCrashPosix_ReadDword, NULL, r.frames,
                GH_CRASH_FAULT_FRAMES_POSIX);
        });
        r.unwound = false;
    }
    GhCrashPosix_Copy(r.faultSymbol, (int)sizeof(r.faultSymbol), GhCrashPosix_Where(eip, true));
}

static const char* GhCrashPosix_ThreadRole(int tid) {
    if (!s_nCrashMainTid) return " (main thread not known: the crash came before DLLInit)";
    return tid == s_nCrashMainTid ? " (the main thread)" : " (not the main thread)";
}
static void GhCrashPosix_ThreadName(int tid, char* out, int outLen) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
    const int n = GhCrashPosix_ReadFile(path, out, outLen);
    if (n <= 0) { out[0] = 0; return; }
    if (out[n - 1] == '\n') out[n - 1] = 0;
}

// The CPU's fault address; 0 for a signal someone sent (si_code <= 0: si_addr is then the sender's pid).
static bool GhCrashPosix_FromCpu() { return s_CrashReport.info.si_code > 0; }
static unsigned GhCrashPosix_FaultAddress() {
    const CCrashPosixReport& r = s_CrashReport;
    if (!GhCrashPosix_FromCpu()) return 0;
    if (r.sig == SIGSEGV || r.sig == SIGBUS || r.sig == SIGFPE || r.sig == SIGILL) return (unsigned)(unsigned long)r.info.si_addr;
    return 0;
}

static void GhCrashPosix_CoreLine(const char* key) {
    struct rlimit lim;
    char pattern[256];
    int n = GhCrashPosix_ReadFile("/proc/sys/kernel/core_pattern", pattern, (int)sizeof(pattern));
    if (n > 0 && pattern[n - 1] == '\n') pattern[--n] = 0;
    if (getrlimit(RLIMIT_CORE, &lim) == 0 && lim.rlim_cur == 0 && !(n > 0 && pattern[0] == '|')) {
        GhCrashPosix_Line("%s: none (core dumps are off: ulimit -c is 0)", key);
        return;
    }
    if (n > 0 && pattern[0] == '|') {
        const bool systemd = strstr(pattern, "systemd-coredump") != NULL;
        GhCrashPosix_Line("%s: the system's core dump, written after this log by %s%s", key,
            systemd ? "systemd-coredump" : "the core_pattern helper",
            systemd ? " (coredumpctl list hl2_linux; coredumpctl dump -o core.dump <PID>)" : "");
    } else {
        GhCrashPosix_Line("%s: the system's core dump, written after this log as '%s' (core_pattern)", key, n > 0 ? pattern : "core");
    }
}

static void GhCrashPosix_SectionSummary() {
    CCrashPosixReport& r = s_CrashReport;
    const unsigned eip = GhCrashPosix_Reg(REG_EIP);
    GhCrashPosix_Line("log format: 1");
    GhCrashPosix_Line("log file: %s", r.txtPath);
    GhCrashPosix_CoreLine("dump file");
    GhCrashPosix_Line("program: Ghosting Mod Renewed");
    GhCrashPosix_Line("platform: Linux (native game)");
    GhCrashPosix_Line("crash: %s", r.headline);
    GhCrashPosix_Line("signal: %s (%d), code %d: %s", GhCrashPosix_Name(r.sig, GH_CRASH_KIND_SIGNAL), r.sig, r.info.si_code,
        GhCrashPosix_CodeText(r.sig, r.info.si_code));
    char text[160];
    if ((r.sig == SIGSEGV || r.sig == SIGBUS) && GhCrashPosix_FromCpu()) {
        GhCrashPosix_DescribeAccess(GhCrashPosix_AccessKind(GhCrashPosix_Reg(REG_TRAPNO), GhCrashPosix_Reg(REG_ERR),
            GhCrashPosix_FaultAddress(), eip), GhCrashPosix_FaultAddress(), text, sizeof(text));
        GhCrashPosix_Line("access: %s", text);
    }
    GhCrashPosix_Line("address: 0x%08X", eip);
    const int m = GhCrash_FindModule(s_aCrashMods, s_nCrashMods, eip);
    if (m >= 0) {
        GhCrashPosix_Line("module: %s", s_aCrashMods[m].name);
        GhCrashPosix_Line("offset: 0x%X", eip - s_aCrashMods[m].base);
    } else {
        GhCrashPosix_Line("module: none (the address is in no loaded module)");
    }
    GhCrashPosix_Line("symbol: %s", r.faultSymbol[0] && strchr(r.faultSymbol, ' ') ? strchr(r.faultSymbol, ' ') + 1 : "not known");
    char tname[64];
    GhCrashPosix_ThreadName(r.faultTid, tname, sizeof(tname));
    GhCrashPosix_Line("thread: %d%s%s%s%s", r.faultTid, GhCrashPosix_ThreadRole(r.faultTid), tname[0] ? " \"" : "", tname,
        tname[0] ? "\"" : "");
    if (!GhCrashPosix_Guard([] { GhCrashGame_Summary(); }))
        GhCrashPosix_Line("game state failed: signal %d", s_nCrashGuardSig);
    char when[64];
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &r.local);
    GhCrashPosix_Line("local time: %s", when);
    tm utc;
    if (gmtime_r(&r.when, &utc)) {
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &utc);
        GhCrashPosix_Line("utc time: %s", when);
    }
}

static void GhCrashPosix_SectionException() {
    const CCrashPosixReport& r = s_CrashReport;
    char where[160];
    GhCrashPosix_Line("signal: %d %s", r.sig, GhCrashPosix_Name(r.sig, GH_CRASH_KIND_SIGNAL));
    if (r.kind != GH_CRASH_KIND_SIGNAL) GhCrashPosix_Line("meaning: %s", GhCrashPosix_Name(r.sig, r.kind));
    GhCrashPosix_Line("code: %d (%s)", r.info.si_code, GhCrashPosix_CodeText(r.sig, r.info.si_code));
    GhCrashPosix_Line("errno: %d", r.info.si_errno);
    if (r.info.si_code <= 0) GhCrashPosix_Line("sent by: pid %d, uid %d", (int)r.info.si_pid, (int)r.info.si_uid);
    const unsigned fault = GhCrashPosix_FaultAddress();
    if (r.sig != SIGABRT && GhCrashPosix_FromCpu())
        GhCrashPosix_Line("fault address: 0x%08X%s", fault, GhCrashPosix_InModule(fault, where, sizeof(where)));
    GhCrashPosix_Line("trap number: %u, error code: 0x%X", GhCrashPosix_Reg(REG_TRAPNO), GhCrashPosix_Reg(REG_ERR));
    if ((r.sig == SIGSEGV || r.sig == SIGBUS) && GhCrashPosix_FromCpu()) {
        char text[160];
        GhCrashPosix_DescribeAccess(GhCrashPosix_AccessKind(GhCrashPosix_Reg(REG_TRAPNO), GhCrashPosix_Reg(REG_ERR), fault,
            GhCrashPosix_Reg(REG_EIP)), fault, text, sizeof(text));
        GhCrashPosix_Line("access: %s", text);
        const int k = GhCrashPosix_Region(fault);
        if (k >= 0)
            GhCrashPosix_Line("fault page: mapped %s, 0x%08X-0x%08X", s_aCrashRegions[k].perms, s_aCrashRegions[k].start,
                s_aCrashRegions[k].end);
        else
            GhCrashPosix_Line("fault page: not mapped");
    }
    if (r.kind == GH_CRASH_KIND_STACK_OVERFLOW)
        GhCrashPosix_Line("stack: the fault is next to ESP 0x%08X: the thread ran out of stack", GhCrashPosix_Reg(REG_ESP));
}

static void GhCrashPosix_Register(const char* name, unsigned value) {
    char where[160];
    GhCrashPosix_Line("%s = 0x%08X%s", name, value, GhCrashPosix_InModule(value, where, sizeof(where)));
}
static void GhCrashPosix_SectionRegisters() {
    GhCrashPosix_Register("EAX", GhCrashPosix_Reg(REG_EAX));
    GhCrashPosix_Register("EBX", GhCrashPosix_Reg(REG_EBX));
    GhCrashPosix_Register("ECX", GhCrashPosix_Reg(REG_ECX));
    GhCrashPosix_Register("EDX", GhCrashPosix_Reg(REG_EDX));
    GhCrashPosix_Register("ESI", GhCrashPosix_Reg(REG_ESI));
    GhCrashPosix_Register("EDI", GhCrashPosix_Reg(REG_EDI));
    GhCrashPosix_Register("EBP", GhCrashPosix_Reg(REG_EBP));
    GhCrashPosix_Register("ESP", GhCrashPosix_Reg(REG_ESP));
    GhCrashPosix_Register("EIP", GhCrashPosix_Reg(REG_EIP));
    GhCrashPosix_Line("EFLAGS = 0x%08X", GhCrashPosix_Reg(REG_EFL));
    GhCrashPosix_Line("CS = 0x%04X  DS = 0x%04X  ES = 0x%04X  FS = 0x%04X  GS = 0x%04X  SS = 0x%04X",
        GhCrashPosix_Reg(REG_CS) & 0xFFFF, GhCrashPosix_Reg(REG_DS) & 0xFFFF, GhCrashPosix_Reg(REG_ES) & 0xFFFF,
        GhCrashPosix_Reg(REG_FS) & 0xFFFF, GhCrashPosix_Reg(REG_GS) & 0xFFFF, GhCrashPosix_Reg(REG_SS) & 0xFFFF);
}

// 32 bytes before and 32 after EIP, only where the memory map says readable.
static void GhCrashPosix_SectionCode() {
    static unsigned char bytes[64];
    const unsigned eip = GhCrashPosix_Reg(REG_EIP);
    unsigned start = eip - 32;
    int len = 64;
    if (eip < 32 || !GhCrashPosix_Readable(start, 64)) {
        start = eip;
        len = 32;
        if (!GhCrashPosix_Readable(start, 32)) { GhCrashPosix_Line("not readable at EIP 0x%08X", eip); return; }
    }
    len = (int)GhCrashPosix_CopyGuarded(bytes, start, (unsigned)len);
    if (len <= 0) { GhCrashPosix_Line("not readable at EIP 0x%08X", eip); return; }
    char where[160];
    GhCrashPosix_Line("%d bytes from 0x%08X; EIP 0x%08X%s", len, start, eip, GhCrashPosix_InModule(eip, where, sizeof(where)));
    for (int row = 0; row < len; row += 16) {
        char hex[16 * 3 + 1];
        int used = 0;
        for (int k = 0; k < 16 && row + k < len; k++) used += snprintf(hex + used, sizeof(hex) - (size_t)used, "%02X ", bytes[row + k]);
        const unsigned rowAddr = start + (unsigned)row;
        GhCrashPosix_Line("0x%08X: %s%s", rowAddr, hex, rowAddr == eip ? "<- EIP" : "");
    }
}

// The top 512 bytes at ESP as dwords, each that points into a module as module+offset.
static void GhCrashPosix_SectionStackMemory() {
    static unsigned words[128];
    const unsigned esp = GhCrashPosix_Reg(REG_ESP);
    const int k = GhCrashPosix_Region(esp);
    if (k < 0 || !GhCrashPosix_Readable(esp, 4)) { GhCrashPosix_Line("not readable at ESP 0x%08X", esp); return; }
    unsigned len = 512;
    if (s_aCrashRegions[k].end - esp < len) len = (s_aCrashRegions[k].end - esp) & ~3u;
    len = GhCrashPosix_CopyGuarded(words, esp, len);
    GhCrashPosix_Line("%u bytes at ESP 0x%08X", len, esp);
    char where[160];
    for (unsigned w = 0; w < len / 4; w++)
        GhCrashPosix_Line("ESP+0x%03X: 0x%08X%s", w * 4, words[w], GhCrashPosix_InModule(words[w], where, sizeof(where)));
}

static void GhCrashPosix_SectionCallStack() {
    const CCrashPosixReport& r = s_CrashReport;
    char tname[64];
    GhCrashPosix_ThreadName(r.faultTid, tname, sizeof(tname));
    GhCrashPosix_Line("thread: %d%s%s%s%s", r.faultTid, GhCrashPosix_ThreadRole(r.faultTid), tname[0] ? " \"" : "", tname,
        tname[0] ? "\"" : "");
    for (int k = 0; k < r.nFrames; k++) {
        const char* where = GhCrash_FindModule(s_aCrashMods, s_nCrashMods, r.frames[k]) >= 0 ? GhCrashPosix_Where(r.frames[k], true)
            : "(no module)";
        GhCrashPosix_Line("#%02d 0x%08X %s", k, r.frames[k], where);
    }
    GhCrashPosix_Line("(%s, %d frames%s; symbols from each module's dynamic symbol table, as the linker spells them: c++filt "
        "reads them, and the .dbg files beside the .so name every frame)",
        r.unwound ? "unwound by libgcc from the signal frame" : "EBP chain", r.nFrames,
        r.nFrames >= GH_CRASH_FAULT_FRAMES_POSIX ? ", frame limit reached" : "");
}

// Every other thread: its name, state, and where /proc says it is blocked (pc and sp of a thread that
// sleeps in the kernel), with the words on its stack that point into executable code. Their registers
// cannot be read without stopping them, so there is no exact walk.
static char s_aCrashDents[16384];
static void GhCrashPosix_SectionOtherThreads() {
    const int self = GhCrashPosix_Tid();
    const int fd = open("/proc/self/task", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) { GhCrashPosix_Line("threads: /proc/self/task not readable"); return; }
    int tids[256];
    int count = 0, total = 0;
    for (;;) {
        const long n = syscall(SYS_getdents64, fd, s_aCrashDents, sizeof(s_aCrashDents));
        if (n <= 0) break;
        for (long off = 0; off < n; ) {
            struct Dirent64 { unsigned long long ino; long long off; unsigned short reclen; unsigned char type; char name[1]; };
            const Dirent64* d = (const Dirent64*)(s_aCrashDents + off);
            off += d->reclen;
            if (d->name[0] < '0' || d->name[0] > '9') continue;
            const int tid = atoi(d->name);
            ++total;
            if (tid == s_CrashReport.faultTid || tid == self) continue;
            if (count < 256) tids[count++] = tid;
        }
    }
    close(fd);
    GhCrashPosix_Line("threads in process: %d", total);
    GhCrashPosix_Line("not listed: the faulting thread %d (see CALL STACK)", s_CrashReport.faultTid);
    GhCrashPosix_Line("listed: %d%s; pc and sp from /proc/self/task/<id>/syscall, then up to 12 stack words that point into "
        "executable code (possible return addresses, not a walk)", count, total - 1 > count ? " (more threads not shown)" : "");
    char buf[512], name[64], where[160];
    for (int k = 0; k < count; ++k) {
        const int tid = tids[k];
        GhCrashPosix_ThreadName(tid, name, sizeof(name));
        char path[80];
        snprintf(path, sizeof(path), "/proc/self/task/%d/stat", tid);
        unsigned long long state = '?';
        int n = GhCrashPosix_ReadFile(path, buf, (int)sizeof(buf));
        if (n > 0) GhCrashPosix_StatField(buf, n, 3, state);
        snprintf(path, sizeof(path), "/proc/self/task/%d/syscall", tid);
        n = GhCrashPosix_ReadFile(path, buf, (int)sizeof(buf));
        int nr = -2;
        unsigned sp = 0, pc = 0;
        const bool parsed = n > 0 && GhCrashPosix_ParseSyscall(buf, n, nr, sp, pc);
        GhCrashPosix_Line("thread %d \"%s\"%s state %c", tid, name, GhCrashPosix_ThreadRole(tid), (char)state);
        if (!parsed) { GhCrashPosix_Line("  where: not readable"); continue; }
        if (nr == -2) { GhCrashPosix_Line("  where: running"); continue; }
        if (nr >= 0) GhCrashPosix_Line("  syscall %d", nr);
        GhCrashPosix_Line("  pc 0x%08X%s", pc, GhCrashPosix_InModule(pc, where, sizeof(where)));
        GhCrashPosix_Line("  sp 0x%08X", sp);
        int shown = 0;
        const int region = GhCrashPosix_Region(sp);
        if (region < 0) continue;
        for (unsigned a = sp & ~3u; a + 4 <= s_aCrashRegions[region].end && a - sp < 16384 && shown < 12; a += 4) {
            unsigned v = 0;
            if (!GhCrashPosix_ReadDword(NULL, a, v)) break;   // the end of this thread's stack
            if (!GhCrashPosix_Executable(v)) continue;
            GhCrashPosix_Line("  sp+0x%04X: %s", a - sp, GhCrashPosix_Where(v, true));
            ++shown;
        }
    }
}

static void GhCrashPosix_SectionSystem() {
    struct utsname u;
    if (uname(&u) == 0) GhCrashPosix_Line("kernel: %s %s %s", u.sysname, u.release, u.machine);
    char buf[4096];
    int n = GhCrashPosix_ReadFile("/etc/os-release", buf, (int)sizeof(buf));
    if (n > 0) {
        const char* p = strstr(buf, "PRETTY_NAME=");
        if (p) {
            p += 12;
            char name[128];
            int k = 0;
            if (*p == '"') ++p;
            while (*p && *p != '"' && *p != '\n' && k < 127) name[k++] = *p++;
            name[k] = 0;
            GhCrashPosix_Line("distribution: %s", name);
        }
    }
    const bool x64 = uname(&u) == 0 && !strcmp(u.machine, "x86_64");
    GhCrashPosix_Line("process: 32-bit, kernel architecture %s", x64 ? "x86_64" : u.machine);

    unsigned a = 0, b = 0, c = 0, d = 0;
    char vendor[13] = "";
    if (__get_cpuid(0, &a, &b, &c, &d)) { memcpy(vendor, &b, 4); memcpy(vendor + 4, &d, 4); memcpy(vendor + 8, &c, 4); vendor[12] = 0; }
    unsigned eax1 = 0;
    if (__get_cpuid(1, &a, &b, &c, &d)) eax1 = a;
    unsigned family = (eax1 >> 8) & 0xF, model = (eax1 >> 4) & 0xF;
    if (family == 0xF) family += (eax1 >> 20) & 0xFF;
    if (family >= 6) model |= ((eax1 >> 16) & 0xF) << 4;
    char brand[49];
    brand[0] = 0;
    if (__get_cpuid(0x80000000u, &a, &b, &c, &d) && a >= 0x80000004u) {
        for (unsigned k = 0; k < 3; k++) {
            unsigned r[4];
            __get_cpuid(0x80000002u + k, &r[0], &r[1], &r[2], &r[3]);
            memcpy(brand + k * 16, r, 16);
        }
        brand[48] = 0;
    }
    const char* pb = brand;
    while (*pb == ' ') ++pb;
    GhCrashPosix_Line("cpu: %s", pb[0] ? pb : "(no brand string)");
    GhCrashPosix_Line("cpu id: %s family %u model %u stepping %u", vendor, family, model, eax1 & 0xF);
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) GhCrashPosix_Line("logical processors: %d (this process may use)", CPU_COUNT(&set));

    n = GhCrashPosix_ReadFile("/proc/meminfo", buf, (int)sizeof(buf));
    if (n > 0) {
        const long long total = GhCrashPosix_Field(buf, n, "MemTotal:"), avail = GhCrashPosix_Field(buf, n, "MemAvailable:");
        const long long swapTotal = GhCrashPosix_Field(buf, n, "SwapTotal:"), swapFree = GhCrashPosix_Field(buf, n, "SwapFree:");
        if (total > 0)
            GhCrashPosix_Line("ram: %lld MB total, %lld MB available, %lld%% in use", total >> 10, avail >> 10,
                avail >= 0 ? (total - avail) * 100 / total : -1);
        if (swapTotal >= 0) GhCrashPosix_Line("swap: %lld MB total, %lld MB free", swapTotal >> 10, swapFree >> 10);
    }
    n = GhCrashPosix_ReadFile("/proc/self/status", buf, (int)sizeof(buf));
    if (n > 0) {
        const unsigned totalMB = x64 ? 4096u : 3072u;
        const long long vmSize = GhCrashPosix_Field(buf, n, "VmSize:");
        GhCrashPosix_Line("address space: %u MB, %lld MB free", totalMB, vmSize >= 0 ? (long long)totalMB - (vmSize >> 10) : -1);
        GhCrashPosix_Line("process resident: %lld MB (peak %lld MB), anonymous %lld MB, swapped %lld MB",
            GhCrashPosix_Field(buf, n, "VmRSS:") >> 10, GhCrashPosix_Field(buf, n, "VmHWM:") >> 10,
            GhCrashPosix_Field(buf, n, "RssAnon:") >> 10, GhCrashPosix_Field(buf, n, "VmSwap:") >> 10);
        GhCrashPosix_Line("process threads: %lld", GhCrashPosix_Field(buf, n, "Threads:"));
    }
    const int fd = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd >= 0) {
        int files = 0;
        for (;;) {
            const long got = syscall(SYS_getdents64, fd, s_aCrashDents, sizeof(s_aCrashDents));
            if (got <= 0) break;
            for (long off = 0; off < got; ) {
                const unsigned short reclen = *(const unsigned short*)(s_aCrashDents + off + 16);
                if (s_aCrashDents[off + 19] != '.') ++files;
                off += reclen;
            }
        }
        close(fd);
        GhCrashPosix_Line("process open files: %d", files - 1);   // this directory itself
    }
    n = GhCrashPosix_ReadFile("/proc/self/stat", buf, (int)sizeof(buf));
    char up[64];
    const int un = GhCrashPosix_ReadFile("/proc/uptime", up, (int)sizeof(up));
    unsigned long long start = 0, utime = 0, stime = 0, bootUp = 0;
    const long hz = sysconf(_SC_CLK_TCK) > 0 ? sysconf(_SC_CLK_TCK) : 100;
    int ui = 0;
    if (n > 0 && un > 0 && GhCrashPosix_StatField(buf, n, 22, start) && GhCrashPosix_ReadDec(up, un, &ui, bootUp)) {
        const unsigned long long s = start / (unsigned long long)hz;
        const unsigned upSec = bootUp > s ? (unsigned)(bootUp - s) : 0;
        GhCrashPosix_Line("process uptime: %u s (%u:%02u:%02u)", upSec, upSec / 3600, (upSec / 60) % 60, upSec % 60);
    }
    if (n > 0 && GhCrashPosix_StatField(buf, n, 14, utime) && GhCrashPosix_StatField(buf, n, 15, stime))
        GhCrashPosix_Line("process cpu time: %llu s user, %llu s kernel", utime / (unsigned long long)hz, stime / (unsigned long long)hz);
    const char* session = getenv("XDG_SESSION_TYPE");
    const char* desktop = getenv("XDG_CURRENT_DESKTOP");
    const char* sdl = getenv("SDL_VIDEODRIVER");
    GhCrashPosix_Line("session: %s, desktop %s, DISPLAY %s, WAYLAND_DISPLAY %s, SDL_VIDEODRIVER %s", session ? session : "not set",
        desktop ? desktop : "not set", getenv("DISPLAY") ? "set" : "not set", getenv("WAYLAND_DISPLAY") ? "set" : "not set",
        sdl ? sdl : "not set");
}

// Every module: base, span, GNU build id (what matches it to its .dbg), path; then the whole memory map.
static void GhCrashPosix_SectionModules() {
    const unsigned eip = GhCrashPosix_Reg(REG_EIP);
    const int crashModule = GhCrash_FindModule(s_aCrashMods, s_nCrashMods, eip);
    GhCrashPosix_Line("count: %d", s_nCrashMods);
    GhCrashPosix_Line("base       size       build id         path");
    for (int k = 0; k < s_nCrashMods; k++) {
        char id[48];
        id[0] = 0;
        const unsigned char* b = (const unsigned char*)(unsigned long)s_aCrashMods[k].base;
        const unsigned size = s_aCrashMods[k].size;
        GhCrashPosix_Guard([&] { if (GhCrashPosix_Readable(s_aCrashMods[k].base, 4096 < size ? 4096 : size)) GhCrashPosix_BuildId(b, size, 8, id, sizeof(id)); });
        char marker[64];
        marker[0] = 0;
        if (k == crashModule) snprintf(marker, sizeof(marker), "  <== crash at +0x%X", eip - s_aCrashMods[k].base);
        GhCrashPosix_Line("0x%08X 0x%08X %-16s %s%s", s_aCrashMods[k].base, s_aCrashMods[k].size, id[0] ? id : "-",
            s_aCrashModPaths[k], marker);
    }
    GhCrashPosix_Line("memory map (/proc/self/maps, %d regions):", s_nCrashRegions);
    for (int k = 0; k < s_nCrashRegions; ++k) {
        char line[600];
        int len = s_aCrashRegions[k].lineLen < 590 ? s_aCrashRegions[k].lineLen : 590;
        memcpy(line, s_aCrashMaps + s_aCrashRegions[k].line, (size_t)len);
        line[len] = 0;
        GhCrashPosix_Line("  %s", line);
    }
}

static void GhCrashPosix_SectionBuild() {
    GhCrashPosix_Line("build date: %s %s (when CrashHandler.cpp was compiled)", __DATE__, __TIME__);
    GhCrashPosix_Line("git commit: not recorded at build time");
    GhCrashPosix_Line("compiler: gcc %d.%d.%d", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
    GhCrashGame_Build();
    // The module that holds this code: found in the snapshot by address (dladdr takes the loader's lock).
    const unsigned self = (unsigned)(unsigned long)(void*)&GhCrashPosix_SectionBuild;
    const int m = GhCrash_FindModule(s_aCrashMods, s_nCrashMods, self);
    if (m >= 0) {
        char id[48];
        id[0] = 0;
        const unsigned char* b = (const unsigned char*)(unsigned long)s_aCrashMods[m].base;
        GhCrashPosix_Guard([&] { GhCrashPosix_BuildId(b, s_aCrashMods[m].size, 20, id, sizeof(id)); });
        GhCrashPosix_Line("%s build id: %s", s_aCrashMods[m].name, id[0] ? id : "none");
    }
}

static void GhCrashPosix_SectionFiles() {
    GhCrashPosix_Line("log: %s", s_CrashReport.txtPath);
    GhCrashPosix_CoreLine("dump");
    char zip[1200];
    if (GhZip_ArchivePath(s_CrashReport.txtPath, zip, sizeof(zip)))
        GhCrashPosix_Line("archive: %s (written right after this log; it holds this .txt)", zip);
    GhCrashPosix_Line("Send the .zip to the Ghosting Mod Renewed Discord: %s", GH_CRASH_DISCORD_URL);
    GhCrashPosix_Line("No .zip next to this file: send this .txt (and the core dump if asked).");
}

static void GhCrashPosix_WriteSection(int i) {
    switch (i) {
    case 0: GhCrashPosix_SectionSummary(); break;
    case 1: GhCrashPosix_SectionException(); break;
    case 2: GhCrashPosix_SectionRegisters(); break;
    case 3: GhCrashPosix_SectionCode(); break;
    case 4: GhCrashPosix_SectionStackMemory(); break;
    case 5: GhCrashPosix_SectionCallStack(); break;
    case 6: GhCrashPosix_SectionOtherThreads(); break;
    case 7: GhCrashGame_Game(); break;
    case 8: GhCrashGame_Console(); break;
    case 9: GhCrashPosix_SectionSystem(); break;
    case 10: GhCrashGame_MemoryHistory(); break;
    case 11: GhCrashPosix_SectionModules(); break;
    case 12: GhCrashPosix_SectionBuild(); break;
    case 13: GhCrashPosix_SectionFiles(); break;
    }
}

// --- the archive ----------------------------------------------------------------------------------------
static unsigned char s_aCrashZipArena[512 * 1024];
static unsigned char s_aCrashZipIn[64 * 1024];
static unsigned char s_aCrashZipOut[64 * 1024];
static GhZipEntry s_aCrashZipEntries[1];
static bool GhCrashZip_Write(void* ctx, const void* data, unsigned n) {
    const int fd = (int)(long)ctx;
    const char* p = (const char*)data;
    while (n > 0) {
        const ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w;
        n -= (unsigned)w;
    }
    return true;
}
static bool GhCrashZip_Seek(void* ctx, unsigned pos) { return lseek((int)(long)ctx, (off_t)pos, SEEK_SET) == (off_t)pos; }
static bool GhCrashZip_SeekEnd(void* ctx) { return lseek((int)(long)ctx, 0, SEEK_END) >= 0; }
static bool GhCrashZip_Read(void* ctx, void* data, unsigned cap, unsigned& got) {
    for (;;) {
        const ssize_t r = read((int)(long)ctx, data, cap);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return false;
        got = (unsigned)r;
        return true;
    }
}
static void GhCrashPosix_CreateZip() {
    CCrashPosixReport& r = s_CrashReport;
    r.zipPath[0] = 0;
    char path[1200];
    if (!r.txtPath[0] || !GhZip_ArchivePath(r.txtPath, path, sizeof(path))) return;
    const int in = open(r.txtPath, O_RDONLY | O_CLOEXEC);
    if (in < 0) return;
    const int out = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out < 0) { close(in); return; }
    bool ok = false;
    GhCrashPosix_Guard([&] {
        GhZipIo io = { (void*)(long)out, GhCrashZip_Write, GhCrashZip_Seek, GhCrashZip_SeekEnd };
        unsigned pos = 0;
        GhZipEntry& e = s_aCrashZipEntries[0];
        memset(&e, 0, sizeof(e));
        if (!GhZip_EntryName(r.txtPath, e.name, sizeof(e.name))) return;
        GhZip_DosTime(r.local.tm_year, r.local.tm_mon, r.local.tm_mday, r.local.tm_hour, r.local.tm_min, r.local.tm_sec, e.dosTime, e.dosDate);
        GhZipSource src = { (void*)(long)in, GhCrashZip_Read };
        GhZipWork work = { s_aCrashZipArena, (unsigned)sizeof(s_aCrashZipArena), 0, s_aCrashZipIn, s_aCrashZipOut, (unsigned)sizeof(s_aCrashZipIn) };
        ok = GhZip_AddEntry(io, pos, src, e, work, 6) && GhZip_Finish(io, pos, s_aCrashZipEntries, 1);
    });
    close(in);
    close(out);
    if (ok) GhCrashPosix_Copy(r.zipPath, (int)sizeof(r.zipPath), path);
    else unlink(path);   // a half-written archive is no archive
}

// --- the handler ----------------------------------------------------------------------------------------
static void GhCrashPosix_WriteReport() {
    CCrashPosixReport& r = s_CrashReport;
    r.txtPath[0] = 0;
    r.zipPath[0] = 0;
    r.headline[0] = 0;
    r.when = time(NULL);
    localtime_r(&r.when, &r.local);
    strftime(r.name, sizeof(r.name), "crash-%Y-%m-%d-%H-%M-%S", &r.local);
    const int stamp = (int)strlen(r.name);
    snprintf(r.name + stamp, sizeof(r.name) - (size_t)stamp, "-%d", (int)getpid());

    GhCrashPosix_Guard([] { GhCrashPosix_SnapshotMaps(); });
    GhCrashPosix_Guard([] { GhCrashPosix_PrepareStack(); });
    GhCrashPosix_Guard([] {
        char where[160];
        GhCrash_FormatAddress(s_aCrashMods, s_nCrashMods, GhCrashPosix_Reg(REG_EIP), where, sizeof(where));
        GhCrash_HeadlineLine(GhCrashPosix_Name(s_CrashReport.sig, s_CrashReport.kind), where, s_CrashReport.headline,
            sizeof(s_CrashReport.headline));
    });
    if (!r.headline[0]) GhCrashPosix_Copy(r.headline, (int)sizeof(r.headline), GhCrashPosix_Name(r.sig, r.kind));

    // The mod folder (taken at install), else the working directory: losing the log is worse.
    char dir[1024];
    if (s_szCrashModDir[0]) GhCrashPosix_Copy(dir, (int)sizeof(dir), s_szCrashModDir);
    else if (!getcwd(dir, sizeof(dir))) dir[0] = 0;
    if (dir[0]) {
        snprintf(r.txtPath, sizeof(r.txtPath), "%s/ghosting_%s.txt", dir, r.name);
        s_CrashTxt.fd = open(r.txtPath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (s_CrashTxt.fd < 0) r.txtPath[0] = 0;
    }
    if (s_CrashTxt.fd >= 0) {
        s_CrashTxt.nUsed = 0;
        s_CrashTxt.mem = NULL;
        for (int i = 0; i < GH_CRASH_SECTION_COUNT; i++) {
            GhCrashPosix_Line("== %s ==", GhCrash_Section(i));
            if (!GhCrashPosix_Guard([i] { GhCrashPosix_WriteSection(i); })) {
                s_CrashTxt.mem = NULL;
                GhCrashPosix_Line("section failed: signal %d (address 0x%08X, at %s)", s_nCrashGuardSig, s_nCrashGuardAddr,
                    GhCrashPosix_Where(s_nCrashGuardEip, true));
            }
            GhCrashPosix_Raw("\n", 1);
            GhCrashPosix_Flush();   // on disk section by section: a later fault keeps what was written
        }
        close(s_CrashTxt.fd);
        s_CrashTxt.fd = -1;
    }
    GhCrashPosix_Guard([] { GhCrashPosix_CreateZip(); });

    // stderr too: a terminal or the launcher's log shows where the files are.
    char note[1400];
    const int n = snprintf(note, sizeof(note), "Ghosting Mod Renewed crashed: %s\n  crash log: %s\n", r.headline,
        r.zipPath[0] ? r.zipPath : r.txtPath[0] ? r.txtPath : "not written");
    if (n > 0) GhCrashPosix_WriteAll(2, note, n < (int)sizeof(note) ? n : (int)sizeof(note) - 1);
}

static void GhCrashPosix_Handler(int sig, siginfo_t* info, void* ucv);
static void GhCrashPosix_RestorePrevious() {
    struct sigaction dfl;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    for (int k = 0; k < GH_CRASH_SIGNAL_COUNT; ++k) sigaction(s_aCrashSignals[k], s_bCrashNoChain ? &dfl : &s_aCrashPrev[k], NULL);
}
static void GhCrashPosix_Default(int sig) {
    struct sigaction dfl;
    memset(&dfl, 0, sizeof(dfl));
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(sig, &dfl, NULL);
}

// Ours back on top of every signal where someone else's handler is now (see the top of this file); the
// handler found there is the one the signal goes on to. The count of signals taken back.
static int GhCrashPosix_Reassert() {
    if (!s_bCrashInstalled || s_lCrashHandlerBusy) return 0;
    int taken = 0;
    for (int k = 0; k < GH_CRASH_SIGNAL_COUNT; ++k) {
        struct sigaction cur;
        if (sigaction(s_aCrashSignals[k], NULL, &cur) != 0) continue;
        if ((cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == GhCrashPosix_Handler) continue;
        s_aCrashPrev[k] = cur;
        sigaction(s_aCrashSignals[k], &s_CrashOurs, NULL);
        ++taken;
    }
    return taken;
}
static void* GhCrashPosix_WatchMain(void*) {
    pthread_setname_np(pthread_self(), "gh-crash-watch");
    pthread_mutex_lock(&s_CrashWatchMutex);
    while (!s_lCrashWatchStop) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += 1;
        pthread_cond_timedwait(&s_CrashWatchCond, &s_CrashWatchMutex, &until);
        if (!s_lCrashWatchStop) GhCrashPosix_Reassert();
    }
    pthread_mutex_unlock(&s_CrashWatchMutex);
    return NULL;
}

static void GhCrashPosix_Handler(int sig, siginfo_t* info, void* ucv) {
    const int tid = GhCrashPosix_Tid();
    if (s_lCrashHandlerBusy == 2) {
        // The report is done and the handler it was handed to put ours back (breakpad does): the end.
        GhCrashPosix_Default(sig);
        if (info->si_code <= 0) raise(sig);
        return;
    }
    if (s_lCrashHandlerBusy) {
        if (tid == s_nCrashReportTid) {
            if (s_nCrashGuard > 0) {
                s_nCrashGuardSig = sig;
                s_nCrashGuardAddr = (unsigned)(unsigned long)info->si_addr;
                s_nCrashGuardEip = (unsigned)((ucontext_t*)ucv)->uc_mcontext.gregs[REG_EIP];
                siglongjmp(s_aCrashGuard[s_nCrashGuard - 1], 1);
            }
            // A fault in the report outside every guard: the report is over; hand the signal on.
            GhCrashPosix_RestorePrevious();
            return;
        }
        // Another thread, while the report is written: it waits, then dies with the process.
        while (s_lCrashHandlerBusy == 1) { struct timespec ts = { 0, 10 * 1000 * 1000 }; nanosleep(&ts, NULL); }
        return;   // the handlers are the previous ones now: the fault repeats into them
    }
    if (!__sync_bool_compare_and_swap(&s_lCrashHandlerBusy, 0, 1)) {
        while (s_lCrashHandlerBusy == 1) { struct timespec ts = { 0, 10 * 1000 * 1000 }; nanosleep(&ts, NULL); }
        return;
    }
    s_nCrashReportTid = tid;
    CCrashPosixReport& r = s_CrashReport;
    r.sig = sig;
    r.faultTid = tid;
    memcpy(&r.info, info, sizeof(r.info));
    memcpy(&r.uc, ucv, sizeof(r.uc));
    r.kind = GH_CRASH_KIND_SIGNAL;
    if (sig == SIGABRT && s_nCrashPureCall) r.kind = GH_CRASH_KIND_PURECALL;
    else if (info->si_code > 0 && GhCrashPosix_IsStackOverflow(sig, (unsigned)(unsigned long)info->si_addr, GhCrashPosix_Reg(REG_ESP)))
        r.kind = GH_CRASH_KIND_STACK_OVERFLOW;

    GhCrashPosix_Guard([] { GhCrashPosix_WriteReport(); });
    GhCrashPosix_Guard([] { GhCrashDialog_Show(s_CrashReport.headline, s_CrashReport.txtPath, NULL, s_CrashReport.zipPath); });

    // Hand the signal on: the handler before ours, or the default (the kernel's core dump). A fault
    // repeats when this returns; a signal someone sent (kill, raise, abort) is raised again.
    GhCrashPosix_RestorePrevious();
    s_lCrashHandlerBusy = 2;
    if (info->si_code <= 0) raise(sig);
}

// server.so's pure virtual call (server.so's own __cxa_pure_virtual calls this).
static void GhCrashPosix_PureCall() {
    s_nCrashPureCall = 1;
    raise(SIGABRT);
    abort();
}

// DLLInit, on the main thread: the alternate stack, the handlers, and what the crash path would rather
// not ask for (the mod folder, $HOME, the unwinder loaded once: its first use loads libgcc_s).
static void GhCrashPosix_Install(const char* modDir) {
    if (modDir && modDir[0]) GhCrashPosix_Copy(s_szCrashModDir, (int)sizeof(s_szCrashModDir), modDir);
    const char* home = getenv("HOME");
    s_szCrashHome[0] = 0;
    if (home && strlen(home) < GH_CRASH_PATH_MAX - 2) GhCrashPosix_Copy(s_szCrashHome, (int)sizeof(s_szCrashHome), home);
    s_nCrashMainTid = GhCrashPosix_Tid();
    void* warm[2];
    backtrace(warm, 2);
    if (s_bCrashInstalled) return;
    stack_t ss, old;
    memset(&old, 0, sizeof(old));
    if (sigaltstack(NULL, &old) == 0 && (old.ss_flags & SS_DISABLE)) {
        ss.ss_sp = s_aCrashAltStack;
        ss.ss_size = sizeof(s_aCrashAltStack);
        ss.ss_flags = 0;
        s_bCrashAltStackOurs = sigaltstack(&ss, NULL) == 0;
    }
    const char* noChain = getenv("GH_CRASH_NO_CHAIN");
    s_bCrashNoChain = noChain && noChain[0] == '1';
    memset(&s_CrashOurs, 0, sizeof(s_CrashOurs));
    s_CrashOurs.sa_sigaction = GhCrashPosix_Handler;
    s_CrashOurs.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;   // NODEFER: a fault inside the report reaches the guard
    sigemptyset(&s_CrashOurs.sa_mask);
    for (int k = 0; k < GH_CRASH_SIGNAL_COUNT; ++k) sigaction(s_aCrashSignals[k], &s_CrashOurs, &s_aCrashPrev[k]);
    s_bCrashInstalled = true;
    s_lCrashWatchStop = 0;
    s_bCrashWatch = pthread_create(&s_CrashWatch, NULL, GhCrashPosix_WatchMain, NULL) == 0;
}

// DLLShutdown: the watch thread stopped, the previous handlers back (only where ours is still the one),
// and the alternate stack off: all three live in this module, which is about to be unloaded.
static void GhCrashPosix_Uninstall() {
    if (!s_bCrashInstalled || s_lCrashHandlerBusy) return;
    if (s_bCrashWatch) {
        pthread_mutex_lock(&s_CrashWatchMutex);
        s_lCrashWatchStop = 1;
        pthread_cond_signal(&s_CrashWatchCond);
        pthread_mutex_unlock(&s_CrashWatchMutex);
        pthread_join(s_CrashWatch, NULL);
        s_bCrashWatch = false;
    }
    for (int k = 0; k < GH_CRASH_SIGNAL_COUNT; ++k) {
        struct sigaction cur;
        if (sigaction(s_aCrashSignals[k], NULL, &cur) == 0 && (cur.sa_flags & SA_SIGINFO) && cur.sa_sigaction == GhCrashPosix_Handler)
            sigaction(s_aCrashSignals[k], &s_aCrashPrev[k], NULL);
    }
    if (s_bCrashAltStackOurs) {
        stack_t cur;
        if (sigaltstack(NULL, &cur) == 0 && cur.ss_sp == s_aCrashAltStack && !(cur.ss_flags & SS_ONSTACK)) {
            stack_t off;
            memset(&off, 0, sizeof(off));
            off.ss_flags = SS_DISABLE;
            sigaltstack(&off, NULL);
        }
        s_bCrashAltStackOurs = false;
    }
    s_bCrashInstalled = false;
}

#endif // GH_CRASH_POSIX_HANDLER_H
