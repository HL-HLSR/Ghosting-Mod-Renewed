//=============================================================================
// gh_timer_mirror - gh_timer displays LiveSplit's time. See gh_lsmirror.h.
//
// One background thread owns the polling connection to LiveSplit's command pipe
// (gh_livesplit_pipe.h) and stores the latest parsed sample under a mutex; the
// server frame only reads that snapshot. The thread never touches engine
// interfaces.
//=============================================================================
#include "cbase.h"
#include "gh_lsmirror.h"
#include "gh_livesplit_block.h"
#include "gh_time_format.h"
#include "gh_synclog.h"
#include "gh_input_validation.h"	// GhInput::SaneNumber
#include "gh_livesplit_detect.h"	// GhLsd_Attached: the mirror is on by itself while LiveSplit is attached
#include "gh_verify_api.h"			// GhVerifyLsSplit: the run package's LiveSplit splits
#include "gh_ls_loadticks.h"		// LiveSplit's ticks per finished load, measured
#include "tier0/threadtools.h"

#pragma warning(push)
#pragma warning(disable: 4005)
#ifdef WIN32
#include <windows.h>
#endif
#include "gh_livesplit_pipe.h"	// Windows: LiveSplit's named pipe; elsewhere its TCP server, by the same calls
#pragma warning(pop)
#include "gh_thread_shutdown.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static void GhLsMirror_OnToggle(IConVar* var, const char* pOldValue, float flOldValue);

static ConVar gh_timer_mirror("gh_timer_mirror", "0", FCVAR_ARCHIVE,
	"Show LiveSplit's time on gh_timer (on by itself while LiveSplit is attached). Falls back to the local timer when LiveSplit does not answer.",
	GhLsMirror_OnToggle);
static ConVar gh_timer_mirror_interval("gh_timer_mirror_interval", "10", FCVAR_ARCHIVE,
	"LiveSplit poll period in milliseconds.");

// Owner 2026-11-27: the in-game time matches LiveSplit by itself, so while
// LiveSplit is attached to the game the mirror is on whatever gh_timer_mirror
// says. GhLsMirror_IsEnabled stays the cvar: it is the explicit request the
// HUD's "gh_timer_mirror is on, but LiveSplit is not answering" stands for.
static bool GhLsMirror_On() {
	return gh_timer_mirror.GetBool() || GhLsd_Attached();
}

//-----------------------------------------------------------------------------
// Reply parsing: "HH:MM:SS.fffffff" / "MM:SS.ff" / "SS.ff" (dot or comma
// decimals - LiveSplit formats invariant, but be liberal). -1 on failure.
//-----------------------------------------------------------------------------
// Signed variant, for the deltas.
//
// ParseSeconds below refuses a leading '-' on purpose: a clock reading that
// starts with a dash is LiveSplit saying "nothing here", and treating it as a
// negative time would put the run before its own start. A DELTA is the one
// place where the dash is a real minus sign, so it gets its own parser rather
// than a flag on that one.
static float GhLsMirror_ParseSignedSeconds(const char* s) {
	if (!s || !s[0])
		return 0.0f;

	float flSign = 1.0f;
	if (*s == '-') { flSign = -1.0f; s++; }
	else if (*s == '+') { s++; }
	if (!*s)
		return 0.0f;

	// "00:00:06.1000000", "6.1", "1:06.1" - fold on ':' the same way the
	// unsigned parser does.
	float parts[3] = { 0.0f, 0.0f, 0.0f };
	int nParts = 0;
	char buf[64];
	Q_strncpy(buf, s, sizeof(buf));
	for (char* p = buf; *p; ++p)
		if (*p == ',') *p = '.';

	char* start = buf;
	for (char* p = buf; ; ++p) {
		if (*p == ':' || *p == '\0') {
			const bool bEnd = (*p == '\0');
			*p = '\0';
			if (nParts >= 3) return 0.0f;
			parts[nParts++] = (float)atof(start);
			if (bEnd) break;
			start = p + 1;
		}
	}
	if (nParts == 0)
		return 0.0f;

	float flSeconds = 0.0f;
	for (int i = 0; i < nParts; i++)
		flSeconds = flSeconds * 60.0f + parts[i];
	// "1e39:-1e39" folds to inf*60 + -inf = NaN; nothing to show then.
	if (!GhInput::SaneNumber(flSeconds, 360000.0f))
		return 0.0f;
	return flSign * flSeconds;
}

static float GhLsMirror_ParseSeconds(const char* s) {
	if (!s || !s[0] || s[0] == '[' || s[0] == '-')
		return -1.0f;

	// Split on ':' - at most hours:minutes:seconds.
	float parts[3] = { 0.0f, 0.0f, 0.0f };
	int nParts = 0;
	char buf[64];
	Q_strncpy(buf, s, sizeof(buf));
	// Comma decimal -> dot so atof handles it.
	for (char* p = buf; *p; ++p)
		if (*p == ',') *p = '.';

	char* start = buf;
	for (char* p = buf; ; ++p) {
		if (*p == ':' || *p == '\0') {
			bool bEnd = (*p == '\0');
			*p = '\0';
			if (nParts >= 3) return -1.0f;
			parts[nParts++] = (float)atof(start);
			if (bEnd) break;
			start = p + 1;
		}
	}
	if (nParts == 0) return -1.0f;

	float flSeconds = 0.0f;
	for (int i = 0; i < nParts; i++)
		flSeconds = flSeconds * 60.0f + parts[i];
	// Sanity: < 100 hours, and finite. "1e39:-1e39" folds to inf*60 + -inf =
	// NaN, which slips past plain comparisons (and /fp:fast may fold them):
	// SaneNumber is a bit test. The reader treats a NaN final time as a
	// corrupt file, so a fake listener could otherwise force "malformed".
	if (!GhInput::SaneNumber(flSeconds, 360000.0f) || flSeconds < 0.0f)
		return -1.0f;
	return flSeconds;
}

// The block is found from outside by its exported name (SourceSplit, the lab).
#ifdef _WIN32
#define GH_LS_BLOCK extern "C" __declspec(dllexport) __declspec(align(8)) volatile GhLiveSplitBlock
#define GH_LS_BLOCK_HERE GH_LS_BLOCK
#else
#define GH_LS_BLOCK extern "C" __attribute__((visibility("default"), aligned(8))) volatile GhLiveSplitBlock
// g++ warns about `extern` on a definition; the declaration above it has already given it C linkage.
#define GH_LS_BLOCK_HERE __attribute__((visibility("default"), aligned(8))) volatile GhLiveSplitBlock
#endif

//-----------------------------------------------------------------------------
// Shared snapshot
//-----------------------------------------------------------------------------
static CThreadMutex s_Mutex;

// LiveSplit's ticks per finished load (gh_ls_loadticks.h). The game thread only counts: the run's played ticks, its
// finished loads and the save loads among them, whether a load is open, and the run's number; the worker hands its
// own reading of LiveSplit's game time (no query is added) to the sums ten times a second.
static volatile long s_nLtPlayed = 0, s_nLtLoads = 0, s_nLtSaveLoads = 0, s_nLtInLoad = 0, s_nLtRun = 0;
static GhLsLoadTicks::State s_LoadTicks;	// the worker's; read at the run's end under s_Mutex

void GhLsMirror_Played(int ticks) { ThreadInterlockedExchangeAdd(&s_nLtPlayed, ticks); }
void GhLsMirror_InLoad(bool open) { ThreadInterlockedExchange(&s_nLtInLoad, open ? 1 : 0); }
void GhLsMirror_LoadFinished(bool saveLoad) {
	if (saveLoad)
		ThreadInterlockedIncrement(&s_nLtSaveLoads);	// first: the worker reads the save loads after the loads
	ThreadInterlockedIncrement(&s_nLtLoads);
}
static float s_flLastSeconds = -1.0f;	// parsed; -1 = nothing valid yet

// Latest "getdelta" reply, verbatim (e.g. "-13.6", "+2.41"). Kept as text rather
// than a float: LiveSplit already formats it the way the runner configured, and
// an empty reply means "no comparison yet", which a number cannot express.
static char s_szDelta[24] = "";

// Gold-split state. See the derivation by the "getdelta Best Segments" query.
static float s_flGoldBase = 0.0f;		// delta vs Best Segments at the last sample
static bool  s_bHaveGoldBase = false;	// ...and whether that sample was real
static int   s_nLastSplitIndex = -9999;	// so the first sample is never read as a split
static bool  s_bLastSplitGold = false;	// the segment just finished beat its best
static double s_dLastSampleTime = 0.0;	// Plat_FloatTime() at receive
// True while consecutive samples are increasing - i.e. LiveSplit's clock is
// visibly running. Gates the display extrapolation below so a frozen timer
// (load screen, run over) is shown frozen instead of creeping forward.
static bool s_bAdvancing = false;

static CInterlockedInt s_bThreadRun;
static CInterlockedInt s_nThreadAlive;
static ThreadHandle_t s_LsMirrorThread = NULL;
static CInterlockedInt s_nPipeDenied;	// the last open: the pipe refused the game (LiveSplit as administrator)
static CInterlockedInt s_nStartAskMs;	// GhLsMirror_StartLiveSplitTimer's moment (ms, never 0); 0 = no ask
static CInterlockedInt s_nResetAskMs;	// GhLsMirror_ResetLiveSplitTimer's moment, the same way

static bool GhLsBlock_ReadRun(unsigned& runId, bool& running, double& seconds);	// by the block, below
static bool GhLsBlock_ReadPos(unsigned& runId, int& ticks, char* map, int mapSize);	// by the block, below
GH_LS_BLOCK GhostingLiveSplit;	// the block, below

// The run package's LiveSplit splits (owner 2026-11-28: "лайвсплит время глав засунуть в .enc"): every split
// index change the worker saw since the run started (GhLsBlock_RunStart clears them), under s_Mutex. The worker
// only reads; the verification module copies them at the run's end (IGhVerifyHost::GetLiveSplitSplit).
static GhVerifyLsSplit s_aSplits[512];
static int s_nSplits = 0;

#ifdef WIN32
// LiveSplit opens this pipe by itself at start; nothing to set up.
static const char kGhLsPipeName[] = "\\\\.\\pipe\\LiveSplit";
#define GH_LS_LINK "pipe"
#define GH_LS_NAME(buffer) ((void)(buffer), kGhLsPipeName)
#else
// Outside Windows the link is LiveSplit's pipe as .NET serves it (the Unix socket CoreFxPipe_LiveSplit, opened by
// LiveSplit for Linux at start, no setup), else its TCP server (Control - Start TCP Server). gh_livesplit_pipe.h
// tries the pipe first and takes the port number, as text, for the name.
// The cvar changes on the game thread while the workers open the link: the number is kept interlocked and each
// call formats it into a buffer of its own.
static CInterlockedInt s_nLsPort( 16834 );
static void GhLsMirror_OnPort(IConVar* var, const char*, float) {
	s_nLsPort = clamp(((ConVar*)var)->GetInt(), 1, 65535);
}
static ConVar gh_timer_mirror_port("gh_timer_mirror_port", "16834", FCVAR_ARCHIVE, "LiveSplit Server TCP port.", GhLsMirror_OnPort);
#define GH_LS_LINK "pipe (CoreFxPipe_LiveSplit) or TCP port"
static const char* GhLsPortName(char* out, int size) { Q_snprintf(out, size, "%d", (int)s_nLsPort); return out; }
#define GH_LS_NAME(buffer) GhLsPortName(buffer, sizeof(buffer))
#endif

//-----------------------------------------------------------------------------
// One query on an open connection: send a LiveSplit command, read its line.
//
// The result tells "no reply came" (DEAD) apart from "a reply came and it was
// empty" (EMPTY). Only DEAD can leave a reply owed: one that misses the timeout
// usually still arrives, and on the same connection it would be read as the
// answer to the NEXT command, skewing every reply after it by one.
//-----------------------------------------------------------------------------
static bool GhLsQueryCmdOn(GhLsPipe& pipe, const char* cmd, char* out, int outSize, int timeoutMs) {
	return GhLsPipe_Query(pipe, cmd, out, outSize, timeoutMs) == GH_LSQ_OK;
}

// getsplitindex answers a bare integer ("-1" before the run starts).
static bool GhLsIsIndexReply(const char* s) {
	if (*s == '-' || *s == '+')
		++s;
	if (!*s)
		return false;
	for (; *s; ++s)
		if (*s < '0' || *s > '9')
			return false;
	return true;
}

// A getcurrenttime reply that is really somebody else's: a bare integer is a
// split index, a leading '+' is a delta. A clock reading always has ':' or a
// decimal point ("00:00:00" at zero has no fraction, so that alone proves
// nothing), and "-" is LiveSplit's "no time", which is not misaligned.
static bool GhLsIsMisalignedClock(const char* s) {
	return *s == '+' || GhLsIsIndexReply(s);
}

// The live mirror wants the running value: LiveSplit's GAME time, whatever timing method its window shows (owner
// 2026-11-29: every time read from LiveSplit is game time). The mid-run samples of the run package ask the same.
static bool GhLsQueryOn(GhLsPipe& pipe, char* out, int outSize, int timeoutMs) {
	return GhLsQueryCmdOn(pipe, "getcurrentgametime\r\n", out, outSize, timeoutMs);
}

// Whether LiveSplit's current timing method is game time, asked right after a split's time was read: the split's
// time (getlastsplittime) comes in that method and no command gives it in game time. Its current time in the
// method and in game time, one after the other: the same clock when they agree within two ticks (in Real Time they
// are apart by every load so far; before the first load the two are one value anyway). -1 = no answer.
static int GhLsGameTimeMethod(GhLsPipe& pipe, int timeoutMs) {
	char a[64], b[64];
	if (GhLsPipe_Query(pipe, "getcurrenttime\r\n", a, sizeof(a), timeoutMs) != GH_LSQ_OK
		|| GhLsPipe_Query(pipe, "getcurrentgametime\r\n", b, sizeof(b), timeoutMs) != GH_LSQ_OK)
		return -1;
	const float fa = GhLsMirror_ParseSeconds(a), fb = GhLsMirror_ParseSeconds(b);
	if (fa < 0.0f || fb < 0.0f)
		return -1;
	return fabs(fa - fb) <= 0.02f ? 1 : 0;
}

// A split index change (the worker, on the open, in-step connection): LiveSplit's name and time of the split just
// done, our run clock and map from the LiveSplit block, into s_aSplits. False when LiveSplit stopped answering
// (the caller resyncs); what was read is kept either way. nRunBefore: the block's run number read before the
// index was asked - an index of the run before GhLsBlock_RunStart is dropped, never stamped with the new run.
// The worker and the finish (GhLsMirror_QueryFinal) both append; the same index twice in a row is one split.
static void GhLsKeepSplit(GhVerifyLsSplit& e, unsigned nRunBefore);
static bool GhLsRecordSplit(GhLsPipe& pipe, int nIndex, unsigned nRunBefore, int timeoutMs) {
	GhVerifyLsSplit e;
	memset(&e, 0, sizeof(e));
	e.index = nIndex;
	e.lsSeconds = -1.0f;
	bool bOk = GhLsPipe_Query(pipe, "getprevioussplitname\r\n", e.name, sizeof(e.name), timeoutMs) != GH_LSQ_DEAD;
	if (bOk) {
		bOk = GhLsPipe_Query(pipe, "getlastsplittime\r\n", e.lsTime, sizeof(e.lsTime), timeoutMs) != GH_LSQ_DEAD;
		if (bOk && GhLsIsMisalignedClock(e.lsTime))
			bOk = false;		// owed to an earlier command: resync, keep no time
		if (!bOk)
			e.lsTime[0] = 0;
		e.lsSeconds = GhLsMirror_ParseSeconds(e.lsTime);
		if (bOk) {
			const int nMethod = GhLsGameTimeMethod(pipe, timeoutMs);
			e.gameTime = nMethod == 1 ? 1 : 0;
			bOk = nMethod != -1;
		}
	} else {
		e.name[0] = 0;
	}
	GhLsKeepSplit(e, nRunBefore);
	return bOk;
}

// One split into s_aSplits, with our run clock and map from the LiveSplit block (the worker's GhLsRecordSplit and
// the finish's GhLsMirror_QueryFinal).
static void GhLsKeepSplit(GhVerifyLsSplit& e, unsigned nRunBefore) {
	// The main thread may be writing the block: once more. Unread both times, the split has no run number, run
	// clock or map of ours: it is not kept (a row with run number 0 would be a row of no run).
	const bool bPos = GhLsBlock_ReadPos(e.runId, e.runTicks, e.map, sizeof(e.map))
		|| GhLsBlock_ReadPos(e.runId, e.runTicks, e.map, sizeof(e.map));
	AUTO_LOCK(s_Mutex);	// GhLsBlock_RunStart bumps runId before it clears under this lock
	const bool bStale = GhostingLiveSplit.runId != nRunBefore;
	const bool bTwice = s_nSplits > 0 && s_aSplits[s_nSplits - 1].index == e.index && s_aSplits[s_nSplits - 1].runId == e.runId;
	if (bPos && !bStale && !bTwice && s_nSplits < (int)ARRAYSIZE(s_aSplits))
		s_aSplits[s_nSplits++] = e;
	DevMsg(2, "gh_timer_mirror: split %d (%s)%s%s%s, %d kept\n", e.index, e.name, bStale ? " stale" : "", bTwice ? " twice" : "",
		bPos ? "" : " block unread", s_nSplits);
}
//-----------------------------------------------------------------------------
// Poller thread
//-----------------------------------------------------------------------------
static unsigned GhLsMirrorWorker(void* pParam) {
	s_nThreadAlive = 1;

	int intervalMs = clamp(gh_timer_mirror_interval.GetInt(), 5, 500);

	GhLsPipe pipe;
	GhLsPipe_Init(pipe);
	double dNextAttempt = 0.0;
	double dNextDelta = 0.0;
	bool bAnnounced = false;
	int nDeltaFails = 0;	// consecutive delta/gold rounds that ended in a resync
	int nPipeMisses = 0;	// failed opens in a row while attached (GhLsd_PipeMissed)

	while (s_bThreadRun) {
		// A start ask the link could not take within a second is dropped: LiveSplit started that late would lag
		// the run clock past the verifier's bound anyway; the idle hint below then tells the runner.
		const int nAsk = s_nStartAskMs;
		if (nAsk && (GhLsMs)(GhLsPipe_NowMs() - (GhLsMs)nAsk) > 1000 && s_nStartAskMs.AssignIf(nAsk, 0))
			DevMsg("gh_timer_mirror: no link to LiveSplit within 1 s of the run's start - its timer was not started.\n");
		// A reset ask too: one carried out later would reset a run started in the meantime.
		const int nResetAsk = s_nResetAskMs;
		if (nResetAsk && (GhLsMs)(GhLsPipe_NowMs() - (GhLsMs)nResetAsk) > 1000 && s_nResetAskMs.AssignIf(nResetAsk, 0))
			DevMsg("gh_timer_mirror: no link to LiveSplit within 1 s of gh_stop - its timer was not reset.\n");
		if (!GhLsPipe_IsOpen(pipe)) {
			if (Plat_FloatTime() < dNextAttempt && !s_nStartAskMs && !s_nResetAskMs) { ThreadSleep(50); continue; }
			bool bDenied = false;
			char szLink[8];
			if (!GhLsPipe_Open(pipe, GH_LS_NAME(szLink), 1000, &bDenied)) {
				dNextAttempt = Plat_FloatTime() + 2.0;
				s_nPipeDenied = bDenied ? 1 : 0;
				// Once per launch: attached, yet no pipe - a LiveSplit from before it had one.
				static bool s_bPipeHinted = false;
				if (GhLsd_PipeMissed(nPipeMisses, GhLsd_Attached(), bDenied) && !s_bPipeHinted) {
					s_bPipeHinted = true;
					Msg("%s", GhLsd_PipeHintText());
				}
				// Once per launch: the pipe is there but refuses the game - LiveSplit as administrator.
				static bool s_bDeniedHinted = false;
				if (bDenied && !s_bDeniedHinted) {
					s_bDeniedHinted = true;
					Msg("%s", GhLsd_PipeDeniedText());
				}
				if (s_nStartAskMs || s_nResetAskMs) ThreadSleep(50);	// an ask waits: tried again soon, not in a spin
				continue;
			}
			s_nPipeDenied = 0;
			nPipeMisses = 0;
			if (!bAnnounced) {
				Msg("gh_timer_mirror: connected to LiveSplit - gh_timer now shows LiveSplit time.\n");
				bAnnounced = true;
			}
		}

		// GhLsMirror_ResetLiveSplitTimer (gh_stop): reset only. A pending start ask resets too, so it goes first.
		const int nReset = s_nResetAskMs;
		if (nReset && !s_nStartAskMs && s_nResetAskMs.AssignIf(nReset, 0)) {
			if (!GhLsPipe_Send(pipe, "reset\r\n", 200)) {
				s_nResetAskMs.AssignIf(0, nReset);
				GhLsPipe_Close(pipe);
				continue;
			}
			DevMsg("gh_timer_mirror: LiveSplit's timer reset (gh_stop).\n");
		}

		// GhLsMirror_StartLiveSplitTimer: reset and start, as SourceSplit does at a new game. No replies come, so
		// the queries below stay in step; a half-written pair is asked again on the next link.
		const int nStart = s_nStartAskMs;
		if (nStart && s_nStartAskMs.AssignIf(nStart, 0)) {
			if (!GhLsPipe_Send(pipe, "reset\r\n", 200) || !GhLsPipe_Send(pipe, "starttimer\r\n", 200)) {
				s_nStartAskMs.AssignIf(0, nStart);
				GhLsPipe_Close(pipe);
				continue;
			}
			DevMsg("gh_timer_mirror: LiveSplit's timer reset and started, %u ms after the run's start.\n",
				(unsigned)(GhLsMs)(GhLsPipe_NowMs() - (GhLsMs)nStart));
		}

		// Replies are matched to commands purely by order. A command that got no
		// reply in time still has one coming, so the connection is dropped and
		// remade rather than read on: the late reply goes to a closed handle
		// instead of being taken as the answer to the next command - which used
		// to show the split index as the LIVE time, a clock as the delta, and
		// paint golds that never happened, until getcurrenttime itself failed.
		bool bResync = false;
		bool bDropState = false;	// a reply in the wrong shape: earlier ones may be wrong too

		char reply[64];
		// The run's number first, then its counts (gh_ls_loadticks.h), all before LiveSplit is asked: a run that
		// starts in between is seen by the number having moved, and a tick the game adds while LiveSplit answers
		// is on both sides of no sample.
		const long nLtRun = s_nLtRun, nLtPlayed = s_nLtPlayed, nLtLoads = s_nLtLoads, nLtSaveLoads = s_nLtSaveLoads,
			nLtInLoad = s_nLtInLoad;
		if (GhLsQueryOn(pipe, reply, sizeof(reply), 500)) {
			if (GhLsIsMisalignedClock(reply)) {
				bResync = true;
				bDropState = true;
			}
			float flSeconds = bResync ? -1.0f : GhLsMirror_ParseSeconds(reply);
			if (flSeconds >= 0.0f) {
				double dWall = Plat_FloatTime();
				{
					AUTO_LOCK(s_Mutex);
					s_bAdvancing = (flSeconds > s_flLastSeconds && s_flLastSeconds >= 0.0f);
					s_flLastSeconds = flSeconds;
					s_dLastSampleTime = dWall;
				}
				// Calibration log: every raw sample with its receive stamp.
				GhSyncLog_LsSample(dWall, flSeconds, reply);
			}

			// LiveSplit's game time (the reading just made) against the played ticks, ten times a second.
			static double s_dNextGameTime = 0.0;
			static long s_nLtRunSeen = -1;
			if (flSeconds >= 0.0f && Plat_FloatTime() >= s_dNextGameTime && GhostingLiveSplit.state == GH_LS_RUNNING && GhostingLiveSplit.tickInterval > 0.0) {
				const double dNow = Plat_FloatTime();
				s_dNextGameTime = dNow + 0.1;
				AUTO_LOCK(s_Mutex);
				if (nLtRun != s_nLtRunSeen) {
					s_LoadTicks.Reset((unsigned)nLtLoads, (unsigned)nLtSaveLoads, dNow, 1.0 / GhostingLiveSplit.tickInterval);
					s_nLtRunSeen = nLtRun;
				}
				if (nLtRun == s_nLtRun)
					s_LoadTicks.Sample(flSeconds / GhostingLiveSplit.tickInterval, (int)nLtPlayed, (unsigned)nLtLoads, (unsigned)nLtSaveLoads,
						nLtInLoad == 0, dNow, gpGlobals->framecount);	// the host's frame count, only read
			}

			// The split delta only changes when a split happens, so it is polled
			// far more slowly than the clock - at gh_timer_mirror_interval (10ms
			// by default) this would be a hundred extra round trips a second for
			// a number that moves a few times per run.
			if (!bResync && Plat_FloatTime() >= dNextDelta) {
				dNextDelta = Plat_FloatTime() + 0.5;
				char deltaReply[64];
				if (GhLsPipe_Query(pipe, "getdelta\r\n", deltaReply, sizeof(deltaReply), 500) == GH_LSQ_DEAD) {
					bResync = true;
				} else {
					AUTO_LOCK(s_Mutex);
					// An empty or dash reply means there is no comparison to
					// measure against; store it as empty so the HUD draws nothing.
					if (deltaReply[0] && Q_strcmp(deltaReply, "-") != 0)
						Q_strncpy(s_szDelta, deltaReply, sizeof(s_szDelta));
					else
						s_szDelta[0] = 0;
				}

				// --- Gold split -----------------------------------------------
				//
				// LiveSplit's server has no command for this. Its whole query
				// vocabulary is getdelta, getlastsplittime,
				// getcomparisonsplittime, getcurrent*time, getfinaltime,
				// getpredictedtime, getbestpossibletime, getsplitindex,
				// getcurrentsplitname, getprevioussplitname and
				// getcurrenttimerphase - nothing reports a best segment.
				//
				// But getdelta takes a comparison, and "Best Segments" is one
				// LiveSplit always has. That delta is
				//
				//     your cumulative time - sum of best cumulative time
				//
				// so its CHANGE across one split is exactly
				//
				//     your segment - the best you have ever run that segment
				//
				// which is the definition of a gold. The value itself says
				// nothing; the step it takes when the split index moves says
				// everything, and that step is what is measured here.
				char goldReply[64];
				char idxReply[64];
				int rcGold = GH_LSQ_DEAD, rcIdx = GH_LSQ_DEAD;
				const unsigned nRunBefore = GhostingLiveSplit.runId;	// before the index is asked (GhLsRecordSplit)
				if (!bResync) {
					rcGold = GhLsPipe_Query(pipe, "getdelta Best Segments\r\n", goldReply, sizeof(goldReply), 500);
					if (rcGold != GH_LSQ_DEAD)
						rcIdx = GhLsPipe_Query(pipe, "getsplitindex\r\n", idxReply, sizeof(idxReply), 500);
					if (rcGold == GH_LSQ_DEAD || rcIdx == GH_LSQ_DEAD) {
						bResync = true;
					} else if (!GhLsIsIndexReply(idxReply)) {
						// getsplitindex always answers a number. Anything else was
						// owed to an earlier command - and so may the replies before it.
						bResync = true;
						bDropState = true;
					}
				}

				// The index is read whatever the gold reply was: an empty "getdelta Best Segments" (a segment with
				// no best time yet) used to skip the split record too, and the run package lost those splits.
				if (!bResync) {

					const int nIndex = atoi(idxReply);
					const bool bHaveGold = rcGold == GH_LSQ_OK && (goldReply[0] && Q_strcmp(goldReply, "-") != 0);
					const float flGold = bHaveGold ? GhLsMirror_ParseSignedSeconds(goldReply) : 0.0f;

					bool bSplitRow = false;
					{
					AUTO_LOCK(s_Mutex);
					// A change from a known index is a split, an undo or a reset; LiveSplit's timer starting is no row.
					static unsigned s_nLastSplitRun = 0;	// our run number when the index last changed
					bSplitRow = GhLsSplitRow(s_nLastSplitIndex, nIndex, s_nLastSplitRun, nRunBefore);
					if (nIndex != s_nLastSplitIndex) {
						s_nLastSplitRun = nRunBefore;
						// A split just happened. Going backwards is an undo or a
						// reset, and neither of those is a gold.
						s_bLastSplitGold = (nIndex > s_nLastSplitIndex) && bHaveGold &&
										   s_bHaveGoldBase && (flGold < s_flGoldBase - 0.0005f);
						s_nLastSplitIndex = nIndex;
					}
					s_flGoldBase = flGold;
					s_bHaveGoldBase = bHaveGold;
					}
					if (bSplitRow && !GhLsRecordSplit(pipe, nIndex, nRunBefore, 500))
						bResync = true;
				}

				// Once a run: attached and answering, our run past 5 s, yet LiveSplit's timer stands (the HUD
				// then shows our clock without a word). The phase is asked only while that is in question:
				// never while LiveSplit's clock moves (s_bAdvancing, written only by this worker).
				static unsigned s_nIdleHintedRun = 0;
				unsigned nRun = 0;
				bool bRunning = false;
				double dRunSeconds = 0.0;
				if (!bResync && !s_bAdvancing && GhLsd_Attached() && GhLsBlock_ReadRun(nRun, bRunning, dRunSeconds)
					&& GhLsd_IdleAsk(s_nIdleHintedRun, nRun, bRunning, dRunSeconds)) {
					char phase[32] = "";
					if (flSeconds != 0.0f && GhLsPipe_Query(pipe, "getcurrenttimerphase\r\n", phase, sizeof(phase), 500) == GH_LSQ_DEAD) {
						bResync = true;
					} else if (GhLsd_LiveSplitIdle(flSeconds, phase)) {
						s_nIdleHintedRun = nRun;
						Msg("%s", GhLsd_TimerIdleText());
					}
				}

				// A LiveSplit that never answers one of these would otherwise cost
				// a reconnect every half second, so after three failed rounds in a
				// row the delta and gold are only retried every 30 s. The clock is
				// unaffected. Any clean round resets it.
				if (bResync) {
					if (++nDeltaFails >= 3)
						dNextDelta = Plat_FloatTime() + 30.0;
				} else {
					nDeltaFails = 0;
				}
			}
		} else {
			GhLsPipe_Close(pipe);
			dNextAttempt = Plat_FloatTime() + 2.0;
			bAnnounced = false;	// re-announce when the link comes back
			{
				// Invalidate immediately so the HUD falls back to the local
				// timer rather than freezing on the last LiveSplit value.
				AUTO_LOCK(s_Mutex);
				s_flLastSeconds = -1.0f;
				s_szDelta[0] = 0;	// a stale delta is worse than none
				// The gold state goes with it. Reconnecting to a different run
				// with a remembered gold base could paint a gold that never
				// happened. The split index is kept: a split made while the link
				// was down is then a row on the first round back (GhLsSplitRow
				// still makes none for a new run's start), where -9999 lost it.
				s_bLastSplitGold = false;
				s_bHaveGoldBase = false;
			}
			continue;
		}

		if (bResync) {
			GhLsPipe_Close(pipe);
			// Quick, and the clock is NOT invalidated: the last sample was read in
			// step and GhLsMirror_GetSeconds keeps it good for a second anyway.
			dNextAttempt = Plat_FloatTime() + 0.25;
			if (bDropState) {
				// The lost link's reset, the split index too: what was read this
				// round, and maybe in the rounds before, may have been some other
				// command's answer.
				AUTO_LOCK(s_Mutex);
				s_szDelta[0] = 0;
				s_bLastSplitGold = false;
				s_bHaveGoldBase = false;
				s_nLastSplitIndex = -9999;
			}
			continue;
		}

		ThreadSleep(intervalMs);
	}

	GhLsPipe_Close(pipe);
	s_nThreadAlive = 0;
	return 0;
}

static void GhLsMirrorStart() {
	// Raise the flag BEFORE the liveness test.
	//
	// The old order returned early while a worker was still winding down from
	// a previous stop, leaving s_bThreadRun at 0 - so toggling the mirror off
	// and straight back on, or gh_timer_mirror_refresh, could end with no
	// worker and no way to notice.
	s_bThreadRun = 1;
	if (s_LsMirrorThread) {
#ifdef WIN32
		if (!ThreadJoin(s_LsMirrorThread, 0)) return;
#else
		// tier0's ThreadJoin there ignores the 0 ms and waits for the thread: a second start (config.cfg's
		// gh_timer_mirror 1, then PostInit) hung the game. The worker's own flag says whether it lives.
		if (s_nThreadAlive) return;
		ThreadJoin(s_LsMirrorThread);
#endif
		ReleaseThreadHandle(s_LsMirrorThread);
	}
#ifndef WIN32
	s_nThreadAlive = 1;	// before the worker itself says so: the next start must already see it
#endif
	s_LsMirrorThread = CreateSimpleThread(GhLsMirrorWorker, NULL);
	if (!s_LsMirrorThread) {
		s_bThreadRun = 0;
#ifndef WIN32
		s_nThreadAlive = 0;
#endif
	}
}

static void GhLsMirrorStop() {
	s_bThreadRun = 0;
	GhJoinWorker(s_LsMirrorThread);

	AUTO_LOCK(s_Mutex);
	s_flLastSeconds = -1.0f;
}

//-----------------------------------------------------------------------------
// Public API
//-----------------------------------------------------------------------------
bool GhLsMirror_IsEnabled() {
	return gh_timer_mirror.GetBool();
}

bool GhLsMirror_PipeDenied() {
	return s_nPipeDenied != 0;
}

void GhLsMirror_StartLiveSplitTimer() {
	const int ms = (int)GhLsPipe_NowMs();
	s_nResetAskMs = 0;	// the start resets as well
	s_nStartAskMs = ms ? ms : 1;
}

void GhLsMirror_ResetLiveSplitTimer() {
	const int ms = (int)GhLsPipe_NowMs();
	s_nResetAskMs = ms ? ms : 1;
}

// offset (optional): LiveSplit's game time minus the played ticks at the worker's last sample, in ticks.
bool GhLsMirror_LoadTicks(GhVerifyLsLoadTicks* out, double* offset) {
	memset(out, 0, sizeof(*out));
	GhLsLoadTicks::State s;
	{
		AUTO_LOCK(s_Mutex);
		s = s_LoadTicks;
	}
	const bool bSampled = s.n > 0 || s.havePrev;	// the worker saw LiveSplit's game time in this run
	if (offset)
		*offset = s.haveLs ? s.lsLast - s.lsPlayed : 0.0;
	s.Close();		// the run's last stretch of play
	out->loads = s.loadsSeen;
	out->measured = s.measured;
	out->mean = (float)s.Mean();
	out->spread = (float)s.Spread();
	out->ticksPerFrame = (float)s.TicksPerFrame();
	out->dropped = s.dropped;
	out->listed = Min(s.listed, (int)ARRAYSIZE(out->list));
	for (int i = 0; i < out->listed; ++i)
		out->list[i] = s.list[i];
	double centre = 0.0;
	out->verdict = GhLsLoadTicks::Verdict(out->list, out->listed, &centre);
	out->centre = (float)centre;
	return bSampled;
}

CON_COMMAND_F(gh_livesplit_loadticks, "Print what LiveSplit's game time has gained per finished load of this run, as measured (expected: about 1).", FCVAR_DONTRECORD) {
	GhVerifyLsLoadTicks t;
	double offset = 0.0;
	const bool bSampled = GhLsMirror_LoadTicks(&t, &offset);
	Msg("gh_livesplit_loadticks: %s, LiveSplit - played %.1f, loads %d, measured %d (single save loads), ticks a load %.2f "
		"(mean %.2f, spread %.2f), ticks a frame %.2f, dropped %d, verdict %s\n",
		bSampled ? "sampled" : "no samples", offset, t.loads, t.measured, t.centre, t.mean, t.spread, t.ticksPerFrame, t.dropped,
		t.verdict == 1 ? "1 tick a load" : t.verdict == 0 ? "NOT 1 tick a load" : "none");
}

int GhLsMirror_SplitCount() {
	AUTO_LOCK(s_Mutex);
	return s_nSplits;
}

bool GhLsMirror_GetSplit(int index, GhVerifyLsSplit* out) {
	AUTO_LOCK(s_Mutex);
	if (!out || index < 0 || index >= s_nSplits)
		return false;
	*out = s_aSplits[index];
	return true;
}

static void GhLsMirror_ClearSplits() {
	AUTO_LOCK(s_Mutex);
	s_nSplits = 0;
}
bool GhLsMirror_GetDelta(char* pszOut, int nOutSize) {
	if (!pszOut || nOutSize <= 0)
		return false;
	pszOut[0] = 0;
	if (!GhLsMirror_On())
		return false;

	AUTO_LOCK(s_Mutex);
	if (!s_szDelta[0])
		return false;
	Q_strncpy(pszOut, s_szDelta, nOutSize);
	return true;
}

bool GhLsMirror_LastSplitWasGold() {
	if (!GhLsMirror_On())
		return false;
	AUTO_LOCK(s_Mutex);
	return s_bLastSplitGold;
}

bool GhLsMirror_GetSeconds(float& flOutSeconds) {
	if (!GhLsMirror_On())
		return false;
	AUTO_LOCK(s_Mutex);
	if (s_flLastSeconds < 0.0f)
		return false;
	double dAge = Plat_FloatTime() - s_dLastSampleTime;
	// Stale sample (connection wedged mid-poll) - fall back to the local timer.
	if (dAge > 1.0)
		return false;
	flOutSeconds = s_flLastSeconds;
	// Display extrapolation: the sample is up to one poll period old, which
	// showed up as the HUD lagging LiveSplit by ~10-30ms. While LiveSplit's
	// clock is running it advances at wall rate, so adding the sample's age
	// lands the display on the value LiveSplit shows RIGHT NOW; every fresh
	// sample re-anchors it (any error is bounded by one poll of drift). While
	// frozen (load screen / run over) the raw value is shown as-is.
	if (s_bAdvancing)
		flOutSeconds += (float)dAge;
	return true;
}

int GhLsMirror_QueryFinal(char* szOutText, int nOutSize, float* pflOutSeconds) {
	if (szOutText && nOutSize > 0)
		szOutText[0] = 0;
	if (pflOutSeconds)
		*pflOutSeconds = -1.0f;

	// Independent of gh_timer_mirror: always try to grab the official reading. On the game thread, so the
	// whole of it - open, the wait for LiveSplit to end, every query - fits in 450 ms (GhLsPipe_ReadFinal).
	//
	// The final time is LiveSplit's only once its timer has ENDED. While it has not, getfinaltime answers the
	// comparison's final time - the runner's personal best - and that was recorded as this run's final time
	// (and the final split was dropped as an index seen twice). SourceSplit makes LiveSplit's last split a
	// moment AFTER the finish frame (it reads the block's "finished" from outside), so the phase is asked
	// again for up to 150 ms. Not ended by then (the splits go on past our finish, as in a chapter run with
	// the whole game's splits): LiveSplit's current time, returned as that and not as a final time.
	const unsigned nRunBefore = GhostingLiveSplit.runId;
	GhLsFinal f;
	char szLink[8];
	GhLsPipe_ReadFinal(GH_LS_NAME(szLink), 450, 150, f);
	// The final split itself, when the worker's poll has not seen it yet (it would be missing from the run
	// package: the module takes the list right after this).
	if (f.ended && f.hasSplit) {
		GhVerifyLsSplit e;
		memset(&e, 0, sizeof(e));
		e.index = f.splitIndex;
		Q_strncpy(e.name, f.splitName, sizeof(e.name));
		Q_strncpy(e.lsTime, f.splitTime, sizeof(e.lsTime));
		e.lsSeconds = GhLsMirror_ParseSeconds(e.lsTime);
		e.gameTime = 1;		// the ended timer's game time is its last split's
		GhLsKeepSplit(e, nRunBefore);
	}
	DevMsg(2, "gh_timer_mirror: at the finish LiveSplit %s, time \"%s\"%s\n", !f.opened ? "has no pipe" : f.ended ? "has ended"
		: "has not ended in 150 ms", f.time, f.ended && !f.hasSplit ? ", the last split not read" : "");
	const float flSeconds = GhLsMirror_ParseSeconds(f.time);	// LiveSplit's game time (GhLsPipe_ReadFinal)
	if (flSeconds < 0.0f)
		return 0;
	if (szOutText)
		Q_strncpy(szOutText, f.time, nOutSize);
	if (pflOutSeconds)
		*pflOutSeconds = flSeconds;
	return f.ended ? 2 : 1;
}

//-----------------------------------------------------------------------------
// One-shot "getcurrenttime", for sampling LiveSplit while the run is going.
//
// QueryFinal above asks for the frozen final time and is called once, at the
// end. That single number is exactly what a fake server on this pipe can
// invent for free. This is the counter to it: taken repeatedly during the run
// and stored beside the mod's own clock, so what gets checked afterwards is not
// the number but the RATE - does LiveSplit's clock advance the way ours does.
//
// A listener that answers one plausible final time has no intermediate story,
// and inventing one means actually tracking the run, which means reading the
// game's memory - which is the thing the integrity scanner exists to catch.
//
// Independent of gh_timer_mirror for the same reason QueryFinal is: the mirror
// is a display setting and says nothing about whether LiveSplit is there.
// Nothing is inferred from silence - a run with no answers simply has no
// samples, which is the normal case for someone not running LiveSplit at all.
//-----------------------------------------------------------------------------
static bool GhLsQueryCurrentOn(float* pflOutSeconds) {
	if (pflOutSeconds)
		*pflOutSeconds = -1.0f;

	bool bOk = false;
	// Short timeouts: LiveSplit is on this machine and answers in microseconds
	// when it answers at all.
	GhLsPipe pipe;
	GhLsPipe_Init(pipe);
	char szLink[8];
	if (GhLsPipe_Open(pipe, GH_LS_NAME(szLink), 60)) {
		char reply[64];
		if (GhLsQueryOn(pipe, reply, sizeof(reply), 60)) {
			float flSeconds = GhLsMirror_ParseSeconds(reply);
			if (flSeconds >= 0.0f) {
				if (pflOutSeconds)
					*pflOutSeconds = flSeconds;
				bOk = true;
			}
		}
		GhLsPipe_Close(pipe);
	}
	return bOk;
}

// The sample is taken on a short-lived worker, never on the game thread: a
// LiveSplit that hangs would otherwise stall every map change - which is also
// every save load - by the timeouts above.
static ThreadHandle_t s_LsSampleThread = NULL;
static CInterlockedInt s_nLsSampleState;	// 0 idle, 1 running, 2 finished
static float s_flLsSampleValue = -1.0f;		// written by the worker before state 2
static double s_dLsSampleLatency = 0.0;

static unsigned GhLsSampleWorker(void*) {
	const double start = Plat_FloatTime();
	float value = -1.0f;
	GhLsQueryCurrentOn(&value);
	s_flLsSampleValue = value;
	s_dLsSampleLatency = Plat_FloatTime() - start;
	s_nLsSampleState = 2;
	return 0;
}

bool GhLsMirror_StartCurrentQuery() {
	if (s_LsSampleThread) {
		if (s_nLsSampleState != 2)
			return false;	// the previous one is still out
		GhJoinWorker(s_LsSampleThread);	// finished, never collected
	}
	s_flLsSampleValue = -1.0f;
	s_dLsSampleLatency = 0.0;
	s_nLsSampleState = 1;
	s_LsSampleThread = CreateSimpleThread(GhLsSampleWorker, NULL);
	if (!s_LsSampleThread) {
		s_nLsSampleState = 0;
		return false;
	}
	return true;
}

bool GhLsMirror_FinishCurrentQuery(float* pflOutSeconds, double* pdLatency) {
	if (!s_LsSampleThread || s_nLsSampleState != 2)
		return false;
	GhJoinWorker(s_LsSampleThread);
	s_nLsSampleState = 0;
	if (pflOutSeconds) *pflOutSeconds = s_flLsSampleValue;
	if (pdLatency) *pdLatency = s_dLsSampleLatency;
	return true;
}

void GhLsMirror_JoinCurrentQuery() {
	GhJoinWorker(s_LsSampleThread);	// at most the 60 ms timeouts
	s_nLsSampleState = 0;
}

static void GhLsMirror_OnToggle(IConVar* var, const char* pOldValue, float flOldValue) {
	if (gh_timer_mirror.GetBool()) {
		GhLsMirrorStart();
		Msg("gh_timer_mirror: enabled - gh_timer shows LiveSplit's time while LiveSplit runs.\n");
	} else {
		GhLsMirrorStop();
	}
}

// gh_timer_mirror_refresh - force a reconnect and report what the link is
// actually doing.
//
// The poller already retries every 2s and PostInit already starts it at launch,
// so a stuck link is almost never the mod's side - it is LiveSplit not running,
// or one too old to open its pipe. There was no way to see that from in-game,
// only a missing caption, so this prints the state instead of leaving you guessing.
static void GhLsMirror_Refresh_f(void)
{
	char szLink[8];
	Msg("gh_timer_mirror: %s, " GH_LS_LINK " %s, poll %d ms\n",
		gh_timer_mirror.GetBool() ? "on" : GhLsMirror_On() ? "on (LiveSplit is attached)" : "OFF",
		GH_LS_NAME(szLink),
		gh_timer_mirror_interval.GetInt());

	if (!GhLsMirror_On()) {
		Msg("  Mirroring is off - set gh_timer_mirror 1 first.\n");
		return;
	}

	{
		AUTO_LOCK(s_Mutex);
		if (s_flLastSeconds >= 0.0f) {
			double dAge = Plat_FloatTime() - s_dLastSampleTime;
			Msg("  Last reading: %.3f s, %.0f ms ago.\n", s_flLastSeconds, dAge * 1000.0);
		} else {
			Msg("  No reading yet - nothing is answering on that pipe.\n");
		}
	}

	Msg("  Reconnecting...\n");
	GhLsMirrorStop();
	GhLsMirrorStart();

	if (GhLsMirror_PipeDenied())
		Msg("%s", GhLsd_PipeDeniedText());
	else
		Msg("  If it stays silent, start LiveSplit - a current version answers on that pipe by itself;\n"
			"  an older one has no pipe: update it.\n");
}
static ConCommand gh_timer_mirror_refresh("gh_timer_mirror_refresh", GhLsMirror_Refresh_f,
	"Reconnect to LiveSplit and print the current mirror state.");

// Start the thread when config.cfg enabled the archived cvar before the DLL
// loaded, or once LiveSplit attaches (it then runs on: a detach only stops the
// display, and a try at a missing pipe every 2 s costs nothing); never let the thread
// outlive the DLL.
class CGhLsMirrorSystem : public CAutoGameSystemPerFrame {
public:
	CGhLsMirrorSystem() : CAutoGameSystemPerFrame("GhLsMirrorSystem") {}
	virtual void PostInit() {
		if (gh_timer_mirror.GetBool())
			GhLsMirrorStart();
	}
	virtual void FrameUpdatePreEntityThink() {
		if (!s_bThreadRun && GhLsd_Attached())
			GhLsMirrorStart();
	}
	virtual void Shutdown() { GhLsMirrorStop(); GhLsMirror_JoinCurrentQuery(); }
};
static CGhLsMirrorSystem s_GhLsMirrorSystem;


// ---------------------------------------------------------------------------
// The LiveSplit block (gh_livesplit_block.h). Its magic stays empty (owner 2026-11-29: SourceSplit only,
// no ASL): the HLSR ASL script found the block by "GHOSTING-LS-v1" and now finds nothing. The mirror
// and the lab reach the block by its exported name. Writers: main thread only (BlaTimer, triggers.cpp,
// GhFinishRun).
GH_LS_BLOCK_HERE GhostingLiveSplit = { { 0 } };

static char s_szLsVisited[256][64];	// maps of this run, for "a changelevel to a map not yet seen"
static int s_nLsVisited = 0;

static void GhLsWriteBegin() { GhostingLiveSplit.seq = GhostingLiveSplit.seq + 1; }	// odd: writing
static void GhLsWriteEnd() { GhostingLiveSplit.seq = GhostingLiveSplit.seq + 1; }	// even: stable

// The run as the block holds it, for the mirror worker: a seqlock read, false while the main thread writes.
static bool GhLsBlock_ReadRun(unsigned& runId, bool& running, double& seconds) {
	const uint32_t seq = GhostingLiveSplit.seq;
	if (seq & 1)
		return false;
	runId = GhostingLiveSplit.runId;
	running = GhostingLiveSplit.state == GH_LS_RUNNING;
	seconds = GhostingLiveSplit.timeSeconds;
	return GhostingLiveSplit.seq == seq;
}

// The block's run number, ticks and map, for the worker's split record: a seqlock read, false while the main thread writes.
static bool GhLsBlock_ReadPos(unsigned& runId, int& ticks, char* map, int mapSize) {
	const uint32_t seq = GhostingLiveSplit.seq;
	if (seq & 1)
		return false;
	runId = GhostingLiveSplit.runId;
	ticks = GhostingLiveSplit.ticks;
	int i = 0;
	for (; i < mapSize - 1 && i < 63 && GhostingLiveSplit.map[i]; ++i)
		map[i] = GhostingLiveSplit.map[i];
	map[i] = 0;
	return GhostingLiveSplit.seq == seq;
}
static void GhLsSetMap(const char* map) {
	int i = 0;
	for (; map && map[i] && i < 63; ++i) GhostingLiveSplit.map[i] = map[i];
	for (; i < 64; ++i) GhostingLiveSplit.map[i] = 0;
}

static bool GhLsVisit(const char* map) {	// true when the map was new for this run
	if (!map || !map[0]) return false;
	for (int i = 0; i < s_nLsVisited; ++i)
		if (!Q_stricmp(s_szLsVisited[i], map)) return false;
	if (s_nLsVisited < (int)ARRAYSIZE(s_szLsVisited))
		Q_strncpy(s_szLsVisited[s_nLsVisited++], map, sizeof(s_szLsVisited[0]));
	return true;
}

static void GhLsSetTime(int ticks, float interval) {
	GhostingLiveSplit.ticks = ticks;
	GhostingLiveSplit.tickInterval = interval;
	GhostingLiveSplit.timeSeconds = (double)GhRunTimeMs(ticks, interval) / 1000.0;	// exactly the HUD's ms
}

void GhLsBlock_RunStart(const char* map, float interval) {
	s_nLsVisited = 0;
	GhLsVisit(map);
	GhLsWriteBegin();
	GhostingLiveSplit.runId = GhostingLiveSplit.runId + 1;
	ThreadInterlockedExchange(&s_nLtPlayed, 0);	// the measured load ticks are this run's (the worker resets on s_nLtRun)
	ThreadInterlockedExchange(&s_nLtLoads, 0);
	ThreadInterlockedExchange(&s_nLtSaveLoads, 0);
	ThreadInterlockedIncrement(&s_nLtRun);
	GhostingLiveSplit.splitIndex = 0;
	GhLsSetTime(0, interval);
	GhLsSetMap(map);
	GhostingLiveSplit.state = GH_LS_RUNNING;
	GhLsWriteEnd();
	// The run package's splits are this run's. After the new run number: a split the worker read before it
	// is either appended before this clear or dropped as stale (GhLsRecordSplit, same lock).
	GhLsMirror_ClearSplits();
}

void GhLsBlock_Tick(int ticks, float interval, const char* map) {
	if (GhostingLiveSplit.state != GH_LS_RUNNING) return;
	GhLsVisit(map);	// a save load onto a new map is no split, but it is seen
	GhLsWriteBegin();
	GhLsSetTime(ticks, interval);
	GhLsSetMap(map);
	GhLsWriteEnd();
}

void GhLsBlock_ChangeLevel(const char* destination) {
	if (GhostingLiveSplit.state != GH_LS_RUNNING || !GhLsVisit(destination)) return;	// backtracks are no split
	GhLsWriteBegin();
	GhostingLiveSplit.splitIndex = GhostingLiveSplit.splitIndex + 1;
	GhLsWriteEnd();
}

void GhLsBlock_Finish(int ticks, float interval) {
	if (GhostingLiveSplit.state != GH_LS_RUNNING) return;
	GhLsWriteBegin();	// the final time first...
	GhLsSetTime(ticks, interval);
	GhLsWriteEnd();
	GhLsWriteBegin();	// ...then "finished"
	GhostingLiveSplit.state = GH_LS_FINISHED;
	GhLsWriteEnd();
}

void GhLsBlock_Stop() {
	if (GhostingLiveSplit.state != GH_LS_RUNNING) return;
	GhLsWriteBegin();
	GhostingLiveSplit.state = GH_LS_NONE;
	GhLsWriteEnd();
}