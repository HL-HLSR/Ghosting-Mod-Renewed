// Linux crash handler tests (2026-11-30): the pure text of gh_crash_posix.h, and - in a 32-bit build -
// the handler itself (gh_crash_posix_handler.h with the crash window of gh_crash_dialog.cpp) on real
// crashes in child processes: a NULL read, a divide by zero, a stack overflow, a pure virtual call and
// abort(). Each must leave ghosting_crash-*.txt with the 14 sections and the right headline, a .zip that
// holds it, the crash window's arguments (a stand-in zenity records them) and die by its own signal.
// Run: linux/tests/run_tests.sh
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <dirent.h>
#include <signal.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <pthread.h>
#include <fcntl.h>

#if defined(__i386__)
// The game's parts of the report, as CrashHandler.cpp defines them.
static void GhCrashGame_Summary();
static void GhCrashGame_Game();
static void GhCrashGame_Console();
static void GhCrashGame_MemoryHistory();
static void GhCrashGame_Build();
#include "gh_crash_posix_handler.h"
static void GhCrashGame_Summary() { GhCrashPosix_Line("map: test_map"); }
static void GhCrashGame_Game() { GhCrashPosix_Line("game dir: %s/ghostingmod", s_szCrashHome); }
static void GhCrashGame_Console() {
    // the guard's test. A volatile pointer: with GCC's default -fdelete-null-pointer-checks a store through
    // (getpid() == -5 ? 1 : 0) was folded to address 1, and the report's "address 0x00000000" check failed.
    if (getenv("GH_TEST_FAULT_IN_REPORT")) { volatile int* volatile p = 0; *p = 1; }
    GhCrashPosix_Line("source: none (test)");
}
// No core dump for a test crash. Not before the crash: a process that is not dumpable cannot read its own
// /proc/self/task/<id>/syscall (root owns it then), which OTHER THREADS (section 6) reads; this is section 10.
static void GhCrashGame_MemoryHistory() { prctl(PR_SET_DUMPABLE, 0); GhCrashPosix_Line("samples: 0 this session"); }
static void GhCrashGame_Build() { GhCrashPosix_Line("server.so variant: test"); }
#else
#include "gh_crash_posix.h"
#endif

static int g_failed = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::string Str(const char* s) { return s ? s : ""; }

static void TestPure() {
    CHECK(Str(GhCrashPosix_Name(GH_SIG_SEGV, GH_CRASH_KIND_SIGNAL)) == "SIGSEGV");
    CHECK(Str(GhCrashPosix_Name(GH_SIG_SEGV, GH_CRASH_KIND_STACK_OVERFLOW)) == "STACK_OVERFLOW (SIGSEGV)");
    CHECK(Str(GhCrashPosix_Name(GH_SIG_ABRT, GH_CRASH_KIND_PURECALL)) == "GH_PURE_VIRTUAL_CALL");
    CHECK(Str(GhCrashPosix_Name(99, GH_CRASH_KIND_SIGNAL)) == "UNKNOWN_SIGNAL");
    CHECK(Str(GhCrashPosix_CodeText(GH_SIG_SEGV, 1)) == "address not mapped");
    CHECK(Str(GhCrashPosix_CodeText(GH_SIG_FPE, 1)) == "integer divide by zero");
    CHECK(Str(GhCrashPosix_CodeText(GH_SIG_ABRT, -6)) == "sent by tkill() / raise() / abort()");
    CHECK(Str(GhCrashPosix_CodeText(GH_SIG_SEGV, 0x80)) == "raised by the kernel (general protection fault)");
    CHECK(Str(GhCrashPosix_CodeText(GH_SIG_BUS, 77)) == "not known");

    // page fault error code: bit 1 write, bit 4 instruction fetch
    CHECK(GhCrashPosix_AccessKind(14, 4, 0x10, 0x8000) == 0);
    CHECK(GhCrashPosix_AccessKind(14, 6, 0x10, 0x8000) == 1);
    CHECK(GhCrashPosix_AccessKind(14, 0x14, 0x10, 0x8000) == 8);
    CHECK(GhCrashPosix_AccessKind(14, 4, 0x8000, 0x8000) == 8);
    CHECK(GhCrashPosix_AccessKind(13, 0, 0, 0x8000) == -1);
    char out[256];
    GhCrashPosix_DescribeAccess(0, 0x10, out, sizeof(out));
    CHECK(Str(out) == "read of address 0x00000010");
    GhCrashPosix_DescribeAccess(1, 0xDEADBEEF, out, sizeof(out));
    CHECK(Str(out) == "write of address 0xDEADBEEF");
    GhCrashPosix_DescribeAccess(-1, 0, out, sizeof(out));
    CHECK(Str(out) == "access of address 0x00000000 (kind not known)");

    CHECK(GhCrashPosix_IsStackOverflow(GH_SIG_SEGV, 0xBF000FFC, 0xBF001000));
    CHECK(GhCrashPosix_IsStackOverflow(GH_SIG_SEGV, 0xBF001010, 0xBF001000));
    CHECK(!GhCrashPosix_IsStackOverflow(GH_SIG_SEGV, 0x10, 0xBF001000));
    CHECK(!GhCrashPosix_IsStackOverflow(GH_SIG_BUS, 0xBF000FFC, 0xBF001000));

    const char* line = "f7c4c000-f7c6e000 r-xp 00022000 103:02 1234567                   /usr/lib32/libc.so.6\n";
    GhMapsLine m;
    CHECK(GhCrashPosix_ParseMapsLine(line, (int)strlen(line), m));
    CHECK(m.start == 0xf7c4c000u && m.end == 0xf7c6e000u && m.offset == 0x22000u);
    CHECK(Str(m.perms) == "r-xp");
    CHECK(std::string(m.path, (size_t)m.pathLen) == "/usr/lib32/libc.so.6");
    const char* anon = "ff9a1000-ff9c2000 rw-p 00000000 00:00 0";
    CHECK(GhCrashPosix_ParseMapsLine(anon, (int)strlen(anon), m) && m.pathLen == 0);
    const char* wide = "7f1234567000-7f1234568000 r--p 00000000 00:00 0 /x";
    CHECK(!GhCrashPosix_ParseMapsLine(wide, (int)strlen(wide), m));

    const char* status = "Name:\thl2_linux\nVmSize:\t 3123456 kB\nRssAnon:\t  812345 kB\nThreads:\t42\n";
    CHECK(GhCrashPosix_Field(status, (int)strlen(status), "VmSize:") == 3123456);
    CHECK(GhCrashPosix_Field(status, (int)strlen(status), "Threads:") == 42);
    CHECK(GhCrashPosix_Field(status, (int)strlen(status), "VmSwap:") == -1);

    const char* stat = "1234 (hl2 (main) x) S 1 1234 1234 0 -1 4194560 100 0 0 0 250 30 0 0 20 0 42 0 987654 3000 1000\n";
    unsigned long long v = 0;
    CHECK(GhCrashPosix_StatField(stat, (int)strlen(stat), 3, v) && v == 'S');
    CHECK(GhCrashPosix_StatField(stat, (int)strlen(stat), 14, v) && v == 250);
    CHECK(GhCrashPosix_StatField(stat, (int)strlen(stat), 15, v) && v == 30);
    CHECK(GhCrashPosix_StatField(stat, (int)strlen(stat), 22, v) && v == 987654);
    CHECK(!GhCrashPosix_StatField(stat, (int)strlen(stat), 40, v));

    int nr = 0;
    unsigned sp = 0, pc = 0;
    const char* sys = "240 0x8a3c 0x80 0x0 0x0 0x0 0x0 0xffd1c2a0 0xf7f33579\n";
    CHECK(GhCrashPosix_ParseSyscall(sys, (int)strlen(sys), nr, sp, pc) && nr == 240 && sp == 0xffd1c2a0u && pc == 0xf7f33579u);
    CHECK(GhCrashPosix_ParseSyscall("-1 0xffd1c2a0 0xf7f33579\n", 25, nr, sp, pc) && nr == -1 && pc == 0xf7f33579u);
    CHECK(GhCrashPosix_ParseSyscall("running\n", 8, nr, sp, pc) && nr == -2);

    GhCrashPosix_FileUri("/home/a b/ghosting_crash-1.zip", out, sizeof(out));
    CHECK(Str(out) == "file:///home/a%20b/ghosting_crash-1.zip");
    GhCrashPosix_FileUri("/x/'q'", out, sizeof(out));
    CHECK(Str(out) == "file:///x/%27q%27");
    char small[12];
    CHECK(GhCrashPosix_FileUri("/home/abcdefgh", small, sizeof(small)) == 0 && small[0] == 0);

    CHECK(!GhCrashPosix_KeepEnv("LD_LIBRARY_PATH=/g/bin:/g/bin/compat32"));
    CHECK(!GhCrashPosix_KeepEnv("LD_PRELOAD=/x/gameoverlayrenderer.so"));
    CHECK(!GhCrashPosix_KeepEnv("LOCPATH=/g/bin/locale"));
    CHECK(GhCrashPosix_KeepEnv("DISPLAY=:0"));
    CHECK(GhCrashPosix_KeepEnv("XDG_CURRENT_DESKTOP=KDE"));
    CHECK(GhCrashPosix_KeepEnv("LDX=1"));

    GhCrash_RewriteProfile("log file: /home/kanoyo/Games/x.txt and /home/kanoyo2/y", "/home/kanoyo", out, sizeof(out));
    char out2[256];
    GhCrashPosix_HomeTilde(out, out2, sizeof(out2));
    CHECK(Str(out2) == "log file: ~/Games/x.txt and /home/kanoyo2/y");
}

#if defined(__i386__)
// A dynamic symbol of this executable (built with -rdynamic) for the symbol lookup.
extern "C" __attribute__((noinline, used, visibility("default"))) int GhCrashTestExported(int x) { return x * 3 + 1; }

static void TestElf() {
    // The executable's own image: build id and dynamic symbols, as the handler reads a module.
    FILE* f = fopen("/proc/self/maps", "r");
    char buf[1024];
    unsigned base = 0, end = 0;
    char self[600];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    CHECK(n > 0);
    self[n > 0 ? n : 0] = 0;
    while (f && fgets(buf, sizeof(buf), f)) {
        GhMapsLine m;
        if (!GhCrashPosix_ParseMapsLine(buf, (int)strlen(buf), m) || std::string(m.path, (size_t)m.pathLen) != self) continue;
        if (!base && m.offset == 0) base = m.start;
        if (base) end = m.end;
    }
    if (f) fclose(f);
    CHECK(base != 0);
    if (!base) return;
    const unsigned char* b = (const unsigned char*)(unsigned long)base;
    char id[64];
    CHECK(GhCrashPosix_BuildId(b, end - base, 20, id, sizeof(id)) == 40);
    const char* name = NULL;
    unsigned off = 0;
    const unsigned fn = (unsigned)(unsigned long)(void*)&GhCrashTestExported;
    CHECK(GhCrashPosix_Symbol(b, end - base, fn + 2, &name, &off));
    CHECK(Str(name) == "GhCrashTestExported" && off == 2);
}

// --- the handler, on real crashes ----------------------------------------------------------------------
static std::string g_root;
extern "C" __attribute__((noinline, used, visibility("default"))) void GhCrashTestNullRead() {
    volatile int* p = (volatile int*)(unsigned long)(getpid() == -5 ? 1 : 0);
    volatile int v = *p;
    (void)v;
}
extern "C" __attribute__((noinline, used, visibility("default"))) int GhCrashTestDivide(volatile int z) { return 7 / z; }
extern "C" __attribute__((noinline, used, visibility("default"))) int GhCrashTestRecurse(int depth) {
    volatile char pad[2048];
    pad[0] = (char)depth;
    return GhCrashTestRecurse(depth + 1) + pad[0];
}
struct PureBase;
static __attribute__((noinline)) void CallPure(PureBase* p);
struct PureBase { PureBase() { CallPure(this); } virtual ~PureBase() {} virtual void Pure() = 0; };
struct PureDerived : PureBase { virtual void Pure() {} };
static __attribute__((noinline)) void CallPure(PureBase* p) { p->Pure(); }
extern "C" __attribute__((visibility("hidden"))) void __cxa_pure_virtual() { GhCrashPosix_PureCall(); }

static std::string ReadAll(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string s;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}
static void WriteText(const std::string& path, const std::string& s, mode_t mode) {
    FILE* f = fopen(path.c_str(), "wb");
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
    chmod(path.c_str(), mode);
}
static std::vector<std::string> FilesIn(const std::string& dir, const char* suffix) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (name.size() > strlen(suffix) && name.compare(name.size() - strlen(suffix), strlen(suffix), suffix) == 0) out.push_back(dir + "/" + name);
    }
    closedir(d);
    return out;
}

// A stand-in for Steam's breakpad: installed after ours, it writes its marker when a crash reaches it, then
// puts back the handler it found (ours) and returns, as breakpad's ExceptionHandler does.
static struct sigaction g_foreignPrev;
static std::string g_foreignMarker;
static void ForeignHandler(int, siginfo_t*, void*) {
    const int fd = open(g_foreignMarker.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { if (write(fd, "foreign\n", 8) < 0) {} close(fd); }
    sigaction(SIGSEGV, &g_foreignPrev, NULL);
}

// Runs one crash in a child; returns the signal it died by (0 = it did not die by a signal).
static int RunCrash(const std::string& mod, const std::string& kind) {
    const pid_t pid = fork();
    if (pid == 0) {
        setenv("HOME", g_root.c_str(), 1);
        setenv("DISPLAY", ":99", 1);
        setenv("XDG_CURRENT_DESKTOP", "GNOME", 1);
        setenv("LD_LIBRARY_PATH", "/game/bin:/game/bin/compat32", 1);
        setenv("PATH", (g_root + "/fakebin").c_str(), 1);
        setenv("GH_TEST_RECORD", (mod + "/window-args.txt").c_str(), 1);
        GhCrashPosix_Install(mod.c_str());
        if (kind == "null") {
            // a second thread for OTHER THREADS, asleep in the kernel
            static volatile int started = 0;
            pthread_t t;
            pthread_create(&t, NULL, [](void*) -> void* { pthread_setname_np(pthread_self(), "gh-sleeper"); started = 1; for (;;) sleep(10); return NULL; }, NULL);
            while (!started) usleep(1000);
            usleep(20 * 1000);
        }
        if (kind == "guard") setenv("GH_TEST_FAULT_IN_REPORT", "1", 1);
        alarm(30);   // a handler loop would hang here: SIGALRM fails the test instead
        if (kind == "foreign") {
            g_foreignMarker = mod + "/foreign-ran.txt";
            struct sigaction sa;
            memset(&sa, 0, sizeof(sa));
            sa.sa_sigaction = ForeignHandler;
            sa.sa_flags = SA_SIGINFO;
            sigemptyset(&sa.sa_mask);
            sigaction(SIGSEGV, &sa, &g_foreignPrev);
            usleep(1500 * 1000);   // the watch thread puts ours back on top within a second
            GhCrashTestNullRead();
        }
        if (kind == "null" || kind == "guard") GhCrashTestNullRead();
        else if (kind == "div0") GhCrashTestDivide(0);
        else if (kind == "stack") GhCrashTestRecurse(0);
        else if (kind == "pure") { PureDerived d; }
        else if (kind == "abort") abort();
        else if (kind == "kill") { kill(getpid(), SIGSEGV); for (;;) pause(); }   // any thread may take it
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) ? WTERMSIG(status) : 0;
}

static void TestHandler(const char* kind, int expectSignal, const char* headline, const char* symbol) {
    const std::string mod = g_root + "/mod-" + kind;
    mkdir(mod.c_str(), 0755);
    const int sig = RunCrash(mod, kind);
    printf("== crash %s: signal %d\n", kind, sig);
    CHECK(sig == expectSignal);
    const std::vector<std::string> txts = FilesIn(mod, ".txt");
    std::string txt;
    for (size_t i = 0; i < txts.size(); ++i) if (txts[i].find("/ghosting_crash-") != std::string::npos) txt = txts[i];
    CHECK(!txt.empty());
    const std::string log = ReadAll(txt);
    for (int i = 0; i < GH_CRASH_SECTION_COUNT; ++i) {
        const std::string head = std::string("== ") + GhCrash_Section(i) + " ==\n";
        if (log.find(head) == std::string::npos) { fprintf(stderr, "  missing section %s\n", GhCrash_Section(i)); CHECK(false); }
    }
    CHECK(log.find(std::string("crash: ") + headline) != std::string::npos);
    CHECK((log.find("section failed") != std::string::npos) == !strcmp(kind, "guard"));
    if (!strcmp(kind, "guard"))   // the fault inside LAST CONSOLE OUTPUT ends that section only
        CHECK(log.find("== LAST CONSOLE OUTPUT ==\nsection failed: signal 11 (address 0x00000000, at crash_posix_tests.32+0x") != std::string::npos &&
              log.find("\n\n== SYSTEM ==\n") != std::string::npos);
    if (!strcmp(kind, "kill")) {   // a SIGSEGV someone sent: no fault address, no access line
        CHECK(log.find("code 0: sent by kill()") != std::string::npos);
        CHECK(log.find("access: ") == std::string::npos && log.find("fault address: ") == std::string::npos);
    }
    if (!strcmp(kind, "foreign"))   // the handler found on top got the signal after the report
        CHECK(ReadAll(mod + "/foreign-ran.txt") == "foreign\n");
    if (!strcmp(kind, "null")) {
        CHECK(log.find("threads in process: 3") != std::string::npos);   // main, gh-sleeper, gh-crash-watch
        CHECK(log.find("\"gh-sleeper\" (not the main thread) state S") != std::string::npos);
        CHECK(log.find("  pc 0x") != std::string::npos);
    }
    const size_t table = log.find("== MODULES =="), map = log.find("memory map (/proc/self/maps");
    CHECK(table != std::string::npos && map != std::string::npos && log.substr(table, map - table).find("ld.so.cache") == std::string::npos);
    if (symbol) CHECK(log.find(std::string("symbol: ") + symbol) != std::string::npos);
    CHECK(log.find("map: test_map") != std::string::npos);
    CHECK(log.find("game dir: ~/ghostingmod") != std::string::npos);   // $HOME written as ~
    CHECK(log.find(g_root + "/") == std::string::npos);               // and nowhere in full
    CHECK(log.find("unwound by libgcc from the signal frame") != std::string::npos);
    if (log.find(std::string("crash: ") + headline) == std::string::npos)
        fprintf(stderr, "%s\n", log.substr(0, 3000).c_str());
    // the archive holds the log
    const std::vector<std::string> zips = FilesIn(mod, ".zip");
    CHECK(zips.size() == 1);
    if (zips.size() == 1) {
        const std::string cmd = "python3 -I -c \"import sys,zipfile; z=zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None; "
            "n=z.namelist(); assert len(n)==1 and n[0].startswith('ghosting_crash-'); assert b'== FILES ==' in z.read(n[0])\" '" + zips[0] + "'";
        CHECK(system(cmd.c_str()) == 0);
    }
    // the crash window: its own process, so wait for the stand-in zenity
    std::string args;
    for (int k = 0; k < 100 && args.empty(); ++k) { usleep(50 * 1000); args = ReadAll(mod + "/window-args.txt"); }
    CHECK(args.find("--title=Ghosting Mod Renewed") != std::string::npos);
    CHECK(args.find("--ok-label=Open folder") != std::string::npos);
    CHECK(args.find("Oops! Ghosting Mod Renewed just crashed!") != std::string::npos);
    CHECK(args.find(headline) != std::string::npos);
    CHECK(!zips.empty() && args.find("File: " + zips[0]) != std::string::npos);
    CHECK(args.find("LD_LIBRARY_PATH=") == std::string::npos);        // the game's 32-bit paths stay behind
}
#endif

int main() {
    TestPure();
#if defined(__i386__)
    TestElf();
    char tmpl[] = "/tmp/gh-crash-tests-XXXXXX";
    const char* root = mkdtemp(tmpl);
    if (!root) { perror("mkdtemp"); return 2; }
    g_root = root;
    mkdir((g_root + "/fakebin").c_str(), 0755);
    // The stand-in zenity: records its arguments and the environment, answers Close. sh and the tools the
    // script asks for come from the system (the script runs them by name: command -v).
    WriteText(g_root + "/fakebin/zenity", "#!/bin/sh\n{ for a in \"$@\"; do printf '%s\\n' \"$a\"; done; env; } > \"$GH_TEST_RECORD.tmp\"; "
        "mv \"$GH_TEST_RECORD.tmp\" \"$GH_TEST_RECORD\"; exit 1\n", 0755);
    const char* tools[] = { "printf", "env", "mv" };
    for (unsigned k = 0; k < 3; ++k) {
        const std::string link = g_root + "/fakebin/" + tools[k];
        const std::string target = std::string("/usr/bin/") + tools[k];
        if (symlink(target.c_str(), link.c_str()) != 0 && errno != EEXIST) perror(link.c_str());
    }
    TestHandler("null", SIGSEGV, "SIGSEGV in crash_posix_tests.32+0x", "GhCrashTestNullRead+0x");
    TestHandler("div0", SIGFPE, "SIGFPE in crash_posix_tests.32+0x", "GhCrashTestDivide+0x");
    TestHandler("stack", SIGSEGV, "STACK_OVERFLOW (SIGSEGV) in crash_posix_tests.32+0x", "GhCrashTestRecurse+0x");
    TestHandler("pure", SIGABRT, "GH_PURE_VIRTUAL_CALL in ", NULL);
    TestHandler("abort", SIGABRT, "SIGABRT in ", NULL);
    TestHandler("guard", SIGSEGV, "SIGSEGV in crash_posix_tests.32+0x", "GhCrashTestNullRead+0x");
    TestHandler("kill", SIGSEGV, "SIGSEGV in ", NULL);
    TestHandler("foreign", SIGSEGV, "SIGSEGV in crash_posix_tests.32+0x", "GhCrashTestNullRead+0x");
    if (!g_failed && !getenv("GH_CRASH_TESTS_KEEP")) { const std::string rm = "rm -rf '" + g_root + "'"; if (system(rm.c_str()) != 0) {} }
    else fprintf(stderr, "kept %s for a look\n", g_root.c_str());
#endif
    printf("crash_posix_tests: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
