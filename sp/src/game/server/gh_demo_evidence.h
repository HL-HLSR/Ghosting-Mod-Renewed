#pragma once
// Server side of native demo sessions: run clock for the client recorder, the
// demo manifest in the run report and the public GHRD runtime data (heartbeat,
// timer, run end). Included once, by GhostRecord.cpp.

#include "gh_demo_recording.h"
#include "gh_demo_rd.h"
#include "timer.h"
#include "gh_load_profile.h"
#include "gh_demo_artifacts.h"

#ifndef WIN32
static CreateInterfaceFn GhDemoClientFactoryPosix() {
    struct FindCtx { char path[1024]; bool found; } ctx;
    ctx.path[0] = 0; ctx.found = false;
    struct Helper {
        static int Cb(struct dl_phdr_info* info, size_t, void* data) {
            FindCtx* c = static_cast<FindCtx*>(data);
            if (!info->dlpi_name || !info->dlpi_name[0]) return 0;
            const char* base = strrchr(info->dlpi_name, '/');
            base = base ? base + 1 : info->dlpi_name;
            if (!strcmp(base, "client.so")) {
                Q_strncpy(c->path, info->dlpi_name, sizeof(c->path));
                c->found = true;
                return 1;
            }
            return 0;
        }
    };
    dl_iterate_phdr(Helper::Cb, &ctx);
    if (!ctx.found) return NULL;
    void* handle = dlopen(ctx.path, RTLD_LAZY | RTLD_NOLOAD);
    if (!handle) return NULL;
    CreateInterfaceFn fn = (CreateInterfaceFn)dlsym(handle, "CreateInterface");
    dlclose(handle);
    return fn;
}
#endif

// Demos are always written by the engine into the writable mod folder. Resolve
// them there and only there: a same-named file planted in custom/ (also a MOD
// search path) must never be validated or hashed in its place.
#define GH_DEMO_PATH_ID "DEFAULT_WRITE_PATH"

static IGhDemoRecorder* GhDemoClient() {
#ifdef WIN32
    HMODULE module = GetModuleHandleA("client.dll");
    if (!module) return NULL;
    CreateInterfaceFn factory = (CreateInterfaceFn)GetProcAddress(module, "CreateInterface");
    return factory ? (IGhDemoRecorder*)factory(GH_DEMO_INTERFACE, NULL) : NULL;
#else
    CreateInterfaceFn factory = GhDemoClientFactoryPosix();
    return factory ? (IGhDemoRecorder*)factory(GH_DEMO_INTERFACE, NULL) : NULL;
#endif
}

// ---- clock shared with the client recorder ---------------------------------
static float GhDemoClockRunTime() {
    return GhostRecord::myFile ? GhostEngine::GetPlayTime() - GhostRecord::startTime : 0.0f;
}
static float GhDemoClockTimer() {
    // A chapter run whose clock stopped at its finish and that is still recorded (the arrival on the next map):
    // the final time, not the stopped timer's 0.
    if (GhostRecord::s_finishLatchTicks >= 0.0f && !BlaTimer::timer()->IsRunning())
        return GhostRecord::s_finishLatchTicks * gpGlobals->interval_per_tick;
    return BlaTimer::timer()->GetCurrentTime() * gpGlobals->interval_per_tick;
}
static unsigned GhDemoClockHostTick() { return (unsigned)GhostEngine::GetHostTick(); }
static const GhDemoClock s_GhDemoClock = { GhDemoClockRunTime, GhDemoClockTimer, GhDemoClockHostTick };

// Select final paths before Begin/SEGMENT_BEGIN authenticates them. Reserving
// the folder itself and scanning persisted names avoids reuse across resets.
static bool GhDemoMakeStem(char* out, int size) {
    if(!out||size<=0)return false;out[0]=0;
    filesystem->CreateDirHierarchy("demos", GH_DEMO_PATH_ID);
    char root[MAX_PATH];
    if(!filesystem->RelativePathToFullPath("demos",GH_DEMO_PATH_ID,root,sizeof(root)))return false;
    // This helper runs once at attempt reservation for ordinary autorecord and
    // gh_demo_start alike. Never consult the cvar again for this session.
    static ConVarRef name("gh_demo_name");
    const char* configured=name.IsValid()?name.GetString():"";
    char prefix[41];prefix[0]=0;
    if(!GhDemoArtifact::DefaultPrefixSetting(configured)&&!GhDemoPath::CustomPrefix(configured,prefix,sizeof(prefix))) {
        Warning("Invalid gh_demo_name folder prefix: use 1..40 ASCII letters, digits, '_' or '-', excluding device/myrun numeric names.\n");
        return false;
    }
    return GhDemoArtifact::ReserveSessionFolder(root,prefix,out,(size_t)size);
}

// The original stays in runs/ for ordinary ghost playback. Copy only after its
// encrypted tail and final header have been written and the source is closed.
static bool GhDemoArtifactDestination(const char* relative,char* out,int size) {
    if(!relative||Q_strncmp(relative,"demos/",6)||!out||size<=0)return false;
    char root[MAX_PATH];
    // RelativePathToFullPath only finds existing entries. Resolve the existing
    // write-root directory, then append our already validated, final filename.
    return filesystem->RelativePathToFullPath("demos",GH_DEMO_PATH_ID,root,sizeof(root))&&
        GhDemoArtifact::Join(root,"/",relative+6,out,(size_t)size);
}

static bool GhDemoCopyFinalizedRun(const char* canonical,const char* stem) {
    // The copy's name is cleaned, not refused: gh_name may hold brackets, '!',
    // Cyrillic... (demos M10). The original in runs/ keeps its own name.
    char leaf[150];
    if(!GhDemoPath::SessionFolder(stem)||!GhDemoPath::CleanLeaf(V_UnqualifiedFileName(canonical),leaf,sizeof(leaf)))return false;
    char relative[MAX_PATH],source[MAX_PATH],destination[MAX_PATH];
    const int n=Q_snprintf(relative,sizeof(relative),"demos/%s/%s",stem,leaf);
    if(n<0||n>=(int)sizeof(relative)||
       !filesystem->RelativePathToFullPath(canonical,GH_DEMO_PATH_ID,source,sizeof(source))||
       !GhDemoArtifactDestination(relative,destination,sizeof(destination)))return false;
    return GhDemoArtifact::CopyFinalizedRun(source,destination);
}

static void GhDemoIssue(const char* detail, const char* map = NULL, float when = -1.0f) {
    GhostRunMetadata& metadata = GhostRecord::runMetadata;
    metadata.demoIncomplete = true;
    // The reader's cap too (runline.h): the first issues are the telling ones.
    if (metadata.demoIssues.Count() >= GH_DEMO_MAX_ISSUES) return;
    GhostDemoIssue issue = {};
    issue.timestamp = when >= 0.0f ? when : Max(0.0f, GhDemoClockRunTime());
    Q_strncpy(issue.map, map && map[0] ? map : STRING(gpGlobals->mapname), sizeof(issue.map));
    Q_strncpy(issue.detail, detail, sizeof(issue.detail));
    metadata.demoIssues.AddToTail(issue);
    Warning("Demo recording: %s\n", detail);
}

// A chapter run whose clock stopped at its finish and that is closed at once (a quit, a disconnect, the main menu
// while its next map loads, gh_stop before the next map's segment began): its demos hold everything up to the TIMER
// finish record. What the immediate close leaves undone - RUN_END, the records queued after the finish, the
// arrival's segment - is no part of the run and no fault of its evidence. Only the callers that report exactly
// those use this; an issue of the run's own demos (unhashed, unclosed, missing) is raised as ever.
static void GhDemoIssueUnlessAfterFinish(const char* detail, const char* map = NULL, float when = -1.0f) {
    if (GhostRecord::s_finishLatchTicks >= 0.0f && GhostRecord::s_bEndImmediately)
        DevMsg("Demo recording (after the run's finish, not an issue): %s\n", detail);
    else
        GhDemoIssue(detail, map, when);
}

// ---- a session that could not begin (demos I2) ------------------------------
// The client's own reason for the last failed Begin; NULL from an older client.
static IGhDemoBeginStatus* GhDemoBeginStatusClient() {
#ifdef WIN32
    HMODULE module = GetModuleHandleA("client.dll");
    if (!module) return NULL;
    CreateInterfaceFn factory = (CreateInterfaceFn)GetProcAddress(module, "CreateInterface");
    return factory ? (IGhDemoBeginStatus*)factory(GH_DEMO_BEGIN_STATUS_INTERFACE, NULL) : NULL;
#else
    CreateInterfaceFn factory = GhDemoClientFactoryPosix();
    return factory ? (IGhDemoBeginStatus*)factory(GH_DEMO_BEGIN_STATUS_INTERFACE, NULL) : NULL;
#endif
}

// Remove the folder reserved for a session that did not begin. It is
// still empty; RemoveDirectory never removes a folder with anything in it.
static void GhDemoReleaseStem(const char* stem) {
    char root[MAX_PATH], full[MAX_PATH];
    if (!GhDemoPath::SessionFolder(stem) || !filesystem->RelativePathToFullPath("demos", GH_DEMO_PATH_ID, root, sizeof(root))
        || !GhDemoArtifact::Join(root, "/", stem, full, sizeof(full))) return;
#ifdef WIN32
    RemoveDirectoryA(full);
#else
    rmdir(full);
#endif
}

// The real reason on the console, and no empty folder left behind. Nothing
// goes into the run: a session that never began leaves a plain ghost run, with
// no demo block at all, exactly as before the add-on (Ruling 24 - an issue-only
// demo block made the external verifier judge it as a failed demo run).
static void GhDemoBeginFailed(const char* stem) {
    IGhDemoBeginStatus* status = GhDemoBeginStatusClient();
    char text[160];
    GhDemoBeginFailureText(status ? status->LastBeginResult() : GH_DEMO_BEGIN_UNKNOWN, text, sizeof(text));
    Warning("Could not begin the demo session: %s; recording the ghost .run only.\n", text);
    GhDemoReleaseStem(stem);
}

// After a Begin that worked: an engine whose cmd_source was not located records
// through the command buffer, where a segment's stop can run late (demos M11).
static void GhDemoNoteNativeCommands() {
    IGhDemoBeginStatus* status = GhDemoBeginStatusClient();
    if (status && !status->SynchronousNativeCommands())
        GhDemoIssue("Engine cmd_source not located: native record/stop use the command buffer; a segment can end late");
}

static unsigned int GhDemoReadU32(const unsigned char* data) {
    return (unsigned int)data[0] | ((unsigned int)data[1] << 8) |
        ((unsigned int)data[2] << 16) | ((unsigned int)data[3] << 24);
}

// Check the finalized native header/footer before queuing its SHA-256. A closed
// event alone must not turn a missing, truncated or still-open file green.
static bool GhDemoClosedFile(GhostDemoFile& entry) {
    char path[MAX_PATH];
    if (!filesystem->RelativePathToFullPath(entry.file, GH_DEMO_PATH_ID, path, sizeof(path))) return false;
#ifdef WIN32
    // No write sharing: fails while the engine still has the file open.
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return false;
    unsigned char header[1072], footer[6];
    LARGE_INTEGER size = {}, tail;
    DWORD read = 0;
    bool valid = GetFileSizeEx(file, &size) && size.QuadPart >= 1076 &&
        ReadFile(file, header, sizeof(header), &read, NULL) && read == sizeof(header) &&
        !memcmp(header, "HL2DEMO\0", 8);
    const unsigned int protocol = valid ? GhDemoReadU32(header + 8) : 0;
    const int footerBytes = (int)Min((int64)6, size.QuadPart - 1072);
    valid = valid && (protocol == 3 || protocol == 4) && GhDemoReadU32(header + 12) == 24;
    if (valid) {
        tail.QuadPart = -footerBytes;
        valid = SetFilePointerEx(file, tail, NULL, FILE_END) &&
            ReadFile(file, footer, footerBytes, &read, NULL) && read == (DWORD)footerBytes &&
            GhDemo::NativeFooter(footer, footerBytes, header + 1060, protocol);
        float seconds;
        memcpy(&seconds, header + 1056, sizeof(seconds));
        // Segments the engine closed at a changelevel can carry negative header
        // ticks; the stop tick must still match, and coverage comes from ticks.
        valid = valid && GhInput::SaneNumber(seconds, 31536000.0f) &&
            GhDemoReadU32(header + 1068) <= (uint64)(size.QuadPart - 1072);
        // A Source map name is a NUL-terminated 260-byte header field.
        const char* map = (const char*)header + 536;
        valid = valid && memchr(map, 0, 260) && GhInput::SafeIdentifier(map, 31);
        if (valid) {
            entry.size = (uint64)size.QuadPart;
            int ticks; memcpy(&ticks, header + 1060, sizeof(ticks));
            entry.headerTicks = ticks;
            Q_strncpy(entry.map, map, sizeof(entry.map));
        }
    }
    CloseHandle(file);
    return valid;
#else
    // shortcut: open() shares with a writer here, so a demo the engine still has open is told only by its
    // header and footer (Windows refuses the open itself); add a lock or a stat comparison if such a file ever
    // passes these checks.
    int file = open(path, O_RDONLY);
    if (file < 0) return false;
    unsigned char header[1072], footer[6];
    struct stat st;
    auto readExact = [](int fd, void* dst, size_t n) -> bool {
        size_t done = 0;
        while (done < n) {
            ssize_t r = read(fd, (unsigned char*)dst + done, n - done);
            if (r <= 0) return false;
            done += (size_t)r;
        }
        return true;
    };
    bool valid = fstat(file, &st) == 0 && st.st_size >= 1076 &&
        readExact(file, header, sizeof(header)) &&
        !memcmp(header, "HL2DEMO\0", 8);
    const unsigned int protocol = valid ? GhDemoReadU32(header + 8) : 0;
    const int footerBytes = (int)Min((int64)6, (int64)st.st_size - 1072);
    valid = valid && (protocol == 3 || protocol == 4) && GhDemoReadU32(header + 12) == 24;
    if (valid) {
        valid = lseek(file, -footerBytes, SEEK_END) >= 0 &&
            readExact(file, footer, (size_t)footerBytes) &&
            GhDemo::NativeFooter(footer, footerBytes, header + 1060, protocol);
        float seconds;
        memcpy(&seconds, header + 1056, sizeof(seconds));
        valid = valid && GhInput::SaneNumber(seconds, 31536000.0f) &&
            GhDemoReadU32(header + 1068) <= (uint64)(st.st_size - 1072);
        const char* map = (const char*)header + 536;
        valid = valid && memchr(map, 0, 260) && GhInput::SafeIdentifier(map, 31);
        if (valid) {
            entry.size = (uint64)st.st_size;
            int ticks; memcpy(&ticks, header + 1060, sizeof(ticks));
            entry.headerTicks = ticks;
            Q_strncpy(entry.map, map, sizeof(entry.map));
        }
    }
    close(file);
    return valid;
#endif
}

// ---- GHRD emission ----------------------------------------------------------
static bool GhDemoRdActive() { return GhostRecord::demoRecording && GhostRecord::myFile != NULL; }

static void GhDemoRdSend(unsigned type, const GhRd::Writer& w) {
    if (!GhDemoRdActive() || !w.Ok()) return;
    IGhDemoRecorder* recorder = GhDemoClient();
    if (recorder) recorder->Emit(type, w.Data(), (int)w.Size());
}

// timerSeconds < 0: the timer as it reads now. The finish gives its own: the timer has stopped by then and reads 0.
void GhDemoRd_Timer(int event, float timerSeconds) {
    if (!GhDemoRdActive()) return;
    GhRd::Writer w;
    w.F32(GhDemoClockRunTime()); w.U8(event); w.F32(timerSeconds < 0.0f ? GhDemoClockTimer() : timerSeconds);
    w.Str8(STRING(gpGlobals->mapname));
    GhDemoRdSend(GhRd::TIMER, w);
}

// ---- heartbeat ---------------------------------------------------------------
// KUSER_SHARED_DATA.InterruptTime, read straight from memory: the heartbeat's
// real-time clock beside the engine's (the GHRD heartbeat body).
static unsigned long long GhInterruptTime100ns() {
#ifdef WIN32
    volatile const unsigned long* p = (volatile const unsigned long*)0x7FFE0008;
    for (;;) {
        const unsigned long high1 = p[1];
        const unsigned long low = p[0];
        if (high1 == p[2]) return ((unsigned long long)high1 << 32) | low;
    }
#else
    enum { kClockMonotonicRaw = 4 };
#if defined(__i386__)
    struct { long sec; long nsec; } ts = { 0, 0 };
    long ret;
    __asm__ volatile ("int $0x80" : "=a"(ret) : "0"(265L), "b"((long)kClockMonotonicRaw), "c"(&ts) : "memory");
    if (ret == 0)
        return (unsigned long long)ts.sec * 10000000ULL + (unsigned long long)ts.nsec / 100ULL;
#elif defined(__x86_64__)
    struct { long long sec; long long nsec; } ts = { 0, 0 };
    long ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "0"(228L), "D"((long)kClockMonotonicRaw), "S"(&ts) : "rcx", "r11", "memory");
    if (ret == 0)
        return (unsigned long long)ts.sec * 10000000ULL + (unsigned long long)ts.nsec / 100ULL;
#endif
    struct timespec fallback;
    clock_gettime(CLOCK_MONOTONIC_RAW, &fallback);
    return (unsigned long long)fallback.tv_sec * 10000000ULL + (unsigned long long)(fallback.tv_nsec / 100);
#endif
}

struct GhDemoHeartbeat {
    unsigned long long kBeat;
    void NewRun() { kBeat = 0; }
    // Once per server frame while recording.
    void Frame() {
        const unsigned long long k = GhInterruptTime100ns();
        if (k - kBeat >= 10000000ULL) { kBeat = k; Heartbeat(); }
    }

    // Once per real second: the clocks a verifier needs to measure game speed.
    void Heartbeat() {
        if (!GhDemoRdActive()) return;
        GhRd::Writer w;
        static ConVarRef cheats("sv_cheats");
        w.F32(GhDemoClockRunTime()); w.F32(GhDemoClockTimer());
        w.U32((unsigned)GhostEngine::GetHostTick());
        w.F64(Plat_FloatTime()); w.U64(GhInterruptTime100ns());
        w.U8((engine->IsPaused() ? GhRd::HB_PAUSED : 0) | (BlaTimer::timer()->IsRunning() ? GhRd::HB_RUNNING : 0) |
            (cheats.IsValid() && cheats.GetBool() ? GhRd::HB_CHEATS : 0));
        GhDemoRdSend(GhRd::HEARTBEAT, w);
    }
};
static GhDemoHeartbeat s_GhDemoHeartbeat;

// ---- demo manifest -----------------------------------------------------------
static void GhDemoDrainEvents() {
    IGhDemoRecorder* recorder = GhDemoClient();
    if (!recorder) { GhDemoIssue("Matching client.dll demo interface is unavailable"); return; }
    GhDemoEvent event;
    while (recorder->ReadEvent(&event)) {
        if (event.kind == GH_DEMO_ERROR) {
            // gh_demo_provider.cpp EvaluateEnd: the records still queued at an immediate end
            if (!Q_strcmp(event.detail, "Runtime data was abandoned by immediate session end"))
                GhDemoIssueUnlessAfterFinish(event.detail, event.map, Max(0.0f, event.runTime));
            else
                GhDemoIssue(event.detail, event.map, Max(0.0f, event.runTime));
            continue;
        }
        if (!GhDemo::SafeFile(event.file)) { GhDemoIssue("Invalid native demo filename"); continue; }
        int index = -1;
        for (int i = 0; i < GhostRecord::runMetadata.demoFiles.Count(); ++i)
            if (!Q_stricmp(GhostRecord::runMetadata.demoFiles[i].file, event.file)) { index = i; break; }
        if (event.kind == GH_DEMO_STARTED) {
            if (index >= 0) { GhDemoIssue("Duplicate native demo filename"); continue; }
            if (GhostRecord::runMetadata.demoFiles.Count() >= GH_DEMO_MAX_FILES) {
                GhDemoIssue("Too many native demo files"); continue;
            }
            GhostDemoFile entry = {};
            Q_strncpy(entry.file, event.file, sizeof(entry.file));
            Q_strncpy(entry.map, event.map, sizeof(entry.map));
            entry.start = entry.end = event.runTime;
            entry.startTick = entry.endTick = event.hostTick;
            GhostRecord::runMetadata.demoFiles.AddToTail(entry);
        } else if (event.kind == GH_DEMO_CLOSED && index >= 0) {
            GhostDemoFile& entry = GhostRecord::runMetadata.demoFiles[index];
            entry.end = Max(entry.start, event.runTime);
            entry.endTick = event.hostTick;
            entry.closed = GhDemoClosedFile(entry) ? 1 : 0;
            if (entry.closed) GhostRecord::QueueDemoHash(entry.file);
            else if (GhostRecord::s_finishLatchSegments >= 0 && index >= GhostRecord::s_finishLatchSegments)
                GhDemoIssueUnlessAfterFinish("Native demo is missing, unclosed or has an invalid header/footer", entry.map);	// the arrival's
            else GhDemoIssue("Native demo is missing, unclosed or has an invalid header/footer", entry.map);
        } else {
            GhDemoIssue("Unmatched native demo close event");
        }
    }
}

// ---- finalization across frames ---------------------------------------------
// A run with native demos ends in two steps: endRun stops sampling and asks the
// client to close the segment; the client does that on its own frame, and the
// server frame retries endRun until it has (bounded by endRun's deadline).
// Everything here is read and written on the server frame only. It used to be
// handed to the client's main thread instead, which under host_thread_mode
// ran record()/endRun and entity code alongside the server job.
static bool  s_GhEndPending = false;      // endRun is waiting for the native demo to close
static float s_GhEndPendingTicks = 0.0f;  // ...with the run length its first call was given
static int   s_GhStartPending = 0;        // 1 = ArmRun, 2 = BeginRun, once the end is done

void GhostRecord::QueueStartAfterEnd(int kind) {
    s_GhStartPending = kind;
}

// The retry above only runs on server frames, and none run in the menu or
// while the next map loads: `gh_stop; disconnect` used to leave the .run open
// until the next map, then query LiveSplit's final time (by then reset by
// SourceSplit) and fire a queued start there. Idempotent (LevelShutdown can
// run twice per transition).
void GhostRecord::FinishPendingEnd() {
    s_GhStartPending = 0; // queued on the map that is going away
    GhDemoRestartLevelShutdown(); // likewise a demo restart's unissued end or held load
    if (!s_GhEndPending) return;
    if (!myFile) { s_GhEndPending = false; return; }
    // The client stops its segment at level shutdown anyway, so waiting buys
    // nothing. The client is leaving: nothing is shown (GH_VERIFY_END_QUIET) -
    // unless the end began as the run's finish: endRun keeps that kind, the
    // run is packed and its box is set as at any finish.
    s_endKind = GH_VERIFY_END_QUIET;
    s_bEndImmediately = true;
    endRun(s_GhEndPendingTicks);
    s_bEndImmediately = false;
}

void GhostRecord::UpdateDemoRecording(bool simulating) {
    ServiceDemoRestart();
    IGhDemoRecorder* recorder = GhDemoClient();
    if (recorder) { CGhLoadScope scope("server -> client recorder update", 0.5f); recorder->Update(); }
    if (s_GhEndPending) {
        if (myFile) endRun(s_GhEndPendingTicks);
        else s_GhEndPending = false;
    }
    if (!myFile && s_GhStartPending) {
        const int kind = s_GhStartPending;
        s_GhStartPending = 0;
        if (kind == 1) GhostEngine::ArmRun();
        else GhostEngine::BeginRun();
    }
    if (myFile && shouldRecord) { s_GhDemoHeartbeat.Frame(); GhVerify()->OnServerFrame(simulating ? 1 : 0); }
    if (shouldRecord && demoRecording) {
        { CGhLoadScope scope("server demo events (segment open/close)", 0.5f); GhDemoDrainEvents(); }
        { CGhLoadScope scope("server module/demo hash results", 0.5f); finishModuleHashes(false); }
    }
}

// Public playlist sidecar next to the segments: `gh_playdemo <stem>` plays it.
// Display-only; the encrypted manifest in the .run remains authoritative.
static void GhDemoWritePlaylistFile(const char* stem, const unsigned char* data, int length) {
    char file[180];
    if(!GhDemoPath::PlaylistName(stem,file,sizeof(file),true)||!data||length<=0)return;
    char full[MAX_PATH];
    if(!GhDemoArtifactDestination(file,full,sizeof(full))||
       !GhDemoArtifact::WriteFinalizedArtifact(full,data,(size_t)length))Warning("Could not publish %s\n",file);
}

// LiveSplit's game time at the run's end as text beside the segments: "<seconds> final" (its timer had ended) or
// "<seconds> current". Only the main menu's "My demos" reads it (client gh_mydemos.h): display, never evidence -
// it is in no .zip and the verifier does not know it.
static void GhDemoWriteTimeFile(const char* stem, float seconds, bool ended) {
    char file[180],text[64],full[MAX_PATH];
    if(!GhDemoPath::SessionFolder(stem)||!GhInput::SaneNumber(seconds,31536000.0f)||seconds<=0.0f)return;
    Q_snprintf(file,sizeof(file),"demos/%s/livesplit.txt",stem);
    const int length=Q_snprintf(text,sizeof(text),"%.3f %s\n",seconds,ended?"final":"current");
    if(!GhDemoArtifactDestination(file,full,sizeof(full))||
       !GhDemoArtifact::WriteFinalizedArtifact(full,(const unsigned char*)text,(size_t)length))Warning("Could not publish %s\n",file);
}
