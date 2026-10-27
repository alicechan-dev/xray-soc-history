// Headless viewport benchmark for a historical .level and its Object Library.
//
//   wxSDKEditorRenderBenchmark --level <file.level> --library <objects dir>
//       [--game-data <root>] [--frames N] [--size WxH]
//       [--camera x,y,z,yaw,pitch] [--warp] [--compare-late-runs]
//
// Inputs are opened read-only through the same probe, loader, registry,
// geometry cache, texture working set and production D3D11 renderer the
// editor uses.  Rendering goes to an offscreen target; nothing is presented,
// exported or written.  With --game-data the solid-clay modes are followed
// by textured modes: the first measures the cold texture load (background
// decoding while the camera turns), the measured frames run warm.
// --compare-late-runs then renders the textured sweep with and without
// merged late-pass runs and compares the pixels (they must be identical).
// --trace-view <folder> [--trace-cameras <file> | --trace-box ...] traces
// where views show empty space although the game draws something (see
// EditorViewTrace.h and docs/tools/wx-editor-compiled-level.md).

#include "editor_assets/EditorCompiledLevel.h"
#include "editor_assets/EditorGameDataRoot.h"
#include "editor_assets/EditorOgfModel.h"
#include "editor_assets/EditorObjectLibraryLoader.h"
#include "editor_render/EditorFrameStatistics.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderAssetWorkingSet.h"
#include "editor_render/EditorRenderBatch.h"
#include "editor_render/EditorCompiledLevelBuilder.h"
#include "EditorViewTrace.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_assets/EditorHistoricalTexture.h"
#include "editor_render/EditorSolidShading.h"
#include "editor_render/EditorStaticMeshPicking.h"
#include "editor_render/EditorTextureWorkingSet.h"
#include "editor_render/d3d11/EditorD3D11Renderer.h"
#include "editor_scene/EditorHistoricalSceneDocument.h"
#include "editor_scene/EditorHistoricalSceneProbe.h"
#include "editor_view/EditorViewportState.h"

#include <windows.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

double Milliseconds(Clock::time_point start, Clock::time_point end)
{ return std::chrono::duration<double, std::milli>(end - start).count(); }

struct Arguments
{
    std::filesystem::path level;
    std::filesystem::path library;
    std::filesystem::path gameData;
    int frames = 240;
    int width = 1280;
    int height = 720;
    bool warp = false;
    bool compareLateRuns = false;
    bool findBlack = false;      // diagnostic: identify pure-black pixels
    bool hideGameInvisible = false;
    bool compiledLevel = true;    // --no-compiled-level turns it off
    std::string dump;            // --find-black: folder for the views (PPM)
    std::string traceView;       // --trace-view: folder for view.ppm and trace.ppm
    std::string traceCameras;    // --trace-cameras: file of x,y,z,yaw,pitch lines
    std::string traceBox;        // --trace-box: x0,y0,z0,x1,y1,z1,step
    bool traceUntextured = false;  // --trace-untextured: trace solid clay views
    int traceStride = 4;
    bool haveCamera = false;
    float camera[5]{};
};

bool Parse(int argc, char** argv, Arguments& result)
{
    for (int i = 1; i < argc; ++i)
    {
        const std::string option = argv[i];
        const bool hasValue = i + 1 < argc;
        if (option == "--level" && hasValue) result.level = argv[++i];
        else if (option == "--library" && hasValue) result.library = argv[++i];
        else if (option == "--frames" && hasValue) result.frames = std::atoi(argv[++i]);
        else if (option == "--size" && hasValue)
        {
            char* end = nullptr;
            result.width = static_cast<int>(std::strtol(argv[++i], &end, 10));
            if (!end || *end != 'x') return false;
            result.height = static_cast<int>(std::strtol(end + 1, &end, 10));
            if (!end || *end != '\0') return false;
        }
        else if (option == "--camera" && hasValue)
        {
            const char* cursor = argv[++i];
            for (int value = 0; value < 5; ++value)
            {
                char* end = nullptr;
                result.camera[value] = std::strtof(cursor, &end);
                if (end == cursor || (value < 4 ? *end != ',' : *end != '\0'))
                    return false;
                cursor = end + 1;
            }
            result.haveCamera = true;
        }
        else if (option == "--game-data" && hasValue) result.gameData = argv[++i];
        else if (option == "--warp") result.warp = true;
        else if (option == "--compare-late-runs") result.compareLateRuns = true;
        else if (option == "--find-black") result.findBlack = true;
        else if (option == "--hide-game-invisible") result.hideGameInvisible = true;
        else if (option == "--no-compiled-level") result.compiledLevel = false;
        else if (option == "--dump" && hasValue) result.dump = argv[++i];
        else if (option == "--trace-view" && hasValue) result.traceView = argv[++i];
        else if (option == "--trace-cameras" && hasValue) result.traceCameras = argv[++i];
        else if (option == "--trace-box" && hasValue) result.traceBox = argv[++i];
        else if (option == "--trace-untextured") result.traceUntextured = true;
        else if (option == "--trace-stride" && hasValue) result.traceStride = (std::max)(1, std::atoi(argv[++i]));
        else return false;
    }
    return !result.level.empty() && !result.library.empty() &&
        result.frames >= 8 && result.width > 0 && result.height > 0;
}

std::string AdapterName()
{
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 description{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumAdapters1(0, &adapter)) ||
        FAILED(adapter->GetDesc1(&description)))
        return "unknown";
    char name[256]{};
    WideCharToMultiByte(CP_UTF8, 0, description.Description, -1, name,
        sizeof(name) - 1, nullptr, nullptr);
    return name;
}

float Median(std::vector<float> values)
{
    if (values.empty()) return 0.0f;
    std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
    return values[values.size() / 2];
}

struct ModeResult
{
    std::string name;
    std::vector<EditorFrameSample> samples;
    EditorD3D11Diagnostics last;
    // Material-state totals over the measured frames.
    std::size_t blendStateChanges = 0;
    std::size_t depthStateChanges = 0;
    std::size_t sortedTransparent = 0;
    std::size_t transparentRuns = 0;
    double latePassBuildMilliseconds = 0.0;
    std::size_t materialBinds = 0;
    std::size_t samplerCreations = 0;  // during the measured frames
};

void PrintDistribution(const char* label, const std::vector<EditorFrameSample>& samples,
    double EditorFrameSample::*field, bool skipNegative = false)
{
    std::vector<double> values;
    for (const auto& sample : samples)
        if (!skipNegative || sample.*field >= 0.0) values.push_back(sample.*field);
    const auto d = SummarizeEditorFrameValues(values);
    std::printf("    %-26s avg %8.3f  p50 %8.3f  p95 %8.3f  max %8.3f  (n=%zu)\n",
        label, d.average, d.median, d.p95, d.maximum, d.count);
}

double AverageOf(const std::vector<EditorFrameSample>& samples,
    double EditorFrameSample::*field)
{
    double total = 0.0;
    for (const auto& sample : samples) total += sample.*field;
    return samples.empty() ? 0.0 : total / static_cast<double>(samples.size());
}

double AverageCount(const std::vector<EditorFrameSample>& samples,
    std::size_t EditorFrameSample::*field)
{
    double total = 0.0;
    for (const auto& sample : samples) total += static_cast<double>(sample.*field);
    return samples.empty() ? 0.0 : total / static_cast<double>(samples.size());
}
}

int main(int argc, char** argv)
{
    Arguments arguments;
    if (!Parse(argc, argv, arguments))
    {
        std::cerr << "usage: wxSDKEditorRenderBenchmark --level <file.level> "
            "--library <objects dir> [--game-data <root>] [--frames N>=8] [--size WxH] "
            "[--camera x,y,z,yaw,pitch] [--warp] [--compare-late-runs]\n";
        return 2;
    }
    std::string reason;
    const auto loadStarted = Clock::now();
    EditorSceneManifest manifest;
    EditorHistoricalSceneDocument document;
    if (!EditorHistoricalSceneProbe().ProbeSceneFile(arguments.level, manifest, &reason) ||
        !document.BuildFromManifest(std::move(manifest), &reason))
    { std::cerr << "Level open failed: " << reason << '\n'; return 3; }
    EditorObjectLibrary library;
    EditorObjectLibraryLoadStatistics libraryStatistics;
    EditorRenderAssetRegistry registry;
    if (!EditorObjectLibraryLoader().Load(arguments.library, library,
            libraryStatistics, &reason) || !registry.Build(library, &reason))
    { std::cerr << "Object Library load failed: " << reason << '\n'; return 4; }
    EditorRenderGeometryCache cache;
    cache.Bind(library.Root(), &registry);
    // Spawn points draw their game models from <game data>\meshes, as in the editor.
    std::size_t gameModels = 0;
    const auto modelsStarted = Clock::now();
    if (!arguments.gameData.empty())
        gameModels = registry.SetGameModels(std::filesystem::path(arguments.gameData) / "meshes",
            CollectEditorSpawnVisualNames(document));
    const double modelMilliseconds = Milliseconds(modelsStarted, Clock::now());
    EditorRenderScene scene = BuildHistoricalRenderScene(document, registry);
    std::size_t spawnModelInstances = 0;
    for (const auto& instance : scene.Instances())
        spawnModelInstances += instance.assetId.rfind("ogf:", 0) == 0 ? 1u : 0u;
    std::printf("Spawn point game models: %zu registered, %zu instances (%.1f ms)\n", gameModels,
        spawnModelInstances, modelMilliseconds);
    EditorRenderAssetWorkingSet workingSet;
    workingSet.Rebuild(scene, registry);
    const double loadMilliseconds = Milliseconds(loadStarted, Clock::now());

    // Decode the static working set up front, as the editor's background
    // queue does before geometry is resident.
    const auto decodeStarted = Clock::now();
    std::size_t decoded = 0, decodeFailures = 0;
    std::vector<std::pair<double, std::string>> decodeTimes;
    for (const auto& entry : workingSet.Entries())
    {
        if (!entry.staticGeometry) continue;
        const EditorRenderObjectAsset* asset = registry.Find(entry.assetId);
        const auto assetStarted = Clock::now();
        if (asset && cache.Request(*asset, &reason)) ++decoded; else ++decodeFailures;
        decodeTimes.push_back({Milliseconds(assetStarted, Clock::now()), entry.assetId});
    }
    const double decodeMilliseconds = Milliseconds(decodeStarted, Clock::now());
    std::sort(decodeTimes.rbegin(), decodeTimes.rend());

    // The compiled game level's geometry that no source object covers, as
    // the editor's View > Show Compiled Game Level draws it.
    EditorCompiledLevel compiledLevel;
    std::vector<EditorCompiledTriangleStatus> compiledStatus;
    if (!arguments.gameData.empty() && arguments.compiledLevel)
    {
        const auto compiledStarted = Clock::now();
        EditorCompiledLevel& compiled = compiledLevel;
        const auto file = EditorCompiledLevelFile(arguments.gameData, arguments.level);
        if (!ReadEditorCompiledLevel(file, compiled, &reason))
            std::printf("Compiled level: not used (%s)\n", reason.c_str());
        else
        {
            const double readMilliseconds = Milliseconds(compiledStarted, Clock::now());
            std::vector<EditorCompiledLevelCover> cover;
            EditorGameDataRoot coverGameData;
            coverGameData.Configure(arguments.gameData);
            std::map<std::string, std::vector<std::uint8_t>> invisible;
            for (const auto& instance : scene.Instances())
            {
                const EditorRenderObjectAsset* asset =
                    instance.assetId.empty() ? nullptr : registry.Find(instance.assetId);
                if (!asset || asset->source != EditorRenderAssetSource::ObjectLibrary) continue;
                const auto* geometry = cache.Find(instance.assetId);
                if (!geometry) continue;
                auto& hidden = invisible[instance.assetId];
                if (hidden.empty())
                    for (const EditorHistoricalSurface& surface : geometry->surfaces)
                        hidden.push_back(coverGameData.IsGameInvisible(surface) ? 1 : 0);
                cover.push_back({geometry, ComputeEditorWorldMatrix(instance.transform),
                    (asset->objectFlags & EditorObjectHomFlag) != 0, &hidden});
            }
            const auto coverStarted = Clock::now();
            EditorCompiledLevelRemainderOptions remainderOptions;
            remainderOptions.recordStatus = !arguments.traceView.empty();
            EditorCompiledLevelRemainder remainder = BuildEditorCompiledLevelRemainder(compiled, cover,
                remainderOptions);
            compiledStatus = std::move(remainder.status);
            const double coverMilliseconds = Milliseconds(coverStarted, Clock::now());
            const auto& statistics = remainder.statistics;
            const std::string sceneName = arguments.level.stem().string();
            std::vector<std::shared_ptr<const EditorCompiledLevelPart>> parts;
            for (EditorCompiledLevelPart& part : remainder.parts)
            {
                part.geometry.assetId = EditorCompiledLevelAssetId(sceneName, part.label);
                parts.push_back(std::make_shared<const EditorCompiledLevelPart>(std::move(part)));
            }
            registry.SetCompiledLevel(sceneName, parts);
            scene = BuildHistoricalRenderScene(document, registry);
            std::size_t drawn = 0;
            for (const EditorRenderObjectAsset* asset : registry.CompiledLevelParts())
                drawn += cache.Request(*asset, &reason) ? 1u : 0u;
            std::printf("Compiled level: version %u, %zu shaders, %zu vertex and %zu index buffers "
                "(%zu unsupported), %zu leaf visuals (%zu groups, %zu skipped), %zu sectors, %zu triangles | "
                "%zu covered, %zu moved copies dropped, by %zu editor triangles | %zu kept (%zu partly covered, "
                "%zu joining moved copies) in %zu islands and %zu parts (%zu in the cache) | "
                "read %.0f ms, cover %.0f ms\n", compiled.version, compiled.shaders.size(),
                compiled.vertexBuffers.size(), compiled.indexBuffers.size(), compiled.unsupportedBuffers,
                compiled.visuals.size(), compiled.groupVisuals, compiled.skippedVisuals, compiled.sectors,
                statistics.compiledTriangles, statistics.coveredTriangles, statistics.movedTriangles,
                statistics.editorTriangles, statistics.remainingTriangles, statistics.partialTriangles,
                statistics.keptMovedTriangles, statistics.islands, statistics.parts, drawn, readMilliseconds,
                coverMilliseconds);
            std::printf("    clipped %zu triangles by %zu scene triangles on their plane; %zu piece triangles\n",
                statistics.clippedTriangles, statistics.clipOverlaps, statistics.pieceTriangles);
            for (std::size_t type = 0; type < statistics.typeTriangles.size(); ++type)
                if (statistics.typeTriangles[type])
                    std::printf("    %s: %zu triangles, %zu dropped\n",
                        ToString(static_cast<EditorOgfModelType>(type)), statistics.typeTriangles[type],
                        statistics.typeCovered[type]);
            for (std::size_t i = 0; i < parts.size() && i < 8; ++i)
            {
                const EditorCompiledLevelPart& part = *parts[i];
                std::printf("    %s: %zu triangles (%zu partly covered, %zu moved), %zu surfaces, centre %.1f %.1f %.1f, "
                    "visuals %s, sectors %s\n", part.label.c_str(), part.triangles, part.partialTriangles,
                    part.keptMovedTriangles, part.geometry.surfaces.size(),
                    0.5f * (part.bounds.minX + part.bounds.maxX), 0.5f * (part.bounds.minY + part.bounds.maxY),
                    0.5f * (part.bounds.minZ + part.bounds.maxZ),
                    FormatEditorCompiledLevelChunks(part.visuals, 6).c_str(),
                    FormatEditorCompiledLevelChunks(part.sectors, 6).c_str());
            }
            if (drawn != parts.size())
                std::printf("    not all parts drawn: %s\n", reason.c_str());
        }
    }

    EditorRenderSceneRecords records;
    const auto recordsStarted = Clock::now();
    records.Build(scene);
    const double recordMilliseconds = Milliseconds(recordsStarted, Clock::now());
    const auto& recordStatistics = records.Statistics();

    std::map<std::string, std::size_t> perAsset;
    std::size_t potentialTriangles = 0, decodedRecords = 0;
    std::vector<float> xs, ys, zs;
    for (const auto& record : records.Records())
    {
        const std::string& id = records.AssetId(record.assetSlot);
        ++perAsset[id];
        xs.push_back(record.center.x); ys.push_back(record.center.y);
        zs.push_back(record.center.z);
        if (const auto* geometry = cache.Find(id))
        { potentialTriangles += geometry->totalTriangles; ++decodedRecords; }
    }
    std::vector<std::pair<std::size_t, std::string>> ranked;
    std::size_t repeatedAssets = 0, instancesOfRepeated = 0;
    for (const auto& pair : perAsset)
    {
        ranked.push_back({pair.second, pair.first});
        if (pair.second > 1) { ++repeatedAssets; instancesOfRepeated += pair.second; }
    }
    std::sort(ranked.rbegin(), ranked.rend());

    std::printf("Level: %s\nObject Library: %s (%zu entries)\nAdapter: %s%s\n",
        arguments.level.string().c_str(), arguments.library.string().c_str(),
        libraryStatistics.entriesLoaded, arguments.warp ? "WARP (forced)" :
        AdapterName().c_str(), arguments.warp ? "" : " (hardware)");
    std::printf("Load %.1f ms, decode %zu static assets in %.1f ms (%zu failed), "
        "records %.3f ms\n", loadMilliseconds, decoded, decodeMilliseconds,
        decodeFailures, recordMilliseconds);
    std::printf("Slowest single-asset decodes (each blocks its calling thread):");
    for (std::size_t i = 0; i < decodeTimes.size() && i < 6; ++i)
        std::printf(" %s %.0f ms%s", decodeTimes[i].second.c_str(), decodeTimes[i].first,
            i + 1 < (std::min)(decodeTimes.size(), std::size_t{6}) ? "," : "\n");
    std::size_t decodesOver50 = 0;
    for (const auto& item : decodeTimes) decodesOver50 += item.first > 50.0 ? 1u : 0u;
    std::printf("Asset decodes over 50 ms: %zu of %zu\n", decodesOver50, decodeTimes.size());
    std::printf("Scene records %zu | working set %zu unique assets (%zu static, %zu skeletal, "
        "%zu missing)\n", recordStatistics.sceneInstances,
        workingSet.Statistics().uniqueAssets, workingSet.Statistics().staticAssets,
        workingSet.Statistics().skeletalDeferredAssets,
        workingSet.Statistics().missingAssets);
    std::printf("Static mesh instances %zu over %zu assets (%zu with decoded geometry) | "
        "excluded: hidden %zu, no asset %zu, skeletal %zu, unsupported/missing %zu, "
        "invalid bounds %zu, invalid transform %zu | mirrored %zu\n",
        recordStatistics.meshRecords, recordStatistics.uniqueAssets, decodedRecords,
        recordStatistics.hidden, recordStatistics.withoutAsset,
        recordStatistics.skeletalDeferred, recordStatistics.nonStaticOrUnsupported,
        recordStatistics.invalidBounds, recordStatistics.invalidTransform,
        recordStatistics.mirrored);
    std::printf("Repeated assets %zu covering %zu instances | all-instance triangles %zu\n",
        repeatedAssets, instancesOfRepeated, potentialTriangles);
    std::printf("Most repeated:");
    for (std::size_t i = 0; i < ranked.size() && i < 8; ++i)
        std::printf(" %s x%zu%s", ranked[i].second.c_str(), ranked[i].first,
            i + 1 < (std::min)(ranked.size(), std::size_t{8}) ? "," : "\n");

    EditorViewportState state;
    state.width = arguments.width;
    state.height = arguments.height;
    if (arguments.haveCamera)
    {
        state.camera.x = arguments.camera[0]; state.camera.y = arguments.camera[1];
        state.camera.z = arguments.camera[2]; state.camera.yaw = arguments.camera[3];
        state.camera.pitch = arguments.camera[4];
    }
    else
    {
        state.camera.x = Median(xs); state.camera.y = Median(ys) + 3.0f;
        state.camera.z = Median(zs); state.camera.pitch = -10.0f;
    }
    std::printf("Camera (%.2f, %.2f, %.2f) pitch %.1f, 360 deg yaw sweep over %d frames, "
        "%dx%d\n", state.camera.x, state.camera.y, state.camera.z, state.camera.pitch,
        arguments.frames, arguments.width, arguments.height);

    // Same-camera comparison of the old per-object CPU preparation (bounds,
    // world and normal matrices rebuilt per instance per frame) with the
    // cached-record culling and batching used now.
    {
        constexpr int Repeats = 50;
        const auto reconstructionStarted = Clock::now();
        volatile float sink = 0.0f;
        for (int repeat = 0; repeat < Repeats; ++repeat)
            for (const auto& instance : scene.Instances())
            {
                if (instance.assetId.empty() || !instance.visible) continue;
                const auto bounds = ComputeEditorWireframeWorldBounds(instance);
                std::array<float, 9> normal{};
                ComputeEditorNormalMatrix(instance.transform, normal);
                const auto world = ComputeEditorWorldMatrix(instance.transform);
                sink = sink + bounds.radius + normal[0] + world[0];
            }
        const double reconstruction = Milliseconds(reconstructionStarted, Clock::now()) / Repeats;
        EditorRenderBatchCollection collection;
        EditorRenderBatchOptions options;
        const auto cachedStarted = Clock::now();
        for (int repeat = 0; repeat < Repeats; ++repeat)
            BuildEditorRenderBatches(records, state, options, collection);
        const double cached = Milliseconds(cachedStarted, Clock::now()) / Repeats;
        std::printf("CPU per frame: per-instance bounds+matrices reconstruction %.3f ms "
            "(one pass; the old renderer did bounds twice) vs cached cull+batch %.3f ms\n",
            reconstruction, cached);
    }

    EditorD3D11Renderer renderer;
    if (!renderer.InitializeOffscreen(arguments.width, arguments.height,
            arguments.warp, &reason))
    { std::cerr << "Renderer initialization failed: " << reason << '\n'; return 5; }
    renderer.Bind(&registry, &cache);
    renderer.SetScene(scene);

    EditorGameDataRoot gameData;
    EditorTextureWorkingSet textures;
    const bool textured = !arguments.gameData.empty();
    if (textured)
    {
        const auto configureStarted = Clock::now();
        const auto& report = gameData.Configure(arguments.gameData);
        std::printf("Game-data root: %s (%.1f ms)\n", report.Summary().c_str(),
            Milliseconds(configureStarted, Clock::now()));
        if (!report.Usable()) { std::cerr << "Game-data root unusable\n"; return 8; }
        textures.Bind(&gameData);
        renderer.BindTextures(&textures);
    }

    if (!arguments.traceView.empty())
    {
        // Diagnostic: where rendered views show the background although the
        // game shows compiled geometry there, and why (EditorViewTrace.h).
        // One view (--camera) writes view.ppm and the classified trace.ppm.
        // --trace-cameras traces every camera of a file (x,y,z,yaw,pitch per
        // line, # comments).  --trace-box x0,y0,z0,x1,y1,z1,step looks from
        // every point of a grid over the box that the game shows as enclosed
        // open space (no compiled back face around it, a compiled floor 0.8
        // to 2.5 m below, a ceiling above, at most 10 of 98 directions open,
        // no surface within 0.3 m) in 18
        // directions.  Those
        // write view_N.ppm and trace_N.ppm only for views with a problem.
        if (!textured || compiledLevel.visuals.empty())
        { std::cerr << "--trace-view needs --game-data and a compiled level\n"; return 8; }
        const EditorRenderScene shown = arguments.hideGameInvisible ?
            HideEditorHomOccluders(scene, registry) : scene;
        renderer.SetScene(shown);
        EditorD3D11RenderOptions options;
        options.texturedPreview = !arguments.traceUntextured;
        options.drawGameInvisibleSurfaces = !arguments.hideGameInvisible;
        // Magenta, which no shaded surface here comes close to, so a texel
        // cannot pass for empty space.
        options.clearColor = {1.0f, 0.0f, 1.0f};
        std::vector<EditorViewportCamera> cameras;
        std::vector<std::array<float, 3>> points;
        if (!arguments.traceBox.empty())
        {
            float box[7]{};
            if (std::sscanf(arguments.traceBox.c_str(), "%f,%f,%f,%f,%f,%f,%f", &box[0], &box[1], &box[2],
                    &box[3], &box[4], &box[5], &box[6]) != 7 || !(box[6] > 0.05f))
            { std::cerr << "--trace-box wants x0,y0,z0,x1,y1,z1,step\n"; return 8; }
            for (float x = box[0]; x <= box[3] + 1e-3f; x += box[6])
                for (float y = box[1]; y <= box[4] + 1e-3f; y += box[6])
                    for (float z = box[2]; z <= box[5] + 1e-3f; z += box[6])
                        points.push_back({x, y, z});
        }
        else if (!arguments.traceCameras.empty())
        {
            std::FILE* list = std::fopen(arguments.traceCameras.c_str(), "r");
            if (!list) { std::cerr << "--trace-cameras: cannot open the file\n"; return 8; }
            char line[256];
            while (std::fgets(line, sizeof line, list))
            {
                EditorViewportCamera camera = state.camera;
                if (line[0] != '#' && std::sscanf(line, "%f,%f,%f,%f,%f", &camera.x, &camera.y, &camera.z,
                        &camera.yaw, &camera.pitch) == 5)
                    cameras.push_back(camera);
            }
            std::fclose(list);
            if (cameras.empty()) { std::cerr << "--trace-cameras: no cameras\n"; return 8; }
        }
        else cameras.push_back(state.camera);
        const bool single = arguments.traceBox.empty() && arguments.traceCameras.empty();

        // One tracer for a box 30 m around every camera and point.
        std::array<float, 3> low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
        const auto extend = [&](float x, float y, float z)
        {
            const float p[3] = {x, y, z};
            for (int k = 0; k < 3; ++k)
            {
                low[k] = (std::min)(low[k], p[k] - 30.0f);
                high[k] = (std::max)(high[k], p[k] + 30.0f);
            }
        };
        for (const auto& camera : cameras) extend(camera.x, camera.y, camera.z);
        for (const auto& point : points) extend(point[0], point[1], point[2]);
        EditorViewTraceSource source;
        source.scene = &shown;
        source.cache = &cache;
        source.level = &compiledLevel;
        source.status = &compiledStatus;
        if (arguments.hideGameInvisible)
            source.hidden = [&](const EditorStaticAssetGeometry& geometry, std::uint32_t surface)
            { return gameData.IsGameInvisible(geometry.surfaces[surface]); };
        // Compiled surfaces the game alpha-tests or blends, as the editor's
        // material path resolves their engine shader through shaders.xr.
        std::vector<char> seeThrough;
        for (const std::string& entry : compiledLevel.shaders)
        {
            EditorHistoricalSurface surface;
            SplitEditorCompiledShader(entry, surface.shader, surface.texture);
            const EditorMaterialAlphaMode mode =
                ResolveEditorHistoricalMaterial(surface, &gameData.Shaders()).alphaMode;
            seeThrough.push_back(mode == EditorMaterialAlphaMode::AlphaTest ||
                mode == EditorMaterialAlphaMode::AlphaTestBlend || mode == EditorMaterialAlphaMode::Blend);
        }
        source.seeThrough = [&seeThrough](std::uint32_t shader)
        { return shader < seeThrough.size() && seeThrough[shader]; };
        std::string seeThroughNames;
        for (std::size_t shader = 0; shader < seeThrough.size(); ++shader)
            if (seeThrough[shader]) seeThroughNames += "\n    " + compiledLevel.shaders[shader];
        std::printf("Trace: %zu of %zu compiled shader entries are alpha-tested or blended:%s\n",
            static_cast<std::size_t>(std::count(seeThrough.begin(), seeThrough.end(), 1)), seeThrough.size(),
            seeThroughNames.c_str());
        const auto traceStarted = Clock::now();
        const EditorViewTrace tracer(source, low, high);
        std::printf("Trace box (%.1f %.1f %.1f)-(%.1f %.1f %.1f): %zu scene and %zu compiled triangles (%.0f ms)\n",
            low[0], low[1], low[2], high[0], high[1], high[2], tracer.SceneTriangles(), tracer.CompiledTriangles(),
            Milliseconds(traceStarted, Clock::now()));
        if (!points.empty())
        {
            const auto placeStarted = Clock::now();
            std::size_t solid = 0, noFloor = 0, noCeiling = 0, close = 0, enclosed = 0;
            for (const auto& point : points)
            {
                const EditorViewTracePlace place = tracer.Place(point);
                if (place.back > 2) { ++solid; continue; }
                if (place.floor < 0.8f || place.floor > 2.5f) { ++noFloor; continue; }
                if (place.ceiling < 0.0f || place.open > 10) { ++noCeiling; continue; }
                if (place.nearest < 0.3f) { ++close; continue; }
                ++enclosed;
                for (int yaw = 0; yaw < 360; yaw += 60)
                    for (const float pitch : {-40.0f, 0.0f, 40.0f})
                    {
                        EditorViewportCamera camera = state.camera;
                        camera.x = point[0]; camera.y = point[1]; camera.z = point[2];
                        camera.yaw = static_cast<float>(yaw);
                        camera.pitch = pitch;
                        cameras.push_back(camera);
                    }
            }
            std::printf("Trace box points: %zu, inside the ground or a wall %zu, no floor 0.8-2.5 m below %zu, "
                "open above or around %zu, within 0.3 m of a surface %zu, enclosed %zu: %zu views (%.0f ms)\n", points.size(),
                solid, noFloor, noCeiling, close, enclosed, cameras.size(), Milliseconds(placeStarted, Clock::now()));
        }

        const std::filesystem::path folder(arguments.traceView);
        const auto writePpm = [](const std::filesystem::path& path, const std::vector<std::uint32_t>& pixels,
            int width, int height)
        {
            std::FILE* file = std::fopen(path.string().c_str(), "wb");
            if (!file) return;
            std::fprintf(file, "P6\n%d %d\n255\n", width, height);
            for (std::uint32_t p : pixels)
            {
                const unsigned char rgb[3] = {static_cast<unsigned char>(p & 255),
                    static_cast<unsigned char>((p >> 8) & 255), static_cast<unsigned char>((p >> 16) & 255)};
                std::fwrite(rgb, 1, 3, file);
            }
            std::fclose(file);
        };
        struct Total { std::size_t rays = 0, views = 0, firstView = 0; EditorViewTraceDetail example; };
        std::map<std::tuple<int, std::string, std::uint32_t>, Total> totals;
        std::array<std::size_t, EditorViewTraceClasses> counts{};
        std::size_t problemViews = 0, traced = 0, background = 0;
        const auto viewsStarted = Clock::now();
        for (std::size_t index = 0; index < cameras.size(); ++index)
        {
            EditorViewportState view = state;
            view.camera = cameras[index];
            for (int frame = 0; frame < 2000; ++frame)
            {
                textures.Pump();
                if (!renderer.Render(view, options)) { std::cerr << "Render failed\n"; return 6; }
                const auto& d = renderer.Diagnostics();
                if (frame > 4 && d.pendingTextureSlots == 0 && d.uploadsThisFrame == 0 &&
                    d.textureUploadsThisFrame == 0 && !textures.HasPendingWork())
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            EditorViewTraceView trace;
            if (!renderer.ReadPixels(trace.pixels, trace.width, trace.height))
            { std::cerr << "Readback failed\n"; return 9; }
            trace.view = view;
            trace.stride = arguments.traceStride;
            trace.background = {255, 0, 255};
            const std::string suffix = single ? std::string() : "_" + std::to_string(index);
            trace.overlay = folder / ("trace" + suffix + ".ppm");
            const EditorViewTraceResult result = tracer.Classify(trace);
            if (single || result.problems)
            {
                if (!single) std::printf("[%zu] ", index);
                PrintEditorViewTrace(view.camera, result, single, single ? 24 : 4);
                writePpm(folder / ("view" + suffix + ".ppm"), trace.pixels, trace.width, trace.height);
            }
            else
            {
                std::error_code ignored;
                std::filesystem::remove(trace.overlay, ignored);
            }
            if (result.problems) ++problemViews;
            traced += result.traced;
            background += result.background;
            for (int value = 0; value < EditorViewTraceClasses; ++value) counts[value] += result.counts[value];
            for (const EditorViewTraceDetail& detail : result.details)
            {
                Total& total = totals[{detail.value, detail.shader, detail.visual}];
                if (total.views++ == 0) { total.firstView = index; total.example = detail; }
                total.rays += detail.rays;
            }
        }
        if (!single)
        {
            std::printf("Traced %zu views (%.0f ms), %zu pixels: %zu background; %zu views with problems\n",
                cameras.size(), Milliseconds(viewsStarted, Clock::now()), traced, background, problemViews);
            for (int value = 0; value < EditorViewTraceClasses; ++value)
                if (counts[value])
                    std::printf("  %8zu  %s%s\n", counts[value], EditorViewTraceClassName(value),
                        EditorViewTraceProblem(value) ? "  [problem]" : "");
            std::vector<std::pair<std::size_t, const std::tuple<int, std::string, std::uint32_t>*>> worst;
            for (const auto& [key, total] : totals) worst.push_back({total.rays, &key});
            std::sort(worst.begin(), worst.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            for (std::size_t i = 0; i < worst.size() && i < 30; ++i)
            {
                const Total& total = totals[*worst[i].second];
                std::printf("    class %d  %6zu rays in %4zu views  visual %u  %s  (e.g. view %zu pixel %d,%d at "
                    "%.2f m, triangle %u)\n", total.example.value, total.rays, total.views, total.example.visual,
                    total.example.shader.c_str(), total.firstView, total.example.x, total.example.y,
                    total.example.distance, total.example.triangle);
            }
        }
        return 0;
    }
    if (arguments.findBlack)
    {
        // Diagnostic: which surfaces draw pure black (0,0,0) pixels in the
        // shaded textured preview with shadows, around the given camera.
        // Each sampled black pixel is identified by a pick ray (which ignores
        // culling, so a hit can occasionally be a nearer back face).
        if (!textured) { std::cerr << "--find-black needs --game-data\n"; return 8; }
        // --hide-game-invisible: as View > Show Game-Invisible Geometry off.
        const EditorRenderScene shown = arguments.hideGameInvisible ?
            HideEditorHomOccluders(scene, registry) : scene;
        renderer.SetScene(shown);
        EditorD3D11RenderOptions options;
        options.texturedPreview = true;
        options.drawGameInvisibleSurfaces = !arguments.hideGameInvisible;
        const EditorStaticMeshSurfaceFilter skip = arguments.hideGameInvisible ?
            EditorStaticMeshSurfaceFilter([&](const EditorStaticAssetGeometry& geometry, std::uint32_t surface)
            { return gameData.IsGameInvisible(geometry.surfaces[surface]); }) : EditorStaticMeshSurfaceFilter{};
        struct Found { std::size_t pixels = 0; std::string path; };
        std::map<std::pair<std::string, std::uint32_t>, Found> found;
        std::size_t views = 0, black = 0, background = 0, total = 0, sampled = 0, unpicked = 0;
        for (int yawStep = -3; yawStep <= 3; ++yawStep)
            for (int pitchStep = 0; pitchStep <= 2; ++pitchStep)
            {
                EditorViewportState view = state;
                view.camera.yaw = state.camera.yaw + 30.0f * yawStep;
                view.camera.pitch = state.camera.pitch + 20.0f * pitchStep;
                for (int frame = 0; frame < 2000; ++frame)
                {
                    textures.Pump();
                    if (!renderer.Render(view, options)) { std::cerr << "Render failed\n"; return 6; }
                    const auto& d = renderer.Diagnostics();
                    if (frame > 4 && d.pendingTextureSlots == 0 && d.uploadsThisFrame == 0 &&
                        d.textureUploadsThisFrame == 0 && !textures.HasPendingWork())
                        break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                std::vector<std::uint32_t> pixels;
                int width = 0, height = 0;
                if (!renderer.ReadPixels(pixels, width, height)) { std::cerr << "Readback failed\n"; return 9; }
                ++views;
                std::size_t viewBlack = 0, viewBackground = 0;
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < width; ++x)
                    {
                        const std::uint32_t p = pixels[static_cast<std::size_t>(y) * width + x];
                        const int r = p & 255, g = (p >> 8) & 255, b = (p >> 16) & 255;
                        if (std::abs(r - 85) <= 1 && std::abs(g - 85) <= 1 && std::abs(b - 85) <= 1)  // clear color
                            ++viewBackground;
                        if (r > 2 || g > 2 || b > 2) continue;
                        ++viewBlack;
                        if ((x + y * 7) % 11 != 0) continue;
                        ++sampled;
                        const EditorStaticMeshPickResult pick =
                            PickEditorStaticMesh(shown, cache, view, x + 0.5f, y + 0.5f, true, skip);
                        if (!pick.hit) { ++unpicked; continue; }
                        const EditorStaticAssetGeometry* geometry = cache.Find(pick.assetId);
                        std::uint32_t surface = EditorUnassignedSurface;
                        if (geometry && pick.meshIndex < geometry->meshes.size() &&
                            pick.triangleIndex < geometry->meshes[pick.meshIndex].faceSurfaces.size())
                            surface = geometry->meshes[pick.meshIndex].faceSurfaces[pick.triangleIndex];
                        Found& entry = found[{pick.assetId, surface}];
                        ++entry.pixels;
                        entry.path = pick.logicalPath;
                    }
                black += viewBlack; background += viewBackground;
                total += pixels.size();
                std::printf("view yaw %.0f pitch %.0f: black %.1f%%, background %.1f%%\n",
                    view.camera.yaw, view.camera.pitch, 100.0 * viewBlack / pixels.size(),
                    100.0 * viewBackground / pixels.size());
                if (!arguments.dump.empty())
                {
                    char name[96];
                    std::snprintf(name, sizeof(name), "view_y%+04.0f_p%+03.0f.ppm",
                        view.camera.yaw, view.camera.pitch);
                    std::FILE* file = std::fopen((std::filesystem::path(arguments.dump) / name).string().c_str(), "wb");
                    if (file)
                    {
                        std::fprintf(file, "P6\n%d %d\n255\n", width, height);
                        for (std::uint32_t p : pixels)
                        {
                            const unsigned char rgb[3] = {static_cast<unsigned char>(p & 255),
                                static_cast<unsigned char>((p >> 8) & 255), static_cast<unsigned char>((p >> 16) & 255)};
                            std::fwrite(rgb, 1, 3, file);
                        }
                        std::fclose(file);
                    }
                }
            }
        std::printf("\n%zu views: black %.2f%%, background %.2f%% | sampled %zu black pixels, %zu without a pick\n",
            views, 100.0 * black / total, 100.0 * background / total, sampled, unpicked);
        std::vector<std::pair<std::pair<std::string, std::uint32_t>, Found>> sorted(found.begin(), found.end());
        std::sort(sorted.begin(), sorted.end(),
            [](const auto& a, const auto& b) { return a.second.pixels > b.second.pixels; });
        for (const auto& [key, entry] : sorted)
        {
            const EditorStaticAssetGeometry* geometry = cache.Find(key.first);
            std::printf("%6zu  %s (%s)", entry.pixels, key.first.c_str(), entry.path.c_str());
            if (!geometry || key.second >= geometry->surfaces.size()) { std::printf(" | unassigned\n"); continue; }
            const EditorHistoricalSurface& s = geometry->surfaces[key.second];
            EditorHistoricalMaterial material = gameData.ResolveMaterial(s);
            if (geometry->objectFlags & EditorObjectHomFlag)
                material = EditorHomOccluderMaterial(std::move(material));
            std::printf(" | %s | %s (%s, %s) | %s", s.name.c_str(), s.shader.c_str(),
                material.blenderClass.c_str(), ToString(material.alphaMode),
                s.texture.empty() ? "-" : s.texture.c_str());
            if (!material.detailTextureId.empty()) std::printf(" + detail %s", material.detailTextureId.c_str());
            const EditorTextureResolution resolved = material.textureId.empty() ?
                EditorTextureResolution{} : gameData.Textures().Resolve(material.textureId);
            EditorDdsTexture texture;
            if (resolved.status == EditorTextureResolutionStatus::Resolved &&
                LoadEditorHistoricalTexture(gameData.Textures().Root(), resolved.relativePath,
                    texture) == EditorTextureLoadStatus::Loaded)
                std::printf(" [%s %ux%u, %zu level(s)%s]", texture.sourceFormat.c_str(), texture.width,
                    texture.height, texture.mips.size(),
                    EditorTextureHasTransparentTexels(texture) ? ", transparent texels" : "");
            std::printf("\n");
        }
        renderer.Shutdown();
        return 0;
    }

    struct Mode
    {
        const char* name;
        EditorD3D11SubmissionMode submission;
        bool shadows;
        bool textured;
        EditorMaterialDebugMode debug = EditorMaterialDebugMode::Off;
    };
    std::vector<Mode> modes = {
        {"clay instanced, shadows on", EditorD3D11SubmissionMode::Instanced, true, false},
        {"clay per-object A/B, shadows on", EditorD3D11SubmissionMode::PerObjectDiagnostic, true, false},
        {"clay instanced, shadows off", EditorD3D11SubmissionMode::Instanced, false, false},
        {"clay per-object A/B, shadows off", EditorD3D11SubmissionMode::PerObjectDiagnostic, false, false}};
    if (textured)
    {
        modes.push_back({"textured instanced, shadows on", EditorD3D11SubmissionMode::Instanced, true, true});
        modes.push_back({"textured instanced, shadows off", EditorD3D11SubmissionMode::Instanced, false, true});
        modes.push_back({"textured instanced, shadows on, Mip Level debug",
            EditorD3D11SubmissionMode::Instanced, true, true, EditorMaterialDebugMode::MipLevel});
    }
    std::vector<ModeResult> results;
    bool coldReported = false;
    for (const Mode& mode : modes)
    {
        EditorD3D11RenderOptions options;
        options.submissionMode = mode.submission;
        options.shadows = mode.shadows;
        options.texturedPreview = mode.textured;
        options.materialDebug = mode.debug;
        EditorViewportState frameState = state;
        // Warm up: upload every resident asset and fill the GPU timer ring.
        // Textured modes also wait for every texture the turning camera
        // requests; the first one reports that cold load.
        double slowestUploadFrame = 0.0, slowestTextureFrame = 0.0;
        std::size_t uploadFrames = 0, textureFrames = 0;
        const auto warmStarted = Clock::now();
        int warmFrames = 0;
        for (int quiet = 0; warmFrames < 20000 && quiet < 72; ++warmFrames)
        {
            frameState.camera.yaw = state.camera.yaw + 360.0f * warmFrames / 64.0f;
            if (mode.textured) textures.Pump();
            if (!renderer.Render(frameState, options))
            { std::cerr << "Render failed during warm-up\n"; return 6; }
            const auto& d = renderer.Diagnostics();
            const bool busy = d.uploadsThisFrame != 0 || (mode.textured &&
                (d.textureUploadsThisFrame != 0 || d.pendingTextureSlots != 0 ||
                    textures.HasPendingWork()));
            // A full turn (64 frames) without work ends the warm-up.
            quiet = busy ? 0 : quiet + 1;
            if (d.uploadsThisFrame != 0)
            {
                ++uploadFrames;
                slowestUploadFrame = (std::max)(slowestUploadFrame,
                    d.geometryUploadMilliseconds);
            }
            if (d.textureUploadsThisFrame != 0)
            {
                ++textureFrames;
                slowestTextureFrame = (std::max)(slowestTextureFrame,
                    d.textureUploadMilliseconds);
            }
            if (busy && mode.textured && textures.InFlight() != 0)
                std::this_thread::yield();
        }
        if (uploadFrames != 0)
            std::printf("[%s] warm-up: %zu frames uploaded geometry (up to 4 assets each), "
                "slowest upload frame %.1f ms\n", mode.name, uploadFrames, slowestUploadFrame);
        if (mode.textured && !coldReported)
        {
            coldReported = true;
            const auto& t = textures.Statistics();
            std::printf("[%s] cold textures: %.0f ms over %d frames | %zu textures loaded on the "
                "loader thread (%.0f ms total, slowest %.1f ms) | %zu upload frames, slowest "
                "texture upload frame %.2f ms | peak decoded-not-uploaded %.1f MB | resident %zu,"
                " missing %zu, unsupported %zu, malformed %zu\n", mode.name,
                Milliseconds(warmStarted, Clock::now()), warmFrames, t.loads,
                t.loadMilliseconds, t.maximumLoadMilliseconds, textureFrames,
                slowestTextureFrame, static_cast<double>(t.peakReadyBytes) / (1024.0 * 1024.0),
                t.resident, t.missing, t.unsupported, t.malformed);
        }
        ModeResult result;
        result.name = mode.name;
        const std::size_t samplersBefore = renderer.Diagnostics().samplerCreations;
        auto previous = Clock::now();
        for (int frame = 0; frame < arguments.frames; ++frame)
        {
            frameState.camera.yaw = state.camera.yaw + 360.0f * frame / arguments.frames;
            const auto started = Clock::now();
            if (!renderer.Render(frameState, options))
            { std::cerr << "Render failed\n"; return 7; }
            const auto finished = Clock::now();
            const auto& d = renderer.Diagnostics();
            EditorFrameSample sample;
            sample.intervalMilliseconds = Milliseconds(previous, finished);
            sample.paintMilliseconds = Milliseconds(started, finished);
            previous = finished;
            sample.rendererMilliseconds = d.cpuFrameMilliseconds;
            sample.mainCullMilliseconds = d.mainCullMilliseconds;
            sample.mainBatchMilliseconds = d.mainBatchMilliseconds;
            sample.shadowSelectionMilliseconds = d.shadowSelectionMilliseconds;
            sample.shadowBatchMilliseconds = d.shadowBatchMilliseconds;
            sample.geometryUploadMilliseconds = d.geometryUploadMilliseconds;
            sample.instanceUploadMilliseconds = d.instanceUploadMilliseconds;
            sample.shadowSubmissionMilliseconds = d.shadowSubmissionMilliseconds;
            sample.mainSubmissionMilliseconds = d.mainSubmissionMilliseconds;
            sample.presentMilliseconds = d.presentMilliseconds;
            if (d.gpuTimingValid)
            {
                sample.gpuFrameMilliseconds = d.gpuFrameMilliseconds;
                sample.gpuShadowMilliseconds = d.gpuShadowMilliseconds;
                sample.gpuMainMilliseconds = d.gpuMainMilliseconds;
            }
            sample.instancesDrawn = d.instancesDrawn;
            sample.mainDrawCalls = d.mainInstancedDrawCalls;
            sample.shadowDrawCalls = d.shadowDrawCalls;
            sample.shadowCasters = d.shadowCasters;
            sample.triangles = d.trianglesSubmitted;
            sample.shadowTriangles = d.shadowTrianglesSubmitted;
            sample.geometryUploads = d.uploadsThisFrame;
            sample.instanceMaps = d.instanceMaps;
            sample.materialDraws = d.materialDraws;
            sample.textureBinds = d.textureBinds;
            sample.texturedSlots = d.texturedSlots;
            sample.pendingTextureSlots = d.pendingTextureSlots;
            sample.fallbackSlots = d.missingTextureSlots + d.unsupportedTextureSlots +
                d.unsupportedMaterialSlots + d.noUvSlots + d.unassignedSlots;
            sample.textureUploads = d.textureUploadsThisFrame;
            sample.cameraOnly = d.cameraOnlyFrame;
            result.samples.push_back(sample);
            result.blendStateChanges += d.blendStateChanges;
            result.depthStateChanges += d.depthStateChanges;
            result.sortedTransparent += d.sortedTransparentInstances;
            result.transparentRuns += d.transparentRuns;
            result.latePassBuildMilliseconds += d.latePassBuildMilliseconds;
            result.materialBinds += d.materialBinds;
            result.last = d;
        }
        result.samplerCreations = renderer.Diagnostics().samplerCreations - samplersBefore;
        results.push_back(std::move(result));
    }

    for (const ModeResult& result : results)
    {
        const auto& s = result.samples;
        const auto& d = result.last;
        std::size_t cameraOnly = 0, uploads = 0, largestMain = 0, maxInstances = 0;
        for (const auto& sample : s)
        {
            cameraOnly += sample.cameraOnly ? 1u : 0u;
            uploads += sample.geometryUploads;
            maxInstances = (std::max)(maxInstances, sample.instancesDrawn);
        }
        largestMain = d.largestMainBatch;
        std::printf("\n[%s] %zu frames, camera-only %zu, geometry uploads %zu, fallback %zu, "
            "pending %zu, instance capacity %zu, chunk-fallback %s\n",
            result.name.c_str(), s.size(), cameraOnly, uploads, d.fallbackBounds,
            d.pendingGeometryInstances, d.instanceCapacity,
            d.usingFallbackInstancing ? "yes" : "no");
        std::printf("    avg visible instances %.0f (max %zu) | main draws %.1f | batches %zu "
            "(last frame), largest %zu | shadow casters %.0f, shadow draws %.1f | triangles "
            "main %.0f shadow %.0f | instance maps %.1f\n",
            AverageCount(s, &EditorFrameSample::instancesDrawn), maxInstances,
            AverageCount(s, &EditorFrameSample::mainDrawCalls), d.mainBatches, largestMain,
            AverageCount(s, &EditorFrameSample::shadowCasters),
            AverageCount(s, &EditorFrameSample::shadowDrawCalls),
            AverageCount(s, &EditorFrameSample::triangles),
            AverageCount(s, &EditorFrameSample::shadowTriangles),
            AverageCount(s, &EditorFrameSample::instanceMaps));
        if (d.texturedPreview)
        {
            std::size_t textureUploads = 0;
            for (const auto& sample : s) textureUploads += sample.textureUploads;
            std::printf("    material draws %.1f | texture binds %.1f | slots textured %.0f "
                "pending %.0f fallback %.0f | cutout shadow draws %zu, blend draws %zu (last "
                "frame) | textures resident %zu (%.1f MB), uploads during frames %zu | "
                "geometry %.1f MB\n",
                AverageCount(s, &EditorFrameSample::materialDraws),
                AverageCount(s, &EditorFrameSample::textureBinds),
                AverageCount(s, &EditorFrameSample::texturedSlots),
                AverageCount(s, &EditorFrameSample::pendingTextureSlots),
                AverageCount(s, &EditorFrameSample::fallbackSlots),
                d.shadowCutoutDraws, d.blendDrawCalls, d.texturesResident,
                static_cast<double>(d.textureGpuBytes) / (1024.0 * 1024.0), textureUploads,
                static_cast<double>(d.gpuBytes) / (1024.0 * 1024.0));
            const double frames = s.empty() ? 1.0 : static_cast<double>(s.size());
            const double textured = AverageCount(s, &EditorFrameSample::texturedSlots);
            const double pending = AverageCount(s, &EditorFrameSample::pendingTextureSlots);
            std::printf("    material binds %.1f | blend/depth state changes %.1f/%.1f | sorted "
                "transparent instances %.1f in %.1f runs (built in %.3f ms) | detail slots %zu | texture residency hit %.1f%% | "
                "filter %s, mips %s, sampler creations while measuring %zu\n",
                static_cast<double>(result.materialBinds) / frames,
                static_cast<double>(result.blendStateChanges) / frames,
                static_cast<double>(result.depthStateChanges) / frames,
                static_cast<double>(result.sortedTransparent) / frames,
                static_cast<double>(result.transparentRuns) / frames,
                result.latePassBuildMilliseconds / frames, d.detailSlots,
                textured + pending > 0.0 ? 100.0 * textured / (textured + pending) : 100.0,
                ToString(d.textureFilter), d.mipmapsEnabled ? "on" : "off",
                result.samplerCreations);
        }
        PrintDistribution("wall frame interval ms", s,
            &EditorFrameSample::intervalMilliseconds);
        PrintDistribution("renderer CPU ms", s, &EditorFrameSample::rendererMilliseconds);
        PrintDistribution("GPU frame ms", s, &EditorFrameSample::gpuFrameMilliseconds, true);
        PrintDistribution("GPU shadow ms", s, &EditorFrameSample::gpuShadowMilliseconds, true);
        PrintDistribution("GPU main ms", s, &EditorFrameSample::gpuMainMilliseconds, true);
        std::printf("    CPU stage avg ms: cull %.3f batch %.3f shadow-select %.3f "
            "shadow-batch %.3f geo-upload %.3f inst-upload %.3f shadow-submit %.3f "
            "main-submit %.3f flush %.3f\n",
            AverageOf(s, &EditorFrameSample::mainCullMilliseconds),
            AverageOf(s, &EditorFrameSample::mainBatchMilliseconds),
            AverageOf(s, &EditorFrameSample::shadowSelectionMilliseconds),
            AverageOf(s, &EditorFrameSample::shadowBatchMilliseconds),
            AverageOf(s, &EditorFrameSample::geometryUploadMilliseconds),
            AverageOf(s, &EditorFrameSample::instanceUploadMilliseconds),
            AverageOf(s, &EditorFrameSample::shadowSubmissionMilliseconds),
            AverageOf(s, &EditorFrameSample::mainSubmissionMilliseconds),
            AverageOf(s, &EditorFrameSample::presentMilliseconds));
    }
    if (textured && arguments.compareLateRuns)
    {
        // Merged runs must reproduce drawing every sorted instance on its
        // own (EditorD3D11TestHooks::unmergedTransparentRuns) pixel for pixel.
        EditorD3D11RenderOptions options;
        options.shadows = true;
        options.texturedPreview = true;
        std::size_t frames = 0, differing = 0, framesDiffering = 0, mergedRuns = 0,
            separateRuns = 0, mergedDraws = 0, separateDraws = 0;
        std::vector<std::uint32_t> merged, separate;
        int width = 0, height = 0;
        for (int step = 0; step < 32; ++step)
        {
            EditorViewportState view = state;
            view.camera.yaw = state.camera.yaw + 360.0f * step / 32.0f;
            EditorD3D11TestHooks hooks;
            hooks.unmergedTransparentRuns = true;
            renderer.SetTestHooks(hooks);
            if (!renderer.Render(view, options) || !renderer.ReadPixels(separate, width, height))
            { std::cerr << "Render failed during comparison\n"; return 9; }
            separateRuns += renderer.Diagnostics().transparentRuns;
            separateDraws += renderer.Diagnostics().blendDrawCalls;
            renderer.SetTestHooks({});
            if (!renderer.Render(view, options) || !renderer.ReadPixels(merged, width, height))
            { std::cerr << "Render failed during comparison\n"; return 9; }
            mergedRuns += renderer.Diagnostics().transparentRuns;
            mergedDraws += renderer.Diagnostics().blendDrawCalls;
            std::size_t different = 0;
            for (std::size_t i = 0; i < merged.size() && i < separate.size(); ++i)
                different += merged[i] != separate[i] ? 1u : 0u;
            differing += different;
            framesDiffering += different != 0 ? 1u : 0u;
            ++frames;
        }
        std::printf("\nLate-pass runs: %zu views compared, %zu differing pixels in %zu views | "
            "runs %.1f merged vs %.1f per instance, blend draws %.1f vs %.1f per view\n",
            frames, differing, framesDiffering, static_cast<double>(mergedRuns) / frames,
            static_cast<double>(separateRuns) / frames, static_cast<double>(mergedDraws) / frames,
            static_cast<double>(separateDraws) / frames);
        if (differing != 0) { renderer.Shutdown(); return 10; }
    }
    renderer.Shutdown();
    return 0;
}
