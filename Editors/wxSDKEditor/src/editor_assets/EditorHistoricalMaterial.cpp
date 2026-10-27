#include "editor_assets/EditorHistoricalMaterial.h"

#include "editor_assets/EditorHistoricalTexture.h"

#include <algorithm>
#include <cmath>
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
    matrices_.clear();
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
    std::size_t blendersBegin = 0, blendersSize = 0, matricesBegin = 0, matricesSize = 0;
    bool found = false;
    while (top.Remaining() > 0)
    {
        std::uint32_t id = 0, chunkSize = 0;
        if (!top.U32(id) || !top.U32(chunkSize) || chunkSize > top.Remaining())
            return Fail("Shader library chunk table is truncated.", reason);
        if (id == 2) { blendersBegin = top.Position(); blendersSize = chunkSize; found = true; }
        if (id == 1) { matricesBegin = top.Position(); matricesSize = chunkSize; }
        top.Skip(chunkSize);
    }
    if (!found) return Fail("Shader library has no blender chunk.", reason);
    // Chunk 1: CMatrix records (name, mode, tcm, 5 WaveForms of 20 bytes).
    std::unordered_map<std::string, EditorHistoricalMatrix> matrices;
    ByteCursor matrixList(data + matricesBegin, matricesSize);
    while (matrixList.Remaining() > 0)
    {
        std::string matrixName;
        EditorHistoricalMatrix matrix;
        if (!matrixList.CString(matrixName, 256) || !matrixList.U32(matrix.mode) ||
            !matrixList.U32(matrix.tcm))
            return Fail("Shader matrix record is truncated.", reason);
        for (EditorHistoricalWaveform* wave : {&matrix.scaleU, &matrix.scaleV, &matrix.rotate,
                 &matrix.scrollU, &matrix.scrollV})
        {
            if (!matrixList.U32(wave->function)) return Fail("Shader matrix record is truncated.", reason);
            for (float& argument : wave->arguments)
            {
                std::uint32_t bits = 0;
                if (!matrixList.U32(bits)) return Fail("Shader matrix record is truncated.", reason);
                std::memcpy(&argument, &bits, sizeof(argument));
            }
        }
        if (matrices.size() >= limits.maximumBlenders)
            return Fail("Shader library exceeds the matrix limit.", reason);
        matrices[Lower(matrixName)] = matrix;
    }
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
        std::string section;
        while (properties.Remaining() > 0)
        {
            std::uint32_t type = 0;
            std::string propertyName;
            if (!properties.U32(type) || !properties.CString(propertyName, 256))
            { blender.propertiesComplete = false; break; }
            bool ok = true;
            switch (type)
            {
            case Marker: section = propertyName; break;
            case Texture:
            {
                // Stage binding: "Name" then "Transform" after a section marker.
                std::string value;
                ok = properties.FixedString(value, 64);
                if (ok && propertyName == "Name")
                    blender.textures.push_back({section, value, {}});
                break;
            }
            case Matrix:
            {
                std::string value;
                ok = properties.FixedString(value, 64);
                if (ok && propertyName == "Transform" && !blender.textures.empty() &&
                    blender.textures.back().section == section)
                    blender.textures.back().transform = value;
                break;
            }
            case Constant:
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
                if (ok && propertyName == "Texture clamp") blender.textureClamp = value != 0;
                if (ok && propertyName == "Z-test") blender.zTest = value != 0;
                if (ok && propertyName == "Z-write") blender.zWrite = value != 0;
                if (ok && propertyName == "Lighting") blender.lighting = value != 0;
                break;
            }
            case Token:
            {
                std::uint32_t selected = 0, count = 0;
                ok = properties.U32(selected) && properties.U32(count) &&
                    count <= 4096 && properties.Skip(static_cast<std::size_t>(count) * 68);
                if (ok && propertyName == "Blending")
                    blender.blendToken = static_cast<int>((std::min)(selected, 4096u));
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
    matrices_ = std::move(matrices);
    loaded_ = true;
    if (reason) reason->clear();
    return true;
}

const EditorHistoricalMatrix* EditorHistoricalShaderLibrary::FindMatrix(
    std::string_view name) const
{
    const auto found = matrices_.find(Lower(name));
    return found == matrices_.end() ? nullptr : &found->second;
}

float EditorHistoricalWaveform::Evaluate(float time) const
{
    // xr_3da/WaveForm.h: arg0 + arg1 * func(frac((time + arg2) * arg3)).
    constexpr float Pi = 3.14159265358979f;
    const float x = (time + arguments[2]) * arguments[3];
    const float t = x - std::floor(x);
    float value = 0.0f;
    switch (function)
    {
    case 1: value = std::sin(t * 2.0f * Pi); break;
    case 2: value = std::asin(std::sin((t - 0.25f) * 2.0f * Pi)) / (Pi / 2.0f); break;
    case 3: { const float c = std::cos(t * Pi); value = c == 0.0f ? 0.0f : (c > 0 ? 1.0f : -1.0f); break; }
    case 4: value = std::atan(std::tan((t + 0.5f) * Pi)) / (Pi / 2.0f); break;
    case 5: value = -std::atan(std::tan((t + 0.5f) * Pi)) / (Pi / 2.0f); break;
    default: break;
    }
    return arguments[0] + arguments[1] * value;
}

const EditorHistoricalBlender* EditorHistoricalShaderLibrary::Find(
    std::string_view shaderName) const
{
    const auto found = blenders_.find(Lower(shaderName));
    return found == blenders_.end() ? nullptr : &found->second;
}

bool EditorHistoricalCompilerShaderLibrary::Load(const std::filesystem::path& file,
    std::string* reason)
{
    Clear();
    std::error_code error;
    const auto bytes = std::filesystem::file_size(file, error);
    if (error) return Fail("Compiler shader library is not readable.", reason);
    // Shader_xrLC_LIB never holds more than a few hundred records.
    if (bytes > 4096 * RecordBytes) return Fail("Compiler shader library exceeds the size limit.", reason);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(bytes));
    std::ifstream stream(file, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
        return Fail("Compiler shader library could not be read.", reason);
    return Parse(data.data(), data.size(), reason);
}

bool EditorHistoricalCompilerShaderLibrary::Parse(const std::uint8_t* data, std::size_t size,
    std::string* reason)
{
    Clear();
    // Shader_xrLC_LIB::Load: R_ASSERT(length == count * sizeof(Shader_xrLC)).
    if (size == 0 || size % RecordBytes != 0)
        return Fail("Compiler shader library is not a whole number of records.", reason);
    std::vector<EditorCompilerShader> shaders;
    for (std::size_t offset = 0; offset < size; offset += RecordBytes)
    {
        const std::uint8_t* record = data + offset;
        const void* end = std::memchr(record, 0, 128);
        if (!end) return Fail("Compiler shader name is not terminated.", reason);
        EditorCompilerShader shader;
        shader.name.assign(reinterpret_cast<const char*>(record),
            static_cast<const std::uint8_t*>(end) - record);
        std::memcpy(&shader.flags, record + 128, 4);
        shaders.push_back(std::move(shader));
    }
    shaders_ = std::move(shaders);
    for (std::size_t i = 0; i < shaders_.size(); ++i)
        byName_.emplace(Lower(shaders_[i].name), i);  // the first of a name wins, as Get()
    loaded_ = true;
    if (reason) reason->clear();
    return true;
}

void EditorHistoricalCompilerShaderLibrary::Clear()
{
    shaders_.clear();
    byName_.clear();
    loaded_ = false;
}

const EditorCompilerShader* EditorHistoricalCompilerShaderLibrary::Find(std::string_view name) const
{
    const auto found = byName_.find(Lower(name));
    return found == byName_.end() ? nullptr : &shaders_[found->second];
}

std::string DescribeEditorCompilerShaderFlags(std::uint32_t flags)
{
    static const char* const names[] = {"Collision", "Rendering", "OptimizeUV",
        "LIGHT_Vertex", "LIGHT_CastShadow", "LIGHT_Sharp"};
    std::string text;
    for (std::size_t bit = 0; bit < 6; ++bit)
        if (flags & (1u << bit)) text += (text.empty() ? "" : ", ") + std::string(names[bit]);
    return text.empty() ? std::string("none") : text;
}

namespace
{
// Stage transform at time 0.  CMatrix::Calculate (xr_3da/SH_Matrix.cpp)
// builds T(+0.5), multiplies rotation, scale and scroll after it and T(-0.5)
// before it; mul_43 composes so that a scale-only matrix is uv * (sU, sV).
// Rotation and scroll are multiplied by time and vanish at t = 0.
struct StageTransform
{
    float u = 1.0f, v = 1.0f;
    bool animated = false;
    bool modelled = true;
};

StageTransform EvaluateStageTransform(const EditorHistoricalShaderLibrary& library,
    const std::string& name)
{
    StageTransform result;
    if (name.empty() || name == "$null") return result;
    const EditorHistoricalMatrix* matrix = name[0] == '$' ? nullptr : library.FindMatrix(name);
    if (!matrix || matrix->mode != EditorHistoricalMatrix::Tcm)
    {
        result.modelled = false;  // per-object, programmable or reflection coordinates
        return result;
    }
    if (matrix->tcm & 1u)
    {
        result.u = matrix->scaleU.Evaluate(0.0f);
        result.v = matrix->scaleV.Evaluate(0.0f);
        result.animated = !matrix->scaleU.Constant() || !matrix->scaleV.Constant();
    }
    if (matrix->tcm & (2u | 4u)) result.animated = true;
    return result;
}

void Note(EditorHistoricalMaterial& material, EditorMaterialFidelity fidelity,
    const std::string& note)
{
    if (static_cast<int>(fidelity) > static_cast<int>(material.fidelity))
        material.fidelity = fidelity;
    if (!material.fidelityNote.empty()) material.fidelityNote += " ";
    material.fidelityNote += note;
}

const EditorHistoricalTextureBinding* Binding(const EditorHistoricalBlender& blender,
    std::size_t index)
{
    return index < blender.textures.size() ? &blender.textures[index] : nullptr;
}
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
    const EditorHistoricalBlender* blender = shaderLibrary && shaderLibrary->IsLoaded() ?
        shaderLibrary->Find(surface.shader) : nullptr;

    // Base stage: "$base0" is the surface texture, "$null" leaves only the
    // diffuse color, any other name is the blender's own texture
    // (CBlender_Compile::Stage_Texture / ParseName).
    if (const EditorHistoricalTextureBinding* base = blender ? Binding(*blender, 0) : nullptr)
    {
        if (base->texture == "$null") material.whiteBase = true;
        else if (base->texture.rfind("$base", 0) == 0)
        {
            if (base->texture != "$base0")
                Note(material, EditorMaterialFidelity::Approximate,
                    "Base stage names " + base->texture + "; the surface's single texture is used.");
        }
        else if (!base->texture.empty() && base->texture[0] != '$')
        {
            material.textureReference = base->texture;
            material.textureFromBlender = true;
        }
        const StageTransform transform = EvaluateStageTransform(*shaderLibrary, base->transform);
        material.baseScaleU = transform.u;
        material.baseScaleV = transform.v;
        if (transform.animated)
            Note(material, EditorMaterialFidelity::Approximate,
                "Animated base texture transform " + base->transform + " is shown at time 0.");
        if (!transform.modelled)
            Note(material, EditorMaterialFidelity::Approximate,
                "Base texture transform " + base->transform + " is not modelled; surface UVs are used.");
    }
    std::string reason;
    if (!material.whiteBase)
    {
        if (material.textureReference.empty())
        {
            material.status = EditorMaterialStatus::MissingTexture;
            material.diagnostic = "Surface has no texture reference.";
        }
        else if (!NormalizeEditorTextureReference(material.textureReference,
            material.textureId, &reason))
        {
            material.status = EditorMaterialStatus::InvalidTexture;
            material.diagnostic = reason;
        }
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

    // Editor compile paths (C.bEditor), Editors/ECore/Engine/Blenders.
    const std::string& cls = blender->classId;
    const int blenderReference = blender->alphaReference < 0 ? 32 : blender->alphaReference;
    int reference = 0;
    std::string unsupported;
    if (cls == "LM" || cls == "V" || cls == "BmmD")
    {
        // CBlender_default, CBlender_Vertex, CBlender_B: ZB(TRUE,TRUE),
        // Blend_SET, lit, texture MODULATE diffuse.
    }
    else if (cls == "BmmDold")
    {
        // CBlender_BmmD: base MODULATE diffuse, then the detail map MODULATE2X.
        const EditorHistoricalTextureBinding* detail = Binding(*blender, 1);
        if (detail && !detail->texture.empty() && detail->texture != "$null" &&
            detail->texture[0] != '$')
        {
            material.detailReference = detail->texture;
            if (!NormalizeEditorTextureReference(detail->texture, material.detailTextureId))
                Note(material, EditorMaterialFidelity::Partial,
                    "Detail map reference " + detail->texture + " is invalid.");
            const StageTransform transform = EvaluateStageTransform(*shaderLibrary, detail->transform);
            material.detailScaleU = transform.u;
            material.detailScaleV = transform.v;
            if (transform.animated || !transform.modelled)
                Note(material, EditorMaterialFidelity::Approximate,
                    "Detail transform " + detail->transform + " is shown at time 0 without animation.");
        }
    }
    else if (cls == "LM_AREF" || cls == "V_AREF")
    {
        // Blend(TRUE, SRCALPHA/INVSRCALPHA or ONE/ZERO, alpha test aref):
        // alpha test is enabled even at reference 0; depth writes stay on.
        material.alphaTest = true;
        reference = blenderReference;
        if (blender->alphaBlend) material.blendOp = EditorMaterialBlendOp::Alpha;
    }
    else if (cls == "D_TREE" || cls == "D_STILL")
    {
        // CBlender_Tree / CBlender_Detail_Still: alpha test at 200.
        material.alphaTest = true;
        reference = 200;
        if (blender->alphaBlend) material.blendOp = EditorMaterialBlendOp::Alpha;
    }
    else if (cls == "MODEL")
    {
        // Blend_BLEND(TRUE, aref) with "Use alpha-channel", else Blend_SET.
        if (blender->alphaBlend)
        {
            material.blendOp = EditorMaterialBlendOp::Alpha;
            material.alphaTest = true;
            reference = blenderReference;
        }
    }
    else if (cls == "MODELEbB" || cls == "LmEbB")
    {
        // Env map in stage 1, base BLENDTEXTUREALPHA over it, then diffuse.
        // MODELEbB with Alpha-Blend: ZB(TRUE,FALSE) + Blend_BLEND; LmEbB's
        // editor path is always Blend_SET.
        if (cls == "MODELEbB" && blender->alphaBlend)
        {
            material.blendOp = EditorMaterialBlendOp::Alpha;
            material.depthWrite = false;
        }
        Note(material, EditorMaterialFidelity::Partial,
            "Environment-map stage is not rendered; the base texture is shown without its reflection blend.");
    }
    else if (cls == "S_SET")
    {
        // CBlender_Screen_SET: one stage, the "Blending" token selects the pass.
        material.depthTest = blender->zTest;
        material.depthWrite = blender->zWrite;
        material.lit = blender->lighting;
        material.clampAddress = blender->textureClamp;
        switch (blender->blendToken)
        {
        case 0: break;                                                 // SET
        case 1: material.blendOp = EditorMaterialBlendOp::Alpha;       // BLEND
            material.alphaTest = true; reference = blenderReference; break;
        case 2: material.blendOp = EditorMaterialBlendOp::Additive; break;       // ADD
        case 3: material.blendOp = EditorMaterialBlendOp::Multiply; break;       // MUL
        case 4: material.blendOp = EditorMaterialBlendOp::Multiply2x; break;     // MUL_2X
        case 5: material.blendOp = EditorMaterialBlendOp::AlphaAdditive;         // ALPHA-ADD
            material.alphaTest = true; reference = blenderReference; break;
        case 7: material.colorScale = 2.0f; break;                               // SET (2r)
        case 8: material.blendOp = EditorMaterialBlendOp::Alpha;                 // BLEND (2r)
            material.alphaTest = true; reference = blenderReference;
            material.colorScale = 2.0f; break;
        case 9: material.blendOp = EditorMaterialBlendOp::Alpha;                 // BLEND (4r)
            material.alphaTest = true; reference = blenderReference;
            material.colorScale = 4.0f; break;
        case 6:
            unsupported = "S_SET mode MUL_2X (B^D) blends a second stage by diffuse alpha; not modelled.";
            break;
        default:
            unsupported = "S_SET blender has no Blending selection.";
            break;
        }
    }
    else if (cls == "LmBmmD")
        unsupported = "Blender class LmBmmD is not created by the build-1935 editor (Blender_Palette.cpp).";
    else if (cls == "LaEmB")
        unsupported = "Blender class LaEmB adds diffuse to the texture and multiplies a second texture; not modelled.";
    else
        unsupported = "Blender class '" + cls + "' has no supported editor interpretation.";

    if (!unsupported.empty())
    {
        material.alphaMode = EditorMaterialAlphaMode::Unsupported;
        material.fidelity = EditorMaterialFidelity::Unsupported;
        material.fidelityNote = unsupported;
        material.castsShadow = false;
        if (material.status == EditorMaterialStatus::Resolved)
        {
            material.status = EditorMaterialStatus::UnsupportedBlender;
            material.diagnostic = unsupported;
        }
        return material;
    }
    reference = (std::clamp)(reference, 0, 255);
    material.alphaReferenceValue = reference;
    material.alphaReference = static_cast<float>(reference) / 255.0f;
    if (material.blendOp == EditorMaterialBlendOp::None)
        material.alphaMode = material.alphaTest ? EditorMaterialAlphaMode::AlphaTest :
            EditorMaterialAlphaMode::Opaque;
    else if (material.blendOp == EditorMaterialBlendOp::Alpha && material.alphaTest &&
        reference >= EditorCutoutBlendReference && material.depthWrite)
    {
        material.alphaMode = EditorMaterialAlphaMode::AlphaTestBlend;
        Note(material, EditorMaterialFidelity::Approximate,
            "Drawn as a cutout: texels surviving the alpha test are not blended.");
    }
    else material.alphaMode = EditorMaterialAlphaMode::Blend;
    material.castsShadow = material.alphaMode != EditorMaterialAlphaMode::Blend;
    return material;
}

EditorHistoricalMaterial EditorHomOccluderMaterial(EditorHistoricalMaterial material)
{
    EditorHistoricalMaterial wire;
    wire.surfaceName = std::move(material.surfaceName);
    wire.shader = std::move(material.shader);
    wire.blenderClass = "E_WIRE";  // B_EDITOR_WIRE, as serialized in shaders.xr
    wire.whiteBase = true;
    wire.twoSided = material.twoSided;
    wire.lit = false;
    // Not level geometry: no light-map shadows in the game, none here.
    wire.castsShadow = false;
    wire.homOccluder = true;
    wire.compilerShaderKnown = material.compilerShaderKnown;
    wire.compilerShaderFlags = material.compilerShaderFlags;
    wire.gameInvisible = true;  // level.hom only
    wire.fidelityNote = "HOM occluder: drawn with editor\\wire (unlit white, black edges); "
        "the surface shader is not used and the game does not draw the object.";
    return wire;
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

const char* ToString(EditorMaterialBlendOp value)
{
    switch (value)
    {
    case EditorMaterialBlendOp::None: return "None";
    case EditorMaterialBlendOp::Alpha: return "SrcAlpha/InvSrcAlpha";
    case EditorMaterialBlendOp::Additive: return "One/One";
    case EditorMaterialBlendOp::AlphaAdditive: return "SrcAlpha/One";
    case EditorMaterialBlendOp::Multiply: return "DestColor/Zero";
    case EditorMaterialBlendOp::Multiply2x: return "DestColor/SrcColor";
    }
    return "Unknown";
}

const char* ToString(EditorMaterialFidelity value)
{
    switch (value)
    {
    case EditorMaterialFidelity::Exact: return "Exact";
    case EditorMaterialFidelity::Approximate: return "Approximate";
    case EditorMaterialFidelity::Partial: return "Partial";
    case EditorMaterialFidelity::Unsupported: return "Unsupported";
    }
    return "Unknown";
}
