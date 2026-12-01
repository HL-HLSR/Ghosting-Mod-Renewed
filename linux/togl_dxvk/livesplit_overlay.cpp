#include "livesplit_overlay.h"

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#include "d3d9.h"

namespace dxvk_livesplit_overlay {

namespace {

constexpr uint32_t kNativeMagic = 0x32534C48u; // "HLS2"
constexpr size_t kNativeHeaderBytes = 64;
constexpr int kMaxSide = 2048;
constexpr uint32_t kSentinel = 0x5A00FF5Au;
constexpr uint64_t kStaleMs = 1500;

constexpr int kKeyNone = 0;
constexpr int kKeyColor = 1;
constexpr int kKeyLuma = 2;

struct NativeFrameHeader {
    uint32_t magic;
    uint32_t seq;
    uint32_t width;
    uint32_t height;
    uint64_t write_ms;
    uint64_t read_ms;
    uint32_t pid;
    uint32_t format;
    uint64_t reserved[3];
};
static_assert(sizeof(NativeFrameHeader) == kNativeHeaderBytes, "NativeFrameHeader must be 64 bytes");

struct OverlayConfig {
    int enabled = 0;
    float x = 100.0f;
    float y = 50.0f;
    float height = 45.0f;
    float opacity = 100.0f;
    int key = kKeyNone;
    float keyR = 0.0f, keyG = 0.0f, keyB = 0.0f;
    float similarity = 0.08f, smoothness = 0.05f;
    float lumaMin = 0.1f, lumaMinSmooth = 0.05f, lumaMax = 1.0f, lumaMaxSmooth = 0.0f;
    int cropTop = 0, cropRight = 0, cropBottom = 0, cropLeft = 0;
};

struct CropRect {
    int left, top, right, bottom;
};

struct Placement {
    int left, top, width, height;
};

struct Vertex {
    float x, y, z, rhw, u, v;
};

static uint64_t now_unix_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static uint64_t now_mono_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static int same_key(const char* a, int len, const char* b) {
    int i = 0;
    for (; i < len && b[i]; i++) {
        if (a[i] != b[i]) return 0;
    }
    return i == len && !b[i];
}

static float parse_float(const char* s, int len) {
    float value = 0.0f, scale = 0.0f;
    int i = 0, negative = 0;
    if (i < len && (s[i] == '-' || s[i] == '+')) negative = (s[i++] == '-');
    for (; i < len; i++) {
        char ch = s[i];
        if (ch == '.') {
            if (scale > 0.0f) break;
            scale = 1.0f;
            continue;
        }
        if (ch < '0' || ch > '9') break;
        if (scale > 0.0f) {
            scale /= 10.0f;
            value += (ch - '0') * scale;
        } else {
            value = value * 10.0f + (ch - '0');
        }
    }
    return negative ? -value : value;
}

static int hex_digit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static void config_parse(OverlayConfig* c, const char* text, int size) {
    *c = OverlayConfig{};
    int pos = 0;
    while (pos < size) {
        int start = pos;
        while (pos < size && text[pos] != '\n') pos++;
        int end = pos++;
        while (end > start && (text[end - 1] == '\r' || text[end - 1] == ' ')) end--;
        int eq = start;
        while (eq < end && text[eq] != '=') eq++;
        if (eq >= end) continue;
        const char* k = text + start;
        const char* v = text + eq + 1;
        int kl = eq - start;
        int vl = end - eq - 1;
        float f = parse_float(v, vl);
        if (same_key(k, kl, "enabled")) c->enabled = (f != 0.0f);
        else if (same_key(k, kl, "x")) c->x = clampf(f, 0.0f, 100.0f);
        else if (same_key(k, kl, "y")) c->y = clampf(f, 0.0f, 100.0f);
        else if (same_key(k, kl, "height")) c->height = clampf(f, 5.0f, 100.0f);
        else if (same_key(k, kl, "opacity")) c->opacity = clampf(f, 0.0f, 100.0f);
        else if (same_key(k, kl, "key")) c->key = (int)f;
        else if (same_key(k, kl, "key_color") && vl >= 6) {
            int d[6], ok = 1;
            for (int i = 0; i < 6; i++) {
                d[i] = hex_digit(v[i]);
                if (d[i] < 0) ok = 0;
            }
            if (ok) {
                c->keyR = (d[0] * 16 + d[1]) / 255.0f;
                c->keyG = (d[2] * 16 + d[3]) / 255.0f;
                c->keyB = (d[4] * 16 + d[5]) / 255.0f;
            }
        } else if (same_key(k, kl, "similarity")) c->similarity = clampf(f, 1.0f, 1000.0f) / 1000.0f;
        else if (same_key(k, kl, "smoothness")) c->smoothness = clampf(f, 1.0f, 1000.0f) / 1000.0f;
        else if (same_key(k, kl, "luma_min")) c->lumaMin = clampf(f, 0.0f, 1.0f);
        else if (same_key(k, kl, "luma_min_smooth")) c->lumaMinSmooth = clampf(f, 0.0f, 1.0f);
        else if (same_key(k, kl, "luma_max")) c->lumaMax = clampf(f, 0.0f, 1.0f);
        else if (same_key(k, kl, "luma_max_smooth")) c->lumaMaxSmooth = clampf(f, 0.0f, 1.0f);
        else if (same_key(k, kl, "crop_top")) c->cropTop = (int)clampf(f, 0.0f, (float)kMaxSide);
        else if (same_key(k, kl, "crop_right")) c->cropRight = (int)clampf(f, 0.0f, (float)kMaxSide);
        else if (same_key(k, kl, "crop_bottom")) c->cropBottom = (int)clampf(f, 0.0f, (float)kMaxSide);
        else if (same_key(k, kl, "crop_left")) c->cropLeft = (int)clampf(f, 0.0f, (float)kMaxSide);
    }
    if (c->key != kKeyColor && c->key != kKeyLuma) c->key = kKeyNone;
}

static float smoothstep(float e0, float e1, float x) {
    if (e1 <= e0) return x < e0 ? 0.0f : 1.0f;
    float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static float key_alpha(const OverlayConfig* c, float r, float g, float b) {
    if (c->key == kKeyColor) {
        float dr = r - c->keyR, dg = g - c->keyG, db = b - c->keyB;
        float dist = std::sqrt(dr * dr + dg * dg + db * db);
        float base = dist - c->similarity;
        if (base <= 0.0f) return 0.0f;
        return clampf(base / c->smoothness, 0.0f, 1.0f);
    }
    if (c->key == kKeyLuma) {
        float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        float low = smoothstep(c->lumaMin, c->lumaMin + c->lumaMinSmooth, luma);
        float high = c->lumaMaxSmooth > 0.0f
            ? 1.0f - smoothstep(c->lumaMax - c->lumaMaxSmooth, c->lumaMax, luma)
            : (luma > c->lumaMax ? 0.0f : 1.0f);
        return low * high;
    }
    return 1.0f;
}

static void compute_crop(const OverlayConfig* c, int width, int height, CropRect* out) {
    int left = c->cropLeft, right = c->cropRight, top = c->cropTop, bottom = c->cropBottom;
    if (left + right > width - 8) { left = 0; right = 0; }
    if (top + bottom > height - 8) { top = 0; bottom = 0; }
    out->left = left;
    out->top = top;
    out->right = width - right;
    out->bottom = height - bottom;
}

static void key_pixels(const OverlayConfig* c, const uint32_t* source, int stride, const CropRect* crop, uint32_t* target) {
    int width = crop->right - crop->left;
    for (int y = crop->top; y < crop->bottom; y++) {
        const uint32_t* row = source + y * stride + crop->left;
        uint32_t* out = target + (y - crop->top) * width;
        for (int x = 0; x < width; x++) {
            uint32_t p = row[x];
            if (p == kSentinel) { out[x] = 0; continue; }
            if (c->key == kKeyNone) { out[x] = 0xFF000000u | (p & 0xFFFFFFu); continue; }
            int r = (int)((p >> 16) & 255u);
            int g = (int)((p >> 8) & 255u);
            int b = (int)(p & 255u);
            float a = key_alpha(c, r / 255.0f, g / 255.0f, b / 255.0f);
            int ia = (int)(a * 255.0f + 0.5f);
            if (ia <= 0) { out[x] = 0; continue; }
            out[x] = ((uint32_t)ia << 24)
                   | ((uint32_t)((r * ia + 127) / 255) << 16)
                   | ((uint32_t)((g * ia + 127) / 255) << 8)
                   | ((uint32_t)((b * ia + 127) / 255));
        }
    }
}

static bool place(const OverlayConfig* c, int screenW, int screenH, int width, int height, Placement* out) {
    if (screenW < 16 || screenH < 16 || width < 1 || height < 1) return false;
    float h = screenH * c->height / 100.0f;
    float w = h * width / height;
    if (w > (float)screenW) {
        w = (float)screenW;
        h = w * height / width;
    }
    out->width = (int)(w + 0.5f);
    out->height = (int)(h + 0.5f);
    out->left = (int)((screenW - out->width) * c->x / 100.0f + 0.5f);
    out->top = (int)((screenH - out->height) * c->y / 100.0f + 0.5f);
    return out->width > 0 && out->height > 0;
}

// Separable Catmull-Rom resampler (matches HLSR scripts/livesplit-overlay/resample.h).
struct RsTap { int start, count, offset; };

struct Resampler {
    std::vector<float> rows;
    std::vector<RsTap> taps;
    std::vector<float> weights;

    static float kernel(float x) {
        if (x < 0.0f) x = -x;
        if (x < 1.0f) return (1.5f * x - 2.5f) * x * x + 1.0f;
        if (x < 2.0f) return ((-0.5f * x + 2.5f) * x - 4.0f) * x + 2.0f;
        return 0.0f;
    }

    static float support(int src, int dst) {
        float ratio = (float)src / (float)dst;
        return ratio > 1.0f ? 2.0f * ratio : 2.0f;
    }

    static int per_tap(int src, int dst) {
        return (int)std::floor(support(src, dst) * 2.0f) + 2;
    }

    static int build_axis(int src, int dst, RsTap* axisTaps, float* axisWeights) {
        float ratio = (float)src / (float)dst;
        float sup = support(src, dst);
        float stretch = ratio > 1.0f ? 1.0f / ratio : 1.0f;
        int maxTaps = per_tap(src, dst);
        int used = 0;
        for (int i = 0; i < dst; i++) {
            float center = (i + 0.5f) * ratio - 0.5f;
            int first = (int)std::floor(center - sup) + 1;
            int last = (int)std::floor(center + sup);
            if (first < 0) first = 0;
            if (last > src - 1) last = src - 1;
            if (last - first + 1 > maxTaps) last = first + maxTaps - 1;
            float sum = 0.0f;
            float* w = axisWeights + used;
            for (int s = first; s <= last; s++) {
                float kw = kernel((s - center) * stretch);
                w[s - first] = kw;
                sum += kw;
            }
            if (sum == 0.0f) {
                first = (int)std::floor(center + 0.5f);
                if (first < 0) first = 0;
                if (first > src - 1) first = src - 1;
                last = first;
                w[0] = sum = 1.0f;
            }
            for (int s = 0; s <= last - first; s++) w[s] /= sum;
            axisTaps[i].start = first;
            axisTaps[i].count = last - first + 1;
            axisTaps[i].offset = used;
            used += last - first + 1;
        }
        return used;
    }

    static uint32_t pack(const float* p) {
        float a = clampf(p[3], 0.0f, 255.0f);
        uint32_t out = (uint32_t)(int)(a + 0.5f) << 24;
        for (int c = 0; c < 3; c++) {
            float v = clampf(p[c], 0.0f, a);
            out |= (uint32_t)(int)(v + 0.5f) << (c * 8);
        }
        return out;
    }

    bool run(const uint32_t* src, int srcW, int srcH, uint32_t* dst, int dstW, int dstH) {
        if (srcW < 1 || srcH < 1 || dstW < 1 || dstH < 1) return false;
        int wCount = dstW * per_tap(srcW, dstW) + dstH * per_tap(srcH, dstH);
        taps.resize((size_t)(dstW + dstH));
        weights.resize((size_t)wCount);
        rows.resize((size_t)dstW * (size_t)srcH * 4u);

        RsTap* xTaps = taps.data();
        RsTap* yTaps = taps.data() + dstW;
        float* xWeights = weights.data();
        float* yWeights = xWeights + build_axis(srcW, dstW, xTaps, xWeights);
        build_axis(srcH, dstH, yTaps, yWeights);

        for (int y = 0; y < srcH; y++) {
            const uint32_t* sRow = src + y * srcW;
            float* dRow = rows.data() + (size_t)y * (size_t)dstW * 4u;
            for (int x = 0; x < dstW; x++) {
                float sum[4] = { 0, 0, 0, 0 };
                const RsTap t = xTaps[x];
                const float* w = xWeights + t.offset;
                for (int k = 0; k < t.count; k++) {
                    uint32_t px = sRow[t.start + k];
                    float wk = w[k];
                    sum[0] += (float)(px & 255u) * wk;
                    sum[1] += (float)((px >> 8) & 255u) * wk;
                    sum[2] += (float)((px >> 16) & 255u) * wk;
                    sum[3] += (float)((px >> 24) & 255u) * wk;
                }
                dRow[x * 4 + 0] = sum[0];
                dRow[x * 4 + 1] = sum[1];
                dRow[x * 4 + 2] = sum[2];
                dRow[x * 4 + 3] = sum[3];
            }
        }
        for (int y = 0; y < dstH; y++) {
            uint32_t* dRow = dst + y * dstW;
            const RsTap t = yTaps[y];
            const float* w = yWeights + t.offset;
            for (int x = 0; x < dstW; x++) {
                float sum[4] = { 0, 0, 0, 0 };
                for (int k = 0; k < t.count; k++) {
                    const float* s = rows.data() + ((size_t)(t.start + k) * (size_t)dstW + (size_t)x) * 4u;
                    float wk = w[k];
                    sum[0] += s[0] * wk;
                    sum[1] += s[1] * wk;
                    sum[2] += s[2] * wk;
                    sum[3] += s[3] * wk;
                }
                dRow[x] = pack(sum);
            }
        }
        return true;
    }
};

struct SharedState {
    std::atomic<int> ready{0}; // 0=new, 1=starting, 2=running, 3=off

    // The worker: stopped and joined at exit (stop_worker, registered with atexit when it starts).
    // Detached, it outlived this object: its destructor freed `frame`, the worker swapped the freed
    // buffer in and wrote the next frame into it (SIGSEGV after "Quit", the launcher saw a crash).
    pthread_t worker{};
    bool workerRunning = false;
    bool stopping = false;
    pthread_mutex_t stopLock = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t stopCond = PTHREAD_COND_INITIALIZER;
    char overlayDir[1024]{};
    char framePath[1024]{};
    FILE* logFile = nullptr;

    std::mutex lock;
    OverlayConfig config;
    std::vector<uint32_t> frame;
    int frameWidth = 0;
    int frameHeight = 0;
    int sourceWidth = 0;
    int sourceHeight = 0;
    int32_t frameSeq = 0;
    uint64_t frameTickMs = 0;

    std::atomic<int> screenWidth{0};
    std::atomic<int> screenHeight{0};

    IDirect3DDevice9* d3dDevice = nullptr;
    IDirect3DTexture9* d3dTexture = nullptr;
    IDirect3DStateBlock9* d3dState = nullptr;
    int d3dTexW = 0;
    int d3dTexH = 0;
    bool d3dDynamic = false;
    int32_t d3dSeq = -1;
    int d3dFailed = 0;
    int d3dFrames = 0;
};

static SharedState g_s;

static void log_line(const char* fmt, ...) {
    if (!g_s.logFile) return;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm_now;
    localtime_r(&ts.tv_sec, &tm_now);
    fprintf(g_s.logFile, "%02d:%02d:%02d.%03d ",
            tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, (int)(ts.tv_nsec / 1000000L));
    va_list args;
    va_start(args, fmt);
    vfprintf(g_s.logFile, fmt, args);
    va_end(args);
    fputc('\n', g_s.logFile);
    fflush(g_s.logFile);
}

static bool pid_alive(uint32_t pid) {
    if (pid == 0) return false;
    char path[32];
    snprintf(path, sizeof(path), "/proc/%u", pid);
    return access(path, F_OK) == 0;
}

struct ShmView {
    int fd = -1;
    void* map = nullptr;
    size_t size = 0;

    void close_view() {
        if (map && map != MAP_FAILED) munmap(map, size);
        if (fd >= 0) close(fd);
        fd = -1;
        map = nullptr;
        size = 0;
    }

    bool open_view(const char* path) {
        if (map) return true;
        if (!path || !path[0]) return false;
        int f = open(path, O_RDWR);
        if (f < 0) return false;
        struct stat st;
        if (fstat(f, &st) != 0 || st.st_size < (off_t)(kNativeHeaderBytes + 16 * 16 * 4)) {
            close(f);
            return false;
        }
        size_t sz = (size_t)st.st_size;
        void* m = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, f, 0);
        if (m == MAP_FAILED) {
            close(f);
            return false;
        }
        fd = f;
        map = m;
        size = sz;
        return true;
    }

    bool read_frame(const char* path, std::vector<uint32_t>& outPixels, int& outW, int& outH,
                    uint64_t nowMono, uint64_t& lastOpenTry, uint64_t& lastFrameMono) {
        if (!map) {
            if (lastOpenTry != 0 && nowMono - lastOpenTry < 500) return false;
            lastOpenTry = nowMono;
            if (!open_view(path)) return false;
            lastFrameMono = nowMono;
        }
        auto* h = reinterpret_cast<NativeFrameHeader*>(map);
        if (__atomic_load_n(&h->magic, __ATOMIC_RELAXED) != kNativeMagic) {
            if (nowMono - lastFrameMono > 2000) close_view();
            return false;
        }
        uint64_t nowUnix = now_unix_ms();
        __atomic_store_n(&h->read_ms, nowUnix, __ATOMIC_RELEASE);

        for (int attempt = 0; attempt < 4; attempt++) {
            uint32_t before = __atomic_load_n(&h->seq, __ATOMIC_ACQUIRE);
            if (before & 1u) {
                usleep(1000);
                continue;
            }
            uint32_t w = h->width;
            uint32_t ht = h->height;
            uint32_t pid = h->pid;
            uint32_t fmt = h->format;
            uint64_t writeMs = h->write_ms;
            if (fmt != 0 || w < 16 || ht < 16 || w > (uint32_t)kMaxSide || ht > (uint32_t)kMaxSide) break;
            size_t bytes = (size_t)w * (size_t)ht * 4u;
            if (kNativeHeaderBytes + bytes > size) break;
            if (writeMs == 0 || (nowUnix > writeMs && nowUnix - writeMs > kStaleMs)) break;
            if (!pid_alive(pid)) break;

            outPixels.resize((size_t)w * (size_t)ht);
            memcpy(outPixels.data(), static_cast<const uint8_t*>(map) + kNativeHeaderBytes, bytes);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            uint32_t after = __atomic_load_n(&h->seq, __ATOMIC_ACQUIRE);
            uint32_t magic2 = __atomic_load_n(&h->magic, __ATOMIC_RELAXED);
            if (after == before && magic2 == kNativeMagic) {
                outW = (int)w;
                outH = (int)ht;
                lastFrameMono = nowMono;
                return true;
            }
        }
        if (nowMono - lastFrameMono > 2000) close_view();
        return false;
    }
};

static void reload_config(struct timespec& lastMtime) {
    char path[1100];
    snprintf(path, sizeof(path), "%s/overlay.ini", g_s.overlayDir);
    struct stat st;
    if (stat(path, &st) != 0) return;
    if (st.st_mtim.tv_sec == lastMtime.tv_sec && st.st_mtim.tv_nsec == lastMtime.tv_nsec) return;

    FILE* f = fopen(path, "rb");
    if (!f) return;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf), f);
    fclose(f);

    OverlayConfig cfg;
    config_parse(&cfg, buf, (int)n);
    lastMtime = st.st_mtim;
    {
        std::lock_guard<std::mutex> guard(g_s.lock);
        g_s.config = cfg;
    }
    log_line("settings: %s, height %d%%, pos %d/%d, key %d",
             cfg.enabled ? "enabled" : "disabled", (int)cfg.height, (int)cfg.x, (int)cfg.y, cfg.key);
}

// Sleeps up to `ms`; false once the worker must stop.
static bool worker_wait(int ms) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += ms / 1000;
    until.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&g_s.stopLock);
    while (!g_s.stopping) {
        if (pthread_cond_timedwait(&g_s.stopCond, &g_s.stopLock, &until) != 0) break;
    }
    bool go = !g_s.stopping;
    pthread_mutex_unlock(&g_s.stopLock);
    return go;
}

static void* worker_main(void*) {
    ShmView shm;
    std::vector<uint32_t> raw;
    std::vector<uint32_t> keyed;
    std::vector<uint32_t> scaled;
    Resampler resampler;
    struct timespec lastMtime{0, 0};
    uint64_t lastConfig = 0;
    uint64_t lastOpenTry = 0;
    uint64_t lastFrameMono = 0;
    bool hadFrames = false;

    for (;;) {
        pthread_mutex_lock(&g_s.stopLock);
        bool stop = g_s.stopping;
        pthread_mutex_unlock(&g_s.stopLock);
        if (stop) break;
        uint64_t now = now_mono_ms();
        if (!lastConfig || now - lastConfig >= 500) {
            lastConfig = now;
            reload_config(lastMtime);
        }

        OverlayConfig cfg;
        {
            std::lock_guard<std::mutex> guard(g_s.lock);
            cfg = g_s.config;
        }
        if (!cfg.enabled) {
            if (!worker_wait(250)) break;
            continue;
        }

        int srcW = 0, srcH = 0;
        bool ok = shm.read_frame(g_s.framePath, raw, srcW, srcH, now, lastOpenTry, lastFrameMono);
        if (ok != hadFrames) {
            hadFrames = ok;
            log_line(ok ? "LiveSplitLinux: frames active (%dx%d)" : "LiveSplitLinux: no frames", srcW, srcH);
        }

        if (ok) {
            CropRect crop;
            compute_crop(&cfg, srcW, srcH, &crop);
            int w = crop.right - crop.left;
            int h = crop.bottom - crop.top;
            keyed.resize((size_t)w * (size_t)h);
            key_pixels(&cfg, raw.data(), srcW, &crop, keyed.data());

            std::vector<uint32_t>* outBuf = &keyed;
            int outW = w, outH = h;
            int sw = g_s.screenWidth.load(std::memory_order_relaxed);
            int sh = g_s.screenHeight.load(std::memory_order_relaxed);
            Placement at;
            if (place(&cfg, sw, sh, w, h, &at) && (at.width != w || at.height != h)
                && at.width <= kMaxSide && at.height <= kMaxSide) {
                scaled.resize((size_t)at.width * (size_t)at.height);
                if (resampler.run(keyed.data(), w, h, scaled.data(), at.width, at.height)) {
                    outBuf = &scaled;
                    outW = at.width;
                    outH = at.height;
                }
            }

            {
                std::lock_guard<std::mutex> guard(g_s.lock);
                g_s.frame.swap(*outBuf);
                g_s.frameWidth = outW;
                g_s.frameHeight = outH;
                g_s.sourceWidth = w;
                g_s.sourceHeight = h;
                g_s.frameSeq++;
                g_s.frameTickMs = now_mono_ms();
            }
        }
        if (!worker_wait(33)) break;
    }
    shm.close_view();
    return nullptr;
}

// atexit: runs before the static destructors of this library (registered after g_s was built) and
// before the libraries' own teardown (_dl_fini), so the worker never sees them.
static void stop_worker() {
    pthread_mutex_lock(&g_s.stopLock);
    g_s.stopping = true;
    pthread_cond_broadcast(&g_s.stopCond);
    pthread_mutex_unlock(&g_s.stopLock);
    if (g_s.workerRunning) {
        pthread_join(g_s.worker, nullptr);
        g_s.workerRunning = false;
    }
    g_s.ready.store(3, std::memory_order_release);
}

static void ensure_started() {
    int expected = 0;
    if (!g_s.ready.compare_exchange_strong(expected, 1, std::memory_order_acq_rel)) {
        return;
    }
    const char* dir = getenv("HLSR_LIVESPLIT_OVERLAY_DIR");
    if (!dir || !dir[0] || strlen(dir) >= sizeof(g_s.overlayDir) - 32) {
        g_s.ready.store(3, std::memory_order_release);
        return;
    }
    strncpy(g_s.overlayDir, dir, sizeof(g_s.overlayDir) - 1);
    size_t len = strlen(g_s.overlayDir);
    while (len > 1 && g_s.overlayDir[len - 1] == '/') g_s.overlayDir[--len] = '\0';

    const char* frameEnv = getenv("HLSR_LIVESPLIT_NATIVE_FRAME");
    if (frameEnv && frameEnv[0] && strlen(frameEnv) < sizeof(g_s.framePath)) {
        strncpy(g_s.framePath, frameEnv, sizeof(g_s.framePath) - 1);
    } else {
        snprintf(g_s.framePath, sizeof(g_s.framePath), "/dev/shm/hlsr-livesplit-frame-%u", (unsigned)geteuid());
    }

    char logPath[1100];
    snprintf(logPath, sizeof(logPath), "%s/overlay.log", g_s.overlayDir);
    g_s.logFile = fopen(logPath, "w");
    log_line("togl_dxvk native livesplit overlay started (pid %u, frame %s)", (unsigned)getpid(), g_s.framePath);

    if (pthread_create(&g_s.worker, nullptr, worker_main, nullptr) != 0) {
        log_line("worker thread not started");
        g_s.ready.store(3, std::memory_order_release);
        return;
    }
    g_s.workerRunning = true;
    atexit(stop_worker);
    g_s.ready.store(2, std::memory_order_release);
}

static void d3d_release() {
    if (g_s.d3dTexture) {
        g_s.d3dTexture->Release();
        g_s.d3dTexture = nullptr;
    }
    if (g_s.d3dState) {
        g_s.d3dState->Release();
        g_s.d3dState = nullptr;
    }
    g_s.d3dTexW = 0;
    g_s.d3dTexH = 0;
    g_s.d3dSeq = -1;
}

static bool frame_state(OverlayConfig* cfg, int* w, int* h, int* srcW, int* srcH, int32_t* seq) {
    if (g_s.ready.load(std::memory_order_acquire) != 2) return false;
    uint64_t now = now_mono_ms();
    std::lock_guard<std::mutex> guard(g_s.lock);
    *cfg = g_s.config;
    *w = g_s.frameWidth;
    *h = g_s.frameHeight;
    *srcW = g_s.sourceWidth;
    *srcH = g_s.sourceHeight;
    *seq = g_s.frameSeq;
    bool fresh = !g_s.frame.empty() && g_s.frameTickMs > 0 && (now - g_s.frameTickMs < kStaleMs);
    return cfg->enabled && fresh && cfg->opacity > 0.0f;
}

static bool d3d_upload(IDirect3DDevice9* dev, int width, int height, int32_t seq) {
    if (g_s.d3dTexture && (g_s.d3dTexW != width || g_s.d3dTexH != height)) {
        g_s.d3dTexture->Release();
        g_s.d3dTexture = nullptr;
    }
    if (!g_s.d3dTexture) {
        g_s.d3dDynamic = true;
        HRESULT hr = dev->CreateTexture(width, height, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_s.d3dTexture, nullptr);
        if (FAILED(hr)) {
            g_s.d3dDynamic = false;
            hr = dev->CreateTexture(width, height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_s.d3dTexture, nullptr);
        }
        if (FAILED(hr) || !g_s.d3dTexture) {
            g_s.d3dTexture = nullptr;
            if (!g_s.d3dFailed++) log_line("d3d9: CreateTexture %dx%d failed (0x%08x)", width, height, (unsigned)hr);
            return false;
        }
        g_s.d3dTexW = width;
        g_s.d3dTexH = height;
        g_s.d3dSeq = -1;
    }
    if (g_s.d3dSeq == seq) return true;

    D3DLOCKED_RECT locked{};
    if (FAILED(g_s.d3dTexture->LockRect(0, &locked, nullptr, g_s.d3dDynamic ? D3DLOCK_DISCARD : 0))) {
        return false;
    }
    bool copied = false;
    {
        std::lock_guard<std::mutex> guard(g_s.lock);
        if (g_s.frameWidth == width && g_s.frameHeight == height && g_s.frame.size() >= (size_t)width * (size_t)height) {
            for (int y = 0; y < height; y++) {
                memcpy(static_cast<uint8_t*>(locked.pBits) + y * locked.Pitch,
                       g_s.frame.data() + (size_t)y * (size_t)width,
                       (size_t)width * 4u);
            }
            g_s.d3dSeq = g_s.frameSeq;
            copied = true;
        }
    }
    g_s.d3dTexture->UnlockRect(0);
    if (!copied) g_s.d3dSeq = -1;
    return copied;
}

} // namespace

#ifdef LIVESPLIT_OVERLAY_TESTS
// Tests: the worker without a device (OnPresent starts it on the first frame).
bool StartForTests() {
    ensure_started();
    return g_s.ready.load(std::memory_order_acquire) == 2;
}
#endif

void OnBeforeReset(IDirect3DDevice9* device) {
    if (device && device == g_s.d3dDevice) {
        d3d_release();
    }
}

void OnPresent(IDirect3DDevice9* device) {
    if (!device) return;
    int state = g_s.ready.load(std::memory_order_acquire);
    if (state == 3) return;
    if (state == 0) {
        ensure_started();
        if (g_s.ready.load(std::memory_order_acquire) != 2) return;
    } else if (state != 2) {
        return;
    }

    if (device != g_s.d3dDevice) {
        d3d_release();
        g_s.d3dDevice = device;
    }

    OverlayConfig cfg;
    int width = 0, height = 0, srcW = 0, srcH = 0;
    int32_t seq = 0;
    if (!frame_state(&cfg, &width, &height, &srcW, &srcH, &seq)) return;

    IDirect3DSurface9* backBuffer = nullptr;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)) || !backBuffer) return;

    D3DSURFACE_DESC desc{};
    Placement at{};
    if (FAILED(backBuffer->GetDesc(&desc))
        || !place(&cfg, (int)desc.Width, (int)desc.Height, srcW, srcH, &at)
        || !d3d_upload(device, width, height, seq)) {
        backBuffer->Release();
        return;
    }

    if (!g_s.d3dState && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_s.d3dState))) {
        g_s.d3dState = nullptr;
        if (!g_s.d3dFailed++) log_line("d3d9: CreateStateBlock failed");
        backBuffer->Release();
        return;
    }

    g_s.d3dState->Capture();
    IDirect3DSurface9* prevTarget = nullptr;
    device->GetRenderTarget(0, &prevTarget);
    device->SetRenderTarget(0, backBuffer);

    g_s.screenWidth.store((int)desc.Width, std::memory_order_relaxed);
    g_s.screenHeight.store((int)desc.Height, std::memory_order_relaxed);

    DWORD filter = (width == at.width && height == at.height) ? D3DTEXF_POINT : D3DTEXF_LINEAR;
    if (SUCCEEDED(device->BeginScene())) {
        DWORD opacity = (DWORD)(int)(cfg.opacity * 2.55f + 0.5f);
        device->SetVertexShader(nullptr);
        device->SetPixelShader(nullptr);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        device->SetTexture(0, g_s.d3dTexture);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_TEXTUREFACTOR, D3DCOLOR_ARGB(opacity, opacity, opacity, opacity));
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_TFACTOR);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_TFACTOR);
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, filter);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, filter);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

        float l = (float)at.left - 0.5f;
        float t = (float)at.top - 0.5f;
        float r = l + (float)at.width;
        float b = t + (float)at.height;
        Vertex quad[4] = {
            { l, t, 0.0f, 1.0f, 0.0f, 0.0f },
            { r, t, 0.0f, 1.0f, 1.0f, 0.0f },
            { l, b, 0.0f, 1.0f, 0.0f, 1.0f },
            { r, b, 0.0f, 1.0f, 1.0f, 1.0f },
        };
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex));
        device->EndScene();
        if (++g_s.d3dFrames == 1) {
            log_line("d3d9: first overlay frame drawn (%ux%u)", desc.Width, desc.Height);
        }
    }

    if (prevTarget) {
        device->SetRenderTarget(0, prevTarget);
        prevTarget->Release();
    }
    g_s.d3dState->Apply();
    backBuffer->Release();
}

} // namespace dxvk_livesplit_overlay
