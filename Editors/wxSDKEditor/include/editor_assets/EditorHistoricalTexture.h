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
    NoCatalog,
    Unsupported  // "<id>.avi": the engine plays a video there
};

// "<id>.seq" as CTexture::Load reads it: the first line is "cycled" or the
// frame rate; after "cycled" the next line is the frame rate; every further
// non-empty line (trimmed) names one frame.  The engine animates the frames
// by time (Device.dwTimeGlobal / (1000 / fps), wrapping or, when cycled,
// ping-ponging).  Frames go through CRender::texture_load, which cuts the
// name at its first '.' and loads "<name>.dds"; frames that fail to load are
// skipped.
struct EditorTextureSequence
{
    std::filesystem::path relativePath;  // the .seq file
    bool cycled = false;
    unsigned framesPerSecond = 0;        // atoi of the rate line, as written
    std::vector<std::string> frames;     // as listed
    bool ambiguous = false;              // several .seq files differ by case
    std::string reason;                  // the file could not be read
};

// Parses .seq text with IReader::r_string line rules (CR or LF ends a line
// and one further CR or LF is consumed, so blank lines vanish).
EditorTextureSequence ParseEditorTextureSequence(std::string_view text);

// The frame a sequence shows at time 0: its first listed frame that
// resolves to a .dds.  The preview draws that frame; it does not animate.
struct EditorTextureSequenceFrame
{
    bool present = false;
    std::filesystem::path sequencePath;
    std::string frame;            // as listed in the .seq
    std::size_t frameIndex = 0;   // position in the list
    std::size_t frames = 0;       // listed frames
    std::size_t skipped = 0;      // listed before it without a .dds
    unsigned framesPerSecond = 0;
    bool cycled = false;
};

// Short description, e.g. "frame 1 of 50 (water\x_000.tga), 15 fps, cycled".
std::string DescribeEditorTextureSequenceFrame(const EditorTextureSequenceFrame& frame);

struct EditorTextureResolution
{
    EditorTextureResolutionStatus status = EditorTextureResolutionStatus::NoCatalog;
    std::string id;
    std::filesystem::path relativePath;  // inside the catalog root
    std::string reason;
    // Set when "<id>.seq" exists (CTexture::Load prefers it over "<id>.dds"):
    // relativePath is then the .dds of the frame shown at time 0.
    EditorTextureSequenceFrame sequence;
};

struct EditorTextureCatalogLimits
{
    std::size_t maximumFiles = 200000;
    int maximumDepth = 32;
};

struct EditorTextureCatalogStatistics
{
    std::size_t textures = 0;
    std::size_t sequences = 0;  // .seq files
    std::size_t videos = 0;     // .avi files
    std::size_t collisions = 0;
    std::size_t skippedLinks = 0;
    std::size_t skippedOther = 0;
};

// Read-only index of "<root>\**\*.dds", plus the ".seq" texture sequences
// (read and parsed while building; each is a small text file) and the
// ".avi" names.  No texture is opened.  Links and junctions are skipped.
// Resolution follows CTexture::Load: "<id>.avi" first, then "<id>.seq",
// then "<id>.dds".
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
    // Adds one parsed "<id>.seq" or "<id>.avi" after BuildFromListing.
    void AddSequence(const std::filesystem::path& relativeSeqPath, EditorTextureSequence sequence);
    void AddVideo(const std::filesystem::path& relativeAviPath);
    const EditorTextureSequence* FindSequence(std::string_view id) const;
    void Clear();

    bool IsBuilt() const { return built_; }
    const std::filesystem::path& Root() const { return root_; }
    const EditorTextureCatalogStatistics& Statistics() const { return statistics_; }
    std::size_t Generation() const { return generation_; }
    EditorTextureResolution Resolve(std::string_view reference) const;

private:
    std::filesystem::path root_;
    std::unordered_map<std::string, std::vector<std::filesystem::path>> entries_;
    std::unordered_map<std::string, EditorTextureSequence> sequences_;
    std::unordered_map<std::string, std::filesystem::path> videos_;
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
