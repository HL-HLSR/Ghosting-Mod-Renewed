//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=============================================================================//

#include "cbase.h"
#include "usermessages.h"
#include "shake.h"
#include "voice_gamemgr.h"

// NVNT include to register in haptic user messages
#include "haptics/haptic_msgs.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

void RegisterUserMessages( void )
{
	usermessages->Register( "Geiger", 1 );
	usermessages->Register( "Train", 1 );
	usermessages->Register( "HudText", -1 );
	usermessages->Register( "SayText", -1 );
	usermessages->Register( "SayText2", -1 );
	usermessages->Register( "TextMsg", -1 );
	usermessages->Register( "HudMsg", -1 );
	usermessages->Register( "ResetHUD", 1);		// called every respawn
	usermessages->Register( "GameTitle", 0 );
	usermessages->Register( "ItemPickup", -1 );
	usermessages->Register( "ShowMenu", -1 );
	usermessages->Register( "Shake", 13 );
	usermessages->Register( "Fade", 10 );
	usermessages->Register( "VGUIMenu", -1 );	// Show VGUI menu
	usermessages->Register( "Rumble", 3 );	// Send a rumble to a controller
	usermessages->Register( "Battery", 2 );
	usermessages->Register( "Damage", 18 );		// BUG: floats are sent for coords, no variable bitfields in hud & fixed size Msg
	usermessages->Register( "VoiceMask", VOICE_MAX_PLAYERS_DW*4 * 2 + 1 );
	usermessages->Register( "RequestState", 0 );
	usermessages->Register( "CloseCaption", -1 ); // Show a caption (by string id number)(duration in 10th of a second)
	usermessages->Register( "HintText", -1 );	// Displays hint text display
	usermessages->Register( "KeyHintText", -1 );	// Displays hint text display
	usermessages->Register( "SquadMemberDied", 0 );
	usermessages->Register( "AmmoDenied", 2 );
	usermessages->Register( "CreditsMsg", 1 );
	usermessages->Register( "LogoTimeMsg", 4 );
	usermessages->Register( "AchievementEvent", -1 );
	usermessages->Register( "UpdateJalopyRadar", -1 );
	usermessages->Register( "BlaTimer_Time", -1 );
	usermessages->Register( "GhostHud_AddGhost", -1 );
	usermessages->Register( "GhostHud_RemoveGhost", -1 );
	usermessages->Register( "GhostHud_UpdateGhost", -1 );
	usermessages->Register( "GhostChat", -1 );			// online chat: name + message
	usermessages->Register( "GhEmoteRoom", -1 );		// twitch numeric channel id, for 7TV lookup
	usermessages->Register( "GhEmotePack", -1 );		// ghost server 7TV pack, tagged set:/user:/twitch:
	// One "this word is that emote id" pairing, learned from a message's own
	// emotes tag. Two strings, variable length, so -1.
	usermessages->Register( "GhEmoteTwitch", -1 );		// twitch emote: word + emote id
	// Somebody else sprayed: name + spray id + world position. No pixels - the
	// blob is a file on disk that server.dll already wrote, and client.dll is
	// the side that decides whether it is really a picture. A usermessage could
	// not carry one anyway: MAX_USER_MSG_DATA is 255 bytes.
	usermessages->Register( "GhSprayStamp", -1 );
	usermessages->Register( "GhostOnlineState", 1 );	// 1 byte: connected to ghost server or not
	usermessages->Register( "GhostForceMap", -1 );		// race: map name to load
	usermessages->Register( "GhostServerPause", -1 );	// race: byte on/off + overlay label
	usermessages->Register( "GhostRaceStatus", -1 );	// race: run ptr (long) + status byte + isRunner byte
	usermessages->Register( "GhostPlaySound", -1 );		// race: 2D sound path to play on the client
	usermessages->Register( "GhostSpectate", -1 );		// spectate: spectator run ptr (long) + target ghost name
	usermessages->Register( "GhostSpecHud", -1 );		// spectate HUD: active byte + target name + mode byte
	// The watched runner's own key layout, for the key panel: count byte, then
	// that many (key name, GhostKeyBit_t) pairs. Sent alongside GhostSpecHud, so
	// it re-syncs on every spectate change and after every level load. Count 0
	// means "no layout" - an online ghost, or a run recorded before the file
	// carried one - and the client falls back to the viewer's own binds.
	usermessages->Register( "GhostSpecKeys", -1 );
	// Reserved slot: keeps the message numbers of existing demos. The HUD that
	// reads it belongs to the verification module (gh_verify_api.h).
	usermessages->Register( "RunComplete", -1 );
	// presence: running byte + completed byte + run length in ticks (float).
	// Fixed size, so the length is declared instead of -1.
	usermessages->Register( "GhTimerState", 6 );

#ifndef _X360
	// NVNT register haptic user messages
	RegisterHapticMessages();
#endif
	// A text plate on the HUD (client gh_plate.h): its text. Last, so every message above keeps its
	// number in existing demos.
	usermessages->Register( "GhPlate", -1 );
}
