//=============================================================================
// gh_chatbridge - see gh_chatbridge.h for what this is.
//
// Shape is deliberately the same as gh_lsmirror.cpp: one detached worker owning
// the socket, a mutex-guarded handoff, and all game-facing work done on the main
// thread from Think(). Nothing here touches an entity or a usermessage off-thread.
//=============================================================================
#include "cbase.h"
#include "gh_chatbridge.h"
#include "GhostOnlineEngine.h"
#include "gh_chatsource.h"
#include "tier0/threadtools.h"

#pragma warning(push)
#pragma warning(disable: 4005)	// macro redefinition (the SDK redefines windows macros)
#ifdef WIN32
#include <winsock2.h>	// must precede windows.h
#include <ws2tcpip.h>	// getaddrinfo
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
#endif
#pragma warning(pop)

#include "tier0/memdbgon.h"

#ifdef WIN32

#define GH_CHAT_MAX_QUEUE     64	// dropped oldest-first; a busy chat must not grow unbounded
#define GH_CHAT_MAX_NICK      32
#define GH_CHAT_MAX_TEXT     256

// gh_chat itself lives on the CLIENT, next to gh_chat_connect, which remembers
// the channel and drives this reader through _gh_chat_twitch. Declaring it here
// as well would register a second convar of the same name in a second DLL,
// which Source resolves by silently linking them as parent/child with unmerged
// flags.
// Read on the client too, by reference, to decide whether to draw the marker -
// it is a display switch and nothing more. It deliberately does NOT change what
// a line is: the source field still says Twitch, so the chat ping keeps using
// gh_chat_sound_stream.
static ConVar gh_chat_prefix("gh_chat_prefix", "1", FCVAR_ARCHIVE,
	"Tag Twitch chat lines with a purple [T] marker.");

//-----------------------------------------------------------------------------
// State shared with the worker
//-----------------------------------------------------------------------------
struct GhChatLine
{
	char nick[GH_CHAT_MAX_NICK];
	char text[GH_CHAT_MAX_TEXT];
	int  badge;			// GH_CHAT_BADGE_*, from the "badges" tag
	bool bFirst;		// first message this person has sent in the channel
};

static CThreadMutex s_Mutex;
static CUtlVector<GhChatLine> s_Queue;	// guarded by s_Mutex

// Bumped on every stop and never reset. A worker runs only while the number it
// was started with is current. The old shared run flag was set back to 1 by the
// next start, so a worker that outlived its join timeout came back to life next
// to the new one and every chat line appeared twice.
static CInterlockedInt s_nGen;
static CInterlockedInt s_bConnected;

static inline bool GhChat_Alive(int nMyGen)
{
	return s_nGen == nMyGen;
}

static char s_szChannel[64] = "";		// twitch channel, lowercase, no '#'; written under s_Mutex
// Whether "connected to" has been printed for that channel. ROOMSTATE comes
// again on every reconnect and on every room setting change, and only the
// first one is news.
static bool s_bAnnounced = false;		// guarded by s_Mutex
static ThreadHandle_t s_hThread = NULL;

//-----------------------------------------------------------------------------
// Socket helpers
//-----------------------------------------------------------------------------
static SOCKET GhChat_Connect(const char* pszHost, const char* pszPort, int timeoutMs, int nMyGen)
{
	addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;

	addrinfo* pRes = NULL;
	if (getaddrinfo(pszHost, pszPort, &hints, &pRes) != 0 || !pRes)
		return INVALID_SOCKET;

	// The lookup itself cannot be interrupted. A stop that arrived meanwhile is
	// honoured the moment it returns.
	if (!GhChat_Alive(nMyGen))
	{
		freeaddrinfo(pRes);
		return INVALID_SOCKET;
	}

	SOCKET sock = socket(pRes->ai_family, pRes->ai_socktype, pRes->ai_protocol);
	if (sock == INVALID_SOCKET)
	{
		freeaddrinfo(pRes);
		return INVALID_SOCKET;
	}

	u_long nb = 1;
	ioctlsocket(sock, FIONBIO, &nb);
	connect(sock, pRes->ai_addr, (int)pRes->ai_addrlen);
	freeaddrinfo(pRes);

	// Waited in short slices, checking for a stop between them: GhChat_Disconnect
	// runs on the main thread, and one 4 s select here froze the game for all of
	// it. The except set is how Winsock reports a refused connect - with only the
	// write set, a refusal sat out the full timeout.
	int nLeft = timeoutMs;
	for (;;)
	{
		if (!GhChat_Alive(nMyGen))
		{
			closesocket(sock);
			return INVALID_SOCKET;
		}

		const int nSlice = (nLeft < 100) ? nLeft : 100;
		fd_set wfds; FD_ZERO(&wfds); FD_SET(sock, &wfds);
		fd_set efds; FD_ZERO(&efds); FD_SET(sock, &efds);
		timeval tv; tv.tv_sec = 0; tv.tv_usec = nSlice * 1000;
		const int r = select(0, NULL, &wfds, &efds, &tv);
		if (r > 0 && FD_ISSET(sock, &wfds) && !FD_ISSET(sock, &efds))
			break;			// connected

		nLeft -= nSlice;
		if (r != 0 || nLeft <= 0)
		{
			closesocket(sock);
			return INVALID_SOCKET;
		}
	}

	nb = 0;
	ioctlsocket(sock, FIONBIO, &nb);	// blocking from here; reads are select-gated
	return sock;
}

static bool GhChat_SendLine(SOCKET sock, const char* pszLine)
{
	return send(sock, pszLine, Q_strlen(pszLine), 0) > 0;
}

static void GhChat_Push(const char* pszNick, const char* pszText, int nBadge, bool bFirst, int nMyGen)
{
	AUTO_LOCK(s_Mutex);
	if (!GhChat_Alive(nMyGen))
		return;			// a stopped reader: its lines belong to nobody now

	// Oldest-first drop: a chat faster than the game can print it must not
	// balloon this vector for the rest of the session.
	while (s_Queue.Count() >= GH_CHAT_MAX_QUEUE)
		s_Queue.Remove(0);

	GhChatLine line;
	Q_strncpy(line.nick, pszNick, sizeof(line.nick));
	Q_strncpy(line.text, pszText, sizeof(line.text));
	line.badge = nBadge;
	line.bFirst = bFirst;
	s_Queue.AddToTail(line);
}

//-----------------------------------------------------------------------------
// IRC line handling
//
// A Twitch PRIVMSG looks like:
//   :nick!nick@nick.tmi.twitch.tv PRIVMSG #channel :the message text
//-----------------------------------------------------------------------------
// Pulls one value out of an IRCv3 tag blob ("key=value;key2=value2"). Returns
// false when the key is absent or empty - an empty tag is how Twitch says "not
// set", so it must not read as a value.
static bool GhChat_GetTag(const char* pszTags, const char* pszKey, char* pOut, int nOutSize)
{
	if (!pszTags || !pszKey || !pOut || nOutSize <= 0)
		return false;
	pOut[0] = 0;

	const int nKeyLen = Q_strlen(pszKey);
	const char* p = pszTags;
	while (p && *p)
	{
		if (!Q_strncmp(p, pszKey, nKeyLen) && p[nKeyLen] == '=')
		{
			// Must be at a tag boundary, or "id" would match inside "room-id".
			if (p == pszTags || p[-1] == ';')
			{
				p += nKeyLen + 1;
				int n = 0;
				while (*p && *p != ';' && n < nOutSize - 1)
					pOut[n++] = *p++;
				pOut[n] = 0;
				return pOut[0] != 0;
			}
		}
		p = Q_strstr(p, ";");
		if (p) p++;
	}
	return false;
}

//-----------------------------------------------------------------------------
// The speaker's rank, out of the "badges" tag.
//
// The tag is a comma list of "name/version": "moderator/1,subscriber/12". Only
// the name matters - the version is how long someone has been subscribed, and a
// single letter has nowhere to put it.
//
// Matched on whole entries, never as substrings: a live channel carries dozens
// of event badges with names nobody can predict, and one of them containing
// "vip" would otherwise promote a stranger. Seen on air in one 12-second
// sample: elden-ring-recluse, ewc-2026-ultraviolet, went-outside, and a
// campaign badge whose name is a UUID.
//
// Returns the highest rank present, because only one is drawn.
//-----------------------------------------------------------------------------
static int GhChat_ParseBadges(const char* pszTags)
{
	char szBadges[512];
	if (!GhChat_GetTag(pszTags, "badges", szBadges, sizeof(szBadges)))
		return GH_CHAT_BADGE_NONE;

	int nBest = GH_CHAT_BADGE_NONE;
	const char* p = szBadges;
	while (*p)
	{
		char szName[64];
		int n = 0;
		while (*p && *p != ',' && *p != '/' && n < (int)sizeof(szName) - 1)
			szName[n++] = *p++;
		szName[n] = 0;

		// Skip the version and land on the next entry.
		while (*p && *p != ',')
			p++;
		if (*p == ',')
			p++;

		int nThis = GH_CHAT_BADGE_NONE;
		if (!Q_stricmp(szName, "broadcaster"))
			nThis = GH_CHAT_BADGE_BROADCASTER;
		else if (!Q_stricmp(szName, "staff") || !Q_stricmp(szName, "admin") || !Q_stricmp(szName, "global_mod"))
			nThis = GH_CHAT_BADGE_STAFF;
		else if (!Q_stricmp(szName, "moderator"))
			nThis = GH_CHAT_BADGE_MODERATOR;
		else if (!Q_stricmp(szName, "vip"))
			nThis = GH_CHAT_BADGE_VIP;
		else if (!Q_stricmp(szName, "partner"))
			nThis = GH_CHAT_BADGE_PARTNER;
		else if (!Q_stricmp(szName, "subscriber") || !Q_stricmp(szName, "founder"))
			nThis = GH_CHAT_BADGE_SUBSCRIBER;

		// The enum runs highest rank first, so the smaller number wins.
		if (nThis != GH_CHAT_BADGE_NONE && (nBest == GH_CHAT_BADGE_NONE || nThis < nBest))
			nBest = nThis;
	}
	return nBest;
}

// Первое сообщение этого человека в канале. Twitch отмечает их и в своём
// клиенте - чтобы стример успел поздороваться, пока новичок не уехал вверх.
static bool GhChat_IsFirstMsg(const char* pszTags)
{
	char sz[4];
	return GhChat_GetTag(pszTags, "first-msg", sz, sizeof(sz)) && sz[0] == '1';
}

// pszWant is "#<channel>" - the only target this reader accepts a line for.
static void GhChat_HandleLine(SOCKET sock, char* pszLine, const char* pszWant, int nMyGen)
{
	if (!Q_strncmp(pszLine, "PING", 4))
	{
		// Answer with whatever token was sent, or the connection is dropped.
		char szPong[128];
		Q_snprintf(szPong, sizeof(szPong), "PONG %s\r\n", pszLine + 5);
		GhChat_SendLine(sock, szPong);
		return;
	}

	// With twitch.tv/tags negotiated every line arrives prefixed by an IRCv3 tag
	// blob: "@key=value;... :nick!... PRIVMSG #chan :text". Splitting it off first
	// is what keeps the rest of this parser the same as before the capability -
	// without it, nothing matches any more and the chat goes silent.
	const char* pszTags = NULL;
	if (pszLine[0] == '@')
	{
		char* pSpace = Q_strstr(pszLine, " ");
		if (!pSpace)
			return;
		*pSpace = 0;
		pszTags = pszLine + 1;
		pszLine = pSpace + 1;
	}

	const int nWant = Q_strlen(pszWant);

	// ROOMSTATE is the connection confirmation: it lands right after the join,
	// so it is the first proof the channel is live.
	//
	// Matched as the whole command from the server itself, for our channel only.
	// A bare " ROOMSTATE " search also hit chat text.
	static const char s_szRoomState[] = ":tmi.twitch.tv ROOMSTATE ";
	if (pszTags && !Q_strncmp(pszLine, s_szRoomState, sizeof(s_szRoomState) - 1))
	{
		const char* pChan = pszLine + sizeof(s_szRoomState) - 1;
		if (Q_strnicmp(pChan, pszWant, nWant) != 0 || (pChan[nWant] != 0 && pChan[nWant] != ' '))
			return;

		AUTO_LOCK(s_Mutex);
		if (!GhChat_Alive(nMyGen))
			return;
		if (!s_bAnnounced)
		{
			s_bAnnounced = true;
			Msg("gh_chat: connected to twitch channel \"%s\".\n", s_szChannel);
		}
		return;
	}

	if (pszLine[0] != ':')
		return;

	const char* pBang = Q_strstr(pszLine, "!");
	const char* pPriv = Q_strstr(pszLine, " PRIVMSG ");
	if (!pBang || !pPriv || pBang > pPriv)
		return;

	char szNick[GH_CHAT_MAX_NICK];
	int nNick = Min((int)(pBang - (pszLine + 1)), (int)sizeof(szNick) - 1);
	Q_strncpy(szNick, pszLine + 1, nNick + 1);

	// display-name is the capitalisation the user actually chose; the nick in the
	// prefix is always lowercase. Falls back to the nick when the tag is absent.
	if (pszTags)
	{
		char szDisplay[GH_CHAT_MAX_NICK];
		if (GhChat_GetTag(pszTags, "display-name", szDisplay, sizeof(szDisplay)))
			Q_strncpy(szNick, szDisplay, sizeof(szNick));
	}

	// The target must be OUR channel, and the body starts right after it at
	// " :". Taking the first ':' anywhere after PRIVMSG accepted a line for any
	// target at all.
	const char* pChan = pPriv + 9;
	if (Q_strnicmp(pChan, pszWant, nWant) != 0 || pChan[nWant] != ' ' || pChan[nWant + 1] != ':')
		return;
	char* pText = pszLine + (pChan - pszLine) + nWant + 2;	// pszLine is the mutable recv buffer

	// "/me text" arrives as CTCP ACTION: "\001ACTION text\001". Left on, the
	// wrapper showed as "ACTION ..." in the chat.
	if (!Q_strncmp(pText, "\001ACTION ", 8))
	{
		pText += 8;
		const int nLen = Q_strlen(pText);
		if (nLen > 0 && pText[nLen - 1] == '\001')
			pText[nLen - 1] = 0;
	}

	if (!pText[0])
		return;

	GhChat_Push(szNick, pText, GhChat_ParseBadges(pszTags), GhChat_IsFirstMsg(pszTags), nMyGen);
}

//-----------------------------------------------------------------------------
// Worker
//-----------------------------------------------------------------------------
struct GhChatWorkerArgs_t
{
	int		nGen;		// the generation this reader belongs to
	HMODULE	hSelf;		// a reference on server.dll, released as the thread exits
};

static void GhChat_WorkerRun(int nMyGen)
{
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return;

	// Copied once. The NEXT reader's start rewrites s_szChannel, and a reader
	// that is still winding down must keep talking about its own channel.
	char szChan[64];
	{
		AUTO_LOCK(s_Mutex);
		Q_strncpy(szChan, s_szChannel, sizeof(szChan));
	}
	char szWant[72];
	Q_snprintf(szWant, sizeof(szWant), "#%s", szChan);

	SOCKET sock = INVALID_SOCKET;
	double dNextAttempt = 0.0;
	// IRCv3 allows 8191 bytes of tags plus 512 for the rest of the line, and
	// Twitch uses the room: a reply carries the parent message's body in a tag.
	char szBuf[8192 + 512 + 1];
	int nUsed = 0;
	bool bDiscard = false;		// inside an over-long line: drop up to the next '\n'

	while (GhChat_Alive(nMyGen))
	{
		if (sock == INVALID_SOCKET)
		{
			if (Plat_FloatTime() < dNextAttempt) { ThreadSleep(100); continue; }

			sock = GhChat_Connect("irc.chat.twitch.tv", "6667", 4000, nMyGen);
			if (sock == INVALID_SOCKET)
			{
				dNextAttempt = Plat_FloatTime() + 5.0;
				continue;
			}

			// Anonymous read-only login. Any nick starting with "justinfan"
			// is accepted without a token; the number only has to be unique
			// enough not to collide with another anonymous reader.
			char szLogin[256];
			Q_snprintf(szLogin, sizeof(szLogin),
				// Two capabilities. "tags" attaches the IRCv3 tag blob to messages,
				// which is where the badges, display-name and first-msg come from.
				// ROOMSTATE, the join confirmation, is a Twitch-specific command
				// and arrives only with "commands"; with tags alone chat flows but
				// "connected" is never printed. Verified against the live server.
				"CAP REQ :twitch.tv/tags twitch.tv/commands\r\nNICK justinfan%d\r\nJOIN #%s\r\n",
				(int)(Plat_FloatTime() * 1000.0) % 100000, szChan);
			if (!GhChat_SendLine(sock, szLogin))
			{
				closesocket(sock);
				sock = INVALID_SOCKET;
				dNextAttempt = Plat_FloatTime() + 5.0;
				continue;
			}

			nUsed = 0;
			bDiscard = false;
			if (GhChat_Alive(nMyGen))
				s_bConnected = 1;
		}

		fd_set rfds; FD_ZERO(&rfds); FD_SET(sock, &rfds);
		timeval tv; tv.tv_sec = 0; tv.tv_usec = 200000;
		int sel = select(0, &rfds, NULL, NULL, &tv);
		if (sel == 0)
			continue;			// idle chat, not an error

		if (sel != 1)
		{
			closesocket(sock);
			sock = INVALID_SOCKET;
			if (GhChat_Alive(nMyGen))
				s_bConnected = 0;
			dNextAttempt = Plat_FloatTime() + 5.0;
			continue;
		}

		int n = recv(sock, szBuf + nUsed, sizeof(szBuf) - nUsed - 1, 0);
		if (n <= 0)
		{
			closesocket(sock);
			sock = INVALID_SOCKET;
			if (GhChat_Alive(nMyGen))
				s_bConnected = 0;
			dNextAttempt = Plat_FloatTime() + 5.0;
			continue;
		}
		nUsed += n;
		szBuf[nUsed] = 0;

		// IRC is line based, but a recv can split or merge lines. Consume whole
		// lines only and keep any tail for the next pass.
		char* pStart = szBuf;
		if (bDiscard)
		{
			char* pEol = Q_strstr(szBuf, "\n");
			if (!pEol)
			{
				nUsed = 0;		// still inside the dropped line
				continue;
			}
			pStart = pEol + 1;	// its tail is NOT a line of its own
			bDiscard = false;
		}
		for (;;)
		{
			char* pEol = Q_strstr(pStart, "\n");
			if (!pEol)
				break;
			*pEol = 0;
			int nLen = Q_strlen(pStart);
			if (nLen > 0 && pStart[nLen - 1] == '\r')
				pStart[nLen - 1] = 0;

			GhChat_HandleLine(sock, pStart, szWant, nMyGen);
			pStart = pEol + 1;
		}

		nUsed = Q_strlen(pStart);
		if (nUsed >= (int)sizeof(szBuf) - 1)
		{
			// A line longer than IRC allows: dropped, and the REST of it with it,
			// up to its '\n'. Resetting alone handed that rest to the parser as a
			// fresh line, and the cut lands at a fixed offset - so any chatter
			// could pad a message to plant a ROOMSTATE or a PRIVMSG of their own.
			nUsed = 0;
			bDiscard = true;
		}
		else
			memmove(szBuf, pStart, nUsed + 1);
	}

	if (sock != INVALID_SOCKET)
		closesocket(sock);
	// s_bConnected is left alone: the stop that ended this loop has cleared it,
	// and a newer reader may already have set it again.
	WSACleanup();
}

static unsigned GhChat_Worker(void* pParam)
{
	const GhChatWorkerArgs_t args = *(GhChatWorkerArgs_t*)pParam;
	delete (GhChatWorkerArgs_t*)pParam;

	GhChat_WorkerRun(args.nGen);

	// Leaves through kernel32 rather than returning: a reader that outlived its
	// join (stuck in a DNS lookup at quit) would otherwise return into a
	// server.dll the engine had already unloaded. Its reference kept the code
	// mapped until here.
	if (args.hSelf)
		FreeLibraryAndExitThread(args.hSelf, 0);
	return 0;
}

//-----------------------------------------------------------------------------
// Public API
//-----------------------------------------------------------------------------
void GhChat_Disconnect()
{
	// Retires the current reader for good, whether or not it stops in time: a
	// later start runs under a newer number, and this one can never match again.
	++s_nGen;

	if (s_hThread)
	{
		// This runs on the main thread, so it is short. The reader checks for a
		// stop between 100 ms connect slices and 200 ms read slices; only a DNS
		// lookup cannot be interrupted. A reader stuck in one is left to finish
		// on its own - it can no longer touch anything shared, and its reference
		// on server.dll keeps its code mapped until it has left.
		if (!ThreadJoin(s_hThread, 1000))
			Warning("gh_chat: the old Twitch reader is still busy (DNS?); it will exit on its own.\n");
		ReleaseThreadHandle(s_hThread);
		s_hThread = NULL;
	}
	s_bConnected = 0;

	// Under the lock: all three are documented as guarded by it.
	AUTO_LOCK(s_Mutex);
	s_szChannel[0] = 0;
	s_bAnnounced = false;	// belongs to the channel we just left
	s_Queue.RemoveAll();
}

static bool GhChat_StartTwitch(const char* pszChannel)
{
	GhChat_Disconnect();
	{
		AUTO_LOCK(s_Mutex);
		Q_strncpy(s_szChannel, pszChannel, sizeof(s_szChannel));
	}

	// A reference on this DLL for as long as the reader runs; the reader drops
	// it as it exits. Taken from the address of a static, so it is always
	// server.dll whatever the file is called.
	HMODULE hSelf = NULL;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)&s_szChannel, &hSelf);

	GhChatWorkerArgs_t* pArgs = new GhChatWorkerArgs_t;
	pArgs->nGen = s_nGen;
	pArgs->hSelf = hSelf;
	s_hThread = CreateSimpleThread(GhChat_Worker, pArgs);
	if (!s_hThread)
	{
		delete pArgs;
		if (hSelf)
			FreeLibrary(hSelf);
		{
			AUTO_LOCK(s_Mutex);
			s_szChannel[0] = 0;
		}
		Warning("gh_chat: could not start the reader thread.\n");
		return false;
	}
	ThreadSetPriority(s_hThread, THREAD_PRIORITY_BELOW_NORMAL);

	Msg("gh_chat: twitch channel \"%s\" - connecting...\n", s_szChannel);
	return true;
}

void GhChat_Think()
{
	if (!s_hThread)
		return;

	CUtlVector<GhChatLine> local;
	{
		AUTO_LOCK(s_Mutex);
		local.AddVectorToTail(s_Queue);
		s_Queue.RemoveAll();
	}

	if (local.Count() == 0)
		return;

	GhostOnlineEngine* pEngine = GhostOnlineEngine::getEngine();
	if (!pEngine)
		return;

	for (int i = 0; i < local.Count(); i++)
	{
		// Always the true source. It used to be downgraded to LOCAL when the
		// marker was off, which quietly made the line a game line for everything
		// downstream that asks where it came from - and the chat ping picks its
		// switch that way, so gh_chat_sound_stream 0 stopped silencing Twitch
		// the moment gh_chat_prefix went to 0. Whether to DRAW a marker is the
		// client's decision, taken from the same convar; what the line IS is not
		// negotiable.
		//
		// The role badge and the first-message mark travel regardless too: they
		// are not platform markers, and switching the [T] off is no reason to
		// lose them. The badge has its own switch (gh_chat_badges).
		pEngine->displayChatMessage(local[i].nick, local[i].text,
			GH_CHAT_SOURCE_TWITCH,
			local[i].badge,
			local[i].bFirst);
	}
}

//-----------------------------------------------------------------------------
// Commands
//-----------------------------------------------------------------------------
// Driven by the client's gh_chat_connect, which owns the URL parsing and
// remembers the channel. Hidden because a player never types it: an empty
// channel stops the reader, a name starts it.
static void GhChatTwitch_f(const CCommand& args)
{
	const char* pszChannel = (args.ArgC() >= 2) ? args.Arg(1) : "";

	if (!pszChannel[0])
	{
		if (s_szChannel[0])
			Msg("gh_chat: twitch disconnected (\"%s\").\n", s_szChannel);
		GhChat_Disconnect();
		return;
	}
	GhChat_StartTwitch(pszChannel);
}
static ConCommand gh_chat_twitch("_gh_chat_twitch", GhChatTwitch_f,
	"Internal: start/stop the Twitch chat reader. Use gh_chat_connect.", FCVAR_HIDDEN);

static void GhChatSync_f(void)
{
	if (!s_szChannel[0])
	{
		Msg("gh_chat_sync: twitch not connected - use gh_chat_connect <url>.\n");
		return;
	}

	Msg("gh_chat: twitch channel \"%s\", %s.\n", s_szChannel,
		s_bConnected ? "connected" : "not connected");

	// Same idea as gh_timer_mirror_refresh: the worker already retries every 5s,
	// so this is for when you want it now and want to see the state.
	char szChannel[64];
	Q_strncpy(szChannel, s_szChannel, sizeof(szChannel));
	Msg("gh_chat_sync: reconnecting...\n");
	GhChat_StartTwitch(szChannel);
}
static ConCommand gh_chat_sync("gh_chat_sync", GhChatSync_f,
	"Reconnect the Twitch chat reader and print its state.");

//-----------------------------------------------------------------------------
// Stop the worker when the DLL goes away.
//
// There was no shutdown hook at all: GhChat_Disconnect was reachable only from
// GhChat_StartTwitch and from the console command, so quitting the game with a
// chat connected left a thread holding a socket and writing into statics that
// were about to be unmapped.
//-----------------------------------------------------------------------------
class CGhChatBridgeSystem : public CAutoGameSystem
{
public:
	CGhChatBridgeSystem() : CAutoGameSystem("CGhChatBridgeSystem") {}
	virtual void Shutdown() { GhChat_Disconnect(); }
};
static CGhChatBridgeSystem s_GhChatBridgeSystem;

#else // !WIN32

void GhChat_Disconnect() {}
void GhChat_Think() {}

#endif // WIN32
