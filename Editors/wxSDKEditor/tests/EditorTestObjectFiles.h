#ifndef XR_WX_SDK_EDITOR_TEST_OBJECT_FILES_H
#define XR_WX_SDK_EDITOR_TEST_OBJECT_FILES_H

// Writes minimal synthetic build-1935 style .object files for tests.  Only
// test fixtures in a temporary directory are produced; no historical asset is
// read or modified.  Layouts follow Editors/ECore/Editor/EditObjectIO.cpp and
// EditMeshIO.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace editor_test_objects
{
using Bytes = std::vector<unsigned char>;
struct Position { float x, y, z; };
struct Triangle { std::uint32_t a, b, c; };
struct Uv { float u, v; };
struct MeshSpec
{
    std::vector<Position> positions;
    std::vector<Triangle> triangles;
    // Optional: one UV per face corner (3 per triangle).  When set, the mesh
    // gets a real UV vertex map and one VMREF list per corner.
    std::vector<Uv> cornerUvs;
    // Optional: surface index per triangle (default: all surface 0).
    std::vector<std::uint32_t> faceSurface;
    // VMREF lists start with a weight-map entry before the UV entry.
    bool weightMapFirst = false;
    // When >= 0, corner 0 of this face references a VMREF list out of range.
    std::int32_t corruptVmrefFace = -1;
    // When non-empty, SFACE names this surface instead of the real ones.
    std::string unknownSurfaceName;
};
struct SurfaceSpec
{
    std::string name = "surface";
    std::string shader = "default";
    std::string compilerShader = "default";
    std::string gameMaterial = "materials\\default";
    std::string texture = "textures\\default";
    std::string vmap = "Texture";
    std::uint32_t flags = 0;
};

inline void U16(Bytes& out, std::uint16_t value)
{ out.push_back(value & 255); out.push_back(value >> 8); }
inline void U32(Bytes& out, std::uint32_t value)
{ for (int i = 0; i < 4; ++i) out.push_back((value >> (i * 8)) & 255); }
inline void F32(Bytes& out, float value)
{ std::uint32_t bits = 0; std::memcpy(&bits, &value, 4); U32(out, bits); }
inline void Z(Bytes& out, const char* value)
{ while (*value) out.push_back(*value++); out.push_back(0); }
inline void Z(Bytes& out, const std::string& value) { Z(out, value.c_str()); }
inline void Chunk(Bytes& out, std::uint32_t id, const Bytes& payload)
{ U32(out, id); U32(out, static_cast<std::uint32_t>(payload.size())); out.insert(out.end(), payload.begin(), payload.end()); }

// Payload of EOBJ_CHUNK_SURFACES3 (0x0907), SURFACES2 (0x0906) or the
// legacy SURFACES (0x0905).
inline Bytes BuildSurfaces(const std::vector<SurfaceSpec>& surfaces,
    std::uint32_t chunkId = 0x0907)
{
    Bytes payload;
    U32(payload, static_cast<std::uint32_t>(surfaces.size()));
    for (const SurfaceSpec& surface : surfaces)
    {
        Z(payload, surface.name);
        Z(payload, surface.shader);
        if (chunkId == 0x0905)
        {
            payload.push_back((surface.flags & 1u) ? 1 : 0);
            U32(payload, 0); U32(payload, 1);
            Z(payload, surface.texture); Z(payload, surface.vmap);
            continue;
        }
        Z(payload, surface.compilerShader);
        if (chunkId == 0x0907) Z(payload, surface.gameMaterial);
        Z(payload, surface.texture); Z(payload, surface.vmap);
        U32(payload, surface.flags); U32(payload, 0); U32(payload, 1);
    }
    return payload;
}

inline Bytes BuildObject(const std::vector<MeshSpec>& specs, bool skeletal = false,
    std::uint16_t meshVersion = 0x0011,
    const std::vector<SurfaceSpec>& surfaces = {SurfaceSpec{}},
    std::uint32_t surfaceChunk = 0x0907, std::uint32_t objectFlags = 0)
{
    Bytes body, payload;
    U16(payload, 0x0010); Chunk(body, 0x0900, payload); payload.clear();
    // EOBJ_CHUNK_FLAGS: eoDynamic for skeletal objects, plus objectFlags.
    U32(payload, (skeletal ? 1u : 0u) | objectFlags); Chunk(body, 0x0903, payload); payload.clear();
    U32(payload, 1); U32(payload, 0); Chunk(body, 0x0911, payload); payload.clear();
    Chunk(body, surfaceChunk, BuildSurfaces(surfaces, surfaceChunk));

    Bytes meshContainer;
    for (std::size_t meshIndex = 0; meshIndex < specs.size(); ++meshIndex)
    {
        const auto& spec = specs[meshIndex];
        const bool uvs = spec.cornerUvs.size() == spec.triangles.size() * 3 &&
            !spec.cornerUvs.empty();
        Bytes mesh, value;
        U16(value, meshVersion); Chunk(mesh, 0x1000, value); value.clear();
        Z(value, ("mesh" + std::to_string(meshIndex)).c_str());
        Chunk(mesh, 0x1001, value); value.clear();
        Position minimum{}, maximum{};
        if (!spec.positions.empty()) minimum = maximum = spec.positions.front();
        for (const auto& p : spec.positions)
        {
            minimum.x = (std::min)(minimum.x, p.x); minimum.y = (std::min)(minimum.y, p.y); minimum.z = (std::min)(minimum.z, p.z);
            maximum.x = (std::max)(maximum.x, p.x); maximum.y = (std::max)(maximum.y, p.y); maximum.z = (std::max)(maximum.z, p.z);
        }
        F32(value, minimum.x); F32(value, minimum.y); F32(value, minimum.z);
        F32(value, maximum.x); F32(value, maximum.y); F32(value, maximum.z);
        Chunk(mesh, 0x1004, value); value.clear();
        U32(value, static_cast<std::uint32_t>(spec.positions.size()));
        for (const auto& p : spec.positions) { F32(value, p.x); F32(value, p.y); F32(value, p.z); }
        for (std::size_t i = 0; i < spec.positions.size(); ++i) value.push_back(0);
        Chunk(mesh, 0x1005, value); value.clear();
        // Faces: st_FaceVert {pindex, vmref}; with UVs each corner owns one
        // VMREF list (index face*3+corner).
        U32(value, static_cast<std::uint32_t>(spec.triangles.size()));
        for (std::size_t f = 0; f < spec.triangles.size(); ++f)
        {
            const auto& face = spec.triangles[f];
            const std::uint32_t indices[3] = {face.a, face.b, face.c};
            for (std::uint32_t k = 0; k < 3; ++k)
            {
                U32(value, indices[k]);
                std::uint32_t vmref = uvs ? static_cast<std::uint32_t>(f * 3 + k) : 0u;
                if (spec.corruptVmrefFace == static_cast<std::int32_t>(f) && k == 0)
                    vmref = 0x7fffffffu;
                U32(value, vmref);
            }
        }
        Chunk(mesh, 0x1006, value); value.clear();
        if (uvs)
        {
            const std::uint32_t corners = static_cast<std::uint32_t>(spec.cornerUvs.size());
            const std::uint32_t uvMap = spec.weightMapFirst ? 1u : 0u;
            U32(value, corners);
            for (std::uint32_t c = 0; c < corners; ++c)
            {
                value.push_back(spec.weightMapFirst ? 2 : 1);
                if (spec.weightMapFirst) { U32(value, 0); U32(value, 0); }
                U32(value, uvMap); U32(value, c);
            }
        }
        else
        {
            U32(value, static_cast<std::uint32_t>(spec.positions.size()));
            for (std::size_t i = 0; i < spec.positions.size(); ++i) value.push_back(0);
        }
        Chunk(mesh, 0x1008, value); value.clear();
        std::map<std::uint32_t, std::vector<std::uint32_t>> bySurface;
        for (std::uint32_t f = 0; f < spec.triangles.size(); ++f)
            bySurface[spec.faceSurface.size() == spec.triangles.size() ? spec.faceSurface[f] : 0u].push_back(f);
        U16(value, static_cast<std::uint16_t>(bySurface.size()));
        for (const auto& entry : bySurface)
        {
            const std::string name = !spec.unknownSurfaceName.empty() ? spec.unknownSurfaceName :
                (entry.first < surfaces.size() ? surfaces[entry.first].name : std::string("surface"));
            Z(value, name);
            U32(value, static_cast<std::uint32_t>(entry.second.size()));
            for (std::uint32_t f : entry.second) U32(value, f);
        }
        Chunk(mesh, 0x1009, value); value.clear();
        // VMAPS_2: [weight map], UV map.
        const std::uint32_t maps = uvs && spec.weightMapFirst ? 2u : 1u;
        U32(value, maps);
        if (uvs && spec.weightMapFirst)
        {
            Z(value, "bone"); value.push_back(1); value.push_back(0); value.push_back(1);
            U32(value, 1); F32(value, 1.0f); U32(value, 0);
        }
        Z(value, "Texture"); value.push_back(2); value.push_back(0); value.push_back(0);
        if (uvs)
        {
            U32(value, static_cast<std::uint32_t>(spec.cornerUvs.size()));
            for (const Uv& uv : spec.cornerUvs) { F32(value, uv.u); F32(value, uv.v); }
            for (std::uint32_t i = 0; i < spec.cornerUvs.size(); ++i) U32(value, i);
        }
        else
        {
            U32(value, static_cast<std::uint32_t>(spec.positions.size()));
            for (std::size_t i = 0; i < spec.positions.size() * 2; ++i) F32(value, 0.0f);
            for (std::uint32_t i = 0; i < spec.positions.size(); ++i) U32(value, i);
        }
        Chunk(mesh, 0x1012, value);
        Bytes wrapper; Chunk(wrapper, static_cast<std::uint32_t>(meshIndex), mesh);
        meshContainer.insert(meshContainer.end(), wrapper.begin(), wrapper.end());
    }
    Chunk(body, 0x0910, meshContainer);
    if (skeletal) { Bytes bone; Chunk(body, 0x0921, bone); }
    Bytes file; Chunk(file, 0x7777, body); return file;
}

// Minimal 2D DDS: header plus the caller's payload for every mip.
inline Bytes BuildDds(std::uint32_t width, std::uint32_t height, const char* fourCC,
    std::uint32_t mipLevels, const Bytes& payload, std::uint32_t rgbBits = 0,
    std::uint32_t redMask = 0, std::uint32_t greenMask = 0, std::uint32_t blueMask = 0,
    std::uint32_t alphaMask = 0, std::uint32_t caps2 = 0)
{
    Bytes file;
    Z(file, "DDS "); file.pop_back();
    U32(file, 124);
    U32(file, 0x1007 | (mipLevels > 1 ? 0x20000u : 0u));
    U32(file, height); U32(file, width); U32(file, 0); U32(file, 0); U32(file, mipLevels);
    for (int i = 0; i < 11; ++i) U32(file, 0);
    U32(file, 32);
    if (fourCC)
    {
        U32(file, 0x4);
        for (int i = 0; i < 4; ++i) file.push_back(static_cast<unsigned char>(fourCC[i]));
        for (int i = 0; i < 5; ++i) U32(file, 0);
    }
    else
    {
        U32(file, 0x40 | (alphaMask ? 0x1u : 0u)); U32(file, 0);
        U32(file, rgbBits); U32(file, redMask); U32(file, greenMask); U32(file, blueMask);
        U32(file, alphaMask);
    }
    U32(file, 0x1000); U32(file, caps2); U32(file, 0); U32(file, 0); U32(file, 0);
    file.insert(file.end(), payload.begin(), payload.end());
    return file;
}

// --- synthetic shaders.xr (xr_3da/ResourceManager_Loader.cpp layout) -------
// Property records follow Editors/ECore/Engine/Properties.h.

inline void PropertyHeader(Bytes& out, std::uint32_t type, const char* name)
{ U32(out, type); Z(out, name); }
inline void Fixed64(Bytes& out, const char* value)
{
    const std::size_t length = std::strlen(value);
    for (std::size_t i = 0; i < 64; ++i) out.push_back(i < length ? value[i] : 0);
}
inline void IntegerProperty(Bytes& out, const char* name, std::int32_t value)
{
    PropertyHeader(out, 4, name);
    U32(out, static_cast<std::uint32_t>(value)); U32(out, 0); U32(out, 255);
}
inline void BoolProperty(Bytes& out, const char* name, bool value)
{ PropertyHeader(out, 6, name); U32(out, value ? 1u : 0u); }

// CBlender_DESC (176 bytes) plus the IBlender base properties
// (Blenders/Blender.cpp: General / Priority / Strict sorting / Base Texture /
// Name / Transform) followed by class-specific extras.
inline Bytes BlenderRecord(const char* classId, const char* name, const Bytes& extras,
    bool strictSorting = false, const char* baseTexture = "$base0",
    const char* baseTransform = "$null")
{
    Bytes out(176, 0);
    char padded[8];
    std::memset(padded, ' ', 8);
    std::memcpy(padded, classId, (std::min)(std::strlen(classId), std::size_t{8}));
    for (int i = 0; i < 8; ++i) out[7 - i] = static_cast<unsigned char>(padded[i]);
    std::memcpy(out.data() + 8, name, std::strlen(name));
    out[172] = 1;
    PropertyHeader(out, 0, "General");
    IntegerProperty(out, "Priority", 1);
    BoolProperty(out, "Strict sorting", strictSorting);
    PropertyHeader(out, 0, "Base Texture");
    PropertyHeader(out, 3, "Name"); Fixed64(out, baseTexture);
    PropertyHeader(out, 1, "Transform"); Fixed64(out, baseTransform);
    out.insert(out.end(), extras.begin(), extras.end());
    return out;
}

// CMatrix record of chunk 1: name, mode, tcm, scaleU, scaleV, rotate,
// scrollU, scrollV (WaveForm: u32 function, float arg[4]).
inline Bytes MatrixRecord(const char* name, std::uint32_t mode, std::uint32_t tcm,
    float scaleU, float scaleV, std::uint32_t scrollFunction = 0)
{
    Bytes out;
    Z(out, name); U32(out, mode); U32(out, tcm);
    const auto wave = [&out](std::uint32_t function, float a0, float a1)
    { U32(out, function); F32(out, a0); F32(out, a1); F32(out, 0.0f); F32(out, 1.0f); };
    wave(0, scaleU, 0.0f); wave(0, scaleV, 0.0f); wave(0, 0.0f, 0.0f);
    wave(scrollFunction, 0.0f, scrollFunction ? 0.1f : 0.0f); wave(0, 0.0f, 0.0f);
    return out;
}

inline Bytes ShaderLibraryFile(const std::vector<Bytes>& blenders, const Bytes& matrices = {})
{
    Bytes list, file;
    for (std::size_t i = 0; i < blenders.size(); ++i)
        Chunk(list, static_cast<std::uint32_t>(i), blenders[i]);
    Chunk(file, 0, Bytes{});
    Chunk(file, 1, matrices);
    Chunk(file, 2, list);
    return file;
}

// CBlender_Screen_SET properties after the base texture.
inline Bytes ScreenSetProperties(std::uint32_t blending, bool clamp, int alphaRef,
    bool zTest, bool zWrite, bool lighting)
{
    static const char* modes[10] = {"SET", "BLEND", "ADD", "MUL", "MUL_2X", "ALPHA-ADD",
        "MUL_2X (B^D)", "SET (2r)", "BLEND (2r)", "BLEND (4r)"};
    Bytes out;
    PropertyHeader(out, 7, "Blending"); U32(out, blending); U32(out, 10);
    for (std::uint32_t i = 0; i < 10; ++i) { U32(out, i); Fixed64(out, modes[i]); }
    BoolProperty(out, "Texture clamp", clamp);
    IntegerProperty(out, "Alpha ref", alphaRef);
    BoolProperty(out, "Z-test", zTest);
    BoolProperty(out, "Z-write", zWrite);
    BoolProperty(out, "Lighting", lighting);
    BoolProperty(out, "Fog", false);
    return out;
}

// Blender classes and properties as found for these names in a build-1935
// shaders.xr: default (LM), def_aref (LM_AREF, ref 33), def_trans (LM_AREF,
// ref 0, blend), flora\leaf_wave (D_TREE, blend), models\window (MODELEbB,
// blend), models\transparent (MODEL, alpha), def_vertex (V), def_add (S_SET
// ADD, no Z-write, unlit, clamp), effects\wallmark (S_SET MUL_2X (B^D),
// unsupported), levels\asfalt (BmmDold with a detail map scaled by
// matrix 000d), test\glass_own (LM with its own base texture).
inline Bytes StandardShaderLibrary()
{
    Bytes aref, trans, tree, window, modelAlpha, detail;
    IntegerProperty(aref, "Alpha ref", 33);
    BoolProperty(aref, "Alpha-blend", false);
    IntegerProperty(trans, "Alpha ref", 0);
    BoolProperty(trans, "Alpha-blend", true);
    BoolProperty(tree, "Alpha-blend", true);
    BoolProperty(window, "Alpha-Blend", true);
    BoolProperty(modelAlpha, "Use alpha-channel", true);
    IntegerProperty(modelAlpha, "Alpha ref", 0);
    PropertyHeader(detail, 0, "Detail map");
    PropertyHeader(detail, 3, "Name"); Fixed64(detail, "test\\detail");
    PropertyHeader(detail, 1, "Transform"); Fixed64(detail, "000d");
    return ShaderLibraryFile({
        BlenderRecord("LM", "default", {}),
        BlenderRecord("LM_AREF", "def_aref", aref),
        BlenderRecord("LM_AREF", "def_trans", trans, true),
        BlenderRecord("D_TREE", "flora\\leaf_wave", tree),
        BlenderRecord("MODELEbB", "models\\window", window),
        BlenderRecord("MODEL", "models\\transparent", modelAlpha),
        BlenderRecord("V", "def_vertex", {}),
        BlenderRecord("S_SET", "def_add", ScreenSetProperties(2, true, 32, true, false, false)),
        BlenderRecord("S_SET", "effects\\wallmark", ScreenSetProperties(6, true, 0, true, false, false)),
        BlenderRecord("BmmDold", "levels\\asfalt", detail),
        BlenderRecord("LM", "test\\glass_own", {}, false, "test\\blue")},
        MatrixRecord("000d", 1, 1, 4.0f, 2.0f));
}

// shaders_xrlc.xr: 144-byte Shader_xrLC records (Name[128], u32 flags, three
// floats).  "default" renders (0x37); "def_shaders\def_kolizion" is
// collision only (0x09), as in the build-1935 library.
inline Bytes CompilerShaderRecord(const char* name, std::uint32_t flags)
{
    Bytes record(144, 0);
    for (std::size_t i = 0; name[i] && i < 127; ++i) record[i] = static_cast<unsigned char>(name[i]);
    for (int i = 0; i < 4; ++i) record[128 + i] = static_cast<unsigned char>((flags >> (8 * i)) & 255);
    return record;
}

inline Bytes StandardCompilerShaderLibrary()
{
    Bytes library = CompilerShaderRecord("default", 0x37);
    const Bytes collision = CompilerShaderRecord("def_shaders\\def_kolizion", 0x09);
    library.insert(library.end(), collision.begin(), collision.end());
    return library;
}

// Uncompressed A8R8G8B8 DDS from BGRA texels (one mip).
inline Bytes BuildBgraDds(std::uint32_t width, std::uint32_t height, const Bytes& texels)
{
    return BuildDds(width, height, nullptr, 1, texels, 32, 0x00ff0000, 0x0000ff00,
        0x000000ff, 0xff000000);
}

// gamedata\meshes\*.ogf (Fmesh.h, format version 4): a skeleton model whose
// OGF_CHILDREN hold one MT_SKELETON_GEOMDEF_ST child per OgfChildSpec, with
// 1-link (P N T B u v bone, 60 bytes) or 2-link (bone0 bone1 P N T B weight
// u v, 64 bytes) vertices.
struct OgfChildSpec
{
    std::string texture = "textures\\default";
    std::string shader = "models\\model";
    std::vector<Position> positions;
    std::vector<Uv> uvs;   // one per vertex
    std::vector<Triangle> triangles;
    bool twoLink = false;
};

// OGF_HEADER: format version, model type, shader id, bbox, bsphere (44 bytes).
inline Bytes OgfHeaderChunk(std::uint8_t type, const std::vector<Position>& points)
{
    Bytes header;
    header.push_back(4); header.push_back(type); U16(header, 0);
    Position low{0.0f, 0.0f, 0.0f}, high = low;
    if (!points.empty()) low = high = points.front();
    for (const Position& point : points)
    {
        low = {(std::min)(low.x, point.x), (std::min)(low.y, point.y), (std::min)(low.z, point.z)};
        high = {(std::max)(high.x, point.x), (std::max)(high.y, point.y), (std::max)(high.z, point.z)};
    }
    F32(header, low.x); F32(header, low.y); F32(header, low.z);
    F32(header, high.x); F32(header, high.y); F32(header, high.z);
    F32(header, 0.5f * (low.x + high.x)); F32(header, 0.5f * (low.y + high.y));
    F32(header, 0.5f * (low.z + high.z)); F32(header, 1.0f);
    Bytes chunk;
    Chunk(chunk, 1, header);
    return chunk;
}

// type: 10 MT_SKELETON_RIGID, 3 MT_SKELETON_ANIM.
inline Bytes BuildOgfModel(const std::vector<OgfChildSpec>& children, std::uint8_t type = 10)
{
    Bytes list;
    std::vector<Position> all;
    for (std::size_t c = 0; c < children.size(); ++c)
    {
        const OgfChildSpec& spec = children[c];
        Bytes child = OgfHeaderChunk(5, spec.positions), payload;
        Z(payload, spec.texture); Z(payload, spec.shader);
        Chunk(child, 2, payload); payload.clear();
        U32(payload, spec.twoLink ? 2u * 0x12071980u : 0x12071980u);
        U32(payload, static_cast<std::uint32_t>(spec.positions.size()));
        for (std::size_t v = 0; v < spec.positions.size(); ++v)
        {
            const Position& p = spec.positions[v];
            const Uv uv = v < spec.uvs.size() ? spec.uvs[v] : Uv{0.0f, 0.0f};
            if (spec.twoLink) { U16(payload, 0); U16(payload, 1); }
            F32(payload, p.x); F32(payload, p.y); F32(payload, p.z);
            F32(payload, 0.0f); F32(payload, 1.0f); F32(payload, 0.0f);   // N
            F32(payload, 1.0f); F32(payload, 0.0f); F32(payload, 0.0f);   // T
            F32(payload, 0.0f); F32(payload, 0.0f); F32(payload, 1.0f);   // B
            if (spec.twoLink) F32(payload, 0.5f);
            F32(payload, uv.u); F32(payload, uv.v);
            if (!spec.twoLink) U32(payload, 0);
        }
        Chunk(child, 3, payload); payload.clear();
        U32(payload, static_cast<std::uint32_t>(3 * spec.triangles.size()));
        for (const Triangle& t : spec.triangles)
        {
            U16(payload, static_cast<std::uint16_t>(t.a)); U16(payload, static_cast<std::uint16_t>(t.b));
            U16(payload, static_cast<std::uint16_t>(t.c));
        }
        Chunk(child, 4, payload);
        Chunk(list, static_cast<std::uint32_t>(c), child);
        all.insert(all.end(), spec.positions.begin(), spec.positions.end());
    }
    Bytes file = OgfHeaderChunk(type, all);
    Chunk(file, 9, list);
    return file;
}

// gamedata\levels\<name>\level as xrLC writes it (XRCL_PRODUCTION_VERSION 12;
// xr_3da\xrLevel.h, xrLC\OGF_Face_Save.cpp), with uncompressed chunks.
// A plain buffer uses r1_decl_lmap (P, N, T, B as D3DCOLOR, float2 UV, short2
// lightmap UV; 36 bytes); a tree buffer the xrMU declaration (P, N, short4 UV
// quantized by 2048; 24 bytes).
struct CompiledVertexSpec { Position position; Position normal; Uv uv; };
struct CompiledBufferSpec { bool tree = false; std::vector<CompiledVertexSpec> vertices; };
struct CompiledVisualSpec
{
    std::uint8_t type = 0;  // MT_NORMAL
    std::uint16_t shader = 1;
    std::uint32_t vertexBuffer = 0, vertexBase = 0, vertexCount = 0;
    std::uint32_t indexBuffer = 0, indexBase = 0, indexCount = 0;
    std::vector<float> xform;  // MT_TREE: 16 floats, row vectors (OGF_TREEDEF2)
    bool slideWindow = false;  // MT_PROGRESSIVE: OGF_P_LODS with one window
    std::uint32_t windowOffset = 0;
    std::uint16_t windowTriangles = 0, windowVertices = 0;
    std::vector<std::uint32_t> children;  // MT_HIERRARHY / MT_LOD: OGF_CHILDREN_L
};

inline void DeclElement(Bytes& out, std::uint16_t stream, std::uint16_t offset,
    std::uint8_t type, std::uint8_t usage, std::uint8_t usageIndex)
{
    U16(out, stream); U16(out, offset);
    out.push_back(type); out.push_back(0); out.push_back(usage); out.push_back(usageIndex);
}

// color_rgba(x, y, z, 0) of a unit vector (OGF_Face_Save.cpp u8_vec4).
inline void PackedNormal(Bytes& out, const Position& n)
{
    const auto pack = [](float v)
    { return static_cast<unsigned char>((std::min)(255, (std::max)(0, static_cast<int>(std::floor((v + 1.0f) * 0.5f * 255.0f))))); };
    out.push_back(pack(n.z)); out.push_back(pack(n.y)); out.push_back(pack(n.x)); out.push_back(0);
}

inline Bytes BuildCompiledLevel(const std::vector<std::string>& shaders,
    const std::vector<CompiledBufferSpec>& buffers,
    const std::vector<std::vector<std::uint16_t>>& indexBuffers,
    const std::vector<CompiledVisualSpec>& visuals, std::uint32_t version = 12,
    const std::vector<std::uint32_t>& sectorRoots = {})
{
    Bytes file, payload;
    U32(payload, version);
    Chunk(file, 1, payload); payload.clear();
    U32(payload, static_cast<std::uint32_t>(shaders.size()));
    for (const std::string& shader : shaders) Z(payload, shader);
    Chunk(file, 2, payload); payload.clear();
    Bytes list;
    for (std::size_t v = 0; v < visuals.size(); ++v)
    {
        const CompiledVisualSpec& spec = visuals[v];
        Bytes visual, chunk;
        chunk.push_back(4); chunk.push_back(spec.type); U16(chunk, spec.shader);
        for (int i = 0; i < 10; ++i) F32(chunk, 0.0f);
        Chunk(visual, 1, chunk); chunk.clear();
        if (!spec.children.empty())
        {
            U32(chunk, static_cast<std::uint32_t>(spec.children.size()));
            for (std::uint32_t child : spec.children) U32(chunk, child);
            Chunk(visual, 10, chunk);
        }
        else
        {
            U32(chunk, spec.vertexBuffer); U32(chunk, spec.vertexBase); U32(chunk, spec.vertexCount);
            Chunk(visual, 7, chunk); chunk.clear();
            U32(chunk, spec.indexBuffer); U32(chunk, spec.indexBase); U32(chunk, spec.indexCount);
            Chunk(visual, 8, chunk); chunk.clear();
            if (spec.slideWindow)
            {
                for (int i = 0; i < 4; ++i) U32(chunk, 0);
                U32(chunk, 1); U32(chunk, spec.windowOffset);
                U16(chunk, spec.windowTriangles); U16(chunk, spec.windowVertices);
                Chunk(visual, 6, chunk); chunk.clear();
            }
            if (!spec.xform.empty())
            {
                for (float value : spec.xform) F32(chunk, value);
                for (int i = 0; i < 10; ++i) F32(chunk, 1.0f);  // c_scale, c_bias
                Chunk(visual, 12, chunk);
            }
        }
        Chunk(list, static_cast<std::uint32_t>(v), visual);
    }
    Chunk(file, 3, list);
    if (!sectorRoots.empty())
    {
        // fsL_SECTORS: one chunk per sector holding fsP_Root (2).
        Bytes sectors;
        for (std::size_t i = 0; i < sectorRoots.size(); ++i)
        {
            Bytes sector, root;
            U32(root, sectorRoots[i]);
            Chunk(sector, 2, root);
            Chunk(sectors, static_cast<std::uint32_t>(i), sector);
        }
        Chunk(file, 8, sectors);
    }
    U32(payload, static_cast<std::uint32_t>(indexBuffers.size()));
    for (const auto& indices : indexBuffers)
    {
        U32(payload, static_cast<std::uint32_t>(indices.size()));
        for (std::uint16_t index : indices) U16(payload, index);
    }
    Chunk(file, 9, payload); payload.clear();
    U32(payload, static_cast<std::uint32_t>(buffers.size()));
    for (const CompiledBufferSpec& buffer : buffers)
    {
        DeclElement(payload, 0, 0, 2, 0, 0);       // FLOAT3 POSITION
        DeclElement(payload, 0, 12, 4, 3, 0);      // D3DCOLOR NORMAL
        if (buffer.tree)
            DeclElement(payload, 0, 16, 7, 5, 0);  // SHORT4 TEXCOORD0
        else
        {
            DeclElement(payload, 0, 16, 4, 6, 0);  // D3DCOLOR TANGENT
            DeclElement(payload, 0, 20, 4, 7, 0);  // D3DCOLOR BINORMAL
            DeclElement(payload, 0, 24, 1, 5, 0);  // FLOAT2 TEXCOORD0
            DeclElement(payload, 0, 32, 6, 5, 1);  // SHORT2 TEXCOORD1
        }
        DeclElement(payload, 0xff, 0, 17, 0, 0);   // D3DDECL_END
        U32(payload, static_cast<std::uint32_t>(buffer.vertices.size()));
        for (const CompiledVertexSpec& vertex : buffer.vertices)
        {
            F32(payload, vertex.position.x); F32(payload, vertex.position.y); F32(payload, vertex.position.z);
            PackedNormal(payload, vertex.normal);
            if (buffer.tree)
            {
                U16(payload, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::floor(vertex.uv.u * 2048.0f))));
                U16(payload, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::floor(vertex.uv.v * 2048.0f))));
                U16(payload, 0); U16(payload, 0);
            }
            else
            {
                U32(payload, 0); U32(payload, 0);
                F32(payload, vertex.uv.u); F32(payload, vertex.uv.v);
                U16(payload, 0); U16(payload, 0);
            }
        }
    }
    Chunk(file, 10, payload);
    return file;
}

inline bool Write(const std::filesystem::path& path, const Bytes& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(stream);
}
}

#endif
