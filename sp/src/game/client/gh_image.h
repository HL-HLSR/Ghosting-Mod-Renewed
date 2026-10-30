//========= Ghosting Mod ==================================================//
//
// Purpose: Decode an image file the player picked off their own disk into
//			plain RGBA8888, inside the game process.
//
// Why this exists at all: every other picture in this mod (7TV emotes, Twitch
// badges) is decoded by the HLSR launcher and arrives as raw pixels over the
// named pipe. Sprays deliberately do not work that way - a spray has to work
// in singleplayer with no launcher running, so the decoding has to happen
// here.
//
// Formats, and what each one costs:
//   - PNG needs a decoder but no new library. zlib 1.3.2 is compiled from
//     sp/src/thirdparty/zlib-1.3.2 with Z_PREFIX (client_base.vpc), so PNG is
//     chunk walking, one uncompress() call and un-filtering. That is the bulk
//     of gh_image.cpp.
//   - BMP and TGA are about a hundred lines each and depend on nothing.
//   - JPEG is the one format with no answer here. There is no libjpeg binary
//     in the tree (public/jpeglib/*.h are orphan headers with nothing behind
//     them) and no stb_image. Loading one reports a readable error rather
//     than failing silently.
//
// bitmap.lib is deliberately left alone even though it ships a TGA loader, a
// PSD loader, ImageLoader::ConvertImageFormat and ResampleRGBA8888. Those
// objects reference ImageLoader::ConvertToDXT, which needs the ATI_Compress
// codec classes, and no ATI_Compress library exists in sp/src/lib/public -
// dumpbin shows them as unresolved externals. Reaching into it for a byte
// swap and a box filter would drag that chain into the link, so both are
// written out by hand below.
//
//=========================================================================//

#ifndef GH_IMAGE_H
#define GH_IMAGE_H
#ifdef _WIN32
#pragma once
#endif

#include "tier1/utlmemory.h"

// Largest source file we will even read off disk. A spray is a small picture;
// anything past this is either a mistake or someone probing for a way to make
// the game allocate.
#define GH_IMAGE_MAX_FILE_BYTES		( 16 * 1024 * 1024 )

// Largest decoded image we will hand back, per side. Guards the pixel
// allocation independently of the file size, since a tiny compressed file can
// describe an enormous canvas.
#define GH_IMAGE_MAX_DIMENSION		4096

//-----------------------------------------------------------------------------
// Decodes pszFullPath into tightly packed RGBA8888, top row first.
//
// The format is chosen by sniffing the leading bytes, not by the extension -
// a .png that is really a .bmp still loads, and a file named .png that is
// nothing at all is rejected by content rather than by name.
//
// On failure returns false and writes a one-line reason into pszErr, which is
// meant to be shown to the player verbatim.
//-----------------------------------------------------------------------------
bool GhImage_LoadRGBA( const char *pszFullPath, CUtlMemory< unsigned char > &outRGBA,
					   int &nWide, int &nTall, char *pszErr, int nErrLen );

//-----------------------------------------------------------------------------
// Same, from bytes already in memory. This is the path a spray arriving from
// the ghost server will take, where there is no file to name.
//-----------------------------------------------------------------------------
bool GhImage_LoadRGBAFromMemory( const unsigned char *pBytes, int nBytes,
								 CUtlMemory< unsigned char > &outRGBA,
								 int &nWide, int &nTall, char *pszErr, int nErrLen );

//-----------------------------------------------------------------------------
// Box-filter resample of an RGBA8888 image. Colour is averaged weighted by
// alpha, so the RGB of transparent texels cannot darken the edges; input and
// output are both straight (not premultiplied) alpha, which is what the source
// pixels are and what the material system wants back.
//-----------------------------------------------------------------------------
void GhImage_ResampleRGBA( const unsigned char *pSrc, int nSrcWide, int nSrcTall,
						   unsigned char *pDst, int nDstWide, int nDstTall );

//-----------------------------------------------------------------------------
// Rounds n down to a power of two, clamped into [nMin, nMax]. Textures the
// material system will accept have power-of-two sides; picking the power at
// or below the requested size keeps a spray from being upscaled into blur.
//-----------------------------------------------------------------------------
int GhImage_PowerOfTwoAtMost( int n, int nMin, int nMax );

#endif // GH_IMAGE_H
