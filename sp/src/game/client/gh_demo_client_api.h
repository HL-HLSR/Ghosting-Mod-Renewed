#pragma once
bool GhDemoAlignView();
void GhDemoBeginFrame();
void GhDemoRenderedFrame();
void GhDemoHudPainted();
void GhDemoViewerEscape();
void GhDemoUpdate();
bool GhDemoReportPending();
// Recorder only: a run is in progress (from its start until the server has
// finished its report). GhDemoReportPending also covers a playback hash check,
// which is not a run and must not hold binds for one.
bool GhDemoRunActive();
class CCommand;
bool GhDemoExternalCommand(const CCommand& command);
// quit / exit / disconnect at their dispatch: true when the demo that is playing (or has just stopped) recorded
// this command. It is then not run: playback never ends the viewer's game or session by a recorded command.
bool GhDemoRecordedCommand(const CCommand& command);
void GhDemoCancelPlayback();
// Client display only: held, validated recorded local seconds, never a clock
// written back to the server. False until a timer-bearing record is available.
bool GhDemoGetRecordedHudTime(float& seconds);
// -ghrender: a recorded run timer message (seconds) reached the HUD.
void GhDemoRenderTimerMessage(float seconds);
// The demo viewer bar (gh_demo_bar.h). Key: true when the pressed key (a ButtonCode_t) was the viewer's, and the
// game never sees it. Camera: 0 the recorded view, 1 around the player, 2 free. Anchor: the free camera is to be
// put back on the player (a new map).
bool GhDemoBarKey(int down, int key);
int GhDemoBarCamera();
bool GhDemoBarCameraAnchor();
// How fast the free camera flies, times its base speed: the wheel's, while that camera is on.
float GhDemoBarFlySpeed();
