#pragma once
// gh_fast_load_soundscapes (server/soundscape_system.cpp) and
// gh_fast_load_cl_soundscapes (client/c_soundscape.cpp): a reload of the same map
// keeps the parsed soundscape table (server) or scripts (client).
//
// Both soundscape systems throw their parse away at every level init and read the
// manifest and every file it lists again (Shutdown + Init): 3.2-3.6 ms on the
// server and 5.0-5.3 ms on the client per warm save load in the lab, for the same
// ten files each time.
//
// A parse is kept only when a new one would be the same. The key is
//   - the map name (it names the map's own scripts/soundscapes_<map>.txt),
//   - the manifest, every file it lists, in order, and the map's own file when
//     the manifest does not list it: each by its bytes (size and CRC32), read
//     with the name and path ID the parse uses; a missing file counts too.
// A file whose parse could pull in other files (a KeyValues #include or #base,
// or UTF-16 text the scan cannot read) or that is there but cannot be read makes
// no key: such content parses on every level init, as before.
// The key is read before the parse it describes, so a file edited during a load
// makes the next load parse again instead of keeping a stale parse. The client
// parses the very bytes its key was read from.
//
// Reading the bytes is what the key costs: the engine's file lookups, not the
// parse, are most of the old cost. A server parse after a key read reads the
// files twice, so the server does not read the key at a level init on another
// map than its last parse: that one parses anyway, and a level transition is
// often never reloaded. The next level init on the same map reads the key and
// parses once more; the reloads after it keep the table. The client parses the
// key's bytes, so it reads the key at every level init.
// Lab medians (gh_load_profile 1), stock -> switch on: server warm reload 3.2 ->
// 1.4 ms, map change 3.2 -> 3.3, the first reload after a map change 3.6 -> 4.9;
// client warm reload 4.8 -> 2.6, map change 5.0 -> 5.5, first reload after a map
// change 4.8 -> 2.6.
// The flush commands (soundscape_flush, cl_soundscape_flush) forget the key.
// With a switch at 0 its system runs the stock Shutdown + Init on every level
// init.
//
// The key and its comparison are pure (no SDK includes), shared with the unit test
// tools/saveload_lab/fast_load_soundscapes_tests.cpp. The part that reads files
// is compiled into the game DLLs only (end of this file).
#include <string.h>

static const int GH_SOUNDSCAPE_KEY_FILES = 64;	// manifest + listed files + the map's own file
static const int GH_SOUNDSCAPE_KEY_MAP = 128;	// map name buffer, with its NUL

// GhSoundscapeFileId::size of a file the key cannot vouch for (see above).
static const int GH_SOUNDSCAPE_FILE_UNKNOWN = -2;

struct GhSoundscapeFileId {
	int size;			// bytes read; -1: missing; GH_SOUNDSCAPE_FILE_UNKNOWN
	unsigned int crc;	// CRC32 of those bytes (0 when missing)
};

struct GhSoundscapeKey {
	bool valid;			// false: nothing to keep (no parse yet, flushed, a file it cannot vouch for, or more than a key holds)
	char map[GH_SOUNDSCAPE_KEY_MAP];
	int count;
	GhSoundscapeFileId files[GH_SOUNDSCAPE_KEY_FILES];	// in the order the parse reads them
};

inline void GhSoundscapeKey_Forget(GhSoundscapeKey& key) {
	key.valid = false;
	key.map[0] = 0;
	key.count = 0;
}

// A new key for this map (NULL or "" outside a level).
inline void GhSoundscapeKey_Begin(GhSoundscapeKey& key, const char* map) {
	GhSoundscapeKey_Forget(key);
	const size_t len = map ? strlen(map) : 0;
	if (len >= sizeof(key.map))
		return;		// a name this long never keeps a parse
	memcpy(key.map, map ? map : "", len + 1);
	key.valid = true;
}

// The next file, in the order the parse reads it.
inline void GhSoundscapeKey_Add(GhSoundscapeKey& key, GhSoundscapeFileId id) {
	if (key.count >= GH_SOUNDSCAPE_KEY_FILES || id.size == GH_SOUNDSCAPE_FILE_UNKNOWN) {
		key.valid = false;
		return;
	}
	if (id.size < 0)
		id.crc = 0;
	key.files[key.count++] = id;
}

inline bool GhSoundscapeFileId_Same(const GhSoundscapeFileId& a, const GhSoundscapeFileId& b) {
	return a.size == b.size && a.crc == b.crc;
}

// Same map, same files, same bytes: a new parse would build the same scripts, so the
// system keeps its parse (no Shutdown + Init).
inline bool GhSoundscapeKey_Same(const GhSoundscapeKey& a, const GhSoundscapeKey& b) {
	if (!a.valid || !b.valid || a.count != b.count || strcmp(a.map, b.map) != 0)
		return false;
	for (int i = 0; i < a.count; i++) {
		if (!GhSoundscapeFileId_Same(a.files[i], b.files[i]))
			return false;
	}
	return true;
}

// False when the parse of these bytes could pull in other files, which the key
// does not cover: a KeyValues "#include" or "#base" anywhere, in any case (in a
// comment or a word like "#basement" it is a false hit that only costs a parse),
// or UTF-16 text (FF FE), which the parser converts before it reads directives.
inline bool GhSoundscapeBytes_Describable(const char* data, int len) {
	if (len >= 2 && (unsigned char)data[0] == 0xFF && (unsigned char)data[1] == 0xFE)
		return false;
	static const char* const directives[] = { "#include", "#base" };
	for (int i = 0; i < len; i++) {
		if (data[i] != '#')
			continue;
		for (int d = 0; d < 2; d++) {
			const char* w = directives[d];
			int k = 1;		// '#' matched; the rest are letters: | 0x20 is their lower case
			while (w[k] && i + k < len && (data[i + k] | 0x20) == w[k])
				++k;
			if (!w[k])
				return false;
		}
	}
	return true;
}

#if defined( CLIENT_DLL ) || defined( GAME_DLL )
// ---- the game DLLs: reading the key ------------------------------------------
#include "filesystem.h"
#include "KeyValues.h"
#include "tier1/checksum_crc.h"
#include "tier1/utlbuffer.h"
#include "tier1/utlstring.h"
#include "tier1/utlvector.h"

#define GH_SOUNDSCAPE_MANIFEST "scripts/soundscapes_manifest.txt"	// SOUNDSCAPE_MANIFEST_FILE of both systems

// The bytes a key was read from, by file name. The client's parse takes them
// instead of reading every file a second time: KeyValues::LoadFromFile reads a
// file's bytes, ends them with two NULs and calls LoadFromBuffer on them, and so
// does a parse from here. (The server parses with the engine's LoadKeyValues.)
class CGhSoundscapeBytes
{
public:
	CGhSoundscapeBytes() {}
	~CGhSoundscapeBytes() { m_data.PurgeAndDeleteElements(); }
	void Add( const char *name, CUtlBuffer *data ) { m_names.AddToTail( name ); m_data.AddToTail( data ); }
	// What was read under exactly this name, or NULL.
	const char *Find( const char *name ) const
	{
		for ( int i = 0; i < m_names.Count(); i++ )
		{
			if ( !Q_strcmp( m_names[i], name ) )
				return (const char *)m_data[i]->Base();
		}
		return NULL;
	}
private:
	CGhSoundscapeBytes( const CGhSoundscapeBytes & );				// owns its buffers: not copied
	CGhSoundscapeBytes &operator=( const CGhSoundscapeBytes & );
	CUtlVector< CUtlString > m_names;
	CUtlVector< CUtlBuffer * > m_data;
};

// One file's bytes, read with the name and path ID the parse uses; kept in
// pBytes when it is given.
inline GhSoundscapeFileId GhSoundscapeKey_ReadFile( const char *name, const char *pathID, CGhSoundscapeBytes *pBytes )
{
	GhSoundscapeFileId id = { -1, 0 };
	CUtlBuffer *buf = new CUtlBuffer;
	if ( filesystem->ReadFile( name, pathID, *buf ) )
	{
		const int bytes = buf->TellPut();
		id.size = GhSoundscapeBytes_Describable( (const char *)buf->Base(), bytes ) ? bytes : GH_SOUNDSCAPE_FILE_UNKNOWN;
		id.crc = CRC32_ProcessSingleBuffer( buf->Base(), bytes );
		// An empty file is not kept: LoadFromFile fails on one, and so does the
		// stock load the parse falls back to.
		if ( pBytes && bytes > 0 )
		{
			buf->PutChar( 0 );
			buf->PutChar( 0 );
			pBytes->Add( name, buf );
			return id;
		}
	}
	else if ( filesystem->FileExists( name, pathID ) )
	{
		id.size = GH_SOUNDSCAPE_FILE_UNKNOWN;	// there, but not read: not the same as missing
	}
	delete buf;
	return id;
}

// The manifest's "file" entries, read as both Init()s read them.
inline void GhSoundscapeKey_ReadList( CUtlVector< CUtlString > &files )
{
	files.RemoveAll();
	KeyValues *manifest = new KeyValues( GH_SOUNDSCAPE_MANIFEST );
	if ( filesystem->LoadKeyValues( *manifest, IFileSystem::TYPE_SOUNDSCAPE, GH_SOUNDSCAPE_MANIFEST, "GAME" ) )
	{
		for ( KeyValues *sub = manifest->GetFirstSubKey(); sub != NULL; sub = sub->GetNextKey() )
		{
			if ( !Q_stricmp( sub->GetName(), "file" ) )
				files.AddToTail( sub->GetString() );
		}
	}
	manifest->deleteThis();
}

// The key of the parse Init() would do now. filePathID is the path ID the system
// loads its files with. `files` is the manifest's file list that goes with
// `parsed`: it is read again only when the manifest's bytes are not the same.
// pBytes, if given, keeps the bytes of the listed files and the map's own file.
// Reading stops as soon as the key can no longer be valid: that level init parses.
inline void GhSoundscapeKey_Read( GhSoundscapeKey &key, const GhSoundscapeKey &parsed, CUtlVector< CUtlString > &files,
	const char *map, const char *filePathID, CGhSoundscapeBytes *pBytes = NULL )
{
	GhSoundscapeKey_Begin( key, map );
	if ( !key.valid )
		return;
	GhSoundscapeKey_Add( key, GhSoundscapeKey_ReadFile( GH_SOUNDSCAPE_MANIFEST, "GAME", NULL ) );
	if ( !key.valid )
		return;
	if ( !parsed.valid || parsed.count < 1 || !GhSoundscapeFileId_Same( parsed.files[0], key.files[0] ) )
		GhSoundscapeKey_ReadList( files );

	char mapFile[MAX_PATH];
	mapFile[0] = 0;
	if ( map && *map )
		Q_snprintf( mapFile, sizeof( mapFile ), "scripts/soundscapes_%s.txt", map );
	for ( int i = 0; i < files.Count(); i++ )
	{
		GhSoundscapeKey_Add( key, GhSoundscapeKey_ReadFile( files[i], filePathID, pBytes ) );
		if ( !key.valid )
			return;
		if ( mapFile[0] && FStrEq( files[i], mapFile ) )
			mapFile[0] = 0;		// listed: Init() does not load it a second time
	}
	if ( mapFile[0] )
	{
		GhSoundscapeFileId id = { -1, 0 };
		if ( filesystem->FileExists( mapFile ) )	// Init()'s test, then its load
			id = GhSoundscapeKey_ReadFile( mapFile, filePathID, pBytes );
		GhSoundscapeKey_Add( key, id );
	}
}
#endif
