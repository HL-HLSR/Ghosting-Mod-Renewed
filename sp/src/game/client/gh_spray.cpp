//========= Ghosting Mod ==================================================//
//
// Purpose: Player sprays - see gh_spray.h for the shape and the reasoning.
//
//=========================================================================//

#include "cbase.h"
#include "gh_spray.h"
#include "gh_image.h"
#include "gh_spray_blob.h"

#include "filesystem.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/itexture.h"
#include "vtf/vtf.h"
#include "iefx.h"
#include "tier1/utlbuffer.h"
#include "tier1/utlvector.h"
#include "tier1/checksum_crc.h"
#include "KeyValues.h"
#include "usermessages.h"

//-----------------------------------------------------------------------------
// zlib, compiled from source (sp/src/thirdparty/zlib-1.3.2, the "zlib" folder of
// client_base.vpc) with Z_PREFIX, so the calls below link to z_compress2 and
// z_uncompress.
//
// uncompress() is the whole reason the untrusted side of this module is small.
// It takes the destination size as an in/out parameter and will not write past
// it, so a blob claiming to expand to a gigabyte gets a buffer error rather
// than a heap.
//-----------------------------------------------------------------------------
#include "zlib.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// Where sprays live. HL2 already ships materials/vgui/logos/spray.vtf, so this
// is the folder the engine and every Source player already associate with the
// thing - no new convention invented.
//-----------------------------------------------------------------------------
#define GH_SPRAY_DIR			"materials/vgui/logos"
#define GH_SPRAY_MATERIAL_DIR	"vgui/logos"

// Other players' sprays live in GH_SPRAY_REMOTE_DIR (gh_spray_blob.h), a
// folder of their own that is emptied at startup. The check server.dll runs
// before writing one and the limit here have to agree.
COMPILE_TIME_ASSERT( GH_SPRAY_MAX_BLOB_BYTES == GH_SPRAY_BLOB_LIMIT );
COMPILE_TIME_ASSERT( GH_SPRAY_BLOB_HEADER == GH_SPRAY_BLOB_PREFIX );

static void GhSpray_ScaleChanged( IConVar *pVar, const char *pszOld, float flOldValue );
static void GhSpray_DrawChanged( IConVar *pVar, const char *pszOld, float flOldValue );

//-----------------------------------------------------------------------------
// Remembers the picture across restarts. Only the path is archived - the VTF
// on disk is rebuilt from it on demand, so a spray survives a config wipe as
// long as the original picture is still where the player left it.
//-----------------------------------------------------------------------------
static ConVar gh_spray_file( "gh_spray_file", "", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Path to the picture used as your spray. Set it with gh_spray_set." );

static ConVar gh_sprays( "gh_sprays", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw player sprays. 0 takes the ones already on the map back down as well as stopping new ones.",
	GhSpray_DrawChanged );

static ConVar gh_spray_scale( "gh_spray_scale", "0.25", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"World size of a spray. Decal size is texture size multiplied by this, so 256 pixels at 0.25 is 64 units.",
	true, 0.05f, true, 2.0f, GhSpray_ScaleChanged );

static ConVar gh_spray_max( "gh_spray_max", "10", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"How many of your sprays can be on a map at once before the oldest is replaced.",
	true, 1.0f, true, (float)GH_SPRAY_MAX_PER_MAP, NULL );


//-----------------------------------------------------------------------------
// One loaded picture, with the material system objects built over it.
//
// These are created once and held for the life of the DLL rather than being
// released when the player picks something else, and that is not laziness.
// effects->PlayerDecalShoot hands the engine a bare IMaterial* which the decal
// keeps for as long as it is on the wall, without taking a reference of its
// own. Dropping ours while a decal is still standing on it is what produces
// the "Material ... has bad reference count 0 when being bound" flood.
//
// The set is small - one entry per distinct picture the player picks in a
// session, plus other players' pictures, which are capped (see
// GH_SPRAY_MAX_REMOTE_ASSETS) because those CRCs are not ours to choose - and it
// is keyed by CRC, so the same picture twice reuses the entry instead of
// building a second one.
//
// A remote picture is keyed by its blob's CRC as well. The pixel CRC is the
// sender's claim and CRC32 is easy to forge, so a stranger's picture can be
// made to carry somebody else's CRC; keyed by the pair, it gets an entry (and a
// texture name) of its own instead of the one that CRC already has.
//-----------------------------------------------------------------------------
struct GhSprayAsset_t
{
	unsigned int	nCRC;
	unsigned int	nBlobCRC;	// 0 for our own picture and the blank; the blob's CRC for a remote one
	IMaterial		*pMaterial;
	ITexture		*pTexture;
	int				nSize;
};

static CUtlVector< GhSprayAsset_t * > s_Assets;

// The local player's spray. Points into s_Assets and owns nothing.
static const GhSprayAsset_t *s_pLocal = NULL;
static char			s_szLocalSource[MAX_PATH] = { 0 };
static CUtlMemory< unsigned char > s_LocalVTF;
static int			s_nLocalVTFBytes = 0;
// Whether s_pLocal's wire blob was written, i.e. whether it may be announced.
// A picture too big for the lobby is still our spray locally, but every
// re-announce has to keep saying 0 for it, as SetFromFile did.
static bool			s_bLocalPublished = false;

// Where each player is in their decal-key cycle. Reset per map, because the
// engine throws every decal away on a level change anyway - carrying the
// counter across would only make the first few sprays of a new map replace
// each other for no reason.
static int			s_nDecalSlot[MAX_PLAYERS + 1] = { 0 };

// Every spray currently on the map, by the key it was stamped under. See
// GhSpray_RememberStamp in the header for why removing one needs its position.
struct GhSprayStamp_t
{
	void		*pKey;
	int			nEntity;
	Vector		vecPos;
	IMaterial	*pMaterial;		// what to put back when sprays are turned on again
};

static CUtlVector< GhSprayStamp_t > s_Stamps;

// Bumped per material so two never share a name. The material system keys its
// cache on the name, and a name collision would hand back somebody else's
// texture.
static int			s_nMaterialGeneration = 0;


//-----------------------------------------------------------------------------
// RGBA8888 -> BGRA8888, which is the byte order the VTF carries.
//
// Done by hand rather than through ImageLoader::ConvertImageFormat for the
// link reason spelled out in gh_image.h: that function's object file drags in
// ImageLoader::ConvertToDXT and the ATI_Compress codecs, which do not exist in
// this tree.
//-----------------------------------------------------------------------------
static void GhSpray_SwizzleToBGRA( const unsigned char *pSrc, unsigned char *pDst, int nPixels )
{
	for ( int i = 0; i < nPixels; i++ )
	{
		pDst[0] = pSrc[2];
		pDst[1] = pSrc[1];
		pDst[2] = pSrc[0];
		pDst[3] = pSrc[3];
		pSrc += 4;
		pDst += 4;
	}
}

//-----------------------------------------------------------------------------
// Serialises RGBA pixels into a single frame, no-mip, BGRA8888 VTF.
//
// No mipmaps on purpose. A decal is drawn at one size, mips would half again
// the file for nothing, and generating them is the one part of the VTF path
// that would want the format conversion code we are avoiding.
//-----------------------------------------------------------------------------
static bool GhSpray_BuildVTF( const unsigned char *pRGBA, int nWide, int nTall, CUtlBuffer &outBuf )
{
	IVTFTexture *pVTF = CreateVTFTexture();
	if ( !pVTF )
		return false;

	const int nFlags = TEXTUREFLAGS_NOMIP | TEXTUREFLAGS_NOLOD |
					   TEXTUREFLAGS_EIGHTBITALPHA |
					   TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT;

	if ( !pVTF->Init( nWide, nTall, 1, IMAGE_FORMAT_BGRA8888, nFlags, 1, 1 ) )
	{
		DestroyVTFTexture( pVTF );
		return false;
	}

	// Reflectivity is a header field the renderer reads for radiosity on world
	// materials. A decal never bounces light, but leaving it uninitialised
	// makes tools report the texture as broken.
	pVTF->SetReflectivity( Vector( 0.5f, 0.5f, 0.5f ) );
	pVTF->SetBumpScale( 1.0f );

	unsigned char *pDest = pVTF->ImageData( 0, 0, 0 );
	if ( !pDest )
	{
		DestroyVTFTexture( pVTF );
		return false;
	}

	GhSpray_SwizzleToBGRA( pRGBA, pDest, nWide * nTall );

	const bool bOk = pVTF->Serialize( outBuf );
	DestroyVTFTexture( pVTF );

	return bOk;
}

//-----------------------------------------------------------------------------
// Finds the asset for a CRC, or builds it. Returns NULL on failure, in which
// case nothing has been added and the caller's previous spray is untouched.
//-----------------------------------------------------------------------------
static const GhSprayAsset_t *GhSpray_FindOrCreateAsset( unsigned int nCRC, unsigned int nBlobCRC,
														const char *pszTextureName,
														int nSize, char *pszErr, int nErrLen )
{
	for ( int i = 0; i < s_Assets.Count(); i++ )
	{
		if ( s_Assets[i]->nCRC == nCRC && s_Assets[i]->nBlobCRC == nBlobCRC )
			return s_Assets[i];
	}

	ITexture *pTexture = materials->FindTexture( pszTextureName, TEXTURE_GROUP_DECAL );
	if ( !pTexture || IsErrorTexture( pTexture ) )
	{
		if ( pszErr && nErrLen > 0 )
			Q_strncpy( pszErr, "the material system would not load the spray texture", nErrLen );
		return NULL;
	}

	char szMatName[128];
	Q_snprintf( szMatName, sizeof( szMatName ), "gh_spray_mat_%d", ++s_nMaterialGeneration );

	// LightmappedGeneric with $decal is what the spray HL2 ships uses, so it is
	// the shader proven to work on world brushes with this exact set of keys.
	// $vertexcolor/$vertexalpha are what let PlayerDecalShoot's colour argument
	// reach the pixels.
	KeyValues *pVMT = new KeyValues( "LightmappedGeneric" );
	pVMT->SetString( "$basetexture", pszTextureName );
	pVMT->SetInt( "$translucent", 1 );
	pVMT->SetInt( "$decal", 1 );
	pVMT->SetFloat( "$decalscale", gh_spray_scale.GetFloat() );
	pVMT->SetInt( "$vertexcolor", 1 );
	pVMT->SetInt( "$vertexalpha", 1 );

	// CreateMaterial takes ownership of the KeyValues and hands back a
	// material with a reference count of zero - the caller is expected to take
	// the first reference itself. Missing this is what makes the material
	// system complain the moment the decal is bound.
	IMaterial *pMaterial = materials->CreateMaterial( szMatName, pVMT );
	if ( !pMaterial || IsErrorMaterial( pMaterial ) )
	{
		if ( pszErr && nErrLen > 0 )
			Q_strncpy( pszErr, "could not build the spray material", nErrLen );
		return NULL;
	}

	pMaterial->IncrementReferenceCount();
	pTexture->IncrementReferenceCount();

	// Bind the texture object itself rather than trusting name resolution -
	// the same belt-and-braces step the stock spray code takes at
	// c_te_playerdecal.cpp before shooting the decal.
	bool bFound = false;
	IMaterialVar *pVar = pMaterial->FindVar( "$basetexture", &bFound );
	if ( bFound && pVar )
	{
		pVar->SetTextureValue( pTexture );
		pMaterial->RefreshPreservingMaterialVars();
	}

	// Heap-allocated, and the vector holds pointers rather than values.
	//
	// It used to hold values and hand out &s_Assets[i]. CUtlVector moves its
	// contents when it grows, so every one of those pointers went stale the
	// next time a picture was loaded - and two were kept: s_pLocal, and the
	// pAsset on every remote player's slot. Loading one more spray turned all
	// of them into reads of freed memory, on a path that then binds a material
	// and shoots a decal with it.
	GhSprayAsset_t *pAsset = new GhSprayAsset_t;
	pAsset->nCRC = nCRC;
	pAsset->nBlobCRC = nBlobCRC;
	pAsset->pMaterial = pMaterial;
	pAsset->pTexture = pTexture;
	pAsset->nSize = nSize;

	s_Assets.AddToTail( pAsset );
	return pAsset;
}


//-----------------------------------------------------------------------------
// An 8x8 of nothing, used to stamp sprays out of existence.
//
// The texture is empty rather than the colour being set to zero alpha: alpha
// through the colour argument depends on $vertexalpha reaching the shader,
// while a transparent texture is transparent whatever the shader decides to
// do. It costs 320 bytes on disk and is built once.
//-----------------------------------------------------------------------------
static IMaterial *GhSpray_GetBlankMaterial( void )
{
	static const int nBlank = 8;

	CUtlMemory< unsigned char > pixels;
	pixels.EnsureCapacity( nBlank * nBlank * 4 );
	Q_memset( pixels.Base(), 0, nBlank * nBlank * 4 );

	const unsigned int nCRC = (unsigned int)CRC32_ProcessSingleBuffer( pixels.Base(), nBlank * nBlank * 4 );

	// Same CRC every time, so after the first call this is a lookup. Only a
	// local entry: a remote picture of eight transparent pixels shares the CRC.
	for ( int i = 0; i < s_Assets.Count(); i++ )
	{
		if ( s_Assets[i]->nCRC == nCRC && s_Assets[i]->nBlobCRC == 0 )
			return s_Assets[i]->pMaterial;
	}

	char szTextureName[128];
	char szVTFPath[MAX_PATH];
	Q_snprintf( szTextureName, sizeof( szTextureName ), "%s/gh_%08x", GH_SPRAY_MATERIAL_DIR, nCRC );
	Q_snprintf( szVTFPath, sizeof( szVTFPath ), "%s/gh_%08x.vtf", GH_SPRAY_DIR, nCRC );

	CUtlBuffer vtf;
	if ( !GhSpray_BuildVTF( pixels.Base(), nBlank, nBlank, vtf ) )
		return NULL;

	g_pFullFileSystem->CreateDirHierarchy( GH_SPRAY_DIR, "DEFAULT_WRITE_PATH" );
	if ( !g_pFullFileSystem->WriteFile( szVTFPath, "DEFAULT_WRITE_PATH", vtf ) )
		return NULL;

	const GhSprayAsset_t *pAsset = GhSpray_FindOrCreateAsset( nCRC, 0, szTextureName, nBlank, NULL, 0 );
	return pAsset ? pAsset->pMaterial : NULL;
}

void GhSpray_RememberStamp( void *pKey, int nEntity, const Vector &vecPos, IMaterial *pMaterial )
{
	// One record per key, because one decal per key is all the engine keeps.
	for ( int i = 0; i < s_Stamps.Count(); i++ )
	{
		if ( s_Stamps[i].pKey == pKey )
		{
			s_Stamps[i].nEntity = nEntity;
			s_Stamps[i].vecPos = vecPos;
			s_Stamps[i].pMaterial = pMaterial;
			return;
		}
	}

	GhSprayStamp_t stamp;
	stamp.pKey = pKey;
	stamp.nEntity = nEntity;
	stamp.vecPos = vecPos;
	stamp.pMaterial = pMaterial;
	s_Stamps.AddToTail( stamp );
}

//-----------------------------------------------------------------------------
// Re-stamps every recorded spray, either with its own material or with the
// blank. This is the only way to take a decal back off a wall from here, and
// it is what makes gh_sprays 0 mean what its help text says.
//
// Returns how many were touched.
//-----------------------------------------------------------------------------
static int GhSpray_RestampAll( bool bVisible )
{
	if ( s_Stamps.Count() == 0 )
		return 0;

	IMaterial *pBlank = bVisible ? NULL : GhSpray_GetBlankMaterial();
	if ( !bVisible && !pBlank )
		return -1;

	// Alpha zero as well as an empty texture - belt and braces, since one of
	// the two is bound to survive whatever the decal shader does.
	color32 rgbaShow = { 255, 255, 255, 255 };
	color32 rgbaHide = { 255, 255, 255, 0 };

	int nDone = 0;
	for ( int i = 0; i < s_Stamps.Count(); i++ )
	{
		C_BaseEntity *pEnt = cl_entitylist->GetEnt( s_Stamps[i].nEntity );
		if ( !pEnt )
			continue;		// whatever it was stamped on is gone, and so is the decal

		IMaterial *pUse = bVisible ? s_Stamps[i].pMaterial : pBlank;
		if ( !pUse )
			continue;

		effects->PlayerDecalShoot( pUse, s_Stamps[i].pKey, s_Stamps[i].nEntity,
								   pEnt->GetModel(), pEnt->GetAbsOrigin(), pEnt->GetAbsAngles(),
								   s_Stamps[i].vecPos, 0, 0, bVisible ? rgbaShow : rgbaHide );
		nDone++;
	}

	return nDone;
}

//-----------------------------------------------------------------------------
// Sprays turned on or off. Existing decals follow the setting, which is the
// whole point - a "draw sprays" toggle that only affects the next one is not
// a draw toggle.
//-----------------------------------------------------------------------------
static void GhSpray_DrawChanged( IConVar *pVar, const char *pszOld, float flOldValue )
{
	const bool bVisible = gh_sprays.GetBool();
	if ( bVisible == ( flOldValue != 0.0f ) )
		return;

	const int nDone = GhSpray_RestampAll( bVisible );
	if ( nDone > 0 )
		Msg( "gh_spray: %s %d spray%s already on the map.\n",
			 bVisible ? "restored" : "took down", nDone, nDone == 1 ? "" : "s" );
}


//=============================================================================
// The network side.
//
// Everything below this line handles bytes somebody else chose. server.dll
// counted the pieces, ran GhSprayBlob_Check (gh_spray_blob.h) on the whole and
// only then wrote a file whose name it computed itself,
// remote/gh_<pixel crc>_<blob crc>.ghs. What follows is the second check,
// against our own writer rather than a stored constant, and the only place
// that decides whether the file becomes a texture. It also runs the
// golden-header self-test that keeps the two checks describing the same file.
//
// The shape of the defence, in the order it is applied:
//
//   1. The file is bounded before it is read, and again after, and its bytes
//      must hash to the blob CRC in its name.
//   2. The declared uncompressed size must land on one of the handful of sizes
//      this mod can produce, and inflate is given exactly that much room.
//   3. The result must be a VTF that matches, field for field, what
//      GhSpray_BuildVTF writes - one frame, no mips, BGRA8888, square, power of
//      two. Not "a valid VTF": *this* VTF. Anything else is refused, so the
//      material system never sees a texture shaped by a stranger.
//   4. The pixels must hash to the identifier the sender announced. The file we
//      write is then named after the CRC pair we checked ourselves, from the
//      very bytes we are about to render.
//
// Only after all four does anything reach materials->FindTexture. A blob that
// fails any of them is deleted, so the next upload of that name can replace it.
//=============================================================================

// Other players' sprays, by name. Kept apart from s_Assets' CRC keying because
// two players can publish the same picture and each still needs their own decal
// key block.
struct GhSprayRemote_t
{
	char					szName[32];
	const GhSprayAsset_t	*pAsset;
	int						nSlot;			// where they are in their decal-key cycle
	// The blob this player's stamps last named that was refused, so their next
	// stamps do not go back to the disk for it. Per map, like the slot itself.
	// Never matches a real stamp while zero: a blob CRC of 0 is refused first.
	unsigned int			nFailedCRC;
	unsigned int			nFailedBlobCRC;
};

static GhSprayRemote_t	s_Remote[GH_SPRAY_MAX_REMOTE];
static int				s_nRemoteCount = 0;

// Our own wire blob. Remote blobs live under GhSpray_RemoteBlobPath instead, so
// nothing another player uploads can land on this name.
static void GhSpray_BlobPath( unsigned int nCRC, char *pszOut, int nOutLen )
{
	Q_snprintf( pszOut, nOutLen, "%s/gh_%08x.ghs", GH_SPRAY_DIR, nCRC );
}

// Same format as GhSprayNet_RemoteBlobPath in server.dll; the two must agree.
static void GhSpray_RemoteBlobPath( unsigned int nCRC, unsigned int nBlobCRC, char *pszOut, int nOutLen )
{
	Q_snprintf( pszOut, nOutLen, "%s/gh_%08x_%08x.ghs", GH_SPRAY_REMOTE_DIR, nCRC, nBlobCRC );
}

//-----------------------------------------------------------------------------
// Does the golden header server.dll checks every remote blob against (and
// ghserver relays by) equal what our own GhSpray_BuildVTF writes, for every
// size? If it ever stops doing so, the two checks describe different files:
// honest sprays get refused upstream, and whatever does pass has been judged
// against a header this build does not write. So this fails closed - one
// mismatch and no remote spray is loaded for the rest of the run.
//
// Run once, on the first remote spray rather than at startup: it builds six
// VTFs, and a player who never meets another spray never pays for that. The
// total size is held to header + n*n*4 as well, because that is the declared
// size the shared check accepts.
//-----------------------------------------------------------------------------
static int s_nGoldenSelfTest = 0;	// 0 not run yet, 1 passed, -1 failed

static bool GhSpray_GoldenHeaderMatches( void )
{
	if ( s_nGoldenSelfTest != 0 )
		return s_nGoldenSelfTest > 0;

	s_nGoldenSelfTest = 1;

	const int nMaxPixelBytes = GH_SPRAY_MAX_SIZE * GH_SPRAY_MAX_SIZE * 4;
	CUtlMemory< unsigned char > blank;
	blank.EnsureCapacity( nMaxPixelBytes );
	Q_memset( blank.Base(), 0, nMaxPixelBytes );

	for ( int n = GH_SPRAY_MIN_SIZE; n <= GH_SPRAY_MAX_SIZE; n *= 2 )
	{
		unsigned char golden[GH_SPRAY_GOLDEN_HEADER_BYTES];
		GhSprayBlob_GoldenHeaderFor( n, golden );

		// Each way of failing says which it was: a writer that failed outright
		// used to be reported as a header mismatch (final review M8).
		CUtlBuffer vtf;
		const int nWant = GH_SPRAY_GOLDEN_HEADER_BYTES + n * n * 4;
		const char *pszWhy = NULL;
		if ( !GhSpray_BuildVTF( blank.Base(), n, n, vtf ) )
			pszWhy = "GhSpray_BuildVTF failed";
		else if ( vtf.TellPut() != nWant )
			pszWhy = "the VTF it wrote has the wrong size";
		else if ( Q_memcmp( vtf.Base(), golden, GH_SPRAY_GOLDEN_HEADER_BYTES ) != 0 )
			pszWhy = "golden header mismatch";
		if ( pszWhy )
		{
			Warning( "gh_spray: golden header self-test failed at %dx%d: %s (wrote %d bytes, expected %d) - remote sprays disabled\n",
				n, n, pszWhy, (int)vtf.TellPut(), nWant );
			s_nGoldenSelfTest = -1;
			break;
		}
	}

	return s_nGoldenSelfTest > 0;
}

//-----------------------------------------------------------------------------
// Deletes the remote spray files in one folder of the write path: only names
// GhSprayBlob_IsRemoteFileName accepts, gh_<8 hex>_<8 hex>.ghs or .vtf, which
// our own gh_<crc>.* and the stock spray.vtf can never be. The names are
// gathered first and deleted after the search is closed, so the search never
// walks a folder it is changing. Returns how many are gone.
//-----------------------------------------------------------------------------
struct GhSprayCacheName_t
{
	char	sz[32];		// a remote file name is exactly 24 characters
};

static int GhSpray_CleanRemoteDir( const char *pszDir )
{
	CUtlVector< GhSprayCacheName_t > names;

	char szWild[MAX_PATH];
	Q_snprintf( szWild, sizeof( szWild ), "%s/gh_*", pszDir );

	FileFindHandle_t hFind = FILESYSTEM_INVALID_FIND_HANDLE;
	const char *pszFile = g_pFullFileSystem->FindFirstEx( szWild, "DEFAULT_WRITE_PATH", &hFind );
	if ( pszFile )
	{
		do
		{
			if ( !g_pFullFileSystem->FindIsDirectory( hFind ) && GhSprayBlob_IsRemoteFileName( pszFile ) )
			{
				GhSprayCacheName_t name;
				Q_strncpy( name.sz, pszFile, sizeof( name.sz ) );
				names.AddToTail( name );
			}
			pszFile = g_pFullFileSystem->FindNext( hFind );
		} while ( pszFile );

		g_pFullFileSystem->FindClose( hFind );
	}

	int nRemoved = 0;
	for ( int i = 0; i < names.Count(); i++ )
	{
		char szPath[MAX_PATH];
		Q_snprintf( szPath, sizeof( szPath ), "%s/%s", pszDir, names[i].sz );
		g_pFullFileSystem->RemoveFile( szPath, "DEFAULT_WRITE_PATH" );
		if ( !g_pFullFileSystem->FileExists( szPath, "DEFAULT_WRITE_PATH" ) )
			nRemoved++;
	}
	return nRemoved;
}

//-----------------------------------------------------------------------------
// Empties the remote spray cache, once per process, before any remote texture
// can have been loaded from it: remote/ and the files earlier builds left in
// materials/vgui/logos/ itself. Other players' pictures are only ever wanted
// for the session they arrived in, and server.dll writes them again when the
// lobby sends them again.
//-----------------------------------------------------------------------------
static void GhSpray_CleanRemoteCache( void )
{
	static bool s_bDone = false;
	if ( s_bDone )
		return;
	s_bDone = true;

	const int nRemoved = GhSpray_CleanRemoteDir( GH_SPRAY_REMOTE_DIR ) + GhSpray_CleanRemoteDir( GH_SPRAY_DIR );
	Msg( "gh_spray: removed %d cached remote spray file(s)\n", nRemoved );
}

//-----------------------------------------------------------------------------
// Is n a power of two in the range this mod builds sprays at?
//-----------------------------------------------------------------------------
static bool GhSpray_SaneSize( int n )
{
	if ( n < GH_SPRAY_MIN_SIZE || n > GH_SPRAY_MAX_SIZE ) return false;
	return ( n & ( n - 1 ) ) == 0;
}

//-----------------------------------------------------------------------------
// Writes the wire blob beside the texture: magic, uncompressed size, deflated
// VTF. server.dll reads this and never opens it.
//-----------------------------------------------------------------------------
static bool GhSpray_WriteBlob( unsigned int nCRC, const unsigned char *pVTF, int nVTFBytes )
{
	// compress2 can expand incompressible input slightly, so the scratch buffer
	// is sized for the worst case rather than the hoped-for one.
	unsigned long nCap = (unsigned long)( nVTFBytes + nVTFBytes / 100 + 64 );
	CUtlMemory< unsigned char > packed;
	packed.EnsureCapacity( (int)nCap + GH_SPRAY_BLOB_HEADER );

	unsigned char *pOut = packed.Base();
	Q_memcpy( pOut, GH_SPRAY_BLOB_MAGIC, 4 );
	pOut[4] = (unsigned char)( nVTFBytes );
	pOut[5] = (unsigned char)( nVTFBytes >> 8 );
	pOut[6] = (unsigned char)( nVTFBytes >> 16 );
	pOut[7] = (unsigned char)( nVTFBytes >> 24 );

	if ( compress2( pOut + GH_SPRAY_BLOB_HEADER, &nCap, pVTF, (unsigned long)nVTFBytes, 9 ) != Z_OK )
		return false;

	// compress2 reports the real output length here. It cannot exceed what it
	// was given, so anything larger is not a big picture - it is this function
	// having been lied to, and writing a blob from it would put a length on the
	// wire that nothing can honour.
	if ( nCap > (unsigned long)( nVTFBytes + nVTFBytes / 100 + 64 ) )
	{
		Warning( "gh_spray: compression reported %lu bytes out of a %d byte buffer - refusing to write a blob from that.\n",
				 nCap, nVTFBytes + nVTFBytes / 100 + 64 );
		return false;
	}

	const int nTotal = GH_SPRAY_BLOB_HEADER + (int)nCap;
	if ( nTotal > GH_SPRAY_MAX_BLOB_BYTES )
	{
		// Both numbers, and the raw size they came from: the previous version of
		// this message printed only a total, and when that total turned out to
		// be wrong there was nothing in it to notice the wrongness by.
		Warning( "gh_spray: this picture packs to %d bytes (from %d raw) and the lobby limit is %d - nobody else will see it.\n",
				 nTotal, nVTFBytes, GH_SPRAY_MAX_BLOB_BYTES );
		// The spray size follows the source picture's longest side, capped at
		// GH_SPRAY_MAX_SIZE - so a smaller source really does make a smaller
		// texture, and there is no separate size convar to point at.
		Warning( "          A smaller source picture makes a smaller spray; flat artwork packs far better than a photograph.\n" );
		return false;
	}

	char szPath[MAX_PATH];
	GhSpray_BlobPath( nCRC, szPath, sizeof( szPath ) );

	CUtlBuffer buf( 0, nTotal, 0 );
	buf.Put( packed.Base(), nTotal );
	return g_pFullFileSystem->WriteFile( szPath, "DEFAULT_WRITE_PATH", buf );
}

//-----------------------------------------------------------------------------
// Remote assets are never freed (see GhSprayAsset_t), and which CRCs arrive is
// up to other players, so the set is bounded here rather than by good manners.
// Past the cap new remote pictures are refused, not evicted: a decal may still
// be standing on any of the old ones. 48 x 256x256 BGRA is about 12 MB.
//
// Blobs that were refused are remembered for the map, so a bad one is read,
// inflated and rejected once instead of on every stamp. One that failed its
// checks is deleted as well: server.dll only writes a name whose file is gone
// or differs, so leaving it would block the next upload of that name for good.
//-----------------------------------------------------------------------------
#define GH_SPRAY_MAX_REMOTE_ASSETS	48
#define GH_SPRAY_MAX_FAILED			256

struct GhSprayBlobKey_t
{
	unsigned int	nCRC;
	unsigned int	nBlobCRC;
};

static int s_nRemoteAssets = 0;					// built by GhSpray_LoadRemote; per DLL lifetime
static bool s_bRemoteCapSaid = false;
static CUtlVector< GhSprayBlobKey_t > s_FailedRemote;	// per map

static bool GhSpray_IsFailedRemote( unsigned int nCRC, unsigned int nBlobCRC )
{
	for ( int i = 0; i < s_FailedRemote.Count(); i++ )
	{
		if ( s_FailedRemote[i].nCRC == nCRC && s_FailedRemote[i].nBlobCRC == nBlobCRC )
			return true;
	}
	return false;
}

static const GhSprayAsset_t *GhSpray_BuildRemote( unsigned int nCRC, unsigned int nBlobCRC,
												  CUtlBuffer &blob, bool &bBadBlob );

//-----------------------------------------------------------------------------
// The asset for a remote (pixel CRC, blob CRC) pair: cached, refused by the
// bounds above, or read off disk and validated by GhSpray_BuildRemote.
//
// bFailed says the pair was refused for the rest of this map - as opposed to
// NULL because the blob has not arrived yet, which the next stamp may find.
//-----------------------------------------------------------------------------
static const GhSprayAsset_t *GhSpray_LoadRemote( unsigned int nCRC, unsigned int nBlobCRC, bool &bFailed )
{
	bFailed = false;

	// Fail closed when our writer and the golden header disagree. Nothing remote
	// has been built then, so there is no cached asset to fall back on either.
	if ( !GhSpray_GoldenHeaderMatches() )
	{
		bFailed = true;
		return NULL;
	}

	// Already built: same identifiers, same picture.
	for ( int i = 0; i < s_Assets.Count(); i++ )
	{
		if ( s_Assets[i]->nCRC == nCRC && s_Assets[i]->nBlobCRC == nBlobCRC )
			return s_Assets[i];
	}

	if ( GhSpray_IsFailedRemote( nCRC, nBlobCRC ) )
	{
		bFailed = true;
		return NULL;			// this exact file has already been refused this map
	}

	if ( s_nRemoteAssets >= GH_SPRAY_MAX_REMOTE_ASSETS )
	{
		if ( !s_bRemoteCapSaid )
		{
			s_bRemoteCapSaid = true;
			Warning( "gh_spray: %d remote sprays loaded this session; ignoring new ones until restart.\n",
					 GH_SPRAY_MAX_REMOTE_ASSETS );
		}
		return NULL;
	}

	char szBlob[MAX_PATH];
	GhSpray_RemoteBlobPath( nCRC, nBlobCRC, szBlob, sizeof( szBlob ) );

	// Bounded at the read. Without nMaxBytes the file is fully in memory before
	// its size is checked, and this is the one file in the pipeline whose
	// contents came off the network. One byte over is enough to fail below.
	CUtlBuffer blob;
	if ( !g_pFullFileSystem->ReadFile( szBlob, "GAME", blob, GH_SPRAY_MAX_BLOB_BYTES + 1 ) )
		return NULL;			// not arrived yet; the stamp is simply skipped. Not
								// remembered as a failure: the next stamp may find it.

	const int nBefore = s_Assets.Count();
	bool bBadBlob = false;
	const GhSprayAsset_t *pAsset = GhSpray_BuildRemote( nCRC, nBlobCRC, blob, bBadBlob );
	if ( pAsset )
	{
		if ( s_Assets.Count() > nBefore )
			s_nRemoteAssets++;
		return pAsset;
	}

	// Refused for the map either way. Only a blob that failed its own checks is
	// deleted; a texture the material system would not load says nothing about
	// the file. The write path is the only one server.dll writes to.
	bFailed = true;
	if ( s_FailedRemote.Count() < GH_SPRAY_MAX_FAILED )
	{
		GhSprayBlobKey_t key = { nCRC, nBlobCRC };
		s_FailedRemote.AddToTail( key );
	}
	if ( bBadBlob )
	{
		g_pFullFileSystem->RemoveFile( szBlob, "DEFAULT_WRITE_PATH" );
		DevMsg( "gh_spray: %s is not a spray this build made; deleted it.\n", szBlob );
	}
	return NULL;
}

//-----------------------------------------------------------------------------
// Turns a blob server.dll wrote into an asset, or refuses it. See the header
// comment above for what each check is for.
//
// bBadBlob is set when the refusal is about the blob's bytes, i.e. when the
// file should be deleted; it stays false when the bytes passed and the material
// system or the disk let us down afterwards.
//-----------------------------------------------------------------------------
static const GhSprayAsset_t *GhSpray_BuildRemote( unsigned int nCRC, unsigned int nBlobCRC,
												  CUtlBuffer &blob, bool &bBadBlob )
{
	bBadBlob = true;	// every early return below is about the bytes, until noted

	const int nBlobBytes = blob.TellPut();
	if ( nBlobBytes <= GH_SPRAY_BLOB_HEADER || nBlobBytes > GH_SPRAY_MAX_BLOB_BYTES )
		return NULL;

	const unsigned char *pBlob = (const unsigned char *)blob.Base();

	// The name says which bytes these are; server.dll computed it from the blob
	// it stored. A file that no longer matches its name was changed after that.
	if ( (unsigned int)CRC32_ProcessSingleBuffer( pBlob, nBlobBytes ) != nBlobCRC )
		return NULL;

	if ( Q_memcmp( pBlob, GH_SPRAY_BLOB_MAGIC, 4 ) != 0 )
		return NULL;

	const unsigned int nVTFBytes = (unsigned int)pBlob[4] | ( (unsigned int)pBlob[5] << 8 ) |
								   ( (unsigned int)pBlob[6] << 16 ) | ( (unsigned int)pBlob[7] << 24 );

	// A first, loose bound on the declared size, applied before a single byte is
	// allocated for it. The exact figure is settled further down against a VTF
	// this build produces; all this has to do is keep a blob from asking for a
	// gigabyte on the strength of four bytes.
	const unsigned int nSmallest = GH_SPRAY_MIN_SIZE * GH_SPRAY_MIN_SIZE * 4;
	const unsigned int nLargest = GH_SPRAY_VTF_HEADER_MAX + GH_SPRAY_MAX_SIZE * GH_SPRAY_MAX_SIZE * 4;
	if ( nVTFBytes < nSmallest || nVTFBytes > nLargest )
		return NULL;

	CUtlMemory< unsigned char > vtf;
	vtf.EnsureCapacity( (int)nVTFBytes );

	unsigned long nOut = nVTFBytes;
	if ( uncompress( vtf.Base(), &nOut, pBlob + GH_SPRAY_BLOB_HEADER,
					 (unsigned long)( nBlobBytes - GH_SPRAY_BLOB_HEADER ) ) != Z_OK )
		return NULL;

	// Exactly, not at least. A blob that expands to less than it claimed would
	// leave the tail of the buffer uninitialised.
	if ( nOut != nVTFBytes )
		return NULL;

	// Not "is this a valid VTF" but "is this byte for byte the header our own
	// writer produces". Everything except the pixels has to match a reference
	// we build here and now.
	//
	// The first version of this listed the fields that mattered - dimensions,
	// format, frames - and it was wrong twice over. It missed the fields that
	// decide how much data the loader goes looking for: TEXTUREFLAGS_ENVMAP
	// asks for six faces, numMipLevels for a whole chain, lowResImageFormat for
	// a thumbnail sitting in front of the real pixels, depth for a volume. Any
	// one of those reads past what the file holds, and a size check on w*h*4
	// says nothing about it. And it assumed the wrong header: CreateVTFTexture
	// writes version 7.4 with an 88 byte header and a resource table, not the
	// 7.1/64 the struct in vtf.h suggests.
	//
	// Enumerating the dangerous fields means being right about all of them,
	// forever, including the ones a future SDK adds. Comparing against our own
	// output means being right about nothing: whatever the header contains, it
	// has to be what this build writes, so the only bytes a stranger controls
	// are pixels - and pixels are just colours.
	//
	// It fails closed. If a future build changes the header, sprays stop
	// arriving; they do not start arriving unchecked.
	const unsigned char *pVTF = vtf.Base();
	if ( Q_memcmp( pVTF, "VTF", 4 ) != 0 )
		return NULL;

	const int nWide = *(const unsigned short *)( pVTF + 16 );
	const int nTall = *(const unsigned short *)( pVTF + 18 );
	if ( nWide != nTall || !GhSpray_SaneSize( nWide ) )
		return NULL;

	// The reference. Same size, no pixels - only the header is compared.
	CUtlMemory< unsigned char > blank;
	blank.EnsureCapacity( nWide * nTall * 4 );
	Q_memset( blank.Base(), 0, nWide * nTall * 4 );

	CUtlBuffer reference;
	if ( !GhSpray_BuildVTF( blank.Base(), nWide, nTall, reference ) )
	{
		bBadBlob = false;	// our own writer failed; the blob is not to blame
		return NULL;
	}

	// Total size is settled by the reference rather than by arithmetic over a
	// header field, so it stays right whatever the header turns out to be.
	if ( (int)nVTFBytes != reference.TellPut() )
		return NULL;

	// The header length comes from OUR reference, never from the received file.
	// Reading it from offset 12 of the received bytes let a sender declare a
	// headerSize of 12 or less, which limited the compare to the magic and the
	// version - so headerSize itself and every field after it (flags, frames,
	// mips, format, resource table) went through unchecked.
	const int nPixelBytes = nWide * nTall * 4;
	const unsigned char *pRef = (const unsigned char *)reference.Base();
	const int nHeader = *(const int *)( pRef + 12 );
	if ( nHeader < (int)sizeof( VTFFileBaseHeader_t ) || nHeader > (int)nVTFBytes - nPixelBytes )
		return NULL;

	if ( Q_memcmp( pVTF, pRef, nHeader ) != 0 )
		return NULL;

	// Anything the writer puts after the pixels is not the sender's to choose
	// either.
	const int nTail = (int)nVTFBytes - nHeader - nPixelBytes;
	if ( nTail > 0 && Q_memcmp( pVTF + nHeader + nPixelBytes, pRef + nHeader + nPixelBytes, nTail ) != 0 )
		return NULL;

	// Finally: do these pixels really hash to the name they arrived under? The
	// swizzle is its own inverse, so this recovers the RGBA the sender hashed.
	CUtlMemory< unsigned char > rgba;
	rgba.EnsureCapacity( nWide * nTall * 4 );
	GhSpray_SwizzleToBGRA( pVTF + nHeader, rgba.Base(), nWide * nTall );

	if ( (unsigned int)CRC32_ProcessSingleBuffer( rgba.Base(), nWide * nTall * 4 ) != nCRC )
		return NULL;

	// The bytes passed. Whatever fails from here on is the disk or the material
	// system, and the blob stays where it is.
	bBadBlob = false;

	// Named by the pair, never by the pixel CRC alone. gh_<crc> is our own
	// picture's texture, and another player's picture with a forged CRC must not
	// overwrite that file or come back out of the material system's cache in its
	// place. In remote/, beside the blob, so the startup cleanup takes both.
	char szTextureName[128];
	char szVTFPath[MAX_PATH];
	Q_snprintf( szTextureName, sizeof( szTextureName ), "%s/gh_%08x_%08x", GH_SPRAY_REMOTE_MATERIAL_DIR, nCRC, nBlobCRC );
	Q_snprintf( szVTFPath, sizeof( szVTFPath ), "%s/gh_%08x_%08x.vtf", GH_SPRAY_REMOTE_DIR, nCRC, nBlobCRC );

	// Written every time rather than only when absent. The name says what the
	// contents hash to, and the only way a file with that name could already
	// hold something else is if it had been tampered with - in which case
	// trusting it because it exists is precisely the wrong move. This costs one
	// write per distinct picture per session; the asset cache above catches
	// every repeat.
	g_pFullFileSystem->CreateDirHierarchy( GH_SPRAY_REMOTE_DIR, "DEFAULT_WRITE_PATH" );
	{
		CUtlBuffer out( 0, (int)nVTFBytes, 0 );
		out.Put( pVTF, (int)nVTFBytes );
		if ( !g_pFullFileSystem->WriteFile( szVTFPath, "DEFAULT_WRITE_PATH", out ) )
			return NULL;
	}

	return GhSpray_FindOrCreateAsset( nCRC, nBlobCRC, szTextureName, nWide, NULL, 0 );
}

//-----------------------------------------------------------------------------
// A slot for a remote player, or NULL when full. Full is a real state and not
// an error: sixteen different sprays on one map is already more than anybody
// looks at.
//-----------------------------------------------------------------------------
static GhSprayRemote_t *GhSpray_RemoteSlot( const char *pszName )
{
	for ( int i = 0; i < s_nRemoteCount; i++ )
	{
		if ( !Q_stricmp( s_Remote[i].szName, pszName ) )
			return &s_Remote[i];
	}

	if ( s_nRemoteCount >= GH_SPRAY_MAX_REMOTE )
		return NULL;

	GhSprayRemote_t *pSlot = &s_Remote[s_nRemoteCount++];
	Q_memset( pSlot, 0, sizeof( *pSlot ) );
	Q_strncpy( pSlot->szName, pszName, sizeof( pSlot->szName ) );
	return pSlot;
}

//-----------------------------------------------------------------------------
// Somebody else sprayed. server.dll sends this only for a blob it stored for
// this very sender in this session, so the file is normally there; if it is
// not, this stamp is quietly skipped.
//-----------------------------------------------------------------------------
static void GhSpray_MsgStamp( bf_read &msg )
{
	char szName[32];
	msg.ReadString( szName, sizeof( szName ) );
	const unsigned int nCRC = (unsigned int)msg.ReadLong();

	Vector vecPos;
	vecPos.x = msg.ReadFloat();
	vecPos.y = msg.ReadFloat();
	vecPos.z = msg.ReadFloat();

	// Appended last by server.dll. A stamp without it (an older server.dll, a
	// demo recorded by one) overflows here and is refused: the only file it
	// could name is gh_<crc>.ghs, under a CRC anybody can claim.
	const unsigned int nBlobCRC = (unsigned int)msg.ReadLong();
	if ( msg.IsOverflowed() || nBlobCRC == 0 ) return;

	if ( !gh_sprays.GetBool() ) return;
	if ( !szName[0] ) return;
	if ( !vecPos.IsValid() ) return;

	GhSprayRemote_t *pSlot = GhSpray_RemoteSlot( szName );
	if ( !pSlot ) return;

	// Refused already this map: no disk access, no inflate.
	if ( pSlot->nFailedCRC == nCRC && pSlot->nFailedBlobCRC == nBlobCRC )
		return;

	if ( !pSlot->pAsset || pSlot->pAsset->nCRC != nCRC || pSlot->pAsset->nBlobCRC != nBlobCRC )
	{
		bool bFailed = false;
		pSlot->pAsset = GhSpray_LoadRemote( nCRC, nBlobCRC, bFailed );
		if ( !pSlot->pAsset && bFailed )
		{
			pSlot->nFailedCRC = nCRC;
			pSlot->nFailedBlobCRC = nBlobCRC;
		}
	}
	if ( !pSlot->pAsset )
		return;

	// The world, not the entity the sender traced against: entity indices mean
	// nothing across machines, and impulse 201 traces MASK_SOLID_BRUSHONLY, so
	// a spray is always on world geometry.
	C_BaseEntity *pWorld = cl_entitylist->GetEnt( 0 );
	if ( !pWorld ) return;

	int nMax = gh_spray_max.GetInt();
	nMax = clamp( nMax, 1, GH_SPRAY_MAX_PER_MAP );
	if ( pSlot->nSlot >= nMax ) pSlot->nSlot = 0;
	const int nUse = pSlot->nSlot++;

	// Remote players get key blocks above every engine player slot, so a ghost
	// can never replace the local player's spray or another ghost's.
	const int nBlock = MAX_PLAYERS + 1 + (int)( pSlot - s_Remote );
	void *pKey = (void *)(intptr_t)( 1 + nBlock * GH_SPRAY_MAX_PER_MAP + nUse );

	color32 rgbaColor = { 255, 255, 255, 255 };
	effects->PlayerDecalShoot( pSlot->pAsset->pMaterial, pKey, 0, pWorld->GetModel(),
							   pWorld->GetAbsOrigin(), pWorld->GetAbsAngles(), vecPos, 0, 0, rgbaColor );

	GhSpray_RememberStamp( pKey, 0, vecPos, pSlot->pAsset->pMaterial );
}


//-----------------------------------------------------------------------------
// The whole load, top to bottom.
//-----------------------------------------------------------------------------
bool GhSpray_SetFromFile( const char *pszFullPath, char *pszErr, int nErrLen )
{
	if ( pszErr && nErrLen > 0 )
		pszErr[0] = 0;

	CUtlMemory< unsigned char > rgba;
	int nSrcWide = 0, nSrcTall = 0;

	if ( !GhImage_LoadRGBA( pszFullPath, rgba, nSrcWide, nSrcTall, pszErr, nErrLen ) )
		return false;

	// Square, power of two, no bigger than the source. Sprays are square in
	// every Source game; keeping that means a spray looks the same to everyone
	// regardless of what shape the original picture was, and it removes a whole
	// class of "why is mine stretched" from the feature.
	const int nLongest = ( nSrcWide > nSrcTall ) ? nSrcWide : nSrcTall;
	const int nSize = GhImage_PowerOfTwoAtMost( nLongest, GH_SPRAY_MIN_SIZE, GH_SPRAY_MAX_SIZE );

	CUtlMemory< unsigned char > scaled;
	scaled.EnsureCapacity( nSize * nSize * 4 );
	GhImage_ResampleRGBA( rgba.Base(), nSrcWide, nSrcTall, scaled.Base(), nSize, nSize );

	// The CRC of the finished pixels is the spray's identity everywhere -
	// filename, texture name, and the identifier the ghost server will carry.
	const unsigned int nCRC = (unsigned int)CRC32_ProcessSingleBuffer( scaled.Base(), nSize * nSize * 4 );

	char szTextureName[128];
	char szVTFPath[MAX_PATH];
	Q_snprintf( szTextureName, sizeof( szTextureName ), "%s/gh_%08x", GH_SPRAY_MATERIAL_DIR, nCRC );
	Q_snprintf( szVTFPath, sizeof( szVTFPath ), "%s/gh_%08x.vtf", GH_SPRAY_DIR, nCRC );

	CUtlBuffer vtf;
	if ( !GhSpray_BuildVTF( scaled.Base(), nSize, nSize, vtf ) )
	{
		if ( pszErr && nErrLen > 0 )
			Q_strncpy( pszErr, "could not build the spray texture", nErrLen );
		return false;
	}

	// Written even when a file with this name is already there. Re-picking the
	// same picture is the cheap path anyway, and rewriting repairs a file that
	// was truncated or edited underneath us.
	g_pFullFileSystem->CreateDirHierarchy( GH_SPRAY_DIR, "DEFAULT_WRITE_PATH" );
	if ( !g_pFullFileSystem->WriteFile( szVTFPath, "DEFAULT_WRITE_PATH", vtf ) )
	{
		if ( pszErr && nErrLen > 0 )
			Q_strncpy( pszErr, "could not write the spray into the mod folder", nErrLen );
		return false;
	}

	const GhSprayAsset_t *pAsset = GhSpray_FindOrCreateAsset( nCRC, 0, szTextureName, nSize, pszErr, nErrLen );
	if ( !pAsset )
		return false;

	s_pLocal = pAsset;

	// Kept because the ghost server will need exactly these bytes, and
	// re-serialising them later would mean holding the pixels instead.
	s_nLocalVTFBytes = vtf.TellPut();
	s_LocalVTF.EnsureCapacity( s_nLocalVTFBytes );
	Q_memcpy( s_LocalVTF.Base(), vtf.Base(), s_nLocalVTFBytes );

	Q_strncpy( s_szLocalSource, pszFullPath, sizeof( s_szLocalSource ) );
	if ( Q_stricmp( gh_spray_file.GetString(), pszFullPath ) )
		gh_spray_file.SetValue( pszFullPath );

	// The wire copy, and then the handshake. server.dll owns the socket and
	// this side owns the pixels, so the file is the handover: a usermessage
	// tops out at MAX_USER_MSG_DATA (255 bytes) and could not carry a picture
	// even between two DLLs in one process.
	//
	// A picture too big for the lobby still has to be announced, as 0: server.dll
	// keeps uploading and stamping whatever it was last told, which would be the
	// PREVIOUS spray while the console says nobody will see this one.
	char szCmd[64];
	s_bLocalPublished = GhSpray_WriteBlob( nCRC, s_LocalVTF.Base(), s_nLocalVTFBytes );
	if ( s_bLocalPublished )
		Q_snprintf( szCmd, sizeof( szCmd ), "_gh_spray %08x\n", nCRC );
	else
		Q_strncpy( szCmd, "_gh_spray 0\n", sizeof( szCmd ) );
	engine->ServerCmd( szCmd );

	Msg( "gh_spray: loaded %s - %dx%d source, %dx%d spray, %d bytes, id %08x\n",
		 pszFullPath, nSrcWide, nSrcTall, nSize, nSize, s_nLocalVTFBytes, nCRC );

	return true;
}

//-----------------------------------------------------------------------------
// World size changed.
//
// Every loaded spray is updated in place. Building a replacement material
// instead would orphan the old one while decals were still standing on it,
// which is the reference-count fault this used to have.
//
// Decals already on the wall keep the size they were shot at - the engine
// bakes the geometry when the decal is created, and there is nothing to go
// back and change.
//-----------------------------------------------------------------------------
static void GhSpray_ScaleChanged( IConVar *pVar, const char *pszOld, float flOldValue )
{
	const float flScale = gh_spray_scale.GetFloat();

	for ( int i = 0; i < s_Assets.Count(); i++ )
	{
		bool bFound = false;
		IMaterialVar *pMatVar = s_Assets[i]->pMaterial->FindVar( "$decalscale", &bFound );
		if ( bFound && pMatVar )
		{
			pMatVar->SetFloatValue( flScale );
			s_Assets[i]->pMaterial->RefreshPreservingMaterialVars();
		}
	}
}


//-----------------------------------------------------------------------------
// Queries
//-----------------------------------------------------------------------------

IMaterial *GhSpray_GetMaterialForPlayer( int nPlayerIndex )
{
	if ( !gh_sprays.GetBool() )
		return NULL;

	// Only the local player has a spray so far. When sprays learn to travel
	// over the ghost server, everyone else's asset gets looked up here by the
	// CRC the server announced.
	if ( nPlayerIndex == engine->GetLocalPlayer() )
		return s_pLocal ? s_pLocal->pMaterial : NULL;

	return NULL;
}

void *GhSpray_NextDecalKey( int nPlayerIndex )
{
	if ( nPlayerIndex < 0 || nPlayerIndex > MAX_PLAYERS )
		nPlayerIndex = 0;

	int nMax = gh_spray_max.GetInt();
	nMax = clamp( nMax, 1, GH_SPRAY_MAX_PER_MAP );

	int &nSlot = s_nDecalSlot[nPlayerIndex];
	if ( nSlot >= nMax )
		nSlot = 0;
	const int nUse = nSlot++;

	// Each player owns a fixed block of GH_SPRAY_MAX_PER_MAP keys, so two
	// players can never collide however gh_spray_max is set. The +1 keeps the
	// value away from NULL, which the engine reads as "not a player decal".
	return (void *)(intptr_t)( 1 + nPlayerIndex * GH_SPRAY_MAX_PER_MAP + nUse );
}

bool GhSpray_HaveLocal( void )
{
	return s_pLocal != NULL;
}

unsigned int GhSpray_LocalCRC( void )
{
	return s_pLocal ? s_pLocal->nCRC : 0;
}

const unsigned char *GhSpray_LocalVTF( int &nBytes )
{
	nBytes = s_nLocalVTFBytes;
	return s_nLocalVTFBytes ? s_LocalVTF.Base() : NULL;
}


//-----------------------------------------------------------------------------
// Console interface. This is the whole interface: a settings window was built
// for this and then removed - a path is a path, and typing one is less work
// than clicking through a file browser that has to be opened first.
//-----------------------------------------------------------------------------

CON_COMMAND_F( gh_spray_set, "Use a picture file as your spray: gh_spray_set \"C:/pictures/mine.png\"", FCVAR_CLIENTDLL )
{
	if ( args.ArgC() < 2 )
	{
		Msg( "Usage: gh_spray_set \"<path to a png, bmp or tga>\"\n"
			 "  WebP, JPEG and GIF pictures have to be saved as PNG first.\n" );
		if ( s_szLocalSource[0] )
			Msg( "Current spray: %s\n", s_szLocalSource );
		return;
	}

	char szErr[256] = { 0 };
	if ( !GhSpray_SetFromFile( args[1], szErr, sizeof( szErr ) ) )
		Warning( "gh_spray_set: %s\n", szErr[0] ? szErr : "could not load that picture" );
}

CON_COMMAND_F( gh_spray_clear, "Forget the current spray.", FCVAR_CLIENTDLL )
{
	// The asset itself stays loaded - decals already on the wall are still
	// standing on it. This only stops new ones being shot.
	s_pLocal = NULL;
	s_bLocalPublished = false;
	s_szLocalSource[0] = 0;
	s_nLocalVTFBytes = 0;
	gh_spray_file.SetValue( "" );

	// server.dll keeps uploading and stamping whatever it was last told, so the
	// picture has to be withdrawn there too. Not connected, the command would be
	// dropped; LevelInitPostEntity announces the (now empty) spray on the next
	// map instead.
	if ( engine->IsConnected() )
		engine->ServerCmd( "_gh_spray 0\n" );

	Msg( "gh_spray: cleared.\n" );
}

CON_COMMAND_F( gh_spray, "Spray your picture on the surface you are looking at.", FCVAR_CLIENTDLL )
{
	if ( !GhSpray_HaveLocal() )
	{
		Msg( "gh_spray: no spray set. Pick a picture with gh_spray_set \"<path>\".\n" );
		return;
	}

	// Routed through the stock impulse rather than stamping locally. The server
	// owns the trace, the 128 unit reach and the decalfrequency throttle, and
	// it is the server broadcasting the temp entity that will make other
	// players see this once sprays travel.
	engine->ClientCmd( "impulse 201" );
}

CON_COMMAND_F( gh_spray_wipe, "Remove every spray from the map, leaving other decals alone.", FCVAR_CLIENTDLL )
{
	if ( s_Stamps.Count() == 0 )
	{
		Msg( "gh_spray: no sprays on this map.\n" );
		return;
	}

	const int nWiped = GhSpray_RestampAll( false );
	if ( nWiped < 0 )
	{
		Warning( "gh_spray_wipe: could not build the blank decal. Use r_cleardecals permanent instead.\n" );
		return;
	}

	// Unlike gh_sprays 0, this forgets them - there is nothing to bring back.
	s_Stamps.RemoveAll();
	Msg( "gh_spray: wiped %d spray%s.\n", nWiped, nWiped == 1 ? "" : "s" );
}


//-----------------------------------------------------------------------------
// Reload the archived spray once the material system is up.
//
// Done as a game system rather than at DLL init because materials->
// CreateMaterial and FindTexture need a live material system, and because a
// missing picture should report itself into a console the player can see.
//-----------------------------------------------------------------------------
class CGhSpraySystem : public CAutoGameSystem
{
public:
	CGhSpraySystem() : CAutoGameSystem( "CGhSpraySystem" ), m_bLoaded( false ) {}

	// Before PostInit hooks GhSprayStamp, so no remote texture can have been
	// loaded from the files this deletes. Only the filesystem is needed.
	virtual bool Init()
	{
		GhSpray_CleanRemoteCache();
		return true;
	}

	virtual void PostInit()
	{
		usermessages->HookMessage( "GhSprayStamp", GhSpray_MsgStamp );
		TryLoad( false );
	}

	virtual void LevelInitPostEntity()
	{
		// The engine drops every decal on a level change, so the key cycle and
		// the record of what is on the walls both start over with it.
		Q_memset( s_nDecalSlot, 0, sizeof( s_nDecalSlot ) );
		s_Stamps.RemoveAll();

		// Remote slots go too: the assets stay loaded, but who is in which key
		// block is a per-map matter, and a lobby that changed while we were
		// loading would otherwise keep somebody's stale block forever.
		Q_memset( s_Remote, 0, sizeof( s_Remote ) );
		s_nRemoteCount = 0;

		// A blob that failed here may be retried on the next map; the cache only
		// has to stop the same bad file being inflated on every stamp.
		s_FailedRemote.RemoveAll();

		// Re-announce our spray - or its absence. server.dll keeps what it was
		// last told for the whole process, but a pick or a clear made while not
		// connected never reached it (gh_spray_clear at the menu would otherwise
		// leave the old picture being broadcast), and re-announcing is also what
		// re-offers the picture to a lobby that has not seen it. One whose blob
		// was refused stays withdrawn: its CRC names no file server.dll can read.
		{
			char szCmd[64];
			Q_snprintf( szCmd, sizeof( szCmd ), "_gh_spray %08x\n",
						( s_pLocal && s_bLocalPublished ) ? s_pLocal->nCRC : 0u );
			engine->ServerCmd( szCmd );
		}

		// Second chance at loading. FindTexture and CreateMaterial want a
		// material system that has been through a level load, and at PostInit
		// it has not always been - a spray that failed there is not broken,
		// just early.
		TryLoad( true );
	}

	virtual void Shutdown()
	{
		for ( int i = 0; i < s_Assets.Count(); i++ )
		{
			s_Assets[i]->pMaterial->DecrementReferenceCount();
			s_Assets[i]->pTexture->DecrementReferenceCount();
			delete s_Assets[i];
		}
		s_Assets.RemoveAll();
		s_pLocal = NULL;
		s_bLocalPublished = false;

		// The remote cap counts entries of s_Assets, which are all gone now.
		s_FailedRemote.Purge();
		s_nRemoteAssets = 0;
		s_bRemoteCapSaid = false;
	}

private:
	void TryLoad( bool bRetry )
	{
		if ( m_bLoaded )
			return;

		const char *pszFile = gh_spray_file.GetString();
		if ( !pszFile || !pszFile[0] )
			return;

		char szErr[256] = { 0 };
		if ( GhSpray_SetFromFile( pszFile, szErr, sizeof( szErr ) ) )
		{
			m_bLoaded = true;
			return;
		}

		// Only complain on the retry. Failing at PostInit is expected and says
		// nothing; failing again with a map loaded means the picture really has
		// been moved or deleted.
		if ( bRetry )
			Warning( "gh_spray: could not reload %s - %s\n", pszFile, szErr[0] ? szErr : "unknown error" );
	}

	bool m_bLoaded;
};

static CGhSpraySystem g_GhSpraySystem;
