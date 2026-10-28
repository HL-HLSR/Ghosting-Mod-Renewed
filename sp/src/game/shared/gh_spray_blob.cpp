//========= Ghosting Mod ==================================================//
//
// Purpose: The spray blob check - see gh_spray_blob.h.
//
// No cbase.h and no precompiled header: this file is pure, and the unit test
// (tools/online_lab/spray_blob_tests.cpp) compiles it as it is.
//
//=========================================================================//

#include "gh_spray_blob.h"

#include <string.h>

// zlib 1.3.2 from source, with Z_PREFIX (set for the whole project), so these
// calls link to z_uncompress2 and z_crc32.
#include "zlib.h"

// ghserver's GOLDEN_VTF_HEADER with n = 8 at offsets 16 and 18.
const unsigned char g_GhSprayGoldenHeader[GH_SPRAY_GOLDEN_HEADER_BYTES] =
{
	0x56, 0x54, 0x46, 0x00,		//  0 "VTF\0"
	0x07, 0x00, 0x00, 0x00,		//  4 version 7.
	0x04, 0x00, 0x00, 0x00,		//  8         4
	0x58, 0x00, 0x00, 0x00,		// 12 header size 88
	0x08, 0x00,					// 16 width  (n, patched per size)
	0x08, 0x00,					// 18 height (n, patched per size)
	0x0c, 0x23, 0x00, 0x00,		// 20 flags: CLAMPS CLAMPT NOMIP NOLOD EIGHTBITALPHA
	0x01, 0x00,					// 24 frames 1
	0x00, 0x00,					// 26 first frame 0
	0x00, 0x00, 0x00, 0x00,		// 28 padding
	0x00, 0x00, 0x00, 0x3f,		// 32 reflectivity 0.5
	0x00, 0x00, 0x00, 0x3f,		// 36              0.5
	0x00, 0x00, 0x00, 0x3f,		// 40              0.5
	0x00, 0x00, 0x00, 0x00,		// 44 padding
	0x00, 0x00, 0x80, 0x3f,		// 48 bump scale 1.0
	0x0c, 0x00, 0x00, 0x00,		// 52 image format 12, BGRA8888
	0x01,						// 56 mip levels 1
	0xff, 0xff, 0xff, 0xff,		// 57 low-res image format: none
	0x00, 0x00,					// 61 low-res width, height 0
	0x01, 0x00,					// 63 depth 1
	0x00, 0x00, 0x00,			// 65 padding
	0x01, 0x00, 0x00, 0x00,		// 68 resources 1
	0x00, 0x00, 0x00, 0x00,		// 72 padding
	0x00, 0x00, 0x00, 0x00,		// 76
	0x30, 0x00, 0x00, 0x00,		// 80 resource: high-res image data
	0x58, 0x00, 0x00, 0x00,		// 84           at offset 88
};

void GhSprayBlob_GoldenHeaderFor( int n, unsigned char *pOut )
{
	memcpy( pOut, g_GhSprayGoldenHeader, GH_SPRAY_GOLDEN_HEADER_BYTES );
	pOut[16] = (unsigned char)( n & 0xff );
	pOut[17] = (unsigned char)( ( n >> 8 ) & 0xff );
	pOut[18] = (unsigned char)( n & 0xff );
	pOut[19] = (unsigned char)( ( n >> 8 ) & 0xff );
}

// The side whose VTF is exactly nVTFBytes, or 0 when no legal side gives it.
static int GhSprayBlob_SideFor( unsigned int nVTFBytes )
{
	for ( int n = 8; n <= 256; n *= 2 )
	{
		if ( nVTFBytes == (unsigned int)( GH_SPRAY_GOLDEN_HEADER_BYTES + n * n * 4 ) )
			return n;
	}
	return 0;
}

GhSprayBlobResult GhSprayBlob_Check( const unsigned char *pBlob, int nBlob, unsigned int nPixelCRC,
									 unsigned char *pScratch, int nScratch )
{
	// 1. Size.
	if ( !pBlob || nBlob <= GH_SPRAY_BLOB_PREFIX || nBlob > GH_SPRAY_BLOB_LIMIT )
		return GH_BLOB_BAD_SIZE;

	// 2. Magic.
	if ( memcmp( pBlob, "GHS1", 4 ) != 0 )
		return GH_BLOB_BAD_MAGIC;

	// 3. The declared size is one of the six a VTF this mod writes can have.
	const unsigned int nDeclared = (unsigned int)pBlob[4] | ( (unsigned int)pBlob[5] << 8 ) |
								   ( (unsigned int)pBlob[6] << 16 ) | ( (unsigned int)pBlob[7] << 24 );
	const int n = GhSprayBlob_SideFor( nDeclared );
	if ( n == 0 )
		return GH_BLOB_BAD_DECLARED;

	// 4. Inflate into exactly the declared size. uncompress2 never writes past
	// nOut, so a stream that wants more (a bomb, or one byte too many) stops
	// there with Z_BUF_ERROR. It also reports how much input it used: a blob
	// with bytes after the end of its stream is refused too, because neither
	// the mod's writer nor ghserver's re-encode ever produces one.
	if ( !pScratch || nScratch < GH_SPRAY_BLOB_SCRATCH )
		return GH_BLOB_INFLATE;

	uLongf nOut = (uLongf)nDeclared;
	uLong nIn = (uLong)( nBlob - GH_SPRAY_BLOB_PREFIX );
	const uLong nStream = nIn;
	if ( uncompress2( pScratch, &nOut, pBlob + GH_SPRAY_BLOB_PREFIX, &nIn ) != Z_OK )
		return GH_BLOB_INFLATE;
	if ( nOut != (uLongf)nDeclared || nIn != nStream )
		return GH_BLOB_INFLATE;

	// 5. The header, byte for byte. Only the pixels are the sender's to choose.
	unsigned char golden[GH_SPRAY_GOLDEN_HEADER_BYTES];
	GhSprayBlob_GoldenHeaderFor( n, golden );
	if ( memcmp( pScratch, golden, GH_SPRAY_GOLDEN_HEADER_BYTES ) != 0 )
		return GH_BLOB_BAD_HEADER;

	// 6. The pixels hash to the identifier the sender announced. The VTF holds
	// BGRA and the sender hashed RGBA; the swizzle (GhSpray_SwizzleToBGRA in
	// client.dll) is its own inverse. Done a block at a time through a small
	// buffer, so the scratch keeps the VTF as it was inflated.
	const unsigned char *pPixels = pScratch + GH_SPRAY_GOLDEN_HEADER_BYTES;
	const int nPixelBytes = n * n * 4;
	unsigned char rgba[4096];
	uLong nCRC = crc32( 0L, Z_NULL, 0 );
	for ( int nDone = 0; nDone < nPixelBytes; )
	{
		int nChunk = nPixelBytes - nDone;
		if ( nChunk > (int)sizeof( rgba ) )
			nChunk = (int)sizeof( rgba );
		const unsigned char *pSrc = pPixels + nDone;
		for ( int i = 0; i < nChunk; i += 4 )
		{
			rgba[i + 0] = pSrc[i + 2];
			rgba[i + 1] = pSrc[i + 1];
			rgba[i + 2] = pSrc[i + 0];
			rgba[i + 3] = pSrc[i + 3];
		}
		nCRC = crc32( nCRC, rgba, (uInt)nChunk );
		nDone += nChunk;
	}
	if ( (unsigned int)nCRC != nPixelCRC )
		return GH_BLOB_BAD_CRC;

	return GH_BLOB_OK;
}

const char *GhSprayBlob_ResultName( GhSprayBlobResult eResult )
{
	switch ( eResult )
	{
	case GH_BLOB_OK:			return "ok";
	case GH_BLOB_BAD_SIZE:		return "bad-size";
	case GH_BLOB_BAD_MAGIC:		return "bad-magic";
	case GH_BLOB_BAD_DECLARED:	return "bad-declared-size";
	case GH_BLOB_INFLATE:		return "inflate";
	case GH_BLOB_BAD_HEADER:	return "bad-header";
	case GH_BLOB_BAD_CRC:		return "bad-pixel-crc";
	}
	return "unknown";
}

static bool GhSprayBlob_IsLowerHex( char c )
{
	return ( c >= '0' && c <= '9' ) || ( c >= 'a' && c <= 'f' );
}

bool GhSprayBlob_IsRemoteFileName( const char *pszFile )
{
	// gh_ + 8 hex + _ + 8 hex + .ghs or .vtf = 24 characters, and not one more.
	if ( !pszFile )
		return false;
	for ( int i = 0; i < 24; i++ )
	{
		if ( !pszFile[i] )
			return false;
	}
	if ( pszFile[24] != 0 )
		return false;

	if ( pszFile[0] != 'g' || pszFile[1] != 'h' || pszFile[2] != '_' || pszFile[11] != '_' )
		return false;
	for ( int i = 0; i < 8; i++ )
	{
		if ( !GhSprayBlob_IsLowerHex( pszFile[3 + i] ) || !GhSprayBlob_IsLowerHex( pszFile[12 + i] ) )
			return false;
	}
	const char *pszExt = pszFile + 20;
	return memcmp( pszExt, ".ghs", 4 ) == 0 || memcmp( pszExt, ".vtf", 4 ) == 0;
}
