#include "editor_assets/EditorCompiledLevel.h"

#include "editor_assets/EditorOgfModel.h"
#include "editor_scene/EditorSceneCompression.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace
{
constexpr std::uint32_t CompressedChunk = 0x80000000u;
// fsL_Chunks (xr_3da\xrLevel.h).
constexpr std::uint32_t LevelHeader = 1, LevelShaders = 2, LevelVisuals = 3, LevelSectors = 8,
    LevelIndexBuffers = 9,
    LevelVertexBuffers = 10;
// OGF_Chuncks (xr_3da\Fmesh.h).
constexpr std::uint32_t OgfHeader = 1, OgfProgressiveLods = 6, OgfVertexContainer = 7,
    OgfIndexContainer = 8, OgfChildLinks = 10, OgfTreeDefinition = 12;
// fsESectorChunks (xr_3da\xrLevel.h).
constexpr std::uint32_t SectorRoot = 2;
// D3DDECLTYPE / D3DDECLUSAGE.
constexpr std::uint8_t DeclFloat2 = 1, DeclFloat3 = 2, DeclColor = 4, DeclShort2 = 6, DeclShort4 = 7,
    DeclUnused = 17;
constexpr std::uint8_t UsagePosition = 0, UsageNormal = 3, UsageTexcoord = 5;
constexpr float TreeUvScale = 1.0f / 2048.0f;  // 1 / (32768 / FTreeVisual_tile)

struct Chunk
{
    std::uint32_t id = 0;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
};

bool Fail(std::string* reason, const std::string& message)
{
    if (reason) *reason = message;
    return false;
}

bool ReadChunks(const std::uint8_t* data, std::size_t size, std::vector<Chunk>& chunks)
{
    chunks.clear();
    std::size_t at = 0;
    while (at < size)
    {
        if (size - at < 8) return false;
        Chunk chunk;
        std::uint32_t chunkSize = 0;
        std::memcpy(&chunk.id, data + at, 4);
        std::memcpy(&chunkSize, data + at + 4, 4);
        if (chunkSize > size - at - 8) return false;
        chunk.data = data + at + 8;
        chunk.size = chunkSize;
        chunks.push_back(chunk);
        at += 8 + static_cast<std::size_t>(chunkSize);
    }
    return true;
}

const Chunk* Find(const std::vector<Chunk>& chunks, std::uint32_t id)
{
    for (const Chunk& chunk : chunks)
        if (chunk.id == id) return &chunk;
    return nullptr;
}

std::uint32_t U32(const std::uint8_t* data)
{
    std::uint32_t value = 0;
    std::memcpy(&value, data, 4);
    return value;
}

float F32(const std::uint8_t* data)
{
    float value = 0.0f;
    std::memcpy(&value, data, 4);
    return value;
}

std::int16_t S16(const std::uint8_t* data)
{
    std::int16_t value = 0;
    std::memcpy(&value, data, 2);
    return value;
}

std::size_t DeclarationTypeBytes(std::uint8_t type)
{
    static const std::size_t sizes[] = {4, 8, 12, 16, 4, 4, 4, 8, 4, 4, 8, 4, 8, 4, 4, 4, 8};
    return type < 17 ? sizes[type] : 0;
}

struct Element
{
    bool present = false;
    std::uint8_t type = 0;
    std::size_t offset = 0;
};

bool ParseShaders(const Chunk& chunk, std::vector<std::string>& shaders)
{
    if (chunk.size < 4) return false;
    const std::uint32_t count = U32(chunk.data);
    std::size_t at = 4;
    shaders.clear();
    shaders.reserve(std::min<std::size_t>(count, 65536));
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const void* end = at < chunk.size ? std::memchr(chunk.data + at, 0, chunk.size - at) : nullptr;
        if (!end) return false;
        const std::size_t length = static_cast<const std::uint8_t*>(end) - (chunk.data + at);
        shaders.emplace_back(reinterpret_cast<const char*>(chunk.data + at), length);
        at += length + 1;
    }
    return true;
}

bool ParseVertexBuffers(const Chunk& chunk, EditorCompiledLevel& level)
{
    if (chunk.size < 4) return false;
    const std::uint32_t count = U32(chunk.data);
    std::size_t at = 4;
    level.vertexBuffers.assign(count, {});
    for (std::uint32_t b = 0; b < count; ++b)
    {
        Element position, normal, uv;
        std::size_t stride = 0;
        for (;;)
        {
            if (chunk.size - at < 8) return false;
            const std::uint8_t* e = chunk.data + at;
            at += 8;
            std::uint16_t stream = 0, offset = 0;
            std::memcpy(&stream, e, 2);
            std::memcpy(&offset, e + 2, 2);
            const std::uint8_t type = e[4], usage = e[6], usageIndex = e[7];
            if (stream == 0xff || type == DeclUnused) break;  // D3DDECL_END
            if (stream != 0) continue;
            stride = std::max(stride, offset + DeclarationTypeBytes(type));
            Element* target = usage == UsagePosition && usageIndex == 0 ? &position :
                usage == UsageNormal && usageIndex == 0 ? &normal :
                usage == UsageTexcoord && usageIndex == 0 ? &uv : nullptr;
            if (target) *target = {true, type, offset};
        }
        if (chunk.size - at < 4) return false;
        const std::uint32_t vertexCount = U32(chunk.data + at);
        at += 4;
        if (stride == 0 || vertexCount > (chunk.size - at) / stride) return false;
        const std::uint8_t* vertices = chunk.data + at;
        at += static_cast<std::size_t>(vertexCount) * stride;
        if (!position.present || position.type != DeclFloat3)
        {
            ++level.unsupportedBuffers;
            continue;
        }
        std::vector<EditorCompiledVertex>& buffer = level.vertexBuffers[b];
        buffer.resize(vertexCount);
        for (std::uint32_t v = 0; v < vertexCount; ++v)
        {
            const std::uint8_t* source = vertices + static_cast<std::size_t>(v) * stride;
            EditorCompiledVertex& vertex = buffer[v];
            for (int i = 0; i < 3; ++i) vertex.position[i] = F32(source + position.offset + 4 * i);
            if (normal.present && normal.type == DeclColor)
            {
                // color_rgba(x, y, z, hemi) (OGF_Face_Save.cpp u8_vec4): bytes b, g, r, a.
                const std::uint8_t* n = source + normal.offset;
                vertex.normal[0] = n[2] / 255.0f * 2.0f - 1.0f;
                vertex.normal[1] = n[1] / 255.0f * 2.0f - 1.0f;
                vertex.normal[2] = n[0] / 255.0f * 2.0f - 1.0f;
            }
            else if (normal.present && normal.type == DeclFloat3)
                for (int i = 0; i < 3; ++i) vertex.normal[i] = F32(source + normal.offset + 4 * i);
            if (uv.present && uv.type == DeclFloat2)
            {
                vertex.uv[0] = F32(source + uv.offset);
                vertex.uv[1] = F32(source + uv.offset + 4);
            }
            else if (uv.present && (uv.type == DeclShort2 || uv.type == DeclShort4))
            {
                vertex.uv[0] = S16(source + uv.offset) * TreeUvScale;
                vertex.uv[1] = S16(source + uv.offset + 2) * TreeUvScale;
            }
        }
    }
    return true;
}

bool ParseIndexBuffers(const Chunk& chunk, EditorCompiledLevel& level)
{
    if (chunk.size < 4) return false;
    const std::uint32_t count = U32(chunk.data);
    std::size_t at = 4;
    level.indexBuffers.assign(count, {});
    for (std::uint32_t b = 0; b < count; ++b)
    {
        if (chunk.size - at < 4) return false;
        const std::uint32_t indexCount = U32(chunk.data + at);
        at += 4;
        if (indexCount > (chunk.size - at) / 2) return false;
        level.indexBuffers[b].resize(indexCount);
        if (indexCount)
            std::memcpy(level.indexBuffers[b].data(), chunk.data + at, static_cast<std::size_t>(indexCount) * 2);
        at += static_cast<std::size_t>(indexCount) * 2;
    }
    return true;
}

bool RangeValid(const EditorCompiledLevel& level, const EditorCompiledLevelVisual& visual)
{
    if (visual.vertexBuffer >= level.vertexBuffers.size() ||
        visual.indexBuffer >= level.indexBuffers.size() || visual.indexCount % 3 != 0)
        return false;
    const auto& vertices = level.vertexBuffers[visual.vertexBuffer];
    const auto& indices = level.indexBuffers[visual.indexBuffer];
    if (vertices.empty() || std::uint64_t(visual.vertexBase) + visual.vertexCount > vertices.size() ||
        std::uint64_t(visual.indexBase) + visual.indexCount > indices.size())
        return false;
    for (std::uint32_t i = 0; i < visual.indexCount; ++i)
        if (indices[visual.indexBase + i] >= visual.vertexCount) return false;
    return true;
}

// `children` receives a group's OGF_CHILDREN_L links.
bool ParseVisual(const Chunk& source, EditorCompiledLevel& level, std::vector<std::uint32_t>& children)
{
    std::vector<Chunk> chunks;
    if (!ReadChunks(source.data, source.size, chunks)) return false;
    const Chunk* header = Find(chunks, OgfHeader);
    if (!header || header->size < 44) return false;
    EditorCompiledLevelVisual visual;
    visual.chunk = source.id;
    visual.type = header->data[1];
    std::memcpy(&visual.shader, header->data + 2, 2);
    const auto type = static_cast<EditorOgfModelType>(visual.type);
    if (type == EditorOgfModelType::Hierarchy || type == EditorOgfModelType::Lod)
    {
        ++level.groupVisuals;
        if (const Chunk* links = Find(chunks, OgfChildLinks); links && links->size >= 4)
        {
            const std::uint32_t count = U32(links->data);
            if (count <= (links->size - 4) / 4)
                for (std::uint32_t i = 0; i < count; ++i) children.push_back(U32(links->data + 4 + 4 * i));
        }
        return true;
    }
    if (type != EditorOgfModelType::Normal && type != EditorOgfModelType::Progressive &&
        type != EditorOgfModelType::Tree)
        return false;
    const Chunk* vertices = Find(chunks, OgfVertexContainer);
    const Chunk* indices = Find(chunks, OgfIndexContainer);
    if (!vertices || vertices->size < 12 || !indices || indices->size < 12) return false;
    visual.vertexBuffer = U32(vertices->data);
    visual.vertexBase = U32(vertices->data + 4);
    visual.vertexCount = U32(vertices->data + 8);
    visual.indexBuffer = U32(indices->data);
    visual.indexBase = U32(indices->data + 4);
    visual.indexCount = U32(indices->data + 8);
    if (type == EditorOgfModelType::Progressive)
    {
        // FProgressive::Load: 16 reserved bytes, u32 count, then {u32 offset,
        // u16 triangles, u16 vertices}; window 0 is full detail.
        if (const Chunk* lods = Find(chunks, OgfProgressiveLods))
        {
            if (lods->size < 28 || U32(lods->data + 16) == 0) return false;
            std::uint16_t triangles = 0, windowVertices = 0;
            std::memcpy(&triangles, lods->data + 24, 2);
            std::memcpy(&windowVertices, lods->data + 26, 2);
            visual.indexBase += U32(lods->data + 20);
            visual.indexCount = 3u * triangles;
            visual.vertexCount = windowVertices;
        }
    }
    if (type == EditorOgfModelType::Tree)
    {
        const Chunk* tree = Find(chunks, OgfTreeDefinition);
        if (!tree || tree->size < 64) return false;
        visual.hasTransform = true;
        for (int i = 0; i < 16; ++i) visual.transform[i] = F32(tree->data + 4 * i);
        for (float value : visual.transform)
            if (!std::isfinite(value)) return false;
    }
    if (!RangeValid(level, visual)) return false;
    level.visuals.push_back(visual);
    return true;
}

void Transform(const EditorCompiledLevelVisual& visual, const float (&in)[3], float (&out)[3], bool direction)
{
    if (!visual.hasTransform)
    {
        std::copy(in, in + 3, out);
        return;
    }
    const auto& m = visual.transform;
    for (int i = 0; i < 3; ++i)
        out[i] = in[0] * m[i] + in[1] * m[4 + i] + in[2] * m[8 + i] + (direction ? 0.0f : m[12 + i]);
}

void Transform(const std::array<float, 16>& m, const EditorGeometryPosition& p, float (&out)[3])
{
    for (int i = 0; i < 3; ++i) out[i] = p.x * m[i] + p.y * m[4 + i] + p.z * m[8 + i] + m[12 + i];
}

void Sub(const float (&a)[3], const float (&b)[3], float (&out)[3])
{
    for (int i = 0; i < 3; ++i) out[i] = a[i] - b[i];
}

void Cross(const float (&a)[3], const float (&b)[3], float (&out)[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

float Dot(const float (&a)[3], const float (&b)[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// 20 bytes per compiled triangle: a level holds millions of them and the
// editor is a 32-bit process.  Triangles are numbered in visual order.
struct CompiledTriangle
{
    float centroid[3];
    std::int8_t normal[3];  // unit normal * 127
    std::uint8_t degenerate;
    std::uint16_t texture;  // TextureIds index
};

constexpr std::uint16_t NoTexture = 0xffff;

// Lower-case texture names, numbered: the same-texture rule compares numbers.
class TextureIds
{
public:
    std::uint16_t Find(const std::string& texture) const
    {
        const auto found = ids_.find(Lower(texture));
        return found == ids_.end() ? NoTexture : found->second;
    }
    std::uint16_t Add(const std::string& texture)
    {
        if (texture.empty() || ids_.size() >= NoTexture) return NoTexture;
        return ids_.emplace(Lower(texture), static_cast<std::uint16_t>(ids_.size())).first->second;
    }

private:
    static std::string Lower(std::string value)
    {
        for (char& c : value)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            else if (c == '/') c = '\\';
        return value;
    }
    std::unordered_map<std::string, std::uint16_t> ids_;
};

// World-space corners of the triangle whose first corner is index `first`.
void Corners(const EditorCompiledLevel& level, const EditorCompiledLevelVisual& visual,
    std::uint32_t first, float (&p)[3][3])
{
    const auto& vertices = level.vertexBuffers[visual.vertexBuffer];
    const auto& indices = level.indexBuffers[visual.indexBuffer];
    for (int k = 0; k < 3; ++k)
        Transform(visual, vertices[visual.vertexBase + indices[visual.indexBase + first + k]].position,
            p[k], false);
}

std::int64_t CellCoordinate(float value, float cellSize)
{
    return static_cast<std::int64_t>(std::floor(value / cellSize));
}

std::uint64_t CellKey(std::int64_t x, std::int64_t y, std::int64_t z)
{
    const auto pack = [](std::int64_t v) { return static_cast<std::uint64_t>((v + (1 << 20)) & 0x1fffff); };
    return pack(x) | (pack(y) << 21) | (pack(z) << 42);
}
}

std::size_t EditorCompiledLevel::Triangles() const
{
    std::size_t triangles = 0;
    for (const auto& visual : visuals) triangles += visual.indexCount / 3;
    return triangles;
}

bool ParseEditorCompiledLevel(const std::uint8_t* data, std::size_t size,
    EditorCompiledLevel& level, std::string* reason, const EditorCompiledLevelLimits& limits)
{
    level = {};
    std::vector<Chunk> chunks;
    if (!ReadChunks(data, size, chunks)) return Fail(reason, "The level chunk table is truncated.");
    // Compressed chunks are expanded into storage that outlives the parse.
    std::vector<std::vector<std::uint8_t>> expanded;
    expanded.reserve(chunks.size());
    EditorSceneDecompressionLimits decompression;
    decompression.maximumCompressedBytes = limits.maximumChunkBytes;
    decompression.maximumDecompressedBytes = limits.maximumChunkBytes;
    decompression.maximumExpansionRatio = 256.0;
    for (Chunk& chunk : chunks)
    {
        if (!(chunk.id & CompressedChunk)) continue;
        expanded.emplace_back();
        std::string why;
        if (!DecompressHistoricalSceneChunk(chunk.data, chunk.size, expanded.back(), decompression, &why))
            return Fail(reason, "Level chunk " + std::to_string(chunk.id & ~CompressedChunk) +
                " does not decompress: " + why);
        chunk.id &= ~CompressedChunk;
        chunk.data = expanded.back().data();
        chunk.size = expanded.back().size();
    }
    const Chunk* header = Find(chunks, LevelHeader);
    if (!header || header->size < 4) return Fail(reason, "The level has no header.");
    level.version = U32(header->data) & 0xffffu;
    if (level.version != EditorCompiledLevelVersion)
        return Fail(reason, "Compiled level version " + std::to_string(level.version) +
            " is not " + std::to_string(EditorCompiledLevelVersion) + ".");
    const Chunk* shaders = Find(chunks, LevelShaders);
    const Chunk* vertexBuffers = Find(chunks, LevelVertexBuffers);
    const Chunk* indexBuffers = Find(chunks, LevelIndexBuffers);
    const Chunk* visuals = Find(chunks, LevelVisuals);
    if (!shaders || !ParseShaders(*shaders, level.shaders))
        return Fail(reason, "fsL_SHADERS is absent or malformed.");
    if (!vertexBuffers || !ParseVertexBuffers(*vertexBuffers, level))
        return Fail(reason, "fsL_VB is absent or malformed.");
    if (!indexBuffers || !ParseIndexBuffers(*indexBuffers, level))
        return Fail(reason, "fsL_IB is absent or malformed.");
    std::vector<Chunk> visualChunks;
    if (!visuals || !ReadChunks(visuals->data, visuals->size, visualChunks) ||
        visualChunks.size() > limits.maximumVisuals)
        return Fail(reason, "fsL_VISUALS is absent or malformed.");
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> groups;
    for (const Chunk& visual : visualChunks)
    {
        std::vector<std::uint32_t> children;
        if (!ParseVisual(visual, level, children)) ++level.skippedVisuals;
        else if (!children.empty()) groups.emplace(visual.id, std::move(children));
    }
    for (const auto& visual : level.visuals)
        if (visual.shader >= level.shaders.size())
            return Fail(reason, "A visual names a shader outside fsL_SHADERS.");
    // Sector membership: each sector's fsP_Root and the groups below it.
    std::vector<Chunk> sectorChunks;
    if (const Chunk* sectors = Find(chunks, LevelSectors);
        sectors && ReadChunks(sectors->data, sectors->size, sectorChunks))
    {
        std::unordered_map<std::uint32_t, std::size_t> leafOfChunk;
        for (std::size_t v = 0; v < level.visuals.size(); ++v) leafOfChunk.emplace(level.visuals[v].chunk, v);
        level.sectors = sectorChunks.size();
        for (const Chunk& sector : sectorChunks)
        {
            std::vector<Chunk> parts;
            const Chunk* root = ReadChunks(sector.data, sector.size, parts) ? Find(parts, SectorRoot) : nullptr;
            if (!root || root->size < 4) continue;
            std::vector<std::uint32_t> pending{U32(root->data)};
            std::size_t steps = 0;
            while (!pending.empty() && ++steps <= visualChunks.size() * 4 + 16)
            {
                const std::uint32_t visual = pending.back();
                pending.pop_back();
                if (const auto leaf = leafOfChunk.find(visual); leaf != leafOfChunk.end())
                {
                    if (level.visuals[leaf->second].sector == EditorCompiledLevelNoSector)
                        level.visuals[leaf->second].sector = sector.id;
                }
                else if (const auto group = groups.find(visual); group != groups.end())
                    pending.insert(pending.end(), group->second.begin(), group->second.end());
            }
        }
    }
    if (reason) reason->clear();
    return true;
}

bool ReadEditorCompiledLevel(const std::filesystem::path& file, EditorCompiledLevel& level,
    std::string* reason, const EditorCompiledLevelLimits& limits)
{
    level = {};
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (error) return Fail(reason, "The compiled level " + file.string() + " is absent.");
    if (size > limits.maximumFileBytes) return Fail(reason, "The compiled level exceeds the size limit.");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::ifstream stream(file, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        return Fail(reason, "The compiled level could not be read.");
    return ParseEditorCompiledLevel(bytes.data(), bytes.size(), level, reason, limits);
}

std::filesystem::path EditorCompiledLevelFile(const std::filesystem::path& gameDataRoot,
    const std::filesystem::path& sceneFile)
{
    if (gameDataRoot.empty() || sceneFile.empty()) return {};
    return gameDataRoot / "levels" / sceneFile.stem() / "level";
}

void SplitEditorCompiledShader(const std::string& entry, std::string& shader, std::string& texture)
{
    const std::size_t slash = entry.find('/');
    shader = entry.substr(0, slash);
    texture.clear();
    if (slash == std::string::npos) return;
    const std::size_t comma = entry.find(',', slash + 1);
    texture = entry.substr(slash + 1, comma == std::string::npos ? std::string::npos : comma - slash - 1);
}

namespace
{
// Disjoint sets over local triangle numbers; the smallest number leads.
class UnionFind
{
public:
    explicit UnionFind(std::size_t size) : parent_(size)
    {
        for (std::uint32_t i = 0; i < size; ++i) parent_[i] = i;
    }
    std::uint32_t Find(std::uint32_t value)
    {
        while (parent_[value] != value)
        {
            parent_[value] = parent_[parent_[value]];
            value = parent_[value];
        }
        return value;
    }
    void Join(std::uint32_t a, std::uint32_t b)
    {
        a = Find(a);
        b = Find(b);
        if (a != b) parent_[std::max(a, b)] = std::min(a, b);
    }

private:
    std::vector<std::uint32_t> parent_;
};

// A scene triangle in world space: corners, unit normal, inward edge planes,
// and the side it is drawn from (-1 on a mirrored placement; both when
// two-sided).
struct WorldTriangle
{
    float p[3][3];
    float n[3];
    float edge[3][3];
    std::uint16_t texture = NoTexture;
    float facing = 1.0f;
    bool twoSided = false;
};

bool MakeWorldTriangle(const std::array<float, 16>& world, const EditorGeometryPosition& a,
    const EditorGeometryPosition& b, const EditorGeometryPosition& c, WorldTriangle& t)
{
    Transform(world, a, t.p[0]);
    Transform(world, b, t.p[1]);
    Transform(world, c, t.p[2]);
    float e1[3], e2[3];
    Sub(t.p[1], t.p[0], e1);
    Sub(t.p[2], t.p[0], e2);
    Cross(e1, e2, t.n);
    const float length = std::sqrt(Dot(t.n, t.n));
    if (!(length > 1e-8f)) return false;
    for (float& value : t.n) value /= length;
    for (int k = 0; k < 3; ++k)
    {
        float edge[3];
        Sub(t.p[(k + 1) % 3], t.p[k], edge);
        Cross(t.n, edge, t.edge[k]);
        const float edgeLength = std::sqrt(Dot(t.edge[k], t.edge[k]));
        for (float& value : t.edge[k]) value = edgeLength > 0.0f ? value / edgeLength : 0.0f;
    }
    return true;
}

// Distance of `point` from the triangle's plane.
float PlaneDistance(const WorldTriangle& t, const float (&point)[3])
{
    float d[3];
    Sub(point, t.p[0], d);
    return std::fabs(Dot(d, t.n));
}

// Whether `point` lies within `tolerance` outside the triangle's edges.
bool WithinEdges(const WorldTriangle& t, const float (&point)[3], float tolerance)
{
    for (int e = 0; e < 3; ++e)
    {
        float q[3];
        Sub(point, t.p[e], q);
        if (-Dot(q, t.edge[e]) > tolerance) return false;
    }
    return true;
}

void Bounds(const float (&p)[3][3], float margin, float (&low)[3], float (&high)[3])
{
    for (int k = 0; k < 3; ++k)
    {
        low[k] = std::min({p[0][k], p[1][k], p[2][k]}) - margin;
        high[k] = std::max({p[0][k], p[1][k], p[2][k]}) + margin;
    }
}

// Every triangle of one scene object in world space, with its surface's
// texture number.
template <class Visit>
void VisitSceneObject(const EditorCompiledLevelCover& item, const TextureIds& textureIds,
    std::vector<std::uint16_t>& surfaceTextures, const Visit& visit)
{
    if (item.gameInvisible) return;
    surfaceTextures.clear();
    for (const EditorHistoricalSurface& surface : item.geometry->surfaces)
        surfaceTextures.push_back(textureIds.Find(surface.texture));
    const auto& w = item.world;
    const float determinant = w[0] * (w[5] * w[10] - w[6] * w[9]) - w[1] * (w[4] * w[10] - w[6] * w[8]) +
        w[2] * (w[4] * w[9] - w[5] * w[8]);
    for (const EditorStaticMeshGeometry& mesh : item.geometry->meshes)
    {
        const auto& positions = mesh.buffer.positions;
        for (std::size_t f = 0; f < mesh.buffer.triangles.size(); ++f)
        {
            const EditorGeometryTriangle& face = mesh.buffer.triangles[f];
            if (face.a >= positions.size() || face.b >= positions.size() || face.c >= positions.size())
                continue;
            const std::uint32_t surface = f < mesh.faceSurfaces.size() ? mesh.faceSurfaces[f] :
                EditorUnassignedSurface;
            if (item.gameInvisibleSurfaces && surface < item.gameInvisibleSurfaces->size() &&
                (*item.gameInvisibleSurfaces)[surface])
                continue;
            WorldTriangle t;
            if (!MakeWorldTriangle(item.world, positions[face.a], positions[face.b], positions[face.c], t))
                continue;
            t.texture = surface < surfaceTextures.size() ? surfaceTextures[surface] : NoTexture;
            t.facing = determinant < 0.0f ? -1.0f : 1.0f;
            t.twoSided = surface < item.geometry->surfaces.size() && item.geometry->surfaces[surface].TwoSided();
            visit(t);
        }
    }
}

// A convex polygon in a triangle's plane, and a piece of a compiled triangle
// as barycentric corners.
using Polygon = std::vector<std::array<float, 2>>;
using Piece = std::vector<std::array<float, 3>>;

// The part of `polygon` where a * x + b * y + c >= 0.
Polygon ClipHalfPlane(const Polygon& polygon, float a, float b, float c)
{
    Polygon out;
    const std::size_t n = polygon.size();
    for (std::size_t i = 0; i < n; ++i)
    {
        const auto& p = polygon[i];
        const auto& q = polygon[(i + 1) % n];
        const float fp = a * p[0] + b * p[1] + c, fq = a * q[0] + b * q[1] + c;
        if (fp >= 0.0f) out.push_back(p);
        if ((fp >= 0.0f) != (fq >= 0.0f))
        {
            const float s = fp / (fp - fq);
            out.push_back({p[0] + (q[0] - p[0]) * s, p[1] + (q[1] - p[1]) * s});
        }
    }
    return out;
}

float Area(const Polygon& polygon)
{
    float twice = 0.0f;
    for (std::size_t i = 0; i < polygon.size(); ++i)
    {
        const auto& p = polygon[i];
        const auto& q = polygon[(i + 1) % polygon.size()];
        twice += p[0] * q[1] - q[0] * p[1];
    }
    return 0.5f * twice;
}

// Removes the counter-clockwise triangle `s`, grown by `grow` at each edge,
// from every polygon; the convex pieces left (one per edge crossed) replace
// them, and pieces smaller than `minimumArea` are dropped.
void Subtract(std::vector<Polygon>& polygons, const std::array<std::array<float, 2>, 3>& s, float grow,
    float minimumArea)
{
    std::vector<Polygon> out;
    for (const Polygon& polygon : polygons)
    {
        Polygon inside = polygon;
        for (int e = 0; e < 3 && inside.size() >= 3; ++e)
        {
            const auto& a = s[e];
            const auto& b = s[(e + 1) % 3];
            float nx = a[1] - b[1], ny = b[0] - a[0];  // inward normal of a counter-clockwise edge
            const float length = std::sqrt(nx * nx + ny * ny);
            if (!(length > 0.0f)) continue;
            nx /= length;
            ny /= length;
            const float c = -(nx * a[0] + ny * a[1]);
            Polygon outside = ClipHalfPlane(inside, -nx, -ny, -c - grow);
            if (outside.size() >= 3 && Area(outside) > minimumArea) out.push_back(std::move(outside));
            inside = ClipHalfPlane(inside, nx, ny, c + grow);
        }
    }
    polygons = std::move(out);
}

std::uint64_t WeldKey(const float (&p)[3], float step)
{
    const auto pack = [step](float v)
    { return static_cast<std::uint64_t>((std::llround(v / step) + (1 << 20)) & 0x1fffff); };
    return pack(p[0]) | (pack(p[1]) << 21) | (pack(p[2]) << 42);
}
}

const char* ToString(EditorCompiledTriangleStatus value)
{
    switch (value)
    {
    case EditorCompiledTriangleStatus::Degenerate: return "degenerate";
    case EditorCompiledTriangleStatus::Covered: return "dropped: on scene geometry";
    case EditorCompiledTriangleStatus::Moved: return "dropped: moved copy";
    case EditorCompiledTriangleStatus::Kept: return "kept";
    case EditorCompiledTriangleStatus::KeptMoved: return "kept: joining moved copy";
    case EditorCompiledTriangleStatus::Partial: return "kept: only partly on scene geometry";
    }
    return "unknown";
}

void ForEachEditorCompiledLevelTriangle(const EditorCompiledLevel& level,
    const std::function<void(std::uint32_t number, std::uint32_t visual, const float (&corners)[3][3])>& visit)
{
    std::uint32_t number = 0;
    for (std::uint32_t v = 0; v < level.visuals.size(); ++v)
        for (std::uint32_t i = 0; i + 2 < level.visuals[v].indexCount; i += 3, ++number)
        {
            float p[3][3];
            Corners(level, level.visuals[v], i, p);
            visit(number, v, p);
        }
}

EditorCompiledLevelRemainder BuildEditorCompiledLevelRemainder(const EditorCompiledLevel& level,
    const std::vector<EditorCompiledLevelCover>& cover,
    const EditorCompiledLevelRemainderOptions& options,
    const std::function<bool()>& cancelled)
{
    EditorCompiledLevelRemainder result;
    EditorCompiledLevelRemainderStatistics& stats = result.statistics;
    const auto stop = [&]()
    {
        if (cancelled && cancelled()) stats.cancelled = true;
        return stats.cancelled;
    };

    // Base texture of every shader entry.
    TextureIds textureIds;
    std::vector<std::uint16_t> shaderTextures(level.shaders.size(), NoTexture);
    for (std::size_t s = 0; s < level.shaders.size(); ++s)
    {
        std::string shader, texture;
        SplitEditorCompiledShader(level.shaders[s], shader, texture);
        shaderTextures[s] = textureIds.Add(texture);
    }

    // Triangles are numbered in visual order; firstTriangle[v] is visual v's
    // first number.
    std::vector<std::uint32_t> firstTriangle(level.visuals.size() + 1, 0);
    for (std::size_t v = 0; v < level.visuals.size(); ++v)
        firstTriangle[v + 1] = firstTriangle[v] + level.visuals[v].indexCount / 3;
    const std::uint32_t total = firstTriangle.back();
    stats.compiledTriangles = total;
    const auto visualOf = [&firstTriangle](std::uint32_t number)
    {
        return static_cast<std::uint32_t>(
            std::upper_bound(firstTriangle.begin(), firstTriangle.end(), number) - firstTriangle.begin() - 1);
    };
    const auto cornersOf = [&](std::uint32_t number, float (&p)[3][3])
    {
        const std::uint32_t v = visualOf(number);
        Corners(level, level.visuals[v], (number - firstTriangle[v]) * 3u, p);
    };
    const auto describe = [&](std::uint32_t number)
    {
        float p[3][3];
        cornersOf(number, p);
        float e1[3], e2[3], n[3];
        Sub(p[1], p[0], e1);
        Sub(p[2], p[0], e2);
        Cross(e1, e2, n);
        const float length = std::sqrt(Dot(n, n));
        CompiledTriangle t{};
        t.degenerate = length > 1e-8f ? 0 : 1;
        t.texture = shaderTextures[level.visuals[visualOf(number)].shader];
        for (int k = 0; k < 3; ++k)
        {
            t.centroid[k] = (p[0][k] + p[1][k] + p[2][k]) / 3.0f;
            t.normal[k] = t.degenerate ? std::int8_t(0) :
                static_cast<std::int8_t>(std::lround(n[k] / length * 127.0f));
        }
        return t;
    };

    // The triangles in grid order: order[position] is a triangle number, and
    // triangles[position] its centroid and normal, so a cell's triangles are
    // contiguous.  cellKeys/cellStarts list the occupied cells.
    const float cell = options.cellSize;
    const auto keyIn = [](const float (&p)[3], float size)
    { return CellKey(CellCoordinate(p[0], size), CellCoordinate(p[1], size), CellCoordinate(p[2], size)); };
    std::vector<std::uint32_t> order(total);
    std::vector<CompiledTriangle> triangles;
    std::vector<std::uint64_t> cellKeys;
    std::vector<std::uint32_t> cellStarts;
    {
        std::vector<CompiledTriangle> numbered(total);
        std::vector<std::uint64_t> keys(total);
        for (std::uint32_t i = 0; i < total; ++i)
        {
            numbered[i] = describe(i);
            keys[i] = keyIn(numbered[i].centroid, cell);
            order[i] = i;
        }
        std::sort(order.begin(), order.end(), [&keys](std::uint32_t a, std::uint32_t b)
            { return keys[a] < keys[b] || (keys[a] == keys[b] && a < b); });
        triangles.resize(total);
        for (std::uint32_t position = 0; position < total; ++position)
        {
            triangles[position] = numbered[order[position]];
            const std::uint64_t key = keys[order[position]];
            if (cellKeys.empty() || key != cellKeys.back())
            {
                cellKeys.push_back(key);
                cellStarts.push_back(position);
            }
        }
        cellStarts.push_back(total);
    }
    const auto slotIn = [](const std::vector<std::uint64_t>& keys, std::uint64_t key) -> std::ptrdiff_t
    {
        const auto found = std::lower_bound(keys.begin(), keys.end(), key);
        return found == keys.end() || *found != key ? -1 : found - keys.begin();
    };
    if (stop()) return result;

    // Every scene triangle in world space, with its object's surface texture.
    // Pass 1 records each object's world bounds; later walks visit only the
    // objects `wanted` accepts.
    std::vector<std::array<float, 6>> coverBounds(cover.size(),
        std::array<float, 6>{FLT_MAX, FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX});
    std::vector<std::uint16_t> surfaceTextures;
    const auto forEachSceneTriangle = [&](const auto& visit, const auto& wanted)
    {
        for (std::size_t c = 0; c < cover.size(); ++c)
        {
            if ((c & 63) == 0 && stop()) return false;
            if (cover[c].geometry && wanted(c)) VisitSceneObject(cover[c], textureIds, surfaceTextures, visit);
        }
        return true;
    };
    // Objects whose bounds, widened by `margin`, reach one of `cells` (grid
    // coordinates at `size`).
    const auto reaching = [&](const std::vector<std::array<std::int64_t, 3>>& cells, float size, float margin)
    {
        return [&cells, &coverBounds, size, margin](std::size_t c)
        {
            const auto& box = coverBounds[c];
            if (box[0] > box[3]) return false;
            std::int64_t low[3], high[3];
            for (int k = 0; k < 3; ++k)
            {
                low[k] = CellCoordinate(box[k] - margin, size);
                high[k] = CellCoordinate(box[3 + k] + margin, size);
            }
            for (const auto& at : cells)
                if (at[0] >= low[0] && at[0] <= high[0] && at[1] >= low[1] && at[1] <= high[1] &&
                    at[2] >= low[2] && at[2] <= high[2])
                    return true;
            return false;
        };
    };
    const float normalCosine = options.normalCosine * 127.0f;
    // The compiled triangle faces the way the scene triangle is drawn
    // (either way when the surface is two-sided).
    const auto parallel = [normalCosine](const CompiledTriangle& c, const WorldTriangle& t)
    {
        const float cosine = (c.normal[0] * t.n[0] + c.normal[1] * t.n[1] + c.normal[2] * t.n[2]) * t.facing;
        return (t.twoSided ? std::fabs(cosine) : cosine) >= normalCosine;
    };

    // Pass 1: a compiled centroid on a parallel scene triangle is covered (1).
    // Scene objects are shared out to worker threads; each marks its own
    // copy, and the copies are merged.
    std::vector<std::uint8_t> covered(total, 0);  // by position
    const float strict = std::max(options.planeTolerance, options.edgeTolerance);
    {
        const unsigned workers = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
        std::vector<std::vector<std::uint8_t>> marks(workers);
        std::vector<std::size_t> visited(workers, 0);
        std::atomic<std::size_t> next{0};
        std::atomic<bool> halted{false};
        const auto work = [&](unsigned w)
        {
            std::vector<std::uint8_t>& mark = marks[w];
            mark.assign(total, 0);
            std::vector<std::uint16_t> scratch;
            for (std::size_t c; (c = next++) < cover.size();)
            {
                if (halted || (cancelled && cancelled()))
                {
                    halted = true;
                    return;
                }
                if (!cover[c].geometry) continue;
                auto& box = coverBounds[c];
                VisitSceneObject(cover[c], textureIds, scratch, [&](const WorldTriangle& t)
                {
                    ++visited[w];
                    float low[3], high[3];
                    Bounds(t.p, 0.0f, low, high);
                    for (int k = 0; k < 3; ++k)
                    {
                        box[k] = std::min(box[k], low[k]);
                        box[3 + k] = std::max(box[3 + k], high[k]);
                    }
                    Bounds(t.p, strict, low, high);
                    for (std::int64_t x = CellCoordinate(low[0], cell); x <= CellCoordinate(high[0], cell); ++x)
                        for (std::int64_t y = CellCoordinate(low[1], cell); y <= CellCoordinate(high[1], cell); ++y)
                            for (std::int64_t z = CellCoordinate(low[2], cell); z <= CellCoordinate(high[2], cell); ++z)
                            {
                                const std::ptrdiff_t slot = slotIn(cellKeys, CellKey(x, y, z));
                                if (slot < 0) continue;
                                for (std::uint32_t k = cellStarts[slot]; k < cellStarts[slot + 1]; ++k)
                                {
                                    const CompiledTriangle& c = triangles[k];
                                    if (mark[k] == 1 || c.degenerate || !parallel(c, t)) continue;
                                    if (PlaneDistance(t, c.centroid) > options.planeTolerance ||
                                        !WithinEdges(t, c.centroid, options.edgeTolerance))
                                        continue;
                                    // A triangle is convex: corners on one scene
                                    // triangle mean all of it is.
                                    float p[3][3];
                                    cornersOf(order[k], p);
                                    bool whole = true;
                                    for (int corner = 0; corner < 3 && whole; ++corner)
                                        whole = PlaneDistance(t, p[corner]) <= options.planeTolerance &&
                                            WithinEdges(t, p[corner], options.edgeTolerance);
                                    mark[k] = whole ? 1 : 3;
                                }
                            }
                });
            }
        };
        std::vector<std::thread> threads;
        for (unsigned w = 1; w < workers; ++w) threads.emplace_back(work, w);
        work(0);
        for (std::thread& thread : threads) thread.join();
        if (halted)
        {
            stats.cancelled = true;
            return result;
        }
        for (unsigned w = 0; w < workers; ++w)
        {
            stats.editorTriangles += visited[w];
            for (std::uint32_t k = 0; k < total; ++k)
                if (covered[k] != 1 && marks[w][k]) covered[k] = marks[w][k];
            std::vector<std::uint8_t>().swap(marks[w]);
        }
    }

    // Pass 2: an uncovered centroid over a parallel scene triangle with the
    // same texture, near its plane, is a moved copy (2).  Only uncovered triangles take part,
    // in their own grid, and only scene objects that reach them are walked.
    const float revised = std::max(0.0f, options.revisedTolerance);
    if (revised > 0.0f)
    {
        const float wide = std::max(revised, options.partGap);
        std::vector<std::pair<std::uint64_t, std::uint32_t>> open;
        std::vector<std::array<std::int64_t, 3>> openCells;
        for (std::uint32_t k = 0; k < total; ++k)
            if (!covered[k] && !triangles[k].degenerate && triangles[k].texture != NoTexture)
            {
                const float* c = triangles[k].centroid;
                const std::array<std::int64_t, 3> at{CellCoordinate(c[0], wide), CellCoordinate(c[1], wide),
                    CellCoordinate(c[2], wide)};
                open.push_back({CellKey(at[0], at[1], at[2]), k});
                openCells.push_back(at);
            }
        std::sort(open.begin(), open.end());
        std::sort(openCells.begin(), openCells.end());
        openCells.erase(std::unique(openCells.begin(), openCells.end()), openCells.end());
        std::vector<std::uint64_t> openKeys;
        std::vector<std::uint32_t> openStarts;
        for (std::uint32_t i = 0; i < open.size(); ++i)
            if (openKeys.empty() || open[i].first != openKeys.back())
            {
                openKeys.push_back(open[i].first);
                openStarts.push_back(i);
            }
        openStarts.push_back(static_cast<std::uint32_t>(open.size()));
        if (!open.empty() && !forEachSceneTriangle([&](const WorldTriangle& t)
            {
                if (t.texture == NoTexture) return;
                float low[3], high[3];
                Bounds(t.p, revised, low, high);
                for (std::int64_t x = CellCoordinate(low[0], wide); x <= CellCoordinate(high[0], wide); ++x)
                    for (std::int64_t y = CellCoordinate(low[1], wide); y <= CellCoordinate(high[1], wide); ++y)
                        for (std::int64_t z = CellCoordinate(low[2], wide); z <= CellCoordinate(high[2], wide); ++z)
                        {
                            const std::ptrdiff_t slot = slotIn(openKeys, CellKey(x, y, z));
                            if (slot < 0) continue;
                            for (std::uint32_t i = openStarts[slot]; i < openStarts[slot + 1]; ++i)
                            {
                                const std::uint32_t k = open[i].second;
                                const CompiledTriangle& c = triangles[k];
                                if (covered[k] || c.texture != t.texture || !parallel(c, t)) continue;
                                if (PlaneDistance(t, c.centroid) <= revised &&
                                    WithinEdges(t, c.centroid, options.edgeTolerance))
                                    covered[k] = 2;
                            }
                        }
            }, reaching(openCells, wide, revised)))
            return result;
    }

    // Exact cover: a triangle whose centroid but not every corner lies on one
    // scene triangle (3), a moved copy (2) and a compiled-only triangle (0)
    // are clipped, in their own plane, by the parallel scene triangles on
    // that plane (a moved copy's: with the same texture, within the moved-copy
    // tolerance of it).  Grown by the edge tolerance, scene triangles that
    // leave nothing cover the triangle (1) or confirm the moved copy (2); a
    // moved copy with anything left is open space (0) and stays.  A triangle
    // that flush scene triangles cover in part keeps only its uncovered pieces
    // (4), so it fills an opening without lying on the scene's surface.
    std::unordered_map<std::uint32_t, std::vector<Piece>> pieces;  // by position
    {
        std::vector<std::uint32_t> clipped;  // positions
        for (std::uint32_t k = 0; k < total; ++k)
            if (!triangles[k].degenerate && (covered[k] == 0 || covered[k] == 2 || covered[k] == 3))
                clipped.push_back(k);
        std::vector<std::pair<std::uint64_t, std::uint32_t>> keyed;  // cell, index into clipped
        std::vector<std::array<std::int64_t, 3>> clipCells;
        for (std::uint32_t i = 0; i < clipped.size(); ++i)
        {
            float p[3][3], low[3], high[3];
            cornersOf(order[clipped[i]], p);
            Bounds(p, 0.0f, low, high);
            for (std::int64_t x = CellCoordinate(low[0], cell); x <= CellCoordinate(high[0], cell); ++x)
                for (std::int64_t y = CellCoordinate(low[1], cell); y <= CellCoordinate(high[1], cell); ++y)
                    for (std::int64_t z = CellCoordinate(low[2], cell); z <= CellCoordinate(high[2], cell); ++z)
                    {
                        keyed.push_back({CellKey(x, y, z), i});
                        clipCells.push_back({x, y, z});
                    }
        }
        std::sort(keyed.begin(), keyed.end());
        std::sort(clipCells.begin(), clipCells.end());
        clipCells.erase(std::unique(clipCells.begin(), clipCells.end()), clipCells.end());
        std::vector<std::uint64_t> clipKeys;
        std::vector<std::uint32_t> clipStarts;
        for (std::uint32_t i = 0; i < keyed.size(); ++i)
            if (clipKeys.empty() || keyed[i].first != clipKeys.back())
            {
                clipKeys.push_back(keyed[i].first);
                clipStarts.push_back(i);
            }
        clipStarts.push_back(static_cast<std::uint32_t>(keyed.size()));

        // Scene triangles on a clipped triangle's plane: every corner of one
        // within the tolerance of the other's plane.  Flush ones (within
        // 1 mm) are the same surface and may cut it into pieces; a scene
        // surface only near the plane (a curve faceted otherwise, a later
        // revision's offset) would open a seam along the cut, so a triangle
        // it does not cover whole is drawn whole, apart enough not to fight
        // over depth.
        constexpr float Flush = 0.001f;
        struct Overlap { std::uint32_t index; float p[3][3]; bool flush; };
        std::vector<Overlap> overlaps;
        std::vector<std::uint32_t> seen(clipped.size(), 0);
        std::uint32_t visit = 0;
        const float reach = std::max(strict, revised);
        if (!clipped.empty() && !forEachSceneTriangle([&](const WorldTriangle& t)
            {
                ++visit;
                float low[3], high[3];
                Bounds(t.p, reach, low, high);
                for (std::int64_t x = CellCoordinate(low[0], cell); x <= CellCoordinate(high[0], cell); ++x)
                    for (std::int64_t y = CellCoordinate(low[1], cell); y <= CellCoordinate(high[1], cell); ++y)
                        for (std::int64_t z = CellCoordinate(low[2], cell); z <= CellCoordinate(high[2], cell); ++z)
                        {
                            const std::ptrdiff_t slot = slotIn(clipKeys, CellKey(x, y, z));
                            if (slot < 0) continue;
                            for (std::uint32_t i = clipStarts[slot]; i < clipStarts[slot + 1]; ++i)
                            {
                                const std::uint32_t index = keyed[i].second;
                                if (seen[index] == visit) continue;
                                seen[index] = visit;
                                const std::uint32_t k = clipped[index];
                                const CompiledTriangle& c = triangles[k];
                                const bool moved = covered[k] == 2;
                                if (!parallel(c, t) || (moved && c.texture != t.texture)) continue;
                                const float tolerance = moved ? revised : options.planeTolerance;
                                float p[3][3];
                                cornersOf(order[k], p);
                                float e1[3], e2[3], n[3];
                                Sub(p[1], p[0], e1);
                                Sub(p[2], p[0], e2);
                                Cross(e1, e2, n);
                                const float length = std::sqrt(Dot(n, n));
                                for (float& value : n) value /= length;
                                float onScene = 0.0f, sceneOn = 0.0f;  // farthest corner
                                for (int corner = 0; corner < 3; ++corner)
                                {
                                    onScene = std::max(onScene, PlaneDistance(t, p[corner]));
                                    float d[3];
                                    Sub(t.p[corner], p[0], d);
                                    sceneOn = std::max(sceneOn, std::fabs(Dot(d, n)));
                                }
                                if (onScene > tolerance && sceneOn > tolerance) continue;
                                Overlap overlap{index, {}, !moved && std::min(onScene, sceneOn) <= Flush};
                                for (int corner = 0; corner < 3; ++corner)
                                    std::copy(t.p[corner], t.p[corner] + 3, overlap.p[corner]);
                                overlaps.push_back(overlap);
                            }
                        }
            }, reaching(clipCells, cell, reach)))
            return result;
        std::stable_sort(overlaps.begin(), overlaps.end(),
            [](const Overlap& a, const Overlap& b) { return a.index < b.index; });
        stats.clipOverlaps = overlaps.size();

        constexpr float MinimumArea = 1e-6f;  // m^2
        constexpr std::size_t MostPieces = 256;
        for (std::size_t first = 0; first < overlaps.size();)
        {
            std::size_t last = first;
            while (last < overlaps.size() && overlaps[last].index == overlaps[first].index) ++last;
            const std::uint32_t k = clipped[overlaps[first].index];
            ++stats.clippedTriangles;
            // The triangle's plane: corner 0 at the origin, corner 1 on +u.
            float p[3][3], u[3], v[3], w[3];
            cornersOf(order[k], p);
            Sub(p[1], p[0], u);
            Sub(p[2], p[0], w);
            float n[3];
            Cross(u, w, n);
            const float uLength = std::sqrt(Dot(u, u)), nLength = std::sqrt(Dot(n, n));
            for (int axis = 0; axis < 3; ++axis) { u[axis] /= uLength; n[axis] /= nLength; }
            Cross(n, u, v);
            const auto flat = [&](const float (&q)[3]) -> std::array<float, 2>
            {
                float d[3];
                Sub(q, p[0], d);
                return {Dot(d, u), Dot(d, v)};
            };
            const Polygon whole = {flat(p[0]), flat(p[1]), flat(p[2])};
            std::vector<std::array<std::array<float, 2>, 3>> scene, flush;
            for (std::size_t o = first; o < last; ++o)
            {
                std::array<std::array<float, 2>, 3> s = {flat(overlaps[o].p[0]), flat(overlaps[o].p[1]),
                    flat(overlaps[o].p[2])};
                const float area = Area(Polygon(s.begin(), s.end()));
                if (std::fabs(area) < MinimumArea) continue;
                if (area < 0.0f) std::swap(s[1], s[2]);
                scene.push_back(s);
                if (overlaps[o].flush) flush.push_back(s);
            }
            first = last;

            std::vector<Polygon> grown = {whole};
            for (const auto& s : scene)
                if (!grown.empty() && grown.size() <= MostPieces)
                    Subtract(grown, s, options.edgeTolerance, MinimumArea);
            std::uint8_t& state = covered[k];
            if (grown.empty())
            {
                if (state != 2) state = 1;
                continue;
            }
            if (state == 2)
            {
                state = 0;
                continue;
            }
            std::vector<Polygon> exact = {whole};
            for (const auto& s : flush)
                if (exact.size() <= MostPieces) Subtract(exact, s, 0.0f, MinimumArea);
            float left = 0.0f;
            for (const Polygon& polygon : exact) left += Area(polygon);
            if (exact.size() > MostPieces || left >= Area(whole) - MinimumArea)
            {
                if (state == 3) state = 4;  // drawn whole
                continue;
            }
            state = 4;
            // Each piece reaches 1 mm past its edges, within its own bounds,
            // so no crack opens where the scene's triangles meet them at
            // other vertices (T-junctions); past the triangle's own edges
            // its plane and UV mapping simply continue.  Edges under 1 cm
            // (clipping leaves near-duplicate corners) have no reliable
            // direction and are not moved.
            constexpr float Reach = 0.001f;
            float wholeLow[2] = {FLT_MAX, FLT_MAX}, wholeHigh[2] = {-FLT_MAX, -FLT_MAX};
            for (const auto& q : whole)
                for (int axis = 0; axis < 2; ++axis)
                {
                    wholeLow[axis] = std::min(wholeLow[axis], q[axis]);
                    wholeHigh[axis] = std::max(wholeHigh[axis], q[axis]);
                }
            Polygon reach = {{wholeLow[0] - 1.0f, wholeLow[1] - 1.0f}, {wholeHigh[0] + 1.0f, wholeLow[1] - 1.0f},
                {wholeHigh[0] + 1.0f, wholeHigh[1] + 1.0f}, {wholeLow[0] - 1.0f, wholeHigh[1] + 1.0f}};
            for (int e = 0; e < 3; ++e)
            {
                const auto& a = whole[e];
                const auto& b = whole[(e + 1) % 3];
                float nx = a[1] - b[1], ny = b[0] - a[0];
                const float length = std::sqrt(nx * nx + ny * ny);
                nx /= length;
                ny /= length;
                reach = ClipHalfPlane(reach, nx, ny, -(nx * a[0] + ny * a[1]) + Reach);
            }
            for (Polygon& polygon : exact)
            {
                float low[2] = {FLT_MAX, FLT_MAX}, high[2] = {-FLT_MAX, -FLT_MAX};
                for (const auto& q : polygon)
                    for (int axis = 0; axis < 2; ++axis)
                    {
                        low[axis] = std::min(low[axis], q[axis]);
                        high[axis] = std::max(high[axis], q[axis]);
                    }
                Polygon grownPiece = ClipHalfPlane(ClipHalfPlane(ClipHalfPlane(ClipHalfPlane(reach,
                    1.0f, 0.0f, Reach - low[0]), -1.0f, 0.0f, high[0] + Reach), 0.0f, 1.0f, Reach - low[1]),
                    0.0f, -1.0f, high[1] + Reach);
                for (std::size_t e = 0; e < polygon.size() && grownPiece.size() >= 3; ++e)
                {
                    const auto& a = polygon[e];
                    const auto& b = polygon[(e + 1) % polygon.size()];
                    float nx = a[1] - b[1], ny = b[0] - a[0];
                    const float length = std::sqrt(nx * nx + ny * ny);
                    if (!(length >= 0.01f)) continue;
                    nx /= length;
                    ny /= length;
                    grownPiece = ClipHalfPlane(grownPiece, nx, ny, -(nx * a[0] + ny * a[1]) + Reach);
                }
                if (grownPiece.size() >= 3) polygon = std::move(grownPiece);
            }
            // Barycentric corners: q = b1 * (corner 1) + b2 * (corner 2).
            const auto& b = whole[1];
            const auto& c = whole[2];
            std::vector<Piece>& kept = pieces[k];
            for (const Polygon& polygon : exact)
            {
                Piece piece;
                for (const auto& q : polygon)
                {
                    const float b2 = q[1] / c[1];
                    const float b1 = (q[0] - b2 * c[0]) / b[0];
                    piece.push_back({1.0f - b1 - b2, b1, b2});
                }
                kept.push_back(std::move(piece));
            }
        }
        // Clipped triangles without a scene triangle on their plane stay as
        // they are; a triangle (3) found on one then lost to tolerance is
        // drawn whole.
        for (const std::uint32_t k : clipped)
            if (covered[k] == 3) covered[k] = 4;
    }

    // The neighbourhood of what is not covered: grid cells within one cell
    // of a compiled-only or moved triangle's extent.  Its triangles (by
    // position, ordered by number) are welded into edge-connected islands.
    std::vector<std::uint8_t> inRegion(cellKeys.size(), 0);
    for (std::uint32_t k = 0; k < total; ++k)
    {
        if (covered[k] == 1 || triangles[k].degenerate) continue;
        float p[3][3], low[3], high[3];
        cornersOf(order[k], p);
        Bounds(p, cell, low, high);
        for (std::int64_t x = CellCoordinate(low[0], cell); x <= CellCoordinate(high[0], cell); ++x)
            for (std::int64_t y = CellCoordinate(low[1], cell); y <= CellCoordinate(high[1], cell); ++y)
                for (std::int64_t z = CellCoordinate(low[2], cell); z <= CellCoordinate(high[2], cell); ++z)
                    if (const std::ptrdiff_t slot = slotIn(cellKeys, CellKey(x, y, z)); slot >= 0) inRegion[slot] = 1;
    }
    std::vector<std::uint32_t> candidates;  // positions
    for (std::size_t slot = 0; slot < cellKeys.size(); ++slot)
        if (inRegion[slot])
            for (std::uint32_t k = cellStarts[slot]; k < cellStarts[slot + 1]; ++k)
                if (!triangles[k].degenerate) candidates.push_back(k);
    std::sort(candidates.begin(), candidates.end(), [&order](std::uint32_t a, std::uint32_t b)
        { return order[a] < order[b]; });
    if (stop()) return result;

    const std::size_t count = candidates.size();
    std::vector<float> corners(count * 9);
    std::vector<std::uint32_t> cornerIds(count * 3);
    {
        std::unordered_map<std::uint64_t, std::uint32_t> ids;
        ids.reserve(count * 2);
        for (std::size_t c = 0; c < count; ++c)
        {
            float p[3][3];
            cornersOf(order[candidates[c]], p);
            for (int k = 0; k < 3; ++k)
            {
                std::copy(p[k], p[k] + 3, &corners[c * 9 + k * 3]);
                cornerIds[c * 3 + k] = ids.emplace(WeldKey(p[k], options.weldTolerance),
                    static_cast<std::uint32_t>(ids.size())).first->second;
            }
        }
    }
    // Edge adjacency (compressed rows): triangles sharing two welded corners.
    std::vector<std::uint32_t> adjacencyStart(count + 1, 0), adjacency;
    {
        std::vector<std::pair<std::uint64_t, std::uint32_t>> edges;
        edges.reserve(count * 3);
        for (std::uint32_t c = 0; c < count; ++c)
            for (int k = 0; k < 3; ++k)
            {
                const std::uint32_t a = cornerIds[c * 3 + k], b = cornerIds[c * 3 + (k + 1) % 3];
                if (a != b) edges.push_back({(std::uint64_t(std::min(a, b)) << 32) | std::max(a, b), c});
            }
        std::sort(edges.begin(), edges.end());
        std::vector<std::pair<std::uint32_t, std::uint32_t>> links;
        for (std::size_t i = 0; i < edges.size();)
        {
            std::size_t end = i;
            while (end < edges.size() && edges[end].first == edges[i].first) ++end;
            for (std::size_t a = i; a < end; ++a)
                for (std::size_t b = a + 1; b < end; ++b)
                    if (edges[a].second != edges[b].second)
                    {
                        links.push_back({edges[a].second, edges[b].second});
                        links.push_back({edges[b].second, edges[a].second});
                    }
            i = end;
        }
        std::sort(links.begin(), links.end());
        links.erase(std::unique(links.begin(), links.end()), links.end());
        adjacency.reserve(links.size());
        for (const auto& link : links)
        {
            ++adjacencyStart[link.first + 1];
            adjacency.push_back(link.second);
        }
        for (std::size_t c = 0; c < count; ++c) adjacencyStart[c + 1] += adjacencyStart[c];
    }
    const auto statusOf = [&](std::uint32_t c) { return covered[candidates[c]]; };

    // Compiled-only triangles stay.  A moved copy stays when it shares an
    // edge with compiled-only geometry, so a new room does not come loose
    // from a remodelled wall it continues; moved islands alone are dropped.
    std::vector<std::uint8_t> keep(count, 0);
    for (std::uint32_t c = 0; c < count; ++c)
    {
        if (statusOf(c) == 0 || statusOf(c) == 4) keep[c] = 1;
        else if (statusOf(c) == 2)
            for (std::uint32_t k = adjacencyStart[c]; k < adjacencyStart[c + 1] && !keep[c]; ++k)
                if (statusOf(adjacency[k]) == 0 || statusOf(adjacency[k]) == 4)
                {
                    keep[c] = 1;
                    ++stats.keptMovedTriangles;
                }
    }
    {
        UnionFind islands(count);
        for (std::uint32_t c = 0; c < count; ++c)
            if (statusOf(c) != 1)
                for (std::uint32_t k = adjacencyStart[c]; k < adjacencyStart[c + 1]; ++k)
                    if (statusOf(adjacency[k]) != 1) islands.Join(c, adjacency[k]);
        std::vector<std::uint8_t> counted(count, 0);  // by island leader
        for (std::uint32_t c = 0; c < count; ++c)
            if (statusOf(c) != 1 && keep[c] && !counted[islands.Find(c)])
            {
                counted[islands.Find(c)] = 1;
                ++stats.islands;
            }
    }

    if (stop()) return result;

    // Dropped and kept totals.
    std::vector<std::uint8_t> keptAt(total, 0);
    for (std::uint32_t c = 0; c < count; ++c)
        if (keep[c]) keptAt[candidates[c]] = 1;
    for (std::uint32_t k = 0; k < total; ++k)
    {
        if (triangles[k].degenerate)
        {
            ++stats.degenerateTriangles;
            continue;
        }
        const std::uint8_t type = level.visuals[visualOf(order[k])].type;
        if (type < stats.typeTriangles.size()) ++stats.typeTriangles[type];
        if (keptAt[k])
        {
            ++stats.remainingTriangles;
            if (covered[k] == 4) ++stats.partialTriangles;
            continue;
        }
        if (covered[k] == 2) ++stats.movedTriangles; else ++stats.coveredTriangles;
        if (type < stats.typeCovered.size()) ++stats.typeCovered[type];
    }

    if (options.recordStatus)
    {
        result.status.assign(total, EditorCompiledTriangleStatus::Degenerate);
        for (std::uint32_t k = 0; k < total; ++k)
        {
            if (triangles[k].degenerate) continue;
            const std::uint8_t c = covered[k];
            result.status[order[k]] = keptAt[k] ?
                (c == 0 ? EditorCompiledTriangleStatus::Kept : c == 2 ? EditorCompiledTriangleStatus::KeptMoved :
                    EditorCompiledTriangleStatus::Partial) :
                (c == 2 ? EditorCompiledTriangleStatus::Moved : EditorCompiledTriangleStatus::Covered);
        }
    }

    // Parts: kept triangles joined by shared edges or by centroids in
    // neighbouring cells of partGap.
    const float gap = options.partGap;
    UnionFind parts(count);
    std::unordered_map<std::uint64_t, std::uint32_t> firstInCell;
    for (std::uint32_t c = 0; c < count; ++c)
    {
        if (!keep[c]) continue;
        for (std::uint32_t k = adjacencyStart[c]; k < adjacencyStart[c + 1]; ++k)
            if (keep[adjacency[k]]) parts.Join(c, adjacency[k]);
        const auto inserted = firstInCell.emplace(keyIn(triangles[candidates[c]].centroid, gap), c);
        if (!inserted.second) parts.Join(c, inserted.first->second);
    }
    for (const auto& [key, c] : firstInCell)
    {
        const float* centroid = triangles[candidates[c]].centroid;
        const std::int64_t x = CellCoordinate(centroid[0], gap);
        const std::int64_t y = CellCoordinate(centroid[1], gap);
        const std::int64_t z = CellCoordinate(centroid[2], gap);
        for (std::int64_t dx = -1; dx <= 1; ++dx)
            for (std::int64_t dy = -1; dy <= 1; ++dy)
                for (std::int64_t dz = -1; dz <= 1; ++dz)
                    if (const auto other = firstInCell.find(CellKey(x + dx, y + dy, z + dz));
                        other != firstInCell.end())
                        parts.Join(c, other->second);
    }
    std::map<std::uint32_t, std::vector<std::uint32_t>> groups;  // leader -> kept triangles by number
    for (std::uint32_t c = 0; c < count; ++c)
        if (keep[c]) groups[parts.Find(c)].push_back(c);
    std::vector<std::vector<std::uint32_t>> ordered;
    for (auto& [leader, members] : groups) ordered.push_back(std::move(members));
    const auto lowest = [&](const std::vector<std::uint32_t>& members)
    {
        std::array<float, 3> low{FLT_MAX, FLT_MAX, FLT_MAX};
        for (std::uint32_t c : members)
            for (int k = 0; k < 3; ++k) low[k] = std::min(low[k], triangles[candidates[c]].centroid[k]);
        return low;
    };
    std::stable_sort(ordered.begin(), ordered.end(), [&](const auto& a, const auto& b)
    {
        if (a.size() != b.size()) return a.size() > b.size();
        return lowest(a) < lowest(b);
    });

    for (std::size_t p = 0; p < ordered.size(); ++p)
    {
        EditorCompiledLevelPart part;
        char label[32];
        std::snprintf(label, sizeof(label), "compiled_%03zu", p);
        part.label = label;
        EditorStaticAssetGeometry& geometry = part.geometry;
        geometry.assetId = part.label;
        geometry.status = EditorStaticGeometryDecodeStatus::Decoded;
        std::map<std::uint16_t, std::size_t> meshOfShader;
        std::vector<std::unordered_map<std::uint64_t, std::uint32_t>> remaps;
        std::set<std::uint32_t> visuals, sectors;
        for (std::uint32_t c : ordered[p])
        {
            const std::uint32_t position = candidates[c];
            const std::uint32_t number = order[position];
            const std::uint32_t v = visualOf(number);
            const std::uint32_t i = (number - firstTriangle[v]) * 3u;
            const EditorCompiledLevelVisual& visual = level.visuals[v];
            const CompiledTriangle& t = triangles[position];
            visuals.insert(visual.chunk);
            if (visual.sector != EditorCompiledLevelNoSector) sectors.insert(visual.sector);
            ++part.triangles;
            if (covered[position] == 4) ++part.partialTriangles;
            if (covered[position] == 2) ++part.keptMovedTriangles;
            auto slot = meshOfShader.find(visual.shader);
            if (slot == meshOfShader.end())
            {
                EditorHistoricalSurface surface;
                SplitEditorCompiledShader(level.shaders[visual.shader], surface.shader, surface.texture);
                surface.name = "compiled " + std::to_string(visual.shader) + ": " + level.shaders[visual.shader];
                surface.textureCoordinateSets = 1;
                geometry.surfaces.push_back(std::move(surface));
                EditorStaticMeshGeometry mesh;
                mesh.meshId = "shader" + std::to_string(visual.shader);
                mesh.name = level.shaders[visual.shader];
                geometry.meshes.push_back(std::move(mesh));
                remaps.emplace_back();
                slot = meshOfShader.emplace(visual.shader, geometry.meshes.size() - 1).first;
            }
            EditorStaticMeshGeometry& mesh = geometry.meshes[slot->second];
            auto& remap = remaps[slot->second];
            const auto& vertices = level.vertexBuffers[visual.vertexBuffer];
            const auto& indices = level.indexBuffers[visual.indexBuffer];
            const auto vertexOf = [&](int k)
            {
                const EditorCompiledVertex& source = vertices[visual.vertexBase + indices[visual.indexBase + i + k]];
                float position3[3], normal[3];
                Transform(visual, source.position, position3, false);
                Transform(visual, source.normal, normal, true);
                const float length = std::sqrt(Dot(normal, normal));
                if (length > 1e-6f)
                    for (float& value : normal) value /= length;
                else
                    for (int axis = 0; axis < 3; ++axis) normal[axis] = t.normal[axis] / 127.0f;
                EditorGeometryRenderVertex vertex;
                vertex.position = {position3[0], position3[1], position3[2]};
                vertex.normal = {normal[0], normal[1], normal[2]};
                vertex.uv = {source.uv[0], source.uv[1]};
                return vertex;
            };
            const auto add = [&](const EditorGeometryRenderVertex& vertex)
            {
                const auto index = static_cast<std::uint32_t>(mesh.buffer.renderVertices.size());
                mesh.buffer.positions.push_back(vertex.position);
                mesh.buffer.normals.push_back(vertex.normal);
                mesh.buffer.renderVertices.push_back(vertex);
                const auto& q = vertex.position;
                if (!mesh.bounds.valid) mesh.bounds = {q.x, q.y, q.z, q.x, q.y, q.z, true};
                mesh.bounds.minX = std::min(mesh.bounds.minX, q.x);
                mesh.bounds.minY = std::min(mesh.bounds.minY, q.y);
                mesh.bounds.minZ = std::min(mesh.bounds.minZ, q.z);
                mesh.bounds.maxX = std::max(mesh.bounds.maxX, q.x);
                mesh.bounds.maxY = std::max(mesh.bounds.maxY, q.y);
                mesh.bounds.maxZ = std::max(mesh.bounds.maxZ, q.z);
                return index;
            };
            const auto addTriangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c)
            {
                mesh.buffer.triangles.push_back({a, b, c});
                for (std::uint32_t k : {a, b, c}) mesh.buffer.cornerUvs.push_back(mesh.buffer.renderVertices[k].uv);
            };
            if (const auto cut = pieces.find(position); cut != pieces.end())
            {
                // The uncovered pieces, fanned, with interpolated attributes.
                const EditorGeometryRenderVertex source[3] = {vertexOf(0), vertexOf(1), vertexOf(2)};
                for (const Piece& piece : cut->second)
                {
                    std::vector<std::uint32_t> ring;
                    for (const auto& b : piece)
                    {
                        EditorGeometryRenderVertex vertex;
                        const auto mix = [&b](float x, float y, float z) { return b[0] * x + b[1] * y + b[2] * z; };
                        vertex.position = {mix(source[0].position.x, source[1].position.x, source[2].position.x),
                            mix(source[0].position.y, source[1].position.y, source[2].position.y),
                            mix(source[0].position.z, source[1].position.z, source[2].position.z)};
                        float normal[3] = {mix(source[0].normal.x, source[1].normal.x, source[2].normal.x),
                            mix(source[0].normal.y, source[1].normal.y, source[2].normal.y),
                            mix(source[0].normal.z, source[1].normal.z, source[2].normal.z)};
                        const float length = std::sqrt(Dot(normal, normal));
                        if (length > 1e-6f)
                            for (float& value : normal) value /= length;
                        vertex.normal = {normal[0], normal[1], normal[2]};
                        vertex.uv = {mix(source[0].uv.u, source[1].uv.u, source[2].uv.u),
                            mix(source[0].uv.v, source[1].uv.v, source[2].uv.v)};
                        ring.push_back(add(vertex));
                    }
                    for (std::size_t j = 1; j + 1 < ring.size(); ++j)
                    {
                        addTriangle(ring[0], ring[j], ring[j + 1]);
                        ++stats.pieceTriangles;
                    }
                }
                continue;
            }
            std::uint32_t corner[3];
            for (int k = 0; k < 3; ++k)
            {
                const std::uint64_t key = (std::uint64_t(v) << 32) | indices[visual.indexBase + i + k];
                const auto existing = remap.find(key);
                corner[k] = existing != remap.end() ? existing->second : remap.emplace(key, add(vertexOf(k))).first->second;
            }
            addTriangle(corner[0], corner[1], corner[2]);
        }
        for (std::size_t m = 0; m < geometry.meshes.size(); ++m)
        {
            EditorStaticMeshGeometry& mesh = geometry.meshes[m];
            mesh.buffer.renderTriangles = mesh.buffer.triangles;
            mesh.buffer.normalStatus = EditorGeometryNormalStatus::NormalsAvailable;
            mesh.faceSurfaces.assign(mesh.buffer.triangles.size(), static_cast<std::uint32_t>(m));
            mesh.uvStatus = EditorMeshUvStatus::Available;
            mesh.uvMapCount = 1;
            mesh.sourceVertexCount = mesh.renderVertexCount = mesh.buffer.renderVertices.size();
            geometry.totalVertices += mesh.sourceVertexCount;
            geometry.totalRenderVertices += mesh.renderVertexCount;
            geometry.totalTriangles += mesh.buffer.triangles.size();
            ++geometry.normalsAvailableMeshes;
            ++geometry.uvMeshes;
            if (!part.bounds.valid) part.bounds = mesh.bounds;
            part.bounds.minX = std::min(part.bounds.minX, mesh.bounds.minX);
            part.bounds.minY = std::min(part.bounds.minY, mesh.bounds.minY);
            part.bounds.minZ = std::min(part.bounds.minZ, mesh.bounds.minZ);
            part.bounds.maxX = std::max(part.bounds.maxX, mesh.bounds.maxX);
            part.bounds.maxY = std::max(part.bounds.maxY, mesh.bounds.maxY);
            part.bounds.maxZ = std::max(part.bounds.maxZ, mesh.bounds.maxZ);
        }
        part.visuals.assign(visuals.begin(), visuals.end());
        part.sectors.assign(sectors.begin(), sectors.end());
        result.parts.push_back(std::move(part));
    }
    stats.parts = result.parts.size();
    return result;
}
