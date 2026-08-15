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
// Longest floating name that travels to the client. Nicks are already wider
// than this in places (m_gName is 256, GhostOnlineRun::ghostName is 512), but a
// name that needs more than this on screen is unreadable anyway, and every byte
// here rides in the entity's snapshot.
#define GHOST_LABEL_LENGTH 64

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
	// The floating name drawn over the ghost, status suffix included ("nick",
	// "nick [paused]"). The client draws it now: this used to be a server debug
	// overlay pinned to the collision centre, which meant no font, no colour, no
	// toggle, and a position sampled on the server tick while the model on screen
	// is interpolated - so the name trailed behind the thing it was naming.
	// Whether it is visible at all is the client's call (out of view, too far,
	// watched through its own eyes), so this only carries the text.
	void SetGhostLabel( const char* pszLabel );
	// Keys the ghost was holding this step (GhostKeyBit_t, ghost_keys.h). Feeds
	// the key panel of whoever is watching through its eyes - which until now
	// kept showing the spectator's own keys, i.e. their free-camera steering.
	// Also drives the first-person firing illusion for shots the ammo counters
	// cannot see - secondary fire and melee. Call it after SetGhostStats, so the
	// clip it checks belongs to this step.
	void SetGhostKeys( int nKeys );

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

	virtual void Precache();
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
	CNetworkString( m_szGhostLabel, GHOST_LABEL_LENGTH );
	CNetworkVar( int, m_iGhostKeys );
	int m_iStatsWeapon;	// weapon the last stats belonged to (shot detection guard)
	EHANDLE m_hHeldProp;		// mirror entity of the carried prop (may be mid-drop)
	char m_szHeldModel[64];		// model on that mirror entity
};

// What the ghost just did with its weapon, for the first-person illusion.
enum GhostVmAction_t
{
	GHOST_VM_PRIMARY = 0,
	GHOST_VM_SECONDARY,
	GHOST_VM_RELOAD,
};

// Called when the watched data says the ghost acted: its clip/reserve moved
// (SetGhostStats), or it pressed a button for something no counter records
// (SetGhostKeys). Plays the weapon sound + viewmodel animation for a
// first-person spectator watching this ghost. Defined in GhostEngine.cpp.
void GhostSpec_OnGhostAction( CGhostAnimating *gh, int nAction );
