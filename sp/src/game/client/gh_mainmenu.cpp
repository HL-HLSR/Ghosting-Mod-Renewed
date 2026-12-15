//=============================================================================
// gh_mainmenu - Half-Life 2 20th Anniversary Desktop VGUI Main Menu & Pause Menu
// for Source SDK 2013 (Windows & Linux).
//=============================================================================
#include "cbase.h"
#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
#undef PostMessage
#undef SendMessage
#undef CreateFont
#undef GetClassName
#undef CreateEvent
#else
#include "gh_posix_module.h"
#endif

#include "gh_mainmenu.h"
#include "gh_cef_ui.h"
#include "gh_episodes.h"
#include "gh_serverlist.h"
#include "gh_notice_logic.h"	// the links the game opens (GhNotice_Url)
#include "gh_social_icons.h"

#include "GameUI/IGameUI.h"
#include "ienginevgui.h"
#include "igamesystem.h"
#include "KeyValues.h"
#include "tier1/interface.h"
#include "tier1/strtools.h"
#include "tier1/utlvector.h"

#include <vgui/IInput.h>
#include <vgui/ILocalize.h>
#include <vgui/IPanel.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui/IVGui.h>
#include <vgui/KeyCode.h>
#include <vgui_controls/Button.h>
#include <vgui_controls/EditablePanel.h>
#include <vgui_controls/PHandle.h>
#include <vgui_controls/QueryBox.h>

#include "gh_mydemos.h"	// the My Demos dialog (GhMyDemos_Open)

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

extern bool GhostHud_RaceActive(); // GhostHud.cpp

// The client's shutdown has begun (CGhMainMenuSystem::Shutdown). Its panels are only MARKED for deletion there - vgui
// deletes them in a later RunFrame, and until then they still get their tick and think. The engine runs such
// frames while it tears its own vgui down: on 2026-11-29 a player's quit crashed in CGhMainMenuPanel::OnTick ->
// IEngineVGui::IsGameUIVisible(), which called IsVisible() on the engine's GameUI panel after its destructor had run
// (crash log ghosting_crash-2026-11-29-17-27-28: the menu panel's flags said "marked for deletion", the engine
// panel's memory was freed). From the shutdown on, the menu's panels ask the engine's vgui nothing: GameUI counts
// as not visible, so they hide and stay still.
static bool s_bMenuShutdown = false;
static bool GhMenu_GameUIVisible()
{
	return !s_bMenuShutdown && enginevgui->IsGameUIVisible();
}

static ConVar gh_new_ui(
	"gh_new_ui", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Enable the Half-Life 2 20th Anniversary VGUI main menu & UI styling (1 = new, 0 = stock 2013 GameMenu)." );

static ConVar gh_menu_category(
	"gh_menu_category", "", FCVAR_CLIENTDLL,
	"Startup main menu category (main, hl2, episodic, ep2, extras)." );

static ConVar gh_menu_dim(
	"gh_menu_dim", "1.0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Main menu 3D background dimming strength (0 = off, 1 = default, up to 2).",
	true, 0.0f, true, 2.0f );

//-----------------------------------------------------------------------------
// IGameUI acquisition (same safe pattern as gh_serverlist's server.dll lookup)
//-----------------------------------------------------------------------------
static IGameUI *GhMenu_GetGameUI()
{
	static IGameUI *s_pGameUI = NULL;
	static double s_flNextTry = 0.0;
	if ( !s_pGameUI && Plat_FloatTime() >= s_flNextTry )
	{
		s_flNextTry = Plat_FloatTime() + 0.5;
#ifdef WIN32
		CreateInterfaceFn factory = Sys_GetFactory( "GameUI.dll" );
#else
		CreateInterfaceFn factory = GhPosixGetLoadedFactory( "GameUI.so" );
		if ( !factory )
			factory = GhPosixGetLoadedFactory( "gameui.so" );
#endif
		if ( factory )
			s_pGameUI = (IGameUI *)factory( GAMEUI_INTERFACE_VERSION, NULL );
	}
	return s_pGameUI;
}

//-----------------------------------------------------------------------------
// Localization helpers (with Russian/English fallback + locale-independent caps)
//-----------------------------------------------------------------------------
static bool GhMenu_IsRussian()
{
	char szLang[64] = "";
	engine->GetUILanguage( szLang, sizeof( szLang ) );
	return Q_stricmp( szLang, "russian" ) == 0;
}

static void GhMenu_LoadLocalization()
{
	static bool s_bLoaded = false;
	if ( s_bLoaded || !g_pVGuiLocalize )
		return;
	s_bLoaded = true;
	g_pVGuiLocalize->AddFile( "resource/gh_vgui_english.txt", "GAME", true );
	g_pVGuiLocalize->AddFile( "resource/gh_vgui_%language%.txt", "GAME", true );
}

static wchar_t GhMenu_UpperChar( wchar_t ch )
{
	if ( ch >= L'a' && ch <= L'z' )
		return (wchar_t)( ch - L'a' + L'A' );
	// Cyrillic a..ya (U+0430..U+044F) -> A..YA (U+0410..U+042F)
	if ( ch >= 0x0430 && ch <= 0x044F )
		return (wchar_t)( ch - 0x0430 + 0x0410 );
	// Cyrillic yo (U+0451) -> YO (U+0401)
	if ( ch == 0x0451 )
		return (wchar_t)0x0401;
	// Latin-1 extended lowercase (except multiplication/division)
	if ( ch >= 0x00E0 && ch <= 0x00FE && ch != 0x00F7 )
		return (wchar_t)( ch - 0x20 );
	return ch;
}

static void GhMenu_FormatLabel( const char *pszToken, const char *pszFallbackEn, const char *pszFallbackRu,
	bool bCaps, wchar_t *pOut, int nOutBytes )
{
	const wchar_t *pSrc = ( pszToken && pszToken[0] == '#' && g_pVGuiLocalize )
		? g_pVGuiLocalize->Find( pszToken )
		: NULL;

	wchar_t wzTemp[256];
	if ( pSrc && pSrc[0] )
	{
		V_wcsncpy( wzTemp, pSrc, sizeof( wzTemp ) );
	}
	else
	{
		const char *pszFallback = ( GhMenu_IsRussian() && pszFallbackRu && pszFallbackRu[0] )
			? pszFallbackRu
			: ( pszFallbackEn ? pszFallbackEn : "" );
		V_UTF8ToUnicode( pszFallback, wzTemp, sizeof( wzTemp ) );
	}

	const int nMaxChars = ( nOutBytes / (int)sizeof( wchar_t ) ) - 1;
	int i = 0;
	for ( ; wzTemp[i] && i < nMaxChars; ++i )
		pOut[i] = bCaps ? GhMenu_UpperChar( wzTemp[i] ) : wzTemp[i];
	pOut[i] = 0;
}

//-----------------------------------------------------------------------------
// Menu categories
//-----------------------------------------------------------------------------
enum GhMenuCategory_t
{
	GH_CAT_MAIN = 0,
	GH_CAT_HL2,
	GH_CAT_EPISODIC,
	GH_CAT_EP2,
	GH_CAT_EXTRAS,
};

static GhMenuCategory_t GhMenu_ParseCategory( const char *pszName )
{
	if ( !pszName || !pszName[0] )
		return GH_CAT_MAIN;
	if ( Q_stricmp( pszName, "hl2" ) == 0 )
		return GH_CAT_HL2;
	if ( Q_stricmp( pszName, "episodic" ) == 0 || Q_stricmp( pszName, "ep1" ) == 0 )
		return GH_CAT_EPISODIC;
	if ( Q_stricmp( pszName, "ep2" ) == 0 )
		return GH_CAT_EP2;
	if ( Q_stricmp( pszName, "extras" ) == 0 )
		return GH_CAT_EXTRAS;
	return GH_CAT_MAIN;
}

//-----------------------------------------------------------------------------
// Single 20th Anniversary main menu item button (GorDIN proportional, drop
// shadow, rollover & click sounds, SourceScheme MainMenu.* colors)
//-----------------------------------------------------------------------------
class CGhAnnivMenuButton : public Button
{
	DECLARE_CLASS_SIMPLE( CGhAnnivMenuButton, Button );
public:
	CGhAnnivMenuButton( Panel *parent, const char *name, const wchar_t *text, const char *cmd )
		: BaseClass( parent, name, text, parent, cmd )
		, m_hFont( INVALID_FONT )
		, m_ColNormal( 255, 255, 255, 255 )
		, m_ColArmed( 200, 200, 200, 255 )
		, m_ColDepressed( 192, 186, 80, 255 )
		, m_bKeyboardSelected( false )
	{
		SetProportional( true );
		SetPaintBackgroundEnabled( false );
		SetPaintBorderEnabled( false );
		SetDefaultBorder( NULL );
		SetDepressedBorder( NULL );
		SetKeyFocusBorder( NULL );
		SetContentAlignment( Label::a_west );
		SetTextInset( 0, 0 );
		SetArmedSound( "UI/buttonrollover.wav" );
		SetDepressedSound( "UI/buttonclickrelease.wav" );
		V_wcsncpy( m_wszLabel, text ? text : L"", sizeof( m_wszLabel ) );
	}

	void SetKeyboardSelected( bool bSel ) { m_bKeyboardSelected = bSel; }
	bool IsKeyboardSelected() const { return m_bKeyboardSelected; }

	virtual void ApplySchemeSettings( IScheme *pScheme )
	{
		BaseClass::ApplySchemeSettings( pScheme );
		m_hFont = pScheme->GetFont( "MenuLarge", true );
		if ( !m_hFont )
			m_hFont = pScheme->GetFont( "DefaultLarge", true );
		if ( !m_hFont )
			m_hFont = pScheme->GetFont( "Default", false );

		m_ColNormal = GetSchemeColor( "MainMenu.TextColor", Color( 255, 255, 255, 255 ), pScheme );
		m_ColArmed = GetSchemeColor( "MainMenu.ArmedTextColor", Color( 200, 200, 200, 255 ), pScheme );
		m_ColDepressed = GetSchemeColor( "MainMenu.DepressedTextColor", Color( 192, 186, 80, 255 ), pScheme );

		const Color clear( 0, 0, 0, 0 );
		SetFont( m_hFont );
		SetDefaultColor( m_ColNormal, clear );
		SetArmedColor( m_ColArmed, clear );
		SetDepressedColor( m_ColDepressed, clear );
		SetDefaultBorder( NULL );
		SetDepressedBorder( NULL );
		SetKeyFocusBorder( NULL );
		SetPaintBackgroundEnabled( false );
		SetPaintBorderEnabled( false );
		SetTextInset( 0, 0 );
	}

	void EnsureFont()
	{
		if ( m_hFont )
			return;
		IScheme *pScheme = scheme() ? scheme()->GetIScheme( GetScheme() ) : NULL;
		if ( !pScheme )
			return;
		HFont h = pScheme->GetFont( "MenuLarge", true );
		if ( !h )
			h = pScheme->GetFont( "DefaultLarge", true );
		if ( !h )
			h = pScheme->GetFont( "Default", false );
		m_hFont = h;
	}

	void MeasureText( int &outW, int &outH )
	{
		EnsureFont();
		outW = 0;
		outH = 0;
		if ( m_hFont )
			surface()->GetTextSize( m_hFont, m_wszLabel, outW, outH );
		if ( outW < 80 )
			outW = 80;
		if ( outH < 16 )
			outH = 16;
	}

	virtual void Paint()
	{
		EnsureFont();
		if ( !m_hFont || !m_wszLabel[0] )
			return;

		const int alpha = GetAlpha();
		if ( alpha <= 0 )
			return;

		int w = 0, h = 0;
		GetSize( w, h );
		int tw = 0, th = 0;
		surface()->GetTextSize( m_hFont, m_wszLabel, tw, th );
		const int y = ( h - th ) / 2;

		Color col = m_ColNormal;
		if ( !IsEnabled() )
			col = Color( 150, 150, 150, 160 );
		else if ( IsDepressed() )
			col = m_ColDepressed;
		else if ( IsArmed() || m_bKeyboardSelected )
			col = m_ColArmed;

		const int finalA = ( col.a() * alpha ) / 255;
		if ( finalA <= 0 )
			return;

		surface()->DrawSetTextFont( m_hFont );
		surface()->DrawSetTextColor( col.r(), col.g(), col.b(), finalA );
		surface()->DrawSetTextPos( 0, y );
		surface()->DrawUnicodeString( m_wszLabel );
	}

private:
	HFont m_hFont;
	Color m_ColNormal;
	Color m_ColArmed;
	Color m_ColDepressed;
	bool m_bKeyboardSelected;
	wchar_t m_wszLabel[128];
};

//-----------------------------------------------------------------------------
// Non-proportional confirmation dialog for "Return to Main Menu"
// (Avoids inheriting CGhMainMenuPanel's proportional font scaling and prevents
// QueryBox buttons from overlapping multi-line body text on any resolution.)
//-----------------------------------------------------------------------------
class CGhConfirmQueryBox : public QueryBox
{
	DECLARE_CLASS_SIMPLE( CGhConfirmQueryBox, QueryBox );
public:
	CGhConfirmQueryBox( const wchar_t *wszTitle, const wchar_t *wszBody )
		: BaseClass( wszTitle, wszBody, NULL )
	{
		wcsncpy( m_wszTitleCopy, wszTitle ? wszTitle : L"", ARRAYSIZE( m_wszTitleCopy ) - 1 );
		m_wszTitleCopy[ARRAYSIZE( m_wszTitleCopy ) - 1] = 0;

		SetProportional( false );
		if ( m_pMessageLabel )
		{
			m_pMessageLabel->SetProportional( false );
			m_pMessageLabel->SetContentAlignment( Label::a_northwest );
		}
		if ( m_pOkButton )
		{
			m_pOkButton->SetProportional( false );
			m_pOkButton->SetContentAlignment( Label::a_center );
		}
		if ( m_pCancelButton )
		{
			m_pCancelButton->SetProportional( false );
			m_pCancelButton->SetContentAlignment( Label::a_center );
		}
	}

	virtual void PerformLayout()
	{
		BaseClass::PerformLayout();

		int clientX = 0, clientY = 0, clientW = 0, clientH = 0;
		GetClientArea( clientX, clientY, clientW, clientH );
		const int bottomInset = MAX( 8, GetTall() - ( clientY + clientH ) );

		int labelW = 0, labelH = 0;
		if ( m_pMessageLabel )
		{
			m_pMessageLabel->GetContentSize( labelW, labelH );
			m_pMessageLabel->SetSize( labelW, labelH );
		}

		int okW = 0, okH = 0;
		if ( m_pOkButton )
		{
			m_pOkButton->GetContentSize( okW, okH );
			okW = MAX( 84, okW + 24 );
			okH = MAX( 26, okH + 10 );
		}

		int cancelW = 0, cancelH = 0;
		if ( m_pCancelButton )
		{
			m_pCancelButton->GetContentSize( cancelW, cancelH );
			cancelW = MAX( 84, cancelW + 24 );
			cancelH = MAX( 26, cancelH + 10 );
		}

		const int btnW = MAX( okW, cancelW );
		const int btnH = MAX( okH, cancelH );
		const int btnGap = 14;
		const int btnsTotalW = btnW * 2 + btnGap;

		int titleW = 0, titleH = 0;
		if ( m_wszTitleCopy[0] )
		{
			if ( IScheme *pScheme = scheme()->GetIScheme( GetScheme() ) )
			{
				const char *pszTitleFont = pScheme->GetResourceString( "FrameTitleBar.Font" );
				HFont hTitleFont = ( pszTitleFont && pszTitleFont[0] )
					? pScheme->GetFont( pszTitleFont, false )
					: pScheme->GetFont( "DefaultLarge", false );
				if ( hTitleFont )
					surface()->GetTextSize( hTitleFont, m_wszTitleCopy, titleW, titleH );
			}
		}

		const int sidePad = 24;
		const int topPad = 12;
		const int midGap = 20;
		const int botPad = 14;

		const int boxW = MAX( 340, MAX( MAX( labelW, btnsTotalW ) + sidePad * 2, titleW + sidePad * 2 ) );
		const int boxH = clientY + topPad + labelH + midGap + btnH + botPad + bottomInset;

		if ( GetWide() != boxW || GetTall() != boxH )
		{
			SetSize( boxW, boxH );
			int sw = 0, sh = 0;
			surface()->GetScreenSize( sw, sh );
			if ( sw > 0 && sh > 0 )
				SetPos( ( sw - boxW ) / 2, ( sh - boxH ) / 2 );
		}

		if ( m_pMessageLabel )
		{
			const int labelX = MAX( sidePad, ( boxW - labelW ) / 2 );
			m_pMessageLabel->SetPos( labelX, clientY + topPad );
		}

		const int btnY = clientY + topPad + labelH + midGap;
		const int btnX = ( boxW - btnsTotalW ) / 2;
		if ( m_pOkButton )
		{
			m_pOkButton->SetSize( btnW, btnH );
			m_pOkButton->SetPos( btnX, btnY );
		}
		if ( m_pCancelButton )
		{
			m_pCancelButton->SetSize( btnW, btnH );
			m_pCancelButton->SetPos( btnX + btnW + btnGap, btnY );
		}
	}

private:
	wchar_t m_wszTitleCopy[128];
};

//-----------------------------------------------------------------------------
// A link mark under the menu (Discord, GitHub): the bitmap of gh_social_icons.h,
// amber under the cursor, its link opened with a left click.
//-----------------------------------------------------------------------------
void GhNotice_OpenLink( int url );	// gh_notice.cpp

class CGhSocialIcon : public Panel
{
	DECLARE_CLASS_SIMPLE( CGhSocialIcon, Panel );
public:
	CGhSocialIcon( Panel *pParent, const char *pszName, const unsigned char *pAlpha, int nUrl )
		: BaseClass( pParent, pszName ), m_pAlpha( pAlpha ), m_nUrl( nUrl ), m_nTexture( -1 ), m_bHover( false )
	{
		SetPaintBackgroundEnabled( false );
		SetPaintBorderEnabled( false );
		SetKeyBoardInputEnabled( false );
		SetMouseInputEnabled( true );
		SetCursor( dc_hand );
	}

	virtual void Paint()
	{
		if ( m_nTexture < 0 )
		{
			// White, the glyph's coverage as alpha: the draw colour tints it.
			static unsigned char rgba[GH_SOCIAL_ICON_SIZE * GH_SOCIAL_ICON_SIZE * 4];
			for ( int i = 0; i < GH_SOCIAL_ICON_SIZE * GH_SOCIAL_ICON_SIZE; ++i )
			{
				rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = 255;
				rgba[i * 4 + 3] = m_pAlpha[i];
			}
			m_nTexture = surface()->CreateNewTextureID( true /*procedural*/ );
			surface()->DrawSetTextureRGBA( m_nTexture, rgba, GH_SOCIAL_ICON_SIZE, GH_SOCIAL_ICON_SIZE, 1 /*hardwareFilter*/, true /*forceReload*/ );
		}
		surface()->DrawSetTexture( m_nTexture );
		if ( m_bHover && IsCursorOver() )	// the menu can hide under the cursor, and no exit comes then
			surface()->DrawSetColor( 255, 192, 64, 255 );
		else
			surface()->DrawSetColor( 255, 255, 255, 190 );
		surface()->DrawTexturedRect( 0, 0, GetWide(), GetTall() );
	}

	virtual void OnCursorEntered() { m_bHover = true; Repaint(); }
	virtual void OnCursorExited() { m_bHover = false; Repaint(); }
	virtual void OnMousePressed( MouseCode code )
	{
		if ( code == MOUSE_LEFT )
			GhNotice_OpenLink( m_nUrl );
	}

private:
	const unsigned char *m_pAlpha;
	int m_nUrl;
	int m_nTexture;
	bool m_bHover;
};

//-----------------------------------------------------------------------------
// Main Menu & Pause Menu panel (20th Anniversary Desktop VGUI)
//-----------------------------------------------------------------------------
class CGhMainMenuPanel : public EditablePanel
{
	DECLARE_CLASS_SIMPLE( CGhMainMenuPanel, EditablePanel );
public:
	CGhMainMenuPanel( VPANEL parent )
		: BaseClass( NULL, "GhAnnivMainMenu" )
		, m_Category( GH_CAT_MAIN )
		, m_bInGame( false )
		, m_bOnline( false )
		, m_bRaceActive( false )
		, m_bWasUiVisible( false )
		, m_bStartupReleased( false )
		, m_bBgMapLoaded( false )
		, m_bFirstReveal( true )
		, m_bFadeComplete( false )
		, m_nSelectedIndex( -1 )
		, m_flFadeProgress( 0.0f )
		, m_flFadeDuration( 0.45f )
		, m_dLastFadeTime( 0.0 )
		, m_dFadeCompleteTime( 0.0 )
		, m_dLastGateTime( 0.0 )
		, m_flBgReadyAccum( 0.0 )
		, m_flNoMapFallbackAccum( 0.0 )
		, m_nBgReadyFrames( 0 )
		, m_flNextEpisodeScan( 0.0 )
		, m_hTitleFont( INVALID_FONT )
		, m_hRenewedFont( INVALID_FONT )
		, m_hSubtitleFont( INVALID_FONT )
		, m_ColSubtitle( 210, 210, 210, 230 )
		, m_nLastScreenW( 0 )
		, m_nLastScreenH( 0 )
	{
		m_Avail.bHl2 = true;
		m_Avail.bEp1 = false;
		m_Avail.bEp2 = false;
		m_Avail.bFromHlsr = false;

		SetParent( parent );
		SetProportional( true );
		SetScheme( scheme()->LoadSchemeFromFile( "resource/SourceScheme.res", "SourceScheme" ) );
		SetPaintBackgroundEnabled( false );
		SetPaintBorderEnabled( false );
		SetKeyBoardInputEnabled( true );
		SetMouseInputEnabled( true );
		SetZPos( 0 ); // Always stays underneath GameUI dialogs (Options, Load, Save, NewGame, Servers, Notice)
		SetAlpha( 0 );
		SetVisible( false );
		ivgui()->AddTickSignal( GetVPanel(), 16 );

		// Honor +gh_menu_category if set on launch (e.g. after switching episodes).
		// Otherwise, when launched directly into Episode One or Two (e.g. via HLSR),
		// land straight inside that episode's submenu (Back/Esc opens the main selector).
		const char *pszStartCat = gh_menu_category.GetString();
		if ( pszStartCat && pszStartCat[0] )
		{
			m_Category = GhMenu_ParseCategory( pszStartCat );
			gh_menu_category.SetValue( "" );
		}
		else
		{
			const GhExpansion_t curExp = GhEpisodes_GetCurrent();
			if ( curExp == GH_EXPANSION_EP1 )
				m_Category = GH_CAT_EPISODIC;
			else if ( curExp == GH_EXPANSION_EP2 )
				m_Category = GH_CAT_EP2;
		}

		GhEpisodes_Query( m_Avail );
		m_pSocial[0] = new CGhSocialIcon( this, "GhMenuDiscord", g_GhSocialIconDiscord, GH_NOTICE_URL_DISCORD_INDEX );
		m_pSocial[1] = new CGhSocialIcon( this, "GhMenuGitHub", g_GhSocialIconGitHub, GH_NOTICE_URL_GITHUB_INDEX );
		m_pCefToggleBtn = new CGhAnnivMenuButton( this, "GhMenuCefToggle", L"HLSR UI", "gh_enable_cef_ui" );
		m_pCefToggleBtn->AddActionSignalTarget( this );
		RebuildItems();
		UpdateBoundsAndVisibility();
	}

	bool IsBackdropReady() const { return m_bBgMapLoaded || m_bStartupReleased; }
	bool IsRevealComplete() const { return m_bStartupReleased && m_bWasUiVisible && m_bFadeComplete; }

	~CGhMainMenuPanel()
	{
		ClearItems();
		if ( m_hConfirmMainMenu.Get() )
		{
			m_hConfirmMainMenu->MarkForDeletion();
			m_hConfirmMainMenu = NULL;
		}
	}

	void SwitchCategory( GhMenuCategory_t cat )
	{
		if ( m_Category == cat )
			return;
		m_Category = cat;
		m_nSelectedIndex = -1;
		RebuildItems();
		LayoutItems();
		ResetFade( 0.22f );
	}

	void SetCategoryByName( const char *pszName )
	{
		SwitchCategory( GhMenu_ParseCategory( pszName ) );
	}

	virtual void ApplySchemeSettings( IScheme *pScheme )
	{
		BaseClass::ApplySchemeSettings( pScheme );

		m_hTitleFont = pScheme->GetFont( "GhMenuTitle", true );
		if ( !m_hTitleFont )
			m_hTitleFont = pScheme->GetFont( "MenuHeadingLarge", true );
		if ( !m_hTitleFont )
			m_hTitleFont = pScheme->GetFont( "MenuLarge", true );

		m_hRenewedFont = pScheme->GetFont( "GhMenuRenewed", true );
		if ( !m_hRenewedFont )
			m_hRenewedFont = pScheme->GetFont( "MenuHeadingSubtitle", true );
		if ( !m_hRenewedFont )
			m_hRenewedFont = pScheme->GetFont( "MenuLarge", true );

		m_hSubtitleFont = pScheme->GetFont( "MenuHeadingSubtitle", true );
		if ( !m_hSubtitleFont )
			m_hSubtitleFont = pScheme->GetFont( "MenuLarge", true );

		m_ColSubtitle = GetSchemeColor( "MainMenu.CategoryTextColor", Color( 210, 210, 210, 255 ), pScheme );

		for ( int i = 0; i < m_Items.Count(); ++i )
		{
			if ( m_Items[i].pButton )
				m_Items[i].pButton->InvalidateLayout( false, true );
		}
		LayoutItems();
	}

	virtual void OnScreenSizeChanged( int iOldWide, int iOldTall )
	{
		BaseClass::OnScreenSizeChanged( iOldWide, iOldTall );
		UpdateBoundsAndVisibility();
		LayoutItems();
	}

	void UpdateFrame()
	{
		UpdateBoundsAndVisibility();
		if ( !IsVisible() )
			return;

		const bool bInGameNow = engine->IsInGame() && !engine->IsLevelMainMenuBackground();
		const bool bOnlineNow = GhServerList_IsOnlineConnected();
		const bool bRaceNow = GhostHud_RaceActive();

		bool bNeedRebuild = false;
		bool bModeChanged = false;
		if ( bInGameNow != m_bInGame )
		{
			m_bInGame = bInGameNow;
			if ( !m_bInGame )
				m_Category = GH_CAT_MAIN;
			bModeChanged = true;
			bNeedRebuild = true;
		}
		if ( bOnlineNow != m_bOnline || bRaceNow != m_bRaceActive )
		{
			m_bOnline = bOnlineNow;
			m_bRaceActive = bRaceNow;
			bNeedRebuild = true;
		}

		// Periodically refresh episode availability (picks up HLSR pipe status or installs).
		const double dNow = Plat_FloatTime();
		if ( !m_bInGame && dNow >= m_flNextEpisodeScan )
		{
			m_flNextEpisodeScan = dNow + 1.5;
			GhEpisodeAvailability_t fresh;
			GhEpisodes_Query( fresh );
			if ( fresh.bHl2 != m_Avail.bHl2 || fresh.bEp1 != m_Avail.bEp1 || fresh.bEp2 != m_Avail.bEp2 )
			{
				m_Avail = fresh;
				bNeedRebuild = true;
			}
		}

		if ( bNeedRebuild )
		{
			RebuildItems();
			LayoutItems();
			if ( bModeChanged )
				ResetFade( 0.25f );
			else
				SyncChildAlpha( GetAlpha() );
		}
	}

	virtual void OnTick()
	{
		BaseClass::OnTick();
		UpdateBoundsAndVisibility();
	}

	virtual void OnThink()
	{
		BaseClass::OnThink();
		// Guard against level loads where GameSystem Update may pause while VGUI still ticks.
		if ( !gh_new_ui.GetBool() || !m_bStartupReleased || !GhMenu_GameUIVisible() || engine->IsDrawingLoadingImage() )
		{
			HideAndResetFade();
			return;
		}
	}

	virtual void Paint()
	{
		if ( !gh_new_ui.GetBool() || !m_bStartupReleased || !GhMenu_GameUIVisible() || engine->IsDrawingLoadingImage() )
			return;

		// Frame-clamped cubic smoothstep fade-in: immune to level-load / shader stalls
		// and guaranteed to keep header + every child button locked to identical alpha.
		const double dNow = Plat_FloatTime();
		if ( m_flFadeProgress < 1.0f )
		{
			if ( m_dLastFadeTime <= 0.0 )
			{
				m_dLastFadeTime = dNow;
			}
			else
			{
				const double dt = clamp( dNow - m_dLastFadeTime, 0.0, 0.033 );
				m_dLastFadeTime = dNow;
				const float flDur = MAX( 0.05f, m_flFadeDuration );
				m_flFadeProgress = MIN( 1.0f, m_flFadeProgress + (float)( dt / flDur ) );
			}
			if ( m_flFadeProgress >= 1.0f && !m_bFadeComplete )
			{
				m_bFadeComplete = true;
				m_dFadeCompleteTime = dNow;
			}
		}

		const float t = clamp( m_flFadeProgress, 0.0f, 1.0f );
		const float flEased = t * t * ( 3.0f - 2.0f * t );
		const int nAlpha = clamp( (int)( flEased * 255.0f + 0.5f ), 0, 255 );
		SyncChildAlpha( nAlpha );
		if ( nAlpha <= 0 )
			return;

		const int subY = PaintBrandHeader( nAlpha );

		wchar_t wzSub[128];
		wzSub[0] = 0;

		if ( GhEpisodes_IsSwitching() )
		{
			GhMenu_FormatLabel( "#GameUI_SwitchingEpisode_Title", "SWITCHING GAME...",
				"\xD0\x9F\xD0\x95\xD0\xA0\xD0\x95\xD0\x9A\xD0\x9B\xD0\xAE\xD0\xA7\xD0\x95\xD0\x9D\xD0\x98\xD0\x95 \xD0\x98\xD0\x93\xD0\xA0\xD0\xAB...",
				true, wzSub, sizeof( wzSub ) );
		}
		else if ( !m_bInGame && m_Category == GH_CAT_EXTRAS )
		{
			GhMenu_FormatLabel( "#GameUI_Extras", "EXTRAS",
				"\xD0\x94\xD0\x9E\xD0\x9F. \xD0\x9C\xD0\x90\xD0\xA2\xD0\x95\xD0\xA0\xD0\x98\xD0\x90\xD0\x9B\xD0\xAB",
				true, wzSub, sizeof( wzSub ) );
		}
		else if ( !m_bInGame && m_Category == GH_CAT_HL2 )
		{
			GhMenu_FormatLabel( "#GameUI_HalfLife2", "HALF-LIFE 2", "HALF-LIFE 2",
				true, wzSub, sizeof( wzSub ) );
		}
		else if ( ( !m_bInGame && m_Category == GH_CAT_EPISODIC )
			|| ( m_bInGame && GhEpisodes_GetCurrent() == GH_EXPANSION_EP1 ) )
		{
			GhMenu_FormatLabel( "#GameUI_HalfLife2EpisodeOneTitle", "EPISODE ONE", "EPISODE ONE",
				true, wzSub, sizeof( wzSub ) );
		}
		else if ( ( !m_bInGame && m_Category == GH_CAT_EP2 )
			|| ( m_bInGame && GhEpisodes_GetCurrent() == GH_EXPANSION_EP2 ) )
		{
			GhMenu_FormatLabel( "#GameUI_HalfLife2EpisodeTwoTitle", "EPISODE TWO", "EPISODE TWO",
				true, wzSub, sizeof( wzSub ) );
		}

		if ( wzSub[0] && m_hSubtitleFont )
		{
			const int x = Scale( 76 );
			const int subA = ( m_ColSubtitle.a() * nAlpha ) / 255;
			surface()->DrawSetTextFont( m_hSubtitleFont );
			surface()->DrawSetTextColor( 0, 0, 0, ( 140 * nAlpha ) / 255 );
			surface()->DrawSetTextPos( x + 1, subY + 1 );
			surface()->DrawUnicodeString( wzSub );
			surface()->DrawSetTextColor( m_ColSubtitle.r(), m_ColSubtitle.g(), m_ColSubtitle.b(), subA );
			surface()->DrawSetTextPos( x, subY );
			surface()->DrawUnicodeString( wzSub );
		}
	}

	virtual void OnKeyCodePressed( KeyCode code )
	{
		if ( !IsVisible() )
		{
			BaseClass::OnKeyCodePressed( code );
			return;
		}
		if ( code == KEY_UP )
		{
			MoveSelection( -1 );
			return;
		}
		if ( code == KEY_DOWN )
		{
			MoveSelection( 1 );
			return;
		}
		if ( code == KEY_ENTER || code == KEY_PAD_ENTER || code == KEY_SPACE )
		{
			if ( m_nSelectedIndex >= 0 && m_nSelectedIndex < m_Items.Count() && m_Items[m_nSelectedIndex].pButton )
				m_Items[m_nSelectedIndex].pButton->DoClick();
			return;
		}
		if ( code == KEY_ESCAPE && !m_bInGame && m_Category != GH_CAT_MAIN )
		{
			surface()->PlaySound( "UI/buttonclickrelease.wav" );
			SwitchCategory( GH_CAT_MAIN );
			return;
		}
		BaseClass::OnKeyCodePressed( code );
	}

	virtual void OnCommand( const char *command )
	{
		if ( !command || !command[0] )
			return;

		if ( Q_strcmp( command, "cat_main" ) == 0 )
		{
			SwitchCategory( GH_CAT_MAIN );
		}
		else if ( Q_strcmp( command, "cat_extras" ) == 0 )
		{
			SwitchCategory( GH_CAT_EXTRAS );
		}
		else if ( Q_strcmp( command, "exp_hl2" ) == 0 )
		{
			if ( GhEpisodes_GetCurrent() == GH_EXPANSION_HL2 )
				SwitchCategory( GH_CAT_HL2 );
			else
				GhEpisodes_SwitchTo( GH_EXPANSION_HL2 );
		}
		else if ( Q_strcmp( command, "exp_ep1" ) == 0 )
		{
			if ( GhEpisodes_GetCurrent() == GH_EXPANSION_EP1 )
				SwitchCategory( GH_CAT_EPISODIC );
			else
				GhEpisodes_SwitchTo( GH_EXPANSION_EP1 );
		}
		else if ( Q_strcmp( command, "exp_ep2" ) == 0 )
		{
			if ( GhEpisodes_GetCurrent() == GH_EXPANSION_EP2 )
				SwitchCategory( GH_CAT_EP2 );
			else
				GhEpisodes_SwitchTo( GH_EXPANSION_EP2 );
		}
		else if ( Q_strcmp( command, "gh_enable_cef_ui" ) == 0 )
		{
			engine->ClientCmd_Unrestricted( "gh_cef_ui 1\n" );
		}
		else if ( Q_strcmp( command, "gh_servers" ) == 0 )
		{
			GhServerList_Open();
		}
		else if ( Q_strcmp( command, "gh_mydemos" ) == 0 )
		{
			GhMyDemos_Open();
		}
		else if ( Q_strcmp( command, "gh_disconnect" ) == 0 )
		{
			engine->ClientCmd_Unrestricted( "gh_servers_disconnect\n" );
		}
		else if ( Q_strcmp( command, "gh_race" ) == 0 )
		{
			engine->ClientCmd_Unrestricted( "gh_servers_race\n" );
		}
		else if ( Q_strcmp( command, "OpenMainMenuDialog" ) == 0 )
		{
			OpenReturnToMainMenuDialog();
		}
		else if ( Q_strcmp( command, "ConfirmReturnToMainMenu" ) == 0 )
		{
			m_Category = GH_CAT_MAIN;
			engine->ClientCmd_Unrestricted( "disconnect\n" );
		}
		else
		{
			// Route standard GameUI dialog commands (ResumeGame, OpenNewGameDialog,
			// OpenLoadGameDialog, OpenSaveGameDialog, OpenBonusMapsDialog,
			// OpenOptionsDialog, Quit) straight through GameUI011.
			IGameUI *pGameUI = GhMenu_GetGameUI();
			if ( pGameUI )
				pGameUI->SendMainMenuCommand( command );
		}
	}

private:
	struct MenuEntry_t
	{
		bool bSpacer;
		CGhAnnivMenuButton *pButton;
	};

	int Scale( int val )
	{
		return scheme()->GetProportionalScaledValueEx( GetScheme(), val );
	}

	void ClearItems()
	{
		for ( int i = 0; i < m_Items.Count(); ++i )
		{
			if ( m_Items[i].pButton )
				m_Items[i].pButton->MarkForDeletion();
		}
		m_Items.RemoveAll();
		m_nSelectedIndex = -1;
	}

	void AddSpacer()
	{
		MenuEntry_t e;
		e.bSpacer = true;
		e.pButton = NULL;
		m_Items.AddToTail( e );
	}

	void AddButton( const char *pszName, const char *pszToken, const char *pszEn, const char *pszRu, const char *pszCmd )
	{
		wchar_t wzLabel[128];
		GhMenu_FormatLabel( pszToken, pszEn, pszRu, true, wzLabel, sizeof( wzLabel ) );

		CGhAnnivMenuButton *pBtn = new CGhAnnivMenuButton( this, pszName, wzLabel, pszCmd );
		pBtn->SetScheme( GetScheme() );
		pBtn->SetAlpha( GetAlpha() );
		pBtn->InvalidateLayout( false, true );

		MenuEntry_t e;
		e.bSpacer = false;
		e.pButton = pBtn;
		m_Items.AddToTail( e );
	}

	static int MeasureTrackedWideText( HFont font, const wchar_t *wszText, int nTrack, int nSpaceExtra )
	{
		if ( !font || !wszText || !wszText[0] )
			return 0;
		int totalW = 0;
		for ( int i = 0; wszText[i]; ++i )
		{
			totalW += surface()->GetCharacterWidth( font, wszText[i] );
			if ( wszText[i] == L' ' )
				totalW += nSpaceExtra;
			if ( wszText[i + 1] )
				totalW += nTrack;
		}
		return totalW;
	}

	int PaintBrandHeader( int nAlpha )
	{
		int screenW = 0, screenH = 0;
		surface()->GetScreenSize( screenW, screenH );
		if ( screenW <= 0 || screenH <= 0 )
			return Scale( 206 );

		const int x = Scale( 76 );
		const int titleY = Scale( 132 );
		int titleH = Scale( 28 );

		// 1. Primary wide-tracked display lockup: "GHOSTING"
		if ( m_hTitleFont )
		{
			static const wchar_t kTitle[] = L"GHOSTING";
			const int maxW = MAX( Scale( 180 ), screenW - x - Scale( 48 ) );
			int nTrack = Scale( 7 );

			int titleW = MeasureTrackedWideText( m_hTitleFont, kTitle, nTrack, 0 );
			if ( titleW > maxW )
			{
				const int rawW = MeasureTrackedWideText( m_hTitleFont, kTitle, 0, 0 );
				const int extraW = titleW - rawW;
				if ( extraW > 0 )
				{
					const float flScale = clamp( (float)( maxW - rawW ) / (float)extraW, 0.0f, 1.0f );
					nTrack = (int)( nTrack * flScale );
				}
			}

			titleH = surface()->GetFontTall( m_hTitleFont );
			const int shadowOff = MAX( 1, Scale( 2 ) );
			const int shadowA = ( 155 * nAlpha ) / 255;

			surface()->DrawSetTextFont( m_hTitleFont );
			int cx = x;
			for ( int i = 0; kTitle[i]; ++i )
			{
				const wchar_t ch = kTitle[i];
				const int cw = surface()->GetCharacterWidth( m_hTitleFont, ch );
				if ( ch != L' ' )
				{
					// Crisp drop shadow for contrast over bright 3D background maps
					surface()->DrawSetTextColor( 0, 0, 0, shadowA );
					surface()->DrawSetTextPos( cx + shadowOff, titleY + shadowOff );
					surface()->DrawUnicodeChar( ch );

					surface()->DrawSetTextColor( 255, 255, 255, nAlpha );
					surface()->DrawSetTextPos( cx, titleY );
					surface()->DrawUnicodeChar( ch );
				}
				cx += cw + ( kTitle[i + 1] ? nTrack : 0 );
			}
		}

		// 2. HEV-inspired "RENEWED" signature badge
		const int badgeY = titleY + titleH + Scale( 7 );
		int badgeH = Scale( 16 );
		if ( m_hRenewedFont )
		{
			static const wchar_t kRenewed[] = L"RENEWED";
			const int nRenewLen = 7;
			const int nRenewTrack = MAX( 1, Scale( 4 ) );
			const int renewW = MeasureTrackedWideText( m_hRenewedFont, kRenewed, nRenewTrack, 0 );
			const int renewH = surface()->GetFontTall( m_hRenewedFont );

			const int padX = MAX( 6, Scale( 8 ) );
			const int padY = MAX( 2, Scale( 3 ) );
			badgeH = renewH + padY * 2;

			const int plateX = x;
			const int plateW = renewW + padX * 2;
			const int plateRight = plateX + plateW;
			const int plateBottom = badgeY + badgeH;

			// Periodic understated sheen sweep across the RENEWED plate every 4.6s
			// (only begins gently after the initial reveal fade has settled).
			bool bSweeping = false;
			float flSweep = -1.0f;
			if ( m_bFadeComplete )
			{
				const double dSince = Plat_FloatTime() - m_dFadeCompleteTime - 1.6;
				if ( dSince >= 0.0 )
				{
					const double dPeriod = 4.6;
					const double dCycle = dSince - floor( dSince / dPeriod ) * dPeriod;
					if ( dCycle >= 0.0 && dCycle < 1.15 )
					{
						bSweeping = true;
						flSweep = (float)( dCycle / 1.15 );
					}
				}
			}

			// Dark smoked-glass tactical backdrop
			surface()->DrawSetColor( 14, 15, 18, ( 195 * nAlpha ) / 255 );
			surface()->DrawFilledRect( plateX, badgeY, plateRight, plateBottom );

			// Warm HEV amber interior gradient fading left-to-right
			surface()->DrawSetColor( 255, 148, 18, 255 );
			surface()->DrawFilledRectFade( plateX, badgeY, plateRight, plateBottom,
				(unsigned int)( ( 48 * nAlpha ) / 255 ), 0, true );

			// Animated metallic gold sheen band gliding across the plate
			if ( bSweeping )
			{
				const int halfBand = MAX( 8, plateW / 4 );
				const int sweepCenter = plateX - halfBand + (int)( flSweep * (float)( plateW + halfBand * 2 ) );
				const int leftX0 = clamp( sweepCenter - halfBand, plateX, plateRight );
				const int midX = clamp( sweepCenter, plateX, plateRight );
				const int rightX1 = clamp( sweepCenter + halfBand, plateX, plateRight );
				const unsigned int peakA = (unsigned int)( ( 44 * nAlpha ) / 255 );
				surface()->DrawSetColor( 255, 218, 128, 255 );
				if ( midX > leftX0 )
					surface()->DrawFilledRectFade( leftX0, badgeY + 1, midX, plateBottom - 1, 0, peakA, true );
				if ( rightX1 > midX )
					surface()->DrawFilledRectFade( midX, badgeY + 1, rightX1, plateBottom - 1, peakA, 0, true );
			}

			// Crisp 1px amber hairline frame + top specular lip + bottom-right corner tick
			surface()->DrawSetColor( 255, 168, 36, ( 128 * nAlpha ) / 255 );
			surface()->DrawOutlinedRect( plateX, badgeY, plateRight, plateBottom );

			const int topSheenW = MAX( 8, ( plateW * 2 ) / 5 );
			surface()->DrawSetColor( 255, 216, 120, ( 170 * nAlpha ) / 255 );
			surface()->DrawFilledRect( plateX, badgeY, plateX + topSheenW, badgeY + 1 );

			const int tickLen = MAX( 3, Scale( 4 ) );
			surface()->DrawSetColor( 255, 192, 64, ( 225 * nAlpha ) / 255 );
			surface()->DrawFilledRect( plateRight - tickLen, plateBottom - 1, plateRight, plateBottom );
			surface()->DrawFilledRect( plateRight - 1, plateBottom - tickLen, plateRight, plateBottom );

			// Wide-tracked "R E N E W E D" glyphs with per-character glint during sweep
			const int textY = badgeY + ( badgeH - renewH ) / 2;
			int cx = plateX + padX;
			surface()->DrawSetTextFont( m_hRenewedFont );
			for ( int i = 0; i < nRenewLen; ++i )
			{
				const wchar_t ch = kRenewed[i];
				const int cw = surface()->GetCharacterWidth( m_hRenewedFont, ch );

				float flBoost = 0.0f;
				if ( bSweeping )
				{
					const float flCharPos = (float)i / (float)( nRenewLen - 1 );
					const float flDist = fabs( flSweep * 1.35f - 0.175f - flCharPos );
					if ( flDist < 0.28f )
						flBoost = 1.0f - ( flDist / 0.28f );
				}

				const int r = 255;
				const int g = clamp( (int)( 188.0f + 56.0f * flBoost ), 0, 255 );
				const int b = clamp( (int)( 52.0f + 152.0f * flBoost ), 0, 255 );

				surface()->DrawSetTextColor( 0, 0, 0, ( 165 * nAlpha ) / 255 );
				surface()->DrawSetTextPos( cx + 1, textY + 1 );
				surface()->DrawUnicodeChar( ch );

				surface()->DrawSetTextColor( r, g, b, nAlpha );
				surface()->DrawSetTextPos( cx, textY );
				surface()->DrawUnicodeChar( ch );

				cx += cw + ( ( i + 1 < nRenewLen ) ? nRenewTrack : 0 );
			}
		}

		return badgeY + badgeH + Scale( 10 );
	}

	// While connected to a ghost server its buttons come first in a layout, then one spacer (owner 2026-11-29:
	// Disconnect at the top). Not connected: nothing is added.
	void AddOnlineItems( bool bRace )
	{
		if ( !m_bOnline )
			return;
		AddButton( "GhDisconnect", "#GameUI_GhDisconnect", "Disconnect",
			"\xD0\x9E\xD1\x82\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB8\xD1\x82\xD1\x8C\xD1\x81\xD1\x8F", "gh_disconnect" );
		if ( bRace && m_bRaceActive )
			AddButton( "GhRace", "#GameUI_GhJoinRace", "Join Race",
				"\xD0\x92\xD0\xBE\xD0\xB9\xD1\x82\xD0\xB8 \xD0\xB2 \xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD1\x83", "gh_race" );
		else if ( bRace )
			AddButton( "GhRace", "#GameUI_GhStartRace", "Start Race",
				"\xD0\x9D\xD0\xB0\xD1\x87\xD0\xB0\xD1\x82\xD1\x8C \xD0\xB3\xD0\xBE\xD0\xBD\xD0\xBA\xD1\x83", "gh_race" );
		AddSpacer();
	}

	void RebuildItems()
	{
		ClearItems();

		if ( m_bInGame )
		{
			// 20th Anniversary Pause Menu (uniform 22-unit row pitch matching HL2)
			AddOnlineItems( true );
			AddButton( "ResumeGame", "#GameUI_GameMenu_ResumeGame", "Resume Game",
				"\xD0\x9F\xD1\x80\xD0\xBE\xD0\xB4\xD0\xBE\xD0\xBB\xD0\xB6\xD0\xB8\xD1\x82\xD1\x8C \xD0\xB8\xD0\xB3\xD1\x80\xD1\x83", "ResumeGame" );
			AddButton( "LoadGame", "#GameUI_GameMenu_LoadGame", "Load Game",
				"\xD0\x97\xD0\xB0\xD0\xB3\xD1\x80\xD1\x83\xD0\xB7\xD0\xB8\xD1\x82\xD1\x8C \xD0\xB8\xD0\xB3\xD1\x80\xD1\x83", "OpenLoadGameDialog" );
			AddButton( "SaveGame", "#GameUI_GameMenu_SaveGame", "Save Game",
				"\xD0\xA1\xD0\xBE\xD1\x85\xD1\x80\xD0\xB0\xD0\xBD\xD0\xB8\xD1\x82\xD1\x8C \xD0\xB8\xD0\xB3\xD1\x80\xD1\x83", "OpenSaveGameDialog" );
			AddButton( "FindServers", "#GameUI_GameMenu_FindServers", "Find Servers",
				"\xD0\x9D\xD0\xB0\xD0\xB9\xD1\x82\xD0\xB8 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD1\x8B", "gh_servers" );
			AddButton( "Options", "#GameUI_GameMenu_Options", "Options",
				"\xD0\x9D\xD0\xB0\xD1\x81\xD1\x82\xD1\x80\xD0\xBE\xD0\xB9\xD0\xBA\xD0\xB8", "OpenOptionsDialog" );
			AddButton( "ReturnToMainMenu", "#GameUI_GameMenu_ReturnToMainMenu", "Return to Main Menu",
				"\xD0\x92\xD0\xB5\xD1\x80\xD0\xBD\xD1\x83\xD1\x82\xD1\x8C\xD1\x81\xD1\x8F \xD0\xB2 \xD0\xB3\xD0\xBB\xD0\xB0\xD0\xB2\xD0\xBD\xD0\xBE\xD0\xB5 \xD0\xBC\xD0\xB5\xD0\xBD\xD1\x8E", "OpenMainMenuDialog" );
			AddButton( "Quit", "#GameUI_GameMenu_Quit", "Quit",
				"\xD0\x92\xD1\x8B\xD0\xB9\xD1\x82\xD0\xB8", "Quit" );
			return;
		}

		// Main Menu categories
		if ( m_Category == GH_CAT_MAIN )
		{
			AddOnlineItems( false );
			if ( m_Avail.bHl2 )
				AddButton( "Main_HL2", "#GameUI_HalfLife2", "Half-Life 2", "Half-Life 2", "exp_hl2" );
			if ( m_Avail.bEp1 )
				AddButton( "Main_EP1", "#GameUI_HalfLife2EpisodeOne", "HL2: Episode One", "HL2: Episode One", "exp_ep1" );
			if ( m_Avail.bEp2 )
				AddButton( "Main_EP2", "#GameUI_HalfLife2EpisodeTwo", "HL2: Episode Two", "HL2: Episode Two", "exp_ep2" );

			AddSpacer();
			AddButton( "Main_Servers", "#GameUI_GameMenu_FindServers", "Find Servers",
				"\xD0\x9D\xD0\xB0\xD0\xB9\xD1\x82\xD0\xB8 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD1\x8B", "gh_servers" );
			AddButton( "Main_MyDemos", "#GameUI_GhMyDemos", "My Demos",
				"\xD0\x9C\xD0\xBE\xD0\xB8 \xD0\xB4\xD0\xB5\xD0\xBC\xD0\xBE", "gh_mydemos" );
			AddButton( "Main_Extras", "#GameUI_Extras", "Extras",
				"\xD0\x94\xD0\xBE\xD0\xBF. \xD0\xBC\xD0\xB0\xD1\x82\xD0\xB5\xD1\x80\xD0\xB8\xD0\xB0\xD0\xBB\xD1\x8B", "cat_extras" );
			AddButton( "Main_Options", "#GameUI_GameMenu_Options", "Options",
				"\xD0\x9D\xD0\xB0\xD1\x81\xD1\x82\xD1\x80\xD0\xBE\xD0\xB9\xD0\xBA\xD0\xB8", "OpenOptionsDialog" );
			AddButton( "Main_Quit", "#GameUI_GameMenu_Quit", "Quit",
				"\xD0\x92\xD1\x8B\xD0\xB9\xD1\x82\xD0\xB8", "Quit" );
		}
		else if ( m_Category == GH_CAT_HL2 || m_Category == GH_CAT_EPISODIC || m_Category == GH_CAT_EP2 )
		{
			AddOnlineItems( false );
			AddButton( "Sub_NewGame", "#GameUI_GameMenu_NewGame", "New Game",
				"\xD0\x9D\xD0\xBE\xD0\xB2\xD0\xB0\xD1\x8F \xD0\xB8\xD0\xB3\xD1\x80\xD0\xB0", "OpenNewGameDialog" );
			AddButton( "Sub_LoadGame", "#GameUI_GameMenu_LoadGame", "Load Game",
				"\xD0\x97\xD0\xB0\xD0\xB3\xD1\x80\xD1\x83\xD0\xB7\xD0\xB8\xD1\x82\xD1\x8C \xD0\xB8\xD0\xB3\xD1\x80\xD1\x83", "OpenLoadGameDialog" );
			AddButton( "Sub_Servers", "#GameUI_GameMenu_FindServers", "Find Servers",
				"\xD0\x9D\xD0\xB0\xD0\xB9\xD1\x82\xD0\xB8 \xD1\x81\xD0\xB5\xD1\x80\xD0\xB2\xD0\xB5\xD1\x80\xD1\x8B", "gh_servers" );
			AddSpacer();
			AddButton( "Sub_Options", "#GameUI_GameMenu_Options", "Options",
				"\xD0\x9D\xD0\xB0\xD1\x81\xD1\x82\xD1\x80\xD0\xBE\xD0\xB9\xD0\xBA\xD0\xB8", "OpenOptionsDialog" );
			AddButton( "Sub_Back", "#GameUI_Back", "Back",
				"\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4", "cat_main" );
		}
		else if ( m_Category == GH_CAT_EXTRAS )
		{
			AddButton( "Extras_Bonus", "#GameUI_GameMenu_BonusMaps", "Bonus Maps",
				"\xD0\x94\xD0\xBE\xD0\xBF\xD0\xBE\xD0\xBB\xD0\xBD\xD0\xB8\xD1\x82\xD0\xB5\xD0\xBB\xD1\x8C\xD0\xBD\xD1\x8B\xD0\xB5 \xD0\xBA\xD0\xB0\xD1\x80\xD1\x82\xD1\x8B", "OpenBonusMapsDialog" );
			AddSpacer();
			AddButton( "Extras_Back", "#GameUI_Back", "Back",
				"\xD0\x9D\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4", "cat_main" );
		}
	}

	void LayoutItems()
	{
		int screenW = 0, screenH = 0;
		surface()->GetScreenSize( screenW, screenH );
		if ( screenW <= 0 || screenH <= 0 )
			return;

		const int x = Scale( 76 );
		// Tighter than the stock MainMenu.MenuItemHeight 22 (owner 2026-12-08); MenuLarge is 12 tall.
		const int itemH = Scale( 16 );
		const int spacerH = Scale( 16 );
		const int bottomMargin = Scale( 32 );

		// Compute total stack height first so we never clip off the bottom edge.
		int totalH = 0;
		for ( int i = 0; i < m_Items.Count(); ++i )
		{
			if ( m_Items[i].bSpacer )
				totalH += spacerH;
			else if ( m_Items[i].pButton )
				totalH += itemH;
		}

		int y = Scale( 240 );
		if ( y + totalH > screenH - bottomMargin )
			y = MAX( Scale( 216 ), screenH - bottomMargin - totalH );

		for ( int i = 0; i < m_Items.Count(); ++i )
		{
			if ( m_Items[i].bSpacer )
			{
				y += spacerH;
				continue;
			}
			CGhAnnivMenuButton *pBtn = m_Items[i].pButton;
			if ( !pBtn )
				continue;
			int tw = 0, th = 0;
			pBtn->MeasureText( tw, th );
			const int itemW = MIN( screenW - x - Scale( 24 ), tw + Scale( 24 ) );
			pBtn->SetBounds( x, y, itemW, itemH );
			y += itemH;
		}

		// The link marks: in the stack's column, inside the margin under it.
		const int iconSize = Scale( 13 );
		for ( int i = 0; i < ARRAYSIZE( m_pSocial ); ++i )
			m_pSocial[i]->SetBounds( x + i * ( iconSize + Scale( 8 ) ), screenH - bottomMargin + ( bottomMargin - iconSize ) / 2, iconSize, iconSize );

		// Bottom-left "HLSR UI" button right beside the Discord/GitHub icons to re-enable CEF UI.
		if ( m_pCefToggleBtn )
		{
			const int cefH = Scale( 20 );
			const int cefX = Scale( 14 );
			const int cefW = ( x - cefX - Scale( 10 ) > Scale( 64 ) ) ? ( x - cefX - Scale( 10 ) ) : Scale( 64 );
			const int cefY = screenH - bottomMargin + ( bottomMargin - cefH ) / 2;
			m_pCefToggleBtn->SetBounds( cefX, cefY, cefW, cefH );
			m_pCefToggleBtn->SetVisible( true );
		}
	}

	void MoveSelection( int delta )
	{
		if ( m_Items.Count() == 0 )
			return;

		int idx = m_nSelectedIndex;
		for ( int step = 0; step < m_Items.Count(); ++step )
		{
			idx = ( idx + delta + m_Items.Count() ) % m_Items.Count();
			if ( !m_Items[idx].bSpacer && m_Items[idx].pButton )
			{
				if ( m_nSelectedIndex >= 0 && m_nSelectedIndex < m_Items.Count() && m_Items[m_nSelectedIndex].pButton )
					m_Items[m_nSelectedIndex].pButton->SetKeyboardSelected( false );
				m_nSelectedIndex = idx;
				m_Items[idx].pButton->SetKeyboardSelected( true );
				surface()->PlaySound( "UI/buttonrollover.wav" );
				break;
			}
		}
	}

	void SyncChildAlpha( int nAlpha )
	{
		SetAlpha( nAlpha );
		for ( int i = 0; i < m_Items.Count(); ++i )
		{
			if ( m_Items[i].pButton )
				m_Items[i].pButton->SetAlpha( nAlpha );
		}
		for ( int i = 0; i < ARRAYSIZE( m_pSocial ); ++i )
			m_pSocial[i]->SetAlpha( nAlpha );
		if ( m_pCefToggleBtn )
			m_pCefToggleBtn->SetAlpha( nAlpha );
	}

	void ResetFade( float flDuration )
	{
		m_flFadeProgress = 0.0f;
		m_flFadeDuration = flDuration;
		m_dLastFadeTime = 0.0;
		m_bFadeComplete = false;
		SyncChildAlpha( 0 );
	}

	void HideAndResetFade()
	{
		m_bWasUiVisible = false;
		ResetFade( 0.25f );
		if ( IsVisible() )
			SetVisible( false );
	}

	void UpdateStartupGate()
	{
		const double dNow = Plat_FloatTime();
		const double dt = ( m_dLastGateTime > 0.0 ) ? clamp( dNow - m_dLastGateTime, 0.0, 0.033 ) : 0.0;
		m_dLastGateTime = dNow;

		if ( m_bStartupReleased )
		{
			m_bBgMapLoaded = true;
			return;
		}

		// Direct launch into a playable level (+map) bypasses the menu startup gate.
		if ( engine->IsInGame() && !engine->IsLevelMainMenuBackground() )
		{
			m_bBgMapLoaded = true;
			m_bStartupReleased = true;
			m_bFirstReveal = false;
			return;
		}

		if ( engine->IsInGame() && engine->IsLevelMainMenuBackground() && !engine->IsDrawingLoadingImage() )
		{
			// 3D background map is up; let the backdrop dim & CBasePanel's 2D->3D crossfade
			// settle smoothly before revealing the logo and menu items together.
			m_bBgMapLoaded = true;
			m_flNoMapFallbackAccum = 0.0;
			m_flBgReadyAccum += dt;
			++m_nBgReadyFrames;
			if ( m_flBgReadyAccum >= 0.45 && m_nBgReadyFrames >= 8 )
				m_bStartupReleased = true;
			return;
		}

		// Fallback for launches with no background map (e.g. -nobackgroundlevel):
		// require sustained continuous non-loading frames so we never flash before startupmenu fires.
		if ( !engine->IsInGame() && !engine->IsDrawingLoadingImage() && GhMenu_GameUIVisible() )
		{
			m_flBgReadyAccum = 0.0;
			m_nBgReadyFrames = 0;
			m_flNoMapFallbackAccum += dt;
			if ( m_flNoMapFallbackAccum >= 0.55 )
			{
				m_bBgMapLoaded = true;
				m_bStartupReleased = true;
			}
			return;
		}

		m_flBgReadyAccum = 0.0;
		m_nBgReadyFrames = 0;
		m_flNoMapFallbackAccum = 0.0;
	}

	void UpdateBoundsAndVisibility()
	{
		UpdateStartupGate();

		int sw = 0, sh = 0;
		surface()->GetScreenSize( sw, sh );
		if ( sw != m_nLastScreenW || sh != m_nLastScreenH )
		{
			m_nLastScreenW = sw;
			m_nLastScreenH = sh;
			SetBounds( 0, 0, sw, sh );
			LayoutItems();
		}

		const bool bShow = gh_new_ui.GetBool()
			&& m_bStartupReleased
			&& GhMenu_GameUIVisible()
			&& !engine->IsDrawingLoadingImage();

		if ( !bShow )
		{
			HideAndResetFade();
			return;
		}

		if ( !m_bWasUiVisible )
		{
			m_bWasUiVisible = true;
			const float flDur = m_bFirstReveal ? 0.45f : 0.25f;
			m_bFirstReveal = false;
			LayoutItems();
			ResetFade( flDur );
			SetVisible( true );
		}
		else if ( !IsVisible() )
		{
			SetVisible( true );
		}
	}

	void OpenReturnToMainMenuDialog()
	{
		if ( m_hConfirmMainMenu.Get() )
		{
			m_hConfirmMainMenu->MoveToFront();
			m_hConfirmMainMenu->Activate();
			return;
		}

		wchar_t wzTitle[128], wzBody[256], wzOk[64], wzCancel[64];
		GhMenu_FormatLabel( "#GameUI_ConfirmMainMenu_Title", "RETURN TO MAIN MENU",
			"\xD0\x92\xD0\x95\xD0\xA0\xD0\x9D\xD0\xA3\xD0\xA2\xD0\xAC\xD0\xA1\xD0\xAF \xD0\x92 \xD0\x93\xD0\x9B\xD0\x90\xD0\x92\xD0\x9D\xD0\x9E\xD0\x95 \xD0\x9C\xD0\x95\xD0\x9D\xD0\xAE",
			true, wzTitle, sizeof( wzTitle ) );
		GhMenu_FormatLabel( "#GameUI_MainMenuWarning",
			"Are you sure?\nAll unsaved progress will be lost.",
			"\xD0\x92\xD1\x8B \xD1\x83\xD0\xB2\xD0\xB5\xD1\x80\xD0\xB5\xD0\xBD\xD1\x8B?\n\xD0\x9D\xD0\xB5\xD1\x81\xD0\xBE\xD1\x85\xD1\x80\xD0\xB0\xD0\xBD\xD0\xB5\xD0\xBD\xD0\xBD\xD1\x8B\xD0\xB9 \xD0\xBF\xD1\x80\xD0\xBE\xD0\xB3\xD1\x80\xD0\xB5\xD1\x81\xD1\x81 \xD0\xB1\xD1\x83\xD0\xB4\xD0\xB5\xD1\x82 \xD1\x83\xD1\x82\xD0\xB5\xD1\x80\xD1\x8F\xD0\xBD.",
			false, wzBody, sizeof( wzBody ) );
		GhMenu_FormatLabel( "#GameUI_OK", "OK", "\xD0\x9E\xD0\x9A", false, wzOk, sizeof( wzOk ) );
		GhMenu_FormatLabel( "#GameUI_Cancel", "Cancel", "\xD0\x9E\xD1\x82\xD0\xBC\xD0\xB5\xD0\xBD\xD0\xB0", false, wzCancel, sizeof( wzCancel ) );

		QueryBox *pBox = new CGhConfirmQueryBox( wzTitle, wzBody );
		pBox->SetParent( enginevgui->GetPanel( PANEL_GAMEUIDLL ) );
		pBox->SetProportional( false );
		pBox->SetScheme( scheme()->LoadSchemeFromFile( "resource/SourceScheme.res", "SourceScheme" ) );
		pBox->SetOKButtonText( wzOk );
		pBox->SetCancelButtonText( wzCancel );
		pBox->SetOKCommand( new KeyValues( "Command", "command", "ConfirmReturnToMainMenu" ) );
		pBox->AddActionSignalTarget( this );
		pBox->SetZPos( 100 );
		pBox->DoModal();
		pBox->InvalidateLayout( true, true );
		pBox->MoveToCenterOfScreen();
		m_hConfirmMainMenu = pBox;
	}

	GhMenuCategory_t m_Category;
	GhEpisodeAvailability_t m_Avail;
	bool m_bInGame;
	bool m_bOnline;
	bool m_bRaceActive;
	bool m_bWasUiVisible;
	bool m_bStartupReleased;
	bool m_bBgMapLoaded;
	bool m_bFirstReveal;
	bool m_bFadeComplete;
	int m_nSelectedIndex;
	float m_flFadeProgress;
	float m_flFadeDuration;
	double m_dLastFadeTime;
	double m_dFadeCompleteTime;
	double m_dLastGateTime;
	double m_flBgReadyAccum;
	double m_flNoMapFallbackAccum;
	int m_nBgReadyFrames;
	double m_flNextEpisodeScan;

	HFont m_hTitleFont;
	HFont m_hRenewedFont;
	HFont m_hSubtitleFont;
	Color m_ColSubtitle;

	int m_nLastScreenW;
	int m_nLastScreenH;

	CUtlVector<MenuEntry_t> m_Items;
	CGhSocialIcon *m_pSocial[2];	// Discord, GitHub
	CGhAnnivMenuButton *m_pCefToggleBtn;
	DHANDLE<QueryBox> m_hConfirmMainMenu;
};

//-----------------------------------------------------------------------------
// Shared main menu / loading background dim scrim painter
//-----------------------------------------------------------------------------
static void GhMenu_PaintDimScrim( int w, int h, float flWeight = 1.0f )
{
	const float flDim = gh_menu_dim.GetFloat() * clamp( flWeight, 0.0f, 1.0f );
	if ( flDim <= 0.001f || w <= 0 || h <= 0 )
		return;

	// Gentle uniform dim + smooth left-side vignette for crisp white text over bright maps/loading splashes.
	const int baseA = clamp( (int)( 65.0f * flDim ), 0, 210 );
	const int leftA = clamp( (int)( 110.0f * flDim ), 0, 230 );

	if ( baseA > 0 )
	{
		surface()->DrawSetColor( 0, 0, 0, baseA );
		surface()->DrawFilledRect( 0, 0, w, h );
	}
	if ( leftA > 0 )
	{
		surface()->DrawSetColor( 0, 0, 0, 255 );
		surface()->DrawFilledRectFade( 0, 0, ( w * 55 ) / 100, h, (unsigned int)leftA, 0, true );
	}
}

//-----------------------------------------------------------------------------
// Main Menu & Loading background dimming scrim (child of BaseGameUIPanel at
// zpos -10). Renders strictly above both the 3D background map and CBasePanel's
// 2D loading splash / 2D->3D crossfade, and strictly underneath the menu items,
// LoadingDialog, and all GameUI dialogs - zero bright flash at any stage.
//-----------------------------------------------------------------------------
class CGhMainMenuBackdrop : public Panel
{
	DECLARE_CLASS_SIMPLE( CGhMainMenuBackdrop, Panel );
public:
	CGhMainMenuBackdrop( VPANEL parent )
		: BaseClass( NULL, "GhMainMenuBackdrop" )
		, m_nLastW( 0 )
		, m_nLastH( 0 )
		, m_bReadyForDim( false )
		, m_flDimWeight( 0.0f )
		, m_dLastPaintTime( 0.0 )
	{
		SetParent( parent );
		SetPaintBackgroundEnabled( false );
		SetPaintBorderEnabled( false );
		SetKeyBoardInputEnabled( false );
		SetMouseInputEnabled( false );
		SetZPos( -10 );
		SetVisible( false );
		UpdateState();
	}

	void SetReadyForDim( bool bReady ) { m_bReadyForDim = bReady; }

	bool ShouldShow() const
	{
		if ( !gh_new_ui.GetBool() || gh_menu_dim.GetFloat() <= 0.001f || !GhMenu_GameUIVisible() )
			return false;

		return !engine->IsInGame()
			|| engine->IsLevelMainMenuBackground()
			|| engine->IsDrawingLoadingImage();
	}

	float TargetWeight() const
	{
		if ( !m_bReadyForDim || !ShouldShow() )
			return 0.0f;
		return 1.0f;
	}

	void UpdateState()
	{
		int sw = 0, sh = 0;
		surface()->GetScreenSize( sw, sh );
		if ( sw != m_nLastW || sh != m_nLastH )
		{
			m_nLastW = sw;
			m_nLastH = sh;
			SetBounds( 0, 0, sw, sh );
		}

		// Reset immediately when entering gameplay or disabling dim/new UI.
		if ( !gh_new_ui.GetBool() || gh_menu_dim.GetFloat() <= 0.001f || !GhMenu_GameUIVisible() )
		{
			m_flDimWeight = 0.0f;
			m_dLastPaintTime = 0.0;
		}

		const bool bShow = ( TargetWeight() > 0.001f ) || ( m_flDimWeight > 0.001f );
		if ( IsVisible() != bShow )
		{
			SetVisible( bShow );
			if ( !bShow )
				m_dLastPaintTime = 0.0;
		}
	}

	virtual void OnThink()
	{
		BaseClass::OnThink();
		UpdateState();
	}

	virtual void Paint()
	{
		const float flTarget = TargetWeight();
		const double dNow = Plat_FloatTime();
		if ( m_dLastPaintTime <= 0.0 )
		{
			m_dLastPaintTime = dNow;
		}
		else
		{
			// Frame-clamped dt keeps the ramp silky-smooth even across loading hitches.
			const double dt = clamp( dNow - m_dLastPaintTime, 0.0, 0.033 );
			m_dLastPaintTime = dNow;
			if ( m_flDimWeight < flTarget )
			{
				const float step = (float)( dt / 0.65 );
				m_flDimWeight = MIN( flTarget, m_flDimWeight + step );
			}
			else if ( m_flDimWeight > flTarget )
			{
				const float step = (float)( dt / 0.25 );
				m_flDimWeight = MAX( flTarget, m_flDimWeight - step );
			}
		}

		if ( m_flDimWeight <= 0.001f )
			return;

		const float t = clamp( m_flDimWeight, 0.0f, 1.0f );
		const float flEased = t * t * ( 3.0f - 2.0f * t );

		int w = 0, h = 0;
		GetSize( w, h );
		GhMenu_PaintDimScrim( w, h, flEased );
	}

private:
	int m_nLastW;
	int m_nLastH;
	bool m_bReadyForDim;
	float m_flDimWeight;
	double m_dLastPaintTime;
};

//-----------------------------------------------------------------------------
// Lifecycle system
//-----------------------------------------------------------------------------
static DHANDLE<CGhMainMenuPanel> s_hMainMenu;
static DHANDLE<CGhMainMenuBackdrop> s_hMainMenuBackdrop;
static bool s_bOverrideInstalled = false;

static VPANEL GhMenu_FindBasePanel( VPANEL root )
{
	if ( !root )
		return 0;
	for ( int i = 0; i < ipanel()->GetChildCount( root ); ++i )
	{
		VPANEL child = ipanel()->GetChild( root, i );
		const char *pszClass = ipanel()->GetClassName( child );
		const char *pszName = ipanel()->GetName( child );
		if ( ( pszClass && Q_strcmp( pszClass, "CBasePanel" ) == 0 )
			|| ( pszName && Q_strcmp( pszName, "BaseGameUIPanel" ) == 0 ) )
		{
			return child;
		}
	}
	return root;
}

static void GhMainMenu_SyncOverride()
{
	if ( !enginevgui || !surface() || !ipanel() )
		return;

	VPANEL root = enginevgui->GetPanel( PANEL_GAMEUIDLL );
	VPANEL base = root ? GhMenu_FindBasePanel( root ) : 0;
	IGameUI *pGameUI = GhMenu_GetGameUI();

	// VGUI main menu is replaced permanently by CEF/WebView UI when active.
	if ( GhCefUi_IsWantActive() )
	{
		s_bOverrideInstalled = false;
		if ( s_hMainMenu.Get() )
		{
			ivgui()->RemoveTickSignal( s_hMainMenu->GetVPanel() );
			s_hMainMenu->SetVisible( false );
			s_hMainMenu->MarkForDeletion();
			s_hMainMenu = NULL;
		}
		if ( s_hMainMenuBackdrop.Get() )
		{
			s_hMainMenuBackdrop->SetVisible( false );
			s_hMainMenuBackdrop->MarkForDeletion();
			s_hMainMenuBackdrop = NULL;
		}

		GhCefUi_SyncOverride( pGameUI, base, GhMenu_GameUIVisible() );
		return;
	}

	GhCefUi_SyncOverride( pGameUI, base, false );

	const bool bWant = gh_new_ui.GetBool();
	if ( bWant )
	{
		GhMenu_LoadLocalization();

		if ( base && !s_hMainMenuBackdrop.Get() )
			s_hMainMenuBackdrop = new CGhMainMenuBackdrop( base );

		if ( pGameUI )
		{
			if ( base && !s_hMainMenu.Get() )
				s_hMainMenu = new CGhMainMenuPanel( base );

			if ( !s_bOverrideInstalled && s_hMainMenu.Get() )
			{
				pGameUI->SetMainMenuOverride( s_hMainMenu->GetVPanel() );
				s_bOverrideInstalled = true;
			}
			if ( s_hMainMenu.Get() )
				s_hMainMenu->UpdateFrame();
		}

		if ( s_hMainMenuBackdrop.Get() )
		{
			const bool bBackdropReady = s_hMainMenu.Get() ? s_hMainMenu->IsBackdropReady() : false;
			s_hMainMenuBackdrop->SetReadyForDim( bBackdropReady );
			s_hMainMenuBackdrop->UpdateState();
		}
	}
	else
	{
		if ( s_bOverrideInstalled )
		{
			if ( pGameUI )
				pGameUI->SetMainMenuOverride( NULL );
			s_bOverrideInstalled = false;
		}
		if ( s_hMainMenu.Get() && s_hMainMenu->IsVisible() )
			s_hMainMenu->SetVisible( false );
		if ( s_hMainMenuBackdrop.Get() && s_hMainMenuBackdrop->IsVisible() )
			s_hMainMenuBackdrop->SetVisible( false );
	}
}

bool GhMainMenu_IsActive()
{
	if ( GhCefUi_IsActive() )
		return true;
	return gh_new_ui.GetBool() && s_bOverrideInstalled && s_hMainMenu.Get() != NULL;
}

bool GhMainMenu_IsSettled()
{
	if ( GhCefUi_IsActive() )
		return true;
	if ( !gh_new_ui.GetBool() )
		return true;
	return s_hMainMenu.Get() != NULL && s_hMainMenu->IsRevealComplete();
}

void GhMainMenu_SwitchCategory( const char *pszCategory )
{
	if ( s_hMainMenu.Get() )
		s_hMainMenu->SetCategoryByName( pszCategory );
}

#ifdef WIN32
//-----------------------------------------------------------------------------
// Win32 GDI font unification fix for Source SDK 2013 vguimatsurface.dll:
// In CWin32Font::GetCharRGBA(), Valve's 2013 vguimatsurface.dll renders
// antialiased ASCII glyphs (ch <= 0xFF) via GDI32!GetGlyphOutlineA with
// GGO_GRAY8_BITMAP, which produces true straight-alpha (255,255,255,A) 65-level
// grayscale antialiasing matching Linux FreeType (and stays smooth even when
// ClearType/RDP font smoothing is off).
//
// However, CWin32Font allocates glyph texture widths from GetCharABCWidthsW(),
// whose hinted GDI abcB is 1-2 px narrower than GetGlyphOutlineA's unhinted
// gmBlackBoxX on modern faces like GorDIN — clipping the right edge of 'o',
// 'd', 'n', 'u', 'U', '0', etc. Falling back to ExtTextOutW avoided clipping
// but double-premultiplied RGB by alpha (rgba = gray,gray,gray,gray -> alpha^2)
// and dropped to 1-bit monochrome without ClearType, making Windows fonts look
// thin and jagged compared to Linux.
//
// Fix: hook vguimatsurface.dll's IAT entry for GDI32!GetCharABCWidthsW so that
// for antialiased GorDIN faces (ch <= 0xFF), ABC widths match GGO_GRAY8_BITMAP's
// exact GLYPHMETRICS (gmptGlyphOrigin.x / gmBlackBoxX / gmCellIncX). That gives
// Windows the exact same smooth, full-weight straight-alpha rendering as Linux
// with zero right-edge glyph clipping.
//-----------------------------------------------------------------------------
typedef BOOL (WINAPI *GhGetCharABCWidthsWFn)( HDC, UINT, UINT, LPABC );

static GhGetCharABCWidthsWFn *s_ppIatGetCharABCWidthsW = NULL;
static GhGetCharABCWidthsWFn s_pOrigGetCharABCWidthsW = NULL;

static BOOL WINAPI GhHook_GetCharABCWidthsW( HDC hdc, UINT uFirst, UINT uLast, LPABC lpabc )
{
	if ( !s_pOrigGetCharABCWidthsW )
		return FALSE;

	BOOL bOk = s_pOrigGetCharABCWidthsW( hdc, uFirst, uLast, lpabc );
	if ( !bOk || !hdc || !lpabc || uFirst > uLast )
		return bOk;

	HGDIOBJ hCurFont = GetCurrentObject( hdc, OBJ_FONT );
	LOGFONTA lf;
	Q_memset( &lf, 0, sizeof( lf ) );
	if ( !hCurFont || GetObjectA( hCurFont, sizeof( lf ), &lf ) != sizeof( lf ) )
		return bOk;
	if ( Q_strnicmp( lf.lfFaceName, "GorDIN", 6 ) != 0 )
		return bOk;
	if ( lf.lfQuality == NONANTIALIASED_QUALITY )
		return bOk;

	static const MAT2 kIdentityMat2 = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
	for ( UINT ch = uFirst; ch <= uLast; ++ch )
	{
		if ( ch > 0xFF )
			break;
		GLYPHMETRICS gm;
		Q_memset( &gm, 0, sizeof( gm ) );
		if ( GetGlyphOutlineW( hdc, ch, GGO_GRAY8_BITMAP, &gm, 0, NULL, &kIdentityMat2 ) != GDI_ERROR
			&& gm.gmBlackBoxX > 0 )
		{
			ABC &abc = lpabc[ch - uFirst];
			const int gA = gm.gmptGlyphOrigin.x;
			const int gB = (int)gm.gmBlackBoxX;
			const int gInc = (int)gm.gmCellIncX;
			abc.abcA = gA;
			abc.abcB = (UINT)gB;
			abc.abcC = gInc - gA - gB;
		}
	}
	return bOk;
}

static bool GhWin32FontFix_Install()
{
	if ( s_ppIatGetCharABCWidthsW )
		return false;

	HMODULE hMod = GetModuleHandleA( "vguimatsurface.dll" );
	if ( !hMod )
		return false;

	BYTE *pBase = reinterpret_cast<BYTE *>( hMod );
	IMAGE_DOS_HEADER *pDos = reinterpret_cast<IMAGE_DOS_HEADER *>( pBase );
	if ( pDos->e_magic != IMAGE_DOS_SIGNATURE )
		return false;
	IMAGE_NT_HEADERS *pNt = reinterpret_cast<IMAGE_NT_HEADERS *>( pBase + pDos->e_lfanew );
	if ( pNt->Signature != IMAGE_NT_SIGNATURE )
		return false;

	IMAGE_DATA_DIRECTORY &impDir = pNt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if ( !impDir.VirtualAddress || !impDir.Size )
		return false;

	IMAGE_IMPORT_DESCRIPTOR *pImp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>( pBase + impDir.VirtualAddress );
	for ( ; pImp->Name; ++pImp )
	{
		const char *pszDll = reinterpret_cast<const char *>( pBase + pImp->Name );
		if ( Q_stricmp( pszDll, "GDI32.dll" ) != 0 )
			continue;

		// Without the name table the bound thunks hold addresses, not name offsets: nothing to look up by name.
		if ( !pImp->OriginalFirstThunk )
			return false;
		IMAGE_THUNK_DATA *pOrigThunk = reinterpret_cast<IMAGE_THUNK_DATA *>( pBase + pImp->OriginalFirstThunk );
		IMAGE_THUNK_DATA *pFirstThunk = reinterpret_cast<IMAGE_THUNK_DATA *>( pBase + pImp->FirstThunk );
		for ( ; pOrigThunk->u1.AddressOfData; ++pOrigThunk, ++pFirstThunk )
		{
			if ( IMAGE_SNAP_BY_ORDINAL( pOrigThunk->u1.Ordinal ) )
				continue;
			IMAGE_IMPORT_BY_NAME *pByName = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(
				pBase + pOrigThunk->u1.AddressOfData );
			if ( Q_strcmp( reinterpret_cast<const char *>( pByName->Name ), "GetCharABCWidthsW" ) != 0 )
				continue;

			GhGetCharABCWidthsWFn *ppSlot = reinterpret_cast<GhGetCharABCWidthsWFn *>( &pFirstThunk->u1.Function );
			DWORD dwOldProt = 0;
			if ( !VirtualProtect( ppSlot, sizeof( *ppSlot ), PAGE_READWRITE, &dwOldProt ) )
				return false;
			s_pOrigGetCharABCWidthsW = *ppSlot;
			*ppSlot = &GhHook_GetCharABCWidthsW;
			VirtualProtect( ppSlot, sizeof( *ppSlot ), dwOldProt, &dwOldProt );
			s_ppIatGetCharABCWidthsW = ppSlot;
			return true;
		}
	}
	return false;
}

static void GhWin32FontFix_Shutdown()
{
	if ( s_ppIatGetCharABCWidthsW && s_pOrigGetCharABCWidthsW )
	{
		DWORD dwOldProt = 0;
		if ( VirtualProtect( s_ppIatGetCharABCWidthsW, sizeof( *s_ppIatGetCharABCWidthsW ), PAGE_READWRITE, &dwOldProt ) )
		{
			if ( *s_ppIatGetCharABCWidthsW == &GhHook_GetCharABCWidthsW )
				*s_ppIatGetCharABCWidthsW = s_pOrigGetCharABCWidthsW;
			VirtualProtect( s_ppIatGetCharABCWidthsW, sizeof( *s_ppIatGetCharABCWidthsW ), dwOldProt, &dwOldProt );
		}
		s_ppIatGetCharABCWidthsW = NULL;
		s_pOrigGetCharABCWidthsW = NULL;
	}
}
#endif // WIN32

class CGhMainMenuSystem : public CAutoGameSystemPerFrame
{
public:
	CGhMainMenuSystem() : CAutoGameSystemPerFrame( "CGhMainMenuSystem" ) {}

	virtual bool Init()
	{
		s_bMenuShutdown = false;
#ifdef WIN32
		if ( GhWin32FontFix_Install() )
		{
			if ( surface() )
				surface()->ResetFontCaches();
			if ( scheme() )
				scheme()->ReloadFonts();
		}
#endif
		GhMenu_LoadLocalization();
		GhMainMenu_SyncOverride();
		return true;
	}

	virtual void Update( float frametime )
	{
		(void)frametime;
		GhEpisodes_Think();
		GhMainMenu_SyncOverride();
	}

	virtual void Shutdown()
	{
		s_bMenuShutdown = true;	// first: see GhMenu_GameUIVisible
		GhCefUi_Shutdown( GhMenu_GetGameUI() );
		if ( s_bOverrideInstalled )
		{
			if ( IGameUI *pGameUI = GhMenu_GetGameUI() )
				pGameUI->SetMainMenuOverride( NULL );
			s_bOverrideInstalled = false;
		}
		if ( s_hMainMenu.Get() )
		{
			ivgui()->RemoveTickSignal( s_hMainMenu->GetVPanel() );	// no tick between this mark and the deletion
			s_hMainMenu->MarkForDeletion();
			s_hMainMenu = NULL;
		}
		if ( s_hMainMenuBackdrop.Get() )
		{
			s_hMainMenuBackdrop->MarkForDeletion();
			s_hMainMenuBackdrop = NULL;
		}
#ifdef WIN32
		GhWin32FontFix_Shutdown();
#endif
	}
};

static CGhMainMenuSystem s_GhMainMenuSystem;
