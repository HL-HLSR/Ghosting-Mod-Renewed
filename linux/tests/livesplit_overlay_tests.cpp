// LiveSplit overlay of libtogl.so (togl_dxvk/livesplit_overlay.cpp): the worker thread at process exit.
// Before 2026-12-01 the worker was detached and never stopped. At exit the destructor of the overlay's
// state freed the frame buffer (munmap: it is large), the worker swapped that buffer in and wrote the next
// frame into it: SIGSEGV after "Quit" in the main menu, and the launcher reported a crash.
// Each child process starts the worker with LiveSplit frames flowing and returns from main; an exit
// handler registered before any static object (constructor priority 101) waits 200 ms after the overlay's
// state is destroyed, so a worker still running hits the freed buffer every time. Run: linux/tests/run_tests.sh
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "livesplit_overlay.h"

static int g_failed = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static volatile bool g_slowExit = false;

static void SlowExit() {
    if (g_slowExit) usleep(200 * 1000);
}

// Before every static constructor, so this handler runs after every static destructor.
__attribute__((constructor(101))) static void RegisterSlowExit() {
    atexit(SlowExit);
}

static uint64_t NowUnixMs() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

// The LiveSplitLinux frame file: "HLS2", 64-byte header, BGRA pixels; write_ms kept fresh by a thread.
static const uint32_t kW = 512, kH = 256;
static uint8_t* g_frame = nullptr;

static void* KeepFresh(void*) {
    for (;;) {
        uint64_t now = NowUnixMs();
        memcpy(g_frame + 8 + 8, &now, sizeof(now));   // write_ms after magic, seq, width, height
        usleep(100 * 1000);
    }
    return nullptr;
}

static void MakeFrame(const std::string& path) {
    size_t size = 64 + (size_t)kW * kH * 4;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) { perror(path.c_str()); exit(2); }
    if (ftruncate(fileno(f), (off_t)size) != 0) { perror("ftruncate"); exit(2); }
    fclose(f);
    FILE* g = fopen(path.c_str(), "r+b");
    g_frame = (uint8_t*)mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fileno(g), 0);
    fclose(g);
    if (g_frame == MAP_FAILED) { perror("mmap"); exit(2); }
    uint32_t head[4] = { 0x32534C48u, 0, kW, kH };   // magic, seq (even: complete), width, height
    memcpy(g_frame, head, sizeof(head));
    uint64_t now = NowUnixMs();
    memcpy(g_frame + 16, &now, 8);
    uint32_t pid = (uint32_t)getpid();
    memcpy(g_frame + 32, &pid, 4);                    // pid after read_ms; format 0 (BGRA)
    uint32_t* px = (uint32_t*)(g_frame + 64);
    for (size_t i = 0; i < (size_t)kW * kH; ++i) px[i] = 0xff3c3c3cu;
}

// A child: the worker running with frames, then main returns. Exit status, or 128 + signal.
static int RunChild(int framesMs) {
    pid_t pid = fork();
    if (pid == 0) {
        g_slowExit = true;
        if (!dxvk_livesplit_overlay::StartForTests()) _exit(3);
        usleep((useconds_t)framesMs * 1000);
        exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main() {
    char dir[] = "/tmp/gh-overlay-tests-XXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    std::string root = dir;
    FILE* ini = fopen((root + "/overlay.ini").c_str(), "wb");
    fputs("enabled=1\nheight=45\nopacity=100\n", ini);
    fclose(ini);
    std::string frame = root + "/frame";
    MakeFrame(frame);
    setenv("HLSR_LIVESPLIT_OVERLAY_DIR", root.c_str(), 1);
    setenv("HLSR_LIVESPLIT_NATIVE_FRAME", frame.c_str(), 1);
    pthread_t fresh;
    pthread_create(&fresh, nullptr, KeepFresh, nullptr);

    // Frames flow: the worker reads them (overlay.log says so).
    int status = RunChild(400);
    CHECK(status == 0);
    FILE* log = fopen((root + "/overlay.log").c_str(), "rb");
    char text[4096] = {};
    if (log) { (void)!fread(text, 1, sizeof(text) - 1, log); fclose(log); }
    CHECK(strstr(text, "frames active (512x256)") != nullptr);

    int crashed = 0;
    for (int run = 0; run < 20; ++run) {
        int code = RunChild(100 + run * 7);
        if (code != 0) {
            ++crashed;
            fprintf(stderr, "  run %d: exit %d%s\n", run, code, code == 128 + SIGSEGV ? " (SIGSEGV)" : "");
        }
    }
    CHECK(crashed == 0);

    // Overlay off: the worker sleeps in its 250 ms wait, exit does not wait for the wait to end.
    ini = fopen((root + "/overlay.ini").c_str(), "wb");
    fputs("enabled=0\n", ini);
    fclose(ini);
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    status = RunChild(50);
    clock_gettime(CLOCK_MONOTONIC, &b);
    long ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    CHECK(status == 0);
    CHECK(ms < 50 + 200 + 150);   // 50 ms of frames + the 200 ms slow exit; no 250 ms wait on top

    printf("%d checks, %d failed\n", g_checks, g_failed);
    std::string rm = "rm -rf '" + root + "'";
    (void)!system(rm.c_str());
    return g_failed ? 1 : 0;
}
