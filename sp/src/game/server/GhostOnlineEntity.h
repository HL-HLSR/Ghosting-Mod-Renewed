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
	CBaseEntity *trail;

};