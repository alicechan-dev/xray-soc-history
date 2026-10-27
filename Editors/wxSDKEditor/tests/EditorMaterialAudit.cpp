// Read-only audit of historical surfaces, UVs, materials and textures.
//
//   wxSDKEditorMaterialAudit --library <sdk data root | objects dir>
//       --game-data <game-data root | textures dir> [--level <file.level>]...
//
// Every static asset of the Object Library is decoded with the production
// mesh decoder; every surface is classified through shaders.xr; every
// referenced texture is resolved and decoded with the production DDS loader,
// and single-level textures get the preview's generated mip chain.  Each
// level reports the materials and textures its static instances use and the
// GPU bytes of its texture working set.  Unresolved references are
// classified (absent, naming mismatch, other extension, invalid path,
// ambiguous, unsupported DDS, textures.ltx only).  Files are only opened for
// reading; nothing is written.  Output names assets and textures by their
// library-relative IDs only.

#include "editor_assets/EditorGameDataRoot.h"
#include "editor_assets/EditorObjectLibraryLoader.h"
#include "editor_assets/EditorStaticMeshDecoder.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_scene/EditorHistoricalSceneDocument.h"
#include "editor_scene/EditorHistoricalSceneProbe.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

double Milliseconds(Clock::time_point start)
{ return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

double Megabytes(std::size_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); }

template <typename Map>
void PrintCounts(const char* title, const Map& counts)
{
    std::printf("  %s:", title);
    for (const auto& entry : counts) std::printf(" %s=%zu", entry.first.c_str(), entry.second);
    std::printf("\n");
}

std::string Lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

template <typename Set>
std::string Join(const Set& values, std::size_t limit)
{
    std::string text;
    std::size_t shown = 0;
    for (const auto& value : values)
    {
        if (shown == limit) { text += ", +" + std::to_string(values.size() - limit) + " more"; break; }
        text += (shown ? ", " : "") + value;
        ++shown;
    }
    return text.empty() ? "-" : text;
}

struct TextureAudit
{
    EditorTextureResolutionStatus resolution = EditorTextureResolutionStatus::NoCatalog;
    EditorTextureLoadStatus load = EditorTextureLoadStatus::Unavailable;
    std::string format;
    std::size_t sourceBytes = 0;     // decoded as stored in the file
    std::size_t gpuBytes = 0;        // what the preview uploads (with generated mips)
    std::uint32_t width = 0, height = 0;
    std::size_t sourceMips = 0, gpuMips = 0;
    bool generated = false;
    bool decompressed = false;
    bool detail = false;             // referenced as a BmmD detail map
    bool base = false;               // referenced as a base texture
    std::string reason;
    std::string sequence;            // "<id>.seq": the frame drawn at time 0
    double belowOpaque = -1.0;       // share of level-0 texels with alpha < 255
    std::set<std::string> shaders, assets, levels;
    std::set<std::string> alphaModes;  // of the surfaces using it as a base texture
    // "asset: surface (shader)" of surfaces that draw it without alpha test
    // or blending: transparent texels then show their color (BC1: black).
    std::set<std::string> opaqueUses;
};

struct AssetAudit
{
    bool decoded = false;
    bool hom = false;                // eoHOM: surfaces drawn with editor\wire
    std::vector<EditorHistoricalSurface> surfaces;
    std::vector<EditorHistoricalMaterial> materials;
    std::vector<bool> surfaceUsed;   // some face references the surface
    std::vector<bool> surfaceHasUv;  // some face of a UV mesh references it
};

// Read-only listing of the texture tree (names only) used to explain why a
// reference did not resolve.
struct TextureListing
{
    std::map<std::string, std::vector<std::string>> byStem;           // "wall" -> "ston\wall.tga"
    std::map<std::string, std::set<std::string>> extensionsByPath;     // "ston\wall" -> {".tga"}
    std::size_t files = 0;
    bool truncated = false;

    void Build(const std::filesystem::path& root, std::size_t limit)
    {
        std::error_code error;
        std::filesystem::recursive_directory_iterator it(root,
            std::filesystem::directory_options::skip_permission_denied, error), end;
        for (; !error && it != end; it.increment(error))
        {
            if (!it->is_regular_file(error)) continue;
            if (++files > limit) { truncated = true; break; }
            const std::filesystem::path relative = it->path().lexically_relative(root);
            std::string withoutExtension = Lower(relative.parent_path().empty() ? relative.stem().string() :
                (relative.parent_path() / relative.stem()).string());
            std::replace(withoutExtension.begin(), withoutExtension.end(), '/', '\\');
            const std::string extension = Lower(relative.extension().string());
            extensionsByPath[withoutExtension].insert(extension);
            std::string shown = relative.string();
            std::replace(shown.begin(), shown.end(), '/', '\\');
            byStem[Lower(relative.stem().string())].push_back(shown);
        }
    }
};

std::string Category(const std::filesystem::path& root, const std::string& id, const TextureAudit& texture,
    const TextureListing& listing, const EditorTextureDescriptions& ltx,
    const std::set<std::string>& ltxDetails)
{
    switch (texture.resolution)
    {
    case EditorTextureResolutionStatus::InvalidReference: return "invalid path";
    case EditorTextureResolutionStatus::Ambiguous: return "ambiguous (case-only duplicates)";
    case EditorTextureResolutionStatus::NoCatalog: return "no texture catalog";
    case EditorTextureResolutionStatus::Unsupported: return "video texture (.avi, not previewed)";
    case EditorTextureResolutionStatus::Resolved:
        return texture.load == EditorTextureLoadStatus::UnsupportedFormat ? "unsupported DDS" :
            texture.load == EditorTextureLoadStatus::Malformed ? "malformed DDS" : ToString(texture.load);
    case EditorTextureResolutionStatus::Missing: break;
    }
    const auto sameName = listing.extensionsByPath.find(id);
    if (sameName != listing.extensionsByPath.end() && sameName->second.count(".seq"))
    {
        // CTexture::Load: "<name>.seq" holds an optional "cycled", the frame
        // rate and one frame texture per line; frames animate by time.
        std::ifstream stream(root / (id + ".seq"), std::ios::binary);
        std::string line, frames, first;
        std::size_t count = 0, fps = 0;
        bool cycled = false;
        while (count < 4096 && std::getline(stream, line))
        {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
                line.pop_back();
            if (line.empty()) continue;
            if (!fps && Lower(line) == "cycled") { cycled = true; continue; }
            if (!fps) { fps = static_cast<std::size_t>(std::atoi(line.c_str())); continue; }
            if (first.empty()) first = line;
            ++count;
        }
        std::string frameId;
        const std::size_t dot = first.find_last_of('.');
        const bool present = NormalizeEditorTextureReference(
            dot == std::string::npos ? first : first.substr(0, dot), frameId) &&
            listing.extensionsByPath.count(frameId) && listing.extensionsByPath.at(frameId).count(".dds");
        return "texture sequence (.seq: " + std::string(cycled ? "cycled, " : "") +
            std::to_string(fps) + " fps, " + std::to_string(count) + " frames; first frame " + first +
            (present ? " has a .dds" : " has no .dds") + "; animated textures are not previewed)";
    }
    if (sameName != listing.extensionsByPath.end())
        return "unsupported extension (" + Join(sameName->second, 4) + ")";
    const std::size_t slash = id.find_last_of('\\');
    const auto stem = listing.byStem.find(slash == std::string::npos ? id : id.substr(slash + 1));
    if (stem != listing.byStem.end())
        return "naming mismatch (same name at " + Join(stem->second, 3) + ")";
    if (ltx.FindAssociation(id) || ltx.FindSpecification(id) || ltxDetails.count(id))
        return "metadata only (named in textures.ltx, no file)";
    return "genuinely absent";
}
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
    std::map<std::string, TextureAudit> textures;
    std::map<std::string, std::size_t> decodeStatus, uvStatus, sourceChunks, alphaModes,
        materialStatus, blenderClasses, blendOps, fidelity, unsupportedClasses;
    std::size_t surfaces = 0, twoSided = 0, uvSplitMeshes = 0, unassignedFaces = 0,
        unknownSurfaceRecords = 0, duplicateAssignments = 0, surfacesWithoutUv = 0,
        unusedSurfaces = 0, multiTcSurfaces = 0, alphaTested = 0, unlit = 0,
        detailSurfaces = 0, literalBase = 0, whiteBase = 0, meshes = 0, homSurfaces = 0;
    std::vector<std::string> homAssets;
    // Surfaces whose xrLC shader lacks flRendering, by compiler shader.
    std::map<std::string, std::size_t> gameInvisibleShaders;
    std::set<std::string> gameInvisibleAssets;
    for (const EditorRenderObjectAsset& asset : registry.Assets())
    {
        if (asset.objectKind != EditorObjectKind::Static) { ++decodeStatus["skeletal/other"]; continue; }
        EditorStaticAssetGeometry geometry;
        const auto status = decoder.Decode(library.Root(), asset, geometry, &reason);
        ++decodeStatus[ToString(status)];
        AssetAudit& audit = assets[asset.assetId];
        if (status != EditorStaticGeometryDecodeStatus::Decoded) continue;
        audit.decoded = true;
        audit.hom = (geometry.objectFlags & EditorObjectHomFlag) != 0;
        if (audit.hom) homAssets.push_back(asset.assetId);
        audit.surfaces = geometry.surfaces;
        audit.surfaceUsed.assign(geometry.surfaces.size(), false);
        audit.surfaceHasUv.assign(geometry.surfaces.size(), false);
        uvSplitMeshes += geometry.uvSplitMeshes;
        unassignedFaces += geometry.unassignedFaces;
        for (const auto& mesh : geometry.meshes)
        {
            ++meshes;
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
            // As the renderer draws it: HOM surfaces take editor\wire.
            EditorHistoricalMaterial material = gameData.ResolveMaterial(surface);
            if (audit.hom)
            {
                material = EditorHomOccluderMaterial(std::move(material));
                ++homSurfaces;
            }
            audit.materials.push_back(material);
            if (material.gameInvisible && !material.homOccluder)
            {
                ++gameInvisibleShaders[surface.compilerShader];
                gameInvisibleAssets.insert(asset.assetId);
            }
            ++surfaces;
            twoSided += surface.TwoSided() ? 1u : 0u;
            multiTcSurfaces += surface.textureCoordinateSets > 1 ? 1u : 0u;
            ++sourceChunks[surface.sourceChunk == 0x0907 ? "SURFACES3" :
                surface.sourceChunk == 0x0906 ? "SURFACES2" : "SURFACES"];
            ++alphaModes[ToString(material.alphaMode)];
            ++materialStatus[ToString(material.status)];
            ++blenderClasses[material.blenderClass.empty() ? "(none)" : material.blenderClass];
            ++blendOps[ToString(material.blendOp)];
            ++fidelity[ToString(material.fidelity)];
            if (material.alphaMode == EditorMaterialAlphaMode::Unsupported)
                ++unsupportedClasses[material.blenderClass.empty() ? "(none)" : material.blenderClass];
            alphaTested += material.alphaTest ? 1u : 0u;
            unlit += material.lit ? 0u : 1u;
            literalBase += material.textureFromBlender ? 1u : 0u;
            whiteBase += material.whiteBase && !material.homOccluder ? 1u : 0u;
            if (!audit.surfaceUsed[i]) ++unusedSurfaces;
            else if (!audit.surfaceHasUv[i]) ++surfacesWithoutUv;
            if (!material.textureId.empty() && !material.whiteBase)
            {
                TextureAudit& texture = textures[material.textureId];
                texture.base = true;
                texture.alphaModes.insert(ToString(material.alphaMode));
                if (material.alphaMode == EditorMaterialAlphaMode::Opaque)
                    texture.opaqueUses.insert(asset.assetId + ": " + surface.name + " (" +
                        surface.shader + ")");
                texture.shaders.insert(surface.shader);
                texture.assets.insert(asset.assetId);
            }
            if (!material.detailTextureId.empty())
            {
                ++detailSurfaces;
                TextureAudit& texture = textures[material.detailTextureId];
                texture.detail = true;
                texture.shaders.insert(surface.shader + " (detail)");
                texture.assets.insert(asset.assetId);
            }
        }
    }
    std::printf("\nGeometry decode (%.1f ms)\n", Milliseconds(started));
    PrintCounts("assets", decodeStatus);
    PrintCounts("meshes by UV status", uvStatus);
    std::printf("  meshes %zu | meshes with UV seams %zu | unassigned faces %zu |"
        " unknown SFACE records %zu | duplicate face assignments %zu\n", meshes, uvSplitMeshes,
        unassignedFaces, unknownSurfaceRecords, duplicateAssignments);
    std::printf("\nSurfaces (material slots): %zu (two-sided %zu, more than one texture-coordinate set %zu,"
        " unused by any face %zu, used only by meshes without UVs %zu)\n",
        surfaces, twoSided, multiTcSurfaces, unusedSurfaces, surfacesWithoutUv);
    std::printf("  alpha-tested %zu | unlit (Lighting = 0) %zu | detail stage %zu |"
        " blender's own base texture %zu | \"$null\" base %zu\n",
        alphaTested, unlit, detailSurfaces, literalBase, whiteBase);
    std::printf("  HOM occluder objects (eoHOM, drawn with editor\\wire, textures not loaded) %zu,"
        " surfaces %zu\n", homAssets.size(), homSurfaces);
    for (const std::string& id : homAssets) std::printf("    %s\n", id.c_str());
    std::size_t gameInvisibleSurfaces = 0;
    for (const auto& entry : gameInvisibleShaders) gameInvisibleSurfaces += entry.second;
    std::printf("  surfaces the game never draws (xrLC shader without Rendering; %s): %zu in %zu assets\n",
        gameData.Report().compilerShadersLoaded ? "shaders_xrlc.xr loaded" : "shaders_xrlc.xr absent",
        gameInvisibleSurfaces, gameInvisibleAssets.size());
    PrintCounts("by compiler shader", gameInvisibleShaders);
    PrintCounts("layout", sourceChunks);
    PrintCounts("material status", materialStatus);
    PrintCounts("alpha mode", alphaModes);
    PrintCounts("blend op", blendOps);
    PrintCounts("fidelity", fidelity);
    PrintCounts("blender class", blenderClasses);
    PrintCounts("unsupported blender classes", unsupportedClasses);

    // --- textures ------------------------------------------------------------
    started = Clock::now();
    std::map<std::string, std::size_t> resolution, loads, formats;
    std::size_t sourceBytes = 0, gpuBytes = 0, singleLevel = 0, generated = 0, decompressed = 0,
        keptSingle = 0, keptTransparent = 0, alphaFormats = 0, detailTextures = 0;
    for (auto& entry : textures)
    {
        TextureAudit& audit = entry.second;
        detailTextures += audit.detail ? 1u : 0u;
        const EditorTextureResolution resolved = gameData.Textures().Resolve(entry.first);
        audit.resolution = resolved.status;
        audit.reason = resolved.reason;
        audit.sequence = DescribeEditorTextureSequenceFrame(resolved.sequence);
        ++resolution[ToString(resolved.status)];
        if (resolved.status != EditorTextureResolutionStatus::Resolved) continue;
        EditorDdsTexture texture;
        audit.load = LoadEditorHistoricalTexture(gameData.Textures().Root(),
            resolved.relativePath, texture, &audit.reason);
        ++loads[ToString(audit.load)];
        if (audit.load != EditorTextureLoadStatus::Loaded) continue;
        audit.format = texture.sourceFormat;
        audit.sourceBytes = texture.MemoryBytes();
        audit.width = texture.width; audit.height = texture.height;
        audit.sourceMips = texture.mips.size();
        ++formats[texture.sourceFormat];
        alphaFormats += texture.alphaChannel ? 1u : 0u;
        audit.belowOpaque = 0.0;
        if (EditorTextureHasTransparentTexels(texture))
        {
            EditorDdsTexture top = texture;
            if (top.format == EditorTextureFormat::BGRA8 ||
                DecompressEditorBlockTexture(top, std::size_t{64} << 20))
            {
                const EditorTextureMip& level = top.mips.front();
                std::size_t below = 0;
                for (std::uint32_t y = 0; y < level.height; ++y)
                    for (std::uint32_t x = 0; x < level.width; ++x)
                        below += top.bytes[level.offset + y * level.rowPitch + x * 4 + 3] < 255 ? 1u : 0u;
                audit.belowOpaque = static_cast<double>(below) / (level.width * level.height);
            }
            else audit.belowOpaque = -1.0;  // transparent, share unknown (unaligned BC)
        }
        if (audit.sourceMips == 1)
        {
            // What the texture working set uploads (EditorTextureWorkingSet::Load).
            ++singleLevel;
            std::string why;
            if (GenerateEditorTextureMips(texture, {}, &why) && texture.generatedMips) ++generated;
            else
            {
                ++keptSingle;
                keptTransparent += EditorTextureHasTransparentTexels(texture) ? 1u : 0u;
            }
            decompressed += texture.decompressedFromBlocks ? 1u : 0u;
        }
        audit.generated = texture.generatedMips;
        audit.decompressed = texture.decompressedFromBlocks;
        audit.gpuMips = texture.mips.size();
        audit.gpuBytes = texture.MemoryBytes();
        sourceBytes += audit.sourceBytes;
        gpuBytes += audit.gpuBytes;
    }
    std::printf("\nTextures referenced by decoded surfaces: %zu (detail maps %zu; %.1f ms to resolve,"
        " decode and generate mips)\n", textures.size(), detailTextures, Milliseconds(started));
    PrintCounts("resolution", resolution);
    PrintCounts("load", loads);
    PrintCounts("source format", formats);
    std::printf("  single-level %zu: generated chains %zu (BC decoded to BGRA8 %zu), kept single %zu"
        " (transparent texels %zu) | alpha-capable formats %zu\n", singleLevel, generated,
        decompressed, keptSingle, keptTransparent, alphaFormats);
    std::printf("  bytes as stored %.1f MB | expected GPU bytes with generated mips %.1f MB\n",
        Megabytes(sourceBytes), Megabytes(gpuBytes));
    for (const auto& entry : textures)
    {
        const TextureAudit& audit = entry.second;
        if (audit.load != EditorTextureLoadStatus::Loaded || audit.sourceMips != 1) continue;
        std::string modes, shaders;
        for (const auto& mode : audit.alphaModes) modes += (modes.empty() ? "" : ",") + mode;
        for (const auto& shader : audit.shaders) shaders += (shaders.empty() ? "" : ", ") + shader;
        std::printf("    single level %s: %s %ux%u -> %zu levels | alpha < 255: %.1f%% | drawn %s |"
            " %zu asset(s) | %s\n", entry.first.c_str(), audit.format.c_str(), audit.width,
            audit.height, audit.gpuMips, audit.belowOpaque * 100.0,
            modes.empty() ? "(detail only)" : modes.c_str(), audit.assets.size(), shaders.c_str());
    }
    // Opaque surfaces show transparent texels as their stored color (BC1
    // transparent black), exactly as the build-1935 Blend_SET pass does.
    std::size_t opaqueTransparent = 0;
    for (const auto& entry : textures)
        opaqueTransparent += entry.second.belowOpaque != 0.0 && !entry.second.opaqueUses.empty() ? 1u : 0u;
    std::printf("  textures with transparent texels drawn by opaque surfaces: %zu\n", opaqueTransparent);
    for (const auto& entry : textures)
    {
        const TextureAudit& audit = entry.second;
        if (audit.belowOpaque == 0.0 || audit.opaqueUses.empty()) continue;
        std::printf("    %s: %s %ux%u, %zu level(s), alpha < 255: %.1f%%\n", entry.first.c_str(),
            audit.format.c_str(), audit.width, audit.height, audit.sourceMips, audit.belowOpaque * 100.0);
        for (const auto& use : audit.opaqueUses) std::printf("      %s\n", use.c_str());
    }
    std::size_t sequences = 0;
    for (const auto& entry : textures) sequences += entry.second.sequence.empty() ? 0u : 1u;
    if (sequences)
    {
        // CTexture::Load reads "<id>.seq" before "<id>.dds"; the preview
        // draws the frame of time 0.
        std::printf("  texture sequences drawn at their frame of time 0: %zu\n", sequences);
        for (const auto& entry : textures)
        {
            if (entry.second.sequence.empty()) continue;
            std::error_code error;
            const bool shadowed = std::filesystem::exists(
                gameData.Textures().Root() / (entry.first + ".dds"), error);
            std::printf("    %s: %s | frame %s | %zu asset(s)%s\n", entry.first.c_str(),
                entry.second.sequence.c_str(), ToString(entry.second.load),
                entry.second.assets.size(),
                shadowed ? " | the same-named .dds is not used" : "");
        }
    }

    // --- levels ---------------------------------------------------------------
    std::size_t levelFailures = 0;
    for (const auto& levelPath : levels)
    {
        started = Clock::now();
        const std::string levelName = levelPath.filename().string();
        EditorSceneManifest manifest;
        EditorHistoricalSceneDocument document;
        if (!EditorHistoricalSceneProbe().ProbeSceneFile(levelPath, manifest, &reason) ||
            !document.BuildFromManifest(std::move(manifest), &reason))
        {
            std::printf("\nLevel %s: open failed (%s)\n", levelName.c_str(), reason.c_str());
            ++levelFailures;
            continue;
        }
        const EditorRenderScene scene = BuildHistoricalRenderScene(document, registry);
        std::map<std::string, std::size_t> instancesPerAsset;
        for (const auto& instance : scene.Instances())
            if (!instance.assetId.empty() && instance.visible) ++instancesPerAsset[instance.assetId];
        std::set<std::string> levelTextures, missing, unsupported;
        std::map<std::string, std::size_t> slotModes;
        std::size_t staticAssets = 0, staticInstances = 0, usedSurfaces = 0, noUvSurfaces = 0,
            unsupportedSlots = 0, blendedSlots = 0, twoSidedSlots = 0, homInstances = 0;
        for (const auto& pair : instancesPerAsset)
        {
            const auto found = assets.find(pair.first);
            if (found == assets.end() || !found->second.decoded) continue;
            ++staticAssets;
            staticInstances += pair.second;
            const AssetAudit& audit = found->second;
            if (audit.hom) homInstances += pair.second;
            for (std::size_t i = 0; i < audit.surfaces.size(); ++i)
            {
                if (!audit.surfaceUsed[i]) continue;
                ++usedSurfaces;
                if (!audit.surfaceHasUv[i]) ++noUvSurfaces;
                const EditorHistoricalMaterial& material = audit.materials[i];
                ++slotModes[ToString(material.alphaMode)];
                unsupportedSlots += material.alphaMode == EditorMaterialAlphaMode::Unsupported ? 1u : 0u;
                blendedSlots += material.alphaMode == EditorMaterialAlphaMode::Blend ? 1u : 0u;
                twoSidedSlots += material.twoSided ? 1u : 0u;
                for (const std::string* id : {&material.textureId, &material.detailTextureId})
                {
                    if (id->empty() || (id == &material.textureId && material.whiteBase)) continue;
                    levelTextures.insert(*id);
                    TextureAudit& texture = textures.at(*id);
                    texture.levels.insert(levelName);
                    if (texture.resolution != EditorTextureResolutionStatus::Resolved) missing.insert(*id);
                    else if (texture.load != EditorTextureLoadStatus::Loaded) unsupported.insert(*id);
                }
                if (material.textureId.empty() && !material.whiteBase)
                    missing.insert("(no reference) " + audit.surfaces[i].name);
            }
        }
        std::size_t levelSourceBytes = 0, levelGpuBytes = 0, levelGenerated = 0;
        for (const auto& id : levelTextures)
        {
            const TextureAudit& texture = textures.at(id);
            levelSourceBytes += texture.sourceBytes;
            levelGpuBytes += texture.gpuBytes;
            levelGenerated += texture.generated ? 1u : 0u;
        }
        std::printf("\nLevel %s (%.1f ms): %zu static instances of %zu decoded assets |"
            " %zu used surfaces (%zu without UVs, %zu blended, %zu two-sided, %zu unsupported) |"
            " %zu textures (%zu with generated mips), %.1f MB as stored, %.1f MB GPU working set |"
            " missing %zu | unsupported %zu\n",
            levelName.c_str(), Milliseconds(started), staticInstances, staticAssets, usedSurfaces,
            noUvSurfaces, blendedSlots, twoSidedSlots, unsupportedSlots, levelTextures.size(),
            levelGenerated, Megabytes(levelSourceBytes), Megabytes(levelGpuBytes), missing.size(),
            unsupported.size());
        PrintCounts("surface alpha modes", slotModes);
        if (homInstances) std::printf("  HOM occluder instances (editor\\wire): %zu\n", homInstances);
        for (const auto& id : missing) std::printf("  missing: %s\n", id.c_str());
        for (const auto& id : unsupported) std::printf("  unsupported: %s\n", id.c_str());
    }

    // --- unresolved texture diagnostics ----------------------------------------
    started = Clock::now();
    TextureListing listing;
    listing.Build(gameData.Textures().Root(), 400000);
    std::set<std::string> ltxDetails;  // detail textures named by [association] values
    const EditorTextureDescriptions& ltx = gameData.Descriptions();
    std::size_t unresolved = 0;
    std::map<std::string, std::size_t> categories;
    for (const auto& entry : textures)
    {
        const TextureAudit& texture = entry.second;
        if (texture.resolution == EditorTextureResolutionStatus::Resolved &&
            texture.load == EditorTextureLoadStatus::Loaded) continue;
        if (!unresolved++)
        {
            for (const auto& other : textures)
                if (const auto* association = ltx.FindAssociation(other.first))
                {
                    std::string id;
                    if (NormalizeEditorTextureReference(association->detail, id)) ltxDetails.insert(id);
                }
            std::printf("\nUnresolved textures (listing %zu files%s, %.1f ms):\n", listing.files,
                listing.truncated ? ", truncated" : "", Milliseconds(started));
        }
        const std::string category = Category(gameData.Textures().Root(), entry.first, texture, listing, ltx,
            ltxDetails);
        ++categories[category.substr(0, category.find(" ("))];
        std::printf("  %s\n    expected: textures\\%s.dds | role: %s\n    reason: %s%s%s\n"
            "    materials: %s\n    assets (%zu): %s\n    levels (%zu): %s\n",
            entry.first.c_str(), entry.first.c_str(),
            texture.base && texture.detail ? "base and detail" : texture.detail ? "detail" : "base",
            category.c_str(), texture.reason.empty() ? "" : " - ", texture.reason.c_str(),
            Join(texture.shaders, 6).c_str(), texture.assets.size(), Join(texture.assets, 5).c_str(),
            texture.levels.size(), Join(texture.levels, 17).c_str());
    }
    if (unresolved) PrintCounts("unresolved by category", categories);
    else std::printf("\nUnresolved textures: none\n");
    return levelFailures == 0 ? 0 : 5;
}
