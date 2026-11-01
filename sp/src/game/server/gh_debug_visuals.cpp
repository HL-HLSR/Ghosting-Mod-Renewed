//=============================================================================
// gh_debug_visuals - cheat-gated debug overlay for mappers/routers:
//   gh_show_entity_names   - labels over entities (index/class/name/model)
// Purely visual (NDebugOverlay), nothing about the entities/world is modified.
// Everything requires sv_cheats 1 at runtime; with cheats off nothing draws.
// (gh_show_skybox lives in client.dll: game/client/gh_skybox_view.cpp.)
//=============================================================================
#include "cbase.h"
#include "ndebugoverlay.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// ConVars (all FCVAR_CHEAT; additionally checked against sv_cheats at runtime)
//-----------------------------------------------------------------------------
static ConVar gh_show_entity_names( "gh_show_entity_names", "0", FCVAR_ARCHIVE | FCVAR_CHEAT,
	"Draw labels (index/classname/targetname/model) over nearby entities. Requires sv_cheats 1." );

static ConVar gh_debug_draw_distance( "gh_debug_draw_distance", "2500", FCVAR_ARCHIVE | FCVAR_CHEAT,
	"Max distance from the player for gh_show_entity_names labels." );
static ConVar gh_debug_draw_names_alpha( "gh_debug_draw_names_alpha", "255", FCVAR_ARCHIVE | FCVAR_CHEAT,
	"Alpha of debug text labels (0-255)." );

// Runtime cheat gate: FCVAR_CHEAT protects the cvars themselves, but a value
// can survive from an earlier sv_cheats 1 session - so also require cheats NOW.
static bool GhDebug_CheatsOn()
{
	static ConVarRef sv_cheats( "sv_cheats" );
	return sv_cheats.IsValid() && sv_cheats.GetBool();
}

static int GhDebug_NamesAlpha() { return clamp( gh_debug_draw_names_alpha.GetInt(), 0, 255 ); }

//-----------------------------------------------------------------------------
// Per-frame drawing
//-----------------------------------------------------------------------------
class CGhDebugVisuals : public CAutoGameSystemPerFrame
{
public:
	CGhDebugVisuals() : CAutoGameSystemPerFrame( "CGhDebugVisuals" ) {}

	virtual void FrameUpdatePostEntityThink()
	{
		if ( !GhDebug_CheatsOn() || !gh_show_entity_names.GetBool() )
			return;

		CBasePlayer* pl = UTIL_GetLocalPlayer();
		if ( !pl )
			return;

		float maxDist = gh_debug_draw_distance.GetFloat();
		DrawEntityNames( pl, pl->EyePosition(), maxDist * maxDist );
	}

private:
	void DrawEntityNames( CBasePlayer* pl, const Vector& eye, float maxDistSqr )
	{
		int a = GhDebug_NamesAlpha();

		for ( CBaseEntity* ent = gEntList.FirstEnt(); ent; ent = gEntList.NextEnt( ent ) )
		{
			if ( !ent || ent->entindex() <= 0 )	// skip worldspawn
				continue;
			if ( ent == pl )
				continue;
			if ( ent->GetAbsOrigin().DistToSqr( eye ) > maxDistSqr )
				continue;

			const char* cls = ent->GetClassname();
			const char* name = STRING( ent->GetEntityName() );
			const char* model = STRING( ent->GetModelName() );
			bool bBrushModel = model && model[0] == '*';

			char line[256];
			Q_snprintf( line, sizeof( line ), "#%d %s", ent->entindex(), cls );
			NDebugOverlay::EntityText( ent->entindex(), 0, line, 0.03f, 255, 255, 255, a );
			int off = 1;
			if ( name && name[0] )
			{
				NDebugOverlay::EntityText( ent->entindex(), off++, name, 0.03f, 180, 255, 180, a );
			}
			if ( model && model[0] && !bBrushModel )
			{
				NDebugOverlay::EntityText( ent->entindex(), off++, model, 0.03f, 180, 220, 255, a );
			}
		}
	}
};

static CGhDebugVisuals g_GhDebugVisuals;
