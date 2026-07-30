//=============================================================================
// gh_cross - custom configurable crosshair for Ghosting Mod.
// The gh_cross_* variables are adapted from the bxt_cross* set of Bunnymod XT
// (MIT License, https://github.com/YaLTeR/BunnymodXT). Drawing is an
// independent Source SDK implementation; see hud_gh_crosshair.cpp for the full
// attribution and THIRD_PARTY_NOTICES.txt for the license text.
// Purely visual: lines/gap/outline/circle/dot, all driven by gh_cross_* cvars.
//=============================================================================
#ifndef HUD_GH_CROSSHAIR_H
#define HUD_GH_CROSSHAIR_H
#ifdef _WIN32
#pragma once
#endif

#include "hudelement.h"
#include <vgui_controls/Panel.h>

namespace vgui
{
	class IScheme;
};

class CHudGhCrosshair : public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE( CHudGhCrosshair, vgui::Panel );
public:
	CHudGhCrosshair( const char *pElementName );

	virtual bool ShouldDraw();

protected:
	virtual void ApplySchemeSettings( vgui::IScheme *scheme );
	virtual void Paint();
};

// True while the custom crosshair is on AND set to replace the stock one -
// CHudCrosshair::ShouldDraw uses this to hide the default weapon crosshair.
bool GhCross_ReplacesDefaultCrosshair();

#endif // HUD_GH_CROSSHAIR_H
