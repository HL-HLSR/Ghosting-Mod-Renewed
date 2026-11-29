//=============================================================================
// A run starts only while LiveSplit with SourceSplit is attached to the game.
// See gh_livesplit_detect.h; the looking itself is gh_livesplit_probe.h.
//
// One background thread looks every 2 s and stores the status; the game thread
// only reads it. The thread prints the start hint itself (the first status once
// it holds, LiveSplit letting go, LiveSplit attaching), so it is in the console
// already at the main menu. It never touches engine interfaces.
//=============================================================================
#include "cbase.h"
#include "gh_livesplit_detect.h"
#include "GhostRecord.h"
#include "tier0/threadtools.h"

#ifdef WIN32	// the probe reads the Windows handle table: elsewhere nothing can look (GH_LSD_ENFORCED below)
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
#include "gh_livesplit_probe.h"
#endif
#include "gh_thread_shutdown.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Not FCVAR_ARCHIVE: every launch starts strict.
static ConVar gh_livesplit_required("gh_livesplit_required", "1", FCVAR_DONTRECORD,
	"1 = a run starts only while LiveSplit with SourceSplit is attached to the game. 0 = runs start without it (the run log says so). Not saved: every launch starts at 1.");

static CInterlockedInt s_nStatus;			// GhLsdStatus, written by the worker
static CInterlockedInt s_nSourceSplitDll;	// written by the worker before s_nStatus
#if GH_LSD_SS_HASH_GATE
static CInterlockedInt s_nSourceSplitAllowed;	// the attached LiveSplit's SourceSplit is an allowed build; as above
#endif
static CInterlockedInt s_nRun;
static ThreadHandle_t s_Thread = NULL;

#ifdef WIN32
static unsigned GhLsdWorker(void*) {
	GhLsdProbe probe;
	memset(&probe, 0, sizeof(probe));
	GhLsdHint hint;
	memset(&hint, 0, sizeof(hint));
	bool saidClass = false;
	while (s_nRun) {
		const int looked = GhLsdProbe_Run(probe);
		const int status = GhLsdProbe_Gate(looked, probe.sourceSplitDll);	// no SourceSplit installed: not attached
		s_nSourceSplitDll = probe.sourceSplitDll ? 1 : 0;
#if GH_LSD_SS_HASH_GATE
		const bool allowedBuild = GhLsd_SourceSplitBuild(probe.ssSha256) != NULL;	// the probe hashed the dll in this look
		s_nSourceSplitAllowed = allowedBuild ? 1 : 0;
#endif
		s_nStatus = status;
		if (status != GH_LSD_NONE && !saidClass) {
			saidClass = true;
			DevMsg("[LiveSplit] handle table read with class 0x%lX (0 = could not be read)\n", probe.infoClass);
		}
		if (GhLsd_ShouldHint(hint, status)) {
#if GH_LSD_SS_HASH_GATE
			if (status == GH_LSD_ATTACHED && !allowedBuild)	// not "runs can start"
				Warning("%s", GhLsd_SourceSplitConsoleText());
			else
#endif
			if (status == GH_LSD_ATTACHED)
				Msg("%s", GhLsd_ConsoleText(status, probe.sourceSplitDll));
			else
				Warning("%s", GhLsd_ConsoleText(status, probe.sourceSplitDll));
		}
		for (int i = 0; i < 40 && s_nRun; ++i)
			ThreadSleep(50);
	}
	GhLsdProbe_Free(probe);
	return 0;
}
#endif

// Whether a run needs LiveSplit attached here. Windows: yes. Elsewhere there is no detector (no handle table to
// read), so the rule cannot be checked and is not enforced: the status is GH_LSD_UNCHECKED from the start, a run
// starts, and both the console and the run's own log say that LiveSplit could not be checked.
// To enforce it on a platform that gets a detector: 1 here, and a worker that sets s_nStatus.
#ifdef WIN32
#define GH_LSD_ENFORCED 1
#else
#define GH_LSD_ENFORCED 0
#endif

int GhLsd_Status() {
	return s_nStatus;
}

bool GhLsd_Attached() {
	return s_nStatus == GH_LSD_ATTACHED;
}

bool GhLsd_StartAllowed() {
	const int status = s_nStatus;
#if GH_LSD_SS_HASH_GATE && GH_LSD_ENFORCED
	// The SourceSplit build gate (gh_livesplit_detect.h): LiveSplit is attached, its SourceSplit dll is not an allowed build.
	if (GhLsd_SourceSplitRefused(status, gh_livesplit_required.GetBool(), s_nSourceSplitAllowed != 0)) {
		Warning("%s%s", GhLsd_RefusedText(), GhLsd_SourceSplitConsoleText());
		static double s_dNextBuildScreen = 0.0;	// as below: several refusals in a row
		const double buildNow = Plat_FloatTime();
		CBasePlayer* buildPlayer = UTIL_GetLocalPlayer();
		if (buildPlayer && buildNow >= s_dNextBuildScreen) {
			s_dNextBuildScreen = buildNow + 3.0;
			ClientPrint(buildPlayer, HUD_PRINTCENTER, GhLsd_SourceSplitScreenText());
		}
		return false;
	}
#endif
	if (status == GH_LSD_ATTACHED || !gh_livesplit_required.GetBool() || !GH_LSD_ENFORCED)
		return true;
	const bool dll = s_nSourceSplitDll != 0;
	Warning("%s%s", GhLsd_RefusedText(), GhLsd_ConsoleText(status, dll));
	// The start poll and the triggers can refuse several times in a row.
	static double s_dNextScreen = 0.0;
	const double now = Plat_FloatTime();
	CBasePlayer* player = UTIL_GetLocalPlayer();
	if (player && now >= s_dNextScreen) {
		s_dNextScreen = now + 3.0;
		ClientPrint(player, HUD_PRINTCENTER, GhLsd_ScreenText(status, dll));
	}
	return false;
}

void GhLsd_LogRunStart() {
	const int status = s_nStatus;
	char text[96];
#if GH_LSD_ENFORCED
	Q_snprintf(text, sizeof(text), "livesplit: %s%s", GhLsd_LogName(status),
		status == GH_LSD_ATTACHED || gh_livesplit_required.GetBool() ? "" : ", gh_livesplit_required 0");
#else
	// One line per run start, in the console and in the run's log: nothing looked, nothing was required.
	Q_snprintf(text, sizeof(text), "livesplit: %s, not enforced on this platform", GhLsd_LogName(status));
	Msg("[LiveSplit] LiveSplit attachment cannot be checked on this platform: the run starts without the check.\n");
#endif
	GhostRecord::LogRunCommand(text, status != GH_LSD_ATTACHED);
}

// The thread lives from DLL init to DLL shutdown.
class CGhLsdSystem : public CAutoGameSystem {
public:
	CGhLsdSystem() : CAutoGameSystem("GhLiveSplitDetect") {}
	virtual bool Init() {
#ifdef WIN32
		s_nRun = 1;
		s_Thread = CreateSimpleThread(GhLsdWorker, NULL);
#else
		s_nStatus = GH_LSD_UNCHECKED;	// no detector here: "could not check", not "LiveSplit is not running"
#endif
		return true;
	}
	virtual void Shutdown() {
		s_nRun = 0;
		if (s_Thread)
			GhJoinWorker(s_Thread);
	}
};
static CGhLsdSystem s_GhLsdSystem;
