#include "cbase.h"
#include "hudelement.h"
#include "hud_numericdisplay.h"
#include "hud_macros.h"
#include "iclientmode.h"
#include "iclientvehicle.h"

#include <vgui_controls/Panel.h>
#include <vgui/ISurface.h>
#include <vgui/ILocalize.h>
#include <vgui/IScheme.h>
#include "in_buttons.h"
#include "iinput.h"
#include "usercmd.h"
#include "gh_hud_color.h"
#include "gh_keyshud.h"
#include "gh_demo_viewer_state.h"
#include "ghost_keys.h"
#include "c_ghost_animating.h"
#include "inputsystem/iinputsystem.h"

#include "vphysics_interface.h"
#include "c_prop_vehicle.h"

using namespace vgui;

//Credit CZF!

static ConVar gh_speedmeter("gh_speedmeter", "1",
	FCVAR_CLIENTDLL | FCVAR_ARCHIVE,
	"Turn the speedmeter on/off");

static ConVar gh_speedmeter_hvel("gh_speedmeter_hvel", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE), "If set to 1, doesn't take the vertical velocity component into account.");

// Layout overrides. HudLayout.res still decides the default spot and the panel
// size; these move it from there. The values are re-asserted every frame because
// LoadControlSettings runs again on every resolution change and on
// hud_reloadscheme, which would otherwise silently undo a one-shot SetPos.
static ConVar gh_speedmeter_align("gh_speedmeter_align", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Screen anchor the speedmeter offsets are measured from. 0 = leave it where HudLayout.res put it, 1-3 = top left/center/right, 4-6 = middle left/center/right, 7-9 = bottom left/center/right.");

static ConVar gh_speedmeter_x("gh_speedmeter_x", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Horizontal offset from the gh_speedmeter_align anchor, in HudLayout units (640x480 space, so it scales with the resolution).");

static ConVar gh_speedmeter_y("gh_speedmeter_y", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Vertical offset from the gh_speedmeter_align anchor, in HudLayout units (640x480 space, so it scales with the resolution).");

static ConVar gh_speedmeter_bg("gh_speedmeter_bg", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Draw the plate behind the speedmeter. 0 leaves just the number floating on the screen.");

static ConVar gh_speedmeter_label("gh_speedmeter_label", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Draw the 'UPS' caption next to the number. 0 leaves only the number.");

// The plate stack's FIXED anchor.
//
// The number is where the speedometer's default HudLayout entry put its top
// (ypos 432 in 640x480 space), scaled to the current resolution - but that is
// its history, not a dependency. It is a constant, and nothing reads the
// speedometer's live bounds any more.
//
// It used to. The speedometer became user-positionable
// (gh_speedmeter_align/_x/_y), and hanging the plates off it meant a runner
// could drag them around by moving something else - or, as happened, straight
// on top of the UPS readout. Plates that carry a warning or a run's hash must
// not be movable by any setting at all, so they keep the spot they have always
// had whatever the meter does. The accessor that handed out the panel pointer
// is gone with the last caller.
int GhGetPlateStackAnchorY( vgui::Panel *pPanelForScheme )
{
	const int nSpeedMeterDefaultTop = 432;	// HudLayout.res HudSpeedMeter ypos
	return vgui::scheme()->GetProportionalScaledValueEx(
		pPanelForScheme ? pPanelForScheme->GetScheme() : vgui::scheme()->GetDefaultScheme(),
		nSpeedMeterDefaultTop );
}

// True only while a stock ending map's own scripted window is running. The
// shipped d3_citadel_05 and d3_breen_01 fire "sv_cheats 1" together with
// "host_timescale 10" to fast-forward a scripted ride, and later
// "host_timescale 1" + "sv_cheats 0", through point_servercommand. That window
// is the only thing the warning may stay quiet for: cheats typed by hand at
// normal speed anywhere on these maps still show the box. Exact map names, so
// backward_d3_breen_01 (which has no such script) or a custom *d3_breen_01*
// map cannot hide it either.
static bool GhCheatsWarningSuppressedByMapScript()
{
	const char* level = engine ? engine->GetLevelName() : NULL;	// "maps/<name>.bsp"
	if (!level || !level[0])
		return false;
	char base[MAX_PATH];
	V_FileBase(level, base, sizeof(base));
	if (Q_stricmp(base, "d3_citadel_05") != 0 && Q_stricmp(base, "d3_breen_01") != 0)
		return false;
	static ConVarRef host_timescale("host_timescale");	// main thread only
	return host_timescale.IsValid() && host_timescale.GetFloat() >= 9.99f;
}

// Height (plus margin) the sv_cheats warning occupies in the plate stack, or 0
// when it is not showing. Set from CHudCheatsWarning::Paint.
static int g_nCheatsWarningTall = 0;

int GhGetCheatsWarningReserve()
{
	// Read the live cheat state rather than "did we paint last frame": the
	// warning blinks, and a reserve that blinks with it would make the box
	// above it jump twice a second. Same suppression rule as ShouldDraw, so the
	// run-complete box is not lifted for a warning that is not drawn.
	static ConVarRef sv_cheats("sv_cheats");
	if (!sv_cheats.IsValid() || !sv_cheats.GetBool() || GhCheatsWarningSuppressedByMapScript())
		return 0;
	return g_nCheatsWarningTall;
}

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

	// Records the bounds HudLayout.res just handed us. That is the align-0
	// anchor and the size every preset positions, so it has to be captured
	// before ApplyLayoutConVars() moves the panel somewhere else.
	virtual void ApplySettings(KeyValues* inResourceData)
	{
		BaseClass::ApplySettings(inResourceData);
		GetBounds(m_nResX, m_nResY, m_nResWide, m_nResTall);
		m_bHaveResBounds = true;
		ApplyLayoutConVars();
	}

	// The scheme reload path (CBaseViewport::ReloadScheme) runs LoadControlSettings
	// and then InvalidateLayout, so ApplySchemeSettings lands after ApplySettings
	// and gets the last word on our position.
	virtual void ApplySchemeSettings(vgui::IScheme* pScheme)
	{
		BaseClass::ApplySchemeSettings(pScheme);
		ApplyLayoutConVars();
	}

	virtual void PaintBackground()
	{
		if (!gh_speedmeter_bg.GetBool())
			return;
		BaseClass::PaintBackground();
	}

	virtual void PaintLabel()
	{
		// Suppressed here rather than by clearing m_LabelText, because Reset()
		// re-sets L"UPS" on every Init/VidInit/ResetHUD.
		if (!gh_speedmeter_label.GetBool())
			return;
		BaseClass::PaintLabel();
	}

private:
	void ApplyLayoutConVars();

	bool m_bHaveResBounds;
	int m_nResX, m_nResY, m_nResWide, m_nResTall;
};

DECLARE_HUDELEMENT(CHudSpeedMeter);

CHudSpeedMeter::CHudSpeedMeter(const char* pElementName) :
	CHudElement(pElementName), CHudNumericDisplay(NULL, "HudSpeedMeter")
{
	SetParent(g_pClientMode->GetViewport());
	SetHiddenBits(HIDEHUD_PLAYERDEAD);

	m_bHaveResBounds = false;
	m_nResX = m_nResY = 0;
	m_nResWide = m_nResTall = 0;
}

//-----------------------------------------------------------------------------
// Purpose: Re-applies gh_speedmeter_align/_x/_y on top of whatever HudLayout.res
//			last set. Called from ApplySettings, ApplySchemeSettings and OnThink,
//			because any of the three can be the one that runs last after a
//			resolution change or hud_reloadscheme.
//-----------------------------------------------------------------------------
void CHudSpeedMeter::ApplyLayoutConVars()
{
	if (!m_bHaveResBounds)
		return;

	const int align = clamp(gh_speedmeter_align.GetInt(), 0, 9);

	// Offsets are authored in 640x480 HudLayout space so a config moved between
	// machines lands in the same visual spot on both.
	const int dx = vgui::scheme()->GetProportionalScaledValueEx(GetScheme(), gh_speedmeter_x.GetInt());
	const int dy = vgui::scheme()->GetProportionalScaledValueEx(GetScheme(), gh_speedmeter_y.GetInt());

	int x = m_nResX;
	int y = m_nResY;

	if (align > 0)
	{
		int sw, sh;
		surface()->GetScreenSize(sw, sh);

		const int col = (align - 1) % 3;		// 0 = left, 1 = center, 2 = right
		const int row = (align - 1) / 3;		// 0 = top,  1 = middle, 2 = bottom

		x = (col == 0) ? 0 : (col == 1) ? (sw - m_nResWide) / 2 : (sw - m_nResWide);
		y = (row == 0) ? 0 : (row == 1) ? (sh - m_nResTall) / 2 : (sh - m_nResTall);
	}

	x += dx;
	y += dy;

	// Keep the panel on screen whatever the user types, so the meter cannot be
	// lost off an edge with no way back except editing the config by hand.
	int sw, sh;
	surface()->GetScreenSize(sw, sh);
	x = clamp(x, 0, Max(0, sw - m_nResWide));
	y = clamp(y, 0, Max(0, sh - m_nResTall));

	int curX, curY;
	GetPos(curX, curY);
	if (curX != x || curY != y)
		SetPos(x, y);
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
	// Suppressed only during the ending maps' own scripted cheats window.
	if (GhCheatsWarningSuppressedByMapScript())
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

	// Position: the spot this box has always had - horizontally centred, sitting
	// just above where the speedometer lives by default. Computed from the fixed
	// layout anchor, so no convar reaches it: it cannot be hidden and cannot be
	// moved, which is the whole point of the warning.
	const int boxGap = th1;	// gap above the speedometer row, scaled to the font
	int x = (sw - w) / 2;
	int y = GhGetPlateStackAnchorY( this ) - boxGap - h;

	x = clamp(x, 0, Max(0, sw - w));
	y = clamp(y, 0, Max(0, sh - h));

	// Published so the run-complete box stacks directly above this one instead
	// of landing on top of it.
	g_nCheatsWarningTall = h + boxGap;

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
	ApplyLayoutConVars();

	// ScriptedSnark: I had to rewrite this code a little bit
	// so it will work correctly in SDK 2013
	Vector velocity(0, 0, 0);
	C_BasePlayer* player = C_BasePlayer::GetLocalPlayer();
	int displayValue = 0;

	if (player)
	{
		if (player->IsInAVehicle())
		{
			// GetVehicle() is any IClientVehicle: the jeep and airboat derive from
			// C_PropVehicleDriveable, but the prisoner pod, crane, cannon and choreo
			// vehicle do not. A blind cast read m_AirBoatSpeed out of unrelated
			// members of those, so check the type.
			IClientVehicle* pClientVeh = player->GetVehicle();
			C_PropVehicleDriveable* veh = pClientVeh ? dynamic_cast<C_PropVehicleDriveable*>(pClientVeh) : NULL;
			C_BaseEntity* pVehEnt = pClientVeh ? pClientVeh->GetVehicleEnt() : NULL;
			if (veh)
			{
				displayValue = (int)veh->GetSpeed();	// networked VPhysics speed
			}
			else if (pVehEnt)
			{
				// No networked speed. OnThink runs before entity interpolation, so
				// the raw origin is the latest snapshot on some frames and last
				// frame's interpolated pose on others; a frame-to-frame delta of it
				// spikes. Differentiate the interpolation history instead - it is
				// evaluated at curtime, so it does not care when this runs. Walk to
				// the root because EstimateAbsVelocity works on the LOCAL origin, so
				// a vehicle parented to a carrier reads the carrier's world motion.
				// An unparented one (e.g. a VPhysics pod held to its train by a
				// constraint rather than parented) is its own root.
				C_BaseEntity* pRoot = pVehEnt;
				while (pRoot->GetMoveParent())
					pRoot = pRoot->GetMoveParent();
				// Zeroed first: the derivative leaves it untouched when the history
				// has no usable samples yet.
				Vector vel(0, 0, 0);
				pRoot->EstimateAbsVelocity(vel);
				if (gh_speedmeter_hvel.GetBool())
					vel.z = 0;
				displayValue = (int)vel.Length();
			}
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

//-----------------------------------------------------------------------------
// gh_keyshud - keystroke display, modelled on SourceAutoRecord's K-Strokes
// (p2sr/SourceAutoRecord, src/Features/Hud/InputHud.cpp). Same idea: a grid of
// cells that light up while their button is held, plus an analog box showing
// per-frame view movement. The cvar names follow this mod's gh_ prefix and the
// same 0-9 anchor scheme the speedmeter and timer already use.
//
// Buttons come from the local player's m_nButtons (c_baseplayer.h:435), which is
// the same bitfield the server runs movement from - so what is drawn is what
// actually reached CGameMovement, not what the keyboard reported.
//-----------------------------------------------------------------------------
// --- Mouse wheel latch -------------------------------------------------------
//
// A wheel event is a press and a release inside one frame, so a cell driven
// straight off it would light for a single frame and be invisible. Hold each
// direction lit briefly after the last event: long enough to read, short enough
// that the wheel spam of a bunnyhop still reads as a fast flicker rather than a
// solid block.
#define GH_WHEEL_HOLD_TIME 0.12f

static float s_flWheelUpAt = 0.0f;
static float s_flWheelDownAt = 0.0f;

void GhKeys_NoteWheel( bool bDown, int nKeyCode )
{
	if ( !bDown )
		return;
	// Plat_FloatTime, not curtime: this has to keep working while the game is
	// paused and must not jump around with the game clock.
	if ( nKeyCode == MOUSE_WHEEL_UP )
		s_flWheelUpAt = (float)Plat_FloatTime();
	else if ( nKeyCode == MOUSE_WHEEL_DOWN )
		s_flWheelDownAt = (float)Plat_FloatTime();
}

int GhKeys_WheelBits()
{
	const float now = (float)Plat_FloatTime();
	int bits = 0;
	// The zero initial value is far enough in the past to read as "not held" -
	// Plat_FloatTime is uptime, not a small number.
	if ( s_flWheelUpAt > 0.0f && now - s_flWheelUpAt < GH_WHEEL_HOLD_TIME )
		bits |= IN_GH_WHEELUP;
	if ( s_flWheelDownAt > 0.0f && now - s_flWheelDownAt < GH_WHEEL_HOLD_TIME )
		bits |= IN_GH_WHEELDOWN;
	return bits;
}

// --- Demo playback -------------------------------------------------------------
//
// While a demo plays the engine builds no usercmds of its own (CL_Move returns
// early); it decodes the RECORDED ones (dem_usercmd) into CInput's command ring.
// Those are the only record of the runner's buttons a native demo carries -
// m_nButtons is not networked - so the panel reads them and never this
// machine's keyboard, which during playback belongs to the viewer, not the
// runner. The sequence number is handed over by CHLClient::DecodeUserCmdFromBuffer
// (cdll_client_int.cpp), right after CInput decodes the command.
static GhViewer::RecordedInput s_GhDemoInput;
static unsigned s_nGhDemoInputEpoch=0;

void GhKeys_ResetDemoInput() { s_GhDemoInput.Reset();++s_nGhDemoInputEpoch; }
bool GhKeys_DemoInputReady() { return s_GhDemoInput.Ready(); }

void GhKeys_NoteDemoUserCmd( int nSequenceNumber )
{
    if(!engine||!engine->IsPlayingDemo()||!::input)return;
    const CUserCmd* cmd=::input->GetUserCmd(nSequenceNumber);
    if(cmd)s_GhDemoInput.Note(nSequenceNumber,(unsigned)cmd->buttons,cmd->viewangles.x,cmd->viewangles.y);
}

// True while a demo plays; nButtons is then the recorded usercmd's buttons
// (wheel latch bits included, they were recorded with it), or 0 before one has
// been decoded. False means live play: read the real input.
static bool GhKeys_DemoButtons( int &nButtons )
{
	nButtons = 0;
	if ( !engine || !engine->IsPlayingDemo() )
	{
        s_GhDemoInput.Reset();
		return false;
	}
    nButtons=(int)s_GhDemoInput.Buttons();
	return true;
}

// The local player's keys as a GhostKeyBit_t mask - the same shape that arrives
// off a ghost, so the panel draws both from one value.
static unsigned int GhKeys_LocalMask()
{
	// Demo playback: the recorded buttons only. No hardware middle mouse and no
	// live wheel latch - both would be the viewer's, drawn as the runner's.
	int nDemoButtons = 0;
	if ( GhKeys_DemoButtons( nDemoButtons ) )
		return GhostKeys_FromButtons( nDemoButtons );

	// NOT pPlayer->m_nButtons: on the client that member is only a save/restore
	// field (DEFINE_FIELD in c_baseplayer.cpp), never a RecvProp, so in single
	// player it simply stays 0 - which is why the keys never lit up while the
	// mouse box, fed from engine->GetViewAngles(), worked fine.
	//
	// GetButtonBits is the live state CInput is about to put into the usercmd.
	// The 0 argument means "read, do not reset": passing 1 would consume the
	// impulse latches and steal input from movement itself.
	// Qualified: this file does `using namespace vgui`, and vgui has its own
	// input() - plain `input` is ambiguous here.
	int nButtons = ::input ? ::input->GetButtonBits(0) : 0;
	nButtons |= GhKeys_WheelBits();

	unsigned int k = GhostKeys_FromButtons( nButtons );

	// Middle mouse straight off the device, so the cell works whether or not
	// the button is bound to anything. IN_ATTACK3 only exists if the player
	// bound +attack3 to it, which almost nobody has.
	if ( g_pInputSystem && g_pInputSystem->IsButtonDown( MOUSE_MIDDLE ) )
		k |= GHOST_KEY_ATTACK3;

	return k;
}

// --- Binds -> recorded ghost actions ----------------------------------------
//
// A run carries the ACTIONS its runner took, never the keys that produced them:
// nothing in the file says whether they jumped with space or with the wheel. So
// when the full keyboard is lit from a ghost, each key is asked what it is bound
// to on THIS machine, and lights if that command is one of the things the ghost
// was doing. The picture is the viewer's own keyboard showing someone else's
// input, which is the only honest way to draw it - and the only reason it works
// at all is that binds are a local question with a local answer.
static unsigned int s_KeyGhostBit[MOUSE_LAST + 1];
static float s_flBindCacheAt = 0.0f;

static void GhKeys_RefreshBindCache()
{
	Q_memset(s_KeyGhostBit, 0, sizeof(s_KeyGhostBit));

	static const struct { const char* cmd; unsigned int bit; } kBinds[] = {
		{ "+forward",   GHOST_KEY_FORWARD },
		{ "+back",      GHOST_KEY_BACK },
		{ "+moveleft",  GHOST_KEY_MOVELEFT },
		{ "+moveright", GHOST_KEY_MOVERIGHT },
		{ "+jump",      GHOST_KEY_JUMP },
		{ "+duck",      GHOST_KEY_DUCK },
		{ "+use",       GHOST_KEY_USE },
		{ "+attack",    GHOST_KEY_ATTACK },
		{ "+attack2",   GHOST_KEY_ATTACK2 },
		{ "+attack3",   GHOST_KEY_ATTACK3 },
		{ "+reload",    GHOST_KEY_RELOAD },
		{ "+speed",     GHOST_KEY_SPRINT },
		{ "+walk",      GHOST_KEY_WALK },
		// The number row. Not buttons - the server latches the slotN command.
		{ "slot1", GHOST_KEY_SLOT1 }, { "slot2", GHOST_KEY_SLOT2 },
		{ "slot3", GHOST_KEY_SLOT3 }, { "slot4", GHOST_KEY_SLOT4 },
		{ "slot5", GHOST_KEY_SLOT5 }, { "slot6", GHOST_KEY_SLOT6 },
		{ "slot7", GHOST_KEY_SLOT7 }, { "slot8", GHOST_KEY_SLOT8 },
	};

	for (int code = KEY_FIRST; code <= MOUSE_LAST; code++)
	{
		const char* pszBind = engine ? engine->Key_BindingForKey((ButtonCode_t)code) : NULL;
		if (!pszBind || !pszBind[0])
			continue;
		for (int i = 0; i < ARRAYSIZE(kBinds); i++)
		{
			if (!Q_stricmp(pszBind, kBinds[i].cmd))
			{
				s_KeyGhostBit[code] = kBinds[i].bit;
				break;
			}
		}
	}

	// The wheel is recorded as itself, not as whatever it happens to be bound
	// to - that is the whole point of carrying it in its own two bits.
	s_KeyGhostBit[MOUSE_WHEEL_UP] = GHOST_KEY_WHEELUP;
	s_KeyGhostBit[MOUSE_WHEEL_DOWN] = GHOST_KEY_WHEELDOWN;
}

static unsigned int GhKeys_GhostBitForKey(int code)
{
	if (code < 0 || code > MOUSE_LAST)
		return 0;
	// Rebuilt on a timer rather than on every frame: a hundred engine lookups
	// per frame to answer a question that changes when somebody edits a bind.
	const float now = (float)Plat_FloatTime();
	if (now - s_flBindCacheAt > 1.0f)
	{
		s_flBindCacheAt = now;
		GhKeys_RefreshBindCache();
	}
	return s_KeyGhostBit[code];
}

static ConVar gh_keyshud("gh_keyshud", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Show the keystroke display (WASD, jump, duck, attack, mouse buttons and wheel + mouse movement).");

static ConVar gh_keyshud_align("gh_keyshud_align", "9", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Screen anchor for the keystroke display. 0 = raw x/y, 1-3 = top left/center/right, 4-6 = middle, 7-9 = bottom left/center/right.");

// Offsets and cell size are in HudLayout units (640x480 space) and scaled to the
// real resolution, exactly like gh_speedmeter_* and gh_timer_*. In raw pixels the
// display would shrink into a corner on 1440p and 4K.
//
// The shipped defaults put it directly above the ammo counter: HudLayout.res has
// HudAmmo at xpos r150 / ypos 432 / wide 136, so the panel's bottom sits just
// over y 432 and its right edge lines up with the ammo block. Those are the
// layout CONSTANTS, not the live panel - nothing here is attached to the ammo
// element, it is simply placed there.
static ConVar gh_keyshud_x("gh_keyshud_x", "-19", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Horizontal offset from the gh_keyshud_align anchor, in HudLayout units. Negative pulls left from a right anchor.");

static ConVar gh_keyshud_y("gh_keyshud_y", "-55", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Vertical offset from the gh_keyshud_align anchor, in HudLayout units. Negative moves up from a bottom anchor.");

static ConVar gh_keyshud_size("gh_keyshud_size", "13", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Size of one key cell, in HudLayout units (scales with the resolution).", true, 6, true, 64);

static ConVar gh_keyshud_padding("gh_keyshud_padding", "2", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Gap between key cells, in HudLayout units.", true, 0, true, 16);

static ConVar gh_keyshud_bg("gh_keyshud_bg", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Draw the unlit cell backgrounds. 0 shows only the keys actually held.");

static ConVar gh_keyshud_full("gh_keyshud_full", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Show the whole keyboard and every mouse button instead of the small WASD block. "
	"Lit from the hardware, so it shows keys the game itself never receives. While "
	"watching a ghost or playing a demo it lights the keys YOUR binds put those "
	"actions on - a run records what was done, not which key did it.");

static ConVar gh_keyshud_full_size("gh_keyshud_full_size", "9", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Size of one key cell in the full keyboard view, in HudLayout units. Separate "
	"from gh_keyshud_size because a full keyboard is 26 cells wide.", true, 4, true, 32);

static ConVar gh_keyshud_wheel("gh_keyshud_wheel", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Draw the mouse wheel column (wheel up / middle button / wheel down) beside the keys.");

static ConVar gh_keyshud_mouse("gh_keyshud_mouse", "1", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Draw the analog box showing per-frame view movement.");

static ConVar gh_keyshud_mouse_scale("gh_keyshud_mouse_scale", "4.0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"How far the mouse dot travels per degree of view movement.", true, 0.1f, true, 50.0f);

// All of these are FCVAR_ARCHIVE, so the moment the display is switched on once
// its values are written into config.cfg - and from then on they override any
// new built-in defaults, including a changed default position or cell size from
// a later build. This puts the shipped layout back in one step.
static void GhKeysHudReset_f(void)
{
	gh_keyshud_align.SetValue(9);		// bottom right, above the ammo block
	gh_keyshud_x.SetValue(-19);
	gh_keyshud_y.SetValue(-55);
	gh_keyshud_size.SetValue(13);
	gh_keyshud_padding.SetValue(2);
	gh_keyshud_bg.SetValue(1);
	gh_keyshud_full.SetValue(0);
	gh_keyshud_full_size.SetValue(9);
	gh_keyshud_wheel.SetValue(1);
	gh_keyshud_mouse.SetValue(1);
	gh_keyshud_mouse_scale.SetValue(4.0f);
	Msg("gh_keyshud_reset: back to the shipped layout - above the ammo counter.\n");
}
static ConCommand gh_keyshud_reset("gh_keyshud_reset", GhKeysHudReset_f,
	"Reset the keystroke display position/size cvars to their shipped defaults.");

// Layout revision the config was last written by. Archived cvars beat built-in
// defaults forever, so a config from an older build kept pinning the display to
// the old spot and the old cell size no matter what the new build shipped -
// the only way out was knowing to type gh_keyshud_reset. This applies the new
// layout once, automatically, and then leaves the user's own edits alone.
// v5 widened the panel by one column for the wheel stack, so an archived x
// offset from v4 would now sit the display a column off its anchor.
#define GH_KEYSHUD_LAYOUT_VERSION 5
static ConVar gh_keyshud_ver("gh_keyshud_ver", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE | FCVAR_HIDDEN),
	"Internal: layout revision the keystroke display cvars were written by.");

//-----------------------------------------------------------------------------
// Full keyboard view (gh_keyshud_full).
//
// A whole ANSI keyboard plus every mouse button, lit straight off the input
// system - so it shows physical keys, not bindings, and picks up keys the game
// itself never sees. Laid out in quarter-key units, the way keyboards are
// actually specified: a normal key is 4, Tab is 6, Caps is 7, left Shift is 9,
// space is 25. A NULL label is a gap, not a key.
//-----------------------------------------------------------------------------
struct GhKeyCap_t
{
	const char* label;
	int code;	// ButtonCode_t
	int w;		// quarter keys
};

#define GHKB_GAP(n) { NULL, 0, n }

static const GhKeyCap_t s_KbRow0[] = {
	{ "Esc", KEY_ESCAPE, 4 }, GHKB_GAP(4),
	{ "F1", KEY_F1, 4 }, { "F2", KEY_F2, 4 }, { "F3", KEY_F3, 4 }, { "F4", KEY_F4, 4 }, GHKB_GAP(2),
	{ "F5", KEY_F5, 4 }, { "F6", KEY_F6, 4 }, { "F7", KEY_F7, 4 }, { "F8", KEY_F8, 4 }, GHKB_GAP(2),
	{ "F9", KEY_F9, 4 }, { "F10", KEY_F10, 4 }, { "F11", KEY_F11, 4 }, { "F12", KEY_F12, 4 },
	GHKB_GAP(2),
	// No PrintScreen in ButtonCode_t - the engine never reports it, so the slot
	// stays empty rather than showing a key that can never light.
	GHKB_GAP(4), { "Scr", KEY_SCROLLLOCK, 4 }, { "Pau", KEY_BREAK, 4 },
};

static const GhKeyCap_t s_KbRow1[] = {
	{ "`", KEY_BACKQUOTE, 4 },
	{ "1", KEY_1, 4 }, { "2", KEY_2, 4 }, { "3", KEY_3, 4 }, { "4", KEY_4, 4 }, { "5", KEY_5, 4 },
	{ "6", KEY_6, 4 }, { "7", KEY_7, 4 }, { "8", KEY_8, 4 }, { "9", KEY_9, 4 }, { "0", KEY_0, 4 },
	{ "-", KEY_MINUS, 4 }, { "=", KEY_EQUAL, 4 }, { "Bksp", KEY_BACKSPACE, 8 },
	GHKB_GAP(2),
	{ "Ins", KEY_INSERT, 4 }, { "Hom", KEY_HOME, 4 }, { "PgU", KEY_PAGEUP, 4 },
	GHKB_GAP(2),
	{ "Num", KEY_NUMLOCK, 4 }, { "/", KEY_PAD_DIVIDE, 4 }, { "*", KEY_PAD_MULTIPLY, 4 }, { "-", KEY_PAD_MINUS, 4 },
};

static const GhKeyCap_t s_KbRow2[] = {
	{ "Tab", KEY_TAB, 6 },
	{ "Q", KEY_Q, 4 }, { "W", KEY_W, 4 }, { "E", KEY_E, 4 }, { "R", KEY_R, 4 }, { "T", KEY_T, 4 },
	{ "Y", KEY_Y, 4 }, { "U", KEY_U, 4 }, { "I", KEY_I, 4 }, { "O", KEY_O, 4 }, { "P", KEY_P, 4 },
	{ "[", KEY_LBRACKET, 4 }, { "]", KEY_RBRACKET, 4 }, { "\\", KEY_BACKSLASH, 6 },
	GHKB_GAP(2),
	{ "Del", KEY_DELETE, 4 }, { "End", KEY_END, 4 }, { "PgD", KEY_PAGEDOWN, 4 },
	GHKB_GAP(2),
	{ "7", KEY_PAD_7, 4 }, { "8", KEY_PAD_8, 4 }, { "9", KEY_PAD_9, 4 }, { "+", KEY_PAD_PLUS, 4 },
};

static const GhKeyCap_t s_KbRow3[] = {
	{ "Caps", KEY_CAPSLOCK, 7 },
	{ "A", KEY_A, 4 }, { "S", KEY_S, 4 }, { "D", KEY_D, 4 }, { "F", KEY_F, 4 }, { "G", KEY_G, 4 },
	{ "H", KEY_H, 4 }, { "J", KEY_J, 4 }, { "K", KEY_K, 4 }, { "L", KEY_L, 4 },
	{ ";", KEY_SEMICOLON, 4 }, { "'", KEY_APOSTROPHE, 4 }, { "Enter", KEY_ENTER, 9 },
	GHKB_GAP(2), GHKB_GAP(12), GHKB_GAP(2),
	{ "4", KEY_PAD_4, 4 }, { "5", KEY_PAD_5, 4 }, { "6", KEY_PAD_6, 4 }, GHKB_GAP(4),
};

static const GhKeyCap_t s_KbRow4[] = {
	{ "Shift", KEY_LSHIFT, 9 },
	{ "Z", KEY_Z, 4 }, { "X", KEY_X, 4 }, { "C", KEY_C, 4 }, { "V", KEY_V, 4 }, { "B", KEY_B, 4 },
	{ "N", KEY_N, 4 }, { "M", KEY_M, 4 },
	{ ",", KEY_COMMA, 4 }, { ".", KEY_PERIOD, 4 }, { "/", KEY_SLASH, 4 }, { "Shift", KEY_RSHIFT, 11 },
	GHKB_GAP(2),
	GHKB_GAP(4), { "Up", KEY_UP, 4 }, GHKB_GAP(4),
	GHKB_GAP(2),
	{ "1", KEY_PAD_1, 4 }, { "2", KEY_PAD_2, 4 }, { "3", KEY_PAD_3, 4 }, { "Ent", KEY_PAD_ENTER, 4 },
};

static const GhKeyCap_t s_KbRow5[] = {
	{ "Ctrl", KEY_LCONTROL, 5 }, { "Win", KEY_LWIN, 5 }, { "Alt", KEY_LALT, 5 },
	{ "Space", KEY_SPACE, 25 },
	{ "Alt", KEY_RALT, 5 }, { "Win", KEY_RWIN, 5 }, { "Menu", KEY_APP, 5 }, { "Ctrl", KEY_RCONTROL, 5 },
	GHKB_GAP(2),
	{ "Lft", KEY_LEFT, 4 }, { "Dn", KEY_DOWN, 4 }, { "Rgt", KEY_RIGHT, 4 },
	GHKB_GAP(2),
	{ "0", KEY_PAD_0, 8 }, { ".", KEY_PAD_DECIMAL, 4 }, GHKB_GAP(4),
};

// Mouse block, drawn to the right of the numpad in the same quarter units:
//   [LMB][MWU][RMB]
//   [M4 ][MMB][M5 ]
//        [MWD]
static const GhKeyCap_t s_KbMouse0[] = {
	{ "LMB", MOUSE_LEFT, 4 }, { "MWU", MOUSE_WHEEL_UP, 4 }, { "RMB", MOUSE_RIGHT, 4 },
};
static const GhKeyCap_t s_KbMouse1[] = {
	{ "M4", MOUSE_4, 4 }, { "MMB", MOUSE_MIDDLE, 4 }, { "M5", MOUSE_5, 4 },
};
static const GhKeyCap_t s_KbMouse2[] = {
	GHKB_GAP(4), { "MWD", MOUSE_WHEEL_DOWN, 4 }, GHKB_GAP(4),
};

// Main block 60 + gap 2 + nav 12 + gap 2 + numpad 16 = 92, then gap 2 + mouse 12.
#define GHKB_TOTAL_QUARTERS 106
#define GHKB_MOUSE_START_QUARTERS 94
#define GHKB_ROWS 6

class CHudKeystrokes : public CHudElement, public vgui::Panel
{
	DECLARE_CLASS_SIMPLE(CHudKeystrokes, vgui::Panel);

public:
	CHudKeystrokes(const char* pElementName);

	virtual void Init();
	virtual void ApplySchemeSettings(vgui::IScheme* pScheme);
	virtual bool ShouldDraw();
	virtual void Paint();

	// The watched runner's own key layout, pushed by the server whenever the
	// spectate state changes. Count 0 clears it.
	void MsgFunc_GhostSpecKeys(bf_read& msg);

	// gh_keyshud_status: what the panel is reading right now, and from where.
	void PrintStatus();

private:
	// Which recorded action a key produced. Uses the runner's own layout when
	// the run carried one, and the viewer's binds otherwise.
	unsigned int GhostBitForKey(int code) const;

	void DrawCell(int x, int y, int w, int h, bool bHeld, const char* pszLabel);
	void DrawCapRow(const GhKeyCap_t* caps, int count, int ox, int oy, int qStart, int step, int pad, const unsigned int* pGhostKeys);
	void PaintFullKeyboard(int ox, int oy, int step, int pad, const unsigned int* pGhostKeys);

	vgui::HFont m_hFont;
	vgui::HFont m_hFontTiny;	// for labels that will not fit the cell at full size
	// The watched runner's layout: key code -> the action it produced for THEM.
	unsigned int m_GhostKeyBit[MOUSE_LAST + 1];
	bool m_bHaveGhostBinds;
	// Everything a watched ghost has pressed recently. An instant reading says
	// nothing on its own: a bhop run genuinely holds no key for seconds at a
	// time - W is released to air-strafe - so a single 0 looks identical to a
	// feed that is not arriving. Two windows, so there is always a finished one
	// to report no matter when the question is asked.
	unsigned int m_nKeysWindow;
	unsigned int m_nKeysPrevWindow;
	float m_flKeysWindowStart;
	QAngle m_angLast;
	bool m_bHaveLast;
	float m_flMouseX, m_flMouseY;	// smoothed view delta, in degrees
};

DECLARE_HUDELEMENT(CHudKeystrokes);
DECLARE_HUD_MESSAGE(CHudKeystrokes, GhostSpecKeys);

CHudKeystrokes::CHudKeystrokes(const char* pElementName)
	: CHudElement(pElementName), vgui::Panel(NULL, "HudKeystrokes")
{
	SetParent(g_pClientMode->GetViewport());
	SetPaintBackgroundEnabled(false);
	SetHiddenBits(HIDEHUD_PLAYERDEAD);

	m_hFont = 0;
	m_hFontTiny = 0;
	Q_memset(m_GhostKeyBit, 0, sizeof(m_GhostKeyBit));
	m_bHaveGhostBinds = false;
	m_nKeysWindow = 0;
	m_nKeysPrevWindow = 0;
	m_flKeysWindowStart = 0.0f;
	m_angLast.Init();
	m_bHaveLast = false;
	m_flMouseX = m_flMouseY = 0.0f;
}

void CHudKeystrokes::Init()
{
	HOOK_HUD_MESSAGE(CHudKeystrokes, GhostSpecKeys);
	m_bHaveGhostBinds = false;
}

void CHudKeystrokes::MsgFunc_GhostSpecKeys(bf_read& msg)
{
	Q_memset(m_GhostKeyBit, 0, sizeof(m_GhostKeyBit));
	m_bHaveGhostBinds = false;

	const int nCount = msg.ReadByte();
	for (int i = 0; i < nCount; i++)
	{
		char szKey[32];
		msg.ReadString(szKey, sizeof(szKey));
		const int nBit = msg.ReadLong();
		if (msg.IsOverflowed())
			break;
		if (!szKey[0] || nBit <= 0 || !g_pInputSystem)
			continue;
		// The name was written by the recorder's own ButtonCodeToString, so this
		// is the exact inverse. A key this build does not know simply drops out.
		const ButtonCode_t code = g_pInputSystem->StringToButtonCode(szKey);
		if (code <= BUTTON_CODE_NONE || code > MOUSE_LAST)
			continue;
		m_GhostKeyBit[code] |= (unsigned int)nBit;
		m_bHaveGhostBinds = true;
	}

	// The wheel answers to itself, whatever it is bound to. The recorder stores
	// it like any other key - bound to +jump it arrives carrying the jump bit -
	// but the run carries the wheel in two bits of its own precisely so the
	// wheel cells can show the wheel. Without this, a wheel hop lit the spacebar
	// and left the wheel dark.
	if (m_bHaveGhostBinds)
	{
		m_GhostKeyBit[MOUSE_WHEEL_UP] |= GHOST_KEY_WHEELUP;
		m_GhostKeyBit[MOUSE_WHEEL_DOWN] |= GHOST_KEY_WHEELDOWN;
	}
}

static const struct { unsigned int bit; const char* name; } s_GhostKeyNames[] = {
	{ GHOST_KEY_FORWARD,   "forward" },
	{ GHOST_KEY_BACK,      "back" },
	{ GHOST_KEY_MOVELEFT,  "left" },
	{ GHOST_KEY_MOVERIGHT, "right" },
	{ GHOST_KEY_JUMP,      "jump" },
	{ GHOST_KEY_DUCK,      "duck" },
	{ GHOST_KEY_USE,       "use" },
	{ GHOST_KEY_ATTACK,    "attack" },
	{ GHOST_KEY_ATTACK2,   "attack2" },
	{ GHOST_KEY_ATTACK3,   "attack3" },
	{ GHOST_KEY_WHEELUP,   "wheelup" },
	{ GHOST_KEY_WHEELDOWN, "wheeldown" },
	{ GHOST_KEY_SPRINT,    "sprint" },
	{ GHOST_KEY_RELOAD,    "reload" },
	{ GHOST_KEY_WALK,      "walk" },
	{ GHOST_KEY_SLOT1,     "slot1" },
	{ GHOST_KEY_SLOT2,     "slot2" },
	{ GHOST_KEY_SLOT3,     "slot3" },
	{ GHOST_KEY_SLOT4,     "slot4" },
	{ GHOST_KEY_SLOT5,     "slot5" },
	{ GHOST_KEY_SLOT6,     "slot6" },
	{ GHOST_KEY_SLOT7,     "slot7" },
	{ GHOST_KEY_SLOT8,     "slot8" },
};

void CHudKeystrokes::PrintStatus()
{
	Msg("gh_keyshud: panel %s, full keyboard %s\n",
		gh_keyshud.GetBool() ? "on" : "OFF",
		gh_keyshud_full.GetBool() ? "on" : "off");

	C_BasePlayer* pPlayer = C_BasePlayer::GetLocalPlayer();
	C_GhostAnimating* pWatched = NULL;
	if (pPlayer && pPlayer->GetObserverMode() == OBS_MODE_IN_EYE)
		pWatched = dynamic_cast<C_GhostAnimating*>(pPlayer->GetObserverTarget());

	if (!pWatched && engine->IsPlayingDemo())
	{
		int nButtons = 0;
		GhKeys_DemoButtons(nButtons);
        if (s_GhDemoInput.Ready())
            Msg("  source: the demo's recorded usercmd #%d (buttons 0x%08x)\n", s_GhDemoInput.Sequence(), nButtons);
		else
			Msg("  source: the demo's recorded usercmds - none decoded yet, so nothing lights\n");
		return;
	}

	if (!pWatched)
	{
		Msg("  source: your own input (not watching a ghost in first person)\n");
		Msg("  observer mode: %d (first person is %d)\n",
			pPlayer ? pPlayer->GetObserverMode() : -1, (int)OBS_MODE_IN_EYE);
		return;
	}

	const unsigned int nKeys = (unsigned int)pWatched->GetGhostKeys();
	Msg("  source: ghost \"%s\"\n", pWatched->GetGhostLabel());
	Msg("  keys this instant: 0x%04x", nKeys);
	for (int i = 0; i < ARRAYSIZE(s_GhostKeyNames); i++)
		if (nKeys & s_GhostKeyNames[i].bit)
			Msg(" %s", s_GhostKeyNames[i].name);
	Msg("\n");
	// The reading that actually answers "is anything arriving": an instant of 0
	// is ordinary - a bhop run holds no key for seconds while it air-strafes.
	const unsigned int nRecent = (unsigned int)(m_nKeysWindow | m_nKeysPrevWindow);
	Msg("  pressed in the last few seconds: 0x%04x", nRecent);
	for (int i = 0; i < ARRAYSIZE(s_GhostKeyNames); i++)
		if (nRecent & s_GhostKeyNames[i].bit)
			Msg(" %s", s_GhostKeyNames[i].name);
	Msg("\n");
	if (nRecent == 0)
		Msg("    NOTHING has arrived recently. If the ghost is moving, the feed is\n"
			"    broken - say so. If it is standing still or gliding, this is normal.\n");
	else
		Msg("    (the feed is working - a 0 on the line above is just a gap in the\n"
			"     runner's input, which a bhop run is full of)\n");

	if (m_bHaveGhostBinds)
	{
		int nMapped = 0;
		for (int c = 0; c <= MOUSE_LAST; c++)
			if (m_GhostKeyBit[c])
				nMapped++;
		Msg("  layout: the RUNNER'S own, %d keys\n", nMapped);
		for (int c = 0; c <= MOUSE_LAST; c++)
		{
			if (!m_GhostKeyBit[c])
				continue;
			const char* pszName = g_pInputSystem ? g_pInputSystem->ButtonCodeToString((ButtonCode_t)c) : "?";
			Msg("      %-12s ->", pszName ? pszName : "?");
			for (int i = 0; i < ARRAYSIZE(s_GhostKeyNames); i++)
				if (m_GhostKeyBit[c] & s_GhostKeyNames[i].bit)
					Msg(" %s", s_GhostKeyNames[i].name);
			Msg("\n");
		}
	}
	else
	{
		Msg("  layout: YOURS - this run carries no key layout.\n"
			"    Recorded before the mod stored one, or an online ghost, which has\n"
			"    no file at all. The actions are real either way; only which key\n"
			"    they light up is a guess from your binds.\n");
	}
}

unsigned int CHudKeystrokes::GhostBitForKey(int code) const
{
	if (code < 0 || code > MOUSE_LAST)
		return 0;
	// The runner's own layout when the run carried one - that is the whole point
	// of the block. Otherwise their actions are shown on the viewer's keyboard,
	// which is the best that can be done for an online ghost or an old file.
	if (m_bHaveGhostBinds)
		return m_GhostKeyBit[code];
	return GhKeys_GhostBitForKey(code);
}

void CHudKeystrokes::ApplySchemeSettings(vgui::IScheme* pScheme)
{
	BaseClass::ApplySchemeSettings(pScheme);
	// NOT "Default", and not the "DefaultBold" this used to ask for either.
	//
	// There is no DefaultBold in this mod's scheme at all, so that request always
	// failed through to Default - whose yres 1200+ step carries "additive" "1".
	// The captions here are near-black, and additive black adds nothing to the
	// frame: on a 1440p or 4K display every cap that FIT its cell came out blank,
	// while the ones too wide to fit were visible, because overflowing is the one
	// path that swaps the face. Half a keyboard of empty plates, and only above a
	// certain resolution.
	//
	// HudLabelBold is the mod's own: same yres ladder, weight 700 (real Verdana
	// Bold rather than the 900 GDI has to synthesise, which is also wider), and
	// no additive on any step. DrawCell forces non-additive as well, so a future
	// scheme edit cannot bring this back.
	m_hFont = pScheme->GetFont("HudLabelBold", true);
	if (!m_hFont) m_hFont = pScheme->GetFont("DefaultSmall", true);
	if (!m_hFont) m_hFont = pScheme->GetFont("Default", true);

	// Second, smaller face for labels too wide for their cell. Cutting them was
	// the old answer and it was a bad one: on the full keyboard LMB, MWU and MMB
	// all came out as a cell reading "M".
	m_hFontTiny = pScheme->GetFont("DefaultVerySmall", true);
	if (!m_hFontTiny) m_hFontTiny = pScheme->GetFont("DefaultSmall", true);
	if (!m_hFontTiny) m_hFontTiny = m_hFont;
}

bool CHudKeystrokes::ShouldDraw()
{
	return gh_keyshud.GetBool() && CHudElement::ShouldDraw();
}

void CHudKeystrokes::DrawCell(int x, int y, int w, int h, bool bHeld, const char* pszLabel)
{
	// SAR's K-Strokes look: flat light-grey plates with dark glyphs, no border.
	// A held key goes bright (and follows gh_hud_color); an idle one stays a
	// dim grey that reads over both light and dark scenery.
	if (bHeld)
	{
		surface()->DrawSetColor(GH_GetHudColor(Color(255, 255, 255, 235)));
		surface()->DrawFilledRect(x, y, x + w, y + h);
	}
	else if (gh_keyshud_bg.GetBool())
	{
		surface()->DrawSetColor(Color(190, 190, 190, 115));
		surface()->DrawFilledRect(x, y, x + w, y + h);
	}
	else
	{
		return;		// nothing to draw for an unheld key with backgrounds off
	}

	if (!pszLabel || !pszLabel[0] || !m_hFont)
		return;

	wchar_t wsz[8];
	g_pVGuiLocalize->ConvertANSIToUnicode(pszLabel, wsz, sizeof(wsz));

	vgui::HFont hFont = m_hFont;
	int tw = 0, th = 0;
	surface()->GetTextSize(hFont, wsz, tw, th);

	// A label too wide for its cell would run into its neighbours - vgui does not
	// clip text here. Shrink the face first; only cut if it still does not fit,
	// and then a character at a time rather than straight down to one letter.
	// Only swap if the other face is genuinely narrower. The two are the same
	// size on most steps, and below 768 the "small" one is actually the BIGGER
	// of the two - blindly switching there widened the caption and forced a cut
	// that was not needed.
	if (tw > w - 2 && m_hFontTiny && m_hFontTiny != hFont)
	{
		int tw2 = 0, th2 = 0;
		surface()->GetTextSize(m_hFontTiny, wsz, tw2, th2);
		if (tw2 < tw)
		{
			hFont = m_hFontTiny;
			tw = tw2;
			th = th2;
		}
	}
	int len = (int)wcslen(wsz);
	while (len > 1 && tw > w - 2)
	{
		wsz[--len] = L'\0';
		surface()->GetTextSize(hFont, wsz, tw, th);
	}
	surface()->DrawSetTextFont(hFont);
	// Dark glyphs on both states - the plate is light either way, so light text
	// would vanish. Held is fully black, idle slightly softer.
	surface()->DrawSetTextColor(bHeld ? Color(0, 0, 0, 255) : Color(15, 15, 15, 215));
	// Clamped: one glyph can still be wider than a cell at the smallest sizes,
	// and a negative offset would print it over the neighbouring cap - vgui does
	// not clip text to the panel here.
	surface()->DrawSetTextPos(x + Max(0, (w - tw) / 2), y + Max(0, (h - th) / 2));
	// NONADDITIVE, not the default: the default means "obey the scheme", and a
	// scheme step with "additive" "1" makes black text draw as nothing at all.
	// The caption colour above is the whole point of this panel, so the blend
	// mode is stated here rather than inherited.
	surface()->DrawPrintText(wsz, len, vgui::FONT_DRAW_NONADDITIVE);
}

// One row of key caps. qStart is where the row begins, in quarter keys, so the
// mouse block can reuse this at its own offset. pGhostKeys non-NULL means light
// the board from a watched ghost's recorded actions instead of the hardware.
void CHudKeystrokes::DrawCapRow(const GhKeyCap_t* caps, int count, int ox, int oy, int qStart, int step, int pad, const unsigned int* pGhostKeys)
{
	int q = qStart;
	for (int i = 0; i < count; i++)
	{
		const GhKeyCap_t& c = caps[i];
		if (c.label)
		{
			const int x = ox + (q * step) / 4;
			const int w = (c.w * step) / 4 - pad;
			bool bHeld = false;
			if (pGhostKeys)
			{
				// What is this key for, and was the ghost doing that? A key
				// bound to nothing the run records simply never lights.
				const unsigned int bit = GhostBitForKey(c.code);
				bHeld = (bit != 0) && ((*pGhostKeys & bit) != 0);
			}
			else if (g_pInputSystem)
			{
				// The wheel is never "down" when polled - it is pressed and
				// released inside one frame - so it comes from the latch that
				// KeyInput feeds instead.
				if (c.code == MOUSE_WHEEL_UP)
					bHeld = (GhKeys_WheelBits() & IN_GH_WHEELUP) != 0;
				else if (c.code == MOUSE_WHEEL_DOWN)
					bHeld = (GhKeys_WheelBits() & IN_GH_WHEELDOWN) != 0;
				else
					bHeld = g_pInputSystem->IsButtonDown((ButtonCode_t)c.code);
			}
			DrawCell(x, oy, w, step - pad, bHeld, c.label);
		}
		q += c.w;
	}
}

CON_COMMAND(gh_keyshud_status, "Print what the keystroke panel is reading and whose key layout it is using.")
{
	CHudKeystrokes* p = GET_HUDELEMENT(CHudKeystrokes);
	if (!p)
	{
		Msg("gh_keyshud: the panel element is not up.\n");
		return;
	}
	p->PrintStatus();
}

void CHudKeystrokes::PaintFullKeyboard(int ox, int oy, int step, int pad, const unsigned int* pGhostKeys)
{
	const GhKeyCap_t* rows[GHKB_ROWS] = { s_KbRow0, s_KbRow1, s_KbRow2, s_KbRow3, s_KbRow4, s_KbRow5 };
	const int counts[GHKB_ROWS] = {
		ARRAYSIZE(s_KbRow0), ARRAYSIZE(s_KbRow1), ARRAYSIZE(s_KbRow2),
		ARRAYSIZE(s_KbRow3), ARRAYSIZE(s_KbRow4), ARRAYSIZE(s_KbRow5)
	};

	for (int r = 0; r < GHKB_ROWS; r++)
		DrawCapRow(rows[r], counts[r], ox, oy + r * step, 0, step, pad, pGhostKeys);

	// The mouse block sits beside the numpad, on the three rows under the
	// function row - level with the keys rather than floating off on its own.
	DrawCapRow(s_KbMouse0, ARRAYSIZE(s_KbMouse0), ox, oy + step,     GHKB_MOUSE_START_QUARTERS, step, pad, pGhostKeys);
	DrawCapRow(s_KbMouse1, ARRAYSIZE(s_KbMouse1), ox, oy + step * 2, GHKB_MOUSE_START_QUARTERS, step, pad, pGhostKeys);
	DrawCapRow(s_KbMouse2, ARRAYSIZE(s_KbMouse2), ox, oy + step * 3, GHKB_MOUSE_START_QUARTERS, step, pad, pGhostKeys);
}

void CHudKeystrokes::Paint()
{
	C_BasePlayer* pPlayer = C_BasePlayer::GetLocalPlayer();
	if (!pPlayer)
		return;

	// One-shot migration of a config written by an older build, done on the
	// first paint rather than in ApplySchemeSettings. That ran during HUD init,
	// which races config.cfg: the new values went in, config.cfg overwrote them
	// with the stale ones a moment later, and the version stamp stayed new - so
	// the migration silently did nothing and never ran again. By the time
	// anything paints, config.cfg is long since executed.
	if (gh_keyshud_ver.GetInt() < GH_KEYSHUD_LAYOUT_VERSION)
	{
		GhKeysHudReset_f();
		gh_keyshud_ver.SetValue(GH_KEYSHUD_LAYOUT_VERSION);
	}

	// Watching a ghost in first person draws ITS keys. Before this the panel
	// kept showing the spectator's own input - which while spectating only
	// steers the free camera - and read exactly like the ghost's.
	C_GhostAnimating *pWatched = NULL;
	if ( pPlayer->GetObserverMode() == OBS_MODE_IN_EYE )
		pWatched = dynamic_cast< C_GhostAnimating * >( pPlayer->GetObserverTarget() );

	const unsigned int nKeys = pWatched ? (unsigned int)pWatched->GetGhostKeys()
	                                      : GhKeys_LocalMask();

	// Rolling record of what a watched ghost has pressed, for gh_keyshud_status.
	if (pWatched)
	{
		const float now = (float)Plat_FloatTime();
		if (m_flKeysWindowStart <= 0.0f || now - m_flKeysWindowStart > 3.0f)
		{
			m_nKeysPrevWindow = m_nKeysWindow;
			m_nKeysWindow = 0;
			m_flKeysWindowStart = now;
		}
		m_nKeysWindow |= nKeys;
	}
	else
	{
		m_nKeysWindow = m_nKeysPrevWindow = 0;
		m_flKeysWindowStart = 0.0f;
	}

	// Both views work while watching a ghost. The compact one reads the recorded
	// actions directly; the full keyboard maps them onto this machine's binds,
	// because a run never carries the keys that produced them.
	const bool bFull = gh_keyshud_full.GetBool();

	const HScheme hScheme = GetScheme();
	const int cell = Max(4, vgui::scheme()->GetProportionalScaledValueEx(hScheme,
		bFull ? gh_keyshud_full_size.GetInt() : gh_keyshud_size.GetInt()));
	const int pad = Max(0, vgui::scheme()->GetProportionalScaledValueEx(hScheme, gh_keyshud_padding.GetInt()));
	const int step = cell + pad;

	// Layout: six columns of keys, then the wheel stack, then the analog box.
	//        [W ][Use]              [MWU]
	//   [A ][S ][D ]                [MMB]   [ mouse ]
	//   [ Duck ][  Jump  ][LMB][RMB][MWD]
	//
	// The wheel column sits between the keys and the analog box because
	// everything in it belongs to the mouse - it reads as one mouse group.
	const int half = step / 2;
	const int gridW = step * 6 - pad;
	const int gridH = step * 3 - pad;
	const int wheelW = gh_keyshud_wheel.GetBool() ? step : 0;
	const int mouseW = gh_keyshud_mouse.GetBool() ? (gridH + pad) : 0;
	const int totalW = gridW + wheelW + mouseW;

	// Whichever view is up decides the box the anchor works against.
	const int anchorW = bFull ? ((GHKB_TOTAL_QUARTERS * step) / 4 - pad) : totalW;
	const int anchorH = bFull ? (step * GHKB_ROWS - pad) : gridH;

	int sw, sh;
	surface()->GetScreenSize(sw, sh);

	// Anchor exactly like the speedmeter and the timer, so all three feel the
	// same to configure.
	const int align = clamp(gh_keyshud_align.GetInt(), 0, 9);
	int ox = 0, oy = 0;
	if (align > 0)
	{
		const int col = (align - 1) % 3;
		const int row = (align - 1) / 3;
		ox = (col == 0) ? 0 : (col == 1) ? (sw - anchorW) / 2 : (sw - anchorW);
		oy = (row == 0) ? 0 : (row == 1) ? (sh - anchorH) / 2 : (sh - anchorH);
	}
	ox = clamp(ox + vgui::scheme()->GetProportionalScaledValueEx(hScheme, gh_keyshud_x.GetInt()), 0, Max(0, sw - anchorW));
	oy = clamp(oy + vgui::scheme()->GetProportionalScaledValueEx(hScheme, gh_keyshud_y.GetInt()), 0, Max(0, sh - anchorH));

	// The panel is positioned at the origin and sized to the whole screen, and
	// everything is drawn in absolute coordinates: vgui clips Paint to the panel
	// bounds, so a tightly-fitted panel would cut the display off whenever the
	// user moved it.
	SetBounds(0, 0, sw, sh);

	if (bFull)
	{
		// A demo's keys are recorded actions too, so they go through the bind
		// map like a ghost's; polling the hardware would light the viewer's keys.
		const bool bRecorded = pWatched || engine->IsPlayingDemo();
		PaintFullKeyboard(ox, oy, step, pad, bRecorded ? &nKeys : NULL);
		return;
	}

	// Row 0: W and Use, sitting above S and D.
	DrawCell(ox + step * 2, oy,            cell, cell, (nKeys & GHOST_KEY_FORWARD) != 0,   "W");
	DrawCell(ox + step * 3, oy,            cell, cell, (nKeys & GHOST_KEY_USE) != 0,       "+use");

	// Row 1: A S D.
	DrawCell(ox + step,     oy + step,     cell, cell, (nKeys & GHOST_KEY_MOVELEFT) != 0,  "A");
	DrawCell(ox + step * 2, oy + step,     cell, cell, (nKeys & GHOST_KEY_BACK) != 0,      "S");
	DrawCell(ox + step * 3, oy + step,     cell, cell, (nKeys & GHOST_KEY_MOVERIGHT) != 0, "D");

	// Row 2: the wide bar. Duck and Jump are given the room their names need -
	// Jump is the widest because it is the one you watch while bhopping.
	DrawCell(ox,                oy + step * 2, half * 3 - pad, cell, (nKeys & GHOST_KEY_DUCK) != 0,    "Duck");
	DrawCell(ox + half * 3,     oy + step * 2, half * 5 - pad, cell, (nKeys & GHOST_KEY_JUMP) != 0,    "Jump");
	DrawCell(ox + step * 4,     oy + step * 2, cell,           cell, (nKeys & GHOST_KEY_ATTACK) != 0,  "LMB");
	DrawCell(ox + step * 5,     oy + step * 2, cell,           cell, (nKeys & GHOST_KEY_ATTACK2) != 0, "RMB");

	// The mouse column: wheel up, middle button, wheel down - top to bottom in
	// the order the wheel actually moves.
	if (wheelW)
	{
		const int wx = ox + step * 6;
		DrawCell(wx, oy,            cell, cell, (nKeys & GHOST_KEY_WHEELUP) != 0,   "MWU");
		DrawCell(wx, oy + step,     cell, cell, (nKeys & GHOST_KEY_ATTACK3) != 0,   "MMB");
		DrawCell(wx, oy + step * 2, cell, cell, (nKeys & GHOST_KEY_WHEELDOWN) != 0, "MWD");
	}

	if (!gh_keyshud_mouse.GetBool())
		return;

	// --- Analog view-movement box -------------------------------------------
	// Follow whatever the keys are following: the ghost's own view while
	// watching one, so the dot and the cells describe the same person.
	QAngle ang;
    static unsigned s_lastDemoInputEpoch=0;
    if(s_lastDemoInputEpoch!=s_nGhDemoInputEpoch) {
        m_bHaveLast=false;m_flMouseX=m_flMouseY=0;s_lastDemoInputEpoch=s_nGhDemoInputEpoch;
    }
	if (pWatched)
		ang = pWatched->EyeAngles();
    else if(engine->IsPlayingDemo()) {
        // A free camera changes engine view angles. The runner overlay always
        // follows the copied dem_usercmd, independently of viewer controls.
        ang.Init(s_GhDemoInput.Pitch(),s_GhDemoInput.Yaw(),0);
        if(!s_GhDemoInput.Ready())m_bHaveLast=false;
    }
	else
		engine->GetViewAngles(ang);

	if (m_bHaveLast)
	{
		float dx = AngleDiff(ang.y, m_angLast.y);	// yaw: left/right
		float dy = AngleDiff(ang.x, m_angLast.x);	// pitch: up/down
		// Light smoothing so the dot reads as a motion trail instead of strobing
		// at whatever framerate the game happens to be running.
		m_flMouseX = m_flMouseX * 0.6f + dx * 0.4f;
		m_flMouseY = m_flMouseY * 0.6f + dy * 0.4f;
	}
	m_angLast = ang;
	m_bHaveLast = true;

	const int bx = ox + gridW + pad + wheelW;
	const int by = oy;
	const int bs = gridH;

	if (gh_keyshud_bg.GetBool())
	{
		surface()->DrawSetColor(Color(190, 190, 190, 115));
		surface()->DrawFilledRect(bx, by, bx + bs, by + bs);
	}

	// Crosshair marking the neutral centre.
	const int cx = bx + bs / 2;
	const int cy = by + bs / 2;
	surface()->DrawSetColor(Color(40, 40, 40, 120));
	surface()->DrawLine(cx - bs / 8, cy, cx + bs / 8, cy);
	surface()->DrawLine(cx, cy - bs / 8, cx, cy + bs / 8);

	// Yaw is inverted so that moving the mouse right pushes the dot right.
	const float scale = gh_keyshud_mouse_scale.GetFloat();
	int dotX = cx - (int)(m_flMouseX * scale);
	int dotY = cy + (int)(m_flMouseY * scale);
	dotX = clamp(dotX, bx + 2, bx + bs - 3);
	dotY = clamp(dotY, by + 2, by + bs - 3);

	surface()->DrawSetColor(GH_GetHudColor(Color(255, 255, 255, 230)));
	surface()->DrawFilledRect(dotX - 2, dotY - 2, dotX + 3, dotY + 3);
}
