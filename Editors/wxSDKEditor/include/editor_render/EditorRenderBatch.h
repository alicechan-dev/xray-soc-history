#ifndef XR_WX_SDK_EDITOR_EDITOR_RENDER_BATCH_H
#define XR_WX_SDK_EDITOR_EDITOR_RENDER_BATCH_H

#include "editor_render/EditorRenderScene.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct EditorViewportState;

enum class EditorRenderBatchPass : std::uint8_t { Main, Shadow };

// Rasterizer culling a batch needs. Mirrored (negative-determinant)
// instances reverse triangle winding, so with back-face culling enabled they
// are drawn in their own batch with the front-face convention flipped.
enum class EditorRenderCullMode : std::uint8_t { None, Back, BackMirrored };

enum EditorRenderInstanceFlags : std::uint32_t
{
    EditorRenderInstanceSelected = 1u << 0,
    EditorRenderInstanceMirrored = 1u << 1
};

// Renderer-neutral per-instance payload, laid out for direct upload as one
// vertex-buffer element (160 bytes).  Matrices are row-major in the
// row-vector convention used by the D3D11 shaders: translation is row 3.
struct EditorRenderInstanceData
{
    std::array<float, 16> world{};
    std::array<float, 16> normalMatrix{};
    std::array<float, 4> semanticColor{};
    std::uint32_t flags = 0;
    std::uint32_t padding[3]{};
};
static_assert(sizeof(EditorRenderInstanceData) == 160,
    "instance payload must match the D3D11 per-instance input layout");

std::array<float, 16> ComputeEditorWorldMatrix(const EditorTransform& transform);

struct EditorRenderSceneRecord
{
    EditorWireframeVector3 center;
    float radius = 0.0f;
    std::uint32_t assetSlot = 0;
    std::uint32_t sceneIndex = 0;
    bool selected = false;
    bool mirrored = false;
};

struct EditorRenderSceneRecordStatistics
{
    std::size_t sceneInstances = 0;
    std::size_t meshRecords = 0;
    std::size_t uniqueAssets = 0;
    std::size_t hidden = 0;
    std::size_t withoutAsset = 0;
    std::size_t skeletalDeferred = 0;
    std::size_t nonStaticOrUnsupported = 0;
    std::size_t invalidBounds = 0;
    std::size_t invalidTransform = 0;
    std::size_t mirrored = 0;
    std::size_t selected = 0;
};

// Stable, per-scene cache of everything a camera-only frame needs: world
// bounding spheres, GPU-ready instance payloads, and a dense asset slot.  It
// is rebuilt only when the render scene changes (load, selection, edits), so
// per-frame work is reduced to sphere tests, compaction and upload.
class EditorRenderSceneRecords
{
public:
    void Build(const EditorRenderScene& scene);
    void Clear();

    std::size_t Generation() const { return generation_; }
    const std::vector<EditorRenderSceneRecord>& Records() const { return records_; }
    const EditorRenderInstanceData& Instance(std::uint32_t record) const
    { return instances_[record]; }
    std::size_t AssetCount() const { return assetIds_.size(); }
    const std::string& AssetId(std::uint32_t slot) const { return assetIds_[slot]; }
    const EditorRenderSceneRecordStatistics& Statistics() const { return statistics_; }

private:
    std::vector<EditorRenderSceneRecord> records_;
    std::vector<EditorRenderInstanceData> instances_;
    std::vector<std::string> assetIds_;
    EditorRenderSceneRecordStatistics statistics_;
    std::size_t generation_ = 0;
};

// Orthographic directional-light volume used for the shadow map.  The
// renderer uploads viewProjection unchanged, so caster filtering and shadow
// rasterization share one definition.
struct EditorShadowVolume
{
    bool valid = false;
    EditorWireframeVector3 lightDirection;
    EditorWireframeVector3 right;
    EditorWireframeVector3 up;
    EditorWireframeVector3 eye;
    float halfWidth = 0.0f;
    float halfHeight = 0.0f;
    float nearPlane = 0.0f;
    float farPlane = 0.0f;
    float texelWorldSize = 0.0f;
    std::array<float, 16> viewProjection{};
};

// By default keyDirection is a fixed world-space sun direction, so shadows
// stay put while the camera turns.  With followCamera it is expressed in the
// camera's right/up/forward basis instead (a studio light that orbits with
// the view).
EditorWireframeVector3 ComputeEditorKeyLightDirection(
    const EditorViewportState& state, const EditorGeometryNormal& keyDirection,
    bool followCamera = false);
EditorShadowVolume ComputeEditorShadowVolume(const EditorViewportState& state,
    const EditorWireframeVector3& lightDirection, float focusDistance,
    float casterDepth, unsigned mapSize);

struct EditorRenderBatchKey
{
    std::uint32_t assetSlot = 0;
    EditorRenderBatchPass pass = EditorRenderBatchPass::Main;
    EditorRenderCullMode cullMode = EditorRenderCullMode::Back;
    bool operator<(const EditorRenderBatchKey& other) const;
    bool operator==(const EditorRenderBatchKey& other) const;
};

struct EditorRenderBatch
{
    EditorRenderBatchKey key;
    std::uint32_t firstInstance = 0;
    std::uint32_t instanceCount = 0;
    bool containsSelected = false;
    float nearestDistance = 0.0f;
};

struct EditorRenderBatchOptions
{
    EditorRenderBatchPass pass = EditorRenderBatchPass::Main;
    bool backfaceCulling = true;
    bool isolateSelected = false;
    bool smallObjectCulling = true;
    float smallObjectPixels = 1.5f;
    float shadowCasterDistance = 360.0f;
    float shadowSmallObjectWorldSize = 0.20f;
    std::size_t maximumInstances = 8192;
    const EditorShadowVolume* shadowVolume = nullptr;
};

struct EditorRenderBatchStatistics
{
    std::size_t consideredInstances = 0;
    std::size_t acceptedInstances = 0;
    std::size_t culledIsolated = 0;
    std::size_t culledFrustum = 0;
    std::size_t culledSmall = 0;
    std::size_t culledShadowVolume = 0;
    std::size_t culledShadowDistance = 0;
    std::size_t culledShadowSmall = 0;
    std::size_t truncatedByBudget = 0;
    std::size_t batches = 0;
    std::size_t largestBatch = 0;
    bool invalidCamera = false;
    // Visibility/filter tests versus budget trimming, grouping and ordering.
    double cullMilliseconds = 0.0;
    double batchMilliseconds = 0.0;
};

struct EditorRenderBatchCollection
{
    std::vector<EditorRenderBatch> batches;
    // Scene-record index for every accepted instance, grouped by batch.
    std::vector<std::uint32_t> records;
    EditorRenderBatchStatistics statistics;
    void Clear();
};

// Culls, prioritizes and groups the cached records for one pass.  Selected
// instances are exempt from frustum, size and shadow heuristics.  When the
// accepted set exceeds maximumInstances, survivors are chosen globally:
// selected first, then nearest, then scene order.  Batches are ordered
// selected-first then nearest-first; instances inside a batch use the same
// priority.  Output vectors are reused to avoid per-frame allocation.
void BuildEditorRenderBatches(const EditorRenderSceneRecords& records,
    const EditorViewportState& state, const EditorRenderBatchOptions& options,
    EditorRenderBatchCollection& output);

#endif
