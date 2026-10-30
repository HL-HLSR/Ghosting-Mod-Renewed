//=============================================================================
// gh_chatsource - where a chat line came from.
//
// server.dll owns the Twitch socket, client.dll owns the launcher bridge and
// draws the chat, so the two have to agree on one number. It travels in the
// GhostChat user message, after the colour bytes.
//
// It is a field rather than text baked into the name for a concrete reason: the
// client runs GhChat_StripControlChars over every relayed name, so a colour code
// smuggled in there would be deleted before it ever reached the chat. Sending
// the source instead lets the client colour the marker itself.
//=============================================================================
#ifndef GH_CHATSOURCE_H
#define GH_CHATSOURCE_H
#ifdef _WIN32
#pragma once
#endif

enum
{
	GH_CHAT_SOURCE_LOCAL	= 0,	// this game - no marker at all
	GH_CHAT_SOURCE_TWITCH	= 1,	// purple [T]
	GH_CHAT_SOURCE_YOUTUBE	= 2,	// red [Y]
	// Client-only, never on the wire (hud_chat.cpp clamps the wire byte to the
	// three above): join/leave/kick lines. Their nick sits inside the text with
	// no ": " after it, so they skip the emote pass entirely.
	GH_CHAT_SOURCE_SYSTEM	= 3,
};

// Brand colours, as six hex digits for COLOR_HEXCODE. Twitch's own purple and
// YouTube's own red, so the marker reads as the platform at a glance.
#define GH_CHAT_HEX_TWITCH	"9146FF"
#define GH_CHAT_HEX_YOUTUBE	"FF0000"

//-----------------------------------------------------------------------------
// Who is speaking, when the platform says so.
//
// Twitch sends the roles in the "badges" IRC tag with every message, free and
// without asking. The pictures are the part that had to be solved separately:
// badges.twitch.tv no longer resolves, and the endpoint that replaced it is
// Helix, which wants a registered application, a Client-ID and a token. The
// artwork itself, though, sits on a public CDN with no auth at all - so it was
// downloaded once and now ships inside the launcher, which pushes all five
// pictures over the pipe at handshake.
//
// The normal case is therefore the real badge. The coloured letter below is the
// fallback, and it is reachable in ordinary use: no launcher at all, badges
// switched off with gh_chat_badges 0, an older launcher that sends nothing, or
// simply the first line arriving before the pictures have landed.
//
// One badge per line, the highest one. Twitch stacks them; a chat line in a
// 500px panel does not have the room, and the rank is what the reader is
// actually looking for.
//-----------------------------------------------------------------------------
// Ranked highest first. The value is BOTH a wire byte and an array index, and
// those two need different bounds - see GH_CHAT_BADGE_TWITCH_LAST and
// GH_CHAT_BADGE_LAST below. A new platform appends after LAST and updates LAST;
// nothing may be bounded by the name of whatever happens to be last today.
enum
{
	GH_CHAT_BADGE_NONE			= 0,
	GH_CHAT_BADGE_BROADCASTER	= 1,	// the streamer
	GH_CHAT_BADGE_STAFF			= 2,	// Twitch staff, admin, global mod
	GH_CHAT_BADGE_MODERATOR		= 3,
	GH_CHAT_BADGE_VIP			= 4,
	// Partner - the verified tick. Below broadcaster on purpose: a partnered
	// streamer's own messages carry broadcaster AND partner, and in their own
	// chat "this is the streamer" is the more useful of the two. Above
	// subscriber because it says something about the person rather than about
	// their relationship to this one channel.
	GH_CHAT_BADGE_PARTNER		= 5,
	GH_CHAT_BADGE_SUBSCRIBER	= 6,

	// YouTube. Separate values rather than shared ones: the artwork is different
	// and the two platforms rank their roles differently.
	GH_CHAT_BADGE_YT_OWNER		= 7,
	GH_CHAT_BADGE_YT_MODERATOR	= 8,
	GH_CHAT_BADGE_YT_VERIFIED	= 9,
	GH_CHAT_BADGE_YT_MEMBER		= 10,
};

// Two different bounds, and the difference matters.
//
// TWITCH_LAST is the WIRE clamp: that byte arrives over the network from
// server.dll, and a game server has no business asserting a YouTube role.
// LAST is the ARRAY bound, because the registry holds both platforms.
#define GH_CHAT_BADGE_TWITCH_LAST	GH_CHAT_BADGE_SUBSCRIBER
#define GH_CHAT_BADGE_LAST			GH_CHAT_BADGE_YT_MEMBER

// How many badges one line may draw.
//
// Two, because on YouTube a person can hold two things worth showing at once: a
// rank (owner or moderator - never both) and a standing (verified, or a channel
// membership). Twitch stacks far more than two, but a chat line 300px wide has
// nowhere to put them and the rank is what the reader is looking for.
#define GH_CHAT_LINE_BADGES_MAX 2

// Twitch's own badge colours, except for staff: that badge is near-black
// (#200F33) and would be a hole in the chat, so it gets a readable amber of our
// own choosing. The rest are the real ones.
#define GH_CHAT_HEX_BROADCASTER	"E71818"
#define GH_CHAT_HEX_STAFF		"FFB000"
#define GH_CHAT_HEX_MODERATOR	"00AD03"
#define GH_CHAT_HEX_VIP			"E005B9"
// The partner tick is Twitch's brand purple, which is also the colour of the
// "[T]" marker sitting immediately to its left. The lighter purple Twitch uses
// for links is close enough to read as the same badge and keeps the two markers
// apart at a glance.
#define GH_CHAT_HEX_PARTNER		"BF94FF"
#define GH_CHAT_HEX_SUBSCRIBER	"6441A4"

// A first message is a property of the MESSAGE, not of the person: the same
// chatter is ordinary again on their next line. So it does not join the badge
// enum above - it travels as its own bit and colours a marker of its own.
//
// Twitch marks these in its own client so a streamer can greet a newcomer, and
// the tag ("first-msg") arrives with every PRIVMSG at no cost.
#define GH_CHAT_HEX_FIRSTMSG	"00D1FF"

//-----------------------------------------------------------------------------
// Relayed text, cleaned before it reaches the chat HUD.
//
// Strips control bytes (below 0x20, and 0x7F) in place. The chat renderer reads
// bytes 1-8 as colour codes (COLOR_NORMAL .. COLOR_HEXCODE_ALPHA, hud_basechat.h),
// and a line break would end the line early; the only control bytes it may see
// are the ones client.dll writes into its own format strings. So every name and
// text that came from somewhere else goes through this first: a GhostChat line
// from server.dll (hud_chat.cpp) and a launcher chat.line (gh_presence.cpp).
// Bytes from 0x80 up (UTF-8) are kept. Pure, pinned by
// tools/online_lab/chat_text_tests.cpp.
//-----------------------------------------------------------------------------
inline void GhChat_StripControlChars( char *s )
{
	if ( !s )
		return;
	char *w = s;
	for ( const char *r = s; *r; r++ )
	{
		const unsigned char c = (unsigned char)*r;
		if ( c >= 0x20 && c != 0x7F )
			*w++ = *r;
	}
	*w = '\0';
}

//-----------------------------------------------------------------------------
// Whether the one-time "HLSR launcher is not attached" hint is due now
// (gh_presence.cpp GhChat_WarnNoLauncher, console + two chat lines).
//
// The owner, 2026-10-30: only for a player whose stream chat is on. That is
// gh_chat 1 AND a stream target the player asked for: a Twitch channel connected
// or connecting (gh_chat_connect, or the saved channel resuming at the first
// level), or a YouTube video. gh_chat 1 with nothing connected shows no stream,
// and a ghost server's emote pack is not the player's stream chat at all - so
// neither alone is a reason. Nothing is spent when the answer is no: the hint
// can still come once, later, when the player turns the stream chat on.
//-----------------------------------------------------------------------------
inline bool GhChat_ShouldHintNoLauncher( bool bLauncher, bool bTold, bool bChatOn, bool bHaveTwitch, bool bHaveYouTube )
{
	return !bLauncher && !bTold && bChatOn && ( bHaveTwitch || bHaveYouTube );
}

#endif // GH_CHATSOURCE_H
