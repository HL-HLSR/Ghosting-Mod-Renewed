#ifndef GH_VERIFY_API_H
#define GH_VERIFY_API_H
#pragma once
// Hook points for the optional run-verification module, ghosting_verify.dll. It is
// not part of this source tree. client.dll and server.dll each load it, when it is
// there, from their own folder and call the hooks below; without it every hook is
// a no-op and the game plays exactly as it does with it (runs then carry no
// private evidence block and no RunComplete report).
//
// ABI: plain abstract classes with virtual functions only, and POD / const char* /
// int arguments - no STL, no CUtl*, no Valve classes. Any change to a signature, to
// the order of the virtuals or to their number needs a new GH_VERIFY_INTERFACE string.
// 002: both classes grew after the first published layout (001), so a module and a
// game DLL from different sides of that change refuse each other instead of calling
// past the end of a vtable.
// 004: IGhVerify::SealGhrdMac (the native demo recorder moved into client.dll).
// 005: IGhVerifyHost::LiveSplitSplitCount / GetLiveSplitSplit / GetPlayerMotion (the run package's LiveSplit
// splits and the player's motion at transitions, 2026-11-28).
// 006: IGhVerifyHost::ChapterRun (chapter runs: which level the open run is, 2026-11-28).
// 007: IGhVerifyHost::RunLoads / GetLiveSplitLoadTicks (2026-11-29).
// 008: GhVerifyLsSplit::gameTime, GhVerifyLsLoadTicks' estimates and verdict, QueryLiveSplitFinal answers game
// time, IGhVerifyHost::LevelFromSave (2026-11-29, the review of 007). A struct changed inside "007" between two
// commits of that day: no build of a 007 game or module is kept.

#define GH_VERIFY_INTERFACE "GhVerify008"
#define GH_VERIFY_DLL_NAME "ghosting_verify.dll"
#define GH_VERIFY_FACTORY_NAME "GhVerify_Create"
// The module exports:
//   extern "C" __declspec(dllexport) void* GhVerify_Create(const char* version, void* host, int isClient);
// version is GH_VERIFY_INTERFACE, host an IGhVerifyHost*, isClient 1 in client.dll.
// It returns an IGhVerify* for that version, or NULL (then nothing is called).
typedef void* (*GhVerifyCreateFn)(const char* version, void* host, int isClient);

// How a run ended (IGhVerify::OnRunFileClosed).
enum GhVerifyRunEnd {
	GH_VERIFY_END_FINISH = 0,	// the run's finish
	GH_VERIFY_END_STOP = 1,		// gh_stop, or a new run started over it
	GH_VERIFY_END_QUIET = 2,	// level or game shutdown, a demo restart: nothing is shown
};

// Source Ghosting Tool's load feature as the mod sees it (IGhVerify::OnSgtLoadFeature).
enum GhVerifySgtLoad {
	GH_VERIFY_SGT_LOAD_OFF = 0,
	GH_VERIFY_SGT_LOAD_ON = 1,		// requested and available
	GH_VERIFY_SGT_LOAD_SEALED = -1,	// provider detach or shutdown: no more optional work
};

// One native demo segment of the open run (runline.h GhostDemoFile).
struct GhVerifyDemoFile {
	char file[160];
	char map[32];
	float start, end;					// run clock when the segment opened / closed
	unsigned long long size;
	int closed;
	char sha256[65];
	unsigned startTick, endTick;		// engine host_tickcount at open / close
	int headerTicks;					// recorded ticks from the native header
};

// One demo issue of the open run (runline.h GhostDemoIssue).
struct GhVerifyDemoIssue {
	float timestamp;
	char map[32];
	char detail[160];
};

// The open run's demo session.
struct GhVerifyDemoSession {
	char runName[65];					// demos/<runName>/
	char firstMap[32];
	int incomplete;
	int hasChain;						// the GHRD chain below was read at the run's end
	unsigned char runId[16];
	unsigned records;
	unsigned char lastMac[16];
};

// One LiveSplit split the server's mirror worker saw (gh_lsmirror.h; IGhVerifyHost::GetLiveSplitSplit).
// LiveSplit is the player's program: what it answers is information, never proof.
struct GhVerifyLsSplit {
	int index;				// LiveSplit's split index after the change (getsplitindex; -1 = reset)
	char name[64];			// the split just done (getprevioussplitname), "" when none
	char lsTime[32];		// LiveSplit's time of that split (getlastsplittime: in its current timing method), verbatim
	float lsSeconds;		// lsTime parsed; -1 when it is not a time
	int runTicks;			// the run clock then (the LiveSplit block's ticks, BlaTimer)
	char map[32];			// the map then (the LiveSplit block)
	unsigned runId;			// the LiveSplit block's run number then
	int gameTime;			// 1: lsTime is game time (LiveSplit's timing method then was Game Time); 0: Real Time, or not known
};

// What LiveSplit's game time gained per finished save load (IGhVerifyHost::GetLiveSplitLoadTicks; server
// gh_ls_loadticks.h has the method and what is left unmeasured).
struct GhVerifyLsLoadTicks {
	int loads;				// finished loads of the run the worker saw
	int measured;			// of them measured: single save loads with enough samples on both sides
	float mean, spread;		// of the measured ones' estimates: mean and standard deviation, in ticks
	float ticksPerFrame;	// played ticks per host frame at the normal pace over the run (information)
	int dropped;			// times LiveSplit's game time stood still or went back while the game played
	float centre;			// the trimmed mean of list: LiveSplit's ticks per load
	int verdict;			// 1: one tick a load; 0: not one; -1: nothing is said (GhLsLoadTicks::Verdict)
	int listed;				// entries in list (the first ones)
	float list[256];		// each measured load's estimate, in ticks
};

// The client HUD as client.dll sees it (IGhVerifyHost::GetHudState).
struct GhVerifyHudState {
	unsigned viewport;		// the client mode's viewport (vgui::VPANEL), the HUD elements' parent; 0 without one
	int shouldDraw;			// CHudElement::ShouldDraw of an element without hidden bits or render groups
	int spectating;			// GhostSpec_ClientSpectating(): the ghost spectator bars are up
	int plateAnchorY;		// GhGetPlateStackAnchorY(viewport): the fixed plate-stack anchor
	int cheatsReserve;		// GhGetCheatsWarningReserve(): what the sv_cheats warning takes above it
	unsigned resets;		// CHud::ResetHUD calls so far (every HUD element's Reset)
	float realtime;			// gpGlobals->realtime
};

// Implemented by the game DLLs: what the module may read and do. Server state
// answers 0 / "" / NULL in client.dll.
class IGhVerifyHost {
public:
	// CreateInterfaceFn of engine.dll and of this game DLL, as void*.
	virtual void* EngineFactory() = 0;
	virtual void* GameFactory() = 0;
	// client.dll's native demo recorder (GHDemoRecorder003, IGhDemoRecorder*), or NULL.
	virtual void* DemoRecorder() = 0;
	// The attached Source Ghosting Tool module (HMODULE), or NULL. Main thread.
	virtual void* SgtProviderModule() = 0;

	// The run (server).
	virtual int IsRecording() = 0;					// a run is being recorded
	virtual int IsDemoRecording() = 0;				// ...with native demo segments
	virtual const char* RunFileName() = 0;			// "runs/<name>.run" while a run file is open
	virtual float RunStartTime() = 0;				// run start on the play-time clock
	virtual float PlayTime() = 0;					// the play-time clock (pause-aware, no loads)
	virtual int HostTick() = 0;
	virtual float TickInterval() = 0;
	virtual const char* MapName() = 0;
	// The run timer (BlaTimer).
	virtual int TimerRunning() = 0;
	virtual float TimerTicks() = 0;
	virtual int TimerInLevelLoad() = 0;
	virtual int TimerCompletedOn(const char* map) = 0;
	// The bind snapshot taken at run start (BLOCK_DISPLAY_BINDS uses it too).
	virtual int BindCount() = 0;
	virtual int GetBind(int index, char* key, int keySize, char* command, int commandSize) = 0;
	// The open run's native demo manifest.
	virtual int DemoFileCount() = 0;
	virtual int GetDemoFile(int index, GhVerifyDemoFile* out) = 0;
	virtual int DemoIssueCount() = 0;
	virtual int GetDemoIssue(int index, GhVerifyDemoIssue* out) = 0;
	virtual int GetDemoSession(GhVerifyDemoSession* out) = 0;
	// One tail block into the run file. Only inside IGhVerify::OnAppendPrivateTail,
	// and never a public block type (mod version, display binds, playlist, end).
	virtual void WriteTailBlock(int type, const unsigned char* data, int length) = 0;
	// LiveSplit (gh_lsmirror.h): its GAME time at the run's end with one reading - 2 = its timer had ended and
	// text is its final game time, 1 = it had not and text is its current game time, 0 = no reading - and the
	// worker query of the current game time used for mid-run samples. Never its real time (008).
	virtual int QueryLiveSplitFinal(char* text, int textSize, float* seconds) = 0;
	virtual int StartLiveSplitQuery() = 0;
	virtual int FinishLiveSplitQuery(float* seconds, double* latency) = 0;
	// This game DLL's IFileSystem* (the one it got at DLL init), as void*.
	virtual void* FileSystem() = 0;
	// The HL1 movement mode flag as this DLL has it cached (TrueHL1_Active, -truehl1).
	virtual int TrueHL1Active() = 0;
	// The build id the game hands the native demo recorder's SetIdentity ("" in client.dll).
	virtual const char* DemoBuildId() = 0;
	// The game's own command dispatch hooks (load / reload while a run records):
	// entry `index`, its command name, and *replaced = 1 when that command's
	// vtable is no longer the hook's (never for an entry another hook buried).
	// 0 past the end (and always in client.dll).
	virtual int GetCommandHook(int index, char* name, int nameSize, int* replaced) = 0;
	// Source Ghosting Tool as this DLL's bridge sees it: attached (registered and
	// taking requests), and the attached provider's API table (const SGT_API*) or
	// NULL. Main thread.
	virtual int SgtAttached() = 0;
	virtual const void* SgtProviderApi() = 0;
	// Where client.dll's Source Ghosting Tool autoload looks for its sibling
	// sourceoptimizetool.dll (UTF-8); "" before it looked, and always in server.dll.
	virtual const char* SgtSiblingPath() = 0;
	// client.dll's native demo recorder has a run in progress (GhDemoRunActive); 0 in server.dll.
	virtual int DemoRunActive() = 0;
	// The client HUD now; 0 (and *out zeroed) in server.dll.
	virtual int GetHudState(GhVerifyHudState* out) = 0;
	// LiveSplit splits the mirror worker saw since the run started (at most 512; 0 in client.dll) and one of
	// them (0 past the end). Main thread; never waits on LiveSplit.
	virtual int LiveSplitSplitCount() = 0;
	virtual int GetLiveSplitSplit(int index, GhVerifyLsSplit* out) = 0;
	// The local player's absolute origin and velocity (3 floats each) now; 0 and zeros without a player,
	// and always in client.dll.
	virtual int GetPlayerMotion(float* origin, float* velocity) = 0;
	// The chapter (individual level) run in progress: its level 1-14 (gh_chapters.h), 0 = the run is not one,
	// and always in client.dll. Read at the run's start (IGhVerify::OnRunStart).
	virtual int ChapterRun() = 0;
	// GhVerify007: the finished loads the run clock counted in the run now running or just ended, and the ticks
	// each one cost (server gh_load_cost.h: 1, hard-wired). The final ticks hold them already.
	virtual void RunLoads(int* saveLoads, int* mapChanges, int* ticksEach) = 0;
	// GhVerify007: what LiveSplit's game time gained per finished load of this run, measured by the mirror worker
	// (gh_lsmirror.cpp). 0 = not measured (no LiveSplit, Linux); out is zeroed then.
	virtual int GetLiveSplitLoadTicks(GhVerifyLsLoadTicks* out) = 0;
	// GhVerify008: 1 when a save load brought up the level now up (not a level change, not `map`).
	virtual int LevelFromSave() = 0;
};

// Implemented by the module. Every hook has a no-op default; the comment says
// where the game calls it. Main thread unless said otherwise.
class IGhVerify {
public:
	// Right after loading / right before FreeLibrary (client.dll or server.dll
	// init and shutdown).
	virtual void OnInit() {}
	virtual void OnShutdown() {}

	// --- the run (server) ---
	// gh_record opened the run file (record start snapshot).
	virtual void OnRunStart() {}
	// Before the native demo session begins, after the recorder's SetIdentity
	// (its DLL hashes come from DemoIdentity below).
	virtual void OnDemoBegin(const char* /*stem*/) {}
	// The first endRun call, while the demo can still carry records.
	virtual void OnRunEnding() {}
	// endRun: the run is over, before the tail is written. finalTicks is the
	// run length in BlaTimer ticks.
	virtual void OnRunFinalize(float /*finalTicks*/) {}
	// writeTailMetadata, after the public playlist block: the module's own
	// blocks through IGhVerifyHost::WriteTailBlock.
	virtual void OnAppendPrivateTail() {}
	// The run file is closed and copied beside its demos. endKind: GhVerifyRunEnd.
	virtual void OnRunFileClosed(const char* /*fileName*/, int /*endKind*/) {}
	// A mod command that changes the run's timing or recording, while recording.
	virtual void OnRunCommand(const char* /*text*/, int /*suspicious*/) {}
	// load / reload while recording, before the engine runs it.
	virtual void OnCommand(const char* /*commandLine*/) {}
	// Every cvar change (the permanent enforcement callback), recording or not.
	virtual void OnCvarChanged(const char* /*name*/, const char* /*value*/, const char* /*oldValue*/, float /*oldFloat*/) {}
	// host_timescale is about to be put back to 1 (cheats off).
	virtual void OnBeforeTimescaleReset() {}
	// The recorder entered a map while recording.
	virtual void OnMapEntered(const char* /*map*/) {}
	// Every server frame while recording (before the frame's sample).
	virtual void OnServerFrame(int /*simulating*/) {}
	// Every recorded frame, after its sample; runTime on the run clock.
	virtual void OnRecordingFrame(float /*runTime*/) {}
	// LevelShutdown (every level, recording or not).
	virtual void OnLevelShutdown() {}
	// The client reached full sign-on (server: while recording; client: every
	// in-game rising edge).
	virtual void OnClientInGame() {}
	// A closed demo segment was hashed (segment is 1-based). Under the hash lock.
	virtual void OnDemoSegmentHashed(int /*segment*/, unsigned long long /*size*/, const char* /*sha256*/) {}
	// Something was found tampered with: -truehl1 movement settings put back, or
	// a command hook buried under another one.
	virtual void OnTamper(const char* /*what*/, const char* /*detail*/) {}

	// --- GHRD (gh_demo_rd.h) ---
	// The chain MAC of one record: 1 valid, 0 invalid, -1 not checked.
	virtual int CheckGhrdMac(const unsigned char* /*prevMac*/, unsigned /*seq*/, const unsigned char* /*head*/, int /*headLength*/, const unsigned char* /*mac*/) { return -1; }

	// --- Source Ghosting Tool (sgt_host_bridge.cpp) ---
	// The autoload is about to plugin_load this file (UTF-8 path); 0 = do not load.
	virtual int SgtBeforeLoad(const char* /*path*/) { return 1; }
	// A provider (const SGT_API*) asks to attach in client.dll; nonzero = an SGT_ERROR_* refusal.
	virtual int SgtAttach(const void* /*sgtApi*/) { return 0; }
	// The autoload window is over (or shutdown): release whatever SgtBeforeLoad held.
	virtual void SgtReleaseFile() {}
	// server.dll: the provider's load feature changed (GhVerifySgtLoad).
	virtual void OnSgtLoadFeature(int /*state*/) {}

	// --- crash log (server CrashHandler.cpp) ---
	// Text for the crash log's game section; out[0] = 0 for none. Exception context.
	virtual void CrashLogText(char* out, int size) { if (out && size > 0) out[0] = 0; }

	// --- native demo identity (server, gh_record) ---
	// The DLL hashes for the recorder's one SetIdentity call, right before it:
	// nonzero when the module filled both (SHA-256 hex, "" for a DLL it could not
	// hash, always terminated); with 0 the game passes "" for both.
	virtual int DemoIdentity(char* /*clientSha*/, int /*clientSize*/, char* /*serverSha*/, int /*serverSize*/) { return 0; }

	// --- GHRD playback (client gh_demo_rdview.h) ---
	// A CVAR, COMMAND or DETECTION record of the demo being played, its MAC
	// already checked: type, and the body without the 3-byte head and the MAC.
	// 0: nothing to show; 1: text is a console line; 2: text is an anti-cheat
	// alarm (red on the console and the overlay, counted as an anti-cheat event).
	virtual int DescribeGhrdRecord(unsigned /*type*/, const unsigned char* /*body*/, int /*length*/, char* text, int textSize) {
		if (text && textSize > 0) text[0] = 0;
		return 0;
	}

	// --- GHRD recording (client gh_demo_provider.cpp) ---
	// The chain MAC of one record the recorder seals (same inputs as CheckGhrdMac):
	// 1 = the 16-byte mac is written; 0 = not sealed (the record gets a zero MAC).
	virtual int SealGhrdMac(const unsigned char* /*prevMac*/, unsigned /*seq*/, const unsigned char* /*head*/, int /*headLength*/, unsigned char* /*mac*/) { return 0; }
};

// The loaded module's hooks, or a static no-op object: never NULL.
IGhVerify* GhVerify();
// DLL init / shutdown of client.dll and server.dll. Load takes only
// <folder of this DLL>\ghosting_verify.dll; anything missing or refused leaves
// the no-op object and one DevMsg line. Unload calls OnShutdown, then FreeLibrary.
void GhVerify_Load();
void GhVerify_Unload();
// server.dll writeTailMetadata: OnAppendPrivateTail with WriteTailBlock allowed.
void GhVerify_AppendPrivateTail();

#endif // GH_VERIFY_API_H
