//========= Ghosting Mod ==================================================//
//
// Purpose: Player sprays, on the Counter-Strike: Source model.
//
// The point people usually get wrong about CS:S sprays is that they were
// never URLs. You picked a file off your own disk, the game turned it into a
// VTF, and that VTF was what travelled to other players. That is why sprays
// worked offline, with no server and nothing else running - and it is why
// this is built the same way rather than around a download.
//
// The pipeline:
//   1. gh_image.cpp decodes the picture the player picked into RGBA8888.
//   2. It is box-filtered down to a power-of-two square, at most 256 a side.
//   3. The pixels get a CRC. That CRC is the spray's name, for the whole rest
//      of its life - as a filename, as a material name, and (when the ghost
//      server learns to carry sprays) as the identifier on the wire. Same
//      picture, same name, so the material system's cache is right by
//      construction instead of needing to be invalidated.
//   4. A single frame, no-mip, BGRA8888 VTF is written next to the spray HL2
//      already ships at materials/vgui/logos/, and a decal material is built
//      over it in memory.
//   5. impulse 201 runs the stock trace on the server, which broadcasts the
//      player_decal temp entity, which lands in c_te_playerdecal.cpp - the
//      one place that asks this module for a material.
//
// Steps 1-4 touch no network at all, which is the whole reason for the shape.
//
//=========================================================================//

#ifndef GH_SPRAY_H
#define GH_SPRAY_H
#ifdef _WIN32
#pragma once
#endif

class IMaterial;

// Sprays are square and never larger than this. 256 is what the CS:S importer
// produced, and at the default decal scale it lands about the size of the
// player model - big enough to read, small enough not to swallow a wall.
#define GH_SPRAY_MAX_SIZE		256
#define GH_SPRAY_MIN_SIZE		8

// Hard ceiling on how many of one player's sprays can be on a map at once.
// gh_spray_max picks the number actually used and cannot exceed this; the
// constant exists so the decal keys handed to the engine can be laid out in
// a fixed, non-overlapping block per player.
#define GH_SPRAY_MAX_PER_MAP	32

// Other players' sprays we will hold at once. server.dll bounds what it will
// even write (GH_SPRAY_MAX_REMOTE there); this bounds what we turn into
// textures, which is the expensive half.
#define GH_SPRAY_MAX_REMOTE		16

// The wire blob: a deflated VTF, written beside the texture it came from. This
// is the only artefact that crosses the network, and everything about
// validating one is in this module - see the note on GhSpray_LoadRemote.
#define GH_SPRAY_BLOB_MAGIC		"GHS1"
#define GH_SPRAY_BLOB_HEADER	8			// magic (4) + uncompressed size (4)
// 160 KB, matching MAX_SPRAY_BYTES on the host and GH_SPRAY_MAX_BYTES in
// server.dll - all three have to agree or a picture is accepted by one side and
// thrown away by the next. Raised from 24 KB, which fit flat artwork and
// refused photographs: this is raw BGRA under deflate, and a 256x256 photo
// lands at 60-135 KB.
#define GH_SPRAY_MAX_BLOB_BYTES	163840

// Generous ceiling on a VTF header, used only to bound the declared size of an
// incoming blob before anything is allocated for it.
//
// Not the real header size, and deliberately not treated as one. CreateVTFTexture
// writes version 7.4 with an 88 byte header and a resource table - the 64 byte
// VTFFileHeaderV7_1_t in vtf.h is the base class, not the file. The exact size
// is settled in GhSpray_LoadRemote by building a reference and comparing, so
// nothing here has to know it.
#define GH_SPRAY_VTF_HEADER_MAX	256

//-----------------------------------------------------------------------------
// Loads a picture from an absolute path and makes it this player's spray.
// Everything is reported through Msg/Warning, so the console is the whole
// interface and there is nothing else to open.
//
// Returns false and fills pszErr on any failure.
//-----------------------------------------------------------------------------
bool GhSpray_SetFromFile( const char *pszFullPath, char *pszErr, int nErrLen );

//-----------------------------------------------------------------------------
// The decal material for a given engine player slot, or NULL if that player
// has no spray we can draw. c_te_playerdecal.cpp calls this instead of the
// stock CreateTempMaterialForPlayerLogo, which cannot work here: it keys off
// player_info_t::customFiles, a CRC only the engine's own file-upload system
// fills in, and singleplayer has no such system.
//-----------------------------------------------------------------------------
IMaterial *GhSpray_GetMaterialForPlayer( int nPlayerIndex );

//-----------------------------------------------------------------------------
// The key handed to IVEfx::PlayerDecalShoot as its userdata.
//
// This is what decides how many sprays a player can have on a map. The engine
// treats that pointer as an identity and removes any decal already carrying
// the same one, which is exactly why the stock code - which passes the player
// index and nothing else - gives every player precisely one spray, moved
// around rather than added to.
//
// Handing back a different key each call, cycling through gh_spray_max of
// them inside this player's reserved block, turns that single slot into as
// many as asked for. Each call advances the cycle, so call it once per decal.
//-----------------------------------------------------------------------------
void *GhSpray_NextDecalKey( int nPlayerIndex );

//-----------------------------------------------------------------------------
// Records where a spray was just stamped, so it can be taken back off.
//
// The engine marks player decals permanent, which is why r_cleardecals walks
// straight past them and only r_cleardecals permanent shifts them - and that
// takes every bullet hole and blood splat on the map with it.
//
// There is no "remove decal" in IVEfx at all. The only lever the client DLL
// has is the one PlayerDecalShoot already pulls: shooting a key replaces
// whatever decal is holding it. So a spray is hidden by being stamped over
// with a blank and brought back by being stamped again with its own material,
// and both need the position and the material it was stamped with - hence
// this. gh_spray_wipe and gh_sprays are the two things that use it.
//-----------------------------------------------------------------------------
void GhSpray_RememberStamp( void *pKey, int nEntity, const Vector &vecPos, IMaterial *pMaterial );

//-----------------------------------------------------------------------------
// True when the local player has a spray loaded and ready to stamp.
//-----------------------------------------------------------------------------
bool GhSpray_HaveLocal( void );

//-----------------------------------------------------------------------------
// CRC of the local spray's pixels - its identity. Zero when there is none.
// This is what the ghost server will announce when sprays learn to travel.
//-----------------------------------------------------------------------------
unsigned int GhSpray_LocalCRC( void );

//-----------------------------------------------------------------------------
// The finished VTF, exactly as it was written to disk. This is deliberately
// kept in memory: it is both what the renderer reads and what the ghost
// server will hand to other players, and there is no reason for those to be
// two different things. NULL when there is no spray.
//-----------------------------------------------------------------------------
const unsigned char *GhSpray_LocalVTF( int &nBytes );

#endif // GH_SPRAY_H
