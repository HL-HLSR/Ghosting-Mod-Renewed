//=============================================================================
// gh_debug_visuals - cheat-gated debug overlays for mappers/routers:
//   gh_show_entity_names   - labels over entities (index/class/name/model)
//   gh_show_skybox         - BSP skybox tool surfaces only
// Purely visual (NDebugOverlay), nothing about the entities/world is modified.
// Everything requires sv_cheats 1 at runtime; with cheats off nothing draws.
//=============================================================================
#include "cbase.h"
#include "ndebugoverlay.h"
#include "filesystem.h"
#include "bspfile.h"
#include "bspflags.h"
#include "tier1/utlvector.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// ConVars (all FCVAR_CHEAT; additionally checked against sv_cheats at runtime)
//-----------------------------------------------------------------------------
static ConVar gh_show_entity_names( "gh_show_entity_names", "0", FCVAR_CHEAT,
	"Draw labels (index/classname/targetname/model) over nearby entities. Requires sv_cheats 1." );
static ConVar gh_show_skybox( "gh_show_skybox", "0", FCVAR_CHEAT,
	"Draw the map's skybox tool surfaces (tools/toolsskybox, 2D skybox). Requires sv_cheats 1." );

static ConVar gh_debug_draw_distance( "gh_debug_draw_distance", "2500", FCVAR_CHEAT,
	"Max distance from the player for debug overlays." );
static ConVar gh_debug_draw_alpha( "gh_debug_draw_alpha", "80", FCVAR_CHEAT,
	"Alpha of debug triangles (0-255)." );
static ConVar gh_debug_draw_names_alpha( "gh_debug_draw_names_alpha", "255", FCVAR_CHEAT,
	"Alpha of debug text labels (0-255)." );
static ConVar gh_debug_draw_no_depth_test( "gh_debug_draw_no_depth_test", "1", FCVAR_CHEAT,
	"Draw debug triangles through walls (1) or depth-tested (0)." );
static ConVar gh_debug_draw_max_triangles( "gh_debug_draw_max_triangles", "20000", FCVAR_CHEAT,
	"Cap on cached BSP debug triangles." );

// Runtime cheat gate: FCVAR_CHEAT protects the cvars themselves, but a value
// can survive from an earlier sv_cheats 1 session - so also require cheats NOW.
static bool GhDebug_CheatsOn()
{
	static ConVarRef sv_cheats( "sv_cheats" );
	return sv_cheats.IsValid() && sv_cheats.GetBool();
}

static int GhDebug_Alpha()      { return clamp( gh_debug_draw_alpha.GetInt(), 0, 255 ); }
static int GhDebug_NamesAlpha() { return clamp( gh_debug_draw_names_alpha.GetInt(), 0, 255 ); }

//-----------------------------------------------------------------------------
// BSP skybox surfaces
//-----------------------------------------------------------------------------
enum GhSkyCat
{
	CAT_SKYBOX = 0,
	CAT_SKYBOX2D,
	CAT_COUNT
};

static const int s_CatColors[CAT_COUNT][3] =
{
	{ 100, 180, 255 },	// skybox - sky blue
	{  60, 120, 230 },	// skybox2d - deep blue
};

// What a material name ("TOOLS/TOOLSSKYBOX") makes a face, tested in this order: sky, not sky,
// or decided by the surface flags. The other tool textures are listed only so they stay out of
// the skybox view even when they are compiled as sky (tools/toolsskyfog): the same faces as
// when this classifier also fed the hidden-entities view.
enum { GH_SKYNAME_NOT_SKY = -1, GH_SKYNAME_FLAGS = -2 };
static const struct { const char* sub; int what; } s_SkyNameRules[] =
{
	{ "tools/toolstrigger",			GH_SKYNAME_FLAGS },
	{ "playerclip",					GH_SKYNAME_FLAGS },
	{ "tools/toolsnodraw",			GH_SKYNAME_NOT_SKY },
	{ "tools/toolsnpcclip",			GH_SKYNAME_NOT_SKY },
	{ "tools/toolsclip",			GH_SKYNAME_FLAGS },
	{ "tools/toolsinvisible",		GH_SKYNAME_NOT_SKY },	// and toolsinvisibleladder
	{ "tools/toolsblockbullets",	GH_SKYNAME_NOT_SKY },
	{ "tools/toolsblocklight",		GH_SKYNAME_NOT_SKY },
	{ "tools/toolsblock_los",		GH_SKYNAME_NOT_SKY },
	{ "tools/toolsareaportal",		GH_SKYNAME_NOT_SKY },
	{ "tools/toolsoccluder",		GH_SKYNAME_NOT_SKY },
	{ "tools/toolsorigin",			GH_SKYNAME_NOT_SKY },
	{ "tools/toolshint",			GH_SKYNAME_NOT_SKY },
	{ "tools/toolsskip",			GH_SKYNAME_NOT_SKY },
	{ "tools/toolsskyfog",			GH_SKYNAME_NOT_SKY },
	{ "tools/toolsfog",				GH_SKYNAME_NOT_SKY },
	{ "tools/toolsskybox2d",		CAT_SKYBOX2D },
	{ "tools/toolsskybox",			CAT_SKYBOX },
};

// A face's skybox category from its material name and texinfo flags. -1 = not drawn.
static int GhDebug_SkyCat( const char* name, int flags )
{
	if ( name && name[0] )
	{
		for ( int i = 0; i < ARRAYSIZE( s_SkyNameRules ); i++ )
		{
			if ( !V_stristr( name, s_SkyNameRules[i].sub ) )
				continue;
			if ( s_SkyNameRules[i].what == GH_SKYNAME_NOT_SKY )
				return -1;
			if ( s_SkyNameRules[i].what >= 0 )
				return s_SkyNameRules[i].what;
			break;	// GH_SKYNAME_FLAGS
		}
	}
	// Flags fallback for surfaces whose material didn't match by name.
	if ( flags & SURF_SKY2D )	return CAT_SKYBOX2D;
	if ( flags & SURF_SKY )		return CAT_SKYBOX;
	return -1;
}

//-----------------------------------------------------------------------------
// Cached debug triangles, rebuilt per map on demand
//-----------------------------------------------------------------------------
struct GhDebugTri
{
	Vector a, b, c;
	short cat;
};

static CUtlVector<GhDebugTri> s_Tris;
static char s_szCacheMap[64] = { 0 };	// map the cache was built for
static bool s_bCacheTried = false;		// avoid re-parsing a broken bsp every frame

static void GhDebug_AddTri( int cat, const Vector& a, const Vector& b, const Vector& c )
{
	if ( s_Tris.Count() >= gh_debug_draw_max_triangles.GetInt() )
		return;
	GhDebugTri t;
	t.a = a; t.b = b; t.c = c;
	t.cat = (short)cat;
	s_Tris.AddToTail( t );
}

// --- BSP parsing -------------------------------------------------------------

// Reads one lump into a byte vector. Returns element count for stride > 0.
static int GhDebug_ReadLump( FileHandle_t f, const dheader_t& hdr, int lumpId, int stride, CUtlVector<byte>& out )
{
	const lump_t& l = hdr.lumps[lumpId];
	out.RemoveAll();
	if ( l.filelen <= 0 )
		return 0;
	out.SetCount( l.filelen );
	filesystem->Seek( f, l.fileofs, FILESYSTEM_SEEK_HEAD );
	if ( filesystem->Read( out.Base(), l.filelen, f ) != l.filelen )
	{
		out.RemoveAll();
		return 0;
	}
	return stride > 0 ? l.filelen / stride : 0;
}

static void GhDebug_BuildCache( const char* mapName )
{
	s_Tris.RemoveAll();
	Q_strncpy( s_szCacheMap, mapName, sizeof( s_szCacheMap ) );
	s_bCacheTried = true;

	char path[256];
	Q_snprintf( path, sizeof( path ), "maps/%s.bsp", mapName );
	FileHandle_t f = filesystem->Open( path, "rb", "GAME" );
	if ( !f )
	{
		Warning( "gh_debug_visuals: can't open %s\n", path );
		return;
	}

	dheader_t hdr;
	if ( filesystem->Read( &hdr, sizeof( hdr ), f ) != sizeof( hdr ) ||
		 hdr.ident != IDBSPHEADER || hdr.version < 19 || hdr.version > 21 )
	{
		Warning( "gh_debug_visuals: %s is not a supported VBSP (ident/version).\n", path );
		filesystem->Close( f );
		return;
	}

	CUtlVector<byte> vertsRaw, edgesRaw, surfedgesRaw, facesRaw,
		texinfoRaw, texdataRaw, tdStringData, tdStringTable;

	int numVerts     = GhDebug_ReadLump( f, hdr, LUMP_VERTEXES, sizeof( dvertex_t ), vertsRaw );
	int numEdges     = GhDebug_ReadLump( f, hdr, LUMP_EDGES, sizeof( dedge_t ), edgesRaw );
	int numSurfedges = GhDebug_ReadLump( f, hdr, LUMP_SURFEDGES, sizeof( int ), surfedgesRaw );
	int numFaces     = GhDebug_ReadLump( f, hdr, LUMP_FACES, sizeof( dface_t ), facesRaw );
	int numTexinfo   = GhDebug_ReadLump( f, hdr, LUMP_TEXINFO, sizeof( texinfo_t ), texinfoRaw );
	int numTexdata   = GhDebug_ReadLump( f, hdr, LUMP_TEXDATA, sizeof( dtexdata_t ), texdataRaw );
	GhDebug_ReadLump( f, hdr, LUMP_TEXDATA_STRING_DATA, 0, tdStringData );
	int numTdTable   = GhDebug_ReadLump( f, hdr, LUMP_TEXDATA_STRING_TABLE, sizeof( int ), tdStringTable );
	filesystem->Close( f );

	const dvertex_t* verts = (const dvertex_t*)vertsRaw.Base();
	const dedge_t* edges = (const dedge_t*)edgesRaw.Base();
	const int* surfedges = (const int*)surfedgesRaw.Base();
	const dface_t* faces = (const dface_t*)facesRaw.Base();
	const texinfo_t* texinfos = (const texinfo_t*)texinfoRaw.Base();
	const dtexdata_t* texdatas = (const dtexdata_t*)texdataRaw.Base();
	const int* tdTable = (const int*)tdStringTable.Base();

	// texinfo index -> skybox category (-1 none), resolved via texdata string table
	CUtlVector<short> texinfoCat;
	texinfoCat.SetCount( numTexinfo );
	for ( int i = 0; i < numTexinfo; i++ )
	{
		const char* name = NULL;
		const texinfo_t& ti = texinfos[i];
		if ( ti.texdata >= 0 && ti.texdata < numTexdata )
		{
			int nameId = texdatas[ti.texdata].nameStringTableID;
			if ( nameId >= 0 && nameId < numTdTable )
			{
				int ofs = tdTable[nameId];
				if ( ofs >= 0 && ofs < tdStringData.Count() )
					name = (const char*)tdStringData.Base() + ofs;
			}
		}
		texinfoCat[i] = (short)GhDebug_SkyCat( name, ti.flags );
	}

	// The skybox walls are real faces.
	for ( int i = 0; i < numFaces; i++ )
	{
		const dface_t& fc = faces[i];
		if ( fc.texinfo < 0 || fc.texinfo >= numTexinfo )
			continue;
		int cat = texinfoCat[fc.texinfo];
		if ( cat < 0 )
			continue;
		if ( fc.numedges < 3 )
			continue;

		// Reconstruct the polygon from surfedges and fan-triangulate.
		Vector v0, prev;
		bool bHave0 = false, bHavePrev = false;
		for ( int e = 0; e < fc.numedges; e++ )
		{
			int seIdx = fc.firstedge + e;
			if ( seIdx < 0 || seIdx >= numSurfedges )
				break;
			int se = surfedges[seIdx];
			int edgeIdx = se >= 0 ? se : -se;
			if ( edgeIdx >= numEdges )
				break;
			int vIdx = se >= 0 ? edges[edgeIdx].v[0] : edges[edgeIdx].v[1];
			if ( vIdx >= numVerts )
				break;
			Vector p( verts[vIdx].point[0], verts[vIdx].point[1], verts[vIdx].point[2] );
			if ( !bHave0 ) { v0 = p; bHave0 = true; }
			else if ( !bHavePrev ) { prev = p; bHavePrev = true; }
			else { GhDebug_AddTri( cat, v0, prev, p ); prev = p; }
		}
	}

	Msg( "gh_debug_visuals: cached %d debug triangles for %s.\n", s_Tris.Count(), mapName );
}

//-----------------------------------------------------------------------------
// Per-frame drawing
//-----------------------------------------------------------------------------
class CGhDebugVisuals : public CAutoGameSystemPerFrame
{
public:
	CGhDebugVisuals() : CAutoGameSystemPerFrame( "CGhDebugVisuals" ) {}

	virtual void LevelShutdownPostEntity()
	{
		s_Tris.RemoveAll();
		s_szCacheMap[0] = 0;
		s_bCacheTried = false;
	}

	virtual void FrameUpdatePostEntityThink()
	{
		if ( !GhDebug_CheatsOn() )
			return;

		bool bNames = gh_show_entity_names.GetBool();
		bool bSky = gh_show_skybox.GetBool();
		if ( !bNames && !bSky )
			return;

		CBasePlayer* pl = UTIL_GetLocalPlayer();
		if ( !pl )
			return;

		if ( bNames )
		{
			float maxDist = gh_debug_draw_distance.GetFloat();
			DrawEntityNames( pl, pl->EyePosition(), maxDist * maxDist );
		}

		if ( bSky )
			DrawSkyboxOverlay();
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

	void DrawSkyboxOverlay()
	{
		const char* map = STRING( gpGlobals->mapname );
		if ( !map || !map[0] )
			return;

		// Lazy build (once per map, only when someone actually enables this).
		if ( !s_bCacheTried || Q_stricmp( s_szCacheMap, map ) != 0 )
			GhDebug_BuildCache( map );
		if ( !s_Tris.Count() )
			return;

		int alpha = GhDebug_Alpha();
		bool bNoDepth = gh_debug_draw_no_depth_test.GetBool();

		// Sky sits far away by design - don't distance-cull it, players
		// toggle it exactly to see the faraway sky shell.
		for ( int i = 0; i < s_Tris.Count(); i++ )
		{
			const GhDebugTri& t = s_Tris[i];
			const int* c = s_CatColors[t.cat];
			NDebugOverlay::Triangle( t.a, t.b, t.c, c[0], c[1], c[2], alpha, bNoDepth, 0.0f );
		}
	}
};

static CGhDebugVisuals g_GhDebugVisuals;
