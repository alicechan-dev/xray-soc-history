#ifndef XR_WX_SDK_EDITOR_EDITOR_D3D11_RENDERER_H
#define XR_WX_SDK_EDITOR_EDITOR_D3D11_RENDERER_H

#include "editor_render/EditorRenderAssetWorkingSet.h"
#include "editor_render/EditorRenderOverlay.h"
#include "editor_render/EditorSolidShading.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class EditorRenderAssetRegistry;
class EditorRenderGeometryCache;
class EditorTextureWorkingSet;
class EditorRenderScene;
struct EditorViewportState;

// Instanced is the production path.  PerObjectDiagnostic maps and draws one
// instance at a time through the fallback buffer; it exists only to measure
// the pre-instancing submission cost on the same scene and camera.
enum class EditorD3D11SubmissionMode
{
    Instanced,
    PerObjectDiagnostic
};

// Surface texture filtering (View > Texture Filtering).  Point and
// HistoricalTrilinear reproduce the build-1935 editor's rsFilterLinear off/on
// states (trilinear with D3DSAMP_MIPMAPLODBIAS -1); anisotropic filtering is
// the editor preview default.
enum class EditorTextureFilter : std::uint8_t
{
    Point,
    Trilinear,
    HistoricalTrilinear,
    Anisotropic4,
    Anisotropic8,
    Anisotropic16
};
constexpr std::size_t EditorTextureFilterCount = 6;
const char* ToString(EditorTextureFilter value);

// View > Material Debug (textured preview only; session state).  Normal RGB
// and Shadow Factor are EditorShadingDebugMode views.
enum class EditorMaterialDebugMode : std::uint8_t
{
    Off,                 // lit texture
    MaterialIds,         // one color per shader + texture combination
    UvChecker,           // procedural checker over the corner UVs
    AlphaMask,           // base texture alpha, alpha test disabled
    MipLevel,            // sampled level (white: beyond the stored levels)
    MissingTextures,     // magenta missing, orange unsupported, rest gray
    UnsupportedBlenders, // cyan unsupported blender classes, rest gray
    UnlitTexture         // texel without lighting, stage scale or detail
};
const char* ToString(EditorMaterialDebugMode value);
const char* EditorMaterialDebugLegend(EditorMaterialDebugMode value);

struct EditorD3D11RenderOptions
{
    bool filledMeshes = true;
    // Historical surfaces with their textures and alpha modes (needs
    // BindTextures for textures; without it slots draw as clay).  false is
    // the solid-clay preview: one draw per batch over the whole asset.
    bool texturedPreview = false;
    EditorTextureFilter textureFilter = EditorTextureFilter::Anisotropic8;
    // false samples level 0 only (comparison against the mip chain).
    bool mipmaps = true;
    // false skips slots the game never draws (EditorHistoricalMaterial::
    // gameInvisible: xrLC shader without flRendering, HOM) in every pass.
    bool drawGameInvisibleSurfaces = true;
    EditorMaterialDebugMode materialDebug = EditorMaterialDebugMode::Off;
    bool shadedMeshes = true;
    bool shadows = true;
    EditorSolidShadingMode shadingMode =
        EditorSolidShadingMode::SmoothSolidShadows;
    EditorShadingDebugMode debugMode = EditorShadingDebugMode::Off;
    EditorStudioLightingSettings studioLighting;
    // false: world-fixed sun (shadows stay put while the camera turns);
    // true: the key light orbits with the camera like a studio light.
    bool keyLightFollowsCamera = false;
    bool showSelectedVertexNormals = false;
    bool wireframeOverlay = false;
    bool backfaceCulling = true;
    bool isolateSelected = false;
    bool smallObjectCulling = true;
    float smallObjectPixels = 1.5f;
    // Empty space: EPrefs.scene_clear_color default, DEFAULT_CLEARCOLOR
    // 0x00555555 (Editors/ECore/Editor/Device.h), so it reads as background,
    // not as a dark surface.
    std::array<float, 3> clearColor{85.0f / 255.0f, 85.0f / 255.0f, 85.0f / 255.0f};
    float shadowCasterDistance = 360.0f;
    float shadowSmallObjectWorldSize = 0.20f;
    std::size_t maximumShadowCasterInstances = 4096;
    EditorD3D11SubmissionMode submissionMode = EditorD3D11SubmissionMode::Instanced;
};

struct EditorD3D11Diagnostics
{
    bool initialized = false;
    bool usingWarp = false;
    bool offscreen = false;
    bool presentSucceeded = false;
    // Present returned DXGI_STATUS_OCCLUDED (window hidden); no vsync wait.
    bool presentOccluded = false;
    std::size_t workingSetAssets = 0;
    std::size_t residentAssets = 0;
    std::size_t uploadsThisFrame = 0;
    std::size_t cacheHits = 0;
    std::size_t cacheMisses = 0;

    // Cached scene records (rebuilt only when the render scene changes).
    std::size_t totalSceneInstances = 0;
    std::size_t meshRecords = 0;
    std::size_t recordAssets = 0;
    std::size_t excludedHidden = 0;
    std::size_t excludedWithoutAsset = 0;
    std::size_t excludedSkeletal = 0;
    std::size_t excludedUnsupported = 0;
    std::size_t excludedInvalid = 0;
    std::size_t mirroredInstances = 0;
    bool recordsRebuilt = false;
    double recordBuildMilliseconds = 0.0;

    // Main pass.
    std::size_t culledInstances = 0;
    std::size_t culledFrustum = 0;
    std::size_t smallObjectsCulled = 0;
    std::size_t culledIsolated = 0;
    std::size_t mainTruncated = 0;
    std::size_t mainBatches = 0;
    std::size_t largestMainBatch = 0;
    // Draw counters count API draw calls: one per batch when instanced,
    // one per instance in per-object mode, one per chunk in the fallback.
    std::size_t mainInstancedDrawCalls = 0;
    std::size_t instancesDrawn = 0;
    std::size_t trianglesSubmitted = 0;
    std::size_t drawCalls = 0;
    std::size_t shadedInstances = 0;
    std::size_t fallbackBounds = 0;
    std::size_t pendingGeometryInstances = 0;

    // Shadow pass (independent instance, batch and triangle limits).
    bool shadowsEnabled = false;
    std::size_t shadowCasters = 0;
    std::size_t shadowCandidates = 0;
    std::size_t shadowCulledVolume = 0;
    std::size_t shadowCulledDistance = 0;
    std::size_t shadowCulledSmall = 0;
    std::size_t shadowTruncated = 0;
    std::size_t shadowBatches = 0;
    std::size_t largestShadowBatch = 0;
    std::size_t shadowDrawCalls = 0;
    std::size_t shadowBatchesSkipped = 0;
    std::size_t shadowInstancesSkipped = 0;
    std::size_t shadowTrianglesSubmitted = 0;
    std::size_t shadowMapSize = 0;
    std::size_t shadowReceivers = 0;
    float shadowWorldSize = 0.0f;
    float shadowTexelWorldSize = 0.0f;

    // Instance buffer.
    std::size_t instanceCapacity = 0;
    std::size_t instanceBufferGrowths = 0;
    std::size_t instanceMaps = 0;
    std::size_t instanceFallbackChunks = 0;
    std::size_t instanceBufferFailures = 0;
    std::size_t instanceBufferBytesUpdated = 0;
    bool usingFallbackInstancing = false;
    EditorD3D11SubmissionMode submissionMode = EditorD3D11SubmissionMode::Instanced;

    // A frame whose only changes since the previous frame are camera motion.
    bool cameraOnlyFrame = false;

    // CPU stage timings (milliseconds, this frame).
    double mainCullMilliseconds = 0.0;
    double mainBatchMilliseconds = 0.0;
    double shadowSelectionMilliseconds = 0.0;
    double shadowBatchMilliseconds = 0.0;
    double geometryUploadMilliseconds = 0.0;
    double instanceUploadMilliseconds = 0.0;
    double latePassBuildMilliseconds = 0.0;  // sorting and grouping late-pass runs
    double shadowSubmissionMilliseconds = 0.0;
    double mainSubmissionMilliseconds = 0.0;
    double wireframeSubmissionMilliseconds = 0.0;
    double overlayLineMilliseconds = 0.0;
    double labelMilliseconds = 0.0;
    double presentMilliseconds = 0.0;
    double cpuFrameMilliseconds = 0.0;

    // GPU timestamps; values lag a few frames behind the CPU frame.
    bool gpuTimingValid = false;
    double gpuShadowMilliseconds = 0.0;
    double gpuMainMilliseconds = 0.0;
    double gpuOverlayMilliseconds = 0.0;
    double gpuFrameMilliseconds = 0.0;

    std::size_t generatedNormalAssets = 0;
    std::size_t failedNormalAssets = 0;
    std::size_t selectedNormalCount = 0;
    std::size_t selectedDistinctNormalDirections = 0;
    std::size_t selectedZeroLengthNormals = 0;
    EditorGeometryNormal selectedNormalMinimum;
    EditorGeometryNormal selectedNormalMaximum;
    EditorGeometryNormal selectedNormalAverage;
    std::string normalInputLayout;
    std::size_t overlayPrimitives = 0;
    std::size_t labelsDrawn = 0;
    // Label texture rectangles rewritten this frame (previous and current
    // label extents) and their total pixel count.
    std::size_t labelRegionsUpdated = 0;
    std::size_t labelPixelsUpdated = 0;
    std::size_t overlayDrawCalls = 0;
    std::size_t gpuBytes = 0;

    // Textured preview.  Slot counts are per drawn batch: one asset drawn in
    // one batch with three material slots counts three slots.
    bool texturedPreview = false;
    std::size_t materialDraws = 0;
    std::size_t blendDrawCalls = 0;
    std::size_t blendBatches = 0;
    std::size_t shadowCutoutDraws = 0;
    std::size_t materialBinds = 0;
    std::size_t textureBinds = 0;
    std::size_t materialConstantUpdates = 0;
    std::size_t texturedSlots = 0;
    std::size_t pendingTextureSlots = 0;
    std::size_t claySlots = 0;
    std::size_t missingTextureSlots = 0;
    std::size_t unsupportedTextureSlots = 0;
    std::size_t unsupportedMaterialSlots = 0;
    std::size_t noUvSlots = 0;
    std::size_t unassignedSlots = 0;
    std::size_t alphaTestSlots = 0;
    std::size_t blendSlots = 0;
    std::size_t twoSidedSlots = 0;
    std::size_t texturesResident = 0;
    std::size_t textureGpuBytes = 0;
    std::size_t textureUploadsThisFrame = 0;
    std::size_t textureUploadFailures = 0;
    std::size_t textureEvictions = 0;
    double textureUploadMilliseconds = 0.0;
    EditorTextureFilter textureFilter = EditorTextureFilter::Anisotropic8;
    bool mipmapsEnabled = true;
    std::size_t samplerCreations = 0;
    // Late pass (blending, depth test or write off).
    EditorMaterialDebugMode materialDebug = EditorMaterialDebugMode::Off;
    std::size_t sortedTransparentInstances = 0;
    // Instanced late-pass draws of one batch's sorted instances (see
    // BuildLatePass); one per sorted instance without merging.
    std::size_t transparentRuns = 0;
    std::size_t blendStateChanges = 0;
    std::size_t depthStateChanges = 0;
    // BmmD detail stage applied / detail map absent or unsupported.
    std::size_t detailSlots = 0;
    std::size_t detailMissingSlots = 0;
    // eoHOM objects drawn with editor\wire, and their black edge draws.
    std::size_t homOccluderInstances = 0;
    std::size_t homEdgeDrawCalls = 0;
    // Slots of drawn batches the game never draws, and those skipped.
    std::size_t gameInvisibleSlots = 0;
    std::size_t gameInvisibleSlotsSkipped = 0;
    std::string status;
};

// Deterministic failure injection for the offscreen integration tests.
struct EditorD3D11TestHooks
{
    std::size_t maximumInstanceCapacity = 0;
    bool failInstanceBufferCreation = false;
    bool failInstanceMap = false;
    // Rewrites the whole label texture every frame (the path before label
    // regions) so tests can compare both pixel for pixel.
    bool fullViewportLabels = false;
    bool failTextureCreation = false;
    // GPU texture budget override (0: production budget).
    std::size_t maximumTextureBytes = 0;
    // Draws every sorted late-pass instance as its own run (the order the
    // runs must reproduce) so tests can compare both pixel for pixel.
    bool unmergedTransparentRuns = false;
};

class EditorD3D11Renderer
{
public:
    EditorD3D11Renderer();
    ~EditorD3D11Renderer();
    EditorD3D11Renderer(const EditorD3D11Renderer&) = delete;
    EditorD3D11Renderer& operator=(const EditorD3D11Renderer&) = delete;

    bool Initialize(void* nativeWindow, int width, int height,
        std::string* reason = nullptr, bool forceWarp = false);
    // Renders into an internal texture instead of a swap chain; used by the
    // integration tests and the headless benchmark.  Frames are flushed, not
    // presented.
    bool InitializeOffscreen(int width, int height, bool forceWarp,
        std::string* reason = nullptr);
    void Shutdown();
    bool Resize(int width, int height, std::string* reason = nullptr);
    void Bind(EditorRenderAssetRegistry* assets,
        EditorRenderGeometryCache* geometryCache);
    // Texture source for the textured preview (null: none).  The renderer
    // requests textures in draw-priority order, uploads decoded ones within
    // a per-frame budget and reports residency back.
    void BindTextures(EditorTextureWorkingSet* textures);
    void SetScene(const EditorRenderScene& scene);
    void ClearGeometryCache();
    bool Render(const EditorViewportState& state,
        const EditorD3D11RenderOptions& options,
        const EditorRenderOverlayBatch& overlay = {});
    // Offscreen only: RGBA8 pixels of the last rendered frame, row-major.
    bool ReadPixels(std::vector<std::uint32_t>& pixels, int& width, int& height);
    void SetTestHooks(const EditorD3D11TestHooks& hooks);

    bool IsInitialized() const;
    const EditorD3D11Diagnostics& Diagnostics() const;
    const EditorRenderAssetWorkingSet& WorkingSet() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

#endif
