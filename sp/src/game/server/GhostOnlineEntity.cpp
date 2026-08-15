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
	m_vPrevPos = m_vCurPos = GetAbsOrigin();
	m_flPrevYaw = m_flCurYaw = GetAbsAngles().y;
	m_flPrevRecvTime = m_flCurRecvTime = m_flLastUpdateTime;
	// Значение до того, как измерен реальный интервал: середина между 25 и 50
	// пакетами в секунду, то есть заведомо не хуже любого из них.
	m_flInterpDelay = 0.03f;
}

void GhostOnlineEntity::ResetSnapshots(const Vector& pos, float yaw, float flNow) {
	m_vPrevPos = m_vCurPos = pos;
	m_flPrevYaw = m_flCurYaw = yaw;
	m_flPrevRecvTime = m_flCurRecvTime = flNow;
	m_bHaveSnapshots = true;
}

void GhostOnlineEntity::PushSnapshot(const Vector& pos, float yaw, float flNow) {
	// Интервал измеряется по факту, а не берётся из настройки: у отправителя
	// может быть другая частота, другой пинг и своя потеря пакетов.
	// Сглаживание нужно, чтобы одна задержавшаяся посылка не растянула
	// отставание для всех последующих.
	const float flGap = flNow - m_flCurRecvTime;
	if (flGap > 0.001f && flGap < 0.5f)
		m_flInterpDelay = m_bHaveSnapshots ? (m_flInterpDelay * 0.8f + flGap * 0.2f) : flGap;

	m_vPrevPos = m_vCurPos;
	m_flPrevYaw = m_flCurYaw;
	m_flPrevRecvTime = m_flCurRecvTime;

	m_vCurPos = pos;
	m_flCurYaw = yaw;
	m_flCurRecvTime = flNow;
	m_bHaveSnapshots = true;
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

		// Положение между двумя последними снимками, с отставанием ровно в один
		// интервал пакетов. Скорость движка не используется вовсе: ненулевая
		// скорость заставляет клиент экстраполировать призрак вбок, и когда
		// бегущий игрок останавливается, устаревшая скорость успевает утащить
		// призрак на кадр вперёд, а следующий пакет дёргает его назад.
		if (m_bHaveSnapshots) {
			const float flSpan = m_flCurRecvTime - m_flPrevRecvTime;

			// Отставание не может быть больше самого промежутка: иначе точка
			// отрисовки уехала бы раньше предыдущего снимка, то есть назад по
			// уже показанному пути. Так же это само собой обрабатывает пакет,
			// пришедший раньше обычного.
			float flDelay = m_flInterpDelay;
			if (flDelay > flSpan) flDelay = flSpan;

			float t = 1.0f;
			if (flSpan > 0.0001f)
				t = (Plat_FloatTime() - flDelay - m_flPrevRecvTime) / flSpan;
			if (t < 0.0f) t = 0.0f;
			// Пакеты кончились - стоим на последнем известном месте, а не
			// улетаем по инерции в предсказание.
			if (t > 1.0f) t = 1.0f;

			SetAbsOrigin(m_vPrevPos + (m_vCurPos - m_vPrevPos) * t);
			// Поворот - по кратчайшей дуге, иначе на переходе через 180
			// градусов призрак крутанулся бы в другую сторону на пол-оборота.
			SetAbsAngles(QAngle(0, AngleNormalize(m_flPrevYaw + AngleNormalize(m_flCurYaw - m_flPrevYaw) * t), 0));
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
	bool hadStep = (Q_strlen(currentStep.map) > 0);
	bool sameMap = hadStep && (Q_strcmp(currentStep.map, step.map) == 0);
	currentStep = step;
	m_flLastUpdateTime = Plat_FloatTime();

	// locZ is the player's absolute origin (feet), so aim the model there directly.
	Vector target(step.locX, step.locY, step.locZ);
	float flError = (target - GetAbsOrigin()).Length();
	const float flNow = m_flLastUpdateTime;

	// Snap straight to the target when there's nothing to ease from (first packet,
	// map change), when we're a teleport away, or when the sender is paused (pin it
	// exactly). Otherwise Think() walks the origin between the two snapshots.
	if (!hadStep || !sameMap || flError > 128.0f || step.paused) {
		// Teleport hint: don't let the client interpolate across the jump.
		if (flError > 128.0f)
			IncrementInterpolationFrame();
		// Интерполировать через прыжок нечего: обе точки становятся новой.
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
	if (step.heldModel[0] && sameMap)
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