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
	return false;
#endif
}

// First `cmp dword ptr [abs32], 1` in the first 48 bytes of a callback.
inline int* CmdSourceOperand(ConCommand* command) {
#ifdef WIN32
	const unsigned char* code = Callback(command);
	if (!code || !InModule(code, "engine.dll")) return NULL;
	for (int i = 0; i + 7 <= 48; ++i) {
		if (code[i] == 0x83 && code[i + 1] == 0x3D && code[i + 6] == 0x01) {
			int* address = *(int* const*)(code + i + 2);
			return InModule(address, "engine.dll") ? address : NULL;
		}
	}
#endif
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
		MEMORY_BASIC_INFORMATION info;
		if (VirtualQuery(stop, &info, sizeof(info)) && (info.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE)))
			source = stop;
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
