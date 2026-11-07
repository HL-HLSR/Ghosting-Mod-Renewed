//==== Half-Life 2 with GoldSrc Movement: true HL1 movement for Source SDK 2013 ====//
//
// Purpose: HL1 fall damage for -truehl1. In HL1 the damage is game code, not
//			part of pm_shared: CBasePlayer::PreThink remembers how fast the
//			player is falling and CBasePlayer::PostThink applies the damage on
//			the tick the player is on the ground again.
//
//			With -truehl1 the adapter replaces CHL2GameMovement::PlayerMove, so
//			Source's CGameMovement::CheckFalling and MoveHelper()->
//			PlayerFallingDamage are never reached. This file is that code.
//
//			What is not here: the landing punch and the pl_fallpain sound come
//			from pm_shared's PM_CheckFalling (through the adapter), and the
//			body splat of a fatal fall comes from HL2's death sound.
//
//			The damage goes through TakeDamage, so HL2 rules still apply:
//			CHL2_Player::OnTakeDamage (the IgnoreFallDamage inputs of map
//			logic) and Source's whole-point health with the fractional damage
//			accumulator (the integer part is applied now, the fraction is kept
//			until it adds up to 1). Neither skill level nor armor changes
//			DMG_FALL in HL2 (CHalfLife2::AdjustPlayerDamageTaken, CBasePlayer::
//			OnTakeDamage_Alive).
//
//=============================================================================//
#include "cbase.h"
#include "hl2_player.h"
#include "truehl1/truehl1.h"
#include "soundent.h"
#include "world.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// HL1 CBasePlayer::PreThink: while the player is not on the ground the fall speed
// follows the downward velocity. On the ground the value is left alone for
// PostThink to use (it is zeroed there).
void TrueHL1_PreThink( CHL2_Player *pPlayer )
{
	if ( !( pPlayer->GetFlags() & FL_ONGROUND ) )
		pPlayer->m_flTrueHL1FallVelocity = -pPlayer->GetAbsVelocity().z;
}

// HL1 CBasePlayer::PostThink, the landing part. It runs after the movement of the
// same command, so FL_ONGROUND is the movement's result: the tick the player
// lands is the tick whose PreThink saw the fall speed.
void TrueHL1_PostThink( CHL2_Player *pPlayer )
{
	if ( !( pPlayer->GetFlags() & FL_ONGROUND ) )
		return;

	float flFall = pPlayer->m_flTrueHL1FallVelocity;

	if ( pPlayer->IsAlive() && pPlayer->GetHealth() > 0 )
	{
		if ( flFall >= TrueHL1::kFallPunchThreshold )
		{
			// Landing in water (HL1: watertype == CONTENTS_WATER) is soft.
			if ( !( pPlayer->GetWaterType() & CONTENTS_WATER ) && flFall > TrueHL1::kSafeFallSpeed )
			{
				// HL1 CHalfLifeRules::FlPlayerFallDamage: the speed beyond the safe one,
				// scaled so that the fatal speed (1024) deals 100. HL1 subtracts in
				// place, so the landing sound below sees the reduced speed as well.
				flFall -= TrueHL1::kSafeFallSpeed;
				const float flDamage = flFall * TrueHL1::kFallDamageScale;

				// HL1 plays common/bodysplat.wav on the item channel here when the damage
				// exceeds the health. HL2 content does not have that file, and HL2's own
				// CBasePlayer::DeathSound already plays its replacement, Player.FallGib
				// (physics/body/body_medium_break2.wav, CHAN_ITEM), when a DMG_FALL kills.
				// damage > health always kills (the integer part of the damage is at least
				// the whole-point health), so TakeDamage below produces the splat, once. Playing
				// it here as well would start the same sound twice, and it would also splat
				// when map logic (IgnoreFallDamage) or god mode makes the fall harmless.
				if ( flDamage > 0 )
				{
					// CBasePlayer::OnTakeDamage_Alive knocks a walking player away from the
					// inflictor (here the world's origin), by up to 1000 u/s. In stock HL2 the
					// movement code overwrote that impulse in the same tick (CheckFalling runs
					// inside the move), but PostThink runs after it, so the push would stay.
					// HL1 passes no inflictor and a fall pushes nothing: put the velocity back.
					const Vector vecVelocity = pPlayer->GetAbsVelocity();

					pPlayer->TakeDamage( CTakeDamageInfo( GetWorldEntity(), GetWorldEntity(), flDamage, DMG_FALL ) );

					pPlayer->SetAbsVelocity( vecVelocity );

					// HL1 takes the pitch kick of the damage off again (the roll of the landing,
					// from pm_shared, stays). The velocity half is needed too: the movement folds
					// m_vecPunchAngleVel into the angle and clears it, but only within its own
					// tick, and CBasePlayer::PostThink's ItemPostFrame runs after that and before
					// this, so a weapon's ViewPunch of this tick waits there for the next tick's
					// fold. HL1's pev->punchangle.x = 0 here takes such a kick off as well (HL1's
					// PostThink fires the weapons first too).
					pPlayer->m_Local.m_vecPunchAngle.SetX( 0 );
					pPlayer->m_Local.m_vecPunchAngleVel.SetX( 0 );
				}
			}
		}

		// A landing that was heard: monsters in range (the volume is the radius) get a
		// player sound. HL1 only does this in single player, and the HL2 campaign is single player.
		if ( flFall > 64.0f )
			CSoundEnt::InsertSound( SOUND_PLAYER, pPlayer->GetAbsOrigin(), (int)flFall, 0.2f, pPlayer );
	}

	pPlayer->m_flTrueHL1FallVelocity = 0.0f;
}
