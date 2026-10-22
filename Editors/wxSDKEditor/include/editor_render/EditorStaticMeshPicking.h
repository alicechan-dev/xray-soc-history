#ifndef XR_WX_SDK_EDITOR_EDITOR_STATIC_MESH_PICKING_H
#define XR_WX_SDK_EDITOR_EDITOR_STATIC_MESH_PICKING_H

#include <string>

class EditorRenderGeometryCache;
class EditorRenderScene;
struct EditorViewportState;

struct EditorStaticMeshPickResult
{
    bool hit = false;
    std::string logicalPath;
    std::string assetId;
    float distance = 0.0f;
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
};

// Visible instances with a logical path and cached geometry are tested;
// instances whose logical path equals ignoredLogicalPath are skipped.
EditorStaticMeshPickResult CastEditorStaticMeshRay(
    const EditorRenderScene& scene, const EditorRenderGeometryCache& cache,
    const EditorStaticMeshRay& ray, const std::string& ignoredLogicalPath = {});

EditorStaticMeshPickResult PickEditorStaticMesh(
    const EditorRenderScene& scene, const EditorRenderGeometryCache& cache,
    const EditorViewportState& state, float screenX, float screenY);

#endif
