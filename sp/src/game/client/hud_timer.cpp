#include "cbase.h"
#include "hudelement.h"
#include "hud_numericdisplay.h"
#include "hud_macros.h"
#include "iclientmode.h"
#include "ienginevgui.h"
#include "gh_hud_color.h"
#include "view.h"
#include "gh_demo_client_api.h"
#include "gh_demo_hud_clock.h"
#include "gh_time_format.h"
#include "../server/gh_livesplit_detect.h"	// GhLsd_PipeDeniedText, the server's own words for source 3

using namespace vgui;

#include <vgui_controls/Panel.h>
#include <vgui_controls/Frame.h>
#include <vgui/IScheme.h>
#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>
#include <vgui_controls/AnimationController.h>

#include "vgui_helpers.h"
#include "gh_plate.h"	// the text plate (why a run did not start): a HUD element of its own

#define BUFSIZE (sizeof("00:00:00.0000")+1)

static ConVar bla_timer("gh_timer", "1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Turn the timer display on/off");

// Same layout controls as the speedmeter, so both HUD plates can be placed by
// hand. Re-asserted every frame for the same reason: LoadControlSettings runs
// again on every resolution change and on hud_reloadscheme.
static ConVar gh_timer_align("gh_timer_align", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Screen anchor the timer offsets are measured from. 0 = leave it where the layout put it, 1-3 = top left/center/right, 4-6 = middle left/center/right, 7-9 = bottom left/center/right.");

static ConVar gh_timer_x("gh_timer_x", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Horizontal offset from the gh_timer_align anchor, in HudLayout units (640x480 space, so it scales with the resolution).");

static ConVar gh_timer_y("gh_timer_y", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Vertical offset from the gh_timer_align anchor, in HudLayout units (640x480 space, so it scales with the resolution).");

static ConVar gh_timer_bg("gh_timer_bg", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Draw the plate behind the timer. 0 leaves just the digits. Independent of gh_hud_bg.");

// Drawn directly under the timer plate, so it travels with gh_timer_align/_x/_y
// like the LIVE caption above it. Only ever shown while LiveSplit is actually
// feeding the clock - there is no delta to report from our own timer.
static ConVar gh_timer_mirror_splits("gh_timer_mirror_splits", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Show LiveSplit's split delta (+/- against the comparison) under the timer.");

static ConVar gh_timer_mirror_splits_bold("gh_timer_mirror_splits_bold", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Draw the split delta in bold.");

//-----------------------------------------------------------------------------
// LiveSplit answers getdelta with a raw .NET TimeSpan - "00:00:06.1000000"
// or "-00:00:13.6000000" - not the short "+6.1" its own window shows. Printing
// that verbatim gave a wall of zeroes, and the sign was unusable too: the server
// omits '+' entirely, so "behind" arrives completely unsigned.
//
// Reformatted the way a runner reads it: seconds with one decimal under a minute,
// m:ss above, h:mm:ss above an hour, and an explicit sign either way.
//-----------------------------------------------------------------------------
static void GhFormatSplitDelta(const char* pszRaw, char* pOut, int nOutSize, bool& bOutAhead)
{
	pOut[0] = 0;
	bOutAhead = false;
	if (!pszRaw || !pszRaw[0])
		return;

	const char* p = pszRaw;
	if (*p == '-')
	{
		bOutAhead = true;	// ahead of the comparison
		p++;
	}
	else if (*p == '+')
	{
		p++;
	}

	int h = 0, m = 0, s = 0;
	int nFrac = 0;			// tenths
	// "HH:MM:SS.fffffff" - sscanf stops cleanly if the fraction is absent.
	if (sscanf(p, "%d:%d:%d", &h, &m, &s) != 3)
		return;

	const char* pDot = Q_strstr(p, ".");
	if (pDot && pDot[1])
		nFrac = (pDot[1] - '0');
	if (nFrac < 0 || nFrac > 9)
		nFrac = 0;

	const char cSign = bOutAhead ? '-' : '+';

	if (h > 0)
		Q_snprintf(pOut, nOutSize, "%c%d:%02d:%02d", cSign, h, m, s);
	else if (m > 0)
		Q_snprintf(pOut, nOutSize, "%c%d:%02d", cSign, m, s);
	else
		Q_snprintf(pOut, nOutSize, "%c%d.%d", cSign, s, nFrac);
}

// gh_timer_mode lived here and promised splits by chapter and by level. The
// only code that ever read it was CHudTimer::getPos, which was commented out
// with all three cases left empty - so the convar was a setting that did
// nothing, archived into every player's config where it kept advertising a
// feature that was never written. Removed rather than documented.

class CHudTimer : public CHudElement, public Panel
{
	DECLARE_CLASS_SIMPLE(CHudTimer, Panel);

public:
	CHudTimer(const char* pElementName);
	virtual void Init();
	virtual void VidInit()
	{

		/*const char* charray[68] = {
			"d1_trainstation_01",
			"d1_trainstation_02",
			"d1_trainstation_03",
			"d1_trainstation_04",
			"d1_trainstation_05",
			"d1_trainstation_06",
			"d1_canals_01",
			"d1_canals_01a",
			"d1_canals_02",
			"d1_canals_03",
			"d1_canals_05",
			"d1_canals_06",
			"d1_canals_07",
			"d1_canals_08",
			"d1_canals_09",
			"d1_canals_10",
			"d1_canals_11",
			"d1_canals_12",
			"d1_canals_13",
			"d1_eli_01",
			"d1_eli_02",
			"d1_town_01",
			"d1_town_01a",
			"d1_town_02",
			"d1_town_02a",
			"d1_town_03",
			"d1_town_04",
			"d1_town_05",
			"d2_coast_01",
			"d2_coast_03",
			"d2_coast_04",
			"d2_coast_05",
			"d2_coast_07",
			"d2_coast_08",
			"d2_coast_09",
			"d2_coast_10",
			"d2_coast_11",
			"d2_coast_12",
			"d2_prison_01",
			"d2_prison_02",
			"d2_prison_03",
			"d2_prison_04",
			"d2_prison_05",
			"d2_prison_06",
			"d2_prison_07",
			"d2_prison_08",
			"d3_c17_01",
			"d3_c17_02",
			"d3_c17_03",
			"d3_c17_04",
			"d3_c17_05",
			"d3_c17_06a",
			"d3_c17_06b",
			"d3_c17_07",
			"d3_c17_08",
			"d3_c17_09",
			"d3_c17_10a",
			"d3_c17_10b",
			"d3_c17_11",
			"d3_c17_12",
			"d3_c17_12b",
			"d3_c17_13",
			"d3_citadel_01",
			"d3_citadel_02",
			"d3_citadel_03",
			"d3_citadel_04",
			"d3_citadel_05",
			"d3_breen_01"
		};*/
		//Reset();
	}
	static bool HiddenForMenu()
	{
		if (engine->IsLevelMainMenuBackground())
			return true;
		// Hide on the main menu / Esc pause menu so the timer never collides with
		// the title logo, while keeping it visible during saveloads/map loads.
		if (!engine->IsDrawingLoadingImage() && enginevgui && enginevgui->IsGameUIVisible())
			return true;
		return false;
	}
	virtual void Reset();
	virtual bool ShouldDraw()
	{
		if (HiddenForMenu())
			return false;
		return bla_timer.GetBool() && CHudElement::ShouldDraw();
	}
	void MsgFunc_BlaTimer_Time(bf_read& msg);

	virtual void ApplySchemeSettings(vgui::IScheme* pScheme);
	virtual void Paint();

	// Captures the bounds the layout just handed us - that is the align-0
	// anchor and the size every preset positions against.
	virtual void ApplySettings(KeyValues* inResourceData)
	{
		BaseClass::ApplySettings(inResourceData);
		// Position only. ApplyLayoutConVars measures the plate live, because
		// ApplySchemeSettings grows this panel afterwards to fit the LiveSplit
		// caption - caching the size here would anchor against the wrong height.
		GetPos(m_nResX, m_nResY);
		m_bHaveResBounds = true;
	}

private:
	void ApplyLayoutConVars();
	// The visible plate in panel coordinates - the same arithmetic Paint uses,
	// measured on a reference string (the format is fixed and the digits are
	// tabular). The panel itself is far wider than the plate, so anything that
	// aligns or clamps has to go by this, not by the panel bounds.
	void GetPlateRect(int& px, int& py, int& pw, int& ph);

	bool m_bHaveResBounds;
	int m_nResX, m_nResY;
	int m_nDeltaReserve;	// room under the plate for the split delta line
	int initialTall;
	vgui::HFont m_hTimerFont;	// proportional -> same relative size on 1080p/1440p/4K
	float m_flSecondsTime;
	float totalTicks;
	bool m_bHaveTimeMessage;
	int m_iLastDemoTick,m_iMessageDemoTick;
	// Paint-time extrapolation: the server composes BlaTimer_Time one server
	// frame before it is drawn here, so the raw value lags "now" by ~10-20ms
	// (visible next to LiveSplit in gh_timer_mirror mode). While the clock is
	// advancing, Paint() adds the message age to land on the current value.
	bool m_bTimeAdvancing;
	double m_dTimeRecvStamp;
	float m_flTimeRecvGameTime;	// gpGlobals->curtime when that message arrived
	// Источник последнего полученного значения. Сервер помечает каждое
	// сообщение BlaTimer_Time: 1 — время пришло из LiveSplit, 0 — своё.
	// По этому признаку рисуется подпись над таймером, поэтому она не может
	// соврать: пропал LiveSplit — сервер шлёт 0, подпись исчезает сама.
	bool m_bMirroringLiveSplit;
	// Raw source byte from the server: 0 = own clock, 1 = LiveSplit,
	// 2 = mirror enabled but LiveSplit silent, 3 = the same because LiveSplit's
	// pipe refuses the game (LiveSplit as administrator). Kept alongside the bool so the
	// caption can tell "mirroring" apart from "mirroring, nothing arriving".
	int m_nTimeSource;
	char m_szSplitDelta[24];	// verbatim from LiveSplit; empty = draw nothing
	bool m_bSplitGold;		// the segment just finished beat its best
	vgui::HFont m_hMirrorFont;
	vgui::HFont m_hMirrorFontBold;	// same size, bold - for the split delta
	int m_nLabelReserve;	// высота полосы под подпись, резервируется всегда
	int m_nLabelPadY;
	wchar_t m_pwCurrentTime[BUFSIZE];
	char m_pszString[BUFSIZE];
	CUtlMap<const char*, float> map;

protected:
	CPanelAnimationVar(float, m_flBlur, "Blur", "0");
	CPanelAnimationVar(Color, m_TextColor, "TextColor", "FgColor");
	CPanelAnimationVar(Color, m_Ammo2Color, "Ammo2Color", "FgColor");

	CPanelAnimationVar(HFont, m_hNumberFont, "NumberFont", "HudNumbers");
	CPanelAnimationVar(HFont, m_hNumberGlowFont, "NumberGlowFont",
		"HudNumbersGlow");
	CPanelAnimationVar(HFont, m_hSmallNumberFont, "SmallNumberFont",
		"HudNumbersSmall");
	CPanelAnimationVar(HFont, m_hTextFont, "TextFont", "Default");

	CPanelAnimationVarAliasType(float, text_xpos, "text_xpos", "8",
		"proportional_float");
	CPanelAnimationVarAliasType(float, text_ypos, "text_ypos", "20",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit_xpos, "digit_xpos", "50",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit_ypos, "digit_ypos", "2",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit2_xpos, "digit2_xpos", "98",
		"proportional_float");
	CPanelAnimationVarAliasType(float, digit2_ypos, "digit2_ypos", "16",
		"proportional_float");
};

DECLARE_HUDELEMENT(CHudTimer);
DECLARE_HUD_MESSAGE(CHudTimer, BlaTimer_Time);

CHudTimer::CHudTimer(const char* pElementName) :
	CHudElement(pElementName), Panel(NULL, "HudTimer")
{
	SetParent(g_pClientMode->GetViewport());
	SetPaintBackgroundEnabled(false);

	m_bHaveResBounds = false;
	m_nResX = m_nResY = 0;
	m_nDeltaReserve = 0;
}

void CHudTimer::Init()
{
	HOOK_HUD_MESSAGE(CHudTimer, BlaTimer_Time);
	initialTall = 48;
	m_hTimerFont = 0;
	m_hMirrorFont = 0;
	m_hMirrorFontBold = 0;
	m_nLabelReserve = 0;
	m_nLabelPadY = 0;
	m_nDeltaReserve = 0;
	m_bTimeAdvancing = false;
	m_bMirroringLiveSplit = false;
	m_nTimeSource = 0;
	m_szSplitDelta[0] = 0;
	m_bSplitGold = false;
	m_dTimeRecvStamp = 0.0;
	m_flTimeRecvGameTime = 0.0f;
	Reset();
}

// Use a PROPORTIONAL font so the timer keeps the same relative size across
// resolutions. Non-proportional scheme fonts pick a fixed pixel tier, which is
// why the timer looked fine on 1080p but tiny on 1440p/4K.
void CHudTimer::ApplySchemeSettings(vgui::IScheme* pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	// Dedicated bigger proportional timer font (ClientScheme.res). Falls back to
	// the old Default font, then the layout's TextFont, if it isn't present.
	m_hTimerFont = pScheme->GetFont("GhostTimerFont", true /*proportional*/);
	if (!m_hTimerFont)
		m_hTimerFont = pScheme->GetFont("Default", true /*proportional*/);
	if (!m_hTimerFont)
		m_hTimerFont = m_hTextFont;

	// Мелкий шрифт для подписи над таймером. Пропорциональный — по той же
	// причине, что и основной: иначе на 1440p и 4K подпись уезжает в пиксель.
	m_hMirrorFont = pScheme->GetFont("DefaultVerySmall", true /*proportional*/);
	if (!m_hMirrorFont)
		m_hMirrorFont = pScheme->GetFont("DefaultSmall", true /*proportional*/);
	if (!m_hMirrorFont)
		m_hMirrorFont = pScheme->GetFont("Default", true /*proportional*/);
	if (!m_hMirrorFont)
		m_hMirrorFont = m_hTextFont;

	// Bold variant for the split delta. The mod's scheme has no "DefaultBold"
	// at all, so asking for it always fell through to m_hMirrorFont and
	// gh_timer_mirror_splits_bold changed nothing. HudLabelBold is the mod's own
	// bold face (weight 700, no additive step, the same sizes as
	// DefaultVerySmall from 768 lines up), so the delta keeps its size and only
	// gains the weight.
	m_hMirrorFontBold = pScheme->GetFont("HudLabelBold", true /*proportional*/);
	if (!m_hMirrorFontBold)
		m_hMirrorFontBold = pScheme->GetFont("DefaultBold", true /*proportional*/);
	if (!m_hMirrorFontBold)
		m_hMirrorFontBold = m_hMirrorFont;

	// Место под подпись резервируется всегда, даже когда её не рисуют.
	//
	// Иначе таймер прыгал бы вверх-вниз каждый раз, когда LiveSplit
	// подключается или отваливается. Резерв — высота строки плюс её отступы,
	// это порядка десятка пикселей: таймер стоит чуть ниже прежнего, но
	// стоит неподвижно.
	int lw = 0, lh = 0;
	surface()->GetTextSize(m_hMirrorFont, L"LiveSplit:", lw, lh);
	m_nLabelPadY = lh / 6;
	m_nLabelReserve = lh + m_nLabelPadY * 2 + 2;

	// В HudLayout.res этой панели нет, поэтому границы у неё маленькие и всё,
	// что выходит за них, обрезается — из-за этого подпись и не влезла.
	// Задаём их явно, с запасом под подпись сверху и плашку таймера снизу.
	int x = 0, y = 0, wide = 0, tall = 0;
	GetBounds(x, y, wide, tall);
	// Room for the caption above, the digits, and the split delta below. vgui
	// clips Paint to the panel bounds, so anything not reserved here is simply
	// sliced off - the delta line was invisible until it was accounted for.
	// Reserve for the taller of the two, so toggling gh_timer_mirror_splits_bold
	// cannot start clipping the line it just enlarged.
	const int deltaReserve = Max(surface()->GetFontTall(m_hMirrorFont),
								 surface()->GetFontTall(m_hMirrorFontBold)) + m_nLabelPadY * 2 + 4;
	m_nDeltaReserve = deltaReserve;
	int need = m_nLabelReserve + (int)text_ypos + surface()->GetFontTall(m_hTimerFont) * 2 + deltaReserve;
	// At least as wide as the plate too: a big proportional timer font at 4K
	// outgrows 320 px, and vgui would slice the plate's right edge off.
	int px = 0, py = 0, pw = 0, ph = 0;
	GetPlateRect(px, py, pw, ph);
	const int needWide = Max(320, px + pw);
	if (tall < need || wide < needWide)
		SetBounds(x, y, Max(wide, needWide), need);

	ApplyLayoutConVars();
}

void CHudTimer::GetPlateRect(int& px, int& py, int& pw, int& ph)
{
	HFont font = m_hTimerFont ? m_hTimerFont : m_hTextFont;
	int tw = 0, th = 0;
	surface()->GetTextSize(font, L"00:00:00.000", tw, th);
	const int padX = th / 2;
	const int padY = th / 4;
	px = Max(0, (int)text_xpos - padX);
	py = Max(0, (int)text_ypos - padY + m_nLabelReserve);
	pw = tw + padX * 2;
	ph = th + padY * 2;
}

//-----------------------------------------------------------------------------
// Purpose: Re-applies gh_timer_align/_x/_y on top of whatever the layout last
//			set. Same shape as the speedmeter's version (bla_speedmeter.cpp),
//			but measured on the drawn plate rather than the panel.
//-----------------------------------------------------------------------------
void CHudTimer::ApplyLayoutConVars()
{
	if (!m_bHaveResBounds)
		return;

	const int align = clamp(gh_timer_align.GetInt(), 0, 9);

	const int dx = vgui::scheme()->GetProportionalScaledValueEx(GetScheme(), gh_timer_x.GetInt());
	const int dy = vgui::scheme()->GetProportionalScaledValueEx(GetScheme(), gh_timer_y.GetInt());

	// Align and clamp by what is actually drawn, not by the panel. The panel is
	// at least 320 px wide and reserves rows above and below, while the plate is
	// drawn from text_xpos - padX at its own width - so centring the panel left
	// the plate visibly off centre, and right-aligning it left a gap at the edge.
	// Horizontally that is the plate. Vertically it is the whole stack: the
	// LIVE caption band at the panel's top down to the split delta line under
	// the plate, so neither can be pushed off screen.
	int px = 0, py = 0, pw = 0, ph = 0;
	GetPlateRect(px, py, pw, ph);
	const int stackBottom = py + ph + m_nDeltaReserve;

	int x = m_nResX;
	int y = m_nResY;

	int sw, sh;
	surface()->GetScreenSize(sw, sh);

	if (align > 0)
	{
		const int col = (align - 1) % 3;		// 0 = left, 1 = center, 2 = right
		const int row = (align - 1) / 3;		// 0 = top,  1 = middle, 2 = bottom

		x = (col == 0) ? -px : (col == 1) ? (sw - pw) / 2 - px : (sw - pw) - px;
		y = (row == 0) ? 0 : (row == 1) ? (sh - ph) / 2 - py : (sh - stackBottom);
	}

	// The panel's empty margins may leave the screen; the plate may not.
	x = clamp(x + dx, -px, Max(-px, sw - (px + pw)));
	y = clamp(y + dy, 0, Max(0, sh - stackBottom));

	int curX, curY;
	GetPos(curX, curY);
	if (curX != x || curY != y)
		SetPos(x, y);
}

// Runs on every ResetHUD (each load) as well as from Init. Live, it clears only
// the seconds and ticks, as it always did: the mirror source, the split delta
// and its gold mark stay until the next BlaTimer_Time replaces them (clearing
// them blanked the LIVE caption and the delta after every load, and re-printed
// the "LiveSplit is not answering" warning). The rest is demo playback state.
void CHudTimer::Reset()
{
	m_flSecondsTime = 0.0f;
	totalTicks = 0;
	m_bHaveTimeMessage = false;
	m_iLastDemoTick=m_iMessageDemoTick=-1;
}


void CHudTimer::MsgFunc_BlaTimer_Time(bf_read& msg)
{
	float newTicks = msg.ReadFloat();
	if(msg.IsOverflowed()||!GhInput::SaneNumber(newTicks,1e9f)||newTicks<0) {
		m_bHaveTimeMessage=false;
		return;
	}
	m_bHaveTimeMessage=true;
	m_iMessageDemoTick=engine->IsPlayingDemo()?engine->GetDemoPlaybackTick():-1;
	if(engine->IsPlayingDemo())
		GhDemoRenderTimerMessage(newTicks*(gpGlobals->interval_per_tick>0.0f?gpGlobals->interval_per_tick:0.01f));
	m_bTimeAdvancing = (newTicks > totalTicks);
	totalTicks = newTicks;
	m_dTimeRecvStamp = Plat_FloatTime();
	m_flTimeRecvGameTime = gpGlobals->curtime;

	// Признак источника дописан после float. Старый сервер его не шлёт, и
	// тогда ReadByte() упрётся в конец сообщения — проверка IsOverflowed()
	// оставляет прежнее поведение вместо мусора на экране.
	// 0 = own clock / mirror off, 1 = value came from LiveSplit,
	// 2 = mirror on but LiveSplit silent (still our clock), 3 = silent because
	// its pipe refuses the game (LiveSplit as administrator).
	int nSource = msg.ReadByte();
	const int nPrevSource = m_nTimeSource;
	m_nTimeSource = msg.IsOverflowed() ? 0 : nSource;
	m_bMirroringLiveSplit = (m_nTimeSource == 1);

	// Split delta, appended after the source byte by the mirror path only. A
	// message from an older server ends here, and IsOverflowed catches that -
	// so an absent field reads as "no delta", never as a stale one.
	m_szSplitDelta[0] = 0;
	m_bSplitGold = false;
	if (m_nTimeSource == 1)
	{
		char szDelta[24];
		msg.ReadString(szDelta, sizeof(szDelta));
		if (!msg.IsOverflowed())
		{
			Q_strncpy(m_szSplitDelta, szDelta, sizeof(m_szSplitDelta));

			// Gold flag, one byte further along. Same rule: an older server
			// stops before it, and a missing byte reads as "not a gold" rather
			// than as a leftover one.
			const int nGold = msg.ReadByte();
			if (!msg.IsOverflowed())
				m_bSplitGold = (nGold != 0);
		}
	}

	// Mirror requested but nothing coming back. Said once per transition, in the
	// console rather than on the HUD - it is a setup problem, not run state.
	if (m_nTimeSource == 2 && nPrevSource != 2)
	{
		Warning("gh_timer_mirror is on, but LiveSplit is not answering - showing the local clock.\n"
				"Start LiveSplit: a current version answers on its pipe \\\\.\\pipe\\LiveSplit by itself, an older one has no pipe - update it.\n");
	}
	// Never the update advice for a pipe that refuses the game: run both the same way.
	if (m_nTimeSource == 3 && nPrevSource != 3)
		Warning("%s", GhLsd_PipeDeniedText());
}

void CHudTimer::Paint(void)
{
	// Guard directly against main menu / pause menu (CHud::ProcessInput stops polling
	// ShouldDraw when GameUI is open), without hiding during saveloads where
	// IsInGame()/GetLocalPlayer() momentarily drop while IsDrawingLoadingImage() is true.
	if (!bla_timer.GetBool() || HiddenForMenu())
		return;

	ApplyLayoutConVars();
	const bool playingDemo=engine->IsPlayingDemo();
	const int demoTick=playingDemo?engine->GetDemoPlaybackTick():-1;
	if(GhDemoHud::MessageStaleAfterSeek(playingDemo,m_iLastDemoTick,demoTick,m_iMessageDemoTick)) {
		m_bHaveTimeMessage=false;totalTicks=0;m_bTimeAdvancing=false;
	}
	m_iLastDemoTick=demoTick;

	// Tick interval from the engine, not a hardcoded 0.010. The mirror path
	// divides LiveSplit's seconds by gpGlobals->interval_per_tick on the server
	// before sending, so using the same number here makes the round trip an
	// exact identity instead of "0.010 then back". It also stops the display
	// from running slow under -tickrate.
	const double dTick = (gpGlobals->interval_per_tick > 0.0f)
		? (double)gpGlobals->interval_per_tick : 0.010;

	// While advancing, add the message age so the drawn value matches "now"
	// (kills the one-server-frame lag vs LiveSplit in mirror mode).
	//
	// The age is GAME time, so it follows demo_timescale and stops with
	// demo_pause; wall time ran the clock ahead and back on every message of a
	// slowed demo. It is capped at one tick, because a tick is all the lag this
	// hides, and dropped once two ticks pass with no new message: the server
	// sends nothing after the clock stops (run finish, gh_stop), so the old
	// 250 ms wall cap let the final time count on and then jump back down.
	// The wall-clock check stays to drop it during loads.
	//
	// Only for LiveSplit's number (gh_timer_mirror): the game's own clock is whole run ticks
	// (BlaTimer::GetCurrentTime), drawn as they are so the HUD, the .run, the demo and the
	// LiveSplit block show the same milliseconds.
	float flExtrap = 0.0f;
	const double dWallAge = Plat_FloatTime() - m_dTimeRecvStamp;
	const float flGameAge = gpGlobals->curtime - m_flTimeRecvGameTime;
	const float flTick = (float)dTick;
	if (m_nTimeSource == 1 && m_bTimeAdvancing && dWallAge >= 0.0 && dWallAge < 0.25 &&
		flGameAge > 0.0f && flGameAge < flTick * 2.0f)
		flExtrap = Min(flGameAge, flTick);

	// Decompose from integer milliseconds, ROUNDED.
	//
	// The old chain recomputed m_flSecondsTime / 3600.0f three times and
	// multiplied back, losing float precision at every step, and then the final
	// (int) cast truncated: 12.4098 s printed as ".409" while LiveSplit rounded
	// the very same value to ".41", which read as the display being 1 ms behind.
	// Integer millisecond arithmetic in double has none of that drift.
	double dSeconds = (double)totalTicks * dTick + (double)flExtrap;
	bool recordedLocal=false;
	if(GhDemoHud::NeedsFallback(playingDemo,m_bHaveTimeMessage,totalTicks)) {
		float recordedSeconds=0;
		if(GhDemoGetRecordedHudTime(recordedSeconds)) { dSeconds=recordedSeconds;recordedLocal=true; }
	}
	if (dSeconds < 0.0)
		dSeconds = 0.0;
	m_flSecondsTime=(float)dSeconds;

	// The game's clock: whole ticks to milliseconds the way LiveSplit/SourceSplit quantise them
	// (gh_time_format.h). LiveSplit's own number and a recorded fallback stay rounded seconds.
	int64 nTotalMs = (m_nTimeSource != 1 && !recordedLocal)
		? GhRunTimeMs((long long)(totalTicks + 0.5f), (float)dTick)
		: (int64)(dSeconds * 1000.0 + 0.5);
	const int hours   = (int)(nTotalMs / 3600000); nTotalMs %= 3600000;
	const int minutes = (int)(nTotalMs / 60000);   nTotalMs %= 60000;
	const int seconds = (int)(nTotalMs / 1000);
	const int millis  = (int)(nTotalMs % 1000);

	Q_snprintf(m_pszString, sizeof(m_pszString), "%02d:%02d:%02d.%03d",
		hours,//hours
		minutes, //minutes
		seconds,//seconds
		millis);//millis

	g_pVGuiLocalize->ConvertANSIToUnicode(
		m_pszString, m_pwCurrentTime, sizeof(m_pwCurrentTime));

	// Draw the current time with the proportional timer font.
	// (The old code passed GetFontTall(...) - an int - into DrawSetTextFont,
	// which expects an HFont handle, so a bogus font got selected and its size
	// varied wildly with resolution. That was the "tiny timer on 2K" bug.)
	HFont font = m_hTimerFont ? m_hTimerFont : m_hTextFont;

	// Translucent black rounded box sized to the text, exactly like the
	// gh_speedmeter plate. DrawBox is the same routine the speedometer's
	// PaintBackgroundType 2 uses (rounded corner textures + fill), so the two
	// HUD plates look identical. Corner textures are loaded for every Panel via
	// ApplySchemeSettings, so this works without any HudLayout background.
	int tw, th;
	surface()->GetTextSize(font, m_pwCurrentTime, tw, th);
	int padX = th / 2;
	int padY = th / 4;

	// Верх плашки таймера опущен на зарезервированную полосу: над ней живёт
	// подпись источника. Резерв постоянный, поэтому таймер не двигается,
	// когда LiveSplit подключается или отваливается.
	int x0 = (int)text_xpos - padX;
	int y0 = (int)text_ypos - padY + m_nLabelReserve;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	int boxW = tw + padX * 2;
	int boxH = th + padY * 2;

	// Подпись рисуется ТОЛЬКО когда цифры действительно пришли из LiveSplit
	// (источник 1). Источник 2 — зеркало включено, но LiveSplit молчит — это
	// наши собственные часы, и подписи быть не должно: она сообщала бы источник,
	// которому число не принадлежит. Диагностика молчащего зеркала ушла в
	// консоль, чтобы не держать на экране постоянную надпись об ошибке.
	if (!recordedLocal && m_nTimeSource == 1)
	{
		// ASCII on purpose: this file is UTF-8 without a BOM, and VS2013 reads
		// such sources in the system ANSI codepage - Cyrillic inside a wide
		// literal would come out as garbage on screen. The Russian text in this
		// file is all in comments, which the compiler throws away.
		const wchar_t* const pwMirrorLabel = L"LIVE";
		HFont small = m_hMirrorFont ? m_hMirrorFont : font;

		int lw = 0, lh = 0;
		surface()->GetTextSize(small, pwMirrorLabel, lw, lh);

		int labelPadX = padX;	// левый край совпадает с плашкой таймера
		int labelBoxH = lh + m_nLabelPadY * 2;
		int labelBoxY = y0 - labelBoxH - 2;
		if (labelBoxY < 0) labelBoxY = 0;

		// The timer hand-draws its own boxes instead of using
		// Panel::PaintBackground, so the central override in CHudNumericDisplay
		// never reached it.
		//
		// gh_timer_bg alone decides, deliberately. The plate used to answer to
		// the global gh_hud_bg as well, which meant clearing the plates off the
		// health and ammo blocks also took the one behind the clock - and the
		// clock is the one thing a runner reads against bright scenery, so it is
		// the last plate anyone wants gone. It has its own switch for exactly
		// this, and now that switch is the whole answer.
		if (gh_timer_bg.GetBool())
			DrawBox(x0, labelBoxY, lw + labelPadX * 2, labelBoxH, Color(0, 0, 0, 170), 1.0f);

		surface()->DrawSetTextFont(small);
		surface()->DrawSetTextColor(GH_GetHudColor(GetFgColor()));
		surface()->DrawSetTextPos(x0 + labelPadX, labelBoxY + m_nLabelPadY);
		surface()->DrawPrintText(pwMirrorLabel, wcslen(pwMirrorLabel));
	}

	if (gh_timer_bg.GetBool())
		DrawBox(x0, y0, boxW, boxH, Color(0, 0, 0, 170), 1.0f);

	surface()->DrawSetTextFont(font);
	surface()->DrawSetTextColor(GH_GetHudColor(GetFgColor()));
	surface()->DrawSetTextPos(text_xpos, y0 + padY);
	surface()->DrawPrintText(m_pwCurrentTime, wcslen(m_pwCurrentTime));

	// --- Split delta, directly under the timer plate ------------------------
	// Anchored to y0/x0 like the LIVE caption above, so gh_timer_align/_x/_y
	// move the whole stack as one. Only drawn when the digits themselves came
	// from LiveSplit: our own clock has nothing to compare against.
	if (!recordedLocal && m_nTimeSource == 1 && gh_timer_mirror_splits.GetBool() && m_szSplitDelta[0])
	{
		char szDelta[32];
		bool bAhead = false;
		GhFormatSplitDelta(m_szSplitDelta, szDelta, sizeof(szDelta), bAhead);

		if (szDelta[0])
		{
			const bool bBold = gh_timer_mirror_splits_bold.GetBool();
			HFont small = bBold
				? (m_hMirrorFontBold ? m_hMirrorFontBold : (m_hMirrorFont ? m_hMirrorFont : font))
				: (m_hMirrorFont ? m_hMirrorFont : font);

			wchar_t pwDelta[32];
			g_pVGuiLocalize->ConvertANSIToUnicode(szDelta, pwDelta, sizeof(pwDelta));

			int dw = 0, dh = 0;
			surface()->GetTextSize(small, pwDelta, dw, dh);

			const int deltaBoxH = dh + m_nLabelPadY * 2;
			const int deltaBoxY = y0 + boxH + 2;

			if (gh_timer_bg.GetBool())
				DrawBox(x0, deltaBoxY, dw + padX * 2, deltaBoxH, Color(0, 0, 0, 170), 1.0f);

			// LiveSplit's own colours, and deliberately not the mod's: these
			// three are the meaning of the number, not decoration, so
			// gh_hud_color does not reach them. Ahead of the comparison is
			// green, behind is red, and a gold beats both - LiveSplit paints a
			// best-ever segment gold whichever side of the comparison it landed
			// on, and so does this.
			Color col = bAhead
				? Color(80, 220, 80, 255)
				: Color(235, 70, 70, 255);
			if (m_bSplitGold)
				col = Color(214, 175, 54, 255);

			surface()->DrawSetTextFont(small);
			surface()->DrawSetTextColor(col);
			surface()->DrawSetTextPos(x0 + padX, deltaBoxY + m_nLabelPadY);
			surface()->DrawPrintText(pwDelta, wcslen(pwDelta));
		}
	}
}
