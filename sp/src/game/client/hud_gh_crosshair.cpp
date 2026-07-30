//=============================================================================
// gh_cross - custom configurable crosshair for Ghosting Mod.
//
// ATTRIBUTION - Bunnymod XT (MIT License)
//   Project: https://github.com/YaLTeR/BunnymodXT
//   Source:  BunnymodXT/cvars.hpp, BunnymodXT/modules/HwDLL.cpp (DrawCrosshair)
//   Commit:  eec19bf169f77b813724118c9c4b009fdecb4077 (2025-07-13)
//   Full license text: THIRD_PARTY_NOTICES.txt in the mod root.
//
//   ADAPTED FROM: the console variable set below mirrors the bxt_cross*
//   variables of Bunnymod XT one to one (name after the prefix, meaning and
//   default), so a runner keeps the same knobs they already know.
//
//   NOT COPIED: the drawing code is an independent Source SDK 2013 client
//   implementation on vgui::surface(), with no injection and no hooking.
//   Bunnymod XT draws through GoldSrc; none of that code is reused here.
//
// Purely visual, no gameplay effect.
//=============================================================================
#include "cbase.h"
#include "hud.h"
#include "hud_gh_crosshair.h"
#include "hud_crosshair.h"	// CHudCrosshair::GetDrawPosition + crosshair cvar
#include "iclientmode.h"
#include "view.h"
#include <vgui_controls/Controls.h>
#include <vgui/ISurface.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

//-----------------------------------------------------------------------------
// ConVars (all client-side, archived)
//-----------------------------------------------------------------------------
static ConVar gh_cross( "gh_cross", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Enable the custom crosshair (BunnymodXT-style)." );
static ConVar gh_cross_color( "gh_cross_color", "0 255 0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Custom crosshair color as \"R G B\" (0-255 each)." );
static ConVar gh_cross_alpha( "gh_cross_alpha", "255", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Custom crosshair opacity (0-255)." );
static ConVar gh_cross_thickness( "gh_cross_thickness", "2", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Line thickness of the custom crosshair." );
static ConVar gh_cross_size( "gh_cross_size", "10", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Length of each crosshair line." );
static ConVar gh_cross_gap( "gh_cross_gap", "3", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Gap between the center and the crosshair lines." );
static ConVar gh_cross_outline( "gh_cross_outline", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw a black outline around the custom crosshair (0/1)." );
static ConVar gh_cross_outline_thickness( "gh_cross_outline_thickness", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Outline thickness in pixels." );
static ConVar gh_cross_circle_radius( "gh_cross_circle_radius", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Radius of the crosshair circle (0 = no circle)." );
static ConVar gh_cross_dot_color( "gh_cross_dot_color", "", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Center dot color as \"R G B\"; empty = use gh_cross_color." );
static ConVar gh_cross_dot_size( "gh_cross_dot_size", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Size of the center dot (0 = no dot)." );
static ConVar gh_cross_top_line( "gh_cross_top_line", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the top crosshair line (0/1)." );
static ConVar gh_cross_bottom_line( "gh_cross_bottom_line", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the bottom crosshair line (0/1)." );
static ConVar gh_cross_left_line( "gh_cross_left_line", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the left crosshair line (0/1)." );
static ConVar gh_cross_right_line( "gh_cross_right_line", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the right crosshair line (0/1)." );
static ConVar gh_cross_hide_default( "gh_cross_hide_default", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Hide the default HL2 weapon crosshair while the custom one is enabled (0/1)." );

// Used by CHudCrosshair::ShouldDraw to suppress the stock crosshair.
bool GhCross_ReplacesDefaultCrosshair()
{
	return gh_cross.GetBool() && gh_cross_hide_default.GetBool();
}

//-----------------------------------------------------------------------------
// Parsing helpers (bad values never break drawing - they clamp/fall back)
//-----------------------------------------------------------------------------

// "If alpha cannot be parsed, use 255" - a plain GetInt() would turn garbage
// into 0 (invisible), so parse the string ourselves.
static int GhCross_GetAlpha()
{
	const char *s = gh_cross_alpha.GetString();
	char *end = NULL;
	long v = strtol( s, &end, 10 );
	if ( end == s )
		return 255;
	return clamp( (int)v, 0, 255 );
}

// Parses "R G B"; falls back to BXT green (0 255 0) when unparsable.
static Color GhCross_ParseColor( const char *s, int alpha )
{
	int r = 0, g = 255, b = 0;
	if ( !s || sscanf( s, "%d %d %d", &r, &g, &b ) != 3 )
	{
		r = 0; g = 255; b = 0;
	}
	return Color( clamp( r, 0, 255 ), clamp( g, 0, 255 ), clamp( b, 0, 255 ), alpha );
}

//-----------------------------------------------------------------------------
// HUD element
//-----------------------------------------------------------------------------
DECLARE_HUDELEMENT( CHudGhCrosshair );

CHudGhCrosshair::CHudGhCrosshair( const char *pElementName ) :
	CHudElement( pElementName ), BaseClass( NULL, "HudGhCrosshair" )
{
	vgui::Panel *pParent = g_pClientMode->GetViewport();
	SetParent( pParent );

	// Same visibility rules as the stock crosshair element.
	SetHiddenBits( HIDEHUD_PLAYERDEAD | HIDEHUD_CROSSHAIR );
}

void CHudGhCrosshair::ApplySchemeSettings( IScheme *scheme )
{
	BaseClass::ApplySchemeSettings( scheme );
	SetPaintBackgroundEnabled( false );
	// Full-screen canvas; there is no HudLayout.res entry for this element.
	SetBounds( 0, 0, ScreenWidth(), ScreenHeight() );
}

bool CHudGhCrosshair::ShouldDraw()
{
	// gh_cross is the explicit master switch - the `crosshair` cvar is NOT
	// consulted (a runner may want the custom cross with `crosshair 0`).
	if ( !gh_cross.GetBool() )
		return false;

	C_BasePlayer *pPlayer = C_BasePlayer::GetLocalPlayer();
	if ( !pPlayer )
		return false;

	// Weapons that suppress their crosshair (e.g. zoomed crossbow) suppress
	// ours too, matching stock behavior.
	C_BaseCombatWeapon *pWeapon = pPlayer->GetActiveWeapon();
	if ( pWeapon && !pWeapon->ShouldDrawCrosshair() )
		return false;

	// Mirror of the stock CHudCrosshair::ShouldDraw visibility rules.
	bool bNeedsDraw =
		!engine->IsDrawingLoadingImage() &&
		!engine->IsPaused() &&
		g_pClientMode->ShouldDrawCrosshair() &&
		!( pPlayer->GetFlags() & FL_FROZEN ) &&
		( pPlayer->entindex() == render->GetViewEntity() ) &&
		!pPlayer->IsInVGuiInputMode() &&
		( pPlayer->IsAlive() || ( pPlayer->GetObserverMode() == OBS_MODE_IN_EYE ) );

	return bNeedsDraw && CHudElement::ShouldDraw();
}

void CHudGhCrosshair::Paint()
{
	int alpha = GhCross_GetAlpha();
	if ( alpha == 0 )
		return;

	// Keep the canvas covering the whole screen (resolution changes).
	if ( GetWide() != ScreenWidth() || GetTall() != ScreenHeight() )
		SetBounds( 0, 0, ScreenWidth(), ScreenHeight() );

	// Respect the engine crosshair position (offset/autoaim); falls back to
	// the exact screen center when nothing special is going on.
	float fx = ScreenWidth() / 2.0f, fy = ScreenHeight() / 2.0f;
	bool bBehindCamera = false;
	CHudCrosshair::GetDrawPosition( &fx, &fy, &bBehindCamera );
	if ( bBehindCamera )
		return;
	int cx = (int)fx;
	int cy = (int)fy;

	// Clamped inputs - garbage cvar values can never blow up the drawing.
	int size      = clamp( gh_cross_size.GetInt(), 0, 512 );
	int gap       = clamp( gh_cross_gap.GetInt(), 0, 512 );
	int thickness = clamp( gh_cross_thickness.GetInt(), 0, 64 );
	int oThick    = gh_cross_outline.GetBool() ? clamp( gh_cross_outline_thickness.GetInt(), 0, 64 ) : 0;
	int circleR   = clamp( gh_cross_circle_radius.GetInt(), 0, 512 );
	int dotSize   = clamp( gh_cross_dot_size.GetInt(), 0, 512 );

	Color clr = GhCross_ParseColor( gh_cross_color.GetString(), alpha );
	const char *dotStr = gh_cross_dot_color.GetString();
	Color dotClr = ( dotStr && dotStr[0] ) ? GhCross_ParseColor( dotStr, alpha ) : clr;
	Color outClr( 0, 0, 0, alpha );

	// The four line arms as filled rects (x0,y0)-(x1,y1), around the center.
	// Integer split of the thickness so even/odd thickness both stay centered.
	int tLo = thickness / 2;			// pixels below/left of center line
	int tHi = thickness - tLo;			// pixels above/right of center line

	int rects[4][4];
	bool used[4];
	// top
	used[0] = gh_cross_top_line.GetBool() && size > 0 && thickness > 0;
	rects[0][0] = cx - tLo; rects[0][1] = cy - gap - size;
	rects[0][2] = cx + tHi; rects[0][3] = cy - gap;
	// bottom
	used[1] = gh_cross_bottom_line.GetBool() && size > 0 && thickness > 0;
	rects[1][0] = cx - tLo; rects[1][1] = cy + gap;
	rects[1][2] = cx + tHi; rects[1][3] = cy + gap + size;
	// left
	used[2] = gh_cross_left_line.GetBool() && size > 0 && thickness > 0;
	rects[2][0] = cx - gap - size; rects[2][1] = cy - tLo;
	rects[2][2] = cx - gap;        rects[2][3] = cy + tHi;
	// right
	used[3] = gh_cross_right_line.GetBool() && size > 0 && thickness > 0;
	rects[3][0] = cx + gap; rects[3][1] = cy - tLo;
	rects[3][2] = cx + gap + size; rects[3][3] = cy + tHi;

	// Dot rect (shares the outline pass with the arms).
	int dLo = dotSize / 2;
	int dHi = dotSize - dLo;
	int dot[4] = { cx - dLo, cy - dLo, cx + dHi, cy + dHi };

	// 1) Black outline pass first, so the colored fill sits on top of it.
	if ( oThick > 0 )
	{
		surface()->DrawSetColor( outClr );
		for ( int i = 0; i < 4; i++ )
		{
			if ( !used[i] )
				continue;
			surface()->DrawFilledRect( rects[i][0] - oThick, rects[i][1] - oThick,
									   rects[i][2] + oThick, rects[i][3] + oThick );
		}
		if ( dotSize > 0 )
			surface()->DrawFilledRect( dot[0] - oThick, dot[1] - oThick,
									   dot[2] + oThick, dot[3] + oThick );
	}

	// 2) The colored arms.
	surface()->DrawSetColor( clr );
	for ( int i = 0; i < 4; i++ )
	{
		if ( used[i] )
			surface()->DrawFilledRect( rects[i][0], rects[i][1], rects[i][2], rects[i][3] );
	}

	// 3) Circle (concentric rings for thickness; DrawOutlinedCircle is 1px).
	if ( circleR > 0 )
	{
		int segments = clamp( circleR * 2, 24, 128 );
		int rings = Max( thickness, 1 );
		for ( int i = 0; i < rings && circleR - i > 0; i++ )
			surface()->DrawOutlinedCircle( cx, cy, circleR - i, segments );
	}

	// 4) Center dot on top of everything.
	if ( dotSize > 0 )
	{
		surface()->DrawSetColor( dotClr );
		surface()->DrawFilledRect( dot[0], dot[1], dot[2], dot[3] );
	}
}

//-----------------------------------------------------------------------------
// Reset + presets
//-----------------------------------------------------------------------------
static ConVar *s_GhCrossCvars[] =
{
	&gh_cross, &gh_cross_color, &gh_cross_alpha, &gh_cross_thickness,
	&gh_cross_size, &gh_cross_gap, &gh_cross_outline, &gh_cross_outline_thickness,
	&gh_cross_circle_radius, &gh_cross_dot_color, &gh_cross_dot_size,
	&gh_cross_top_line, &gh_cross_bottom_line, &gh_cross_left_line,
	&gh_cross_right_line, &gh_cross_hide_default,
};

static void GhCross_Reset_f( void )
{
	for ( int i = 0; i < ARRAYSIZE( s_GhCrossCvars ); i++ )
		s_GhCrossCvars[i]->Revert();
	Msg( "gh_cross: all crosshair settings reset to defaults.\n" );
}
static ConCommand gh_cross_reset( "gh_cross_reset", GhCross_Reset_f,
	"Reset all gh_cross_* crosshair settings to their defaults." );

// Presets start from defaults so earlier tweaking never leaks through.
static void GhCross_PresetBase()
{
	for ( int i = 0; i < ARRAYSIZE( s_GhCrossCvars ); i++ )
		s_GhCrossCvars[i]->Revert();
	gh_cross.SetValue( 1 );
}

static void GhCross_PresetDot_f( void )
{
	GhCross_PresetBase();
	gh_cross_size.SetValue( 0 );
	gh_cross_gap.SetValue( 0 );
	gh_cross_dot_size.SetValue( 3 );
	gh_cross_outline.SetValue( 1 );
	Msg( "gh_cross: dot preset applied.\n" );
}
static ConCommand gh_cross_preset_dot( "gh_cross_preset_dot", GhCross_PresetDot_f,
	"Custom crosshair preset: small center dot only." );

static void GhCross_PresetClassic_f( void )
{
	GhCross_PresetBase();
	gh_cross_size.SetValue( 10 );
	gh_cross_gap.SetValue( 3 );
	gh_cross_thickness.SetValue( 2 );
	Msg( "gh_cross: classic preset applied.\n" );
}
static ConCommand gh_cross_preset_classic( "gh_cross_preset_classic", GhCross_PresetClassic_f,
	"Custom crosshair preset: classic four lines." );

static void GhCross_PresetCircle_f( void )
{
	GhCross_PresetBase();
	gh_cross_size.SetValue( 0 );
	gh_cross_gap.SetValue( 0 );
	gh_cross_circle_radius.SetValue( 12 );
	gh_cross_thickness.SetValue( 1 );
	gh_cross_dot_size.SetValue( 2 );
	Msg( "gh_cross: circle preset applied.\n" );
}
static ConCommand gh_cross_preset_circle( "gh_cross_preset_circle", GhCross_PresetCircle_f,
	"Custom crosshair preset: circle with a center dot." );
