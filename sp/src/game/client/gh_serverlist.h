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
//=============================================================================

// Called from VGui_Shutdown is not needed: the dialog is destroyed by a game
// system's Shutdown, before VGui_Shutdown flushes deletions (cdll_client_int.cpp).
void GhServerList_Open();
