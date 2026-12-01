#pragma once
#include <stdint.h>
#include <stddef.h>

// Flat C/POD bridge to DXVK-Native (libdxvk_d3d9.so) so ToGL's D3D9 class names
// never collide with DXVK's COM D3D9 headers.

namespace dxvk_bridge {

struct AdapterInfo {
    char driver[512];
    char description[512];
    char deviceName[32];
    int64_t driverVersion;
    uint32_t vendorId;
    uint32_t deviceId;
    uint32_t subSysId;
    uint32_t revision;
    uint32_t videoMemory;
};

struct DisplayMode {
    uint32_t width;
    uint32_t height;
    uint32_t refreshRate;
    uint32_t d3d9Format;
};

struct PS20Caps {
    uint32_t caps;
    int32_t dynamicFlowControlDepth;
    int32_t numTemps;
    int32_t staticFlowControlDepth;
    int32_t numInstructionSlots;
};

struct CapsInfo {
    uint32_t deviceType;
    uint32_t caps;
    uint32_t caps2;
    uint32_t cursorCaps;
    uint32_t devCaps;
    uint32_t primitiveMiscCaps;
    uint32_t rasterCaps;
    uint32_t textureCaps;
    uint32_t textureFilterCaps;
    uint32_t maxTextureWidth;
    uint32_t maxTextureHeight;
    uint32_t maxVolumeExtent;
    uint32_t maxTextureAspectRatio;
    uint32_t maxAnisotropy;
    uint32_t textureOpCaps;
    uint32_t maxTextureBlendStages;
    uint32_t maxSimultaneousTextures;
    uint32_t vertexProcessingCaps;
    uint32_t maxActiveLights;
    uint32_t maxUserClipPlanes;
    uint32_t maxVertexBlendMatrices;
    uint32_t maxVertexBlendMatrixIndex;
    uint32_t maxPrimitiveCount;
    uint32_t maxStreams;
    uint32_t vertexShaderVersion;
    uint32_t maxVertexShaderConst;
    uint32_t pixelShaderVersion;
    uint32_t devCaps2;
    PS20Caps ps20Caps;
    uint32_t numSimultaneousRTs;
    uint32_t maxVertexShader30InstructionSlots;
    uint32_t maxPixelShader30InstructionSlots;
};

struct PresentParams {
    uint32_t backBufferWidth;
    uint32_t backBufferHeight;
    uint32_t backBufferFormat;       // real D3D9 D3DFORMAT
    uint32_t backBufferCount;
    uint32_t multiSampleType;
    uint32_t multiSampleQuality;
    uint32_t swapEffect;
    void*    hDeviceWindow;          // SDL_Window*
    int32_t  windowed;
    int32_t  enableAutoDepthStencil;
    uint32_t autoDepthStencilFormat; // real D3D9 D3DFORMAT
    uint32_t flags;
    uint32_t fullScreenRefreshRate;
    uint32_t presentationInterval;
};

struct SurfaceDesc {
    uint32_t d3d9Format;
    uint32_t type;
    uint32_t usage;
    uint32_t pool;
    uint32_t multiSampleType;
    uint32_t multiSampleQuality;
    uint32_t width;
    uint32_t height;
};

struct VolumeDesc {
    uint32_t d3d9Format;
    uint32_t type;
    uint32_t usage;
    uint32_t pool;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
};

struct Rect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};

struct Box {
    uint32_t left, top, right, bottom, front, back;
};

struct Viewport {
    uint32_t x, y, width, height;
    float minZ, maxZ;
};

struct VertexElement {
    uint16_t stream;
    uint16_t offset;
    uint8_t  type;
    uint8_t  method;
    uint8_t  usage;
    uint8_t  usageIndex;
};

// Lifecycle
bool InitLibrary();
void* CreateD3D9(uint32_t sdkVersion);
uint32_t ReleaseObj(void* obj);
uint32_t AddRefObj(void* obj);

// IDirect3D9
uint32_t D3D9_GetAdapterCount(void* d3d9);
int32_t  D3D9_GetAdapterIdentifier(void* d3d9, uint32_t adapter, uint32_t flags, AdapterInfo* out);
int32_t  D3D9_GetDeviceCaps(void* d3d9, uint32_t adapter, uint32_t devType, CapsInfo* out);
int32_t  D3D9_CheckDeviceFormat(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t usage, uint32_t rtype, uint32_t checkFmt);
uint32_t D3D9_GetAdapterModeCount(void* d3d9, uint32_t adapter, uint32_t fmt);
int32_t  D3D9_EnumAdapterModes(void* d3d9, uint32_t adapter, uint32_t fmt, uint32_t mode, DisplayMode* out);
int32_t  D3D9_CheckDeviceType(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t backFmt, int32_t windowed);
int32_t  D3D9_GetAdapterDisplayMode(void* d3d9, uint32_t adapter, DisplayMode* out);
int32_t  D3D9_CheckDepthStencilMatch(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t adapterFmt, uint32_t rtFmt, uint32_t dsFmt);
int32_t  D3D9_CheckDeviceMultiSampleType(void* d3d9, uint32_t adapter, uint32_t devType, uint32_t surfFmt, int32_t windowed, uint32_t msType, uint32_t* qualityLevels);
int32_t  D3D9_CreateDevice(void* d3d9, uint32_t adapter, uint32_t devType, void* focusWnd, uint32_t behaviorFlags, PresentParams* pp, void** outDev);

// IDirect3DDevice9
void    Dev_BeforeDestroy(void* dev);
int32_t Dev_Reset(void* dev, PresentParams* pp);
int32_t Dev_TestCooperativeLevel(void* dev);
int32_t Dev_EvictManagedResources(void* dev);
int32_t Dev_GetDeviceCaps(void* dev, CapsInfo* out);
int32_t Dev_BeginScene(void* dev);
int32_t Dev_EndScene(void* dev);
int32_t Dev_Present(void* dev, const Rect* src, const Rect* dst, void* hwndOverride);
int32_t Dev_Clear(void* dev, uint32_t count, const Rect* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil);
int32_t Dev_SetViewport(void* dev, const Viewport* vp);
int32_t Dev_GetViewport(void* dev, Viewport* vp);
int32_t Dev_SetScissorRect(void* dev, const Rect* rect);
void    Dev_SetGammaRamp(void* dev, uint32_t swapChain, uint32_t flags, const void* ramp);
int32_t Dev_SetClipPlane(void* dev, uint32_t index, const float* plane);
int32_t Dev_SetTransform(void* dev, uint32_t state, const float* mat16);
int32_t Dev_SetMaterial(void* dev, const void* mat);
int32_t Dev_SetLight(void* dev, uint32_t index, const void* light);
int32_t Dev_LightEnable(void* dev, uint32_t index, int32_t enable);
int32_t Dev_SetTextureStageState(void* dev, uint32_t stage, uint32_t type, uint32_t value);
int32_t Dev_SetFVF(void* dev, uint32_t fvf);
int32_t Dev_GetFVF(void* dev, uint32_t* fvf);
int32_t Dev_ValidateDevice(void* dev, uint32_t* numPasses);
int32_t Dev_ShowCursor(void* dev, int32_t show);

int32_t Dev_SetRenderState(void* dev, uint32_t state, uint32_t value);
int32_t Dev_SetSamplerState(void* dev, uint32_t sampler, uint32_t type, uint32_t value);
int32_t Dev_SetTexture(void* dev, uint32_t stage, void* baseTex);
int32_t Dev_SetVertexDeclaration(void* dev, void* decl);
int32_t Dev_SetVertexShader(void* dev, void* vs);
int32_t Dev_SetPixelShader(void* dev, void* ps);
int32_t Dev_SetIndices(void* dev, void* ib);
int32_t Dev_SetStreamSource(void* dev, uint32_t stream, void* vb, uint32_t offset, uint32_t stride);
int32_t Dev_SetVertexShaderConstantF(void* dev, uint32_t startReg, const float* data, uint32_t vec4Count);
int32_t Dev_SetVertexShaderConstantB(void* dev, uint32_t startReg, const int32_t* data, uint32_t boolCount);
int32_t Dev_SetVertexShaderConstantI(void* dev, uint32_t startReg, const int32_t* data, uint32_t vec4Count);
int32_t Dev_SetPixelShaderConstantF(void* dev, uint32_t startReg, const float* data, uint32_t vec4Count);
int32_t Dev_SetPixelShaderConstantB(void* dev, uint32_t startReg, const int32_t* data, uint32_t boolCount);
int32_t Dev_SetPixelShaderConstantI(void* dev, uint32_t startReg, const int32_t* data, uint32_t vec4Count);

int32_t Dev_CreateTexture(void* dev, uint32_t w, uint32_t h, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void** outTex);
int32_t Dev_CreateCubeTexture(void* dev, uint32_t edge, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void** outCube);
int32_t Dev_CreateVolumeTexture(void* dev, uint32_t w, uint32_t h, uint32_t d, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool, void** outVol);
int32_t Dev_CreateRenderTarget(void* dev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t lockable, void** outSurf);
int32_t Dev_SetRenderTarget(void* dev, uint32_t idx, void* surf);
int32_t Dev_GetRenderTarget(void* dev, uint32_t idx, void** outSurf);
int32_t Dev_CreateDepthStencilSurface(void* dev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t msType, uint32_t msQual, int32_t discard, void** outSurf);
int32_t Dev_SetDepthStencilSurface(void* dev, void* surf);
int32_t Dev_GetDepthStencilSurface(void* dev, void** outSurf);
int32_t Dev_CreateOffscreenPlainSurface(void* dev, uint32_t w, uint32_t h, uint32_t fmt, uint32_t pool, void** outSurf);
int32_t Dev_GetRenderTargetData(void* dev, void* rtSurf, void* dstSurf);
int32_t Dev_GetFrontBufferData(void* dev, uint32_t swapChain, void* dstSurf);
int32_t Dev_StretchRect(void* dev, void* srcSurf, const Rect* srcRect, void* dstSurf, const Rect* dstRect, uint32_t filter);
int32_t Dev_CreateVertexBuffer(void* dev, uint32_t len, uint32_t usage, uint32_t fvf, uint32_t pool, void** outVB);
int32_t Dev_CreateIndexBuffer(void* dev, uint32_t len, uint32_t usage, uint32_t fmt, uint32_t pool, void** outIB);
int32_t Dev_CreateVertexDeclaration(void* dev, const VertexElement* elems, void** outDecl);
int32_t Dev_CreateVertexShader(void* dev, const uint32_t* func, void** outVS);
int32_t Dev_CreatePixelShader(void* dev, const uint32_t* func, void** outPS);
int32_t Dev_CreateQuery(void* dev, uint32_t type, void** outQuery);

int32_t Dev_DrawPrimitive(void* dev, uint32_t primType, uint32_t startVertex, uint32_t primCount);
int32_t Dev_DrawIndexedPrimitive(void* dev, uint32_t primType, int32_t baseVertex, uint32_t minVertexIdx, uint32_t numVerts, uint32_t startIndex, uint32_t primCount);
int32_t Dev_DrawIndexedPrimitiveUP(void* dev, uint32_t primType, uint32_t minVertexIdx, uint32_t numVerts, uint32_t primCount, const void* idxData, uint32_t idxFmt, const void* vtxData, uint32_t stride);

// Resource methods
uint32_t Res_SetPriority(void* res, uint32_t prio);
uint32_t BaseTex_GetLevelCount(void* tex);
uint32_t BaseTex_GetType(void* tex);
int32_t  Tex_GetLevelDesc(void* tex, uint32_t level, SurfaceDesc* out);
int32_t  Tex_GetSurfaceLevel(void* tex, uint32_t level, void** outSurf);
int32_t  Tex_LockRect(void* tex, uint32_t level, int32_t* outPitch, void** outBits, const Rect* rect, uint32_t flags);
int32_t  Tex_UnlockRect(void* tex, uint32_t level);
int32_t  Cube_GetLevelDesc(void* cube, uint32_t level, SurfaceDesc* out);
int32_t  Cube_GetCubeMapSurface(void* cube, uint32_t face, uint32_t level, void** outSurf);
int32_t  Vol_GetLevelDesc(void* vol, uint32_t level, VolumeDesc* out);
int32_t  Vol_LockBox(void* vol, uint32_t level, int32_t* outRowPitch, int32_t* outSlicePitch, void** outBits, const Box* box, uint32_t flags);
int32_t  Vol_UnlockBox(void* vol, uint32_t level);
int32_t  Surf_GetDesc(void* surf, SurfaceDesc* out);
int32_t  Surf_LockRect(void* surf, int32_t* outPitch, void** outBits, const Rect* rect, uint32_t flags);
int32_t  Surf_UnlockRect(void* surf);
int32_t  VB_Lock(void* vb, uint32_t offset, uint32_t size, void** outData, uint32_t flags);
int32_t  VB_Unlock(void* vb);
int32_t  IB_Lock(void* ib, uint32_t offset, uint32_t size, void** outData, uint32_t flags);
int32_t  IB_Unlock(void* ib);
int32_t  Query_Issue(void* q, uint32_t flags);
int32_t  Query_GetData(void* q, void* data, uint32_t size, uint32_t flags);

} // namespace dxvk_bridge
