//========= Ghosting Mod ==================================================//
//
// Purpose: PNG / BMP / TGA -> RGBA8888, decoded inside client.dll.
//
// See gh_image.h for why the launcher cannot do this job. The short version
// is that a spray has to work in singleplayer with nothing else running.
//
// Every decoder here is hand written and depends on nothing but zlib, which
// client_base.vpc compiles from source, and only for PNG. bitmap.lib is deliberately
// left alone even though it ships a TGA loader: its objects reference
// ImageLoader::ConvertToDXT, which needs the ATI_Compress codec classes, and
// no ATI_Compress library exists in sp/src/lib/public. Pulling TGA out of it
// would drag that unresolved chain into the link for the sake of a hundred
// lines we can just write.
//
//=========================================================================//

#include "cbase.h"
#include "gh_image.h"
#include "filesystem.h"

// The picture lives wherever the player keeps their pictures, which is
// outside every search path the game has, so it is opened through Win32.
// Same pragma dance as gh_presence.cpp: windows.h and the Source headers
// disagree about a handful of macros.
#pragma warning(push)
#pragma warning(disable: 4005)
#ifdef WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#pragma warning(pop)

//-----------------------------------------------------------------------------
// zlib, compiled from source (sp/src/thirdparty/zlib-1.3.2, the "zlib" folder of
// client_base.vpc) with Z_PREFIX, so uncompress() below links to z_uncompress.
// One uncompress() call is the entire surface PNG needs.
//-----------------------------------------------------------------------------
#include "zlib.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// Big-endian readers. PNG is big endian throughout; BMP and TGA are little
// endian, which is why they read their fields separately below.
//-----------------------------------------------------------------------------
static inline unsigned int GhImage_BE32( const unsigned char *p )
{
	return ( (unsigned int)p[0] << 24 ) | ( (unsigned int)p[1] << 16 ) |
		   ( (unsigned int)p[2] << 8 ) | (unsigned int)p[3];
}

static inline unsigned int GhImage_LE32( const unsigned char *p )
{
	return (unsigned int)p[0] | ( (unsigned int)p[1] << 8 ) |
		   ( (unsigned int)p[2] << 16 ) | ( (unsigned int)p[3] << 24 );
}

static inline unsigned short GhImage_LE16( const unsigned char *p )
{
	return (unsigned short)( (unsigned int)p[0] | ( (unsigned int)p[1] << 8 ) );
}

static void GhImage_Fail( char *pszErr, int nErrLen, const char *pszWhy )
{
	if ( pszErr && nErrLen > 0 )
		Q_strncpy( pszErr, pszWhy, nErrLen );
}

//-----------------------------------------------------------------------------
// Dimensions are checked before anything is allocated. A few hundred bytes of
// header can otherwise ask for gigabytes.
//-----------------------------------------------------------------------------
static bool GhImage_DimsSane( int nWide, int nTall, char *pszErr, int nErrLen )
{
	if ( nWide <= 0 || nTall <= 0 )
	{
		GhImage_Fail( pszErr, nErrLen, "image has no pixels" );
		return false;
	}

	if ( nWide > GH_IMAGE_MAX_DIMENSION || nTall > GH_IMAGE_MAX_DIMENSION )
	{
		GhImage_Fail( pszErr, nErrLen, "image is larger than 4096 pixels on a side" );
		return false;
	}

	return true;
}


//=============================================================================
// PNG
//=============================================================================

//-----------------------------------------------------------------------------
// Paeth predictor, straight from the PNG specification. Kept verbatim rather
// than "optimised" because every filter bug looks like a plausible image.
//-----------------------------------------------------------------------------
static inline unsigned char GhPng_Paeth( int a, int b, int c )
{
	const int p = a + b - c;
	const int pa = abs( p - a );
	const int pb = abs( p - b );
	const int pc = abs( p - c );

	if ( pa <= pb && pa <= pc )
		return (unsigned char)a;
	if ( pb <= pc )
		return (unsigned char)b;
	return (unsigned char)c;
}

//-----------------------------------------------------------------------------
// Undo the per-scanline filter in place. pRaw holds height rows, each one a
// filter byte followed by nRowBytes of data. nBpp is the byte distance to the
// pixel on the left, which the spec rounds up to 1 for sub-byte depths.
//-----------------------------------------------------------------------------
static bool GhPng_Unfilter( unsigned char *pRaw, int nRowBytes, int nTall, int nBpp )
{
	unsigned char *pPrev = NULL;
	unsigned char *pCur = pRaw;

	for ( int y = 0; y < nTall; y++ )
	{
		const unsigned char nFilter = pCur[0];
		unsigned char *pRow = pCur + 1;

		switch ( nFilter )
		{
		case 0:		// None
			break;

		case 1:		// Sub
			for ( int i = nBpp; i < nRowBytes; i++ )
				pRow[i] = (unsigned char)( pRow[i] + pRow[i - nBpp] );
			break;

		case 2:		// Up
			if ( pPrev )
			{
				for ( int i = 0; i < nRowBytes; i++ )
					pRow[i] = (unsigned char)( pRow[i] + pPrev[i] );
			}
			break;

		case 3:		// Average
			for ( int i = 0; i < nRowBytes; i++ )
			{
				const int nLeft = ( i >= nBpp ) ? pRow[i - nBpp] : 0;
				const int nUp = pPrev ? pPrev[i] : 0;
				pRow[i] = (unsigned char)( pRow[i] + ( ( nLeft + nUp ) >> 1 ) );
			}
			break;

		case 4:		// Paeth
			for ( int i = 0; i < nRowBytes; i++ )
			{
				const int nLeft = ( i >= nBpp ) ? pRow[i - nBpp] : 0;
				const int nUp = pPrev ? pPrev[i] : 0;
				const int nUpLeft = ( pPrev && i >= nBpp ) ? pPrev[i - nBpp] : 0;
				pRow[i] = (unsigned char)( pRow[i] + GhPng_Paeth( nLeft, nUp, nUpLeft ) );
			}
			break;

		default:
			return false;
		}

		pPrev = pRow;
		pCur += nRowBytes + 1;
	}

	return true;
}

//-----------------------------------------------------------------------------
// Pulls one sample out of a row for bit depths below 8. Only palette and
// greyscale images use these, and only there does the spec allow them.
//-----------------------------------------------------------------------------
static inline unsigned int GhPng_SubByteSample( const unsigned char *pRow, int nIndex, int nBitDepth )
{
	const int nPerByte = 8 / nBitDepth;
	const unsigned char nByte = pRow[nIndex / nPerByte];
	const int nShift = 8 - nBitDepth * ( ( nIndex % nPerByte ) + 1 );
	const unsigned int nMask = ( 1u << nBitDepth ) - 1u;
	return ( nByte >> nShift ) & nMask;
}

static bool GhPng_Decode( const unsigned char *pBytes, int nBytes,
						  CUtlMemory< unsigned char > &outRGBA,
						  int &nWide, int &nTall, char *pszErr, int nErrLen )
{
	if ( nBytes < 8 + 25 )
	{
		GhImage_Fail( pszErr, nErrLen, "PNG file is truncated" );
		return false;
	}

	int nOfs = 8;		// past the signature, which the caller matched

	int nBitDepth = 0, nColorType = 0, nInterlace = 0;
	bool bHaveIHDR = false;

	unsigned char pPalette[256 * 3];
	int nPaletteEntries = 0;
	unsigned char pPaletteAlpha[256];
	Q_memset( pPaletteAlpha, 255, sizeof( pPaletteAlpha ) );

	// Single transparent colour for the non-palette types. Stored at the
	// image's own bit depth and compared before the depth is scaled down.
	bool bHaveColorKey = false;
	unsigned int nKeyR = 0, nKeyG = 0, nKeyB = 0;

	CUtlMemory< unsigned char > idat;
	int nIdatUsed = 0;

	while ( nOfs + 8 <= nBytes )
	{
		const unsigned int nLen = GhImage_BE32( pBytes + nOfs );
		const unsigned char *pType = pBytes + nOfs + 4;

		// Length is bounded by the spec at 2^31-1, but the real bound is the
		// file: reject anything claiming to run past the end before it is
		// used as a size.
		if ( nLen > (unsigned int)nBytes || nOfs + 8 + (int)nLen + 4 > nBytes )
		{
			GhImage_Fail( pszErr, nErrLen, "PNG chunk runs past the end of the file" );
			return false;
		}

		const unsigned char *pData = pBytes + nOfs + 8;

		if ( !Q_memcmp( pType, "IHDR", 4 ) )
		{
			if ( nLen != 13 )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG header is malformed" );
				return false;
			}

			nWide = (int)GhImage_BE32( pData );
			nTall = (int)GhImage_BE32( pData + 4 );
			nBitDepth = pData[8];
			nColorType = pData[9];
			nInterlace = pData[12];

			if ( !GhImage_DimsSane( nWide, nTall, pszErr, nErrLen ) )
				return false;

			if ( pData[10] != 0 || pData[11] != 0 )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG uses a compression or filter method this build does not know" );
				return false;
			}

			if ( nInterlace != 0 )
			{
				// Adam7 is a different unfiltering pass over seven sub images.
				// Almost nothing writes it, so it is refused out loud rather
				// than half implemented.
				GhImage_Fail( pszErr, nErrLen, "interlaced PNG is not supported - re-save without interlacing" );
				return false;
			}

			if ( nBitDepth != 1 && nBitDepth != 2 && nBitDepth != 4 && nBitDepth != 8 && nBitDepth != 16 )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG bit depth is not one the spec allows" );
				return false;
			}

			if ( nColorType != 0 && nColorType != 2 && nColorType != 3 && nColorType != 4 && nColorType != 6 )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG colour type is not one the spec allows" );
				return false;
			}

			if ( nColorType == 3 && nBitDepth == 16 )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG palette cannot be 16 bit" );
				return false;
			}

			if ( nColorType != 0 && nColorType != 3 && nBitDepth < 8 )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG colour type requires at least 8 bits per sample" );
				return false;
			}

			bHaveIHDR = true;
		}
		else if ( !Q_memcmp( pType, "PLTE", 4 ) )
		{
			if ( nLen % 3 != 0 || nLen > 256 * 3 )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG palette is malformed" );
				return false;
			}
			nPaletteEntries = (int)( nLen / 3 );
			Q_memcpy( pPalette, pData, nLen );
		}
		else if ( !Q_memcmp( pType, "tRNS", 4 ) )
		{
			if ( nColorType == 3 )
			{
				const int nCopy = ( (int)nLen < 256 ) ? (int)nLen : 256;
				Q_memcpy( pPaletteAlpha, pData, nCopy );
			}
			else if ( nColorType == 0 && nLen >= 2 )
			{
				bHaveColorKey = true;
				nKeyR = nKeyG = nKeyB = ( ( (unsigned int)pData[0] << 8 ) | pData[1] );
			}
			else if ( nColorType == 2 && nLen >= 6 )
			{
				bHaveColorKey = true;
				nKeyR = ( ( (unsigned int)pData[0] << 8 ) | pData[1] );
				nKeyG = ( ( (unsigned int)pData[2] << 8 ) | pData[3] );
				nKeyB = ( ( (unsigned int)pData[4] << 8 ) | pData[5] );
			}
		}
		else if ( !Q_memcmp( pType, "IDAT", 4 ) )
		{
			if ( !bHaveIHDR )
			{
				GhImage_Fail( pszErr, nErrLen, "PNG pixel data appears before its header" );
				return false;
			}

			// IDAT is one zlib stream that the encoder was free to split at
			// any byte, so the pieces are glued back together before a single
			// uncompress() call rather than streamed.
			if ( idat.Count() < nIdatUsed + (int)nLen )
				idat.Grow( nIdatUsed + (int)nLen - idat.Count() );
			Q_memcpy( idat.Base() + nIdatUsed, pData, nLen );
			nIdatUsed += (int)nLen;
		}
		else if ( !Q_memcmp( pType, "IEND", 4 ) )
		{
			break;
		}

		nOfs += 8 + (int)nLen + 4;		// length + type + data + CRC
	}

	if ( !bHaveIHDR || nIdatUsed == 0 )
	{
		GhImage_Fail( pszErr, nErrLen, "PNG has no pixel data" );
		return false;
	}

	if ( nColorType == 3 && nPaletteEntries == 0 )
	{
		GhImage_Fail( pszErr, nErrLen, "PNG is paletted but carries no palette" );
		return false;
	}

	// Channels per pixel as stored, before anything is expanded to RGBA.
	int nChannels = 1;
	switch ( nColorType )
	{
	case 0:	nChannels = 1; break;		// grey
	case 2:	nChannels = 3; break;		// RGB
	case 3:	nChannels = 1; break;		// palette index
	case 4:	nChannels = 2; break;		// grey + alpha
	case 6:	nChannels = 4; break;		// RGBA
	}

	// Row length rounds up: sub-byte depths pack several samples per byte and
	// pad the tail of each scanline.
	const int nRowBits = nWide * nChannels * nBitDepth;
	const int nRowBytes = ( nRowBits + 7 ) / 8;
	const int nRawBytes = ( nRowBytes + 1 ) * nTall;

	CUtlMemory< unsigned char > raw;
	raw.EnsureCapacity( nRawBytes );

	unsigned long nOut = (unsigned long)nRawBytes;
	const int nZ = uncompress( raw.Base(), &nOut, idat.Base(), (unsigned long)nIdatUsed );
	if ( nZ != Z_OK || (int)nOut != nRawBytes )
	{
		GhImage_Fail( pszErr, nErrLen, "PNG pixel data is corrupt" );
		return false;
	}

	// Filter distance is in bytes and never less than one.
	const int nFilterBpp = ( nChannels * nBitDepth + 7 ) / 8;
	if ( !GhPng_Unfilter( raw.Base(), nRowBytes, nTall, nFilterBpp ) )
	{
		GhImage_Fail( pszErr, nErrLen, "PNG uses an unknown scanline filter" );
		return false;
	}

	outRGBA.EnsureCapacity( nWide * nTall * 4 );
	unsigned char *pDst = outRGBA.Base();

	// 16 bit samples are dropped to 8 by keeping the high byte. That is what
	// the spec calls the correct simple reduction, and a spray has no use for
	// the extra precision.
	const int nSampleStride = ( nBitDepth == 16 ) ? 2 : 1;

	for ( int y = 0; y < nTall; y++ )
	{
		const unsigned char *pRow = raw.Base() + y * ( nRowBytes + 1 ) + 1;

		for ( int x = 0; x < nWide; x++ )
		{
			unsigned char r = 0, g = 0, b = 0, a = 255;

			if ( nBitDepth < 8 )
			{
				// Only greyscale and palette reach here.
				const unsigned int nRawSample = GhPng_SubByteSample( pRow, x, nBitDepth );

				if ( nColorType == 3 )
				{
					const int nIdx = ( (int)nRawSample < nPaletteEntries ) ? (int)nRawSample : 0;
					r = pPalette[nIdx * 3 + 0];
					g = pPalette[nIdx * 3 + 1];
					b = pPalette[nIdx * 3 + 2];
					a = pPaletteAlpha[nIdx];
				}
				else
				{
					// Scale the narrow range up so 1-bit black/white really
					// lands on 0 and 255 instead of 0 and 1.
					const unsigned int nMax = ( 1u << nBitDepth ) - 1u;
					r = g = b = (unsigned char)( ( nRawSample * 255u ) / nMax );
					if ( bHaveColorKey && nRawSample == nKeyR )
						a = 0;
				}
			}
			else
			{
				const unsigned char *pPix = pRow + x * nChannels * nSampleStride;

				switch ( nColorType )
				{
				case 0:		// grey
					r = g = b = pPix[0];
					if ( bHaveColorKey )
					{
						const unsigned int nSample = ( nBitDepth == 16 )
							? ( ( (unsigned int)pPix[0] << 8 ) | pPix[1] ) : pPix[0];
						if ( nSample == nKeyR )
							a = 0;
					}
					break;

				case 2:		// RGB
					r = pPix[0];
					g = pPix[nSampleStride];
					b = pPix[nSampleStride * 2];
					if ( bHaveColorKey )
					{
						unsigned int sr, sg, sb;
						if ( nBitDepth == 16 )
						{
							sr = ( (unsigned int)pPix[0] << 8 ) | pPix[1];
							sg = ( (unsigned int)pPix[2] << 8 ) | pPix[3];
							sb = ( (unsigned int)pPix[4] << 8 ) | pPix[5];
						}
						else
						{
							sr = pPix[0]; sg = pPix[1]; sb = pPix[2];
						}
						if ( sr == nKeyR && sg == nKeyG && sb == nKeyB )
							a = 0;
					}
					break;

				case 3:		// palette, 8 bit index
					{
						const int nIdx = ( pPix[0] < nPaletteEntries ) ? pPix[0] : 0;
						r = pPalette[nIdx * 3 + 0];
						g = pPalette[nIdx * 3 + 1];
						b = pPalette[nIdx * 3 + 2];
						a = pPaletteAlpha[nIdx];
					}
					break;

				case 4:		// grey + alpha
					r = g = b = pPix[0];
					a = pPix[nSampleStride];
					break;

				case 6:		// RGBA
					r = pPix[0];
					g = pPix[nSampleStride];
					b = pPix[nSampleStride * 2];
					a = pPix[nSampleStride * 3];
					break;
				}
			}

			*pDst++ = r;
			*pDst++ = g;
			*pDst++ = b;
			*pDst++ = a;
		}
	}

	return true;
}


//=============================================================================
// BMP - uncompressed 24 and 32 bit, plus 8 bit palette. Everything Paint and
// a screenshot will ever hand us.
//=============================================================================

static bool GhBmp_Decode( const unsigned char *pBytes, int nBytes,
						  CUtlMemory< unsigned char > &outRGBA,
						  int &nWide, int &nTall, char *pszErr, int nErrLen )
{
	if ( nBytes < 54 )
	{
		GhImage_Fail( pszErr, nErrLen, "BMP file is truncated" );
		return false;
	}

	const unsigned int nPixelOfs = GhImage_LE32( pBytes + 10 );
	const unsigned int nDibSize = GhImage_LE32( pBytes + 14 );

	if ( nDibSize < 40 || nDibSize > (unsigned int)nBytes - 14 )
	{
		GhImage_Fail( pszErr, nErrLen, "BMP header is malformed or uses an old OS/2 layout" );
		return false;
	}

	const int nSrcWide = (int)GhImage_LE32( pBytes + 18 );
	const int nSrcTallRaw = (int)GhImage_LE32( pBytes + 22 );
	const unsigned short nBpp = GhImage_LE16( pBytes + 28 );
	const unsigned int nCompression = GhImage_LE32( pBytes + 30 );

	// A negative height means the rows are already stored top down.
	const bool bTopDown = ( nSrcTallRaw < 0 );
	if ( nSrcTallRaw < -GH_IMAGE_MAX_DIMENSION || nSrcTallRaw > GH_IMAGE_MAX_DIMENSION )
	{
		GhImage_Fail( pszErr, nErrLen, "BMP height is outside the supported range" );
		return false;
	}
	const int nSrcTall = bTopDown ? -nSrcTallRaw : nSrcTallRaw;

	nWide = nSrcWide;
	nTall = nSrcTall;
	if ( !GhImage_DimsSane( nWide, nTall, pszErr, nErrLen ) )
		return false;

	// 3 is BI_BITFIELDS, which for our purposes is still uncompressed - the
	// masks only matter for 16 bit, which we do not accept anyway.
	if ( nCompression != 0 && nCompression != 3 )
	{
		GhImage_Fail( pszErr, nErrLen, "compressed BMP is not supported - re-save as an uncompressed BMP or a PNG" );
		return false;
	}

	if ( nBpp != 8 && nBpp != 24 && nBpp != 32 )
	{
		GhImage_Fail( pszErr, nErrLen, "BMP must be 8, 24 or 32 bits per pixel" );
		return false;
	}

	// The palette sits between the DIB header and the pixels.
	const unsigned char *pPalette = pBytes + 14 + nDibSize;
	int nPaletteEntries = (int)GhImage_LE32( pBytes + 46 );
	if ( nBpp == 8 )
	{
		if ( nPaletteEntries <= 0 || nPaletteEntries > 256 )
			nPaletteEntries = 256;
		if ( (unsigned int)nPaletteEntries > ( (unsigned int)nBytes - 14 - nDibSize ) / 4 )
		{
			GhImage_Fail( pszErr, nErrLen, "BMP palette runs past the end of the file" );
			return false;
		}
	}

	// Rows are padded out to a four byte boundary.
	const int nSrcStride = ( ( nSrcWide * nBpp + 31 ) / 32 ) * 4;

	// The offset is bounded on its own first.
	//
	// It comes straight out of the header and nothing else constrains it, so
	// the combined check below could be talked out of firing: dimensions are
	// capped at 4096, which keeps the second term small, and an offset near
	// 2^32 then wraps the sum back under nBytes. The check passed and the
	// pointer built from it did not point at the file.
	if ( nPixelOfs >= (unsigned int)nBytes )
	{
		GhImage_Fail( pszErr, nErrLen, "BMP pixel data starts past the end of the file" );
		return false;
	}
	if ( (unsigned int)( nSrcStride * nSrcTall ) > (unsigned int)nBytes - nPixelOfs )
	{
		GhImage_Fail( pszErr, nErrLen, "BMP pixel data runs past the end of the file" );
		return false;
	}

	outRGBA.EnsureCapacity( nWide * nTall * 4 );

	for ( int y = 0; y < nTall; y++ )
	{
		const int nSrcRow = bTopDown ? y : ( nTall - 1 - y );
		const unsigned char *pSrc = pBytes + nPixelOfs + nSrcRow * nSrcStride;
		unsigned char *pDst = outRGBA.Base() + y * nWide * 4;

		for ( int x = 0; x < nWide; x++ )
		{
			if ( nBpp == 8 )
			{
				const int nIdx = ( pSrc[x] < nPaletteEntries ) ? pSrc[x] : 0;
				pDst[0] = pPalette[nIdx * 4 + 2];		// palette entries are BGRA
				pDst[1] = pPalette[nIdx * 4 + 1];
				pDst[2] = pPalette[nIdx * 4 + 0];
				pDst[3] = 255;
			}
			else
			{
				const unsigned char *pPix = pSrc + x * ( nBpp / 8 );
				pDst[0] = pPix[2];						// BGR(A) on disk
				pDst[1] = pPix[1];
				pDst[2] = pPix[0];
				// A 32 bit BMP with an all-zero alpha channel is extremely
				// common - plenty of tools leave the fourth byte unwritten.
				// Trusting it would make the whole spray invisible, so the
				// row is taken as opaque unless something in the file says
				// otherwise. The pass below fixes that up.
				pDst[3] = ( nBpp == 32 ) ? pPix[3] : 255;
			}
			pDst += 4;
		}
	}

	if ( nBpp == 32 )
	{
		bool bAnyAlpha = false;
		const int nPixels = nWide * nTall;
		for ( int i = 0; i < nPixels; i++ )
		{
			if ( outRGBA.Base()[i * 4 + 3] != 0 )
			{
				bAnyAlpha = true;
				break;
			}
		}

		if ( !bAnyAlpha )
		{
			for ( int i = 0; i < nPixels; i++ )
				outRGBA.Base()[i * 4 + 3] = 255;
		}
	}

	return true;
}


//=============================================================================
// TGA - uncompressed and RLE, 24 and 32 bit truecolour plus 8 bit greyscale.
//=============================================================================

static bool GhTga_Decode( const unsigned char *pBytes, int nBytes,
						  CUtlMemory< unsigned char > &outRGBA,
						  int &nWide, int &nTall, char *pszErr, int nErrLen )
{
	if ( nBytes < 18 )
	{
		GhImage_Fail( pszErr, nErrLen, "TGA file is truncated" );
		return false;
	}

	const int nIdLen = pBytes[0];
	const int nColorMapType = pBytes[1];
	const int nImageType = pBytes[2];
	nWide = GhImage_LE16( pBytes + 12 );
	nTall = GhImage_LE16( pBytes + 14 );
	const int nBpp = pBytes[16];
	const int nDescriptor = pBytes[17];

	if ( !GhImage_DimsSane( nWide, nTall, pszErr, nErrLen ) )
		return false;

	if ( nColorMapType != 0 )
	{
		GhImage_Fail( pszErr, nErrLen, "colour-mapped TGA is not supported - re-save as 24 or 32 bit" );
		return false;
	}

	// 2 = truecolour, 3 = greyscale, 10 = RLE truecolour, 11 = RLE greyscale.
	const bool bRLE = ( nImageType == 10 || nImageType == 11 );
	const bool bGrey = ( nImageType == 3 || nImageType == 11 );
	if ( nImageType != 2 && nImageType != 3 && !bRLE )
	{
		GhImage_Fail( pszErr, nErrLen, "TGA image type is not supported" );
		return false;
	}

	// Per type, not one list for all: greyscale is 8 bpp only and truecolour 24
	// or 32 only. A truecolour file claiming 8 bpp made the BGR reads below run
	// two bytes past each pixel - and past the end of the file buffer at EOF.
	if ( bGrey ? ( nBpp != 8 ) : ( nBpp != 24 && nBpp != 32 ) )
	{
		GhImage_Fail( pszErr, nErrLen, bGrey ? "greyscale TGA must be 8 bits per pixel"
											 : "truecolour TGA must be 24 or 32 bits per pixel" );
		return false;
	}

	// Bit 5 of the descriptor set means the first row on disk is the top row.
	const bool bTopDown = ( nDescriptor & 0x20 ) != 0;
	const int nBytesPerPixel = nBpp / 8;

	int nOfs = 18 + nIdLen;
	if ( nOfs > nBytes )
	{
		GhImage_Fail( pszErr, nErrLen, "TGA file is truncated" );
		return false;
	}

	outRGBA.EnsureCapacity( nWide * nTall * 4 );

	// Decoded into a top-down scratch buffer first, then flipped if needed;
	// RLE packets are allowed to run across row boundaries, so decoding
	// row-by-row into their final place is not safe.
	CUtlMemory< unsigned char > scratch;
	scratch.EnsureCapacity( nWide * nTall * 4 );

	const int nPixels = nWide * nTall;
	int nDone = 0;
	unsigned char *pDst = scratch.Base();

	while ( nDone < nPixels )
	{
		int nRun = 1;
		bool bRepeat = false;

		if ( bRLE )
		{
			if ( nOfs >= nBytes )
			{
				GhImage_Fail( pszErr, nErrLen, "TGA pixel data is truncated" );
				return false;
			}
			const unsigned char nPacket = pBytes[nOfs++];
			bRepeat = ( nPacket & 0x80 ) != 0;
			nRun = ( nPacket & 0x7F ) + 1;

			if ( nDone + nRun > nPixels )
			{
				GhImage_Fail( pszErr, nErrLen, "TGA run length runs past the end of the image" );
				return false;
			}
		}

		const int nNeed = bRepeat ? nBytesPerPixel : nRun * nBytesPerPixel;
		if ( nOfs + nNeed > nBytes )
		{
			GhImage_Fail( pszErr, nErrLen, "TGA pixel data is truncated" );
			return false;
		}

		for ( int i = 0; i < nRun; i++ )
		{
			const unsigned char *pPix = pBytes + nOfs + ( bRepeat ? 0 : i * nBytesPerPixel );

			if ( bGrey )
			{
				pDst[0] = pDst[1] = pDst[2] = pPix[0];
				pDst[3] = 255;
			}
			else
			{
				pDst[0] = pPix[2];		// BGR(A) on disk
				pDst[1] = pPix[1];
				pDst[2] = pPix[0];
				pDst[3] = ( nBpp == 32 ) ? pPix[3] : 255;
			}
			pDst += 4;
		}

		nOfs += nNeed;
		nDone += nRun;
	}

	// Same trap as BMP: a 32 bit TGA whose alpha channel was never written
	// would otherwise vanish completely.
	if ( nBpp == 32 && !bGrey )
	{
		bool bAnyAlpha = false;
		for ( int i = 0; i < nPixels; i++ )
		{
			if ( scratch.Base()[i * 4 + 3] != 0 )
			{
				bAnyAlpha = true;
				break;
			}
		}

		if ( !bAnyAlpha )
		{
			for ( int i = 0; i < nPixels; i++ )
				scratch.Base()[i * 4 + 3] = 255;
		}
	}

	for ( int y = 0; y < nTall; y++ )
	{
		const int nSrcRow = bTopDown ? y : ( nTall - 1 - y );
		Q_memcpy( outRGBA.Base() + y * nWide * 4, scratch.Base() + nSrcRow * nWide * 4, nWide * 4 );
	}

	return true;
}


//=============================================================================
// Entry points
//=============================================================================

bool GhImage_LoadRGBAFromMemory( const unsigned char *pBytes, int nBytes,
								 CUtlMemory< unsigned char > &outRGBA,
								 int &nWide, int &nTall, char *pszErr, int nErrLen )
{
	nWide = nTall = 0;

	if ( !pBytes || nBytes < 18 )
	{
		GhImage_Fail( pszErr, nErrLen, "file is too small to be an image" );
		return false;
	}

	// Sniffed by content, not by extension. A file named .png that is really
	// a .jpg is a normal thing to find on a desktop, and it should get the
	// honest error rather than a decoder failure.
	static const unsigned char kPngSig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };

	if ( !Q_memcmp( pBytes, kPngSig, 8 ) )
		return GhPng_Decode( pBytes, nBytes, outRGBA, nWide, nTall, pszErr, nErrLen );

	if ( pBytes[0] == 'B' && pBytes[1] == 'M' )
		return GhBmp_Decode( pBytes, nBytes, outRGBA, nWide, nTall, pszErr, nErrLen );

	if ( pBytes[0] == 0xFF && pBytes[1] == 0xD8 )
	{
		GhImage_Fail( pszErr, nErrLen, "JPEG is not supported - save the picture as PNG and pick it again" );
		return false;
	}

	if ( !Q_memcmp( pBytes, "GIF8", 4 ) )
	{
		GhImage_Fail( pszErr, nErrLen, "GIF is not supported - save the picture as PNG and pick it again" );
		return false;
	}

	if ( !Q_memcmp( pBytes, "VTF", 3 ) && pBytes[3] == 0 )
	{
		GhImage_Fail( pszErr, nErrLen, "pick the original picture, not a VTF" );
		return false;
	}

	// WebP is what browsers save pictures as now, so it is the most common wrong
	// format by far. Read as a TGA it reported "larger than 4096 pixels" ('VP' at
	// the width offset), which sent people off resizing instead of converting.
	if ( !Q_memcmp( pBytes, "RIFF", 4 ) && !Q_memcmp( pBytes + 8, "WEBP", 4 ) )
	{
		GhImage_Fail( pszErr, nErrLen, "WebP is not supported - save the picture as PNG and pick it again" );
		return false;
	}

	if ( !Q_memcmp( pBytes + 4, "ftyp", 4 ) )
	{
		GhImage_Fail( pszErr, nErrLen, "AVIF/HEIC is not supported - save the picture as PNG and pick it again" );
		return false;
	}

	// TGA has no signature at all, so it is what is left. Its header still has
	// to look like one before the decoder's size and type errors mean anything:
	// otherwise a TIFF, PSD or ICO gets told it is too big or has no pixels.
	// Colour-mapped types and 15/16 bpp pass on purpose - they are real TGAs,
	// and the decoder has its own, specific errors for them.
	{
		const int nCmt = pBytes[1], nType = pBytes[2], nBpp = pBytes[16];
		const bool bTypeOk = ( nType == 1 || nType == 2 || nType == 3 || nType == 9 || nType == 10 || nType == 11 );
		const bool bBppOk = ( nBpp == 8 || nBpp == 15 || nBpp == 16 || nBpp == 24 || nBpp == 32 );
		if ( nCmt > 1 || !bTypeOk || !bBppOk )
		{
			GhImage_Fail( pszErr, nErrLen, "unrecognised picture format - save the picture as PNG and pick it again" );
			return false;
		}
	}

	return GhTga_Decode( pBytes, nBytes, outRGBA, nWide, nTall, pszErr, nErrLen );
}

bool GhImage_LoadRGBA( const char *pszFullPath, CUtlMemory< unsigned char > &outRGBA,
					   int &nWide, int &nTall, char *pszErr, int nErrLen )
{
	nWide = nTall = 0;

	if ( !pszFullPath || !pszFullPath[0] )
	{
		GhImage_Fail( pszErr, nErrLen, "no file given" );
		return false;
	}

#ifdef WIN32
	// Read through Win32 rather than the filesystem interface: the picture
	// lives wherever the player keeps their pictures, which is outside every
	// search path the game has. fopen is banned by client_base.vpc, and
	// gh_presence.cpp already talks to Win32 directly for the same reason.
	HANDLE hFile = CreateFileA( pszFullPath, GENERIC_READ, FILE_SHARE_READ, NULL,
								OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL );
	if ( hFile == INVALID_HANDLE_VALUE )
	{
		GhImage_Fail( pszErr, nErrLen, "could not open that file" );
		return false;
	}

	LARGE_INTEGER size;
	if ( !GetFileSizeEx( hFile, &size ) )
	{
		CloseHandle( hFile );
		GhImage_Fail( pszErr, nErrLen, "could not read that file" );
		return false;
	}

	if ( size.QuadPart <= 0 || size.QuadPart > GH_IMAGE_MAX_FILE_BYTES )
	{
		CloseHandle( hFile );
		GhImage_Fail( pszErr, nErrLen, "picture file is empty or larger than 16 MB" );
		return false;
	}

	const int nBytes = (int)size.QuadPart;
	CUtlMemory< unsigned char > file;
	file.EnsureCapacity( nBytes );

	DWORD nRead = 0;
	const BOOL bOk = ReadFile( hFile, file.Base(), (DWORD)nBytes, &nRead, NULL );
	CloseHandle( hFile );

	if ( !bOk || (int)nRead != nBytes )
	{
		GhImage_Fail( pszErr, nErrLen, "could not read that file" );
		return false;
	}
#else
	int fd = open( pszFullPath, O_RDONLY );
	if ( fd < 0 )
	{
		GhImage_Fail( pszErr, nErrLen, "could not open that file" );
		return false;
	}

	struct stat st;
	if ( fstat( fd, &st ) != 0 )
	{
		close( fd );
		GhImage_Fail( pszErr, nErrLen, "could not read that file" );
		return false;
	}

	if ( st.st_size <= 0 || st.st_size > GH_IMAGE_MAX_FILE_BYTES )
	{
		close( fd );
		GhImage_Fail( pszErr, nErrLen, "picture file is empty or larger than 16 MB" );
		return false;
	}

	const int nBytes = (int)st.st_size;
	CUtlMemory< unsigned char > file;
	file.EnsureCapacity( nBytes );

	int nGot = 0;
	while ( nGot < nBytes )
	{
		ssize_t r = read( fd, file.Base() + nGot, (size_t)( nBytes - nGot ) );
		if ( r <= 0 )
			break;
		nGot += (int)r;
	}
	close( fd );

	if ( nGot != nBytes )
	{
		GhImage_Fail( pszErr, nErrLen, "could not read that file" );
		return false;
	}
#endif

	return GhImage_LoadRGBAFromMemory( file.Base(), nBytes, outRGBA, nWide, nTall, pszErr, nErrLen );
}

void GhImage_ResampleRGBA( const unsigned char *pSrc, int nSrcWide, int nSrcTall,
						   unsigned char *pDst, int nDstWide, int nDstTall )
{
	if ( nSrcWide == nDstWide && nSrcTall == nDstTall )
	{
		Q_memcpy( pDst, pSrc, nSrcWide * nSrcTall * 4 );
		return;
	}

	// Box filter: every destination pixel averages the source rectangle it
	// covers. Downscaling a photo by a large factor with point sampling looks
	// like noise, and a spray is almost always a big picture made small.
	//
	// Colour is weighted by alpha. A transparent texel's RGB is whatever the
	// editor left there (usually black), and averaging it in straight gave every
	// transparent-background spray a dark fringe along its edges. The result is
	// still straight alpha: colour divided back by the summed alpha.
	for ( int y = 0; y < nDstTall; y++ )
	{
		int y0 = ( y * nSrcTall ) / nDstTall;
		int y1 = ( ( y + 1 ) * nSrcTall ) / nDstTall;
		if ( y1 <= y0 )
			y1 = y0 + 1;
		if ( y1 > nSrcTall )
			y1 = nSrcTall;

		for ( int x = 0; x < nDstWide; x++ )
		{
			int x0 = ( x * nSrcWide ) / nDstWide;
			int x1 = ( ( x + 1 ) * nSrcWide ) / nDstWide;
			if ( x1 <= x0 )
				x1 = x0 + 1;
			if ( x1 > nSrcWide )
				x1 = nSrcWide;

			// 64 bit colour sums: 255 * 255 per texel overflows 32 bits past a
			// 257x257 box, which no caller reaches today but nothing here forbids.
			uint64 nR = 0, nG = 0, nB = 0;
			unsigned int nA = 0, nCount = 0;

			for ( int sy = y0; sy < y1; sy++ )
			{
				const unsigned char *pRow = pSrc + ( sy * nSrcWide + x0 ) * 4;
				for ( int sx = x0; sx < x1; sx++ )
				{
					const unsigned int a = pRow[3];
					nR += pRow[0] * a;
					nG += pRow[1] * a;
					nB += pRow[2] * a;
					nA += a;
					pRow += 4;
					nCount++;
				}
			}

			unsigned char *pOut = pDst + ( y * nDstWide + x ) * 4;
			if ( nCount == 0 || nA == 0 )
			{
				pOut[0] = pOut[1] = pOut[2] = pOut[3] = 0;
			}
			else
			{
				pOut[0] = (unsigned char)( ( nR + nA / 2 ) / nA );
				pOut[1] = (unsigned char)( ( nG + nA / 2 ) / nA );
				pOut[2] = (unsigned char)( ( nB + nA / 2 ) / nA );
				pOut[3] = (unsigned char)( ( nA + nCount / 2 ) / nCount );
			}
		}
	}
}

int GhImage_PowerOfTwoAtMost( int n, int nMin, int nMax )
{
	if ( n > nMax )
		n = nMax;

	int nPow = nMin;
	while ( ( nPow << 1 ) <= n && ( nPow << 1 ) <= nMax )
		nPow <<= 1;

	return nPow;
}
