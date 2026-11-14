#ifdef CRASHHANDLER_H_RECURSE_GUARD
#error Recursive header files inclusion detected in CrashHandler.h
#else //CRASHHANDLER_H_RECURSE_GUARD

#define CRASHHANDLER_H_RECURSE_GUARD

#ifndef CRASHHANDLER_H_GUARD
#define CRASHHANDLER_H_GUARD
#pragma once

#ifdef __cplusplus

class CWindowsCrashHandler;
extern CWindowsCrashHandler s_CrashHandler;

// Around a console echo of a chat line (GhostOnlineEngine::displayChatMessage): what this thread
// prints in between is marked in the crash log's console ring and reported as "(chat line hidden)".
void GhCrash_ChatEchoBegin();
void GhCrash_ChatEchoEnd();

// GhostRecord::endRun, once the run has ended: prints the session's memory totals and the part that
// grew most, and adds a sample to the memory journal the crash log prints.
void GhMemJournal_RunEnd();

#else //!__cplusplus
#error C++ compiler required to compile CrashHandler.h
#endif //__cplusplus

#endif //CRASHHANDLER_H_GUARD

#undef CRASHHANDLER_H_RECURSE_GUARD
#endif //CRASHHANDLER_H_RECURSE_GUARD