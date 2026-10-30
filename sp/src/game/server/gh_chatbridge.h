//=============================================================================
// gh_chatbridge - pull a live stream chat into the in-game chat.
//
// gh_chat_connect takes the URL you already have open in a browser tab:
//
//   https://www.twitch.tv/popout/<channel>/chat?popout=
//   https://www.youtube.com/live_chat?is_popout=1&v=<videoId>
//
// Twitch works entirely inside the mod: its IRC endpoint speaks plain text on
// port 6667 and accepts an anonymous read-only login (a "justinfan" nick), so
// no token, no TLS and no HTTP client are needed - which matters, because this
// DLL has none of those.
//
// YouTube does NOT work the same way. Its live chat is an HTTPS + JSON
// InnerTube endpoint behind a rolling continuation token; there is no plain
// socket protocol to speak. The URL is parsed and the video id is kept so the
// launcher can serve it over the existing presence pipe later, but nothing
// here can fetch it on its own.
//=============================================================================
#ifndef GH_CHATBRIDGE_H
#define GH_CHATBRIDGE_H
#ifdef _WIN32
#pragma once
#endif

// Parses the URL and starts (or restarts) the reader. Returns false and
// explains itself in the console when the URL is not one it understands.
bool GhChat_Connect(const char* pszUrl);

// Stops the reader and forgets the channel.
void GhChat_Disconnect();

// Drains whatever the reader thread has collected and prints it to the in-game
// chat. Must be called from the main thread - nothing else may touch entities
// or usermessages. Cheap when idle.
void GhChat_Think();

#endif // GH_CHATBRIDGE_H
