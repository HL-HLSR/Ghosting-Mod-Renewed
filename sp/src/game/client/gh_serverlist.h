#pragma once
//=============================================================================
// gh_serverlist - the main menu's "Servers" dialog: saved ghost servers by
// IP:port, asked for their name, players, race and version with ghserver
// 1.4.0's server browser query, and joined with the same console route a
// player would type (gh_online_ip, gh_online_port, gh_online_connect).
//
// Opened by the client command gh_servers (GameMenu.res: "engine gh_servers").
// The wire is in gh_serverlist_proto.h. Nothing here touches server.dll's
// online code beyond those three console commands.
//
// Also the game menu's Disconnect and Start race: two buttons of this DLL above
// GameUI's menu, only while server.dll is connected to a ghost server (GameUI's
// own panels are only read). gh_servers_disconnect runs gh_online_disconnect,
// gh_servers_race runs gh_say /race (or /ready while a race is being set up).
//=============================================================================

// Called from VGui_Shutdown is not needed: the dialog is destroyed by a game
// system's Shutdown, before VGui_Shutdown flushes deletions (cdll_client_int.cpp).
void GhServerList_Open();

// True while server.dll reports an active ghost-server connection.
bool GhServerList_IsOnlineConnected();

// Headless CEF/WebView2 bridge API (uses the same UDP browser without showing VGUI).
void GhServerList_CefEnsureLoaded();
void GhServerList_CefRefresh();
bool GhServerList_CefAdd( const char *pszAddress );
bool GhServerList_CefRemove( const char *pszAddress );
bool GhServerList_CefConnect( const char *pszAddress );
void GhServerList_CefBuildJson( char *pOut, int nOutSize );
