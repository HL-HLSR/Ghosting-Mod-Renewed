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
#include <vgui/VGUI.h>			// vgui::HFont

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

// Like GH_GetHudColor, but a red-dominant source colour is a warning and keeps
// its red: DamagedFg / BrightDamagedFg (low health, empty clip) and the aux
// power bar below 25%, the same rule hud_quickinfo and hud_flashlight follow.
// Blends in between, so the HudAnimations ramp from the normal yellow into the
// red fades into red rather than jumping. Alpha follows GH_GetHudColor.
Color GH_GetHudColorKeepWarnings( const Color &baseColor );

// Gated variants: recolor only when the matching gh_hud_color_affects_* is on.
Color GH_GetHudColorForCrosshair( const Color &baseColor );
Color GH_GetHudColorForDamage( const Color &baseColor );

// False when gh_hud_bg is 0, meaning HUD elements should skip the dark plate
// behind them and draw only their text/numbers. Checked at paint time rather
// than toggling SetPaintBackgroundEnabled, because elements like CHudAmmo
// re-enable their own background on every weapon change and would clobber it.
bool GH_ShouldPaintHudBackground();

// The HUD's typeface: the numbers and the captions beside them.
//
// Returns schemeFont untouched unless gh_hud_font names a face. Otherwise a
// face/weight/outline override, built at the SIZE of the font it replaces and
// scaled by gh_hud_fontscale. Matching the source size is what lets one setting
// cover every size the HUD uses: the small secondary digits stay smaller than
// the big ones, and a caption stays smaller than the number it labels.
//
// One handle per distinct face/size/weight/flags, created once and reused: vgui
// has CreateFont and no matching destroy, so building a handle per frame would
// leak fonts, and re-glyphing one handle in place would leave its cached glyph
// bitmaps stale (drawn stretched or in the old face).
vgui::HFont GH_GetHudFont( vgui::HFont schemeFont );

// False when gh_hud_labels is 0, meaning HUD elements should skip their text
// caption and draw only their numbers. Checked at paint time rather than by
// clearing the label text, because Reset()/Init() re-set it on every map load -
// and on the ammo panels the icon position is measured off the label string, so
// an empty label would silently move the icon as well.
bool GH_ShouldPaintHudLabels();

// False when gh_hud_icons is 0, meaning the ammo panels should skip the
// ammo-type glyph above their caption. Separate from the caption switch: the
// word is redundant with the number, the icon is not.
bool GH_ShouldPaintHudIcons();

// True for the name of a HUD look or layout setting (the gh_hud_reset list).
// Only compares names: safe on any thread.
bool GH_IsHudSettingName( const char *pszName );

// gh_classic_font 1 again after ClientModeShared::ReloadScheme put the viewport
// back on the stock ClientScheme, or after a panel was made on it (the LOADING /
// PAUSED plaque). Does nothing while it is 0.
void GhClassicFont_Reapply();

#endif // GH_HUD_COLOR_H
