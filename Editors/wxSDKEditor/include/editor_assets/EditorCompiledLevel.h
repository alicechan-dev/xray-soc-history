#ifndef XR_WX_SDK_EDITOR_EDITOR_COMPILED_LEVEL_H
#define XR_WX_SDK_EDITOR_EDITOR_COMPILED_LEVEL_H

#include "editor_render/EditorStaticMeshGeometry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

// A compiled game level (gamedata\levels\<name>\level) as xrLC writes it for
// the renderer (XRCL_PRODUCTION_VERSION 12; xr_3da\xrLevel.h,
// xrRender_R1\FStaticRender_Loader.cpp):
//   fsL_SHADERS  u32 count, then "engine shader/texture,lmap,..." strings
//                (OGF::Save; the first entry is reserved and empty);
//   fsL_VB       u32 count, then per buffer a D3D9 vertex declaration ending
//                in D3DDECL_END, u32 vertex count and the vertices;
//   fsL_IB       u32 count, then per buffer u32 index count and u16 indices;
//   fsL_VISUALS  one OGF chunk per visual.
// Chunks flagged 0x80000000 are LZH-compressed like historical scene chunks.
// Leaf visuals reference buffer ranges (OGF_VCONTAINER, OGF_ICONTAINER):
// MT_NORMAL and MT_PROGRESSIVE (Fvisual, FProgressive) hold world-space
// vertices, a progressive visual drawing its first OGF_P_LODS slide window at
// full detail; MT_TREE (FTreeVisual, xrMU models) holds model-space vertices
// placed by OGF_TREEDEF2's xform, with texture coordinates quantized by
// 32768/16 (xrMU_Model_export_geometry.cpp, FTreeVisual_quant).
// MT_HIERRARHY and MT_LOD only group other visuals (OGF_CHILDREN_L, by
// fsL_VISUALS chunk number).  fsL_SECTORS holds one chunk per sector whose
// fsP_Root names the root visual of the sector's hierarchy.
//
// The build-1935 editor never read this file.  wxSDKEditor draws the parts
// of it that its source objects do not cover as read-only reference geometry.
constexpr std::uint32_t EditorCompiledLevelVersion = 12;  // XRCL_PRODUCTION_VERSION

struct EditorCompiledLevelLimits
{
    std::size_t maximumFileBytes = 512u * 1024u * 1024u;
    std::size_t maximumChunkBytes = 512u * 1024u * 1024u;
    std::size_t maximumVisuals = 1u << 20;
};

struct EditorCompiledVertex
{
    float position[3]{};
    float normal[3]{};
    float uv[2]{};
};

constexpr std::uint32_t EditorCompiledLevelNoSector = 0xffffffffu;

struct EditorCompiledLevelVisual
{
    std::uint32_t chunk = 0;      // fsL_VISUALS chunk number
    std::uint32_t sector = EditorCompiledLevelNoSector;  // fsL_SECTORS chunk number
    std::uint8_t type = 0;        // EditorOgfModelType
    std::uint16_t shader = 0;     // index into EditorCompiledLevel::shaders
    std::uint32_t vertexBuffer = 0, vertexBase = 0, vertexCount = 0;
    std::uint32_t indexBuffer = 0, indexBase = 0, indexCount = 0;
    bool hasTransform = false;
    std::array<float, 16> transform{};  // OGF_TREEDEF2 xform (row vectors)
};

struct EditorCompiledLevel
{
    std::uint32_t version = 0;
    std::vector<std::string> shaders;
    std::vector<std::vector<EditorCompiledVertex>> vertexBuffers;
    std::vector<std::vector<std::uint16_t>> indexBuffers;
    std::vector<EditorCompiledLevelVisual> visuals;  // leaf visuals
    std::size_t groupVisuals = 0;        // MT_HIERRARHY and MT_LOD
    std::size_t sectors = 0;             // fsL_SECTORS chunks
    std::size_t skippedVisuals = 0;      // other types or invalid ranges
    std::size_t unsupportedBuffers = 0;  // declarations without float3 positions
    std::size_t Triangles() const;
};

bool ParseEditorCompiledLevel(const std::uint8_t* data, std::size_t size,
    EditorCompiledLevel& level, std::string* reason = nullptr,
    const EditorCompiledLevelLimits& limits = {});
bool ReadEditorCompiledLevel(const std::filesystem::path& file, EditorCompiledLevel& level,
    std::string* reason = nullptr, const EditorCompiledLevelLimits& limits = {});

// gamedata\levels\<scene file stem>\level.
std::filesystem::path EditorCompiledLevelFile(const std::filesystem::path& gameDataRoot,
    const std::filesystem::path& sceneFile);

// The engine shader and first (base) texture of a fsL_SHADERS entry.
void SplitEditorCompiledShader(const std::string& entry, std::string& shader,
    std::string& texture);

// Static editor geometry placed in the level, in world space through
// ComputeEditorWorldMatrix.  Geometry the game never draws cannot stand in
// for compiled geometry: a whole object (an eoHOM occluder) or surfaces whose
// xrLC shader has no Rendering flag (by surface index, non-zero = hidden).
struct EditorCompiledLevelCover
{
    const EditorStaticAssetGeometry* geometry = nullptr;
    std::array<float, 16> world{};
    bool gameInvisible = false;
    const std::vector<std::uint8_t>* gameInvisibleSurfaces = nullptr;
};

struct EditorCompiledLevelRemainderOptions
{
    float planeTolerance = 0.05f;  // metres between a point and an editor plane
    float edgeTolerance = 0.01f;   // metres outside an editor triangle's edges
    float normalCosine = 0.9f;     // |cos| between the two planes
    // The compiled level may come from a later revision of the scene: a
    // compiled triangle that lies over editor triangles with the same
    // texture (inside their edges, as the edge tolerance allows) at most
    // this far from their planes is a moved or remodelled copy of that
    // surface and would only show through it.  0 turns the rule off.
    float revisedTolerance = 0.5f;
    float weldTolerance = 0.01f;   // corners this close are one vertex (islands)
    float cellSize = 1.0f;         // centroid grid of the coverage test
    bool recordStatus = false;     // fill EditorCompiledLevelRemainder::status
    float partGap = 2.0f;          // kept triangles within neighbouring cells of this size form one part
};

struct EditorCompiledLevelRemainderStatistics
{
    std::size_t compiledTriangles = 0;
    std::size_t degenerateTriangles = 0;
    // Dropped: every part of it lies on scene geometry.
    std::size_t coveredTriangles = 0;
    // Dropped: moved copies (same texture within revisedTolerance) not
    // bordering compiled-only geometry.
    std::size_t movedTriangles = 0;
    // Kept: moved copies that share an edge with compiled-only geometry.
    std::size_t keptMovedTriangles = 0;
    // Kept: on scene geometry in part; only the rest of its face is drawn.
    std::size_t partialTriangles = 0;
    std::size_t clippedTriangles = 0;  // clipped by the scene triangles on their plane
    std::size_t clipOverlaps = 0;      // compiled and scene triangle pairs clipped
    std::size_t pieceTriangles = 0;    // triangles drawn for the uncovered pieces
    std::size_t remainingTriangles = 0;  // kept in total
    std::size_t editorTriangles = 0;
    std::size_t islands = 0;    // edge-connected groups of compiled-only triangles
    std::size_t parts = 0;
    // Compiled and dropped triangles per visual type (EditorOgfModelType).
    std::array<std::size_t, 11> typeTriangles{};
    std::array<std::size_t, 11> typeCovered{};
    bool cancelled = false;
};

// A read-only sub-object of the compiled-only geometry: kept triangles that
// are connected by shared edges or lie in neighbouring cells.  Parts are
// numbered by size, then position (label "compiled_000", ...).
struct EditorCompiledLevelPart
{
    std::string label;
    EditorStaticAssetGeometry geometry;  // world space, one mesh per shader entry
    EditorRenderBounds bounds;
    std::vector<std::uint32_t> visuals;  // fsL_VISUALS chunk numbers, ascending
    std::vector<std::uint32_t> sectors;  // fsL_SECTORS chunk numbers, ascending
    std::size_t triangles = 0;
    std::size_t partialTriangles = 0;
    std::size_t keptMovedTriangles = 0;
};

// What became of one compiled triangle (EditorCompiledLevelRemainder::status).
enum class EditorCompiledTriangleStatus : std::uint8_t
{
    Degenerate, Covered, Moved, Kept, KeptMoved, Partial
};
const char* ToString(EditorCompiledTriangleStatus value);

struct EditorCompiledLevelRemainder
{
    std::vector<EditorCompiledLevelPart> parts;
    EditorCompiledLevelRemainderStatistics statistics;
    // By triangle number (visual order), when options.recordStatus is set.
    std::vector<EditorCompiledTriangleStatus> status;
};

// Every compiled triangle in visual order: its number, leaf visual index and
// world-space corners.
void ForEachEditorCompiledLevelTriangle(const EditorCompiledLevel& level,
    const std::function<void(std::uint32_t number, std::uint32_t visual, const float (&corners)[3][3])>& visit);

// The compiled triangles the scene does not already show.  A compiled
// triangle is covered when all of its face lies on editor triangles (within
// the tolerances) whose planes are parallel to its own and that face the same
// way: xrLC compiles each object face into one or more triangles on the same
// plane.  Its centroid finds a candidate, and its corners on that same
// triangle prove it.  Otherwise the triangle is clipped, in its own plane, by
// every parallel scene triangle on that plane: nothing left (beyond the edge
// tolerance) covers it; anything left keeps it, and where the scene covers it
// in part only the uncovered pieces are drawn, so it fills the opening the
// scene's objects leave without lying on their surface.  Parallel editor
// triangles with the same texture within revisedTolerance of its plane that
// leave nothing of it mark a moved copy.  Compiled triangles are welded into
// edge-connected islands, and moved copies are dropped unless they border
// kept compiled geometry.
EditorCompiledLevelRemainder BuildEditorCompiledLevelRemainder(const EditorCompiledLevel& level,
    const std::vector<EditorCompiledLevelCover>& cover,
    const EditorCompiledLevelRemainderOptions& options = {},
    const std::function<bool()>& cancelled = {});

#endif
