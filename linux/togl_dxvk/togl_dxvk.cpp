// ToGL -> DXVK-Native (Vulkan) drop-in shim for 32-bit Linux Source SDK Base 2013 (Sep 2014).
// Implements the exact binary ABI expected by 2014 launcher.so and shaderapidx9.so,
// routing all Direct3D 9 rendering natively to Vulkan via libdxvk_d3d9.so.

#include "dxvk_bridge.h"

#include <dlfcn.h>
#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#define TOGL_EXPORT __attribute__((visibility("default")))

// ============================================================================
// Basic Win32 / ToGL types (exact 32-bit Linux Source SDK 2013 ABI)
// ============================================================================

typedef int INT;
typedef unsigned int UINT;
typedef unsigned int DWORD;
typedef unsigned long ULONG;
typedef long LONG;
typedef float FLOAT;
typedef unsigned short WORD;
typedef unsigned char BYTE;
typedef int BOOL;
typedef long HRESULT;
typedef void* VD3DHWND;
typedef void* VD3DHANDLE;
typedef const char* LPCSTR;
typedef const void* LPCVOID;

static constexpr HRESULT TOGL_S_OK               = 0;
static constexpr HRESULT TOGL_S_FALSE            = 1;
static constexpr HRESULT TOGL_E_FAIL             = (HRESULT)0x80004005L;
static constexpr HRESULT TOGL_D3DERR_NOTFOUND    = (HRESULT)0x88760866L;
static constexpr HRESULT TOGL_D3DERR_NOTAVAILABLE= (HRESULT)0x8876086AL;
static constexpr HRESULT TOGL_D3DERR_INVALIDCALL = (HRESULT)0x8876086CL;

static constexpr DWORD TOGL_D3DUSAGE_RENDERTARGET = 0x00000001u;
static constexpr DWORD TOGL_D3DUSAGE_DEPTHSTENCIL = 0x00000002u;
static constexpr DWORD TOGL_D3DUSAGE_DYNAMIC      = 0x00000200u;
static constexpr DWORD TOGL_D3DUSAGE_TEXTURE_SRGB = 0x80000000u;

// ============================================================================
// Exact ToGL enums (names MUST match shaderapidx9.so Itanium C++ mangling!)
// ============================================================================

enum _D3DFORMAT {
    TOGL_D3DFMT_INDEX16 = 0,
    TOGL_D3DFMT_D16,
    TOGL_D3DFMT_D24S8,
    TOGL_D3DFMT_A8R8G8B8,
    TOGL_D3DFMT_A4R4G4B4,
    TOGL_D3DFMT_X8R8G8B8,
    TOGL_D3DFMT_R5G6R5,
    TOGL_D3DFMT_X1R5G5B5,
    TOGL_D3DFMT_A1R5G5B5,
    TOGL_D3DFMT_L8,
    TOGL_D3DFMT_A8L8,
    TOGL_D3DFMT_A,
    TOGL_D3DFMT_DXT1,
    TOGL_D3DFMT_DXT3,
    TOGL_D3DFMT_DXT5,
    TOGL_D3DFMT_V8U8,
    TOGL_D3DFMT_Q8W8V8U8,
    TOGL_D3DFMT_X8L8V8U8,
    TOGL_D3DFMT_A16B16G16R16F,
    TOGL_D3DFMT_A16B16G16R16,
    TOGL_D3DFMT_R32F,
    TOGL_D3DFMT_A32B32G32R32F,
    TOGL_D3DFMT_R8G8B8,
    TOGL_D3DFMT_D24X4S4,
    TOGL_D3DFMT_A8,
    TOGL_D3DFMT_R5G6B5,
    TOGL_D3DFMT_D15S1,
    TOGL_D3DFMT_D24X8,
    TOGL_D3DFMT_VERTEXDATA,
    TOGL_D3DFMT_INDEX32,
    TOGL_D3DFMT_NV_INTZ  = 0x5a544e49,
    TOGL_D3DFMT_NV_RAWZ  = 0x5a574152,
    TOGL_D3DFMT_NV_NULL  = 0x4c4c554e,
    TOGL_D3DFMT_ATI_D16  = 0x36314644,
    TOGL_D3DFMT_ATI_D24S8= 0x34324644,
    TOGL_D3DFMT_ATI_2N   = 0x32495441,
    TOGL_D3DFMT_ATI_1N   = 0x31495441,
    TOGL_D3DFMT_UNKNOWN  = 0x31495442,
};

enum _D3DDEVTYPE {
    TOGL_D3DDEVTYPE_HAL = 1,
    TOGL_D3DDEVTYPE_REF = 2,
    TOGL_D3DDEVTYPE_NULLREF = 4,
    TOGL_D3DDEVTYPE_FORCE_DWORD = 0x7fffffff,
};

enum _D3DRESOURCETYPE {
    TOGL_D3DRTYPE_SURFACE = 1,
    TOGL_D3DRTYPE_TEXTURE = 3,
    TOGL_D3DRTYPE_VOLUMETEXTURE = 4,
    TOGL_D3DRTYPE_CUBETEXTURE = 5,
    TOGL_D3DRTYPE_VERTEXBUFFER = 6,
    TOGL_D3DRTYPE_INDEXBUFFER = 7,
    TOGL_D3DRTYPE_FORCE_DWORD = 0x7fffffff,
};

enum _D3DMULTISAMPLE_TYPE {
    TOGL_D3DMULTISAMPLE_NONE = 0,
    TOGL_D3DMULTISAMPLE_FORCE_DWORD = 0x7fffffff,
};

enum _D3DPOOL {
    TOGL_D3DPOOL_DEFAULT = 0,
    TOGL_D3DPOOL_MANAGED = 1,
    TOGL_D3DPOOL_SYSTEMMEM = 2,
    TOGL_D3DPOOL_SCRATCH = 3,
    TOGL_D3DPOOL_FORCE_DWORD = 0x7fffffff,
};

enum _D3DQUERYTYPE {
    TOGL_D3DQUERYTYPE_EVENT = 8,
    TOGL_D3DQUERYTYPE_OCCLUSION = 9,
};

enum _D3DRENDERSTATETYPE {
    TOGL_D3DRS_FORCE_DWORD = 0x7fffffff,
};

enum _D3DSAMPLERSTATETYPE {
    TOGL_D3DSAMP_FORCE_DWORD = 0x7fffffff,
};

enum _D3DTEXTUREFILTERTYPE {
    TOGL_D3DTEXF_NONE = 0,
    TOGL_D3DTEXF_POINT = 1,
    TOGL_D3DTEXF_LINEAR = 2,
    TOGL_D3DTEXF_ANISOTROPIC = 3,
    TOGL_D3DTEXF_FORCE_DWORD = 0x7fffffff,
};

enum _D3DTRANSFORMSTATETYPE {
    TOGL_D3DTS_FORCE_DWORD = 0x7fffffff,
};

enum _D3DTEXTURESTAGESTATETYPE {
    TOGL_D3DTSS_FORCE_DWORD = 0x7fffffff,
};

enum _D3DPRIMITIVETYPE {
    TOGL_D3DPT_POINTLIST = 1,
    TOGL_D3DPT_LINELIST = 2,
    TOGL_D3DPT_TRIANGLELIST = 4,
    TOGL_D3DPT_TRIANGLESTRIP = 5,
    TOGL_D3DPT_FORCE_DWORD = 0x7fffffff,
};

enum _D3DCUBEMAP_FACES {
    TOGL_D3DCUBEMAP_FACE_POSITIVE_X = 0,
    TOGL_D3DCUBEMAP_FACE_FORCE_DWORD = 0x7fffffff,
};

enum _D3DSWAPEFFECT {
    TOGL_D3DSWAPEFFECT_DISCARD = 1,
    TOGL_D3DSWAPEFFECT_COPY = 3,
    TOGL_D3DSWAPEFFECT_FORCE_DWORD = 0x7fffffff,
};

// ============================================================================
// Exact ToGL structs (names MUST match shaderapidx9.so mangling & layout!)
// ============================================================================

struct _RECT {
    int left, top, right, bottom;
};

struct _D3DRECT {
    LONG x1, y1, x2, y2;
};

struct _D3DBOX {
    UINT Left, Top, Right, Bottom, Front, Back;
};

struct _D3DLOCKED_RECT {
    INT Pitch;
    void* pBits;
};

struct _D3DLOCKED_BOX {
    INT RowPitch;
    INT SlicePitch;
    void* pBits;
};

struct _D3DSURFACE_DESC {
    _D3DFORMAT Format;
    _D3DRESOURCETYPE Type;
    DWORD Usage;
    _D3DPOOL Pool;
    _D3DMULTISAMPLE_TYPE MultiSampleType;
    DWORD MultiSampleQuality;
    UINT Width;
    UINT Height;
};
static_assert(sizeof(_D3DSURFACE_DESC) == 0x20, "_D3DSURFACE_DESC size");

struct _D3DVOLUME_DESC {
    _D3DFORMAT Format;
    _D3DRESOURCETYPE Type;
    DWORD Usage;
    _D3DPOOL Pool;
    UINT Width;
    UINT Height;
    UINT Depth;
};

struct _D3DVERTEXBUFFER_DESC {
    _D3DFORMAT Format;
    _D3DRESOURCETYPE Type;
    DWORD Usage;
    _D3DPOOL Pool;
    UINT Size;
    DWORD FVF;
};

struct _D3DINDEXBUFFER_DESC {
    _D3DFORMAT Format;
    _D3DRESOURCETYPE Type;
    DWORD Usage;
    _D3DPOOL Pool;
    UINT Size;
};

struct _D3DVERTEXELEMENT9 {
    WORD Stream;
    WORD Offset;
    BYTE Type;
    BYTE Method;
    BYTE Usage;
    BYTE UsageIndex;
};

struct _D3DDISPLAYMODE {
    UINT Width;
    UINT Height;
    UINT RefreshRate;
    _D3DFORMAT Format;
};

struct _D3DADAPTER_IDENTIFIER9 {
    char Driver[512];
    char Description[512];
    char DeviceName[32];
    int64_t DriverVersion;
    DWORD VendorId;
    DWORD DeviceId;
    DWORD SubSysId;
    DWORD Revision;
    DWORD VideoMemory;
};

struct _D3DPSHADERCAPS2_0 {
    DWORD Caps;
    INT DynamicFlowControlDepth;
    INT NumTemps;
    INT StaticFlowControlDepth;
    INT NumInstructionSlots;
};

struct _D3DCAPS9 {
    _D3DDEVTYPE DeviceType;
    DWORD Caps;
    DWORD Caps2;
    DWORD CursorCaps;
    DWORD DevCaps;
    DWORD PrimitiveMiscCaps;
    DWORD RasterCaps;
    DWORD TextureCaps;
    DWORD TextureFilterCaps;
    DWORD MaxTextureWidth, MaxTextureHeight;
    DWORD MaxVolumeExtent;
    DWORD MaxTextureAspectRatio;
    DWORD MaxAnisotropy;
    DWORD TextureOpCaps;
    DWORD MaxTextureBlendStages;
    DWORD MaxSimultaneousTextures;
    DWORD VertexProcessingCaps;
    DWORD MaxActiveLights;
    DWORD MaxUserClipPlanes;
    DWORD MaxVertexBlendMatrices;
    DWORD MaxVertexBlendMatrixIndex;
    DWORD MaxPrimitiveCount;
    DWORD MaxStreams;
    DWORD VertexShaderVersion;
    DWORD MaxVertexShaderConst;
    DWORD PixelShaderVersion;
    DWORD DevCaps2;
    _D3DPSHADERCAPS2_0 PS20Caps;
    DWORD NumSimultaneousRTs;
    DWORD MaxVertexShader30InstructionSlots;
    DWORD MaxPixelShader30InstructionSlots;
    DWORD FakeSRGBWrite;
    DWORD MixedSizeTargets;
    DWORD CanDoSRGBReadFromRTs;
};

struct _D3DPRESENT_PARAMETERS_ {
    UINT BackBufferWidth;
    UINT BackBufferHeight;
    _D3DFORMAT BackBufferFormat;
    UINT BackBufferCount;
    _D3DMULTISAMPLE_TYPE MultiSampleType;
    DWORD MultiSampleQuality;
    _D3DSWAPEFFECT SwapEffect;
    VD3DHWND hDeviceWindow;
    BOOL Windowed;
    BOOL EnableAutoDepthStencil;
    _D3DFORMAT AutoDepthStencilFormat;
    DWORD Flags;
    UINT FullScreen_RefreshRateInHz;
    UINT PresentationInterval;
};

struct _D3DVIEWPORT9 {
    DWORD X, Y, Width, Height;
    float MinZ, MaxZ;
};

struct _D3DGAMMARAMP {
    WORD red[256];
    WORD green[256];
    WORD blue[256];
};

struct _D3DCOLORVALUE {
    float r, g, b, a;
};

struct _D3DMATERIAL9 {
    _D3DCOLORVALUE Diffuse, Ambient, Specular, Emissive;
    float Power;
};

struct _D3DVECTOR {
    float x, y, z;
};

struct _D3DLIGHT9 {
    DWORD Type;
    _D3DCOLORVALUE Diffuse, Specular, Ambient;
    _D3DVECTOR Position, Direction;
    float Range, Falloff, Attenuation0, Attenuation1, Attenuation2, Theta, Phi;
};

struct _D3DMATRIX {
    union {
        struct {
            float _11, _12, _13, _14;
            float _21, _22, _23, _24;
            float _31, _32, _33, _34;
            float _41, _42, _43, _44;
        };
        float m[4][4];
    };
};

struct RGNDATA {};

struct GLMShaderPairInfo {
    int  m_status;  // -1 = end of table, 0 = empty slot, 1 = active pair
    char m_vsName[128];
    int  m_vsStaticIndex;
    int  m_vsDynamicIndex;
    char m_psName[128];
    int  m_psStaticIndex;
    int  m_psDynamicIndex;
};

struct IDirect3DDevice9Params {
    UINT m_adapter;
    _D3DDEVTYPE m_deviceType;
    VD3DHWND m_focusWindow;
    DWORD m_behaviorFlags;
    _D3DPRESENT_PARAMETERS_ m_presentationParameters;
};
static_assert(sizeof(IDirect3DDevice9Params) == 0x48, "IDirect3DDevice9Params size");

// ============================================================================
// Format conversion: ToGL _D3DFORMAT <-> Real Direct3D 9 D3DFORMAT
// ============================================================================

static uint32_t ToGLFormatToD3D9(_D3DFORMAT fmt) {
    switch ((uint32_t)fmt) {
        case TOGL_D3DFMT_INDEX16:         return 101; // D3DFMT_INDEX16
        case TOGL_D3DFMT_D16:             return 80;  // D3DFMT_D16
        case TOGL_D3DFMT_D24S8:           return 75;  // D3DFMT_D24S8
        case TOGL_D3DFMT_A8R8G8B8:        return 21;  // D3DFMT_A8R8G8B8
        case TOGL_D3DFMT_A4R4G4B4:        return 26;  // D3DFMT_A4R4G4B4
        case TOGL_D3DFMT_X8R8G8B8:        return 22;  // D3DFMT_X8R8G8B8
        case TOGL_D3DFMT_R5G6R5:          return 23;  // D3DFMT_R5G6B5
        case TOGL_D3DFMT_X1R5G5B5:        return 24;  // D3DFMT_X1R5G5B5
        case TOGL_D3DFMT_A1R5G5B5:        return 25;  // D3DFMT_A1R5G5B5
        case TOGL_D3DFMT_L8:              return 50;  // D3DFMT_L8
        case TOGL_D3DFMT_A8L8:            return 51;  // D3DFMT_A8L8
        case TOGL_D3DFMT_A:               return 28;  // D3DFMT_A8
        case TOGL_D3DFMT_DXT1:            return 0x31545844u; // 'DXT1'
        case TOGL_D3DFMT_DXT3:            return 0x33545844u; // 'DXT3'
        case TOGL_D3DFMT_DXT5:            return 0x35545844u; // 'DXT5'
        case TOGL_D3DFMT_V8U8:            return 60;  // D3DFMT_V8U8
        case TOGL_D3DFMT_Q8W8V8U8:        return 63;  // D3DFMT_Q8W8V8U8
        case TOGL_D3DFMT_X8L8V8U8:        return 62;  // D3DFMT_X8L8V8U8
        case TOGL_D3DFMT_A16B16G16R16F:   return 113; // D3DFMT_A16B16G16R16F
        case TOGL_D3DFMT_A16B16G16R16:    return 36;  // D3DFMT_A16B16G16R16
        case TOGL_D3DFMT_R32F:            return 114; // D3DFMT_R32F
        case TOGL_D3DFMT_A32B32G32R32F:   return 116; // D3DFMT_A32B32G32R32F
        case TOGL_D3DFMT_R8G8B8:          return 20;  // D3DFMT_R8G8B8
        case TOGL_D3DFMT_D24X4S4:         return 79;  // D3DFMT_D24X4S4
        case TOGL_D3DFMT_A8:              return 28;  // D3DFMT_A8
        case TOGL_D3DFMT_R5G6B5:          return 23;  // D3DFMT_R5G6B5
        case TOGL_D3DFMT_D15S1:           return 73;  // D3DFMT_D15S1
        case TOGL_D3DFMT_D24X8:           return 77;  // D3DFMT_D24X8
        case TOGL_D3DFMT_VERTEXDATA:      return 100; // D3DFMT_VERTEXDATA
        case TOGL_D3DFMT_INDEX32:         return 102; // D3DFMT_INDEX32
        case TOGL_D3DFMT_NV_INTZ:         return 0x5a544e49u; // 'INTZ'
        case TOGL_D3DFMT_NV_RAWZ:         return 0x5a574152u; // 'RAWZ'
        case TOGL_D3DFMT_NV_NULL:         return 0x4c4c554eu; // 'NULL'
        case TOGL_D3DFMT_ATI_D16:         return 0x36314644u; // 'DF16'
        case TOGL_D3DFMT_ATI_D24S8:       return 0x34324644u; // 'DF24'
        case TOGL_D3DFMT_ATI_2N:          return 0x32495441u; // 'ATI2'
        case TOGL_D3DFMT_ATI_1N:          return 0x31495441u; // 'ATI1'
        default:                          return 0; // D3DFMT_UNKNOWN
    }
}

static _D3DFORMAT D3D9FormatToToGL(uint32_t fmt) {
    switch (fmt) {
        case 101: return TOGL_D3DFMT_INDEX16;
        case 80:  return TOGL_D3DFMT_D16;
        case 75:  return TOGL_D3DFMT_D24S8;
        case 21:  return TOGL_D3DFMT_A8R8G8B8;
        case 26:  return TOGL_D3DFMT_A4R4G4B4;
        case 22:  return TOGL_D3DFMT_X8R8G8B8;
        case 23:  return TOGL_D3DFMT_R5G6B5;
        case 24:  return TOGL_D3DFMT_X1R5G5B5;
        case 25:  return TOGL_D3DFMT_A1R5G5B5;
        case 50:  return TOGL_D3DFMT_L8;
        case 51:  return TOGL_D3DFMT_A8L8;
        case 28:  return TOGL_D3DFMT_A8;
        case 0x31545844u: return TOGL_D3DFMT_DXT1;
        case 0x33545844u: return TOGL_D3DFMT_DXT3;
        case 0x35545844u: return TOGL_D3DFMT_DXT5;
        case 60:  return TOGL_D3DFMT_V8U8;
        case 63:  return TOGL_D3DFMT_Q8W8V8U8;
        case 62:  return TOGL_D3DFMT_X8L8V8U8;
        case 113: return TOGL_D3DFMT_A16B16G16R16F;
        case 36:  return TOGL_D3DFMT_A16B16G16R16;
        case 114: return TOGL_D3DFMT_R32F;
        case 116: return TOGL_D3DFMT_A32B32G32R32F;
        case 20:  return TOGL_D3DFMT_R8G8B8;
        case 79:  return TOGL_D3DFMT_D24X4S4;
        case 73:  return TOGL_D3DFMT_D15S1;
        case 77:  return TOGL_D3DFMT_D24X8;
        case 100: return TOGL_D3DFMT_VERTEXDATA;
        case 102: return TOGL_D3DFMT_INDEX32;
        case 0x5a544e49u: return TOGL_D3DFMT_NV_INTZ;
        case 0x5a574152u: return TOGL_D3DFMT_NV_RAWZ;
        case 0x4c4c554eu: return TOGL_D3DFMT_NV_NULL;
        case 0x36314644u: return TOGL_D3DFMT_ATI_D16;
        case 0x34324644u: return TOGL_D3DFMT_ATI_D24S8;
        case 0x32495441u: return TOGL_D3DFMT_ATI_2N;
        case 0x31495441u: return TOGL_D3DFMT_ATI_1N;
        default:  return TOGL_D3DFMT_UNKNOWN;
    }
}

static uint32_t ToGLAddressToD3D9(uint32_t addr) {
    switch (addr) {
        case 0: return 1; // D3DTADDRESS_WRAP
        case 1: return 3; // D3DTADDRESS_CLAMP
        case 2: return 4; // D3DTADDRESS_BORDER
        default: return 1;
    }
}

static uint32_t GLCompareToD3D9(uint32_t glFunc) {
    switch (glFunc) {
        case 0x0200: return 1; // NEVER
        case 0x0201: return 2; // LESS
        case 0x0202: return 3; // EQUAL
        case 0x0203: return 4; // LESSEQUAL
        case 0x0204: return 5; // GREATER
        case 0x0205: return 6; // NOTEQUAL
        case 0x0206: return 7; // GREATEREQUAL
        case 0x0207: return 8; // ALWAYS
        default:     return 4;
    }
}

static uint32_t GLBlendOpToD3D9(uint32_t glOp) {
    switch (glOp) {
        case 0x8006: return 1; // ADD
        case 0x800A: return 2; // SUBTRACT
        case 0x800B: return 3; // REVSUBTRACT
        case 0x8007: return 4; // MIN
        case 0x8008: return 5; // MAX
        default:     return 1;
    }
}

static uint32_t GLBlendFactorToD3D9(uint32_t glFac) {
    switch (glFac) {
        case 0x0000: return 1;  // ZERO
        case 0x0001: return 2;  // ONE
        case 0x0300: return 3;  // SRCCOLOR
        case 0x0301: return 4;  // INVSRCCOLOR
        case 0x0302: return 5;  // SRCALPHA
        case 0x0303: return 6;  // INVSRCALPHA
        case 0x0304: return 7;  // DESTALPHA
        case 0x0305: return 8;  // INVDESTALPHA
        case 0x0306: return 9;  // DESTCOLOR
        case 0x0307: return 10; // INVDESTCOLOR
        case 0x0308: return 11; // SRCALPHASAT
        default:     return 2;
    }
}

static uint32_t GLStencilOpToD3D9(uint32_t glOp) {
    switch (glOp) {
        case 0x1E00: return 1; // KEEP
        case 0x0000: return 2; // ZERO
        case 0x1E01: return 3; // REPLACE
        case 0x1E02: return 4; // INCRSAT
        case 0x1E03: return 5; // DECRSAT
        case 0x150A: return 6; // INVERT
        case 0x8507: return 7; // INCR
        case 0x8508: return 8; // DECR
        default:     return 1;
    }
}

static uint32_t D3D9CompareToGL(uint32_t d3dFunc) {
    switch (d3dFunc) {
        case 1: return 0x0200; // GL_NEVER
        case 2: return 0x0201; // GL_LESS
        case 3: return 0x0202; // GL_EQUAL
        case 4: return 0x0203; // GL_LEQUAL
        case 5: return 0x0204; // GL_GREATER
        case 6: return 0x0205; // GL_NOTEQUAL
        case 7: return 0x0206; // GL_GEQUAL
        case 8: return 0x0207; // GL_ALWAYS
        default: return 0x0207;
    }
}

static uint32_t D3D9BlendOpToGL(uint32_t d3dOp) {
    switch (d3dOp) {
        case 1: return 0x8006; // GL_FUNC_ADD
        case 2: return 0x800A; // GL_FUNC_SUBTRACT
        case 3: return 0x800B; // GL_FUNC_REVERSE_SUBTRACT
        case 4: return 0x8007; // GL_MIN
        case 5: return 0x8008; // GL_MAX
        default: return 0x8006;
    }
}

static uint32_t D3D9BlendFactorToGL(uint32_t d3dFac) {
    switch (d3dFac) {
        case 1:  return 0x0000; // GL_ZERO
        case 2:  return 0x0001; // GL_ONE
        case 3:  return 0x0300; // GL_SRC_COLOR
        case 4:  return 0x0301; // GL_ONE_MINUS_SRC_COLOR
        case 5:  return 0x0302; // GL_SRC_ALPHA
        case 6:  return 0x0303; // GL_ONE_MINUS_SRC_ALPHA
        case 7:  return 0x0304; // GL_DST_ALPHA
        case 8:  return 0x0305; // GL_ONE_MINUS_DST_ALPHA
        case 9:  return 0x0306; // GL_DST_COLOR
        case 10: return 0x0307; // GL_ONE_MINUS_DST_COLOR
        case 11: return 0x0308; // GL_SRC_ALPHA_SATURATE
        default: return 0x0001;
    }
}

static uint32_t D3D9StencilOpToGL(uint32_t d3dOp) {
    switch (d3dOp) {
        case 1: return 0x1E00; // GL_KEEP
        case 2: return 0x0000; // GL_ZERO
        case 3: return 0x1E01; // GL_REPLACE
        case 4: return 0x1E02; // GL_INCR
        case 5: return 0x1E03; // GL_DECR
        case 6: return 0x150A; // GL_INVERT
        case 7: return 0x8507; // GL_INCR_WRAP
        case 8: return 0x8508; // GL_DECR_WRAP
        default: return 0x1E00;
    }
}

static uint32_t D3D9FillModeToGL(uint32_t d3dMode) {
    switch (d3dMode) {
        case 1: return 0x1B00; // GL_POINT
        case 2: return 0x1B01; // GL_LINE
        case 3: return 0x1B02; // GL_FILL
        default: return 0x1B02;
    }
}

static void CopySurfDesc(const dxvk_bridge::SurfaceDesc& src, _D3DSURFACE_DESC* dst) {
    if (!dst) return;
    dst->Format = D3D9FormatToToGL(src.d3d9Format);
    dst->Type = (_D3DRESOURCETYPE)src.type;
    dst->Usage = src.usage;
    dst->Pool = (_D3DPOOL)src.pool;
    dst->MultiSampleType = (_D3DMULTISAMPLE_TYPE)src.multiSampleType;
    dst->MultiSampleQuality = src.multiSampleQuality;
    dst->Width = src.width;
    dst->Height = src.height;
}

static void CopyVolDesc(const dxvk_bridge::VolumeDesc& src, _D3DVOLUME_DESC* dst) {
    if (!dst) return;
    dst->Format = D3D9FormatToToGL(src.d3d9Format);
    dst->Type = (_D3DRESOURCETYPE)src.type;
    dst->Usage = src.usage;
    dst->Pool = (_D3DPOOL)src.pool;
    dst->Width = src.width;
    dst->Height = src.height;
    dst->Depth = src.depth;
}

static void CopyCaps(const dxvk_bridge::CapsInfo& src, _D3DCAPS9* dst) {
    if (!dst) return;
    memset(dst, 0, sizeof(*dst));
    dst->DeviceType = (_D3DDEVTYPE)src.deviceType;
    dst->Caps = src.caps;
    dst->Caps2 = src.caps2;
    dst->CursorCaps = src.cursorCaps;
    dst->DevCaps = src.devCaps;
    dst->PrimitiveMiscCaps = src.primitiveMiscCaps;
    dst->RasterCaps = src.rasterCaps;
    dst->TextureCaps = src.textureCaps;
    dst->TextureFilterCaps = src.textureFilterCaps;
    dst->MaxTextureWidth = src.maxTextureWidth;
    dst->MaxTextureHeight = src.maxTextureHeight;
    dst->MaxVolumeExtent = src.maxVolumeExtent;
    dst->MaxTextureAspectRatio = src.maxTextureAspectRatio;
    dst->MaxAnisotropy = src.maxAnisotropy;
    dst->TextureOpCaps = src.textureOpCaps;
    dst->MaxTextureBlendStages = src.maxTextureBlendStages;
    dst->MaxSimultaneousTextures = src.maxSimultaneousTextures;
    dst->VertexProcessingCaps = src.vertexProcessingCaps;
    dst->MaxActiveLights = src.maxActiveLights;
    dst->MaxUserClipPlanes = src.maxUserClipPlanes;
    dst->MaxVertexBlendMatrices = src.maxVertexBlendMatrices;
    dst->MaxVertexBlendMatrixIndex = src.maxVertexBlendMatrixIndex;
    dst->MaxPrimitiveCount = src.maxPrimitiveCount;
    dst->MaxStreams = src.maxStreams;
    dst->VertexShaderVersion = src.vertexShaderVersion;
    dst->MaxVertexShaderConst = src.maxVertexShaderConst < 256 ? 256 : src.maxVertexShaderConst;
    dst->PixelShaderVersion = src.pixelShaderVersion;
    dst->DevCaps2 = src.devCaps2;
    dst->PS20Caps.Caps = src.ps20Caps.caps;
    dst->PS20Caps.DynamicFlowControlDepth = src.ps20Caps.dynamicFlowControlDepth;
    dst->PS20Caps.NumTemps = src.ps20Caps.numTemps;
    dst->PS20Caps.StaticFlowControlDepth = src.ps20Caps.staticFlowControlDepth;
    dst->PS20Caps.NumInstructionSlots = src.ps20Caps.numInstructionSlots;
    dst->NumSimultaneousRTs = src.numSimultaneousRTs;
    dst->MaxVertexShader30InstructionSlots = src.maxVertexShader30InstructionSlots;
    dst->MaxPixelShader30InstructionSlots = src.maxPixelShader30InstructionSlots;
    // Posix/ToGL extensions: DXVK handles real sRGB writes, mixed target sizes, sRGB RT reads!
    dst->FakeSRGBWrite = 0;
    dst->MixedSizeTargets = 1;
    dst->CanDoSRGBReadFromRTs = 1;
}

// ============================================================================
// SDL2 Interposition: create Vulkan window instead of OpenGL & stub SDL_GL_*
// ============================================================================

static void* g_sdlWindow = nullptr;
static int   g_swapInterval = 0;

static void* ResolveRealSDL(const char* name) {
    void* sym = dlsym(RTLD_NEXT, name);
    if (!sym) {
        static void* sdlHandle = nullptr;
        if (!sdlHandle) sdlHandle = dlopen("libSDL2-2.0.so.0", RTLD_LAZY | RTLD_NOLOAD);
        if (!sdlHandle) sdlHandle = dlopen("libSDL2-2.0.so.0", RTLD_LAZY);
        if (sdlHandle) sym = dlsym(sdlHandle, name);
    }
    return sym;
}

extern "C" {

static constexpr uint32_t kSDL_WINDOW_OPENGL = 0x00000002u;
static constexpr uint32_t kSDL_WINDOW_VULKAN = 0x10000000u;

static const char* RewriteTitleForVulkan(const char* title, char* buf, size_t cap) {
    if (!title) return nullptr;
    const char* suffix = " - OpenGL";
    const size_t slen = strlen(suffix);
    const size_t tlen = strlen(title);
    if (tlen >= slen && strcmp(title + tlen - slen, suffix) == 0 && tlen - slen + 10 < cap) {
        memcpy(buf, title, tlen - slen);
        memcpy(buf + tlen - slen, " - Vulkan", 10);
        return buf;
    }
    return title;
}

TOGL_EXPORT void* SDL_CreateWindow(const char* title, int x, int y, int w, int h, uint32_t flags) {
    typedef void* (*Fn)(const char*, int, int, int, int, uint32_t);
    static Fn realFn = nullptr;
    if (!realFn) realFn = (Fn)ResolveRealSDL("SDL_CreateWindow");
    if (!realFn) return nullptr;

    char titleBuf[512];
    const char* vkTitle = RewriteTitleForVulkan(title, titleBuf, sizeof(titleBuf));
    uint32_t newFlags = (flags & ~kSDL_WINDOW_OPENGL) | kSDL_WINDOW_VULKAN;
    void* win = realFn(vkTitle, x, y, w, h, newFlags);
    fprintf(stderr, "[togl_dxvk] SDL_CreateWindow('%s', %dx%d, flags=0x%x -> 0x%x) => %p\n",
            vkTitle ? vkTitle : "", w, h, flags, newFlags, win);
    if (win) g_sdlWindow = win;
    return win;
}

TOGL_EXPORT void SDL_SetWindowTitle(void* window, const char* title) {
    typedef void (*Fn)(void*, const char*);
    static Fn realFn = nullptr;
    if (!realFn) realFn = (Fn)ResolveRealSDL("SDL_SetWindowTitle");
    if (!realFn) return;
    char titleBuf[512];
    realFn(window, RewriteTitleForVulkan(title, titleBuf, sizeof(titleBuf)));
}

TOGL_EXPORT void SDL_DestroyWindow(void* window) {
    typedef void (*Fn)(void*);
    static Fn realFn = nullptr;
    if (!realFn) realFn = (Fn)ResolveRealSDL("SDL_DestroyWindow");
    if (window == g_sdlWindow) g_sdlWindow = nullptr;
    if (realFn) realFn(window);
}

TOGL_EXPORT int SDL_GL_LoadLibrary(const char*) { return 0; }
TOGL_EXPORT void SDL_GL_UnloadLibrary(void) {}
TOGL_EXPORT int SDL_GL_SetAttribute(int, int) { return 0; }
TOGL_EXPORT void* SDL_GL_CreateContext(void*) { return (void*)0x1; }
TOGL_EXPORT void SDL_GL_DeleteContext(void*) {}
TOGL_EXPORT int SDL_GL_MakeCurrent(void*, void*) { return 0; }
TOGL_EXPORT void SDL_GL_SwapWindow(void*) {}
TOGL_EXPORT int SDL_GL_SetSwapInterval(int interval) { g_swapInterval = interval; return 0; }

static void DummyGLProc() {}
TOGL_EXPORT void* SDL_GL_GetProcAddress(const char*) { return (void*)&DummyGLProc; }

} // extern "C"

// ============================================================================
// Exact ToGL binary-compatible class hierarchy & GLMContext shadow
// ============================================================================

struct IDirect3DDevice9;
struct IDirect3DSurface9;
struct IDirect3DVertexDeclaration9;
struct IDirect3DVertexBuffer9;
struct IDirect3DIndexBuffer9;
struct IDirect3DVertexShader9;
struct IDirect3DPixelShader9;
struct IDirect3DBaseTexture9;

struct FakeGLMTex {
    uint32_t m_texName;
    uint32_t m_texGLTarget;
    IDirect3DBaseTexture9* m_owner;
};

struct CGLMBuffer {
    uint32_t m_dummy;
};

struct CGLMProgram {
    void* m_owner;
};

struct CGLMQuery {
    void* m_owner;
};

struct GLMSamplerSlot {
    FakeGLMTex* m_pBoundTex; // +0
    uint32_t    m_bits;      // +4
    uint32_t    m_borderColor; // +8
};
static_assert(sizeof(GLMSamplerSlot) == 12, "GLMSamplerSlot size");

// Exact layout of GLMContext matching every verified offset in 2014 shaderapidx9.so / libtogl.so!
struct GLMContext {
    uint8_t  _pad00[0x50];
    uint8_t  m_bUseSamplerObjects;        // +0x50 (must be 0 so SetTexture marks sampler dirty!)
    uint8_t  _pad51[0x136 - 0x51];
    uint8_t  m_hasSRGBWrite;              // +0x136 (must be 1 so D3DRS_SRGBWRITEENABLE calls glEnable/Disable!)
    uint8_t  _pad137[0x321 - 0x137];
    uint8_t  m_bUseBoneUniformBuffers;    // +0x321 (must be 0 so VS constants use simple linear dirty range!)
    uint8_t  _pad322[0x454 - 0x322];
    int32_t  m_activeTexture;             // +0x454
    GLMSamplerSlot m_samplers[16];        // +0x458 .. +0x517
    uint8_t  m_nDirtySamplerFlags[16];    // +0x518 .. +0x527 (1 = not yet in dirty list)
    uint32_t m_nNumDirtySamplers;         // +0x528
    uint8_t  m_nDirtySamplers[16];        // +0x52c .. +0x53b
    uint8_t  _pad53c[0x1d98 - 0x53c];
    CGLMProgram* m_drawingProgram[2];     // +0x1d98 (VS), +0x1d9c (PS)
    uint8_t  m_bDirtyPrograms;            // +0x1da0
    uint8_t  _pad1da1[3];
    float    m_vsParamsF[256][4];         // +0x1da4 .. +0x2da3
    int32_t  m_vsFirstDirty;              // +0x2da4
    int32_t  m_vsHighWater;               // +0x2da8
    int32_t  m_vsHighWaterBone;           // +0x2dac
    float    m_psParamsF[256][4];         // +0x2db0 .. +0x3daf
    int32_t  m_psFirstDirty;              // +0x3db0
    int32_t  m_psHighWater;               // +0x3db4
    int32_t  m_psHighWaterBone;           // +0x3db8
    int32_t  m_vsParamsB[16];             // +0x3dbc .. +0x3dfb
    uint32_t m_vsDirtyB;                  // +0x3dfc
    uint8_t  _pad3e00[0x3e44 - 0x3e00];
    int32_t  m_vsParamsI[16][4];          // +0x3e44 .. +0x3f43
    uint32_t m_vsDirtyI;                  // +0x3f44
    uint8_t  _pad3f48[0x4050 - 0x3f48];
    CGLMProgram* m_pNullFragmentProgram;  // +0x4050
    uint8_t  _pad4054[0x4430 - 0x4054];
    uint32_t m_maxUsedVSConstHint;        // +0x4430
    uint8_t  _padTail[0x1000];
};

static_assert(offsetof(GLMContext, m_bUseSamplerObjects) == 0x50, "m_bUseSamplerObjects");
static_assert(offsetof(GLMContext, m_hasSRGBWrite) == 0x136, "m_hasSRGBWrite");
static_assert(offsetof(GLMContext, m_bUseBoneUniformBuffers) == 0x321, "m_bUseBoneUniformBuffers");
static_assert(offsetof(GLMContext, m_activeTexture) == 0x454, "m_activeTexture");
static_assert(offsetof(GLMContext, m_samplers) == 0x458, "m_samplers");
static_assert(offsetof(GLMContext, m_nDirtySamplerFlags) == 0x518, "m_nDirtySamplerFlags");
static_assert(offsetof(GLMContext, m_nNumDirtySamplers) == 0x528, "m_nNumDirtySamplers");
static_assert(offsetof(GLMContext, m_nDirtySamplers) == 0x52c, "m_nDirtySamplers");
static_assert(offsetof(GLMContext, m_drawingProgram) == 0x1d98, "m_drawingProgram");
static_assert(offsetof(GLMContext, m_bDirtyPrograms) == 0x1da0, "m_bDirtyPrograms");
static_assert(offsetof(GLMContext, m_vsParamsF) == 0x1da4, "m_vsParamsF");
static_assert(offsetof(GLMContext, m_vsFirstDirty) == 0x2da4, "m_vsFirstDirty");
static_assert(offsetof(GLMContext, m_vsHighWater) == 0x2da8, "m_vsHighWater");
static_assert(offsetof(GLMContext, m_psParamsF) == 0x2db0, "m_psParamsF");
static_assert(offsetof(GLMContext, m_psFirstDirty) == 0x3db0, "m_psFirstDirty");
static_assert(offsetof(GLMContext, m_psHighWater) == 0x3db4, "m_psHighWater");
static_assert(offsetof(GLMContext, m_vsParamsB) == 0x3dbc, "m_vsParamsB");
static_assert(offsetof(GLMContext, m_vsDirtyB) == 0x3dfc, "m_vsDirtyB");
static_assert(offsetof(GLMContext, m_vsParamsI) == 0x3e44, "m_vsParamsI");
static_assert(offsetof(GLMContext, m_vsDirtyI) == 0x3f44, "m_vsDirtyI");
static_assert(offsetof(GLMContext, m_pNullFragmentProgram) == 0x4050, "m_pNullFragmentProgram");
static_assert(offsetof(GLMContext, m_maxUsedVSConstHint) == 0x4430, "m_maxUsedVSConstHint");

// Base IUnknown matching ToGL's exact 16-byte layout
struct TOGL_EXPORT IUnknown {
    int m_refcount[2];
    bool m_mark;

    IUnknown() { m_refcount[0] = 1; m_refcount[1] = 0; m_mark = false; }
    virtual ~IUnknown() {}

    void AddRef(int which = 0, char* = nullptr) { m_refcount[which]++; }
    ULONG Release(int which = 0, char* = nullptr) {
        m_refcount[which]--;
        if (!m_refcount[0] && !m_refcount[1]) {
            delete this;
            return 0;
        }
        return (ULONG)m_refcount[0];
    }
};
static_assert(sizeof(IUnknown) == 16, "IUnknown size");

struct TOGL_EXPORT IDirect3DResource9 : public IUnknown {
    IDirect3DDevice9* m_device;
    _D3DRESOURCETYPE  m_restype;

    IDirect3DResource9() : m_device(nullptr), m_restype(TOGL_D3DRTYPE_SURFACE) {}
    virtual ~IDirect3DResource9() {}
    DWORD SetPriority(DWORD PriorityNew);
};
static_assert(sizeof(IDirect3DResource9) == 24, "IDirect3DResource9 size");

struct TOGL_EXPORT IDirect3DSurface9 : public IDirect3DResource9 {
    _D3DSURFACE_DESC m_desc;
    FakeGLMTex*      m_tex;
    int              m_face;
    int              m_mip;
    // Extra fields (after ToGL fields; never accessed inline by shaderapidx9.so)
    void*            m_dxvkSurf;

    IDirect3DSurface9() : m_tex(nullptr), m_face(0), m_mip(0), m_dxvkSurf(nullptr) {
        memset(&m_desc, 0, sizeof(m_desc));
        m_restype = TOGL_D3DRTYPE_SURFACE;
    }
    virtual ~IDirect3DSurface9();
    HRESULT LockRect(_D3DLOCKED_RECT* pLockedRect, const _RECT* pRect, DWORD Flags);
    HRESULT UnlockRect();
    HRESULT GetDesc(_D3DSURFACE_DESC* pDesc);
};

struct TOGL_EXPORT IDirect3DBaseTexture9 : public IDirect3DResource9 {
    _D3DSURFACE_DESC m_descZero;
    FakeGLMTex*      m_tex;
    // Extra DXVK backing
    FakeGLMTex       m_fakeTex;
    void*            m_dxvkTex;

    IDirect3DBaseTexture9() : m_tex(&m_fakeTex), m_dxvkTex(nullptr) {
        memset(&m_descZero, 0, sizeof(m_descZero));
        static uint32_t s_nextTexId = 1;
        m_fakeTex.m_texName = s_nextTexId++;
        m_fakeTex.m_texGLTarget = 0x0DE1; // GL_TEXTURE_2D
        m_fakeTex.m_owner = this;
    }
    virtual ~IDirect3DBaseTexture9();
    _D3DRESOURCETYPE GetType();
    DWORD GetLevelCount();
    HRESULT GetLevelDesc(UINT Level, _D3DSURFACE_DESC* pDesc);
};
static_assert(offsetof(IDirect3DBaseTexture9, m_tex) == 0x38, "IDirect3DBaseTexture9::m_tex");

struct TOGL_EXPORT IDirect3DTexture9 : public IDirect3DBaseTexture9 {
    IDirect3DSurface9* m_surfZero;

    IDirect3DTexture9() : m_surfZero(nullptr) { m_restype = TOGL_D3DRTYPE_TEXTURE; }
    virtual ~IDirect3DTexture9();
    HRESULT LockRect(UINT Level, _D3DLOCKED_RECT* pLockedRect, const _RECT* pRect, DWORD Flags);
    HRESULT UnlockRect(UINT Level);
    HRESULT GetSurfaceLevel(UINT Level, IDirect3DSurface9** ppSurfaceLevel);
};

struct TOGL_EXPORT IDirect3DCubeTexture9 : public IDirect3DBaseTexture9 {
    IDirect3DSurface9* m_surfZero[6];

    IDirect3DCubeTexture9() {
        memset(m_surfZero, 0, sizeof(m_surfZero));
        m_restype = TOGL_D3DRTYPE_CUBETEXTURE;
        m_fakeTex.m_texGLTarget = 0x8513; // GL_TEXTURE_CUBE_MAP
    }
    virtual ~IDirect3DCubeTexture9();
    HRESULT GetCubeMapSurface(_D3DCUBEMAP_FACES FaceType, UINT Level, IDirect3DSurface9** ppCubeMapSurface);
    HRESULT GetLevelDesc(UINT Level, _D3DSURFACE_DESC* pDesc);
};

struct TOGL_EXPORT IDirect3DVolumeTexture9 : public IDirect3DBaseTexture9 {
    IDirect3DSurface9* m_surfZero;
    _D3DVOLUME_DESC    m_volDescZero;

    IDirect3DVolumeTexture9() : m_surfZero(nullptr) {
        memset(&m_volDescZero, 0, sizeof(m_volDescZero));
        m_restype = TOGL_D3DRTYPE_VOLUMETEXTURE;
        m_fakeTex.m_texGLTarget = 0x806F; // GL_TEXTURE_3D
    }
    virtual ~IDirect3DVolumeTexture9();
    HRESULT LockBox(UINT Level, _D3DLOCKED_BOX* pLockedVolume, const _D3DBOX* pBox, DWORD Flags);
    HRESULT UnlockBox(UINT Level);
    HRESULT GetLevelDesc(UINT Level, _D3DVOLUME_DESC* pDesc);
};

struct TOGL_EXPORT IDirect3DVertexDeclaration9 : public IUnknown {
    IDirect3DDevice9* m_device;
    void*             m_dxvkDecl;

    IDirect3DVertexDeclaration9() : m_device(nullptr), m_dxvkDecl(nullptr) {}
    virtual ~IDirect3DVertexDeclaration9();
};

struct TOGL_EXPORT IDirect3DQuery9 : public IDirect3DResource9 {
    _D3DQUERYTYPE m_type;
    GLMContext*   m_ctx;
    CGLMQuery*    m_query;
    void*         m_dxvkQuery;

    IDirect3DQuery9() : m_type(TOGL_D3DQUERYTYPE_EVENT), m_ctx(nullptr), m_query(nullptr), m_dxvkQuery(nullptr) {}
    virtual ~IDirect3DQuery9();
    HRESULT Issue(DWORD dwIssueFlags);
    HRESULT GetData(void* pData, DWORD dwSize, DWORD dwGetDataFlags);
};

struct TOGL_EXPORT IDirect3DVertexBuffer9 : public IDirect3DResource9 {
    GLMContext*          m_ctx;
    CGLMBuffer*          m_vtxBuffer;
    _D3DVERTEXBUFFER_DESC m_vtxDesc;
    CGLMBuffer           m_fakeBuf;
    void*                m_dxvkVB;
    void*                m_lockedPtr;

    IDirect3DVertexBuffer9() : m_ctx(nullptr), m_vtxBuffer(&m_fakeBuf), m_dxvkVB(nullptr), m_lockedPtr(nullptr) {
        memset(&m_vtxDesc, 0, sizeof(m_vtxDesc));
        m_fakeBuf.m_dummy = 1;
        m_restype = TOGL_D3DRTYPE_VERTEXBUFFER;
    }
    virtual ~IDirect3DVertexBuffer9();
    HRESULT Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags);
    HRESULT Unlock();
    void UnlockActualSize(UINT nActualSize, const void* pActualData);
};
static_assert(offsetof(IDirect3DVertexBuffer9, m_vtxBuffer) == 0x1c, "IDirect3DVertexBuffer9::m_vtxBuffer");

struct TOGL_EXPORT IDirect3DIndexBuffer9 : public IDirect3DResource9 {
    GLMContext*         m_ctx;
    CGLMBuffer*         m_idxBuffer;
    _D3DINDEXBUFFER_DESC m_idxDesc;
    CGLMBuffer          m_fakeBuf;
    void*               m_dxvkIB;
    void*               m_lockedPtr;

    IDirect3DIndexBuffer9() : m_ctx(nullptr), m_idxBuffer(&m_fakeBuf), m_dxvkIB(nullptr), m_lockedPtr(nullptr) {
        memset(&m_idxDesc, 0, sizeof(m_idxDesc));
        m_fakeBuf.m_dummy = 1;
        m_restype = TOGL_D3DRTYPE_INDEXBUFFER;
    }
    virtual ~IDirect3DIndexBuffer9();
    HRESULT Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags);
    HRESULT Unlock();
    void UnlockActualSize(UINT nActualSize, const void* pActualData);
};
static_assert(offsetof(IDirect3DIndexBuffer9, m_idxBuffer) == 0x1c, "IDirect3DIndexBuffer9::m_idxBuffer");

struct TOGL_EXPORT IDirect3DPixelShader9 : public IDirect3DResource9 {
    CGLMProgram* m_pixProgram;
    CGLMProgram  m_fakeProg;
    void*        m_dxvkPS;

    IDirect3DPixelShader9() : m_pixProgram(&m_fakeProg), m_dxvkPS(nullptr) { m_fakeProg.m_owner = this; }
    virtual ~IDirect3DPixelShader9();
};
static_assert(offsetof(IDirect3DPixelShader9, m_pixProgram) == 0x18, "IDirect3DPixelShader9::m_pixProgram");

struct TOGL_EXPORT IDirect3DVertexShader9 : public IDirect3DResource9 {
    CGLMProgram* m_vtxProgram;
    CGLMProgram  m_fakeProg;
    void*        m_dxvkVS;

    IDirect3DVertexShader9() : m_vtxProgram(&m_fakeProg), m_dxvkVS(nullptr) { m_fakeProg.m_owner = this; }
    virtual ~IDirect3DVertexShader9();
};
static_assert(offsetof(IDirect3DVertexShader9, m_vtxProgram) == 0x18, "IDirect3DVertexShader9::m_vtxProgram");

struct D3DStreamDesc {
    IDirect3DVertexBuffer9* m_vtxBuffer;
    UINT m_offset;
    UINT m_stride;
};
static_assert(sizeof(D3DStreamDesc) == 12, "D3DStreamDesc size");

struct D3DIndexDesc {
    IDirect3DIndexBuffer9* m_idxBuffer;
};

struct TOGL_EXPORT IDirect3D9 : public IUnknown {
    void* m_dxvkD3D9;

    IDirect3D9() : m_dxvkD3D9(nullptr) {}
    virtual ~IDirect3D9() {
        if (m_dxvkD3D9) {
            dxvk_bridge::ReleaseObj(m_dxvkD3D9);
            m_dxvkD3D9 = nullptr;
        }
    }

    UINT    GetAdapterCount();
    HRESULT GetDeviceCaps(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DCAPS9* pCaps);
    HRESULT GetAdapterIdentifier(UINT Adapter, DWORD Flags, _D3DADAPTER_IDENTIFIER9* pIdentifier);
    HRESULT CheckDeviceFormat(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DFORMAT AdapterFormat, DWORD Usage, _D3DRESOURCETYPE RType, _D3DFORMAT CheckFormat);
    UINT    GetAdapterModeCount(UINT Adapter, _D3DFORMAT Format);
    HRESULT EnumAdapterModes(UINT Adapter, _D3DFORMAT Format, UINT Mode, _D3DDISPLAYMODE* pMode);
    HRESULT CheckDeviceType(UINT Adapter, _D3DDEVTYPE DevType, _D3DFORMAT AdapterFormat, _D3DFORMAT BackBufferFormat, BOOL bWindowed);
    HRESULT GetAdapterDisplayMode(UINT Adapter, _D3DDISPLAYMODE* pMode);
    HRESULT CheckDepthStencilMatch(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DFORMAT AdapterFormat, _D3DFORMAT RenderTargetFormat, _D3DFORMAT DepthStencilFormat);
    HRESULT CheckDeviceMultiSampleType(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DFORMAT SurfaceFormat, BOOL Windowed, _D3DMULTISAMPLE_TYPE MultiSampleType, DWORD* pQualityLevels);
    HRESULT CreateDevice(UINT Adapter, _D3DDEVTYPE DeviceType, VD3DHWND hFocusWindow, DWORD BehaviorFlags, _D3DPRESENT_PARAMETERS_* pPresentationParameters, IDirect3DDevice9** ppReturnedDeviceInterface);
};

// ============================================================================
// IDirect3DDevice9 (EXACT ToGL binary layout up to +0x300, DXVK state after!)
// ============================================================================

struct TOGL_EXPORT IDirect3DDevice9 : public IUnknown {
    DWORD                       m_nValidMarker;                 // +0x10
    IDirect3DDevice9Params      m_params;                       // +0x14 .. +0x5b
    IDirect3DSurface9*          m_pRenderTargets[4];            // +0x5c .. +0x6b
    IDirect3DSurface9*          m_pDepthStencil;                // +0x6c
    IDirect3DSurface9*          m_pDefaultColorSurface;         // +0x70
    IDirect3DSurface9*          m_pDefaultDepthStencilSurface;  // +0x74
    IDirect3DVertexDeclaration9* m_pVertDecl;                   // +0x78
    D3DStreamDesc               m_streams[4];                   // +0x7c .. +0xab
    CGLMBuffer*                 m_vtx_buffers[4];               // +0xac .. +0xbb
    CGLMBuffer*                 m_pDummy_vtx_buffer;            // +0xbc
    D3DIndexDesc                m_indices;                      // +0xc0
    IDirect3DVertexShader9*     m_vertexShader;                 // +0xc4
    IDirect3DPixelShader9*      m_pixelShader;                  // +0xc8
    IDirect3DBaseTexture9*      m_textures[32];                 // +0xcc .. +0x14b
    GLMContext*                 m_ctx;                          // +0x14c
    void*                       m_pFBOs;                        // +0x150
    bool                        m_bFBODirty;                    // +0x154
    uint8_t                     _pad155[0x300 - 0x155];         // +0x155 .. +0x2ff (covers ObjectStats + gl.*)

    // Private DXVK-Native shadow state (safe past +0x300!)
    void*                       m_dxvkDev;
    IDirect3D9*                 m_parentD3D9;
    CGLMBuffer                  m_dummyBuf;
    CGLMProgram                 m_nullFragProg;

    // Cached last-sent state to DXVK to avoid redundant API calls
    IDirect3DVertexDeclaration9* m_lastVertDecl;
    IDirect3DVertexShader9*      m_lastVS;
    IDirect3DPixelShader9*       m_lastPS;
    IDirect3DIndexBuffer9*       m_lastIB;
    D3DStreamDesc                m_lastStreams[4];
    IDirect3DBaseTexture9*       m_lastTextures[16];
    uint32_t                     m_lastSamplerBits[16];
    uint32_t                     m_lastBorderColor[16];
    bool                         m_bSamplerSynced[16];

    // GL callback shadow state (for cull/clipplane composition)
    bool                         m_cullEnabled;
    uint32_t                     m_frontFaceGL;
    uint32_t                     m_clipPlaneMask;

    // Cached NULL render target surface for shadow depth passes (when RT0 == NULL)
    void*                        m_dxvkNullRT;
    uint32_t                     m_nullRTW;
    uint32_t                     m_nullRTH;

    UINT                         m_bbWidth;
    UINT                         m_bbHeight;

    IDirect3DDevice9();
    virtual ~IDirect3DDevice9();

    void ResetShadowState();
    void RefreshDefaultSurfaces();
    void ReleaseDefaultSurfaces();
    void SyncRenderTargets();
    void SyncSamplerSlot(uint32_t s);
    void SyncDrawState();

    void OnReleaseTexture(IDirect3DBaseTexture9* t);
    void OnReleaseSurface(IDirect3DSurface9* s);
    void OnReleaseVS(IDirect3DVertexShader9* vs);
    void OnReleasePS(IDirect3DPixelShader9* ps);
    void OnReleaseVB(IDirect3DVertexBuffer9* vb);
    void OnReleaseIB(IDirect3DIndexBuffer9* ib);
    void OnReleaseDecl(IDirect3DVertexDeclaration9* d);

    // Exported methods imported by shaderapidx9.so
    HRESULT Reset(_D3DPRESENT_PARAMETERS_* pPresentationParameters);
    HRESULT SetViewport(const _D3DVIEWPORT9* pViewport);
    HRESULT BeginScene();
    HRESULT Clear(DWORD Count, const _D3DRECT* pRects, DWORD Flags, DWORD Color, float Z, DWORD Stencil);
    HRESULT EndScene();
    HRESULT Present(const _RECT* pSourceRect, const _RECT* pDestRect, VD3DHWND hDestWindowOverride, const RGNDATA* pDirtyRegion);

    HRESULT CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DTexture9** ppTexture, VD3DHANDLE* pSharedHandle, char* debugLabel);
    HRESULT CreateCubeTexture(UINT EdgeLength, UINT Levels, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DCubeTexture9** ppCubeTexture, VD3DHANDLE* pSharedHandle, char* debugLabel);
    HRESULT CreateVolumeTexture(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DVolumeTexture9** ppVolumeTexture, VD3DHANDLE* pSharedHandle, char* debugLabel);
    HRESULT GetTexture(DWORD Stage, IDirect3DBaseTexture9** ppTexture);

    HRESULT CreateRenderTarget(UINT Width, UINT Height, _D3DFORMAT Format, _D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Lockable, IDirect3DSurface9** ppSurface, VD3DHANDLE* pSharedHandle, char* debugLabel);
    HRESULT SetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9* pRenderTarget);
    HRESULT GetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9** ppRenderTarget);
    HRESULT CreateOffscreenPlainSurface(UINT Width, UINT Height, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DSurface9** ppSurface, VD3DHANDLE* pSharedHandle);
    HRESULT CreateDepthStencilSurface(UINT Width, UINT Height, _D3DFORMAT Format, _D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Discard, IDirect3DSurface9** ppSurface, VD3DHANDLE* pSharedHandle);
    HRESULT SetDepthStencilSurface(IDirect3DSurface9* pNewZStencil);
    HRESULT GetDepthStencilSurface(IDirect3DSurface9** ppZStencilSurface);

    HRESULT GetRenderTargetData(IDirect3DSurface9* pRenderTarget, IDirect3DSurface9* pDestSurface);
    HRESULT GetFrontBufferData(UINT iSwapChain, IDirect3DSurface9* pDestSurface);
    HRESULT StretchRect(IDirect3DSurface9* pSourceSurface, const _RECT* pSourceRect, IDirect3DSurface9* pDestSurface, const _RECT* pDestRect, _D3DTEXTUREFILTERTYPE Filter);

    HRESULT CreatePixelShader(const DWORD* pFunction, IDirect3DPixelShader9** ppShader, const char* pShaderName, char* debugLabel, const uint32_t* pCentroidMask);
    HRESULT SetPixelShaderConstantB(UINT StartRegister, const BOOL* pConstantData, UINT BoolCount);
    HRESULT SetPixelShaderConstantI(UINT StartRegister, const int* pConstantData, UINT Vector4iCount);
    HRESULT CreateVertexShader(const DWORD* pFunction, IDirect3DVertexShader9** ppShader, const char* pShaderName, char* debugLabel);
    HRESULT LinkShaderPair(IDirect3DVertexShader9* vs, IDirect3DPixelShader9* ps);
    HRESULT QueryShaderPair(int index, GLMShaderPairInfo* infoOut);

    HRESULT CreateVertexDeclaration(const _D3DVERTEXELEMENT9* pVertexElements, IDirect3DVertexDeclaration9** ppDecl);
    HRESULT SetFVF(DWORD FVF);
    HRESULT GetFVF(DWORD* pFVF);
    HRESULT CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, _D3DPOOL Pool, IDirect3DVertexBuffer9** ppVertexBuffer, VD3DHANDLE* pSharedHandle);
    HRESULT CreateIndexBuffer(UINT Length, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DIndexBuffer9** ppIndexBuffer, VD3DHANDLE* pSharedHandle);

    HRESULT SetRenderState(_D3DRENDERSTATETYPE State, DWORD Value);
    HRESULT DrawPrimitive(_D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount);
    HRESULT DrawIndexedPrimitive(_D3DPRIMITIVETYPE PrimitiveType, INT BaseVertexIndex, UINT MinVertexIndex, UINT NumVertices, UINT startIndex, UINT primCount);
    HRESULT DrawIndexedPrimitiveUP(_D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertices, UINT PrimitiveCount, const void* pIndexData, _D3DFORMAT IndexDataFormat, const void* pVertexStreamZeroData, UINT VertexStreamZeroStride);

    BOOL    ShowCursor(BOOL bShow);
    HRESULT ValidateDevice(DWORD* pNumPasses);
    HRESULT SetMaterial(const _D3DMATERIAL9* pMaterial);
    HRESULT LightEnable(DWORD Index, BOOL Enable);
    HRESULT SetScissorRect(const _RECT* pRect);
    HRESULT CreateQuery(_D3DQUERYTYPE Type, IDirect3DQuery9** ppQuery);
    HRESULT GetDeviceCaps(_D3DCAPS9* pCaps);
    HRESULT TestCooperativeLevel();
    HRESULT EvictManagedResources();
    HRESULT SetLight(DWORD Index, const _D3DLIGHT9* pLight);
    void    SetGammaRamp(UINT iSwapChain, DWORD Flags, const _D3DGAMMARAMP* pRamp);
    HRESULT SetClipPlane(DWORD Index, const float* pPlane);
    HRESULT SetTransform(_D3DTRANSFORMSTATETYPE State, const _D3DMATRIX* pMatrix);
    HRESULT SetTextureStageState(DWORD Stage, _D3DTEXTURESTAGESTATETYPE Type, DWORD Value);
    void    AcquireThreadOwnership();
    void    ReleaseThreadOwnership();
};

static_assert(offsetof(IDirect3DDevice9, m_nValidMarker) == 0x10, "m_nValidMarker");
static_assert(offsetof(IDirect3DDevice9, m_params) == 0x14, "m_params");
static_assert(offsetof(IDirect3DDevice9, m_pRenderTargets) == 0x5c, "m_pRenderTargets");
static_assert(offsetof(IDirect3DDevice9, m_pDepthStencil) == 0x6c, "m_pDepthStencil");
static_assert(offsetof(IDirect3DDevice9, m_pVertDecl) == 0x78, "m_pVertDecl");
static_assert(offsetof(IDirect3DDevice9, m_streams) == 0x7c, "m_streams");
static_assert(offsetof(IDirect3DDevice9, m_vtx_buffers) == 0xac, "m_vtx_buffers");
static_assert(offsetof(IDirect3DDevice9, m_pDummy_vtx_buffer) == 0xbc, "m_pDummy_vtx_buffer");
static_assert(offsetof(IDirect3DDevice9, m_indices) == 0xc0, "m_indices");
static_assert(offsetof(IDirect3DDevice9, m_vertexShader) == 0xc4, "m_vertexShader");
static_assert(offsetof(IDirect3DDevice9, m_pixelShader) == 0xc8, "m_pixelShader");
static_assert(offsetof(IDirect3DDevice9, m_textures) == 0xcc, "m_textures");
static_assert(offsetof(IDirect3DDevice9, m_ctx) == 0x14c, "m_ctx");
static_assert(offsetof(IDirect3DDevice9, m_bFBODirty) == 0x154, "m_bFBODirty");
static_assert(offsetof(IDirect3DDevice9, _pad155) == 0x155, "_pad155");

// Exact ToGL m_gl shadow state fields inside IDirect3DDevice9 (+0x1a8 .. +0x2a8)
// read directly by shaderapidx9.so's inlined CShaderAPIDx8::SetRenderState().
static inline void WriteDevShadowU32(IDirect3DDevice9* dev, size_t off, uint32_t val) {
    memcpy(reinterpret_cast<uint8_t*>(dev) + off, &val, sizeof(val));
}
static inline void WriteDevShadowF32(IDirect3DDevice9* dev, size_t off, float val) {
    memcpy(reinterpret_cast<uint8_t*>(dev) + off, &val, sizeof(val));
}
static inline void WriteDevShadowU8(IDirect3DDevice9* dev, size_t off, uint8_t val) {
    *(reinterpret_cast<uint8_t*>(dev) + off) = val;
}

static IDirect3DDevice9* g_activeDevice = nullptr;
static void* g_launcherMgr = nullptr;

// ============================================================================
// COpenGLEntryPoints (0x394 bytes): catches inlined GL state calls from
// shaderapidx9.so and routes them straight to DXVK!
// ============================================================================

struct COpenGLEntryPoints {
    uint8_t raw[0x394];
};

static COpenGLEntryPoints* g_glEntryPoints = nullptr;

static void StubNoop() {}
static uint32_t StubGetError() { return 0; }
static const char* StubGetString(uint32_t name) {
    switch (name) {
        case 0x1F00: return "DXVK-Native";       // GL_VENDOR
        case 0x1F01: return "Vulkan (DXVK 3.1)"; // GL_RENDERER
        case 0x1F02: return "4.5.0 DXVK-Native"; // GL_VERSION
        case 0x1F03: return "GL_EXT_framebuffer_object GL_EXT_framebuffer_blit GL_EXT_framebuffer_multisample GL_ARB_sync GL_EXT_draw_buffers2 GL_ARB_map_buffer_range GL_ARB_vertex_buffer_object GL_ARB_occlusion_query GL_ARB_vertex_array_bgra GL_EXT_vertex_array_bgra GL_ARB_framebuffer_object GL_EXT_direct_state_access GL_EXT_framebuffer_multisample_blit_scaled GL_EXT_texture_sRGB_decode GL_NVX_gpu_memory_info GL_EXT_texture_compression_s3tc GL_EXT_texture_compression_dxt1 GL_ANGLE_texture_compression_dxt3 GL_ANGLE_texture_compression_dxt5 GL_ARB_sampler_objects";
        default:     return "";
    }
}
static void StubGetIntegerv(uint32_t pname, int32_t* params) {
    if (!params) return;
    switch (pname) {
        case 0x0D33: *params = 16384; break;           // GL_MAX_TEXTURE_SIZE
        case 0x8D57: *params = 8; break;               // GL_MAX_SAMPLES_EXT
        case 0x9047: *params = 4 * 1024 * 1024; break; // GL_GPU_MEMORY_INFO_DEDICATED_VIDMEM_NVX (KB)
        case 0x9048: *params = 4 * 1024 * 1024; break; // GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX
        case 0x9049: *params = 3 * 1024 * 1024; break; // GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX
        default:     *params = 0; break;
    }
}
static void StubGenObjects(int32_t n, uint32_t* ids) {
    static uint32_t s_id = 1;
    if (!ids) return;
    for (int32_t i = 0; i < n; ++i) ids[i] = s_id++;
}
static uint32_t StubCheckFBO(uint32_t) { return 0x8CD5; } // GL_FRAMEBUFFER_COMPLETE

static void ApplyCullState(IDirect3DDevice9* dev) {
    if (!dev || !dev->m_dxvkDev) return;
    uint32_t mode = 1; // D3DCULL_NONE
    if (dev->m_cullEnabled) {
        mode = (dev->m_frontFaceGL == 0x0900) ? 2u : 3u; // GL_CW -> D3DCULL_CW, GL_CCW -> D3DCULL_CCW
    }
    dxvk_bridge::Dev_SetRenderState(dev->m_dxvkDev, 22 /*D3DRS_CULLMODE*/, mode);
}

static void Hook_glEnableDisable(uint32_t cap, bool enable) {
    IDirect3DDevice9* dev = g_activeDevice;
    if (!dev || !dev->m_dxvkDev) return;
    void* d = dev->m_dxvkDev;
    switch (cap) {
        case 0x0B71: dxvk_bridge::Dev_SetRenderState(d, 7  /*D3DRS_ZENABLE*/, enable ? 1u : 0u); break;
        case 0x0BC0: dxvk_bridge::Dev_SetRenderState(d, 15 /*D3DRS_ALPHATESTENABLE*/, enable ? 1u : 0u); break;
        case 0x0BE2: dxvk_bridge::Dev_SetRenderState(d, 27 /*D3DRS_ALPHABLENDENABLE*/, enable ? 1u : 0u); break;
        case 0x0B44: dev->m_cullEnabled = enable; ApplyCullState(dev); break;
        case 0x0C11: dxvk_bridge::Dev_SetRenderState(d, 174/*D3DRS_SCISSORTESTENABLE*/, enable ? 1u : 0u); break;
        case 0x0B90: dxvk_bridge::Dev_SetRenderState(d, 52 /*D3DRS_STENCILENABLE*/, enable ? 1u : 0u); break;
        case 0x8DB9: dxvk_bridge::Dev_SetRenderState(d, 194/*D3DRS_SRGBWRITEENABLE*/, enable ? 1u : 0u); break;
        case 0x809E: dxvk_bridge::Dev_SetRenderState(d, 181/*D3DRS_ADAPTIVETESS_Y*/, enable ? 0x434f5441u : 0u); break;
        case 0x8037: // GL_POLYGON_OFFSET_FILL
            if (!enable) {
                dxvk_bridge::Dev_SetRenderState(d, 175/*D3DRS_SLOPESCALEDEPTHBIAS*/, 0u);
                dxvk_bridge::Dev_SetRenderState(d, 195/*D3DRS_DEPTHBIAS*/, 0u);
            }
            break;
        default:
            if (cap >= 0x3000 && cap <= 0x3005) {
                uint32_t bit = 1u << (cap - 0x3000);
                if (enable) dev->m_clipPlaneMask |= bit;
                else        dev->m_clipPlaneMask &= ~bit;
                dxvk_bridge::Dev_SetRenderState(d, 152/*D3DRS_CLIPPLANEENABLE*/, dev->m_clipPlaneMask);
            }
            break;
    }
}

static void Hook_glEnable(uint32_t cap)  { Hook_glEnableDisable(cap, true); }
static void Hook_glDisable(uint32_t cap) { Hook_glEnableDisable(cap, false); }

static void Hook_glDepthFunc(uint32_t func) {
    if (g_activeDevice && g_activeDevice->m_dxvkDev)
        dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 23 /*D3DRS_ZFUNC*/, GLCompareToD3D9(func));
}

static void Hook_glDepthMask(uint8_t flag) {
    if (g_activeDevice && g_activeDevice->m_dxvkDev)
        dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 14 /*D3DRS_ZWRITEENABLE*/, flag ? 1u : 0u);
}

static void Hook_glAlphaFunc(uint32_t func, float ref) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 25 /*D3DRS_ALPHAFUNC*/, GLCompareToD3D9(func));
    uint32_t iref = (uint32_t)(ref * 255.0f + 0.5f);
    if (iref > 255) iref = 255;
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 24 /*D3DRS_ALPHAREF*/, iref);
}

static void Hook_glColorMask(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    uint32_t mask = (r ? 1u : 0u) | (g ? 2u : 0u) | (b ? 4u : 0u) | (a ? 8u : 0u);
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 168 /*D3DRS_COLORWRITEENABLE*/, mask);
}

static void Hook_glFrontFace(uint32_t mode) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    g_activeDevice->m_frontFaceGL = mode;
    ApplyCullState(g_activeDevice);
}

static void Hook_glBlendEquation(uint32_t mode) {
    if (g_activeDevice && g_activeDevice->m_dxvkDev)
        dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 171 /*D3DRS_BLENDOP*/, GLBlendOpToD3D9(mode));
}

static void Hook_glBlendFunc(uint32_t sfactor, uint32_t dfactor) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 19 /*D3DRS_SRCBLEND*/, GLBlendFactorToD3D9(sfactor));
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 20 /*D3DRS_DESTBLEND*/, GLBlendFactorToD3D9(dfactor));
}

static void Hook_glPolygonMode(uint32_t /*face*/, uint32_t mode) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    uint32_t fill = 3; // SOLID
    if (mode == 0x1B00) fill = 1;      // GL_POINT
    else if (mode == 0x1B01) fill = 2; // GL_LINE
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 8 /*D3DRS_FILLMODE*/, fill);
}

static void Hook_glPolygonOffset(float factor, float units) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    uint32_t uf = 0, uu = 0;
    memcpy(&uf, &factor, 4);
    memcpy(&uu, &units, 4);
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 175 /*D3DRS_SLOPESCALEDEPTHBIAS*/, uf);
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 195 /*D3DRS_DEPTHBIAS*/, uu);
}

static void Hook_glStencilFunc(uint32_t func, int32_t ref, uint32_t mask) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 56 /*D3DRS_STENCILFUNC*/, GLCompareToD3D9(func));
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 57 /*D3DRS_STENCILREF*/, (uint32_t)ref);
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 58 /*D3DRS_STENCILMASK*/, mask);
}

static void Hook_glStencilFuncSeparate(uint32_t face, uint32_t func, int32_t ref, uint32_t mask) {
    if (face == 0x0405 /*GL_BACK*/) {
        if (g_activeDevice && g_activeDevice->m_dxvkDev)
            dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 189 /*D3DRS_CCW_STENCILFUNC*/, GLCompareToD3D9(func));
        return;
    }
    Hook_glStencilFunc(func, ref, mask);
}

static void Hook_glStencilOp(uint32_t sfail, uint32_t dpfail, uint32_t dppass) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 53 /*D3DRS_STENCILFAIL*/, GLStencilOpToD3D9(sfail));
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 54 /*D3DRS_STENCILZFAIL*/, GLStencilOpToD3D9(dpfail));
    dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 55 /*D3DRS_STENCILPASS*/, GLStencilOpToD3D9(dppass));
}

static void Hook_glStencilOpSeparate(uint32_t face, uint32_t sfail, uint32_t dpfail, uint32_t dppass) {
    if (face == 0x0405 /*GL_BACK*/) {
        if (!g_activeDevice || !g_activeDevice->m_dxvkDev) return;
        dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 186 /*D3DRS_CCW_STENCILFAIL*/, GLStencilOpToD3D9(sfail));
        dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 187 /*D3DRS_CCW_STENCILZFAIL*/, GLStencilOpToD3D9(dpfail));
        dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 188 /*D3DRS_CCW_STENCILPASS*/, GLStencilOpToD3D9(dppass));
        return;
    }
    Hook_glStencilOp(sfail, dpfail, dppass);
}

static void Hook_glStencilMask(uint32_t mask) {
    if (g_activeDevice && g_activeDevice->m_dxvkDev)
        dxvk_bridge::Dev_SetRenderState(g_activeDevice->m_dxvkDev, 59 /*D3DRS_STENCILWRITEMASK*/, mask);
}

static void Hook_glClipPlane(uint32_t plane, const double* eq) {
    if (!g_activeDevice || !g_activeDevice->m_dxvkDev || !eq) return;
    if (plane >= 0x3000 && plane <= 0x3005) {
        float f[4] = { (float)eq[0], (float)eq[1], (float)eq[2], (float)eq[3] };
        dxvk_bridge::Dev_SetClipPlane(g_activeDevice->m_dxvkDev, plane - 0x3000, f);
    }
}

static void Hook_glBindMultiTextureEXT(uint32_t /*texunit*/, uint32_t /*target*/, uint32_t /*texture*/) {
    // m_textures[stage] is already written by shaderapidx9.so; SyncDrawState pushes changes to DXVK.
}

static void SetGLSlot(COpenGLEntryPoints* ep, size_t off, void* fn) {
    memcpy(ep->raw + off, &fn, sizeof(void*));
}

static COpenGLEntryPoints* EnsureGLEntryPoints() {
    if (g_glEntryPoints) return g_glEntryPoints;
    g_glEntryPoints = new COpenGLEntryPoints();
    memset(g_glEntryPoints, 0, sizeof(*g_glEntryPoints));

    // Fill every 4-byte slot from 0x034 to 0x38c with StubNoop first so no stray call can ever crash!
    for (size_t off = 0x034; off < 0x390; off += 4) {
        SetGLSlot(g_glEntryPoints, off, (void*)&StubNoop);
    }

    // Valid flags
    g_glEntryPoints->raw[0x01c] = 1; // m_bHasValidEntryPoints
    g_glEntryPoints->raw[0x308] = 1; // m_bHave_GL_EXT_direct_state_access -> routes SetTexture to glBindMultiTextureEXT

    // Specific hooks (offsets verified from 2014 libtogl.so!)
    SetGLSlot(g_glEntryPoints, 0x034, (void*)&StubGetError);
    SetGLSlot(g_glEntryPoints, 0x03c, (void*)&Hook_glAlphaFunc);
    SetGLSlot(g_glEntryPoints, 0x05c, (void*)&Hook_glBlendEquation);
    SetGLSlot(g_glEntryPoints, 0x060, (void*)&Hook_glBlendFunc);
    SetGLSlot(g_glEntryPoints, 0x078, (void*)&Hook_glClipPlane);
    SetGLSlot(g_glEntryPoints, 0x07c, (void*)&Hook_glColorMask);
    SetGLSlot(g_glEntryPoints, 0x0ac, (void*)&Hook_glDepthFunc);
    SetGLSlot(g_glEntryPoints, 0x0b0, (void*)&Hook_glDepthMask);
    SetGLSlot(g_glEntryPoints, 0x0bc, (void*)&Hook_glDisable);
    SetGLSlot(g_glEntryPoints, 0x0d4, (void*)&Hook_glEnable);
    SetGLSlot(g_glEntryPoints, 0x0e8, (void*)&Hook_glFrontFace);
    SetGLSlot(g_glEntryPoints, 0x0ec, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x0f0, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x0f4, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x0f8, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x110, (void*)&StubGetIntegerv);
    SetGLSlot(g_glEntryPoints, 0x11c, (void*)&StubGetString);
    SetGLSlot(g_glEntryPoints, 0x140, (void*)&Hook_glPolygonMode);
    SetGLSlot(g_glEntryPoints, 0x144, (void*)&Hook_glPolygonOffset);
    SetGLSlot(g_glEntryPoints, 0x160, (void*)&Hook_glStencilFunc);
    SetGLSlot(g_glEntryPoints, 0x164, (void*)&Hook_glStencilMask);
    SetGLSlot(g_glEntryPoints, 0x168, (void*)&Hook_glStencilOp);
    SetGLSlot(g_glEntryPoints, 0x1c4, (void*)&Hook_glStencilOpSeparate);
    SetGLSlot(g_glEntryPoints, 0x1c8, (void*)&Hook_glStencilFuncSeparate);
    SetGLSlot(g_glEntryPoints, 0x1e0, (void*)&StubCheckFBO);
    SetGLSlot(g_glEntryPoints, 0x1f4, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x1f8, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x2cc, (void*)&StubCheckFBO);
    SetGLSlot(g_glEntryPoints, 0x2e0, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x2e4, (void*)&StubGenObjects);
    SetGLSlot(g_glEntryPoints, 0x30c, (void*)&Hook_glBindMultiTextureEXT);
    return g_glEntryPoints;
}

extern "C" {

TOGL_EXPORT COpenGLEntryPoints* GetOpenGLEntryPoints(void* /*lookupFn*/) {
    return EnsureGLEntryPoints();
}

TOGL_EXPORT void ClearOpenGLEntryPoints() {
    // Keep pointer valid across shutdown in case late calls touch gGL
}

typedef void* (*CreateInterfaceFn)(const char* pName, int* pReturnCode);

TOGL_EXPORT COpenGLEntryPoints* ToGLConnectLibraries(CreateInterfaceFn factory) {
    if (factory) {
        g_launcherMgr = factory("SDLMgrInterface001", nullptr);
    }
    return EnsureGLEntryPoints();
}

TOGL_EXPORT void ToGLDisconnectLibraries() {
    g_launcherMgr = nullptr;
}

TOGL_EXPORT void toglGetClientRect(VD3DHWND hWnd, _RECT* destRect) {
    if (!destRect) return;
    destRect->left = 0;
    destRect->top = 0;
    if (g_activeDevice && g_activeDevice->m_bbWidth && g_activeDevice->m_bbHeight) {
        destRect->right = (int)g_activeDevice->m_bbWidth;
        destRect->bottom = (int)g_activeDevice->m_bbHeight;
        return;
    }
    void* win = hWnd ? hWnd : g_sdlWindow;
    int w = 1280, h = 720;
    if (win) {
        typedef void (*Fn)(void*, int*, int*);
        static Fn realGetSize = nullptr;
        if (!realGetSize) realGetSize = (Fn)ResolveRealSDL("SDL_GetWindowSize");
        if (realGetSize) realGetSize(win, &w, &h);
    }
    destRect->right = w;
    destRect->bottom = h;
}

TOGL_EXPORT IDirect3D9* Direct3DCreate9(UINT SDKVersion) {
    void* dxvk = dxvk_bridge::CreateD3D9(SDKVersion);
    if (!dxvk) return nullptr;
    IDirect3D9* d = new IDirect3D9();
    d->m_dxvkD3D9 = dxvk;
    return d;
}

TOGL_EXPORT void D3DPERF_SetOptions(DWORD) {}

} // extern "C"

// ============================================================================
// IDirect3D9 implementation
// ============================================================================

UINT IDirect3D9::GetAdapterCount() {
    return m_dxvkD3D9 ? dxvk_bridge::D3D9_GetAdapterCount(m_dxvkD3D9) : 0;
}

HRESULT IDirect3D9::GetDeviceCaps(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DCAPS9* pCaps) {
    if (!m_dxvkD3D9 || !pCaps) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::CapsInfo ci;
    HRESULT hr = dxvk_bridge::D3D9_GetDeviceCaps(m_dxvkD3D9, Adapter, (uint32_t)DeviceType, &ci);
    if (hr >= 0) CopyCaps(ci, pCaps);
    return hr;
}

HRESULT IDirect3D9::GetAdapterIdentifier(UINT Adapter, DWORD Flags, _D3DADAPTER_IDENTIFIER9* pIdentifier) {
    if (!m_dxvkD3D9 || !pIdentifier) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::AdapterInfo ai;
    HRESULT hr = dxvk_bridge::D3D9_GetAdapterIdentifier(m_dxvkD3D9, Adapter, Flags, &ai);
    if (hr >= 0) {
        memset(pIdentifier, 0, sizeof(*pIdentifier));
        memcpy(pIdentifier->Driver, ai.driver, sizeof(pIdentifier->Driver));
        memcpy(pIdentifier->Description, ai.description, sizeof(pIdentifier->Description));
        memcpy(pIdentifier->DeviceName, ai.deviceName, sizeof(pIdentifier->DeviceName));
        pIdentifier->DriverVersion = ai.driverVersion;
        pIdentifier->VendorId = ai.vendorId;
        pIdentifier->DeviceId = ai.deviceId;
        pIdentifier->SubSysId = ai.subSysId;
        pIdentifier->Revision = ai.revision;
        pIdentifier->VideoMemory = ai.videoMemory;
    }
    return hr;
}

HRESULT IDirect3D9::CheckDeviceFormat(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DFORMAT AdapterFormat, DWORD Usage, _D3DRESOURCETYPE RType, _D3DFORMAT CheckFormat) {
    if (!m_dxvkD3D9) return TOGL_D3DERR_INVALIDCALL;
    uint32_t cleanUsage = Usage & ~TOGL_D3DUSAGE_TEXTURE_SRGB;
    uint32_t aFmt = ToGLFormatToD3D9(AdapterFormat);
    uint32_t cFmt = ToGLFormatToD3D9(CheckFormat);
    if (cFmt == 0) return TOGL_D3DERR_NOTAVAILABLE;
    return dxvk_bridge::D3D9_CheckDeviceFormat(m_dxvkD3D9, Adapter, (uint32_t)DeviceType, aFmt, cleanUsage, (uint32_t)RType, cFmt);
}

UINT IDirect3D9::GetAdapterModeCount(UINT Adapter, _D3DFORMAT Format) {
    if (!m_dxvkD3D9) return 0;
    return dxvk_bridge::D3D9_GetAdapterModeCount(m_dxvkD3D9, Adapter, ToGLFormatToD3D9(Format));
}

HRESULT IDirect3D9::EnumAdapterModes(UINT Adapter, _D3DFORMAT Format, UINT Mode, _D3DDISPLAYMODE* pMode) {
    if (!m_dxvkD3D9 || !pMode) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::DisplayMode dm;
    HRESULT hr = dxvk_bridge::D3D9_EnumAdapterModes(m_dxvkD3D9, Adapter, ToGLFormatToD3D9(Format), Mode, &dm);
    if (hr >= 0) {
        pMode->Width = dm.width;
        pMode->Height = dm.height;
        pMode->RefreshRate = dm.refreshRate;
        pMode->Format = D3D9FormatToToGL(dm.d3d9Format);
    }
    return hr;
}

HRESULT IDirect3D9::CheckDeviceType(UINT Adapter, _D3DDEVTYPE DevType, _D3DFORMAT AdapterFormat, _D3DFORMAT BackBufferFormat, BOOL bWindowed) {
    if (!m_dxvkD3D9) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::D3D9_CheckDeviceType(m_dxvkD3D9, Adapter, (uint32_t)DevType, ToGLFormatToD3D9(AdapterFormat), ToGLFormatToD3D9(BackBufferFormat), bWindowed);
}

HRESULT IDirect3D9::GetAdapterDisplayMode(UINT Adapter, _D3DDISPLAYMODE* pMode) {
    if (!m_dxvkD3D9 || !pMode) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::DisplayMode dm;
    HRESULT hr = dxvk_bridge::D3D9_GetAdapterDisplayMode(m_dxvkD3D9, Adapter, &dm);
    if (hr >= 0) {
        pMode->Width = dm.width;
        pMode->Height = dm.height;
        pMode->RefreshRate = dm.refreshRate;
        pMode->Format = D3D9FormatToToGL(dm.d3d9Format);
    }
    return hr;
}

HRESULT IDirect3D9::CheckDepthStencilMatch(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DFORMAT AdapterFormat, _D3DFORMAT RenderTargetFormat, _D3DFORMAT DepthStencilFormat) {
    if (!m_dxvkD3D9) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::D3D9_CheckDepthStencilMatch(m_dxvkD3D9, Adapter, (uint32_t)DeviceType,
        ToGLFormatToD3D9(AdapterFormat), ToGLFormatToD3D9(RenderTargetFormat), ToGLFormatToD3D9(DepthStencilFormat));
}

HRESULT IDirect3D9::CheckDeviceMultiSampleType(UINT Adapter, _D3DDEVTYPE DeviceType, _D3DFORMAT SurfaceFormat, BOOL Windowed, _D3DMULTISAMPLE_TYPE MultiSampleType, DWORD* pQualityLevels) {
    if (!m_dxvkD3D9) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::D3D9_CheckDeviceMultiSampleType(m_dxvkD3D9, Adapter, (uint32_t)DeviceType,
        ToGLFormatToD3D9(SurfaceFormat), Windowed, (uint32_t)MultiSampleType, pQualityLevels);
}

static void FillBridgePP(const _D3DPRESENT_PARAMETERS_* src, VD3DHWND focusWnd, dxvk_bridge::PresentParams& dst) {
    memset(&dst, 0, sizeof(dst));
    dst.backBufferWidth = src->BackBufferWidth;
    dst.backBufferHeight = src->BackBufferHeight;
    dst.backBufferFormat = ToGLFormatToD3D9(src->BackBufferFormat);
    if (dst.backBufferFormat == 0) dst.backBufferFormat = 21; // A8R8G8B8
    dst.backBufferCount = src->BackBufferCount ? src->BackBufferCount : 1;
    dst.multiSampleType = (uint32_t)src->MultiSampleType;
    dst.multiSampleQuality = src->MultiSampleQuality;
    dst.swapEffect = (uint32_t)src->SwapEffect ? (uint32_t)src->SwapEffect : 1;
    // Prefer SDL_Window* captured by SDL_CreateWindow if hDeviceWindow/focusWnd is null
    void* win = src->hDeviceWindow ? src->hDeviceWindow : (focusWnd ? focusWnd : g_sdlWindow);
    if (g_sdlWindow && win != g_sdlWindow) {
        // Source's launcher.so may pass PseudoGLContextPtr or SDL_Window*; ensure real SDL_Window*!
        win = g_sdlWindow;
    }
    dst.hDeviceWindow = win;
    dst.windowed = src->Windowed ? 1 : 0;
    dst.enableAutoDepthStencil = src->EnableAutoDepthStencil ? 1 : 0;
    dst.autoDepthStencilFormat = ToGLFormatToD3D9(src->AutoDepthStencilFormat);
    if (dst.enableAutoDepthStencil && dst.autoDepthStencilFormat == 0) dst.autoDepthStencilFormat = 75; // D24S8
    dst.flags = src->Flags;
    dst.fullScreenRefreshRate = src->FullScreen_RefreshRateInHz;
    dst.presentationInterval = src->PresentationInterval ? src->PresentationInterval : 0x80000000u;
}

HRESULT IDirect3D9::CreateDevice(UINT Adapter, _D3DDEVTYPE DeviceType, VD3DHWND hFocusWindow, DWORD BehaviorFlags, _D3DPRESENT_PARAMETERS_* pPresentationParameters, IDirect3DDevice9** ppReturnedDeviceInterface) {
    if (!m_dxvkD3D9 || !pPresentationParameters || !ppReturnedDeviceInterface) return TOGL_D3DERR_INVALIDCALL;
    *ppReturnedDeviceInterface = nullptr;

    dxvk_bridge::PresentParams pp;
    FillBridgePP(pPresentationParameters, hFocusWindow, pp);

    fprintf(stderr, "[togl_dxvk] CreateDevice: %ux%u fmt=%u(->%u) ds=%d(%u->%u) msaa=%u windowed=%d wnd=%p (sdl=%p)\n",
            pp.backBufferWidth, pp.backBufferHeight,
            (uint32_t)pPresentationParameters->BackBufferFormat, pp.backBufferFormat,
            pp.enableAutoDepthStencil, (uint32_t)pPresentationParameters->AutoDepthStencilFormat, pp.autoDepthStencilFormat,
            pp.multiSampleType, pp.windowed, pp.hDeviceWindow, g_sdlWindow);

    void* dxvkDev = nullptr;
    HRESULT hr = dxvk_bridge::D3D9_CreateDevice(m_dxvkD3D9, Adapter, (uint32_t)DeviceType, pp.hDeviceWindow, BehaviorFlags, &pp, &dxvkDev);
    if (hr < 0 || !dxvkDev) {
        fprintf(stderr, "[togl_dxvk] ERROR: DXVK CreateDevice failed hr=0x%08x\n", (uint32_t)hr);
        return hr;
    }

    IDirect3DDevice9* dev = new IDirect3DDevice9();
    dev->m_dxvkDev = dxvkDev;
    dev->m_parentD3D9 = this;
    this->AddRef(1);
    dev->m_params.m_adapter = Adapter;
    dev->m_params.m_deviceType = DeviceType;
    dev->m_params.m_focusWindow = pp.hDeviceWindow;
    dev->m_params.m_behaviorFlags = BehaviorFlags;
    dev->m_params.m_presentationParameters = *pPresentationParameters;
    dev->m_bbWidth = pp.backBufferWidth;
    dev->m_bbHeight = pp.backBufferHeight;

    dev->RefreshDefaultSurfaces();
    dev->ResetShadowState();
    g_activeDevice = dev;

    *ppReturnedDeviceInterface = dev;
    fprintf(stderr, "[togl_dxvk] Vulkan DXVK device ready! (%ux%u)\n", dev->m_bbWidth, dev->m_bbHeight);
    return TOGL_S_OK;
}

// ============================================================================
// IDirect3DDevice9 implementation
// ============================================================================

IDirect3DDevice9::IDirect3DDevice9() {
    m_nValidMarker = 0x12ebc845u;
    memset(&m_params, 0, sizeof(m_params));
    memset(m_pRenderTargets, 0, sizeof(m_pRenderTargets));
    m_pDepthStencil = nullptr;
    m_pDefaultColorSurface = nullptr;
    m_pDefaultDepthStencilSurface = nullptr;
    m_pVertDecl = nullptr;
    memset(m_streams, 0, sizeof(m_streams));
    m_dummyBuf.m_dummy = 0;
    m_pDummy_vtx_buffer = &m_dummyBuf;
    for (int i = 0; i < 4; ++i) m_vtx_buffers[i] = m_pDummy_vtx_buffer;
    m_indices.m_idxBuffer = nullptr;
    m_vertexShader = nullptr;
    m_pixelShader = nullptr;
    memset(m_textures, 0, sizeof(m_textures));
    m_ctx = new GLMContext();
    memset(m_ctx, 0, sizeof(*m_ctx));
    m_pFBOs = nullptr;
    m_bFBODirty = false;
    memset(_pad155, 0, sizeof(_pad155));

    m_dxvkDev = nullptr;
    m_parentD3D9 = nullptr;
    m_nullFragProg.m_owner = nullptr;
    m_dxvkNullRT = nullptr;
    m_nullRTW = 0;
    m_nullRTH = 0;
    m_bbWidth = 0;
    m_bbHeight = 0;
    ResetShadowState();
}

IDirect3DDevice9::~IDirect3DDevice9() {
    if (g_activeDevice == this) g_activeDevice = nullptr;
    if (m_dxvkDev) {
        dxvk_bridge::Dev_BeforeDestroy(m_dxvkDev);
    }
    ReleaseDefaultSurfaces();
    if (m_dxvkNullRT) {
        dxvk_bridge::ReleaseObj(m_dxvkNullRT);
        m_dxvkNullRT = nullptr;
    }
    if (m_dxvkDev) {
        dxvk_bridge::ReleaseObj(m_dxvkDev);
        m_dxvkDev = nullptr;
    }
    if (m_parentD3D9) {
        m_parentD3D9->Release(1);
        m_parentD3D9 = nullptr;
    }
    delete m_ctx;
    m_ctx = nullptr;
}

void IDirect3DDevice9::ResetShadowState() {
    memset(m_ctx, 0, sizeof(*m_ctx));
    m_ctx->m_bUseSamplerObjects = 0;
    m_ctx->m_hasSRGBWrite = 1;
    m_ctx->m_bUseBoneUniformBuffers = 0;
    m_ctx->m_activeTexture = -1;
    memset(m_ctx->m_nDirtySamplerFlags, 1, 16);
    m_ctx->m_nNumDirtySamplers = 0;
    m_ctx->m_vsFirstDirty = 256;
    m_ctx->m_vsHighWater = 0;
    m_ctx->m_psFirstDirty = 256;
    m_ctx->m_psHighWater = 0;
    m_ctx->m_vsDirtyB = 0;
    m_ctx->m_vsDirtyI = 0;
    m_ctx->m_pNullFragmentProgram = &m_nullFragProg;

    for (int i = 0; i < 16; ++i) {
        // Default sampler: WRAP/WRAP/WRAP (0/0/0), POINT/POINT/NONE (1/1/0), maxAniso=1, isValid=1
        uint32_t defBits = (1u << 6) | (1u << 8) | (1u << 16) | (1u << 23);
        m_ctx->m_samplers[i].m_pBoundTex = nullptr;
        m_ctx->m_samplers[i].m_bits = defBits;
        m_ctx->m_samplers[i].m_borderColor = 0;
        m_lastSamplerBits[i] = 0;
        m_lastBorderColor[i] = 0;
        m_bSamplerSynced[i] = false;
        m_lastTextures[i] = (IDirect3DBaseTexture9*)(uintptr_t)1; // force initial sync
    }

    m_lastVertDecl = nullptr;
    m_lastVS = nullptr;
    m_lastPS = nullptr;
    m_lastIB = nullptr;
    memset(m_lastStreams, 0, sizeof(m_lastStreams));
    m_cullEnabled = true;
    m_frontFaceGL = 0x0901; // GL_CCW
    m_clipPlaneMask = 0;

    // Initialize ToGL m_gl shadow fields (+0x1a8 .. +0x2a8) to exact D3D9/GL
    // defaults. shaderapidx9.so reads companion halves directly from these
    // offsets when only one D3DRS state changes (e.g. reading +0x278 stencil
    // test mask when updating STENCILREF; leaving it 0 disabled all stencil
    // tests, breaking VGUI popup clipping!).
    memset(_pad155, 0, sizeof(_pad155));
    WriteDevShadowU32(this, 0x1a8, 0u);          // alphaTestEnable
    WriteDevShadowU32(this, 0x1ac, 0x0207u);     // alphaFunc = GL_ALWAYS
    WriteDevShadowF32(this, 0x1b0, 0.0f);        // alphaRef
    WriteDevShadowU32(this, 0x1b4, 0u);          // alphaToCoverage
    WriteDevShadowU32(this, 0x1b8, 1u);          // depthTestEnable
    WriteDevShadowU8 (this, 0x1bc, 1u);          // depthMask
    WriteDevShadowU32(this, 0x1c0, 0x0203u);     // depthFunc = GL_LEQUAL
    WriteDevShadowU32(this, 0x1c4, 0u);          // clipPlane0Enable
    WriteDevShadowU32(this, 0x1c8, 0u);          // clipPlane1Enable
    WriteDevShadowU32(this, 0x1ec, 0xFFFFFFFFu); // colorMask RGBA = all true
    WriteDevShadowU32(this, 0x1f4, 1u);          // cullEnable
    WriteDevShadowU32(this, 0x1f8, 0x0901u);     // frontFace = GL_CCW
    WriteDevShadowU32(this, 0x1fc, 0x1B02u);     // polyModeFront = GL_FILL
    WriteDevShadowU32(this, 0x200, 0x1B02u);     // polyModeBack  = GL_FILL
    WriteDevShadowF32(this, 0x204, 0.0f);        // slopeScaleDepthBias
    WriteDevShadowF32(this, 0x208, 0.0f);        // depthBias
    WriteDevShadowU32(this, 0x20c, 0u);          // scissorEnable
    WriteDevShadowU32(this, 0x244, 0u);          // blendEnable
    WriteDevShadowU32(this, 0x248, 0x0001u);     // blendSrc = GL_ONE
    WriteDevShadowU32(this, 0x24c, 0x0000u);     // blendDst = GL_ZERO
    WriteDevShadowU32(this, 0x250, 0x8006u);     // blendOp  = GL_FUNC_ADD
    WriteDevShadowU32(this, 0x264, 0u);          // srgbWriteEnable
    WriteDevShadowU32(this, 0x268, 0u);          // stencilEnable
    WriteDevShadowU32(this, 0x26c, 0x0207u);     // stencilFuncFront = GL_ALWAYS
    WriteDevShadowU32(this, 0x270, 0x0207u);     // stencilFuncBack  = GL_ALWAYS
    WriteDevShadowU32(this, 0x274, 0u);          // stencilRef
    WriteDevShadowU32(this, 0x278, 0xFFFFFFFFu); // stencilMask
    WriteDevShadowU32(this, 0x27c, 0x1E00u);     // stencilFail  = GL_KEEP
    WriteDevShadowU32(this, 0x280, 0x1E00u);     // stencilZFail = GL_KEEP
    WriteDevShadowU32(this, 0x284, 0x1E00u);     // stencilPass  = GL_KEEP
    WriteDevShadowU32(this, 0x288, 0xFFFFFFFFu); // stencilWriteMask
    WriteDevShadowU8 (this, 0x2a8, 0u);          // fogEnable
}

void IDirect3DDevice9::ReleaseDefaultSurfaces() {
    for (int i = 0; i < 4; ++i) {
        if (m_pRenderTargets[i]) {
            m_pRenderTargets[i]->Release(1);
            m_pRenderTargets[i] = nullptr;
        }
    }
    if (m_pDepthStencil) {
        m_pDepthStencil->Release(1);
        m_pDepthStencil = nullptr;
    }
    if (m_pDefaultColorSurface) {
        m_pDefaultColorSurface->Release(0);
        m_pDefaultColorSurface = nullptr;
    }
    if (m_pDefaultDepthStencilSurface) {
        m_pDefaultDepthStencilSurface->Release(0);
        m_pDefaultDepthStencilSurface = nullptr;
    }
    if (m_dxvkNullRT) {
        dxvk_bridge::ReleaseObj(m_dxvkNullRT);
        m_dxvkNullRT = nullptr;
        m_nullRTW = m_nullRTH = 0;
    }
}

void IDirect3DDevice9::RefreshDefaultSurfaces() {
    void* rt0 = nullptr;
    if (dxvk_bridge::Dev_GetRenderTarget(m_dxvkDev, 0, &rt0) >= 0 && rt0) {
        IDirect3DSurface9* s = new IDirect3DSurface9();
        s->m_device = this;
        s->m_dxvkSurf = rt0;
        dxvk_bridge::SurfaceDesc d;
        if (dxvk_bridge::Surf_GetDesc(rt0, &d) >= 0) CopySurfDesc(d, &s->m_desc);
        m_pDefaultColorSurface = s;
        m_pRenderTargets[0] = s;
        s->AddRef(1);
    }
    void* ds = nullptr;
    if (dxvk_bridge::Dev_GetDepthStencilSurface(m_dxvkDev, &ds) >= 0 && ds) {
        IDirect3DSurface9* s = new IDirect3DSurface9();
        s->m_device = this;
        s->m_dxvkSurf = ds;
        dxvk_bridge::SurfaceDesc d;
        if (dxvk_bridge::Surf_GetDesc(ds, &d) >= 0) CopySurfDesc(d, &s->m_desc);
        m_pDefaultDepthStencilSurface = s;
        m_pDepthStencil = s;
        s->AddRef(1);
    }
    m_bFBODirty = false;
}

void IDirect3DDevice9::SyncRenderTargets() {
    if (!m_bFBODirty || !m_dxvkDev) return;
    m_bFBODirty = false;

    // Bind depth-stencil first so we know its size if RT0 is NULL
    dxvk_bridge::Dev_SetDepthStencilSurface(m_dxvkDev, m_pDepthStencil ? m_pDepthStencil->m_dxvkSurf : nullptr);

    // Handle RT0 == NULL (ToGL depth-only shadow pass) using a D3DFMT_NULL render target
    if (!m_pRenderTargets[0]) {
        uint32_t w = m_pDepthStencil ? m_pDepthStencil->m_desc.Width : m_bbWidth;
        uint32_t h = m_pDepthStencil ? m_pDepthStencil->m_desc.Height : m_bbHeight;
        if (!w) w = 1024;
        if (!h) h = 1024;
        if (!m_dxvkNullRT || m_nullRTW < w || m_nullRTH < h) {
            if (m_dxvkNullRT) { dxvk_bridge::ReleaseObj(m_dxvkNullRT); m_dxvkNullRT = nullptr; }
            uint32_t nw = w > m_nullRTW ? w : m_nullRTW;
            uint32_t nh = h > m_nullRTH ? h : m_nullRTH;
            if (dxvk_bridge::Dev_CreateRenderTarget(m_dxvkDev, nw, nh, 0x4c4c554eu /*NULL*/, 0, 0, 0, &m_dxvkNullRT) >= 0) {
                m_nullRTW = nw;
                m_nullRTH = nh;
            }
        }
        dxvk_bridge::Dev_SetRenderTarget(m_dxvkDev, 0, m_dxvkNullRT ? m_dxvkNullRT : (m_pDefaultColorSurface ? m_pDefaultColorSurface->m_dxvkSurf : nullptr));
    } else {
        dxvk_bridge::Dev_SetRenderTarget(m_dxvkDev, 0, m_pRenderTargets[0]->m_dxvkSurf);
    }

    for (uint32_t i = 1; i < 4; ++i) {
        dxvk_bridge::Dev_SetRenderTarget(m_dxvkDev, i, m_pRenderTargets[i] ? m_pRenderTargets[i]->m_dxvkSurf : nullptr);
    }
}

void IDirect3DDevice9::SyncDrawState() {
    if (!m_dxvkDev) return;

    if (m_bFBODirty) SyncRenderTargets();

    // Vertex declaration
    if (m_pVertDecl != m_lastVertDecl) {
        m_lastVertDecl = m_pVertDecl;
        dxvk_bridge::Dev_SetVertexDeclaration(m_dxvkDev, m_pVertDecl ? m_pVertDecl->m_dxvkDecl : nullptr);
    }

    // Vertex & Pixel shaders
    if (m_vertexShader != m_lastVS) {
        m_lastVS = m_vertexShader;
        dxvk_bridge::Dev_SetVertexShader(m_dxvkDev, m_vertexShader ? m_vertexShader->m_dxvkVS : nullptr);
    }
    if (m_pixelShader != m_lastPS) {
        m_lastPS = m_pixelShader;
        dxvk_bridge::Dev_SetPixelShader(m_dxvkDev, m_pixelShader ? m_pixelShader->m_dxvkPS : nullptr);
    }
    m_ctx->m_bDirtyPrograms = 0;

    // Index buffer
    if (m_indices.m_idxBuffer != m_lastIB) {
        m_lastIB = m_indices.m_idxBuffer;
        dxvk_bridge::Dev_SetIndices(m_dxvkDev, m_lastIB ? m_lastIB->m_dxvkIB : nullptr);
    }

    // Vertex streams
    for (uint32_t i = 0; i < 4; ++i) {
        const D3DStreamDesc& cur = m_streams[i];
        D3DStreamDesc& prev = m_lastStreams[i];
        if (cur.m_vtxBuffer != prev.m_vtxBuffer || cur.m_offset != prev.m_offset || cur.m_stride != prev.m_stride) {
            prev = cur;
            dxvk_bridge::Dev_SetStreamSource(m_dxvkDev, i, cur.m_vtxBuffer ? cur.m_vtxBuffer->m_dxvkVB : nullptr, cur.m_offset, cur.m_stride);
        }
    }

    // VS float constants
    if (m_ctx->m_vsHighWater > m_ctx->m_vsFirstDirty) {
        int start = m_ctx->m_vsFirstDirty;
        int end = m_ctx->m_vsHighWater;
        if (start < 0) start = 0;
        if (end > 256) end = 256;
        if (end > start) {
            dxvk_bridge::Dev_SetVertexShaderConstantF(m_dxvkDev, (uint32_t)start, &m_ctx->m_vsParamsF[start][0], (uint32_t)(end - start));
        }
        m_ctx->m_vsFirstDirty = 256;
        m_ctx->m_vsHighWater = 0;
    }

    // PS float constants
    if (m_ctx->m_psHighWater > m_ctx->m_psFirstDirty) {
        int start = m_ctx->m_psFirstDirty;
        int end = m_ctx->m_psHighWater;
        if (start < 0) start = 0;
        if (end > 256) end = 256;
        if (end > start) {
            dxvk_bridge::Dev_SetPixelShaderConstantF(m_dxvkDev, (uint32_t)start, &m_ctx->m_psParamsF[start][0], (uint32_t)(end - start));
        }
        m_ctx->m_psFirstDirty = 256;
        m_ctx->m_psHighWater = 0;
    }

    // VS bool / int constants
    if (m_ctx->m_vsDirtyB > 0) {
        uint32_t cnt = m_ctx->m_vsDirtyB > 16 ? 16 : m_ctx->m_vsDirtyB;
        dxvk_bridge::Dev_SetVertexShaderConstantB(m_dxvkDev, 0, m_ctx->m_vsParamsB, cnt);
        m_ctx->m_vsDirtyB = 0;
    }
    if (m_ctx->m_vsDirtyI > 0) {
        uint32_t cnt = m_ctx->m_vsDirtyI > 16 ? 16 : m_ctx->m_vsDirtyI;
        dxvk_bridge::Dev_SetVertexShaderConstantI(m_dxvkDev, 0, &m_ctx->m_vsParamsI[0][0], cnt);
        m_ctx->m_vsDirtyI = 0;
    }

    // Textures (0..15)
    for (uint32_t s = 0; s < 16; ++s) {
        if (m_textures[s] != m_lastTextures[s]) {
            m_lastTextures[s] = m_textures[s];
            dxvk_bridge::Dev_SetTexture(m_dxvkDev, s, m_textures[s] ? m_textures[s]->m_dxvkTex : nullptr);
        }
    }

    // Samplers (driven by ToGL dirty sampler queue + first-use sync for any bound texture)
    uint32_t nDirty = m_ctx->m_nNumDirtySamplers;
    if (nDirty > 16) nDirty = 16;
    for (uint32_t i = 0; i < nDirty; ++i) {
        uint32_t s = m_ctx->m_nDirtySamplers[i];
        if (s >= 16) continue;
        m_ctx->m_nDirtySamplerFlags[s] = 1;
        SyncSamplerSlot(s);
    }
    m_ctx->m_nNumDirtySamplers = 0;
    for (uint32_t s = 0; s < 16; ++s) {
        if (!m_bSamplerSynced[s] && m_textures[s] != nullptr) {
            SyncSamplerSlot(s);
        }
    }
}

void IDirect3DDevice9::SyncSamplerSlot(uint32_t s) {
    uint32_t bits = m_ctx->m_samplers[s].m_bits;
    uint32_t prev = m_lastSamplerBits[s];
    bool forceAll = !m_bSamplerSynced[s];
    if (forceAll || bits != prev) {
        uint32_t diff = forceAll ? 0xFFFFFFFFu : (bits ^ prev);
        m_bSamplerSynced[s] = true;
        m_lastSamplerBits[s] = bits;
        if (diff & 0x00000003u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 1 /*ADDRESSU*/, ToGLAddressToD3D9(bits & 3u));
        if (diff & 0x0000000Cu) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 2 /*ADDRESSV*/, ToGLAddressToD3D9((bits >> 2) & 3u));
        if (diff & 0x00000030u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 3 /*ADDRESSW*/, ToGLAddressToD3D9((bits >> 4) & 3u));
        if (diff & 0x000000C0u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 6 /*MINFILTER*/, (bits >> 6) & 3u);
        if (diff & 0x00000300u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 5 /*MAGFILTER*/, (bits >> 8) & 3u);
        if (diff & 0x00000C00u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 7 /*MIPFILTER*/, (bits >> 10) & 3u);
        if (diff & 0x0000F000u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 9 /*MAXMIPLEVEL*/, (bits >> 12) & 0xFu);
        if (diff & 0x001F0000u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 10/*MAXANISOTROPY*/, (bits >> 16) & 0x1Fu);
        if (diff & 0x00400000u) dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 11/*SRGBTEXTURE*/, (bits >> 22) & 1u);
    }
    uint32_t bc = m_ctx->m_samplers[s].m_borderColor;
    if (forceAll || bc != m_lastBorderColor[s]) {
        m_lastBorderColor[s] = bc;
        dxvk_bridge::Dev_SetSamplerState(m_dxvkDev, s, 4 /*BORDERCOLOR*/, bc);
    }
}

void IDirect3DDevice9::OnReleaseTexture(IDirect3DBaseTexture9* t) {
    for (uint32_t i = 0; i < 16; ++i) {
        if (m_textures[i] == t) m_textures[i] = nullptr;
        if (m_lastTextures[i] == t) {
            m_lastTextures[i] = nullptr;
            if (m_dxvkDev) dxvk_bridge::Dev_SetTexture(m_dxvkDev, i, nullptr);
        }
    }
}
void IDirect3DDevice9::OnReleaseSurface(IDirect3DSurface9* s) {
    for (uint32_t i = 0; i < 4; ++i) {
        if (m_pRenderTargets[i] == s) { m_pRenderTargets[i] = nullptr; m_bFBODirty = true; }
    }
    if (m_pDepthStencil == s) { m_pDepthStencil = nullptr; m_bFBODirty = true; }
}
void IDirect3DDevice9::OnReleaseVS(IDirect3DVertexShader9* vs) {
    if (m_vertexShader == vs) m_vertexShader = nullptr;
    if (m_lastVS == vs) { m_lastVS = nullptr; if (m_dxvkDev) dxvk_bridge::Dev_SetVertexShader(m_dxvkDev, nullptr); }
}
void IDirect3DDevice9::OnReleasePS(IDirect3DPixelShader9* ps) {
    if (m_pixelShader == ps) m_pixelShader = nullptr;
    if (m_lastPS == ps) { m_lastPS = nullptr; if (m_dxvkDev) dxvk_bridge::Dev_SetPixelShader(m_dxvkDev, nullptr); }
}
void IDirect3DDevice9::OnReleaseVB(IDirect3DVertexBuffer9* vb) {
    for (uint32_t i = 0; i < 4; ++i) {
        if (m_streams[i].m_vtxBuffer == vb) { m_streams[i].m_vtxBuffer = nullptr; m_vtx_buffers[i] = m_pDummy_vtx_buffer; }
        if (m_lastStreams[i].m_vtxBuffer == vb) {
            m_lastStreams[i].m_vtxBuffer = nullptr;
            if (m_dxvkDev) dxvk_bridge::Dev_SetStreamSource(m_dxvkDev, i, nullptr, 0, 0);
        }
    }
}
void IDirect3DDevice9::OnReleaseIB(IDirect3DIndexBuffer9* ib) {
    if (m_indices.m_idxBuffer == ib) m_indices.m_idxBuffer = nullptr;
    if (m_lastIB == ib) { m_lastIB = nullptr; if (m_dxvkDev) dxvk_bridge::Dev_SetIndices(m_dxvkDev, nullptr); }
}
void IDirect3DDevice9::OnReleaseDecl(IDirect3DVertexDeclaration9* d) {
    if (m_pVertDecl == d) m_pVertDecl = nullptr;
    if (m_lastVertDecl == d) { m_lastVertDecl = nullptr; if (m_dxvkDev) dxvk_bridge::Dev_SetVertexDeclaration(m_dxvkDev, nullptr); }
}

HRESULT IDirect3DDevice9::Reset(_D3DPRESENT_PARAMETERS_* pPresentationParameters) {
    if (!m_dxvkDev || !pPresentationParameters) return TOGL_D3DERR_INVALIDCALL;
    ReleaseDefaultSurfaces();
    dxvk_bridge::PresentParams pp;
    FillBridgePP(pPresentationParameters, m_params.m_focusWindow, pp);
    fprintf(stderr, "[togl_dxvk] Reset: %ux%u windowed=%d msaa=%u\n", pp.backBufferWidth, pp.backBufferHeight, pp.windowed, pp.multiSampleType);
    HRESULT hr = dxvk_bridge::Dev_Reset(m_dxvkDev, &pp);
    if (hr >= 0) {
        m_params.m_presentationParameters = *pPresentationParameters;
        m_bbWidth = pp.backBufferWidth;
        m_bbHeight = pp.backBufferHeight;
        RefreshDefaultSurfaces();
        ResetShadowState();
    }
    return hr;
}

HRESULT IDirect3DDevice9::SetViewport(const _D3DVIEWPORT9* pViewport) {
    if (!m_dxvkDev || !pViewport) return TOGL_D3DERR_INVALIDCALL;
    if (m_bFBODirty) SyncRenderTargets();
    dxvk_bridge::Viewport vp = { pViewport->X, pViewport->Y, pViewport->Width, pViewport->Height, pViewport->MinZ, pViewport->MaxZ };
    return dxvk_bridge::Dev_SetViewport(m_dxvkDev, &vp);
}

HRESULT IDirect3DDevice9::BeginScene() { return m_dxvkDev ? dxvk_bridge::Dev_BeginScene(m_dxvkDev) : TOGL_D3DERR_INVALIDCALL; }
HRESULT IDirect3DDevice9::EndScene()   { return m_dxvkDev ? dxvk_bridge::Dev_EndScene(m_dxvkDev) : TOGL_D3DERR_INVALIDCALL; }

HRESULT IDirect3DDevice9::Clear(DWORD Count, const _D3DRECT* pRects, DWORD Flags, DWORD Color, float Z, DWORD Stencil) {
    if (!m_dxvkDev) return TOGL_D3DERR_INVALIDCALL;
    if (m_bFBODirty) SyncRenderTargets();
    return dxvk_bridge::Dev_Clear(m_dxvkDev, Count, reinterpret_cast<const dxvk_bridge::Rect*>(pRects), Flags, Color, Z, Stencil);
}

HRESULT IDirect3DDevice9::Present(const _RECT* pSourceRect, const _RECT* pDestRect, VD3DHWND hDestWindowOverride, const RGNDATA*) {
    if (!m_dxvkDev) return TOGL_D3DERR_INVALIDCALL;
    void* wnd = hDestWindowOverride ? (g_sdlWindow ? g_sdlWindow : hDestWindowOverride) : nullptr;
    return dxvk_bridge::Dev_Present(m_dxvkDev,
        reinterpret_cast<const dxvk_bridge::Rect*>(pSourceRect),
        reinterpret_cast<const dxvk_bridge::Rect*>(pDestRect),
        wnd);
}

HRESULT IDirect3DDevice9::CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DTexture9** ppTexture, VD3DHANDLE*, char*) {
    if (!m_dxvkDev || !ppTexture) return TOGL_D3DERR_INVALIDCALL;
    *ppTexture = nullptr;
    uint32_t cleanUsage = Usage & ~TOGL_D3DUSAGE_TEXTURE_SRGB;
    uint32_t d3dFmt = ToGLFormatToD3D9(Format);
    uint32_t d3dPool = (uint32_t)Pool;
    if (d3dPool == 0 && !(cleanUsage & (TOGL_D3DUSAGE_RENDERTARGET | TOGL_D3DUSAGE_DEPTHSTENCIL | TOGL_D3DUSAGE_DYNAMIC))) {
        d3dPool = 1; // D3DPOOL_MANAGED so LockRect works if caller expects ToGL lockability
    }
    void* dxvkTex = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateTexture(m_dxvkDev, Width, Height, Levels, cleanUsage, d3dFmt, d3dPool, &dxvkTex);
    if (hr < 0 || !dxvkTex) return hr;
    IDirect3DTexture9* t = new IDirect3DTexture9();
    t->m_device = this;
    t->m_dxvkTex = dxvkTex;
    dxvk_bridge::SurfaceDesc d;
    if (dxvk_bridge::Tex_GetLevelDesc(dxvkTex, 0, &d) >= 0) CopySurfDesc(d, &t->m_descZero);
    *ppTexture = t;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::CreateCubeTexture(UINT EdgeLength, UINT Levels, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DCubeTexture9** ppCubeTexture, VD3DHANDLE*, char*) {
    if (!m_dxvkDev || !ppCubeTexture) return TOGL_D3DERR_INVALIDCALL;
    *ppCubeTexture = nullptr;
    uint32_t cleanUsage = Usage & ~TOGL_D3DUSAGE_TEXTURE_SRGB;
    uint32_t d3dFmt = ToGLFormatToD3D9(Format);
    uint32_t d3dPool = (uint32_t)Pool;
    if (d3dPool == 0 && !(cleanUsage & (TOGL_D3DUSAGE_RENDERTARGET | TOGL_D3DUSAGE_DEPTHSTENCIL | TOGL_D3DUSAGE_DYNAMIC))) {
        d3dPool = 1;
    }
    void* dxvkTex = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateCubeTexture(m_dxvkDev, EdgeLength, Levels, cleanUsage, d3dFmt, d3dPool, &dxvkTex);
    if (hr < 0 || !dxvkTex) return hr;
    IDirect3DCubeTexture9* t = new IDirect3DCubeTexture9();
    t->m_device = this;
    t->m_dxvkTex = dxvkTex;
    dxvk_bridge::SurfaceDesc d;
    if (dxvk_bridge::Cube_GetLevelDesc(dxvkTex, 0, &d) >= 0) CopySurfDesc(d, &t->m_descZero);
    *ppCubeTexture = t;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::CreateVolumeTexture(UINT Width, UINT Height, UINT Depth, UINT Levels, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DVolumeTexture9** ppVolumeTexture, VD3DHANDLE*, char*) {
    if (!m_dxvkDev || !ppVolumeTexture) return TOGL_D3DERR_INVALIDCALL;
    *ppVolumeTexture = nullptr;
    uint32_t cleanUsage = Usage & ~TOGL_D3DUSAGE_TEXTURE_SRGB;
    uint32_t d3dFmt = ToGLFormatToD3D9(Format);
    uint32_t d3dPool = (uint32_t)Pool;
    if (d3dPool == 0 && !(cleanUsage & TOGL_D3DUSAGE_DYNAMIC)) d3dPool = 1;
    void* dxvkTex = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateVolumeTexture(m_dxvkDev, Width, Height, Depth, Levels, cleanUsage, d3dFmt, d3dPool, &dxvkTex);
    if (hr < 0 || !dxvkTex) return hr;
    IDirect3DVolumeTexture9* t = new IDirect3DVolumeTexture9();
    t->m_device = this;
    t->m_dxvkTex = dxvkTex;
    dxvk_bridge::VolumeDesc d;
    if (dxvk_bridge::Vol_GetLevelDesc(dxvkTex, 0, &d) >= 0) CopyVolDesc(d, &t->m_volDescZero);
    *ppVolumeTexture = t;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::GetTexture(DWORD Stage, IDirect3DBaseTexture9** ppTexture) {
    if (!ppTexture || Stage >= 16) return TOGL_D3DERR_INVALIDCALL;
    *ppTexture = m_textures[Stage];
    if (*ppTexture) (*ppTexture)->AddRef(0);
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::CreateRenderTarget(UINT Width, UINT Height, _D3DFORMAT Format, _D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Lockable, IDirect3DSurface9** ppSurface, VD3DHANDLE*, char*) {
    if (!m_dxvkDev || !ppSurface) return TOGL_D3DERR_INVALIDCALL;
    *ppSurface = nullptr;
    void* surf = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateRenderTarget(m_dxvkDev, Width, Height, ToGLFormatToD3D9(Format), (uint32_t)MultiSample, MultisampleQuality, Lockable, &surf);
    if (hr < 0 || !surf) return hr;
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->m_device = this;
    s->m_dxvkSurf = surf;
    dxvk_bridge::SurfaceDesc d;
    if (dxvk_bridge::Surf_GetDesc(surf, &d) >= 0) CopySurfDesc(d, &s->m_desc);
    *ppSurface = s;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::SetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9* pRenderTarget) {
    if (RenderTargetIndex >= 4) return TOGL_D3DERR_INVALIDCALL;
    if (m_pRenderTargets[RenderTargetIndex] == pRenderTarget) return TOGL_S_OK;
    if (pRenderTarget) pRenderTarget->AddRef(1);
    if (m_pRenderTargets[RenderTargetIndex]) m_pRenderTargets[RenderTargetIndex]->Release(1);
    m_pRenderTargets[RenderTargetIndex] = pRenderTarget;
    m_bFBODirty = true;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::GetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9** ppRenderTarget) {
    if (!ppRenderTarget || RenderTargetIndex >= 4) return TOGL_D3DERR_INVALIDCALL;
    if (!m_pRenderTargets[RenderTargetIndex]) { *ppRenderTarget = nullptr; return TOGL_D3DERR_NOTFOUND; }
    m_pRenderTargets[RenderTargetIndex]->AddRef(0);
    *ppRenderTarget = m_pRenderTargets[RenderTargetIndex];
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::CreateOffscreenPlainSurface(UINT Width, UINT Height, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DSurface9** ppSurface, VD3DHANDLE*) {
    if (!m_dxvkDev || !ppSurface) return TOGL_D3DERR_INVALIDCALL;
    *ppSurface = nullptr;
    void* surf = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateOffscreenPlainSurface(m_dxvkDev, Width, Height, ToGLFormatToD3D9(Format), (uint32_t)Pool, &surf);
    if (hr < 0 || !surf) return hr;
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->m_device = this;
    s->m_dxvkSurf = surf;
    dxvk_bridge::SurfaceDesc d;
    if (dxvk_bridge::Surf_GetDesc(surf, &d) >= 0) CopySurfDesc(d, &s->m_desc);
    *ppSurface = s;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::CreateDepthStencilSurface(UINT Width, UINT Height, _D3DFORMAT Format, _D3DMULTISAMPLE_TYPE MultiSample, DWORD MultisampleQuality, BOOL Discard, IDirect3DSurface9** ppSurface, VD3DHANDLE*) {
    if (!m_dxvkDev || !ppSurface) return TOGL_D3DERR_INVALIDCALL;
    *ppSurface = nullptr;
    void* surf = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateDepthStencilSurface(m_dxvkDev, Width, Height, ToGLFormatToD3D9(Format), (uint32_t)MultiSample, MultisampleQuality, Discard, &surf);
    if (hr < 0 || !surf) return hr;
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->m_device = this;
    s->m_dxvkSurf = surf;
    dxvk_bridge::SurfaceDesc d;
    if (dxvk_bridge::Surf_GetDesc(surf, &d) >= 0) CopySurfDesc(d, &s->m_desc);
    *ppSurface = s;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::SetDepthStencilSurface(IDirect3DSurface9* pNewZStencil) {
    if (m_pDepthStencil == pNewZStencil) return TOGL_S_OK;
    if (pNewZStencil) pNewZStencil->AddRef(1);
    if (m_pDepthStencil) m_pDepthStencil->Release(1);
    m_pDepthStencil = pNewZStencil;
    m_bFBODirty = true;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::GetDepthStencilSurface(IDirect3DSurface9** ppZStencilSurface) {
    if (!ppZStencilSurface) return TOGL_D3DERR_INVALIDCALL;
    if (!m_pDepthStencil) { *ppZStencilSurface = nullptr; return TOGL_D3DERR_NOTFOUND; }
    m_pDepthStencil->AddRef(0);
    *ppZStencilSurface = m_pDepthStencil;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::GetRenderTargetData(IDirect3DSurface9* pRenderTarget, IDirect3DSurface9* pDestSurface) {
    if (!m_dxvkDev || !pRenderTarget || !pDestSurface) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Dev_GetRenderTargetData(m_dxvkDev, pRenderTarget->m_dxvkSurf, pDestSurface->m_dxvkSurf);
}

HRESULT IDirect3DDevice9::GetFrontBufferData(UINT iSwapChain, IDirect3DSurface9* pDestSurface) {
    if (!m_dxvkDev || !pDestSurface) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Dev_GetFrontBufferData(m_dxvkDev, iSwapChain, pDestSurface->m_dxvkSurf);
}

HRESULT IDirect3DDevice9::StretchRect(IDirect3DSurface9* pSourceSurface, const _RECT* pSourceRect, IDirect3DSurface9* pDestSurface, const _RECT* pDestRect, _D3DTEXTUREFILTERTYPE Filter) {
    if (!m_dxvkDev || !pSourceSurface || !pDestSurface) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Dev_StretchRect(m_dxvkDev,
        pSourceSurface->m_dxvkSurf, reinterpret_cast<const dxvk_bridge::Rect*>(pSourceRect),
        pDestSurface->m_dxvkSurf, reinterpret_cast<const dxvk_bridge::Rect*>(pDestRect),
        (uint32_t)Filter);
}

HRESULT IDirect3DDevice9::CreatePixelShader(const DWORD* pFunction, IDirect3DPixelShader9** ppShader, const char*, char*, const uint32_t*) {
    if (!m_dxvkDev || !pFunction || !ppShader) return TOGL_D3DERR_INVALIDCALL;
    *ppShader = nullptr;
    void* ps = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreatePixelShader(m_dxvkDev, pFunction, &ps);
    if (hr < 0 || !ps) return hr;
    IDirect3DPixelShader9* s = new IDirect3DPixelShader9();
    s->m_device = this;
    s->m_dxvkPS = ps;
    *ppShader = s;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::SetPixelShaderConstantB(UINT StartRegister, const BOOL* pConstantData, UINT BoolCount) {
    if (!m_dxvkDev || !pConstantData) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Dev_SetPixelShaderConstantB(m_dxvkDev, StartRegister, pConstantData, BoolCount);
}

HRESULT IDirect3DDevice9::SetPixelShaderConstantI(UINT StartRegister, const int* pConstantData, UINT Vector4iCount) {
    if (!m_dxvkDev || !pConstantData) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Dev_SetPixelShaderConstantI(m_dxvkDev, StartRegister, pConstantData, Vector4iCount);
}

HRESULT IDirect3DDevice9::CreateVertexShader(const DWORD* pFunction, IDirect3DVertexShader9** ppShader, const char*, char*) {
    if (!m_dxvkDev || !pFunction || !ppShader) return TOGL_D3DERR_INVALIDCALL;
    *ppShader = nullptr;
    void* vs = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateVertexShader(m_dxvkDev, pFunction, &vs);
    if (hr < 0 || !vs) return hr;
    IDirect3DVertexShader9* s = new IDirect3DVertexShader9();
    s->m_device = this;
    s->m_dxvkVS = vs;
    *ppShader = s;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::LinkShaderPair(IDirect3DVertexShader9*, IDirect3DPixelShader9*) { return TOGL_S_OK; }
HRESULT IDirect3DDevice9::QueryShaderPair(int, GLMShaderPairInfo* infoOut) {
    if (infoOut) {
        memset(infoOut, 0, sizeof(*infoOut));
        infoOut->m_status = -1;
    }
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::CreateVertexDeclaration(const _D3DVERTEXELEMENT9* pVertexElements, IDirect3DVertexDeclaration9** ppDecl) {
    if (!m_dxvkDev || !pVertexElements || !ppDecl) return TOGL_D3DERR_INVALIDCALL;
    *ppDecl = nullptr;
    // Linux Source Engine (imesh.h #define OPENGL_SWAP_COLORS) packs vertex colors in
    // memory as (R, G, B, A), which original ToGL reads via GL_UNSIGNED_BYTE (RGBA).
    // Standard D3D9/DXVK D3DDECLTYPE_D3DCOLOR (4) reads (B, G, R, A) and swaps R<->B,
    // whereas D3DDECLTYPE_UBYTE4N (8) maps to VK_FORMAT_R8G8B8A8_UNORM (exact RGBA).
    dxvk_bridge::VertexElement patched[65];
    int count = 0;
    while (count < 64) {
        const _D3DVERTEXELEMENT9& e = pVertexElements[count];
        patched[count].stream     = e.Stream;
        patched[count].offset     = e.Offset;
        patched[count].type       = (e.Stream != 0xFF && e.Type == 4) ? 8 : e.Type;
        patched[count].method     = e.Method;
        patched[count].usage      = e.Usage;
        patched[count].usageIndex = e.UsageIndex;
        count++;
        if (e.Stream == 0xFF || e.Type == 17) break;
    }
    if (count == 64 && patched[63].stream != 0xFF) {
        patched[64] = { 0xFF, 0, 17, 0, 0, 0 };
    }
    void* decl = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateVertexDeclaration(m_dxvkDev, patched, &decl);
    if (hr < 0 || !decl) return hr;
    IDirect3DVertexDeclaration9* d = new IDirect3DVertexDeclaration9();
    d->m_device = this;
    d->m_dxvkDecl = decl;
    *ppDecl = d;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::SetFVF(DWORD FVF) { return m_dxvkDev ? dxvk_bridge::Dev_SetFVF(m_dxvkDev, FVF) : TOGL_D3DERR_INVALIDCALL; }
HRESULT IDirect3DDevice9::GetFVF(DWORD* pFVF) { return m_dxvkDev ? dxvk_bridge::Dev_GetFVF(m_dxvkDev, pFVF) : TOGL_D3DERR_INVALIDCALL; }

HRESULT IDirect3DDevice9::CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, _D3DPOOL Pool, IDirect3DVertexBuffer9** ppVertexBuffer, VD3DHANDLE*) {
    if (!m_dxvkDev || !ppVertexBuffer) return TOGL_D3DERR_INVALIDCALL;
    *ppVertexBuffer = nullptr;
    void* vb = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateVertexBuffer(m_dxvkDev, Length, Usage, FVF, (uint32_t)Pool, &vb);
    if (hr < 0 || !vb) return hr;
    IDirect3DVertexBuffer9* b = new IDirect3DVertexBuffer9();
    b->m_device = this;
    b->m_ctx = m_ctx;
    b->m_dxvkVB = vb;
    b->m_vtxDesc.Format = TOGL_D3DFMT_VERTEXDATA;
    b->m_vtxDesc.Type = TOGL_D3DRTYPE_VERTEXBUFFER;
    b->m_vtxDesc.Usage = Usage;
    b->m_vtxDesc.Pool = Pool;
    b->m_vtxDesc.Size = Length;
    b->m_vtxDesc.FVF = FVF;
    *ppVertexBuffer = b;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::CreateIndexBuffer(UINT Length, DWORD Usage, _D3DFORMAT Format, _D3DPOOL Pool, IDirect3DIndexBuffer9** ppIndexBuffer, VD3DHANDLE*) {
    if (!m_dxvkDev || !ppIndexBuffer) return TOGL_D3DERR_INVALIDCALL;
    *ppIndexBuffer = nullptr;
    void* ib = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateIndexBuffer(m_dxvkDev, Length, Usage, ToGLFormatToD3D9(Format), (uint32_t)Pool, &ib);
    if (hr < 0 || !ib) return hr;
    IDirect3DIndexBuffer9* b = new IDirect3DIndexBuffer9();
    b->m_device = this;
    b->m_ctx = m_ctx;
    b->m_dxvkIB = ib;
    b->m_idxDesc.Format = Format;
    b->m_idxDesc.Type = TOGL_D3DRTYPE_INDEXBUFFER;
    b->m_idxDesc.Usage = Usage;
    b->m_idxDesc.Pool = Pool;
    b->m_idxDesc.Size = Length;
    *ppIndexBuffer = b;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::SetRenderState(_D3DRENDERSTATETYPE State, DWORD Value) {
    if (!m_dxvkDev) return TOGL_D3DERR_INVALIDCALL;
    // Mirror into ToGL's IDirect3DDevice9::m_gl shadow state (+0x1a8 .. +0x2a8)
    // so shaderapidx9.so's inlined SetRenderState fast-path always sees values
    // written via IDirect3DDevice9::SetRenderState during InitDevice/Reset.
    switch ((uint32_t)State) {
        case 7: /*D3DRS_ZENABLE*/
            WriteDevShadowU32(this, 0x1b8, Value);
            break;
        case 8: /*D3DRS_FILLMODE*/ {
            uint32_t glFill = D3D9FillModeToGL(Value);
            WriteDevShadowU32(this, 0x1fc, glFill);
            WriteDevShadowU32(this, 0x200, glFill);
            break;
        }
        case 14: /*D3DRS_ZWRITEENABLE*/
            WriteDevShadowU8(this, 0x1bc, Value ? 1u : 0u);
            break;
        case 15: /*D3DRS_ALPHATESTENABLE*/
            WriteDevShadowU32(this, 0x1a8, Value);
            break;
        case 19: /*D3DRS_SRCBLEND*/
            WriteDevShadowU32(this, 0x248, D3D9BlendFactorToGL(Value));
            break;
        case 20: /*D3DRS_DESTBLEND*/
            WriteDevShadowU32(this, 0x24c, D3D9BlendFactorToGL(Value));
            break;
        case 22: /*D3DRS_CULLMODE*/
            m_cullEnabled = (Value != 1);
            if (Value == 2) m_frontFaceGL = 0x0900;
            else if (Value == 3) m_frontFaceGL = 0x0901;
            else m_frontFaceGL = 0x0901;
            WriteDevShadowU32(this, 0x1f4, m_cullEnabled ? 1u : 0u);
            WriteDevShadowU32(this, 0x1f8, m_frontFaceGL);
            break;
        case 23: /*D3DRS_ZFUNC*/
            WriteDevShadowU32(this, 0x1c0, D3D9CompareToGL(Value));
            break;
        case 24: /*D3DRS_ALPHAREF*/
            WriteDevShadowF32(this, 0x1b0, (float)(Value & 0xFFu) / 255.0f);
            break;
        case 25: /*D3DRS_ALPHAFUNC*/
            WriteDevShadowU32(this, 0x1ac, D3D9CompareToGL(Value));
            break;
        case 27: /*D3DRS_ALPHABLENDENABLE*/
            WriteDevShadowU32(this, 0x244, Value);
            break;
        case 28: /*D3DRS_FOGENABLE*/
            WriteDevShadowU8(this, 0x2a8, Value ? 1u : 0u);
            break;
        case 52: /*D3DRS_STENCILENABLE*/
            WriteDevShadowU32(this, 0x268, Value);
            break;
        case 53: /*D3DRS_STENCILFAIL*/
            WriteDevShadowU32(this, 0x27c, D3D9StencilOpToGL(Value));
            break;
        case 54: /*D3DRS_STENCILZFAIL*/
            WriteDevShadowU32(this, 0x280, D3D9StencilOpToGL(Value));
            break;
        case 55: /*D3DRS_STENCILPASS*/
            WriteDevShadowU32(this, 0x284, D3D9StencilOpToGL(Value));
            break;
        case 56: /*D3DRS_STENCILFUNC*/ {
            uint32_t glCmp = D3D9CompareToGL(Value);
            WriteDevShadowU32(this, 0x26c, glCmp);
            WriteDevShadowU32(this, 0x270, glCmp);
            break;
        }
        case 57: /*D3DRS_STENCILREF*/
            WriteDevShadowU32(this, 0x274, Value);
            break;
        case 58: /*D3DRS_STENCILMASK*/
            WriteDevShadowU32(this, 0x278, Value);
            break;
        case 59: /*D3DRS_STENCILWRITEMASK*/
            WriteDevShadowU32(this, 0x288, Value);
            break;
        case 152: /*D3DRS_CLIPPLANEENABLE*/
            m_clipPlaneMask = Value;
            WriteDevShadowU32(this, 0x1c4, Value & 1u);
            WriteDevShadowU32(this, 0x1c8, (Value & 2u) ? 1u : 0u);
            break;
        case 168: /*D3DRS_COLORWRITEENABLE*/
            WriteDevShadowU8(this, 0x1ec, (Value & 1u) ? 0xFFu : 0u);
            WriteDevShadowU8(this, 0x1ed, (Value & 2u) ? 0xFFu : 0u);
            WriteDevShadowU8(this, 0x1ee, (Value & 4u) ? 0xFFu : 0u);
            WriteDevShadowU8(this, 0x1ef, (Value & 8u) ? 0xFFu : 0u);
            break;
        case 171: /*D3DRS_BLENDOP*/
            WriteDevShadowU32(this, 0x250, D3D9BlendOpToGL(Value));
            break;
        case 174: /*D3DRS_SCISSORTESTENABLE*/
            WriteDevShadowU32(this, 0x20c, Value);
            break;
        case 175: /*D3DRS_SLOPESCALEDEPTHBIAS*/
            WriteDevShadowU32(this, 0x204, Value);
            break;
        case 181: /*D3DRS_ADAPTIVETESS_Y*/
            WriteDevShadowU32(this, 0x1b4, Value ? 1u : 0u);
            Value = Value ? 0x434f5441u : 0u;
            break;
        case 194: /*D3DRS_SRGBWRITEENABLE*/
            WriteDevShadowU32(this, 0x264, Value);
            break;
        case 195: /*D3DRS_DEPTHBIAS*/
            WriteDevShadowU32(this, 0x208, Value);
            break;
        default:
            break;
    }
    return dxvk_bridge::Dev_SetRenderState(m_dxvkDev, (uint32_t)State, Value);
}

HRESULT IDirect3DDevice9::DrawPrimitive(_D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount) {
    if (!m_dxvkDev) return TOGL_D3DERR_INVALIDCALL;
    SyncDrawState();
    return dxvk_bridge::Dev_DrawPrimitive(m_dxvkDev, (uint32_t)PrimitiveType, StartVertex, PrimitiveCount);
}

HRESULT IDirect3DDevice9::DrawIndexedPrimitive(_D3DPRIMITIVETYPE PrimitiveType, INT BaseVertexIndex, UINT MinVertexIndex, UINT NumVertices, UINT startIndex, UINT primCount) {
    if (!m_dxvkDev) return TOGL_D3DERR_INVALIDCALL;
    SyncDrawState();
    return dxvk_bridge::Dev_DrawIndexedPrimitive(m_dxvkDev, (uint32_t)PrimitiveType, BaseVertexIndex, MinVertexIndex, NumVertices, startIndex, primCount);
}

HRESULT IDirect3DDevice9::DrawIndexedPrimitiveUP(_D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertices, UINT PrimitiveCount, const void* pIndexData, _D3DFORMAT IndexDataFormat, const void* pVertexStreamZeroData, UINT VertexStreamZeroStride) {
    if (!m_dxvkDev) return TOGL_D3DERR_INVALIDCALL;
    SyncDrawState();
    // DrawIndexedPrimitiveUP invalidates stream 0 and index buffer in D3D9!
    m_lastStreams[0].m_vtxBuffer = nullptr;
    m_lastIB = nullptr;
    return dxvk_bridge::Dev_DrawIndexedPrimitiveUP(m_dxvkDev, (uint32_t)PrimitiveType, MinVertexIndex, NumVertices, PrimitiveCount,
        pIndexData, ToGLFormatToD3D9(IndexDataFormat), pVertexStreamZeroData, VertexStreamZeroStride);
}

BOOL IDirect3DDevice9::ShowCursor(BOOL bShow) { return m_dxvkDev ? dxvk_bridge::Dev_ShowCursor(m_dxvkDev, bShow) : 0; }
HRESULT IDirect3DDevice9::ValidateDevice(DWORD* pNumPasses) { return m_dxvkDev ? dxvk_bridge::Dev_ValidateDevice(m_dxvkDev, pNumPasses) : TOGL_D3DERR_INVALIDCALL; }
HRESULT IDirect3DDevice9::SetMaterial(const _D3DMATERIAL9* pMaterial) { return m_dxvkDev ? dxvk_bridge::Dev_SetMaterial(m_dxvkDev, pMaterial) : TOGL_D3DERR_INVALIDCALL; }
HRESULT IDirect3DDevice9::LightEnable(DWORD Index, BOOL Enable) { return m_dxvkDev ? dxvk_bridge::Dev_LightEnable(m_dxvkDev, Index, Enable) : TOGL_D3DERR_INVALIDCALL; }
HRESULT IDirect3DDevice9::SetScissorRect(const _RECT* pRect) {
    if (!m_dxvkDev || !pRect) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Dev_SetScissorRect(m_dxvkDev, reinterpret_cast<const dxvk_bridge::Rect*>(pRect));
}

HRESULT IDirect3DDevice9::CreateQuery(_D3DQUERYTYPE Type, IDirect3DQuery9** ppQuery) {
    if (!m_dxvkDev || !ppQuery) return TOGL_D3DERR_INVALIDCALL;
    *ppQuery = nullptr;
    void* q = nullptr;
    HRESULT hr = dxvk_bridge::Dev_CreateQuery(m_dxvkDev, (uint32_t)Type, &q);
    if (hr < 0 || !q) return hr;
    IDirect3DQuery9* obj = new IDirect3DQuery9();
    obj->m_device = this;
    obj->m_type = Type;
    obj->m_ctx = m_ctx;
    obj->m_dxvkQuery = q;
    *ppQuery = obj;
    return TOGL_S_OK;
}

HRESULT IDirect3DDevice9::GetDeviceCaps(_D3DCAPS9* pCaps) {
    if (!m_dxvkDev || !pCaps) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::CapsInfo ci;
    HRESULT hr = dxvk_bridge::Dev_GetDeviceCaps(m_dxvkDev, &ci);
    if (hr >= 0) CopyCaps(ci, pCaps);
    return hr;
}

HRESULT IDirect3DDevice9::TestCooperativeLevel() { return m_dxvkDev ? dxvk_bridge::Dev_TestCooperativeLevel(m_dxvkDev) : TOGL_S_OK; }
HRESULT IDirect3DDevice9::EvictManagedResources() { return m_dxvkDev ? dxvk_bridge::Dev_EvictManagedResources(m_dxvkDev) : TOGL_S_OK; }
HRESULT IDirect3DDevice9::SetLight(DWORD Index, const _D3DLIGHT9* pLight) { return m_dxvkDev ? dxvk_bridge::Dev_SetLight(m_dxvkDev, Index, pLight) : TOGL_D3DERR_INVALIDCALL; }
void IDirect3DDevice9::SetGammaRamp(UINT iSwapChain, DWORD Flags, const _D3DGAMMARAMP* pRamp) {
    if (m_dxvkDev && pRamp) dxvk_bridge::Dev_SetGammaRamp(m_dxvkDev, iSwapChain, Flags, pRamp);
}
HRESULT IDirect3DDevice9::SetClipPlane(DWORD Index, const float* pPlane) {
    return (m_dxvkDev && pPlane) ? dxvk_bridge::Dev_SetClipPlane(m_dxvkDev, Index, pPlane) : TOGL_D3DERR_INVALIDCALL;
}
HRESULT IDirect3DDevice9::SetTransform(_D3DTRANSFORMSTATETYPE State, const _D3DMATRIX* pMatrix) {
    return (m_dxvkDev && pMatrix) ? dxvk_bridge::Dev_SetTransform(m_dxvkDev, (uint32_t)State, &pMatrix->_11) : TOGL_D3DERR_INVALIDCALL;
}
HRESULT IDirect3DDevice9::SetTextureStageState(DWORD Stage, _D3DTEXTURESTAGESTATETYPE Type, DWORD Value) {
    return m_dxvkDev ? dxvk_bridge::Dev_SetTextureStageState(m_dxvkDev, Stage, (uint32_t)Type, Value) : TOGL_D3DERR_INVALIDCALL;
}
void IDirect3DDevice9::AcquireThreadOwnership() {}
void IDirect3DDevice9::ReleaseThreadOwnership() {}

// ============================================================================
// Resource wrappers
// ============================================================================

DWORD IDirect3DResource9::SetPriority(DWORD PriorityNew) { return PriorityNew; }

IDirect3DSurface9::~IDirect3DSurface9() {
    if (m_device) m_device->OnReleaseSurface(this);
    if (m_dxvkSurf) { dxvk_bridge::ReleaseObj(m_dxvkSurf); m_dxvkSurf = nullptr; }
}
HRESULT IDirect3DSurface9::LockRect(_D3DLOCKED_RECT* pLockedRect, const _RECT* pRect, DWORD Flags) {
    if (!m_dxvkSurf || !pLockedRect) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Surf_LockRect(m_dxvkSurf, &pLockedRect->Pitch, &pLockedRect->pBits, reinterpret_cast<const dxvk_bridge::Rect*>(pRect), Flags);
}
HRESULT IDirect3DSurface9::UnlockRect() {
    return m_dxvkSurf ? dxvk_bridge::Surf_UnlockRect(m_dxvkSurf) : TOGL_D3DERR_INVALIDCALL;
}
HRESULT IDirect3DSurface9::GetDesc(_D3DSURFACE_DESC* pDesc) {
    if (!pDesc) return TOGL_D3DERR_INVALIDCALL;
    if (m_dxvkSurf) {
        dxvk_bridge::SurfaceDesc d;
        HRESULT hr = dxvk_bridge::Surf_GetDesc(m_dxvkSurf, &d);
        if (hr >= 0) { CopySurfDesc(d, pDesc); return TOGL_S_OK; }
        return hr;
    }
    *pDesc = m_desc;
    return TOGL_S_OK;
}

IDirect3DBaseTexture9::~IDirect3DBaseTexture9() {
    if (m_device) m_device->OnReleaseTexture(this);
    if (m_dxvkTex) { dxvk_bridge::ReleaseObj(m_dxvkTex); m_dxvkTex = nullptr; }
}
_D3DRESOURCETYPE IDirect3DBaseTexture9::GetType() {
    return m_dxvkTex ? (_D3DRESOURCETYPE)dxvk_bridge::BaseTex_GetType(m_dxvkTex) : m_restype;
}
DWORD IDirect3DBaseTexture9::GetLevelCount() {
    return m_dxvkTex ? dxvk_bridge::BaseTex_GetLevelCount(m_dxvkTex) : 0;
}
HRESULT IDirect3DBaseTexture9::GetLevelDesc(UINT Level, _D3DSURFACE_DESC* pDesc) {
    if (!m_dxvkTex || !pDesc) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::SurfaceDesc d;
    HRESULT hr = (m_restype == TOGL_D3DRTYPE_CUBETEXTURE)
        ? dxvk_bridge::Cube_GetLevelDesc(m_dxvkTex, Level, &d)
        : dxvk_bridge::Tex_GetLevelDesc(m_dxvkTex, Level, &d);
    if (hr >= 0) CopySurfDesc(d, pDesc);
    return hr;
}

IDirect3DTexture9::~IDirect3DTexture9() {}
HRESULT IDirect3DTexture9::LockRect(UINT Level, _D3DLOCKED_RECT* pLockedRect, const _RECT* pRect, DWORD Flags) {
    if (!m_dxvkTex || !pLockedRect) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Tex_LockRect(m_dxvkTex, Level, &pLockedRect->Pitch, &pLockedRect->pBits, reinterpret_cast<const dxvk_bridge::Rect*>(pRect), Flags);
}
HRESULT IDirect3DTexture9::UnlockRect(UINT Level) {
    return m_dxvkTex ? dxvk_bridge::Tex_UnlockRect(m_dxvkTex, Level) : TOGL_D3DERR_INVALIDCALL;
}
HRESULT IDirect3DTexture9::GetSurfaceLevel(UINT Level, IDirect3DSurface9** ppSurfaceLevel) {
    if (!m_dxvkTex || !ppSurfaceLevel) return TOGL_D3DERR_INVALIDCALL;
    *ppSurfaceLevel = nullptr;
    void* surf = nullptr;
    HRESULT hr = dxvk_bridge::Tex_GetSurfaceLevel(m_dxvkTex, Level, &surf);
    if (hr < 0 || !surf) return hr;
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->m_device = m_device;
    s->m_dxvkSurf = surf;
    s->m_mip = (int)Level;
    dxvk_bridge::SurfaceDesc d;
    if (dxvk_bridge::Surf_GetDesc(surf, &d) >= 0) CopySurfDesc(d, &s->m_desc);
    *ppSurfaceLevel = s;
    return TOGL_S_OK;
}

IDirect3DCubeTexture9::~IDirect3DCubeTexture9() {}
HRESULT IDirect3DCubeTexture9::GetCubeMapSurface(_D3DCUBEMAP_FACES FaceType, UINT Level, IDirect3DSurface9** ppCubeMapSurface) {
    if (!m_dxvkTex || !ppCubeMapSurface) return TOGL_D3DERR_INVALIDCALL;
    *ppCubeMapSurface = nullptr;
    void* surf = nullptr;
    HRESULT hr = dxvk_bridge::Cube_GetCubeMapSurface(m_dxvkTex, (uint32_t)FaceType, Level, &surf);
    if (hr < 0 || !surf) return hr;
    IDirect3DSurface9* s = new IDirect3DSurface9();
    s->m_device = m_device;
    s->m_dxvkSurf = surf;
    s->m_face = (int)FaceType;
    s->m_mip = (int)Level;
    dxvk_bridge::SurfaceDesc d;
    if (dxvk_bridge::Surf_GetDesc(surf, &d) >= 0) CopySurfDesc(d, &s->m_desc);
    *ppCubeMapSurface = s;
    return TOGL_S_OK;
}
HRESULT IDirect3DCubeTexture9::GetLevelDesc(UINT Level, _D3DSURFACE_DESC* pDesc) {
    if (!m_dxvkTex || !pDesc) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::SurfaceDesc d;
    HRESULT hr = dxvk_bridge::Cube_GetLevelDesc(m_dxvkTex, Level, &d);
    if (hr >= 0) CopySurfDesc(d, pDesc);
    return hr;
}

IDirect3DVolumeTexture9::~IDirect3DVolumeTexture9() {}
HRESULT IDirect3DVolumeTexture9::LockBox(UINT Level, _D3DLOCKED_BOX* pLockedVolume, const _D3DBOX* pBox, DWORD Flags) {
    if (!m_dxvkTex || !pLockedVolume) return TOGL_D3DERR_INVALIDCALL;
    return dxvk_bridge::Vol_LockBox(m_dxvkTex, Level, &pLockedVolume->RowPitch, &pLockedVolume->SlicePitch, &pLockedVolume->pBits, reinterpret_cast<const dxvk_bridge::Box*>(pBox), Flags);
}
HRESULT IDirect3DVolumeTexture9::UnlockBox(UINT Level) {
    return m_dxvkTex ? dxvk_bridge::Vol_UnlockBox(m_dxvkTex, Level) : TOGL_D3DERR_INVALIDCALL;
}
HRESULT IDirect3DVolumeTexture9::GetLevelDesc(UINT Level, _D3DVOLUME_DESC* pDesc) {
    if (!m_dxvkTex || !pDesc) return TOGL_D3DERR_INVALIDCALL;
    dxvk_bridge::VolumeDesc d;
    HRESULT hr = dxvk_bridge::Vol_GetLevelDesc(m_dxvkTex, Level, &d);
    if (hr >= 0) CopyVolDesc(d, pDesc);
    return hr;
}

IDirect3DVertexDeclaration9::~IDirect3DVertexDeclaration9() {
    if (m_device) m_device->OnReleaseDecl(this);
    if (m_dxvkDecl) { dxvk_bridge::ReleaseObj(m_dxvkDecl); m_dxvkDecl = nullptr; }
}

IDirect3DQuery9::~IDirect3DQuery9() {
    if (m_dxvkQuery) { dxvk_bridge::ReleaseObj(m_dxvkQuery); m_dxvkQuery = nullptr; }
}
HRESULT IDirect3DQuery9::Issue(DWORD dwIssueFlags) {
    return m_dxvkQuery ? dxvk_bridge::Query_Issue(m_dxvkQuery, dwIssueFlags) : TOGL_D3DERR_INVALIDCALL;
}
HRESULT IDirect3DQuery9::GetData(void* pData, DWORD dwSize, DWORD dwGetDataFlags) {
    return m_dxvkQuery ? dxvk_bridge::Query_GetData(m_dxvkQuery, pData, dwSize, dwGetDataFlags) : TOGL_D3DERR_INVALIDCALL;
}

IDirect3DVertexBuffer9::~IDirect3DVertexBuffer9() {
    if (m_device) m_device->OnReleaseVB(this);
    if (m_dxvkVB) { dxvk_bridge::ReleaseObj(m_dxvkVB); m_dxvkVB = nullptr; }
}
HRESULT IDirect3DVertexBuffer9::Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) {
    if (!m_dxvkVB || !ppbData) return TOGL_D3DERR_INVALIDCALL;
    HRESULT hr = dxvk_bridge::VB_Lock(m_dxvkVB, OffsetToLock, SizeToLock, ppbData, Flags);
    m_lockedPtr = (hr >= 0) ? *ppbData : nullptr;
    return hr;
}
HRESULT IDirect3DVertexBuffer9::Unlock() {
    m_lockedPtr = nullptr;
    return m_dxvkVB ? dxvk_bridge::VB_Unlock(m_dxvkVB) : TOGL_D3DERR_INVALIDCALL;
}
void IDirect3DVertexBuffer9::UnlockActualSize(UINT nActualSize, const void* pActualData) {
    if (pActualData && m_lockedPtr && pActualData != m_lockedPtr && nActualSize > 0) {
        memcpy(m_lockedPtr, pActualData, nActualSize);
    }
    Unlock();
}

IDirect3DIndexBuffer9::~IDirect3DIndexBuffer9() {
    if (m_device) m_device->OnReleaseIB(this);
    if (m_dxvkIB) { dxvk_bridge::ReleaseObj(m_dxvkIB); m_dxvkIB = nullptr; }
}
HRESULT IDirect3DIndexBuffer9::Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) {
    if (!m_dxvkIB || !ppbData) return TOGL_D3DERR_INVALIDCALL;
    HRESULT hr = dxvk_bridge::IB_Lock(m_dxvkIB, OffsetToLock, SizeToLock, ppbData, Flags);
    m_lockedPtr = (hr >= 0) ? *ppbData : nullptr;
    return hr;
}
HRESULT IDirect3DIndexBuffer9::Unlock() {
    m_lockedPtr = nullptr;
    return m_dxvkIB ? dxvk_bridge::IB_Unlock(m_dxvkIB) : TOGL_D3DERR_INVALIDCALL;
}
void IDirect3DIndexBuffer9::UnlockActualSize(UINT nActualSize, const void* pActualData) {
    if (pActualData && m_lockedPtr && pActualData != m_lockedPtr && nActualSize > 0) {
        memcpy(m_lockedPtr, pActualData, nActualSize);
    }
    Unlock();
}

IDirect3DPixelShader9::~IDirect3DPixelShader9() {
    if (m_device) m_device->OnReleasePS(this);
    if (m_dxvkPS) { dxvk_bridge::ReleaseObj(m_dxvkPS); m_dxvkPS = nullptr; }
}

IDirect3DVertexShader9::~IDirect3DVertexShader9() {
    if (m_device) m_device->OnReleaseVS(this);
    if (m_dxvkVS) { dxvk_bridge::ReleaseObj(m_dxvkVS); m_dxvkVS = nullptr; }
}

// ============================================================================
// D3DX9 Math & MatrixStack & ID3DXBuffer (exact Valve ToGL ABI)
// ============================================================================

struct TOGL_EXPORT D3DXVECTOR2 {
    float x, y;
    operator FLOAT*();
};
D3DXVECTOR2::operator FLOAT*() { return &x; }

struct TOGL_EXPORT D3DXVECTOR3 : public _D3DVECTOR {
    D3DXVECTOR3() {}
    D3DXVECTOR3(float a, float b, float c);
    operator FLOAT*();
};
D3DXVECTOR3::D3DXVECTOR3(float a, float b, float c) { x = a; y = b; z = c; }
D3DXVECTOR3::operator FLOAT*() { return &x; }

struct TOGL_EXPORT D3DXVECTOR4 {
    float x, y, z, w;
    D3DXVECTOR4() {}
    D3DXVECTOR4(float a, float b, float c, float d);
};
D3DXVECTOR4::D3DXVECTOR4(float a, float b, float c, float d) { x = a; y = b; z = c; w = d; }

struct TOGL_EXPORT D3DXPLANE {
    float a, b, c, d;
    float& operator[](int i);
    bool operator!=(const D3DXPLANE& o);
    operator float*();
};
float& D3DXPLANE::operator[](int i) { return (&a)[i]; }
bool D3DXPLANE::operator!=(const D3DXPLANE& o) { return a != o.a || b != o.b || c != o.c || d != o.d; }
D3DXPLANE::operator float*() { return &a; }

struct TOGL_EXPORT D3DXMATRIX : public _D3DMATRIX {
    D3DXMATRIX operator*(const D3DXMATRIX& o) const;
    operator FLOAT*();
    float& operator()(int row, int col);
};

extern "C" {

TOGL_EXPORT D3DXMATRIX* D3DXMatrixMultiply(D3DXMATRIX* pOut, const D3DXMATRIX* pM1, const D3DXMATRIX* pM2) {
    D3DXMATRIX tmp;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            tmp.m[i][j] = pM1->m[i][0] * pM2->m[0][j] + pM1->m[i][1] * pM2->m[1][j]
                        + pM1->m[i][2] * pM2->m[2][j] + pM1->m[i][3] * pM2->m[3][j];
    *pOut = tmp;
    return pOut;
}

TOGL_EXPORT void D3DXMatrixIdentity(D3DXMATRIX* mat) {
    memset(mat, 0, sizeof(*mat));
    mat->m[0][0] = mat->m[1][1] = mat->m[2][2] = mat->m[3][3] = 1.0f;
}

TOGL_EXPORT D3DXMATRIX* D3DXMatrixTranslation(D3DXMATRIX* pOut, FLOAT x, FLOAT y, FLOAT z) {
    D3DXMatrixIdentity(pOut);
    pOut->m[3][0] = x; pOut->m[3][1] = y; pOut->m[3][2] = z;
    return pOut;
}

TOGL_EXPORT D3DXMATRIX* D3DXMatrixTranspose(D3DXMATRIX* pOut, const D3DXMATRIX* pM) {
    D3DXMATRIX tmp;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            tmp.m[i][j] = pM->m[j][i];
    *pOut = tmp;
    return pOut;
}

TOGL_EXPORT D3DXMATRIX* D3DXMatrixInverse(D3DXMATRIX* pOut, FLOAT* pDet, const D3DXMATRIX* pM) {
    const float* m = &pM->m[0][0];
    float inv[16];
    inv[0]  =  m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4]  = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8]  =  m[4]*m[9]*m[15]  - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14]  + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1]  = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5]  =  m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9]  = -m[0]*m[9]*m[15]  + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] =  m[0]*m[9]*m[14]  - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2]  =  m[1]*m[6]*m[15]  - m[1]*m[7]*m[14]  - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7]  - m[13]*m[3]*m[6];
    inv[6]  = -m[0]*m[6]*m[15]  + m[0]*m[7]*m[14]  + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7]  + m[12]*m[3]*m[6];
    inv[10] =  m[0]*m[5]*m[15]  - m[0]*m[7]*m[13]  - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7]  - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14]  + m[0]*m[6]*m[13]  + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6]  + m[12]*m[2]*m[5];
    inv[3]  = -m[1]*m[6]*m[11]  + m[1]*m[7]*m[10]  + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7]   + m[9]*m[3]*m[6];
    inv[7]  =  m[0]*m[6]*m[11]  - m[0]*m[7]*m[10]  - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7]   - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11]  + m[0]*m[7]*m[9]   + m[4]*m[1]*m[11] - m[4]*m[3]*m[9]  - m[8]*m[1]*m[7]   + m[8]*m[3]*m[5];
    inv[15] =  m[0]*m[5]*m[10]  - m[0]*m[6]*m[9]   - m[4]*m[1]*m[10] + m[4]*m[2]*m[9]  + m[8]*m[1]*m[6]   - m[8]*m[2]*m[5];
    float det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (pDet) *pDet = det;
    if (fabsf(det) < 1e-20f) return nullptr;
    float idet = 1.0f / det;
    float* out = &pOut->m[0][0];
    for (int i = 0; i < 16; ++i) out[i] = inv[i] * idet;
    return pOut;
}

TOGL_EXPORT D3DXMATRIX* D3DXMatrixOrthoOffCenterRH(D3DXMATRIX* pOut, FLOAT l, FLOAT r, FLOAT b, FLOAT t, FLOAT zn, FLOAT zf) {
    memset(pOut, 0, sizeof(*pOut));
    pOut->m[0][0] = 2.0f / (r - l);
    pOut->m[1][1] = 2.0f / (t - b);
    pOut->m[2][2] = 1.0f / (zn - zf);
    pOut->m[3][0] = (l + r) / (l - r);
    pOut->m[3][1] = (t + b) / (b - t);
    pOut->m[3][2] = zn / (zn - zf);
    pOut->m[3][3] = 1.0f;
    return pOut;
}

TOGL_EXPORT D3DXMATRIX* D3DXMatrixPerspectiveRH(D3DXMATRIX* pOut, FLOAT w, FLOAT h, FLOAT zn, FLOAT zf) {
    memset(pOut, 0, sizeof(*pOut));
    pOut->m[0][0] = 2.0f * zn / w;
    pOut->m[1][1] = 2.0f * zn / h;
    pOut->m[2][2] = zf / (zn - zf);
    pOut->m[2][3] = -1.0f;
    pOut->m[3][2] = zn * zf / (zn - zf);
    return pOut;
}

TOGL_EXPORT D3DXMATRIX* D3DXMatrixPerspectiveOffCenterRH(D3DXMATRIX* pOut, FLOAT l, FLOAT r, FLOAT b, FLOAT t, FLOAT zn, FLOAT zf) {
    memset(pOut, 0, sizeof(*pOut));
    pOut->m[0][0] = 2.0f * zn / (r - l);
    pOut->m[1][1] = 2.0f * zn / (t - b);
    pOut->m[2][0] = (l + r) / (r - l);
    pOut->m[2][1] = (t + b) / (t - b);
    pOut->m[2][2] = zf / (zn - zf);
    pOut->m[2][3] = -1.0f;
    pOut->m[3][2] = zn * zf / (zn - zf);
    return pOut;
}

TOGL_EXPORT D3DXVECTOR3* D3DXVec3TransformCoord(D3DXVECTOR3* pOut, const D3DXVECTOR3* pV, const D3DXMATRIX* pM) {
    float x = pV->x, y = pV->y, z = pV->z;
    float wp = pM->m[3][0]*x + pM->m[3][1]*y + pM->m[3][2]*z + pM->m[3][3];
    if (wp == 0.0f) wp = 1.0f;
    pOut->x = (pM->m[0][0]*x + pM->m[0][1]*y + pM->m[0][2]*z) / wp;
    pOut->y = (pM->m[1][0]*x + pM->m[1][1]*y + pM->m[1][2]*z) / wp;
    pOut->z = (pM->m[2][0]*x + pM->m[2][1]*y + pM->m[2][2]*z) / wp;
    return pOut;
}

TOGL_EXPORT D3DXVECTOR4* D3DXVec4Transform(D3DXVECTOR4* pOut, const D3DXVECTOR4* pV, const D3DXMATRIX* pM) {
    float x = pV->x, y = pV->y, z = pV->z, w = pV->w;
    // Matches ToGL's Vector4DMultiplyTranspose(VMatrix, vIn, vOut)
    pOut->x = pM->m[0][0]*x + pM->m[1][0]*y + pM->m[2][0]*z + pM->m[3][0]*w;
    pOut->y = pM->m[0][1]*x + pM->m[1][1]*y + pM->m[2][1]*z + pM->m[3][1]*w;
    pOut->z = pM->m[0][2]*x + pM->m[1][2]*y + pM->m[2][2]*z + pM->m[3][2]*w;
    pOut->w = pM->m[0][3]*x + pM->m[1][3]*y + pM->m[2][3]*z + pM->m[3][3]*w;
    return pOut;
}

TOGL_EXPORT D3DXVECTOR4* D3DXVec4Normalize(D3DXVECTOR4* pOut, const D3DXVECTOR4* pV) {
    float len = sqrtf(pV->x*pV->x + pV->y*pV->y + pV->z*pV->z + pV->w*pV->w);
    if (len > 1e-10f) {
        pOut->x = pV->x / len; pOut->y = pV->y / len; pOut->z = pV->z / len; pOut->w = pV->w / len;
    } else {
        pOut->x = pOut->y = pOut->z = pOut->w = 0.0f;
    }
    return pOut;
}

TOGL_EXPORT D3DXPLANE* D3DXPlaneNormalize(D3DXPLANE* pOut, const D3DXPLANE* pP) {
    float len = sqrtf(pP->a*pP->a + pP->b*pP->b + pP->c*pP->c);
    if (len > 1e-10f) {
        pOut->a = pP->a / len; pOut->b = pP->b / len; pOut->c = pP->c / len; pOut->d = pP->d / len;
    } else {
        pOut->a = 0.0f; pOut->b = 0.0f; pOut->c = 1.0f; pOut->d = 0.0f;
    }
    return pOut;
}

TOGL_EXPORT D3DXPLANE* D3DXPlaneTransform(D3DXPLANE* pOut, const D3DXPLANE* pP, const D3DXMATRIX* pM) {
    float a = pP->a, b = pP->b, c = pP->c, d = pP->d;
    pOut->a = pM->m[0][0]*a + pM->m[1][0]*b + pM->m[2][0]*c + pM->m[3][0]*d;
    pOut->b = pM->m[0][1]*a + pM->m[1][1]*b + pM->m[2][1]*c + pM->m[3][1]*d;
    pOut->c = pM->m[0][2]*a + pM->m[1][2]*b + pM->m[2][2]*c + pM->m[3][2]*d;
    pOut->d = pM->m[0][3]*a + pM->m[1][3]*b + pM->m[2][3]*c + pM->m[3][3]*d;
    return pOut;
}

} // extern "C"

D3DXMATRIX D3DXMATRIX::operator*(const D3DXMATRIX& o) const {
    D3DXMATRIX r;
    D3DXMatrixMultiply(&r, this, &o);
    return r;
}
D3DXMATRIX::operator FLOAT*() { return &m[0][0]; }
float& D3DXMATRIX::operator()(int row, int col) { return m[row][col]; }

struct TOGL_EXPORT ID3DXBuffer : public IUnknown {
    void* m_ptr;
    DWORD m_size;
    ID3DXBuffer() : m_ptr(nullptr), m_size(0) {}
    virtual ~ID3DXBuffer() { free(m_ptr); }
    void* GetBufferPointer();
    DWORD GetBufferSize();
};
void* ID3DXBuffer::GetBufferPointer() { return m_ptr; }
DWORD ID3DXBuffer::GetBufferSize() { return m_size; }

struct TOGL_EXPORT ID3DXMatrixStack {
    int m_refcount[2];
    bool m_mark;
    std::vector<D3DXMATRIX> m_stack;

    ID3DXMatrixStack() {
        m_refcount[0] = 1; m_refcount[1] = 0; m_mark = false;
        D3DXMATRIX id; D3DXMatrixIdentity(&id);
        m_stack.push_back(id);
    }
    ULONG Release(int which, char*);
    D3DXMATRIX* GetTop();
    void Push();
    void Pop();
    void LoadIdentity();
    void LoadMatrix(const D3DXMATRIX* pMat);
    void MultMatrix(const D3DXMATRIX* pMat);
    void MultMatrixLocal(const D3DXMATRIX* pMat);
    HRESULT ScaleLocal(FLOAT x, FLOAT y, FLOAT z);
    HRESULT RotateAxisLocal(const D3DXVECTOR3* pV, FLOAT Angle);
    HRESULT TranslateLocal(FLOAT x, FLOAT y, FLOAT z);
};

ULONG ID3DXMatrixStack::Release(int which, char*) {
    m_refcount[which]--;
    if (!m_refcount[0] && !m_refcount[1]) { delete this; return 0; }
    return (ULONG)m_refcount[0];
}
D3DXMATRIX* ID3DXMatrixStack::GetTop() { return &m_stack.back(); }
void ID3DXMatrixStack::Push() { D3DXMATRIX top = m_stack.back(); m_stack.push_back(top); }
void ID3DXMatrixStack::Pop() { if (m_stack.size() > 1) m_stack.pop_back(); }
void ID3DXMatrixStack::LoadIdentity() { D3DXMatrixIdentity(&m_stack.back()); }
void ID3DXMatrixStack::LoadMatrix(const D3DXMATRIX* pMat) { if (pMat) m_stack.back() = *pMat; }
void ID3DXMatrixStack::MultMatrix(const D3DXMATRIX* pMat) {
    if (pMat) D3DXMatrixMultiply(&m_stack.back(), &m_stack.back(), pMat);
}
void ID3DXMatrixStack::MultMatrixLocal(const D3DXMATRIX* pMat) {
    if (pMat) D3DXMatrixMultiply(&m_stack.back(), pMat, &m_stack.back());
}
HRESULT ID3DXMatrixStack::ScaleLocal(FLOAT x, FLOAT y, FLOAT z) {
    D3DXMATRIX s; D3DXMatrixIdentity(&s); s.m[0][0] = x; s.m[1][1] = y; s.m[2][2] = z;
    MultMatrixLocal(&s);
    return TOGL_S_OK;
}
HRESULT ID3DXMatrixStack::RotateAxisLocal(const D3DXVECTOR3* pV, FLOAT Angle) {
    if (!pV) return TOGL_D3DERR_INVALIDCALL;
    float len = sqrtf(pV->x*pV->x + pV->y*pV->y + pV->z*pV->z);
    if (len < 1e-8f) return TOGL_S_OK;
    float x = pV->x / len, y = pV->y / len, z = pV->z / len;
    float c = cosf(Angle), s = sinf(Angle), t = 1.0f - c;
    D3DXMATRIX r; D3DXMatrixIdentity(&r);
    r.m[0][0] = t*x*x + c;     r.m[0][1] = t*x*y + s*z; r.m[0][2] = t*x*z - s*y;
    r.m[1][0] = t*x*y - s*z;   r.m[1][1] = t*y*y + c;   r.m[1][2] = t*y*z + s*x;
    r.m[2][0] = t*x*z + s*y;   r.m[2][1] = t*y*z - s*x; r.m[2][2] = t*z*z + c;
    MultMatrixLocal(&r);
    return TOGL_S_OK;
}
HRESULT ID3DXMatrixStack::TranslateLocal(FLOAT x, FLOAT y, FLOAT z) {
    D3DXMATRIX tr; D3DXMatrixTranslation(&tr, x, y, z);
    MultMatrixLocal(&tr);
    return TOGL_S_OK;
}

extern "C" {

TOGL_EXPORT HRESULT D3DXCreateMatrixStack(DWORD, ID3DXMatrixStack** ppStack) {
    if (!ppStack) return TOGL_D3DERR_INVALIDCALL;
    *ppStack = new ID3DXMatrixStack();
    return TOGL_S_OK;
}

TOGL_EXPORT HRESULT D3DXCompileShader(LPCSTR, UINT, const void*, void*, LPCSTR, LPCSTR, DWORD, ID3DXBuffer**, ID3DXBuffer**, void**) {
    return TOGL_E_FAIL;
}

} // extern "C"
