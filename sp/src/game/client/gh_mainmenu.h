#ifndef GH_MAINMENU_H
#define GH_MAINMENU_H
#ifdef _WIN32
#pragma once
#endif

//=============================================================================
// gh_mainmenu - Half-Life 2 20th Anniversary Desktop VGUI Main Menu & Pause Menu
// ported to Source SDK 2013 (Windows & Linux) via IGameUI::SetMainMenuOverride.
//
// Features:
//   - GorDIN proportional menu typography & HL2EP2 vector logo from SourceScheme
//   - Category navigation (main -> Half-Life 2 / Episode One / Episode Two / Extras)
//   - Dynamic HLSR episode detection: hides uninstalled episodes, switches to
//     installed ones via HLSR presence bridge or standalone relaunch
//   - 20th Anniversary Pause Menu (Resume / Load / Save / Find Servers / Options /
//     Return to Main Menu confirmation / Quit)
//   - Native integration of Ghosting Mod's Find Servers and online Disconnect /
//     Start race actions in the same proportional GorDIN visual style
//=============================================================================

// True while the 20th Anniversary custom main menu override is active.
bool GhMainMenu_IsActive();

// True once the main menu has finished its initial startup reveal fade (or when gh_new_ui is off).
bool GhMainMenu_IsSettled();

// Switches the main menu category ("main", "hl2", "episodic", "ep2", "extras").
void GhMainMenu_SwitchCategory( const char *pszCategory );

#endif // GH_MAINMENU_H
