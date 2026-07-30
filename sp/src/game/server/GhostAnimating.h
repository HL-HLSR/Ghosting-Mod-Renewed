#pragma once
#include "cbase.h"

// Networked base for ghost entities (solo GhostEntity + GhostOnlineEntity).
// Plain CBaseAnimating gives the client no way to know where the ghost is
// looking vertically or what it is holding, so first-person spectating stared
// out of the ghost's feet with no pitch. This base adds a small send table:
//  - m_flGhostEyePitch: the recorded/received view pitch (the model itself
//    stays yaw-only - pitching the body would tilt the whole player model);
//  - m_iGhostWeapon: compact weapon id (see ghost_weapons.h) for the spectator
//    HUD label and the first-person spectator viewmodel (GhostEngine.cpp).
// The client receives these through C_GhostAnimating (GhostClient.cpp).
class CGhostAnimating : public CBaseAnimating
{
	DECLARE_CLASS( CGhostAnimating, CBaseAnimating );
	DECLARE_SERVERCLASS();
public:
	CGhostAnimating();

	void SetGhostEyePitch( float flPitch ) { m_flGhostEyePitch = flPitch; }
	// Eye height over the origin (follows the duck transition, standing = 64).
	// The first-person spectator camera uses it so crouching is visible.
	void SetGhostEyeZ( float flEyeZ ) { m_flGhostEyeZ = flEyeZ; }
	float GetGhostEyeZ() const { return m_flGhostEyeZ; }
	// Updates the networked weapon id (clamped to the ghost_weapons.h table).
	void SetGhostWeapon( int iWeapon );
	int GetGhostWeapon() const { return m_iGhostWeapon; }
	// Player stats shown by the spectator HUD (-1 = unknown/none). Also detects
	// shots (clip/reserve dropping on the same weapon) and fires the
	// first-person shooting illusion via GhostSpec_OnGhostFired.
	void SetGhostStats( int hp, int armor, int clip, int ammo );
	// 2D speed (UPS) shown over the spectator's bottom bar in first person.
	void SetGhostSpeed( float flSpeed ) { m_flGhostSpeed = flSpeed; }

	// +use held prop mirror: show the prop_physics the ghost's player is
	// carrying, tinted/translucent like the ghost itself. Call every data step
	// while holding. bExact = the caller already interpolated the exact position
	// for this frame (recorded playback) - take it verbatim; otherwise the
	// mirror eases toward it (online, where updates arrive at packet rate).
	void UpdateHeldProp( const char* model, const Vector& pos, const QAngle& ang, bool bExact = false );
	// Released (or no held data this step): short fall + fade-out. A re-pickup
	// of the same model during the fall cancels it (anti +use-spam, no stacking).
	void DropHeldProp();
	// Take the mirror away at once, no fall and no fade. For the paths where the
	// ghost is being cleared administratively (disconnect, level-init cleanup):
	// there the falling copy is not an effect anyone asked for, just another
	// entity with no owner.
	void RemoveHeldPropNow();

	virtual void UpdateOnRemove();

private:
	CNetworkVar( float, m_flGhostEyePitch );
	CNetworkVar( float, m_flGhostEyeZ );
	CNetworkVar( int, m_iGhostWeapon );
	CNetworkVar( int, m_iGhostHealth );
	CNetworkVar( int, m_iGhostArmor );
	CNetworkVar( int, m_iGhostClip );
	CNetworkVar( int, m_iGhostAmmo );
	CNetworkVar( float, m_flGhostSpeed );
	int m_iStatsWeapon;	// weapon the last stats belonged to (shot detection guard)
	EHANDLE m_hHeldProp;		// mirror entity of the carried prop (may be mid-drop)
	char m_szHeldModel[64];		// model on that mirror entity
};

// True when the local player is watching `ent` through its eyes (OBS_MODE_IN_EYE).
// Both ghost types use it to skip their floating name label - it would sit right
// inside the spectator camera. Defined in GhostEntity.cpp.
bool GhostSpec_LocalPlayerInEyeOf( CBaseEntity *ent );

// Called by SetGhostStats when the ghost's clip/reserve dropped = it fired.
// Plays the weapon's sound + viewmodel attack anim for a first-person
// spectator watching this ghost. Defined in GhostEngine.cpp.
void GhostSpec_OnGhostFired( CGhostAnimating *gh );
