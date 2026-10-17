#include "cbase.h"
#include "GhostOnlineEntity.h"
#include "GhostEngine.h"
#include "ghosthud.h"
#include "GhostOnlineEngine.h"
#include "GhostOnlineRun.h"
#include "Sprite.h"		// SF_SPRITE_TEMPORARY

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
	// Seed with "now" so a freshly spawned ghost isn't instantly seen as stale.
	m_flLastUpdateTime = Plat_FloatTime();
	currentStep.paused = 0;

	// До первого пакета интерполировать нечего
	m_bHaveSnapshots = false;
	m_nSnaps = 0;
	m_nSnapNewest = 0;
	m_flLastRawRecv = Plat_FloatTime();
	m_flLastRender = 0.0;
	// Значение до того, как измерен реальный интервал: середина между 25 и 50
	// пакетами в секунду, то есть заведомо не хуже любого из них.
	m_flInterpDelay = 0.03f;
}

// How far behind the smoothed packet interval the render point trails as well:
// one 66-tick frame, which is also how long the receive thread naps between
// polls. Late packets within this margin still arrive before they are needed.
static const double GH_INTERP_MARGIN = 0.015;

void GhostOnlineEntity::ResetSnapshots(const Vector& pos, float yaw, double flRecv) {
	m_nSnapNewest = 0;
	m_nSnaps = 1;
	m_Snaps[0].pos = pos;
	m_Snaps[0].yaw = yaw;
	m_Snaps[0].t = flRecv;
	m_flLastRawRecv = flRecv;
	m_bHaveSnapshots = true;
}

void GhostOnlineEntity::PushSnapshot(const Vector& pos, float yaw, double flRecv) {
	if (m_nSnaps <= 0) {
		ResetSnapshots(pos, yaw, flRecv);
		return;
	}

	// Интервал измеряется по факту, а не берётся из настройки: у отправителя
	// может быть другая частота, другой пинг и своя потеря пакетов.
	// Сглаживание нужно, чтобы одна задержавшаяся посылка не растянула
	// отставание для всех последующих. Measured on the raw arrival times.
	const float flGap = (float)(flRecv - m_flLastRawRecv);
	if (flGap > 0.001f && flGap < 0.5f)
		m_flInterpDelay = m_bHaveSnapshots ? (m_flInterpDelay * 0.8f + flGap * 0.2f) : flGap;
	m_flLastRawRecv = flRecv;

	// Two datagrams picked up in one poll of the receive thread carry almost the
	// same stamp, and a zero-length segment is crossed in a single frame - the
	// very jump this buffer is for. Space such a stamp half an interval after the
	// previous one, but never more than one interval past its own arrival, so a
	// burst after a stall cannot push the render point back without limit; the
	// stamps fall back onto the arrival times within a few packets.
	const double flPrev = m_Snaps[m_nSnapNewest].t;
	double t = flPrev + 0.5 * m_flInterpDelay;
	if (t > flRecv + m_flInterpDelay) t = flRecv + m_flInterpDelay;
	if (t < flRecv) t = flRecv;
	if (t < flPrev) t = flPrev;

	m_nSnapNewest = (m_nSnapNewest + 1) % GH_SNAPSHOTS;
	m_Snaps[m_nSnapNewest].pos = pos;
	m_Snaps[m_nSnapNewest].yaw = yaw;
	m_Snaps[m_nSnapNewest].t = t;
	if (m_nSnaps < GH_SNAPSHOTS)
		m_nSnaps++;
	m_bHaveSnapshots = true;
}

void GhostOnlineEntity::SampleSnapshots(double flRenderTime, Vector& pos, float& yaw) const {
	const GhSnapshot_t& newest = m_Snaps[m_nSnapNewest];
	// Пакеты кончились - стоим на последнем известном месте, а не улетаем по
	// инерции в предсказание.
	if (m_nSnaps <= 1 || flRenderTime >= newest.t) {
		pos = newest.pos;
		yaw = newest.yaw;
		return;
	}

	int iLater = m_nSnapNewest;
	for (int k = 1; k < m_nSnaps; k++) {
		const int iEarlier = (m_nSnapNewest - k + GH_SNAPSHOTS) % GH_SNAPSHOTS;
		const GhSnapshot_t& a = m_Snaps[iEarlier];
		if (flRenderTime >= a.t) {
			const GhSnapshot_t& b = m_Snaps[iLater];
			const double flSpan = b.t - a.t;
			float f = (flSpan > 0.0001) ? (float)((flRenderTime - a.t) / flSpan) : 1.0f;
			if (f < 0.0f) f = 0.0f;
			if (f > 1.0f) f = 1.0f;
			pos = a.pos + (b.pos - a.pos) * f;
			// Поворот - по кратчайшей дуге, иначе на переходе через 180
			// градусов призрак крутанулся бы в другую сторону на пол-оборота.
			yaw = AngleNormalize(a.yaw + AngleNormalize(b.yaw - a.yaw) * f);
			return;
		}
		iLater = iEarlier;
	}

	// Older than anything kept (right after a reset, or a long stall): hold the
	// oldest snapshot rather than invent a position before it.
	pos = m_Snaps[iLater].pos;
	yaw = m_Snaps[iLater].yaw;
}

void GhostOnlineEntity::CreateTrail(){
	// One trail per ghost. Spawn runs again on a respawned entity, and a second
	// trail would be an entity nobody owns.
	if (m_hTrail.Get())
		return;
	CBaseEntity *trail = CreateEntityByName("env_spritetrail");
	if (!trail)
		return;
	trail->SetAbsOrigin(GetAbsOrigin());
	trail->SetParent(this);
	// A sprite reports FCAP_DONT_SAVE only when it is flagged temporary. Without
	// this the trail lands in the savegame, gets restored with a parent that no
	// longer exists, and stays on the map as an orphan - one more leaked edict
	// per save/load.
	trail->AddSpawnFlags(SF_SPRITE_TEMPORARY);
	trail->KeyValue("rendermode", "5");
	trail->KeyValue("spritename", "materials/sprites/laser.vmt");
	trail->KeyValue("lifetime", ghostData.trailLength);
	trail->SetRenderColor(ghostData.trailRed, ghostData.trailGreen, ghostData.trailBlue);
	trail->KeyValue("renderamt", "75");
	trail->KeyValue("startwidth", "9.5");
	trail->KeyValue("endwidth", "1.05");
	DispatchSpawn(trail);
	m_hTrail = trail;
}

void GhostOnlineEntity::Think( void )
{
	CBaseAnimating::Think();
	if (Q_strlen(m_gName) > 0) {
		HandleGhost();

		// Положение между двумя снимками, окружающими точку отрисовки, с
		// отставанием на сглаженный интервал пакетов. Скорость движка не
		// используется вовсе: ненулевая скорость заставляет клиент
		// экстраполировать призрак вбок, и когда бегущий игрок останавливается,
		// устаревшая скорость успевает утащить призрак на кадр вперёд, а
		// следующий пакет дёргает его назад.
		if (m_bHaveSnapshots && m_nSnaps > 0) {
			// The render point trails the newest arrival by one smoothed packet
			// interval plus a margin, so the snapshot after it is normally already
			// in the ring. It only ever moves forward: a growing interval
			// estimate must not walk the ghost back along a path already shown.
			double flRender = Plat_FloatTime() - ((double)m_flInterpDelay + GH_INTERP_MARGIN);
			if (flRender < m_flLastRender) flRender = m_flLastRender;
			m_flLastRender = flRender;
			Vector vPos;
			float flYaw = 0.0f;
			SampleSnapshots(flRender, vPos, flYaw);
			SetAbsOrigin(vPos);
			SetAbsAngles(QAngle(0, flYaw, 0));
		}
		SetAbsVelocity(Vector(0, 0, 0));

		// Status label: active -> just the nick; paused/timed-out -> nick + status.
		// A connected client (even paused) keepalives ~every 40ms, so a long gap
		// with no packets means its connection dropped.
		float flSinceUpdate = Plat_FloatTime() - m_flLastUpdateTime;
		bool bTimedOut = (flSinceUpdate > 2.0f);
		const char* status = bTimedOut ? " [timed out]" : (currentStep.paused ? " [paused]" : "");
		if (status[0]) {
			// Trim the nick, never the suffix: the suffix is the reason the
			// label changed at all, and it has to survive a long name.
			char label[GHOST_LABEL_LENGTH];
			int nKeep = GHOST_LABEL_LENGTH - Q_strlen(status) - 1;
			if (nKeep < 1) nKeep = 1;
			Q_snprintf(label, sizeof(label), "%.*s%s", nKeep, m_gName, status);
			SetGhostLabel(label);
		} else {
			SetGhostLabel(m_gName);
		}
	} else {
		Remove();
	}
	SetNextThink( gpGlobals->curtime + 0.01f );
}

void GhostOnlineEntity::UpdateColors(unsigned char gr, unsigned char gg, unsigned char gb,
									 unsigned char tr, unsigned char tg, unsigned char tb) {
	// Kept on the run's own data too: the trail is rebuilt from it on a map
	// change, and a colour that only reached the entity would be undone there.
	ghostData.ghostRed = gr; ghostData.ghostGreen = gg; ghostData.ghostBlue = gb;
	ghostData.trailRed = tr; ghostData.trailGreen = tg; ghostData.trailBlue = tb;

	// Alpha is not touched: it belongs to gh_opacity and to the distance fade,
	// and writing it here would fight both of them.
	SetRenderColor(gr, gg, gb);
	if (CBaseEntity *pTrail = m_hTrail.Get())
		pTrail->SetRenderColor(tr, tg, tb);
}

void GhostOnlineEntity::SetGhostName(const char * newname) {
	if (newname) {
		Q_strncpy(m_gName, newname, sizeof(m_gName));
	}
}

void GhostOnlineEntity::SetGhostModel(const char * newmodel) {
	if (!newmodel)
		return;
	// Spawn() hands over the raw gh_model, which is archived free text of any
	// length. Same rule as GhostModelPathOrDefault (GhostEntity.cpp): only a
	// .mdl path that fits m_gModel, otherwise the default model.
	const int len = Q_strlen(newmodel);
	if (len >= (int)sizeof(m_gModel) || len < 5 || Q_stricmp(newmodel + len - 4, ".mdl") != 0)
		newmodel = gh_model.GetDefault();
	Q_strncpy(m_gModel, newmodel, sizeof(m_gModel));
	PrecacheModel(m_gModel);
	SetModel(m_gModel);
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

		// Hide the model when on a different map, or when race rules say this ghost
		// shouldn't be visible to us (a runner doesn't see spectators). The HUD
		// table row above still updates so map/status stays live either way.
		bool bHide = !sameMap || !GhostOnlineEngine::getEngine()->shouldDrawGhost(run);
		if (bHide) {
			if (!IsEffectActive(EF_NODRAW)) AddEffects(EF_NODRAW);
			DropHeldProp();	// don't leave a mirror prop hovering behind
			return;
		}
		if (IsEffectActive(EF_NODRAW)) RemoveEffects(EF_NODRAW);
	}
}

const char* GhostOnlineEntity::GetGhostModel() {
	return m_gModel;
}

void GhostOnlineEntity::updateStep(OnlineRunLine step) {
	updateStep(step, Plat_FloatTime());
}

void GhostOnlineEntity::updateStep(OnlineRunLine step, double flRecvTime) {
	bool hadStep = (Q_strlen(currentStep.map) > 0);
	// The SENDER stayed on the same map (continuity of their path, not ours).
	bool sameMap = hadStep && (Q_strcmp(currentStep.map, step.map) == 0);
	currentStep = step;
	// Staleness is judged by when we applied it, not when it arrived: lines
	// queued over a level load must not read as "[timed out]" the moment they land.
	m_flLastUpdateTime = Plat_FloatTime();

	// locZ is the player's absolute origin (feet), so aim the model there directly.
	Vector target(step.locX, step.locY, step.locZ);
	// A teleport is a jump between two consecutive packets. Measured from the
	// drawn origin instead, the render delay alone would count as distance, and
	// a fast enough runner would be "teleported" on every packet.
	const Vector vFrom = (m_nSnaps > 0) ? m_Snaps[m_nSnapNewest].pos : GetAbsOrigin();
	float flError = (target - vFrom).Length();
	const double flNow = flRecvTime;

	// Snap straight to the target when there's nothing to ease from (first packet,
	// map change), when we're a teleport away, or when the sender is paused (pin it
	// exactly). Otherwise Think() walks the origin through the snapshot ring.
	if (!hadStep || !sameMap || flError > 128.0f || step.paused) {
		// Teleport hint: don't let the client interpolate across the jump.
		if (flError > 128.0f)
			IncrementInterpolationFrame();
		// Интерполировать через прыжок нечего: в буфере остаётся одна новая точка.
		ResetSnapshots(target, step.yaw, flNow);
		SetAbsOrigin(target);
		// Face the ghost the way the player was looking (yaw only; pitching the
		// body would tilt the model).
		SetAbsAngles(QAngle(0, step.yaw, 0));
	} else {
		PushSnapshot(target, step.yaw, flNow);
	}
	// IMPORTANT: the ghost is moved ONLY by repositioning its origin (in Think),
	// never by engine velocity. A non-zero velocity makes the client extrapolate
	// the ghost sideways, so when a moving player stops, the stale velocity drags
	// the ghost off for a frame before the next packet yanks it back = jitter.
	// Keeping velocity at zero removes that entirely.
	SetAbsVelocity(Vector(0, 0, 0));
	// View pitch goes to the client separately for the first-person spectator camera.
	SetGhostEyePitch(step.pitch);
	// Eye height (duck state) - the spectator camera crouches with the sender.
	SetGhostEyeZ(step.eyeZ);
	SetGhostWeapon(step.weapon);
	SetGhostStats((int)step.hp, (int)step.armor, (int)step.clip, (int)step.ammo);
	SetGhostKeys((int)step.keys);
	// 2D speed = the sender's UPS (shown over the spectator's bottom bar).
	SetGhostSpeed(sqrtf(step.velX * step.velX + step.velY * step.velY));
	// +use held prop mirror: follow while carried, fall+fade on release.
	// Only for a ghost we actually draw. The mirror is its own entity, so the
	// ghost's EF_NODRAW does not hide it: one on another map floated at that
	// map's coordinates inside ours, and a race-hidden spectator still showed
	// what they carried. HandleGhost drops it every tick for a hidden ghost;
	// re-attaching it here on every packet made it flicker between drop and carry.
	GhostOnlineEngine* pOnline = GhostOnlineEngine::getEngine();
	const bool bDrawn = (Q_strcmp(STRING(gpGlobals->mapname), step.map) == 0)
		&& pOnline->shouldDrawGhost(pOnline->getRun(this));
	if (step.heldModel[0] && sameMap && bDrawn)
		UpdateHeldProp(step.heldModel, Vector(step.heldX, step.heldY, step.heldZ), QAngle(step.heldPitch, step.heldYaw, step.heldRoll));
	else
		DropHeldProp();
}

void GhostOnlineEntity::StartRun() {
	SetNextThink(gpGlobals->curtime + 0.005f);
}

// Everything this ghost spawned for itself goes with it. Removing the ghost
// alone would already mark its parented children for delete, but the held prop
// detaches first and finishes its fall on its own - fine when a player quits
// mid-game, wrong when we are clearing the map before rebuilding the lobby.
void GhostOnlineEntity::RemoveOwnedEntities() {
	if (CBaseEntity *pTrail = m_hTrail.Get())
		UTIL_Remove(pTrail);
	m_hTrail = NULL;
	RemoveHeldPropNow();
}

void GhostOnlineEntity::UpdateOnRemove() {
	// The base call already marks parented children for delete, but only while
	// they are still parented - and it leaves our handle pointing at an entity
	// that is on its way out. Do it here so every removal path is covered.
	if (CBaseEntity *pTrail = m_hTrail.Get())
		UTIL_Remove(pTrail);
	m_hTrail = NULL;
	BaseClass::UpdateOnRemove();
}

void GhostOnlineEntity::EndRun() {
	SetNextThink(0.0f);
	RemoveOwnedEntities();
	Remove();
	isActive = false;
}