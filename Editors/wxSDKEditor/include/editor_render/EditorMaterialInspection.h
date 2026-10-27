#ifndef XR_WX_SDK_EDITOR_EDITOR_MATERIAL_INSPECTION_H
#define XR_WX_SDK_EDITOR_EDITOR_MATERIAL_INSPECTION_H

#include "editor_assets/EditorHistoricalMaterial.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class EditorGameDataRoot;
class EditorTextureWorkingSet;
struct EditorObjectLibraryEntry;
struct EditorStaticAssetGeometry;

// Read-only description of one material slot (object surface) for the
// Material Inspector.  Built only from what the editor already holds: the
// Object Library entry, decoded geometry when the asset is in the scene, the
// shaders.xr resolution and the texture working set.  Nothing is loaded,
// requested or written.
struct EditorMaterialSlotInspection
{
    std::size_t index = 0;
    EditorHistoricalSurface surface;
    EditorHistoricalMaterial material;
    bool facesKnown = false;      // geometry decoded
    std::size_t faces = 0;        // triangles assigned to the slot
    std::size_t meshes = 0;       // meshes with at least one such triangle
    std::size_t meshesWithoutUv = 0;
    std::string textureStatus;    // working-set state or catalog resolution
    std::string texturePath;      // file inside the texture root, when known
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::size_t mipLevels = 0;
    std::uint32_t sourceMipLevels = 0;
    bool generatedMips = false;
    bool decompressedFromBlocks = false;
    std::string textureFormat;
    std::string mipNote;
    std::string textureSequence;  // "<id>.seq": the frame shown at time 0
    std::string detailStatus;
    // textures.ltx metadata of the base texture; not used by the preview.
    std::string ltxAssociation;
    std::string ltxSpecification;
    std::vector<std::string> warnings;
};

struct EditorMaterialInspection
{
    std::string assetId;
    std::string sourceFile;
    bool libraryEntry = false;
    // Where an asset without a library entry comes from ("compiled game
    // level", "game model"); empty for Object Library assets.
    std::string sourceNote;
    std::string geometryStatus;
    std::size_t meshes = 0;
    std::size_t triangles = 0;
    std::size_t unassignedFaces = 0;
    std::string uvStatus;
    std::string gameData;
    // eoHOM object: every slot is the editor\wire material.
    bool homOccluder = false;
    std::vector<EditorMaterialSlotInspection> slots;
    std::vector<std::string> warnings;
};

// `entry`, `geometry`, `gameData` and `textures` may each be null; the
// result says what could not be determined.  Decoded geometry, when present,
// supplies the surfaces; otherwise the Object Library entry does.
EditorMaterialInspection InspectEditorMaterials(const std::string& assetId,
    const EditorObjectLibraryEntry* entry, const EditorStaticAssetGeometry* geometry,
    const EditorGameDataRoot* gameData, const EditorTextureWorkingSet* textures);

// Property / value rows for one slot, in display order.
std::vector<std::pair<std::string, std::string>> DescribeEditorMaterialSlot(
    const EditorMaterialSlotInspection& slot);

// Short policy text, e.g. "alpha test (alpha > 32/255)".
std::string DescribeEditorMaterialAlphaPolicy(const EditorHistoricalMaterial& material);

#endif
