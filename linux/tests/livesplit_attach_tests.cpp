// Linux LiveSplit detector and pipe transport tests (2026-11-30).
// The very headers server.so compiles (gh_livesplit_probe_linux.h, gh_livesplit_attach.h, gh_livesplit_pipe.h,
// gh_livesplit_detect.h) against a /proc of their own and a stand-in LiveSplit pipe. Run: linux/tests/run_tests.sh
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "gh_livesplit_probe_linux.h"
#include "gh_livesplit_pipe.h"

static int g_failed = 0;
static int g_checks = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::string g_root;	// scratch root: proc/, ls/, ls-nosplit/, tmp/

static void WriteFile(const std::string& path, const std::string& data) {
	FILE* f = fopen(path.c_str(), "wb");
	if (!f) { perror(path.c_str()); exit(2); }
	fwrite(data.data(), 1, data.size(), f);
	fclose(f);
}

static void MkDirs(const std::string& path) {
	std::string cur;
	for (size_t i = 0; i <= path.size(); ++i) {
		if (i == path.size() || path[i] == '/') {
			if (!cur.empty()) mkdir(cur.c_str(), 0755);
		}
		if (i < path.size()) cur += path[i];
	}
}

// A /proc/<pid> with this command line (args joined by NUL).
static void FakeProcess(unsigned pid, const std::string& cmdline) {
	const std::string dir = g_root + "/proc/" + std::to_string(pid);
	MkDirs(dir);
	WriteFile(dir + "/cmdline", cmdline);
}

static void RemoveProcess(unsigned pid) {
	const std::string dir = g_root + "/proc/" + std::to_string(pid);
	unlink((dir + "/cmdline").c_str());
	rmdir(dir.c_str());
}

static std::string Args(std::initializer_list<const char*> args) {
	std::string s;
	for (const char* a : args) { s += a; s += '\0'; }
	return s;
}

static GhLiveSplitAttach g_block;

static void Claim(unsigned lsPid, unsigned gamePid, unsigned long long heartbeat, const std::string& lsDir,
		unsigned flags = GH_LS_ATTACH_F_SOURCESPLIT) {
	memset(&g_block, 0, sizeof(g_block));
	g_block.version = GH_LS_ATTACH_VERSION;
	g_block.lsPid = lsPid;
	g_block.gamePid = gamePid;
	g_block.heartbeatMs = heartbeat;
	g_block.flags = flags;
	strcpy(g_block.component, "LiveSplit.SourceSplit.Linux");
	strncpy(g_block.lsDir, lsDir.c_str(), sizeof(g_block.lsDir) - 1);
}

static int Look(GhLsdProbe& p, unsigned long long now, bool gated = true) {
	const int looked = GhLsdProbe_RunLinux(p, &g_block, 1000, now);
	return gated ? GhLsdProbe_Gate(looked, p.sourceSplitDll) : looked;
}

static void TestAttachHeader() {
	char dir[256];
	CHECK(GhLsAttach_IsLiveSplitCmdline(Args({ "/opt/ls/LiveSplit" }).c_str(), 19, dir, sizeof(dir)));
	CHECK(!strcmp(dir, "/opt/ls"));
	const std::string dotnet = Args({ "/usr/bin/dotnet", "/opt/ls/LiveSplit.Linux.UI.dll", "-s", "x.lss" });
	CHECK(GhLsAttach_IsLiveSplitCmdline(dotnet.c_str(), (int)dotnet.size(), dir, sizeof(dir)));
	CHECK(!strcmp(dir, "/opt/ls"));
	const std::string rel = Args({ "./LiveSplit" });
	CHECK(GhLsAttach_IsLiveSplitCmdline(rel.c_str(), (int)rel.size(), dir, sizeof(dir)));
	CHECK(dir[0] == 0);
	const std::string wine = Args({ "C:\\LiveSplit\\LiveSplit.exe" });
	CHECK(!GhLsAttach_IsLiveSplitCmdline(wine.c_str(), (int)wine.size()));
	const std::string other = Args({ "/usr/bin/LiveSplitter" });
	CHECK(!GhLsAttach_IsLiveSplitCmdline(other.c_str(), (int)other.size()));
	CHECK(GhLsAttach_SameDir("/opt/ls/", "/opt/ls"));
	CHECK(!GhLsAttach_SameDir("/opt/ls2", "/opt/ls"));

	GhLiveSplitAttach a;
	memset(&a, 0, sizeof(a));
	a.version = GH_LS_ATTACH_VERSION; a.lsPid = 5; a.gamePid = 7; a.heartbeatMs = 10000;
	CHECK(GhLsAttach_Fresh(a, 7, 12000));
	CHECK(GhLsAttach_Fresh(a, 7, 13000));
	CHECK(!GhLsAttach_Fresh(a, 7, 13001));	// older than 3 s
	CHECK(GhLsAttach_Fresh(a, 7, 6000));	// writer's clock ahead by 4 s
	CHECK(!GhLsAttach_Fresh(a, 7, 4000));	// ahead by 6 s
	CHECK(!GhLsAttach_Fresh(a, 8, 12000));	// another game
	a.heartbeatMs = 0;
	CHECK(!GhLsAttach_Fresh(a, 7, 1));		// let go

	volatile GhLiveSplitAttach writing;
	memset((void*)&writing, 0, sizeof(writing));
	writing.version = GH_LS_ATTACH_VERSION;
	writing.seq = 3;	// odd: being written
	GhLiveSplitAttach copy;
	CHECK(!GhLsAttach_Read(&writing, copy));
	writing.seq = 4;
	CHECK(GhLsAttach_Read(&writing, copy));
	writing.version = 2;
	CHECK(!GhLsAttach_Read(&writing, copy));	// another layout
}

static void TestProbe() {
	const std::string ls = g_root + "/ls", bare = g_root + "/ls-nosplit";
	MkDirs(ls + "/Components");
	MkDirs(bare + "/Components");
	WriteFile(ls + "/Components/LiveSplit.SourceSplit.Linux.dll", "MZ");
	MkDirs(g_root + "/proc");

	GhLsdProbe p;
	memset(&p, 0, sizeof(p));
	strcpy(p.procRoot, (g_root + "/proc").c_str());
	const unsigned long long now = 1700000000000ULL;
	FakeProcess(1000, Args({ "/games/hl2_linux", "-game", "ghostingmod" }));	// the game itself

	memset(&g_block, 0, sizeof(g_block));
	g_block.version = GH_LS_ATTACH_VERSION;
	CHECK(Look(p, now) == GH_LSD_NONE);

	FakeProcess(2000, Args({ (ls + "/LiveSplit").c_str() }));
	CHECK(Look(p, now) == GH_LSD_RUNNING);
	CHECK(p.sourceSplitDll);

	Claim(2000, 1000, now - 500, ls);
	CHECK(Look(p, now) == GH_LSD_ATTACHED);
	CHECK(p.attachedPid == 2000);
	CHECK(strstr(p.ssPath, "LiveSplit.SourceSplit.Linux.dll") != NULL);

	Claim(2000, 1000, now - 3500, ls);	// LiveSplit let go 3.5 s ago
	CHECK(Look(p, now) == GH_LSD_RUNNING);

	Claim(2000, 1001, now, ls);			// attached to another game
	CHECK(Look(p, now) == GH_LSD_RUNNING);

	Claim(2000, 1000, now, ls, 0);		// not the SourceSplit component
	CHECK(Look(p, now) == GH_LSD_RUNNING);

	Claim(2000, 1000, now, g_root + "/elsewhere");	// the folder the command line names is not the claim's
	CHECK(Look(p, now) == GH_LSD_RUNNING);

	// Attached, but no SourceSplit beside LiveSplit: the gate says RUNNING with "not installed".
	RemoveProcess(2000);
	FakeProcess(2001, Args({ (bare + "/LiveSplit").c_str() }));
	Claim(2001, 1000, now, bare);
	CHECK(Look(p, now, false) == GH_LSD_ATTACHED);
	CHECK(Look(p, now) == GH_LSD_RUNNING);
	CHECK(!p.sourceSplitDll);

	// A claim from a pid that is not LiveSplit (pid reused).
	RemoveProcess(2001);
	FakeProcess(2002, Args({ "/usr/bin/bash" }));
	Claim(2002, 1000, now, ls);
	CHECK(Look(p, now) == GH_LSD_NONE);
	RemoveProcess(2002);

	// dotnet-hosted LiveSplit, and one started by a relative path (folder from the claim only).
	FakeProcess(2003, Args({ "/usr/bin/dotnet", (ls + "/LiveSplit.Linux.UI.dll").c_str() }));
	Claim(2003, 1000, now, ls);
	CHECK(Look(p, now) == GH_LSD_ATTACHED);
	RemoveProcess(2003);
	FakeProcess(2004, Args({ "./LiveSplit" }));
	Claim(2004, 1000, now, ls);
	CHECK(Look(p, now) == GH_LSD_ATTACHED);
	memset(&g_block, 0, sizeof(g_block));
	g_block.version = GH_LS_ATTACH_VERSION;
	CHECK(Look(p, now) == GH_LSD_RUNNING);
	CHECK(p.sourceSplitDll);	// folder unknown: "not attached", never "not installed"
	RemoveProcess(2004);

	// The writer's /proc entry exists but cannot be read (hidepid): UNCHECKED. Root reads it anyway.
	if (geteuid() != 0) {
		FakeProcess(2005, Args({ (ls + "/LiveSplit").c_str() }));
		chmod((g_root + "/proc/2005/cmdline").c_str(), 0);
		Claim(2005, 1000, now, ls);
		CHECK(Look(p, now) == GH_LSD_UNCHECKED);
		chmod((g_root + "/proc/2005/cmdline").c_str(), 0644);
		RemoveProcess(2005);
	}
}

// A stand-in LiveSplit pipe: answers "getcurrenttime" with a time, anything else with "?".
static void* PipeServer(void* arg) {
	const int listener = *(int*)arg;
	const int c = accept(listener, NULL, NULL);
	if (c < 0) return NULL;
	char buf[256];
	int have = 0;
	for (;;) {
		const ssize_t n = recv(c, buf + have, sizeof(buf) - 1 - have, 0);
		if (n <= 0) break;
		have += (int)n;
		buf[have] = 0;
		char* nl;
		while ((nl = strchr(buf, '\n')) != NULL) {
			*nl = 0;
			if (nl > buf && nl[-1] == '\r') nl[-1] = 0;
			if (!strcmp(buf, "reset")) {
				// One-way command (GhLsPipe_Send): no reply.
			} else {
				const char* reply = !strcmp(buf, "getcurrenttime") ? "1:23.45\n" : "?\n";
				send(c, reply, strlen(reply), MSG_NOSIGNAL);
			}
			const int rest = have - (int)(nl + 1 - buf);
			memmove(buf, nl + 1, rest);
			have = rest;
			buf[have] = 0;
		}
	}
	close(c);
	return NULL;
}

static void TestPipe() {
	const std::string tmp = g_root + "/tmp";
	MkDirs(tmp);
	setenv("TMPDIR", tmp.c_str(), 1);
	GhLsPipe pipe;
	GhLsPipe_Init(pipe);
	CHECK(!GhLsPipe_Open(pipe, "1", 100));	// no pipe, nothing on port 1

	const std::string path = tmp + "/CoreFxPipe_LiveSplit";
	const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strcpy(addr.sun_path, path.c_str());
	CHECK(bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == 0);
	CHECK(listen(listener, 4) == 0);
	pthread_t th;
	pthread_create(&th, NULL, PipeServer, (void*)&listener);

	bool denied = true;
	CHECK(GhLsPipe_Open(pipe, "1", 500, &denied));
	CHECK(!denied);
	char out[64];
	CHECK(GhLsPipe_Query(pipe, "getcurrenttime\r\n", out, sizeof(out), 500) == GH_LSQ_OK);
	CHECK(!strcmp(out, "1:23.45"));
	CHECK(GhLsPipe_Send(pipe, "reset\r\n", 500));
	CHECK(GhLsPipe_Query(pipe, "getdelta\r\n", out, sizeof(out), 500) == GH_LSQ_OK);
	CHECK(!strcmp(out, "?"));
	GhLsPipe_Close(pipe);
	pthread_join(th, NULL);
	close(listener);
	unlink(path.c_str());
}

static void TestTexts() {
	CHECK(strstr(GhLsd_ConsoleText(GH_LSD_NONE, false), "LiveSplitLinux") != NULL);
	CHECK(strstr(GhLsd_ConsoleText(GH_LSD_RUNNING, false), "LiveSplit.SourceSplit.Linux.dll") != NULL);
	CHECK(strstr(GhLsd_ConsoleText(GH_LSD_UNCHECKED, true), "hidepid") != NULL);
	CHECK(strstr(GhLsd_ConsoleText(GH_LSD_ATTACHED, true), "runs can start") != NULL);	// shared with Windows
	CHECK(strstr(GhLsd_PipeHintText(), "CoreFxPipe_LiveSplit") != NULL);
	CHECK(GhLsd_ScreenText(GH_LSD_ATTACHED, true) == NULL);
	const char* const uncheckedScreen = GhLsd_ScreenText(GH_LSD_UNCHECKED, false);
	CHECK(uncheckedScreen != NULL);
	CHECK(strlen(uncheckedScreen) <= 254);
	CHECK(strstr(uncheckedScreen, "same user") != NULL);
	CHECK(strstr(uncheckedScreen, "administrator") == NULL);
	CHECK(strlen(GhLsd_ScreenText(GH_LSD_NONE, false)) <= 254);
	CHECK(strlen(GhLsd_ScreenText(GH_LSD_RUNNING, false)) <= 254);
	CHECK(strlen(GhLsd_ScreenText(GH_LSD_RUNNING, true)) <= 254);
	CHECK(strlen(GhLsd_ScreenText(GH_LSD_UNKNOWN, false)) <= 254);
}

int main() {
	char templ[] = "/tmp/ghls-tests-XXXXXX";
	if (!mkdtemp(templ)) { perror("mkdtemp"); return 2; }
	g_root = templ;
	TestAttachHeader();
	TestProbe();
	TestPipe();
	TestTexts();
	std::string cleanup = "rm -rf '" + g_root + "'";
	if (system(cleanup.c_str()) != 0) fprintf(stderr, "cleanup of %s failed\n", g_root.c_str());
	printf("%d checks, %d failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
