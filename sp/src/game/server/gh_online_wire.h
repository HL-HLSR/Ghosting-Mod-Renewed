#pragma once
// gh_online_wire: the pure decisions of online protocol v2.
//
// Two 8-byte secrets per session, never zero:
//   C  drawn by the client for each connect; the server writes it right after the type byte
//      of every packet it sends, so an off-path attacker (who never sees C) cannot forge a
//      server packet;
//   S  drawn by the server and sent only in the accept (07 C S) to the endpoint that
//      connected; the client writes it right after the opcode of every packet it sends.
//
// The receive thread classifies the raw bytes before any parse, so everything that decides
// whether a datagram is believed lives here, with no SFML, no engine and no globals, and is
// pinned cell by cell by tools/online_lab/online_wire_tests.cpp. So do the decisions about
// what we send: whether a packet may go out and carries S, what the announce settles on when
// it gives up, and what is sent again at a settle. GhostOnlineEngine.cpp does the sockets, the
// queue and the console lines around these answers.

// A token is kept as the 8 wire bytes. On the wire it is two sf::Uint32, which SFML writes in
// network (big-endian) order, so b[0..7] are exactly the bytes after the type byte and a
// prefix check is a plain byte compare; FromU32 / ToU32 convert for `pack << hi << lo`.
struct GhOnlineToken { unsigned char b[8]; };

static const unsigned char GH_ONLINE_WIRE_TYPE_ACCEPTED = 7;   // server packet type 7, "accepted"

inline bool GhOnlineWire_IsZero( const GhOnlineToken &t )
{
	for ( int i = 0; i < 8; ++i )
	{
		if ( t.b[i] != 0 )
			return false;
	}
	return true;
}

inline void GhOnlineWire_ToU32( const GhOnlineToken &t, unsigned int &hi, unsigned int &lo )
{
	hi = ( (unsigned int)t.b[0] << 24 ) | ( (unsigned int)t.b[1] << 16 ) | ( (unsigned int)t.b[2] << 8 ) | (unsigned int)t.b[3];
	lo = ( (unsigned int)t.b[4] << 24 ) | ( (unsigned int)t.b[5] << 16 ) | ( (unsigned int)t.b[6] << 8 ) | (unsigned int)t.b[7];
}

inline GhOnlineToken GhOnlineWire_FromU32( unsigned int hi, unsigned int lo )
{
	GhOnlineToken t;
	t.b[0] = (unsigned char)( ( hi >> 24 ) & 0xFF );
	t.b[1] = (unsigned char)( ( hi >> 16 ) & 0xFF );
	t.b[2] = (unsigned char)( ( hi >> 8 ) & 0xFF );
	t.b[3] = (unsigned char)( hi & 0xFF );
	t.b[4] = (unsigned char)( ( lo >> 24 ) & 0xFF );
	t.b[5] = (unsigned char)( ( lo >> 16 ) & 0xFF );
	t.b[6] = (unsigned char)( ( lo >> 8 ) & 0xFF );
	t.b[7] = (unsigned char)( lo & 0xFF );
	return t;
}

// Whether bytes 1..8 of a server datagram are C. A zero C is "no token yet" and never
// matches: a legacy payload can start with 8 zero bytes (a position at the origin), and a
// match there would make a legacy server look like a v2 one.
inline bool GhOnlineWire_HasPrefix( const unsigned char *p, int n, const GhOnlineToken &c )
{
	if ( !p || n < 9 || GhOnlineWire_IsZero( c ) )
		return false;
	for ( int i = 0; i < 8; ++i )
	{
		if ( p[1 + i] != c.b[i] )
			return false;
	}
	return true;
}

enum GhOnlineMode {
	GH_ONLINE_ANNOUNCING,	// a v2 `c` was sent, no accept yet: the server's version is unknown
	GH_ONLINE_V2,			// the server answered 07 C S: only packets carrying C are believed
	GH_ONLINE_LEGACY		// the server answered a bare 07: behaves as before protocol v2
};

enum GhOnlineVerdict {
	GH_PKT_V2,				// carries C: strip the 8 bytes after the type byte and parse
	GH_PKT_LEGACY,			// parse as it is, the way every packet was parsed before v2
	GH_PKT_QUEUE,			// announcing: keep it until the server's version is known
	GH_PKT_DROP				// not from our server (or not a packet at all): drop it
};

// What to do with one server datagram of n bytes, before any parse:
//
//   mode        prefixed by C   unprefixed bare 07 (n == 1)   other unprefixed
//   ANNOUNCING  V2              LEGACY                        QUEUE
//   V2          V2              DROP                          DROP
//   LEGACY      V2              LEGACY                        LEGACY
//
// - ANNOUNCING queues what it cannot place yet rather than parsing it: a forged legacy packet
//   (a refusal, say) must not act on a connect that a v2 server is about to accept.
// - V2 believes only C. A v2 server prefixes every packet, so a bare 07 there is not from it.
// - A V2 verdict on type 7 says only that C is there, not that S is: the caller needs
//   n >= 17 to read S, and ignores a shorter one.
// - LEGACY treats C as proof the server really is v2 (only that server knows C), for every
//   type: the engine then re-announces to learn S. So a client pushed into legacy by an
//   injected unprefixed packet heals instead of staying unauthenticated (controller Ruling 8).
// - n <= 0 has no type byte: dropped in every mode, as the receive thread already does.
// - A mode outside the enum fails closed.
inline GhOnlineVerdict GhOnlineWire_Classify( GhOnlineMode mode, const unsigned char *p, int n, const GhOnlineToken &c )
{
	if ( !p || n <= 0 )
		return GH_PKT_DROP;
	const bool bPrefixed = GhOnlineWire_HasPrefix( p, n, c );
	const bool bBareAccept = ( n == 1 && p[0] == GH_ONLINE_WIRE_TYPE_ACCEPTED );
	if ( mode == GH_ONLINE_ANNOUNCING )
	{
		if ( bPrefixed )
			return GH_PKT_V2;
		return bBareAccept ? GH_PKT_LEGACY : GH_PKT_QUEUE;
	}
	if ( mode == GH_ONLINE_V2 )
		return bPrefixed ? GH_PKT_V2 : GH_PKT_DROP;
	if ( mode == GH_ONLINE_LEGACY )
		return bPrefixed ? GH_PKT_V2 : GH_PKT_LEGACY;
	return GH_PKT_DROP;
}

// Whether the announce gives up on v2, consulted before each re-announce: something is
// talking to us (packets were queued), none of it carried C, and the server has had two
// announces to answer 07 C S. Then the queued packets are replayed as legacy; a queued legacy
// refusal (type 5) is applied only at this point, so a forged one cannot break a v2 connect.
inline bool GhOnlineWire_ShouldFallBack( int nQueued, bool bSawPrefixed, int nAnnounceTries )
{
	return nQueued > 0 && !bSawPrefixed && nAnnounceTries >= 2;
}

// Whether a packet we send carries S after its opcode: in V2, once the host gave it to us.
inline bool GhOnlineWire_SignWithS( GhOnlineMode mode, bool bHaveS )
{
	return mode == GH_ONLINE_V2 && bHaveS;
}

// Ruling 16 (final review I1): what the client may send. While ANNOUNCING the host's version is
// unknown, so nothing goes out but the announce `c` itself (bAnnounce):
// - a v2 host drops every packet without S, unparsed, and logs it as `bad-token`, so position
//   lines sent in that round trip were useless and made the counter read like forgery;
// - an edge-triggered packet (spectate, appearance, a /race line) dropped there was never sent
//   again (deferred minor T4-3).
// A legacy host settles the mode with its bare 07 within one round trip, and an announce that
// gives up without any answer settles on LEGACY (GhOnlineWire_GiveUpMode), so nothing waits
// longer than the announce. V2 also needs S. A mode outside the enum fails closed.
inline bool GhOnlineWire_MaySend( GhOnlineMode mode, bool bHaveS, bool bAnnounce )
{
	if ( bAnnounce )
		return true;
	if ( mode == GH_ONLINE_V2 )
		return bHaveS;
	return mode == GH_ONLINE_LEGACY;
}

// The mode the announce settles on when its tries are spent with neither 07 C S nor a bare 07,
// and nothing queued to fall back on (GhOnlineWire_ShouldFallBack is checked first).
// - Nothing carried C: LEGACY. A host before 1.3.0 gives an unconfirmed session nothing but
//   its bare 07 and the roster: no heartbeat, and a duplicate announce gets the roster again,
//   not another 07. In an empty lobby with that 07 lost, only our first unsigned packet
//   confirms the session and starts its heartbeats, so staying silent would time out 10 s
//   after the first announce. A v2 host would have answered one of the announces; if its
//   07 C S still comes, LEGACY + C is V2 (Classify, Ruling 8).
// - Something carried C: the host is v2 and has not given us S. Stay ANNOUNCING: we send
//   nothing it could use, and checkConnectionTimeout ends the session.
inline GhOnlineMode GhOnlineWire_GiveUpMode( bool bSawPrefixed )
{
	return bSawPrefixed ? GH_ONLINE_ANNOUNCING : GH_ONLINE_LEGACY;
}

// T4-3: whether our appearance ('v', sent only when it changes) goes out again when the
// session settles on eSettled, given the mode it was settled on before (ePrevSettled; the
// announce starts at ANNOUNCING) and whether a change was held back by GhOnlineWire_MaySend.
// - Held back: it never left, so it goes now.
// - Settled LEGACY before, V2 now (a late 07 C S, or Ruling 8): what we sent in between had
//   no S, and a v2 host dropped it.
// - Otherwise the announce carried the current colours.
// Not a settle (eSettled neither V2 nor LEGACY): never. The spectate state needs no rule: the
// engine forgets what it last sent at every settle, so the next frame sends it if it is set.
inline bool GhOnlineWire_ResendAppearanceAtSettle( bool bHeldBack, GhOnlineMode ePrevSettled, GhOnlineMode eSettled )
{
	if ( eSettled != GH_ONLINE_V2 && eSettled != GH_ONLINE_LEGACY )
		return false;
	return bHeldBack || ( ePrevSettled == GH_ONLINE_LEGACY && eSettled == GH_ONLINE_V2 );
}

// The moment the client's timeout counts silence from: the latest of the last datagram the host
// sent us (or the connect, which sets it), the first announce, and a silent give-up into LEGACY
// (0 = none of the last two). Before the give-up the host has said nothing yet and only the
// announce is waiting for an answer. After it, a 1.2.0 host whose bare 07 was lost (in an
// empty lobby) only starts heartbeats once our first line confirms the session, every 2 s, so
// counting from the first announce (~6 s earlier) left a lost first heartbeat no room. The
// bound stays: a host that never answers ends the session one timeout after the give-up, which
// happens at most once a session (GhOnlineWire_GiveUpMode needs no C seen, and only a datagram
// with C moves LEGACY back to announcing).
inline double GhOnlineWire_TimeoutBase( double flLastRecv, double flFirstAnnounce, double flLegacyGiveUp )
{
	double flBase = flLastRecv;
	if ( flFirstAnnounce > flBase )
		flBase = flFirstAnnounce;
	if ( flLegacyGiveUp > flBase )
		flBase = flLegacyGiveUp;
	return flBase;
}

inline bool GhOnlineWire_TimedOut( double flNow, double flBase, double flTimeout )
{
	return flNow - flBase > flTimeout;
}

// Type 14: the host operator's 7TV emote pack (ghserver EMOTE_PACK, restored in 1.3.2). The host
// sends it to each joining session twice (legacy: at the roster and at confirmation; v2: at
// confirmation and with the next heartbeat), always the same value for a session. Legacy bytes
// `0e | u32be len | len bytes` (sf::Packet's std::string); v2 has C after the type byte, which
// receiveDatagram strips before the parse like for every other type. Which datagrams are heard at
// all is decided as for every packet: the receive thread keeps only the session's own server
// endpoint, and GhOnlineWire_Classify believes it per mode (v2: only with C).
static const unsigned char GH_ONLINE_WIRE_TYPE_EMOTE_PACK = 14;

// The longest pack the client can keep: client.dll reads it into char[40] (gh_presence.cpp,
// szPack and s_szEmotePack), and ghserver's builder cuts at the same 39 (MAX_EMOTE_PACK_LENGTH).
// No valid source is longer than 37 ("user:" + 32), so a cut value could never pass anyway; the
// cap makes the refusal explicit instead of relying on that.
static const int GH_ONLINE_EMOTE_PACK_MAX = 39;

// Whether psz is an emote source the launcher accepts. Mirrors client.dll's
// GhPresence_IsValidEmoteSource, which mirrors the launcher's EMOTE_SOURCE_RE:
//   [0-9]{1,20} | twitch:[0-9]{1,20} | (set|user):[0-9A-Za-z]{1,32}
// The launcher drops the whole pipe on anything else, and the pack ends up in a JSON line to it.
// The length of pszPrefix when psz starts with it, else 0 (no CRT: this header stays pure).
inline int GhOnlineWire_StartsWith( const char *psz, const char *pszPrefix )
{
	int i = 0;
	for ( ; pszPrefix[i]; ++i )
	{
		if ( psz[i] != pszPrefix[i] )
			return 0;
	}
	return i;
}

inline bool GhOnlineWire_IsEmoteSource( const char *psz )
{
	if ( !psz )
		return false;
	const char *p = psz;
	bool bAlnum = false;
	int nMax = 20;
	int nTag = 0;
	if ( ( nTag = GhOnlineWire_StartsWith( p, "twitch:" ) ) != 0 )		{ p += nTag; }
	else if ( ( nTag = GhOnlineWire_StartsWith( p, "set:" ) ) != 0 )	{ p += nTag; bAlnum = true; nMax = 32; }
	else if ( ( nTag = GhOnlineWire_StartsWith( p, "user:" ) ) != 0 )	{ p += nTag; bAlnum = true; nMax = 32; }

	int n = 0;
	for ( ; *p; ++p, ++n )
	{
		const char ch = *p;
		const bool bOk = ( ch >= '0' && ch <= '9' ) ||
			( bAlnum && ( ( ch >= 'a' && ch <= 'z' ) || ( ch >= 'A' && ch <= 'Z' ) ) );
		if ( !bOk || n >= nMax )
			return false;
	}
	return n >= 1;
}

// Reads the pack of a type 14 datagram as parsePacket gets it (p[0] is the type, C already gone)
// into pOut. The same single string the pre-2026-10-22 client read (`*toRead >> pack`); bytes after
// it are ignored like every optional trailing field. Refused (false, pOut = ""): not type 14, no
// length, a length past the datagram or past GH_ONLINE_EMOTE_PACK_MAX, an empty pack (the host
// never sends one; leaving the server is what clears it), a NUL inside, a pOut that cannot hold it,
// or a value GhOnlineWire_IsEmoteSource refuses.
inline bool GhOnlineWire_ReadEmotePack( const unsigned char *p, int n, char *pOut, int nOutSize )
{
	if ( !pOut || nOutSize <= 0 )
		return false;
	pOut[0] = 0;
	if ( !p || n < 5 || p[0] != GH_ONLINE_WIRE_TYPE_EMOTE_PACK )
		return false;
	const unsigned int nLen = ( (unsigned int)p[1] << 24 ) | ( (unsigned int)p[2] << 16 ) | ( (unsigned int)p[3] << 8 ) | (unsigned int)p[4];
	if ( nLen == 0 || nLen > (unsigned int)GH_ONLINE_EMOTE_PACK_MAX || nLen > (unsigned int)( n - 5 ) || (int)nLen >= nOutSize )
		return false;
	for ( unsigned int i = 0; i < nLen; ++i )
	{
		if ( p[5 + i] == 0 )
			return false;
	}
	for ( unsigned int i = 0; i < nLen; ++i )
		pOut[i] = (char)p[5 + i];
	pOut[nLen] = 0;
	if ( !GhOnlineWire_IsEmoteSource( pOut ) )
	{
		pOut[0] = 0;
		return false;
	}
	return true;
}

// Whether a pack read off the wire changes the one in force (pszHave, "" or NULL = none). The host
// repeats it on purpose, and a repeat changes nothing; another value replaces it; an empty one is
// never a change (only leaving the server clears the pack).
inline bool GhOnlineWire_EmotePackIsNew( const char *pszHave, const char *pszPack )
{
	if ( !pszPack || !pszPack[0] )
		return false;
	if ( !pszHave )
		return true;
	int i = 0;
	while ( pszHave[i] && pszHave[i] == pszPack[i] )
		++i;
	return pszHave[i] != pszPack[i];
}

// The identity block (ghserver 1.4.0), appended to the v2 announce after C:
//   u8 GH_ONLINE_IDENTITY_TAG, u8 flags, SteamID64 as 8 big-endian bytes (zero when none)
// flags: GH_ONLINE_IDENTITY_HLSR = the game was started by the HLSR launcher (its presence
// variables are in our environment), GH_ONLINE_IDENTITY_STEAMID = the 8 bytes are a SteamID.
// Every host before 1.4.0 stops reading the announce after C (1.3.x) or after the colours, so
// the block costs them nothing. Both values are our word: the host checks no Steam ticket.
static const unsigned char GH_ONLINE_IDENTITY_TAG = 1;
static const unsigned char GH_ONLINE_IDENTITY_HLSR = 1;
static const unsigned char GH_ONLINE_IDENTITY_STEAMID = 2;
static const int GH_ONLINE_IDENTITY_BYTES = 10;

// A SteamID64 the host accepts: a public (universe 1) individual (type 1) desktop (instance 1)
// account with a non-zero account number - the top 32 bits 0x01100001. Anything else (no Steam,
// a game server or anonymous id, an emulator's zero) is not sent.
inline bool GhOnlineWire_IsPlayerSteamId( unsigned long long id )
{
	return ( id >> 32 ) == 0x01100001ULL && ( id & 0xFFFFFFFFULL ) != 0;
}

// Whether the launcher's token looks like one: exactly 64 lower-case hex digits, the shape
// client.dll's GhPresence_ReadEnvironment insists on. n is the length GetEnvironmentVariable
// returned.
inline bool GhOnlineWire_IsLauncherToken( const char *psz, int n )
{
	if ( !psz || n != 64 )
		return false;
	for ( int i = 0; i < 64; ++i )
	{
		const char ch = psz[i];
		if ( !( ( ch >= '0' && ch <= '9' ) || ( ch >= 'a' && ch <= 'f' ) ) )
			return false;
	}
	return psz[64] == 0;
}

// Writes the block into out[GH_ONLINE_IDENTITY_BYTES]. A SteamID that is not a player's is left
// out (flag clear, eight zero bytes).
inline void GhOnlineWire_BuildIdentity( unsigned char *out, bool bHlsr, unsigned long long steamId )
{
	const bool bSteam = GhOnlineWire_IsPlayerSteamId( steamId );
	out[0] = GH_ONLINE_IDENTITY_TAG;
	out[1] = (unsigned char)( ( bHlsr ? GH_ONLINE_IDENTITY_HLSR : 0 ) | ( bSteam ? GH_ONLINE_IDENTITY_STEAMID : 0 ) );
	for ( int i = 0; i < 8; ++i )
		out[2 + i] = bSteam ? (unsigned char)( ( steamId >> ( 56 - 8 * i ) ) & 0xFF ) : 0;
}

// Race control packets (spec 3.4). The server sends force map (type 8) and pause (type 9)
// only to runners; the client applies them only inside the race lobby, which is the only
// protection against a forged one in legacy mode and defence in depth in v2.
//   bLocalIsRunner  our own type-10 status says we are in the race
//   bJoinedRace     we sent /race or /ready and have not left; covers a lost (unreliable)
//                   type-10 status, so a race start never depends on it
//   bRaceArmed      the race is armed locally and waiting for the server's release
inline bool GhOnlineWire_AllowForceMap( bool bLocalIsRunner, bool bJoinedRace )
{
	return bLocalIsRunner || bJoinedRace;
}

// Pause off is a release, and releasing a player is always safe, so it is never refused.
inline bool GhOnlineWire_AllowPause( bool bOn, bool bLocalIsRunner, bool bJoinedRace, bool bRaceArmed )
{
	return !bOn || bLocalIsRunner || bJoinedRace || bRaceArmed;
}

// A chat separator as the server sees it: ghserver's sanitizeChat turns control bytes
// (below 0x20, and 0x7F) into spaces, so they split tokens like a space does.
inline bool GhOnlineWire_IsChatSpace( unsigned char ch )
{
	return ch <= 0x20 || ch == 0x7F;
}

// Whether [p, pEnd) is pszWord (lower-case ASCII), ignoring ASCII case. Only ASCII folds:
// the server's toLowerCase never turns a non-ASCII byte into an ASCII letter either.
inline bool GhOnlineWire_TokenIs( const unsigned char *p, const unsigned char *pEnd, const char *pszWord )
{
	for ( ; *pszWord; ++pszWord, ++p )
	{
		if ( p == pEnd )
			return false;
		unsigned char ch = *p;
		if ( ch >= 'A' && ch <= 'Z' )
			ch = (unsigned char)( ch - 'A' + 'a' );
		if ( ch != (unsigned char)*pszWord )
			return false;
	}
	return p == pEnd;
}

// What a chat line we send does to our place in the race lobby: +1 for /race or /ready, -1
// for /leave, 0 otherwise. The command is the first token, case-insensitive, read the way
// ghserver's onChat reads it so the local flag follows what the server actually did: leading
// separators are skipped, the line must start with '/', separators after the '/' are skipped,
// and the token is either a quoted run ("race") or the run up to the next separator.
// Not mirrored: the server also strips bidi marks; a mismatch there only leaves the runner
// flag (type-10 status) to open the gate.
inline int GhOnlineWire_ChatRaceIntent( const char *pszText )
{
	if ( !pszText )
		return 0;
	const unsigned char *s = (const unsigned char *)pszText;
	while ( *s && GhOnlineWire_IsChatSpace( *s ) )
		++s;
	if ( *s != '/' )
		return 0;
	++s;
	while ( *s && GhOnlineWire_IsChatSpace( *s ) )
		++s;

	const unsigned char *pStart = s;
	const unsigned char *pEnd = s;
	if ( *s == '"' )
	{
		const unsigned char *q = s + 1;
		while ( *q && *q != '"' )
			++q;
		if ( *q == '"' )
		{
			pStart = s + 1;
			pEnd = q;
		}
	}
	if ( pEnd == s )
	{
		while ( *pEnd && !GhOnlineWire_IsChatSpace( *pEnd ) )
			++pEnd;
	}

	if ( GhOnlineWire_TokenIs( pStart, pEnd, "race" ) || GhOnlineWire_TokenIs( pStart, pEnd, "ready" ) )
		return 1;
	if ( GhOnlineWire_TokenIs( pStart, pEnd, "leave" ) )
		return -1;
	return 0;
}
