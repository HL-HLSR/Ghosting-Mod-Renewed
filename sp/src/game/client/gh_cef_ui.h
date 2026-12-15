#ifndef GH_CEF_UI_H
#define GH_CEF_UI_H
#ifdef _WIN32
#pragma once
#endif

#include <vgui/VGUI.h>

class IGameUI;

//=============================================================================
// gh_cef_ui - Native Lightweight WebView2 (Edge Chromium) GameUI replacement
// integrated directly into Ghosting Mod: Renewed (client.dll).
//
// Replaces GameUI's main menu & pause menu via IGameUI::SetMainMenuOverride()
// with a transparent DWM-composited WebView2 overlay over the live 3D map.
// Controlled by ConVar `gh_cef_ui` (1 = WebView2 menu, 0 = VGUI menu).
//=============================================================================

// True when gh_cef_ui is enabled on a supported platform (Windows).
bool GhCefUi_IsWantActive();

// True while the WebView2 main menu override is installed and active.
bool GhCefUi_IsActive();

// True when CEF HUD is active (gh_cef_ui 1 && gh_cef_hud 1).
bool GhCefUi_IsHudActive();

// True when stock HL2 VGUI HUD elements should be hidden because the CEF HUD replaces them.
bool GhCefUi_ShouldHideVguiHud( const char *pszElementName );

// Called every frame from CGhMainMenuSystem::Update via GhMainMenu_SyncOverride.
void GhCefUi_SyncOverride( IGameUI *pGameUI, vgui::VPANEL basePanel, bool bGameUIVisible );

// Called from CGhMainMenuSystem::Shutdown before VGUI teardown.
void GhCefUi_Shutdown( IGameUI *pGameUI );

#endif // GH_CEF_UI_H
