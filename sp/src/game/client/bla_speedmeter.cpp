#include "cbase.h"
#include "hudelement.h"
#include "hud_numericdisplay.h"
#include "iclientmode.h"
#include "iclientvehicle.h"

#include <vgui_controls/Panel.h>
#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>

#include "vphysics_interface.h"
#include "c_prop_vehicle.h"

using namespace vgui;

//Credit CZF!

static ConVar gh_speedmeter("gh_speedmeter", "1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Turn the speedmeter on/off");

static ConVar gh_speedmeter_hvel("gh_speedmeter_hvel", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE), "If set to 1, doesn't take the vertical velocity component into account.");

// Set by CHudSpeedMeter's constructor so the hardcoded cheats-warning box can
// anchor itself directly above the speedometer, wherever HudLayout.res puts it.
static vgui::Panel* g_pSpeedMeterPanel = NULL;

// Exposed (external linkage) so the run-complete notification in another file
// can anchor to the speedometer as well.
vgui::Panel* GhGetSpeedMeterPanel() { return g_pSpeedMeterPanel; }

class CHudSpeedMeter : public CHudElement, public CHudNumericDisplay
{
	DECLARE_CLASS_SIMPLE(CHudSpeedMeter, CHudNumericDisplay);

public:
	CHudSpeedMeter(const char* pElementName);
	virtual void Init()
	{
		Reset();
	}
	virtual void VidInit()
	{
		Reset();
	}
	virtual void Reset()
	{
		SetLabelText(L"UPS");
		SetDisplayValue(0);
	}
	virtual bool ShouldDraw()
	{
		// Hidden while ghost-spectating - the spectator bar shows the GHOST's
		// UPS instead. Comes back on its own when spectate ends (any exit path,
		// including a plain `disconnect`).
		extern bool GhostSpec_ClientSpectating();
		if (GhostSpec_ClientSpectating())
			return false;
		return gh_speedmeter.GetBool() && CHudElement::ShouldDraw();
	}
	virtual void OnThink();
};

DECLARE_HUDELEMENT(CHudSpeedMeter);

CHudSpeedMeter::CHudSpeedMeter(const char* pElementName) :
	CHudElement(pElementName), CHudNumericDisplay(NULL, "HudSpeedMeter")
{
	SetParent(g_pClientMode->GetViewport());
	SetHiddenBits(HIDEHUD_PLAYERDEAD);
	g_pSpeedMeterPanel = this;
}

//-----------------------------------------------------------------------------
// Hardcoded "CHEATS ARE ENABLED" warning box, placed just above the speedometer.
// Position/size/visibility are set in code every frame, so it can NOT be moved,
// hidden or removed via HudLayout.res or any resource file. Blinks ~1Hz while
// sv_cheats is on.
//-----------------------------------------------------------------------------
class CHudCheatsWarning : public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE(CHudCheatsWarning, vgui::Panel);

public:
	CHudCheatsWarning(const char* pElementName);
	virtual void ApplySchemeSettings(vgui::IScheme* pScheme);
	virtual bool ShouldDraw();
	virtual void Paint();

private:
	vgui::HFont m_hBigFont;
	vgui::HFont m_hSmallFont;
};

DECLARE_HUDELEMENT(CHudCheatsWarning);

CHudCheatsWarning::CHudCheatsWarning(const char* pElementName)
	: CHudElement(pElementName), vgui::Panel(NULL, "HudCheatsWarning")
{
	SetParent(g_pClientMode->GetViewport());
	SetPaintBackgroundEnabled(false);
	SetHiddenBits(0);	// always allowed to draw (subject to ShouldDraw below)
	m_hBigFont = 0;
	m_hSmallFont = 0;
}

void CHudCheatsWarning::ApplySchemeSettings(vgui::IScheme* pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	m_hBigFont = pScheme->GetFont("DefaultBold", true);
	if (!m_hBigFont) m_hBigFont = pScheme->GetFont("Default", true);
	m_hSmallFont = pScheme->GetFont("DefaultSmall", true);
	if (!m_hSmallFont) m_hSmallFont = pScheme->GetFont("Default", true);
}

bool CHudCheatsWarning::ShouldDraw()
{
	static ConVarRef sv_cheats("sv_cheats");
	if (!sv_cheats.IsValid() || !sv_cheats.GetBool())
		return false;
	// Suppress on the scripted ending maps where the game itself enables cheats.
	const char* level = engine ? engine->GetLevelName() : NULL;
	if (level && (Q_stristr(level, "d3_citadel_05") || Q_stristr(level, "d3_breen_01")))
		return false;
	// Blink: visible for the first half of each second.
	if (fmod((double)gpGlobals->realtime, 1.0) >= 0.5)
		return false;
	return CHudElement::ShouldDraw();
}

void CHudCheatsWarning::Paint()
{
	int sw, sh;
	surface()->GetScreenSize(sw, sh);

	const wchar_t* line1 = L"CHEATS ARE ENABLED";
	const wchar_t* line2 = L"run 'sv_cheats 0'";

	// Measure the text (proportional fonts scale with resolution, so this fits
	// on 1080p, 1440p, etc. automatically).
	int tw1 = 0, th1 = 0, tw2 = 0, th2 = 0;
	surface()->GetTextSize(m_hBigFont, line1, tw1, th1);
	surface()->GetTextSize(m_hSmallFont, line2, tw2, th2);

	// Box auto-sized to the widest line + padding, so text is never clipped.
	int padX = th1;                 // scale padding to the font size
	int padY = th1 / 2;
	int gap  = th1 / 4;
	int w = Max(tw1, tw2) + padX * 2;
	int h = th1 + gap + th2 + padY * 2;

	// Position: directly above the speedometer, centered on it. We read the
	// speedometer panel's live bounds (set by HudLayout.res) so the box tracks
	// wherever the UPS meter actually is. Falls back to a fixed spot if the
	// speedometer isn't available for some reason.
	int boxGap = th1;	// vertical gap between the box and the speedometer top
	int x, y;
	if (g_pSpeedMeterPanel)
	{
		int sx, sy, sWide, sTall;
		g_pSpeedMeterPanel->GetBounds(sx, sy, sWide, sTall);
		x = sx + (sWide - w) / 2;	// centered on the speedometer
		y = sy - boxGap - h;		// sitting just above it
	}
	else
	{
		x = (sw - w) / 2;
		y = (int)(sh * 0.70f) - h / 2;
	}
	SetBounds(x, y, w, h);	// re-asserted every frame -> not moveable via res

	// Translucent black box with a red outline.
	surface()->DrawSetColor(Color(0, 0, 0, 170));
	surface()->DrawFilledRect(0, 0, w, h);
	surface()->DrawSetColor(Color(255, 40, 40, 220));
	surface()->DrawOutlinedRect(0, 0, w, h);

	// "CHEATS ARE ENABLED" (bold red, centered).
	surface()->DrawSetTextFont(m_hBigFont);
	surface()->DrawSetTextColor(Color(255, 40, 40, 255));
	surface()->DrawSetTextPos((w - tw1) / 2, padY);
	surface()->DrawPrintText(line1, wcslen(line1));

	// "run 'sv_cheats 0'" (small, centered below).
	surface()->DrawSetTextFont(m_hSmallFont);
	surface()->DrawSetTextColor(Color(255, 180, 180, 255));
	surface()->DrawSetTextPos((w - tw2) / 2, padY + th1 + gap);
	surface()->DrawPrintText(line2, wcslen(line2));
}

void CHudSpeedMeter::OnThink()
{
	// ScriptedSnark: I had to rewrite this code a little bit
	// so it will work correctly in SDK 2013
	Vector velocity(0, 0, 0);
	C_BasePlayer* player = C_BasePlayer::GetLocalPlayer();
	int displayValue = 0;

	if (player)
	{
		if (player->IsInAVehicle())
		{
			C_PropVehicleDriveable* veh = (C_PropVehicleDriveable*)player->GetVehicle();
			if (veh)
				displayValue = veh->GetSpeed();
		}
		else
		{
			velocity = player->GetLocalVelocity();

			// Remove the vertical component if necessary
			if (gh_speedmeter_hvel.GetBool())
			{
				velocity.z = 0;
			}

			displayValue = velocity.Length();
		}

		SetDisplayValue(displayValue);
	}
}