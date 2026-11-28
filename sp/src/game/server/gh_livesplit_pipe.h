#pragma once
//=============================================================================
// LiveSplit's command pipe: the transport of gh_timer_mirror (gh_lsmirror.cpp).
// Plain Win32 (no cbase.h), so tools\livesplit\livesplit_pipe_tests.cpp runs
// this very code against pipes of its own. The pipe name is the caller's:
// "\\.\pipe\LiveSplit" only at the call sites.
//
// LiveSplit opens \\.\pipe\LiveSplit by itself at start, no setup: the same
// commands as its TCP server, one per line ("\r\n" or "\n"), each reply one
// line ended by a bare "\n", the connection open across commands, and no reply
// to a command without a return value. A pipe read has no timeout of its own,
// so every transfer here is overlapped and waited for with one, then cancelled:
// a hung LiveSplit costs the caller its timeout, never more.
//=============================================================================
#include <windows.h>
#include <string.h>
#include <stdlib.h>

// A query's outcome. Only DEAD (no reply in time, or the pipe broke) can leave a
// reply owed, which on the same connection would answer the next command: the
// caller closes the connection then. EMPTY is a reply that was an empty line.
enum { GH_LSQ_OK = 0, GH_LSQ_EMPTY = 1, GH_LSQ_DEAD = 2 };

struct GhLsPipe {
	HANDLE h;	// INVALID_HANDLE_VALUE: closed
	HANDLE ev;	// the event of the one transfer in flight
};

inline void GhLsPipe_Init(GhLsPipe& p) {
	p.h = INVALID_HANDLE_VALUE;
	p.ev = NULL;
}

inline bool GhLsPipe_IsOpen(const GhLsPipe& p) {
	return p.h != INVALID_HANDLE_VALUE;
}

// Milliseconds, monotonic. Not GetTickCount or WaitForSingleObject below: after cbase.h tier0's
// protected_things.h renames those to *__USE_VCR_MODE, which do not link.
inline DWORD GhLsPipe_NowMs() {
	LARGE_INTEGER f, c;
	QueryPerformanceFrequency(&f);
	QueryPerformanceCounter(&c);
	return (DWORD)(c.QuadPart * 1000 / f.QuadPart);
}

inline void GhLsPipe_Close(GhLsPipe& p) {
	if (p.h != INVALID_HANDLE_VALUE)
		CloseHandle(p.h);
	if (p.ev)
		CloseHandle(p.ev);
	GhLsPipe_Init(p);
}

// No such pipe: false at once. Every instance taken (LiveSplit makes the next one
// right after a client connects): waits for one up to timeoutMs. The pipe there but
// refusing this process (ERROR_ACCESS_DENIED: a LiveSplit run as administrator keeps
// the default DACL, Everyone may only read): false at once, *denied set.
inline bool GhLsPipe_Open(GhLsPipe& p, const char* name, int timeoutMs, bool* denied = NULL) {
	if (denied)
		*denied = false;
	GhLsPipe_Close(p);
	const DWORD start = GhLsPipe_NowMs();
	for (;;) {
		// SECURITY_IDENTIFICATION: whoever serves the pipe may learn who connected, never act as the game.
		HANDLE h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
			FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
		if (h != INVALID_HANDLE_VALUE) {
			p.ev = CreateEventA(NULL, TRUE, FALSE, NULL);
			if (!p.ev) {
				CloseHandle(h);
				return false;
			}
			p.h = h;
			return true;
		}
		const DWORD error = GetLastError();
		if (denied)
			*denied = error == ERROR_ACCESS_DENIED;
		const DWORD spent = GhLsPipe_NowMs() - start;
		if (error != ERROR_PIPE_BUSY || spent >= (DWORD)timeoutMs || !WaitNamedPipeA(name, (DWORD)timeoutMs - spent))
			return false;
	}
}

// One overlapped read or write, waited for up to timeoutMs. False on an error, on
// nothing moved, or at the timeout - the transfer is then cancelled and settled,
// so buf is free again.
inline bool GhLsPipe_Transfer(GhLsPipe& p, bool write, void* buf, DWORD size, DWORD& done, DWORD timeoutMs) {
	OVERLAPPED ov;
	memset(&ov, 0, sizeof(ov));
	ov.hEvent = p.ev;
	done = 0;
	const BOOL ok = write ? WriteFile(p.h, buf, size, NULL, &ov) : ReadFile(p.h, buf, size, NULL, &ov);
	if (!ok && GetLastError() != ERROR_IO_PENDING)
		return false;
	if (WaitForSingleObjectEx(p.ev, timeoutMs, FALSE) != WAIT_OBJECT_0) {
		CancelIo(p.h);	// this thread's transfer
		GetOverlappedResult(p.h, &ov, &done, TRUE);
		return false;
	}
	return GetOverlappedResult(p.h, &ov, &done, FALSE) && done > 0;
}

// The first line of the size bytes at buf, without its "\n" or "\r\n", into out
// (outSize >= 1, cut to fit). False while no "\n" has come.
inline bool GhLsPipe_Line(const char* buf, int size, char* out, int outSize) {
	const char* nl = size > 0 ? (const char*)memchr(buf, '\n', size) : NULL;
	if (!nl)
		return false;
	int n = (int)(nl - buf);
	if (n > 0 && buf[n - 1] == '\r')
		--n;
	if (n > outSize - 1)
		n = outSize - 1;
	memcpy(out, buf, n);
	out[n] = 0;
	return true;
}

// One command (with its line end) and its reply line, both within timeoutMs.
inline int GhLsPipe_Query(GhLsPipe& p, const char* cmd, char* out, int outSize, int timeoutMs) {
	out[0] = 0;
	if (!GhLsPipe_IsOpen(p))
		return GH_LSQ_DEAD;
	const DWORD start = GhLsPipe_NowMs();
	const DWORD len = (DWORD)strlen(cmd);
	DWORD done = 0;
	if (!GhLsPipe_Transfer(p, true, (void*)cmd, len, done, timeoutMs) || done != len)
		return GH_LSQ_DEAD;
	char buf[128];
	int have = 0;
	while (!GhLsPipe_Line(buf, have, out, outSize)) {
		const DWORD spent = GhLsPipe_NowMs() - start;
		// A line longer than any LiveSplit reply: its rest would answer the next command.
		if (spent >= (DWORD)timeoutMs || have == (int)sizeof(buf)
			|| !GhLsPipe_Transfer(p, false, buf + have, sizeof(buf) - have, done, (DWORD)timeoutMs - spent))
			return GH_LSQ_DEAD;
		have += (int)done;
	}
	return out[0] ? GH_LSQ_OK : GH_LSQ_EMPTY;
}

// The finish's one reading of LiveSplit (GhLsMirror_QueryFinal), on a connection of its own. The game thread
// waits for it, so every step - the open, each query - draws on the one budgetMs.
// LiveSplit's getfinaltime answers the COMPARISON's final time (the personal best's) while its timer has not
// ended (lab 2026-11-28, a splits file with a best): the final time is asked only once getcurrenttimerphase says
// Ended. SourceSplit makes the last split a moment after the game's finish frame, so the phase is asked again for
// up to endedWaitMs. Not ended by then: the time is getcurrenttime, and `ended` says it is no final time.
struct GhLsFinal {
	bool opened;		// the pipe was there
	bool ended;			// LiveSplit's timer had ended: time is its final time
	bool hasSplit;		// ended: the last split was read whole
	char time[64];		// ended ? getfinaltime : getcurrenttime; "" = no reply
	int splitIndex;		// getsplitindex
	char splitName[64];	// getprevioussplitname
	char splitTime[32];	// getlastsplittime
};

// One query within what is left of the budget (at most 150 ms); DEAD once nothing is left.
inline int GhLsPipe_BudgetQuery(GhLsPipe& p, const char* cmd, char* out, int outSize, DWORD start, int budgetMs) {
	const int left = budgetMs - (int)(GhLsPipe_NowMs() - start);
	out[0] = 0;
	return left > 0 ? GhLsPipe_Query(p, cmd, out, outSize, left < 150 ? left : 150) : GH_LSQ_DEAD;
}

inline void GhLsPipe_ReadFinal(const char* name, int budgetMs, int endedWaitMs, GhLsFinal& f) {
	memset(&f, 0, sizeof(f));
	const DWORD start = GhLsPipe_NowMs();
	GhLsPipe p;
	GhLsPipe_Init(p);
	if (!GhLsPipe_Open(p, name, budgetMs < 150 ? budgetMs : 150))
		return;
	f.opened = true;
	char reply[64];
	int rc;
	for (;;) {
		rc = GhLsPipe_BudgetQuery(p, "getcurrenttimerphase\r\n", reply, sizeof(reply), start, budgetMs);
		f.ended = rc == GH_LSQ_OK && !strcmp(reply, "Ended");
		if (f.ended || rc == GH_LSQ_DEAD || (int)(GhLsPipe_NowMs() - start) >= endedWaitMs)
			break;
		SleepEx(10, FALSE);
	}
	// After a query that got no reply the connection owes one: nothing more is asked on it.
	if (rc != GH_LSQ_DEAD && !f.ended) {
		if (GhLsPipe_BudgetQuery(p, "getcurrenttime\r\n", f.time, sizeof(f.time), start, budgetMs) == GH_LSQ_DEAD)
			f.time[0] = 0;
	} else if (f.ended) {
		if (GhLsPipe_BudgetQuery(p, "getfinaltime\r\n", f.time, sizeof(f.time), start, budgetMs) == GH_LSQ_DEAD) {
			f.time[0] = 0;
		} else if (GhLsPipe_BudgetQuery(p, "getsplitindex\r\n", reply, sizeof(reply), start, budgetMs) == GH_LSQ_OK) {
			const char* digits = reply[0] == '-' ? reply + 1 : reply;
			bool number = digits[0] != 0;
			for (const char* c = digits; *c; ++c)
				number = number && *c >= '0' && *c <= '9';
			if (number) {
				f.splitIndex = atoi(reply);
				f.hasSplit = GhLsPipe_BudgetQuery(p, "getprevioussplitname\r\n", f.splitName, sizeof(f.splitName), start, budgetMs) != GH_LSQ_DEAD
					&& GhLsPipe_BudgetQuery(p, "getlastsplittime\r\n", f.splitTime, sizeof(f.splitTime), start, budgetMs) != GH_LSQ_DEAD;
				if (!f.hasSplit)
					f.splitName[0] = f.splitTime[0] = 0;
			}
		}
	}
	GhLsPipe_Close(p);
}
