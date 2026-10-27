#ifndef XR_WX_SDK_EDITOR_EDITOR_RENDER_ASSET_H
#define XR_WX_SDK_EDITOR_EDITOR_RENDER_ASSET_H

#include "editor_assets/EditorObjectLibrary.h"
#include "editor_render/EditorRenderMeshMetadata.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

enum class EditorRenderAssetReadiness
{
    BoundsOnly,
    StaticGeometryMetadataReady,
    StaticGeometryDecodeCandidate,
    StaticGeometryDecoded,
    SkeletalDeferred,
    Unsupported,
    Malformed
};

// Where an asset's geometry comes from: an Object Library .object, a game
// model (gamedata\meshes\<name>.ogf) drawn for a spawn point, or the part of
// the compiled game level (gamedata\levels\<name>\level) that no source
// object covers: one read-only part, built once and kept in compiledPart.
enum class EditorRenderAssetSource : std::uint8_t { ObjectLibrary, GameModel, CompiledLevel };

struct EditorCompiledLevelPart;

// Asset ID of a spawn point's game model: "ogf:" plus the lower-case visual
// name with backslashes, so it never collides with an Object Library ID.
std::string EditorGameModelAssetId(std::string_view visualName);

// Asset ID of a compiled-level part: "compiled:" plus the lower-case scene
// name, "/" and the part label ("compiled:l01_escape/compiled_000").
std::string EditorCompiledLevelAssetId(std::string_view sceneName, std::string_view partLabel);

struct EditorRenderObjectAsset
{
    std::string assetId;
    EditorObjectKind objectKind = EditorObjectKind::Unknown;
    std::uint32_t objectFlags = 0;  // EOBJ_CHUNK_FLAGS of the library entry
    EditorRenderAssetSource source = EditorRenderAssetSource::ObjectLibrary;
    std::filesystem::path sourceRoot;  // GameModel: the game-data meshes folder
    std::shared_ptr<const EditorCompiledLevelPart> compiledPart;  // CompiledLevel
    EditorRenderAssetReadiness readiness = EditorRenderAssetReadiness::Unsupported;
    EditorRenderBounds bounds;
    std::size_t meshCount = 0;
    std::size_t surfaceCount = 0;
    std::size_t totalVertices = 0;
    std::size_t totalTriangles = 0;
    std::string sourceRelativeFile;
    std::vector<EditorRenderMeshMetadata> meshes;
    std::vector<std::string> diagnostics;
};

const char* ToString(EditorRenderAssetReadiness value);

#endif
