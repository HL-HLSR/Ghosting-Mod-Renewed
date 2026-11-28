//========= Copyright Valve Corporation, All rights reserved. ============//
//
// Purpose: 
//
// $NoKeywords: $
//
//=============================================================================//
//
// Health.cpp
//
// implementation of CHudHealth class
//
#include "cbase.h"
#include "hud.h"
#include "hud_macros.h"
#include "view.h"

#include "iclientmode.h"

#include <KeyValues.h>
#include <vgui/ISurface.h>
#include <vgui/ISystem.h>
#include <vgui_controls/AnimationController.h>

#include <vgui/ILocalize.h>

using namespace vgui;

#include "hudelement.h"
#include "hud_numericdisplay.h"

#include "convar.h"
#include "gh_hud_layout.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

#define INIT_HEALTH -1

// Layout overrides, same family as gh_speedmeter_align/_x/_y. HudLayout.res
// still decides the default spot and the panel size; these move it from there.
// The values are re-asserted every frame because LoadControlSettings runs again
// on every resolution change and on hud_reloadscheme, which would otherwise
// silently undo a one-shot SetPos.
static ConVar gh_health_align( "gh_health_align", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Screen anchor the health offsets are measured from. 0 = leave it where HudLayout.res put it, 1-3 = top left/center/right, 4-6 = middle left/center/right, 7-9 = bottom left/center/right." );

static ConVar gh_health_x( "gh_health_x", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Horizontal offset from the gh_health_align anchor, in HudLayout units (640x480 space, so it scales with the resolution)." );

static ConVar gh_health_y( "gh_health_y", "0", (FCVAR_CLIENTDLL | FCVAR_ARCHIVE),
	"Vertical offset from the gh_health_align anchor, in HudLayout units (640x480 space, so it scales with the resolution)." );

//-----------------------------------------------------------------------------
// Purpose: Health panel
//-----------------------------------------------------------------------------
class CHudHealth : public CHudElement, public CHudNumericDisplay
{
	DECLARE_CLASS_SIMPLE( CHudHealth, CHudNumericDisplay );

public:
	CHudHealth( const char *pElementName );
	virtual void Init( void );
	virtual void VidInit( void );
	virtual void Reset( void );
	virtual void OnThink();
			void MsgFunc_Damage( bf_read &msg );

	// Records the bounds HudLayout.res just handed us. That is the align-0 anchor
	// and the size every preset positions against, so it has to be captured
	// before ApplyLayoutConVars() moves the panel somewhere else.
	virtual void ApplySettings( KeyValues *inResourceData )
	{
		BaseClass::ApplySettings( inResourceData );
		m_Anchor.Capture( this );
		ApplyLayoutConVars();
	}

	// The scheme reload path runs LoadControlSettings and then InvalidateLayout,
	// so this lands after ApplySettings and gets the last word on our position.
	virtual void ApplySchemeSettings( vgui::IScheme *pScheme )
	{
		BaseClass::ApplySchemeSettings( pScheme );
		ApplyLayoutConVars();
	}

private:
	void ApplyLayoutConVars()
	{
		if ( m_Anchor.bHave )
		{
			const int curWide = ComputeRequiredWide( m_Anchor.wide );
			int curW = 0, curH = 0;
			GetSize( curW, curH );
			if ( curW != curWide || curH != m_Anchor.tall )
				SetSize( curWide, m_Anchor.tall );
		}
		GH_ApplyHudLayoutConVars( this, m_Anchor, gh_health_align, gh_health_x, gh_health_y );
	}

	GhHudLayoutAnchor m_Anchor;

	// old variables
	int		m_iHealth;

	int		m_bitsDamage;
};	

DECLARE_HUDELEMENT( CHudHealth );
DECLARE_HUD_MESSAGE( CHudHealth, Damage );

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CHudHealth::CHudHealth( const char *pElementName ) : CHudElement( pElementName ), CHudNumericDisplay(NULL, "HudHealth")
{
	SetHiddenBits( HIDEHUD_HEALTH | HIDEHUD_PLAYERDEAD | HIDEHUD_NEEDSUIT );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CHudHealth::Init()
{
	HOOK_HUD_MESSAGE( CHudHealth, Damage );
	Reset();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CHudHealth::Reset()
{
	m_iHealth		= INIT_HEALTH;
	m_bitsDamage	= 0;

	wchar_t *tempString = g_pVGuiLocalize->Find("#Valve_Hud_HEALTH");

	if (tempString)
	{
		SetLabelText(tempString);
	}
	else
	{
		SetLabelText(L"HEALTH");
	}
	SetDisplayValue(m_iHealth);
	ApplyLayoutConVars();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CHudHealth::VidInit()
{
	Reset();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CHudHealth::OnThink()
{
	// Первым делом, до выхода «здоровье не изменилось» ниже: это единственный
	// покадровый крючок панели, а здоровье меняется пару раз в минуту. Позже -
	// и переменные положения работали бы только когда получаешь урон.
	ApplyLayoutConVars();

	int newHealth = 0;
	C_BasePlayer *local = C_BasePlayer::GetLocalPlayer();
	if ( local )
	{
		// Never below zero
		newHealth = MAX( local->GetHealth(), 0 );
	}

	// Only update the fade if we've changed health
	if ( newHealth == m_iHealth )
	{
		return;
	}

	m_iHealth = newHealth;

	if ( m_iHealth >= 20 )
	{
		g_pClientMode->GetViewportAnimationController()->StartAnimationSequence("HealthIncreasedAbove20");
	}
	else if ( m_iHealth > 0 )
	{
		g_pClientMode->GetViewportAnimationController()->StartAnimationSequence("HealthIncreasedBelow20");
		g_pClientMode->GetViewportAnimationController()->StartAnimationSequence("HealthLow");
	}

	SetDisplayValue(m_iHealth);
	ApplyLayoutConVars();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CHudHealth::MsgFunc_Damage( bf_read &msg )
{

	int armor = msg.ReadByte();	// armor
	int damageTaken = msg.ReadByte();	// health
	long bitsDamage = msg.ReadLong(); // damage bits
	bitsDamage; // variable still sent but not used

	Vector vecFrom;

	vecFrom.x = msg.ReadBitCoord();
	vecFrom.y = msg.ReadBitCoord();
	vecFrom.z = msg.ReadBitCoord();

	// Actually took damage?
	if ( damageTaken > 0 || armor > 0 )
	{
		if ( damageTaken > 0 )
		{
			// start the animation
			g_pClientMode->GetViewportAnimationController()->StartAnimationSequence("HealthDamageTaken");
		}
	}
}