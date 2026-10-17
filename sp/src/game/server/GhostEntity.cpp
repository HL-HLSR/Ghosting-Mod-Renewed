#include "cbase.h"
#include "GhostEntity.h"
#include "GhostEngine.h"
#include "ghosthud.h"
#include "ghost_weapons.h"
#include "ghost_keys.h"
#include "filesystem.h"
#include "Sprite.h"		// SF_SPRITE_TEMPORARY

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"
// Spawnflags

#define MODEL "models/player.mdl" //"models/cone.mdl"

// gh_model is free text, and both ghost classes copy it into a 256-byte
// m_gModel and hand it to SetModel. A long value overran that buffer on every
// spawn; an empty or non-.mdl one loaded an error model. Returns the value to
// use: the given one, or the default when it is unusable.
static const char* GhostModelPathOrDefault(const char* pszModel) {
	if (!pszModel || !pszModel[0])
		return MODEL;
	const int len = Q_strlen(pszModel);
	if (len >= 256 || len < 5 || Q_stricmp(pszModel + len - 4, ".mdl") != 0)
		return MODEL;
	return pszModel;
}

// Defined in GhostEngine.cpp, which already pulls in the online headers.
extern void GhostEngine_SetOnlineGhostModel(const char* pszModel);

// ============================================================================
// CGhostAnimating - networked base shared by the solo and online ghost.
// Sends the view pitch (for the first-person spectator camera) and the compact
// weapon id (spectator HUD label + first-person spectator viewmodel).
// ============================================================================

IMPLEMENT_SERVERCLASS_ST(CGhostAnimating, DT_GhostAnimating)
	SendPropFloat(SENDINFO(m_flGhostEyePitch), 0, SPROP_NOSCALE),
	SendPropFloat(SENDINFO(m_flGhostEyeZ), 0, SPROP_NOSCALE),
	SendPropInt(SENDINFO(m_iGhostWeapon), 6, SPROP_UNSIGNED),
	SendPropInt(SENDINFO(m_iGhostHealth), 12),
	SendPropInt(SENDINFO(m_iGhostArmor), 12),
	SendPropInt(SENDINFO(m_iGhostClip), 12),
	SendPropInt(SENDINFO(m_iGhostAmmo), 12),
	SendPropFloat(SENDINFO(m_flGhostSpeed), 0, SPROP_NOSCALE),
	SendPropString(SENDINFO(m_szGhostLabel)),
	// Every GhostKeyBit_t there is; widen GHOST_KEY_BITS with the enum.
	SendPropInt(SENDINFO(m_iGhostKeys), GHOST_KEY_BITS, SPROP_UNSIGNED),
END_SEND_TABLE()

CGhostAnimating::CGhostAnimating() {
	m_flGhostEyePitch = 0.0f;
	m_flGhostEyeZ = 64.0f;
	m_iGhostWeapon = 0;
	m_iGhostHealth = -1;
	m_iGhostArmor = -1;
	m_iGhostClip = -1;
	m_iGhostAmmo = -1;
	m_flGhostSpeed = 0.0f;
	m_iStatsWeapon = 0;
	m_szHeldModel[0] = 0;
	m_szGhostLabel.GetForModify()[0] = 0;
	m_iGhostKeys = 0;
}

void CGhostAnimating::SetGhostLabel( const char* pszLabel )
{
	if ( !pszLabel )
		pszLabel = "";
	// GetForModify() marks the property dirty on its own, and Think runs a
	// hundred times a second - writing unconditionally would put the whole
	// string in every snapshot. The text only moves when a run starts or a
	// player pauses, so compare first and touch it only then.
	if ( Q_strcmp( m_szGhostLabel.Get(), pszLabel ) == 0 )
		return;
	Q_strncpy( m_szGhostLabel.GetForModify(), pszLabel, GHOST_LABEL_LENGTH );
}

void CGhostAnimating::SetGhostWeapon(int iWeapon) {
	if (iWeapon < 0 || iWeapon >= GHOST_WEAPON_COUNT)
		iWeapon = 0;
	m_iGhostWeapon = iWeapon;
}

// ============================================================================
// Held prop mirror (+use pickup relay).
// When the ghost's player carries a prop_physics with E, everyone sees a
// non-solid copy of that prop, tinted/translucent like the ghost, following the
// reported position in real time. On release it falls briefly and fades out.
// gh_show_held_props 0 turns the whole thing off locally (no entities created).
// ============================================================================

static ConVar gh_show_held_props("gh_show_held_props", "1", FCVAR_ARCHIVE,
	"Show the props other players/ghosts are carrying with +use (1) or not (0).");

class CGhostHeldProp : public CBaseAnimating
{
	DECLARE_CLASS(CGhostHeldProp, CBaseAnimating);
public:
	// Same "never write into savegames" rule as ghosts and their trails.
	virtual int ObjectCaps(void) { return BaseClass::ObjectCaps() | FCAP_DONT_SAVE; }

	void Spawn(void) {
		Precache();
		SetSolid(SOLID_NONE);
		SetMoveType(MOVETYPE_NONE);
		SetRenderMode(kRenderTransColor);
		m_vecTarget = GetAbsOrigin();
		m_angTarget = GetAbsAngles();
		m_vecVel.Init();
		m_vecLastAbs = GetAbsOrigin();
		m_flLastAbsTime = gpGlobals->curtime;
		m_bExact = false;
		m_bDropping = false;
		m_flDropTime = 0.0f;
		m_iBaseAlpha = 255;
		SetNextThink(gpGlobals->curtime + 0.01f);
	}

	void SetBaseAlpha(int a) { m_iBaseAlpha = clamp(a, 0, 255); SetRenderColorA(m_iBaseAlpha); }

	// Parent the mirror to the ghost that carries it. The client then renders
	// it off the GHOST'S interpolated transform plus a small local offset, so
	// at speed the prop is glued to the ghost - two separate entities never
	// share the same client interpolation timeline, which made the prop trail
	// visibly behind the carrier no matter how exact the server positions were.
	void AttachToCarrier(CBaseEntity* pOwner) {
		if (!pOwner || GetMoveParent() == pOwner)
			return;
		Vector abs = GetAbsOrigin();
		QAngle absAng = GetAbsAngles();
		SetParent(pOwner);
		SetAbsOrigin(abs);
		SetAbsAngles(absAng);
	}

	// Throw momentum for the drop animation, from real world-space movement
	// (includes the carrier's own motion - a barrel released at speed flies
	// forward like it did in the actual run, instead of dropping straight down).
	void TrackVelocity(const Vector& newAbs) {
		float now = gpGlobals->curtime;
		float dt = now - m_flLastAbsTime;
		if (dt > 0.0f && dt < 0.25f) {
			Vector d = newAbs - m_vecLastAbs;
			if (d.Length() > 256.0f)
				m_vecVel.Init();	// teleport-ish jump - no fake momentum
			else
				m_vecVel = d * (1.0f / dt);
		}
		m_vecLastAbs = newAbs;
		m_flLastAbsTime = now;
	}

	// New reported carry position - ease toward it in Think (online: data
	// arrives at packet rate, easing hides the steps).
	void SetHeldTarget(CBaseEntity* pOwner, const Vector& pos, const QAngle& ang) {
		m_bExact = false;
		AttachToCarrier(pOwner);
		m_vecTarget = pos;
		m_angTarget = ang;
	}

	// Recorded (.run) playback: the ghost already interpolated the exact prop
	// position for this frame - take it verbatim, no easing.
	void SetHeldExact(CBaseEntity* pOwner, const Vector& pos, const QAngle& ang) {
		m_bExact = true;
		AttachToCarrier(pOwner);
		SetAbsOrigin(pos);
		SetAbsAngles(ang);
		SetSimulationTime(gpGlobals->curtime);
		TrackVelocity(pos);
	}

	bool IsDropping() const { return m_bDropping; }

	// Released: fall with the carry velocity, then fade out and remove.
	void StartDrop(void) {
		if (m_bDropping) return;
		// Fall in world space - detach from the carrier (keeping the abs spot).
		Vector abs = GetAbsOrigin();
		QAngle absAng = GetAbsAngles();
		SetParent(NULL);
		SetAbsOrigin(abs);
		SetAbsAngles(absAng);
		m_bDropping = true;
		m_flDropTime = gpGlobals->curtime;
	}

	// Picked the same prop back up mid-fall (+use spam): back to carried state,
	// full alpha, no second entity, no restarted animation.
	void CancelDrop(void) {
		m_bDropping = false;
		m_flDropTime = 0.0f;
		SetRenderColorA(m_iBaseAlpha);
		// Start throw tracking afresh: the fall's gravity-built velocity and the
		// pre-drop position would otherwise feed the next drop a fake toss.
		m_vecVel.Init();
		m_vecLastAbs = GetAbsOrigin();
		m_flLastAbsTime = gpGlobals->curtime;
	}

	void Think(void) {
		BaseClass::Think();
		float dt = gpGlobals->frametime;
		if (dt <= 0.0f) dt = 0.01f;

		if (!m_bDropping) {
			// Follow the carrier's alpha. It moves after the pickup (distance
			// fade, gh_opacity, spectating forces 255) and a snapshot taken at
			// creation left the prop at the wrong opacity. Touch the render
			// colour only when it changes - no per-think network traffic.
			if (CBaseEntity* pCarrier = GetMoveParent()) {
				const int a = pCarrier->GetRenderColor().a;
				if (a != m_iBaseAlpha)
					SetBaseAlpha(a);
			}
			// Exact mode: the ghost places us directly every frame - nothing to do.
			if (m_bExact) {
				SetNextThink(gpGlobals->curtime + 0.01f);
				return;
			}
			// Ease the remaining error toward the reported spot. Being parented
			// to the carrier, we already inherit its motion for free - this only
			// smooths the small relative offset updates between packets.
			Vector cur = GetAbsOrigin();
			Vector delta = m_vecTarget - cur;
			Vector newPos;
			if (delta.Length() > 256.0f) {
				newPos = m_vecTarget;	// teleport-ish jump - snap
			} else {
				float t = dt * 20.0f;
				if (t > 1.0f) t = 1.0f;
				newPos = cur + delta * t;
			}
			SetAbsOrigin(newPos);
			SetAbsAngles(m_angTarget);
			SetSimulationTime(gpGlobals->curtime);
			TrackVelocity(newPos);
		} else {
			// Manual toss: keep momentum, add gravity, fade after a short fall.
			m_vecVel.z -= 600.0f * dt;
			SetAbsOrigin(GetAbsOrigin() + m_vecVel * dt);
			float flFalling = gpGlobals->curtime - m_flDropTime;
			const float FALL_TIME = 0.45f, FADE_TIME = 0.35f;
			if (flFalling > FALL_TIME) {
				float fade = 1.0f - ((flFalling - FALL_TIME) / FADE_TIME);
				if (fade <= 0.0f) {
					UTIL_Remove(this);
					return;
				}
				SetRenderColorA((int)(m_iBaseAlpha * fade));
			}
		}
		SetNextThink(gpGlobals->curtime + 0.01f);
	}

private:
	Vector m_vecTarget;
	QAngle m_angTarget;
	Vector m_vecVel;
	Vector m_vecLastAbs;	// last world position (throw-velocity tracking)
	float  m_flLastAbsTime;
	bool   m_bExact;	// positions arrive already interpolated (recorded playback)
	bool   m_bDropping;
	float  m_flDropTime;
	int    m_iBaseAlpha;
};
LINK_ENTITY_TO_CLASS(ghost_held_prop, CGhostHeldProp);

void CGhostAnimating::UpdateHeldProp(const char* model, const Vector& pos, const QAngle& ang, bool bExact) {
	// Brush models ("*42") only exist inside their own map - never mirror them.
	if (!model || !model[0] || model[0] == '*') {
		DropHeldProp();
		return;
	}
	if (!gh_show_held_props.GetBool()) {
		// Display off: no entities at all (and take down any existing one).
		if (m_hHeldProp.Get()) {
			UTIL_Remove(m_hHeldProp);
			m_hHeldProp = NULL;
		}
		m_szHeldModel[0] = 0;
		return;
	}
	// Never (re)arm a mirror for a carrier nobody sees (another map, hidden by
	// race rules): online packets keep arriving for it, and its prop would float
	// around on its own.
	if (IsEffectActive(EF_NODRAW)) {
		DropHeldProp();
		return;
	}

	CGhostHeldProp* prop = dynamic_cast<CGhostHeldProp*>(m_hHeldProp.Get());
	bool bSameModel = prop && !Q_stricmp(m_szHeldModel, model);

	if (!prop || !bSameModel) {
		// Switched to a different prop: the old mirror goes away instantly -
		// one mirror per ghost, nothing can ever stack.
		if (prop) {
			UTIL_Remove(prop);
			prop = NULL;
		}
		m_hHeldProp = NULL;
		m_szHeldModel[0] = 0;
		// Mirror only what this map already precached. A prop that is really on
		// this map was precached at level load; any other name comes from a peer
		// or a .run, and loading it now is a late precache - a hitch per switch
		// and a model-table slot until the map changes, with an overflow
		// Host_Error at the end of that road. A string-table lookup, so it is
		// also cheap to repeat every think (FileExists was not).
		if (!engine->IsModelPrecached(model))
			return;
		prop = dynamic_cast<CGhostHeldProp*>(CreateEntityByName("ghost_held_prop"));
		if (!prop)
			return;
		prop->SetModel(model);
		prop->SetAbsOrigin(pos);
		prop->SetAbsAngles(ang);
		DispatchSpawn(prop);
		// Tint like the ghost that's carrying it.
		color32 c = GetRenderColor();
		prop->SetRenderColor(c.r, c.g, c.b);
		prop->SetBaseAlpha(c.a);
		m_hHeldProp = prop;
		Q_strncpy(m_szHeldModel, model, sizeof(m_szHeldModel));
	}

	// Re-picked up while falling (+use spam): snap back to carried, no drop
	// animation, no new entity.
	if (prop->IsDropping())
		prop->CancelDrop();
	if (bExact)
		prop->SetHeldExact(this, pos, ang);
	else
		prop->SetHeldTarget(this, pos, ang);
}

void CGhostAnimating::DropHeldProp() {
	CGhostHeldProp* prop = dynamic_cast<CGhostHeldProp*>(m_hHeldProp.Get());
	if (prop && !prop->IsDropping())
		prop->StartDrop();
	// Keep the handle while it falls: a re-pickup of the same model within the
	// fall window cancels the drop instead of spawning a second mirror.
	if (!prop) {
		m_hHeldProp = NULL;
		m_szHeldModel[0] = 0;
	}
}

void CGhostAnimating::RemoveHeldPropNow() {
	if (CBaseEntity* pProp = m_hHeldProp.Get())
		UTIL_Remove(pProp);
	m_hHeldProp = NULL;
	m_szHeldModel[0] = 0;
}

void CGhostAnimating::Precache() {
	BaseClass::Precache();

	// Every weapon sound a ghost can make while somebody watches it in first
	// person. The ghost emits these itself, and a sound the map never precached
	// - the crowbar on a map where the player carries no crowbar - would give a
	// console warning and silence instead of a swing. Both ghost types come
	// through here, so online ghosts are covered by the same loop.
	for (int i = 1; i < GHOST_WEAPON_COUNT; i++) {
		const char* snd = GhostWeapon_FireSound(i);
		if (snd && snd[0])
			PrecacheScriptSound(snd);
	}
}

void CGhostAnimating::UpdateOnRemove() {
	// The ghost is going away (run ended / disconnect) - let the carried prop
	// finish with the same fall + fade instead of popping out of existence.
	DropHeldProp();
	BaseClass::UpdateOnRemove();
}

// 12-bit signed props: keep values inside [-1, 2047] so the DT can't mangle them.
static inline int GhostStatClamp(int v) {
	return (v < -1) ? -1 : (v > 2047 ? 2047 : v);
}

void CGhostAnimating::SetGhostStats(int hp, int armor, int clip, int ammo) {
	hp = GhostStatClamp(hp);
	armor = GhostStatClamp(armor);
	clip = GhostStatClamp(clip);
	ammo = GhostStatClamp(ammo);

	// Shot detection for the first-person illusion: on the SAME weapon, the clip
	// only ever drops by firing (reloads raise it); clip-less weapons (grenade)
	// fire when the reserve drops. A weapon switch resets the baseline.
	bool bFired = false;
	if (m_iGhostWeapon != 0 && m_iStatsWeapon == m_iGhostWeapon) {
		if (clip >= 0 && m_iGhostClip >= 0 && clip < m_iGhostClip)
			bFired = true;
		else if (clip < 0 && m_iGhostClip < 0 && ammo >= 0 && m_iGhostAmmo >= 0 && ammo < m_iGhostAmmo)
			bFired = true;
	}
	m_iStatsWeapon = m_iGhostWeapon;

	m_iGhostHealth = hp;
	m_iGhostArmor = armor;
	m_iGhostClip = clip;
	m_iGhostAmmo = ammo;

	if (bFired)
		GhostSpec_OnGhostAction(this, GHOST_VM_PRIMARY);
}

void CGhostAnimating::SetGhostKeys(int nKeys)
{
	const int nPrev = m_iGhostKeys;
	m_iGhostKeys = nKeys;

	// The clip-drop detector in SetGhostStats sees primary fire on a weapon with
	// ammo and nothing else. Two kinds of shot move no counter it can read:
	//
	//  - secondary fire. The gravity gun punt and the crossbow zoom consume
	//    nothing at all, and the SMG grenade comes out of a secondary reserve
	//    the run file has never carried;
	//  - a swing from a weapon with no ammo of any kind - crowbar, stunstick -
	//    which used to be completely silent and still to a spectator.
	//
	// The recorded button shows both. Edge, not level: a held attack button is
	// one press, and an automatic weapon's continuous fire is already covered by
	// the clip dropping.
	if ((nKeys & GHOST_KEY_ATTACK2) && !(nPrev & GHOST_KEY_ATTACK2))
		GhostSpec_OnGhostAction(this, GHOST_VM_SECONDARY);
	else if ((nKeys & GHOST_KEY_ATTACK) && !(nPrev & GHOST_KEY_ATTACK)
		&& m_iGhostClip < 0 && m_iGhostAmmo < 0)
		GhostSpec_OnGhostAction(this, GHOST_VM_PRIMARY);

	// Reload: the button is the only signal there is. The clip going up would
	// say a reload FINISHED, which is the wrong moment to start playing the arm
	// going through it.
	if ((nKeys & GHOST_KEY_RELOAD) && !(nPrev & GHOST_KEY_RELOAD))
		GhostSpec_OnGhostAction(this, GHOST_VM_RELOAD);
}

void ChangeModelCallback(IConVar *var, const char *pszOldValue, float flOldValue)
{
	const char *pszWanted = dynamic_cast<ConVar *>(var)->GetString();
	const char *pszModel = GhostModelPathOrDefault(pszWanted);
	if (pszModel != pszWanted)
		Warning("gh_model: \"%.64s\" is not a usable .mdl path - ghosts use %s.\n", pszWanted ? pszWanted : "", pszModel);

	GhostEngine *pGhostEngine = GhostEngine::getEngine();
	if (pGhostEngine)
	{
		int size = pGhostEngine->ghosts.Count();
		for (int i = 0; i < size; i++)
			if (GhostRun * it = pGhostEngine->ghosts[i])
				if (GhostEntity *pEnt = it->ent.Get())
					pEnt->SetGhostModel(pszModel);
	}

	// Online ghosts read gh_model only when they spawn; without this they kept
	// the old model until the next level init.
	GhostEngine_SetOnlineGhostModel(pszModel);
}

void ChangeOpacityCallback(IConVar *var, const char *pszOldValue, float flOldValue)
{
	GhostEngine *pGhostEngine = GhostEngine::getEngine();
	if (!pGhostEngine)
		return;

	char nOpacity = clamp(dynamic_cast<ConVar *>(var)->GetInt(), 0, 255);

	int size = pGhostEngine->ghosts.Count();
	for (int i = 0; i < size; i++)
		if (GhostRun * it = pGhostEngine->ghosts[i])
			if (GhostEntity *pEnt = it->ent.Get())
				pEnt->SetRenderColorA(nOpacity);
}

ConVar gh_model("gh_model", MODEL, FCVAR_ARCHIVE | FCVAR_REPLICATED, "Changes ghosts models", ChangeModelCallback);
ConVar gh_opacity("gh_opacity", "75", FCVAR_ARCHIVE | FCVAR_REPLICATED, "Changes ghosts transparency", ChangeOpacityCallback);
ConVar gh_opacity_range("gh_opacity_range", "200", FCVAR_ARCHIVE | FCVAR_REPLICATED, "From what distance to change the transparency of the ghost");

LINK_ENTITY_TO_CLASS( ghost_entity, GhostEntity );

BEGIN_DATADESC(GhostEntity)

	END_DATADESC()



GhostEntity::GhostEntity() {
	step = 0;
	isActive = false;
	m_pData = NULL;
	startTime = 0.0f;
	currentMap[0] = 0;
	m_gModel[0] = 0;
	m_gName[0] = 0;
	currentStep = NULL;
	nextStep = NULL;
	m_iLastSnapStep = (unsigned int)-1;
}

const char* GhostEntity::GetGhostName() {
	return m_gName;
}

const char* GhostEntity::GetGhostModel() {
	return m_gModel;
}

	//-----------------------------------------------------------------------------
	// Purpose: Precache assets used by the entity
	//-----------------------------------------------------------------------------
	void GhostEntity::Precache( void )
{
	BaseClass::Precache();
}

//-----------------------------------------------------------------------------
// Purpose: Sets up the entity's initial state
//-----------------------------------------------------------------------------
void GhostEntity::Spawn( void )
{
	Precache();
	m_iLastSnapStep = (unsigned int)-1;
	if (GhostEngine::getEngine()->shouldDrawTrails()) {
		if (m_pData && m_pData->trailLength > 0) {
			CreateTrail();
		}
	}
	RemoveEffects(EF_NODRAW);
	SetGhostModel(gh_model.GetString());
	SetSolid( SOLID_NONE );
	SetRenderMode(kRenderTransColor);
	if (m_pData)
		SetRenderColor(m_pData->ghostRed, m_pData->ghostGreen, m_pData->ghostBlue);
	SetRenderColorA(gh_opacity.GetInt());
	SetMoveType( MOVETYPE_NOCLIP );
	isActive = true;
}

void GhostEntity::StartRun() {
	//Msg("Starting run with Rundata: %i, Step %i, Name %s, Starttime: %f, This: %i\n", RunData.size(), step, m_gName, startTime, this);
	SetNextThink(gpGlobals->curtime + 0.005f);
}

void GhostEntity::CreateTrail(){
	// One trail per ghost, and none for a ghost that is already going away.
	if (trail.Get() || !m_pData || IsMarkedForDeletion())
		return;
	CBaseEntity *pTrail = CreateEntityByName("env_spritetrail");
	if (!pTrail)
		return;
	pTrail->SetAbsOrigin(GetAbsOrigin());
	pTrail->SetParent(this);
	// The ghost itself is FCAP_DONT_SAVE, but a sprite only reports that when it
	// is flagged temporary. Without the flag the trail was still written into
	// savegames and came back with a parent that no longer existed - an orphan
	// nobody could remove, one per save/load.
	pTrail->AddSpawnFlags(SF_SPRITE_TEMPORARY);
	pTrail->KeyValue("rendermode", "5");
	pTrail->KeyValue("spritename", "materials/sprites/laser.vmt");
	pTrail->KeyValue("lifetime", m_pData->trailLength);
	pTrail->SetRenderColor(m_pData->trailRed, m_pData->trailGreen, m_pData->trailBlue);
	//trail->KeyValue("rendercolor", spriteColor.GetString());
	pTrail->KeyValue("renderamt", "75");
	pTrail->KeyValue("startwidth", "9.5");
	pTrail->KeyValue("endwidth", "1.05");
	DispatchSpawn(pTrail);
	trail = pTrail;
}

void GhostEntity::updateStep() {
	GhostRun* thisrun = GhostEngine::getEngine()->getRun(this);
	// No run owns this entity (any more): a restart or respawn replaced it, or
	// the run was ended and detached its data. Nothing left to play.
	if (!thisrun || !m_pData) {
		currentStep = nextStep = NULL;
		EndRun();
		return;
	}
	const GhostUtils::GhostData& data = *m_pData;

	const unsigned int runsize = (unsigned int)data.RunData.Count();
	if (step >= runsize) {
		currentStep = nextStep = NULL;
		return;
	}
	currentStep = &data.RunData[step];
	float currentTime = (GhostEngine::GetPlayTime() - startTime);
	// The play clock went backwards (gh_timer_start -> BlaTimer::Start, or a
	// gh_realtime toggle). Re-anchor on the current sample and carry on from it;
	// the interpolation would otherwise extrapolate thousands of units back
	// along the path. step > 0: past the first sample a forward-running clock
	// always has currentTime >= RunData[step].tim, so this fires only on a
	// real rewind. (The recorder handles the same jump the same way.)
	if (step > 0 && currentTime < currentStep->tim) {
		startTime = GhostEngine::GetPlayTime() - currentStep->tim;
		currentTime = currentStep->tim;
	}
	if (currentTime > currentStep->tim) {//catching up to a fast ghost, you came in late
		unsigned int x = step;
		while (++x < runsize) {
			if (currentTime < data.RunData[x].tim) {
				break;
			}
			// Only a sample that has been reached may move the ghost to its
			// map. Taking the first UNREACHED sample's map switched currentMap
			// one sample early, so a ghost entering our map showed up for a
			// frame at the previous map's last coordinates.
			if (data.RunData[x].map[0]) {
				Q_strncpy(currentMap, data.RunData[x].map, sizeof(currentMap));
				Q_strncpy(thisrun->currentMap, data.RunData[x].map, sizeof(thisrun->currentMap));
			}
		}
		step = x - 1;
	}
	currentStep = &data.RunData[step];//update it to the new step
	//here's where we can get current time: currentStep->tim

	float flYawDelta = .0f, flDistance = .0f;

	if (!Q_strcmp(gpGlobals->mapname.ToCStr(), currentMap))
		if (CBasePlayer *pLp = UTIL_GetLocalPlayer())
			if (GhostEntity *pGhost = thisrun->ent)
			{
				Vector vGhPos = pGhost->GetAbsOrigin();

				QAngle eyeAngles = pLp->EyeAngles();
				QAngle ang;
				VectorAngles(vGhPos - pLp->EyePosition(), ang);

				flYawDelta = AngleNormalize(eyeAngles.y - ang.y);
				flDistance = vGhPos.DistTo(pLp->GetAbsOrigin());
			}

	GhostHud::hud()->UpdateGhost((size_t)thisrun, step, currentMap, flYawDelta, flDistance);

	thisrun->step = step;
	thisrun->startTime = startTime;

	if (step == (runsize - 1)) {//if it's on the last step
		// Ends and DELETES the run, detaching m_pData and removing this
		// entity: nothing of either may be touched after this.
		thisrun->EndRun();
		currentStep = nextStep = NULL;
		return;
	} else {
		nextStep = &data.RunData[step+1];
	}
}
//-----------------------------------------------------------------------------
// Purpose: Think function to move the ghost
//-----------------------------------------------------------------------------
void GhostEntity::Think( void )
{
	CBaseAnimating::Think();

	if (Q_strlen(m_gName) == 0) {
		// A run with no runner name has nothing to label or play. End the run
		// itself, not only this entity: the run left behind was respawned by
		// ResetGhosts on every level load, only to end again.
		if (GhostRun* r = GhostEngine::getEngine()->getRun(this))
			r->EndRun();
		else
			EndRun();
		return;
	}

	// Just the text. Whether it is drawn - in view, close enough, not
	// being watched through - is decided by the client that draws it.
	SetGhostLabel(m_gName);
	updateStep();
	// updateStep ends the run on its last sample and removes this entity.
	// Going on into HandleGhost re-spawned it (its old !isActive branch), which
	// created a fresh env_spritetrail that nothing ever removed.
	if (!isActive || IsMarkedForDeletion())
		return;
	HandleGhost();
	if (!isActive || IsMarkedForDeletion())
		return;
	SetNextThink( gpGlobals->curtime + 0.01f );
}

void GhostEntity::HandleGhost() {
	if (currentStep == NULL) {
		// Out of samples: retire the run (or at least this entity, if no run
		// owns it any more - getRun used to be dereferenced unchecked here).
		if (GhostRun* r = GhostEngine::getEngine()->getRun(this))
			r->EndRun();
		else
			EndRun();
		return;
	}
	if (nextStep != NULL) {
		if (Q_strcmp(STRING(gpGlobals->mapname), currentMap) != 0) {
			if (!IsEffectActive(EF_NODRAW)) AddEffects(EF_NODRAW);
			DropHeldProp();	// don't leave a mirror prop hovering behind
			return;
		}
		if (IsEffectActive(EF_NODRAW)) {
			RemoveEffects(EF_NODRAW);
			// It was elsewhere until now (another map, not placed yet): appear
			// at the new spot instead of sliding there from the old one.
			IncrementInterpolationFrame();
		}
		SetGhostWeapon(currentStep->weapon);
		SetGhostStats(currentStep->hp, currentStep->armor, currentStep->clip, currentStep->ammo);
		SetGhostKeys(currentStep->keys);
		if (Q_strcmp(currentStep->map, nextStep->map) == 0) {
			//interpolate position
			float x = currentStep->x;
			float y = currentStep->y;
			float z = currentStep->z;
			float yaw = currentStep->yaw;
			if (x == 0.0f) return;
			float x2 = nextStep->x;
			float y2 = nextStep->y;
			float z2 = nextStep->z;
			float yaw2 = nextStep->yaw;
			float t1 = currentStep->tim;
			float t2 = nextStep->tim;
			float dt = t2 - t1;
			if (dt == 0.0f) dt = 0.001f;
			float scalar = ((GhostEngine::GetPlayTime() - startTime) - t1) / dt;
			// Interpolate between the two samples, never beyond them. Unclamped,
			// a clock that ran backwards (or a zero-length step) threw the ghost,
			// its held prop and a first-person spectator's camera far off the path.
			scalar = clamp(scalar, 0.0f, 1.0f);
			float xfinal = x + (scalar * (x2 - x));
			float yfinal = y + (scalar * (y2 - y));
			float zfinal = z + (scalar * (z2 - z));
			// Interpolate yaw along the SHORTEST arc. Raw yaw2-yaw whips the
			// long way round when the recording crosses +-180 (a fast strafe
			// flick), which in first-person spectate looked like the camera
			// teleporting for a frame.
			float yawfinal = yaw + (scalar * AngleDiff(yaw2, yaw));
			SetAbsOrigin(Vector(xfinal, yfinal, zfinal));
			SetAbsAngles(QAngle(0, yawfinal, 0));
			// View pitch for the first-person spectator camera (v0x04+ runs;
			// zero in older files). The body stays yaw-only above.
			SetGhostEyePitch(currentStep->pitch + (scalar * (nextStep->pitch - currentStep->pitch)));
			// Eye height (duck state, v0x07+): interpolated so the
			// first-person camera slides down/up like a real crouch.
			SetGhostEyeZ((float)currentStep->eyeZ + scalar * ((float)nextStep->eyeZ - (float)currentStep->eyeZ));
			// 2D speed between the two recorded steps = the runner's UPS.
			SetGhostSpeed(sqrtf((x2 - x) * (x2 - x) + (y2 - y) * (y2 - y)) / dt);
			// +use held prop playback: interpolate its spot when both
			// steps carry the same prop, else use the current step's.
			// bExact - these positions are frame-perfect already, easing
			// on top would trail the prop behind the ghost ("prop ping").
			if (currentStep->heldModel[0]) {
				Vector hp(currentStep->heldX, currentStep->heldY, currentStep->heldZ);
				QAngle ha(currentStep->heldPitch, currentStep->heldYaw, currentStep->heldRoll);
				if (nextStep->heldModel[0] && !Q_stricmp(currentStep->heldModel, nextStep->heldModel)) {
					hp.x += scalar * (nextStep->heldX - currentStep->heldX);
					hp.y += scalar * (nextStep->heldY - currentStep->heldY);
					hp.z += scalar * (nextStep->heldZ - currentStep->heldZ);
					// Shortest-arc angle interpolation, same as the body yaw.
					ha.x += scalar * AngleDiff(nextStep->heldPitch, currentStep->heldPitch);
					ha.y += scalar * AngleDiff(nextStep->heldYaw, currentStep->heldYaw);
					ha.z += scalar * AngleDiff(nextStep->heldRoll, currentStep->heldRoll);
				}
				UpdateHeldProp(currentStep->heldModel, hp, ha, true);
			} else {
				DropHeldProp();
			}
		} else {//set it to the last position before it updates to the next map
			// A sample that carries a map name follows a load or level change:
			// the runner teleported. Snap to it once instead of letting the
			// client interpolate across the jump.
			if (currentStep->map[0] && m_iLastSnapStep != step) {
				IncrementInterpolationFrame();
				m_iLastSnapStep = step;
			}
			SetAbsOrigin(Vector(currentStep->x, currentStep->y, currentStep->z));
			SetAbsAngles(QAngle(0, currentStep->yaw, 0));
			SetGhostEyePitch(currentStep->pitch);
			SetGhostEyeZ((float)currentStep->eyeZ);
			SetGhostSpeed(0.0f);
			DropHeldProp();
		}
	}
}

void GhostEntity::SetGhostName(const char * newname) {
	if (newname) {
		Q_strncpy(m_gName, newname, sizeof(m_gName));
	}
}

void GhostEntity::SetGhostModel(const char * newmodel) {
	if (newmodel) {
		Q_strncpy(m_gModel, GhostModelPathOrDefault(newmodel), sizeof(m_gModel));
		PrecacheModel(m_gModel);
		SetModel(m_gModel);
	}
}

void GhostEntity::EndRun() {
	// TICK_NEVER_THINK, not 0: a think time of 0 means "next frame".
	SetNextThink(TICK_NEVER_THINK);
	if (CBaseEntity* pTrail = trail.Get())
		UTIL_Remove(pTrail);
	trail = NULL;
	Remove();
	isActive = false;
}

// Detach only: the data belongs to the GhostRun (see m_pData).
void GhostEntity::clearRunData() {
	m_pData = NULL;
	currentStep = NULL;
	nextStep = NULL;
}
