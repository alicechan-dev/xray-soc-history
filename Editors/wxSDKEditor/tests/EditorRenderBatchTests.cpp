#include "editor_render/EditorFrameStatistics.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderBatch.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderProjection.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"
#include "editor_view/EditorViewportState.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace
{
int Check(bool condition, const char* message)
{
    if (condition) return 0;
    std::cerr << "Render batch test failed: " << message << '\n';
    return 1;
}

bool Near(float a, float b, float epsilon = 1.0e-4f)
{ return std::fabs(a - b) <= epsilon * (std::max)(1.0f, std::fabs(a) + std::fabs(b)); }

EditorViewportState View(float x = 0.0f, float y = 0.0f, float z = 0.0f,
    float yaw = 0.0f, float pitch = 0.0f)
{
    EditorViewportState state;
    state.width = 800;
    state.height = 600;
    state.camera.x = x; state.camera.y = y; state.camera.z = z;
    state.camera.yaw = yaw; state.camera.pitch = pitch;
    return state;
}

EditorRenderInstance Mesh(const std::string& asset, const std::string& path,
    float x, float y, float z, float half = 0.5f, bool selected = false)
{
    EditorRenderInstance instance;
    instance.assetId = asset;
    instance.logicalPath = path;
    instance.transform.x = x; instance.transform.y = y; instance.transform.z = z;
    instance.objectBounds = {-half, -half, -half, half, half, half, true};
    instance.readiness = EditorRenderAssetReadiness::StaticGeometryDecodeCandidate;
    instance.fallback = false;
    instance.selected = selected;
    return instance;
}

EditorRenderBatchCollection Batches(const EditorRenderSceneRecords& records,
    const EditorViewportState& state, EditorRenderBatchOptions options = {})
{
    EditorRenderBatchCollection output;
    BuildEditorRenderBatches(records, state, options, output);
    return output;
}

std::set<std::uint32_t> AcceptedScene(const EditorRenderSceneRecords& records,
    const EditorRenderBatchCollection& batches)
{
    std::set<std::uint32_t> result;
    for (std::uint32_t record : batches.records)
        result.insert(records.Records()[record].sceneIndex);
    return result;
}

std::array<float, 3> Apply(const std::array<float, 16>& m, float x, float y, float z,
    float w = 1.0f)
{
    return {x * m[0] + y * m[4] + z * m[8] + w * m[12],
        x * m[1] + y * m[5] + z * m[9] + w * m[13],
        x * m[2] + y * m[6] + z * m[10] + w * m[14]};
}

float Dot3(const std::array<float, 3>& a, const std::array<float, 3>& b)
{ return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

std::array<float, 3> Cross3(const std::array<float, 3>& a, const std::array<float, 3>& b)
{ return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }

struct Random
{
    std::uint32_t state = 0x12345678u;
    float Next(float minimum, float maximum)
    {
        state = state * 1664525u + 1013904223u;
        return minimum + (maximum - minimum) *
            static_cast<float>(state >> 8) / static_cast<float>(1u << 24);
    }
};

// True when any sampled surface point of the sphere is on screen inside the
// depth range.  The sphere test must never reject such a sphere.
bool SphereVisibleBySampling(const EditorWireframeVector3& center, float radius,
    const EditorRenderFrameContext& frame)
{
    constexpr int Samples = 400;
    const float golden = 2.39996323f;
    for (int i = 0; i < Samples; ++i)
    {
        const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / Samples;
        const float ring = std::sqrt((std::max)(0.0f, 1.0f - y * y));
        const float angle = golden * static_cast<float>(i);
        const EditorProjectedPoint point = ProjectEditorWorldPoint(
            {center.x + radius * ring * std::cos(angle), center.y + radius * y,
             center.z + radius * ring * std::sin(angle)}, frame);
        if (point.finite && point.insideDepth && point.insideViewport) return true;
    }
    return false;
}

// Software Diagnostic renderer verdict for one instance: the selected
// diagnostic reports the cull reason, and the empty registry decodes nothing.
EditorWireframeCullReason SoftwareCullReason(EditorRenderInstance instance,
    const EditorViewportState& state)
{
    instance.selected = true;
    EditorRenderScene scene;
    scene.Add(instance);
    EditorRenderAssetRegistry assets;
    EditorRenderGeometryCache cache;
    return EditorSoftwareWireframeRenderer{}.Render(scene, assets, cache,
        MakeEditorWireframeCamera(state), false).selectedDiagnostic.cullReason;
}
}

int RunEditorRenderBatchTests()
{
    int failures = 0;

    // --- Transforms and normal matrices --------------------------------
    const EditorTransform transforms[] = {
        {}, {1, 2, 3, 0.7f, -0.3f, 1.1f, 2.0f, 0.5f, 3.0f},
        {-4, 0, 9, 2.5f, 0.4f, -0.2f, -1.0f, 1.0f, 1.0f},
        {0, 5, -2, -1.2f, 1.3f, 0.6f, 1.5f, -2.0f, -0.25f}};
    bool matricesAgree = true, normalsPerpendicular = true, windingMatchesDeterminant = true;
    for (const EditorTransform& transform : transforms)
    {
        const auto world = ComputeEditorWorldMatrix(transform);
        for (const auto& local : {std::array<float, 3>{0, 0, 0},
                std::array<float, 3>{1, -2, 0.5f}, std::array<float, 3>{-3, 4, 2}})
        {
            EditorRenderInstance point = Mesh("p", "p", 0, 0, 0);
            point.transform = transform;
            point.objectBounds = {local[0], local[1], local[2], local[0], local[1], local[2], true};
            const EditorWireframeWorldBounds bounds = ComputeEditorWireframeWorldBounds(point);
            const auto mapped = Apply(world, local[0], local[1], local[2]);
            matricesAgree = matricesAgree && bounds.valid &&
                Near(mapped[0], bounds.center.x, 1e-3f) &&
                Near(mapped[1], bounds.center.y, 1e-3f) &&
                Near(mapped[2], bounds.center.z, 1e-3f);
        }
        EditorRenderScene scene;
        EditorRenderInstance instance = Mesh("a", "n", 0, 0, 0);
        instance.transform = transform;
        scene.Add(instance);
        EditorRenderSceneRecords records;
        records.Build(scene);
        if (records.Records().size() != 1) { matricesAgree = false; continue; }
        const auto& data = records.Instance(0);
        const auto tangent = Apply(data.world, 1, 0, 0, 0);
        const auto bitangent = Apply(data.world, 0, 0, 1, 0);
        const auto normal = Apply(data.normalMatrix, 0, 1, 0, 0);
        normalsPerpendicular = normalsPerpendicular &&
            std::fabs(Dot3(tangent, normal)) < 1e-4f &&
            std::fabs(Dot3(bitangent, normal)) < 1e-4f;
        // Local frame (t, b, n) = (+X, +Z, +Y) is left-handed: cross(b, t)
        // points along +Y.  A mirrored world matrix flips that relation.
        const float handedness = Dot3(Cross3(bitangent, tangent), normal);
        const bool mirrored = transform.sx * transform.sy * transform.sz < 0.0f;
        windingMatchesDeterminant = windingMatchesDeterminant &&
            (mirrored ? handedness < 0.0f : handedness > 0.0f) &&
            records.Records()[0].mirrored == mirrored &&
            ((data.flags & EditorRenderInstanceMirrored) != 0) == mirrored;
    }
    failures += Check(matricesAgree,
        "instance world matrices match the software/picking transform order");
    failures += Check(normalsPerpendicular,
        "normal matrices keep normals perpendicular under nonuniform and negative scale");
    failures += Check(windingMatchesDeterminant,
        "mirrored records are detected exactly when winding reverses");

    // --- Record exclusions and normal-matrix safety --------------------
    {
        EditorRenderScene scene;
        scene.Add(Mesh("ok", "ok", 0, 0, 5));
        EditorRenderInstance hidden = Mesh("ok", "hidden", 0, 0, 5); hidden.visible = false;
        scene.Add(hidden);
        scene.Add(Mesh("", "no-asset", 0, 0, 5));
        EditorRenderInstance skeletal = Mesh("skin", "skeletal", 0, 0, 5);
        skeletal.readiness = EditorRenderAssetReadiness::SkeletalDeferred; scene.Add(skeletal);
        for (auto readiness : {EditorRenderAssetReadiness::BoundsOnly,
                EditorRenderAssetReadiness::Unsupported,
                EditorRenderAssetReadiness::Malformed})
        { EditorRenderInstance other = Mesh("other", "unsupported", 0, 0, 5);
          other.readiness = readiness; scene.Add(other); }
        EditorRenderInstance fallback = Mesh("ok", "fallback", 0, 0, 5);
        fallback.fallback = true; scene.Add(fallback);
        EditorRenderInstance invalidBounds = Mesh("ok", "bounds", 0, 0, 5);
        invalidBounds.objectBounds.valid = false; scene.Add(invalidBounds);
        EditorRenderInstance zeroScale = Mesh("ok", "zero", 0, 0, 5);
        zeroScale.transform.sx = 0.0f; scene.Add(zeroScale);
        EditorRenderInstance nan = Mesh("ok", "nan", 0, 0, 5);
        nan.transform.x = std::numeric_limits<float>::quiet_NaN(); scene.Add(nan);
        EditorRenderInstance tiny = Mesh("ok", "tiny", 0, 0, 5);
        tiny.transform.sx = tiny.transform.sy = tiny.transform.sz = 0.001f; scene.Add(tiny);
        EditorRenderInstance small = Mesh("ok", "small", 0, 0, 5);
        small.transform.sx = small.transform.sy = small.transform.sz = 0.01f; scene.Add(small);
        EditorRenderInstance decoded = Mesh("decoded", "decoded", 0, 0, 5);
        decoded.readiness = EditorRenderAssetReadiness::StaticGeometryDecoded; scene.Add(decoded);
        EditorRenderInstance metadata = Mesh("metadata", "metadata", 0, 0, 5);
        metadata.readiness = EditorRenderAssetReadiness::StaticGeometryMetadataReady;
        scene.Add(metadata);
        EditorRenderSceneRecords records;
        records.Build(scene);
        const auto& s = records.Statistics();
        failures += Check(s.sceneInstances == 15 && s.meshRecords == 4 &&
            s.hidden == 1 && s.withoutAsset == 1 && s.skeletalDeferred == 1 &&
            s.nonStaticOrUnsupported == 3 && s.invalidBounds == 2 &&
            s.invalidTransform == 3 && s.uniqueAssets == 3,
            "records exclude hidden, assetless, skeletal, unsupported and invalid instances");
        failures += Check(records.Records().size() == 4 &&
            records.Records()[1].sceneIndex == 12,
            "uniform 0.001 scale stays rejected by normal-matrix safety; 0.01 is accepted");
    }

    // --- Deterministic batching and priority ordering -------------------
    {
        EditorRenderScene scene;
        scene.Add(Mesh("rock", "rock-far", 0, 0, 30));
        scene.Add(Mesh("tree", "tree-near", 1, 0, 6));
        scene.Add(Mesh("rock", "rock-near", -1, 0, 8));
        scene.Add(Mesh("tree", "tree-selected", 0, 1, 20, 0.5f, true));
        scene.Add(Mesh("rock", "rock-mid", 2, 0, 12));
        EditorRenderSceneRecords records;
        records.Build(scene);
        const auto first = Batches(records, View());
        const auto second = Batches(records, View());
        bool identical = first.batches.size() == second.batches.size() &&
            first.records == second.records;
        for (std::size_t i = 0; identical && i < first.batches.size(); ++i)
            identical = first.batches[i].key == second.batches[i].key &&
                first.batches[i].firstInstance == second.batches[i].firstInstance &&
                first.batches[i].instanceCount == second.batches[i].instanceCount;
        failures += Check(identical, "batch construction is deterministic");
        failures += Check(first.batches.size() == 2 &&
            records.AssetId(first.batches[0].key.assetSlot) == "tree" &&
            first.batches[0].containsSelected && first.batches[0].instanceCount == 2 &&
            records.AssetId(first.batches[1].key.assetSlot) == "rock" &&
            first.batches[1].instanceCount == 3 &&
            first.statistics.largestBatch == 3 && first.statistics.acceptedInstances == 5,
            "repeated assets share one batch; the selected batch is ordered first");
        const auto sceneOf = [&](std::uint32_t slot)
        { return records.Records()[first.records[slot]].sceneIndex; };
        failures += Check(sceneOf(0) == 3 && sceneOf(1) == 1 &&
            sceneOf(2) == 2 && sceneOf(3) == 4 && sceneOf(4) == 0,
            "instances inside a batch are selected-first then nearest-first");
        failures += Check(first.batches[0].key.pass == EditorRenderBatchPass::Main &&
            first.batches[0].key.cullMode == EditorRenderCullMode::Back,
            "batch keys carry pass and culling mode");
    }

    // --- Global budget priority ----------------------------------------
    {
        EditorRenderScene scene;
        // Asset "a" sorts first by id but is far; asset "z" is near.
        for (int i = 0; i < 4; ++i) scene.Add(Mesh("a", "a", 0, 0, 40.0f + i));
        for (int i = 0; i < 4; ++i) scene.Add(Mesh("z", "z", 0, 0, 5.0f + i));
        scene.Add(Mesh("a", "a-selected", 0, 0, 60.0f, 0.5f, true));
        EditorRenderSceneRecords records;
        records.Build(scene);
        EditorRenderBatchOptions options;
        options.maximumInstances = 3;
        const auto batches = Batches(records, View(), options);
        failures += Check(batches.statistics.acceptedInstances == 3 &&
            batches.statistics.truncatedByBudget == 6 &&
            AcceptedScene(records, batches) == std::set<std::uint32_t>{4, 5, 8},
            "budget truncation keeps selected then globally nearest, not asset-key order");
        options.maximumInstances = 0;
        const auto none = Batches(records, View(), options);
        failures += Check(none.batches.empty() && none.statistics.truncatedByBudget == 9,
            "a zero instance budget submits nothing");
    }

    // --- Frustum margins -----------------------------------------------
    {
        const EditorViewportState state = View();
        const float tanY = std::tan(30.0f * 3.14159265f / 180.0f);
        const float tanX = tanY * 800.0f / 600.0f;
        const float planeScale = std::sqrt(1.0f + tanX * tanX);
        const float half = 0.5f, radius = half * std::sqrt(3.0f), depth = 10.0f;
        EditorRenderScene scene;
        // Intersects the right plane (distance 0.87 r); the former
        // |x| > depth * tan + r test culled this visible object.
        scene.Add(Mesh("edge", "inside", depth * tanX + radius * 1.1f, 0, depth, half));
        scene.Add(Mesh("edge", "outside", depth * tanX + radius * planeScale * 1.05f,
            0, depth, half));
        scene.Add(Mesh("edge", "top-inside", 0, depth * tanY + radius * 1.1f, depth, half));
        scene.Add(Mesh("edge", "behind", 0, 0, -5.0f, half));
        scene.Add(Mesh("edge", "straddles-near", 0, 0, -0.5f, half));
        scene.Add(Mesh("edge", "beyond-far", 0, 0, 5100.0f, half));
        scene.Add(Mesh("edge", "selected-behind", 0, 0, -50.0f, half, true));
        EditorRenderSceneRecords records;
        records.Build(scene);
        EditorRenderBatchOptions options;
        options.smallObjectCulling = false;
        const auto batches = Batches(records, state, options);
        failures += Check(AcceptedScene(records, batches) ==
                std::set<std::uint32_t>{0, 2, 4, 6} &&
            batches.statistics.culledFrustum == 3,
            "sphere-plane margins accept edge intersections and cull outside/behind/far");
        failures += Check(SphereVisibleBySampling(records.Records()[0].center,
                records.Records()[0].radius, MakeEditorRenderFrameContext(state)),
            "the edge case accepted above is genuinely visible");
        using Reason = EditorWireframeCullReason;
        const auto& edge = scene.Instances();
        failures += Check(SoftwareCullReason(edge[0], state) == Reason::None &&
            SoftwareCullReason(edge[1], state) == Reason::OutsideHorizontalFov &&
            SoftwareCullReason(edge[2], state) == Reason::None &&
            SoftwareCullReason(edge[3], state) == Reason::BehindNearPlane &&
            SoftwareCullReason(edge[4], state) == Reason::None &&
            SoftwareCullReason(edge[5], state) == Reason::BeyondFarPlane,
            "software renderer keeps the 0.87 r right-plane edge and per-axis reasons");
        const float topOutside = depth * tanY +
            radius * std::sqrt(1.0f + tanY * tanY) * 1.05f;
        failures += Check(TestEditorFrustumSphere(
                MakeEditorViewFrustum(MakeEditorWireframeCamera(state)),
                {0, topOutside, depth}, radius) ==
                EditorFrustumSphereResult::OutsideVertical &&
            SoftwareCullReason(Mesh("edge", "top-outside", 0, topOutside, depth, half),
                state) == Reason::OutsideVerticalFov,
            "shared sphere-frustum helper reports the vertical side plane");

        // Property: no sphere with a visible surface sample is ever culled.
        Random random;
        EditorRenderScene randomScene;
        for (int i = 0; i < 1500; ++i)
            randomScene.Add(Mesh("r", "r", random.Next(-40, 40), random.Next(-30, 30),
                random.Next(-8, 45), random.Next(0.05f, 3.0f)));
        EditorRenderSceneRecords randomRecords;
        randomRecords.Build(randomScene);
        int falseNegatives = 0, visible = 0, culled = 0;
        int softwareFalseNegatives = 0, softwareCulled = 0;
        for (const EditorViewportState& view : {View(), View(3, -2, 1, 37, -21),
                View(-6, 4, 2, -120, 55), View(0, 0, 0, 179, 0)})
        {
            const auto randomBatches = Batches(randomRecords, view, options);
            const auto accepted = AcceptedScene(randomRecords, randomBatches);
            culled += static_cast<int>(randomBatches.statistics.culledFrustum);
            for (const auto& record : randomRecords.Records())
            {
                const bool softwareVisible = SoftwareCullReason(
                    randomScene.Instances()[record.sceneIndex], view) ==
                    EditorWireframeCullReason::None;
                if (!softwareVisible) ++softwareCulled;
                if (!SphereVisibleBySampling(record.center, record.radius,
                        MakeEditorRenderFrameContext(view))) continue;
                ++visible;
                if (!accepted.count(record.sceneIndex)) ++falseNegatives;
                if (!softwareVisible) ++softwareFalseNegatives;
            }
        }
        failures += Check(falseNegatives == 0 && visible > 500 && culled > 1000,
            "frustum culling has no false negatives across yaw/pitch views");
        failures += Check(softwareFalseNegatives == 0 && softwareCulled > 1000,
            "software renderer culling has no false negatives across yaw/pitch views");
    }

    // --- Projected-size culling, isolation and selected exemptions -----
    {
        EditorRenderScene scene;
        scene.Add(Mesh("pebble", "far-small", 0, 0, 900.0f, 0.01f));
        scene.Add(Mesh("pebble", "near-small", 0, 0, 2.0f, 0.01f));
        scene.Add(Mesh("pebble", "selected-small", 0, 0, 900.0f, 0.01f, true));
        scene.Add(Mesh("rock", "outside", 500.0f, 0, 10.0f));
        EditorRenderSceneRecords records;
        records.Build(scene);
        const auto culled = Batches(records, View());
        failures += Check(AcceptedScene(records, culled) == std::set<std::uint32_t>{1, 2} &&
            culled.statistics.culledSmall == 1 && culled.statistics.culledFrustum == 1,
            "projected-size culling removes sub-pixel objects but exempts selected");
        EditorRenderBatchOptions options;
        options.smallObjectCulling = false;
        failures += Check(Batches(records, View(), options).statistics.acceptedInstances == 3,
            "disabling small-object culling keeps distant small objects");
        options.isolateSelected = true;
        const auto isolated = Batches(records, View(), options);
        failures += Check(AcceptedScene(records, isolated) == std::set<std::uint32_t>{2} &&
            isolated.statistics.culledIsolated == 3,
            "isolate-selected keeps only the selected instance");
        EditorViewportState invalid = View();
        invalid.width = 0;
        const auto invalidBatches = Batches(records, invalid);
        failures += Check(invalidBatches.batches.empty() &&
            invalidBatches.statistics.invalidCamera,
            "an invalid viewport produces no batches");
    }

    // --- Mirrored culling batches ----------------------------------------
    {
        EditorRenderScene scene;
        scene.Add(Mesh("wall", "normal", 0, 0, 5));
        EditorRenderInstance mirrored = Mesh("wall", "mirrored", 1, 0, 5);
        mirrored.transform.sx = -1.0f;
        scene.Add(mirrored);
        EditorRenderSceneRecords records;
        records.Build(scene);
        const auto culled = Batches(records, View());
        EditorRenderBatchOptions noCull;
        noCull.backfaceCulling = false;
        const auto unculled = Batches(records, View(), noCull);
        failures += Check(culled.batches.size() == 2 &&
            ((culled.batches[0].key.cullMode == EditorRenderCullMode::Back &&
              culled.batches[1].key.cullMode == EditorRenderCullMode::BackMirrored) ||
             (culled.batches[1].key.cullMode == EditorRenderCullMode::Back &&
              culled.batches[0].key.cullMode == EditorRenderCullMode::BackMirrored)) &&
            unculled.batches.size() == 1 &&
            unculled.batches[0].key.cullMode == EditorRenderCullMode::None &&
            unculled.batches[0].instanceCount == 2 &&
            records.Statistics().mirrored == 1,
            "mirrored instances get a flipped-winding batch only when culling is on");
    }

    // --- Shadow volume and caster filtering ----------------------------
    {
        const EditorViewportState state = View(0, 2, 0, 30, -10);
        const EditorWireframeVector3 light = ComputeEditorKeyLightDirection(state,
            {0.35f, -1.0f, 0.25f});
        const EditorShadowVolume volume = ComputeEditorShadowVolume(state, light,
            180.0f, 360.0f, 2048);
        const EditorWireframeVector3 target{volume.eye.x + light.x * 360.0f,
            volume.eye.y + light.y * 360.0f, volume.eye.z + light.z * 360.0f};
        const auto centerClip = Apply(volume.viewProjection, target.x, target.y, target.z);
        const auto edgeClip = Apply(volume.viewProjection,
            target.x + volume.right.x * 179.0f, target.y + volume.right.y * 179.0f,
            target.z + volume.right.z * 179.0f);
        failures += Check(volume.valid && Near(volume.texelWorldSize, 360.0f / 2048.0f) &&
            std::fabs(centerClip[0]) < 1e-4f && std::fabs(centerClip[1]) < 1e-4f &&
            Near(centerClip[2], (360.0f - 0.1f) / (720.0f - 0.1f), 1e-3f) &&
            Near(edgeClip[0], 179.0f / 180.0f, 1e-3f),
            "shadow volume matrix maps the focus to the map centre and edges to NDC");
        const EditorShadowVolume vertical = ComputeEditorShadowVolume(state,
            {0.0f, -1.0f, 0.0f}, 180.0f, 360.0f, 2048);
        failures += Check(vertical.valid, "a vertical key light still yields a valid volume");
        EditorViewportState turned = View(0, 2, 0, 120, -10);
        const EditorWireframeVector3 turnedLight = ComputeEditorKeyLightDirection(
            turned, {0.35f, -1.0f, 0.25f});
        failures += Check(Near(turnedLight.x, light.x) && Near(turnedLight.y, light.y) &&
            Near(turnedLight.z, light.z) && light.y < -0.9f,
            "the default key light is a world-fixed sun independent of camera yaw");
        const EditorWireframeVector3 followed = ComputeEditorKeyLightDirection(
            state, {0.35f, -1.0f, 0.25f}, true);
        const EditorWireframeVector3 followedTurned = ComputeEditorKeyLightDirection(
            turned, {0.35f, -1.0f, 0.25f}, true);
        failures += Check(std::fabs(followedTurned.x - followed.x) > 0.1f &&
            Near(followedTurned.y, followed.y, 1e-4f),
            "the optional studio key light follows camera yaw");
        // Light-space texel snapping: a fixed world point must move across the
        // shadow map only in whole texels while the camera translates.
        bool texelStable = true;
        const float texelNdc = 2.0f / 2048.0f;
        float firstX = 0.0f, firstY = 0.0f;
        for (int step = 0; step < 40; ++step)
        {
            EditorViewportState moved = state;
            moved.camera.x += 0.0137f * step;
            moved.camera.z -= 0.0091f * step;
            const EditorShadowVolume stepped = ComputeEditorShadowVolume(moved, light,
                180.0f, 360.0f, 2048);
            const auto point = Apply(stepped.viewProjection, 3.0f, 0.0f, 7.0f);
            if (step == 0) { firstX = point[0]; firstY = point[1]; continue; }
            const float texelsX = (point[0] - firstX) / texelNdc;
            const float texelsY = (point[1] - firstY) / texelNdc;
            texelStable = texelStable &&
                std::fabs(texelsX - std::round(texelsX)) < 0.02f &&
                std::fabs(texelsY - std::round(texelsY)) < 0.02f;
        }
        failures += Check(texelStable,
            "shadow map focus snaps in light space so world points move by whole texels");

        EditorRenderScene scene;
        scene.Add(Mesh("caster", "inside", target.x, target.y, target.z, 1.0f));
        scene.Add(Mesh("caster", "outside-volume", target.x + volume.right.x * 400.0f,
            target.y + volume.right.y * 400.0f, target.z + volume.right.z * 400.0f, 1.0f));
        scene.Add(Mesh("caster", "small", target.x, target.y, target.z, 0.05f));
        scene.Add(Mesh("caster", "selected-outside", target.x + volume.right.x * 400.0f,
            target.y + volume.right.y * 400.0f, target.z + volume.right.z * 400.0f,
            1.0f, true));
        EditorRenderSceneRecords records;
        records.Build(scene);
        EditorRenderBatchOptions options;
        options.pass = EditorRenderBatchPass::Shadow;
        options.shadowCasterDistance = 5000.0f;
        options.shadowVolume = &volume;
        const auto shadow = Batches(records, state, options);
        failures += Check(AcceptedScene(records, shadow) == std::set<std::uint32_t>{0, 3} &&
            shadow.statistics.culledShadowVolume == 1 &&
            shadow.statistics.culledShadowSmall == 1 &&
            shadow.batches.size() == 1 &&
            shadow.batches[0].key.pass == EditorRenderBatchPass::Shadow &&
            shadow.batches[0].key.cullMode == EditorRenderCullMode::None,
            "shadow casters are filtered by the light volume and size; selected is retained");
        options.shadowCasterDistance = 1.0f;
        const auto distance = Batches(records, state, options);
        failures += Check(AcceptedScene(records, distance) == std::set<std::uint32_t>{3} &&
            distance.statistics.culledShadowDistance == 2,
            "shadow caster distance applies independently of the volume");
        options.shadowCasterDistance = 5000.0f;
        options.maximumInstances = 1;
        failures += Check(AcceptedScene(records, Batches(records, state, options)) ==
                std::set<std::uint32_t>{3},
            "the shadow caster budget keeps the selected caster first");
    }

    // --- Invalidation ---------------------------------------------------
    {
        EditorRenderScene scene;
        scene.Add(Mesh("a", "first", 0, 0, 5, 0.5f, true));
        scene.Add(Mesh("a", "second", 1, 0, 5));
        EditorRenderSceneRecords records;
        records.Build(scene);
        const std::size_t generation = records.Generation();
        Batches(records, View(0, 0, 0, 10, 5));
        Batches(records, View(2, 0, 1, -40, 0));
        failures += Check(records.Generation() == generation,
            "camera-only batching never rebuilds the cached records");
        EditorRenderScene reselected;
        reselected.Add(Mesh("a", "first", 0, 0, 5));
        reselected.Add(Mesh("a", "second", 1, 0, 5, 0.5f, true));
        records.Build(reselected);
        failures += Check(records.Generation() != generation &&
            !records.Records()[0].selected && records.Records()[1].selected &&
            records.Instance(1).semanticColor[0] == 1.0f &&
            (records.Instance(1).flags & EditorRenderInstanceSelected) != 0 &&
            (records.Instance(0).flags & EditorRenderInstanceSelected) == 0,
            "a scene change rebuilds records with new selection payloads");
        records.Clear();
        failures += Check(records.Records().empty() && records.AssetCount() == 0 &&
            Batches(records, View()).batches.empty(),
            "cleared records submit nothing");
    }

    // --- Frame statistics ------------------------------------------------
    {
        std::vector<double> values;
        for (int i = 1; i <= 100; ++i) values.push_back(i);
        values.push_back(std::numeric_limits<double>::quiet_NaN());
        const auto summary = SummarizeEditorFrameValues(values);
        failures += Check(summary.count == 100 && summary.median == 50.0 &&
            summary.p95 == 95.0 && summary.maximum == 100.0 &&
            std::fabs(summary.average - 50.5) < 1e-9,
            "frame distributions use nearest-rank percentiles and ignore non-finite values");
        EditorFrameStatisticsCapture capture;
        capture.Begin("test", 1.0, 10.0);
        EditorFrameSample sample;
        sample.intervalMilliseconds = 16.0;
        sample.gpuFrameMilliseconds = 4.0;
        const bool early = capture.Add(sample, 10.5);
        const bool done = capture.Add(sample, 11.0);
        const bool after = capture.Add(sample, 11.5);
        failures += Check(!early && done && !after && capture.HasResult() &&
            capture.Samples().size() == 2 &&
            capture.Summary().find("test: 2 frames") == 0,
            "frame capture completes once after its window and reports one line");
        EditorFrameHistory history;
        for (int i = 0; i < 200; ++i) { sample.intervalMilliseconds = i; history.Add(sample); }
        failures += Check(history.Count() == EditorFrameHistory::Capacity &&
            history.Interval().maximum == 199.0 && history.Interval().count == 120,
            "rolling frame history is bounded");
    }
    return failures;
}
