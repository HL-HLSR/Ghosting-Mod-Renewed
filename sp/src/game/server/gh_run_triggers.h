#ifndef GH_RUN_TRIGGERS_H
#define GH_RUN_TRIGGERS_H
// Run start and finish in Half-Life 2: Episode One and Episode Two, at the
// points SourceSplit times (github.com/thisis2838/SourceSplit ba744951,
// GameSpecific/HL2Ep1.cs and HL2Ep2.cs). The timer, the recording, the ghosts
// and the finish follow the community timer there the way logic_start_train
// (logicrelay.cpp) and weaponstrip_end_game (player.cpp) do in Half-Life 2:
//   ep1_citadel_00   start   ghostanim_DogIntro is gone ("PlayerOff" ... Kill)
//   ep1_c17_06       finish  razortrain1 is gone ("OnTrigger" ... Kill)
//   ep2_outland_01   start   the player's lagged movement turns 1.0 from anything
//                            else (startcar_speedmod ModifySpeed 1, 12.5 s after spawn)
//   ep2_outland_12a  finish  the player gets a move parent (cvehicle.hangar EnterVehicle)
//   d3_breen_01      finish  sprite_end_final_explosion_1 ShowSprite gets queued (SourceSplit HL2.cs);
//                            player.cpp's weaponstrip_end_game finish is only the fallback, for a
//                            session that does not watch it (a save past that moment)
// As in SourceSplit, each level session (a map or a save load) watches its point
// from the first frame the local player is in game and fires it at most once; a
// save past the point never fires it. A start point still ahead at that first
// frame arms the run (GhostEngine::ArmRun, as logic_start_train does): the old
// run ends there and the HUD reads 0 until the new one begins.
// Included once, by gameinterface.cpp.
#include "eventqueue.h"

void GhFinishRun(CBasePlayer* pLocalPlayer); // player.cpp

namespace GhRunTriggers {
enum Point { NONE, EP1_START, EP1_FINISH, EP2_START, EP2_FINISH, HL2_FINISH };
static int s_point = NONE;
static bool s_fromSave = false; // the session is a save load
static bool s_session = false;  // its first frame in game has been seen
static bool s_done = false;     // fired, or nothing left to watch this session
static EHANDLE s_entity;        // EP1_*: the entity whose removal is the point
static float s_lagged = 1.0f;   // EP2_START: the lagged movement value last frame
static bool s_parented = false; // EP2_FINISH: whether the player had a move parent last frame
static bool s_queued = false;   // HL2_FINISH: whether the final explosion sprite was queued last frame

// CServerGameDLL::LevelInit: a new session. A background map is never a run.
inline void LevelInit(const char* map, bool loadGame, bool background) {
    s_point = background ? NONE
        : !Q_stricmp(map, "ep1_citadel_00") ? EP1_START : !Q_stricmp(map, "ep1_c17_06") ? EP1_FINISH
        : !Q_stricmp(map, "ep2_outland_01") ? EP2_START : !Q_stricmp(map, "ep2_outland_12a") ? EP2_FINISH
        : !Q_stricmp(map, "d3_breen_01") ? HL2_FINISH : NONE;
    s_fromSave = loadGame;
    s_session = s_done = false;
    s_entity = NULL;
}

inline void Start() {
    Msg("[gh_run] %s: start point\n", STRING(gpGlobals->mapname));
    BlaTimer::timer()->ClearPendingStart();
    GhostEngine::BeginRun();
}

inline void Finish(CBasePlayer* player) {
    Msg("[gh_run] %s: finish point\n", STRING(gpGlobals->mapname));
    GhFinishRun(player);
}

// SourceSplit's OnSessionStart: what the point is measured against.
inline void BeginSession(CBasePlayer* player) {
    s_session = true;
    bool startAhead = false;
    switch (s_point) {
    case EP1_START: case EP1_FINISH:
        s_entity = gEntList.FindEntityByName(NULL, s_point == EP1_START ? "ghostanim_DogIntro" : "razortrain1");
        if (!s_entity) { s_done = true; return; } // the save is past the point
        startAhead = s_point == EP1_START;
        break;
    case EP2_START:
        s_lagged = player->GetLaggedMovementValue();
        // A fresh map load always has the start ahead (its logic_auto may not
        // have frozen the player yet). A save has it ahead only while the map's
        // unfreeze ("OnMapSpawn" startcar_speedmod,ModifySpeed,1,12.5) is still
        // queued; any other save is past the start, and a speed change later in
        // the map must never restart the run.
        startAhead = !s_fromSave || g_EventQueue.HasEventPendingByName("startcar_speedmod", "ModifySpeed");
        if (!startAhead) { s_done = true; return; }
        break;
    case EP2_FINISH:
        s_parented = player->GetMoveParent() != NULL;
        break;
    case HL2_FINISH:
        s_queued = g_EventQueue.HasEventPendingByName("sprite_end_final_explosion_1", "ShowSprite");
        if (s_queued) { s_done = true; return; } // the save is past the point: player.cpp's fallback
        break;
    }
    if (startAhead && !BlaTimer::timer()->IsPendingStart())
        GhostEngine::ArmRun();
}

// CServerGameDLL::GameFrame, after the timer's FrameUpdate.
inline void Frame() {
    if (s_point == NONE || s_done) return;
    CBasePlayer* player = UTIL_GetLocalPlayer();
    if (!player || !GhostEngine::IsClientInGame()) return;
    if (!s_session) { BeginSession(player); return; }
    switch (s_point) {
    case EP1_START: case EP1_FINISH:
        if (!s_entity.Get()) {
            s_done = true;
            if (s_point == EP1_START) Start(); else Finish(player);
        }
        break;
    case EP2_START: {
        const float lagged = player->GetLaggedMovementValue();
        if (lagged == 1.0f && s_lagged != 1.0f) { s_done = true; Start(); }
        s_lagged = lagged;
        break; }
    case EP2_FINISH: {
        const bool parented = player->GetMoveParent() != NULL;
        if (parented && !s_parented) { s_done = true; Finish(player); }
        s_parented = parented;
        break; }
    case HL2_FINISH: {
        const bool queued = g_EventQueue.HasEventPendingByName("sprite_end_final_explosion_1", "ShowSprite");
        if (queued && !s_queued) { s_done = true; Finish(player); }
        s_queued = queued;
        break; }
    }
}

// player.cpp: while this is true the d3_breen_01 finish is the sprite watch above, not the weaponstrip input.
inline bool WatchesHl2Finish() { return s_point == HL2_FINISH && !s_done; }
} // namespace GhRunTriggers
#endif
