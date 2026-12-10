#pragma once
// Verifies GHRD runtime data while a demo plays and shows the result.
#include "gh_demo_rd.h"
#include "gh_demo_hud_clock.h"
#include "gh_demo_viewer_state.h"
#include "gh_verify_api.h"
#include "ienginevgui.h"
#include "vgui_controls/Panel.h"
#include "vgui/ISurface.h"
#include "vgui/IScheme.h"
#include "vgui/ILocalize.h"

static ConVar gh_demo_overlay("gh_demo_overlay", "1", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "The GH runtime-data check during demo playback: 0 = never drawn, 1 = only a problem (broken data, anti-cheat events), 2 = the status lines always.");
void GhDemoRenderTimerEvent(unsigned event, float timer); // gh_demo_render.h

class CGhDemoRdView {
public:
    CGhDemoRdView() { Reset(); }

    // A new playback session (gh_playdemo or a plain playdemo).
    void Reset() {
        m_hudClock.Reset();
        m_anchored = false;
        m_nextSeq = 0;
        memset(m_prevMac, 0, sizeof(m_prevMac));
        m_records = m_bad = m_gaps = m_detections = m_carried = m_unchecked = 0;
        m_segment = 0;
        m_t = m_timer = 0;
        m_heartbeat.Reset();
        m_seenAny = false;
        m_finished = false;
        m_skipped = false;
        m_hasRun = false;
        m_parts.RemoveAll();
        m_held.RemoveAll();
        m_status[0] = m_event[0] = m_map[0] = 0;
        m_eventTime = 0;
    }
    // gh_demo_next/prev: a fresh mid-run view. The chain re-anchors on the next
    // SEGMENT_BEGIN; the recorded HUD clock and the heartbeat baseline start
    // over (they belong to the chain position: stepping back must not look like
    // a timer reset). What was already found - bad records, gaps, detections,
    // the last event - stays on the overlay for the rest of the playback.
    void Reanchor() {
        m_hudClock.Reset();
        m_heartbeat.Reset();
        m_anchored = false;
        m_held.RemoveAll();
        m_parts.RemoveAll();
    }
    bool Any() const { return m_seenAny; }
    bool Intact() const { return m_seenAny && m_bad == 0 && m_gaps == 0; } // the overlay's "INTACT"
    bool GetRecordedHudTime(float& seconds) {
        m_hudClock.PlaybackTick(engine->GetDemoPlaybackTick());
        return m_hudClock.Get(seconds);
    }
    // gh_playdemo skipped segments (one-tick save/load spam). Their files were
    // SHA-checked, but their records are not seen here: the next SEGMENT_BEGIN
    // re-anchors the chain instead of reporting a gap.
    void SegmentsSkipped() { m_skipped = true; }

    void OnChunk(const char* text) {
        m_hudClock.PlaybackTick(engine->GetDemoPlaybackTick());
        unsigned char bytes[GhRd::CHUNK_HEADER + GhRd::CHUNK_PAYLOAD];
        const int length = GhCrypto::Base64UrlDecode(text, bytes, sizeof(bytes));
        GhRd::Chunk chunk;
        if (length <= 0 || !GhRd::ParseChunk(bytes, (size_t)length, &chunk)) { ++m_bad; m_hudClock.Invalidate(); return; }
        m_seenAny = true;
        if (chunk.parts == 1) { Record(chunk.seq, chunk.data, chunk.length); return; }
        // Collect the parts of one record (they are emitted back to back).
        for (int i = 0; i < m_parts.Count(); ++i) {
            if (m_parts[i].seq == chunk.seq && m_parts[i].part == chunk.part) return; // duplicate
        }
        if (m_parts.Count() >= 256) m_parts.Remove(0);
        const int index = m_parts.AddToTail();
        m_parts[index].seq = chunk.seq;
        m_parts[index].part = chunk.part;
        m_parts[index].parts = chunk.parts;
        m_parts[index].length = (int)chunk.length;
        memcpy(m_parts[index].data, chunk.data, chunk.length);
        int have = 0;
        for (int i = 0; i < m_parts.Count(); ++i) if (m_parts[i].seq == chunk.seq) ++have;
        if (have < chunk.parts) return;
        unsigned char record[GhRd::MAX_RECORD];
        size_t size = 0;
        for (int part = 0; part < chunk.parts; ++part) {
            for (int i = 0; i < m_parts.Count(); ++i) {
                if (m_parts[i].seq == chunk.seq && m_parts[i].part == part) {
                    memcpy(record + size, m_parts[i].data, m_parts[i].length);
                    size += m_parts[i].length;
                }
            }
        }
        for (int i = m_parts.Count() - 1; i >= 0; --i) if (m_parts[i].seq == chunk.seq) m_parts.Remove(i);
        Record(chunk.seq, record, size);
    }

    void Paint(int screenWide, int screenTall, vgui::HFont font) {
        const int mode = gh_demo_overlay.GetInt();
        if (mode <= 0 || !m_seenAny || font == vgui::INVALID_FONT) return;
        char line1[160], line2[160];
        const bool ok = m_bad == 0 && m_gaps == 0;
        // Owner 2026-12-10: the all-good status is not on the screen. 1 is every player's saved value, so it now
        // means "a problem only"; the render's stamp (gh_demo_render.h) asks for 2.
        if (mode < 2 && ok && !m_detections && !(m_event[0] && Plat_FloatTime() - m_eventTime < 6.0)) return;
        // "Intact" is an integrity seal (nothing edited, cut or reordered), not
        // proof of a legitimate run. The chain MACs are checked only by the
        // verification module (gh_verify_api.h): without it, "UNVERIFIED".
        Q_snprintf(line1, sizeof(line1), "GH DEMO DATA: %s  seg %d  %d records%s",
            ok ? (m_unchecked ? "UNVERIFIED" : "INTACT") : "BROKEN", m_segment, m_records,
            m_carried ? " (joined mid-run)" : "");
        const int minutes = (int)(m_timer / 60.0f);
        Q_snprintf(line2, sizeof(line2), "timer %d:%06.3f   %s%s", minutes, m_timer - minutes * 60.0f,
            m_map, m_detections ? "   ANTI-CHEAT EVENTS RECORDED" : "");
        const Color good(120, 230, 140, 230), bad(255, 80, 80, 255), text(230, 230, 230, 230);
        DrawText(screenWide, 8, line1, font, ok ? good : bad);
        DrawText(screenWide, 8 + vgui::surface()->GetFontTall(font), line2, font, m_detections ? bad : text);
        if (m_event[0] && Plat_FloatTime() - m_eventTime < 6.0)
            DrawText(screenWide, 8 + 2 * vgui::surface()->GetFontTall(font), m_event, font, bad);
    }

private:
    struct Part { unsigned seq; int part, parts, length; unsigned char data[GhRd::CHUNK_PAYLOAD]; };
    struct Held { unsigned seq; int length; unsigned char data[GhRd::MAX_RECORD]; };

    static void DrawText(int screenWide, int y, const char* text, vgui::HFont font, const Color& color) {
        wchar_t wide[160];
        g_pVGuiLocalize->ConvertANSIToUnicode(text, wide, sizeof(wide));
        int w = 0, h = 0;
        vgui::surface()->GetTextSize(font, wide, w, h);
        vgui::surface()->DrawSetTextFont(font);
        vgui::surface()->DrawSetTextColor(0, 0, 0, color.a());
        vgui::surface()->DrawSetTextPos(screenWide - w - 9, y + 1);
        vgui::surface()->DrawPrintText(wide, wcslen(wide));
        vgui::surface()->DrawSetTextColor(color);
        vgui::surface()->DrawSetTextPos(screenWide - w - 10, y);
        vgui::surface()->DrawPrintText(wide, wcslen(wide));
    }

    // Console gets every event; the overlay only shows alarms.
    void Note(const char* text, bool alarm) {
        if (alarm) {
            Q_strncpy(m_event, text, sizeof(m_event));
            m_eventTime = Plat_FloatTime();
        }
        if (alarm) ConColorMsg(Color(255, 90, 90, 255), "[GH demo data] %s\n", text);
        else Msg("[GH demo data] %s\n", text);
    }

    void Record(unsigned seq, const unsigned char* record, size_t length) {
        if (length < 3 + GhRd::MAC_BYTES) { ++m_bad; m_hudClock.Invalidate(); return; }
        const unsigned type = record[0];
        if (!m_anchored) {
            // A playback that starts mid-run can only anchor on SEGMENT_BEGIN,
            // whose body carries the previous MAC.
            if (type != GhRd::SEGMENT_BEGIN) { ++m_carried; return; }
            if (!AnchorFromBegin(seq, record, length)) { ++m_bad; m_hudClock.Invalidate(); return; }
        }
        if (seq < m_nextSeq) return; // re-delivered after a load
        if (seq > m_nextSeq && m_skipped && type == GhRd::SEGMENT_BEGIN) {
            m_held.RemoveAll();
            if (!AnchorFromBegin(seq, record, length)) { ++m_bad; m_hudClock.Invalidate(); return; }
        }
        if (seq > m_nextSeq) {
            m_hudClock.Invalidate();
            // Hold a few out-of-order records until the gap fills.
            if (m_held.Count() < 16) {
                const int index = m_held.AddToTail();
                m_held[index].seq = seq;
                m_held[index].length = (int)length;
                memcpy(m_held[index].data, record, length);
                return;
            }
            // Give up on the gap; re-anchor on a SEGMENT_BEGIN if possible.
            ++m_gaps;
            Note("Runtime data records are missing (chain gap)", true);
            m_held.RemoveAll();
            if (type != GhRd::SEGMENT_BEGIN || !AnchorFromBegin(seq, record, length)) { m_anchored = false; return; }
        }
        Accept(seq, record, length);
        for (bool progressed = true; progressed;) {
            progressed = false;
            for (int i = 0; i < m_held.Count(); ++i) {
                if (m_held[i].seq == m_nextSeq) {
                    Held held = m_held[i];
                    m_held.Remove(i);
                    Accept(held.seq, held.data, held.length);
                    progressed = true;
                    break;
                }
            }
        }
    }

    bool AnchorFromBegin(unsigned seq, const unsigned char* record, size_t length) {
        // SEGMENT_BEGIN body: runId[16], u16 segment, str8 file, str8 map, f32, u32, u64, prevMac[16], ...
        GhRd::Reader r(record + 3, length - 3 - GhRd::MAC_BYTES);
        unsigned char runId[16];
        r.Bytes(runId, 16); r.U16();
        char text[260];
        r.Str(text, sizeof(text), false); r.Str(text, sizeof(text), false);
        r.F32(); r.U32(); r.U64();
        unsigned char prev[GhRd::MAC_BYTES];
        if (!r.Bytes(prev, GhRd::MAC_BYTES)) return false;
        memcpy(m_prevMac, prev, sizeof(prev));
        m_nextSeq = seq;
        m_anchored = true;
        return true;
    }

    void Accept(unsigned seq, const unsigned char* record, size_t length) {
        unsigned char prev[GhRd::MAC_BYTES];
        memcpy(prev, m_prevMac, sizeof(prev));
        bool checked = false;
        const bool intact=GhRd::VerifyRecord(m_prevMac, seq, record, length, &checked);
        if (intact && !checked) ++m_unchecked;
        if (!intact) {
            ++m_bad;
            Note("Runtime data record failed its integrity check (edited or forged)", true);
            // Continue the chain from the record's own MAC so one bad record
            // does not hide everything after it.
            memcpy(m_prevMac, record + length - GhRd::MAC_BYTES, GhRd::MAC_BYTES);
            m_hudClock.Invalidate();
        }
        m_nextSeq = seq + 1;
        ++m_records;
        if(intact) {
            if(m_hudClock.Observe(seq,record,length,prev))
                Interpret(record[0], record + 3, (record[1] | (record[2] << 8)), prev);
            else { ++m_bad;Note("Invalid recorded timer data",true); }
        }
    }

    void Interpret(unsigned type, const unsigned char* body, size_t length, const unsigned char* chainPrev) {
        GhRd::Reader r(body, length);
        char a[260], b[512];
        switch (type) {
        case GhRd::SEGMENT_BEGIN: {
            unsigned char runId[16]; r.Bytes(runId, 16);
            // One playback is one run. The verification module holds a run's segments to one chain key by this id
            // (the old key is public), so a segment under another id among them is foreign, not a new run.
            if (!m_hasRun) { memcpy(m_runId, runId, sizeof(m_runId)); m_hasRun = true; }
            else if (memcmp(m_runId, runId, sizeof(m_runId))) {
                ++m_gaps;
                Note("Segment belongs to another run (foreign segment)", true);
            }
            m_segment = r.U16();
            r.Str(a, sizeof(a), false);
            r.Str(m_map, sizeof(m_map), false);
            m_t = r.F32(); r.U32(); r.U64();
            unsigned char prev[GhRd::MAC_BYTES]; r.Bytes(prev, sizeof(prev));
            if (m_skipped) m_skipped = false; // re-anchored after skipped segments
            else if (memcmp(prev, chainPrev, GhRd::MAC_BYTES)) {
                ++m_gaps;
                Note("Segment does not continue the previous one (missing or foreign segment)", true);
            }
            r.Str(b, sizeof(b), false);
            Msg("[GH demo data] segment %d: %s (%s), build %s\n", m_segment, a, m_map, b);
            break;
        }
        case GhRd::HEARTBEAT: {
            const float t = r.F32(), timer = r.F32();
            // Run clock and timer only ever move forward during a run (loads
            // freeze them). Going back means the clock was reset mid-run.
            if (m_heartbeat.Observe(t, timer)) {
                Note("Timer was reset during the run", true);
                ++m_detections;
            }
            m_t = t; m_timer = timer;
            break;
        }
        case GhRd::CVAR:
        case GhRd::COMMAND:
        case GhRd::DETECTION: {
            // The anti-cheat records: the verification module says what to show; silent without it.
            char line[800];
            const int shown = GhVerify()->DescribeGhrdRecord(type, body, (int)length, line, sizeof(line));
            if (shown) {
                line[sizeof(line) - 1] = 0;
                Note(line, shown == 2);
                if (shown == 2) ++m_detections;
            }
            break;
        }
        case GhRd::TIMER: {
            m_t = r.F32(); const unsigned event = r.U8(); m_timer = r.F32(); r.Str(a, sizeof(a), false);
            GhDemoRenderTimerEvent(event, m_timer);
            if (event == GhRd::TIMER_START) { Note("run started", false); m_heartbeat.Reset(); }
            else if (event == GhRd::TIMER_FINISH) {
                char line[96]; const int minutes = (int)(m_timer / 60.0f);
                Q_snprintf(line, sizeof(line), "run finished: %d:%06.3f", minutes, m_timer - minutes * 60.0f);
                Note(line, false);
            }
            break;
        }
        case GhRd::RUN_END: {
            m_t = r.F32(); m_timer = r.F32();
            m_finished = true;
            break;
        }
        default:
            break;
        }
    }

    bool m_anchored, m_seenAny, m_finished, m_skipped;
    bool m_hasRun; unsigned char m_runId[16]; // the run id of this playback's first SEGMENT_BEGIN
    unsigned m_nextSeq;
    unsigned char m_prevMac[GhRd::MAC_BYTES];
    int m_records, m_bad, m_gaps, m_detections, m_carried, m_unchecked, m_segment;
    float m_t, m_timer;
    GhViewer::HeartbeatWatch m_heartbeat; // the last heartbeat of this chain position
    GhDemoHud::Clock m_hudClock;
    double m_eventTime;
    CUtlVector<Part> m_parts;
    CUtlVector<Held> m_held;
    char m_status[128], m_event[200], m_map[64];
};

static CGhDemoRdView g_GhDemoRdView;

void GhDemoRuntimeDataPlayback(const char* chunk) { g_GhDemoRdView.OnChunk(chunk); }

int GhDemoBarBottom(); // gh_demo_bar.h: where the viewer bar ends, 0 without it

// Small always-on-top popup used only while a demo plays.
class CGhDemoOverlay : public vgui::Panel {
public:
    CGhDemoOverlay() : vgui::Panel(NULL, "GhDemoOverlay"), m_font(vgui::INVALID_FONT) {
        SetParent(enginevgui->GetPanel(PANEL_ROOT));
        SetMouseInputEnabled(false); SetKeyBoardInputEnabled(false);
        SetPaintBackgroundEnabled(false); SetPaintBorderEnabled(false);
        SetVisible(false);
        SetScheme("ClientScheme");
    }
    void Refresh() {
        const bool show = engine->IsPlayingDemo() && gh_demo_overlay.GetBool() && g_GhDemoRdView.Any();
        if (show != IsVisible()) SetVisible(show);
        if (show) {
            int w, h; engine->GetScreenSize(w, h);
            SetBounds(0, GhDemoBarBottom(), w, h / 4);
            MoveToFront();
        }
    }
protected:
    void ApplySchemeSettings(vgui::IScheme* scheme) {
        vgui::Panel::ApplySchemeSettings(scheme);
        m_font = scheme->GetFont("DefaultSmall", true);
        SetPaintBackgroundEnabled(false);
    }
    void Paint() {
        int w, h; GetSize(w, h);
        g_GhDemoRdView.Paint(w, h, m_font);
    }
private:
    vgui::HFont m_font;
};
