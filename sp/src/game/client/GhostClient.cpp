#include "cbase.h"
#include "convar.h"
#include "icvar.h"
#include "cdll_client_int.h"
#include "igamesystem.h"
#include "c_ghost_animating.h"
#include "c_baseplayer.h"
#include "inputsystem/iinputsystem.h"
#include "gh_demo_client_api.h"
#include "sgt_host_bridge.h"
#include "gh_verify_api.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// C_GhostAnimating - client side of the ghosts' networked base (see
// c_ghost_animating.h / server GhostAnimating.h).
//-----------------------------------------------------------------------------

IMPLEMENT_CLIENTCLASS_DT( C_GhostAnimating, DT_GhostAnimating, CGhostAnimating )
	RecvPropFloat( RECVINFO( m_flGhostEyePitch ) ),
	RecvPropFloat( RECVINFO( m_flGhostEyeZ ) ),
	RecvPropInt( RECVINFO( m_iGhostWeapon ) ),
	RecvPropInt( RECVINFO( m_iGhostHealth ) ),
	RecvPropInt( RECVINFO( m_iGhostArmor ) ),
	RecvPropInt( RECVINFO( m_iGhostClip ) ),
	RecvPropInt( RECVINFO( m_iGhostAmmo ) ),
	RecvPropFloat( RECVINFO( m_flGhostSpeed ) ),
	RecvPropString( RECVINFO( m_szGhostLabel ) ),
	RecvPropInt( RECVINFO( m_iGhostKeys ) ),
END_RECV_TABLE()

CUtlVector< C_GhostAnimating * > C_GhostAnimating::s_Ghosts;

C_GhostAnimating::C_GhostAnimating()
	: m_iv_flGhostEyePitch( "C_GhostAnimating::m_iv_flGhostEyePitch" )
	, m_iv_flGhostEyeZ( "C_GhostAnimating::m_iv_flGhostEyeZ" )
{
	m_flGhostEyePitch = 0.0f;
	m_flGhostEyeZ = 64.0f;
	m_iGhostWeapon = 0;
	m_iGhostHealth = -1;
	m_iGhostArmor = -1;
	m_iGhostClip = -1;
	m_iGhostAmmo = -1;
	m_flGhostSpeed = 0.0f;
	m_szGhostLabel[0] = 0;
	m_iGhostKeys = 0;
	m_angGhostEyeAngles.Init();
	m_bWasFirstPersonHidden = false;
	// Interpolate the pitch like the model's own angles, so the first-person
	// spectator view turns smoothly instead of stepping at snapshot rate.
	AddVar( &m_flGhostEyePitch, &m_iv_flGhostEyePitch, LATCH_SIMULATION_VAR );
	// Same for the eye height, so the crouch transition slides instead of popping.
	AddVar( &m_flGhostEyeZ, &m_iv_flGhostEyeZ, LATCH_SIMULATION_VAR );

	s_Ghosts.AddToTail( this );
}

C_GhostAnimating::~C_GhostAnimating()
{
	s_Ghosts.FindAndRemove( this );
}

bool C_GhostAnimating::IsLocalPlayerWatchingInEye()
{
	C_BasePlayer *pl = C_BasePlayer::GetLocalPlayer();
	return pl && pl->GetObserverMode() == OBS_MODE_IN_EYE && pl->GetObserverTarget() == this;
}

const QAngle& C_GhostAnimating::EyeAngles()
{
	// The model itself is yaw-only (a pitched body would tilt the whole player
	// model); the real view pitch travels in m_flGhostEyePitch.
	m_angGhostEyeAngles = QAngle( m_flGhostEyePitch, GetAbsAngles()[YAW], 0 );
	return m_angGhostEyeAngles;
}

Vector C_GhostAnimating::EyePosition()
{
	// Networked eye height over the origin - follows the ghost's duck state, so
	// a first-person spectator's camera crouches through gaps with the ghost.
	float flEyeZ = m_flGhostEyeZ;
	if ( flEyeZ < 4.0f || flEyeZ > 128.0f )
		flEyeZ = 64.0f;	// old server / bad data - standing height
	return GetAbsOrigin() + Vector( 0, 0, flEyeZ );
}

bool C_GhostAnimating::ShouldDraw()
{
	// True first person: never render the model you are looking out of.
	if ( IsLocalPlayerWatchingInEye() )
		return false;
	return BaseClass::ShouldDraw();
}

void C_GhostAnimating::OnDataChanged( DataUpdateType_t type )
{
	BaseClass::OnDataChanged( type );
	if ( type == DATA_UPDATE_CREATED )
	{
		// Think every frame: observer mode/target live on the player, so this
		// entity gets no data change when they flip - re-check visibility here.
		SetNextClientThink( CLIENT_THINK_ALWAYS );
	}
}

void C_GhostAnimating::ClientThink()
{
	BaseClass::ClientThink();
	bool bHidden = IsLocalPlayerWatchingInEye();
	if ( bHidden != m_bWasFirstPersonHidden )
	{
		m_bWasFirstPersonHidden = bHidden;
		UpdateVisibility();
	}
}

//-----------------------------------------------------------------------------
// Watches the client's own in-game state and notifies the server the instant
// it becomes fully in-game (engine->IsInGame() == cl.IsActive() ==
// SignOnState==Full). That is the exact boundary SourceSplit times sessions
// from; the server-side activation callbacks fire a few ticks earlier, before
// the first full snapshot arrives, which is what made the run timer drift ahead
// on every load. The server resumes the run timer when it receives "_gh_ingame".
//-----------------------------------------------------------------------------

class CGhostIngameNotifier : public CAutoGameSystemPerFrame
{
public:
	CGhostIngameNotifier() : CAutoGameSystemPerFrame("CGhostIngameNotifier"), m_bWasInGame(false) {}

	virtual void Update(float frametime)
	{
		GhDemoUpdate(); // also drain finalization requests outside a live map
		bool bInGame = engine->IsInGame();
		if (bInGame && !m_bWasInGame)
		{
			engine->ServerCmd("_gh_ingame\n");
			GhVerify()->OnClientInGame(); // after _gh_ingame (gh_verify_api.h)
		}
		m_bWasInGame = bInGame;

	}

	// Reset across level shutdowns so the next level's transition to in-game is
	// detected as a fresh rising edge.
	virtual void LevelShutdownPostEntity()
	{
		m_bWasInGame = false;
	}

private:
	bool m_bWasInGame;
};

static CGhostIngameNotifier g_GhostIngameNotifier;

#ifdef WIN32
typedef void (__fastcall *DispatchFn)(void* pCmd, void* edx, const CCommand& command);
// ConCommandBase: 10 virtuals (indices 0-9)
// ConCommand adds: AutoCompleteSuggest(10), CanAutoComplete(11), Dispatch(12)
static const int kDispatchIndex = 12;
#else
typedef void (*DispatchFn)(void* pCmd, const CCommand& command);
// Itanium C++ ABI has D1+D0 destructor slots (11 virtuals in ConCommandBase, 0-10)
// ConCommand adds: AutoCompleteSuggest(11), CanAutoComplete(12), Dispatch(13)
static const int kDispatchIndex = 13;
#endif

static void** s_pQuitHookedVtable = NULL;
// The vtable each command had before we redirected it, and the command itself.
//
// Kept so the hook can be taken back off. It never could be: the replacement
// vtable is malloc'd out of client.dll's heap while "bind" and "unbind" belong
// to the ENGINE, which outlives this DLL - so an unload left two engine
// commands pointing their vtable at memory that had gone, and the next bind
// was a crash rather than a leak.
static void** s_pQuitOrigVtable = NULL;
static ConCommand* s_pHookedQuit = NULL;
static DispatchFn s_OriginalQuitDispatch = NULL;
// "exit" is a second engine command sharing quit's callback, so it needs the
// same immediate cancellation path for native demo playback.
static void** s_pExitHookedVtable = NULL;
static void** s_pExitOrigVtable = NULL;
static ConCommand* s_pHookedExit = NULL;
static DispatchFn s_OriginalExitDispatch = NULL;

struct GhDemoCommandHook {
	const char* name; ConCommand* command; void** originalTable; void** hookedTable; DispatchFn dispatch;
	// Left in place at teardown under another layer's hook: pass-through only.
	bool orphan;
};
static GhDemoCommandHook s_DemoHooks[] = {
    { "stopdemo" }, { "playdemo" }, { "timedemo" }, { "timedemoquit" }, { "disconnect" },
    { "load" }, { "map" }, { "changelevel" }, { "restart" }, { "reload" },
    { "gameui_activate" }, { "toggleconsole" }, { "showconsole" },
    { "map_background" }, { "startupmenu" },
    { "demoui" } // Shift+F2: the viewer bar while a demo plays (gh_demo_bar.h)
};
#ifdef WIN32
static void __fastcall DemoCommandDispatchHook(void* thisPtr, void* edx, const CCommand& command) {
#else
static void DemoCommandDispatchHook(void* thisPtr, const CCommand& command) {
#endif
	for (int i = 0; i < ARRAYSIZE(s_DemoHooks); ++i) {
		GhDemoCommandHook& hook = s_DemoHooks[i];
		if (hook.command == thisPtr) {
            if(!hook.orphan&&GhDemoRecordedCommand(command))return; // the playing demo's own disconnect: never run
            if(!hook.orphan&&GhDemoExternalCommand(command))return;
            if(!hook.orphan)GhOptimizeBridge_HostEvent(SGT_PHASE_CLIENT_COMMAND,NULL,false,0,const_cast<CCommand*>(&command));
#ifdef WIN32
			hook.dispatch(thisPtr, edx, command); return;
#else
			hook.dispatch(thisPtr, command); return;
#endif
		}
	}
}

// Quit/exit cancel a native demo viewer, then forward the original command
// immediately. A prompt only opens an engine dialog, so it has no quit effects.
// Native recording needs live frames to finish; shutdown cannot promise its
// final runtime records once the engine has already closed the segment.
#ifdef WIN32
static void QuitDispatch(DispatchFn original, void* thisPtr, void* edx, const CCommand& command)
#else
static void QuitDispatch(DispatchFn original, void* thisPtr, const CCommand& command)
#endif
{
    // A quit the playing demo recorded (its runner closed the game mid-run) never closes the viewer's game.
    if (GhDemoRecordedCommand(command))
        return;
    if (!command.FindArg("prompt")) {
        if (GhDemoRunActive() && engine->IsConnected() && !engine->IsPlayingDemo())
            Warning("[GH demos] Quitting during native recording: final demo evidence may be incomplete. Use gh_stop and wait for its report before quitting to retain final evidence.\n");
        GhOptimizeBridge_HostEvent(SGT_PHASE_CLIENT_COMMAND,NULL,false,0,const_cast<CCommand*>(&command));
        GhDemoCancelPlayback();
    }
#ifdef WIN32
    original(thisPtr, edx, command);
#else
    original(thisPtr, command);
#endif
}

#ifdef WIN32
static void __fastcall QuitDispatchHook(void* thisPtr, void* edx, const CCommand& command)
{
	QuitDispatch(s_OriginalQuitDispatch, thisPtr, edx, command);
}

static void __fastcall ExitDispatchHook(void* thisPtr, void* edx, const CCommand& command)
{
	QuitDispatch(s_OriginalExitDispatch, thisPtr, edx, command);
}
#else
static void QuitDispatchHook(void* thisPtr, const CCommand& command)
{
	QuitDispatch(s_OriginalQuitDispatch, thisPtr, command);
}

static void ExitDispatchHook(void* thisPtr, const CCommand& command)
{
	QuitDispatch(s_OriginalExitDispatch, thisPtr, command);
}
#endif

static bool InstallConCommandHook(ConCommand* pCmd, void**& pHookedVtable, void**& pOrigVtableOut,
	DispatchFn& pOriginal, void* pHookFn)
{
	if (!pCmd)
		return false;

	void*** ppVtable = (void***)pCmd;
	void** pOrigVtable = *ppVtable;
	pOrigVtableOut = pOrigVtable;

#ifdef WIN32
	size_t vtableSize = (kDispatchIndex + 1) * sizeof(void*);
	pHookedVtable = (void**)malloc(vtableSize);
	if (!pHookedVtable)
		return false;
	memcpy(pHookedVtable, pOrigVtable, vtableSize);
#else
	// Preserve Itanium ABI prefix slots [-2] (offset-to-top) and [-1] (typeinfo)
	size_t vtableSize = (kDispatchIndex + 3) * sizeof(void*);
	void** raw = (void**)malloc(vtableSize);
	if (!raw)
		return false;
	memcpy(raw, pOrigVtable - 2, vtableSize);
	pHookedVtable = raw + 2;
#endif
	pOriginal = (DispatchFn)pOrigVtable[kDispatchIndex];
	pHookedVtable[kDispatchIndex] = pHookFn;

	*ppVtable = pHookedVtable;
	return true;
}

static void FreeHookedVtable(void** pHookedVtable)
{
	if (!pHookedVtable) return;
#ifdef WIN32
	free(pHookedVtable);
#else
	free(pHookedVtable - 2);
#endif
}

void InstallGhostBindHook()
{
	for (int i = 0; i < ARRAYSIZE(s_DemoHooks); ++i) {
		GhDemoCommandHook& hook = s_DemoHooks[i];
		ConCommand* command = g_pCVar->FindCommand(hook.name);
		if (InstallConCommandHook(command, hook.hookedTable, hook.originalTable, hook.dispatch, (void*)DemoCommandDispatchHook))
			hook.command = command;
	}
	ConCommand* pQuit = g_pCVar->FindCommand("quit");
	if (pQuit)
	{
		if (InstallConCommandHook(pQuit, s_pQuitHookedVtable, s_pQuitOrigVtable,
			s_OriginalQuitDispatch, (void*)QuitDispatchHook))
			s_pHookedQuit = pQuit;
	}

	ConCommand* pExit = g_pCVar->FindCommand("exit");
	if (pExit)
	{
		if (InstallConCommandHook(pExit, s_pExitHookedVtable, s_pExitOrigVtable,
			s_OriginalExitDispatch, (void*)ExitDispatchHook))
			s_pHookedExit = pExit;
	}
}

//-----------------------------------------------------------------------------
// Put "quit", "exit" and the demo commands back the way they were.
//
// Must run before client.dll is unloaded, or the engine keeps commands whose
// vtable pointer aims into this DLL's freed heap.
//-----------------------------------------------------------------------------
void RemoveGhostBindHook()
{
	GhDemoCancelPlayback();
	for (int i = 0; i < ARRAYSIZE(s_DemoHooks); ++i) {
		GhDemoCommandHook& hook = s_DemoHooks[i];
		if (hook.orphan) continue;
		if (hook.command && hook.hookedTable && *(void***)hook.command != hook.hookedTable) {
			// Another layer sits on ours (the server's cheat hooks on load and
			// reload, its spectate hooks on load, reload, restart and
			// disconnect; the engine shuts the client down before the server).
			// Its unhook will put our table back, so never free it (demos M8,
			// as the server's orphan logic). Our table becomes a plain copy of
			// the engine's, whose Dispatch no longer enters this DLL, so it
			// stays valid after client.dll is unloaded; the layer above still
			// calls our function until then, which only passes the command on.
			hook.hookedTable[kDispatchIndex] = (void*)hook.dispatch;
			hook.orphan = true;
			continue;
		}
		if (hook.command && hook.hookedTable) *(void***)hook.command = hook.originalTable;
		FreeHookedVtable(hook.hookedTable); hook.command = NULL; hook.originalTable = hook.hookedTable = NULL;
	}
	if (s_pHookedQuit && s_pQuitOrigVtable)
	{
		*(void***)s_pHookedQuit = s_pQuitOrigVtable;
		s_pHookedQuit = NULL;
		s_pQuitOrigVtable = NULL;
	}
	if (s_pHookedExit && s_pExitOrigVtable)
	{
		*(void***)s_pHookedExit = s_pExitOrigVtable;
		s_pHookedExit = NULL;
		s_pExitOrigVtable = NULL;
	}

	// Only now: freeing these while a command still pointed at one would be the
	// very bug this exists to prevent.
	FreeHookedVtable(s_pQuitHookedVtable);
	s_pQuitHookedVtable = NULL;
	FreeHookedVtable(s_pExitHookedVtable);
	s_pExitHookedVtable = NULL;
	s_OriginalExitDispatch = NULL;
}

//-----------------------------------------------------------------------------
// Chapter runs (individual levels; gh_chapters.h, server gh_chapter_run.h): the
// commands. They are this DLL's so that a key works from the main menu too -
// a server.dll command does not run without a server - and they only hand the
// command to server.dll, which holds the run and says everything.
//-----------------------------------------------------------------------------
#include "gh_chapters.h"
#include "gh_posix_module.h"

static void GhChapterCommand( const CCommand &args )
{
#ifdef WIN32
	CreateInterfaceFn factory = Sys_GetFactory( "server.dll" );
#else
	CreateInterfaceFn factory = GhPosixGetLoadedFactory( "server.so" );
#endif
	IGhChapterRun *run = factory ? (IGhChapterRun *)factory( GH_CHAPTER_RUN_INTERFACE, NULL ) : NULL;
	if ( run )
		run->Command( args.Arg( 0 ), args.ArgC() > 1 ? args.Arg( 1 ) : NULL );
	else
		Warning( "[Chapter run] This server.dll has no chapter runs.\n" );
}

static ConCommand gh_chapter( "gh_chapter", GhChapterCommand,
	"Starts a chapter run (an individual level): gh_chapter <1-14>. Loads the chapter's first map as New Game does; "
	"the run starts and ends by itself. Does nothing while a run is going. Without a number: the 14 levels and their commands.",
	FCVAR_DONTRECORD );
#define GH_CHAPTER_COMMAND( n, slug, text ) \
	static ConCommand gh_chapter_##slug( "gh_chapter_" #slug, GhChapterCommand, \
		"Starts a chapter run of level " #n ", " text ". Same as gh_chapter " #n ".", FCVAR_DONTRECORD );
GH_CHAPTER_COMMAND( 1, point_insertion, "Point Insertion (d1_trainstation_01 .. d1_trainstation_04)" )
GH_CHAPTER_COMMAND( 2, red_letter_day, "A Red Letter Day (d1_trainstation_05 .. d1_trainstation_06)" )
GH_CHAPTER_COMMAND( 3, route_kanal, "Route Kanal (d1_canals_01 .. d1_canals_05)" )
GH_CHAPTER_COMMAND( 4, water_hazard, "Water Hazard (d1_canals_06 .. d1_canals_13)" )
GH_CHAPTER_COMMAND( 5, black_mesa_east, "Black Mesa East (d1_eli_01 .. d1_eli_02)" )
GH_CHAPTER_COMMAND( 6, ravenholm, "We Don't Go To Ravenholm... (d1_town_01 .. d1_town_05)" )
GH_CHAPTER_COMMAND( 7, highway_17, "Highway 17 (d2_coast_01 .. d2_coast_07)" )
GH_CHAPTER_COMMAND( 8, sandtraps, "Sandtraps (d2_coast_09 .. d2_prison_01)" )
GH_CHAPTER_COMMAND( 9, nova_prospekt, "Nova Prospekt (d2_prison_02 .. d2_prison_05)" )
GH_CHAPTER_COMMAND( 10, entanglement, "Entanglement (d2_prison_06 .. d3_c17_01)" )
GH_CHAPTER_COMMAND( 11, anticitizen_one, "Anticitizen One (d3_c17_02 .. d3_c17_08)" )
GH_CHAPTER_COMMAND( 12, follow_freeman, "Follow Freeman! (d3_c17_09 .. d3_c17_13)" )
GH_CHAPTER_COMMAND( 13, our_benefactors, "Our Benefactors (d3_citadel_01 .. d3_citadel_05)" )
GH_CHAPTER_COMMAND( 14, dark_energy, "Dark Energy (d3_breen_01)" )
#undef GH_CHAPTER_COMMAND
