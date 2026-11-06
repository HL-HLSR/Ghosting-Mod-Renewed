//========= Ghosting Mod ==================================================//
//
// Purpose: The crash window - see gh_crash_dialog.cpp.
//
// No windows.h here: CrashHandler.cpp calls it, and the scratch harness that
// shows it on a hidden desktop links gh_crash_dialog.cpp as it is.
//
//=========================================================================//

#ifndef GH_CRASH_DIALOG_H
#define GH_CRASH_DIALOG_H
#ifdef _WIN32
#pragma once
#endif

// The window after a crash: the headline ("EXCEPTION_ACCESS_VIOLATION in server.dll+0x1A2B3C"), the
// real, absolute ANSI paths of the .zip that holds both files, the .txt and the .dmp ("" or NULL when not
// written) and the Open folder and Close buttons. Runs on the calling thread and returns only after the
// player closed the window; when the window cannot be shown it shows MessageBoxA with the same text instead.
void GhCrashDialog_Show(const char* headline, const char* txtPath, const char* dmpPath, const char* zipPath);

#endif // GH_CRASH_DIALOG_H
