#include "cbase.h"
#include "runline.h"
#include "GhostUtils.h"
#include "GhostAnimating.h"

#pragma once
class GhostOnlineEntity : public CGhostAnimating
{
	DECLARE_CLASS( GhostOnlineEntity, CGhostAnimating );
	DECLARE_DATADESC();
public:

	// Online ghosts belong to GhostOnlineEngine and are rebuilt from the live
	// connection on every level init (GhostOnlineEngine::ResetGhosts), so they
	// must never be written into a savegame or carried across a transition.
	// A restored copy belongs to no GhostOnlineRun, which means nothing ever
	// removes it, while ResetGhosts spawns a fresh one right next to it. Enough
	// save/loads with a busy lobby and the edict table runs dry:
	// "ED_Alloc: no free edicts". FCAP_DONT_SAVE keeps them out of the entity
	// save list, which backs both savegames and level transitions. The solo
	// ghost has done exactly this since it hit the same wall.
	virtual int ObjectCaps( void ) { return BaseClass::ObjectCaps() | FCAP_DONT_SAVE; }

	//returns the ghost's name
	const char* GetGhostName();
	//returns the ghost's model
	const char* GetGhostModel();

	bool isActive;

	void SetGhostName( const char* );
	void SetGhostModel( const char* );

	GhostUtils::GhostData ghostData;//we're only using this for colors and trail length

	void updateStep(OnlineRunLine);
	void EndRun();
	void CreateTrail();
	void StartRun();
	void HandleGhost();

	// Removes the entities this ghost made for itself: its trail and its held
	// prop mirror. Only its own - the handles are set where we create them, so
	// an env_spritetrail the mapper placed can never end up here.
	void RemoveOwnedEntities();

	// Whichever way this ghost goes away - EndRun, the empty-name guard in
	// Think, an engine-side cleanup - its trail goes with it.
	virtual void UpdateOnRemove();

	// Map this ghost's player is currently on (from the last received line).
	// Used by gh_spectate to follow the ghost across level changes.
	const char* GetCurrentMap() { return currentStep.map; }




protected:
	void Think( void );
	void Spawn( void );
	void Precache( void );

private:
	char  m_gModel[256];
	char  m_gName[256];
	OnlineRunLine currentStep;
	float startTime;
	float m_flLastUpdateTime;	// wall-clock time of the last received step (staleness/timeout detection)
	// Handle, not a raw pointer: the trail can be taken down before us (level
	// change, a removal we asked for), and a stale raw pointer would then be
	// dereferenced by EndRun.
	EHANDLE m_hTrail;

};