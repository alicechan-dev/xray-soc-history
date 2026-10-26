#ifndef XR_WX_SDK_EDITOR_EDITOR_DDS_TEXTURE_H
#define XR_WX_SDK_EDITOR_EDITOR_DDS_TEXTURE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// GPU-ready texel layouts.  BC formats are uploaded as-is; uncompressed
// sources are converted to 32-bit B8G8R8A8.
enum class EditorTextureFormat : std::uint8_t { BC1, BC2, BC3, BGRA8 };

struct EditorTextureMip
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t rowPitch = 0;
    std::size_t offset = 0;
    std::size_t size = 0;
};

struct EditorDdsTexture
{
    EditorTextureFormat format = EditorTextureFormat::BGRA8;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<EditorTextureMip> mips;
    std::vector<std::uint8_t> bytes;
    std::string sourceFormat;      // "DXT1", "DXT3", "DXT5", "BGRA8", ...
    bool alphaChannel = false;     // format can carry non-opaque alpha
    std::uint32_t sourceMipLevels = 0;  // levels stored in the file
    bool decompressedFromBlocks = false;  // BC level 0 decoded to BGRA8
    bool generatedMips = false;           // levels beyond the file's were built

    std::size_t MemoryBytes() const { return bytes.size(); }
};

struct EditorMipGenerationLimits
{
    bool enabled = true;
    // Whole decoded chain (level 0 plus generated levels) per texture.
    std::size_t maximumBytes = 32ull * 1024ull * 1024ull;
    // Keep the file's single level when level 0 has a texel with alpha
    // below 255.  Build 1935 never generated levels
    // (TW_LoadTextureFromTexture copies the file's level count), and
    // averaged levels would change what an alpha test keeps (cutouts turn
    // solid at a distance) and darken edges with transparent black.
    bool keepTransparentSingleLevel = true;
};

// True when level 0 has a texel with alpha below 255: BC1 transparent black
// (color0 <= color1, index 3), a BC2 nibble below 15, a BC3 alpha below 255
// or a BGRA8 alpha byte below 255.  Texels outside the image in partial
// blocks are ignored.  False for an empty or truncated level.
bool EditorTextureHasTransparentTexels(const EditorDdsTexture& texture);

// Decodes the top level of a BC1/BC2/BC3 texture to B8G8R8A8 following the
// Direct3D 10 block-compression rules (BC1 three-color mode with transparent
// black when color0 <= color1; BC2/BC3 color blocks always four-color).
// Only level 0 is kept.  The texture is unchanged on failure.
bool DecompressEditorBlockTexture(EditorDdsTexture& texture,
    std::size_t maximumBytes, std::string* reason = nullptr);

// Completes the mip chain of a single-level texture: BGRA8 levels are box
// filtered (each destination texel averages its exact source footprint, so
// odd dimensions lose no texels); BC textures are first decoded to BGRA8.
// Textures that already carry several levels are left as they are: source
// chains are authoritative.  Returns false (texture unchanged) when the chain
// would exceed the limit.  A texture with transparent texels keeps its single
// level (see keepTransparentSingleLevel); the call then returns true and
// `reason` says why.  Otherwise source alpha is averaged like color, as the
// historical box-filtered texture tools did.
bool GenerateEditorTextureMips(EditorDdsTexture& texture,
    const EditorMipGenerationLimits& limits = {}, std::string* reason = nullptr);

enum class EditorTextureDecodeStatus : std::uint8_t
{
    Decoded,
    UnsupportedFormat,
    Malformed
};

struct EditorDdsLimits
{
    std::uint32_t maximumDimension = 4096;
    std::uint32_t maximumMipLevels = 16;
    std::size_t maximumFileBytes = 32ull * 1024ull * 1024ull;
    std::size_t maximumDecodedBytes = 96ull * 1024ull * 1024ull;
};

// Validates and decodes one 2D DDS image held in memory.  Cube maps, volume
// textures, DX10 headers, luminance and other layouts are reported as
// UnsupportedFormat; inconsistent or truncated data as Malformed.
EditorTextureDecodeStatus DecodeEditorDdsTexture(const std::uint8_t* data,
    std::size_t size, EditorDdsTexture& texture, std::string* reason = nullptr,
    const EditorDdsLimits& limits = {});

const char* ToString(EditorTextureFormat value);
const char* ToString(EditorTextureDecodeStatus value);

#endif
