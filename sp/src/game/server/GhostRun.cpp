#include "cbase.h"
#include "GhostRun.h"
#include "GhostEngine.h"
#include "filesystem.h"
#include "ghosthud.h"
#include "GhostUtils.h"

#include "tier0/memdbgon.h"


// Every member, not just ent.
//
// openRun sets most of these on success and none of them on failure, and a
// GhostRun that failed to open is still read by the playback loop - so step,
// isPlaying and the two name buffers were whatever the heap happened to hold.
GhostRun::GhostRun()
{
	ent = NULL;
	startTime = 0.0f;
	step = 0;
	isPlaying = false;
	inReset = false;
	ghostName[0] = 0;
	currentMap[0] = 0;
}

GhostRun::~GhostRun(void){}

bool GhostRun::openRun(const char* fileName) {
	ghostData.RunData.RemoveAll();
	if (GhostUtils::openRun(fileName, &ghostData)) {
		Q_strncpy(currentMap, ghostData.RunData[0].map, sizeof(currentMap));
		Q_strncpy(ghostName, ghostData.RunData[0].name, sizeof(ghostName));
		startTime = 0.0f;
		step = 0;
		isPlaying = false;
		GhostHud::hud()->AddGhost((size_t)this, ghostName, "Not playing yet!");
		return true;
	} else {
		Msg("Could not open run %s!\n", fileName);
		return false;
	}
}

bool GhostRun::openRun(const GhostUtils::GhostData& preloaded) {
	ghostData = preloaded;
	Q_strncpy(currentMap, ghostData.RunData[0].map, sizeof(currentMap));
	Q_strncpy(ghostName, ghostData.RunData[0].name, sizeof(ghostName));
	startTime = 0.0f;
	step = 0;
	isPlaying = false;
	GhostHud::hud()->AddGhost((size_t)this, ghostName, "Not playing yet!");
	return true;
}

//The "resetGhost" boolean is for level transitions, as the settings for the new ghost
//need to be updated. IT IS NOT RESTARTING THE RUN!
void GhostRun::StartRun(bool resetGhost) {
	GhostEntity * entity = static_cast<GhostEntity*>(CreateEntityByName("ghost_entity"));
	if (entity) {
		entity->ghostData = ghostData;
		entity->SetGhostName(ghostName);
		Q_strcpy(entity->currentMap, currentMap);
		if (resetGhost) {
			entity->step = step;
			if(DispatchSpawn(entity) == 0) {
				// Preserve the continuous anchor across the level transition.
				// flPlayTime is the same clock before and after (frozen during the
				// load, then resumed), so reusing the run's stored startTime keeps
				// the ghost exactly in step. The old code re-derived it from
				// RunData[step].tim, which snapped currentTime back to the last
				// waypoint and raised startTime by up to one sample (0.04s) on every
				// transition - a cumulative lag over a full run / save-load spam.
				entity->startTime = startTime;
				entity->StartRun();
				ent = entity;
			}
		} else {
			isPlaying = true;
			entity->SetAbsOrigin(Vector(ghostData.RunData[0].x, ghostData.RunData[0].y, ghostData.RunData[0].z));
			if (DispatchSpawn(entity) == 0) {
				// Mirror the anchor onto the GhostRun too, so a transition that
				// happens before the first think (which normally copies it back)
				// still has a valid startTime to preserve above.
				startTime = GhostEngine::GetPlayTime();
				entity->startTime = startTime;
				entity->step = 0;
				step = 0;
				entity->StartRun();
				ent = entity;
			}
		}
	}
}

//Ends the run and clears data.
//>>CALLS THE ENT's ENDRUN()!<<
//This should only be called when gh_stop_all_ghosts is called
//OR if the run actually finished.
void GhostRun::EndRun() {
	if (ent) {
		ent->clearRunData();
		ent->EndRun();
	}

	GhostHud::hud()->RemoveGhost((size_t)this);

	ghostData.RunData.RemoveAll();
	step = 0;
	GhostEngine::getEngine()->EndRun(this);
}
