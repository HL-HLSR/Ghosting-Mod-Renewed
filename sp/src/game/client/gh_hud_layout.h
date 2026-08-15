//=============================================================================
// gh_hud_layout - shared implementation of the gh_<element>_align/_x/_y layout
// overrides. HudLayout.res still decides the default spot and the panel size;
// these move it from there. The values are re-asserted every frame because
// LoadControlSettings runs again on every resolution change and on
// hud_reloadscheme, which would otherwise silently undo a one-shot SetPos.
//
// Factored out instead of copied four more times: bla_speedmeter.cpp and
// hud_timer.cpp keep their own copies untouched (the timer's deliberately
// differs - it reads its size live because ApplySchemeSettings grows it
// afterwards), but HEALTH, SUIT, AMMO and AMMO2 are fixed-size .res panels and
// would have been four identical copies of the same clamp and SetPos guard.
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

// The align-0 anchor: the bounds HudLayout.res last handed the panel. Captured
// in ApplySettings BEFORE anything moves the panel - re-reading it later would
// anchor against a position this code had already offset, and every
// hud_reloadscheme would compound the offset (gh_*_x 10 becomes 20, then 30).
struct GhHudLayoutAnchor
{
	GhHudLayoutAnchor() : bHave( false ), bMoved( false ), x( 0 ), y( 0 ), wide( 0 ), tall( 0 ) {}

	void Capture( vgui::Panel *pPanel )
	{
		pPanel->GetBounds( x, y, wide, tall );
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
	int x, y, wide, tall;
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

	const int align = clamp( alignVar.GetInt(), 0, 9 );
	const int cvx = xVar.GetInt();
	const int cvy = yVar.GetInt();

	// Nothing asked for: put the panel back exactly where HudLayout.res had it,
	// and in particular do NOT run it through the on-screen clamp below. These
	// are stock elements whose .res block the player may have edited - parking a
	// HUD element off-screen is the usual way to hide one, and at default values
	// this feature must not undo that. The anchor IS that .res position, so
	// restoring it is a no-op in the normal case.
	//
	// Возврат ТОЛЬКО если двигали мы. Иначе это не «вернуть на место», а
	// «ставить позицию каждый кадр» - и стоит снятой позиции оказаться хоть
	// немного не той, панель уезжает туда навсегда. Ровно так счётчик патронов
	// наехал на счётчик альтернативных после сброса.
	if ( align == 0 && cvx == 0 && cvy == 0 )
	{
		if ( anchor.bMoved )
		{
			pPanel->SetPos( anchor.x, anchor.y );
			anchor.bMoved = false;
		}
		return;
	}

	// Offsets are authored in 640x480 HudLayout space so a config moved between
	// machines lands in the same visual spot on both.
	const int dx = vgui::scheme()->GetProportionalScaledValueEx( pPanel->GetScheme(), cvx );
	const int dy = vgui::scheme()->GetProportionalScaledValueEx( pPanel->GetScheme(), cvy );

	int x = anchor.x;
	int y = anchor.y;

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

		x = ( col == 0 ) ? 0 : ( col == 1 ) ? ( sw - anchor.wide ) / 2 : ( sw - anchor.wide );
		y = ( row == 0 ) ? 0 : ( row == 1 ) ? ( sh - anchor.tall ) / 2 : ( sh - anchor.tall );
	}

	x += dx;
	y += dy;

	// Keep the panel on screen whatever the user types, so it cannot be lost off
	// an edge with no way back except editing the config by hand.
	x = clamp( x, 0, Max( 0, sw - anchor.wide ) );
	y = clamp( y, 0, Max( 0, sh - anchor.tall ) );

	// Compared before setting: this runs every frame from OnThink, and an
	// unconditional SetPos would invalidate the layout on every frame.
	int curX, curY;
	pPanel->GetPos( curX, curY );
	if ( curX != x || curY != y )
		pPanel->SetPos( x, y );

	// Отмечено даже когда позиция совпала: важно не «сдвинули ли только что», а
	// «стоит ли панель по нашей воле» - от этого зависит, надо ли её возвращать,
	// когда переменные обнулят.
	anchor.bMoved = true;
}

#endif // GH_HUD_LAYOUT_H
