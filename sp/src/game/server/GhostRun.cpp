#include "cbase.h"
#include "GhostRun.h"
#include "GhostEngine.h"
#include "filesystem.h"
#include "ghosthud.h"
#include "GhostUtils.h"
#include "world.h"

#include "tier0/memdbgon.h"

// Source of GhostRun::serial. A constant-initialised POD, so there is no
// function-local static to construct.
static unsigned int s_nNextRunSerial = 0;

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
	serial = ++s_nNextRunSerial;
	sourceFile[0] = 0;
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
	// No map loaded (main menu after a disconnect, runs still in the roster):
	// there are no edicts, and CreateEntityByName would end in an engine
	// Sys_Error. isPlaying is only set below, so the run just stays loaded and
	// gh_play_all_ghosts on a map starts it.
	if (!GetWorldEntity())
		return;
	GhostEntity * entity = static_cast<GhostEntity*>(CreateEntityByName("ghost_entity"));
	if (entity) {
		// Borrowed, not copied: this run owns the data and outlives the entity
		// (EndRun detaches it before the run is deleted).
		entity->m_pData = &ghostData;
		entity->SetGhostName(ghostName);
		Q_strncpy(entity->currentMap, currentMap, sizeof(entity->currentMap));
		if (resetGhost) {
			entity->step = step;
			// Place it before it spawns. Spawn() makes it visible and starts the
			// trail at GetAbsOrigin(), so without this the ghost spent its first
			// tick at the world origin and the client slid it (and drew the
			// trail) from there to the real spot after every level load.
			if (step < (unsigned int)ghostData.RunData.Count()) {
				const RunLine& s = ghostData.RunData[step];
				entity->SetAbsOrigin(Vector(s.x, s.y, s.z));
				entity->SetAbsAngles(QAngle(0, s.yaw, 0));
			}
			if(DispatchSpawn(entity) == 0) {
				// Not on this map: hidden from the start, HandleGhost shows it
				// when it arrives.
				if (Q_strcmp(currentMap, STRING(gpGlobals->mapname)) != 0)
					entity->AddEffects(EF_NODRAW);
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
				if (Q_strcmp(currentMap, STRING(gpGlobals->mapname)) != 0)
					entity->AddEffects(EF_NODRAW);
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
	if (GhostEntity* pEnt = ent.Get()) {
		// Detach first: the entity lives until the end of the frame, this run
		// is deleted below.
		pEnt->clearRunData();
		pEnt->EndRun();
	}
	ent = NULL;

	GhostHud::hud()->RemoveGhost((size_t)this);

	ghostData.RunData.RemoveAll();
	step = 0;
	GhostEngine::getEngine()->EndRun(this);
}
