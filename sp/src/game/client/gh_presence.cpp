//=============================================================================
// gh_presence - local presence bridge to the HLSR launcher. See gh_presence.h.
//
// Same shape as gh_lsmirror: one background thread owns the pipe and only ever
// reads a snapshot published by the game frame. The thread never touches an
// engine interface, and the frame never blocks on I/O - a stalled launcher must
// not cost the game a single frame.
//
// Wire format: one JSON object per line, UTF-8, under 2 KiB.
//
//   -> {"v":1,"type":"hello","token":"<64 hex>","session":"<16 hex>"}
//   -> {"v":1,"type":"state","session":..,"seq":N,"lifecycle":"menu|playing|
//       exited","mapName":"d1_canals_01"|null,"fps":143|null,
//       "timerRunning":false,"timerCompleted":false,
//       "timerElapsedMilliseconds":0|null}
//   <- {"v":1,"type":"discord","connected":true|false}
//
// The reply is the ONLY thing the game learns from the launcher, and it is the
// only reason "Connected to Discord." is ever printed: an open pipe proves the
// launcher is listening, not that Discord accepted anything.
//=============================================================================
#include "cbase.h"
#include "gh_presence.h"
#include "usermessages.h"
#include "hudelement.h"
#include "hud_basechat.h"
#include "hud_chat.h"
#include "gh_emotes.h"
#include "gh_chatsource.h"
#include "tier1/utlstring.h"
#include "tier0/threadtools.h"

#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
typedef HANDLE GhPipeHandle;
#define GH_PIPE_INVALID INVALID_HANDLE_VALUE
static inline void GhPipe_Close(GhPipeHandle h) { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
#else
#include <stdlib.h>
#include <unistd.h>
#include <poll.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
typedef int GhPipeHandle;
#define GH_PIPE_INVALID (-1)
static inline void GhPipe_Close(GhPipeHandle h) { if (h >= 0) close(h); }
#endif
#include "gh_thread_shutdown.h"
#include "gh_emote_name.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#if defined(WIN32) || defined(POSIX)

//-----------------------------------------------------------------------------
// Shared snapshot: written by the game frame, read by the worker thread.
//-----------------------------------------------------------------------------
static CThreadMutex s_Mutex;

// Stream-chat bridge state (see the block further down). Declared here because
// the pipe worker, which lives above that block, drains the outbound queue.
#define GH_CHAT_MAX_PENDING 32

// Chat-bridge lines per sliding second. The launcher drops the pipe above 20
// lines in ITS one-second window, which is tumbling and anchored on its own
// clock - so with event-loop delay it can see up to two of our seconds at once.
// Any 2 s of output (2*8 chat + <=3 state + 1 hello) stays at or under its 20.
// See the window in the worker loop for why this exists at all.
#define GH_PIPE_MAX_CHAT_PER_SEC 8

struct GhChatInLine
{
	char nick[40];
	char text[256];
	// Имена значков, как их пишет лаунчер. Переводятся в номера на главном
	// потоке: словарь живёт в gh_emotes, а сюда попадает только строка.
	char badge1[48];
	char badge2[48];
};

static CUtlVector<GhChatInLine> s_ChatIn;			// guarded by s_Mutex
static CUtlVector<CUtlString>   s_ChatOut;			// guarded by s_Mutex
static char s_szYouTubeId[32] = "";
static char s_szTwitchChannel[64] = "";		// remembered so gh_chat 1 can resume

// The channel the player last connected to, kept across restarts. Archived on
// purpose and without the usual caveat: what is stored here is the player's own
// choice, not a shipped default, so the "an old config.cfg hides a new default"
// trap simply does not apply - there is no default worth changing.
static ConVar gh_chat_channel("gh_chat_channel", "", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"The Twitch channel to rejoin on startup. Set by gh_chat_connect, cleared by gh_chat_disconnect.");
// The two sources of an emote vocabulary, kept apart on purpose, and the one
// actually in force derived from them. 40 bytes rather than 32: the longest
// tagged form is "user:" plus a 26 character 7TV id, which is 31 and left no
// margin at all, and bf_read::ReadString reports truncation only through a
// return value this file discards.
static char s_szEmoteRoom[40] = "";		// numeric Twitch channel id, from ROOMSTATE
static char s_szEmotePack[40] = "";		// the ghost server's pack, tagged
static char s_szEmoteActive[40] = "";	// derived; never assigned from outside

struct GhPresenceSnapshot
{
	bool	bInGame;			// a level is loaded (background map counts)
	bool	bMenu;				// that level is the main-menu background
	char	szMap[72];			// normalised map name, "" when not on a map
	int		nFps;				// fps_max rounded; -1 = unavailable
	bool	bTimerRunning;
	bool	bTimerCompleted;
	int		nElapsedMs;			// -1 = unknown
	double	dStamp;				// Plat_FloatTime() of the last frame update
};

static GhPresenceSnapshot s_Snapshot = { false, false, "", -1, false, false, -1, 0.0 };

// Timer state arrives by user message on the main thread and is folded into the
// snapshot on the next frame.
static bool  s_bTimerRunning = false;
static bool  s_bTimerCompleted = false;
static float s_flTimerTicks = 0.0f;
static bool  s_bTimerKnown = false;

// Worker -> main thread. The worker must not call Msg(): the console is not
// thread safe, so it only raises a flag and the frame prints it.
static volatile long s_nAnnounceConnected = 0;
// The launcher link, not Discord: 1 when the launcher first answers on a fresh
// pipe, 2 when a pipe that HAD been answered goes away (closed or crashed
// mid-session - losing it used to be silent, and the first anyone knew was the
// badges and Twitch lines stopping). A player without Discord has this link too.
//
// A level, not two edge flags: it holds the LAST transition since the frame read
// it. With separate flags the frame could not tell lost-then-up from up-then-lost
// across a stall (a level load), and a quick reconnect ended the frame as lost
// while the link worked - a false warning nothing cleared until the next drop.
#define GH_LINK_EVENT_NONE 0
#define GH_LINK_EVENT_UP   1
#define GH_LINK_EVENT_LOST 2
static volatile long s_nLinkEvent = GH_LINK_EVENT_NONE;
// Main thread only. What the player has been told, and what the worker is
// currently reporting - which are not the same thing.
//
// The worker raises its flags on every transition, and a pipe that flaps
// (connect, ack, failed write, reconnect, repeat) raised them several times a
// second. Announcing each one put a pair of chat lines on screen per cycle:
// unreadable, unstoppable, and worse than saying nothing.
//
// So a state has to HOLD before it is worth mentioning. Losing the launcher is
// announced after a few seconds of staying lost; getting it back only after a
// good half minute of staying up, which a flapping pipe never manages - so a
// flap produces exactly one message and then silence.
static bool s_bToldLauncherLost = false;
static bool s_bLauncherLost = false;		// what the worker last reported
static double s_dLauncherStateSince = 0.0;	// when it started reporting it

#define GH_LAUNCHER_LOST_SETTLE   5.0	// seconds down before we say it is gone
#define GH_LAUNCHER_BACK_SETTLE  30.0	// seconds up before we say it is back

// Worker -> main thread. Raised after every successful handshake, including the
// ones that follow a dropped pipe. What the launcher knew about this session -
// the YouTube subscription and the emote source - died with the old connection,
// and only the main thread may rebuild it.
static volatile long s_nPipeFresh = 0;

// Worker -> main thread. What the launcher on THIS pipe said about emote names
// in its caps line: its "emoteNames" value, or 0 - no caps line (HLSR 0.4.9 or
// older, which drops the whole pipe on any name outside its old ASCII set) or
// a fresh pipe that has not said anything yet. Names outside that
// set (Cyrillic, 7TV's other punctuation) go out only while this is at least
// GH_EMOTE_NAMES_WIDE; see gh_emote_name.h.
static volatile long s_nLauncherEmoteNames = 0;
// Episode availability and switch capability pushed by HLSR right after hello.
static volatile long s_nLauncherEpKnown = 0;
static volatile long s_nLauncherEp1 = 0;
static volatile long s_nLauncherEp2 = 0;
static volatile long s_nLauncherEpCanSwitch = 0;
static volatile long s_nLauncherEpSwitchAck = 0;

static CInterlockedInt s_bThreadRun;
static CInterlockedInt s_nThreadAlive;
static ThreadHandle_t s_PresenceThread = NULL;

// Filled once at startup from the environment. Empty pipe name = inert module.
static char s_szPipe[256] = "";
static char s_szToken[80] = "";
static char s_szSession[24] = "";

// How long a frame-published snapshot stays believable. Level loads stop the
// client frame for a while; anything longer than this means we are not drawing
// a level at all, and reporting the last map would be a lie.
static const double GH_PRESENCE_SNAPSHOT_TTL = 10.0;

// One state line per second. The launcher accepts far more, but FPS is the only
// value that changes that often and nobody needs it sooner.
static const int GH_PRESENCE_SEND_INTERVAL_MS = 1000;

//-----------------------------------------------------------------------------
// Map name normalisation. The launcher validates it again - this is only so we
// never send something we would not accept ourselves.
// "maps\D1_Canals_01.bsp" -> "d1_canals_01"; anything odd -> "".
//-----------------------------------------------------------------------------
static void GhPresence_NormaliseMap(const char* pszLevel, char* pszOut, int nOutSize)
{
	pszOut[0] = 0;
	if (!pszLevel || !pszLevel[0])
		return;

	char buf[128];
	Q_strncpy(buf, pszLevel, sizeof(buf));
	Q_strlower(buf);
	for (char* p = buf; *p; ++p)
		if (*p == '\\') *p = '/';

	const char* pszName = buf;
	const char* pszSlash = Q_strrchr(pszName, '/');
	if (pszSlash)
		pszName = pszSlash + 1;

	char name[128];
	Q_strncpy(name, pszName, sizeof(name));
	int len = Q_strlen(name);
	if (len > 4 && !Q_strcmp(name + len - 4, ".bsp"))
		name[len - 4] = 0;

	// Only [a-z0-9_] survives. A rejected name is reported as "no map", which
	// the launcher shows as the plain HLSR image - never as a raw string.
	for (const char* p = name; *p; ++p) {
		bool ok = (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_';
		if (!ok)
			return;
	}
	if (!name[0] || Q_strlen(name) > 64)
		return;
	Q_strncpy(pszOut, name, nOutSize);
}

//-----------------------------------------------------------------------------
// The FPS figure reported to the launcher is the engine's own fps_max, not a
// measured frame rate. The owner wants the cap shown, so nothing here counts
// frames and nothing here writes fps_max back.
//
// Returns the value rounded to the nearest integer, or -1 when the convar is
// missing or does not hold a finite number - the launcher then leaves the
// "| FPS: ..." part out entirely rather than printing a made-up figure.
//-----------------------------------------------------------------------------
static int GhPresence_FpsMax()
{
	static ConVarRef s_FpsMax("fps_max");
	if (!s_FpsMax.IsValid())
		return -1;

	float flValue = s_FpsMax.GetFloat();
	// NaN compares unequal to itself; infinities are outside the range below.
	if (flValue != flValue)
		return -1;
	if (flValue < 0.0f || flValue > 100000.0f)
		return -1;

	return (int)(flValue + 0.5f);
}

//-----------------------------------------------------------------------------
// Environment. Both variables are set by the launcher on the game process and
// nowhere else; neither is logged or written to disk.
//-----------------------------------------------------------------------------
static bool GhPresence_ReadEnvironment()
{
#ifdef WIN32
	DWORD n = GetEnvironmentVariableA("HLSR_PRESENCE_PIPE", s_szPipe, sizeof(s_szPipe));
	if (n == 0 || n >= sizeof(s_szPipe))
		return false;

	n = GetEnvironmentVariableA("HLSR_PRESENCE_TOKEN", s_szToken, sizeof(s_szToken));
	if (n != 64)
		return false;
#else
	const char* envPort = getenv("HLSR_PRESENCE_PORT");
	const char* envPipe = getenv("HLSR_PRESENCE_PIPE");
	if (envPort && envPort[0] && atoi(envPort) > 0 && atoi(envPort) <= 65535) {
		Q_snprintf(s_szPipe, sizeof(s_szPipe), "tcp:%d", atoi(envPort));
	} else if (envPipe && envPipe[0] && Q_strncmp(envPipe, "\\\\.\\pipe\\", 9) != 0 && strlen(envPipe) < sizeof(s_szPipe)) {
		Q_strncpy(s_szPipe, envPipe, sizeof(s_szPipe));
	} else {
		return false;
	}
	const char* envTok = getenv("HLSR_PRESENCE_TOKEN");
	if (!envTok || strlen(envTok) != 64)
		return false;
	Q_strncpy(s_szToken, envTok, sizeof(s_szToken));
#endif
	for (const char* p = s_szToken; *p; ++p) {
		bool hex = (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f');
		if (!hex)
			return false;
	}

	// Session id: this launch of the game. The launcher uses it to throw away
	// anything left over from a previous session.
	// Not GetTickCount(): tier0 redirects it through VCR mode, and the import
	// does not exist in a release client build. Plat_FloatTime() is the clock
	// the rest of this file already uses.
#ifdef WIN32
	unsigned int a = (unsigned int)GetCurrentProcessId();
#else
	unsigned int a = (unsigned int)getpid();
#endif
	unsigned int b = (unsigned int)(Plat_FloatTime() * 1000.0);
	Q_snprintf(s_szSession, sizeof(s_szSession), "%08x%08x", a, b);
	return true;
}

//-----------------------------------------------------------------------------
// Pipe I/O
//-----------------------------------------------------------------------------
// No run-flag check in here. The shutdown goodbye is written AFTER the flag has
// dropped, so a check here failed that write every time and the launcher never
// saw "exited". A write stuck at shutdown is still bounded: GhJoinWorker cancels
// it with CancelSynchronousIo.
static bool GhPresence_WriteAll(GhPipeHandle hPipe, const char* pszData, int nLength)
{
	int nSent = 0;
	while (nSent < nLength) {
#ifdef WIN32
		DWORD written = 0;
		if (!WriteFile(hPipe, pszData + nSent, (DWORD)(nLength - nSent), &written, NULL))
			return false;	// includes ERROR_OPERATION_ABORTED from CancelSynchronousIo
		if (written == 0)
			return false;
		nSent += (int)written;
#else
		ssize_t written = send(hPipe, pszData + nSent, (size_t)(nLength - nSent), MSG_NOSIGNAL);
		if (written <= 0) {
			if (written < 0 && errno == EINTR) continue;
			return false;
		}
		nSent += (int)written;
#endif
	}
	return true;
}

#ifndef WIN32
static GhPipeHandle GhPipe_OpenPosix(const char* target)
{
	if (!target || !target[0]) return GH_PIPE_INVALID;
	if (!Q_strncmp(target, "tcp:", 4)) {
		int port = atoi(target + 4);
		if (port <= 0 || port > 65535) return GH_PIPE_INVALID;
		int fd = socket(AF_INET, SOCK_STREAM, 0);
		if (fd < 0) return GH_PIPE_INVALID;
		sockaddr_in addr;
		memset(&addr, 0, sizeof(addr));
		addr.sin_family = AF_INET;
		addr.sin_port = htons((uint16_t)port);
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (connect(fd, (const sockaddr*)&addr, sizeof(addr)) != 0) {
			close(fd);
			return GH_PIPE_INVALID;
		}
		return fd;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) return GH_PIPE_INVALID;
	sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (strlen(target) >= sizeof(addr.sun_path)) {
		close(fd);
		return GH_PIPE_INVALID;
	}
	Q_strncpy(addr.sun_path, target, sizeof(addr.sun_path));
	if (connect(fd, (const sockaddr*)&addr, sizeof(addr)) != 0) {
		close(fd);
		return GH_PIPE_INVALID;
	}
	return fd;
}
#endif

// Non-blocking drain of whatever the launcher has sent. Returns true if a
// discord line was parsed, and puts its value in bOutConnected.
// Defined further down with the rest of the chat bridge; the ack reader is the
// one place a launcher line can arrive, so it has to know about them here.
static bool GhChat_JsonField(const char* pszLine, const char* pszKey, char* pOut, int nOutSize);
static void GhChat_QueueIn(const char* pszNick, const char* pszText,
	const char* pszBadge1, const char* pszBadge2);
static void GhEmotes_QueueIn(const char* pszName, int nWide, int nTall, const char* pszRgbaB64);
static void GhEmotes_BeginAnimated(const char* pszName, int nWide, int nTall, int nFrames, int nFrameMs);
static void GhEmotes_AddFrame(const char* pszName, int nIndex, const char* pszRgbaB64);
static void GhChat_QueueOut(const char* pszJsonLine);
static void GhEmotes_NoteDroppedResolve(const char* pszJsonLine);
static bool GhChat_IsWideResolve(const char* pszJsonLine);
static void GhBadges_QueueIn(int nSlot, int nWide, int nTall, const char* pszRgbaB64);
static bool GhChat_WarnNoLauncher();

// Numbers are not quoted, so the string extractor above cannot see them.
static int GhChat_JsonNumber(const char* pszLine, const char* pszKey)
{
	char szNeedle[32];
	Q_snprintf(szNeedle, sizeof(szNeedle), "\"%s\":", pszKey);
	const char* p = Q_strstr(pszLine, szNeedle);
	if (!p)
		return -1;
	p += Q_strlen(szNeedle);
	return atoi(p);
}

// bSkipping: inside a line that overflowed the buffer. Its tail must be thrown
// away up to the next '\n', not parsed as a line of its own. bOutAnyLine: set
// when any complete line arrived - the launcher is answering on this pipe.
static bool GhPresence_PollAck(GhPipeHandle hPipe, char* pszBuffer, int nBufferSize, int& nUsed,
	bool& bSkipping, bool& bOutConnected, bool& bOutAnyLine)
{
	bool bGot = false;
	for (;;) {
#ifdef WIN32
		DWORD avail = 0;
		if (!PeekNamedPipe(hPipe, NULL, 0, NULL, &avail, NULL))
			return bGot;
		if (avail == 0)
			return bGot;
#else
		struct pollfd pfd;
		pfd.fd = hPipe;
		pfd.events = POLLIN;
		pfd.revents = 0;
		if (poll(&pfd, 1, 0) <= 0 || !(pfd.revents & POLLIN))
			return bGot;
#endif

		int room = nBufferSize - 1 - nUsed;
		if (room <= 0) {
			// Nothing the launcher sends is legitimately this long, even with an
			// emote's pixels inline. Drop the line rather than grow the buffer -
			// an unbounded read here would be a memory hole fed from another
			// process. The name comes before the pixels, so it is still in this
			// prefix: answer the word as "no usable picture" instead of leaving it
			// asked and unanswered for the rest of the session.
			if (Q_strstr(pszBuffer, "\"type\":\"emote.ready\"") ||
				Q_strstr(pszBuffer, "\"type\":\"emote.frame\"")) {
				char szName[48];
				if (GhChat_JsonField(pszBuffer, "name", szName, sizeof(szName)) && szName[0])
					GhEmotes_QueueIn(szName, 0, 0, NULL);
			}
			nUsed = 0;
			pszBuffer[0] = 0;
			room = nBufferSize - 1;
			bSkipping = true;
		}
#ifdef WIN32
		DWORD want = (avail < (DWORD)room) ? avail : (DWORD)room;
		DWORD read = 0;
		if (!ReadFile(hPipe, pszBuffer + nUsed, want, &read, NULL) || read == 0)
			return bGot;
		nUsed += (int)read;
#else
		ssize_t got = recv(hPipe, pszBuffer + nUsed, (size_t)room, MSG_DONTWAIT);
		if (got <= 0)
			return bGot;
		nUsed += (int)got;
#endif
		pszBuffer[nUsed] = 0;

		if (bSkipping) {
			char* pszEol = Q_strstr(pszBuffer, "\n");
			if (!pszEol) {
				nUsed = 0;			// still inside the dropped line
				pszBuffer[0] = 0;
				continue;
			}
			const int nRest = nUsed - (int)(pszEol - pszBuffer) - 1;
			if (nRest > 0)
				memmove(pszBuffer, pszEol + 1, nRest);
			nUsed = (nRest > 0) ? nRest : 0;
			pszBuffer[nUsed] = 0;
			bSkipping = false;
		}

		for (;;) {
			char* pszLine = pszBuffer;
			char* pszEnd = Q_strstr(pszBuffer, "\n");
			if (!pszEnd)
				break;
			*pszEnd = 0;
			bOutAnyLine = true;

			// Deliberately not a JSON parser: the only reply that exists is the
			// discord one, and its two shapes are matched literally.
			if (Q_strstr(pszLine, "\"type\":\"discord\"")) {
				bOutConnected = (Q_strstr(pszLine, "\"connected\":true") != NULL);
				bGot = true;
			}
			else if (Q_strstr(pszLine, "\"type\":\"caps\"")) {
				// Sent once, right after the discord answer to our hello. Wide
				// names need both: the rule version, and room for every byte of a
				// name this side may send.
				const int nNames = GhChat_JsonNumber(pszLine, "emoteNames");
				const int nBytes = GhChat_JsonNumber(pszLine, "emoteNameBytes");
				ThreadInterlockedExchange(&s_nLauncherEmoteNames,
					(nNames >= GH_EMOTE_NAMES_WIDE && nBytes >= GH_EMOTE_NAME_MAX_BYTES) ? nNames : 0);
			}
			else if (Q_strstr(pszLine, "\"type\":\"episodes\"")) {
				const long ep1 = (Q_strstr(pszLine, "\"ep1\":true") != NULL) ? 1 : 0;
				const long ep2 = (ep1 && Q_strstr(pszLine, "\"ep2\":true") != NULL) ? 1 : 0;
				const long canSwitch = (Q_strstr(pszLine, "\"canSwitch\":true") != NULL) ? 1 : 0;
				ThreadInterlockedExchange(&s_nLauncherEp1, ep1);
				ThreadInterlockedExchange(&s_nLauncherEp2, ep2);
				ThreadInterlockedExchange(&s_nLauncherEpCanSwitch, canSwitch);
				ThreadInterlockedExchange(&s_nLauncherEpKnown, 1);
			}
			else if (Q_strstr(pszLine, "\"type\":\"episode.switching\"")) {
				ThreadInterlockedExchange(&s_nLauncherEpSwitchAck, 1);
			}
			else if (Q_strstr(pszLine, "\"type\":\"emote.ready\"")) {
				char szName[48];
				const int nW = GhChat_JsonNumber(pszLine, "wide");
				const int nH = GhChat_JsonNumber(pszLine, "tall");
				if (GhChat_JsonField(pszLine, "name", szName, sizeof(szName)) && nW > 0 && nH > 0) {
					// The pixels are the rest of the line and can be kilobytes,
					// so they are located in place rather than copied out first.
					const char* pRgba = Q_strstr(pszLine, "\"rgba\":\"");
					if (pRgba) {
						pRgba += 8;
						char* pEnd = (char*)Q_strstr(pRgba, "\"");
						if (pEnd) {
							*pEnd = 0;
							GhEmotes_QueueIn(szName, nW, nH, pRgba);
						}
					}
				}
			}
			else if (Q_strstr(pszLine, "\"type\":\"emote.begin\"")) {
				// Header of an animated emote; its frames follow on their own lines.
				char szName[48];
				if (GhChat_JsonField(pszLine, "name", szName, sizeof(szName))) {
					GhEmotes_BeginAnimated(szName,
						GhChat_JsonNumber(pszLine, "wide"),
						GhChat_JsonNumber(pszLine, "tall"),
						GhChat_JsonNumber(pszLine, "frames"),
						GhChat_JsonNumber(pszLine, "frameMs"));
				}
			}
			else if (Q_strstr(pszLine, "\"type\":\"emote.frame\"")) {
				char szName[48];
				const int nIndex = GhChat_JsonNumber(pszLine, "index");
				if (GhChat_JsonField(pszLine, "name", szName, sizeof(szName)) && nIndex >= 0) {
					const char* pRgba = Q_strstr(pszLine, "\"rgba\":\"");
					if (pRgba) {
						pRgba += 8;
						char* pEnd = (char*)Q_strstr(pRgba, "\"");
						if (pEnd) {
							*pEnd = 0;
							GhEmotes_AddFrame(szName, nIndex, pRgba);
						}
					}
				}
			}
			else if (Q_strstr(pszLine, "\"type\":\"badge.ready\"")) {
				// A Twitch role badge. Unasked - the launcher pushes all five
				// once per handshake, because the game only learns a badge
				// exists at the instant it is drawing the line that needs it.
				char szName[48];
				if (GhChat_JsonField(pszLine, "name", szName, sizeof(szName))) {
					const int nSlot = GhBadges_SlotForName(szName);
					const int nW = GhChat_JsonNumber(pszLine, "wide");
					const int nH = GhChat_JsonNumber(pszLine, "tall");
					if (nSlot != GH_CHAT_BADGE_NONE && nW > 0 && nH > 0) {
						const char* pRgba = Q_strstr(pszLine, "\"rgba\":\"");
						if (pRgba) {
							pRgba += 8;
							// NUL in place rather than copying 22 KB a second time.
							char* pEnd = (char*)Q_strstr(pRgba, "\"");
							if (pEnd) {
								*pEnd = 0;
								GhBadges_QueueIn(nSlot, nW, nH, pRgba);
							}
						}
					}
				}
			}
			else if (Q_strstr(pszLine, "\"type\":\"emote.miss\"")) {
				char szName[48];
				if (GhChat_JsonField(pszLine, "name", szName, sizeof(szName)))
					GhEmotes_QueueIn(szName, 0, 0, NULL);	// remembered as "not an emote"
			}
			else if (Q_strstr(pszLine, "\"type\":\"chat.line\"")) {
				char szNick[40], szText[256];
				const bool bFields = GhChat_JsonField(pszLine, "nick", szNick, sizeof(szNick)) &&
					GhChat_JsonField(pszLine, "text", szText, sizeof(szText));
				// The same defence in depth as a GhostChat line (hud_chat.cpp):
				// the renderer reads bytes 1-8 as colour codes and a raw line
				// break ends the line, and only the format string below may
				// carry those. The JSON decoder above passes raw bytes through.
				if (bFields) {
					GhChat_StripControlChars(szNick);
					GhChat_StripControlChars(szText);
				}
				if (bFields && szText[0] && szNick[0]) {
					// Значки необязательны: сборка лаунчера без них просто не
					// пришлёт эти поля, и строка приедет как раньше.
					char szBadge1[48] = "", szBadge2[48] = "";
					GhChat_JsonField(pszLine, "badge1", szBadge1, sizeof(szBadge1));
					GhChat_JsonField(pszLine, "badge2", szBadge2, sizeof(szBadge2));
					GhChat_QueueIn(szNick, szText, szBadge1, szBadge2);
				}
			}

			int nRest = nUsed - (int)(pszEnd - pszBuffer) - 1;
			if (nRest > 0)
				memmove(pszBuffer, pszEnd + 1, nRest);
			nUsed = (nRest > 0) ? nRest : 0;
			pszBuffer[nUsed] = 0;
		}
	}
}

//-----------------------------------------------------------------------------
// Worker thread: owns the pipe, sends one state line per second.
//-----------------------------------------------------------------------------
// An emote arrives as one line of base64 pixels, rendered at the height the chat
// actually draws (the request is capped at 128px, the launcher caps aspect at
// 4:1). The largest picture the registry will take is GH_EMOTE_MAX_DIM wide at
// that cap: 256*128*4 = 128 KiB of RGBA, ~171 KiB of base64 plus a short header.
// 64 KiB only held that up to ~110px square, so a large chat font silently lost
// every wide emote. Anything bigger than this is refused by the registry anyway.
// The launcher's own 2048-byte limit governs the INBOUND direction only.
static const int GH_PRESENCE_IN_BYTES = 192 * 1024;

static unsigned GhPresenceWorker(void*)
{
	s_nThreadAlive = 1;

	GhPipeHandle hPipe = GH_PIPE_INVALID;
	double dNextAttempt = 0.0;
	double dNextSend = 0.0;
	unsigned int nSeq = 0;
	bool bAckConnected = false;
	// Whether the launcher has said anything at all on this pipe. It answers an
	// accepted hello with a discord line whatever Discord is doing, so this is
	// "the link works" - which is what the lost/back notices are about.
	bool bLinkAcked = false;

	// Too big for the thread stack.
	char* szIn = (char*)malloc(GH_PRESENCE_IN_BYTES);
	if (!szIn) {
		s_nThreadAlive = 0;
		return 0;
	}
	szIn[0] = 0;
	int nIn = 0;
	bool bInSkipping = false;

	// Outbound budget: a sliding second, GH_PIPE_MAX_CHAT_PER_SEC lines wide.
	//
	// The launcher drops the connection at 20 lines a second - deliberately, since
	// presence alone sends one line every two seconds and anything faster used to
	// mean a broken game. Emotes changed that: a busy Twitch line can hold a dozen
	// unseen words, and each one is a separate emote.resolve. Two such lines in a
	// second and the launcher would cut the pipe, taking the YouTube subscription
	// with it - Twitch kept flowing, because its reader is IRC in server.dll and
	// never touched this pipe, so the chat looked alive while YouTube was gone.
	//
	// So the game now polices itself below the launcher's ceiling. Sliding, not
	// tumbling: a counter reset every second let a backlog send a full budget at
	// the end of one window and another at the start of the next - twice the
	// budget inside a tenth of a second, which is exactly the flood this is for.
	// A flood costs unseen emotes a few seconds, not the connection.
	double adChatSent[GH_PIPE_MAX_CHAT_PER_SEC];	// send times, as a ring
	for (int i = 0; i < GH_PIPE_MAX_CHAT_PER_SEC; i++)
		adChatSent[i] = -1.0e9;
	int iChatOldest = 0;

	while (s_bThreadRun) {
		if (hPipe == GH_PIPE_INVALID) {
			// No launcher, so nobody has said what it accepts. Whoever answers
			// the next connect may be a different (older) launcher.
			ThreadInterlockedExchange(&s_nLauncherEmoteNames, 0);
			ThreadInterlockedExchange(&s_nLauncherEpCanSwitch, 0);
			if (Plat_FloatTime() < dNextAttempt) { ThreadSleep(200); continue; }
			dNextAttempt = Plat_FloatTime() + 5.0;

			// Identification only: whoever holds the pipe name - the launcher, or
			// a process that created it first - may learn who we are, never act
			// as us (the default for a pipe client is SecurityImpersonation).
			// Nothing here needs more: the launcher is told who we are by the
			// token in hello, not by impersonating this process.
#ifdef WIN32
			hPipe = CreateFileA(s_szPipe, GENERIC_READ | GENERIC_WRITE, 0, NULL,
				OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
#else
			hPipe = GhPipe_OpenPosix(s_szPipe);
#endif
			if (hPipe == GH_PIPE_INVALID)
				continue;

			char szHello[256];
			Q_snprintf(szHello, sizeof(szHello),
				"{\"v\":1,\"type\":\"hello\",\"token\":\"%s\",\"session\":\"%s\"}\n",
				s_szToken, s_szSession);
			if (!GhPresence_WriteAll(hPipe, szHello, Q_strlen(szHello))) {
				GhPipe_Close(hPipe);
				hPipe = GH_PIPE_INVALID;
				continue;
			}
			nIn = 0;
			szIn[0] = 0;
			bInSkipping = false;
			nSeq = 0;
			// A fresh pipe knows nothing about Discord yet: whatever we printed
			// before this point belongs to the previous connection.
			bAckConnected = false;
			bLinkAcked = false;
			dNextSend = 0.0;
			ThreadInterlockedExchange(&s_nPipeFresh, 1);
		}

		bool bConnected = bAckConnected;
		bool bAnyLine = false;
		if (GhPresence_PollAck(hPipe, szIn, GH_PRESENCE_IN_BYTES, nIn, bInSkipping, bConnected, bAnyLine)) {
			if (bConnected && !bAckConnected)
				ThreadInterlockedExchange(&s_nAnnounceConnected, 1);
			bAckConnected = bConnected;
		}
		if (bAnyLine && !bLinkAcked) {
			bLinkAcked = true;
			ThreadInterlockedExchange(&s_nLinkEvent, GH_LINK_EVENT_UP);
		}

		if (Plat_FloatTime() >= dNextSend) {
			dNextSend = Plat_FloatTime() + (GH_PRESENCE_SEND_INTERVAL_MS / 1000.0);

			GhPresenceSnapshot snap;
			{
				AUTO_LOCK(s_Mutex);
				snap = s_Snapshot;
			}

			// A snapshot nobody refreshed means the client is not drawing a
			// level. Report the menu rather than the map we last saw.
			bool bFresh = (Plat_FloatTime() - snap.dStamp) < GH_PRESENCE_SNAPSHOT_TTL;
			bool bOnMap = bFresh && snap.bInGame && !snap.bMenu && snap.szMap[0];

			// Недоступный fps_max уходит как null, а не как ноль: presence
			// честнее показать без счётчика, чем с «FPS: 0».
			char szFps[16] = "null";
			if (bFresh && snap.nFps >= 0)
				Q_snprintf(szFps, sizeof(szFps), "%d", snap.nFps);

			char szLine[768];
			if (bOnMap) {
				char szElapsed[24] = "null";
				if (snap.nElapsedMs >= 0)
					Q_snprintf(szElapsed, sizeof(szElapsed), "%d", snap.nElapsedMs);
				// Идущий забег без времени невозможен: канал такое сообщение
				// отвергнет целиком, поэтому лучше сказать, что забег не идёт.
				bool bRunning = snap.bTimerRunning && snap.nElapsedMs >= 0;

				Q_snprintf(szLine, sizeof(szLine),
					"{\"v\":1,\"type\":\"state\",\"session\":\"%s\",\"seq\":%u,"
					"\"lifecycle\":\"playing\",\"mapName\":\"%s\",\"fps\":%s,"
					"\"timerRunning\":%s,\"timerCompleted\":%s,"
					"\"timerElapsedMilliseconds\":%s}\n",
					s_szSession, nSeq++, snap.szMap, szFps,
					bRunning ? "true" : "false",
					snap.bTimerCompleted ? "true" : "false",
					szElapsed);
			} else {
				Q_snprintf(szLine, sizeof(szLine),
					"{\"v\":1,\"type\":\"state\",\"session\":\"%s\",\"seq\":%u,"
					"\"lifecycle\":\"menu\",\"mapName\":null,\"fps\":%s,"
					"\"timerRunning\":false,\"timerCompleted\":false,"
					"\"timerElapsedMilliseconds\":null}\n",
					s_szSession, nSeq++, szFps);
			}

			if (!GhPresence_WriteAll(hPipe, szLine, Q_strlen(szLine))) {
				if (bLinkAcked)
					ThreadInterlockedExchange(&s_nLinkEvent, GH_LINK_EVENT_LOST);
				GhPipe_Close(hPipe);
				hPipe = GH_PIPE_INVALID;
				bAckConnected = false;
				bLinkAcked = false;
				continue;
			}
		}

		// Anything the chat bridge asked to send. Queued by the main thread and
		// written here, because the worker owns the pipe handle.
		for (;;) {
			// A line may go only once the Nth-most-recent send is a full second
			// old, so no one-second span ever holds more than N - wherever the
			// launcher's own window happens to start. Out of budget, the rest of
			// the queue waits rather than being dropped, so a deferred emote
			// still arrives.
			const double dNow = Plat_FloatTime();
			if (dNow - adChatSent[iChatOldest] < 1.0)
				break;

			CUtlString out;
			{
				AUTO_LOCK(s_Mutex);
				if (s_ChatOut.Count() == 0)
					break;
				out = s_ChatOut[0];
				s_ChatOut.Remove(0);
			}
			// The last word before the pipe. The main thread asks for a wide name
			// only while this launcher has said it takes them, but this queue
			// outlives a reconnect - and an older launcher on the new pipe would
			// drop the whole connection over it. Not sent, and the word re-armed:
			// it is asked again if it appears once a launcher can take it.
			if (s_nLauncherEmoteNames < GH_EMOTE_NAMES_WIDE && GhChat_IsWideResolve(out.Get())) {
				GhEmotes_NoteDroppedResolve(out.Get());
				continue;
			}
			adChatSent[iChatOldest] = dNow;
			iChatOldest = (iChatOldest + 1) % GH_PIPE_MAX_CHAT_PER_SEC;
			if (!GhPresence_WriteAll(hPipe, out.Get(), Q_strlen(out.Get()))) {
				// The line died with the pipe. A resolve must not take its word
				// with it: the main thread re-arms the word so it is asked again.
				GhEmotes_NoteDroppedResolve(out.Get());
				if (bLinkAcked)
					ThreadInterlockedExchange(&s_nLinkEvent, GH_LINK_EVENT_LOST);
				GhPipe_Close(hPipe);
				hPipe = GH_PIPE_INVALID;
				bAckConnected = false;
				bLinkAcked = false;
				break;
			}
		}

		ThreadSleep(100);
	}

	if (hPipe != GH_PIPE_INVALID) {
		// Say goodbye so the launcher clears the game part of the presence at
		// once instead of waiting for the pipe to fall over.
		char szBye[192];
		Q_snprintf(szBye, sizeof(szBye),
			"{\"v\":1,\"type\":\"state\",\"session\":\"%s\",\"seq\":%u,"
			"\"lifecycle\":\"exited\",\"mapName\":null,\"fps\":null,"
			"\"timerRunning\":false,\"timerCompleted\":false,"
			"\"timerElapsedMilliseconds\":null}\n",
			s_szSession, nSeq++);
		GhPresence_WriteAll(hPipe, szBye, Q_strlen(szBye));
		GhPipe_Close(hPipe);
	}

	free(szIn);
	s_nThreadAlive = 0;
	return 0;
}

//-----------------------------------------------------------------------------
// Public API
//-----------------------------------------------------------------------------
bool GhPresence_TimerRunning() { return s_bTimerKnown && s_bTimerRunning; }

void GhPresence_SetTimerState(bool bRunning, bool bCompleted, float flTicks)
{
	s_bTimerRunning = bRunning;
	s_bTimerCompleted = bCompleted;
	s_flTimerTicks = flTicks;
	s_bTimerKnown = true;
}

// GhTimerState: the server's own view of the run timer. This is the only
// authoritative source - the HUD's BlaTimer_Time only flows while the timer
// runs, and RunComplete also fires on a manual gh_stop, so neither of them can
// answer "did this run actually finish".

// Mirrors the launcher's EMOTE_SOURCE_RE exactly:
//   [0-9]{1,20} | twitch:[0-9]{1,20} | (set|user):[0-9A-Za-z]{1,32}
// The launcher drops the whole pipe on anything else, and the reconnect path
// re-sends the active set - so one bad value from a ghost server would cut the
// bridge every few seconds for as long as the player stayed in that lobby.
// server.dll already refuses a type 14 pack that fails the same test
// (GhOnlineWire_IsEmoteSource in gh_online_wire.h); this stays the last word.
static bool GhPresence_IsValidEmoteSource(const char *psz)
{
	const char *p = psz;
	bool bAlnum = false;
	int nMax = 20;
	if (!Q_strncmp(p, "twitch:", 7))		{ p += 7; }
	else if (!Q_strncmp(p, "set:", 4))		{ p += 4; bAlnum = true; nMax = 32; }
	else if (!Q_strncmp(p, "user:", 5))		{ p += 5; bAlnum = true; nMax = 32; }

	int n = 0;
	for (; *p; p++, n++)
	{
		const char c = *p;
		const bool bOk = (c >= '0' && c <= '9') ||
			(bAlnum && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')));
		if (!bOk || n >= nMax)
			return false;
	}
	return n >= 1;
}

// Which emote vocabulary is in force.
//
// Two sources name one, and they must not fight over a single variable - that
// is exactly how ordering bugs get in. So each is remembered separately and the
// active one is DERIVED:
//
//   the ghost server's pack, if we are in a lobby that has one;
//   otherwise the Twitch channel this player is reading chat from;
//   otherwise nothing.
//
// The server wins while it applies, because the point of the lobby setting is
// that everyone sees the same pictures. But it only wins while we are actually
// in that lobby: leaving restores the player's own channel, and neither source
// can permanently disable the other.
// bForce: send even when nothing changed. Needed after a pipe reconnect - the
// set is the same one, but the launcher on the other end is a fresh connection
// that was never told about it. Without this the "already asked for" test below
// is the very thing that keeps the answer from being re-sent, and 7TV emotes
// stay dead until the player retypes the channel.
static void GhPresence_PushEmoteSource( bool bForce = false )
{
	// Derived, never assigned from the outside.
	const char *pszActive = s_szEmotePack[0] ? s_szEmotePack : s_szEmoteRoom;

	const bool bChanged = Q_strcmp(s_szEmoteActive, pszActive) != 0;
	if (!bChanged && !bForce)
		return;			// same set, already asked for

	if (bChanged)
	{
		Q_strncpy(s_szEmoteActive, pszActive, sizeof(s_szEmoteActive));

		// Смена канала - смена словаря. Раньше тут сбрасывался только список
		// «уже спрошено», а картинки прежнего канала оставались в реестре: слово,
		// которое на новом канале означает другой эмоут (или не означает ничего),
		// продолжало рисоваться старой картинкой до конца сессии.
		//
		// Через чат, а не напрямую: панели обязаны отпустить идентификаторы текстур
		// раньше, чем те будут удалены.
		CHudChat *pChat = (CHudChat *)GET_HUDELEMENT( CHudChat );
		if (pChat)
			pChat->GhDropChannelEmotes();
		else
			GhEmotes_ForgetAsked();
	}
	else
	{
		// Same set, fresh launcher connection. The pictures we hold are still the
		// right ones, so they stay: dropping them here blanked every picture in
		// the scrollback and re-uploaded every texture on each reconnect. What
		// died with the old pipe is the requests in flight on it, and forgetting
		// just those is how they get asked again. Answered misses are still true
		// of this set, so they stay retired instead of being re-asked - but only
		// once the set has proved it loaded. The old launcher answers every word
		// "miss" while its set is missing or failed to fetch, and restarting the
		// launcher is the player's fix for that, so then every word is re-asked.
		if (GhEmotes_HaveChannelEmotes())
			GhEmotes_ForgetUnanswered();
		else
			GhEmotes_ForgetAsked();
	}

	if (!s_szEmoteActive[0])
		return;			// nothing in force now; words stay words

	// Both handlers validate already; this is the last line before the pipe.
	if (!GhPresence_IsValidEmoteSource(s_szEmoteActive))
		return;

	if (!s_szSession[0])
	{
		// Тот же случай с другой стороны: набор пришёл сам - от канала или от
		// гост-сервера, - человек его не просил и тем более не поймёт, почему
		// у соседей картинки, а у него слова.
		GhChat_WarnNoLauncher();
		return;			// no launcher: emotes stay names, chat still works
	}

	char szLine[256];
	Q_snprintf(szLine, sizeof(szLine),
		"{\"v\":1,\"type\":\"emote.set\",\"session\":\"%s\",\"roomId\":\"%s\"}\n",
		s_szSession, s_szEmoteActive);
	GhChat_QueueOut(szLine);
	if (bChanged)		// a reconnect resend stays silent, see GhChat_ResumeAfterReconnect
		Msg("gh_emotes: asked the launcher for the %s 7TV set.\n",
			s_szEmotePack[0] ? "ghost server's" : "channel's");
}

// GhEmoteRoom: the Twitch channel id, forwarded by server.dll (which owns the
// IRC socket). This is what 7TV keys off - it rejects the channel login with a
// flat 404, so the numeric id from the ROOMSTATE tag is the only way in.
static void GhPresence_MsgEmoteRoom(bf_read& msg)
{
	char szRoom[40];
	msg.ReadString(szRoom, sizeof(szRoom));
	if (msg.IsOverflowed())
		return;

	// Digits only, like the launcher's ROOM_ID_RE: this id is sent to it as the
	// emote source, and a bad one drops the pipe. It comes from an IRC tag.
	if (Q_strlen(szRoom) > 20)
		return;
	for (const char *p = szRoom; *p; p++)
		if (*p < '0' || *p > '9')
			return;

	// A different channel is a different Twitch emote vocabulary: the same word
	// can be someone else's subscriber emote there. Cleared only on a real
	// change, so a repeated ROOMSTATE does not throw away what we know.
	if (Q_strcmp(s_szEmoteRoom, szRoom) != 0)
		GhTwitchEmotes_Forget();

	Q_strncpy(s_szEmoteRoom, szRoom, sizeof(s_szEmoteRoom));
	GhPresence_PushEmoteSource();
}

// GhEmoteTwitch: one "this word is that emote id" pairing, learned by server.dll
// from the message's own emotes tag.
//
// It arrives BEFORE the chat line it came from, so the word is already known to
// be an emote by the time the line is drawn - which is the whole reason the
// picture appears on the first sighting rather than the second.
static void GhPresence_MsgEmoteTwitch(bf_read& msg)
{
	char szCode[48], szId[GH_TWITCH_EMOTE_ID_MAX];
	msg.ReadString(szCode, sizeof(szCode));
	msg.ReadString(szId, sizeof(szId));
	if (msg.IsOverflowed())
		return;

	// Learns AND asks: the line that taught us this pairing is one message
	// behind, and waiting for the word to be drawn would show it as text exactly
	// once, every time. The asked list and the drawing height both live over
	// there, so the whole step does too.
	GhTwitchEmotes_LearnAndAsk(szCode, szId);
}

// GhEmotePack: the ghost server's emote pack, forwarded by server.dll from
// online packet type 14. Tagged by the host, because the three forms resolve
// through different 7TV endpoints. No Twitch chat is joined for it, so no
// foreign chat line appears on anyone's screen - only the artwork is shared.
//
// An EMPTY string is the lobby saying "no pack any more", which is how leaving
// a ghost server gives the player their own channel back.
static void GhPresence_MsgEmotePack(bf_read& msg)
{
	char szPack[40];
	msg.ReadString(szPack, sizeof(szPack));
	if (msg.IsOverflowed())
		return;

	// The host of a third-party ghost server chose this string, and it goes
	// into a launcher JSON line. Anything the launcher would reject counts as
	// "no pack", so the player's own channel stays in force.
	if (szPack[0] && !GhPresence_IsValidEmoteSource(szPack))
	{
		Warning("gh_emotes: the ghost server sent an unusable emote pack id; ignoring it.\n");
		szPack[0] = 0;
	}

	Q_strncpy(s_szEmotePack, szPack, sizeof(s_szEmotePack));
	GhPresence_PushEmoteSource();
}

static void GhPresence_MsgTimerState(bf_read& msg)
{
	bool bRunning = msg.ReadByte() != 0;
	bool bCompleted = msg.ReadByte() != 0;
	float flTicks = msg.ReadFloat();
	GhPresence_SetTimerState(bRunning, bCompleted, flTicks);
}

//-----------------------------------------------------------------------------
// Stream chat over the presence pipe.
//
// YouTube live chat is an HTTPS/JSON InnerTube endpoint behind a rolling
// continuation token, so the game cannot read it: no TLS, no HTTP client, no
// JSON parser. The launcher has all three, and a pipe to us already. So the
// game subscribes and the launcher pushes lines back.
//
//   -> {"v":1,"type":"chat.subscribe","session":"..","platform":"youtube","id":".."}
//   -> {"v":1,"type":"chat.unsubscribe","session":".."}
//   <- {"v":1,"type":"chat.line","platform":"youtube","nick":"..","text":".."}
//
// Twitch does NOT come through here - its IRC endpoint is plain text, so
// server.dll reads it directly. The two run independently and both land in the
// same chat, which is what makes showing them at once free.
//
// Until HLSR answers chat.subscribe this half is inert: it will subscribe and
// simply never receive anything.
//-----------------------------------------------------------------------------
// Copies the value of a "key":"value" pair out of a JSON line. Deliberately not
// a parser - the ack reader above already matches literally, and this only has
// to survive the two escapes a chat message can actually contain.
static bool GhChat_JsonField(const char* pszLine, const char* pszKey, char* pOut, int nOutSize)
{
	char szNeedle[32];
	Q_snprintf(szNeedle, sizeof(szNeedle), "\"%s\":\"", pszKey);
	const char* p = Q_strstr(pszLine, szNeedle);
	if (!p)
		return false;
	p += Q_strlen(szNeedle);

	int n = 0;
	while (*p && n < nOutSize - 1)
	{
		if (*p == '\\' && p[1])
		{
			p++;
			pOut[n++] = (*p == 'n') ? ' ' : *p;	// newlines would break the chat line
			p++;
			continue;
		}
		if (*p == '"')
			break;
		pOut[n++] = *p++;
	}
	pOut[n] = 0;
	return true;
}

// Main thread -> worker. The worker owns the pipe; nothing else may write to it.
static void GhChat_QueueOut(const char* pszJsonLine)
{
	AUTO_LOCK(s_Mutex);
	if (s_ChatOut.Count() >= GH_CHAT_MAX_PENDING)
	{
		// Not oldest-first any more. Now that the worker meters what it sends,
		// a flood can hold this queue at its limit for seconds, and blind
		// oldest-first would eventually throw away a subscription or an emote
		// source - one line that decides whether a whole chat works, dropped to
		// make room for one word nobody would have noticed missing.
		//
		// So the queue sheds what it can afford: an unanswered emote is asked
		// again the next time the word appears.
		int nVictim = -1;
		for (int i = 0; i < s_ChatOut.Count(); i++)
		{
			if (Q_strstr(s_ChatOut[i].Get(), "\"emote.resolve\"") != NULL)
			{
				nVictim = i;
				break;
			}
		}

		// The word this request was about goes back to "never asked". Without
		// this the shed request would retire that word for the whole session:
		// the asked list bounds how long a LINE waits, but not whether the word
		// is ever asked about again.
		if (nVictim >= 0)
		{
			char szName[48];		// same bound the rest of this file uses for a name
			if (GhChat_JsonField(s_ChatOut[nVictim].Get(), "name", szName, sizeof(szName)))
			{
				// A Twitch emote goes out as "tw:<id>", but the asked list holds the
				// WORD - it is marked before the word is turned into a pipe key.
				// Re-arming the key matched nothing and retired the word for good.
				const char *pszWord = GhTwitchEmotes_CodeForKey(szName);
				GhEmotes_ReArm(pszWord ? pszWord : szName);
			}
		}

		s_ChatOut.Remove(nVictim >= 0 ? nVictim : 0);
	}
	s_ChatOut.AddToTail(CUtlString(pszJsonLine));
}

// Worker -> main thread, called from the ack reader.
static void GhChat_QueueIn(const char* pszNick, const char* pszText,
	const char* pszBadge1, const char* pszBadge2)
{
	AUTO_LOCK(s_Mutex);
	// Oldest-first drop: a chat faster than we can print must not grow this
	// vector for the rest of the session.
	while (s_ChatIn.Count() >= GH_CHAT_MAX_PENDING)
		s_ChatIn.Remove(0);

	GhChatInLine line;
	Q_strncpy(line.nick, pszNick, sizeof(line.nick));
	Q_strncpy(line.text, pszText, sizeof(line.text));
	Q_strncpy(line.badge1, pszBadge1 ? pszBadge1 : "", sizeof(line.badge1));
	Q_strncpy(line.badge2, pszBadge2 ? pszBadge2 : "", sizeof(line.badge2));
	s_ChatIn.AddToTail(line);
}

//-----------------------------------------------------------------------------
// 7TV emotes.
//
// The game never names a URL: it asks about a WORD, and the launcher decides
// whether that word is an emote and what to fetch for it. Pixels come back as
// base64 RGBA on one line - which is why the inbound buffer above is so large.
//-----------------------------------------------------------------------------
struct GhEmoteInbound
{
	char name[48];
	int  wide;							// one frame
	int  tall;
	int  frames;						// 1 = still
	int  frameMs;
	CUtlVector<unsigned char> rgba;		// empty = a miss
};

static CUtlVector<GhEmoteInbound> s_EmoteIn;	// guarded by s_Mutex

// Answers (or requests) lost on the worker side, by pipe name. The word was
// marked "asked" before it went out and nothing would ever ask again, so a
// drop retired it for the session. The worker may not touch the asked list -
// it is main-thread state in gh_emotes - so it only records the name here and
// GhEmotesClient_Think re-arms it.
struct GhEmoteDropped
{
	char name[48];
};
static CUtlVector<GhEmoteDropped> s_EmoteDropped;	// guarded by s_Mutex
#define GH_EMOTE_MAX_DROPPED 256

// Caller holds s_Mutex.
static void GhEmotes_NoteDroppedLocked( const char *pszName )
{
	if ( !pszName || !pszName[0] )
		return;
	if ( s_EmoteDropped.Count() >= GH_EMOTE_MAX_DROPPED )
		s_EmoteDropped.Remove( 0 );
	const int n = s_EmoteDropped.AddToTail();
	Q_strncpy( s_EmoteDropped[n].name, pszName, sizeof( s_EmoteDropped[n].name ) );
}

// Worker: an outbound line that never reached the launcher. Only a resolve
// leaves a word waiting; everything else is rebuilt on reconnect.
static void GhEmotes_NoteDroppedResolve( const char *pszJsonLine )
{
	if ( !pszJsonLine || !Q_strstr( pszJsonLine, "\"emote.resolve\"" ) )
		return;
	char szName[48];
	if ( !GhChat_JsonField( pszJsonLine, "name", szName, sizeof( szName ) ) )
		return;
	AUTO_LOCK( s_Mutex );
	GhEmotes_NoteDroppedLocked( szName );
}

// Worker: an emote.resolve whose name only a launcher with wide names takes.
// Everything else - other lines, legacy names, Twitch "tw:" keys - is false.
static bool GhChat_IsWideResolve( const char *pszJsonLine )
{
	if ( !pszJsonLine || !Q_strstr( pszJsonLine, "\"emote.resolve\"" ) )
		return false;
	char szName[GH_EMOTE_NAME_MAX_BYTES + 1];
	if ( !GhChat_JsonField( pszJsonLine, "name", szName, sizeof( szName ) ) )
		return false;
	return GhEmoteName_Classify( szName ) != GH_EMOTE_NAME_LEGACY;
}

// Whether the launcher on the pipe right now said it takes wide emote names.
// Main thread: gh_emotes asks this before it sends any name outside the old
// ASCII set.
bool GhChat_LauncherTakesWideEmoteNames()
{
	return s_nLauncherEmoteNames >= GH_EMOTE_NAMES_WIDE;
}

static int GhBase64Value( char c )
{
	if ( c >= 'A' && c <= 'Z' ) return c - 'A';
	if ( c >= 'a' && c <= 'z' ) return c - 'a' + 26;
	if ( c >= '0' && c <= '9' ) return c - '0' + 52;
	if ( c == '+' ) return 62;
	if ( c == '/' ) return 63;
	return -1;		// padding and whitespace are simply skipped
}

// Small and self-contained: the SDK ships no base64 anywhere in the tree.
static bool GhBase64Decode( const char *pszIn, CUtlVector<unsigned char> &out, int nMaxBytes )
{
	out.RemoveAll();
	int nBits = 0, nAcc = 0;
	for ( const char *p = pszIn; *p; p++ )
	{
		const int v = GhBase64Value( *p );
		if ( v < 0 )
			continue;
		nAcc = ( nAcc << 6 ) | v;
		nBits += 6;
		if ( nBits >= 8 )
		{
			nBits -= 8;
			if ( out.Count() >= nMaxBytes )
				return false;
			out.AddToTail( (unsigned char)( ( nAcc >> nBits ) & 0xFF ) );
		}
	}
	return out.Count() > 0;
}

// Called from the emote layer when chat contains a word it has never seen.
// nPx is the height the chat will actually draw the image at, so the launcher
// can resample the artwork once, straight to that size, instead of shrinking it
// to a fixed 32 and letting the GPU shrink it again.
// Returns false when the request could not even be queued - no launcher, or no
// channel yet. The caller needs that: it is the difference between "wait for an
// answer" and "no answer is ever coming".
// The request itself, with no opinion about whether a 7TV set is in force.
//
// A Twitch emote id answers for itself: the launcher turns "tw:25" into a CDN
// address without needing any channel's emote set. Gating it on the set would
// mean a channel with no 7TV showed no native Twitch emotes either.
bool GhChat_RequestEmoteRaw( const char *pszKey, int nPx )
{
	if ( !pszKey || !pszKey[0] || !s_szSession[0] )
		return false;

	// The launcher validates this range and drops the connection on a bad value,
	// so it is clamped here rather than trusted.
	nPx = clamp( nPx, 8, 128 );

	char szLine[256];
	Q_snprintf( szLine, sizeof( szLine ),
		"{\"v\":1,\"type\":\"emote.resolve\",\"session\":\"%s\",\"name\":\"%s\",\"px\":%d}\n",
		s_szSession, pszKey, nPx );
	GhChat_QueueOut( szLine );
	return true;
}

bool GhChat_RequestEmote( const char *pszName, int nPx )
{
	if ( !s_szEmoteActive[0] )
		return false;			// no channel, so no 7TV vocabulary to ask against
	return GhChat_RequestEmoteRaw( pszName, nPx );
}

// Badges get their own slot-keyed inbox rather than a place in s_EmoteIn.
//
// s_EmoteIn is a bounded queue that DROPS when full, and that is correct for
// emotes: a dropped word is asked about again the next time it appears. Nothing
// ever re-requests a badge, so a badge lost to a 7TV flood would be lost for the
// session. Keyed by slot, so a re-push overwrites its own entry and five badges
// can never cost more than five entries.
struct GhBadgeInbound
{
	bool bPending;
	int wide;
	int tall;
	CUtlVector<unsigned char> rgba;
};
static GhBadgeInbound s_BadgeIn[GH_CHAT_BADGE_LAST + 1];		// guarded by s_Mutex

static void GhBadges_QueueIn( int nSlot, int nWide, int nTall, const char *pszRgbaB64 )
{
	if ( nSlot < GH_CHAT_BADGE_BROADCASTER || nSlot > GH_CHAT_BADGE_LAST )
		return;

	AUTO_LOCK( s_Mutex );
	GhBadgeInbound &b = s_BadgeIn[nSlot];
	b.rgba.RemoveAll();
	// Bounded by what the launcher may legitimately send: its decoder caps aspect
	// at 4:1, so a non-square badge at 64 tall can be up to 256 wide. Sizing this
	// to PX_MAX squared would truncate such a picture mid-decode.
	if ( !GhBase64Decode( pszRgbaB64, b.rgba, GH_BADGE_MAX_W * GH_BADGE_PX_MAX * 4 ) )
	{
		b.bPending = false;
		return;
	}
	b.wide = nWide;
	b.tall = nTall;
	b.bPending = true;
}

// Uploads must happen on the main thread: DrawSetTextureRGBA is not the worker's
// to call.
//
// Note what does NOT protect the first Twitch line here. The "emotes before
// chat" ordering next door sequences this against the drain of launcher-pushed
// YouTube lines; a Twitch line does not come through the pipe at all, it arrives
// as a GhostChat user message during network message processing and is not
// ordered against Update in any way. What actually keeps the first Twitch line
// honest is that the chat asks GhBadges_Have at message time and falls back to
// the coloured letter when the picture has not landed yet.
static void GhBadgesClient_Think()
{
	for ( int nSlot = GH_CHAT_BADGE_BROADCASTER; nSlot <= GH_CHAT_BADGE_LAST; nSlot++ )
	{
		int nWide = 0, nTall = 0;
		CUtlVector<unsigned char> rgba;
		{
			AUTO_LOCK( s_Mutex );
			GhBadgeInbound &b = s_BadgeIn[nSlot];
			if ( !b.bPending )
				continue;
			b.bPending = false;
			nWide = b.wide;
			nTall = b.tall;
			rgba.Swap( b.rgba );
		}

		// The mark is spent whether or not the upload works, and deliberately so.
		// Every reason Register can refuse is a property of these same bytes, so
		// retrying them would fail identically - once per frame, forever. The
		// real recovery path is the launcher: it re-pushes every badge on each
		// handshake, so a reconnect is what gets a second chance.
		if ( nWide > 0 && nTall > 0 && nWide <= GH_BADGE_MAX_W && nTall <= GH_BADGE_PX_MAX &&
			 rgba.Count() >= nWide * nTall * 4 )
		{
			GhBadges_Register( nSlot, rgba.Base(), nWide, nTall );
		}
	}
}

static void GhEmotes_QueueIn( const char *pszName, int nWide, int nTall, const char *pszRgbaB64 )
{
	AUTO_LOCK( s_Mutex );
	if ( s_EmoteIn.Count() >= GH_CHAT_MAX_PENDING )
	{
		// The launcher is ahead of us. The main thread re-arms the word, so it
		// is asked again the next time it appears.
		GhEmotes_NoteDroppedLocked( pszName );
		return;
	}

	const int nIndex = s_EmoteIn.AddToTail();
	GhEmoteInbound &e = s_EmoteIn[nIndex];
	Q_strncpy( e.name, pszName, sizeof( e.name ) );
	e.wide = nWide;
	e.tall = nTall;
	e.frames = 1;
	e.frameMs = 0;
	if ( pszRgbaB64 && pszRgbaB64[0] )
		GhBase64Decode( pszRgbaB64, e.rgba, GH_EMOTE_MAX_DIM * GH_EMOTE_MAX_DIM * 4 );
}

//-----------------------------------------------------------------------------
// Animated emotes arrive as several lines: a header naming the emote and its
// cadence, then one line per frame. They are assembled here into the single
// horizontal strip the registry wants.
//
// Several lines rather than one because the pixels do not fit otherwise: a wide
// emote at chat size is about 19 KiB of base64 per frame, and twelve of those is
// past any buffer worth putting on a thread stack. Per-frame lines also mean a
// dropped one costs that emote and nothing else.
//-----------------------------------------------------------------------------
struct GhEmotePending
{
	char name[48];
	int  wide;
	int  tall;
	int  frames;
	int  frameMs;
	int  received;
	double dStarted;					// for expiry; a header without frames must not stick
	CUtlVector<unsigned char> strip;	// frames * wide * tall * 4, filled in place
};

static CUtlVector<GhEmotePending *> s_EmotePending;		// guarded by s_Mutex

// A header that never gets its frames would otherwise hold a slot forever.
static const double GH_EMOTE_ASSEMBLY_TTL = 30.0;

static void GhEmotes_DropStale()
{
	const double dNow = Plat_FloatTime();
	for ( int i = s_EmotePending.Count() - 1; i >= 0; i-- )
	{
		if ( dNow - s_EmotePending[i]->dStarted > GH_EMOTE_ASSEMBLY_TTL )
		{
			delete s_EmotePending[i];
			s_EmotePending.Remove( i );
		}
	}
}

static void GhEmotes_BeginAnimated( const char *pszName, int nWide, int nTall, int nFrames, int nFrameMs )
{
	// Every number here came from another process, so the allocation is sized
	// only after all of them have been checked.
	if ( !pszName || !pszName[0] || nWide <= 0 || nTall <= 0 )
		return;
	if ( nWide > GH_EMOTE_MAX_DIM || nTall > GH_EMOTE_MAX_DIM )
		return;
	if ( nFrames < 2 || nFrames > GH_EMOTE_MAX_FRAMES || nFrameMs <= 0 )
		return;

	const int nBytes = nFrames * nWide * nTall * 4;
	if ( nBytes > GH_EMOTE_MAX_SHEETBYTES )
		return;

	AUTO_LOCK( s_Mutex );
	GhEmotes_DropStale();

	// A second header for the same name replaces the first: the launcher only
	// sends one when it is starting over.
	for ( int i = 0; i < s_EmotePending.Count(); i++ )
	{
		if ( Q_strcmp( s_EmotePending[i]->name, pszName ) == 0 )
		{
			delete s_EmotePending[i];
			s_EmotePending.Remove( i );
			break;
		}
	}

	if ( s_EmotePending.Count() >= GH_CHAT_MAX_PENDING )
	{
		GhEmotes_NoteDroppedLocked( pszName );	// re-armed on the main thread
		return;
	}

	GhEmotePending *p = new GhEmotePending;
	Q_strncpy( p->name, pszName, sizeof( p->name ) );
	p->wide = nWide;
	p->tall = nTall;
	p->frames = nFrames;
	p->frameMs = nFrameMs;
	p->received = 0;
	p->dStarted = Plat_FloatTime();
	p->strip.SetCount( nBytes );
	Q_memset( p->strip.Base(), 0, nBytes );
	s_EmotePending.AddToTail( p );
}

static void GhEmotes_AddFrame( const char *pszName, int nIndex, const char *pszRgbaB64 )
{
	AUTO_LOCK( s_Mutex );

	GhEmotePending *p = NULL;
	int nSlot = -1;
	for ( int i = 0; i < s_EmotePending.Count(); i++ )
	{
		if ( Q_strcmp( s_EmotePending[i]->name, pszName ) == 0 )
		{
			p = s_EmotePending[i];
			nSlot = i;
			break;
		}
	}
	if ( !p || nIndex < 0 || nIndex >= p->frames )
		return;			// a frame with no header, or out of range - ignored

	CUtlVector<unsigned char> frame;
	if ( !GhBase64Decode( pszRgbaB64, frame, GH_EMOTE_MAX_SHEETBYTES ) )
		return;

	const int nRowBytes = p->wide * 4;
	if ( frame.Count() < nRowBytes * p->tall )
		return;			// short frame: leave it transparent rather than read past

	// Copied row by row into its column of the strip.
	const int nStripRow = p->wide * p->frames * 4;
	for ( int y = 0; y < p->tall; y++ )
	{
		Q_memcpy( p->strip.Base() + y * nStripRow + nIndex * nRowBytes,
				  frame.Base() + y * nRowBytes,
				  nRowBytes );
	}

	if ( ++p->received < p->frames )
		return;			// still waiting on the rest

	// Complete: hand it to the same queue a still emote uses, and the main
	// thread registers it without needing to know it was assembled.
	if ( s_EmoteIn.Count() < GH_CHAT_MAX_PENDING )
	{
		const int nAt = s_EmoteIn.AddToTail();
		GhEmoteInbound &e = s_EmoteIn[nAt];
		Q_strncpy( e.name, p->name, sizeof( e.name ) );
		e.wide = p->wide;
		e.tall = p->tall;
		e.frames = p->frames;
		e.frameMs = p->frameMs;
		e.rgba.AddVectorToTail( p->strip );
	}
	else
	{
		GhEmotes_NoteDroppedLocked( p->name );	// re-armed on the main thread
	}

	delete p;
	s_EmotePending.Remove( nSlot );
}

// Main thread: hand whatever arrived to the registry.
static void GhEmotesClient_Think()
{
	CUtlVector<GhEmoteInbound> local;
	CUtlVector<GhEmoteDropped> dropped;
	{
		AUTO_LOCK( s_Mutex );
		if ( s_EmoteIn.Count() == 0 && s_EmoteDropped.Count() == 0 )
			return;
		dropped.AddVectorToTail( s_EmoteDropped );
		s_EmoteDropped.RemoveAll();
		local.AddVectorToTail( s_EmoteIn );
		s_EmoteIn.RemoveAll();
	}

	// Lost on the worker side: withdraw the "asked" mark so the word gets asked
	// again. ReArm only withdraws an UNANSWERED mark, so a real answer is kept.
	for ( int i = 0; i < dropped.Count(); i++ )
	{
		// The asked list holds the WORD; a Twitch request is keyed "tw:<id>".
		const char *pszWord = dropped[i].name;
		if ( !Q_strncmp( pszWord, GH_TWITCH_EMOTE_NS, GH_TWITCH_EMOTE_NS_LEN ) )
			pszWord = GhTwitchEmotes_CodeForKey( pszWord );
		if ( pszWord )
			GhEmotes_ReArm( pszWord );
	}

	for ( int i = 0; i < local.Count(); i++ )
	{
		const GhEmoteInbound &e = local[i];

		// A Twitch emote was asked for by id and comes back by id, but the chat
		// contains the WORD - so it is registered under the word. Everything
		// else is its own key already.
		const char *pszName = e.name;
		if ( !Q_strncmp( e.name, GH_TWITCH_EMOTE_NS, GH_TWITCH_EMOTE_NS_LEN ) )
		{
			pszName = GhTwitchEmotes_CodeForKey( e.name );
			if ( !pszName )
			{
				// The pairing is gone - the channel changed while this was in
				// flight. Nothing is waiting on the id itself, so there is
				// nothing to mark.
				continue;
			}
		}

		const int nFrames = ( e.frames > 1 ) ? e.frames : 1;
		if ( e.rgba.Count() >= nFrames * e.wide * e.tall * 4 && e.wide > 0 && e.tall > 0 )
		{
			// A refusal - name too long, dimensions too big, sheet over the cap,
			// registry full, surface said no - used to be discarded here, which
			// left anything holding a line for that word waiting on an answer
			// that had already arrived and been thrown away.
			if ( !GhEmotes_Register( pszName, e.rgba.Base(), e.wide, e.tall, nFrames, e.frameMs ) )
			{
				GhEmotes_MarkMiss( pszName );
				GhEmotes_TraceWord( "refused", pszName );
			}
			else if ( GhEmotes_TraceOn() )
			{
				char szSize[48];
				Q_snprintf( szSize, sizeof( szSize ), "%dx%d frames %d", e.wide, e.tall, nFrames );
				GhEmotes_TraceWord( "picture", pszName, szSize );
			}
		}
		else
		{
			GhEmotes_MarkMiss( pszName );		// not an emote: never ask again
			GhEmotes_TraceWord( "miss", pszName );
		}
	}
}

static void GhChatClient_Think()
{
	CUtlVector<GhChatInLine> local;
	{
		AUTO_LOCK(s_Mutex);
		if (s_ChatIn.Count() == 0)
			return;
		local.AddVectorToTail(s_ChatIn);
		s_ChatIn.RemoveAll();
	}

	CHudChat* pChat = (CHudChat*)GET_HUDELEMENT(CHudChat);
	if (!pChat)
		return;

	// Red [Y], the same shape Twitch lines get on the other path. The marker is
	// under the same switch, which lives in server.dll - read by reference so a
	// missing one just means "show it".
	static ConVarRef s_ChatPrefix("gh_chat_prefix");
	const bool bMark = !s_ChatPrefix.IsValid() || s_ChatPrefix.GetBool();

	char szMark[16] = "";
	if (bMark)
		Q_snprintf(szMark, sizeof(szMark), "%c%s[Y] ", COLOR_HEXCODE, GH_CHAT_HEX_YOUTUBE);

	for (int i = 0; i < local.Count(); i++)
	{
		// Имя значка в номер переводится ЗДЕСЬ, на главном потоке, где живёт
		// словарь gh_emotes. Значок без картинки (или с незнакомым именем)
		// просто не нарисуется - у YouTube запасной буквы нет, в отличие от Twitch.
		const int nSlot1 = GhBadges_SlotForName(local[i].badge1);
		const int nSlot2 = GhBadges_SlotForName(local[i].badge2);

		pChat->SetLineBadge(nSlot1, nSlot2);

		// Строка с YouTube: на ней действуют только его эмодзи. Эмоуты 7TV
		// принадлежат каналу Twitch и на чужой площадке не значат ничего - слово
		// из ютубовского чата, случайно совпавшее с чьим-то эмоутом, до этой
		// правки получало его картинку.
		pChat->SetLineSource(GH_CHAT_SOURCE_YOUTUBE);

		pChat->ChatPrintf(0, CHAT_FILTER_NONE, "%s%c%s%c: %s", szMark,
			COLOR_PLAYERNAME, local[i].nick, COLOR_NORMAL, local[i].text);
	}
}

//-----------------------------------------------------------------------------
// gh_chat_connect - one command, two very different paths.
//
// The command lives on the client because that is where the pipe is. Twitch is
// forwarded to server.dll, which owns the IRC socket; YouTube is handled right
// here. Neither cancels the other, so connecting to both shows both.
//-----------------------------------------------------------------------------
// A Twitch login is letters, digits and underscores, at most 25 of them. This is
// how a bare channel name is told apart from something meant to be a URL.
static bool GhChat_LooksLikeTwitchChannel(const char* pszText)
{
	const int nLen = Q_strlen(pszText);
	if (nLen < 1 || nLen > 25)
		return false;

	for (const char* p = pszText; *p; p++)
	{
		const char c = (char)tolower((unsigned char)*p);
		const bool bOk = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
		if (!bOk)
			return false;
	}
	return true;
}

static bool GhChat_ParseTwitchChannel(const char* pszUrl, char* pOut, int nOutSize)
{
	// A plain channel name is what people actually type, so take that first and
	// only fall back to picking one out of a URL.
	if (GhChat_LooksLikeTwitchChannel(pszUrl))
	{
		int i = 0;
		for (; pszUrl[i] && i < nOutSize - 1; i++)
			pOut[i] = (char)tolower((unsigned char)pszUrl[i]);
		pOut[i] = 0;
		return i > 0;
	}

	const char* p = Q_stristr(pszUrl, "twitch.tv/");
	if (!p)
		return false;
	p += Q_strlen("twitch.tv/");
	if (!Q_strnicmp(p, "popout/", 7))
		p += 7;

	// Same guard as the YouTube id below: stop at the first character a Twitch
	// login cannot contain, rather than at a hand-picked list of separators.
	// gh_chat_connect "https://twitch.tv/prolert" used to yield the channel
	// prolert" - quote included - and the JOIN then silently matched nothing.
	int n = 0;
	while (*p && n < nOutSize - 1)
	{
		const char c = (char)tolower((unsigned char)*p);
		const bool bOk = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
		if (!bOk)
			break;
		pOut[n++] = c;
		p++;
	}
	pOut[n] = 0;
	return n > 0 && Q_stricmp(pOut, "chat") != 0;
}

static bool GhChat_ParseYouTubeId(const char* pszUrl, char* pOut, int nOutSize)
{
	if (!Q_stristr(pszUrl, "youtube.com") && !Q_stristr(pszUrl, "youtu.be"))
		return false;

	// Three shapes carry the id: ?v=<id> (watch and popout chat), the short
	// youtu.be/<id> link and /live/<id>. The short link has no v= at all, so it
	// used to be refused outright.
	const char* p = Q_stristr(pszUrl, "youtu.be/");
	if (p)
		p += 9;
	else if ((p = Q_stristr(pszUrl, "v=")) != NULL)
		p += 2;
	else if ((p = Q_stristr(pszUrl, "/live/")) != NULL)
		p += 6;
	else
		return false;

	// Only the characters a video id is made of, and stop at the first one that
	// is not. Copying "everything up to & or end of string" swallowed whatever
	// the console left on the line - a trailing quote from gh_chat_connect "..."
	// was landing in the id. The launcher checks this field against the same
	// charset and DROPS THE PIPE on a bad one, so a stray quote there would take
	// the whole presence bridge down with it.
	int n = 0;
	while (*p && n < nOutSize - 1)
	{
		const char c = *p;
		const bool bOk = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
						 (c >= '0' && c <= '9') || c == '_' || c == '-';
		if (!bOk)
			break;
		pOut[n++] = c;
		p++;
	}
	pOut[n] = 0;

	// The launcher wants 5..32 of them; anything shorter is not an id, it is
	// whatever was left over after "v=".
	return n >= 5;
}

// The launcher serves chat.subscribe now, so this is on.
//
// Deliberately NOT archived, and that is the whole reason it changed shape: it
// used to default to 0 with FCVAR_ARCHIVE, which means every player who has run
// the mod since it existed has "gh_chat_youtube 0" sitting in their config.cfg.
// An archived convar's stored value always wins, so flipping the default alone
// would have reached nobody. Without the flag the shipped default reaches
// everyone, and anyone who wants it off puts it in autoexec.cfg.
//
// Safe against an older launcher too: a build that does not know chat.subscribe
// answers UNKNOWN_TYPE, which is fatal to the pipe - but every launcher that
// ships with this mod parses the type and simply ignores what it cannot serve.
static ConVar gh_chat_youtube("gh_chat_youtube", "1", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Read YouTube live chat through the launcher. Needs an HLSR build that serves chat.subscribe; on one that does not, the request is simply ignored.");

// Returns false when nothing was sent, so the caller does not announce a request
// that never left.
static bool GhChat_SubscribeYouTube(const char* pszId)
{
	Q_strncpy(s_szYouTubeId, pszId, sizeof(s_szYouTubeId));

	if (!gh_chat_youtube.GetBool())
	{
		Warning("gh_chat: YouTube is off (gh_chat_youtube 0).\n");
		return false;
	}

	char szLine[256];
	Q_snprintf(szLine, sizeof(szLine),
		"{\"v\":1,\"type\":\"chat.subscribe\",\"session\":\"%s\",\"platform\":\"youtube\",\"id\":\"%s\"}\n",
		s_szSession, s_szYouTubeId);
	GhChat_QueueOut(szLine);
	return true;
}

//-----------------------------------------------------------------------------
// gh_chat 0 does not merely hide the chat - it stops the work on both sides.
//
// Muting the display while the reader kept its socket open and the launcher kept
// polling YouTube meant "off" still cost a thread here and HTTP traffic there.
// Now 0 tears both down and 1 brings them back from the remembered channel/video,
// so turning it off is genuinely free and turning it on needs no re-typing.
//
// The presence bridge itself is deliberately NOT touched: it also carries Discord
// presence and the timer state, which have nothing to do with chat.
//-----------------------------------------------------------------------------
static void GhChat_OnToggle(IConVar* var, const char* pOldValue, float flOldValue);

// Default 0: chat is opt-in. It costs nothing until a channel is connected, but
// the one thing it can cost is a frame - a new emote's pixels go to the GPU on
// the main thread the first time it appears - and a speedrun mod should not
// spend that on someone who never asked for chat.
static ConVar gh_chat("gh_chat", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Show the connected stream chats. 0 also stops the Twitch reader and tells the launcher to stop polling YouTube.",
	GhChat_OnToggle);

static void GhChat_StopAll()
{
	engine->ServerCmd("_gh_chat_twitch \n");	// empty channel = stop the reader

	if (s_szYouTubeId[0] && s_szSession[0])
	{
		char szLine[128];
		Q_snprintf(szLine, sizeof(szLine),
			"{\"v\":1,\"type\":\"chat.unsubscribe\",\"session\":\"%s\"}\n", s_szSession);
		GhChat_QueueOut(szLine);
	}

	// Anything already in flight is dropped - it would otherwise appear the
	// moment the chat is switched back on, minutes later and out of context.
	AUTO_LOCK(s_Mutex);
	s_ChatIn.RemoveAll();
}

static void GhChat_ResumeAll()
{
	if (s_szTwitchChannel[0])
	{
		char szCmd[128];
		Q_snprintf(szCmd, sizeof(szCmd), "_gh_chat_twitch %s\n", s_szTwitchChannel);
		engine->ServerCmd(szCmd);
	}
	if (s_szYouTubeId[0] && s_szSession[0])
		GhChat_SubscribeYouTube(s_szYouTubeId);
}

//-----------------------------------------------------------------------------
// Rebuild what the launcher forgot when the pipe went down.
//
// Everything the launcher knows about this session lives in its memory of one
// connection: which video to poll, which 7TV set to resolve names against. A
// dropped pipe erases all of it, and the game used to say nothing - so YouTube
// stayed silent until the player retyped the URL, while Twitch went on working
// because its reader is IRC in server.dll and never used this pipe at all.
//
// Silent on purpose: a reconnect the player never noticed should not announce
// itself, and re-subscribing is not a new connection to report.
//-----------------------------------------------------------------------------
static void GhChat_ResumeAfterReconnect()
{
	if (ThreadInterlockedExchange(&s_nPipeFresh, 0) == 0)
		return;

	if (!s_szSession[0])
		return;

	if (s_szEmoteActive[0])
		GhPresence_PushEmoteSource( true /*bForce*/ );

	// Guarded rather than left to the subscribe call, which would warn on the
	// console about a choice the player made long ago.
	if (s_szYouTubeId[0] && gh_chat.GetBool() && gh_chat_youtube.GetBool())
		GhChat_SubscribeYouTube(s_szYouTubeId);
}

//-----------------------------------------------------------------------------
// Rejoin the channel the player was last in, once per launch.
//
// It cannot happen at startup: the reader lives in server.dll and is started by
// a ServerCmd, which needs a server to send to. So this waits for a level and
// then fires exactly once - the flag is what keeps it from reconnecting every
// frame, and from fighting a manual gh_chat_disconnect afterwards.
//-----------------------------------------------------------------------------
static void GhChat_ResumeSaved()
{
	static bool s_bTried = false;
	if (s_bTried)
		return;

	if (!engine->IsInGame())
		return;			// nothing to send a ServerCmd to yet

	s_bTried = true;

	const char* pszSaved = gh_chat_channel.GetString();
	if (!pszSaved || !pszSaved[0])
		return;
	if (!gh_chat.GetBool())
		return;			// chat is off; do not turn it back on behind the player
	if (s_szTwitchChannel[0])
		return;			// already connected this session

	Q_strncpy(s_szTwitchChannel, pszSaved, sizeof(s_szTwitchChannel));

	char szCmd[128];
	Q_snprintf(szCmd, sizeof(szCmd), "_gh_chat_twitch %s\n", s_szTwitchChannel);
	engine->ServerCmd(szCmd);
	Msg("gh_chat: reconnecting to \"%s\" (remembered from last time; gh_chat_disconnect forgets it).\n",
		s_szTwitchChannel);

	// The same once-only hint gh_chat_connect gives: this is the player's stream
	// chat coming back on. Said here rather than left to the channel's emote set
	// arriving, which says nothing while a ghost server's pack is in force.
	GhChat_WarnNoLauncher();
}

static void GhChat_OnToggle(IConVar* var, const char* pOldValue, float flOldValue)
{
	if (gh_chat.GetBool())
		GhChat_ResumeAll();
	else
		GhChat_StopAll();
}

//-----------------------------------------------------------------------------
// «Лаунчера нет» - один раз за сессию, и только когда это правда мешает.
//
// Возвращает true, если лаунчера нет. Печатается и в консоль, и в сам чат:
// человек в этот момент смотрит именно в чат, а строку в консоли легко не
// заметить. Один раз - потому что иначе это была бы строка на каждое слово,
// которое не стало картинкой.
//
// И только тем, у кого стрим-чат включён (владелец, 2026-10-30): gh_chat 1 и
// канал Twitch или видео YouTube, подключённые или подключаемые. Пак эмоутов
// гост-сервера сам по себе - не повод: его игрок не просил. Отказ ничего не
// тратит, так что подсказка придёт один раз, когда чат включат
// (GhChat_ShouldHintNoLauncher, gh_chatsource.h).
//-----------------------------------------------------------------------------
static bool GhChat_WarnNoLauncher()
{
	if (s_szSession[0])
		return false;			// лаунчер на месте, говорить не о чем

	static bool s_bTold = false;
	if (!GhChat_ShouldHintNoLauncher(false, s_bTold, gh_chat.GetBool(),
			s_szTwitchChannel[0] != 0, s_szYouTubeId[0] != 0))
		return true;
	s_bTold = true;

	Warning("gh_chat: HLSR launcher is not attached - the chat will work, the pictures will not.\n"
			"  Emotes, YouTube emoji and role badges are fetched over HTTPS, and this DLL has\n"
			"  neither TLS nor an HTTP client: the launcher fetches them and passes the pixels in.\n"
			"  Emote names will simply stay as text.\n"
			"  Get it at https://hlsr.pro - then launch the game from there.\n");

	CHudChat* pChat = (CHudChat*)GET_HUDELEMENT(CHudChat);
	if (pChat)
	{
		pChat->ChatPrintf(0, CHAT_FILTER_NONE,
			"Chat works, but emotes need the HLSR launcher - the game cannot download pictures itself.");
		pChat->ChatPrintf(0, CHAT_FILTER_NONE,
			"Get it at hlsr.pro and start the game from there.");
	}
	return true;
}

CON_COMMAND(gh_chat_connect, "Show a live chat in game. Takes a Twitch channel, or the chat URL from your browser in quotes; Twitch and YouTube can be connected at the same time.")
{
	if (args.ArgC() < 2)
	{
		Msg("Usage: gh_chat_connect <twitch channel, or a chat url in quotes>\n"
			"  gh_chat_connect prolert\n"
			"  gh_chat_connect \"https://www.twitch.tv/popout/<channel>/chat?popout=\"\n"
			"  gh_chat_connect \"https://www.youtube.com/live_chat?is_popout=1&v=<videoId>\"\n"
			"A URL needs the quotes: without them the console drops everything from // on.\n"
			"Connecting one does not disconnect the other.\n");
		return;
	}

	// ArgS, not Arg(1): the tokenizer breaks on ':' and would split a URL. But it
	// is the raw remainder of the line, quotes and trailing spaces included, so
	// gh_chat_connect "prolert" - the way binds and configs write it - was
	// rejected. Trimmed, and one surrounding pair of quotes dropped.
	char szArg[512];		// CCommand's own COMMAND_MAX_LENGTH, which is private
	Q_strncpy(szArg, args.ArgS(), sizeof(szArg));
	char* pszUrl = szArg;
	while (*pszUrl && isspace((unsigned char)*pszUrl))
		pszUrl++;
	int nArgLen = Q_strlen(pszUrl);
	while (nArgLen > 0 && isspace((unsigned char)pszUrl[nArgLen - 1]))
		pszUrl[--nArgLen] = 0;
	if (nArgLen >= 2 && pszUrl[0] == '"' && pszUrl[nArgLen - 1] == '"')
	{
		pszUrl[nArgLen - 1] = 0;
		pszUrl++;
	}

	// Parsed BEFORE gh_chat is touched: turning it on resumes the remembered
	// targets, and it has to know which one this command is about to replace.
	char szId[64];
	const bool bTwitch = GhChat_ParseTwitchChannel(pszUrl, szId, sizeof(szId));
	const bool bYouTube = !bTwitch && GhChat_ParseYouTubeId(pszUrl, szId, sizeof(szId));
	if (!bTwitch && !bYouTube)
	{
		// An unquoted URL arrives as "https:" alone: the console reads // as the
		// start of a comment and drops the rest before this command ever runs, so
		// there is nothing left to put back together. Say what happened.
		if (!Q_stricmp(pszUrl, "https:") || !Q_stricmp(pszUrl, "http:"))
		{
			Warning("gh_chat_connect: the console cut the URL at // - put it in quotes:\n"
					"  gh_chat_connect \"https://www.twitch.tv/popout/<channel>/chat?popout=\"\n");
			return;
		}
		Warning("gh_chat_connect: that is neither a twitch channel name nor a chat URL.\n"
				"  Try just the channel: gh_chat_connect prolert\n");
		return;
	}

	// Connecting is an explicit request, so it turns the chat back on rather than
	// silently doing nothing because gh_chat happens to be 0.
	if (!gh_chat.GetBool())
	{
		// The one being replaced is forgotten first. Resumed, it would start the
		// old channel's reader only for the line below to restart it - and the
		// server joins that half-connected thread on the main thread to do so.
		if (bTwitch)
			s_szTwitchChannel[0] = 0;
		else if (s_szSession[0])	// no launcher: the YouTube branch refuses, keep the old id
			s_szYouTubeId[0] = 0;
		gh_chat.SetValue(1);		// still resumes the OTHER platform, as before
	}

	if (bTwitch)
	{
		// server.dll owns the IRC socket - Twitch speaks plain text, so it needs
		// nothing from the launcher. Remembered here so gh_chat 1 can resume it.
		Q_strncpy(s_szTwitchChannel, szId, sizeof(s_szTwitchChannel));
		gh_chat_channel.SetValue(szId);		// so the next launch comes back here

		char szCmd[128];
		Q_snprintf(szCmd, sizeof(szCmd), "_gh_chat_twitch %s\n", szId);
		engine->ServerCmd(szCmd);

		// Twitch подключается и без лаунчера - IRC это обычный текст, и читает
		// его server.dll. А вот КАРТИНКИ без лаунчера взять неоткуда: в игре нет
		// ни TLS, ни HTTP-клиента, и за ними ходит он.
		//
		// Без этой строки человек видел бы работающий чат, в котором эмоуты
		// навсегда остаются словами, и никакого объяснения. Молчание тут хуже
		// отказа: отказ хотя бы понятен.
		GhChat_WarnNoLauncher();
		return;
	}

	if (bYouTube)
	{
		if (!s_szSession[0])
		{
			// The bridge is the only way to reach YouTube: its live chat is an
			// HTTPS/JSON endpoint and this DLL has neither. Say so in the chat as
			// well as the console - the player is looking at the chat right now,
			// and a console line is easy to miss.
			Warning("gh_chat_connect: YouTube needs the HLSR launcher, and the game was not started through it.\n"
					"  YouTube live chat is an HTTPS/JSON endpoint; the game has no TLS and no HTTP client,\n"
					"  so the launcher has to fetch it and pass it in.\n"
					"  Get it at https://hlsr.pro - then launch the game from there.\n"
					"  Twitch needs none of this and works right now.\n");

			CHudChat* pChat = (CHudChat*)GET_HUDELEMENT(CHudChat);
			if (pChat)
			{
				pChat->ChatPrintf(0, CHAT_FILTER_NONE,
					"YouTube chat needs the HLSR launcher - get it at hlsr.pro and start the game from there.");
				pChat->ChatPrintf(0, CHAT_FILTER_NONE,
					"Twitch works without it: gh_chat_connect <twitch chat url>");
			}
			return;
		}
		// Reports what actually happened. This used to print "asked the launcher"
		// unconditionally, including when the request had just been refused two
		// lines earlier because gh_chat_youtube is 0 - two contradictory lines in
		// a row.
		if (GhChat_SubscribeYouTube(szId))
		{
			Msg("gh_chat_connect: youtube video \"%s\" - asked the launcher for it.\n"
				"  Nothing will arrive until HLSR serves chat.subscribe.\n", szId);
		}
	}
}

CON_COMMAND(gh_chat_disconnect, "Stop showing a stream chat: gh_chat_disconnect [twitch|youtube|all]")
{
	const char* pszWhat = (args.ArgC() >= 2) ? args.Arg(1) : "all";
	const bool bAll = !Q_stricmp(pszWhat, "all");

	if (bAll || !Q_stricmp(pszWhat, "twitch"))
	{
		engine->ServerCmd("_gh_chat_twitch \n");	// empty channel = stop
		s_szTwitchChannel[0] = 0;					// forget it: this is not a mute
		gh_chat_channel.SetValue("");				// and do not come back to it either
		// Only this player's own channel. A lobby pack is not ours to drop:
		// disconnecting a Twitch chat must not change what everyone else sees.
		s_szEmoteRoom[0] = 0;
		GhPresence_PushEmoteSource();

		// The emotes belonged to that channel: give the memory back. Pictures
		// already in the scrollback disappear, which is the honest outcome -
		// their textures are the memory being freed.
		CHudChat* pChatPanel = (CHudChat*)GET_HUDELEMENT(CHudChat);
		if (pChatPanel)
			pChatPanel->GhDropEmoteImages();
	}

	if (bAll || !Q_stricmp(pszWhat, "youtube"))
	{
		if (s_szYouTubeId[0])
		{
			char szLine[128];
			Q_snprintf(szLine, sizeof(szLine),
				"{\"v\":1,\"type\":\"chat.unsubscribe\",\"session\":\"%s\"}\n", s_szSession);
			GhChat_QueueOut(szLine);
			s_szYouTubeId[0] = 0;
		}
	}

	Msg("gh_chat: disconnected (%s).\n", bAll ? "all" : pszWhat);
}

//-----------------------------------------------------------------------------
// Frame side: publishes the snapshot, prints the one console line.
//-----------------------------------------------------------------------------

class CGhPresenceSystem : public CAutoGameSystemPerFrame
{
public:
	CGhPresenceSystem() : CAutoGameSystemPerFrame("GhPresenceSystem")
	{
		m_bEnabled = false;
	}

	virtual bool Init()
	{
		// Hooked even when the bridge is off: the server sends the message
		// either way, and an unhooked user message is just console noise.
		usermessages->HookMessage("GhTimerState", GhPresence_MsgTimerState);
		usermessages->HookMessage("GhEmoteRoom", GhPresence_MsgEmoteRoom);
		usermessages->HookMessage("GhEmotePack", GhPresence_MsgEmotePack);
		usermessages->HookMessage("GhEmoteTwitch", GhPresence_MsgEmoteTwitch);

		m_bEnabled = GhPresence_ReadEnvironment();
		if (!m_bEnabled)
			return true;	// launched outside the launcher - stay inert

		s_bThreadRun = 1;
		s_PresenceThread = CreateSimpleThread(GhPresenceWorker, NULL);
		if (!s_PresenceThread)
			s_bThreadRun = 0;
		return true;
	}

	virtual void Shutdown()
	{
		s_bThreadRun = 0;
		GhJoinWorker(s_PresenceThread, true);
	}

	virtual void Update(float frametime)
	{
		// Chat lines are drained before the enabled check: printing them touches
		// only the HUD, and a muted presence bridge should not silently swallow
		// what the launcher already pushed.
		// Emotes BEFORE chat, and the order matters. The launcher sends a
		// YouTube emoji's pixels ahead of the line that contains it, precisely so
		// the picture exists by the time the line is drawn. Draining chat first
		// would print the line one frame before registering the emoji, and the
		// shortcut would show as text on its first appearance every time.
		GhEmotesClient_Think();
		GhBadgesClient_Think();
		GhChatClient_Think();
		GhChat_ResumeSaved();
		GhChat_ResumeAfterReconnect();

		if (!m_bEnabled)
			return;

		// Collect what the worker reports. Only the moment the state CHANGES is
		// recorded here; whether it is worth telling the player is decided below,
		// once it has held long enough to mean something.
		const double dLauncherNow = Plat_FloatTime();
		if (ThreadInterlockedExchange(&s_nAnnounceConnected, 0) != 0)
		{
			// The console line is the connection log and stays per connection.
			Msg("Connected to Discord.\n");
		}
		// The link, not Discord. Only the last transition since the previous
		// frame counts, so up-then-lost within a stall ends as lost and
		// lost-then-up (a quick reconnect) ends as up.
		const long nLinkEvent = ThreadInterlockedExchange(&s_nLinkEvent, GH_LINK_EVENT_NONE);
		if (nLinkEvent == GH_LINK_EVENT_UP && s_bLauncherLost)
		{
			s_bLauncherLost = false;
			s_dLauncherStateSince = dLauncherNow;
		}
		else if (nLinkEvent == GH_LINK_EVENT_LOST && !s_bLauncherLost)
		{
			s_bLauncherLost = true;
			s_dLauncherStateSince = dLauncherNow;
		}

		// Say something only when the reported state disagrees with what the
		// player was told AND has stayed that way. The two settle times differ on
		// purpose: a loss is worth reporting quickly, a recovery only once it
		// looks real, so a pipe cycling every second never gets to announce
		// anything after the first message.
		if (s_bLauncherLost != s_bToldLauncherLost)
		{
			const double dHeld = dLauncherNow - s_dLauncherStateSince;
			const double dNeed = s_bLauncherLost ? GH_LAUNCHER_LOST_SETTLE : GH_LAUNCHER_BACK_SETTLE;
			if (dHeld >= dNeed)
			{
				s_bToldLauncherLost = s_bLauncherLost;
				CHudChat* pChat = (CHudChat*)GET_HUDELEMENT(CHudChat);

				if (s_bToldLauncherLost)
				{
					// In chat as well as the console: the console is not where
					// somebody mid-run is looking, and the symptom otherwise is
					// just pictures quietly stopping.
					// Three causes look identical from here, and the message used
					// to name only the first two: the launcher was closed, it
					// crashed, or it is too old to speak this bridge. The third
					// one flaps - connect, fail, reconnect - and sent somebody
					// hunting a crash that never happened.
					Warning("gh_chat: no working link to the HLSR launcher - emotes, emoji and badges\n"
							"  will not load. It is closed, it crashed, or it is older than this build\n"
							"  of the mod. The chat text itself keeps working and the run is unaffected.\n");
					if (pChat)
					{
						pChat->ChatPrintf(0, CHAT_FILTER_NONE,
							"No link to the HLSR launcher - emotes and badges will not load.");
						pChat->ChatPrintf(0, CHAT_FILTER_NONE,
							"Chat still works and your run is fine. Check the launcher is running and up to date.");
					}
				}
				else if (pChat)
				{
					pChat->ChatPrintf(0, CHAT_FILTER_NONE, "HLSR launcher is back - pictures will load again.");
				}
			}
		}

		double dNow = Plat_FloatTime();

		char szMap[72];
		GhPresence_NormaliseMap(engine->GetLevelName(), szMap, sizeof(szMap));

		int nElapsedMs = -1;
		if (s_bTimerKnown && gpGlobals->interval_per_tick > 0.0f) {
			float flSeconds = s_flTimerTicks * gpGlobals->interval_per_tick;
			if (flSeconds < 0.0f) flSeconds = 0.0f;
			nElapsedMs = (int)(flSeconds * 1000.0f);
		}

		AUTO_LOCK(s_Mutex);
		s_Snapshot.bInGame = engine->IsInGame();
		s_Snapshot.bMenu = engine->IsLevelMainMenuBackground();
		Q_strncpy(s_Snapshot.szMap, szMap, sizeof(s_Snapshot.szMap));
		s_Snapshot.nFps = GhPresence_FpsMax();
		s_Snapshot.bTimerRunning = s_bTimerRunning;
		s_Snapshot.bTimerCompleted = s_bTimerCompleted;
		s_Snapshot.nElapsedMs = nElapsedMs;
		s_Snapshot.dStamp = dNow;
	}

	// A new level means a new run context: the previous timer reading says
	// nothing about this map, and carrying it over is exactly how a finish
	// picture would leak onto the wrong map.
	virtual void LevelInitPreEntity()
	{
		s_bTimerRunning = false;
		s_bTimerCompleted = false;
		s_flTimerTicks = 0.0f;
		s_bTimerKnown = false;
	}

private:
	bool	m_bEnabled;
};

static CGhPresenceSystem s_GhPresenceSystem;

bool GhPresence_GetLauncherEpisodes(bool& bOutEp1, bool& bOutEp2)
{
	if (!s_nLauncherEpKnown)
		return false;
	bOutEp1 = (s_nLauncherEp1 != 0);
	bOutEp2 = (s_nLauncherEp1 != 0) && (s_nLauncherEp2 != 0);
	return true;
}

bool GhPresence_CanSwitchEpisode()
{
	return s_nLauncherEpCanSwitch != 0 && s_szSession[0] != 0;
}

bool GhPresence_RequestEpisodeSwitch(const char* pszTarget)
{
	if (!pszTarget || !pszTarget[0])
		return false;
	if (Q_strcmp(pszTarget, "hl2") != 0 && Q_strcmp(pszTarget, "ep1") != 0 && Q_strcmp(pszTarget, "ep2") != 0)
		return false;
	if (!GhPresence_CanSwitchEpisode())
		return false;

	ThreadInterlockedExchange(&s_nLauncherEpSwitchAck, 0);
	char szLine[256];
	Q_snprintf(szLine, sizeof(szLine),
		"{\"v\":1,\"type\":\"episode.switch\",\"session\":\"%s\",\"target\":\"%s\"}\n",
		s_szSession, pszTarget);
	GhChat_QueueOut(szLine);
	return true;
}

bool GhPresence_ConsumeEpisodeSwitchingAck()
{
	return ThreadInterlockedExchange(&s_nLauncherEpSwitchAck, 0) != 0;
}

#else // !WIN32

void GhPresence_SetTimerState(bool, bool, float) {}
bool GhPresence_TimerRunning() { return false; }
bool GhPresence_GetLauncherEpisodes(bool&, bool&) { return false; }
bool GhPresence_CanSwitchEpisode() { return false; }
bool GhPresence_RequestEpisodeSwitch(const char*) { return false; }
bool GhPresence_ConsumeEpisodeSwitchingAck() { return false; }

#endif // WIN32
