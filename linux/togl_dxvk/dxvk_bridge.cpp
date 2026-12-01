#include "dxvk_bridge.h"
#include "livesplit_overlay.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "d3d9.h"

namespace dxvk_bridge {

typedef IDirect3D9* (__stdcall *PFN_Direct3DCreate9)(UINT);

static void* s_dxvkHandle = nullptr;
static PFN_Direct3DCreate9 s_pfnDirect3DCreate9 = nullptr;
static bool s_cleanExitRegistered = false;

static void OnCleanProcessExit(int status, void*) {
    // Runs only during normal exit() (never on fatal signals like SIGSEGV/SIGABRT),
    // after LauncherMain() has flushed configs/demos/runs and unloaded all game DLLs,
    // and after livesplit_overlay's atexit(stop_worker) (glibc LIFO order).
    // Prevents 32-bit NVIDIA libGLX_nvidia.so.0::_fini from hitting heap corruption
    // ("corrupted double-linked list" -> abort -> SIGSEGV) while DXVK/CEF/Miles worker
    // threads are still alive during _dl_fini().
    fflush(nullptr);
    _exit(status);
}

static void FillCaps(const D3DCAPS9& src, CapsInfo* dst) {
    memset(dst, 0, sizeof(*dst));
    dst->deviceType = (uint32_t)src.DeviceType;
    dst->caps = src.Caps;
    dst->caps2 = src.Caps2;
    dst->cursorCaps = src.CursorCaps;
    dst->devCaps = src.DevCaps;
    dst->primitiveMiscCaps = src.PrimitiveMiscCaps;
    dst->rasterCaps = src.RasterCaps;
    dst->textureCaps = src.TextureCaps;
    dst->textureFilterCaps = src.TextureFilterCaps;
    dst->maxTextureWidth = src.MaxTextureWidth;
    dst->maxTextureHeight = src.MaxTextureHeight;
    dst->maxVolumeExtent = src.MaxVolumeExtent;
    dst->maxTextureAspectRatio = src.MaxTextureAspectRatio;
    dst->maxAnisotropy = src.MaxAnisotropy;
    dst->textureOpCaps = src.TextureOpCaps;
    dst->maxTextureBlendStages = src.MaxTextureBlendStages;
    dst->maxSimultaneousTextures = src.MaxSimultaneousTextures;
    dst->vertexProcessingCaps = src.VertexProcessingCaps;
    dst->maxActiveLights = src.MaxActiveLights;
    dst->maxUserClipPlanes = src.MaxUserClipPlanes;
    dst->maxVertexBlendMatrices = src.MaxVertexBlendMatrices;
    dst->maxVertexBlendMatrixIndex = src.MaxVertexBlendMatrixIndex;
    dst->maxPrimitiveCount = src.MaxPrimitiveCount;
    dst->maxStreams = src.MaxStreams;
    dst->vertexShaderVersion = src.VertexShaderVersion;
    dst->maxVertexShaderConst = src.MaxVertexShaderConst;
    dst->pixelShaderVersion = src.PixelShaderVersion;
    dst->devCaps2 = src.DevCaps2;
    dst->ps20Caps.caps = src.PS20Caps.Caps;
    dst->ps20Caps.dynamicFlowControlDepth = src.PS20Caps.DynamicFlowControlDepth;
    dst->ps20Caps.numTemps = src.PS20Caps.NumTemps;
    dst->ps20Caps.staticFlowControlDepth = src.PS20Caps.StaticFlowControlDepth;
    dst->ps20Caps.numInstructionSlots = src.PS20Caps.NumInstructionSlots;
    dst->numSimultaneousRTs = src.NumSimultaneousRTs;
    dst->maxVertexShader30InstructionSlots = src.MaxVertexShader30InstructionSlots;
    dst->maxPixelShader30InstructionSlots = src.MaxPixelShader30InstructionSlots;
}

static void FillSurfDesc(const D3DSURFACE_DESC& src, SurfaceDesc* dst) {
    dst->d3d9Format = (uint32_t)src.Format;
    dst->type = (uint32_t)src.Type;
    dst->usage = src.Usage;
    dst->pool = (uint32_t)src.Pool;
    dst->multiSampleType = (uint32_t)src.MultiSampleType;
    dst->multiSampleQuality = src.MultiSampleQuality;
    dst->width = src.Width;
    dst->height = src.Height;
}

static void FillVolDesc(const D3DVOLUME_DESC& src, VolumeDesc* dst) {
    dst->d3d9Format = (uint32_t)src.Format;
    dst->type = (uint32_t)src.Type;
    dst->usage = src.Usage;
    dst->pool = (uint32_t)src.Pool;
    dst->width = src.Width;
    dst->height = src.Height;
    dst->depth = src.Depth;
}

bool InitLibrary() {
    if (s_pfnDirect3DCreate9) return true;

    // Ensure DXVK-Native selects SDL2 WSI driver.
    if (!getenv("DXVK_WSI_DRIVER")) {
        setenv("DXVK_WSI_DRIVER", "SDL2", 1);
    }

    // Locate directory of libtogl.so to find sibling libdxvk_d3d9.so and ../dxvk.conf
    Dl_info dli;
    memset(&dli, 0, sizeof(dli));
    char libPath[1024] = "libdxvk_d3d9.so";
    if (dladdr((void*)&InitLibrary, &dli) && dli.dli_fname) {
        const char* slash = strrchr(dli.dli_fname, '/');
        if (slash) {
            size_t dirLen = (size_t)(slash - dli.dli_fname);
            if (dirLen + 32 < sizeof(libPath)) {
                memcpy(libPath, dli.dli_fname, dirLen);
                snprintf(libPath + dirLen, sizeof(libPath) - dirLen, "/libdxvk_d3d9.so");
            }
            // Auto-wire ../dxvk.conf if DXVK_CONFIG_FILE is not already set
            if (!getenv("DXVK_CONFIG_FILE") && dirLen + 32 < 1024) {
                char confPath[1024];
                memcpy(confPath, dli.dli_fname, dirLen);
                snprintf(confPath + dirLen, sizeof(confPath) - dirLen, "/../dxvk.conf");
                if (access(confPath, R_OK) == 0) {
                    setenv("DXVK_CONFIG_FILE", confPath, 0);
                }
            }
        }
    }

    s_dxvkHandle = dlopen(libPath, RTLD_NOW | RTLD_LOCAL);
    if (!s_dxvkHandle) {
        s_dxvkHandle = dlopen("libdxvk_d3d9.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (!s_dxvkHandle) {
        fprintf(stderr, "[togl_dxvk] ERROR: failed to dlopen libdxvk_d3d9.so (%s): %s\n", libPath, dlerror());
        return false;
    }

    s_pfnDirect3DCreate9 = (PFN_Direct3DCreate9)dlsym(s_dxvkHandle, "Direct3DCreate9");
    if (!s_pfnDirect3DCreate9) {
        fprintf(stderr, "[togl_dxvk] ERROR: Direct3DCreate9 not found in libdxvk_d3d9.so: %s\n", dlerror());
        return false;
    }
    fprintf(stderr, "[togl_dxvk] Loaded DXVK-Native from %s (DXVK_WSI_DRIVER=%s)\n",
            libPath, getenv("DXVK_WSI_DRIVER") ? getenv("DXVK_WSI_DRIVER") : "(null)");
    if (!s_cleanExitRegistered) {
        s_cleanExitRegistered = true;
        on_exit(OnCleanProcessExit, nullptr);
    }
    return true;
}

void* CreateD3D9(uint32_t sdkVersion) {
    if (!InitLibrary()) return nullptr;
    return (void*)s_pfnDirect3DCreate9(sdkVersion);
}

uint32_t ReleaseObj(void* obj) {
    if (!obj) return 0;
    return static_cast<IUnknown*>(obj)->Release();
}

uint32_t AddRefObj(void* obj) {
    if (!obj) return 0;
    return static_cast<IUnknown*>(obj)->AddRef();
}

uint32_t D3D9_GetAdapterCount(void* d3d9) {
    return static_cast<IDirect3D9*>(d3d9)->GetAdapterCount();
}

int32_t D3D9_GetAdapterIdentifier(void* d3d9, uint32_t adapter, uint32_t flags, AdapterInfo* out) {
    D3DADAPTER_IDENTIFIER9 id;
    memset(&id, 0, sizeof(id));
    HRESULT hr = static_cast<IDirect3D9*>(d3d9)->GetAdapterIdentifier(adapter, flags, &id);
    if (SUCCEEDED(hr) && out) {
        memset(out, 0, sizeof(*out));
        memcpy(out->driver, id.Driver, sizeof(out->driver));
        memcpy(out->description, id.Description, sizeof(out->description));
        memcpy(out->deviceName, id.DeviceName, sizeof(out->deviceName));
        out->driverVersion = id.DriverVersion.QuadPart;
        out->vendorId = id.VendorId;
        out->deviceId = id.DeviceId;
        out->subSysId = id.SubSysId;
        out->revision = id.Revision;
        out->videoMemory = 2048u * 1024u * 1024u; // 2 GiB safe 32-bit value
    }
    return (int32_t)hr;
}

int32_t D3D9_GetDeviceCaps(void* d3d9, uint32_t adapter, uint32_t devType, CapsInfo* out) {
    D3DCAPS9 caps;
    memset(&caps, 0, sizeof(caps));
    HRESULT hr = static_cast<IDirect3D9*>(d3d9)->GetDeviceCaps(adapter, (D3DDEVTYPE)devType, &caps);
    if (SUCCEEDED(hr) && out) FillCaps(caps, out);
    return (int32_t)hr;
}

int32_t D3D9_CheckDeviceFormat(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t usage, uint32_t rtype, uint32_t checkFmt) {
    return (int32_t)static_cast<IDirect3D9*>(d3d9)->CheckDeviceFormat(
        adapter, (D3DDEVTYPE)devType, (D3DFORMAT)adapterFmt, usage, (D3DRESOURCETYPE)rtype, (D3DFORMAT)checkFmt);
}

uint32_t D3D9_GetAdapterModeCount(void* d3d9, uint32_t adapter, uint32_t fmt) {
    return static_cast<IDirect3D9*>(d3d9)->GetAdapterModeCount(adapter, (D3DFORMAT)fmt);
}

int32_t D3D9_EnumAdapterModes(void* d3d9, uint32_t adapter, uint32_t fmt, uint32_t mode, DisplayMode* out) {
    D3DDISPLAYMODE dm;
    memset(&dm, 0, sizeof(dm));
    HRESULT hr = static_cast<IDirect3D9*>(d3d9)->EnumAdapterModes(adapter, (D3DFORMAT)fmt, mode, &dm);
    if (SUCCEEDED(hr) && out) {
        out->width = dm.Width;
        out->height = dm.Height;
        out->refreshRate = dm.RefreshRate;
        out->d3d9Format = (uint32_t)dm.Format;
    }
    return (int32_t)hr;
}

int32_t D3D9_CheckDeviceType(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t backFmt, int32_t windowed) {
    return (int32_t)static_cast<IDirect3D9*>(d3d9)->CheckDeviceType(
        adapter, (D3DDEVTYPE)devType, (D3DFORMAT)adapterFmt, (D3DFORMAT)backFmt, windowed ? TRUE : FALSE);
}

int32_t D3D9_GetAdapterDisplayMode(void* d3d9, uint32_t adapter, DisplayMode* out) {
    D3DDISPLAYMODE dm;
    memset(&dm, 0, sizeof(dm));
    HRESULT hr = static_cast<IDirect3D9*>(d3d9)->GetAdapterDisplayMode(adapter, &dm);
    if (SUCCEEDED(hr) && out) {
        out->width = dm.Width;
        out->height = dm.Height;
        out->refreshRate = dm.RefreshRate;
        out->d3d9Format = (uint32_t)dm.Format;
    }
    return (int32_t)hr;
}

int32_t D3D9_CheckDepthStencilMatch(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t rtFmt, uint32_t dsFmt) {
    return (int32_t)static_cast<IDirect3D9*>(d3d9)->CheckDepthStencilMatch(
        adapter, (D3DDEVTYPE)devType, (D3DFORMAT)adapterFmt, (D3DFORMAT)rtFmt, (D3DFORMAT)dsFmt);
}

int32_t D3D9_CheckDeviceMultiSampleType(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t surfFmt, int32_t windowed, uint32_t msType, uint32_t* qualityLevels) {
    DWORD q = 0;
    HRESULT hr = static_cast<IDirect3D9*>(d3d9)->CheckDeviceMultiSampleType(
        adapter, (D3DDEVTYPE)devType, (D3DFORMAT)surfFmt, windowed ? TRUE : FALSE, (D3DMULTISAMPLE_TYPE)msType, qualityLevels ? &q : nullptr);
    if (qualityLevels) *qualityLevels = q;
    return (int32_t)hr;
}

static void ToD3DPP(const PresentParams& in, D3DPRESENT_PARAMETERS& out) {
    memset(&out, 0, sizeof(out));
    out.BackBufferWidth = in.backBufferWidth;
    out.BackBufferHeight = in.backBufferHeight;
    out.BackBufferFormat = (D3DFORMAT)in.backBufferFormat;
    out.BackBufferCount = in.backBufferCount ? in.backBufferCount : 1;
    out.MultiSampleType = (D3DMULTISAMPLE_TYPE)in.multiSampleType;
    out.MultiSampleQuality = in.multiSampleQuality;
    out.SwapEffect = in.swapEffect ? (D3DSWAPEFFECT)in.swapEffect : D3DSWAPEFFECT_DISCARD;
    out.hDeviceWindow = (HWND)in.hDeviceWindow;
    out.Windowed = in.windowed ? TRUE : FALSE;
    out.EnableAutoDepthStencil = in.enableAutoDepthStencil ? TRUE : FALSE;
    out.AutoDepthStencilFormat = (D3DFORMAT)in.autoDepthStencilFormat;
    out.Flags = in.flags;
    out.FullScreen_RefreshRateInHz = in.windowed ? 0 : in.fullScreenRefreshRate;
    out.PresentationInterval = in.presentationInterval ? in.presentationInterval : D3DPRESENT_INTERVAL_IMMEDIATE;
}

int32_t D3D9_CreateDevice(void* d3d9, uint32_t adapter, uint32_t devType, void* focusWnd, uint32_t behaviorFlags, PresentParams* pp, void** outDev) {
    D3DPRESENT_PARAMETERS d3dpp;
    ToD3DPP(*pp, d3dpp);
    IDirect3DDevice9* dev = nullptr;
    HRESULT hr = static_cast<IDirect3D9*>(d3d9)->CreateDevice(
        adapter, (D3DDEVTYPE)devType, (HWND)focusWnd, behaviorFlags, &d3dpp, &dev);
    if (SUCCEEDED(hr)) {
        pp->backBufferWidth = d3dpp.BackBufferWidth;
        pp->backBufferHeight = d3dpp.BackBufferHeight;
    }
    *outDev = dev;
    return (int32_t)hr;
}

void Dev_BeforeDestroy(void* dev) {
    if (!dev) return;
    dxvk_livesplit_overlay::OnBeforeReset(static_cast<IDirect3DDevice9*>(dev));
}

int32_t Dev_Reset(void* dev, PresentParams* pp) {
    dxvk_livesplit_overlay::OnBeforeReset(static_cast<IDirect3DDevice9*>(dev));
    D3DPRESENT_PARAMETERS d3dpp;
    ToD3DPP(*pp, d3dpp);
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->Reset(&d3dpp);
    if (SUCCEEDED(hr)) {
        pp->backBufferWidth = d3dpp.BackBufferWidth;
        pp->backBufferHeight = d3dpp.BackBufferHeight;
    }
    return (int32_t)hr;
}

int32_t Dev_TestCooperativeLevel(void* dev) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->TestCooperativeLevel();
}

int32_t Dev_EvictManagedResources(void* dev) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->EvictManagedResources();
}

int32_t Dev_GetDeviceCaps(void* dev, CapsInfo* out) {
    D3DCAPS9 caps;
    memset(&caps, 0, sizeof(caps));
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->GetDeviceCaps(&caps);
    if (SUCCEEDED(hr) && out) FillCaps(caps, out);
    return (int32_t)hr;
}

int32_t Dev_BeginScene(void* dev) { return (int32_t)static_cast<IDirect3DDevice9*>(dev)->BeginScene(); }
int32_t Dev_EndScene(void* dev)   { return (int32_t)static_cast<IDirect3DDevice9*>(dev)->EndScene(); }

int32_t Dev_Present(void* dev, const Rect* src, const Rect* dst, void* hwndOverride) {
    dxvk_livesplit_overlay::OnPresent(static_cast<IDirect3DDevice9*>(dev));
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->Present(
        reinterpret_cast<const RECT*>(src),
        reinterpret_cast<const RECT*>(dst),
        (HWND)hwndOverride,
        nullptr);
}

int32_t Dev_Clear(void* dev, uint32_t count, const Rect* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->Clear(
        count, reinterpret_cast<const D3DRECT*>(rects), flags, color, z, stencil);
}

int32_t Dev_SetViewport(void* dev, const Viewport* vp) {
    D3DVIEWPORT9 d;
    d.X = vp->x; d.Y = vp->y; d.Width = vp->width; d.Height = vp->height; d.MinZ = vp->minZ; d.MaxZ = vp->maxZ;
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetViewport(&d);
}

int32_t Dev_GetViewport(void* dev, Viewport* vp) {
    D3DVIEWPORT9 d;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->GetViewport(&d);
    if (SUCCEEDED(hr) && vp) {
        vp->x = d.X; vp->y = d.Y; vp->width = d.Width; vp->height = d.Height; vp->minZ = d.MinZ; vp->maxZ = d.MaxZ;
    }
    return (int32_t)hr;
}

int32_t Dev_SetScissorRect(void* dev, const Rect* rect) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetScissorRect(reinterpret_cast<const RECT*>(rect));
}

void Dev_SetGammaRamp(void* dev, uint32_t swapChain, uint32_t flags, const void* ramp) {
    static_cast<IDirect3DDevice9*>(dev)->SetGammaRamp(swapChain, flags, static_cast<const D3DGAMMARAMP*>(ramp));
}

int32_t Dev_SetClipPlane(void* dev, uint32_t index, const float* plane) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetClipPlane(index, plane);
}

int32_t Dev_SetTransform(void* dev, uint32_t state, const float* mat16) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetTransform(
        (D3DTRANSFORMSTATETYPE)state, reinterpret_cast<const D3DMATRIX*>(mat16));
}

int32_t Dev_SetMaterial(void* dev, const void* mat) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetMaterial(static_cast<const D3DMATERIAL9*>(mat));
}

int32_t Dev_SetLight(void* dev, uint32_t index, const void* light) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetLight(index, static_cast<const D3DLIGHT9*>(light));
}

int32_t Dev_LightEnable(void* dev, uint32_t index, int32_t enable) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->LightEnable(index, enable ? TRUE : FALSE);
}

int32_t Dev_SetTextureStageState(void* dev, uint32_t stage, uint32_t type, uint32_t value) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetTextureStageState(stage, (D3DTEXTURESTAGESTATETYPE)type, value);
}

int32_t Dev_SetFVF(void* dev, uint32_t fvf) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetFVF(fvf);
}

int32_t Dev_GetFVF(void* dev, uint32_t* fvf) {
    DWORD v = 0;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->GetFVF(&v);
    if (fvf) *fvf = v;
    return (int32_t)hr;
}

int32_t Dev_ValidateDevice(void* dev, uint32_t* numPasses) {
    DWORD n = 1;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->ValidateDevice(&n);
    if (numPasses) *numPasses = n;
    return (int32_t)hr;
}

int32_t Dev_ShowCursor(void* dev, int32_t show) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->ShowCursor(show ? TRUE : FALSE);
}

int32_t Dev_SetRenderState(void* dev, uint32_t state, uint32_t value) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetRenderState((D3DRENDERSTATETYPE)state, value);
}

int32_t Dev_SetSamplerState(void* dev, uint32_t sampler, uint32_t type, uint32_t value) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetSamplerState(sampler, (D3DSAMPLERSTATETYPE)type, value);
}

int32_t Dev_SetTexture(void* dev, uint32_t stage, void* baseTex) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetTexture(stage, static_cast<IDirect3DBaseTexture9*>(baseTex));
}

int32_t Dev_SetVertexDeclaration(void* dev, void* decl) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetVertexDeclaration(static_cast<IDirect3DVertexDeclaration9*>(decl));
}

int32_t Dev_SetVertexShader(void* dev, void* vs) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetVertexShader(static_cast<IDirect3DVertexShader9*>(vs));
}

int32_t Dev_SetPixelShader(void* dev, void* ps) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetPixelShader(static_cast<IDirect3DPixelShader9*>(ps));
}

int32_t Dev_SetIndices(void* dev, void* ib) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetIndices(static_cast<IDirect3DIndexBuffer9*>(ib));
}

int32_t Dev_SetStreamSource(void* dev, uint32_t stream, void* vb, uint32_t offset, uint32_t stride) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetStreamSource(stream, static_cast<IDirect3DVertexBuffer9*>(vb), offset, stride);
}

int32_t Dev_SetVertexShaderConstantF(void* dev, uint32_t startReg, const float* data, uint32_t vec4Count) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetVertexShaderConstantF(startReg, data, vec4Count);
}

int32_t Dev_SetVertexShaderConstantB(void* dev, uint32_t startReg, const int32_t* data, uint32_t boolCount) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetVertexShaderConstantB(startReg, reinterpret_cast<const BOOL*>(data), boolCount);
}

int32_t Dev_SetVertexShaderConstantI(void* dev, uint32_t startReg, const int32_t* data, uint32_t vec4Count) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetVertexShaderConstantI(startReg, data, vec4Count);
}

int32_t Dev_SetPixelShaderConstantF(void* dev, uint32_t startReg, const float* data, uint32_t vec4Count) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetPixelShaderConstantF(startReg, data, vec4Count);
}

int32_t Dev_SetPixelShaderConstantB(void* dev, uint32_t startReg, const int32_t* data, uint32_t boolCount) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetPixelShaderConstantB(startReg, reinterpret_cast<const BOOL*>(data), boolCount);
}

int32_t Dev_SetPixelShaderConstantI(void* dev, uint32_t startReg, const int32_t* data, uint32_t vec4Count) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetPixelShaderConstantI(startReg, data, vec4Count);
}

int32_t Dev_CreateTexture(void* dev, uint32_t w, uint32_t h, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void** outTex) {
    IDirect3DTexture9* tex = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateTexture(w, h, levels, usage, (D3DFORMAT)fmt, (D3DPOOL)pool, &tex, nullptr);
    *outTex = tex;
    return (int32_t)hr;
}

int32_t Dev_CreateCubeTexture(void* dev, uint32_t edge, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void** outCube) {
    IDirect3DCubeTexture9* tex = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateCubeTexture(edge, levels, usage, (D3DFORMAT)fmt, (D3DPOOL)pool, &tex, nullptr);
    *outCube = tex;
    return (int32_t)hr;
}

int32_t Dev_CreateVolumeTexture(void* dev, uint32_t w, uint32_t h, uint32_t d, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void** outVol) {
    IDirect3DVolumeTexture9* tex = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateVolumeTexture(w, h, d, levels, usage, (D3DFORMAT)fmt, (D3DPOOL)pool, &tex, nullptr);
    *outVol = tex;
    return (int32_t)hr;
}

int32_t Dev_CreateRenderTarget(void* dev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t lockable, void** outSurf) {
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateRenderTarget(
        w, h, (D3DFORMAT)fmt, (D3DMULTISAMPLE_TYPE)msType, msQual, lockable ? TRUE : FALSE, &s, nullptr);
    *outSurf = s;
    return (int32_t)hr;
}

int32_t Dev_SetRenderTarget(void* dev, uint32_t idx, void* surf) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetRenderTarget(idx, static_cast<IDirect3DSurface9*>(surf));
}

int32_t Dev_GetRenderTarget(void* dev, uint32_t idx, void** outSurf) {
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->GetRenderTarget(idx, &s);
    *outSurf = s;
    return (int32_t)hr;
}

int32_t Dev_CreateDepthStencilSurface(void* dev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t discard, void** outSurf) {
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateDepthStencilSurface(
        w, h, (D3DFORMAT)fmt, (D3DMULTISAMPLE_TYPE)msType, msQual, discard ? TRUE : FALSE, &s, nullptr);
    *outSurf = s;
    return (int32_t)hr;
}

int32_t Dev_SetDepthStencilSurface(void* dev, void* surf) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->SetDepthStencilSurface(static_cast<IDirect3DSurface9*>(surf));
}

int32_t Dev_GetDepthStencilSurface(void* dev, void** outSurf) {
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->GetDepthStencilSurface(&s);
    *outSurf = s;
    return (int32_t)hr;
}

int32_t Dev_CreateOffscreenPlainSurface(void* dev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pool, void** outSurf) {
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateOffscreenPlainSurface(w, h, (D3DFORMAT)fmt, (D3DPOOL)pool, &s, nullptr);
    *outSurf = s;
    return (int32_t)hr;
}

int32_t Dev_GetRenderTargetData(void* dev, void* rtSurf, void* dstSurf) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->GetRenderTargetData(
        static_cast<IDirect3DSurface9*>(rtSurf), static_cast<IDirect3DSurface9*>(dstSurf));
}

int32_t Dev_GetFrontBufferData(void* dev, uint32_t swapChain, void* dstSurf) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->GetFrontBufferData(
        swapChain, static_cast<IDirect3DSurface9*>(dstSurf));
}

int32_t Dev_StretchRect(void* dev, void* srcSurf, const Rect* srcRect, void* dstSurf, const Rect* dstRect, uint32_t filter) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->StretchRect(
        static_cast<IDirect3DSurface9*>(srcSurf),
        reinterpret_cast<const RECT*>(srcRect),
        static_cast<IDirect3DSurface9*>(dstSurf),
        reinterpret_cast<const RECT*>(dstRect),
        (D3DTEXTUREFILTERTYPE)filter);
}

int32_t Dev_CreateVertexBuffer(void* dev, uint32_t len, uint32_t usage, uint32_t fvf, uint32_t pool, void** outVB) {
    IDirect3DVertexBuffer9* vb = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateVertexBuffer(len, usage, fvf, (D3DPOOL)pool, &vb, nullptr);
    *outVB = vb;
    return (int32_t)hr;
}

int32_t Dev_CreateIndexBuffer(void* dev, uint32_t len, uint32_t usage, uint32_t fmt, uint32_t pool, void** outIB) {
    IDirect3DIndexBuffer9* ib = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateIndexBuffer(len, usage, (D3DFORMAT)fmt, (D3DPOOL)pool, &ib, nullptr);
    *outIB = ib;
    return (int32_t)hr;
}

int32_t Dev_CreateVertexDeclaration(void* dev, const VertexElement* elems, void** outDecl) {
    IDirect3DVertexDeclaration9* d = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateVertexDeclaration(
        reinterpret_cast<const D3DVERTEXELEMENT9*>(elems), &d);
    *outDecl = d;
    return (int32_t)hr;
}

int32_t Dev_CreateVertexShader(void* dev, const uint32_t* func, void** outVS) {
    IDirect3DVertexShader9* vs = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateVertexShader(reinterpret_cast<const DWORD*>(func), &vs);
    *outVS = vs;
    return (int32_t)hr;
}

int32_t Dev_CreatePixelShader(void* dev, const uint32_t* func, void** outPS) {
    IDirect3DPixelShader9* ps = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreatePixelShader(reinterpret_cast<const DWORD*>(func), &ps);
    *outPS = ps;
    return (int32_t)hr;
}

int32_t Dev_CreateQuery(void* dev, uint32_t type, void** outQuery) {
    IDirect3DQuery9* q = nullptr;
    HRESULT hr = static_cast<IDirect3DDevice9*>(dev)->CreateQuery((D3DQUERYTYPE)type, &q);
    *outQuery = q;
    return (int32_t)hr;
}

int32_t Dev_DrawPrimitive(void* dev, uint32_t primType, uint32_t startVertex, uint32_t primCount) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->DrawPrimitive((D3DPRIMITIVETYPE)primType, startVertex, primCount);
}

int32_t Dev_DrawIndexedPrimitive(void* dev, uint32_t primType, int32_t baseVertex, uint32_t minVertexIdx, uint32_t numVerts, uint32_t startIndex, uint32_t primCount) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->DrawIndexedPrimitive(
        (D3DPRIMITIVETYPE)primType, baseVertex, minVertexIdx, numVerts, startIndex, primCount);
}

int32_t Dev_DrawIndexedPrimitiveUP(void* dev, uint32_t primType, uint32_t minVertexIdx, uint32_t numVerts, uint32_t primCount, const void* idxData, uint32_t idxFmt, const void* vtxData, uint32_t stride) {
    return (int32_t)static_cast<IDirect3DDevice9*>(dev)->DrawIndexedPrimitiveUP(
        (D3DPRIMITIVETYPE)primType, minVertexIdx, numVerts, primCount, idxData, (D3DFORMAT)idxFmt, vtxData, stride);
}

uint32_t Res_SetPriority(void* res, uint32_t prio) {
    return static_cast<IDirect3DResource9*>(res)->SetPriority(prio);
}

uint32_t BaseTex_GetLevelCount(void* tex) {
    return static_cast<IDirect3DBaseTexture9*>(tex)->GetLevelCount();
}

uint32_t BaseTex_GetType(void* tex) {
    return (uint32_t)static_cast<IDirect3DBaseTexture9*>(tex)->GetType();
}

int32_t Tex_GetLevelDesc(void* tex, uint32_t level, SurfaceDesc* out) {
    D3DSURFACE_DESC d;
    HRESULT hr = static_cast<IDirect3DTexture9*>(tex)->GetLevelDesc(level, &d);
    if (SUCCEEDED(hr) && out) FillSurfDesc(d, out);
    return (int32_t)hr;
}

int32_t Tex_GetSurfaceLevel(void* tex, uint32_t level, void** outSurf) {
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = static_cast<IDirect3DTexture9*>(tex)->GetSurfaceLevel(level, &s);
    *outSurf = s;
    return (int32_t)hr;
}

int32_t Tex_LockRect(void* tex, uint32_t level, int32_t* outPitch, void** outBits, const Rect* rect, uint32_t flags) {
    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));
    HRESULT hr = static_cast<IDirect3DTexture9*>(tex)->LockRect(level, &lr, reinterpret_cast<const RECT*>(rect), flags);
    if (SUCCEEDED(hr)) {
        if (outPitch) *outPitch = lr.Pitch;
        if (outBits) *outBits = lr.pBits;
    }
    return (int32_t)hr;
}

int32_t Tex_UnlockRect(void* tex, uint32_t level) {
    return (int32_t)static_cast<IDirect3DTexture9*>(tex)->UnlockRect(level);
}

int32_t Cube_GetLevelDesc(void* cube, uint32_t level, SurfaceDesc* out) {
    D3DSURFACE_DESC d;
    HRESULT hr = static_cast<IDirect3DCubeTexture9*>(cube)->GetLevelDesc(level, &d);
    if (SUCCEEDED(hr) && out) FillSurfDesc(d, out);
    return (int32_t)hr;
}

int32_t Cube_GetCubeMapSurface(void* cube, uint32_t face, uint32_t level, void** outSurf) {
    IDirect3DSurface9* s = nullptr;
    HRESULT hr = static_cast<IDirect3DCubeTexture9*>(cube)->GetCubeMapSurface((D3DCUBEMAP_FACES)face, level, &s);
    *outSurf = s;
    return (int32_t)hr;
}

int32_t Vol_GetLevelDesc(void* vol, uint32_t level, VolumeDesc* out) {
    D3DVOLUME_DESC d;
    HRESULT hr = static_cast<IDirect3DVolumeTexture9*>(vol)->GetLevelDesc(level, &d);
    if (SUCCEEDED(hr) && out) FillVolDesc(d, out);
    return (int32_t)hr;
}

int32_t Vol_LockBox(void* vol, uint32_t level, int32_t* outRowPitch, int32_t* outSlicePitch, void** outBits, const Box* box, uint32_t flags) {
    D3DLOCKED_BOX lb;
    memset(&lb, 0, sizeof(lb));
    HRESULT hr = static_cast<IDirect3DVolumeTexture9*>(vol)->LockBox(level, &lb, reinterpret_cast<const D3DBOX*>(box), flags);
    if (SUCCEEDED(hr)) {
        if (outRowPitch) *outRowPitch = lb.RowPitch;
        if (outSlicePitch) *outSlicePitch = lb.SlicePitch;
        if (outBits) *outBits = lb.pBits;
    }
    return (int32_t)hr;
}

int32_t Vol_UnlockBox(void* vol, uint32_t level) {
    return (int32_t)static_cast<IDirect3DVolumeTexture9*>(vol)->UnlockBox(level);
}

int32_t Surf_GetDesc(void* surf, SurfaceDesc* out) {
    D3DSURFACE_DESC d;
    HRESULT hr = static_cast<IDirect3DSurface9*>(surf)->GetDesc(&d);
    if (SUCCEEDED(hr) && out) FillSurfDesc(d, out);
    return (int32_t)hr;
}

int32_t Surf_LockRect(void* surf, int32_t* outPitch, void** outBits, const Rect* rect, uint32_t flags) {
    D3DLOCKED_RECT lr;
    memset(&lr, 0, sizeof(lr));
    HRESULT hr = static_cast<IDirect3DSurface9*>(surf)->LockRect(&lr, reinterpret_cast<const RECT*>(rect), flags);
    if (SUCCEEDED(hr)) {
        if (outPitch) *outPitch = lr.Pitch;
        if (outBits) *outBits = lr.pBits;
    }
    return (int32_t)hr;
}

int32_t Surf_UnlockRect(void* surf) {
    return (int32_t)static_cast<IDirect3DSurface9*>(surf)->UnlockRect();
}

int32_t VB_Lock(void* vb, uint32_t offset, uint32_t size, void** outData, uint32_t flags) {
    return (int32_t)static_cast<IDirect3DVertexBuffer9*>(vb)->Lock(offset, size, outData, flags);
}

int32_t VB_Unlock(void* vb) {
    return (int32_t)static_cast<IDirect3DVertexBuffer9*>(vb)->Unlock();
}

int32_t IB_Lock(void* ib, uint32_t offset, uint32_t size, void** outData, uint32_t flags) {
    return (int32_t)static_cast<IDirect3DIndexBuffer9*>(ib)->Lock(offset, size, outData, flags);
}

int32_t IB_Unlock(void* ib) {
    return (int32_t)static_cast<IDirect3DIndexBuffer9*>(ib)->Unlock();
}

int32_t Query_Issue(void* q, uint32_t flags) {
    return (int32_t)static_cast<IDirect3DQuery9*>(q)->Issue(flags);
}

int32_t Query_GetData(void* q, void* data, uint32_t size, uint32_t flags) {
    return (int32_t)static_cast<IDirect3DQuery9*>(q)->GetData(data, size, flags);
}

} // namespace dxvk_bridge
