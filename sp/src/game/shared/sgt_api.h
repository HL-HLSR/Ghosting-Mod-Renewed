#ifndef SOURCEGHOSTINGTOOL_API_H
#define SOURCEGHOSTINGTOOL_API_H

/* C ABI v1. No SDK allocation, C++ object ownership or exceptions cross this ABI.
 * All calls, including detach, run on plugin Load's owner_thread_id. Borrowed
 * SDK interfaces/proxies/callbacks live until UnregisterHost returns. The plugin
 * copies registrations; callbacks receive only caller-owned, call-scoped data.
 * Host modules must unregister BEFORE disconnecting ICvar or unloading code.
 * Query via SGT_GetAPI(1), or CreateInterface("SourceGhostingTool001").
 */
#include <stdint.h>
#if defined(_WIN32)
# define SGT_CALL __cdecl
#else
# define SGT_CALL
#endif
#define SGT_API_VERSION 1u
#define SGT_API_INTERFACE "SourceGhostingTool001"
#define SGT_HOST_BRIDGE_INTERFACE "GHOptimizeModBridge001"
#define SGT_SOUNDSCAPE_FILES 64u
#define SGT_SOUNDSCAPE_MAP 128u

#ifdef __cplusplus
extern "C" {
#endif

enum SGT_Result { SGT_OK = 0, SGT_ERROR_VERSION = -1, SGT_ERROR_ARGUMENT = -2,
    SGT_ERROR_THREAD = -3, SGT_ERROR_STATE = -4, SGT_ERROR_OWNERSHIP = -5,
    SGT_ERROR_UNAVAILABLE = -6, SGT_ERROR_CONFLICT = -7 };
enum SGT_HostRole { SGT_HOST_CLIENT = 1, SGT_HOST_SERVER = 2 };
enum SGT_Setting { SGT_SETTING_LOAD = 0, SGT_SETTING_MATERIALS, SGT_SETTING_RECONNECT,
    SGT_SETTING_SOUNDSCAPES, SGT_SETTING_CL_SOUNDSCAPES, SGT_SETTING_AMBIENT,
    SGT_SETTING_DRAW, SGT_SETTING_LIGHTMAPS, SGT_SETTING_RESTORE_MEMORY,
    SGT_SETTING_PROFILE, SGT_SETTING_SHADER_RESET, SGT_SETTING_COUNT };
enum SGT_HostFlags { SGT_HOST_INLINE_OWNERS_DISABLED = 1u << 0 };
enum SGT_Capabilities { SGT_CAP_SOUNDSCAPE_ADAPTER = 1u << 0,
    SGT_CAP_DEMO_ADAPTER = 1u << 1, SGT_CAP_RESTORE_MEMORY_ADAPTER = 1u << 2,
    SGT_CAP_PROFILE_ADAPTER = 1u << 3 };
enum SGT_HostPhase { SGT_PHASE_LEVEL_INIT = 1, SGT_PHASE_LEVEL_SHUTDOWN,
    SGT_PHASE_SOUNDSCAPE_FLUSH, SGT_PHASE_PRE_EVIDENCE, SGT_PHASE_RECORD_START,
    SGT_PHASE_RECORD_STOP, SGT_PHASE_SEGMENT_BEGIN, SGT_PHASE_MATERIAL_GENERATION,
    SGT_PHASE_CLIENT_FRAME_START, SGT_PHASE_CLIENT_COMMAND };
// Optional synchronous borrowed context: SERVER LEVEL_INIT -> const bool*
// (actual background argument); CLIENT_COMMAND -> const CCommand*. Never retain.
enum SGT_FeatureFlags { SGT_FEATURE_AVAILABLE = 1u << 0, SGT_FEATURE_APPLIED = 1u << 1,
    SGT_FEATURE_OWNED = 1u << 2, SGT_FEATURE_FOREIGN = 1u << 3,
    SGT_FEATURE_CONFLICT = 1u << 4, SGT_FEATURE_PAUSED = 1u << 5 };

typedef struct SGT_FeatureState {
    uint32_t size, version, setting, flags, requested, generation;
    float effective_value;
    char requested_value[128];
    char reason[256];
} SGT_FeatureState;

/* Opaque real ConVar pointers, never reparented or unregistered by the plugin.
 * requested is required for provided entries. applied is optional (materials
 * uses _gh_fast_load_materials_applied). Canonical wrappers stay unarchived;
 * legacy objects retain their names/defaults/archive/wire identity.
 */
typedef struct SGT_LegacyProxy { uint32_t size, setting; void* requested; void* applied; } SGT_LegacyProxy;
typedef struct SGT_HostEvent {
    uint32_t size, version, role, phase;
    const char* map_name;
    int32_t dedicated, max_clients;
    uint32_t generation;
    void* context; /* optional recorder/profile context; borrowed for this call */
} SGT_HostEvent;

/* Host computes keys with its existing filesystem/parser and retains typed
 * parsed objects. Plugin remembers POD identities only. Unknown/unreadable
 * inputs set valid=0. Missing files use size=-1, crc32=0. */
typedef struct SGT_SoundscapeFile { int32_t size; uint32_t crc32; } SGT_SoundscapeFile;
typedef struct SGT_SoundscapeKey {
    uint32_t size, version, valid, file_count;
    char map_name[SGT_SOUNDSCAPE_MAP];
    SGT_SoundscapeFile files[SGT_SOUNDSCAPE_FILES];
} SGT_SoundscapeKey;

typedef struct SGT_HostCallbacks {
    uint32_t size, version;
    /* Publish authoritative state before mod evidence snapshots. May be NULL. */
    void (SGT_CALL *OnFeatureState)(void* user, const SGT_FeatureState* state);
    /* Clear all cached provider pointers synchronously on detach. */
    void (SGT_CALL *OnProviderDetached)(void* user);
    /* Optional real adapters; capability bits require non-NULL callbacks. The
     * callback returns SGT_ERROR_UNAVAILABLE when it cannot service a request. */
    /* enabled is boolean except PROFILE, where it is the requested integer
     * level (legacy gh_load_profile 2 must preserve clean-profile mode). */
    int32_t (SGT_CALL *OnFeatureRequest)(void* user, uint32_t setting, uint32_t enabled);
    int32_t (SGT_CALL *OnDemoEvent)(void* user, const SGT_HostEvent* event, void* recorder);
} SGT_HostCallbacks;

typedef struct SGT_HostRegistration {
    uint32_t size, version, role, flags, capabilities, owner_thread_id;
    void* cvar; void* filesystem; void* engine_client; void* engine_server; void* material_system;
    void* user;
    const SGT_LegacyProxy* proxies;
    uint32_t proxy_count;
    SGT_HostCallbacks callbacks;
    void* demo_recorder; /* unused since the recorder moved into client.dll; kept for the ABI layout */
} SGT_HostRegistration;

typedef struct SGT_API {
    uint32_t size, version;
    uint32_t (SGT_CALL *GetOwnerThreadId)(void);
    int32_t (SGT_CALL *RegisterHost)(const SGT_HostRegistration* host);
    int32_t (SGT_CALL *UnregisterHost)(uint32_t role, void* user);
    int32_t (SGT_CALL *GetFeature)(uint32_t setting, SGT_FeatureState* state);
    /* Called by existing local proxy callback; no old patch/policy callback
     * may also run. Mirror callbacks reenter harmlessly. Raw strings preserved. */
    int32_t (SGT_CALL *LegacyChanged)(uint32_t role, uint32_t setting);
    int32_t (SGT_CALL *HostEvent)(const SGT_HostEvent* event);
    /* Keep returns 1=retain, 0=parse, negative=error/unavailable (also parse).
     * Remember/Forget return SGT_OK only on success. */
    int32_t (SGT_CALL *SoundscapeKeep)(uint32_t role, const SGT_SoundscapeKey* key);
    int32_t (SGT_CALL *SoundscapeRemember)(uint32_t role, const SGT_SoundscapeKey* key);
    int32_t (SGT_CALL *SoundscapeForget)(uint32_t role);
    /* Refresh observes bytes/readback and mirrors applied state; never retries
     * a desired patch. Main-thread explicit requests use canonical ConVars. */
    int32_t (SGT_CALL *Refresh)(void);
} SGT_API;

/* The mod CreateInterface returns this POD for GHOptimizeModBridge001.
 * AttachProvider synchronously registers its available role(s) via the API.
 * Before it returns SGT_OK, ALL old inline owners must be disabled. Plugin
 * requires a server registration and exact FindVar proxy identities. Failure
 * unwinds every registration and never applies any patch. DetachProvider is
 * called while host code and interfaces are still valid, before restoration.
 * It prevents NEW requests but must keep proxy pointers valid until plugin
 * restoration / OnProviderDetached completes. */
typedef struct SGT_HostBridge {
    uint32_t size, version;
    int32_t (SGT_CALL *AttachProvider)(const SGT_API* api);
    void (SGT_CALL *DetachProvider)(const SGT_API* api);
} SGT_HostBridge;

/* Only discovery is valid before plugin_load. No engine initialization in
 * DllMain or on injection thread. After unload/rejected Load, restart required. */
typedef const SGT_API* (SGT_CALL *SGT_GetAPIFn)(uint32_t version);

#ifdef __cplusplus
}
#endif
#endif
