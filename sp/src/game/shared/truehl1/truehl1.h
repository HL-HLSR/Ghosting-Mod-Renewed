//========= True HL1 (GoldSrc) movement for Ghosting Mod 2013 ================//
//
// Purpose: the -truehl1 launch flag and the HL1 constants everything else in
//			shared/truehl1 builds on. Compiled into both client.dll and
//			server.dll, so prediction and the server see the same flag.
//
//=============================================================================//
#ifndef TRUEHL1_H
#define TRUEHL1_H
#ifdef _WIN32
#pragma once
#endif

// True when the process was started with -truehl1. The command line is read
// once (first call) and cached, so this is cheap enough for per-tick use.
bool TrueHL1_Active();

// The hidden replicated cvar _gh_truehl1 (defined in truehl1.cpp, in both
// DLLs) mirrors this flag and cannot be changed from the console. It exists
// so .run files and demos (tracked cvars, GHRD watched cvars) show which
// physics a run used.

// HL1 values (pm_shared.c / the HL1 client). Gathered here so the movement
// adapter, fall damage, camera and input code share one set of numbers.
namespace TrueHL1
{
	// Movement variables (HL1 movevars; not Source cvars).
	const float kGravity			= 800.0f;
	const float kStopSpeed			= 100.0f;
	const float kMaxSpeed			= 320.0f;
	const float kAccelerate			= 10.0f;
	const float kAirAccelerate		= 10.0f;
	const float kWaterAccelerate	= 10.0f;
	const float kFriction			= 4.0f;
	const float kEdgeFriction		= 2.0f;
	const float kWaterFriction		= 1.0f;
	const float kEntGravity			= 1.0f;
	const float kBounce				= 1.0f;
	const float kStepSize			= 18.0f;
	const float kMaxVelocity		= 2000.0f;	// HL1 ships 2000; per-axis clamp, as in pm_shared.c

	// Fall damage.
	const float kSafeFallSpeed		= 580.0f;
	const float kFatalFallSpeed		= 1024.0f;
	const float kFallDamageScale	= 100.0f / ( kFatalFallSpeed - kSafeFallSpeed );	// 100 / 444
	const float kFallPunchThreshold	= 350.0f;

	// Camera and view model (HL1 cl_dll/view.cpp defaults).
	const float kBob				= 0.01f;	// cl_bob
	const float kBobCycle			= 0.8f;		// cl_bobcycle
	const float kBobUp				= 0.5f;		// cl_bobup
	const float kRollAngle			= 2.0f;		// cl_rollangle
	const float kRollSpeed			= 200.0f;	// cl_rollspeed
	const float kStandEyeHeight		= 64.0f;
	const float kDuckEyeHeight		= 30.0f;

	// Input speeds (HL1 cl_forwardspeed etc.).
	const float kForwardSpeed		= 400.0f;
	const float kBackSpeed			= 400.0f;
	const float kSideSpeed			= 400.0f;
	const float kUpSpeed			= 320.0f;
	const float kMoveSpeedKey		= 0.3f;	// +speed = walk (cl_movespeedkey)
}

#endif // TRUEHL1_H
