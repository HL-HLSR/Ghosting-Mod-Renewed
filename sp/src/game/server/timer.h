#ifndef TIMER_H_
#define TIMER_H_

#include "cbase.h"
#include "fasttimer.h"
#include "filesystem.h"
#include "utlbuffer.h"
#include "gh_lsmirror.h"
#include "gh_load_cost.h"

extern IFileSystem* filesystem;

#ifdef WIN32
#define NEWLINE "\r\n"
#else
#define NEWLINE "\n"
#endif

class BlaTimer
{
public:
	BlaTimer() : m_bIsRunning(false), m_flSecondsRecord(0.0f)
	{
		inLevelLoad = false;
		m_bCompleted = false;
		m_flCompletedTicks = 0.0f;
		m_szCompletedMap[0] = 0;
		m_bPendingStart = false;
		m_iLastTick = -1;// sentinel: rebased on the first FrameUpdate()
		m_dLastRealTime = 0.0;
		m_nRunTicks = 0;
		m_bSettling = false;
		m_nSettleFrame = -1;
		m_dSettleFrameStart = 0.0;
		m_nSettleFrameTicks = 0;
		m_nSettleTicks = 0;
		m_vStart.Init();
		m_vGoal.Init();
	}
	~BlaTimer() {}

	static BlaTimer* timer()
	{
		static BlaTimer* timer = new BlaTimer();
		return timer;
	}

	// Begins (or restarts) the run. Mirrors SourceSplit: the play-time clock is
	// zeroed and rebased onto the current engine tick, so the trigger tick
	// itself counts as 0 and the very first counted tick is the one *after* it.
	void Start()
	{
		GhostEngine::ResetPlayTime();
		m_iLastTick = GhostEngine::GetHostTick();
		m_dLastRealTime = Plat_FloatTime();
		m_bPendingStart = false;
		m_nRunTicks = 0;
		m_LoadCost = GhLoadCost::Count();
		m_bSettling = false;	// a (re)started run counts from its own start tick, also one started inside a load's settle window
		// A new run cannot inherit the previous one's finish.
		ClearCompleted();
		SetLevelLoad(false);
		SetRunning(true);
		GhLsBlock_RunStart(STRING(gpGlobals->mapname), gpGlobals->interval_per_tick);
	}

	// A start that has been ARMED (e.g. logic_start_train on d1_trainstation_01)
	// but is waiting for a precise trigger - the player reaching SourceSplit's
	// start position - before the run actually begins. See GhostEngine::BeginRun
	// and the poll in CServerGameDLL::GameFrame.
	void ArmPendingStart() { m_bPendingStart = true; }
	void ClearPendingStart() { m_bPendingStart = false; }
	bool IsPendingStart() { return m_bPendingStart; }

	// Called (via the "_gh_ingame" command the client sends) the moment the
	// CLIENT reaches SignOnState==Full - i.e. engine->IsInGame() goes true on the
	// client. That is the exact signal SourceSplit gates on (it reads
	// CBaseClientState::m_nSignonState). The server-side ClientActive /
	// player-spawn callbacks fire several ticks earlier (before the client has
	// received its first full snapshot), so resuming there leaked a few ticks
	// into the timer on every load. Rebasing here, on the client's own
	// transition, matches SourceSplit's session boundary. The server resets
	// gpGlobals->tickcount to 0 on every map load, so we always rebase rather
	// than trusting the absolute tick value.
	void OnClientReady()
	{
		// Also when stopped, if a load gap is still open: a run stopped inside
		// the load window (ArmRun or the finish firing before the client reached
		// Full, gh_timer_stop at the menu) left inLevelLoad set, nothing else
		// clears it, and FrameUpdate kept pinning the base - flPlayTime, the
		// ghost and recording clock, stayed frozen until the next Start().
		// Stopped with no gap open: nothing to rebase, leave the clock alone.
		if (!m_bIsRunning && !inLevelLoad)
			return;

		// Owner 2026-11-29: a finished load costs the run clock one tick (gh_load_cost.h), the load whose level
		// the player is now fully in. It replaces the 2026-11-27 "no penalty" rule below; the rest of that rule
		// (none of a load's own catch-up ticks is counted) stands.
		// A menu background map is no level of the run (a run left running at a disconnect): it costs nothing.
		const int nLoadCost = GhLoadCost::Finished(m_LoadCost, m_bIsRunning, inLevelLoad && gpGlobals->eLoadType != MapLoad_Background,
			gpGlobals->eLoadType == MapLoad_LoadGame);
		m_nRunTicks += nLoadCost;
		if (nLoadCost)	// LiveSplit's own ticks for this load are measured against the played ticks
			GhLsMirror_LoadFinished(gpGlobals->eLoadType == MapLoad_LoadGame);

		// Owner 2026-11-27, SourceSplit with "server initialization ticks" off: right after a load the engine
		// runs a few ticks and then catches up the client's first frame in a burst (+2..+10 ticks within ~2 ms,
		// measured). None of it is the player's time: the run clock waits for the first tick at the normal pace
		// (SettledTick), so a load costs nothing and a quickload spam stands still (no save/load penalty: the
		// owner dropped it, 2026-11-27). The ghost clock (GhostEngine::AddPlayTicks) counts as before, its
		// 1 tick per load (ClientActive) included.
		if (m_bIsRunning && inLevelLoad)
		{
			m_bSettling = true;
			m_nSettleFrame = -1;
			m_nSettleFrameTicks = 0;
			m_nSettleTicks = 0;
		}

		// ScriptedSnark: REMOVE (- 1) IF IT'S INACCURATE!
		m_iLastTick = GhostEngine::GetHostTick();
		m_dLastRealTime = Plat_FloatTime();
		SetLevelLoad(false);
	}

	// Advances the shared play-time clock once per server frame from the engine's
	// monotonic host_tickcount delta (GhostEngine::GetHostTick), not from
	// gpGlobals->tickcount. This is the same clock SourceSplit accumulates from.
	//
	// Why not gpGlobals->tickcount (sv.m_nTickCount)? The engine rewinds it to the
	// *saved* time on every save/load (host_saverestore.cpp:
	// sv.m_nTickCount = header.time / interval). With a delta accumulator that
	// discontinuity has to be cancelled by the load-gap rebasing below, and any
	// imprecision in that cancellation leaked extra ticks on every load - so
	// spamming save+load drifted the timer ahead of SourceSplit. host_tickcount
	// never rewinds (process-lifetime ++ only), so the delta is always clean and
	// there is nothing to mis-cancel.
	//
	// On every level load / changelevel / save load the base tick is still rebased
	// onto the first fully-simulated tick of the new session (inLevelLoad pin +
	// OnClientReady), so the loading gap is never counted - exactly like
	// SourceSplit gating on SignOnState==Full.
	//
	// bPaused is engine->IsPaused(): host_tickcount keeps advancing off real time
	// while paused (server ticks freeze, but the host frame loop does not), so the
	// normal delta path below already counts pause time - we always count it, so
	// the timer never stops on pause. The wall-clock branch is only a fallback for
	// when host_tickcount isn't available and we're stuck reading the frozen
	// server tick.
	void FrameUpdate(bool bPaused)
	{
		int curTick = GhostEngine::GetHostTick();
		double curRealTime = Plat_FloatTime();

		// First frame after construction: just adopt the current tick/time as the
		// base so we never count the (potentially huge) interval elapsed before us.
		if (m_iLastTick < 0)
		{
			m_iLastTick = curTick;
			m_dLastRealTime = curRealTime;
			return;
		}

		if (inLevelLoad)
		{
			// Frozen between LevelShutdown/ClientDisconnect and the next
			// ClientActive (the real session boundary). Keep the bases pinned so
			// the entire loading gap is discarded; OnClientReady() is what rebases
			// and resumes counting at exactly the right tick. Polling
			// UTIL_GetLocalPlayer() here was imprecise - the edict can be valid a
			// few ticks before/after the engine considers the client active,
			// which leaked a tick or so into the timer on every load.
			m_iLastTick = curTick;
			m_dLastRealTime = curRealTime;
			return;
		}

		int delta = curTick - m_iLastTick;
		if (delta > 0)
		{
			// host_tickcount is monotonic and keeps advancing through pauses, so
			// this single path counts both active and paused time correctly.
			GhostEngine::AddPlayTicks(delta);
			if (m_bIsRunning)
				GhLsMirror_Played(delta);	// every tick the player is in the game: no load cost, no settle window
			// The run clock: whole ticks only (the wall-clock fallback below never feeds it), none of a load's
			// initialization / catch-up ticks (OnClientReady).
			if (m_bIsRunning && (!m_bSettling || SettledTick(delta, curRealTime)))
				m_nRunTicks += delta;
		}
		else if (bPaused && !GhostEngine::HasHostTick())
		{
			// Fallback only (no IEngineTool / host_tickcount): the server tick is
			// frozen during a pause, so advance off wall-clock time instead.
			double dt = curRealTime - m_dLastRealTime;
			if (dt > 0.0)
				GhostEngine::AddPlaySeconds(dt);
		}

		m_iLastTick = curTick;
		m_dLastRealTime = curRealTime;
		if (m_bIsRunning)
			GhLsBlock_Tick(m_nRunTicks, gpGlobals->interval_per_tick, STRING(gpGlobals->mapname));
	}

	// While settling after a load: true from the first host frame that runs at the normal pace, whose first tick
	// then counts, and the clock runs normally again. GameFrame runs once per tick, so the pace is judged per
	// host frame (gpGlobals->framecount): the previous frame's ticks against the real time between the two
	// frames' first ticks, within 0.5..2x at host_timescale (cutsceneless maps fast-forward scripted rides at 10).
	// The catch-up frame runs ~10 ticks in ~2 ms and the client's first frame is an ~80 ms gap: neither is at
	// pace; 300 fps (1 tick a frame), 30 fps (3 ticks a frame) and 10x rides are. The first frame after the
	// client is ready only anchors the measure. shortcut: settles anyway after 16 ticks (just above the ~13
	// measured), so a pace that never fits (host_framerate) drops at most that per load.
	bool SettledTick(int delta, double now)
	{
		bool paced = false;
		if (gpGlobals->framecount != m_nSettleFrame)
		{
			if (m_nSettleFrame != -1 && m_nSettleFrameTicks > 0)
			{
				static ConVarRef host_timescale("host_timescale");
				const float scale = host_timescale.IsValid() && host_timescale.GetFloat() > 0.0f ? host_timescale.GetFloat() : 1.0f;
				const double simulated = m_nSettleFrameTicks * (double)gpGlobals->interval_per_tick / scale;
				const double gap = now - m_dSettleFrameStart;
				paced = gap > 0.0 && simulated >= 0.5 * gap && simulated <= 2.0 * gap;
			}
			m_nSettleFrame = gpGlobals->framecount;
			m_dSettleFrameStart = now;
			m_nSettleFrameTicks = 0;
		}
		m_nSettleFrameTicks += delta;
		m_nSettleTicks += delta;
		if (paced || m_nSettleTicks > 16)
		{
			m_bSettling = false;
			return true;
		}
		return false;
	}
	void SetLevelLoad(bool newVal) {
		inLevelLoad = newVal;
		GhLsMirror_InLoad(newVal);
	}

	bool InLevelLoad() {
		return inLevelLoad;
	}

	void Stop()
	{
		m_bIsRunning = false;
		m_bPendingStart = false;
		GhLsBlock_Stop();	// a finish already set "finished", which stays
		/*float flSecondsTime = GetCurrentTime();
		if (flSecondsTime < m_flSecondsRecord || m_flSecondsRecord == 0.0f)
		{
			m_flSecondsRecord = flSecondsTime;
			DevMsg("New map record: %.4f seconds\n", m_flSecondsRecord);
			WriteMapFile();
		}*/
	}

	bool IsRunning()
	{
		return m_bIsRunning;
	}

	// The run reached its real ending. Set from exactly one place - the
	// d3_breen_01 finish trigger in CStripWeapons::InputStripWeapons - and
	// cleared by Start(). Neither Stop(), nor gh_stop, nor a pause, nor a level
	// change sets it: those are ways for a run to end WITHOUT finishing, and
	// telling them apart is the whole point of this flag.
	//
	// It exists because nothing already on the wire could answer the question.
	// BlaTimer_Time only flows while the timer runs; RunComplete is emitted by
	// endRun(), which gh_stop also calls (and does send when
	// the verification module says so). A presence picture that says "finished"
	// must not be one keypress away from being wrong.
	// The finish belongs to the map it happened on and to the run length it
	// happened at. Both are remembered here so a later map, or a later run,
	// cannot inherit them: IsCompletedOn() answers for one map only.
	void MarkCompleted(float flFinalTicks)
	{
		// Первое завершение забега и есть его завершение. Вход концовки на
		// d3_breen_01 носит имя weaponstrip_end_game, и таких сущностей на
		// карте несколько: одна ent_fire срабатывает на всех. Первая уже
		// остановила таймер, поэтому вторая приходит сюда с нулевым временем
		// и затирала настоящий результат нулём - а нулевое время лаунчер
		// справедливо считает сбросом и картинку финиша не показывал.
		if (m_bCompleted)
			return;

		m_bCompleted = true;
		m_flCompletedTicks = flFinalTicks;
		Q_strncpy(m_szCompletedMap, gpGlobals->mapname.ToCStr(), sizeof(m_szCompletedMap));
	}

	bool IsCompletedOn(const char* pszMap)
	{
		if (!m_bCompleted || !pszMap || !pszMap[0])
			return false;
		return Q_stricmp(m_szCompletedMap, pszMap) == 0;
	}

	float CompletedTicks() { return m_flCompletedTicks; }

	void ClearCompleted()
	{
		m_bCompleted = false;
		m_flCompletedTicks = 0.0f;
		m_szCompletedMap[0] = 0;
	}

	void SetRunning(bool newb) {
		m_bIsRunning = newb;
	}

	// Current run time in whole ticks (the HUD multiplies this by the tick interval): the run clock,
	// fed from the same host-tick deltas as the ghost clock but integer and without a load's catch-up
	// ticks (OnClientReady). The ghost clock (GhostEngine play time) is not this.
	// A float of whole ticks is exact up to 2^24 ticks (46 h at 100 ticks/s).
	float GetCurrentTime()
	{
		return m_bIsRunning ? (float)m_nRunTicks : 0.0f;
	}

	int RunTicks() { return m_nRunTicks; }
	// The finished loads the run clock has counted in this run, one tick each (gh_load_cost.h).
	const GhLoadCost::Count& LoadCost() const { return m_LoadCost; }

	// flTicks < 0: the running time. The finish sends its final ticks once after the stop, so the HUD
	// (and the demo, which records this message) ends on the exact final value.
	void DispatchTimeMessage(float flTicks = -1.0f)
	{
		CSingleUserRecipientFilter user(UTIL_GetLocalPlayer());
		user.MakeReliable();
		UserMessageBegin(user, "BlaTimer_Time");
		WRITE_FLOAT(flTicks >= 0.0f ? flTicks : GetCurrentTime());
		// Source of the value the HUD is about to draw:
		//   0 = our own clock, mirroring is off
		//   1 = the value came from LiveSplit (written by the mirror path)
		//   2 = gh_timer_mirror is on, but LiveSplit is not answering - this is
		//       still our own clock, and the caption says so
		//   3 = as 2, but LiveSplit's pipe refuses the game (LiveSplit as
		//       administrator, the game not): the warning says that, not "update"
		//
		// State 2 exists because the old two-state byte made an enabled mirror
		// with a dead connection look identical to no mirror at all: the caption
		// simply never appeared and there was nothing on screen to explain why.
		// The caption still cannot claim a source the number did not come from.
		// BlaTimer_Time is registered with size -1, so the extra byte needs no
		// registration change.
		//
		// 2 only while the mirror really has no reading: the finish sends its own final ticks here while
		// LiveSplit answers fine, and a bare "enabled" made every finish say LiveSplit was not answering.
		float flLiveSplit;
		WRITE_BYTE(GhLsMirror_IsEnabled() && !GhLsMirror_GetSeconds(flLiveSplit) ? (GhLsMirror_PipeDenied() ? 3 : 2) : 0);
		MessageEnd();
	}

	void SetStartPosition(Vector start)
	{
		//UTIL_GetLocalPlayer()->SetStartPosition(start);
		m_vStart = start;
		WriteMapFile();
	}

	void SetGoalPosition(Vector goal)
	{
		// UTIL_GetLocalPlayer()->SetGoalPosition(goal);
		m_vGoal = goal;
		WriteMapFile();
	}

private:
	Vector m_vStart;
	Vector m_vGoal;
	bool inLevelLoad;
	bool m_bIsRunning;
	bool m_bCompleted;//the run reached its real ending (see MarkCompleted)
	float m_flCompletedTicks;//run length at that ending
	char m_szCompletedMap[64];//the map it happened on
	bool m_bPendingStart;//armed start waiting for the position trigger (see ArmPendingStart)
	float m_flSecondsRecord;

	int m_iLastTick;//last engine tick seen by FrameUpdate(), the rebasing base
	double m_dLastRealTime;//last wall-clock time, used to advance through pauses
	int m_nRunTicks;//the run clock in whole ticks (see GetCurrentTime)
	GhLoadCost::Count m_LoadCost;//the finished loads of this run, already in m_nRunTicks
	bool m_bSettling;//after a load: the run clock waits for the normal tick pace (SettledTick)
	int m_nSettleFrame;//host frame (gpGlobals->framecount) being measured, -1 before the first one
	double m_dSettleFrameStart;
	int m_nSettleFrameTicks;
	int m_nSettleTicks;


	void WriteMapFile()
	{
		char* pszPath = GetMapFilePath();
		FileHandle_t fh = filesystem->Open(pszPath, "w", "MOD");
		if (fh)
		{
			filesystem->FPrintf(fh, "%f %f %f%s",
				m_vStart.x, m_vStart.y, m_vStart.z, NEWLINE);
			filesystem->FPrintf(fh, "%f %f %f%s",
				m_vGoal.x, m_vGoal.y, m_vGoal.z, NEWLINE);
			filesystem->FPrintf(fh, "%f", m_flSecondsRecord);
			filesystem->Close(fh);
		}
		delete[] pszPath;
	}

	// Caller is responsible for delete[]'ing the array.
	char* GetMapFilePath()
	{
		const char* pszMapname = (gpGlobals->mapname).ToCStr();
		size_t sz = Q_strlen("maps/") + strlen(pszMapname) + Q_strlen(".bla") + 1;
		char* pszPath = new char[sz];
		Q_strncpy(pszPath, "maps/", sz);
		Q_strncat(pszPath, pszMapname, sz);
		Q_strncat(pszPath, ".bla", sz);
		Q_FixSlashes(pszPath);
		return pszPath;
	}
};

#undef NEWLINE

#endif // TIMER_H_
