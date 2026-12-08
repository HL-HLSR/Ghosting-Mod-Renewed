// The path ahead while a demo plays (gh_demo_path 1; P on the viewer bar).
//
// A demo stores, with every packet, where the engine puts the player at that tick: the packet's command info holds
// the player's origin, his feet (CPrediction::GetViewOrigin when it was recorded, SetViewOrigin at playback). The
// file is read once, a little each frame, next to the demo that plays. From then on the next seconds of the way are
// known and drawn: a ribbon along the feet (green where the horizontal speed grows, red where it drops, amber where
// it stays), a ring where a fall or a jump ends on the ground, and over the ring the speed the player lands with and
// its change since the landing before.
//
// Display only: nothing is written and playback is not changed. Not in a render (-ghrender) or a timedemo. While
// the player rides a vehicle there is no path (the origin is the seat's then, relative to the vehicle).
//
// Included by cdll_client_int.cpp after gh_demo_render.h and before gh_demo_bar.h (the bar's P key).
#pragma once
#include "gh_demo_client_api.h"
#include "c_baseplayer.h"
#include "igamesystem.h"
#include "viewrender.h"
#include "hudelement.h"
#include "iclientmode.h"
#include "KeyValues.h"
#include "utlvector.h"
#include "materialsystem/imaterial.h"
#include "materialsystem/imesh.h"
#include <vgui/ISurface.h>
#include <vgui/IScheme.h>
#include <vgui_controls/Panel.h>

static ConVar gh_demo_path("gh_demo_path", "0", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "While a demo plays, draw the path ahead: where the player goes in the next seconds, where he lands and at what speed. "
    "P on the viewer bar switches it.");
static ConVar gh_demo_path_seconds("gh_demo_path_seconds", "3", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "How many seconds ahead gh_demo_path shows.", true, 0.5f, true, 10.0f);

namespace GhPath {
struct Sample { int tick; Vector at; };
struct Landing { int sample; float speed; };    // the sample the fall ended at; the horizontal speed coming down

static CUtlVector<Sample> s_samples;            // ticks go up
static CUtlVector<Landing> s_landings;          // samples go up
static char s_name[MAX_PATH] = "";
static unsigned int s_fileSize = 0;
static long s_fileTime = 0;
static FileHandle_t s_file = FILESYSTEM_INVALID_HANDLE;
static unsigned int s_at = 0;
static int s_protocol = 0;
static bool s_done = true;
static IMaterial* s_material = NULL;
static bool s_materialTried = false;

inline float TickSeconds() { return gpGlobals->interval_per_tick > 0 ? gpGlobals->interval_per_tick : 0.015f; }
// Two samples further apart than the game moves a player (sv_maxvelocity: 3500 on each axis): a teleport, or a
// vehicle's seat on one side. The path ends there.
inline bool Cut(const Sample& a, const Sample& b) {
    const float reach = 6100.0f * TickSeconds() * (b.tick - a.tick) + 1.0f;
    return (b.at - a.at).LengthSqr() > reach * reach;
}
// The horizontal speed between two samples, units a second.
inline float Speed2D(const Sample& a, const Sample& b) {
    const float dx = b.at.x - a.at.x, dy = b.at.y - a.at.y;
    return sqrtf(dx * dx + dy * dy) / ((b.tick - a.tick) * TickSeconds());
}
// What the horizontal speed does around sample i: the speed three samples on less the speed three samples back.
inline float Gain(int i) {
    const int n = s_samples.Count();
    const int a = clamp(i - 3, 1, n - 1), b = clamp(i + 3, 1, n - 1);
    return Speed2D(s_samples[b - 1], s_samples[b]) - Speed2D(s_samples[a - 1], s_samples[a]);
}

inline void Close() {
    if (s_file != FILESYSTEM_INVALID_HANDLE) { filesystem->Close(s_file); s_file = FILESYSTEM_INVALID_HANDLE; }
}
// A packet's command info: int flags, then the origin and two angles, then the same three again (the second set is
// the one playback takes when the flags say so: FDEMO_USE_ORIGIN2).
inline void Add(int tick, const unsigned char* info) {
    int flags = 0;
    memcpy(&flags, info, 4);
    Sample s;
    s.tick = tick;
    memcpy(&s.at, info + ((flags & 2) ? 40 : 4), sizeof(Vector));
    const int n = s_samples.Count();
    if (!s.at.IsValid() || (n && tick <= s_samples[n - 1].tick)) return;
    s_samples.AddToTail(s);
    if (n < 2) return;
    // A landing: the player was falling and the fall ended within one tick (the ground, or a jump right off it).
    const Sample& a = s_samples[n - 2];
    const Sample& b = s_samples[n - 1];
    const Sample& c = s_samples[n];
    if (Cut(a, b) || Cut(b, c)) return;
    const float before = (b.at.z - a.at.z) / ((b.tick - a.tick) * TickSeconds());
    const float after = (c.at.z - b.at.z) / ((c.tick - b.tick) * TickSeconds());
    if (before < -50.0f && after - before > 80.0f) {
        Landing landing;
        landing.sample = n - 1;
        landing.speed = Speed2D(a, b);
        s_landings.AddToTail(landing);
    }
}
inline bool Open() {
    s_file = filesystem->Open(s_name, "rb");    // every search path, as the engine opens a demo
    if (s_file == FILESYSTEM_INVALID_HANDLE) return false;
    unsigned char header[1072];
    s_fileSize = filesystem->Size(s_file);
    if (filesystem->Read(header, sizeof(header), s_file) != (int)sizeof(header) || memcmp(header, "HL2DEMO\0", 8)
        || (header[8] != 3 && header[8] != 4)) { Close(); return false; }
    s_protocol = header[8];
    s_at = sizeof(header);
    return true;
}
// Reads the demo's frames on for that long. The frame layout is gh_demo_playback.h's (ScanCommands): a command
// byte, the tick, [the player slot]; a packet has its command info and two sequence numbers before its data.
inline void Step(double seconds) {
    const double until = Plat_FloatTime() + seconds;
    const unsigned int slot = s_protocol >= 4 ? 1 : 0, info = 76 * (s_protocol >= 4 ? 2 : 1);
    unsigned char head[6], cmdinfo[76];
    for (int n = 1; ; ++n) {
        if (!(n & 63) && Plat_FloatTime() > until) return;     // the rest in the next frame
        if (s_fileSize - s_at < 5 + slot || filesystem->Read(head, 5 + slot, s_file) != (int)(5 + slot)) break;
        s_at += 5 + slot;
        const int cmd = head[0];
        int tick = 0;
        memcpy(&tick, head + 1, 4);
        if (cmd == 7) break;       // stop
        if (cmd == 3) continue;    // synctick: nothing after it
        unsigned int skip = 0;
        if (cmd == 1 || cmd == 2) {
            if (s_fileSize - s_at < info + 8 || filesystem->Read(cmdinfo, 76, s_file) != 76) break;
            s_at += 76;
            skip = info - 76 + 8;
            if (cmd == 2) Add(tick, cmdinfo);      // a signon packet (1) has no place yet
        }
        else if (cmd == 5) skip = 4;
        else if (cmd != 4 && cmd != 6 && cmd != 8 && !(cmd == 9 && s_protocol >= 4)) break;
        int length = 0;
        if (skip) { filesystem->Seek(s_file, (int)skip, FILESYSTEM_SEEK_CURRENT); s_at += skip; }
        if (s_fileSize - s_at < 4 || filesystem->Read(&length, 4, s_file) != 4) break;
        s_at += 4;
        if (length < 0 || (unsigned int)length > s_fileSize - s_at) break;
        filesystem->Seek(s_file, length, FILESYSTEM_SEEK_CURRENT);
        s_at += (unsigned int)length;
    }
    s_done = true;      // the end of the file, or a frame that cannot be read: what was read before it stays
    Close();
}

// CHLClient::OnDemoPlaybackStart. The same file again (the bar's way back starts the demo anew) keeps what was read.
inline void Started(const char* demo) {
    char name[MAX_PATH];
    Q_strncpy(name, demo ? demo : "", sizeof(name));
    if (name[0]) Q_DefaultExtension(name, ".dem", sizeof(name));
    const unsigned int size = name[0] ? filesystem->Size(name) : 0;
    const long time = name[0] ? filesystem->GetFileTime(name) : 0;
    if (s_done && s_samples.Count() && !Q_stricmp(name, s_name) && size == s_fileSize && time == s_fileTime) return;
    Close();
    s_samples.RemoveAll();
    s_landings.RemoveAll();
    Q_strncpy(s_name, name, sizeof(s_name));
    s_fileSize = size;
    s_fileTime = time;
    s_done = !name[0];
}
// CHLClient::OnDemoPlaybackStop: the file is let go. A read that did not finish starts over with the next demo.
inline void Stopped() {
    if (s_file == FILESYSTEM_INVALID_HANDLE) return;
    Close();
    s_samples.RemoveAll();
    s_landings.RemoveAll();
    s_name[0] = 0;
    s_done = true;
}
// GhDemoUpdate, every frame: reads on, a millisecond a frame at most, and only while the path is switched on
// (never for a render or a timedemo). Switched off in the middle of a read: the file is let go at once, and
// the read starts over when the path comes back.
inline void Update() {
    if (s_done) return;
    if (!gh_demo_path.GetBool() || !engine->IsPlayingDemo() || engine->IsPlayingTimeDemo() || CGhDemoRender::Enabled()) {
        if (s_file != FILESYSTEM_INVALID_HANDLE) { Close(); s_samples.RemoveAll(); s_landings.RemoveAll(); }
        return;
    }
    if (s_file == FILESYSTEM_INVALID_HANDLE && !Open()) { s_done = true; return; }
    Step(0.001);
}

inline bool Shown() {
    return gh_demo_path.GetBool() && engine->IsPlayingDemo() && !engine->IsPlayingTimeDemo() && !CGhDemoRender::Enabled()
        && s_samples.Count() > 1;
}
// The samples of the next seconds: first (the one the demo is at) .. last (not included), ticks now .. until.
// False: nothing to draw.
inline bool Ahead(int& first, int& last, int& now, int& until) {
    if (!Shown()) return false;
    C_BasePlayer* player = C_BasePlayer::GetLocalPlayer();
    if (!player || player->IsInAVehicle() || player->GetMoveParent()) return false;
    now = engine->GetDemoPlaybackTick();
    until = now + Max(2, (int)(gh_demo_path_seconds.GetFloat() / TickSeconds()));
    int lo = 0, hi = s_samples.Count();
    while (lo < hi) {       // the first sample at or after now
        const int mid = (lo + hi) / 2;
        if (s_samples[mid].tick < now) lo = mid + 1; else hi = mid;
    }
    first = lo;
    // Nothing read that far yet, or the demo has no packet near this tick.
    if (first >= s_samples.Count() || s_samples[first].tick > now + 8) return false;
    last = first + 1;
    while (last < s_samples.Count() && s_samples[last].tick <= until && !Cut(s_samples[last - 1], s_samples[last])) ++last;
    return last - first >= 2;
}
// The first landing at or after that sample.
inline int FirstLanding(int sample) {
    int lo = 0, hi = s_landings.Count();
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        if (s_landings[mid].sample < sample) lo = mid + 1; else hi = mid;
    }
    return lo;
}
// The landing's speed less the speed of the landing before it; false when that one is more than 2.5 seconds back.
inline bool LandingChange(int index, float& change) {
    if (index <= 0) return false;
    const Landing& here = s_landings[index];
    const Landing& before = s_landings[index - 1];
    if ((s_samples[here.sample].tick - s_samples[before.sample].tick) * TickSeconds() > 2.5f) return false;
    change = here.speed - before.speed;
    return true;
}
// How visible a point of the path is: the far third fades out.
inline float Fade(int tick, int now, int until) {
    const float u = (float)(tick - now) / Max(until - now, 1);
    return u < 0.65f ? 1.0f : clamp((1.0f - u) / 0.35f, 0.0f, 1.0f);
}

inline IMaterial* Material() {
    if (s_material || s_materialTried) return s_material;
    s_materialTried = true;
    KeyValues* vmt = new KeyValues("UnlitGeneric");
    vmt->SetString("$basetexture", "vgui/white");
    vmt->SetInt("$vertexcolor", 1);
    vmt->SetInt("$vertexalpha", 1);
    vmt->SetInt("$nocull", 1);
    vmt->SetInt("$nofog", 1);
    IMaterial* material = materials->CreateMaterial("__gh_demo_path", vmt);
    if (!material || material->IsErrorMaterial()) return NULL;
    material->IncrementReferenceCount();    // kept until the game closes
    s_material = material;
    return s_material;
}

struct Rgba { unsigned char r, g, b, a; };
// Amber where the speed stays, green where it grows, red where it drops: full colour at 8 units a second of change.
inline Rgba Tint(float change, float alpha) {
    const float t = clamp(change / 8.0f, -1.0f, 1.0f), m = fabsf(t);
    const float to[3] = { t > 0 ? 88.0f : 240.0f, t > 0 ? 235.0f : 76.0f, t > 0 ? 118.0f : 76.0f };
    const Rgba c = { (unsigned char)(255.0f + (to[0] - 255.0f) * m), (unsigned char)(214.0f + (to[1] - 214.0f) * m),
        (unsigned char)(92.0f + (to[2] - 92.0f) * m), (unsigned char)(clamp(alpha, 0.0f, 1.0f) * 180.0f) };
    return c;
}
inline void Vertex(CMeshBuilder& mesh, const Vector& at, const Rgba& c) {
    mesh.Position3fv(at.Base());
    mesh.TexCoord2f(0, 0.5f, 0.5f);
    mesh.Color4ub(c.r, c.g, c.b, c.a);
    mesh.AdvanceVertex();
}

// The game system's PostRender, in the main view: the 3D view is still set, the world's depth is there (a wall
// hides the path behind it), the weapon in the hands is drawn after.
inline void Draw() {
    int first, last, now, until;
    if (!Ahead(first, last, now, until)) return;
    IMaterial* material = Material();
    if (!material) return;
    C_BasePlayer* player = C_BasePlayer::GetLocalPlayer();
    const Vector feet = player->GetAbsOrigin();
    // The player's model is drawn a little behind the demo's tick (its place is interpolated): the ribbon starts
    // under the model, at the sample nearest to it among the last ones.
    int from = first;
    float nearest = (s_samples[first].at - feet).LengthSqr();
    for (int i = first - 1; i >= 0 && i >= first - 16 && !Cut(s_samples[i], s_samples[i + 1]); --i) {
        const float d = (s_samples[i].at - feet).LengthSqr();
        if (d < nearest) { nearest = d; from = i; }
    }
    enum { MAX_POINTS = 720, MAX_RINGS = 8, RING_PARTS = 24 };
    static Vector point[MAX_POINTS], side[MAX_POINTS];
    static Rgba colour[MAX_POINTS];
    const Vector lift(0.0f, 0.0f, 1.5f);       // over the floor the feet are on
    const int stride = (last - from + MAX_POINTS - 1) / MAX_POINTS;
    int count = 0;
    for (int i = from; i < last && count < MAX_POINTS; i += Max(stride, 1), ++count) {
        point[count] = (i == from ? feet : s_samples[i].at) + lift;
        // Comes in over the first points (under the player: the first person looks through it) and goes out
        // over the far third.
        colour[count] = Tint(Gain(i), Min(1.0f, count / 10.0f) * Fade(s_samples[i].tick, now, until));
    }
    if (count < 2) return;
    // The ribbon lies flat: its sides are across the way it goes, seen from above.
    Vector across(0.0f, 1.0f, 0.0f);
    for (int k = 0; k < count; ++k) {
        const Vector along = point[Min(k + 1, count - 1)] - point[Max(k - 1, 0)];
        const float length = sqrtf(along.x * along.x + along.y * along.y);
        if (length > 0.05f) across.Init(along.y / length, -along.x / length, 0.0f);    // straight up or down: as before
        side[k] = across * 5.0f;
    }
    int rings[MAX_RINGS], ringCount = 0;
    for (int i = FirstLanding(first); i < s_landings.Count() && s_landings[i].sample < last && ringCount < MAX_RINGS; ++i)
        rings[ringCount++] = i;

    CMatRenderContextPtr pRenderContext(materials);
    pRenderContext->MatrixMode(MATERIAL_MODEL);
    pRenderContext->PushMatrix();
    pRenderContext->LoadIdentity();
    IMesh* pMesh = pRenderContext->GetDynamicMesh(true, NULL, NULL, material);
    if (pMesh) {
        CMeshBuilder mesh;
        mesh.Begin(pMesh, MATERIAL_QUADS, count - 1 + ringCount * RING_PARTS);
        for (int k = 0; k + 1 < count; ++k) {
            Vertex(mesh, point[k] - side[k], colour[k]);
            Vertex(mesh, point[k] + side[k], colour[k]);
            Vertex(mesh, point[k + 1] + side[k + 1], colour[k + 1]);
            Vertex(mesh, point[k + 1] - side[k + 1], colour[k + 1]);
        }
        for (int r = 0; r < ringCount; ++r) {
            const Sample& at = s_samples[s_landings[rings[r]].sample];
            float change = 0.0f;
            LandingChange(rings[r], change);
            const Rgba c = Tint(change * 0.4f, Fade(at.tick, now, until));     // full colour at 20 units a second
            const Vector centre = at.at + lift;
            for (int p = 0; p < RING_PARTS; ++p) {
                const float a0 = p * (2.0f * M_PI_F / RING_PARTS), a1 = (p + 1) * (2.0f * M_PI_F / RING_PARTS);
                const Vector d0(cosf(a0), sinf(a0), 0.0f), d1(cosf(a1), sinf(a1), 0.0f);
                Vertex(mesh, centre + d0 * 13.0f, c);
                Vertex(mesh, centre + d0 * 17.0f, c);
                Vertex(mesh, centre + d1 * 17.0f, c);
                Vertex(mesh, centre + d1 * 13.0f, c);
            }
        }
        mesh.End();
        pMesh->Draw();
    }
    pRenderContext->MatrixMode(MATERIAL_MODEL);
    pRenderContext->PopMatrix();
}

// A per-frame system: PostRender goes to those only (IGameSystem::PostRenderAllSystems).
class CSystem : public CAutoGameSystemPerFrame {
public:
    CSystem() : CAutoGameSystemPerFrame("GhDemoPath") {}
    virtual void PostRender() { if (CurrentViewID() == VIEW_MAIN) Draw(); }
};
static CSystem s_system;
}

// The numbers over the landings: the speed the player lands with and, after a landing less than 2.5 seconds
// before, how much it changed since that one.
class CHudDemoPath : public CHudElement, public vgui::Panel
{
    DECLARE_CLASS_SIMPLE(CHudDemoPath, vgui::Panel);

public:
    CHudDemoPath(const char* pElementName) : CHudElement(pElementName), vgui::Panel(NULL, "HudDemoPath")
    {
        SetParent(g_pClientMode->GetViewport());
        SetPaintBackgroundEnabled(false);
        SetMouseInputEnabled(false);
        SetKeyBoardInputEnabled(false);
        m_hFont = 0;
    }
    virtual void ApplySchemeSettings(vgui::IScheme* pScheme)
    {
        BaseClass::ApplySchemeSettings(pScheme);
        m_hFont = pScheme->GetFont("HudLabelBold", true);   // as the strafe bar: never additive
        if (!m_hFont) m_hFont = pScheme->GetFont("DefaultSmall", true);
    }
    virtual bool ShouldDraw() { return GhPath::Shown() && CHudElement::ShouldDraw(); }
    virtual void Paint()
    {
        int first, last, now, until;
        if (!m_hFont || !GhPath::Ahead(first, last, now, until)) return;
        int sw, sh;
        vgui::surface()->GetScreenSize(sw, sh);
        SetBounds(0, 0, sw, sh);
        const int tall = vgui::surface()->GetFontTall(m_hFont);
        int taken[8][4], shown = 0, drawn = 0;     // the plates drawn this frame: x0, y0, x1, y1
        for (int i = GhPath::FirstLanding(first); i < GhPath::s_landings.Count() && GhPath::s_landings[i].sample < last && shown < 8; ++i, ++shown) {
            const GhPath::Landing& landing = GhPath::s_landings[i];
            const GhPath::Sample& at = GhPath::s_samples[landing.sample];
            int x = 0, y = 0;
            if (!GetVectorInScreenSpace(at.at + Vector(0.0f, 0.0f, 12.0f), x, y)) continue;    // behind the camera
            float change = 0.0f;
            wchar_t text[48];
            const bool known = GhPath::LandingChange(i, change);
            if (known) V_snwprintf(text, ARRAYSIZE(text), L"%d u/s (%+d)", (int)(landing.speed + 0.5f), (int)floorf(change + 0.5f));
            else V_snwprintf(text, ARRAYSIZE(text), L"%d u/s", (int)(landing.speed + 0.5f));
            int wide = 0, high = 0;
            vgui::surface()->GetTextSize(m_hFont, text, wide, high);
            // Far landings stand close together on the screen: a number that would cover a nearer one is left out.
            const int x0 = x - wide / 2 - tall / 3, y0 = y - tall - 1, x1 = x + wide / 2 + tall / 3, y1 = y + 2;
            bool covered = false;
            for (int k = 0; k < drawn && !covered; ++k)
                covered = x0 < taken[k][2] && x1 > taken[k][0] && y0 < taken[k][3] && y1 > taken[k][1];
            if (covered) continue;
            taken[drawn][0] = x0; taken[drawn][1] = y0; taken[drawn][2] = x1; taken[drawn][3] = y1;
            ++drawn;
            const int alpha = (int)(240.0f * GhPath::Fade(at.tick, now, until));
            const int length = (int)wcslen(text);
            // A dark plate: the number often stands over the ribbon, which has its colours.
            vgui::surface()->DrawSetColor(Color(0, 0, 0, alpha * 5 / 8));
            vgui::surface()->DrawFilledRect(x0, y0, x1, y1);
            vgui::surface()->DrawSetTextFont(m_hFont);
            vgui::surface()->DrawSetTextColor(Color(0, 0, 0, alpha * 5 / 6));
            vgui::surface()->DrawSetTextPos(x - wide / 2 + 1, y - tall + 1);
            vgui::surface()->DrawPrintText(text, length, vgui::FONT_DRAW_NONADDITIVE);
            vgui::surface()->DrawSetTextColor(!known || fabsf(change) < 0.5f ? Color(240, 240, 240, alpha)
                : change > 0.0f ? Color(120, 240, 140, alpha) : Color(255, 112, 112, alpha));
            vgui::surface()->DrawSetTextPos(x - wide / 2, y - tall);
            vgui::surface()->DrawPrintText(text, length, vgui::FONT_DRAW_NONADDITIVE);
        }
    }

private:
    vgui::HFont m_hFont;
};

DECLARE_HUDELEMENT(CHudDemoPath);
