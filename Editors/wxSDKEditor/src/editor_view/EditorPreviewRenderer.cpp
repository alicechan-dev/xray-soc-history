#include "editor_view/EditorPreviewRenderer.h"

#include "editor_view/EditorPreviewScene.h"
#include "editor_view/EditorViewportState.h"

#include <algorithm>

namespace
{
EditorViewportStyle StyleFor(EditorPreviewKind kind)
{
    switch (kind)
    {
    case EditorPreviewKind::Box: return EditorViewportStyle::Object;
    case EditorPreviewKind::Light: return EditorViewportStyle::Light;
    case EditorPreviewKind::HistoricalLight: return EditorViewportStyle::Light;
    case EditorPreviewKind::Glow: return EditorViewportStyle::Marker;
    case EditorPreviewKind::Spawn: return EditorViewportStyle::Spawn;
    default: return EditorViewportStyle::Marker;
    }
}
}

void EditorPreviewRenderer::Resize(int width, int height)
{
    width_ = width;
    height_ = height;
}

void EditorPreviewRenderer::Render(const EditorViewportState& state)
{
    drawList_.Clear();
    pickShapes_.clear();
    frame_ = {};
    drawListBuilt_ = pickShapesBuilt_ = true;
    if (!scene_ || width_ <= 0 || height_ <= 0)
        return;

    projection_ = MakeEditorPreviewProjectionContext(state, width_, height_);
    frame_ = {scene_, labelsVisible_, assetDiagnosticsVisible_, gizmoVisible_,
        activeGizmoAxis_, placementPreview_, placementPreviewKind_};
    drawListBuilt_ = pickShapesBuilt_ = false;
}

const EditorViewportDrawList& EditorPreviewRenderer::DrawList() const
{
    if (!drawListBuilt_)
    {
        BuildDrawList();
        drawListBuilt_ = true;
    }
    return drawList_;
}

void EditorPreviewRenderer::BuildDrawList() const
{
    for (const EditorPreviewObject& object : frame_.scene->GetObjects())
    {
        if (!object.visible)
            continue;
        const EditorPreviewProjectedPoint point =
            ProjectEditorPreviewObject(object, projection_);
        if (!point.visible)
            continue;
        const float x = point.x;
        const float y = point.y;

        const EditorViewportStyle style = StyleFor(object.kind);
        if (object.kind == EditorPreviewKind::Box)
        {
            const float halfWidth = 14.0f;
            const float halfHeight = 10.0f;
            drawList_.Add({EditorViewportPrimitiveType::Rectangle, style,
                x - halfWidth, y - halfHeight, x + halfWidth, y + halfHeight});
        }
        else if (object.kind == EditorPreviewKind::Light ||
            object.kind == EditorPreviewKind::HistoricalLight ||
            object.kind == EditorPreviewKind::Glow)
        {
            const float radius = object.kind == EditorPreviewKind::Glow ||
                    object.kind == EditorPreviewKind::HistoricalLight
                ? 9.0f
                : 9.0f;
            drawList_.Add({EditorViewportPrimitiveType::Circle, style,
                x, y, 0.0f, 0.0f, radius});
        }
        else
        {
            drawList_.Add({EditorViewportPrimitiveType::Line, style,
                x - 9.0f, y, x + 9.0f, y});
            drawList_.Add({EditorViewportPrimitiveType::Line, style,
                x, y - 9.0f, x, y + 9.0f});
        }

        if (object.selected)
        {
            drawList_.Add({EditorViewportPrimitiveType::Rectangle,
                EditorViewportStyle::Selected,
                x - 19.0f, y - 15.0f, x + 19.0f, y + 15.0f});
            if (frame_.gizmoVisible)
            {
                drawList_.Add({EditorViewportPrimitiveType::Line,
                    frame_.activeGizmoAxis == EditorGizmoAxis::X
                        ? EditorViewportStyle::GizmoActive
                        : EditorViewportStyle::GizmoX,
                    x, y, x + 45.0f, y});
                drawList_.Add({EditorViewportPrimitiveType::Line,
                    frame_.activeGizmoAxis == EditorGizmoAxis::Z
                        ? EditorViewportStyle::GizmoActive
                        : EditorViewportStyle::GizmoZ,
                    x, y, x, y - 45.0f});
            }
        }
        if (frame_.labelsVisible)
            drawList_.Add({EditorViewportPrimitiveType::Text,
                EditorViewportStyle::Label, x + 18.0f, y - 8.0f,
                0.0f, 0.0f, 0.0f, object.label});
        if (frame_.assetDiagnosticsVisible && !object.renderAssetDiagnostic.empty())
            drawList_.Add({EditorViewportPrimitiveType::Text,
                EditorViewportStyle::Label, x + 18.0f, y + 9.0f,
                0.0f, 0.0f, 0.0f, object.renderAssetDiagnostic});
    }

    if (frame_.placementPreview.valid)
    {
        EditorPreviewObject marker;
        marker.x = frame_.placementPreview.x;
        marker.y = frame_.placementPreview.y;
        marker.z = frame_.placementPreview.z;
        const EditorPreviewProjectedPoint point =
            ProjectEditorPreviewObject(marker, projection_);
        if (point.visible)
        {
            if (frame_.placementPreviewKind == EditorPreviewKind::Box)
                drawList_.Add({EditorViewportPrimitiveType::Rectangle,
                    EditorViewportStyle::Placement, point.x - 12.0f,
                    point.y - 8.0f, point.x + 12.0f, point.y + 8.0f});
            else if (frame_.placementPreviewKind == EditorPreviewKind::Light)
                drawList_.Add({EditorViewportPrimitiveType::Circle,
                    EditorViewportStyle::Placement, point.x, point.y,
                    0.0f, 0.0f, 8.0f});
            drawList_.Add({EditorViewportPrimitiveType::Line,
                EditorViewportStyle::Placement,
                point.x - 12.0f, point.y, point.x + 12.0f, point.y});
            drawList_.Add({EditorViewportPrimitiveType::Line,
                EditorViewportStyle::Placement,
                point.x, point.y - 12.0f, point.x, point.y + 12.0f});
        }
    }
}

EditorPreviewProjectedPoint EditorPreviewRenderer::SelectedPoint() const
{
    if (!scene_)
        return {};
    const EditorPreviewObject* object =
        scene_->FindByLogicalPath(scene_->SelectedPath());
    return object ? ProjectEditorPreviewObject(*object, projection_)
                  : EditorPreviewProjectedPoint{};
}

EditorPreviewPickResult EditorPreviewRenderer::Pick(float x, float y) const
{
    if (!pickShapesBuilt_)
    {
        pickShapes_ = BuildEditorPreviewPickShapes(*frame_.scene, projection_);
        pickShapesBuilt_ = true;
    }
    return PickEditorPreview(pickShapes_, x, y);
}
