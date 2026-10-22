//=============================================================================
// gh_chatbridge - pull a live Twitch chat into the in-game chat.
//
// gh_chat_connect (client.dll) takes a channel name or the URL you already have
// open in a browser tab and forwards the channel here as _gh_chat_twitch:
//
//   https://www.twitch.tv/popout/<channel>/chat?popout=
//
// Twitch works entirely inside the mod: its IRC endpoint speaks plain text on
// port 6667 and accepts an anonymous read-only login (a "justinfan" nick), so
// no token, no TLS and no HTTP client are needed - which matters, because this
// DLL has none of those.
//=============================================================================
#ifndef GH_CHATBRIDGE_H
#define GH_CHATBRIDGE_H
#ifdef _WIN32
#pragma once
#endif

// Stops the reader and forgets the channel.
void GhChat_Disconnect();

// Drains whatever the reader thread has collected and prints it to the in-game
// chat. Must be called from the main thread - nothing else may touch entities
// or usermessages. Cheap when idle.
void GhChat_Think();

#endif // GH_CHATBRIDGE_H
