#include "wxEditorViewport.h"

#include "editor_view/IEditorViewportRenderer.h"
#include "editor_view/EditorTreePreviewAdapter.h"
#include "editor_assets/EditorGameDataRoot.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorStaticMeshPicking.h"
#include "editor_app/EditorStartupTimeline.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <utility>
#include <wx/dcbuffer.h>
#include <wx/dcclient.h>

namespace
{
bool MapKey(int keyCode, EditorViewportKey& key)
{
    switch (keyCode)
    {
    case 'W': key = EditorViewportKey::Forward; return true;
    case 'S': key = EditorViewportKey::Backward; return true;
    case 'A': key = EditorViewportKey::Left; return true;
    case 'D': key = EditorViewportKey::Right; return true;
    case 'E': key = EditorViewportKey::Up; return true;
    case 'Q': key = EditorViewportKey::Down; return true;
    default: return false;
    }
}

EditorViewportMouseButton MapButton(int button)
{
    if (button == wxMOUSE_BTN_RIGHT)
        return EditorViewportMouseButton::Right;
    if (button == wxMOUSE_BTN_MIDDLE)
        return EditorViewportMouseButton::Middle;
    return EditorViewportMouseButton::Left;
}

double Milliseconds(std::chrono::steady_clock::time_point start,
    std::chrono::steady_clock::time_point end)
{
    return std::chrono::duration<double, std::milli>(end - start).count();
}

double SecondsNow()
{
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

EditorRenderPoint3D TransformSolidPoint(const EditorGeometryPosition& source,
    const EditorTransform& transform)
{
    const std::array<float,9> b=ComputeEditorTransformBasis(transform);
    return {source.x*b[0]+source.y*b[3]+source.z*b[6]+transform.x,
        source.x*b[1]+source.y*b[4]+source.z*b[7]+transform.y,
        source.x*b[2]+source.y*b[5]+source.z*b[8]+transform.z};
}

bool IsSceneInstanceVisible(const EditorRenderInstance& instance,
    const EditorViewportState& state, float& distance)
{
    const EditorWireframeWorldBounds bounds=
        ComputeEditorWireframeWorldBounds(instance);
    if(!bounds.valid||state.width<=0||state.height<=0) return false;
    const EditorWireframeCamera camera=MakeEditorWireframeCamera(state);
    const EditorWireframeCameraBasis basis=ComputeEditorWireframeCameraBasis(camera);
    const float dx=bounds.center.x-camera.x,dy=bounds.center.y-camera.y,
        dz=bounds.center.z-camera.z;
    const float x=dx*basis.right.x+dy*basis.right.y+dz*basis.right.z;
    const float y=dx*basis.up.x+dy*basis.up.y+dz*basis.up.z;
    const float z=dx*basis.forward.x+dy*basis.forward.y+dz*basis.forward.z;
    distance=z;
    return TestEditorFrustumSphere(MakeEditorViewFrustum(camera),{x,y,z},
        bounds.radius)==EditorFrustumSphereResult::Inside;
}
}

wxEditorViewport::wxEditorViewport(wxWindow* parent) :
    wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxWANTS_CHARS | wxBORDER_NONE),
    controller_(&renderer_), timer_(this)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    controller_.SetPickHandler([this](int x, int y) {
        return renderer_.Pick(static_cast<float>(x), static_cast<float>(y))
            .logicalPath;
    });
    Bind(wxEVT_PAINT, &wxEditorViewport::OnPaint, this);
    Bind(wxEVT_ERASE_BACKGROUND, &wxEditorViewport::OnEraseBackground, this);
    Bind(wxEVT_DESTROY, &wxEditorViewport::OnDestroy, this);
    Bind(wxEVT_SIZE, &wxEditorViewport::OnSize, this);
    Bind(wxEVT_SET_FOCUS, &wxEditorViewport::OnFocus, this);
    Bind(wxEVT_KILL_FOCUS, &wxEditorViewport::OnFocus, this);
    Bind(wxEVT_ENTER_WINDOW, &wxEditorViewport::OnMouseEnter, this);
    Bind(wxEVT_LEAVE_WINDOW, &wxEditorViewport::OnMouseLeave, this);
    Bind(wxEVT_MOTION, &wxEditorViewport::OnMouseMove, this);
    Bind(wxEVT_LEFT_DOWN, &wxEditorViewport::OnMouseButton, this);
    Bind(wxEVT_LEFT_UP, &wxEditorViewport::OnMouseButton, this);
    Bind(wxEVT_RIGHT_DOWN, &wxEditorViewport::OnMouseButton, this);
    Bind(wxEVT_RIGHT_UP, &wxEditorViewport::OnMouseButton, this);
    Bind(wxEVT_MIDDLE_DOWN, &wxEditorViewport::OnMouseButton, this);
    Bind(wxEVT_MIDDLE_UP, &wxEditorViewport::OnMouseButton, this);
    Bind(wxEVT_MOUSEWHEEL, &wxEditorViewport::OnMouseWheel, this);
    Bind(wxEVT_KEY_DOWN, &wxEditorViewport::OnKeyDown, this);
    Bind(wxEVT_KEY_UP, &wxEditorViewport::OnKeyUp, this);
    Bind(wxEVT_TIMER, &wxEditorViewport::OnTimer, this);
    Bind(wxEVT_IDLE, &wxEditorViewport::OnIdle, this);
    // Default preview: historical textures, studio lighting and shadows.
    d3dOptions_.texturedPreview = true;
    timer_.Start(33);
}

const char* EditorViewportPreviewModeName(EditorViewportPreviewMode mode)
{
    switch (mode)
    {
    case EditorViewportPreviewMode::UnlitTextured: return "Unlit Textured";
    case EditorViewportPreviewMode::ShadedTextured: return "Shaded Textured";
    case EditorViewportPreviewMode::ShadedTexturedShadows: return "Shaded Textured + Shadows";
    case EditorViewportPreviewMode::SolidClay: return "Solid Clay";
    case EditorViewportPreviewMode::Wireframe: return "Wireframe";
    }
    return "Unknown";
}

void wxEditorViewport::SetGameDataRoot(const EditorGameDataRoot* root)
{
    textureSet_.Bind(root);
    Refresh(false);
}

void wxEditorViewport::SetPreviewMode(EditorViewportPreviewMode mode)
{
    auto& o = d3dOptions_;
    o.filledMeshes = mode != EditorViewportPreviewMode::Wireframe;
    o.wireframeOverlay = mode == EditorViewportPreviewMode::Wireframe;
    o.texturedPreview = mode != EditorViewportPreviewMode::SolidClay &&
        mode != EditorViewportPreviewMode::Wireframe;
    o.shadedMeshes = mode != EditorViewportPreviewMode::UnlitTextured;
    const bool shadows = mode == EditorViewportPreviewMode::ShadedTexturedShadows ||
        mode == EditorViewportPreviewMode::SolidClay;
    o.shadows = shadows;
    o.shadingMode = shadows ? EditorSolidShadingMode::SmoothSolidShadows :
        EditorSolidShadingMode::SmoothSolid;
    Refresh(false);
}

EditorViewportPreviewMode wxEditorViewport::PreviewMode() const
{
    const auto& o = d3dOptions_;
    if (!o.filledMeshes) return EditorViewportPreviewMode::Wireframe;
    if (!o.texturedPreview) return EditorViewportPreviewMode::SolidClay;
    if (!o.shadedMeshes || o.shadingMode == EditorSolidShadingMode::Unlit)
        return EditorViewportPreviewMode::UnlitTextured;
    return o.shadows && o.shadingMode == EditorSolidShadingMode::SmoothSolidShadows ?
        EditorViewportPreviewMode::ShadedTexturedShadows :
        EditorViewportPreviewMode::ShadedTextured;
}

wxEditorViewport::~wxEditorViewport()
{
    timer_.Stop();
    if (HasCapture())
        ReleaseMouse();
    d3dRenderer_.Shutdown();
}

void wxEditorViewport::ToggleGrid()
{
    controller_.ToggleGrid();
    Refresh(false);
}

void wxEditorViewport::ResetCamera()
{
    controller_.ResetCamera();
    Refresh(false);
}

void wxEditorViewport::FocusViewport()
{
    SetFocus();
}

bool wxEditorViewport::IsGridVisible() const
{
    return controller_.State().gridVisible;
}

void wxEditorViewport::RebuildPreview(
    const EditorTreeModel& model, const std::string& selectedPath)
{
    previewScene_ = BuildEditorPreviewScene(model, selectedPath);
    renderer_.SetScene(&previewScene_);
    controller_.Render();
    Refresh(false);
}

void wxEditorViewport::SetPreviewScene(EditorPreviewScene scene)
{
    previewScene_ = std::move(scene);
    renderer_.SetScene(&previewScene_);
    controller_.Render();
    Refresh(false);
}

void wxEditorViewport::SetRenderScene(EditorRenderScene scene,
    EditorRenderAssetRegistry* assets,
    EditorRenderGeometryCache* geometryCache)
{
    sceneSource_ = std::move(scene);
    renderAssets_ = assets;
    ApplyViewFilters();
    const std::size_t generation = assets ? assets->Generation() : 0;
    if (generation != renderAssetGeneration_)
    {
        d3dRenderer_.ClearGeometryCache();
        renderAssetGeneration_ = generation;
    }
    geometryCache_ = geometryCache;
    // A different set of assets (another level, or objects added or removed)
    // starts a new texture working set: queued and decoded-but-unuploaded
    // textures of the previous scene are dropped; resident ones stay.
    std::vector<std::string> assetIds;
    for (const auto& instance : renderScene_.Instances())
        if (!instance.assetId.empty()) assetIds.push_back(instance.assetId);
    std::sort(assetIds.begin(), assetIds.end());
    assetIds.erase(std::unique(assetIds.begin(), assetIds.end()), assetIds.end());
    std::size_t signature = assetIds.size();
    for (const auto& id : assetIds)
        signature = signature * 1099511628211ull ^ std::hash<std::string>()(id);
    if (signature != textureSceneSignature_)
    {
        textureSceneSignature_ = signature;
        textureSet_.Reset();
    }
    PrepareActiveSceneGeometry();
    d3dRenderer_.Bind(renderAssets_, geometryCache_);
    d3dRenderer_.BindTextures(&textureSet_);
    d3dRenderer_.SetScene(renderScene_);
    Refresh(false);
}

void wxEditorViewport::SetGameInvisibleVisible(bool visible)
{
    if (visible == gameInvisibleVisible_) return;
    gameInvisibleVisible_ = visible;
    d3dOptions_.drawGameInvisibleSurfaces = visible;
    ApplyViewFilters();
    PrepareActiveSceneGeometry();
    d3dRenderer_.SetScene(renderScene_);
    Refresh(false);
}

void wxEditorViewport::SetCompiledLevelVisible(bool visible)
{
    if (visible == compiledLevelVisible_) return;
    compiledLevelVisible_ = visible;
    ApplyViewFilters();
    PrepareActiveSceneGeometry();
    d3dRenderer_.SetScene(renderScene_);
    Refresh(false);
}

void wxEditorViewport::ApplyViewFilters()
{
    hiddenHomOccluders_ = 0;
    renderScene_ = gameInvisibleVisible_ || !renderAssets_ ? sceneSource_ :
        HideEditorHomOccluders(sceneSource_, *renderAssets_, &hiddenHomOccluders_);
    if (!compiledLevelVisible_ && renderAssets_)
        renderScene_ = HideEditorCompiledLevel(renderScene_, *renderAssets_);
}

EditorStaticMeshSurfaceFilter wxEditorViewport::HiddenSurfaceFilter() const
{
    const EditorGameDataRoot* root = textureSet_.Root();
    if (gameInvisibleVisible_ || !root) return {};
    return [root](const EditorStaticAssetGeometry& geometry, std::uint32_t surface)
    { return root->IsGameInvisible(geometry.surfaces[surface]); };
}

void wxEditorViewport::TogglePreviewLabels()
{
    if(overlayOptions_.labels==EditorPreviewLabelPolicy::SelectedOnly)
        SetPreviewLabelPolicy(EditorPreviewLabelPolicy::All);
    else if(overlayOptions_.labels==EditorPreviewLabelPolicy::All)
        SetPreviewLabelPolicy(EditorPreviewLabelPolicy::Off);
    else SetPreviewLabelPolicy(EditorPreviewLabelPolicy::SelectedOnly);
    Refresh(false);
}

void wxEditorViewport::SetPreviewLabelPolicy(EditorPreviewLabelPolicy value)
{
    overlayOptions_.labels=value;
    renderer_.SetLabelsVisible(value!=EditorPreviewLabelPolicy::Off);
    Refresh(false);
}

void wxEditorViewport::ToggleRuntimeMarkers()
{ overlayOptions_.runtimeMarkers=!overlayOptions_.runtimeMarkers; Refresh(false); }
void wxEditorViewport::ToggleGlowMarkers()
{ overlayOptions_.glowMarkers=!overlayOptions_.glowMarkers; Refresh(false); }
void wxEditorViewport::ToggleLightMarkers()
{ overlayOptions_.lightMarkers=!overlayOptions_.lightMarkers; Refresh(false); }
void wxEditorViewport::ToggleUnsupportedBounds()
{ overlayOptions_.unsupportedBounds=!overlayOptions_.unsupportedBounds; Refresh(false); }
void wxEditorViewport::ToggleDepthTestRuntimeMarkers()
{ overlayOptions_.depthTestRuntimeMarkers=!overlayOptions_.depthTestRuntimeMarkers; Refresh(false); }

bool wxEditorViewport::ArePreviewLabelsVisible() const
{
    return overlayOptions_.labels!=EditorPreviewLabelPolicy::Off;
}

void wxEditorViewport::ToggleObjectBounds()
{ renderer_.SetObjectBoundsVisible(!renderer_.ObjectBoundsVisible()); overlayOptions_.objectBounds=renderer_.ObjectBoundsVisible(); controller_.Render(); Refresh(false); }
bool wxEditorViewport::AreObjectBoundsVisible() const { return renderer_.ObjectBoundsVisible(); }
void wxEditorViewport::ToggleRenderAssetDiagnostics()
{ renderer_.SetAssetDiagnosticsVisible(!renderer_.AssetDiagnosticsVisible()); controller_.Render(); Refresh(false); }
bool wxEditorViewport::AreRenderAssetDiagnosticsVisible() const { return renderer_.AssetDiagnosticsVisible(); }
void wxEditorViewport::ToggleRealMeshWireframe()
{ wireframeVisible_ = !wireframeVisible_; Refresh(false); }
void wxEditorViewport::ToggleBackfaceCulling()
{ backfaceCulling_ = !backfaceCulling_; d3dOptions_.backfaceCulling = backfaceCulling_; Refresh(false); }

void wxEditorViewport::SetBackend(EditorViewportBackend backend)
{
    // Frame intervals restart with the new backend instead of spanning it.
    lastPaint_ = {};
    if (backend == EditorViewportBackend::SoftwareDiagnostic)
    {
        d3dRenderer_.Shutdown();
        d3dAttempted_ = false;
        d3dAvailable_ = false;
    }
    backend_ = backend;
    if (backend_ == EditorViewportBackend::Direct3D11 && !EnsureD3D11())
        backend_ = EditorViewportBackend::SoftwareDiagnostic;
    Refresh(false);
}

void wxEditorViewport::ToggleFilledMeshes()
{ d3dOptions_.filledMeshes = !d3dOptions_.filledMeshes; Refresh(false); }
void wxEditorViewport::ToggleShadedMeshes()
{
    d3dOptions_.shadedMeshes = !d3dOptions_.shadedMeshes;
    if(d3dOptions_.shadedMeshes &&
        d3dOptions_.shadingMode==EditorSolidShadingMode::Unlit)
        d3dOptions_.shadingMode=EditorSolidShadingMode::SmoothSolidShadows;
    Refresh(false);
}
void wxEditorViewport::ToggleShadows()
{ d3dOptions_.shadows = !d3dOptions_.shadows; Refresh(false); }

void wxEditorViewport::SetLightingRig(EditorLightingRig rig)
{
    d3dOptions_.studioLighting.rig = rig;
    if (IsUnlit())
    {
        d3dOptions_.shadedMeshes = true;
        d3dOptions_.shadingMode = d3dOptions_.shadows ?
            EditorSolidShadingMode::SmoothSolidShadows : EditorSolidShadingMode::SmoothSolid;
    }
    Refresh(false);
}

void wxEditorViewport::SetUnlit()
{
    d3dOptions_.shadingMode = EditorSolidShadingMode::Unlit;
    Refresh(false);
}

void wxEditorViewport::SetShadowsEnabled(bool value)
{
    // Shadows only exist in the lit Smooth Solid + Shadows path.
    d3dOptions_.shadows = value;
    if (!IsUnlit() && d3dOptions_.shadingMode != EditorSolidShadingMode::Flat)
        d3dOptions_.shadingMode = value ? EditorSolidShadingMode::SmoothSolidShadows :
            EditorSolidShadingMode::SmoothSolid;
    Refresh(false);
}

void wxEditorViewport::SetLightAngles(float azimuthDegrees, float elevationDegrees)
{
    d3dOptions_.studioLighting.keyDirection =
        EditorLightDirectionFromAngles(azimuthDegrees, elevationDegrees);
    Refresh(false);
}
void wxEditorViewport::ToggleWireframeOverlay()
{ d3dOptions_.wireframeOverlay = !d3dOptions_.wireframeOverlay; Refresh(false); }
void wxEditorViewport::ToggleIsolateSelected()
{ d3dOptions_.isolateSelected = !d3dOptions_.isolateSelected; Refresh(false); }

bool wxEditorViewport::EnsureD3D11()
{
    if (d3dRenderer_.IsInitialized()) return true;
    if (d3dAttempted_) return false;
    d3dAttempted_ = true;
    d3dAvailable_ = d3dRenderer_.Initialize(GetHandle(),
        controller_.State().width, controller_.State().height, &d3dFailure_);
    if (d3dAvailable_)
    {
        d3dRenderer_.Bind(renderAssets_, geometryCache_);
        d3dRenderer_.BindTextures(&textureSet_);
        d3dRenderer_.SetScene(renderScene_);
    }
    return d3dAvailable_;
}

void wxEditorViewport::PrepareActiveSceneGeometry()
{
    std::vector<EditorAssetWorkRequest> requests;
    if (!renderAssets_ || !geometryCache_ || !geometryCache_->IsBound())
    {
        geometryWorkQueue_.Cancel();
        geometryWorkGeneration_ = geometryWorkQueue_.Statistics().generation;
        decodeWorker_.Cancel(geometryWorkGeneration_);
        ReportAssetProgress();
        return;
    }
    const auto started = std::chrono::steady_clock::now();
    EditorRenderAssetWorkingSet set;
    set.Rebuild(renderScene_, *renderAssets_);
    struct Priority { bool visible=false; float distance=std::numeric_limits<float>::max(); };
    std::unordered_map<std::string,Priority> priorities;
    for(const auto& instance:renderScene_.Instances())
    {
        if(instance.assetId.empty()||!instance.visible) continue;
        float distance=0.0f;
        const bool visible=IsSceneInstanceVisible(instance,controller_.State(),distance);
        auto& priority=priorities[instance.assetId];
        priority.visible=priority.visible||visible;
        if(visible) priority.distance=(std::min)(priority.distance,distance);
    }
    for (const auto& entry : set.Entries())
    {
        if (!entry.staticGeometry) continue;
        if(geometryCache_->Find(entry.assetId)) continue;
        const auto found=priorities.find(entry.assetId);
        const bool visible=found!=priorities.end()&&found->second.visible;
        const float distance=visible?found->second.distance:
            std::numeric_limits<float>::max();
        requests.push_back({entry.assetId,entry.selected,visible,distance});
    }
    geometryWorkGeneration_ = geometryWorkQueue_.Replace(std::move(requests));
    decodeWorker_.Cancel(geometryWorkGeneration_);
    GetEditorStartupTimeline().RecordOnce(
        EditorStartupPhase::ActiveSceneWorkingSet,
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count());
    ReportAssetProgress();
}

void wxEditorViewport::ProcessGeometryDecodeBatch()
{
    const auto started = std::chrono::steady_clock::now();
    if (!renderAssets_ || !geometryCache_ || !geometryCache_->IsBound()) return;
    // Decoding (file read, parse, normal generation) runs on the worker; the
    // UI thread only stores finished results.  The largest l01_escape assets
    // take seconds to decode, which froze camera input when done here.
    bool stored = false;
    for (EditorGeometryDecodeResult& result : decodeWorker_.Collect())
    {
        if (result.generation != geometryWorkGeneration_ ||
            result.libraryRoot != geometryCache_->Root() ||
            !renderAssets_->Find(result.asset.assetId))
            continue;
        std::string ignored;
        geometryCache_->Store(result.asset, result.status, std::move(result.geometry),
            std::move(result.reason), &ignored);
        GetEditorStartupTimeline().RecordOnce(EditorStartupPhase::GeometryDecoding,
            result.milliseconds);
        stored = true;
    }
    constexpr std::size_t MaximumDecodesInFlight = 2;
    while (decodeWorker_.InFlight() < MaximumDecodesInFlight)
    {
        const std::vector<std::string> next =
            geometryWorkQueue_.Pop(1, geometryWorkGeneration_);
        if (next.empty()) break;
        const EditorRenderObjectAsset* asset = renderAssets_->Find(next.front());
        if (!asset || geometryCache_->Contains(asset->assetId)) continue;
        decodeWorker_.Submit(geometryWorkGeneration_, geometryCache_->Root(), *asset,
            geometryCache_->DecoderLimits());
    }
    assetWorkMilliseconds_ = Milliseconds(started, std::chrono::steady_clock::now());
    if (stored) Refresh(false);
    ReportAssetProgress();
}

void wxEditorViewport::ReportAssetProgress()
{
    if (!assetProgressHandler_) return;
    const auto& queue = geometryWorkQueue_.Statistics();
    EditorViewportAssetProgress progress;
    progress.sceneGeneration = queue.generation;
    progress.geometryQueued = queue.queued;
    const std::size_t inFlight = decodeWorker_.InFlight();
    progress.geometryDecoded = queue.completed > inFlight ? queue.completed - inFlight : 0;
    progress.gpuResident = d3dRenderer_.Diagnostics().residentAssets;
    const auto& textures = textureSet_.Statistics();
    progress.texturesRequested = textures.records;
    progress.texturesPending = textures.queued + textures.loading;
    progress.texturesLoaded = textures.ready + textures.resident;
    progress.texturesFailed = textures.missing + textures.unsupported +
        textures.malformed + textures.invalid;
    progress.texturesUnavailable = textures.unavailable != 0;
    assetProgressHandler_(progress);
}

bool wxEditorViewport::FrameSelected()
{
    const EditorPreviewObject* selected =
        previewScene_.FindByLogicalPath(previewScene_.SelectedPath());
    if (!selected)
        return false;
    const EditorRenderInstance* renderInstance = nullptr;
    for (const EditorRenderInstance& candidate : renderScene_.Instances())
        if (candidate.logicalPath == previewScene_.SelectedPath())
        {
            renderInstance = &candidate;
            break;
        }
    const EditorWireframeWorldBounds bounds = renderInstance
        ? ComputeEditorWireframeWorldBounds(*renderInstance)
        : EditorWireframeWorldBounds{};
    EditorCameraFramingTarget target;
    if (bounds.valid)
        target = MakeEditorCameraFramingTarget(bounds);
    else
    {
        target.x = selected->x;
        target.y = selected->y;
        target.z = selected->z;
        target.radius = (std::max)({selected->sizeX, selected->sizeY,
            selected->sizeZ}) * 0.5f;
    }
    // Decoded static meshes (terrain, buildings) between the camera and the
    // object make framing try a higher or different viewpoint.
    controller_.FrameCameraOn(target, geometryCache_
        ? MakeEditorStaticMeshFramingOcclusion(renderScene_, *geometryCache_,
            previewScene_.SelectedPath())
        : EditorCameraFramingOcclusion{});
    Refresh(false);
    return true;
}

void wxEditorViewport::ToggleMoveSnap()
{
    moveSnapEnabled_ = !moveSnapEnabled_;
}

bool wxEditorViewport::CancelTransientOperation()
{
    if (!moveGizmo_.Active())
        return false;
    EditorPreviewObject* selected =
        previewScene_.FindByLogicalPath(previewScene_.SelectedPath());
    if (selected)
    {
        const EditorTransform& start = moveGizmo_.Start();
        selected->x = start.x;
        selected->y = start.y;
        selected->z = start.z;
    }
    moveGizmo_.Cancel();
    renderer_.SetActiveGizmoAxis(EditorGizmoAxis::None);
    controller_.Render();
    Refresh(false);
    return true;
}

void wxEditorViewport::SetToolMode(EditorToolMode mode)
{
    CancelTransientOperation();
    toolMode_ = mode;
    placementPreview_ = {};
    renderer_.SetPlacementPreview(placementPreview_);
    renderer_.SetGizmoVisible(mode == EditorToolMode::Move);
    SetCursor(mode == EditorToolMode::PlaceObject ||
        mode == EditorToolMode::PlaceLight || mode == EditorToolMode::PlaceAsset
        ? wxCursor(wxCURSOR_CROSS) : wxNullCursor);
    controller_.Render();
    Refresh(false);
}

void wxEditorViewport::SetPlacementDescriptor(
    const EditorAssetDescriptor* descriptor)
{
    placementAssetId_ = descriptor ? descriptor->id : std::string();
    placementAssetName_ = descriptor ? descriptor->displayName : std::string();
    placementDefaults_ = descriptor
        ? descriptor->defaultTransform : EditorTransform{};
    placementPreviewKind_ = descriptor
        ? descriptor->previewKind : EditorPreviewKind::Marker;
    renderer_.SetPlacementPreviewKind(placementPreviewKind_);
}

void wxEditorViewport::OnPaint(wxPaintEvent&)
{
    const auto firstFrameStarted = std::chrono::steady_clock::now();
    wxPaintDC dc(this);
    // Every presented frame advances the camera to "now".  Advancing only in
    // the timer/idle paths let mouse-move repaints present duplicate views
    // between vsyncs, which made manual mouse-look judder.
    AdvanceCamera();
    const auto previewStarted = std::chrono::steady_clock::now();
    const EditorViewportState& state = controller_.State();
    controller_.Render();
    const double previewMilliseconds = Milliseconds(previewStarted,
        std::chrono::steady_clock::now());
    bool d3dFrame = backend_ == EditorViewportBackend::Direct3D11 &&
        EnsureD3D11();
    if (d3dFrame)
    {
        d3dOptions_.backfaceCulling = backfaceCulling_;
        overlayOptions_.grid=state.gridVisible;
        overlayOptions_.gizmo=toolMode_==EditorToolMode::Move;
        const auto overlayStarted=std::chrono::steady_clock::now();
        EditorRenderOverlayBatch overlay=BuildEditorRenderOverlay(
            previewScene_,renderScene_,MakeEditorRenderFrameContext(state),
            overlayOptions_);
        const double overlayBuildMilliseconds = Milliseconds(overlayStarted,
            std::chrono::steady_clock::now());
        if(renderer_.AssetDiagnosticsVisible())
            AppendPerformanceLabels(overlay);
        // Legend for View > Material Debug, bottom left of the viewport.
        if(d3dOptions_.materialDebug!=EditorMaterialDebugMode::Off)
        {
            const auto mode=d3dOptions_.materialDebug;
            std::string legend=std::string("Material Debug: ")+ToString(mode)+" - "+
                (d3dOptions_.texturedPreview?EditorMaterialDebugLegend(mode):
                    "inactive in Solid Clay / Wireframe preview");
            overlay.labels.push_back({std::move(legend),8.0f,
                (std::max)(static_cast<float>(state.height)-22.0f,8.0f),0.0f,true,2000000});
        }
        if(d3dOptions_.showSelectedVertexNormals && geometryCache_)
        {
            constexpr std::size_t MaximumNormalLines=256;
            for(const auto& instance:renderScene_.Instances())
            {
                if(!instance.selected) continue;
                const auto* geometry=geometryCache_->Find(instance.assetId);
                std::array<float,9> normalMatrix{};
                if(!geometry||!ComputeEditorNormalMatrix(instance.transform,normalMatrix))
                    break;
                std::size_t emitted=0;
                for(const auto& mesh:geometry->meshes)
                    for(const auto& vertex:mesh.buffer.renderVertices)
                    {
                        if(emitted>=MaximumNormalLines) break;
                        EditorGeometryNormal normal;
                        if(!TransformEditorNormal(normalMatrix,vertex.normal,normal)) continue;
                        const auto first=TransformSolidPoint(vertex.position,instance.transform);
                        EditorRenderLine3D line;line.first=first;
                        line.second={first.x+normal.x*0.20f,first.y+normal.y*0.20f,
                            first.z+normal.z*0.20f};
                        line.style=EditorRenderOverlayStyle::Selected;
                        line.depthTest=true;line.selected=true;
                        overlay.lines.push_back(line);++emitted;
                    }
                break;
            }
        }
        if (d3dRenderer_.Render(state, d3dOptions_,overlay))
        {
            RecordFrameSample(firstFrameStarted, previewMilliseconds,
                overlayBuildMilliseconds);
            GetEditorStartupTimeline().RecordOnce(
                EditorStartupPhase::FirstViewportFrame,
                std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - firstFrameStarted).count());
            ReportAssetProgress();
            return;
        }
        else
        {
            d3dRenderer_.Shutdown();
            d3dAvailable_ = false;
            backend_ = EditorViewportBackend::SoftwareDiagnostic;
            d3dFrame = false;
        }
    }
    if (!d3dFrame)
    {
        dc.SetBackground(wxBrush(wxColour(34, 38, 42)));
        dc.Clear();
    }

    if (state.gridVisible)
    {
        dc.SetPen(wxPen(wxColour(52, 58, 63)));
        constexpr int spacing = 32;
        for (int x = state.width / 2 % spacing; x < state.width; x += spacing)
            dc.DrawLine(x, 0, x, state.height);
        for (int y = state.height / 2 % spacing; y < state.height; y += spacing)
            dc.DrawLine(0, y, state.width, y);
        dc.SetPen(wxPen(wxColour(72, 80, 86)));
        dc.DrawLine(state.width / 2, 0, state.width / 2, state.height);
        dc.DrawLine(0, state.height / 2, state.width, state.height / 2);
    }

    if (!d3dFrame && wireframeVisible_ && renderAssets_ && geometryCache_)
        wireframeFrame_ = wireframeRenderer_.Render(renderScene_,
            *renderAssets_, *geometryCache_,
            MakeEditorWireframeCamera(state), backfaceCulling_, {}, false);
    else
        wireframeFrame_ = {};
    for (const EditorWireframeLine& line : wireframeFrame_.lines)
    {
        dc.SetPen(wxPen(line.selected ? wxColour(255, 145, 55)
            : wxColour(90, 205, 220), line.selected ? 2 : 1));
        dc.DrawLine(static_cast<int>(line.x1), static_cast<int>(line.y1),
            static_cast<int>(line.x2), static_cast<int>(line.y2));
    }
    for (const EditorViewportPrimitive& primitive :
        renderer_.DrawList().Primitives())
    {
        wxColour colour(160, 175, 185);
        if (primitive.style == EditorViewportStyle::Light)
            colour = wxColour(245, 210, 90);
        else if (primitive.style == EditorViewportStyle::Spawn)
            colour = wxColour(100, 210, 145);
        else if (primitive.style == EditorViewportStyle::Selected)
            colour = wxColour(255, 145, 55);
        else if (primitive.style == EditorViewportStyle::Label)
            colour = wxColour(215, 220, 225);
        else if (primitive.style == EditorViewportStyle::GizmoX)
            colour = wxColour(225, 70, 70);
        else if (primitive.style == EditorViewportStyle::GizmoZ)
            colour = wxColour(70, 145, 235);
        else if (primitive.style == EditorViewportStyle::GizmoActive)
            colour = wxColour(255, 225, 70);
        else if (primitive.style == EditorViewportStyle::Placement)
            colour = wxColour(90, 230, 180);
        dc.SetPen(wxPen(colour,
            primitive.style == EditorViewportStyle::Selected ? 2 : 1));
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        switch (primitive.type)
        {
        case EditorViewportPrimitiveType::Line:
            dc.DrawLine(static_cast<int>(primitive.x1),
                static_cast<int>(primitive.y1), static_cast<int>(primitive.x2),
                static_cast<int>(primitive.y2));
            break;
        case EditorViewportPrimitiveType::Rectangle:
            dc.DrawRectangle(static_cast<int>(primitive.x1),
                static_cast<int>(primitive.y1),
                static_cast<int>(primitive.x2 - primitive.x1),
                static_cast<int>(primitive.y2 - primitive.y1));
            break;
        case EditorViewportPrimitiveType::Circle:
            dc.DrawCircle(static_cast<int>(primitive.x1),
                static_cast<int>(primitive.y1),
                static_cast<int>(primitive.radius));
            break;
        case EditorViewportPrimitiveType::Text:
            dc.SetTextForeground(colour);
            dc.DrawText(wxString::FromUTF8(primitive.text),
                static_cast<int>(primitive.x1), static_cast<int>(primitive.y1));
            break;
        }
    }
    dc.SetTextForeground(wxColour(205, 213, 220));
    dc.DrawText(d3dFrame ? "Direct3D 11 renderer" :
        (wireframeVisible_ ? "Software wireframe renderer" :
            "Real mesh wireframe disabled"), 12, 12);
    dc.DrawText(wxString::Format("Size: %d x %d", state.width, state.height),
        12, 34);
    dc.DrawText(wxString::Format("Mouse: %d, %d  Focus: %s",
        state.mouseX, state.mouseY, state.focused ? "yes" : "no"), 12, 54);
    dc.DrawText(wxString::Format(
        "Camera: (%.2f, %.2f, %.2f) yaw %.1f pitch %.1f speed %.1f",
        state.camera.x, state.camera.y, state.camera.z, state.camera.yaw,
        state.camera.pitch, state.camera.movementSpeed), 12, 74);
    dc.DrawText("Tool: " + wxString::FromUTF8(EditorToolModeName(toolMode_)),
        12, 94);
    if (d3dFrame)
    {
        const auto& value = d3dRenderer_.Diagnostics();
        dc.DrawText(wxString::Format(
            "D3D11: %s frame=%.2fms workset=%zu resident=%zu uploads=%zu draws=%zu shaded=%zu triangles=%zu shadow=%s casters=%zu receivers=%zu draws=%zu map=%zu world=%.0f texel=%.3f fallback=%zu",
            wxString::FromUTF8(value.status), value.cpuFrameMilliseconds,
            value.workingSetAssets, value.residentAssets,
            value.uploadsThisFrame, value.drawCalls, value.shadedInstances,
            value.trianglesSubmitted,value.shadowsEnabled?"on":"off",
            value.shadowCasters,value.shadowReceivers,
            value.shadowDrawCalls,value.shadowMapSize,value.shadowWorldSize,
            value.shadowTexelWorldSize,
            value.fallbackBounds), 12, 114);
        if(value.selectedNormalCount)
            dc.DrawText(wxString::Format(
                "Normals: count=%zu distinct=%zu zero=%zu min=(%.2f,%.2f,%.2f) max=(%.2f,%.2f,%.2f) avg=(%.2f,%.2f,%.2f) %s",
                value.selectedNormalCount,value.selectedDistinctNormalDirections,
                value.selectedZeroLengthNormals,value.selectedNormalMinimum.x,
                value.selectedNormalMinimum.y,value.selectedNormalMinimum.z,
                value.selectedNormalMaximum.x,value.selectedNormalMaximum.y,
                value.selectedNormalMaximum.z,value.selectedNormalAverage.x,
                value.selectedNormalAverage.y,value.selectedNormalAverage.z,
                wxString::FromUTF8(value.normalInputLayout)),12,134);
    }
    else if (wireframeVisible_)
        dc.DrawText(wxString::Format(
            "Wireframe: visible=%zu decoded=%zu triangles=%zu lines=%zu culled=%zu fallback=%zu budget_skip=%zu failures=%zu",
            wireframeFrame_.statistics.visibleInstances,
            wireframeFrame_.statistics.decodedAssets,
            wireframeFrame_.statistics.trianglesSubmitted,
            wireframeFrame_.statistics.linesDrawn,
            wireframeFrame_.statistics.culledInstances,
            wireframeFrame_.statistics.fallbackBounds,
            wireframeFrame_.statistics.budgetSkippedObjects,
            wireframeFrame_.statistics.decodeFailures), 12, 114);
    if (wireframeVisible_ && wireframeFrame_.selectedDiagnostic.present)
    {
        const auto& diagnostic = wireframeFrame_.selectedDiagnostic;
        const auto& camera = MakeEditorWireframeCamera(state);
        dc.DrawText(wxString::Format(
            "Selected: %s asset=%s resolved=%d ready=%s cull=%s",
            wxString::FromUTF8(diagnostic.logicalPath),
            wxString::FromUTF8(diagnostic.assetId), diagnostic.assetResolved,
            ToString(diagnostic.readiness), ToString(diagnostic.cullReason)),
            12, 134);
        dc.DrawText(wxString::Format(
            "Object pos=(%.2f,%.2f,%.2f) local=[(%.2f,%.2f,%.2f)-(%.2f,%.2f,%.2f)]",
            diagnostic.transform.x, diagnostic.transform.y, diagnostic.transform.z,
            diagnostic.objectBounds.minX, diagnostic.objectBounds.minY,
            diagnostic.objectBounds.minZ, diagnostic.objectBounds.maxX,
            diagnostic.objectBounds.maxY, diagnostic.objectBounds.maxZ), 12, 154);
        dc.DrawText(wxString::Format(
            "World center=(%.2f,%.2f,%.2f) bounds=[(%.2f,%.2f,%.2f)-(%.2f,%.2f,%.2f)]",
            diagnostic.worldBounds.center.x, diagnostic.worldBounds.center.y,
            diagnostic.worldBounds.center.z, diagnostic.worldBounds.minimum.x,
            diagnostic.worldBounds.minimum.y, diagnostic.worldBounds.minimum.z,
            diagnostic.worldBounds.maximum.x, diagnostic.worldBounds.maximum.y,
            diagnostic.worldBounds.maximum.z), 12, 174);
        dc.DrawText(wxString::Format(
            "Camera=(%.2f,%.2f,%.2f) yaw=%.1f pitch=%.1f view-center=(%.2f,%.2f,%.2f) near/far=%.2f/%.0f",
            camera.x, camera.y, camera.z, camera.yawDegrees,
            camera.pitchDegrees, diagnostic.cameraSpaceCenter.x,
            diagnostic.cameraSpaceCenter.y, diagnostic.cameraSpaceCenter.z,
            camera.nearPlane, camera.farPlane), 12, 194);
        dc.DrawText(wxString::Format(
            "Basis R=(%.2f,%.2f,%.2f) U=(%.2f,%.2f,%.2f) F=(%.2f,%.2f,%.2f)",
            diagnostic.cameraBasis.right.x, diagnostic.cameraBasis.right.y,
            diagnostic.cameraBasis.right.z, diagnostic.cameraBasis.up.x,
            diagnostic.cameraBasis.up.y, diagnostic.cameraBasis.up.z,
            diagnostic.cameraBasis.forward.x, diagnostic.cameraBasis.forward.y,
            diagnostic.cameraBasis.forward.z), 12, 214);
    }
    if (placementPreview_.valid)
    {
        dc.DrawText(wxString::Format("Place: %.2f, %.2f, %.2f",
            placementPreview_.x, placementPreview_.y, placementPreview_.z),
            12, wireframeVisible_ ? 234 : 114);
        if (!placementAssetName_.empty())
            dc.DrawText("Asset: " + wxString::FromUTF8(placementAssetName_ +
                " (" + placementAssetId_ + ")"), 12,
                wireframeVisible_ ? 254 : 134);
    }
}

std::string wxEditorViewport::SelectedAssetId() const
{
    for (const auto& instance : renderScene_.Instances())
        if (instance.selected && !instance.assetId.empty()) return instance.assetId;
    return {};
}

void wxEditorViewport::OnSize(wxSizeEvent& event)
{
    const wxSize size = event.GetSize();
    controller_.OnResize(size.GetWidth(), size.GetHeight());
    // Minimized or resizing windows draw nothing; do not count that gap as
    // a frame interval.
    lastPaint_ = {};
    if (d3dRenderer_.IsInitialized())
    {
        std::string reason;
        if (!d3dRenderer_.Resize(size.GetWidth(), size.GetHeight(), &reason))
        {
            d3dFailure_ = reason;
            d3dRenderer_.Shutdown();
            backend_ = EditorViewportBackend::SoftwareDiagnostic;
            d3dAvailable_ = false;
        }
    }
    Refresh(false);
    event.Skip();
}

void wxEditorViewport::OnEraseBackground(wxEraseEvent&)
{
    // D3D clears its swap-chain target; suppress the native erase to avoid flicker.
}

void wxEditorViewport::OnDestroy(wxWindowDestroyEvent& event)
{
    timer_.Stop();
    geometryWorkQueue_.Cancel();
    decodeWorker_.Stop();
    if (HasCapture())
        ReleaseMouse();
    d3dRenderer_.Shutdown();
    event.Skip();
}

void wxEditorViewport::OnFocus(wxFocusEvent& event)
{
    const bool focused = event.GetEventType() == wxEVT_SET_FOCUS;
    controller_.OnFocusChanged(focused);
    if (!focused)
    {
        if (HasCapture())
            ReleaseMouse();
        if (mouseLookCursorHidden_)
        {
            SetCursor(wxNullCursor);
            mouseLookCursorHidden_ = false;
        }
    }
    Refresh(false);
    event.Skip();
}

void wxEditorViewport::OnMouseEnter(wxMouseEvent& event)
{
    controller_.OnMouseEnter();
    event.Skip();
}

void wxEditorViewport::OnMouseLeave(wxMouseEvent& event)
{
    if (!HasCapture())
        controller_.OnMouseLeave();
    Refresh(false);
    event.Skip();
}

void wxEditorViewport::OnMouseMove(wxMouseEvent& event)
{
    controller_.OnMouseMove(event.GetX(), event.GetY());
    if (moveGizmo_.Active())
    {
        EditorPreviewObject* selected =
            previewScene_.FindByLogicalPath(previewScene_.SelectedPath());
        if (selected)
        {
            const EditorTransform preview = moveGizmo_.Update(
                event.GetX(), event.GetY(), moveSnapEnabled_);
            selected->x = preview.x;
            selected->y = preview.y;
            selected->z = preview.z;
            controller_.Render();
        }
    }
    else if (toolMode_ == EditorToolMode::PlaceObject ||
        toolMode_ == EditorToolMode::PlaceLight ||
        toolMode_ == EditorToolMode::PlaceAsset)
    {
        const EditorPreviewProjectionContext projection =
            MakeEditorPreviewProjectionContext(controller_.State(),
                controller_.State().width, controller_.State().height);
        placementPreview_ = UnprojectEditorPreviewToGround(
            static_cast<float>(event.GetX()), static_cast<float>(event.GetY()),
            projection, placementDefaults_.y,
            moveSnapEnabled_);
        renderer_.SetPlacementPreview(placementPreview_);
        controller_.Render();
    }
    Refresh(false);
    event.Skip();
}

void wxEditorViewport::OnMouseButton(wxMouseEvent& event)
{
    SetFocus();
    const bool pressed = event.ButtonDown();
    const bool left = event.GetButton() == wxMOUSE_BTN_LEFT;
    if (pressed && left)
    {
        if (toolMode_ == EditorToolMode::PlaceObject ||
            toolMode_ == EditorToolMode::PlaceLight ||
            toolMode_ == EditorToolMode::PlaceAsset)
        {
            const EditorViewportState& state = controller_.State();
            const EditorPreviewProjectionContext projection =
                MakeEditorPreviewProjectionContext(
                    state, state.width, state.height);
            placementPreview_ = UnprojectEditorPreviewToGround(
                static_cast<float>(event.GetX()),
                static_cast<float>(event.GetY()), projection,
                placementDefaults_.y,
                moveSnapEnabled_);
            renderer_.SetPlacementPreview(placementPreview_);
            if (placementPreview_.valid && placementHandler_)
            {
                EditorTransform transform;
                transform.x = placementPreview_.x;
                transform.y = placementPreview_.y;
                transform.z = placementPreview_.z;
                placementHandler_(toolMode_, transform);
            }
        }
        else
        {
        const EditorPreviewProjectedPoint origin = renderer_.SelectedPoint();
        const EditorPreviewObject* selected =
            previewScene_.FindByLogicalPath(previewScene_.SelectedPath());
        const EditorGizmoAxis axis = origin.visible
            ? moveGizmo_.Hit(origin.x, origin.y,
                static_cast<float>(event.GetX()),
                static_cast<float>(event.GetY()))
            : EditorGizmoAxis::None;
        if (toolMode_ == EditorToolMode::Move &&
            axis != EditorGizmoAxis::None && selected)
        {
            EditorTransform start;
            start.x = selected->x;
            start.y = selected->y;
            start.z = selected->z;
            moveGizmo_.Begin(axis, event.GetX(), event.GetY(), start);
            renderer_.SetActiveGizmoAxis(axis);
        }
        else if (selectionHandler_)
        {
            const EditorStaticMeshPickResult meshPick = geometryCache_
                ? PickEditorStaticMesh(renderScene_,*geometryCache_,
                    controller_.State(),static_cast<float>(event.GetX()),
                    static_cast<float>(event.GetY()),d3dOptions_.backfaceCulling,
                    HiddenSurfaceFilter())
                : EditorStaticMeshPickResult{};
            lastMeshPick_ = meshPick;
            selectionHandler_(meshPick.hit ? meshPick.logicalPath :
                controller_.OnPrimaryClick(event.GetX(),event.GetY()));
        }
        }
    }
    else if (!pressed && left && moveGizmo_.Active())
    {
        const std::string path = previewScene_.SelectedPath();
        const EditorPreviewObject* selected =
            previewScene_.FindByLogicalPath(path);
        EditorTransform result = moveGizmo_.Start();
        if (selected)
        {
            result.x = selected->x;
            result.y = selected->y;
            result.z = selected->z;
        }
        moveGizmo_.Cancel();
        renderer_.SetActiveGizmoAxis(EditorGizmoAxis::None);
        if (transformHandler_ && !result.NearlyEquals(moveGizmo_.Start()))
            transformHandler_(path, result);
    }
    controller_.OnMouseButton(MapButton(event.GetButton()), pressed);
    if (pressed && !HasCapture())
        CaptureMouse();
    else if (!event.LeftIsDown() && !event.RightIsDown() &&
        !event.MiddleIsDown() && HasCapture())
        ReleaseMouse();
    if (event.GetButton() == wxMOUSE_BTN_RIGHT)
    {
        if (pressed && !mouseLookCursorHidden_)
        {
            SetCursor(wxCursor(wxCURSOR_BLANK));
            mouseLookCursorHidden_ = true;
        }
        else if (!pressed && mouseLookCursorHidden_)
        {
            SetCursor(wxNullCursor);
            mouseLookCursorHidden_ = false;
        }
    }
    Refresh(false);
    event.Skip();
}

void wxEditorViewport::OnMouseWheel(wxMouseEvent& event)
{
    controller_.OnMouseWheel(event.GetWheelRotation());
    Refresh(false);
    event.Skip();
}

void wxEditorViewport::OnKeyDown(wxKeyEvent& event)
{
    if (event.GetKeyCode() == WXK_ESCAPE)
    {
        if (CancelTransientOperation())
            return;
        if (toolMode_ != EditorToolMode::Select && cancelToolHandler_)
        {
            cancelToolHandler_();
            return;
        }
    }
    EditorViewportKey key;
    if (MapKey(event.GetKeyCode(), key))
    {
        controller_.OnKeyDown(key);
        return;
    }
    event.Skip();
}

void wxEditorViewport::OnKeyUp(wxKeyEvent& event)
{
    EditorViewportKey key;
    if (MapKey(event.GetKeyCode(), key))
    {
        controller_.OnKeyUp(key);
        return;
    }
    event.Skip();
}

void wxEditorViewport::AdvanceCamera()
{
    // Camera time is wall-clock based, so the timer and the idle loop can
    // both advance it without changing motion speed.
    const auto now=std::chrono::steady_clock::now();
    double delta=0.033;
    if(lastTimerTick_.time_since_epoch().count()!=0)
        delta=std::chrono::duration<double>(now-lastTimerTick_).count();
    lastTimerTick_=now;
    delta=(std::clamp)(delta,0.0,0.10);
    controller_.Tick(delta);
    if(cameraSweepActive_)
    {
        const double fraction=(std::min)(1.0,
            (SecondsNow()-cameraSweepStartSeconds_)/cameraSweepSeconds_);
        controller_.SetCameraOrientation(cameraSweepStartYaw_+
            static_cast<float>(360.0*fraction),cameraSweepPitch_);
        if(fraction>=1.0) cameraSweepActive_=false;
    }
    controllerUpdateMilliseconds_=Milliseconds(now,std::chrono::steady_clock::now());
}

void wxEditorViewport::OnTimer(wxTimerEvent&)
{
    // Texture files are read and decoded on the working set thread; this
    // only stores finished results and hands out queued work.
    if (textureSet_.Pump()) ReportAssetProgress();
    ProcessGeometryDecodeBatch();
    Refresh(false);
}

void wxEditorViewport::OnIdle(wxIdleEvent& event)
{
    event.Skip();
    // While the camera moves, paint as soon as input is drained; Present
    // waits for vertical blank, so this runs at the display refresh rate
    // instead of the 33 ms timer.  Idle viewports fall back to the timer.
    if(backend_!=EditorViewportBackend::Direct3D11||!d3dRenderer_.IsInitialized()||
        !IsShownOnScreen()||d3dRenderer_.Diagnostics().presentOccluded||
        !(controller_.IsAnimating()||cameraSweepActive_))
        return;
    if(lastPaint_.time_since_epoch().count()!=0&&
        Milliseconds(lastPaint_,std::chrono::steady_clock::now())<2.0)
    {
        // Guard against a present that returns without waiting.
        wxMilliSleep(1);
        event.RequestMore();
        return;
    }
    Refresh(false);
    Update();
    event.RequestMore();
}

void wxEditorViewport::TogglePerObjectSubmission()
{
    d3dOptions_.submissionMode=IsPerObjectSubmissionEnabled()?
        EditorD3D11SubmissionMode::Instanced:
        EditorD3D11SubmissionMode::PerObjectDiagnostic;
    Refresh(false);
}

std::string wxEditorViewport::CaptureLabel(const char* kind) const
{
    return std::string(kind)+" ["+EditorViewportPreviewModeName(PreviewMode())+", "+
        (IsPerObjectSubmissionEnabled()?"per-object":"instanced")+", shadows "+
        (d3dOptions_.shadows?"on":"off")+", small-cull "+
        (d3dOptions_.smallObjectCulling?"on":"off")+", "+
        std::to_string(controller_.State().width)+"x"+
        std::to_string(controller_.State().height)+"]";
}

void wxEditorViewport::StartFrameCapture(double seconds)
{
    cameraSweepActive_=false;
    // Measure the first interval from the capture start, not from whatever
    // paint happened before it.
    lastPaint_=std::chrono::steady_clock::now();
    frameCapture_.Begin(CaptureLabel("Frame capture"),seconds,SecondsNow());
    Refresh(false);
}

void wxEditorViewport::StartCameraSweep(double seconds)
{
    cameraSweepSeconds_=(std::max)(1.0,seconds);
    cameraSweepStartSeconds_=SecondsNow();
    cameraSweepStartYaw_=controller_.State().camera.yaw;
    cameraSweepPitch_=controller_.State().camera.pitch;
    cameraSweepActive_=true;
    lastPaint_=std::chrono::steady_clock::now();
    frameCapture_.Begin(CaptureLabel("Camera sweep 360 deg"),cameraSweepSeconds_,
        cameraSweepStartSeconds_);
    Refresh(false);
}

void wxEditorViewport::RecordFrameSample(
    std::chrono::steady_clock::time_point paintStarted,
    double previewMilliseconds, double overlayBuildMilliseconds)
{
    const auto& d=d3dRenderer_.Diagnostics();
    EditorFrameSample sample;
    // Unknown after a reset (resize, minimize, backend switch): excluded from
    // the distributions, which ignore non-finite values.
    sample.intervalMilliseconds=lastPaint_.time_since_epoch().count()!=0?
        Milliseconds(lastPaint_,paintStarted):std::numeric_limits<double>::quiet_NaN();
    lastPaint_=paintStarted;
    sample.controllerMilliseconds=controllerUpdateMilliseconds_;
    sample.assetWorkMilliseconds=assetWorkMilliseconds_;
    sample.previewMilliseconds=previewMilliseconds;
    sample.overlayBuildMilliseconds=overlayBuildMilliseconds;
    sample.rendererMilliseconds=d.cpuFrameMilliseconds;
    sample.mainCullMilliseconds=d.mainCullMilliseconds;
    sample.mainBatchMilliseconds=d.mainBatchMilliseconds;
    sample.shadowSelectionMilliseconds=d.shadowSelectionMilliseconds;
    sample.shadowBatchMilliseconds=d.shadowBatchMilliseconds;
    sample.geometryUploadMilliseconds=d.geometryUploadMilliseconds;
    sample.instanceUploadMilliseconds=d.instanceUploadMilliseconds;
    sample.shadowSubmissionMilliseconds=d.shadowSubmissionMilliseconds;
    sample.mainSubmissionMilliseconds=d.mainSubmissionMilliseconds+
        d.wireframeSubmissionMilliseconds;
    sample.overlayDrawMilliseconds=d.overlayLineMilliseconds;
    sample.labelMilliseconds=d.labelMilliseconds;
    sample.presentMilliseconds=d.presentMilliseconds;
    if(d.gpuTimingValid)
    {
        sample.gpuFrameMilliseconds=d.gpuFrameMilliseconds;
        sample.gpuShadowMilliseconds=d.gpuShadowMilliseconds;
        sample.gpuMainMilliseconds=d.gpuMainMilliseconds;
    }
    sample.instancesDrawn=d.instancesDrawn;
    sample.mainDrawCalls=d.mainInstancedDrawCalls;
    sample.shadowDrawCalls=d.shadowDrawCalls;
    sample.shadowCasters=d.shadowCasters;
    sample.triangles=d.trianglesSubmitted;
    sample.shadowTriangles=d.shadowTrianglesSubmitted;
    sample.geometryUploads=d.uploadsThisFrame;
    sample.instanceMaps=d.instanceMaps;
    sample.materialDraws=d.materialDraws;
    sample.textureBinds=d.textureBinds;
    sample.texturedSlots=d.texturedSlots;
    sample.pendingTextureSlots=d.pendingTextureSlots;
    sample.fallbackSlots=d.missingTextureSlots+d.unsupportedTextureSlots+
        d.unsupportedMaterialSlots+d.noUvSlots+d.unassignedSlots;
    sample.textureUploads=d.textureUploadsThisFrame;
    sample.cameraOnly=d.cameraOnlyFrame;
    sample.paintMilliseconds=Milliseconds(paintStarted,std::chrono::steady_clock::now());
    frameHistory_.Add(sample);
    if(frameCapture_.Add(sample,SecondsNow()))
    {
        cameraSweepActive_=false;
        if(performanceReportHandler_) performanceReportHandler_(frameCapture_.Summary());
    }
}

void wxEditorViewport::AppendPerformanceLabels(EditorRenderOverlayBatch& overlay) const
{
    // Values describe the previous completed frame; the label texture is part
    // of the frame being built.  The line count is fixed and small.
    const auto& d=d3dRenderer_.Diagnostics();
    const auto interval=frameHistory_.Interval();
    const auto paint=frameHistory_.Paint();
    const auto gpu=frameHistory_.Gpu();
    // Short lines so the overlay stays readable in a narrow docked viewport.
    std::vector<std::string> lines;
    const auto add=[&lines](const wxString& text){ lines.push_back(text.ToStdString()); };
    add(wxString::Format("%s | %s | camera-only %s",wxString::FromUTF8(d.status),
        IsPerObjectSubmissionEnabled()?"per-object A/B":
            (d.usingFallbackInstancing?"instanced (chunk fallback)":"instanced"),
        d.cameraOnlyFrame?"yes":"no"));
    add(wxString::Format("Last %zu frames: interval avg %.1f p95 %.1f max %.1f ms",
        frameHistory_.Count(),interval.average,interval.p95,interval.maximum));
    add(wxString::Format("Paint avg %.2f p95 %.2f | GPU avg %.2f p95 %.2f ms",
        paint.average,paint.p95,gpu.average,gpu.p95));
    add(wxString::Format("Scene %zu -> %zu mesh records, %zu assets",
        d.totalSceneInstances,d.meshRecords,d.recordAssets));
    add(wxString::Format("Drawn %zu in %zu draws, largest batch %zu",
        d.instancesDrawn,d.mainInstancedDrawCalls,d.largestMainBatch));
    add(wxString::Format("Culled frustum %zu small %zu isolated %zu pending %zu",
        d.culledFrustum,d.smallObjectsCulled,d.culledIsolated,d.pendingGeometryInstances));
    add(wxString::Format("Excluded skeletal %zu unsupported %zu invalid %zu",
        d.excludedSkeletal,d.excludedUnsupported,d.excludedInvalid));
    add(wxString::Format("Shadows %s %zu^2 | casters %zu in %zu draws",
        d.shadowsEnabled?"on":"off",d.shadowMapSize,d.shadowCasters,d.shadowDrawCalls));
    add(wxString::Format("Shadow culled vol %zu dist %zu small %zu budget %zu",
        d.shadowCulledVolume,d.shadowCulledDistance,d.shadowCulledSmall,d.shadowTruncated));
    add(wxString::Format("Triangles main %zu shadow %zu",
        d.trianglesSubmitted,d.shadowTrianglesSubmitted));
    add(wxString::Format("CPU cull %.2f batch %.2f shadow %.2f+%.2f ms",
        d.mainCullMilliseconds,d.mainBatchMilliseconds,
        d.shadowSelectionMilliseconds,d.shadowBatchMilliseconds));
    add(wxString::Format("CPU upload geo %.2f inst %.2f submit %.2f+%.2f ms",
        d.geometryUploadMilliseconds,d.instanceUploadMilliseconds,
        d.shadowSubmissionMilliseconds,d.mainSubmissionMilliseconds));
    add(wxString::Format("CPU overlay %.2f labels %.2f present %.2f all %.2f ms",
        d.overlayLineMilliseconds,d.labelMilliseconds,d.presentMilliseconds,
        d.cpuFrameMilliseconds));
    add(wxString::Format("GPU shadow %.2f main %.2f overlay %.2f ms",
        d.gpuShadowMilliseconds,d.gpuMainMilliseconds,d.gpuOverlayMilliseconds));
    add(wxString::Format("Instances cap %zu maps %zu chunks %zu fail %zu",
        d.instanceCapacity,d.instanceMaps,d.instanceFallbackChunks,
        d.instanceBufferFailures));
    add(wxString::Format("GPU resident %zu/%zu, uploads this frame %zu",
        d.residentAssets,d.workingSetAssets,d.uploadsThisFrame));
    add(wxString::Format("Preview: %s",EditorViewportPreviewModeName(PreviewMode())));
    if(d.texturedPreview)
    {
        add(wxString::Format("Filter %s mips %s samplers %zu | late sorted %zu blend/depth changes %zu/%zu detail %zu",
            ToString(d.textureFilter),d.mipmapsEnabled?"on":"off",d.samplerCreations,
            d.sortedTransparentInstances,d.blendStateChanges,d.depthStateChanges,d.detailSlots));
        const auto& t=textureSet_.Statistics();
        add(wxString::Format("Slots textured %zu pending %zu clay %zu alpha-test %zu blend %zu",
            d.texturedSlots,d.pendingTextureSlots,d.claySlots,d.alphaTestSlots,d.blendSlots));
        add(wxString::Format("Fallback missing %zu unsupported %zu blender %zu no-UV %zu",
            d.missingTextureSlots,d.unsupportedTextureSlots,d.unsupportedMaterialSlots,
            d.noUvSlots+d.unassignedSlots));
        add(wxString::Format("Material draws %zu binds %zu textures %zu cutout shadows %zu",
            d.materialDraws,d.materialBinds,d.textureBinds,d.shadowCutoutDraws));
        add(wxString::Format("Textures GPU %zu (%.1f MB) uploads %zu | CPU queued %zu ready %zu",
            d.texturesResident,static_cast<double>(d.textureGpuBytes)/(1024.0*1024.0),
            d.textureUploadsThisFrame,t.queued+t.loading,t.ready));
        if(t.unavailable)
            add("Textures: no game-data root configured (Tools > SDK Data Paths)");
    }
    if(frameCapture_.Active())
        lines.push_back(wxString::Format("Capturing frame statistics: %.0f%%",
            frameCapture_.Progress(SecondsNow())*100.0).ToStdString());
    float y=8.0f;
    std::size_t order=1000000;
    for(auto& line:lines)
    { overlay.labels.push_back({std::move(line),8.0f,y,0.0f,true,order++}); y+=15.0f; }
}
