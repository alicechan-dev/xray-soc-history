#ifndef XR_WX_SDK_EDITOR_EDITOR_OGF_MODEL_H
#define XR_WX_SDK_EDITOR_EDITOR_OGF_MODEL_H

#include "editor_render/EditorRenderMeshMetadata.h"
#include "editor_render/EditorStaticMeshGeometry.h"

#include <cstddef>
#include <cstdint>
#include <string>

// Game models (gamedata\meshes\<name>.ogf) that the build-1935 level editor
// draws for spawn points: CSpawnPoint::CLE_Visual loads the entity's
// visual_name with Render->model_Create and renders it at the spawn
// transform (Editors/LevelEditor/Edit/SpawnPoint.cpp).
//
// Layout (Editors/ECore/Engine/Fmesh.h, Visuals/SkeletonX.h): chunk
// OGF_HEADER (u8 format version 4, u8 model type, u16 shader id, bbox,
// bsphere).  MT_SKELETON_RIGID and MT_SKELETON_ANIM keep their meshes in
// OGF_CHILDREN, one MT_SKELETON_GEOMDEF_ST/PM child per material, each with
// OGF_TEXTURE (stringZ texture, stringZ engine shader), OGF_VERTICES (u32
// format, u32 count; OGF_VERTEXFORMAT_FVF_1L: P, N, T, B, u, v, u32 bone;
// _2L: u16 bone0, u16 bone1, P, N, T, B, float weight, u, v) and
// OGF_INDICES (u32 count, u16 indices).  Positions are model space at the
// bind pose: a bone's render transform is mTransform * m2b_transform, the
// identity while bones rest at their bind transforms, so the vertices are
// drawn as stored.  Triangles keep the .object face order
// (ExportSkeleton.cpp), the same winding as decoded .object meshes.
constexpr std::uint8_t EditorOgfFormatVersion = 4;  // xrOGF_FormatVersion

enum class EditorOgfModelType : std::uint8_t
{
    Normal = 0, Hierarchy = 1, Progressive = 2, SkeletonAnimated = 3,
    SkeletonGeometryProgressive = 4, SkeletonGeometry = 5, Lod = 6, Tree = 7,
    ParticleEffect = 8, ParticleGroup = 9, SkeletonRigid = 10
};
const char* ToString(EditorOgfModelType value);

struct EditorOgfSummary
{
    std::uint8_t formatVersion = 0;
    std::uint8_t type = 0;
    EditorRenderBounds bounds;   // OGF_HEADER bbox
    std::size_t children = 0;
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    bool supported = false;      // a skeleton model whose children decode
    std::string reason;          // why not, when unsupported
};

struct EditorOgfLimits
{
    std::size_t maximumChildren = 256;
    std::size_t maximumVertices = 1000000;
    std::size_t maximumIndices = 3000000;
};

// Header, children and counts only; no vertex is converted.
bool ReadEditorOgfSummary(const std::uint8_t* data, std::size_t size,
    EditorOgfSummary& summary, const EditorOgfLimits& limits = {});

// One mesh and one surface per child.  The surface carries the child's
// texture and engine shader; it has no xrLC shader and is one-sided (two-
// sided source surfaces were exported as reversed duplicate faces).
EditorStaticGeometryDecodeStatus DecodeEditorOgfModel(const std::uint8_t* data,
    std::size_t size, EditorStaticAssetGeometry& geometry, std::string* reason = nullptr,
    const EditorOgfLimits& limits = {});

#endif
