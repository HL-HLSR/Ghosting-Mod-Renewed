//=============================================================================
// gh_debug_visuals - cheat-gated debug overlays for mappers/routers:
//   gh_show_entity_names   - labels over entities (index/class/name/model)
//   gh_show_hidden_entities- boxes+labels for invisible entities and BSP tool
//                            brushes/surfaces (nodraw/clip/playerclip/...)
//   gh_show_skybox         - BSP skybox tool surfaces only
// Purely visual (NDebugOverlay), nothing about the entities/world is modified.
// NOT drawn here (stock debug commands already cover them):
//   - triggers    -> showtriggers_toggle
//   - playerclip  -> r_drawclipbrushes 2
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
static ConVar gh_show_hidden_entities( "gh_show_hidden_entities", "0", FCVAR_CHEAT,
	"Draw hidden entities (EF_NODRAW/invisible) and BSP tool brushes (nodraw/npcclip/hint/...). Triggers -> showtriggers_toggle, playerclip -> r_drawclipbrushes 2, skybox -> gh_show_skybox. Requires sv_cheats 1." );
static ConVar gh_show_skybox( "gh_show_skybox", "0", FCVAR_CHEAT,
	"Draw the map's skybox tool surfaces (tools/toolsskybox, 2D skybox). Requires sv_cheats 1." );

static ConVar gh_debug_draw_distance( "gh_debug_draw_distance", "2500", FCVAR_CHEAT,
	"Max distance from the player for debug overlays." );
static ConVar gh_debug_draw_alpha( "gh_debug_draw_alpha", "80", FCVAR_CHEAT,
	"Alpha of debug boxes/triangles (0-255)." );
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

// --- exclusion helpers: things stock debug commands already visualize --------

// Any trigger_* entity belongs to showtriggers_toggle.
static bool GH_IsTriggerClassname( const char* classname )
{
	return classname && V_strnicmp( classname, "trigger_", 8 ) == 0;
}

// Playerclip belongs to r_drawclipbrushes 2. Note this also matches
// tools/toolsclip via the contents check (it carries CONTENTS_PLAYERCLIP).
static bool GH_IsPlayerClipMaterial( const char* materialName )
{
	return materialName && V_stristr( materialName, "playerclip" ) != NULL;
}

static bool GH_IsPlayerClipContents( int contents )
{
	return ( contents & CONTENTS_PLAYERCLIP ) != 0;
}

//-----------------------------------------------------------------------------
// BSP tool-surface categories
//-----------------------------------------------------------------------------
enum GhToolCat
{
	CAT_NODRAW = 0,
	CAT_PLAYERCLIP,		// kept in the enum but never emitted: r_drawclipbrushes 2
	CAT_CLIP,			// kept in the enum but never emitted: r_drawclipbrushes 2
	CAT_NPCCLIP,
	CAT_INVISIBLE,
	CAT_INVISIBLELADDER,
	CAT_BLOCKBULLETS,
	CAT_BLOCKLOS,
	CAT_AREAPORTAL,
	CAT_OCCLUDER,
	CAT_ORIGIN,
	CAT_HINT,
	CAT_SKIP,
	CAT_FOG,
	CAT_SKYFOG,
	CAT_SKYBOX,
	CAT_SKYBOX2D,
	CAT_BLOCKLIGHT,
	CAT_COUNT
};

static const int s_CatColors[CAT_COUNT][3] =
{
	{ 255, 200,   0 },	// nodraw - yellow/orange
	{ 255,  64,  64 },	// playerclip - red
	{ 255, 128, 255 },	// clip - pink
	{  64, 128, 255 },	// npcclip - blue
	{ 160,  64, 255 },	// invisible - purple
	{  64, 255, 128 },	// invisibleladder - green
	{ 255, 255,  64 },	// blockbullets - bright yellow
	{ 200, 150, 100 },	// block_los - brown
	{   0, 255, 128 },	// areaportal - teal green
	{ 160, 160, 160 },	// occluder - gray
	{ 255, 255, 255 },	// origin - white
	{   0, 255, 255 },	// hint - cyan
	{ 110, 110, 110 },	// skip - dark gray
	{ 150, 200, 255 },	// fog - light blue
	{ 190, 220, 255 },	// skyfog - pale blue
	{ 100, 180, 255 },	// skybox - sky blue
	{  60, 120, 230 },	// skybox2d - deep blue
	{  80,  40,  10 },	// blocklight - dark brown
};

// Classifies a BSP material name ("TOOLS/TOOLSNODRAW"). -1 = not a tool we draw.
static int GhDebug_CatFromMaterialName( const char* name )
{
	if ( !name || !name[0] )
		return -1;
	if ( V_stristr( name, "tools/toolstrigger" ) )
		return -1;	// showtriggers_toggle owns triggers
	if ( GH_IsPlayerClipMaterial( name ) )
		return -1;	// r_drawclipbrushes 2 owns playerclip
	if ( V_stristr( name, "tools/toolsnodraw" ) )			return CAT_NODRAW;
	if ( V_stristr( name, "tools/toolsnpcclip" ) )			return CAT_NPCCLIP;
	if ( V_stristr( name, "tools/toolsclip" ) )				return -1;	// clips players too -> r_drawclipbrushes 2
	if ( V_stristr( name, "tools/toolsinvisibleladder" ) )	return CAT_INVISIBLELADDER;
	if ( V_stristr( name, "tools/toolsinvisible" ) )		return CAT_INVISIBLE;
	if ( V_stristr( name, "tools/toolsblockbullets" ) )		return CAT_BLOCKBULLETS;
	if ( V_stristr( name, "tools/toolsblocklight" ) )		return CAT_BLOCKLIGHT;
	if ( V_stristr( name, "tools/toolsblock_los" ) )		return CAT_BLOCKLOS;
	if ( V_stristr( name, "tools/toolsareaportal" ) )		return CAT_AREAPORTAL;
	if ( V_stristr( name, "tools/toolsoccluder" ) )			return CAT_OCCLUDER;
	if ( V_stristr( name, "tools/toolsorigin" ) )			return CAT_ORIGIN;
	if ( V_stristr( name, "tools/toolshint" ) )				return CAT_HINT;
	if ( V_stristr( name, "tools/toolsskip" ) )				return CAT_SKIP;
	if ( V_stristr( name, "tools/toolsskyfog" ) )			return CAT_SKYFOG;
	if ( V_stristr( name, "tools/toolsfog" ) )				return CAT_FOG;
	if ( V_stristr( name, "tools/toolsskybox2d" ) )			return CAT_SKYBOX2D;
	if ( V_stristr( name, "tools/toolsskybox" ) )			return CAT_SKYBOX;
	return -1;
}

//-----------------------------------------------------------------------------
// Cached debug triangles, rebuilt per map on demand
//-----------------------------------------------------------------------------
struct GhDebugTri
{
	Vector a, b, c;
	Vector center;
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
	t.center = ( a + b + c ) / 3.0f;
	t.cat = (short)cat;
	s_Tris.AddToTail( t );
}

// --- convex winding helpers (for face-less brushes like playerclip) ---------

static void GhWindingFromPlane( const Vector& n, float dist, CUtlVector<Vector>& w )
{
	Vector up = ( fabs( n.z ) < 0.9f ) ? Vector( 0, 0, 1 ) : Vector( 1, 0, 0 );
	Vector right = CrossProduct( n, up );
	VectorNormalize( right );
	up = CrossProduct( right, n );
	Vector org = n * dist;
	const float EXT = 65536.0f;
	w.RemoveAll();
	w.AddToTail( org - right * EXT + up * EXT );
	w.AddToTail( org + right * EXT + up * EXT );
	w.AddToTail( org + right * EXT - up * EXT );
	w.AddToTail( org - right * EXT - up * EXT );
}

// Keeps the part of the winding BEHIND the plane (brush planes face outward).
static bool GhClipWinding( CUtlVector<Vector>& w, const Vector& n, float dist )
{
	const float EPS = 0.01f;
	CUtlVector<Vector> out;
	int c = w.Count();
	for ( int i = 0; i < c; i++ )
	{
		const Vector& p1 = w[i];
		const Vector& p2 = w[( i + 1 ) % c];
		float d1 = DotProduct( n, p1 ) - dist;
		float d2 = DotProduct( n, p2 ) - dist;
		if ( d1 <= EPS )
			out.AddToTail( p1 );
		if ( ( d1 < -EPS && d2 > EPS ) || ( d1 > EPS && d2 < -EPS ) )
		{
			float t = d1 / ( d1 - d2 );
			out.AddToTail( p1 + ( p2 - p1 ) * t );
		}
	}
	w.RemoveAll();
	for ( int i = 0; i < out.Count(); i++ )
		w.AddToTail( out[i] );
	return w.Count() >= 3;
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

	CUtlVector<byte> planesRaw, vertsRaw, edgesRaw, surfedgesRaw, facesRaw,
		texinfoRaw, texdataRaw, tdStringData, tdStringTable, brushesRaw, brushsidesRaw;

	int numPlanes    = GhDebug_ReadLump( f, hdr, LUMP_PLANES, sizeof( dplane_t ), planesRaw );
	int numVerts     = GhDebug_ReadLump( f, hdr, LUMP_VERTEXES, sizeof( dvertex_t ), vertsRaw );
	int numEdges     = GhDebug_ReadLump( f, hdr, LUMP_EDGES, sizeof( dedge_t ), edgesRaw );
	int numSurfedges = GhDebug_ReadLump( f, hdr, LUMP_SURFEDGES, sizeof( int ), surfedgesRaw );
	int numFaces     = GhDebug_ReadLump( f, hdr, LUMP_FACES, sizeof( dface_t ), facesRaw );
	int numTexinfo   = GhDebug_ReadLump( f, hdr, LUMP_TEXINFO, sizeof( texinfo_t ), texinfoRaw );
	int numTexdata   = GhDebug_ReadLump( f, hdr, LUMP_TEXDATA, sizeof( dtexdata_t ), texdataRaw );
	GhDebug_ReadLump( f, hdr, LUMP_TEXDATA_STRING_DATA, 0, tdStringData );
	int numTdTable   = GhDebug_ReadLump( f, hdr, LUMP_TEXDATA_STRING_TABLE, sizeof( int ), tdStringTable );
	int numBrushes   = GhDebug_ReadLump( f, hdr, LUMP_BRUSHES, sizeof( dbrush_t ), brushesRaw );
	int numBrushsides= GhDebug_ReadLump( f, hdr, LUMP_BRUSHSIDES, sizeof( dbrushside_t ), brushsidesRaw );
	filesystem->Close( f );

	const dplane_t* planes = (const dplane_t*)planesRaw.Base();
	const dvertex_t* verts = (const dvertex_t*)vertsRaw.Base();
	const dedge_t* edges = (const dedge_t*)edgesRaw.Base();
	const int* surfedges = (const int*)surfedgesRaw.Base();
	const dface_t* faces = (const dface_t*)facesRaw.Base();
	const texinfo_t* texinfos = (const texinfo_t*)texinfoRaw.Base();
	const dtexdata_t* texdatas = (const dtexdata_t*)texdataRaw.Base();
	const int* tdTable = (const int*)tdStringTable.Base();
	const dbrush_t* brushes = (const dbrush_t*)brushesRaw.Base();
	const dbrushside_t* brushsides = (const dbrushside_t*)brushsidesRaw.Base();

	// texinfo index -> tool category (-1 none), resolved via texdata string table
	CUtlVector<short> texinfoCat;
	texinfoCat.SetCount( numTexinfo );
	for ( int i = 0; i < numTexinfo; i++ )
	{
		int cat = -1;
		const texinfo_t& ti = texinfos[i];
		if ( ti.texdata >= 0 && ti.texdata < numTexdata )
		{
			int nameId = texdatas[ti.texdata].nameStringTableID;
			if ( nameId >= 0 && nameId < numTdTable )
			{
				int ofs = tdTable[nameId];
				if ( ofs >= 0 && ofs < tdStringData.Count() )
					cat = GhDebug_CatFromMaterialName( (const char*)tdStringData.Base() + ofs );
			}
		}
		// Flags fallback for surfaces whose material didn't match by name.
		if ( cat < 0 )
		{
			if ( ti.flags & SURF_SKY2D )		cat = CAT_SKYBOX2D;
			else if ( ti.flags & SURF_SKY )		cat = CAT_SKYBOX;
			else if ( ti.flags & SURF_HINT )	cat = CAT_HINT;
			else if ( ti.flags & SURF_SKIP )	cat = CAT_SKIP;
			else if ( ti.flags & SURF_NODRAW )	cat = CAT_NODRAW;
		}
		texinfoCat[i] = (short)cat;
	}

	// --- Pass 1: real faces (skybox, hints that survived, misc tool faces) ---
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

	// --- Pass 2: face-less tool brushes (playerclip etc.) --------------------
	for ( int i = 0; i < numBrushes; i++ )
	{
		const dbrush_t& br = brushes[i];
		if ( br.numsides < 4 )
			continue;

		// Anything clipping the PLAYER is r_drawclipbrushes 2 territory -
		// skip the whole brush (this also covers tools/toolsclip).
		if ( GH_IsPlayerClipContents( br.contents ) )
			continue;

		// Whole-brush category from contents (clip volumes etc.). When there is
		// none, sides are classified INDIVIDUALLY by their own tool material -
		// a normal wall with one nodraw face must not get all its sides drawn.
		int brushCat = -1;
		if ( br.contents & CONTENTS_MONSTERCLIP )		brushCat = CAT_NPCCLIP;
		else if ( br.contents & CONTENTS_AREAPORTAL )	brushCat = CAT_AREAPORTAL;
		else if ( br.contents & CONTENTS_BLOCKLOS )		brushCat = CAT_BLOCKLOS;
		else if ( br.contents & CONTENTS_ORIGIN )		brushCat = CAT_ORIGIN;
		else if ( br.contents & CONTENTS_LADDER )		brushCat = CAT_INVISIBLELADDER;

		// Rebuild side polygons: winding on the side plane clipped by all other
		// side planes of this convex brush.
		for ( int s = 0; s < br.numsides; s++ )
		{
			int sideIdx = br.firstside + s;
			if ( sideIdx < 0 || sideIdx >= numBrushsides )
				break;
			// Bevel planes are collision-only expansion planes, not geometry.
			if ( brushsides[sideIdx].bevel )
				continue;

			int cat = brushCat;
			if ( cat < 0 )
			{
				short ti = brushsides[sideIdx].texinfo;
				if ( ti >= 0 && ti < numTexinfo )
					cat = texinfoCat[ti];
			}
			if ( cat < 0 )
				continue;
			// Faces already drew skybox walls; brush pass would double them.
			if ( cat == CAT_SKYBOX || cat == CAT_SKYBOX2D )
				continue;

			int planeIdx = brushsides[sideIdx].planenum;
			if ( planeIdx < 0 || planeIdx >= numPlanes )
				continue;
			Vector n( planes[planeIdx].normal[0], planes[planeIdx].normal[1], planes[planeIdx].normal[2] );
			float d = planes[planeIdx].dist;

			CUtlVector<Vector> w;
			GhWindingFromPlane( n, d, w );
			bool ok = true;
			for ( int s2 = 0; s2 < br.numsides && ok; s2++ )
			{
				if ( s2 == s )
					continue;
				int sideIdx2 = br.firstside + s2;
				if ( sideIdx2 < 0 || sideIdx2 >= numBrushsides )
					{ ok = false; break; }
				int planeIdx2 = brushsides[sideIdx2].planenum;
				if ( planeIdx2 < 0 || planeIdx2 >= numPlanes )
					continue;
				Vector n2( planes[planeIdx2].normal[0], planes[planeIdx2].normal[1], planes[planeIdx2].normal[2] );
				ok = GhClipWinding( w, n2, planes[planeIdx2].dist );
			}
			if ( !ok || w.Count() < 3 )
				continue;
			for ( int v = 2; v < w.Count(); v++ )
				GhDebug_AddTri( cat, w[0], w[v - 1], w[v] );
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
		bool bHidden = gh_show_hidden_entities.GetBool();
		bool bSky = gh_show_skybox.GetBool();
		if ( !bNames && !bHidden && !bSky )
			return;

		CBasePlayer* pl = UTIL_GetLocalPlayer();
		if ( !pl )
			return;
		Vector eye = pl->EyePosition();
		float maxDist = gh_debug_draw_distance.GetFloat();
		float maxDistSqr = maxDist * maxDist;

		if ( bNames || bHidden )
			DrawEntityOverlays( pl, eye, maxDistSqr, bNames, bHidden );

		if ( bHidden || bSky )
			DrawBspOverlays( eye, maxDistSqr, bHidden, bSky );
	}

private:
	void DrawEntityOverlays( CBasePlayer* pl, const Vector& eye, float maxDistSqr, bool bNames, bool bHidden )
	{
		int a = GhDebug_NamesAlpha();
		int boxA = GhDebug_Alpha();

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

			if ( bNames )
			{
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

			if ( bHidden )
			{
				// Triggers belong to showtriggers_toggle.
				if ( GH_IsTriggerClassname( cls ) )
					continue;

				bool bNoDraw = ent->IsEffectActive( EF_NODRAW );
				bool bInvisRender = ( ent->GetRenderMode() == kRenderNone ) ||
					( ent->GetRenderMode() != kRenderNormal && ent->GetRenderColor().a == 0 );
				bool bPoint = ( !model || !model[0] );

				if ( !bNoDraw && !bInvisRender && !bPoint )
					continue;

				int r, g, b;
				if ( bNoDraw )           { r = 0;   g = 200; b = 255; }	// cyan
				else if ( bInvisRender ) { r = 190; g = 80;  b = 255; }	// purple
				else                     { r = 255; g = 255; b = 0;   }	// point/info - yellow

				if ( bPoint )
				{
					NDebugOverlay::Cross3D( ent->GetAbsOrigin(), 4.0f, r, g, b,
						gh_debug_draw_no_depth_test.GetBool(), 0.03f );
				}
				else
				{
					NDebugOverlay::EntityBounds( ent, r, g, b, boxA, 0.03f );
				}

				char line[256];
				Q_snprintf( line, sizeof( line ), "[hidden] #%d %s%s%s%s%s",
					ent->entindex(), cls,
					( name && name[0] ) ? " " : "", ( name && name[0] ) ? name : "",
					( model && model[0] ) ? " " : "", ( model && model[0] ) ? model : "" );
				NDebugOverlay::EntityText( ent->entindex(), 3, line, 0.03f, r, g, b, a );
			}
		}
	}

	void DrawBspOverlays( const Vector& eye, float maxDistSqr, bool bHidden, bool bSky )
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

		for ( int i = 0; i < s_Tris.Count(); i++ )
		{
			const GhDebugTri& t = s_Tris[i];
			bool bIsSky = ( t.cat == CAT_SKYBOX || t.cat == CAT_SKYBOX2D );
			// Skybox is gh_show_skybox's job ONLY; gh_show_hidden_entities
			// draws every other tool category. No overlap either way.
			if ( bIsSky ? !bSky : !bHidden )
				continue;
			// Sky sits far away by design - don't distance-cull it, players
			// toggle it exactly to see the faraway sky shell.
			if ( !bIsSky && t.center.DistToSqr( eye ) > maxDistSqr )
				continue;
			const int* c = s_CatColors[t.cat];
			NDebugOverlay::Triangle( t.a, t.b, t.c, c[0], c[1], c[2], alpha, bNoDepth, 0.0f );
		}
	}
};

static CGhDebugVisuals g_GhDebugVisuals;
