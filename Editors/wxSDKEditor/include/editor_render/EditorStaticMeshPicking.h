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

EditorStaticMeshPickResult PickEditorStaticMesh(
    const EditorRenderScene& scene, const EditorRenderGeometryCache& cache,
    const EditorViewportState& state, float screenX, float screenY);

#endif
