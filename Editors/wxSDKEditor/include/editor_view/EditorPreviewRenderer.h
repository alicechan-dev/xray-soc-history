#ifndef XR_WX_SDK_EDITOR_EDITOR_PREVIEW_RENDERER_H
#define XR_WX_SDK_EDITOR_EDITOR_PREVIEW_RENDERER_H

#include "editor_view/EditorViewportDrawList.h"
#include "editor_view/IEditorViewportRenderer.h"
#include "editor_view/EditorPreviewPicking.h"
#include "editor_view/EditorMoveGizmo.h"

class EditorPreviewScene;

// Render() only records the camera projection and draw settings.  The draw
// list and pick shapes, which project every preview object, are built from
// that record on first use: the D3D11 viewport calls Render() every frame but
// needs pick shapes only for a click and never uses the draw list.
class EditorPreviewRenderer final : public IEditorViewportRenderer
{
public:
    void SetScene(const EditorPreviewScene* scene) { scene_ = scene; }
    void SetLabelsVisible(bool visible) { labelsVisible_ = visible; }
    bool LabelsVisible() const { return labelsVisible_; }
    void SetObjectBoundsVisible(bool value) { objectBoundsVisible_ = value; }
    bool ObjectBoundsVisible() const { return objectBoundsVisible_; }
    void SetAssetDiagnosticsVisible(bool value) { assetDiagnosticsVisible_ = value; }
    bool AssetDiagnosticsVisible() const { return assetDiagnosticsVisible_; }
    const EditorViewportDrawList& DrawList() const;
    EditorPreviewPickResult Pick(float x, float y) const;
    EditorPreviewProjectedPoint SelectedPoint() const;
    void SetActiveGizmoAxis(EditorGizmoAxis axis) { activeGizmoAxis_ = axis; }
    void SetGizmoVisible(bool visible) { gizmoVisible_ = visible; }
    void SetPlacementPreview(const EditorPreviewWorldPoint& point)
    { placementPreview_ = point; }
    void SetPlacementPreviewKind(EditorPreviewKind kind)
    { placementPreviewKind_ = kind; }

    void Resize(int width, int height) override;
    void Render(const EditorViewportState& state) override;

private:
    // Settings as they were at Render(), so a deferred build matches an
    // immediate one even if a setter runs in between.  Scene objects are read
    // at build time; callers that move objects call Render() again.
    struct Frame
    {
        const EditorPreviewScene* scene = nullptr;
        bool labelsVisible = true;
        bool assetDiagnosticsVisible = false;
        bool gizmoVisible = false;
        EditorGizmoAxis activeGizmoAxis = EditorGizmoAxis::None;
        EditorPreviewWorldPoint placementPreview;
        EditorPreviewKind placementPreviewKind = EditorPreviewKind::Marker;
    };
    void BuildDrawList() const;

    const EditorPreviewScene* scene_ = nullptr;
    bool labelsVisible_ = true;
    bool objectBoundsVisible_ = false;
    bool assetDiagnosticsVisible_ = false;
    int width_ = 0;
    int height_ = 0;
    EditorPreviewProjectionContext projection_;
    Frame frame_;
    mutable EditorViewportDrawList drawList_;
    mutable std::vector<EditorPreviewPickShape> pickShapes_;
    mutable bool drawListBuilt_ = true;
    mutable bool pickShapesBuilt_ = true;
    EditorGizmoAxis activeGizmoAxis_ = EditorGizmoAxis::None;
    bool gizmoVisible_ = false;
    EditorPreviewWorldPoint placementPreview_;
    EditorPreviewKind placementPreviewKind_ = EditorPreviewKind::Marker;
};

#endif
