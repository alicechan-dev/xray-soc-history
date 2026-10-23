// Read-only audit of historical surfaces, UVs, materials and textures.
//
//   wxSDKEditorMaterialAudit --library <sdk data root | objects dir>
//       --game-data <game-data root | textures dir> [--level <file.level>]...
//
// Every static asset of the Object Library is decoded with the production
// mesh decoder; every surface is classified through shaders.xr; every
// referenced texture is resolved and decoded with the production DDS loader.
// Each level reports the materials and textures its static instances use.
// Files are only opened for reading; nothing is written.  Output names
// assets and textures by their library-relative IDs only.

#include "editor_assets/EditorGameDataRoot.h"
#include "editor_assets/EditorObjectLibraryLoader.h"
#include "editor_assets/EditorStaticMeshDecoder.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_scene/EditorHistoricalSceneDocument.h"
#include "editor_scene/EditorHistoricalSceneProbe.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

double Milliseconds(Clock::time_point start)
{ return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

template <typename Map>
void PrintCounts(const char* title, const Map& counts)
{
    std::printf("  %s:", title);
    for (const auto& entry : counts) std::printf(" %s=%zu", entry.first.c_str(), entry.second);
    std::printf("\n");
}

struct TextureAudit
{
    EditorTextureResolutionStatus resolution = EditorTextureResolutionStatus::NoCatalog;
    EditorTextureLoadStatus load = EditorTextureLoadStatus::Unavailable;
    std::string format;
    std::size_t bytes = 0;
    std::uint32_t width = 0, height = 0;
    std::size_t mips = 0;
    std::string reason;
};

struct AssetAudit
{
    bool decoded = false;
    std::vector<EditorHistoricalSurface> surfaces;
    std::vector<EditorHistoricalMaterial> materials;
    std::vector<bool> surfaceUsed;   // some face references the surface
    std::vector<bool> surfaceHasUv;  // some face of a UV mesh references it
};
}

int main(int argc, char** argv)
{
    std::filesystem::path libraryArgument, gameDataArgument;
    std::vector<std::filesystem::path> levels;
    for (int i = 1; i < argc; ++i)
    {
        const std::string option = argv[i];
        if (option == "--library" && i + 1 < argc) libraryArgument = argv[++i];
        else if (option == "--game-data" && i + 1 < argc) gameDataArgument = argv[++i];
        else if (option == "--level" && i + 1 < argc) levels.emplace_back(argv[++i]);
        else
        {
            std::cerr << "usage: wxSDKEditorMaterialAudit --library <root> --game-data <root> "
                "[--level <file.level>]...\n";
            return 2;
        }
    }
    if (libraryArgument.empty() || gameDataArgument.empty())
    {
        std::cerr << "--library and --game-data are required\n";
        return 2;
    }

    std::string reason;
    auto started = Clock::now();
    EditorGameDataRoot gameData;
    const auto& report = gameData.Configure(gameDataArgument);
    std::printf("Game-data root: %s (%.1f ms)\n", report.Summary().c_str(), Milliseconds(started));
    if (!report.Usable()) return 3;

    started = Clock::now();
    EditorObjectLibrary library;
    EditorObjectLibraryLoadStatistics libraryStatistics;
    EditorRenderAssetRegistry registry;
    if (!EditorObjectLibraryLoader().Load(libraryArgument, library, libraryStatistics, &reason) ||
        !registry.Build(library, &reason))
    { std::cerr << "Object Library load failed: " << reason << '\n'; return 4; }
    std::printf("Object Library: %zu entries (%.1f ms)\n", library.Entries().size(),
        Milliseconds(started));

    // --- geometry, surfaces, UVs -------------------------------------------
    started = Clock::now();
    const EditorStaticMeshDecoder decoder;
    std::map<std::string, AssetAudit> assets;
    std::map<std::string, std::size_t> decodeStatus, uvStatus, sourceChunks, alphaModes,
        materialStatus, blenderClasses;
    std::size_t surfaces = 0, twoSided = 0, uvSplitMeshes = 0, unassignedFaces = 0,
        unknownSurfaceRecords = 0, duplicateAssignments = 0, surfacesWithoutUv = 0,
        unusedSurfaces = 0, multiTcSurfaces = 0;
    for (const EditorRenderObjectAsset& asset : registry.Assets())
    {
        if (asset.objectKind != EditorObjectKind::Static) { ++decodeStatus["skeletal/other"]; continue; }
        EditorStaticAssetGeometry geometry;
        const auto status = decoder.Decode(library.Root(), asset, geometry, &reason);
        ++decodeStatus[ToString(status)];
        AssetAudit& audit = assets[asset.assetId];
        if (status != EditorStaticGeometryDecodeStatus::Decoded) continue;
        audit.decoded = true;
        audit.surfaces = geometry.surfaces;
        audit.surfaceUsed.assign(geometry.surfaces.size(), false);
        audit.surfaceHasUv.assign(geometry.surfaces.size(), false);
        uvSplitMeshes += geometry.uvSplitMeshes;
        unassignedFaces += geometry.unassignedFaces;
        for (const auto& mesh : geometry.meshes)
        {
            ++uvStatus[ToString(mesh.uvStatus)];
            unknownSurfaceRecords += mesh.unknownSurfaceRecords;
            duplicateAssignments += mesh.duplicateFaceAssignments;
            for (std::uint32_t surface : mesh.faceSurfaces)
                if (surface < audit.surfaceUsed.size())
                {
                    audit.surfaceUsed[surface] = true;
                    if (mesh.uvStatus == EditorMeshUvStatus::Available)
                        audit.surfaceHasUv[surface] = true;
                }
        }
        for (std::size_t i = 0; i < geometry.surfaces.size(); ++i)
        {
            const EditorHistoricalSurface& surface = geometry.surfaces[i];
            const EditorHistoricalMaterial material = gameData.ResolveMaterial(surface);
            audit.materials.push_back(material);
            ++surfaces;
            twoSided += surface.TwoSided() ? 1u : 0u;
            multiTcSurfaces += surface.textureCoordinateSets > 1 ? 1u : 0u;
            ++sourceChunks[surface.sourceChunk == 0x0907 ? "SURFACES3" :
                surface.sourceChunk == 0x0906 ? "SURFACES2" : "SURFACES"];
            ++alphaModes[ToString(material.alphaMode)];
            ++materialStatus[ToString(material.status)];
            ++blenderClasses[material.blenderClass.empty() ? "(none)" : material.blenderClass];
            if (!audit.surfaceUsed[i]) ++unusedSurfaces;
            else if (!audit.surfaceHasUv[i]) ++surfacesWithoutUv;
        }
    }
    std::printf("\nGeometry decode (%.1f ms)\n", Milliseconds(started));
    PrintCounts("assets", decodeStatus);
    PrintCounts("meshes by UV status", uvStatus);
    std::printf("  meshes with UV seams %zu | unassigned faces %zu | unknown SFACE records %zu |"
        " duplicate face assignments %zu\n", uvSplitMeshes, unassignedFaces,
        unknownSurfaceRecords, duplicateAssignments);
    std::printf("\nSurfaces: %zu (two-sided %zu, more than one texture-coordinate set %zu,"
        " unused by any face %zu, used only by meshes without UVs %zu)\n",
        surfaces, twoSided, multiTcSurfaces, unusedSurfaces, surfacesWithoutUv);
    PrintCounts("layout", sourceChunks);
    PrintCounts("material status", materialStatus);
    PrintCounts("alpha mode", alphaModes);
    PrintCounts("blender class", blenderClasses);

    // --- textures ------------------------------------------------------------
    started = Clock::now();
    std::map<std::string, TextureAudit> textures;
    for (const auto& entry : assets)
        for (const auto& material : entry.second.materials)
            if (!material.textureId.empty()) textures[material.textureId];
    std::map<std::string, std::size_t> resolution, loads, formats;
    std::size_t decodedBytes = 0, singleMip = 0, alphaFormats = 0;
    for (auto& entry : textures)
    {
        TextureAudit& audit = entry.second;
        const EditorTextureResolution resolved = gameData.Textures().Resolve(entry.first);
        audit.resolution = resolved.status;
        audit.reason = resolved.reason;
        ++resolution[ToString(resolved.status)];
        if (resolved.status != EditorTextureResolutionStatus::Resolved) continue;
        EditorDdsTexture texture;
        audit.load = LoadEditorHistoricalTexture(gameData.Textures().Root(),
            resolved.relativePath, texture, &audit.reason);
        ++loads[ToString(audit.load)];
        if (audit.load != EditorTextureLoadStatus::Loaded) continue;
        audit.format = texture.sourceFormat;
        audit.bytes = texture.MemoryBytes();
        audit.width = texture.width; audit.height = texture.height;
        audit.mips = texture.mips.size();
        ++formats[texture.sourceFormat];
        decodedBytes += audit.bytes;
        singleMip += audit.mips == 1 ? 1u : 0u;
        alphaFormats += texture.alphaChannel ? 1u : 0u;
    }
    std::printf("\nTextures referenced by decoded surfaces: %zu (%.1f ms to resolve and decode)\n",
        textures.size(), Milliseconds(started));
    PrintCounts("resolution", resolution);
    PrintCounts("load", loads);
    PrintCounts("source format", formats);
    std::printf("  decoded GPU-ready bytes %.1f MB | single-mip %zu | alpha-capable formats %zu\n",
        static_cast<double>(decodedBytes) / (1024.0 * 1024.0), singleMip, alphaFormats);
    for (const auto& entry : textures)
        if (entry.second.resolution != EditorTextureResolutionStatus::Resolved ||
            entry.second.load != EditorTextureLoadStatus::Loaded)
            std::printf("  %s: %s %s (%s)\n", entry.first.c_str(),
                ToString(entry.second.resolution),
                entry.second.resolution == EditorTextureResolutionStatus::Resolved ?
                    ToString(entry.second.load) : "", entry.second.reason.c_str());

    // --- levels ---------------------------------------------------------------
    std::size_t levelFailures = 0;
    for (const auto& levelPath : levels)
    {
        started = Clock::now();
        EditorSceneManifest manifest;
        EditorHistoricalSceneDocument document;
        if (!EditorHistoricalSceneProbe().ProbeSceneFile(levelPath, manifest, &reason) ||
            !document.BuildFromManifest(std::move(manifest), &reason))
        {
            std::printf("\nLevel %s: open failed (%s)\n", levelPath.filename().string().c_str(),
                reason.c_str());
            ++levelFailures;
            continue;
        }
        const EditorRenderScene scene = BuildHistoricalRenderScene(document, registry);
        std::map<std::string, std::size_t> instancesPerAsset;
        for (const auto& instance : scene.Instances())
            if (!instance.assetId.empty() && instance.visible) ++instancesPerAsset[instance.assetId];
        std::set<std::string> levelTextures, missing, unsupported;
        std::map<std::string, std::size_t> slotModes;
        std::size_t staticAssets = 0, staticInstances = 0, usedSurfaces = 0, noUvSurfaces = 0;
        for (const auto& pair : instancesPerAsset)
        {
            const auto found = assets.find(pair.first);
            if (found == assets.end() || !found->second.decoded) continue;
            ++staticAssets;
            staticInstances += pair.second;
            const AssetAudit& audit = found->second;
            for (std::size_t i = 0; i < audit.surfaces.size(); ++i)
            {
                if (!audit.surfaceUsed[i]) continue;
                ++usedSurfaces;
                if (!audit.surfaceHasUv[i]) ++noUvSurfaces;
                const EditorHistoricalMaterial& material = audit.materials[i];
                ++slotModes[ToString(material.alphaMode)];
                if (material.textureId.empty()) { missing.insert("(no reference) " + audit.surfaces[i].name); continue; }
                levelTextures.insert(material.textureId);
                const TextureAudit& texture = textures.at(material.textureId);
                if (texture.resolution != EditorTextureResolutionStatus::Resolved)
                    missing.insert(material.textureId);
                else if (texture.load != EditorTextureLoadStatus::Loaded)
                    unsupported.insert(material.textureId);
            }
        }
        std::size_t levelBytes = 0;
        for (const auto& id : levelTextures) levelBytes += textures.at(id).bytes;
        std::printf("\nLevel %s (%.1f ms): %zu static instances of %zu decoded assets |"
            " %zu used surfaces (%zu without UVs) | %zu textures, %.1f MB decoded |"
            " missing %zu | unsupported %zu\n",
            levelPath.filename().string().c_str(), Milliseconds(started), staticInstances,
            staticAssets, usedSurfaces, noUvSurfaces, levelTextures.size(),
            static_cast<double>(levelBytes) / (1024.0 * 1024.0), missing.size(),
            unsupported.size());
        PrintCounts("surface alpha modes", slotModes);
        for (const auto& id : missing) std::printf("  missing: %s\n", id.c_str());
        for (const auto& id : unsupported) std::printf("  unsupported: %s\n", id.c_str());
    }
    return levelFailures == 0 ? 0 : 5;
}
