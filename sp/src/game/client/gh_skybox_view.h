//========= Ghosting Mod ==================================================//
//
// Purpose: gh_show_skybox - the map's skybox tool faces drawn textured, the
//          way Hammer's textured 3D view shows them (gh_skybox_view.cpp).
//
//=========================================================================//

#ifndef GH_SKYBOX_VIEW_H
#define GH_SKYBOX_VIEW_H
#ifdef _WIN32
#pragma once
#endif

#include "ivrenderview.h"	// ERenderDepthMode

// Called by CBaseWorldView::DrawExecute (viewrender.cpp) right after DrawWorld,
// with or without entities: the faces are drawn in the opaque pass, after the
// world, so the depth buffer hides every face that is behind a wall, and
// r_drawentities / r_drawopaquerenderables do not hide them.
// Returns at once unless gh_show_skybox is 1 and sv_cheats is 1 right now.
void GhSkyboxView_DrawOpaque( ERenderDepthMode depthMode );

#endif // GH_SKYBOX_VIEW_H
