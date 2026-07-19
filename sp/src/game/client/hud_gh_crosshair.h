//=============================================================================
// gh_cross - custom configurable crosshair for Ghosting Mod.
// Inspired by the MIT-licensed BunnymodXT crosshair settings by YaLTeR.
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
