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
// material-system surface refuses a restriction while another restricted panel
// is app-modal, and makes a newly restricted panel app-modal when none is. So
// while presenting, the panel is restricted AND app-modal: the loading dialog's
// own restriction is then refused for the whole load (GhViewer::ClaimPaint), and
// the panel re-asserts it from OnThink, which VGUI still runs during the
// synchronous load while the game-system Update that drives OwnerFrame does not
// (dc544fdf). The surface does NOT undo the modal state when the restriction is
// lifted: the panel releases it itself the moment it stops presenting, and every
// viewer action (Esc, gameui_activate, the console) stops presenting at once.
// (Once, it never did, so every later click, menu button and the console went
// to this hidden panel - input was dead during and after playback.)
// While presenting it overrides the cursor with "none" (the loading dialog would
// show an arrow) and releases that override with the modal state; it never
// takes mouse or keyboard input itself.
class CGhDemoTransition : public vgui::Panel {
public:
    CGhDemoTransition() : vgui::Panel(NULL, "GhDemoTransition"), m_id(-1), m_cursorOverride(false),m_restricted(false),m_notPresenting("") {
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
    // segmentEnded: OnStopped or Step, which always start a new transition.
    void Hold(bool segmentEnded) {
        if(!ThreadInMainThread())return;
        if (!gh_demo_seamless.GetBool()) { BeginFrame(); return; }
        // A transition's first Hold runs inside the engine's disconnect, before
        // the demo's end activates GameUI: this is the console as it was over the
        // playing segment (GhViewer::HoldPolicy::Hold).
        m_policy.Hold(engine->Con_IsVisible(),segmentEnded);
        OwnerFrame(false);
    }
    // Esc or gameui_activate: the viewer interrupted this transition; its load
    // shows raw to the end. The next transition holds again.
    void ViewerEscape() {
        if(!ThreadInMainThread())return;
        m_policy.Escape();ReleasePresentation();
    }
    // toggleconsole/showconsole: the console is the viewer's for this transition;
    // step aside at once, before it takes focus. Not a latch: OwnerFrame holds
    // again once it is closed, and the next transition starts afresh.
    void ViewerConsole() {
        if(!ThreadInMainThread())return;
        m_policy.ConsoleCommand();ReleasePresentation();
    }
    bool Holding() const { return m_policy.Holding(); }
    bool Presenting() const { return m_policy.Presenting(); }
    // gh_demo_status: why the last owner frame of a holding transition did not
    // present ("" when it did, or when nothing holds).
    const char* NotPresenting() const { return m_notPresenting; }
    // Only the owner pump changes the hold policy. Readiness is a
    // current-generation valid world render, not an arbitrary count of view
    // callbacks.
    void OwnerFrame(bool ready) {
        if(!ThreadInMainThread())return;
        if(!gh_demo_seamless.GetBool()) { BeginFrame();return; }
        int width,height;engine->GetScreenSize(width,height);
        // A fresh Esc press belongs to this transition only. The viewer's console,
        // or a dialog of theirs, means "not while it is open".
        if(m_escape.Observe(vgui::input()->IsKeyDown(KEY_ESCAPE),false))m_policy.Escape();
        const bool loading=engine->IsDrawingLoadingImage();
        const GhViewer::ModalOwner modal=Modal(loading);
        // Popups are walked only during a transition or a demo's playback (to
        // learn the dialog that closes after a good load), never in live play.
        const bool loadError=(m_policy.Holding()||(engine->IsPlayingDemo()&&!loading))&&LoadError(loading);
        const bool console=m_policy.ConsoleIsViewers(engine->Con_IsVisible());
        const bool dialog=GhViewer::ForeignDialog(modal);
        const bool focused=engine->IsActiveApp();
        const bool presenting=m_policy.Update(ready,focused,console||dialog||loadError,width,height);
        m_notPresenting=presenting||!m_policy.Holding()?"":m_policy.Escaped()?"Esc":console?"console":dialog?"dialog":
            loadError?"load error":!focused?"unfocused":"screen size";
        if(!presenting) { ReleasePresentation();return; }
        SetBounds(0,0,width,height);SetVisible(true);MoveToFront();
        if(!m_cursorOverride&&!vgui::input()->GetCursorOveride()) {
            vgui::input()->SetCursorOveride(vgui::dc_none);m_cursorOverride=true;
        }
        Claim(modal);
    }
    void Clear() {
        BeginFrame();
        m_policy.Clear();
    }
    void BeginFrame() {
        if(!ThreadInMainThread())return;
        m_policy.Release();ReleasePresentation();m_notPresenting="";
    }
protected:
    // Paint-time only (demos I3, as before the add-on): during the synchronous
    // segment load VGUI still thinks while the game-system Update that runs
    // OwnerFrame does not. VGUI thinks this panel only while it is visible.
    void OnThink() {
        if(!ThreadInMainThread()||!m_policy.Presenting())return;
        const bool loading=engine->IsDrawingLoadingImage();
        const GhViewer::ModalOwner modal=Modal(loading);
        // The viewer's console, a dialog or a load error appeared over the hold:
        // never hide it. OwnerFrame keeps the hold off while it is open. (A stale
        // console that the demo's end shows again is not the viewer's.)
        if(m_policy.ConsoleIsViewers(engine->Con_IsVisible())||GhViewer::ForeignDialog(modal)||LoadError(loading)) { ReleasePresentation();return; }
        MoveToFront();
        Claim(modal);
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
    GhViewer::ModalOwner Modal(bool loading) {
        const vgui::VPANEL modal=vgui::input()->GetAppModalSurface();
        const char* name=modal?vgui::ipanel()->GetName(modal):NULL;
        // GameUI's CLoadingDialog is a Frame named "LoadingDialog".
        return GhViewer::ClassifyModal(!modal,modal==GetVPanel(),name&&!Q_strcmp(name,"LoadingDialog"),loading);
    }
    // A load error GameUI shows in the loading dialog, whose own restriction the
    // hold's refused (a missing map shows none: GhViewer::LoadingDialogWatch). A
    // dialog still fading out after a good load is told apart by its handle.
    bool LoadError(bool loading) {
        size_t dialogs[8];int count=0;
        for(int i=0,popups=vgui::surface()->GetPopupCount();i<popups&&count<8;++i) {
            const vgui::VPANEL popup=vgui::surface()->GetPopup(i);
            if(!popup||popup==GetVPanel()||!vgui::ipanel()->IsVisible(popup))continue;
            const char* name=vgui::ipanel()->GetName(popup);
            if(name&&!Q_strcmp(name,"LoadingDialog"))dialogs[count++]=(size_t)popup;
        }
        return m_loadingDialogs.Observe(dialogs,count,loading,engine->IsPlayingDemo());
    }
    // Restricts paint to this panel; with no modal panel the surface also makes
    // it app-modal, which is what keeps the loading dialog out (ClaimPaint).
    void Claim(GhViewer::ModalOwner modal) {
        const GhViewer::PaintClaim claim=GhViewer::ClaimPaint(modal);
        if(claim==GhViewer::CLAIM_YIELD)return;
        // The loading dialog got the screen first; it is modal only because it
        // restricted paint to itself. Its close lifts our restriction, and the
        // next think takes it back.
        if(claim==GhViewer::CLAIM_TAKE_OVER)vgui::input()->SetAppModalSurface(0);
        vgui::surface()->RestrictPaintToSinglePanel(GetVPanel());m_restricted=true;
    }
    void ReleasePresentation() {
        if(m_restricted) {
            // Ours by our own bookkeeping: lifted even when a dialog became modal
            // over the hold (demos M7). Only the loading dialog keeps what it
            // took; it lifts its restriction itself when it closes.
            if(GhViewer::LiftOnRelease(Modal(engine->IsDrawingLoadingImage())))vgui::surface()->RestrictPaintToSinglePanel(0);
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
    const char* m_notPresenting; // a string literal
    GhViewer::HoldPolicy m_policy;
    GhViewer::EscapeProvenance m_escape;
    GhViewer::LoadingDialogWatch m_loadingDialogs;
    CTextureReference m_texture;
    CMaterialReference m_material;
};
