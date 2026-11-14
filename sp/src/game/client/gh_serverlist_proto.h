#pragma once
// gh_serverlist_proto: the wire half of the main-menu "Servers" dialog (gh_serverlist.cpp).
//
// The dialog asks a ghserver (1.4.0 and later) for its name, version, players and race without
// joining it, with the connectionless query ghserver's README calls "Server browser query":
//
//   client  "i" u8(1) u32 request id u32 0             14 bytes
//   host    17  u32 request id u32 challenge            9 bytes
//   client  "i" u8(1) u32 request id u32 challenge     14 bytes
//   host    18  ...                                     <= 512 bytes
//
// u32 is big endian, a string a big-endian u32 length and that many bytes (UTF-8), as everywhere
// in this protocol. Type 18:
//   u32 request id, u8 format (1), str name (<= 63), str version (<= 15), u8 protocol,
//   u8 host flags, u8 players online, u8 slot limit, u8 race phase, str lobby map (<= 31),
//   u8 n, n x { str name (<= 31), u8 player flags }
//
// Pure: no engine, no Windows, no CRT, so tools/online_lab/serverlist_proto_tests.cpp pins every
// rule here against bytes ghserver's own builders produced. Nothing read off the wire is trusted:
// every length is checked against the datagram and the buffer it lands in, text is cut on a UTF-8
// character boundary, and control bytes become spaces before anything is drawn.

static const int GH_SL_QUERY_BYTES = 14;
static const unsigned char GH_SL_TYPE_CHALLENGE = 17;
static const unsigned char GH_SL_TYPE_INFO = 18;
static const unsigned char GH_SL_QUERY_VERSION = 1;
static const unsigned char GH_SL_INFO_FORMAT = 1;
static const int GH_SL_MAX_LISTED = 32;
// Longest string the parser looks at, whatever a host claims (the reply itself is <= 512).
static const unsigned int GH_SL_MAX_STRING = 511;

// Host flags (ghserver packets.js INFO_SERVER_FLAG).
enum {
	GH_SL_SERVER_REQUIRE_V2 = 1,
	GH_SL_SERVER_WHITELIST = 2,
	GH_SL_SERVER_STEAM_IDENTITY = 4,
	GH_SL_SERVER_OP_CHAT = 8
};

// Player flags (ghserver packets.js INFO_PLAYER_FLAG).
enum {
	GH_SL_PLAYER_HLSR = 1,
	GH_SL_PLAYER_OP = 2,
	GH_SL_PLAYER_SPECTATING = 4,
	GH_SL_PLAYER_RUNNER = 8,
	GH_SL_PLAYER_IDENTIFIED = 16,
	GH_SL_PLAYER_V2 = 32
};

// Race phase (ghserver packets.js RACE_PHASE).
enum {
	GH_SL_RACE_IDLE = 0,
	GH_SL_RACE_LOBBY = 1,
	GH_SL_RACE_COUNTDOWN_MAP = 2,
	GH_SL_RACE_LOADING = 3,
	GH_SL_RACE_STAGING = 4,
	GH_SL_RACE_COUNTDOWN_START = 5,
	GH_SL_RACE_RACING = 6
};

struct GhSlPlayer {
	char szName[32];
	unsigned char flags;
};

struct GhSlInfo {
	unsigned int requestId;
	unsigned char format;
	char szName[64];
	char szVersion[16];
	unsigned char protocol;
	unsigned char serverFlags;
	unsigned char players;
	unsigned char maxPlayers;
	unsigned char race;
	char szMap[32];
	int nListed;
	GhSlPlayer list[GH_SL_MAX_LISTED];
};

inline void GhServerList_PutU32( unsigned char *p, unsigned int v )
{
	p[0] = (unsigned char)( ( v >> 24 ) & 0xFF );
	p[1] = (unsigned char)( ( v >> 16 ) & 0xFF );
	p[2] = (unsigned char)( ( v >> 8 ) & 0xFF );
	p[3] = (unsigned char)( v & 0xFF );
}

inline unsigned int GhServerList_GetU32( const unsigned char *p )
{
	return ( (unsigned int)p[0] << 24 ) | ( (unsigned int)p[1] << 16 ) | ( (unsigned int)p[2] << 8 ) | (unsigned int)p[3];
}

// The query into out; returns GH_SL_QUERY_BYTES, or 0 when it does not fit.
inline int GhServerList_BuildQuery( unsigned char *out, int nOut, unsigned int requestId, unsigned int challenge )
{
	if ( !out || nOut < GH_SL_QUERY_BYTES )
		return 0;
	GhServerList_PutU32( out, 1 );
	out[4] = 'i';
	out[5] = GH_SL_QUERY_VERSION;
	GhServerList_PutU32( out + 6, requestId );
	GhServerList_PutU32( out + 10, challenge );
	return GH_SL_QUERY_BYTES;
}

// Type 17. A zero challenge means "none" in the protocol and is refused.
inline bool GhServerList_ParseChallenge( const unsigned char *p, int n, unsigned int &requestId, unsigned int &challenge )
{
	if ( !p || n < 9 || p[0] != GH_SL_TYPE_CHALLENGE )
		return false;
	const unsigned int c = GhServerList_GetU32( p + 5 );
	if ( c == 0 )
		return false;
	requestId = GhServerList_GetU32( p + 1 );
	challenge = c;
	return true;
}

// Reads one string at p[*at] into out (nOut bytes with the terminator). False when the length or
// the bytes run past n, or the length is past GH_SL_MAX_STRING. A string longer than out is cut
// on a UTF-8 character boundary (a lead byte whose continuation bytes would not all fit goes
// with them); bytes below 0x20, 0x7F and NUL become spaces.
inline bool GhServerList_ReadString( const unsigned char *p, int n, int *at, char *out, int nOut )
{
	if ( *at + 4 > n )
		return false;
	const unsigned int len = GhServerList_GetU32( p + *at );
	*at += 4;
	if ( len > GH_SL_MAX_STRING || len > (unsigned int)( n - *at ) )
		return false;
	int keep = (int)len;
	if ( keep > nOut - 1 )
	{
		keep = nOut - 1;
		// p[*at + keep] is the first byte dropped; if it continues a character, that character
		// began before the cut and is dropped whole.
		while ( keep > 0 && ( p[*at + keep] & 0xC0 ) == 0x80 )
			--keep;
	}
	for ( int i = 0; i < keep; ++i )
	{
		const unsigned char ch = p[*at + i];
		out[i] = ( ch < 0x20 || ch == 0x7F ) ? ' ' : (char)ch;
	}
	out[keep] = 0;
	*at += (int)len;
	return true;
}

inline bool GhServerList_ReadU8( const unsigned char *p, int n, int *at, unsigned char &v )
{
	if ( *at + 1 > n )
		return false;
	v = p[*at];
	*at += 1;
	return true;
}

// Type 18 into info. False for anything that is not a whole format-1 reply; bytes after the
// player list are a later format's and are ignored.
inline bool GhServerList_ParseInfo( const unsigned char *p, int n, GhSlInfo &info )
{
	if ( !p || n < 6 || p[0] != GH_SL_TYPE_INFO )
		return false;
	info.requestId = GhServerList_GetU32( p + 1 );
	info.format = p[5];
	if ( info.format != GH_SL_INFO_FORMAT )
		return false;
	int at = 6;
	unsigned char listed = 0;
	if ( !GhServerList_ReadString( p, n, &at, info.szName, (int)sizeof( info.szName ) )
		|| !GhServerList_ReadString( p, n, &at, info.szVersion, (int)sizeof( info.szVersion ) )
		|| !GhServerList_ReadU8( p, n, &at, info.protocol )
		|| !GhServerList_ReadU8( p, n, &at, info.serverFlags )
		|| !GhServerList_ReadU8( p, n, &at, info.players )
		|| !GhServerList_ReadU8( p, n, &at, info.maxPlayers )
		|| !GhServerList_ReadU8( p, n, &at, info.race )
		|| !GhServerList_ReadString( p, n, &at, info.szMap, (int)sizeof( info.szMap ) )
		|| !GhServerList_ReadU8( p, n, &at, listed ) )
		return false;
	if ( listed > GH_SL_MAX_LISTED )
		return false;
	for ( int i = 0; i < (int)listed; ++i )
	{
		if ( !GhServerList_ReadString( p, n, &at, info.list[i].szName, (int)sizeof( info.list[i].szName ) )
			|| !GhServerList_ReadU8( p, n, &at, info.list[i].flags ) )
			return false;
	}
	info.nListed = (int)listed;
	return true;
}

// "a.b.c.d" or "a.b.c.d:port" (spaces around it allowed) into ip and port; nDefaultPort when
// there is no port. Only IPv4 literals: a host name would need a DNS lookup, and the dialog never
// blocks a frame. 0.0.0.0 and 255.255.255.255 are not servers.
inline bool GhServerList_ParseAddress( const char *psz, unsigned char ip[4], unsigned short &port, int nDefaultPort )
{
	if ( !psz )
		return false;
	while ( *psz == ' ' || *psz == '\t' )
		++psz;
	int octet = 0;
	for ( ; octet < 4; ++octet )
	{
		int digits = 0;
		int value = 0;
		while ( *psz >= '0' && *psz <= '9' )
		{
			if ( ++digits > 3 )
				return false;
			value = value * 10 + ( *psz - '0' );
			++psz;
		}
		if ( digits == 0 || value > 255 )
			return false;
		ip[octet] = (unsigned char)value;
		if ( octet < 3 )
		{
			if ( *psz != '.' )
				return false;
			++psz;
		}
	}
	int nPort = nDefaultPort;
	if ( *psz == ':' )
	{
		++psz;
		int digits = 0;
		nPort = 0;
		while ( *psz >= '0' && *psz <= '9' )
		{
			if ( ++digits > 5 )
				return false;
			nPort = nPort * 10 + ( *psz - '0' );
			++psz;
		}
		if ( digits == 0 )
			return false;
	}
	while ( *psz == ' ' || *psz == '\t' )
		++psz;
	if ( *psz != 0 || nPort < 1 || nPort > 65535 )
		return false;
	const bool bZero = ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0;
	const bool bAll = ip[0] == 255 && ip[1] == 255 && ip[2] == 255 && ip[3] == 255;
	if ( bZero || bAll )
		return false;
	port = (unsigned short)nPort;
	return true;
}

// "a.b.c.d:port" into out (cut to nOut, always terminated).
inline void GhServerList_FormatAddress( const unsigned char ip[4], unsigned short port, char *out, int nOut )
{
	if ( !out || nOut <= 0 )
		return;
	char tmp[32];
	int n = 0;
	for ( int i = 0; i < 4; ++i )
	{
		const int v = ip[i];
		if ( v >= 100 ) tmp[n++] = (char)( '0' + v / 100 );
		if ( v >= 10 ) tmp[n++] = (char)( '0' + ( v / 10 ) % 10 );
		tmp[n++] = (char)( '0' + v % 10 );
		tmp[n++] = ( i < 3 ) ? '.' : ':';
	}
	char rev[8];
	int r = 0;
	unsigned int pv = port;
	do
	{
		rev[r++] = (char)( '0' + pv % 10 );
		pv /= 10;
	} while ( pv > 0 );
	while ( r > 0 )
		tmp[n++] = rev[--r];
	tmp[n] = 0;
	int i = 0;
	for ( ; i < nOut - 1 && tmp[i]; ++i )
		out[i] = tmp[i];
	out[i] = 0;
}
