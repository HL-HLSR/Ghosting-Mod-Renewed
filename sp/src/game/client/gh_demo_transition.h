#pragma once
#include "ienginevgui.h"
#include "vgui_controls/Panel.h"
#include "vgui/ISurface.h"
#include "vgui/IInput.h"
#include "vgui/IPanel.h"
#include "vgui/Cursor.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "materialsystem/MaterialSystemUtil.h"
#include "materialsystem/itexture.h"

static ConVar gh_demo_seamless("gh_demo_seamless", "1", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Hold the last gameplay frame during automatic demo transitions.");

// Full-screen, top-most popup that shows the last rendered gameplay frame while
// gh_playdemo loads the next segment.
//
// While the engine loads, its loading dialog restricts painting to itself, so
// covering the loading screen needs ISurface::RestrictPaintToSinglePanel. The
// material-system surface also makes the restricted panel the app-modal
// surface and does NOT undo that when the restriction is lifted: the panel
// therefore releases that modal state itself the moment it stops holding.
// (Before, it never did, so every later click, menu button and the console
// went to this hidden panel - input was dead during and after playback.)
// While holding it overrides the cursor with "none" (the loading dialog would
// show an arrow) and releases that override with the modal state; it never
// takes mouse or keyboard input.
class CGhDemoTransition : public vgui::Panel {
public:
    CGhDemoTransition() : vgui::Panel(NULL, "GhDemoTransition"), m_id(-1), m_haveFrame(false), m_holding(false), m_cursorOverride(false), m_settleFrames(0) {
        SetParent(enginevgui->GetPanel(PANEL_ROOT));
        MakePopup(false, false);
        // Painted after ordinary popups whenever painting is not restricted.
        vgui::ipanel()->SetTopmostPopup(GetVPanel(), true);
        SetKeyBoardInputEnabled(false);
        SetMouseInputEnabled(false);
        SetPaintBackgroundEnabled(false); SetPaintBorderEnabled(false);
        SetZPos(100000); SetVisible(false);
        // Allocate before rendering, so creating an RT cannot reset materials
        // while the first gameplay frame is being copied.
        EnsureResources();
    }
    ~CGhDemoTransition() {
        Clear();
        if (m_id >= 0) vgui::surface()->DestroyTextureID(m_id);
        m_material.Shutdown(); m_texture.Shutdown(true);
    }
    void Capture() {
        if (m_holding) return; // keep the frozen frame while the new segment settles
        if (!m_texture.IsValid() || m_texture->IsError() || m_id < 0) return;
        int width, height; engine->GetScreenSize(width, height);
        CMatRenderContextPtr context(materials);
        context->CopyRenderTargetToTextureEx(m_texture, 0, NULL, NULL);
        if (!m_haveFrame) DevMsg("[GH demos] Captured gameplay frame %dx%d.\n", width, height);
        m_haveFrame = true;
        BeginFrame();
    }
    void EnsureResources() {
        if (!m_texture.IsValid()) {
            int width, height; engine->GetScreenSize(width, height);
            m_texture.Init(materials->CreateNamedRenderTargetTextureEx("_rt_GhDemoLastFrame", width, height,
                RT_SIZE_FULL_FRAME_BUFFER, materials->GetBackBufferFormat(), MATERIAL_RT_DEPTH_NONE,
                TEXTUREFLAGS_CLAMPS | TEXTUREFLAGS_CLAMPT, 0));
            if (!m_texture.IsValid() || m_texture->IsError()) return;
            KeyValues* kv = new KeyValues("UnlitGeneric");
            kv->SetString("$basetexture", "_rt_GhDemoLastFrame");
            kv->SetInt("$ignorez", 1); kv->SetInt("$nofog", 1); kv->SetInt("$nocull", 1);
            // Opaque: the copied back buffer's alpha channel holds the depth/fog
            // values Source writes to destination alpha, not coverage. Reading it
            // ($vertexalpha) made the held frame partly see-through, so distant
            // parts - often the screen sides - showed the black screen behind.
            kv->SetInt("$vertexcolor", 1);
            m_material.Init("GhDemoLastFrame", kv);
            m_id = vgui::surface()->CreateNewTextureID();
            g_pMatSystemSurface->DrawSetTextureMaterial(m_id, m_material);
        }
    }
    void Hold() {
        if (!m_haveFrame || !gh_demo_seamless.GetBool()) { BeginFrame(); return; }
        int width, height; engine->GetScreenSize(width, height);
        SetBounds(0, 0, width, height);
        SetVisible(true); MoveToFront();
        m_holding = true;
        if (!vgui::input()->GetCursorOveride()) {
            vgui::input()->SetCursorOveride(vgui::dc_none);
            m_cursorOverride = true;
        }
        m_settleFrames = kSettleFrames;
        vgui::surface()->RestrictPaintToSinglePanel(GetVPanel());
    }
    // A frame of the newly started segment. Its first frames can still show
    // the view from before the first snapshot (a one-frame flash of another
    // place), so the hold ends a few frames later.
    void DemoFrame() {
        if (m_holding && m_settleFrames > 0) { --m_settleFrames; return; }
        BeginFrame();
    }
    void Clear() {
        BeginFrame();
        m_haveFrame = false;
    }
    void BeginFrame() {
        if (m_holding) {
            m_holding = false;
            vgui::surface()->RestrictPaintToSinglePanel(0);
            SetVisible(false);
        }
        ReleaseModal();
    }
protected:
    void OnThink() {
        if (m_holding) {
            MoveToFront();
            vgui::surface()->RestrictPaintToSinglePanel(GetVPanel());
        }
    }
    void Paint() {
        if (m_id < 0 || !m_haveFrame) return;
        int width, height; GetSize(width, height);
        // Capture() stretches the whole back buffer over the whole texture.
        vgui::surface()->DrawSetColor(255, 255, 255, 255);
        vgui::surface()->DrawSetTexture(m_id);
        vgui::surface()->DrawTexturedRect(0, 0, width, height);
    }
private:
    // Never keep input captive. (The engine may restrict painting for its own
    // dialogs; only a modal state that is ours is released.)
    void ReleaseModal() {
        if (vgui::input()->GetAppModalSurface() == GetVPanel())
            vgui::input()->SetAppModalSurface(0);
        if (m_cursorOverride) {
            if (vgui::input()->GetCursorOveride() == vgui::dc_none) vgui::input()->SetCursorOveride(0);
            m_cursorOverride = false;
        }
    }

    enum { kSettleFrames = 3 };
    int m_id;
    bool m_haveFrame, m_holding, m_cursorOverride;
    int m_settleFrames;
    CTextureReference m_texture;
    CMaterialReference m_material;
};
