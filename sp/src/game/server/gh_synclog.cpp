//=============================================================================
// gh_synclog - mirror calibration log. See gh_synclog.h.
//
// File writes happen only on the server frame; the LiveSplit samples arrive
// from the mirror worker thread through a mutexed queue drained in Tick.
//=============================================================================
#include "cbase.h"
#include "gh_synclog.h"
#include "gh_lsmirror.h"
#include "GhostEngine.h"
#include "timer.h"
#include "filesystem.h"
#include "tier0/threadtools.h"

#include <time.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static void GhSyncLog_OnToggle(IConVar* var, const char* pOldValue, float flOldValue);

static ConVar gh_synclog("gh_synclog", "0", 0,
	"Write a mirror calibration log (synclogs/*.csv): per-frame HUD value vs raw LiveSplit samples.",
	GhSyncLog_OnToggle);
static ConVar gh_synclog_every("gh_synclog_every", "1", 0,
	"Write a TICK row every N server frames (events and LS samples are always written).");

static FileHandle_t s_LogFile = (FileHandle_t)NULL;
static double s_dNextFlush = 0.0;
static int s_nFrameCounter = 0;

// Edge detection state (server frame only)
static bool s_bWasRunning = false;
static bool s_bWasLoading = false;
static bool s_bWasPaused = false;

// LS sample queue (worker thread -> server frame)
struct GhLsLogSample {
	double wall;
	float seconds;
	char raw[64];
};
static CThreadMutex s_QueueMutex;
static CUtlVector<GhLsLogSample> s_Queue;

bool GhSyncLog_Active() {
	return s_LogFile != (FileHandle_t)NULL;
}

void GhSyncLog_LsSample(double dWall, float flSeconds, const char* szRaw) {
	if (!GhSyncLog_Active())
		return;
	AUTO_LOCK(s_QueueMutex);
	if (s_Queue.Count() >= 2048)
		return;	// backlog cap; the main thread drains every frame
	GhLsLogSample s;
	s.wall = dWall;
	s.seconds = flSeconds;
	Q_strncpy(s.raw, szRaw ? szRaw : "", sizeof(s.raw));
	for (char* p = s.raw; *p; ++p)
		if (*p == ',') *p = ';';	// CSV safety
	s_Queue.AddToTail(s);
}

// Columns: type,wall_ms,igt_ms,mirror_ms,running,loading,paused,map,detail
static void GhSyncLog_WriteRow(const char* type, double dWall, float flMirrorMs, const char* detail) {
	if (!s_LogFile || !filesystem) return;
	BlaTimer* pTimer = BlaTimer::timer();
	const char* map = (gpGlobals && gpGlobals->mapname != NULL_STRING) ? STRING(gpGlobals->mapname) : "";
	filesystem->FPrintf(s_LogFile, "%s,%.3f,%.3f,%.3f,%d,%d,%d,%s,%s\n",
		type,
		dWall * 1000.0,
		GhostEngine::GetPlayTime() * 1000.0f,
		flMirrorMs,
		pTimer->IsRunning() ? 1 : 0,
		pTimer->InLevelLoad() ? 1 : 0,
		(engine && engine->IsPaused()) ? 1 : 0,
		map,
		detail ? detail : "");
}

static void GhSyncLog_Open() {
	if (s_LogFile || !filesystem) return;

	filesystem->CreateDirHierarchy("synclogs", "MOD");

	char path[128];
	time_t now = time(NULL);
	struct tm* lt = localtime(&now);
	Q_snprintf(path, sizeof(path), "synclogs/synclog_%04d%02d%02d_%02d%02d%02d.csv",
		lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday, lt->tm_hour, lt->tm_min, lt->tm_sec);

	s_LogFile = filesystem->Open(path, "w", "MOD");
	if (!s_LogFile) {
		Warning("gh_synclog: could not open %s\n", path);
		return;
	}

	float interval = (gpGlobals && gpGlobals->interval_per_tick > 0.0f) ? gpGlobals->interval_per_tick : 0.0f;
	filesystem->FPrintf(s_LogFile, "# gh_synclog v2 (mirror calibration)\n");
	filesystem->FPrintf(s_LogFile, "# interval_per_tick=%.6f\n", interval);
	filesystem->FPrintf(s_LogFile, "type,wall_ms,igt_ms,mirror_ms,running,loading,paused,map,detail\n");

	BlaTimer* pTimer = BlaTimer::timer();
	s_bWasRunning = pTimer->IsRunning();
	s_bWasLoading = pTimer->InLevelLoad();
	s_bWasPaused = engine ? engine->IsPaused() : false;
	s_nFrameCounter = 0;
	s_dNextFlush = 0.0;
	{
		AUTO_LOCK(s_QueueMutex);
		s_Queue.RemoveAll();
	}

	GhSyncLog_WriteRow("LOG_START", Plat_FloatTime(), -1.0f, "");
	Msg("gh_synclog: writing %s\n", path);
}

static void GhSyncLog_Close() {
	if (!s_LogFile) return;
	GhSyncLog_WriteRow("LOG_END", Plat_FloatTime(), -1.0f, "");
	filesystem->Flush(s_LogFile);
	filesystem->Close(s_LogFile);
	s_LogFile = (FileHandle_t)NULL;
	Msg("gh_synclog: log closed.\n");
}

static void GhSyncLog_OnToggle(IConVar* var, const char* pOldValue, float flOldValue) {
	if (gh_synclog.GetBool())
		GhSyncLog_Open();
	else
		GhSyncLog_Close();
}

class CGhSyncLogSystem : public CAutoGameSystem {
public:
	CGhSyncLogSystem() : CAutoGameSystem("GhSyncLogSystem") {}
	virtual void Shutdown() { GhSyncLog_Close(); }
};
static CGhSyncLogSystem s_GhSyncLogSystem;

void GhSyncLog_Tick() {
	if (!s_LogFile) return;

	double dNow = Plat_FloatTime();
	BlaTimer* pTimer = BlaTimer::timer();

	// State edges as event anchors
	bool bRunning = pTimer->IsRunning();
	if (bRunning != s_bWasRunning) {
		GhSyncLog_WriteRow(bRunning ? "TIMER_START" : "TIMER_STOP", dNow, -1.0f, "");
		s_bWasRunning = bRunning;
	}
	bool bLoading = pTimer->InLevelLoad();
	if (bLoading != s_bWasLoading) {
		GhSyncLog_WriteRow(bLoading ? "LOAD_START" : "LOAD_END", dNow, -1.0f, "");
		s_bWasLoading = bLoading;
	}
	bool bPaused = engine && engine->IsPaused();
	if (bPaused != s_bWasPaused) {
		GhSyncLog_WriteRow(bPaused ? "PAUSE" : "UNPAUSE", dNow, -1.0f, "");
		s_bWasPaused = bPaused;
	}

	// TICK row: the mirror value exactly as the dispatch path computes it
	// (extrapolated LiveSplit seconds; -1000 = mirror inactive -> local time).
	int every = Max(1, gh_synclog_every.GetInt());
	if ((s_nFrameCounter++ % every) == 0) {
		float flLsSeconds = -1.0f;
		bool bMirror = GhLsMirror_GetSeconds(flLsSeconds);
		GhSyncLog_WriteRow("TICK", dNow, bMirror ? flLsSeconds * 1000.0f : -1000.0f, "");
	}

	// Drain the raw LiveSplit samples with THEIR receive stamps
	{
		AUTO_LOCK(s_QueueMutex);
		for (int i = 0; i < s_Queue.Count(); i++) {
			const GhLsLogSample& s = s_Queue[i];
			if (!s_LogFile || !filesystem) break;
			filesystem->FPrintf(s_LogFile, "LS,%.3f,,%.3f,,,,,%s\n",
				s.wall * 1000.0, s.seconds * 1000.0f, s.raw);
		}
		s_Queue.RemoveAll();
	}

	if (dNow >= s_dNextFlush) {
		filesystem->Flush(s_LogFile);
		s_dNextFlush = dNow + 1.0;
	}
}
