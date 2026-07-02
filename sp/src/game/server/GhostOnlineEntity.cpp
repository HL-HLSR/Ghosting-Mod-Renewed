#include "cbase.h"
#include "GhostOnlineEntity.h"
#include "GhostEngine.h"
#include "ghosthud.h"
#include "GhostOnlineEngine.h"
#include "GhostOnlineRun.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Shared with the offline ghost (defined in GhostEntity.cpp); defaults to models/player.mdl.
extern ConVar gh_model;
extern ConVar gh_opacity;

LINK_ENTITY_TO_CLASS( ghost_online_entity, GhostOnlineEntity );

BEGIN_DATADESC(GhostOnlineEntity)

	END_DATADESC()


	void GhostOnlineEntity::Precache( void )
{
	BaseClass::Precache();
}

void GhostOnlineEntity::Spawn( void )
{
	Precache();
	if (GhostEngine::getEngine()->shouldDrawTrails()) {
		if (ghostData.trailLength > 0) {
			CreateTrail();
		}
	}
	AddEffects(EF_NODRAW);
	SetGhostModel(gh_model.GetString());
	SetSolid( SOLID_NONE );
	SetRenderMode(kRenderTransColor);
	SetRenderColor(ghostData.ghostRed, ghostData.ghostGreen, ghostData.ghostBlue);
	SetRenderColorA(gh_opacity.GetInt());
	SetMoveType( MOVETYPE_NOCLIP );
	isActive = true;
	startTime = 0;
}

void GhostOnlineEntity::CreateTrail(){
	trail = CreateEntityByName("env_spritetrail");
	trail->SetAbsOrigin(GetAbsOrigin());
	trail->SetParent(this);
	trail->KeyValue("rendermode", "5");
	trail->KeyValue("spritename", "materials/sprites/laser.vmt");
	trail->KeyValue("lifetime", ghostData.trailLength);
	trail->SetRenderColor(ghostData.trailRed, ghostData.trailGreen, ghostData.trailBlue);
	trail->KeyValue("renderamt", "75");
	trail->KeyValue("startwidth", "9.5");
	trail->KeyValue("endwidth", "1.05");
	DispatchSpawn(trail);
}

void GhostOnlineEntity::Think( void )
{
	CBaseAnimating::Think();
	if (Q_strlen(m_gName) > 0) {
		HandleGhost();
		if (!IsEffectActive(EF_NODRAW)) EntityText(0, m_gName, 0);
	} else {
		Remove();
	}
	SetNextThink( gpGlobals->curtime + 0.01f );
}

void GhostOnlineEntity::SetGhostName(const char * newname) {
	if (newname) {
		Q_strcpy(m_gName, newname);
	}
}

void GhostOnlineEntity::SetGhostModel(const char * newmodel) {
	if (newmodel) {
		Q_strcpy(m_gModel, newmodel);
		PrecacheModel(m_gModel);
		SetModel(m_gModel);
	}
}

void GhostOnlineEntity::HandleGhost() {
	if (Q_strlen(currentStep.name) > 0) {
		GhostOnlineRun* run = GhostOnlineEngine::getEngine()->getRun(this);
		bool sameMap = (Q_strcmp(STRING(gpGlobals->mapname), currentStep.map) == 0);

		// Compute the HUD's yaw arrow + distance while we share the player's map.
		float flYawDelta = .0f, flDistance = .0f;
		if (sameMap) {
			if (CBasePlayer *pLp = UTIL_GetLocalPlayer()) {
				Vector vGhPos = GetAbsOrigin();
				QAngle eyeAngles = pLp->EyeAngles();
				QAngle ang;
				VectorAngles(vGhPos - pLp->EyePosition(), ang);
				flYawDelta = AngleNormalize(eyeAngles.y - ang.y);
				flDistance = vGhPos.DistTo(pLp->GetAbsOrigin());
			}
		}

		if (run) GhostHud::hud()->UpdateGhost((size_t)run, 0, currentStep.map, flYawDelta, flDistance);

		//hide the ghost while it's on a different map than us
		if (!sameMap) {
			if (!IsEffectActive(EF_NODRAW)) AddEffects(EF_NODRAW);
			return;
		}
		if (IsEffectActive(EF_NODRAW)) RemoveEffects(EF_NODRAW);
	}
}

const char* GhostOnlineEntity::GetGhostModel() {
	return m_gModel;
}

void GhostOnlineEntity::updateStep(OnlineRunLine step) {
	bool hadStep = (Q_strlen(currentStep.map) > 0);
	bool sameMap = hadStep && (Q_strcmp(currentStep.map, step.map) == 0);
	bool samePos = hadStep
		&& (Vector(currentStep.locX, currentStep.locY, currentStep.locZ) == Vector(step.locX, step.locY, step.locZ));
	currentStep = step;

	// locZ is the player's absolute origin (feet), so aim the model there directly.
	Vector target(step.locX, step.locY, step.locZ);
	Vector packetVel(step.velX, step.velY, step.velZ);
	float flError = (target - GetAbsOrigin()).Length();

	if (samePos) {
		// Standing still: stop drifting, but still allow the ghost to turn in place.
		SetAbsVelocity(Vector(0, 0, 0));
	} else if (!hadStep || !sameMap || flError > 128.0f) {
		// First packet, a map change, or we're way off: just snap into place.
		SetAbsOrigin(target);
		SetLocalVelocity(packetVel);
	} else {
		// Smooth: keep our current origin and steer toward where the packet says
		// we should be. Updates arrive ~every 40ms; folding the error in at 8/s
		// closes it within a few ticks without the visible pop of a teleport.
		SetLocalVelocity(packetVel + (target - GetAbsOrigin()) * 8.0f);
	}
	// Face the ghost the way the player was looking (yaw only; pitching the body would tilt the model).
	SetAbsAngles(QAngle(0, step.yaw, 0));
}

void GhostOnlineEntity::StartRun() {
	SetNextThink(gpGlobals->curtime + 0.005f);
}

void GhostOnlineEntity::EndRun() {
	SetNextThink(0.0f);
	if (trail) trail->Remove();
	Remove();
	isActive = false;
}