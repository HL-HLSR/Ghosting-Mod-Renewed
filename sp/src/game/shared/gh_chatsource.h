//=============================================================================
// gh_chatsource - where a chat line came from.
//
// server.dll owns the Twitch socket, client.dll draws the chat, so the two have
// to agree on one number. It travels in the GhostChat user message, after the
// colour bytes.
//
// It is a field rather than text baked into the name for a concrete reason: the
// client runs StripControlChars over every relayed name, so a colour code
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
	// 2 was YouTube, unused
	// Client-only, never on the wire (hud_chat.cpp clamps the wire byte to the
	// two above): join/leave/kick lines.
	GH_CHAT_SOURCE_SYSTEM	= 3,
};

// Brand colour, as six hex digits for COLOR_HEXCODE. Twitch's own purple, so
// the marker reads as the platform at a glance.
#define GH_CHAT_HEX_TWITCH	"9146FF"

//-----------------------------------------------------------------------------
// Who is speaking, when the platform says so.
//
// Twitch sends the roles in the "badges" IRC tag with every message, free and
// without asking. The chat shows the role as a coloured letter in front of the
// nick; gh_chat_badges 0 switches it off.
//
// One badge per line, the highest one. Twitch stacks them; a chat line in a
// 500px panel does not have the room, and the rank is what the reader is
// actually looking for.
//-----------------------------------------------------------------------------
// Ranked highest first. The value is a wire byte, clamped on arrival to
// GH_CHAT_BADGE_TWITCH_LAST.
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
};

// The wire clamp: that byte arrives over the network from server.dll.
#define GH_CHAT_BADGE_TWITCH_LAST	GH_CHAT_BADGE_SUBSCRIBER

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

#endif // GH_CHATSOURCE_H
