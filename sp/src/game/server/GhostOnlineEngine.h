#include "GhostRun.h"
#include "runline.h"
#include "GhostOnlineRun.h"
#include "GhostUtils.h"
#include "tier0/threadtools.h"
#include "SFML/include/SFML/Network.hpp"
#include "gh_online_wire.h"
#pragma once

// Longest chat message we accept/display; must cover the server's 128-char limit.
#define GH_CHAT_MAX_LEN 128

// GH_GOLDSRC_TAG: the " [GoldSrc]" suffix of a -truehl1 runner's announced name
// (see GhostOnlineEngine::sessionName). Shared with client.dll's player list.
#include "gh_goldsrc_tag.h"

// A network event parsed off the receive thread and consumed on the main thread.
// This MUST stay POD-only (no CUtlVector/std members): it lives inside a CUtlVector,
// which relocates its storage with memmove, so anything non-trivially-copyable would corrupt.
struct OnlineEvent {
	unsigned char type;          // 0 = connect, 1 = line, 4 = disconnect, 5 = kick, 6 = chat
	char name[64];
	char reason[64];
	OnlineRunLine line;          // valid when type == 1
	// Connect colors (valid when type == 0)
	unsigned char trailLength;
	unsigned char trailRed;
	unsigned char trailGreen;
	unsigned char trailBlue;
	unsigned char ghostRed;
	unsigned char ghostGreen;
	unsigned char ghostBlue;
	unsigned char notify;        // connect (type 0): 1 = announce "joined" in chat, 0 = silent roster entry
	// Chat (valid when type == 6)
	int chatId;
	char chatMsg[GH_CHAT_MAX_LEN + 16];
	// Race control
	char label[64];              // type 8 = map to load; type 9 = pause overlay label; type 14 = emote pack
	unsigned char pauseOn;       // type 9: 1 = apply server pause, 0 = lift
	unsigned char raceStatus;    // type 10: 0 none, 1 READY, 2 LOADING, 3 IN RACE, 4 DONE
	unsigned char raceIsRunner;  // type 10
	// type 10: 1 = набор участников закончился и гонка идёт, 0 = лобби или
	// гонки нет. По кодам статуса это не вычислить: на выходе к старту
	// участники снова становятся READY, ровно как в лобби.
	unsigned char raceUnderway;
	// Spectate (type 13): `name` = spectator, `specTarget` = ghost being watched ("" = stopped)
	char specTarget[64];
	// Plat_FloatTime() when the receive thread read the datagram. Interpolation
	// needs the arrival time: the main thread drains once per tick, so stamping
	// at apply time put two packets of one batch microseconds apart.
	double recvTime;
};

class GhostOnlineEngine {

public:
	GhostOnlineEngine() {
		shouldAct = false;
		firstTime = true;
		nextTime = 0.0f;
		inTransition = false;
		memset(m_seenChatIds, 0, sizeof(m_seenChatIds));
		m_seenChatIdx = 0;
		m_lastSentState = -1;
		m_lastSentSpectate[0] = 0;
		m_bServerPaused = false;
		m_bRaceArmed = false;
		m_bLocalIsRunner = false;
		m_bRaceUnderway = false;
		m_bForcedSpectate = false;
		m_flLastAutoSpectate = 0.0f;
		m_savedPausable = -999;
		m_szPauseLabel[0] = 0;
		m_szEmotePack[0] = 0;
		m_bEmotePackDirty = false;
		m_bPrevClientInGame = false;
		m_bStagePending = false;
		m_bFinishPending = false;
		m_flStageResendAt = 0.0;
		m_flFinishResendAt = 0.0;
		m_flFinishGiveUpAt = 0.0;
		m_flPendingIgt = -1.0f;
		m_flPendingLs = -1.0f;
		m_bJoinedRace = false;
		m_eMode = GH_ONLINE_ANNOUNCING;
		memset(&m_tokC, 0, sizeof(m_tokC));
		memset(&m_tokS, 0, sizeof(m_tokS));
		m_bSawPrefixed = false;
		m_bReplayQueue = false;
		m_nQueued = 0;
		m_bAcceptShown = false;
		m_bAppearanceHeld = false;
	};
	//gets the singleton Engine instance
	static GhostOnlineEngine* getEngine();
	CUtlVector<GhostOnlineRun*> ghosts;
	static GhostOnlineEngine* instance;
	bool isActive();

	void EndRun(GhostOnlineRun*);
	//make this start the ghost by setting up the data and name
	void StartRun(const char*, bool);
	void ResetGhosts(void);//respawn the ghosts with their correct data

	void sendFirstData();
	// Colours changed mid-session: push them so the rest of the lobby sees it
	// now rather than on the sender's next reconnect.
	void sendAppearance();



	static float nextTime;
	static CInterlockedInt shouldAct;
	static bool firstTime;

	// Set by gh_stop_all_ghosts. While it is up, incoming position datagrams do
	// not resurrect a ghost and level changes do not respawn one - otherwise the
	// stop would undo itself on the very next packet (applyLine restarts any
	// un-started run) or on the next map load (ResetGhosts restarts everything).
	static bool playbackStopped;

	// Retires every online ghost entity while keeping the runs, so the lobby
	// stays intact and playback can be resumed.
	void stopAllPlayback();
	// Clears playbackStopped and brings the ghosts back.
	void resumeAllPlayback();

	static void connect(void);//bind the socket, make the thread
	static void disconnect(bool);//close the socket, remove all ghost entities (clear the vector)

	// Largest roster we will build from what a host claims. See applyConnect:
	// each entry costs an edict, and the host is not ours to trust with that.
	static const int GH_ONLINE_MAX_GHOSTS = 64;
	// The largest datagram the receive thread accepts from the host, and the
	// size of one queued datagram while announcing.
	static const int GH_ONLINE_DATAGRAM_MAX = 512;

	static sf::UdpSocket sendSock;
	static sf::IpAddress serverIPAddress;
	static unsigned short serverEndpointPort;

	// gh: one packet to the host, for code that builds its own.
	//
	// Everything else here builds and sends in the same function, which is fine
	// while the packet is a handful of fields. A spray chunk is assembled by
	// gh_spraynet.cpp, which has no business knowing the socket or the port, so
	// this is the one seam between "what to say" and "how to say it".
	static void sendRaw(sf::Packet &pack);

	// Starts every packet to the host (all 9 send sites, a 'c' re-sent after the
	// accept included): the opcode, then - once the host answered 07 C S - our
	// session token S as two sf::Uint32, which is how a protocol v2 host tells
	// our datagrams from forged ones with our address (spec 3.1). Against a
	// legacy host it is the opcode alone, as it always was.
	// Returns false, and writes nothing, when the packet must not be sent at
	// all: while the host's version is still unknown only the announce 'c' goes
	// out (Ruling 16, GhOnlineWire_MaySend). Every caller drops the packet then.
	// Main thread.
	static bool beginPacket(sf::Packet &pack, const char *pszOp);

	// What the host turned out to be this session: still announcing, v2, or
	// legacy. See GhOnlineWire_Classify for what each mode believes.
	static GhOnlineMode protocolMode();

	// Are we actually talking to a host? shouldAct is the flag the send paths
	// already test; this names it for other modules rather than exposing the
	// field and inviting somebody to set it.
	static bool isOnline() { return shouldAct != 0; }

	// The name every packet to the host must carry: the one our 'c' announce
	// registered, pinned for the whole session. The host authorises each packet
	// by name, so following a mid-session gh_name change silently orphaned the
	// session. Before the first announce (and offline) this is the announced form
	// of gh_name: gh_name itself, and under -truehl1 the tagged form (GH_GOLDSRC_TAG
	// after the name, at most 28 bytes) even offline, so it is what the announce
	// will pin. Not what the offline solo chat prints: that line carries plain
	// gh_name. Main thread only.
	static const char* sessionName();

	// Receive thread: every datagram from the host comes here first. It is
	// classified by protocol v2 (believed, queued until the host's version is
	// known, or dropped) and only then parsed. NULL just replays a queue the
	// main thread released by falling back to legacy, so the receive thread
	// stays the only one that parses.
	void receiveDatagram(sf::Packet*);
	// Are a and b the same player once ONE trailing GH_GOLDSRC_TAG is ignored on
	// either side? For names a person types or a log prints. Not for "is this
	// me": a plain "Bob" is somebody else while we are "Bob [GoldSrc]", and the
	// host allows both on one roster.
	static bool sameNameIgnoringTag(const char* a, const char* b);

	// Runs on the receive thread: parse the datagram and enqueue an event. No entity/HUD work here.
	// The packet starts with the type byte (a v2 one with C already taken out);
	// flRecv is when it arrived.
	void parsePacket(sf::Packet*, double flRecv);
	// Runs on the main thread (GameFrame): drains the queue and applies events to
	// entities/HUD, then re-sends any race checkpoint the host has not acknowledged.
	void processEvents();

	void addRun(GhostOnlineRun*);
	GhostOnlineRun* getRun(const char*);//by name, the recieve thread uses this heavily!
	// A name somebody typed (gh_spectate): the exact roster spelling first, then
	// the same name with or without GH_GOLDSRC_TAG. Main thread.
	GhostOnlineRun* findRunByTypedName(const char*);
	GhostOnlineRun* getRun(GhostOnlineEntity*);//this is by entity, used for interpolation
	void stopAllRuns();
	void sendLine(OnlineRunLine);
	void sendChat(const char*);
	// Пауза между отправками позиции, секунды (gh_online_updaterate).
	static float sendInterval();
	// Report a race checkpoint to the host (1 = pre-teleport pause point, 2 = finish).
	// На финише вместе с отметкой уходит наше время: собственное (IGT) и
	// лайвсплитовское, если игрок бежит с зеркалом. -1 означает «нет числа»,
	// и хост тогда объявляет финиш без времени, а не с нулём.
	void sendCheckpoint(unsigned char cp, float flIgtSeconds = -1.0f, float flLiveSplitSeconds = -1.0f);
	// Spectate status: tell the host we're watching `target` ("" = stopped).
	// False when it could not go out yet (the host's version is still unknown).
	bool sendSpectate(const char* target);
	// Edge-triggered per-frame push of our spectate state to the host.
	void syncSpectateState();
	// Shows a "name: text" line in the local chat HUD (used for received messages).
	// nSource marks where the line came from, so the client can put a coloured
	// tag in front of the name: 0 = this game, 1 = Twitch, 2 = YouTube. It is a
	// separate field rather than text baked into the name on purpose - the client
	// runs StripControlChars over the name, so a colour code smuggled in there
	// would simply be deleted.
	void displayChatMessage(const char* name, const char* text, int nSource = 0, int nBadge = 0, bool bFirst = false);
	// Shows a single system line (join/leave/kick/etc.) in the local chat HUD.
	void displaySystemMessage(const char* text);
	// Tells client.dll (chat HUD) whether we're connected, hands the player's own
	// emote channel back when we leave, and rebuilds the ghost table / pause
	// overlay after every load (resyncClientHud). Call once per GameFrame - it
	// runs online or not, since offline gh_play rows live in the same table.
	void syncClientState();
	// If we've heard nothing from the host for too long (link dropped), tear the
	// session down locally so a race pause can't leave us frozen. Call per GameFrame.
	void checkConnectionTimeout();
	// Wall-clock time of the last datagram received from the host (receive thread).
	static double lastRecvTime; // protected by m_eventMutex
	// True while a server-driven race pause is in effect (drives the un-removable pause).
	bool isServerPaused() { return m_bServerPaused; }
	// True between loading the race map and the race pause being released - i.e.
	// when we should freeze at the pre-teleport pause point.
	bool isRaceArmed() { return m_bRaceArmed; }
	// Apply the race pause locally on the exact frame the pause point fires (a host
	// round-trip would arrive after the run already started).
	void raceLocalPause();
	// Force-lift race state locally (on disconnect/timeout so nothing lingers).
	void clearRaceState();
	// Tells the client the lobby no longer names a 7TV emote pack (called from
	// disconnect; delivered once the client is in game).
	void clearEmotePack();
	// True if any race is currently in progress (local player or any ghost racing).
	bool isRaceActive();
	// True once a race has moved past its lobby: everyone who wanted in is in.
	bool isRaceUnderway() { return m_bRaceUnderway; }
	// Уводит в наблюдение того, кто в идущей гонке не участвует, и возвращает
	// обратно, когда она кончилась. Вызывать раз в кадр.
	void syncRaceSpectate();
	// Whether a given ghost's model should be drawn given the race rules (runners
	// don't see spectators unless gh_online_race_spectators is on).
	bool shouldDrawGhost(GhostOnlineRun* run);
	bool inTransition;

private:
	void enqueueEvent(const OnlineEvent&);
	// Main-thread appliers for each queued event type.
	void applyConnect(const OnlineEvent&);
	void applyLine(const OnlineEvent&);
	void applyDisconnect(const OnlineEvent&);
	void applyKick(const OnlineEvent&);
	void applyChat(const OnlineEvent&);
	void applyForceMap(const OnlineEvent&);
	void applyServerPause(const OnlineEvent&);
	void applyRaceStatus(const OnlineEvent&);
	void applyPlaySound(const OnlineEvent&);	// type 12 = play a 2D sound on the client
	void applySpectate(const OnlineEvent&);		// type 13 = a player's spectate status
	void applyEmotePack(const OnlineEvent&);	// type 14 = the lobby's 7TV emote pack
	// Sends m_szEmotePack if it changed since the client last got it and the
	// client is in game. Called on every change and every frame.
	void flushEmotePack();
	// Receive-thread only: true if this chat id was already seen (UDP dup).
	bool isDuplicateChatId(int id);
	// Shared pause helper: set the flag, drive the engine pause, notify the client.
	void setServerPause(bool on, const char* label);
	// The overlay half of it. Skipped while the client is not in game (a
	// reliable message there is lost); resyncClientHud restores it.
	void sendPauseHud(bool on, const char* label);
	// Race/spectate status of one online player for the client's ghost table.
	void sendRaceStatusHud(GhostOnlineRun* run);
	void sendSpectateHud(GhostOnlineRun* run);
	// The client clears its ghost table and pause overlay on every level
	// shutdown; on the rising edge of "client in game" rebuild both from what
	// this side really has. Called from syncClientState, i.e. every GameFrame.
	void resyncClientHud();
	// One 'r' datagram, nothing else (sendCheckpoint adds the retry bookkeeping).
	void sendCheckpointRaw(unsigned char cp, float flIgtSeconds, float flLiveSplitSeconds);
	// Re-sends a race checkpoint the host has not visibly reacted to yet.
	void resendPendingCheckpoints();
	// Put sv_pausable back to whatever it was before the race blocked it.
	void restorePausable();
	// Участник гонки, за которым разумнее всего наблюдать: на нашей карте и не
	// наблюдающий сам. NULL, если такого нет.
	GhostOnlineRun* pickRaceSpectateTarget();

	bool m_bServerPaused;
	bool m_bRaceArmed;
	bool m_bLocalIsRunner;   // is the local player a participant in the current race
	bool m_bRaceUnderway;    // гонка идёт (не лобби); приходит с каждым статусом
	bool m_bForcedSpectate;  // наблюдение включили мы, а не игрок - только его и выключаем
	float m_flLastAutoSpectate; // когда пробовали в прошлый раз (не чаще раза в секунду)
	int m_savedPausable;     // sv_pausable value captured before the race forced it to 0 (-999 = none)
	char m_szPauseLabel[64]; // overlay label of the race pause in force (re-sent after a load)
	char m_szEmotePack[64];  // the lobby's 7TV pack as the client should have it ("" = none)
	bool m_bEmotePackDirty;  // m_szEmotePack not delivered to the client yet
	bool m_bPrevClientInGame; // last GhostEngine::IsClientInGame() seen by syncClientState (edge detect)

	// Race checkpoints are single UDP datagrams the race machine waits on: a lost
	// stage stalls staging until it is cancelled for everyone, a lost finish
	// holds the race lock for hours. Each is re-sent until the host's reaction
	// shows it arrived (pause-on for the stage, our DONE status for the finish);
	// the host ignores repeats.
	bool m_bStagePending;
	bool m_bFinishPending;
	double m_flStageResendAt;
	double m_flFinishResendAt;
	double m_flFinishGiveUpAt;
	float m_flPendingIgt;    // the finish times to repeat
	float m_flPendingLs;

	CUtlVector<OnlineEvent> m_events;
	CThreadMutex m_eventMutex;
	static ThreadHandle_t m_hThread;

	// Ring buffer of recently seen chat message ids (receive thread only).
	int m_seenChatIds[64];
	int m_seenChatIdx;

	// Last spectate target we told the host about (edge-trigger; "" = not spectating).
	char m_lastSentSpectate[64];

	// Last connected/disconnected state pushed to the client HUD (-1 = never sent).
	int m_lastSentState;

	// We typed /race or /ready and have not typed /leave since (spec 3.4). It
	// opens the race gate next to m_bLocalIsRunner, so a lost (unreliable)
	// type-10 status cannot stop a race start. Main thread only.
	bool m_bJoinedRace;

	// --- Protocol v2 (spec 3.1) ------------------------------------------------
	// Everything from m_eMode to m_queue, and lastRecvTime, is shared by the
	// receive thread (which classifies and moves the mode) and the main thread
	// (which sends and falls back to legacy): only under
	// m_eventMutex. That lock is never held while parsing or calling into
	// gh_spraynet, so it never nests with the spray lock.
	static const int GH_ONLINE_QUEUE_MAX = 32;			// datagrams kept while announcing
	struct QueuedDatagram {
		int n;
		double recvTime;
		unsigned char data[GH_ONLINE_DATAGRAM_MAX];
	};
	GhOnlineMode m_eMode;
	GhOnlineToken m_tokC;			// ours, drawn by connect(); never zero
	GhOnlineToken m_tokS;			// the host's, from 07 C S; zero until then
	bool m_bSawPrefixed;			// some datagram carried C this session
	bool m_bReplayQueue;			// fell back to legacy: the receive thread replays m_queue
	int m_nQueued;
	QueuedDatagram m_queue[GH_ONLINE_QUEUE_MAX];
	// Receive thread only: the queue taken out of the lock to be parsed.
	QueuedDatagram m_replay[GH_ONLINE_QUEUE_MAX];
	// Takes the released queue into m_replay; m_eventMutex held. Returns the count.
	int takeReplayLocked();
	// Main thread, every frame: a mode change after the announce phase settled.
	void syncHandshake();
	// Main thread: the session has just settled on eSettled (V2 or LEGACY),
	// having been settled on ePrevSettled (ANNOUNCING for the first settle).
	// Edge-triggered state that could not reach the host before goes out again
	// (T4-3): the spectate state on the next frame, the appearance now when
	// GhOnlineWire_ResendAppearanceAtSettle says so.
	void onSessionSettled(GhOnlineMode ePrevSettled, GhOnlineMode eSettled);
	// An appearance change was held back while the host's version was unknown
	// (sendAppearance). Main thread only.
	bool m_bAppearanceHeld;

	// "Connected to the ghost server." went out this session. A v2 accept can
	// come twice (a re-announce crossed the first answer) and a legacy replay
	// can hold a type 7 next to the bare accept. Main thread only.
	bool m_bAcceptShown;
};
