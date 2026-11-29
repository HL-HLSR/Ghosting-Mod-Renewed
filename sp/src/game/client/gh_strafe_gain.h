// What one tick of the mod's own movement does to the player's horizontal velocity for a given view yaw: the strafe
// HUD (gh_strafehud, bla_speedmeter.cpp) samples it over a range of yaw. Pure: tools\strafe\strafe_gain_tests.cpp
// compares it with a one-tick simulation written out from the movement code.
//
// The rules are the movement code's, in its order (shared\gamemovement.cpp, shared\hl2\hl_gamemovement.cpp; with
// -truehl1 shared\truehl1\hl1sdk\pm_shared.c with the TrueHL1::k* constants):
//   CheckParameters        the command's forward / side move are scaled down to the max speed (+speed: 100)
//   HandleDuckingSpeedCrop a ducked player's moves are a third (in the air too: CHL2GameMovement's own crop)
//   on the ground          Friction, then Accelerate (wishspeed up to the max speed, the gain capped at addspeed)
//   in the air             AirAccelerate: the wish speed that counts is capped at 30; the gain is
//                          accel * wishspeed * frametime, capped at addspeed * 2 in the default movement
//                          (gamemovement.cpp's own cap) and at addspeed in HL1's pm_shared.c
// Not modelled: the vertical part, collisions, base velocity, water, ladders, the surface's own speed factor, HL1's
// edge friction (a ground rule).
#ifndef GH_STRAFE_GAIN_H
#define GH_STRAFE_GAIN_H
#include <math.h>

namespace GhStrafe {

struct Consts {
	float frametime;		// the tick
	float accelerate;		// sv_accelerate / TrueHL1::kAccelerate
	float airAccelerate;	// sv_airaccelerate / TrueHL1::kAirAccelerate
	float airCap;			// GetAirSpeedCap(): 30
	float airGainCap;		// the gain's cap in addspeeds: 2 (gamemovement.cpp) or 1 (pm_shared.c)
	float friction;			// sv_friction / TrueHL1::kFriction
	float stopSpeed;		// sv_stopspeed / TrueHL1::kStopSpeed
	float maxSpeed;			// the player's max speed this tick (mv->m_flMaxSpeed after CheckParameters)
	float duckScale;		// 0.33333333 / 0.333
	float surfaceFriction;	// player->m_surfaceFriction (1 on ordinary ground and in the air)
};

inline Consts Default(float frametime, float accelerate, float airAccelerate, float friction, float stopSpeed, float maxSpeed) {
	Consts c = { frametime, accelerate, airAccelerate, 30.0f, 2.0f, friction, stopSpeed, maxSpeed, 0.33333333f, 1.0f };
	return c;
}
inline Consts TrueHl1(float frametime) {	// TrueHL1::k* (shared\truehl1\truehl1.h): HL1's movevars, not cvars
	Consts c = { frametime, 10.0f, 10.0f, 30.0f, 1.0f, 4.0f, 100.0f, 320.0f, 0.333f, 1.0f };
	return c;
}

// The command's moves as the movement code uses them: scaled to the max speed, then the duck crop.
inline void Moves(const Consts& c, float forwardMove, float sideMove, bool ducking, float* fmove, float* smove) {
	const float spd = sqrtf(forwardMove * forwardMove + sideMove * sideMove);
	if (spd != 0.0f && spd > c.maxSpeed) {
		const float ratio = c.maxSpeed / spd;
		forwardMove *= ratio;
		sideMove *= ratio;
	}
	if (ducking) {
		forwardMove *= c.duckScale;
		sideMove *= c.duckScale;
	}
	*fmove = forwardMove;
	*smove = sideMove;
}

// The horizontal velocity after one tick with the view at yawDegrees. forwardMove / sideMove: the user command's.
inline void Tick(const Consts& c, float vx, float vy, float yawDegrees, float forwardMove, float sideMove,
	bool ducking, bool onGround, float* outX, float* outY) {
	float fmove, smove;
	Moves(c, forwardMove, sideMove, ducking, &fmove, &smove);
	if (onGround) {		// Friction()
		const float speed = sqrtf(vx * vx + vy * vy);
		if (speed >= 0.1f) {
			const float control = speed < c.stopSpeed ? c.stopSpeed : speed;
			float newspeed = speed - control * c.friction * c.surfaceFriction * c.frametime;
			if (newspeed < 0.0f) newspeed = 0.0f;
			newspeed /= speed;
			vx *= newspeed;
			vy *= newspeed;
		}
	}
	// AngleVectors with the pitch and roll taken out: forward (cos, sin), right (sin, -cos).
	const float yaw = yawDegrees * 0.017453292519943295f;
	const float cy = cosf(yaw), sy = sinf(yaw);
	float wx = cy * fmove + sy * smove, wy = sy * fmove - cy * smove;
	float wishspeed = sqrtf(wx * wx + wy * wy);
	if (wishspeed != 0.0f) { wx /= wishspeed; wy /= wishspeed; }
	if (wishspeed > c.maxSpeed) wishspeed = c.maxSpeed;
	const float currentspeed = vx * wx + vy * wy;
	float accelspeed = 0.0f;
	if (onGround) {		// Accelerate()
		const float addspeed = wishspeed - currentspeed;
		if (addspeed > 0.0f) {
			accelspeed = c.accelerate * c.frametime * wishspeed * c.surfaceFriction;
			if (accelspeed > addspeed) accelspeed = addspeed;
		}
	} else {			// AirAccelerate()
		const float wishspd = wishspeed > c.airCap ? c.airCap : wishspeed;
		const float addspeed = wishspd - currentspeed;
		if (addspeed > 0.0f) {
			accelspeed = c.airAccelerate * wishspeed * c.frametime * c.surfaceFriction;
			if (accelspeed > addspeed * c.airGainCap) accelspeed = addspeed * c.airGainCap;
		}
	}
	*outX = vx + accelspeed * wx;
	*outY = vy + accelspeed * wy;
}

// The speed gained (lost: negative) by that tick.
inline float Gain(const Consts& c, float vx, float vy, float yawDegrees, float forwardMove, float sideMove, bool ducking, bool onGround) {
	float x, y;
	Tick(c, vx, vy, yawDegrees, forwardMove, sideMove, ducking, onGround, &x, &y);
	return sqrtf(x * x + y * y) - sqrtf(vx * vx + vy * vy);
}

// The bar: `count` samples of the gain over yaw - range .. yaw + range (count odd: the middle one is the view).
// best: the sample that gains most. Returns the gain at the view.
inline float Sample(const Consts& c, float vx, float vy, float yawDegrees, float rangeDegrees, float forwardMove, float sideMove,
	bool ducking, bool onGround, float* gains, int count, int* best) {
	*best = 0;
	for (int i = 0; i < count; ++i) {
		const float d = rangeDegrees * (2.0f * i / (count - 1) - 1.0f);
		gains[i] = Gain(c, vx, vy, yawDegrees + d, forwardMove, sideMove, ducking, onGround);
		if (gains[i] > gains[*best]) *best = i;
	}
	return gains[count / 2];
}

}

#endif
