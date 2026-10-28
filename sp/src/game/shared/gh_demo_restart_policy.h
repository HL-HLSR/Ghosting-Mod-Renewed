#ifndef GH_DEMO_RESTART_POLICY_H
#define GH_DEMO_RESTART_POLICY_H
#include <stddef.h>
#include <string.h>

// When a level load begins a new attempt of a recorded run. The run and the
// timer must never change because demos are recorded, so this is narrow on
// purpose: only a session started by gh_demo_start, only the `load` command
// naming the session's configured start save (gh_demo_save), and only when
// that load lands on the run's first map. A quickload, an autosave, a death
// `reload` (even of the start save) and a changelevel back onto the first map
// all continue the run. d1_trainstation_01 is never restarted here: its
// logic_start_train relay already re-arms the run (GhostEngine::ArmRun).
// Engine curtime legitimately rewinds at every quickload; attempt identity
// does not follow it. No filesystem, timer or engine calls: unit tested by
// tools/demo-recording/restart_policy_tests.cpp.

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

// The whole decision for one level load.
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

class GhDemoRestartPolicy {
    char m_first[64], m_save[65], m_target[64];
    bool m_active;      // a recorded run is open and its first map is known
    bool m_session;     // ...and gh_demo_start began its session
    bool m_requested;   // the last `load` command named the start save
    bool m_explicit;    // ...and the engine is now loading that save
    bool m_pending;     // a new attempt waits for m_target's sign-on
    bool m_endQueued;   // ...and the previous attempt still has to be finalized
    static bool StartSave(const char* save, const char* configured) {
        char normalized[65];
        return configured[0] && GhDemoRestartText::Identifier(save, normalized, sizeof(normalized), true)
            && GhDemoRestartText::Same(normalized, configured);
    }
public:
    GhDemoRestartPolicy() { Clear(); }
    void Clear() {
        m_first[0] = m_save[0] = m_target[0] = 0;
        m_active = m_session = m_requested = m_explicit = m_pending = m_endQueued = false;
    }
    // A recorded run starts on `map`; `configuredSave` is gh_demo_save.
    void Start(const char* map, const char* configuredSave, bool demoStartSession) {
        Clear();
        m_active = GhDemoRestartText::Identifier(map, m_first, sizeof(m_first), false);
        m_session = demoStartSession;
        if (!configuredSave || !GhDemoRestartText::Identifier(configuredSave, m_save, sizeof(m_save), true)) m_save[0] = 0;
    }
    // The `load` console command, before the engine runs it. `reload` passes
    // NULL: it loads the newest save, whatever its name, so it is never explicit.
    void LoadCommand(const char* save) { m_requested = m_active && save && StartSave(save, m_save); }
    // The engine starts loading `save` (PreSaveGameLoaded). Explicit only when
    // the `load` command just before it named this same start save.
    void SaveLoading(const char* save) {
        m_explicit = m_requested && StartSave(save, m_save);
        m_requested = false;
    }
    // LevelInit of `map`: true when this load begins a new attempt. It only
    // decides; the previous attempt is finalized on the next server frame
    // (TakeQueuedEnd), never inside LevelInit.
    bool MapLoad(const char* map) {
        const bool explicitLoad = m_explicit;
        m_explicit = m_requested = false; // one load, one decision
        char normalized[64];
        if (!GhDemoRestartText::Identifier(map, normalized, sizeof(normalized), false)) return false;
        // A pending restart belongs only to its destination, never the next map.
        if (m_pending && !GhDemoRestartText::Same(normalized, m_target)) { Clear(); return false; }
        if (!m_active || !GhDemoRestart_ShouldRestart(m_session, explicitLoad, normalized, m_first)) return false;
        memcpy(m_target, m_first, sizeof(m_target));
        m_active = false; m_pending = m_endQueued = true;
        return true;
    }
    // The next server frame on `map`: true once, when the previous attempt is
    // to be finalized there.
    bool TakeQueuedEnd(const char* map) {
        if (!m_endQueued || !PendingFor(map)) return false;
        m_endQueued = false;
        return true;
    }
    bool PendingFor(const char* map) const { return m_pending && GhDemoRestartText::Same(map, m_target); }
    // The new attempt has started (sign-on).
    void Consume() { m_pending = m_endQueued = false; }
};
#endif
