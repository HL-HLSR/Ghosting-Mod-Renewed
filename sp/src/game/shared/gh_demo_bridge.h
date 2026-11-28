#ifndef SGT_GH_DEMO_BRIDGE_H
#define SGT_GH_DEMO_BRIDGE_H
#include <stdint.h>
#include <stddef.h>
#ifndef SGT_CALL
# ifdef _WIN32
#  define SGT_CALL __cdecl
# else
#  define SGT_CALL
# endif
#endif
#define SGT_DEMO_ABI 1u
/* Begin accepts explicit demos/<safe session folder>; no ABI size change. */
#define SGT_DEMO_CAP_SESSION_FOLDER 1u
/* Separate from GHDemoRecorder003: that twelve-slot C++ vtable stays in client.dll. */
enum SGT_DemoResult { SGT_DEMO_OK=0, SGT_DEMO_PENDING=1, SGT_DEMO_EMPTY=2,
    SGT_DEMO_VERSION=-1, SGT_DEMO_ARGUMENT=-2, SGT_DEMO_THREAD=-3,
    SGT_DEMO_UNAVAILABLE=-6, SGT_DEMO_BUSY=-8 };
enum SGT_DemoNotice { SGT_DEMO_HUD_RESET=1, SGT_DEMO_LEVEL_SHUTDOWN=2, SGT_DEMO_DELIVERED=3 };
enum SGT_DemoNativeOperation { SGT_DEMO_RECORD=1, SGT_DEMO_STOP=2 };
enum SGT_DemoEventKind { SGT_DEMO_STARTED=1, SGT_DEMO_CLOSED=2, SGT_DEMO_ERROR=3 };
typedef struct SGT_DemoSnapshot {
    uint32_t size, recording, playing, in_game, clock_valid;
    float run_time, timer;
    uint32_t host_tick;
    int32_t demo_tick;
    uint32_t clock_epoch;
    double monotonic_time;
    uint64_t utc_milliseconds;
    char map[64];
} SGT_DemoSnapshot;
typedef struct SGT_DemoEvent {
    int32_t kind;
    char file[160], map[32], detail[160];
    float run_time;
    uint32_t host_tick;
    int32_t demo_ticks;
} SGT_DemoEvent;
typedef struct SGT_DemoStatus {
    uint32_t size, active, report_pending, file_open, requested, segments;
} SGT_DemoStatus;
typedef struct SGT_DemoChain { unsigned char run_id[16]; uint32_t records; unsigned char last_mac[16]; } SGT_DemoChain;
/* All pointers call-scoped. Callback storage is copied; user lives until the
 * detached callback returns. No native/SDK objects or allocators cross here.
 * Snapshot/cvar/dispatch/queue run on client's main thread. Now/IsMain are safe
 * from any thread. Native dispatch MUST be synchronous; return UNAVAILABLE
 * rather than queue a stop capable of killing a later segment. */
typedef struct SGT_DemoHost {
    uint32_t size, version, pointer_bytes, reserved;
    void* user;
    uint32_t (SGT_CALL *IsMain)(void*);
    double (SGT_CALL *Now)(void*);
    int32_t (SGT_CALL *Snapshot)(void*, SGT_DemoSnapshot*);
    int32_t (SGT_CALL *FileExists)(void*, const char*);
    int32_t (SGT_CALL *Dispatch)(void*, uint32_t, const char*);
    void (SGT_CALL *QueueRecorded)(void*, const char*);
    int32_t (SGT_CALL *ReadCvar)(void*, const char*, char*, uint32_t);
    void (SGT_CALL *RandomBytes)(void*, unsigned char*, uint32_t);
    void (SGT_CALL *BeforeSegment)(void*);
    void (SGT_CALL *Detached)(void*);
} SGT_DemoHost;
typedef struct SGT_DemoAPI {
    uint32_t size, version, pointer_bytes, capabilities; /* SGT_DEMO_CAP_* bitmask */
    int32_t (SGT_CALL *Attach)(const SGT_DemoHost*, void**);
    int32_t (SGT_CALL *Detach)(void*);
    int32_t (SGT_CALL *Begin)(void*, const char*);
    int32_t (SGT_CALL *End)(void*, uint32_t);
    void (SGT_CALL *Pump)(void*, uint32_t);
    void (SGT_CALL *Notify)(void*, uint32_t, const char*);
    uint32_t (SGT_CALL *AllowRecord)(void*);
    int32_t (SGT_CALL *ReadEvent)(void*, SGT_DemoEvent*);
    void (SGT_CALL *ReportFinished)(void*);
    void (SGT_CALL *SetIdentity)(void*, const char*, const char*, const char*);
    int32_t (SGT_CALL *Emit)(void*, uint32_t, const unsigned char*, uint32_t);
    int32_t (SGT_CALL *Status)(void*, SGT_DemoStatus*);
    int32_t (SGT_CALL *Chain)(void*, SGT_DemoChain*);
    /* Client DLL teardown only: best-effort immediate close, revoke host even
     * if report cannot finish. PENDING honestly reports abandoned evidence.
     * Ordinary plugin/feature unload must use BUSY-preserving Detach instead. */
    int32_t (SGT_CALL *ShutdownHost)(void*);
} SGT_DemoAPI;
typedef int32_t (SGT_CALL *SGT_GetDemoApiFn)(uint32_t, uint32_t, SGT_DemoAPI*);
#ifdef __cplusplus
extern "C" {
#endif
int32_t SGT_CALL SGT_GetDemoApi(uint32_t, uint32_t, SGT_DemoAPI*);
/* Internal plugin lifecycle: no second recorder pump. Shutdown is idempotent.
 * BUSY: provider stays resident and existing client pump can finish the report. */
int32_t SGT_CALL SGT_DemoSetProviderReady(uint32_t);
int32_t SGT_CALL SGT_DemoCanUnload(void);
int32_t SGT_CALL SGT_DemoShutdownProvider(void);
#ifdef __cplusplus
}
static_assert(sizeof(SGT_DemoEvent)==368, "demo event POD layout");
#ifdef __GNUC__
static_assert(__builtin_offsetof(SGT_DemoEvent,run_time)==356, "demo timestamp layout");
#else
static_assert(offsetof(SGT_DemoEvent,run_time)==356, "demo timestamp layout");
#endif
#endif
#endif
