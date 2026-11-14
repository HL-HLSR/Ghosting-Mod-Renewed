//=============================================================================
// gh_emotes - inline images in the chat.
//
// vgui::RichText cannot draw an image between two words. Its text buffer is a
// flat wchar_t vector, its format stream carries only colour/indent/clickable/
// fade, and its whole implementation contains exactly one non-text draw call
// (the selection highlight). Paint() is virtual but every member is private, so
// a subclass override inherits a blank canvas.
//
// So the chat line draws itself instead: this module owns a name -> texture
// registry and a run-drawing helper that walks a string, swaps registered names
// for their images, and lays the rest out as text.
//
// Textures come in as raw RGBA and never touch the material system or the
// filesystem: ISurface::CreateNewTextureID + DrawSetTextureRGBA hand back the
// same int id that DrawSetTexture takes, which is exactly what a vgui Paint
// needs. That matters because the images will arrive over the launcher pipe as
// pixels, with no file and no material behind them.
//=============================================================================
#ifndef GH_EMOTES_H
#define GH_EMOTES_H
#ifdef _WIN32
#pragma once
#endif

#include <vgui/VGUI.h>
#include "Color.h"

namespace vgui { class RichText; }

//-----------------------------------------------------------------------------
// Twitch role badges.
//
// Declared here rather than in a file of their own on purpose: a new .cpp needs
// an entry in client_base.vpc plus a project regeneration, and a file missing
// from the vpc does not fail the link - the ConVars and commands inside it
// simply stop existing, which is a very quiet way to lose a feature.
//
// The registry behind these is separate from the emote one and is never freed
// with it: badges are five pictures pushed once per connection, with nothing to
// re-request them, so tying them to gh_chat_emotes would mean losing them for
// the session.
//-----------------------------------------------------------------------------

// The launcher sends badges at this height. A power of two, so the pad step is a
// no-op; the width bound allows for a non-square picture, because the launcher's
// decoder caps aspect at 4:1 rather than forcing a square.
#define GH_BADGE_PX_MAX 64
#define GH_BADGE_MAX_W ( GH_BADGE_PX_MAX * 4 )

// nSlot is a GH_CHAT_BADGE_* value. Refuses a re-register at a different padded
// size: chat lines already drawn hold their texture coordinates by value.
bool GhBadges_Register( int nSlot, const unsigned char *pRGBA, int nWide, int nTall );

// Whether this badge has a picture right now. Asked once per chat line, at the
// moment the line arrives, to decide picture or coloured letter.
bool GhBadges_Have( int nBadge );

// Whether badges are wanted at all (gh_chat_badges). Separate from the question
// above: "no picture yet" falls back to a letter, "not wanted" draws nothing.
bool GhBadges_Enabled();

bool GhBadges_Get( int nBadge, int *pTextureId, int *pWide, int *pTall, float *pMaxS, float *pMaxT );

// Badge name as the launcher spells it -> GH_CHAT_BADGE_*. 0 for anything else.
int GhBadges_SlotForName( const char *pszName );

// A request for this word never made it out. Withdraws the "asked" mark so the
// word can be asked about again; a word already answered is left alone.
void GhEmotes_ReArm( const char *pszName );

//-----------------------------------------------------------------------------
// Twitch's own emotes.
//
// These do not work like 7TV emotes, and the difference decides the whole
// design: Twitch does not publish a name -> picture list any of us can read
// without a registered application. What it DOES do is tag every message with
// the emotes inside it - "emotes=25:0-4" means "characters 0..4 of this message
// are emote number 25" - and the picture for a numeric id is on a public CDN.
//
// So the id arrives with the message, from server.dll, and is paired here with
// the literal word that stood at those positions.
//
// THE ID IS THE PIPE KEY, THE CODE IS THE REGISTRY KEY, and they are never the
// same string. The chat contains "Kappa"; the launcher is asked about "tw:25";
// the answer is registered under "Kappa" again, because that is the word the
// chat has to match.
//-----------------------------------------------------------------------------

// Three characters, so "tw:" + a 44-character id is 47 - exactly the longest
// name the launcher's own charset check accepts.
#define GH_TWITCH_EMOTE_NS			"tw:"
#define GH_TWITCH_EMOTE_NS_LEN		3
#define GH_TWITCH_EMOTE_ID_MAX		45		// 44 characters and a terminator

// Remembers "this word is that emote id". First pairing for a code wins.
void GhTwitchEmotes_Learn( const char *pszCode, const char *pszId );

// The same, and immediately asks the launcher for the picture. Called when a
// pairing arrives from server.dll, which happens one message ahead of the chat
// line that taught it - so the picture is usually there by the time the word is
// drawn for the first time.
void GhTwitchEmotes_LearnAndAsk( const char *pszCode, const char *pszId );

// The word -> what to ask the launcher for. False when the word is not a known
// Twitch emote, which is the ordinary case.
bool GhTwitchEmotes_KeyForCode( const char *pszCode, char *pOut, int nOutSize );

// The answer came back keyed by the pipe key; this turns it back into the word.
const char *GhTwitchEmotes_CodeForKey( const char *pszKey );

// A different channel has a different emote vocabulary.
void GhTwitchEmotes_Forget();

// Frees the pictures belonging to a Twitch channel - its 7TV set and its native
// emotes - and forgets that their words were ever asked about, so the new
// channel's set is fetched from scratch.
//
// YouTube emoji are deliberately KEPT: they belong to the video, not to the
// Twitch channel, and the launcher remembers which ones it has already sent, so
// dropping them here would lose them for the rest of the session.
//
// CBaseHudChat::GhDropChannelEmotes is the only correct caller - the panels must
// let go of the texture ids first.
void GhEmotes_FreeChannelTextures();

// Texture-id predicates for RichText::RemoveInlineImagesIf, matching exactly
// what the two frees delete: IsEmoteTexture - any registered emote (what
// GhEmotes_FreeTextures frees); IsChannelTexture - a registered emote that is
// not a YouTube emoji (what GhEmotes_FreeChannelTextures frees). Badges match
// neither. Only meaningful BEFORE the free, while the registry holds the ids.
bool GhEmotes_IsEmoteTexture( int nTex );
bool GhEmotes_IsChannelTexture( int nTex );

// Registers (or replaces) an emote by the name chat types for it. The pixels are
// copied into a vgui texture immediately and are not referenced afterwards, so
// the caller may free them. Returns false if the surface refused the upload.
// An animated emote is ONE texture holding nFrames frames side by side. pRGBA is
// that strip: nFrames * nWide wide, nTall tall. nWide/nTall describe ONE frame.
// nFrameMs is how long each frame is shown; 0 or one frame means a still image.
bool GhEmotes_Register( const char *pszName, const unsigned char *pRGBA, int nWide, int nTall,
						int nFrames = 1, int nFrameMs = 0 );

// Caps for an animated emote. They live in the header because the inbound parser
// has to reject a bad header BEFORE it sizes an allocation from numbers that
// arrived from another process.
#define GH_EMOTE_MAX_FRAMES     16
#define GH_EMOTE_MAX_DIM        256
#define GH_EMOTE_MAX_SHEETBYTES ( 1024 * 1024 )

// Actually releases the vgui textures, not just the names. MUST NOT be called
// while any panel still holds these ids - see the comment on the definition.
// CBaseHudChat::GhDropEmoteImages is the only correct caller.
void GhEmotes_FreeTextures();

// Remembers that a word has been ANSWERED and is not an emote, so it is never
// asked about again - and so a line held for that word stops waiting on it.
void GhEmotes_MarkMiss( const char *pszName );

// Drops those memories, so every word gets one more chance. Called when the
// chat moves to another channel, and on a reconnect to the same set before that
// set has proved it loaded. A line held on one of those words falls back to
// its own deadline: a wiped word reads as unknown, not as waiting.
void GhEmotes_ForgetAsked();

// Drops only the words still waiting for an answer, keeping the answered misses.
// For a reconnect to the same set: the requests in flight died with the old
// pipe, but a word already answered "not an emote" need not be asked again.
void GhEmotes_ForgetUnanswered();

// True while a picture from the channel's 7TV set is held (not a YouTube emoji,
// not a Twitch native emote) - i.e. the set provably loaded, so its misses are
// real. Decides which of the two forgets above a same-set reconnect may use.
bool GhEmotes_HaveChannelEmotes();

// Lab trace (_gh_chat_emote_trace, off by default): "gh_emotes: trace <what>
// <fingerprint> <bytes> [extra]" for a word, "gh_emotes: trace <what>" for a
// line. The word itself is never printed. Main thread only, like Msg.
bool GhEmotes_TraceOn();
void GhEmotes_TraceWord( const char *pszWhat, const char *pszWord, const char *pszExtra = "" );
void GhEmotes_TraceText( const char *pszWhat );

// How long a line may be held, in seconds - gh_chat_emote_wait, clamped. 0 means
// no holding at all. Also the per-word expiry: a request that has been out this
// long counts as unanswered rather than still pending, so one lost request
// cannot make every later line containing that word sit out its full deadline.
float GhEmotes_HoldSeconds();

// The hold, both halves. pszBody is one chat line with its colour markup and its
// speaker name already removed - the same text the insert pass looks words up
// in. AskLine sends a request for every unknown word; both return true only
// while some word in the line is genuinely outstanding, and false the moment
// emotes are off, the hold is off, or nothing could be asked because there is no
// launcher and no channel. pRichText must be the VISIBLE history: artwork is
// requested at the height that panel draws it at.
bool GhEmotes_AskLine( vgui::RichText *pRichText, const char *pszBody, int nSource );
bool GhEmotes_LineIsWaiting( const char *pszBody, int nSource );

// Feeds text into a RichText, emitting registered names as InsertImage calls and
// everything else as InsertString. This is the real path: RichText now carries
// inline images itself, so the chat keeps its wrapping, scrollback, selection
// and per-line fade instead of any of that being reimplemented.
// bAskLauncher: whether an unknown word seen here may be sent to the launcher.
// The chat feeds two panels the same text, and they carry DIFFERENT fonts - the
// hidden overlay line uses "Default" from the client scheme, the visible history
// uses "ChatFont" from ChatScheme. Artwork is requested at the height it will be
// drawn at, so only the panel the player actually sees may ask, or the pixels
// would arrive sized for a font nobody is looking at.
// nSource is GH_CHAT_SOURCE_*, and it decides WHICH vocabulary applies.
//
// The two are not interchangeable. 7TV emotes belong to a Twitch channel and
// mean nothing on YouTube - a YouTube viewer typing a word that happens to be
// somebody's 7TV emote was getting that channel's picture, which is simply
// wrong. YouTube emoji go the other way: they arrive with their own message and
// are written in colons, so they are told apart by name shape.
//
// Local game chat counts as Twitch here: a player in the lobby types the same
// words the channel does, which is the whole point of sharing the set.
void GhEmotes_InsertText( vgui::RichText *pRichText, const wchar_t *pwText, int nSource,
						  bool bAskLauncher = true );

#endif // GH_EMOTES_H
