#include "editor_assets/EditorOgfModel.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace
{
constexpr std::uint32_t OgfHeader = 1, OgfTexture = 2, OgfVertices = 3, OgfIndices = 4,
    OgfChildren = 9;
constexpr std::uint32_t CompressedChunk = 0x80000000u;
constexpr std::uint32_t OneLink = 0x12071980u;        // OGF_VERTEXFORMAT_FVF_1L
constexpr std::uint32_t TwoLink = 2u * 0x12071980u;   // OGF_VERTEXFORMAT_FVF_2L
constexpr std::size_t OneLinkBytes = 60;              // vertBoned1W
constexpr std::size_t TwoLinkBytes = 64;              // vertBoned2W
constexpr std::size_t HeaderBytes = 44;               // ogf_header

struct Chunk
{
    std::uint32_t id = 0;
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
};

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

float F32(const std::uint8_t* data)
{
    float value = 0.0f;
    std::memcpy(&value, data, 4);
    return value;
}

struct Child
{
    std::string texture;
    std::string shader;
    std::uint32_t format = 0;
    std::size_t vertexCount = 0;
    const std::uint8_t* vertices = nullptr;
    std::size_t indexCount = 0;
    const std::uint8_t* indices = nullptr;
};

bool Fail(std::string& reason, const char* message)
{
    reason = message;
    return false;
}

bool ReadString(const Chunk& chunk, std::size_t& at, std::string& value)
{
    const void* end = at < chunk.size ? std::memchr(chunk.data + at, 0, chunk.size - at) : nullptr;
    if (!end) return false;
    const std::size_t length = static_cast<const std::uint8_t*>(end) - (chunk.data + at);
    value.assign(reinterpret_cast<const char*>(chunk.data + at), length);
    at += length + 1;
    return true;
}

bool ReadHeader(const std::vector<Chunk>& chunks, std::uint8_t& version, std::uint8_t& type,
    EditorRenderBounds* bounds, std::string& reason)
{
    const Chunk* header = Find(chunks, OgfHeader);
    if (!header || header->size < HeaderBytes) return Fail(reason, "OGF_HEADER is absent or short.");
    version = header->data[0];
    type = header->data[1];
    if (version != EditorOgfFormatVersion) return Fail(reason, "OGF format version is not 4.");
    if (bounds)
    {
        float box[6];
        for (int i = 0; i < 6; ++i) box[i] = F32(header->data + 4 + 4 * i);
        for (float value : box)
            if (!std::isfinite(value)) return Fail(reason, "OGF_HEADER bounds are not finite.");
        *bounds = {box[0], box[1], box[2], box[3], box[4], box[5], box[0] <= box[3] &&
            box[1] <= box[4] && box[2] <= box[5]};
    }
    return true;
}

bool ReadChild(const Chunk& source, Child& child, std::string& reason, const EditorOgfLimits& limits)
{
    std::vector<Chunk> chunks;
    if (!ReadChunks(source.data, source.size, chunks)) return Fail(reason, "OGF child chunk table is truncated.");
    for (const Chunk& chunk : chunks)
        if (chunk.id & CompressedChunk) return Fail(reason, "Compressed OGF chunks are not supported.");
    std::uint8_t version = 0, type = 0;
    if (!ReadHeader(chunks, version, type, nullptr, reason)) return false;
    if (type != static_cast<std::uint8_t>(EditorOgfModelType::SkeletonGeometry) &&
        type != static_cast<std::uint8_t>(EditorOgfModelType::SkeletonGeometryProgressive))
        return Fail(reason, "OGF child is not skeleton geometry.");
    const Chunk* texture = Find(chunks, OgfTexture);
    std::size_t at = 0;
    if (!texture || !ReadString(*texture, at, child.texture) || !ReadString(*texture, at, child.shader))
        return Fail(reason, "OGF_TEXTURE is absent or malformed.");
    const Chunk* vertices = Find(chunks, OgfVertices);
    if (!vertices || vertices->size < 8) return Fail(reason, "OGF_VERTICES is absent.");
    std::uint32_t count = 0;
    std::memcpy(&child.format, vertices->data, 4);
    std::memcpy(&count, vertices->data + 4, 4);
    const std::size_t stride = child.format == OneLink ? OneLinkBytes :
        child.format == TwoLink ? TwoLinkBytes : 0;
    if (!stride) return Fail(reason, "OGF vertex format is not 1-link or 2-link skinning.");
    if (count == 0 || count > limits.maximumVertices ||
        vertices->size - 8 != static_cast<std::size_t>(count) * stride)
        return Fail(reason, "OGF_VERTICES count does not match its size.");
    child.vertexCount = count;
    child.vertices = vertices->data + 8;
    const Chunk* indices = Find(chunks, OgfIndices);
    if (!indices || indices->size < 4) return Fail(reason, "OGF_INDICES is absent.");
    std::memcpy(&count, indices->data, 4);
    if (count == 0 || count % 3 || count > limits.maximumIndices ||
        indices->size - 4 != static_cast<std::size_t>(count) * 2)
        return Fail(reason, "OGF_INDICES count does not match its size.");
    child.indexCount = count;
    child.indices = indices->data + 4;
    for (std::size_t i = 0; i < child.indexCount; ++i)
    {
        std::uint16_t index = 0;
        std::memcpy(&index, child.indices + 2 * i, 2);
        if (index >= child.vertexCount) return Fail(reason, "OGF index is out of range.");
    }
    return true;
}

bool ReadModel(const std::uint8_t* data, std::size_t size, EditorOgfSummary& summary,
    std::vector<Child>& children, const EditorOgfLimits& limits)
{
    summary = {};
    children.clear();
    std::vector<Chunk> chunks;
    if (!ReadChunks(data, size, chunks)) return Fail(summary.reason, "OGF chunk table is truncated.");
    for (const Chunk& chunk : chunks)
        if (chunk.id & CompressedChunk) return Fail(summary.reason, "Compressed OGF chunks are not supported.");
    if (!ReadHeader(chunks, summary.formatVersion, summary.type, &summary.bounds, summary.reason))
        return false;
    if (summary.type != static_cast<std::uint8_t>(EditorOgfModelType::SkeletonRigid) &&
        summary.type != static_cast<std::uint8_t>(EditorOgfModelType::SkeletonAnimated))
        return Fail(summary.reason, "Only skeleton models (rigid or animated) are drawn.");
    const Chunk* list = Find(chunks, OgfChildren);
    std::vector<Chunk> childChunks;
    if (!list || !ReadChunks(list->data, list->size, childChunks) || childChunks.empty() ||
        childChunks.size() > limits.maximumChildren)
        return Fail(summary.reason, "OGF_CHILDREN is absent, empty or malformed.");
    for (const Chunk& chunk : childChunks)
    {
        Child child;
        if (!ReadChild(chunk, child, summary.reason, limits)) return false;
        summary.vertices += child.vertexCount;
        summary.triangles += child.indexCount / 3;
        children.push_back(std::move(child));
    }
    summary.children = children.size();
    summary.supported = true;
    return true;
}
}

const char* ToString(EditorOgfModelType value)
{
    switch (value)
    {
    case EditorOgfModelType::Normal: return "MT_NORMAL";
    case EditorOgfModelType::Hierarchy: return "MT_HIERRARHY";
    case EditorOgfModelType::Progressive: return "MT_PROGRESSIVE";
    case EditorOgfModelType::SkeletonAnimated: return "MT_SKELETON_ANIM";
    case EditorOgfModelType::SkeletonGeometryProgressive: return "MT_SKELETON_GEOMDEF_PM";
    case EditorOgfModelType::SkeletonGeometry: return "MT_SKELETON_GEOMDEF_ST";
    case EditorOgfModelType::Lod: return "MT_LOD";
    case EditorOgfModelType::Tree: return "MT_TREE";
    case EditorOgfModelType::ParticleEffect: return "MT_PARTICLE_EFFECT";
    case EditorOgfModelType::ParticleGroup: return "MT_PARTICLE_GROUP";
    case EditorOgfModelType::SkeletonRigid: return "MT_SKELETON_RIGID";
    }
    return "unknown";
}

bool ReadEditorOgfSummary(const std::uint8_t* data, std::size_t size,
    EditorOgfSummary& summary, const EditorOgfLimits& limits)
{
    std::vector<Child> children;
    return ReadModel(data, size, summary, children, limits);
}

EditorStaticGeometryDecodeStatus DecodeEditorOgfModel(const std::uint8_t* data,
    std::size_t size, EditorStaticAssetGeometry& geometry, std::string* reason,
    const EditorOgfLimits& limits)
{
    EditorOgfSummary summary;
    std::vector<Child> children;
    if (!ReadModel(data, size, summary, children, limits))
    {
        if (reason) *reason = summary.reason;
        return summary.formatVersion == EditorOgfFormatVersion && !summary.reason.empty() &&
            summary.reason.find("Only skeleton") == 0 ?
            EditorStaticGeometryDecodeStatus::Unsupported : EditorStaticGeometryDecodeStatus::Malformed;
    }
    EditorStaticAssetGeometry result;
    result.assetId = geometry.assetId;
    result.sourceRelativeFile = geometry.sourceRelativeFile;
    for (std::size_t c = 0; c < children.size(); ++c)
    {
        const Child& child = children[c];
        EditorHistoricalSurface surface;
        surface.name = "child " + std::to_string(c) + ": " + child.texture;
        surface.shader = child.shader;
        surface.texture = child.texture;
        surface.textureCoordinateSets = 1;
        result.surfaces.push_back(std::move(surface));

        EditorStaticMeshGeometry mesh;
        mesh.meshId = "child" + std::to_string(c);
        mesh.name = child.texture;
        const std::size_t stride = child.format == OneLink ? OneLinkBytes : TwoLinkBytes;
        const std::size_t offset = child.format == OneLink ? 0 : 4;  // 2-link: two u16 bones first
        const std::size_t uvOffset = child.format == OneLink ? 48 : 56;
        mesh.buffer.positions.reserve(child.vertexCount);
        mesh.buffer.renderVertices.reserve(child.vertexCount);
        for (std::size_t v = 0; v < child.vertexCount; ++v)
        {
            const std::uint8_t* vertex = child.vertices + v * stride;
            const EditorGeometryPosition position{F32(vertex + offset), F32(vertex + offset + 4),
                F32(vertex + offset + 8)};
            const EditorGeometryNormal normal{F32(vertex + offset + 12), F32(vertex + offset + 16),
                F32(vertex + offset + 20)};
            const EditorGeometryUv uv{F32(vertex + uvOffset), F32(vertex + uvOffset + 4)};
            if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
                !std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z) ||
                !std::isfinite(uv.u) || !std::isfinite(uv.v))
            {
                if (reason) *reason = "OGF vertex is not finite.";
                return EditorStaticGeometryDecodeStatus::Malformed;
            }
            mesh.buffer.positions.push_back(position);
            mesh.buffer.normals.push_back(normal);
            mesh.buffer.renderVertices.push_back({position, normal, uv});
            if (!mesh.bounds.valid)
                mesh.bounds = {position.x, position.y, position.z, position.x, position.y, position.z, true};
            mesh.bounds.minX = (std::min)(mesh.bounds.minX, position.x);
            mesh.bounds.minY = (std::min)(mesh.bounds.minY, position.y);
            mesh.bounds.minZ = (std::min)(mesh.bounds.minZ, position.z);
            mesh.bounds.maxX = (std::max)(mesh.bounds.maxX, position.x);
            mesh.bounds.maxY = (std::max)(mesh.bounds.maxY, position.y);
            mesh.bounds.maxZ = (std::max)(mesh.bounds.maxZ, position.z);
        }
        const std::size_t triangles = child.indexCount / 3;
        mesh.buffer.triangles.reserve(triangles);
        mesh.buffer.cornerUvs.reserve(child.indexCount);
        for (std::size_t t = 0; t < triangles; ++t)
        {
            std::uint16_t index[3];
            std::memcpy(index, child.indices + 6 * t, 6);
            mesh.buffer.triangles.push_back({index[0], index[1], index[2]});
            for (std::uint16_t corner : index)
                mesh.buffer.cornerUvs.push_back(mesh.buffer.renderVertices[corner].uv);
            if (index[0] == index[1] || index[1] == index[2] || index[0] == index[2])
                ++mesh.degenerateTriangles;
        }
        mesh.buffer.renderTriangles = mesh.buffer.triangles;
        mesh.buffer.normalStatus = EditorGeometryNormalStatus::NormalsAvailable;
        mesh.faceSurfaces.assign(triangles, static_cast<std::uint32_t>(c));
        mesh.uvStatus = EditorMeshUvStatus::Available;
        mesh.uvMapCount = 1;
        mesh.sourceVertexCount = child.vertexCount;
        mesh.renderVertexCount = child.vertexCount;
        result.totalVertices += child.vertexCount;
        result.totalRenderVertices += child.vertexCount;
        result.totalTriangles += triangles;
        result.degenerateTriangles += mesh.degenerateTriangles;
        ++result.normalsAvailableMeshes;
        ++result.uvMeshes;
        result.meshes.push_back(std::move(mesh));
    }
    result.status = EditorStaticGeometryDecodeStatus::Decoded;
    geometry = std::move(result);
    if (reason) reason->clear();
    return EditorStaticGeometryDecodeStatus::Decoded;
}
