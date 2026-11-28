//=============================================================================
// gh_emote_name - which chat words client.dll may send to the HLSR launcher as
// 7TV emote names (emote.resolve), and which launcher may receive them.
//
// Header only and free of engine headers, so tools\online_lab\emote_name_tests
// can test it on its own.
//
// Names cross the pipe as UTF-8 inside a JSON line, at most 47 BYTES - the
// registry and every name buffer on the game side is 48 with the terminator.
//
// Three kinds:
//
//   LEGACY  [A-Za-z0-9_()!?:-], 1..47 bytes. Every launcher since 0.3.16 takes
//           these; all-digit names such as "322" were always among them.
//   WIDE    letters of any script, digits, combining marks, connector
//           punctuation and the rest of 7TV's alias punctuation (+|.'<>*$#).
//           A launcher that predates them drops the whole pipe on one - its
//           schema is closed - so these go out only after the launcher said
//           "caps" with emoteNames >= GH_EMOTE_NAMES_WIDE.
//   BAD     never sent: control, space, invisible and format characters,
//           malformed UTF-8, emoji, anything over 47 bytes.
//
// 7TV's alias rule is ^[\w\-():!+|.'?><\p{Emoji_Presentation}*$#]{1,100}$
// with a Unicode \w. Emoji are left out on purpose: every emoji in chat would
// become a request, and none of the channels this was written for alias one.
//
// The launcher's own acceptance test (protocol.js isEmoteName) is wider than
// WIDE: the same ASCII set, plus every non-ASCII code point outside the deny
// list below. GhEmoteName_PipeSafe is that test. Letters are told apart here by
// the Windows character tables, the launcher never looks at them - so the two
// can disagree about what a letter is without a word ever cutting the pipe.
// The deny list is the only thing both sides must agree on, and it is spelled
// out by hand, identically, in both repositories.
//=============================================================================
#ifndef GH_EMOTE_NAME_H
#define GH_EMOTE_NAME_H
#ifdef _WIN32
#pragma once
#endif

#ifdef _WIN32
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
#else
#include <wctype.h>
#endif
#include <string.h>

#define GH_EMOTE_NAME_MAX_BYTES		47
// The "emoteNames" value of the launcher's caps line from which WIDE names may go.
#define GH_EMOTE_NAMES_WIDE			2

enum
{
	GH_EMOTE_NAME_BAD = 0,
	GH_EMOTE_NAME_LEGACY = 1,
	GH_EMOTE_NAME_WIDE = 2,
};

// One code point of UTF-8. Returns its length (1..4), or 0 for anything that is
// not shortest-form UTF-8 of a scalar value: a stray continuation byte, a
// truncated sequence, an overlong form, a surrogate, or past U+10FFFF.
inline int GhEmoteName_DecodeUtf8( const unsigned char *p, unsigned int *pCp )
{
	const unsigned int c = p[0];
	if ( c < 0x80 )
	{
		*pCp = c;
		return 1;
	}

	int n;
	unsigned int cp, min;
	if ( c >= 0xC2 && c <= 0xDF )		{ n = 2; cp = c & 0x1F; min = 0x80; }
	else if ( c >= 0xE0 && c <= 0xEF )	{ n = 3; cp = c & 0x0F; min = 0x800; }
	else if ( c >= 0xF0 && c <= 0xF4 )	{ n = 4; cp = c & 0x07; min = 0x10000; }
	else
		return 0;

	for ( int i = 1; i < n; i++ )
	{
		if ( ( p[i] & 0xC0 ) != 0x80 )
			return 0;			// also stops at the terminator
		cp = ( cp << 6 ) | ( p[i] & 0x3F );
	}
	if ( cp < min || cp > 0x10FFFF || ( cp >= 0xD800 && cp <= 0xDFFF ) )
		return 0;

	*pCp = cp;
	return n;
}

// Never part of a name, whoever is asked. Controls, spaces and separators,
// invisible and format characters (zero widths, bidi controls, fillers, the
// U+034F and U+E0000 that 7TV and Chatterino append to beat Twitch's duplicate
// filter), variation selectors, surrogates, private use and noncharacters.
// Identical to EMOTE_NAME_DENIED in HLSR's src/main/game-presence/protocol.js.
inline bool GhEmoteName_IsDenied( unsigned int cp )
{
	static const unsigned int s_Denied[][2] =
	{
		{ 0x0080, 0x009F }, { 0x00A0, 0x00A0 }, { 0x00AD, 0x00AD }, { 0x034F, 0x034F },
		{ 0x0600, 0x0605 }, { 0x061C, 0x061C }, { 0x06DD, 0x06DD }, { 0x070F, 0x070F },
		{ 0x0890, 0x0891 }, { 0x08E2, 0x08E2 }, { 0x115F, 0x1160 }, { 0x1680, 0x1680 },
		{ 0x17B4, 0x17B5 }, { 0x180B, 0x180F }, { 0x2000, 0x200F }, { 0x2028, 0x202F },
		{ 0x205F, 0x206F }, { 0x2800, 0x2800 }, { 0x3000, 0x3000 }, { 0x3164, 0x3164 },
		{ 0xD800, 0xDFFF }, { 0xE000, 0xF8FF }, { 0xFDD0, 0xFDEF }, { 0xFE00, 0xFE0F },
		{ 0xFEFF, 0xFEFF }, { 0xFFA0, 0xFFA0 }, { 0xFFF0, 0xFFFF }, { 0x110BD, 0x110BD },
		{ 0x110CD, 0x110CD }, { 0x13430, 0x1343F }, { 0x1BCA0, 0x1BCA3 }, { 0x1D173, 0x1D17A },
		{ 0xE0000, 0xE0FFF }, { 0xF0000, 0x10FFFF },
	};

	if ( cp > 0x10FFFF || ( cp & 0xFFFE ) == 0xFFFE )
		return true;
	for ( int i = 0; i < (int)( sizeof( s_Denied ) / sizeof( s_Denied[0] ) ); i++ )
	{
		if ( cp < s_Denied[i][0] )
			return false;		// sorted
		if ( cp <= s_Denied[i][1] )
			return true;
	}
	return false;
}

inline bool GhEmoteName_IsLegacyAscii( unsigned char c )
{
	return ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) || ( c >= '0' && c <= '9' ) ||
		   c == '_' || c == '(' || c == ')' || c == '!' || c == '?' || c == ':' || c == '-';
}

// The legacy set plus the rest of 7TV's alias punctuation.
inline bool GhEmoteName_IsWideAscii( unsigned char c )
{
	return GhEmoteName_IsLegacyAscii( c ) ||
		   c == '+' || c == '|' || c == '.' || c == '\'' || c == '<' || c == '>' || c == '*' || c == '$' || c == '#';
}

// A non-ASCII letter, digit, combining mark or connector punctuation - an
// approximation of 7TV's Unicode \w from the Windows character tables. Only the
// Basic Multilingual Plane: the tables answer per UTF-16 unit.
inline bool GhEmoteName_IsWordCodePoint( unsigned int cp )
{
	if ( cp < 0x80 || cp > 0xFFFF || GhEmoteName_IsDenied( cp ) )
		return false;

	// Connector punctuation (\p{Pc}) besides '_': the tables call it punctuation.
	if ( cp == 0x203F || cp == 0x2040 || cp == 0x2054 || cp == 0xFE33 || cp == 0xFE34 ||
		 ( cp >= 0xFE4D && cp <= 0xFE4F ) || cp == 0xFF3F )
		return true;

#ifdef _WIN32
	const WCHAR wc = (WCHAR)cp;
	WORD wType1 = 0, wType3 = 0;
	if ( GetStringTypeW( CT_CTYPE1, &wc, 1, &wType1 ) && ( wType1 & ( C1_ALPHA | C1_DIGIT ) ) )
		return true;
	if ( GetStringTypeW( CT_CTYPE3, &wc, 1, &wType3 ) && ( wType3 & ( C3_NONSPACING | C3_VOWELMARK ) ) )
		return true;
	return false;
#else
	if ( iswalpha( (wint_t)cp ) || iswdigit( (wint_t)cp ) )
		return true;
	// BMP combining marks and major script blocks (locale-independent fallback)
	if ( ( cp >= 0x00C0 && cp <= 0x02AF && cp != 0x00D7 && cp != 0x00F7 ) ||
		 ( cp >= 0x0300 && cp <= 0x036F ) || // Combining Diacritical Marks
		 ( cp >= 0x0370 && cp <= 0x052F ) || // Greek, Cyrillic, Cyrillic Supplement
		 ( cp >= 0x0531 && cp <= 0x0587 ) || // Armenian
		 ( cp >= 0x0591 && cp <= 0x05F4 ) || // Hebrew
		 ( cp >= 0x0610 && cp <= 0x06FF ) || // Arabic
		 ( cp >= 0x0900 && cp <= 0x0E7F ) || // Indic & Thai
		 ( cp >= 0x1100 && cp <= 0x11FF ) || // Hangul Jamo
		 ( cp >= 0x1DC0 && cp <= 0x1EFF ) || // Combining & Latin Extended Additional
		 ( cp >= 0x20D0 && cp <= 0x20FF ) || // Combining Marks for Symbols
		 ( cp >= 0x3041 && cp <= 0x30FF ) || // Hiragana & Katakana
		 ( cp >= 0x3131 && cp <= 0x318E ) || // Hangul Compatibility Jamo
		 ( cp >= 0x3400 && cp <= 0x9FFF ) || // CJK Unified Ideographs
		 ( cp >= 0xAC00 && cp <= 0xD7A3 ) || // Hangul Syllables
		 ( cp >= 0xFE20 && cp <= 0xFE2F ) )  // Combining Half Marks
		return true;
	return false;
#endif
}

// What the game may send for this word: GH_EMOTE_NAME_*.
inline int GhEmoteName_Classify( const char *psz )
{
	if ( !psz )
		return GH_EMOTE_NAME_BAD;
	const int nLen = (int)strlen( psz );
	if ( nLen <= 0 || nLen > GH_EMOTE_NAME_MAX_BYTES )
		return GH_EMOTE_NAME_BAD;

	bool bLegacy = true;
	const unsigned char *p = (const unsigned char *)psz;
	while ( *p )
	{
		if ( *p < 0x80 )
		{
			if ( !GhEmoteName_IsWideAscii( *p ) )
				return GH_EMOTE_NAME_BAD;
			if ( !GhEmoteName_IsLegacyAscii( *p ) )
				bLegacy = false;
			p++;
			continue;
		}

		unsigned int cp = 0;
		const int n = GhEmoteName_DecodeUtf8( p, &cp );
		if ( n <= 0 || !GhEmoteName_IsWordCodePoint( cp ) )
			return GH_EMOTE_NAME_BAD;
		bLegacy = false;
		p += n;
	}
	return bLegacy ? GH_EMOTE_NAME_LEGACY : GH_EMOTE_NAME_WIDE;
}

// The launcher's acceptance test (protocol.js isEmoteName): 1..47 bytes of
// well-formed UTF-8, the wide ASCII set, any non-ASCII code point outside the
// deny list. Every GH_EMOTE_NAME_WIDE name passes it.
inline bool GhEmoteName_PipeSafe( const char *psz )
{
	if ( !psz )
		return false;
	const int nLen = (int)strlen( psz );
	if ( nLen <= 0 || nLen > GH_EMOTE_NAME_MAX_BYTES )
		return false;

	const unsigned char *p = (const unsigned char *)psz;
	while ( *p )
	{
		unsigned int cp = 0;
		const int n = GhEmoteName_DecodeUtf8( p, &cp );
		if ( n <= 0 )
			return false;
		if ( cp < 0x80 ? !GhEmoteName_IsWideAscii( (unsigned char)cp ) : GhEmoteName_IsDenied( cp ) )
			return false;
		p += n;
	}
	return true;
}

// FNV-1a over the UTF-8 bytes. The lab trace prints this instead of the word,
// so a chat word never lands in the console - or in a crash log - as text.
inline unsigned int GhEmoteName_Fingerprint( const char *psz )
{
	unsigned int h = 0x811C9DC5u;
	for ( const unsigned char *p = (const unsigned char *)psz; p && *p; p++ )
	{
		h ^= *p;
		h *= 0x01000193u;
	}
	return h;
}

#endif // GH_EMOTE_NAME_H
