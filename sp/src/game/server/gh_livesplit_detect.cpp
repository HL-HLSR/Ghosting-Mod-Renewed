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
#include "recipientfilter.h"
#include "tier0/threadtools.h"

#include "../shared/gh_livesplit_attach.h"
#ifdef WIN32	// the probe reads the Windows handle table
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
#include "gh_livesplit_probe.h"
#else			// the probe reads the attach block SourceSplit for Linux writes (gh_livesplit_attach.h) and /proc
#include "gh_livesplit_probe_linux.h"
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

// The attach handshake's block (gh_livesplit_attach.h), found from outside by this exported name. SourceSplit
// for Linux writes it; on Windows it is only read under Wine (a native LiveSplit attached to the game run by Proton).
#ifdef _WIN32
extern "C" __declspec(dllexport) __declspec(align(8)) volatile GhLiveSplitAttach GhostingLiveSplitAttach = { GH_LS_ATTACH_VERSION };
#else
extern "C" __attribute__((visibility("default"), aligned(8))) volatile GhLiveSplitAttach GhostingLiveSplitAttach;
__attribute__((visibility("default"), aligned(8))) volatile GhLiveSplitAttach GhostingLiveSplitAttach = { GH_LS_ATTACH_VERSION };
#endif

static unsigned GhLsdWorker(void*) {
	GhLsdProbe probe;
	memset(&probe, 0, sizeof(probe));
	GhLsdHint hint;
	memset(&hint, 0, sizeof(hint));
#ifdef WIN32
	bool saidClass = false;
#endif
	while (s_nRun) {
#ifdef WIN32
		const int looked = GhLsdProbe_RunWithAttach(probe, &GhostingLiveSplitAttach);
#else
		const int looked = GhLsdProbe_RunLinux(probe, &GhostingLiveSplitAttach, (unsigned)getpid(), GhLsdProbe_NowMs());
#endif
		const int status = GhLsdProbe_Gate(looked, probe.sourceSplitDll);	// no SourceSplit installed: not attached
		s_nSourceSplitDll = probe.sourceSplitDll ? 1 : 0;
#if GH_LSD_SS_HASH_GATE
		const bool allowedBuild = GhLsd_SourceSplitBuild(probe.ssSha256) != NULL;	// the probe hashed the dll in this look
		s_nSourceSplitAllowed = allowedBuild ? 1 : 0;
#endif
		s_nStatus = status;
#ifdef WIN32
		if (status != GH_LSD_NONE && !saidClass) {
			saidClass = true;
			DevMsg("[LiveSplit] handle table read with class 0x%lX (0 = could not be read)\n", probe.infoClass);
		}
#endif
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

// A refused start on the screen: the client's text plate (gh_plate.h), there for 5 s.
static void GhLsd_Plate(CBasePlayer* player, const char* text) {
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhPlate");
		WRITE_STRING(text);
	MessageEnd();
}

// Whether a run needs LiveSplit attached here: yes on both platforms (Linux since 2026-11-30, through the attach
// handshake). Kept as a switch for a platform that has no detector yet.
#define GH_LSD_ENFORCED 1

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
			GhLsd_Plate(buildPlayer, GhLsd_SourceSplitScreenText());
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
		GhLsd_Plate(player, GhLsd_ScreenText(status, dll));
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
		GhostingLiveSplitAttach.version = GH_LS_ATTACH_VERSION;	// ready for a writer (it is also the initial value)
		s_nRun = 1;
		s_Thread = CreateSimpleThread(GhLsdWorker, NULL);
		return true;
	}
	virtual void Shutdown() {
		s_nRun = 0;
		if (s_Thread)
			GhJoinWorker(s_Thread);
	}
};
static CGhLsdSystem s_GhLsdSystem;
