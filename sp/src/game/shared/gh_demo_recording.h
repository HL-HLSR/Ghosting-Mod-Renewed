#pragma once

#include "gh_input_validation.h"
#include "gh_demo_paths.h"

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
inline bool SafeStem(const char* name) { return GhDemoPath::SafeStem(name); }
inline bool SafeFile(const char* name) { return GhDemoPath::SafeFile(name); }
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
    GhDemoPath::SegmentName(stem, (unsigned)segment, out, size);
}
}

// Why the client's last IGhDemoRecorder::Begin failed. A separate, separately
// versioned interface: GHDemoRecorder003 keeps its twelve slots, and an older
// client.dll simply does not expose this one (the server then says so from its
// own module check: GH_DEMO_BEGIN_UNKNOWN).
#define GH_DEMO_BEGIN_STATUS_INTERFACE "GHDemoBeginStatus001"
enum GhDemoBeginResult {
    GH_DEMO_BEGIN_UNKNOWN = -1,     // no status available
    GH_DEMO_BEGIN_OK = 0,
    GH_DEMO_BEGIN_NO_PROVIDER = 1,  // sourceghostingtool.dll is not loaded
    GH_DEMO_BEGIN_OLD_PROVIDER = 2, // loaded, without the demo API this client needs
    GH_DEMO_BEGIN_NOT_READY = 3,    // matching API, but it did not attach this client
    GH_DEMO_BEGIN_BUSY = 4,         // a session, recording, playback or report is still active
    GH_DEMO_BEGIN_REFUSED = 5       // any other refusal of the session by the provider
};
class IGhDemoBeginStatus {
public:
    virtual int LastBeginResult() = 0;
    // False when the engine's cmd_source was not located: native record and stop
    // then go through the command buffer (gh_demo_commands.h), as before the add-on.
    virtual bool SynchronousNativeCommands() = 0;
};
// The text of a failed Begin, printed on the server console (never written into
// the run). providerSha: the loaded sourceghostingtool.dll's SHA-256 (64 hex), ""
// when it is loaded but could not be hashed, NULL when it is not loaded. No CRT
// printf: Source's platform.h bans it in game code.
inline void GhDemoBeginFailureText(int result, const char* providerSha, char* out, size_t capacity) {
    if (!out || !capacity) return;
    out[0] = 0;
    size_t n = 0;
    struct Append { static void Text(char* o, size_t c, size_t& at, const char* t) { while (*t && at + 1 < c) o[at++] = *t++; o[at] = 0; } };
    if (result == GH_DEMO_BEGIN_BUSY) { Append::Text(out, capacity, n, "Another demo recording, playback or report is still active"); return; }
    Append::Text(out, capacity, n, "Demo provider unavailable or too old (Source Ghosting Tool ");
    if (result == GH_DEMO_BEGIN_NO_PROVIDER || !providerSha) Append::Text(out, capacity, n, "not loaded");
    else {
        Append::Text(out, capacity, n, "sha256 ");
        Append::Text(out, capacity, n, providerSha[0] ? providerSha : "unknown");
        if (result == GH_DEMO_BEGIN_OLD_PROVIDER) Append::Text(out, capacity, n, ", no matching demo API");
        else if (result == GH_DEMO_BEGIN_NOT_READY) Append::Text(out, capacity, n, ", not attached");
        else if (result == GH_DEMO_BEGIN_REFUSED) Append::Text(out, capacity, n, ", session refused");
    }
    Append::Text(out, capacity, n, ")");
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
