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
#include "gh_chatsource.h"
#include "gh_emotes.h"		// GhBadges_Have: picture or coloured letter
#include "gh_crash_chat_mark.h"	// the say echo stays out of the crash log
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
// Control bytes (< 0x20 and 0x7F) are stripped from the network-supplied name
// and text with GhChat_StripControlChars (gh_chatsource.h): the chat renderer
// treats low bytes 1-8 as color codes, and we only ever want the ones WE put in
// the format string. The launcher's YouTube lines go through the same function.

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

	// Откуда строка: 0 - эта игра, 1 - Twitch, 2 - YouTube. Байт добавлен
	// последним, поэтому сборка без него просто переполнит чтение, и источник
	// останется локальным - ровно прежнее поведение.
	int nSource = GH_CHAT_SOURCE_LOCAL;
	if ( !msg.IsOverflowed() )
	{
		const int nRead = msg.ReadByte();
		if ( !msg.IsOverflowed() )
			nSource = nRead;
	}
	// Only the three wire values. GH_CHAT_SOURCE_SYSTEM is decided here, on the
	// client, and a relayed byte must not claim it.
	if ( nSource < GH_CHAT_SOURCE_LOCAL || nSource > GH_CHAT_SOURCE_YOUTUBE )
		nSource = GH_CHAT_SOURCE_LOCAL;

	// Роль говорящего, тем же способом и следом за источником: сборка без неё
	// просто переполнит чтение и покажет строку без значка.
	int nBadge = GH_CHAT_BADGE_NONE;
	if ( !msg.IsOverflowed() )
	{
		const int nRead = msg.ReadByte();
		if ( !msg.IsOverflowed() )
			nBadge = nRead;
	}

	// Первое сообщение этого человека в канале - ещё один байт следом, читается
	// так же осторожно.
	bool bFirstMsg = false;
	if ( !msg.IsOverflowed() )
	{
		const int nRead = msg.ReadByte();
		if ( !msg.IsOverflowed() )
			bFirstMsg = ( nRead != 0 );
	}

	// Пришедший по сети байт становится индексом в массиве значков, поэтому он
	// проверяется здесь, а не там: до этой правки он попадал только в switch и
	// мусор в нём был безвреден.
	// Именно TWITCH_LAST, а не LAST: этот байт приходит по сети от server.dll, и
	// игровой сервер не имеет права заявлять роль YouTube. Написано именем, а не
	// SUBSCRIBER, чтобы следующая площадка не наступила на то же самое - на этом
	// уже потерян день.
	if ( nBadge < GH_CHAT_BADGE_NONE || nBadge > GH_CHAT_BADGE_TWITCH_LAST )
		nBadge = GH_CHAT_BADGE_NONE;

	// Цветная метка перед ником. Код цвета ставится тут, а не приезжает в
	// имени: GhChat_StripControlChars ниже вырезал бы его вместе с любой другой
	// управляющей последовательностью.
	// Рисовать ли маркер - решается ЗДЕСЬ. Источник строки при этом остаётся
	// собой: по нему выбирается звук (gh_chat_sound против
	// gh_chat_sound_stream) и словарь эмоутов. Раньше выключенный маркер
	// приезжал с сервера как «строка из игры», и вместе с меткой пропадала
	// тишина: gh_chat_sound_stream 0 переставал глушить Twitch.
	// Конвар живёт в server.dll, читается по ссылке - нет его, значит показываем.
	static ConVarRef s_ChatPrefix( "gh_chat_prefix" );
	const bool bMark = !s_ChatPrefix.IsValid() || s_ChatPrefix.GetBool();

	char szMark[48] = "";
	if ( bMark && nSource == GH_CHAT_SOURCE_TWITCH )
		Q_snprintf( szMark, sizeof( szMark ), "%c%s[T] ", COLOR_HEXCODE, GH_CHAT_HEX_TWITCH );
	else if ( bMark && nSource == GH_CHAT_SOURCE_YOUTUBE )
		Q_snprintf( szMark, sizeof( szMark ), "%c%s[Y] ", COLOR_HEXCODE, GH_CHAT_HEX_YOUTUBE );

	// Defense in depth: never trust the relayed name/text to be free of color
	// codes or escapes, even though the server sanitizes too.
	GhChat_StripControlChars( szName );
	GhChat_StripControlChars( szText );

	if ( kind == 1 )
	{
		// System line: single colored message, no "name:" prefix, no sound.
		// Значка тут нет и быть не может: у системной строки нет ни ника, ни
		// двоеточия, к которым его можно было бы привязать.
		if ( !szText[0] )
			return;
		// The nick is inside the text with no ": " after it, so the emote pass
		// would read it as words - a player called KEKW would join as a picture.
		SetLineSource( GH_CHAT_SOURCE_SYSTEM );
		ChatPrintf( 0, CHAT_FILTER_NONE, "%s%c%s", szMark, COLOR_PLAYERNAME, szText );
		return;
	}

	if ( !szName[0] || !szText[0] )
		return;

	// Картинка или буква - решается ОДИН раз и здесь, пока ответ ещё дёшев и
	// синхронен. Позже нельзя: строка может пролежать в очереди ожидания до двух
	// секунд, и решение, принятое при отрисовке, разошлось бы с тем, под что
	// строка уже сверстана. Отсюда же следует, что переключение gh_chat_badges
	// внутри этого окна стоит ровно одного значка - буквы для него уже не будет.
	// gh_chat_badges 0 означает «значка нет вовсе», а не «вместо картинки
	// буква»: буква - это запасной вид для картинки, которая ещё не пришла, а не
	// способ попросить убрать значок. Раньше такого способа не было: значки
	// снимались только вместе с маркером источника через gh_chat_prefix.
	if ( !GhBadges_Enabled() )
		nBadge = GH_CHAT_BADGE_NONE;

	const bool bBadgePicture = ( nBadge != GH_CHAT_BADGE_NONE && GhBadges_Have( nBadge ) );

	if ( nBadge != GH_CHAT_BADGE_NONE && !bBadgePicture )
	{
		// Запасной вид: буква в настоящем цвете значка. Для staff цвет наш -
		// у него он почти чёрный и в чате был бы дырой.
		const char *pszBadgeHex = NULL;
		const char *pszBadgeText = NULL;
		switch ( nBadge )
		{
		case GH_CHAT_BADGE_BROADCASTER:	pszBadgeHex = GH_CHAT_HEX_BROADCASTER;	pszBadgeText = "[B]"; break;
		case GH_CHAT_BADGE_STAFF:		pszBadgeHex = GH_CHAT_HEX_STAFF;		pszBadgeText = "[A]"; break;
		case GH_CHAT_BADGE_MODERATOR:	pszBadgeHex = GH_CHAT_HEX_MODERATOR;	pszBadgeText = "[M]"; break;
		case GH_CHAT_BADGE_VIP:			pszBadgeHex = GH_CHAT_HEX_VIP;			pszBadgeText = "[V]"; break;
		case GH_CHAT_BADGE_PARTNER:		pszBadgeHex = GH_CHAT_HEX_PARTNER;		pszBadgeText = "[P]"; break;
		case GH_CHAT_BADGE_SUBSCRIBER:	pszBadgeHex = GH_CHAT_HEX_SUBSCRIBER;	pszBadgeText = "[S]"; break;
		}

		if ( pszBadgeHex )
		{
			char szBadge[16];
			Q_snprintf( szBadge, sizeof( szBadge ), "%c%s%s ", COLOR_HEXCODE, pszBadgeHex, pszBadgeText );
			Q_strncat( szMark, szBadge, sizeof( szMark ), COPY_ALL_CHARACTERS );
		}
	}

	// Первое сообщение помечается словом, а не подсветкой всей строки: чат
	// рисуется поверх игры, и залитая цветом строка читалась бы хуже соседних,
	// а не лучше. Метка идёт последней в ряду, вплотную к нику.
	if ( bFirstMsg )
	{
		char szFirst[24];
		Q_snprintf( szFirst, sizeof( szFirst ), "%c%s* ", COLOR_HEXCODE, GH_CHAT_HEX_FIRSTMSG );
		Q_strncat( szMark, szFirst, sizeof( szMark ), COPY_ALL_CHARACTERS );
	}

	// Взводится всегда, включая ноль: строки переиспользуются, и без этого
	// следующая унаследовала бы чужой значок.
	SetLineBadge( bBadgePicture ? nBadge : GH_CHAT_BADGE_NONE );

	// Какой словарь эмоутов действует на этой строке. Локальная игровая строка
	// и строка из Twitch пользуются одним и тем же набором канала - это и было
	// смыслом общего пака; строки YouTube сюда не попадают вовсе.
	SetLineSource( nSource );

	// Only a line from this game can be the host: the nick is reserved on the
	// ghost server, but not on Twitch, where anyone can register "server".
	if ( nSource == GH_CHAT_SOURCE_LOCAL && Q_stricmp( szName, "SERVER" ) == 0 )
	{
		// Host/broadcast messages: red "SERVER" so they're unmistakably the server,
		// not a player. (The nickname "SERVER" is reserved server-side.)
		SetCustomColor( g_ColorRed );
		// gh: the notification sound is armed rather than played, so it lands
		// with the line even when the line is held for its emotes.
		SetLineSound( true );
		ChatPrintf( 0, CHAT_FILTER_NONE, "%s%c%s%c: %s", szMark, COLOR_CUSTOM, szName, COLOR_NORMAL, szText );
	}
	else
	{
		// Ник в цвете призрака, текст обычным цветом: в лобби на десяток
		// человек одинаково жёлтые ники не сопоставлялись с тем, кто где
		// бежит, а цвет призрака игрок и так уже выбрал для себя сам.
		SetCustomColor( Color( r, g, b, 255 ) );
		// gh: the notification sound is armed rather than played, so it lands
		// with the line even when the line is held for its emotes.
		SetLineSound( true );
		ChatPrintf( 0, CHAT_FILTER_NONE, "%s%c%s%c: %s", szMark, COLOR_CUSTOM, szName, COLOR_NORMAL, szText );
	}

}

//-----------------------------------------------------------------------------
// Purpose: server.dll tells us whether we're connected to a ghost server.
//          Chat can only be opened while connected.
//-----------------------------------------------------------------------------
void CHudChat::MsgFunc_GhostOnlineState( bf_read &msg )
{
	bool bOnline = ( msg.ReadByte() != 0 );

	// Losing the connection no longer closes the input line: chat keeps working
	// offline (gh_say echoes locally), so yanking the box out from under someone
	// mid-sentence would just lose what they had typed.
	m_bGhostOnline = bOnline;
}

//-----------------------------------------------------------------------------
// Purpose: Open the chat window. Works in solo as well as online - offline the
//          message is echoed back locally by gh_say, so the box is useful for
//          notes to yourself and for practising binds without a server.
//-----------------------------------------------------------------------------
void CHudChat::StartMessageMode( int iMessageModeType )
{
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
//
//          Deliberately does NOT call BaseClass::Reset(), which would Clear()
//          the history. What must not survive, though, is the fade DEADLINE.
//          m_flHistoryFadeTime is an absolute gpGlobals->curtime stamp, and
//          curtime jumps when a save is loaded - a deadline written before the
//          load lands in the future, so the chat believes it is still fading in
//          and paints itself. That is the box that flashes up when you load a
//          save and hit pause immediately: pausing freezes curtime, so the
//          stale deadline never expires and the flash stays long enough to see.
//-----------------------------------------------------------------------------
void CHudChat::Reset( void )
{
	// Order matters - StopMessageMode writes a fresh curtime-based deadline,
	// so it has to run before the deadline is cleared.
	if ( GetMessageMode() != MM_NONE )
		StopMessageMode();

	m_flHistoryFadeTime = 0.0f;

	if ( GetChatHistory() )
		GetChatHistory()->ResetAllFades( false, true, 0.0f );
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

		CGhCrashChatEchoScope chatEcho( true );	// "(chat line hidden)" in the crash log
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

