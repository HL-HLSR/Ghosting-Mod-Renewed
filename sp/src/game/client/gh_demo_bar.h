#pragma once
// The demo viewer bar: a translucent strip at the top of the screen while a demo plays, in place of the engine's
// Demo Playback window. It shows the run's timeline cut into its maps, the transport buttons, the playback speed
// and the camera, and it gives the viewer these keys:
//   Space      play or pause             R       to the start
//   W / S      next or previous map      E / Q   next or previous tick (stays paused)
//   D / A      5 seconds on or back      wheel   faster or slower
//   left mouse button    the camera: the recorded view, around the player, free
//   right mouse button   a cursor in the middle of the screen, for the bar's buttons and its timeline
//   Shift+F2             hides and shows the bar (the engine's demoui command, GhostClient.cpp)
// In the free camera W, A, S, D fly it, Shift flies it faster, and the wheel sets that camera's speed in place
// of the playback's.
// Going back in a demo is the engine loading it again, so every step back takes a moment.
// Included by cdll_client_int.cpp after gh_demo_playback.h, gh_demo_render.h and gh_demo_path.h.
#include <vgui/IInput.h>
#include <vgui/ISurface.h>
#include <vgui/IVGui.h>
#include <vgui_controls/Panel.h>

static ConVar gh_demo_bar("gh_demo_bar", "1", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Viewer bar and keys while a demo plays: the timeline by maps, speed, camera. Shift+F2 hides and shows the bar. "
    "0 = the engine's own Demo Playback window and no viewer keys.");

namespace GhBar {
enum { CAM_RECORDED, CAM_ORBIT, CAM_FREE, CAM_COUNT };
enum { HELP_ROWS = 10 };
enum { T_CAM_RECORDED, T_CAM_ORBIT, T_CAM_FREE, T_FREE, T_TICK, T_LOADING, T_NOTE_BACK, T_NOTE_FREE, T_KEYS, T_COUNT = T_KEYS + HELP_ROWS * 2 };
// English, Russian (UTF-8). From T_KEYS on: a key, then what it does. Escapes keep this file ASCII.
static const char* const kText[T_COUNT][2] = {
    { "First person", "\xD0\x9E\xD1\x82 \xD0\xBF\xD0\xB5\xD1\x80\xD0\xB2\xD0\xBE\xD0\xB3\xD0\xBE \xD0\xBB\xD0\xB8\xD1\x86\xD0\xB0" }, // T_CAM_RECORDED
    { "Orbit", "\xD0\x92\xD0\xBE\xD0\xBA\xD1\x80\xD1\x83\xD0\xB3 \xD0\xB8\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB0" }, // T_CAM_ORBIT
    { "Free camera", "\xD0\xA1\xD0\xB2\xD0\xBE\xD0\xB1\xD0\xBE\xD0\xB4\xD0\xBD\xD0\xB0\xD1\x8F \xD0\xBA\xD0\xB0\xD0\xBC\xD0\xB5\xD1\x80\xD0\xB0" }, // T_CAM_FREE
    { "Free", "\xD0\xA1\xD0\xB2\xD0\xBE\xD0\xB1\xD0\xBE\xD0\xB4\xD0\xBD\xD0\xB0\xD1\x8F" }, // T_FREE: the free camera on its chip once the wheel has changed its speed
    { "tick", "\xD1\x82\xD0\xB8\xD0\xBA" }, // T_TICK
    { "loading", "\xD0\xB7\xD0\xB0\xD0\xB3\xD1\x80\xD1\x83\xD0\xB7\xD0\xBA\xD0\xB0" }, // T_LOADING
    { "Going back loads the demo again, so it takes a few seconds.", "\xD0\x9F\xD0\xB5\xD1\x80\xD0\xB5\xD0\xBC\xD0\xBE\xD1\x82\xD0\xBA\xD0\xB0 \xD0\xBD\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4 \xD0\xB7\xD0\xB0\xD0\xB3\xD1\x80\xD1\x83\xD0\xB6\xD0\xB0\xD0\xB5\xD1\x82 \xD0\xB4\xD0\xB5\xD0\xBC\xD0\xBA\xD1\x83 \xD0\xB7\xD0\xB0\xD0\xBD\xD0\xBE\xD0\xB2\xD0\xBE, \xD1\x8D\xD1\x82\xD0\xBE \xD0\xBD\xD0\xB5\xD1\x81\xD0\xBA\xD0\xBE\xD0\xBB\xD1\x8C\xD0\xBA\xD0\xBE \xD1\x81\xD0\xB5\xD0\xBA\xD1\x83\xD0\xBD\xD0\xB4." }, // T_NOTE_BACK
    { "In the free camera W, A, S, D move it, the wheel sets its speed, Shift makes it faster.", "\xD0\x92 \xD1\x81\xD0\xB2\xD0\xBE\xD0\xB1\xD0\xBE\xD0\xB4\xD0\xBD\xD0\xBE\xD0\xB9 \xD0\xBA\xD0\xB0\xD0\xBC\xD0\xB5\xD1\x80\xD0\xB5 W, A, S, D \xD0\xB4\xD0\xB2\xD0\xB8\xD0\xB3\xD0\xB0\xD1\x8E\xD1\x82 \xD0\xB5\xD1\x91, \xD0\xBA\xD0\xBE\xD0\xBB\xD0\xB5\xD1\x81\xD0\xBE \xD0\xBC\xD0\xB5\xD0\xBD\xD1\x8F\xD0\xB5\xD1\x82 \xD1\x81\xD0\xBA\xD0\xBE\xD1\x80\xD0\xBE\xD1\x81\xD1\x82\xD1\x8C \xD0\xBF\xD0\xBE\xD0\xBB\xD1\x91\xD1\x82\xD0\xB0, Shift \xD1\x83\xD1\x81\xD0\xBA\xD0\xBE\xD1\x80\xD1\x8F\xD0\xB5\xD1\x82." }, // T_NOTE_FREE
    { "Space", "\xD0\x9F\xD1\x80\xD0\xBE\xD0\xB1\xD0\xB5\xD0\xBB" }, // keys
    { "Play or pause", "\xD0\x92\xD0\xBE\xD1\x81\xD0\xBF\xD1\x80\xD0\xBE\xD0\xB8\xD0\xB7\xD0\xB2\xD0\xB5\xD0\xB4\xD0\xB5\xD0\xBD\xD0\xB8\xD0\xB5 \xD0\xB8 \xD0\xBF\xD0\xB0\xD1\x83\xD0\xB7\xD0\xB0" },
    { "R", "R" },
    { "To the start", "\xD0\x92 \xD0\xBD\xD0\xB0\xD1\x87\xD0\xB0\xD0\xBB\xD0\xBE" },
    { "W / S", "W / S" },
    { "Next or previous map", "\xD0\xA1\xD0\xBB\xD0\xB5\xD0\xB4\xD1\x83\xD1\x8E\xD1\x89\xD0\xB0\xD1\x8F \xD0\xB8\xD0\xBB\xD0\xB8 \xD0\xBF\xD1\x80\xD0\xB5\xD0\xB4\xD1\x8B\xD0\xB4\xD1\x83\xD1\x89\xD0\xB0\xD1\x8F \xD0\xBA\xD0\xB0\xD1\x80\xD1\x82\xD0\xB0" },
    { "E / Q", "E / Q" },
    { "Next or previous tick", "\xD0\xA1\xD0\xBB\xD0\xB5\xD0\xB4\xD1\x83\xD1\x8E\xD1\x89\xD0\xB8\xD0\xB9 \xD0\xB8\xD0\xBB\xD0\xB8 \xD0\xBF\xD1\x80\xD0\xB5\xD0\xB4\xD1\x8B\xD0\xB4\xD1\x83\xD1\x89\xD0\xB8\xD0\xB9 \xD1\x82\xD0\xB8\xD0\xBA" },
    { "D / A", "D / A" },
    { "5 seconds forward or back", "\xD0\x9D\xD0\xB0 5 \xD1\x81\xD0\xB5\xD0\xBA\xD1\x83\xD0\xBD\xD0\xB4 \xD0\xB2\xD0\xBF\xD0\xB5\xD1\x80\xD1\x91\xD0\xB4 \xD0\xB8\xD0\xBB\xD0\xB8 \xD0\xBD\xD0\xB0\xD0\xB7\xD0\xB0\xD0\xB4" },
    { "Wheel", "\xD0\x9A\xD0\xBE\xD0\xBB\xD0\xB5\xD1\x81\xD0\xBE" },
    { "Faster or slower", "\xD0\x91\xD1\x8B\xD1\x81\xD1\x82\xD1\x80\xD0\xB5\xD0\xB5 \xD0\xB8\xD0\xBB\xD0\xB8 \xD0\xBC\xD0\xB5\xD0\xB4\xD0\xBB\xD0\xB5\xD0\xBD\xD0\xBD\xD0\xB5\xD0\xB5" },
    { "LMB", "\xD0\x9B\xD0\x9A\xD0\x9C" },
    { "Camera: first person, orbit, free", "\xD0\x9A\xD0\xB0\xD0\xBC\xD0\xB5\xD1\x80\xD0\xB0: \xD0\xBE\xD1\x82 \xD0\xBF\xD0\xB5\xD1\x80\xD0\xB2\xD0\xBE\xD0\xB3\xD0\xBE \xD0\xBB\xD0\xB8\xD1\x86\xD0\xB0, \xD0\xB2\xD0\xBE\xD0\xBA\xD1\x80\xD1\x83\xD0\xB3 \xD0\xB8\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB0, \xD1\x81\xD0\xB2\xD0\xBE\xD0\xB1\xD0\xBE\xD0\xB4\xD0\xBD\xD0\xB0\xD1\x8F" },
    { "RMB", "\xD0\x9F\xD0\x9A\xD0\x9C" },
    { "Cursor for the bar's buttons", "\xD0\x9A\xD1\x83\xD1\x80\xD1\x81\xD0\xBE\xD1\x80 \xD0\xB4\xD0\xBB\xD1\x8F \xD0\xBA\xD0\xBD\xD0\xBE\xD0\xBF\xD0\xBE\xD0\xBA \xD0\xBF\xD0\xB0\xD0\xBD\xD0\xB5\xD0\xBB\xD0\xB8" },
    { "P", "P" },
    { "Show or hide the path ahead", "\xD0\x9F\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xB7\xD0\xB0\xD1\x82\xD1\x8C \xD0\xB8\xD0\xBB\xD0\xB8 \xD1\x81\xD0\xBA\xD1\x80\xD1\x8B\xD1\x82\xD1\x8C \xD0\xBF\xD1\x83\xD1\x82\xD1\x8C \xD0\xB2\xD0\xBF\xD0\xB5\xD1\x80\xD1\x91\xD0\xB4" },
    { "Shift+F2", "Shift+F2" },
    { "Hide or show the bar", "\xD0\xA1\xD0\xBA\xD1\x80\xD1\x8B\xD1\x82\xD1\x8C \xD0\xB8\xD0\xBB\xD0\xB8 \xD0\xBF\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xB7\xD0\xB0\xD1\x82\xD1\x8C \xD0\xBF\xD0\xB0\xD0\xBD\xD0\xB5\xD0\xBB\xD1\x8C" },
};
inline bool IsRussian() {
    static int ru = -1;
    if (ru < 0) {
        char ui[64] = ""; engine->GetUILanguage(ui, sizeof(ui));
        ru = !Q_stricmp(ui, "russian") ? 1 : 0;
    }
    return ru != 0;
}
inline const wchar_t* Tr(int id) {
    static wchar_t wide[T_COUNT][112]; static bool loaded = false;
    if (!loaded) {
        loaded = true;
        const int language = IsRussian() ? 1 : 0;
        for (int i = 0; i < T_COUNT; ++i) V_UTF8ToUnicode(kText[i][language], wide[i], sizeof(wide[i]));
    }
    return wide[id >= 0 && id < T_COUNT ? id : 0];
}

static int s_camera = CAM_RECORDED;
// The free camera's speed, the wheel's while that camera is on: times its base, 320 units a second.
enum { FLY_NORMAL = 2 };
static const float kFly[] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f };
static int s_fly = FLY_NORMAL;
static bool s_hidden = false, s_cursor = false, s_help = false;
static bool s_anchor = false; static double s_anchorUntil = 0; static char s_anchorMap[32] = "";

// The timeline: the playlist's segments in a row, each as long as the run's clock ran in it, and the runs of
// segments on one map. A playlist without the clock (a run folder that was never closed) has one unit a segment.
struct Span { int first, last; float from, to; };
static std::vector<Span> s_spans;
static std::vector<float> s_at;     // where each segment begins; one more entry, for the end
static bool s_clock = false;
static size_t s_count = 0;
static char s_first[160] = "";

inline bool Active() { return g_GhDemoPlayback.IsActive() && g_GhDemoPlayback.Count() > 0; }
// The bar and its keys are the viewer's: never in a render (-ghrender) or a timedemo.
inline bool On() {
    return gh_demo_bar.GetBool() && (g_GhDemoPlayback.IsActive() || engine->IsPlayingDemo() || g_GhDemoPlayback.Seeking())
        && !CGhDemoRender::Enabled() && !engine->IsPlayingTimeDemo();
}
inline float TickSeconds() { return gpGlobals->interval_per_tick > 0 ? gpGlobals->interval_per_tick : 0.015f; }
inline void Build() {
    const size_t count = Active() ? g_GhDemoPlayback.Count() : 0;
    const char* first = count ? g_GhDemoPlayback.Entry(0).file : "";
    if (count == s_count && !Q_strcmp(first, s_first) && s_at.size() == count + 1) return;
    s_count = count; Q_strncpy(s_first, first, sizeof(s_first));
    s_spans.clear(); s_at.clear(); s_clock = false;
    for (size_t i = 0; i < count && !s_clock; ++i) {
        const float seconds = g_GhDemoPlayback.Entry(i).end - g_GhDemoPlayback.Entry(i).start;
        s_clock = seconds > 0 && seconds < 1e7f;
    }
    float at = 0;
    for (size_t i = 0; i < count; ++i) {
        const GhDemo::PlaylistEntry& entry = g_GhDemoPlayback.Entry(i);
        const float seconds = entry.end - entry.start;
        if (s_spans.empty() || Q_stricmp(g_GhDemoPlayback.Entry(s_spans.back().first).map, entry.map)) {
            const Span span = { (int)i, (int)i, at, at }; s_spans.push_back(span);
        }
        s_at.push_back(at);
        at += !s_clock ? 1.0f : seconds > 0 && seconds < 1e7f ? seconds : 0.0f;
        s_spans.back().last = (int)i; s_spans.back().to = at;
    }
    s_at.push_back(at);
}
// The segment the viewer is at: the one a seek is going to while it loads.
inline size_t Index() { return Min(g_GhDemoPlayback.TargetIndex(), s_count ? s_count - 1 : (size_t)0); }
inline float Total() { return Active() ? s_at.back() : engine->GetDemoPlaybackTotalTicks() * TickSeconds(); }
inline float Position() {
    const int total = engine->GetDemoPlaybackTotalTicks(), tick = engine->GetDemoPlaybackTick();
    if (!Active()) return engine->IsPlayingDemo() ? tick * TickSeconds() : 0;
    const size_t i = Index();
    if (i + 1 >= s_at.size()) return 0;
    const bool there = engine->IsPlayingDemo() && !g_GhDemoPlayback.Seeking() && total > 0;
    return s_at[i] + (there ? clamp((float)tick / total, 0.0f, 1.0f) : 0.0f) * (s_at[i + 1] - s_at[i]);
}
inline int SpanOf(size_t entry) {
    for (size_t s = 0; s < s_spans.size(); ++s) if ((int)entry <= s_spans[s].last) return (int)s;
    return (int)s_spans.size() - 1;
}

inline void Pause() { g_GhDemoPlayback.Pause(!g_GhDemoPlayback.Paused()); }
// A playlist keeps the speed the viewer asked for across its segments; a plain demo has the engine's.
inline float SpeedNow() {
    return engine->IsPlayingDemo() && !g_GhDemoPlayback.IsActive() ? g_GhDemoPlayback.PlayingSpeed() : g_GhDemoPlayback.RequestedSpeed();
}
inline void Speed(int direction) {
    static const float steps[] = { 0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f };
    const float now = SpeedNow();
    for (int k = 0; k < ARRAYSIZE(steps); ++k) {
        const float step = steps[direction > 0 ? k : ARRAYSIZE(steps) - 1 - k];
        if (direction > 0 ? step > now + 0.001f : step < now - 0.001f) { g_GhDemoPlayback.Speed(step); return; }
    }
}
// The wheel: the free camera's own speed while that camera is on, the playback's otherwise.
inline void Wheel(int direction) {
    if (s_camera == CAM_FREE) s_fly = clamp(s_fly + direction, 0, (int)ARRAYSIZE(kFly) - 1);
    else Speed(direction);
}
// The camera's name on its chip. The free one shows its speed once the wheel has changed it.
inline void CameraName(int camera, int fly, wchar_t* out, int chars) {
    if (camera == CAM_FREE && fly != FLY_NORMAL) V_snwprintf(out, chars, L"%ls x%g", Tr(T_FREE), kFly[fly]);
    else V_snwprintf(out, chars, L"%ls", Tr(T_CAM_RECORDED + camera));
}
// From where the demo is, a number of ticks on or back, into the segment after or before when it runs out.
inline void SeekTicks(int delta) {
    if (!engine->IsPlayingDemo() || g_GhDemoPlayback.Seeking()) return; // one move at a time: the tick is not there yet
    const int total = engine->GetDemoPlaybackTotalTicks(), tick = engine->GetDemoPlaybackTick() + delta;
    const size_t i = g_GhDemoPlayback.CurrentIndex();
    if (Active() && tick >= total && i + 1 < g_GhDemoPlayback.Count()) { g_GhDemoPlayback.Seek(i + 1, tick - total); return; }
    if (Active() && tick < 0) {
        // Back past the save/load spam (segments of a tick): the playlist would skip those forward again.
        size_t to = i;
        while (to > 0) { --to; if (!s_clock || s_at[to + 1] - s_at[to] >= 0.05f) break; }
        if (to < i && (!s_clock || s_at[to + 1] - s_at[to] >= 0.05f)) { g_GhDemoPlayback.Seek(to, tick); return; } // counted back from its end
    }
    g_GhDemoPlayback.Seek(i, clamp(tick, 0, Max(total - 1, 0)));
}
inline void SeekTo(float fraction) {
    fraction = clamp(fraction, 0.0f, 1.0f);
    if (!Active()) { g_GhDemoPlayback.Seek(0, (int)(fraction * engine->GetDemoPlaybackTotalTicks())); return; }
    const float position = fraction * s_at.back();
    size_t i = 0;
    while (i + 2 < s_at.size() && s_at[i + 1] <= position) ++i;
    const float length = s_at[i + 1] - s_at[i], done = length > 0 ? (position - s_at[i]) / length : 0;
    // Another segment's length in ticks is not known before it loads: the run's clock stands in for it.
    const bool here = i == g_GhDemoPlayback.CurrentIndex() && engine->IsPlayingDemo() && !g_GhDemoPlayback.Seeking();
    const int ticks = here ? engine->GetDemoPlaybackTotalTicks() : s_clock ? (int)(length / TickSeconds()) : 0;
    g_GhDemoPlayback.Seek(i, (int)(done * ticks));
}
inline void Map(int direction) {
    if (!Active() || s_spans.empty()) { if (direction < 0) g_GhDemoPlayback.Seek(0, 0); return; }
    const size_t i = Index();
    const int span = SpanOf(i);
    if (direction > 0) { if (span + 1 < (int)s_spans.size()) g_GhDemoPlayback.Seek(s_spans[span + 1].first, 0); return; }
    // Back: to this map's start, and from its first two seconds to the map before.
    const bool into = !g_GhDemoPlayback.Seeking() && ((int)i > s_spans[span].first || engine->GetDemoPlaybackTick() * TickSeconds() > 2.0f);
    g_GhDemoPlayback.Seek(s_spans[into || !span ? span : span - 1].first, 0);
}
inline void Time(float seconds, wchar_t* out, int chars) {
    const int whole = seconds > 0 ? (int)seconds : 0;
    if (whole >= 3600) V_snwprintf(out, chars, L"%d:%02d:%02d", whole / 3600, whole / 60 % 60, whole % 60);
    else V_snwprintf(out, chars, L"%d:%02d", whole / 60, whole % 60);
}
}

class CGhDemoBar : public vgui::Panel {
public:
    enum { HIT_NONE, HIT_START, HIT_PREV_MAP, HIT_PREV_TICK, HIT_PLAY, HIT_NEXT_TICK, HIT_NEXT_MAP,
        HIT_SLOWER, HIT_FASTER, HIT_CAMERA, HIT_HELP, HIT_HIDE, HIT_TIMELINE, HIT_COUNT };
    CGhDemoBar() : vgui::Panel(NULL, "GhDemoBar"), m_atlas(-1), m_cell(0), m_radius(0), m_side(0),
        m_hover(HIT_NONE), m_hoverX(0), m_u(1), m_fontCount(0), m_bottom(0) {
        SetParent(enginevgui->GetPanel(PANEL_ROOT));
        MakePopup(false, false);
        SetKeyBoardInputEnabled(false); SetMouseInputEnabled(false);
        SetPaintBackgroundEnabled(false); SetPaintBorderEnabled(false);
        SetVisible(false);
        memset(m_rect, 0, sizeof(m_rect));
    }
    void Refresh(bool show, bool cursor) {
        if (show != IsVisible()) SetVisible(show);
        if (cursor != IsMouseInputEnabled()) {
            SetMouseInputEnabled(cursor); m_hover = HIT_NONE;
            int w, h; engine->GetScreenSize(w, h);
            if (cursor) vgui::input()->SetCursorPos(w / 2, h / 2);
        }
        if (!show) { m_bottom = 0; return; }
        int w, h; engine->GetScreenSize(w, h);
        SetBounds(0, 0, w, h);
        MoveToFront(); // over the held frame of a segment change (gh_demo_transition.h)
        Layout();
    }
    // Where the bar ends, for what is drawn under it (the runtime-data lines of gh_demo_rdview.h).
    int Bottom() const { return GhBar::s_hidden ? 0 : m_bottom; }
    void Click(int x, int y) { Do(HitAt(x, y), x); }
    void PrintLayout() const {
        for (int hit = 0; hit < HIT_COUNT; ++hit)
            Msg("[GH bar] rect %d: %d %d %d %d\n", hit, m_rect[hit].x0, m_rect[hit].y0, m_rect[hit].x1, m_rect[hit].y1);
    }
protected:
    virtual void OnMousePressed(vgui::MouseCode code) {
        if (code == MOUSE_RIGHT) { GhBar::s_cursor = false; return; }
        if (code != MOUSE_LEFT) return;
        int x, y; vgui::input()->GetCursorPos(x, y); ScreenToLocal(x, y);
        Click(x, y);
    }
    virtual void OnMouseDoublePressed(vgui::MouseCode code) { OnMousePressed(code); } // two quick presses are two
    virtual void OnMouseWheeled(int delta) { GhBar::Wheel(delta > 0 ? 1 : -1); }
    virtual void OnCursorMoved(int x, int y) { m_hover = HitAt(x, y); m_hoverX = x; }
    virtual void OnCursorExited() { m_hover = HIT_NONE; }
    virtual void Paint() {
        using namespace GhBar;
        if (s_hidden || m_atlas < 0) return;
        const Rect& bar = m_rect[HIT_NONE];
        Colour(34, 35, 39, 205); Round(bar, U(5));

        // Row 1: where the run is, the timeline by maps, the run's length.
        const Rect& line = m_rect[HIT_TIMELINE];
        const int mid = (line.y0 + line.y1) / 2, half = Max(U(1.5f), 1), gap = Max(U(0.7f), 1);
        const float total = Total(), position = Position();
        const vgui::HFont tiny = Font(U(8.5f)), normal = Font(U(9.5f));
        const int here = Active() ? SpanOf(Index()) : 0;
        const int marker = total > 0 ? line.x0 + (int)((line.x1 - line.x0) * clamp(position / total, 0.0f, 1.0f)) : line.x0;
        const int spans = Active() ? (int)s_spans.size() : 1;
        for (int s = 0; s < spans; ++s) {
            const float from = Active() && total > 0 ? s_spans[s].from / total : 0, to = Active() && total > 0 ? s_spans[s].to / total : 1;
            const int x0 = line.x0 + (int)((line.x1 - line.x0) * from), x1 = Max(x0 + 1, line.x0 + (int)((line.x1 - line.x0) * to) - (s + 1 < spans ? gap : 0));
            const bool current = s == here, over = m_hover == HIT_TIMELINE && m_hoverX >= x0 && m_hoverX <= x1;
            const int grow = over ? 1 : 0;
            Colour(255, 255, 255, current ? 84 : over ? 96 : 44);
            vgui::surface()->DrawFilledRect(x0, mid - half - grow, x1, mid + half + grow);
            const int played = Min(x1, marker);
            if (played > x0) {
                if (current) Colour(255, 176, 44, 255); else Colour(255, 255, 255, 150);
                vgui::surface()->DrawFilledRect(x0, mid - half - grow, played, mid + half + grow);
            }
        }
        Colour(255, 255, 255, 255);
        vgui::surface()->DrawFilledRect(marker - Max(U(0.75f), 1), mid - U(4), marker + Max(U(0.75f), 1), mid + U(4));
        wchar_t text[160], map[40];
        const bool playing = engine->IsPlayingDemo();
        if (Active() && !s_clock) V_snwprintf(text, ARRAYSIZE(text), L"%d", (int)Index() + 1);
        else Time(position, text, ARRAYSIZE(text));
        Text(tiny, bar.x0 + U(8), mid, text, 238, false);
        if (Active() && !s_clock) V_snwprintf(text, ARRAYSIZE(text), L"%d", (int)g_GhDemoPlayback.Count());
        else Time(total, text, ARRAYSIZE(text));
        Text(tiny, bar.x1 - U(8) - Wide(tiny, text), mid, text, 160, false);

        // Row 2, left: the map and the tick, or what is under the cursor on the timeline.
        const int row = (m_rect[HIT_PLAY].y0 + m_rect[HIT_PLAY].y1) / 2;
        if (m_hover == HIT_TIMELINE && Active() && total > 0) {
            const float at = total * clamp((float)(m_hoverX - line.x0) / Max(line.x1 - line.x0, 1), 0.0f, 1.0f);
            int s = 0; while (s + 1 < (int)s_spans.size() && s_spans[s].to <= at) ++s;
            Widen(g_GhDemoPlayback.Entry(s_spans[s].first).map, map, ARRAYSIZE(map));
            wchar_t when[32]; Time(at, when, ARRAYSIZE(when));
            if (s_clock) V_snwprintf(text, ARRAYSIZE(text), L"%ls  \x00B7  %ls", map, when);
            else V_snwprintf(text, ARRAYSIZE(text), L"%ls", map);
        } else {
            char level[64] = "";
            if (Active()) Q_strncpy(level, g_GhDemoPlayback.Entry(Index()).map, sizeof(level));
            else V_FileBase(engine->GetLevelName(), level, sizeof(level));
            Widen(level, map, ARRAYSIZE(map));
            if (playing && !g_GhDemoPlayback.Seeking()) V_snwprintf(text, ARRAYSIZE(text), L"%ls  \x00B7  %ls %d / %d", map, Tr(T_TICK), engine->GetDemoPlaybackTick(), engine->GetDemoPlaybackTotalTicks());
            else V_snwprintf(text, ARRAYSIZE(text), L"%ls  \x00B7  %ls", map, Tr(T_LOADING));
        }
        // A long map name: the name alone, then as much of it as fits before the buttons.
        const int room = m_rect[HIT_START].x0 - U(6) - (bar.x0 + U(8));
        if (Wide(normal, text) > room) V_snwprintf(text, ARRAYSIZE(text), L"%ls", map);
        for (int length = (int)wcslen(text); length > 1 && Wide(normal, text) > room; ) text[--length] = 0;
        Text(normal, bar.x0 + U(8), row, text, 238, false);

        // Row 2: the transport in the middle, then the speed, the camera, the keys and the cross.
        static const int glyphs[HIT_HIDE + 1] = { -1, G_START, G_PREV_MAP, G_PREV_TICK, G_PLAY, G_NEXT_TICK, G_NEXT_MAP, G_MINUS, G_PLUS, -1, -1, G_CROSS };
        for (int hit = HIT_START; hit <= HIT_HIDE; ++hit) {
            const Rect& r = m_rect[hit];
            if (m_hover == hit || hit == HIT_CAMERA) { Colour(255, 255, 255, m_hover == hit ? 48 : 22); Round(r, U(3)); }
            const int cx = (r.x0 + r.x1) / 2, bright = m_hover == hit ? 255 : 228;
            Colour(bright, bright, bright, 255);
            if (hit == HIT_CAMERA) { CameraName(s_camera, s_fly, text, ARRAYSIZE(text)); Text(tiny, cx - Wide(tiny, text) / 2, row, text, bright, s_camera != CAM_RECORDED); }
            else if (hit == HIT_HELP) Text(normal, cx - Wide(normal, L"?") / 2, row, L"?", bright, s_help);
            else Glyph(hit == HIT_PLAY && !g_GhDemoPlayback.Paused() ? G_PAUSE : glyphs[hit], cx - m_cell / 2, r.y0);
        }
        const float speed = SpeedNow();
        V_snwprintf(text, ARRAYSIZE(text), L"x%g", speed);
        const bool changed = fabs(speed - 1.0f) > 0.001f;
        Text(tiny, (m_rect[HIT_SLOWER].x1 + m_rect[HIT_FASTER].x0) / 2 - Wide(tiny, text) / 2, row, text, 228, changed);

        if (s_help) PaintHelp(bar, tiny);
    }
private:
    struct Rect { int x0, y0, x1, y1; };
    int U(float units) const { return (int)(units * m_u + 0.5f); }
    void Layout() {
        int sw, sh; engine->GetScreenSize(sw, sh);
        m_u = sh / 480.0f; // the scheme's proportional unit
        Atlas();
        Rect& bar = m_rect[HIT_NONE];
        const int wide = Min(sw - U(16), U(440)); // clear of the engine's own lines in the top corners (cl_showpos)
        bar.x0 = (sw - wide) / 2; bar.x1 = bar.x0 + wide; bar.y0 = U(8); bar.y1 = bar.y0 + U(39);
        m_bottom = bar.y1 + U(4);
        Rect& line = m_rect[HIT_TIMELINE];
        line.x0 = bar.x0 + U(44); line.x1 = bar.x1 - U(44); line.y0 = bar.y0 + U(4); line.y1 = bar.y0 + U(18);
        const int size = m_cell, top = bar.y0 + U(21), gap = U(3);
        int x = (bar.x0 + bar.x1) / 2 - (6 * size + 5 * gap) / 2;
        for (int hit = HIT_START; hit <= HIT_NEXT_MAP; ++hit, x += size + gap) Set(hit, x, top, size, size);
        x = bar.x1 - U(8) - size; Set(HIT_HIDE, x, top, size, size);
        x -= size + U(2); Set(HIT_HELP, x, top, size, size);
        int chip = U(20);
        const vgui::HFont tiny = Font(U(8.5f));
        for (int camera = 0; camera < GhBar::CAM_COUNT; ++camera) chip = Max(chip, Wide(tiny, GhBar::Tr(GhBar::T_CAM_RECORDED + camera)) + U(10));
        wchar_t slowest[48]; GhBar::CameraName(GhBar::CAM_FREE, 0, slowest, ARRAYSIZE(slowest)); // "x0.25": its longest
        chip = Max(chip, Wide(tiny, slowest) + U(10));
        x -= chip + U(5); Set(HIT_CAMERA, x, top, chip, size);
        x -= U(5) + size; Set(HIT_FASTER, x, top, size, size);
        x -= U(22) + size; Set(HIT_SLOWER, x, top, size, size);
    }
    void Set(int hit, int x, int y, int w, int h) { Rect& r = m_rect[hit]; r.x0 = x; r.y0 = y; r.x1 = x + w; r.y1 = y + h; }
    int HitAt(int x, int y) const {
        if (GhBar::s_hidden) return HIT_NONE;
        for (int hit = HIT_START; hit < HIT_COUNT; ++hit) {
            const Rect& r = m_rect[hit];
            if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) return hit;
        }
        return HIT_NONE;
    }
    void Do(int hit, int x) {
        using namespace GhBar;
        switch (hit) {
        case HIT_START: g_GhDemoPlayback.Seek(0, 0); break;
        case HIT_PREV_MAP: Map(-1); break;
        case HIT_PREV_TICK: g_GhDemoPlayback.StepTick(-1); break;
        case HIT_PLAY: Pause(); break;
        case HIT_NEXT_TICK: g_GhDemoPlayback.StepTick(1); break;
        case HIT_NEXT_MAP: Map(1); break;
        case HIT_SLOWER: Speed(-1); break;
        case HIT_FASTER: Speed(1); break;
        case HIT_CAMERA: s_camera = (s_camera + 1) % CAM_COUNT; break;
        case HIT_HELP: s_help = !s_help; break;
        case HIT_HIDE: s_hidden = true; s_cursor = false; break;
        case HIT_TIMELINE: { const Rect& line = m_rect[HIT_TIMELINE]; SeekTo((float)(x - line.x0) / Max(line.x1 - line.x0, 1)); break; }
        }
    }
    void PaintHelp(const Rect& bar, vgui::HFont font) {
        using namespace GhBar;
        const int tall = vgui::surface()->GetFontTall(font), step = tall + U(2.5f), pad = U(7);
        int keys = 0, whats = 0;
        for (int row = 0; row < HELP_ROWS; ++row) {
            keys = Max(keys, Wide(font, Tr(T_KEYS + row * 2))); whats = Max(whats, Wide(font, Tr(T_KEYS + row * 2 + 1)));
        }
        const int wide = Max(keys + U(10) + whats, Max(Wide(font, Tr(T_NOTE_BACK)), Wide(font, Tr(T_NOTE_FREE)))) + pad * 2;
        Rect box; box.x1 = bar.x1; box.x0 = Max(box.x1 - wide, U(4)); box.y0 = bar.y1 + U(4); box.y1 = box.y0 + pad * 2 + step * (HELP_ROWS + 2) + U(1);
        Colour(34, 35, 39, 205); Round(box, U(5));
        int y = box.y0 + pad + tall / 2;
        for (int row = 0; row < HELP_ROWS; ++row, y += step) {
            Text(font, box.x0 + pad, y, Tr(T_KEYS + row * 2), 255, true);
            Text(font, box.x0 + pad + keys + U(10), y, Tr(T_KEYS + row * 2 + 1), 232, false);
        }
        Text(font, box.x0 + pad, y + U(3), Tr(T_NOTE_BACK), 160, false);
        Text(font, box.x0 + pad, y + U(3) + step, Tr(T_NOTE_FREE), 160, false);
    }

    // The glyphs and the round corner are drawn once, at the size they are shown at, into one texture: the
    // surface's own polygons have hard edges. A glyph is the set of points of its unit square that Inside takes.
    enum { G_CORNER, G_START, G_PREV_MAP, G_PREV_TICK, G_PLAY, G_PAUSE, G_NEXT_TICK, G_NEXT_MAP, G_MINUS, G_PLUS, G_CROSS, G_COUNT, G_COLUMNS = 4 };
    // A triangle from its base (as tall as 2 * half) to its tip, and an upright stroke.
    static bool Tri(float x, float dy, float base, float tip, float half) {
        const float t = (x - base) / (tip - base);
        return t >= 0 && t <= 1 && dy <= half * (1 - t);
    }
    static bool Stem(float x, float dy, float at) { return fabs(x - at) <= 0.055f && dy <= 0.3f; }
    static bool Inside(int glyph, float x, float y) {
        const float dx = fabs(x - 0.5f), dy = fabs(y - 0.5f);
        switch (glyph) {
        case G_CORNER: return x >= 1 || y >= 1 || (1 - x) * (1 - x) + (1 - y) * (1 - y) <= 1; // in units of the radius
        case G_START: return Stem(x, dy, 0.20f) || Tri(x, dy, 0.56f, 0.28f, 0.3f) || Tri(x, dy, 0.84f, 0.56f, 0.3f);
        case G_PREV_MAP: return Stem(x, dy, 0.29f) || Tri(x, dy, 0.73f, 0.39f, 0.3f);
        case G_PREV_TICK: return dy <= 0.28f && fabs(x - (0.38f + dy * 0.75f)) <= 0.085f;
        case G_PLAY: return Tri(x, dy, 0.30f, 0.80f, 0.33f);
        case G_PAUSE: return (fabs(x - 0.36f) <= 0.085f || fabs(x - 0.64f) <= 0.085f) && dy <= 0.29f;
        case G_NEXT_TICK: return Inside(G_PREV_TICK, 1 - x, y);
        case G_NEXT_MAP: return Inside(G_PREV_MAP, 1 - x, y);
        case G_MINUS: return dy <= 0.05f && dx <= 0.24f;
        case G_PLUS: return (dy <= 0.05f && dx <= 0.24f) || (dx <= 0.05f && dy <= 0.24f);
        case G_CROSS: return dx <= 0.22f && dy <= 0.22f && (fabs((x - 0.5f) - (y - 0.5f)) <= 0.07f || fabs((x - 0.5f) + (y - 0.5f)) <= 0.07f);
        }
        return false;
    }
    void Atlas() {
        const int size = Max(U(13), 8), radius = clamp(U(5), 2, size);
        if (m_atlas >= 0 && size == m_cell && radius == m_radius) return;
        m_cell = size; m_radius = radius;
        const int pitch = size + 2, rows = (G_COUNT + G_COLUMNS - 1) / G_COLUMNS; // a clear texel around each
        m_side = 64; while (m_side < pitch * G_COLUMNS || m_side < pitch * rows) m_side *= 2;
        std::vector<unsigned char> rgba((size_t)m_side * m_side * 4, 255);
        for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 0;
        for (int glyph = 0; glyph < G_COUNT; ++glyph) {
            const int ox = (glyph % G_COLUMNS) * pitch + 1, oy = (glyph / G_COLUMNS) * pitch + 1;
            const float unit = glyph == G_CORNER ? (float)radius : (float)size;
            for (int y = 0; y < size; ++y) for (int x = 0; x < size; ++x) {
                int hits = 0;
                for (int sy = 0; sy < 4; ++sy) for (int sx = 0; sx < 4; ++sx)
                    hits += Inside(glyph, (x + (sx + 0.5f) / 4) / unit, (y + (sy + 0.5f) / 4) / unit) ? 1 : 0;
                rgba[((size_t)(oy + y) * m_side + ox + x) * 4 + 3] = (unsigned char)(hits * 255 / 16);
            }
        }
        // A new texture for a new size: the surface writes into the one it has, whatever size that was made with.
        if (m_atlas >= 0) vgui::surface()->DestroyTextureID(m_atlas);
        m_atlas = vgui::surface()->CreateNewTextureID(true);
        vgui::surface()->DrawSetTextureRGBA(m_atlas, &rgba[0], m_side, m_side, 1, true);
    }
    static void Colour(int r, int g, int b, int a) { vgui::surface()->DrawSetColor(r, g, b, a); }
    void Glyph(int glyph, int x, int y) {
        const int pitch = m_cell + 2;
        const float s = ((glyph % G_COLUMNS) * pitch + 1) / (float)m_side, t = ((glyph / G_COLUMNS) * pitch + 1) / (float)m_side, d = m_cell / (float)m_side;
        vgui::surface()->DrawSetTexture(m_atlas);
        vgui::surface()->DrawTexturedSubRect(x, y, x + m_cell, y + m_cell, s, t, s + d, t + d);
    }
    // A filled rectangle with round corners: the corner glyph four ways, and three bands that never overlap.
    void Round(const Rect& r, int radius) {
        radius = Min(radius, Min(r.x1 - r.x0, r.y1 - r.y0) / 2);
        if (radius < 2) { vgui::surface()->DrawFilledRect(r.x0, r.y0, r.x1, r.y1); return; }
        const float a = 1.0f / m_side, b = (1 + m_radius) / (float)m_side;
        vgui::surface()->DrawSetTexture(m_atlas);
        vgui::surface()->DrawTexturedSubRect(r.x0, r.y0, r.x0 + radius, r.y0 + radius, a, a, b, b);
        vgui::surface()->DrawTexturedSubRect(r.x1 - radius, r.y0, r.x1, r.y0 + radius, b, a, a, b);
        vgui::surface()->DrawTexturedSubRect(r.x0, r.y1 - radius, r.x0 + radius, r.y1, a, b, b, a);
        vgui::surface()->DrawTexturedSubRect(r.x1 - radius, r.y1 - radius, r.x1, r.y1, b, b, a, a);
        vgui::surface()->DrawFilledRect(r.x0 + radius, r.y0, r.x1 - radius, r.y0 + radius);
        vgui::surface()->DrawFilledRect(r.x0, r.y0 + radius, r.x1, r.y1 - radius);
        vgui::surface()->DrawFilledRect(r.x0 + radius, r.y1 - radius, r.x1 - radius, r.y1);
    }
    // GorDIN (the mod's own, with Cyrillic), or a system sans-serif, at the pixel sizes the layout asks for.
    vgui::HFont Font(int tall) {
        tall = clamp(tall, 9, 64);
        int at = 0;
        while (at < m_fontCount && m_fontTall[at] != tall) ++at;
        // A font made in code loses its glyphs when the engine resets its font caches (a resolution change):
        // it gets them again, on the handle it has.
        if (at < m_fontCount && vgui::surface()->GetFontTall(m_font[at]) > 0) return m_font[at];
#ifdef WIN32
        static const char* const names[] = { "GorDIN", "Tahoma", "DejaVu Sans", "Liberation Sans", "Arial" };
        const char* const* list = names;
        const int listCount = ARRAYSIZE(names);
#else
        // GorDIN omits Cyrillic Ы/Э/ы/э/Ё/ё; on Linux FreeType lacks GDI font-linking for missing glyphs.
        static const char* const enNames[] = { "GorDIN", "DejaVu Sans", "Liberation Sans", "Noto Sans", "Arial" };
        static const char* const ruNames[] = { "DejaVu Sans", "Liberation Sans", "Noto Sans", "Arial", "GorDIN" };
        const char* const* list = GhBar::IsRussian() ? ruNames : enNames;
        const int listCount = GhBar::IsRussian() ? ARRAYSIZE(ruNames) : ARRAYSIZE(enNames);
#endif
        const vgui::HFont font = at < m_fontCount ? m_font[at] : vgui::surface()->CreateFont();
        for (int i = 0; i < listCount; ++i)
            if (vgui::surface()->SetFontGlyphSet(font, list[i], tall, 500, 0, 0, vgui::ISurface::FONTFLAG_ANTIALIAS)) break;
        if (at == m_fontCount) {
            if (m_fontCount == ARRAYSIZE(m_font)) m_fontCount = 0; // another screen size: start over
            at = m_fontCount++; m_fontTall[at] = tall;
        }
        m_font[at] = font;
        return font;
    }
    static int Wide(vgui::HFont font, const wchar_t* text) { int w = 0, h = 0; vgui::surface()->GetTextSize(font, text, w, h); return w; }
    // Text with its middle at y; accent: the mod's amber.
    static void Text(vgui::HFont font, int x, int y, const wchar_t* text, int bright, bool accent) {
        vgui::surface()->DrawSetTextFont(font);
        if (accent) vgui::surface()->DrawSetTextColor(255, 192, 64, 255);
        else vgui::surface()->DrawSetTextColor(bright, bright, bright, 255);
        vgui::surface()->DrawSetTextPos(x, y - vgui::surface()->GetFontTall(font) / 2);
        vgui::surface()->DrawPrintText(text, (int)wcslen(text));
    }
    static void Widen(const char* text, wchar_t* out, int chars) {
        int i = 0;
        for (; text[i] && i + 1 < chars; ++i) out[i] = (unsigned char)text[i];
        out[i] = 0;
    }
    int m_atlas, m_cell, m_radius, m_side; // the glyph texture, a glyph's size and the corner's radius in it
    int m_hover, m_hoverX;
    float m_u;
    vgui::HFont m_font[8]; int m_fontTall[8], m_fontCount;
    int m_bottom;
    Rect m_rect[HIT_COUNT]; // HIT_NONE: the bar itself
};
static CGhDemoBar* s_GhDemoBar = NULL;

// GhDemoUpdate, every frame.
void GhDemoBarUpdate() {
    using namespace GhBar;
    static bool was = false;
    const bool on = On();
    if (!on && was) {
        s_camera = CAM_RECORDED; s_cursor = s_help = false;
        if (!g_GhDemoPlayback.IsActive() && !engine->IsPlayingDemo()) g_GhDemoPlayback.Pause(false); // a plain demo's pause ends with it
    }
    if (on) {
        Build();
        // The game's menu over a demo that plays takes the cursor. (Between a playlist's segments the menu is
        // up as well, behind the held frame: the cursor stays the bar's there.)
        if (enginevgui->IsGameUIVisible() && engine->IsPlayingDemo() && engine->IsInGame() && !engine->IsDrawingLoadingImage()) s_cursor = false;
        // A new map: the free camera starts from the player again (where it was belongs to the map before),
        // and stays on the player until that map is on the screen.
        char map[32] = "";
        if (Active()) Q_strncpy(map, g_GhDemoPlayback.Entry(g_GhDemoPlayback.CurrentIndex()).map, sizeof(map));
        if (!was || Q_stricmp(map, s_anchorMap)) { Q_strncpy(s_anchorMap, map, sizeof(s_anchorMap)); s_anchor = true; }
        if (s_anchor && engine->IsPlayingDemo() && engine->IsInGame() && (!Active() || g_GhDemoPlayback.Presented())) {
            s_anchor = false; s_anchorUntil = Plat_FloatTime() + 0.3;
        }
        if (!was) s_hidden = false; // a playback that starts shows its bar
    }
    was = on;
    // The player's model shows in the bar's cameras and hides in the recorded view. An entity keeps whether it
    // is drawn, so the player is told when that changes.
    static bool third = false;
    const bool wants = GhDemoBarCamera() != 0;
    if (wants || third) {
        C_BasePlayer* player = C_BasePlayer::GetLocalPlayer();
        if (player && player->ShouldDraw() != player->IsVisible()) {
            player->ThirdPersonSwitch(wants);
            if (C_BaseCombatWeapon* weapon = player->GetActiveWeapon()) weapon->UpdateVisibility();
        }
        if (player || !wants) third = wants;
    }
    if (!s_GhDemoBar && on && enginevgui) s_GhDemoBar = new CGhDemoBar;
    if (s_GhDemoBar) s_GhDemoBar->Refresh(on && (!s_hidden || s_cursor) && !enginevgui->IsGameUIVisible(), on && s_cursor);
}
int GhDemoBarBottom() { return s_GhDemoBar && s_GhDemoBar->IsVisible() ? s_GhDemoBar->Bottom() : 0; }
// The camera of view.cpp and c_baseplayer.cpp: 0 the recorded view, 1 around the player, 2 free.
int GhDemoBarCamera() { return engine->IsPlayingDemo() && GhBar::On() ? GhBar::s_camera : 0; } // asked for every entity: the cheap test first
// view.cpp: the free camera is put back on the player (a new map, until it is on the screen).
bool GhDemoBarCameraAnchor() { return GhBar::s_anchor || Plat_FloatTime() < GhBar::s_anchorUntil; }
// view.cpp: how fast the free camera flies, times its base speed.
float GhDemoBarFlySpeed() { return GhBar::kFly[GhBar::s_fly]; }
// The engine's demoui (Shift+F2) while the bar is on: it hides and shows the bar, and the engine's window stays shut.
bool GhDemoBarToggle() {
    if (!GhBar::On()) return false;
    GhBar::s_hidden = !GhBar::s_hidden;
    if (GhBar::s_hidden) GhBar::s_cursor = false;
    return true;
}
// ClientModeShared::KeyInput: true when the key was the viewer's, and the game never sees it.
bool GhDemoBarKey(int down, int key) {
    using namespace GhBar;
    if (!down || !On() || engine->Con_IsVisible() || enginevgui->IsGameUIVisible()) return false;
    Build(); // a key can come before the bar's first frame
    switch (key) {
    case KEY_SPACE: Pause(); return true;
    case KEY_R: g_GhDemoPlayback.Seek(0, 0); return true;
    case KEY_E: g_GhDemoPlayback.StepTick(1); return true;
    case KEY_Q: g_GhDemoPlayback.StepTick(-1); return true;
    case KEY_W: case KEY_S: case KEY_D: case KEY_A:
        if (s_camera == CAM_FREE) return false; // the free camera flies on the movement keys
        if (key == KEY_W || key == KEY_S) Map(key == KEY_W ? 1 : -1);
        else SeekTicks((int)((key == KEY_D ? 5.0f : -5.0f) / TickSeconds()));
        return true;
    case MOUSE_WHEEL_UP: Wheel(1); return true;
    case MOUSE_WHEEL_DOWN: Wheel(-1); return true;
    case KEY_P: gh_demo_path.SetValue(!gh_demo_path.GetBool()); return true; // gh_demo_path.h
    case MOUSE_LEFT: s_camera = (s_camera + 1) % CAM_COUNT; return true;
    case MOUSE_RIGHT: s_cursor = true; s_hidden = false; return true;
    default: return false;
    }
}

CON_COMMAND_F(gh_demo_bar_do, "The viewer bar's actions, for binds: pause, start, map_next, map_prev, tick_next, tick_prev, "
    "forward, back, faster, slower, wheel_up, wheel_down, camera, cursor, help, path, hide, seek <0..1>, state.", FCVAR_DONTRECORD) {
    using namespace GhBar;
    if (!On() || args.ArgC() < 2) return;
    Build(); // the command can come before the bar's first frame
    const char* what = args.Arg(1);
    if (!Q_stricmp(what, "pause")) Pause();
    else if (!Q_stricmp(what, "start")) g_GhDemoPlayback.Seek(0, 0);
    else if (!Q_stricmp(what, "map_next")) Map(1);
    else if (!Q_stricmp(what, "map_prev")) Map(-1);
    else if (!Q_stricmp(what, "tick_next")) g_GhDemoPlayback.StepTick(1);
    else if (!Q_stricmp(what, "tick_prev")) g_GhDemoPlayback.StepTick(-1);
    else if (!Q_stricmp(what, "forward")) SeekTicks((int)(5.0f / TickSeconds()));
    else if (!Q_stricmp(what, "back")) SeekTicks((int)(-5.0f / TickSeconds()));
    else if (!Q_stricmp(what, "faster")) Speed(1);
    else if (!Q_stricmp(what, "slower")) Speed(-1);
    else if (!Q_stricmp(what, "wheel_up")) Wheel(1);
    else if (!Q_stricmp(what, "wheel_down")) Wheel(-1);
    else if (!Q_stricmp(what, "camera")) s_camera = (s_camera + 1) % CAM_COUNT;
    else if (!Q_stricmp(what, "cursor")) { s_cursor = !s_cursor; if (s_cursor) s_hidden = false; }
    else if (!Q_stricmp(what, "help")) s_help = !s_help;
    else if (!Q_stricmp(what, "path")) gh_demo_path.SetValue(!gh_demo_path.GetBool());
    else if (!Q_stricmp(what, "hide")) GhDemoBarToggle();
    else if (!Q_stricmp(what, "seek") && args.ArgC() == 3) SeekTo((float)atof(args.Arg(2)));
    else if (!Q_stricmp(what, "click") && args.ArgC() == 4 && s_GhDemoBar) s_GhDemoBar->Click(atoi(args.Arg(2)), atoi(args.Arg(3))); // a press at x y
    else if (!Q_stricmp(what, "state")) {
        Build();
        Msg("[GH bar] segment %d/%d map %s span %d/%d tick %d/%d at %.3f/%.3f paused %d speed %g camera %d fly %g hidden %d cursor %d playing %d seeking %d\n",
            Active() ? (int)Index() + 1 : 1, Active() ? (int)g_GhDemoPlayback.Count() : 1,
            Active() ? g_GhDemoPlayback.Entry(Index()).map : "-",
            Active() ? SpanOf(Index()) + 1 : 1, Active() ? (int)s_spans.size() : 1,
            engine->GetDemoPlaybackTick(), engine->GetDemoPlaybackTotalTicks(), Position(), Total(),
            g_GhDemoPlayback.Paused() ? 1 : 0, SpeedNow(), s_camera, kFly[s_fly], s_hidden ? 1 : 0, s_cursor ? 1 : 0,
            engine->IsPlayingDemo() ? 1 : 0, g_GhDemoPlayback.Seeking() ? 1 : 0);
        if (args.ArgC() == 3 && s_GhDemoBar) s_GhDemoBar->PrintLayout(); // state rects: where the buttons are
        if (gh_demo_path.GetBool()) Msg("[GH path] samples %d landings %d read %d\n", GhPath::s_samples.Count(), GhPath::s_landings.Count(), GhPath::s_done ? 1 : 0);
    }
}
