#include "editor_assets/EditorDdsTexture.h"

#include <algorithm>
#include <cstring>

namespace
{
constexpr std::uint32_t DdsMagic = 0x20534444;      // "DDS "
constexpr std::uint32_t HeaderBytes = 128;          // magic + DDS_HEADER
constexpr std::uint32_t DdsdMipMapCount = 0x20000;
constexpr std::uint32_t DdsdDepth = 0x800000;
constexpr std::uint32_t DdpfAlphaPixels = 0x1;
constexpr std::uint32_t DdpfFourCC = 0x4;
constexpr std::uint32_t DdpfRgb = 0x40;
constexpr std::uint32_t Caps2Cubemap = 0x200;
constexpr std::uint32_t Caps2Volume = 0x200000;

std::uint32_t U32(const std::uint8_t* data)
{
    return static_cast<std::uint32_t>(data[0]) |
        (static_cast<std::uint32_t>(data[1]) << 8) |
        (static_cast<std::uint32_t>(data[2]) << 16) |
        (static_cast<std::uint32_t>(data[3]) << 24);
}

constexpr std::uint32_t FourCC(char a, char b, char c, char d)
{
    return static_cast<std::uint32_t>(static_cast<unsigned char>(a)) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(b)) << 8) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << 16) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(d)) << 24);
}

EditorTextureDecodeStatus Fail(EditorTextureDecodeStatus status,
    const char* message, std::string* reason)
{
    if (reason) *reason = message;
    return status;
}

enum class Source { BC1, BC2, BC3, Bgra32, Bgrx32, Bgr24, Rgb565 };

std::uint8_t Expand(std::uint32_t value, int bits)
{
    return static_cast<std::uint8_t>((value * 255u + ((1u << bits) - 1u) / 2u) /
        ((1u << bits) - 1u));
}
}

EditorTextureDecodeStatus DecodeEditorDdsTexture(const std::uint8_t* data,
    std::size_t size, EditorDdsTexture& texture, std::string* reason,
    const EditorDdsLimits& limits)
{
    if (!data || size < HeaderBytes)
        return Fail(EditorTextureDecodeStatus::Malformed, "DDS file is shorter than its header.", reason);
    if (size > limits.maximumFileBytes)
        return Fail(EditorTextureDecodeStatus::Malformed, "DDS file exceeds the size limit.", reason);
    if (U32(data) != DdsMagic)
        return Fail(EditorTextureDecodeStatus::Malformed, "DDS magic is missing.", reason);
    const std::uint8_t* header = data + 4;
    if (U32(header) != 124 || U32(header + 72) != 32)
        return Fail(EditorTextureDecodeStatus::Malformed, "DDS header or pixel-format size is invalid.", reason);
    const std::uint32_t flags = U32(header + 4);
    const std::uint32_t height = U32(header + 8);
    const std::uint32_t width = U32(header + 12);
    const std::uint32_t depth = U32(header + 20);
    const std::uint32_t mipField = U32(header + 24);
    const std::uint32_t pixelFlags = U32(header + 76);
    const std::uint32_t fourCC = U32(header + 80);
    const std::uint32_t bits = U32(header + 84);
    const std::uint32_t redMask = U32(header + 88);
    const std::uint32_t greenMask = U32(header + 92);
    const std::uint32_t blueMask = U32(header + 96);
    const std::uint32_t alphaMask = U32(header + 100);
    const std::uint32_t caps2 = U32(header + 108);

    if (width == 0 || height == 0)
        return Fail(EditorTextureDecodeStatus::Malformed, "DDS dimensions are zero.", reason);
    if (width > limits.maximumDimension || height > limits.maximumDimension)
        return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "DDS dimensions exceed the limit.", reason);
    if ((caps2 & (Caps2Cubemap | Caps2Volume)) != 0 || ((flags & DdsdDepth) != 0 && depth > 1))
        return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "Cube-map and volume DDS images are not surface textures.", reason);

    Source source{};
    std::string sourceFormat;
    std::uint32_t blockBytes = 0, sourcePixelBytes = 0;
    if (pixelFlags & DdpfFourCC)
    {
        if (fourCC == FourCC('D', 'X', 'T', '1')) { source = Source::BC1; blockBytes = 8; sourceFormat = "DXT1"; }
        else if (fourCC == FourCC('D', 'X', 'T', '3')) { source = Source::BC2; blockBytes = 16; sourceFormat = "DXT3"; }
        else if (fourCC == FourCC('D', 'X', 'T', '5')) { source = Source::BC3; blockBytes = 16; sourceFormat = "DXT5"; }
        else return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "DDS FourCC format is not supported.", reason);
    }
    else if (pixelFlags & DdpfRgb)
    {
        const bool alpha = (pixelFlags & DdpfAlphaPixels) != 0;
        if (bits == 32 && redMask == 0x00ff0000 && greenMask == 0x0000ff00 && blueMask == 0x000000ff)
        {
            source = alpha && alphaMask == 0xff000000u ? Source::Bgra32 : Source::Bgrx32;
            if (alpha && alphaMask != 0xff000000u)
                return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "DDS 32-bit alpha mask is not supported.", reason);
            sourcePixelBytes = 4;
            sourceFormat = alpha ? "BGRA8" : "BGRX8";
        }
        else if (bits == 24 && redMask == 0x00ff0000 && greenMask == 0x0000ff00 && blueMask == 0x000000ff && !alpha)
        { source = Source::Bgr24; sourcePixelBytes = 3; sourceFormat = "BGR8"; }
        else if (bits == 16 && redMask == 0xf800 && greenMask == 0x07e0 && blueMask == 0x001f && !alpha)
        { source = Source::Rgb565; sourcePixelBytes = 2; sourceFormat = "RGB565"; }
        else return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "DDS uncompressed channel layout is not supported.", reason);
    }
    else return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "DDS pixel format is neither FourCC nor RGB.", reason);

    const bool compressed = blockBytes != 0;
    // Direct3D 10+ requires the top level of a block-compressed texture to be
    // a whole number of 4x4 blocks.
    if (compressed && ((width & 3u) != 0 || (height & 3u) != 0))
        return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "Block-compressed DDS dimensions are not multiples of 4.", reason);

    std::uint32_t fullChain = 1;
    for (std::uint32_t extent = (std::max)(width, height); extent > 1; extent >>= 1) ++fullChain;
    std::uint32_t mipLevels = (flags & DdsdMipMapCount) && mipField != 0 ? mipField : 1;
    if (mipLevels > fullChain || mipLevels > limits.maximumMipLevels)
        return Fail(EditorTextureDecodeStatus::Malformed, "DDS mip count exceeds the dimensions or limit.", reason);

    // Pass 1: compute and validate every level against the file.
    std::vector<EditorTextureMip> mips;
    std::size_t sourceOffset = HeaderBytes, outputBytes = 0;
    for (std::uint32_t level = 0; level < mipLevels; ++level)
    {
        EditorTextureMip mip;
        mip.width = (std::max)(1u, width >> level);
        mip.height = (std::max)(1u, height >> level);
        std::size_t sourceSize = 0;
        if (compressed)
        {
            const std::size_t blocksWide = (std::max)(1u, (mip.width + 3) / 4);
            const std::size_t blocksHigh = (std::max)(1u, (mip.height + 3) / 4);
            mip.rowPitch = static_cast<std::uint32_t>(blocksWide * blockBytes);
            sourceSize = blocksWide * blocksHigh * blockBytes;
            mip.size = sourceSize;
        }
        else
        {
            sourceSize = static_cast<std::size_t>(mip.width) * mip.height * sourcePixelBytes;
            mip.rowPitch = mip.width * 4;
            mip.size = static_cast<std::size_t>(mip.width) * mip.height * 4;
        }
        if (sourceSize > size - sourceOffset)
            return Fail(EditorTextureDecodeStatus::Malformed, "DDS mip data is truncated.", reason);
        sourceOffset += sourceSize;
        mip.offset = outputBytes;
        if (mip.size > limits.maximumDecodedBytes - outputBytes)
            return Fail(EditorTextureDecodeStatus::UnsupportedFormat, "Decoded DDS exceeds the memory limit.", reason);
        outputBytes += mip.size;
        mips.push_back(mip);
    }

    // Pass 2: copy or convert texels.
    EditorDdsTexture result;
    result.width = width;
    result.height = height;
    result.sourceFormat = sourceFormat;
    result.mips = mips;
    result.bytes.resize(outputBytes);
    const std::uint8_t* input = data + HeaderBytes;
    switch (source)
    {
    case Source::BC1: result.format = EditorTextureFormat::BC1; result.alphaChannel = true; break;
    case Source::BC2: result.format = EditorTextureFormat::BC2; result.alphaChannel = true; break;
    case Source::BC3: result.format = EditorTextureFormat::BC3; result.alphaChannel = true; break;
    default: result.format = EditorTextureFormat::BGRA8; result.alphaChannel = source == Source::Bgra32; break;
    }
    for (const EditorTextureMip& mip : mips)
    {
        std::uint8_t* output = result.bytes.data() + mip.offset;
        const std::size_t pixels = static_cast<std::size_t>(mip.width) * mip.height;
        switch (source)
        {
        case Source::BC1: case Source::BC2: case Source::BC3: case Source::Bgra32:
            std::memcpy(output, input, mip.size);
            input += mip.size;
            break;
        case Source::Bgrx32:
            for (std::size_t i = 0; i < pixels; ++i, input += 4, output += 4)
            { output[0] = input[0]; output[1] = input[1]; output[2] = input[2]; output[3] = 255; }
            break;
        case Source::Bgr24:
            for (std::size_t i = 0; i < pixels; ++i, input += 3, output += 4)
            { output[0] = input[0]; output[1] = input[1]; output[2] = input[2]; output[3] = 255; }
            break;
        case Source::Rgb565:
            for (std::size_t i = 0; i < pixels; ++i, input += 2, output += 4)
            {
                const std::uint32_t value = input[0] | (input[1] << 8);
                output[0] = Expand(value & 0x1f, 5);
                output[1] = Expand((value >> 5) & 0x3f, 6);
                output[2] = Expand((value >> 11) & 0x1f, 5);
                output[3] = 255;
            }
            break;
        }
    }
    result.sourceMipLevels = mipLevels;
    texture = std::move(result);
    if (reason) reason->clear();
    return EditorTextureDecodeStatus::Decoded;
}

namespace
{
struct Rgb { int r, g, b; };

Rgb Expand565(std::uint32_t value)
{
    const int r = static_cast<int>((value >> 11) & 31u);
    const int g = static_cast<int>((value >> 5) & 63u);
    const int b = static_cast<int>(value & 31u);
    return {(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)};
}

int Mix(int a, int b, int weightA, int weightB)
{
    const int total = weightA + weightB;
    return (a * weightA + b * weightB + total / 2) / total;
}

// Writes one decoded 4x4 color block (BGRA) into `out` rows of `pitch`.
void DecodeColorBlock(const std::uint8_t* block, bool allowThreeColor,
    std::uint8_t* out, std::size_t pitch)
{
    const std::uint32_t c0 = block[0] | (block[1] << 8);
    const std::uint32_t c1 = block[2] | (block[3] << 8);
    const std::uint32_t indices = static_cast<std::uint32_t>(block[4]) |
        (static_cast<std::uint32_t>(block[5]) << 8) |
        (static_cast<std::uint32_t>(block[6]) << 16) |
        (static_cast<std::uint32_t>(block[7]) << 24);
    const Rgb a = Expand565(c0), b = Expand565(c1);
    Rgb palette[4] = {a, b, {}, {}};
    int alpha[4] = {255, 255, 255, 255};
    if (c0 > c1 || !allowThreeColor)
    {
        palette[2] = {Mix(a.r, b.r, 2, 1), Mix(a.g, b.g, 2, 1), Mix(a.b, b.b, 2, 1)};
        palette[3] = {Mix(a.r, b.r, 1, 2), Mix(a.g, b.g, 1, 2), Mix(a.b, b.b, 1, 2)};
    }
    else
    {
        palette[2] = {Mix(a.r, b.r, 1, 1), Mix(a.g, b.g, 1, 1), Mix(a.b, b.b, 1, 1)};
        palette[3] = {0, 0, 0};
        alpha[3] = 0;
    }
    for (int texel = 0; texel < 16; ++texel)
    {
        const int index = static_cast<int>((indices >> (texel * 2)) & 3u);
        std::uint8_t* pixel = out + (texel / 4) * pitch + (texel % 4) * 4;
        pixel[0] = static_cast<std::uint8_t>(palette[index].b);
        pixel[1] = static_cast<std::uint8_t>(palette[index].g);
        pixel[2] = static_cast<std::uint8_t>(palette[index].r);
        pixel[3] = static_cast<std::uint8_t>(alpha[index]);
    }
}
}

bool DecompressEditorBlockTexture(EditorDdsTexture& texture, std::size_t maximumBytes,
    std::string* reason)
{
    if (texture.format == EditorTextureFormat::BGRA8) { if (reason) reason->clear(); return true; }
    if (texture.mips.empty() || texture.width % 4 || texture.height % 4)
    {
        if (reason) *reason = "Block texture has no aligned top level.";
        return false;
    }
    const std::size_t bytes = static_cast<std::size_t>(texture.width) * texture.height * 4;
    if (bytes > maximumBytes)
    {
        if (reason) *reason = "Decoded block texture would exceed the memory limit.";
        return false;
    }
    const EditorTextureMip& top = texture.mips.front();
    const std::size_t blockBytes = texture.format == EditorTextureFormat::BC1 ? 8u : 16u;
    const std::size_t blocksWide = texture.width / 4, blocksHigh = texture.height / 4;
    if (top.size < blocksWide * blocksHigh * blockBytes ||
        top.offset + top.size > texture.bytes.size())
    {
        if (reason) *reason = "Block texture top level is truncated.";
        return false;
    }
    std::vector<std::uint8_t> output(bytes);
    const std::size_t pitch = static_cast<std::size_t>(texture.width) * 4;
    for (std::size_t by = 0; by < blocksHigh; ++by)
        for (std::size_t bx = 0; bx < blocksWide; ++bx)
        {
            const std::uint8_t* block = texture.bytes.data() + top.offset +
                (by * blocksWide + bx) * blockBytes;
            std::uint8_t* out = output.data() + by * 4 * pitch + bx * 16;
            if (texture.format == EditorTextureFormat::BC1)
            {
                DecodeColorBlock(block, true, out, pitch);
                continue;
            }
            DecodeColorBlock(block + 8, false, out, pitch);
            if (texture.format == EditorTextureFormat::BC2)
            {
                // Explicit 4-bit alpha, texel i in bits 4i..4i+3.
                for (int texel = 0; texel < 16; ++texel)
                {
                    const int value = (block[texel / 2] >> ((texel % 2) * 4)) & 15;
                    out[(texel / 4) * pitch + (texel % 4) * 4 + 3] =
                        static_cast<std::uint8_t>(value * 17);
                }
                continue;
            }
            // BC3 interpolated alpha.
            const int a0 = block[0], a1 = block[1];
            int alphas[8] = {a0, a1};
            if (a0 > a1)
                for (int i = 1; i < 7; ++i) alphas[i + 1] = Mix(a0, a1, 7 - i, i);
            else
            {
                for (int i = 1; i < 5; ++i) alphas[i + 1] = Mix(a0, a1, 5 - i, i);
                alphas[6] = 0; alphas[7] = 255;
            }
            std::uint64_t bits = 0;
            for (int i = 0; i < 6; ++i)
                bits |= static_cast<std::uint64_t>(block[2 + i]) << (8 * i);
            for (int texel = 0; texel < 16; ++texel)
                out[(texel / 4) * pitch + (texel % 4) * 4 + 3] =
                    static_cast<std::uint8_t>(alphas[(bits >> (3 * texel)) & 7u]);
        }
    texture.format = EditorTextureFormat::BGRA8;
    texture.bytes = std::move(output);
    texture.mips.assign(1, {texture.width, texture.height,
        static_cast<std::uint32_t>(pitch), 0, bytes});
    texture.decompressedFromBlocks = true;
    if (reason) reason->clear();
    return true;
}

bool EditorTextureHasTransparentTexels(const EditorDdsTexture& texture)
{
    if (texture.mips.empty()) return false;
    const EditorTextureMip& top = texture.mips.front();
    if (top.offset > texture.bytes.size() || top.size > texture.bytes.size() - top.offset)
        return false;
    const std::uint8_t* data = texture.bytes.data() + top.offset;
    if (texture.format == EditorTextureFormat::BGRA8)
    {
        if (top.rowPitch < static_cast<std::size_t>(top.width) * 4 ||
            static_cast<std::size_t>(top.rowPitch) * top.height > top.size)
            return false;
        for (std::uint32_t y = 0; y < top.height; ++y)
            for (std::uint32_t x = 0; x < top.width; ++x)
                if (data[static_cast<std::size_t>(y) * top.rowPitch + x * 4 + 3] != 255) return true;
        return false;
    }
    const std::size_t blockBytes = texture.format == EditorTextureFormat::BC1 ? 8u : 16u;
    const std::uint32_t blocksWide = (top.width + 3) / 4, blocksHigh = (top.height + 3) / 4;
    if (static_cast<std::size_t>(blocksWide) * blocksHigh * blockBytes > top.size) return false;
    for (std::uint32_t by = 0; by < blocksHigh; ++by)
        for (std::uint32_t bx = 0; bx < blocksWide; ++bx)
        {
            const std::uint8_t* block = data + (static_cast<std::size_t>(by) * blocksWide + bx) * blockBytes;
            int alphas[8] = {255, 255, 255, 255, 255, 255, 255, 255};
            std::uint64_t bits = 0;
            if (texture.format == EditorTextureFormat::BC3)
            {
                const int a0 = block[0], a1 = block[1];
                alphas[0] = a0; alphas[1] = a1;
                if (a0 > a1)
                    for (int i = 1; i < 7; ++i) alphas[i + 1] = Mix(a0, a1, 7 - i, i);
                else
                {
                    for (int i = 1; i < 5; ++i) alphas[i + 1] = Mix(a0, a1, 5 - i, i);
                    alphas[6] = 0; alphas[7] = 255;
                }
                for (int i = 0; i < 6; ++i)
                    bits |= static_cast<std::uint64_t>(block[2 + i]) << (8 * i);
            }
            const bool threeColor = texture.format == EditorTextureFormat::BC1 &&
                (block[0] | (block[1] << 8)) <= (block[2] | (block[3] << 8));
            for (int texel = 0; texel < 16; ++texel)
            {
                if (bx * 4 + texel % 4 >= top.width || by * 4 + texel / 4 >= top.height) continue;
                switch (texture.format)
                {
                case EditorTextureFormat::BC1:
                    if (threeColor && ((block[4 + texel / 4] >> ((texel % 4) * 2)) & 3) == 3) return true;
                    break;
                case EditorTextureFormat::BC2:
                    if (((block[texel / 2] >> ((texel % 2) * 4)) & 15) != 15) return true;
                    break;
                default:
                    if (alphas[(bits >> (3 * texel)) & 7u] != 255) return true;
                    break;
                }
            }
        }
    return false;
}

bool GenerateEditorTextureMips(EditorDdsTexture& texture,
    const EditorMipGenerationLimits& limits, std::string* reason)
{
    if (reason) reason->clear();
    if (!limits.enabled || texture.mips.size() != 1 ||
        (texture.width <= 1 && texture.height <= 1))
        return true;
    if (limits.keepTransparentSingleLevel && EditorTextureHasTransparentTexels(texture))
    {
        if (reason)
            *reason = "Kept the file's single level: the texture has transparent texels, and "
                "averaged levels would change its alpha test and blending (build 1935 "
                "never generated levels).";
        return true;
    }
    std::vector<EditorTextureMip> mips;
    std::size_t total = 0;
    for (std::uint32_t w = texture.width, h = texture.height;; w = (std::max)(1u, w / 2),
        h = (std::max)(1u, h / 2))
    {
        mips.push_back({w, h, w * 4, total, static_cast<std::size_t>(w) * h * 4});
        total += mips.back().size;
        if (total > limits.maximumBytes)
        {
            if (reason) *reason = "Generated mip chain would exceed the memory limit.";
            return false;
        }
        if (w == 1 && h == 1) break;
    }
    EditorDdsTexture result = texture;
    if (result.format != EditorTextureFormat::BGRA8 &&
        !DecompressEditorBlockTexture(result, limits.maximumBytes, reason))
        return false;
    std::vector<std::uint8_t> bytes(total);
    std::memcpy(bytes.data(), result.bytes.data(), mips[0].size);
    for (std::size_t level = 1; level < mips.size(); ++level)
    {
        const EditorTextureMip& source = mips[level - 1];
        const EditorTextureMip& target = mips[level];
        const std::uint8_t* in = bytes.data() + source.offset;
        std::uint8_t* out = bytes.data() + target.offset;
        for (std::uint32_t y = 0; y < target.height; ++y)
        {
            // Exact footprint: rows [y*sh/th, (y+1)*sh/th).
            const std::uint32_t y0 = y * source.height / target.height;
            const std::uint32_t y1 = (std::max)(y0 + 1, (y + 1) * source.height / target.height);
            for (std::uint32_t x = 0; x < target.width; ++x)
            {
                const std::uint32_t x0 = x * source.width / target.width;
                const std::uint32_t x1 = (std::max)(x0 + 1, (x + 1) * source.width / target.width);
                std::uint32_t sum[4] = {};
                for (std::uint32_t sy = y0; sy < y1; ++sy)
                    for (std::uint32_t sx = x0; sx < x1; ++sx)
                        for (int c = 0; c < 4; ++c)
                            sum[c] += in[(static_cast<std::size_t>(sy) * source.width + sx) * 4 + c];
                const std::uint32_t count = (y1 - y0) * (x1 - x0);
                for (int c = 0; c < 4; ++c)
                    out[(static_cast<std::size_t>(y) * target.width + x) * 4 + c] =
                        static_cast<std::uint8_t>((sum[c] + count / 2) / count);
            }
        }
    }
    result.bytes = std::move(bytes);
    result.mips = std::move(mips);
    result.generatedMips = true;
    texture = std::move(result);
    return true;
}

const char* ToString(EditorTextureFormat value)
{
    switch (value)
    {
    case EditorTextureFormat::BC1: return "BC1";
    case EditorTextureFormat::BC2: return "BC2";
    case EditorTextureFormat::BC3: return "BC3";
    case EditorTextureFormat::BGRA8: return "BGRA8";
    }
    return "unknown";
}

const char* ToString(EditorTextureDecodeStatus value)
{
    switch (value)
    {
    case EditorTextureDecodeStatus::Decoded: return "Decoded";
    case EditorTextureDecodeStatus::UnsupportedFormat: return "UnsupportedFormat";
    case EditorTextureDecodeStatus::Malformed: return "Malformed";
    }
    return "Unknown";
}
