#ifndef XR_WX_SDK_EDITOR_EDITOR_HISTORICAL_TEXTURE_H
#define XR_WX_SDK_EDITOR_EDITOR_HISTORICAL_TEXTURE_H

#include "editor_assets/EditorDdsTexture.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Normalizes a surface texture reference to a catalog ID: '/' becomes '\',
// ASCII letters are lower-cased (Windows FS semantics, as the build-1935
// engine resolved "$game_textures$\<name>.dds").  Rejects empty, absolute,
// drive, UNC, stream, traversal, empty-component and control-character
// references.  The original spelling is never altered in the source data.
bool NormalizeEditorTextureReference(std::string_view reference,
    std::string& id, std::string* reason = nullptr);

enum class EditorTextureResolutionStatus : std::uint8_t
{
    Resolved,
    Missing,
    Ambiguous,
    InvalidReference,
    NoCatalog
};

struct EditorTextureResolution
{
    EditorTextureResolutionStatus status = EditorTextureResolutionStatus::NoCatalog;
    std::string id;
    std::filesystem::path relativePath;  // inside the catalog root
    std::string reason;
};

struct EditorTextureCatalogLimits
{
    std::size_t maximumFiles = 200000;
    int maximumDepth = 32;
};

struct EditorTextureCatalogStatistics
{
    std::size_t textures = 0;
    std::size_t collisions = 0;
    std::size_t skippedLinks = 0;
    std::size_t skippedOther = 0;
};

// Read-only, metadata-only index of "<root>\**\*.dds".  Building it lists
// directories; no texture is opened.  Links and junctions are skipped.
class EditorHistoricalTextureCatalog
{
public:
    bool Build(const std::filesystem::path& root, std::string* reason = nullptr,
        const EditorTextureCatalogLimits& limits = {});
    // Indexes an already listed set of root-relative .dds paths without
    // touching the file system.  Build uses it; it is public so collision
    // handling can be tested on case-insensitive volumes.
    void BuildFromListing(const std::filesystem::path& root,
        const std::vector<std::filesystem::path>& relativeDdsPaths);
    void Clear();

    bool IsBuilt() const { return built_; }
    const std::filesystem::path& Root() const { return root_; }
    const EditorTextureCatalogStatistics& Statistics() const { return statistics_; }
    std::size_t Generation() const { return generation_; }
    EditorTextureResolution Resolve(std::string_view reference) const;

private:
    std::filesystem::path root_;
    std::unordered_map<std::string, std::vector<std::filesystem::path>> entries_;
    EditorTextureCatalogStatistics statistics_;
    bool built_ = false;
    std::size_t generation_ = 0;
};

enum class EditorTextureLoadStatus : std::uint8_t
{
    Loaded,
    Missing,
    Ambiguous,
    InvalidReference,
    UnsupportedFormat,
    Malformed,
    Unavailable  // no catalog / root configured
};

// Opens <root>/<relativePath> after verifying, with the real (link-resolved)
// paths, that it stays inside the root; reads at most the DDS file limit.
EditorTextureLoadStatus LoadEditorHistoricalTexture(
    const std::filesystem::path& root, const std::filesystem::path& relativePath,
    EditorDdsTexture& texture, std::string* reason = nullptr,
    const EditorDdsLimits& limits = {});

const char* ToString(EditorTextureResolutionStatus value);
const char* ToString(EditorTextureLoadStatus value);

#endif
