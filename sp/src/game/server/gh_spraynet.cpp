//========= Ghosting Mod ==================================================//
//
// Purpose: Spray transport - see gh_spraynet.h for what this deliberately does
//			not do, and why.
//
//=========================================================================//

#include "cbase.h"
#include "gh_spraynet.h"
#include "GhostOnlineEngine.h"
#include "GhostRecord.h"
#include "filesystem.h"
#include "tier0/threadtools.h"
#include "tier1/utlbuffer.h"
#include "player.h"

#include "SFML\include\SFML\Network.hpp"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Where the blobs live, next to the textures client.dll builds from them.
#define GH_SPRAY_DIR	"materials/vgui/logos"

//-----------------------------------------------------------------------------
// A spray arriving in pieces.
//
// Assembled on the receive thread, handed to the main thread whole. Only one
// upload per sender is tracked at a time: a sender who starts a second picture
// before finishing the first has abandoned the first, and keeping both would
// let one player hold two buffers by never finishing either.
//-----------------------------------------------------------------------------
struct GhSprayIncoming_t
{
	char			szName[GH_SPRAY_NAME_LEN];
	unsigned int	nCRC;
	int				nTotal;
	int				nHave;
	int				nBytes;
	int				nChunkLen[GH_SPRAY_MAX_CHUNKS];
	unsigned char	pData[GH_SPRAY_MAX_BYTES];
	bool			bComplete;
	bool			bUsed;
};

// Guards everything the receive thread touches. The receive thread runs inside
// SFML's blocking loop and never takes any other lock, so this cannot be half
// of a cycle.
static CThreadMutex	s_SprayLock;

static GhSprayIncoming_t	s_Incoming[GH_SPRAY_MAX_REMOTE];

// Stamps that arrived while the main thread was elsewhere. Small and fixed:
// dropping the oldest is the right answer to a flood of them, because a stamp
// nobody drew is a decal nobody misses.
struct GhSprayStampMsg_t
{
	char			szName[GH_SPRAY_NAME_LEN];
	unsigned int	nCRC;
	Vector			vecPos;
};

#define GH_SPRAY_STAMP_QUEUE	16
static GhSprayStampMsg_t	s_Stamps[GH_SPRAY_STAMP_QUEUE];
static int					s_nStampCount = 0;

// Our own upload.
static unsigned int			s_nLocalCRC = 0;
static CUtlMemory< unsigned char > s_LocalBlob;
static int					s_nLocalBytes = 0;
static int					s_nLocalTotal = 0;
static int					s_nLocalSent = 0;
static float				s_flNextSend = 0.0f;

// Uploading faster than this would be refused by the host anyway
// (SPRAY_UPLOAD_RATE_PER_SECOND, 40 a second by default) and boxed as a flood.
#define GH_SPRAY_SEND_INTERVAL	0.04f


//-----------------------------------------------------------------------------
// The file name for a blob. Built from the CRC as eight hex digits and never
// from anything that came off the wire, so there is no path in it to traverse.
//-----------------------------------------------------------------------------
static void GhSprayNet_BlobPath( unsigned int nCRC, char *pszOut, int nOutLen )
{
	Q_snprintf( pszOut, nOutLen, "%s/gh_%08x.ghs", GH_SPRAY_DIR, nCRC );
}


//=============================================================================
// Receive thread
//=============================================================================

//-----------------------------------------------------------------------------
// Slot for a sender, or NULL when there is no room.
//
// Caller holds the lock.
//-----------------------------------------------------------------------------
static GhSprayIncoming_t *GhSprayNet_SlotFor( const char *pszName )
{
	for ( int i = 0; i < GH_SPRAY_MAX_REMOTE; i++ )
	{
		if ( s_Incoming[i].bUsed && !Q_stricmp( s_Incoming[i].szName, pszName ) )
			return &s_Incoming[i];
	}

	for ( int i = 0; i < GH_SPRAY_MAX_REMOTE; i++ )
	{
		if ( !s_Incoming[i].bUsed )
		{
			Q_memset( &s_Incoming[i], 0, sizeof( s_Incoming[i] ) );
			s_Incoming[i].bUsed = true;
			Q_strncpy( s_Incoming[i].szName, pszName, sizeof( s_Incoming[i].szName ) );
			return &s_Incoming[i];
		}
	}

	return NULL;
}

void GhSprayNet_ReadChunk( sf::Packet *pPacket )
{
	std::string name;
	sf::Int32 nCRC = 0, nRawBytes = 0, nTotal = 0, nIndex = 0, nLen = 0;

	if ( !( *pPacket >> name ) ) return;
	if ( !( *pPacket >> nCRC >> nRawBytes >> nTotal >> nIndex >> nLen ) ) return;

	// Every one of these is a number a stranger chose. They are checked before
	// anything is indexed, allocated or copied, because that is the only point
	// at which checking them is worth anything.
	if ( name.empty() || name.length() >= GH_SPRAY_NAME_LEN ) return;
	if ( nTotal < 1 || nTotal > GH_SPRAY_MAX_CHUNKS ) return;
	if ( nIndex < 0 || nIndex >= nTotal ) return;
	if ( nLen < 1 || nLen > GH_SPRAY_CHUNK_BYTES ) return;
	if ( nIndex < nTotal - 1 && nLen != GH_SPRAY_CHUNK_BYTES ) return;
	if ( nRawBytes < 1 || nRawBytes > GH_SPRAY_MAX_BYTES ) return;

	// Chunks are fixed size except the last, so where this one belongs is
	// arithmetic rather than a running total the sender could steer.
	const int nOffset = nIndex * GH_SPRAY_CHUNK_BYTES;
	if ( nOffset < 0 || nOffset + nLen > GH_SPRAY_MAX_BYTES ) return;

	unsigned char pTemp[GH_SPRAY_CHUNK_BYTES];
	for ( int i = 0; i < nLen; i++ )
	{
		sf::Uint8 b = 0;
		if ( !( *pPacket >> b ) ) return;	// short packet: nothing has been stored yet
		pTemp[i] = (unsigned char)b;
	}

	AUTO_LOCK( s_SprayLock );

	GhSprayIncoming_t *pSlot = GhSprayNet_SlotFor( name.c_str() );
	if ( !pSlot ) return;

	// A finished blob waiting for the main thread is not overwritten - the
	// sender would be able to swap the picture out from under the write.
	if ( pSlot->bComplete ) return;

	if ( pSlot->nCRC != (unsigned int)nCRC || pSlot->nTotal != nTotal )
	{
		// New picture, or a restart. Whatever was half-arrived is gone.
		char szName[GH_SPRAY_NAME_LEN];
		Q_strncpy( szName, pSlot->szName, sizeof( szName ) );
		Q_memset( pSlot, 0, sizeof( *pSlot ) );
		pSlot->bUsed = true;
		Q_strncpy( pSlot->szName, szName, sizeof( pSlot->szName ) );
		pSlot->nCRC = (unsigned int)nCRC;
		pSlot->nTotal = nTotal;
	}

	// Re-sending a piece is what a client does when a datagram is lost, so it
	// is not an error - but it must not be counted twice.
	if ( pSlot->nChunkLen[nIndex] != 0 )
		return;

	Q_memcpy( pSlot->pData + nOffset, pTemp, nLen );
	pSlot->nChunkLen[nIndex] = nLen;
	pSlot->nHave++;
	pSlot->nBytes += nLen;

	if ( pSlot->nHave >= pSlot->nTotal )
		pSlot->bComplete = true;
}

void GhSprayNet_ReadStamp( sf::Packet *pPacket )
{
	std::string name;
	sf::Int32 nCRC = 0;
	float x = 0.0f, y = 0.0f, z = 0.0f;

	if ( !( *pPacket >> name ) ) return;
	if ( !( *pPacket >> nCRC >> x >> y >> z ) ) return;
	if ( name.empty() || name.length() >= GH_SPRAY_NAME_LEN ) return;

	// A non-finite coordinate would put a decal at a NaN position and take the
	// renderer with it. MAX_COORDINATE on the host is the same 1e6.
	if ( !IsFinite( x ) || !IsFinite( y ) || !IsFinite( z ) ) return;
	if ( fabs( x ) > 1e6f || fabs( y ) > 1e6f || fabs( z ) > 1e6f ) return;

	AUTO_LOCK( s_SprayLock );

	if ( s_nStampCount >= GH_SPRAY_STAMP_QUEUE )
		return;

	GhSprayStampMsg_t &msg = s_Stamps[s_nStampCount++];
	Q_strncpy( msg.szName, name.c_str(), sizeof( msg.szName ) );
	msg.nCRC = (unsigned int)nCRC;
	msg.vecPos.Init( x, y, z );
}


//=============================================================================
// Main thread
//=============================================================================

//-----------------------------------------------------------------------------
// Tells client.dll a spray landed. The message carries an identifier and a
// position and nothing else - client.dll finds the blob on disk by that same
// identifier, and decides for itself whether it is a picture.
//-----------------------------------------------------------------------------
static void GhSprayNet_TellClient( const char *pszName, unsigned int nCRC, const Vector &vecPos )
{
	CBasePlayer *pPlayer = UTIL_GetLocalPlayer();
	if ( !pPlayer ) return;

	CSingleUserRecipientFilter user( pPlayer );
	user.MakeReliable();
	UserMessageBegin( user, "GhSprayStamp" );
	{
		WRITE_STRING( pszName );
		WRITE_LONG( (int)nCRC );
		WRITE_FLOAT( vecPos.x );
		WRITE_FLOAT( vecPos.y );
		WRITE_FLOAT( vecPos.z );
	}
	MessageEnd();
}

//-----------------------------------------------------------------------------
// Writes a finished blob out. The name is ours, the bytes are not, and nothing
// here pretends to know what they mean.
//-----------------------------------------------------------------------------
static void GhSprayNet_WriteBlob( unsigned int nCRC, const unsigned char *pData, int nBytes )
{
	char szPath[MAX_PATH];
	GhSprayNet_BlobPath( nCRC, szPath, sizeof( szPath ) );

	// Already here: same identifier, same bytes, nothing to do. This is what
	// makes a player who rejoins repeatedly cost one write rather than many.
	if ( g_pFullFileSystem->FileExists( szPath, "GAME" ) )
		return;

	// A budget on genuinely new pictures, per session.
	//
	// Everything else here is bounded by size, and none of it bounds how OFTEN.
	// A hostile host can publish a different picture as fast as the drip allows
	// and every one of them is a new file, because the name is the content. At
	// 24 KB a piece that is slow vandalism of somebody's disk rather than an
	// attack, but it is the one cost in this path with no ceiling of its own,
	// so here is one. A real lobby never approaches it.
	static int s_nWritten = 0;
	if ( s_nWritten >= 256 )
	{
		static bool s_bSaid = false;
		if ( !s_bSaid )
		{
			s_bSaid = true;
			Warning( "gh_spray: this host has sent 256 different sprays; ignoring the rest until restart.\n" );
		}
		return;
	}
	s_nWritten++;

	g_pFullFileSystem->CreateDirHierarchy( GH_SPRAY_DIR, "DEFAULT_WRITE_PATH" );

	CUtlBuffer buf( 0, nBytes, 0 );
	buf.Put( pData, nBytes );
	if ( !g_pFullFileSystem->WriteFile( szPath, "DEFAULT_WRITE_PATH", buf ) )
		Warning( "gh_spray: could not write %s\n", szPath );
}

//-----------------------------------------------------------------------------
// Pushes out the next piece of our own spray.
//-----------------------------------------------------------------------------
static void GhSprayNet_SendNextChunk( void )
{
	if ( s_nLocalSent >= s_nLocalTotal ) return;

	const float flNow = gpGlobals->curtime;
	if ( flNow < s_flNextSend ) return;
	s_flNextSend = flNow + GH_SPRAY_SEND_INTERVAL;

	const int nOffset = s_nLocalSent * GH_SPRAY_CHUNK_BYTES;
	int nLen = s_nLocalBytes - nOffset;
	if ( nLen > GH_SPRAY_CHUNK_BYTES ) nLen = GH_SPRAY_CHUNK_BYTES;
	if ( nLen <= 0 )
	{
		s_nLocalSent = s_nLocalTotal;
		return;
	}

	sf::Packet pack;
	pack << "p" << GhostRecord::getGhostName()
		 << (sf::Int32)s_nLocalCRC << (sf::Int32)s_nLocalBytes
		 << (sf::Int32)s_nLocalTotal << (sf::Int32)s_nLocalSent
		 << (sf::Int32)nLen;
	pack.append( s_LocalBlob.Base() + nOffset, nLen );

	GhostOnlineEngine::sendRaw( pack );
	s_nLocalSent++;

	if ( s_nLocalSent >= s_nLocalTotal )
		DevMsg( "gh_spray: uploaded %d bytes in %d pieces\n", s_nLocalBytes, s_nLocalTotal );
}

void GhSprayNet_Think( void )
{
	if ( !GhostOnlineEngine::isOnline() )
		return;

	GhSprayNet_SendNextChunk();

	// Everything below is done under the lock only long enough to take a copy:
	// writing a file and sending a usermessage are not things to do while the
	// receive thread is waiting.
	//
	// One blob per frame, deliberately. Draining every finished upload in one
	// pass would let a host that floods completed sprays turn a frame into
	// sixteen file writes; at one a frame the disk cost is bounded by the frame
	// rate and a genuine lobby still fills in well under a second.
	{
		unsigned int nCRC = 0;
		int nBytes = 0;
		static unsigned char s_scratch[GH_SPRAY_MAX_BYTES];
		bool bHave = false;

		{
			AUTO_LOCK( s_SprayLock );
			for ( int i = 0; i < GH_SPRAY_MAX_REMOTE; i++ )
			{
				if ( !s_Incoming[i].bUsed || !s_Incoming[i].bComplete )
					continue;
				nCRC = s_Incoming[i].nCRC;
				nBytes = s_Incoming[i].nBytes;
				if ( nBytes > 0 && nBytes <= GH_SPRAY_MAX_BYTES )
				{
					Q_memcpy( s_scratch, s_Incoming[i].pData, nBytes );
					bHave = true;
				}
				// Consumed either way: a blob that failed its own size check is
				// not going to pass it next time.
				s_Incoming[i].bComplete = false;
				s_Incoming[i].nHave = 0;
				s_Incoming[i].nBytes = 0;
				Q_memset( s_Incoming[i].nChunkLen, 0, sizeof( s_Incoming[i].nChunkLen ) );
				break;
			}
		}

		if ( bHave )
			GhSprayNet_WriteBlob( nCRC, s_scratch, nBytes );
	}

	for ( ;; )
	{
		GhSprayStampMsg_t msg;
		bool bHave = false;

		{
			AUTO_LOCK( s_SprayLock );
			if ( s_nStampCount > 0 )
			{
				msg = s_Stamps[0];
				for ( int i = 1; i < s_nStampCount; i++ )
					s_Stamps[i - 1] = s_Stamps[i];
				s_nStampCount--;
				bHave = true;
			}
		}

		if ( !bHave ) break;
		GhSprayNet_TellClient( msg.szName, msg.nCRC, msg.vecPos );
	}
}


//=============================================================================
// The local player's spray
//=============================================================================

void GhSprayNet_SetLocal( unsigned int nCRC )
{
	s_nLocalCRC = 0;
	s_nLocalBytes = 0;
	s_nLocalTotal = 0;
	s_nLocalSent = 0;

	if ( nCRC == 0 )
		return;

	char szPath[MAX_PATH];
	GhSprayNet_BlobPath( nCRC, szPath, sizeof( szPath ) );

	// Bounded at the read, not after it. Without nMaxBytes the whole file is in
	// memory before its size is looked at, and "the file is small because we
	// wrote it" stops being true the moment anything else can put a file there.
	// One byte over the limit is enough to fail the check below.
	CUtlBuffer buf;
	if ( !g_pFullFileSystem->ReadFile( szPath, "GAME", buf, GH_SPRAY_MAX_BYTES + 1 ) )
	{
		Warning( "gh_spray: %s is missing; nobody else will see this spray\n", szPath );
		return;
	}

	const int nBytes = buf.TellPut();
	if ( nBytes < 1 || nBytes > GH_SPRAY_MAX_BYTES )
	{
		Warning( "gh_spray: %s is %d bytes; the limit is %d\n", szPath, nBytes, GH_SPRAY_MAX_BYTES );
		return;
	}

	s_LocalBlob.EnsureCapacity( nBytes );
	Q_memcpy( s_LocalBlob.Base(), buf.Base(), nBytes );
	s_nLocalBytes = nBytes;
	s_nLocalCRC = nCRC;
	s_nLocalTotal = ( nBytes + GH_SPRAY_CHUNK_BYTES - 1 ) / GH_SPRAY_CHUNK_BYTES;
	s_nLocalSent = 0;
	s_flNextSend = 0.0f;
}

void GhSprayNet_SendStamp( const Vector &vecPos )
{
	if ( !GhostOnlineEngine::isOnline() ) return;
	if ( s_nLocalCRC == 0 ) return;

	// Nobody can draw a picture they have not been sent, so a stamp before the
	// upload finishes would be discarded at the far end - and the host refuses
	// it outright, which costs us a packet and a strike against our budget.
	if ( s_nLocalSent < s_nLocalTotal ) return;

	sf::Packet pack;
	pack << "q" << GhostRecord::getGhostName() << (sf::Int32)s_nLocalCRC
		 << vecPos.x << vecPos.y << vecPos.z;
	GhostOnlineEngine::sendRaw( pack );
}

void GhSprayNet_Reset( void )
{
	AUTO_LOCK( s_SprayLock );
	Q_memset( s_Incoming, 0, sizeof( s_Incoming ) );
	s_nStampCount = 0;
}

//-----------------------------------------------------------------------------
// How client.dll tells this side which picture it settled on.
//
// Hidden from the console for the same reason as _gh_ingame: it is one half of
// an internal handshake, and the CRC is meaningless without the file client.dll
// wrote beside it.
//-----------------------------------------------------------------------------
static void GhSprayNet_CmdSpray( const CCommand &args )
{
	if ( args.ArgC() < 2 )
		return;

	// strtoul rather than atoi: a CRC fills all 32 bits and the top one is not
	// a sign here.
	const unsigned int nCRC = (unsigned int)strtoul( args[1], NULL, 16 );
	GhSprayNet_SetLocal( nCRC );
}

static ConCommand gh_spray_announce( "_gh_spray", GhSprayNet_CmdSpray,
	"Internal: client.dll names the spray it loaded.", FCVAR_HIDDEN );
