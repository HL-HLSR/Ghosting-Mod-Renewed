//========= Ghosting Mod ==================================================//
//
// Purpose: The check a stranger's spray blob has to pass before server.dll
//			writes it to disk, and the remote spray cache's file names.
//
// Pure: standard C, the zlib that client.dll and server.dll compile from
// source (sp/src/thirdparty/zlib-1.3.2, Z_PREFIX), and nothing from tier0,
// tier1 or windows.h, so tools/online_lab/spray_blob_tests.cpp builds it as
// it is. Not compiled with the precompiled header.
//
// The blob is what client.dll's GhSpray_WriteBlob produces: "GHS1", the VTF's
// size as a little-endian uint32, then the VTF deflated. The VTF is one frame,
// no mips, BGRA8888, n x n with n a power of two from 8 to 256: an 88 byte
// header, then the pixels. ghserver (src/wire/spray.js, validate) applies the
// same checks in the same order before it relays a blob; client.dll still runs
// its own against its own writer (GhSpray_BuildRemote) as a second line.
//
//=========================================================================//

#ifndef GH_SPRAY_BLOB_H
#define GH_SPRAY_BLOB_H
#ifdef _WIN32
#pragma once
#endif

// "GHS1" + uint32-LE declared VTF size. The deflate stream follows.
#define GH_SPRAY_BLOB_PREFIX			8

// The largest blob accepted: MAX_SPRAY_BYTES on the host, GH_SPRAY_MAX_BYTES in
// server.dll and GH_SPRAY_MAX_BLOB_BYTES in client.dll are the same number.
#define GH_SPRAY_BLOB_LIMIT				163840

// The VTF header GhSpray_BuildVTF writes (version 7.4 with a resource table).
#define GH_SPRAY_GOLDEN_HEADER_BYTES	88

// The room GhSprayBlob_Check needs: the largest legal VTF, 256 x 256.
#define GH_SPRAY_BLOB_SCRATCH			( GH_SPRAY_GOLDEN_HEADER_BYTES + 256 * 256 * 4 )

// Other players' sprays, kept apart from the player's own gh_<crc>.* files and
// the stock spray.vtf. server.dll writes the .ghs here, client.dll the .vtf
// built from it, and client.dll empties it once at startup.
#define GH_SPRAY_REMOTE_DIR				"materials/vgui/logos/remote"
#define GH_SPRAY_REMOTE_MATERIAL_DIR	"vgui/logos/remote"

// One code per check, in the order the checks run.
enum GhSprayBlobResult
{
	GH_BLOB_OK,
	GH_BLOB_BAD_SIZE,		// blob not within (8, GH_SPRAY_BLOB_LIMIT]
	GH_BLOB_BAD_MAGIC,		// not "GHS1"
	GH_BLOB_BAD_DECLARED,	// declared size is not 88 + n*n*4 for a legal n
	GH_BLOB_INFLATE,		// the stream does not inflate to exactly the declared size
	GH_BLOB_BAD_HEADER,		// the VTF header is not the golden header for n
	GH_BLOB_BAD_CRC			// the swizzled pixels do not hash to the announced CRC
};

// The header GhSpray_BuildVTF writes, stored with n = 8 at offsets 16 and 18
// (width and height, uint16 LE); every other byte is the same for every size.
// The bytes are ghserver's GOLDEN_VTF_HEADER (src/wire/spray.js). client.dll
// checks this against its own writer before it accepts any remote spray.
extern const unsigned char g_GhSprayGoldenHeader[GH_SPRAY_GOLDEN_HEADER_BYTES];

// The golden header for side n: g_GhSprayGoldenHeader with n patched in.
void GhSprayBlob_GoldenHeaderFor( int n, unsigned char *pOut );

//-----------------------------------------------------------------------------
// Is this blob a spray this mod could have made, showing the picture whose
// RGBA pixels hash (CRC-32) to nPixelCRC? The checks, in order:
//   1. nBlob is within (8, GH_SPRAY_BLOB_LIMIT];
//   2. the magic is "GHS1";
//   3. the declared size is 88 + n*n*4 for n in {8, 16, 32, 64, 128, 256};
//   4. the stream inflates into exactly the declared size, consuming every
//      byte of the blob - a stream that wants more room, ends early, or has
//      bytes after it is refused;
//   5. the 88 byte header equals the golden header for n;
//   6. crc32 of the pixels, swizzled back from BGRA to RGBA, is nPixelCRC.
//
// pScratch must hold at least GH_SPRAY_BLOB_SCRATCH bytes; anything less
// (or NULL) is refused as GH_BLOB_INFLATE before a byte is written. Nothing
// is written at or past the declared size. On GH_BLOB_OK the scratch holds
// the inflated VTF; otherwise its first bytes are unspecified.
//-----------------------------------------------------------------------------
GhSprayBlobResult GhSprayBlob_Check( const unsigned char *pBlob, int nBlob, unsigned int nPixelCRC,
									 unsigned char *pScratch, int nScratch );

// A short fixed name for a result code, for log lines.
const char *GhSprayBlob_ResultName( GhSprayBlobResult eResult );

//-----------------------------------------------------------------------------
// True only for a bare remote spray file name, exactly
// gh_[0-9a-f]{8}_[0-9a-f]{8}.(ghs|vtf): lower case, no directory part. The
// player's own gh_<crc>.* and the stock spray.vtf never match, which is what
// makes it safe to delete whatever does.
//-----------------------------------------------------------------------------
bool GhSprayBlob_IsRemoteFileName( const char *pszFile );

#endif // GH_SPRAY_BLOB_H
