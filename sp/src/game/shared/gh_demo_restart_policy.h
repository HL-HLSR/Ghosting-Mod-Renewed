#ifndef GH_DEMO_RESTART_POLICY_H
#define GH_DEMO_RESTART_POLICY_H
#include <stddef.h>
#include <string.h>

// When a level load begins a new attempt of a recorded run. The run and the
// timer must never change because demos are recorded, so this is narrow on
// purpose: only a session started by gh_demo_start, only the `load` command
// naming the session's configured start save (gh_demo_save), and only when
// that save is known to land on the run's first map. A quickload, an autosave,
// a death `reload` (even of the start save) and a changelevel back onto the
// first map all continue the run. d1_trainstation_01 is never restarted here:
// its logic_start_train relay already re-arms the run (GhostEngine::ArmRun).
//
// The decision is taken at the `load` command, before the engine runs it,
// because that is the last moment the run's native segment is open: the
// client stops it at its LevelShutdown, which comes before PreSaveGameLoaded
// and LevelInit. The run ends on the next server frame and its last records
// (RUN_END) land in that segment; the held load runs once the run file is
// closed, and the new attempt starts at sign-on on the first map. Which map a
// save lands on is learned from the engine's own loads of it (GhSaveLanding),
// for as long as the file is unchanged. No filesystem, timer or engine calls:
// unit tested by tools/demo-recording/restart_policy_tests.cpp.

namespace GhDemoRestartText {
inline char Lower(char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; }
inline bool Same(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) if (Lower(*a++) != Lower(*b++)) return false;
    return *a == *b;
}
// A plain map or save name (a save may carry ".sav"), copied without it.
inline bool Identifier(const char* in, char* out, size_t cap, bool save) {
    if (!in || !out || cap < 2 || strstr(in, "..")) return false;
    size_t n = strlen(in);
    if (save && n > 4 && Same(in + n - 4, ".sav")) n -= 4;
    if (!n || n >= cap) return false;
    for (size_t i = 0; i < n; ++i) {
        const char c = in[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    }
    memcpy(out, in, n); out[n] = 0; return true;
}
} // namespace GhDemoRestartText

// The whole decision for one load.
//   demoStartSession       the run belongs to a session started by gh_demo_start
//   explicitStartSaveLoad  this load is the `load` command of the configured start save
//   landingMap, firstMap   where the load lands, and the run's first map
inline bool GhDemoRestart_ShouldRestart(bool demoStartSession, bool explicitStartSaveLoad,
                                        const char* landingMap, const char* firstMap) {
    return demoStartSession && explicitStartSaveLoad && firstMap && firstMap[0]
        && GhDemoRestartText::Same(landingMap, firstMap)
        && !GhDemoRestartText::Same(firstMap, "d1_trainstation_01");
}

// Whether the server feeds a level load to the policy: while a run's file is
// open, with or without native demos. A gh_demo_start session restarts the same
// way in gh_record_mode 0 and 1; only the session flag limits restarts.
inline bool GhDemoRestart_FollowsRun(bool runFileOpen, bool demoRecording) {
    (void)demoRecording; // deliberately not a condition
    return runFileOpen;
}

// A save file as it is on disk (write time and size); !valid: no such file.
struct GhSaveStamp { long time; unsigned size; bool valid; };

// Where the configured start save lands, learned from the engine's own loads
// of it (PreSaveGameLoaded, then LevelInit), with or without a run, and known
// only while the file still has the stamp it had then.
class GhSaveLanding {
    char m_save[65], m_map[64], m_loading[65];
    GhSaveStamp m_stamp, m_loadingStamp;
    bool m_known, m_inFlight;
public:
    GhSaveLanding() { Clear(); }
    void Clear() {
        m_save[0] = m_map[0] = m_loading[0] = 0;
        m_stamp.time = m_loadingStamp.time = 0; m_stamp.size = m_loadingStamp.size = 0;
        m_stamp.valid = m_loadingStamp.valid = false;
        m_known = m_inFlight = false;
    }
    // PreSaveGameLoaded: the engine starts loading `save`. Only a load of the
    // configured start save teaches anything; any load supersedes one in flight.
    void Loading(const char* save, const char* configuredSave, const GhSaveStamp& stamp) {
        char configured[65];
        m_inFlight = stamp.valid && GhDemoRestartText::Identifier(save, m_loading, sizeof(m_loading), true)
            && GhDemoRestartText::Identifier(configuredSave, configured, sizeof(configured), true)
            && GhDemoRestartText::Same(m_loading, configured);
        m_loadingStamp = stamp;
    }
    // LevelInit: the map that load landed on. Other level inits teach nothing.
    void Landed(const char* map) {
        if (!m_inFlight) return;
        m_inFlight = false;
        if (!GhDemoRestartText::Identifier(map, m_map, sizeof(m_map), false)) { m_known = false; return; }
        memcpy(m_save, m_loading, sizeof(m_save)); m_stamp = m_loadingStamp; m_known = true;
    }
    // Every server frame: a load that has not reached LevelInit by now failed.
    void Frame() { m_inFlight = false; }
    // The map `save` lands on while its file is unchanged, or NULL.
    const char* MapOf(const char* save, const GhSaveStamp& stamp) const {
        char normalized[65];
        if (!m_known || !stamp.valid || stamp.time != m_stamp.time || stamp.size != m_stamp.size
            || !GhDemoRestartText::Identifier(save, normalized, sizeof(normalized), true)
            || !GhDemoRestartText::Same(normalized, m_save)) return NULL;
        return m_map;
    }
};

class GhDemoRestartPolicy {
    char m_first[64], m_save[65], m_target[64];
    bool m_active;      // a recorded run is open and its first map is known
    bool m_session;     // ...and gh_demo_start began its session
    bool m_endQueued;   // decided: the run ends on the next server frame
    bool m_loadQueued;  // ...then the held load runs, once the run file is closed
    bool m_landing;     // ...and the new attempt waits for m_target's level init
    bool m_pending;     // landed: the new attempt starts at sign-on
    static bool StartSave(const char* save, const char* configured) {
        char normalized[65];
        return configured[0] && GhDemoRestartText::Identifier(save, normalized, sizeof(normalized), true)
            && GhDemoRestartText::Same(normalized, configured);
    }
public:
    GhDemoRestartPolicy() { Clear(); }
    void Clear() {
        m_first[0] = m_save[0] = m_target[0] = 0;
        m_active = m_session = m_endQueued = m_loadQueued = m_landing = m_pending = false;
    }
    // A recorded run starts on `map`; `configuredSave` is gh_demo_save.
    void Start(const char* map, const char* configuredSave, bool demoStartSession) {
        Clear();
        m_active = GhDemoRestartText::Identifier(map, m_first, sizeof(m_first), false);
        m_session = demoStartSession;
        if (!configuredSave || !GhDemoRestartText::Identifier(configuredSave, m_save, sizeof(m_save), true)) m_save[0] = 0;
    }
    // The `load` console command during the run, before the engine runs it,
    // with the map `save` is known to land on (GhSaveLanding::MapOf; NULL when
    // not known). True: it begins a new attempt, and the caller holds the load.
    // `reload` never comes here: it loads the newest save, whatever its name.
    bool LoadCommand(const char* save, const char* landingMap) {
        if (!m_active) return false; // also once decided: one decision per run
        if (!GhDemoRestart_ShouldRestart(m_session, save && StartSave(save, m_save), landingMap, m_first)) return false;
        memcpy(m_target, m_first, sizeof(m_target));
        m_active = false; m_endQueued = m_loadQueued = m_landing = true;
        return true;
    }
    // Next server frame: true once, when the run is to be ended (its native
    // segment is still open, so RUN_END is delivered into it).
    bool TakeQueuedEnd() {
        if (!m_endQueued) return false;
        m_endQueued = false;
        return true;
    }
    // Once the run file is closed: true once, with the save to load now.
    bool TakeQueuedLoad(char* out, size_t cap) {
        if (!m_loadQueued || m_endQueued) return false;
        m_loadQueued = false;
        if (out && cap) {
            size_t n = strlen(m_save);
            if (n >= cap) n = cap - 1;
            memcpy(out, m_save, n); out[n] = 0;
        }
        return true;
    }
    // Every level init. The decided attempt waits for its own map after its own
    // load; any other level init (another map, or a load that overtook the held
    // one) drops it, and a run still open goes on.
    void MapLoad(const char* map) {
        if (!Waiting()) return;
        char normalized[64];
        if (!m_endQueued && !m_loadQueued && GhDemoRestartText::Identifier(map, normalized, sizeof(normalized), false)
            && GhDemoRestartText::Same(normalized, m_target)) {
            m_landing = false; m_pending = true;
            return;
        }
        Clear();
    }
    bool Waiting() const { return m_endQueued || m_loadQueued || m_landing || m_pending; }
    bool PendingFor(const char* map) const { return m_pending && GhDemoRestartText::Same(map, m_target); }
    // The new attempt has started (sign-on).
    void Consume() { m_endQueued = m_loadQueued = m_landing = m_pending = false; }
};
#endif
