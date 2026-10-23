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

    std::size_t MemoryBytes() const { return bytes.size(); }
};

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
