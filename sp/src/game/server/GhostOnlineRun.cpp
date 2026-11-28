#include "cbase.h"
#include "GhostOnlineRun.h"
#include "GhostOnlineEngine.h"
#include "ghosthud.h"


#include "tier0/memdbgon.h"



GhostOnlineRun::~GhostOnlineRun(void) {
}

GhostOnlineRun::GhostOnlineRun(const char* name, GhostUtils::GhostData data) {
	ghostData = data;
	raceStatus = 0;
	isRaceRunner = false;
	Q_strncpy(ghostName, name ? name : "", sizeof(ghostName));//reset the name
	spectating[0] = 0;
	lastMap[0] = 0;
	// Имя уходит в HUD как есть. Раньше к нему приклеивался префикс "OL ",
	// который игроку ничего не говорит, а сравнение с ним приходилось делать
	// по вхождению подстроки - и это было отдельной ошибкой: строка сначала
	// обрезалась до 32 байт вместе с префиксом, поэтому ник длиннее 28
	// символов переставал совпадать сам с собой, и у такого игрока пропадали
	// и колонка статуса гонки, и подпись наблюдения.
	GhostHud::hud()->AddGhost((size_t)this, ghostName, "Unknown");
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

// Same teardown as EndRun for the ENTITY (so RemoveOwnedEntities takes the
// trail and the held-prop mirror with it, and no edicts leak), but the run and
// its HUD row stay: the player is still connected, just not being drawn.
void GhostOnlineRun::StopPlayback() {
	if (GhostOnlineEntity *entity = ent.Get()) {
		entity->EndRun();
	}
	ent = NULL;
	isStarted = false;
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

