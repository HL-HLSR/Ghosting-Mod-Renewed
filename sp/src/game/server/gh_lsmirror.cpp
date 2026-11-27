//=============================================================================
// gh_timer_mirror - gh_timer displays LiveSplit's time. See gh_lsmirror.h.
//
// One background thread owns the polling socket and stores the latest parsed
// sample under a mutex; the server frame only reads that snapshot. The thread
// never touches engine interfaces.
//=============================================================================
#include "cbase.h"
#include "gh_lsmirror.h"
#include "gh_livesplit_block.h"
#include "gh_time_format.h"
#include "gh_synclog.h"
#include "gh_input_validation.h"	// GhInput::SaneNumber
#include "gh_livesplit_detect.h"	// GhLsd_Attached: the mirror is on by itself while LiveSplit is attached
#include "tier0/threadtools.h"

#pragma warning(push)
#pragma warning(disable: 4005)
#ifdef WIN32
#include <winsock2.h>	// must precede windows.h
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
#endif
#pragma warning(pop)
#include "gh_thread_shutdown.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static void GhLsMirror_OnToggle(IConVar* var, const char* pOldValue, float flOldValue);

static ConVar gh_timer_mirror("gh_timer_mirror", "0", FCVAR_ARCHIVE,
	"Show LiveSplit's time on gh_timer (needs the LiveSplit Server component started). Falls back to the local timer when LiveSplit is absent.",
	GhLsMirror_OnToggle);
static ConVar gh_timer_mirror_port("gh_timer_mirror_port", "16834", FCVAR_ARCHIVE,
	"LiveSplit Server TCP port.");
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

#ifdef WIN32

//-----------------------------------------------------------------------------
// Shared snapshot
//-----------------------------------------------------------------------------
static CThreadMutex s_Mutex;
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

//-----------------------------------------------------------------------------
// One query on an existing socket: send a LiveSplit Server command, read a line.
//
// The result tells "no reply came" (DEAD) apart from "a reply came and it was
// empty" (EMPTY). Only DEAD can leave a reply owed: one that misses the timeout
// usually still arrives, and on the same socket it would be read as the answer
// to the NEXT command, skewing every reply after it by one.
//-----------------------------------------------------------------------------
enum { GH_LSQ_OK = 0, GH_LSQ_EMPTY = 1, GH_LSQ_DEAD = 2 };

static int GhLsQueryCmdRc(SOCKET sock, const char* cmd, char* out, int outSize, int timeoutMs) {
	if (outSize > 0)
		out[0] = 0;
	if (send(sock, cmd, Q_strlen(cmd), 0) <= 0)
		return GH_LSQ_DEAD;
	fd_set rfds; FD_ZERO(&rfds); FD_SET(sock, &rfds);
	timeval tv; tv.tv_sec = timeoutMs / 1000; tv.tv_usec = (timeoutMs % 1000) * 1000;
	if (select(0, &rfds, NULL, NULL, &tv) != 1)
		return GH_LSQ_DEAD;
	char buf[128];
	int n = recv(sock, buf, sizeof(buf) - 1, 0);
	if (n <= 0)
		return GH_LSQ_DEAD;
	buf[n] = 0;
	for (char* p = buf; *p; ++p)
		if (*p == '\r' || *p == '\n') { *p = 0; break; }
	Q_strncpy(out, buf, outSize);
	return out[0] ? GH_LSQ_OK : GH_LSQ_EMPTY;
}

static bool GhLsQueryCmdOn(SOCKET sock, const char* cmd, char* out, int outSize, int timeoutMs) {
	return GhLsQueryCmdRc(sock, cmd, out, outSize, timeoutMs) == GH_LSQ_OK;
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

// The live mirror wants the running value.
static bool GhLsQueryOn(SOCKET sock, char* out, int outSize, int timeoutMs) {
	return GhLsQueryCmdOn(sock, "getcurrenttime\r\n", out, outSize, timeoutMs);
}

// Connect with a bounded timeout; INVALID_SOCKET on failure.
static SOCKET GhLsConnect(int port, int timeoutMs) {
	SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock == INVALID_SOCKET)
		return INVALID_SOCKET;
	// No SYN retransmissions (SIO_TCP_INITIAL_RTO, Windows 8+; the v120_xp SDK
	// lacks the names). Windows answers a reset from a closed port by trying
	// the SYN again, so "LiveSplit Server is not running" only surfaced after
	// the whole timeout: 150 ms at every run end and reset, 60 ms per load for
	// the samples. Without retries the refusal arrives at once. Best effort.
	{
		struct { unsigned short rtt; unsigned char maxSynRetransmissions; } rto = { 0xFFFF, 0xFE };	// default RTT, none
		DWORD ignored = 0;
		WSAIoctl(sock, _WSAIOW(IOC_VENDOR, 17), &rto, sizeof(rto), NULL, 0, &ignored, NULL, NULL);
	}
	u_long nb = 1;
	ioctlsocket(sock, FIONBIO, &nb);
	sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = inet_addr("127.0.0.1");
	addr.sin_port = htons((u_short)port);
	connect(sock, (sockaddr*)&addr, sizeof(addr));

	// Watch the exception set as well as the write set.
	//
	// On Windows a non-blocking connect reports success by making the socket
	// writable and failure by making it EXCEPTIONAL. Passing NULL for exceptfds
	// therefore meant a refused connection woke nothing and select sat out the
	// whole timeout. (Watching it is necessary but was not enough: the reset
	// is only reported once the SYN retries are spent - see the ioctl above.)
	fd_set wfds; FD_ZERO(&wfds); FD_SET(sock, &wfds);
	fd_set efds; FD_ZERO(&efds); FD_SET(sock, &efds);
	timeval tv; tv.tv_sec = timeoutMs / 1000; tv.tv_usec = (timeoutMs % 1000) * 1000;
	if (select(0, NULL, &wfds, &efds, &tv) != 1 || !FD_ISSET(sock, &wfds)) {
		closesocket(sock);
		return INVALID_SOCKET;
	}
	nb = 0;
	ioctlsocket(sock, FIONBIO, &nb);	// tiny sends/recvs - blocking is simplest
	return sock;
}

//-----------------------------------------------------------------------------
// Poller thread
//-----------------------------------------------------------------------------
static unsigned GhLsMirrorWorker(void* pParam) {
	s_nThreadAlive = 1;

	int port = gh_timer_mirror_port.GetInt();
	int intervalMs = clamp(gh_timer_mirror_interval.GetInt(), 5, 500);

	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
		s_nThreadAlive = 0;
		return 0;
	}

	SOCKET sock = INVALID_SOCKET;
	double dNextAttempt = 0.0;
	double dNextDelta = 0.0;
	bool bAnnounced = false;
	int nDeltaFails = 0;	// consecutive delta/gold rounds that ended in a resync

	while (s_bThreadRun) {
		if (sock == INVALID_SOCKET) {
			if (Plat_FloatTime() < dNextAttempt) { ThreadSleep(50); continue; }
			sock = GhLsConnect(port, 1000);
			if (sock == INVALID_SOCKET) {
				dNextAttempt = Plat_FloatTime() + 2.0;
				// Once per launch: the mirror only shows LiveSplit's time through its server.
				static bool s_bServerHinted = false;
				if (!s_bServerHinted && GhLsd_Attached()) {
					s_bServerHinted = true;
					Msg(GhLsd_ServerHintFormat(), port, port);
				}
				continue;
			}
			if (!bAnnounced) {
				Msg("gh_timer_mirror: connected to LiveSplit Server - gh_timer now shows LiveSplit time.\n");
				bAnnounced = true;
			}
		}

		// Replies are matched to commands purely by order. A command that got no
		// reply in time still has one coming, so the connection is dropped and
		// remade rather than read on: the late reply goes to a closed socket
		// instead of being taken as the answer to the next command - which used
		// to show the split index as the LIVE time, a clock as the delta, and
		// paint golds that never happened, until getcurrenttime itself failed.
		bool bResync = false;
		bool bDropState = false;	// a reply in the wrong shape: earlier ones may be wrong too

		char reply[64];
		if (GhLsQueryOn(sock, reply, sizeof(reply), 500)) {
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

			// The split delta only changes when a split happens, so it is polled
			// far more slowly than the clock - at gh_timer_mirror_interval (10ms
			// by default) this would be a hundred extra round trips a second for
			// a number that moves a few times per run.
			if (!bResync && Plat_FloatTime() >= dNextDelta) {
				dNextDelta = Plat_FloatTime() + 0.5;
				char deltaReply[64];
				if (GhLsQueryCmdRc(sock, "getdelta\r\n", deltaReply, sizeof(deltaReply), 500) == GH_LSQ_DEAD) {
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
				// LiveSplit Server has no command for this. Its whole query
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
				if (!bResync) {
					rcGold = GhLsQueryCmdRc(sock, "getdelta Best Segments\r\n", goldReply, sizeof(goldReply), 500);
					if (rcGold != GH_LSQ_DEAD)
						rcIdx = GhLsQueryCmdRc(sock, "getsplitindex\r\n", idxReply, sizeof(idxReply), 500);
					if (rcGold == GH_LSQ_DEAD || rcIdx == GH_LSQ_DEAD) {
						bResync = true;
					} else if (!GhLsIsIndexReply(idxReply)) {
						// getsplitindex always answers a number. Anything else was
						// owed to an earlier command - and so may the replies before it.
						bResync = true;
						bDropState = true;
					}
				}

				if (!bResync && rcGold == GH_LSQ_OK) {

					const int nIndex = atoi(idxReply);
					const bool bHaveGold = (goldReply[0] && Q_strcmp(goldReply, "-") != 0);
					const float flGold = bHaveGold ? GhLsMirror_ParseSignedSeconds(goldReply) : 0.0f;

					AUTO_LOCK(s_Mutex);
					if (nIndex != s_nLastSplitIndex) {
						// A split just happened. Going backwards is an undo or a
						// reset, and neither of those is a gold.
						s_bLastSplitGold = (nIndex > s_nLastSplitIndex) && bHaveGold &&
										   s_bHaveGoldBase && (flGold < s_flGoldBase - 0.0005f);
						s_nLastSplitIndex = nIndex;
					}
					s_flGoldBase = flGold;
					s_bHaveGoldBase = bHaveGold;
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
			closesocket(sock);
			sock = INVALID_SOCKET;
			dNextAttempt = Plat_FloatTime() + 2.0;
			bAnnounced = false;	// re-announce when the link comes back
			{
				// Invalidate immediately so the HUD falls back to the local
				// timer rather than freezing on the last LiveSplit value.
				AUTO_LOCK(s_Mutex);
				s_flLastSeconds = -1.0f;
				s_szDelta[0] = 0;	// a stale delta is worse than none
				// The gold state goes with it. Reconnecting to a different run
				// with a remembered split index would read the first sample as
				// a split and could paint a gold that never happened.
				s_bLastSplitGold = false;
				s_bHaveGoldBase = false;
				s_nLastSplitIndex = -9999;
			}
			continue;
		}

		if (bResync) {
			closesocket(sock);
			sock = INVALID_SOCKET;
			// Quick, and the clock is NOT invalidated: the last sample was read in
			// step and GhLsMirror_GetSeconds keeps it good for a second anyway.
			dNextAttempt = Plat_FloatTime() + 0.25;
			if (bDropState) {
				// Same reset as a lost link: what was read this round may have
				// been some other command's answer.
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

	if (sock != INVALID_SOCKET)
		closesocket(sock);
	WSACleanup();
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
		if (!ThreadJoin(s_LsMirrorThread, 0)) return;
		ReleaseThreadHandle(s_LsMirrorThread);
	}
	s_LsMirrorThread = CreateSimpleThread(GhLsMirrorWorker, NULL);
	if (!s_LsMirrorThread)
		s_bThreadRun = 0;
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

bool GhLsMirror_QueryFinal(char* szOutText, int nOutSize, float* pflOutSeconds) {
	if (szOutText && nOutSize > 0)
		szOutText[0] = 0;
	if (pflOutSeconds)
		*pflOutSeconds = -1.0f;

	// Independent of gh_timer_mirror: always try to grab the official reading.
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return false;
	bool bOk = false;
	SOCKET sock = GhLsConnect(gh_timer_mirror_port.GetInt(), 150);
	if (sock != INVALID_SOCKET) {
		char reply[64];

		// getfinaltime FIRST, getcurrenttime only as a fallback.
		//
		// This is the whole point of the block: the mod's own run ends a moment
		// LATER than the split in LiveSplit (loading, the trigger firing, the
		// message reaching us), so asking for the CURRENT time returned that
		// later moment and the recorded final time came out bigger than what
		// LiveSplit showed. getfinaltime returns the value of the finished run,
		// frozen at the split - which is the official number.
		//
		// It answers empty (or with a dash) while a run is still going, so the
		// fallback keeps the old behaviour for a run that ends without LiveSplit
		// having stopped.
		bool bGot = false;
		if (GhLsQueryCmdOn(sock, "getfinaltime\r\n", reply, sizeof(reply), 150)) {
			if (GhLsMirror_ParseSeconds(reply) >= 0.0f)
				bGot = true;
		}
		if (!bGot)
			bGot = GhLsQueryOn(sock, reply, sizeof(reply), 150);

		if (bGot) {
			float flSeconds = GhLsMirror_ParseSeconds(reply);
			if (flSeconds >= 0.0f) {
				if (szOutText)
					Q_strncpy(szOutText, reply, nOutSize);
				if (pflOutSeconds)
					*pflOutSeconds = flSeconds;
				bOk = true;
			}
		}
		closesocket(sock);
	}
	WSACleanup();
	return bOk;
}

//-----------------------------------------------------------------------------
// One-shot "getcurrenttime", for sampling LiveSplit while the run is going.
//
// QueryFinal above asks for the frozen final time and is called once, at the
// end. That single number is exactly what a fake listener on this port can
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
static bool GhLsQueryCurrentOn(int port, float* pflOutSeconds) {
	if (pflOutSeconds)
		*pflOutSeconds = -1.0f;

	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return false;

	bool bOk = false;
	// Short timeouts: LiveSplit is on localhost and answers in microseconds
	// when it answers at all.
	SOCKET sock = GhLsConnect(port, 60);
	if (sock != INVALID_SOCKET) {
		char reply[64];
		if (GhLsQueryOn(sock, reply, sizeof(reply), 60)) {
			float flSeconds = GhLsMirror_ParseSeconds(reply);
			if (flSeconds >= 0.0f) {
				if (pflOutSeconds)
					*pflOutSeconds = flSeconds;
				bOk = true;
			}
		}
		closesocket(sock);
	}
	WSACleanup();
	return bOk;
}

// The sample is taken on a short-lived worker, never on the game thread.
//
// It used to be a synchronous call at every map change - which is also every
// save load - on the assumption that a refused localhost connect returns at
// once. It does not on Windows (the stack retries the SYN), so with LiveSplit
// Server off every load paid the whole 60 ms connect timeout, measured as a
// 60 ms stall right at the end of the load.
static ThreadHandle_t s_LsSampleThread = NULL;
static CInterlockedInt s_nLsSampleState;	// 0 idle, 1 running, 2 finished
static int s_nLsSamplePort = 16834;			// written before the worker starts
static float s_flLsSampleValue = -1.0f;		// written by the worker before state 2
static double s_dLsSampleLatency = 0.0;

static unsigned GhLsSampleWorker(void*) {
	const double start = Plat_FloatTime();
	float value = -1.0f;
	GhLsQueryCurrentOn(s_nLsSamplePort, &value);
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
	s_nLsSamplePort = gh_timer_mirror_port.GetInt();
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
	GhJoinWorker(s_LsSampleThread);	// at most the two 60 ms timeouts
	s_nLsSampleState = 0;
}

static void GhLsMirror_OnToggle(IConVar* var, const char* pOldValue, float flOldValue) {
	if (gh_timer_mirror.GetBool()) {
		GhLsMirrorStart();
		Msg("gh_timer_mirror: enabled. Start the LiveSplit Server (Control -> Start TCP Server) if it is not running.\n");
	} else {
		GhLsMirrorStop();
	}
}

// gh_timer_mirror_refresh - force a reconnect and report what the link is
// actually doing.
//
// The poller already retries every 2s and PostInit already starts it at launch,
// so a stuck link is almost never the mod's side - it is LiveSplit's Server
// component not listening. There was no way to see that from in-game, only a
// missing caption, so this prints the state instead of leaving you guessing.
static void GhLsMirror_Refresh_f(void)
{
	Msg("gh_timer_mirror: %s, port %d, poll %d ms\n",
		gh_timer_mirror.GetBool() ? "on" : GhLsMirror_On() ? "on (LiveSplit is attached)" : "OFF",
		gh_timer_mirror_port.GetInt(),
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
			Msg("  No reading yet - nothing is answering on that port.\n");
		}
	}

	Msg("  Reconnecting...\n");
	GhLsMirrorStop();
	GhLsMirrorStart();

	Msg("  If it stays silent, LiveSplit needs its server component:\n"
		"  Layout > + > Control > LiveSplit Server, then right-click it > Control > Start Server.\n"
		"  Its port must match gh_timer_mirror_port (%d).\n", gh_timer_mirror_port.GetInt());
}
static ConCommand gh_timer_mirror_refresh("gh_timer_mirror_refresh", GhLsMirror_Refresh_f,
	"Reconnect to LiveSplit Server and print the current mirror state.");

// Start the thread when config.cfg enabled the archived cvar before the DLL
// loaded, or once LiveSplit attaches (it then runs on: a detach only stops the
// display, and the poll of a closed port costs nothing); never let the thread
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

#else // !WIN32

bool GhLsMirror_IsEnabled() { return false; }
bool GhLsMirror_GetDelta(char*, int) { return false; }
bool GhLsMirror_LastSplitWasGold() { return false; }
bool GhLsMirror_GetSeconds(float& flOutSeconds) { return false; }
bool GhLsMirror_QueryFinal(char* szOutText, int nOutSize, float* pflOutSeconds) {
	if (szOutText && nOutSize > 0) szOutText[0] = 0;
	if (pflOutSeconds) *pflOutSeconds = -1.0f;
	return false;
}
bool GhLsMirror_StartCurrentQuery() { return false; }
bool GhLsMirror_FinishCurrentQuery(float*, double*) { return false; }
void GhLsMirror_JoinCurrentQuery() {}
static void GhLsMirror_OnToggle(IConVar* var, const char* pOldValue, float flOldValue) {}

#endif // WIN32

// ---------------------------------------------------------------------------
// The LiveSplit block (gh_livesplit_block.h). Initialised data, so the magic sits in .data once; it
// is spelled as characters, never as a string literal, so no second copy lands in .rdata where the
// ASL's scan could hit it. Writers: main thread only (BlaTimer, triggers.cpp, GhFinishRun).
extern "C" __declspec(dllexport) __declspec(align(8)) volatile GhLiveSplitBlock GhostingLiveSplit = {
	{ 'G', 'H', 'O', 'S', 'T', 'I', 'N', 'G', '-', 'L', 'S', '-', 'v', '1', 0, 0 } };

static char s_szLsVisited[256][64];	// maps of this run, for "a changelevel to a map not yet seen"
static int s_nLsVisited = 0;

static void GhLsWriteBegin() { GhostingLiveSplit.seq = GhostingLiveSplit.seq + 1; }	// odd: writing
static void GhLsWriteEnd() { GhostingLiveSplit.seq = GhostingLiveSplit.seq + 1; }	// even: stable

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
	GhostingLiveSplit.splitIndex = 0;
	GhLsSetTime(0, interval);
	GhLsSetMap(map);
	GhostingLiveSplit.state = GH_LS_RUNNING;
	GhLsWriteEnd();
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