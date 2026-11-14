//==== Half-Life 2 with GoldSrc Movement: true HL1 movement for Source SDK 2013 ====//
//
// Purpose: the Source <-> HL1 movement adapter.
//
// Per tick: fill the HL1 player state from the Source player and CMoveData,
// run HL1's PM_Move (hl1sdk/pm_shared.c, through truehl1_pmglue.c), write the
// result back. The HL1 engine callbacks (traces, contents, sounds) are the
// TH1C_* functions at the bottom; they work on Source traces and surfaces.
//
// State mapping (existing networked / predicted Source fields, no new netvars):
//   origin			HL1 hull centre = Source feet + 36 standing / + 18 ducked
//					(by the hull in use: FL_DUCKING)
//   view_ofs		Source view offset (from the feet) = HL1 view_ofs + 36 / + 18
//   flags			HL1 FL_ONGROUND / FL_DUCKING / FL_WATERJUMP / FL_FROZEN / FL_ONTRAIN
//					<-> Source flags; FL_DUCKING also drives m_Local.m_bDucked and the
//					collision bounds (as FinishDuck / FinishUnDuck + PostThink do)
//   flDuckTime, bInDuck		m_Local.m_flDucktime (ms), m_Local.m_bDucking
//   flFallVelocity, punchangle	m_Local.m_flFallVelocity, m_Local.m_vecPunchAngle
//					(HL2 ViewPunch velocity is folded in as vel / 20, then kept 0: HL1's
//					linear PM_DropPunchAngle is the only decay)
//   flTimeStepSound, iStepLeft	m_flStepSoundTime (ms), m_Local.m_nStepside
//   waterjumptime, movedir, flSwimTime	m_flWaterJumpTime (ms), m_vecWaterJumpVel, m_flSwimSoundTime (ms)
//   oldbuttons		mv->m_nOldButtons (the previous command's buttons)
//   onground		physent index of the ground entity (0 = world) <-> the player's ground
//					entity, without Source's ground-velocity transfer
//   basevelocity	m_vecBaseVelocity
//   waterlevel / watertype	Source water level / type (contents bits <-> HL1 codes), written back
//					every tick, so drowning, the water sounds and the HUD see HL1's level
//   movetype		HL1 WALK, or FLY on a brush ladder: the Source player stays MOVETYPE_WALK
//					(MOVETYPE_LADDER is HL2's func_useableladder); HL1's value of the last command is
//					kept here per player (s_moveType), as HL1's engine keeps pev->movetype
//   angles			-> mv->m_vecAngles (view + punch, HL1 roll), like CheckParameters
// HL1 constants instead of Source cvars: TrueHL1::k* (movevars), maxspeed = clientmaxspeed = 320.
// cmd.msec = gpGlobals->frametime in whole ms (10 at a 100 tick, 15 at Source's default 66.67).
// Brush ladders: the CONTENTS_LADDER world brushes near the player are pm_shared's moveents each
// tick (TH1_FindLadders); the contact rule is in truehl1_pmglue.h (README limitations).
//
//=============================================================================//
#include "cbase.h"
#include "truehl1.h"
#include "truehl1_movement.h"
#include "truehl1_pmglue.h"
#include "gamemovement.h"
#include "hl_gamemovement.h"
#include "hl2_shareddefs.h"
#include "in_buttons.h"
#include "usercmd.h"
#include "engine/IEngineTrace.h"
#include "engine/IEngineSound.h"
#include "SoundEmitterSystem/isoundemittersystembase.h"
#include "igamemovement.h"
#include "imovehelper.h"

#ifdef CLIENT_DLL
	#include "prediction.h"
	#include "c_world.h"
	#define CRecipientFilter C_RecipientFilter
#else
	#include "world.h"
	#include "env_player_surface_trigger.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Source and HL1 share the button bits IN_ATTACK .. IN_ALT1 (TH1G_IN_SHARED_MASK).
COMPILE_TIME_ASSERT( IN_JUMP == TH1G_IN_JUMP );
COMPILE_TIME_ASSERT( IN_DUCK == TH1G_IN_DUCK );
COMPILE_TIME_ASSERT( IN_FORWARD == TH1G_IN_FORWARD );
COMPILE_TIME_ASSERT( IN_ALT1 * 2 - 1 == TH1G_IN_SHARED_MASK );

// Height of the HL1 hull centre above the Source feet (VEC_HULL / VEC_DUCK_HULL are the same boxes).
static const float kCentreStanding	= 36.0f;
static const float kCentreDucked	= 18.0f;

#ifdef GAME_DLL
static ConVar gh_truehl1_trace( "gh_truehl1_trace", "0", FCVAR_CHEAT,
	"-truehl1 dev trace: one [TH1] pre and one [TH1] post line per HL1 tick (the format "
	"tools/truehl1/harness/pmref.exe replays). org is the HL1 hull centre, og the HL1 onground physent." );
#endif

//-----------------------------------------------------------------------------
// The tick being run (movement is not re-entrant)
//-----------------------------------------------------------------------------
namespace
{
	struct TH1Tick_t
	{
		CHL2GameMovement	*gm;
		CBasePlayer			*player;
		CMoveData			*mv;
		bool				runfuncs;
	};

	// Physents of this tick: 0 = the world, then every entity a trace hit (or the ground).
	const int kMaxPhysents = TH1G_MAX_PHYSENTS;

	// The Source traces behind this tick's HL1 traces that hit something; an HL1 trace
	// carries index + 1 as its cookie, so touches and the ground get the full Source trace.
	struct TH1TraceRec_t
	{
		trace_t	tr;		// endpos / startpos at the feet, like CGameMovement's traces
		int		ent;	// HL1 physent index
	};
	const int kMaxTraceRecs = 64;

	// A brush ladder of this tick (an HL1 moveent): the brush's planes as Source has them
	// (outward normal xyz, distance w; the box brushes of a BSP carry their axial bevels) and
	// its bounds from the axial planes.
	const int kMaxLadderPlanes = 32;
	struct TH1Ladder_t
	{
		int			nPlanes;
		Vector4D	planes[ kMaxLadderPlanes ];
		Vector		mins, maxs;
	};

	// HL1 state a player's HL1 command leaves for the next one (only for the next command number).
	struct TH1Carry_t
	{
		int		nCommand;		// command number it was left by
		int		nMoveType;		// HL1 MOVETYPE_ (see the state mapping above)
		Vector	vecFeet;		// the Source origin it wrote ...
		bool	bDucked;		// ... with this hull ...
		float	centre[ 3 ];	// ... for this HL1 hull centre
	};
}

static TH1Tick_t		s_tick;
static CBaseEntity		*s_physentEnt[ kMaxPhysents ];
static int				s_numPhysents;
static TH1TraceRec_t	s_traceRecs[ kMaxTraceRecs ];
static int				s_numTraceRecs;
static TH1Ladder_t		s_ladders[ TH1G_MAX_MOVEENTS ];
static int				s_numLadders;
static CUtlVector< int >		s_brushes;	// TH1_FindLadders' BSP queries, reused every tick: no heap
static CUtlVector< Vector4D >	s_planes;	// allocation per tick once they have grown
static TH1Carry_t		s_carry[ MAX_PLAYERS + 1 ];
static int				s_nStepSurface = -1;	// surface props index PM_TraceTexture last hit under the player
static bool				s_bInitialised;

static CBaseEntity *TH1_World()
{
#ifdef CLIENT_DLL
	return GetClientWorldEntity();
#else
	return GetWorldEntity();
#endif
}

// The HL1 movevars: the TrueHL1::k* constants. TH1G_Init takes them once; every tick they are
// built again for TH1G_CheckMovevars, so the values the check compares with live in no writable
// variable.
static void TH1_MoveVars( th1g_movevars_t &mvars )
{
	V_memset( &mvars, 0, sizeof( mvars ) );
	mvars.gravity			= TrueHL1::kGravity;
	mvars.stopspeed			= TrueHL1::kStopSpeed;
	mvars.maxspeed			= TrueHL1::kMaxSpeed;
	mvars.spectatormaxspeed	= 500.0f;	// HL1 sv_spectatormaxspeed; observers never reach pm_shared here
	mvars.accelerate		= TrueHL1::kAccelerate;
	mvars.airaccelerate		= TrueHL1::kAirAccelerate;
	mvars.wateraccelerate	= TrueHL1::kWaterAccelerate;
	mvars.friction			= TrueHL1::kFriction;
	mvars.edgefriction		= TrueHL1::kEdgeFriction;
	mvars.waterfriction		= TrueHL1::kWaterFriction;
	mvars.entgravity		= TrueHL1::kEntGravity;
	mvars.bounce			= TrueHL1::kBounce;
	mvars.stepsize			= TrueHL1::kStepSize;
	mvars.maxvelocity		= TrueHL1::kMaxVelocity;
	mvars.rollangle			= TrueHL1::kRollAngle;
	mvars.rollspeed			= TrueHL1::kRollSpeed;
	mvars.footsteps			= 1;
}

static void TH1_InitOnce()
{
	if ( s_bInitialised )
		return;

	th1g_movevars_t mvars;
	TH1_MoveVars( mvars );
	TH1G_Init( &mvars );
	s_bInitialised = true;
}

//-----------------------------------------------------------------------------
// The movement settings in memory (TH1G_CheckMovevars, every tick)
//-----------------------------------------------------------------------------
static TrueHL1_TamperHook_t	s_pfnTamperHook;	// NULL: the console line only
static bool					s_bMovevarReported[ TH1G_CHECK_FIELDS ];
static unsigned int			s_nMovevarReportedBits[ TH1G_CHECK_FIELDS ];

void TrueHL1_SetTamperHook( TrueHL1_TamperHook_t pfnHook )
{
	s_pfnTamperHook = pfnHook;
}

// A field was found changed and is already restored. The console line comes once per change: a
// value that an outside program keeps writing is put back on every tick, but printed again only
// when the value found differs from the one last printed for that field. The hook hears of every
// finding, so a value frozen before the game starts recording a run still reaches that run's
// record (the hook keeps one entry per field and run).
extern "C" void TH1C_MovevarEdited( int field, const char *name, float found, float want )
{
	if ( field < 0 || field >= TH1G_CHECK_FIELDS )
		return;
	unsigned int bits;
	V_memcpy( &bits, &found, sizeof( bits ) );
	const bool bNewValue = !s_bMovevarReported[ field ] || s_nMovevarReportedBits[ field ] != bits;
	if ( !bNewValue && !s_pfnTamperHook )
		return;
	s_bMovevarReported[ field ] = true;
	s_nMovevarReportedBits[ field ] = bits;

	char szWhat[ 64 ];
	char szDetail[ 192 ];
	Q_snprintf( szWhat, sizeof( szWhat ), "HL1 MOVEVARS MEMORY EDIT: %s", name );
	if ( field == TH1G_FIELD_POINTER || field == TH1G_FIELD_OTHER )
		Q_snprintf( szDetail, sizeof( szDetail ), "the HL1 %s changed in memory with no game code path; restored before the move", name );
	else
		Q_snprintf( szDetail, sizeof( szDetail ), "%s was %g in memory instead of the HL1 value %g, with no game code path; restored before the move",
			name, found, want );
	if ( bNewValue )
		Warning( "%s (%s)\n", szWhat, szDetail );
	if ( s_pfnTamperHook )
		s_pfnTamperHook( szWhat, szDetail );
}

//-----------------------------------------------------------------------------
// Translation helpers
//-----------------------------------------------------------------------------
static int TH1_Buttons( int nSourceButtons )
{
	int nButtons = nSourceButtons & TH1G_IN_SHARED_MASK;
	if ( nSourceButtons & IN_SCORE )
		nButtons |= TH1G_IN_SCORE;
	return nButtons;
}

static int TH1_Flags( int fFlags )
{
	int fl = 0;
	if ( fFlags & FL_ONGROUND )		fl |= TH1G_FL_ONGROUND;
	if ( fFlags & FL_DUCKING )		fl |= TH1G_FL_DUCKING;
	if ( fFlags & FL_WATERJUMP )	fl |= TH1G_FL_WATERJUMP;
	if ( fFlags & FL_FROZEN )		fl |= TH1G_FL_FROZEN;
	if ( fFlags & FL_ONTRAIN )		fl |= TH1G_FL_ONTRAIN;
	return fl;
}

static int TH1_WaterTypeToHL1( int nSourceContents )
{
	if ( nSourceContents & CONTENTS_SLIME )
		return TH1G_CONTENTS_SLIME;
	if ( nSourceContents & CONTENTS_WATER )
		return TH1G_CONTENTS_WATER;
	return TH1G_CONTENTS_EMPTY;
}

static int TH1_WaterTypeToSource( int nHL1Contents )
{
	if ( nHL1Contents == TH1G_CONTENTS_SLIME || nHL1Contents == TH1G_CONTENTS_LAVA )
		return CONTENTS_SLIME;	// Source has no lava
	if ( nHL1Contents <= TH1G_CONTENTS_WATER && nHL1Contents >= TH1G_CONTENTS_CURRENT_DOWN )
		return CONTENTS_WATER;	// water and the currents
	return CONTENTS_EMPTY;
}

static inline Vector TH1_Vec( const float *v )
{
	return Vector( v[ 0 ], v[ 1 ], v[ 2 ] );
}

static inline void TH1_Copy( float *out, const Vector &v )
{
	out[ 0 ] = v.x;
	out[ 1 ] = v.y;
	out[ 2 ] = v.z;
}

static inline void TH1_Copy( float *out, const QAngle &a )
{
	out[ 0 ] = a.x;
	out[ 1 ] = a.y;
	out[ 2 ] = a.z;
}

//-----------------------------------------------------------------------------
// Physents: index 0 is the world; an entity is appended the first time it is hit
//-----------------------------------------------------------------------------
static int TH1_PhysentFor( CBaseEntity *pEnt )
{
	if ( !pEnt || pEnt->IsWorld() )
		return 0;

	for ( int i = 1; i < s_numPhysents; i++ )
	{
		if ( s_physentEnt[ i ] == pEnt )
			return i;
	}

	int idx = TH1G_AddPhysent( pEnt->entindex(), pEnt->IsBSPModel() ? 1 : 0, pEnt->IsPlayer() ? 1 : 0 );
	if ( idx < 0 || idx >= kMaxPhysents )
		return 0;	// list full: it still blocks, as part of the world

	s_physentEnt[ idx ] = pEnt;
	s_numPhysents = idx + 1;
	return idx;
}

static CBaseEntity *TH1_PhysentEntity( int idx )
{
	if ( idx < 0 || idx >= s_numPhysents )
		return NULL;
	return s_physentEnt[ idx ];
}

// The Source trace behind an HL1 trace result: the recorded one, else rebuilt from the HL1 data.
static void TH1_SourceTrace( const th1g_trace_t &t, float flHullBottom, trace_t &tr )
{
	if ( t.cookie >= 1 && t.cookie <= s_numTraceRecs )
	{
		tr = s_traceRecs[ t.cookie - 1 ].tr;
		return;
	}

	V_memset( &tr, 0, sizeof( tr ) );
	tr.fraction		= t.fraction;
	tr.allsolid		= t.allsolid != 0;
	tr.startsolid	= t.startsolid != 0;
	tr.endpos		= TH1_Vec( t.endpos ) + Vector( 0, 0, flHullBottom );
	tr.startpos		= tr.endpos;
	tr.plane.normal	= TH1_Vec( t.normal );
	tr.plane.dist	= t.dist;
	tr.contents		= CONTENTS_SOLID;
	tr.surface.name	= "**empty**";
	tr.m_pEnt		= TH1_PhysentEntity( t.ent );
}

// The latest trace this tick that found ground (normal z >= 0.7) on physent idx.
static bool TH1_GroundTrace( int idx, trace_t &tr )
{
	for ( int i = s_numTraceRecs - 1; i >= 0; i-- )
	{
		if ( s_traceRecs[ i ].ent == idx && s_traceRecs[ i ].tr.plane.normal.z >= 0.7f )
		{
			tr = s_traceRecs[ i ].tr;
			return true;
		}
	}
	return false;
}

//-----------------------------------------------------------------------------
// Brush ladders: the CONTENTS_LADDER brushes around the player become this tick's HL1 moveents
// (PM_Ladder). vbsp moves func_ladder brushes into the world, so they are world brushes here,
// found through the BSP rather than as entities.
//-----------------------------------------------------------------------------
// A ladder brush HL1 cannot climb here (not a box with its six axial planes): said once per DLL.
static void TH1_WarnLadderSkipped( const Vector &vecCentre, int nPlanes, const char *pszWhy )
{
	static bool s_bWarned = false;
	if ( s_bWarned )
		return;
	s_bWarned = true;
	DevWarning( "-truehl1: a CONTENTS_LADDER brush near %.0f %.0f %.0f is not climbable with HL1 movement (%d planes: %s); "
		"only box brushes (six axial planes) are. Not repeated.\n", vecCentre.x, vecCentre.y, vecCentre.z, nPlanes, pszWhy );
}

static void TH1_FindLadders( const Vector &vecCentre )
{
	s_numLadders = 0;

	// PM_Ladder runs after PM_CheckStuck (nudges of up to 6 units) and PM_CatagorizePosition (up
	// to 2 units down): the standing hull around the tick's start centre plus 8 covers that.
	const Vector vecReach( 16.0f + 8.0f, 16.0f + 8.0f, kCentreStanding + 8.0f );
	s_brushes.RemoveAll();
	enginetrace->GetBrushesInAABB( vecCentre - vecReach, vecCentre + vecReach, &s_brushes, CONTENTS_LADDER );

	CUtlVector< Vector4D > &planes = s_planes;
	for ( int i = 0; i < s_brushes.Count() && s_numLadders < TH1G_MAX_MOVEENTS; i++ )
	{
		int nContents = 0;
		planes.RemoveAll();
		if ( !enginetrace->GetBrushInfo( s_brushes[ i ], &planes, &nContents ) || !( nContents & CONTENTS_LADDER ) )
			continue;
		if ( planes.Count() < 6 || planes.Count() > kMaxLadderPlanes )
		{
			TH1_WarnLadderSkipped( vecCentre, planes.Count(), planes.Count() < 6 ? "fewer than 6" : "too many" );
			continue;
		}

		// Bounds from the axial planes (PM_GetModelBounds: PM_LadderMove traces at their centre)
		TH1Ladder_t &ladder = s_ladders[ s_numLadders ];
		int nAxial = 0;
		ladder.nPlanes = planes.Count();
		for ( int p = 0; p < planes.Count(); p++ )
		{
			const Vector4D &pl = planes[ p ];
			ladder.planes[ p ] = pl;
			for ( int a = 0; a < 3; a++ )
			{
				if ( fabsf( pl[ a ] ) != 1.0f || pl[ ( a + 1 ) % 3 ] != 0.0f || pl[ ( a + 2 ) % 3 ] != 0.0f )
					continue;
				if ( pl[ a ] > 0.0f )
					ladder.maxs[ a ] = pl.w;
				else
					ladder.mins[ a ] = -pl.w;
				nAxial |= 1 << ( a * 2 + ( pl[ a ] > 0.0f ? 0 : 1 ) );
			}
		}
		if ( nAxial != 0x3F )
		{
			// a brush without its six axial planes: not a BSP box brush
			TH1_WarnLadderSkipped( vecCentre, planes.Count(), "not all six axial planes" );
			continue;
		}

		float mins[ 3 ], maxs[ 3 ];
		TH1_Copy( mins, ladder.mins );
		TH1_Copy( maxs, ladder.maxs );
		if ( TH1G_AddLadder( s_numLadders, mins, maxs ) < 0 )
			break;
		s_numLadders++;
	}
}

// PM_Ladder's PM_HullPointContents (README limitations): the hull [p + mins, p + maxs] touches
// ladder id when it is behind every plane of the brush -- by less than TH1G_LADDER_CONTACT for a
// side face (Source stops the hull 1/32 in front of the face), strictly for the top and bottom
// faces (as HL1: the hull must overlap the ladder there). tools/truehl1/harness/pmref.c computes the
// same, in the same order.
extern "C" int TH1C_LadderContact( int id, const float *p, const float *mins, const float *maxs )
{
	if ( id < 0 || id >= s_numLadders )
		return 0;

	const TH1Ladder_t &ladder = s_ladders[ id ];
	for ( int i = 0; i < ladder.nPlanes; i++ )
	{
		const Vector4D &pl = ladder.planes[ i ];
		// the signed distance of the hull's corner that lies deepest behind this plane
		float d = pl.x * p[ 0 ] + pl.y * p[ 1 ] + pl.z * p[ 2 ] - pl.w;
		d += pl.x > 0.0f ? pl.x * mins[ 0 ] : pl.x * maxs[ 0 ];
		d += pl.y > 0.0f ? pl.y * mins[ 1 ] : pl.y * maxs[ 1 ];
		d += pl.z > 0.0f ? pl.z * mins[ 2 ] : pl.z * maxs[ 2 ];
		const float tol = fabsf( pl.z ) < TH1G_LADDER_SIDE_NZ ? TH1G_LADDER_CONTACT : 0.0f;
		if ( d >= tol )
			return 0;
	}
	return 1;
}

// PM_LadderMove's PM_TraceModel: a point from start to end against the ladder brush; the normal is
// that of the face it enters. A start inside the brush is no hit (HL1's hull check: all solid).
extern "C" float TH1C_LadderTrace( int id, const float *start, const float *end, float normal[ 3 ] )
{
	normal[ 0 ] = normal[ 1 ] = normal[ 2 ] = 0.0f;
	if ( id < 0 || id >= s_numLadders )
		return 1.0f;

	const TH1Ladder_t &ladder = s_ladders[ id ];
	float flEnter = -1.0f, flLeave = 1.0f;
	int nClip = -1;
	bool bStartOut = false;
	for ( int i = 0; i < ladder.nPlanes; i++ )
	{
		const Vector4D &pl = ladder.planes[ i ];
		const float d1 = pl.x * start[ 0 ] + pl.y * start[ 1 ] + pl.z * start[ 2 ] - pl.w;
		const float d2 = pl.x * end[ 0 ] + pl.y * end[ 1 ] + pl.z * end[ 2 ] - pl.w;
		if ( d1 > 0.0f )
			bStartOut = true;
		if ( d1 > 0.0f && d2 >= d1 )
			return 1.0f;		// in front of this face all along
		if ( d1 <= 0.0f && d2 <= 0.0f )
			continue;			// behind it all along
		const float f = d1 / ( d1 - d2 );
		if ( d1 > d2 )
		{
			if ( f > flEnter )
			{
				flEnter = f;
				nClip = i;
			}
		}
		else if ( f < flLeave )
		{
			flLeave = f;
		}
	}
	if ( !bStartOut || nClip < 0 || flEnter > flLeave )
		return 1.0f;

	normal[ 0 ] = ladder.planes[ nClip ].x;
	normal[ 1 ] = ladder.planes[ nClip ].y;
	normal[ 2 ] = ladder.planes[ nClip ].z;
	return flEnter > 0.0f ? flEnter : 0.0f;
}

#ifdef GAME_DLL
static void TH1_PrintTrace( const char *pszKind, int nTick, const th1g_player_t &cmd, const th1g_player_t &st )
{
	// obtn = the command's oldbuttons (HL1 IN_ bits, as btn); pmref takes it from the first pre line.
	// The command floats (ang fm sm um) are pmref's input every tick, so they get 9 decimals:
	// %.6f cannot identify a float below 16 (ulp < 1e-6), and those 1-ulp yaw errors added up to
	// 3.5e-4 units over a 10-hop strafed bhop. %.9f is exact from 1/64 up (error <= 5e-10 below).
	// mt = HL1 movetype (3 WALK, 5 FLY on a brush ladder); pmref takes it from the first pre line.
	Msg( "[TH1] %s tick=%d ms=%d ang=%.9f %.9f %.9f fm=%.9f sm=%.9f um=%.9f btn=%d "
		 "org=%.6f %.6f %.6f vel=%.6f %.6f %.6f fl=%d induck=%d dt=%.6f og=%d wl=%d punch=%.6f %.6f %.6f mt=%d obtn=%d\n",
		 pszKind, nTick, cmd.msec, cmd.viewangles[ 0 ], cmd.viewangles[ 1 ], cmd.viewangles[ 2 ],
		 cmd.forwardmove, cmd.sidemove, cmd.upmove, cmd.buttons,
		 st.origin[ 0 ], st.origin[ 1 ], st.origin[ 2 ], st.velocity[ 0 ], st.velocity[ 1 ], st.velocity[ 2 ],
		 st.flags, st.bInDuck, st.flDuckTime, st.onground, st.waterlevel,
		 st.punchangle[ 0 ], st.punchangle[ 1 ], st.punchangle[ 2 ], st.movetype, cmd.oldbuttons );
}
#endif

//-----------------------------------------------------------------------------
// The interface of truehl1_movement.h
//-----------------------------------------------------------------------------
bool TrueHL1_HandlesMove( CBasePlayer *player )
{
	if ( !player )
		return false;

	// MOVETYPE_WALK is walking, swimming and brush ladders alike. NOCLIP, OBSERVER, LADDER (on an
	// HL2 func_useableladder), NONE (HL2's forced move onto / off such a ladder), FLYGRAVITY (dead)
	// stay on the default movement code, and so does a player in a vehicle (the vehicle moves it).
	if ( player->GetMoveType() != MOVETYPE_WALK )
		return false;
	if ( player->IsObserver() || player->IsInAVehicle() )
		return false;
	return true;
}

void TrueHL1_PlayerMove( CGameMovement *pGameMovement, CBasePlayer *player, CMoveData *mv )
{
	VPROF( "TrueHL1_PlayerMove" );

	TH1_InitOnce();

	// The HL1 movement settings are plain memory, written once (TH1G_Init): whatever an outside
	// program changed there is put back before this tick uses it.
	{
		th1g_movevars_t mvars;
		TH1_MoveVars( mvars );
		TH1G_CheckMovevars( &mvars );
	}

	CHL2GameMovement *gm = static_cast< CHL2GameMovement * >( pGameMovement );
	s_tick.gm		= gm;
	s_tick.player	= player;
	s_tick.mv		= mv;
#ifdef CLIENT_DLL
	s_tick.runfuncs	= prediction->IsFirstTimePredicted();
#else
	s_tick.runfuncs	= true;
#endif

	// What CGameMovement::PlayerMove resets each tick
	MoveHelper()->ResetTouchList();
	mv->m_outWishVel.Init();
	mv->m_outJumpVel.Init();

	TH1G_ResetPhysents();
	s_physentEnt[ 0 ]	= TH1_World();
	s_numPhysents		= 1;
	s_numTraceRecs		= 0;

	// ---- Source -> HL1 -------------------------------------------------------------------
	const bool bDucked = ( player->GetFlags() & FL_DUCKING ) != 0;
	const float flCentre = bDucked ? kCentreDucked : kCentreStanding;
	const Vector vecFeet = mv->GetAbsOrigin();

	th1g_player_t pl;
	V_memset( &pl, 0, sizeof( pl ) );

	pl.msec			= clamp( (int)( gpGlobals->frametime * 1000.0f + 0.5f ), 0, 255 );
	TH1_Copy( pl.viewangles, mv->m_vecViewAngles );
	pl.forwardmove	= mv->m_flForwardMove;
	pl.sidemove		= mv->m_flSideMove;
	pl.upmove		= mv->m_flUpMove;
	pl.buttons		= TH1_Buttons( mv->m_nButtons );

#ifdef CLIENT_DLL
	pl.server		= 0;
#else
	pl.server		= 1;
#endif
	// Always HL1's single-player paths, as in pmref: the HL2 campaign is single player, and an HL1
	// multiplayer *server* un-sticks differently from the client (PM_CheckStuck: throttled
	// nudges that never complete when Source's "touching is solid" holds the player on a
	// face), which would also split prediction on a maxplayers > 1 listen server.
	pl.multiplayer	= 0;
	pl.runfuncs		= s_tick.runfuncs ? 1 : 0;
	pl.player_index	= clamp( player->entindex() - 1, 0, 31 );
	pl.time			= gpGlobals->curtime * 1000.0f;
	pl.maxspeed		= TrueHL1::kMaxSpeed;
	pl.clientmaxspeed = TrueHL1::kMaxSpeed;	// HL1: no HL2 speed changes (no sprint: CHL2_Player::CanSprint)

	// What the player's previous command left (HL1 move type, exact hull centre): used only when
	// that was the command just before this one.
	const int nCommand = player->CurrentCommandNumber();
	TH1Carry_t &carry = s_carry[ clamp( player->entindex(), 0, MAX_PLAYERS ) ];
	const bool bCarry = carry.nCommand == nCommand - 1;

	// The hull centre. feet + 36 (18) is exact for feet z >= 0; below that (in the pool) a float
	// ulp of the centre can be lost between centre and feet. So when nothing moved the player
	// since the previous command (the Source origin is still what it wrote, same hull), HL1 goes
	// on from the exact centre it left.
	if ( bCarry && carry.bDucked == bDucked && carry.vecFeet == vecFeet )
		V_memcpy( pl.origin, carry.centre, sizeof( pl.origin ) );
	else
		TH1_Copy( pl.origin, vecFeet + Vector( 0, 0, flCentre ) );
	TH1_Copy( pl.angles, mv->m_vecAngles );
	TH1_Copy( pl.oldangles, mv->m_vecAngles );
	TH1_Copy( pl.velocity, mv->m_vecVelocity );
	TH1_Copy( pl.movedir, CHL2GameMovement::TrueHL1_WaterJumpVel( player ) );
	TH1_Copy( pl.basevelocity, player->GetBaseVelocity() );
	TH1_Copy( pl.view_ofs, player->GetViewOffset() - Vector( 0, 0, flCentre ) );
	pl.flDuckTime		= player->m_Local.m_flDucktime;
	pl.bInDuck			= player->m_Local.m_bDucking ? 1 : 0;
	pl.flTimeStepSound	= (int)CHL2GameMovement::TrueHL1_StepSoundTime( player );
	pl.iStepLeft		= player->m_Local.m_nStepside;
	pl.flFallVelocity	= player->m_Local.m_flFallVelocity;
	{
		// HL2's CBasePlayer::ViewPunch (weapons, damage) adds angle * 20 to m_vecPunchAngleVel, which
		// only Source's spring would integrate. Fold it into the angle the HL1 way (HL1 weapons set
		// punchangle directly) and clear it below: HL1's linear PM_DropPunchAngle is the only decay.
		const QAngle &punch = player->m_Local.m_vecPunchAngle.Get();
		const QAngle &punchvel = player->m_Local.m_vecPunchAngleVel.Get();
		pl.punchangle[ 0 ] = punch.x + punchvel.x / 20.0f;
		pl.punchangle[ 1 ] = punch.y + punchvel.y / 20.0f;
		pl.punchangle[ 2 ] = punch.z + punchvel.z / 20.0f;
	}
	pl.flSwimTime		= player->GetSwimSoundTime();
	pl.flags			= TH1_Flags( player->GetFlags() );
	pl.usehull			= bDucked ? 1 : 0;
	pl.gravity			= player->GetGravity();	// 0 means 1 in pm_shared
	pl.friction			= 1.0f;		// as Source's own player movement, which ignores entity friction
	pl.oldbuttons		= TH1_Buttons( mv->m_nOldButtons );
	pl.waterjumptime	= player->GetWaterJumpTime();
	pl.dead				= ( player->GetHealth() <= 0 && !player->IsAlive() ) ? 1 : 0;
	pl.deadflag			= pl.dead ? 2 /* DEAD_DEAD */ : 0;
	// HL1 FLY (brush ladder) carries over from the player's previous command only: after a tick of
	// any other movement (noclip, an HL2 ladder, a vehicle) HL1 starts walking again. pm_shared
	// reads it before PM_Ladder sets it anew (PM_UpdateStepSound: the ladder step sounds).
	pl.movetype			= ( bCarry && carry.nMoveType == TH1G_MOVETYPE_FLY ) ? TH1G_MOVETYPE_FLY : TH1G_MOVETYPE_WALK;
	pl.onground			= player->GetGroundEntity() ? TH1_PhysentFor( player->GetGroundEntity() ) : -1;
	pl.waterlevel		= player->GetWaterLevel();
	pl.watertype		= TH1_WaterTypeToHL1( player->GetWaterType() );
	pl.oldwaterlevel	= pl.waterlevel;

	TH1_FindLadders( TH1_Vec( pl.origin ) );

	const th1g_player_t in = pl;

#ifdef GAME_DLL
	const bool bTrace = gh_truehl1_trace.GetBool();
	if ( bTrace )
		TH1_PrintTrace( "pre", player->CurrentCommandNumber(), in, in );
#endif

	// Paused: Source still runs the player's commands, with frametime 0 and no buttons or move
	// (CBasePlayer::ProcessUsercmds), but GoldSrc runs none, and pm_shared would see duck released
	// and stand a ducked player up (PM_UnDuck). So HL1 does not move and nothing is written back.
	// The carry is stamped as after a move, so the exact centre and FLY go on after the pause, and
	// the trace keeps the tick's pre / post pair (pmref runs nothing for ms 0 either).
	if ( gpGlobals->frametime <= 0.0f )
	{
#ifdef GAME_DLL
		if ( bTrace )
			TH1_PrintTrace( "post", player->CurrentCommandNumber(), in, in );
#endif
		carry.nCommand	= nCommand;
		carry.nMoveType	= in.movetype;
		carry.vecFeet	= vecFeet;
		carry.bDucked	= bDucked;
		V_memcpy( carry.centre, in.origin, sizeof( carry.centre ) );
		s_tick.gm		= NULL;
		s_tick.player	= NULL;
		s_tick.mv		= NULL;
		return;
	}

	// ---- HL1 -------------------------------------------------------------------------------
	TH1G_Move( &pl );

#ifdef GAME_DLL
	if ( bTrace )
		TH1_PrintTrace( "post", player->CurrentCommandNumber(), in, pl );
#endif

	// ---- HL1 -> Source -------------------------------------------------------------------
	const bool bNowDucked = ( pl.flags & TH1G_FL_DUCKING ) != 0;
	const float flNewCentre = bNowDucked ? kCentreDucked : kCentreStanding;
	const Vector vecNewFeet = TH1_Vec( pl.origin ) - Vector( 0, 0, flNewCentre );

	mv->SetAbsOrigin( vecNewFeet );
	mv->m_vecVelocity = TH1_Vec( pl.velocity );
	mv->m_vecAngles.Init( pl.angles[ 0 ], pl.angles[ 1 ], pl.angles[ 2 ] );

	if ( bNowDucked != bDucked )
	{
		// What FinishDuck / FinishUnDuck and PostThink keep consistent with the flag, so
		// triggers and the rest of the game see the hull in use.
		if ( bNowDucked )
		{
			player->AddFlag( FL_DUCKING );
			player->SetCollisionBounds( VEC_DUCK_HULL_MIN, VEC_DUCK_HULL_MAX );
		}
		else
		{
			player->RemoveFlag( FL_DUCKING );
			player->SetCollisionBounds( VEC_HULL_MIN, VEC_HULL_MAX );
		}
	}
	player->m_Local.m_bDucked = bNowDucked;
	if ( pl.flags & TH1G_FL_WATERJUMP )
		player->AddFlag( FL_WATERJUMP );
	else
		player->RemoveFlag( FL_WATERJUMP );

	player->m_Local.m_bDucking		= pl.bInDuck != 0;
	player->m_Local.m_flDucktime	= pl.flDuckTime;
	player->SetViewOffset( TH1_Vec( pl.view_ofs ) + Vector( 0, 0, flNewCentre ) );
	player->m_Local.m_vecPunchAngle.Init( pl.punchangle[ 0 ], pl.punchangle[ 1 ], pl.punchangle[ 2 ] );
	player->m_Local.m_vecPunchAngleVel.Init();
	player->m_Local.m_flFallVelocity = pl.flFallVelocity;
	CHL2GameMovement::TrueHL1_StepSoundTime( player ) = (float)pl.flTimeStepSound;
	player->m_Local.m_nStepside		= pl.iStepLeft;
	player->SetWaterJumpTime( pl.waterjumptime );
	CHL2GameMovement::TrueHL1_WaterJumpVel( player ) = TH1_Vec( pl.movedir );
	player->SetSwimSoundTime( pl.flSwimTime );
	player->SetWaterLevel( pl.waterlevel );
	player->SetWaterType( TH1_WaterTypeToSource( pl.watertype ) );
	player->SetBaseVelocity( TH1_Vec( pl.basevelocity ) );
	// HL1 FLY on a brush ladder stays MOVETYPE_WALK for Source (MOVETYPE_LADDER is HL2's ladder code);
	// the HL1 value is kept for the next command, with the exact centre for this origin.
	carry.nCommand	= nCommand;
	carry.nMoveType	= pl.movetype;
	carry.vecFeet	= vecNewFeet;
	carry.bDucked	= bNowDucked;
	V_memcpy( carry.centre, pl.origin, sizeof( carry.centre ) );

	// Ground: HL1's onground physent. Not through CGameMovement::SetGroundEntity: HL1 moves no
	// ground velocity into base velocity when the player lands on or leaves moving ground (Source
	// does), and HL1 already set the velocity (Source's version zeroes z). Kept from it: the
	// entity's ground (FL_ONGROUND, ground lists; pushers still carry riders), the ground surface,
	// the touch, and HL2's rule that a combine ball is never ground (the ground stays as it was).
	CBaseEntity *pGround = TH1_PhysentEntity( pl.onground );
	if ( !pGround || pGround->GetCollisionGroup() != HL2COLLISION_GROUP_COMBINE_BALL_NPC )
	{
		player->SetGroundEntity( pGround );
		if ( pGround )
		{
			trace_t tr;
			if ( !TH1_GroundTrace( pl.onground, tr ) )
			{
				gm->TryTouchGround( vecNewFeet, vecNewFeet - Vector( 0, 0, 2 ),
					bNowDucked ? VEC_DUCK_HULL_MIN : VEC_HULL_MIN, bNowDucked ? VEC_DUCK_HULL_MAX : VEC_HULL_MAX,
					gm->PlayerSolidMask(), COLLISION_GROUP_PLAYER_MOVEMENT, tr );
				tr.m_pEnt = pGround;
			}
			gm->TrueHL1_CategorizeGroundSurface( tr );
			if ( !tr.DidHitWorld() )
				MoveHelper()->AddToTouched( tr, mv->m_vecVelocity );
		}
	}

#ifndef CLIENT_DLL
	// env_player_surface_trigger, as CGameMovement::CategorizePosition reports it
	if ( !player->IsInAVehicle() )
	{
		char cMaterial = 0;
		if ( player->GetGroundEntity() && player->GetSurfaceData() )
			cMaterial = player->GetSurfaceData()->game.material;
		char &cPrevious = CHL2GameMovement::TrueHL1_PreviousTextureType( player );
		if ( cPrevious != cMaterial )
			CEnvPlayerSurfaceTrigger::SetPlayerSurface( player, cMaterial );
		cPrevious = cMaterial;
	}
#endif

	// Touches -> MoveHelper (ProcessImpacts runs the touch functions, pushes boxes)
	for ( int i = 0; i < pl.numtouch; i++ )
	{
		th1g_trace_t t;
		float dv[ 3 ];
		TH1G_GetTouch( i, &t, dv );

		trace_t tr;
		TH1_SourceTrace( t, -flNewCentre, tr );
		if ( !tr.m_pEnt || tr.m_pEnt == player )
			continue;
		MoveHelper()->AddToTouched( tr, TH1_Vec( dv ) );
	}

	// For the player's physics shadow (CBasePlayer::PostThinkVPhysics): the wish velocity
	// pushes the props the player walks into; a jump or a step up lifts the shadow.
	mv->m_outWishVel = TH1_Vec( pl.wishvel );
	const bool bWasOnGround = in.onground != -1;
	const bool bJumped = bWasOnGround && pl.onground == -1 && ( in.buttons & TH1G_IN_JUMP ) &&
		!( in.oldbuttons & TH1G_IN_JUMP ) && pl.velocity[ 2 ] > 0.0f && in.waterlevel < 2;
	if ( bJumped )
	{
		mv->m_outWishVel.z += pl.velocity[ 2 ];
		mv->m_outStepHeight += 0.1f;
		MoveHelper()->PlayerSetAnimation( PLAYER_JUMP );
	}
	else if ( bWasOnGround && pl.onground != -1 && vecNewFeet.z > vecFeet.z )
	{
		mv->m_outStepHeight += vecNewFeet.z - vecFeet.z;
	}

	s_tick.gm		= NULL;
	s_tick.player	= NULL;
	s_tick.mv		= NULL;
}

//-----------------------------------------------------------------------------
// OpenAG's cl_autojump and +ducktap
//
// Ported from OpenAG (YaLTeR, https://github.com/YaLTeR/OpenAG) cl_dll/input.cpp:
// autofuncs::handle_autojump and autofuncs::handle_ducktap, which CL_CreateMove calls right
// after CL_ButtonBits( 1 ):
//		if ( in_ducktap.state & 1 ) { cmd->buttons |= IN_DUCK; handle_ducktap( cmd ); }
//		else handle_autojump( cmd );
// OpenAG is an HL1 SDK derivative, under the Half-Life 1 SDK licence.
//
// OpenAG's player state (onground, inwater = waterlevel > 1, walking = MOVETYPE_WALK, which
// filters out noclip and ladders) is its client prediction's: the end of the previous command,
// i.e. exactly the start of this one. Source's client has no prediction here (cl_predict 0) and
// builds commands from the last snapshot, a tick old when a frame runs several ticks, so the
// rules run where the start-of-tick state is exact: when the command is run, on the buttons the
// client sent with its intent bits (server: first thing in CBasePlayer::PlayerRunCommand;
// client prediction: CPrediction::RunCommand). That is OpenAG's own command, so the server's
// changes to it come after: a frozen player, the toggled duck, the map's forced and disabled
// buttons (player_speedmod, trigger_playermovement). Everything after (the player's buttons,
// weapons, the movement and the next command's oldbuttons) sees the buttons OpenAG's client
// would have sent, edited by the map as any command is.
//
// OpenAG's static state is kept per player and per command number, in a ring as long as the
// client's command ring (MULTIPLAYER_BACKUP, 90), so a command run again (client prediction,
// the server's re-run of the last command for a dropped packet) starts from the same state.
// When the previous command number is not there (the first command, a null command, a gap of
// dropped commands, command numbers starting over), the state starts released: OpenAG's
// statics would have kept their last value instead.
//-----------------------------------------------------------------------------
namespace
{
	struct TH1InputState_t
	{
		int		nCommand;			// the command that left this state
		bool	bJumpWasDown;		// OpenAG s_jump_was_down_last_frame
		bool	bDuckWasDown;		// OpenAG s_duck_was_down_last_frame
		bool	bDuckKeyCleared;	// OpenAG's in_duck.state &= 0: the +duck held by hand reads as
									// up until the client reports it let go (the key has to be
									// pressed again, as after OpenAG cleared the key state)
	};

	// OpenAG's player struct
	struct TH1InputPlayer_t
	{
		bool	onground;
		bool	inwater;
		bool	walking;
	};

	const int kInputRing = 90;	// commands: MULTIPLAYER_BACKUP (client c_baseentity.h)

	inline int TH1_InputSlot( int nCommand )
	{
		const int n = nCommand % kInputRing;
		return n < 0 ? n + kInputRing : n;
	}
}

static TH1InputState_t s_inputRing[ MAX_PLAYERS + 1 ][ kInputRing ];

// OpenAG autofuncs::handle_autojump
static void TrueHL1_HandleAutojump( CUserCmd *cmd, const TH1InputPlayer_t &player, TH1InputState_t &st, bool bAutojump )
{
	if ( bAutojump )	// cl_autojump->value != 0.0f
	{
		bool bShouldReleaseJump = ( !player.onground && !player.inwater && player.walking );

		// OpenAG: spam pressing and releasing jump if we're stuck in a spot where jumping still
		// results in being onground in the end of the frame. Without this check, +jump would
		// remain held and when the player exits this spot they would have to release and press
		// the jump button to start jumping again. This also helps with exiting water or ladder
		// right onto the ground.
		if ( st.bJumpWasDown && player.onground && !player.inwater && player.walking )
			bShouldReleaseJump = true;

		if ( bShouldReleaseJump )
			cmd->buttons &= ~IN_JUMP;
	}

	st.bJumpWasDown = ( cmd->buttons & IN_JUMP ) != 0;
}

// OpenAG autofuncs::handle_ducktap. bDuckIsPressed = OpenAG's ( in_duck.state & 1 ): +duck held
// by hand (the command's IN_DUCK before the ducktap adds its own).
static void TrueHL1_HandleDucktap( CUserCmd *cmd, const TH1InputPlayer_t &player, TH1InputState_t &st, bool bDuckIsPressed )
{
	bool bShouldReleaseDuck = ( !player.onground && !player.inwater && player.walking && !bDuckIsPressed );

	if ( st.bDuckWasDown && player.onground && !player.inwater && player.walking )
		bShouldReleaseDuck = true;

	if ( bShouldReleaseDuck )
	{
		cmd->buttons &= ~IN_DUCK;
		if ( bDuckIsPressed )
			st.bDuckKeyCleared = true;	// in_duck.state &= 0
	}

	st.bDuckWasDown = ( cmd->buttons & IN_DUCK ) != 0;
}

void TrueHL1_ApplyInputRules( CBasePlayer *player, CUserCmd *ucmd )
{
	const int nIntent = ucmd->buttons & IN_TH1_INTENT_MASK;
	ucmd->buttons &= ~IN_TH1_INTENT_MASK;	// not buttons: never reach m_nButtons / the move data
	if ( !TrueHL1_Active() || !player )
		return;

	const int idx = clamp( player->entindex(), 0, MAX_PLAYERS );
	const int nCommand = ucmd->command_number;
	const TH1InputState_t &prev = s_inputRing[ idx ][ TH1_InputSlot( nCommand - 1 ) ];
	TH1InputState_t st = { nCommand, false, false, false };
	if ( prev.nCommand == nCommand - 1 )
	{
		st.bJumpWasDown		= prev.bJumpWasDown;
		st.bDuckWasDown		= prev.bDuckWasDown;
		st.bDuckKeyCleared	= prev.bDuckKeyCleared;
	}

	// The state pm_shared starts this command from: the ground and water level the previous
	// command left, and HL1's move type (WALK; FLY on a brush ladder, which the adapter carries
	// while Source stays MOVETYPE_WALK; noclip, HL2 ladders, vehicles and the dead are not the
	// HL1 movement at all).
	const TH1Carry_t &carry = s_carry[ idx ];
	const bool bBrushLadder = carry.nCommand == nCommand - 1 && carry.nMoveType == TH1G_MOVETYPE_FLY;
	TH1InputPlayer_t pl;
	pl.onground	= player->GetGroundEntity() != NULL;
	pl.inwater	= player->GetWaterLevel() > 1;
	pl.walking	= TrueHL1_HandlesMove( player ) && !bBrushLadder;

	// After OpenAG cleared in_duck.state, the +duck key still held stays up until it is released.
	if ( st.bDuckKeyCleared )
	{
		if ( ucmd->buttons & IN_DUCK )
			ucmd->buttons &= ~IN_DUCK;
		else
			st.bDuckKeyCleared = false;
	}

	if ( nIntent & IN_TH1_DUCKTAP )
	{
		const bool bDuckIsPressed = ( ucmd->buttons & IN_DUCK ) != 0;
		ucmd->buttons |= IN_DUCK;
		TrueHL1_HandleDucktap( ucmd, pl, st, bDuckIsPressed );	// ducktap takes priority over autojump
	}
	else
	{
		TrueHL1_HandleAutojump( ucmd, pl, st, ( nIntent & IN_TH1_AUTOJUMP ) != 0 );
	}

	s_inputRing[ idx ][ TH1_InputSlot( nCommand ) ] = st;
}

//-----------------------------------------------------------------------------
// HL1 engine callbacks (truehl1_pmglue.c forwards pm_shared's calls here)
//-----------------------------------------------------------------------------

// Source hull trace with the HL1 hull, MASK_PLAYERSOLID and the player movement filter.
// The box is passed centred on the hull centre, so no feet/centre conversion is needed.
extern "C" void TH1C_PlayerTrace( const float *start, const float *end, const float *mins, const float *maxs, th1g_trace_t *out )
{
	V_memset( out, 0, sizeof( *out ) );
	out->fraction = 1.0f;
	out->ent = -1;
	TH1_Copy( out->endpos, TH1_Vec( end ) );
	if ( !s_tick.gm )
		return;

	trace_t tr;
	s_tick.gm->TryTouchGround( TH1_Vec( start ), TH1_Vec( end ), TH1_Vec( mins ), TH1_Vec( maxs ),
		s_tick.gm->PlayerSolidMask(), COLLISION_GROUP_PLAYER_MOVEMENT, tr );

	out->allsolid	= tr.allsolid ? 1 : 0;
	out->startsolid	= tr.startsolid ? 1 : 0;
	out->fraction	= tr.fraction;
	if ( tr.fraction != 1.0f )
		TH1_Copy( out->endpos, tr.endpos );	// a full move ends exactly at end, as in HL1
	TH1_Copy( out->normal, tr.plane.normal );
	out->dist		= tr.plane.dist;

	const bool bHit = tr.fraction < 1.0f || tr.startsolid || tr.allsolid;
	out->ent = bHit ? TH1_PhysentFor( tr.m_pEnt ) : -1;
	if ( bHit && s_numTraceRecs < kMaxTraceRecs )
	{
		TH1TraceRec_t &rec = s_traceRecs[ s_numTraceRecs++ ];
		rec.tr = tr;
		rec.tr.startpos.z	+= mins[ 2 ];	// hull centre -> feet
		rec.tr.endpos.z		+= mins[ 2 ];
		if ( !rec.tr.m_pEnt )
			rec.tr.m_pEnt = TH1_PhysentEntity( out->ent );
		rec.ent = out->ent;
		out->cookie = s_numTraceRecs;
	}
}

// PM_Friction's edge probe found nothing (truehl1_pmglue.c th1g_trace_hull): is the ground ahead a
// displacement? The probe's hull is swept down from 54 units above the player's hull centre (its bottom
// then clears any walkable slope within the probe's footprint: a box that starts in a displacement
// passes through it) to the probe's end; a first hit on a displacement surface is ground HL1's solid
// world would have under the floor. When that start is in solid (a low ceiling), the sweep starts at the
// hull centre's height instead. Anything else (no hit, a brush, an entity, a start in solid) leaves the
// probe as it was: brush ground already stops the probe itself. Not recorded as a trace of the tick.
extern "C" int TH1C_DisplacementBelow( const float *start, const float *end, const float *mins, const float *maxs, float originz )
{
	if ( !s_tick.gm )
		return 0;
	const float flHeights[ 2 ] = { originz + 54.0f, originz };
	for ( int i = 0; i < 2; i++ )
	{
		trace_t tr;
		s_tick.gm->TryTouchGround( Vector( start[ 0 ], start[ 1 ], flHeights[ i ] ), TH1_Vec( end ), TH1_Vec( mins ),
			TH1_Vec( maxs ), s_tick.gm->PlayerSolidMask(), COLLISION_GROUP_PLAYER_MOVEMENT, tr );
		if ( tr.startsolid )
			continue;
		return ( tr.fraction < 1.0f && tr.IsDispSurface() ) ? 1 : 0;
	}
	return 0;
}

// Source point contents -> HL1 codes. Solid wins over water, water over ladder (the
// reference harness's order); a water current is kept in *truecontents (HL1 CONTENTS_CURRENT_*,
// which PM_CheckWater turns into base velocity). Source has no lava; slime stays slime.
// A grate or fence (CONTENTS_GRATE) is a solid brush in HL1 ('{' textures); a brush ladder carries
// GRATE too and stays a ladder, as in the reference harness. The GRATE comes from the ladder's
// material (tools/toolsinvisibleladder: its %compile* flags), so vbsp writes LADDER|TRANSLUCENT|GRATE.
extern "C" int TH1C_PointContents( const float *p, int *truecontents )
{
	const int c = enginetrace->GetPointContents( TH1_Vec( p ) );
	int nContents = TH1G_CONTENTS_EMPTY;
	int nTrue;

	if ( ( c & ( CONTENTS_SOLID | CONTENTS_WINDOW ) ) || ( ( c & CONTENTS_GRATE ) && !( c & CONTENTS_LADDER ) ) )
		nContents = TH1G_CONTENTS_SOLID;
	else if ( c & CONTENTS_SLIME )
		nContents = TH1G_CONTENTS_SLIME;
	else if ( c & CONTENTS_WATER )
		nContents = TH1G_CONTENTS_WATER;
	else if ( c & CONTENTS_LADDER )
		nContents = TH1G_CONTENTS_LADDER;

	nTrue = nContents;
	if ( nContents == TH1G_CONTENTS_WATER )
	{
		if ( c & CONTENTS_CURRENT_0 )			nTrue = TH1G_CONTENTS_CURRENT_0;
		else if ( c & CONTENTS_CURRENT_90 )		nTrue = TH1G_CONTENTS_CURRENT_90;
		else if ( c & CONTENTS_CURRENT_180 )	nTrue = TH1G_CONTENTS_CURRENT_180;
		else if ( c & CONTENTS_CURRENT_270 )	nTrue = TH1G_CONTENTS_CURRENT_270;
		else if ( c & CONTENTS_CURRENT_UP )		nTrue = TH1G_CONTENTS_CURRENT_UP;
		else if ( c & CONTENTS_CURRENT_DOWN )	nTrue = TH1G_CONTENTS_CURRENT_DOWN;
	}
	if ( truecontents )
		*truecontents = nTrue;
	return nContents;
}

static void TH1_Emit( CBasePlayer *player, int nChannel, const char *pszSound, float flVolume, soundlevel_t level, int nFlags, int nPitch )
{
	// Source's predicted emit path: the server leaves the predicting player out (the
	// suppressed host), and the client plays the sound itself on the first prediction.
	const Vector &vecOrigin = s_tick.mv->GetAbsOrigin();
	CRecipientFilter filter;
	filter.AddRecipientsByPAS( vecOrigin );
	filter.UsePredictionRules();

	EmitSound_t ep;
	ep.m_nChannel		= nChannel;
	ep.m_pSoundName		= pszSound;
	ep.m_flVolume		= flVolume;
	ep.m_SoundLevel		= level;
	ep.m_nFlags			= nFlags;
	ep.m_nPitch			= nPitch;
	ep.m_pOrigin		= &vecOrigin;
	CBaseEntity::EmitSound( filter, player->entindex(), ep );
}

// HL1 plays its own step / ladder / wade samples here (not in HL2 content and not
// redistributable): the sample name only says which kind of surface; the sound is the HL2
// footstep of that surface, at HL1's volume and in HL1's rhythm (pm_shared's timers).
// pl_fallpain* exists in HL2 and plays as is.
// pl_wade also stands for swimming: pm_shared plays it at volume 1 for a swim stroke (PM_Jump in
// the water, every flSwimTime 1000 ms) and on entering or leaving the water (PM_PlayWaterSounds);
// the wading step (PM_PlayStepSound STEP_WADE) is 0.65, x 0.35 ducked. At those two places HL2
// plays Player.Swim (CGameMovement::CheckJumpButton, FullWalkMove), so that is its sound here.
extern "C" void TH1C_PlaySound( int channel, const char *sample, float volume, float attenuation, int fFlags, int pitch, int stepleft )
{
	CBasePlayer *player = s_tick.player;
	if ( !s_tick.runfuncs || !player || !sample )
		return;

	if ( !Q_strnicmp( sample, "player/pl_fallpain", 18 ) )
	{
		TH1_Emit( player, channel == TH1G_CHAN_VOICE ? CHAN_VOICE : CHAN_BODY, sample, volume,
			ATTN_TO_SNDLVL( attenuation ), fFlags, pitch );
		return;
	}
	if ( Q_strnicmp( sample, "player/pl_", 10 ) )
		return;	// pm_shared plays nothing else outside TFC

	if ( !Q_strnicmp( sample, "player/pl_wade", 14 ) && volume >= 1.0f )
	{
		CSoundParameters params;
		if ( CBaseEntity::GetParametersForSound( "Player.Swim", params, NULL ) )
			TH1_Emit( player, CHAN_BODY, params.soundname, volume, params.soundlevel, 0, params.pitch );
		return;
	}

	IPhysicsSurfaceProps *physprops = MoveHelper()->GetSurfaceProps();
	surfacedata_t *psurface = NULL;
	if ( !Q_strnicmp( sample, "player/pl_ladder", 16 ) )
		psurface = physprops->GetSurfaceData( physprops->GetSurfaceIndex( "ladder" ) );
	else if ( !Q_strnicmp( sample, "player/pl_wade", 14 ) )
		psurface = physprops->GetSurfaceData( physprops->GetSurfaceIndex( "wade" ) );
	else if ( !Q_strnicmp( sample, "player/pl_slosh", 15 ) )
		psurface = physprops->GetSurfaceData( physprops->GetSurfaceIndex( "water" ) );
	else
	{
		// pl_step / metal / dirt / duct / grate / tile: the surface under the player
		psurface = s_nStepSurface >= 0 ? physprops->GetSurfaceData( s_nStepSurface ) : player->GetSurfaceData();
		if ( !psurface )
			psurface = physprops->GetSurfaceData( physprops->GetSurfaceIndex( "concrete" ) );
	}
	if ( !psurface )
		return;

	// pm_shared's irand 0/1 = right foot, 2/3 = left foot: iStepLeft after its toggle
	const unsigned short nStepSound = stepleft ? psurface->sounds.stepleft : psurface->sounds.stepright;
	if ( !nStepSound )
		return;

	CSoundParameters params;
	if ( !CBaseEntity::GetParametersForSound( physprops->GetString( nStepSound ), params, NULL ) )
		return;
	TH1_Emit( player, CHAN_BODY, params.soundname, volume, params.soundlevel, 0, params.pitch );
}

// HL1 traces the texture under the player to pick the step volume and rhythm by texture
// type. Here: the Source surface under the hull centre, named "TH1MAT_<game material>" --
// the built-in materials.txt of truehl1_pmglue.c maps that back to the same letter.
extern "C" const char *TH1C_TraceTexture( int ground, const float *vstart, const float *vend )
{
	static char s_szName[ 16 ];

	s_nStepSurface = -1;
	if ( ground < 0 || !s_tick.player )
		return NULL;

	trace_t tr;
	UTIL_TraceLine( TH1_Vec( vstart ), TH1_Vec( vend ), MASK_PLAYERSOLID, s_tick.player, COLLISION_GROUP_PLAYER_MOVEMENT, &tr );
	if ( tr.fraction == 1.0f )
		return NULL;

	surfacedata_t *psurface = MoveHelper()->GetSurfaceProps()->GetSurfaceData( tr.surface.surfaceProps );
	if ( !psurface )
		return NULL;
	s_nStepSurface = tr.surface.surfaceProps;

	const char c = psurface->game.material;
	if ( c < 'A' || c > 'Z' )
		return NULL;
	Q_snprintf( s_szName, sizeof( s_szName ), "TH1MAT_%c", c );
	return s_szName;
}

// HL1's engine runs the touch between the player and what it is stuck in (server only).
extern "C" void TH1C_StuckTouch( int hitent, const th1g_trace_t *t )
{
#ifdef GAME_DLL
	if ( !s_tick.player || !t )
		return;
	trace_t tr;
	TH1_SourceTrace( *t, ( s_tick.player->GetFlags() & FL_DUCKING ) ? -kCentreDucked : -kCentreStanding, tr );
	if ( !tr.m_pEnt )
		tr.m_pEnt = TH1_PhysentEntity( hitent );
	if ( tr.m_pEnt && tr.m_pEnt != s_tick.player )
		MoveHelper()->AddToTouched( tr, s_tick.mv->m_vecVelocity );
#else
	NOTE_UNUSED( hitent );
	NOTE_UNUSED( t );
#endif
}

// Game time, not the wall clock: PM_CheckStuck's throttle then behaves the same in demos,
// in client prediction (curtime from the tick base) and in pmref (msec run so far).
// Monotonic per DLL: pm_shared keeps the last check time in a static table it never resets,
// and game time restarts on map, changelevel and load. A time from an earlier level would make
// every later check "too soon" until curtime caught up, freezing a stuck player. Whenever
// curtime drops below the last raw value, the offset grows by the drop, so the result never
// goes backwards (and steps with game time otherwise).
extern "C" double TH1C_FloatTime( void )
{
	static double s_flLastRaw = 0.0;
	static double s_flOffset = 0.0;

	const double flRaw = gpGlobals->curtime;
	if ( flRaw < s_flLastRaw )
		s_flOffset += s_flLastRaw - flRaw;
	s_flLastRaw = flRaw;
	return flRaw + s_flOffset;
}

extern "C" void TH1C_Print( int developer, const char *text )
{
	if ( developer )
		DevMsg( "%s", text );
	else
		Msg( "%s", text );
}
