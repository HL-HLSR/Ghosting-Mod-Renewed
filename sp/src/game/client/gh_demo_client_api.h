#pragma once
bool GhDemoAlignView();
void GhDemoBeginFrame();
void GhDemoRenderedFrame();
void GhDemoUpdate();
bool GhDemoReportPending();
// Recorder only: a run is in progress (from its start until the server has
// finished its report). GhDemoReportPending also covers a playback hash check,
// which is not a run and must not hold binds for one.
bool GhDemoRunActive();
class CCommand;
void GhDemoExternalCommand(const CCommand& command);
void GhDemoCancelPlayback();
