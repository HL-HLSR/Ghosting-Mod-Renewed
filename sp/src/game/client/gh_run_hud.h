// Owner 2026-11-29: the key display (gh_keyshud / gh_keyshud_full, the gh_keyhud command, gh_keyshud_held) and the
// strafe bar (gh_strafehud) are not for runs. While a run is recorded in live play neither is drawn, whatever the
// cvars say - their values are the player's and are not touched; outside a run and while a demo plays (the runner's
// keys, the bar over his view) they work. "A run" is either state the run itself goes by: the server's run timer
// running (its GhTimerState message - every timed run, whatever gh_record_mode records) or the client's own demo
// recorder holding a run open (GhDemoRunActive: from the run's start until its file is closed, which covers a
// chapter run between its clock's stop and its close on the next map).
// Pure: tools\hud\run_hud_tests.cpp.
#ifndef GH_RUN_HUD_H
#define GH_RUN_HUD_H

namespace GhRunHud {

inline bool Hidden(bool timerRunning, bool runRecorded, bool playingDemo) { return (timerRunning || runRecorded) && !playingDemo; }

// The console line that says so: once a launch, the first time a run hides one that is switched on.
struct Notice {
	bool said;
	Notice() : said(false) {}
	bool Say(bool hidden, bool anyOn) {
		if (!hidden || !anyOn || said) return false;
		said = true;
		return true;
	}
};

}

#endif
