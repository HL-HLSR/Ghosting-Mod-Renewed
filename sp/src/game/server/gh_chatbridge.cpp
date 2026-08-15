//=============================================================================
// gh_chatbridge - see gh_chatbridge.h for what this is and why YouTube needs
// the launcher.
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

// gh_chat itself lives on the CLIENT, next to gh_chat_connect. It has to drive
// both halves - stopping this reader and telling the launcher to stop polling
// YouTube - and only the client can reach both. Declaring it here as well would
// register a second convar of the same name in a second DLL, which Source
// resolves by silently linking them as parent/child with unmerged flags.
// Read on the client too, by reference, to decide whether to draw the marker -
// it is a display switch and nothing more. It deliberately does NOT change what
// a line is: the source field still says Twitch, so the chat ping keeps using
// gh_chat_sound_stream and the emote dictionary stays the right one.
static ConVar gh_chat_prefix("gh_chat_prefix", "1", FCVAR_ARCHIVE,
	"Tag imported lines with a coloured source marker: purple [T] for Twitch, red [Y] for YouTube.");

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

static CInterlockedInt s_bRun;
static CInterlockedInt s_bConnected;
static CInterlockedInt s_bRoomIdPending;	// set by the reader, consumed in Think()

static char s_szChannel[64] = "";		// twitch channel, lowercase, no '#'
// Numeric Twitch id of that channel, from the ROOMSTATE room-id tag. 7TV
// keys off this and rejects the login, so it is the one value that makes
// emote lookup possible without a Twitch application.
static char s_szRoomId[32] = "";		// guarded by s_Mutex
static ThreadHandle_t s_hThread = NULL;

//-----------------------------------------------------------------------------
// URL parsing
//-----------------------------------------------------------------------------
// A Twitch login is letters, digits and underscores, up to 25 characters. Used
// to tell a bare channel name from something that was meant to be a URL.
static bool GhChat_LooksLikeChannel(const char* pszText)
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

static bool GhChat_ParseTwitch(const char* pszUrl, char* pOut, int nOutSize)
{
	// A bare channel name is what people actually type, so accept it first and
	// only then treat the argument as a URL.
	if (GhChat_LooksLikeChannel(pszUrl))
	{
		int i = 0;
		for (; pszUrl[i] && i < nOutSize - 1; i++)
			pOut[i] = (char)tolower((unsigned char)pszUrl[i]);
		pOut[i] = 0;
		return i > 0;
	}

	// Otherwise both the popout form and a plain channel page:
	//   twitch.tv/popout/<channel>/chat?...
	//   twitch.tv/<channel>
	const char* p = V_stristr(pszUrl, "twitch.tv/");
	if (!p)
		return false;
	p += Q_strlen("twitch.tv/");

	if (!Q_strnicmp(p, "popout/", 7))
		p += 7;

	int n = 0;
	while (*p && *p != '/' && *p != '?' && *p != '&' && n < nOutSize - 1)
		pOut[n++] = (char)tolower((unsigned char)*p++);
	pOut[n] = 0;

	// "chat" would mean the URL was .../popout/chat - no channel in it.
	return n > 0 && Q_stricmp(pOut, "chat") != 0;
}

static bool GhChat_ParseYouTube(const char* pszUrl, char* pOut, int nOutSize)
{
	if (!V_stristr(pszUrl, "youtube.com") && !V_stristr(pszUrl, "youtu.be"))
		return false;

	const char* p = V_stristr(pszUrl, "v=");
	if (!p)
		return false;
	p += 2;

	int n = 0;
	while (*p && *p != '&' && n < nOutSize - 1)
		pOut[n++] = *p++;
	pOut[n] = 0;
	return n > 0;
}

//-----------------------------------------------------------------------------
// Socket helpers
//-----------------------------------------------------------------------------
static SOCKET GhChat_Connect(const char* pszHost, const char* pszPort, int timeoutMs)
{
	addrinfo hints;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;

	addrinfo* pRes = NULL;
	if (getaddrinfo(pszHost, pszPort, &hints, &pRes) != 0 || !pRes)
		return INVALID_SOCKET;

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

	fd_set wfds; FD_ZERO(&wfds); FD_SET(sock, &wfds);
	timeval tv; tv.tv_sec = timeoutMs / 1000; tv.tv_usec = (timeoutMs % 1000) * 1000;
	if (select(0, NULL, &wfds, NULL, &tv) != 1)
	{
		closesocket(sock);
		return INVALID_SOCKET;
	}

	nb = 0;
	ioctlsocket(sock, FIONBIO, &nb);	// blocking from here; reads are select-gated
	return sock;
}

static bool GhChat_SendLine(SOCKET sock, const char* pszLine)
{
	return send(sock, pszLine, Q_strlen(pszLine), 0) > 0;
}

static void GhChat_Push(const char* pszNick, const char* pszText, int nBadge, bool bFirst)
{
	AUTO_LOCK(s_Mutex);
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

//-----------------------------------------------------------------------------
// Родные эмоуты Twitch.
//
// Списка «имя -> картинка» Twitch никому не отдаёт без зарегистрированного
// приложения. Зато КАЖДОЕ сообщение помечено тем, что внутри него:
//
//   emotes=25:0-4,12-16/1902:6-10
//
// то есть «символы с 0 по 4 - это эмоут номер 25». Картинка по номеру лежит на
// публичном CDN, так что список и не нужен: и номер, и слово приезжают вместе с
// сообщением, и остаётся только их сопоставить.
//
// Позиции считаются в КОДОВЫХ ТОЧКАХ, а не в байтах - на кириллическом
// сообщении разница решающая.
//-----------------------------------------------------------------------------
#define GH_TWITCH_PAIRS_PER_LINE 8
#define GH_TWITCH_ID_MAX 45
#define GH_TWITCH_CODE_MAX 48

struct GhTwitchPair_t
{
	char code[GH_TWITCH_CODE_MAX];
	char id[GH_TWITCH_ID_MAX];
};

static bool GhChat_TwitchIdIsSane(const char* pszId)
{
	if (!pszId || !pszId[0] || Q_strlen(pszId) >= GH_TWITCH_ID_MAX)
		return false;
	for (const char* p = pszId; *p; p++)
	{
		const char c = *p;
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			  (c >= '0' && c <= '9') || c == '_'))
			return false;
	}
	return true;
}

// Кусок текста по позициям в кодовых точках. Границы берутся по фактическому
// концу строки, а не по тому, что обещал тег.
static bool GhChat_SliceCodePoints(const char* pszText, int nFrom, int nTo, char* pOut, int nOutSize)
{
	if (!pszText || nFrom < 0 || nTo < nFrom || !pOut)
		return false;

	const char* p = pszText;
	int nCp = 0;
	const char* pStart = NULL;

	while (*p)
	{
		if (nCp == nFrom)
			pStart = p;
		if (nCp == nTo + 1)
			break;

		p++;
		while (*p && ((unsigned char)*p & 0xC0) == 0x80)
			p++;			// продолжения текущего символа
		nCp++;
	}

	if (!pStart)
		return false;

	const int nLen = (int)(p - pStart);
	if (nLen <= 0 || nLen >= nOutSize)
		return false;

	// Имя эмоута у Twitch - ASCII. Всё остальное значит, что позиции разъехались
	// с текстом, и подставлять такое как слово нельзя.
	for (int i = 0; i < nLen; i++)
		if ((unsigned char)pStart[i] > 0x7F)
			return false;

	Q_memcpy(pOut, pStart, nLen);
	pOut[nLen] = 0;
	return true;
}

static int GhChat_ParseEmotes(const char* pszTags, const char* pszText, GhTwitchPair_t* pOut, int nMax)
{
	if (!pszTags || !pszText || !pOut || nMax <= 0)
		return 0;

	char szEmotes[2048];
	if (!GhChat_GetTag(pszTags, "emotes", szEmotes, sizeof(szEmotes)))
		return 0;

	int nFound = 0;
	const char* p = szEmotes;
	while (*p && nFound < nMax)
	{
		// id
		char szId[GH_TWITCH_ID_MAX];
		int n = 0;
		while (*p && *p != ':' && *p != '/' && n < (int)sizeof(szId) - 1)
			szId[n++] = *p++;
		szId[n] = 0;

		if (*p != ':')
		{
			while (*p && *p != '/') p++;
			if (*p == '/') p++;
			continue;
		}
		p++;

		// Только ПЕРВЫЙ диапазон: остальные - тот же эмоут в том же сообщении.
		int nFrom = 0, nTo = 0;
		bool bOk = (*p >= '0' && *p <= '9');
		while (*p >= '0' && *p <= '9') nFrom = nFrom * 10 + (*p++ - '0');
		if (*p == '-') p++; else bOk = false;
		if (!(*p >= '0' && *p <= '9')) bOk = false;
		while (*p >= '0' && *p <= '9') nTo = nTo * 10 + (*p++ - '0');

		while (*p && *p != '/') p++;
		if (*p == '/') p++;

		if (!bOk || !GhChat_TwitchIdIsSane(szId))
			continue;

		char szCode[GH_TWITCH_CODE_MAX];
		if (!GhChat_SliceCodePoints(pszText, nFrom, nTo, szCode, sizeof(szCode)))
			continue;

		// Один и тот же id в строке - один раз.
		bool bDup = false;
		for (int i = 0; i < nFound; i++)
			if (Q_strcmp(pOut[i].id, szId) == 0) { bDup = true; break; }
		if (bDup)
			continue;

		Q_strncpy(pOut[nFound].code, szCode, sizeof(pOut[nFound].code));
		Q_strncpy(pOut[nFound].id, szId, sizeof(pOut[nFound].id));
		nFound++;
	}
	return nFound;
}

// Пары, о которых клиент уже знает - чтобы не слать одно и то же на каждое
// сообщение с Kappa. Только поток читалки.
static CUtlVector<GhTwitchPair_t> s_KnownPairs;
// Пары, ждущие отправки. Под мьютексом.
static CUtlVector<GhTwitchPair_t> s_PairOut;

#define GH_TWITCH_KNOWN_MAX 512
#define GH_TWITCH_OUT_MAX 32

// Первое сообщение этого человека в канале. Twitch отмечает их и в своём
// клиенте - чтобы стример успел поздороваться, пока новичок не уехал вверх.
static bool GhChat_IsFirstMsg(const char* pszTags)
{
	char sz[4];
	return GhChat_GetTag(pszTags, "first-msg", sz, sizeof(sz)) && sz[0] == '1';
}

static void GhChat_HandleLine(SOCKET sock, char* pszLine)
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

	// ROOMSTATE carries the channel's numeric id, which is the only thing 7TV
	// accepts - its API 404s on a channel login. Taking it from here avoids
	// needing a Twitch application and a Client-ID just to resolve a name.
	if (pszTags && Q_strstr(pszLine, " ROOMSTATE "))
	{
		char szRoomId[32];
		if (GhChat_GetTag(pszTags, "room-id", szRoomId, sizeof(szRoomId)))
		{
			AUTO_LOCK(s_Mutex);
			if (Q_strcmp(s_szRoomId, szRoomId) != 0)
			{
				Q_strncpy(s_szRoomId, szRoomId, sizeof(s_szRoomId));
				// Also the connection confirmation: ROOMSTATE lands right after
				// the join, so this is the first proof the channel is live.
				Msg("gh_chat: connected to twitch channel \"%s\" (id %s).\n", s_szChannel, s_szRoomId);
				// The client owns the launcher pipe and the emote registry, so
				// the id has to cross DLLs. Flagged here and sent from Think():
				// this runs on the reader thread, and a usermessage may only be
				// composed on the main thread.
				s_bRoomIdPending = 1;
			}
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

	// The message body is everything after the ':' that follows the channel.
	const char* pText = Q_strstr(pPriv + 9, ":");
	if (!pText)
		return;
	pText++;

	if (!pText[0])
		return;

	// Пары «слово - номер эмоута» из этого же сообщения. Ставятся в очередь ДО
	// самой строки, чтобы клиент успел спросить картинку раньше, чем нарисует
	// слово.
	if (pszTags)
	{
		GhTwitchPair_t pairs[GH_TWITCH_PAIRS_PER_LINE];
		const int nPairs = GhChat_ParseEmotes(pszTags, pText, pairs, GH_TWITCH_PAIRS_PER_LINE);
		if (nPairs > 0)
		{
			AUTO_LOCK(s_Mutex);
			for (int i = 0; i < nPairs; i++)
			{
				bool bKnown = false;
				for (int k = 0; k < s_KnownPairs.Count(); k++)
					if (Q_strcmp(s_KnownPairs[k].code, pairs[i].code) == 0) { bKnown = true; break; }
				if (bKnown)
					continue;

				// Переполнение очереди НЕ записывается в известные: иначе пара
				// потерялась бы навсегда, а её ещё никто не получил.
				if (s_PairOut.Count() >= GH_TWITCH_OUT_MAX)
					continue;

				s_PairOut.AddToTail(pairs[i]);

				while (s_KnownPairs.Count() >= GH_TWITCH_KNOWN_MAX)
					s_KnownPairs.Remove(0);
				s_KnownPairs.AddToTail(pairs[i]);
			}
		}
	}

	GhChat_Push(szNick, pText, GhChat_ParseBadges(pszTags), GhChat_IsFirstMsg(pszTags));
}

//-----------------------------------------------------------------------------
// Worker
//-----------------------------------------------------------------------------
static unsigned GhChat_Worker(void*)
{
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
		return 0;

	SOCKET sock = INVALID_SOCKET;
	double dNextAttempt = 0.0;
	char szBuf[2048];
	int nUsed = 0;

	while (s_bRun)
	{
		if (sock == INVALID_SOCKET)
		{
			if (Plat_FloatTime() < dNextAttempt) { ThreadSleep(100); continue; }

			sock = GhChat_Connect("irc.chat.twitch.tv", "6667", 4000);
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
				// Two capabilities, and BOTH are needed. "tags" attaches the IRCv3
				// tag blob to messages, but ROOMSTATE - the only line carrying the
				// channel's numeric id, and so the only way in to 7TV - is a
				// Twitch-specific command and arrives only with "commands". With
				// tags alone the join succeeds and chat flows, while ROOMSTATE
				// simply never comes. Verified against the live server.
				"CAP REQ :twitch.tv/tags twitch.tv/commands\r\nNICK justinfan%d\r\nJOIN #%s\r\n",
				(int)(Plat_FloatTime() * 1000.0) % 100000, s_szChannel);
			if (!GhChat_SendLine(sock, szLogin))
			{
				closesocket(sock);
				sock = INVALID_SOCKET;
				dNextAttempt = Plat_FloatTime() + 5.0;
				continue;
			}

			nUsed = 0;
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
			s_bConnected = 0;
			dNextAttempt = Plat_FloatTime() + 5.0;
			continue;
		}

		int n = recv(sock, szBuf + nUsed, sizeof(szBuf) - nUsed - 1, 0);
		if (n <= 0)
		{
			closesocket(sock);
			sock = INVALID_SOCKET;
			s_bConnected = 0;
			dNextAttempt = Plat_FloatTime() + 5.0;
			continue;
		}
		nUsed += n;
		szBuf[nUsed] = 0;

		// IRC is line based, but a recv can split or merge lines. Consume whole
		// lines only and keep any tail for the next pass.
		char* pStart = szBuf;
		for (;;)
		{
			char* pEol = Q_strstr(pStart, "\n");
			if (!pEol)
				break;
			*pEol = 0;
			int nLen = Q_strlen(pStart);
			if (nLen > 0 && pStart[nLen - 1] == '\r')
				pStart[nLen - 1] = 0;

			GhChat_HandleLine(sock, pStart);
			pStart = pEol + 1;
		}

		nUsed = Q_strlen(pStart);
		if (nUsed >= (int)sizeof(szBuf) - 1)
			nUsed = 0;			// a single absurd line: drop it rather than wedge
		else
			memmove(szBuf, pStart, nUsed + 1);
	}

	if (sock != INVALID_SOCKET)
		closesocket(sock);
	s_bConnected = 0;
	WSACleanup();
	return 0;
}

//-----------------------------------------------------------------------------
// Public API
//-----------------------------------------------------------------------------
void GhChat_Disconnect()
{
	if (!s_bRun && !s_hThread)
		return;

	s_bRun = 0;
	if (s_hThread)
	{
		// The join must outlast the connect it might be sitting in.
		//
		// The worker budgets 4000 ms for connecting, on top of a blocking
		// getaddrinfo, and this waited 3000 - so a disconnect during a connect
		// attempt timed out, released the handle anyway, and left a live thread
		// writing into statics the next StartTwitch was already reusing.
		if (!ThreadJoin(s_hThread, 8000))
			Warning("gh_chat: the Twitch worker did not stop in time; leaking its handle rather than reusing it.\n");
		else
			ReleaseThreadHandle(s_hThread);
		s_hThread = NULL;
	}
	s_bConnected = 0;

	// Under the lock: s_szRoomId is documented as guarded by it (see the
	// declaration), and these were cleared outside.
	AUTO_LOCK(s_Mutex);
	s_szChannel[0] = 0;
	s_szRoomId[0] = 0;	// belongs to the channel we just left
	s_Queue.RemoveAll();
	// Словарь эмоутов принадлежал каналу, из которого мы только что вышли.
	s_PairOut.RemoveAll();
	s_KnownPairs.RemoveAll();
}

static bool GhChat_StartTwitch(const char* pszChannel)
{
	GhChat_Disconnect();
	Q_strncpy(s_szChannel, pszChannel, sizeof(s_szChannel));

	s_bRun = 1;
	s_hThread = CreateSimpleThread(GhChat_Worker, NULL);
	if (!s_hThread)
	{
		s_bRun = 0;
		s_szChannel[0] = 0;
		Warning("gh_chat: could not start the reader thread.\n");
		return false;
	}
	ThreadSetPriority(s_hThread, THREAD_PRIORITY_BELOW_NORMAL);

	Msg("gh_chat: twitch channel \"%s\" - connecting...\n", s_szChannel);
	return true;
}

bool GhChat_Connect(const char* pszUrl)
{
	if (!pszUrl || !pszUrl[0])
		return false;

	char szId[64];
	if (GhChat_ParseTwitch(pszUrl, szId, sizeof(szId)))
		return GhChat_StartTwitch(szId);

	if (GhChat_ParseYouTube(pszUrl, szId, sizeof(szId)))
	{
		// Handled on the client, over the launcher pipe - see gh_presence.cpp.
		Warning("gh_chat: YouTube is served by the launcher, not from here.\n");
		return false;
	}
	return false;
}

void GhChat_Think()
{
	if (!s_hThread)
		return;

	// Hand the channel id to the client, which is where the launcher pipe and
	// the emote registry live. Composed here because a usermessage may only be
	// built on the main thread.
	if (s_bRoomIdPending)
	{
		s_bRoomIdPending = 0;

		char szRoomId[32];
		{
			AUTO_LOCK(s_Mutex);
			Q_strncpy(szRoomId, s_szRoomId, sizeof(szRoomId));
		}

		CBasePlayer* pPlayer = UTIL_GetLocalPlayer();
		if (pPlayer && szRoomId[0])
		{
			CSingleUserRecipientFilter user(pPlayer);
			user.MakeReliable();
			UserMessageBegin(user, "GhEmoteRoom");
			WRITE_STRING(szRoomId);
			MessageEnd();
		}
	}

	// Пары и строки забираются ОДНИМ замком: между ними ничего не должно
	// вклиниться, иначе строка уедет вперёд своей пары.
	CUtlVector<GhChatLine> local;
	CUtlVector<GhTwitchPair_t> pairs;
	{
		AUTO_LOCK(s_Mutex);
		local.AddVectorToTail(s_Queue);
		s_Queue.RemoveAll();
		pairs.AddVectorToTail(s_PairOut);
		s_PairOut.RemoveAll();
	}

	if (local.Count() == 0 && pairs.Count() == 0)
		return;

	// Пары уходят ПЕРЕД строками: клиент успевает спросить картинку до того, как
	// нарисует слово, и эмоут появляется с первого раза, а не со второго.
	CBasePlayer* pLocal = UTIL_GetLocalPlayer();
	if (pLocal)
	{
		for (int i = 0; i < pairs.Count(); i++)
		{
			CSingleUserRecipientFilter user(pLocal);
			user.MakeReliable();
			UserMessageBegin(user, "GhEmoteTwitch");
			WRITE_STRING(pairs[i].code);
			WRITE_STRING(pairs[i].id);
			MessageEnd();
		}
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
// Driven by the client's gh_chat_connect, which owns the URL parsing and the
// launcher pipe. Hidden because a player never types it: an empty channel stops
// the reader, a name starts it.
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

bool GhChat_Connect(const char*) { return false; }
void GhChat_Disconnect() {}
void GhChat_Think() {}

#endif // WIN32
