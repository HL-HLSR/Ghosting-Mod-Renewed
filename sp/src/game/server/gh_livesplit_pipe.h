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
//
// Outside Windows the same calls go first to LiveSplit's own pipe as .NET serves
// it there - the Unix socket <TMPDIR>/CoreFxPipe_LiveSplit, opened by LiveSplit
// for Linux at start with no setup, like \\.\pipe\LiveSplit (2026-11-30) - and
// then to LiveSplit's TCP server (an older LiveSplit for Linux; LiveSplit under
// Wine with its server started), the "name" being the TCP port number as text.
// Only the transport below differs; the queries and the finish's reading are one
// code for both.
//=============================================================================
#include <string.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
typedef DWORD GhLsMs;	// milliseconds, byte counts
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
typedef unsigned int GhLsMs;
#endif

// A query's outcome. Only DEAD (no reply in time, or the pipe broke) can leave a
// reply owed, which on the same connection would answer the next command: the
// caller closes the connection then. EMPTY is a reply that was an empty line.
enum { GH_LSQ_OK = 0, GH_LSQ_EMPTY = 1, GH_LSQ_DEAD = 2 };

#ifdef _WIN32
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
inline GhLsMs GhLsPipe_NowMs() {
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
	const GhLsMs start = GhLsPipe_NowMs();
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
		const GhLsMs spent = GhLsPipe_NowMs() - start;
		if (error != ERROR_PIPE_BUSY || spent >= (DWORD)timeoutMs || !WaitNamedPipeA(name, (DWORD)timeoutMs - spent))
			return false;
	}
}

// One overlapped read or write, waited for up to timeoutMs. False on an error, on
// nothing moved, or at the timeout - the transfer is then cancelled and settled,
// so buf is free again.
inline bool GhLsPipe_Transfer(GhLsPipe& p, bool write, void* buf, GhLsMs size, GhLsMs& done, GhLsMs timeoutMs) {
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

inline void GhLsPipe_SleepMs(int ms) {
	SleepEx(ms, FALSE);
}

#else // !_WIN32: LiveSplit's TCP server on this machine

struct GhLsPipe {
	int h;	// -1: closed
};

inline void GhLsPipe_Init(GhLsPipe& p) {
	p.h = -1;
}

inline bool GhLsPipe_IsOpen(const GhLsPipe& p) {
	return p.h >= 0;
}

inline GhLsMs GhLsPipe_NowMs() {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (GhLsMs)((unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)ts.tv_nsec / 1000000ULL);
}

inline void GhLsPipe_Close(GhLsPipe& p) {
	if (p.h >= 0)
		close(p.h);
	GhLsPipe_Init(p);
}

inline void GhLsPipe_SleepMs(int ms) {
	usleep((useconds_t)ms * 1000);
}

// poll() for one socket, tried again after a signal, within timeoutMs: 1 ready, 0 not in time, -1 broken.
inline int GhLsPipe_Poll(int fd, short events, GhLsMs timeoutMs) {
	const GhLsMs start = GhLsPipe_NowMs();
	for (;;) {
		const GhLsMs spent = GhLsPipe_NowMs() - start;
		struct pollfd pfd;
		pfd.fd = fd;
		pfd.events = events;
		pfd.revents = 0;
		const int rc = poll(&pfd, 1, spent < timeoutMs ? (int)(timeoutMs - spent) : 0);
		if (rc < 0 && errno == EINTR)
			continue;
		if (rc <= 0)
			return rc;
		// With data still to read, a hang-up is read out first.
		if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) && !((events & POLLIN) && (pfd.revents & POLLIN)))
			return -1;
		return (pfd.revents & events) ? 1 : 0;
	}
}

// LiveSplit's pipe as a Unix socket at path: the connected socket, or -1 (denied: the socket refused us -
// EACCES, a LiveSplit run as another user). Retries transient EAGAIN/EINPROGRESS up to timeoutMs (WaitNamedPipe parity).
inline int GhLsPipe_OpenUnix(const char* path, int timeoutMs, bool* denied) {
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (!path || !path[0] || strlen(path) >= sizeof(addr.sun_path))
		return -1;
	strcpy(addr.sun_path, path);
	const GhLsMs start = GhLsPipe_NowMs();
	const GhLsMs limit = timeoutMs > 0 ? (GhLsMs)timeoutMs : 0;
	for (;;) {
		const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (fd < 0)
			return -1;
		int rc = connect(fd, (struct sockaddr*)&addr, sizeof(addr));
		int err = rc == 0 ? 0 : errno;
		if (rc < 0 && err == EINPROGRESS) {
			const GhLsMs spent = GhLsPipe_NowMs() - start;
			const GhLsMs left = spent < limit ? (limit - spent) : 0;
			if (GhLsPipe_Poll(fd, POLLOUT, left) == 1) {
				socklen_t elen = sizeof(err);
				if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &elen) == 0 && err == 0)
					rc = 0;
			}
		}
		if (rc == 0) {
#ifdef SO_PEERCRED
			struct ucred cred;
			socklen_t clen = sizeof(cred);
			if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) == 0 && cred.uid != geteuid()) {
				if (denied)
					*denied = true;
				close(fd);
				return -1;
			}
#endif
			if (denied)
				*denied = false;
			return fd;
		}
		close(fd);
		if (err == EACCES || err == EPERM) {
			if (denied)
				*denied = true;
			return -1;
		}
		if ((err == EAGAIN || err == EINTR) && (GhLsPipe_NowMs() - start) < limit) {
			GhLsPipe_SleepMs(5);
			continue;
		}
		return -1;
	}
}

// name: the TCP port of LiveSplit's server on 127.0.0.1, as text - tried after LiveSplit's own pipe
// (<TMPDIR>/CoreFxPipe_LiveSplit, then /tmp/CoreFxPipe_LiveSplit: .NET puts it in Path.GetTempPath()).
// False when neither answers; the TCP connection is not waited for longer than timeoutMs.
// denied: the pipe exists but refuses the game (GhLsd_PipeDeniedText).
inline bool GhLsPipe_Open(GhLsPipe& p, const char* name, int timeoutMs, bool* denied = NULL) {
	if (denied)
		*denied = false;
	GhLsPipe_Close(p);
	{
		char path[108] = "";
		const char* tmp = getenv("TMPDIR");
		if (tmp && tmp[0] == '/' && strlen(tmp) + sizeof("/CoreFxPipe_LiveSplit") < sizeof(path)) {
			strcpy(path, tmp);
			const size_t len = strlen(path);
			strcpy(path + len - (len > 1 && path[len - 1] == '/' ? 1 : 0), "/CoreFxPipe_LiveSplit");
			const int fd = GhLsPipe_OpenUnix(path, timeoutMs, denied);
			if (fd >= 0) {
				p.h = fd;
				return true;
			}
		}
		if (strcmp(path, "/tmp/CoreFxPipe_LiveSplit") != 0) {
			const int fd = GhLsPipe_OpenUnix("/tmp/CoreFxPipe_LiveSplit", timeoutMs, denied);
			if (fd >= 0) {
				p.h = fd;
				return true;
			}
		}
	}
	const int port = atoi(name);
	if (port <= 0 || port > 65535)
		return false;
	// Non-blocking from the start (a blocking connect has no timeout), and not handed on to a child process.
	const int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
	if (fd < 0)
		return false;
	struct sockaddr_in addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	addr.sin_port = htons((unsigned short)port);
	int error = 0;
	socklen_t size = sizeof(error);
	const bool connected = (connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == 0
			|| ((errno == EINPROGRESS || errno == EINTR) && GhLsPipe_Poll(fd, POLLOUT, (GhLsMs)timeoutMs) == 1))
		&& getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 && error == 0;
	if (!connected) {
		close(fd);
		return false;
	}
	const int one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));	// tiny commands, each wants its reply at once
	p.h = fd;	// stays non-blocking: every transfer is polled for
	return true;
}

// One read or write, waited for up to timeoutMs. False on an error, on nothing moved, or at the timeout.
inline bool GhLsPipe_Transfer(GhLsPipe& p, bool write, void* buf, GhLsMs size, GhLsMs& done, GhLsMs timeoutMs) {
	done = 0;
	const GhLsMs start = GhLsPipe_NowMs();
	for (;;) {
		const GhLsMs spent = GhLsPipe_NowMs() - start;	// a transfer tried again draws on the same timeout
		if (GhLsPipe_Poll(p.h, write ? POLLOUT : POLLIN, spent < timeoutMs ? timeoutMs - spent : 0) != 1)
			return false;
		// MSG_NOSIGNAL: a LiveSplit that went away is an error here, never a SIGPIPE for the game.
		const ssize_t n = write ? send(p.h, buf, size, MSG_NOSIGNAL) : recv(p.h, buf, size, 0);
		if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
			continue;
		if (n <= 0)
			return false;
		done = (GhLsMs)n;
		return true;
	}
}

#endif // _WIN32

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

// Does a change of LiveSplit's split index give a row in the run's split list? lastRun: our run number when the
// index last changed. Not a sample with no known index before it (lastIndex -9999: the worker's first, or the first
// after a misaligned round; a lost link keeps the index, so a split made while it was down is a row); not index 0 reached from -1
// (LiveSplit's timer started, no split done yet); and not the reset (-1) or the start (0) that a new attempt of ours
// brings: SourceSplit resets and starts LiveSplit's timer inside one poll, so the worker sees N -> 0 (or N -> -1)
// under our new run number, whichever came first. Index 0 or -1 reached inside one run (an undo back to the start,
// a reset typed mid-run) is a row. shortcut: lastRun moves only with the index, so a reset typed in a run during
// which the index had not changed yet (LiveSplit left at index 0 by the attempt before) gives no row either; a row
// with an index above 0 is never dropped. Tell the two apart by time since our run started if that row matters.
inline bool GhLsSplitRow(int lastIndex, int index, unsigned lastRun, unsigned run) {
	if (lastIndex == -9999 || index == lastIndex)
		return false;
	return !(index <= 0 && (run != lastRun || (index == 0 && lastIndex == -1)));
}

// One command (with its line end) and its reply line, both within timeoutMs.
inline int GhLsPipe_Query(GhLsPipe& p, const char* cmd, char* out, int outSize, int timeoutMs) {
	out[0] = 0;
	if (!GhLsPipe_IsOpen(p))
		return GH_LSQ_DEAD;
	const GhLsMs start = GhLsPipe_NowMs();
	const GhLsMs len = (GhLsMs)strlen(cmd);
	GhLsMs done = 0;
	if (!GhLsPipe_Transfer(p, true, (void*)cmd, len, done, timeoutMs) || done != len)
		return GH_LSQ_DEAD;
	char buf[128];
	int have = 0;
	while (!GhLsPipe_Line(buf, have, out, outSize)) {
		const GhLsMs spent = GhLsPipe_NowMs() - start;
		// A line longer than any LiveSplit reply: its rest would answer the next command.
		if (spent >= (GhLsMs)timeoutMs || have == (int)sizeof(buf)
			|| !GhLsPipe_Transfer(p, false, buf + have, sizeof(buf) - have, done, (GhLsMs)timeoutMs - spent))
			return GH_LSQ_DEAD;
		have += (int)done;
	}
	return out[0] ? GH_LSQ_OK : GH_LSQ_EMPTY;
}

// Commands LiveSplit gives no reply to (reset, starttimer), with their line ends: written whole within timeoutMs,
// so the replies to later queries stay in step.
inline bool GhLsPipe_Send(GhLsPipe& p, const char* cmd, int timeoutMs) {
	if (!GhLsPipe_IsOpen(p))
		return false;
	const GhLsMs len = (GhLsMs)strlen(cmd);
	GhLsMs done = 0;
	return GhLsPipe_Transfer(p, true, (void*)cmd, len, done, (GhLsMs)timeoutMs) && done == len;
}

// The finish's one reading of LiveSplit (GhLsMirror_QueryFinal), on a connection of its own. The game thread
// waits for it, so every step - the open, each query - draws on the one budgetMs.
// The time is LiveSplit's GAME time, whatever timing method its window shows (owner 2026-11-29): getcurrentgametime.
// Once its timer has ended that is the final game time (the last split's); getfinaltime is not asked - it answers
// in the current timing method, and the comparison's final time (the personal best's) while the timer has not
// ended (lab 2026-11-28). SourceSplit makes the last split a moment after the game's finish frame, so the phase is
// asked again for up to endedWaitMs. Not ended by then: `ended` says the time is no final time.
struct GhLsFinal {
	bool opened;		// the pipe was there
	bool ended;			// LiveSplit's timer had ended: time is its final game time
	bool hasSplit;		// ended: the last split was read whole
	char time[64];		// getcurrentgametime; "" = no reply
	int splitIndex;		// getsplitindex
	char splitName[64];	// getprevioussplitname
	char splitTime[32];	// ended: the last split's game time = time
};

// One query within what is left of the budget (at most 150 ms); DEAD once nothing is left.
inline int GhLsPipe_BudgetQuery(GhLsPipe& p, const char* cmd, char* out, int outSize, GhLsMs start, int budgetMs) {
	const int left = budgetMs - (int)(GhLsPipe_NowMs() - start);
	out[0] = 0;
	return left > 0 ? GhLsPipe_Query(p, cmd, out, outSize, left < 150 ? left : 150) : GH_LSQ_DEAD;
}

inline void GhLsPipe_ReadFinal(const char* name, int budgetMs, int endedWaitMs, GhLsFinal& f) {
	memset(&f, 0, sizeof(f));
	const GhLsMs start = GhLsPipe_NowMs();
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
		GhLsPipe_SleepMs(10);
	}
	// After a query that got no reply the connection owes one: nothing more is asked on it.
	if (rc != GH_LSQ_DEAD) {
		if (GhLsPipe_BudgetQuery(p, "getcurrentgametime\r\n", f.time, sizeof(f.time), start, budgetMs) == GH_LSQ_DEAD) {
			f.time[0] = 0;
		} else if (f.ended && GhLsPipe_BudgetQuery(p, "getsplitindex\r\n", reply, sizeof(reply), start, budgetMs) == GH_LSQ_OK) {
			const char* digits = reply[0] == '-' ? reply + 1 : reply;
			bool number = digits[0] != 0;
			for (const char* c = digits; *c; ++c)
				number = number && *c >= '0' && *c <= '9';
			if (number) {
				f.splitIndex = atoi(reply);
				f.hasSplit = GhLsPipe_BudgetQuery(p, "getprevioussplitname\r\n", f.splitName, sizeof(f.splitName), start, budgetMs) != GH_LSQ_DEAD;
				if (f.hasSplit) {
					size_t i = 0;
					for (; i + 1 < sizeof(f.splitTime) && f.time[i]; ++i)
						f.splitTime[i] = f.time[i];
					f.splitTime[i] = 0;
				} else {
					f.splitName[0] = 0;
				}
			}
		}
	}
	GhLsPipe_Close(p);
}
