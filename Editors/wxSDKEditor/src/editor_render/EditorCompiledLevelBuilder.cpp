#include "editor_render/EditorCompiledLevelBuilder.h"

#include "editor_render/EditorRenderBatch.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <new>

EditorCompiledLevelBuilder::~EditorCompiledLevelBuilder()
{
    Cancel();
}

void EditorCompiledLevelBuilder::JoinWorker()
{
    if (worker_.joinable()) worker_.join();
}

std::size_t EditorCompiledLevelBuilder::Request(EditorCompiledLevelJob job)
{
    Cancel();
    std::size_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        generation = ++generation_;
        completionPending_ = false;
    }
    cancelRequested_ = false;
    busy_ = true;
    worker_ = std::thread([this, generation, job = std::move(job)]()
    {
        // An exception must not leave the thread: it would end the editor.
        EditorCompiledLevelResult result;
        try
        {
            result = Build(job, [this]() { return cancelRequested_.load(); });
        }
        catch (const std::bad_alloc&)
        {
            result = {};
            result.reason = "Not enough memory to build the compiled-level geometry.";
        }
        catch (const std::exception& error)
        {
            result = {};
            result.reason = error.what();
        }
        result.generation = generation;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!cancelRequested_ && generation == generation_)
        {
            completed_ = std::move(result);
            completionPending_ = true;
        }
        busy_ = false;
    });
    return generation;
}

void EditorCompiledLevelBuilder::Cancel()
{
    cancelRequested_ = true;
    JoinWorker();
    std::lock_guard<std::mutex> lock(mutex_);
    completionPending_ = false;
    busy_ = false;
}

bool EditorCompiledLevelBuilder::Busy() const
{
    return busy_;
}

std::size_t EditorCompiledLevelBuilder::Generation() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return generation_;
}

bool EditorCompiledLevelBuilder::TakeCompleted(EditorCompiledLevelResult& result)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!completionPending_) return false;
    result = std::move(completed_);
    completed_ = {};
    completionPending_ = false;
    return true;
}

EditorCompiledLevelResult EditorCompiledLevelBuilder::Build(const EditorCompiledLevelJob& job,
    const std::function<bool()>& cancelled)
{
    const auto started = std::chrono::steady_clock::now();
    EditorCompiledLevelResult result;
    result.sceneName = job.sceneName;
    const auto stop = [&]() { return cancelled && cancelled(); };

    EditorCompiledLevel level;
    if (!ReadEditorCompiledLevel(job.levelFile, level, &result.reason)) return result;
    result.shaders = level.shaders.size();
    result.leafVisuals = level.visuals.size();
    if (stop()) return result;

    // The scene's own geometry, decoded here so the editor's cache and
    // decode queue are not touched from this thread.
    const EditorStaticMeshDecoder decoder(job.decoderLimits);
    std::vector<EditorStaticAssetGeometry> geometries(job.assets.size());
    std::vector<bool> decoded(job.assets.size(), false);
    for (std::size_t i = 0; i < job.assets.size(); ++i)
    {
        if (stop()) return result;
        std::string reason;
        decoded[i] = decoder.Decode(job.libraryRoot, job.assets[i], geometries[i], &reason) ==
            EditorStaticGeometryDecodeStatus::Decoded;
        if (decoded[i]) ++result.coverAssets;
        else if (++result.coverFailures == 1)
            result.firstCoverFailure = job.assets[i].assetId + ": " + reason;
        // Only positions, triangles and their surfaces are compared.
        for (EditorStaticMeshGeometry& mesh : geometries[i].meshes)
        {
            mesh.buffer.normals = {};
            mesh.buffer.cornerUvs = {};
            mesh.buffer.renderVertices = {};
            mesh.buffer.renderTriangles = {};
        }
    }
    // What the game never draws cannot stand in for compiled geometry: eoHOM
    // occluders and surfaces whose xrLC shader has no Rendering flag.
    EditorHistoricalCompilerShaderLibrary compilerShaders;
    if (!job.compilerShaders.empty()) compilerShaders.Load(job.compilerShaders);
    std::vector<std::vector<std::uint8_t>> invisible(job.assets.size());
    for (std::size_t i = 0; i < job.assets.size(); ++i)
        for (const EditorHistoricalSurface& surface : geometries[i].surfaces)
        {
            const EditorCompilerShader* shader = compilerShaders.Find(surface.compilerShader);
            invisible[i].push_back(shader && !(shader->flags & EditorCompilerShaderRendering) ? 1 : 0);
        }
    std::vector<EditorCompiledLevelCover> cover;
    cover.reserve(job.placements.size());
    for (const auto& placement : job.placements)
        if (placement.asset < geometries.size() && decoded[placement.asset])
            cover.push_back({&geometries[placement.asset], ComputeEditorWorldMatrix(placement.transform),
                (job.assets[placement.asset].objectFlags & EditorObjectHomFlag) != 0, &invisible[placement.asset]});
    result.placements = cover.size();

    EditorCompiledLevelRemainder remainder = BuildEditorCompiledLevelRemainder(level, cover, {}, cancelled);
    result.statistics = remainder.statistics;
    if (result.statistics.cancelled || stop()) return result;
    for (EditorCompiledLevelPart& part : remainder.parts)
    {
        part.geometry.assetId = EditorCompiledLevelAssetId(job.sceneName, part.label);
        part.geometry.sourceRelativeFile = job.levelFile.string();
        result.parts.push_back(std::make_shared<const EditorCompiledLevelPart>(std::move(part)));
    }
    result.succeeded = true;
    result.milliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    return result;
}

std::string FormatEditorCompiledLevelChunks(const std::vector<std::uint32_t>& numbers, std::size_t limit)
{
    std::string text;
    std::size_t entries = 0;
    for (std::size_t i = 0; i < numbers.size();)
    {
        std::size_t end = i + 1;
        while (end < numbers.size() && numbers[end] == numbers[end - 1] + 1) ++end;
        if (entries == limit)
        {
            text += ", ... (" + std::to_string(numbers.size()) + " in all)";
            break;
        }
        if (!text.empty()) text += ", ";
        text += std::to_string(numbers[i]);
        if (end - i > 1) text += "-" + std::to_string(numbers[end - 1]);
        ++entries;
        i = end;
    }
    return text.empty() ? std::string("none") : text;
}

EditorPropertySet BuildEditorCompiledLevelPartProperties(const EditorCompiledLevelPart& part,
    const std::string& assetId, const std::filesystem::path& levelFile, std::size_t meshIndex)
{
    const auto property = [](const char* key, const char* label, std::string value)
    {
        EditorProperty item;
        item.section = "Compiled Game Level";
        item.key = key;
        item.label = label;
        item.type = EditorPropertyType::ReadOnlyText;
        item.value = std::move(value);
        item.readOnly = true;
        item.description = "Read-only geometry from the compiled game level.";
        return item;
    };
    const auto number = [](float value)
    {
        char text[32];
        std::snprintf(text, sizeof(text), "%.2f", value);
        return std::string(text);
    };
    EditorPropertySet properties;
    properties.Add(property("compiled.what", "What",
        "Part of the compiled game level that no source object of this scene describes"));
    properties.Add(property("compiled.part", "Part", part.label));
    properties.Add(property("compiled.asset", "Asset ID", assetId));
    properties.Add(property("compiled.file", "Compiled Level", levelFile.string()));
    properties.Add(property("compiled.visuals", "Visuals (fsL_VISUALS)", FormatEditorCompiledLevelChunks(part.visuals)));
    properties.Add(property("compiled.sectors", "Sectors (fsL_SECTORS)", FormatEditorCompiledLevelChunks(part.sectors)));
    properties.Add(property("compiled.triangles", "Triangles", std::to_string(part.triangles)));
    properties.Add(property("compiled.partial", "Partly Covered Triangles", std::to_string(part.partialTriangles) +
        " (partly on scene geometry, kept where it is not)"));
    properties.Add(property("compiled.moved", "Moved-Copy Triangles", std::to_string(part.keptMovedTriangles) +
        " (a moved copy of a scene surface, kept where it joins this part)"));
    properties.Add(property("compiled.surfaces", "Surfaces", std::to_string(part.geometry.surfaces.size())));
    if (part.bounds.valid)
    {
        properties.Add(property("compiled.center", "Center",
            number(0.5f * (part.bounds.minX + part.bounds.maxX)) + ", " +
            number(0.5f * (part.bounds.minY + part.bounds.maxY)) + ", " +
            number(0.5f * (part.bounds.minZ + part.bounds.maxZ))));
        properties.Add(property("compiled.size", "Size",
            number(part.bounds.maxX - part.bounds.minX) + " x " + number(part.bounds.maxY - part.bounds.minY) +
            " x " + number(part.bounds.maxZ - part.bounds.minZ)));
    }
    if (meshIndex < part.geometry.meshes.size())
    {
        const EditorStaticMeshGeometry& mesh = part.geometry.meshes[meshIndex];
        const std::uint32_t surface = mesh.faceSurfaces.empty() ? 0u : mesh.faceSurfaces.front();
        properties.Add(property("compiled.surface", "Clicked Surface", mesh.name));
        if (surface < part.geometry.surfaces.size())
        {
            properties.Add(property("compiled.shader", "Engine Shader", part.geometry.surfaces[surface].shader));
            properties.Add(property("compiled.texture", "Texture", part.geometry.surfaces[surface].texture));
        }
    }
    properties.Add(property("compiled.view", "Shown By", "View > Show Compiled Game Level"));
    return properties;
}
