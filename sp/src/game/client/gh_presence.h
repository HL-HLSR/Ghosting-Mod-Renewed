//=============================================================================
// gh_presence - local presence bridge to the HLSR launcher.
//
// The game tells the launcher four things about itself: which map is loaded,
// the value of fps_max, whether the run timer is going, and whether the run
// finished. The launcher turns that into a Discord Rich Presence card.
//
// The FPS figure is the engine's cap, not a measured frame rate: the owner
// wants fps_max shown. Nothing here counts frames, and fps_max is only read.
//
// What this module deliberately does NOT do:
//   - it never loads discord-rpc, never talks to Discord and does not know the
//     Discord application id;
//   - it never sees an image key or a finished presence string - it reports
//     facts, the launcher decides how they look;
//   - it never opens a TCP/UDP port and never touches the network. The channel
//     is a Windows named pipe whose name and one-shot token arrive in the
//     environment of the process the launcher spawned. Started outside the
//     launcher, the module stays completely inert.
//=============================================================================
#ifndef GH_PRESENCE_H
#define GH_PRESENCE_H
#ifdef _WIN32
#pragma once
#endif

// Authoritative run-timer state, pushed by the GhTimerState user message.
// flTicks is the run length in engine ticks, exactly as the server counted it.
void GhPresence_SetTimerState(bool bRunning, bool bCompleted, float flTicks);
// The server's run timer runs (its GhTimerState message; replayed by a demo too: ask engine->IsPlayingDemo() first).
bool GhPresence_TimerRunning();

// Episode status pushed by HLSR after handshake: returns true if HLSR reported
// authoritative episode availability over the presence pipe.
bool GhPresence_GetLauncherEpisodes(bool& bOutEp1, bool& bOutEp2);

// True if the connected HLSR launcher advertised in-menu episode.switch support.
bool GhPresence_CanSwitchEpisode();

// Ask HLSR to switch to target ("hl2", "ep1", or "ep2") after the process exits.
bool GhPresence_RequestEpisodeSwitch(const char* pszTarget);

// Consumes HLSR's {"type":"episode.switching"} acknowledgement once arrived.
bool GhPresence_ConsumeEpisodeSwitchingAck();

#endif // GH_PRESENCE_H
