#ifndef GH_DEMO_RESTART_POLICY_H
#define GH_DEMO_RESTART_POLICY_H
#include <stddef.h>
#include <string.h>

// When a level load begins a new attempt of a recorded run. The run and the
// timer must never change because demos are recorded, so this is narrow on
// purpose: only a session started by gh_demo_start, and only the `load` command
// naming the session's configured start save (gh_demo_save, that exact name).
// That save is the start of the route by definition of the session, so its
// load always begins a new attempt, wherever it lands; nothing is learned
// about it beforehand. A quickload, an autosave, a death `reload` (even of the
// start save) and a changelevel back onto the first map all continue the run.
// A run whose first map has its own start point is never restarted here
// (GhRun_StartsAtStartPoint): that point already re-arms the run
// (GhostEngine::ArmRun) - logic_start_train on d1_trainstation_01, the
// episode start points of gh_run_triggers.h on ep1_citadel_00 and ep2_outland_01.
//
// The engine's order for a `load` (legal engine source, engine\):
//  1. The command runs from the command buffer at the top of the host frame
//     (host.cpp:3151) or in a tick's input step (host.cpp:2652, 3239); that
//     tick's server frame follows in the same host frame (host.cpp:3247).
//  2. Inside the dispatch, a missing save is refused with nothing else done
//     (host_saverestore.cpp:3174-3178). Otherwise Host_Disconnect drops the
//     client and only QUEUES the game shutdown (host_saverestore.cpp:3191,
//     host_cmd.cpp:1133-1147, host_state.cpp:201-212), and HostState_LoadGame
//     calls PreSaveGameLoaded and queues the load (host_state.cpp:154-179).
//  3. The rest of the host frame still runs server frames on the old level:
//     the client slot still counts (sv_main.cpp:2804, 2939-2951), so GameFrame
//     runs after the load began.
//  4. After the host frame the state machine shuts the game down - the server's
//     LevelShutdown, then GameShutdown (host_state.cpp:505-531, 545-560) - and
//     loads: GameInit, which runs the command buffer (CServerGameDLL::GameInit,
//     `exec game.cfg` + ServerExecute), then the save's level and its LevelInit
//     with loadGame (host_state.cpp:372-382, host.cpp:4731). If the engine
//     cannot load the save, GameShutdown follows GameInit and no level comes
//     (host_state.cpp:385-391). A disconnect run after the load in the same
//     frame replaces it (host_state.cpp:201-212): then no GameInit follows the
//     GameShutdown. A map run then brings its own level (not loadGame).
//
// So the decision is taken at the `load` command and the hook holds it: that
// is the last moment the run's native segment is open (the client stops it
// inside the load's Host_Disconnect). The run ends on the next server frame and
// its last records (RUN_END) land in that segment; once the run file is closed
// the held load is issued. From then on it is accepted: server frames, a level
// shutdown or a changelevel before it runs never cancel it. It has started at
// PreSaveGameLoaded, landed at the LevelInit after the load's GameInit, and the
// new attempt starts there at sign-on. It fails only on evidence: the engine's
// `load` returned without starting it; a GameShutdown after its GameInit; a
// command after its GameShutdown with no GameInit; another level or save
// instead; the client still in game long after the issue; 60 s in flight.
// No filesystem, timer or engine calls: unit tested by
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

// The first map of Half-Life 2, Episode One and Episode Two: there the run
// starts at the map's own start point, not when the map loads.
inline bool GhRun_StartsAtStartPoint(const char* map) {
    return GhDemoRestartText::Same(map, "d1_trainstation_01") || GhDemoRestartText::Same(map, "ep1_citadel_00")
        || GhDemoRestartText::Same(map, "ep2_outland_01");
}

// The whole decision for one load.
//   demoStartSession       the run belongs to a session started by gh_demo_start
//   explicitStartSaveLoad  this load is the `load` command of the configured start save
//   firstMap               the run's first map
inline bool GhDemoRestart_ShouldRestart(bool demoStartSession, bool explicitStartSaveLoad, const char* firstMap) {
    return demoStartSession && explicitStartSaveLoad && firstMap && firstMap[0]
        && !GhRun_StartsAtStartPoint(firstMap);
}

// Whether the server feeds a level load to the policy: while a run's file is
// open, with or without native demos. A gh_demo_start session restarts the same
// way in gh_record_mode 0 and 1; only the session flag limits restarts.
inline bool GhDemoRestart_FollowsRun(bool runFileOpen, bool demoRecording) {
    (void)demoRecording; // deliberately not a condition
    return runFileOpen;
}

// Why a decided new attempt did not happen (TakeDropNotice), so the runner is
// never left without a run and without a word.
enum GhDemoRestartDrop {
    GH_RESTART_NO_DROP = 0,
    GH_RESTART_DROP_RUN_GOES_ON, // dropped before the run's end began: the run is still recording
    GH_RESTART_DROP_NO_RUN       // dropped after it: no run is recording
};
enum GhDemoRestartWhy {
    GH_RESTART_WHY_NONE = 0,
    GH_RESTART_WHY_LEFT_LEVEL,   // the level shut down before the start save's load was issued
    GH_RESTART_WHY_OTHER_LEVEL,  // another level or save came instead of the start save's
    GH_RESTART_WHY_LOAD_FAILED,  // the engine did not load the start save
    GH_RESTART_WHY_TIMEOUT       // in flight for too long
};

class GhDemoRestartPolicy {
public:
    enum Phase {
        IDLE = 0,
        END_QUEUED,   // decided at the `load`: the run ends on the next server frame
        ENDING,       // endRun is closing the run (RUN_END delivered, the native demo stopping)
        LOAD_ISSUED,  // the held load is in the engine's command buffer
        LOAD_PASSED,  // ...and reached the engine's `load` (inside its dispatch)
        LOAD_STARTED, // the engine began loading the start save (PreSaveGameLoaded)
        LANDED        // its level is up: the new attempt starts at sign-on
    };
private:
    char m_first[64], m_save[65], m_landed[64];
    bool m_active;   // a recorded run is open and its first map is known
    bool m_session;  // ...and gh_demo_start began its session
    int m_phase;
    bool m_gameDown; // LOAD_STARTED: the old game's GameShutdown has come
    bool m_gameUp;   // LOAD_STARTED: the load's GameInit has come
    bool m_hadNetChannel; // server-side presence when the start-save load was held
    double m_decidedAt, m_issuedAt;
    int m_drop, m_why;
    static double InFlightSeconds() { return 60.0; }   // RUN_END delivery (<= 5 s) plus a slow load
    static double NotStartedSeconds() { return 10.0; } // the issued command runs within a frame or two
    static bool StartSave(const char* save, const char* configured) {
        char normalized[65];
        return configured[0] && GhDemoRestartText::Identifier(save, normalized, sizeof(normalized), true)
            && GhDemoRestartText::Same(normalized, configured);
    }
    static void Copy(char* out, size_t cap, const char* in) {
        size_t n = strlen(in);
        if (n >= cap) n = cap - 1;
        memcpy(out, in, n); out[n] = 0;
    }
    void ClearFlight() { m_phase = IDLE; m_gameDown = m_gameUp = m_hadNetChannel = false; m_landed[0] = 0; }
    void Drop(int why) {
        const int drop = m_phase == END_QUEUED ? GH_RESTART_DROP_RUN_GOES_ON : GH_RESTART_DROP_NO_RUN;
        ClearFlight(); m_active = false;
        m_drop = drop; m_why = why;
    }
    bool Expired(double now) const { return now - m_decidedAt > InFlightSeconds(); }
public:
    GhDemoRestartPolicy() { Clear(); }
    void Clear() {
        m_first[0] = m_save[0] = 0;
        m_active = m_session = false;
        ClearFlight();
        m_decidedAt = m_issuedAt = 0; m_drop = m_why = 0;
    }
    // A recorded run starts on `map`; `configuredSave` is gh_demo_save.
    void Start(const char* map, const char* configuredSave, bool demoStartSession) {
        Clear();
        m_active = GhDemoRestartText::Identifier(map, m_first, sizeof(m_first), false);
        m_session = demoStartSession;
        if (!configuredSave || !GhDemoRestartText::Identifier(configuredSave, m_save, sizeof(m_save), true)) m_save[0] = 0;
    }
    // The `load` console command during the run, before the engine runs it.
    // True: it begins a new attempt, and the caller holds the load. `reload`
    // never comes here: it loads the newest save, whatever its name.
    bool LoadCommand(const char* save, double now, bool clientNetChannel) {
        if (!m_active) return false; // also once decided: one decision per run
        if (!GhDemoRestart_ShouldRestart(m_session, save && StartSave(save, m_save), m_first)) return false;
        m_active = false; m_phase = END_QUEUED; m_decidedAt = now;
        m_hadNetChannel = clientNetChannel;
        return true;
    }
    // Every `load` (isLoad, with its save) and `reload` dispatched, with or
    // without a run, before LoadCommand. True: it must not reach the engine.
    // While a restart is in flight that is every one but the issued held load:
    // the first `load <start save>` after TakeQueuedLoad passes (an identical
    // one queued before it has the same effect). A command after the started
    // load's GameShutdown with no GameInit means a later disconnect or map
    // replaced the load (the engine runs none between the two when it loads).
    bool HoldsCommand(bool isLoad, const char* save, double now) {
        if (!InFlight()) return false;
        if (Expired(now)) { Drop(GH_RESTART_WHY_TIMEOUT); return false; }
        if (m_phase == LOAD_ISSUED && isLoad && save && StartSave(save, m_save)) { m_phase = LOAD_PASSED; return false; }
        if (m_phase == LOAD_STARTED && m_gameDown && !m_gameUp) { Drop(GH_RESTART_WHY_LOAD_FAILED); return false; }
        return true;
    }
    // After the engine's `load` dispatch returned: the held load that passed
    // and did not start (no PreSaveGameLoaded) was refused there.
    void LoadDispatched() {
        if (m_phase == LOAD_PASSED) Drop(GH_RESTART_WHY_LOAD_FAILED);
    }
    // PreSaveGameLoaded: the engine begins loading `save`.
    void SaveLoading(const char* save) {
        const bool start = save && StartSave(save, m_save);
        if ((m_phase == LOAD_ISSUED || m_phase == LOAD_PASSED) && start) { m_phase = LOAD_STARTED; m_gameDown = m_gameUp = false; }
        else if (m_phase == LOAD_STARTED && !start) Drop(GH_RESTART_WHY_OTHER_LEVEL); // another save took over
    }
    // Next server frame: true once, when the run is to be ended (its native
    // segment is still open, so RUN_END is delivered into it).
    bool TakeQueuedEnd() {
        if (m_phase != END_QUEUED) return false;
        m_phase = ENDING;
        return true;
    }
    // Between TakeQueuedEnd and TakeQueuedLoad: endRun is still closing the run.
    bool EndingRun() const { return m_phase == ENDING; }
    // Once the run file is closed: true once, with the save to load now.
    bool TakeQueuedLoad(char* out, size_t cap, double now) {
        if (m_phase != ENDING) return false;
        m_phase = LOAD_ISSUED; m_issuedAt = now;
        if (out && cap) Copy(out, cap, m_save);
        return true;
    }
    // Every server frame. Frames after the held load's dispatch are normal
    // (step 3 above) and never end anything. An issued load that has not
    // started while the client is still in game long after the issue never
    // ran; a restart in flight for too long is given up.
    void Frame(double now, bool clientInGame, bool clientNetChannel) {
        if (!InFlight()) return;
        // SP loopback removal skips ClientDisconnect, leaving clientInGame
        // true until LevelShutdown. A netchannel present at the decision and
        // absent now is departure evidence; temporary sign-on is not. Once
        // issued, the load itself normally removes its netchannel.
        if ((m_phase == END_QUEUED || m_phase == ENDING) && m_hadNetChannel && !clientNetChannel) Drop(GH_RESTART_WHY_LEFT_LEVEL);
        else if (Expired(now)) Drop(GH_RESTART_WHY_TIMEOUT);
        else if ((m_phase == LOAD_ISSUED || m_phase == LOAD_PASSED) && clientInGame && now - m_issuedAt > NotStartedSeconds())
            Drop(GH_RESTART_WHY_LOAD_FAILED);
    }
    // Server LevelShutdown. Work not yet issued is dropped, so nothing is issued
    // from the menu; an issued load still runs (from the menu, or after a
    // changelevel), and a started one is its own shutdown.
    void LevelShutdown() {
        if (m_phase == END_QUEUED || m_phase == ENDING || m_phase == LANDED) Drop(GH_RESTART_WHY_LEFT_LEVEL);
    }
    // CServerGameDLL::GameInit / GameShutdown.
    void GameInit() { if (m_phase == LOAD_STARTED) m_gameUp = true; }
    void GameShutdown() {
        if (m_phase == LOAD_STARTED) { if (m_gameUp) Drop(GH_RESTART_WHY_LOAD_FAILED); else m_gameDown = true; }
        else if (m_phase == LANDED) Drop(GH_RESTART_WHY_LOAD_FAILED); // its level did not come up
    }
    // Every non-background level init (background: false here). The level of
    // the started load (after its GameInit, from the saved game) is where the
    // new attempt begins; an issued load still to run waits on; anything else
    // drops it.
    void MapLoad(const char* map, bool fromSavedGame, double now) {
        if (!InFlight()) return;
        if (Expired(now)) { Drop(GH_RESTART_WHY_TIMEOUT); return; }
        if (m_phase == LOAD_ISSUED || m_phase == LOAD_PASSED) return;
        if (m_phase == LOAD_STARTED && m_gameUp && fromSavedGame
            && GhDemoRestartText::Identifier(map, m_landed, sizeof(m_landed), false)) {
            m_phase = LANDED;
            return;
        }
        Drop(GH_RESTART_WHY_OTHER_LEVEL);
    }
    bool InFlight() const { return m_phase != IDLE; }
    // `load`/`reload` must stay hooked (GhostRecord keeps them past endRun).
    bool GuardNeeded() const { return InFlight(); }
    bool PendingFor(const char* map) const { return m_phase == LANDED && GhDemoRestartText::Same(map, m_landed); }
    // The new attempt has started (sign-on).
    void Consume() { ClearFlight(); }
    // A drop since the last call (GhDemoRestartDrop), with its GhDemoRestartWhy; once.
    int TakeDropNotice(int* why) {
        const int drop = m_drop;
        if (why) *why = m_why;
        m_drop = m_why = 0;
        return drop;
    }
    // The configured start save of the run (plain name), for messages.
    const char* StartSaveName() const { return m_save; }
};
#endif
