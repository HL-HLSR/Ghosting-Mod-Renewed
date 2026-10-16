#pragma once
#include "ienginevgui.h"
#include "vgui_controls/Panel.h"
#include "vgui/ISurface.h"
#include "VGuiMatSurface/IMatSystemSurface.h"
#include "materialsystem/MaterialSystemUtil.h"
#include "materialsystem/itexture.h"

static ConVar gh_demo_seamless("gh_demo_seamless", "1", FCVAR_ARCHIVE | FCVAR_DONTRECORD,
    "Hold the last gameplay frame during automatic demo transitions.");

class CGhDemoTransition : public vgui::Panel {
public:
    CGhDemoTransition() : vgui::Panel(NULL, "GhDemoTransition"), m_id(-1), m_haveFrame(false), m_holding(false) {
        SetParent(enginevgui->GetPanel(PANEL_ROOT));
        MakePopup(false, true);
        SetMouseInputEnabled(false); SetKeyBoardInputEnabled(false);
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
            kv->SetInt("$vertexcolor", 1); kv->SetInt("$vertexalpha", 1);
            m_material.Init("GhDemoLastFrame", kv);
            m_id = vgui::surface()->CreateNewTextureID();
            g_pMatSystemSurface->DrawSetTextureMaterial(m_id, m_material);
        }
    }
    void Hold() {
        if (!m_haveFrame || !gh_demo_seamless.GetBool()) { BeginFrame(); return; }
        int width, height; engine->GetScreenSize(width, height);
        SetBounds(0, 0, width, height); SetVisible(true); MoveToFront();
        m_holding = true;
        vgui::surface()->RestrictPaintToSinglePanel(GetVPanel());
    }
    void Clear() {
        if (m_holding) vgui::surface()->RestrictPaintToSinglePanel(0);
        m_holding = m_haveFrame = false; SetVisible(false);
    }
    void BeginFrame() {
        if (m_holding) vgui::surface()->RestrictPaintToSinglePanel(0);
        m_holding = false; SetVisible(false);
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
        vgui::surface()->DrawSetColor(255, 255, 255, 255);
        vgui::surface()->DrawSetTexture(m_id);
        vgui::surface()->DrawTexturedRect(0, 0, width, height);
    }
private:
    int m_id;
    bool m_haveFrame, m_holding;
    CTextureReference m_texture;
    CMaterialReference m_material;
};
