//========= Ghosting Mod ==================================================//
//
// Purpose: Moving sprays between players over the ghost server.
//
// This module carries bytes. It builds no texture and parses no image format;
// the one thing it does with a stranger's blob before writing it to disk is
// GhSprayBlob_Check (game/shared/gh_spray_blob.cpp, unit-tested on its own):
// magic, declared size, a bounded inflate (zlib 1.3.2) into a fixed buffer,
// the VTF header compared byte for byte with the golden header, and the pixel
// CRC. Those are comparisons and a hash over bytes, never a structure read
// from them. A blob that fails is never written, and its sender's stamps are
// not passed on.
//
// client.dll's gh_spray.cpp keeps its own, older check against its own writer
// as a second line, and is still the side that decides whether the file on
// disk becomes a texture. If it says no, nothing has been rendered and nothing
// has been trusted.
//
// The names: our own blob is gh_<crc>.ghs, written by client.dll. Somebody
// else's is remote/gh_<crc>_<blob crc>.ghs (GH_SPRAY_REMOTE_DIR), the second
// CRC taken over the bytes we received, and a GhSprayStamp carries both so
// client.dll opens exactly the file this sender delivered. The two DLLs ship
// together; the host's wire format does not change. client.dll empties the
// remote folder once at startup.
//
// The handover in both directions is a file on disk, exactly as in CS:S, and
// for the same reason: a usermessage carries at most MAX_USER_MSG_DATA (255)
// bytes, so pixels cannot travel that way even between two DLLs in one process.
//
//=========================================================================//

#ifndef GH_SPRAYNET_H
#define GH_SPRAYNET_H
#ifdef _WIN32
#pragma once
#endif

#include "mathlib/vector.h"

namespace sf { class Packet; }

// Wire packet types, matching src/wire/packets.js on the host.
#define GH_SPRAY_PACKET_CHUNK	0x0F
#define GH_SPRAY_PACKET_STAMP	0x10

// Payload bytes in one chunk. The host will not parse a datagram over 512
// bytes (src/wire/limits.js), and the header costs 60 of them.
#define GH_SPRAY_CHUNK_BYTES	400

// Largest blob, matching MAX_SPRAY_BYTES on the host. A blob past this is
// refused by the host anyway; refusing it here too means never sending
// something that is going to be thrown away.
//
// 160 KB, up from 24 KB. The texture on the wire is raw BGRA and deflate only
// takes a 256x256 photograph down to 60-135 KB, so the old ceiling accepted
// artwork and quietly refused every photo.
#define GH_SPRAY_MAX_BYTES		163840

// Chunks per blob, derived from the two above with one spare - the same
// arithmetic as MAX_SPRAY_CHUNKS on the host.
#define GH_SPRAY_MAX_CHUNKS		( GH_SPRAY_MAX_BYTES / GH_SPRAY_CHUNK_BYTES + 2 )

// How many different players' sprays we will hold at once. The host only
// relays sprays of connected players, so this is really a bound on how much a
// misbehaving host can make us write.
#define GH_SPRAY_MAX_REMOTE		16

// Names arriving from the wire. GH_CHAT_MAX_LEN territory: the host caps a
// nickname at 31 bytes.
#define GH_SPRAY_NAME_LEN		32

//-----------------------------------------------------------------------------
// Called from the receive thread, straight out of parsePacket. Both take the
// packet mid-read and finish it.
//-----------------------------------------------------------------------------
void GhSprayNet_ReadChunk( sf::Packet *pPacket );
void GhSprayNet_ReadStamp( sf::Packet *pPacket );

//-----------------------------------------------------------------------------
// Main thread. Drains whatever the receive thread assembled, writes finished
// blobs to disk and tells client.dll about them; also pushes out a few pieces
// of our own spray when one is pending.
//-----------------------------------------------------------------------------
void GhSprayNet_Think( void );

//-----------------------------------------------------------------------------
// The local player picked a picture. client.dll has already written
// gh_<crc>.ghs next to it; this reads that file and queues it for upload.
//
// Called by the hidden "_gh_spray" command, which is how client.dll talks to
// this side.
//-----------------------------------------------------------------------------
void GhSprayNet_SetLocal( unsigned int nCRC );

//-----------------------------------------------------------------------------
// The host has answered our 'c' announce (GhostOnlineEngine::sendFirstData).
// Our picture is uploaded from here, once per session: not before (the host
// drops pieces from a session it does not know yet) and not again on every map
// change (the host keeps it for the whole session).
//-----------------------------------------------------------------------------
void GhSprayNet_OnSessionStart( void );

//-----------------------------------------------------------------------------
// The local player just sprayed, here. Called from CSprayCan::Think, which is
// where the trace that decided the position already happened.
//-----------------------------------------------------------------------------
void GhSprayNet_SendStamp( const Vector &vecPos );

//-----------------------------------------------------------------------------
// Forget every half-assembled spray, every queued stamp and who published
// which picture, and mark our own upload as not sent: the next session starts
// it again.
//
// Called on disconnect, after the receive thread has been joined (it writes
// the incoming state directly), and deliberately NOT on level shutdown: the
// session survives a map change, and dropping partial uploads there would lose
// a spray on every changelevel and every load.
//-----------------------------------------------------------------------------
void GhSprayNet_Reset( void );

//-----------------------------------------------------------------------------
// A player left the lobby: free the slot of an upload of theirs that can now
// never finish, and forget which picture they published. Main thread
// (GhostOnlineEngine::applyDisconnect).
//-----------------------------------------------------------------------------
void GhSprayNet_Forget( const char *pszName );

#endif // GH_SPRAYNET_H
