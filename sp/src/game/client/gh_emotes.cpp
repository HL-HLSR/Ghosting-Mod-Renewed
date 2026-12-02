//=============================================================================
// gh_emotes - see gh_emotes.h.
//=============================================================================
#include "cbase.h"
#include "gh_emotes.h"

#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>
#include <vgui_controls/Controls.h>
#include <vgui_controls/RichText.h>
#include "hud_chat.h"
#include "gh_chatsource.h"		// GH_CHAT_BADGE_*, shared with server.dll
#include "tier1/utlvector.h"
#include "tier1/utlstring.h"
#include "gh_emote_name.h"		// last before memdbgon: it pulls in <windows.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// 48, а не 32: юникодные эмодзи YouTube приходят короткой записью, и
// она бывает длинной: :face_with_open_mouth_and_cold_sweat: - это 37 символов.
// На потолке в 32 такие молча отвергались и оставались текстом.
#define GH_EMOTE_MAX_NAME   48
#define GH_EMOTE_MAX_COUNT 512		// a big 7TV channel set is a few hundred
#define GH_EMOTE_MAX_ASKED 2048		// words remembered as asked-about; oldest dropped

// Turning emotes off hands the memory back rather than merely hiding it: the
// textures are what an emote actually costs, and a quarter of a megabyte each
// for pictures nobody will look at is not a reasonable thing to keep.
static void GhEmotes_OnToggle( IConVar *var, const char *pOldValue, float flOldValue );

ConVar gh_chat_emotes( "gh_chat_emotes", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw registered emotes as images in the chat. 0 leaves their names as plain text and frees the downloaded pictures.",
	GhEmotes_OnToggle );

// Twitch draws emotes at roughly twice its text height, which is most of why
// they read as pictures rather than as oversized letters. Deliberately NOT
// archived: an archived convar writes today's default into config.cfg on first
// run, and a later change of that default then never reaches an existing user.
ConVar gh_chat_emote_scale( "gh_chat_emote_scale", "2", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Chat emote height as a multiple of the text height. 1 = the same height as the text." );

// Эмодзи YouTube - не эмоуты, и рисовать их вдвое выше текста неправильно.
//
// В самом YouTube они идут почти вровень со строкой: это знаки препинания в
// предложении, а не картинки вместо слов, и на эмоутной высоте одно сообщение
// из трёх смайликов занимало пол-экрана. Отличаются они по имени: короткая
// запись всегда обёрнута двоеточиями (":smile:"), а у эмоутов 7TV двоеточий в
// имени не бывает.
ConVar gh_chat_emoji_scale( "gh_chat_emoji_scale", "1.15", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"YouTube emoji height as a multiple of the text height. Separate from gh_chat_emote_scale on purpose." );

// Короткая запись эмодзи, а не имя эмоута.
static bool GhEmotes_IsEmojiName( const char *pszName )
{
	if ( !pszName || pszName[0] != ':' )
		return false;
	const int nLen = Q_strlen( pszName );
	return nLen >= 3 && pszName[nLen - 1] == ':';
}


// How long a chat line may be held while the launcher is asked about the words
// in it, so a new emote is a picture the FIRST time it is seen instead of the
// second. Clamped in code as well: a launcher that answers slowly, or never,
// must not be able to eat the chat, and that guarantee cannot be a convar the
// player is free to set to sixty. Not archived, same reasoning as the scale.
ConVar gh_chat_emote_wait( "gh_chat_emote_wait", "0.5", FCVAR_ARCHIVE | FCVAR_CLIENTDLL,
	"Seconds a chat line may be held while unknown words are resolved into emotes. 0 prints every line the moment it arrives." );

#define GH_EMOTE_MAX_HOLD 2.0f

// Lab evidence (tools/online_lab/check_chat_lab.py, part emotes): one console
// line for every word asked about, answered, held for and drawn as a picture.
// The chat HUD cannot be seen by the lab - no screen capture, ever - and a line
// drawn by ChatPrintf is not echoed anywhere, so without this nothing proves a
// word became a picture. Words appear only as GhEmoteName_Fingerprint: a chat
// word must not land in the console, and from there in a crash log, as text.
// Off by default, not archived, hidden; with it off nothing here runs.
static ConVar _gh_chat_emote_trace( "_gh_chat_emote_trace", "0", FCVAR_CLIENTDLL | FCVAR_HIDDEN,
	"Lab only: print the fingerprint of every emote word asked about, answered, held for and drawn." );

bool GhEmotes_TraceOn()
{
	return _gh_chat_emote_trace.GetBool();
}

void GhEmotes_TraceWord( const char *pszWhat, const char *pszWord, const char *pszExtra )
{
	if ( !_gh_chat_emote_trace.GetBool() || !pszWhat || !pszWord )
		return;
	Msg( "gh_emotes: trace %s %08x %d%s%s\n", pszWhat, GhEmoteName_Fingerprint( pszWord ), Q_strlen( pszWord ),
		 ( pszExtra && pszExtra[0] ) ? " " : "", pszExtra ? pszExtra : "" );
}

void GhEmotes_TraceText( const char *pszWhat )
{
	if ( _gh_chat_emote_trace.GetBool() && pszWhat )
		Msg( "gh_emotes: trace %s\n", pszWhat );
}

float GhEmotes_HoldSeconds()
{
	const float flWait = gh_chat_emote_wait.GetFloat();
	if ( flWait <= 0.0f )
		return 0.0f;
	return ( flWait > GH_EMOTE_MAX_HOLD ) ? GH_EMOTE_MAX_HOLD : flWait;
}

struct GhEmote_t
{
	char	name[GH_EMOTE_MAX_NAME];
	int		nTextureId;
	int		nWide;			// ONE FRAME of the picture
	int		nTall;
	int		nPadWide;		// the texture it lives in - a power of two
	int		nPadTall;
	int		nFrames;		// 1 = still; N = a horizontal strip of N frames
	int		nFrameMs;		// how long one frame is shown
};

static CUtlVector<GhEmote_t> s_Emotes;

//-----------------------------------------------------------------------------
// The surface rounds a procedural texture up to a power of two in both axes and
// keeps the extra space uninitialised. DrawTexturedRect then maps 0..1 across
// the WHOLE thing, so a 36x36 emote came out squeezed into 36/64 of its box with
// the surface's missing-texture checkerboard filling the rest - which is exactly
// what it looked like on screen.
//
// So the padding is done here instead, deliberately and with transparent pixels,
// and the real extent is remembered. Then the draw asks for that sub-rectangle
// and the guessing stops: it does not matter what the surface would have done.
//-----------------------------------------------------------------------------
static int GhEmotes_NextPowerOfTwo( int n )
{
	int p = 1;
	while ( p < n )
		p <<= 1;
	return p;
}

// The registry, the asked list and the pipe all hold a name as UTF-8 in this
// many bytes with the terminator - the launcher's 47-byte limit plus one.
static_assert( GH_EMOTE_NAME_MAX_BYTES + 1 == GH_EMOTE_MAX_NAME, "a name buffer is the pipe limit plus a terminator" );

//-----------------------------------------------------------------------------
// A word of a drawn chat line, back in the UTF-8 the registry and the launcher
// use. The chat text is UTF-8 that ConvertANSIToUnicode turned into UTF-16, so
// this is the way back, not a guess: a Cyrillic "Кринж" comes out as the same
// ten bytes the hold pass saw in the line before it was drawn.
//
// It used to narrow each wchar_t to a char and refuse anything over 127, which
// is why no Cyrillic emote could ever be found. A lone surrogate comes out as
// U+FFFD, which no name may hold.
//-----------------------------------------------------------------------------
static bool GhEmotes_TokenToUtf8( const wchar_t *pwToken, int nLen, char *pOut, int nOutSize )
{
	// A name of at most GH_EMOTE_NAME_MAX_BYTES bytes is never more UTF-16 units
	// than that, so a longer token cannot be one and is not even converted.
	if ( !pwToken || !pOut || nLen <= 0 || nLen > GH_EMOTE_NAME_MAX_BYTES )
		return false;

	wchar_t wszToken[GH_EMOTE_NAME_MAX_BYTES + 1];
	Q_memcpy( wszToken, pwToken, nLen * sizeof( wchar_t ) );
	wszToken[nLen] = 0;

	// Three bytes per UTF-16 unit at most (a surrogate pair is two units and four
	// bytes), so the conversion never runs out of room and never truncates.
	char szUtf8[GH_EMOTE_NAME_MAX_BYTES * 3 + 1];
	Q_UnicodeToUTF8( wszToken, szUtf8, sizeof( szUtf8 ) );

	const int nBytes = Q_strlen( szUtf8 );
	if ( nBytes <= 0 || nBytes >= nOutSize )
		return false;
	Q_memcpy( pOut, szUtf8, nBytes + 1 );
	return true;
}

//-----------------------------------------------------------------------------
// Registry
//-----------------------------------------------------------------------------
static GhEmote_t *GhEmotes_FindInternal( const wchar_t *pwName, int nLen )
{
	// Compared as UTF-8, byte for byte: exactly as the launcher matches a name
	// against the 7TV set, and exactly the name it answered with.
	char szName[GH_EMOTE_MAX_NAME];
	if ( !GhEmotes_TokenToUtf8( pwName, nLen, szName, sizeof( szName ) ) )
		return NULL;

	for ( int i = 0; i < s_Emotes.Count(); i++ )
	{
		// Case sensitive on purpose: 7TV treats "KEKW" and "kekw" as different
		// emotes, and a channel can legitimately have both.
		if ( Q_strcmp( s_Emotes[i].name, szName ) == 0 )
			return &s_Emotes[i];
	}
	return NULL;
}

//-----------------------------------------------------------------------------
// Upload RGBA into a procedural texture, padded to a power of two.
//
// Extracted rather than copied, because this is where the magenta checkerboard
// lives: Source pads a procedural texture to a power of two itself and leaves
// the added pixels uninitialised, so the padding must be ours and it must be
// transparent. Two callers now - emotes and badges - and a second copy would
// drift the moment one of them is fixed.
//
// Reports the padded size back: the caller needs it to compute the texture
// coordinates of the real picture inside it.
//-----------------------------------------------------------------------------
static bool GhTex_UploadPadded( int nId, const unsigned char *pRGBA, int nWide, int nTall,
								int nFrames, const char *pszWhat, int *pPadWide, int *pPadTall )
{
	// The frames arrive already laid out as one strip, so the source is that
	// strip's full width. Padded to a power of two in both axes, with the spare
	// pixels fully transparent, and uploaded at that size.
	const int nStripWide = nWide * nFrames;
	const int nPadWide = GhEmotes_NextPowerOfTwo( nStripWide );
	const int nPadTall = GhEmotes_NextPowerOfTwo( nTall );

	if ( nPadWide * nPadTall * 4 > GH_EMOTE_MAX_SHEETBYTES )
	{
		Warning( "gh_emotes: \"%s\" would need a %dx%d texture, refusing.\n",
				 pszWhat ? pszWhat : "?", nPadWide, nPadTall );
		return false;
	}

	CUtlVector<unsigned char> padded;
	const unsigned char *pUpload = pRGBA;
	if ( nPadWide != nStripWide || nPadTall != nTall )
	{
		padded.SetCount( nPadWide * nPadTall * 4 );
		Q_memset( padded.Base(), 0, padded.Count() );
		for ( int y = 0; y < nTall; y++ )
		{
			Q_memcpy( padded.Base() + ( y * nPadWide ) * 4,
					  pRGBA + ( y * nStripWide ) * 4,
					  nStripWide * 4 );
		}
		pUpload = padded.Base();
	}

	// hardwareFilter true: the picture is almost never drawn at its stored size -
	// it is scaled to the chat line - so point sampling is what made the edges
	// crawl and the whole thing look chewed up. Bilinear costs nothing here.
	// forceReload true: the same id is re-uploaded when a picture is replaced.
	vgui::surface()->DrawSetTextureRGBA( nId, pUpload, nPadWide, nPadTall, 1 /*hardwareFilter*/, true /*forceReload*/ );

	if ( pPadWide ) *pPadWide = nPadWide;
	if ( pPadTall ) *pPadTall = nPadTall;
	return true;
}

bool GhEmotes_Register( const char *pszName, const unsigned char *pRGBA, int nWide, int nTall,
						int nFrames, int nFrameMs )
{
	if ( !pszName || !pszName[0] || !pRGBA || nWide <= 0 || nTall <= 0 )
		return false;
	if ( Q_strlen( pszName ) >= GH_EMOTE_MAX_NAME )
		return false;
	if ( nWide > GH_EMOTE_MAX_DIM || nTall > GH_EMOTE_MAX_DIM )
		return false;

	if ( nFrames < 1 || nFrames > GH_EMOTE_MAX_FRAMES || nFrameMs <= 0 )
	{
		nFrames = 1;			// no cadence means a still picture
		nFrameMs = 0;
	}

	// Replace in place when the name is already known, so a re-register reuses
	// the texture id instead of allocating a second one for the same emote.
	GhEmote_t *pExisting = NULL;
	for ( int i = 0; i < s_Emotes.Count(); i++ )
	{
		if ( Q_strcmp( s_Emotes[i].name, pszName ) == 0 )
		{
			pExisting = &s_Emotes[i];
			break;
		}
	}

	if ( !pExisting && s_Emotes.Count() >= GH_EMOTE_MAX_COUNT )
	{
		Warning( "gh_emotes: registry full (%d), ignoring \"%s\".\n", GH_EMOTE_MAX_COUNT, pszName );
		return false;
	}

	int nId = pExisting ? pExisting->nTextureId : vgui::surface()->CreateNewTextureID( true /*procedural*/ );
	if ( nId <= 0 )
		return false;

	int nPadWide = 0, nPadTall = 0;
	if ( !GhTex_UploadPadded( nId, pRGBA, nWide, nTall, nFrames, pszName, &nPadWide, &nPadTall ) )
	{
		// A new id is not left behind (as GhBadges_Register); an existing one stays the emote's.
		if ( !pExisting )
			vgui::surface()->DeleteTextureByID( nId );
		return false;
	}

	if ( pExisting )
	{
		pExisting->nWide = nWide;
		pExisting->nTall = nTall;
		pExisting->nPadWide = nPadWide;
		pExisting->nPadTall = nPadTall;
		pExisting->nFrames = nFrames;
		pExisting->nFrameMs = nFrameMs;
		return true;
	}

	GhEmote_t e;
	Q_strncpy( e.name, pszName, sizeof( e.name ) );
	e.nTextureId = nId;
	e.nWide = nWide;
	e.nTall = nTall;
	e.nPadWide = nPadWide;
	e.nPadTall = nPadTall;
	e.nFrames = nFrames;
	e.nFrameMs = nFrameMs;
	s_Emotes.AddToTail( e );
	return true;
}

//-----------------------------------------------------------------------------
// Releasing the textures for real.
//
// ISurface does offer DeleteTextureByID, and the memory an emote costs is the
// texture, not the registry entry - an animated one is a strip padded to a power
// of two, which is a quarter of a megabyte and up. So this frees them.
//
// The order is the whole safety argument, and it is not negotiable: a chat line
// already in the history holds these ids inside RichText's m_InlineImages and
// keeps drawing them. Every such panel must drop its images FIRST. Freeing an id
// out from under a line still on screen is a dangling handle that shows up as
// garbage, or as a crash, minutes later and nowhere near this code.
//
// CBaseHudChat::GhDropEmoteImages does that sequencing; nothing else should call
// this.
//-----------------------------------------------------------------------------
void GhEmotes_FreeTextures()
{
	// Counted by the ids handed over, not by DeleteTextureByID's answer: the
	// engine's surface frees the texture and still answers false (the lab saw
	// the memory come back with this line never printed).
	int nFreed = 0;
	for ( int i = 0; i < s_Emotes.Count(); i++ )
	{
		if ( s_Emotes[i].nTextureId > 0 )
		{
			vgui::surface()->DeleteTextureByID( s_Emotes[i].nTextureId );
			nFreed++;
		}
	}

	if ( nFreed )
		Msg( "gh_emotes: released %d texture%s.\n", nFreed, ( nFreed == 1 ) ? "" : "s" );

	s_Emotes.RemoveAll();
	GhEmotes_ForgetAsked();		// so the words can be asked about again later
}

//-----------------------------------------------------------------------------
// Which inline images a drop has to take out of the panels: exactly the
// textures the matching free below will delete, and nothing else. Badges live in
// a registry of their own and are never freed, and FreeChannelTextures keeps the
// YouTube emoji, so erasing those from the scrollback too would only lose them.
// Asked BEFORE the free, while s_Emotes still names every id.
//-----------------------------------------------------------------------------
bool GhEmotes_IsEmoteTexture( int nTex )
{
	if ( nTex <= 0 )
		return false;
	for ( int i = 0; i < s_Emotes.Count(); i++ )
	{
		if ( s_Emotes[i].nTextureId == nTex )
			return true;
	}
	return false;
}

bool GhEmotes_IsChannelTexture( int nTex )
{
	if ( nTex <= 0 )
		return false;
	for ( int i = 0; i < s_Emotes.Count(); i++ )
	{
		if ( s_Emotes[i].nTextureId == nTex )
			return !GhEmotes_IsEmojiName( s_Emotes[i].name );	// same rule as the free
	}
	return false;
}

//-----------------------------------------------------------------------------
// The channel changed: its pictures go, the video's stay.
//
// Same sequencing rule as above - the panels have already let go of the ids by
// the time this runs. Emoji are told apart by name shape: a YouTube shortcut is
// always written in colons, and no 7TV emote is.
//-----------------------------------------------------------------------------
void GhEmotes_FreeChannelTextures()
{
	int nFreed = 0;
	for ( int i = s_Emotes.Count() - 1; i >= 0; i-- )
	{
		if ( GhEmotes_IsEmojiName( s_Emotes[i].name ) )
			continue;			// YouTube's, not this channel's

		if ( s_Emotes[i].nTextureId > 0 )
		{
			vgui::surface()->DeleteTextureByID( s_Emotes[i].nTextureId );	// answers false; see above
			nFreed++;
		}
		s_Emotes.Remove( i );
	}

	if ( nFreed )
		Msg( "gh_emotes: channel changed, released %d texture%s.\n", nFreed, ( nFreed == 1 ) ? "" : "s" );

	// The words go back to unknown so the new channel's set is asked about from
	// scratch. Its answers may well be different pictures for the same words.
	GhEmotes_ForgetAsked();
	GhTwitchEmotes_Forget();
}

//=============================================================================
// Twitch role badges.
//
// Deliberately a separate registry from s_Emotes, and deliberately never walked
// by GhEmotes_FreeTextures. Five pictures, sixteen kilobytes
// each, pushed once per connection and never asked for: giving them the emote
// lifetime would mean gh_chat_emotes 0 silently taking the badges too, and a
// re-push road that nothing would ever travel.
//
// The slot IS the GH_CHAT_BADGE_* value, so the wire byte indexes this array
// directly - which is exactly why hud_chat.cpp clamps that byte before it gets
// here.
//=============================================================================

struct GhBadge_t
{
	int nTextureId;
	int nWide;
	int nTall;
	int nPadWide;
	int nPadTall;
};

static GhBadge_t s_GhBadges[GH_CHAT_BADGE_LAST + 1];		// slot 0 unused

ConVar gh_chat_badges( "gh_chat_badges", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the role badge before the nick in stream chat. 0 = no badge at all." );

// Whether badges are wanted, separate from whether a picture for one arrived.
// The two used to be the same question, which made gh_chat_badges 0 mean "use a
// letter instead" rather than "no badge" - there was no way to ask for the badge
// to be gone.
bool GhBadges_Enabled()
{
	return gh_chat_badges.GetBool();
}

int GhBadges_SlotForName( const char *pszName )
{
	if ( !pszName || !pszName[0] )
		return GH_CHAT_BADGE_NONE;

	// Exact matches only. The vocabulary is shared between two repositories that
	// ship separately, so an unknown word is a version mismatch worth saying out
	// loud rather than a silent fall back to letters.
	if ( !Q_strcmp( pszName, "broadcaster" ) )	return GH_CHAT_BADGE_BROADCASTER;
	if ( !Q_strcmp( pszName, "staff" ) )		return GH_CHAT_BADGE_STAFF;
	if ( !Q_strcmp( pszName, "moderator" ) )	return GH_CHAT_BADGE_MODERATOR;
	if ( !Q_strcmp( pszName, "vip" ) )			return GH_CHAT_BADGE_VIP;
	if ( !Q_strcmp( pszName, "partner" ) )		return GH_CHAT_BADGE_PARTNER;
	if ( !Q_strcmp( pszName, "subscriber" ) )	return GH_CHAT_BADGE_SUBSCRIBER;

	// YouTube. Prefixed so the two vocabularies can never collide, and so an
	// unknown word is obviously from one side or the other.
	if ( !Q_strcmp( pszName, "yt_owner" ) )		return GH_CHAT_BADGE_YT_OWNER;
	if ( !Q_strcmp( pszName, "yt_moderator" ) )	return GH_CHAT_BADGE_YT_MODERATOR;
	if ( !Q_strcmp( pszName, "yt_verified" ) )	return GH_CHAT_BADGE_YT_VERIFIED;
	if ( !Q_strcmp( pszName, "yt_member" ) )	return GH_CHAT_BADGE_YT_MEMBER;

	// Молча: эту функцию зовут и с потока трубы, а консоль не потокобезопасна.
	// О незнакомом слове сообщает главный поток - там, где оно и рисуется.
	return GH_CHAT_BADGE_NONE;
}

bool GhBadges_Register( int nSlot, const unsigned char *pRGBA, int nWide, int nTall )
{
	if ( nSlot < GH_CHAT_BADGE_BROADCASTER || nSlot > GH_CHAT_BADGE_LAST )
		return false;
	if ( !pRGBA || nWide <= 0 || nTall <= 0 )
		return false;
	if ( nWide > GH_BADGE_MAX_W || nTall > GH_BADGE_PX_MAX )
		return false;

	GhBadge_t &b = s_GhBadges[nSlot];

	// A slot is written ONCE per session. Every chat line already drawn holds
	// this texture id and its coordinates by value, and this chat never truncates
	// its history, so a second upload repaints the whole scrollback.
	//
	// It used to refuse only a different padded SIZE, which was enough while
	// every badge was a bundled 64x64. The YouTube member badge broke that: its
	// artwork is the channel's own, every channel's is different, and all of them
	// arrive at 32x32 - so a second stream would have been accepted and would
	// have silently restamped every member badge above it with the new channel's
	// picture. Refusing the re-push of an identical bundled badge costs nothing.
	if ( b.nTextureId > 0 )
		return false;

	// Ветки «переиспользовать существующий» тут быть не может: отказ выше
	// гарантирует, что слот пуст.
	const int nId = vgui::surface()->CreateNewTextureID( true /*procedural*/ );
	if ( nId <= 0 )
		return false;

	int nPadWide = 0, nPadTall = 0;
	if ( !GhTex_UploadPadded( nId, pRGBA, nWide, nTall, 1 /*frames*/, "badge", &nPadWide, &nPadTall ) )
	{
		// Идентификатор не остаётся висеть: слот пуст, и следующая попытка
		// выдаст себе новый. Иначе каждая неудача стоила бы текстуры.
		vgui::surface()->DeleteTextureByID( nId );
		return false;
	}

	b.nTextureId = nId;
	b.nWide = nWide;
	b.nTall = nTall;
	b.nPadWide = nPadWide;
	b.nPadTall = nPadTall;
	return true;
}

// The convar is checked HERE, not at the draw, because this is the question the
// chat asks once when a line arrives: picture or letter. Answering it later
// would mean a line that had already reserved room for a letter suddenly
// wanting a picture instead.
bool GhBadges_Have( int nBadge )
{
	if ( !gh_chat_badges.GetBool() )
		return false;
	if ( nBadge < GH_CHAT_BADGE_BROADCASTER || nBadge > GH_CHAT_BADGE_LAST )
		return false;
	return s_GhBadges[nBadge].nTextureId > 0;
}

bool GhBadges_Get( int nBadge, int *pTextureId, int *pWide, int *pTall, float *pMaxS, float *pMaxT )
{
	if ( !GhBadges_Have( nBadge ) )
		return false;

	const GhBadge_t &b = s_GhBadges[nBadge];
	if ( pTextureId ) *pTextureId = b.nTextureId;
	if ( pWide ) *pWide = b.nWide;
	if ( pTall ) *pTall = b.nTall;
	// Computed, never assumed to be 1.0: the launcher sends 64x64 today and the
	// pad is a no-op, but the picture is what these coordinates must describe.
	if ( pMaxS ) *pMaxS = ( b.nPadWide > 0 ) ? ( (float)b.nWide / (float)b.nPadWide ) : 1.0f;
	if ( pMaxT ) *pMaxT = ( b.nPadTall > 0 ) ? ( (float)b.nTall / (float)b.nPadTall ) : 1.0f;
	return true;
}

static void GhEmotes_OnToggle( IConVar *var, const char *pOldValue, float flOldValue )
{
	if ( gh_chat_emotes.GetBool() )
		return;			// switched on: nothing to free, and nothing is loaded yet

	// Through the chat, never straight to GhEmotes_FreeTextures: the panels have
	// to let go of the texture ids first.
	CHudChat *pChat = (CHudChat *)GET_HUDELEMENT( CHudChat );
	if ( pChat )
		pChat->GhDropEmoteImages();
}

//-----------------------------------------------------------------------------
// Feeding a RichText
//-----------------------------------------------------------------------------
// Defined in gh_presence.cpp.
extern bool GhChat_RequestEmote( const char *pszName, int nPx );
// The same request without the "is there a 7TV channel" gate: a Twitch emote id
// is answerable on its own, with no emote set behind it.
extern bool GhChat_RequestEmoteRaw( const char *pszKey, int nPx );
// Whether the launcher on the pipe said (caps line) that it takes wide names.
extern bool GhChat_LauncherTakesWideEmoteNames();

// What to ask the launcher about, for a word that stood in the chat.
//
// The word itself, unless it is a known Twitch emote - then the id, namespaced.
// Whatever comes out still has to pass the charset check, because that is what
// the launcher drops the connection over.
static bool GhEmotes_NameIsSendableA( const char *pszName );

static bool GhEmotes_PipeKeyForWord( const char *pszWord, char *pOut, int nOutSize )
{
	if ( !pszWord || !pOut || nOutSize <= 0 )
		return false;

	if ( !GhTwitchEmotes_KeyForCode( pszWord, pOut, nOutSize ) )
		Q_strncpy( pOut, pszWord, nOutSize );

	return GhEmotes_NameIsSendableA( pOut );
}

// Declared here because the definitions live further down with the rest of the
// asked-list machinery, which stays private.
static GhEmote_t *GhEmotes_FindByNameA( const char *pszName );
static bool GhEmotes_AlreadyAsked( const char *pszName );
static void GhEmotes_MarkAsked( const char *pszName );

// Asks about a word by whichever key belongs to it.
static bool GhEmotes_AskAbout( const char *pszWord, int nPx )
{
	char szKey[GH_EMOTE_MAX_NAME];
	if ( !GhEmotes_PipeKeyForWord( pszWord, szKey, sizeof( szKey ) ) )
		return false;

	// A Twitch emote is asked for even with no 7TV set in force: its id is
	// enough on its own, and gating it on the set would mean no native emotes
	// at all on a channel that has no 7TV.
	const bool bQueued = ( Q_strncmp( szKey, GH_TWITCH_EMOTE_NS, GH_TWITCH_EMOTE_NS_LEN ) == 0 )
		? GhChat_RequestEmoteRaw( szKey, nPx )
		: GhChat_RequestEmote( szKey, nPx );
	if ( bQueued )
		GhEmotes_TraceWord( "ask", pszWord );
	return bQueued;
}

// A word of a chat line that will never be asked about, for the trace. By the
// whole token, which may be longer than any name buffer.
static void GhEmotes_TraceSkip( const char *pToken, int nLen )
{
	if ( !GhEmotes_TraceOn() || !pToken || nLen <= 0 )
		return;
	char szWord[512];
	const int nCopy = Min( nLen, (int)sizeof( szWord ) - 1 );
	Q_memcpy( szWord, pToken, nCopy );
	szWord[nCopy] = 0;
	GhEmotes_TraceWord( "skip", szWord );
}

// What is known about a word. Three states, because holding a line has to tell
// "still waiting for an answer" apart from "answered: not an emote", and the old
// flat list of names collapsed both into one:
//
//   not in the list             - never asked; ask now
//   present, bAnswered == false - asked, nothing back yet -> a line may wait
//   present, bAnswered == true  - answered, not an emote  -> never ask again
//
// A registry hit outranks all three: that word is already a picture.
//
// dAsked bounds the middle state, and it is not optional. A request can be lost
// at three points - no session or room id, a full outbound queue, a full inbound
// queue - and the word is marked before any of them. Without an expiry one lost
// request would make every later line containing that word sit out its full
// deadline for the rest of the session.
struct GhAskedWord_t
{
	char	name[GH_EMOTE_MAX_NAME];
	bool	bAnswered;
	double	dAsked;
};

static CUtlVector<GhAskedWord_t> s_Asked;

static GhAskedWord_t *GhEmotes_FindAsked( const char *pszName )
{
	for ( int i = 0; i < s_Asked.Count(); i++ )
		if ( Q_strcmp( s_Asked[i].name, pszName ) == 0 )
			return &s_Asked[i];
	return NULL;
}

// A word is marked as asked the moment the request goes out, so an answer that
// never comes back would retire that word for the whole session. That happens
// for real: the channel's emote set is fetched over HTTP, and the first chat
// lines can easily arrive before it finishes. Switching channels therefore
// wipes the list - the new channel has a different set anyway, and this doubles
// as the recovery path if the set failed to load the first time.
void GhEmotes_ForgetAsked()
{
	s_Asked.RemoveAll();
}

// Only the words still waiting for an answer. A pipe reconnect loses the
// requests in flight, not what earlier answers taught us: a word the launcher
// already said is not an emote stays retired, as GhEmotes_ReArm does for one word.
void GhEmotes_ForgetUnanswered()
{
	for ( int i = s_Asked.Count() - 1; i >= 0; i-- )
	{
		if ( !s_Asked[i].bAnswered )
			s_Asked.Remove( i );
	}
}

// Proof that the channel's 7TV set actually loaded on the launcher side: at least
// one picture from it is held. The launcher answers every word with emote.miss
// while its set is missing or failed to fetch, and the game cannot tell those
// apart from real misses. YouTube emoji and Twitch native emotes are not from
// that set, so they prove nothing; a Twitch word is told apart the same way the
// ask side picks its pipe key (GhEmotes_PipeKeyForWord).
bool GhEmotes_HaveChannelEmotes()
{
	char szKey[GH_EMOTE_MAX_NAME];
	for ( int i = 0; i < s_Emotes.Count(); i++ )
	{
		if ( GhEmotes_IsEmojiName( s_Emotes[i].name ) )
			continue;
		if ( GhTwitchEmotes_KeyForCode( s_Emotes[i].name, szKey, sizeof( szKey ) ) )
			continue;
		return true;
	}
	return false;
}

// The request has gone out; nothing is known yet.
static void GhEmotes_MarkAsked( const char *pszName )
{
	if ( !pszName || !pszName[0] )
		return;
	if ( GhEmotes_FindAsked( pszName ) )
		return;

	// This list is now walked once per held line per tick, not just once per
	// drawn line, so it is no longer allowed to grow for the whole session.
	// Dropping the oldest only means that word may be asked about again.
	if ( s_Asked.Count() >= GH_EMOTE_MAX_ASKED )
		s_Asked.Remove( 0 );

	const int nAt = s_Asked.AddToTail();
	Q_strncpy( s_Asked[nAt].name, pszName, sizeof( s_Asked[nAt].name ) );
	s_Asked[nAt].bAnswered = false;
	s_Asked[nAt].dAsked = Plat_FloatTime();
}

// An answer arrived and it is not a picture. Nothing more is coming for this
// word, so anything holding a line for it stops holding.
void GhEmotes_MarkMiss( const char *pszName )
{
	if ( !pszName || !pszName[0] )
		return;

	GhAskedWord_t *pWord = GhEmotes_FindAsked( pszName );
	if ( !pWord )
	{
		GhEmotes_MarkAsked( pszName );
		pWord = GhEmotes_FindAsked( pszName );
	}

	// This used to be a bare return on the already-present path, which is why a
	// real miss answer could never override the optimistic mark the ask side had
	// written one line earlier.
	if ( pWord )
		pWord->bAnswered = true;
}

static bool GhEmotes_AlreadyAsked( const char *pszName )
{
	return GhEmotes_FindAsked( pszName ) != NULL;
}

// The request never left. Forget that we asked, so the word gets another chance
// the next time it appears.
//
// This matters more than it used to. The list above bounds the WAIT with dAsked,
// which stops a line hanging - but AlreadyAsked has no such bound, so a lost
// request retired that word for the rest of the session. It is now genuinely
// reachable: the outbound queue meters itself below the launcher's rate limit
// and sheds emote requests when a flood fills it, which is exactly when a
// channel's most-used emotes are being asked about for the first time.
void GhEmotes_ReArm( const char *pszName )
{
	if ( !pszName || !pszName[0] )
		return;

	for ( int i = 0; i < s_Asked.Count(); i++ )
	{
		if ( Q_strcmp( s_Asked[i].name, pszName ) == 0 )
		{
			// Only the unanswered mark is withdrawn. A real "not an emote" answer
			// is knowledge, and re-asking about it every line is the exact cost
			// the asked list exists to avoid.
			if ( !s_Asked[i].bAnswered )
				s_Asked.Remove( i );
			return;
		}
	}
}

// Asked, not answered, and the answer is not yet overdue.
static bool GhEmotes_IsWaitingFor( const char *pszName )
{
	const GhAskedWord_t *pWord = GhEmotes_FindAsked( pszName );
	if ( !pWord || pWord->bAnswered )
		return false;

	return ( Plat_FloatTime() - pWord->dAsked ) < (double)GhEmotes_HoldSeconds();
}

// The launcher validates emote names against a strict charset and KILLS the
// pipe on a bad one - its schema is closed and a rejected message drops the
// connection. So anything that would not pass is filtered out here and never
// sent, rather than being allowed to take the bridge down with it.
//
// The charset lives in gh_emote_name.h, and it depends on WHICH launcher:
//   LEGACY  [A-Za-z0-9_()!?:-] - every launcher takes it, "322" included;
//   WIDE    letters of any script, digits, 7TV's other punctuation - only a
//           launcher that announced them in its caps line; HLSR 0.4.9 and
//           older would drop the pipe over the first Cyrillic word.
// A WIDE word seen before that announcement is simply not asked about - not
// marked either - so its next sighting asks once the launcher has said so.
//
// The length limit is the REGISTRY's as well as the pipe's: 47 bytes of UTF-8.
static bool GhEmotes_NameIsSendableA( const char *pszName )
{
	if ( !pszName || Q_strlen( pszName ) >= GH_EMOTE_MAX_NAME )
		return false;

	switch ( GhEmoteName_Classify( pszName ) )
	{
	case GH_EMOTE_NAME_LEGACY:
		return true;
	case GH_EMOTE_NAME_WIDE:
		return GhChat_LauncherTakesWideEmoteNames();
	default:
		return false;
	}
}

//=============================================================================
// Twitch's own emotes: the word <-> id pairing. See gh_emotes.h for why this
// exists at all.
//=============================================================================
struct GhTwitchPair_t
{
	char code[GH_EMOTE_MAX_NAME];
	char id[GH_TWITCH_EMOTE_ID_MAX];
};

static CUtlVector<GhTwitchPair_t> s_TwitchPairs;

#define GH_TWITCH_MAX_PAIRS 512

static bool GhTwitchEmotes_IdIsSane( const char *pszId )
{
	if ( !pszId || !pszId[0] )
		return false;
	if ( Q_strlen( pszId ) >= GH_TWITCH_EMOTE_ID_MAX )
		return false;

	// Ids are digits for the old emotes and "emotesv2_<hex>" for the new ones.
	// Anything else has no business being pasted into a URL by the launcher.
	for ( const char *p = pszId; *p; p++ )
	{
		const char c = *p;
		if ( !( ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) ||
				( c >= '0' && c <= '9' ) || c == '_' ) )
			return false;
	}
	return true;
}

void GhTwitchEmotes_Learn( const char *pszCode, const char *pszId )
{
	if ( !pszCode || !pszCode[0] || Q_strlen( pszCode ) >= GH_EMOTE_MAX_NAME )
		return;
	if ( !GhTwitchEmotes_IdIsSane( pszId ) )
		return;

	// First pairing for a word wins. A code can legitimately map to different
	// ids for different people - a subscriber emote and a global one can share a
	// name - and re-pointing it later would restamp the picture already drawn.
	for ( int i = 0; i < s_TwitchPairs.Count(); i++ )
		if ( Q_strcmp( s_TwitchPairs[i].code, pszCode ) == 0 )
			return;

	while ( s_TwitchPairs.Count() >= GH_TWITCH_MAX_PAIRS )
		s_TwitchPairs.Remove( 0 );

	const int nAt = s_TwitchPairs.AddToTail();
	Q_strncpy( s_TwitchPairs[nAt].code, pszCode, sizeof( s_TwitchPairs[nAt].code ) );
	Q_strncpy( s_TwitchPairs[nAt].id, pszId, sizeof( s_TwitchPairs[nAt].id ) );

	// The word may have been seen before this pairing arrived - in a message
	// with no emote tag, or before the reader connected - and retired as "not an
	// emote". Now that it provably is one, let it be asked about again.
	GhEmotes_ReArm( pszCode );
}

bool GhTwitchEmotes_KeyForCode( const char *pszCode, char *pOut, int nOutSize )
{
	if ( !pszCode || !pszCode[0] || !pOut || nOutSize <= GH_TWITCH_EMOTE_NS_LEN )
		return false;

	for ( int i = 0; i < s_TwitchPairs.Count(); i++ )
	{
		if ( Q_strcmp( s_TwitchPairs[i].code, pszCode ) != 0 )
			continue;

		if ( GH_TWITCH_EMOTE_NS_LEN + Q_strlen( s_TwitchPairs[i].id ) >= nOutSize )
			return false;
		Q_snprintf( pOut, nOutSize, GH_TWITCH_EMOTE_NS "%s", s_TwitchPairs[i].id );
		return true;
	}
	return false;
}

const char *GhTwitchEmotes_CodeForKey( const char *pszKey )
{
	if ( !pszKey || Q_strncmp( pszKey, GH_TWITCH_EMOTE_NS, GH_TWITCH_EMOTE_NS_LEN ) != 0 )
		return NULL;

	const char *pszId = pszKey + GH_TWITCH_EMOTE_NS_LEN;
	for ( int i = 0; i < s_TwitchPairs.Count(); i++ )
		if ( Q_strcmp( s_TwitchPairs[i].id, pszId ) == 0 )
			return s_TwitchPairs[i].code;
	return NULL;
}

void GhTwitchEmotes_Forget()
{
	s_TwitchPairs.RemoveAll();
}

void GhTwitchEmotes_LearnAndAsk( const char *pszCode, const char *pszId )
{
	GhTwitchEmotes_Learn( pszCode, pszId );

	if ( !pszCode || !pszCode[0] )
		return;
	if ( GhEmotes_FindByNameA( pszCode ) )
		return;			// already a picture
	if ( GhEmotes_AlreadyAsked( pszCode ) )
		return;

	// The visible history, never the hidden overlay: artwork is asked for at the
	// height it will be drawn at, and the two panels carry different fonts.
	int nPx = 0;
	CHudChat *pChat = (CHudChat *)GET_HUDELEMENT( CHudChat );
	if ( pChat && pChat->GetChatHistory() )
	{
		pChat->GetChatHistory()->SetInlineImageScale( gh_chat_emote_scale.GetFloat() );
		nPx = pChat->GetChatHistory()->GetInlineImagePixelHeight();
	}
	if ( nPx <= 0 )
		return;			// no chat panel yet; the draw pass will ask later

	GhEmotes_MarkAsked( pszCode );
	if ( !GhEmotes_AskAbout( pszCode, nPx ) )
		GhEmotes_MarkMiss( pszCode );
}

static bool GhEmotes_NameIsSendable( const wchar_t *pwName, int nLen, char *pOut, int nOutSize )
{
	// The word as UTF-8 first - the same bytes the hold pass looked at - and
	// then the one test both passes share.
	if ( !GhEmotes_TokenToUtf8( pwName, nLen, pOut, nOutSize ) )
		return false;
	return GhEmotes_NameIsSendableA( pOut );
}

void GhEmotes_InsertText( vgui::RichText *pRichText, const wchar_t *pwText, int nSource, bool bAskLauncher )
{
	if ( !pRichText || !pwText )
		return;

	// На строке с YouTube работают только его эмодзи, на остальных - только
	// эмоуты канала. Обе стороны различаются по форме имени.
	const bool bYouTube = ( nSource == GH_CHAT_SOURCE_YOUTUBE );

	// Set before the on/off early-out on purpose: toggling emotes off and back
	// on mid-session must not leave either control on a stale scale. The setter
	// early-outs on an unchanged value, which matters here - this runs once per
	// coloured range of every chat line.
	pRichText->SetInlineImageScale( gh_chat_emote_scale.GetFloat() );

	// Turned off entirely - hand the string over untouched.
	if ( !gh_chat_emotes.GetBool() )
	{
		pRichText->InsertString( pwText );
		return;
	}

	// NOTE: deliberately NOT gated on the registry having entries. Before the first emote
	// arrives the registry is empty, and an early-out here would mean the very
	// words that should trigger a lookup never trigger one - the feature could
	// never bootstrap itself.

	// Ask for artwork at the size it will actually be drawn at, so the launcher
	// resamples once instead of the picture being shrunk twice.
	const int nAskPx = pRichText->GetInlineImagePixelHeight();

	const wchar_t *p = pwText;
	const wchar_t *pRunStart = pwText;

	while ( *p )
	{
		if ( *p == L' ' )
		{
			p++;
			continue;
		}

		const wchar_t *pTokenStart = p;
		while ( *p && *p != L' ' )
			p++;
		const int nTokenLen = (int)( p - pTokenStart );

		GhEmote_t *pEmote = GhEmotes_FindInternal( pTokenStart, nTokenLen );

		// Найдено, но не из того словаря - значит, для этой строки это обычное
		// слово. Слово из чата YouTube, случайно совпавшее с эмоутом 7TV чужого
		// канала, не должно превращаться в его картинку.
		if ( pEmote && bYouTube != GhEmotes_IsEmojiName( pEmote->name ) )
			pEmote = NULL;

		if ( !pEmote )
		{
			// Unknown word: ask the launcher once, then let it stay text. The
			// answer arrives after this line is already drawn, so the first
			// sighting of an emote shows as its name and the next one as the
			// image - which in a live chat is a second or two.
			char szName[GH_EMOTE_MAX_NAME];
			if ( bAskLauncher && !bYouTube &&
				 GhEmotes_NameIsSendable( pTokenStart, nTokenLen, szName, sizeof( szName ) ) &&
				 !GhEmotes_AlreadyAsked( szName ) )
			{
				// Kept as a backstop: the hold normally asks first and gets here
				// with the word already known.
				GhEmotes_MarkAsked( szName );
				if ( !GhEmotes_AskAbout( szName, nAskPx ) )
					GhEmotes_ReArm( szName );		// never left - ask again later
			}
			continue;			// ordinary word: it stays part of the pending run
		}

		// Flush everything up to the emote, including the space before it.
		if ( pTokenStart > pRunStart )
		{
			const int nRun = (int)( pTokenStart - pRunStart );
			wchar_t wszRun[1024];
			const int nCopy = Min( nRun, (int)ARRAYSIZE( wszRun ) - 1 );
			wcsncpy( wszRun, pRunStart, nCopy );
			wszRun[nCopy] = 0;
			pRichText->InsertString( wszRun );
		}

		// The picture sits in the corner of a power-of-two texture, so the draw is
		// told how much of that texture is actually the picture.
		// Эмодзи несёт собственную высоту, эмоут - ноль, то есть общую по
		// панели. Строка вырастает под самую высокую из реально вставленных, так
		// что сообщение из одних эмодзи остаётся почти обычной высоты.
		const float flOwnScale = GhEmotes_IsEmojiName( pEmote->name )
			? MAX( 0.5f, gh_chat_emoji_scale.GetFloat() )
			: 0.0f;

		// The picture sits in the corner of a power-of-two texture, so the draw is
		// told how much of that texture is actually the picture.
		pRichText->InsertImage( pEmote->nTextureId, pEmote->nWide, pEmote->nTall,
			(float)pEmote->nWide / (float)pEmote->nPadWide,
			(float)pEmote->nTall / (float)pEmote->nPadTall,
			pEmote->nFrames, pEmote->nFrameMs, flOwnScale );
		if ( bAskLauncher )		// the visible history; the hidden overlay line never asks
			GhEmotes_TraceWord( "image", pEmote->name );
		pRunStart = p;			// resume after the emote name
	}

	if ( *pRunStart )
		pRichText->InsertString( pRunStart );
}

//-----------------------------------------------------------------------------
// Holding a line until its emotes exist.
//
// The insert pass above asks about an unknown word while it is DRAWING the line
// that contains it, so the answer is always too late for that line. These walk
// the same line the same way - split on single spaces, no punctuation splitting
// - but before anything has been drawn: one asks, both report whether any word
// is still outstanding. hud_basechat.cpp holds the line on that answer.
//
// Neither touches the registry or a panel's text, so a held line may be walked
// again on every tick for as long as it is held.
//-----------------------------------------------------------------------------
static GhEmote_t *GhEmotes_FindByNameA( const char *pszName )
{
	for ( int i = 0; i < s_Emotes.Count(); i++ )
		if ( Q_strcmp( s_Emotes[i].name, pszName ) == 0 )
			return &s_Emotes[i];
	return NULL;
}

static bool GhEmotes_WalkLine( vgui::RichText *pAskWith, const char *pszBody, int nSource )
{
	// Эмодзи YouTube никто не спрашивает: они приезжают вместе со своим
	// сообщением. Спрашивать про слова такой строки значило бы спрашивать
	// 7TV про чужой чат - и держать строку в ожидании ответа, который ничего не даст.
	if ( nSource == GH_CHAT_SOURCE_YOUTUBE )
		return false;

	// Every "the wait must be zero" case that can be answered without walking
	// anything. The no-launcher and no-channel cases fall out below, from
	// GhChat_RequestEmote refusing to queue.
	if ( !pszBody || !gh_chat_emotes.GetBool() || GhEmotes_HoldSeconds() <= 0.0f )
		return false;

	// Asked for at the size it will be drawn at, from the panel the player can
	// actually see - the scale is normally set by the insert pass, which for a
	// held line has not run yet.
	int nAskPx = 0;
	if ( pAskWith )
	{
		pAskWith->SetInlineImageScale( gh_chat_emote_scale.GetFloat() );
		nAskPx = pAskWith->GetInlineImagePixelHeight();
	}

	bool bWaiting = false;

	const char *p = pszBody;
	while ( *p )
	{
		if ( *p == ' ' )
		{
			p++;
			continue;
		}

		const char *pTokenStart = p;
		while ( *p && *p != ' ' )
			p++;
		const int nTokenLen = (int)( p - pTokenStart );

		char szName[GH_EMOTE_MAX_NAME];
		if ( nTokenLen <= 0 || nTokenLen >= (int)sizeof( szName ) )
		{
			if ( pAskWith )
				GhEmotes_TraceSkip( pTokenStart, nTokenLen );
			continue;
		}
		Q_memcpy( szName, pTokenStart, nTokenLen );
		szName[nTokenLen] = 0;

		if ( GhEmotes_FindByNameA( szName ) )
			continue;			// already a picture: nothing to wait for
		if ( !GhEmotes_NameIsSendableA( szName ) )
		{
			if ( pAskWith )
				GhEmotes_TraceSkip( pTokenStart, nTokenLen );
			continue;			// can never be one
		}

		if ( pAskWith && !GhEmotes_AlreadyAsked( szName ) )
		{
			GhEmotes_MarkAsked( szName );
			// A failure here means the request NEVER LEFT - no launcher yet, no
			// channel yet, or the outbound queue shed it under a flood. That is
			// not an answer, and recording it as one ("not an emote") retired
			// the word for the whole session: GhEmotes_ReArm deliberately
			// refuses to withdraw an answered mark, so nothing could undo it.
			//
			// Which words does that hit? The ones typed within the first seconds
			// of a session, before the 7TV set has loaded - in other words a
			// channel's most-used emotes, the very ones being asked about for
			// the first time. A chat that opens with ")) " never saw it register
			// again, however many times it appeared afterwards.
			if ( !GhEmotes_AskAbout( szName, nAskPx ) )
				GhEmotes_ReArm( szName );
		}

		if ( GhEmotes_IsWaitingFor( szName ) )
		{
			bWaiting = true;
			// Only the asking pass has to see every word; the check can stop at
			// the first outstanding one.
			if ( !pAskWith )
				break;
		}
	}

	return bWaiting;
}

bool GhEmotes_AskLine( vgui::RichText *pRichText, const char *pszBody, int nSource )
{
	const bool bWaiting = pRichText ? GhEmotes_WalkLine( pRichText, pszBody, nSource ) : false;
	GhEmotes_TraceText( bWaiting ? "line held" : "line free" );
	return bWaiting;
}

// The per-tick check for a held line. Same answer as GhEmotes_WalkLine( NULL ),
// but WalkLine scans the registry and the whole asked list (up to 2048 names)
// with strcmp for every word, and this runs every vgui frame while a line is
// held. So the asked list is scanned once, with no string compares, for the few
// words that are still pending, and only those are matched against the line.
// In the common case - every answer already in - that is all it costs.
bool GhEmotes_LineIsWaiting( const char *pszBody, int nSource )
{
	if ( nSource == GH_CHAT_SOURCE_YOUTUBE )
		return false;
	if ( !pszBody || !gh_chat_emotes.GetBool() )
		return false;
	const double dHold = (double)GhEmotes_HoldSeconds();
	if ( dHold <= 0.0 )
		return false;
	const double dNow = Plat_FloatTime();

	// Pending = asked, not answered, not yet overdue (GhEmotes_IsWaitingFor).
	// Names in the asked list are unique (MarkAsked checks), so a pending entry
	// is THE entry for its word.
	int aPending[64];
	int nPending = 0;
	for ( int i = 0; i < s_Asked.Count(); i++ )
	{
		const GhAskedWord_t &w = s_Asked[i];
		if ( w.bAnswered || ( dNow - w.dAsked ) >= dHold )
			continue;
		if ( nPending == (int)ARRAYSIZE( aPending ) )
			return GhEmotes_WalkLine( NULL, pszBody, nSource );	// rare: a flood of asks
		aPending[nPending++] = i;
	}
	if ( nPending == 0 )
		return false;

	const char *p = pszBody;
	while ( *p )
	{
		if ( *p == ' ' )
		{
			p++;
			continue;
		}

		const char *pTokenStart = p;
		while ( *p && *p != ' ' )
			p++;
		const int nTokenLen = (int)( p - pTokenStart );

		char szName[GH_EMOTE_MAX_NAME];
		if ( nTokenLen <= 0 || nTokenLen >= (int)sizeof( szName ) )
			continue;
		Q_memcpy( szName, pTokenStart, nTokenLen );
		szName[nTokenLen] = 0;

		for ( int j = 0; j < nPending; j++ )
		{
			if ( Q_strcmp( s_Asked[aPending[j]].name, szName ) != 0 )
				continue;

			// The same filters WalkLine applies before IsWaitingFor, kept so the
			// answer cannot differ: a registered word has nothing to wait for, and
			// a word that can never be sent (a Twitch code like "<3" is marked
			// under its code) is not waited on either.
			if ( !GhEmotes_FindByNameA( szName ) && GhEmotes_NameIsSendableA( szName ) )
				return true;
			break;
		}
	}
	return false;
}
