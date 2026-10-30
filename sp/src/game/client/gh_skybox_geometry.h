#ifndef GH_SKYBOX_GEOMETRY_H
#define GH_SKYBOX_GEOMETRY_H
// The pure half of gh_show_skybox (gh_skybox_view.cpp): which faces of a VBSP file are skybox tool
// faces, and for each one its polygon in the engine's own vertex order, moved a little off its plane,
// with Hammer's texture coordinates; plus how the renderer cuts the kept faces into mesh batches.
// No Source headers, no heap, no CRT beyond memcpy/memset: the caller reads the lumps and owns the
// output arrays, whose capacities bound everything written. Every index taken from the file is range
// checked and every number read from it is checked for being finite, so a broken or hostile .bsp only
// loses faces. Tested by tools/saveload_lab/skybox_geometry_tests.cpp.
#include <string.h>

namespace GhSky {

// --- public/bspfile.h facts (gh_skybox_view.cpp asserts every one against the SDK's structs) -------
enum {
    kIdent = ('P' << 24) | ('S' << 16) | ('B' << 8) | 'V',   // IDBSPHEADER, "VBSP"
    kMinVersion = 19, kMaxVersion = 20,                      // MINBSPVERSION, BSPVERSION
    kLumpCount = 64,                                         // HEADER_LUMPS
    kHeaderBytes = 4 + 4 + kLumpCount * 16 + 4,              // sizeof(dheader_t)
    kLumpPlanes = 1, kLumpTexdata = 2, kLumpVertexes = 3, kLumpTexinfo = 6, kLumpFaces = 7,
    kLumpEdges = 12, kLumpSurfedges = 13, kLumpTexdataStringData = 43, kLumpTexdataStringTable = 44,
    kLumpFacesHdr = 58,     // the same faces with HDR lighting; read only when LUMP_FACES is empty
    kPlaneBytes = 20,      // dplane_t: normal[3] @0, dist, type
    kTexdataBytes = 32,     // dtexdata_t: reflectivity, nameStringTableID @12, width @16, height @20, view size
    kVertexBytes = 12,      // dvertex_t: point[3]
    kTexinfoBytes = 72,     // texinfo_t: textureVecsTexelsPerWorldUnits[2][4] @0, lightmapVecs, flags @64, texdata @68
    kFaceBytes = 56,        // dface_t: planenum (u16) @0, side @2, firstedge @4, numedges (s16) @8, texinfo (s16) @10
    kEdgeBytes = 4,         // dedge_t: v[2] (u16)
    kSurfedgeBytes = 4,     // int: an edge, negative = walked backwards
    kStringTableBytes = 4,  // int: offset into the string data
    kTexdataNameOfs = 12, kTexdataWidthOfs = 16, kTexdataHeightOfs = 20,
    kTexinfoFlagsOfs = 64, kTexinfoTexdataOfs = 68,
    kFaceSideOfs = 2, kFaceFirstedgeOfs = 4, kFaceNumedgesOfs = 8, kFaceTexinfoOfs = 10,
    kSurfSky2D = 0x0002, kSurfSky = 0x0004                    // bspflags.h SURF_SKY2D, SURF_SKY
};

// --- what this view keeps -----------------------------------------------------------------------
enum {
    kMaxFaces = 32768,              // faces kept per map (a BSP holds at most 65536 of all kinds)
    kMaxVertices = 196608,          // vertices kept per map: with the faces, about 5 MiB at most
    kMaxFaceVertices = 256,         // one face's polygon; more is a broken file
    kMinBatchVertices = kMaxFaceVertices,             // a batch at least this big takes any face
    kMinBatchIndices = 3 * (kMaxFaceVertices - 2),
    kMaxLumpBytes = 16 * 1024 * 1024,                 // a geometry lump bigger than this is no map's
    kMaxNameChars = 256,            // material names are cut here
    kFallbackTextureSize = 128      // texels per texture repeat when the texdata has no usable size
};
// How far each face is drawn in front of its own plane, toward the side it is seen from (the inside of
// the map): enough to keep it off anything else that lies in that plane (gh_skybox_view.cpp says why).
static const float kNormalOffset = 0.5f;
// No map reaches this (MAX_COORD_INTEGER is 16384); a face beyond it is dropped as broken.
static const float kMaxCoord = 32768.0f;

enum { kNotSky = -1, kSkybox = 0, kSkybox2D = 1, kCategoryCount = 2 };

// --- input and output ----------------------------------------------------------------------------
struct Lump { int offset; int length; int uncompressed; };   // uncompressed: lump_t.fourCC, nonzero = LZMA
struct Header { int version; Lump lumps[kLumpCount]; };
struct Span { const unsigned char* data; int length; };
struct Lumps { Span planes, texdata, vertexes, texinfo, faces, edges, surfedges, stringData, stringTable; };

struct Vertex { float pos[3]; float uv[2]; };
// vertexCount vertices from firstVertex, a convex polygon drawn as the fan (0, j, j + 1).
struct Face { int firstVertex; int vertexCount; int category; float mins[3]; float maxs[3]; };
struct Stats {
    int skyFaces;       // sky faces in the file
    int faces;          // kept
    int vertices;       // kept
    int triangles;      // kept: vertexCount - 2 per face
    int malformed;      // sky faces dropped as broken
    int overCap;        // sky faces dropped because the arrays were full
    int perCategory[kCategoryCount];
    float mins[3], maxs[3];   // around everything kept (zero when nothing is)
};

// --- reading -------------------------------------------------------------------------------------
inline int ReadI32(const unsigned char* p) { int v; memcpy(&v, p, 4); return v; }
inline int ReadU16(const unsigned char* p) { unsigned short v; memcpy(&v, p, 2); return v; }
inline int ReadI16(const unsigned char* p) { short v; memcpy(&v, p, 2); return v; }
inline float ReadF32(const unsigned char* p) { float v; memcpy(&v, p, 4); return v; }
// By the bits, so /fp:fast cannot fold it away: false for NaN and both infinities.
inline bool Finite(float f) { unsigned int u; memcpy(&u, &f, 4); return (u & 0x7F800000u) != 0x7F800000u; }
inline int Records(const Span& s, int recordBytes) { return s.data && s.length > 0 ? s.length / recordBytes : 0; }

inline char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c; }
inline bool ContainsNoCase(const char* text, const char* part) {
    for (; *text; ++text) {
        int i = 0;
        while (part[i] && LowerAscii(text[i]) == part[i]) ++i;
        if (!part[i]) return true;
    }
    return false;
}

// What a face is from its material name and texinfo flags: kSkybox, kSkybox2D or kNotSky. The rules
// and their order are the server-side view's that this replaces (gh_debug_visuals.cpp up to
// 2026-10-30), so the same faces are shown: a matching name decides, or hands over to the flags; the
// other tool textures stay out even when compiled as sky (tools/toolsskyfog).
inline int Classify(const char* name, int flags) {
    enum { kByFlags = -2 };
    static const struct { const char* part; int what; } rules[] = {
        { "tools/toolstrigger", kByFlags },
        { "playerclip", kByFlags },
        { "tools/toolsnodraw", kNotSky },
        { "tools/toolsnpcclip", kNotSky },
        { "tools/toolsclip", kByFlags },
        { "tools/toolsinvisible", kNotSky },   // and toolsinvisibleladder
        { "tools/toolsblockbullets", kNotSky },
        { "tools/toolsblocklight", kNotSky },
        { "tools/toolsblock_los", kNotSky },
        { "tools/toolsareaportal", kNotSky },
        { "tools/toolsoccluder", kNotSky },
        { "tools/toolsorigin", kNotSky },
        { "tools/toolshint", kNotSky },
        { "tools/toolsskip", kNotSky },
        { "tools/toolsskyfog", kNotSky },
        { "tools/toolsfog", kNotSky },
        { "tools/toolsskybox2d", kSkybox2D },
        { "tools/toolsskybox", kSkybox },
    };
    if (name && name[0]) {
        for (size_t i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i) {
            if (!ContainsNoCase(name, rules[i].part)) continue;
            if (rules[i].what != kByFlags) return rules[i].what;
            break;
        }
    }
    if (flags & kSurfSky2D) return kSkybox2D;
    if (flags & kSurfSky) return kSkybox;
    return kNotSky;
}

// The header of a VBSP file this engine loads: false for anything else.
inline bool ReadHeader(const unsigned char* bytes, int length, Header* out) {
    if (!bytes || !out || length < kHeaderBytes || ReadI32(bytes) != kIdent) return false;
    const int version = ReadI32(bytes + 4);
    if (version < kMinVersion || version > kMaxVersion) return false;
    out->version = version;
    for (int i = 0; i < kLumpCount; ++i) {
        const unsigned char* l = bytes + 8 + i * 16;   // fileofs, filelen, version, fourCC
        out->lumps[i].offset = ReadI32(l);
        out->lumps[i].length = ReadI32(l + 4);
        out->lumps[i].uncompressed = ReadI32(l + 12);
    }
    return true;
}

// Whether a lump can be read as it is: inside the file, not LZMA-packed, and not absurdly big.
inline bool LumpReadable(const Lump& lump, unsigned int fileSize) {
    if (lump.offset < 0 || lump.length < 0 || lump.uncompressed != 0 || lump.length > kMaxLumpBytes) return false;
    return (unsigned int)lump.offset <= fileSize && (unsigned int)lump.length <= fileSize - (unsigned int)lump.offset;
}

// One texinfo as this view needs it. The name is cut at kMaxNameChars - 1 and at the end of the string
// data (a name without its NUL there is still read); it is empty when any index on the way is bad.
// An index outside the texinfo lump gives an all-zero texinfo with the fallback size and no name.
struct Texinfo { float s[4], t[4]; int flags; float width, height; char name[kMaxNameChars]; };
inline void ReadTexinfo(const Lumps& in, int index, Texinfo* out) {
    memset(out, 0, sizeof(*out));
    out->width = out->height = (float)kFallbackTextureSize;
    if (index < 0 || index >= Records(in.texinfo, kTexinfoBytes)) return;
    const unsigned char* p = in.texinfo.data + index * kTexinfoBytes;
    for (int i = 0; i < 4; ++i) { out->s[i] = ReadF32(p + i * 4); out->t[i] = ReadF32(p + 16 + i * 4); }
    out->flags = ReadI32(p + kTexinfoFlagsOfs);
    const int td = ReadI32(p + kTexinfoTexdataOfs);
    if (td < 0 || td >= Records(in.texdata, kTexdataBytes)) return;
    const unsigned char* d = in.texdata.data + td * kTexdataBytes;
    const int w = ReadI32(d + kTexdataWidthOfs), h = ReadI32(d + kTexdataHeightOfs);
    if (w > 0 && w <= 65536) out->width = (float)w;
    if (h > 0 && h <= 65536) out->height = (float)h;
    const int nameId = ReadI32(d + kTexdataNameOfs);
    if (nameId < 0 || nameId >= Records(in.stringTable, kStringTableBytes)) return;
    const int ofs = ReadI32(in.stringTable.data + nameId * kStringTableBytes);
    if (ofs < 0 || !in.stringData.data || ofs >= in.stringData.length) return;
    int n = 0;
    while (n < kMaxNameChars - 1 && ofs + n < in.stringData.length && in.stringData.data[ofs + n]) {
        out->name[n] = (char)in.stringData.data[ofs + n];
        ++n;
    }
    out->name[n] = 0;
}

// The polygon of the face record at f: indices into the vertex lump in the engine's order (surfedge
// order, a negative surfedge walking its edge from v[1]; engine/modelloader.cpp Mod_LoadSurfedges) and
// the face's front normal (its plane's, flipped for side 1). Returns the vertex count, or 0 when
// anything about the face is broken: edge count, an index, the plane, or a point that is not finite or
// lies outside kMaxCoord.
inline int FacePolygon(const Lumps& in, const unsigned char* f, int* indices, float* normal) {
    const int numEdges = ReadI16(f + kFaceNumedgesOfs);
    const int first = ReadI32(f + kFaceFirstedgeOfs);
    const int numSurfedges = Records(in.surfedges, kSurfedgeBytes);
    if (numEdges < 3 || numEdges > kMaxFaceVertices) return 0;
    if (first < 0 || first > numSurfedges - numEdges) return 0;
    const int plane = ReadU16(f);
    if (plane >= Records(in.planes, kPlaneBytes)) return 0;
    const float sign = f[kFaceSideOfs] ? -1.0f : 1.0f;
    float len2 = 0.0f;
    for (int i = 0; i < 3; ++i) {
        normal[i] = sign * ReadF32(in.planes.data + plane * kPlaneBytes + i * 4);
        if (!Finite(normal[i])) return 0;
        len2 += normal[i] * normal[i];
    }
    if (len2 < 0.9f || len2 > 1.1f) return 0;
    const int numEdgeRecords = Records(in.edges, kEdgeBytes), numVertices = Records(in.vertexes, kVertexBytes);
    for (int e = 0; e < numEdges; ++e) {
        const int se = ReadI32(in.surfedges.data + (first + e) * kSurfedgeBytes);
        if (se < -2147483647) return 0;   // INT_MIN has no positive twin
        const int edge = se < 0 ? -se : se;
        if (edge >= numEdgeRecords) return 0;
        const int v = ReadU16(in.edges.data + edge * kEdgeBytes + (se < 0 ? 2 : 0));
        if (v >= numVertices) return 0;
        for (int i = 0; i < 3; ++i) {
            const float c = ReadF32(in.vertexes.data + v * kVertexBytes + i * 4);
            if (!Finite(c) || c > kMaxCoord || c < -kMaxCoord) return 0;
        }
        indices[e] = v;
    }
    return numEdges;
}

inline void Grow(float* mins, float* maxs, const float* p) {
    for (int i = 0; i < 3; ++i) {
        if (p[i] < mins[i]) mins[i] = p[i];
        if (p[i] > maxs[i]) maxs[i] = p[i];
    }
}

// Every sky face of the lumps, in file order, into vertices[maxVertices] / faces[maxFaces]. Once a face
// does not fit, it and every later sky face count as overCap, so the kept set is always the first ones.
// With vertices or faces NULL nothing is written and the stats are what the arrays would get: call it
// that way first to size the arrays exactly, then again to fill them. stats may be NULL.
inline void Build(const Lumps& in, Vertex* vertices, int maxVertices, Face* faces, int maxFaces, Stats* stats) {
    Stats st;
    memset(&st, 0, sizeof(st));
    const bool write = vertices && faces;
    const int numFaces = Records(in.faces, kFaceBytes), numTexinfo = Records(in.texinfo, kTexinfoBytes);
    Texinfo ti;
    memset(&ti, 0, sizeof(ti));
    int lastTexinfo = -1, category = kNotSky;
    bool texOk = false, full = false;
    int indices[kMaxFaceVertices];
    float normal[3] = { 0.0f, 0.0f, 0.0f };
    for (int i = 0; i < numFaces; ++i) {
        const unsigned char* f = in.faces.data + i * kFaceBytes;
        const int t = ReadI16(f + kFaceTexinfoOfs);
        if (t < 0 || t >= numTexinfo) continue;
        if (t != lastTexinfo) {
            lastTexinfo = t;
            ReadTexinfo(in, t, &ti);
            category = Classify(ti.name, ti.flags);
            texOk = true;
            for (int k = 0; k < 4; ++k) texOk = texOk && Finite(ti.s[k]) && Finite(ti.t[k]);
        }
        if (category == kNotSky) continue;
        ++st.skyFaces;
        const int n = texOk ? FacePolygon(in, f, indices, normal) : 0;
        if (!n) { ++st.malformed; continue; }
        if (full || st.faces >= maxFaces || n > maxVertices - st.vertices) { full = true; ++st.overCap; continue; }
        Face out;
        memset(&out, 0, sizeof(out));
        out.firstVertex = st.vertices;
        out.vertexCount = n;
        out.category = category;
        for (int k = 0; k < n; ++k) {
            const unsigned char* src = in.vertexes.data + indices[k] * kVertexBytes;
            const float p[3] = { ReadF32(src), ReadF32(src + 4), ReadF32(src + 8) };
            Vertex v;
            for (int c = 0; c < 3; ++c) v.pos[c] = p[c] + normal[c] * kNormalOffset;
            // Hammer's and the engine's mapping (engine/matsys_interface.cpp SurfComputeTextureCoordinate),
            // from the face's own plane, over the texdata size.
            v.uv[0] = (ti.s[0] * p[0] + ti.s[1] * p[1] + ti.s[2] * p[2] + ti.s[3]) / ti.width;
            v.uv[1] = (ti.t[0] * p[0] + ti.t[1] * p[1] + ti.t[2] * p[2] + ti.t[3]) / ti.height;
            if (!Finite(v.uv[0]) || !Finite(v.uv[1])) v.uv[0] = v.uv[1] = 0.0f;
            if (k == 0) {
                for (int c = 0; c < 3; ++c) out.mins[c] = out.maxs[c] = v.pos[c];
            } else {
                Grow(out.mins, out.maxs, v.pos);
            }
            if (write) vertices[st.vertices + k] = v;
        }
        if (st.faces == 0) {
            for (int c = 0; c < 3; ++c) { st.mins[c] = out.mins[c]; st.maxs[c] = out.maxs[c]; }
        } else {
            Grow(st.mins, st.maxs, out.mins);
            Grow(st.mins, st.maxs, out.maxs);
        }
        if (write) faces[st.faces] = out;
        ++st.faces;
        st.vertices += n;
        st.triangles += n - 2;
        ++st.perCategory[category];
    }
    if (stats) *stats = st;
}

// The renderer's next batch: from visible[start], how many of the listed faces fit one mesh of at most
// maxVertices vertices and maxIndices indices (a face of n vertices takes n and 3 (n - 2)). Returns the
// end (exclusive) and the batch's totals. end == start means the face at start never fits: stop there.
inline int NextBatch(const Face* faces, const int* visible, int count, int start, int maxVertices, int maxIndices,
                     int* outVertices, int* outIndices) {
    int nv = 0, ni = 0, end = start;
    for (; end < count; ++end) {
        const int n = faces[visible[end]].vertexCount;
        if (n > maxVertices - nv || 3 * (n - 2) > maxIndices - ni) break;
        nv += n;
        ni += 3 * (n - 2);
    }
    *outVertices = nv;
    *outIndices = ni;
    return end;
}

// What the draw loop calls: skips the faces from *start on that do not fit even an empty batch (moving
// *start past them and counting them in *skipped, which may be NULL), then returns NextBatch's end for
// the batch that starts at the new *start. When *start reaches count it returns count: the loop is done.
// Every call either returns end > *start or ends the list, so the loop always finishes, and one face
// too big for the mesh never costs the faces after it.
inline int NextDrawableBatch(const Face* faces, const int* visible, int count, int* start, int maxVertices,
                             int maxIndices, int* outVertices, int* outIndices, int* skipped) {
    for (;;) {
        if (*start >= count) {
            *outVertices = *outIndices = 0;
            return count;
        }
        const int end = NextBatch(faces, visible, count, *start, maxVertices, maxIndices, outVertices, outIndices);
        if (end > *start) return end;
        ++*start;
        if (skipped) ++*skipped;
    }
}

} // namespace GhSky

#endif // GH_SKYBOX_GEOMETRY_H
