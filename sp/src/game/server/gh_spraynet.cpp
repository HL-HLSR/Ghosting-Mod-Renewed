//========= Ghosting Mod ==================================================//
//
// Purpose: Spray transport - see gh_spraynet.h for what this deliberately does
//			not do, and why.
//
//=========================================================================//

#include "cbase.h"
#include "gh_spraynet.h"
#include "GhostOnlineEngine.h"
#include "GhostEngine.h"
#include "GhostRecord.h"
#include "filesystem.h"
#include "tier0/threadtools.h"
#include "tier1/utlbuffer.h"
#include "tier1/checksum_crc.h"
#include "player.h"
#include "gh_spray_blob.h"

#include "SFML/include/SFML/Network.hpp"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Where our own blob lives, next to the texture client.dll built it from.
// Other players' blobs go to GH_SPRAY_REMOTE_DIR (gh_spray_blob.h) instead.
#define GH_SPRAY_DIR	"materials/vgui/logos"

// The check and this module have to agree on the largest blob.
COMPILE_TIME_ASSERT( GH_SPRAY_MAX_BYTES == GH_SPRAY_BLOB_LIMIT );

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
	double			flLastChunk;	// Plat_FloatTime of the last piece; picks the slot to evict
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

// Our own upload. Main thread only.
static unsigned int			s_nLocalCRC = 0;
static CUtlMemory< unsigned char > s_LocalBlob;
static int					s_nLocalBytes = 0;
static int					s_nLocalTotal = 0;
static int					s_nLocalSent = 0;
// Wall clock, not gpGlobals->curtime: curtime starts over on every level and
// save load, and the upload now carries on across both (see SetLocal).
static double				s_flNextSend = 0.0;

// The host keeps a published spray for the whole session and has none of it in
// the next one, so the upload is tied to the session rather than to the map.
static bool					s_bSessionStarted = false;	// our 'c' announce is out and answered
static bool					s_bSentThisSession = false;	// one full pass has gone out this session
static double				s_flResendAt = 0.0;			// the one loss-recovery pass (0 = none due)

// Uploading faster than this would be refused by the host anyway
// (SPRAY_UPLOAD_RATE_PER_SECOND, 40 a second by default) and boxed as a flood.
#define GH_SPRAY_SEND_INTERVAL	0.04

// Pieces go unacknowledged, and one lost datagram leaves the host's copy a
// piece short for good - every stamp is then refused for the whole session. So
// the picture goes out once more this long after the first pass; the host
// ignores pieces it already holds. That second pass stops one piece short (see
// GhSprayNet_SendNextChunk for why).
#define GH_SPRAY_RESEND_DELAY	30.0

// A half-arrived upload that has had no piece for this long is abandoned, and
// its slot may go to a new sender when the table is full.
#define GH_SPRAY_SLOT_STALE		10.0


//-----------------------------------------------------------------------------
// The file name for OUR OWN blob, the one client.dll writes and SetLocal reads.
// Built from the CRC as eight hex digits and never from anything that came off
// the wire, so there is no path in it to traverse.
//-----------------------------------------------------------------------------
static void GhSprayNet_BlobPath( unsigned int nCRC, char *pszOut, int nOutLen )
{
	Q_snprintf( pszOut, nOutLen, "%s/gh_%08x.ghs", GH_SPRAY_DIR, nCRC );
}

//-----------------------------------------------------------------------------
// The file name for SOMEBODY ELSE'S blob: the pixel CRC they claim, plus the
// CRC of the blob bytes, which this side computes itself.
//
// Remote blobs used to share gh_<crc>.ghs with our own, under a CRC the sender
// merely claimed, and the first file written for a CRC won forever: anyone who
// had seen a spray's CRC in a stamp could publish junk under it and block that
// spray on every machine that had not stored it yet, in every later session.
// With the bytes in the name a stranger's upload can only ever land in a file
// of its own. GhSpray_LoadRemote (client.dll) reads the same name, checks the
// blob CRC again and deletes a file that fails.
//
// In remote/, apart from our own files: client.dll deletes everything there
// that GhSprayBlob_IsRemoteFileName accepts once at startup, so a stranger's
// picture does not stay on this disk past the run it arrived in.
//-----------------------------------------------------------------------------
static void GhSprayNet_RemoteBlobPath( unsigned int nCRC, unsigned int nBlobCRC, char *pszOut, int nOutLen )
{
	Q_snprintf( pszOut, nOutLen, "%s/gh_%08x_%08x.ghs", GH_SPRAY_REMOTE_DIR, nCRC, nBlobCRC );
}

//-----------------------------------------------------------------------------
// Remote blob files this process has stored or found identical on disk.
//
// A CRC32 is cheap to forge, so two different uploads can still be made to
// share a name. The first one this process stores under a name keeps it until
// restart - the client caches the texture it builds from that file for just as
// long - and a later upload with different bytes for the same name is refused
// rather than written over it. A name not claimed yet is rewritten when the
// file on disk differs, which repairs one truncated by a crash or left behind
// by an earlier session. Main thread only.
//-----------------------------------------------------------------------------
struct GhSprayBlobId_t
{
	unsigned int	nCRC;
	unsigned int	nBlobCRC;
};

#define GH_SPRAY_MAX_CLAIMED	1024
static CUtlVector< GhSprayBlobId_t >	s_Claimed;

static bool GhSprayNet_IsClaimed( unsigned int nCRC, unsigned int nBlobCRC )
{
	for ( int i = 0; i < s_Claimed.Count(); i++ )
	{
		if ( s_Claimed[i].nCRC == nCRC && s_Claimed[i].nBlobCRC == nBlobCRC )
			return true;
	}
	return false;
}

//-----------------------------------------------------------------------------
// Which blob each player in this session published, by the name the host
// relayed it under. A stamp names a sender and a pixel CRC; this is what turns
// that into the one file it may be drawn from, so a stamp is never drawn from
// somebody else's upload. Main thread only; emptied with the session.
//-----------------------------------------------------------------------------
struct GhSprayPublished_t
{
	char			szName[GH_SPRAY_NAME_LEN];
	unsigned int	nCRC;
	unsigned int	nBlobCRC;
	unsigned int	nSerial;	// when it was set; the oldest goes when the table is full
	bool			bUsed;
};

// Twice the remote slots: the host relays sprays of everybody connected, and a
// lobby is bounded by the host's own slot limit of 32.
#define GH_SPRAY_MAX_PUBLISHED	( GH_SPRAY_MAX_REMOTE * 2 )
static GhSprayPublished_t	s_Published[GH_SPRAY_MAX_PUBLISHED];
static unsigned int			s_nPublishedSerial = 0;

static const GhSprayPublished_t *GhSprayNet_FindPublished( const char *pszName )
{
	for ( int i = 0; i < GH_SPRAY_MAX_PUBLISHED; i++ )
	{
		if ( s_Published[i].bUsed && !Q_stricmp( s_Published[i].szName, pszName ) )
			return &s_Published[i];
	}
	return NULL;
}

static void GhSprayNet_Unpublish( const char *pszName )
{
	for ( int i = 0; i < GH_SPRAY_MAX_PUBLISHED; i++ )
	{
		if ( s_Published[i].bUsed && !Q_stricmp( s_Published[i].szName, pszName ) )
			Q_memset( &s_Published[i], 0, sizeof( s_Published[i] ) );
	}
}

static void GhSprayNet_Publish( const char *pszName, unsigned int nCRC, unsigned int nBlobCRC )
{
	GhSprayPublished_t *pEntry = NULL;
	for ( int i = 0; i < GH_SPRAY_MAX_PUBLISHED && !pEntry; i++ )
	{
		if ( s_Published[i].bUsed && !Q_stricmp( s_Published[i].szName, pszName ) )
			pEntry = &s_Published[i];
	}
	for ( int i = 0; i < GH_SPRAY_MAX_PUBLISHED && !pEntry; i++ )
	{
		if ( !s_Published[i].bUsed )
			pEntry = &s_Published[i];
	}
	if ( !pEntry )
	{
		pEntry = &s_Published[0];
		for ( int i = 1; i < GH_SPRAY_MAX_PUBLISHED; i++ )
		{
			if ( s_Published[i].nSerial < pEntry->nSerial )
				pEntry = &s_Published[i];
		}
	}

	Q_memset( pEntry, 0, sizeof( *pEntry ) );
	Q_strncpy( pEntry->szName, pszName, sizeof( pEntry->szName ) );
	pEntry->nCRC = nCRC;
	pEntry->nBlobCRC = nBlobCRC;
	pEntry->nSerial = ++s_nPublishedSerial;
	pEntry->bUsed = true;
}

//-----------------------------------------------------------------------------
// Senders whose blob GhSprayBlob_Check refused this session, so the console
// gets one dev line per sender rather than one per upload a hostile host can
// repeat. Main thread only; emptied with the session. Once full it stops
// saying anything - the refusals themselves go on regardless.
//-----------------------------------------------------------------------------
static char		s_szRefusedSaid[GH_SPRAY_MAX_PUBLISHED][GH_SPRAY_NAME_LEN];
static int		s_nRefusedSaid = 0;

static void GhSprayNet_SayRefused( const char *pszName, GhSprayBlobResult eResult )
{
	for ( int i = 0; i < s_nRefusedSaid; i++ )
	{
		if ( !Q_stricmp( s_szRefusedSaid[i], pszName ) )
			return;
	}
	if ( s_nRefusedSaid >= GH_SPRAY_MAX_PUBLISHED )
		return;
	Q_strncpy( s_szRefusedSaid[s_nRefusedSaid++], pszName, GH_SPRAY_NAME_LEN );
	DevMsg( "gh_spray: refused the spray %s sent, before writing it: %s (%d)\n",
			pszName, GhSprayBlob_ResultName( eResult ), (int)eResult );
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

	int iFree = -1;
	for ( int i = 0; i < GH_SPRAY_MAX_REMOTE; i++ )
	{
		if ( !s_Incoming[i].bUsed )
		{
			iFree = i;
			break;
		}
	}

	// Table full. Slots used to be held by a name for the whole connection, so
	// after sixteen different senders in one session every later spray was
	// dropped. Finished blobs now hand their slot back (Think) and so do players
	// who leave (Forget); what is left to reclaim is an upload that stopped
	// arriving. Take the stalest of those - never one still receiving, which
	// would let two senders evict each other forever, and never a finished blob
	// the main thread has not copied out yet.
	if ( iFree < 0 )
	{
		const double flNow = Plat_FloatTime();
		for ( int i = 0; i < GH_SPRAY_MAX_REMOTE; i++ )
		{
			if ( s_Incoming[i].bComplete )
				continue;
			if ( flNow - s_Incoming[i].flLastChunk < GH_SPRAY_SLOT_STALE )
				continue;
			if ( iFree < 0 || s_Incoming[i].flLastChunk < s_Incoming[iFree].flLastChunk )
				iFree = i;
		}
		if ( iFree < 0 )
			return NULL;
	}

	Q_memset( &s_Incoming[iFree], 0, sizeof( s_Incoming[iFree] ) );
	s_Incoming[iFree].bUsed = true;
	Q_strncpy( s_Incoming[iFree].szName, pszName, sizeof( s_Incoming[iFree].szName ) );
	return &s_Incoming[iFree];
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
	pSlot->flLastChunk = Plat_FloatTime();	// still arriving: not a candidate for eviction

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
// Tells client.dll a spray landed. The message carries identifiers and a
// position and nothing else - client.dll finds the blob on disk by those same
// identifiers, and decides for itself whether it is a picture.
//-----------------------------------------------------------------------------
static void GhSprayNet_TellClient( const char *pszName, unsigned int nCRC, const Vector &vecPos )
{
	// Only a picture this session actually delivered from this sender, and only
	// the one their stamp names. A stamp for anything else (a picture still on
	// its way, or one refused by GhSprayBlob_Check or GhSprayNet_StoreRemoteBlob)
	// is not drawn: no file is named for it, and guessing one is what let a
	// stranger's upload be drawn as somebody else's spray.
	const GhSprayPublished_t *pPub = GhSprayNet_FindPublished( pszName );
	if ( !pPub || pPub->nCRC != nCRC )
		return;

	// The stamp carries no map and the host relays it to the whole lobby, so a
	// sender on another map would put a decal at those coordinates on ours.
	// lastMap is fed by their position lines (processEvents ran earlier this
	// frame); no line yet means we cannot place them, so nothing is drawn.
	GhostOnlineRun *pRun = GhostOnlineEngine::getEngine()->getRun( pszName );
	if ( !pRun || !pRun->lastMap[0] || Q_strcmp( pRun->lastMap, STRING( gpGlobals->mapname ) ) != 0 )
		return;

	CBasePlayer *pPlayer = UTIL_GetLocalPlayer();
	// Not during the load/signon window: a reliable message there is dropped or a
	// Host_Error, and the level change wipes decals anyway.
	if ( !pPlayer || !GhostEngine::IsClientInGame() ) return;

	CSingleUserRecipientFilter user( pPlayer );
	user.MakeReliable();
	UserMessageBegin( user, "GhSprayStamp" );
	{
		WRITE_STRING( pszName );
		WRITE_LONG( (int)nCRC );
		WRITE_FLOAT( vecPos.x );
		WRITE_FLOAT( vecPos.y );
		WRITE_FLOAT( vecPos.z );
		// Appended last (GhSprayStamp is registered variable-size): a message
		// without it - an older server.dll, an older demo - reads 0 there, and
		// client.dll refuses 0 rather than fall back to a name it cannot trust.
		WRITE_LONG( (int)pPub->nBlobCRC );
	}
	MessageEnd();
}

//-----------------------------------------------------------------------------
// Stores somebody else's finished blob under its content name. The name is
// ours and the bytes are not; the caller has already run GhSprayBlob_Check on
// them, so only a blob that is one of our own sprays gets this far.
//
// Returns true when the file on disk now holds exactly these bytes - the only
// case in which a stamp may point client.dll at it.
//-----------------------------------------------------------------------------
static bool GhSprayNet_StoreRemoteBlob( unsigned int nCRC, unsigned int nBlobCRC, const unsigned char *pData, int nBytes )
{
	char szPath[MAX_PATH];
	GhSprayNet_RemoteBlobPath( nCRC, nBlobCRC, szPath, sizeof( szPath ) );

	const bool bClaimed = GhSprayNet_IsClaimed( nCRC, nBlobCRC );
	if ( !bClaimed && s_Claimed.Count() >= GH_SPRAY_MAX_CLAIMED )
	{
		static bool s_bFullSaid = false;
		if ( !s_bFullSaid )
		{
			s_bFullSaid = true;
			Warning( "gh_spray: %d different remote sprays seen this run; ignoring new ones until restart.\n", GH_SPRAY_MAX_CLAIMED );
		}
		return false;
	}

	// Already here with these very bytes: nothing to write. This is what makes a
	// player who rejoins repeatedly cost one read rather than one write each time.
	// Bounded at the read, like every other file in this pipeline.
	{
		CUtlBuffer old;
		if ( g_pFullFileSystem->ReadFile( szPath, "GAME", old, GH_SPRAY_MAX_BYTES + 1 ) )
		{
			if ( old.TellPut() == nBytes && !Q_memcmp( old.Base(), pData, nBytes ) )
			{
				if ( !bClaimed )
				{
					GhSprayBlobId_t id = { nCRC, nBlobCRC };
					s_Claimed.AddToTail( id );
				}
				return true;
			}

			// Different bytes under a name this run already handed to client.dll:
			// a forged CRC, not a repair. Refused - the texture built from the
			// first file stays cached under this name until restart anyway.
			if ( bClaimed )
			{
				DevMsg( "gh_spray: refused a second, different blob for %s\n", szPath );
				return false;
			}
			// Unclaimed and different: stale, truncated or planted. Rewritten below.
		}
	}

	// A budget on genuinely new pictures, per run.
	//
	// Everything else here is bounded by size, and none of it bounds how OFTEN.
	// A hostile host can publish a different picture as fast as the drip allows
	// and every one of them is a new file, because the name is the content. At
	// 160 KB a piece that is slow vandalism of somebody's disk rather than an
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
		return false;
	}
	s_nWritten++;

	g_pFullFileSystem->CreateDirHierarchy( GH_SPRAY_REMOTE_DIR, "DEFAULT_WRITE_PATH" );

	CUtlBuffer buf( 0, nBytes, 0 );
	buf.Put( pData, nBytes );
	if ( !g_pFullFileSystem->WriteFile( szPath, "DEFAULT_WRITE_PATH", buf ) )
	{
		Warning( "gh_spray: could not write %s\n", szPath );
		return false;
	}

	// Claimed only once the bytes are really there. A name whose file client.dll
	// deleted after a failed check is not claimed by anything it could have
	// cached, so writing it again (just above) is safe.
	if ( !bClaimed )
	{
		GhSprayBlobId_t id = { nCRC, nBlobCRC };
		s_Claimed.AddToTail( id );
	}
	return true;
}

//-----------------------------------------------------------------------------
// Pushes out the next piece of our own spray.
//-----------------------------------------------------------------------------
static void GhSprayNet_SendNextChunk( void )
{
	// Never ahead of the 'c' announce. GhSprayNet_Think runs before the
	// announce in GameFrame, so piece 0 of a first connect used to reach a host
	// that did not know us yet and was dropped - and with nothing ever re-sent,
	// the spray was never published.
	if ( !s_bSessionStarted ) return;
	if ( s_nLocalTotal <= 0 ) return;

	const double flNow = Plat_FloatTime();
	if ( s_nLocalSent >= s_nLocalTotal )
	{
		// Done, unless the single recovery pass is due (GH_SPRAY_RESEND_DELAY).
		if ( s_flResendAt <= 0.0 || flNow < s_flResendAt ) return;
		s_flResendAt = 0.0;
		s_nLocalSent = 0;
	}

	if ( flNow < s_flNextSend ) return;
	s_flNextSend = flNow + GH_SPRAY_SEND_INTERVAL;

	const int nOffset = s_nLocalSent * GH_SPRAY_CHUNK_BYTES;
	int nLen = s_nLocalBytes - nOffset;
	if ( nLen > GH_SPRAY_CHUNK_BYTES ) nLen = GH_SPRAY_CHUNK_BYTES;
	if ( nLen <= 0 )
	{
		s_nLocalSent = s_nLocalTotal;
	}
	else
	{
		sf::Packet pack;
		// Not while the host's version is unknown (Ruling 16): the piece stays
		// due and is tried again at the next interval.
		if ( !GhostOnlineEngine::beginPacket( pack, "p" ) )
			return;
		pack << GhostOnlineEngine::sessionName()
			 << (sf::Int32)s_nLocalCRC << (sf::Int32)s_nLocalBytes
			 << (sf::Int32)s_nLocalTotal << (sf::Int32)s_nLocalSent
			 << (sf::Int32)nLen;
		pack.append( s_LocalBlob.Base() + nOffset, nLen );

		GhostOnlineEngine::sendRaw( pack );
		s_nLocalSent++;

		// The recovery pass leaves out the last piece. A host that completed the
		// first pass has published it and forgotten the upload, so a whole second
		// copy is a brand new upload there: it publishes the spray again and sends
		// it to everyone in the lobby a second time. One piece short it never
		// completes, while a first pass that did lose pieces still holds the last
		// one (unless that was the lost piece) and is completed by the rest. A
		// one-piece spray is too small for the repeat to matter.
		if ( s_bSentThisSession && s_nLocalTotal > 1 && s_nLocalSent == s_nLocalTotal - 1 )
			s_nLocalSent = s_nLocalTotal;
	}

	if ( s_nLocalSent >= s_nLocalTotal && !s_bSentThisSession )
	{
		s_bSentThisSession = true;
		s_flResendAt = flNow + GH_SPRAY_RESEND_DELAY;
		DevMsg( "gh_spray: uploaded %d bytes in %d pieces\n", s_nLocalBytes, s_nLocalTotal );
	}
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
	// sixteen checks and file writes; at one a frame the cost (a bounded inflate
	// and a CRC, about 1-2 ms for the largest picture, then at most one write)
	// is bounded by the frame rate and a genuine lobby still fills in well
	// under a second.
	{
		unsigned int nCRC = 0;
		int nBytes = 0;
		char szName[GH_SPRAY_NAME_LEN];
		szName[0] = 0;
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
				Q_strncpy( szName, s_Incoming[i].szName, sizeof( szName ) );
				if ( nBytes > 0 && nBytes <= GH_SPRAY_MAX_BYTES && szName[0] )
				{
					Q_memcpy( s_scratch, s_Incoming[i].pData, nBytes );
					bHave = true;
				}
				// Consumed either way: a blob that failed its own size check is
				// not going to pass it next time. The slot goes back to the pool
				// with it - a sender who publishes again simply gets a fresh one.
				Q_memset( &s_Incoming[i], 0, sizeof( s_Incoming[i] ) );	// bUsed = false
				break;
			}
		}

		if ( bHave )
		{
			// Checked before anything touches the disk: a blob that is not one
			// of our own sprays, showing the picture its pixel CRC names, is
			// never written. The inflate lands in a buffer of our own, sized for
			// the largest legal VTF; nothing is done with it but compare and hash.
			static unsigned char s_vtf[GH_SPRAY_BLOB_SCRATCH];
			const GhSprayBlobResult eCheck = GhSprayBlob_Check( s_scratch, nBytes, nCRC, s_vtf, sizeof( s_vtf ) );
			if ( eCheck != GH_BLOB_OK )
			{
				GhSprayNet_Unpublish( szName );	// their stamps must not reach an older picture
				GhSprayNet_SayRefused( szName, eCheck );
			}
			else
			{
				// The blob's own CRC, computed here from the bytes that will be on
				// disk - never taken from the wire. See GhSprayNet_RemoteBlobPath.
				const unsigned int nBlobCRC = (unsigned int)CRC32_ProcessSingleBuffer( s_scratch, nBytes );
				if ( GhSprayNet_StoreRemoteBlob( nCRC, nBlobCRC, s_scratch, nBytes ) )
					GhSprayNet_Publish( szName, nCRC, nBlobCRC );
				else
					GhSprayNet_Unpublish( szName );	// their stamps must not reach an older picture
			}
		}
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
	// client.dll names its spray on every LevelInitPostEntity, i.e. on every
	// map change and every save load. The host keeps what we published for the
	// whole session, so the same picture again is no reason to start over: a
	// full re-upload made the host publish it to the whole lobby again, and a
	// runner loading saves every few seconds never finished one at all.
	if ( nCRC != 0 && nCRC == s_nLocalCRC && s_nLocalTotal > 0 )
		return;

	s_nLocalCRC = 0;
	s_nLocalBytes = 0;
	s_nLocalTotal = 0;
	s_nLocalSent = 0;
	// A different picture has not been sent in this session yet.
	s_bSentThisSession = false;
	s_flResendAt = 0.0;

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
	s_flNextSend = 0.0;
}

void GhSprayNet_OnSessionStart( void )
{
	// A new session's host has none of our picture, whatever the last one had:
	// send it from the first piece. The picture itself (s_LocalBlob) stays.
	s_bSessionStarted = true;
	s_bSentThisSession = false;
	s_nLocalSent = 0;
	s_flNextSend = 0.0;
	s_flResendAt = 0.0;
}

void GhSprayNet_SendStamp( const Vector &vecPos )
{
	if ( !GhostOnlineEngine::isOnline() ) return;
	if ( s_nLocalCRC == 0 ) return;

	// Nobody can draw a picture they have not been sent, so a stamp before the
	// upload finishes would be discarded at the far end - and the host refuses
	// it outright, which costs us a packet and a strike against our budget.
	// Finished means finished in THIS session: after a reconnect the new host
	// has nothing until the upload has gone out again. The recovery pass does
	// not hold stamps back - the first pass usually got through.
	if ( !s_bSessionStarted || !s_bSentThisSession ) return;

	sf::Packet pack;
	if ( !GhostOnlineEngine::beginPacket( pack, "q" ) )
		return;	// the host's version is not known yet (Ruling 16)
	pack << GhostOnlineEngine::sessionName() << (sf::Int32)s_nLocalCRC
		 << vecPos.x << vecPos.y << vecPos.z;
	GhostOnlineEngine::sendRaw( pack );
}

void GhSprayNet_Reset( void )
{
	{
		AUTO_LOCK( s_SprayLock );
		Q_memset( s_Incoming, 0, sizeof( s_Incoming ) );
		s_nStampCount = 0;
	}

	// Who published what belongs to the lobby being left; the next host relays
	// everybody's picture again. s_Claimed stays: it is about files and cached
	// textures, which outlive the session.
	Q_memset( s_Published, 0, sizeof( s_Published ) );

	// A sender refused in the last session gets their one dev line again.
	s_nRefusedSaid = 0;

	// Main-thread upload state: the next session starts its upload again
	// (GhSprayNet_OnSessionStart). Left as it was, a reconnect without a level
	// load sent nothing, yet stamped a picture the new lobby never received.
	s_bSessionStarted = false;
	s_bSentThisSession = false;
	s_nLocalSent = 0;
	s_flNextSend = 0.0;
	s_flResendAt = 0.0;
}

void GhSprayNet_Forget( const char *pszName )
{
	if ( !pszName || !pszName[0] ) return;

	// Main-thread table, so outside the lock. Whoever joins next under this name
	// is relayed their own picture.
	GhSprayNet_Unpublish( pszName );

	AUTO_LOCK( s_SprayLock );
	for ( int i = 0; i < GH_SPRAY_MAX_REMOTE; i++ )
	{
		// A finished blob is left for Think to write out; it frees the slot.
		if ( s_Incoming[i].bUsed && !s_Incoming[i].bComplete && !Q_stricmp( s_Incoming[i].szName, pszName ) )
			Q_memset( &s_Incoming[i], 0, sizeof( s_Incoming[i] ) );
	}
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
