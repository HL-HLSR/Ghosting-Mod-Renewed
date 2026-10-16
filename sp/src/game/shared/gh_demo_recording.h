#pragma once

#include "gh_input_validation.h"

// Private, local recorder interface. Playback separately accepts validated local
// filenames, never arbitrary external paths. Both game DLLs must match.
#define GH_DEMO_INTERFACE "GHDemoRecorder003"
// A full-game run with save/load abuse records one segment per load.
#define GH_DEMO_MAX_FILES 4096
#define GH_DEMO_MAX_EVENTS 8192

enum GhDemoEventKind { GH_DEMO_STARTED = 1, GH_DEMO_CLOSED = 2, GH_DEMO_ERROR = 3 };
struct GhDemoEvent {
    int kind;
    char file[160];
    char map[32];
    char detail[160];
    float runTime;      // run clock when it happened (not when it was drained)
    unsigned hostTick;  // engine host_tickcount at that moment
    int demoTicks;      // GH_DEMO_CLOSED: recorded ticks of the segment
};

// Server-owned clock and identity, read by the client recorder when it stamps
// events and writes SEGMENT_BEGIN records. Function pointers stay valid while
// server.dll is loaded; the server clears them in its shutdown.
struct GhDemoClock {
    float (*runTime)();      // seconds since run start (ghost/run clock)
    float (*timer)();        // official HUD timer seconds
    unsigned (*hostTick)();  // engine host_tickcount
};

namespace GhDemo {
inline bool SafeStem(const char* name) { return GhInput::SafeIdentifier(name, 64); }
inline bool SafeFile(const char* name) {
    if (!name || strncmp(name, "demos/", 6)) return false;
    const char* leaf = name + 6;
    const size_t length = strlen(leaf);
    return length > 4 && length < 150 && GhInput::SafeIdentifier(leaf, 149) &&
        strcmp(leaf + length - 4, ".dem") == 0;
}
inline bool NativeFooter(const unsigned char* tail, int bytes, const unsigned char* tick, int protocol) {
    if (!tail || !tick || (protocol != 3 && protocol != 4)) return false;
    const int full = protocol == 3 ? 5 : 6;
    // The installed SDK 2013 engine drops the final byte when closing its
    // CUtlStreamBuffer. Accept that native variant only with matching tick bytes.
    for (int length = full; length >= full - 1; --length) {
        if (bytes < length) continue;
        const unsigned char* stop = tail + bytes - length;
        const int tickBytes = protocol == 3 ? length - 1 : 4;
        if (stop[0] == 7 && !memcmp(stop + 1, tick, tickBytes)) return true;
    }
    return false;
}
// Segment n of a session (1-based). The engine lower-cases recorded names, so
// stems are lower case too and manifests match the files exactly.
inline void SegmentName(const char* stem, int segment, char* out, size_t size) {
    Q_snprintf(out, size, "demos/%s_seg%03d", stem, segment);
}
}

class IGhDemoRecorder {
public:
    virtual bool Begin(const char* stem) = 0;
    // Closes the native file before a successful return. Graceful ends first
    // deliver queued runtime data (bounded); immediate ends stop right away.
    virtual bool End(bool immediate) = 0;
    virtual void Update() = 0;
    virtual bool ReadEvent(GhDemoEvent* event) = 0;
    virtual bool ScheduleMain(void (*callback)(float), float value) = 0;
    virtual void ReportFinished() = 0;
    // v3
    virtual void SetClock(const GhDemoClock* clock) = 0;
    virtual void SetIdentity(const char* buildId, const char* clientSha, const char* serverSha) = 0;
    // Queue a GHRD record (GhRd::RecordType + body). Sealed when delivered.
    virtual bool Emit(unsigned type, const unsigned char* body, int length) = 0;
    virtual bool Active() = 0;
    virtual int SegmentCount() = 0;
    // GHRD chain summary for the report: run id, sealed records, last MAC.
    virtual void GetChain(unsigned char runId[16], unsigned* records, unsigned char lastMac[16]) = 0;
};
