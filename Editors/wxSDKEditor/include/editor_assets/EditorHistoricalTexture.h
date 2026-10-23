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

// "$game_textures$\textures.ltx" as read by build-1935 CResourceManager.
// [association] "<texture> = <detail>, <scale>, usage[...]" names the detail
// map of the game's level passes (R1 lmap_dt / vert_dt, chosen by
// CBlender_Compile when bDetail is set); [specification]
// "bump_mode[...], material[<value>]" is read by CTexture::Preload.  The
// editor path (CBlender_Compile::bEditor) compiles the base stage only and
// uses neither, so the preview never applies them; they are shown as
// metadata.  Keys are normalized texture IDs.
struct EditorTextureAssociation
{
    std::string detail;     // as written (detail texture reference)
    float scale = 0.0f;
    std::string usage;      // "diffuse", "bump" or "diffuse_or_bump"
};

struct EditorTextureSpecification
{
    std::string bumpMode;   // e.g. "none", "autogen:0.050", "use:<texture>"
    float material = 0.0f;
};

class EditorTextureDescriptions
{
public:
    // Reads at most `maximumBytes`; a larger or unreadable file is rejected.
    bool Load(const std::filesystem::path& file, std::string* reason = nullptr,
        std::size_t maximumBytes = 4u * 1024u * 1024u);
    // Parses LTX text (CRLF or LF; ';' starts a comment).
    void Parse(std::string_view text);
    void Clear();

    bool IsLoaded() const { return loaded_; }
    std::size_t AssociationCount() const { return associations_.size(); }
    std::size_t SpecificationCount() const { return specifications_.size(); }
    const EditorTextureAssociation* FindAssociation(std::string_view textureId) const;
    const EditorTextureSpecification* FindSpecification(std::string_view textureId) const;

private:
    std::unordered_map<std::string, EditorTextureAssociation> associations_;
    std::unordered_map<std::string, EditorTextureSpecification> specifications_;
    bool loaded_ = false;
};

#endif
