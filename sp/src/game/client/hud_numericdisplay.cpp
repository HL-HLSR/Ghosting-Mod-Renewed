//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
//=============================================================================//

#include "cbase.h"
#include "hud_numericdisplay.h"
#include "iclientmode.h"
#include "gh_hud_color.h"

#include <Color.h>
#include <KeyValues.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui/ISystem.h>
#include <vgui/IVGui.h>

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

using namespace vgui;

// Шрифт подписей HUD: ЖИЗНЬ, КОСТЮМ, ПАТР.
//
// Имя задаётся здесь, а не только строкой "TextFont" в HudLayout.res. Путь
// через .res молча откатывается на Default, если блок панели не совпал по
// имени поля или по платформенному условию, и снаружи это никак не видно:
// подпись просто рисуется обычным начертанием вместо жирного.
//
// Сам шрифт описан в resource/ClientScheme.res.
static const char* const GH_HUD_LABEL_FONT = "HudLabelBold";

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CHudNumericDisplay::CHudNumericDisplay(vgui::Panel *parent, const char *name) : BaseClass(parent, name)
{
	vgui::Panel *pParent = g_pClientMode->GetViewport();
	SetParent( pParent );

	m_iValue = 0;
	m_LabelText[0] = 0;
	m_iSecondaryValue = 0;
	m_bDisplayValue = true;
	m_bDisplaySecondaryValue = false;
	m_bIndent = false;
	m_bIsTime = false;
}

//-----------------------------------------------------------------------------
// Purpose: Resets values on restore/new map
//-----------------------------------------------------------------------------
void CHudNumericDisplay::Reset()
{
	m_flBlur = 0.0f;
}

//-----------------------------------------------------------------------------
// Purpose: Заставляет подпись рисоваться выбранным шрифтом схемы.
//
// Порядок важен: базовый класс сначала раскладывает значения из HudLayout.res,
// и только после этого имеет смысл перекрывать шрифт. Если имени нет в
// ClientScheme.res, GetFont вернёт INVALID_FONT — тогда ничего не трогаем и
// остаёмся на том, что дал .res, вместо пустой подписи.
//-----------------------------------------------------------------------------
void CHudNumericDisplay::ApplySchemeSettings(vgui::IScheme *pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);

	vgui::HFont hFont = pScheme->GetFont(GH_HUD_LABEL_FONT, IsProportional());
	if (hFont != vgui::INVALID_FONT)
		m_hTextFont = hFont;
}

//-----------------------------------------------------------------------------
// Purpose: data accessor
//-----------------------------------------------------------------------------
void CHudNumericDisplay::SetDisplayValue(int value)
{
	m_iValue = value;
}

//-----------------------------------------------------------------------------
// Purpose: data accessor
//-----------------------------------------------------------------------------
void CHudNumericDisplay::SetSecondaryValue(int value)
{
	m_iSecondaryValue = value;
}

//-----------------------------------------------------------------------------
// Purpose: data accessor
//-----------------------------------------------------------------------------
void CHudNumericDisplay::SetShouldDisplayValue(bool state)
{
	m_bDisplayValue = state;
}

//-----------------------------------------------------------------------------
// Purpose: data accessor
//-----------------------------------------------------------------------------
void CHudNumericDisplay::SetShouldDisplaySecondaryValue(bool state)
{
	m_bDisplaySecondaryValue = state;
}

//-----------------------------------------------------------------------------
// Purpose: data accessor
//-----------------------------------------------------------------------------
void CHudNumericDisplay::SetLabelText(const wchar_t *text)
{
	wcsncpy(m_LabelText, text, sizeof(m_LabelText) / sizeof(wchar_t));
	m_LabelText[(sizeof(m_LabelText) / sizeof(wchar_t)) - 1] = 0;
}

//-----------------------------------------------------------------------------
// Purpose: data accessor
//-----------------------------------------------------------------------------
void CHudNumericDisplay::SetIndent(bool state)
{
	m_bIndent = state;
}

//-----------------------------------------------------------------------------
// Purpose: data accessor
//-----------------------------------------------------------------------------
void CHudNumericDisplay::SetIsTime(bool state)
{
	m_bIsTime = state;
}

//-----------------------------------------------------------------------------
// Purpose: paints a number at the specified position
//-----------------------------------------------------------------------------
void CHudNumericDisplay::PaintNumbers(HFont font, int xpos, int ypos, int value)
{
	// One place for every HUD number: health, suit, ammo and the small secondary
	// digits all come through here. The override keeps the size of whichever
	// font it replaces, so the small digits stay small.
	font = GH_GetHudFont(font);
	surface()->DrawSetTextFont(font);
	wchar_t unicode[16];
	if ( !m_bIsTime )
	{
		V_snwprintf(unicode, ARRAYSIZE(unicode), L"%d", value);
	}
	else
	{
		int iMinutes = value / 60;
		int iSeconds = value - iMinutes * 60;
#ifdef PORTAL
		// portal uses a normal font for numbers so we need the seperate to be a renderable ':' char
		if ( iSeconds < 10 )
			V_snwprintf( unicode, ARRAYSIZE(unicode), L"%d:0%d", iMinutes, iSeconds );
		else
			V_snwprintf( unicode, ARRAYSIZE(unicode), L"%d:%d", iMinutes, iSeconds );		
#else
		if ( iSeconds < 10 )
			V_snwprintf( unicode, ARRAYSIZE(unicode), L"%d`0%d", iMinutes, iSeconds );
		else
			V_snwprintf( unicode, ARRAYSIZE(unicode), L"%d`%d", iMinutes, iSeconds );
#endif
	}

	// adjust the position to take into account 3 characters
	int charWidth = surface()->GetCharacterWidth(font, '0');
	if (value < 100 && m_bIndent)
	{
		xpos += charWidth;
	}
	if (value < 10 && m_bIndent)
	{
		xpos += charWidth;
	}

	surface()->DrawSetTextPos(xpos, ypos);
	surface()->DrawUnicodeString( unicode );
}

//-----------------------------------------------------------------------------
// Purpose: returns the panel width needed to keep large values (e.g. 4-5 digit
//			UPS or 1000+ health/suit, or enlarged gh_hud_fontscale) comfortably
//			inside the plate with symmetric right padding.
//-----------------------------------------------------------------------------
int CHudNumericDisplay::ComputeRequiredWide( int nBaseWide )
{
	if ( !m_bDisplayValue || m_bIsTime )
		return nBaseWide;

	HFont font = GH_GetHudFont( m_hNumberFont );
	if ( !font )
		return nBaseWide;

	wchar_t unicode[16];
	V_snwprintf( unicode, ARRAYSIZE( unicode ), L"%d", m_iValue );

	int tw = 0, th = 0;
	surface()->GetTextSize( font, unicode, tw, th );
	const int rightPad = Max( (int)text_xpos, 4 );
	const int need = (int)digit_xpos + tw + rightPad;
	return ( need > nBaseWide + 2 ) ? need : nBaseWide;
}

//-----------------------------------------------------------------------------
// Purpose: draws the dark plate behind the element, unless gh_hud_bg is 0.
//			Covers HEALTH, SUIT, AMMO, AMMO2 and the UPS speedmeter in one place -
//			they all derive from here. Skipping the base call leaves the layout
//			and the text untouched; only the plate goes away.
//-----------------------------------------------------------------------------
void CHudNumericDisplay::PaintBackground( void )
{
	if ( !GH_ShouldPaintHudBackground() )
		return;

	// HudAnimations.txt flashes this plate to a hardcoded HL2 yellow - on weapon
	// switch (`Animate HudAmmo BgColor "250 220 0 80"`, event WeaponChanged) and
	// again once the weapon has settled (`HudAmmoSecondary ... "250 220 0 60"`,
	// event WeaponUsesSecondaryAmmo). Under a non-yellow gh_hud_color that left a
	// yellow plate behind recoloured numbers.
	//
	// Matching the literal colour is not enough: the animation RAMPS to the
	// target over 0.1s and back over 1.0s, so the plate is a dim partial yellow
	// for almost the whole flash and only hits "250 220 0" for a single frame.
	// Instead the HUD colour is scaled by the plate's current brightness, so the
	// flash rides the same ramp in the user's colour.
	//
	// Two things must NOT be caught: the resting plate ("0 0 0 76", near-black -
	// recolouring that would repaint the entire HUD), and the red damage flashes
	// on HudHealth/HudSuit ("100 0 0 80"), which are meant to stay red. Both fall
	// out naturally - black has no brightness, and red has no green.
	const Color bg = GetBgColor();
	const int nBright = Max( Max( (int)bg.r(), (int)bg.g() ), (int)bg.b() );
	const bool bWarmFlash = ( nBright > 8 && (int)bg.g() * 2 > (int)bg.r() );

	if ( GH_IsHudColorEnabled() && bWarmFlash )
	{
		int r, g, b;
		GH_ParseHudColor( r, g, b );

		const float flScale = nBright / 255.0f;
		const Color saved = bg;
		SetBgColor( Color( (int)( r * flScale ), (int)( g * flScale ), (int)( b * flScale ), bg.a() ) );
		BaseClass::PaintBackground();
		SetBgColor( saved );
		return;
	}

	BaseClass::PaintBackground();
}

//-----------------------------------------------------------------------------
// Purpose: draws the text
//-----------------------------------------------------------------------------
void CHudNumericDisplay::PaintLabel( void )
{
	// Подпись гасится здесь, а не очисткой m_LabelText: Reset()/Init()
	// переустанавливают её на каждой загрузке карты, а у панелей патронов от
	// длины этой строки считается положение значка - пустая строка молча сдвинула
	// бы и его. Пропуск отрисовки оставляет замеры и вёрстку нетронутыми.
	//
	// Одно место на HEALTH, SUIT, AMMO, ALT и спидометр - ровно так же, как
	// gh_hud_bg гасит плашку в PaintBackground выше. Отдельный
	// gh_speedmeter_label по-прежнему убирает только "UPS".
	if ( !GH_ShouldPaintHudLabels() )
		return;

	surface()->DrawSetTextFont(GH_GetHudFont(m_hTextFont));
	surface()->DrawSetTextColor(GH_GetHudColorKeepWarnings(GetFgColor()));
	surface()->DrawSetTextPos(text_xpos, text_ypos);
	surface()->DrawUnicodeString( m_LabelText );
}

//-----------------------------------------------------------------------------
// Purpose: renders the vgui panel
//-----------------------------------------------------------------------------
void CHudNumericDisplay::Paint()
{
	if (m_bDisplayValue)
	{
		// draw our numbers
		surface()->DrawSetTextColor(GH_GetHudColorKeepWarnings(GetFgColor()));
		PaintNumbers(m_hNumberFont, digit_xpos, digit_ypos, m_iValue);

		// draw the overbright blur
		for (float fl = m_flBlur; fl > 0.0f; fl -= 1.0f)
		{
			if (fl >= 1.0f)
			{
				PaintNumbers(m_hNumberGlowFont, digit_xpos, digit_ypos, m_iValue);
			}
			else
			{
				// draw a percentage of the last one
				Color col = GH_GetHudColorKeepWarnings(GetFgColor());
				col[3] *= fl;
				surface()->DrawSetTextColor(col);
				PaintNumbers(m_hNumberGlowFont, digit_xpos, digit_ypos, m_iValue);
			}
		}
	}

	// total ammo
	if (m_bDisplaySecondaryValue)
	{
		surface()->DrawSetTextColor(GH_GetHudColorKeepWarnings(GetFgColor()));
		PaintNumbers(m_hSmallNumberFont, digit2_xpos, digit2_ypos, m_iSecondaryValue);
	}

	PaintLabel();
}



