// "No permissions to run 'ep2'" (owner 2026-11-24). engine.dll keeps a read-only table of
// {game folder name, Steam app id} pairs for Valve's own games (hl2 220, episodic 380, ep2 420, ...):
// a game folder of such a name runs as that Steam app (it even writes steam_appid.txt with it) and
// needs its licence. Our episodes are mods on Source SDK Base 2013 Singleplayer (gameinfo SteamAppId
// 243730) that only share the folder names, so their two entries get names no folder can have: the
// engine's licence check then treats them like ghostingmod. The table is found by its data alone (the
// strings and the pointer + app id pairs in .rdata, all three entries close together); no code is read,
// and nothing is written unless all of that holds. Compiled into client.dll and server.dll: whichever
// loads first patches (the lab: client.dll, before server.dll, whose load is where the engine starts
// the server game). NOT verified against the refusal itself: the lab's Steam never logs on, and the
// Steam app id (steam_appid.txt 420 / 380) is chosen before either DLL loads - a player test decides.
// The new names live in a process heap block that is never freed, so the table outlives both DLLs.
// Plain Win32 (no cbase.h, no precompiled header); runs at DLL load, where VirtualProtect is allowed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>

namespace {

struct Range {
	unsigned char* base;
	size_t size;
};

bool Rdata(HMODULE module, Range* out) {
	const unsigned char* image = reinterpret_cast<const unsigned char*>(module);
	const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
	if (!module || dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
	const IMAGE_NT_HEADERS32* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) return false;
	const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
	for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++s) {
		if (memcmp(s->Name, ".rdata\0", 7) == 0) {
			out->base = const_cast<unsigned char*>(image) + s->VirtualAddress;
			out->size = s->Misc.VirtualSize;
			return out->size > 16;
		}
	}
	return false;
}

// The one slot of r holding the address of a NUL-preceded copy of `name`, followed by app id `appId`
// (the table's layout: const char* folder; int appid). NULL unless exactly one such slot exists.
DWORD* Entry(const Range& r, const char* name, DWORD appId) {
	const size_t n = strlen(name) + 1;
	DWORD* found = NULL;
	int count = 0;
	for (size_t i = 1; i + n <= r.size; ++i) {
		if (r.base[i - 1] != 0 || memcmp(r.base + i, name, n) != 0) continue;
		const DWORD address = (DWORD)(uintptr_t)(r.base + i);
		for (size_t j = 0; j + 8 <= r.size; j += 4) {
			DWORD* slot = reinterpret_cast<DWORD*>(r.base + j);
			if (slot[0] == address && slot[1] == appId) { found = slot; ++count; }
		}
	}
	return count == 1 ? found : NULL;
}

bool Write(DWORD* slot, const char* value) {
	DWORD old = 0, ignored = 0;
	if (!VirtualProtect(slot, sizeof(DWORD), PAGE_READWRITE, &old)) return false;
	*slot = (DWORD)(uintptr_t)value;
	VirtualProtect(slot, sizeof(DWORD), old, &ignored);
	return true;
}

int s_state = 0;	// see GhModDirPermissionsState

const char kEpisodicName[] = "gh-mod-episodic";	// never a folder name the engine is given
const char kEp2Name[] = "gh-mod-ep2";

// A copy of name that is never freed (the engine's table keeps pointing at it after the game DLLs go).
const char* Resident(const char* name) {
	const size_t n = strlen(name) + 1;
	char* p = static_cast<char*>(HeapAlloc(GetProcessHeap(), 0, n));
	if (p) memcpy(p, name, n);
	return p;
}

bool Readable(const void* p) {
	MEMORY_BASIC_INFORMATION m;
	return VirtualQuery(p, &m, sizeof(m)) == sizeof(m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD));
}

// The 380 and 420 entries after hl2's already carry our names (the other game DLL loaded first).
bool PatchedNear(const Range& r, const DWORD* hl2) {
	bool episodic = false, ep2 = false;
	const unsigned char* end = r.base + r.size;
	for (const DWORD* slot = hl2; slot < hl2 + 0x100 / 4 && (const unsigned char*)(slot + 2) <= end; slot += 2) {
		const char* name = reinterpret_cast<const char*>((uintptr_t)slot[0]);
		if (!Readable(name) || !Readable(name + sizeof(kEpisodicName))) continue;
		if (slot[1] == 380 && !memcmp(name, kEpisodicName, sizeof(kEpisodicName))) episodic = true;
		if (slot[1] == 420 && !memcmp(name, kEp2Name, sizeof(kEp2Name))) ep2 = true;
	}
	return episodic && ep2;
}

struct Patch {
	Patch() {
		Range r;
		s_state = -1;
		if (!Rdata(GetModuleHandleA("engine.dll"), &r)) return;
		s_state = -2;
		DWORD* hl2 = Entry(r, "hl2", 220);
		DWORD* episodic = Entry(r, "episodic", 380);
		DWORD* ep2 = Entry(r, "ep2", 420);
		if (hl2 && !episodic && !ep2 && PatchedNear(r, hl2)) { s_state = 2; return; }	// patched by the other game DLL
		if (!hl2 || !episodic || !ep2) return;	// not the table we know: leave it
		const ptrdiff_t a = (unsigned char*)episodic - (unsigned char*)hl2, b = (unsigned char*)ep2 - (unsigned char*)hl2;
		if (a <= 0 || b <= 0 || a > 0x100 || b > 0x100 || a % 8 || b % 8) return;	// one table, 8-byte entries
		const char* episodicName = Resident(kEpisodicName);
		const char* ep2Name = Resident(kEp2Name);
		s_state = episodicName && ep2Name && Write(episodic, episodicName) && Write(ep2, ep2Name) ? 1 : -3;
	}
} s_patch;

}

// 1 patched here, 2 already patched by the other game DLL, -1 no engine.dll, -2 table not found, -3 write failed.
int GhModDirPermissionsState() { return s_state; }
