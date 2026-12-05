#include "cbase.h"
#include "filesystem.h"
#include "GhostUtils.h"
#include <string>
#include "gh_verify_api.h"

class GhostRecord {

public:

	static bool playerNameDirty;
	static bool mapNameDirty;
	// The level now active was entered by a save load (ServerActivate): its record is TIMER_LOAD, not TIMER_MAP.
	static bool mapEnteredByLoad;
	static bool firstMapRecord;	// the run's first TIMER record of a map: always TIMER_MAP
    static bool shouldRecord;
    static bool demoRecording; // native demo segments accompany this .run
    static bool s_bEndImmediately; // shutdown: stop demos now, do not defer endRun
    // Every server GameFrame: finishes an endRun still waiting for its native
    // demo to close, then runs a start queued behind it (QueueStartAfterEnd).
    static void UpdateDemoRecording(bool simulating);
    // Attempt boundaries use trusted engine save/map lifecycle notifications.
    static void DemoSaveLoadRequested(const char* save);
    static void DemoRestartGameInit();
    static void DemoRestartGameShutdown();
    static void PrepareDemoMapLoad(const char* map, bool loadGame, bool background);
    static void ServiceDemoRestart();
    static bool DemoRestartNeedsRecording();
    // The run belongs to a gh_demo_start session (until gh_stop).
    static bool DemoStartSession();
    // DLLShutdown: no dispatch hook of ours may outlive server.dll.
    static void ReleaseCommandHooksAtShutdown();
    // Our load/reload/cheat command hooks are installed (a run's or a restart's).
    static bool CommandHooksHeld();
    static void QueueDemoHash(const char* relativeFile);
    // ArmRun (1) / BeginRun (2) once the previous run has finished closing.
    static void QueueStartAfterEnd(int kind);
    // LevelShutdown: finish an endRun still waiting for its demo (no server
    // frame may follow - menu, load screen) and drop a queued start.
    static void FinishPendingEnd();
    // The same wait tried again now, outside a server frame: true when no run file is open any more.
    static bool RetryPendingEnd();
    // Chapter runs (gh_chapter_run.h): hook / unhook changelevel and changelevel2.
    static void ChapterHooks(bool on);
	static bool firstTime;

	static float startTime;
	static float nextTime;
	static float pauseAccumulator;

	// Share the same run-start anchor with timer and ghost playback.
	static float pendingStartAnchor;
	static bool  hasPendingStartAnchor;

	static FileHandle_t myFile;

	static void onNameChange(IConVar*, const char*, float);

	static void writeLine(const char* map, const char* name, float ti, float x, float y, float z, float yaw, float pitch = 0.0f, unsigned char weapon = 0, short hp = -1, short armor = -1, short clip = -1, short ammo = -1, const char* heldModel = "", const Vector* heldPos = NULL, const QAngle* heldAng = NULL, bool paused = false, unsigned char eyeZ = 64, unsigned int keys = 0);

	static void writeHeader();

	static void endRun(float);

	static const char* getGhostName();

	static void record(const CCommand&);
	static void stop(const CCommand&);

	static char playerName[256];
	static char fileName[256];
	static char mapName[64];	// the engine's map names are up to 63 chars

	// --- Tail metadata ---
	static GhostRunMetadata runMetadata;

	// Collect snapshot data at record start
	static void collectBindsViaEngine();
	// A mod command that changes the run's timing or recording, while a run is
	// recorded: handed to the verification module (gh_verify_api.h).
	// suspicious: a cheat-like command; otherwise neutral run control.
	static void LogRunCommand(const char* text, bool suspicious = true);
	// SHA-256 helpers.
	static bool HashFileSha256(const char* absPath, char out[SHA256_HEX_LEN]);
	static bool HashLoadedModule(const char* moduleName, char out[SHA256_HEX_LEN]);

	// Called from GameFrame on a level transition while recording (the demo's
	// TIMER_MAP record).
	static void OnMapChanged(const char* newMap);

	// Permanent enforcement: sv_airaccelerate / sv_allow_wait_command may only be
	// changed with sv_cheats 1 (even by a plugin). Installs once, self-guarded.
	static void InstallCheatEnforcement();

	// Tail block writers
	static void writeU8(unsigned char v);
	static void writeU16LE(unsigned short v);
	static void writeF32(float v);
	static void writeBlock(GhostTailBlockType type, const unsigned char* data, int dataLen);
	static void writeTailMetadata();
	// Demo segment hashes: fold the finished ones into runMetadata.demoFiles;
	// bWaitForAll blocks (bounded) until all are done.
	static void finishModuleHashes(bool bWaitForAll);
	static void BeginHashSession();
	// Join retained workers before filesystem / DLL teardown.
	static void ShutdownHashWorkers();
	// How the open run is ending (GhVerifyRunEnd), for the verification module's
	// report on the closed file.
	static int s_endKind;
	// A chapter run's clock stopped at its finish and the run is still open (gh_chapter_run.h: it closes on the next
	// map): the final ticks, -1 = no such run. Whoever ends the run from then on - the arrival, a quit, a
	// disconnect, gh_stop, a new run - ends it as its finish at these ticks (endRun).
	static float s_finishLatchTicks;
	// ...and the demo segments begun when its level change went on, -1 = that level change has not gone on yet.
	static int s_finishLatchSegments;
	static int DemoSegments();	// native demo segments begun in the open run; -1 = it records no native demo
	static void PumpDemo();		// the recorder's queued records go out now (into the open segment), as every server frame does

	// load/reload hooks while a run records (demo restart, verification module)
	static void InstallCheatHooks();
	static void RemoveCheatHooks();
	// For the verification module (gh_verify_api.h): hook `index` of the list above,
	// its command name and whether that command's vtable is no longer the hook's
	// (an entry another hook buried never counts). False past the end.
	static bool CommandHookState(int index, char* name, int nameSize, bool* replaced);
	// The build id the native demo recorder's SetIdentity gets.
	static const char* DemoBuildId();

};

// GHRD timer record into the current demo segment (no-op without a demo
// session). Events: GhRd::TimerEvent.
void GhDemoRd_Timer(int event, float timerSeconds = -1.0f);
