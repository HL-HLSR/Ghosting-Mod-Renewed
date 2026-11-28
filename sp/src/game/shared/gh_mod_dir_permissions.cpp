// "No permissions to run 'ep2'" (owner 2026-11-24). When engine.dll loads it fills a table of
// {Steam app id, game folder name} entries for Valve's own games in its .data (hl2 220, episodic 380,
// ep2 420, consecutive, the names pointing into its .rdata); the server start refuses a game folder of
// such a name unless the Steam account owns that app. Our episodes are mods on Source SDK Base 2013
// Singleplayer (gameinfo SteamAppId 243730, no steam.inf in the folder) that only share the folder
// names, so the 380 and 420 entries get names no folder can have. The table is found by its data alone,
// no code is read, and nothing is written unless exactly one such run of entries exists. Compiled into
// client.dll and server.dll: whichever loads first patches; both load before the server game starts.
// The new names live in process heap blocks that are never freed, so the table outlives both DLLs.
// Plain Win32 (no cbase.h, no precompiled header).
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

namespace {

struct Range {
	unsigned char* base;
	size_t size;
};

bool Section(HMODULE module, const char* name, Range* out) {
	const unsigned char* image = reinterpret_cast<const unsigned char*>(module);
	const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
	if (!module || dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
	const IMAGE_NT_HEADERS32* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) return false;
	const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
	for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
		if (memcmp(s->Name, name, strlen(name) + 1) == 0) {
			out->base = const_cast<unsigned char*>(image) + s->VirtualAddress;
			out->size = s->Misc.VirtualSize;
			return out->size > 24;
		}
	}
	return false;
}

int s_state = 0;	// see GhModDirPermissionsState

const char kEpisodicName[] = "gh-mod-episodic";	// never a folder name the engine is given
const char kEp2Name[] = "gh-mod-ep2";

// p points into r at the NUL-terminated `name`.
bool NameIn(const Range& r, DWORD p, const char* name) {
	const size_t n = strlen(name) + 1;
	const uintptr_t base = (uintptr_t)r.base;
	return p >= base && p - base + n <= r.size && memcmp((const void*)(uintptr_t)p, name, n) == 0;
}

bool Readable(const void* p) {
	MEMORY_BASIC_INFORMATION m;
	return VirtualQuery(p, &m, sizeof(m)) == sizeof(m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD));
}

// p already points at our name (the other game DLL patched first).
bool Ours(DWORD p, const char* name) {
	const size_t n = strlen(name) + 1;
	const char* s = (const char*)(uintptr_t)p;
	return p && Readable(s) && Readable(s + n - 1) && memcmp(s, name, n) == 0;
}

// A copy of name that is never freed (the engine's table keeps pointing at it after the game DLLs go).
const char* Resident(const char* name) {
	const size_t n = strlen(name) + 1;
	char* p = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, n));
	if (p) memcpy(p, name, n);
	return p;
}

struct Patch {
	Patch() {
		Range data, rdata;
		const HMODULE engine = GetModuleHandleA("engine.dll");
		s_state = -1;
		if (!Section(engine, ".data", &data) || !Section(engine, ".rdata", &rdata)) return;
		s_state = -2;
		DWORD* table = NULL;
		int count = 0, patched = 0;
		for (size_t i = 0; i + 24 <= data.size; i += 4) {
			DWORD* e = reinterpret_cast<DWORD*>(data.base + i);	// {220, "hl2"}, {380, "episodic"}, {420, "ep2"}
			if (e[0] != 220 || e[2] != 380 || e[4] != 420 || !NameIn(rdata, e[1], "hl2")) continue;
			if (NameIn(rdata, e[3], "episodic") && NameIn(rdata, e[5], "ep2")) { table = e; ++count; }
			else if (Ours(e[3], kEpisodicName) && Ours(e[5], kEp2Name)) ++patched;
		}
		if (count == 0 && patched == 1) { s_state = 2; return; }
		if (count != 1 || patched) return;	// not the table we know: leave it
		const char* episodicName = Resident(kEpisodicName);
		const char* ep2Name = Resident(kEp2Name);
		if (!episodicName || !ep2Name) { s_state = -3; return; }
		table[3] = (DWORD)(uintptr_t)episodicName;	// .data is writable
		table[5] = (DWORD)(uintptr_t)ep2Name;
		s_state = 1;
	}
} s_patch;

}

// 1 patched here, 2 already patched by the other game DLL, -1 no 32-bit engine.dll with .data and .rdata,
// -2 table not found (or not exactly one), -3 no memory.
int GhModDirPermissionsState() { return s_state; }
#else
int GhModDirPermissionsState() { return 0; }
#endif
