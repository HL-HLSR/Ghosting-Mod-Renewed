"GameMenu"
{
	// Shown only while connected to a ghost server: GameUI has no such flag, so
	// client.dll (gh_serverlist.cpp) takes the two out of the menu while not
	// connected. It finds them by label: keep both labels as they are.
	"GhDisconnect"
	{
		"label" "#GameUI_GameMenu_Disconnect"
		"command" "engine gh_servers_disconnect"
		"InGameOrder" "1"
	}
	"GhRace"
	{
		"label" "START RACE"
		"command" "engine gh_servers_race"
		"InGameOrder" "2"
		"OnlyInGame" "1"
	}
	"1"
	{
		"label" "#GameUI_GameMenu_ResumeGame"
		"command" "ResumeGame"
		"InGameOrder" "10"
		"OnlyInGame" "1"
	}
	"4"	
	{
		"label" "#GameUI_GameMenu_NewGame"
		"command" "OpenNewGameDialog"
		"InGameOrder" "30"
		"notmulti" "1"
	}
	"5"	
	{
		"label" "#GameUI_OtherA"
		"command" "OpenBonusMapsDialog"
		"InGameOrder" "40"
		"notmulti" "1"
	}
	"6"
	{
		"label" "#GameUI_GameMenu_LoadGame"
		"command" "OpenLoadGameDialog"
		"InGameOrder" "30"
		"notmulti" "1"
	}
	"6_5"
	{
		"label" "#GameUI_GameMenu_FindServers"
		"command" "engine gh_servers"
		"InGameOrder" "35"
		"notmulti" "1"
	}
	"7"
	{
		"label" "#GameUI_GameMenu_SaveGame"
		"command" "OpenSaveGameDialog"
		"InGameOrder" "20"
		"notmulti" "1"
		"OnlyInGame" "1"
	}
	"7_5"
	{
		"label" "#GameUI_GameMenu_ActivateVR"
		"command" "engine vr_activate"
		"InGameOrder" "40"
		"OnlyWhenVREnabled" "1"
		"OnlyWhenVRInactive" "1"
	}
	"7_6"
	{
		"label" "#GameUI_GameMenu_DeactivateVR"
		"command" "engine vr_deactivate"
		"InGameOrder" "40"
		"OnlyWhenVREnabled" "1"
		"OnlyWhenVRActive" "1"
	}
	"8"
	{
		"label" "#GameUI_Controller"
		"command" "OpenControllerDialog"
		"InGameOrder" "60"
		"ConsoleOnly" "1"
	}
	"9"
	{
		"label" "#GameUI_GameMenu_Options"
		"command" "OpenOptionsDialog"
		"InGameOrder" "70"
	}
	"10"
	{
		"label" "#GameUI_GameMenu_Quit"
		"command" "Quit"
		"InGameOrder" "80"
	}
}

