#include "cbase.h"
#include "runline.h"
#include "GhostOnlineEntity.h"
#include "GhostUtils.h"

#pragma once

class GhostOnlineRun {
public:

	static struct GhostColor_t {
		unsigned char red;
		unsigned char green;
		unsigned char blue;
	};
	static struct TrailColor_t {
		unsigned char red;
		unsigned char green;
		unsigned char blue;
	};

	GhostOnlineRun(const char*, GhostUtils::GhostData);
	~GhostOnlineRun(void);

	void StartRun();
	//ends the run for good
	void EndRun();
	// Retires the entity but KEEPS the run. gh_stop_all_ghosts uses this: the
	// run object is the player's lobby slot, so deleting it (what EndRun does)
	// would make that player permanently invisible for the rest of the session -
	// applyLine bails on a missing run and there is no way back short of them
	// reconnecting. This just takes the body away and leaves the slot.
	void StopPlayback();
	void updateStep(OnlineRunLine);
	// Handle, not a raw pointer. The run object is the player's slot in the
	// lobby and lives for the whole session, while its entity is destroyed on
	// every level change and every save/load. A handle reads back NULL once the
	// entity is gone; the raw pointer stayed non-NULL and was still followed by
	// the HUD and gh_spectate.
	CHandle<GhostOnlineEntity> ent;
	bool IsStarted() {
		return isStarted;
	}

	//The name of the ghost for the other person. The engine will search for this.
	//this will never change.
	char ghostName[512];

	GhostUtils::GhostData ghostData;

	// Race state for this player (driven by the host's race status packets).
	unsigned char raceStatus;   // 0 none, 1 READY, 2 LOADING, 3 IN RACE, 4 DONE
	bool isRaceRunner;          // true = participating in the current race

	// Имя призрака, за которым этот игрок наблюдает; пусто, когда не
	// наблюдает. Приходит из пакета 13 и рассылается всем, поэтому каждый
	// клиент знает, кто сейчас смотрит чужими глазами.
	char spectating[32];

	// Map named by this player's last line. Kept on the run, not only on the
	// entity, so resyncClientHud can show it after our own load (and while
	// gh_stop_all_ghosts leaves the run without an entity) instead of "Unknown".
	char lastMap[32];

private:
	bool isStarted;

	
};