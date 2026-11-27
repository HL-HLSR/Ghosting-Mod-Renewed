//=============================================================================
// A run starts only while LiveSplit with SourceSplit is attached to the game.
// See gh_livesplit_detect.h; the looking itself is gh_livesplit_probe.h.
//
// One background thread looks every 2 s and stores the status; the game thread
// only reads it. The thread prints the start hint itself (the status first
// known, LiveSplit letting go, LiveSplit attaching), so it is in the console
// already at the main menu. It never touches engine interfaces.
//=============================================================================
#include "cbase.h"
#include "gh_livesplit_detect.h"
#include "GhostRecord.h"
#include "tier0/threadtools.h"

#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
#include "gh_livesplit_probe.h"
#include "gh_thread_shutdown.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Not FCVAR_ARCHIVE: every launch starts strict.
static ConVar gh_livesplit_required("gh_livesplit_required", "1", FCVAR_DONTRECORD,
	"1 = a run starts only while LiveSplit with SourceSplit is attached to the game. 0 = runs start without it (the run log says so). Not saved: every launch starts at 1.");

static CInterlockedInt s_nStatus;			// GhLsdStatus, written by the worker
static CInterlockedInt s_nSourceSplitDll;	// written by the worker before s_nStatus
static CInterlockedInt s_nRun;
static ThreadHandle_t s_Thread = NULL;

static unsigned GhLsdWorker(void*) {
	GhLsdProbe probe;
	memset(&probe, 0, sizeof(probe));
	int last = GH_LSD_UNKNOWN;
	bool saidClass = false;
	while (s_nRun) {
		const int status = GhLsdProbe_Run(probe);
		s_nSourceSplitDll = probe.sourceSplitDll ? 1 : 0;
		s_nStatus = status;
		if (status != GH_LSD_NONE && !saidClass) {
			saidClass = true;
			DevMsg("[LiveSplit] handle table read with class 0x%lX (0 = could not be read)\n", probe.infoClass);
		}
		if (GhLsd_ShouldHint(last, status)) {
			if (status == GH_LSD_ATTACHED)
				Msg("%s", GhLsd_ConsoleText(status, probe.sourceSplitDll));
			else
				Warning("%s", GhLsd_ConsoleText(status, probe.sourceSplitDll));
		}
		if (status != GH_LSD_UNKNOWN)
			last = status;
		for (int i = 0; i < 40 && s_nRun; ++i)
			ThreadSleep(50);
	}
	GhLsdProbe_Free(probe);
	return 0;
}

int GhLsd_Status() {
	return s_nStatus;
}

bool GhLsd_Attached() {
	return s_nStatus == GH_LSD_ATTACHED;
}

bool GhLsd_StartAllowed() {
	const int status = s_nStatus;
	if (status == GH_LSD_ATTACHED || !gh_livesplit_required.GetBool())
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
	Q_snprintf(text, sizeof(text), "livesplit: %s%s", GhLsd_LogName(status),
		status == GH_LSD_ATTACHED || gh_livesplit_required.GetBool() ? "" : ", gh_livesplit_required 0");
	GhostRecord::LogRunCommand(text, status != GH_LSD_ATTACHED);
}

// The thread lives from DLL init to DLL shutdown.
class CGhLsdSystem : public CAutoGameSystem {
public:
	CGhLsdSystem() : CAutoGameSystem("GhLiveSplitDetect") {}
	virtual bool Init() {
		s_nRun = 1;
		s_Thread = CreateSimpleThread(GhLsdWorker, NULL);
		return true;
	}
	virtual void Shutdown() {
		s_nRun = 0;
		GhJoinWorker(s_Thread);
	}
};
static CGhLsdSystem s_GhLsdSystem;
