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
// A texture stage binding of a blender: the "Name" (xrP_TEXTURE) and
// "Transform" (xrP_MATRIX) properties following a section marker such as
// "Base Texture", "Detail map" or "Environment map".  "$base0" names the
// surface texture (CBlender_Compile::ParseName); other names are literal.
struct EditorHistoricalTextureBinding
{
    std::string section;
    std::string texture;
    std::string transform;
};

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
    std::vector<EditorHistoricalTextureBinding> textures;
    // CBlender_Screen_SET (S_SET) properties; -1 / defaults when absent.
    int blendToken = -1;          // "Blending" token selection
    bool textureClamp = false;    // "Texture clamp"
    bool zTest = true;            // "Z-test"
    bool zWrite = true;           // "Z-write"
    bool lighting = true;         // "Lighting"
};

// CMatrix from shaders.xr chunk 1 (xr_3da/SH_Matrix.cpp): mode, tc-modifier
// mask and five WaveForms {u32 function; float arg[4]}.
struct EditorHistoricalWaveform
{
    std::uint32_t function = 0;  // 0 constant, 1 sin, 2 triangle, 3 square, 4/5 saw
    float arguments[4] = {};     // offset, amplitude, phase, frequency
    bool Constant() const { return function == 0 || arguments[1] == 0.0f; }
    float Evaluate(float time) const;
};

struct EditorHistoricalMatrix
{
    enum Mode : std::uint32_t { Programmable = 0, Tcm, SphereReflection,
        CubeReflection, Detail };
    std::uint32_t mode = Programmable;
    std::uint32_t tcm = 0;       // bit 0 scale, bit 1 rotate, bit 2 scroll
    EditorHistoricalWaveform scaleU, scaleV, rotate, scrollU, scrollV;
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
    const EditorHistoricalMatrix* FindMatrix(std::string_view name) const;
    std::size_t MatrixCount() const { return matrices_.size(); }
    std::size_t Generation() const { return generation_; }

private:
    std::unordered_map<std::string, EditorHistoricalBlender> blenders_;
    std::unordered_map<std::string, EditorHistoricalMatrix> matrices_;
    bool loaded_ = false;
    std::size_t generation_ = 0;
};

// Renderer interpretation of a surface, derived from the build-1935 *editor*
// compile path (C.bEditor) of its blender class
// (Editors/ECore/Engine/Blenders, identical to xrRender_R1).
enum class EditorMaterialAlphaMode : std::uint8_t
{
    Opaque,          // no blending, no alpha test
    AlphaTest,       // alpha test, no blending
    AlphaTestBlend,  // alpha test at a high reference plus SRCALPHA blending:
                     // drawn as a cutout (surviving texels are near opaque)
    Blend,           // any blending; drawn in the transparent pass
    Unsupported      // blender class without a confirmed editor path
};

// D3D9 blend pairs used by the editor paths.
enum class EditorMaterialBlendOp : std::uint8_t
{
    None,           // ONE / ZERO
    Alpha,          // SRCALPHA / INVSRCALPHA
    Additive,       // ONE / ONE
    AlphaAdditive,  // SRCALPHA / ONE
    Multiply,       // DESTCOLOR / ZERO
    Multiply2x      // DESTCOLOR / SRCCOLOR
};

enum class EditorMaterialFidelity : std::uint8_t
{
    Exact,        // every stage of the editor path is reproduced
    Approximate,  // reproduced with a documented simplification
    Partial,      // a stage is omitted (environment map, missing detail map)
    Unsupported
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
    std::string textureReference;  // base texture: surface or blender literal
    std::string textureId;         // normalized, empty when invalid
    bool textureFromBlender = false;  // the blender names its own base texture
    bool whiteBase = false;           // "$null" base stage: diffuse only
    EditorMaterialAlphaMode alphaMode = EditorMaterialAlphaMode::Opaque;
    float alphaReference = 0.0f;   // 0..1
    int alphaReferenceValue = 0;   // 0..255 as serialized
    bool twoSided = false;
    // Pass states of the editor path.
    EditorMaterialBlendOp blendOp = EditorMaterialBlendOp::None;
    bool alphaTest = false;        // D3DCMP_GREATER against alphaReferenceValue
    bool depthTest = true;
    bool depthWrite = true;
    bool lit = true;               // D3DRS_LIGHTING (texture modulated by light)
    float colorScale = 1.0f;       // D3DTOP_MODULATE2X / 4X
    bool clampAddress = false;     // D3DTADDRESS_CLAMP on the base stage
    bool castsShadow = true;       // editor preview policy: blended surfaces do not
    // Base stage transform evaluated at time 0 (scale only for static TCMs).
    float baseScaleU = 1.0f, baseScaleV = 1.0f;
    // Second stage: CBlender_BmmD detail map, D3DTOP_MODULATE2X.
    std::string detailReference;
    std::string detailTextureId;
    float detailScaleU = 1.0f, detailScaleV = 1.0f;
    EditorMaterialFidelity fidelity = EditorMaterialFidelity::Exact;
    std::string fidelityNote;
    EditorMaterialStatus status = EditorMaterialStatus::Resolved;
    std::string diagnostic;
    // Surface of a HOM occluder, drawn with editor\wire (see
    // EditorHomOccluderMaterial) instead of its own shader.
    bool homOccluder = false;
    // The surface's xrLC compiler shader as found in shaders_xrlc.xr.  Without
    // flRendering the level compiler leaves its faces out of the visible
    // geometry (collision or shadow only): the game never draws them, while
    // the build-1935 editor drew them with the engine shader.
    bool compilerShaderKnown = false;
    std::uint32_t compilerShaderFlags = 0;
    bool gameInvisible = false;
};

// Shader_xrLC flags (Editors/ECore/Engine/Shader_xrLC.h).
constexpr std::uint32_t EditorCompilerShaderCollision = 1u << 0;
constexpr std::uint32_t EditorCompilerShaderRendering = 1u << 1;

struct EditorCompilerShader
{
    std::string name;
    std::uint32_t flags = 0;
};

// shaders_xrlc.xr, the level compiler's library (Shader_xrLC_LIB::Load): a
// flat array of 144-byte Shader_xrLC records (char Name[128], u32 flags,
// float vert_translucency, vert_ambient, lm_density).  Names match
// case-insensitively, as Shader_xrLC_LIB::Get does with stricmp.
class EditorHistoricalCompilerShaderLibrary
{
public:
    static constexpr std::size_t RecordBytes = 144;
    bool Load(const std::filesystem::path& file, std::string* reason = nullptr);
    bool Parse(const std::uint8_t* data, std::size_t size, std::string* reason = nullptr);
    void Clear();

    bool IsLoaded() const { return loaded_; }
    std::size_t Count() const { return shaders_.size(); }
    const EditorCompilerShader* Find(std::string_view name) const;

private:
    std::vector<EditorCompilerShader> shaders_;
    std::unordered_map<std::string, std::size_t> byName_;  // lower-case name
    bool loaded_ = false;
};

// "Collision, Rendering, ..." in Shader_xrLC flag order.
std::string DescribeEditorCompilerShaderFlags(std::uint32_t flags);

// CEditableObject::eoHOM (Editors/ECore/Editor/EditObject.h): the object is
// an occlusion mesh.  The level builder writes it only to level.hom
// (SceneBuilder::BuildHOMModel; IsStatic() is false, so xrLC never sees it)
// and the game never draws it.
constexpr std::uint32_t EditorObjectHomFlag = 1u << 3;

// How the build-1935 editor draws a HOM object's surface.
// CEditableObject::Render draws its edges in black, then every surface with
// Device.m_WireShader instead of the surface shader: "editor\wire"
// (CBlender_Editor_Wire, class E_WIRE) is ZB(TRUE,TRUE), no blending, no lighting,
// DIFFUSE * TFACTOR with no texture.  The surface FVF has no vertex color
// and TFACTOR is white, so the fill is opaque unlit white.  Surface
// identification and sidedness (sf2Sided duplicates faces) are kept.
EditorHistoricalMaterial EditorHomOccluderMaterial(EditorHistoricalMaterial material);

// Alpha-test reference at or above which a blended alpha-tested material is
// drawn as a cutout (the surviving texels are at least half opaque).
constexpr int EditorCutoutBlendReference = 128;

// shaderLibrary may be null or unloaded: the material is then opaque with
// status NoShaderLibrary so geometry still renders with its texture.
EditorHistoricalMaterial ResolveEditorHistoricalMaterial(
    const EditorHistoricalSurface& surface,
    const EditorHistoricalShaderLibrary* shaderLibrary);

const char* ToString(EditorMaterialAlphaMode value);
const char* ToString(EditorMaterialStatus value);
const char* ToString(EditorMaterialBlendOp value);
const char* ToString(EditorMaterialFidelity value);

#endif
