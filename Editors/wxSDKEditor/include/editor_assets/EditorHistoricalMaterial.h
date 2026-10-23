#ifndef XR_WX_SDK_EDITOR_EDITOR_HISTORICAL_MATERIAL_H
#define XR_WX_SDK_EDITOR_EDITOR_HISTORICAL_MATERIAL_H

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// One CSurface record as serialized by build-1935 CEditableObject
// (Editors/ECore/Editor/EditObjectIO.cpp).  Only fields present in the
// serialized layout are kept; nothing is interpreted here.
struct EditorHistoricalSurface
{
    std::string name;
    std::string shader;          // engine blender name (shaders.xr)
    std::string compilerShader;  // xrLC shader name ("default" for 0x0905)
    std::string gameMaterial;    // only in EOBJ_CHUNK_SURFACES3
    std::string texture;         // texture reference, no extension
    std::string vmap;            // UV map name
    std::uint32_t flags = 0;     // CSurface::EFlags; bit 0 = sf2Sided
    std::uint32_t fvf = 0;
    std::uint32_t textureCoordinateSets = 0;
    std::uint32_t sourceChunk = 0;  // 0x0905, 0x0906 or 0x0907

    bool TwoSided() const { return (flags & 1u) != 0; }
};

constexpr std::uint32_t EditorHistoricalSurfacesChunk = 0x0905;
constexpr std::uint32_t EditorHistoricalSurfaces2Chunk = 0x0906;
constexpr std::uint32_t EditorHistoricalSurfaces3Chunk = 0x0907;

struct EditorHistoricalSurfaceLimits
{
    std::size_t maximumSurfaces = 4096;
    std::size_t maximumStringBytes = 512;
};

// Parses the payload of EOBJ_CHUNK_SURFACES / SURFACES2 / SURFACES3.  The
// whole payload must be consumed exactly.
bool ParseEditorHistoricalSurfaces(const std::uint8_t* data, std::size_t size,
    std::uint32_t chunkId, std::vector<EditorHistoricalSurface>& surfaces,
    std::string* reason = nullptr,
    const EditorHistoricalSurfaceLimits& limits = {});

// One blender description from a build-1935 shaders.xr (chunk 2), with the
// properties needed to classify alpha behaviour.  Values come from the file;
// absent properties stay unset (-1 / false with present == false).
struct EditorHistoricalBlender
{
    std::string name;            // lower-case, as stored (CBlender_DESC::Setup)
    std::string classId;         // 8 characters, trailing spaces trimmed
    std::uint16_t version = 0;
    int alphaReference = -1;     // "Alpha ref" (xrP_Integer value)
    bool alphaBlend = false;     // "Alpha-blend" / "Alpha-Blend" / "Use alpha-channel"
    bool alphaBlendPresent = false;
    bool strictSorting = false;
    bool propertiesComplete = false;
};

struct EditorHistoricalShaderLibraryLimits
{
    std::uintmax_t maximumFileBytes = 16ull * 1024ull * 1024ull;
    std::size_t maximumBlenders = 8192;
};

class EditorHistoricalShaderLibrary
{
public:
    bool Load(const std::filesystem::path& file, std::string* reason = nullptr,
        const EditorHistoricalShaderLibraryLimits& limits = {});
    bool Parse(const std::uint8_t* data, std::size_t size,
        std::string* reason = nullptr,
        const EditorHistoricalShaderLibraryLimits& limits = {});
    void Clear();

    bool IsLoaded() const { return loaded_; }
    std::size_t Count() const { return blenders_.size(); }
    const EditorHistoricalBlender* Find(std::string_view shaderName) const;
    std::size_t Generation() const { return generation_; }

private:
    std::unordered_map<std::string, EditorHistoricalBlender> blenders_;
    bool loaded_ = false;
    std::size_t generation_ = 0;
};

// Renderer interpretation of a surface, derived from the build-1935 *editor*
// compile path (C.bEditor) of its blender class.
enum class EditorMaterialAlphaMode : std::uint8_t
{
    Opaque,          // PassSET_Blend_SET / no alpha test
    AlphaTest,       // alpha test at the blender's reference, no blending
    AlphaTestBlend,  // alpha test plus SRCALPHA blending (drawn as cutout)
    Blend,           // SRCALPHA/INVSRCALPHA blending, reference 0
    Unsupported      // blender class without a confirmed editor path
};

enum class EditorMaterialStatus : std::uint8_t
{
    Resolved,            // blender found and classified
    NoShaderLibrary,     // shaders.xr not configured or not loaded
    UnknownShader,       // surface shader absent from shaders.xr
    UnsupportedBlender,  // blender class has no supported interpretation
    MissingTexture,      // surface has no texture reference
    InvalidTexture       // texture reference is unsafe or malformed
};

struct EditorHistoricalMaterial
{
    std::string surfaceName;
    std::string shader;
    std::string blenderClass;
    std::string textureReference;  // as stored in the surface
    std::string textureId;         // normalized, empty when invalid
    EditorMaterialAlphaMode alphaMode = EditorMaterialAlphaMode::Opaque;
    float alphaReference = 0.0f;   // 0..1
    bool twoSided = false;
    EditorMaterialStatus status = EditorMaterialStatus::Resolved;
    std::string diagnostic;
};

// shaderLibrary may be null or unloaded: the material is then opaque with
// status NoShaderLibrary so geometry still renders with its texture.
EditorHistoricalMaterial ResolveEditorHistoricalMaterial(
    const EditorHistoricalSurface& surface,
    const EditorHistoricalShaderLibrary* shaderLibrary);

const char* ToString(EditorMaterialAlphaMode value);
const char* ToString(EditorMaterialStatus value);

#endif
