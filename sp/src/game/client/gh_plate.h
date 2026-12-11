#pragma once
//=============================================================================
// A text plate on the HUD (owner 2026-12-07): the server's words in a box that
// looks like ghosting_verify's run-complete box (black, the HLSR blue border and
// text), a line per row, gone after 5 s. The server sends the text in "GhPlate";
// now that is one thing, why a run did not start (gh_livesplit_detect.cpp).
//
// It sits in the plate stack (bla_speedmeter.cpp), where the run-complete box
// sits: over the sv_cheats warning, and over that box while it is up. Like the
// other plates it takes its place in code every frame, so no .res file moves it.
// A HUD element of its own; included once, by hud_timer.cpp.
//=============================================================================
#include "hudelement.h"
#include "hud_macros.h"
#include "iclientmode.h"
#include <vgui/IPanel.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui_controls/Panel.h>

#define GH_PLATE_SECONDS	5.0
#define GH_PLATE_ROWS		6

int GhGetPlateStackAnchorY(vgui::Panel* pPanelForScheme);	// bla_speedmeter.cpp
int GhGetCheatsWarningReserve();							// bla_speedmeter.cpp

// The face of a row with letters past ASCII, the whole row: the scheme's Default (the run-complete box's font) has
// Latin from its own face and every other letter from the engine's fallback, so a Russian row with "LiveSplit" in
// it would be in two faces of two weights (and GorDIN lacks some Cyrillic letters, so it cannot draw the row alone).
// Asked for at every use: the engine empties a font made in code when it resets its font caches (the main menu's
// font fix at start, a resolution change), and such a font gets its glyphs again here. Fonts live as long as the
// process.
static vgui::HFont GhPlate_WideFont(int tall)
{
	static int s_tall[8];
	static vgui::HFont s_font[8];	// 0: none of the faces is there, not asked again
	static int s_count = 0;
	if (tall <= 0)
		return 0;
	int at = 0;
	while (at < s_count && s_tall[at] != tall)
		++at;
	if (at < s_count && (!s_font[at] || vgui::surface()->GetFontTall(s_font[at]) > 0))
		return s_font[at];
#ifdef WIN32
	static const char* const names[] = { "Tahoma", "DejaVu Sans", "Liberation Sans", "Arial" };
#else
	// Fontconfig matches "Tahoma" to an arbitrary alias on Linux; pick a clean sans-serif with full Cyrillic first.
	static const char* const names[] = { "DejaVu Sans", "Liberation Sans", "Noto Sans", "Arial", "Tahoma" };
#endif
	const vgui::HFont font = at < s_count ? s_font[at] : vgui::surface()->CreateFont();
	bool ok = false;
	for (int i = 0; font && !ok && i < ARRAYSIZE(names); ++i)
		ok = vgui::surface()->SetFontGlyphSet(font, names[i], tall, 700, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS);
	if (at == s_count)
	{
		if (s_count == ARRAYSIZE(s_tall))
			s_count = 0;	// another screen size: start over
		at = s_count++;
		s_tall[at] = tall;
	}
	s_font[at] = ok ? font : 0;
	return s_font[at];
}

// The top of the run-complete box while it is up, or -1. It is ghosting_verify's own panel, HudRunComplete,
// beside the viewport (on the viewport's parent, which holds the viewport at 0,0), so it is asked by name.
static int GhPlate_RunCompleteTop(vgui::VPANEL viewport)
{
	const vgui::VPANEL root = viewport ? vgui::ipanel()->GetParent(viewport) : 0;
	for (int i = root ? vgui::ipanel()->GetChildCount(root) : 0; --i >= 0; )
	{
		const vgui::VPANEL child = vgui::ipanel()->GetChild(root, i);
		if (vgui::ipanel()->IsVisible(child) && !Q_strcmp(vgui::ipanel()->GetName(child), "HudRunComplete"))
		{
			int x, y;
			vgui::ipanel()->GetPos(child, x, y);
			return y > 0 ? y : -1;	// at 0,0 until its first paint puts it in place
		}
	}
	return -1;
}

class CHudGhPlate : public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE(CHudGhPlate, vgui::Panel);

public:
	CHudGhPlate(const char* pElementName)
		: CHudElement(pElementName), vgui::Panel(NULL, "HudGhPlate"), m_hFont(0), m_hWideFont(0), m_nRows(0), m_dUntil(0.0)
	{
		SetParent(g_pClientMode->GetViewport());
		SetPaintBackgroundEnabled(false);
		SetHiddenBits(0);	// as the other plates: drawn whenever the HUD is
	}

	virtual void Init();

	virtual void ApplySchemeSettings(vgui::IScheme* pScheme)
	{
		BaseClass::ApplySchemeSettings(pScheme);
		SetPaintBackgroundEnabled(false);
		m_hFont = pScheme->GetFont("Default", true);	// the run-complete box's
	}

	virtual bool ShouldDraw()
	{
		return m_nRows && Plat_FloatTime() < m_dUntil && CHudElement::ShouldDraw();
	}

	// The text, a line per row; a new one while the plate is up takes its place and its own 5 s.
	void MsgFunc_GhPlate(bf_read& msg)
	{
		char text[256];
		msg.ReadString(text, sizeof(text));
		m_nRows = 0;
		for (char* line = text; line && *line && m_nRows < GH_PLATE_ROWS; )
		{
			char* end = strchr(line, '\n');
			if (end)
				*end = 0;
			if (*line)
			{
				m_bWide[m_nRows] = false;
				for (const char* c = line; *c && !m_bWide[m_nRows]; ++c)
					m_bWide[m_nRows] = (*c & 0x80) != 0;
				V_UTF8ToUnicode(line, m_wszRow[m_nRows++], sizeof(m_wszRow[0]));
			}
			line = end ? end + 1 : NULL;
		}
		m_dUntil = Plat_FloatTime() + GH_PLATE_SECONDS;
	}

	// Before the frame's paint, so the box is where it belongs from its first frame. The run-complete box's
	// measures: a row of padding at the sides, half a row above and below, a quarter between rows.
	virtual void OnThink()
	{
		if (!m_hFont)
			return;
		int sw, sh;
		vgui::surface()->GetScreenSize(sw, sh);
		const int tall = vgui::surface()->GetFontTall(m_hFont);
		m_hWideFont = GhPlate_WideFont(tall);
		if (!m_hWideFont)
			m_hWideFont = m_hFont;
		int wide = 0;
		for (int i = 0; i < m_nRows; ++i)
			wide = Max(wide, RowWide(i));
		const int boxW = wide + tall * 2;
		const int boxH = m_nRows * tall + (m_nRows - 1) * (tall / 4) + (tall / 2) * 2;
		int y = GhGetPlateStackAnchorY(this) - tall - GhGetCheatsWarningReserve() - boxH;
		const int runComplete = GhPlate_RunCompleteTop(GetVParent());
		if (runComplete >= 0)
			y = runComplete - tall - boxH;
		SetBounds(clamp((sw - boxW) / 2, 0, Max(0, sw - boxW)), clamp(y, 0, Max(0, sh - boxH)), boxW, boxH);
	}

	virtual void Paint()
	{
		if (!m_hFont)
			return;
		int boxW, boxH;
		GetSize(boxW, boxH);
		const int tall = vgui::surface()->GetFontTall(m_hFont);
		const Color blue(75, 159, 250, 255);	// HLSR #4b9ffa, the run-complete box's
		vgui::surface()->DrawSetColor(Color(0, 0, 0, 175));
		vgui::surface()->DrawFilledRect(0, 0, boxW, boxH);
		// Its border blinks as that box's does (1.2 Hz).
		vgui::surface()->DrawSetColor(Color(blue.r(), blue.g(), blue.b(), fmodf(gpGlobals->realtime * 1.2f, 1.0f) < 0.5f ? 235 : 140));
		vgui::surface()->DrawOutlinedRect(0, 0, boxW, boxH);
		vgui::surface()->DrawSetTextColor(blue);
		for (int i = 0; i < m_nRows; ++i)
		{
			vgui::surface()->DrawSetTextFont(RowFont(i));
			vgui::surface()->DrawSetTextPos((boxW - RowWide(i)) / 2, tall / 2 + i * (tall + tall / 4));
			vgui::surface()->DrawPrintText(m_wszRow[i], (int)wcslen(m_wszRow[i]));
		}
	}

private:
	int RowWide(int row)
	{
		int w = 0, h = 0;
		vgui::surface()->GetTextSize(RowFont(row), m_wszRow[row], w, h);
		return w;
	}

	vgui::HFont RowFont(int row) { return m_bWide[row] && m_hWideFont ? m_hWideFont : m_hFont; }

	vgui::HFont m_hFont;		// the scheme's Default
	vgui::HFont m_hWideFont;	// this frame's GhPlate_WideFont, from OnThink
	wchar_t m_wszRow[GH_PLATE_ROWS][256];	// a whole message fits a row
	bool m_bWide[GH_PLATE_ROWS];	// the row has letters past ASCII
	int m_nRows;
	double m_dUntil;	// Plat_FloatTime when it goes
};

DECLARE_HUDELEMENT(CHudGhPlate);
DECLARE_HUD_MESSAGE(CHudGhPlate, GhPlate);

void CHudGhPlate::Init()
{
	HOOK_HUD_MESSAGE(CHudGhPlate, GhPlate);
}
