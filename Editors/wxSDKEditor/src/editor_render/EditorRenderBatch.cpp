#include "editor_render/EditorRenderBatch.h"

#include "editor_render/EditorSolidShading.h"
#include "editor_view/EditorViewportState.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <tuple>
#include <unordered_map>

namespace
{
constexpr float Pi = 3.14159265358979323846f;
constexpr std::array<float, 4> SelectedColor{1.0f, 0.42f, 0.08f, 1.0f};
constexpr std::array<float, 4> NeutralColor{0.54f, 0.54f, 0.54f, 1.0f};

bool IsStaticMeshReadiness(EditorRenderAssetReadiness readiness)
{
    return readiness == EditorRenderAssetReadiness::StaticGeometryMetadataReady ||
        readiness == EditorRenderAssetReadiness::StaticGeometryDecodeCandidate ||
        readiness == EditorRenderAssetReadiness::StaticGeometryDecoded;
}

float Dot(const EditorWireframeVector3& a, const EditorWireframeVector3& b)
{ return a.x * b.x + a.y * b.y + a.z * b.z; }

EditorWireframeVector3 Cross(const EditorWireframeVector3& a,
    const EditorWireframeVector3& b)
{ return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

bool Normalize(EditorWireframeVector3& value)
{
    const float length = std::sqrt(Dot(value, value));
    if (!std::isfinite(length) || length <= 1.0e-6f) return false;
    value = {value.x / length, value.y / length, value.z / length};
    return true;
}

struct Entry
{
    float distance = 0.0f;
    std::uint32_t record = 0;
    std::uint32_t sceneIndex = 0;
    std::uint32_t assetSlot = 0;
    EditorRenderCullMode cullMode = EditorRenderCullMode::Back;
    bool selected = false;
};

bool HigherPriority(const Entry& a, const Entry& b)
{
    if (a.selected != b.selected) return a.selected;
    if (a.distance != b.distance) return a.distance < b.distance;
    return a.sceneIndex < b.sceneIndex;
}

struct Range
{
    EditorRenderBatch batch;
    std::size_t begin = 0;
};
}

std::array<float, 16> ComputeEditorWorldMatrix(const EditorTransform& transform)
{
    // Scale * RotZ(roll) * RotX(pitch) * RotY(yaw) * Translation, matching the
    // software renderer, picking and the historical X-Ray convention.
    const float cz = std::cos(transform.roll), sz = std::sin(transform.roll);
    const float cx = std::cos(transform.pitch), sx = std::sin(transform.pitch);
    const float cy = std::cos(transform.yaw), sy = std::sin(transform.yaw);
    const float scaleX = transform.sx, scaleY = transform.sy, scaleZ = transform.sz;
    return {scaleX * (cz * cy + sz * sx * sy), scaleX * (sz * cx),
        scaleX * (-cz * sy + sz * sx * cy), 0.0f,
        scaleY * (-sz * cy + cz * sx * sy), scaleY * (cz * cx),
        scaleY * (sz * sy + cz * sx * cy), 0.0f,
        scaleZ * (cx * sy), scaleZ * (-sx), scaleZ * (cx * cy), 0.0f,
        transform.x, transform.y, transform.z, 1.0f};
}

void EditorRenderSceneRecords::Clear()
{
    records_.clear();
    instances_.clear();
    assetIds_.clear();
    statistics_ = {};
    ++generation_;
}

void EditorRenderSceneRecords::Build(const EditorRenderScene& scene)
{
    Clear();
    const auto& instances = scene.Instances();
    statistics_.sceneInstances = instances.size();
    records_.reserve(instances.size());
    instances_.reserve(instances.size());
    std::unordered_map<std::string, std::uint32_t> slots;
    for (std::size_t index = 0; index < instances.size() &&
        index <= (std::numeric_limits<std::uint32_t>::max)(); ++index)
    {
        const EditorRenderInstance& source = instances[index];
        if (!source.visible) { ++statistics_.hidden; continue; }
        if (source.assetId.empty()) { ++statistics_.withoutAsset; continue; }
        if (source.readiness == EditorRenderAssetReadiness::SkeletalDeferred)
        { ++statistics_.skeletalDeferred; continue; }
        if (!IsStaticMeshReadiness(source.readiness))
        { ++statistics_.nonStaticOrUnsupported; continue; }
        if (!source.transform.IsFinite())
        { ++statistics_.invalidTransform; continue; }
        const EditorWireframeWorldBounds bounds =
            source.fallback ? EditorWireframeWorldBounds{} :
            ComputeEditorWireframeWorldBounds(source);
        if (!bounds.valid || !std::isfinite(bounds.radius) || bounds.radius <= 0.0f)
        { ++statistics_.invalidBounds; continue; }
        std::array<float, 9> normal{};
        if (!ComputeEditorNormalMatrix(source.transform, normal))
        { ++statistics_.invalidTransform; continue; }

        EditorRenderInstanceData data;
        data.world = ComputeEditorWorldMatrix(source.transform);
        data.normalMatrix = {normal[0], normal[1], normal[2], 0.0f,
            normal[3], normal[4], normal[5], 0.0f,
            normal[6], normal[7], normal[8], 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        const float determinant = source.transform.sx * source.transform.sy *
            source.transform.sz;
        EditorRenderSceneRecord record;
        record.center = bounds.center;
        record.radius = bounds.radius;
        record.sceneIndex = static_cast<std::uint32_t>(index);
        record.selected = source.selected;
        record.mirrored = determinant < 0.0f;
        data.semanticColor = source.selected ? SelectedColor : NeutralColor;
        data.flags = (source.selected ? EditorRenderInstanceSelected : 0u) |
            (record.mirrored ? EditorRenderInstanceMirrored : 0u);
        const auto inserted = slots.emplace(source.assetId,
            static_cast<std::uint32_t>(assetIds_.size()));
        if (inserted.second) assetIds_.push_back(source.assetId);
        record.assetSlot = inserted.first->second;
        records_.push_back(record);
        instances_.push_back(data);
        if (record.mirrored) ++statistics_.mirrored;
        if (record.selected) ++statistics_.selected;
    }
    statistics_.meshRecords = records_.size();
    statistics_.uniqueAssets = assetIds_.size();
}

EditorWireframeVector3 ComputeEditorKeyLightDirection(
    const EditorViewportState& state, const EditorGeometryNormal& keyDirection,
    bool followCamera)
{
    EditorWireframeVector3 direction{keyDirection.x, keyDirection.y, keyDirection.z};
    if (followCamera)
    {
        const EditorWireframeCameraBasis basis = ComputeEditorWireframeCameraBasis(
            MakeEditorWireframeCamera(state));
        direction = {
            basis.right.x * keyDirection.x + basis.up.x * keyDirection.y +
                basis.forward.x * keyDirection.z,
            basis.right.y * keyDirection.x + basis.up.y * keyDirection.y +
                basis.forward.y * keyDirection.z,
            basis.right.z * keyDirection.x + basis.up.z * keyDirection.y +
                basis.forward.z * keyDirection.z};
    }
    if (!Normalize(direction)) direction = {0.321f, -0.918f, 0.229f};
    return direction;
}

EditorShadowVolume ComputeEditorShadowVolume(const EditorViewportState& state,
    const EditorWireframeVector3& lightDirection, float focusDistance,
    float casterDepth, unsigned mapSize)
{
    EditorShadowVolume volume;
    EditorWireframeVector3 forward = lightDirection;
    if (mapSize == 0 || !(focusDistance > 0.0f) || !(casterDepth > 0.0f) ||
        !Normalize(forward))
        return volume;
    const EditorWireframeCameraBasis camera = ComputeEditorWireframeCameraBasis(
        MakeEditorWireframeCamera(state));
    const float worldSize = focusDistance * 2.0f;
    volume.texelWorldSize = worldSize / static_cast<float>(mapSize);
    const float texel = volume.texelWorldSize;
    const EditorWireframeVector3 focus{
        state.camera.x + camera.forward.x * focusDistance * 0.45f,
        state.camera.y + camera.forward.y * focusDistance * 0.45f,
        state.camera.z + camera.forward.z * focusDistance * 0.45f};
    // Equivalent to XMMatrixLookAtLH(eye, target, +Y) followed by
    // XMMatrixOrthographicLH; a vertical light falls back to +Z as "up".
    EditorWireframeVector3 right = Cross({0.0f, 1.0f, 0.0f}, forward);
    if (!Normalize(right))
    {
        right = Cross({0.0f, 0.0f, 1.0f}, forward);
        if (!Normalize(right)) return volume;
    }
    const EditorWireframeVector3 up = Cross(forward, right);
    // Snap the focus to whole shadow-map texels in light space.  With a
    // world-fixed light the texel grid then stays fixed in the world, so
    // camera motion moves the covered area without shimmering shadow edges.
    const float lightX = std::floor(Dot(focus, right) / texel + 0.5f) * texel;
    const float lightY = std::floor(Dot(focus, up) / texel + 0.5f) * texel;
    const float lightZ = Dot(focus, forward);
    const EditorWireframeVector3 target{
        right.x * lightX + up.x * lightY + forward.x * lightZ,
        right.y * lightX + up.y * lightY + forward.y * lightZ,
        right.z * lightX + up.z * lightY + forward.z * lightZ};
    volume.lightDirection = forward;
    volume.right = right;
    volume.up = up;
    volume.eye = {target.x - forward.x * casterDepth,
        target.y - forward.y * casterDepth, target.z - forward.z * casterDepth};
    volume.halfWidth = volume.halfHeight = worldSize * 0.5f;
    volume.nearPlane = 0.1f;
    volume.farPlane = casterDepth * 2.0f;
    const float tx = -Dot(right, volume.eye);
    const float ty = -Dot(up, volume.eye);
    const float tz = -Dot(forward, volume.eye);
    const float sx = 1.0f / volume.halfWidth;
    const float sy = 1.0f / volume.halfHeight;
    const float sz = 1.0f / (volume.farPlane - volume.nearPlane);
    const float oz = -volume.nearPlane * sz;
    volume.viewProjection = {right.x * sx, up.x * sy, forward.x * sz, 0.0f,
        right.y * sx, up.y * sy, forward.y * sz, 0.0f,
        right.z * sx, up.z * sy, forward.z * sz, 0.0f,
        tx * sx, ty * sy, tz * sz + oz, 1.0f};
    volume.valid = true;
    for (float value : volume.viewProjection)
        volume.valid = volume.valid && std::isfinite(value);
    return volume;
}

bool EditorRenderBatchKey::operator<(const EditorRenderBatchKey& other) const
{
    return std::tie(pass, cullMode, assetSlot) <
        std::tie(other.pass, other.cullMode, other.assetSlot);
}

bool EditorRenderBatchKey::operator==(const EditorRenderBatchKey& other) const
{
    return pass == other.pass && cullMode == other.cullMode &&
        assetSlot == other.assetSlot;
}

void EditorRenderBatchCollection::Clear()
{
    batches.clear();
    records.clear();
    statistics = {};
}

void BuildEditorRenderBatches(const EditorRenderSceneRecords& source,
    const EditorViewportState& state, const EditorRenderBatchOptions& options,
    EditorRenderBatchCollection& output)
{
    output.Clear();
    const auto cullStarted = std::chrono::steady_clock::now();
    const auto& records = source.Records();
    const EditorWireframeCamera camera = MakeEditorWireframeCamera(state);
    if (!camera.IsValid())
    {
        output.statistics.invalidCamera = true;
        return;
    }
    const bool shadowPass = options.pass == EditorRenderBatchPass::Shadow;
    const EditorShadowVolume* volume = shadowPass &&
        options.shadowVolume && options.shadowVolume->valid ?
        options.shadowVolume : nullptr;
    const EditorWireframeCameraBasis basis = ComputeEditorWireframeCameraBasis(camera);
    const float tanY = std::tan(camera.verticalFovDegrees * Pi / 360.0f);
    const float tanX = tanY * static_cast<float>(camera.viewportWidth) /
        static_cast<float>(camera.viewportHeight);
    // Exact sphere-vs-plane distances for the four side planes through the eye.
    const float planeScaleX = std::sqrt(1.0f + tanX * tanX);
    const float planeScaleY = std::sqrt(1.0f + tanY * tanY);
    const float focal = static_cast<float>(camera.viewportHeight) * 0.5f / tanY;

    thread_local std::vector<Entry> entries;
    entries.clear();
    entries.reserve(records.size());
    auto& statistics = output.statistics;
    for (std::uint32_t index = 0; index < records.size(); ++index)
    {
        const EditorRenderSceneRecord& record = records[index];
        ++statistics.consideredInstances;
        if (options.isolateSelected && !record.selected)
        { ++statistics.culledIsolated; continue; }
        const float dx = record.center.x - camera.x;
        const float dy = record.center.y - camera.y;
        const float dz = record.center.z - camera.z;
        Entry entry;
        entry.record = index;
        entry.sceneIndex = record.sceneIndex;
        entry.assetSlot = record.assetSlot;
        entry.selected = record.selected;
        if (shadowPass)
        {
            entry.cullMode = EditorRenderCullMode::None;
            const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            entry.distance = (std::max)(0.0f, distance - record.radius);
            if (!record.selected)
            {
                if (record.radius < options.shadowSmallObjectWorldSize)
                { ++statistics.culledShadowSmall; continue; }
                if (entry.distance > options.shadowCasterDistance)
                { ++statistics.culledShadowDistance; continue; }
                if (volume)
                {
                    const EditorWireframeVector3 offset{
                        record.center.x - volume->eye.x,
                        record.center.y - volume->eye.y,
                        record.center.z - volume->eye.z};
                    const float lx = Dot(offset, volume->right);
                    const float ly = Dot(offset, volume->up);
                    const float lz = Dot(offset, volume->lightDirection);
                    if (std::fabs(lx) > volume->halfWidth + record.radius ||
                        std::fabs(ly) > volume->halfHeight + record.radius ||
                        lz + record.radius < volume->nearPlane ||
                        lz - record.radius > volume->farPlane)
                    { ++statistics.culledShadowVolume; continue; }
                }
            }
        }
        else
        {
            entry.cullMode = !options.backfaceCulling ? EditorRenderCullMode::None :
                (record.mirrored ? EditorRenderCullMode::BackMirrored :
                    EditorRenderCullMode::Back);
            const float x = dx * basis.right.x + dy * basis.right.y + dz * basis.right.z;
            const float y = dx * basis.up.x + dy * basis.up.y + dz * basis.up.z;
            const float z = dx * basis.forward.x + dy * basis.forward.y +
                dz * basis.forward.z;
            entry.distance = z;
            if (!record.selected)
            {
                if (z + record.radius < camera.nearPlane ||
                    z - record.radius > camera.farPlane ||
                    std::fabs(x) - z * tanX > record.radius * planeScaleX ||
                    std::fabs(y) - z * tanY > record.radius * planeScaleY)
                { ++statistics.culledFrustum; continue; }
                const float depth = (std::max)(z, camera.nearPlane);
                if (options.smallObjectCulling &&
                    record.radius * focal / depth < options.smallObjectPixels)
                { ++statistics.culledSmall; continue; }
            }
        }
        entries.push_back(entry);
    }
    const auto batchStarted = std::chrono::steady_clock::now();
    statistics.cullMilliseconds = std::chrono::duration<double, std::milli>(
        batchStarted - cullStarted).count();

    if (entries.size() > options.maximumInstances)
    {
        statistics.truncatedByBudget = entries.size() - options.maximumInstances;
        if (options.maximumInstances == 0) entries.clear();
        else
        {
            std::nth_element(entries.begin(),
                entries.begin() + static_cast<std::ptrdiff_t>(options.maximumInstances - 1),
                entries.end(), HigherPriority);
            entries.resize(options.maximumInstances);
        }
    }
    statistics.acceptedInstances = entries.size();
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b)
    {
        if (a.assetSlot != b.assetSlot) return a.assetSlot < b.assetSlot;
        if (a.cullMode != b.cullMode) return a.cullMode < b.cullMode;
        return HigherPriority(a, b);
    });

    thread_local std::vector<Range> ranges;
    ranges.clear();
    for (std::size_t index = 0; index < entries.size();)
    {
        Range range;
        range.begin = index;
        range.batch.key = {entries[index].assetSlot, options.pass,
            entries[index].cullMode};
        range.batch.containsSelected = entries[index].selected;
        range.batch.nearestDistance = entries[index].distance;
        std::size_t end = index;
        while (end < entries.size() &&
            entries[end].assetSlot == range.batch.key.assetSlot &&
            entries[end].cullMode == range.batch.key.cullMode)
        {
            range.batch.nearestDistance = (std::min)(range.batch.nearestDistance,
                entries[end].distance);
            ++end;
        }
        range.batch.instanceCount = static_cast<std::uint32_t>(end - index);
        ranges.push_back(range);
        index = end;
    }
    std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b)
    {
        if (a.batch.containsSelected != b.batch.containsSelected)
            return a.batch.containsSelected;
        if (a.batch.nearestDistance != b.batch.nearestDistance)
            return a.batch.nearestDistance < b.batch.nearestDistance;
        return a.batch.key < b.batch.key;
    });

    output.batches.reserve(ranges.size());
    output.records.reserve(entries.size());
    for (Range& range : ranges)
    {
        range.batch.firstInstance = static_cast<std::uint32_t>(output.records.size());
        for (std::size_t index = 0; index < range.batch.instanceCount; ++index)
            output.records.push_back(entries[range.begin + index].record);
        statistics.largestBatch = (std::max)(statistics.largestBatch,
            static_cast<std::size_t>(range.batch.instanceCount));
        output.batches.push_back(range.batch);
    }
    statistics.batches = output.batches.size();
    statistics.batchMilliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - batchStarted).count();
}
