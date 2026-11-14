#include "GhostRun.h"
#include "runline.h"
#include "GhostUtils.h"
//#include "OnlineGhostRun.h"
#pragma once
class GhostEngine {

public:
	GhostEngine() {
	};
	//gets the singleton Engine instance
	static GhostEngine* getEngine();
	CUtlVector<GhostRun*> ghosts;
	//CUtlVector<OnlineGhostRun*> onlineGhosts;
	static GhostEngine* instance;
	// Run clock in seconds, READ-ONLY outside the helpers below. It is derived
	// from an integer tick count: adding 0.01 to a float every tick drifted by
	// whole seconds per hour (float spacing near 3600 s is 0.00024 s, so each
	// addition rounded by up to ~1%), corrupting long runs' timer and ghosts.
	static float flPlayTime;
	static void ResetPlayTime();
	static void AddPlayTicks(int ticks);
	static void AddPlaySeconds(double seconds); // wall-clock fallback only
	static unsigned char ghostRed;
	static unsigned char ghostGreen;
	static unsigned char ghostBlue;
	static unsigned char trailRed;
	static unsigned char trailGreen;
	static unsigned char trailBlue;
	static unsigned char trailLength;
	static float GetPlayTime();
	// Monotonic engine tick (host_tickcount via IEngineTool). Unlike
	// gpGlobals->tickcount it is never rewound on save/load, which is what keeps
	// BlaTimer in lockstep with SourceSplit across save/load spam. Falls back to
	// gpGlobals->tickcount when IEngineTool is unavailable.
	static int GetHostTick();
	// True when the real monotonic host_tickcount is available (IEngineTool found).
	static bool HasHostTick();

	// True once the local client has reached SignOnState==Full - i.e. it can actually
	// receive reliable messages. The client signals this with "_gh_ingame"; we clear it
	// at level shutdown / client disconnect. Game code gates client-bound traffic (e.g.
	// the "use" weapon-select command) on this so a command processed during the
	// load/signon window can't broadcast a reliable svc_UserMessage to a not-yet-ready
	// client slot, which the engine turns into "Host_Error: Reliable message discarded".
	static void SetClientInGame(bool bInGame);
	static bool IsClientInGame();

	bool isActive();
	//convars
	void initVars();
	bool shouldDrawTrails();
	bool shouldAutoRecord();
	unsigned char getTrailLength();
	unsigned char getGhostColorRed();
	unsigned char getGhostColorGreen();
	unsigned char getGhostColorBlue();
	unsigned char getTrailColorRed();
	unsigned char getTrailColorGreen();
	unsigned char getTrailColorBlue();
	void EndRun(GhostRun*);
	// Loads runs/<name>(.run) and optionally plays it. Returns the run now in
	// the roster, or NULL when it could not be loaded.
	GhostRun* StartRun(const char*, bool);
	void ResetGhosts(void);
	void restartAllGhosts(void);
	void playAllGhosts();
	void transferGhostData(void);

	
	GhostRun* getRun(GhostEntity*);
	void stopAllRuns();

	// Begins a run: zeroes the play-time clock and kicks off the timer, ghost
	// playback and recording. This is the single anchor point for the whole run
	// (timer + ghosts + recording all key off flPlayTime being zeroed here).
	// False when nothing starts (spectating, no player); true when the run
	// starts now, or once the open recording has finished closing.
	static bool BeginRun();
	static void ArmRun();

	// --- Ghost spectating (gh_spectate) ---
	// Called once per GameFrame: resolves pending cross-map spectate targets,
	// switches to free camera when the watched ghost ends, and follows the
	// target across level changes.
	static void SpectateThink();
	// True while the local player is ghost-spectating (incl. free cam after end).
	static bool IsSpectating();
	// True while a spectate is waiting on a map load / ghost entity (the window
	// between issuing a follow changelevel and actually attaching to the ghost).
	static bool IsSpectatePending();
	// Начать наблюдение за онлайн-призраком по имени, из кода (без консольной
	// команды - ник приходит с сервера и в командной строке ему не место).
	// Карту не меняет: цель обязана быть на текущей. false = сейчас нельзя.
	static bool BeginOnlineSpectate(const char* name);
	// Прекратить наблюдение, если оно идёт.
	static void StopSpectate();
	// Name of the ghost being watched ("" when none / free cam). Used by the
	// online status sync so other players see who we're spectating.
	static const char* GetSpectateTargetName();
	// Cycle the spectator camera first -> third -> free (Jump/Duck while
	// spectating, or gh_spectate_mode). No-op when not spectating.
	static void CycleSpectateCamera();
	// Switch to the next/previous visible ghost on this map (Mouse1/Mouse2 while
	// spectating, CSS-style spec_next/spec_prev). No-op when not spectating.
	static void SpectateNext(bool bReverse);
	// Level teardown: exits spectate (and lifts the save/load block) unless a
	// cross-map follow is pending. Called from CServerGameDLL::LevelShutdown.
	static void SpectateLevelShutdown();

	// Precaching
	struct PrecacheEntry {
		char filePath[256];
		long mtime;			// file time / size when parsed: a changed file is
		unsigned int size;	// re-read instead of replaying the stale copy
		GhostUtils::GhostData data;
	};
	static CUtlVector<PrecacheEntry> s_PrecacheEntries;
	static char s_LastAutoplayString[1024];
	static void PrecacheAutoplayRuns();
	static const GhostUtils::GhostData* GetPrecachedRun(const char* filePath);

private:
	static bool s_bClientInGame;

};
