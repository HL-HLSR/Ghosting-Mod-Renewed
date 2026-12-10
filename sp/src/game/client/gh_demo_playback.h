#pragma once
#include "gh_demo_client_api.h"
#include "gh_demo_playlist.h"
#include "gh_demo_transition.h"
#include "gh_demo_rdview.h"
#include "gh_demo_viewer_state.h"
#include "gh_demo_run_playlist.h"
#include "gh_demo_restart_policy.h" // GhRun_StartsAtStartPoint
#include "gh_hud_color.h" // GH_IsHudSettingName
#ifdef WIN32
#include <wincrypt.h>
#pragma comment(lib, "advapi32.lib")
typedef HANDLE GhPlaybackFile;
typedef LONG GhPlaybackAtomic;
#define GH_PLAYBACK_INVALID_FILE INVALID_HANDLE_VALUE
inline GhPlaybackAtomic GhPbExch(volatile GhPlaybackAtomic* p, GhPlaybackAtomic v) { return InterlockedExchange(p, v); }
inline GhPlaybackAtomic GhPbInc(volatile GhPlaybackAtomic* p) { return InterlockedIncrement(p); }
inline GhPlaybackAtomic GhPbLoad(volatile GhPlaybackAtomic* p) { return InterlockedCompareExchange(p, 0, 0); }
inline void GhPbCloseFile(GhPlaybackFile f) { if (f != INVALID_HANDLE_VALUE) CloseHandle(f); }
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
typedef int GhPlaybackFile;
typedef long GhPlaybackAtomic;
#define GH_PLAYBACK_INVALID_FILE (-1)
inline GhPlaybackAtomic GhPbExch(volatile GhPlaybackAtomic* p, GhPlaybackAtomic v) { return __sync_lock_test_and_set(p, v); }
inline GhPlaybackAtomic GhPbInc(volatile GhPlaybackAtomic* p) { return __sync_add_and_fetch(p, 1); }
inline GhPlaybackAtomic GhPbLoad(volatile GhPlaybackAtomic* p) { return __sync_val_compare_and_swap(p, 0, 0); }
inline void GhPbCloseFile(GhPlaybackFile f) { if (f >= 0) close(f); }
#endif

static ConVar gh_demo_map("gh_demo_map", "d1_trainstation_01", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Map for gh_demo_start when gh_demo_save is empty or missing. The first map of HL2, Episode One or Two means this game's first map.");
static ConVar gh_demo_save("gh_demo_save", "start", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Save for gh_demo_start; empty or not in this game's save folder starts gh_demo_map. Existing load start binds still work.");

// One config serves Half-Life 2 and the episodes (the launcher copies it between
// ghostingmod, episodic and ep2), so gh_demo_map holds whichever game's first map
// was saved last: any game's first map means this game's own one.
static const char* GhDemoFirstMapOfThisGame() {
    char game[MAX_PATH];
    V_FileBase(engine->GetGameDirectory(), game, sizeof(game));
    if (!Q_stricmp(game, "episodic")) return "ep1_citadel_00";
    if (!Q_stricmp(game, "ep2")) return "ep2_outland_01";
    return "d1_trainstation_01";
}
static ConVar gh_demo_name("gh_demo_name", "", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Run base name (empty uses gh_name) and demo folder prefix (empty uses myrunN); folders snapshot at attempt start. Use 1..40 ASCII letters, digits, _ or -.");
static ConVar gh_demo_allow_commands("gh_demo_allow_commands", "0", FCVAR_DONTRECORD,
    "Let gh_playdemo play segments whose recorded console commands would change binds, aliases or configs on this game.");
static ConVar gh_demo_skip_empty("gh_demo_skip_empty", "1", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "During gh_playdemo, skip segments with at most one recorded tick (save/load spam). They stay verified.");
static ConVar gh_demo_align_view("gh_demo_align_view", "1", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Align local demo camera and viewmodel timing; restore engine settings after playback.");
static bool GhDemoPlaylistFileExists(const char* file) { return filesystem->FileExists(file,"MOD"); }
bool GhDemoRenderSwallow(const CCommand& command); // gh_demo_render.h
bool GhDemoRenderPinning(); // gh_demo_render.h
bool GhDemoViewSettling(); // prediction.cpp
class CGhDemoRunReader {
public:
    explicit CGhDemoRunReader(FileHandle_t file) : m_file(file),m_size(filesystem->Size(file)),m_position(0),m_at(0),m_count(0) {}
    size_t Remaining() const { return m_size-m_position; }
    bool Read(void* out,size_t n) {
        if(n>Remaining())return false;unsigned char* destination=(unsigned char*)out;
        while(n) {
            if(m_at==m_count) {
                const int got=filesystem->Read(m_buffer,sizeof(m_buffer),m_file);
                if(got<=0)return false;m_at=0;m_count=(size_t)got;
            }
            const size_t take=Min(n,m_count-m_at);
            if(destination) { memcpy(destination,m_buffer+m_at,take);destination+=take; }
            m_at+=take;m_position+=take;n-=take;
        }
        return true;
    }
    bool Skip(size_t n) { return Read(NULL,n); }
private:
    FileHandle_t m_file;size_t m_size,m_position,m_at,m_count;unsigned char m_buffer[16384];
};

bool GhDemoBarToggle(); // gh_demo_bar.h: the engine's demoui (Shift+F2) while a demo plays

class CGhDemoPlayback : public GhViewer::CommandSink {
public:
    CGhDemoPlayback() : m_recordedUntil(0), m_active(false), m_waiting(false), m_started(false), m_internal(false),
        m_pendingStart(false), m_waitingJoin(false), m_leaveFirst(false), m_index(0),
        m_deadline(0), m_thread(NULL), m_threadDone(0), m_cancel(0), m_verified(false), m_gate(this),
        m_paused(false), m_controlsApplied(false), m_checkIndex(0),
        m_checkedFile(GH_PLAYBACK_INVALID_FILE), m_transition(NULL), m_restoreRollback(false), m_checkTicks(-1),
        m_restoreAutorecord(false), m_previousAutorecord(0), m_allowCommands(false),
        m_stopObserved(false), m_playedAny(false), m_segmentGeneration(0),m_readyGeneration(0),
        m_hudResetGeneration(0),m_hudPaintGeneration(0),m_inputGeneration(0),
        m_restoreSpeed(false), m_restoreFocusSleep(false), m_restoringScale(false), m_worldHeld(false),
        m_end(NULL), m_endIndex(0), m_checkCode("SEGMENT_CHANGED"),
        m_last(0), m_rangeFirst(0), m_rangeLast((size_t)-1), m_menuSeen(false), m_launchAt(0),
        m_seekStage(SEEK_NONE), m_seekTick(0), m_seekCoarse(0), m_seekFrames(0), m_seekLast(0), m_seekSeen(0), m_seekSince(0), m_seekUntil(0),
        m_plainScale(1), m_creepScale(0), m_seekStall(0), m_seekBegan(0) {
        m_runName[0] = 0; m_launchRun[0] = 0; m_plainDemo[0] = 0;
    }

    bool InternalCommand() const { return m_internal; }
    bool IsActive() const { return m_active; }
    // For -ghrender (gh_demo_render.h): the playlist, the segment now playing and
    // how the last playlist ended ("COMPLETE" or an error code, entry EndIndex()).
    size_t Count() const { return m_entries.size(); }
    const GhDemo::PlaylistEntry& Entry(size_t index) const { return m_entries[index < m_entries.size() ? index : 0]; }
    size_t CurrentIndex() const { return m_index; }
    unsigned Generation() const { return (unsigned)m_segmentGeneration; }
    // For the viewer bar (gh_demo_bar.h): what it shows, and where a seek that is not done yet is going.
    bool Paused() const { return m_paused; }
    float RequestedSpeed() const { return m_scale.Requested(); }
    float PlayingSpeed() const { return ObservedScale(); } // the engine's, for a demo outside a playlist
    bool Presented() const { return m_presentation.Ready(); }
    bool Seeking() const { return m_navigation.Pending() || m_seekStage != SEEK_NONE || Plat_FloatTime() < m_seekUntil; }
    size_t TargetIndex() const { return m_navigation.Pending() ? (size_t)m_navigation.Target() : m_index; }
    const char* EndCode() const { return m_end ? m_end : "CANCELLED"; }
    size_t EndIndex() const { return m_endIndex; }
    // -ghrender_segments: the next load plays only entries first..last (0-based).
    void SetRange(size_t first, size_t last) { m_rangeFirst = first; m_rangeLast = last; }
    // Every presentation condition of this segment holds for the frame just drawn.
    bool FrameReady() const {
        return GhViewer::PresentationReady((unsigned)m_segmentGeneration,(unsigned)m_hudResetGeneration,
            (unsigned)m_inputGeneration,(unsigned)m_hudPaintGeneration,(unsigned)m_readyGeneration)&&!GhDemoViewSettling();
    }
    bool HashPending() const { return m_thread != NULL; }
    void Execute(const char* command) {
        if (!ThreadInMainThread()) return;
        if (!command) return;
        char part[256]; size_t at=0; bool quoted=false;
        for(const char* p=command;;++p) {
            if(*p=='\"')quoted=!quoted;
            if(!*p||*p=='\n'||(*p==';'&&!quoted)) {
                part[at]=0;
                if(at&&!m_gate.Request(part))Warning("[GH demos] Viewer command queue is full or invalid.\n");
                at=0;if(!*p)break;
            } else if(at+1<sizeof(part))part[at++]=*p;
            else { Warning("[GH demos] Viewer command is too long.\n");return; }
        }
    }
    void QueueToken(unsigned generation, unsigned token) {
        char command[96]; Q_snprintf(command,sizeof(command),"_gh_demo_dispatch %u %u\n",generation,token);
        // Only enqueue here. Never synchronously tear down the world from a
        // frame, render, UI, verification or native lifecycle callback.
        engine->ClientCmd_Unrestricted(command);
    }
    void DispatchCommand(const char* text) {
        CCommand command; if (!command.Tokenize(text) || !command.ArgC()) return;
        if(!Q_stricmp(command.Arg(0),"_restore_demo_scale")&&command.ArgC()==1) {
            float value=1;
            if(m_scale.ConsumeRestore(ObservedScale(),value)) {
                char restore[64];Q_snprintf(restore,sizeof(restore),"demo_timescale %.9g",value);
                const bool previous=m_restoringScale;m_restoringScale=true;
                DispatchCommand(restore);m_restoringScale=previous;
            }
            return;
        }
        ConCommand* native = g_pCVar->FindCommand(command.Arg(0));
        if (!native) {
            ConVar* variable=g_pCVar->FindVar(command.Arg(0));
            if(variable&&command.ArgC()==2) {
                variable->SetValue(command.Arg(1));
                NoteAppliedScale(command);
            }
            else Warning("[GH demos] Missing viewer command %s.\n",command.Arg(0));
            return;
        }
        // Called only by the private gate's normal Cbuf command dispatch. The
        // engine owns cmd_source; no private engine state is changed here.
        const bool previous=m_internal;m_internal = true;
        native->Dispatch(command);
        m_internal = previous;
        NoteAppliedScale(command);
    }
    void DispatchQueued(unsigned generation,unsigned token) { if(ThreadInMainThread())m_gate.Consume(generation,token); }
    bool ExternalCommand(const CCommand& command) {
        if (m_internal) return false;
        // Shift+F2 while a demo plays is the viewer bar's; at any other time the engine's own window opens.
        if (!Q_stricmp(command.Arg(0),"demoui")) return GhDemoBarToggle();
        // Startup is over (Request). The player's own map, load or demo drops a launch run still waiting;
        // disconnect does not: it starts no game, and the engine's startup may dispatch one (not checked).
        if (!Q_stricmp(command.Arg(0),"startupmenu")) { m_menuSeen=true; m_launchAt=Plat_FloatTime(); }
        else if (Q_stricmp(command.Arg(0),"map_background")&&Q_stricmp(command.Arg(0),"gameui_activate")&&
            Q_stricmp(command.Arg(0),"toggleconsole")&&Q_stricmp(command.Arg(0),"showconsole")&&
            Q_stricmp(command.Arg(0),"disconnect")) m_launchRun[0]=0;
        if (GhDemoRenderSwallow(command)) return true;
        // The engine queues gameui_activate for Esc: the viewer interrupted the
        // current transition. The console only pauses the hold while it is open.
        if(!Q_stricmp(command.Arg(0),"gameui_activate")) { ViewerEscape();return false; }
        if(!Q_stricmp(command.Arg(0),"toggleconsole")||!Q_stricmp(command.Arg(0),"showconsole")) { ViewerConsole();return false; }
        // The first segment of a run whose playlist is on disk is the playlist's to answer (TryAdoptDemo: its name
        // as typed, with or without demos/, and its own end codes for an unsafe or malformed segment).
        const bool play=!Q_stricmp(command.Arg(0),"playdemo");
        char canonical[160],manifest[180];
        // Listed: the playlist is there, reads, and begins with this file (LoadFile's own look, nothing started). A
        // playlist that cannot be read, or that is another demo's, leaves a plain demo: refused before the teardown.
        const bool listed=play&&command.ArgC()==2&&GhViewer::DemoRequest(command.Arg(1),canonical,sizeof(canonical))&&
            GhViewer::ManifestCandidate(canonical,manifest,sizeof(manifest))&&filesystem->FileExists(manifest,"MOD")&&
            LoadFile(manifest,canonical,NULL,true);
        // Any other demo that is refused is refused before anything is torn down: a playlist that plays goes on.
        if(!listed&&(play||!Q_stricmp(command.Arg(0),"timedemo")||!Q_stricmp(command.Arg(0),"timedemoquit"))
            &&command.ArgC()>=2&&RawRefused(command.Arg(1)))return true;
        Cancel(false);
        if(play&&command.ArgC()==2) {
            bool owned=false;const bool loaded=TryAdoptDemo(command.Arg(1),&owned);
            if(loaded||owned)return true; // known playlists never bypass verification
            if(listed&&RawRefused(command.Arg(1)))return true; // not that playlist's after all: a plain demo
        }
        // An external world command must not run before a live owned scale
        // restore. Both cleanup and the requested operation use normal Cbuf
        // dispatch, in that order; idle/raw commands otherwise pass through.
        if(m_scale.RestorePending()) { Execute(command.GetCommandString());return true; }
        return false;
    }
    void Cancel(bool stop = true) {
        const bool playing = m_active;
        m_gate.Cancel(); m_navigation.Reset(); m_stopObserved=false; m_playedAny=false; m_presentation.Clear();
        GhPbExch(&m_readyGeneration,0);
        GhPbExch(&m_hudResetGeneration,0);GhPbExch(&m_hudPaintGeneration,0);GhPbExch(&m_inputGeneration,0);
        m_active = m_waiting = m_started = m_pendingStart = m_waitingJoin = false;
        GhPbExch(&m_cancel, 1);
#ifdef WIN32
        typedef BOOL (WINAPI *CancelIoFn)(HANDLE);
        CancelIoFn cancelIo = (CancelIoFn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CancelSynchronousIo");
        if (m_thread && cancelIo) cancelIo((HANDLE)m_thread);
#endif
        m_paused = false; m_seekStage = SEEK_NONE; m_seekUntil = 0; m_creepScale = 0;
        if (m_transition) m_transition->Clear();
        for (size_t i = 0; i < m_lockedFiles.size(); ++i)
            if (m_lockedFiles[i] != GH_PLAYBACK_INVALID_FILE) GhPbCloseFile(m_lockedFiles[i]);
        m_lockedFiles.clear();
        RestoreRollback();
        RestoreViewerSettings();
        if (stop && playing && engine->IsPlayingDemo()) Execute("stopdemo");
        RestoreWorld(!engine->IsPlayingDemo()); // a demo that still plays gives the world back again at its stop
    }
    void Shutdown() {
        m_worldHeld = false; // the game is closing: its cvars go with it
        Cancel(false);
        // The hash worker owns only this object, OS handles and a bounded read;
        // finish before client.dll is unloaded, never while advancing playback.
#ifdef WIN32
        if (m_thread) { ThreadWaitForObject((HANDLE)m_thread); ReapThread(); }
#else
        if (m_thread) ReapThread(); // it joins there itself: a second join of one thread is undefined
#endif
        delete m_transition; m_transition = NULL;
    }
    // Any playdemo/startdemos gets the camera rollback of gh_playdemo too: with the engine's
    // legacy rollback the local player is drawn at another time than the props, so a held
    // prop trails behind it and jumps (4 units on average, up to 71, at 700 u/s).
    void OnStarted(const char* demo) {
        HoldWorld();
        m_presentation.Clear();GhPbExch(&m_readyGeneration,0);
        // What this demo recorded that playback never runs (RecordedCommand): a playlist's segment was scanned
        // by its hash worker; any other demo (playdemo, timedemo, startdemos) is scanned here, before it plays.
        if (m_active && m_waiting && m_index < m_entryRecorded.size()) m_recorded = m_entryRecorded[m_index];
        else { char offender[128]; m_recorded.clear(); ScanRaw(demo, offender, sizeof(offender), &m_recorded); }
        m_recordedUntil = 0;
        if (m_active && m_waiting) m_started = true; if (!m_active) ApplyAlignment();
        if (!m_active) {
            Q_strncpy(m_plainDemo, demo && !strchr(demo, '"') ? demo : "", sizeof(m_plainDemo)); // it goes into a quoted command
            if (m_seekStage == SEEK_LOAD) m_seekStage = SEEK_START; // the viewer bar's seek back: its load has begun
        }
    }
    // A demo replays its recorded console commands on the viewer's game: the engine queues them like the viewer's
    // own. One that ends the game or the session (quit, exit, disconnect - a run whose game was closed mid-run ends
    // with its `quit`) is never run: GhostClient.cpp's hooks ask here at its dispatch. It is the demo's when the
    // demo recorded that command and has reached its tick (the last ones run right after the demo has stopped);
    // each recorded one is taken out once, so the viewer's own quit works at any other time. A demo that recorded
    // more of them than the scan keeps (its "*" entry) has every one swallowed while it plays.
    bool RecordedCommand(const CCommand& command) {
        if (m_recorded.empty() || !ThreadInMainThread()) return false;
        const bool playing = engine->IsPlayingDemo();
        if (!playing && Plat_FloatTime() > m_recordedUntil) { m_recorded.clear(); return false; }
        const int tick = playing ? engine->GetDemoPlaybackTick() : 0;
        const char* name = command.Arg(0);
        for (size_t i = 0; !m_internal && i < m_recorded.size(); ++i) {
            Recorded& r = m_recorded[i];
            const bool all = r.name[0] == '*';
            if (all ? !EndsSession(name) : (r.done || Q_stricmp(r.name, name) || (playing && r.tick > tick + 2))) continue;
            r.done = !all;
            Msg("[GH demos] The demo's recorded \"%s\" was not run on your game.\n", name);
            return true;
        }
        // The demo is being left at this tick (the viewer's stopdemo or disconnect, gh_demo_stop's own stopdemo):
        // what it recorded later is never dispatched and is not waited for - a quit right after is the viewer's.
        if (playing && (!Q_stricmp(name, "stopdemo") || !Q_stricmp(name, "disconnect")))
            for (size_t i = 0; i < m_recorded.size(); ++i)
                if (m_recorded[i].tick > tick + 2) m_recorded[i].done = true;
        return false;
    }
    void OnStopped() {
        m_recordedUntil = Plat_FloatTime() + 1.0; // the demo's last commands are dispatched after its stop
        if (m_active && m_waiting && m_started) {
            m_stopObserved=true; m_presentation.Clear();
            if(ThreadInMainThread()&&m_transition)m_transition->Hold(true); // a segment ended: a new transition
            if (m_navigation.Pending()) RestoreWorld(false); // the viewer left this segment for another
        } else RestoreWorld(true); // a plain demo's stop, or a cancelled playlist's (a new one may be active by now)
        if (!m_active) RestoreRollback();
    }
    bool AlignView() const { return m_active && gh_demo_align_view.GetBool(); }
    void ViewerEscape() { if(ThreadInMainThread()&&m_active&&m_transition)m_transition->ViewerEscape(); }
    void ViewerConsole() { if(ThreadInMainThread()&&m_active&&m_transition)m_transition->ViewerConsole(); }
    void HudResetComplete() {
        if(!m_active)return;
        const GhPlaybackAtomic generation=GhPbLoad(&m_segmentGeneration);
        const unsigned input=m_presentation.ResetHud((unsigned)generation,
            (unsigned)GhPbLoad(&m_hudResetGeneration),(unsigned)GhPbLoad(&m_inputGeneration));
        GhPbExch(&m_readyGeneration,0);GhPbExch(&m_hudPaintGeneration,0);
        GhPbExch(&m_inputGeneration,(GhPlaybackAtomic)input);GhPbExch(&m_hudResetGeneration,generation);
    }
    void RecordedInputDecoded() {
        if(engine->IsPlayingDemo()&&engine->IsInGame())GhPbExch(&m_inputGeneration,GhPbLoad(&m_segmentGeneration));
    }
    void HudPainted() {
        if(engine->IsPlayingDemo()&&engine->IsInGame()&&!engine->IsDrawingLoadingImage())
            GhPbExch(&m_hudPaintGeneration,GhPbLoad(&m_segmentGeneration));
    }
    void BeginFrame() {
        // Render entry publishes no UI/cvar/engine-command changes.
    }
    void OnLevelShutdown() { if (m_active && m_transition) m_transition->Hold(false); }
    void RenderedFrame() {
        if (!engine->IsInGame() || !engine->IsPlayingDemo()) return;
        if (!engine->IsDrawingLoadingImage() && C_BasePlayer::GetLocalPlayer()) {
            const GhPlaybackAtomic generation=GhPbLoad(&m_segmentGeneration);
            GhPbExch(&m_readyGeneration,generation);
            if (ThreadInMainThread()&&m_active&&m_transition&&gh_demo_seamless.GetBool())m_transition->Capture();
        }
    }

    // gh_playdemo. One from the launch line (+gh_playdemo) runs before valve.rc's startupmenu, and that
    // startupmenu and its map_background would cancel the playlist (ExternalCommand): it starts from Update
    // once the background map is up, or 10 s after startupmenu without one, as -ghrender starts after it.
    void Request(const char* name) {
        // A name too long to keep is Load's to refuse, now.
        if (m_menuSeen || Q_strlen(name) >= (int)sizeof(m_launchRun)) { m_launchRun[0] = 0; Load(name); return; }
        Q_strncpy(m_launchRun, name, sizeof(m_launchRun));
        Msg("[GH demos] %s plays once the game has started.\n", name);
    }
    bool Load(const char* name) {
        if (g_GhDemoRecorder.ReportPending() || engine->IsRecordingDemo()) {
            Warning("[GH demos] Finish recording with gh_demo_stop first.\n"); return false;
        }
        char requestedDemo[160],candidate[180];
        const char* selectedExtension=V_GetFileExtension(name?name:"");
        const bool explicitDemo=selectedExtension&&!Q_stricmp(selectedExtension,"dem");
        if(GhViewer::DemoRequest(name,requestedDemo,sizeof(requestedDemo))&&
            (explicitDemo||GhViewer::ManifestCandidate(requestedDemo,candidate,sizeof(candidate)))) {
            if(TryAdoptDemo(requestedDemo))return true;
            Warning("[GH demos] No owned first-entry playlist; use playdemo for a raw demo.\n");return false;
        }
        const char* leaf = name;
        if (leaf && (!Q_strnicmp(leaf, "demos/", 6) || !Q_strnicmp(leaf, "runs/", 5))) leaf = strchr(leaf, '/') + 1;
        char folder[65]; folder[0]=0;
        if(leaf) {
            const char* slash=strchr(leaf,'/');
            if(slash && (size_t)(slash-leaf)<sizeof(folder) && !Q_stricmp(slash+1,"run.ghplaylist")) {
                memcpy(folder,leaf,slash-leaf);folder[slash-leaf]=0;
                if(GhDemoPath::SessionFolder(folder))leaf=folder;
            }
        }
        if (!GhInput::SafeIdentifier(leaf, 149)) {
            Warning("[GH demos] Use a run, report or playlist name, without other paths.\n"); return false;
        }
        // An explicit nested request keeps its exact session identity, including
        // when a flat legacy playlist with the same token also exists.
        if(folder[0]) {
            char exact[180];
            if(!GhDemoPath::PlaylistName(folder,exact,sizeof(exact),true))return false;
            Q_strlower(exact);return LoadFile(exact,NULL);
        }
        // Prefer a canonical run's own public block; old recordings may still
        // resolve through an exact legacy playlist/report beside flat demos.
        char stem[160]; Q_strncpy(stem, leaf, sizeof(stem));
        const char* extension = V_GetFileExtension(stem);
        const bool fromRun=extension&&!Q_stricmp(extension,"run");
        if (fromRun) {
            char runFile[180];Q_snprintf(runFile,sizeof(runFile),"runs/%s",leaf);
            const bool exists=filesystem->FileExists(runFile,"MOD");
            const GhViewer::RunRoute route=GhViewer::CanonicalRunRoute(exists,exists&&LoadFile(runFile,NULL));
            if(route==GhViewer::RUN_CANONICAL)return true;
            if(route==GhViewer::RUN_REJECT)return false;
            V_StripExtension(leaf, stem, sizeof(stem));
        }
        char file[180];
        // A literal playlist keeps its exact file when a newer run folder has
        // the same stem. Bare folder names still select the new folder.
        if(GhViewer::ExplicitPlaylistFile(stem,file,sizeof(file),GhDemoPlaylistFileExists))return LoadFile(file,NULL);
        if (V_GetFileExtension(stem)) Q_snprintf(file, sizeof(file), "demos/%s", stem);
        else {
            if(!GhDemoPath::PlaylistName(stem,file,sizeof(file)))return false;
            char nested[180];
            if (GhDemoPath::PlaylistName(stem, nested, sizeof(nested), true)) {
                Q_strlower(nested);
                if (filesystem->FileExists(nested, "MOD"))
                    Q_strncpy(file, nested, sizeof(file));
            }
            Q_strlower(file);
            if(GhDemoPath::SessionFolder(stem)&&!filesystem->FileExists(file,"MOD")) {
                char legacy[180];Q_snprintf(legacy,sizeof(legacy),"demos/%s.ghplaylist",stem);Q_strlower(legacy);
                if(filesystem->FileExists(legacy,"MOD"))Q_strncpy(file,legacy,sizeof(file));
            }
            if(fromRun&&!filesystem->FileExists(file,"MOD"))Q_snprintf(file,sizeof(file),"demos/%s.ghmeta",stem);
            else if (!filesystem->FileExists(file, "MOD")) {
                // A run folder that has segments but no playlist: its run was never closed.
                if (GhDemoPath::SessionFolder(stem)) {
                    bool found = false;
                    const bool playing = LoadFolder(stem, &found);
                    if (found) return playing;
                }
                // A base name (gh_demo_start myrun) plays its newest run with
                // demos. Its segments live in a run folder; the run's own
                // public block, runs/myrun_NNN.run, names them.
                char run[180]; int runs = 0;
                if (NewestRun(stem, run, sizeof(run), &runs)) return LoadFile(run, NULL);
                // Recordings from before dated folders: demos/myrun_NNN.ghplaylist.
                char newest[160] = "";
                const int stemLen = Q_strlen(stem);
                FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
                for (const char* found = filesystem->FindFirstEx("demos/*.ghplaylist", "MOD", &find); found; found = filesystem->FindNext(find))
                    if (Q_strnicmp(found, stem, stemLen) == 0 && found[stemLen] == '_' && Q_stricmp(found, newest) > 0)
                        Q_strncpy(newest, found, sizeof(newest));
                if (find != FILESYSTEM_INVALID_FIND_HANDLE) filesystem->FindClose(find);
                if (newest[0]) Q_snprintf(file, sizeof(file), "demos/%s", newest);
                else if (runs) {
                    Warning("[GH demos] No recent run of %s has demos (recorded without a demo session); "
                        "name an older one: gh_playdemo %s_NNN.run\n", stem, stem);
                    return false;
                }
                else Q_snprintf(file, sizeof(file), "demos/%s.ghmeta", stem);
            }
        }
        return LoadFile(file,NULL);
    }
    bool TryAdoptDemo(const char* request,bool* owned=NULL) {
        if(owned)*owned=false;
        char canonical[160],file[180];
        if(!GhViewer::DemoRequest(request,canonical,sizeof(canonical))||
            !GhViewer::ManifestCandidate(canonical,file,sizeof(file)))return false;
        // Candidate naming is never authority: LoadFile requires exact first
        // membership and verifies/locks each native file before it can start.
        return LoadFile(file,canonical,owned);
    }
    // look: only say whether the playlist reads and (requiredFirst) begins with that file; nothing is said or started.
    bool LoadFile(const char* file,const char* requiredFirst,bool* owned=NULL,bool look=false) {
        if(g_GhDemoRecorder.ReportPending()||engine->IsRecordingDemo())return false;
        FileHandle_t handle = filesystem->Open(file, "rb", "MOD");
        if (!handle) { if(!requiredFirst&&!look)Warning("[GH demos] Cannot open %s.\n", file); return false; }
        unsigned char header[12];
        const int size = filesystem->Size(handle);
        bool ok = size >= 12 && size <= 256 * 1024 * 1024 && filesystem->Read(header, 12, handle) == 12;
        CUtlBuffer payload;
        if (ok && !memcmp(header, "GHPL", 4)) {
            ok = size <= GhDemo::MAX_PLAYLIST_BYTES;
            if (ok) {
                payload.EnsureCapacity(size); payload.Put(header, 12);
                ok = filesystem->Read((unsigned char*)payload.Base() + 12, size - 12, handle) == size - 12;
                payload.SeekPut(CUtlBuffer::SEEK_HEAD, size);
            }
        } else if(ok&&header[0]==0xaf) {
            filesystem->Seek(handle,0,FILESYSTEM_SEEK_HEAD);
            CGhDemoRunReader reader(handle);std::vector<unsigned char> bytes;
            ok=GhViewer::ExtractRunPlaylist(reader,bytes);
            if(ok)payload.Put(&bytes[0],(int)bytes.size());
        } else if (ok && size<=8*1024*1024 && !memcmp(header, "GHMD", 4) && header[4] == 1 && header[5] == 0x0A && !header[6] && !header[7]) {
            bool found = false, ended = false;
            for (int blocks = 0; ok && blocks < 65536 && filesystem->Tell(handle) < (unsigned)size; ++blocks) {
                unsigned char type, shortLength[2];
                if (filesystem->Read(&type, 1, handle) != 1) { ok = false; break; }
                if (type == 0xff) { ended = true; break; }
                if (filesystem->Read(shortLength, 2, handle) != 2) { ok = false; break; }
                unsigned length = shortLength[0] + (unsigned)shortLength[1] * 256;
                if (length == 65535 && filesystem->Read(&length, 4, handle) != 4) { ok = false; break; }
                if (length > (unsigned)size - filesystem->Tell(handle)) { ok = false; break; }
                if (type == GhDemo::PLAYLIST_BLOCK) {
                    if (found || length > GhDemo::MAX_PLAYLIST_BYTES) { ok = false; break; }
                    found = true; payload.EnsureCapacity(length);
                    ok = filesystem->Read(payload.Base(), length, handle) == (int)length;
                    payload.SeekPut(CUtlBuffer::SEEK_HEAD, length);
                } else filesystem->Seek(handle, length, FILESYSTEM_SEEK_CURRENT);
            }
            ok = ok && found && ended && filesystem->Tell(handle) == (unsigned)size;
        } else ok = false;
        filesystem->Close(handle);
        std::vector<GhDemo::PlaylistEntry> entries; float total = 0; bool incomplete = false;
        if (!ok || !GhDemo::DecodePlaylist((const unsigned char*)payload.Base(), payload.TellPut(), entries, total, incomplete)) {
            if(!look)Warning("[GH demos] Invalid playlist, or old report without a public playlist. Open old reports in the updated verifier.\n");
            return false;
        }
        if(requiredFirst && (entries.empty()||!GhViewer::FirstMember(requiredFirst,entries[0].file)))return false;
        if(look)return true;
        if(requiredFirst&&owned)*owned=true;
        if (incomplete) AppendUnlisted(entries);
        return StartEntries(entries, incomplete, file);
    }
    // The run folder's segment number and engine-split number of demos/<folder>/segmentNNN[_S].dem, as one key.
    static unsigned SegmentOrder(const char* file) {
        const char* leaf = strrchr(file, '/'); leaf = leaf ? leaf + 8 : file; // past "/segment"
        const unsigned segment = (unsigned)atoi(leaf);
        const char* split = strchr(leaf, '_');
        return segment * 10000u + (split ? (unsigned)atoi(split + 1) % 10000u : 1u);
    }
    // The demo segments that are in the run folder demos/<stem>/, in their order, as playlist entries without a
    // hash: nothing holds one for them, so they play unverified. A file that is no demo (a segment that never
    // opened) is left out.
    static void FolderSegments(const char* stem, std::vector<GhDemo::PlaylistEntry>& entries) {
        entries.clear();
        char pattern[200]; Q_snprintf(pattern, sizeof(pattern), "demos/%s/segment*.dem", stem);
        FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
        for (const char* name = filesystem->FindFirstEx(pattern, "DEFAULT_WRITE_PATH", &find);
            name && entries.size() < GH_DEMO_MAX_FILES; name = filesystem->FindNext(find)) {
            GhDemo::PlaylistEntry e = {};
            Q_snprintf(e.file, sizeof(e.file), "demos/%s/%s", stem, name); Q_strlower(e.file);
            if (!GhDemo::SafeFile(e.file)) continue;
            unsigned char header[1072]; // the native header: a demo at all, and its map
            FileHandle_t handle = filesystem->Open(e.file, "rb", "DEFAULT_WRITE_PATH");
            const bool demo = handle && filesystem->Read(header, sizeof(header), handle) == (int)sizeof(header)
                && !memcmp(header, "HL2DEMO\0", 8);
            if (handle) { e.size = filesystem->Size(handle); filesystem->Close(handle); }
            if (!demo) continue;
            header[536 + sizeof(e.map) - 1] = 0; // map name: after the two protocols, the server and the client name
            Q_strncpy(e.map, (const char*)header + 536, sizeof(e.map));
            if (!GhInput::SafeIdentifier(e.map, 31)) Q_strncpy(e.map, "unknown", sizeof(e.map));
            size_t at = entries.size(); entries.push_back(e);
            for (; at && SegmentOrder(entries[at - 1].file) > SegmentOrder(e.file); --at) entries[at] = entries[at - 1];
            entries[at] = e;
        }
        if (find != FILESYSTEM_INVALID_FIND_HANDLE) filesystem->FindClose(find);
    }
    // A run folder without a playlist: the run was never closed (the game was quit or it crashed mid-run), so
    // no list of its segments was written. Its segment files play in their order, unverified, and the run is
    // said to be incomplete. found: the folder holds demo segments at all.
    bool LoadFolder(const char* stem, bool* found) {
        *found = false;
        if(g_GhDemoRecorder.ReportPending()||engine->IsRecordingDemo())return false;
        std::vector<GhDemo::PlaylistEntry> entries;
        FolderSegments(stem, entries);
        if (entries.empty()) return false;
        *found = true;
        Warning("[GH demos] demos/%s has no playlist: its run was never closed (the game was quit or it crashed mid-run). "
            "Playing its %d segment file(s) in order, unverified. This run is INCOMPLETE; playback is not a verification verdict.\n",
            stem, (int)entries.size());
        char source[100]; Q_snprintf(source, sizeof(source), "the folder demos/%s", stem);
        return StartEntries(entries, false, source);
    }
    // A playlist marked incomplete lists only the segments that were closed and hashed. A run closed mid-run
    // leaves later ones in its folder (the one open at the quit): they follow the listed ones, unverified.
    static void AppendUnlisted(std::vector<GhDemo::PlaylistEntry>& entries) {
        char stem[65]; const char* first = entries[0].file + 6; // "demos/<stem>/segmentNNN.dem"
        const char* slash = strchr(first, '/');
        if (Q_strnicmp(entries[0].file, "demos/", 6) || !slash || (size_t)(slash - first) >= sizeof(stem)) return;
        memcpy(stem, first, slash - first); stem[slash - first] = 0;
        std::vector<GhDemo::PlaylistEntry> folder;
        FolderSegments(stem, folder);
        const unsigned last = SegmentOrder(entries.back().file);
        int added = 0;
        for (size_t i = 0; i < folder.size() && entries.size() < GH_DEMO_MAX_FILES; ++i)
            if (SegmentOrder(folder[i].file) > last) { entries.push_back(folder[i]); ++added; }
        if (added)
            Warning("[GH demos] %d more segment file(s) of demos/%s are not in its playlist (the run was never closed): "
                "they play after the listed ones, unverified.\n", added, stem);
    }
    bool StartEntries(std::vector<GhDemo::PlaylistEntry>& entries, bool incomplete, const char* file) {
        if (m_thread && !WorkerFinished()) {
            Warning("[GH demos] Previous hash check is stopping; try again shortly.\n"); return false;
        }
        Cancel(); ReapThread();
        g_GhDemoRdView.Reset();
        m_entries.swap(entries); m_active = true; m_end = NULL; m_endIndex = 0;
        m_last = Min(m_rangeLast, m_entries.size() - 1); m_index = Min(m_rangeFirst, m_last);
        m_rangeFirst = 0; m_rangeLast = (size_t)-1; // one SetRange for one load
        m_lockedFiles.assign(m_entries.size(), GH_PLAYBACK_INVALID_FILE);
        m_entryTicks.assign(m_entries.size(), -1);
        m_entryRecorded.assign(m_entries.size(), std::vector<Recorded>());
        if (!m_transition && enginevgui) m_transition = new CGhDemoTransition;
        SaveViewerSettings();
        // Hide only once for an explicit viewer start; never close UI the
        // viewer opens during a later automatic segment transition.
        Execute("gameui_hide;hideconsole");
        if (incomplete) Warning("[GH demos] This recording is marked incomplete; playback is not a verification verdict.\n");
        Msg("[GH demos] Playing %d segments from %s.\n", (int)m_entries.size(), file);
        return VerifyCurrent();
    }
    void Start(const char* requested) {
        const char* name = requested && requested[0] ? requested : gh_demo_name.GetString();
        ConVarRef playerName("gh_name", true);
        if (!name[0]) name = playerName.IsValid() ? playerName.GetString() : "Ghost";
        const char* save = gh_demo_save.GetString(); const char* map = gh_demo_map.GetString();
        if (!GhInput::SafeIdentifier(name, 40) || (save[0] && !GhInput::SafeIdentifier(save, 64))
            || (!save[0] && !GhInput::SafeIdentifier(map, 31))) {
            Warning("[GH demos] Name/map/save must be simple names without paths or command separators.\n"); return;
        }
        if (engine->IsRecordingDemo() && !g_GhDemoRecorder.ReportPending()) {
            Warning("[GH demos] A separate native recorder is active. Stop it first.\n"); return;
        }
        Cancel(); Q_strncpy(m_runName, name, sizeof(m_runName));
        m_pendingStart = true; m_deadline = Plat_FloatTime() + 10;
        Execute("gh_stop");
    }
    void Stop() {
        const bool recording = g_GhDemoRecorder.Active() || g_GhDemoRecorder.ReportPending();
        m_launchRun[0] = 0; Cancel();
        if (!recording && !m_restoreAutorecord) return; // only cancelled a playback
        char command[96];
        if (m_restoreAutorecord) {
            Q_snprintf(command, sizeof(command), "gh_autorecord %d; gh_run_name \"\"; gh_stop\n", m_previousAutorecord);
            m_restoreAutorecord = false;
        } else {
            Q_strncpy(command, "gh_run_name \"\"; gh_stop\n", sizeof(command));
        }
        Execute(command);
    }
    void Speed(float value) {
        if(engine->IsPlayingDemo()&&!m_restoreSpeed)SaveViewerSettings();
        m_scale.Request(value);
        if (!engine->IsPlayingDemo()) return;
        if (m_creepScale > 0) { m_creepScale = m_scale.Requested(); return; } // a creep is on: it hands this speed back
        char command[64]; Q_snprintf(command, sizeof(command), "demo_timescale %.4f", m_scale.Requested()); Execute(command);
    }
    void Pause(bool value) { m_paused = value; if (engine->IsPlayingDemo()) Execute(value ? "demo_pause" : "demo_resume"); }
    // The viewer bar's moves. The engine goes back in a demo by loading it again, and in a playlist that stop
    // would read as the segment's end: there a tick behind, or another segment, is that segment played from its
    // start (like a step), then the engine's own skip forward. Skipping runs while paused too.
    // A skip between two ticks of a demo that has been on the screen for a moment is exact. One that starts with
    // the demo lands late (measured: 4 to 9 ticks; the frames after a load run several ticks at once). So a seek
    // that loads the demo goes in two: a paused skip to a little before the tick (Coarse), then, once that has
    // been on the screen for a moment, the exact one (SettleSeek).
    void GotoTick(int tick) {
        char command[64]; Q_snprintf(command, sizeof(command), "demo_gototick %d 0 %d", tick > 0 ? tick : 0, m_paused ? 1 : 0);
        Execute(command); m_seekUntil = Plat_FloatTime() + 0.25;
    }
    void Seek(size_t index, int tick) { // a negative tick is counted from the segment's end
        // A plain demo is loading for a seek: this one takes its place (a skip now would land in the load).
        if (!m_active && (m_seekStage == SEEK_LOAD || m_seekStage == SEEK_START)) { m_seekTick = tick > 0 ? tick : 0; return; }
        const bool held = m_seekStage == SEEK_SETTLE && !m_paused; // paused for a seek that this one replaces
        m_seekStage = SEEK_NONE;
        if (!m_active) {
            if (!engine->IsPlayingDemo()) return;
            if (tick < engine->GetDemoPlaybackTick() && m_plainDemo[0]) {
                // Back in a plain demo: its own playdemo again. (The engine's way, a skip to a tick behind, loads
                // the demo too, and leaves the view some ticks behind the tick it reports.)
                char command[MAX_PATH + 16]; Q_snprintf(command, sizeof(command), "playdemo \"%s\"", m_plainDemo);
                m_plainScale = ObservedScale();
                Execute(command);
                m_seekTick = tick > 0 ? tick : 0; m_seekStage = SEEK_LOAD; m_seekSince = Plat_FloatTime();
                return;
            }
            GotoTick(tick); if (held) Execute("demo_resume");
            return;
        }
        if (index > m_last) index = m_last;
        const bool playing = engine->IsPlayingDemo() && m_waiting && m_started && m_controlsApplied && !m_stopObserved && !m_navigation.Pending();
        if (playing && index == m_index && tick >= engine->GetDemoPlaybackTick()) { GotoTick(tick); if (held) Execute("demo_resume"); return; }
        if (!m_navigation.Go((int)index, (int)m_entries.size())) return;
        m_seekTick = tick; if (tick) m_seekStage = SEEK_START;
        Leave();
    }
    void StepTick(int direction) { // one tick on or back, and the demo stays paused there
        if (!engine->IsPlayingDemo() || Seeking()) return;
        const int tick = engine->GetDemoPlaybackTick();
        if (direction > 0) { if (tick + 1 < engine->GetDemoPlaybackTotalTicks()) { m_paused = true; Creep(tick + 1); } return; }
        if (tick <= 0) return;
        m_paused = true; Seek(m_index, tick - 1);
    }
    // The exact tick, for a paused seek. A skip lands on its tick or on the one after (a frame runs whole), so
    // the last ticks are played, slowly, and the pause falls on the tick itself (SettleSeek).
    void Creep(int tick) {
        // m_creepScale stays: a creep right after one starts before that one's speed has gone back.
        m_seekStage = SEEK_CREEP; m_seekTick = tick; m_seekFrames = 0;
        m_seekLast = -1; m_seekSeen = m_seekSince = Plat_FloatTime();
    }
    void Coarse(int tick) {
        const int coarse = tick > 32 ? tick - 32 : 0;
        if (coarse > 0) { char command[64]; Q_snprintf(command, sizeof(command), "demo_gototick %d 0 1", coarse); Execute(command); }
        else Execute("demo_pause");
        m_seekStage = SEEK_SETTLE; m_seekTick = tick; m_seekCoarse = coarse;
        m_seekFrames = 0; m_seekLast = 0x7fffffff; m_seekSeen = m_seekSince = m_seekBegan = Plat_FloatTime(); m_seekStall = 0;
    }
    void SettleSeek() {
        const double now = Plat_FloatTime();
        if (m_seekStage != SEEK_CREEP && m_creepScale > 0) { // a creep is over, or was cut short: its speed goes back
            char command[64]; Q_snprintf(command, sizeof(command), "demo_timescale %.4f", m_creepScale); Execute(command);
            m_creepScale = 0;
        }
        if (m_seekStage == SEEK_CREEP) {
            if (!engine->IsPlayingDemo()) { m_seekStage = SEEK_NONE; return; }
            if (now < m_seekUntil) return; // the skip before it is on its way
            const int tick = engine->GetDemoPlaybackTick();
            if (tick >= m_seekTick || now > m_seekSince + 5) { // there (or it never came)
                if (m_paused) Execute("demo_pause");
                m_seekStage = SEEK_NONE; return;
            }
            const bool moved = tick != m_seekLast;
            if (moved) { m_seekLast = tick; m_seekSeen = now; }
            if (!m_seekFrames++) { // its first frame
                if (m_creepScale <= 0) { m_creepScale = ObservedScale(); Execute("demo_timescale 0.05"); }
                Execute("demo_resume");
            }
            else if (!moved && now - m_seekSeen > 0.5) { Execute("demo_resume"); m_seekSeen = now; } // the skip's own pause came after the resume
            return;
        }
        if (!m_active && (m_seekStage == SEEK_LOAD || m_seekStage == SEEK_START)) { // a plain demo, loading for a seek back
            if (!engine->IsPlayingDemo()) { if (now > m_seekSince + 10) m_seekStage = SEEK_NONE; return; } // it never played
            if (m_seekStage == SEEK_LOAD || !engine->IsInGame() || engine->IsDrawingLoadingImage()) return;
            // It plays: the speed and the pause the viewer had, as a playlist's segment gets them.
            m_seekStage = SEEK_NONE;
            if (m_seekTick > 0) Coarse(Min(m_seekTick, Max(engine->GetDemoPlaybackTotalTicks() - 1, 0)));
            if (fabs(m_plainScale - 1.0f) > 0.001f) Speed(m_plainScale);
            if (m_paused) Execute("demo_pause");
            return;
        }
        if (m_seekStage != SEEK_SETTLE) return;
        if (!engine->IsPlayingDemo()) { m_seekStage = SEEK_NONE; return; } // the demo ended under the seek
        const int tick = engine->GetDemoPlaybackTick();
        // On the screen: in the game, at or past the first skip, and no load since the frame before (a load is
        // one long frame, and the tick falls back with it).
        const bool there = engine->IsInGame() && !engine->IsDrawingLoadingImage() && tick >= m_seekCoarse && tick >= m_seekLast && now - m_seekSeen < 0.25;
        const bool moved = tick != m_seekLast;
        m_seekLast = tick; m_seekSeen = now;
        if (!there) {
            m_seekFrames = 0; m_seekSince = now;
            // Stuck short of the skip (someone else's pause or skip came in between): the seek lets go. Frames
            // as well as seconds, since a load is seconds in one frame.
            if (moved) { m_seekStall = 0; m_seekBegan = now; }
            else if (++m_seekStall > 300 && now - m_seekBegan > 5) { m_seekStage = SEEK_NONE; if (!m_paused) Execute("demo_resume"); }
            return;
        }
        if (++m_seekFrames < 8 || now - m_seekSince < 0.3) return;
        if (!m_paused) { m_seekStage = SEEK_NONE; if (tick < m_seekTick) GotoTick(m_seekTick); Execute("demo_resume"); return; }
        if (tick < m_seekTick - 2) {
            char command[64]; Q_snprintf(command, sizeof(command), "demo_gototick %d 0 1", m_seekTick - 2); Execute(command);
            m_seekUntil = now + 0.25;
        }
        Creep(m_seekTick);
    }
    void Step(int direction) {
        if (!m_active) return;
        if(!m_navigation.Request((int)m_index,direction,(int)m_entries.size()))return;
        m_seekStage=SEEK_NONE; Leave();
    }
    // Leaves the playing segment for the one navigation holds: a step, or the viewer bar's seek.
    void Leave() {
        // A playdemo of the current segment that is still queued would start
        // after this step, be stopped by the next one, and count as the end of
        // the segment then playing (demos M4): drop every queued viewer command.
        m_gate.Cancel();
        // A fresh mid-run view of the chain and the recorded HUD clock. What was
        // already found - bad records, gaps, detections - stays (demos M1).
        g_GhDemoRdView.Reanchor();
        m_stopObserved=false; m_presentation.Clear();
        if(engine->IsPlayingDemo())Execute("stopdemo"); else RestoreWorld(false);
        if (m_transition) m_transition->Hold(true); // a step: a new transition
    }
    void Update() {
        if (!ThreadInMainThread()) return;
        SettleSeek();
        if (m_launchRun[0] && m_menuSeen && !engine->IsDrawingLoadingImage() &&
            (engine->IsInGame() || Plat_FloatTime() > m_launchAt + 10)) {
            char run[MAX_PATH]; Q_strncpy(run, m_launchRun, sizeof(run)); m_launchRun[0] = 0; Load(run);
        }
        if(m_active) {
            const unsigned generation=(unsigned)GhPbLoad(&m_segmentGeneration);
            const unsigned world=(unsigned)GhPbLoad(&m_readyGeneration);
            // Without a decoded recorded usercmd the hold still ends after about
            // a second of this segment's rendered world (demos M5).
            // The engine's opening view sweep (prediction.cpp) is not the segment's view yet.
            m_presentation.Observe(GhViewer::PresentationReady(generation,
                (unsigned)GhPbLoad(&m_hudResetGeneration),(unsigned)GhPbLoad(&m_inputGeneration),
                (unsigned)GhPbLoad(&m_hudPaintGeneration),world)&&!GhDemoViewSettling(),generation&&world==generation,Plat_FloatTime());
        }
        if(m_active)ApplyAlignment();
        if(m_transition)m_transition->OwnerFrame(m_active&&m_presentation.Ready()&&engine->IsInGame()&&
            engine->IsPlayingDemo()&&!engine->IsDrawingLoadingImage());
        if (m_pendingStart) {
            if (Plat_FloatTime() > m_deadline) { m_pendingStart = false; Warning("[GH demos] Previous recording did not finalize.\n"); }
            else if (!g_GhDemoRecorder.ReportPending() && !engine->IsRecordingDemo()) {
                m_pendingStart = false; m_waitingJoin = true; m_leaveFirst = engine->IsInGame();
                m_deadline = Plat_FloatTime() + 60;
                char command[256];
                const char* save = gh_demo_save.GetString();
                const char* map = gh_demo_map.GetString();
                // The shared config also carries the start save's name into a game
                // whose save folder has none (a fresh episode): start the map then.
                if (save[0] && GhInput::SafeIdentifier(save, 64)) {
                    char saveFile[MAX_PATH];
                    Q_snprintf(saveFile, sizeof(saveFile), "save/%s", save);
                    Q_DefaultExtension(saveFile, ".sav", sizeof(saveFile));
                    if (!filesystem->FileExists(saveFile, "MOD")) {
                        Warning("[GH demos] No save %s in this game; starting the map instead.\n", saveFile);
                        save = "";
                    }
                }
                if (GhRun_StartsAtStartPoint(map)) map = GhDemoFirstMapOfThisGame();
                if (!save[0] && GhInput::SafeIdentifier(map, 31)) {
                    char mapFile[MAX_PATH];
                    Q_snprintf(mapFile, sizeof(mapFile), "maps/%s.bsp", map);
                    if (!filesystem->FileExists(mapFile, "GAME")) {
                        Warning("[GH demos] No map %s in this game; starting its first map instead.\n", mapFile);
                        map = GhDemoFirstMapOfThisGame();
                    }
                }
                if ((save[0] && !GhInput::SafeIdentifier(save, 64)) || (!save[0] && !GhInput::SafeIdentifier(map, 31))) {
                    m_waitingJoin = false; Warning("[GH demos] Invalid map/save setting.\n"); return;
                }
                // Session-only settings: the run name goes to gh_run_name (not
                // archived), never into the player's gh_name; gh_autorecord is
                // restored by gh_demo_stop.
                ConVarRef autorecord("gh_autorecord", true);
                if (!m_restoreAutorecord && autorecord.IsValid()) {
                    m_previousAutorecord = autorecord.GetInt();
                    m_restoreAutorecord = true;
                }
                Q_snprintf(command, sizeof(command), "gh_run_name %s; gh_autorecord 1; %s %s\n",
                    m_runName, save[0] ? "load" : "map", save[0] ? save : map);
                Execute(command);
            }
        }
        if (m_waitingJoin) {
            if (!engine->IsInGame()) m_leaveFirst = false;
            if (Plat_FloatTime() > m_deadline) { m_waitingJoin = false; Warning("[GH demos] Map/save did not load.\n"); }
            else if (!m_leaveFirst && engine->IsInGame() && !engine->IsPlayingDemo()) {
                m_waitingJoin = false;
                // A game's first map uses its official run-start point
                // (logic_start_train, the episode points of gh_run_triggers.h).
                char mapName[32]; V_FileBase(engine->GetLevelName(), mapName, sizeof(mapName));
                if (!GhRun_StartsAtStartPoint(mapName)) engine->ServerCmd("_gh_demo_begin\n");
                Msg("[GH demos] Session ready; save/load recording remains armed.\n");
            }
        }
        if (m_thread && WorkerFinished()) {
            ReapThread();
            if (m_active) {
                if (!m_verified) { Warning("[GH demos] %s\n", m_error); End(m_checkCode, m_checkIndex); Cancel(false); return; }
            }
        }
        if (!m_active) return;
        // The viewer started a game of their own through a command that is not
        // hooked (connect, map_background, startdemos...) after a segment had
        // played: that game is theirs now; never replace it with the next
        // segment (demos M2, the check from before the add-on). Between our own
        // segments the engine is disconnected, never in game.
        if(engine->IsPlayingDemo())m_playedAny=true;
        else if(m_playedAny&&engine->IsInGame()) {
            Msg("[GH demos] Playback stopped: a game was loaded.\n");
            Cancel(false);
            return;
        }
        if(m_navigation.Pending()) {
            if(!m_navigation.Ready(engine->IsPlayingDemo(),m_stopObserved))return;
            m_index=(size_t)m_navigation.Take();m_stopObserved=false;
            m_waiting=m_started=false;VerifyCurrent();
            return;
        }
        if (!m_waiting) { VerifyCurrent(); return; }
        if (engine->IsPlayingDemo()&&!m_stopObserved) {
            m_started = true;
            if (!m_controlsApplied && engine->IsInGame()) {
                if (m_seekStage == SEEK_START) { // the viewer bar's seek into this segment
                    const int total = engine->GetDemoPlaybackTotalTicks();
                    const int tick = m_seekTick < 0 ? total + m_seekTick : Min(m_seekTick, Max(total - 1, 0));
                    m_seekStage = SEEK_NONE; if (tick > 0) Coarse(tick);
                }
                Speed(m_scale.Requested()); if (m_paused) Execute("demo_pause"); m_controlsApplied = true;
                // Verify and lock the next file while this one is playing.
                // No file hashing or directory scan at the transition itself.
                if (!m_thread && m_index < m_last) VerifyIndex(m_index + 1);
            }
            return;
        }
        if (!m_started) {
            if (Plat_FloatTime() > m_deadline) { Warning("[GH demos] Native playback did not start.\n"); End("DEMO_FAILED", m_index); Cancel(false); }
            return;
        }
        m_waiting = m_started = m_stopObserved = false;
        if (++m_index > m_last) { Msg("[GH demos] Run playback complete.\n"); End("COMPLETE", m_index - 1); Cancel(false); return; }
        VerifyCurrent();
    }
private:
    // A .run whose public block holds a non-empty playlist: one with demos.
    static bool RunHasPlaylist(const char* file) {
        FileHandle_t handle = filesystem->Open(file, "rb", "MOD");
        if (!handle) return false;
        const int size = filesystem->Size(handle);
        unsigned char first = 0;
        bool ok = size >= 12 && size <= 256 * 1024 * 1024 && filesystem->Read(&first, 1, handle) == 1 && first == 0xaf;
        std::vector<unsigned char> bytes;
        if (ok) { filesystem->Seek(handle, 0, FILESYSTEM_SEEK_HEAD); CGhDemoRunReader reader(handle); ok = GhViewer::ExtractRunPlaylist(reader, bytes); }
        filesystem->Close(handle);
        std::vector<GhDemo::PlaylistEntry> entries; float total = 0; bool incomplete = false;
        return ok && !bytes.empty() && GhDemo::DecodePlaylist(&bytes[0], bytes.size(), entries, total, incomplete) && !entries.empty();
    }
    struct RunName { long number; char file[180]; };
    struct RunWithDemos {
        const std::vector<RunName>* runs;
        bool operator()(int i) { return RunHasPlaylist((*runs)[i].file); }
    };
    // The newest runs/<base>_NNN.run (by GhostUtils::generateFileName's number)
    // that has demos; newer runs recorded without a demo session are passed
    // over, and said so. found: how many runs of <base> exist at all.
    static bool NewestRun(const char* base, char* out, size_t capacity, int* found) {
        out[0] = 0; *found = 0;
        if (!GhInput::SafeIdentifier(base, 149)) return false;
        // The file name generateFileName wrote: con -> _con (same buffer size, same cut).
        char key[128];
        GhDemoPath::RunKey(base, key, sizeof(key));
        std::vector<RunName> runs; std::vector<long> numbers;
        FileFindHandle_t find = FILESYSTEM_INVALID_FIND_HANDLE;
        for (const char* name = filesystem->FindFirstEx("runs/*.run", "MOD", &find); name && runs.size() < 4096; name = filesystem->FindNext(find)) {
            RunName run; run.number = GhViewer::RunNumber(name, key);
            if (run.number < 0 || Q_strlen(name) + 5 >= (int)sizeof(run.file)) continue;
            Q_snprintf(run.file, sizeof(run.file), "runs/%s", name);
            runs.push_back(run); numbers.push_back(run.number);
        }
        if (find != FILESYSTEM_INVALID_FIND_HANDLE) filesystem->FindClose(find);
        *found = (int)runs.size();
        if (runs.empty()) return false;
        long newest = numbers[0];
        for (size_t i = 1; i < numbers.size(); ++i) if (numbers[i] > newest) newest = numbers[i];
        RunWithDemos usable = { &runs };
        const int pick = GhViewer::NewestUsable(&numbers[0], (int)numbers.size(), 32, usable);
        if (pick < 0) return false;
        if (runs[pick].number == newest) Msg("[GH demos] Playing the newest run of %s: %s.\n", base, runs[pick].file);
        else Msg("[GH demos] The newest runs of %s have no demos; playing %s, the newest one that has.\n", base, runs[pick].file);
        Q_strncpy(out, runs[pick].file, (int)capacity);
        return true;
    }
    float ObservedScale() const {
        if (m_creepScale > 0) return m_creepScale; // a creep's slow speed is its own, not the viewer's
        const float value=engine->GetDemoPlaybackTimeScale();
        return GhInput::SaneNumber(value,10000.0f)&&value>0?value:1.0f;
    }
    void NoteAppliedScale(const CCommand& command) {
        if(m_restoreSpeed&&!m_restoringScale&&engine->IsPlayingDemo()&&command.ArgC()==2&&
            !Q_stricmp(command.Arg(0),"demo_timescale"))m_scale.Applied(ObservedScale());
    }
    void SaveViewerSettings() {
        if(!m_restoreSpeed) { m_scale.Begin(ObservedScale());m_restoreSpeed=true; }
        // Only a playlist owns engine_no_focus_sleep: Cancel restores it. A raw
        // playdemo has nothing that would restore it at its end (demos M3).
        if(!m_active)return;
        ConVarRef sleep("engine_no_focus_sleep",true);
        if(sleep.IsValid()&&!m_restoreFocusSleep) {
            Q_strncpy(m_previousFocusSleep,sleep.GetString(),sizeof(m_previousFocusSleep));
            sleep.SetValue(0);m_restoreFocusSleep=true;
        }
    }
    void RestoreViewerSettings() {
        const bool restoreScale=m_scale.Cancel(ObservedScale());
        m_restoreSpeed=false;
        if(restoreScale)Execute("_restore_demo_scale");
        ConVarRef sleep("engine_no_focus_sleep",true);
        if(m_restoreFocusSleep&&sleep.IsValid()&&sleep.GetInt()==0)sleep.SetValue(m_previousFocusSleep);
        m_restoreFocusSleep=false;
    }
    // A demo runs its recorded console commands on the viewer's game. The shipped d3_citadel_05 and d3_breen_01
    // fast-forward their rides: "sv_cheats 1" and "host_timescale 10" at a ride's start, both back at its end. A
    // viewer who left a ride halfway (a seek, a step, a stop) never played that end, and both stayed: on the
    // segment gone to, and on the viewer's own game afterwards. So what the viewer had when a demo began comes
    // back when the viewer leaves a demo. A segment that ends by itself hands its values to the next one, as the
    // recording did; a seek into a ride gets them from the commands the skip runs.
    void HoldWorld() {
        ConVarRef cheats("sv_cheats"), scale("host_timescale");
        if (m_worldHeld || !cheats.IsValid() || !scale.IsValid()) return;
        m_worldCheats = cheats.GetBool(); m_worldScale = scale.GetFloat(); m_worldHeld = true;
    }
    void RestoreWorld(bool end) { // end: the playback is over, the next demo holds anew
        if (!m_worldHeld) return;
        m_worldHeld = !end;
        ConVarRef cheats("sv_cheats"), scale("host_timescale");
        if (scale.GetFloat() != m_worldScale) scale.SetValue(m_worldScale);
        if (cheats.GetBool() != m_worldCheats) cheats.SetValue(m_worldCheats);
    }
    void RestoreRollback() {
        if (!m_restoreRollback) return;
        ConVarRef rollback("demo_legacy_rollback", true);
        if (rollback.IsValid()&&rollback.GetInt()==0) rollback.SetValue(m_previousRollback);
        m_restoreRollback = false;
    }
    bool WorkerFinished() {
#ifdef WIN32
        return m_thread && ThreadWaitForObject((HANDLE)m_thread, true, 0) == WAIT_OBJECT_0;
#else
        return m_thread && GhPbLoad(&m_threadDone) != 0;
#endif
    }
    void ReapThread() {
        if (!m_thread) return;
#ifndef WIN32
        ThreadJoin(m_thread);
#endif
        ReleaseThreadHandle(m_thread); m_thread = NULL;
        GhPbExch(&m_threadDone, 0);
        if (m_checkedFile != GH_PLAYBACK_INVALID_FILE) {
            if (m_active && m_verified && !GhPbLoad(&m_cancel)) {
                m_lockedFiles[m_checkIndex] = m_checkedFile;
                m_entryTicks[m_checkIndex] = m_checkTicks;
                m_entryRecorded[m_checkIndex] = m_checkRecorded;
            }
            else GhPbCloseFile(m_checkedFile);
            m_checkedFile = GH_PLAYBACK_INVALID_FILE;
        }
    }
    void ApplyAlignment() {
        if (!gh_demo_align_view.GetBool()) { RestoreRollback(); return; }
        if (!m_restoreRollback) {
            ConVarRef rollback("demo_legacy_rollback", true);
            if (rollback.IsValid()) {
                if (!m_restoreRollback) {
                    Q_strncpy(m_previousRollback, rollback.GetString(), sizeof(m_previousRollback));
                    m_restoreRollback = true;
                }
                rollback.SetValue(0);
            }
        }
    }
    void PlayCurrent() {
        ApplyAlignment();
        GhPbInc(&m_segmentGeneration);GhPbExch(&m_readyGeneration,0);
        GhPbExch(&m_hudResetGeneration,0);GhPbExch(&m_hudPaintGeneration,0);GhPbExch(&m_inputGeneration,0);
        m_presentation.Clear();m_stopObserved=false;
        m_waiting = true; m_started = false; m_controlsApplied = false; m_deadline = Plat_FloatTime() + 60;
        if (m_transition) m_transition->Hold(false);
        char command[192]; Q_snprintf(command, sizeof(command), "playdemo %s\n", m_entries[m_index].file);
        Msg("[GH demos] Segment %d/%d: %s\n", (int)m_index + 1, (int)m_entries.size(), m_entries[m_index].file);
        Execute(command);
    }
    bool VerifyCurrent() {
        // Save/load spam leaves one-tick segments; each would cost a full map
        // load to show nothing. They were verified like every other segment.
        while (gh_demo_skip_empty.GetBool() && m_lockedFiles[m_index] != GH_PLAYBACK_INVALID_FILE &&
            m_entryTicks[m_index] >= 0 && m_entryTicks[m_index] <= 1 && m_index < m_last) {
            DevMsg("[GH demos] Skipping empty segment %s.\n", m_entries[m_index].file);
            g_GhDemoRdView.SegmentsSkipped();
            ++m_index; m_seekStage = SEEK_NONE; // a seek's tick was the skipped segment's
        }
        if (m_lockedFiles[m_index] != GH_PLAYBACK_INVALID_FILE) {
#ifndef WIN32
            if (!HeldFileIsPath(m_index)) {
                Warning("[GH demos] Segment changed after its check: %s\n", m_entries[m_index].file);
                End("SEGMENT_CHANGED", m_index); Cancel(false); return false;
            }
#endif
            PlayCurrent(); return true;
        }
        if (m_thread) return true;
        return VerifyIndex(m_index);
    }
#ifndef WIN32
    // open(O_RDONLY) locks nothing here: the checked file is the held descriptor, and the name may be another
    // file by the time the engine opens it. Asked right before playdemo.
    // shortcut: a swap between this look and the engine's own open is not seen; needs the engine to play a
    // descriptor, which it cannot.
    bool HeldFileIsPath(size_t index) {
        char path[MAX_PATH]; struct stat held, now;
        return filesystem->RelativePathToFullPath(m_entries[index].file, "DEFAULT_WRITE_PATH", path, sizeof(path))
            && fstat(m_lockedFiles[index], &held) == 0 && stat(path, &now) == 0
            && held.st_dev == now.st_dev && held.st_ino == now.st_ino && held.st_size == now.st_size
            && held.st_mtim.tv_sec == now.st_mtim.tv_sec && held.st_mtim.tv_nsec == now.st_mtim.tv_nsec;
    }
#endif
    bool VerifyIndex(size_t index) {
        if (m_thread || m_lockedFiles[index] != GH_PLAYBACK_INVALID_FILE) return true;
        m_checkIndex = index; m_check = m_entries[index]; m_verified = false;
        m_checkedFile = GH_PLAYBACK_INVALID_FILE;
        m_checkTicks = -1; m_checkCode = "SEGMENT_CHANGED";
        Q_strncpy(m_error, "Demo verification failed.", sizeof(m_error));
        if (!filesystem->RelativePathToFullPath(m_check.file, "DEFAULT_WRITE_PATH", m_path, sizeof(m_path))) {
            Warning("[GH demos] Missing segment: %s\n", m_check.file); End("SEGMENT_MISSING", index); Cancel(false); return false;
        }
        GhPbExch(&m_cancel, 0);
        GhPbExch(&m_threadDone, 0);
        m_allowCommands = gh_demo_allow_commands.GetBool();
        m_thread = CreateSimpleThread(VerifyWorker, this);
        if (!m_thread) { Warning("[GH demos] Cannot start hash worker.\n"); End("INTERNAL", index); Cancel(false); return false; }
#ifdef WIN32
        SetThreadPriority((HANDLE)m_thread, THREAD_PRIORITY_BELOW_NORMAL);
#endif
        return true;
    }
    static unsigned VerifyWorker(void* data) {
        CGhDemoPlayback* self = (CGhDemoPlayback*)data;
#ifdef WIN32
        HANDLE file = CreateFileA(self->m_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        if (file == INVALID_HANDLE_VALUE && (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND))
            self->m_checkCode = "SEGMENT_MISSING";
        HCRYPTPROV provider = 0; HCRYPTHASH hash = 0;
        unsigned char header[1072], footer[6]; DWORD read = 0; LARGE_INTEGER size = {}, tail;
        bool ok = file != INVALID_HANDLE_VALUE && GetFileSizeEx(file, &size) && size.QuadPart >= 0 && (uint64_t)size.QuadPart == self->m_check.size
            && ReadFile(file, header, sizeof(header), &read, NULL) && read == sizeof(header)
            && !memcmp(header, "HL2DEMO\0", 8) && (header[8] == 3 || header[8] == 4);
        if (ok) memcpy(&self->m_checkTicks, header + 1060, sizeof(self->m_checkTicks));
        if (ok) {
            tail.QuadPart = -6;
            ok = SetFilePointerEx(file, tail, NULL, FILE_END) && ReadFile(file, footer, 6, &read, NULL) && read == 6
                && GhDemo::NativeFooter(footer, 6, header + 1060, header[8]);
        }
        if (ok) {
            tail.QuadPart = 0;
            ok = SetFilePointerEx(file, tail, NULL, FILE_BEGIN) && CryptAcquireContextA(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)
                && CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash);
            unsigned char buffer[65536];
            while (ok && !GhPbLoad(&self->m_cancel)) {
                if (!ReadFile(file, buffer, sizeof(buffer), &read, NULL)) { ok = false; break; }
                if (!read) break;
                ok = CryptHashData(hash, buffer, read, 0) != 0;
            }
            unsigned char digest[32]; DWORD length = sizeof(digest); char text[65] = {};
            ok = ok && !GhPbLoad(&self->m_cancel) && CryptGetHashParam(hash, HP_HASHVAL, digest, &length, 0);
            if (ok) {
                for (int i = 0; i < 32; ++i) Q_snprintf(text + i * 2, 3, "%02x", digest[i]);
                // A run folder played without its playlist (LoadFolder) has no hash to hold a segment to.
                ok = !self->m_check.sha256[0] || !Q_stricmp(text, self->m_check.sha256);
            }
        }
        if (hash) CryptDestroyHash(hash);
        if (provider) CryptReleaseContext(provider, 0);
        const long long fileSize = size.QuadPart;
#else
        int file = open(self->m_path, O_RDONLY);
        if (file < 0 && (errno == ENOENT || errno == ENOTDIR))
            self->m_checkCode = "SEGMENT_MISSING";
        unsigned char header[1072], footer[6];
        struct stat st;
        long long fileSize = (file >= 0 && fstat(file, &st) == 0 && st.st_size >= 0) ? (long long)st.st_size : -1;
        auto readExact = [](int fd, void* dst, size_t n) -> bool {
            size_t done = 0;
            while (done < n) {
                ssize_t r = read(fd, (unsigned char*)dst + done, n - done);
                if (r <= 0) return false;
                done += (size_t)r;
            }
            return true;
        };
        bool ok = file >= 0 && fileSize >= 0 && (uint64_t)fileSize == self->m_check.size
            && readExact(file, header, sizeof(header))
            && !memcmp(header, "HL2DEMO\0", 8) && (header[8] == 3 || header[8] == 4);
        if (ok) memcpy(&self->m_checkTicks, header + 1060, sizeof(self->m_checkTicks));
        if (ok) {
            ok = lseek(file, -6, SEEK_END) >= 0 && readExact(file, footer, 6)
                && GhDemo::NativeFooter(footer, 6, header + 1060, header[8]);
        }
        if (ok) {
            ok = lseek(file, 0, SEEK_SET) == 0;
            GhCrypto::Sha256 sha;
            unsigned char buffer[65536];
            while (ok && !GhPbLoad(&self->m_cancel)) {
                ssize_t r = read(file, buffer, sizeof(buffer));
                if (r < 0) { ok = false; break; }
                if (r == 0) break;
                sha.Update(buffer, (size_t)r);
            }
            if (ok && !GhPbLoad(&self->m_cancel)) {
                unsigned char digest[32]; char text[65] = {};
                sha.Final(digest);
                for (int i = 0; i < 32; ++i) Q_snprintf(text + i * 2, 3, "%02x", digest[i]);
                // A run folder played without its playlist (LoadFolder) has no hash to hold a segment to.
                ok = !self->m_check.sha256[0] || !Q_stricmp(text, self->m_check.sha256);
            } else {
                ok = false;
            }
        }
#endif
        bool unsafe = false;
        if (ok && !GhPbLoad(&self->m_cancel)) {
            char offender[128] = "";
            self->m_checkRecorded.clear(); // the worker's until it is reaped (ReapThread)
            if (!ScanCommands(file, fileSize, header[8], offender, sizeof(offender), &self->m_checkRecorded)) {
                ok = false; self->m_checkCode = "SEGMENT_MALFORMED";
                Q_snprintf(self->m_error, sizeof(self->m_error), "Segment %s has malformed frames", self->m_check.file);
            } else if (offender[0] && !self->m_allowCommands) {
                ok = false; unsafe = true; self->m_checkCode = "SEGMENT_UNSAFE";
                Q_snprintf(self->m_error, sizeof(self->m_error),
                    "Segment %s would run '%s' on your game; set gh_demo_allow_commands 1 to play it anyway",
                    self->m_check.file, offender);
            }
        }
        // Keep successful files open until cancellation/completion. On Windows the handle denies writers, so
        // prefetch does not permit a file to change between SHA and playdemo; elsewhere nothing is locked and
        // VerifyCurrent compares the held file with the path before playdemo (HeldFileIsPath).
        if (ok) self->m_checkedFile = file;
        else if (file != GH_PLAYBACK_INVALID_FILE) GhPbCloseFile(file);
        self->m_verified = ok;
        if (!ok && !unsafe && !Q_strstr(self->m_error, "malformed"))
            Q_snprintf(self->m_error, sizeof(self->m_error), "Missing, changed or invalid segment: %s", self->m_check.file);
        GhPbExch(&self->m_threadDone, 1);
        return 0;
    }

    // A recorded command that ends the viewer's game or session. Playback never runs one (RecordedCommand), in
    // any way of playing a demo, so it is no reason to refuse a segment either.
    // The scan keeps at most kRecordedMax of them; a demo with more gets one more entry, "*": every one of them.
    enum { kRecordedMax = 64 };
    struct Recorded { int tick; char name[12]; bool done; };
    static bool EndsSession(const char* name) {
        return !Q_stricmp(name, "quit") || !Q_stricmp(name, "exit") || !Q_stricmp(name, "disconnect");
    }
    // The demo's own file, scanned before it plays (not a playlist's segment: its hash worker scans that): the
    // commands it recorded that end a session go to recorded, the first one playback must not run to offender.
    // False when the file cannot be read as a demo.
    static bool ScanRaw(const char* demo, char* offender, size_t offenderSize, std::vector<Recorded>* recorded) {
        offender[0] = 0;
        char name[MAX_PATH], path[MAX_PATH];
        Q_strncpy(name, demo ? demo : "", sizeof(name));
        if (!name[0]) return false;
        Q_DefaultExtension(name, ".dem", sizeof(name));
        // Every search path, as the engine opens a demo (no path id).
        if (!filesystem->RelativePathToFullPath(name, NULL, path, sizeof(path))) return false;
#ifdef WIN32
        GhPlaybackFile file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
        LARGE_INTEGER bytes = {};
        const long long size = file != GH_PLAYBACK_INVALID_FILE && GetFileSizeEx(file, &bytes) ? bytes.QuadPart : -1;
#else
        GhPlaybackFile file = open(path, O_RDONLY);
        struct stat st;
        const long long size = file >= 0 && fstat(file, &st) == 0 ? (long long)st.st_size : -1;
#endif
        if (file == GH_PLAYBACK_INVALID_FILE) return false;
        unsigned char header[1072];
        const bool ok = size >= 0 && ScanReadExact(file, header, sizeof(header))
            && !memcmp(header, "HL2DEMO\0", 8) && (header[8] == 3 || header[8] == 4)
            && ScanCommands(file, size, header[8], offender, offenderSize, recorded);
        GhPbCloseFile(file);
        return ok;
    }
    // A plain playdemo, timedemo or timedemoquit gets the check a playlist's segment gets (VerifyWorker), before the engine
    // starts it: a demo whose recorded commands would change binds, aliases or configs, load something or leave
    // the game - or whose commands cannot be read - is not played. gh_demo_allow_commands 1 plays it anyway.
    static bool RawRefused(const char* demo) {
        if (gh_demo_allow_commands.GetBool()) return false;
        char offender[128]; std::vector<Recorded> recorded;
        const bool read = ScanRaw(demo, offender, sizeof(offender), &recorded);
        if (read && !offender[0]) return false;
        if (read) Warning("[GH demos] %s would run '%s' on your game; set gh_demo_allow_commands 1 to play it anyway.\n", demo, offender);
        else Warning("[GH demos] %s cannot be read as a demo, so what it would run on your game is not known: not played. "
            "Set gh_demo_allow_commands 1 to play it anyway.\n", demo);
        return true;
    }

    // A demo replays its recorded console commands on the viewer's game.
    // Submitted demos are untrusted: refuse ones that would change binds,
    // aliases or configs, connect somewhere, load code, or run mod commands.
    // True when the line holds one; the first goes to offender. Every command of
    // the line that ends a session goes to recorded, with the frame's tick.
    static bool UnsafeCommand(const char* text, char* offender, size_t size, int tick = 0, std::vector<Recorded>* recorded = NULL) {
        static const char* const deny[] = { "bind", "unbind", "unbindall", "bindtoggle", "alias", "execifexists",
            "host_writeconfig", "writeconfig", "con_logfile", "connect", "retry", "redirect", "plugin_load", "plugin_unload",
            "record", "stop", "playdemo", "timedemo", "timedemoquit", "startdemos", "demos",
            "killserver", "map", "changelevel", "load", "save", "restart", "reload", "rcon", "cmd", "toggleconsole",
            // the game menu's commands (quit, disconnect, the dialogs), the engine restart, the other ways to
            // load a map or leave the demo at a tick of its choosing, and a command put off to a later frame -
            // past the demo's end, where its quit would be taken for the viewer's own
            "gamemenucommand", "_restart", "startupmenu", "map_background", "map_commentary", "map_edit", "stopdemo", "wait",
            // ends the demo through the engine's Host_EndGame; in the lab the console ran nothing after it
            "nextdemo",
            // a picture per frame on the viewer's disk until it is full, or the end of the viewer's own movie
            // (-ghrender, the F12 picture: both start theirs directly, never from a demo); takes the game down
            "startmovie", "endmovie", "crash" };
        CCommand args;
        bool found = false;
        // Cut into commands the way the command buffer cuts the text (GhViewer::NextCommand).
        char part[512];
        const char* p = text;
        while (GhViewer::NextCommand(p, part, sizeof(part))) {
            if (!args.Tokenize(part) || !args.ArgC()) continue;
            const char* name = args.Arg(0);
            if (recorded && EndsSession(name)) {
                Recorded r; r.tick = tick; r.done = false; Q_strncpy(r.name, name, sizeof(r.name));
                if (recorded->size() < kRecordedMax) recorded->push_back(r);
                else {
                    // More than are kept: playback then runs none of them at all (RecordedCommand), and a playlist's
                    // segment or a plain playdemo is refused like any other unsafe demo.
                    if (recorded->size() == kRecordedMax) { r.tick = 0; Q_strncpy(r.name, "*", sizeof(r.name)); recorded->push_back(r); }
                    if (!found) { Q_strncpy(offender, "quit, exit or disconnect more than 64 times", (int)size); found = true; }
                }
            }
            // A command that sets a cvar by name is judged by the cvar it sets (GhViewer::JudgedName).
            const char* judged = GhViewer::JudgedName(name, args.Arg(1));
            bool bad = (!Q_strnicmp(judged, "gh_", 3) || !Q_strnicmp(judged, "_gh", 3)) && Q_stricmp(judged, "_ghrd");
            // A HUD look setting (a config the runner executed while recording): -ghrender puts it back the
            // moment a recording changes it (gh_demo_render.h, PinChanged), so there it changes nothing.
            // A viewer's game still refuses it.
            if (bad && GH_IsHudSettingName(judged) && GhDemoRenderPinning()) bad = false;
            for (int i = 0; !bad && i < ARRAYSIZE(deny); ++i) bad = !Q_stricmp(name, deny[i]);
            if (!Q_stricmp(name, "exec") && args.ArgC() > 1) {
                // the engine's own map-load configs are harmless
                char cfg[64]; Q_strncpy(cfg, args.Arg(1), sizeof(cfg)); V_StripExtension(cfg, cfg, sizeof(cfg));
                bad = Q_stricmp(cfg, "skill") && Q_stricmp(cfg, "skill_manifest") && Q_stricmp(cfg, "game");
            }
            if (bad && !found) { Q_strncpy(offender, args.GetCommandString(), (int)size); found = true; }
        }
        return found;
    }

    // Walk every frame (signon section included) and report the first unsafe
    // console command, and every recorded one that ends a session with its tick.
    // False = malformed frame structure.
    static bool ScanReadExact(GhPlaybackFile file, void* dst, size_t n) {
#ifdef WIN32
        DWORD got = 0;
        return ReadFile(file, dst, (DWORD)n, &got, NULL) != 0 && got == (DWORD)n;
#else
        size_t done = 0;
        while (done < n) {
            ssize_t r = read(file, (unsigned char*)dst + done, n - done);
            if (r <= 0) return false;
            done += (size_t)r;
        }
        return true;
#endif
    }
    static bool ScanSeek(GhPlaybackFile file, long long offset, bool relative) {
#ifdef WIN32
        LARGE_INTEGER pos; pos.QuadPart = offset;
        return SetFilePointerEx(file, pos, NULL, relative ? FILE_CURRENT : FILE_BEGIN) != 0;
#else
        return lseek(file, (off_t)offset, relative ? SEEK_CUR : SEEK_SET) >= 0;
#endif
    }
    static bool ScanCommands(GhPlaybackFile file, long long size, int protocol, char* offender, size_t offenderSize,
        std::vector<Recorded>* recorded = NULL) {
        if (!ScanSeek(file, 1072, false)) return false;
        long long at = 1072;
        const int slot = protocol >= 4 ? 1 : 0, info = 76 * (protocol >= 4 ? 2 : 1);
        unsigned char head[6];
        char command[1025];
        while (at < size) {
            if (size - at < 5 + slot) return true; // the engine drops the stop frame's last byte
            if (!ScanReadExact(file, head, (size_t)(5 + slot))) return false;
            at += 5 + slot;
            const int cmd = head[0];
            if (cmd == 7) return true;
            long long skip = 0;
            int length = 0;
            if (cmd == 1 || cmd == 2) skip = info + 8;
            else if (cmd == 5) skip = 4;
            else if (cmd == 3) continue;
            else if (cmd != 4 && cmd != 6 && cmd != 8 && !(cmd == 9 && protocol >= 4)) return false;
            if (skip) {
                if (at + skip > size || !ScanSeek(file, skip, true)) return false;
                at += skip;
            }
            if (size - at < 4 || !ScanReadExact(file, &length, 4)) return false;
            at += 4;
            if (length < 0 || length > size - at) return false;
            if (cmd == 4) {
                // Never skip an opaque console frame: the verifier must inspect
                // every command that playback could execute.
                if (length < 1 || length > 1024) return false;
                if (!ScanReadExact(file, command, (size_t)length)) return false;
                // Only a frame the engine runs exactly as written: its final NUL, no other, not empty
                // (GhViewer::ConsoleFrameOk) - or what is inspected here is not what playback executes.
                if (!GhViewer::ConsoleFrameOk(command, length)) return false;
                at += length;
                char later[128]; int tick = 0;
                memcpy(&tick, head + 1, 4); // the frame: command, tick, [player slot]
                UnsafeCommand(command, offender[0] ? later : offender, offender[0] ? sizeof(later) : offenderSize, tick, recorded);
                continue;
            }
            if (!ScanSeek(file, length, true)) return false;
            at += length;
        }
        return true;
    }
    std::vector<Recorded> m_recorded;                   // the playing demo's (RecordedCommand)
    std::vector<std::vector<Recorded> > m_entryRecorded; // each verified playlist entry's
    std::vector<Recorded> m_checkRecorded;              // the hash worker's, for the entry it checks
    double m_recordedUntil;                             // a stopped demo's are due until then
    bool m_active, m_waiting, m_started, m_internal, m_pendingStart, m_waitingJoin, m_leaveFirst;
    size_t m_index;
    double m_deadline;
    std::vector<GhDemo::PlaylistEntry> m_entries;
    char m_runName[65], m_path[MAX_PATH], m_error[256];
    GhDemo::PlaylistEntry m_check;
    ThreadHandle_t m_thread;
    volatile GhPlaybackAtomic m_threadDone, m_cancel;
    bool m_verified;
    GhViewer::CommandGate m_gate;
    GhViewer::PlaybackScale m_scale;
    bool m_paused, m_controlsApplied;
    size_t m_checkIndex;
    GhPlaybackFile m_checkedFile;
    std::vector<GhPlaybackFile> m_lockedFiles;
    std::vector<int> m_entryTicks;
    int m_checkTicks;
    CGhDemoTransition* m_transition;
    bool m_restoreRollback;
    char m_previousRollback[64];
    bool m_restoreAutorecord;
    int m_previousAutorecord;
    bool m_allowCommands; // latched on the main thread for the hash worker
    bool m_stopObserved;
    bool m_playedAny; // a segment of this playlist has played (the M2 backstop)
    GhViewer::Navigation m_navigation;
    // The viewer bar's seek (Seek): waiting for its segment to play, or for the first skip to be on the screen.
    enum { SEEK_NONE, SEEK_LOAD, SEEK_START, SEEK_SETTLE, SEEK_CREEP }; // LOAD: a plain demo's own playdemo is on its way
    int m_seekStage, m_seekTick, m_seekCoarse, m_seekFrames, m_seekLast, m_seekStall;
    double m_seekBegan;           // a settle's tick last moved then
    double m_seekSeen, m_seekSince;
    double m_seekUntil;           // the engine's skip is on its way until then
    char m_plainDemo[MAX_PATH];   // the demo that plays outside a playlist, for its seek back
    float m_plainScale;           // its speed, across that load
    float m_creepScale;           // the speed to go back to after a creep, 0 outside one
    GhViewer::PresentationState m_presentation;
    volatile GhPlaybackAtomic m_segmentGeneration,m_readyGeneration;
    volatile GhPlaybackAtomic m_hudResetGeneration,m_hudPaintGeneration,m_inputGeneration;
    bool m_restoreSpeed,m_restoreFocusSleep;
    char m_previousFocusSleep[64];
    bool m_restoringScale;
    bool m_worldHeld, m_worldCheats;      // the viewer's own sv_cheats and host_timescale, held while a demo plays
    float m_worldScale;
    const char* m_end; size_t m_endIndex; // the first ending of this playlist
    const char* volatile m_checkCode;     // the hash worker's error code
    size_t m_last;                        // the last entry to play (the playlist's unless SetRange)
    size_t m_rangeFirst, m_rangeLast;     // the next load's range
    bool m_menuSeen;                      // valve.rc's startupmenu has run (Request)
    char m_launchRun[MAX_PATH];           // a launch-line gh_playdemo waiting for it
    double m_launchAt;                    // when startupmenu ran
    void End(const char* code, size_t index) { if (!m_end) { m_end = code; m_endIndex = index; } }
};
static CGhDemoPlayback g_GhDemoPlayback;

CON_COMMAND_F(_gh_demo_dispatch,"Internal generation-checked viewer command gate.",FCVAR_HIDDEN|FCVAR_DONTRECORD) {
    if(args.ArgC()!=3)return;
    char* end=NULL;unsigned long generation=strtoul(args.Arg(1),&end,10);if(!end||*end||!generation)return;
    unsigned long token=strtoul(args.Arg(2),&end,10);if(!end||*end||!token)return;
    g_GhDemoPlayback.DispatchQueued((unsigned)generation,(unsigned)token);
}

static int GhDemoFolderCompletion(const char* partial,char commands[COMMAND_COMPLETION_MAXITEMS][COMMAND_COMPLETION_ITEM_LENGTH]) {
    int count=0;FileFindHandle_t find=FILESYSTEM_INVALID_FIND_HANDLE;
    for(const char* name=filesystem->FindFirstEx("demos/*","DEFAULT_WRITE_PATH",&find);name;name=filesystem->FindNext(find)) {
        if(!filesystem->FindIsDirectory(find)||!GhDemoPath::SessionFolder(name))continue;
        // With its playlist, or (a run that was never closed) with its first segment at least.
        char playlist[180],segment[180];
        const bool listed=GhDemoPath::PlaylistName(name,playlist,sizeof(playlist),true)&&filesystem->FileExists(playlist,"DEFAULT_WRITE_PATH");
        if(!listed&&(!GhDemoPath::SegmentName(name,1,segment,sizeof(segment)-4,true)||!Q_strncat(segment,".dem",sizeof(segment),COPY_ALL_CHARACTERS)
            ||!filesystem->FileExists(segment,"DEFAULT_WRITE_PATH")))continue;
        count=GhViewer::AddRunFolderCompletion<COMMAND_COMPLETION_MAXITEMS,COMMAND_COMPLETION_ITEM_LENGTH>(partial,name,commands,count);
    }
    if(find!=FILESYSTEM_INVALID_FIND_HANDLE)filesystem->FindClose(find);
    return count;
}

CON_COMMAND_F_COMPLETION(gh_playdemo, "Play a whole run: gh_playdemo <run folder | name.run | name.ghplaylist | old name.ghmeta>.", FCVAR_DONTRECORD, GhDemoFolderCompletion) {
    if (args.ArgC() != 2) { Msg("Usage: gh_playdemo <run name | name.run | name.ghplaylist | old name.ghmeta>\n"); return; }
    g_GhDemoPlayback.Request(args.Arg(1));
}
CON_COMMAND_F(gh_demo_start, "Start native recording from gh_demo_save or gh_demo_map; optional base name.", FCVAR_DONTRECORD) {
    if (args.ArgC() > 2) return; g_GhDemoPlayback.Start(args.ArgC() == 2 ? args.Arg(1) : "");
}
CON_COMMAND_F(gh_demo_stop, "Stop the whole demo playback queue or finish recording and its anti-cheat report.", FCVAR_DONTRECORD) { g_GhDemoPlayback.Stop(); }
CON_COMMAND_F(gh_demo_next, "Play the next segment in the current run.", FCVAR_DONTRECORD) { g_GhDemoPlayback.Step(1); }
CON_COMMAND_F(gh_demo_prev, "Play the previous segment in the current run.", FCVAR_DONTRECORD) { g_GhDemoPlayback.Step(-1); }
CON_COMMAND_F(gh_demo_pause, "Pause native demo playback.", FCVAR_DONTRECORD) { g_GhDemoPlayback.Pause(true); }
CON_COMMAND_F(gh_demo_resume, "Resume paused native demo playback.", FCVAR_DONTRECORD) { g_GhDemoPlayback.Pause(false); }
CON_COMMAND_F(gh_demo_speed, "Set demo playback speed (0.05..20); does not change host_timescale.", FCVAR_DONTRECORD) {
    if (args.ArgC() != 2) return;
    char* end; const float speed = (float)strtod(args.Arg(1), &end);
    if (*end || !GhInput::SaneNumber(speed, 20) || speed < 0.05f) return;
    g_GhDemoPlayback.Speed(speed);
}
