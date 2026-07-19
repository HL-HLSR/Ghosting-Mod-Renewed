//=============================================================================
// gh_hud_color - global runtime HUD recolor (like the old HL2 HUD color packs,
// but a single C++ override instead of swapped resource files).
// Purely visual. See gh_hud_color.cpp for the cvars/presets.
//=============================================================================
#ifndef GH_HUD_COLOR_H
#define GH_HUD_COLOR_H
#ifdef _WIN32
#pragma once
#endif

#include "Color.h"

// True when the override is active (gh_hud_color_enable 1).
bool GH_IsHudColorEnabled();

// Parses gh_hud_color "R G B" into r/g/b (clamped 0-255; falls back to white
// on parse failure). Returns false when the string could not be parsed.
bool GH_ParseHudColor( int &r, int &g, int &b );

// The workhorse: returns baseColor untouched when the override is off;
// otherwise replaces its RGB with gh_hud_color and keeps baseColor's alpha
// (so element fades / HudAnimations alpha keep working). gh_hud_color_alpha
// >= 0 additionally overrides the alpha.
Color GH_GetHudColor( const Color &baseColor );

// Same, but with an explicit alpha override taking precedence over both the
// base alpha and gh_hud_color_alpha (-1 = behave like GH_GetHudColor).
Color GH_GetHudColorWithAlpha( const Color &baseColor, int alphaOverride );

// Gated variants: recolor only when the matching gh_hud_color_affects_* is on.
Color GH_GetHudColorForCrosshair( const Color &baseColor );
Color GH_GetHudColorForDamage( const Color &baseColor );

#endif // GH_HUD_COLOR_H
