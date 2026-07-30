//=============================================================================
// gh_hud_color - global runtime HUD recolor.
// One RGB cvar recolors the whole HUD immediately, no resource swapping and
// no restart. Alpha is preserved per element so fades/animations keep working.
//=============================================================================
#include "cbase.h"
#include "gh_hud_color.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Default is the classic HL2 HUD yellow (ClientScheme.res FgColor "255 220 0"),
// so the enabled-by-default override looks exactly like stock HL2.
static ConVar gh_hud_color( "gh_hud_color", "255 220 0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"HUD color override as \"R G B\" (0-255 each). Used when gh_hud_color_enable is 1." );
static ConVar gh_hud_color_enable( "gh_hud_color_enable", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Enable the global HUD color override (0 = stock scheme colors)." );
static ConVar gh_hud_color_alpha( "gh_hud_color_alpha", "-1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"HUD alpha override 0-255; -1 keeps each element's own alpha/fades." );
static ConVar gh_hud_color_affects_crosshair( "gh_hud_color_affects_crosshair", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Also recolor the default weapon crosshair (0/1)." );
static ConVar gh_hud_color_affects_damage( "gh_hud_color_affects_damage", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Also recolor the damage indicator flashes; 0 keeps them red/orange." );

bool GH_IsHudColorEnabled()
{
	return gh_hud_color_enable.GetBool();
}

bool GH_ParseHudColor( int &r, int &g, int &b )
{
	// Fallback is white so a broken string is obvious but never invisible.
	r = g = b = 255;
	const char *s = gh_hud_color.GetString();
	int pr, pg, pb;
	if ( !s || sscanf( s, "%d %d %d", &pr, &pg, &pb ) != 3 )
		return false;
	r = clamp( pr, 0, 255 );
	g = clamp( pg, 0, 255 );
	b = clamp( pb, 0, 255 );
	return true;
}

Color GH_GetHudColorWithAlpha( const Color &baseColor, int alphaOverride )
{
	if ( !gh_hud_color_enable.GetBool() )
		return baseColor;

	int r, g, b;
	GH_ParseHudColor( r, g, b );

	// Element alpha survives by default so fades/HudAnimations keep working.
	int a = baseColor.a();
	if ( alphaOverride >= 0 )
		a = clamp( alphaOverride, 0, 255 );
	else if ( gh_hud_color_alpha.GetInt() >= 0 )
		a = clamp( gh_hud_color_alpha.GetInt(), 0, 255 );

	return Color( r, g, b, a );
}

Color GH_GetHudColor( const Color &baseColor )
{
	return GH_GetHudColorWithAlpha( baseColor, -1 );
}

Color GH_GetHudColorForCrosshair( const Color &baseColor )
{
	if ( !gh_hud_color_affects_crosshair.GetBool() )
		return baseColor;
	return GH_GetHudColor( baseColor );
}

Color GH_GetHudColorForDamage( const Color &baseColor )
{
	if ( !gh_hud_color_affects_damage.GetBool() )
		return baseColor;
	return GH_GetHudColor( baseColor );
}

//-----------------------------------------------------------------------------
// Presets
//-----------------------------------------------------------------------------
static void GhHudColor_Reset_f( void )
{
	gh_hud_color_enable.SetValue( 0 );
	gh_hud_color.SetValue( "255 220 0" );	// classic HL2 yellow (the default)
	gh_hud_color_alpha.SetValue( -1 );
	Msg( "gh_hud_color: override disabled, stock HUD colors restored.\n" );
}
static ConCommand gh_hud_color_reset( "gh_hud_color_reset", GhHudColor_Reset_f,
	"Disable the HUD color override and restore stock colors." );

static void GhHudColor_White_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "255 255 255" );
	Msg( "gh_hud_color: white.\n" );
}
static ConCommand gh_hud_color_white( "gh_hud_color_white", GhHudColor_White_f,
	"HUD color preset: white." );

static void GhHudColor_Green_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "0 255 0" );
	Msg( "gh_hud_color: green.\n" );
}
static ConCommand gh_hud_color_green( "gh_hud_color_green", GhHudColor_Green_f,
	"HUD color preset: green." );

static void GhHudColor_Blue_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "0 180 255" );
	Msg( "gh_hud_color: blue.\n" );
}
static ConCommand gh_hud_color_blue( "gh_hud_color_blue", GhHudColor_Blue_f,
	"HUD color preset: blue/cyan." );

static void GhHudColor_Orange_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "255 160 0" );
	Msg( "gh_hud_color: orange.\n" );
}
static ConCommand gh_hud_color_orange( "gh_hud_color_orange", GhHudColor_Orange_f,
	"HUD color preset: orange." );
