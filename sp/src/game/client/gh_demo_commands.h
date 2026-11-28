#pragma once
#include "tier0/threadtools.h"
#include "tier1/convar.h"
#ifdef WIN32
#pragma warning(push)
#pragma warning(disable: 4005)
#include <windows.h>
#pragma warning(pop)
#undef PostMessage
#undef CreateEvent
#undef GetClassName
#else
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#endif

// Native demo commands, executed now on the main thread.
//
// ExecuteClientCmd defers execution when called from inside Cbuf_Execute, which
// let an old `stop` kill the next save/load segment, so commands are dispatched
// directly. The engine's `stop`, `playdemo` and `stopdemo` callbacks, however,
// only act when its global cmd_source is src_command. The server leaves it at
// src_client after running client string commands (setpause, unpause...), and
// a direct Dispatch then did nothing: the recorder's stop silently waited for
// the next level change. Restore src_command around the call. The address is
// read from the engine's own `stop` code (`cmp dword ptr [cmd_source], 1`) and
// confirmed against `playdemo`; if either check fails, the command buffer is
// used instead.
namespace GhDemoCmd {

inline const unsigned char* Callback(ConCommand* command) {
	// ConCommandBase: vtable, m_pNext, m_bRegistered, m_pszName, m_pszHelpString,
	// m_nFlags (24 bytes on x86); the command callback union follows it.
	if (!command) return NULL;
	return *(const unsigned char* const*)((const unsigned char*)command + 24);
}

inline bool InModule(const void* address, const char* module) {
#ifdef WIN32
	HMODULE base = GetModuleHandleA(module);
	if (!base) return false;
	const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
	const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)((const unsigned char*)base + dos->e_lfanew);
	const unsigned char* start = (const unsigned char*)base;
	return (const unsigned char*)address >= start && (const unsigned char*)address < start + nt->OptionalHeader.SizeOfImage;
#else
	if (!address || !module) return false;
	struct Ctx { const void* addr; const char* mod; bool hit; } ctx = { address, module, false };
	struct Helper {
		static int Cb(struct dl_phdr_info* info, size_t, void* data) {
			Ctx* c = static_cast<Ctx*>(data);
			if (!info->dlpi_name || !info->dlpi_name[0]) return 0;
			const char* base = strrchr(info->dlpi_name, '/');
			base = base ? base + 1 : info->dlpi_name;
			if (strcmp(base, c->mod) != 0) return 0;
			uintptr_t a = (uintptr_t)c->addr;
			for (int i = 0; i < info->dlpi_phnum; ++i) {
				if (info->dlpi_phdr[i].p_type != PT_LOAD) continue;
				uintptr_t lo = (uintptr_t)info->dlpi_addr + info->dlpi_phdr[i].p_vaddr;
				uintptr_t hi = lo + info->dlpi_phdr[i].p_memsz;
				if (a >= lo && a < hi) { c->hit = true; return 1; }
			}
			return 0;
		}
	};
	dl_iterate_phdr(Helper::Cb, &ctx);
	return ctx.hit;
#endif
}

// First `cmp dword ptr [abs32], 1` in the first 48 bytes of a callback.
inline int* CmdSourceOperand(ConCommand* command) {
	const unsigned char* code = Callback(command);
#ifdef WIN32
	const char* engMod = "engine.dll";
#else
	const char* engMod = "engine.so";
#endif
	if (!code || !InModule(code, engMod)) return NULL;
	for (int i = 0; i + 7 <= 48; ++i) {
		if (code[i] == 0x83 && code[i + 1] == 0x3D && code[i + 6] == 0x01) {
			int* address = *(int* const*)(code + i + 2);
			return InModule(address, engMod) ? address : NULL;
		}
	}
	return NULL;
}

inline int* CmdSource() {
	static bool resolved = false;
	static int* source = NULL;
	if (resolved) return source;
	resolved = true;
	int* stop = CmdSourceOperand(g_pCVar->FindCommand("stop"));
	int* play = CmdSourceOperand(g_pCVar->FindCommand("playdemo"));
	if (stop && stop == play) {
#ifdef WIN32
		MEMORY_BASIC_INFORMATION info;
		if (VirtualQuery(stop, &info, sizeof(info)) && (info.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE)))
			source = stop;
#else
		// Check /proc/self/maps that the address is in a writable mapping
		FILE* f = fopen("/proc/self/maps", "r");
		if (f) {
			char line[512];
			uintptr_t addr = (uintptr_t)stop;
			while (fgets(line, sizeof(line), f)) {
				unsigned long lo = 0, hi = 0;
				char perms[8] = "";
				if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) == 3) {
					if (addr >= (uintptr_t)lo && addr + sizeof(int) <= (uintptr_t)hi && perms[0] == 'r' && perms[1] == 'w') {
						source = stop;
						break;
					}
				}
			}
			fclose(f);
		}
#endif
	}
	if (!source) DevWarning("[GH demos] cmd_source not located; demo commands use the command buffer.\n");
	return source;
}

inline bool Dispatch(const char* text) {
	if (!ThreadInMainThread()) return false;
	CCommand args;
	if (!args.Tokenize(text) || !args.ArgC()) return false;
	ConCommand* command = g_pCVar->FindCommand(args.Arg(0));
	if (!command) return false;
	int* source = CmdSource();
	if (!source) {
		engine->ExecuteClientCmd(text);
		return true;
	}
	const int saved = *source;
	*source = 1; // src_command
	command->Dispatch(args);
	*source = saved;
	return true;
}

} // namespace GhDemoCmd

static bool GhDemoDispatch(const char* text) { return GhDemoCmd::Dispatch(text); }
