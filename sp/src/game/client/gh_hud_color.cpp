//=============================================================================
// gh_hud_color - global runtime HUD recolor.
// One RGB cvar recolors the whole HUD immediately, no resource swapping and
// no restart. Alpha is preserved per element so fades/animations keep working.
//=============================================================================
#include "cbase.h"
#include "gh_hud_color.h"

#include <vgui/ISurface.h>
#include <vgui_controls/Controls.h>
#include "tier1/utlvector.h"
#include "tier1/utlstring.h"
#include "tier1/utlbuffer.h"
#include "filesystem.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

// Default is the classic HL2 HUD yellow (ClientScheme.res FgColor "255 220 0"),
// so the enabled-by-default override looks exactly like stock HL2.
static ConVar gh_hud_color( "gh_hud_color", "255 220 0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"HUD color override as \"R G B\" (0-255 each). Used when gh_hud_color_enable is 1." );
static ConVar gh_hud_color_enable( "gh_hud_color_enable", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Enable the global HUD color override (0 = stock scheme colors)." );
static ConVar gh_hud_color_alpha( "gh_hud_color_alpha", "-1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"HUD alpha override 0-255; -1 keeps each element's own alpha/fades." );
// Off by default, for the same reason the damage flashes are: the stock
// crosshair's colour is not decoration. Half-Life 2 sets it per weapon, and
// painting the lot one colour throws that away - and unlike a health number,
// the crosshair is the thing being aimed with. Somebody who wants a coloured
// crosshair is better served by gh_cross_* (hud_gh_crosshair.cpp), which is
// built for it.
static ConVar gh_hud_color_affects_crosshair( "gh_hud_color_affects_crosshair", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Also recolor the default weapon crosshair (0/1). 0 leaves it the colour the weapon set." );
static ConVar gh_hud_color_affects_damage( "gh_hud_color_affects_damage", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Also recolor the damage indicator flashes; 0 keeps them red/orange." );

bool GH_IsHudColorEnabled()
{
	return gh_hud_color_enable.GetBool();
}

bool GH_ParseHudColor( int &r, int &g, int &b )
{
	// Fallback is white so a broken string is obvious but never invisible.
	r = g = b = 255;
	const char *s = gh_hud_color.GetString();
	int pr, pg, pb;
	if ( !s || sscanf( s, "%d %d %d", &pr, &pg, &pb ) != 3 )
		return false;
	r = clamp( pr, 0, 255 );
	g = clamp( pg, 0, 255 );
	b = clamp( pb, 0, 255 );
	return true;
}

Color GH_GetHudColorWithAlpha( const Color &baseColor, int alphaOverride )
{
	if ( !gh_hud_color_enable.GetBool() )
		return baseColor;

	int r, g, b;
	GH_ParseHudColor( r, g, b );

	// Element alpha survives by default so fades/HudAnimations keep working.
	int a = baseColor.a();
	if ( alphaOverride >= 0 )
		a = clamp( alphaOverride, 0, 255 );
	else if ( gh_hud_color_alpha.GetInt() >= 0 )
		a = clamp( gh_hud_color_alpha.GetInt(), 0, 255 );

	return Color( r, g, b, a );
}

Color GH_GetHudColor( const Color &baseColor )
{
	return GH_GetHudColorWithAlpha( baseColor, -1 );
}

Color GH_GetHudColorForCrosshair( const Color &baseColor )
{
	if ( !gh_hud_color_affects_crosshair.GetBool() )
		return baseColor;
	return GH_GetHudColor( baseColor );
}

Color GH_GetHudColorForDamage( const Color &baseColor )
{
	if ( !gh_hud_color_affects_damage.GetBool() )
		return baseColor;
	// Pass the source alpha as an explicit override so the gh_hud_color_alpha
	// branch can never win here. The damage indicator drives its flashes through
	// FlashChannel::Eval(), which returns alpha 0 while idle; letting the static
	// HUD alpha replace that 0 left m_DmgFullscreenColor permanently opaque, so
	// ShouldDraw() stayed true and the fullscreen quad washed the whole screen in
	// gh_hud_color forever instead of flashing on damage.
	return GH_GetHudColorWithAlpha( baseColor, baseColor.a() );
}

// The dark plate behind each element is stock vgui::Panel::PaintBackground,
// shaped by the "PaintBackgroundType" "2" key every HUD block carries in
// HudLayout.res and filled with ClientScheme.res "Panel.BgColor". Suppressing it
// at paint time keeps the text, the layout and the animations exactly as they
// were - only the plate disappears.
static ConVar gh_hud_bg( "gh_hud_bg", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the dark plate behind the HUD elements. 0 leaves only the text and numbers." );

bool GH_ShouldPaintHudBackground()
{
	return gh_hud_bg.GetBool();
}

//=============================================================================
// The HUD's typeface: numbers and the captions beside them.
//=============================================================================
static void GH_OnHudFontChanged( IConVar *var, const char *pOldValue, float flOldValue );

static ConVar gh_hud_font( "gh_hud_font", "", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Typeface for the HUD's numbers and captions, e.g. \"Impact\", or a .ttf/.otf file inside the mod "
	"folder, e.g. \"resource/myfont.ttf\" - a file needs no installing and travels with the mod. Empty "
	"(or 0/none/default) keeps the stock scheme font; anything unusable is refused and the stock one kept.",
	GH_OnHudFontChanged );

static ConVar gh_hud_fontscale( "gh_hud_fontscale", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Size of the HUD's text as a multiple of the stock size. A multiplier rather than a size in "
	"pixels, so the small digits and the captions keep their proportions.",
	true, 0.25f, true, 4.0f, GH_OnHudFontChanged );

static ConVar gh_hud_fontweight( "gh_hud_fontweight", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Weight of the HUD number font, 0-1000. 0 = normal, 700 and up = bold. Needs gh_hud_font.",
	true, 0, true, 1000, GH_OnHudFontChanged );

static ConVar gh_hud_fontoutline( "gh_hud_fontoutline", "0", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Outline the HUD numbers so they read over a bright scene. Needs gh_hud_font.",
	GH_OnHudFontChanged );

// One built font per source size. A HUD draws at most a handful of sizes (big
// digits, small digits, and whatever an element asks for), so this stays tiny.
struct GhHudFont_t
{
	int			nSourceTall;	// the size of the scheme font this replaces
	vgui::HFont	hFont;
	bool		bUsable;
	int			nBuiltAt;		// the generation this handle was last built for
};

static CUtlVector< GhHudFont_t > s_HudFonts;

// Bumped on every settings change. An entry rebuilds when its own stamp is
// behind - a generation counter rather than one shared flag, because the sizes
// are rebuilt lazily as each is asked for, and a single flag either clears
// before the others have been rebuilt or never clears at all.
static int s_nHudFontGeneration = 1;

static void GH_OnHudFontChanged( IConVar *var, const char *pOldValue, float flOldValue )
{
	// The handles are NOT dropped: vgui exposes CreateFont with no matching
	// destroy, so releasing them here would leak one font per keystroke while
	// somebody types a face name into the console. They are rebuilt in place.
	s_nHudFontGeneration++;
}

//-----------------------------------------------------------------------------
// A font FILE, rather than a face installed in Windows.
//
// AddCustomFontFile hands the file to the OS and nothing more - on Win32 it is
// literally GetLocalPath plus ::AddFontResource, and its fontName argument is
// ignored. So after registering, the font is known by the family name written
// INSIDE the file, which the caller has no way to guess. That name is read out
// of the file here, which is the whole reason this parser exists.
//
// Only the two tables needed for that: the sfnt directory, and 'name'. Anything
// unexpected returns false and the face is left to the caller to reject.
//-----------------------------------------------------------------------------
static unsigned int GhFont_BE16( const unsigned char *p ) { return ( p[0] << 8 ) | p[1]; }
static unsigned int GhFont_BE32( const unsigned char *p )
{
	return ( (unsigned int)p[0] << 24 ) | ( (unsigned int)p[1] << 16 ) | ( p[2] << 8 ) | p[3];
}

static bool GhFont_ReadFamilyName( const unsigned char *pData, int nBytes, char *pOut, int nOutSize )
{
	if ( nBytes < 12 )
		return false;

	const unsigned int nTables = GhFont_BE16( pData + 4 );
	if ( 12 + (int)nTables * 16 > nBytes )
		return false;

	const unsigned char *pName = NULL;
	unsigned int nNameLen = 0;
	for ( unsigned int i = 0; i < nTables; i++ )
	{
		const unsigned char *pEntry = pData + 12 + i * 16;
		if ( Q_memcmp( pEntry, "name", 4 ) != 0 )
			continue;
		const unsigned int nOfs = GhFont_BE32( pEntry + 8 );
		nNameLen = GhFont_BE32( pEntry + 12 );
		// Written as a subtraction, NOT as "nOfs + nNameLen > nBytes". Both are
		// 32-bit fields straight out of the file, so the obvious sum wraps: a
		// font claiming offset 0x80000000 and length 0x80000010 adds up to 16,
		// sails past the check, and the reads below land two gigabytes past the
		// buffer. Testing the offset first is what makes the subtraction safe.
		if ( nNameLen < 6 || nOfs > (unsigned int)nBytes || nNameLen > (unsigned int)nBytes - nOfs )
			return false;
		pName = pData + nOfs;
		break;
	}
	if ( !pName )
		return false;

	const unsigned int nCount = GhFont_BE16( pName + 2 );
	const unsigned int nStringOfs = GhFont_BE16( pName + 4 );
	if ( 6 + nCount * 12 > nNameLen )
		return false;

	// nameID 1 is the family. Windows entries are UTF-16BE and Macintosh ones
	// are single byte; the Windows one is preferred but either will do, because
	// a face name that GDI can match is ASCII in practice.
	int nBestScore = -1;
	for ( unsigned int i = 0; i < nCount; i++ )
	{
		const unsigned char *pRec = pName + 6 + i * 12;
		const unsigned int nPlatform = GhFont_BE16( pRec );
		const unsigned int nNameId   = GhFont_BE16( pRec + 6 );
		const unsigned int nLen      = GhFont_BE16( pRec + 8 );
		const unsigned int nOfs      = GhFont_BE16( pRec + 10 );
		if ( nNameId != 1 || nLen == 0 )
			continue;
		if ( nStringOfs + nOfs + nLen > nNameLen )
			continue;

		const int nScore = ( nPlatform == 3 ) ? 2 : 1;
		if ( nScore <= nBestScore )
			continue;

		const unsigned char *pStr = pName + nStringOfs + nOfs;
		int o = 0;
		if ( nPlatform == 3 )
		{
			// UTF-16BE. Only the low byte is kept: a family name outside ASCII
			// is not something GDI will match by anyway.
			for ( unsigned int k = 1; k < nLen && o < nOutSize - 1; k += 2 )
				pOut[o++] = (char)pStr[k];
		}
		else
		{
			for ( unsigned int k = 0; k < nLen && o < nOutSize - 1; k++ )
				pOut[o++] = (char)pStr[k];
		}
		pOut[o] = 0;
		if ( o > 0 )
			nBestScore = nScore;
	}

	return nBestScore > 0;
}

// Every path this session, with what it turned out to be. Kept for two reasons.
// A success must not be repeated: ::AddFontResource is reference counted by the
// OS and nothing here ever removes it. A FAILURE must not be repeated either -
// GH_GetHudFont runs per element per frame, so a path with a typo in it would
// otherwise print its complaint several hundred times a second.
struct GhHudFontFile_t
{
	CUtlString	sPath;
	char		szFace[128];	// empty when the file could not be used
};
static CUtlVector< GhHudFontFile_t > s_HudFontFiles;

static bool GH_HudFontIsFile( const char *pszValue )
{
	const int nLen = pszValue ? Q_strlen( pszValue ) : 0;
	if ( nLen < 5 )
		return false;
	const char *pExt = pszValue + nLen - 4;
	return !Q_stricmp( pExt, ".ttf" ) || !Q_stricmp( pExt, ".otf" );
}

// Registers the file if it has not been seen, and reports the face name to use.
static bool GH_HudFontRegisterFile( const char *pszPath, char *pOutFace, int nOutSize )
{
	for ( int i = 0; i < s_HudFontFiles.Count(); i++ )
	{
		if ( !Q_stricmp( s_HudFontFiles[i].sPath.Get(), pszPath ) )
		{
			Q_strncpy( pOutFace, s_HudFontFiles[i].szFace, nOutSize );
			return s_HudFontFiles[i].szFace[0] != 0;
		}
	}

	GhHudFontFile_t e;
	e.sPath = pszPath;
	e.szFace[0] = 0;

	CUtlBuffer buf;
	if ( !g_pFullFileSystem->ReadFile( pszPath, "GAME", buf ) )
	{
		Warning( "gh_hud_font: cannot read \"%s\" - the path is relative to the mod folder, e.g. resource/myfont.ttf\n", pszPath );
	}
	else if ( !GhFont_ReadFamilyName( (const unsigned char *)buf.Base(), buf.TellPut(), e.szFace, sizeof( e.szFace ) ) )
	{
		e.szFace[0] = 0;
		Warning( "gh_hud_font: \"%s\" has no readable family name - is it really a TrueType/OpenType font?\n", pszPath );
	}
	// The name argument is ignored by the Win32 implementation, which does no
	// more than ::AddFontResource on the file. It is passed anyway for the sake
	// of any other platform, and because it costs nothing.
	else if ( !vgui::surface()->AddCustomFontFile( e.szFace, pszPath ) )
	{
		Warning( "gh_hud_font: Windows would not load \"%s\".\n", pszPath );
		e.szFace[0] = 0;
	}
	else
	{
		Msg( "gh_hud_font: loaded \"%s\" as \"%s\".\n", pszPath, e.szFace );
	}

	s_HudFontFiles.AddToTail( e );
	Q_strncpy( pOutFace, e.szFace, nOutSize );
	return e.szFace[0] != 0;
}

static bool GH_HudFontFaceWanted( const char **ppFace )
{
	static char s_szFace[128];

	const char *pFace = gh_hud_font.GetString();
	// The spellings people reach for when they mean "put it back". Archived, so
	// whatever was typed once lives in config.cfg forever.
	if ( pFace && ( !Q_stricmp( pFace, "0" ) || !Q_stricmp( pFace, "none" ) || !Q_stricmp( pFace, "default" ) ) )
		pFace = "";

	// A path to a font file: register it with Windows and use the family name
	// out of the file, because that is the only name GDI will answer to.
	if ( GH_HudFontIsFile( pFace ) )
	{
		if ( !GH_HudFontRegisterFile( pFace, s_szFace, sizeof( s_szFace ) ) )
		{
			*ppFace = "";
			return false;
		}
		*ppFace = s_szFace;
		return true;
	}

	*ppFace = pFace;
	return pFace && pFace[0];
}

vgui::HFont GH_GetHudFont( vgui::HFont schemeFont )
{
	const char *pFace = NULL;
	if ( !GH_HudFontFaceWanted( &pFace ) )
		return schemeFont;
	if ( schemeFont == vgui::INVALID_FONT || !vgui::surface() )
		return schemeFont;

	// The size to match. Asked of the font we are replacing rather than taken
	// from a cvar, so one setting covers every size the HUD uses and their
	// proportions survive.
	const int nSourceTall = vgui::surface()->GetFontTall( schemeFont );
	if ( nSourceTall <= 0 )
		return schemeFont;

	int nAt = -1;
	for ( int i = 0; i < s_HudFonts.Count(); i++ )
	{
		if ( s_HudFonts[i].nSourceTall == nSourceTall )
		{
			nAt = i;
			break;
		}
	}

	if ( nAt >= 0 && s_HudFonts[nAt].nBuiltAt == s_nHudFontGeneration )
		return s_HudFonts[nAt].bUsable ? s_HudFonts[nAt].hFont : schemeFont;

	if ( nAt < 0 )
	{
		GhHudFont_t e;
		e.nSourceTall = nSourceTall;
		e.hFont = vgui::surface()->CreateFont();
		e.bUsable = false;
		e.nBuiltAt = 0;
		nAt = s_HudFonts.AddToTail( e );
	}

	int nTall = (int)( nSourceTall * gh_hud_fontscale.GetFloat() + 0.5f );
	if ( nTall < 1 )
		nTall = 1;

	int flags = vgui::ISurface::FONTFLAG_ANTIALIAS;
	if ( gh_hud_fontoutline.GetBool() )
		flags |= vgui::ISurface::FONTFLAG_OUTLINE;

	s_HudFonts[nAt].bUsable = vgui::surface()->SetFontGlyphSet( s_HudFonts[nAt].hFont, pFace,
		nTall, gh_hud_fontweight.GetInt(), 0, 0, flags );

	s_HudFonts[nAt].nBuiltAt = s_nHudFontGeneration;

	if ( !s_HudFonts[nAt].bUsable )
		Warning( "gh_hud_font: \"%s\" is not available, keeping the stock HUD font.\n", pFace );

	return s_HudFonts[nAt].bUsable ? s_HudFonts[nAt].hFont : schemeFont;
}

// Подписи ("HEALTH", "SUIT", "AMMO", "ALT", "AUX POWER", "UPS") и значки типа
// патронов над ними. Гасятся во время отрисовки по той же причине, что и
// плашка: Reset()/Init() переустанавливают текст подписи на каждой загрузке
// карты, а указатель на значок WeaponsResource переписывает каждый кадр - то
// есть очистка того и другого живёт ровно до следующего кадра. Пропуск отрисовки
// оставляет вёрстку, замеры и анимации нетронутыми.
//
// Одна переменная на все элементы, а не по одной на каждый: HEALTH, SUIT, AMMO и
// ALT рисует одна и та же CHudNumericDisplay::PaintLabel, так что четыре
// переменные были бы четырьмя копиями одного и того же возврата.
static ConVar gh_hud_labels( "gh_hud_labels", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the text captions on the HUD elements (HEALTH, SUIT, AMMO, ALT, AUX POWER, UPS). 0 leaves only the numbers and bars." );

// Отдельно от подписей намеренно: слово дублирует само число, а значок говорит,
// какой тип патронов заряжен, - это разные сведения.
static ConVar gh_hud_icons( "gh_hud_icons", "1", FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Draw the ammo type icons above the AMMO/ALT counters. 0 leaves only the numbers." );

bool GH_ShouldPaintHudLabels()
{
	return gh_hud_labels.GetBool();
}

bool GH_ShouldPaintHudIcons()
{
	return gh_hud_icons.GetBool();
}

//-----------------------------------------------------------------------------
// Presets
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
// Всё, чем этот мод трогает HUD - обратно к заводскому.
//
// Список именами, а не ссылками на сами переменные: они объявлены static в пяти
// разных файлах, и тащить их сюда через extern значило бы связать этот файл с
// каждым элементом HUD. По имени - и добавление нового элемента стоит одной
// строки здесь.
//
// Значение берётся из GetDefault(), а не пишется числом: продублированное здесь
// значение по умолчанию рано или поздно разойдётся с настоящим, и «сброс» стал
// бы установкой чего-то третьего.
//-----------------------------------------------------------------------------
static const char *s_pszHudConVars[] =
{
	"gh_hud_color_enable", "gh_hud_color", "gh_hud_color_alpha",
	"gh_hud_color_affects_crosshair", "gh_hud_color_affects_damage",
	"gh_hud_bg", "gh_hud_labels", "gh_hud_icons",
	"gh_health_align", "gh_health_x", "gh_health_y",
	"gh_ammo_align", "gh_ammo_x", "gh_ammo_y",
	"gh_ammo2_align", "gh_ammo2_x", "gh_ammo2_y",
	"gh_suit_align", "gh_suit_x", "gh_suit_y",
	"gh_speedmeter_align", "gh_speedmeter_x", "gh_speedmeter_y",
	"gh_speedmeter_bg", "gh_speedmeter_label",
	"gh_timer_align", "gh_timer_x", "gh_timer_y", "gh_timer_bg",
};

static void GhHud_Reset_f( void )
{
	int nChanged = 0;
	for ( int i = 0; i < ARRAYSIZE( s_pszHudConVars ); i++ )
	{
		ConVarRef ref( s_pszHudConVars[i] );
		// Переменная может не существовать - например, спидометр или таймер
		// выключены из сборки. Это не ошибка, просто нечего сбрасывать.
		if ( !ref.IsValid() )
			continue;

		const char *pszDefault = ref.GetDefault();
		if ( !pszDefault )
			continue;
		if ( Q_strcmp( ref.GetString(), pszDefault ) == 0 )
			continue;

		ref.SetValue( pszDefault );
		nChanged++;
	}

	Msg( "gh_hud_reset: %d setting%s restored to default.\n", nChanged, ( nChanged == 1 ) ? "" : "s" );
	if ( nChanged == 0 )
		Msg( "  (the HUD was already stock)\n" );
}

static ConCommand gh_hud_reset( "gh_hud_reset", GhHud_Reset_f,
	"Restore the whole HUD to its default look: colour, alpha, plates, captions, icons and every element position." );

static void GhHudColor_Reset_f( void )
{
	gh_hud_color_enable.SetValue( 0 );
	gh_hud_color.SetValue( "255 220 0" );	// classic HL2 yellow (the default)
	gh_hud_color_alpha.SetValue( -1 );
	Msg( "gh_hud_color: override disabled, stock HUD colors restored.\n" );
}
static ConCommand gh_hud_color_reset( "gh_hud_color_reset", GhHudColor_Reset_f,
	"Disable the HUD color override and restore stock colors." );

static void GhHudColor_White_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "255 255 255" );
	Msg( "gh_hud_color: white.\n" );
}
static ConCommand gh_hud_color_white( "gh_hud_color_white", GhHudColor_White_f,
	"HUD color preset: white." );

static void GhHudColor_Green_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "0 255 0" );
	Msg( "gh_hud_color: green.\n" );
}
static ConCommand gh_hud_color_green( "gh_hud_color_green", GhHudColor_Green_f,
	"HUD color preset: green." );

static void GhHudColor_Blue_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "0 180 255" );
	Msg( "gh_hud_color: blue.\n" );
}
static ConCommand gh_hud_color_blue( "gh_hud_color_blue", GhHudColor_Blue_f,
	"HUD color preset: blue/cyan." );

static void GhHudColor_Orange_f( void )
{
	gh_hud_color_enable.SetValue( 1 );
	gh_hud_color.SetValue( "255 160 0" );
	Msg( "gh_hud_color: orange.\n" );
}
static ConCommand gh_hud_color_orange( "gh_hud_color_orange", GhHudColor_Orange_f,
	"HUD color preset: orange." );
