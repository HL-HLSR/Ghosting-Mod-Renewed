//=============================================================================
// gh_hud_layout - shared implementation of the gh_<element>_align/_x/_y layout
// overrides. HudLayout.res still decides the default spot and the panel size;
// these move it from there. The values are re-asserted every frame because
// LoadControlSettings runs again on every resolution change and on
// hud_reloadscheme, which would otherwise silently undo a one-shot SetPos.
//
// Factored out instead of copied four more times: bla_speedmeter.cpp and
// hud_timer.cpp keep their own copies (the timer's deliberately differs - it
// aligns its drawn plate, not its oversized panel), but HEALTH, SUIT, AMMO and
// AMMO2 are .res panels and would have been four identical copies of the same
// clamp and SetPos guard. AMMO is also moved and resized by HudAnimations,
// which is why the base and the size are tracked live below.
//
// Include AFTER cbase.h (it relies on clamp/Max from there) and BEFORE
// tier0/memdbgon.h.
//=============================================================================
#ifndef GH_HUD_LAYOUT_H
#define GH_HUD_LAYOUT_H
#ifdef _WIN32
#pragma once
#endif

#include "convar.h"
#include <vgui/ISurface.h>
#include <vgui/IScheme.h>
#include <vgui_controls/Controls.h>
#include <vgui_controls/Panel.h>

// The align-0 anchor. Captured in ApplySettings BEFORE anything moves the panel
// - re-reading it later would anchor against a position this code had already
// offset, and every hud_reloadscheme would compound the offset (gh_*_x 10
// becomes 20, then 30).
//
// The .res spot is only the STARTING base, though. HudAnimations.txt moves and
// resizes HudAmmo per weapon (WeaponUsesClips -> r150, WeaponDoesNotUseClips ->
// r118, WeaponUsesSecondaryAmmo -> r222 to clear HudAmmoSecondary), and pinning
// the panel to the .res r150 put the primary counter right on top of the alt
// one. So the base follows whoever else last placed the panel: any position
// that is not the one this code wrote is the new unshifted spot.
struct GhHudLayoutAnchor
{
	GhHudLayoutAnchor() : bHave( false ), bMoved( false ), x( 0 ), y( 0 ), wide( 0 ), tall( 0 ),
		baseX( 0 ), baseY( 0 ), lastX( 0 ), lastY( 0 ) {}

	void Capture( vgui::Panel *pPanel )
	{
		pPanel->GetBounds( x, y, wide, tall );
		baseX = x;
		baseY = y;
		bHave = true;
		// Вёрстка только что расставила панель заново, значит нашего смещения
		// на ней нет.
		bMoved = false;
	}

	bool bHave;
	// Двигали ли МЫ эту панель. Без этого признака возврат «на исходную» стал бы
	// принудительной установкой позиции каждый кадр - и любая неточность в
	// снятой позиции превращалась бы в постоянное смещение, вместо того чтобы
	// просто не сработать. Именно так счётчики патронов наехали друг на друга.
	bool bMoved;
	int x, y, wide, tall;	// what HudLayout.res handed the panel
	int baseX, baseY;		// the unshifted spot: .res, or where an animation put it
	int lastX, lastY;		// where this code last left the panel (valid while bMoved)
};

// Re-applies gh_<element>_align/_x/_y on top of whatever HudLayout.res last set.
// Call from ApplySettings, ApplySchemeSettings and OnThink: any of the three can
// be the one that runs last after a resolution change or hud_reloadscheme.
inline void GH_ApplyHudLayoutConVars( vgui::Panel *pPanel, GhHudLayoutAnchor &anchor,
									  const ConVar &alignVar, const ConVar &xVar, const ConVar &yVar )
{
	// Before the .res has been applied there is nothing to offset from, so the
	// convars do nothing at all rather than positioning against garbage.
	if ( !pPanel || !anchor.bHave )
		return;

	int curX, curY;
	pPanel->GetPos( curX, curY );

	// Someone else placed the panel since our last write - LoadControlSettings,
	// or a HudAnimations Position track mid-slide - so that is the new base.
	// While we are not moving it at all, the base is simply wherever it is.
	// During a slide this re-reads every frame, so the offset rides the slide
	// and the panel settles at the animation's target plus the offset.
	if ( !anchor.bMoved || curX != anchor.lastX || curY != anchor.lastY )
	{
		anchor.baseX = curX;
		anchor.baseY = curY;
	}

	const int align = clamp( alignVar.GetInt(), 0, 9 );
	const int cvx = xVar.GetInt();
	const int cvy = yVar.GetInt();

	// Nothing asked for: strip our offset and nothing else, and in particular do
	// NOT run the panel through the on-screen clamp below. These are stock
	// elements whose .res block the player may have edited - parking a HUD
	// element off-screen is the usual way to hide one, and at default values
	// this feature must not undo that. The base is the unshifted spot, so
	// restoring it is a no-op when an animation has just placed the panel.
	//
	// Возврат ТОЛЬКО если двигали мы. Иначе это не «вернуть на место», а
	// «ставить позицию каждый кадр» - и стоит снятой позиции оказаться хоть
	// немного не той, панель уезжает туда навсегда. Ровно так счётчик патронов
	// наехал на счётчик альтернативных после сброса.
	if ( align == 0 && cvx == 0 && cvy == 0 )
	{
		if ( anchor.bMoved )
		{
			if ( curX != anchor.baseX || curY != anchor.baseY )
				pPanel->SetPos( anchor.baseX, anchor.baseY );
			anchor.bMoved = false;
		}
		return;
	}

	// Offsets are authored in 640x480 HudLayout space so a config moved between
	// machines lands in the same visual spot on both.
	const int dx = vgui::scheme()->GetProportionalScaledValueEx( pPanel->GetScheme(), cvx );
	const int dy = vgui::scheme()->GetProportionalScaledValueEx( pPanel->GetScheme(), cvy );

	// Live size, not the .res capture: HudAnimations resizes HudAmmo per weapon
	// (100 / 132 wide against the .res 136), and the presets and the clamp have
	// to measure the panel as it is now.
	int wide, tall;
	pPanel->GetSize( wide, tall );

	int x = anchor.baseX;
	int y = anchor.baseY;

	// Screen space, not parent space. These panels are children of the viewport,
	// which is fullscreen in this build, so this matches what bla_speedmeter.cpp
	// uses - a player tuning gh_health_x against gh_speedmeter_x gets identical
	// behaviour.
	int sw, sh;
	vgui::surface()->GetScreenSize( sw, sh );

	if ( align > 0 )
	{
		const int col = ( align - 1 ) % 3;	// 0 = left, 1 = center, 2 = right
		const int row = ( align - 1 ) / 3;	// 0 = top,  1 = middle, 2 = bottom

		x = ( col == 0 ) ? 0 : ( col == 1 ) ? ( sw - wide ) / 2 : ( sw - wide );
		y = ( row == 0 ) ? 0 : ( row == 1 ) ? ( sh - tall ) / 2 : ( sh - tall );
	}

	x += dx;
	y += dy;

	// Keep the panel on screen whatever the user types, so it cannot be lost off
	// an edge with no way back except editing the config by hand.
	x = clamp( x, 0, Max( 0, sw - wide ) );
	y = clamp( y, 0, Max( 0, sh - tall ) );

	// Compared before setting: this runs every frame from OnThink, and an
	// unconditional SetPos would invalidate the layout on every frame.
	if ( curX != x || curY != y )
		pPanel->SetPos( x, y );

	// Отмечено даже когда позиция совпала: важно не «сдвинули ли только что», а
	// «стоит ли панель по нашей воле» - от этого зависит, надо ли её возвращать,
	// когда переменные обнулят.
	anchor.lastX = x;
	anchor.lastY = y;
	anchor.bMoved = true;
}

#endif // GH_HUD_LAYOUT_H
