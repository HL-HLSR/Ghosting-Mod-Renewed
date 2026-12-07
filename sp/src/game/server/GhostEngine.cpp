#include "cbase.h"

#include "GhostEngine.h"
#include <string>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <fstream>
#include "filesystem.h"
#include "ghosthud.h"
#include "timer.h"
#include "toolframework/ienginetool.h"

// Defined in gameinterface.cpp, fetched in CServerGameDLL::DLLInit.
extern IEngineTool *enginetools;
#include "GhostUtils.h"
#include "GhostRecord.h"
#include "gh_demo_rd.h"
#include "tier1/checksum_crc.h"
#include "tier1/checksum_sha1.h"
#include "engine/baseautocompletefilelist.h"

// For gh_spectate: resolving online ghosts by name (SFML redefines some
// windows macros, hence the 4005 silence - same as gameinterface.cpp).
#pragma warning( disable : 4005 )
#include "GhostOnlineEngine.h"
#include "in_buttons.h"
#include "recipientfilter.h"	// CSingleUserRecipientFilter for the spectate HUD msg
#include "GhostAnimating.h"	// networked ghost base (eye pitch + weapon id)
#include "ghost_weapons.h"	// weapon id -> viewmodel for the first-person spectator
#include "baseviewmodel.h"	// the spectator's viewmodel entity

#include "gh_load_profile.h"
#include "gh_livesplit_detect.h"	// GhLsd_StartAllowed: no run without LiveSplit attached
#include "gh_demo_restart_policy.h"	// GhRun_StartsAtStartPoint
#include "tier0/memdbgon.h"

unsigned char GhostEngine::ghostRed = 237;
unsigned char GhostEngine::ghostGreen = 133;
unsigned char GhostEngine::ghostBlue = 60;
unsigned char GhostEngine::trailRed = 237;
unsigned char GhostEngine::trailGreen = 133;
unsigned char GhostEngine::trailBlue = 60;
unsigned char GhostEngine::trailLength = 5;

//Is the engine supporting any ghosts right now?
bool GhostEngine::isActive() {
	return (ghosts.Count() != 0);// || (onlineGhosts.Count() != 0);
}

static ConVar gh_realtime("gh_realtime", "0", FCVAR_CHEAT | FCVAR_REPLICATED, "Use Plat_FloatTime (the real time) instead game time");

float GhostEngine::GetPlayTime()
{
	return gh_realtime.GetBool() ? Plat_FloatTime() : GhostEngine::flPlayTime;
}

bool GhostEngine::HasHostTick()
{
	return enginetools != NULL;
}

// host_tickcount is a process-lifetime monotonic counter in the engine; it never
// resets across maps/saves/loads (unlike sv.m_nTickCount == gpGlobals->tickcount,
// which the engine rewinds to the saved time on load - host_saverestore.cpp). This
// is the exact clock SourceSplit accumulates from, so BlaTimer reads it too to stay
// tick-for-tick aligned. Fall back to the server tick if IEngineTool is missing.
int GhostEngine::GetHostTick()
{
	return enginetools ? enginetools->HostTick() : gpGlobals->tickcount;
}

GhostEngine* GhostEngine::instance = NULL;

GhostEngine* GhostEngine::getEngine() {
	if (instance == NULL) {
		instance = new GhostEngine();
		instance->initVars();
	}
	return instance;
}


static void listRunC(const CCommand &args) {
	GhostUtils::listRun(args.Arg(1));
}

CON_COMMAND_AUTOCOMPLETEFILE(gh_listrun, listRunC, "Gives an in-depth look at a ghost file.", "runs", run);

static ConVar autoRecord("gh_autorecord", "1", FCVAR_ARCHIVE | FCVAR_REPLICATED, "Auto records the ghost file for you.\n 1 = on, 0 = off");
ConVar gh_autoplay("gh_autoplay", "", FCVAR_REPLICATED, "Auto play the ghosts runs.\nExample: gh_autoplay \"run1.run/run2.run/run3.run\"");
bool GhostEngine::shouldAutoRecord() {
	return autoRecord.GetBool();
}


static void onTrailLengthChange(IConVar *var, const char* pOldValue, float fOldValue) {
	int toCheck = ((ConVar*)var)->GetInt();
	//Msg("Trail length change: new %i | old: %i\n", toCheck, (int)fOldValue);
	if (toCheck == (int)fOldValue) return;
	if (toCheck < 0) {
		var->SetValue(((ConVar*)var)->GetDefault());
	}

	GhostEngine::trailLength = (unsigned char)((ConVar*)var)->GetInt();
	GhostOnlineEngine::getEngine()->sendAppearance();
}
static ConVar spriteLength("gh_trail_length", "5", 
						   FCVAR_ARCHIVE | FCVAR_REPLICATED, 
						   "How long the trail of the ghost lasts in seconds.\n0 = no trail drawn for your ghost.", 
						   onTrailLengthChange);
unsigned char GhostEngine::getTrailLength() {
	return (unsigned char) spriteLength.GetInt();
}


// gh_ghost_color / gh_trail_color value: exactly "R G B", each 0..255.
// The old GhostUtils::getColor (now removed; this is the only colour parser)
// could not report failure - it answered with the default orange - so the
// callbacks used "red != 237" as the success test, which
// rejected every real colour with red 237 (the default itself included) and
// left the cvar and the colour actually used out of step. "300 0 0" used to
// wrap to 44 through the unsigned char vector; it is rejected here.
static bool GhParseColorCvar(const char* s, unsigned char out[3]) {
	if (!s)
		return false;
	int c[3];
	char extra;
	if (sscanf(s, " %d %d %d %c", &c[0], &c[1], &c[2], &extra) != 3)
		return false;
	for (int i = 0; i < 3; i++) {
		if (c[i] < 0 || c[i] > 255)
			return false;
		out[i] = (unsigned char)c[i];
	}
	return true;
}

static void onColorTChange(IConVar *var, const char* pOldValue, float fOldValue) {
	if (!((ConVar*)var)->GetString()) return;
	if (!pOldValue) return;
	if (Q_strcmp(((ConVar*)var)->GetString(), pOldValue) == 0) {
		return;
	}
	unsigned char vec[3];
	// Invalid -> Revert(), which re-enters with the default and applies it.
	if (GhParseColorCvar(((ConVar*)var)->GetString(), vec)) {
		std::stringstream ss;
		ss << (int)vec[0] << " " << (int)vec[1] << " " << (int)vec[2];
		GhostEngine::trailRed = vec[0];
		GhostEngine::trailGreen = vec[1];
		GhostEngine::trailBlue = vec[2];
		var->SetValue(ss.str().c_str());
		GhostOnlineEngine::getEngine()->sendAppearance();
	} else {
		((ConVar*)var)->Revert();
	}
}
static ConVar spriteColor("gh_trail_color", "237 133 60", 
						  FCVAR_ARCHIVE | FCVAR_REPLICATED, 
						  "The R G B values for the color of the ghost's trail.", 
						  onColorTChange);

static void onColorGChange(IConVar *var, const char* pOldValue, float fOldValue) {
	if (!((ConVar*)var)->GetString()) return;
	if (!pOldValue) return;
	if (Q_strcmp(((ConVar*)var)->GetString(), pOldValue) == 0) {
		return;
	}
	unsigned char vec[3];
	if (GhParseColorCvar(((ConVar*)var)->GetString(), vec)) {
		std::stringstream ss;
		ss << (int)vec[0] << " " << (int)vec[1] << " " << (int)vec[2];
		GhostEngine::ghostRed = vec[0];
		GhostEngine::ghostGreen = vec[1];
		GhostEngine::ghostBlue = vec[2];
		var->SetValue(ss.str().c_str());
		// Tell the lobby now. Without this the change reached the rest of the
		// world only on the next reconnect.
		GhostOnlineEngine::getEngine()->sendAppearance();
	} else {
		((ConVar*)var)->Revert();
	}
}
static ConVar ghostColor("gh_ghost_color", "237 133 60",
						 FCVAR_ARCHIVE | FCVAR_REPLICATED, 
						 "The R G B (0 - 255) values for color for your ghost.", onColorGChange);


void GhostEngine::initVars() {
	// Same parser as the callbacks; anything unusable is the default orange.
	unsigned char vec[3];
	if (!GhParseColorCvar(ghostColor.GetString(), vec)) {
		vec[0] = 237; vec[1] = 133; vec[2] = 60;
	}
	GhostEngine::ghostRed = vec[0];
	GhostEngine::ghostGreen = vec[1];
	GhostEngine::ghostBlue = vec[2];
	if (!GhParseColorCvar(spriteColor.GetString(), vec)) {
		vec[0] = 237; vec[1] = 133; vec[2] = 60;
	}
	GhostEngine::trailRed = vec[0];
	GhostEngine::trailGreen = vec[1];
	GhostEngine::trailBlue = vec[2];
	GhostEngine::trailLength = (unsigned char)spriteLength.GetInt();
}

//-----------------------------------------END VARS ----------------------------------------------------------------



//Called before every level load to transfer the data of
//the last ghost, for continuity's sake.
// LevelShutdown calls this right before gEntList.Clear() deletes every ghost
// entity. GhostRun::ent is a handle and would read NULL afterwards anyway; this
// just drops the reference explicitly. isPlaying/step/startTime stay, so
// ResetGhosts rebuilds every playing ghost on the next level.
void GhostEngine::transferGhostData() {
	for (int i = 0; i < ghosts.Count(); i++)
		if (ghosts[i])
			ghosts[i]->ent = NULL;
}

GhostRun* GhostEngine::getRun(GhostEntity* toGet) {
	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostRun* it = ghosts[i];
		if (!it || !it->ent) continue;
		if (it->ent == toGet) {
			return it;
		}
	}
	return NULL;
}

//This is not to be mistaken for the resetAllGhosts, this is the
//handler for Level transitions, not resetting the run.
//This gets called after the level inits again.
void GhostEngine::ResetGhosts(void) {
	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostRun* it = ghosts[i];
		if (it)
		{
			Msg("Attempting to reset ghost: %s...\n", it->ghostName, it->step);
			if (it->isPlaying) it->StartRun(true);
		}
	}
}

//Called after the run kills itself, >>should be the last thing called!!<<
//For example, the order of EndRun() s to be called goes GhostEntity -> GhostRun -> GhostEngine
//Although, keep in mind that all GhostEntity's EndRun does is remove it from the game, and calling
//GhostRun's EndRun will call its GhostEntity's EndRun.
void GhostEngine::EndRun(GhostRun* run) {
	if (run) {
		ghosts.FindAndRemove(run);
		// Nothing else owns it. There was no delete anywhere in this file, so
		// every ended run kept its whole RunData - 192 bytes per recorded
		// sample, fifty a second - until the process exited. The online side
		// has always freed its own (GhostOnlineEngine::EndRun).
		delete run;
	}
}

// "runs/<name>", with ".run" appended unless it is already there. The one rule
// for StartRun, the autoplay precache and gh_spectate's file lookup, so the
// same argument always names the same file (and the same cache entry).
static void GhNormalizeRunPath(char* out, int outSize, const char* name) {
	Q_snprintf(out, outSize, "runs/%s", name ? name : "");
	const int nLen = Q_strlen(out);
	if (nLen < 4 || Q_stricmp(out + nLen - 4, ".run") != 0)
		Q_strncat(out, ".run", outSize, COPY_ALL_CHARACTERS);
}

GhostRun* GhostEngine::StartRun(const char* fileName, bool shouldStart) {
	if (!fileName) {
		Warning("Run does not exist!\n");
		return NULL;
	}
	GhostRun* run = new GhostRun();
	char filePath[256];
	// Accept a bare name as well as "name.run". GhostUtils::openRun has always
	// been tolerant here (it calls V_SetExtension), but this path went straight
	// to FileExists on whatever it was handed - so gh_spectate, which parses the
	// file with openRun and then hands the SAME string to this function, died
	// with "Run does not exist!" on a name that had just been read successfully.
	GhNormalizeRunPath(filePath, sizeof(filePath), fileName);
	Q_strncpy(run->sourceFile, filePath, sizeof(run->sourceFile));

	// Copied straight from the cache entry - no intermediate GhostData.
	if (const GhostUtils::GhostData* pCached = GetPrecachedRun(filePath)) {
		run->openRun(*pCached);

		if (shouldStart)
			run->StartRun(false);

		ghosts.AddToTail(run);
		Msg("Loaded run %s (from cache)!\n", filePath);
		return run;
	}

	if (!filesystem->FileExists(filePath, "MOD")) {
		Msg("Run does not exist!\n");
		delete run;
		return NULL;
	}
	if (run->openRun(filePath)) {
		if (shouldStart) {
			run->StartRun(false);
		}
		ghosts.AddToTail(run);
		Msg("Loaded run %s!\n", filePath);
		return run;
	} else {
		// openRun already said why. Only the roster owns a run, and this one
		// never reached it.
		delete run;
		return NULL;
	}
}

void startRun_f (const CCommand &args) {
	if ( (args.ArgC() > 1) && (args.Arg(1) != NULL) && (Q_strcmp(args.Arg(1), "") != 0)) {
		GhostEngine::getEngine()->StartRun(args.Arg(1), true);
	}
}

CON_COMMAND_AUTOCOMPLETEFILE(gh_play, startRun_f, "Loads a ghost and immediately starts playing it.", "runs", run);

void loadRun_f(const CCommand &args) {
	if ( (args.ArgC() > 1) && (args.Arg(1) != NULL) && (Q_strcmp(args.Arg(1), "") != 0)) {
		GhostEngine::getEngine()->StartRun(args.Arg(1), false);
	}
}

CON_COMMAND_AUTOCOMPLETEFILE(gh_load, loadRun_f, "Loads a ghost but does not play it. Use gh_play_all_ghosts to play it. Loaded ghosts are cleared when a run starts; use gh_autoplay to race ghosts from the run start.", "runs", run);

//Recursive until none left. 
//Didn't want to bother with having the size of the vector change in mid-loop
void GhostEngine::stopAllRuns() {
	if (!isActive()) return;
	GhostRun* it = ghosts[0];
	if(it) it->EndRun();
	stopAllRuns();
}

//The void for user-enduced reset (a la "gh_restart_runs")
void GhostEngine::restartAllGhosts() {
	//So we have the data with a given start time, we need to reset the entity,
	//but don't ruin the RunData in the GhostRun.
	if (!isActive()) return;
	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostRun* it = ghosts[i];
		GhostEntity* pEnt = it ? it->ent.Get() : NULL;
		if (pEnt && pEnt->isActive) {
			Msg("Restarting ghost %s!\n",it->ghostName);
			pEnt->EndRun();
			pEnt->clearRunData();
			it->ent = NULL;
			it->isPlaying = false;
			it->step = 0;
			it->startTime = 0.0f;
			Q_strcpy(it->currentMap, it->ghostData.RunData[0].map);
			GhostHud::hud()->UpdateGhost((size_t)it, 0, "Resetting...");
		}
	}
	//now the ghostruns are primed with their ents removed.
	//all we need to do now is call StartRun() again, but that's what
	//gh_play_all_ghosts will do.
}

void GhostEngine::playAllGhosts() {
	//Msg("Attempting to play all ghosts: %i...\n", ghosts.size());
	if (!isActive()) return;
	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostRun* it = ghosts[i];
		if (!it)
			continue;
		Msg("Attempting to play ghost %s...\n", it->ghostName);
		GhostEntity* pEnt = it->ent.Get();
		if (!pEnt || !pEnt->isActive) {
			it->StartRun(false);
		}
	}
}


// gh_model change callback (GhostEntity.cpp), online half: online ghosts read
// the cvar only in Spawn(). Lives here because this file already pulls in the
// online headers. pszModel has been validated by the caller.
void GhostEngine_SetOnlineGhostModel(const char* pszModel) {
	// instance, not getEngine(): a cvar callback (config.cfg at startup) must
	// not be what creates the online engine.
	GhostOnlineEngine* pOnline = GhostOnlineEngine::instance;
	if (!pOnline || !pszModel || !pszModel[0])
		return;
	for (int i = 0; i < pOnline->ghosts.Count(); i++)
		if (GhostOnlineRun* run = pOnline->ghosts[i])
			if (GhostOnlineEntity* pEnt = run->ent.Get())
				pEnt->SetGhostModel(pszModel);
}

void stopallg() {
	GhostEngine::getEngine()->stopAllRuns();
	// Online ghosts live in a separate container, so stopAllRuns above never
	// reached them and they kept playing through this command. They are only
	// retired, not ended: ending an online run deletes the player's lobby slot.
	GhostOnlineEngine::getEngine()->stopAllPlayback();
	Msg("All ghost playback stopped. gh_play_all_ghosts brings them back.\n");
}

void restartG() {
	GhostEngine::getEngine()->restartAllGhosts();
}

void playAllG() {
	GhostEngine::getEngine()->playAllGhosts();
	// Lifts the gh_stop_all_ghosts suppression as well, so one command undoes
	// the other for both kinds of ghost.
	GhostOnlineEngine::getEngine()->resumeAllPlayback();
}

void _ghversion()
{
	ConColorMsg(Color(0, 255, 255, 255), "Ghosting (2013 SDK, HL1 Movement)\n");
	ConColorMsg(Color(0, 255, 255, 255), "---------------------\n");
	ConColorMsg(Color(0, 255, 255, 255), "Build date: " __DATE__ " | " __TIME__ "\n\n");

	ConColorMsg(Color(0, 255, 255, 255), "Initial maintainer: Gocnak\n");
	ConColorMsg(Color(0, 255, 255, 255), "Contributors: natehak, cRZYFST(Blamod), Margen67, YaLTeR, Trek32(Renewed!)\n");
	ConColorMsg(Color(0, 255, 255, 255), "HL1 Movement guy: sndrec\n");
	ConColorMsg(Color(0, 255, 255, 255), "2013 improvement project maintainer: ScriptedSnark, Prolert\n");
	ConColorMsg(Color(0, 255, 255, 255), "---------------------\n");
}

ConCommand ghversion("gh_version", _ghversion, "Prints Ghosting version", 0);
ConCommand stop("gh_stop_all_ghosts", stopallg, "Stops all current ghosts, if there are any.", 0);
ConCommand restart("gh_restart_runs", restartG, "Restarts the run(s) back to the first step. Use gh_play_all_ghosts in order to play them again.", 0);
ConCommand playAll("gh_play_all_ghosts", playAllG, "Plays back all ghosts that are loaded, but not currently playing.", 0);

// Mouse-wheel speed control for the spectate free camera. The client fires
// these from ClientModeShared::HandleSpectatorKeyInput; they live server-side
// because gh_spectate_speed is replicated and the server owns its value.
static void GhSpectateSpeedStep( float flStep )
{
	extern ConVar gh_spectate_speed;

	// Geometric steps, so a notch feels the same whether you are crawling or
	// flying. Bounds come from the convar's own min/max.
	float flNew = gh_spectate_speed.GetFloat() * flStep;
	gh_spectate_speed.SetValue( flNew );
	Msg( "gh_spectate_speed: %.2f\n", gh_spectate_speed.GetFloat() );
}

void ghSpectateSpeedUp() { GhSpectateSpeedStep( 1.25f ); }
void ghSpectateSpeedDown() { GhSpectateSpeedStep( 1.0f / 1.25f ); }

ConCommand specSpeedUp("gh_spectate_speed_up", ghSpectateSpeedUp, "Speeds up the gh_spectate free camera (mouse wheel up).", 0);
ConCommand specSpeedDown("gh_spectate_speed_down", ghSpectateSpeedDown, "Slows down the gh_spectate free camera (mouse wheel down).", 0);

// ============================================================================
// Ghost spectating - gh_spectate / gh_spectate_mode / gh_spectate_stop
//
// Rides the engine's observer plumbing (OBS_MODE_IN_EYE / CHASE / ROAMING):
// CHL2_Player::IsValidObserverTarget was extended to accept ghost entities, the
// client-side CalcChaseCamView / CalcInEyeCamView already handle non-player
// targets, and when the target entity is removed the observer code falls back
// to free-roam. All spectate state lives in dll statics, which survive map
// loads - that's what carries a pending spectate across a cross-map load and
// across level transitions the ghost makes.
// ============================================================================

// Target kind
enum { GH_SPEC_SOLO = 0, GH_SPEC_ONLINE = 1 };

static bool     s_bSpectating = false;       // observer mode driven by us
static bool     s_bSpecEnded = false;        // target ended -> free cam
static EHANDLE  s_SpecTarget;                // watched ghost entity
static char     s_SpecName[64] = {0};        // watched ghost's name
static int      s_SpecKind = GH_SPEC_SOLO;
static bool     s_bFollowIssued = false;     // changelevel to follow already sent
static int      s_SpecMode = OBS_MODE_IN_EYE; // current camera mode (for HUD + cycle)
// Solo target's GhostRun::serial (0 = online / resolve by name). Two runs of one
// runner share a ghostName, so the name alone could pick the wrong run.
static unsigned int s_SpecRunSerial = 0;
// A follow to this map was refused (not installed here): don't retry it every
// frame. Cleared whenever a new target is taken or spectate ends.
static char     s_FollowFailedMap[64] = {0};

// True from the spectate code issuing its own map/changelevel command until the
// client is in-game on the new level (SetClientInGame). Only shutdowns in that
// window may keep the spectate state alive; any other teardown (disconnect,
// manual map, quit) fully exits and cancels a pending target.
static bool     s_bSpecMapCmdIssued = false;

// Pending spectate (waiting for a map load and/or the ghost entity to appear)
static char     s_PendingName[64] = {0};
static int      s_PendingKind = GH_SPEC_SOLO;
static int      s_PendingMode = OBS_MODE_IN_EYE;
static unsigned int s_PendingRunSerial = 0;  // solo: GhostRun::serial to attach to (0 = by name)
static char     s_PendingRunFile[128] = {0}; // solo: run file to gh_play once on...
static char     s_PendingRunMap[32] = {0};   // ...this map
static float    s_PendingDeadline = 0.0f;    // Plat_FloatTime cutoff

// Player state saved at spectate start, restored by gh_spectate_stop
static Vector   s_SavedOrigin;
static QAngle   s_SavedAngles;
static int      s_SavedHealth = 100;
static bool     s_SavedDucked = false;	// crouched (vent, crawlspace) when spectate began
static char     s_SavedMap[32] = {0};	// map the spot was saved on - a cross-map
										// exit must NOT teleport to these coords
static bool     s_bHaveSaved = false;

// Defined in hl2_player.cpp: fully restores a player out of observer mode
// (health/solid/nodraw/lifeState/duck) - those members are only accessible inside
// the player class, so the restore lives there and we call it here.
extern void GhostSpectate_RestorePlayer(CBasePlayer* pl, const Vector& origin, const QAngle& ang, int health, bool ducked);

// ============================================================================
// Command guard while spectating.
// These are engine commands, so we hook their ConCommand::Dispatch vtable slot
// (same technique as GhostRecord's cheat hooks / GhostClient's bind hook).
// Two behaviors:
//  - BLOCKED (save/quicksave/autosave/kill): saving would write the corrupted
//    observer state into the savegame, kill re-enters the SP death->reload.
//  - EXIT-THEN-RUN (load/reload/restart/disconnect): a deliberate load or
//    disconnect is a legitimate way out - we cleanly stop spectating (restore
//    the player) FIRST, then let the command run, so nothing ever loads or
//    tears down mid-observer (the "quickload on a ghost breaks everything" bug).
// Installed when observer mode begins, removed on every exit path. Never active
// at the same time as GhostRecord's hooks on `load`/`kill`: every way into
// GhostSpec_Begin (gh_spectate, BeginOnlineSpectate, a pending target resolving)
// refuses while GhostSpec_RecorderBusy(), and gh_record refuses while
// spectating - interleaved install/remove would corrupt the vtables. Removal
// still checks the slot holds our own copy before restoring (see below).
// ============================================================================

#ifdef WIN32
typedef void (__fastcall *SpecDispatchFn)(void* pCmd, void* edx, const CCommand& command);
// ConCommandBase: 10 virtuals (0-9); ConCommand adds AutoCompleteSuggest(10),
// CanAutoComplete(11), Dispatch(12).
static const int kSpecDispatchIndex = 12;
#else
typedef void (*SpecDispatchFn)(void* pCmd, const CCommand& command);
// Itanium C++ ABI has D1+D0 destructor slots (0-10); Dispatch is slot 13.
static const int kSpecDispatchIndex = 13;
#endif

struct SpecBlockedCmd {
	ConCommand* pCmd;
	void** pOrigVtable;
	void** pHookedVtable;
	SpecDispatchFn pOriginal;
	bool bExitInstead;	// false = swallow the command, true = exit spectate then run it
	// Removal found another hook layered over ours. Our copy is then left in
	// place (never freed) and forwards straight to the original.
	bool bOrphan;
};
static CUtlVector<SpecBlockedCmd> s_SpecBlockedCmds;
static bool s_bSpecCmdBlockInstalled = false;

// Names missing from this engine build are simply skipped by FindCommand.
static const char* s_SpecBlockedNames[] = {
	"save", "autosave", "autosavedangerous", "quicksave", "kill"
};
static const char* s_SpecExitNames[] = {
	"load", "reload", "restart", "disconnect"
};

// Defined below (spectate module); the hook exits spectate through it.
static void GhostSpec_Stop(CBasePlayer* pl);
static void GhostSpec_ClearPending();

#ifdef WIN32
static void __fastcall SpecBlockDispatchHook(void* thisPtr, void* edx, const CCommand& command)
#else
static void SpecBlockDispatchHook(void* thisPtr, const CCommand& command)
#endif
{
	for (int i = 0; i < s_SpecBlockedCmds.Count(); i++) {
		if (s_SpecBlockedCmds[i].pCmd == (ConCommand*)thisPtr) {
			// Capture before any teardown: GhostSpec_Stop removes these hooks,
			// purging the vector we're standing in.
			SpecDispatchFn pOriginal = s_SpecBlockedCmds[i].pOriginal;
			bool bExitInstead = s_SpecBlockedCmds[i].bExitInstead;

			if (s_SpecBlockedCmds[i].bOrphan) {
#ifdef WIN32
				pOriginal(thisPtr, edx, command);	// spectate is over: pass-through
#else
				pOriginal(thisPtr, command);
#endif
				return;
			}

			// A deliberate load/disconnect also cancels any pending cross-map
			// target - it must not resurrect spectate on the next level - and
			// is not a map change of ours.
			if (bExitInstead) {
				GhostSpec_ClearPending();
				s_bSpecMapCmdIssued = false;
			}

			if (s_bSpectating) {
				if (!bExitInstead) {
					Msg("gh_spectate: \"%s\" is blocked while spectating - gh_spectate_stop to exit first.\n", command.Arg(0));
					if (CBasePlayer* pl = UTIL_GetLocalPlayer())
						ClientPrint(pl, HUD_PRINTTALK, UTIL_VarArgs("\"%s\" is blocked while spectating (gh_spectate_stop to exit).\n", command.Arg(0)));
					return;
				}
				// Deliberate load/disconnect: leave spectate cleanly, then let the
				// command do its thing against a fully restored player.
				Msg("gh_spectate: \"%s\" - stopping spectate first.\n", command.Arg(0));
				if (CBasePlayer* pl = UTIL_GetLocalPlayer())
					GhostSpec_Stop(pl);
			}
#ifdef WIN32
			pOriginal(thisPtr, edx, command);
#else
			pOriginal(thisPtr, command);
#endif
			return;
		}
	}
}

static void GhostSpec_InstallCmdBlockList(const char* const* names, int count, bool bExitInstead) {
	for (int i = 0; i < count; i++) {
		ConCommand* pCmd = g_pCVar->FindCommand(names[i]);
		if (!pCmd)
			continue;
		void*** ppVtable = (void***)pCmd;
		// An orphan from an earlier session: reuse it while it is still the top
		// layer. Buried under someone else's hook, a second layer of ours could
		// not tell its calls from the orphan's (same thisPtr), so leave the
		// command unguarded rather than risk recursion.
		int iOrphan = -1;
		for (int j = 0; j < s_SpecBlockedCmds.Count(); j++)
			if (s_SpecBlockedCmds[j].pCmd == pCmd) { iOrphan = j; break; }
		if (iOrphan >= 0) {
			SpecBlockedCmd& e = s_SpecBlockedCmds[iOrphan];
			if (*ppVtable == e.pHookedVtable) {
				e.bOrphan = false;
				e.bExitInstead = bExitInstead;
			} else {
				Warning("gh_spectate: \"%s\" is hooked by something else - not guarding it.\n", names[i]);
			}
			continue;
		}
		void** pOrigVtable = *ppVtable;
#ifdef WIN32
		size_t vtableSize = (kSpecDispatchIndex + 1) * sizeof(void*);
		void** pHookedVtable = (void**)malloc(vtableSize);
		if (!pHookedVtable)
			continue;
		memcpy(pHookedVtable, pOrigVtable, vtableSize);
#else
		size_t vtableSize = (kSpecDispatchIndex + 3) * sizeof(void*);
		void** raw = (void**)malloc(vtableSize);
		if (!raw)
			continue;
		memcpy(raw, pOrigVtable - 2, vtableSize);
		void** pHookedVtable = raw + 2;
#endif
		SpecBlockedCmd info;
		info.pCmd = pCmd;
		info.pOrigVtable = pOrigVtable;
		info.pHookedVtable = pHookedVtable;
		info.pOriginal = (SpecDispatchFn)pOrigVtable[kSpecDispatchIndex];
		info.bExitInstead = bExitInstead;
		info.bOrphan = false;
		pHookedVtable[kSpecDispatchIndex] = (void*)SpecBlockDispatchHook;
		s_SpecBlockedCmds.AddToTail(info);
		*ppVtable = pHookedVtable;
	}
}

static void GhostSpec_InstallCmdBlock() {
	if (s_bSpecCmdBlockInstalled)
		return;
	GhostSpec_InstallCmdBlockList(s_SpecBlockedNames, ARRAYSIZE(s_SpecBlockedNames), false);
	GhostSpec_InstallCmdBlockList(s_SpecExitNames, ARRAYSIZE(s_SpecExitNames), true);
	s_bSpecCmdBlockInstalled = true;
}

static void GhostSpec_RemoveCmdBlock() {
	if (!s_bSpecCmdBlockInstalled)
		return;
	for (int i = s_SpecBlockedCmds.Count() - 1; i >= 0; i--) {
		SpecBlockedCmd& e = s_SpecBlockedCmds[i];
		if (e.bOrphan)
			continue;
		void*** ppVtable = (void***)e.pCmd;
		if (*ppVtable == e.pHookedVtable) {
			*ppVtable = e.pOrigVtable;
#ifdef WIN32
			free(e.pHookedVtable);
#else
			free(e.pHookedVtable - 2);
#endif
			s_SpecBlockedCmds.Remove(i);
		} else {
			// Someone hooked the command after us (or already unhooked us).
			// Writing our saved original back could install a vtable that layer
			// has since freed, and freeing ours could pull memory out from under
			// its chain. Leave both alone; ours stays as a pass-through.
			Warning("gh_spectate: \"%s\" was hooked over - leaving the hook chain alone.\n", e.pCmd->GetName());
			e.bOrphan = true;
		}
	}
	s_bSpecCmdBlockInstalled = false;
}

// ============================================================================
// First-person spectator viewmodel.
// While watching a ghost in OBS_MODE_IN_EYE we dress the OBSERVER'S OWN
// viewmodel (hidden since StartObserverMode holstered his weapon) in the v_
// model of whatever the ghost is holding - exactly what in-eye spectating a
// player shows in HL2DM/CSS. The view renderer positions the viewmodel at the
// observer camera automatically, so it just works. s_iVmAppliedWeapon tracks
// what WE put on the viewmodel: nonzero means the current look is ours to take
// down again; zero means don't touch it (it belongs to the player's weapon).
// ============================================================================

static int s_iVmAppliedWeapon = 0;
// Both of these are deadlines on Plat_FloatTime, NOT gpGlobals->curtime.
// curtime is the current map's elapsed time and restarts from zero on every map
// load, and jumps backwards on a save load. A deadline stored in curtime before
// a reload therefore sits in the future for as long as the old value was large:
// after a run that reached 250 seconds, every shot effect was silently swallowed
// for the next four minutes of the replay. That is the "it worked the first time"
// bug. Plat_FloatTime is uptime - it only ever goes forwards.
static float s_flVmIdleReturn = 0.0f;	// when to put the vm back on idle after an anim
static float s_flNextFireFx = 0.0f;		// rate limit on shot effects

// Hide the viewmodel again if we dressed it. pl may be NULL (state-only reset
// when the player entity is gone or owns a legit viewmodel again).
static void GhostSpec_ClearViewModel(CBasePlayer* pl) {
	if (!s_iVmAppliedWeapon)
		return;
	s_iVmAppliedWeapon = 0;
	s_flVmIdleReturn = 0.0f;
	s_flNextFireFx = 0.0f;
	if (!pl)
		return;
	if (CBaseViewModel* vm = pl->GetViewModel(0))
		vm->AddEffects(EF_NODRAW);
}

// Per weapon id: 0 = not checked yet, 1 = its v_ model exists, -1 = it doesn't.
// The answer cannot change while the game runs, and asking the filesystem every
// GameFrame of an in-eye spectate was a disk probe a tick for nothing.
static signed char s_VmModelState[GHOST_WEAPON_COUNT];

static void GhostSpec_UpdateViewModel(CBasePlayer* pl) {
	int id = 0;
	const char* model = "";
	if (s_bSpectating && !s_bSpecEnded && pl->IsObserver() && pl->GetObserverMode() == OBS_MODE_IN_EYE) {
		if (CGhostAnimating* gh = dynamic_cast<CGhostAnimating*>(s_SpecTarget.Get())) {
			id = gh->GetGhostWeapon();
			model = GhostWeapon_ViewModel(id);
			// Old recordings / senders report no weapon; some weapons have no
			// player viewmodel. No model -> no viewmodel, just like unarmed.
			// (A non-empty model means id is inside the table.)
			if (!model[0]) {
				id = 0;
			} else {
				if (s_VmModelState[id] == 0)
					s_VmModelState[id] = filesystem->FileExists(model, "GAME") ? 1 : -1;
				if (s_VmModelState[id] < 0)
					id = 0;
			}
		}
	}

	if (!id) {
		GhostSpec_ClearViewModel(pl);
		return;
	}

	CBaseViewModel* vm = pl->GetViewModel(0);
	if (!vm)
		return;
	if (s_iVmAppliedWeapon != id) {
		vm->PrecacheModel(model);
		vm->SetWeaponModel(model, NULL);
		// SendViewModelMatchingSequence bumps the animation parity, which is
		// what makes the CLIENT actually play the sequence (idle loops, sways)
		// instead of freezing on its first frame.
		int seq = vm->SelectWeightedSequence(ACT_VM_IDLE);
		if (seq >= 0)
			vm->SendViewModelMatchingSequence(seq);
		s_iVmAppliedWeapon = id;
		s_flVmIdleReturn = 0.0f;
		s_flNextFireFx = 0.0f;
	}
	// An attack or reload anim was played - settle back on idle.
	if (s_flVmIdleReturn > 0.0f && (float)Plat_FloatTime() >= s_flVmIdleReturn) {
		s_flVmIdleReturn = 0.0f;
		int seq = vm->SelectWeightedSequence(ACT_VM_IDLE);
		if (seq >= 0)
			vm->SendViewModelMatchingSequence(seq);
	}
	if (vm->IsEffectActive(EF_NODRAW))
		vm->RemoveEffects(EF_NODRAW);
}

// Called when the watched data says the ghost did something with its weapon: the
// clip or reserve moved (SetGhostStats), or an attack or reload button went down
// on an action no counter records (SetGhostKeys). First-person illusion only:
// weapon sound at the ghost (= right in the spectator's ear) + viewmodel anim.
void GhostSpec_OnGhostAction(CGhostAnimating* gh, int nAction) {
	if (!s_bSpectating || s_bSpecEnded || !gh)
		return;
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl || pl->GetObserverMode() != OBS_MODE_IN_EYE || pl->GetObserverTarget() != gh)
		return;
	if (!GhostEngine::IsClientInGame())
		return;

	const float now = (float)Plat_FloatTime();

	if (nAction == GHOST_VM_RELOAD) {
		// A reload runs for a second or more and has nothing to interrupt: if an
		// animation is already playing, leave it alone rather than restarting
		// the arm halfway through.
		if (s_flVmIdleReturn > 0.0f && now < s_flVmIdleReturn)
			return;
	}
	else {
		// An SMG burst can drop several rounds per data packet - one effect per
		// packet is plenty for the illusion.
		if (now < s_flNextFireFx)
			return;
		s_flNextFireFx = now + 0.09f;
	}

	int id = gh->GetGhostWeapon();
	// No reload sound: HL2 weapons play theirs from weapon code, not from an
	// animation event, so there is nothing for the viewmodel to trigger and the
	// table has never carried one. The animation is the visible part anyway.
	if (nAction != GHOST_VM_RELOAD) {
		const char* snd = GhostWeapon_FireSound(id);
		if (snd[0])
			gh->EmitSound(snd);
	}

	// Play the real animation on the viewmodel. The client runs it (with its
	// muzzle-flash animation events), so the action is visible, not just
	// audible; UpdateViewModel settles back on idle when it ends.
	if (s_iVmAppliedWeapon == id) {
		if (CBaseViewModel* vm = pl->GetViewModel(0)) {
			int seq = -1;
			if (nAction == GHOST_VM_RELOAD)
				seq = vm->SelectWeightedSequence(ACT_VM_RELOAD);
			else if (nAction == GHOST_VM_SECONDARY)
				seq = vm->SelectWeightedSequence(ACT_VM_SECONDARYATTACK);
			// Not every weapon has a distinct secondary animation - fall back
			// rather than showing nothing for a shot that did happen. A reload
			// falls through too: a weapon with no reload anim simply keeps idling.
			if (seq < 0 && nAction != GHOST_VM_RELOAD)
				seq = vm->SelectWeightedSequence(ACT_VM_PRIMARYATTACK);
			// Melee viewmodels have no PRIMARYATTACK at all: a crowbar swing is
			// a miss/hit animation, picked by what it connected with. The
			// spectator sees the swing; whether it hit is the world's business.
			if (seq < 0 && nAction != GHOST_VM_RELOAD)
				seq = vm->SelectWeightedSequence(ACT_VM_MISSCENTER);
			if (seq >= 0) {
				vm->SendViewModelMatchingSequence(seq);
				float dur = vm->SequenceDuration(seq);
				// A reload is allowed to be long; an attack is not.
				const float flCap = (nAction == GHOST_VM_RELOAD) ? 6.0f : 3.0f;
				s_flVmIdleReturn = now + ((dur > 0.05f && dur < flCap) ? dur : 0.35f);
			}
		}
	}
}

bool GhostEngine::IsSpectating() { return s_bSpectating; }
bool GhostEngine::IsSpectatePending() { return s_PendingName[0] != 0; }
const char* GhostEngine::GetSpectateTargetName() { return (s_bSpectating && !s_bSpecEnded) ? s_SpecName : ""; }

// Camera-mode label code for the client HUD: 1 = first person, 2 = third
// person, 3 = free camera (also used when the ghost has ended).
static int GhostSpec_ModeCode() {
	if (s_bSpecEnded) return 3;
	if (s_SpecMode == OBS_MODE_IN_EYE) return 1;
	if (s_SpecMode == OBS_MODE_CHASE)  return 2;
	return 3;
}

// Push the bottom-of-screen spectate HUD (active + target name + mode) to the
// local client. active=0 clears it. Sent on every spectate state change.
static void GhostSpec_SendHud(CBasePlayer* pl) {
	if (!pl) return;
	// A reliable usermessage during the load/signon window turns into a
	// "Reliable message discarded" Host_Error (or is silently dropped, leaving
	// stale HUD text). SpectateThink re-syncs the HUD once the client is back
	// in-game after every level change.
	if (!GhostEngine::IsClientInGame()) return;
	CSingleUserRecipientFilter user(pl);
	user.MakeReliable();
	UserMessageBegin(user, "GhostSpecHud");
	{
		WRITE_BYTE(s_bSpectating ? 1 : 0);
		WRITE_STRING(s_bSpecEnded ? "" : s_SpecName);
		WRITE_BYTE(GhostSpec_ModeCode());
	}
	MessageEnd();

	// The runner's own key layout, so the key panel can light the keyboard they
	// actually played on rather than mapping their actions through the viewer's
	// binds. Only a recorded run carries one: an online ghost has no file, and
	// runs made before the file carried the block send nothing, which the client
	// reads as "fall back to my own binds".
	const CUtlVector<GhostDisplayBind>* pBinds = NULL;
	if (s_bSpectating && !s_bSpecEnded) {
		if (GhostEntity* ge = dynamic_cast<GhostEntity*>(s_SpecTarget.Get()))
			if (ge->m_pData)
				pBinds = &ge->m_pData->displayBinds;
	}
	UserMessageBegin(user, "GhostSpecKeys");
	{
		// A usermessage caps at MAX_USER_MSG_DATA (255 bytes) and the count has
		// to lead, so work out how many fit before writing any of them.
		int nCount = 0;
		if (pBinds) {
			int nBytes = 1;
			for (int i = 0; i < pBinds->Count(); i++) {
				const int nLen = Q_strlen((*pBinds)[i].key) + 1;	// + terminator
				if (nBytes + nLen + 4 > 200)
					break;
				nBytes += nLen + 4;
				nCount++;
			}
		}
		WRITE_BYTE(nCount);
		for (int i = 0; i < nCount; i++) {
			WRITE_STRING((*pBinds)[i].key);
			WRITE_LONG((int)(*pBinds)[i].bit);
		}
	}
	MessageEnd();
}

// Mouse1 in spectate cycles first -> third -> free -> first. When the ghost is
// gone only free camera is available.
void GhostEngine::CycleSpectateCamera() {
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl || !s_bSpectating || !pl->IsObserver())
		return;

	int next;
	if (s_bSpecEnded || !s_SpecTarget.Get()) {
		next = OBS_MODE_ROAMING;	// no target -> only free camera
	} else {
		int cur = pl->GetObserverMode();
		next = (cur == OBS_MODE_IN_EYE) ? OBS_MODE_CHASE
		     : (cur == OBS_MODE_CHASE)  ? OBS_MODE_ROAMING
		     :                            OBS_MODE_IN_EYE;
	}
	pl->SetObserverMode(next);
	if (next == OBS_MODE_IN_EYE)
		pl->SetViewOffset(Vector(0, 0, 64));
	s_SpecMode = next;
	GhostSpec_SendHud(pl);
}

// Mouse1/Mouse2 in spectate (CSS style, sent by the client as spec_next /
// spec_prev): cycle between every ghost that is up and visible on this map -
// online ghosts first, then solo playback ghosts.
void GhostEngine::SpectateNext(bool bReverse) {
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl || !s_bSpectating || !pl->IsObserver())
		return;

	CUtlVector<CBaseEntity*> targets;
	CUtlVector<const char*>  names;
	CUtlVector<int>          kinds;
	CUtlVector<unsigned int> serials;	// GhostRun::serial for solo entries, 0 online

	GhostOnlineEngine* onl = GhostOnlineEngine::getEngine();
	for (int i = 0; i < onl->ghosts.Count(); i++) {
		GhostOnlineRun* r = onl->ghosts[i];
		if (r && r->ent && r->ent->isActive && !r->ent->IsEffectActive(EF_NODRAW)) {
			targets.AddToTail(r->ent);
			names.AddToTail(r->ghostName);
			kinds.AddToTail(GH_SPEC_ONLINE);
			serials.AddToTail(0);
		}
	}
	GhostEngine* eng = GhostEngine::getEngine();
	for (int i = 0; i < eng->ghosts.Count(); i++) {
		GhostRun* r = eng->ghosts[i];
		if (r && r->ent && r->ent->isActive && !r->ent->IsEffectActive(EF_NODRAW)) {
			targets.AddToTail(r->ent);
			names.AddToTail(r->ghostName);
			kinds.AddToTail(GH_SPEC_SOLO);
			serials.AddToTail(r->serial);
		}
	}

	if (targets.Count() == 0) {
		ClientPrint(pl, HUD_PRINTTALK, "No ghosts on this map to spectate.\n");
		return;
	}

	int cur = -1;
	for (int i = 0; i < targets.Count(); i++) {
		if (targets[i] == s_SpecTarget.Get()) { cur = i; break; }
	}
	int next;
	if (cur < 0)
		next = bReverse ? targets.Count() - 1 : 0;
	else
		next = (cur + (bReverse ? -1 : 1) + targets.Count()) % targets.Count();
	if (next == cur)
		return;	// only one ghost - nothing to switch to

	pl->SetObserverTarget(targets[next]);
	s_SpecTarget = targets[next];
	s_SpecKind = kinds[next];
	s_SpecRunSerial = serials[next];
	s_bSpecEnded = false;
	s_bFollowIssued = false;
	s_FollowFailedMap[0] = 0;
	Q_strncpy(s_SpecName, names[next], sizeof(s_SpecName));
	// If the old ghost had ended (free cam), picking a live one goes back to chase.
	if (pl->GetObserverMode() == OBS_MODE_ROAMING) {
		pl->SetObserverMode(OBS_MODE_CHASE);
		s_SpecMode = OBS_MODE_CHASE;
	}
	GhostSpec_SendHud(pl);
	ClientPrint(pl, HUD_PRINTTALK, UTIL_VarArgs("Spectating %s.\n", s_SpecName));
}

// Level teardown. Only a map change the spectate code issued itself (cross-map
// follow / cross-map gh_spectate) keeps its state alive; any other shutdown -
// disconnect to the menu, a deliberate load, manual `map`, quit - fully exits
// spectate so the command hooks and pending state can't outlive the session.
void GhostEngine::SpectateLevelShutdown() {
	// Our own follow/load keeps the state. The flag stays set until the client
	// is in-game on the new level (SetClientInGame), so a load path that fires
	// LevelShutdown more than once per transition lands here every time.
	if (s_bSpecMapCmdIssued)
		return;
	// Any other shutdown cancels a pending target. Kept alive, it waited at the
	// menu and grabbed whatever session came next (and blocked its
	// trigger_changelevels meanwhile).
	GhostSpec_ClearPending();
	if (!s_bSpectating && !s_bSpecCmdBlockInstalled)
		return;
	s_bSpectating = false;
	s_bSpecEnded = false;
	s_SpecTarget = NULL;
	s_SpecName[0] = 0;
	s_SpecRunSerial = 0;
	s_FollowFailedMap[0] = 0;
	s_iVmAppliedWeapon = 0;	// entities are going away - state-only reset
	GhostSpec_ClearPending();
	GhostSpec_RemoveCmdBlock();
}

// Only allow map-name characters into a ServerCommand (no injection).
static bool GhostSpec_SafeMapName(const char* map) {
	if (!map || !map[0]) return false;
	for (const char* p = map; *p; p++) {
		char c = *p;
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
			return false;
	}
	return true;
}

static ConVar gh_spectate_seamless("gh_spectate_seamless", "1", FCVAR_ARCHIVE,
	"Spectate map follows use the seamless landmark transition (small LOADING plaque) when the current map has a trigger_changelevel to the target map.");

// Read a FIELD_CHARACTER array out of an entity's datamap by field name.
// CChangeLevel isn't exported from triggers.cpp, so its m_szMapName /
// m_szLandmarkName can only be reached through the save/restore descriptions.
static bool GhostSpec_ReadDatamapString(CBaseEntity* ent, const char* field, char* out, int outLen) {
	if (!ent || outLen <= 0) return false;
	for (datamap_t* dmap = ent->GetDataDescMap(); dmap; dmap = dmap->baseMap) {
		for (int i = 0; i < dmap->dataNumFields; i++) {
			typedescription_t* td = &dmap->dataDesc[i];
			if (!td->fieldName || Q_stricmp(td->fieldName, field))
				continue;
			if (td->fieldType != FIELD_CHARACTER)
				return false;
			const char* src = (const char*)ent + td->fieldOffset[TD_OFFSET_NORMAL];
			int n = MIN(outLen - 1, (int)td->fieldSize - 1);
			Q_strncpy(out, src, n + 1);
			out[n] = 0;
			return true;
		}
	}
	return false;
}

// If this map has a trigger_changelevel leading to `targetMap`, return its
// landmark name. `changelevel <map> <landmark>` is the engine's real level
// transition: the quick in-game "LOADING" plaque instead of the full loading
// screen with the progress dialog.
static bool GhostSpec_FindLandmarkTo(const char* targetMap, char* landmark, int landmarkLen) {
	CBaseEntity* ent = NULL;
	while ((ent = gEntList.FindEntityByClassname(ent, "trigger_changelevel")) != NULL) {
		char mapName[64] = { 0 };
		if (!GhostSpec_ReadDatamapString(ent, "m_szMapName", mapName, sizeof(mapName)))
			continue;
		if (Q_stricmp(mapName, targetMap) != 0)
			continue;
		char lm[64] = { 0 };
		if (!GhostSpec_ReadDatamapString(ent, "m_szLandmarkName", lm, sizeof(lm)))
			continue;
		if (!lm[0] || !GhostSpec_SafeMapName(lm))
			continue;
		Q_strncpy(landmark, lm, landmarkLen);
		return true;
	}
	return false;
}

// The engine refuses a changelevel to a map that is not installed, and then no
// level change ever comes: a pending target set for it latched onto the
// ghost's hidden entity on the old map, and s_bSpecMapCmdIssued stayed armed
// for some later, unrelated shutdown. Ask first.
static bool GhostSpec_MapInstalled(const char* map) {
	return map && map[0] && engine->IsMapValid(map) != 0;
}

// Every map change the spectate code performs goes through here.
static bool GhostSpec_IssueMapChange(const char* targetMap) {
	if (!GhostSpec_MapInstalled(targetMap)) {
		Msg("gh_spectate: map %s is not installed.\n", targetMap ? targetMap : "");
		GhostSpec_ClearPending();
		return false;
	}
	s_bSpecMapCmdIssued = true;
	char lm[64];
	if (gh_spectate_seamless.GetBool() && GhostSpec_FindLandmarkTo(targetMap, lm, sizeof(lm))) {
		engine->ServerCommand(UTIL_VarArgs("changelevel %s %s\n", targetMap, lm));
	} else {
		// No adjacent transition (cross-chapter jump, run start map) - plain
		// changelevel; still the in-game load, never `map` through the menu.
		engine->ServerCommand(UTIL_VarArgs("changelevel %s\n", targetMap));
	}
	return true;
}

// gh_spectate shares load/kill with GhostRecord's cheat hooks, so the two must
// never be installed at once. shouldRecord alone is not enough: a demo-mode
// endRun drops it while myFile (and the cheat hooks) stay until the native
// demo has closed, and a demo restart keeps the load/reload hooks past endRun
// until its new attempt records.
static bool GhostSpec_RecorderBusy() {
	return GhostRecord::shouldRecord || GhostRecord::myFile != NULL || GhostRecord::CommandHooksHeld();
}

static GhostRun* GhostSpec_FindSoloRun(const char* name) {
	GhostEngine* eng = GhostEngine::getEngine();
	for (int i = 0; i < eng->ghosts.Count(); i++) {
		GhostRun* r = eng->ghosts[i];
		if (r && !Q_stricmp(r->ghostName, name))
			return r;
	}
	return NULL;
}

static GhostRun* GhostSpec_FindSoloRunBySerial(unsigned int serial) {
	if (!serial)
		return NULL;
	GhostEngine* eng = GhostEngine::getEngine();
	for (int i = 0; i < eng->ghosts.Count(); i++) {
		GhostRun* r = eng->ghosts[i];
		if (r && r->serial == serial)
			return r;
	}
	return NULL;
}

// The solo run a spectate refers to: by serial when we have one, else by name
// (old callers, or a run that was never resolved to a serial).
static GhostRun* GhostSpec_ResolveSoloRun(unsigned int serial, const char* name) {
	return serial ? GhostSpec_FindSoloRunBySerial(serial) : GhostSpec_FindSoloRun(name);
}

static void GhostSpec_ClearPending() {
	s_PendingName[0] = 0;
	s_PendingRunSerial = 0;
	s_PendingRunFile[0] = 0;
	s_PendingRunMap[0] = 0;
}

static void GhostSpec_SetPending(const char* name, int kind, int mode, unsigned int runSerial) {
	Q_strncpy(s_PendingName, name, sizeof(s_PendingName));
	s_PendingKind = kind;
	s_PendingMode = mode;
	s_PendingRunSerial = (kind == GH_SPEC_SOLO) ? runSerial : 0;
	s_PendingDeadline = Plat_FloatTime() + 30.0f;
}

// Every way into observer mode. A map camera (point_viewcontrol) hands the view
// and the controls back to a live player only, and an observer is not one, so a
// camera that still holds the player has to let go before he becomes one.
static void GhostSpec_EnterObserver(CBasePlayer* pl, int mode) {
	CBaseEntity* pView = pl->GetViewEntity();
	if (pView && pView != pl) {
		variant_t none;
		pView->AcceptInput("Disable", pl, pl, none, 0);
		pl->SetViewEntity(NULL);
	}
	pl->StartObserverMode(mode);
}

// Put the player into observer mode watching `target`.
static void GhostSpec_Begin(CBasePlayer* pl, CBaseEntity* target, int mode, const char* name, int kind, unsigned int runSerial) {
	if (!s_bSpectating) {
		// First entry: remember where the player stood so _stop can put them back.
		s_SavedOrigin = pl->GetAbsOrigin();
		s_SavedAngles = pl->EyeAngles();
		s_SavedHealth = pl->GetHealth();
		// StartObserverMode drops FL_DUCKING: remember it, or _stop stands the
		// player up inside a vent's ceiling.
		s_SavedDucked = (pl->GetFlags() & FL_DUCKING) != 0 || pl->m_Local.m_bDucked;
		Q_strncpy(s_SavedMap, STRING(gpGlobals->mapname), sizeof(s_SavedMap));
		s_bHaveSaved = true;
	}

	// OBS_ALLOW_ALL: without it the observer code forces IN_EYE/FIXED and won't
	// fall back to free-roam when the ghost ends.
	ConVarRef forcecam("mp_forcecamera");
	if (forcecam.IsValid() && forcecam.GetInt() != 0)
		forcecam.SetValue(0);

	// ORDER MATTERS: the target must be set BEFORE the mode. SetObserverMode
	// runs CheckObserverSettings, which validates the CURRENT target for
	// IN_EYE/CHASE - with no target set yet it force-switches the player to
	// roaming and the requested mode (first person!) never engages. That was
	// exactly the "gh_spectate never starts in first person / mode lost after
	// a level transition" bug. Enter observer state with targetless-safe
	// ROAMING first, then target, then the real mode.
	if (!pl->IsObserver())
		GhostSpec_EnterObserver(pl, OBS_MODE_ROAMING);
	pl->SetObserverTarget(target);
	pl->SetObserverMode(mode);
	// In-eye reads the observer's own view offset; lift it to eye height.
	if (mode == OBS_MODE_IN_EYE)
		pl->SetViewOffset(Vector(0, 0, 64));

	s_bSpectating = true;
	s_bSpecEnded = false;
	s_bFollowIssued = false;
	s_FollowFailedMap[0] = 0;
	s_SpecTarget = target;
	s_SpecKind = kind;
	s_SpecRunSerial = (kind == GH_SPEC_SOLO) ? runSerial : 0;
	s_SpecMode = mode;
	Q_strncpy(s_SpecName, name, sizeof(s_SpecName));

	// From this moment the player is a real spectator: no saving, loading,
	// reloading or suiciding until gh_spectate_stop (or another exit path).
	GhostSpec_InstallCmdBlock();
	GhostSpec_SendHud(pl);

	ClientPrint(pl, HUD_PRINTTALK, UTIL_VarArgs("Spectating %s.\n", name));
}

// Restore the player to normal play (used by gh_spectate_stop).
static void GhostSpec_Stop(CBasePlayer* pl) {
	// Take our v_ model off the viewmodel BEFORE the restore - RestorePlayer's
	// weapon Deploy() then re-dresses it with the player's actual weapon.
	GhostSpec_ClearViewModel(pl);
	if (pl->IsObserver()) {
		// The saved spot is only valid on the map it was saved on. After
		// following the ghost to another map, restore at a spawn point instead
		// of teleporting into a foreign map's void.
		bool bSameMap = s_bHaveSaved && !Q_stricmp(s_SavedMap, STRING(gpGlobals->mapname));
		Vector origin;
		QAngle ang;
		if (bSameMap) {
			origin = s_SavedOrigin;
			ang = s_SavedAngles;
		} else if (CBaseEntity* pSpawn = pl->EntSelectSpawnPoint()) {
			origin = pSpawn->GetAbsOrigin() + Vector(0, 0, 1);
			ang = pSpawn->GetAbsAngles();
		} else {
			origin = pl->GetAbsOrigin();
			ang = pl->EyeAngles();
		}
		GhostSpectate_RestorePlayer(pl, origin, ang, s_bHaveSaved ? s_SavedHealth : 100, bSameMap && s_SavedDucked);
	}
	s_bSpectating = false;
	s_bSpecEnded = false;
	s_SpecTarget = NULL;
	s_SpecName[0] = 0;
	s_SpecRunSerial = 0;
	s_FollowFailedMap[0] = 0;
	// Not waiting for any map change of ours any more.
	s_bSpecMapCmdIssued = false;
	GhostSpec_ClearPending();
	GhostSpec_RemoveCmdBlock();	// saving/loading is allowed again
	GhostSpec_SendHud(pl);	// active=0 -> clears the bottom HUD
	ClientPrint(pl, HUD_PRINTTALK, "Spectate stopped.\n");
}

// gh_spectate on a solo run that is already in the roster: case 2 (by name), or
// case 3 when that file is already loaded. From here on the run is tracked by
// its serial, not its runner's name.
static void GhostSpec_SpectateSoloRun(CBasePlayer* pl, GhostRun* r) {
	const char* curMap = STRING(gpGlobals->mapname);
	if (r->currentMap[0] && Q_stricmp(r->currentMap, curMap) != 0) {
		if (!GhostSpec_SafeMapName(r->currentMap)) { Msg("gh_spectate: bad ghost map name.\n"); return; }
		if (!GhostSpec_MapInstalled(r->currentMap)) { Msg("gh_spectate: map %s is not installed.\n", r->currentMap); return; }
		GhostSpec_SetPending(r->ghostName, GH_SPEC_SOLO, OBS_MODE_IN_EYE, r->serial);
		Msg("gh_spectate: ghost %s is on %s - loading that map...\n", r->ghostName, r->currentMap);
		GhostSpec_IssueMapChange(r->currentMap);
		return;
	}
	GhostEntity* pEnt = r->ent.Get();
	if (pEnt && pEnt->isActive) {
		GhostSpec_Begin(pl, pEnt, OBS_MODE_IN_EYE, r->ghostName, GH_SPEC_SOLO, r->serial);
	} else {
		r->StartRun(false);
		GhostSpec_SetPending(r->ghostName, GH_SPEC_SOLO, OBS_MODE_IN_EYE, r->serial);
	}
}

static void gh_spectate_f(const CCommand& args) {
	if (args.ArgC() < 2 || !args.Arg(1)[0]) {
		Msg("Usage: gh_spectate <ghost name or run file>\n");
		Msg("  online:  gh_spectate <gh_name of a player on the server> (a trailing [GoldSrc] is optional)\n");
		Msg("  solo:    gh_spectate <run file from runs/>\n");
		return;
	}
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl) return;
	if (GhostSpec_RecorderBusy()) {
		Msg("gh_spectate: can't spectate while recording a run (gh_stop first).\n");
		return;
	}
	if (pl->IsInAVehicle()) {
		Msg("gh_spectate: exit the vehicle first.\n");
		return;
	}

	const char* arg = args.Arg(1);
	const char* curMap = STRING(gpGlobals->mapname);

	// The name of a -truehl1 runner on the roster ends in " [GoldSrc]" and has a
	// space in it, so "gh_spectate Bob [GoldSrc]" - typed, or inserted by the
	// autocomplete, which does not quote - arrives as two arguments.
	char typed[128];
	Q_strncpy(typed, arg, sizeof(typed));
	if (args.ArgC() == 3 && !Q_stricmp(args.Arg(2), GH_GOLDSRC_TAG + 1))	// +1: the tag without its space
		Q_snprintf(typed, sizeof(typed), "%s%s", arg, GH_GOLDSRC_TAG);

	// 1) Online ghost by player name? Typed with or without the [GoldSrc] tag.
	if (GhostOnlineRun* orun = GhostOnlineEngine::getEngine()->findRunByTypedName(typed)) {
		const char* gmap = (orun->ent) ? orun->ent->GetCurrentMap() : "";
		if (gmap[0] && Q_stricmp(gmap, curMap) != 0) {
			if (!GhostSpec_SafeMapName(gmap)) { Msg("gh_spectate: bad ghost map name.\n"); return; }
			if (!GhostSpec_MapInstalled(gmap)) { Msg("gh_spectate: %s is on %s, which is not installed.\n", orun->ghostName, gmap); return; }
			GhostSpec_SetPending(orun->ghostName, GH_SPEC_ONLINE, OBS_MODE_IN_EYE, 0);
			Msg("gh_spectate: %s is on %s - loading that map...\n", orun->ghostName, gmap);
			GhostSpec_IssueMapChange(gmap);
			return;
		}
		if (orun->ent && orun->ent->isActive) {
			GhostSpec_Begin(pl, orun->ent, OBS_MODE_IN_EYE, orun->ghostName, GH_SPEC_ONLINE, 0);
		} else {
			// Ghost known but entity not up yet - resolve over the next frames.
			GhostSpec_SetPending(orun->ghostName, GH_SPEC_ONLINE, OBS_MODE_IN_EYE, 0);
		}
		return;
	}

	// 2) Solo ghost already loaded/playing, by name?
	if (GhostRun* r = GhostSpec_FindSoloRun(arg)) {
		GhostSpec_SpectateSoloRun(pl, r);
		return;
	}

	// 3) Treat the argument as a .run file: read its start map + ghost name.
	{
		char base[128];
		Q_strncpy(base, arg, sizeof(base));
		// Accept both "name" and "name.run" - the same rule StartRun applies,
		// so the path compares equal to GhostRun::sourceFile.
		char file[256];
		GhNormalizeRunPath(file, sizeof(file), base);

		// Already loaded from this file: watch that run. Loading another copy
		// added a duplicate ghost every time, and the name lookup could then
		// attach to a different run by the same runner.
		GhostEngine* eng = GhostEngine::getEngine();
		for (int i = 0; i < eng->ghosts.Count(); i++) {
			GhostRun* r = eng->ghosts[i];
			if (r && r->sourceFile[0] && !Q_stricmp(r->sourceFile, file)) {
				GhostSpec_SpectateSoloRun(pl, r);
				return;
			}
		}

		GhostUtils::GhostData gd;
		if (!GhostUtils::openRun(file, &gd) || gd.RunData.Count() == 0) {
			Msg("gh_spectate: no online ghost, loaded ghost or run file named '%s'.\n", typed);	// the whole typed name, "Bob [GoldSrc]" included
			return;
		}
		const char* firstMap = gd.RunData[0].map;
		const char* ghostName = gd.RunData[0].name;
		if (!GhostSpec_SafeMapName(firstMap)) { Msg("gh_spectate: run has a bad start map name.\n"); return; }
		const bool bOnStartMap = (Q_stricmp(firstMap, curMap) == 0);
		if (!bOnStartMap && !GhostSpec_MapInstalled(firstMap)) {
			Msg("gh_spectate: run starts on %s, which is not installed.\n", firstMap);
			return;
		}

		GhostSpec_SetPending(ghostName, GH_SPEC_SOLO, OBS_MODE_IN_EYE, 0);
		Q_strncpy(s_PendingRunFile, base, sizeof(s_PendingRunFile));
		Q_strncpy(s_PendingRunMap, firstMap, sizeof(s_PendingRunMap));

		if (bOnStartMap) {
			// Already on the start map - SpectateThink starts it this frame.
			Msg("gh_spectate: starting run %s...\n", base);
		} else {
			Msg("gh_spectate: run starts on %s - loading that map...\n", firstMap);
			GhostSpec_IssueMapChange(firstMap);
		}
	}
}
//-----------------------------------------------------------------------------
// Autocomplete for gh_spectate. The command already accepts three kinds of
// argument, so the dropdown offers all three: players currently on the server
// first (that is the moving target you usually want), then ghosts already
// loaded, then .run files on disk. The same name can legitimately be all three
// at once, so matches are de-duplicated.
//-----------------------------------------------------------------------------
static void GhSpecAddMatch(char commands[COMMAND_COMPLETION_MAXITEMS][COMMAND_COMPLETION_ITEM_LENGTH],
	int& nMatches, const char* pszCmd, const char* pszCandidate,
	const char* pszPartial, int nPartialLen)
{
	if (nMatches >= COMMAND_COMPLETION_MAXITEMS)
		return;
	if (!pszCandidate || !pszCandidate[0])
		return;
	if (nPartialLen > 0 && Q_strnicmp(pszCandidate, pszPartial, nPartialLen) != 0)
		return;

	const int nSkip = Q_strlen(pszCmd) + 1;	// past "gh_spectate "
	for (int i = 0; i < nMatches; i++)
	{
		if (Q_stricmp(commands[i] + nSkip, pszCandidate) == 0)
			return;
	}

	Q_snprintf(commands[nMatches++], COMMAND_COMPLETION_ITEM_LENGTH, "%s %s", pszCmd, pszCandidate);
}

static int gh_spectate_autocomplete(const char* partial,
	char commands[COMMAND_COMPLETION_MAXITEMS][COMMAND_COMPLETION_ITEM_LENGTH])
{
	const char* pszCmd = "gh_spectate";
	int nMatches = 0;

	// Step past the command name to the fragment actually being typed.
	const char* pszPartial = partial ? partial : "";
	if (Q_strlen(pszPartial) >= Q_strlen(pszCmd))
		pszPartial += Q_strlen(pszCmd);
	while (*pszPartial == ' ')
		pszPartial++;
	const int nPartialLen = Q_strlen(pszPartial);

	// 1. Players on the server right now.
	if (GhostOnlineEngine* pOnline = GhostOnlineEngine::getEngine())
	{
		for (int i = 0; i < pOnline->ghosts.Count(); i++)
		{
			if (GhostOnlineRun* run = pOnline->ghosts[i])
				GhSpecAddMatch(commands, nMatches, pszCmd, run->ghostName, pszPartial, nPartialLen);
		}
	}

	// 2. Ghosts already loaded from disk this session.
	if (GhostEngine* pSolo = GhostEngine::getEngine())
	{
		for (int i = 0; i < pSolo->ghosts.Count(); i++)
		{
			if (GhostRun* run = pSolo->ghosts[i])
				GhSpecAddMatch(commands, nMatches, pszCmd, run->ghostName, pszPartial, nPartialLen);
		}
	}

	// 3. .run files sitting in the runs folder, same source the gh_play /
	//    gh_load autocompletes use.
	// The filename is offered WITH its extension, exactly like the stock
	// CON_COMMAND_AUTOCOMPLETEFILE used by gh_play / gh_load / gh_listrun does
	// (baseautocompletefilelist.cpp:102 formats "<cmd> <name>.<ext>"). Stripping
	// it here produced "vpl" where every other run command wants "vpl.run".
	FileFindHandle_t findHandle;
	const char* pszFile = filesystem->FindFirstEx("runs/*.run", "MOD", &findHandle);
	while (pszFile && nMatches < COMMAND_COMPLETION_MAXITEMS)
	{
		GhSpecAddMatch(commands, nMatches, pszCmd, pszFile, pszPartial, nPartialLen);
		pszFile = filesystem->FindNext(findHandle);
	}
	filesystem->FindClose(findHandle);

	return nMatches;
}

static ConCommand gh_spectate_cmd("gh_spectate", gh_spectate_f,
	"Spectate a ghost: gh_spectate <online player name | loaded ghost name | run file>.", 0,
	gh_spectate_autocomplete);

static void gh_spectate_mode_f(const CCommand& args) {
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl || !s_bSpectating || !pl->IsObserver()) {
		Msg("gh_spectate_mode: not spectating (use gh_spectate first).\n");
		return;
	}
	int m = (args.ArgC() > 1) ? atoi(args.Arg(1)) : 0;
	int obs;
	switch (m) {
	case 1: obs = OBS_MODE_IN_EYE; break;
	case 2: obs = OBS_MODE_CHASE; break;
	case 3: obs = OBS_MODE_ROAMING; break;
	default:
		Msg("Usage: gh_spectate_mode <1|2|3>  (1 = first person, 2 = third person, 3 = free camera)\n");
		return;
	}
	if (obs != OBS_MODE_ROAMING && !s_SpecTarget.Get()) {
		Msg("gh_spectate_mode: the ghost is gone - only free camera (3) is available.\n");
		return;
	}
	pl->SetObserverMode(obs);
	if (obs == OBS_MODE_IN_EYE)
		pl->SetViewOffset(Vector(0, 0, 64));
	s_SpecMode = obs;
	GhostSpec_SendHud(pl);
}
static ConCommand gh_spectate_mode_cmd("gh_spectate_mode", gh_spectate_mode_f,
	"Spectator camera: 1 = first person, 2 = third person, 3 = free camera.", 0);

static void gh_spectate_stop_f(const CCommand& args) {
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl) return;
	if (!s_bSpectating && !pl->IsObserver()) {
		Msg("gh_spectate_stop: not spectating.\n");
		return;
	}
	GhostSpec_Stop(pl);
}
static ConCommand gh_spectate_stop_cmd("gh_spectate_stop", gh_spectate_stop_f,
	"Stop ghost-spectating and restore the player.", 0);

// РќР°С‡Р°С‚СЊ РЅР°Р±Р»СЋРґРµРЅРёРµ Р·Р° РѕРЅР»Р°Р№РЅ-РїСЂРёР·СЂР°РєРѕРј РїРѕ РёРјРµРЅРё, РёР· РєРѕРґР°.
//
// РћС‚РґРµР»СЊРЅР°СЏ С‚РѕС‡РєР° РІС…РѕРґР° СЂСЏРґРѕРј СЃ gh_spectate, Р° РЅРµ engine->ServerCommand СЃ
// РїРѕРґСЃС‚Р°РІР»РµРЅРЅС‹Рј РЅРёРєРѕРј: РЅРёРє - СЌС‚Рѕ СЃС‚СЂРѕРєР°, РїСЂРёС€РµРґС€Р°СЏ СЃ СЃРµСЂРІРµСЂР°, Рё СЃРѕР±РёСЂР°С‚СЊ РёР·
// РЅРµС‘ РєРѕРјР°РЅРґРЅСѓСЋ СЃС‚СЂРѕРєСѓ Р·РЅР°С‡РёС‚ РІРїСѓСЃРєР°С‚СЊ РІ СЃРѕР±СЃС‚РІРµРЅРЅСѓСЋ РєРѕРЅСЃРѕР»СЊ РєР°РІС‹С‡РєРё Рё С‚РѕС‡РєРё СЃ
// Р·Р°РїСЏС‚РѕР№ С‡СѓР¶РѕРіРѕ СЃРѕС‡РёРЅРµРЅРёСЏ.
//
// Р’РѕР·РІСЂР°С‰Р°РµС‚ false, РµСЃР»Рё РЅР°Р±Р»СЋРґР°С‚СЊ СЃРµР№С‡Р°СЃ РЅРµР»СЊР·СЏ: РёРґС‘С‚ Р·Р°РїРёСЃСЊ Р·Р°Р±РµРіР° (РµС‘
// РЅРµР»СЊР·СЏ СЂРІР°С‚СЊ), РёРіСЂРѕРє РІ С‚СЂР°РЅСЃРїРѕСЂС‚Рµ, РёР»Рё РїСЂРёР·СЂР°РєР° СЃ С‚Р°РєРёРј РёРјРµРЅРµРј РЅРµС‚.
bool GhostEngine::BeginOnlineSpectate(const char* name) {
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl || !name || !name[0]) return false;
	if (GhostSpec_RecorderBusy()) return false;
	if (pl->IsInAVehicle()) return false;

	GhostOnlineRun* orun = GhostOnlineEngine::getEngine()->getRun(name);
	if (!orun) return false;

	GhostOnlineEntity* ent = orun->ent.Get();
	// РљР°СЂС‚Сѓ Р·Р° РёРіСЂРѕРєР° РЅРµ РјРµРЅСЏРµРј: РІС‹Р·С‹РІР°СЋС‰РёР№ РІС‹Р±РёСЂР°РµС‚ С†РµР»СЊ РЅР° С‚РµРєСѓС‰РµР№ РєР°СЂС‚Рµ.
	const char* gmap = ent ? ent->GetCurrentMap() : "";
	if (gmap[0] && Q_stricmp(gmap, STRING(gpGlobals->mapname)) != 0) return false;

	if (!ent || !ent->isActive) return false;

	GhostSpec_Begin(pl, ent, OBS_MODE_IN_EYE, orun->ghostName, GH_SPEC_ONLINE, 0);
	return true;
}

// РџСЂРµРєСЂР°С‚РёС‚СЊ РЅР°Р±Р»СЋРґРµРЅРёРµ, РµСЃР»Рё РѕРЅРѕ РёРґС‘С‚. РўРёС…Рѕ: РёРіСЂРѕРєР° СЃСЋРґР° РїСЂРёРІС‘Р» РЅРµ РѕРЅ СЃР°Рј.
void GhostEngine::StopSpectate() {
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl) return;
	if (!s_bSpectating && !pl->IsObserver()) return;
	GhostSpec_Stop(pl);
}

// Per-frame driver: pending resolution, ghost-end handling, cross-map follow.
void GhostEngine::SpectateThink() {
	CBasePlayer* pl = UTIL_GetLocalPlayer();
	if (!pl) return;

	// After every level change, re-sync the spectate HUD as soon as the client
	// can receive reliable messages again. The client HUD survives map loads,
	// so this is what re-shows the bars while following a ghost across maps AND
	// what clears the stale "Spectating ..." text when spectate has ended.
	{
		static bool s_bPrevClientInGame = false;
		bool bInGame = GhostEngine::IsClientInGame();
		if (bInGame && !s_bPrevClientInGame)
			GhostSpec_SendHud(pl);
		s_bPrevClientInGame = bInGame;
	}

	// Keep the first-person spectator viewmodel in sync with the watched
	// ghost's weapon (shows/updates in IN_EYE, hides in chase/free cam).
	GhostSpec_UpdateViewModel(pl);

	// --- Resolve a pending spectate (map just loaded / entity not up yet) ---
	if (s_PendingName[0]) {
		// Nothing observer- or HUD-related until the client is fully in-game -
		// StartObserverMode/usermessages during the signon window misbehave.
		// This ALSO keeps pushing the deadline while the level loads: a long map
		// load used to eat the whole timeout window, which dumped the player out
		// of spectate at a spawn point right after every cross-map follow.
		if (!GhostEngine::IsClientInGame()) {
			s_PendingDeadline = Plat_FloatTime() + 20.0f;
			return;
		}
		if (Plat_FloatTime() > s_PendingDeadline) {
			Msg("gh_spectate: timed out waiting for '%s'.\n", s_PendingName);
			GhostSpec_ClearPending();
			// A map change of ours that never came (refused, overridden) must not
			// stay armed: a later, unrelated shutdown would keep spectate alive.
			s_bSpecMapCmdIssued = false;
			// Mid-follow timeout: STAY spectating as a free camera (the player
			// can pick another ghost or gh_spectate_stop) - never dump him out
			// at a spawn point mid-session.
			if (s_bSpectating) {
				s_bSpecEnded = true;
				s_SpecMode = OBS_MODE_ROAMING;
				if (pl->IsObserver())
					pl->SetObserverMode(OBS_MODE_ROAMING);
				GhostSpec_SendHud(pl);
				ClientPrint(pl, HUD_PRINTTALK, "Ghost lost - free camera. gh_spectate <name> to watch another, gh_spectate_stop to exit.\n");
			}
			return;
		}
		// First entry only: a recording that started while we waited owns the
		// load/kill vtable hooks now, and layering ours over them ends in a
		// freed vtable being written back. (While spectating, gh_record refuses.)
		if (!s_bSpectating && GhostSpec_RecorderBusy()) {
			Msg("gh_spectate: a run is recording - cancelled spectating '%s'.\n", s_PendingName);
			GhostSpec_ClearPending();
			return;
		}
		// Cross-map follow: hold the player in observer mode while the ghost
		// entity comes up on the new map. Without this he spawns as a normal,
		// controllable player and can run around mid-spectate.
		if (s_bSpectating && !pl->IsObserver())
			GhostSpec_EnterObserver(pl, OBS_MODE_ROAMING);
		const char* curMap = STRING(gpGlobals->mapname);
		// A queued solo run wants starting once we're on its first map.
		if (s_PendingRunFile[0]) {
			if (Q_stricmp(curMap, s_PendingRunMap) == 0) {
				GhostRun* nr = GhostEngine::getEngine()->StartRun(s_PendingRunFile, true);
				s_PendingRunFile[0] = 0;
				if (!nr) {
					Msg("gh_spectate: could not start the run.\n");
					GhostSpec_ClearPending();
					return;
				}
				// Attach to exactly this run, not to whichever run of the same
				// runner comes first in the roster.
				s_PendingRunSerial = nr->serial;
			} else {
				return;	// still waiting for the map load
			}
		}
		CBaseEntity* target = NULL;
		const char* tmap = NULL;
		if (s_PendingKind == GH_SPEC_ONLINE) {
			GhostOnlineRun* orun = GhostOnlineEngine::getEngine()->getRun(s_PendingName);
			if (orun && orun->ent && orun->ent->isActive) {
				target = orun->ent;
				tmap = orun->ent->GetCurrentMap();
			}
		} else {
			GhostRun* r = GhostSpec_ResolveSoloRun(s_PendingRunSerial, s_PendingName);
			// A loaded run that is not playing yet starts once we are on its map
			// (gh_spectate on a gh_load-ed ghost from another map waited forever).
			if (r && !r->isPlaying && !r->ent.Get() && Q_stricmp(r->currentMap, curMap) == 0)
				r->StartRun(false);
			GhostEntity* pEnt = r ? r->ent.Get() : NULL;
			if (pEnt && pEnt->isActive) {
				target = pEnt;
				tmap = r->currentMap;
			}
		}
		// Ghost entities stay alive, hidden, while their runner is on another
		// map. Until our own changelevel has landed (still queued on the old
		// map, or refused) such a ghost is not a target: resolving to it there
		// cleared the follow and re-issued it the next frame in a loop, or used
		// up the pending before the load so the new map found nothing to watch.
		if (target && s_bSpecMapCmdIssued && (!tmap || !tmap[0] || Q_stricmp(tmap, curMap) != 0))
			target = NULL;
		if (target) {
			// s_PendingMode carries the camera mode from before the transition -
			// first person stays first person across level changes.
			GhostSpec_Begin(pl, target, s_PendingMode, s_PendingName, s_PendingKind, s_PendingRunSerial);
			GhostSpec_ClearPending();
		}
		return;
	}

	if (!s_bSpectating)
		return;

	// Still spectating but the player entity is fresh (level load without a
	// pending target, late signon). Every deliberate exit goes through
	// GhostSpec_Stop or the load/disconnect hooks now, so this can only be a
	// transition hiccup - put the player straight back into observer mode with
	// the mode he had instead of letting him run around.
	if (!pl->IsObserver()) {
		if (GhostEngine::IsClientInGame()) {
			GhostSpec_EnterObserver(pl, s_SpecMode);
			GhostSpec_SendHud(pl);
		}
		return;
	}

	// --- Watched ghost ended / disappeared -> free camera ---
	if (!s_bSpecEnded && !s_SpecTarget.Get()) {
		s_bSpecEnded = true;
		s_SpecMode = OBS_MODE_ROAMING;
		pl->SetObserverMode(OBS_MODE_ROAMING);
		GhostSpec_SendHud(pl);	// -> "Free Camera"
		ClientPrint(pl, HUD_PRINTTALK, "Ghost ended - free camera. gh_spectate_stop to exit, gh_spectate <name> to watch another.\n");
		return;
	}

	// --- Follow the ghost across level changes ---
	if (!s_bSpecEnded && !s_bFollowIssued && s_SpecName[0]) {
		const char* curMap = STRING(gpGlobals->mapname);
		const char* targetMap = NULL;
		if (s_SpecKind == GH_SPEC_ONLINE) {
			GhostOnlineRun* orun = GhostOnlineEngine::getEngine()->getRun(s_SpecName);
			if (orun && orun->ent)
				targetMap = orun->ent->GetCurrentMap();
		} else {
			GhostRun* r = GhostSpec_ResolveSoloRun(s_SpecRunSerial, s_SpecName);
			if (r)
				targetMap = r->currentMap;
		}
		if (targetMap && targetMap[0] && Q_stricmp(targetMap, curMap) != 0
			&& GhostSpec_SafeMapName(targetMap) && Q_stricmp(targetMap, s_FollowFailedMap) != 0) {
			if (!GhostSpec_MapInstalled(targetMap)) {
				// Remembered, so this is said (and the disk asked) once, not
				// every frame. The camera waits where the ghost left; the follow
				// resumes when it reaches a map we have.
				Q_strncpy(s_FollowFailedMap, targetMap, sizeof(s_FollowFailedMap));
				ClientPrint(pl, HUD_PRINTTALK, UTIL_VarArgs("Ghost moved to %s - map not installed, waiting here.\n", targetMap));
			} else {
				s_bFollowIssued = true;
				// Keep the camera mode across the transition.
				GhostSpec_SetPending(s_SpecName, s_SpecKind, pl->GetObserverMode(), s_SpecRunSerial);
				ClientPrint(pl, HUD_PRINTTALK, UTIL_VarArgs("Ghost moved to %s - following...\n", targetMap));
				GhostSpec_IssueMapChange(targetMap);
			}
		}
	}
}

static ConVar shouldDraw("gh_draw_trails", "1", FCVAR_REPLICATED | FCVAR_ARCHIVE,
	"Toggles global drawing of trails on (1) or off (0).");

bool GhostEngine::shouldDrawTrails() {
	return shouldDraw.GetBool();
}


// Begins a run (formerly inline in CLogicRelay::InputTrigger for the
// "logic_start_train" relay). Zeroes the shared play-time clock and starts the
// timer, ghost playback and recording - all anchored to this exact moment.
// Both run where they are called, on the server frame. When the previous run
// is still closing its native demo (endRun left myFile open), the start waits
// in GhostRecord::QueueStartAfterEnd and UpdateDemoRecording runs it once the
// file is done.
// A restart ends the previous run like gh_stop does (GH_VERIFY_END_STOP).
void GhChapterRun_RunArmed();	// gameinterface.cpp (gh_chapter_run.h): chapter runs
void GhChapterRun_RunBegins();
int GhChapterRun_Level();

void GhostEngine::ArmRun() {
    // An observer is not running. The map's start relay fires for whoever
    // loads d1_trainstation_01, spectators included, and stopAllRuns() below
    // would delete the very ghost being watched (or about to be).
    if (IsSpectating() || IsSpectatePending()) return;
    GhChapterRun_RunArmed();
    GhostRecord::s_endKind = GH_VERIFY_END_STOP;
    if (GhostRecord::myFile) GhostRecord::endRun(BlaTimer::timer()->GetCurrentTime());
    if (GhostRecord::myFile) { GhostRecord::QueueStartAfterEnd(1); return; }
    BlaTimer::timer()->Stop();
    ResetPlayTime();
    getEngine()->stopAllRuns();
    PrecacheAutoplayRuns();
    BlaTimer::timer()->ArmPendingStart();
}

bool GhostEngine::BeginRun() {
	// Same rule as ArmRun: in-eye/chase spectating puts the observer at the
	// watched ghost's origin, so the armed-start poll saw a ghost crossing the
	// start point as the player starting a run.
	if (IsSpectating() || IsSpectatePending())
		return false;
	CBasePlayer* player = UTIL_GetLocalPlayer();
	if (!player)
		return false;
	// Owner 2026-11-27: no run without LiveSplit (SourceSplit) attached. Before
	// anything is touched, so a refused start leaves the previous run as it was.
	if (!GhLsd_StartAllowed())
		return false;

	GhostRecord::s_endKind = GH_VERIFY_END_STOP;
    if (GhostRecord::myFile) GhostRecord::endRun(BlaTimer::timer()->GetCurrentTime());
    if (GhostRecord::myFile) { GhostRecord::QueueStartAfterEnd(2); return true; }
	GhostEngine::ResetPlayTime();
	GhostEngine::getEngine()->stopAllRuns();

	// No playAllGhosts() here: stopAllRuns() has just emptied the roster, so it
	// had nothing to play. Ghosts that race the run come from gh_autoplay below.
	GhChapterRun_RunBegins();	// before the timer and the recording: the run knows whether it is a chapter run
	BlaTimer::timer()->Start();
	// SourceSplit starts LiveSplit's timer only at a new game; a chapter run of levels 2-14 and a gh_demo_start
	// session begin where it sees nothing, so the mod starts it (owner 2026-12-05). A session's flag outlives its
	// run until gh_stop, and a session never starts on a new game's start map: there SourceSplit's start stands alone.
	if (GhChapterRun_Level() > 1
		|| (GhostRecord::DemoStartSession() && !GhRun_StartsAtStartPoint(STRING(gpGlobals->mapname))))
		GhLsMirror_StartLiveSplitTimer();
	if (GhostEngine::getEngine()->shouldAutoRecord() || GhostRecord::DemoRestartNeedsRecording())
	{
		// Give recording and ghost playback the same run-start anchor.
		GhostRecord::pendingStartAnchor = GhostEngine::GetPlayTime();
		GhostRecord::hasPendingStartAnchor = true;
		CCommand recordArgs;
        recordArgs.Tokenize("gh_record");
        GhostRecord::record(recordArgs);
	}
	GhDemoRd_Timer(GhRd::TIMER_START);

	// Pre-load ghost runs so they're ready from cache (no-op if already cached).
	{ CGhLoadScope scope("server BeginRun: autoplay precache", 0.0f, __FILE__, __LINE__ ); GhostEngine::PrecacheAutoplayRuns(); }

	const char* pszRuns = gh_autoplay.GetString();
	if (pszRuns != NULL) {
		CUtlVector<char*> vecRuns;
		Q_SplitString(pszRuns, "/", vecRuns);
		CGhLoadScope scope("server BeginRun: start autoplay ghosts", 0.0f, __FILE__, __LINE__ );
		for (int i = 0; i < vecRuns.Size(); i++)
			GhostEngine::getEngine()->StartRun(vecRuns[i], true);
		vecRuns.PurgeAndDeleteElements();
	}
	return true;
}

//timer
// gh_timer_start zeroes flPlayTime - the clock the recorder, endRun's final
// time and ghost playback all read - and gh_timer_stop zeroes the final time.
// Mid-recording that rewrote the run's official time with no trace in the
// file (and stalled the recorder's samples until the clock caught up). They
// stay plain commands outside a recording; inside one, gh_stop or a new run.
// myFile, not shouldRecord: a demo-mode endRun clears shouldRecord while the
// file is still being finished.
static bool GhTimerCmdRefused(const char* pszCmd) {
	if (!GhostRecord::myFile)
		return false;
	Warning("%s is disabled while a run is being recorded (gh_stop first, or start the timer before gh_record).\n", pszCmd);
	// Refused, so the clock is untouched - but the attempt is the run's business.
	char text[64];
	Q_snprintf(text, sizeof(text), "%s (refused: a run is recording)", pszCmd);
	GhostRecord::LogRunCommand(text);
	return true;
}

void startTimer() {
	if (GhTimerCmdRefused("gh_timer_start"))
		return;
	if (!GhLsd_StartAllowed())
		return;
	BlaTimer::timer()->Start();
}

void stopTimer() {
	if (GhTimerCmdRefused("gh_timer_stop"))
		return;
	BlaTimer::timer()->Stop();
}

// Sent by the client (engine->ServerCmd) the moment it reaches SignOnState==Full
// after a load/changelevel. This is the SourceSplit-faithful point to resume the
// run timer - see BlaTimer::OnClientReady().
void notifyClientIngame() {
	// Exactly one per sign-on: LevelShutdown and ClientDisconnect clear the
	// flag, and the client sends this once, on its IsInGame() rising edge.
	// FCVAR_HIDDEN does not stop anyone typing, binding or alias-looping it, and
	// every repeat rebased BlaTimer::m_iLastTick onto the current host tick, so
	// FrameUpdate in that tick saw a zero delta and the tick never counted - a
	// "_gh_ingame; wait" loop froze the run clock.
	if (GhostEngine::IsClientInGame()) {
		DevMsg("[Ghosting] ignored repeated _gh_ingame\n");
		return;
	}
	// The client is now at SignOnState==Full and can safely receive reliable messages.
	GhostEngine::SetClientInGame(true);
	BlaTimer::timer()->OnClientReady();
	// The verification module's sign-on point (gh_verify_api.h), once per sign-on.
	if (GhostRecord::shouldRecord)
		GhVerify()->OnClientInGame();
}

ConCommand startTimer_c("gh_timer_start", startTimer, "Starts the timer.", 0);
ConCommand stopTimer_c("gh_timer_stop", stopTimer, "Stops the timer.", 0);
// FCVAR_HIDDEN keeps it out of the console list and the autocomplete dropdown -
// it is plumbing the client fires via ServerCmd, not something a player types.
// Hidden, not removed: execution still works exactly as before.
ConCommand ingame_c("_gh_ingame", notifyClientIngame, "Internal: client notifies the server it is fully in-game.", FCVAR_HIDDEN);

CUtlVector<GhostEngine::PrecacheEntry> GhostEngine::s_PrecacheEntries;
char GhostEngine::s_LastAutoplayString[1024] = {0};

void GhostEngine::PrecacheAutoplayRuns() {
	const char* pszRuns = gh_autoplay.GetString();
	if (!pszRuns)
		pszRuns = "";

	// Same gh_autoplay: keep the entries whose file is unchanged and read again
	// only the ones that are missing or stale. Returning early here used to
	// leave a ghost whose file was rewritten (a new PB saved over the raced
	// one) out of the cache for good - GetPrecachedRun drops a stale entry -
	// so every later attempt parsed the whole file in its first timed tick.
	const bool bSameList = !Q_strcmp(s_LastAutoplayString, pszRuns);
	if (!bSameList) {
		Q_strncpy(s_LastAutoplayString, pszRuns, sizeof(s_LastAutoplayString));
		s_PrecacheEntries.Purge();
	}

	if (!pszRuns[0])
		return;

	CUtlVector<char*> vecRuns;
	Q_SplitString(pszRuns, "/", vecRuns);

	for (int i = 0; i < vecRuns.Size(); i++) {
		// Same path rule as StartRun, or a name without ".run" never hit the cache.
		char filePath[256];
		GhNormalizeRunPath(filePath, sizeof(filePath), vecRuns[i]);

		if (bSameList && GetPrecachedRun(filePath))
			continue;	// cached and its file unchanged (a stale entry was just dropped)

		if (!filesystem->FileExists(filePath, "MOD")) {
			if (!bSameList) Msg("Precache: run %s does not exist!\n", filePath);
			continue;
		}

		// Parsed straight into its slot: no temporary GhostData to copy over.
		const int idx = s_PrecacheEntries.AddToTail();
		PrecacheEntry& entry = s_PrecacheEntries[idx];
		Q_strncpy(entry.filePath, filePath, sizeof(entry.filePath));
		entry.mtime = filesystem->GetFileTime(filePath, "MOD");
		entry.size = filesystem->Size(filePath, "MOD");
		if (GhostUtils::openRun(filePath, &entry.data))
			Msg("Precached run %s!\n", filePath);
		else
			s_PrecacheEntries.Remove(idx);
	}
	vecRuns.PurgeAndDeleteElements();
}

// The cached data for filePath (already normalised by the caller), or NULL.
// The pointer is only good until the next precache change - copy from it at
// once. An entry whose file changed or vanished since it was read is dropped,
// so a replaced run is loaded fresh instead of the stale copy playing on until
// gh_autoplay itself changes.
const GhostUtils::GhostData* GhostEngine::GetPrecachedRun(const char* filePath) {
	for (int i = 0; i < s_PrecacheEntries.Count(); i++) {
		PrecacheEntry& e = s_PrecacheEntries[i];
		if (Q_stricmp(e.filePath, filePath) != 0)
			continue;
		if (!filesystem->FileExists(filePath, "MOD") ||
			filesystem->GetFileTime(filePath, "MOD") != e.mtime ||
			filesystem->Size(filePath, "MOD") != e.size) {
			s_PrecacheEntries.Remove(i);
			return NULL;
		}
		return &e.data;
	}
	return NULL;
}

float GhostEngine::flPlayTime = .0f;
static long long s_nPlayTicks = 0;
static double s_flPlayExtraSeconds = 0.0;

static void GhSyncPlayTime() {
	GhostEngine::flPlayTime = (float)((double)s_nPlayTicks * (double)gpGlobals->interval_per_tick + s_flPlayExtraSeconds);
}
void GhostEngine::ResetPlayTime() { s_nPlayTicks = 0; s_flPlayExtraSeconds = 0.0; flPlayTime = 0.0f; }
void GhostEngine::AddPlayTicks(int ticks) { s_nPlayTicks += ticks; GhSyncPlayTime(); }
void GhostEngine::AddPlaySeconds(double seconds) { s_flPlayExtraSeconds += seconds; GhSyncPlayTime(); }

// Starts false: the client isn't in-game until it signs on and sends "_gh_ingame".
bool GhostEngine::s_bClientInGame = false;
void GhostEngine::SetClientInGame(bool bInGame) {
	s_bClientInGame = bInGame;
	// Signed on to the new level: any spectate map change we issued is done.
	if (bInGame)
		s_bSpecMapCmdIssued = false;
}
bool GhostEngine::IsClientInGame() { return s_bClientInGame; }
