//=============================================================================
// gh_serverlist - the main menu's "Servers" dialog. See gh_serverlist.h.
//
// What it does, in the order a player meets it:
//   - the list of saved ghost servers, kept in cfg/gh_serverlist.txt (MOD path,
//     KeyValues), so it survives restarts; Add takes "IP" or "IP:port" (IPv4
//     only: a host name would need a DNS lookup, and nothing here may block);
//   - Refresh asks every saved server with ghserver 1.4.0's server browser
//     query (gh_serverlist_proto.h) from a non-blocking UDP socket of its own
//     (gh_serverlist_net.cpp), polled on the panel's tick: never a wait in the
//     frame. A server that does not answer three tries a second apart is shown
//     as "no reply" (offline, or a ghserver before 1.4.0, which does not know
//     the query);
//   - the columns of the engine's server browser: name, players, map / race,
//     ping, version, address; under them the selected server's players with
//     their launcher (HLSR or not, as their client reports it) and role;
//   - Connect does what the console route does: gh_online_disconnect, then
//     gh_online_ip, gh_online_port and gh_online_connect (server.dll). Online
//     play needs a map: at the main menu gh_online_connect only arms the
//     session, and server.dll announces itself on the first frame of the next
//     map (GhostOnlineEngine::sendFirstData; its timeout does not run before
//     that). So Connect works the same from the menu, and says so.
//
// Russian and English text, chosen by the engine's UI language. Every line the
// dialog shows is also printed to the console with a "[Servers]" prefix, which
// is how the lab checks it (no screenshots).
//=============================================================================
#include "cbase.h"
#ifndef WIN32
#include "gh_posix_module.h"
#endif
#include "gh_serverlist.h"
#include "gh_serverlist_proto.h"
#include "gh_serverlist_net.h"
#include "gh_mainmenu.h"

#include <vgui/IVGui.h>
#include <vgui/IPanel.h>
#include <vgui/IInput.h>
#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>
#include <vgui_controls/Frame.h>
#include <vgui_controls/ListPanel.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/TextEntry.h>
#include <vgui_controls/Label.h>
#include <vgui_controls/PropertySheet.h>
#include <vgui_controls/Menu.h>
#include <vgui_controls/MenuItem.h>
#include <vgui_controls/InputDialog.h>
#include <vgui_controls/PHandle.h>
#include "ienginevgui.h"
#include "filesystem.h"
#include "KeyValues.h"
#include "igamesystem.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"
#include "tier1/utlbuffer.h"
#include "tier1/interface.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

#define GHSL_FILE "cfg/gh_serverlist.txt"
#define GHSL_PREFIX "[Servers] "

static const int GHSL_MAX_SERVERS = 64;
static const int GHSL_DEFAULT_PORT = 22228;		// gh_online_port's default, ghserver's PORT
// Built-in Favorites (owner 2026-12-02): put in once per player, the file's "defaults" key remembers that, so a
// server the player removed stays removed. Raise GHSL_DEFAULTS_VERSION when an entry is added here.
static const struct { const char *pszAddress; const char *pszName; } s_DefaultFavorites[] = {
	{ "104.252.89.164:22228", "HLSR France" },
};
static const int GHSL_DEFAULTS_VERSION = 1;
static const double GHSL_RETRY_SECONDS = 1.0;	// per try, three tries per step
static const int GHSL_TRIES = 3;
static const double GHSL_CONNECT_GUARD = 5.0;	// server.dll's own gh_online_connect cooldown

//-----------------------------------------------------------------------------
// Text
//-----------------------------------------------------------------------------
enum GhSlTextId {
	GHSL_TITLE,
	GHSL_COL_NAME,
	GHSL_COL_PLAYERS,
	GHSL_COL_MAP,
	GHSL_COL_PING,
	GHSL_COL_VERSION,
	GHSL_COL_ADDRESS,
	GHSL_PCOL_NAME,
	GHSL_PCOL_LAUNCHER,
	GHSL_PCOL_ROLE,
	GHSL_BTN_ADD,
	GHSL_BTN_REMOVE,
	GHSL_BTN_REFRESH,
	GHSL_BTN_CONNECT,
	GHSL_BTN_CLOSE,
	GHSL_LBL_ADDRESS,
	GHSL_LBL_PLAYERS,
	GHSL_HLSR_YES,
	GHSL_HLSR_NO,
	GHSL_HLSR_UNKNOWN,
	GHSL_ROLE_OP,
	GHSL_ROLE_SPECTATING,
	GHSL_ROLE_RUNNER,
	GHSL_ASKING,
	GHSL_NO_REPLY,
	GHSL_ST_EMPTY,
	GHSL_ST_BAD_ADDRESS,
	GHSL_ST_DUPLICATE,
	GHSL_ST_FULL,
	GHSL_ST_ADDED,
	GHSL_ST_REMOVED,
	GHSL_ST_REFRESHING,
	GHSL_ST_REFRESHED,
	GHSL_ST_SELECT,
	GHSL_ST_CONNECTING,
	GHSL_ST_CONNECT_ARMED,
	GHSL_ST_WAIT,
	GHSL_ST_SOCKET,
	GHSL_RACE_LOBBY,
	GHSL_RACE_COUNTDOWN,
	GHSL_RACE_LOADING,
	GHSL_RACE_STAGING,
	GHSL_RACE_RUNNING,
	GHSL_MENU_DISCONNECT,
	GHSL_MENU_RACE,
	GHSL_TAB_FAVORITES,
	GHSL_TAB_HISTORY,
	GHSL_TAB_LAN,
	GHSL_BTN_REFRESH_ALL,
	GHSL_BTN_ADD_SERVER,
	GHSL_MENU_INFO,
	GHSL_MENU_REFRESH,
	GHSL_MENU_FAVORITE,
	GHSL_MENU_UNFAVORITE,
	GHSL_INFO_ADDRESS,
	GHSL_INFO_VERSION,
	GHSL_INFO_PING,
	GHSL_INFO_PLAYERS,
	GHSL_RACE_NONE,
	GHSL_AND_MORE,
	GHSL_ST_HISTORY_EMPTY,
	GHSL_ST_LAN_EMPTY,
	GHSL_ST_LAN_SCAN,
	GHSL_ST_ALREADY,
	GHSL_TEXT_COUNT
};

// { Russian, English } as UTF-8. The Russian is written as \x byte escapes: VS2013 turns \u
// escapes in a wide literal into code-page mojibake here (lab-seen 2026-11-11), bytes are bytes.
static const char *const s_GhSlTextUtf8[GHSL_TEXT_COUNT][2] = {
	{ "\xD0\xA1\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD1\x8B", "Servers" },	// TITLE
	{ "\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB2\xD0\xB0\xD0\xBD\xD0\xB8\xD0\xB5", "Name" },	// COL_NAME
	{ "\xD0\x98\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB8", "Players" },	// COL_PLAYERS
	{ "\xD0\x9A\xD0\xB0\xD1\x80\xD1\x82\xD0\xB0 / \xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB0", "Map / race" },	// COL_MAP
	{ "\xD0\x9F\xD0\xB8\xD0\xBD\xD0\xB3", "Ping" },	// COL_PING
	{ "\xD0\x92\xD0\xB5\xD1\x80\xD1\x81\xD0\xB8\xD1\x8F", "Version" },	// COL_VERSION
	{ "\xD0\x90\xD0\xB4\xD1\x80\xD0\xB5\xD1\x81", "Address" },	// COL_ADDRESS
	{ "\xD0\x98\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA", "Player" },	// PCOL_NAME
	{ "\xD0\x97\xD0\xB0\xD0\xBF\xD1\x83\xD1\x81\xD0\xBA", "Launcher" },	// PCOL_LAUNCHER
	{ "\xD0\xA0\xD0\xBE\xD0\xBB\xD1\x8C", "Role" },	// PCOL_ROLE
	{ "\xD0\x94\xD0\xBE\xD0\xB1\xD0\xB0\xD0\xB2\xD0\xB8\xD1\x82\xD1\x8C", "Add" },	// BTN_ADD
	{ "\xD0\xA3\xD0\xB4\xD0\xB0\xD0\xBB\xD0\xB8\xD1\x82\xD1\x8C", "Remove" },	// BTN_REMOVE
	{ "\xD0\x9E\xD0\xB1\xD0\xBD\xD0\xBE\xD0\xB2\xD0\xB8\xD1\x82\xD1\x8C", "Refresh" },	// BTN_REFRESH
	{ "\xD0\x9F\xD0\xBE\xD0\xB4\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB8\xD1\x82\xD1\x8C\xD1\x81\xD1\x8F", "Connect" },	// BTN_CONNECT
	{ "\xD0\x97\xD0\xB0\xD0\xBA\xD1\x80\xD1\x8B\xD1\x82\xD1\x8C", "Close" },	// BTN_CLOSE
	{ "\xD0\x90\xD0\xB4\xD1\x80\xD0\xB5\xD1\x81 (IP:\xD0\xBF\xD0\xBE\xD1\x80\xD1\x82):", "Address (IP:port):" },	// LBL_ADDRESS
	{ "\xD0\x98\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB8 \xD0\xBD\xD0\xB0 \xD0\xB2\xD1\x8B\xD0\xB1\xD1\x80\xD0\xB0\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xBC \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xB5", "Players on the selected server" },	// LBL_PLAYERS
	{ "HLSR", "HLSR" },	// HLSR_YES
	{ "\xD0\xB1\xD0\xB5\xD0\xB7 HLSR", "not HLSR" },	// HLSR_NO
	{ "\xD0\xBD\xD0\xB5\xD0\xB8\xD0\xB7\xD0\xB2\xD0\xB5\xD1\x81\xD1\x82\xD0\xBD\xD0\xBE", "unknown" },	// HLSR_UNKNOWN
	{ "\xD0\xBE\xD0\xBF\xD0\xB5\xD1\x80\xD0\xB0\xD1\x82\xD0\xBE\xD1\x80", "operator" },	// ROLE_OP
	{ "\xD0\xBD\xD0\xB0\xD0\xB1\xD0\xBB\xD1\x8E\xD0\xB4\xD0\xB0\xD0\xB5\xD1\x82", "spectating" },	// ROLE_SPECTATING
	{ "\xD0\xB2 \xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB5", "racing" },	// ROLE_RUNNER
	{ "\xD0\xBE\xD0\xBF\xD1\x80\xD0\xBE\xD1\x81...", "asking..." },	// ASKING
	{ "\xD0\xBD\xD0\xB5\xD1\x82 \xD0\xBE\xD1\x82\xD0\xB2\xD0\xB5\xD1\x82\xD0\xB0", "no reply" },	// NO_REPLY
	{ "\xD0\xA1\xD0\xBF\xD0\xB8\xD1\x81\xD0\xBE\xD0\xBA \xD0\xBF\xD1\x83\xD1\x81\xD1\x82. \xD0\x92\xD0\xB2\xD0\xB5\xD0\xB4\xD0\xB8\xD1\x82\xD0\xB5 \xD0\xB0\xD0\xB4\xD1\x80\xD0\xB5\xD1\x81 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xB0 (IP:\xD0\xBF\xD0\xBE\xD1\x80\xD1\x82) \xD0\xB8 \xD0\xBD\xD0\xB0\xD0\xB6\xD0\xBC\xD0\xB8\xD1\x82\xD0\xB5 \xC2\xAB\xD0\x94\xD0\xBE\xD0\xB1\xD0\xB0\xD0\xB2\xD0\xB8\xD1\x82\xD1\x8C\xC2\xBB.", "The list is empty. Type a server address (IP:port) and press Add." },	// ST_EMPTY
	{ "\xD0\x9D\xD0\xB5\xD0\xB2\xD0\xB5\xD1\x80\xD0\xBD\xD1\x8B\xD0\xB9 \xD0\xB0\xD0\xB4\xD1\x80\xD0\xB5\xD1\x81. \xD0\x9D\xD1\x83\xD0\xB6\xD0\xB5\xD0\xBD IPv4 \xD0\xB8, \xD0\xBF\xD0\xBE \xD0\xB6\xD0\xB5\xD0\xBB\xD0\xB0\xD0\xBD\xD0\xB8\xD1\x8E, \xD0\xBF\xD0\xBE\xD1\x80\xD1\x82: 203.0.113.7:22228", "Not an address. Use an IPv4 address and, optionally, a port: 203.0.113.7:22228" },	// ST_BAD_ADDRESS
	{ "\xD0\xAD\xD1\x82\xD0\xBE\xD1\x82 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80 \xD1\x83\xD0\xB6\xD0\xB5 \xD0\xB2 \xD1\x81\xD0\xBF\xD0\xB8\xD1\x81\xD0\xBA\xD0\xB5.", "That server is already in the list." },	// ST_DUPLICATE
	{ "\xD0\xA1\xD0\xBF\xD0\xB8\xD1\x81\xD0\xBE\xD0\xBA \xD0\xBF\xD0\xBE\xD0\xBB\xD0\xBE\xD0\xBD (64 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xB0).", "The list is full (64 servers)." },	// ST_FULL
	{ "\xD0\x94\xD0\xBE\xD0\xB1\xD0\xB0\xD0\xB2\xD0\xBB\xD0\xB5\xD0\xBD %ls.", "Added %ls." },	// ST_ADDED
	{ "\xD0\xA3\xD0\xB4\xD0\xB0\xD0\xBB\xD1\x91\xD0\xBD %ls.", "Removed %ls." },	// ST_REMOVED
	{ "\xD0\x9E\xD0\xBF\xD1\x80\xD0\xBE\xD1\x81 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xBE\xD0\xB2: %d...", "Asking %d server(s)..." },	// ST_REFRESHING
	{ "\xD0\x9E\xD1\x82\xD0\xB2\xD0\xB5\xD1\x82\xD0\xB8\xD0\xBB\xD0\xB8 %d \xD0\xB8\xD0\xB7 %d. \xD0\x9D\xD0\xB5\xD1\x82 \xD0\xBE\xD1\x82\xD0\xB2\xD0\xB5\xD1\x82\xD0\xB0 - \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80 \xD0\xB2\xD1\x8B\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB5\xD0\xBD \xD0\xB8\xD0\xBB\xD0\xB8 \xD0\xBD\xD0\xB0 \xD0\xBD\xD1\x91\xD0\xBC ghserver \xD1\x81\xD1\x82\xD0\xB0\xD1\x80\xD1\x88\xD0\xB5 1.4.0.", "%d of %d answered. No reply means offline, or a ghserver older than 1.4.0." },	// ST_REFRESHED
	{ "\xD0\xA1\xD0\xBD\xD0\xB0\xD1\x87\xD0\xB0\xD0\xBB\xD0\xB0 \xD0\xB2\xD1\x8B\xD0\xB1\xD0\xB5\xD1\x80\xD0\xB8\xD1\x82\xD0\xB5 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80.", "Select a server first." },	// ST_SELECT
	{ "\xD0\x9F\xD0\xBE\xD0\xB4\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5 \xD0\xBA %ls...", "Connecting to %ls..." },	// ST_CONNECTING
	{ "\xD0\x9F\xD0\xBE\xD0\xB4\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5 \xD0\xBA %ls: \xD0\xB2\xD1\x8B \xD0\xB2\xD0\xBE\xD0\xB9\xD0\xB4\xD1\x91\xD1\x82\xD0\xB5 \xD0\xB2 \xD0\xBB\xD0\xBE\xD0\xB1\xD0\xB1\xD0\xB8, \xD0\xBA\xD0\xB0\xD0\xBA \xD1\x82\xD0\xBE\xD0\xBB\xD1\x8C\xD0\xBA\xD0\xBE \xD0\xB7\xD0\xB0\xD0\xB3\xD1\x80\xD1\x83\xD0\xB7\xD0\xB8\xD1\x82\xD1\x81\xD1\x8F \xD0\xBA\xD0\xB0\xD1\x80\xD1\x82\xD0\xB0 (\xD0\xBD\xD0\xBE\xD0\xB2\xD0\xB0\xD1\x8F \xD0\xB8\xD0\xB3\xD1\x80\xD0\xB0 \xD0\xB8\xD0\xBB\xD0\xB8 \xD1\x81\xD0\xBE\xD1\x85\xD1\x80\xD0\xB0\xD0\xBD\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5).", "Connecting to %ls: you join the lobby as soon as a map is loaded (start or load a game)." },	// ST_CONNECT_ARMED
	{ "\xD0\x9F\xD0\xBE\xD0\xB4\xD0\xBE\xD0\xB6\xD0\xB4\xD0\xB8\xD1\x82\xD0\xB5 %d \xD1\x81 \xD0\xBF\xD0\xB5\xD1\x80\xD0\xB5\xD0\xB4 \xD0\xBD\xD0\xBE\xD0\xB2\xD1\x8B\xD0\xBC \xD0\xBF\xD0\xBE\xD0\xB4\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5\xD0\xBC.", "Wait %d s before connecting again." },	// ST_WAIT
	{ "\xD0\x9D\xD0\xB5 \xD1\x83\xD0\xB4\xD0\xB0\xD0\xBB\xD0\xBE\xD1\x81\xD1\x8C \xD0\xBE\xD1\x82\xD0\xBA\xD1\x80\xD1\x8B\xD1\x82\xD1\x8C UDP-\xD1\x81\xD0\xBE\xD0\xBA\xD0\xB5\xD1\x82 \xD0\xB4\xD0\xBB\xD1\x8F \xD0\xBE\xD0\xBF\xD1\x80\xD0\xBE\xD1\x81\xD0\xB0 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xBE\xD0\xB2.", "Could not open a UDP socket to ask the servers." },	// ST_SOCKET
	{ "\xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB0: \xD0\xBB\xD0\xBE\xD0\xB1\xD0\xB1\xD0\xB8", "race: lobby" },	// RACE_LOBBY
	{ "\xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB0: \xD0\xBE\xD1\x82\xD1\x81\xD1\x87\xD1\x91\xD1\x82", "race: countdown" },	// RACE_COUNTDOWN
	{ "\xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB0: \xD0\xB7\xD0\xB0\xD0\xB3\xD1\x80\xD1\x83\xD0\xB7\xD0\xBA\xD0\xB0", "race: loading" },	// RACE_LOADING
	{ "\xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB0: \xD0\xBD\xD0\xB0 \xD1\x81\xD1\x82\xD0\xB0\xD1\x80\xD1\x82\xD0\xB5", "race: at the start" },	// RACE_STAGING
	{ "\xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB0 \xD0\xB8\xD0\xB4\xD1\x91\xD1\x82", "race running" },	// RACE_RUNNING
	{ "\xD0\x9E\xD0\xA2\xD0\x9A\xD0\x9B\xD0\xAE\xD0\xA7\xD0\x98\xD0\xA2\xD0\xAC\xD0\xA1\xD0\xAF", "DISCONNECT" },	// MENU_DISCONNECT (the game menu's button)
	{ "\xD0\x9D\xD0\x90\xD0\xA7\xD0\x90\xD0\xA2\xD0\xAC \xD0\x93\xD0\x9E\xD0\x9D\xD0\x9A\xD0\xA3", "START RACE" },	// MENU_RACE (the game menu's button)
	{ "\xD0\x98\xD0\xB7\xD0\xB1\xD1\x80\xD0\xB0\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xB5", "Favorites" },	// TAB_FAVORITES
	{ "\xD0\x98\xD1\x81\xD1\x82\xD0\xBE\xD1\x80\xD0\xB8\xD1\x8F", "History" },	// TAB_HISTORY
	{ "\xD0\x9B\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xB0\xD1\x8F \xD1\x81\xD0\xB5\xD1\x82\xD1\x8C", "LAN" },	// TAB_LAN
	{ "\xD0\x9E\xD0\xB1\xD0\xBD\xD0\xBE\xD0\xB2\xD0\xB8\xD1\x82\xD1\x8C \xD0\xB2\xD1\x81\xD0\xB5", "Refresh all" },	// BTN_REFRESH_ALL
	{ "\xD0\x94\xD0\xBE\xD0\xB1\xD0\xB0\xD0\xB2\xD0\xB8\xD1\x82\xD1\x8C \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80", "Add server" },	// BTN_ADD_SERVER
	{ "\xD0\x98\xD0\xBD\xD1\x84\xD0\xBE\xD1\x80\xD0\xBC\xD0\xB0\xD1\x86\xD0\xB8\xD1\x8F \xD0\xBE \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xB5", "Server info" },	// MENU_INFO
	{ "\xD0\x9E\xD0\xB1\xD0\xBD\xD0\xBE\xD0\xB2\xD0\xB8\xD1\x82\xD1\x8C \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80", "Refresh server" },	// MENU_REFRESH
	{ "\xD0\x92 \xD0\xB8\xD0\xB7\xD0\xB1\xD1\x80\xD0\xB0\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xB5", "Add to favorites" },	// MENU_FAVORITE
	{ "\xD0\xA3\xD0\xB4\xD0\xB0\xD0\xBB\xD0\xB8\xD1\x82\xD1\x8C \xD0\xB8\xD0\xB7 \xD0\xB8\xD0\xB7\xD0\xB1\xD1\x80\xD0\xB0\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xB3\xD0\xBE", "Remove from favorites" },	// MENU_UNFAVORITE
	{ "\xD0\x90\xD0\xB4\xD1\x80\xD0\xB5\xD1\x81: %ls", "Address: %ls" },	// INFO_ADDRESS
	{ "ghserver %ls, \xD0\xBF\xD1\x80\xD0\xBE\xD1\x82\xD0\xBE\xD0\xBA\xD0\xBE\xD0\xBB %d", "ghserver %ls, protocol %d" },	// INFO_VERSION
	{ "\xD0\x9F\xD0\xB8\xD0\xBD\xD0\xB3: %d \xD0\xBC\xD1\x81", "Ping: %d ms" },	// INFO_PING
	{ "\xD0\x98\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB8: %d \xD0\xB8\xD0\xB7 %d", "Players: %d of %d" },	// INFO_PLAYERS
	{ "\xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD0\xB8 \xD0\xBD\xD0\xB5\xD1\x82", "no race" },	// RACE_NONE
	{ "\xD0\xB8 \xD0\xB5\xD1\x89\xD1\x91 %d", "and %d more" },	// AND_MORE
	{ "\xD0\x97\xD0\xB4\xD0\xB5\xD1\x81\xD1\x8C \xD0\xBF\xD0\xBE\xD1\x8F\xD0\xB2\xD1\x8F\xD1\x82\xD1\x81\xD1\x8F \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD1\x8B, \xD0\xBA \xD0\xBA\xD0\xBE\xD1\x82\xD0\xBE\xD1\x80\xD1\x8B\xD0\xBC \xD0\xB2\xD1\x8B \xD0\xBF\xD0\xBE\xD0\xB4\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB0\xD0\xBB\xD0\xB8\xD1\x81\xD1\x8C.", "Servers you connect to show up here." },	// ST_HISTORY_EMPTY
	{ "\xD0\x92 \xD0\xBB\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xBE\xD0\xB9 \xD1\x81\xD0\xB5\xD1\x82\xD0\xB8 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xBE\xD0\xB2 \xD0\xBD\xD0\xB5 \xD0\xBD\xD0\xB0\xD0\xB9\xD0\xB4\xD0\xB5\xD0\xBD\xD0\xBE.", "No servers found on the LAN." },	// ST_LAN_EMPTY
	{ "\xD0\x9F\xD0\xBE\xD0\xB8\xD1\x81\xD0\xBA \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xBE\xD0\xB2 \xD0\xB2 \xD0\xBB\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xBB\xD1\x8C\xD0\xBD\xD0\xBE\xD0\xB9 \xD1\x81\xD0\xB5\xD1\x82\xD0\xB8...", "Looking for servers on the LAN..." },	// ST_LAN_SCAN
	{ "\xD0\x92\xD1\x8B \xD1\x83\xD0\xB6\xD0\xB5 \xD0\xBD\xD0\xB0 \xD1\x8D\xD1\x82\xD0\xBE\xD0\xBC \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD0\xB5: %ls.", "Already connected to %ls." },	// ST_ALREADY
};

static bool s_bRussian = false;
static bool s_bLanguageKnown = false;

// The chosen language's text, converted from UTF-8 once.
static wchar_t s_GhSlTextWide[GHSL_TEXT_COUNT][160];

static void GhSl_PickLanguage()
{
	char szLang[64] = { 0 };
	engine->GetUILanguage( szLang, sizeof( szLang ) );
	s_bRussian = ( Q_stricmp( szLang, "russian" ) == 0 );
	for ( int i = 0; i < GHSL_TEXT_COUNT; ++i )
		V_UTF8ToUnicode( s_GhSlTextUtf8[i][s_bRussian ? 0 : 1], s_GhSlTextWide[i], sizeof( s_GhSlTextWide[i] ) );
	s_bLanguageKnown = true;
}

static const wchar_t *GhSl_Text( GhSlTextId id )
{
	if ( !s_bLanguageKnown )
		GhSl_PickLanguage();
	return s_GhSlTextWide[id];
}

// Wide text for a VGUI cell from UTF-8 off the wire or the file. A leading '#' would make
// ListPanel look the text up as a localization token (a host could pick which string we draw),
// so it gets a space in front.
static void GhSl_ToWide( const char *pszUtf8, wchar_t *pOut, int nOutBytes )
{
	if ( pszUtf8 && pszUtf8[0] == '#' )
	{
		char tmp[160];
		Q_snprintf( tmp, sizeof( tmp ), " %s", pszUtf8 );
		V_UTF8ToUnicode( tmp, pOut, nOutBytes );
		return;
	}
	V_UTF8ToUnicode( pszUtf8 ? pszUtf8 : "", pOut, nOutBytes );
}

static void GhSl_ToUtf8( const wchar_t *pwsz, char *pOut, int nOutBytes )
{
	V_UnicodeToUTF8( pwsz ? pwsz : L"", pOut, nOutBytes );
}

// A request id for one query exchange: the host echoes it, and the dialog matches replies by
// it. Not a secret (the host's challenge is), only different from the last one.
static unsigned int GhSl_NextRequestId()
{
	static unsigned int s_nState = 0;
	if ( s_nState == 0 )
	{
		const double t = Plat_FloatTime();
		unsigned int seed = (unsigned int)( t * 1000003.0 ) ^ (unsigned int)(uintp)&s_nState;
		s_nState = seed ? seed : 0x9E3779B9u;
	}
	s_nState ^= s_nState << 13;
	s_nState ^= s_nState >> 17;
	s_nState ^= s_nState << 5;
	return s_nState ? s_nState : 1u;
}

//-----------------------------------------------------------------------------
// One saved server and its last answer
//-----------------------------------------------------------------------------
enum GhSlState {
	GHSL_S_IDLE,			// never asked in this session
	GHSL_S_WAIT_CHALLENGE,	// the bare query is out
	GHSL_S_WAIT_INFO,		// the query with the challenge is out
	GHSL_S_DONE,			// info arrived
	GHSL_S_NO_REPLY			// three tries of a step went unanswered
};

struct GhSlEntry {
	unsigned char ip[4];
	unsigned short port;
	char szAddress[24];
	char szSavedName[64];	// the name it last answered with (UTF-8), kept in the file
	GhSlState state;
	unsigned int requestId;
	unsigned int challenge;
	double flSent;
	int nTries;
	int nRenewals;			// fresh challenges taken in one exchange (a host that keeps refusing ours)
	int nPingMs;
	bool bHaveInfo;
	GhSlInfo info;
};

// Keeps a name fit for the KeyValues file and a list cell: control bytes are already spaces
// (gh_serverlist_proto.h); a double quote would end the KeyValues string.
static void GhSl_CleanName( const char *pszIn, char *pOut, int nOut )
{
	Q_strncpy( pOut, pszIn ? pszIn : "", nOut );
	for ( char *p = pOut; *p; ++p )
	{
		if ( *p == '"' || *p == '\\' )
			*p = '\'';
	}
}

//-----------------------------------------------------------------------------
// The dialog: tabs like the engine's server browser (no Internet tab: there is no master server)
//-----------------------------------------------------------------------------
static bool GhMenu_Connected();	// below: server.dll's online state
enum GhSlTab { GHSL_PAGE_FAV, GHSL_PAGE_HISTORY, GHSL_PAGE_LAN, GHSL_PAGE_COUNT };
static const GhSlTextId s_TabTitle[GHSL_PAGE_COUNT] = { GHSL_TAB_FAVORITES, GHSL_TAB_HISTORY, GHSL_TAB_LAN };
static const GhSlTextId s_TabEmpty[GHSL_PAGE_COUNT] = { GHSL_ST_EMPTY, GHSL_ST_HISTORY_EMPTY, GHSL_ST_LAN_EMPTY };
// Favorites in the file they always had; history beside it (a build before tabs reads only the first).
static const char *const s_pszTabFile[GHSL_PAGE_COUNT] = { GHSL_FILE, "cfg/gh_serverhistory.txt", NULL };
static const int GHSL_MAX_HISTORY = 32;
static const double GHSL_INFO_REFRESH = 5.0;	// the info dialog asks again this often while open
static const double GHSL_LAN_SECONDS = 2.0;		// how long a LAN scan collects answers
static const int GHSL_COLUMNS = 7;
static const char *const s_pszColumn[GHSL_COLUMNS] = { "lock", "name", "players", "map", "ping", "version", "address" };

static const char *GhSl_TextUtf8( GhSlTextId id )
{
	if ( !s_bLanguageKnown )
		GhSl_PickLanguage();
	return s_GhSlTextUtf8[id][s_bRussian ? 0 : 1];
}

static GhSlTextId GhSl_RaceText( int race )
{
	switch ( race )
	{
	case GH_SL_RACE_LOBBY: return GHSL_RACE_LOBBY;
	case GH_SL_RACE_COUNTDOWN_MAP:
	case GH_SL_RACE_COUNTDOWN_START: return GHSL_RACE_COUNTDOWN;
	case GH_SL_RACE_LOADING: return GHSL_RACE_LOADING;
	case GH_SL_RACE_STAGING: return GHSL_RACE_STAGING;
	case GH_SL_RACE_RACING: return GHSL_RACE_RUNNING;
	default: return GHSL_TEXT_COUNT;
	}
}

// Lays buttons (listed left to right) out right to left from xRight, each as wide as its own text
// needs, so a longer Russian label pushes its neighbour instead of running into it. Returns the
// left edge of the leftmost one.
static int GhSl_LayoutRight( Button *const *pButtons, int n, int xRight, int y, int tall, int gap )
{
	for ( int i = n - 1; i >= 0; --i )
	{
		int w = 0, t = 0;
		pButtons[i]->GetContentSize( w, t );
		w = MAX( w + 24, 80 );
		xRight -= w;
		pButtons[i]->SetBounds( xRight, y, w, tall );
		xRight -= gap;
	}
	return xRight + gap;
}

static int GhSl_ButtonWidth( Button *pButton )
{
	int w = 0, t = 0;
	pButton->GetContentSize( w, t );
	return MAX( w + 24, 80 );
}

// A server list page. Valve's browser connects on a double-click; ListPanel itself only turns one
// into an Enter key, which it does nothing with on the PC.
class CGhSlList : public ListPanel
{
	DECLARE_CLASS_SIMPLE( CGhSlList, ListPanel );
public:
	CGhSlList( Panel *parent, const char *name ) : BaseClass( parent, name ) {}
	virtual void OnMouseDoublePressed( MouseCode code )
	{
		if ( code != MOUSE_LEFT )
		{
			BaseClass::OnMouseDoublePressed( code );
			return;
		}
		OnMousePressed( code );
		if ( GetSelectedItemsCount() > 0 )
			PostActionSignal( new KeyValues( "ListPanelItemChosen", "itemID", GetSelectedItem( 0 ) ) );
	}
};

static void GhSl_SetHeaders( ListPanel *pList, const GhSlTextId *pIds, int n )
{
	for ( int i = 0; i < n; ++i )
	{
		wchar_t buf[64];
		Q_wcsncpy( buf, GhSl_Text( pIds[i] ), sizeof( buf ) );
		pList->SetColumnHeaderText( i, buf );
	}
}

//-----------------------------------------------------------------------------
// Server info (like the engine's "Server info"): one server's details and players, asked again
// every few seconds while it is open (CGhServerBrowser::Poll).
//-----------------------------------------------------------------------------
class CGhServerInfo : public Frame
{
	DECLARE_CLASS_SIMPLE( CGhServerInfo, Frame );
public:
	explicit CGhServerInfo( VPANEL parent );
	void Show( const GhSlEntry &e );
	void Print();
	char m_szAddress[24];
	double m_flNextRefresh;
protected:
	virtual void OnCommand( const char *command );
	virtual void PerformLayout();
private:
	enum { LINES = 6 };
	Label *m_pLine[LINES];
	ListPanel *m_pPlayers;
	Button *m_pButton[3];		// Connect, Refresh, Close
};

static DHANDLE<CGhServerInfo> s_hInfo;

CGhServerInfo::CGhServerInfo( VPANEL parent ) : BaseClass( NULL, "GhServerInfo" )
{
	SetParent( parent );
	SetScheme( scheme()->LoadSchemeFromFile( "resource/SourceScheme.res", "SourceScheme" ) );
	SetProportional( false );
	SetDeleteSelfOnClose( true );
	SetSizeable( true );
	SetMinimizeButtonVisible( false );
	SetMaximizeButtonVisible( false );
	SetMinimumSize( 360, 320 );
	SetSize( 480, 420 );
	SetTitle( GhSl_Text( GHSL_MENU_INFO ), true );
	m_szAddress[0] = 0;
	m_flNextRefresh = 0.0;
	for ( int i = 0; i < LINES; ++i )
		m_pLine[i] = new Label( this, VarArgs( "InfoLine%d", i ), L"" );
	m_pPlayers = new ListPanel( this, "InfoPlayers" );
	m_pPlayers->AddColumnHeader( 0, "pname", "", 200, 80, 2000, ListPanel::COLUMN_RESIZEWITHWINDOW );
	m_pPlayers->AddColumnHeader( 1, "plauncher", "", 100, 60, 300 );
	m_pPlayers->AddColumnHeader( 2, "prole", "", 140, 60, 600 );
	const GhSlTextId pcols[] = { GHSL_PCOL_NAME, GHSL_PCOL_LAUNCHER, GHSL_PCOL_ROLE };
	GhSl_SetHeaders( m_pPlayers, pcols, 3 );
	m_pButton[0] = new Button( this, "InfoConnect", GhSl_Text( GHSL_BTN_CONNECT ), this, "connect" );
	m_pButton[1] = new Button( this, "InfoRefresh", GhSl_Text( GHSL_BTN_REFRESH ), this, "refresh" );
	m_pButton[2] = new Button( this, "InfoClose", GhSl_Text( GHSL_BTN_CLOSE ), this, "Close" );
}

void CGhServerInfo::PerformLayout()
{
	BaseClass::PerformLayout();
	int x, y, wide, tall;
	GetClientArea( x, y, wide, tall );
	const int lineH = 20, btnH = 24, gap = 6;
	for ( int i = 0; i < LINES; ++i )
		m_pLine[i]->SetBounds( x, y + i * lineH, wide, lineH );
	const int rowY = y + tall - btnH;
	GhSl_LayoutRight( m_pButton, 3, x + wide, rowY, btnH, gap );
	const int listY = y + LINES * lineH + gap;
	m_pPlayers->SetBounds( x, listY, wide, MAX( 0, rowY - gap - listY ) );
}

void CGhServerInfo::Show( const GhSlEntry &e )
{
	Q_strncpy( m_szAddress, e.szAddress, sizeof( m_szAddress ) );
	wchar_t buf[256], tmp[96];
	const char *pszName = ( e.bHaveInfo && e.info.szName[0] ) ? e.info.szName : ( e.szSavedName[0] ? e.szSavedName : e.szAddress );
	GhSl_ToWide( pszName, buf, sizeof( buf ) );
	m_pLine[0]->SetText( buf );
	GhSl_ToWide( e.szAddress, tmp, sizeof( tmp ) );
	V_snwprintf( buf, ARRAYSIZE( buf ), GhSl_Text( GHSL_INFO_ADDRESS ), tmp );
	m_pLine[1]->SetText( buf );
	m_pPlayers->RemoveAll();
	if ( !e.bHaveInfo || e.state == GHSL_S_NO_REPLY )
	{
		// What a refresh still running shows is the last answer; only a server that stopped
		// answering loses it.
		m_pLine[2]->SetText( GhSl_Text( e.state == GHSL_S_NO_REPLY ? GHSL_NO_REPLY : GHSL_ASKING ) );
		for ( int i = 3; i < LINES; ++i )
			m_pLine[i]->SetText( L"" );
		return;
	}
	GhSl_ToWide( e.info.szVersion, tmp, sizeof( tmp ) );
	V_snwprintf( buf, ARRAYSIZE( buf ), GhSl_Text( GHSL_INFO_VERSION ), tmp, e.info.protocol );
	m_pLine[2]->SetText( buf );
	V_snwprintf( buf, ARRAYSIZE( buf ), GhSl_Text( GHSL_INFO_PING ), e.nPingMs );
	m_pLine[3]->SetText( buf );
	const GhSlTextId race = GhSl_RaceText( e.info.race );
	m_pLine[4]->SetText( GhSl_Text( race == GHSL_TEXT_COUNT ? GHSL_RACE_NONE : race ) );
	V_snwprintf( buf, ARRAYSIZE( buf ), GhSl_Text( GHSL_INFO_PLAYERS ), e.info.players, e.info.maxPlayers );
	m_pLine[5]->SetText( buf );
	for ( int i = 0; i < e.info.nListed; ++i )
	{
		const GhSlPlayer &p = e.info.list[i];
		wchar_t name[48], role[96];
		GhSl_ToWide( p.szName, name, sizeof( name ) );
		const wchar_t *launcher = ( p.flags & GH_SL_PLAYER_IDENTIFIED )
			? GhSl_Text( ( p.flags & GH_SL_PLAYER_HLSR ) ? GHSL_HLSR_YES : GHSL_HLSR_NO )
			: GhSl_Text( GHSL_HLSR_UNKNOWN );
		role[0] = 0;
		const struct { int flag; GhSlTextId text; } roles[] = {
			{ GH_SL_PLAYER_OP, GHSL_ROLE_OP }, { GH_SL_PLAYER_RUNNER, GHSL_ROLE_RUNNER }, { GH_SL_PLAYER_SPECTATING, GHSL_ROLE_SPECTATING } };
		for ( int r = 0; r < 3; ++r )
		{
			if ( !( p.flags & roles[r].flag ) )
				continue;
			if ( role[0] )
				V_wcsncat( role, L", ", ARRAYSIZE( role ) );
			V_wcsncat( role, GhSl_Text( roles[r].text ), ARRAYSIZE( role ) );
		}
		KeyValues *kv = new KeyValues( "player" );
		kv->SetWString( "pname", name );
		kv->SetWString( "plauncher", launcher );
		kv->SetWString( "prole", role );
		m_pPlayers->AddItem( kv, 0, false, false );
		kv->deleteThis();
	}
	// The reply lists at most 32 (fewer when long names fill 512 bytes); the count is the lobby.
	if ( e.info.players > e.info.nListed )
	{
		V_snwprintf( buf, ARRAYSIZE( buf ), GhSl_Text( GHSL_AND_MORE ), e.info.players - e.info.nListed );
		KeyValues *kv = new KeyValues( "player" );
		kv->SetWString( "pname", buf );
		m_pPlayers->AddItem( kv, 0, false, false );
		kv->deleteThis();
	}
}

//-----------------------------------------------------------------------------
// The browser
//-----------------------------------------------------------------------------
class CGhServerBrowser : public Frame
{
	DECLARE_CLASS_SIMPLE( CGhServerBrowser, Frame );

public:
	explicit CGhServerBrowser( VPANEL parent );
	virtual ~CGhServerBrowser();

	void Open();
	bool AddAddress( const char *pszText );		// to Favorites
	bool RemoveAddress( const char *pszText );	// from Favorites
	void Refresh();								// every server of the current tab (LAN: a new scan)
	void RefreshAddress( const char *pszAddress );	// one server, wherever it is listed
	bool Connect( const char *pszAddressOrNull );	// a listed address, or the current tab's selection
	void OpenInfo( const char *pszAddress );
	void ShowTab( int tab );
	void BuildCefJson( char *pOut, int nOutSize )
	{
		if ( !pOut || nOutSize < 32 ) return;
		int pos = 0;
		auto appendRaw = [&]( const char *s ) {
			while ( *s && pos < nOutSize - 1 ) pOut[pos++] = *s++;
			pOut[pos] = '\0';
		};
		auto appendQuoted = [&]( const char *s ) {
			if ( pos < nOutSize - 1 ) pOut[pos++] = '"';
			if ( s ) {
				for ( const unsigned char *p = reinterpret_cast<const unsigned char *>( s ); *p && pos < nOutSize - 8; ++p ) {
					if ( *p == '"' ) { pOut[pos++] = '\\'; pOut[pos++] = '"'; }
					else if ( *p == '\\' ) { pOut[pos++] = '\\'; pOut[pos++] = '\\'; }
					else if ( *p == '\n' ) { pOut[pos++] = '\\'; pOut[pos++] = 'n'; }
					else if ( *p == '\r' ) { pOut[pos++] = '\\'; pOut[pos++] = 'r'; }
					else if ( *p == '\t' ) { pOut[pos++] = '\\'; pOut[pos++] = 't'; }
					else if ( *p >= 0x20 ) { pOut[pos++] = static_cast<char>( *p ); }
				}
			}
			if ( pos < nOutSize - 1 ) pOut[pos++] = '"';
			pOut[pos] = '\0';
		};

		char numBuf[64];
		ConVarRef cvIp( "gh_online_ip" );
		ConVarRef cvPort( "gh_online_port" );
		const bool bOnline = GhMenu_Connected();

		appendRaw( "{\"online\":" );
		appendRaw( bOnline ? "true" : "false" );
		appendRaw( ",\"connectedIp\":" );
		appendQuoted( cvIp.IsValid() ? cvIp.GetString() : "" );
		appendRaw( ",\"connectedPort\":" );
		Q_snprintf( numBuf, sizeof( numBuf ), "%d", cvPort.IsValid() ? cvPort.GetInt() : 0 );
		appendRaw( numBuf );

		static const char *const kTabKeys[GHSL_PAGE_COUNT] = { "favorites", "history", "lan" };
		for ( int tab = 0; tab < GHSL_PAGE_COUNT; ++tab )
		{
			appendRaw( ",\"" );
			appendRaw( kTabKeys[tab] );
			appendRaw( "\":[" );
			for ( int i = 0; i < m_Entries[tab].Count(); ++i )
			{
				if ( i > 0 ) appendRaw( "," );
				const GhSlEntry &e = m_Entries[tab][i];
				const char *name = ( e.bHaveInfo && e.info.szName[0] ) ? e.info.szName : ( e.szSavedName[0] ? e.szSavedName : e.szAddress );
				appendRaw( "{\"address\":" ); appendQuoted( e.szAddress );
				appendRaw( ",\"name\":" ); appendQuoted( name );
				appendRaw( ",\"state\":" ); Q_snprintf( numBuf, sizeof( numBuf ), "%d", (int)e.state ); appendRaw( numBuf );
				appendRaw( ",\"haveInfo\":" ); appendRaw( e.bHaveInfo ? "true" : "false" );
				appendRaw( ",\"ping\":" ); Q_snprintf( numBuf, sizeof( numBuf ), "%d", e.bHaveInfo ? e.nPingMs : -1 ); appendRaw( numBuf );
				appendRaw( ",\"players\":" ); Q_snprintf( numBuf, sizeof( numBuf ), "%d", e.bHaveInfo ? (int)e.info.players : 0 ); appendRaw( numBuf );
				appendRaw( ",\"maxPlayers\":" ); Q_snprintf( numBuf, sizeof( numBuf ), "%d", e.bHaveInfo ? (int)e.info.maxPlayers : 0 ); appendRaw( numBuf );
				appendRaw( ",\"race\":" ); Q_snprintf( numBuf, sizeof( numBuf ), "%d", e.bHaveInfo ? (int)e.info.race : 0 ); appendRaw( numBuf );
				appendRaw( ",\"map\":" ); appendQuoted( e.bHaveInfo ? e.info.szMap : "" );
				appendRaw( ",\"version\":" ); appendQuoted( e.bHaveInfo ? e.info.szVersion : "" );
				appendRaw( ",\"playerList\":[" );
				if ( e.bHaveInfo )
				{
					const int n = e.info.nListed < GH_SL_MAX_LISTED ? e.info.nListed : GH_SL_MAX_LISTED;
					for ( int k = 0; k < n; ++k )
					{
						if ( k > 0 ) appendRaw( "," );
						const GhSlPlayer &pl = e.info.list[k];
						appendRaw( "{\"name\":" ); appendQuoted( pl.szName );
						appendRaw( ",\"hlsr\":" ); appendRaw( ( pl.flags & GH_SL_PLAYER_HLSR ) ? "true" : "false" );
						appendRaw( ",\"op\":" ); appendRaw( ( pl.flags & GH_SL_PLAYER_OP ) ? "true" : "false" );
						appendRaw( ",\"spectating\":" ); appendRaw( ( pl.flags & GH_SL_PLAYER_SPECTATING ) ? "true" : "false" );
						appendRaw( ",\"runner\":" ); appendRaw( ( pl.flags & GH_SL_PLAYER_RUNNER ) ? "true" : "false" );
						appendRaw( "}" );
					}
				}
				appendRaw( "]}" );
			}
			appendRaw( "]" );
		}
		appendRaw( "}" );
	}

	void RefreshAllHeadless()
	{
		EnsureLoadedHeadless();
		Refresh();
	}

	void EnsureLoadedHeadless()
	{
		// Constructor already loads Favorites and History from disk.
	}

	void PrintToConsole();
	// Reads the replies and runs the retries. Called from the panel's tick and from a per-frame game
	// system (CGhServerListSystem): a hidden panel (the menu closed in game) may not be ticked, and
	// a refresh must still finish. Cheap and throttled; never blocks.
	void Poll();

protected:
	virtual void OnCommand( const char *command );
	virtual void PerformLayout();
	virtual void OnTick();

	MESSAGE_FUNC_INT( OnItemChosen, "ListPanelItemChosen", itemID );
	MESSAGE_FUNC_INT( OnOpenContextMenu, "OpenContextMenu", itemID );
	MESSAGE_FUNC( OnPageChanged, "PageChanged" );
	MESSAGE_FUNC_PARAMS( OnInputCompleted, "InputCompleted", data );

private:
	void LoadTab( int tab );
	void SaveTab( int tab );
	int Find( int tab, const unsigned char ip[4], unsigned short port ) const;
	const GhSlEntry *FindAny( const char *pszAddress ) const;
	int CurrentTab() const;
	int SelectedEntry( int tab ) const;
	void RebuildRows( int tab );
	void UpdateRow( int tab, int index );
	void FillRow( KeyValues *kv, const GhSlEntry &e );
	void SendQuery( GhSlEntry &e );
	void HandleDatagram( const unsigned char *p, int n, const unsigned char ip[4], unsigned short port );
	void HandleOne( int tab, int index, const unsigned char *p, int n );
	void FinishEntry( int tab, int index );
	void CheckRefreshDone();
	void StartLanScan();
	void PushHistory( const GhSlEntry &e );
	void SetStatus( const wchar_t *pwsz );
	void SetStatusF( GhSlTextId id, ... );
	void PrintEntry( const GhSlEntry &e );

	PropertySheet *m_pSheet;
	CGhSlList *m_pList[GHSL_PAGE_COUNT];
	Label *m_pStatus;
	Button *m_pAddServer;
	Button *m_pRight[3];		// Refresh (selected), Refresh all, Connect - bottom right, as in Valve's
	DHANDLE<Menu> m_hMenu;
	char m_szMenuAddress[24];	// the row the right-click menu is about

	CUtlVector<GhSlEntry> m_Entries[GHSL_PAGE_COUNT];
	bool m_bAsked[GHSL_PAGE_COUNT];
	bool m_bDirty[GHSL_PAGE_COUNT];	// a name learned since the file was written
	int m_nDefaultsSeen;		// GHSL_DEFAULTS_VERSION already put into Favorites (the file's "defaults")
	bool m_bBackupFav;			// the Favorites file was unreadable: its first rewrite keeps a .bak
	void AddDefaultFavorites();
	int m_nRefreshTab;			// the tab a whole refresh runs for (-1: single servers only)
	bool m_bRefreshing;
	double m_flLastConnect;
	double m_flLastPoll;
	double m_flLanSent;
	double m_flLanUntil;
	unsigned int m_nLanRequestId;
	bool m_bCentered;
};

static DHANDLE<CGhServerBrowser> s_hDialog;

// Numeric sorts for the players and ping columns (the cells are text).
static int __cdecl GhSl_SortPlayers( ListPanel *, const ListPanelItem &a, const ListPanelItem &b )
{
	return a.kv->GetInt( "players_n", -1 ) - b.kv->GetInt( "players_n", -1 );
}

static int __cdecl GhSl_SortPing( ListPanel *, const ListPanelItem &a, const ListPanelItem &b )
{
	return a.kv->GetInt( "ping_n", 1000000 ) - b.kv->GetInt( "ping_n", 1000000 );
}

CGhServerBrowser::CGhServerBrowser( VPANEL parent )
	: BaseClass( NULL, "GhServerBrowser" )
{
	// Over the main menu (and the pause menu): GameUI's panel, with GameUI's own look.
	SetParent( parent );
	SetScheme( scheme()->LoadSchemeFromFile( "resource/SourceScheme.res", "SourceScheme" ) );
	SetProportional( false );
	SetDeleteSelfOnClose( false );
	SetSizeable( true );
	SetMoveable( true );
	SetMinimizeButtonVisible( false );
	SetMaximizeButtonVisible( false );
	SetMinimumSize( 560, 360 );
	int sw = 0, sh = 0;
	surface()->GetScreenSize( sw, sh );
	SetSize( MIN( 780, MAX( 560, sw - 16 ) ), MIN( 520, MAX( 360, sh - 16 ) ) );
	SetTitle( GhSl_Text( GHSL_TITLE ), true );
	SetKeyBoardInputEnabled( true );
	SetMouseInputEnabled( true );

	m_szMenuAddress[0] = 0;
	m_nRefreshTab = -1;
	m_bRefreshing = false;
	m_flLastConnect = 0.0;
	m_flLastPoll = 0.0;
	m_flLanSent = 0.0;
	m_flLanUntil = 0.0;
	m_nLanRequestId = 0;
	m_bCentered = false;

	m_pSheet = new PropertySheet( this, "Tabs" );
	m_pSheet->AddActionSignalTarget( this );
	const GhSlTextId cols[GHSL_COLUMNS] = { GHSL_TEXT_COUNT, GHSL_COL_NAME, GHSL_COL_PLAYERS, GHSL_COL_MAP, GHSL_COL_PING, GHSL_COL_VERSION, GHSL_COL_ADDRESS };
	static const int s_nWidth[GHSL_COLUMNS] = { 20, 230, 70, 160, 50, 60, 130 };
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
	{
		m_bAsked[t] = false;
		m_bDirty[t] = false;
		CGhSlList *pList = new CGhSlList( m_pSheet, VarArgs( "ServerList%d", t ) );
		for ( int c = 0; c < GHSL_COLUMNS; ++c )
			pList->AddColumnHeader( c, s_pszColumn[c], "", s_nWidth[c], c == 0 ? 20 : 40, 2000,
				c == 1 ? ListPanel::COLUMN_RESIZEWITHWINDOW : 0 );
		// The lock column stays empty: no ghserver has a password.
		for ( int c = 1; c < GHSL_COLUMNS; ++c )
		{
			wchar_t buf[64];
			Q_wcsncpy( buf, GhSl_Text( cols[c] ), sizeof( buf ) );
			pList->SetColumnHeaderText( c, buf );
		}
		pList->SetColumnSortable( 0, false );
		pList->SetSortFunc( 2, GhSl_SortPlayers );
		pList->SetSortFunc( 4, GhSl_SortPing );
		pList->SetMultiselectEnabled( false );
		pList->SetEmptyListText( GhSl_Text( s_TabEmpty[t] ) );
		pList->AddActionSignalTarget( this );
		m_pSheet->AddPage( pList, GhSl_TextUtf8( s_TabTitle[t] ) );
		m_pList[t] = pList;
	}

	m_pStatus = new Label( this, "StatusLabel", L"" );
	m_pAddServer = new Button( this, "AddServerButton", GhSl_Text( GHSL_BTN_ADD_SERVER ), this, "addserver" );
	m_pRight[0] = new Button( this, "RefreshButton", GhSl_Text( GHSL_BTN_REFRESH ), this, "refreshone" );
	m_pRight[1] = new Button( this, "RefreshAllButton", GhSl_Text( GHSL_BTN_REFRESH_ALL ), this, "refresh" );
	m_pRight[2] = new Button( this, "ConnectButton", GhSl_Text( GHSL_BTN_CONNECT ), this, "connect" );

	ivgui()->AddTickSignal( GetVPanel(), 50 );

	m_nDefaultsSeen = 0;
	m_bBackupFav = false;
	LoadTab( GHSL_PAGE_FAV );
	AddDefaultFavorites();
	LoadTab( GHSL_PAGE_HISTORY );
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
		RebuildRows( t );
}

void CGhServerBrowser::AddDefaultFavorites()
{
	if ( m_nDefaultsSeen >= GHSL_DEFAULTS_VERSION )
		return;
	CUtlVector<GhSlEntry> &fav = m_Entries[GHSL_PAGE_FAV];
	for ( int i = ARRAYSIZE( s_DefaultFavorites ) - 1; i >= 0; --i )
	{
		GhSlEntry e;
		memset( &e, 0, sizeof( e ) );
		if ( !GhServerList_ParseAddress( s_DefaultFavorites[i].pszAddress, e.ip, e.port, GHSL_DEFAULT_PORT )
			|| Find( GHSL_PAGE_FAV, e.ip, e.port ) >= 0 || fav.Count() >= GHSL_MAX_SERVERS )
			continue;
		GhServerList_FormatAddress( e.ip, e.port, e.szAddress, sizeof( e.szAddress ) );
		GhSl_CleanName( s_DefaultFavorites[i].pszName, e.szSavedName, sizeof( e.szSavedName ) );
		e.state = GHSL_S_IDLE;
		fav.InsertBefore( 0, e );
	}
	m_nDefaultsSeen = GHSL_DEFAULTS_VERSION;
	SaveTab( GHSL_PAGE_FAV );
}

// The socket is the module's, closed by the game system's Shutdown: a dialog made again (the lab's
// language switch) would otherwise lose it to the old one's deferred delete.
CGhServerBrowser::~CGhServerBrowser()
{
}

void CGhServerBrowser::Open()
{
	if ( !m_bCentered )
	{
		MoveToCenterOfScreen();
		m_bCentered = true;
	}
	Activate();
	Msg( GHSL_PREFIX "opened: %d saved server(s), %d in history, %s text\n", m_Entries[GHSL_PAGE_FAV].Count(),
		m_Entries[GHSL_PAGE_HISTORY].Count(), s_bRussian ? "Russian" : "English" );
	// The engine's browser asks on open, and so does this one.
	if ( !m_bRefreshing )
		Refresh();
}

void CGhServerBrowser::PerformLayout()
{
	BaseClass::PerformLayout();
	int x, y, wide, tall;
	GetClientArea( x, y, wide, tall );
	const int gap = 6;
	const int btnH = 24;
	const int rowY = y + tall - btnH;
	m_pSheet->SetBounds( x, y, wide, MAX( 0, rowY - gap - y ) );
	const int left = GhSl_LayoutRight( m_pRight, 3, x + wide, rowY, btnH, gap );
	const int addW = GhSl_ButtonWidth( m_pAddServer );
	m_pAddServer->SetBounds( x, rowY, addW, btnH );
	// The status line takes what is left between; at the narrowest it is simply not drawn.
	const int statusX = x + addW + gap;
	m_pStatus->SetBounds( statusX, rowY, MAX( 0, left - gap - statusX ), btnH );
}

//-----------------------------------------------------------------------------
// The files
//-----------------------------------------------------------------------------
void CGhServerBrowser::LoadTab( int tab )
{
	CUtlVector<GhSlEntry> &list = m_Entries[tab];
	list.RemoveAll();
	const char *pszFile = s_pszTabFile[tab];
	const int nMax = tab == GHSL_PAGE_HISTORY ? GHSL_MAX_HISTORY : GHSL_MAX_SERVERS;
	if ( g_pFullFileSystem->FileExists( pszFile, "MOD" ) )
	{
		KeyValues *kv = new KeyValues( "GhServerList" );
		if ( kv->LoadFromFile( g_pFullFileSystem, pszFile, "MOD" ) )
		{
			if ( tab == GHSL_PAGE_FAV )
				m_nDefaultsSeen = kv->GetInt( "defaults", 0 );
			for ( KeyValues *s = kv->GetFirstTrueSubKey(); s && list.Count() < nMax; s = s->GetNextTrueSubKey() )
			{
				GhSlEntry e;
				memset( &e, 0, sizeof( e ) );
				if ( !GhServerList_ParseAddress( s->GetString( "address", "" ), e.ip, e.port, GHSL_DEFAULT_PORT ) )
					continue;
				if ( Find( tab, e.ip, e.port ) >= 0 )
					continue;
				GhServerList_FormatAddress( e.ip, e.port, e.szAddress, sizeof( e.szAddress ) );
				GhSl_CleanName( s->GetString( "name", "" ), e.szSavedName, sizeof( e.szSavedName ) );
				e.state = GHSL_S_IDLE;
				list.AddToTail( e );
			}
			// A UTF-8 BOM file KeyValues cannot parse still returns true, its root named by the BOM token and
			// empty: the same as unreadable below, not seeded or rewritten. Every build writes the root
			// "GhServerList", so an older build's file the player emptied keeps it and gets the seed once.
			if ( tab == GHSL_PAGE_FAV && Q_stricmp( kv->GetName(), "GhServerList" ) != 0 )
			{
				m_nDefaultsSeen = GHSL_DEFAULTS_VERSION;
				m_bBackupFav = true;
			}
		}
		else if ( tab == GHSL_PAGE_FAV )
		{
			m_nDefaultsSeen = GHSL_DEFAULTS_VERSION;	// unreadable: never overwrite the player's file with a seed
			m_bBackupFav = true;
		}
		kv->deleteThis();
		return;
	}
	if ( tab != GHSL_PAGE_FAV )
		return;
	// First run: the server a player used to type into the console, unless it is the default.
	ConVarRef ip( "gh_online_ip" );
	ConVarRef port( "gh_online_port" );
	if ( ip.IsValid() && port.IsValid() )
	{
		char szAddr[64];
		Q_snprintf( szAddr, sizeof( szAddr ), "%s:%d", ip.GetString(), port.GetInt() );
		GhSlEntry e;
		memset( &e, 0, sizeof( e ) );
		if ( GhServerList_ParseAddress( szAddr, e.ip, e.port, GHSL_DEFAULT_PORT )
			&& !( e.ip[0] == 127 && e.ip[1] == 0 && e.ip[2] == 0 && e.ip[3] == 1 && e.port == GHSL_DEFAULT_PORT ) )
		{
			GhServerList_FormatAddress( e.ip, e.port, e.szAddress, sizeof( e.szAddress ) );
			e.state = GHSL_S_IDLE;
			list.AddToTail( e );
			SaveTab( tab );
		}
	}
}

void CGhServerBrowser::SaveTab( int tab )
{
	m_bDirty[tab] = false;
	if ( !s_pszTabFile[tab] )
		return;
	// The first rewrite of an unreadable Favorites file (add, remove, a learned name) copies the original to
	// .bak first, never over an existing .bak: it may hold servers the player could not see here. An original
	// with bytes that could not be copied is not rewritten (the next save tries again); an empty one has nothing to lose.
	if ( tab == GHSL_PAGE_FAV && m_bBackupFav )
	{
		if ( !g_pFullFileSystem->FileExists( GHSL_FILE ".bak", "MOD" ) && g_pFullFileSystem->Size( GHSL_FILE, "MOD" ) > 0 )
		{
			CUtlBuffer buf;
			if ( !g_pFullFileSystem->ReadFile( GHSL_FILE, "MOD", buf ) || !g_pFullFileSystem->WriteFile( GHSL_FILE ".bak", "MOD", buf ) )
			{
				Warning( GHSL_PREFIX "could not copy %s to %s.bak - not rewriting it\n", GHSL_FILE, GHSL_FILE );
				return;
			}
		}
		m_bBackupFav = false;
	}
	KeyValues *kv = new KeyValues( "GhServerList" );
	if ( tab == GHSL_PAGE_FAV )
		kv->SetInt( "defaults", m_nDefaultsSeen );	// a build before this reads only the server subkeys
	for ( int i = 0; i < m_Entries[tab].Count(); ++i )
	{
		KeyValues *s = new KeyValues( "server" );
		s->SetString( "address", m_Entries[tab][i].szAddress );
		s->SetString( "name", m_Entries[tab][i].szSavedName );
		kv->AddSubKey( s );
	}
	if ( !kv->SaveToFile( g_pFullFileSystem, s_pszTabFile[tab], "MOD" ) )
		Warning( GHSL_PREFIX "could not write %s\n", s_pszTabFile[tab] );
	kv->deleteThis();
}

int CGhServerBrowser::Find( int tab, const unsigned char ip[4], unsigned short port ) const
{
	for ( int i = 0; i < m_Entries[tab].Count(); ++i )
	{
		if ( m_Entries[tab][i].port == port && memcmp( m_Entries[tab][i].ip, ip, 4 ) == 0 )
			return i;
	}
	return -1;
}

// The entry for an address in any tab, the one with an answer first.
const GhSlEntry *CGhServerBrowser::FindAny( const char *pszAddress ) const
{
	unsigned char ip[4];
	unsigned short port = 0;
	if ( !GhServerList_ParseAddress( pszAddress, ip, port, GHSL_DEFAULT_PORT ) )
		return NULL;
	const GhSlEntry *pFound = NULL;
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
	{
		const int i = Find( t, ip, port );
		if ( i >= 0 && ( !pFound || ( !pFound->bHaveInfo && m_Entries[t][i].bHaveInfo ) ) )
			pFound = &m_Entries[t][i];
	}
	return pFound;
}

//-----------------------------------------------------------------------------
// Rows
//-----------------------------------------------------------------------------
void CGhServerBrowser::FillRow( KeyValues *kv, const GhSlEntry &e )
{
	wchar_t name[96], players[32], map[128], ping[32], version[32], address[32];
	const char *pszName = ( e.bHaveInfo && e.info.szName[0] ) ? e.info.szName : ( e.szSavedName[0] ? e.szSavedName : e.szAddress );
	GhSl_ToWide( pszName, name, sizeof( name ) );
	GhSl_ToWide( e.szAddress, address, sizeof( address ) );
	int nPlayers = -1;
	int nPing = 1000000;
	if ( e.state == GHSL_S_DONE && e.bHaveInfo )
	{
		V_snwprintf( players, ARRAYSIZE( players ), L"%d/%d", e.info.players, e.info.maxPlayers );
		nPlayers = e.info.players;
		wchar_t wmap[48];
		GhSl_ToWide( e.info.szMap[0] ? e.info.szMap : "-", wmap, sizeof( wmap ) );
		const GhSlTextId race = GhSl_RaceText( e.info.race );
		if ( race != GHSL_TEXT_COUNT )
			V_snwprintf( map, ARRAYSIZE( map ), L"%ls (%ls)", wmap, GhSl_Text( race ) );
		else
			Q_wcsncpy( map, wmap, sizeof( map ) );
		V_snwprintf( ping, ARRAYSIZE( ping ), L"%d", e.nPingMs );
		nPing = e.nPingMs;
		GhSl_ToWide( e.info.szVersion, version, sizeof( version ) );
	}
	else
	{
		Q_wcsncpy( players, L"-", sizeof( players ) );
		Q_wcsncpy( ping, L"-", sizeof( ping ) );
		Q_wcsncpy( version, L"", sizeof( version ) );
		if ( e.state == GHSL_S_WAIT_CHALLENGE || e.state == GHSL_S_WAIT_INFO )
			Q_wcsncpy( map, GhSl_Text( GHSL_ASKING ), sizeof( map ) );
		else if ( e.state == GHSL_S_NO_REPLY )
			Q_wcsncpy( map, GhSl_Text( GHSL_NO_REPLY ), sizeof( map ) );
		else
			Q_wcsncpy( map, L"", sizeof( map ) );
	}
	kv->SetWString( "lock", L"" );
	kv->SetWString( "name", name );
	kv->SetWString( "players", players );
	kv->SetWString( "map", map );
	kv->SetWString( "ping", ping );
	kv->SetWString( "version", version );
	kv->SetWString( "address", address );
	kv->SetInt( "players_n", nPlayers );
	kv->SetInt( "ping_n", nPing );
}

void CGhServerBrowser::RebuildRows( int tab )
{
	// The row that was selected stays selected; with none, the first one is.
	int selected = SelectedEntry( tab );
	if ( selected < 0 && m_Entries[tab].Count() > 0 )
		selected = 0;
	ListPanel *pList = m_pList[tab];
	pList->RemoveAll();
	for ( int i = 0; i < m_Entries[tab].Count(); ++i )
	{
		KeyValues *kv = new KeyValues( "server" );
		FillRow( kv, m_Entries[tab][i] );
		const int itemID = pList->AddItem( kv, (unsigned int)i, false, false );
		kv->deleteThis();
		if ( i == selected )
			pList->SetSingleSelectedItem( itemID );
	}
}

void CGhServerBrowser::UpdateRow( int tab, int index )
{
	ListPanel *pList = m_pList[tab];
	for ( int row = 0; row < pList->GetItemCount(); ++row )
	{
		const int itemID = pList->GetItemIDFromRow( row );
		if ( itemID < 0 || (int)pList->GetItemUserData( itemID ) != index )
			continue;
		KeyValues *kv = pList->GetItem( itemID );
		if ( kv )
		{
			FillRow( kv, m_Entries[tab][index] );
			pList->ApplyItemChanges( itemID );
		}
		break;
	}
	CGhServerInfo *pInfo = s_hInfo.Get();
	if ( pInfo && !Q_strcmp( pInfo->m_szAddress, m_Entries[tab][index].szAddress ) )
		pInfo->Show( m_Entries[tab][index] );
}

int CGhServerBrowser::CurrentTab() const
{
	Panel *pPage = m_pSheet->GetActivePage();
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
	{
		if ( pPage == m_pList[t] )
			return t;
	}
	return GHSL_PAGE_FAV;
}

int CGhServerBrowser::SelectedEntry( int tab ) const
{
	ListPanel *pList = m_pList[tab];
	if ( pList->GetSelectedItemsCount() < 1 )
		return -1;
	const int itemID = pList->GetSelectedItem( 0 );
	if ( itemID < 0 )
		return -1;
	const int index = (int)pList->GetItemUserData( itemID );
	return ( index >= 0 && index < m_Entries[tab].Count() ) ? index : -1;
}

void CGhServerBrowser::ShowTab( int tab )
{
	if ( tab >= 0 && tab < GHSL_PAGE_COUNT )
		m_pSheet->SetActivePage( m_pList[tab] );
}

void CGhServerBrowser::OnPageChanged()
{
	const int tab = CurrentTab();
	Msg( GHSL_PREFIX "tab %d (%s)\n", tab, GhSl_TextUtf8( s_TabTitle[tab] ) );
	if ( !IsVisible() )
		return;		// AddPage posts this while the dialog is built hidden (gh_servers_* commands): no queries then
	if ( !m_bAsked[tab] )
		Refresh();	// also while another tab's refresh runs: the tabs ask independently
}

void CGhServerBrowser::OnItemChosen( int itemID )
{
	(void)itemID;
	Connect( NULL );
}

// Right-click on a row: Connect, Server info, Refresh server, Add to / Remove from favorites.
void CGhServerBrowser::OnOpenContextMenu( int itemID )
{
	const int tab = CurrentTab();
	if ( itemID < 0 )
		return;
	const int index = (int)m_pList[tab]->GetItemUserData( itemID );
	if ( index < 0 || index >= m_Entries[tab].Count() )
		return;
	m_pList[tab]->SetSingleSelectedItem( itemID );
	const GhSlEntry &e = m_Entries[tab][index];
	Q_strncpy( m_szMenuAddress, e.szAddress, sizeof( m_szMenuAddress ) );
	if ( m_hMenu.Get() )
		m_hMenu->MarkForDeletion();
	Menu *pMenu = new Menu( this, "GhServerMenu" );
	pMenu->AddMenuItem( "connect", GhSl_Text( GHSL_BTN_CONNECT ), "ctx_connect", this );
	pMenu->AddMenuItem( "info", GhSl_Text( GHSL_MENU_INFO ), "ctx_info", this );
	pMenu->AddMenuItem( "refresh", GhSl_Text( GHSL_MENU_REFRESH ), "ctx_refresh", this );
	const bool bFavorite = Find( GHSL_PAGE_FAV, e.ip, e.port ) >= 0;
	pMenu->AddMenuItem( "favorite", GhSl_Text( bFavorite ? GHSL_MENU_UNFAVORITE : GHSL_MENU_FAVORITE ),
		bFavorite ? "ctx_unfavorite" : "ctx_favorite", this );
	Menu::PlaceContextMenu( this, pMenu );
	m_hMenu = pMenu;
	Msg( GHSL_PREFIX "menu for %s\n", m_szMenuAddress );
}

void CGhServerBrowser::OnInputCompleted( KeyValues *data )
{
	if ( AddAddress( data->GetString( "text", "" ) ) )
		ShowTab( GHSL_PAGE_FAV );
}

//-----------------------------------------------------------------------------
// Status line (also the console)
//-----------------------------------------------------------------------------
void CGhServerBrowser::SetStatus( const wchar_t *pwsz )
{
	m_pStatus->SetText( pwsz );
	char utf8[512];
	GhSl_ToUtf8( pwsz, utf8, sizeof( utf8 ) );
	Msg( GHSL_PREFIX "%s\n", utf8 );
}

void CGhServerBrowser::SetStatusF( GhSlTextId id, ... )
{
	wchar_t buf[512];
	va_list args;
	va_start( args, id );
	V_vsnwprintf( buf, ARRAYSIZE( buf ) - 1, GhSl_Text( id ), args );
	va_end( args );
	buf[ARRAYSIZE( buf ) - 1] = 0;
	SetStatus( buf );
}

void CGhServerBrowser::PrintEntry( const GhSlEntry &e )
{
	if ( e.state == GHSL_S_DONE && e.bHaveInfo )
	{
		int nHlsr = 0;
		for ( int i = 0; i < e.info.nListed; ++i )
			nHlsr += ( e.info.list[i].flags & GH_SL_PLAYER_HLSR ) ? 1 : 0;
		Msg( GHSL_PREFIX "%s \"%s\" %d/%d ping %d ms ghserver %s protocol %d race %d map \"%s\" listed %d (%d from HLSR)\n",
			e.szAddress, e.info.szName, e.info.players, e.info.maxPlayers, e.nPingMs, e.info.szVersion,
			e.info.protocol, e.info.race, e.info.szMap, e.info.nListed, nHlsr );
	}
	else if ( e.state == GHSL_S_NO_REPLY )
	{
		Msg( GHSL_PREFIX "%s no reply (offline, or a ghserver older than 1.4.0)\n", e.szAddress );
	}
}

//-----------------------------------------------------------------------------
// Commands
//-----------------------------------------------------------------------------
void CGhServerBrowser::OnCommand( const char *command )
{
	if ( !Q_stricmp( command, "addserver" ) )
	{
		InputDialog *pAsk = new InputDialog( this, GhSl_TextUtf8( GHSL_BTN_ADD_SERVER ), GhSl_TextUtf8( GHSL_LBL_ADDRESS ) );
		pAsk->AddActionSignalTarget( this );
		pAsk->MoveToCenterOfScreen();
		pAsk->DoModal();
		return;
	}
	if ( !Q_stricmp( command, "refresh" ) )
	{
		Refresh();
		return;
	}
	if ( !Q_stricmp( command, "refreshone" ) )
	{
		const int tab = CurrentTab();
		const int index = SelectedEntry( tab );
		if ( index < 0 )
			SetStatus( GhSl_Text( GHSL_ST_SELECT ) );
		else
			RefreshAddress( m_Entries[tab][index].szAddress );
		return;
	}
	if ( !Q_stricmp( command, "connect" ) )
	{
		Connect( NULL );
		return;
	}
	// The right-click menu's entries, about m_szMenuAddress.
	if ( !Q_stricmp( command, "ctx_connect" ) )
		Connect( m_szMenuAddress );
	else if ( !Q_stricmp( command, "ctx_info" ) )
		OpenInfo( m_szMenuAddress );
	else if ( !Q_stricmp( command, "ctx_refresh" ) )
		RefreshAddress( m_szMenuAddress );
	else if ( !Q_stricmp( command, "ctx_favorite" ) )
		AddAddress( m_szMenuAddress );
	else if ( !Q_stricmp( command, "ctx_unfavorite" ) )
		RemoveAddress( m_szMenuAddress );
	else
	{
		BaseClass::OnCommand( command );
		return;
	}
	Msg( GHSL_PREFIX "menu: %s %s\n", command + 4, m_szMenuAddress );
}

bool CGhServerBrowser::AddAddress( const char *pszText )
{
	GhSlEntry e;
	memset( &e, 0, sizeof( e ) );
	if ( !GhServerList_ParseAddress( pszText, e.ip, e.port, GHSL_DEFAULT_PORT ) )
	{
		SetStatus( GhSl_Text( GHSL_ST_BAD_ADDRESS ) );
		return false;
	}
	GhServerList_FormatAddress( e.ip, e.port, e.szAddress, sizeof( e.szAddress ) );
	CUtlVector<GhSlEntry> &fav = m_Entries[GHSL_PAGE_FAV];
	if ( Find( GHSL_PAGE_FAV, e.ip, e.port ) >= 0 )
	{
		SetStatus( GhSl_Text( GHSL_ST_DUPLICATE ) );
		return false;
	}
	if ( fav.Count() >= GHSL_MAX_SERVERS )
	{
		SetStatus( GhSl_Text( GHSL_ST_FULL ) );
		return false;
	}
	// From another tab (the menu's "Add to favorites") it comes with what that tab already knows.
	if ( const GhSlEntry *pKnown = FindAny( e.szAddress ) )
		e = *pKnown;
	e.state = GHSL_S_IDLE;
	e.nTries = 0;			// a fresh query, not the other tab's tries and request id
	e.requestId = 0;
	e.nRenewals = 0;
	const int index = fav.AddToTail( e );
	SaveTab( GHSL_PAGE_FAV );
	RebuildRows( GHSL_PAGE_FAV );
	wchar_t addr[32];
	GhSl_ToWide( e.szAddress, addr, sizeof( addr ) );
	SetStatusF( GHSL_ST_ADDED, addr );
	// Ask the new one right away, like the rest at the next refresh.
	if ( GhSlNet_Open() )
	{
		SendQuery( fav[index] );
		m_bRefreshing = true;
		UpdateRow( GHSL_PAGE_FAV, index );
	}
	return true;
}

bool CGhServerBrowser::RemoveAddress( const char *pszText )
{
	unsigned char ip[4];
	unsigned short port = 0;
	if ( !GhServerList_ParseAddress( pszText, ip, port, GHSL_DEFAULT_PORT ) )
	{
		SetStatus( GhSl_Text( GHSL_ST_BAD_ADDRESS ) );
		return false;
	}
	const int index = Find( GHSL_PAGE_FAV, ip, port );
	if ( index < 0 )
	{
		SetStatus( GhSl_Text( GHSL_ST_SELECT ) );
		return false;
	}
	wchar_t addr[32];
	GhSl_ToWide( m_Entries[GHSL_PAGE_FAV][index].szAddress, addr, sizeof( addr ) );
	m_Entries[GHSL_PAGE_FAV].Remove( index );
	m_pList[GHSL_PAGE_FAV]->ClearSelectedItems();	// the indices behind the old selection moved
	SaveTab( GHSL_PAGE_FAV );
	RebuildRows( GHSL_PAGE_FAV );
	SetStatusF( GHSL_ST_REMOVED, addr );
	return true;
}

void CGhServerBrowser::SendQuery( GhSlEntry &e )
{
	if ( e.state != GHSL_S_WAIT_INFO )
	{
		e.state = GHSL_S_WAIT_CHALLENGE;
		e.challenge = 0;
	}
	if ( e.nTries == 0 || e.requestId == 0 )
		e.requestId = GhSl_NextRequestId();
	unsigned char q[GH_SL_QUERY_BYTES];
	GhServerList_BuildQuery( q, sizeof( q ), e.requestId, e.state == GHSL_S_WAIT_INFO ? e.challenge : 0 );
	GhSlNet_Send( e.ip, e.port, q, sizeof( q ) );
	e.flSent = Plat_FloatTime();
	++e.nTries;
}

void CGhServerBrowser::Refresh()
{
	const int tab = CurrentTab();
	if ( !GhSlNet_Open() )
	{
		SetStatus( GhSl_Text( GHSL_ST_SOCKET ) );
		return;
	}
	m_bAsked[tab] = true;
	if ( tab == GHSL_PAGE_LAN )
	{
		StartLanScan();
		return;
	}
	if ( m_Entries[tab].Count() == 0 )
	{
		SetStatus( GhSl_Text( s_TabEmpty[tab] ) );
		return;
	}
	for ( int i = 0; i < m_Entries[tab].Count(); ++i )
	{
		GhSlEntry &e = m_Entries[tab][i];
		e.state = GHSL_S_IDLE;
		e.nTries = 0;
		e.requestId = 0;
		SendQuery( e );
	}
	m_nRefreshTab = tab;
	m_bRefreshing = true;
	RebuildRows( tab );
	SetStatusF( GHSL_ST_REFRESHING, m_Entries[tab].Count() );
}

void CGhServerBrowser::RefreshAddress( const char *pszAddress )
{
	unsigned char ip[4];
	unsigned short port = 0;
	if ( !GhServerList_ParseAddress( pszAddress, ip, port, GHSL_DEFAULT_PORT ) || !GhSlNet_Open() )
		return;
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
	{
		const int i = Find( t, ip, port );
		if ( i < 0 )
			continue;
		GhSlEntry &e = m_Entries[t][i];
		if ( e.state == GHSL_S_WAIT_CHALLENGE || e.state == GHSL_S_WAIT_INFO )
			continue;
		e.state = GHSL_S_IDLE;
		e.nTries = 0;
		e.requestId = 0;
		SendQuery( e );
		m_bRefreshing = true;
	}
}

// The LAN tab: the bare query, to the broadcast address and to this PC, on the default port and on
// every port the lists use. ghserver answers it like any query - a 9-byte challenge to the asker,
// never more than it was sent - and the info follows by unicast from each host that answered.
// shortcut: 255.255.255.255 leaves through one interface only; per-interface subnet broadcasts
// would be the upgrade if a LAN party with two network cards needs it.
void CGhServerBrowser::StartLanScan()
{
	m_Entries[GHSL_PAGE_LAN].RemoveAll();
	m_pList[GHSL_PAGE_LAN]->ClearSelectedItems();
	RebuildRows( GHSL_PAGE_LAN );
	CUtlVector<unsigned short> ports;
	ports.AddToTail( GHSL_DEFAULT_PORT );
	for ( int t = 0; t < GHSL_PAGE_LAN; ++t )
	{
		for ( int i = 0; i < m_Entries[t].Count() && ports.Count() < 16; ++i )
		{
			if ( ports.Find( m_Entries[t][i].port ) < 0 )
				ports.AddToTail( m_Entries[t][i].port );
		}
	}
	m_nLanRequestId = GhSl_NextRequestId();
	unsigned char q[GH_SL_QUERY_BYTES];
	GhServerList_BuildQuery( q, sizeof( q ), m_nLanRequestId, 0 );
	static const unsigned char s_Broadcast[4] = { 255, 255, 255, 255 };
	static const unsigned char s_Local[4] = { 127, 0, 0, 1 };
	for ( int i = 0; i < ports.Count(); ++i )
	{
		GhSlNet_Send( s_Broadcast, ports[i], q, sizeof( q ) );
		GhSlNet_Send( s_Local, ports[i], q, sizeof( q ) );
	}
	m_flLanSent = Plat_FloatTime();
	m_flLanUntil = m_flLanSent + GHSL_LAN_SECONDS;
	m_nRefreshTab = GHSL_PAGE_LAN;
	m_bRefreshing = true;
	SetStatus( GhSl_Text( GHSL_ST_LAN_SCAN ) );
	Msg( GHSL_PREFIX "lan scan: %d port(s)\n", ports.Count() );
}

void CGhServerBrowser::HandleDatagram( const unsigned char *p, int n, const unsigned char ip[4], unsigned short port )
{
	if ( n < 1 )
		return;
	// A LAN scan's answer from a host the tab does not have yet: it joins the tab, then goes on
	// like any server (HandleOne sends the query with the challenge).
	unsigned int id = 0, challenge = 0;
	if ( p[0] == GH_SL_TYPE_CHALLENGE && m_flLanUntil > 0.0 && Find( GHSL_PAGE_LAN, ip, port ) < 0
		&& GhServerList_ParseChallenge( p, n, id, challenge ) && id == m_nLanRequestId
		&& m_Entries[GHSL_PAGE_LAN].Count() < GHSL_MAX_SERVERS )
	{
		GhSlEntry e;
		memset( &e, 0, sizeof( e ) );
		memcpy( e.ip, ip, 4 );
		e.port = port;
		GhServerList_FormatAddress( e.ip, e.port, e.szAddress, sizeof( e.szAddress ) );
		e.state = GHSL_S_WAIT_CHALLENGE;
		e.requestId = id;
		e.flSent = m_flLanSent;
		e.nTries = 1;
		m_Entries[GHSL_PAGE_LAN].AddToTail( e );
		RebuildRows( GHSL_PAGE_LAN );
	}
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
	{
		const int i = Find( t, ip, port );
		if ( i >= 0 )
			HandleOne( t, i, p, n );
	}
}

void CGhServerBrowser::HandleOne( int tab, int index, const unsigned char *p, int n )
{
	GhSlEntry &e = m_Entries[tab][index];
	if ( p[0] == GH_SL_TYPE_CHALLENGE )
	{
		unsigned int id = 0, challenge = 0;
		if ( !GhServerList_ParseChallenge( p, n, id, challenge ) || id != e.requestId )
			return;
		if ( e.state == GHSL_S_WAIT_CHALLENGE )
		{
			e.nPingMs = (int)( ( Plat_FloatTime() - e.flSent ) * 1000.0 + 0.5 );
			e.nRenewals = 0;
		}
		else if ( e.state != GHSL_S_WAIT_INFO )
		{
			return;
		}
		else if ( ++e.nRenewals > 2 )
		{
			// A host that answers every challenge with a new one never lets us finish.
			e.state = GHSL_S_NO_REPLY;
			FinishEntry( tab, index );
			return;
		}
		// The answer to the bare query, or a fresh one because ours had gone stale: either way
		// the next packet carries it.
		e.state = GHSL_S_WAIT_INFO;
		e.challenge = challenge;
		e.nTries = 0;
		SendQuery( e );
		return;
	}
	if ( p[0] == GH_SL_TYPE_INFO && e.state == GHSL_S_WAIT_INFO )
	{
		GhSlInfo info;
		if ( !GhServerList_ParseInfo( p, n, info ) || info.requestId != e.requestId )
			return;
		e.info = info;
		e.bHaveInfo = true;
		e.state = GHSL_S_DONE;
		char clean[64];
		GhSl_CleanName( info.szName, clean, sizeof( clean ) );
		if ( Q_strcmp( clean, e.szSavedName ) != 0 )
		{
			Q_strncpy( e.szSavedName, clean, sizeof( e.szSavedName ) );
			m_bDirty[tab] = true;
		}
		FinishEntry( tab, index );
	}
}

void CGhServerBrowser::FinishEntry( int tab, int index )
{
	PrintEntry( m_Entries[tab][index] );
	UpdateRow( tab, index );
	CheckRefreshDone();
}

void CGhServerBrowser::CheckRefreshDone()
{
	if ( !m_bRefreshing || ( m_flLanUntil > 0.0 && Plat_FloatTime() < m_flLanUntil ) )
		return;
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
	{
		for ( int i = 0; i < m_Entries[t].Count(); ++i )
		{
			const GhSlState s = m_Entries[t][i].state;
			if ( s == GHSL_S_WAIT_CHALLENGE || s == GHSL_S_WAIT_INFO )
				return;
		}
	}
	m_bRefreshing = false;
	m_flLanUntil = 0.0;
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
	{
		if ( m_bDirty[t] )
			SaveTab( t );
	}
	const int tab = m_nRefreshTab;
	m_nRefreshTab = -1;
	if ( tab < 0 )
		return;
	if ( m_Entries[tab].Count() == 0 )
	{
		SetStatus( GhSl_Text( s_TabEmpty[tab] ) );
		return;
	}
	int nAnswered = 0;
	for ( int i = 0; i < m_Entries[tab].Count(); ++i )
		nAnswered += m_Entries[tab][i].state == GHSL_S_DONE ? 1 : 0;
	SetStatusF( GHSL_ST_REFRESHED, nAnswered, m_Entries[tab].Count() );
}

void CGhServerBrowser::OnTick()
{
	BaseClass::OnTick();
	Poll();
}

void CGhServerBrowser::Poll()
{
	const double flNow = Plat_FloatTime();
	CGhServerInfo *pInfo = s_hInfo.Get();
	if ( pInfo && pInfo->IsVisible() && flNow >= pInfo->m_flNextRefresh )
	{
		pInfo->m_flNextRefresh = flNow + GHSL_INFO_REFRESH;
		RefreshAddress( pInfo->m_szAddress );
	}
	if ( !m_bRefreshing || flNow - m_flLastPoll < 0.015 )
		return;
	m_flLastPoll = flNow;
	// Whatever is waiting, a bounded number per call; nothing here ever blocks.
	unsigned char buf[1024];
	for ( int i = 0; i < 64; ++i )
	{
		unsigned char ip[4];
		unsigned short port = 0;
		const int n = GhSlNet_Recv( buf, sizeof( buf ), ip, port );
		if ( n == 0 || n == -2 )
			break;
		if ( n > 0 )
			HandleDatagram( buf, n, ip, port );
	}
	for ( int t = 0; t < GHSL_PAGE_COUNT && m_bRefreshing; ++t )
	{
		for ( int i = 0; i < m_Entries[t].Count(); ++i )
		{
			GhSlEntry &e = m_Entries[t][i];
			if ( e.state != GHSL_S_WAIT_CHALLENGE && e.state != GHSL_S_WAIT_INFO )
				continue;
			if ( flNow - e.flSent < GHSL_RETRY_SECONDS )
				continue;
			if ( e.nTries < GHSL_TRIES )
			{
				SendQuery( e );
				continue;
			}
			e.state = GHSL_S_NO_REPLY;
			FinishEntry( t, i );
		}
	}
	CheckRefreshDone();	// a LAN scan with nobody answering ends here
}

void CGhServerBrowser::OpenInfo( const char *pszAddress )
{
	const GhSlEntry *pEntry = FindAny( pszAddress );
	if ( !pEntry )
		return;
	if ( !s_hInfo.Get() )
		s_hInfo = new CGhServerInfo( GetVParent() );
	CGhServerInfo *pInfo = s_hInfo.Get();
	pInfo->Show( *pEntry );
	pInfo->m_flNextRefresh = 0.0;	// asks at once (Poll)
	pInfo->MoveToCenterOfScreen();
	pInfo->Activate();
	Msg( GHSL_PREFIX "info for %s\n", pEntry->szAddress );
}

// History: newest first, one row per address, GHSL_MAX_HISTORY at most.
void CGhServerBrowser::PushHistory( const GhSlEntry &e )
{
	CUtlVector<GhSlEntry> &history = m_Entries[GHSL_PAGE_HISTORY];
	const int old = Find( GHSL_PAGE_HISTORY, e.ip, e.port );
	if ( old >= 0 )
		history.Remove( old );
	history.InsertBefore( 0, e );
	while ( history.Count() > GHSL_MAX_HISTORY )
		history.Remove( history.Count() - 1 );
	m_pList[GHSL_PAGE_HISTORY]->ClearSelectedItems();
	SaveTab( GHSL_PAGE_HISTORY );
	RebuildRows( GHSL_PAGE_HISTORY );
	Msg( GHSL_PREFIX "history: %d server(s), newest %s\n", history.Count(), e.szAddress );
}

bool CGhServerBrowser::Connect( const char *pszAddressOrNull )
{
	const GhSlEntry *pEntry = NULL;
	if ( pszAddressOrNull && pszAddressOrNull[0] )
	{
		pEntry = FindAny( pszAddressOrNull );
		if ( !pEntry )
		{
			unsigned char ip[4];
			unsigned short port = 0;
			SetStatus( GhSl_Text( GhServerList_ParseAddress( pszAddressOrNull, ip, port, GHSL_DEFAULT_PORT )
				? GHSL_ST_SELECT : GHSL_ST_BAD_ADDRESS ) );
			return false;
		}
	}
	else
	{
		const int tab = CurrentTab();
		const int index = SelectedEntry( tab );
		if ( index >= 0 )
			pEntry = &m_Entries[tab][index];
	}
	if ( !pEntry )
	{
		SetStatus( GhSl_Text( GHSL_ST_SELECT ) );
		return false;
	}
	const double now = Plat_FloatTime();
	if ( m_flLastConnect > 0.0 && now - m_flLastConnect < GHSL_CONNECT_GUARD )
	{
		SetStatusF( GHSL_ST_WAIT, (int)( GHSL_CONNECT_GUARD - ( now - m_flLastConnect ) ) + 1 );
		return false;
	}
	const GhSlEntry e = *pEntry;	// a copy: the history below moves entries
	char szIp[16];
	Q_snprintf( szIp, sizeof( szIp ), "%d.%d.%d.%d", e.ip[0], e.ip[1], e.ip[2], e.ip[3] );
	// The console route: leave whatever server we are on, point the two cvars at this one,
	// connect - the same server.dll command and cvars a player types. Run here and now rather
	// than queued with ClientCmd_Unrestricted: at the main menu that queue never ran them
	// (lab-seen 2026-11-11), in game it did. gh_online_disconnect only prints a line when
	// nothing is connected.
	ConVarRef cvIp( "gh_online_ip" );
	ConVarRef cvPort( "gh_online_port" );
	ConCommand *pDisconnect = g_pCVar->FindCommand( "gh_online_disconnect" );
	ConCommand *pConnect = g_pCVar->FindCommand( "gh_online_connect" );
	if ( !cvIp.IsValid() || !cvPort.IsValid() || !pDisconnect || !pConnect )
	{
		Warning( GHSL_PREFIX "the online commands are missing (server.dll not loaded?)\n" );
		return false;
	}
	// Already on this very server: connecting again would only be refused (the host keeps a v2
	// session's name for 2 s after its goodbye, so the new announce finds it taken).
	if ( GhMenu_Connected() && !Q_strcmp( cvIp.GetString(), szIp ) && cvPort.GetInt() == (int)e.port )
	{
		wchar_t already[32];
		GhSl_ToWide( e.szAddress, already, sizeof( already ) );
		SetStatusF( GHSL_ST_ALREADY, already );
		return false;
	}
	m_flLastConnect = now;
	CCommand disconnect;
	disconnect.Tokenize( "gh_online_disconnect" );
	pDisconnect->Dispatch( disconnect );
	cvIp.SetValue( szIp );
	cvPort.SetValue( (int)e.port );
	CCommand connect;
	connect.Tokenize( "gh_online_connect" );
	pConnect->Dispatch( connect );
	PushHistory( e );
	wchar_t addr[32];
	GhSl_ToWide( e.szAddress, addr, sizeof( addr ) );
	const bool bInGame = engine->IsInGame();
	SetStatusF( bInGame ? GHSL_ST_CONNECTING : GHSL_ST_CONNECT_ARMED, addr );
	Msg( GHSL_PREFIX "connect %s (%s)\n", e.szAddress, bInGame ? "in game" : "at the menu: joins when a map is loaded" );
	return true;
}

void CGhServerInfo::OnCommand( const char *command )
{
	CGhServerBrowser *pBrowser = s_hDialog.Get();
	if ( pBrowser && !Q_stricmp( command, "connect" ) )
		pBrowser->Connect( m_szAddress );
	else if ( pBrowser && !Q_stricmp( command, "refresh" ) )
		pBrowser->RefreshAddress( m_szAddress );
	else
		BaseClass::OnCommand( command );
}

//-----------------------------------------------------------------------------
// What the dialogs show, as text, with where things are: the tabs, the column headers, every row's
// cells, the buttons' bounds and the width their text needs, the right-click menu's items and the
// info dialog. For the lab (it reads bounds instead of screenshots) and for bug reports.
//-----------------------------------------------------------------------------
static void GhSl_PrintBounds( const char *pszWhat, Panel *pPanel )
{
	int x = 0, y = 0, w = 0, t = 0;
	ipanel()->GetAbsPos( pPanel->GetVPanel(), x, y );
	pPanel->GetSize( w, t );
	int cw = 0, ct = 0;
	char text[256] = { 0 };
	if ( Label *pLabel = dynamic_cast<Label *>( pPanel ) )
	{
		wchar_t wbuf[128];
		pLabel->GetText( wbuf, sizeof( wbuf ) );
		GhSl_ToUtf8( wbuf, text, sizeof( text ) );
		pLabel->GetContentSize( cw, ct );
	}
	Msg( GHSL_PREFIX "%s %s \"%s\" x=%d y=%d w=%d h=%d need=%d visible=%d\n", pszWhat, pPanel->GetName(), text,
		x, y, w, t, cw, pPanel->IsVisible() ? 1 : 0 );
}

static void GhSl_PrintList( const char *pszWhat, ListPanel *pList, int nColumns )
{
	wchar_t wbuf[256];
	char utf8[512];
	for ( int row = 0; row < pList->GetItemCount(); ++row )
	{
		const int itemID = pList->GetItemIDFromRow( row );
		char line[1024] = { 0 };
		for ( int c = 0; c < nColumns; ++c )
		{
			pList->GetCellText( itemID, c, wbuf, sizeof( wbuf ) );
			GhSl_ToUtf8( wbuf, utf8, sizeof( utf8 ) );
			Q_strncat( line, c ? " | " : "", sizeof( line ), COPY_ALL_CHARACTERS );
			Q_strncat( line, utf8, sizeof( line ), COPY_ALL_CHARACTERS );
		}
		// Where the row is on the screen (its name cell), for a mouse that aims at it.
		int cx = 0, cy = 0, cw = 0, ch = 0, lx = 0, ly = 0;
		pList->GetCellBounds( row, nColumns > 1 ? 1 : 0, cx, cy, cw, ch );
		ipanel()->GetAbsPos( pList->GetVPanel(), lx, ly );
		Msg( GHSL_PREFIX "%s %d: %s   @ x=%d y=%d w=%d h=%d%s\n", pszWhat, row, line, lx + cx, ly + cy, cw, ch,
			pList->IsItemSelected( itemID ) ? "   <- selected" : "" );
	}
}

void CGhServerInfo::Print()
{
	int x = 0, y = 0, w = 0, t = 0;
	GetBounds( x, y, w, t );
	Msg( GHSL_PREFIX "info dialog %s x=%d y=%d w=%d h=%d visible=%d\n", m_szAddress, x, y, w, t, IsVisible() ? 1 : 0 );
	for ( int i = 0; i < LINES; ++i )
		GhSl_PrintBounds( "info line", m_pLine[i] );
	GhSl_PrintList( "info player", m_pPlayers, 3 );
	for ( int i = 0; i < 3; ++i )
		GhSl_PrintBounds( "info button", m_pButton[i] );
}

void CGhServerBrowser::PrintToConsole()
{
	char utf8[512];
	GhSl_ToUtf8( GhSl_Text( GHSL_TITLE ), utf8, sizeof( utf8 ) );
	int fx = 0, fy = 0, fw = 0, ft = 0, sw = 0, sh = 0;
	GetBounds( fx, fy, fw, ft );
	surface()->GetScreenSize( sw, sh );
	Msg( GHSL_PREFIX "title \"%s\", %s text, %d server(s)%s, frame x=%d y=%d w=%d h=%d, screen %dx%d\n", utf8,
		s_bRussian ? "Russian" : "English", m_Entries[GHSL_PAGE_FAV].Count(), IsVisible() ? ", visible" : "",
		fx, fy, fw, ft, sw, sh );
	const int current = CurrentTab();
	for ( int t = 0; t < GHSL_PAGE_COUNT; ++t )
		Msg( GHSL_PREFIX "tab %d \"%s\" %d row(s)%s\n", t, GhSl_TextUtf8( s_TabTitle[t] ), m_Entries[t].Count(),
			t == current ? " <- active" : "" );
	char header[512] = { 0 };
	for ( int c = 0; c < GHSL_COLUMNS; ++c )
	{
		char text[128];
		if ( !m_pList[current]->GetColumnHeaderText( c, text, sizeof( text ) ) )
			continue;
		Q_strncat( header, c ? " | " : "", sizeof( header ), COPY_ALL_CHARACTERS );
		Q_strncat( header, text, sizeof( header ), COPY_ALL_CHARACTERS );
	}
	Msg( GHSL_PREFIX "columns: %s\n", header );
	GhSl_PrintList( "row", m_pList[current], GHSL_COLUMNS );
	GhSl_PrintBounds( "button", m_pAddServer );
	for ( int i = 0; i < 3; ++i )
		GhSl_PrintBounds( "button", m_pRight[i] );
	GhSl_PrintBounds( "label", m_pStatus );
	if ( Menu *pMenu = m_hMenu.Get() )
	{
		for ( int i = 0; i < pMenu->GetChildCount(); ++i )
		{
			Panel *pItem = pMenu->GetChild( i );
			if ( pItem && pMenu->IsVisible() && dynamic_cast<MenuItem *>( pItem ) )
				GhSl_PrintBounds( "menuitem", pItem );
		}
	}
	if ( CGhServerInfo *pInfo = s_hInfo.Get() )
		pInfo->Print();
	wchar_t wbuf[256];
	m_pStatus->GetText( wbuf, sizeof( wbuf ) );
	GhSl_ToUtf8( wbuf, utf8, sizeof( utf8 ) );
	Msg( GHSL_PREFIX "status: %s\n", utf8 );
}

//-----------------------------------------------------------------------------
// Lifetime
//-----------------------------------------------------------------------------
static CGhServerBrowser *GhSl_Dialog()
{
	if ( !s_hDialog.Get() )
	{
		VPANEL parent = enginevgui->GetPanel( PANEL_GAMEUIDLL );
		if ( !parent )
			return NULL;
		s_hDialog = new CGhServerBrowser( parent );
	}
	return s_hDialog.Get();
}

void GhServerList_Open()
{
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
		pDialog->Open();
}

//-----------------------------------------------------------------------------
// The game menu's online buttons: Disconnect and Start race
//
// Two buttons of this DLL, shown while server.dll is connected to a ghost server, at the top of
// GameUI's menu area: a panel under GameUI's root (like the Servers dialog), so they show and hide
// with GameUI. GameUI's own panels are only read (where its menu, items and title are), never
// changed: taking items out of its menu crashed GameUI (2026-11-12, GameUI.dll+0xE7DB6).
//-----------------------------------------------------------------------------
bool GhostHud_RaceActive();	// GhostHud.cpp

typedef bool ( *GhOnlineConnectedFn )();

// server.dll's online state (GhostOnlineEngine.cpp hands out the getter through its factory).
static bool GhMenu_Connected()
{
	static GhOnlineConnectedFn s_pfn = NULL;
	static double s_flNextTry = 0.0;
	if ( !s_pfn && Plat_FloatTime() >= s_flNextTry )
	{
		s_flNextTry = Plat_FloatTime() + 1.0;
#ifdef WIN32
		CreateInterfaceFn factory = Sys_GetFactory( "server.dll" );
#else
		CreateInterfaceFn factory = GhPosixGetLoadedFactory( "server.so" );
#endif
		if ( factory )
			s_pfn = (GhOnlineConnectedFn)factory( "GhOnlineMenuState001", NULL );
	}
	return s_pfn && s_pfn();
}

bool GhServerList_IsOnlineConnected()
{
	return GhMenu_Connected();
}

void GhServerList_CefEnsureLoaded()
{
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
		pDialog->EnsureLoadedHeadless();
}

void GhServerList_CefRefresh()
{
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
		pDialog->RefreshAllHeadless();
}

bool GhServerList_CefAdd( const char *pszAddress )
{
	CGhServerBrowser *pDialog = GhSl_Dialog();
	if ( !pDialog || !pszAddress || !pszAddress[0] )
		return false;
	pDialog->EnsureLoadedHeadless();
	pDialog->AddAddress( pszAddress );
	return true;
}

bool GhServerList_CefRemove( const char *pszAddress )
{
	CGhServerBrowser *pDialog = GhSl_Dialog();
	if ( !pDialog || !pszAddress || !pszAddress[0] )
		return false;
	pDialog->EnsureLoadedHeadless();
	pDialog->RemoveAddress( pszAddress );
	return true;
}

bool GhServerList_CefConnect( const char *pszAddress )
{
	CGhServerBrowser *pDialog = GhSl_Dialog();
	if ( !pDialog || !pszAddress || !pszAddress[0] )
		return false;
	pDialog->EnsureLoadedHeadless();
	return pDialog->Connect( pszAddress );
}

void GhServerList_CefBuildJson( char *pOut, int nOutSize )
{
	CGhServerBrowser *pDialog = GhSl_Dialog();
	if ( !pDialog )
	{
		Q_strncpy( pOut, "{\"online\":false,\"favorites\":[],\"history\":[],\"lan\":[]}", nOutSize );
		return;
	}
	pDialog->EnsureLoadedHeadless();
	pDialog->BuildCefJson( pOut, nOutSize );
}

// The first panel of class pszClass under panel, depth first (read only).
static VPANEL GhMenu_FindClass( VPANEL panel, const char *pszClass, int depth )
{
	if ( !Q_strcmp( ipanel()->GetClassName( panel ), pszClass ) )
		return panel;
	if ( depth >= 2 )	// GameUI's root, its base panel, the menu
		return 0;
	for ( int i = 0; i < ipanel()->GetChildCount( panel ); ++i )
	{
		VPANEL found = GhMenu_FindClass( ipanel()->GetChild( panel, i ), pszClass, depth + 1 );
		if ( found )
			return found;
	}
	return 0;
}

// The lowest shown item of GameUI's menu (read only). False when none is laid out.
static bool GhMenu_BottomItem( VPANEL menu, int &x, int &y, int &wide, int &tall )
{
	bool bFound = false;
	for ( int i = 0; i < ipanel()->GetChildCount( menu ); ++i )
	{
		VPANEL child = ipanel()->GetChild( menu, i );
		if ( !ipanel()->IsVisible( child ) || !Q_stristr( ipanel()->GetClassName( child ), "MenuItem" ) )
			continue;
		int cx, cy, cw, ct;
		ipanel()->GetAbsPos( child, cx, cy );
		ipanel()->GetSize( child, cw, ct );
		if ( ct > 0 && ( !bFound || cy > y ) )
		{
			x = cx; y = cy; wide = cw; tall = ct;
			bFound = true;
		}
	}
	return bFound;
}

// One button, drawn like GameUI's menu items (platform SourceScheme: MenuLarge, MainMenu.*).
class CGhMenuButton : public Button
{
	DECLARE_CLASS_SIMPLE( CGhMenuButton, Button );
public:
	CGhMenuButton( Panel *parent, const char *name, const wchar_t *text, const char *cmd )
		: BaseClass( parent, name, text, parent, cmd )
	{
		SetKeyBoardInputEnabled( false );
	}
	virtual void ApplySchemeSettings( IScheme *pScheme )
	{
		BaseClass::ApplySchemeSettings( pScheme );
		const Color clear( 0, 0, 0, 0 );
		SetFont( pScheme->GetFont( "MenuLarge", IsProportional() ) );
		SetDefaultColor( GetSchemeColor( "MainMenu.TextColor", pScheme ), clear );
		SetArmedColor( GetSchemeColor( "MainMenu.ArmedTextColor", pScheme ), clear );
		SetDepressedColor( GetSchemeColor( "MainMenu.DepressedTextColor", pScheme ), clear );
		SetDefaultBorder( NULL );
		SetDepressedBorder( NULL );
		SetKeyFocusBorder( NULL );
		SetContentAlignment( Label::a_west );
		SetTextInset( 0, 0 );		// Button's 6 px inset; Menu.cpp gives its items 0 - text lines up with GameUI's
	}
};

class CGhMenuButtons : public Panel
{
	DECLARE_CLASS_SIMPLE( CGhMenuButtons, Panel );
public:
	CGhMenuButtons( VPANEL parent ) : BaseClass( NULL, "GhMenuButtons" ), m_bCorner( false ), m_flNextFind( 0.0 )
	{
		SetParent( parent );
		SetScheme( "SourceScheme" );	// GameUI's scheme: the menu's font and colours
		SetPaintBackgroundEnabled( false );
		SetKeyBoardInputEnabled( false );
		SetZPos( 0 );		// GameUI's dialogs (Options, Quit, Servers) come to the front over us
		m_pButton[0] = new CGhMenuButton( this, "GhDisconnect", GhSl_Text( GHSL_MENU_DISCONNECT ), "disconnect" );
		m_pButton[1] = new CGhMenuButton( this, "GhRace", GhSl_Text( GHSL_MENU_RACE ), "race" );
		SetVisible( false );
	}

	// vgui ticks during level loads too (the game-system pass that calls Place may not): gone with
	// GameUI's menu, never clickable over the loading screen.
	virtual void OnThink()
	{
		VPANEL menu = m_hGameMenu.Get();
		if ( !menu || !ipanel()->IsVisible( menu ) )
			SetVisible( false );
	}

	virtual void OnCommand( const char *command )
	{
		if ( !Q_strcmp( command, "disconnect" ) )
			engine->ClientCmd_Unrestricted( "gh_servers_disconnect" );
		else if ( !Q_strcmp( command, "race" ) )
			engine->ClientCmd_Unrestricted( "gh_servers_race" );
		else
			BaseClass::OnCommand( command );
	}

	// Every frame: shown while connected and GameUI's menu is up (Start race only on a real map),
	// right under GameUI's last item (Quit), at the menu's own pitch (owner 2026-11-12: above it the HL2
	// title leaves no room); in the screen's top left only if that would run off the screen.
	void Place( bool bOnline )
	{
		if ( GhMainMenu_IsActive() )
		{
			if ( IsVisible() )
				SetVisible( false );
			return;
		}
		VPANEL root = GetVParent();
		VPANEL menu = m_hGameMenu.Get();
		if ( !menu && Plat_FloatTime() >= m_flNextFind )
		{
			m_flNextFind = Plat_FloatTime() + 1.0;
			menu = root ? GhMenu_FindClass( root, "CGameMenu", 0 ) : 0;
			m_hGameMenu.Set( menu );
		}
		int ix = 0, iy = 0, iw = 0, ih = 0;
		if ( !bOnline || !menu || !ipanel()->IsVisible( menu ) || !GhMenu_BottomItem( menu, ix, iy, iw, ih ) )
		{
			if ( IsVisible() )
				SetVisible( false );
			return;
		}
		const bool bMap = engine->IsInGame() && !engine->IsLevelMainMenuBackground();
		const int n = bMap ? 2 : 1;
		int rx = 0, ry = 0;
		ipanel()->GetAbsPos( root, rx, ry );
		int y = iy + ih * 5 / 2;	// a gap of one and a half items under Quit (owner 2026-11-12)
		int rw = 0, rt = 0;
		ipanel()->GetSize( root, rw, rt );
		m_bCorner = ( y + n * ih > ry + rt );
		if ( m_bCorner )
			y = ih / 2;
		SetBounds( ix - rx, y - ry, iw, n * ih );
		for ( int k = 0; k < 2; ++k )
		{
			m_pButton[k]->SetBounds( 0, k * ih, iw, ih );
			m_pButton[k]->SetVisible( k < n );
		}
		if ( !IsVisible() )
			SetVisible( true );
	}

	Button *m_pButton[2];
	bool m_bCorner;
	VPanelHandle m_hGameMenu;
	double m_flNextFind;
};

static DHANDLE<CGhMenuButtons> s_hGhMenuButtons;
static int s_nGhMenuLogged = -1;	// the state the console last heard about

static void GhMenu_Update()
{
	if ( !s_hGhMenuButtons.Get() )
	{
		VPANEL root = enginevgui->GetPanel( PANEL_GAMEUIDLL );
		if ( !root )
			return;
		s_hGhMenuButtons = new CGhMenuButtons( root );
	}
	const bool bOnline = GhMenu_Connected();
	s_hGhMenuButtons->Place( bOnline );
	const int nState = bOnline ? ( engine->IsInGame() && !engine->IsLevelMainMenuBackground() ? 2 : 1 ) : 0;
	if ( nState != s_nGhMenuLogged )
	{
		s_nGhMenuLogged = nState;
		static const char *const s_pszState[3] = {
			"no Disconnect / Start race (not connected to a ghost server)",
			"Disconnect shown (connected to a ghost server, no map: Start race needs one)",
			"Disconnect and Start race shown (connected to a ghost server)" };
		Msg( GHSL_PREFIX "game menu: %s\n", s_pszState[nState] );
	}
}

// Polls the dialog's socket every frame (HudUpdate runs the per-frame systems at the menu and in
// game): the panel's own tick is not enough, since a dialog under a hidden GameUI (the pause
// menu closed with a refresh still running) was never ticked (lab-seen 2026-11-11).
// Destroyed before VGui_Shutdown flushes deletions (CHLClient::Shutdown runs the game systems'
// Shutdown first), so no panel of this DLL outlives it under GameUI's root; the socket goes too.
class CGhServerListSystem : public CAutoGameSystemPerFrame
{
public:
	CGhServerListSystem() : CAutoGameSystemPerFrame( "CGhServerListSystem" ) {}
	virtual void Update( float frametime )
	{
		(void)frametime;
		if ( s_hDialog.Get() )
			s_hDialog->Poll();
		GhMenu_Update();
	}
	virtual void Shutdown()
	{
		if ( s_hDialog.Get() )
			s_hDialog->MarkForDeletion();
		s_hDialog = NULL;
		if ( s_hInfo.Get() )
			s_hInfo->MarkForDeletion();
		s_hInfo = NULL;
		if ( s_hGhMenuButtons.Get() )
			s_hGhMenuButtons->MarkForDeletion();
		s_hGhMenuButtons = NULL;
		GhSlNet_Close();
	}
};
static CGhServerListSystem s_GhServerListSystem;

//-----------------------------------------------------------------------------
// Console
//-----------------------------------------------------------------------------
CON_COMMAND( gh_servers, "Open the ghost server list (the main menu's Servers button)." )
{
	GhServerList_Open();
}

CON_COMMAND( gh_servers_add, "Add a ghost server to the list: gh_servers_add <IP>[:port] (port 22228 if left out)." )
{
	if ( args.ArgC() < 2 )
	{
		Msg( "Usage: gh_servers_add <IP>[:port]\n" );
		return;
	}
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
	{
		if ( !pDialog->IsVisible() )
			pDialog->Open();
		pDialog->AddAddress( args.ArgS() );
	}
}

CON_COMMAND( gh_servers_remove, "Remove a ghost server from the list: gh_servers_remove <IP>[:port]." )
{
	if ( args.ArgC() < 2 )
	{
		Msg( "Usage: gh_servers_remove <IP>[:port]\n" );
		return;
	}
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
		pDialog->RemoveAddress( args.ArgS() );
}

CON_COMMAND( gh_servers_refresh, "Ask every server in the list for its name, players and race." )
{
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
	{
		// Opening refreshes by itself (Open); an open dialog is asked again.
		if ( !pDialog->IsVisible() )
			pDialog->Open();
		else
			pDialog->Refresh();
	}
}

CON_COMMAND( gh_servers_connect, "Connect to a server of the list: gh_servers_connect <IP>[:port] (the selected one if left out)." )
{
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
		pDialog->Connect( args.ArgC() >= 2 ? args.ArgS() : NULL );
}

CON_COMMAND( gh_servers_print, "Print what the server list dialog shows (columns, rows, players, status)." )
{
	if ( CGhServerBrowser *pDialog = GhSl_Dialog() )
		pDialog->PrintToConsole();
}

// The game menu's two entries. Run here and now, like Connect: a server.dll command queued from
// the main menu never runs (see CGhServerBrowser::Connect).
static void GhMenu_Run( const char *pszCommand, const char *pszLine )
{
	ConCommand *pCmd = g_pCVar->FindCommand( pszCommand );
	if ( !pCmd )
	{
		Warning( GHSL_PREFIX "%s is missing (server.dll not loaded?)\n", pszCommand );
		return;
	}
	CCommand args;
	args.Tokenize( pszLine );
	pCmd->Dispatch( args );
}

CON_COMMAND( gh_servers_disconnect, "Leave the ghost server (the game menu's Disconnect)." )
{
	GhMenu_Run( "gh_online_disconnect", "gh_online_disconnect" );
}

CON_COMMAND( gh_servers_race, "Start a race on the ghost server, or join the one being set up (the game menu's Start race)." )
{
	if ( !GhMenu_Connected() )
	{
		Msg( GHSL_PREFIX "not connected to a ghost server\n" );
		return;
	}
	// The host refuses a second /race while one is set up or running; /ready joins one being
	// set up, and the host says so itself when it is too late for that.
	const bool bJoin = GhostHud_RaceActive();
	Msg( GHSL_PREFIX "game menu: %s\n", bJoin ? "/ready (a race is on)" : "/race" );
	GhMenu_Run( "gh_say", bJoin ? "gh_say /ready" : "gh_say /race" );
}

#ifdef GH_NOTICE_LAB_HOOKS
// Lab builds only, for check_serverlist_lab.py: switch the Servers dialog's tab, its language (the
// dialogs are made again in it) or its size, to read its layout (gh_servers_print) in each.
CON_COMMAND( _gh_servers_lab, "lab: tab <0-2> | info <IP:port> | lang russian|english | size <w> <h>" )
{
	CGhServerBrowser *pDialog = GhSl_Dialog();
	if ( !pDialog || args.ArgC() < 3 )
		return;
	if ( !Q_strcmp( args[1], "tab" ) )
		pDialog->ShowTab( atoi( args[2] ) );
	else if ( !Q_strcmp( args[1], "info" ) )
	{
		// The tokenizer splits "IP:port" at the colon: put it back together.
		char szAddr[64] = { 0 };
		for ( int i = 2; i < args.ArgC(); ++i )
			Q_strncat( szAddr, args[i], sizeof( szAddr ), COPY_ALL_CHARACTERS );
		pDialog->OpenInfo( szAddr );
	}
	else if ( !Q_strcmp( args[1], "size" ) && args.ArgC() >= 4 )
	{
		pDialog->SetSize( atoi( args[2] ), atoi( args[3] ) );
		pDialog->MoveToCenterOfScreen();
		pDialog->InvalidateLayout( true, false );
		if ( CGhServerInfo *pInfo = s_hInfo.Get() )
		{
			pInfo->SetSize( MAX( 360, atoi( args[2] ) * 2 / 3 ), MAX( 320, atoi( args[3] ) * 2 / 3 ) );
			pInfo->InvalidateLayout( true, false );
		}
	}
	else if ( !Q_strcmp( args[1], "lang" ) )
	{
		s_bRussian = !Q_strcmp( args[2], "russian" );
		for ( int i = 0; i < GHSL_TEXT_COUNT; ++i )
			V_UTF8ToUnicode( s_GhSlTextUtf8[i][s_bRussian ? 0 : 1], s_GhSlTextWide[i], sizeof( s_GhSlTextWide[i] ) );
		s_bLanguageKnown = true;
		pDialog->MarkForDeletion();
		s_hDialog = NULL;
		if ( s_hInfo.Get() )
			s_hInfo->MarkForDeletion();
		s_hInfo = NULL;
		GhServerList_Open();
	}
	Msg( GHSL_PREFIX "lab: %s %s done\n", args[1], args[2] );
}

// Lab builds only (build-notice-lab-client.cmd; never in a release DLL), for check_menu_lab.py:
// prints the two buttons, GameUI's menu items (read only) and where vgui's cursor is and what it
// is over, so a check can aim real mouse messages and see they arrived.
CON_COMMAND( _gh_menu_lab, "lab: print the game menu's online buttons, GameUI's items and the cursor | type <letters>" )
{
	if ( args.ArgC() >= 3 && !Q_strcmp( args[1], "type" ) )
	{
		// Letters as vgui's input hands a typed key to the panel with key focus (its "KeyTyped" message):
		// the hidden lab desktop gets no keyboard of its own.
		VPANEL focus = input()->GetFocus();
		for ( const char *p = args[2]; *p && focus; ++p )
		{
			KeyValues *msg = new KeyValues( "KeyTyped", "unichar", *p );
			ipanel()->SendMessage( focus, msg, 0 );
			msg->deleteThis();
		}
		Msg( GHSL_PREFIX "game menu lab: typed %s into %s\n", args[2], focus ? ipanel()->GetName( focus ) : "-" );
		return;
	}
	int x = 0, y = 0, wide = 0, tall = 0;
	CGhMenuButtons *pButtons = s_hGhMenuButtons.Get();
	if ( pButtons )
	{
		pButtons->GetBounds( x, y, wide, tall );
		Msg( GHSL_PREFIX "game menu lab: buttons visible=%d corner=%d x=%d y=%d wide=%d tall=%d race=%d\n",
			pButtons->IsVisible() && ipanel()->IsVisible( pButtons->GetVParent() ) ? 1 : 0, pButtons->m_bCorner ? 1 : 0,
			x, y, wide, tall, pButtons->m_pButton[1]->IsVisible() ? 1 : 0 );
		for ( int k = 0; k < 2; ++k )
		{
			wchar_t wbuf[128];
			char utf8[256];
			pButtons->m_pButton[k]->GetText( wbuf, sizeof( wbuf ) );
			GhSl_ToUtf8( wbuf, utf8, sizeof( utf8 ) );
			Msg( GHSL_PREFIX "game menu lab: text %s %s\n", pButtons->m_pButton[k]->GetName(), utf8 );
		}
	}
	VPANEL menu = pButtons ? pButtons->m_hGameMenu.Get() : 0;
	for ( int i = 0; menu && i < ipanel()->GetChildCount( menu ); ++i )
	{
		VPANEL child = ipanel()->GetChild( menu, i );
		if ( !Q_stristr( ipanel()->GetClassName( child ), "MenuItem" ) )
			continue;
		ipanel()->GetAbsPos( child, x, y );
		ipanel()->GetSize( child, wide, tall );
		Msg( GHSL_PREFIX "game menu lab: item %s visible=%d x=%d y=%d wide=%d tall=%d\n", ipanel()->GetName( child ),
			ipanel()->IsVisible( child ) ? 1 : 0, x, y, wide, tall );
	}
	int mx = 0, my = 0, mw = 0, mt = 0, cx = 0, cy = 0, sw = 0, sh = 0;
	if ( menu )
	{
		ipanel()->GetAbsPos( menu, mx, my );
		ipanel()->GetSize( menu, mw, mt );
	}
	input()->GetCursorPos( cx, cy );
	VPANEL over = input()->GetMouseOver();
	surface()->GetScreenSize( sw, sh );
	Msg( GHSL_PREFIX "game menu lab: state online=%d map=%d background=%d menu_visible=%d menu_x=%d menu_y=%d "
		"menu_wide=%d menu_tall=%d screen=%dx%d cursor=%d,%d over=%s focus=%s russian=%d\n",
		GhMenu_Connected() ? 1 : 0, engine->IsInGame() ? 1 : 0, engine->IsLevelMainMenuBackground() ? 1 : 0,
		menu && ipanel()->IsVisible( menu ) ? 1 : 0, mx, my, mw, mt, sw, sh, cx, cy,
		over ? ipanel()->GetName( over ) : "-", input()->GetFocus() ? ipanel()->GetName( input()->GetFocus() ) : "-",
		s_bRussian ? 1 : 0 );
}
#endif
