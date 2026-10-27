#ifndef XR_WX_SDK_EDITOR_WX_EDITOR_VIEWPORT_H
#define XR_WX_SDK_EDITOR_WX_EDITOR_VIEWPORT_H

#include "editor_view/EditorViewportController.h"
#include "editor_view/EditorPreviewRenderer.h"
#include "editor_view/EditorPreviewScene.h"
#include "editor_view/EditorMoveGizmo.h"
#include "editor_app/EditorToolMode.h"
#include "editor_assets/EditorAssetDescriptor.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_render/EditorAssetWorkQueue.h"
#include "editor_render/EditorFrameStatistics.h"
#include "editor_render/EditorGeometryDecodeWorker.h"
#include "editor_render/EditorRenderOverlay.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"
#include "editor_render/EditorStaticMeshPicking.h"
#include "editor_render/EditorTextureWorkingSet.h"
#include "editor_render/d3d11/EditorD3D11Renderer.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <functional>
#include <string>
#include <wx/panel.h>
#include <wx/timer.h>

class EditorTreeModel;
class EditorGameDataRoot;
class EditorRenderAssetRegistry;
class EditorRenderGeometryCache;

enum class EditorViewportBackend
{
    SoftwareDiagnostic,
    Direct3D11
};

struct EditorViewportAssetProgress
{
    std::size_t sceneGeneration = 0;
    std::size_t geometryQueued = 0;
    std::size_t geometryDecoded = 0;
    std::size_t gpuResident = 0;
    // Textures requested by drawn surfaces of the current scene.
    std::size_t texturesRequested = 0;
    std::size_t texturesPending = 0;   // queued or loading
    std::size_t texturesLoaded = 0;    // decoded or resident
    std::size_t texturesFailed = 0;    // missing, unsupported, malformed
    bool texturesUnavailable = false;  // no game-data root
};

// View -> Textured Preview.  Each mode sets the renderer options it needs;
// PreviewMode() reports the mode those options currently amount to.
enum class EditorViewportPreviewMode
{
    UnlitTextured,
    ShadedTextured,
    ShadedTexturedShadows,
    SolidClay,
    Wireframe
};

const char* EditorViewportPreviewModeName(EditorViewportPreviewMode mode);

class wxEditorViewport final : public wxPanel
{
public:
    explicit wxEditorViewport(wxWindow* parent);
    ~wxEditorViewport() override;

    void ToggleGrid();
    void ResetCamera();
    void FocusViewport();
    bool IsGridVisible() const;
    void SetMouseLookSettings(EditorMouseLookSettings settings)
    { controller_.SetMouseLookSettings(settings); }
    const EditorMouseLookSettings& MouseLookSettings() const
    { return controller_.MouseLookSettings(); }
    void SetCameraMovementSpeed(float speed)
    { controller_.SetMovementSpeed(speed); }
    float CameraMovementSpeed() const { return controller_.MovementSpeed(); }
    void RebuildPreview(const EditorTreeModel& model,
        const std::string& selectedPath);
    void SetPreviewScene(EditorPreviewScene scene);
    void SetRenderScene(EditorRenderScene scene,
        EditorRenderAssetRegistry* assets,
        EditorRenderGeometryCache* geometryCache);
    void TogglePreviewLabels();
    bool ArePreviewLabelsVisible() const;
    EditorPreviewLabelPolicy PreviewLabelPolicy() const { return overlayOptions_.labels; }
    void SetPreviewLabelPolicy(EditorPreviewLabelPolicy value);
    void ToggleRuntimeMarkers();
    bool AreRuntimeMarkersVisible() const { return overlayOptions_.runtimeMarkers; }
    void ToggleGlowMarkers();
    bool AreGlowMarkersVisible() const { return overlayOptions_.glowMarkers; }
    void ToggleLightMarkers();
    bool AreLightMarkersVisible() const { return overlayOptions_.lightMarkers; }
    void ToggleUnsupportedBounds();
    bool AreUnsupportedBoundsVisible() const { return overlayOptions_.unsupportedBounds; }
    void ToggleDepthTestRuntimeMarkers();
    bool IsRuntimeMarkerDepthTestEnabled() const { return overlayOptions_.depthTestRuntimeMarkers; }
    void ToggleObjectBounds();
    bool AreObjectBoundsVisible() const;
    void ToggleRenderAssetDiagnostics();
    bool AreRenderAssetDiagnosticsVisible() const;
    void ToggleRealMeshWireframe();
    bool IsRealMeshWireframeVisible() const { return wireframeVisible_; }
    void ToggleBackfaceCulling();
    bool IsBackfaceCullingEnabled() const { return backfaceCulling_; }
    void SetBackend(EditorViewportBackend backend);
    EditorViewportBackend Backend() const { return backend_; }
    bool IsDirect3D11Available() const { return d3dAvailable_; }
    // Game-data root (textures and shaders.xr) for the textured preview;
    // null shows surfaces as clay.  The root outlives the viewport.
    void SetGameDataRoot(const EditorGameDataRoot* root);
    void SetPreviewMode(EditorViewportPreviewMode mode);
    EditorViewportPreviewMode PreviewMode() const;
    const EditorTextureWorkingSetStatistics& TextureStatistics() const
    { return textureSet_.Statistics(); }
    const EditorTextureWorkingSet& TextureWorkingSet() const { return textureSet_; }
    // Asset of the first selected scene instance; empty without one.
    std::string SelectedAssetId() const;
    // The static mesh under the cursor at the last selection click.
    const EditorStaticMeshPickResult& LastMeshPick() const { return lastMeshPick_; }
    void ToggleFilledMeshes();
    bool AreFilledMeshesVisible() const { return d3dOptions_.filledMeshes; }
    void ToggleShadedMeshes();
    bool AreShadedMeshesEnabled() const { return d3dOptions_.shadedMeshes; }
    void SetShadingMode(EditorSolidShadingMode mode)
    { d3dOptions_.shadingMode=mode; d3dOptions_.shadedMeshes=true; Refresh(false); }
    EditorSolidShadingMode ShadingMode() const { return d3dOptions_.shadingMode; }
    void SetShadingDebugMode(EditorShadingDebugMode mode)
    { d3dOptions_.debugMode=mode; Refresh(false); }
    EditorShadingDebugMode ShadingDebugMode() const { return d3dOptions_.debugMode; }
    void ToggleSpecular()
    { d3dOptions_.studioLighting.specularEnabled=
        !d3dOptions_.studioLighting.specularEnabled; Refresh(false); }
    bool IsSpecularEnabled() const
    { return d3dOptions_.studioLighting.specularEnabled; }
    // View > Lighting.  Session/view preferences only; never the document.
    void SetLightingRig(EditorLightingRig rig);
    EditorLightingRig LightingRig() const { return d3dOptions_.studioLighting.rig; }
    void SetUnlit();
    bool IsUnlit() const
    { return !d3dOptions_.shadedMeshes || d3dOptions_.shadingMode==EditorSolidShadingMode::Unlit; }
    void SetShadowsEnabled(bool value);
    void SetLightAngles(float azimuthDegrees, float elevationDegrees);
    void LightAngles(float& azimuthDegrees, float& elevationDegrees) const
    { EditorLightAnglesFromDirection(d3dOptions_.studioLighting.keyDirection,
        azimuthDegrees, elevationDegrees); }
    void SetAmbientStrength(float value)
    { d3dOptions_.studioLighting.ambientStrength=(std::clamp)(value,0.0f,1.0f); Refresh(false); }
    float AmbientStrength() const { return d3dOptions_.studioLighting.ambientStrength; }
    void SetTextureFilter(EditorTextureFilter value)
    { d3dOptions_.textureFilter=value; Refresh(false); }
    EditorTextureFilter TextureFilter() const { return d3dOptions_.textureFilter; }
    void SetMipmapsEnabled(bool value) { d3dOptions_.mipmaps=value; Refresh(false); }
    bool AreMipmapsEnabled() const { return d3dOptions_.mipmaps; }
    // View > Material Debug: session only, applies to the textured preview.
    void SetMaterialDebugMode(EditorMaterialDebugMode value)
    { d3dOptions_.materialDebug=value; Refresh(false); }
    EditorMaterialDebugMode MaterialDebugMode() const { return d3dOptions_.materialDebug; }
    void SetKeyLightFollowsCamera(bool value)
    { d3dOptions_.keyLightFollowsCamera=value; Refresh(false); }
    bool KeyLightFollowsCamera() const { return d3dOptions_.keyLightFollowsCamera; }
    void ToggleSelectedVertexNormals()
    { d3dOptions_.showSelectedVertexNormals=
        !d3dOptions_.showSelectedVertexNormals; Refresh(false); }
    bool AreSelectedVertexNormalsVisible() const
    { return d3dOptions_.showSelectedVertexNormals; }
    void ToggleShadows();
    bool AreShadowsEnabled() const { return d3dOptions_.shadows; }
    void ToggleWireframeOverlay();
    bool IsWireframeOverlayVisible() const { return d3dOptions_.wireframeOverlay; }
    void ToggleIsolateSelected();
    bool IsolateSelected() const { return d3dOptions_.isolateSelected; }
    // View > Show Game-Invisible Geometry (on, as build 1935 drew it).  Off
    // hides what the game never draws: eoHOM instances (not drawn, decoded
    // or picked) and surfaces whose xrLC shader lacks flRendering (not drawn
    // or picked).
    void SetGameInvisibleVisible(bool visible);
    bool IsGameInvisibleVisible() const { return gameInvisibleVisible_; }
    std::size_t HiddenHomOccluders() const { return hiddenHomOccluders_; }
    // View > Show Compiled Game Level.
    void SetCompiledLevelVisible(bool visible);
    bool IsCompiledLevelVisible() const { return compiledLevelVisible_; }
    void ToggleSmallObjectCulling()
    { d3dOptions_.smallObjectCulling=!d3dOptions_.smallObjectCulling;Refresh(false); }
    bool IsSmallObjectCullingEnabled() const
    { return d3dOptions_.smallObjectCulling; }
    float ShadowCasterDistance() const { return d3dOptions_.shadowCasterDistance; }
    void SetShadowCasterDistance(float value)
    { d3dOptions_.shadowCasterDistance=value;Refresh(false); }
    float ShadowSmallObjectThreshold() const
    { return d3dOptions_.shadowSmallObjectWorldSize; }
    void SetShadowSmallObjectThreshold(float value)
    { d3dOptions_.shadowSmallObjectWorldSize=value;Refresh(false); }
    std::size_t MaximumShadowCasterInstances() const
    { return d3dOptions_.maximumShadowCasterInstances; }
    void SetMaximumShadowCasterInstances(std::size_t value)
    { d3dOptions_.maximumShadowCasterInstances=value;Refresh(false); }
    void TogglePerObjectSubmission();
    bool IsPerObjectSubmissionEnabled() const
    { return d3dOptions_.submissionMode==EditorD3D11SubmissionMode::PerObjectDiagnostic; }
    // Captures frame statistics for a fixed window and reports one summary
    // line through the performance-report handler.  The sweep variant also
    // rotates the camera one full turn at the current pitch.
    void StartFrameCapture(double seconds);
    void StartCameraSweep(double seconds);
    bool IsFrameCaptureActive() const { return frameCapture_.Active(); }
    void SetPerformanceReportHandler(std::function<void(const std::string&)> handler)
    { performanceReportHandler_ = std::move(handler); }
    bool FrameSelected();
    void ToggleMoveSnap();
    bool IsMoveSnapEnabled() const { return moveSnapEnabled_; }
    void SetToolMode(EditorToolMode mode);
    EditorToolMode GetToolMode() const { return toolMode_; }
    bool CancelTransientOperation();
    void SetPlacementDescriptor(const EditorAssetDescriptor* descriptor);
    void SetSelectionHandler(std::function<void(const std::string&)> handler)
    { selectionHandler_ = std::move(handler); }
    void SetTransformHandler(std::function<bool(
        const std::string&, const EditorTransform&)> handler)
    { transformHandler_ = std::move(handler); }
    void SetPlacementHandler(std::function<bool(
        EditorToolMode, const EditorTransform&)> handler)
    { placementHandler_ = std::move(handler); }
    void SetCancelToolHandler(std::function<void()> handler)
    { cancelToolHandler_ = std::move(handler); }
    void SetAssetProgressHandler(std::function<void(
        const EditorViewportAssetProgress&)> handler)
    { assetProgressHandler_ = std::move(handler); }

private:
    void OnPaint(wxPaintEvent& event);
    void OnSize(wxSizeEvent& event);
    void OnFocus(wxFocusEvent& event);
    void OnMouseEnter(wxMouseEvent& event);
    void OnMouseLeave(wxMouseEvent& event);
    void OnMouseMove(wxMouseEvent& event);
    void OnMouseButton(wxMouseEvent& event);
    void OnMouseWheel(wxMouseEvent& event);
    void OnKeyDown(wxKeyEvent& event);
    void OnKeyUp(wxKeyEvent& event);
    void OnTimer(wxTimerEvent& event);
    void OnIdle(wxIdleEvent& event);
    void AdvanceCamera();
    void OnEraseBackground(wxEraseEvent& event);
    void OnDestroy(wxWindowDestroyEvent& event);
    bool EnsureD3D11();
    std::string CaptureLabel(const char* kind) const;
    void RecordFrameSample(std::chrono::steady_clock::time_point paintStarted,
        double previewMilliseconds, double overlayBuildMilliseconds);
    void AppendPerformanceLabels(EditorRenderOverlayBatch& overlay) const;
    void PrepareActiveSceneGeometry();
    // Surfaces a click passes through while game-invisible geometry is hidden.
    EditorStaticMeshSurfaceFilter HiddenSurfaceFilter() const;
    void ProcessGeometryDecodeBatch();
    void ReportAssetProgress();

    EditorPreviewScene previewScene_;
    EditorRenderScene sceneSource_;  // as set; renderScene_ applies View filters
    EditorRenderScene renderScene_;
    bool gameInvisibleVisible_ = true;
    std::size_t hiddenHomOccluders_ = 0;
    bool compiledLevelVisible_ = true;
    EditorStaticMeshPickResult lastMeshPick_;
    // renderScene_ from sceneSource_ through the View filters.
    void ApplyViewFilters();
    EditorPreviewRenderer renderer_;
    EditorSoftwareWireframeRenderer wireframeRenderer_;
    EditorD3D11Renderer d3dRenderer_;
    EditorD3D11RenderOptions d3dOptions_;
    EditorRenderOverlayOptions overlayOptions_;
    EditorWireframeFrame wireframeFrame_;
    EditorRenderAssetRegistry* renderAssets_ = nullptr;
    EditorRenderGeometryCache* geometryCache_ = nullptr;
    EditorAssetWorkQueue geometryWorkQueue_;
    std::size_t geometryWorkGeneration_ = 0;
    EditorGeometryDecodeWorker decodeWorker_;
    EditorTextureWorkingSet textureSet_;
    std::size_t textureSceneSignature_ = 0;
    double assetWorkMilliseconds_ = 0.0;
    EditorViewportController controller_;
    wxTimer timer_;
    std::chrono::steady_clock::time_point lastTimerTick_;
    std::chrono::steady_clock::time_point lastPaint_;
    double controllerUpdateMilliseconds_ = 0.0;
    EditorFrameHistory frameHistory_;
    EditorFrameStatisticsCapture frameCapture_;
    bool cameraSweepActive_ = false;
    double cameraSweepStartSeconds_ = 0.0;
    double cameraSweepSeconds_ = 0.0;
    float cameraSweepStartYaw_ = 0.0f;
    float cameraSweepPitch_ = 0.0f;
    std::function<void(const std::string&)> performanceReportHandler_;
    std::function<void(const std::string&)> selectionHandler_;
    std::function<bool(const std::string&, const EditorTransform&)>
        transformHandler_;
    std::function<bool(EditorToolMode, const EditorTransform&)>
        placementHandler_;
    std::function<void()> cancelToolHandler_;
    std::function<void(const EditorViewportAssetProgress&)>
        assetProgressHandler_;
    EditorMoveGizmo moveGizmo_;
    EditorToolMode toolMode_ = EditorToolMode::Select;
    EditorPreviewWorldPoint placementPreview_;
    std::string placementAssetId_;
    std::string placementAssetName_;
    EditorTransform placementDefaults_;
    EditorPreviewKind placementPreviewKind_ = EditorPreviewKind::Marker;
    bool moveSnapEnabled_ = false;
    bool wireframeVisible_ = false;
    bool backfaceCulling_ = true;
    EditorViewportBackend backend_ = EditorViewportBackend::Direct3D11;
    bool d3dAttempted_ = false;
    bool d3dAvailable_ = false;
    std::size_t renderAssetGeneration_ = 0;
    std::string d3dFailure_;
    bool mouseLookCursorHidden_ = false;
};

#endif
