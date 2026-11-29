#ifndef GH_CHAPTER_RUN_H
#define GH_CHAPTER_RUN_H
// Chapter runs (individual levels; owner 2026-11-28, speedrun.com/hl2hl1 levels). The levels, their maps, the
// command names and the texts are gh_chapters.h (pure, unit tested); this is the run. Half-Life 2 only.
//
//   gh_chapter <1-14>, or the level's own command (gh_chapter_route_kanal ...): meant for a key. The commands are
//                client.dll's (GhostClient.cpp) so that they run from the main menu too - a server.dll command
//                does not run without a server; they come in through IGhChapterRun.
//   The command  loads the level's first map the way the New Game chapter select does - cfg\chapterN.cfg is
//                "map <first map>", and that line is what the command issues, so the player has the chapter's
//                normal starting equipment (the map's own new-game logic gives it). On that map already, it
//                loads the map again. It does nothing but say why while a run is recorded, while a finished
//                run's file is still being closed, while the run timer is running or armed, while a demo plays,
//                during a level load, while spectating, and when LiveSplit with SourceSplit is not attached
//                (GhLsd_StartAllowed, as for any run). In the main menu (no level up) gh_stop and gh_timer_stop
//                do not run: there the command itself first ends a CHAPTER run the last game left behind; a full
//                run left behind is the player's - the command says how to go on with it or stop it.
//   The request  lives from the command to the run's start, and only in the game the command loaded: a new game
//                the command did not load (New Game, `map`) and the main menu end it, and a chapter run still
//                on with it. A full run is never a chapter run, and a chapter run never a full run.
//   The start    level 1: the full run's own start on d1_trainstation_01 (the start relay arms the run, the
//                start point begins it; from a save too). Levels 2-14: the first server frame after the client
//                is in the game on the level's first map (GhostEngine::IsClientInGame, the signal the run
//                clock resumes on after every load) - BeginRun there, as gh_demo_start does.
//   The finish   the level change from the level's last map to the next level's first map, when the change is
//                asked for (the changelevel / changelevel2 command: a trigger_changelevel issues changelevel2,
//                and it runs before the next server frame, so the run clock reads what it read at the touch):
//                the clock stops there, with the final time (the LiveSplit block, the HUD, the demo's TIMER
//                finish record), and the level change goes on at once.
//   The close    (owner 2026-11-29) on the map the player arrives on: the run is still recorded through the load
//                (which costs the stopped clock nothing), and a few frames after the arrival's demo segment has
//                begun the run and its demos close, the completion box appears and the zip is packed
//                (GhChapters::ArrivalCloses). From the stop on, anything else that ends the run - a quit, a
//                disconnect, the main menu, a save loaded, gh_stop, a new run, a second level change - ends it as
//                that finish too (GhostRecord::s_finishLatchTicks); a level change asked for while the file is
//                closing waits for it, as before. Level 14: the game's own finish, on its map.
//   Not finished a map that is not the level's (map, changelevel, a save of another map), gh_stop, or the timer
//                stopped: the run ends as a stopped run does (no finish time, no zip).
// A full run never passes through here: without the command nothing below runs, and the changelevel hook is
// installed only while a chapter run is on.
// Included once, by gameinterface.cpp.
#include "gh_chapters.h"
#include "gh_time_format.h"
#include "gh_demo_rd.h"
#include "gh_livesplit_detect.h"
#include "cdll_int.h"
#include "gh_posix_module.h"

void GhFinishRun(CBasePlayer* pLocalPlayer); // player.cpp

namespace GhChapterRun {
static int s_pending = 0;			// the level asked for; its run starts by itself on its first map
static bool s_pendingLevelUp = false;	// ...and that map's level is up (LevelInit)
static bool s_issued = false;		// ...or the command's `map` is still on its way: no level has come up since
static double s_issuedTime = 0.0;	// ...issued then (GhChapters::RequestExpired)
static bool s_issuedDown = false;	// ...and the game it was issued in has gone down with no new game begun yet
static bool s_gameInit = false;		// a game began (GameInit: `map`, `load`) since the last level came up
static bool s_foreign = false;		// the chapter run's game is gone (a new game the command did not load, the
									// main menu): the run ends, not finished, at its next step
static bool s_startTried = false;	// levels 2-14: BeginRun was called for this level session
static int s_level = 0;				// the chapter run in progress
static bool s_levelActive = false;	// a level is up (LevelInit .. LevelShutdown)
static bool s_closing = false;		// a finished run's file is closing: the level change waits for it
static int s_requeues = 0;			// ...and was put back into the command buffer this many times
static char s_held[256] = "";		// ...or is held here until the file is closed (Frame)
static int s_arrive = 0;			// the level whose clock stopped at its finish; its run closes on arrival
static int s_arriveTicks = 0;		// ...its final ticks
static int s_arriveSegments = 0;	// ...the recorder's segment count at the stop
static int s_arriveFrames = 0;		// ...frames in the game since this level came up
static int s_arriveSegFrames = 0;	// ...and of them since the recorder began a new segment
static int s_stopPasses = 0;		// the level change that stopped the clock comes again this many more times (ChangeLevel)
static int s_finishTick = 0;		// host tick of the finish, for the developer line
static double s_finishTime = 0.0;
static bool s_hooked = false;

static void Hooks(bool on) {
	if (on == s_hooked) return;
	s_hooked = on;
	GhostRecord::ChapterHooks(on);
}

static void Screen(const char* text) {
	CBasePlayer* player = GhostEngine::IsClientInGame() ? UTIL_GetLocalPlayer() : NULL;	// no level up: no player is asked for
	if (player) ClientPrint(player, HUD_PRINTCENTER, text);
}

static bool PlayingDemo() {
#ifdef WIN32
	CreateInterfaceFn factory = Sys_GetFactory("engine");
#else
	CreateInterfaceFn factory = GhPosixGetLoadedFactory("engine.so");
#endif
	IVEngineClient* client = factory ? (IVEngineClient*)factory(VENGINE_CLIENT_INTERFACE_VERSION, NULL) : NULL;
	return client && client->IsPlayingDemo();
}

static bool EpisodeFolder() {
	char dir[MAX_PATH], game[MAX_PATH];
	engine->GetGameDir(dir, sizeof(dir));
	V_FileBase(dir, game, sizeof(game));
	return !Q_stricmp(game, "episodic") || !Q_stricmp(game, "ep2");
}

static void Finished(int level, int ticks) {
	char time[32];
	GhFormatRunTimeMs(GhRunTimeMs(ticks, gpGlobals->interval_per_tick), time, sizeof(time));
	const char* name = GhChapters::Get(level)->name;
	Msg(GhChapters::FinishedFormat(), level, name, time, level, name, time);
}

// The chapter run is over without its finish. A run still going (the level's maps were left) ends here the way
// gh_stop ends one.
static void NotFinished(int why) {
	const int level = s_level;
	s_level = 0;
	if (s_foreign) why = GhChapters::LEFT_CHAPTER;	// whichever step of the run notices it first
	s_foreign = false;
	if (!level) return;
	const char* name = GhChapters::Get(level)->name;
	Warning(GhChapters::NotFinishedFormat(), level, name, GhChapters::NotFinishedText(why, false),
		level, name, GhChapters::NotFinishedText(why, true));
	Screen(GhChapters::NotFinishedScreenText(why));
	if (!BlaTimer::timer()->IsRunning()) return;
	if (GhostRecord::myFile && GhostRecord::shouldRecord) {
		GhostRecord::LogRunCommand("chapter run: not finished", false);
		GhostRecord::s_endKind = GH_VERIFY_END_STOP;
		GhostRecord::endRun(BlaTimer::timer()->GetCurrentTime());
	}
	BlaTimer::timer()->Stop();
}

// The player's suit and weapons, for the list (what the level's first map gave).
static void SayEquipment() {
	CBasePlayer* player = UTIL_GetLocalPlayer();
	if (!player) return;
	char text[1024] = "";
	for (int i = 0; i < MAX_WEAPONS; ++i) {
		CBaseCombatWeapon* weapon = player->GetWeapon(i);
		if (!weapon) continue;
		Q_strncat(text, " ", sizeof(text), COPY_ALL_CHARACTERS);
		Q_strncat(text, weapon->GetClassname(), sizeof(text), COPY_ALL_CHARACTERS);
	}
	Msg("[Chapter run] equipment on %s: suit %s, weapons:%s\n", STRING(gpGlobals->mapname),
		player->IsSuitEquipped() ? "yes" : "no", text[0] ? text : " none");
}

static void Usage() {
	Msg("%s", GhChapters::UsageText());
	for (int level = 1; level <= GhChapters::LEVELS; ++level) {
		const GhChapters::Level* l = GhChapters::Get(level);
		int last = 0;
		while (l->maps[last + 1]) ++last;
		Msg("  %2d  %-28s %-28s %s%s%s\n", level, l->name, l->command, l->maps[0], last ? " .. " : "", last ? l->maps[last] : "");
	}
	if (s_level)
		Msg("[Chapter run] now: level %d \"%s\" is running.\n", s_level, GhChapters::Get(s_level)->name);
	else if (s_pending)
		Msg("[Chapter run] now: level %d \"%s\" starts by itself on %s.\n", s_pending, GhChapters::Get(s_pending)->name,
			GhChapters::Get(s_pending)->maps[0]);
	else
		Msg("[Chapter run] now: no chapter run.\n");
	SayEquipment();
}

// The main menu (no level up): gh_stop and gh_timer_stop are server.dll's and do not run there, so the command
// ends the chapter run the game the player disconnected from left behind - its recording, its timer - as those
// two commands end one.
static void EndLeftoverRun() {
	CCommand stop;
	stop.Tokenize("gh_stop");
	GhostRecord::s_bEndImmediately = true;	// no server frame comes in the menu to close the demo in (as DLLShutdown)
	GhostRecord::stop(stop);
	GhostRecord::s_bEndImmediately = false;
	BlaTimer::timer()->Stop();
}

static void Command(const char* name, const char* number) {
	const int level = GhChapters::LevelOfCommand(name, number);
	if (!level) { Usage(); return; }
	const GhChapters::Level* l = GhChapters::Get(level);
	// The main menu: a chapter run the last game left behind is no reason to refuse - the command ends it (below).
	// A full run left there is the player's to go on with (its save) or to stop (on a map): refused, with that said.
	const bool menu = !s_levelActive && !s_issued;
	const bool timer = BlaTimer::timer()->IsRunning() || BlaTimer::timer()->IsPendingStart();
	int why = -1;
	if (EpisodeFolder()) why = GhChapters::REFUSED_GAME;
	else if (PlayingDemo()) why = GhChapters::REFUSED_DEMO;
	else if (s_arrive) why = GhChapters::REFUSED_FINISHING;	// a finished run that has not closed on its next map yet
	else if (menu && !s_level && (GhostRecord::shouldRecord || timer)) why = GhChapters::REFUSED_LEFTOVER;
	else if (!menu && GhostRecord::shouldRecord) why = GhChapters::REFUSED_RECORDING;
	// A finished run closes its file over the next frames, and only then is its zip packed: the load below would
	// close it as a level shutdown does, without the zip.
	else if (s_closing || (GhostRecord::myFile && !GhostRecord::shouldRecord && GhostRecord::s_endKind == GH_VERIFY_END_FINISH))
		why = GhChapters::REFUSED_FINISHING;
	else if (!menu && timer) why = GhChapters::REFUSED_TIMER;
	else if (s_issued || (s_levelActive && !GhostEngine::IsClientInGame())) why = GhChapters::REFUSED_LOADING;
	else if (GhostEngine::IsSpectating() || GhostEngine::IsSpectatePending()) why = GhChapters::REFUSED_SPECTATING;
	else if (!engine->IsMapValid(l->maps[0])) why = GhChapters::REFUSED_NO_MAP;
	if (why >= 0) {
		Warning("%s", GhChapters::RefusedConsoleText(why));
		Screen(GhChapters::RefusedScreenText(why));
		return;
	}
	if (!GhLsd_StartAllowed()) return;	// it says why (console and center print)
	if (menu && s_level) EndLeftoverRun();	// only now: a command that is refused ends nothing
	// A stopped run whose file is still closing closes now, as the map's level shutdown would close it: the new
	// run never waits behind it. (A finished one was refused above.)
	GhostRecord::FinishPendingEnd();
	s_pending = level;
	s_pendingLevelUp = s_startTried = false;
	s_issued = true;
	s_issuedDown = false;
	s_issuedTime = Plat_FloatTime();
	Msg(GhChapters::LoadingFormat(), level, l->name, l->maps[0], level, l->name, l->maps[0]);
	char command[64];
	Q_snprintf(command, sizeof(command), "map %s\n", l->maps[0]);
	engine->ServerCommand(command);
}

// CServerGameDLL::GameInit: a game begins (`map`, `load`; not a level change).
inline void GameInit() {
	s_gameInit = true;
	s_issuedDown = false;
}

// CServerGameDLL::GameShutdown. A game that began and is shut down before any level came up is a load the engine
// could not finish: the request it may have been for is dropped. The game the command was issued in goes down
// right before the command's own game begins (GameInit, in the same step): when a frame comes in between
// (Think), another command took the `map`'s place (a disconnect in the same frame), and no level will come.
inline void GameShutdown() {
	if (s_gameInit) {
		s_gameInit = s_issued = false;
		s_pending = 0;
	}
	s_issuedDown = s_issued;
}

// CServerGameDLL::LevelInit. A request lives on only on its level's first map, loaded by the command (level 1: from
// a save of that map too - its run begins at the map's start point either way). A new game the command did not
// load is never a chapter run (GhChapters::ForeignNewGame): the request dies, a chapter run still on ends.
inline void LevelInit(const char* map, bool loadGame, bool background) {
	const bool foreign = GhChapters::ForeignNewGame(s_gameInit, loadGame, s_issued);
	s_issued = s_issuedDown = s_gameInit = false;
	s_levelActive = true;
	s_closing = false;
	s_held[0] = 0;
	s_arriveFrames = s_arriveSegFrames = 0;
	s_stopPasses = 0;
	if (foreign && s_level) s_foreign = true;
	s_pending = GhChapters::RequestAtLevelInit(s_pending, map, loadGame, background, foreign);
	if (!s_pending) return;
	s_pendingLevelUp = true;
	s_startTried = false;
}

// CServerGameDLL::LevelShutdown, after GhostRecord::FinishPendingEnd: a finished run's file that was still closing
// is closed now, and the level change that waited for it goes with the level.
inline void LevelShutdown() {
	s_levelActive = s_closing = false;
	s_held[0] = 0;
}

// The finished run whose clock stopped at the level change closes now: its demos, its file, the box, the zip.
// immediately: no server frame will come to close the demo in (the main menu).
static void CloseArrived(bool immediately) {
	const int ticks = s_arriveTicks;
	s_arrive = 0;
	if (!GhostRecord::myFile) {	// something else has ended it already (as its finish: the latch)
		GhostRecord::s_finishLatchTicks = -1.0f;
		return;
	}
	s_finishTick = GhostEngine::GetHostTick();
	s_finishTime = Plat_FloatTime();
	const bool nativeDemo = GhostRecord::demoRecording;	// endRun stops its own segment (GhFinishRun)
	CBasePlayer* player = immediately ? NULL : UTIL_GetLocalPlayer();
	GhostRecord::s_bEndImmediately = immediately;
	GhostRecord::endRun((float)ticks);
	GhostRecord::s_bEndImmediately = false;
	if (!nativeDemo && player) engine->ClientCommand(player->edict(), "stop");
	s_closing = GhostRecord::myFile != NULL;	// a level change asked for meanwhile waits for the file
	s_requeues = 0;
}

// CServerGameDLL::Think: every frame, in the main menu too (GameFrame runs only with a level). No level up and no
// `map` of the command on its way is the main menu: the game the request or the chapter run belonged to is gone.
// The request dies here - a save loaded from the menu later is no chapter run - and a chapter run still on ends,
// not finished, at its next step (the next level's first frame, or the command).
// The command's `map` whose place another command took (GameShutdown), or that has met no level for a minute,
// never will: the request is dropped, so the command works again and no later game is taken for the one it loaded.
inline void Think() {
	if (s_issued && (s_issuedDown || GhChapters::RequestExpired(Plat_FloatTime(), s_issuedTime))) {
		s_issued = s_issuedDown = false;
		s_pending = 0;
	}
	if (s_levelActive || s_issued) return;
	s_pending = 0;
	if (s_level) s_foreign = true;
	if (s_arrive) CloseArrived(true);	// the game is gone before the next map came up: the finished run closes here
}

// GhostEngine::BeginRun, right before the run starts: the run is the pending level's when it starts on that
// level's first map; any other run is no chapter run.
inline void RunBegins() {
	s_arrive = 0;	// BeginRun has ended that run's recording: as its finish (the latch)
	if (s_level) NotFinished(GhChapters::TIMER_STOPPED);	// another run starts over it (BeginRun has ended its recording)
	const char* map = STRING(gpGlobals->mapname);
	const GhChapters::Level* l = GhChapters::Get(s_pending);
	s_level = l && GhChapters::Same(map, l->maps[0]) ? s_pending : 0;
	s_pending = 0;
	if (!s_level) return;
	Hooks(true);
	Msg(GhChapters::StartedFormat(), s_level, l->name, map, s_level, l->name, map);
}

// GhostEngine::ArmRun (d1_trainstation_01's start relay): a level 1 run armed again - its start save loaded - is
// a new attempt of level 1.
inline void RunArmed() {
	s_arrive = 0;	// ArmRun ends a run still open, a finished one as its finish (the latch)
	if (s_foreign) NotFinished(GhChapters::LEFT_CHAPTER);	// New Game over a level 1 run: a full run, no new attempt
	if (s_level != 1) return;
	s_level = 0;
	s_pending = 1;
	s_pendingLevelUp = true;
}

// gh_stop: the chapter run is over, and so is a request still waiting for its start.
inline void Stopped() {
	s_pending = 0;
	s_arrive = 0;	// gh_stop after the clock stopped at the finish closed the run as that finish (the latch)
	if (s_level) NotFinished(GhChapters::RUN_STOPPED);
}

// CServerGameDLL::GameFrame, after the timer's FrameUpdate and the run triggers.
inline void Frame() {
	if (s_closing && s_held[0] && !GhostRecord::myFile) {
		// The finished run's file is closed: the level change it held back goes on (ChangeLevel lets it pass).
		char command[sizeof(s_held)];
		Q_strncpy(command, s_held, sizeof(command));
		s_held[0] = 0;
		engine->ServerCommand(command);
	}
	if (s_closing && !s_held[0] && !GhostRecord::myFile) s_closing = false;	// closed, and no level change waited for it
	if (s_hooked && !s_level && !s_closing && !s_arrive) Hooks(false);
	if (!s_level && !s_pending && !s_arrive) return;
	CBasePlayer* player = UTIL_GetLocalPlayer();
	if (!player || !GhostEngine::IsClientInGame()) return;
	if (s_arrive && !GhostRecord::myFile) CloseArrived(false);	// ended by something else meanwhile: nothing is left to close
	if (s_arrive && !s_closing) {
		// The finished run's arrival: it closes a few frames into the next map's demo segment.
		++s_arriveFrames;
		const int segments = GhostRecord::DemoSegments();
		const bool newSegment = segments > s_arriveSegments;
		if (newSegment) ++s_arriveSegFrames;
		if (GhChapters::ArrivalCloses(s_arriveFrames, newSegment, s_arriveSegFrames)) CloseArrived(false);
	}
	const char* map = STRING(gpGlobals->mapname);
	if (s_pending > 1 && s_pendingLevelUp && !s_startTried) {
		// The first frame the player is in the game on the level's first map. A refused start (BeginRun's
		// LiveSplit gate said why) is no chapter run.
		s_startTried = true;
		if (!GhostEngine::BeginRun()) s_pending = 0;
	}
	if (!s_level) return;
	if (s_foreign)
		NotFinished(GhChapters::LEFT_CHAPTER);
	else if (!BlaTimer::timer()->IsRunning()) {
		// Level 14 ends at the game's own finish (gh_run_triggers.h): the timer stopped as completed, here.
		if (BlaTimer::timer()->IsCompletedOn(map)) {
			Finished(s_level, (int)BlaTimer::timer()->CompletedTicks());
			s_level = 0;
		} else
			NotFinished(GhChapters::TIMER_STOPPED);
	} else if (!GhChapters::InLevel(s_level, map))
		NotFinished(GhChapters::LEFT_CHAPTER);
}

// GhostRecord.cpp's dispatch hook on changelevel / changelevel2 while a chapter run is on. True: the command is
// held back (it comes again by itself once the finished run's file is closed).
inline bool ChangeLevel(const CCommand& command) {
	if (s_level && !s_foreign && command.ArgC() >= 2 && BlaTimer::timer()->IsRunning() && !BlaTimer::timer()->InLevelLoad()
		&& GhChapters::Finishes(s_level, STRING(gpGlobals->mapname), command.Arg(1))) {
		CBasePlayer* player = UTIL_GetLocalPlayer();
		if (player && GhostEngine::IsClientInGame()) {
			// The clock stops here with the final time, published as at any finish (GhFinishRun's order: the
			// LiveSplit block, the timer, the HUD's last message, the demo's TIMER finish record). The run stays
			// open: it closes on the map this level change leads to (Frame), and until then every other end of
			// it is this finish (the latch). The level change itself goes on now.
			const int level = s_level, ticks = BlaTimer::timer()->RunTicks();
			GhLsBlock_Finish(ticks, gpGlobals->interval_per_tick);
			BlaTimer::timer()->Stop();
			BlaTimer::timer()->MarkCompleted((float)ticks);
			BlaTimer::timer()->DispatchTimeMessage((float)ticks);
			GhDemoRd_Timer(GhRd::TIMER_FINISH, ticks * gpGlobals->interval_per_tick);
			s_level = 0;
			Finished(level, ticks);
			if (!(GhostRecord::myFile && GhostRecord::shouldRecord)) {
				engine->ClientCommand(player->edict(), "stop");	// no recorded run: only a demo of the player's own, as GhFinishRun
				return false;
			}
			GhostRecord::s_finishLatchTicks = (float)ticks;
			GhostRecord::s_finishLatchSegments = -1;
			s_arrive = level;
			s_arriveTicks = ticks;
			s_arriveSegments = GhostRecord::DemoSegments();
			s_arriveFrames = s_arriveSegFrames = 0;
			// The TIMER finish record must be in THIS map's demo before the level goes down: the recorder only
			// queues it, and sends its queue as console commands when it is pumped (a few records a round). So
			// it is pumped here, and the level change is put back into the command buffer behind those commands -
			// twice, each time after another pump - and goes on the third time it comes, in the same tick.
			GhostRecord::PumpDemo();
			s_stopPasses = 2;
			char again[sizeof(s_held)];
			Q_snprintf(again, sizeof(again), "%s\n", command.GetCommandString());
			engine->ServerCommand(again);
			return true;
		}
	}
	if (s_stopPasses > 0 && s_arrive && !s_closing) {
		if (--s_stopPasses > 0) {
			GhostRecord::PumpDemo();
			char again[sizeof(s_held)];
			Q_snprintf(again, sizeof(again), "%s\n", command.GetCommandString());
			engine->ServerCommand(again);
			return true;
		}
		GhostRecord::s_finishLatchSegments = GhostRecord::DemoSegments();
		return false;	// the level change that stopped the clock, behind its records now
	}
	// A level change asked for before the finished run closed on its arrival: it closes now, and this change waits.
	const bool closedNow = s_arrive && !s_closing;
	if (closedNow) CloseArrived(false);
	if (!s_closing) return false;
	// The run's last demo records go into the demo as console commands, queued by the recorder each time the end
	// is tried; this command is put back behind them and comes again in the same pass of the command buffer, by
	// when they have run and the segment can be closed and the file finished: the level change then goes on in
	// the tick it was asked in. A few rounds at most (the recorder queues a few records a round); a run that
	// still is not closed then keeps the command until it is (Frame; endRun gives up by itself after 5 s).
	if (!closedNow && GhostRecord::myFile) GhostRecord::RetryPendingEnd();
	if (!GhostRecord::myFile) {
		s_closing = false;
		s_held[0] = 0;
		DevMsg("[Chapter run] the level change waited %d tick(s), %.1f ms for the run file\n",
			GhostEngine::GetHostTick() - s_finishTick, (Plat_FloatTime() - s_finishTime) * 1000.0);
		return false;
	}
	char text[sizeof(s_held)];
	Q_snprintf(text, sizeof(text), "%s\n", command.GetCommandString());
	DevMsg(2, "[Chapter run] %s at host tick %d: the run file is still open, %s\n", command.Arg(0), GhostEngine::GetHostTick(),
		s_requeues < 16 ? "put back into the command buffer" : "held until it is closed");
	if (s_requeues < 16) {
		++s_requeues;
		engine->ServerCommand(text);
	} else if (!s_held[0])
		Q_strncpy(s_held, text, sizeof(s_held));	// Frame issues it once the file is closed
	return true;
}

// client.dll's commands come in here (IGhChapterRun, gh_chapters.h).
class CApi : public IGhChapterRun {
public:
	virtual void Command(const char* name, const char* number) { GhChapterRun::Command(name, number); }
};
static CApi s_api;
EXPOSE_SINGLE_INTERFACE_GLOBALVAR(CApi, IGhChapterRun, GH_CHAPTER_RUN_INTERFACE, s_api);
} // namespace GhChapterRun

// For GhostEngine.cpp, GhostRecord.cpp, player.cpp and gh_verify_api.cpp.
int GhChapterRun_Level() { return GhChapterRun::s_level; }
void GhChapterRun_RunBegins() { GhChapterRun::RunBegins(); }
void GhChapterRun_RunArmed() { GhChapterRun::RunArmed(); }
void GhChapterRun_Stopped() { GhChapterRun::Stopped(); }
bool GhChapterRun_ChangeLevel(const CCommand& command) { return GhChapterRun::ChangeLevel(command); }
#endif
