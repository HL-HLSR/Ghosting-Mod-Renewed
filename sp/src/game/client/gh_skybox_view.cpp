//========= Ghosting Mod ==================================================//
//
// Purpose: gh_show_skybox - the current map's skybox tool faces
//          (tools/toolsskybox, tools/toolsskybox2d) drawn as real geometry
//          with the tools/toolsskybox texture, the way Hammer's textured 3D
//          view shows them, and depth-tested like any opaque world geometry:
//          only the faces really in front of the camera are seen, never one
//          behind a wall.
//
//          Which faces, their polygons and their texture coordinates come from
//          gh_skybox_geometry.h (pure, unit-tested); this file reads the BSP,
//          owns the arrays and the material, and draws.
//
//          Lifetime: nothing at all happens until gh_show_skybox is 1 with
//          sv_cheats 1. Then the faces are read once for the map (bounded by
//          GhSky::kMaxFaces / kMaxVertices), freed on every level shutdown and
//          read again for the next map. The material is made once per session.
//
//          Drawing: GhSkyboxView_DrawOpaque is called in
//          CBaseWorldView::DrawExecute right after DrawWorld, in both of its
//          branches: the faces are part of the world image, drawn after the
//          world's opaque surfaces and before entities and translucents, so
//          r_drawentities 0 / r_drawopaquerenderables 0 do not hide them, and
//          they follow the world into water reflections and refractions. Not a
//          renderable in the client leaf system: a renderable the size of the
//          map would take one entry per BSP leaf in a pool that holds 65535 in
//          all.
//
//          Z-fighting: each face is drawn GhSky::kNormalOffset (half a unit) in
//          front of its own plane, toward the side it is seen from; its texture
//          coordinates still come from the plane itself, so the pattern does not
//          shift. The engine never draws sky faces in the world pass
//          (engine/gl_rsurf.cpp R_DrawSurface only flags the sky as visible), so
//          those planes hold no depth of their own; what can still share one is
//          a flat sky-textured displacement or an overlay. Half a unit is more
//          than one step of the 24-bit depth buffer (near plane 7) out to about
//          7000 units. A depth bias was not an option: the material system's
//          only one is $decal, which also turns depth writes off and switches
//          the vertex shader to its decal combo (shaderlib/BaseShader.cpp), and
//          these faces must write depth so water and glass in front of them
//          still sort against them.
//
//=========================================================================//

#include "cbase.h"
#include "gh_skybox_view.h"
#include "gh_skybox_geometry.h"

#include "bspfile.h"
#include "bspflags.h"
#include "filesystem.h"
#include "materialsystem/imaterialsystem.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imaterialvar.h"
#include "materialsystem/imesh.h"
#include "materialsystem/itexture.h"
#include "KeyValues.h"
#include "viewrender.h"
#include "tier1/utlvector.h"

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

//-----------------------------------------------------------------------------
// gh_skybox_geometry.h restates public/bspfile.h so it can stay pure; hold
// every fact it relies on against the SDK's own definitions.
//-----------------------------------------------------------------------------
COMPILE_TIME_ASSERT( IDBSPHEADER == GhSky::kIdent );
COMPILE_TIME_ASSERT( MINBSPVERSION == GhSky::kMinVersion && BSPVERSION == GhSky::kMaxVersion );
COMPILE_TIME_ASSERT( HEADER_LUMPS == GhSky::kLumpCount && sizeof( dheader_t ) == GhSky::kHeaderBytes );
COMPILE_TIME_ASSERT( sizeof( lump_t ) == 16 && offsetof( lump_t, filelen ) == 4 && offsetof( lump_t, fourCC ) == 12 );
COMPILE_TIME_ASSERT( LUMP_PLANES == GhSky::kLumpPlanes && LUMP_TEXDATA == GhSky::kLumpTexdata );
COMPILE_TIME_ASSERT( LUMP_VERTEXES == GhSky::kLumpVertexes && LUMP_TEXINFO == GhSky::kLumpTexinfo );
COMPILE_TIME_ASSERT( LUMP_FACES == GhSky::kLumpFaces && LUMP_FACES_HDR == GhSky::kLumpFacesHdr );
COMPILE_TIME_ASSERT( LUMP_EDGES == GhSky::kLumpEdges && LUMP_SURFEDGES == GhSky::kLumpSurfedges );
COMPILE_TIME_ASSERT( LUMP_TEXDATA_STRING_DATA == GhSky::kLumpTexdataStringData );
COMPILE_TIME_ASSERT( LUMP_TEXDATA_STRING_TABLE == GhSky::kLumpTexdataStringTable );
COMPILE_TIME_ASSERT( sizeof( dplane_t ) == GhSky::kPlaneBytes && offsetof( dplane_t, normal ) == 0 );
COMPILE_TIME_ASSERT( sizeof( dtexdata_t ) == GhSky::kTexdataBytes );
COMPILE_TIME_ASSERT( offsetof( dtexdata_t, nameStringTableID ) == GhSky::kTexdataNameOfs );
COMPILE_TIME_ASSERT( offsetof( dtexdata_t, width ) == GhSky::kTexdataWidthOfs && offsetof( dtexdata_t, height ) == GhSky::kTexdataHeightOfs );
COMPILE_TIME_ASSERT( sizeof( dvertex_t ) == GhSky::kVertexBytes );
COMPILE_TIME_ASSERT( sizeof( texinfo_t ) == GhSky::kTexinfoBytes && offsetof( texinfo_t, textureVecsTexelsPerWorldUnits ) == 0 );
COMPILE_TIME_ASSERT( offsetof( texinfo_t, flags ) == GhSky::kTexinfoFlagsOfs && offsetof( texinfo_t, texdata ) == GhSky::kTexinfoTexdataOfs );
COMPILE_TIME_ASSERT( sizeof( dface_t ) == GhSky::kFaceBytes && offsetof( dface_t, planenum ) == 0 );
COMPILE_TIME_ASSERT( offsetof( dface_t, side ) == GhSky::kFaceSideOfs && offsetof( dface_t, firstedge ) == GhSky::kFaceFirstedgeOfs );
COMPILE_TIME_ASSERT( offsetof( dface_t, numedges ) == GhSky::kFaceNumedgesOfs && offsetof( dface_t, texinfo ) == GhSky::kFaceTexinfoOfs );
COMPILE_TIME_ASSERT( sizeof( dedge_t ) == GhSky::kEdgeBytes );
COMPILE_TIME_ASSERT( SURF_SKY == GhSky::kSurfSky && SURF_SKY2D == GhSky::kSurfSky2D );

//-----------------------------------------------------------------------------
// FCVAR_CHEAT guards setting it; GhSkyView_CheatsOn guards the value an earlier
// sv_cheats 1 left behind, on every frame and every draw.
//-----------------------------------------------------------------------------
static ConVar gh_show_skybox( "gh_show_skybox", "0", FCVAR_ARCHIVE | FCVAR_CHEAT,
	"Draw the map's skybox tool faces (tools/toolsskybox, tools/toolsskybox2d) textured like Hammer's 3D view, "
	"hidden behind walls like the world. Requires sv_cheats 1." );

static bool GhSkyView_CheatsOn()
{
	static ConVarRef sv_cheats( "sv_cheats" );
	return sv_cheats.IsValid() && sv_cheats.GetBool();
}

// The flat colour drawn when no tools/toolsskybox texture can be found: the
// sky blue the server-side view used.
#define GH_SKYVIEW_FALLBACK_COLOR	"[0.39 0.71 1]"
#define GH_SKYVIEW_MATERIAL_NAME	"__gh_skybox_view"

//-----------------------------------------------------------------------------
// The texture a material variable names, whether the material system has
// already turned it into a texture or still holds the VMT's string.
//-----------------------------------------------------------------------------
static bool GhSkyView_TextureVar( IMaterial *pMaterial, const char *pszVar, char *pszOut, int nOutLen )
{
	bool bFound = false;
	IMaterialVar *pVar = pMaterial->FindVar( pszVar, &bFound, false );
	if ( !bFound || !pVar )
		return false;

	const char *pszName = NULL;
	if ( pVar->GetType() == MATERIAL_VAR_TYPE_TEXTURE )
	{
		ITexture *pTexture = pVar->GetTextureValue();
		if ( pTexture && !pTexture->IsError() )
			pszName = pTexture->GetName();
	}
	else if ( pVar->GetType() == MATERIAL_VAR_TYPE_STRING )
	{
		pszName = pVar->GetStringValue();
	}
	if ( !pszName || !pszName[0] )
		return false;

	Q_strncpy( pszOut, pszName, nOutLen );
	return true;
}

// A texture that is really there: its .vtf on the GAME search path (the HL2
// VPKs included) and loadable by the material system.
static bool GhSkyView_TextureExists( const char *pszName )
{
	char szPath[MAX_PATH];
	Q_snprintf( szPath, sizeof( szPath ), "materials/%s.vtf", pszName );
	if ( !g_pFullFileSystem->FileExists( szPath, "GAME" ) )
		return false;
	ITexture *pTexture = materials->FindTexture( pszName, TEXTURE_GROUP_OTHER, false );
	return pTexture && !IsErrorTexture( pTexture );
}

//-----------------------------------------------------------------------------
// The lumps the faces are built from, read from the map file.
//-----------------------------------------------------------------------------
enum { GH_SKYVIEW_LUMP_COUNT = 9 };

static bool GhSkyView_ReadLumps( const char *pszFile, CUtlVector< unsigned char > *pRaw, GhSky::Lumps *pLumps,
								 const char **ppszProblem )
{
	memset( pLumps, 0, sizeof( *pLumps ) );
	FileHandle_t f = g_pFullFileSystem->Open( pszFile, "rb", "GAME" );
	if ( !f )
	{
		*ppszProblem = "the map file does not open";
		return false;
	}

	const unsigned int nFileSize = g_pFullFileSystem->Size( f );
	unsigned char header[GhSky::kHeaderBytes];
	GhSky::Header hdr;
	if ( g_pFullFileSystem->Read( header, sizeof( header ), f ) != (int)sizeof( header ) ||
		 !GhSky::ReadHeader( header, sizeof( header ), &hdr ) )
	{
		g_pFullFileSystem->Close( f );
		*ppszProblem = "not a VBSP file of version 19 or 20";
		return false;
	}

	// LUMP_FACES is what vbsp writes; a map that only has the HDR copy gets that.
	const int nFaceLump = hdr.lumps[GhSky::kLumpFaces].length > 0 ? (int)GhSky::kLumpFaces : (int)GhSky::kLumpFacesHdr;
	const int lumpIds[GH_SKYVIEW_LUMP_COUNT] =
	{
		GhSky::kLumpPlanes, GhSky::kLumpTexdata, GhSky::kLumpVertexes, GhSky::kLumpTexinfo, nFaceLump,
		GhSky::kLumpEdges, GhSky::kLumpSurfedges, GhSky::kLumpTexdataStringData, GhSky::kLumpTexdataStringTable,
	};
	GhSky::Span *const spans[GH_SKYVIEW_LUMP_COUNT] =
	{
		&pLumps->planes, &pLumps->texdata, &pLumps->vertexes, &pLumps->texinfo, &pLumps->faces,
		&pLumps->edges, &pLumps->surfedges, &pLumps->stringData, &pLumps->stringTable,
	};

	bool bOk = true;
	for ( int i = 0; bOk && i < GH_SKYVIEW_LUMP_COUNT; i++ )
	{
		const GhSky::Lump &lump = hdr.lumps[lumpIds[i]];
		if ( !GhSky::LumpReadable( lump, nFileSize ) )
		{
			*ppszProblem = "a geometry lump is packed or lies outside the file";
			bOk = false;
			break;
		}
		pRaw[i].EnsureCapacity( lump.length );
		pRaw[i].SetCount( lump.length );
		if ( lump.length > 0 )
		{
			g_pFullFileSystem->Seek( f, lump.offset, FILESYSTEM_SEEK_HEAD );
			if ( g_pFullFileSystem->Read( pRaw[i].Base(), lump.length, f ) != lump.length )
			{
				*ppszProblem = "the map file ends inside a lump";
				bOk = false;
				break;
			}
		}
		spans[i]->data = pRaw[i].Base();
		spans[i]->length = pRaw[i].Count();
	}
	g_pFullFileSystem->Close( f );
	return bOk;
}

//-----------------------------------------------------------------------------
// The faces of one map and the material they are drawn with.
//-----------------------------------------------------------------------------
class CGhSkyboxView
{
public:
	CGhSkyboxView() : m_pMaterial( NULL ), m_bMaterialTried( false ), m_bBuilt( false )
	{
		m_szLevel[0] = 0;
		m_szTexture[0] = 0;
	}

	bool IsBuiltFor( const char *pszLevel ) const { return m_bBuilt && !Q_stricmp( m_szLevel, pszLevel ); }
	int FaceCount() const { return m_Faces.Count(); }

	void Build( const char *pszLevel );
	void Free();
	void ReleaseMaterial();
	void Draw();

private:
	bool EnsureMaterial();

	CUtlVector< GhSky::Vertex >	m_Vertices;
	CUtlVector< GhSky::Face >	m_Faces;
	CUtlVector< int >			m_Visible;		// this view's faces, reused every draw
	IMaterial					*m_pMaterial;
	bool						m_bMaterialTried;
	bool						m_bBuilt;		// m_szLevel was read, whatever came of it
	char						m_szLevel[MAX_PATH];
	char						m_szTexture[MAX_PATH];	// empty: the flat colour
};

static CGhSkyboxView s_SkyboxView;

//-----------------------------------------------------------------------------
// UnlitGeneric over the texture Hammer shows on tools/toolsskybox: the real
// material's $basetexture, else the plain name, each only if its .vtf is
// really there. Without one, a flat colour. Unlit and without fog, as in
// Hammer; it writes depth like any opaque material. (The material's
// %toolTexture is not a candidate: in game the material system drops every %
// variable unless editor materials are allowed, materialsystem/cmaterial.cpp
// ParseMaterialVars.)
//-----------------------------------------------------------------------------
bool CGhSkyboxView::EnsureMaterial()
{
	if ( m_pMaterial )
		return true;
	if ( m_bMaterialTried )
		return false;
	m_bMaterialTried = true;

	char szCandidates[2][MAX_PATH];
	int nCandidates = 0;
	IMaterial *pReal = materials->FindMaterial( "tools/toolsskybox", TEXTURE_GROUP_OTHER, false );
	if ( pReal && !pReal->IsErrorMaterial() &&
		 GhSkyView_TextureVar( pReal, "$basetexture", szCandidates[nCandidates], MAX_PATH ) )
	{
		nCandidates++;
	}
	Q_strncpy( szCandidates[nCandidates++], "tools/toolsskybox", MAX_PATH );

	m_szTexture[0] = 0;
	for ( int i = 0; i < nCandidates && !m_szTexture[0]; i++ )
	{
		if ( GhSkyView_TextureExists( szCandidates[i] ) )
			Q_strncpy( m_szTexture, szCandidates[i], sizeof( m_szTexture ) );
	}

	KeyValues *pVMT = new KeyValues( "UnlitGeneric" );
	if ( m_szTexture[0] )
		pVMT->SetString( "$basetexture", m_szTexture );
	else
		pVMT->SetString( "$color", GH_SKYVIEW_FALLBACK_COLOR );
	pVMT->SetInt( "$nofog", 1 );

	// CreateMaterial takes the KeyValues and hands back the material with one
	// reference already taken for the caller (materialsystem/cmaterialsystem.cpp
	// CMaterialSystem::CreateMaterial). That reference is this view's: no second
	// one is taken, and ReleaseMaterial drops it at DLL shutdown.
	IMaterial *pMaterial = materials->CreateMaterial( GH_SKYVIEW_MATERIAL_NAME, pVMT );
	if ( !pMaterial )
		return false;
	if ( pMaterial->IsErrorMaterial() )
	{
		pMaterial->DecrementReferenceCount();
		return false;
	}
	m_pMaterial = pMaterial;
	return true;
}

void CGhSkyboxView::ReleaseMaterial()
{
	if ( m_pMaterial )
	{
		m_pMaterial->DecrementReferenceCount();
		m_pMaterial = NULL;
	}
	m_bMaterialTried = false;
}

void CGhSkyboxView::Free()
{
	m_Vertices.Purge();
	m_Faces.Purge();
	m_Visible.Purge();
	m_bBuilt = false;
	m_szLevel[0] = 0;
}

//-----------------------------------------------------------------------------
// Reads pszLevel ("maps/<name>.bsp") once: counts what the caps let in, takes
// exactly that much memory, fills it, and drops the raw lumps. Prints the one
// console line that says what will be drawn.
//-----------------------------------------------------------------------------
void CGhSkyboxView::Build( const char *pszLevel )
{
	Free();
	m_bBuilt = true;
	Q_strncpy( m_szLevel, pszLevel, sizeof( m_szLevel ) );

	GhSky::Stats st;
	memset( &st, 0, sizeof( st ) );
	{
		CUtlVector< unsigned char > raw[GH_SKYVIEW_LUMP_COUNT];
		GhSky::Lumps lumps;
		const char *pszProblem = "";
		if ( !GhSkyView_ReadLumps( pszLevel, raw, &lumps, &pszProblem ) )
		{
			Msg( "gh_show_skybox: %s: %s, nothing to draw.\n", pszLevel, pszProblem );
			return;
		}

		GhSky::Stats counted;
		GhSky::Build( lumps, NULL, GhSky::kMaxVertices, NULL, GhSky::kMaxFaces, &counted );
		m_Vertices.EnsureCapacity( counted.vertices );
		m_Vertices.SetCount( counted.vertices );
		m_Faces.EnsureCapacity( counted.faces );
		m_Faces.SetCount( counted.faces );
		m_Visible.EnsureCapacity( counted.faces );
		GhSky::Build( lumps, m_Vertices.Base(), m_Vertices.Count(), m_Faces.Base(), m_Faces.Count(), &st );
	}

	char szDropped[160] = { 0 };
	if ( st.malformed )
		Q_snprintf( szDropped, sizeof( szDropped ), ", %d broken faces skipped", st.malformed );
	if ( st.overCap )
	{
		const int nLen = Q_strlen( szDropped );
		Q_snprintf( szDropped + nLen, sizeof( szDropped ) - nLen, ", %d faces over the cap left out", st.overCap );
	}

	if ( !st.faces )
	{
		Msg( "gh_show_skybox: %s has no skybox tool faces%s, nothing to draw.\n", pszLevel, szDropped );
		return;
	}

	const bool bMaterial = EnsureMaterial();
	char szLook[MAX_PATH + 64];
	if ( !bMaterial )
		Q_strncpy( szLook, "no material could be made, nothing is drawn", sizeof( szLook ) );
	else if ( m_szTexture[0] )
		Q_snprintf( szLook, sizeof( szLook ), "material " GH_SKYVIEW_MATERIAL_NAME " (UnlitGeneric, $basetexture %s)", m_szTexture );
	else
		Q_strncpy( szLook, "material " GH_SKYVIEW_MATERIAL_NAME " (UnlitGeneric, flat colour: no tools/toolsskybox texture found)", sizeof( szLook ) );

	Msg( "gh_show_skybox: %s: %d faces (%d sky, %d 2D sky), %d triangles, %d vertices, %s%s.\n",
		pszLevel, st.faces, st.perCategory[GhSky::kSkybox], st.perCategory[GhSky::kSkybox2D], st.triangles,
		st.vertices, szLook, szDropped );
}

//-----------------------------------------------------------------------------
// The faces inside this view's frustum, as dynamic-mesh batches with the
// engine's own fan winding, so back faces cull exactly like the world's.
//-----------------------------------------------------------------------------
void CGhSkyboxView::Draw()
{
	const int nFaces = m_Faces.Count();
	if ( !nFaces || !m_pMaterial )
		return;

	m_Visible.RemoveAll();
	for ( int i = 0; i < nFaces; i++ )
	{
		const GhSky::Face &face = m_Faces[i];
		const Vector vecMins( face.mins[0], face.mins[1], face.mins[2] );
		const Vector vecMaxs( face.maxs[0], face.maxs[1], face.maxs[2] );
		if ( !engine->CullBox( vecMins, vecMaxs ) )
			m_Visible.AddToTail( i );
	}
	const int nVisible = m_Visible.Count();
	if ( !nVisible )
		return;

	CMatRenderContextPtr pRenderContext( materials );
	pRenderContext->MatrixMode( MATERIAL_MODEL );
	pRenderContext->PushMatrix();
	pRenderContext->LoadIdentity();

	IMesh *pMesh = pRenderContext->GetDynamicMesh( true, NULL, NULL, m_pMaterial );
	int nMaxVertices = 0, nMaxIndices = 0;
	if ( pMesh )
		pRenderContext->GetMaxToRender( pMesh, false, &nMaxVertices, &nMaxIndices );
	if ( nMaxVertices > 65535 )
		nMaxVertices = 65535;	// a batch's indices are unsigned short

	const GhSky::Vertex *pVertices = m_Vertices.Base();
	int nNext = 0;
	while ( pMesh && nNext < nVisible )
	{
		// A face bigger than a whole batch (only with a starved mesh budget) is
		// skipped; the faces after it are still drawn.
		int nBatchVertices = 0, nBatchIndices = 0;
		const int nEnd = GhSky::NextDrawableBatch( m_Faces.Base(), m_Visible.Base(), nVisible, &nNext,
												   nMaxVertices, nMaxIndices, &nBatchVertices, &nBatchIndices, NULL );
		if ( nEnd <= nNext )
			break;	// nothing left

		CMeshBuilder meshBuilder;
		meshBuilder.Begin( pMesh, MATERIAL_TRIANGLES, nBatchVertices, nBatchIndices );
		int nBase = 0;
		for ( int k = nNext; k < nEnd; k++ )
		{
			const GhSky::Face &face = m_Faces[ m_Visible[k] ];
			for ( int j = 0; j < face.vertexCount; j++ )
			{
				const GhSky::Vertex &v = pVertices[ face.firstVertex + j ];
				meshBuilder.Position3fv( v.pos );
				meshBuilder.TexCoord2fv( 0, v.uv );
				meshBuilder.Color4ub( 255, 255, 255, 255 );
				meshBuilder.AdvanceVertex();
			}
			// engine/gl_rsurf.h BuildIndicesForSurface: (0, j, j + 1)
			for ( int j = 1; j + 1 < face.vertexCount; j++ )
			{
				meshBuilder.FastIndex( (unsigned short)nBase );
				meshBuilder.FastIndex( (unsigned short)( nBase + j ) );
				meshBuilder.FastIndex( (unsigned short)( nBase + j + 1 ) );
			}
			nBase += face.vertexCount;
		}
		meshBuilder.End();
		pMesh->Draw();

		nNext = nEnd;
		if ( nNext < nVisible )
			pMesh = pRenderContext->GetDynamicMesh( true, NULL, NULL, m_pMaterial );
	}

	pRenderContext->MatrixMode( MATERIAL_MODEL );
	pRenderContext->PopMatrix();
}

//-----------------------------------------------------------------------------
// Called from CBaseWorldView::DrawExecute right after DrawWorld (see the
// header): main, monitor, water reflection and refraction views, with or
// without entities. The 3D skybox, shadow-depth and SSAO passes draw their
// world elsewhere and never get here; the checks below hold even if they did.
//-----------------------------------------------------------------------------
void GhSkyboxView_DrawOpaque( ERenderDepthMode depthMode )
{
	// What normal play pays: one cvar read.
	if ( !gh_show_skybox.GetBool() || depthMode != DEPTH_MODE_NORMAL )
		return;
	// sv_cheats right now, so turning it off stops the drawing in this frame.
	if ( !GhSkyView_CheatsOn() )
		return;
	// Not into the 3D skybox's own pass (its camera is scaled and elsewhere;
	// the main view draws these faces over it anyway), nor shadow / SSAO depth.
	const view_id_t view = CurrentViewID();
	if ( view == VIEW_3DSKY || view == VIEW_SHADOW_DEPTH_TEXTURE || view == VIEW_SSAO )
		return;
	s_SkyboxView.Draw();
}

//-----------------------------------------------------------------------------
// Builds for the current map once the view is wanted, frees on level
// shutdown, and prints one line when the view turns on or off - only ever
// after gh_show_skybox was set, never in normal play.
//-----------------------------------------------------------------------------
class CGhSkyboxViewSystem : public CAutoGameSystemPerFrame
{
public:
	CGhSkyboxViewSystem() : CAutoGameSystemPerFrame( "CGhSkyboxViewSystem" ), m_bLevelActive( false ), m_bOn( false ) {}

	virtual void LevelInitPostEntity()
	{
		m_bLevelActive = true;
	}

	virtual void LevelShutdownPreEntity()
	{
		// Quietly: the next map prints its own build line when the view is on.
		m_bLevelActive = false;
		m_bOn = false;
		s_SkyboxView.Free();
	}

	virtual void Shutdown()
	{
		s_SkyboxView.Free();
		s_SkyboxView.ReleaseMaterial();
	}

	virtual void Update( float )
	{
		// Normal play: gh_show_skybox is 0 and the view was never on - one cvar read.
		const bool bWanted = m_bLevelActive && gh_show_skybox.GetBool();
		if ( !bWanted && !m_bOn )
			return;

		const bool bCheats = GhSkyView_CheatsOn();
		if ( !bWanted || !bCheats )
		{
			if ( m_bOn )
			{
				m_bOn = false;
				Msg( bCheats ? "gh_show_skybox: off.\n" : "gh_show_skybox: off, sv_cheats is 0.\n" );
			}
			return;
		}

		const char *pszLevel = engine->GetLevelName();
		if ( pszLevel && pszLevel[0] && !s_SkyboxView.IsBuiltFor( pszLevel ) )
			s_SkyboxView.Build( pszLevel );

		if ( !m_bOn )
		{
			m_bOn = true;
			Msg( "gh_show_skybox: on, %d faces.\n", s_SkyboxView.FaceCount() );
		}
	}

private:
	bool m_bLevelActive;
	bool m_bOn;
};

static CGhSkyboxViewSystem s_GhSkyboxViewSystem;
