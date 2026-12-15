//=============================================================================
// gh_cef_ui - Native Lightweight WebView2 (Edge Chromium) GameUI replacement
// built directly into Ghosting Mod: Renewed (client.dll).
//
// VS2013 (v120) C++11 compatible, zero extra static .lib dependencies:
// dynamically loads WebView2Loader.dll and dwmapi.dll at runtime.
//=============================================================================
#include "cbase.h"

#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#include <objbase.h>
#pragma warning(pop)
#undef PostMessage
#undef SendMessage
#undef CreateFont
#undef GetClassName
#undef CreateEvent
#undef GetTickCount
#undef GetAsyncKeyState
#undef min
#undef max
#endif

#include "gh_cef_ui.h"
#include "GameUI/IGameUI.h"
#include "ienginevgui.h"
#include "tier1/strtools.h"
#include "c_baseplayer.h"
#include "c_basehlplayer.h"
#include "basecombatweapon_shared.h"
#include "weapon_selection.h"

#include <vgui/Cursor.h>
#include <vgui/IPanel.h>
#include <vgui/ISurface.h>
#include <vgui/IVGui.h>
#include <vgui_controls/Panel.h>
#include <vgui_controls/PHandle.h>

#include "gh_mydemos.h"
#include "gh_serverlist.h"

#ifdef WIN32
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "../../thirdparty/webview2/WebView2.h"
#else
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern bool GhostHud_RaceActive(); // GhostHud.cpp

static ConVar gh_cef_ui(
	"gh_cef_ui",
	"1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Enable lightweight WebView2/WebKitGTK GameUI main menu replacement (1 = CEF/WebView, 0 = VGUI)." );

static ConVar gh_cef_hud(
	"gh_cef_hud",
	"1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Enable click-through HLSR-themed CEF in-game HUD and hide stock VGUI HUD." );

static ConVar gh_cef_crosshair(
	"gh_cef_crosshair",
	"1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Enable customizable HTML/SVG crosshair in CEF HUD and hide VGUI crosshairs." );

bool GhCefUi_IsHudActive()
{
	return gh_cef_ui.GetBool() && gh_cef_hud.GetBool();
}

bool GhCefUi_ShouldHideVguiHud( const char *pszElementName )
{
	// When switched to Classic VGUI (gh_cef_ui 0), restore ALL stock VGUI HUD elements!
	if ( !gh_cef_ui.GetBool() || !pszElementName || !pszElementName[0] )
		return false;

	if ( gh_cef_hud.GetBool() && gh_cef_crosshair.GetBool() )
	{
		if ( Q_strcmp( pszElementName, "CHudCrosshair" ) == 0 ||
		     Q_strcmp( pszElementName, "CHudGhCrosshair" ) == 0 )
			return true;
	}

	if ( !gh_cef_hud.GetBool() )
		return false;

	// Suppress stock HL2 VGUI HUD + Ghosting VGUI speedometer replaced by the CEF HUD,
	// while preserving chat, race/ghost HUD, and CHudWeaponSelection's ShouldDraw()
	// (CHudWeaponSelection checks BaseClass::ShouldDraw() for input handling; its Paint() is
	// skipped directly in hud_weaponselection.cpp when GhCefUi_IsHudActive() is true).
	return ( Q_strcmp( pszElementName, "CHudHealth" ) == 0 ||
	         Q_strcmp( pszElementName, "CHudBattery" ) == 0 ||
	         Q_strcmp( pszElementName, "CHudAmmo" ) == 0 ||
	         Q_strcmp( pszElementName, "CHudSecondaryAmmo" ) == 0 ||
	         Q_strcmp( pszElementName, "CHudSuitPower" ) == 0 ||
	         Q_strcmp( pszElementName, "CHudQuickInfo" ) == 0 ||
	         Q_strcmp( pszElementName, "CHudDamageIndicator" ) == 0 ||
	         Q_strcmp( pszElementName, "CHudSpeedMeter" ) == 0 );
}

#ifndef WIN32

//=============================================================================
// Linux 64-bit WebKit2GTK helper backend (spawns ui/bttrui/gh_cef_helper.py
// over non-blocking stdin/stdout JSON pipes — zero 32-bit WebKit deps!)
//=============================================================================
namespace {

static std::string PosixJsonEscape( const std::string &in )
{
	std::string out;
	out.reserve( in.size() + 8 );
	for ( size_t i = 0; i < in.size(); ++i )
	{
		unsigned char c = static_cast<unsigned char>( in[i] );
		switch ( c )
		{
			case '\"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default: if ( c >= 0x20 ) out.push_back( static_cast<char>( c ) ); break;
		}
	}
	return out;
}

static std::string PosixJsonQuote( const std::string &s ) { return "\"" + PosixJsonEscape( s ) + "\""; }

static bool PosixJsonStr( const std::string &j, const std::string &k, std::string &out )
{
	std::string n = "\"" + k + "\"";
	size_t p = j.find( n );
	if ( p == std::string::npos ) return false;
	p += n.size();
	while ( p < j.size() && ( j[p] == ' ' || j[p] == ':' ) ) ++p;
	if ( p >= j.size() || j[p] != '\"' ) return false;
	++p;
	std::string r;
	while ( p < j.size() )
	{
		char c = j[p++];
		if ( c == '\"' ) { out = r; return true; }
		if ( c == '\\' && p < j.size() ) r.push_back( j[p++] );
		else r.push_back( c );
	}
	return false;
}

static bool PosixJsonInt( const std::string &j, const std::string &k, int &out )
{
	std::string n = "\"" + k + "\"";
	size_t p = j.find( n );
	if ( p == std::string::npos ) return false;
	p += n.size();
	while ( p < j.size() && ( j[p] == ' ' || j[p] == ':' ) ) ++p;
	if ( p >= j.size() ) return false;
	char *e = NULL;
	long v = strtol( j.c_str() + p, &e, 10 );
	if ( e == j.c_str() + p ) return false;
	out = static_cast<int>( v );
	return true;
}

class CGhCefLinuxPanel : public vgui::Panel {
	DECLARE_CLASS_SIMPLE( CGhCefLinuxPanel, vgui::Panel );
public:
	explicit CGhCefLinuxPanel( vgui::VPANEL parent ) : BaseClass( NULL, "GhCefMainMenuPanel" )
	{
		SetParent( parent );
		SetPaintBackgroundEnabled( false );
		SetPaintBorderEnabled( false );
		SetMouseInputEnabled( false );
		SetKeyBoardInputEnabled( false );
		SetBounds( 0, 0, 1, 1 );
		SetVisible( true );
	}
};

class CGhCefLinuxRuntime {
public:
	CGhCefLinuxRuntime()
		: m_pGameUI( NULL ), m_pid( -1 ), m_fdWrite( -1 ), m_fdRead( -1 )
		, m_bOverride( false ), m_bFailed( false ), m_bReady( false )
		, m_bNativeBypass( false ), m_flBypassStart( 0.0 ), m_flLastPush( 0.0 )
	{}

	bool IsActive() { return m_bOverride && m_bReady && m_hPanel.Get() != NULL; }
	bool HasFailed() const { return m_bFailed; }

	void Reload() { SendLine( "{\"type\":\"reload\"}" ); }

	void Sync( IGameUI *pGameUI, vgui::VPANEL basePanel, bool bGameUIVisible )
	{
		m_pGameUI = pGameUI;
		if ( m_bFailed ) return;

		if ( m_pid < 0 )
		{
			if ( !StartHelper() )
			{
				m_bFailed = true;
				return;
			}
		}

		PollHelper();
		if ( m_bFailed || !m_bReady ) return;

		if ( pGameUI && basePanel )
		{
			if ( !m_hPanel.Get() ) m_hPanel = new CGhCefLinuxPanel( basePanel );
			if ( !m_bOverride && m_hPanel.Get() )
			{
				pGameUI->SetMainMenuOverride( m_hPanel->GetVPanel() );
				m_bOverride = true;
			}
		}

		if ( !bGameUIVisible ) m_bNativeBypass = false;

		const bool bConsole = engine && engine->Con_IsVisible();
		const bool bLoading = engine && engine->IsDrawingLoadingImage();
		const bool bPlayable = engine && engine->IsInGame() && !engine->IsLevelMainMenuBackground();

		const char *mode = "hidden";
		if ( !bLoading && !bConsole )
		{
			if ( bGameUIVisible && !m_bNativeBypass ) mode = "menu";
			else if ( !bGameUIVisible && bPlayable && gh_cef_hud.GetBool() ) mode = "hud";
		}

		int sw = 0, sh = 0;
		if ( engine ) engine->GetScreenSize( sw, sh );
		if ( m_lastMode != mode )
		{
			m_lastMode = mode;
			std::ostringstream os;
			os << "{\"type\":\"mode\",\"mode\":" << PosixJsonQuote( mode ) << ",\"w\":" << sw << ",\"h\":" << sh << "}";
			SendLine( os.str() );
		}

		const double now = Plat_FloatTime();
		const double interval = ( m_lastMode == "hud" ) ? 0.033 : 0.25;
		if ( m_lastMode != "hidden" && ( now - m_flLastPush ) >= interval )
		{
			m_flLastPush = now;
			std::string st = BuildStateJson( m_lastMode == "hud" );
			if ( st != m_lastState )
			{
				m_lastState = st;
				SendLine( "{\"type\":\"state\",\"data\":" + st + "}" );
			}
		}
	}

	void Deactivate( IGameUI *pGameUI )
	{
		if ( m_lastMode != "hidden" )
		{
			m_lastMode = "hidden";
			SendLine( "{\"type\":\"mode\",\"mode\":\"hidden\",\"w\":0,\"h\":0}" );
		}
		if ( m_bOverride )
		{
			if ( pGameUI ) pGameUI->SetMainMenuOverride( NULL );
			m_bOverride = false;
		}
	}

	void Shutdown( IGameUI *pGameUI )
	{
		Deactivate( pGameUI, 0 );
		if ( m_hPanel.Get() ) { m_hPanel->MarkForDeletion(); m_hPanel = NULL; }
		if ( m_fdWrite >= 0 ) { SendLine( "{\"type\":\"quit\"}" ); close( m_fdWrite ); m_fdWrite = -1; }
		if ( m_fdRead >= 0 ) { close( m_fdRead ); m_fdRead = -1; }
		if ( m_pid > 0 ) { kill( m_pid, SIGTERM ); waitpid( m_pid, NULL, WNOHANG ); m_pid = -1; }
		m_bReady = false;
	}

private:
	bool StartHelper()
	{
		const char *gdir = engine ? engine->GetGameDirectory() : "";
		m_modDir = gdir ? gdir : "";
		m_uiDir = m_modDir + "/ui/bttrui";
		std::string helperPath = m_uiDir + "/gh_cef_helper.py";
		if ( access( helperPath.c_str(), R_OK ) != 0 )
		{
			Warning( "[gh_cef_ui] Linux helper not found at %s; falling back to VGUI.\n", helperPath.c_str() );
			return false;
		}

		int pIn[2], pOut[2];
		if ( pipe( pIn ) != 0 || pipe( pOut ) != 0 ) return false;

		pid_t pid = fork();
		if ( pid < 0 ) { close( pIn[0] ); close( pIn[1] ); close( pOut[0] ); close( pOut[1] ); return false; }
		if ( pid == 0 )
		{
			dup2( pIn[0], STDIN_FILENO );
			dup2( pOut[1], STDOUT_FILENO );
			close( pIn[0] ); close( pIn[1] ); close( pOut[0] ); close( pOut[1] );
			execlp( "python3", "python3", helperPath.c_str(), m_uiDir.c_str(), (char *)NULL );
			_exit( 127 );
		}

		close( pIn[0] );
		close( pOut[1] );
		fcntl( pOut[0], F_SETFL, O_NONBLOCK );
		m_pid = pid;
		m_fdWrite = pIn[1];
		m_fdRead = pOut[0];
		return true;
	}

	void SendLine( const std::string &line )
	{
		if ( m_fdWrite < 0 ) return;
		std::string payload = line + "\n";
		(void)write( m_fdWrite, payload.data(), payload.size() );
	}

	void PollHelper()
	{
		if ( m_fdRead < 0 ) return;
		char buf[4096];
		for ( ;; )
		{
			ssize_t n = read( m_fdRead, buf, sizeof( buf ) );
			if ( n > 0 )
			{
				m_rxBuf.append( buf, static_cast<size_t>( n ) );
				size_t nl = 0;
				while ( ( nl = m_rxBuf.find( '\n' ) ) != std::string::npos )
				{
					std::string line = m_rxBuf.substr( 0, nl );
					m_rxBuf.erase( 0, nl + 1 );
					HandleMessage( line );
				}
			}
			else if ( n == 0 )
			{
				m_bFailed = true;
				break;
			}
			else
			{
				if ( errno != EAGAIN && errno != EWOULDBLOCK ) m_bFailed = true;
				break;
			}
		}
	}

	std::string BuildStateJson( bool hudMode ) const
	{
		const bool rawInGame = engine && engine->IsInGame();
		const bool bgMap = engine && engine->IsLevelMainMenuBackground();
		const bool playable = rawInGame && !bgMap;
		int hp = 0, armor = 0, clip1 = -1, ammo1 = -1, ammo2 = -1;
		float speed = 0.0f;
		bool alive = false, suit = false;
		if ( playable )
		{
			if ( C_BasePlayer *p = C_BasePlayer::GetLocalPlayer() )
			{
				hp = p->GetHealth();
				alive = p->IsAlive();
				suit = p->IsSuitEquipped();
				speed = p->GetAbsVelocity().Length2D();
				if ( C_BaseHLPlayer *hl = dynamic_cast<C_BaseHLPlayer *>( p ) )
					armor = static_cast<int>( hl->m_HL2Local.m_flSuitPower + 0.5f );
				if ( C_BaseCombatWeapon *w = p->GetActiveWeapon() )
				{
					clip1 = w->Clip1();
					int pt = w->GetPrimaryAmmoType(), st = w->GetSecondaryAmmoType();
					if ( pt >= 0 ) ammo1 = p->GetAmmoCount( pt );
					if ( st >= 0 ) ammo2 = p->GetAmmoCount( st );
				}
			}
		}
		char lang[64] = "";
		if ( engine ) engine->GetUILanguage( lang, sizeof( lang ) );
		const char *lvl = ( engine && engine->GetLevelName() ) ? engine->GetLevelName() : "";
		std::ostringstream os;
		os << "{\"inGame\":" << ( playable ? "true" : "false" )
		   << ",\"hudMode\":" << ( hudMode ? "true" : "false" )
		   << ",\"onlineConnected\":" << ( GhServerList_IsOnlineConnected() ? "true" : "false" )
		   << ",\"mapName\":" << PosixJsonQuote( lvl )
		   << ",\"uiLanguage\":" << PosixJsonQuote( lang[0] ? lang : "english" )
		   << ",\"ghVersion\":\"linux\""
		   << ",\"hud\":{\"alive\":" << ( alive ? "true" : "false" )
		   << ",\"suit\":" << ( suit ? "true" : "false" )
		   << ",\"hp\":" << hp << ",\"armor\":" << armor
		   << ",\"speed\":" << static_cast<int>( speed + 0.5f )
		   << ",\"clip1\":" << clip1 << ",\"ammo1\":" << ammo1 << ",\"ammo2\":" << ammo2 << "}}";
		return os.str();
	}

	void HandleMessage( const std::string &msg )
	{
		std::string type;
		if ( !PosixJsonStr( msg, "type", type ) ) return;
		if ( type == "ready" ) { m_bReady = true; return; }
		if ( type == "accel" )
		{
			std::string val;
			PosixJsonStr( msg, "value", val );
			if ( val == "escape" && engine && engine->IsInGame() && !engine->IsLevelMainMenuBackground() && m_pGameUI )
				m_pGameUI->SendMainMenuCommand( "ResumeGame" );
			else if ( val == "console" && engine ) engine->ClientCmd_Unrestricted( "toggleconsole" );
			else if ( val == "toggle" ) gh_cef_ui.SetValue( 0 );
			return;
		}
		int reqId = 0;
		bool hasId = PosixJsonInt( msg, "id", reqId );
		std::string val;
		PosixJsonStr( msg, "value", val );
		if ( type == "cmd" && engine ) engine->ClientCmd_Unrestricted( val.c_str() );
		else if ( type == "menuCmd" && m_pGameUI ) m_pGameUI->SendMainMenuCommand( val.c_str() );
		else if ( type == "openNative" )
		{
			m_bNativeBypass = true;
			m_flBypassStart = Plat_FloatTime();
			if ( val.compare( 0, 7, "engine " ) == 0 && engine ) engine->ClientCmd_Unrestricted( val.c_str() + 7 );
			else if ( m_pGameUI ) m_pGameUI->SendMainMenuCommand( val.c_str() );
		}
		else if ( type == "openMyDemos" ) { m_bNativeBypass = true; GhMyDemos_Open(); }
		else if ( type == "setCvar" && engine )
		{
			std::string name;
			if ( PosixJsonStr( msg, "name", name ) && !name.empty() )
			{
				std::string cmd = name + " \"" + val + "\"";
				engine->ClientCmd_Unrestricted( cmd.c_str() );
			}
		}
		else if ( type == "getState" && hasId )
		{
			std::ostringstream os;
			os << "{\"id\":" << reqId << ",\"data\":" << BuildStateJson( m_lastMode == "hud" ) << "}";
			SendLine( os.str() );
		}
		else if ( type == "getServers" && hasId )
		{
			static char s_buf[65536];
			GhServerList_CefBuildJson( s_buf, sizeof( s_buf ) );
			std::ostringstream os;
			os << "{\"id\":" << reqId << ",\"data\":" << s_buf << "}";
			SendLine( os.str() );
		}
		else if ( type == "refreshServers" ) GhServerList_CefRefresh();
		else if ( type == "addServer" && hasId ) { bool ok = GhServerList_CefAdd( val.c_str() ); std::ostringstream os; os << "{\"id\":" << reqId << ",\"data\":" << ( ok ? "true" : "false" ) << "}"; SendLine( os.str() ); }
		else if ( type == "removeServer" && hasId ) { bool ok = GhServerList_CefRemove( val.c_str() ); std::ostringstream os; os << "{\"id\":" << reqId << ",\"data\":" << ( ok ? "true" : "false" ) << "}"; SendLine( os.str() ); }
		else if ( type == "connectServer" && hasId ) { bool ok = GhServerList_CefConnect( val.c_str() ); std::ostringstream os; os << "{\"id\":" << reqId << ",\"data\":" << ( ok ? "true" : "false" ) << "}"; SendLine( os.str() ); }
		else if ( type == "disconnectServer" && engine ) engine->ClientCmd_Unrestricted( "gh_servers_disconnect\n" );
		else if ( type == "startRace" && engine ) engine->ClientCmd_Unrestricted( "gh_servers_race\n" );
		else if ( type == "setEnabled" ) gh_cef_ui.SetValue( 0 );
	}

	IGameUI *m_pGameUI;
	vgui::DHANDLE<CGhCefLinuxPanel> m_hPanel;
	pid_t m_pid;
	int m_fdWrite;
	int m_fdRead;
	std::string m_modDir;
	std::string m_uiDir;
	std::string m_rxBuf;
	std::string m_lastMode;
	std::string m_lastState;
	bool m_bOverride;
	bool m_bFailed;
	bool m_bReady;
	bool m_bNativeBypass;
	double m_flBypassStart;
	double m_flLastPush;
};

static CGhCefLinuxRuntime s_LinuxCef;

} // namespace

CON_COMMAND( gh_cef_ui_reload, "Hot-reload the WebKitGTK GameUI interface." ) { s_LinuxCef.Reload(); }

bool GhCefUi_IsWantActive() { return gh_cef_ui.GetBool() && !s_LinuxCef.HasFailed(); }
bool GhCefUi_IsActive() { return gh_cef_ui.GetBool() && s_LinuxCef.IsActive(); }
void GhCefUi_SyncOverride( IGameUI *pGameUI, vgui::VPANEL basePanel, bool bGameUIVisible )
{
	if ( gh_cef_ui.GetBool() ) s_LinuxCef.Sync( pGameUI, basePanel, bGameUIVisible );
	else s_LinuxCef.Deactivate( pGameUI );
}
void GhCefUi_Shutdown( IGameUI *pGameUI ) { s_LinuxCef.Shutdown( pGameUI ); }

#else // WIN32

namespace {

// ---------------------------------------------------------------------------
// Dynamic DLL bindings (no dwmapi.lib or WebView2LoaderStatic.lib needed -> VS2013 safe)
// ---------------------------------------------------------------------------
struct DwmMargins {
	int cxLeftWidth;
	int cxRightWidth;
	int cyTopHeight;
	int cyBottomHeight;
};

struct WcaAccentPolicy {
	int AccentState;
	int AccentFlags;
	unsigned int GradientColor;
	int AnimationId;
};

struct WcaAttribData {
	int Attrib;
	void *pvData;
	size_t cbData;
};

typedef HRESULT (WINAPI *FnDwmExtendFrameIntoClientArea)( HWND, const DwmMargins * );
typedef BOOL (WINAPI *FnSetWindowCompositionAttribute)( HWND, WcaAttribData * );
typedef HRESULT (STDAPICALLTYPE *FnCreateCoreWebView2EnvironmentWithOptions)(
	PCWSTR browserExecutableFolder,
	PCWSTR userDataFolder,
	ICoreWebView2EnvironmentOptions *environmentOptions,
	ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *environmentCreatedHandler );

static HMODULE s_hWebView2Loader = NULL;
static FnCreateCoreWebView2EnvironmentWithOptions s_pfnCreateWebView2Env = NULL;
static HMODULE s_hDwmApi = NULL;
static FnDwmExtendFrameIntoClientArea s_pfnDwmExtendFrame = NULL;
static FnSetWindowCompositionAttribute s_pfnSetWindowCompositionAttribute = NULL;

static void EnsureDwmLoaded()
{
	if ( !s_hDwmApi )
	{
		s_hDwmApi = LoadLibraryW( L"dwmapi.dll" );
		if ( s_hDwmApi )
		{
			s_pfnDwmExtendFrame = reinterpret_cast<FnDwmExtendFrameIntoClientArea>(
				GetProcAddress( s_hDwmApi, "DwmExtendFrameIntoClientArea" ) );
		}
	}
	if ( !s_pfnSetWindowCompositionAttribute )
	{
		HMODULE hUser32 = GetModuleHandleW( L"user32.dll" );
		if ( hUser32 )
		{
			s_pfnSetWindowCompositionAttribute = reinterpret_cast<FnSetWindowCompositionAttribute>(
				GetProcAddress( hUser32, "SetWindowCompositionAttribute" ) );
		}
	}
}

static const wchar_t *kCefBlurClass = L"GhCefHudBlurWindow";
static bool s_bBlurClassReg = false;

static LRESULT CALLBACK CefBlurWndProc( HWND hwnd, UINT msg, WPARAM wp, LPARAM lp )
{
	switch ( msg )
	{
	case WM_NCHITTEST:
		return HTTRANSPARENT;
	case WM_MOUSEACTIVATE:
		return MA_NOACTIVATE;
	case WM_ERASEBKGND:
		return 1;
	case WM_PAINT:
	{
		PAINTSTRUCT ps;
		HDC hdc = BeginPaint( hwnd, &ps );
		if ( hdc )
			FillRect( hdc, &ps.rcPaint, static_cast<HBRUSH>( GetStockObject( BLACK_BRUSH ) ) );
		EndPaint( hwnd, &ps );
		return 0;
	}
	default:
		return DefWindowProcW( hwnd, msg, wp, lp );
	}
}

static bool EnsureWebView2LoaderLoaded( const std::wstring &modDir )
{
	if ( s_pfnCreateWebView2Env )
		return true;

	std::vector<std::wstring> candidates;
	if ( !modDir.empty() )
	{
		candidates.push_back( modDir + L"\\bin\\WebView2Loader.dll" );
		candidates.push_back( modDir + L"\\..\\bin\\WebView2Loader.dll" );
	}
	candidates.push_back( L"WebView2Loader.dll" );

	for ( size_t i = 0; i < candidates.size(); ++i )
	{
		HMODULE h = LoadLibraryW( candidates[i].c_str() );
		if ( h )
		{
			FnCreateCoreWebView2EnvironmentWithOptions fn =
				reinterpret_cast<FnCreateCoreWebView2EnvironmentWithOptions>(
					GetProcAddress( h, "CreateCoreWebView2EnvironmentWithOptions" ) );
			if ( fn )
			{
				s_hWebView2Loader = h;
				s_pfnCreateWebView2Env = fn;
				return true;
			}
			FreeLibrary( h );
		}
	}

	Warning( "[gh_cef_ui] WebView2Loader.dll not found in ghostingmod/bin/ or bin/.\n" );
	return false;
}

// ---------------------------------------------------------------------------
// UTF-8 / Wide & JSON helpers (VS2013 compatible)
// ---------------------------------------------------------------------------
static std::wstring Utf8ToWide( const std::string &utf8 )
{
	if ( utf8.empty() ) return std::wstring();
	int needed = MultiByteToWideChar( CP_UTF8, 0, utf8.c_str(), static_cast<int>( utf8.size() ), NULL, 0 );
	if ( needed <= 0 ) return std::wstring();
	std::wstring out( static_cast<size_t>( needed ), L'\0' );
	MultiByteToWideChar( CP_UTF8, 0, utf8.c_str(), static_cast<int>( utf8.size() ), &out[0], needed );
	return out;
}

static std::string WideToUtf8( const std::wstring &wide )
{
	if ( wide.empty() ) return std::string();
	int needed = WideCharToMultiByte( CP_UTF8, 0, wide.c_str(), static_cast<int>( wide.size() ), NULL, 0, NULL, NULL );
	if ( needed <= 0 ) return std::string();
	std::string out( static_cast<size_t>( needed ), '\0' );
	WideCharToMultiByte( CP_UTF8, 0, wide.c_str(), static_cast<int>( wide.size() ), &out[0], needed, NULL, NULL );
	return out;
}

static std::string JsonEscape( const std::string &input )
{
	std::string out;
	out.reserve( input.size() + 8 );
	for ( size_t i = 0; i < input.size(); ++i )
	{
		unsigned char c = static_cast<unsigned char>( input[i] );
		switch ( c )
		{
			case '\"': out += "\\\""; break;
			case '\\': out += "\\\\"; break;
			case '\b': out += "\\b"; break;
			case '\f': out += "\\f"; break;
			case '\n': out += "\\n"; break;
			case '\r': out += "\\r"; break;
			case '\t': out += "\\t"; break;
			default:
				if ( c < 0x20 )
				{
					char buf[8];
					_snprintf( buf, sizeof( buf ), "\\u%04x", c );
					out += buf;
				}
				else
				{
					out.push_back( static_cast<char>( c ) );
				}
				break;
		}
	}
	return out;
}

static std::string JsonQuote( const std::string &s )
{
	return "\"" + JsonEscape( s ) + "\"";
}

static bool JsonExtractString( const std::string &jsonText, const std::string &key, std::string &out )
{
	const std::string needle = "\"" + key + "\"";
	size_t pos = jsonText.find( needle );
	if ( pos == std::string::npos ) return false;
	pos += needle.size();
	while ( pos < jsonText.size() && ( jsonText[pos] == ' ' || jsonText[pos] == '\t' || jsonText[pos] == '\r' || jsonText[pos] == '\n' ) ) ++pos;
	if ( pos >= jsonText.size() || jsonText[pos] != ':' ) return false;
	++pos;
	while ( pos < jsonText.size() && ( jsonText[pos] == ' ' || jsonText[pos] == '\t' || jsonText[pos] == '\r' || jsonText[pos] == '\n' ) ) ++pos;
	if ( pos >= jsonText.size() || jsonText[pos] != '\"' ) return false;
	++pos;

	std::string res;
	while ( pos < jsonText.size() )
	{
		char c = jsonText[pos++];
		if ( c == '\"' )
		{
			out = res;
			return true;
		}
		if ( c == '\\' && pos < jsonText.size() )
		{
			char esc = jsonText[pos++];
			switch ( esc )
			{
				case '\"': res.push_back( '\"' ); break;
				case '\\': res.push_back( '\\' ); break;
				case '/':  res.push_back( '/' ); break;
				case 'b':  res.push_back( '\b' ); break;
				case 'f':  res.push_back( '\f' ); break;
				case 'n':  res.push_back( '\n' ); break;
				case 'r':  res.push_back( '\r' ); break;
				case 't':  res.push_back( '\t' ); break;
				default:   res.push_back( esc ); break;
			}
		}
		else
		{
			res.push_back( c );
		}
	}
	return false;
}

static bool JsonExtractInt( const std::string &jsonText, const std::string &key, int &out )
{
	const std::string needle = "\"" + key + "\"";
	size_t pos = jsonText.find( needle );
	if ( pos == std::string::npos ) return false;
	pos += needle.size();
	while ( pos < jsonText.size() && ( jsonText[pos] == ' ' || jsonText[pos] == '\t' ) ) ++pos;
	if ( pos >= jsonText.size() || jsonText[pos] != ':' ) return false;
	++pos;
	while ( pos < jsonText.size() && ( jsonText[pos] == ' ' || jsonText[pos] == '\t' ) ) ++pos;
	if ( pos >= jsonText.size() ) return false;
	char *endPtr = NULL;
	long v = strtol( jsonText.c_str() + pos, &endPtr, 10 );
	if ( endPtr == jsonText.c_str() + pos ) return false;
	out = static_cast<int>( v );
	return true;
}

static bool JsonExtractBool( const std::string &jsonText, const std::string &key, bool &out )
{
	const std::string needle = "\"" + key + "\"";
	size_t pos = jsonText.find( needle );
	if ( pos == std::string::npos ) return false;
	pos += needle.size();
	while ( pos < jsonText.size() && ( jsonText[pos] == ' ' || jsonText[pos] == '\t' ) ) ++pos;
	if ( pos >= jsonText.size() || jsonText[pos] != ':' ) return false;
	++pos;
	while ( pos < jsonText.size() && ( jsonText[pos] == ' ' || jsonText[pos] == '\t' ) ) ++pos;
	if ( jsonText.compare( pos, 4, "true" ) == 0 ) { out = true; return true; }
	if ( jsonText.compare( pos, 5, "false" ) == 0 ) { out = false; return true; }
	return false;
}

// ---------------------------------------------------------------------------
// Game window lookup & chapter/save data
// ---------------------------------------------------------------------------
struct EnumWndCtx {
	DWORD pid;
	HWND valveWnd;
	HWND fallbackWnd;
};

static BOOL CALLBACK EnumGameWndProc( HWND hwnd, LPARAM lParam )
{
	EnumWndCtx *ctx = reinterpret_cast<EnumWndCtx *>( lParam );
	DWORD pid = 0;
	GetWindowThreadProcessId( hwnd, &pid );
	if ( pid != ctx->pid ) return TRUE;
	if ( GetWindow( hwnd, GW_OWNER ) != NULL ) return TRUE;

	wchar_t cls[128] = { 0 };
	GetClassNameW( hwnd, cls, 127 );
	if ( _wcsicmp( cls, L"Valve001" ) == 0 )
	{
		ctx->valveWnd = hwnd;
		return FALSE;
	}
	if ( IsWindowVisible( hwnd ) && !ctx->fallbackWnd )
	{
		RECT rc = { 0 };
		GetClientRect( hwnd, &rc );
		if ( ( rc.right - rc.left ) >= 320 && ( rc.bottom - rc.top ) >= 200 )
			ctx->fallbackWnd = hwnd;
	}
	return TRUE;
}

static HWND FindGameWindow()
{
	EnumWndCtx ctx = { GetCurrentProcessId(), NULL, NULL };
	EnumWindows( EnumGameWndProc, reinterpret_cast<LPARAM>( &ctx ) );
	return ctx.valveWnd ? ctx.valveWnd : ctx.fallbackWnd;
}

struct ChapterDef {
	int number;
	const char *map;
	const char *titleEn;
	const char *titleRu;
};

static const ChapterDef kHl2Chapters[] = {
	{ 1,  "d1_trainstation_01", "Point Insertion",            "\xD0\xA2\xD0\xBE\xD1\x87\xD0\xBA\xD0\xB0 \xD0\xB2\xD0\xBD\xD0\xB5\xD0\xB4\xD1\x80\xD0\xB5\xD0\xBD\xD0\xB8\xD1\x8F" },
	{ 2,  "d1_trainstation_05", "A Red Letter Day",           "\xD0\x92\xD0\xB5\xD0\xBB\xD0\xB8\xD0\xBA\xD0\xB8\xD0\xB9 \xD0\xB4\xD0\xB5\xD0\xBD\xD1\x8C" },
	{ 3,  "d1_canals_01",       "Route Kanal",                "\xD0\xA7\xD0\xB5\xD1\x80\xD0\xB5\xD0\xB7 \xD0\xBA\xD0\xB0\xD0\xBD\xD0\xB0\xD0\xBB\xD1\x8B" },
	{ 4,  "d1_canals_06",       "Water Hazard",               "\xD0\x92\xD0\xBE\xD0\xB4\xD0\xBD\xD0\xB0\xD1\x8F \xD0\xBF\xD1\x80\xD0\xB5\xD0\xB3\xD1\x80\xD0\xB0\xD0\xB4\xD0\xB0" },
	{ 5,  "d1_eli_01",          "Black Mesa East",            "\xD0\x92\xD0\xBE\xD1\x81\xD1\x82\xD0\xBE\xD1\x87\xD0\xBD\xD0\xB0\xD1\x8F \xD0\xA7\xD1\x91\xD1\x80\xD0\xBD\xD0\xB0\xD1\x8F \xD0\x9C\xD0\xB5\xD0\xB7\xD0\xB0" },
	{ 6,  "d1_town_01",         "We Don't Go to Ravenholm...", "\xD0\x9C\xD1\x8B \xD0\xBD\xD0\xB5 \xD1\x85\xD0\xBE\xD0\xB4\xD0\xB8\xD0\xBC \xD0\xB2 \xD0\xA0\xD1\x8D\xD0\xB9\xD0\xB2\xD0\xB5\xD0\xBD\xD1\x85\xD0\xBE\xD0\xBB\xD0\xBC..." },
	{ 7,  "d2_coast_01",        "Highway 17",                 "\xD0\xA8\xD0\xBE\xD1\x81\xD1\x81\xD0\xB5 17" },
	{ 8,  "d2_coast_09",        "Sandtraps",                  "\xD0\x9F\xD0\xB5\xD1\x81\xD1\x87\xD0\xB0\xD0\xBD\xD1\x8B\xD0\xB5 \xD0\xBB\xD0\xBE\xD0\xB2\xD1\x83\xD1\x88\xD0\xBA\xD0\xB8" },
	{ 9,  "d2_prison_01",       "Nova Prospekt",              "\xD0\x9D\xD0\xBE\xD0\xB2\xD0\xB0 \xD0\x9F\xD1\x80\xD0\xBE\xD1\x81\xD0\xBF\xD0\xB5\xD0\xBA\xD1\x82" },
	{ 10, "d2_prison_06",       "Entanglement",               "\xD0\x97\xD0\xB0\xD0\xBF\xD1\x83\xD1\x82\xD0\xB0\xD0\xBD\xD0\xBD\xD0\xBE\xD1\x81\xD1\x82\xD1\x8C" },
	{ 11, "d3_c17_01",          "Anticitizen One",            "\xD0\x9D\xD0\xB0\xD1\x80\xD1\x83\xD1\x88\xD0\xB8\xD1\x82\xD0\xB5\xD0\xBB\xD1\x8C \xD0\xBD\xD0\xBE\xD0\xBC\xD0\xB5\xD1\x80 \xD0\xBE\xD0\xB4\xD0\xB8\xD0\xBD" },
	{ 12, "d3_c17_09",          "Follow Freeman!",            "\xD0\x97\xD0\xB0 \xD0\xA4\xD1\x80\xD0\xB8\xD0\xBC\xD0\xB5\xD0\xBD\xD0\xBE\xD0\xBC!" },
	{ 13, "d3_citadel_01",      "Our Benefactors",            "\xD0\x9D\xD0\xB0\xD1\x88\xD0\xB8 \xD0\xBF\xD0\xBE\xD0\xBA\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB8\xD1\x82\xD0\xB5\xD0\xBB\xD0\xB8" },
	{ 14, "d3_breen_01",        "Dark Energy",                "\xD0\xA2\xD1\x91\xD0\xBC\xD0\xBD\xD0\xB0\xD1\x8F \xD1\x8D\xD0\xBD\xD0\xB5\xD1\x80\xD0\xB3\xD0\xB8\xD1\x8F" },
};

static bool IsSafeSaveName( const std::string &name )
{
	if ( name.empty() || name.size() > 128 ) return false;
	for ( size_t i = 0; i < name.size(); ++i )
	{
		char c = name[i];
		if ( c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '\"' || c == '<' || c == '>' || c == '|' )
			return false;
	}
	return name.find( ".." ) == std::string::npos;
}

static std::string Base64Encode( const unsigned char *data, size_t len )
{
	static const char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	out.reserve( ( ( len + 2 ) / 3 ) * 4 );
	for ( size_t i = 0; i < len; i += 3 )
	{
		unsigned int v = static_cast<unsigned int>( data[i] ) << 16;
		if ( i + 1 < len ) v |= static_cast<unsigned int>( data[i + 1] ) << 8;
		if ( i + 2 < len ) v |= static_cast<unsigned int>( data[i + 2] );
		out.push_back( kTbl[( v >> 18 ) & 0x3F] );
		out.push_back( kTbl[( v >> 12 ) & 0x3F] );
		out.push_back( ( i + 1 < len ) ? kTbl[( v >> 6 ) & 0x3F] : '=' );
		out.push_back( ( i + 2 < len ) ? kTbl[v & 0x3F] : '=' );
	}
	return out;
}

// Converts Source's uncompressed 24/32-bit save .tga thumbnail into a data:image/bmp;base64 URI
static std::string LoadSaveTgaAsDataUri( const std::wstring &tgaPath )
{
	std::ifstream in( tgaPath.c_str(), std::ios::binary );
	if ( !in.is_open() ) return std::string();
	std::vector<unsigned char> raw( ( std::istreambuf_iterator<char>( in ) ), std::istreambuf_iterator<char>() );
	if ( raw.size() < 18 ) return std::string();
	const unsigned char idLen = raw[0];
	const unsigned char imgType = raw[2];
	if ( imgType != 2 ) return std::string(); // uncompressed true-color only
	const int w = raw[12] | ( raw[13] << 8 );
	const int h = raw[14] | ( raw[15] << 8 );
	const int bpp = raw[16];
	const unsigned char desc = raw[17];
	if ( w <= 0 || h <= 0 || w > 512 || h > 512 || ( bpp != 24 && bpp != 32 ) ) return std::string();
	const size_t bytesPerPx = static_cast<size_t>( bpp / 8 );
	const size_t srcOff = 18 + idLen;
	if ( raw.size() < srcOff + static_cast<size_t>( w ) * static_cast<size_t>( h ) * bytesPerPx ) return std::string();

	const size_t dstRowBytes = ( ( static_cast<size_t>( w ) * 3 + 3 ) & ~static_cast<size_t>( 3 ) );
	const size_t pixSize = dstRowBytes * static_cast<size_t>( h );
	const size_t fileSize = 54 + pixSize;
	std::vector<unsigned char> bmp( fileSize, 0 );
	// BITMAPFILEHEADER (14 bytes)
	bmp[0] = 'B'; bmp[1] = 'M';
	bmp[2] = static_cast<unsigned char>( fileSize & 0xFF );
	bmp[3] = static_cast<unsigned char>( ( fileSize >> 8 ) & 0xFF );
	bmp[4] = static_cast<unsigned char>( ( fileSize >> 16 ) & 0xFF );
	bmp[5] = static_cast<unsigned char>( ( fileSize >> 24 ) & 0xFF );
	bmp[10] = 54;
	// BITMAPINFOHEADER (40 bytes)
	bmp[14] = 40;
	bmp[18] = static_cast<unsigned char>( w & 0xFF );
	bmp[19] = static_cast<unsigned char>( ( w >> 8 ) & 0xFF );
	bmp[22] = static_cast<unsigned char>( h & 0xFF );
	bmp[23] = static_cast<unsigned char>( ( h >> 8 ) & 0xFF );
	bmp[26] = 1;  // planes
	bmp[28] = 24; // 24-bit BGR
	bmp[34] = static_cast<unsigned char>( pixSize & 0xFF );
	bmp[35] = static_cast<unsigned char>( ( pixSize >> 8 ) & 0xFF );
	bmp[36] = static_cast<unsigned char>( ( pixSize >> 16 ) & 0xFF );
	bmp[37] = static_cast<unsigned char>( ( pixSize >> 24 ) & 0xFF );

	const bool topDown = ( desc & 0x20 ) != 0;
	for ( int y = 0; y < h; ++y )
	{
		// BMP rows are bottom-up
		const int srcY = topDown ? ( h - 1 - y ) : y;
		const unsigned char *srcRow = &raw[srcOff + static_cast<size_t>( srcY ) * static_cast<size_t>( w ) * bytesPerPx];
		unsigned char *dstRow = &bmp[54 + static_cast<size_t>( y ) * dstRowBytes];
		for ( int x = 0; x < w; ++x )
		{
			dstRow[x * 3 + 0] = srcRow[x * bytesPerPx + 0];
			dstRow[x * 3 + 1] = srcRow[x * bytesPerPx + 1];
			dstRow[x * 3 + 2] = srcRow[x * bytesPerPx + 2];
		}
	}
	return "data:image/bmp;base64," + Base64Encode( &bmp[0], bmp.size() );
}

static std::string ReadSmallTextFile( const std::wstring &path )
{
	std::ifstream in( path.c_str(), std::ios::binary );
	if ( !in.is_open() ) return std::string();
	std::string content( ( std::istreambuf_iterator<char>( in ) ), std::istreambuf_iterator<char>() );
	while ( !content.empty() && ( content[content.size() - 1] == '\r' || content[content.size() - 1] == '\n' || content[content.size() - 1] == ' ' ) )
		content.erase( content.size() - 1 );
	return content;
}

// ---------------------------------------------------------------------------
// Minimal COM handlers for WebView2 (no ATL/WRL required, VS2013 safe)
// ---------------------------------------------------------------------------
class EnvCompletedHandler : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
	typedef std::function<HRESULT( HRESULT, ICoreWebView2Environment * )> Fn;
	explicit EnvCompletedHandler( Fn fn ) : m_ref( 1 ), m_fn( fn ) {}
	HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void **ppv ) {
		if ( !ppv ) return E_POINTER;
		if ( riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler ) {
			*ppv = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *>( this );
			AddRef();
			return S_OK;
		}
		*ppv = NULL;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() { return static_cast<ULONG>( InterlockedIncrement( &m_ref ) ); }
	ULONG STDMETHODCALLTYPE Release() {
		ULONG r = static_cast<ULONG>( InterlockedDecrement( &m_ref ) );
		if ( r == 0 ) delete this;
		return r;
	}
	HRESULT STDMETHODCALLTYPE Invoke( HRESULT result, ICoreWebView2Environment *env ) { return m_fn( result, env ); }
private:
	volatile LONG m_ref;
	Fn m_fn;
};

class ControllerCompletedHandler : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
	typedef std::function<HRESULT( HRESULT, ICoreWebView2Controller * )> Fn;
	explicit ControllerCompletedHandler( Fn fn ) : m_ref( 1 ), m_fn( fn ) {}
	HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void **ppv ) {
		if ( !ppv ) return E_POINTER;
		if ( riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler ) {
			*ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *>( this );
			AddRef();
			return S_OK;
		}
		*ppv = NULL;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() { return static_cast<ULONG>( InterlockedIncrement( &m_ref ) ); }
	ULONG STDMETHODCALLTYPE Release() {
		ULONG r = static_cast<ULONG>( InterlockedDecrement( &m_ref ) );
		if ( r == 0 ) delete this;
		return r;
	}
	HRESULT STDMETHODCALLTYPE Invoke( HRESULT result, ICoreWebView2Controller *ctrl ) { return m_fn( result, ctrl ); }
private:
	volatile LONG m_ref;
	Fn m_fn;
};

class WebMessageHandler : public ICoreWebView2WebMessageReceivedEventHandler {
public:
	typedef std::function<HRESULT( ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs * )> Fn;
	explicit WebMessageHandler( Fn fn ) : m_ref( 1 ), m_fn( fn ) {}
	HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void **ppv ) {
		if ( !ppv ) return E_POINTER;
		if ( riid == IID_IUnknown || riid == IID_ICoreWebView2WebMessageReceivedEventHandler ) {
			*ppv = static_cast<ICoreWebView2WebMessageReceivedEventHandler *>( this );
			AddRef();
			return S_OK;
		}
		*ppv = NULL;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() { return static_cast<ULONG>( InterlockedIncrement( &m_ref ) ); }
	ULONG STDMETHODCALLTYPE Release() {
		ULONG r = static_cast<ULONG>( InterlockedDecrement( &m_ref ) );
		if ( r == 0 ) delete this;
		return r;
	}
	HRESULT STDMETHODCALLTYPE Invoke( ICoreWebView2 *sender, ICoreWebView2WebMessageReceivedEventArgs *args ) {
		return m_fn( sender, args );
	}
private:
	volatile LONG m_ref;
	Fn m_fn;
};

class AcceleratorHandler : public ICoreWebView2AcceleratorKeyPressedEventHandler {
public:
	typedef std::function<HRESULT( ICoreWebView2Controller *, ICoreWebView2AcceleratorKeyPressedEventArgs * )> Fn;
	explicit AcceleratorHandler( Fn fn ) : m_ref( 1 ), m_fn( fn ) {}
	HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void **ppv ) {
		if ( !ppv ) return E_POINTER;
		if ( riid == IID_IUnknown || riid == IID_ICoreWebView2AcceleratorKeyPressedEventHandler ) {
			*ppv = static_cast<ICoreWebView2AcceleratorKeyPressedEventHandler *>( this );
			AddRef();
			return S_OK;
		}
		*ppv = NULL;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() { return static_cast<ULONG>( InterlockedIncrement( &m_ref ) ); }
	ULONG STDMETHODCALLTYPE Release() {
		ULONG r = static_cast<ULONG>( InterlockedDecrement( &m_ref ) );
		if ( r == 0 ) delete this;
		return r;
	}
	HRESULT STDMETHODCALLTYPE Invoke( ICoreWebView2Controller *sender, ICoreWebView2AcceleratorKeyPressedEventArgs *args ) {
		return m_fn( sender, args );
	}
private:
	volatile LONG m_ref;
	Fn m_fn;
};

class SlimEnvOptions : public ICoreWebView2EnvironmentOptions {
public:
	explicit SlimEnvOptions( const std::wstring &args ) : m_ref( 1 ), m_args( args ) {}
	HRESULT STDMETHODCALLTYPE QueryInterface( REFIID riid, void **ppv ) {
		if ( !ppv ) return E_POINTER;
		if ( riid == IID_IUnknown || riid == IID_ICoreWebView2EnvironmentOptions ) {
			*ppv = static_cast<ICoreWebView2EnvironmentOptions *>( this );
			AddRef();
			return S_OK;
		}
		*ppv = NULL;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() { return static_cast<ULONG>( InterlockedIncrement( &m_ref ) ); }
	ULONG STDMETHODCALLTYPE Release() {
		ULONG r = static_cast<ULONG>( InterlockedDecrement( &m_ref ) );
		if ( r == 0 ) delete this;
		return r;
	}
	HRESULT STDMETHODCALLTYPE get_AdditionalBrowserArguments( LPWSTR *value ) {
		if ( !value ) return E_POINTER;
		const size_t bytes = ( m_args.size() + 1 ) * sizeof( wchar_t );
		*value = static_cast<LPWSTR>( CoTaskMemAlloc( bytes ) );
		if ( !*value ) return E_OUTOFMEMORY;
		memcpy( *value, m_args.c_str(), bytes );
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE put_AdditionalBrowserArguments( LPCWSTR value ) {
		m_args = value ? value : L"";
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE get_Language( LPWSTR *value ) {
		if ( !value ) return E_POINTER;
		*value = NULL;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE put_Language( LPCWSTR ) { return S_OK; }
	HRESULT STDMETHODCALLTYPE get_TargetCompatibleBrowserVersion( LPWSTR *value ) {
		if ( !value ) return E_POINTER;
		static const wchar_t kTargetVer[] = L"131.0.2903.40";
		*value = static_cast<LPWSTR>( CoTaskMemAlloc( sizeof( kTargetVer ) ) );
		if ( !*value ) return E_OUTOFMEMORY;
		memcpy( *value, kTargetVer, sizeof( kTargetVer ) );
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE put_TargetCompatibleBrowserVersion( LPCWSTR ) { return S_OK; }
	HRESULT STDMETHODCALLTYPE get_AllowSingleSignOnUsingOSPrimaryAccount( BOOL *allow ) {
		if ( !allow ) return E_POINTER;
		*allow = FALSE;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE put_AllowSingleSignOnUsingOSPrimaryAccount( BOOL ) { return S_OK; }
private:
	volatile LONG m_ref;
	std::wstring m_args;
};

static const wchar_t kBootstrapJs[] =
	L"(function(){"
	L"if(window.bttrui)return;"
	L"var nextId=1,pending={},listeners=[],lastState=null;"
	L"function postRaw(o){if(window.chrome&&window.chrome.webview)window.chrome.webview.postMessage(JSON.stringify(o));}"
	L"function req(type,payload){return new Promise(function(resolve){var id=nextId++;pending[id]=resolve;var m=payload||{};m.id=id;m.type=type;postRaw(m);});}"
	L"if(window.chrome&&window.chrome.webview){window.chrome.webview.addEventListener('message',function(ev){"
	L"var msg=ev.data;if(!msg||typeof msg!=='object')return;"
	L"if(msg.type==='state'&&msg.data){lastState=msg.data;for(var i=0;i<listeners.length;i++){try{listeners[i](lastState);}catch(e){}}return;}"
	L"if(msg.id&&pending[msg.id]){var r=pending[msg.id];delete pending[msg.id];r(msg.data);}"
	L"});}"
	L"window.bttrui={"
	L"cmd:function(c){postRaw({type:'cmd',value:String(c||'')});},"
	L"menuCmd:function(c){postRaw({type:'menuCmd',value:String(c||'')});},"
	L"openNative:function(c){postRaw({type:'openNative',value:String(c||'')});},"
	L"openMyDemos:function(){postRaw({type:'openMyDemos'});},"
	L"getServers:function(){return req('getServers');},"
	L"refreshServers:function(){postRaw({type:'refreshServers'});},"
	L"addServer:function(a){return req('addServer',{value:String(a||'')});},"
	L"removeServer:function(a){return req('removeServer',{value:String(a||'')});},"
	L"connectServer:function(a){return req('connectServer',{value:String(a||'')});},"
	L"disconnectServer:function(){postRaw({type:'disconnectServer'});},"
	L"startRace:function(){postRaw({type:'startRace'});},"
	L"setCvar:function(n,v){postRaw({type:'setCvar',name:String(n||''),value:String(v==null?'':v)});},"
	L"reload:function(){postRaw({type:'reload'});},"
	L"setEnabled:function(e){postRaw({type:'setEnabled',enabled:!!e});},"
	L"getState:function(){return req('getState');},"
	L"getSaves:function(){return req('getSaves');},"
	L"deleteSave:function(n){return req('deleteSave',{value:String(n||'')});},"
	L"getChapters:function(){return req('getChapters');},"
	L"getCvars:function(names){var l=Array.isArray(names)?names.join(','):String(names||'');return req('getCvars',{value:l});},"
	L"onState:function(cb){listeners.push(cb);if(lastState){try{cb(lastState);}catch(e){}}return function(){var idx=listeners.indexOf(cb);if(idx>=0)listeners.splice(idx,1);};}"
	L"};})();";

// ---------------------------------------------------------------------------
// Empty VGUI override panel registered with IGameUI::SetMainMenuOverride()
// This natively suppresses Valve's stock GameMenu & title so ONLY the 3D
// background map renders behind our transparent WebView2 overlay.
// ---------------------------------------------------------------------------
class CGhCefMainMenuPanel : public vgui::Panel {
	DECLARE_CLASS_SIMPLE( CGhCefMainMenuPanel, vgui::Panel );
public:
	explicit CGhCefMainMenuPanel( vgui::VPANEL parent ) : BaseClass( NULL, "GhCefMainMenuPanel" )
	{
		SetParent( parent );
		SetPaintBackgroundEnabled( false );
		SetPaintBorderEnabled( false );
		SetMouseInputEnabled( false );
		SetKeyBoardInputEnabled( false );
		SetCursor( vgui::dc_blank );
		SetBounds( 0, 0, 1, 1 );
		SetVisible( true );
	}
};

// ---------------------------------------------------------------------------
// Transparent DWM-composited owned popup WebView2 controller
// ---------------------------------------------------------------------------
static const wchar_t kCefHostClass[] = L"GhCefUI_TransparentHost";
static bool s_bHostClassReg = false;

static LRESULT CALLBACK CefHostWndProc( HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam )
{
	if ( msg == WM_ERASEBKGND )
		return 1;
	if ( ( GetWindowLongPtrW( hwnd, GWL_EXSTYLE ) & WS_EX_TRANSPARENT ) != 0 )
	{
		if ( msg == WM_NCHITTEST )
			return HTTRANSPARENT;
		if ( msg == WM_MOUSEACTIVATE )
			return MA_NOACTIVATE;
	}
	return DefWindowProcW( hwnd, msg, wParam, lParam );
}

enum CefOverlayMode {
	CEF_MODE_HIDDEN = 0,
	CEF_MODE_MENU,
	CEF_MODE_HUD
};

class CGhCefUiRuntime {
public:
	CGhCefUiRuntime()
		: m_pGameUI( NULL )
		, m_gameHwnd( NULL )
		, m_hostHwnd( NULL )
		, m_blurHwnd( NULL )
		, m_bHasBlurRegion( false )
		, m_env( NULL )
		, m_controller( NULL )
		, m_webview( NULL )
		, m_mode( CEF_MODE_HIDDEN )
		, m_bOverrideInstalled( false )
		, m_bInitializing( false )
		, m_bInitFailed( false )
		, m_bReady( false )
		, m_bNativeBypass( false )
		, m_flBypassStart( 0.0 )
		, m_bPrevF9( false )
		, m_bStateDirty( true )
		, m_dwLastPush( 0 )
	{
		memset( &m_lastScreenRect, 0, sizeof( m_lastScreenRect ) );
	}

	bool IsActive() { return m_bOverrideInstalled && m_hOverridePanel.Get() != NULL; }

	void Reload()
	{
		if ( m_bReady && m_webview )
			m_webview->Reload();
	}

	void OpenDevTools()
	{
		if ( m_bReady && m_webview )
			m_webview->OpenDevToolsWindow();
	}

	void Sync( IGameUI *pGameUI, vgui::VPANEL basePanel, bool bGameUIVisible )
	{
		m_pGameUI = pGameUI;

		if ( pGameUI && basePanel )
		{
			if ( !m_hOverridePanel.Get() )
				m_hOverridePanel = new CGhCefMainMenuPanel( basePanel );

			if ( !m_bOverrideInstalled && m_hOverridePanel.Get() )
			{
				pGameUI->SetMainMenuOverride( m_hOverridePanel->GetVPanel() );
				m_bOverrideInstalled = true;
			}
		}

		HWND gameHwnd = FindGameWindow();
		if ( !gameHwnd )
			return;
		m_gameHwnd = gameHwnd;

		// Always suppress stock VGUI CGameMenu every frame so it never flashes
		SuppressStockGameMenu( basePanel );

		if ( !m_bReady && !m_bInitializing && !m_bInitFailed )
		{
			StartWebViewInit( gameHwnd );
		}

		if ( !m_bReady )
			return;

		// Clear native bypass once GameUI hides OR once the opened VGUI dialog closes!
		if ( !bGameUIVisible )
		{
			m_bNativeBypass = false;
		}
		else if ( m_bNativeBypass && ( Plat_FloatTime() - m_flBypassStart ) > 0.35 )
		{
			if ( !HasVisibleNativeDialog( basePanel ) )
				m_bNativeBypass = false;
		}

		const bool bConsole = engine && engine->Con_IsVisible();
		const bool bLoading = engine && engine->IsDrawingLoadingImage();
		const bool bMinimized = IsIconic( gameHwnd ) != FALSE;
		const bool bPlayable = engine && engine->IsInGame() && !engine->IsLevelMainMenuBackground();

		// Do NOT gate on bAppFocused: owned WS_POPUP stays naturally pinned above
		// gameHwnd in Z-order and behind other foreground apps without vanishing!
		CefOverlayMode desiredMode = CEF_MODE_HIDDEN;
		if ( !bLoading && !bMinimized )
		{
			if ( bGameUIVisible && !m_bNativeBypass && !bConsole )
			{
				desiredMode = CEF_MODE_MENU;
			}
			else if ( !bGameUIVisible && !bConsole && bPlayable && gh_cef_hud.GetBool() )
			{
				desiredMode = CEF_MODE_HUD;
			}
		}

		if ( desiredMode != m_mode )
			SetOverlayMode( desiredMode );

		if ( m_mode != CEF_MODE_HIDDEN )
		{
			SyncPopupBounds();
			if ( m_mode == CEF_MODE_MENU && vgui::surface() )
			{
				// dc_blank tells vguimatsurface not to overwrite the Win32 cursor (stops WebView2 cursor flicker!)
				vgui::surface()->SetCursor( vgui::dc_blank );
			}
		}

		// Push live state to JS: 30 Hz in HUD mode, ~4 Hz or on-change in Menu mode
		const DWORD now = Plat_MSTime();
		const DWORD intervalMs = ( m_mode == CEF_MODE_HUD ) ? 33 : 250;
		if ( m_bStateDirty || ( m_mode != CEF_MODE_HIDDEN && ( now - m_dwLastPush ) >= intervalMs ) )
		{
			std::string stateJson = BuildStateJson();
			if ( m_bStateDirty || stateJson != m_lastStateJson )
			{
				m_bStateDirty = false;
				m_lastStateJson = stateJson;
				m_dwLastPush = now;
				PostJson( "{\"type\":\"state\",\"data\":" + stateJson + "}" );
			}
			else
			{
				m_dwLastPush = now;
			}
		}
	}

	void PollF9WhenInactive()
	{
		HWND gameHwnd = FindGameWindow();
		if ( !gameHwnd ) return;
		HWND fg = GetForegroundWindow();
		if ( fg != gameHwnd ) return;

		typedef SHORT (WINAPI *FnGetAsyncKeyState)( int );
		static FnGetAsyncKeyState s_pfnKey = reinterpret_cast<FnGetAsyncKeyState>(
			GetProcAddress( GetModuleHandleW( L"user32.dll" ), "GetAsyncKeyState" ) );
		bool f9 = s_pfnKey ? ( ( s_pfnKey( VK_F9 ) & 0x8000 ) != 0 ) : false;
		if ( f9 && !m_bPrevF9 )
		{
			gh_cef_ui.SetValue( 1 );
		}
		m_bPrevF9 = f9;
	}

	void Deactivate( IGameUI *pGameUI, vgui::VPANEL basePanel )
	{
		const bool wasActive = ( m_mode != CEF_MODE_HIDDEN ) || m_bOverrideInstalled;
		SetOverlayMode( CEF_MODE_HIDDEN );
		m_bNativeBypass = false;
		if ( m_bOverrideInstalled )
		{
			if ( pGameUI )
				pGameUI->SetMainMenuOverride( NULL );
			m_bOverrideInstalled = false;
		}
		if ( m_hOverridePanel.Get() )
		{
			m_hOverridePanel->SetVisible( false );
			m_hOverridePanel->MarkForDeletion();
			m_hOverridePanel = NULL;
		}
		if ( wasActive )
		{
			// Restore stock CGameMenu visibility if switching cleanly back to VGUI
			if ( basePanel && vgui::ipanel() )
			{
				const int count = vgui::ipanel()->GetChildCount( basePanel );
				for ( int i = 0; i < count; ++i )
				{
					vgui::VPANEL ch = vgui::ipanel()->GetChild( basePanel, i );
					if ( !ch ) continue;
					const char *cls = vgui::ipanel()->GetClassName( ch );
					const char *name = vgui::ipanel()->GetName( ch );
					if ( ( cls && Q_strcmp( cls, "CGameMenu" ) == 0 ) ||
					     ( name && Q_strcmp( name, "GameMenu" ) == 0 ) )
					{
						vgui::ipanel()->SetVisible( ch, true );
					}
				}
			}
			ReturnFocusToGame();
		}
		PollF9WhenInactive();
	}

	void Shutdown( IGameUI *pGameUI )
	{
		Deactivate( pGameUI, 0 );
		if ( m_hOverridePanel.Get() )
		{
			m_hOverridePanel->MarkForDeletion();
			m_hOverridePanel = NULL;
		}

		m_bReady = false;
		m_bInitializing = false;

		if ( m_controller ) { m_controller->Close(); m_controller->Release(); m_controller = NULL; }
		if ( m_webview ) { m_webview->Release(); m_webview = NULL; }
		if ( m_env ) { m_env->Release(); m_env = NULL; }
		if ( m_blurHwnd ) { DestroyWindow( m_blurHwnd ); m_blurHwnd = NULL; }
		if ( m_hostHwnd ) { DestroyWindow( m_hostHwnd ); m_hostHwnd = NULL; }
	}

private:
	void ResolveDirs()
	{
		if ( !m_modDir.empty() ) return;
		const char *gdir = engine ? engine->GetGameDirectory() : "";
		m_modDir = Utf8ToWide( gdir ? gdir : "" );
		m_ghVersion = ReadSmallTextFile( m_modDir + L"\\ghversion" );
		if ( m_ghVersion.empty() ) m_ghVersion = "renewed";

		// Prefer built-in ghostingmod/ui/bttrui, fallback to addons/bttrui/ui
		std::wstring primaryUi = m_modDir + L"\\ui\\bttrui";
		if ( GetFileAttributesW( ( primaryUi + L"\\index.html" ).c_str() ) != INVALID_FILE_ATTRIBUTES )
			m_uiDir = primaryUi;
		else
			m_uiDir = m_modDir + L"\\addons\\bttrui\\ui";

		m_cacheDir = m_modDir + L"\\ui\\bttrui_cache";
		CreateDirectoryW( ( m_modDir + L"\\ui" ).c_str(), NULL );
		CreateDirectoryW( m_cacheDir.c_str(), NULL );
	}

	bool CreateTransparentHostWindow( HWND gameHwnd )
	{
		HINSTANCE hInst = GetModuleHandleW( NULL );
		if ( !s_bHostClassReg )
		{
			WNDCLASSEXW wc = { 0 };
			wc.cbSize = sizeof( wc );
			wc.lpfnWndProc = CefHostWndProc;
			wc.hInstance = hInst;
			wc.lpszClassName = kCefHostClass;
			wc.hCursor = LoadCursorW( NULL, MAKEINTRESOURCEW( 32512 ) );
			if ( RegisterClassExW( &wc ) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS )
				s_bHostClassReg = true;
		}

		RECT rc = { 0 };
		GetClientRect( gameHwnd, &rc );
		POINT pt = { 0, 0 };
		ClientToScreen( gameHwnd, &pt );
		int w = ( rc.right - rc.left ) > 0 ? ( rc.right - rc.left ) : 1280;
		int h = ( rc.bottom - rc.top ) > 0 ? ( rc.bottom - rc.top ) : 720;

		// Owned borderless WS_POPUP with DWM transparent frame composites with true
		// per-pixel alpha directly over the DX9 3D background map!
		m_hostHwnd = CreateWindowExW(
			WS_EX_TOOLWINDOW,
			kCefHostClass,
			L"GhCefUI_Overlay",
			WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
			pt.x, pt.y, w, h,
			gameHwnd,
			NULL,
			hInst,
			NULL );

		if ( !m_hostHwnd )
			return false;

		EnsureDwmLoaded();
		if ( s_pfnDwmExtendFrame )
		{
			DwmMargins margins = { -1, -1, -1, -1 };
			s_pfnDwmExtendFrame( m_hostHwnd, &margins );
		}

		ShowWindow( m_hostHwnd, SW_HIDE );
		return true;
	}

	void StartWebViewInit( HWND gameHwnd )
	{
		ResolveDirs();
		if ( !EnsureWebView2LoaderLoaded( m_modDir ) )
		{
			m_bInitFailed = true;
			return;
		}
		if ( !CreateTransparentHostWindow( gameHwnd ) )
		{
			m_bInitFailed = true;
			return;
		}

		m_bInitializing = true;

		const std::wstring slimArgs =
			L"--disable-extensions --disable-component-update --disable-background-networking "
			L"--disable-sync --no-first-run --disable-default-apps "
			L"--disable-features=msWebOOUI,msPdfOOUI,msSmartScreenProtection,Translate";

		SlimEnvOptions *opts = new SlimEnvOptions( slimArgs );
		EnvCompletedHandler *handler = new EnvCompletedHandler(
			[this]( HRESULT res, ICoreWebView2Environment *env ) -> HRESULT {
				OnEnvCreated( res, env );
				return S_OK;
			} );

		HRESULT hr = s_pfnCreateWebView2Env( NULL, m_cacheDir.c_str(), opts, handler );
		if ( FAILED( hr ) )
			hr = s_pfnCreateWebView2Env( NULL, m_cacheDir.c_str(), NULL, handler );

		opts->Release();
		handler->Release();

		if ( FAILED( hr ) )
		{
			m_bInitializing = false;
			m_bInitFailed = true;
			Warning( "[gh_cef_ui] CreateCoreWebView2EnvironmentWithOptions failed (0x%08lX)\n", hr );
		}
	}

	void OnEnvCreated( HRESULT res, ICoreWebView2Environment *env )
	{
		if ( FAILED( res ) || !env || !m_hostHwnd )
		{
			m_bInitializing = false;
			m_bInitFailed = true;
			return;
		}
		m_env = env;
		m_env->AddRef();

		ControllerCompletedHandler *handler = new ControllerCompletedHandler(
			[this]( HRESULT hr, ICoreWebView2Controller *ctrl ) -> HRESULT {
				OnControllerCreated( hr, ctrl );
				return S_OK;
			} );
		HRESULT hr = m_env->CreateCoreWebView2Controller( m_hostHwnd, handler );
		handler->Release();
		if ( FAILED( hr ) )
		{
			m_bInitializing = false;
			m_bInitFailed = true;
		}
	}

	void OnControllerCreated( HRESULT res, ICoreWebView2Controller *ctrl )
	{
		m_bInitializing = false;
		if ( FAILED( res ) || !ctrl )
		{
			m_bInitFailed = true;
			return;
		}

		m_controller = ctrl;
		m_controller->AddRef();
		if ( FAILED( m_controller->get_CoreWebView2( &m_webview ) ) || !m_webview )
		{
			m_bInitFailed = true;
			return;
		}

		// Per-pixel alpha transparent background
		ICoreWebView2Controller2 *ctrl2 = NULL;
		if ( SUCCEEDED( m_controller->QueryInterface( IID_ICoreWebView2Controller2, reinterpret_cast<void **>( &ctrl2 ) ) ) && ctrl2 )
		{
			COREWEBVIEW2_COLOR transparent = { 0, 0, 0, 0 };
			ctrl2->put_DefaultBackgroundColor( transparent );
			ctrl2->Release();
		}

		ICoreWebView2Settings *settings = NULL;
		if ( SUCCEEDED( m_webview->get_Settings( &settings ) ) && settings )
		{
			settings->put_IsScriptEnabled( TRUE );
			settings->put_IsWebMessageEnabled( TRUE );
			settings->put_AreDefaultScriptDialogsEnabled( FALSE );
			settings->put_AreDefaultContextMenusEnabled( FALSE );
			settings->put_IsStatusBarEnabled( FALSE );
			settings->put_IsZoomControlEnabled( FALSE );
			settings->put_AreDevToolsEnabled( TRUE );
			settings->Release();
		}

		ICoreWebView2_3 *wv3 = NULL;
		if ( SUCCEEDED( m_webview->QueryInterface( IID_ICoreWebView2_3, reinterpret_cast<void **>( &wv3 ) ) ) && wv3 )
		{
			wv3->SetVirtualHostNameToFolderMapping(
				L"bttrui.local", m_uiDir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW );
			wv3->Release();
		}

		m_webview->AddScriptToExecuteOnDocumentCreated( kBootstrapJs, NULL );

		EventRegistrationToken tok1 = { 0 };
		WebMessageHandler *msgHandler = new WebMessageHandler(
			[this]( ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args ) -> HRESULT {
				LPWSTR raw = NULL;
				if ( SUCCEEDED( args->TryGetWebMessageAsString( &raw ) ) && raw )
				{
					std::string utf8 = WideToUtf8( raw );
					CoTaskMemFree( raw );
					HandleWebMessage( utf8 );
				}
				return S_OK;
			} );
		m_webview->add_WebMessageReceived( msgHandler, &tok1 );
		msgHandler->Release();

		EventRegistrationToken tok2 = { 0 };
		AcceleratorHandler *accHandler = new AcceleratorHandler(
			[this]( ICoreWebView2Controller *, ICoreWebView2AcceleratorKeyPressedEventArgs *args ) -> HRESULT {
				COREWEBVIEW2_KEY_EVENT_KIND kind = COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN;
				UINT key = 0;
				args->get_KeyEventKind( &kind );
				args->get_VirtualKey( &key );
				if ( kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN || kind == COREWEBVIEW2_KEY_EVENT_KIND_SYSTEM_KEY_DOWN )
				{
					if ( key == VK_ESCAPE )
					{
						if ( engine && engine->IsInGame() && !engine->IsLevelMainMenuBackground() && m_pGameUI )
							m_pGameUI->SendMainMenuCommand( "ResumeGame" );
						args->put_Handled( TRUE );
					}
					else if ( key == VK_OEM_3 )
					{
						if ( engine ) engine->ClientCmd_Unrestricted( "toggleconsole" );
						args->put_Handled( TRUE );
					}
					else if ( key == VK_F9 )
					{
						gh_cef_ui.SetValue( 0 );
						SetOverlayMode( CEF_MODE_HIDDEN );
						args->put_Handled( TRUE );
					}
					else if ( key == VK_F5 )
					{
						Reload();
						args->put_Handled( TRUE );
					}
				}
				return S_OK;
			} );
		m_controller->add_AcceleratorKeyPressed( accHandler, &tok2 );
		accHandler->Release();

		m_bReady = true;
		SyncPopupBounds();
		m_webview->Navigate( L"https://bttrui.local/index.html" );
		m_bStateDirty = true;
		Msg( "[gh_cef_ui] WebView2 GameUI initialized (UI: %s)\n", WideToUtf8( m_uiDir ).c_str() );
	}

	void SyncPopupBounds()
	{
		if ( !m_gameHwnd || !m_hostHwnd || !IsWindow( m_gameHwnd ) ) return;

		RECT client = { 0 };
		GetClientRect( m_gameHwnd, &client );
		POINT topLeft = { client.left, client.top };
		ClientToScreen( m_gameHwnd, &topLeft );

		const int w = client.right - client.left;
		const int h = client.bottom - client.top;
		if ( w <= 0 || h <= 0 ) return;

		RECT screenRc = { topLeft.x, topLeft.y, topLeft.x + w, topLeft.y + h };
		if ( memcmp( &screenRc, &m_lastScreenRect, sizeof( RECT ) ) != 0 )
		{
			m_lastScreenRect = screenRc;
			SetWindowPos( m_hostHwnd, NULL, topLeft.x, topLeft.y, w, h, SWP_NOZORDER | SWP_NOACTIVATE );
			if ( m_blurHwnd && m_mode == CEF_MODE_HUD && m_bHasBlurRegion )
			{
				SetWindowPos( m_blurHwnd, m_hostHwnd, topLeft.x, topLeft.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW );
			}
		}

		if ( m_controller )
		{
			RECT bounds = { 0, 0, w, h };
			m_controller->put_Bounds( bounds );
		}
	}

	void ReturnFocusToGame()
	{
		if ( m_gameHwnd && IsWindow( m_gameHwnd ) )
		{
			SetForegroundWindow( m_gameHwnd );
			SetActiveWindow( m_gameHwnd );
			SetFocus( m_gameHwnd );
		}
	}

	void SetOverlayMode( CefOverlayMode newMode )
	{
		if ( !m_bReady || !m_controller || !m_hostHwnd ) return;
		if ( m_mode == newMode ) return;
		const CefOverlayMode prevMode = m_mode;
		m_mode = newMode;
		m_bStateDirty = true;

		LONG_PTR exStyle = GetWindowLongPtrW( m_hostHwnd, GWL_EXSTYLE );

		if ( newMode == CEF_MODE_MENU )
		{
			if ( m_blurHwnd ) ShowWindow( m_blurHwnd, SW_HIDE );
			// Interactive menu mode: remove click-through flags
			exStyle &= ~( WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_LAYERED );
			SetWindowLongPtrW( m_hostHwnd, GWL_EXSTYLE, exStyle );
			SyncPopupBounds();
			HWND fg = GetForegroundWindow();
			HWND rootFg = fg ? GetAncestor( fg, GA_ROOT ) : NULL;
			const bool bGameActive = ( fg == m_gameHwnd || fg == m_hostHwnd || rootFg == m_gameHwnd || rootFg == m_hostHwnd );
			SetWindowPos( m_hostHwnd, NULL, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED | SWP_SHOWWINDOW | ( bGameActive ? 0 : SWP_NOACTIVATE ) );
			m_controller->put_IsVisible( TRUE );
			if ( bGameActive )
				m_controller->MoveFocus( COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC );
		}
		else if ( newMode == CEF_MODE_HUD )
		{
			// Click-through HUD mode: WS_EX_LAYERED + WS_EX_TRANSPARENT + WS_EX_NOACTIVATE
			// guarantees 100% mouse/camera & keyboard pass-through to hl2.exe!
			exStyle |= ( WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_LAYERED );
			SetWindowLongPtrW( m_hostHwnd, GWL_EXSTYLE, exStyle );
			SetLayeredWindowAttributes( m_hostHwnd, 0, 255, LWA_ALPHA );
			SyncPopupBounds();
			SetWindowPos( m_hostHwnd, NULL, 0, 0, 0, 0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW );
			if ( m_blurHwnd && m_bHasBlurRegion )
			{
				int bw = m_lastScreenRect.right - m_lastScreenRect.left;
				int bh = m_lastScreenRect.bottom - m_lastScreenRect.top;
				if ( bw > 0 && bh > 0 )
					SetWindowPos( m_blurHwnd, m_hostHwnd, m_lastScreenRect.left, m_lastScreenRect.top, bw, bh, SWP_NOACTIVATE | SWP_SHOWWINDOW );
			}
			m_controller->put_IsVisible( TRUE );
			if ( prevMode == CEF_MODE_MENU )
				ReturnFocusToGame();
		}
		else // CEF_MODE_HIDDEN
		{
			if ( m_blurHwnd ) ShowWindow( m_blurHwnd, SW_HIDE );
			m_controller->put_IsVisible( FALSE );
			ShowWindow( m_hostHwnd, SW_HIDE );
			if ( prevMode == CEF_MODE_MENU )
				ReturnFocusToGame();
		}
	}

	void PostJson( const std::string &jsonUtf8 )
	{
		if ( !m_bReady || !m_webview || jsonUtf8.empty() ) return;
		std::wstring w = Utf8ToWide( jsonUtf8 );
		if ( !w.empty() )
			m_webview->PostWebMessageAsJson( w.c_str() );
	}

	void SendResponse( int reqId, const std::string &dataJson )
	{
		std::ostringstream os;
		os << "{\"id\":" << reqId << ",\"data\":" << dataJson << "}";
		PostJson( os.str() );
	}

	void SuppressStockGameMenu( vgui::VPANEL basePanel )
	{
		if ( !basePanel || !vgui::ipanel() ) return;
		const int count = vgui::ipanel()->GetChildCount( basePanel );
		for ( int i = 0; i < count; ++i )
		{
			vgui::VPANEL ch = vgui::ipanel()->GetChild( basePanel, i );
			if ( !ch || !vgui::ipanel()->IsVisible( ch ) ) continue;
			const char *cls = vgui::ipanel()->GetClassName( ch );
			const char *name = vgui::ipanel()->GetName( ch );
			if ( ( cls && Q_strcmp( cls, "CGameMenu" ) == 0 ) ||
			     ( name && Q_strcmp( name, "GameMenu" ) == 0 ) )
			{
				vgui::ipanel()->SetVisible( ch, false );
			}
		}
	}

	bool HasVisibleNativeDialog( vgui::VPANEL basePanel )
	{
		if ( !vgui::ipanel() ) return false;
		vgui::VPANEL roots[2] = { basePanel, enginevgui ? enginevgui->GetPanel( PANEL_GAMEUIDLL ) : 0 };
		for ( int r = 0; r < 2; ++r )
		{
			vgui::VPANEL parent = roots[r];
			if ( !parent ) continue;
			const int count = vgui::ipanel()->GetChildCount( parent );
			for ( int i = 0; i < count; ++i )
			{
				vgui::VPANEL ch = vgui::ipanel()->GetChild( parent, i );
				if ( !ch || !vgui::ipanel()->IsVisible( ch ) ) continue;
				if ( m_hOverridePanel.Get() && ch == m_hOverridePanel->GetVPanel() ) continue;
				const char *name = vgui::ipanel()->GetName( ch );
				const char *cls = vgui::ipanel()->GetClassName( ch );
				if ( !name ) name = "";
				if ( !cls ) cls = "";
				// Only match genuine modal VGUI dialogs (ignore structural/background panels)
				const bool isKnownDialog =
					( Q_stristr( name, "OptionsDialog" ) != NULL ) ||
					( Q_stristr( name, "BonusMapsDialog" ) != NULL ) ||
					( Q_stristr( name, "LoadGameDialog" ) != NULL ) ||
					( Q_stristr( name, "SaveGameDialog" ) != NULL ) ||
					( Q_stristr( name, "NewGameDialog" ) != NULL ) ||
					( Q_stristr( name, "GhMyDemos" ) != NULL ) ||
					( Q_stristr( name, "GhServerBrowser" ) != NULL ) ||
					( Q_stristr( cls, "COptionsDialog" ) != NULL ) ||
					( Q_stristr( cls, "CBonusMapsDialog" ) != NULL ) ||
					( Q_stristr( cls, "CLoadGameDialog" ) != NULL ) ||
					( Q_stristr( cls, "CSaveGameDialog" ) != NULL ) ||
					( Q_stristr( cls, "CGhMyDemos" ) != NULL ) ||
					( Q_stristr( cls, "CGhServerBrowser" ) != NULL ) ||
					( Q_stristr( cls, "QueryBox" ) != NULL ) ||
					( Q_stristr( cls, "MessageBox" ) != NULL );
				if ( isKnownDialog )
					return true;
			}
		}
		return false;
	}

	std::string BuildStateJson() const
	{
		const bool rawInGame = engine && engine->IsInGame();
		const bool bgMap = engine && engine->IsLevelMainMenuBackground();
		const bool playable = rawInGame && !bgMap;
		const bool paused = engine && engine->IsPaused();
		const bool consoleVis = engine && engine->Con_IsVisible();
		const bool raceActive = GhostHud_RaceActive();
		const bool onlineConn = GhServerList_IsOnlineConnected();
		const char *lvl = ( engine && engine->GetLevelName() ) ? engine->GetLevelName() : "";

		char lang[64] = "";
		if ( engine ) engine->GetUILanguage( lang, sizeof( lang ) );

		int sw = 0, sh = 0;
		if ( engine ) engine->GetScreenSize( sw, sh );

		// Live in-game HUD telemetry + weapon selection directly from C_BasePlayer
		int hp = 0, armor = 0, clip1 = -1, ammo1 = -1, ammo2 = -1;
		float speed = 0.0f;
		bool alive = false, suit = false;
		bool wepSelOpen = false;
		std::string activeWepCls;
		std::ostringstream wepsJson;
		wepsJson << "[";
		if ( playable )
		{
			C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
			if ( pPlayer )
			{
				hp = pPlayer->GetHealth();
				alive = pPlayer->IsAlive();
				suit = pPlayer->IsSuitEquipped();
				speed = pPlayer->GetAbsVelocity().Length2D();
				if ( C_BaseHLPlayer *pHL = dynamic_cast<C_BaseHLPlayer *>( pPlayer ) )
				{
					armor = static_cast<int>( pHL->m_HL2Local.m_flSuitPower + 0.5f );
				}

				C_BaseCombatWeapon *pActiveWep = pPlayer->GetActiveWeapon();
				if ( pActiveWep )
				{
					if ( pActiveWep->GetName() ) activeWepCls = pActiveWep->GetName();
					clip1 = pActiveWep->Clip1();
					int primType = pActiveWep->GetPrimaryAmmoType();
					int secType = pActiveWep->GetSecondaryAmmoType();
					if ( primType >= 0 ) ammo1 = pPlayer->GetAmmoCount( primType );
					if ( secType >= 0 ) ammo2 = pPlayer->GetAmmoCount( secType );
				}

				CBaseHudWeaponSelection *pWepSel = GetHudWeaponSelection();
				C_BaseCombatWeapon *pSelWep = NULL;
				if ( pWepSel )
				{
					wepSelOpen = pWepSel->IsInSelectionMode();
					pSelWep = pWepSel->GetSelectedWeapon();
				}

				bool firstW = true;
				const int wc = pPlayer->WeaponCount();
				for ( int i = 0; i < wc; ++i )
				{
					C_BaseCombatWeapon *pW = pPlayer->GetWeapon( i );
					if ( !pW ) continue;
					if ( !firstW ) wepsJson << ",";
					firstW = false;
					const char *wname = pW->GetName() ? pW->GetName() : "";
					wepsJson << "{"
					         << "\"slot\":" << pW->GetSlot() << ","
					         << "\"pos\":" << pW->GetPosition() << ","
					         << "\"cls\":" << JsonQuote( wname ) << ","
					         << "\"hasAmmo\":" << ( pW->HasAnyAmmo() ? "true" : "false" ) << ","
					         << "\"selected\":" << ( pW == pSelWep ? "true" : "false" ) << ","
					         << "\"active\":" << ( pW == pActiveWep ? "true" : "false" )
					         << "}";
				}
			}
		}
		wepsJson << "]";

		std::ostringstream os;
		os << "{"
		   << "\"inGame\":" << ( playable ? "true" : "false" ) << ","
		   << "\"hudMode\":" << ( m_mode == CEF_MODE_HUD ? "true" : "false" ) << ","
		   << "\"paused\":" << ( paused ? "true" : "false" ) << ","
		   << "\"isBackgroundMap\":" << ( bgMap ? "true" : "false" ) << ","
		   << "\"consoleVisible\":" << ( consoleVis ? "true" : "false" ) << ","
		   << "\"raceActive\":" << ( raceActive ? "true" : "false" ) << ","
		   << "\"onlineConnected\":" << ( onlineConn ? "true" : "false" ) << ","
		   << "\"mapName\":" << JsonQuote( lvl ) << ","
		   << "\"uiLanguage\":" << JsonQuote( lang[0] ? lang : "english" ) << ","
		   << "\"ghVersion\":" << JsonQuote( m_ghVersion ) << ","
		   << "\"screenWidth\":" << sw << ","
		   << "\"screenHeight\":" << sh << ","
		   << "\"hud\":{"
		   << "\"alive\":" << ( alive ? "true" : "false" ) << ","
		   << "\"suit\":" << ( suit ? "true" : "false" ) << ","
		   << "\"hp\":" << hp << ","
		   << "\"armor\":" << armor << ","
		   << "\"speed\":" << static_cast<int>( speed + 0.5f ) << ","
		   << "\"clip1\":" << clip1 << ","
		   << "\"ammo1\":" << ammo1 << ","
		   << "\"ammo2\":" << ammo2 << ","
		   << "\"activeWep\":" << JsonQuote( activeWepCls ) << ","
		   << "\"wepSelOpen\":" << ( wepSelOpen ? "true" : "false" ) << ","
		   << "\"weapons\":" << wepsJson.str()
		   << "}"
		   << "}";
		return os.str();
	}

	std::string BuildSavesJson() const
	{
		struct SaveItem {
			std::string name;
			uint64_t sizeBytes;
			uint64_t ft64;
			std::string modified;
		};
		std::vector<SaveItem> saves;
		std::wstring pattern = m_modDir + L"\\save\\*.sav";

		WIN32_FIND_DATAW fd = { 0 };
		HANDLE h = FindFirstFileW( pattern.c_str(), &fd );
		if ( h != INVALID_HANDLE_VALUE )
		{
			do {
				if ( fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ) continue;
				std::string fn = WideToUtf8( fd.cFileName );
				std::string stem = fn;
				if ( stem.size() > 4 && _stricmp( stem.c_str() + stem.size() - 4, ".sav" ) == 0 )
					stem.resize( stem.size() - 4 );

				ULARGE_INTEGER ft = { 0 };
				ft.LowPart = fd.ftLastWriteTime.dwLowDateTime;
				ft.HighPart = fd.ftLastWriteTime.dwHighDateTime;

				FILETIME localFt = { 0 };
				SYSTEMTIME st = { 0 };
				FileTimeToLocalFileTime( &fd.ftLastWriteTime, &localFt );
				FileTimeToSystemTime( &localFt, &st );

				char iso[64];
				_snprintf( iso, sizeof( iso ), "%04u-%02u-%02u %02u:%02u:%02u",
					st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond );

				SaveItem item;
				item.name = stem;
				item.sizeBytes = ( static_cast<uint64_t>( fd.nFileSizeHigh ) << 32 ) | fd.nFileSizeLow;
				item.ft64 = ft.QuadPart;
				item.modified = iso;
				saves.push_back( item );
			} while ( FindNextFileW( h, &fd ) );
			FindClose( h );
		}

		std::sort( saves.begin(), saves.end(), []( const SaveItem &a, const SaveItem &b ) {
			return a.ft64 > b.ft64;
		} );

		std::ostringstream os;
		os << "[";
		for ( size_t i = 0; i < saves.size(); ++i )
		{
			if ( i > 0 ) os << ",";
			std::string thumb;
			if ( i < 40 ) // cap base64 thumbnails to top 40 most recent saves for instant load
			{
				thumb = LoadSaveTgaAsDataUri( m_modDir + L"\\save\\" + Utf8ToWide( saves[i].name ) + L".tga" );
			}
			os << "{\"name\":" << JsonQuote( saves[i].name )
			   << ",\"sizeBytes\":" << saves[i].sizeBytes
			   << ",\"modified\":" << JsonQuote( saves[i].modified )
			   << ",\"thumb\":" << JsonQuote( thumb ) << "}";
		}
		os << "]";
		return os.str();
	}

	std::string BuildChaptersJson() const
	{
		int unlocked = 14;
		if ( g_pCVar )
		{
			ConVar *cv = g_pCVar->FindVar( "sv_unlockedchapters" );
			if ( cv )
			{
				int v = cv->GetInt();
				if ( v >= 1 && v <= 14 ) unlocked = v;
			}
		}

		std::ostringstream os;
		os << "{\"unlocked\":" << unlocked << ",\"chapters\":[";
		const size_t count = sizeof( kHl2Chapters ) / sizeof( kHl2Chapters[0] );
		for ( size_t i = 0; i < count; ++i )
		{
			if ( i > 0 ) os << ",";
			os << "{\"number\":" << kHl2Chapters[i].number
			   << ",\"map\":" << JsonQuote( kHl2Chapters[i].map )
			   << ",\"titleEn\":" << JsonQuote( kHl2Chapters[i].titleEn )
			   << ",\"titleRu\":" << JsonQuote( kHl2Chapters[i].titleRu )
			   << ",\"unlocked\":" << ( kHl2Chapters[i].number <= unlocked ? "true" : "false" )
			   << "}";
		}
		os << "]}";
		return os.str();
	}

	std::string BuildCvarsJson( const std::string &csv ) const
	{
		std::ostringstream os;
		os << "{";
		bool first = true;
		size_t start = 0;
		while ( start < csv.size() )
		{
			size_t comma = csv.find( ',', start );
			if ( comma == std::string::npos ) comma = csv.size();
			std::string name = csv.substr( start, comma - start );
			while ( !name.empty() && ( name[0] == ' ' || name[0] == '\t' ) ) name.erase( 0, 1 );
			while ( !name.empty() && ( name[name.size() - 1] == ' ' || name[name.size() - 1] == '\t' ) ) name.erase( name.size() - 1 );

			if ( !name.empty() )
			{
				if ( !first ) os << ",";
				first = false;
				ConVar *cv = g_pCVar ? g_pCVar->FindVar( name.c_str() ) : NULL;
				os << JsonQuote( name ) << ":" << ( cv ? JsonQuote( cv->GetString() ) : "null" );
			}
			start = comma + 1;
		}
		os << "}";
		return os.str();
	}

	void HandleWebMessage( const std::string &msg )
	{
		std::string type;
		if ( !JsonExtractString( msg, "type", type ) ) return;

		int reqId = 0;
		bool hasId = JsonExtractInt( msg, "id", reqId );

		if ( type == "cmd" )
		{
			std::string cmd;
			if ( engine && JsonExtractString( msg, "value", cmd ) && !cmd.empty() )
				engine->ClientCmd_Unrestricted( cmd.c_str() );
		}
		else if ( type == "menuCmd" )
		{
			std::string cmd;
			if ( m_pGameUI && JsonExtractString( msg, "value", cmd ) && !cmd.empty() )
				m_pGameUI->SendMainMenuCommand( cmd.c_str() );
		}
		else if ( type == "openNative" )
		{
			std::string cmd;
			if ( JsonExtractString( msg, "value", cmd ) && !cmd.empty() )
			{
				m_bNativeBypass = true;
				m_flBypassStart = Plat_FloatTime();
				SetOverlayMode( CEF_MODE_HIDDEN );
				if ( cmd.compare( 0, 7, "engine " ) == 0 )
				{
					if ( engine ) engine->ClientCmd_Unrestricted( cmd.c_str() + 7 );
				}
				else if ( m_pGameUI )
				{
					m_pGameUI->SendMainMenuCommand( cmd.c_str() );
				}
			}
		}
		else if ( type == "openMyDemos" )
		{
			m_bNativeBypass = true;
			m_flBypassStart = Plat_FloatTime();
			SetOverlayMode( CEF_MODE_HIDDEN );
			GhMyDemos_Open();
		}
		else if ( type == "getServers" && hasId )
		{
			static char s_srvBuf[65536];
			GhServerList_CefBuildJson( s_srvBuf, sizeof( s_srvBuf ) );
			SendResponse( reqId, s_srvBuf );
		}
		else if ( type == "refreshServers" )
		{
			GhServerList_CefRefresh();
		}
		else if ( type == "addServer" && hasId )
		{
			std::string addr;
			bool ok = JsonExtractString( msg, "value", addr ) && GhServerList_CefAdd( addr.c_str() );
			SendResponse( reqId, ok ? "true" : "false" );
		}
		else if ( type == "removeServer" && hasId )
		{
			std::string addr;
			bool ok = JsonExtractString( msg, "value", addr ) && GhServerList_CefRemove( addr.c_str() );
			SendResponse( reqId, ok ? "true" : "false" );
		}
		else if ( type == "connectServer" && hasId )
		{
			std::string addr;
			bool ok = JsonExtractString( msg, "value", addr ) && GhServerList_CefConnect( addr.c_str() );
			SendResponse( reqId, ok ? "true" : "false" );
		}
		else if ( type == "disconnectServer" )
		{
			if ( engine ) engine->ClientCmd_Unrestricted( "gh_servers_disconnect\n" );
		}
		else if ( type == "startRace" )
		{
			if ( engine ) engine->ClientCmd_Unrestricted( "gh_servers_race\n" );
		}
		else if ( type == "setCvar" )
		{
			std::string name, val;
			if ( engine && JsonExtractString( msg, "name", name ) && JsonExtractString( msg, "value", val ) )
			{
				std::string safeName, safeVal;
				for ( size_t i = 0; i < name.size(); ++i )
				{
					char c = name[i];
					if ( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' || c == '-' )
						safeName.push_back( c );
				}
				for ( size_t i = 0; i < val.size(); ++i )
				{
					char c = val[i];
					if ( c != '\"' && c != '\r' && c != '\n' && c != ';' )
						safeVal.push_back( c );
				}
				if ( !safeName.empty() )
				{
					std::string full = safeName + " \"" + safeVal + "\"";
					engine->ClientCmd_Unrestricted( full.c_str() );
				}
			}
		}
		else if ( type == "reload" )
		{
			Reload();
		}
		else if ( type == "setEnabled" )
		{
			bool en = true;
			if ( JsonExtractBool( msg, "enabled", en ) )
			{
				gh_cef_ui.SetValue( en ? 1 : 0 );
				if ( !en ) SetOverlayMode( CEF_MODE_HIDDEN );
			}
		}
		else if ( type == "getState" && hasId )
		{
			SendResponse( reqId, BuildStateJson() );
		}
		else if ( type == "getSaves" && hasId )
		{
			SendResponse( reqId, BuildSavesJson() );
		}
		else if ( type == "deleteSave" && hasId )
		{
			std::string name;
			bool ok = false;
			if ( JsonExtractString( msg, "value", name ) && IsSafeSaveName( name ) )
			{
				std::wstring base = m_modDir + L"\\save\\" + Utf8ToWide( name );
				ok = DeleteFileW( ( base + L".sav" ).c_str() ) != FALSE;
				DeleteFileW( ( base + L".tga" ).c_str() );
			}
			SendResponse( reqId, ok ? "true" : "false" );
		}
		else if ( type == "getChapters" && hasId )
		{
			SendResponse( reqId, BuildChaptersJson() );
		}
		else if ( type == "getCvars" && hasId )
		{
			std::string names;
			JsonExtractString( msg, "value", names );
			SendResponse( reqId, BuildCvarsJson( names ) );
		}
		else if ( type == "hudBlurRects" )
		{
			std::string payload;
			JsonExtractString( msg, "value", payload );
			UpdateHudBlurRegion( payload );
		}
	}

	void EnsureBlurWindow()
	{
		if ( m_blurHwnd || !m_gameHwnd || !m_hostHwnd ) return;
		EnsureDwmLoaded();
		if ( !s_pfnSetWindowCompositionAttribute ) return;

		HINSTANCE hInst = GetModuleHandleW( NULL );
		if ( !s_bBlurClassReg )
		{
			WNDCLASSEXW wc = { 0 };
			wc.cbSize = sizeof( wc );
			wc.lpfnWndProc = CefBlurWndProc;
			wc.hInstance = hInst;
			wc.lpszClassName = kCefBlurClass;
			if ( RegisterClassExW( &wc ) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS )
				s_bBlurClassReg = true;
		}

		int w = ( m_lastScreenRect.right - m_lastScreenRect.left ) > 0 ? ( m_lastScreenRect.right - m_lastScreenRect.left ) : 1280;
		int h = ( m_lastScreenRect.bottom - m_lastScreenRect.top ) > 0 ? ( m_lastScreenRect.bottom - m_lastScreenRect.top ) : 720;

		m_blurHwnd = CreateWindowExW(
			WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_NOPARENTNOTIFY,
			kCefBlurClass, L"",
			WS_POPUP,
			m_lastScreenRect.left, m_lastScreenRect.top, w, h,
			m_gameHwnd, NULL, hInst, NULL );
		if ( !m_blurHwnd ) return;

		if ( s_pfnDwmExtendFrame )
		{
			DwmMargins margins = { -1, -1, -1, -1 };
			s_pfnDwmExtendFrame( m_blurHwnd, &margins );
		}

		WcaAccentPolicy policy = { 0 };
		policy.AccentState = 3; // ACCENT_ENABLE_BLURBEHIND (hardware DWM Gaussian blur, zero lag)
		policy.AccentFlags = 0;
		policy.GradientColor = 0;
		WcaAttribData data = { 19, &policy, sizeof( policy ) };
		s_pfnSetWindowCompositionAttribute( m_blurHwnd, &data );
	}

	void UpdateHudBlurRegion( const std::string &payload )
	{
		// Format: "<blurPx>|x,y,w,h,r;x,y,w,h,r;..."
		size_t bar = payload.find( '|' );
		int blurPx = ( bar != std::string::npos ) ? atoi( payload.substr( 0, bar ).c_str() ) : 0;
		if ( blurPx <= 0 || bar == std::string::npos || bar + 1 >= payload.size() )
		{
			m_bHasBlurRegion = false;
			if ( m_blurHwnd ) ShowWindow( m_blurHwnd, SW_HIDE );
			return;
		}

		EnsureBlurWindow();
		if ( !m_blurHwnd ) return;

		HRGN combined = NULL;
		size_t pos = bar + 1;
		while ( pos < payload.size() )
		{
			size_t semi = payload.find( ';', pos );
			std::string item = ( semi == std::string::npos ) ? payload.substr( pos ) : payload.substr( pos, semi - pos );
			pos = ( semi == std::string::npos ) ? payload.size() : semi + 1;

			int x = 0, y = 0, w = 0, h = 0, r = 12;
			if ( sscanf( item.c_str(), "%d,%d,%d,%d,%d", &x, &y, &w, &h, &r ) >= 4 && w > 2 && h > 2 )
			{
				int rad = ( r > 0 ) ? r * 2 : 0;
				HRGN rgn = CreateRoundRectRgn( x, y, x + w + 1, y + h + 1, rad, rad );
				if ( rgn )
				{
					if ( !combined )
					{
						combined = rgn;
					}
					else
					{
						CombineRgn( combined, combined, rgn, RGN_OR );
						DeleteObject( rgn );
					}
				}
			}
		}

		if ( !combined )
		{
			m_bHasBlurRegion = false;
			ShowWindow( m_blurHwnd, SW_HIDE );
			return;
		}

		SetWindowRgn( m_blurHwnd, combined, TRUE ); // OS owns combined HRGN now
		m_bHasBlurRegion = true;

		if ( m_mode == CEF_MODE_HUD && m_hostHwnd )
		{
			int bw = m_lastScreenRect.right - m_lastScreenRect.left;
			int bh = m_lastScreenRect.bottom - m_lastScreenRect.top;
			if ( bw > 0 && bh > 0 )
				SetWindowPos( m_blurHwnd, m_hostHwnd, m_lastScreenRect.left, m_lastScreenRect.top, bw, bh, SWP_NOACTIVATE | SWP_SHOWWINDOW );
		}
		else
		{
			ShowWindow( m_blurHwnd, SW_HIDE );
		}
	}

	IGameUI *m_pGameUI;
	vgui::DHANDLE<CGhCefMainMenuPanel> m_hOverridePanel;
	HWND m_gameHwnd;
	HWND m_hostHwnd;
	HWND m_blurHwnd;
	bool m_bHasBlurRegion;
	RECT m_lastScreenRect;

	ICoreWebView2Environment *m_env;
	ICoreWebView2Controller *m_controller;
	ICoreWebView2 *m_webview;

	std::wstring m_modDir;
	std::wstring m_uiDir;
	std::wstring m_cacheDir;
	std::string m_ghVersion;

	CefOverlayMode m_mode;
	bool m_bOverrideInstalled;
	bool m_bInitializing;
	bool m_bInitFailed;
	bool m_bReady;
	bool m_bNativeBypass;
	double m_flBypassStart;
	bool m_bPrevF9;
	bool m_bStateDirty;
	std::string m_lastStateJson;
	DWORD m_dwLastPush;
};

static CGhCefUiRuntime s_CefRuntime;

} // namespace

CON_COMMAND( gh_cef_ui_reload, "Hot-reload the WebView2/CEF GameUI interface." )
{
	s_CefRuntime.Reload();
}

CON_COMMAND( gh_cef_ui_devtools, "Open Chromium DevTools for the WebView2/CEF GameUI." )
{
	s_CefRuntime.OpenDevTools();
}

bool GhCefUi_IsWantActive()
{
	return gh_cef_ui.GetBool();
}

bool GhCefUi_IsActive()
{
	return gh_cef_ui.GetBool() && s_CefRuntime.IsActive();
}

void GhCefUi_SyncOverride( IGameUI *pGameUI, vgui::VPANEL basePanel, bool bGameUIVisible )
{
	if ( gh_cef_ui.GetBool() )
		s_CefRuntime.Sync( pGameUI, basePanel, bGameUIVisible );
	else
		s_CefRuntime.Deactivate( pGameUI, basePanel );
}

void GhCefUi_Shutdown( IGameUI *pGameUI )
{
	s_CefRuntime.Shutdown( pGameUI );
}

#endif // WIN32
