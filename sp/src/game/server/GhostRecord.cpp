#include "cbase.h"
#include "GhostRecord.h"
#include "ghost_keys.h"	// GhostKeyBit_t, for BLOCK_DISPLAY_BINDS
#include "GhostEngine.h"
#include "CrashHandler.h"		// GhMemJournal_RunEnd
#include "igamesystem.h"	// CAutoGameSystem (alias hook lifetime)
#include "tier1/checksum_crc.h"
#include "tier1/checksum_sha1.h"
#include "icvar.h"
#include "tier1/convar.h"
#include "tier1/utlbuffer.h"
#include "tier1/tier1.h"
#include "tier1/interface.h"
#include "cdll_int.h"
#include "inputsystem/ButtonCode.h"
#include "inputsystem/iinputsystem.h"
#include "tier0/threadtools.h"
#include "tier0/icommandline.h"
#include "gh_fast_load_materials.h"		// gh_fast_load_materials: the guards of the one-byte engine patch
#include "gh_livesplit_detect.h"		// GhLsd_LogRunStart: the run says whether LiveSplit was attached
#include "sgt_host_bridge.h"
#include "truehl1/truehl1.h"			// -truehl1: TrueHL1_Active (mode flag integrity, folder warning)
#include "truehl1/truehl1_movement.h"	// -truehl1: TrueHL1_SetTamperHook (HL1 movevars integrity)
#include <stdlib.h>	// qsort
#include <time.h>	// time(), compared with save file write times

#pragma warning(push)
#pragma warning(disable: 4005) // macro redefinition (source SDK redefines windows macros)
#ifdef WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <link.h>
#include "gh_posix_module.h"
#endif
#pragma warning(pop)

#include "tier0/memdbgon.h"

// ------------------------------------------------------------------
// SHA-256 for the run's file hashes (maps, modules, demos, the .run itself).
// Windows CNG does the work where it exists - about 7x the portable code below
// (2 GB/s against 0.3 GB/s measured; it uses the CPU's SHA instructions) - and
// the portable code is the fallback. Same digests either way.
// ------------------------------------------------------------------
namespace {
#ifdef WIN32
typedef LONG (WINAPI *GhBcryptOpenFn)(void**, LPCWSTR, LPCWSTR, ULONG);
typedef LONG (WINAPI *GhBcryptCreateHashFn)(void*, void**, unsigned char*, ULONG, unsigned char*, ULONG, ULONG);
typedef LONG (WINAPI *GhBcryptHashDataFn)(void*, unsigned char*, ULONG, ULONG);
typedef LONG (WINAPI *GhBcryptFinishHashFn)(void*, unsigned char*, ULONG, ULONG);
typedef LONG (WINAPI *GhBcryptDestroyHashFn)(void*);
static GhBcryptCreateHashFn s_pfnBcryptCreateHash = NULL;
static GhBcryptHashDataFn s_pfnBcryptHashData = NULL;
static GhBcryptFinishHashFn s_pfnBcryptFinishHash = NULL;
static GhBcryptDestroyHashFn s_pfnBcryptDestroyHash = NULL;

// The SHA-256 provider, opened once by whichever hashing thread comes first.
// NULL = not tried yet, (void*)1 = CNG unavailable.
static void* volatile s_GhSha256Provider = NULL;
static void* GhSha256Provider() {
	void* alg = s_GhSha256Provider;
	if (alg) return alg == (void*)1 ? NULL : alg;
	void* mine = (void*)1;
	HMODULE bcrypt = LoadLibraryA("bcrypt.dll");
	GhBcryptOpenFn open = bcrypt ? (GhBcryptOpenFn)GetProcAddress(bcrypt, "BCryptOpenAlgorithmProvider") : NULL;
	s_pfnBcryptCreateHash = bcrypt ? (GhBcryptCreateHashFn)GetProcAddress(bcrypt, "BCryptCreateHash") : NULL;
	s_pfnBcryptHashData = bcrypt ? (GhBcryptHashDataFn)GetProcAddress(bcrypt, "BCryptHashData") : NULL;
	s_pfnBcryptFinishHash = bcrypt ? (GhBcryptFinishHashFn)GetProcAddress(bcrypt, "BCryptFinishHash") : NULL;
	s_pfnBcryptDestroyHash = bcrypt ? (GhBcryptDestroyHashFn)GetProcAddress(bcrypt, "BCryptDestroyHash") : NULL;
	void* opened = NULL;
	if (open && s_pfnBcryptCreateHash && s_pfnBcryptHashData && s_pfnBcryptFinishHash && s_pfnBcryptDestroyHash &&
		open(&opened, L"SHA256", NULL, 0) == 0 && opened)
		mine = opened;
	// Publish once; a thread that lost the race keeps the winner's (its own
	// extra provider handle stays open - one handle, once per process).
	void* prior = InterlockedCompareExchangePointer((PVOID volatile*)&s_GhSha256Provider, mine, NULL);
	alg = prior ? prior : mine;
	return alg == (void*)1 ? NULL : alg;
}
#endif

struct SHA256Ctx {
	uint32 state[8]; uint64 bitlen; unsigned char data[64]; uint32 datalen;
	void* cng;	// CNG hash handle while it is used; destroyed by Final or here
	SHA256Ctx() : cng(NULL) {}
	~SHA256Ctx() {
#ifdef WIN32
		if (cng) s_pfnBcryptDestroyHash(cng);	// a hash abandoned on a read error
#endif
	}
private:
	SHA256Ctx(const SHA256Ctx&);
	SHA256Ctx& operator=(const SHA256Ctx&);
};

static const uint32 kSha256K[64] = {
	0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
	0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
	0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
	0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
	0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
	0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
	0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
	0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };

#define SHR(x,n) ((x) >> (n))
#define ROTR(x,n) (((x) >> (n)) | ((x) << (32-(n))))
static void Sha256Transform(SHA256Ctx* c, const unsigned char* d) {
	uint32 a,b,e,f,g,h,i,j,t1,t2,m[64],cc;
	for (i=0,j=0;i<16;++i,j+=4) m[i]=((uint32)d[j]<<24)|((uint32)d[j+1]<<16)|((uint32)d[j+2]<<8)|(uint32)d[j+3];
	for (;i<64;++i) m[i]=(ROTR(m[i-2],17)^ROTR(m[i-2],19)^SHR(m[i-2],10))+m[i-7]+(ROTR(m[i-15],7)^ROTR(m[i-15],18)^SHR(m[i-15],3))+m[i-16];
	a=c->state[0];b=c->state[1];cc=c->state[2];e=c->state[3];f=c->state[4];g=c->state[5];h=c->state[6];{uint32 dd=c->state[7];
	for (i=0;i<64;++i){ t1=dd+(ROTR(f,6)^ROTR(f,11)^ROTR(f,25))+((f&g)^((~f)&h))+kSha256K[i]+m[i]; t2=(ROTR(a,2)^ROTR(a,13)^ROTR(a,22))+((a&b)^(a&cc)^(b&cc)); dd=h;h=g;g=f;f=e+t1;e=cc;cc=b;b=a;a=t1+t2; }
	c->state[0]+=a;c->state[1]+=b;c->state[2]+=cc;c->state[3]+=e;c->state[4]+=f;c->state[5]+=g;c->state[6]+=h;c->state[7]+=dd; }
}
static void Sha256Init(SHA256Ctx* c){
#ifdef WIN32
	if (void* alg = GhSha256Provider()) {
		void* h = NULL;
		if (s_pfnBcryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0) == 0 && h) { c->cng = h; return; }
	}
#endif
	c->datalen=0;c->bitlen=0; c->state[0]=0x6a09e667;c->state[1]=0xbb67ae85;c->state[2]=0x3c6ef372;c->state[3]=0xa54ff53a;c->state[4]=0x510e527f;c->state[5]=0x9b05688c;c->state[6]=0x1f83d9ab;c->state[7]=0x5be0cd19; }
static void Sha256Update(SHA256Ctx* c, const unsigned char* d, uint32 len){
#ifdef WIN32
	if (c->cng) { s_pfnBcryptHashData(c->cng, (unsigned char*)d, len, 0); return; }
#endif
	// Whole blocks straight from the input; only a partial block is copied.
	if (c->datalen) {
		uint32 n = 64 - c->datalen; if (n > len) n = len;
		memcpy(c->data + c->datalen, d, n); c->datalen += n; d += n; len -= n;
		if (c->datalen == 64) { Sha256Transform(c, c->data); c->bitlen += 512; c->datalen = 0; }
	}
	while (len >= 64) { Sha256Transform(c, d); c->bitlen += 512; d += 64; len -= 64; }
	if (len) { memcpy(c->data, d, len); c->datalen = len; }
}
static void Sha256Final(SHA256Ctx* c, unsigned char* hash){
#ifdef WIN32
	if (c->cng) { s_pfnBcryptFinishHash(c->cng, hash, 32, 0); s_pfnBcryptDestroyHash(c->cng); c->cng = NULL; return; }
#endif
	uint32 i=c->datalen; if(c->datalen<56){ c->data[i++]=0x80; while(i<56)c->data[i++]=0; } else { c->data[i++]=0x80; while(i<64)c->data[i++]=0; Sha256Transform(c,c->data); memset(c->data,0,56); } c->bitlen+=(uint64)c->datalen*8; c->data[63]=(unsigned char)c->bitlen; c->data[62]=(unsigned char)(c->bitlen>>8); c->data[61]=(unsigned char)(c->bitlen>>16); c->data[60]=(unsigned char)(c->bitlen>>24); c->data[59]=(unsigned char)(c->bitlen>>32); c->data[58]=(unsigned char)(c->bitlen>>40); c->data[57]=(unsigned char)(c->bitlen>>48); c->data[56]=(unsigned char)(c->bitlen>>56); Sha256Transform(c,c->data); for(i=0;i<8;++i){ hash[i*4]=(unsigned char)(c->state[i]>>24); hash[i*4+1]=(unsigned char)(c->state[i]>>16); hash[i*4+2]=(unsigned char)(c->state[i]>>8); hash[i*4+3]=(unsigned char)(c->state[i]); } }
#undef SHR
#undef ROTR
#undef ROTLEFT
} // namespace

// Hash an arbitrary file by absolute OS path (used for injected .dll modules and
// our own client/server dll, which live outside the mod's filesystem search
// paths). Writes 64 lowercase hex chars + null into out. Public because code
// outside the class hashes with it too: the fast-load engine.dll check
// (GhFlm_EngineSha256) and the demo evidence (gh_demo_evidence.h).
bool GhostRecord::HashFileSha256(const char* absPath, char out[SHA256_HEX_LEN]) {
	out[0] = 0;
	if (!absPath || !absPath[0]) return false;
#ifdef WIN32
	// FILE_SHARE_* so we can hash a .dll that's currently loaded (the loader
	// holds it open for read/execute).
	HANDLE hFile = CreateFileA(absPath, GENERIC_READ,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (hFile == INVALID_HANDLE_VALUE) return false;
	SHA256Ctx ctx;
	Sha256Init(&ctx);
	unsigned char buf[16384];
	DWORD n = 0;
	for (;;) {
		if (!ReadFile(hFile, buf, sizeof(buf), &n, NULL)) {
			CloseHandle(hFile);
			return false; // a read error is not a successful hash of a partial file
		}
		if (n == 0) break;
		Sha256Update(&ctx, buf, (uint32)n);
	}
	CloseHandle(hFile);
	unsigned char digest[32];
	Sha256Final(&ctx, digest);
	for (int i = 0; i < 32; i++)
		Q_snprintf(out + i * 2, 3, "%02x", digest[i]);
	out[64] = 0;
	return true;
#else
	int fd = open(absPath, O_RDONLY);
	if (fd < 0) return false;
	SHA256Ctx ctx;
	Sha256Init(&ctx);
	unsigned char buf[16384];
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n < 0) {
			close(fd);
			return false;
		}
		if (n == 0) break;
		Sha256Update(&ctx, buf, (uint32)n);
	}
	close(fd);
	unsigned char digest[32];
	Sha256Final(&ctx, digest);
	for (int i = 0; i < 32; i++)
		Q_snprintf(out + i * 2, 3, "%02x", digest[i]);
	out[64] = 0;
	return true;
#endif
}

// Hash a module already loaded in this process, by name (e.g. "client.dll" or "client.so").
bool GhostRecord::HashLoadedModule(const char* moduleName, char out[SHA256_HEX_LEN]) {
	out[0] = 0;
#ifdef WIN32
	HMODULE hMod = GetModuleHandleA(moduleName);
	if (!hMod) return false;
	char path[MAX_MODULE_PATH];
	DWORD len = GetModuleFileNameA(hMod, path, sizeof(path));
	if (len == 0 || len >= sizeof(path)) return false;
	return HashFileSha256(path, out);
#else
	if (!moduleName || !moduleName[0]) return false;
	char want[128];
	Q_strncpy(want, moduleName, sizeof(want));
	size_t wlen = strlen(want);
	if (wlen > 4 && !Q_stricmp(want + wlen - 4, ".dll")) {
		Q_strncpy(want + wlen - 4, ".so", sizeof(want) - (wlen - 4));
	}
	struct FindCtx { const char* name; char path[MAX_MODULE_PATH]; bool found; } ctx;
	ctx.name = want; ctx.path[0] = 0; ctx.found = false;
	struct Helper {
		static int Cb(struct dl_phdr_info* info, size_t, void* data) {
			FindCtx* c = static_cast<FindCtx*>(data);
			if (!info->dlpi_name || !info->dlpi_name[0]) return 0;
			const char* base = strrchr(info->dlpi_name, '/');
			base = base ? base + 1 : info->dlpi_name;
			if (!Q_stricmp(base, c->name)) {
				Q_strncpy(c->path, info->dlpi_name, sizeof(c->path));
				c->found = true;
				return 1;
			}
			return 0;
		}
	};
	dl_iterate_phdr(Helper::Cb, &ctx);
	if (!ctx.found) return false;
	return HashFileSha256(ctx.path, out);
#endif
}


bool GhostRecord::playerNameDirty = true;
bool GhostRecord::mapNameDirty = true;
bool GhostRecord::mapEnteredByLoad = false;
bool GhostRecord::firstMapRecord = false;
bool GhostRecord::firstTime = true;
bool GhostRecord::shouldRecord = false;
bool GhostRecord::demoRecording = false;
FileHandle_t GhostRecord::myFile = NULL;
float GhostRecord::startTime = 0.0f;
float GhostRecord::nextTime = 0.0f;
float GhostRecord::pauseAccumulator = 0.0f;
float GhostRecord::pendingStartAnchor = 0.0f;
bool  GhostRecord::hasPendingStartAnchor = false;
char GhostRecord::playerName[256];
char GhostRecord::fileName[256];
char GhostRecord::mapName[64];
GhostRunMetadata GhostRecord::runMetadata;
int GhostRecord::s_endKind = GH_VERIFY_END_FINISH;
float GhostRecord::s_finishLatchTicks = -1.0f;
int GhostRecord::s_finishLatchSegments = -1;

// ------------------------------------------------------------------
// Cheat hooks static data
// ------------------------------------------------------------------
#ifdef WIN32
typedef void (__fastcall *DispatchFn)(void* pCmd, void* edx, const CCommand& command);
static const int kCheatDispatchIndex = 12;
#else
typedef void (*DispatchFn)(void* pCmd, const CCommand& command);
static const int kCheatDispatchIndex = 13;
#endif

struct HookedCommandInfo {
	ConCommand* pCmd;
	void** pOrigVtable;
	void** pHookedVtable;
	DispatchFn pOriginal;
	// Removal found another hook layered over ours. Our copy is then kept
	// (never freed: that layer still calls through it) and only forwards to
	// pOriginal; a later install reuses it once it is the top layer again.
	bool bRemoved;
};
static CUtlVector<HookedCommandInfo> s_HookedCommands;
static bool s_CheatHooksInstalled = false;

void GhostRecord::onNameChange(IConVar *var, const char* pOldValue, float fOldValue) {
	const char* cur = ((ConVar*)var)->GetString();
	if (!cur) return;
	if (!pOldValue) return;
	if (Q_strcmp(cur, pOldValue) == 0) {
		return;
	}

	// Sanitize the ghost name: drop spaces (they break the space-delimited online
	// protocol and file names) and cap the length to the standard player-name limit
	// (MAX_PLAYER_NAME_LENGTH includes the null terminator, so 31 usable chars).
	char cleanName[MAX_PLAYER_NAME_LENGTH];
	int w = 0;
	bool truncated = false;
	for (int i = 0; cur[i] != '\0'; i++) {
		if (cur[i] == ' ')
			continue;
		if (w >= MAX_PLAYER_NAME_LENGTH - 1) { truncated = true; break; }
		cleanName[w++] = cur[i];
	}
	if (truncated) {
		// Never end on half a UTF-8 character (Cyrillic letters are 2 bytes):
		// find the lead byte of the last sequence and drop it if it is cut.
		int lead = w;
		while (lead > 0 && ((unsigned char)cleanName[lead - 1] & 0xC0) == 0x80)
			lead--;
		if (lead > 0) {
			const unsigned char c = (unsigned char)cleanName[lead - 1];
			const int need = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
			if ((lead - 1) + need > w)
				w = lead - 1;
		}
	}
	cleanName[w] = '\0';

	// Only write back when we actually changed something; otherwise the SetValue
	// below would re-enter this callback forever.
	if (Q_strcmp(cleanName, cur) != 0) {
		playerNameDirty = true;
		var->SetValue(cleanName);
		Q_strcpy(playerName, cleanName);
	}
}

static ConVar ghName("gh_name", "Ghost", FCVAR_ARCHIVE | FCVAR_REPLICATED, "Sets the name of your ghost.\nThis can also be used as the base name of your files!", GhostRecord::onNameChange);
// Takes effect at the next gh_record, but a change made mid-run is still part
// of that run's story (and FCVAR_DONTRECORD keeps it out of the demo itself).
static void GhOnRecordModeChanged(IConVar* var, const char* pOldValue, float flOldValue) {
	const char* cur = ((ConVar*)var)->GetString();
	if (pOldValue && !Q_strcmp(cur, pOldValue))
		return;
	char text[64];
	Q_snprintf(text, sizeof(text), "gh_record_mode %s", cur);
	GhostRecord::LogRunCommand(text, false);
}
static ConVar gh_record_mode("gh_record_mode", "1", FCVAR_ARCHIVE | FCVAR_REPLICATED | FCVAR_DONTRECORD, "0 = ghost .run only, 1 = record the ghost .run AND native demo segments (default).", true, 0, true, 1, GhOnRecordModeChanged);
static ConVar gh_run_name("gh_run_name", "", FCVAR_DONTRECORD, "Base name for the next recorded runs (gh_demo_start sets it for its session); empty = gh_name.");
#include "gh_demo_restart_policy.h"
static GhDemoRestartPolicy s_GhDemoRestart;
static bool s_GhDemoRestartRecordAtStart = false;
static float s_GhDemoRestartEndTicks = 0.0f;	// length of the attempt a restart ends, taken at its `load`
// A decided new attempt that did not happen is always said, so the runner is
// never left without a run and without a word (gh_demo_restart_policy.h).
static void GhDemoRestartReportDrop() {
	int why = 0;
	const int drop = s_GhDemoRestart.TakeDropNotice(&why);
	if (!drop) return;
	// The dropped attempt's "record at the next run start" goes with it: a LOAD_FAILED drop has
	// no LevelInit after it to clear it, and the next BeginRun must not record because of it.
	s_GhDemoRestartRecordAtStart = false;
	const char* reason = why == GH_RESTART_WHY_LEFT_LEVEL ? "the level was left first"
		: why == GH_RESTART_WHY_OTHER_LEVEL ? "another level or save loaded instead of the start save"
		: why == GH_RESTART_WHY_LOAD_FAILED ? "the engine did not load the start save"
		: why == GH_RESTART_WHY_TIMEOUT ? "it did not finish within 60 seconds" : "it was interrupted";
	if (drop == GH_RESTART_DROP_RUN_GOES_ON)
		Warning("[GH demos] New attempt cancelled (%s). The current run goes on recording.\n", reason);
	else
		Warning("[GH demos] New attempt cancelled (%s). The previous attempt was saved; NO run is recording now - start one with gh_demo_start.\n", reason);
}
// LevelShutdown (FinishPendingEnd): a restart whose held load is not issued yet
// is dropped, so no queued end or held load is carried into the menu; an issued
// or started load goes on (gh_demo_restart_policy.h).
static void GhDemoRestartLevelShutdown() {
	s_GhDemoRestart.LevelShutdown();
	GhDemoRestartReportDrop();
}
// A gh_demo_start session: set by _gh_demo_begin (sent only by gh_demo_start's
// client flow) when its run starts, cleared by gh_stop (gh_demo_start and
// gh_demo_stop both run it).
// Only such a session ever auto-restarts (gh_demo_restart_policy.h).
static bool s_GhDemoStartSession = false;
#include "gh_demo_evidence.h"
#include "gh_demo_playlist.h"

bool GhostRecord::s_bEndImmediately = false;
static bool s_bExtendedLengths = false;

// Public display index (block 0x28 and demos/<stem>.ghplaylist): only segments
// that closed and were hashed, so one broken segment cannot make the rest of
// the run unplayable; the run is then marked incomplete.
static bool GhBuildPublicPlaylist(CUtlBuffer& playlist) {
    const GhostRunMetadata& m = GhostRecord::runMetadata;
    int usable = 0;
    for (int i = 0; i < m.demoFiles.Count(); ++i)
        if (m.demoFiles[i].closed && Q_strlen(m.demoFiles[i].sha256) == 64) ++usable;
    if (!usable) return false;
    playlist.Put("GHPL", 4); playlist.PutUnsignedChar(1);
    playlist.PutUnsignedChar(m.demoIncomplete || usable != m.demoFiles.Count() ? 1 : 0);
    playlist.PutShort((short)usable);
    playlist.PutFloat(Max(0.0f, m.finalLocalSeconds));
    float lastStart = 0.0f;
    for (int i = 0; i < m.demoFiles.Count(); ++i) {
        const GhostDemoFile& e = m.demoFiles[i];
        if (!e.closed || Q_strlen(e.sha256) != 64) continue;
        const float start = Max(lastStart, Max(0.0f, e.start));
        lastStart = start;
        playlist.PutShort(Q_strlen(e.file)); playlist.Put(e.file, Q_strlen(e.file));
        playlist.PutUnsignedChar(Q_strlen(e.map)); playlist.Put(e.map, Q_strlen(e.map));
        playlist.PutFloat(start); playlist.PutFloat(Max(start, e.end)); playlist.PutInt64((int64)e.size);
        playlist.Put(e.sha256, 64);
    }
    return true;
}



const char* GhostRecord::getGhostName() {
	return ghName.GetString();
}

void GhostRecord::writeLine(const char* map, const char* name, float ti, float x, float y, float z, float yaw, float pitch, unsigned char weapon, short hp, short armor, short clip, short ammo, const char* heldModel, const Vector* heldPos, const QAngle* heldAng, bool paused, unsigned char eyeZ, unsigned int keys) {
	if (!myFile) return;
	// Assemble on the stack: one filesystem write per sample, with identical bytes.
	unsigned char sample[1024];
	int sampleBytes = 0;
	auto append = [&sample, &sampleBytes](const void* data, int size) {
		memcpy(sample + sampleBytes, data, size);
		sampleBytes += size;
	};
	unsigned char mapLength = strlen(map);
	unsigned char nameLength = strlen(name);
	append((void*)&mapLength, sizeof(mapLength));
	append((void*)map, mapLength);//map
	append((void*)&nameLength, sizeof(nameLength));
	append((void*)name, nameLength);
	append(&ti, sizeof(ti));//time
	append(&x, sizeof(x));//x
	append(&y, sizeof(y));//y
	append(&z, sizeof(z));//z
	append(&yaw, sizeof(yaw));//yaw
	append(&pitch, sizeof(pitch));//view pitch (v0x04)
	append(&weapon, sizeof(weapon));//weapon id (v0x04)
	append(&hp, sizeof(hp));//health (v0x05)
	append(&armor, sizeof(armor));//suit armor (v0x05)
	append(&clip, sizeof(clip));//weapon clip (v0x05)
	append(&ammo, sizeof(ammo));//reserve ammo (v0x05)
	// +use held prop (v0x06): model length byte (0 = none) + path + pos/ang.
	unsigned char heldLen = (heldModel && heldPos && heldAng) ? (unsigned char)Q_strlen(heldModel) : 0;
	append(&heldLen, sizeof(heldLen));
	if (heldLen > 0) {
		append((void*)heldModel, heldLen);
		float v;
		v = heldPos->x;  append(&v, sizeof(v));
		v = heldPos->y;  append(&v, sizeof(v));
		v = heldPos->z;  append(&v, sizeof(v));
		v = heldAng->x;  append(&v, sizeof(v));
		v = heldAng->y;  append(&v, sizeof(v));
		v = heldAng->z;  append(&v, sizeof(v));
	}
	append(&eyeZ, sizeof(eyeZ));//eye height / duck state (v0x07)
	unsigned char p = paused ? 1 : 0;
	append(&p, sizeof(p));//paused
	append(&keys, sizeof(keys));//keys held (v0x08 16-bit, v0x09 32-bit)
	filesystem->Write(sample, sampleBytes, myFile);
}

void GhostRecord::writeHeader() {
	if (!myFile) return;
	unsigned char first = 0xAF;//This is HL2. 0xAE = portal.
	filesystem->Write(&first, sizeof(first), myFile);
	// v0x04: each line additionally carries view pitch + weapon id;
	// v0x05: + hp/armor/clip/ammo shorts;
	// v0x06: + held prop block (len byte + model + pos/ang) - see runline.h;
	// The per-version layout is documented beside GHOST_RUN_VERSION in runline.h.
	// 0x09 unless the tail needs 0x0A's extended block lengths (patched in
	// endRun): older builds keep reading ordinary new runs.
	unsigned char version = GHOST_RUN_VERSION_COMPAT;
	s_bExtendedLengths = false;
	filesystem->Write(&version, sizeof(version), myFile); 
	unsigned char game = 0x00;//HL2
	filesystem->Write(&game, sizeof(game), myFile);
	unsigned char gr = GhostEngine::ghostRed;
	filesystem->Write(&gr, sizeof(gr), myFile);//ghost red
	unsigned char gg = GhostEngine::ghostGreen;
	filesystem->Write(&gg, sizeof(gg), myFile);//ghost green
	unsigned char gb = GhostEngine::ghostBlue;
	filesystem->Write(&gb, sizeof(gb), myFile);//ghost blue
	unsigned char tr = GhostEngine::trailRed;
	filesystem->Write(&tr, sizeof(tr), myFile);//trail red
	unsigned char tg = GhostEngine::trailGreen;
	filesystem->Write(&tg, sizeof(tg), myFile);//trail green
	unsigned char tb = GhostEngine::trailBlue;
	filesystem->Write(&tb, sizeof(tb), myFile);//trail blue
	unsigned char tl = GhostEngine::trailLength;
	filesystem->Write(&tl, sizeof(tl), myFile);//trail length
}

// Owner 2026-12-07: gh_stop resets the timer too, once the run's file is closed: the finalize still reads
// LiveSplit's time (QueryLiveSplitFinal), and the native demo, which can take a few frames to close, keeps the run's
// last time instead of gh_stop's 0 (the demo renderer reads the last recorded BlaTimer_Time, gh_demo_render.h).
static bool s_bResetLiveSplitAfterEnd = false;
static void GhResetLiveSplitWhenClosed() {
	if (s_bResetLiveSplitAfterEnd && !GhostRecord::myFile) {
		s_bResetLiveSplitAfterEnd = false;
		// The HUD goes to 0 now unless it mirrors a nonzero LiveSplit time (gameinterface.cpp): then it follows
		// LiveSplit's reset, and a 0 sent now would blink back to LiveSplit's time until then.
		float flLiveSplit;
		if (UTIL_GetLocalPlayer() && !(GhLsMirror_GetSeconds(flLiveSplit) && flLiveSplit > 0.05f))
			BlaTimer::timer()->DispatchTimeMessage(0.0f);
		GhLsMirror_ResetLiveSplitTimer();
	}
}

void GhostRecord::endRun(float finalTickCount) {
    // A finish stays a finish while its file closes. Whoever ends the run again meanwhile sets its own kind first
    // (a level or game shutdown: quiet; gh_stop, a new run's start: stopped), and the verification module packs
    // the run's zip only for GH_VERIFY_END_FINISH: a disconnect, a map or a quit right after the finish lost it.
    static bool s_finishEnding = false;
    if (s_GhEndPending) {
        // Called again while the native demo is still closing (the frame
        // retry, gh_stop, a new run's BeginRun): the first call's length is
        // the run's - a later caller's timer may already read 0.
        finalTickCount = s_GhEndPendingTicks;
        if (s_finishEnding) s_endKind = GH_VERIFY_END_FINISH;
    } else {
        if (s_finishLatchTicks >= 0.0f) {	// the clock stopped at the run's finish earlier: this end is that finish
            finalTickCount = s_finishLatchTicks;
            s_endKind = GH_VERIFY_END_FINISH;
            // Ended on the way to the arrival (gh_stop, a new run, a second level change) before the next map's demo
            // segment began: no segment is open to carry RUN_END, so the run closes at once, as a quit there closes it.
            // Not while the last map's segment is still open (the level change never came: the engine refused it).
            const int segments = DemoSegments();
            if (s_finishLatchSegments >= 0 && segments >= 0 && segments <= s_finishLatchSegments) {
                GhDemoDrainEvents();
                const int listed = runMetadata.demoFiles.Count();
                if (listed == 0 || runMetadata.demoFiles[listed - 1].closed) s_bEndImmediately = true;
            }
        }
        s_finishEnding = myFile && s_endKind == GH_VERIFY_END_FINISH;
        // First call: the verification module's last evidence, while the demo can still carry it.
        if (myFile && !s_bEndImmediately) GhVerify()->OnRunEnding();
    }
    shouldRecord = false;
    if (demoRecording && myFile) {
        IGhDemoRecorder* recorder = GhDemoClient();
        static double closeDeadline = 0;
        if (!closeDeadline && recorder) {
            if (s_bEndImmediately) {
                // The engine may already have closed the native segment. A
                // terminal record queued here cannot establish final coverage.
                GhDemoIssueUnlessAfterFinish("Native demo coverage is incomplete: shutdown preceded RUN_END delivery");
            } else {
            // Last records of the run, delivered into the open segment before
            // it is stopped (End below waits for them, bounded).
            // Not for a run whose clock stopped earlier (the latch): its TIMER finish record went out at the stop.
            if (s_finishLatchTicks < 0.0f && BlaTimer::timer()->IsCompletedOn(STRING(gpGlobals->mapname))) GhDemoRd_Timer(GhRd::TIMER_FINISH, finalTickCount * gpGlobals->interval_per_tick);
            GhRd::Writer w;
            w.F32(GhDemoClockRunTime()); w.F32(finalTickCount * gpGlobals->interval_per_tick);
            w.U16(recorder->SegmentCount());
            GhDemoRdSend(GhRd::RUN_END, w);
            }
        }
        if (recorder && !recorder->End(s_bEndImmediately)) {
            if (!closeDeadline) closeDeadline = Plat_FloatTime() + 5.0;
            // The client stops the segment on its own frame. Try again on the
            // next server frame (UpdateDemoRecording) - never from another
            // thread. Level or game shutdown has no next frame (FinishPendingEnd,
            // DLLShutdown), so it does not wait.
            if (!s_bEndImmediately && Plat_FloatTime() < closeDeadline) {
                s_GhEndPending = true;
                s_GhEndPendingTicks = finalTickCount;
                return;
            }
            if (s_bEndImmediately) GhDemoIssueUnlessAfterFinish("Native demo was still open when the level or game shut down");
            else GhDemoIssue("Could not close native demo before the finalization timeout");
            recorder->End(true);
        } else if (!recorder) GhDemoIssue("Matching demo client disappeared before finalization");
        closeDeadline = 0;
        GhDemoDrainEvents();
        if (recorder) {
            recorder->GetChain(runMetadata.demoRunId, &runMetadata.demoRecords, runMetadata.demoLastMac);
            runMetadata.hasDemoChain = true;
        }
        if (runMetadata.demoFiles.Count() == 0) GhDemoIssue("No native demo was recorded");
    }
	s_GhEndPending = false;
	shouldRecord = false;
	if (myFile) {
		CGhLoadScope endScope("server endRun (run file finalized)", 0.0f, __FILE__, __LINE__ );
		if (demoRecording && runMetadata.demoIssues.Count() > 0)
			Msg("Run saved with incomplete native demo evidence.\n");
		else
			Msg("Run Complete!\n");
		// The run is over (its time is final): the session's memory totals (CrashHandler.cpp).
		GhMemJournal_RunEnd();

		// The verification module finishes its evidence first (gh_verify_api.h),
		// then the load/reload hooks go (a demo restart may keep them).
		GhLsMirror_TakeFinal(NULL);	// an earlier run's reading is not this run's (the time file below)
		{ CGhLoadScope scope("  endRun: verify module", 0.0f, __FILE__, __LINE__ ); GhVerify()->OnRunFinalize(finalTickCount); }
		RemoveCheatHooks();

		// Wait (bounded) for the demo segment hashes and fold them in. An attempt
		// that ended moments after it started does not wait: it is never a
		// submission (BeginHashSession of the next attempt discards the leftovers).
		const bool bWaitForHashes = GhDemoClockRunTime() >= 10.0f;	// recorded play time, not the timer
		{ CGhLoadScope scope("  endRun: wait for demo hashes", 0.0f, __FILE__, __LINE__ ); finishModuleHashes(bWaitForHashes); }

		// A closed demo segment the worker did not reach in time is hashed
		// here; one that cannot be hashed is reported, never left silently
		// out of the playable index.
		if (demoRecording) {
			for (int i = 0; i < runMetadata.demoFiles.Count(); ++i) {
				GhostDemoFile& d = runMetadata.demoFiles[i];
				if (!d.closed || d.sha256[0])
					continue;
				char full[MAX_PATH];
				if (!filesystem->RelativePathToFullPath(d.file, GH_DEMO_PATH_ID, full, sizeof(full))
					|| !HashFileSha256(full, d.sha256))
					GhDemoIssue("A closed demo segment was not hashed before the report was written", d.map);
			}
		}

		// Our own clock's final time, for the public playlist (BLOCK_DEMO_PLAYLIST).
		// finalTickCount is BlaTimer ticks; local time = ticks * interval.
		runMetadata.finalLocalSeconds = finalTickCount * gpGlobals->interval_per_tick;

		if (firstTime) { writeHeader(); firstTime = false; }
		writeLine("DONE", "DONE", finalTickCount, 0, 0, 0, 0);
		// Append tail metadata after DONE
		{ CGhLoadScope scope("  endRun: write tail metadata", 0.0f, __FILE__, __LINE__ ); writeTailMetadata(); }
		if (s_bExtendedLengths) {
			const unsigned char version = GHOST_RUN_VERSION;
			filesystem->Seek(myFile, 1, FILESYSTEM_SEEK_HEAD);
			filesystem->Write(&version, sizeof(version), myFile);
			filesystem->Seek(myFile, 0, FILESYSTEM_SEEK_TAIL);
		}
		filesystem->Flush(myFile);
		filesystem->Close(myFile);

        if(demoRecording&&!GhDemoCopyFinalizedRun(fileName,runMetadata.demoRunName))
            Warning("Could not copy the finalized run beside its demos; the original remains at %s\n",fileName);

		// SHA-256 of the closed .run on the console, as in v4.3 (the RunComplete HUD is the module's).
		if (FileHandle_t readFile = filesystem->Open(fileName, "rb", "MOD"))
		{
			SHA256Ctx ctx;
			Sha256Init(&ctx);
			unsigned char buf[4096];
			int bytesRead;
			while ((bytesRead = filesystem->Read(buf, sizeof(buf), readFile)) > 0)
				Sha256Update(&ctx, buf, (uint32)bytesRead);
			filesystem->Close(readFile);
			unsigned char digest[32];
			Sha256Final(&ctx, digest);
			char szSHA256[SHA256_HEX_LEN];
			for (int i = 0; i < 32; i++)
				Q_snprintf(szSHA256 + i * 2, 3, "%02x", digest[i]);
			szSHA256[64] = 0;
			Msg("SHA-256: %s\n", szSHA256);
		}

		// The public playlist before the module hears of the closed run: it packs the playlist with the run.
		bool bPlaylistWritten = false;
		if (demoRecording) {
			CUtlBuffer playlist;
			if (GhBuildPublicPlaylist(playlist)) {
				GhDemoWritePlaylistFile(runMetadata.demoRunName, (const unsigned char*)playlist.Base(), playlist.TellPut());
				bPlaylistWritten = true;
				// LiveSplit's time for the main menu's "My demos": the module's reading at the finish, the one in
				// the run package. No new wait on LiveSplit here; without the module there is no file.
				float flLiveSplit = -1.0f;
				const int nLiveSplit = GhLsMirror_TakeFinal(&flLiveSplit);
				if (nLiveSplit)
					GhDemoWriteTimeFile(runMetadata.demoRunName, flLiveSplit, nLiveSplit == 2);
			}
		}

		// The verification module's report on the closed run file (gh_verify_api.h).
		GhVerify()->OnRunFileClosed(fileName, s_endKind);
		s_endKind = GH_VERIFY_END_FINISH;
		s_finishLatchTicks = -1.0f;

		// ScriptedSnark: doesn't matter anyway (also doesn't work)
#if 0
		char newName[MAX_PATH];
		//Due to the possibility of you getting the same time
		//as another run, I must make the files have the number retained
		//in the name, to provide uniqueness. You can remove it
		//any time you want (which I really recommend).
		V_StripExtension(fileName, newName, sizeof(newName));
		Q_strcat(newName, "-", MAX_PATH);
		char finalTime[32];
		GhostUtils::getFinalTime(NULL, fileName, true, true, finalTime);
		Q_strcat(newName, finalTime, MAX_PATH);
		Q_strcat(newName, ".run", MAX_PATH);
		if (filesystem->RenameFile(fileName, newName, "MOD")) {
			Msg("File %s renamed to %s!\n",fileName, newName);
		}
#endif
		Msg("Saved %s\n", fileName);
        if (demoRecording) {
            // `gh_playdemo <stem>` plays the run from this public index (written above).
            if (bPlaylistWritten) {
                Msg("Demos: %d segment(s) - play with: gh_playdemo %s\n", runMetadata.demoFiles.Count(), runMetadata.demoRunName);
            } else {
                Warning("Demos: no segment was closed and hashed - no playable index for %s\n", runMetadata.demoRunName);
            }
            IGhDemoRecorder* recorder = GhDemoClient();
            if (recorder) recorder->ReportFinished();
        }
        demoRecording = false;
        s_bEndImmediately = false;
		fileName[0] = 0;
		mapName[0] = 0;
		myFile = NULL;
		GhResetLiveSplitWhenClosed();	// gh_stop's, once the file is closed
	}
}

void GhostRecord::record(const CCommand &args) {
	CGhLoadScope recordScope("server record() (run start)", 0.0f, __FILE__, __LINE__ );
	// Consume the run-start anchor once (set by BeginRun for autostarts), before
	// any early return, so a refused record can never leave it for a later one.
	bool bUsePendingAnchor = hasPendingStartAnchor;
	float flPendingAnchor = pendingStartAnchor;
	hasPendingStartAnchor = false;
    if (shouldRecord || myFile) {
		Msg("Already recording!\n");
		// Refused, but typed (or bound) mid-run: the run says so.
		char text[MAX_CHEAT_CMD];
		Q_snprintf(text, sizeof(text), "%s (refused: a run is recording)", args.GetCommandString());
		LogRunCommand(text);
		return;
	}
	// Recording an observer makes no sense, and it would double-hook the `load`
	// command (the spectate blocker and the cheat hooks must never overlap).
	if (GhostEngine::IsSpectating()) {
		Msg("Can't record while spectating (gh_spectate_stop first).\n");
		return;
	}
	std::string test = std::string(ghName.GetString());
	while (test.find(' ') != std::string::npos) {
		Q_strncpy(playerName, test.replace(test.find(' '), 1, "").c_str(), sizeof(playerName));
		ghName.SetValue(playerName);
	}
	Q_strncpy(playerName, ghName.GetString(), sizeof(playerName));
	Q_strcpy(fileName, "runs/");
	if (args.ArgC() > 1 && (Q_strcmp(args.Arg(1), "") != 0)) {
		Q_strcat(fileName, args.Arg(1), sizeof(fileName));
		V_SetExtension(fileName, ".run", sizeof(fileName));
		if (filesystem->FileExists(fileName, "MOD")) {
			char baseName[MAX_PATH];
			V_StripExtension(fileName, baseName, sizeof(baseName));
			int suffix = 1;
			do {
				Q_snprintf(fileName, sizeof(fileName), "%s_%03d.run", baseName, suffix);
				suffix++;
			} while (filesystem->FileExists(fileName, "MOD"));
		}
	} else {
		// gh_run_name (set by gh_demo_start for its session) names the files
		// without touching the player's archived gh_name.
		const char* fileKey = gh_run_name.GetString()[0] ? gh_run_name.GetString() : playerName;
		char fileNameGenerated[MAX_PATH];
		GhostUtils::generateFileName(fileKey, fileNameGenerated);
		Q_strncpy(fileName, fileNameGenerated, sizeof(fileName));
	}
	// Native demo segments live in an exclusively reserved local-date folder,
	// reserved right before the session begins (below), so a run that fails
	// to start or a session that cannot begin leaves no empty folder. The ghost
	// .run is always written under runs/; demos are an addition, never a
	// replacement.
	demoRecording = false;
	char demoStem[65] = "";
	if (gh_record_mode.GetBool()) {
		if (!GhDemoClient())
			Warning("Demo recording needs the matching client.dll; recording the ghost .run only.\n");
		else
			demoRecording = true;
	}
	Msg("File name is %s\n", fileName);
	if (!(filesystem->FileExists(fileName, "MOD"))) {
		Msg("Recording to %s...\n", fileName);
		myFile = filesystem->Open(fileName, "w+b", "MOD");
		if (!myFile) {
			Warning("Could not open run file for recording: %s\n", fileName);
			demoRecording = false;
			return;
		}
		shouldRecord = true;
		s_GhDemoRestartRecordAtStart = false;
		ConVarRef configuredStartSave("gh_demo_save", true);
		s_GhDemoRestart.Start(STRING(gpGlobals->mapname),
			configuredStartSave.IsValid() ? configuredStartSave.GetString() : "", s_GhDemoStartSession);
		firstTime = true;
		// Anchor on the play-time clock (the timer's flPlayTime) so recorded
		// timestamps share the exact clock playback reads. See the recording
		// block in CServerGameDLL::GameFrame. On an autostart, use the run-start
		// anchor BeginRun captured (== playback's zero) instead of GetPlayTime()
		// now, which is ~1 tick later due to the gh_record command round-trip.
		startTime = bUsePendingAnchor ? flPendingAnchor : GhostEngine::GetPlayTime();
		nextTime = 0.0f;
		pauseAccumulator = 0.0f;
		mapNameDirty = true;
		firstMapRecord = true;	// the run's first record names its first map
		playerNameDirty = true;

		// Run start: a fresh manifest and hash session, the native demo heartbeat,
		// the bind snapshot (BLOCK_DISPLAY_BINDS), the load/reload hooks (demo
		// restart), then the verification module (gh_verify_api.h).
		runMetadata = GhostRunMetadata();
		s_GhDemoHeartbeat.NewRun();
		BeginHashSession();
		GhOptimizeBridge_PreEvidence(SGT_PHASE_RECORD_START);
		{ CGhLoadScope scope("  record: binds", 0.0f, __FILE__, __LINE__ ); collectBindsViaEngine(); }
		{ CGhLoadScope scope("  record: load/reload hooks", 0.0f, __FILE__, __LINE__ ); InstallCheatHooks(); }
		s_endKind = GH_VERIFY_END_FINISH;
		s_finishLatchTicks = -1.0f;
		{ CGhLoadScope scope("  record: verify module", 0.0f, __FILE__, __LINE__ ); GhVerify()->OnRunStart(); }
		// Whether LiveSplit was attached (BeginRun's gate), in this run's own log: here, after OnRunStart.
		GhLsd_LogRunStart();

		// Native demo session last: everything it embeds (DLL hashes, clock)
		// is known now. A session that cannot start leaves the ghost .run.
		if (demoRecording) {
			IGhDemoRecorder* recorder = GhDemoClient();
			Q_strncpy(runMetadata.demoFirstMap, STRING(gpGlobals->mapname), sizeof(runMetadata.demoFirstMap));
			if (!recorder) {
				Warning("Demo recording needs the matching client.dll; recording the ghost .run only.\n");
				demoRecording = false;
			} else if (!GhDemoMakeStem(demoStem, sizeof(demoStem))) {
				Warning("Could not choose a demo name; recording the ghost .run only.\n");
				demoRecording = false;
			} else {
				Q_strncpy(runMetadata.demoRunName, demoStem, sizeof(runMetadata.demoRunName));
				recorder->SetClock(&s_GhDemoClock);
				// One SetIdentity: the DLL hashes are the verification module's, "" without it.
				char clientSha[65] = "", serverSha[65] = "";
				if (!GhVerify()->DemoIdentity(clientSha, sizeof(clientSha), serverSha, sizeof(serverSha)))
					clientSha[0] = serverSha[0] = 0;
				clientSha[64] = serverSha[64] = 0;
				recorder->SetIdentity(DemoBuildId(), clientSha, serverSha);
				GhVerify()->OnDemoBegin(demoStem);
				if (!recorder->Begin(demoStem)) {
					// Demos I2: the provider (sourceghostingtool.dll) missing,
					// old or not attached, or a real busy recorder - said as
					// such on the console; the folder goes. The run stays a
					// plain ghost run: no demo block at all (Ruling 24).
					GhDemoBeginFailed(demoStem);
					runMetadata.demoRunName[0] = 0;
					demoRecording = false;
				} else {
					Msg("Recording demos to demos/%s/segment*.dem\n", demoStem);
					GhDemoNoteNativeCommands();
				}
			}
		}
	} else {
		Msg("File already exists!\n");
	}
}

// ------------------------------------------------------------------
// Tail metadata helpers (binary writers)
// ------------------------------------------------------------------
void GhostRecord::writeU8(unsigned char v) {
	filesystem->Write(&v, sizeof(v), myFile);
}
void GhostRecord::writeU16LE(unsigned short v) {
	unsigned char b[2] = { (unsigned char)(v & 0xFF), (unsigned char)((v >> 8) & 0xFF) };
	filesystem->Write(b, 2, myFile);
}
void GhostRecord::writeF32(float v) {
	filesystem->Write(&v, sizeof(v), myFile);
}
void GhostRecord::writeBlock(GhostTailBlockType type, const unsigned char* data, int dataLen) {
	writeU8((unsigned char)type);
	writeU16LE(dataLen < 65535 ? (unsigned short)dataLen : 65535);
	if (dataLen >= 65535) {
		s_bExtendedLengths = true;
		unsigned char size[4] = { (unsigned char)dataLen, (unsigned char)(dataLen >> 8),
			(unsigned char)(dataLen >> 16), (unsigned char)(dataLen >> 24) };
		filesystem->Write(size, sizeof(size), myFile);
	}
	if (dataLen > 0 && data)
		filesystem->Write((void*)data, dataLen, myFile);
}

// ------------------------------------------------------------------
// Collect binds via IVEngineClient::Key_BindingForKey
// Requires listen server (IVEngineClient same-process access).
// ------------------------------------------------------------------
// Every bound key as the engine holds it now.
// False when the engine client is not reachable (nothing was read).
static bool GhReadEngineBinds(CUtlVector<GhostBindEntry>& binds) {
	binds.RemoveAll();

#ifdef WIN32
	CreateInterfaceFn engineFactory = Sys_GetFactory("engine");
#else
	CreateInterfaceFn engineFactory = GhPosixGetLoadedFactory("engine.so");	// Sys_GetFactory finds no loaded module there
#endif
	if (!engineFactory) {
#if defined (_DEBUG)
		Msg("  Could not get engine factory (dedicated server?), skipping bind enumeration.\n");
#endif
		return false;
	}

	IVEngineClient *client = (IVEngineClient *)engineFactory(VENGINE_CLIENT_INTERFACE_VERSION, NULL);
	if (!client) {
#if defined (_DEBUG)
		Msg("  Could not get IVEngineClient, skipping bind enumeration.\n");
#endif
		return false;
	}

	IInputSystem *input = (IInputSystem *)engineFactory(INPUTSYSTEM_INTERFACE_VERSION, NULL);
	if (!input) {
		// Try inputsystem.dll directly
#ifdef WIN32
		CreateInterfaceFn inputFactory = Sys_GetFactory("inputsystem");
#else
		CreateInterfaceFn inputFactory = GhPosixGetLoadedFactory("inputsystem.so");
#endif
		if (inputFactory)
			input = (IInputSystem *)inputFactory(INPUTSYSTEM_INTERFACE_VERSION, NULL);
	}
	if (!input) {
#if defined (_DEBUG)
		Msg("  Could not get IInputSystem, skipping key name resolution.\n");
#endif
	}

	for (int code = 0; code < BUTTON_CODE_LAST; code++) {
		const char *binding = client->Key_BindingForKey((ButtonCode_t)code);
		if (!binding || !binding[0])
			continue;

		GhostBindEntry e;
		if (input) {
			const char *keyName = input->ButtonCodeToString((ButtonCode_t)code);
			if (keyName)
				Q_strncpy(e.key, keyName, sizeof(e.key));
			else
				Q_snprintf(e.key, sizeof(e.key), "key_%d", code);
		} else {
			Q_snprintf(e.key, sizeof(e.key), "key_%d", code);
		}
		Q_strncpy(e.command, binding, sizeof(e.command));
		binds.AddToTail(e);
	}
	return true;
}

void GhostRecord::collectBindsViaEngine() {
	GhReadEngineBinds(runMetadata.binds);
}

void GhostRecord::LogRunCommand(const char* text, bool suspicious) {
	// Mod commands that change the run's timing or recording (gh_* commands are
	// FCVAR_DONTRECORD, gh_cmdflags.h): the verification module's business.
	if (shouldRecord && text && text[0])
		GhVerify()->OnRunCommand(text, suspicious ? 1 : 0);
}

// -truehl1: the HL1 movement settings (movevars, player hulls) are plain memory, not cvars. The
// movement checks them every tick and puts back an edit (shared/truehl1/truehl1_movement.cpp); the
// finding goes on to the verification module (gh_verify_api.h).
static void GhTrueHL1TamperHook(const char* what, const char* detail) {
	GhVerify()->OnTamper(what, detail);
}

// -truehl1 game system: installs the hook above at server.dll load, and warns once, on the first
// map, when the ghosting2013_truehl1 folder (tools/truehl1/mod_folder) runs without -truehl1. The
// folder's name implies the HL1 movement, but only the launch parameter selects it.
class CGhTrueHL1System : public CAutoGameSystem {
public:
	CGhTrueHL1System() : CAutoGameSystem("GhTrueHL1System"), m_bChecked(false) {}
	virtual bool Init() { TrueHL1_SetTamperHook(GhTrueHL1TamperHook); return true; }
	virtual void Shutdown() { TrueHL1_SetTamperHook(NULL); }
	virtual void LevelInitPostEntity() {
		if (m_bChecked)
			return;
		m_bChecked = true;
		if (TrueHL1_Active())
			return;
		char gameDir[MAX_PATH];
		engine->GetGameDir(gameDir, sizeof(gameDir));
		V_StripTrailingSlash(gameDir);
		if (!Q_stricmp(V_UnqualifiedFileName(gameDir), "ghosting2013_truehl1"))
			Warning("WARNING: the game folder is ghosting2013_truehl1 (the HL1 movement entry), but the game was started "
				"without -truehl1, so this is the default movement. Add -truehl1 to this entry's launch parameters.\n");
	}
private:
	bool m_bChecked;
};
static CGhTrueHL1System s_GhTrueHL1System;

// ------------------------------------------------------------------
// The mod's own engine.dll patches for faster save loads (gh_fast_load, see
// gh_engine_patches.h). Each site is checked byte for byte before any write,
// so another engine build is never touched; 0 restores the original bytes.
// ------------------------------------------------------------------
#ifdef WIN32
struct GhEngineBytePatch {
	const char* what;
	unsigned int rva;
	int len;
	unsigned char original[8];
	unsigned char patched[8];
};
static const GhEngineBytePatch s_GhFastLoadPatches[] = {
	// LoadSaveGame calls an engine-VGUI virtual (vtable +0x64) before
	// SCR_BeginLoadingPlaque when the client is not fully signed on; skipping
	// it fixes save loads in this build (the community's runtime patch).
	{ "load progress dialog", 0x001AB257u, 3,
		{ 0xFF, 0x52, 0x64 }, { 0x90, 0x90, 0x90 } },	// call [edx+64h] -> nops
	// CBaseServer::Shutdown sleeps 100 ms after dropping its clients ("let
	// drop messages go out"). The single-player server and its client share
	// the process and talk over loopback: there is nothing to wait for, and
	// every save load paid the 100 ms - a quarter of a load on most maps
	// (sampled: the main thread sat in Sleep that long). Sys_Sleep(0) instead.
	{ "server shutdown sleep", 0x0015D48Fu, 7,
		{ 0x6A, 0x64, 0xE8, 0x7A, 0xFA, 0x09, 0x00 }, { 0x6A, 0x00, 0xE8, 0x7A, 0xFA, 0x09, 0x00 } },	// push 100 -> push 0
};

static bool GhEnginePatchSet(const GhEngineBytePatch& patch, bool enable) {
	HMODULE engineDll = GetModuleHandleA("engine.dll");
	if (!engineDll) return false;
	unsigned char* site = (unsigned char*)engineDll + patch.rva;
	const unsigned char* want = enable ? patch.patched : patch.original;
	const unsigned char* from = enable ? patch.original : patch.patched;
	MEMORY_BASIC_INFORMATION info;
	if (!VirtualQuery(site, &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
	if (!memcmp(site, want, patch.len)) return true;
	if (memcmp(site, from, patch.len)) return false;
	DWORD oldProtect, ignored;
	if (!VirtualProtect(site, patch.len, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
	memcpy(site, want, patch.len);
	FlushInstructionCache(GetCurrentProcess(), site, patch.len);
	VirtualProtect(site, patch.len, oldProtect, &ignored);
	return !memcmp(site, want, patch.len);
}
#endif

int GhEnginePatch_SetFastLoad(bool enable, const char** failed) {
#if defined(SGT_INTEGRATION_BUILD)
	(void)enable;
	if (failed) *failed = NULL;
	return 0;
#else
	if (failed) *failed = NULL;
#ifdef WIN32
	int ok = 0;
	for (int i = 0; i < ARRAYSIZE(s_GhFastLoadPatches); ++i) {
		if (GhEnginePatchSet(s_GhFastLoadPatches[i], enable)) ++ok;
		else if (failed && !*failed) *failed = s_GhFastLoadPatches[i].what;
	}
	return ok;
#else
	if (failed) *failed = "engine.dll";
	return 0;
#endif
#endif
}

// ------------------------------------------------------------------
// gh_fast_load_materials (gh_fast_load_materials.h): the owner's one-byte patch, a separate
// switch. Its entry is not in s_GhFastLoadPatches, so GhEnginePatch_SetFastLoad never touches
// it. Before GhEnginePatchSet's own 1-byte check it passes three guards, in this order: x86 PE
// header, SHA-256 of the module file, the 10 context bytes. It runs from the ConVar callback,
// from DLLInit and from DLLShutdown: main thread only; it may run
// inside a load (skill cfg exec drains the command buffer), never during the patched call: the
// byte is the immediate of a push executed later on the same thread.
// ------------------------------------------------------------------
#ifdef WIN32
// CModelLoader::PurgeUnusedModels' call UncacheUnusedMaterials(true) -> (false).
static const GhEngineBytePatch s_GhFastLoadMaterialsPatch =
	{ "materials: no state-snapshot rebuild in PurgeUnusedModels", 0x0011B3D3u, 1,
		{ 0x01 }, { 0x00 } };	// push 1 -> push 0
COMPILE_TIME_ASSERT(GhFlm::kSiteRva == 0x0011B3D3u && GhFlm::kOriginal == 0x01 && GhFlm::kPatched == 0x00);

static bool s_GhFlmOwned = false;		// the mod wrote the 00, and puts the 01 back
static bool s_GhFlmApplied = false;		// the 00 is in place (ours, or found so)
static int s_GhFlmHashState = 0;		// engine.dll's file: 0 not hashed yet, 1 hashed, -1 unreadable
static char s_GhFlmEngineSha[SHA256_HEX_LEN] = "";
static char s_GhFlmLastFailure[384] = "";	// why the last attempt did not end as asked (the skip warning's text)

struct GhFlmProbe {
	HMODULE engineDll;
	GhFlm::Check pe, hash, context;
	GhFlm::Bytes bytes;
	unsigned machine;
	size_t readable;						// bytes readable at the context RVA (0: not read)
	unsigned char now[GhFlm::kContextLen];	// what is there now
};

// How many bytes from p on can be read (committed, readable, not a guard page), at most max.
static size_t GhReadableBytes(const void* p, size_t max) {
	MEMORY_BASIC_INFORMATION info;
	if (!VirtualQuery(p, &info, sizeof(info)) || info.State != MEM_COMMIT) return 0;
	if (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return 0;
	if (!(info.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
			PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return 0;
	const size_t left = (size_t)((const unsigned char*)info.BaseAddress + info.RegionSize - (const unsigned char*)p);
	return left < max ? left : max;
}

// "6A 01 8B ..." (as many whole bytes as fit).
static void GhHexBytes(const unsigned char* bytes, size_t n, char* out, int size) {
	int w = 0;
	out[0] = 0;
	for (size_t i = 0; i < n && w + 4 <= size; ++i)
		w += Q_snprintf(out + w, size - w, i ? " %02X" : "%02X", bytes[i]);
}

// SHA-256 of the loaded engine.dll's file, hashed once per process (a mapped image cannot be
// rewritten in place). NULL when the file could not be read.
static const char* GhFlm_EngineSha256(HMODULE engineDll) {
	if (s_GhFlmHashState == 0) {
		char path[MAX_MODULE_PATH];
		const DWORD len = GetModuleFileNameA(engineDll, path, sizeof(path));
		s_GhFlmHashState = (len && len < sizeof(path) && GhostRecord::HashFileSha256(path, s_GhFlmEngineSha)) ? 1 : -1;
	}
	return s_GhFlmHashState == 1 ? s_GhFlmEngineSha : NULL;
}

// The guards in order. A failed PE check ends the probe there (nothing is hashed, and no byte
// at the RVA of an image of another kind is read); the hash and the context are both evaluated
// after it, and GhFlm::Decide reports the first failure.
static void GhFlm_Probe(GhFlmProbe& p) {
	memset(&p, 0, sizeof(p));	// CHECK_OK, BYTES_UNKNOWN
	p.engineDll = GetModuleHandleA("engine.dll");
	if (!p.engineDll) { p.pe = GhFlm::CHECK_NO_MODULE; return; }
	const unsigned char* base = (const unsigned char*)p.engineDll;
	p.pe = GhFlm::CheckPe(base, GhReadableBytes(base, 4096), &p.machine);
	if (p.pe != GhFlm::CHECK_OK) return;
	p.hash = GhFlm::CheckHash(GhFlm_EngineSha256(p.engineDll), GhFlm::kEngineSha256);
	const unsigned char* site = base + GhFlm::kContextRva;
	p.readable = GhReadableBytes(site, GhFlm::kContextLen);
	memcpy(p.now, site, p.readable);
	p.context = GhFlm::CheckContext(site, p.readable, &p.bytes);
}

static void GhFlm_Reason(const GhFlmProbe& p, GhFlm::Check why, char* out, int size) {
	char hex[3 * GhFlm::kContextLen + 1];
	switch (why) {
	case GhFlm::CHECK_PE_NOT_X86:
		Q_snprintf(out, size, "%s (PE machine 0x%04X)", GhFlm::Describe(why), p.machine);
		break;
	case GhFlm::CHECK_HASH_MISMATCH:
		Q_snprintf(out, size, "%s: sha256 %s, supported %s", GhFlm::Describe(why), s_GhFlmEngineSha, GhFlm::kEngineSha256);
		break;
	case GhFlm::CHECK_CONTEXT_SHORT:
		Q_snprintf(out, size, "only %u of the 10 bytes at engine.dll rva 0x%08X are readable",
			(unsigned)p.readable, GhFlm::kContextRva);
		break;
	case GhFlm::CHECK_CONTEXT_MISMATCH:
		GhHexBytes(p.now, p.readable, hex, sizeof(hex));
		Q_snprintf(out, size, "the 10 bytes at engine.dll rva 0x%08X are %s, not the expected call "
			"6A 01 8B 01 FF 90 08 01 00 00 (or 00 at +1 once patched)", GhFlm::kContextRva, hex);
		break;
	default:
		Q_strncpy(out, GhFlm::Describe(why), size);
		break;
	}
}
#endif

bool GhEnginePatch_SetFastLoadMaterials(bool enable, const char* trigger) {
#if defined(SGT_INTEGRATION_BUILD)
	(void)enable; (void)trigger;
	return GhOptimizeBridge_MaterialsApplied();
#else
#ifdef WIN32
	if (!GhFlm::NeedsChecks(enable, s_GhFlmOwned))
		return s_GhFlmApplied;	// off, nothing of ours in engine.dll: nothing is read or written
	GhFlmProbe p;
	GhFlm_Probe(p);
	const GhFlm::Decision d = GhFlm::Decide(enable, s_GhFlmOwned, p.pe, p.hash, p.context, p.bytes);
	switch (d.action) {
	case GhFlm::ACT_SKIP:
		GhFlm_Reason(p, d.why, s_GhFlmLastFailure, sizeof(s_GhFlmLastFailure));
		Warning("gh_fast_load_materials: skipped, engine.dll left unchanged: %s\n", s_GhFlmLastFailure);
		s_GhFlmOwned = d.ownedAfter;
		s_GhFlmApplied = d.appliedAfter;
		break;
	case GhFlm::ACT_WRITE_PATCHED:
	case GhFlm::ACT_WRITE_ORIGINAL: {
		const bool patch = d.action == GhFlm::ACT_WRITE_PATCHED;
		// VirtualProtect, write, FlushInstructionCache, protection back, re-compare.
		const bool wrote = GhEnginePatchSet(s_GhFastLoadMaterialsPatch, patch);
		GhFlmProbe after;
		GhFlm_Probe(after);		// the hash is cached: memory reads only
		const bool patchedNow = after.pe == GhFlm::CHECK_OK && after.context == GhFlm::CHECK_OK
			&& after.bytes == GhFlm::BYTES_PATCHED;
		const bool took = wrote && after.context == GhFlm::CHECK_OK
			&& after.bytes == (patch ? GhFlm::BYTES_PATCHED : GhFlm::BYTES_ORIGINAL);
		s_GhFlmApplied = patchedNow;
		s_GhFlmOwned = patchedNow;	// ours if our 00 is there (a failed restore is retried at shutdown)
		if (took) {
			s_GhFlmLastFailure[0] = 0;
			if (patch)
				Msg("gh_fast_load_materials: applied, engine.dll rva 0x%08X 01 -> 00 "
					"(PurgeUnusedModels calls UncacheUnusedMaterials(false): no shader state-snapshot rebuild)\n",
					GhFlm::kSiteRva);
			else
				Msg("gh_fast_load_materials: restored, engine.dll rva 0x%08X 00 -> 01 (%s)\n",
					GhFlm::kSiteRva, trigger ? trigger : "?");
		} else {
			Q_snprintf(s_GhFlmLastFailure, sizeof(s_GhFlmLastFailure),
				"the write at engine.dll rva 0x%08X did not take; it %s", GhFlm::kSiteRva,
				patchedNow ? "still holds 00" : "keeps 01");
			Warning("gh_fast_load_materials: skipped, %s\n", s_GhFlmLastFailure);
		}
		break;
	}
	case GhFlm::ACT_NOTHING:
	default:
		if (d.foreign && !(s_GhFlmApplied && !s_GhFlmOwned))
			Msg("gh_fast_load_materials: engine.dll rva 0x%08X already holds 00, not written by the mod; "
				"it is left as found and the mod never puts 01 back.\n", GhFlm::kSiteRva);
		s_GhFlmOwned = d.ownedAfter;
		s_GhFlmApplied = d.appliedAfter;
		if (d.appliedAfter || !enable)
			s_GhFlmLastFailure[0] = 0;
		break;
	}
	return s_GhFlmApplied;
#else
	if (enable)
		Warning("gh_fast_load_materials: skipped, engine.dll patches exist only on Windows\n");
	return false;
#endif
#endif
}

// ------------------------------------------------------------------
// Write the tail blocks after the DONE sentinel: the public playlist, the
// verification module's private blocks (gh_verify_api.h), the mod version and
// the display binds.
// ------------------------------------------------------------------
void GhostRecord::writeTailMetadata() {
	if (!myFile) return;

    if (demoRecording) {
        CUtlBuffer playlist;
        if (GhBuildPublicPlaylist(playlist))
            writeBlock(BLOCK_DEMO_PLAYLIST, (const unsigned char*)playlist.Base(), playlist.TellPut());
    }

	// The verification module's private evidence (gh_verify_api.h), where the
	// encrypted metadata block used to be; nothing without the module.
	GhVerify_AppendPrivateTail();

	// --- BLOCK_MOD_VERSION (outside encryption — non-sensitive) ---
	{
		Q_strncpy(runMetadata.modVersion, __DATE__, sizeof(runMetadata.modVersion));
		writeBlock(BLOCK_MOD_VERSION, (const unsigned char*)runMetadata.modVersion, Q_strlen(runMetadata.modVersion) + 1);
	}

	// --- BLOCK_DISPLAY_BINDS (outside encryption, on purpose) ---
	//
	// Which of this runner's keys produced the actions the frames record, so a
	// spectator sees the keyboard they actually played on. The full bind table
	// is already in the encrypted blob for the verifier; this is the same facts
	// narrowed to the handful that get drawn, in the clear, because every player
	// watching a ghost needs to read it and none of them should need the key to
	// the rest of the tail to do so.
	{
		static const struct { const char* cmd; unsigned int bit; } kWanted[] = {
			{ "slot1", GHOST_KEY_SLOT1 }, { "slot2", GHOST_KEY_SLOT2 },
			{ "slot3", GHOST_KEY_SLOT3 }, { "slot4", GHOST_KEY_SLOT4 },
			{ "slot5", GHOST_KEY_SLOT5 }, { "slot6", GHOST_KEY_SLOT6 },
			{ "slot7", GHOST_KEY_SLOT7 }, { "slot8", GHOST_KEY_SLOT8 },
			{ "+forward",   GHOST_KEY_FORWARD },
			{ "+back",      GHOST_KEY_BACK },
			{ "+moveleft",  GHOST_KEY_MOVELEFT },
			{ "+moveright", GHOST_KEY_MOVERIGHT },
			{ "+jump",      GHOST_KEY_JUMP },
			{ "+duck",      GHOST_KEY_DUCK },
			{ "+use",       GHOST_KEY_USE },
			{ "+attack",    GHOST_KEY_ATTACK },
			{ "+attack2",   GHOST_KEY_ATTACK2 },
			{ "+attack3",   GHOST_KEY_ATTACK3 },
			{ "+reload",    GHOST_KEY_RELOAD },
			{ "+speed",     GHOST_KEY_SPRINT },
			{ "+walk",      GHOST_KEY_WALK },
		};

		CUtlBuffer buf;
		int written = 0;
		// Placeholder for the count; the real one goes in once it is known.
		buf.PutUnsignedChar(0);
		for (int i = 0; i < runMetadata.binds.Count() && written < GH_DISPLAY_BIND_MAX; i++)
		{
			// unsigned int, not short: the slot keys live at 1<<15 through 1<<22
			// (ghost_keys.h), so a 16-bit local silently zeroes everything from
			// slot 2 up - and the "if (!bit) continue" below then drops those
			// binds from the block entirely. The field on disk is already 4 bytes.
			unsigned int bit = 0;
			for (int k = 0; k < ARRAYSIZE(kWanted); k++)
			{
				if (!Q_stricmp(runMetadata.binds[i].command, kWanted[k].cmd))
				{
					bit = kWanted[k].bit;
					break;
				}
			}
			if (!bit)
				continue;

			const int kLen = Min(Q_strlen(runMetadata.binds[i].key), GH_DISPLAY_BIND_KEYLEN - 1);
			buf.PutUnsignedChar((unsigned char)kLen);
			buf.Put(runMetadata.binds[i].key, kLen);
			buf.PutInt((int)bit);
			written++;
		}
		if (written > 0)
		{
			((unsigned char*)buf.Base())[0] = (unsigned char)written;
			writeBlock(BLOCK_DISPLAY_BINDS, (const unsigned char*)buf.Base(), buf.TellPut());
		}
	}

	// --- BLOCK_END terminator ---
	writeU8((unsigned char)BLOCK_END);
}

// ============================================================================
// Demo segment hashing. SHA-256 of every closed native demo segment (the
// public playlist lists only hashed segments). One sequential worker at low
// priority; finishModuleHashes folds the results into runMetadata.demoFiles.
// ============================================================================
static CInterlockedInt s_HashGeneration;				// results belong to one recording
static CThreadMutex s_ModuleHashMutex;
static CUtlVector<GhostPluginEntry> s_ModuleHashQueue;	// worker input (mutex)
static CUtlVector<GhostPluginEntry> s_DoneModuleHashes;	// worker output (mutex)
static CInterlockedInt s_nModuleHashJobs;				// outstanding workers (0 or 1)
static int s_ModuleHashNext = 0;
static ThreadHandle_t s_ModuleHashThread = NULL;

void GhostRecord::BeginHashSession() {
	AUTO_LOCK(s_ModuleHashMutex);
	++s_HashGeneration;
	s_ModuleHashQueue.RemoveAll();
	s_ModuleHashNext = 0;
	s_DoneModuleHashes.RemoveAll();
}

static unsigned GhModuleHashWorker(void* pParam) {
	for (;;) {
		GhostPluginEntry e;
		int generation = 0;
		{
			AUTO_LOCK(s_ModuleHashMutex);
			if (s_ModuleHashNext >= s_ModuleHashQueue.Count()) {
				s_ModuleHashQueue.RemoveAll();
				s_ModuleHashNext = 0;
				s_nModuleHashJobs = 0;
				break;
			}
			e = s_ModuleHashQueue[s_ModuleHashNext++];
			generation = s_HashGeneration;
		}
		GhostRecord::HashFileSha256(e.description, e.sha256);
		{
			AUTO_LOCK(s_ModuleHashMutex);
			if (generation == s_HashGeneration)
				s_DoneModuleHashes.AddToTail(e);
		}
	}
	return 0;
}

void GhostRecord::QueueDemoHash(const char* relativeFile) {
    if (!GhDemo::SafeFile(relativeFile)) { GhDemoIssue("Invalid demo hash filename"); return; }
    GhostPluginEntry entry = {};
    int index = -1;
    for (int i = 0; i < runMetadata.demoFiles.Count(); ++i)
        if (!Q_stricmp(runMetadata.demoFiles[i].file, relativeFile)) { index = i; break; }
    if (index < 0) { GhDemoIssue("Demo hash has no manifest entry"); return; }
    // Module job names are only 64 bytes; demo paths can be longer. Use a
    // generation-scoped manifest index instead of truncating their filename.
    Q_snprintf(entry.name, sizeof(entry.name), "__gh_demo_%d", index);
    if (!filesystem->RelativePathToFullPath(relativeFile, GH_DEMO_PATH_ID, entry.description, sizeof(entry.description))) {
        GhDemoIssue("Could not resolve closed demo for hashing");
        return;
    }
    bool startWorker = false;
    {
        AUTO_LOCK(s_ModuleHashMutex);
        // Ahead of the start-module / custom-file backlog (after any demo jobs
        // already waiting, to keep their order): a segment then waits for one
        // file at most, not for the whole module set.
        int at = s_ModuleHashNext;
        while (at < s_ModuleHashQueue.Count() && !Q_strncmp(s_ModuleHashQueue[at].name, "__gh_demo_", 10))
            ++at;
        s_ModuleHashQueue.InsertBefore(at, entry);
        if (s_nModuleHashJobs == 0) {
            s_nModuleHashJobs = 1;
            startWorker = true;
        }
    }
    if (!startWorker) return;
    if (s_ModuleHashThread) {
        ThreadJoin(s_ModuleHashThread);
        ReleaseThreadHandle(s_ModuleHashThread);
    }
    s_ModuleHashThread = CreateSimpleThread(GhModuleHashWorker, NULL);
#ifdef WIN32
    if (s_ModuleHashThread) ThreadSetPriority(s_ModuleHashThread, THREAD_PRIORITY_BELOW_NORMAL);
    else GhModuleHashWorker(NULL);
#else
    if (!s_ModuleHashThread) GhModuleHashWorker(NULL);
#endif
}

void GhostRecord::ShutdownHashWorkers() {
	// server.dll is going away: the client recorder must stop calling our clock.
	if (IGhDemoRecorder* recorder = GhDemoClient()) recorder->SetClock(NULL);
	++s_HashGeneration; // discard in-flight results
	{
		AUTO_LOCK(s_ModuleHashMutex);
		s_ModuleHashQueue.RemoveAll();
		s_ModuleHashNext = 0;
	}
	if (s_ModuleHashThread) {
		// All work must terminate before server.dll is unloaded.
		ThreadJoin(s_ModuleHashThread);
		ReleaseThreadHandle(s_ModuleHashThread);
		s_ModuleHashThread = NULL;
	}
}

void GhostRecord::finishModuleHashes(bool bWaitForAll) {
	if (bWaitForAll) {
		// One file per closed demo segment; generous ceiling for slow disks.
		float deadline = Plat_FloatTime() + 15.0f;
		while (s_nModuleHashJobs > 0 && Plat_FloatTime() < deadline)
			ThreadSleep(5);
	}
	AUTO_LOCK(s_ModuleHashMutex);
	for (int i = 0; i < s_DoneModuleHashes.Count(); i++) {
		bool bMatched = false;
        for (int j = 0; j < runMetadata.demoFiles.Count() && !bMatched; ++j) {
            char jobName[64];
            Q_snprintf(jobName, sizeof(jobName), "__gh_demo_%d", j);
            if (!Q_stricmp(jobName, s_DoneModuleHashes[i].name)) {
                Q_strncpy(runMetadata.demoFiles[j].sha256, s_DoneModuleHashes[i].sha256, sizeof(runMetadata.demoFiles[j].sha256));
                // The closed segment's hash for the verification module (GHRD chain).
                if (runMetadata.demoFiles[j].sha256[0])
                    GhVerify()->OnDemoSegmentHashed(j + 1, runMetadata.demoFiles[j].size, runMetadata.demoFiles[j].sha256);
                else
                    GhDemoIssue("A demo segment could not be hashed", runMetadata.demoFiles[j].map);
                bMatched = true;
            }
        }
	}
	s_DoneModuleHashes.RemoveAll();
}

// PreSaveGameLoaded: the engine starts loading `save` (quick, autosave, the
// newest save for `reload`, or what `load` named), inside that command's
// dispatch. For a demo restart in flight this is its held load starting.
void GhostRecord::DemoSaveLoadRequested(const char* save) {
    // This is an engine lifecycle argument, not text re-executed as a command.
    s_GhDemoRestart.SaveLoading(save ? V_UnqualifiedFileName(save) : NULL);
    GhDemoRestartReportDrop();
}

// CServerGameDLL::GameInit / GameShutdown. A load runs GameShutdown (the old
// game), GameInit, then its level; GameShutdown right after GameInit is a load
// the engine could not finish (gh_demo_restart_policy.h).
void GhostRecord::DemoRestartGameInit() {
    s_GhDemoRestart.GameInit();
}
void GhostRecord::DemoRestartGameShutdown() {
    s_GhDemoRestart.GameShutdown();
    GhDemoRestartReportDrop();
}

static void GhReleaseRestartGuard(); // with the cheat hooks below

// LevelInit (the menu's background map too, which only ever drops a restart).
// Never ends a run: a restart was decided at its `load` command and the run
// ended before the load (ServiceDemoRestart). Here the started held load meets
// its level (from the saved game, after its GameInit), wherever that is: the
// new attempt begins there. An issued load still to run waits on.
void GhostRecord::PrepareDemoMapLoad(const char* map, bool loadGame, bool background) {
    s_GhDemoRestart.MapLoad(map, loadGame && !background, Plat_FloatTime());
    GhDemoRestartReportDrop();
    if (background || s_GhDemoRestart.InFlight()) return;
    s_GhDemoRestartRecordAtStart = false;
    // No run open (the same in gh_record_mode 0 and 1): forget its policy.
    if (!GhDemoRestart_FollowsRun(myFile != NULL, demoRecording)) s_GhDemoRestart.Clear();
    GhReleaseRestartGuard();
}

// CheatCommandDispatchHook, `load <save>` during the run, before the engine
// runs it: true when it begins a new attempt of a gh_demo_start session (the
// configured start save, by its exact name). The hook then holds the load.
// This is the last moment the run's native segment is open (the engine's load
// stops the client inside its dispatch), so the run ends on the next server
// frame with its RUN_END delivered into that segment, and the load runs once
// the file is closed. `load` is FCVAR_DONTRECORD (gh_cmdflags.h): the engine
// records a command into an open demo after its dispatch unless it carries that
// flag (Cbuf_ExecuteCommand), and this held one returns with the segment open.
static bool GhDemoRestartHoldsLoad(const char* save) {
    const char* name = save ? V_UnqualifiedFileName(save) : NULL;
    if (!s_GhDemoRestart.LoadCommand(name, Plat_FloatTime(), engine->GetPlayerNetInfo(1) != NULL))
        return false;
    s_GhDemoRestartRecordAtStart = true;
    // The attempt's length when its start save was requested (read only).
    s_GhDemoRestartEndTicks = BlaTimer::timer()->IsRunning() ? BlaTimer::timer()->GetCurrentTime()
        : Max(0.0f, GhostEngine::GetPlayTime() - GhostRecord::startTime) / gpGlobals->interval_per_tick;
    GhostRecord::LogRunCommand("new attempt: gh_demo_start session loads its start save", false);
    Msg("[GH demos] New attempt: the run ends first, then %s loads.\n", name);
    return true;
}

// Every server frame (UpdateDemoRecording): the decided run end, driven here
// until endRun has closed the file (a few frames while the native demo delivers
// its last records and stops), then in that same call the held load; after it,
// the new attempt at sign-on. The held load is issued only once the run's last
// segment is stopped, so it cannot be recorded into it either. Server frames
// still run on the old level after the held load's dispatch (the engine shuts
// the level down after the host frame): they never end the restart.
void GhostRecord::ServiceDemoRestart() {
    s_GhDemoRestart.Frame(Plat_FloatTime(), GhostEngine::IsClientInGame(), engine->GetPlayerNetInfo(1) != NULL);
    GhDemoRestartReportDrop();
    const bool firstEnd = s_GhDemoRestart.TakeQueuedEnd();
    if (myFile && (firstEnd || s_GhDemoRestart.EndingRun())) {
        if (firstEnd) s_endKind = GH_VERIFY_END_QUIET;
        endRun(s_GhDemoRestartEndTicks); // the first call, then endRun's own retry while the demo closes
    }
    char save[65];
    if (!myFile && s_GhDemoRestart.TakeQueuedLoad(save, sizeof(save), Plat_FloatTime())) {
        Msg("[GH demos] Previous attempt finalized; loading %s for the new attempt.\n", save);
        char command[96];
        Q_snprintf(command, sizeof(command), "load %s\n", save); // a plain identifier (gh_demo_restart_policy.h)
        engine->ServerCommand(command);
        return;
    }
    GhReleaseRestartGuard();
    const char* map = STRING(gpGlobals->mapname);
    if (!s_GhDemoRestart.PendingFor(map) || myFile || !UTIL_GetLocalPlayer()
        || !GhostEngine::IsClientInGame()) return;
    s_GhDemoRestart.Consume();
    // A run that began on d1_trainstation_01 never restarts here (the policy
    // leaves it to logic_start_train -> ArmRun).
    // A refused start (no LiveSplit attached) records nothing either.
    if (GhostEngine::BeginRun() && !myFile) {
        pendingStartAnchor = GhostEngine::GetPlayTime(); hasPendingStartAnchor = true;
        CCommand args; args.Tokenize("gh_record"); record(args);
    }
    GhReleaseRestartGuard(); // the new run's InstallCheatHooks took load/reload back, or no run started
}

bool GhostRecord::DemoRestartNeedsRecording() { return s_GhDemoRestartRecordAtStart; }
bool GhostRecord::DemoStartSession() { return s_GhDemoStartSession; }

void GhostRecord::OnMapChanged(const char* newMap) {
	if (shouldRecord && newMap && newMap[0])
		GhDemoRd_Timer(mapEnteredByLoad && !firstMapRecord ? GhRd::TIMER_LOAD : GhRd::TIMER_MAP);
	mapEnteredByLoad = firstMapRecord = false;
}

// ------------------------------------------------------------------
// Cheat command dispatch hook
// ------------------------------------------------------------------
#ifdef WIN32
static void __fastcall CheatCommandDispatchHook(void* thisPtr, void* edx, const CCommand& command)
#else
static void CheatCommandDispatchHook(void* thisPtr, const CCommand& command)
#endif
{
	for (int i = 0; i < s_HookedCommands.Count(); i++) {
		if (s_HookedCommands[i].pCmd == (ConCommand*)thisPtr) {
			bool bHoldLoad = false;	// a demo restart runs this `load` itself, after the run ended
			// While a demo restart is in flight no other load or reload reaches the
			// engine, with or without a run (and past endRun: RemoveCheatHooks keeps
			// these two hooked). FCVAR_DONTRECORD keeps the swallowed text out of an
			// open demo segment (gh_cmdflags.h).
			const bool bLoadCmd = !Q_stricmp(command.Arg(0), "load");
			{
				if (bLoadCmd || !Q_stricmp(command.Arg(0), "reload")) {
					const bool bSwallow = s_GhDemoRestart.HoldsCommand(bLoadCmd,
						bLoadCmd && command.ArgC() >= 2 ? V_UnqualifiedFileName(command.Arg(1)) : NULL, Plat_FloatTime());
					GhDemoRestartReportDrop();
					if (bSwallow) {
						Msg("[GH demos] A new attempt is starting: \"%s\" ignored.\n", command.GetCommandString());
						return;
					}
				}
			}
			if (GhostRecord::shouldRecord && !s_HookedCommands[i].bRemoved) {
				GhVerify()->OnCommand(command.GetCommandString());
				// The only load that can begin a new attempt (gh_demo_restart_policy.h).
				if (bLoadCmd && command.ArgC() >= 2)
					bHoldLoad = GhDemoRestartHoldsLoad(command.Arg(1));
			}
			if (!bHoldLoad) {
#ifdef WIN32
				s_HookedCommands[i].pOriginal(thisPtr, edx, command);
#else
				s_HookedCommands[i].pOriginal(thisPtr, command);
#endif
				// A held load that passed and came back without PreSaveGameLoaded
				// was refused by the engine in that dispatch (it said why).
				if (bLoadCmd) {
					s_GhDemoRestart.LoadDispatched();
					GhDemoRestartReportDrop();
				}
			}
			return;
		}
	}
}

// ------------------------------------------------------------------
// Install vtable hooks for hardcoded list of cheat commands
// ------------------------------------------------------------------
// load/reload: the demo restart's hold and the verification module's view of
// them (gh_verify_api.h). (The spectate blocker also hooks load/reload; the two
// are never installed at the same time.) save: the module's save/load tick log
// only (the run package's .env); the hook passes it straight through.
static const char* s_TrackedCommands[] = { "load", "reload", "save" };

// Point one command's Dispatch (vtable slot 12) at pfnHook, recorded in `list`.
// Never twice: a second copy's "original" would be the hook itself. An entry an
// earlier removal had to leave behind (bRemoved) is taken back while our copy
// is the top layer again. Buried under another hook it stays a pass-through
// and the command goes unwatched this run - said in the run, because a second
// layer of ours could not tell its calls from the first one's (same thisPtr)
// and would recurse.
static void GhHookDispatch(CUtlVector<HookedCommandInfo>& list, ConCommand* pCmd, void* pfnHook, const char* pszKind)
{
	if (!pCmd)
		return;
	void*** ppVtable = (void***)pCmd;
	for (int i = 0; i < list.Count(); i++) {
		if (list[i].pCmd != pCmd)
			continue;
		if (list[i].bRemoved) {
			if (*ppVtable == list[i].pHookedVtable) {
				list[i].bRemoved = false;
			} else {
				char what[MAX_TAMPER_WHAT];
				Q_snprintf(what, sizeof(what), "%s HOOK BYPASS: %s", pszKind, pCmd->GetName());
				GhVerify()->OnTamper(what, "another hook sits over this command's logger since an earlier run; it is not logged in this run");
			}
		}
		return;
	}

	void** pOrigVtable = *ppVtable;
#ifdef WIN32
	size_t vtableSize = (kCheatDispatchIndex + 1) * sizeof(void*);
	void** pHookedVtable = (void**)malloc(vtableSize);
	if (!pHookedVtable) {
#if defined (_DEBUG)
		Msg("  %s hook: malloc failed for \"%s\".\n", pszKind, pCmd->GetName());
#endif
		return;
	}
	memcpy(pHookedVtable, pOrigVtable, vtableSize);
#else
	size_t vtableSize = (kCheatDispatchIndex + 3) * sizeof(void*);
	void** raw = (void**)malloc(vtableSize);
	if (!raw) {
#if defined (_DEBUG)
		Msg("  %s hook: malloc failed for \"%s\".\n", pszKind, pCmd->GetName());
#endif
		return;
	}
	memcpy(raw, pOrigVtable - 2, vtableSize);
	void** pHookedVtable = raw + 2;
#endif
	DispatchFn pOriginal = (DispatchFn)pOrigVtable[kCheatDispatchIndex];
	pHookedVtable[kCheatDispatchIndex] = pfnHook;

	HookedCommandInfo info;
	info.pCmd = pCmd;
	info.pOrigVtable = pOrigVtable;
	info.pHookedVtable = pHookedVtable;
	info.pOriginal = pOriginal;
	info.bRemoved = false;
	list.AddToTail(info);

	*ppVtable = pHookedVtable;
#if defined (_DEBUG)
	Msg("  %s hook installed for \"%s\".\n", pszKind, pCmd->GetName());
#endif // _DEBUG
}

// Undo GhHookDispatch. Restore and free only while our copy is still the top
// layer. Otherwise something hooked over us: writing our saved original back
// would drop that layer (or reinstall a vtable it has since freed), and
// freeing ours would pull memory out from under its chain. Ours then stays
// allocated as a pass-through (bRemoved).
// `keep` leaves an entry hooked and active (not bRemoved); the next install
// finds it in place and keeps it.
static void GhUnhookDispatch(CUtlVector<HookedCommandInfo>& list, bool (*keep)(const HookedCommandInfo&) = NULL)
{
	for (int i = list.Count() - 1; i >= 0; i--) {
		HookedCommandInfo& h = list[i];
		if (h.bRemoved || (keep && keep(h)))
			continue;
		void*** ppVtable = (void***)h.pCmd;
		if (*ppVtable == h.pHookedVtable) {
			*ppVtable = h.pOrigVtable;
#ifdef WIN32
			free(h.pHookedVtable);
#else
			free(h.pHookedVtable - 2);
#endif
			list.Remove(i);
		} else {
			Warning("Ghost recorder: \"%s\" was hooked over - leaving the hook chain alone.\n", h.pCmd->GetName());
			h.bRemoved = true;
		}
	}
}

static void HookCheatCommand(ConCommand* pCmd)
{
	GhHookDispatch(s_HookedCommands, pCmd, (void*)CheatCommandDispatchHook, "CHEAT");
}

static ConCommand rec( "gh_record", GhostRecord::record, "Records a run.", 0);

void GhostRecord::InstallCheatHooks()
{
	if (s_CheatHooksInstalled)
		return;

	// load/reload/save only (s_TrackedCommands); every other command is the
	// verification module's own business.
	for (int i = 0; i < ARRAYSIZE(s_TrackedCommands); i++) {
		ConCommand* pCmd = g_pCVar->FindCommand(s_TrackedCommands[i]);
		if (pCmd)
			HookCheatCommand(pCmd);
	}

	s_CheatHooksInstalled = true;
}

// ------------------------------------------------------------------
// Remove cheat command hooks and free memory
// ------------------------------------------------------------------
// The demo restart's guard: from its decision until the new attempt records (or
// it is dropped), `load` and `reload` stay hooked past endRun, so the dispatch
// hook keeps swallowing them (gh_demo_restart_policy.h, HoldsCommand). Never
// for an immediate end (DLLShutdown, or a level shutdown, which has already
// dropped the restart): no hook of ours may outlive server.dll.
static bool GhKeepForRestart(const HookedCommandInfo& h)
{
	return !GhostRecord::s_bEndImmediately && s_GhDemoRestart.GuardNeeded() && h.pCmd
		&& (!Q_stricmp(h.pCmd->GetName(), "load") || !Q_stricmp(h.pCmd->GetName(), "reload"));
}

void GhostRecord::RemoveCheatHooks()
{
	if (!s_CheatHooksInstalled)
		return;

	GhUnhookDispatch(s_HookedCommands, GhKeepForRestart);
	s_CheatHooksInstalled = false;
#if defined (_DEBUG)
	Msg("  Cheat hooks removed.\n");
#endif // _DEBUG
}

// Once the guard is no longer needed and no run has the cheat hooks installed,
// take the kept `load`/`reload` hooks off as RemoveCheatHooks would have. Only
// from a server frame or LevelInit, never from inside a hooked dispatch.
static void GhReleaseRestartGuard()
{
	if (s_CheatHooksInstalled || s_GhDemoRestart.GuardNeeded())
		return;
	GhUnhookDispatch(s_HookedCommands);
}

// Chapter runs (gh_chapter_run.h): `changelevel` and `changelevel2` are hooked while one is on, and only then.
// The level change that ends the level finishes the run there, and waits until the run file is closed. A list
// of its own: the run's load / reload / save hooks above come and go with the recording, and the verification
// module reads only those.
bool GhChapterRun_ChangeLevel(const CCommand& command);	// gameinterface.cpp
static CUtlVector<HookedCommandInfo> s_ChapterHooks;
#ifdef WIN32
static void __fastcall ChapterDispatchHook(void* thisPtr, void* edx, const CCommand& command)
#else
static void ChapterDispatchHook(void* thisPtr, const CCommand& command)
#endif
{
	for (int i = 0; i < s_ChapterHooks.Count(); i++) {
		if (s_ChapterHooks[i].pCmd != (ConCommand*)thisPtr)
			continue;
		if (!s_ChapterHooks[i].bRemoved && GhChapterRun_ChangeLevel(command))
			return;	// held back: it is issued again once the run file is closed
#ifdef WIN32
		s_ChapterHooks[i].pOriginal(thisPtr, edx, command);
#else
		s_ChapterHooks[i].pOriginal(thisPtr, command);
#endif
		return;
	}
}

// Only from a server frame, the run's start or DLL shutdown, never from inside the hook itself.
void GhostRecord::ChapterHooks(bool on)
{
	if (!on) {
		GhUnhookDispatch(s_ChapterHooks);
		return;
	}
	static const char* const kCommands[] = { "changelevel", "changelevel2" };
	for (int i = 0; i < ARRAYSIZE(kCommands); i++)
		GhHookDispatch(s_ChapterHooks, g_pCVar->FindCommand(kCommands[i]), (void*)ChapterDispatchHook, "CHAPTER");
}

int GhostRecord::DemoSegments()
{
	IGhDemoRecorder* recorder = demoRecording && myFile ? GhDemoClient() : NULL;
	return recorder ? recorder->SegmentCount() : -1;
}

void GhostRecord::PumpDemo()
{
	IGhDemoRecorder* recorder = demoRecording && myFile ? GhDemoClient() : NULL;
	if (recorder) recorder->Update();
}

// An endRun still waiting for its native demo to close, tried again now (as every server frame tries it).
// True when no run file is open any more.
bool GhostRecord::RetryPendingEnd()
{
	if (s_GhEndPending && myFile)
		endRun(s_GhEndPendingTicks);
	return myFile == NULL;
}

// DLLShutdown, after its endRun: a quit while a restart was in flight (its
// held load issued, no run open) must not leave the kept `load`/`reload` hooks
// pointing into server.dll once it is unloaded.
void GhostRecord::ReleaseCommandHooksAtShutdown()
{
	s_GhDemoRestart.Clear();
	RemoveCheatHooks();
	GhUnhookDispatch(s_HookedCommands);
	GhUnhookDispatch(s_ChapterHooks);
}

bool GhostRecord::CommandHookState(int index, char* name, int nameSize, bool* replaced)
{
	if (index < 0 || index >= s_HookedCommands.Count())
		return false;
	const HookedCommandInfo& h = s_HookedCommands[index];
	if (name && nameSize > 0)
		Q_strncpy(name, h.pCmd->GetName(), nameSize);
	if (replaced)
		*replaced = !h.bRemoved && *(void***)h.pCmd != h.pHookedVtable;
	return true;
}

const char* GhostRecord::DemoBuildId()
{
	static const char s_buildId[] = "Ghosting 2013 " __DATE__ " " __TIME__;
	return s_buildId;
}

// Our dispatch hooks on load/reload/the cheat commands are in place: a run's,
// or the ones a demo restart keeps past endRun. gh_spectate's own load/kill
// hooks must never be laid over them (GhostEngine.cpp, GhostSpec_RecorderBusy).
bool GhostRecord::CommandHooksHeld()
{
	if (s_CheatHooksInstalled)
		return true;
	for (int i = 0; i < s_HookedCommands.Count(); i++)
		if (!s_HookedCommands[i].bRemoved)
			return true;
	return false;
}

// ------------------------------------------------------------------
// Permanent cheat enforcement: sv_airaccelerate stays at its safe default
// with cheats off, and host_timescale is restored to 1 when cheats turn off.
// Every change is also handed to the verification module (gh_verify_api.h).
// ------------------------------------------------------------------
static bool s_EnforcementInstalled = false;

// Do not carry the citadel's saved timescale into normal play. SetValue
// uses the normal change callbacks, without briefly enabling cheats.
static void RestoreHostTimescaleWhenCheatsOff()
{
	static ConVarRef svCheats("sv_cheats");
	static ConVarRef hostTimescale("host_timescale");
	if (svCheats.IsValid() && !svCheats.GetBool() &&
		hostTimescale.IsValid() && hostTimescale.GetFloat() != 1.0f) {
		// The verification module looks before the legitimate reset (gh_verify_api.h).
		GhVerify()->OnBeforeTimescaleReset();
		hostTimescale.SetValue(1.0f);
	}
}

static void CheatEnforcementCallback(IConVar* var, const char* pOldValue, float flOldValue)
{
	ConVar* cvar = (ConVar*)var;
	const char* name = cvar->GetName();
	if (!name) return;

	// Every legit change path (console, config, plugin SetValue) passes this
	// permanent callback: the verification module sees each one (gh_verify_api.h).
	GhVerify()->OnCvarChanged(name, cvar->GetString(), pOldValue, flOldValue);

	// Revert immediately on a map/console sv_cheats 0 transition.
	if (Q_stricmp(name, "sv_cheats") == 0)
		RestoreHostTimescaleWhenCheatsOff();

	// Movement enforcement: revert sv_airaccelerate to 30 unless sv_cheats 1.
	// sv_allow_wait_command is left at its default 1 - it's still tracked and
	// shadowed, so any change is DETECTED in the metadata, just not reverted.
	if (Q_stricmp(name, "sv_airaccelerate") != 0)
		return;

	static ConVarRef svCheats("sv_cheats");
	if (svCheats.IsValid() && svCheats.GetBool())
		return;	// cheats on -> changes allowed

	if (Q_strcmp(cvar->GetString(), "30") != 0)
		cvar->SetValue("30");	// re-enters, but now value == 30 -> no-op
}

void GhostRecord::InstallCheatEnforcement()
{
	if (!g_pCVar)
		return;

	// GameFrame calls this even outside recording. Also cover saves/map loads
	// that arrive with cheats already off, without a sv_cheats change event.
	if (s_EnforcementInstalled) {
		RestoreHostTimescaleWhenCheatsOff();
		return;
	}
	g_pCVar->InstallGlobalChangeCallback(CheatEnforcementCallback);

	// Assert sv_airaccelerate's safe default now (unless cheats are already on),
	// and restore sv_allow_wait_command to its normal default of 1.
	ConVarRef svCheats("sv_cheats");
	if (!svCheats.IsValid() || !svCheats.GetBool()) {
		ConVarRef air("sv_airaccelerate");
		if (air.IsValid() && Q_strcmp(air.GetString(), "30")) air.SetValue("30");
	}
	ConVarRef wait("sv_allow_wait_command");
	if (wait.IsValid() && Q_strcmp(wait.GetString(), "1")) wait.SetValue("1");
	s_EnforcementInstalled = true;
	RestoreHostTimescaleWhenCheatsOff();
}

void GhChapterRun_Stopped();	// gameinterface.cpp
void GhostRecord::stop(const CCommand &args) {
	s_GhDemoRestart.Clear();
	s_GhDemoRestartRecordAtStart = false;
	s_GhDemoStartSession = false;
	if (myFile) {
		// A run ended by hand, not by its finish: the run says so (before
		// endRun, while the demo still records).
		LogRunCommand(args.GetCommandString(), false);
		s_endKind = GH_VERIFY_END_STOP;
		// Run length in ticks: the official timer while it runs, else the run
		// clock. (gpGlobals->tickcount is the map's tick, not the run's.)
		const float ticks = BlaTimer::timer()->IsRunning()
			? BlaTimer::timer()->GetCurrentTime()
			: Max(0.0f, GhostEngine::GetPlayTime() - startTime) / gpGlobals->interval_per_tick;
		endRun(ticks);
	}
    // endRun owns cleanup, including asynchronous native stop completion.
	GhChapterRun_Stopped();	// a chapter run ends with it, not finished (gh_chapter_run.h)

	BlaTimer::timer()->Stop();	// also drops an armed start
	s_bResetLiveSplitAfterEnd = true;	// the HUD's 0 and LiveSplit's reset, once the run's file is closed
	GhResetLiveSplitWhenClosed();
}

static ConCommand stop( "gh_stop", GhostRecord::stop, "Stops recording a run.", 0);

static void GhDemoBeginCommand(const CCommand&) {
    if (!GhostRecord::myFile && UTIL_GetLocalPlayer()) {
        // Its runs may restart on `load <gh_demo_save>`. Set before BeginRun (record() takes it
        // into the run's restart policy) and kept only when the run really started: BeginRun
        // starts nothing while spectating, and no session is left armed for a later run then.
        const bool wasSession = s_GhDemoStartSession;
        s_GhDemoStartSession = true;
        if (!GhostEngine::BeginRun())
            s_GhDemoStartSession = wasSession;
    }
}
static ConCommand gh_demo_begin("_gh_demo_begin", GhDemoBeginCommand,
    "Internal: start a configured demo session after loading a non-start map.", FCVAR_HIDDEN | FCVAR_DONTRECORD);
