#pragma once
bool GhDemoAlignView();
void GhDemoBeginFrame();
void GhDemoRenderedFrame();
void GhDemoUpdate();
bool GhDemoReportPending();
class CCommand;
void GhDemoExternalCommand(const CCommand& command);
void GhDemoCancelPlayback();
