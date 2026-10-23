//========= True HL1 (GoldSrc) movement for Ghosting Mod 2013 ================//
//
// Purpose: HL1's camera and view-model bob for -truehl1 (client, design spec
//			section 7): V_CalcBob, V_CalcRoll / V_CalcViewRoll, the stair-step
//			smoothing and the gun placement of V_CalcNormalRefdef, ported from
//			the HL1 SDK cl_dll/view.cpp (see truehl1_view.cpp for the notice).
//
//			Only called with -truehl1 (TrueHL1_Active()); without it the camera
//			and the view model are Source's / HL2's, unchanged.
//
//=============================================================================//
#ifndef TRUEHL1_VIEW_H
#define TRUEHL1_VIEW_H
#ifdef _WIN32
#pragma once
#endif

class C_BasePlayer;
class C_BaseViewModel;

// V_CalcBob: the bob for this frame from the client time and the player's velocity (only the
// xy speed counts). Call it on the ground only: in the air HL1 keeps the last value and its
// bob time does not advance (TrueHL1_ApplyView does that). A second call at the same time
// returns the same value.
float TrueHL1_CalcBob( float time, const Vector &velocity );

// V_CalcRoll with HL1's movevars rollangle 2 / rollspeed 200.
float TrueHL1_CalcRoll( const QAngle &angles, const Vector &velocity );

// The camera: bob, view roll and stair-step smoothing on the eye of CBasePlayer::
// CalcPlayerView, in place of Source's SmoothViewOnStairs and CalcViewRoll. The punch and the
// shake are added after it by CalcPlayerView itself (once).
void TrueHL1_ApplyView( C_BasePlayer *p, Vector &eyeOrigin, QAngle &eyeAngles );

// The view model: HL1's gun placement on the eye CBaseViewModel::CalcViewModelView was given,
// in place of the weapon's HL2 bob and the view-model lag.
void TrueHL1_ApplyViewModel( Vector &origin, QAngle &angles );

// gh_truehl1_viewdebug 1 (cheat): one [TH1V] line per frame with the camera (from
// CalcPlayerView, after the punch and the shake) and one [TH1VM] line with the view model
// (from CalcViewModelView, both with and without -truehl1). Nothing when the cvar is 0.
void TrueHL1_DebugView( C_BasePlayer *p, const Vector &eyeOrigin, const QAngle &eyeAngles );
void TrueHL1_DebugViewModel( C_BaseViewModel *vm, const Vector &eyeOrigin, const QAngle &eyeAngles,
	const Vector &vmOrigin, const QAngle &vmAngles );

#endif // TRUEHL1_VIEW_H
