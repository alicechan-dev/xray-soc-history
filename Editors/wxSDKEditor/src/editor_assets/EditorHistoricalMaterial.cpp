#include "editor_assets/EditorHistoricalMaterial.h"

#include "editor_assets/EditorHistoricalTexture.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace
{
bool Fail(const char* message, std::string* reason)
{
    if (reason) *reason = message;
    return false;
}

class ByteCursor
{
public:
    ByteCursor(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}
    std::size_t Remaining() const { return size_ - position_; }
    std::size_t Position() const { return position_; }
    bool Seek(std::size_t position)
    { if (position > size_) return false; position_ = position; return true; }
    bool U8(std::uint8_t& value)
    { if (Remaining() < 1) return false; value = data_[position_++]; return true; }
    bool U16(std::uint16_t& value)
    {
        if (Remaining() < 2) return false;
        value = static_cast<std::uint16_t>(data_[position_] | (data_[position_ + 1] << 8));
        position_ += 2;
        return true;
    }
    bool U32(std::uint32_t& value)
    {
        if (Remaining() < 4) return false;
        value = static_cast<std::uint32_t>(data_[position_]) |
            (static_cast<std::uint32_t>(data_[position_ + 1]) << 8) |
            (static_cast<std::uint32_t>(data_[position_ + 2]) << 16) |
            (static_cast<std::uint32_t>(data_[position_ + 3]) << 24);
        position_ += 4;
        return true;
    }
    bool S32(std::int32_t& value)
    {
        std::uint32_t bits = 0;
        if (!U32(bits)) return false;
        std::memcpy(&value, &bits, sizeof(value));
        return true;
    }
    bool Skip(std::size_t bytes)
    { if (Remaining() < bytes) return false; position_ += bytes; return true; }
    bool CString(std::string& value, std::size_t maximum)
    {
        value.clear();
        while (position_ < size_)
        {
            const char ch = static_cast<char>(data_[position_++]);
            if (ch == 0) return true;
            if (value.size() >= maximum) return false;
            value.push_back(ch);
        }
        return false;
    }
    // Fixed-size string field (string64 etc.), zero-terminated inside.
    bool FixedString(std::string& value, std::size_t bytes)
    {
        if (Remaining() < bytes) return false;
        const auto* begin = reinterpret_cast<const char*>(data_ + position_);
        value.assign(begin, strnlen(begin, bytes));
        position_ += bytes;
        return true;
    }

private:
    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t position_ = 0;
};

std::string Lower(std::string_view value)
{
    std::string result(value);
    for (char& ch : result)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return result;
}

// Property record identifiers from Editors/ECore/Engine/Properties.h.
enum PropertyId : std::uint32_t
{
    Marker = 0, Matrix = 1, Constant = 2, Texture = 3, Integer = 4,
    Float = 5, Bool = 6, Token = 7, ClassIds = 8
};
}

bool ParseEditorHistoricalSurfaces(const std::uint8_t* data, std::size_t size,
    std::uint32_t chunkId, std::vector<EditorHistoricalSurface>& surfaces,
    std::string* reason, const EditorHistoricalSurfaceLimits& limits)
{
    if (chunkId != EditorHistoricalSurfacesChunk &&
        chunkId != EditorHistoricalSurfaces2Chunk &&
        chunkId != EditorHistoricalSurfaces3Chunk)
        return Fail("Chunk is not a surface chunk.", reason);
    ByteCursor cursor(data, size);
    std::uint32_t count = 0;
    if (!cursor.U32(count) || count > limits.maximumSurfaces)
        return Fail("Surface count is absent or exceeds the limit.", reason);
    std::vector<EditorHistoricalSurface> result;
    result.reserve(count);
    const std::size_t maximum = limits.maximumStringBytes;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        EditorHistoricalSurface surface;
        surface.sourceChunk = chunkId;
        if (chunkId == EditorHistoricalSurfacesChunk)
        {
            // EOBJ_CHUNK_SURFACES: name, shader, u8 two-sided, fvf, tc count,
            // texture, vmap; xrLC shader defaults to "default".
            std::uint8_t twoSided = 0;
            if (!cursor.CString(surface.name, maximum) ||
                !cursor.CString(surface.shader, maximum) ||
                !cursor.U8(twoSided) || !cursor.U32(surface.fvf) ||
                !cursor.U32(surface.textureCoordinateSets) ||
                !cursor.CString(surface.texture, maximum) ||
                !cursor.CString(surface.vmap, maximum))
                return Fail("Legacy surface record is truncated.", reason);
            surface.flags = twoSided ? 1u : 0u;
            surface.compilerShader = "default";
        }
        else
        {
            if (!cursor.CString(surface.name, maximum) ||
                !cursor.CString(surface.shader, maximum) ||
                !cursor.CString(surface.compilerShader, maximum) ||
                (chunkId == EditorHistoricalSurfaces3Chunk &&
                    !cursor.CString(surface.gameMaterial, maximum)) ||
                !cursor.CString(surface.texture, maximum) ||
                !cursor.CString(surface.vmap, maximum) ||
                !cursor.U32(surface.flags) || !cursor.U32(surface.fvf) ||
                !cursor.U32(surface.textureCoordinateSets))
                return Fail("Surface record is truncated.", reason);
        }
        if (surface.textureCoordinateSets < 1)
            return Fail("Surface declares no texture-coordinate set.", reason);
        result.push_back(std::move(surface));
    }
    if (cursor.Remaining() != 0)
        return Fail("Surface chunk has unexplained trailing bytes.", reason);
    surfaces = std::move(result);
    return true;
}

void EditorHistoricalShaderLibrary::Clear()
{
    blenders_.clear();
    loaded_ = false;
    ++generation_;
}

bool EditorHistoricalShaderLibrary::Load(const std::filesystem::path& file,
    std::string* reason, const EditorHistoricalShaderLibraryLimits& limits)
{
    Clear();
    std::error_code error;
    const auto bytes = std::filesystem::file_size(file, error);
    if (error) return Fail("Shader library is not readable.", reason);
    if (bytes > limits.maximumFileBytes) return Fail("Shader library exceeds the size limit.", reason);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(bytes));
    std::ifstream stream(file, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
        return Fail("Shader library could not be read.", reason);
    return Parse(data.data(), data.size(), reason, limits);
}

bool EditorHistoricalShaderLibrary::Parse(const std::uint8_t* data, std::size_t size,
    std::string* reason, const EditorHistoricalShaderLibraryLimits& limits)
{
    Clear();
    if (size >= 8 && std::memcmp(data, "shENGINE", 8) == 0)
        return Fail("Compressed shader libraries are not supported.", reason);
    // Top level: chunks 0 (constants), 1 (matrices), 2 (blenders), ...
    ByteCursor top(data, size);
    std::size_t blendersBegin = 0, blendersSize = 0;
    bool found = false;
    while (top.Remaining() > 0)
    {
        std::uint32_t id = 0, chunkSize = 0;
        if (!top.U32(id) || !top.U32(chunkSize) || chunkSize > top.Remaining())
            return Fail("Shader library chunk table is truncated.", reason);
        if (id == 2) { blendersBegin = top.Position(); blendersSize = chunkSize; found = true; }
        top.Skip(chunkSize);
    }
    if (!found) return Fail("Shader library has no blender chunk.", reason);
    ByteCursor list(data + blendersBegin, blendersSize);
    std::unordered_map<std::string, EditorHistoricalBlender> result;
    while (list.Remaining() > 0)
    {
        std::uint32_t id = 0, chunkSize = 0;
        if (!list.U32(id) || !list.U32(chunkSize) || chunkSize > list.Remaining())
            return Fail("Blender chunk is truncated.", reason);
        const std::uint8_t* blenderData = data + blendersBegin + list.Position();
        list.Skip(chunkSize);
        if (result.size() >= limits.maximumBlenders)
            return Fail("Shader library exceeds the blender limit.", reason);
        // CBlender_DESC: CLASS_ID (8, characters stored reversed), cName[128],
        // cComputer[32], cTime (u32), version (u16), padded to 176 bytes.
        constexpr std::size_t DescBytes = 176;
        if (chunkSize < DescBytes) return Fail("Blender description is truncated.", reason);
        EditorHistoricalBlender blender;
        for (int i = 7; i >= 0; --i) blender.classId.push_back(static_cast<char>(blenderData[i]));
        while (!blender.classId.empty() && blender.classId.back() == ' ') blender.classId.pop_back();
        blender.name.assign(reinterpret_cast<const char*>(blenderData + 8),
            strnlen(reinterpret_cast<const char*>(blenderData + 8), 128));
        blender.version = static_cast<std::uint16_t>(blenderData[172] | (blenderData[173] << 8));
        ByteCursor properties(blenderData, chunkSize);
        properties.Seek(DescBytes);
        blender.propertiesComplete = true;
        while (properties.Remaining() > 0)
        {
            std::uint32_t type = 0;
            std::string propertyName;
            if (!properties.U32(type) || !properties.CString(propertyName, 256))
            { blender.propertiesComplete = false; break; }
            bool ok = true;
            switch (type)
            {
            case Marker: break;
            case Matrix: case Constant: case Texture:
            { std::string ignored; ok = properties.FixedString(ignored, 64); break; }
            case Integer:
            {
                std::int32_t value = 0, minimum = 0, maximum = 0;
                ok = properties.S32(value) && properties.S32(minimum) && properties.S32(maximum);
                if (ok && propertyName == "Alpha ref") blender.alphaReference = value;
                break;
            }
            case Float: ok = properties.Skip(12); break;
            case Bool:
            {
                std::int32_t value = 0;
                ok = properties.S32(value);
                if (ok && (propertyName == "Alpha-blend" || propertyName == "Alpha-Blend" ||
                        propertyName == "Use alpha-channel"))
                { blender.alphaBlend = value != 0; blender.alphaBlendPresent = true; }
                if (ok && propertyName == "Strict sorting") blender.strictSorting = value != 0;
                break;
            }
            case Token:
            {
                std::uint32_t selected = 0, count = 0;
                ok = properties.U32(selected) && properties.U32(count) &&
                    count <= 4096 && properties.Skip(static_cast<std::size_t>(count) * 68);
                break;
            }
            default: ok = false; break;
            }
            if (!ok) { blender.propertiesComplete = false; break; }
        }
        const std::string key = Lower(blender.name);
        if (!key.empty()) result[key] = std::move(blender);
    }
    blenders_ = std::move(result);
    loaded_ = true;
    if (reason) reason->clear();
    return true;
}

const EditorHistoricalBlender* EditorHistoricalShaderLibrary::Find(
    std::string_view shaderName) const
{
    const auto found = blenders_.find(Lower(shaderName));
    return found == blenders_.end() ? nullptr : &found->second;
}

EditorHistoricalMaterial ResolveEditorHistoricalMaterial(
    const EditorHistoricalSurface& surface,
    const EditorHistoricalShaderLibrary* shaderLibrary)
{
    EditorHistoricalMaterial material;
    material.surfaceName = surface.name;
    material.shader = surface.shader;
    material.textureReference = surface.texture;
    material.twoSided = surface.TwoSided();
    std::string reason;
    if (surface.texture.empty())
    {
        material.status = EditorMaterialStatus::MissingTexture;
        material.diagnostic = "Surface has no texture reference.";
    }
    else if (!NormalizeEditorTextureReference(surface.texture, material.textureId, &reason))
    {
        material.status = EditorMaterialStatus::InvalidTexture;
        material.diagnostic = reason;
    }
    if (!shaderLibrary || !shaderLibrary->IsLoaded())
    {
        if (material.status == EditorMaterialStatus::Resolved)
        {
            material.status = EditorMaterialStatus::NoShaderLibrary;
            material.diagnostic = "shaders.xr is not loaded; alpha behaviour is unknown.";
        }
        return material;
    }
    const EditorHistoricalBlender* blender = shaderLibrary->Find(surface.shader);
    if (!blender)
    {
        if (material.status == EditorMaterialStatus::Resolved)
        {
            material.status = EditorMaterialStatus::UnknownShader;
            material.diagnostic = "Engine shader is absent from shaders.xr.";
        }
        return material;
    }
    material.blenderClass = blender->classId;
    // Editor compile paths (C.bEditor) in xr_3da/xrRender_R1/Blender_*.cpp.
    const std::string& cls = blender->classId;
    int reference = 0;
    bool blend = false;
    bool supported = true;
    if (cls == "LM" || cls == "V" || cls == "BmmD" || cls == "BmmDold" ||
        cls == "LmBmmD" || cls == "LmEbB" || cls == "LaEmB")
    { reference = 0; blend = false; }
    else if (cls == "LM_AREF" || cls == "V_AREF")
    { reference = blender->alphaReference < 0 ? 32 : blender->alphaReference; blend = blender->alphaBlend; }
    else if (cls == "D_TREE" || cls == "D_STILL")
    { reference = 200; blend = blender->alphaBlend; }
    else if (cls == "MODEL")
    {
        blend = blender->alphaBlend;
        reference = blend ? (blender->alphaReference < 0 ? 32 : blender->alphaReference) : 0;
    }
    else if (cls == "MODELEbB")
    { reference = 0; blend = blender->alphaBlend; }
    else supported = false;
    if (!supported)
    {
        material.alphaMode = EditorMaterialAlphaMode::Unsupported;
        if (material.status == EditorMaterialStatus::Resolved)
        {
            material.status = EditorMaterialStatus::UnsupportedBlender;
            material.diagnostic = "Blender class '" + cls + "' has no supported editor interpretation.";
        }
        return material;
    }
    reference = (std::clamp)(reference, 0, 255);
    material.alphaReference = static_cast<float>(reference) / 255.0f;
    if (blend) material.alphaMode = reference > 0 ? EditorMaterialAlphaMode::AlphaTestBlend :
        EditorMaterialAlphaMode::Blend;
    else material.alphaMode = reference > 0 ? EditorMaterialAlphaMode::AlphaTest :
        EditorMaterialAlphaMode::Opaque;
    return material;
}

const char* ToString(EditorMaterialAlphaMode value)
{
    switch (value)
    {
    case EditorMaterialAlphaMode::Opaque: return "Opaque";
    case EditorMaterialAlphaMode::AlphaTest: return "AlphaTest";
    case EditorMaterialAlphaMode::AlphaTestBlend: return "AlphaTestBlend";
    case EditorMaterialAlphaMode::Blend: return "Blend";
    case EditorMaterialAlphaMode::Unsupported: return "Unsupported";
    }
    return "Unknown";
}

const char* ToString(EditorMaterialStatus value)
{
    switch (value)
    {
    case EditorMaterialStatus::Resolved: return "Resolved";
    case EditorMaterialStatus::NoShaderLibrary: return "NoShaderLibrary";
    case EditorMaterialStatus::UnknownShader: return "UnknownShader";
    case EditorMaterialStatus::UnsupportedBlender: return "UnsupportedBlender";
    case EditorMaterialStatus::MissingTexture: return "MissingTexture";
    case EditorMaterialStatus::InvalidTexture: return "InvalidTexture";
    }
    return "Unknown";
}
