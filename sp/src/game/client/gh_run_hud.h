// Owner 2026-11-29: the key display (gh_keyshud / gh_keyshud_full, the gh_keyhud command, gh_keyshud_held) and the
// strafe bar (gh_strafehud) are not for runs. While a run is recorded in live play neither is drawn, whatever the
// cvars say - their values are the player's and are not touched; outside a run and while a demo plays (the runner's
// keys, the bar over his view) they work. "A run is recorded" is the client's own demo recorder holding a run open
// (GhDemoRunActive: from the run's start until its file is closed), the state the recording itself goes by.
// Pure: tools\hud\run_hud_tests.cpp.
#ifndef GH_RUN_HUD_H
#define GH_RUN_HUD_H

namespace GhRunHud {

inline bool Hidden(bool runRecorded, bool playingDemo) { return runRecorded && !playingDemo; }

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
