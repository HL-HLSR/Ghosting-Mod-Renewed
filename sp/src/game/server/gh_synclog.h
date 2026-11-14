#pragma once
//=============================================================================
// gh_synclog - mirror calibration log (gh_timer_mirror vs LiveSplit).
//
// gh_synclog 1 opens synclogs/synclog_<date>.csv and records, on one wall
// clock (Plat_FloatTime):
//   TICK  - per server frame: internal IGT, the mirror value dispatched to the
//           HUD this frame (extrapolated LiveSplit time, or -1 when falling
//           back to the local timer), running/load/pause flags;
//   LS    - every raw LiveSplit reply as the mirror thread receives it
//           (exact receive stamp + parsed ms + raw text);
//   events - run start/stop and load boundaries (derived from timer state
//           edges, no hooks inside BlaTimer).
// Comparing TICK.mirror against LS samples offline gives the exact display
// offset of the mirror pipeline.
//=============================================================================

// Called once per CServerGameDLL::GameFrame (after the mirror dispatch).
void GhSyncLog_Tick();

// Called by the gh_lsmirror worker thread for every raw sample (thread-safe,
// queued; no-op while the log is closed).
void GhSyncLog_LsSample(double dWall, float flSeconds, const char* szRaw);

bool GhSyncLog_Active();
