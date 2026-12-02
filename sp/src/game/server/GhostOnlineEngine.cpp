#include "cbase.h"
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#include <string.h>
#include <string>
#include "GhostOnlineEngine.h"
#include "GhostEngine.h"
#include "GhostRecord.h"
#include "ghosthud.h"
#include "gh_spraynet.h"
#include "timer.h"
#include "gh_input_validation.h"
#include "CrashHandler.h"		// GhCrash_ChatEchoBegin / End: chat echoes stay out of the crash log
#include "truehl1/truehl1.h"		// -truehl1: TrueHL1_Active (the [GoldSrc] tag on the announced name)
#include "steam/steam_api.h"		// the SteamID in the announce's identity block (ghserver 1.4.0)

// ScriptedSnark: Gocnak, why :sob:
#pragma warning( disable : 4005 )

#include "SFML/include/SFML/Network.hpp"
#ifdef WIN32
#include <WS2tcpip.h>
#include <wincrypt.h>	// CryptGenRandom for the session nonce C (protocol v2)
#else
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#endif

#include "tier0/memdbgon.h"


GhostOnlineEngine* GhostOnlineEngine::instance = NULL;
float GhostOnlineEngine::nextTime = 0.0f;
CInterlockedInt GhostOnlineEngine::shouldAct;
bool GhostOnlineEngine::firstTime = true;
bool GhostOnlineEngine::playbackStopped = false;
sf::UdpSocket GhostOnlineEngine::sendSock;
sf::IpAddress GhostOnlineEngine::serverIPAddress;
unsigned short GhostOnlineEngine::serverEndpointPort = 0;
ThreadHandle_t GhostOnlineEngine::m_hThread = NULL;
double GhostOnlineEngine::lastRecvTime = 0.0;

// Drop the session if we hear nothing from the host for this long. The host
// heartbeats every 2s, so 10s = 5 missed pings; comfortably past normal jitter.
static const float GH_CLIENT_TIMEOUT = 10.0f;

// The 'c' announce is one UDP datagram, and the host says nothing at all to an
// endpoint it has not registered - so a lost announce used to mean a lobby
// where nobody answers and a timeout ten seconds later. It is repeated until
// the host answers, a few times at most: well inside the 10 s timeout, and
// within the host's connect budget (a burst of 4, then 12 a minute; a refused
// extra is dropped silently, never punished). Main thread only.
static const double GH_CONNECT_RETRY_INTERVAL = 1.0;
static const int GH_CONNECT_MAX_TRIES = 6;
static double s_flConnectFirstSent = 0.0;	// first announce of this session (0 = none yet)
// When the announce gave up into legacy with no answer at all (0 = it did not):
// checkConnectionTimeout counts from there (GhOnlineWire_TimeoutBase).
static double s_flLegacyGiveUpAt = 0.0;
static double s_flConnectLastSent = 0.0;
static int s_nConnectTries = 0;
// The protocol mode the announce phase settled on when it ended (firstTime
// cleared): v2, legacy, or still announcing when it gave up. syncHandshake
// compares the live mode against it. Main thread only.
static GhOnlineMode s_eSettledMode = GH_ONLINE_ANNOUNCING;

// See GhostOnlineEngine::sessionName. Set by the first announce, cleared with
// the session. s_szRenameWarned remembers the gh_name we already warned about.
static char s_szSessionName[128] = "";
static char s_szRenameWarned[128] = "";

// Race checkpoint re-send cadence (see m_bStagePending). Once a second is far
// under the host's event budget of 4 a second, shared with spectate changes.
static const double GH_CHECKPOINT_RESEND_INTERVAL = 1.0;
// A finish the host still has not acknowledged after this long is given up:
// by then the race has ended for some other reason or the link is gone.
static const double GH_CHECKPOINT_FINISH_GIVEUP = 30.0;

// Forgets everything that belongs to one announce, so the next connect starts
// a fresh one under the then-current gh_name.
static void GhOnline_ResetAnnounce() {
	s_flConnectFirstSent = 0.0;
	s_flLegacyGiveUpAt = 0.0;
	s_flConnectLastSent = 0.0;
	s_nConnectTries = 0;
	s_eSettledMode = GH_ONLINE_ANNOUNCING;
	s_szSessionName[0] = 0;
	s_szRenameWarned[0] = 0;
}

// The client nonce C of a new session (protocol v2, spec 3.1): 8 bytes from the
// system's CSPRNG, redrawn if zero, since zero means "no token" everywhere in
// gh_online_wire.h. PROV_RSA_FULL with CRYPT_VERIFYCONTEXT is there on every
// Windows from XP on and needs no key container.
//
// Should the provider ever fail, C still has to be non-zero and different for
// every connect, so it falls back to a mix of the clocks and the process; that
// is guessable in principle, which is why it says so in the console.
static GhOnlineToken GhOnline_DrawNonce() {
	GhOnlineToken t;
	memset(&t, 0, sizeof(t));
	bool bOk = false;
#ifdef WIN32
	HCRYPTPROV hProv = 0;
	if (CryptAcquireContextA(&hProv, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
		for (int i = 0; i < 4 && !bOk; ++i)
			bOk = CryptGenRandom(hProv, sizeof(t.b), t.b) && !GhOnlineWire_IsZero(t);
		CryptReleaseContext(hProv, 0);
	}
#else
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd >= 0) {
		for (int i = 0; i < 4 && !bOk; ++i) {
			ssize_t got = read(fd, t.b, sizeof(t.b));
			bOk = (got == (ssize_t)sizeof(t.b)) && !GhOnlineWire_IsZero(t);
		}
		close(fd);
	}
#endif
	if (bOk) return t;

	Warning("gh_online: the system random generator failed; this session's protocol v2 nonce is weaker than it should be.\n");
#ifdef WIN32
	LARGE_INTEGER qpc;
	QueryPerformanceCounter(&qpc);
	// (GetTickCount is fenced off by the SDK's protected_things.h, hence the thread id.)
	uint64 x = (uint64)qpc.QuadPart
		^ ((uint64)GetCurrentThreadId() << 32)
		^ ((uint64)GetCurrentProcessId() << 16)
		^ (uint64)(size_t)&t;
#else
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64 x = ((uint64)ts.tv_sec * 1000000000ULL + (uint64)ts.tv_nsec)
		^ ((uint64)(uintptr_t)pthread_self() << 32)
		^ ((uint64)getpid() << 16)
		^ (uint64)(size_t)&t;
#endif
	do {
		// splitmix64: every bit of the input reaches every bit of the output
		x += 0x9E3779B97F4A7C15ULL;
		uint64 z = x;
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
		z ^= z >> 31;
		for (int i = 0; i < 8; ++i)
			t.b[i] = (unsigned char)(z >> (56 - 8 * i));
	} while (GhOnlineWire_IsZero(t));
	return t;
}

// The identity block of the announce (ghserver 1.4.0, gh_online_wire.h): the player's
// SteamID64 and whether the HLSR launcher started this game. The host shows both to its
// operator (join line, list, the server browser's HLSR flag) and can ban, whitelist or
// approve an operator by SteamID. Both are self-reported - the host checks no Steam ticket -
// which ghserver's README says where those lists are configured. A host before 1.4.0 stops
// reading the announce before the block.
static ConVar gh_online_send_steamid("gh_online_send_steamid", "1", FCVAR_ARCHIVE,
	"Send your SteamID64 to the ghost server when you connect (its operator sees it and can ban or approve "
	"operators by it). 0 = never send it.");

// Whether the HLSR launcher started this game: HLSR_PRESENCE_PIPE is set and
// HLSR_PRESENCE_TOKEN is 64 lower-case hex digits - the test client.dll's
// GhPresence_ReadEnvironment applies. Only the yes/no leaves this function: both values are
// read into stack buffers that are wiped, never logged and never sent. The environment does
// not change while the game runs, so it is read once.
static bool GhOnline_LaunchedFromHlsr() {
	static int s_nLaunched = -1;
	if (s_nLaunched >= 0) return s_nLaunched == 1;
	char szPipe[260] = { 0 };
	char szToken[80] = { 0 };
	bool bYes = false;
#ifdef WIN32
	DWORD n = GetEnvironmentVariableA("HLSR_PRESENCE_PIPE", szPipe, sizeof(szPipe));
	if (n > 0 && n < sizeof(szPipe)) {
		n = GetEnvironmentVariableA("HLSR_PRESENCE_TOKEN", szToken, sizeof(szToken));
		bYes = n < sizeof(szToken) && GhOnlineWire_IsLauncherToken(szToken, (int)n);
	}
	SecureZeroMemory(szPipe, sizeof(szPipe));
	SecureZeroMemory(szToken, sizeof(szToken));
#else
	const char* envPipe = getenv("HLSR_PRESENCE_PIPE");
	const char* envPort = getenv("HLSR_PRESENCE_PORT");
	if ((envPipe && envPipe[0] && strlen(envPipe) < sizeof(szPipe)) ||
		(envPort && envPort[0] && atoi(envPort) > 0)) {
		const char* envToken = getenv("HLSR_PRESENCE_TOKEN");
		if (envToken && strlen(envToken) < sizeof(szToken)) {
			Q_strncpy(szToken, envToken, sizeof(szToken));
			bYes = GhOnlineWire_IsLauncherToken(szToken, (int)strlen(szToken));
		}
	}
	volatile char* vp = szPipe; for (size_t i = 0; i < sizeof(szPipe); ++i) vp[i] = 0;
	volatile char* vt = szToken; for (size_t i = 0; i < sizeof(szToken); ++i) vt[i] = 0;
#endif
	s_nLaunched = bYes ? 1 : 0;
	return bYes;
}

// The local Steam user's SteamID64, or 0: gh_online_send_steamid 0, no Steam interface, or
// not a player's account (GhOnlineWire_IsPlayerSteamId).
static unsigned long long GhOnline_LocalSteamId() {
	if (!gh_online_send_steamid.GetBool() || !steamapicontext || !steamapicontext->SteamUser())
		return 0;
	const unsigned long long id = steamapicontext->SteamUser()->GetSteamID().ConvertToUint64();
	return GhOnlineWire_IsPlayerSteamId(id) ? id : 0;
}

// The most bytes a TAGGED name may have: 28, not the 31 the host allows. 31 is
// the host's default NAME_MAX_LENGTH, but its own config recommends 28 (the
// workaround for client builds that prefixed names into a 32 byte buffer), and a
// host with 28 cuts a longer name - then what it echoes is no longer what we
// announced, and every exact "is this me" compare fails: m_bLocalIsRunner is
// never set in a race (applyRaceStatus), the racer is treated as a spectator,
// the finish re-send is not armed, the fallback pause release is lost, and the
// chat colour is wrong. A name that fits in 28 passes every host unchanged.
// Untagged names (no -truehl1) are not touched: they keep up to 31 as before.
static const int GH_GOLDSRC_NAME_MAX_BYTES = 28;
static const int GH_GOLDSRC_TAG_LEN = (int)sizeof(GH_GOLDSRC_TAG) - 1;

// The name we announce for a given gh_name: the name itself, and under -truehl1
// the name plus GH_GOLDSRC_TAG. When the two together would be over
// GH_GOLDSRC_NAME_MAX_BYTES (18 bytes are left for gh_name) it is the name that
// gives way, never the tag, and never in the middle of a UTF-8 character (a
// Cyrillic letter is two bytes). An empty gh_name stays empty: the host refuses
// it today, and a bare tag would let it in.
static void GhOnline_AnnouncedName(const char* ghName, char* out, int outSize) {
	Q_strncpy(out, ghName ? ghName : "", outSize);
	if (!TrueHL1_Active() || !out[0]) return;

	const int nRoom = MIN(outSize - 1, GH_GOLDSRC_NAME_MAX_BYTES) - GH_GOLDSRC_TAG_LEN;
	int nCut = Q_strlen(out);
	if (nCut > nRoom) {
		nCut = nRoom;
		// out[nCut] is the first byte dropped: if it continues a character, that
		// character began before the cut and goes with it.
		while (nCut > 0 && ((unsigned char)out[nCut] & 0xC0) == 0x80)
			--nCut;
	}
	Q_strncpy(out + nCut, GH_GOLDSRC_TAG, outSize - nCut);
}

// Length of a name without one trailing GH_GOLDSRC_TAG. The tag is matched
// ignoring case, since it may have been typed.
static int GhOnline_BaseLength(const char* name) {
	const int nLen = Q_strlen(name);
	if (nLen > GH_GOLDSRC_TAG_LEN && Q_stricmp(name + nLen - GH_GOLDSRC_TAG_LEN, GH_GOLDSRC_TAG) == 0)
		return nLen - GH_GOLDSRC_TAG_LEN;
	return nLen;
}

bool GhostOnlineEngine::sameNameIgnoringTag(const char* a, const char* b) {
	if (!a || !b) return false;
	const int nA = GhOnline_BaseLength(a);
	return nA == GhOnline_BaseLength(b) && Q_strncmp(a, b, nA) == 0;
}

const char* GhostOnlineEngine::sessionName() {
	// What gh_name is announced as right now. Compared with the pinned name
	// below, never gh_name itself: the pinned one carries the tag, and a plain
	// gh_name would differ from it on the suffix alone.
	static char s_szAnnouncedNow[128];
	GhOnline_AnnouncedName(GhostRecord::getGhostName(), s_szAnnouncedNow, sizeof(s_szAnnouncedNow));
	if (!s_szSessionName[0]) return s_szAnnouncedNow;
	// Renamed mid-session: keep talking as the registered name, and say once
	// per new name why the change has not reached the lobby.
	if (Q_strcmp(s_szAnnouncedNow, s_szSessionName) == 0) {
		s_szRenameWarned[0] = 0;
	} else if (Q_strcmp(s_szAnnouncedNow, s_szRenameWarned) != 0) {
		Q_strncpy(s_szRenameWarned, s_szAnnouncedNow, sizeof(s_szRenameWarned));
		Warning("gh_name is now '%s', but the ghost server knows you as '%s' until you reconnect "
				"(gh_online_disconnect, then gh_online_connect).\n", GhostRecord::getGhostName(), s_szSessionName);
	}
	return s_szSessionName;
}

GhostOnlineEngine* GhostOnlineEngine::getEngine() {
	if (instance == NULL) {
		instance = new GhostOnlineEngine();
	}
	return instance;
}

static ConVar serverIP("gh_online_ip", "127.0.0.1",
					   FCVAR_ARCHIVE | FCVAR_REPLICATED,
					   "The IP of the server to connect to.");

// Must match the port the ghost server (ghserver_js) listens on.
static ConVar serverPort("gh_online_port", "22228", FCVAR_ARCHIVE | FCVAR_REPLICATED, "The port of the server.");

// Сколько раз в секунду мы отправляем хосту свою позицию.
//
// Было 25. Призрак между пакетами доезжает по промежуточным точкам, но
// промежуточные точки строятся по двум последним снимкам - чем реже снимки,
// тем крупнее шаг и тем заметнее, что движение собрано из кусков. На 50 это
// перестаёт читаться глазом; выше - плата за трафик, которую видно, а разницу
// уже нет.
//
// Один пакет позиции - около 220 байт. На 50 Гц это ~11 КБ/с вверх с игрока и
// столько же вниз с каждого чужого призрака: вдесятером выходит около сотни
// килобайт в секунду, что для домашнего канала пустяк, а для сервера на
// шестнадцать человек - несколько мегабит.
//
// Хост считает интервалы отдельно (MIN_LINE_INTERVAL_MS) и лишнее отбрасывает,
// поэтому задранное значение здесь ничего не ускорит, а только сожжёт трафик.
static ConVar gh_online_updaterate("gh_online_updaterate", "50",
	FCVAR_ARCHIVE,
	"How many position updates per second are sent to the ghost server.",
	true, 10.0f, true, 66.0f);

float GhostOnlineEngine::sendInterval() {
	float flRate = gh_online_updaterate.GetFloat();
	if (flRate < 10.0f) flRate = 10.0f;
	if (flRate > 66.0f) flRate = 66.0f;
	return 1.0f / flRate;
}

// During a race, whether a runner still sees the ghosts of non-participants.
// 0 (default) = hide spectators from runners.
static ConVar gh_online_race_spectators("gh_online_race_spectators", "0", FCVAR_ARCHIVE,
	"During an online race, show ghosts of non-participants to runners. 0 = hide them.");

// Автоматическое наблюдение для тех, кто в гонке не участвует.
static ConVar gh_online_race_autospectate("gh_online_race_autospectate", "1", FCVAR_ARCHIVE,
	"During an online race, put players who are not racing into spectator mode. 0 = leave them alone.");

sf::Packet& operator <<(sf::Packet& packet, GhostUtils::GhostData& data) {
	return packet << data.trailLength <<  data.trailRed << data.trailGreen << data.trailBlue << data.ghostRed << data.ghostGreen << data.ghostBlue;
}

sf::Packet& operator >>(sf::Packet& packet, GhostUtils::GhostData& data) {
	return packet >> data.trailLength >> data.trailRed >> data.trailGreen >> data.trailBlue >> data.ghostRed >> data.ghostGreen >> data.ghostBlue;
}

static unsigned ReceiveThread(void *params) {
	// The socket is non-blocking, so receive() returns immediately. We poll with a
	// short sleep, which also lets us notice shouldAct flipping to false and exit
	// cleanly instead of blocking forever inside receive().
	int batch = 0;
	while (GhostOnlineEngine::shouldAct) {
		sf::Packet pack;
		sf::IpAddress sender;
		unsigned short port;
		if ((GhostOnlineEngine::sendSock.receive(pack, sender, port) == sf::Socket::Done) && (pack.getDataSize() > 0)) {
			// Only trust packets coming from the configured server address.
			if (sender == GhostOnlineEngine::serverIPAddress && port == GhostOnlineEngine::serverEndpointPort
				&& pack.getDataSize() <= (size_t)GhostOnlineEngine::GH_ONLINE_DATAGRAM_MAX) {
				GhostOnlineEngine::getEngine()->receiveDatagram(&pack);
			}
		} else {
			// Nothing ready. A queue the main thread released by falling back to
			// legacy is replayed here, so it never waits for the next datagram.
			GhostOnlineEngine::getEngine()->receiveDatagram(NULL);
			// Yield briefly (line updates arrive ~every 40ms).
			ThreadSleep(15);
		}
		if (++batch >= 64) {
			batch = 0;
			ThreadSleep(1); // yield even when a sender never lets the socket drain
		}
	}
	Msg("Ghost online receive thread shutting down.\n");
	return 0;
}

void GhostOnlineEngine::addRun(GhostOnlineRun* run) {
	if (run) ghosts.AddToTail(run);
}

// --- Receive thread: protocol v2 gate ----------------------------------------
//
// Spec 3.1. The verdict on a datagram and everything it changes (mode, S, the
// queue, the counters, lastRecvTime) are taken under one lock: the main thread
// never sees half a decision, and a fallback it decides cannot strand a datagram
// queued in between. The parse runs after the lock is released: it takes the
// event lock again to enqueue, and the spray lock for sprays.
//
// Only datagrams that pass (V2 and LEGACY verdicts) bump lastRecvTime, so junk
// that is queued or dropped cannot keep a dead link "alive".
void GhostOnlineEngine::receiveDatagram(sf::Packet *pPack) {
	const unsigned char *p = pPack ? (const unsigned char *)pPack->getData() : NULL;
	const int n = pPack ? (int)pPack->getDataSize() : 0;
	const double flRecv = Plat_FloatTime();

	GhOnlineVerdict verdict = GH_PKT_DROP;
	bool bParse = false;
	int nReplay = 0;
	{
		AUTO_LOCK(m_eventMutex);
		if (p && n > 0) {
			verdict = GhOnlineWire_Classify(m_eMode, p, n, m_tokC);
			switch (verdict) {
			case GH_PKT_DROP:
				// Not from our server (or not a packet at all): nothing to keep.
				break;
			case GH_PKT_QUEUE:
				// Announcing, and not ours to judge yet. Past the cap it is lost: a
				// legacy host repeats what matters (heartbeat, roster on re-announce).
				if (m_nQueued < GH_ONLINE_QUEUE_MAX && n <= GH_ONLINE_DATAGRAM_MAX) {
					QueuedDatagram &q = m_queue[m_nQueued++];
					q.n = n;
					q.recvTime = flRecv;
					memcpy(q.data, p, n);
				}
				break;
			case GH_PKT_LEGACY:
				if (m_eMode == GH_ONLINE_ANNOUNCING) {
					// Announcing gives LEGACY only to a bare 07: a legacy host's
					// accept. Unless C was already seen: then the host is v2 and
					// prefixes everything, so this one is not from it.
					if (m_bSawPrefixed)
						break;
					m_eMode = GH_ONLINE_LEGACY;
					// Ruling 15: a bare 07 is as easy to forge as a refusal, so it
					// never releases a queued refusal (type 5) - a forged pair must
					// not break a connect to a v2 host (spec 3.1). Only the main
					// thread's fallback, after the announce gave v2 its chance,
					// replays one. A legacy host accepting us sends no refusal.
					{
						int nKept = 0;
						for (int i = 0; i < m_nQueued; i++) {
							if (m_queue[i].data[0] == 0x05)
								continue;
							if (nKept != i)
								m_queue[nKept] = m_queue[i];
							nKept++;
						}
						m_nQueued = nKept;
					}
					m_bReplayQueue = true;	// replayed below, ahead of the accept itself
				}
				lastRecvTime = flRecv;
				bParse = true;
				break;
			case GH_PKT_V2:
				m_bSawPrefixed = true;
				if (p[0] == GH_ONLINE_WIRE_TYPE_ACCEPTED) {
					// 07 C S. The verdict proves only C: S needs all 17 bytes, and a
					// host never sends a zero one. Either kind is ignored whole.
					if (n < 17)
						break;
					GhOnlineToken s;
					memcpy(s.b, p + 9, sizeof(s.b));
					if (GhOnlineWire_IsZero(s))
						break;
					// The newest accept wins: only the host knows C, and a fresh
					// session there has a fresh S.
					m_tokS = s;
					m_eMode = GH_ONLINE_V2;
					// Whatever waited for the host's version did not come from
					// it (a v2 host prefixes everything): a queued refusal, say.
					m_nQueued = 0;
					m_bReplayQueue = false;
				} else if (m_eMode == GH_ONLINE_LEGACY) {
					// Controller ruling 8. We took the host for legacy (its 07 C S
					// was lost, or a forged bare 07 got here first), but only a v2
					// host knows C. Back to announcing: unprefixed datagrams are not
					// believed any more, and syncHandshake re-announces with the
					// same C (within the announce tries) until 07 C S brings S.
					m_eMode = GH_ONLINE_ANNOUNCING;
					m_nQueued = 0;
					m_bReplayQueue = false;
				}
				lastRecvTime = flRecv;
				bParse = true;
				break;
			}
		}
		nReplay = takeReplayLocked();
	}

	// The replay first: those datagrams arrived before this one.
	for (int i = 0; i < nReplay; i++) {
		sf::Packet queued;
		queued.append(m_replay[i].data, m_replay[i].n);
		parsePacket(&queued, m_replay[i].recvTime);
	}
	if (!bParse) return;
	if (verdict == GH_PKT_V2) {
		// type C payload -> type payload: the 8 bytes of C come out, and the
		// parse below sees exactly what a legacy host would have sent.
		sf::Packet stripped;
		stripped.append(p, 1);
		if (n > 9)
			stripped.append(p + 9, n - 9);
		parsePacket(&stripped, flRecv);
	} else {
		parsePacket(pPack, flRecv);
	}
}

// m_eventMutex held. A fallback to legacy released the queue: hand it to the
// receive thread to parse, and count it as heard - it is believed from now on.
int GhostOnlineEngine::takeReplayLocked() {
	if (!m_bReplayQueue) return 0;
	m_bReplayQueue = false;
	const int nReplay = m_nQueued;
	for (int i = 0; i < nReplay; i++) {
		m_replay[i] = m_queue[i];
		if (m_queue[i].recvTime > lastRecvTime)
			lastRecvTime = m_queue[i].recvTime;
	}
	m_nQueued = 0;
	return nReplay;
}

// --- Receive thread: parse only ----------------------------------------------

void GhostOnlineEngine::parsePacket(sf::Packet *toRead, double flRecv) {
	unsigned char firstByte;
	if (!(*toRead >> firstByte)) return;

	OnlineEvent ev;
	memset(&ev, 0, sizeof(ev));
	ev.type = firstByte;
	ev.recvTime = flRecv;

	std::string name;
	switch (firstByte) {
	case 0x00: { // connect: name + 7 color bytes + optional notify byte
		if (!(*toRead >> name)) return;
		if (!(*toRead >> ev.trailLength >> ev.trailRed >> ev.trailGreen >> ev.trailBlue
				>> ev.ghostRed >> ev.ghostGreen >> ev.ghostBlue)) return;
		// notify: 1 = a fresh join we should announce, 0 = silent roster entry sent
		// to us on our own connect. Absent on older servers -> defaults to 0 (silent).
		unsigned char notify = 0;
		*toRead >> notify;
		ev.notify = notify;
		Q_strncpy(ev.name, name.c_str(), sizeof(ev.name));
		break;
	}
	case 0x01: { // runline: name + map + velocity + position + viewangles + optional paused byte
		std::string map;
		float vx, vy, vz, x, y, z, pitch, yaw;
		if (!(*toRead >> name >> map >> vx >> vy >> vz >> x >> y >> z >> pitch >> yaw)) return;
		if (map.find('\0') != std::string::npos || !GhInput::SafeIdentifier(map.c_str(), 31)) return;
		const float coordinates[] = { vx, vy, vz, x, y, z, pitch, yaw };
		for (int i = 0; i < ARRAYSIZE(coordinates); ++i)
			if (!GhInput::SaneNumber(coordinates[i])) return;
		Q_strncpy(ev.name, name.c_str(), sizeof(ev.name));
		Q_strncpy(ev.line.name, name.c_str(), sizeof(ev.line.name));
		Q_strncpy(ev.line.map, map.c_str(), sizeof(ev.line.map));
		ev.line.velX = vx; ev.line.velY = vy; ev.line.velZ = vz;
		ev.line.locX = x;  ev.line.locY = y;  ev.line.locZ = z;
		ev.line.pitch = pitch; ev.line.yaw = yaw;
		unsigned char paused = 0;	// absent from older servers -> not paused
		*toRead >> paused;
		ev.line.paused = paused;
		unsigned char weapon = 0;	// absent from older senders/hosts -> unknown weapon
		*toRead >> weapon;
		ev.line.weapon = weapon;
		// Stats (optional trailing floats; absent -> unknown). Shown by the
		// first-person spectator HUD.
		float hp = -1.0f, armor = -1.0f, clip = -1.0f, ammo = -1.0f;
		*toRead >> hp >> armor >> clip >> ammo;
		const float stats[] = { hp, armor, clip, ammo };
		for (int i = 0; i < ARRAYSIZE(stats); ++i)
			if (!GhInput::SaneNumber(stats[i])) return;
		ev.line.hp = hp; ev.line.armor = armor; ev.line.clip = clip; ev.line.ammo = ammo;
		// Held prop (optional trailing block): model ("" = nothing) + pos/ang.
		ev.line.heldModel[0] = 0;
		ev.line.heldX = ev.line.heldY = ev.line.heldZ = 0.0f;
		ev.line.heldPitch = ev.line.heldYaw = ev.line.heldRoll = 0.0f;
		std::string heldModel;
		if (*toRead >> heldModel) {
			// The six floats are read BEFORE the name is judged, so eyeZ and keys
			// behind them stay aligned whatever the name turns out to be.
			float hx = 0, hy = 0, hz = 0, hpch = 0, hyaw = 0, hroll = 0;
			if (!(*toRead >> hx >> hy >> hz >> hpch >> hyaw >> hroll)) return;
			const float transform[] = { hx, hy, hz, hpch, hyaw, hroll };
			for (int i = 0; i < ARRAYSIZE(transform); ++i)
				if (!GhInput::SaneNumber(transform[i])) return;
			// An odd prop name (backslashes from propdata gibs, "./models/...",
			// upper case) used to drop the whole position update. Now it is put
			// in canonical form like the .run reader does, and a name that is
			// still unusable only drops the prop mirror for this line.
			if (heldModel.find('\0') == std::string::npos
				&& GhInput::NormalizeModelPath(heldModel.c_str(), ev.line.heldModel, sizeof(ev.line.heldModel))
				&& ev.line.heldModel[0]) {
				ev.line.heldX = hx; ev.line.heldY = hy; ev.line.heldZ = hz;
				ev.line.heldPitch = hpch; ev.line.heldYaw = hyaw; ev.line.heldRoll = hroll;
			} else {
				ev.line.heldModel[0] = 0;
			}
		}
		// Eye height (optional trailing float; absent -> standing 64). Lets a
		// first-person spectator's camera crouch when the sender crouches.
		float eyeZ = 64.0f;
		*toRead >> eyeZ;
		if (!(eyeZ >= 0.0f && eyeZ <= 128.0f)) eyeZ = 64.0f;
		ev.line.eyeZ = eyeZ;
		// Keys held (optional trailing float; absent -> none). Drives the key
		// panel of anyone spectating this ghost in first person. Clamped to the
		// bits that exist: this arrives from another player's client, and a
		// float from the wire has no business indexing anything.
		// 2^23 - 1: every GhostKeyBit_t, and still an exactly representable
		// integer in the float this protocol carries everything in.
		float keys = 0.0f;
		*toRead >> keys;
		if (!(keys >= 0.0f && keys <= 8388607.0f)) keys = 0.0f;
		ev.line.keys = (float)((unsigned int)keys);
		break;
	}
	case 0x02: // race start - not implemented
	case 0x03: // race end - not implemented
		return;
	case 0x04: { // another user disconnected: name + optional reason code ("left"/"kick"/"timeout")
		if (!(*toRead >> name)) return;
		Q_strncpy(ev.name, name.c_str(), sizeof(ev.name));
		std::string reason;
		if (*toRead >> reason) Q_strncpy(ev.reason, reason.c_str(), sizeof(ev.reason));
		break;
	}
	case 0x05: { // this user being kicked
		std::string reason;
		if (!(*toRead >> reason)) return;
		Q_strncpy(ev.reason, reason.c_str(), sizeof(ev.reason));
		break;
	}
	case 0x07: // connect accepted by the server (a v2 host's S was read in receiveDatagram)
		break;
	case 0x0B: // heartbeat (no payload); receiveDatagram already bumped lastRecvTime
		return;
	case 0x08: { // race: force map load (map name)
		std::string map;
		if (!(*toRead >> map)) return;
		Q_strncpy(ev.label, map.c_str(), sizeof(ev.label));
		break;
	}
	case 0x09: { // race: server pause on/off + overlay label
		unsigned char on;
		std::string label;
		if (!(*toRead >> on >> label)) return;
		ev.pauseOn = on;
		Q_strncpy(ev.label, label.c_str(), sizeof(ev.label));
		break;
	}
	case 0x0A: { // race: per-player status (name + status + isRunner + optional underway)
		unsigned char status, runner;
		if (!(*toRead >> name >> status >> runner)) return;
		Q_strncpy(ev.name, name.c_str(), sizeof(ev.name));
		ev.raceStatus = status;
		ev.raceIsRunner = runner;
		// Хвостовое поле: у хоста постарше его нет, и тогда автоматического
		// наблюдения просто не будет - хуже прежнего не станет.
		unsigned char underway = 0;
		*toRead >> underway;
		ev.raceUnderway = underway;
		break;
	}
	case 0x0C: { // play a 2D sound on the client (countdown beeps, race hint)
		std::string sound;
		if (!(*toRead >> sound)) return;
		Q_strncpy(ev.label, sound.c_str(), sizeof(ev.label));
		break;
	}
	case 0x0D: { // spectate status: spectator name + target ghost name ("" = stopped)
		std::string target;
		if (!(*toRead >> name >> target)) return;
		Q_strncpy(ev.name, name.c_str(), sizeof(ev.name));
		Q_strncpy(ev.specTarget, target.c_str(), sizeof(ev.specTarget));
		break;
	}
	// gh: sprays. Handled where they land rather than through the event queue:
	// a chunk is 400 bytes and OnlineEvent is a fixed struct copied per event,
	// so routing them that way would make every heartbeat carry a spray-sized
	// hole. gh_spraynet.cpp does its own locking and hands the main thread a
	// finished blob, not four hundred pieces.
	case GH_SPRAY_PACKET_CHUNK:
		GhSprayNet_ReadChunk(toRead);
		return;
	case GH_SPRAY_PACKET_STAMP:
		GhSprayNet_ReadStamp(toRead);
		return;

	case 0x0E: { // the lobby's 7TV emote pack, already tagged by the host
		// One string, as before 2026-10-22, read off the datagram's own bytes (type
		// first, C already stripped): at most 39 bytes, the most client.dll keeps,
		// and only a value the launcher accepts. Anything else is dropped here,
		// before it is queued (gh_online_wire.h, pinned by online_wire_tests).
		if (!GhOnlineWire_ReadEmotePack((const unsigned char *)toRead->getData(), (int)toRead->getDataSize(),
				ev.label, sizeof(ev.label))) return;
		break;
	}
	case 0x06: { // chat message: id + name + text
		sf::Int32 id;
		std::string text;
		if (!(*toRead >> id >> name >> text)) return;
		// UDP can duplicate datagrams; the server stamps each message with a
		// unique id so we can drop repeats here on the receive thread.
		if (isDuplicateChatId(id)) return;
		ev.chatId = id;
		Q_strncpy(ev.name, name.c_str(), sizeof(ev.name));
		Q_strncpy(ev.chatMsg, text.c_str(), sizeof(ev.chatMsg));
		break;
	}
	default:
		return;
	}

	if (!name.empty() && (name.size() > 31 || name.find('\0') != std::string::npos)) return;
	enqueueEvent(ev);
}

bool GhostOnlineEngine::isDuplicateChatId(int id) {
	for (int i = 0; i < ARRAYSIZE(m_seenChatIds); i++) {
		if (m_seenChatIds[i] == id) return true;
	}
	m_seenChatIds[m_seenChatIdx] = id;
	m_seenChatIdx = (m_seenChatIdx + 1) % ARRAYSIZE(m_seenChatIds);
	return false;
}

void GhostOnlineEngine::enqueueEvent(const OnlineEvent& ev) {
	m_eventMutex.Lock();
	// Bound the queue: a long main-thread stall (e.g. a map load) must not let it grow forever.
	if (m_events.Count() >= 512) {
		// Prefer dropping a stale line (positions are refreshed constantly) so we never
		// lose a connect/disconnect, which are not resent.
		int drop = -1;
		for (int i = 0; i < m_events.Count(); i++) {
			if (m_events[i].type == 0x01) { drop = i; break; }
		}
		m_events.Remove(drop >= 0 ? drop : 0);
	}
	m_events.AddToTail(ev);
	m_eventMutex.Unlock();
}

// --- Main thread: drain and apply --------------------------------------------

void GhostOnlineEngine::processEvents() {
	// Before the transition check: it only decides whether sendFirstData runs
	// again, and that waits for the level on its own.
	syncHandshake();

	// Entities are being torn down / rebuilt during a transition; keep events queued
	// (bounded above) and apply them once the new level is up and the client is in
	// game: a chat line, join, force map or sound sent to it in the signon window
	// is discarded (or a Host_Error).
	if (inTransition || !GhostEngine::IsClientInGame()) return;

	CUtlVector<OnlineEvent> local;
	m_eventMutex.Lock();
	local.Swap(m_events);
	m_eventMutex.Unlock();

	int count = local.Count();
	for (int i = 0; i < count; i++) {
		// A kick/disconnect handled earlier in this batch tears everything down;
		// don't resurrect ghosts by applying the rest.
		if (!shouldAct) break;
		const OnlineEvent& ev = local[i];
		switch (ev.type) {
		case 0x00: applyConnect(ev); break;
		case 0x01: applyLine(ev); break;
		case 0x04: applyDisconnect(ev); break;
		case 0x05: applyKick(ev); break;
		case 0x06: applyChat(ev); break;
		case 0x07:
			// Once a session (m_bAcceptShown says why it can come twice).
			if (!m_bAcceptShown) {
				m_bAcceptShown = true;
				displaySystemMessage("Connected to the ghost server.");
			}
			break;
		case 0x08: applyForceMap(ev); break;
		case 0x09: applyServerPause(ev); break;
		case 0x0A: applyRaceStatus(ev); break;
		case 0x0C: applyPlaySound(ev); break;
		case 0x0D: applySpectate(ev); break;
		case 0x0E: applyEmotePack(ev); break;
		default: break;
		}
	}

	// After the batch, so an acknowledgement that arrived in it counts first.
	resendPendingCheckpoints();
}

void GhostOnlineEngine::applyConnect(const OnlineEvent& ev) {
	if (Q_strlen(ev.name) == 0) return;

	// Already on the roster: this is that player's appearance changing, not a
	// join. Recolour in place and say nothing - announcing it would print "X is
	// connecting!" every time somebody touched gh_ghost_color.
	if (GhostOnlineRun* pRun = getRun(ev.name)) {
		pRun->ghostData.ghostRed = ev.ghostRed;
		pRun->ghostData.ghostGreen = ev.ghostGreen;
		pRun->ghostData.ghostBlue = ev.ghostBlue;
		pRun->ghostData.trailRed = ev.trailRed;
		pRun->ghostData.trailGreen = ev.trailGreen;
		pRun->ghostData.trailBlue = ev.trailBlue;
		pRun->ghostData.trailLength = ev.trailLength;
		if (GhostOnlineEntity* pEnt = pRun->ent.Get())
			pEnt->UpdateColors(ev.ghostRed, ev.ghostGreen, ev.ghostBlue,
							   ev.trailRed, ev.trailGreen, ev.trailBlue);
		return;
	}

	Msg("%s is connecting!\n", ev.name);

	// A ceiling on the roster.
	//
	// Every entry news a run and spends an edict when it starts, and this ran
	// with no limit at all - so a hostile or simply broken host on the
	// configured gh_online_ip could exhaust the edict pool by announcing
	// players, and the failure lands as a Host_Error in the middle of a run.
	// 64 is twice the largest lobby the protocol's own slot limit allows.
	if (ghosts.Count() >= GH_ONLINE_MAX_GHOSTS) {
		Warning("Ignoring '%s': the host has announced %d players, which is more than this mod will hold.\n",
			ev.name, ghosts.Count());
		return;
	}

	GhostUtils::GhostData data;
	data.trailLength = ev.trailLength;
	data.trailRed = ev.trailRed; data.trailGreen = ev.trailGreen; data.trailBlue = ev.trailBlue;
	data.ghostRed = ev.ghostRed; data.ghostGreen = ev.ghostGreen; data.ghostBlue = ev.ghostBlue;

	GhostOnlineRun* run = new GhostOnlineRun(ev.name, data);
	run->StartRun();
	ghosts.AddToTail(run);
	Msg("Started run for %s!\n", ev.name);

	// A fresh join (not a silent roster entry from our own connect) -> announce it.
	if (ev.notify) {
		char line[128];
		Q_snprintf(line, sizeof(line), "%s joined the game", ev.name);
		displaySystemMessage(line);
	}
}

void GhostOnlineEngine::applyLine(const OnlineEvent& ev) {
	GhostOnlineRun* run = getRun(ev.name);
	if (!run) return;//unknown user - wait for its connect packet
	// Tracked before the playbackStopped bail-out, so the HUD resync after a
	// load still knows where this player is while their ghost is not drawn.
	Q_strncpy(run->lastMap, ev.line.map, sizeof(run->lastMap));
	// gh_stop_all_ghosts is up: keep the lobby slot fed with nothing. Without
	// this the next 20ms datagram would call StartRun and put the ghost right
	// back on screen.
	if (playbackStopped) return;
	if (!run->IsStarted()) {
		run->StartRun();
	}
	// Straight to the entity rather than through GhostOnlineRun::updateStep (the
	// same isActive check), because the arrival time has to come along: it is
	// what the interpolation spaces the snapshots by.
	GhostOnlineEntity* pEnt = run->ent.Get();
	if (pEnt && pEnt->isActive)
		pEnt->updateStep(ev.line, ev.recvTime);
}

void GhostOnlineEngine::applyDisconnect(const OnlineEvent& ev) {
	Msg("%s is disconnecting!\n", ev.name);
	GhostOnlineRun* run = getRun(ev.name);
	// Only announce leaves for ghosts we actually knew about (avoids phantom
	// "left" lines for a user whose connect we never received).
	bool hadRun = (run != NULL);
	if (run) run->EndRun();
	// A spray they were half way through sending can never finish now; free its
	// slot instead of holding one of the 16 until we disconnect.
	GhSprayNet_Forget(ev.name);

	if (hadRun) {
		char line[128];
		if (Q_strcmp(ev.reason, "kick") == 0)
			Q_snprintf(line, sizeof(line), "%s was kicked from the server", ev.name);
		else if (Q_strcmp(ev.reason, "timeout") == 0)
			Q_snprintf(line, sizeof(line), "%s timed out", ev.name);
		else
			Q_snprintf(line, sizeof(line), "%s left the game", ev.name);
		displaySystemMessage(line);
	}
}

void GhostOnlineEngine::applyKick(const OnlineEvent& ev) {
	Msg("Kicked from the online server! Reason: %s\n", ev.reason);
	// type 5 covers every server-initiated removal (kick, timeout, full, etc.),
	// so phrase it generically and show the server's reason.
	char line[160];
	if (Q_strlen(ev.reason) > 0)
		Q_snprintf(line, sizeof(line), "Disconnected from the ghost server: %s", ev.reason);
	else
		Q_strncpy(line, "Disconnected from the ghost server.", sizeof(line));
	displaySystemMessage(line);
	disconnect(false);
}

// Цвет ника в чате - это цвет призрака отправителя.
//
// Цвет уже лежит у нас: он приходит в пакете подключения и хранится в слоте
// игрока, поэтому спрашивать его у хоста незачем и протокол не меняется. Свой
// собственный цвет берётся из настроек - для себя слота призрака нет.
//
// Тёмный призрак читается на подложке чата плохо, а совсем чёрный не читается
// вовсе, поэтому цвет поднимается до различимой яркости. Поднимаются все три
// составляющие в одинаковой пропорции, так что оттенок остаётся тем же:
// фиолетовый призрак даёт фиолетовый ник, просто светлее.
static void GhOnline_NameColor(const char* name, int& r, int& g, int& b) {
	// Exact, tag included: the host echoes the roster's spelling, and a plain
	// "Bob" is somebody else while we are "Bob [GoldSrc]". Offline there is no
	// host to put a tag on the line, so our own solo chat carries plain gh_name.
	if (name && (Q_strcmp(name, GhostOnlineEngine::sessionName()) == 0
				|| (!GhostOnlineEngine::isOnline() && Q_strcmp(name, GhostRecord::getGhostName()) == 0))) {
		r = GhostEngine::ghostRed; g = GhostEngine::ghostGreen; b = GhostEngine::ghostBlue;
	} else if (GhostOnlineRun* run = GhostOnlineEngine::getEngine()->getRun(name)) {
		r = run->ghostData.ghostRed; g = run->ghostData.ghostGreen; b = run->ghostData.ghostBlue;
	} else {
		// Отправителя нет в списке (сообщение хоста или игрок уже вышел) -
		// прежний жёлтый
		r = 255; g = 220; b = 70;
		return;
	}

	// Воспринимаемая яркость по стандартным весам. 96 из 255 - граница, ниже
	// которой ник на тёмной подложке приходится угадывать.
	const int nLuma = (r * 299 + g * 587 + b * 114) / 1000;
	const int nMinLuma = 96;
	if (nLuma >= nMinLuma) return;

	if (nLuma <= 0) {
		// Абсолютно чёрный масштабировать не во что: пропорции нет
		r = g = b = nMinLuma;
		return;
	}

	r = MIN(255, r * nMinLuma / nLuma);
	g = MIN(255, g * nMinLuma / nLuma);
	b = MIN(255, b * nMinLuma / nLuma);
}

// Push a "name: text" chat line to the local client's chat HUD.
// Wire format of GhostChat: byte kind (0 = chat, 1 = system) + name + text +
// three colour bytes for the name.
void GhostOnlineEngine::displayChatMessage(const char* name, const char* text, int nSource, int nBadge, bool bFirst) {
	if (!name || !text || Q_strlen(name) == 0 || Q_strlen(text) == 0) return;
	// The console keeps the line as it always was. The crash log does not: a
	// Twitch chatter's or another player's name and message are theirs, and the
	// "name: text" shape cannot be told from any other console line by its text,
	// so the echo is marked for the crash log's console ring instead (D15).
	GhCrash_ChatEchoBegin();
	Msg("%s: %s\n", name, text);
	GhCrash_ChatEchoEnd();
	// In game only: outside processEvents and GhChat_Think (which hold their lines
	// until then) a caller in the signon window gets the console line above alone.
	CBasePlayer* player = GhostHud::Recipient();
	if (!player) return;

	int r = 255, g = 220, b = 70;
	GhOnline_NameColor(name, r, g, b);

	// A user message carries at most MAX_USER_MSG_DATA (255) bytes, and this one
	// was already over it: a 32-byte nick plus a 256-byte Twitch line comes to
	// nearly 300. The bytes that fall off are the ones at the END - the source
	// marker and the role badge - so a long chat line quietly lost its "[T]" and
	// its badge while a short one kept both. That is why this is bounded here
	// rather than by trimming the tail fields.
	const int nOverhead = 1					// kind
						+ Q_strlen(name) + 1	// name and its terminator
						+ 1						// the text's own terminator
						+ 3						// r, g, b
						+ 1						// source
						+ 1						// badge
						+ 4;					// slack for anything appended later
	int nRoom = MAX_USER_MSG_DATA - nOverhead;
	if (nRoom < 0)
		nRoom = 0;

	// Sized by the message limit rather than by the chat's own cap: whatever the
	// sender allows, nothing longer than this can travel anyway.
	char szText[MAX_USER_MSG_DATA];
	Q_strncpy(szText, text, MIN((int)sizeof(szText), nRoom + 1));

	// ONLY when the copy above actually cut something.
	//
	// Running this unconditionally ate the last character of every message that
	// ended in a multi-byte one: "ку" is D0 BA D1 83, the walk-back saw 0x83 as
	// a continuation byte, dropped it, then dropped the 0xD1 that led it - and
	// "ку" arrived as "к". Every Cyrillic line lost its last letter.
	if (Q_strlen(szText) < Q_strlen(text))
	{
		// Cutting at a byte can leave half a UTF-8 sequence, which the chat then
		// draws as a broken glyph. Walk back off any continuation bytes, then
		// off the lead byte they belonged to.
		int nCut = Q_strlen(szText);
		while (nCut > 0 && ((unsigned char)szText[nCut - 1] & 0xC0) == 0x80)
			szText[--nCut] = 0;
		if (nCut > 0 && ((unsigned char)szText[nCut - 1] & 0x80))
			szText[nCut - 1] = 0;
	}

	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostChat");
	{
		WRITE_BYTE(0);          // kind: normal chat
		WRITE_STRING(name);
		WRITE_STRING(szText);
		WRITE_BYTE(r);
		WRITE_BYTE(g);
		WRITE_BYTE(b);
		WRITE_BYTE(nSource);	// appended last: an older client just overflows and reads 0
		WRITE_BYTE(nBadge);		// and the same again for the role badge
		WRITE_BYTE(bFirst ? 1 : 0);	// and again: appended last, an old client reads 0
	}
	MessageEnd();
}

// Push a single system line (join/leave/kick/timeout/etc.) to the chat HUD.
void GhostOnlineEngine::displaySystemMessage(const char* text) {
	if (!text || Q_strlen(text) == 0) return;
	Msg("%s\n", text);
	CBasePlayer* player = GhostHud::Recipient();	// as displayChatMessage
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostChat");
	{
		WRITE_BYTE(1);          // kind: system message (no name)
		WRITE_STRING("");
		WRITE_STRING(text);
		// Цвет здесь не используется, но сообщение одно на оба вида, и
		// клиент читает поля по порядку: пропуск сдвинул бы разбор.
		WRITE_BYTE(255);
		WRITE_BYTE(220);
		WRITE_BYTE(70);
	}
	MessageEnd();
}

void GhostOnlineEngine::applyChat(const OnlineEvent& ev) {
	displayChatMessage(ev.name, ev.chatMsg);
}

// Shared pause path: set the flag, notify the client (overlay), drive the engine
// pause. The player can't lift it because sv_pausable is held at 0 for the whole
// race (the engine 'pause'/'unpause' command is refused while it's 0), so the
// pause key/ESC simply do nothing. We temporarily flip sv_pausable to 1 only for
// the instant our own setpause/unpause runs, then immediately block again.
void GhostOnlineEngine::setServerPause(bool on, const char* label) {
	m_bServerPaused = on;
	// Remembered so the overlay can be put back after a load (resyncClientHud).
	Q_strncpy(m_szPauseLabel, label ? label : "", sizeof(m_szPauseLabel));
	sendPauseHud(on, m_szPauseLabel);
	engine->ServerCommand(on ? "sv_pausable 1\nsetpause\nsv_pausable 0\n"
	                         : "sv_pausable 1\nunpause\nsv_pausable 0\n");
	engine->ServerExecute();
}

// The overlay alone. Nothing goes out while the client is loading: the client
// drops the overlay on every level shutdown, and resyncClientHud shows it again
// once it is back in game if the pause is still on - so "off" never needs
// re-sending, and an "on" sent into the signon window would just be lost.
void GhostOnlineEngine::sendPauseHud(bool on, const char* label) {
	if (!GhostEngine::IsClientInGame()) return;
	CBasePlayer* player = UTIL_GetLocalPlayer();
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostServerPause");
	{
		WRITE_BYTE(on ? 1 : 0);
		WRITE_STRING(label ? label : "");
	}
	MessageEnd();
}

// Put sv_pausable back to the value it had before the race forced it to 0.
void GhostOnlineEngine::restorePausable() {
	if (m_savedPausable == -999) return;
	char cmd[32];
	Q_snprintf(cmd, sizeof(cmd), "sv_pausable %d\n", m_savedPausable);
	engine->ServerCommand(cmd);
	engine->ServerExecute();
	m_savedPausable = -999;
}

// The race gate refused a force map or a pause (spec 3.4). Said in the plain
// console so it shows without developer 1, but once per 10 seconds at most: a
// forged flood must not be able to fill the console.
static void GhOnline_RaceGateRefused() {
	static double s_flLastSaid = -1.0e9;
	const double flNow = Plat_FloatTime();
	if (flNow - s_flLastSaid < 10.0) return;
	s_flLastSaid = flNow;
	Msg("Race: ignored force map/pause - not in a race lobby.\n");
}

// Race: the host tells us to load a map. Forward to client.dll, which runs it.
// Only inside the race lobby: the host sends it to runners alone, so anywhere
// else it is forged (the only defence against that on a legacy host; in v2 a
// second line behind C).
void GhostOnlineEngine::applyForceMap(const OnlineEvent& ev) {
	if (Q_strlen(ev.label) == 0) return;
	if (!GhOnlineWire_AllowForceMap(m_bLocalIsRunner, m_bJoinedRace)) {
		GhOnline_RaceGateRefused();
		return;
	}
	Msg("Race: loading map %s\n", ev.label);
	// A pending map change tears everything down; drop the pause flag so it can't
	// linger, but ARM us so we freeze at the pause point on the new map. The
	// client drops the overlay itself when the forced load shuts the level; it is
	// lifted here too in case that load never happens (no such save).
	if (m_bServerPaused)
		sendPauseHud(false, "");
	m_bServerPaused = false;
	m_szPauseLabel[0] = 0;
	m_bRaceArmed = true;
	// A new attempt: whatever the previous one still owed the host is moot.
	m_bStagePending = false;
	m_bFinishPending = false;
	// Block the player's pause/unpause for the whole race (remember the old value).
	{
		ConVarRef pausable("sv_pausable");
		if (m_savedPausable == -999) m_savedPausable = pausable.GetInt();
		pausable.SetValue(0);
	}
	CBasePlayer* player = GhostHud::Recipient();	// processEvents runs in game only
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostForceMap");
	{
		WRITE_STRING(ev.label);
	}
	MessageEnd();
}

// Race: host-driven pause on/off. The OFF (release) also disarms us so a later
// solo trainstation run won't freeze.
void GhostOnlineEngine::applyServerPause(const OnlineEvent& ev) {
	bool on = (ev.pauseOn != 0);
	// A pause only inside the race lobby (or armed for a race start), like the
	// force map above; a release always, since releasing is safe.
	if (!GhOnlineWire_AllowPause(on, m_bLocalIsRunner, m_bJoinedRace, m_bRaceArmed)) {
		GhOnline_RaceGateRefused();
		return;
	}
	// Already released (the host sends a release to every runner at race end,
	// and one reordered after our IN RACE status is a second copy): nothing to
	// lift. Re-running setServerPause(false) would end on its "sv_pausable 0"
	// after restorePausable already ran, leaving pausing blocked for the rest
	// of the session. The overlay went off with the first release.
	if (!on && !m_bServerPaused && !m_bRaceArmed) {
		m_bStagePending = false;
		restorePausable();	// no-op unless something still holds the old value
		return;
	}
	Msg("Race: server pause %s\n", on ? "ON" : "OFF");
	// The host pauses a runner when it stages them: our checkpoint 1 arrived.
	if (on) m_bStagePending = false;
	if (!on) m_bRaceArmed = false;
	setServerPause(on, ev.label);
	// The release ends the race for us - hand pausing back to the player.
	if (!on) restorePausable();
}

// Applied locally the instant we cross the pre-teleport pause point, so the
// freeze lands on the right frame instead of after a network round-trip.
void GhostOnlineEngine::raceLocalPause() {
	if (!m_bRaceArmed || m_bServerPaused) return;
	Msg("Race: reached the pause point - freezing.\n");
	setServerPause(true, "PAUSED BY SERVER");
}

// Race: per-player status. Update our server-side view (used to hide/show ghost
// models), then forward to the client HUD for the table column.
void GhostOnlineEngine::applyRaceStatus(const OnlineEvent& ev) {
	if (Q_strlen(ev.name) == 0) return;

	// Признак идущей гонки общий, а не персональный: он едет с каждым
	// изменением статуса и поэтому всегда свежий.
	m_bRaceUnderway = (ev.raceUnderway != 0);

	// Track our own participation and each ghost's runner flag. Exact on purpose:
	// the host echoes the name we announced, tag and all, and a plain "Bob" is
	// not us while we are "Bob [GoldSrc]".
	if (Q_strcmp(ev.name, sessionName()) == 0) {
		m_bLocalIsRunner = (ev.raceIsRunner != 0);

		// The release (packet 9, off) is a single unreliable datagram, and while
		// the pause is on GameFrame re-applies it every frame with sv_pausable 0 -
		// so losing it froze this runner for the whole race. The host pauses only
		// while staging and moves our status to IN RACE (3) right after the start
		// release, to DONE (4) on our finish and to NONE (0) when it drops us or
		// ends the race, each time after releasing us. Any of those is therefore
		// a second copy of the release. Deliberately NOT keyed on raceUnderway:
		// older hosts omit that byte, it reads as 0, and that would unfreeze
		// runners while they are still being staged.
		const bool bReleased = (ev.raceStatus == 3 || ev.raceStatus == 4 || ev.raceStatus == 0);
		if (bReleased && (m_bServerPaused || m_bRaceArmed)) {
			Msg("Race: our status shows the host released us - lifting the server pause.\n");
			m_bRaceArmed = false;
			if (m_bServerPaused)
				setServerPause(false, "");
			restorePausable();
		}
		// DONE (or the race being over) answers a pending finish checkpoint.
		if (ev.raceStatus == 4 || ev.raceStatus == 0)
			m_bFinishPending = false;
		// NONE: the host dropped us from the race or ended it, so whatever
		// /race or /ready we typed is spent. A later race needs a new one.
		if (ev.raceStatus == 0)
			m_bJoinedRace = false;
	}

	// Only an online player has a row for this: ourselves never do, and an
	// offline gh_play replay that shares the nick must not pick it up.
	GhostOnlineRun* run = getRun(ev.name);
	if (!run) return;
	run->raceStatus = ev.raceStatus;
	run->isRaceRunner = (ev.raceIsRunner != 0);
	sendRaceStatusHud(run);
}

// GhostRaceStatus: run pointer (the key GhostHud_AddGhost used) + status byte +
// isRunner byte. Skipped while the client is loading; resyncClientHud re-sends.
void GhostOnlineEngine::sendRaceStatusHud(GhostOnlineRun* run) {
	if (!run) return;
	CBasePlayer* player = GhostHud::Recipient();
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostRaceStatus");
	{
		WRITE_LONG((int)(size_t)run);
		WRITE_BYTE(run->raceStatus);
		WRITE_BYTE(run->isRaceRunner ? 1 : 0);
	}
	MessageEnd();
}

// GhostSpectate: run pointer of the spectator + name of the ghost they watch.
void GhostOnlineEngine::sendSpectateHud(GhostOnlineRun* run) {
	if (!run) return;
	CBasePlayer* player = GhostHud::Recipient();
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostSpectate");
	{
		WRITE_LONG((int)(size_t)run);
		WRITE_STRING(run->spectating);
	}
	MessageEnd();
}

// Race: the host asks every client to play a 2D sound (countdown beeps / hint).
// Forward the sound path to the client HUD, which plays it locally so the whole
// server hears the same beat.
void GhostOnlineEngine::applyPlaySound(const OnlineEvent& ev) {
	if (Q_strlen(ev.label) == 0) return;
	CBasePlayer* player = GhostHud::Recipient();	// processEvents runs in game only
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostPlaySound");
	{
		WRITE_STRING(ev.label);
	}
	MessageEnd();
}

// Spectate status of another player: forward to the client HUD so the player
// list can show "SPECTATING <target>" (empty target clears it).
void GhostOnlineEngine::applySpectate(const OnlineEvent& ev) {
	if (Q_strlen(ev.name) == 0) return;

	// Наблюдатель камерой едет туда же, куда смотрит, поэтому его собственная
	// позиция всё это время равна позиции того, за кем он наблюдает. Пока
	// призрак наблюдателя рисовался, у наблюдаемого перед носом ехала его
	// зелёная копия - ровно то, что видно на скриншоте. Запоминаем состояние
	// на слоте игрока, а прятать будет shouldDrawGhost.
	// No run, no row to label (see applyRaceStatus).
	GhostOnlineRun* run = getRun(ev.name);
	if (!run) return;
	Q_strncpy(run->spectating, ev.specTarget, sizeof(run->spectating));
	sendSpectateHud(run);
}

// The lobby's 7TV emote pack. The host carries the identifier and never the
// artwork, so all this does is hand the string across to client.dll, which owns
// the launcher pipe and the emote registry. Nobody joins a Twitch chat for it -
// which is the point: one shared vocabulary and not one foreign chat line.
//
// Already tagged when it arrives ("set:", "user:" or "twitch:"), because the
// three resolve through different 7TV endpoints and guessing here would be
// guessing on behalf of every player in the lobby.
//
// The host sends it twice per session (legacy: roster + confirmation; v2:
// confirmation + next heartbeat), so a repeat of the pack in force is a no-op;
// another value replaces it; an empty one never comes from the wire (parsePacket
// refuses it) - only leaving the server clears it.
void GhostOnlineEngine::applyEmotePack(const OnlineEvent& ev) {
	if (!GhOnlineWire_EmotePackIsNew(m_szEmotePack, ev.label)) return;
	Q_strncpy(m_szEmotePack, ev.label, sizeof(m_szEmotePack));
	m_bEmotePackDirty = true;
	flushEmotePack();
}

// Tells client.dll the lobby no longer names an emote pack. Same message as the
// pack itself, with an empty string: the client derives what is in force from
// the pack and the player's own channel, so clearing one simply lets the other
// take over. Part of the disconnect teardown (manual, kick, timeout).
void GhostOnlineEngine::clearEmotePack() {
	m_szEmotePack[0] = 0;
	m_bEmotePackDirty = true;
	flushEmotePack();
}

// Delivers the lobby's pack (or its absence) once the client can take a
// reliable message. Sent straight away, a pack arriving during a load, or a
// clear issued at the menu, was lost - and the old lobby's pack then stayed in
// force after a reconnect to a host without one. Retried by syncClientState
// every frame; the client ignores a repeat of what it already has.
void GhostOnlineEngine::flushEmotePack() {
	if (!m_bEmotePackDirty) return;
	CBasePlayer* player = GhostHud::Recipient();
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhEmotePack");
	{
		WRITE_STRING(m_szEmotePack);
	}
	MessageEnd();
	m_bEmotePackDirty = false;
}

// A race is "active" if the local player races or any ghost is a runner.
bool GhostOnlineEngine::isRaceActive() {
	if (m_bLocalIsRunner) return true;
	int size = ghosts.Count();
	for (int i = 0; i < size; i++)
		if (ghosts[i] && ghosts[i]->isRaceRunner) return true;
	return false;
}

// Visibility rule: a player who is watching somebody else is never drawn; after
// that, no race -> everyone shown. If the local player is a runner, hide
// non-runner (spectator) ghosts unless gh_online_race_spectators is on.
// Spectators see everyone.
bool GhostOnlineEngine::shouldDrawGhost(GhostOnlineRun* run) {
	if (!run) return true;
	// Наблюдающий игрок - это камера, а не бегун: его тело всё время стоит
	// там, куда он смотрит, и мешает именно тому, за кем он наблюдает.
	if (run->spectating[0]) return false;
	if (!isRaceActive()) return true;
	if (!m_bLocalIsRunner) return true;             // spectators see all
	if (run->isRaceRunner) return true;             // runners see other runners
	return gh_online_race_spectators.GetBool();      // spectators hidden unless cvar
}

// Кого показать тому, кто в гонке не участвует.
//
// Только участник на НАШЕЙ карте. Наблюдать за тем, кто на другой, технически
// можно - gh_spectate умеет догрузить его карту, - но здесь это делалось бы за
// человека и без спроса, а карта у него могла быть загружена не просто так.
GhostOnlineRun* GhostOnlineEngine::pickRaceSpectateTarget() {
	const char* curMap = STRING(gpGlobals->mapname);
	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostOnlineRun* run = ghosts[i];
		if (!run || !run->isRaceRunner) continue;
		// За наблюдающим наблюдать нечего: его призрак и так не рисуется
		if (run->spectating[0]) continue;
		GhostOnlineEntity* ent = run->ent.Get();
		if (!ent || !ent->isActive) continue;
		if (Q_stricmp(ent->GetCurrentMap(), curMap) != 0) continue;
		return run;
	}
	return NULL;
}

// Кто не бежит - тот смотрит.
//
// Две ситуации, ради которых это сделано: человек зашёл на сервер посреди
// гонки, и человек не написал /ready к моменту старта. В обеих он оказывался
// бегающим по той же карте среди участников. Видно его им и так не было
// (shouldDrawGhost прячет не-участников от бегунов), но сам он мешал себе:
// гонка идёт, а он занимается своим.
//
// Уводим ТОЛЬКО после лобби. Пока лобби открыто, у человека есть минута,
// чтобы передумать и написать /ready, и утаскивать его в наблюдение в этот
// момент значило бы отнимать у него эту минуту.
void GhostOnlineEngine::syncRaceSpectate() {
	// Starting or stopping a spectate prints to the chat (ClientPrint, a reliable
	// message): not in the load/signon window. The first in-game frame decides.
	if (!GhostEngine::IsClientInGame()) return;

	// The forced spectate is already over (gh_spectate_stop, the load/disconnect
	// hook, level teardown). Whatever spectate starts from now on is the
	// player's own, and the race ending must not stop it. Runs after
	// SpectateThink, and a cross-map follow keeps IsSpectating() true through the
	// load, so following a runner to the next map still counts as ours.
	if (m_bForcedSpectate && !GhostEngine::IsSpectating() && !GhostEngine::IsSpectatePending())
		m_bForcedSpectate = false;

	// Отключились - возвращаем, если уводили мы
	if (!shouldAct) {
		if (m_bForcedSpectate) {
			m_bForcedSpectate = false;
			GhostEngine::StopSpectate();
		}
		return;
	}

	const bool bWatch = m_bRaceUnderway && !m_bLocalIsRunner;

	if (!bWatch) {
		// Гонка кончилась (или мы в ней участвуем). Возвращаем в игру только
		// того, кого сами и увели: наблюдение, начатое игроком по своей воле,
		// не наше дело.
		if (m_bForcedSpectate) {
			m_bForcedSpectate = false;
			GhostEngine::StopSpectate();
		}
		return;
	}

	if (!gh_online_race_autospectate.GetBool()) return;
	// Уже смотрит - неважно, сам начал или мы
	if (GhostEngine::IsSpectating() || GhostEngine::IsSpectatePending()) return;

	// Идёт собственный забег - не трогаем. Наблюдение снимает игрока с ног, и
	// человек, у которого тикает таймер, потерял бы забег из-за чужой гонки.
	// Участникам он при этом всё равно не виден.
	if (BlaTimer::timer()->IsRunning() || BlaTimer::timer()->IsPendingStart()) return;

	// Цель может быть ещё не готова: сущность призрака не поднялась, идёт
	// загрузка карты, все участники сами в наблюдении. Пробовать каждый кадр
	// незачем.
	const float flNow = Plat_FloatTime();
	if (flNow - m_flLastAutoSpectate < 1.0f) return;
	m_flLastAutoSpectate = flNow;

	GhostOnlineRun* target = pickRaceSpectateTarget();
	if (!target) return;

	if (GhostEngine::BeginOnlineSpectate(target->ghostName)) {
		m_bForcedSpectate = true;
		displaySystemMessage("A race is running - you are watching it. It ends when the racers finish.");
	}
}

// Report a race checkpoint to the host (1 = pause point, 2 = finish).
//
// Время идёт хвостовыми полями: сервер читает их как необязательные, поэтому
// старый хост просто дочитывает пакет до отметки и на этом останавливается.
void GhostOnlineEngine::sendCheckpoint(unsigned char cp, float flIgtSeconds, float flLiveSplitSeconds) {
	if (!shouldAct) return;
	sendCheckpointRaw(cp, flIgtSeconds, flLiveSplitSeconds);

	// Arm the re-send for the two checkpoints a race waits on. The stage only
	// while we froze for the race; the finish only while we race - a solo finish
	// online is not something the host waits for.
	const double flNow = Plat_FloatTime();
	if (cp == 1 && m_bRaceArmed && m_bServerPaused) {
		m_bStagePending = true;
		m_flStageResendAt = flNow + GH_CHECKPOINT_RESEND_INTERVAL;
	} else if (cp == 2 && m_bLocalIsRunner && m_bRaceUnderway) {
		m_bFinishPending = true;
		m_flPendingIgt = flIgtSeconds;
		m_flPendingLs = flLiveSplitSeconds;
		m_flFinishResendAt = flNow + GH_CHECKPOINT_RESEND_INTERVAL;
		m_flFinishGiveUpAt = flNow + GH_CHECKPOINT_FINISH_GIVEUP;
	}
}

void GhostOnlineEngine::sendCheckpointRaw(unsigned char cp, float flIgtSeconds, float flLiveSplitSeconds) {
	sf::Packet pack;
	// Not before the host's version is known (Ruling 16). No race can be on
	// then anyway; a pending stage or finish is re-sent by its own timer.
	if (!beginPacket(pack, "r")) return;
	pack << sessionName() << cp << flIgtSeconds << flLiveSplitSeconds;
	sendSock.send(pack, serverIPAddress, serverEndpointPort);
}

// Main thread, from processEvents (every GameFrame, paused or not). The host
// treats repeats as no-ops (staged / finished are sets), so a duplicate that
// crosses the acknowledgement on the wire costs nothing.
void GhostOnlineEngine::resendPendingCheckpoints() {
	if (!shouldAct) {
		m_bStagePending = m_bFinishPending = false;
		return;
	}
	const double flNow = Plat_FloatTime();
	if (m_bStagePending) {
		// Released, disarmed or unpaused some other way: nothing to stage any more.
		if (!m_bRaceArmed || !m_bServerPaused) {
			m_bStagePending = false;
		} else if (flNow >= m_flStageResendAt) {
			sendCheckpointRaw(1, -1.0f, -1.0f);
			m_flStageResendAt = flNow + GH_CHECKPOINT_RESEND_INTERVAL;
		}
	}
	if (m_bFinishPending) {
		if (!m_bRaceUnderway || flNow >= m_flFinishGiveUpAt) {
			m_bFinishPending = false;
		} else if (flNow >= m_flFinishResendAt) {
			sendCheckpointRaw(2, m_flPendingIgt, m_flPendingLs);
			m_flFinishResendAt = flNow + GH_CHECKPOINT_RESEND_INTERVAL;
		}
	}
}

// Tell the host we started/stopped spectating a ghost. `target` is the watched
// ghost's name, or "" when we stopped. The host echoes it to everyone (packet
// 13) so the player list shows who is spectating whom.
bool GhostOnlineEngine::sendSpectate(const char* target) {
	if (!shouldAct) return false;
	sf::Packet pack;
	if (!beginPacket(pack, "s")) return false;
	pack << sessionName() << (target ? target : "");
	sendSock.send(pack, serverIPAddress, serverEndpointPort);
	return true;
}

// Called each GameFrame while connected: pushes a spectate-state update to the
// host only when it changes (edge-triggered), so we don't spam the wire.
// What was last sent is remembered only once it really went out: while the
// host's version is unknown nothing does (Ruling 16), and a change recorded as
// sent then was never sent again (T4-3). onSessionSettled forgets it as well,
// so the state goes out once more after every settle.
void GhostOnlineEngine::syncSpectateState() {
	if (!shouldAct) return;
	const char* cur = GhostEngine::IsSpectating() ? GhostEngine::GetSpectateTargetName() : "";
	if (Q_strcmp(cur, m_lastSentSpectate) != 0 && sendSpectate(cur))
		Q_strncpy(m_lastSentSpectate, cur, sizeof(m_lastSentSpectate));
}

// Locally forget any race/pause state (used on disconnect/timeout so nothing
// lingers into a fresh session or leaves the player stuck paused).
void GhostOnlineEngine::clearRaceState() {
	m_bRaceArmed = false;
	m_bLocalIsRunner = false;
	m_bJoinedRace = false;	// a /race typed to this host means nothing to the next one
	m_bRaceUnderway = false;
	m_bStagePending = false;
	m_bFinishPending = false;
	if (m_bServerPaused)
		setServerPause(false, "");
	restorePausable();	// hand pausing back to the player no matter how we exit
}

// Push the connected/disconnected flag to the client HUD whenever it changes,
// so the chat window knows if it may open. Runs once per GameFrame.
void GhostOnlineEngine::syncClientState() {
	// Same edge SpectateThink uses for its HUD: the first frame the client can
	// take reliable messages again after a load.
	{
		const bool bInGame = GhostEngine::IsClientInGame();
		if (bInGame && !m_bPrevClientInGame)
			resyncClientHud();
		m_bPrevClientInGame = bInGame;
	}

	// A pack (or the clear that leaving a lobby sends) still waiting for the
	// client to be in game.
	flushEmotePack();

	int desired = shouldAct ? 1 : 0;
	if (desired == m_lastSentState) return;
	// In game, not merely "a player exists": the first frame with a player after
	// a load is still the signon window, where a reliable message is discarded
	// (or a Host_Error). m_lastSentState only advances once this went out, so the
	// change is delivered on the first in-game frame instead of being lost.
	CBasePlayer* player = GhostHud::Recipient();
	if (!player) return;
	CSingleUserRecipientFilter user(player);
	user.MakeReliable();
	UserMessageBegin(user, "GhostOnlineState");
	{
		WRITE_BYTE(desired);
	}
	MessageEnd();
	// Leaving a ghost server gives the player their own emote channel back
	// (gh_presence.cpp: an empty GhEmotePack clears the lobby's pack). That is
	// done by disconnect() through clearEmotePack, not on this edge: a
	// disconnect and reconnect at the menu leaves no edge to see here.
	m_lastSentState = desired;
}

// Rebuild the client's ghost table and race pause overlay. The client clears
// both on every level shutdown, and nothing is sent to it while it loads, so
// rows added, removed or relabelled in that window (gh_load at the menu, a peer
// joining or leaving during a load, a disconnect from the menu) used to stay
// wrong for the rest of the session. AddGhost replaces a row with the same key,
// so a row that also arrived through its normal path is not doubled.
void GhostOnlineEngine::resyncClientHud() {
	GhostEngine* pSolo = GhostEngine::getEngine();
	for (int i = 0; i < pSolo->ghosts.Count(); i++) {
		GhostRun* r = pSolo->ghosts[i];
		if (r) GhostHud::hud()->AddGhost((size_t)r, r->ghostName, r->isPlaying ? r->currentMap : "Not playing yet!");
	}
	for (int i = 0; i < ghosts.Count(); i++) {
		GhostOnlineRun* r = ghosts[i];
		if (!r) continue;
		// The entity's next think refreshes map, distance and arrow; until then
		// (or with no entity at all under gh_stop_all_ghosts) the last known map.
		GhostHud::hud()->AddGhost((size_t)r, r->ghostName, r->lastMap[0] ? r->lastMap : "Unknown");
		// A fresh row has neither, so only what is actually set needs sending.
		if (r->raceStatus != 0 || r->isRaceRunner) sendRaceStatusHud(r);
		if (r->spectating[0]) sendSpectateHud(r);
	}
	if (m_bServerPaused)
		sendPauseHud(true, m_szPauseLabel);
}

// If the host has gone silent (link dropped, host crashed), tear down locally so
// we don't sit frozen under a race pause forever. Runs on the main thread.
void GhostOnlineEngine::checkConnectionTimeout() {
	// Until the announce is answered (or given up on) the host does not know our
	// endpoint and sends us nothing, so silence proves nothing yet. That matters
	// for gh_online_connect typed at a map-less menu: no GameFrame, no announce,
	// and the first frame of the next map used to time the session out before
	// the host had ever heard from us.
	if (!shouldAct || firstTime) return;
	double lastPacket;
	{
		AUTO_LOCK(m_eventMutex);
		lastPacket = lastRecvTime;
	}
	// A host that never answered is timed from our first announce, not from
	// gh_online_connect - or, once the announce gave up into legacy with no
	// answer at all, from that moment: a 1.2.0 host starts its heartbeats only
	// after our first line (GhOnlineWire_TimeoutBase).
	const double flBase = GhOnlineWire_TimeoutBase(lastPacket, s_flConnectFirstSent, s_flLegacyGiveUpAt);
	if (!GhOnlineWire_TimedOut(Plat_FloatTime(), flBase, GH_CLIENT_TIMEOUT)) return;
	Msg("Lost connection to the ghost server (no response). Disconnecting.\n");
	displaySystemMessage("Lost connection to the ghost server.");
	disconnect(false);	// clears race state + lifts any server pause
}

GhostOnlineRun* GhostOnlineEngine::getRun(const char* nameOfGhost) {
	size_t size = ghosts.Count();
	for (unsigned int i = 0; i < size; i++) {
		if (Q_strcmp(ghosts[i]->ghostName, nameOfGhost) == 0) {
			return ghosts[i];
		}
	}
	return NULL;
}

GhostOnlineRun* GhostOnlineEngine::findRunByTypedName(const char* typed) {
	if (!typed || !typed[0]) return NULL;
	// The exact spelling wins: "Bob" and "Bob [GoldSrc]" can both be on the
	// roster, and whichever was typed in full is the one meant.
	if (GhostOnlineRun* run = getRun(typed)) return run;
	const int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		if (ghosts[i] && sameNameIgnoringTag(ghosts[i]->ghostName, typed))
			return ghosts[i];
	}
	return NULL;
}

GhostOnlineRun* GhostOnlineEngine::getRun(GhostOnlineEntity* ent) {
	size_t size = ghosts.Count();
	for (unsigned int i = 0; i < size; i++) {
		if (ghosts[i]->ent) {
			if (ghosts[i]->ent == ent) return ghosts[i];
		}
	}
	return NULL;
}

// Hard-enforced connect cooldown. Deliberately NOT a ConVar: players must not be
// able to zero it out and spam the server (the server rate-limits too).
static const float GH_CONNECT_COOLDOWN = 5.0f;
static float s_flLastConnectAttempt = -999.0f;

void GhostOnlineEngine::connect() {
	if (shouldAct) {
		Msg("Already connected!\n");
		return;
	}
	float flNow = Plat_FloatTime();
	float flRemaining = GH_CONNECT_COOLDOWN - (flNow - s_flLastConnectAttempt);
	if (flRemaining > 0.0f) {
		Msg("gh_online_connect: please wait %.1f second(s) before trying again.\n", flRemaining);
		return;
	}
	s_flLastConnectAttempt = flNow;
	// Bind a local ephemeral port (we send to the server's port; we don't share it).
	if (sendSock.bind(sf::Socket::AnyPort) != sf::Socket::Done) {
		Msg("Failed to bind socket!\n");
		return;
	}
	sendSock.setBlocking(false);
	serverIPAddress = serverIP.GetString();
	const int configuredPort = serverPort.GetInt();
	if (serverIPAddress == sf::IpAddress::None || configuredPort < 1 || configuredPort > 65535) {
		Warning("Invalid ghost server address or port.\n");
		sendSock.unbind();
		return;
	}
	serverEndpointPort = (unsigned short)configuredPort;

	// Clear anything left over from a previous session before the thread starts,
	// and start protocol v2 over: a new C for the new port, the host's version
	// unknown again, no S, nothing queued. The previous receive
	// thread was joined by disconnect(), so nothing else reads these right now;
	// the lock is for form.
	{
		const GhOnlineToken c = GhOnline_DrawNonce();
		GhostOnlineEngine* pEngine = getEngine();
		AUTO_LOCK(pEngine->m_eventMutex);
		pEngine->m_events.RemoveAll();
		pEngine->m_eMode = GH_ONLINE_ANNOUNCING;
		pEngine->m_tokC = c;
		memset(&pEngine->m_tokS, 0, sizeof(pEngine->m_tokS));
		pEngine->m_bSawPrefixed = false;
		pEngine->m_bReplayQueue = false;
		pEngine->m_nQueued = 0;
	}
	getEngine()->m_bAcceptShown = false;
	getEngine()->m_bAppearanceHeld = false;	// the announce carries the current colours

	// Forget chat ids from the previous session: a restarted server counts from 1
	// again, and stale ids here would wrongly swallow its first messages.
	memset(getEngine()->m_seenChatIds, 0, sizeof(getEngine()->m_seenChatIds));
	getEngine()->m_seenChatIdx = 0;

	firstTime = true;
	GhOnline_ResetAnnounce();	// the announce (and the name it pins) is this session's
	nextTime = 0.0f;
	lastRecvTime = Plat_FloatTime();	// don't time out before the first heartbeat
	// A failed thread start must restore the disconnected state.
	//
	// It used to be set first, so a failed CreateSimpleThread left the mod
	// believing it was online: every send path fires, nothing ever arrives,
	// and the only symptom is a lobby where nobody answers. Every other
	// thread start in this tree checks the handle (GhostRecord.cpp,
	// gh_lsmirror.cpp); this one did not.
	// The worker may execute immediately, so publish its flag first.
	shouldAct = true;
	m_hThread = CreateSimpleThread(ReceiveThread, NULL);
	if (!m_hThread) {
		shouldAct = false;
		Warning("Could not create the receive thread - not connecting.\n");
		sendSock.unbind();
		return;
	}
	Msg("Connected to %s:%d and created the receive thread!\n", serverIPAddress.toString().c_str(), serverPort.GetInt());
}

ConCommand connect_con("gh_online_connect", GhostOnlineEngine::connect, "Connects to the Online server using the IP specified in\ngh_online_ip", 0);

void GhostOnlineEngine::EndRun(GhostOnlineRun* run) {
	if (run) {
		ghosts.FindAndRemove(run);
		delete run;
	}
}

// Clears every ghost_online_entity standing on the map, plus the trail and held
// prop each of them made for itself. Nothing outside this mod spawns that
// class, so the sweep can only ever reach our own ghosts - a mapper's
// env_spritetrail or prop is never a candidate.
//
// Two things land here. Savegames written before online ghosts became
// FCAP_DONT_SAVE still carry them, and they come back owned by nobody: no
// GhostOnlineRun points at them, so nothing removes them, while ResetGhosts
// spawns a fresh set alongside. And a session that ended badly can leave its
// own strays behind. Either way they used to pile up one lobby per save/load
// until the edict table ran out.
static void GhOnline_RemoveStrayGhostEntities() {
	int nRemoved = 0;
	CBaseEntity* pEnt = gEntList.FindEntityByClassname(NULL, "ghost_online_entity");
	while (pEnt) {
		// UTIL_Remove only marks the entity, so the list stays walkable; still,
		// take the next one before touching this one.
		CBaseEntity* pNext = gEntList.FindEntityByClassname(pEnt, "ghost_online_entity");
		if (GhostOnlineEntity* pGhost = dynamic_cast<GhostOnlineEntity*>(pEnt))
			pGhost->RemoveOwnedEntities();
		UTIL_Remove(pEnt);
		nRemoved++;
		pEnt = pNext;
	}
	if (nRemoved > 0)
		Msg("Cleared %d leftover online ghost entity(s).\n", nRemoved);
}

void GhostOnlineEngine::ResetGhosts() {
	// Clear the map first, then give every run exactly one new entity. Doing it
	// the other way round would sweep away the ghosts we just made.
	GhOnline_RemoveStrayGhostEntities();

	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostOnlineRun* it = ghosts[i];
		// Level changes and save/load both land here. Respawning while
		// gh_stop_all_ghosts is up would silently undo it.
		if (it && !playbackStopped) it->StartRun();
	}
	inTransition = false;
	// gpGlobals->curtime restarts each level, so rebase the send cadence to fire
	// immediately on the new map. We do NOT re-announce (firstTime) here: the server
	// keeps us registered across our map changes, and re-sending connect every level
	// just spams duplicate-connect retries.
	nextTime = 0.0f;
}

// gh_stop_all_ghosts, online half. Deliberately NOT stopAllRuns(): that ends
// each run for good (GhostOnlineEngine::EndRun deletes it), which would drop
// every connected player's lobby slot. Here the runs survive and only their
// entities go, so resumeAllPlayback() can bring everyone back.
void GhostOnlineEngine::stopAllPlayback() {
	playbackStopped = true;

	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostOnlineRun* it = ghosts[i];
		if (it) it->StopPlayback();
	}

	// UTIL_Remove only marks for deletion, so the sweep below runs against
	// entities that are still present this frame; it is here for ghosts no run
	// points at any more (restored from a save, orphaned by a level change).
	GhOnline_RemoveStrayGhostEntities();
}

void GhostOnlineEngine::resumeAllPlayback() {
	if (!playbackStopped) return;
	playbackStopped = false;

	// The next datagram would restart each run on its own, but a player who is
	// idle sends nothing; respawn explicitly so nobody stays invisible.
	int size = ghosts.Count();
	for (int i = 0; i < size; i++) {
		GhostOnlineRun* it = ghosts[i];
		if (it) it->StartRun();
	}
}

void GhostOnlineEngine::stopAllRuns() {
	if (!isActive()) return;
	GhostOnlineRun* it = ghosts[0];
	if(it) it->EndRun();
	stopAllRuns();
}


void GhostOnlineEngine::disconnect(bool gameShutdown) {

	if (!shouldAct) {
		Msg("Not connected to anything!\n");
		return;
	}

	// Leaving the server (manual, kick, timeout) must never leave the player
	// stuck under a race pause or with race UI still up.
	getEngine()->clearRaceState();
	// ...nor with the lobby's 7TV pack in place of their own channel. Sent now
	// if the client is in game, otherwise as soon as it is (flushEmotePack).
	// Not at DLL shutdown: there is no client left to tell.
	if (!gameShutdown)
		getEngine()->clearEmotePack();

	// Best-effort goodbye to the server, under the name it knows us by (and,
	// in v2, with S - a v2 host ignores a goodbye without it). Not while the
	// host's version is unknown (Ruling 16): a v2 host would drop it, and a
	// session nobody confirmed is swept by the host on its own.
	sf::Packet pack;
	if (beginPacket(pack, "d")) {
		pack << sessionName();
		sendSock.send(pack, serverIPAddress, serverEndpointPort);
	}

	// Stop and join the receive thread before we touch the socket, so it can never
	// be mid-receive while we unbind underneath it.
	shouldAct = false;
	if (m_hThread) {
		ThreadJoin(m_hThread);
		ReleaseThreadHandle(m_hThread);
		m_hThread = NULL;
	}
	sendSock.unbind();

	// Drop events the thread queued but we never got to, and the datagrams that
	// were still waiting for the host's version. The mode and S stay until the
	// next connect.
	getEngine()->m_eventMutex.Lock();
	getEngine()->m_events.RemoveAll();
	getEngine()->m_nQueued = 0;
	getEngine()->m_bReplayQueue = false;
	getEngine()->m_eventMutex.Unlock();

	// Half-assembled sprays belong to the lobby we are leaving. Kept, they
	// would meet the next host with a slot table already full of strangers and
	// a stamp queue for people who are not here - and a spray arriving on the
	// next server could be completed out of pieces from this one. Only now: the
	// receive thread writes spray state directly (not through the event queue),
	// so until it was joined a chunk could land right after the reset.
	GhSprayNet_Reset();

	nextTime = 0.0f;
	firstTime = true;
	GhOnline_ResetAnnounce();

	if (!gameShutdown) {
		getEngine()->stopAllRuns();
		// stopAllRuns ends every run it knows about; this catches anything it
		// could not reach (a run whose entity was replaced behind its back by an
		// older build, a ghost restored from a pre-fix save) so leaving the
		// server always leaves the map clean.
		GhOnline_RemoveStrayGhostEntities();
	}
}

static void discon() {
	GhostOnlineEngine::getEngine()->disconnect(false);
}

ConCommand disconnect_con("gh_online_disconnect", discon, "Disconnects from the Online server.", 0);

// client.dll's game menu shows Disconnect and Start race only while this says
// connected (gh_serverlist.cpp, also at the main menu, where no user message
// reaches the client). Handed out through the CreateInterface factory both
// DLLs already use: a getter, so no export, cvar or command is added.
static bool GhOnline_IsConnectedForMenu() { return GhostOnlineEngine::isOnline(); }
static void* GhOnline_MenuStateGetter() { return (void*)&GhOnline_IsConnectedForMenu; }
static InterfaceReg s_GhOnlineMenuStateReg(GhOnline_MenuStateGetter, "GhOnlineMenuState001");

bool GhostOnlineEngine::isActive() {
	return ghosts.Count() > 0;
}


// Called every GameFrame while firstTime is set (in game, not mid-transition).
// Sends the 'c' announce and repeats it until the host answers; see
// GH_CONNECT_RETRY_INTERVAL for why it is not fire-and-forget any more.
void GhostOnlineEngine::sendFirstData() {
	if (!shouldAct) return;
	const double flNow = Plat_FloatTime();
	if (s_nConnectTries > 0) {
		GhOnlineMode mode;
		bool bHaveS;
		{
			AUTO_LOCK(m_eventMutex);
			mode = m_eMode;
			bHaveS = !GhOnlineWire_IsZero(m_tokS);
		}
		// We are in once the host's version is known: a v2 host gave us S (07 C
		// S), or the host turned out to be legacy (its bare 07, or the fallback
		// below). Not merely "something arrived" any more, as before protocol v2:
		// while announcing, whatever comes without C is not believed yet, and a v2
		// host that has not given us S cannot use anything we send.
		if ((mode == GH_ONLINE_V2 && bHaveS) || mode == GH_ONLINE_LEGACY) {
			const GhOnlineMode ePrev = s_eSettledMode;
			firstTime = false;
			s_eSettledMode = mode;
			if (mode == GH_ONLINE_LEGACY)
				DevMsg("gh_online: the ghost server speaks the legacy protocol (no protocol v2).\n");
			else
				DevMsg("gh_online: protocol v2 with the ghost server.\n");
			onSessionSettled(ePrev, mode);
			// The host has none of our spray in a new session; upload it now that
			// a piece can no longer arrive ahead of the announce.
			GhSprayNet_OnSessionStart();
			return;
		}
		if (flNow - s_flConnectLastSent < GH_CONNECT_RETRY_INTERVAL) return;
		// A re-announce is due. First: is the host legacy and its bare 07 lost?
		// Something has been talking to us (queued), none of it carried C, and the
		// host has had two announces to answer 07 C S. Then the queue is believed
		// after all and replayed by the receive thread - a queued refusal (type 5)
		// takes effect only here, so a forged one cannot spoil a v2 connect.
		bool bFellBack = false;
		{
			AUTO_LOCK(m_eventMutex);
			if (m_eMode == GH_ONLINE_ANNOUNCING
				&& GhOnlineWire_ShouldFallBack(m_nQueued, m_bSawPrefixed, s_nConnectTries)) {
				m_eMode = GH_ONLINE_LEGACY;
				m_bReplayQueue = true;
				bFellBack = true;
			}
		}
		if (bFellBack) {
			const GhOnlineMode ePrev = s_eSettledMode;
			firstTime = false;
			s_eSettledMode = GH_ONLINE_LEGACY;
			DevMsg("gh_online: no protocol v2 answer - talking to the ghost server as a legacy one.\n");
			onSessionSettled(ePrev, GH_ONLINE_LEGACY);
			GhSprayNet_OnSessionStart();
			return;
		}
		if (s_nConnectTries >= GH_CONNECT_MAX_TRIES) {
			// The tries are spent with neither kind of 07 and nothing queued to
			// fall back on. Since nothing but 'c' goes out while announcing
			// (Ruling 16), staying silent here would lose the one case the old
			// client healed by talking: a host before 1.3.0 whose bare 07 was
			// lost in an empty lobby sends an unconfirmed session nothing more,
			// so only our first unsigned packet confirms it and starts its
			// heartbeats. So with nothing carrying C, settle on legacy
			// (GhOnlineWire_GiveUpMode); a 07 C S that still comes heals it to
			// v2 (syncHandshake). With C seen the host is v2 and never gave us
			// S: stay announcing, send nothing, and let checkConnectionTimeout
			// end the session, timed from the first announce. Either way the
			// receive thread may have moved the mode since the top of this
			// function; then the next frame settles on that instead.
			GhOnlineMode eGiveUp;
			bool bStillAnnouncing;
			{
				AUTO_LOCK(m_eventMutex);
				eGiveUp = GhOnlineWire_GiveUpMode(m_bSawPrefixed);
				bStillAnnouncing = (m_eMode == GH_ONLINE_ANNOUNCING);
				if (bStillAnnouncing && eGiveUp == GH_ONLINE_LEGACY) {
					m_eMode = GH_ONLINE_LEGACY;
					m_bReplayQueue = true;	// whatever was queued since the last check
				}
			}
			if (!bStillAnnouncing) return;
			const GhOnlineMode ePrev = s_eSettledMode;
			firstTime = false;
			s_eSettledMode = eGiveUp;
			if (eGiveUp == GH_ONLINE_LEGACY) {
				// The timeout starts over here (checkConnectionTimeout): the host
				// may only begin talking once our first line reaches it.
				s_flLegacyGiveUpAt = flNow;
				DevMsg("gh_online: no answer to the announce - talking to the ghost server as a legacy one.\n");
				onSessionSettled(ePrev, GH_ONLINE_LEGACY);
				GhSprayNet_OnSessionStart();
			}
			// Still announcing: nothing could go out, so no upload starts; the
			// settle on v2 that a late 07 C S brings starts it.
			return;
		}
	} else {
		// The first announce pins the name for the whole session - the announced
		// form of gh_name, which under -truehl1 carries GH_GOLDSRC_TAG.
		GhOnline_AnnouncedName(GhostRecord::getGhostName(), s_szSessionName, sizeof(s_szSessionName));
		s_szRenameWarned[0] = 0;
		s_flConnectFirstSent = flNow;
	}
	// The v2 announce: the legacy 'c' plus u8(2) and our C. Every host before
	// v2 stops reading after the colours, so the tail costs them nothing. A
	// re-announce keeps the same C: a v2 host that has not yet seen a packet
	// signed with S answers it with the same 07 C S, which is how a lost accept
	// heals.
	GhOnlineToken c;
	{
		AUTO_LOCK(m_eventMutex);
		c = m_tokC;
	}
	unsigned int nNonceHi, nNonceLo;
	GhOnlineWire_ToU32(c, nNonceHi, nNonceLo);
	// ghserver 1.4.0's identity block after C (see GhOnline_LaunchedFromHlsr). Every re-announce
	// carries the same block; the host keeps what the announce that registered us said.
	unsigned char identity[GH_ONLINE_IDENTITY_BYTES];
	GhOnlineWire_BuildIdentity(identity, GhOnline_LaunchedFromHlsr(), GhOnline_LocalSteamId());
	sf::Packet pack;
	beginPacket(pack, "c");
	pack << sessionName() << GhostEngine::trailLength << GhostEngine::trailRed << GhostEngine::trailGreen << GhostEngine::trailBlue
		<< GhostEngine::ghostRed << GhostEngine::ghostGreen << GhostEngine::ghostBlue
		<< (sf::Uint8)2 << (sf::Uint32)nNonceHi << (sf::Uint32)nNonceLo;
	pack.append(identity, sizeof(identity));
	sendSock.send(pack, serverIPAddress, serverEndpointPort);
	s_flConnectLastSent = flNow;
	++s_nConnectTries;
	// firstTime stays set, so GameFrame keeps calling this until the host answers.
	// Note: we do NOT announce "Connected" here. The server confirms with a
	// type-7 accept (shown then), or rejects with type-5 (e.g. name in use),
	// so we never show a premature "Connected" that's immediately undone.
}

// The same seven bytes the connect packet carries, sent again when they change.
//
// Colours used to travel exactly once, at connect, and nothing ever refreshed
// them: someone who changed gh_ghost_color mid-session kept their old colour on
// every other screen until they reconnected. The host relays this to the rest of
// the lobby as an ordinary roster entry, so a client that predates it simply
// ignores an opcode it does not know.
void GhostOnlineEngine::sendAppearance() {
	if (!shouldAct) return;
	sf::Packet pack;
	if (!beginPacket(pack, "v")) {
		// The host's version is not known yet (Ruling 16). The announce in
		// flight may carry the old colours, so this goes out at the settle
		// instead (onSessionSettled, T4-3).
		m_bAppearanceHeld = true;
		return;
	}
	pack << sessionName()
		 << GhostEngine::trailLength << GhostEngine::trailRed << GhostEngine::trailGreen << GhostEngine::trailBlue
		 << GhostEngine::ghostRed << GhostEngine::ghostGreen << GhostEngine::ghostBlue;
	sendSock.send(pack, serverIPAddress, serverEndpointPort);
}

// Main thread, wherever the announce phase settles on v2 or legacy (sendFirstData,
// syncHandshake). Spectate and appearance go to the host only when they change,
// so a change nothing could carry yet - held back while announcing (Ruling 16),
// or sent without S to a host that then turned out to be v2 - would otherwise be
// wrong in the lobby for the whole session (T4-3).
void GhostOnlineEngine::onSessionSettled(GhOnlineMode ePrevSettled, GhOnlineMode eSettled) {
	// Forgotten, so syncSpectateState sends the current state on the next frame
	// if there is one to send. A new host also never heard the last session's.
	m_lastSentSpectate[0] = 0;
	const bool bResend = GhOnlineWire_ResendAppearanceAtSettle(m_bAppearanceHeld, ePrevSettled, eSettled);
	m_bAppearanceHeld = false;
	if (bResend)
		sendAppearance();
}

void GhostOnlineEngine::sendLine(OnlineRunLine l) {
	if (!shouldAct) return;
	sf::Packet pack;
	// sessionName, not l.name: the line is built from the live gh_name, and the
	// host would refuse every position of a renamed session. No line goes out
	// before the host's version is known (Ruling 16): a v2 host drops one
	// without S, and a legacy one answers within a round trip anyway.
	if (!beginPacket(pack, "l")) return;
	pack << sessionName() << l.map << l.velX << l.velY << l.velZ << l.locX << l.locY << l.locZ << l.pitch << l.yaw << l.paused << l.weapon
	     << l.hp << l.armor << l.clip << l.ammo
	     << l.heldModel << l.heldX << l.heldY << l.heldZ << l.heldPitch << l.heldYaw << l.heldRoll
	     << l.eyeZ << l.keys;
	sendSock.send(pack, serverIPAddress, serverEndpointPort);
}

// gh: see the note in the header. The socket and the port stay here.
void GhostOnlineEngine::sendRaw(sf::Packet &pack) {
	if (!shouldAct) return;
	sendSock.send(pack, serverIPAddress, serverEndpointPort);
}

bool GhostOnlineEngine::beginPacket(sf::Packet &pack, const char *pszOp) {
	GhostOnlineEngine* pEngine = getEngine();
	GhOnlineMode mode;
	GhOnlineToken s;
	{
		AUTO_LOCK(pEngine->m_eventMutex);
		mode = pEngine->m_eMode;
		s = pEngine->m_tokS;
	}
	const bool bHaveS = !GhOnlineWire_IsZero(s);
	const bool bAnnounce = (Q_strcmp(pszOp, "c") == 0);
	if (!GhOnlineWire_MaySend(mode, bHaveS, bAnnounce))
		return false;
	pack << pszOp;
	if (GhOnlineWire_SignWithS(mode, bHaveS)) {
		unsigned int nHi, nLo;
		GhOnlineWire_ToU32(s, nHi, nLo);
		pack << (sf::Uint32)nHi << (sf::Uint32)nLo;
	}
	return true;
}

GhOnlineMode GhostOnlineEngine::protocolMode() {
	GhostOnlineEngine* pEngine = getEngine();
	AUTO_LOCK(pEngine->m_eventMutex);
	return pEngine->m_eMode;
}

// Main thread, every frame (processEvents). sendFirstData settles the announce
// phase once, but the receive thread can still move the mode afterwards:
// - to v2: a 07 C S after we settled on legacy, or after we gave up. Everything
//   we sent since went without S and was dropped by the v2 host, so the announce
//   phase runs again: it settles on v2 at once and restarts the spray upload;
// - back to announcing (ruling 8): a datagram with C while we took the host for
//   legacy. The announce phase runs again and re-announces with the same C,
//   within the announce tries, until 07 C S brings S;
// - to legacy, after we gave up still announcing. Since the give-up settles on
//   legacy whenever nothing carried C (GhOnlineWire_GiveUpMode), it stays
//   announcing only when C was seen, and then neither a bare 07 nor the
//   fallback below can move it; both are kept as guards. If it does happen,
//   nothing was sent while announcing (Ruling 16), so it settles like any
//   other legacy settle.
void GhostOnlineEngine::syncHandshake() {
	if (!shouldAct || firstTime) return;
	bool bRearm = false;
	bool bSettledLegacy = false;
	GhOnlineMode ePrev = s_eSettledMode;
	{
		AUTO_LOCK(m_eventMutex);
		if (s_eSettledMode == GH_ONLINE_ANNOUNCING && m_eMode == GH_ONLINE_ANNOUNCING
			&& GhOnlineWire_ShouldFallBack(m_nQueued, m_bSawPrefixed, s_nConnectTries)) {
			m_eMode = GH_ONLINE_LEGACY;
			m_bReplayQueue = true;
		}
		if (m_eMode != s_eSettledMode) {
			if (m_eMode == GH_ONLINE_LEGACY) {
				s_eSettledMode = GH_ONLINE_LEGACY;
				bSettledLegacy = true;
			} else {
				bRearm = true;
			}
		}
	}
	if (bSettledLegacy) {
		onSessionSettled(ePrev, GH_ONLINE_LEGACY);
		GhSprayNet_OnSessionStart();	// no upload started while announcing
	}
	if (bRearm)
		firstTime = true;
}

void GhostOnlineEngine::sendChat(const char* text) {
	if (!shouldAct) return;
	sf::Packet pack;
	if (!beginPacket(pack, "m")) {
		// The host's version is not known yet (Ruling 16): the line cannot go
		// out, so say so rather than drop it silently - and a /race in it must
		// not open the race gate below for a line the host never saw. The chat
		// line also goes to the console; outside the game (a load, the menu) a
		// reliable message to the client is lost, so only the console then.
		static const char* const kNotSent = "Not sent: still connecting to the ghost server. Try again in a moment.";
		if (GhostEngine::IsClientInGame())
			displaySystemMessage(kNotSent);
		else
			Msg("%s\n", kNotSent);
		return;
	}
	pack << sessionName() << text;
	sendSock.send(pack, serverIPAddress, serverEndpointPort);

	// Our place in the race lobby, as the host will read this line (spec 3.4).
	// It can overstate membership: the host may ignore a /race (we are
	// spectating, rate-limited or not allowed to start one, or the datagram was
	// lost) and we never hear about it. The spec accepts that: the cost is a
	// race gate left open for a player who asked to race, until /leave, our own
	// type-10 status going to NONE, or a disconnect closes it.
	const int nIntent = GhOnlineWire_ChatRaceIntent(text);
	if (nIntent > 0)
		m_bJoinedRace = true;
	else if (nIntent < 0)
		m_bJoinedRace = false;
}

// gh_say: entry point for chat. The client HUD sends this command.
// Online: the server relays the message to everyone (including us) with a unique
// id, and we only display it when it comes back - so the sender never sees
// duplicates. Offline/solo: the message is just displayed locally.
static void ghSay(const CCommand &args) {
	if (args.ArgC() < 2) {
		Msg("Usage: gh_say <message>\n");
		return;
	}

	// Предел в GH_CHAT_MAX_LEN - это БАЙТЫ: столько принимает буфер чата на той
	// стороне. Текст в UTF-8, поэтому обрезать по счётчику байт мало - обрезок
	// обязан заканчиваться на границе символа, иначе у собеседников в конце
	// строки появляется мусорный знак вместо половины буквы.
	//
	// Буфер берётся с запасом на всю исходную строку: Q_strncpy режет тупо по
	// длине, и делать это ДО выравнивания границы значило бы резать дважды.
	char msg[GH_CHAT_MAX_LEN * 4 + 2];
	Q_strncpy(msg, args.ArgS(), sizeof(msg));

	// Strip the quotes the chat entry wraps the text in.
	int len = Q_strlen(msg);
	if (len >= 2 && msg[0] == '"' && msg[len - 1] == '"') {
		msg[len - 1] = '\0';
		memmove(msg, msg + 1, len - 1);
	}

	// Trim surrounding whitespace; never send empty messages.
	char* start = msg;
	while (*start == ' ' || *start == '\t') start++;
	int end = Q_strlen(start);
	while (end > 0 && (start[end - 1] == ' ' || start[end - 1] == '\t' || start[end - 1] == '\n' || start[end - 1] == '\r')) {
		start[--end] = '\0';
	}
	if (end == 0) return;

	// Обрезка до размера буфера получателя, по границе символа UTF-8.
	if (end > GH_CHAT_MAX_LEN) {
		int cut = GH_CHAT_MAX_LEN;
		// Байты продолжения имеют вид 10xxxxxx. Отходим назад, пока не встанем
		// на начало символа; дальше трёх шагов идти некуда - длиннее четырёх
		// байт последовательностей в UTF-8 нет.
		int steps = 0;
		while (cut > 0 && steps < 3 && ((unsigned char)start[cut] & 0xC0) == 0x80) {
			cut--;
			steps++;
		}
		start[cut] = '\0';
		if (cut == 0) return;
	}

	// No local rate limit.
	//
	// There used to be a hard one-second minimum here, which meant the game
	// refused to send a message the player had already typed - the most
	// annoying place to be told to wait. The host polices chat on its own
	// (chatMinIntervalMs, plus a token bucket per session), so the ceiling that
	// actually protects the lobby is still there and is not ours to enforce
	// twice.
	//
	// Worth knowing: past the host's rate a message is now dropped silently
	// rather than refused out loud, and a bound key held down long enough can
	// spend the session's budget and put the sender in the host's penalty box.

	// Solo: there is no server to relay through, so display the line locally
	// right away. This is the offline behaviour the comment above this function
	// has always described; going online simply swaps the local print for the
	// server round-trip. GhOnline_NameColor special-cases our own ghost name, so
	// the echo renders exactly like an online message.
	if (!GhostOnlineEngine::shouldAct) {
		GhostOnlineEngine::getEngine()->displayChatMessage(GhostRecord::getGhostName(), start);
		return;
	}

	// Relay through the server; it echoes back with an id (no local duplicate).
	GhostOnlineEngine::getEngine()->sendChat(start);
}

static ConCommand say_con("gh_say", ghSay, "Sends a chat message to the online ghost server.", 0);
