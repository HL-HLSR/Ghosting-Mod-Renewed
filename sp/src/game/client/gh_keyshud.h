#pragma once

// Physical mouse wheel state for the key panel (gh_keyshud), defined in
// bla_speedmeter.cpp.
//
// The wheel is not a key and has no IN_ flag: the input system reports it as a
// press and a release inside the same frame, and it is normally bound straight
// to +jump. Polling it from a HUD paint would therefore miss most scrolls, and
// the server would only ever see the +jump they turned into - so a recorded
// ghost could not show a wheel hop at all. KeyInput hands every wheel event to
// GhKeys_NoteWheel, which latches it briefly; GhKeys_WheelBits reports the
// latched state as IN_GH_WHEELUP / IN_GH_WHEELDOWN (game/shared/ghost_keys.h),
// both for drawing and for CreateMove to put in the usercmd.

// Called from ClientModeShared::KeyInput for every key event.
void GhKeys_NoteWheel( bool bDown, int nKeyCode );

// IN_GH_WHEELUP | IN_GH_WHEELDOWN for the wheel directions still latched.
int GhKeys_WheelBits();

// Every key event the game itself received (ClientModeShared::KeyInput, past its console check): the full
// keyboard lights from these only, never from the keyboard's own state.
void GhKeys_NoteKey( bool bDown, int nKeyCode );

// The user command CInput just built (CHLClient::CreateMove) or decoded from a playing demo
// (CHLClient::DecodeUserCmdFromBuffer): its moves, buttons and yaw, for the strafe display (gh_strafehud).
void GhKeys_NoteUserCmdMoves( int nSequenceNumber );

// Demo playback: the sequence number of the recorded usercmd (dem_usercmd) the
// engine just decoded into CInput's ring. Called from
// CHLClient::DecodeUserCmdFromBuffer; the key panel reads that command's
// buttons instead of this machine's keyboard while a demo plays.
void GhKeys_NoteDemoUserCmd( int nSequenceNumber );
void GhKeys_ResetDemoInput();
bool GhKeys_DemoInputReady();
