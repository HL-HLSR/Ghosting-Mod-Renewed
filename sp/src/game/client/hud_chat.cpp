//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose:
//
//=============================================================================//

#include "cbase.h"
#include "hud_chat.h"
#include "hud.h"
#include "hud_macros.h"
#include "text_message.h"
#include "vguicenterprint.h"
#include "hud_basechat.h"
#include "iclientmode.h"
#include "engine/IEngineSound.h"
#include <vgui/ILocalize.h>



DECLARE_HUDELEMENT( CHudChat );

DECLARE_HUD_MESSAGE( CHudChat, SayText );
DECLARE_HUD_MESSAGE( CHudChat, SayText2 );
DECLARE_HUD_MESSAGE( CHudChat, TextMsg );
DECLARE_HUD_MESSAGE( CHudChat, GhostChat );
DECLARE_HUD_MESSAGE( CHudChat, GhostOnlineState );

//=====================
//CHudChat
//=====================

CHudChat::CHudChat( const char *pElementName ) : BaseClass( pElementName )
{
	m_bGhostOnline = false;
}

void CHudChat::Init( void )
{
	BaseClass::Init();

	HOOK_HUD_MESSAGE( CHudChat, SayText );
	HOOK_HUD_MESSAGE( CHudChat, SayText2 );
	HOOK_HUD_MESSAGE( CHudChat, TextMsg );
	HOOK_HUD_MESSAGE( CHudChat, GhostChat );
	HOOK_HUD_MESSAGE( CHudChat, GhostOnlineState );
}

//-----------------------------------------------------------------------------
// Purpose: A chat message relayed by the dedicated ghost server (or echoed
//          locally in solo). Format on the wire: name string + message string.
//-----------------------------------------------------------------------------
// Strip control bytes (< 0x20 and 0x7F) in place. The chat renderer treats
// low bytes 1-8 as color codes; we only ever want the ones WE put in the
// format string, never ones smuggled inside a network-supplied name/text.
static void StripControlChars( char *s )
{
	char *w = s;
	for ( char *r = s; *r; r++ )
	{
		unsigned char c = (unsigned char)*r;
		if ( c >= 0x20 && c != 0x7F )
			*w++ = *r;
	}
	*w = '\0';
}

void CHudChat::MsgFunc_GhostChat( bf_read &msg )
{
	int kind = msg.ReadByte();		// 0 = chat, 1 = system (join/leave/kick/etc.)
	char szName[64];
	char szText[256];

	msg.ReadString( szName, sizeof( szName ) );
	msg.ReadString( szText, sizeof( szText ) );

	// Цвет ника - цвет призрака отправителя, его подобрал server.dll.
	// Читается всегда: сообщение одно на оба вида, и системные строки тоже
	// несут эти три байта, просто не используют их.
	int r = msg.ReadByte();
	int g = msg.ReadByte();
	int b = msg.ReadByte();
	if ( msg.IsOverflowed() )
	{
		// Сообщение от сборки без цвета - прежний жёлтый
		r = 255; g = 220; b = 70;
	}

	// Defense in depth: never trust the relayed name/text to be free of color
	// codes or escapes, even though the server sanitizes too.
	StripControlChars( szName );
	StripControlChars( szText );

	if ( kind == 1 )
	{
		// System line: single colored message, no "name:" prefix, no sound.
		if ( !szText[0] )
			return;
		ChatPrintf( 0, CHAT_FILTER_NONE, "%c%s", COLOR_PLAYERNAME, szText );
		return;
	}

	if ( !szName[0] || !szText[0] )
		return;

	if ( Q_stricmp( szName, "SERVER" ) == 0 )
	{
		// Host/broadcast messages: red "SERVER" so they're unmistakably the server,
		// not a player. (The nickname "SERVER" is reserved server-side.)
		SetCustomColor( g_ColorRed );
		ChatPrintf( 0, CHAT_FILTER_NONE, "%c%s%c: %s", COLOR_CUSTOM, szName, COLOR_NORMAL, szText );
	}
	else
	{
		// Ник в цвете призрака, текст обычным цветом: в лобби на десяток
		// человек одинаково жёлтые ники не сопоставлялись с тем, кто где
		// бежит, а цвет призрака игрок и так уже выбрал для себя сам.
		SetCustomColor( Color( r, g, b, 255 ) );
		ChatPrintf( 0, CHAT_FILTER_NONE, "%c%s%c: %s", COLOR_CUSTOM, szName, COLOR_NORMAL, szText );
	}

	// Same notification sound HL2DM plays for incoming chat.
	CLocalPlayerFilter filter;
	C_BaseEntity::EmitSound( filter, SOUND_FROM_LOCAL_PLAYER, "HudChat.Message" );
}

//-----------------------------------------------------------------------------
// Purpose: server.dll tells us whether we're connected to a ghost server.
//          Chat can only be opened while connected.
//-----------------------------------------------------------------------------
void CHudChat::MsgFunc_GhostOnlineState( bf_read &msg )
{
	bool bOnline = ( msg.ReadByte() != 0 );

	// If we get disconnected/kicked while typing, close the input line.
	if ( m_bGhostOnline && !bOnline && GetMessageMode() != MM_NONE )
	{
		StopMessageMode();
	}

	m_bGhostOnline = bOnline;
}

//-----------------------------------------------------------------------------
// Purpose: Open the chat window - only while connected to a ghost server.
//          In solo (not connected) the bind/command does nothing but notify.
//-----------------------------------------------------------------------------
void CHudChat::StartMessageMode( int iMessageModeType )
{
	if ( !m_bGhostOnline )
	{
		Printf( CHAT_FILTER_NONE, "You must be connected to a ghost server to chat (gh_online_connect)." );
		return;
	}

	// Ghost chat has no teams; every message goes to the global chat.
	BaseClass::StartMessageMode( MM_SAY );
}

//-----------------------------------------------------------------------------
// Purpose: Route the typed message to gh_say instead of "say". Online, the
//          ghost server echoes it back with an id (no local print, no dupes);
//          in solo, gh_say displays it locally right away.
//-----------------------------------------------------------------------------
void CHudChat::Send( void )
{
	wchar_t szTextbuf[128];
	m_pChatInput->GetMessageText( szTextbuf, sizeof( szTextbuf ) );

	// ConvertUnicodeToANSI - это WideCharToMultiByte(CP_UTF8), то есть на выходе
	// UTF-8. Русская буква занимает в нём два байта, поэтому строка из 127
	// символов даёт 254 байта, и в прежний буфер на 128 она просто не влезала:
	// преобразование возвращало ноль, и длинное сообщение уходило пустым.
	// Четыре байта на символ - потолок UTF-8.
	char ansi[ARRAYSIZE( szTextbuf ) * 4 + 1];
	g_pVGuiLocalize->ConvertUnicodeToANSI( szTextbuf, ansi, sizeof( ansi ) );

	// The text travels inside a quoted console command; anything that could
	// break out of the quotes becomes a space.
	bool bHasText = false;
	for ( char *p = ansi; *p; p++ )
	{
		if ( *p == '"' || *p == ';' || *p == '\n' || *p == '\r' )
			*p = ' ';
		if ( *p != ' ' && *p != '\t' )
			bHasText = true;
	}

	if ( bHasText )
	{
		char szbuf[ARRAYSIZE( ansi ) + 32];
		Q_snprintf( szbuf, sizeof( szbuf ), "gh_say \"%s\"", ansi );
		engine->ClientCmd_Unrestricted( szbuf );
	}

	m_pChatInput->ClearEntry();
}

//-----------------------------------------------------------------------------
// Purpose: HL2DM name colors (yellow like DM's teamless deathmatch).
//-----------------------------------------------------------------------------
Color CHudChat::GetClientColor( int clientIndex )
{
	return g_ColorYellow;
}

//-----------------------------------------------------------------------------
// Purpose: HL2DM parity - don't cancel/wipe chat at level change or respawn.
//          Ghosting runs switch maps constantly; history should survive that.
//-----------------------------------------------------------------------------
void CHudChat::Reset( void )
{
}

//-----------------------------------------------------------------------------
// Purpose: HL2DM parity - offset for the input line only while it's visible.
//-----------------------------------------------------------------------------
int CHudChat::GetChatInputOffset( void )
{
	if ( m_pChatInput->IsVisible() )
	{
		return m_iFontHeight;
	}
	else
		return 0;
}

//-----------------------------------------------------------------------------
// The multiplayer engine registers "messagemode"/"messagemode2" itself, but the
// singleplayer engine doesn't - so binds to them print "Unknown command".
// Register them here and open the chat entry, like HL2DM.
//-----------------------------------------------------------------------------
static void OpenGhostChat( void )
{
	if ( !engine->IsInGame() )
		return;

	CHudChat *pChat = (CHudChat *)GET_HUDELEMENT( CHudChat );
	if ( pChat )
	{
		pChat->StartMessageMode( MM_SAY );
	}
}

CON_COMMAND( messagemode, "Opens the chat entry" )
{
	OpenGhostChat();
}

CON_COMMAND( messagemode2, "Opens the chat entry" )
{
	OpenGhostChat();
}

//-----------------------------------------------------------------------------
// Purpose: Reads in a player's Chat text from the server
//-----------------------------------------------------------------------------
void CHudChat::MsgFunc_SayText2( bf_read &msg )
{
	int client = msg.ReadByte();
	bool bWantsToChat = msg.ReadByte();

	wchar_t szBuf[6][256];
	char untranslated_msg_text[256];
	wchar_t *msg_text = ReadLocalizedString( msg, szBuf[0], sizeof( szBuf[0] ), false, untranslated_msg_text, sizeof( untranslated_msg_text ) );

	// keep reading strings and using C format strings for subsituting the strings into the localised text string
	ReadChatTextString ( msg, szBuf[1], sizeof( szBuf[1] ) );		// player name
	ReadChatTextString ( msg, szBuf[2], sizeof( szBuf[2] ) );		// chat text
	ReadLocalizedString( msg, szBuf[3], sizeof( szBuf[3] ), true );
	ReadLocalizedString( msg, szBuf[4], sizeof( szBuf[4] ), true );

	g_pVGuiLocalize->ConstructString( szBuf[5], sizeof( szBuf[5] ), msg_text, 4, szBuf[1], szBuf[2], szBuf[3], szBuf[4] );

	char ansiString[512];
	g_pVGuiLocalize->ConvertUnicodeToANSI( ConvertCRtoNL( szBuf[5] ), ansiString, sizeof( ansiString ) );

	if ( bWantsToChat )
	{
		// print raw chat text
		ChatPrintf( client, CHAT_FILTER_NONE, "%s", ansiString );

		Msg( "%s\n", RemoveColorMarkup(ansiString) );
	}
	else
	{
		// print raw chat text
		ChatPrintf( client, CHAT_FILTER_NONE, "%s", ansiString );
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
// Input  : *pszName - 
//			iSize - 
//			*pbuf - 
//-----------------------------------------------------------------------------
void CHudChat::MsgFunc_SayText( bf_read &msg )
{
	char szString[256];

	msg.ReadByte(); // client ID
	msg.ReadString( szString, sizeof(szString) );
	Printf( CHAT_FILTER_NONE, "%s", szString );
}


// Message handler for text messages
// displays a string, looking them up from the titles.txt file, which can be localised
// parameters:
//   byte:   message direction  ( HUD_PRINTCONSOLE, HUD_PRINTNOTIFY, HUD_PRINTCENTER, HUD_PRINTTALK )
//   string: message 
// optional parameters:
//   string: message parameter 1
//   string: message parameter 2
//   string: message parameter 3
//   string: message parameter 4
// any string that starts with the character '#' is a message name, and is used to look up the real message in titles.txt
// the next (optional) one to four strings are parameters for that string (which can also be message names if they begin with '#')
void CHudChat::MsgFunc_TextMsg( bf_read &msg )
{
	char szString[2048];
	int msg_dest = msg.ReadByte();
	static char szBuf[6][256];

	msg.ReadString( szString, sizeof(szString) );
	char *msg_text = hudtextmessage->LookupString( szString, &msg_dest );
	Q_strncpy( szBuf[0], msg_text, sizeof( szBuf[0] ) );
	msg_text = szBuf[0];

	// keep reading strings and using C format strings for subsituting the strings into the localised text string
	msg.ReadString( szString, sizeof(szString) );
	char *sstr1 = hudtextmessage->LookupString( szString );
	Q_strncpy( szBuf[1], sstr1, sizeof( szBuf[1] ) );
	sstr1 = szBuf[1];

	StripEndNewlineFromString( sstr1 );  // these strings are meant for subsitution into the main strings, so cull the automatic end newlines
	msg.ReadString( szString, sizeof(szString) );
	char *sstr2 = hudtextmessage->LookupString( szString );
	Q_strncpy( szBuf[2], sstr2, sizeof( szBuf[2] ) );
	sstr2 = szBuf[2];
	
	StripEndNewlineFromString( sstr2 );
	msg.ReadString( szString, sizeof(szString) );
	char *sstr3 = hudtextmessage->LookupString( szString );
	Q_strncpy( szBuf[3], sstr3, sizeof( szBuf[3] ) );
	sstr3 = szBuf[3];

	StripEndNewlineFromString( sstr3 );
	msg.ReadString( szString, sizeof(szString) );
	char *sstr4 = hudtextmessage->LookupString( szString );
	Q_strncpy( szBuf[4], sstr4, sizeof( szBuf[4] ) );
	sstr4 = szBuf[4];
	
	StripEndNewlineFromString( sstr4 );
	char *psz = szBuf[5];

	if ( !cl_showtextmsg.GetInt() )
		return;

	switch ( msg_dest )
	{
	case HUD_PRINTCENTER:
		Q_snprintf( psz, sizeof( szBuf[5] ), msg_text, sstr1, sstr2, sstr3, sstr4 );
		internalCenterPrint->Print( ConvertCRtoNL( psz ) );
		break;

	case HUD_PRINTNOTIFY:
		psz[0] = 1;  // mark this message to go into the notify buffer
		Q_snprintf( psz+1, sizeof( szBuf[5] ) - 1, msg_text, sstr1, sstr2, sstr3, sstr4 );
		Msg( "%s", ConvertCRtoNL( psz ) );
		break;

	case HUD_PRINTTALK:
		Q_snprintf( psz, sizeof( szBuf[5] ), msg_text, sstr1, sstr2, sstr3, sstr4 );
		Printf( CHAT_FILTER_NONE, "%s", ConvertCRtoNL( psz ) );
		break;

	case HUD_PRINTCONSOLE:
		Q_snprintf( psz, sizeof( szBuf[5] ), msg_text, sstr1, sstr2, sstr3, sstr4 );
		Msg( "%s", ConvertCRtoNL( psz ) );
		break;
	}
}

