/*==== Half-Life 2 with GoldSrc Movement: true HL1 movement for Source SDK 2013 ====*/
/*
 * Purpose: owns the HL1 playermove_t of this DLL and runs the vendored HL1 SDK
 *          PM_Move (hl1sdk/pm_shared.c) on it. Compiled as C, no PCH.
 *
 * The HL1 engine callbacks of playermove_t forward to TH1C_* functions that
 * truehl1_movement.cpp implements on top of Source (hull traces, contents,
 * sounds). This file includes only HL1 headers and truehl1_pmglue.h -- never a
 * Source header (see truehl1_pmglue.h). The include paths are spelled
 * "hl1sdk/..." so that no Source header of the same name (const.h, ...) can be
 * picked up from the project include paths.
 *
 * Deterministic stubs, the same as the reference harness tools/truehl1/harness/pmref.c:
 *   RandomLong / RandomFloat return the low bound (pm_shared only picks sound
 *   sample variants with them, and the adapter plays HL2 surface sounds instead).
 *   PM_Info_ValueForKey: "" (physinfo is empty: no long jump module).
 * Texture types: pm_shared looks a texture name up in sound/materials.txt.
 *   COM_LoadFile serves a small built-in materials.txt instead, one line
 *   "X TH1MAT_X" per letter, and the adapter's PM_TraceTexture answers
 *   "TH1MAT_<c>" with c = the Source surface's game material under the player.
 *   Source's CHAR_TEX_ letters are HL1's (C concrete, M metal, D dirt, V vent,
 *   G grate, T tile, S slosh, ...), so HL1's own lookup yields the HL1 texture
 *   type of the HL2 surface and pm_shared picks HL1's step volume and rhythm.
 * Brush ladders: the adapter offers the CONTENTS_LADDER brushes near the player
 *   as moveents each tick (TH1G_AddLadder). Their model pointer is an entry of
 *   g_th1laddermodel; PM_GetModelType answers mod_brush for it, PM_GetModelBounds its
 *   bounds, PM_HullForBsp a stand-in hull whose firstclipnode is the moveent index, and
 *   PM_HullPointContents / PM_TraceModel forward to TH1C_LadderContact / TH1C_LadderTrace
 *   (the contact rule: see truehl1_pmglue.h and the README limitations).
 * Integrity: the movevars and hulls are written once (TH1G_Init) and read by pm_shared every
 *   tick; TH1G_CheckMovevars compares them with the adapter's values before each move and
 *   puts back whatever was changed in memory (TH1C_MovevarEdited reports it).
 */
#include <stdarg.h>
#include <stddef.h>
#ifndef _WIN32
#define _vsnprintf vsnprintf
#endif
#include <stdio.h>
#include <string.h>

/* The vendored headers are warning-clean at /W3; this file itself builds at the
   project's /W4 /WX. */
#pragma warning( push, 3 )
#include "hl1sdk/mathlib.h"
#include "hl1sdk/const.h"
#include "hl1sdk/usercmd.h"
#include "hl1sdk/pm_defs.h"
#include "hl1sdk/pm_shared.h"
#include "hl1sdk/pm_movevars.h"
#pragma warning( pop )

#include "truehl1_pmglue.h"

/* The TH1G_ numbers of truehl1_pmglue.h are HL1's. */
#define TH1G_CHECK( name, cond ) typedef char th1g_check_##name[ ( cond ) ? 1 : -1 ]
TH1G_CHECK( fl_onground,	TH1G_FL_ONGROUND == FL_ONGROUND );
TH1G_CHECK( fl_waterjump,	TH1G_FL_WATERJUMP == FL_WATERJUMP );
TH1G_CHECK( fl_frozen,		TH1G_FL_FROZEN == FL_FROZEN );
TH1G_CHECK( fl_ducking,		TH1G_FL_DUCKING == FL_DUCKING );
TH1G_CHECK( fl_ontrain,		TH1G_FL_ONTRAIN == FL_ONTRAIN );
TH1G_CHECK( in_jump,		TH1G_IN_JUMP == IN_JUMP );
TH1G_CHECK( in_duck,		TH1G_IN_DUCK == IN_DUCK );
TH1G_CHECK( in_forward,		TH1G_IN_FORWARD == IN_FORWARD );
TH1G_CHECK( in_shared,		TH1G_IN_SHARED_MASK == ( IN_ALT1 * 2 - 1 ) );
TH1G_CHECK( in_score,		TH1G_IN_SCORE == IN_SCORE );
TH1G_CHECK( mt_walk,		TH1G_MOVETYPE_WALK == MOVETYPE_WALK );
TH1G_CHECK( mt_fly,			TH1G_MOVETYPE_FLY == MOVETYPE_FLY );
TH1G_CHECK( c_empty,		TH1G_CONTENTS_EMPTY == CONTENTS_EMPTY );
TH1G_CHECK( c_solid,		TH1G_CONTENTS_SOLID == CONTENTS_SOLID );
TH1G_CHECK( c_water,		TH1G_CONTENTS_WATER == CONTENTS_WATER );
TH1G_CHECK( c_slime,		TH1G_CONTENTS_SLIME == CONTENTS_SLIME );
TH1G_CHECK( c_lava,			TH1G_CONTENTS_LAVA == CONTENTS_LAVA );
/* const.h comments the currents out; pm_shared.c defines them privately as -9 .. -14 */
TH1G_CHECK( c_cur0,			TH1G_CONTENTS_CURRENT_0 == -9 );
TH1G_CHECK( c_curdown,		TH1G_CONTENTS_CURRENT_DOWN == -14 );
TH1G_CHECK( c_ladder,		TH1G_CONTENTS_LADDER == CONTENTS_LADDER );
TH1G_CHECK( chan_voice,		TH1G_CHAN_VOICE == CHAN_VOICE );
TH1G_CHECK( chan_body,		TH1G_CHAN_BODY == CHAN_BODY );
TH1G_CHECK( max_physents,	TH1G_MAX_PHYSENTS == MAX_PHYSENTS );
TH1G_CHECK( max_moveents,	TH1G_MAX_MOVEENTS == MAX_MOVEENTS );

/* pm_shared.c's modtype_t is private to it: mod_brush is its first value. */
#define TH1G_MOD_BRUSH		0

/* pm_shared.c's private hull_t, member for member: PM_Ladder reads hull->firstclipnode of what
   PM_HullForBsp returns and hands it to PM_HullPointContents as num. */
typedef struct
{
	void	*clipnodes;
	void	*planes;
	int		firstclipnode;
	int		lastclipnode;
	vec3_t	clip_mins;
	vec3_t	clip_maxs;
} th1g_hull_t;

/* A brush ladder of this tick; a moveent's model pointer points at one of these. */
typedef struct
{
	int		id;			/* the adapter's ladder handle */
	vec3_t	mins, maxs;
} th1g_laddermodel_t;

static playermove_t			g_th1pm;
static movevars_t			g_th1movevars;
static int					g_th1init;
static int					g_th1brushmodel;	/* stands in for the model pointer of a brush-entity physent */
static th1g_laddermodel_t	g_th1laddermodel[ MAX_MOVEENTS ];
static th1g_hull_t			g_th1ladderhull[ MAX_MOVEENTS ];
static th1g_hull_t			g_th1nohull;		/* PM_HullForBsp for anything else: firstclipnode -1 */

/* The built-in sound/materials.txt: "X TH1MAT_X\n" for X = A..Z. */
#define TH1G_MATERIALS_FILE	"sound/materials.txt"
static char			g_th1materials[ 26 * 11 + 1 ];
static int			g_th1materials_len;

/* ---------------------------------------------------------------------------------------------- */

static pmtrace_t th1g_to_pmtrace( const th1g_trace_t *t )
{
	pmtrace_t pt;

	memset( &pt, 0, sizeof( pt ) );
	pt.allsolid		= t->allsolid ? true : false;
	pt.startsolid	= t->startsolid ? true : false;
	pt.fraction		= t->fraction;
	VectorCopy( t->endpos, pt.endpos );
	VectorCopy( t->normal, pt.plane.normal );
	pt.plane.dist	= t->dist;
	pt.ent			= t->ent;
	pt.hitgroup		= t->cookie;	/* pm_shared never reads hitgroup; it carries the adapter's trace id */
	return pt;
}

static void th1g_from_pmtrace( const pmtrace_t *pt, th1g_trace_t *t )
{
	t->allsolid		= pt->allsolid ? 1 : 0;
	t->startsolid	= pt->startsolid ? 1 : 0;
	t->fraction		= pt->fraction;
	VectorCopy( pt->endpos, t->endpos );
	VectorCopy( pt->plane.normal, t->normal );
	t->dist			= pt->plane.dist;
	t->ent			= pt->ent;
	t->cookie		= pt->hitgroup;
}

/* PM_Friction's edge probe (pm_shared.c): the player's hull centred at foot level, 16 units ahead along
   the velocity, swept 34 down; friction x edgefriction when it hits nothing. HL1's world is solid under
   every floor, so there the probe starts in solid wherever the ground goes on ahead. A Source
   displacement is a surface with nothing solid under it, and a box that starts in it passes through
   (public/dispcoll_common.cpp SweepAABBTriIntersect): on displacement ground (HL2's terrain) the probe
   found nothing and the friction was doubled on every tick - prestrafe topped at about 350 instead of
   about 430, stops twice as hard (lab 2026-11-07, tools/truehl1/lab: ps_disp35_* against
   ps_disp35_twin_*, a brush with the same plane). True for this call only: on the ground, the hull in
   use, straight down from the feet, 34 long. */
static int th1g_is_edge_probe( const float *start, const float *end, int hull )
{
	float dz = start[ 2 ] - ( g_th1pm.origin[ 2 ] + g_th1pm.player_mins[ hull ][ 2 ] );
	float dd = ( start[ 2 ] - end[ 2 ] ) - 34.0f;

	return g_th1pm.onground != -1 && hull == g_th1pm.usehull &&
		   start[ 0 ] == end[ 0 ] && start[ 1 ] == end[ 1 ] &&
		   dz > -0.001f && dz < 0.001f && dd > -0.001f && dd < 0.001f;
}

/* Sweep HL1 hull `hull` (0 standing, 1 ducked, 2 point, 3 large) from start to end. */
static pmtrace_t th1g_trace_hull( float *start, float *end, int hull )
{
	th1g_trace_t t;

	if ( hull < 0 || hull > 3 )
		hull = 0;
	TH1C_PlayerTrace( start, end, g_th1pm.player_mins[ hull ], g_th1pm.player_maxs[ hull ], &t );
	if ( t.fraction == 1.0f && !t.startsolid && th1g_is_edge_probe( start, end, hull ) &&
		 TH1C_DisplacementBelow( start, end, g_th1pm.player_mins[ hull ], g_th1pm.player_maxs[ hull ],
								 g_th1pm.origin[ 2 ] ) )
	{
		/* what HL1's solid ground under the floor gives the probe: it starts in solid */
		t.allsolid = t.startsolid = 1;
		t.fraction = 0.0f;
		VectorCopy( start, t.endpos );
		t.ent = 0;
	}
	return th1g_to_pmtrace( &t );
}

/* ---- playermove_t callbacks -------------------------------------------------------------------- */

static pmtrace_t th1g_PM_PlayerTrace( float *start, float *end, int traceFlags, int ignore_pe )
{
	(void)traceFlags;		/* pm_shared always passes PM_NORMAL, -1 */
	(void)ignore_pe;
	return th1g_trace_hull( start, end, g_th1pm.usehull );
}

static pmtrace_t th1g_PM_PlayerTraceEx( float *start, float *end, int traceFlags, int ( *pfnIgnore )( physent_t *pe ) )
{
	(void)pfnIgnore;
	return th1g_PM_PlayerTrace( start, end, traceFlags, -1 );
}

/* The physent the player hull at pos is inside, or -1 when the spot is free. */
static int th1g_PM_TestPlayerPosition( float *pos, pmtrace_t *ptrace )
{
	pmtrace_t tr = th1g_trace_hull( pos, pos, g_th1pm.usehull );

	if ( ptrace )
		*ptrace = tr;
	if ( !tr.startsolid && !tr.allsolid )
		return -1;
	return tr.ent >= 0 ? tr.ent : 0;
}

static int th1g_PM_TestPlayerPositionEx( float *pos, pmtrace_t *ptrace, int ( *pfnIgnore )( physent_t *pe ) )
{
	(void)pfnIgnore;
	return th1g_PM_TestPlayerPosition( pos, ptrace );
}

static struct pmtrace_s *th1g_PM_TraceLine( float *start, float *end, int flags, int usehull, int ignore_pe )
{
	static pmtrace_t tr;

	(void)flags;
	(void)ignore_pe;
	tr = th1g_trace_hull( start, end, usehull );
	return &tr;
}

static struct pmtrace_s *th1g_PM_TraceLineEx( float *start, float *end, int flags, int usehull, int ( *pfnIgnore )( physent_t *pe ) )
{
	(void)pfnIgnore;
	return th1g_PM_TraceLine( start, end, flags, usehull, -1 );
}

static int th1g_PM_PointContents( float *p, int *truecontents )
{
	return TH1C_PointContents( p, truecontents );
}

static int th1g_PM_TruePointContents( float *p )
{
	int truecontents = CONTENTS_EMPTY;

	TH1C_PointContents( p, &truecontents );
	return truecontents;
}

/* The moveent index of a ladder model pointer (TH1G_AddLadder), or -1. */
static int th1g_ladder_index( const struct model_s *mod )
{
	int i;

	for ( i = 0; i < g_th1pm.nummoveent && i < MAX_MOVEENTS; i++ )
	{
		if ( mod == (const struct model_s *)&g_th1laddermodel[ i ] )
			return i;
	}
	return -1;
}

/* PM_Ladder: "does the player hull at p (the hull centre: PM_HullForBsp's offset is 0) touch
   ladder moveent num". The hull is the one in use (pmove->usehull), as HL1's clip hulls are. */
static int th1g_PM_HullPointContents( struct hull_s *hull, int num, float *p )
{
	int usehull = g_th1pm.usehull;

	(void)hull;
	if ( num < 0 || num >= g_th1pm.nummoveent || num >= MAX_MOVEENTS )
		return CONTENTS_EMPTY;
	if ( usehull < 0 || usehull > 3 )
		usehull = 0;
	return TH1C_LadderContact( g_th1laddermodel[ num ].id, p, g_th1pm.player_mins[ usehull ],
							   g_th1pm.player_maxs[ usehull ] ) ? CONTENTS_LADDER : CONTENTS_EMPTY;
}

/* PM_LadderMove: a point trace towards the ladder's centre gives the face normal. */
static float th1g_PM_TraceModel( physent_t *pEnt, float *start, float *end, trace_t *trace )
{
	int i = pEnt ? th1g_ladder_index( pEnt->model ) : -1;
	float normal[ 3 ] = { 0.0f, 0.0f, 0.0f };
	float f = 1.0f;

	memset( trace, 0, sizeof( *trace ) );
	if ( i >= 0 )
		f = TH1C_LadderTrace( g_th1laddermodel[ i ].id, start, end, normal );
	trace->fraction = f;
	trace->endpos[ 0 ] = start[ 0 ] + f * ( end[ 0 ] - start[ 0 ] );
	trace->endpos[ 1 ] = start[ 1 ] + f * ( end[ 1 ] - start[ 1 ] );
	trace->endpos[ 2 ] = start[ 2 ] + f * ( end[ 2 ] - start[ 2 ] );
	VectorCopy( normal, trace->plane.normal );
	trace->plane.dist = DotProduct( normal, trace->endpos );
	return f;
}

static int th1g_PM_GetModelType( struct model_s *mod )
{
	return th1g_ladder_index( mod ) >= 0 ? TH1G_MOD_BRUSH : -1;
}

static void th1g_PM_GetModelBounds( struct model_s *mod, float *mins, float *maxs )
{
	int i = th1g_ladder_index( mod );

	if ( i < 0 )
	{
		VectorClear( mins );
		VectorClear( maxs );
		return;
	}
	VectorCopy( g_th1laddermodel[ i ].mins, mins );
	VectorCopy( g_th1laddermodel[ i ].maxs, maxs );
}

/* PM_Ladder only: the ladder's stand-in hull (firstclipnode = its moveent index) and offset 0,
   so PM_HullPointContents gets the moveent and the hull centre itself. */
static void *th1g_PM_HullForBsp( physent_t *pe, float *offset )
{
	int i = pe ? th1g_ladder_index( pe->model ) : -1;

	VectorClear( offset );
	if ( i < 0 )
		return &g_th1nohull;
	g_th1ladderhull[ i ].firstclipnode = i;
	g_th1ladderhull[ i ].lastclipnode = i;
	return &g_th1ladderhull[ i ];
}

static const char *th1g_PM_Info_ValueForKey( const char *s, const char *key )
{
	(void)s;
	(void)key;
	return "";
}

static void th1g_PM_Particle( float *origin, int color, float life, int zpos, int zvel )
{
	(void)origin; (void)color; (void)life; (void)zpos; (void)zvel;
}

static void th1g_print( int developer, const char *fmt, va_list ap )
{
	char text[ 1024 ];

	_vsnprintf( text, sizeof( text ) - 1, fmt, ap );
	text[ sizeof( text ) - 1 ] = '\0';
	TH1C_Print( developer, text );
}

static void th1g_Con_NPrintf( int idx, char *fmt, ... )
{
	va_list ap;

	(void)idx;
	va_start( ap, fmt );
	th1g_print( 1, fmt, ap );
	va_end( ap );
}

static void th1g_Con_DPrintf( char *fmt, ... )
{
	va_list ap;

	va_start( ap, fmt );
	th1g_print( 1, fmt, ap );
	va_end( ap );
}

static void th1g_Con_Printf( char *fmt, ... )
{
	va_list ap;

	va_start( ap, fmt );
	th1g_print( 0, fmt, ap );
	va_end( ap );
}

static double th1g_Sys_FloatTime( void )
{
	return TH1C_FloatTime();
}

static void th1g_PM_StuckTouch( int hitent, pmtrace_t *ptraceresult )
{
	th1g_trace_t t;

	memset( &t, 0, sizeof( t ) );
	if ( ptraceresult )
		th1g_from_pmtrace( ptraceresult, &t );
	TH1C_StuckTouch( hitent, &t );
}

static int32 th1g_RandomLong( int32 lLow, int32 lHigh )
{
	(void)lHigh;
	return lLow;
}

static float th1g_RandomFloat( float flLow, float flHigh )
{
	(void)flHigh;
	return flLow;
}

static int th1g_COM_FileSize( char *filename )
{
	return ( filename && !strcmp( filename, TH1G_MATERIALS_FILE ) ) ? g_th1materials_len : -1;
}

static byte *th1g_COM_LoadFile( char *path, int usehunk, int *pLength )
{
	int found = path && !strcmp( path, TH1G_MATERIALS_FILE );

	(void)usehunk;
	if ( pLength )
		*pLength = found ? g_th1materials_len : 0;
	return found ? (byte *)g_th1materials : NULL;
}

static void th1g_COM_FreeFile( void *buffer )
{
	(void)buffer;	/* the built-in file is static */
}

/* fgets on a memory file: the next line including its '\n', at most bufferSize - 1 chars. */
static char *th1g_memfgets( byte *pMemFile, int fileSize, int *pFilePos, char *pBuffer, int bufferSize )
{
	int pos, last, size;

	if ( !pMemFile || !pBuffer || !pFilePos || bufferSize < 1 || *pFilePos >= fileSize )
		return NULL;

	pos = *pFilePos;
	last = fileSize;
	if ( last - pos > bufferSize - 1 )
		last = pos + bufferSize - 1;
	while ( pos < last )
	{
		if ( pMemFile[ pos++ ] == '\n' )
			break;
	}
	size = pos - *pFilePos;
	if ( size <= 0 )
		return NULL;
	memcpy( pBuffer, pMemFile + *pFilePos, size );
	pBuffer[ size ] = '\0';
	*pFilePos = pos;
	return pBuffer;
}

static void th1g_PM_PlaySound( int channel, const char *sample, float volume, float attenuation, int fFlags, int pitch )
{
	TH1C_PlaySound( channel, sample, volume, attenuation, fFlags, pitch, g_th1pm.iStepLeft );
}

static const char *th1g_PM_TraceTexture( int ground, float *vstart, float *vend )
{
	return TH1C_TraceTexture( ground, vstart, vend );
}

static void th1g_PM_PlaybackEventFull( int flags, int clientindex, unsigned short eventindex, float delay,
									   float *origin, float *angles, float fparam1, float fparam2,
									   int iparam1, int iparam2, int bparam1, int bparam2 )
{
	(void)flags; (void)clientindex; (void)eventindex; (void)delay; (void)origin; (void)angles;
	(void)fparam1; (void)fparam2; (void)iparam1; (void)iparam2; (void)bparam1; (void)bparam2;
}

/* ---- the API of truehl1_pmglue.h ---------------------------------------------------------------- */

static void th1g_set_hull( vec3_t *mins, vec3_t *maxs, int hull, float x, float y, float z )
{
	mins[ hull ][ 0 ] = -x;
	mins[ hull ][ 1 ] = -y;
	mins[ hull ][ 2 ] = -z;
	maxs[ hull ][ 0 ] = x;
	maxs[ hull ][ 1 ] = y;
	maxs[ hull ][ 2 ] = z;
}

/* HL1 hulls around the hull centre; Source's are the same boxes around the feet */
static void th1g_fill_hulls( vec3_t *mins, vec3_t *maxs )
{
	th1g_set_hull( mins, maxs, 0, 16.0f, 16.0f, 36.0f );	/* standing 32x32x72 */
	th1g_set_hull( mins, maxs, 1, 16.0f, 16.0f, 18.0f );	/* ducked 32x32x36 */
	th1g_set_hull( mins, maxs, 2, 0.0f, 0.0f, 0.0f );		/* point */
	th1g_set_hull( mins, maxs, 3, 32.0f, 32.0f, 32.0f );	/* large */
}

/* The HL1 movevars_t from the adapter's numbers; everything else in it 0. */
static void th1g_fill_movevars( movevars_t *out, const th1g_movevars_t *mv )
{
	memset( out, 0, sizeof( *out ) );
	out->gravity			= mv->gravity;
	out->stopspeed			= mv->stopspeed;
	out->maxspeed			= mv->maxspeed;
	out->spectatormaxspeed	= mv->spectatormaxspeed;
	out->accelerate			= mv->accelerate;
	out->airaccelerate		= mv->airaccelerate;
	out->wateraccelerate	= mv->wateraccelerate;
	out->friction			= mv->friction;
	out->edgefriction		= mv->edgefriction;
	out->waterfriction		= mv->waterfriction;
	out->entgravity			= mv->entgravity;
	out->bounce				= mv->bounce;
	out->stepsize			= mv->stepsize;
	out->maxvelocity		= mv->maxvelocity;
	out->footsteps			= mv->footsteps ? true : false;
	out->rollangle			= mv->rollangle;
	out->rollspeed			= mv->rollspeed;
}

/* The movevars fields TH1G_Init sets, in TH1G_FIELD_ order (truehl1_pmglue.h). */
typedef struct
{
	const char	*name;
	size_t		offset;
	int			isint;
} th1g_field_t;

static const th1g_field_t g_th1fields[] =
{
	{ "gravity",			offsetof( movevars_t, gravity ),			0 },
	{ "stopspeed",			offsetof( movevars_t, stopspeed ),			0 },
	{ "maxspeed",			offsetof( movevars_t, maxspeed ),			0 },
	{ "spectatormaxspeed",	offsetof( movevars_t, spectatormaxspeed ),	0 },
	{ "accelerate",			offsetof( movevars_t, accelerate ),			0 },
	{ "airaccelerate",		offsetof( movevars_t, airaccelerate ),		0 },
	{ "wateraccelerate",	offsetof( movevars_t, wateraccelerate ),	0 },
	{ "friction",			offsetof( movevars_t, friction ),			0 },
	{ "edgefriction",		offsetof( movevars_t, edgefriction ),		0 },
	{ "waterfriction",		offsetof( movevars_t, waterfriction ),		0 },
	{ "entgravity",			offsetof( movevars_t, entgravity ),			0 },
	{ "bounce",				offsetof( movevars_t, bounce ),				0 },
	{ "stepsize",			offsetof( movevars_t, stepsize ),			0 },
	{ "maxvelocity",		offsetof( movevars_t, maxvelocity ),		0 },
	{ "footsteps",			offsetof( movevars_t, footsteps ),			1 },
	{ "rollangle",			offsetof( movevars_t, rollangle ),			0 },
	{ "rollspeed",			offsetof( movevars_t, rollspeed ),			0 },
};
TH1G_CHECK( fields,		sizeof( g_th1fields ) / sizeof( g_th1fields[ 0 ] ) == TH1G_FIELD_OTHER );
TH1G_CHECK( fieldsize,	sizeof( float ) == 4 && sizeof( qboolean ) == 4 );
TH1G_CHECK( fieldbits,	TH1G_CHECK_FIELDS == TH1G_FIELD_MAXS + 4 && TH1G_CHECK_FIELDS <= 32 );

static const char * const g_th1hullnames[ 8 ] =
{
	"player_mins[0]", "player_mins[1]", "player_mins[2]", "player_mins[3]",
	"player_maxs[0]", "player_maxs[1]", "player_maxs[2]", "player_maxs[3]",
};

static float th1g_field_value( const void *p, int isint )
{
	float f;
	int n;

	if ( isint )
	{
		memcpy( &n, p, sizeof( n ) );
		return (float)n;
	}
	memcpy( &f, p, sizeof( f ) );
	return f;
}

/* One player hull array entry (3 floats) against what it should be: compared and restored bit for
   bit (a NaN or -0 is a difference too), reported with the first component that differs. */
static unsigned int th1g_check_hull( vec3_t have, const vec3_t want, int field, const char *name )
{
	int c;

	if ( memcmp( have, want, sizeof( vec3_t ) ) == 0 )
		return 0;
	for ( c = 0; c < 2 && memcmp( &have[ c ], &want[ c ], sizeof( float ) ) == 0; c++ )
		;
	TH1C_MovevarEdited( field, name, have[ c ], want[ c ] );
	memcpy( have, want, sizeof( vec3_t ) );
	return 1u << field;
}

void TH1G_Init( const th1g_movevars_t *mv )
{
	int c, n = 0;

	if ( g_th1init )
		return;

	memset( &g_th1pm, 0, sizeof( g_th1pm ) );
	th1g_fill_movevars( &g_th1movevars, mv );
	g_th1pm.movevars = &g_th1movevars;
	th1g_fill_hulls( g_th1pm.player_mins, g_th1pm.player_maxs );

	strcpy( g_th1pm.physents[ 0 ].name, "world" );
	g_th1pm.physents[ 0 ].info	= 0;
	g_th1pm.physents[ 0 ].solid	= SOLID_BSP;
	g_th1pm.numphysent	= 1;
	g_th1pm.nummoveent	= 0;
	g_th1pm.numvisent	= 0;
	g_th1pm.physinfo[ 0 ] = '\0';
	g_th1nohull.firstclipnode = -1;
	g_th1nohull.lastclipnode = -1;

	for ( c = 'A'; c <= 'Z'; c++ )
	{
		memcpy( g_th1materials + n, "X TH1MAT_X\n", 11 );
		g_th1materials[ n ] = (char)c;
		g_th1materials[ n + 9 ] = (char)c;
		n += 11;
	}
	g_th1materials[ n ] = '\0';
	g_th1materials_len = n;

	g_th1pm.PM_Info_ValueForKey		= th1g_PM_Info_ValueForKey;
	g_th1pm.PM_Particle				= th1g_PM_Particle;
	g_th1pm.PM_TestPlayerPosition	= th1g_PM_TestPlayerPosition;
	g_th1pm.Con_NPrintf				= th1g_Con_NPrintf;
	g_th1pm.Con_DPrintf				= th1g_Con_DPrintf;
	g_th1pm.Con_Printf				= th1g_Con_Printf;
	g_th1pm.Sys_FloatTime			= th1g_Sys_FloatTime;
	g_th1pm.PM_StuckTouch			= th1g_PM_StuckTouch;
	g_th1pm.PM_PointContents		= th1g_PM_PointContents;
	g_th1pm.PM_TruePointContents	= th1g_PM_TruePointContents;
	g_th1pm.PM_HullPointContents	= th1g_PM_HullPointContents;
	g_th1pm.PM_PlayerTrace			= th1g_PM_PlayerTrace;
	g_th1pm.PM_TraceLine			= th1g_PM_TraceLine;
	g_th1pm.RandomLong				= th1g_RandomLong;
	g_th1pm.RandomFloat				= th1g_RandomFloat;
	g_th1pm.PM_GetModelType			= th1g_PM_GetModelType;
	g_th1pm.PM_GetModelBounds		= th1g_PM_GetModelBounds;
	g_th1pm.PM_HullForBsp			= th1g_PM_HullForBsp;
	g_th1pm.PM_TraceModel			= th1g_PM_TraceModel;
	g_th1pm.COM_FileSize			= th1g_COM_FileSize;
	g_th1pm.COM_LoadFile			= th1g_COM_LoadFile;
	g_th1pm.COM_FreeFile			= th1g_COM_FreeFile;
	g_th1pm.memfgets				= th1g_memfgets;
	g_th1pm.PM_PlaySound			= th1g_PM_PlaySound;
	g_th1pm.PM_TraceTexture			= th1g_PM_TraceTexture;
	g_th1pm.PM_PlaybackEventFull	= th1g_PM_PlaybackEventFull;
	g_th1pm.PM_PlayerTraceEx		= th1g_PM_PlayerTraceEx;
	g_th1pm.PM_TestPlayerPositionEx	= th1g_PM_TestPlayerPositionEx;
	g_th1pm.PM_TraceLineEx			= th1g_PM_TraceLineEx;

	PM_Init( &g_th1pm );	/* asserts it runs once: g_th1init guards it */
	g_th1init = 1;
}

unsigned int TH1G_CheckMovevars( const th1g_movevars_t *mv )
{
	movevars_t want, rest;
	vec3_t mins[ 4 ], maxs[ 4 ];
	unsigned int bad = 0;
	int i;

	if ( !g_th1init )
		return 0;

	if ( g_th1pm.movevars != &g_th1movevars )
	{
		TH1C_MovevarEdited( TH1G_FIELD_POINTER, "movevars pointer", 0.0f, 0.0f );
		g_th1pm.movevars = &g_th1movevars;
		bad |= 1u << TH1G_FIELD_POINTER;
	}

	/* bit for bit: a NaN compares unequal to everything, and /fp:fast may not keep that */
	th1g_fill_movevars( &want, mv );
	if ( memcmp( &g_th1movevars, &want, sizeof( want ) ) != 0 )
	{
		memcpy( &rest, &g_th1movevars, sizeof( rest ) );
		for ( i = 0; i < TH1G_FIELD_OTHER; i++ )
		{
			const th1g_field_t *f = &g_th1fields[ i ];
			const char *have = (const char *)&g_th1movevars + f->offset;
			const char *good = (const char *)&want + f->offset;

			if ( memcmp( have, good, 4 ) == 0 )
				continue;
			TH1C_MovevarEdited( i, f->name, th1g_field_value( have, f->isint ), th1g_field_value( good, f->isint ) );
			memcpy( (char *)&rest + f->offset, good, 4 );
			bad |= 1u << i;
		}
		if ( memcmp( &rest, &want, sizeof( want ) ) != 0 )
		{
			TH1C_MovevarEdited( TH1G_FIELD_OTHER, "other movevars fields", 0.0f, 0.0f );
			bad |= 1u << TH1G_FIELD_OTHER;
		}
		memcpy( &g_th1movevars, &want, sizeof( want ) );
	}

	th1g_fill_hulls( mins, maxs );
	for ( i = 0; i < 4; i++ )
	{
		bad |= th1g_check_hull( g_th1pm.player_mins[ i ], mins[ i ], TH1G_FIELD_MINS + i, g_th1hullnames[ i ] );
		bad |= th1g_check_hull( g_th1pm.player_maxs[ i ], maxs[ i ], TH1G_FIELD_MAXS + i, g_th1hullnames[ 4 + i ] );
	}
	return bad;
}

void TH1G_ResetPhysents( void )
{
	g_th1pm.numphysent = 1;		/* physents[ 0 ] is the world, set up by TH1G_Init */
	g_th1pm.nummoveent = 0;		/* the ladders are offered again each tick */
}

int TH1G_AddLadder( int id, const float mins[ 3 ], const float maxs[ 3 ] )
{
	physent_t *pe;
	int i = g_th1pm.nummoveent;

	if ( i < 0 || i >= MAX_MOVEENTS )
		return -1;
	g_th1laddermodel[ i ].id = id;
	VectorCopy( mins, g_th1laddermodel[ i ].mins );
	VectorCopy( maxs, g_th1laddermodel[ i ].maxs );

	pe = &g_th1pm.moveents[ i ];
	memset( pe, 0, sizeof( *pe ) );
	strcpy( pe->name, "ladder" );
	pe->info	= id;
	pe->model	= (struct model_s *)&g_th1laddermodel[ i ];
	pe->solid	= SOLID_NOT;
	pe->skin	= CONTENTS_LADDER;		/* PM_Ladder: a brush model with skin CONTENTS_LADDER */
	g_th1pm.nummoveent = i + 1;
	return i;
}

int TH1G_AddPhysent( int info, int isbrushmodel, int isplayer )
{
	physent_t *pe;

	if ( g_th1pm.numphysent >= MAX_PHYSENTS )
		return -1;
	pe = &g_th1pm.physents[ g_th1pm.numphysent ];
	memset( pe, 0, sizeof( *pe ) );
	strcpy( pe->name, isplayer ? "player" : "entity" );
	pe->info	= info;
	pe->player	= isplayer ? 1 : 0;
	/* pm_shared only tests model != NULL (PM_CheckStuck: "world or BSP model" may be nudged out of) */
	pe->model	= isbrushmodel ? (struct model_s *)&g_th1brushmodel : NULL;
	pe->solid	= isbrushmodel ? SOLID_BSP : SOLID_BBOX;
	return g_th1pm.numphysent++;
}

void TH1G_Move( th1g_player_t *pl )
{
	playermove_t *pm = &g_th1pm;
	vec3_t f, r, u;
	float wishspeed;
	int i;

	memset( &pm->cmd, 0, sizeof( pm->cmd ) );
	pm->cmd.msec		= (byte)pl->msec;
	VectorCopy( pl->viewangles, pm->cmd.viewangles );
	pm->cmd.forwardmove	= pl->forwardmove;
	pm->cmd.sidemove	= pl->sidemove;
	pm->cmd.upmove		= pl->upmove;
	pm->cmd.buttons		= (unsigned short)pl->buttons;

	pm->server			= pl->server ? true : false;
	pm->multiplayer		= pl->multiplayer ? true : false;
	pm->runfuncs		= pl->runfuncs ? true : false;
	pm->player_index	= pl->player_index;
	pm->time			= pl->time;
	pm->frametime		= pl->msec * 0.001f;	/* PM_PlayerMove recomputes it from cmd.msec */
	pm->maxspeed		= pl->maxspeed;
	pm->clientmaxspeed	= pl->clientmaxspeed;

	VectorCopy( pl->origin, pm->origin );
	VectorCopy( pl->angles, pm->angles );
	VectorCopy( pl->oldangles, pm->oldangles );
	VectorCopy( pl->velocity, pm->velocity );
	VectorCopy( pl->movedir, pm->movedir );
	VectorCopy( pl->basevelocity, pm->basevelocity );
	VectorCopy( pl->view_ofs, pm->view_ofs );
	pm->flDuckTime		= pl->flDuckTime;
	pm->bInDuck			= pl->bInDuck ? true : false;
	pm->flTimeStepSound	= pl->flTimeStepSound;
	pm->iStepLeft		= pl->iStepLeft;
	pm->flFallVelocity	= pl->flFallVelocity;
	VectorCopy( pl->punchangle, pm->punchangle );
	pm->flSwimTime		= pl->flSwimTime;
	pm->flNextPrimaryAttack = 0.0f;
	pm->effects			= 0;
	pm->flags			= pl->flags;
	pm->usehull			= pl->usehull;
	pm->gravity			= pl->gravity;
	pm->friction		= pl->friction;
	pm->oldbuttons		= pl->oldbuttons;
	pm->waterjumptime	= pl->waterjumptime;
	pm->dead			= pl->dead ? true : false;
	pm->deadflag		= pl->deadflag;
	pm->spectator		= 0;
	pm->movetype		= pl->movetype;
	pm->onground		= pl->onground;
	pm->waterlevel		= pl->waterlevel;
	pm->watertype		= pl->watertype;
	pm->oldwaterlevel	= pl->oldwaterlevel;
	pm->iuser1 = pm->iuser2 = pm->iuser3 = pm->iuser4 = 0;	/* no observer mode, ducking allowed */
	pm->numtouch		= 0;
	pm->numvisent		= 0;		/* nummoveent: the ladders TH1G_AddLadder offered this tick */
	pm->physinfo[ 0 ]	= '\0';

	PM_Move( pm, pl->server );

	VectorCopy( pm->origin, pl->origin );
	VectorCopy( pm->angles, pl->angles );
	VectorCopy( pm->velocity, pl->velocity );
	VectorCopy( pm->movedir, pl->movedir );
	VectorCopy( pm->basevelocity, pl->basevelocity );
	VectorCopy( pm->view_ofs, pl->view_ofs );
	pl->flDuckTime		= pm->flDuckTime;
	pl->bInDuck			= pm->bInDuck ? 1 : 0;
	pl->flTimeStepSound	= pm->flTimeStepSound;
	pl->iStepLeft		= pm->iStepLeft;
	pl->flFallVelocity	= pm->flFallVelocity;
	VectorCopy( pm->punchangle, pl->punchangle );
	pl->flSwimTime		= pm->flSwimTime;
	pl->flags			= pm->flags;
	pl->usehull			= pm->usehull;
	pl->gravity			= pm->gravity;
	pl->friction		= pm->friction;
	pl->oldbuttons		= pm->oldbuttons;
	pl->waterjumptime	= pm->waterjumptime;
	pl->movetype		= pm->movetype;
	pl->onground		= pm->onground;
	pl->waterlevel		= pm->waterlevel;
	pl->watertype		= pm->watertype;
	pl->oldwaterlevel	= pm->oldwaterlevel;
	pl->numtouch		= pm->numtouch;

	/* The wish velocity of PM_WalkMove / PM_AirMove: the command after PM_CheckParamters and
	   PM_Duck scaled it, along the flattened view vectors, capped at maxspeed. */
	AngleVectors( pm->angles, f, r, u );
	f[ 2 ] = 0.0f;
	r[ 2 ] = 0.0f;
	VectorNormalize( f );
	VectorNormalize( r );
	for ( i = 0; i < 2; i++ )
		pl->wishvel[ i ] = f[ i ] * pm->cmd.forwardmove + r[ i ] * pm->cmd.sidemove;
	pl->wishvel[ 2 ] = 0.0f;
	wishspeed = Length( pl->wishvel );
	if ( wishspeed > pm->maxspeed && wishspeed > 0.0f )
		VectorScale( pl->wishvel, pm->maxspeed / wishspeed, pl->wishvel );
}

void TH1G_GetTouch( int i, th1g_trace_t *tr, float deltavelocity[ 3 ] )
{
	const pmtrace_t *pt;

	memset( tr, 0, sizeof( *tr ) );
	VectorClear( deltavelocity );
	tr->ent = -1;
	if ( i < 0 || i >= g_th1pm.numtouch )
		return;
	pt = &g_th1pm.touchindex[ i ];
	th1g_from_pmtrace( pt, tr );
	VectorCopy( pt->deltavelocity, deltavelocity );
}
