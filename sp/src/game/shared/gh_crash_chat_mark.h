#pragma once
// client.dll -> server.dll: a chat line client.dll echoes to the console is marked for the crash log.
//
// The crash log's console ring lives in server.dll (CrashHandler.cpp, fed through tier0's spew hook).
// What a thread prints between GhCrash_ChatEchoBegin and GhCrash_ChatEchoEnd enters it marked, and the
// report prints such a line as "(chat line hidden)" (lab finding D15). client.dll's own echoes of the
// engine's `say` chat - hud_chat.cpp / hud_basechat.cpp, the Msg() of a SayText / SayText2 message with
// bChat set ("<player name> : <text>") - reach the same ring through tier0, so client.dll brackets
// them through this interface, which server.dll exposes from its CreateInterface (ruling E2,
// 2026-10-31). A mark, not a text mask: that shape is the shape of every "a : b" console line
// (cvarlist rows, alias lists), which must stay. Without a server.dll that has the interface the
// client prints exactly as before, unmarked.
#include "tier1/interface.h"
#ifndef WIN32
#include "gh_posix_module.h"
#endif

#define GH_CRASH_CHAT_MARK_INTERFACE "GhCrashChatMark001"

abstract_class IGhCrashChatMark
{
public:
	virtual void ChatEchoBegin() = 0;
	virtual void ChatEchoEnd() = 0;
};

#ifdef CLIENT_DLL
// server.dll's mark, looked up for every echo: a chat line is rare, and no pointer into server.dll
// is kept. NULL without it.
inline IGhCrashChatMark *GhCrashChatMark_Server()
{
#ifdef WIN32
	CreateInterfaceFn factory = Sys_GetFactory( "server.dll" );
#else
	CreateInterfaceFn factory = GhPosixGetLoadedFactory( "server.so" );
#endif
	return factory ? (IGhCrashChatMark *)factory( GH_CRASH_CHAT_MARK_INTERFACE, NULL ) : NULL;
}

// Marks what this thread prints while it lives (when bMark): { CGhCrashChatEchoScope mark( true ); Msg( ... ); }
class CGhCrashChatEchoScope
{
public:
	explicit CGhCrashChatEchoScope( bool bMark ) : m_pMark( bMark ? GhCrashChatMark_Server() : NULL )
	{
		if ( m_pMark )
			m_pMark->ChatEchoBegin();
	}
	~CGhCrashChatEchoScope()
	{
		if ( m_pMark )
			m_pMark->ChatEchoEnd();
	}
private:
	IGhCrashChatMark *m_pMark;
	CGhCrashChatEchoScope( const CGhCrashChatEchoScope & );
	CGhCrashChatEchoScope &operator=( const CGhCrashChatEchoScope & );
};
#endif
