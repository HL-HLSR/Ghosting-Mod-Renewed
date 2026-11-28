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
