#pragma once
#include "tier1/convar.h"
#include "icvar.h"

// Native demos record every executed console command and run it again on the
// viewer's machine during playback. Mod settings and commands (gh_name,
// gh_autorecord, gh_record, HUD colours...) must neither travel inside a
// runner's demo nor change a verifier's game, so all gh_* / _gh* commands get
// FCVAR_DONTRECORD. The run's evidence is carried by GHRD records instead, and
// `_ghrd` itself is the one command that must be recorded.
//
// The engine's `load` and `reload` get it too. The engine records a command
// after its dispatch, unless it carries this flag (Cbuf_ExecuteCommand). A load
// that runs stops the demo inside its own dispatch (Host_Disconnect), so it was
// never in one. But a load the server holds back or swallows (the demo restart,
// GhostRecord.cpp CheatCommandDispatchHook) returns with the segment still
// open, and a failing load does too. Recorded, playback would refuse that
// segment (gh_demo_playback, "load"), or with gh_demo_allow_commands 1 it would
// load a save on the viewer's game.
//
// `quit` and `exit` get it as well: the engine quits a frame later, so a game closed mid-run recorded its
// own quit into the last segment, and a plain playdemo of that segment closed the viewer's game. (Playback
// also refuses to run a recorded quit, exit or disconnect of older demos: gh_demo_playback.h.)
inline void GhMarkCommandsDontRecord() {
	if (!g_pCVar) return;
	for (ConCommandBase* command = g_pCVar->GetCommands(); command; command = command->GetNext()) {
		const char* name = command->GetName();
		if (!name || Q_stricmp(name, "_ghrd") == 0) continue;
		if (Q_strnicmp(name, "gh_", 3) == 0 || Q_strnicmp(name, "_gh", 3) == 0
			|| Q_stricmp(name, "load") == 0 || Q_stricmp(name, "reload") == 0
			|| Q_stricmp(name, "quit") == 0 || Q_stricmp(name, "exit") == 0)
			command->AddFlags(FCVAR_DONTRECORD);
	}
}
