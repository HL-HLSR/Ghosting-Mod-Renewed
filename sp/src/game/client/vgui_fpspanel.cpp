//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=====================================================================================//

#include "cbase.h"
#include "ifpspanel.h"
#include <vgui_controls/Panel.h>
#include "view.h"
#include <vgui/IVGui.h>
#include "VGuiMatSurface/IMatSystemSurface.h"
#include <vgui_controls/Controls.h>
#include <vgui/ISurface.h>
#include <vgui/IScheme.h>
#include <vgui/IPanel.h>
#include "materialsystem/imaterialsystemhardwareconfig.h"
#include "filesystem.h"
#include "../common/xbox/xboxstubs.h"
#include "steam/steam_api.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

static ConVar cl_showfps( "cl_showfps", "0", 0, "Draw fps meter at top of screen (1 = fps, 2 = smooth fps)" );
static ConVar cl_showpos( "cl_showpos", "0", 0, "Draw current position at top of screen" );
static ConVar cl_showbattery( "cl_showbattery", "0", 0, "Draw current battery level at top of screen when on battery power" );

//-----------------------------------------------------------------------------
// Live font control for the cl_showfps and cl_showpos readouts.
//
// Both are drawn by this one panel, which takes its font from the ENGINE's
// scheme ("DefaultFixedOutline") - that is why the only way to restyle them
// used to be editing platform/resource/sourceschemebase.res and restarting.
// These cvars build their own fonts at runtime instead, one handle per distinct
// setting (see GhFps_FindOrBuildFont). An empty face name falls back to the
// scheme font, so the stock look is always one `gh_showfps_font ""` away.
//-----------------------------------------------------------------------------
static bool g_bGhFpsFontsDirty = true;
static void GhFpsFont_Changed( IConVar *var, const char *pOldValue, float flOldValue )
{
	g_bGhFpsFontsDirty = true;
}

// One handle per distinct face/size/weight/flags, never re-pointed at another
// glyph set once built. vguimatsurface caches rendered glyphs per (HFont,
// character) and only drops them on a full font reset, so re-glyphing one
// handle in place drew every already-cached character from its OLD bitmap -
// a 12 px digit stretched into a 28 px quad - next to new ones drawn right.
// vgui has no DestroyFont, but only settings someone actually tried get a
// handle, so this stays a handful of entries.
struct GhFpsFontSlot_t
{
	char			szFace[32];		// LF_FACESIZE, see UpdateFonts
	int				tall;
	int				weight;
	int				flags;
	vgui::HFont		hFont;
	bool			bUsable;
};
static CUtlVector< GhFpsFontSlot_t > s_GhFpsFontSlots;

static int GhFps_FindOrBuildFont( const char *pFace, int tall, int weight, int flags )
{
	for ( int i = 0; i < s_GhFpsFontSlots.Count(); i++ )
	{
		GhFpsFontSlot_t &s = s_GhFpsFontSlots[i];
		if ( s.tall != tall || s.weight != weight || s.flags != flags || Q_stricmp( s.szFace, pFace ) )
			continue;
		// Same settings, so re-glyphing cannot leave stale glyphs: needed when a
		// font reset (resolution change) emptied the handle, and to retry a face
		// that failed before - that handle never drew anything.
		if ( !s.bUsable || vgui::surface()->GetFontTall( s.hFont ) <= 0 )
			s.bUsable = vgui::surface()->SetFontGlyphSet( s.hFont, s.szFace, tall, weight, 0, 0, flags );
		return i;
	}

	GhFpsFontSlot_t s;
	Q_strncpy( s.szFace, pFace, sizeof( s.szFace ) );
	s.tall = tall;
	s.weight = weight;
	s.flags = flags;
	s.hFont = vgui::surface()->CreateFont();
	s.bUsable = vgui::surface()->SetFontGlyphSet( s.hFont, s.szFace, tall, weight, 0, 0, flags );
	return s_GhFpsFontSlots.AddToTail( s );
}

// Pixel width of an ASCII string in a font, for sizing the panel to its rows.
static int GhFps_MeasureTextWide( vgui::HFont font, const char *pText )
{
	wchar_t wbuf[ 512 ];
	V_UTF8ToUnicode( pText, wbuf, sizeof( wbuf ) );
	int w = 0, h = 0;
	vgui::surface()->GetTextSize( font, wbuf, w, h );
	return w;
}

// Both default to "no override", which reproduces the stock readout EXACTLY:
// the scheme's DefaultFixedOutline is resolution-aware (tall 10 / tall_lodef 15
// / tall_hidef 20), and any fixed pixel size we substituted would be visibly
// wrong on a high-resolution display. A runtime font is built only once the
// user asks for one - by naming a face, or by setting a size, or both.
static ConVar gh_showfps_font( "gh_showfps_font", "", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Font face for the cl_showfps readout, e.g. \"Lucida Console\" or \"Tahoma\". Empty = the stock scheme font.", GhFpsFont_Changed );
static ConVar gh_showfps_fontsize( "gh_showfps_fontsize", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Font height in pixels for the cl_showfps readout. 0 = the stock scheme font's own size.", true, 0, true, 128, GhFpsFont_Changed );
static ConVar gh_showfps_fontweight( "gh_showfps_fontweight", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Font weight for the cl_showfps readout. 0 = normal, 700-1000 = bold.", true, 0, true, 1000, GhFpsFont_Changed );
static ConVar gh_showfps_fontoutline( "gh_showfps_fontoutline", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Outline the cl_showfps readout so it stays readable on bright scenery.", GhFpsFont_Changed );

static ConVar gh_showpos_font( "gh_showpos_font", "", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Font face for the cl_showpos readout, e.g. \"Lucida Console\" or \"Tahoma\". Empty = the stock scheme font.", GhFpsFont_Changed );
static ConVar gh_showpos_fontsize( "gh_showpos_fontsize", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Font height in pixels for the cl_showpos readout. 0 = the stock scheme font's own size.", true, 0, true, 128, GhFpsFont_Changed );
static ConVar gh_showpos_fontweight( "gh_showpos_fontweight", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Font weight for the cl_showpos readout. 0 = normal, 700-1000 = bold.", true, 0, true, 1000, GhFpsFont_Changed );
static ConVar gh_showpos_fontoutline( "gh_showpos_fontoutline", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Outline the cl_showpos readout so it stays readable on bright scenery.", GhFpsFont_Changed );

// All eight cvars are FCVAR_ARCHIVE, so anything typed once is written into
// config.cfg and keeps overriding the built-in defaults on every later launch -
// including values from an older build. This puts the stock scheme font back in
// one step instead of eight.
static void GhShowFontReset_f( void )
{
	gh_showfps_font.SetValue( "" );
	gh_showfps_fontsize.SetValue( 0 );
	gh_showfps_fontweight.SetValue( 0 );
	gh_showfps_fontoutline.SetValue( 1 );

	gh_showpos_font.SetValue( "" );
	gh_showpos_fontsize.SetValue( 0 );
	gh_showpos_fontweight.SetValue( 0 );
	gh_showpos_fontoutline.SetValue( 1 );

	g_bGhFpsFontsDirty = true;
	Msg( "gh_showfont_reset: cl_showfps and cl_showpos are back on the stock scheme font\n"
		 "(resource/sourceschemebase.res DefaultFixedOutline).\n" );
}
static ConCommand gh_showfont_reset( "gh_showfont_reset", GhShowFontReset_f,
	"Reset the cl_showfps / cl_showpos font cvars back to the stock scheme font." );

extern bool g_bDisplayParticlePerformance;
int GetParticlePerformance();


//-----------------------------------------------------------------------------
// Purpose: Framerate indicator panel
//-----------------------------------------------------------------------------
class CFPSPanel : public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CFPSPanel, vgui::Panel );

public:
	CFPSPanel( vgui::VPANEL parent );
	virtual			~CFPSPanel( void );

	virtual void	ApplySchemeSettings(vgui::IScheme *pScheme);
	virtual void	Paint();
	virtual void	OnTick( void );

	virtual bool	ShouldDraw( void );

protected:
	MESSAGE_FUNC_INT_INT( OnScreenSizeChanged, "OnScreenSizeChanged", oldwide, oldtall );

private:
	void ComputeSize( void );
	// Picks the two runtime fonts for the gh_show*_font* cvars out of the
	// per-setting handle cache (GhFps_FindOrBuildFont).
	void UpdateFonts( void );
	void DrawTextLine( vgui::HFont font, int x, int y, int r, int g, int b, int a, bool bSoftOutline, const char *pText );
	// The font a readout should draw with: its own if configured, else the
	// scheme font the panel has always used.
	vgui::HFont FpsFont( void ) const { return ( m_bFpsFontUsable && m_hFpsFont != vgui::INVALID_FONT ) ? m_hFpsFont : m_hFont; }
	vgui::HFont PosFont( void ) const { return ( m_bPosFontUsable && m_hPosFont != vgui::INVALID_FONT ) ? m_hPosFont : m_hFont; }
	void InitAverages()
	{
		m_AverageFPS = -1;
		m_lastRealTime = -1;
		m_high = -1;
		m_low = -1;
	}

	vgui::HFont		m_hFont;
	vgui::HFont		m_hFpsFont;
	vgui::HFont		m_hPosFont;
	// Handles live in the cache forever (vgui has no DestroyFont), so "not in
	// use" is tracked separately rather than by dropping the handle.
	bool			m_bFpsFontUsable;
	bool			m_bPosFontUsable;
	bool			m_bLinuxDefaultFont;
	int				m_nSizedForShowFps;
	// The fps row embeds the map name, so a custom-font panel is re-measured
	// whenever it changes.
	char			m_szSizedForLevel[ MAX_PATH ];
	float			m_AverageFPS;
	float			m_lastRealTime;
	int				m_high;
	int				m_low;
	bool			m_bLastDraw;
	int				m_BatteryPercent;
	float			m_lastBatteryPercent;
};

#define FPS_PANEL_WIDTH 300

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *parent - 
//-----------------------------------------------------------------------------
CFPSPanel::CFPSPanel( vgui::VPANEL parent ) : BaseClass( NULL, "CFPSPanel" )
{
	SetParent( parent );
	SetVisible( false );
	SetCursor( null );

	SetFgColor( Color( 0, 0, 0, 255 ) );
	SetPaintBackgroundEnabled( false );

	m_hFont = 0;
	m_hFpsFont = vgui::INVALID_FONT;
	m_hPosFont = vgui::INVALID_FONT;
	m_bFpsFontUsable = false;
	m_bPosFontUsable = false;
	m_bLinuxDefaultFont = false;
	m_nSizedForShowFps = 0;
	m_szSizedForLevel[0] = 0;
	m_BatteryPercent = -1;
	m_lastBatteryPercent = -1.0f;

	ComputeSize();

	vgui::ivgui()->AddTickSignal( GetVPanel(), 250 );
	m_bLastDraw = false;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
CFPSPanel::~CFPSPanel( void )
{
}

//-----------------------------------------------------------------------------
// Purpose: Updates panel to handle the new screen size
//-----------------------------------------------------------------------------
void CFPSPanel::OnScreenSizeChanged(int iOldWide, int iOldTall)
{
	BaseClass::OnScreenSizeChanged(iOldWide, iOldTall);
	ComputeSize();
}

//-----------------------------------------------------------------------------
// Purpose: Computes panel's desired size and position
//-----------------------------------------------------------------------------
void CFPSPanel::ComputeSize( void )
{
	int wide, tall;
	vgui::ipanel()->GetSize(GetVParent(), wide, tall );

	const char *pLevel = engine->GetLevelName();
	if ( !pLevel )
		pLevel = "";
	Q_strncpy( m_szSizedForLevel, pLevel, sizeof( m_szSizedForLevel ) );

	// vgui clips Paint to the panel bounds in BOTH directions. The width grows
	// with a custom font too, or a larger gh_showpos_fontsize cuts z (and part
	// of y) off at the screen edge. Measured on worst-case rows in the font each
	// row is drawn with; the stock scheme font keeps the stock 300 px exactly.
	int panelWide = FPS_PANEL_WIDTH;
	m_nSizedForShowFps = cl_showfps.GetInt();
	if ( m_bFpsFontUsable || m_bPosFontUsable || m_bLinuxDefaultFont || m_nSizedForShowFps >= 2 )
	{
		char fpsLine[ MAX_PATH + 64 ];
		if ( m_nSizedForShowFps >= 2 || m_bFpsFontUsable || m_bPosFontUsable )
			Q_snprintf( fpsLine, sizeof( fpsLine ), "%3i fps (%3i, %3i) %.1f ms on %s", 9999, 9999, 9999, 999.9f, pLevel );
		else
			Q_snprintf( fpsLine, sizeof( fpsLine ), "%3i fps on %s", 9999, pLevel );
		int need = GhFps_MeasureTextWide( FpsFont(), fpsLine );
		need = Max( need, GhFps_MeasureTextWide( PosFont(), "pos:  -16384.00 -16384.00 -16384.00" ) );
		need = Max( need, GhFps_MeasureTextWide( PosFont(), "ang:  -180.00 -180.00 -180.00" ) );
		need = Max( need, GhFps_MeasureTextWide( PosFont(), "vel:  99999.99" ) );
		panelWide = Max( FPS_PANEL_WIDTH, need + 10 );	// room for x margin + 1px soft outline
		if ( wide > 0 && panelWide > wide )
			panelWide = wide;
	}

	int x = wide - panelWide;
	int y = 0;
	if ( IsX360() )
	{
		x -= XBOX_MINBORDERSAFE * wide;
		y += XBOX_MINBORDERSAFE * tall;
	}
	SetPos( x, y );

	// One fps row, then pos/ang/vel and the battery line in the pos font.
	const int fpsTall = vgui::surface()->GetFontTall( FpsFont() );
	const int posTall = vgui::surface()->GetFontTall( PosFont() );
	SetSize( panelWide, fpsTall + 4 * posTall + 18 );
}

void CFPSPanel::ApplySchemeSettings(vgui::IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);

	m_hFont = pScheme->GetFont( "DefaultFixedOutline" );
	Assert( m_hFont );
	m_bLinuxDefaultFont = false;

#ifdef POSIX
	// Valve's Linux vguimatsurface.so FONTFLAG_OUTLINE clips the left column
	// of glyphs and stamps a hard opaque black box around every anti-aliased
	// fringe pixel, turning small monospace text into jagged, unreadable blobs.
	// Build a crisp pure anti-aliased monospace font at medium/regular weight
	// and draw a smooth anti-aliased outline in Paint() instead.
	{
		int sw = 0, sh = 0;
		vgui::surface()->GetScreenSize( sw, sh );
		const int nDefaultTall = ( sh >= 1200 ) ? 21 : ( sh >= 900 ) ? 18 : ( sh >= 600 ) ? 16 : 14;
		const int nFlags = vgui::ISurface::FONTFLAG_ANTIALIAS;
		static const char *const kLinuxFaces[] = { "Noto Sans Mono", "Liberation Mono", "DejaVu Sans Mono", "DejaVu Sans" };
		for ( int i = 0; i < ARRAYSIZE( kLinuxFaces ); ++i )
		{
			const GhFpsFontSlot_t &slot = s_GhFpsFontSlots[ GhFps_FindOrBuildFont( kLinuxFaces[i], nDefaultTall, 500, nFlags ) ];
			if ( slot.bUsable && slot.hFont != vgui::INVALID_FONT )
			{
				m_hFont = slot.hFont;
				m_bLinuxDefaultFont = true;
				break;
			}
		}
	}
#endif

	// A scheme reload (resolution change, language change) resets the font
	// cache, so the runtime fonts are looked up again: a handle the reset
	// emptied is re-glyphed with its own, unchanged settings.
	g_bGhFpsFontsDirty = true;
	UpdateFonts();

	ComputeSize();
}

//-----------------------------------------------------------------------------
// Purpose: Builds the cl_showfps / cl_showpos fonts from their cvars.
//			Handles come from GhFps_FindOrBuildFont, one per distinct setting:
//			vgui exposes CreateFont but no matching destroy, and re-glyphing a
//			handle that has already drawn leaves its cached glyphs stale.
//-----------------------------------------------------------------------------
void CFPSPanel::UpdateFonts( void )
{
	if ( !g_bGhFpsFontsDirty )
		return;
	g_bGhFpsFontsDirty = false;

	struct
	{
		vgui::HFont		*pHandle;
		bool			*pUsable;
		const char		*pFace;
		int				 tall;
		int				 weight;
		bool			 bOutline;
	}
	fonts[] =
	{
		{ &m_hFpsFont, &m_bFpsFontUsable, gh_showfps_font.GetString(), gh_showfps_fontsize.GetInt(), gh_showfps_fontweight.GetInt(), gh_showfps_fontoutline.GetBool() },
		{ &m_hPosFont, &m_bPosFontUsable, gh_showpos_font.GetString(), gh_showpos_fontsize.GetInt(), gh_showpos_fontweight.GetInt(), gh_showpos_fontoutline.GetBool() },
	};

	for ( int i = 0; i < ARRAYSIZE( fonts ); i++ )
	{
		const char *pFace = fonts[i].pFace;
		int tall = fonts[i].tall;

		// Treat a few "I meant nothing" spellings as empty. FCVAR_ARCHIVE means
		// whatever was typed once lives in config.cfg forever, and people reach
		// for 0/none/default when they want the stock font back.
		if ( pFace && ( !Q_stricmp( pFace, "0" ) || !Q_stricmp( pFace, "none" ) || !Q_stricmp( pFace, "default" ) ) )
			pFace = "";

		// Nothing asked for -> stock scheme font, untouched. Naming a face OR
		// setting a size is enough to opt in; whichever one was left alone gets
		// a sane stand-in (the face the scheme itself uses on Windows, and the
		// size it uses at 1080p).
		const bool bWantOverride = ( pFace && pFace[0] ) || tall > 0;
		if ( !bWantOverride )
		{
			*fonts[i].pUsable = false;
			continue;
		}
		if ( !pFace || !pFace[0] )
		{
#ifdef WIN32
			pFace = "Lucida Console";
#else
			pFace = "Noto Sans Mono";
#endif
		}
		if ( tall <= 0 )
		{
#ifdef WIN32
			tall = 10;
#else
			tall = 16;
#endif
		}

		// LOGFONT::lfFaceName is 32 chars and vguimatsurface strcpy's the face
		// into it unchecked: a long name pasted into this archived cvar would
		// smash its stack, and again on every launch. GDI only matches the
		// first 31 characters anyway.
		char szFace[32];
		if ( Q_strlen( pFace ) >= (int)sizeof( szFace ) )
			Warning( "gh: font name \"%s\" is longer than 31 characters, truncating.\n", pFace );
		Q_strncpy( szFace, pFace, sizeof( szFace ) );
		pFace = szFace;

		int flags = vgui::ISurface::FONTFLAG_ANTIALIAS;
#ifndef POSIX
		if ( fonts[i].bOutline )
			flags |= vgui::ISurface::FONTFLAG_OUTLINE;
#endif

		// A face the system does not have makes SetFontGlyphSet fail; drop back
		// to the scheme font rather than drawing nothing at all. The failed
		// handle stays in the cache, so retyping the same name reuses it.
		const GhFpsFontSlot_t &slot = s_GhFpsFontSlots[ GhFps_FindOrBuildFont( pFace, tall, fonts[i].weight, flags ) ];
		*fonts[i].pHandle = slot.hFont;
		*fonts[i].pUsable = slot.bUsable;
		if ( !slot.bUsable )
			Warning( "gh: font \"%s\" not available, falling back to the scheme font.\n", pFace );
	}

	ComputeSize();
}


//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CFPSPanel::OnTick( void )
{
	// Picks up console edits to the gh_show*_font* cvars without a restart.
	UpdateFonts();

	// The fps row embeds the map name; a custom-font panel (or cl_showfps 2 on
	// any font) is sized to it so long map names never clip at the right edge.
	const int nShowFps = cl_showfps.GetInt();
	if ( m_bFpsFontUsable || m_bPosFontUsable || m_bLinuxDefaultFont || nShowFps >= 2 || m_nSizedForShowFps >= 2 )
	{
		const char *pLevel = engine->GetLevelName();
		if ( Q_strcmp( pLevel ? pLevel : "", m_szSizedForLevel ) != 0 || nShowFps != m_nSizedForShowFps )
			ComputeSize();
	}

	bool bVisible = ShouldDraw();
	if ( IsVisible() != bVisible )
	{
		SetVisible( bVisible );
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool CFPSPanel::ShouldDraw( void )
{
	if ( g_bDisplayParticlePerformance )
		return true;
	if ( ( !cl_showfps.GetInt() || ( gpGlobals->absoluteframetime <= 0 ) ) &&
		 ( !cl_showpos.GetInt() ) )
	{
		m_bLastDraw = false;
		return false;
	}

	if ( !m_bLastDraw )
	{
		m_bLastDraw = true;
		InitAverages();
	}
	return true;
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void GetFPSColor( int nFps, unsigned char ucColor[3] )
{
	ucColor[0] = 255; ucColor[1] = 0; ucColor[2] = 0;

	int nFPSThreshold1 = 20;
	int nFPSThreshold2 = 15;
	
	if ( IsPC() && g_pMaterialSystemHardwareConfig->GetDXSupportLevel() >= 95 )
	{
		nFPSThreshold1 = 60;
		nFPSThreshold2 = 50;
	}
	else if ( IsX360() || g_pMaterialSystemHardwareConfig->GetDXSupportLevel() >= 90 )
	{
		nFPSThreshold1 = 30;
		nFPSThreshold2 = 25;
	}

	if ( nFps >= nFPSThreshold1 )
	{
		ucColor[0] = 0; 
		ucColor[1] = 255;
	}
	else if ( nFps >= nFPSThreshold2 )
	{
		ucColor[1] = 255;
	}
}

void CFPSPanel::DrawTextLine( vgui::HFont font, int x, int y, int r, int g, int b, int a, bool bSoftOutline, const char *pText )
{
#ifdef POSIX
	if ( bSoftOutline )
	{
		static const int kOffsets[][3] =
		{
			{ -1,  0, 195 },
			{  1,  0, 195 },
			{  0, -1, 195 },
			{  0,  1, 195 },
			{ -1, -1, 110 },
			{  1, -1, 110 },
			{ -1,  1, 110 },
			{  1,  1, 145 },
		};
		for ( int i = 0; i < ARRAYSIZE( kOffsets ); ++i )
		{
			g_pMatSystemSurface->DrawColoredText( font, x + kOffsets[i][0], y + kOffsets[i][1],
				0, 0, 0, kOffsets[i][2], "%s", pText );
		}
	}
#else
	(void)bSoftOutline;
#endif
	g_pMatSystemSurface->DrawColoredText( font, x, y, r, g, b, a, "%s", pText );
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : 
//-----------------------------------------------------------------------------
void CFPSPanel::Paint() 
{
	// Running y cursor. The rows used to be stacked as i * (fontTall + 2) off a
	// single shared font; now fps and pos can be different sizes, so each row
	// advances by the height of the font it was actually drawn in.
#ifdef POSIX
	int yRow = 3;
	int x = 4;
#else
	int yRow = 2;
	int x = 2;
#endif
	const bool bFpsSoftOutline = ( m_bFpsFontUsable || m_bLinuxDefaultFont ) && gh_showfps_fontoutline.GetBool();
	const bool bPosSoftOutline = ( m_bPosFontUsable || m_bLinuxDefaultFont ) && gh_showpos_fontoutline.GetBool();
	char szText[ MAX_PATH + 96 ];

	if ( g_bDisplayParticlePerformance )
	{
		int nPerf = GetParticlePerformance();
		if ( nPerf )
		{
			unsigned char ucColor[3]={ 0,255,0 };
			Q_snprintf( szText, sizeof( szText ), "Particle Performance Metric : %d", (nPerf+50)/100 );
			DrawTextLine( m_hFont, x, 42, ucColor[0], ucColor[1], ucColor[2], 255, m_bLinuxDefaultFont, szText );
		}
	}
	float realFrameTime = gpGlobals->realtime - m_lastRealTime;

	if ( cl_showfps.GetInt() && realFrameTime > 0.0 )
	{
		if ( m_lastRealTime != -1.0f )
		{
			int nFps = -1;
			unsigned char ucColor[3];
			if ( cl_showfps.GetInt() == 2 )
			{
				const float NewWeight  = 0.1f;
				float NewFrame = 1.0f / realFrameTime;

				if ( m_AverageFPS < 0.0f )
				{
					m_AverageFPS = NewFrame;
					m_high = (int)m_AverageFPS;
					m_low = (int)m_AverageFPS;
				} 
				else
				{				
					m_AverageFPS *= ( 1.0f - NewWeight ) ;
					m_AverageFPS += ( ( NewFrame ) * NewWeight );
				}
			
				int NewFrameInt = (int)NewFrame;
				if( NewFrameInt < m_low ) m_low = NewFrameInt;
				if( NewFrameInt > m_high ) m_high = NewFrameInt;	

				nFps = static_cast<int>( m_AverageFPS );
				float frameMS = realFrameTime * 1000.0f;
				GetFPSColor( nFps, ucColor );
				Q_snprintf( szText, sizeof( szText ), "%3i fps (%3i, %3i) %.1f ms on %s", nFps, m_low, m_high, frameMS, engine->GetLevelName() );
				DrawTextLine( FpsFont(), x, yRow, ucColor[0], ucColor[1], ucColor[2], 255, bFpsSoftOutline, szText );
			}
			else
			{
				m_AverageFPS = -1;
				nFps = static_cast<int>( 1.0f / realFrameTime );
				GetFPSColor( nFps, ucColor );
				Q_snprintf( szText, sizeof( szText ), "%3i fps on %s", nFps, engine->GetLevelName() );
				DrawTextLine( FpsFont(), x, yRow, ucColor[0], ucColor[1], ucColor[2], 255, bFpsSoftOutline, szText );
			}

			yRow += vgui::surface()->GetFontTall( FpsFont() ) + 2;
		}
	}
	m_lastRealTime = gpGlobals->realtime;

	int nShowPosMode = cl_showpos.GetInt();
	if ( nShowPosMode > 0 )
	{
		Vector vecOrigin = MainViewOrigin();
		QAngle angles = MainViewAngles();
		if ( nShowPosMode == 2 )
		{
			C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
			if ( pPlayer )
			{
				vecOrigin = pPlayer->GetAbsOrigin();
				angles = pPlayer->GetAbsAngles();
			}
		}

		const int posRowHeight = vgui::surface()->GetFontTall( PosFont() ) + 2;

		Q_snprintf( szText, sizeof( szText ), "pos:  %.02f %.02f %.02f", vecOrigin.x, vecOrigin.y, vecOrigin.z );
		DrawTextLine( PosFont(), x, yRow, 255, 255, 255, 255, bPosSoftOutline, szText );
		yRow += posRowHeight;

		Q_snprintf( szText, sizeof( szText ), "ang:  %.02f %.02f %.02f", angles.x, angles.y, angles.z );
		DrawTextLine( PosFont(), x, yRow, 255, 255, 255, 255, bPosSoftOutline, szText );
		yRow += posRowHeight;

		Vector vel( 0, 0, 0 );
		C_BasePlayer *player = C_BasePlayer::GetLocalPlayer();
		if ( player )
		{
			vel = player->GetLocalVelocity();
		}

		Q_snprintf( szText, sizeof( szText ), "vel:  %.2f", vel.Length() );
		DrawTextLine( PosFont(), x, yRow, 255, 255, 255, 255, bPosSoftOutline, szText );
		yRow += posRowHeight;
	}
	
	if ( cl_showbattery.GetInt() > 0 )
	{
		if ( steamapicontext && steamapicontext->SteamUtils() && 
			( m_lastBatteryPercent == -1.0f || (gpGlobals->realtime - m_lastBatteryPercent) > 10.0f ) )
		{
			m_BatteryPercent = steamapicontext->SteamUtils()->GetCurrentBatteryPower();
			m_lastBatteryPercent = gpGlobals->realtime;
		}
		
		if ( m_BatteryPercent > 0 )
		{
			if ( m_BatteryPercent == 255 )
			{
				DrawTextLine( PosFont(), x, yRow, 255, 255, 255, 255, bPosSoftOutline, "battery: On AC" );
			}
			else
			{
				Q_snprintf( szText, sizeof( szText ), "battery:  %d%%", m_BatteryPercent );
				DrawTextLine( PosFont(), x, yRow, 255, 255, 255, 255, bPosSoftOutline, szText );
			}
		}
	}
}

class CFPS : public IFPSPanel
{
private:
	CFPSPanel *fpsPanel;
public:
	CFPS( void )
	{
		fpsPanel = NULL;
	}

	void Create( vgui::VPANEL parent )
	{
		fpsPanel = new CFPSPanel( parent );
	}

	void Destroy( void )
	{
		if ( fpsPanel )
		{
			fpsPanel->SetParent( (vgui::Panel *)NULL );
			delete fpsPanel;
			fpsPanel = NULL;
		}
	}
};

static CFPS g_FPSPanel;
IFPSPanel *fps = ( IFPSPanel * )&g_FPSPanel;

#if defined( TRACK_BLOCKING_IO ) && !defined( _RETAIL )

static ConVar cl_blocking_threshold( "cl_blocking_threshold", "0.000", 0, "If file ops take more than this amount of time, add to 'spewblocking' history list" );

void ShowBlockingChanged( ConVar *var, char const *pOldString )
{
	filesystem->EnableBlockingFileAccessTracking( var->GetBool() );
}

static ConVar cl_showblocking( "cl_showblocking", "0", 0, "Show blocking i/o on top of fps panel", ShowBlockingChanged );
static ConVar cl_blocking_recentsize( "cl_blocking_recentsize", "40", 0, "Number of items to store in recent spew history." );

//-----------------------------------------------------------------------------
// Purpose: blocking i/o indicator
//-----------------------------------------------------------------------------
class CBlockingFileIOPanel : public vgui::Panel
{
	typedef vgui::Panel BaseClass;
public:
	CBlockingFileIOPanel( vgui::VPANEL parent );
	virtual			~CBlockingFileIOPanel( void );

	virtual void	ApplySchemeSettings(vgui::IScheme *pScheme);
	virtual void	Paint();
	virtual void	OnTick( void );

	virtual bool	ShouldDraw( void );

	void			SpewRecent();

private:
	void			DrawIOTime( int x, int y, int w, int h, int slot, char const *label, const Color& clr );

	vgui::HFont		m_hFont;

	struct Graph_t
	{
		float			m_flCurrent;

		float			m_flHistory;
		float			m_flHistorySpike;
		float			m_flLatchTime;
		CUtlSymbol		m_LastFile;
	};

	Graph_t			m_History[ FILESYSTEM_BLOCKING_NUMBINS ];

	struct RecentPeaks_t
	{
		float		time;
		CUtlSymbol	fileName;
		float		elapsed;
		byte		reason;
		byte		ioType;
	};

	CUtlLinkedList< RecentPeaks_t, unsigned short >	m_Recent;

	void			SpewItem( const RecentPeaks_t& item );
};

#define IO_PANEL_WIDTH		400
#define IO_DECAY_FRAC		0.95f

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *parent - 
//-----------------------------------------------------------------------------
CBlockingFileIOPanel::CBlockingFileIOPanel( vgui::VPANEL parent ) : BaseClass( NULL, "CBlockingFileIOPanel" )
{
	SetParent( parent );
	int wide, tall;
	vgui::ipanel()->GetSize( parent, wide, tall );

	int x = 2;
	int y = 100;
	if ( IsX360() )
	{
		x += XBOX_MAXBORDERSAFE * wide;
		y += XBOX_MAXBORDERSAFE * tall;
	}
	SetPos( x, y );

	SetSize( IO_PANEL_WIDTH, 140 );

	SetVisible( false );
	SetCursor( null );

	SetFgColor( Color( 0, 0, 0, 255 ) );
	SetPaintBackgroundEnabled( false );

	m_hFont = 0;

	vgui::ivgui()->AddTickSignal( GetVPanel(), 250 );
	SetZPos( 1000 );
	Q_memset( m_History, 0, sizeof( m_History ) );
	SetPaintBackgroundEnabled( false );
	SetPaintBorderEnabled( false );
	MakePopup();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
CBlockingFileIOPanel::~CBlockingFileIOPanel( void )
{
}

void CBlockingFileIOPanel::ApplySchemeSettings(vgui::IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);

	m_hFont = pScheme->GetFont( "Default" );
	Assert( m_hFont );

	SetKeyBoardInputEnabled( false );
	SetMouseInputEnabled( false );
}


//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CBlockingFileIOPanel::OnTick( void )
{
	bool bVisible = ShouldDraw();
	if ( IsVisible() != bVisible )
	{
		SetVisible( bVisible );
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Output : Returns true on success, false on failure.
//-----------------------------------------------------------------------------
bool CBlockingFileIOPanel::ShouldDraw( void )
{
	if ( !cl_showblocking.GetInt() )
	{
		return false;
	}

	return true;
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : 
//-----------------------------------------------------------------------------
void CBlockingFileIOPanel::Paint() 
{
	int x = 2;
	
	int maxRecent = clamp( 0, cl_blocking_recentsize.GetInt(), 1000 );
	int bval = cl_showblocking.GetInt();
	if ( bval > 0 )
	{
		IBlockingFileItemList *list = filesystem->RetrieveBlockingFileAccessInfo();
		if ( list )
		{
			int i;
			int c = ARRAYSIZE( m_History );
			for ( i = 0; i < c; ++i )
			{
				m_History[ i ].m_flCurrent = 0.0f;
			}

			// Grab mutex (prevents async thread from filling in even more data...)
			list->LockMutex();
		{
			for ( int j = list->First() ; j != list->InvalidIndex(); j = list->Next( j ) )
			{
				const FileBlockingItem& item = list->Get( j );

				m_History[ item.m_ItemType ].m_flCurrent += item.m_flElapsed;

				RecentPeaks_t recent;
				recent.time = gpGlobals->realtime;
				recent.elapsed = item.m_flElapsed;
				recent.fileName = item.GetFileName();
				recent.reason = item.m_ItemType;
				recent.ioType = item.m_nAccessType;
				while ( m_Recent.Count() > maxRecent )
				{
					m_Recent.Remove( m_Recent.Head() );
				}

				m_Recent.AddToTail( recent );

				m_History[ item.m_ItemType ].m_LastFile = item.GetFileName();

				// Only care about time consuming synch or async blocking calls
				if ( item.m_ItemType == FILESYSTEM_BLOCKING_SYNCHRONOUS ||
					 item.m_ItemType == FILESYSTEM_BLOCKING_ASYNCHRONOUS_BLOCK )
				{
					if ( item.m_flElapsed > cl_blocking_threshold.GetFloat() )
					{
						SpewItem( recent );
					}
				}
			}
			list->Reset();
		}
		// Finished
		list->UnlockMutex();

		// Now draw some bars...
		int itemHeight = ( vgui::surface()->GetFontTall( m_hFont ) + 2 );

		int y = 2;
		int w = GetWide();

		DrawIOTime( x, y, w, itemHeight, FILESYSTEM_BLOCKING_SYNCHRONOUS, "Synchronous", Color( 255, 0, 0, 255 ) );
		y += 2*( itemHeight + 2 );
		DrawIOTime( x, y, w, itemHeight, FILESYSTEM_BLOCKING_ASYNCHRONOUS_BLOCK, "Async Block", Color( 255, 100, 0, 255 ) );
		y += 2*( itemHeight + 2 );
		DrawIOTime( x, y, w, itemHeight, FILESYSTEM_BLOCKING_CALLBACKTIMING, "Callback", Color( 255, 255, 0, 255 ) );
		y += 2*( itemHeight + 2 );
		DrawIOTime( x, y, w, itemHeight, FILESYSTEM_BLOCKING_ASYNCHRONOUS, "Asynchronous", Color( 0, 255, 0, 255 ) );

		for ( i = 0; i < c; ++i )
		{
			if ( m_History[ i ].m_flCurrent > m_History[ i ].m_flHistory )
			{
				m_History[ i ].m_flHistory = m_History[ i ].m_flCurrent;
				m_History[ i ].m_flHistorySpike = m_History[ i ].m_flCurrent;
				m_History[ i ].m_flLatchTime = gpGlobals->realtime;
			}
			else
			{
				// After this long, start to decay the previous history value
				if ( gpGlobals->realtime > m_History[ i ].m_flLatchTime + 1.0f )
				{
					m_History[ i ].m_flHistory = m_History[ i ].m_flHistory * IO_DECAY_FRAC + ( 1.0f - IO_DECAY_FRAC ) * m_History[ i ].m_flCurrent;
				}
			}
		}
		}
	}
}

static ConVar cl_blocking_msec( "cl_blocking_msec", "100", 0, "Vertical scale of blocking graph in milliseconds" );

static const char *GetBlockReason( int reason )
{
	switch ( reason )
	{
		case FILESYSTEM_BLOCKING_SYNCHRONOUS:
			return "Synchronous";
		case FILESYSTEM_BLOCKING_ASYNCHRONOUS:
			return "Asynchronous";
		case FILESYSTEM_BLOCKING_CALLBACKTIMING:
			return "Async Callback";
		case FILESYSTEM_BLOCKING_ASYNCHRONOUS_BLOCK:
			return "Async Blocked";
	}
	return "???";
}

static const char *GetIOType( int iotype )
{
	if ( FileBlockingItem::FB_ACCESS_APPEND == iotype )
	{
		return "Append";
	}
	else if ( FileBlockingItem::FB_ACCESS_CLOSE == iotype )
	{
		return "Close";
	}
	else if ( FileBlockingItem::FB_ACCESS_OPEN == iotype)
	{
		return "Open";
	}
	else if ( FileBlockingItem::FB_ACCESS_READ == iotype)
	{
		return "Read";
	}
	else if ( FileBlockingItem::FB_ACCESS_SIZE == iotype)
	{
		return "Size";
	}
	else if ( FileBlockingItem::FB_ACCESS_WRITE == iotype)
	{
		return "Write";
	}
	return "???";
}

void CBlockingFileIOPanel::SpewItem( const RecentPeaks_t& item )
{
	switch ( item.reason )
	{
		default:
			Assert( 0 );
			// break; -- intentionally fall through
		case FILESYSTEM_BLOCKING_ASYNCHRONOUS:
		case FILESYSTEM_BLOCKING_CALLBACKTIMING:
			Msg( "%8.3f %16.16s i/o [%6.6s] took %8.3f msec:  %33.33s\n", 
				 item.time, 
				 GetBlockReason( item.reason ), 
				 GetIOType( item.ioType ),
				 item.elapsed * 1000.0f, 
				 item.fileName.String()
				);
			break;
		case FILESYSTEM_BLOCKING_SYNCHRONOUS:
		case FILESYSTEM_BLOCKING_ASYNCHRONOUS_BLOCK:
			Warning( "%8.3f %16.16s i/o [%6.6s] took %8.3f msec:  %33.33s\n", 
					 item.time, 
					 GetBlockReason( item.reason ), 
					 GetIOType( item.ioType ),
					 item.elapsed * 1000.0f, 
					 item.fileName.String()
				);
			break;
	}
}

void CBlockingFileIOPanel::SpewRecent()
{
	FOR_EACH_LL( m_Recent, i )
	{
		const RecentPeaks_t& item = m_Recent[ i ];
		SpewItem( item );
	}
}

void  CBlockingFileIOPanel::DrawIOTime( int x, int y, int w, int h, int slot, char const *label, const Color& clr )
{
	float t = m_History[ slot ].m_flCurrent;
	float history = m_History[ slot ].m_flHistory;
	float latchedtime = m_History[ slot ].m_flLatchTime;
	float historyspike = m_History[ slot ].m_flHistorySpike;

	// 250 msec is considered a huge spike
	float maxTime = cl_blocking_msec.GetFloat() * 0.001f;
	if ( maxTime < 0.000001f )
		return;
	float frac = clamp( t / maxTime, 0.0f, 1.0f );
	float hfrac = clamp( history / maxTime, 0.0f, 1.0f );
	float spikefrac = clamp( historyspike / maxTime, 0.0f, 1.0f );

	g_pMatSystemSurface->DrawColoredText( m_hFont, x + 2, y + 1, 
										  clr[0], clr[1], clr[2], clr[3], 
										  "%s", 
										  label );

	int textWidth = 95;

	x += textWidth;
	w -= ( textWidth + 5 );

	int prevFileWidth = 140;
	w -= prevFileWidth;

	bool bDrawHistorySpike = false;

	if ( m_History[ slot ].m_LastFile.IsValid() && 
		 ( gpGlobals->realtime < latchedtime + 10.0f ) )
	{
		bDrawHistorySpike = true;
		g_pMatSystemSurface->DrawColoredText( m_hFont, x + w + 5, y + 1, 
											  255, 255, 255, 200, "[%8.3f ms]", m_History[ slot ].m_flHistorySpike * 1000.0f );
		g_pMatSystemSurface->DrawColoredText( m_hFont, x, y + h + 1, 
											  255, 255, 255, 200, "%s", m_History[ slot ].m_LastFile.String() );
	}

	y += 2;
	h -= 4;

	int barWide = ( int )( w * frac + 0.5f );
	int historyWide = ( int ) ( w * hfrac + 0.5f );
	int spikeWide = ( int ) ( w * spikefrac + 0.5f );

	int useWide = MAX( barWide, historyWide );

	vgui::surface()->DrawSetColor( Color( 0, 0, 0, 31 ) );
	vgui::surface()->DrawFilledRect( x, y, x + w, y + h );
	vgui::surface()->DrawSetColor( Color( 255, 255, 255, 128 ) );
	vgui::surface()->DrawOutlinedRect( x, y, x + w, y + h );
	vgui::surface()->DrawSetColor( clr );
	vgui::surface()->DrawFilledRect( x+1, y+1, x + useWide, y + h -1 );
	if ( bDrawHistorySpike )
	{
		vgui::surface()->DrawSetColor( Color( 255, 255, 255, 192 ) );
		vgui::surface()->DrawFilledRect( x + spikeWide, y + 1, x + spikeWide + 1, y + h - 1 );
	}
}

class CBlockingFileIO : public IShowBlockingPanel
{
private:
	CBlockingFileIOPanel *ioPanel;
public:
	CBlockingFileIO( void )
	{
		ioPanel = NULL;
	}

	void Create( vgui::VPANEL parent )
	{
		ioPanel = new CBlockingFileIOPanel( parent );
	}

	void Destroy( void )
	{
		if ( ioPanel )
		{
			ioPanel->SetParent( (vgui::Panel *)NULL );
			delete ioPanel;
			ioPanel = NULL;
		}
	}

	void Spew()
	{
		if ( ioPanel )
		{
			ioPanel->SpewRecent();
		}
	}
};

static CBlockingFileIO g_IOPanel;
IShowBlockingPanel *iopanel = ( IShowBlockingPanel * )&g_IOPanel;

CON_COMMAND( spewblocking, "Spew current blocking file list." )
{
	g_IOPanel.Spew();
}

#endif // TRACK_BLOCKING_IO
