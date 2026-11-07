//==== Half-Life 2 with GoldSrc Movement: true HL1 movement for Source SDK 2013 ====//
//
// Purpose: HL1's camera and view-model bob for -truehl1 (client). Ported
//			from the HL1 SDK cl_dll/view.cpp
//			(ValveSoftware/halflife, master):
//			  V_CalcBob			-> TrueHL1_CalcBob (as in master, with its
//									Quakeworld bob time)
//			  V_CalcRoll		-> TrueHL1_CalcRoll
//			  V_CalcNormalRefdef: the camera's bob, V_CalcViewRoll and the
//									stair-step smoothing -> TrueHL1_ApplyView;
//									the gun placement (with V_CalcGunAngle)
//									-> TrueHL1_ApplyViewModel
//			HL1's cvars are the fixed TrueHL1::k* values (truehl1.h): cl_bob 0.01,
//			cl_bobcycle 0.8, cl_bobup 0.5, movevars rollangle 2 / rollspeed 200.
//			This is the camera of the original (WON) Half-Life, as the SDK has it: the
//			view rolls when strafing and the gun tilts with the bob. Later Steam builds
//			of HL1 dropped both (community restorations and the 2023 update bring them
//			back as options); here they are always on.
//
//			The rest of HL1's refdef is Source's own and stays: the punch
//			(HL1's linear PM_DropPunchAngle decay is already in m_vecPunchAngle,
//			the movement keeps it there) and the shake are added once by
//			CBasePlayer::CalcPlayerView after TrueHL1_ApplyView; the eye height
//			(64 standing, 30 ducked, HL1's view_ofs lerp in between) is the
//			view offset the movement writes; the pitch drift is CViewRender::
//			DriftPitch. Not ported: the GoldSrc renderer workarounds (the 1/32
//			nudge off node lines, the water-surface waterOffset, the viewsize
//			fudge of the gun), V_AddIdle (v_idlescale is 0 outside TFC's
//			concussion), HL1's dead-view roll of 80 (HL2's death view stays),
//			and the multiplayer cl_vsmoothing.
//
//			Half-Life 1 SDK code (cl_dll/view.cpp):
//			Copyright (c) 1996-2002, Valve LLC. All rights reserved.
//			This product contains software technology licensed from Id
//			Software, Inc. ("Id Technology"). Id Technology (c) 1996 Id
//			Software, Inc. All Rights Reserved.
//			Used and distributed for free under the Half-Life 1 SDK license,
//			shared/truehl1/hl1sdk/LICENSE-HL1-SDK.txt.
//
//=============================================================================//
#include "cbase.h"
#include "truehl1_view.h"
#include "truehl1/truehl1.h"
#include "c_baseplayer.h"
#include "baseviewmodel_shared.h"
#include "igamesystem.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ConVar fov_desired;	// clientmode_hlnormal.cpp: the player's base FOV, default 90 under -truehl1 (the dev print)

static ConVar gh_truehl1_viewdebug( "gh_truehl1_viewdebug", "0", FCVAR_CHEAT,
	"Dev: print the camera ([TH1V]: -truehl1 bob, roll, eye height, stair offset, punch) and the view model ([TH1VM]) every frame." );

// What TrueHL1_ApplyView did on this frame. HL1 keeps it in V_CalcNormalRefdef's locals:
// the gun is placed in the same function, from simorg + viewheight and cl_viewangles, before
// the camera's own bob, roll and punch. Here the view model is placed later, from the finished
// camera (CBaseViewModel::CalcViewModelView), so it takes those back.
static int		s_nViewFrame = -1;		// gpGlobals->framecount of the last TrueHL1_ApplyView
static float	s_flViewBob;			// V_CalcBob; also HL1's value in the air (the last one)
static float	s_flViewRoll;			// V_CalcViewRoll
static float	s_flViewStair;			// the stair-step smoothing offset on the eye z
static QAngle	s_angViewPunch;			// the punch CalcPlayerView adds after TrueHL1_ApplyView
static QAngle	s_angViewAngles;		// the player's view angles (HL1 cl_viewangles)
static bool		s_bViewOnGround;
static bool		s_bViewSmoothing;

// V_CalcBob's bob time (static double bobtime there), here for the dev print.
static double	bobtime;

// Level inits seen (CTrueHL1ViewSystem at the end). HL1 keeps the state of V_CalcBob and of the
// stair-step smoothing in statics for the whole process; here both start over on a new level or a
// load, where the player's position and the game time jump.
static int		s_nViewLevel;

//-----------------------------------------------------------------------------
// HL1 SDK cl_dll/view.cpp V_CalcBob.
// pparams->time = time, pparams->frametime = gpGlobals->frametime, pparams->simvel =
// velocity. HL1 also returns the old value when pparams->onground == -1: the caller does not
// call this in the air (TrueHL1_ApplyView), which is the same: the bob time does not advance
// and the bob keeps its last value.
//-----------------------------------------------------------------------------
// Quakeworld bob code, this fixes jitters in the mutliplayer since the clock (pparams->time) isn't quite linear
float TrueHL1_CalcBob( float time, const Vector &velocity )
{
	static	float	bob;
	float	cycle;
	static float	lasttime;
	Vector	vel;

	static int		level = -1;	// not HL1: start over on a new level (s_nViewLevel)
	if ( level != s_nViewLevel )
	{
		level = s_nViewLevel;
		bob = 0;
		lasttime = 0;
		bobtime = 0;
	}

	if ( time == lasttime )
	{
		// just use old value
		return bob;
	}

	lasttime = time;

	bobtime += gpGlobals->frametime;
	cycle = bobtime - (int)( bobtime / TrueHL1::kBobCycle ) * TrueHL1::kBobCycle;
	cycle /= TrueHL1::kBobCycle;

	if ( cycle < TrueHL1::kBobUp )
	{
		cycle = M_PI * cycle / TrueHL1::kBobUp;
	}
	else
	{
		cycle = M_PI + M_PI * ( cycle - TrueHL1::kBobUp )/( 1.0 - TrueHL1::kBobUp );
	}

	// bob is proportional to simulated velocity in the xy plane
	// (don't count Z, or jumping messes it up)
	VectorCopy( velocity, vel );
	vel[2] = 0;

	bob = sqrt( vel[0] * vel[0] + vel[1] * vel[1] ) * TrueHL1::kBob;
	bob = bob * 0.3 + bob * 0.7 * sin(cycle);
	bob = MIN( bob, 4.0f );
	bob = MAX( bob, -7.0f );
	return bob;
}

//-----------------------------------------------------------------------------
// HL1 SDK cl_dll/view.cpp V_CalcRoll ("Used by view and sv_user"), with the movevars
// rollangle / rollspeed of HL1: 2 / 200.
//-----------------------------------------------------------------------------
float TrueHL1_CalcRoll( const QAngle &angles, const Vector &velocity )
{
	float	sign;
	float	side;
	float	value;
	Vector	forward, right, up;

	AngleVectors ( angles, &forward, &right, &up );

	side = DotProduct (velocity, right);
	sign = side < 0 ? -1 : 1;
	side = fabs( side );

	value = TrueHL1::kRollAngle;
	if (side < TrueHL1::kRollSpeed)
	{
		side = side * value / TrueHL1::kRollSpeed;
	}
	else
	{
		side = value;
	}
	return side * sign;
}

//-----------------------------------------------------------------------------
// HL1 SDK cl_dll/view.cpp V_CalcNormalRefdef, the parts that move the camera: the bob
// (vieworg[2] += bob), V_CalcViewRoll and the stair-step smoothing.
//
// HL1's ref_params here: time / frametime are the client clock, simvel the player's velocity,
// onground the ground entity. simorg is HL1's origin, the hull centre: the (interpolated) feet
// plus C_BasePlayer::TrueHL1HullOffset (36 standing, 18 ducked, over the feet's ticks), so
// a ground unduck, whose centre rises 18, is smoothed as in HL1. smoothing is HL1's flag for a
// view carried by a mover: the ground entity moves (not MOVETYPE_NONE, as Source's own
// SmoothViewOnStairs decides). The roll uses the player's view angles for viewentity->angles:
// with no roll, only the yaw turns the right vector.
//-----------------------------------------------------------------------------
void TrueHL1_ApplyView( C_BasePlayer *p, Vector &eyeOrigin, QAngle &eyeAngles )
{
	static float oldz = 0;
	static float lasttime;

	const float time = gpGlobals->curtime;
	const Vector &simvel = p->GetAbsVelocity();
	const float simz = p->GetAbsOrigin().z + p->TrueHL1HullOffset();
	C_BaseEntity *pGround = p->GetGroundEntity();
	const bool onground = ( pGround != NULL );
	const bool smoothing = onground && pGround->GetMoveType() != MOVETYPE_NONE;

	// Not HL1: a new level or a load starts the stair smoothing from this eye, and the bob kept for
	// the air from 0 (V_CalcBob's own state starts over in TrueHL1_CalcBob).
	static int level = -1;
	if ( level != s_nViewLevel )
	{
		level = s_nViewLevel;
		oldz = simz;
		lasttime = time;
		s_flViewBob = 0.0f;
	}

	s_angViewAngles = eyeAngles;

	// bob = V_CalcBob ( pparams ): in the air (onground == -1) the old value.
	float bob = s_flViewBob;
	if ( onground )
	{
		bob = TrueHL1_CalcBob( time, simvel );
	}

	// refresh position
	eyeOrigin[2] += ( bob );

	// V_CalcViewRoll: Roll is induced by movement and damage
	float side = TrueHL1_CalcRoll( eyeAngles, simvel );
	eyeAngles[ROLL] += side;

	// smooth out stair step ups
	float stair = 0.0f;
	if ( !smoothing && onground && simz - oldz > 0)
	{
		float steptime;

		steptime = time - lasttime;
		if (steptime < 0)
	//FIXME		I_Error ("steptime < 0");
		{
			// HL1 stops with an error here. Game time goes back on a load or a level change: that
			// is a discontinuity, not a step up, so the smoothing starts from the new eye.
			oldz = simz;
			steptime = 0;
		}

		oldz += steptime * 150;
		if (oldz > simz)
			oldz = simz;
		if (simz - oldz > 18)
			oldz = simz- 18;
		stair = oldz - simz;
		eyeOrigin[2] += stair;		// HL1: vieworg[2] and view->origin[2]; the gun starts from this eye
	}
	else
	{
		oldz = simz;
	}

	lasttime = time;

	s_nViewFrame		= gpGlobals->framecount;
	s_flViewBob			= bob;
	s_flViewRoll		= side;
	s_flViewStair		= stair;
	s_angViewPunch		= p->GetPunchAngle();
	s_bViewOnGround		= onground;
	s_bViewSmoothing	= smoothing;
}

//-----------------------------------------------------------------------------
// HL1 SDK cl_dll/view.cpp V_CalcNormalRefdef (with V_CalcGunAngle): the gun placement.
// origin / angles come in as the finished camera; HL1 builds the gun from simorg + viewheight
// (the stair offset is on both, the camera's vieworg[2] += bob is not) and from cl_viewangles
// (V_CalcViewRoll and the punch go on pparams->viewangles after the gun is placed), so those
// are taken back first. Without a camera from TrueHL1_ApplyView on this frame (a vehicle, an
// observer view) there is nothing to take back and no bob: the gun gets no bob and no tilt, only
// HL1's push of 1 unit down (origin[2] -= 1 below), which HL1 applies to every gun.
//-----------------------------------------------------------------------------
void TrueHL1_ApplyViewModel( Vector &origin, QAngle &angles )
{
	float bob = 0.0f;
	if ( s_nViewFrame == gpGlobals->framecount )
	{
		bob = s_flViewBob;
		origin[2] -= bob;
		angles -= s_angViewPunch;
		angles[ROLL] -= s_flViewRoll;
	}

	Vector forward;
	AngleVectors( angles, &forward );	// pparams->forward: AngleVectors( cl_viewangles )

	for ( int i = 0; i < 3; i++ )
	{
		origin[ i ] += bob * 0.4 * forward[ i ];
	}
	origin[2] += bob;

	// throw in a little tilt.
	angles[YAW]   -= bob * 0.5;
	angles[ROLL]  -= bob * 1;
	// HL1: view->angles[PITCH] -= bob * 0.3. That is GoldSrc's studio-model pitch, which is
	// drawn negated (cl_dll/StudioModelRenderer.cpp StudioSetUpTransform: angles[PITCH] =
	// -angles[PITCH]; V_CalcGunAngle gives the gun -viewangles[PITCH] for it): on screen the
	// gun pitches down as it bobs up. Source draws model angles as they are, hence +=.
	angles[PITCH] += bob * 0.3;

	// pushing the view origin down off of the same X/Z plane as the ent's origin will give the
	// gun a very nice 'shifting' effect when the player looks up/down. If there is a problem
	// with view model distortion, this may be a cause. (SJB).
	origin[2] -= 1;

	// Not ported: "fudge position around to keep amount of weapon visible roughly equal with
	// different FOV" (+1 / +2 / +1 / +0.5 z at scr_viewsize 110 / 100 / 90 / 80). Source has no
	// scr_viewsize; its view model has its own FOV (viewmodel_fov).
}

//-----------------------------------------------------------------------------
// Dev prints (gh_truehl1_viewdebug 1).
//-----------------------------------------------------------------------------
void TrueHL1_DebugView( C_BasePlayer *p, const Vector &eyeOrigin, const QAngle &eyeAngles )
{
	if ( !gh_truehl1_viewdebug.GetBool() || s_nViewFrame != gpGlobals->framecount )
		return;

	const Vector &vel = p->GetAbsVelocity();
	const Vector &org = p->GetAbsOrigin();
	// fov = the player's FOV now (zooms included), dfov = its default (the server's m_iDefaultFOV),
	// cfov = the client's fov_desired (default 90 under -truehl1, clientmode_hlnormal.cpp).
	Msg( "[TH1V] fc=%d t=%.6f ft=%.6f og=%d sm=%d fl=%d vel=%.4f %.4f %.4f org=%.4f %.4f %.4f hull=%.4f vofs=%.4f "
		 "ain=%.4f %.4f %.4f bt=%.6f bob=%.6f roll=%.6f stair=%.6f punch=%.4f %.4f %.4f "
		 "eye=%.4f %.4f %.4f ang=%.4f %.4f %.4f fov=%d dfov=%d cfov=%s\n",
		 gpGlobals->framecount, gpGlobals->curtime, gpGlobals->frametime, s_bViewOnGround ? 1 : 0,
		 s_bViewSmoothing ? 1 : 0, ( p->GetFlags() & FL_DUCKING ) ? 1 : 0,
		 vel.x, vel.y, vel.z, org.x, org.y, org.z, p->TrueHL1HullOffset(), p->GetViewOffset().z,
		 s_angViewAngles.x, s_angViewAngles.y, s_angViewAngles.z, bobtime, s_flViewBob, s_flViewRoll,
		 s_flViewStair, s_angViewPunch.x, s_angViewPunch.y, s_angViewPunch.z,
		 eyeOrigin.x, eyeOrigin.y, eyeOrigin.z, eyeAngles.x, eyeAngles.y, eyeAngles.z,
		 (int)p->GetFOV(), (int)p->GetDefaultFOV(), fov_desired.GetString() );	// GetFOV() is a float
}

void TrueHL1_DebugViewModel( C_BaseViewModel *vm, const Vector &eyeOrigin, const QAngle &eyeAngles,
	const Vector &vmOrigin, const QAngle &vmAngles )
{
	if ( !gh_truehl1_viewdebug.GetBool() || vm->ViewModelIndex() != 0 )
		return;

	Msg( "[TH1VM] fc=%d th1=%d in=%.4f %.4f %.4f %.4f %.4f %.4f out=%.4f %.4f %.4f %.4f %.4f %.4f\n",
		 gpGlobals->framecount, TrueHL1_Active() ? 1 : 0,
		 eyeOrigin.x, eyeOrigin.y, eyeOrigin.z, eyeAngles.x, eyeAngles.y, eyeAngles.z,
		 vmOrigin.x, vmOrigin.y, vmOrigin.z, vmAngles.x, vmAngles.y, vmAngles.z );
}

//-----------------------------------------------------------------------------
// Counts level inits (a map, a changelevel, a load) for the start-over above.
//-----------------------------------------------------------------------------
class CTrueHL1ViewSystem : public CAutoGameSystem
{
public:
	CTrueHL1ViewSystem() : CAutoGameSystem( "TrueHL1ViewSystem" ) {}
	virtual void LevelInitPreEntity() { s_nViewLevel++; }
};
static CTrueHL1ViewSystem s_TrueHL1ViewSystem;
