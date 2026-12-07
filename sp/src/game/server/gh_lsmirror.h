#pragma once
//=============================================================================
// gh_timer_mirror - the in-game timer (gh_timer) displays LiveSplit's time.
//
// The community's official run time comes from LiveSplit/SourceSplit. Instead
// of trying to replicate SourceSplit's (sampled, nondeterministic) accounting
// in code, the mod simply polls LiveSplit's own command pipe
// (\\.\pipe\LiveSplit, "getcurrenttime") in a background thread and shows THAT
// number on the HUD - one source, zero divergence by construction. The
// internal run clock (GhostEngine::flPlayTime - ghosts, recording) is not
// touched in any way; this is display-only.
//
// When LiveSplit isn't reachable (or its timer was never started), the HUD
// falls back to the local timer automatically.
//
// At run end, GhLsMirror_QueryFinal grabs the freshest LiveSplit reading with
// a dedicated one-shot query so the tail metadata records the official final
// time to the millisecond (BLOCK_FINAL_TIME; local time when LiveSplit is
// absent).
//=============================================================================

// Latest fresh LiveSplit time in seconds. False when the mirror is disabled,
// not connected, the sample is stale, or the reply was unparsable.
bool GhLsMirror_GetSeconds(float& flOutSeconds);

// Synchronous one-shot reading of LiveSplit at run end, on its own pipe connection (450 ms in all), independent
// of the gh_timer_mirror cvar - for the metadata. 2: LiveSplit's timer had ended and szOutText is its final time
// ("getfinaltime"); 1: it had not ended (within 150 ms) and szOutText is its current time ("getcurrenttime") - never
// "getfinaltime" then, which answers the personal best's final time while the timer runs; 0: no reading.
// szOutText receives the raw LiveSplit reply (exact, sub-ms precision).
int GhLsMirror_QueryFinal(char* szOutText, int nOutSize, float* pflOutSeconds);

// One-shot "getcurrenttime" for mid-run sampling, independent of the mirror
// setting, taken on a worker thread so a map change never waits for it. Used to
// record LiveSplit's clock beside the mod's own at each map change, so the
// verifier can check the rate rather than a single number. See the note above
// the implementation.
//   Start  - false while a previous query is still running.
//   Finish - true once the query ended: *pflOutSeconds is LiveSplit's time
//            (< 0 when nothing answered), *pdLatency how long it took.
//   Join   - waits for a running query (shutdown).
bool GhLsMirror_StartCurrentQuery();
bool GhLsMirror_FinishCurrentQuery(float* pflOutSeconds, double* pdLatency);
void GhLsMirror_JoinCurrentQuery();

// True while gh_timer_mirror is on, regardless of whether LiveSplit is actually
// answering. Lets the HUD distinguish "mirroring" from "mirroring requested but
// nothing coming back", instead of silently showing the local clock with no
// caption in both cases.
bool GhLsMirror_IsEnabled();

// The mirror's last pipe open was refused (ERROR_ACCESS_DENIED): LiveSplit runs as administrator and the game
// does not. The HUD's warning then says so instead of "update LiveSplit".
bool GhLsMirror_PipeDenied();

// LiveSplit's timer reset and started by the mirror's worker on its open link, within one poll (a second at most):
// for run starts SourceSplit does not see (it starts the timer only at a new game). Any thread.
void GhLsMirror_StartLiveSplitTimer();
// LiveSplit's timer reset the same way (gh_stop). Dropped when no link comes within a second. Any thread.
void GhLsMirror_ResetLiveSplitTimer();

// Latest split delta from LiveSplit, verbatim ("-13.6", "+2.41"). False when
// mirroring is off, nothing has arrived, or there is no comparison to measure
// against - in every one of those cases the HUD should draw nothing rather than
// a stale or invented number.
bool GhLsMirror_GetDelta(char* pszOut, int nOutSize);

// Did the segment that just ended beat the best you have ever run it?
//
// LiveSplit's server cannot be asked this - it has no best-segment command at
// all. It is derived from the delta against the "Best Segments" comparison,
// whose step across a split IS (your segment - your best segment). See the
// derivation where the query is made.
bool GhLsMirror_LastSplitWasGold();

// The run package's LiveSplit splits (gh_verify_api.h GhVerifyLsSplit): every split index change the mirror
// worker saw since the run started, at most 512, oldest first. Main thread; never waits on LiveSplit.
struct GhVerifyLsSplit;
int GhLsMirror_SplitCount();
bool GhLsMirror_GetSplit(int index, GhVerifyLsSplit* out);
// What LiveSplit's game time gained per finished load of the run (IGhVerifyHost::GetLiveSplitLoadTicks).
// False (out zeroed): not measured.
struct GhVerifyLsLoadTicks;
bool GhLsMirror_LoadTicks(GhVerifyLsLoadTicks* out, double* offset = NULL);
// The game thread's counters for it (BlaTimer): ticks played in the run, a level load open or over, a load finished.
void GhLsMirror_Played(int ticks);
void GhLsMirror_InLoad(bool open);
void GhLsMirror_LoadFinished(bool saveLoad);

// The LiveSplit block (shared/gh_livesplit_block.h): exported as GhostingLiveSplit (the mirror, the
// lab; no ASL since 2026-11-29). Main thread only; every write goes through the block's seqlock.
void GhLsBlock_RunStart(const char* map, float interval);		// runId+1, running, split 0, time 0
void GhLsBlock_Tick(int ticks, float interval, const char* map);	// every server frame while running
void GhLsBlock_ChangeLevel(const char* destination);				// a trigger_changelevel: split+1 to a map not yet seen
void GhLsBlock_Finish(int ticks, float interval);					// the final time, then "finished"
void GhLsBlock_Stop();											// running -> no run; "finished" stays
