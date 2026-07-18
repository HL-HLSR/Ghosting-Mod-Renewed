#include "cbase.h"
#include "runline.h"
#include "GhostUtils.h"
#include "GhostAnimating.h"

#pragma once
class GhostEntity : public CGhostAnimating
{
	DECLARE_CLASS( GhostEntity, CGhostAnimating );
	DECLARE_DATADESC();
public:

	// Ghosts are created and owned entirely by GhostEngine and rebuilt on every
	// level init (GhostEngine::ResetGhosts). They must never be written into
	// savegames or carried across level transitions: otherwise loading a save (or
	// changing level) restores orphaned copies GhostEngine doesn't manage, leaving
	// static "phantom" ghost models on the map. FCAP_DONT_SAVE drops them from the
	// entity save list (which backs both savegames and transitions). The trail
	// (CSpriteTrail) already excludes itself the same way.
	virtual int ObjectCaps( void ) { return BaseClass::ObjectCaps() | FCAP_DONT_SAVE; }

	//returns the ghost's name
	const char* GetGhostName();
	//returns the ghost's model
	const char* GetGhostModel();
	unsigned int step;
	bool isActive;
	GhostUtils::GhostData ghostData;
	float startTime;
	char currentMap[32];
	//void SetRunData(CUtlVector<RunLine>&);
	void SetGhostName( const char* );
	void SetGhostModel( const char* );
	//Increments the steps intelligently.
	void updateStep();
	void EndRun();
	void CreateTrail();
	void StartRun();
	void HandleGhost();
	void clearRunData();




protected:
	void Think( void );
	void Spawn( void );
	void Precache( void );

private:
	char  m_gModel[256];
	char  m_gName[256];
	RunLine* currentStep; 
	RunLine* nextStep;
	CBaseEntity *trail;
	
};
