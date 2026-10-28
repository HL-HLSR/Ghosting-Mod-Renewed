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
#include "materialsystem/materialsystem_config.h"
#include "gh_demo_viewer_state.h"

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
    CGhDemoTransition() : vgui::Panel(NULL, "GhDemoTransition"), m_id(-1), m_cursorOverride(false),m_restricted(false) {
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
        // Detach references; the material system owns the named target's final
        // deletion. Do not force DeleteIfUnreferenced while queued users may
        // still be retiring during normal client shutdown.
        m_material.Shutdown(); m_texture.Shutdown();
    }
    void Capture() {
        if(!ThreadInMainThread())return;
        if(!engine->IsActiveApp())return;
        if (m_policy.Holding()) return; // keep the frozen frame while the new segment settles
        if (!m_texture.IsValid() || m_texture->IsError() || m_id < 0) return;
        int width, height; engine->GetScreenSize(width, height);
        int backWidth=0,backHeight=0;materials->GetBackBufferDimensions(backWidth,backHeight);
        if(!GhViewer::CaptureAllowed(engine->IsActiveApp(),engine->IsDrawingLoadingImage(),
            materials->GetCurrentConfigForVideoCard().Resizing(),width,height,backWidth,backHeight,m_policy.Holding()))return;
        {
            CMatRenderContextPtr context(materials);
            context->CopyRenderTargetToTextureEx(m_texture, 0, NULL, NULL);
        } // EndRender/release before publishing capture state; no VGUI work here.
        m_policy.Captured(width,height);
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
        if(!ThreadInMainThread())return;
        if (!gh_demo_seamless.GetBool()) { BeginFrame(); return; }
        m_policy.Hold();
        OwnerFrame(false);
    }
    void ViewerEscape() {
        if(!ThreadInMainThread())return;
        m_policy.Escape();ReleasePresentation();
    }
    bool Holding() const { return m_policy.Holding(); }
    // Only the owner pump changes UI state. Readiness is a current-generation
    // valid world render, not an arbitrary count of view callbacks.
    void OwnerFrame(bool ready) {
        if(!ThreadInMainThread())return;
        if(!gh_demo_seamless.GetBool()) { BeginFrame();return; }
        int width,height;engine->GetScreenSize(width,height);
        const bool loading=engine->IsDrawingLoadingImage();
        // Escape/console belongs to the viewer. Never re-hide their UI or
        // reacquire a modal/cursor lease after they interrupt this transition.
        const bool viewerUI=m_escape.Observe(vgui::input()->IsKeyDown(KEY_ESCAPE),false,engine->Con_IsVisible(),
            enginevgui&&enginevgui->IsGameUIVisible());
        if(!m_policy.Update(ready,engine->IsActiveApp(),viewerUI,width,height)) { ReleasePresentation();return; }
        SetBounds(0,0,width,height);SetVisible(true);MoveToFront();
        if(!m_cursorOverride&&!vgui::input()->GetCursorOveride()) {
            vgui::input()->SetCursorOveride(vgui::dc_none);m_cursorOverride=true;
        }
        if(!m_restricted||loading) {
            vgui::surface()->RestrictPaintToSinglePanel(GetVPanel());m_restricted=true;
            // Paint restriction must never capture input. Escape/console and
            // menus continue to receive their ordinary engine/VGUI events.
            if(vgui::input()->GetAppModalSurface()==GetVPanel())vgui::input()->SetAppModalSurface(0);
        }
    }
    void Clear() {
        BeginFrame();
        m_policy.Clear();
    }
    void BeginFrame() {
        if(!ThreadInMainThread())return;
        m_policy.Release();ReleasePresentation();
    }
protected:
    void OnThink() {
        // OwnerFrame owns policy; paint/think never steals global input state.
    }
    void Paint() {
        int width, height; GetSize(width, height);
        if (m_id < 0 || !m_policy.HaveFrame()) {
            vgui::surface()->DrawSetColor(0,0,0,255);
            vgui::surface()->DrawFilledRect(0,0,width,height);return;
        }
        // Capture() stretches the whole back buffer over the whole texture.
        vgui::surface()->DrawSetColor(255, 255, 255, 255);
        vgui::surface()->DrawSetTexture(m_id);
        vgui::surface()->DrawTexturedRect(0, 0, width, height);
    }
private:
    void ReleasePresentation() {
        if(m_restricted) {
            // RestrictPaintToSinglePanel also installs an app modal surface.
            // Do not clear a restriction a menu/dialog subsequently took over.
            const vgui::VPANEL modal=vgui::input()->GetAppModalSurface();
            if(!modal||modal==GetVPanel())vgui::surface()->RestrictPaintToSinglePanel(0);
            m_restricted=false;
        }
        SetVisible(false);ReleaseModal();
    }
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

    int m_id;
    bool m_cursorOverride,m_restricted;
    GhViewer::HoldPolicy m_policy;
    GhViewer::EscapeProvenance m_escape;
    CTextureReference m_texture;
    CMaterialReference m_material;
};
