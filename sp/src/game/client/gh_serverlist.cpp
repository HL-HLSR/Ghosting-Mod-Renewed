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
#include "gh_serverlist.h"
#include "gh_serverlist_proto.h"
#include "gh_serverlist_net.h"

#include <vgui/IVGui.h>
#include <vgui/IPanel.h>
#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>
#include <vgui_controls/Frame.h>
#include <vgui_controls/ListPanel.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/TextEntry.h>
#include <vgui_controls/Label.h>
#include <vgui_controls/PHandle.h>
#include "ienginevgui.h"
#include "filesystem.h"
#include "KeyValues.h"
#include "igamesystem.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"
#include "tier1/interface.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

#define GHSL_FILE "cfg/gh_serverlist.txt"
#define GHSL_PREFIX "[Servers] "

static const int GHSL_MAX_SERVERS = 64;
static const int GHSL_DEFAULT_PORT = 22228;		// gh_online_port's default, ghserver's PORT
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
	GHSL_MENU_RACE,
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
	{ "\xD0\x9D\xD0\x90\xD0\xA7\xD0\x90\xD0\xA2\xD0\xAC \xD0\x93\xD0\x9E\xD0\x9D\xD0\x9A\xD0\xA3", "START RACE" },	// MENU_RACE (the game menu's entry)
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
// The dialog
//-----------------------------------------------------------------------------
class CGhServerBrowser : public Frame
{
	DECLARE_CLASS_SIMPLE( CGhServerBrowser, Frame );

public:
	explicit CGhServerBrowser( VPANEL parent );
	virtual ~CGhServerBrowser();

	void Open();
	bool AddAddress( const char *pszText );
	bool RemoveAddress( const char *pszText );
	void Refresh();
	bool Connect( const char *pszAddressOrNull );
	void PrintToConsole();
	// Reads the replies and runs the retries. Called from the panel's tick and from a per-frame game
	// system (CGhServerListSystem): a hidden panel (the menu closed in game) may not be ticked, and
	// a refresh must still finish. Cheap and throttled; never blocks.
	void Poll();

protected:
	virtual void OnCommand( const char *command );
	virtual void PerformLayout();
	virtual void OnTick();

	MESSAGE_FUNC( OnItemSelected, "ItemSelected" );
	MESSAGE_FUNC_INT( OnItemChosen, "ListPanelItemChosen", itemID );
	MESSAGE_FUNC( OnTextNewLine, "TextNewLine" );

private:
	void Load();
	void Save();
	int Find( const unsigned char ip[4], unsigned short port ) const;
	int SelectedEntry() const;
	void RebuildRows();
	void UpdateRow( int index );
	void FillRow( KeyValues *kv, const GhSlEntry &e );
	void ShowPlayers( int index );
	void SendQuery( GhSlEntry &e );
	void HandleDatagram( const unsigned char *p, int n, const unsigned char ip[4], unsigned short port );
	void FinishEntry( GhSlEntry &e );
	void CheckRefreshDone();
	void SetStatus( const wchar_t *pwsz );
	void SetStatusF( GhSlTextId id, ... );
	void PrintEntry( const GhSlEntry &e );

	ListPanel *m_pServers;
	ListPanel *m_pPlayers;
	TextEntry *m_pAddress;
	Label *m_pAddressLabel;
	Label *m_pPlayersLabel;
	Label *m_pStatus;
	Button *m_pAdd;
	Button *m_pRemove;
	Button *m_pRefresh;
	Button *m_pConnect;
	Button *m_pClose;

	CUtlVector<GhSlEntry> m_Entries;
	bool m_bRefreshing;
	bool m_bNamesChanged;
	double m_flLastConnect;
	double m_flLastPoll;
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
	SetMinimumSize( 640, 420 );
	SetSize( 780, 520 );
	SetTitle( GhSl_Text( GHSL_TITLE ), true );
	SetKeyBoardInputEnabled( true );
	SetMouseInputEnabled( true );

	m_bRefreshing = false;
	m_bNamesChanged = false;
	m_flLastConnect = 0.0;
	m_flLastPoll = 0.0;
	m_bCentered = false;

	m_pServers = new ListPanel( this, "ServerList" );
	m_pServers->AddColumnHeader( 0, "name", "", 250, 120, 2000, ListPanel::COLUMN_RESIZEWITHWINDOW );
	m_pServers->AddColumnHeader( 1, "players", "", 70, 50, 200 );
	m_pServers->AddColumnHeader( 2, "map", "", 170, 80, 600 );
	m_pServers->AddColumnHeader( 3, "ping", "", 50, 40, 200 );
	m_pServers->AddColumnHeader( 4, "version", "", 60, 40, 200 );
	m_pServers->AddColumnHeader( 5, "address", "", 140, 80, 400 );
	const GhSlTextId cols[] = { GHSL_COL_NAME, GHSL_COL_PLAYERS, GHSL_COL_MAP, GHSL_COL_PING, GHSL_COL_VERSION, GHSL_COL_ADDRESS };
	for ( int i = 0; i < 6; ++i )
	{
		wchar_t buf[64];
		Q_wcsncpy( buf, GhSl_Text( cols[i] ), sizeof( buf ) );
		m_pServers->SetColumnHeaderText( i, buf );
	}
	m_pServers->SetSortFunc( 1, GhSl_SortPlayers );
	m_pServers->SetSortFunc( 3, GhSl_SortPing );
	m_pServers->SetMultiselectEnabled( false );
	m_pServers->SetEmptyListText( GhSl_Text( GHSL_ST_EMPTY ) );
	m_pServers->AddActionSignalTarget( this );

	m_pPlayers = new ListPanel( this, "PlayerList" );
	m_pPlayers->AddColumnHeader( 0, "pname", "", 260, 100, 2000, ListPanel::COLUMN_RESIZEWITHWINDOW );
	m_pPlayers->AddColumnHeader( 1, "plauncher", "", 120, 60, 300 );
	m_pPlayers->AddColumnHeader( 2, "prole", "", 220, 60, 600 );
	const GhSlTextId pcols[] = { GHSL_PCOL_NAME, GHSL_PCOL_LAUNCHER, GHSL_PCOL_ROLE };
	for ( int i = 0; i < 3; ++i )
	{
		wchar_t buf[64];
		Q_wcsncpy( buf, GhSl_Text( pcols[i] ), sizeof( buf ) );
		m_pPlayers->SetColumnHeaderText( i, buf );
	}
	m_pPlayers->SetMultiselectEnabled( false );

	m_pPlayersLabel = new Label( this, "PlayersLabel", GhSl_Text( GHSL_LBL_PLAYERS ) );
	m_pStatus = new Label( this, "StatusLabel", L"" );
	m_pAddressLabel = new Label( this, "AddressLabel", GhSl_Text( GHSL_LBL_ADDRESS ) );
	m_pAddress = new TextEntry( this, "AddressEntry" );
	m_pAddress->SetMaximumCharCount( 32 );
	m_pAddress->SendNewLine( true );
	m_pAddress->AddActionSignalTarget( this );

	m_pAdd = new Button( this, "AddButton", GhSl_Text( GHSL_BTN_ADD ), this, "add" );
	m_pRemove = new Button( this, "RemoveButton", GhSl_Text( GHSL_BTN_REMOVE ), this, "remove" );
	m_pRefresh = new Button( this, "RefreshButton", GhSl_Text( GHSL_BTN_REFRESH ), this, "refresh" );
	m_pConnect = new Button( this, "ConnectButton", GhSl_Text( GHSL_BTN_CONNECT ), this, "connect" );
	m_pClose = new Button( this, "CloseButton", GhSl_Text( GHSL_BTN_CLOSE ), this, "Close" );

	ivgui()->AddTickSignal( GetVPanel(), 50 );

	Load();
	RebuildRows();
}

CGhServerBrowser::~CGhServerBrowser()
{
	GhSlNet_Close();
}

void CGhServerBrowser::Open()
{
	if ( !m_bCentered )
	{
		MoveToCenterOfScreen();
		m_bCentered = true;
	}
	Activate();
	Msg( GHSL_PREFIX "opened: %d saved server(s), %s text\n", m_Entries.Count(), s_bRussian ? "Russian" : "English" );
	// The engine's browser asks on open, and so does this one.
	if ( m_Entries.Count() > 0 && !m_bRefreshing )
		Refresh();
	else if ( m_Entries.Count() == 0 )
		SetStatus( GhSl_Text( GHSL_ST_EMPTY ) );
}

void CGhServerBrowser::PerformLayout()
{
	BaseClass::PerformLayout();
	int x, y, wide, tall;
	GetClientArea( x, y, wide, tall );
	const int gap = 6;
	const int btnH = 24;
	const int labelH = 20;

	const int rowY = y + tall - btnH;
	const int statusY = rowY - gap - labelH;
	const int listsTop = y;
	const int listsBottom = statusY - gap;
	const int listsH = listsBottom - listsTop - labelH - gap;
	const int serversH = ( listsH * 62 ) / 100;
	const int playersH = listsH - serversH;

	m_pServers->SetBounds( x, listsTop, wide, serversH );
	m_pPlayersLabel->SetBounds( x, listsTop + serversH + gap / 2, wide, labelH );
	m_pPlayers->SetBounds( x, listsTop + serversH + labelH + gap, wide, playersH );
	m_pStatus->SetBounds( x, statusY, wide, labelH );

	int cx = x;
	m_pAddressLabel->SetBounds( cx, rowY, 130, btnH );
	cx += 132;
	m_pAddress->SetBounds( cx, rowY, 160, btnH );
	cx += 164;
	m_pAdd->SetBounds( cx, rowY, 90, btnH );
	cx += 94;
	m_pRemove->SetBounds( cx, rowY, 90, btnH );

	int rx = x + wide;
	rx -= 90;
	m_pClose->SetBounds( rx, rowY, 90, btnH );
	rx -= 124;
	m_pConnect->SetBounds( rx, rowY, 120, btnH );
	rx -= 104;
	m_pRefresh->SetBounds( rx, rowY, 100, btnH );
}

//-----------------------------------------------------------------------------
// The file
//-----------------------------------------------------------------------------
void CGhServerBrowser::Load()
{
	m_Entries.RemoveAll();
	const bool bExists = g_pFullFileSystem->FileExists( GHSL_FILE, "MOD" );
	if ( bExists )
	{
		KeyValues *kv = new KeyValues( "GhServerList" );
		if ( kv->LoadFromFile( g_pFullFileSystem, GHSL_FILE, "MOD" ) )
		{
			for ( KeyValues *s = kv->GetFirstTrueSubKey(); s && m_Entries.Count() < GHSL_MAX_SERVERS; s = s->GetNextTrueSubKey() )
			{
				GhSlEntry e;
				memset( &e, 0, sizeof( e ) );
				if ( !GhServerList_ParseAddress( s->GetString( "address", "" ), e.ip, e.port, GHSL_DEFAULT_PORT ) )
					continue;
				if ( Find( e.ip, e.port ) >= 0 )
					continue;
				GhServerList_FormatAddress( e.ip, e.port, e.szAddress, sizeof( e.szAddress ) );
				GhSl_CleanName( s->GetString( "name", "" ), e.szSavedName, sizeof( e.szSavedName ) );
				e.state = GHSL_S_IDLE;
				m_Entries.AddToTail( e );
			}
		}
		kv->deleteThis();
		return;
	}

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
			m_Entries.AddToTail( e );
			Save();
		}
	}
}

void CGhServerBrowser::Save()
{
	KeyValues *kv = new KeyValues( "GhServerList" );
	for ( int i = 0; i < m_Entries.Count(); ++i )
	{
		KeyValues *s = new KeyValues( "server" );
		s->SetString( "address", m_Entries[i].szAddress );
		s->SetString( "name", m_Entries[i].szSavedName );
		kv->AddSubKey( s );
	}
	if ( !kv->SaveToFile( g_pFullFileSystem, GHSL_FILE, "MOD" ) )
		Warning( GHSL_PREFIX "could not write %s\n", GHSL_FILE );
	kv->deleteThis();
	m_bNamesChanged = false;
}

int CGhServerBrowser::Find( const unsigned char ip[4], unsigned short port ) const
{
	for ( int i = 0; i < m_Entries.Count(); ++i )
	{
		if ( m_Entries[i].port == port && memcmp( m_Entries[i].ip, ip, 4 ) == 0 )
			return i;
	}
	return -1;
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
		GhSlTextId race = GHSL_TEXT_COUNT;
		switch ( e.info.race )
		{
		case GH_SL_RACE_LOBBY: race = GHSL_RACE_LOBBY; break;
		case GH_SL_RACE_COUNTDOWN_MAP:
		case GH_SL_RACE_COUNTDOWN_START: race = GHSL_RACE_COUNTDOWN; break;
		case GH_SL_RACE_LOADING: race = GHSL_RACE_LOADING; break;
		case GH_SL_RACE_STAGING: race = GHSL_RACE_STAGING; break;
		case GH_SL_RACE_RACING: race = GHSL_RACE_RUNNING; break;
		default: break;
		}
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
	kv->SetWString( "name", name );
	kv->SetWString( "players", players );
	kv->SetWString( "map", map );
	kv->SetWString( "ping", ping );
	kv->SetWString( "version", version );
	kv->SetWString( "address", address );
	kv->SetInt( "players_n", nPlayers );
	kv->SetInt( "ping_n", nPing );
}

void CGhServerBrowser::RebuildRows()
{
	// The row that was selected stays selected; with none, the first one is, so the players panel
	// has something to show.
	int selected = SelectedEntry();
	if ( selected < 0 && m_Entries.Count() > 0 )
		selected = 0;
	m_pServers->RemoveAll();
	for ( int i = 0; i < m_Entries.Count(); ++i )
	{
		KeyValues *kv = new KeyValues( "server" );
		FillRow( kv, m_Entries[i] );
		const int itemID = m_pServers->AddItem( kv, (unsigned int)i, false, false );
		kv->deleteThis();
		if ( i == selected )
			m_pServers->SetSingleSelectedItem( itemID );
	}
	ShowPlayers( SelectedEntry() );
}

void CGhServerBrowser::UpdateRow( int index )
{
	for ( int row = 0; row < m_pServers->GetItemCount(); ++row )
	{
		const int itemID = m_pServers->GetItemIDFromRow( row );
		if ( itemID < 0 || (int)m_pServers->GetItemUserData( itemID ) != index )
			continue;
		KeyValues *kv = m_pServers->GetItem( itemID );
		if ( kv )
		{
			FillRow( kv, m_Entries[index] );
			m_pServers->ApplyItemChanges( itemID );
		}
		break;
	}
	if ( index == SelectedEntry() )
		ShowPlayers( index );
}

int CGhServerBrowser::SelectedEntry() const
{
	if ( m_pServers->GetSelectedItemsCount() < 1 )
		return -1;
	const int itemID = m_pServers->GetSelectedItem( 0 );
	if ( itemID < 0 )
		return -1;
	const int index = (int)m_pServers->GetItemUserData( itemID );
	return ( index >= 0 && index < m_Entries.Count() ) ? index : -1;
}

void CGhServerBrowser::ShowPlayers( int index )
{
	m_pPlayers->RemoveAll();
	if ( index < 0 || index >= m_Entries.Count() )
		return;
	const GhSlEntry &e = m_Entries[index];
	if ( e.state != GHSL_S_DONE || !e.bHaveInfo )
		return;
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
	// The reply lists at most 32 (and fewer when long names fill 512 bytes); the count is the
	// whole lobby.
	if ( e.info.players > e.info.nListed )
	{
		wchar_t more[32];
		V_snwprintf( more, ARRAYSIZE( more ), L"+%d", e.info.players - e.info.nListed );
		KeyValues *kv = new KeyValues( "player" );
		kv->SetWString( "pname", more );
		m_pPlayers->AddItem( kv, 0, false, false );
		kv->deleteThis();
	}
}

void CGhServerBrowser::OnItemSelected()
{
	ShowPlayers( SelectedEntry() );
}

void CGhServerBrowser::OnItemChosen( int itemID )
{
	(void)itemID;
	Connect( NULL );
}

void CGhServerBrowser::OnTextNewLine()
{
	OnCommand( "add" );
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
	if ( !Q_stricmp( command, "add" ) )
	{
		char szText[64];
		m_pAddress->GetText( szText, sizeof( szText ) );
		if ( AddAddress( szText ) )
			m_pAddress->SetText( "" );
		return;
	}
	if ( !Q_stricmp( command, "remove" ) )
	{
		const int index = SelectedEntry();
		if ( index < 0 )
		{
			SetStatus( GhSl_Text( GHSL_ST_SELECT ) );
			return;
		}
		RemoveAddress( m_Entries[index].szAddress );
		return;
	}
	if ( !Q_stricmp( command, "refresh" ) )
	{
		Refresh();
		return;
	}
	if ( !Q_stricmp( command, "connect" ) )
	{
		Connect( NULL );
		return;
	}
	BaseClass::OnCommand( command );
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
	if ( Find( e.ip, e.port ) >= 0 )
	{
		SetStatus( GhSl_Text( GHSL_ST_DUPLICATE ) );
		return false;
	}
	if ( m_Entries.Count() >= GHSL_MAX_SERVERS )
	{
		SetStatus( GhSl_Text( GHSL_ST_FULL ) );
		return false;
	}
	e.state = GHSL_S_IDLE;
	const int index = m_Entries.AddToTail( e );
	Save();
	RebuildRows();
	wchar_t addr[32];
	GhSl_ToWide( e.szAddress, addr, sizeof( addr ) );
	SetStatusF( GHSL_ST_ADDED, addr );
	// Ask the new one right away, like the rest at the next refresh.
	if ( GhSlNet_Open() )
	{
		SendQuery( m_Entries[index] );
		m_bRefreshing = true;
		UpdateRow( index );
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
	const int index = Find( ip, port );
	if ( index < 0 )
	{
		SetStatus( GhSl_Text( GHSL_ST_SELECT ) );
		return false;
	}
	wchar_t addr[32];
	GhSl_ToWide( m_Entries[index].szAddress, addr, sizeof( addr ) );
	m_Entries.Remove( index );
	Save();
	RebuildRows();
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
	if ( m_Entries.Count() == 0 )
	{
		SetStatus( GhSl_Text( GHSL_ST_EMPTY ) );
		return;
	}
	if ( !GhSlNet_Open() )
	{
		SetStatus( GhSl_Text( GHSL_ST_SOCKET ) );
		return;
	}
	for ( int i = 0; i < m_Entries.Count(); ++i )
	{
		GhSlEntry &e = m_Entries[i];
		e.state = GHSL_S_IDLE;
		e.nTries = 0;
		e.requestId = 0;
		SendQuery( e );
	}
	m_bRefreshing = true;
	RebuildRows();
	SetStatusF( GHSL_ST_REFRESHING, m_Entries.Count() );
}

void CGhServerBrowser::HandleDatagram( const unsigned char *p, int n, const unsigned char ip[4], unsigned short port )
{
	const int index = Find( ip, port );
	if ( index < 0 || n < 1 )
		return;
	GhSlEntry &e = m_Entries[index];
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
			FinishEntry( e );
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
			m_bNamesChanged = true;
		}
		FinishEntry( e );
	}
}

void CGhServerBrowser::FinishEntry( GhSlEntry &e )
{
	const int index = (int)( &e - m_Entries.Base() );
	PrintEntry( e );
	UpdateRow( index );
	CheckRefreshDone();
}

void CGhServerBrowser::CheckRefreshDone()
{
	if ( !m_bRefreshing )
		return;
	int nAnswered = 0;
	for ( int i = 0; i < m_Entries.Count(); ++i )
	{
		const GhSlState s = m_Entries[i].state;
		if ( s == GHSL_S_WAIT_CHALLENGE || s == GHSL_S_WAIT_INFO )
			return;
		if ( s == GHSL_S_DONE )
			++nAnswered;
	}
	m_bRefreshing = false;
	if ( m_bNamesChanged )
		Save();
	SetStatusF( GHSL_ST_REFRESHED, nAnswered, m_Entries.Count() );
}

void CGhServerBrowser::OnTick()
{
	BaseClass::OnTick();
	Poll();
}

void CGhServerBrowser::Poll()
{
	if ( !m_bRefreshing )
		return;
	const double flNow = Plat_FloatTime();
	if ( flNow - m_flLastPoll < 0.015 )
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
	if ( !m_bRefreshing )
		return;
	const double now = Plat_FloatTime();
	for ( int i = 0; i < m_Entries.Count(); ++i )
	{
		GhSlEntry &e = m_Entries[i];
		if ( e.state != GHSL_S_WAIT_CHALLENGE && e.state != GHSL_S_WAIT_INFO )
			continue;
		if ( now - e.flSent < GHSL_RETRY_SECONDS )
			continue;
		if ( e.nTries < GHSL_TRIES )
		{
			SendQuery( e );
			continue;
		}
		e.state = GHSL_S_NO_REPLY;
		FinishEntry( e );
		if ( !m_bRefreshing )
			break;
	}
}

bool CGhServerBrowser::Connect( const char *pszAddressOrNull )
{
	int index = -1;
	if ( pszAddressOrNull && pszAddressOrNull[0] )
	{
		unsigned char ip[4];
		unsigned short port = 0;
		if ( !GhServerList_ParseAddress( pszAddressOrNull, ip, port, GHSL_DEFAULT_PORT ) )
		{
			SetStatus( GhSl_Text( GHSL_ST_BAD_ADDRESS ) );
			return false;
		}
		index = Find( ip, port );
	}
	else
	{
		index = SelectedEntry();
	}
	if ( index < 0 )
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
	const GhSlEntry &e = m_Entries[index];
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
	m_flLastConnect = now;
	m_pServers->ClearSelectedItems();
	for ( int row = 0; row < m_pServers->GetItemCount(); ++row )
	{
		const int itemID = m_pServers->GetItemIDFromRow( row );
		if ( itemID >= 0 && (int)m_pServers->GetItemUserData( itemID ) == index )
			m_pServers->SetSingleSelectedItem( itemID );
	}
	ShowPlayers( index );
	CCommand disconnect;
	disconnect.Tokenize( "gh_online_disconnect" );
	pDisconnect->Dispatch( disconnect );
	cvIp.SetValue( szIp );
	cvPort.SetValue( (int)e.port );
	CCommand connect;
	connect.Tokenize( "gh_online_connect" );
	pConnect->Dispatch( connect );
	wchar_t addr[32];
	GhSl_ToWide( e.szAddress, addr, sizeof( addr ) );
	const bool bInGame = engine->IsInGame();
	SetStatusF( bInGame ? GHSL_ST_CONNECTING : GHSL_ST_CONNECT_ARMED, addr );
	Msg( GHSL_PREFIX "connect %s (%s)\n", e.szAddress, bInGame ? "in game" : "at the menu: joins when a map is loaded" );
	return true;
}

// What the dialog shows, as text: the title, the column headers, every row's cells and the
// selected server's players, each converted back to UTF-8. For the lab and for bug reports.
void CGhServerBrowser::PrintToConsole()
{
	char utf8[512];
	wchar_t wbuf[256];
	GhSl_ToUtf8( GhSl_Text( GHSL_TITLE ), utf8, sizeof( utf8 ) );
	Msg( GHSL_PREFIX "title \"%s\", %s text, %d server(s)%s\n", utf8, s_bRussian ? "Russian" : "English",
		m_Entries.Count(), IsVisible() ? ", visible" : "" );
	char header[512] = { 0 };
	for ( int c = 0; c < 6; ++c )
	{
		char text[128];
		if ( !m_pServers->GetColumnHeaderText( c, text, sizeof( text ) ) )
			continue;
		Q_strncat( header, c ? " | " : "", sizeof( header ), COPY_ALL_CHARACTERS );
		Q_strncat( header, text, sizeof( header ), COPY_ALL_CHARACTERS );
	}
	Msg( GHSL_PREFIX "columns: %s\n", header );
	for ( int row = 0; row < m_pServers->GetItemCount(); ++row )
	{
		const int itemID = m_pServers->GetItemIDFromRow( row );
		char line[1024] = { 0 };
		for ( int c = 0; c < 6; ++c )
		{
			m_pServers->GetCellText( itemID, c, wbuf, sizeof( wbuf ) );
			GhSl_ToUtf8( wbuf, utf8, sizeof( utf8 ) );
			Q_strncat( line, c ? " | " : "", sizeof( line ), COPY_ALL_CHARACTERS );
			Q_strncat( line, utf8, sizeof( line ), COPY_ALL_CHARACTERS );
		}
		Msg( GHSL_PREFIX "row %d: %s%s\n", row, line, m_pServers->IsItemSelected( itemID ) ? "   <- selected" : "" );
	}
	for ( int row = 0; row < m_pPlayers->GetItemCount(); ++row )
	{
		const int itemID = m_pPlayers->GetItemIDFromRow( row );
		char line[512] = { 0 };
		for ( int c = 0; c < 3; ++c )
		{
			m_pPlayers->GetCellText( itemID, c, wbuf, sizeof( wbuf ) );
			GhSl_ToUtf8( wbuf, utf8, sizeof( utf8 ) );
			Q_strncat( line, c ? " | " : "", sizeof( line ), COPY_ALL_CHARACTERS );
			Q_strncat( line, utf8, sizeof( line ), COPY_ALL_CHARACTERS );
		}
		Msg( GHSL_PREFIX "player %d: %s\n", row, line );
	}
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
// The game menu's online entries: Disconnect and Start race
//
// GameMenu.res lists them first ("GhDisconnect", "GhRace"). GameUI (a closed engine DLL) has no
// "only while online" flag, and in game it applies its own flags to the menu's items every frame,
// so hiding them would not hold (lab-seen 2026-11-11). Instead, while server.dll is not connected
// to a ghost server, the two are taken out of the menu panel (no parent, hidden): GameUI's pass
// no longer reaches them and the menu lays itself out without them. Connected, they go back in
// and GameUI shows them like any other item (Start race is "OnlyInGame": a race needs a map).
// GameUI's panels are reached only through vgui2's shared panel interface and messages (IPanel,
// "GetText", "SetText", "Invalidate"), never as C++ objects: GameUI's classes are not this DLL's.
//-----------------------------------------------------------------------------
bool GhostHud_RaceActive();	// GhostHud.cpp

// GameUI names a menu item's panel after its "label" (lab-seen 2026-11-11).
static const char *const s_GhMenuItemNames[2] = { "#GameUI_GameMenu_Disconnect", "START RACE" };
static VPanelHandle s_hGhMenuItem[2];
static VPanelHandle s_hGhMenu;		// GameUI's menu, the items' home
static double s_flGhMenuNextFind = 0.0;
static int s_nGhMenuTries = 0;
static int s_nGhMenuLogged = -1;	// the state the console last heard about
static int s_nGhMenuStray = 0;		// times an item out of the menu was found shown (something else showed it)

typedef bool ( *GhOnlineConnectedFn )();

// server.dll's online state (GhostOnlineEngine.cpp hands out the getter through its factory).
static bool GhMenu_Connected()
{
	static GhOnlineConnectedFn s_pfn = NULL;
	static double s_flNextTry = 0.0;
	if ( !s_pfn && Plat_FloatTime() >= s_flNextTry )
	{
		s_flNextTry = Plat_FloatTime() + 1.0;
		CreateInterfaceFn factory = Sys_GetFactory( "server.dll" );
		if ( factory )
			s_pfn = (GhOnlineConnectedFn)factory( "GhOnlineMenuState001", NULL );
	}
	return s_pfn && s_pfn();
}

static VPANEL GhMenu_Find( VPANEL panel, const char *pszName, int depth )
{
	if ( !Q_strcmp( ipanel()->GetName( panel ), pszName ) && Q_stristr( ipanel()->GetClassName( panel ), "MenuItem" ) )
		return panel;
	if ( depth >= 4 )	// GameUI's root, its base panel, the menu, the item
		return 0;
	for ( int i = 0; i < ipanel()->GetChildCount( panel ); ++i )
	{
		VPANEL found = GhMenu_Find( ipanel()->GetChild( panel, i ), pszName, depth + 1 );
		if ( found )
			return found;
	}
	return 0;
}

static void GhMenu_Send( VPANEL panel, KeyValues *msg )
{
	if ( panel )
		ipanel()->SendMessage( panel, msg, 0 );
	msg->deleteThis();
}

// The menu and its owner (which places it on the screen) lay themselves out again.
static void GhMenu_Relayout( VPANEL menu )
{
	GhMenu_Send( menu, new KeyValues( "Invalidate" ) );
	GhMenu_Send( ipanel()->GetParent( menu ), new KeyValues( "Invalidate" ) );
}

// Puts each item in the menu (bIn) or takes it out, hidden.
static void GhMenu_Place( VPANEL menu, bool bIn )
{
	bool bMoved = false;
	for ( int k = 0; k < 2; ++k )
	{
		VPANEL item = s_hGhMenuItem[k].Get();
		if ( !item )
			continue;
		const bool bHome = ( ipanel()->GetParent( item ) == menu );
		if ( !bHome && ipanel()->IsVisible( item ) )
			++s_nGhMenuStray;
		if ( bIn && !bHome )
		{
			ipanel()->SetParent( item, menu );
			ipanel()->SetVisible( item, k == 0 || engine->IsInGame() );
			bMoved = true;
		}
		else if ( !bIn && ( bHome || ipanel()->IsVisible( item ) ) )
		{
			ipanel()->SetVisible( item, false );
			ipanel()->SetParent( item, 0 );
			bMoved = true;
		}
	}
	if ( bMoved )
		GhMenu_Relayout( menu );
}

static void GhMenu_Sync()
{
	VPANEL menu = s_hGhMenu.Get();
	// GameUI may rebuild its items in the same menu panel: a lost item means look again.
	if ( menu && ( !s_hGhMenuItem[0].Get() || !s_hGhMenuItem[1].Get() ) )
	{
		s_hGhMenu.Set( 0 );
		menu = 0;
	}
	if ( !menu && Plat_FloatTime() >= s_flGhMenuNextFind )
	{
		// GameUI makes its menu at start (and again if it remakes it; the old items went with the
		// old menu). Every frame for the first 600 tries, so a new menu never shows Disconnect for
		// long; then once a second (a GameMenu.res without the two entries).
		s_flGhMenuNextFind = ( ++s_nGhMenuTries > 600 ) ? Plat_FloatTime() + 1.0 : 0.0;
		VPANEL root = enginevgui->GetPanel( PANEL_GAMEUIDLL );
		VPANEL item0 = root ? GhMenu_Find( root, s_GhMenuItemNames[0], 0 ) : 0;
		VPANEL item1 = root ? GhMenu_Find( root, s_GhMenuItemNames[1], 0 ) : 0;
		if ( item0 && item1 && ipanel()->GetParent( item0 ) == ipanel()->GetParent( item1 ) )
		{
			menu = ipanel()->GetParent( item0 );
			s_hGhMenu.Set( menu );
			s_nGhMenuTries = 0;
			s_hGhMenuItem[0].Set( item0 );
			s_hGhMenuItem[1].Set( item1 );
			// Start race in the language GameUI shows Disconnect in (its own localization, from
			// the start language), so the two never differ: Cyrillic there, Russian here.
			KeyValues *kv = new KeyValues( "GetText" );
			bool bCyrillic = false;
			if ( ipanel()->RequestInfo( item0, kv ) )
			{
				for ( const wchar_t *w = kv->GetWString( "text" ); *w && !bCyrillic; ++w )
					bCyrillic = ( *w >= 0x0400 && *w <= 0x04FF );
			}
			kv->deleteThis();
			wchar_t text[64];
			V_UTF8ToUnicode( s_GhSlTextUtf8[GHSL_MENU_RACE][bCyrillic ? 0 : 1], text, sizeof( text ) );
			KeyValues *msg = new KeyValues( "SetText" );
			msg->SetWString( "text", text );
			GhMenu_Send( item1, msg );
			GhMenu_Relayout( menu );
		}
	}
	if ( !menu )
		return;
	const bool bOnline = GhMenu_Connected();
	GhMenu_Place( menu, bOnline );
	const int nState = bOnline ? ( engine->IsInGame() ? 2 : 1 ) : 0;
	if ( nState != s_nGhMenuLogged )
	{
		s_nGhMenuLogged = nState;
		static const char *const s_pszState[3] = {
			"Disconnect and Start race hidden (not connected to a ghost server)",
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
		GhMenu_Sync();
	}
	virtual void Shutdown()
	{
		if ( s_hDialog.Get() )
			s_hDialog->MarkForDeletion();
		s_hDialog = NULL;
		GhSlNet_Close();
		// The two menu items back home (hidden), so GameUI frees them with its menu.
		if ( VPANEL menu = s_hGhMenu.Get() )
		{
			for ( int k = 0; k < 2; ++k )
			{
				if ( VPANEL item = s_hGhMenuItem[k].Get() )
				{
					if ( ipanel()->GetParent( item ) != menu )
						ipanel()->SetParent( item, menu );
				}
			}
		}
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
// Lab builds only (build-notice-lab-client.cmd; never in a release DLL), for check_menu_lab.py:
// "print" lists GameUI's menu items as vgui2 sees them (ours by their GameMenu.res keys; one out
// of the menu counts as hidden), "press GhDisconnect|GhRace" fires one the way a click does (the
// item's own "PressButton").
CON_COMMAND( _gh_menu_lab, "lab: print | press GhDisconnect|GhRace" )
{
	static const char *const s_pszKeys[2] = { "GhDisconnect", "GhRace" };
	VPANEL menu = s_hGhMenu.Get();
	if ( args.ArgC() >= 3 && !Q_strcmp( args[1], "press" ) )
	{
		VPANEL target = 0;
		for ( int k = 0; k < 2; ++k )
		{
			if ( !Q_strcmp( args[2], s_pszKeys[k] ) )
				target = s_hGhMenuItem[k].Get();
		}
		GhMenu_Send( target, new KeyValues( "PressButton" ) );
		Msg( GHSL_PREFIX "game menu lab: %s %s\n", target ? "pressed" : "no item", args[2] );
		return;
	}
	int x = 0, y = 0, wide = 0, tall = 0, sw = 0, sh = 0;
	for ( int k = 0; k < 2; ++k )
	{
		VPANEL item = s_hGhMenuItem[k].Get();
		if ( !item )
			continue;
		const bool bIn = ( ipanel()->GetParent( item ) == menu );
		ipanel()->GetAbsPos( item, x, y );
		ipanel()->GetSize( item, wide, tall );
		Msg( GHSL_PREFIX "game menu lab: item %s visible=%d y=%d tall=%d\n", s_pszKeys[k],
			bIn && ipanel()->IsVisible( item ) ? 1 : 0, bIn ? y : 0, bIn ? tall : 0 );
		KeyValues *kv = new KeyValues( "GetText" );
		char utf8[256] = { 0 };
		if ( ipanel()->RequestInfo( item, kv ) )
			GhSl_ToUtf8( kv->GetWString( "text" ), utf8, sizeof( utf8 ) );
		kv->deleteThis();
		Msg( GHSL_PREFIX "game menu lab: text %s %s\n", s_pszKeys[k], utf8 );
	}
	for ( int i = 0; menu && i < ipanel()->GetChildCount( menu ); ++i )
	{
		VPANEL child = ipanel()->GetChild( menu, i );
		if ( !Q_stristr( ipanel()->GetClassName( child ), "MenuItem" ) || child == s_hGhMenuItem[0].Get()
			|| child == s_hGhMenuItem[1].Get() )
			continue;
		ipanel()->GetAbsPos( child, x, y );
		ipanel()->GetSize( child, wide, tall );
		Msg( GHSL_PREFIX "game menu lab: item %s visible=%d y=%d tall=%d\n", ipanel()->GetName( child ),
			ipanel()->IsVisible( child ) ? 1 : 0, y, tall );
	}
	x = y = wide = tall = 0;
	if ( menu )
	{
		ipanel()->GetAbsPos( menu, x, y );
		ipanel()->GetSize( menu, wide, tall );
	}
	surface()->GetScreenSize( sw, sh );
	Msg( GHSL_PREFIX "game menu lab: state online=%d ingame=%d found=%d stray=%d menu_y=%d menu_tall=%d "
		"menu_visible=%d screen_tall=%d russian=%d\n", GhMenu_Connected() ? 1 : 0, engine->IsInGame() ? 1 : 0,
		( s_hGhMenuItem[0].Get() ? 1 : 0 ) + ( s_hGhMenuItem[1].Get() ? 1 : 0 ), s_nGhMenuStray, y, tall,
		menu && ipanel()->IsVisible( menu ) ? 1 : 0, sh, s_bRussian ? 1 : 0 );
}
#endif
