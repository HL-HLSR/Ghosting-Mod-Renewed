#include "cbase.h"
#include "runline.h"
#include "GhostEntity.h"
#include "GhostUtils.h"

#pragma once

class GhostRun {
public:
	GhostRun(void);
	~GhostRun(void);

	void StartRun(bool);
	//ends the run for good
	void EndRun();
	bool openRun(const char*);
	bool openRun(const GhostUtils::GhostData& preloaded);
	// A handle, not a raw pointer: the run outlives its entity. gEntList.Clear()
	// at LevelShutdown deletes the ghost while the run stays in
	// GhostEngine::ghosts (main menu, failed respawn), and console commands
	// typed there (gh_stop_all_ghosts, gh_model, gh_opacity...) followed the
	// freed pointer. The online run made the same switch for the same reason.
	CHandle<GhostEntity> ent;
	float startTime;
	unsigned int step;
	//Not very subject to change, however, it can.
	char ghostName[32];
	//Subject to change, since this is a placeholder for the map the ghost.
	char currentMap[32];
	bool inReset;
	bool isPlaying;
	// Unique per GhostRun for the whole session (never reused, unlike the
	// pointer). gh_spectate tracks a solo target by this: two runs of the same
	// runner share a ghostName, so resolving by name could attach to the wrong one.
	unsigned int serial;
	// "runs/<name>.run" this run was loaded from ("" if unknown).
	char sourceFile[MAX_PATH];

	// The only copy of the run data. The entity borrows it (GhostEntity::m_pData)
	// instead of copying tens of MB on every spawn and level transition.
	GhostUtils::GhostData ghostData;
};
