#ifndef XR_WX_SDK_EDITOR_EDITOR_STATIC_MESH_PICKING_H
#define XR_WX_SDK_EDITOR_EDITOR_STATIC_MESH_PICKING_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

class EditorRenderGeometryCache;
class EditorRenderScene;
struct EditorStaticAssetGeometry;
struct EditorViewportState;

// True for an asset surface the ray passes through (for example surfaces the
// view hides); asked once per surface of each instance the ray reaches.
using EditorStaticMeshSurfaceFilter =
    std::function<bool(const EditorStaticAssetGeometry&, std::uint32_t surface)>;

struct EditorStaticMeshPickResult
{
    bool hit = false;
    std::string logicalPath;
    std::string assetId;
    float distance = 0.0f;
    // Mesh of the asset and triangle within its drawn triangle list (the
    // index EditorStaticMeshGeometry::faceSurfaces uses).
    std::size_t meshIndex = 0;
    std::size_t triangleIndex = 0;
};

// World-space ray against decoded static-mesh triangles.  The direction need
// not be normalized; distances are world units along the normalized ray.
struct EditorStaticMeshRay
{
    float originX = 0.0f, originY = 0.0f, originZ = 0.0f;
    float directionX = 0.0f, directionY = 0.0f, directionZ = 1.0f;
    float maximumDistance = 0.0f;
    // Stop at the first triangle hit instead of searching for the nearest
    // (occlusion queries only need to know whether anything is in the way).
    bool anyHit = false;
    // Skip triangles of one-sided surfaces that face away from the ray, as
    // the renderer culls them (two-sided surfaces, sf2Sided, always count).
    bool cullBackFaces = false;
    EditorStaticMeshSurfaceFilter skipSurface;
};

// Visible instances with a logical path and cached geometry are tested;
// instances whose logical path equals ignoredLogicalPath are skipped.
EditorStaticMeshPickResult CastEditorStaticMeshRay(
    const EditorRenderScene& scene, const EditorRenderGeometryCache& cache,
    const EditorStaticMeshRay& ray, const std::string& ignoredLogicalPath = {});

// `cullBackFaces`: pick what the culling renderer draws (see EditorStaticMeshRay).
EditorStaticMeshPickResult PickEditorStaticMesh(
    const EditorRenderScene& scene, const EditorRenderGeometryCache& cache,
    const EditorViewportState& state, float screenX, float screenY,
    bool cullBackFaces = false, EditorStaticMeshSurfaceFilter skipSurface = {});

#endif
