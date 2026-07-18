#pragma once
#include "c_baseanimating.h"

// Client side of CGhostAnimating (GhostAnimating.h, server) - the networked
// base both ghost entity types (solo + online) use. Receives the ghost's view
// pitch and weapon id so the first-person spectator camera can look where the
// ghost looks and the spectate HUD can show what it is holding. Also hides the
// ghost's model while the local player watches through its eyes (OBS_MODE_IN_EYE),
// exactly like spectating a player first-person in HL2DM/CSS.
class C_GhostAnimating : public C_BaseAnimating
{
	DECLARE_CLASS( C_GhostAnimating, C_BaseAnimating );
	DECLARE_CLIENTCLASS();
public:
	C_GhostAnimating();

	virtual const QAngle&	EyeAngles();	// (view pitch, model yaw, 0)
	virtual Vector			EyePosition();	// origin + networked eye height (crouch-aware)
	virtual bool			ShouldDraw();
	virtual void			ClientThink();
	virtual void			OnDataChanged( DataUpdateType_t type );

	int GetGhostWeapon() const { return m_iGhostWeapon; }
	// Stats for the first-person spectator HUD (-1 = unknown/none).
	int GetGhostHealth() const { return m_iGhostHealth; }
	int GetGhostArmor() const { return m_iGhostArmor; }
	int GetGhostClip() const { return m_iGhostClip; }
	int GetGhostAmmo() const { return m_iGhostAmmo; }
	// 2D speed (UPS) shown over the spectator bar in first person.
	float GetGhostSpeed() const { return m_flGhostSpeed; }

	// True when the local player is observing this ghost in first person.
	bool IsLocalPlayerWatchingInEye();

private:
	float					m_flGhostEyePitch;
	CInterpolatedVar<float>	m_iv_flGhostEyePitch;
	float					m_flGhostEyeZ;
	CInterpolatedVar<float>	m_iv_flGhostEyeZ;
	int						m_iGhostWeapon;
	int						m_iGhostHealth;
	int						m_iGhostArmor;
	int						m_iGhostClip;
	int						m_iGhostAmmo;
	float					m_flGhostSpeed;
	QAngle					m_angGhostEyeAngles;	// storage for EyeAngles() return-by-ref
	bool					m_bWasFirstPersonHidden;
};
