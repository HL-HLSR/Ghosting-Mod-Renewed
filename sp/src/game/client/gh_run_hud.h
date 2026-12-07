// Owner 2026-11-29: the strafe bar (gh_strafehud) is not for runs. While a run is recorded in live play it is not
// drawn, whatever the cvar says - its value is the player's and is not touched; outside a run and while a demo plays
// (the bar over the runner's view) it works. The key display was hidden the same way until the owner took that back
// on 2026-12-07: it shows in runs. "A run" is either state the run itself goes by: the server's run timer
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
