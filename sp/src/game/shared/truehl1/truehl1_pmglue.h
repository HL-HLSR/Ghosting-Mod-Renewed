/*==== Half-Life 2 with GoldSrc Movement: true HL1 movement for Source SDK 2013 ====*/
/*
 * Purpose: the plain-C boundary between the Source adapter (truehl1_movement.cpp)
 *          and the vendored HL1 SDK movement code (hl1sdk/pm_shared.c).
 *
 * truehl1_pmglue.c owns the HL1 playermove_t and is the only file besides
 * pm_shared.c / pm_math.c that includes HL1 headers. This header includes
 * nothing, so both sides can use it: HL1 headers and Source headers never meet
 * in one translation unit (hl1sdk const.h and steam/steamtypes.h share include
 * guards with Source's files of the same names).
 *
 * Everything here uses HL1 meanings: hull-centre origin, HL1 FL_ / IN_ bits,
 * HL1 MOVETYPE_ and CONTENTS_ codes, times in milliseconds. truehl1_pmglue.c
 * checks the TH1G_ numbers against the HL1 headers at compile time.
 */
#ifndef TRUEHL1_PMGLUE_H
#define TRUEHL1_PMGLUE_H

#ifdef __cplusplus
extern "C" {
#endif

/* HL1 player flags (hl1sdk/const.h) */
#define TH1G_FL_ONGROUND		(1<<9)
#define TH1G_FL_WATERJUMP		(1<<11)
#define TH1G_FL_FROZEN			(1<<12)
#define TH1G_FL_DUCKING			(1<<14)
#define TH1G_FL_ONTRAIN			(1<<24)

/* HL1 buttons (hl1sdk/in_buttons.h): bits 0..14 are the same as Source's
   in_buttons.h; HL1 has IN_SCORE where Source has IN_ALT2. */
#define TH1G_IN_JUMP			(1<<1)
#define TH1G_IN_DUCK			(1<<2)
#define TH1G_IN_FORWARD			(1<<3)
#define TH1G_IN_SHARED_MASK		0x7FFF	/* IN_ATTACK .. IN_ALT1 */
#define TH1G_IN_SCORE			(1<<15)

/* HL1 move types (hl1sdk/const.h) */
#define TH1G_MOVETYPE_WALK		3
#define TH1G_MOVETYPE_FLY		5

/* HL1 point contents (hl1sdk/const.h) */
#define TH1G_CONTENTS_EMPTY			-1
#define TH1G_CONTENTS_SOLID			-2
#define TH1G_CONTENTS_WATER			-3
#define TH1G_CONTENTS_SLIME			-4
#define TH1G_CONTENTS_LAVA			-5
#define TH1G_CONTENTS_CURRENT_0		-9
#define TH1G_CONTENTS_CURRENT_90	-10
#define TH1G_CONTENTS_CURRENT_180	-11
#define TH1G_CONTENTS_CURRENT_270	-12
#define TH1G_CONTENTS_CURRENT_UP	-13
#define TH1G_CONTENTS_CURRENT_DOWN	-14
#define TH1G_CONTENTS_LADDER		-16

/* HL1 sound channels (hl1sdk/const.h) */
#define TH1G_CHAN_VOICE			2
#define TH1G_CHAN_BODY			4

/* playermove_t physents[] / moveents[] sizes (hl1sdk/pm_defs.h MAX_PHYSENTS, MAX_MOVEENTS) */
#define TH1G_MAX_PHYSENTS		600
#define TH1G_MAX_MOVEENTS		64

/* Brush ladders (README limitations): Source keeps a CONTENTS_LADDER brush solid to the player
   (GRATE is in MASK_PLAYERSOLID), so the hull stops DIST_EPSILON (1/32) in front of a ladder face
   instead of entering the volume as in HL1. PM_Ladder therefore counts a hull that overlaps the
   ladder brush in height and comes within this distance of one of its side faces (|normal z| < 0.7)
   as on the ladder; its top and bottom faces need a real overlap, as in HL1. The reference harness
   (tools/truehl1/harness/pmref.c) uses the same rule and number. */
#define TH1G_LADDER_CONTACT		0.0625f
#define TH1G_LADDER_SIDE_NZ		0.7f

/* The HL1 movevars; the adapter fills them from TrueHL1::k* (truehl1.h). */
typedef struct th1g_movevars_s
{
	float	gravity, stopspeed, maxspeed, spectatormaxspeed;
	float	accelerate, airaccelerate, wateraccelerate;
	float	friction, edgefriction, waterfriction;
	float	entgravity, bounce, stepsize, maxvelocity;
	float	rollangle, rollspeed;
	int		footsteps;
} th1g_movevars_t;

/* One HL1 trace result (pmtrace_t without the parts pm_shared.c does not read). */
typedef struct th1g_trace_s
{
	int		allsolid, startsolid;
	float	fraction;
	float	endpos[3];			/* hull centre */
	float	normal[3];
	float	dist;
	int		ent;				/* physent index, -1 = nothing hit, 0 = the world */
	int		cookie;				/* adapter's id of the Source trace behind it, 0 = none */
} th1g_trace_t;

/* The player state of one tick, in and out of PM_Move. */
typedef struct th1g_player_s
{
	/* in: the usercmd */
	int		msec;
	float	viewangles[3];
	float	forwardmove, sidemove, upmove;
	int		buttons;			/* HL1 IN_ bits */

	/* in: per tick */
	int		server, multiplayer, runfuncs, player_index;
	float	time;
	float	maxspeed, clientmaxspeed;

	/* in/out: the player (HL1 meanings) */
	float	origin[3];			/* hull centre */
	float	angles[3], oldangles[3];
	float	velocity[3], movedir[3], basevelocity[3];
	float	view_ofs[3];		/* relative to the hull centre */
	float	flDuckTime;			/* ms */
	int		bInDuck;
	int		flTimeStepSound;	/* ms */
	int		iStepLeft;
	float	flFallVelocity;
	float	punchangle[3];
	float	flSwimTime;			/* ms */
	int		flags;				/* HL1 FL_ bits */
	int		usehull;
	float	gravity, friction;
	int		oldbuttons;			/* HL1 IN_ bits */
	float	waterjumptime;		/* ms */
	int		dead, deadflag;
	int		movetype;			/* HL1 MOVETYPE_ */
	int		onground;			/* physent index, -1 = in the air */
	int		waterlevel, watertype, oldwaterlevel;	/* watertype: HL1 CONTENTS_ */

	/* out */
	float	wishvel[3];			/* walk/air wish velocity of this tick (flat, capped at maxspeed) */
	int		numtouch;
} th1g_player_t;

/* --- implemented in truehl1_pmglue.c ------------------------------------------------------- */

/* Once per DLL: movevars, hulls, callbacks, PM_Init. Later calls do nothing. */
void	TH1G_Init( const th1g_movevars_t *movevars );

/* The fields TH1G_CheckMovevars watches: the movevars TH1G_Init sets (0 .. 16, in th1g_movevars_t
   order with footsteps after maxvelocity), the rest of movevars_t, playermove's pointer to them,
   and player_mins[ 0 .. 3 ] / player_maxs[ 0 .. 3 ]. */
#define TH1G_FIELD_OTHER		17
#define TH1G_FIELD_POINTER		18
#define TH1G_FIELD_MINS			19		/* + hull 0 .. 3 */
#define TH1G_FIELD_MAXS			23		/* + hull 0 .. 3 */
#define TH1G_CHECK_FIELDS		27

/* Per tick, before TH1G_Move: the movement settings against what TH1G_Init set from movevars (the
   same values: the adapter passes the same constants every tick). They are plain memory, written
   once per DLL, so a write from outside the game would change the physics and leave no other
   trace. Whatever differs is rewritten, and TH1C_MovevarEdited is called once for each field that
   differed. Returns the bits ( 1 << field ) of those fields, 0 when everything is as set. */
unsigned int TH1G_CheckMovevars( const th1g_movevars_t *movevars );

/* Per tick: physent 0 is the world; the adapter appends the entities its traces hit. Also empties
   the moveents (ladders). */
void	TH1G_ResetPhysents( void );
/* Returns the new physent index, or -1 when the list is full. */
int		TH1G_AddPhysent( int info, int isbrushmodel, int isplayer );
/* Per tick, after TH1G_ResetPhysents: a brush ladder near the player as an HL1 moveent (a
   CONTENTS_LADDER brush model, what PM_Ladder looks for). id is the adapter's handle for
   TH1C_LadderContact / TH1C_LadderTrace; mins/maxs are its bounds (PM_GetModelBounds: PM_LadderMove
   traces towards their centre for the face normal). Returns the moveent index, -1 when full. */
int		TH1G_AddLadder( int id, const float mins[ 3 ], const float maxs[ 3 ] );

/* Copy the state in, run PM_Move, copy the state out (numtouch, wishvel set). */
void	TH1G_Move( th1g_player_t *pl );

/* Touch i (0 .. numtouch-1) of the last move: its trace and the velocity at the impact. */
void	TH1G_GetTouch( int i, th1g_trace_t *tr, float deltavelocity[3] );

/* --- implemented in truehl1_movement.cpp (the HL1 callbacks forward here) ------------------ */

/* Sweep the box [mins, maxs] around the hull centre from start to end (Source trace). */
void	TH1C_PlayerTrace( const float *start, const float *end, const float *mins, const float *maxs, th1g_trace_t *out );
/* PM_Friction's edge probe [start -> end] hit nothing: 1 when the ground under it is a displacement (the
   probe's hull, swept down from 54 above the player's hull centre z = originz to the probe's end, first
   hits a displacement surface), else 0 (truehl1_pmglue.c th1g_trace_hull). */
int		TH1C_DisplacementBelow( const float *start, const float *end, const float *mins, const float *maxs, float originz );
/* HL1 contents code at p; *truecontents (if not NULL) keeps water currents. */
int		TH1C_PointContents( const float *p, int *truecontents );
/* pm_shared's PM_PlaySound; stepleft = pmove->iStepLeft at the call. */
void	TH1C_PlaySound( int channel, const char *sample, float volume, float attenuation, int fFlags, int pitch, int stepleft );
/* pm_shared's PM_TraceTexture: a texture name for HL1's texture-type lookup, or NULL. */
const char *TH1C_TraceTexture( int ground, const float *vstart, const float *vend );
/* pm_shared's PM_StuckTouch. */
void	TH1C_StuckTouch( int hitent, const th1g_trace_t *tr );
/* PM_Ladder's PM_HullPointContents for ladder id: 1 when the player hull [p + mins, p + maxs]
   counts as touching the ladder (TH1G_LADDER_CONTACT rule above), else 0. */
int		TH1C_LadderContact( int id, const float *p, const float *mins, const float *maxs );
/* PM_LadderMove's PM_TraceModel for ladder id: a point trace from start to end against the brush.
   Returns the fraction (1 = no hit, also when start is inside) and the entered face's normal. */
float	TH1C_LadderTrace( int id, const float *start, const float *end, float normal[ 3 ] );
/* pm_shared's Sys_FloatTime. */
double	TH1C_FloatTime( void );
/* pm_shared's Con_Printf (developer = 0) and Con_DPrintf / Con_NPrintf (developer = 1). */
void	TH1C_Print( int developer, const char *text );
/* TH1G_CheckMovevars found field (TH1G_FIELD_*; name for messages) changed and put it back: found
   is the value it had (a float, or the int as a float), want the value restored (both 0 for the
   pointer and the other movevars_t fields). */
void	TH1C_MovevarEdited( int field, const char *name, float found, float want );

#ifdef __cplusplus
}
#endif

#endif /* TRUEHL1_PMGLUE_H */
