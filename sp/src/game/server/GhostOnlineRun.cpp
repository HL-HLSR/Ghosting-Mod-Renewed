#include "cbase.h"
#include "GhostOnlineRun.h"
#include "GhostOnlineEngine.h"
#include "ghosthud.h"


#include "tier0\memdbgon.h"



GhostOnlineRun::~GhostOnlineRun(void) {
}

GhostOnlineRun::GhostOnlineRun(const char* name, GhostUtils::GhostData data) {
	ghostData = data;
	raceStatus = 0;
	isRaceRunner = false;
	Q_strcpy(ghostName, name);//reset the name
	//TODO keep two names here, name for the hud and the name for comparison
	Q_strcpy(ghostNameHud, "OL ");
	Q_strcat(ghostNameHud, ghostName, 512);
	GhostHud::hud()->AddGhost((size_t)this, ghostNameHud, "Unknown");
	isStarted = false;
	ent = NULL;
}

// Idempotent on purpose. ResetGhosts calls this for every player on every level
// init, and a save/load runs ServerActivate a second time on the same map, so
// this used to hand the run a new entity while its previous one was still
// standing there unreferenced. Now the run owns exactly one entity at a time.
void GhostOnlineRun::StartRun() {
	if (GhostOnlineEntity *pOld = ent.Get()) {
		pOld->EndRun();
		ent = NULL;
	}
	isStarted = false;

	GhostOnlineEntity *entity = static_cast<GhostOnlineEntity*>(CreateEntityByName("ghost_online_entity"));
	if (entity) {
		entity->ghostData = ghostData;
		entity->SetGhostName(ghostName);
		if (DispatchSpawn(entity) == 0) {
			isStarted = true;
			entity->StartRun();
			ent = entity;
		}
	}
}

void GhostOnlineRun::updateStep(OnlineRunLine newLine) {
	GhostOnlineEntity *entity = ent.Get();
	if (entity && entity->isActive) entity->updateStep(newLine);
}

//THEY disconnected
void GhostOnlineRun::EndRun() {
	if (GhostOnlineEntity *entity = ent.Get()) {
		entity->EndRun();
	}
	// The entity is on its way out either way; drop the handle so nothing can
	// reach it during the frame it takes to actually go.
	ent = NULL;
	isStarted = false;
	GhostHud::hud()->RemoveGhost((size_t)this);
	// Deletes this run - nothing may touch members after it.
	GhostOnlineEngine::getEngine()->EndRun(this);
}

