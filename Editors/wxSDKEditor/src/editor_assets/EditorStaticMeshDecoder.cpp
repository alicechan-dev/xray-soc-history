#include "editor_assets/EditorStaticMeshDecoder.h"

#include "editor_assets/EditorCompiledLevel.h"
#include "editor_assets/EditorOgfModel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>

namespace
{
constexpr std::uint32_t ObjectBody = 0x7777;
constexpr std::uint32_t ObjectFlags = 0x0903;
constexpr std::uint32_t ObjectMeshes = 0x0910;
constexpr std::uint32_t MeshVersion = 0x1000;
constexpr std::uint32_t MeshName = 0x1001;
constexpr std::uint32_t MeshFlags = 0x1002;
constexpr std::uint32_t MeshBounds = 0x1004;
constexpr std::uint32_t MeshVertices = 0x1005;
constexpr std::uint32_t MeshFaces = 0x1006;
constexpr std::uint32_t MeshSmoothingGroups = 0x1013;
constexpr std::uint32_t MeshVMaps0 = 0x1007;
constexpr std::uint32_t MeshVMRefs = 0x1008;
constexpr std::uint32_t MeshSurfaceFaces = 0x1009;
constexpr std::uint32_t MeshVMaps1 = 0x1011;
constexpr std::uint32_t MeshVMaps2 = 0x1012;
constexpr std::uint64_t MaximumSurfaceChunkBytes = 4ull * 1024ull * 1024ull;
constexpr std::size_t MaximumVMapEntriesPerMesh = 16u * 1024u * 1024u;

// One st_VMapPt (vmap_index, index) from EMESH_CHUNK_VMREFS.
struct VMapPoint
{
    std::int32_t map = -1;
    std::int32_t index = -1;
};

int VMapsPriority(std::uint32_t chunkId)
{
    return chunkId == MeshVMaps2 ? 3 : chunkId == MeshVMaps1 ? 2 : 1;
}

// Only what the UV rule needs: type and, for UV maps, the coordinates.
struct VMap
{
    std::uint8_t type = 0;
    std::uint8_t dimension = 2;
    std::vector<float> values;
    std::uint32_t records = 0;
};
constexpr std::uint16_t SupportedMeshVersion = 0x0011;

struct Chunk
{
    std::uint32_t id = 0;
    std::uint64_t begin = 0;
    std::uint64_t size = 0;
};

// The whole source (already bounded by maximumFileSize) is read once; the
// parser then reads values from memory.  Seeking the stream for every
// 4-byte value made per-corner VMREF and SFACE parsing several times slower
// than the file read itself.
class Reader
{
public:
    Reader(const std::filesystem::path& path, std::uint64_t size)
    {
        if (size > static_cast<std::uint64_t>(
                std::numeric_limits<std::streamsize>::max())) return;
        std::ifstream stream(path, std::ios::binary);
        if (!stream) return;
        bytes_.resize(static_cast<std::size_t>(size));
        good_ = bytes_.empty() || static_cast<bool>(stream.read(
            reinterpret_cast<char*>(bytes_.data()),
            static_cast<std::streamsize>(bytes_.size())));
        if (!good_) bytes_.clear();
    }

    bool Good() const { return good_; }
    bool Read(std::uint64_t offset, void* target, std::size_t size)
    {
        if (offset > bytes_.size() || size > bytes_.size() - offset) return false;
        if (size != 0) std::memcpy(target, bytes_.data() + offset, size);
        return true;
    }
    bool U8(std::uint64_t offset, std::uint8_t& value)
    { return Read(offset, &value, sizeof(value)); }
    bool U16(std::uint64_t offset, std::uint16_t& value)
    {
        std::array<unsigned char, 2> bytes{};
        if (!Read(offset, bytes.data(), bytes.size())) return false;
        value = static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
        return true;
    }
    bool U32(std::uint64_t offset, std::uint32_t& value)
    {
        std::array<unsigned char, 4> bytes{};
        if (!Read(offset, bytes.data(), bytes.size())) return false;
        value = static_cast<std::uint32_t>(bytes[0]) |
            (static_cast<std::uint32_t>(bytes[1]) << 8) |
            (static_cast<std::uint32_t>(bytes[2]) << 16) |
            (static_cast<std::uint32_t>(bytes[3]) << 24);
        return true;
    }
    bool S32(std::uint64_t offset, std::int32_t& value)
    {
        std::uint32_t bits = 0;
        if (!U32(offset, bits)) return false;
        std::memcpy(&value, &bits, sizeof(value));
        return true;
    }
    bool Float(std::uint64_t offset, float& value)
    {
        std::uint32_t bits = 0;
        if (!U32(offset, bits)) return false;
        std::memcpy(&value, &bits, sizeof(value));
        return true;
    }
    bool CString(std::uint64_t& offset, std::uint64_t end,
        std::string& value)
    {
        value.clear();
        while (offset < end && value.size() < 16 * 1024)
        {
            char ch = 0;
            if (!Read(offset++, &ch, 1)) return false;
            if (ch == 0) return true;
            value.push_back(ch);
        }
        return false;
    }

private:
    std::vector<std::uint8_t> bytes_;
    bool good_ = false;
};

bool ReadChunk(Reader& reader, std::uint64_t offset, std::uint64_t end,
    Chunk& chunk)
{
    std::uint32_t size = 0;
    if (offset > end || end - offset < 8 ||
        !reader.U32(offset, chunk.id) || !reader.U32(offset + 4, size))
        return false;
    chunk.begin = offset + 8;
    chunk.size = size;
    return chunk.begin <= end && chunk.size <= end - chunk.begin;
}

bool IsInside(const std::filesystem::path& root,
    const std::filesystem::path& candidate)
{
    auto r = root.begin();
    auto c = candidate.begin();
    for (; r != root.end(); ++r, ++c)
        if (c == candidate.end() ||
            std::filesystem::path(*r).compare(*c) != 0)
            return false;
    return true;
}

bool AddSize(std::size_t& total, std::size_t count, std::size_t element,
    std::size_t maximum)
{
    if (count != 0 && element > maximum / count) return false;
    const std::size_t bytes = count * element;
    if (total > maximum - bytes) return false;
    total += bytes;
    return true;
}

void Include(EditorRenderBounds& bounds, const EditorGeometryPosition& point)
{
    if (!bounds.valid)
    {
        bounds.minX = bounds.maxX = point.x;
        bounds.minY = bounds.maxY = point.y;
        bounds.minZ = bounds.maxZ = point.z;
        bounds.valid = true;
        return;
    }
    bounds.minX = (std::min)(bounds.minX, point.x);
    bounds.minY = (std::min)(bounds.minY, point.y);
    bounds.minZ = (std::min)(bounds.minZ, point.z);
    bounds.maxX = (std::max)(bounds.maxX, point.x);
    bounds.maxY = (std::max)(bounds.maxY, point.y);
    bounds.maxZ = (std::max)(bounds.maxZ, point.z);
}

bool NearlyEqual(float left, float right)
{
    const float scale = (std::max)(1.0f,
        (std::max)(std::fabs(left), std::fabs(right)));
    return std::fabs(left - right) <= scale * 0.001f;
}

bool BoundsMatch(const EditorRenderBounds& left,
    const EditorRenderBounds& right)
{
    return left.valid && right.valid &&
        NearlyEqual(left.minX, right.minX) &&
        NearlyEqual(left.minY, right.minY) &&
        NearlyEqual(left.minZ, right.minZ) &&
        NearlyEqual(left.maxX, right.maxX) &&
        NearlyEqual(left.maxY, right.maxY) &&
        NearlyEqual(left.maxZ, right.maxZ);
}

bool IsZeroArea(const EditorGeometryPosition& a,
    const EditorGeometryPosition& b, const EditorGeometryPosition& c)
{
    const double abx = static_cast<double>(b.x) - a.x;
    const double aby = static_cast<double>(b.y) - a.y;
    const double abz = static_cast<double>(b.z) - a.z;
    const double acx = static_cast<double>(c.x) - a.x;
    const double acy = static_cast<double>(c.y) - a.y;
    const double acz = static_cast<double>(c.z) - a.z;
    const double cx = aby * acz - abz * acy;
    const double cy = abz * acx - abx * acz;
    const double cz = abx * acy - aby * acx;
    return cx * cx + cy * cy + cz * cz <= 1.0e-20;
}

EditorStaticGeometryDecodeStatus Fail(
    EditorStaticGeometryDecodeStatus status, const char* message,
    std::string* reason)
{
    if (reason) *reason = message;
    return status;
}
}

EditorStaticGeometryDecodeStatus EditorStaticMeshDecoder::Decode(
    const std::filesystem::path& libraryRoot,
    const EditorRenderObjectAsset& asset,
    EditorStaticAssetGeometry& geometry, std::string* reason) const
{
    if (asset.source == EditorRenderAssetSource::CompiledLevel)
    {
        // Built once from the compiled level and the scene it complements.
        if (!asset.compiledPart)
            return Fail(EditorStaticGeometryDecodeStatus::Unsupported,
                "The compiled-level geometry has not been built.", reason);
        geometry = asset.compiledPart->geometry;
        geometry.assetId = asset.assetId;
        if (reason) reason->clear();
        return EditorStaticGeometryDecodeStatus::Decoded;
    }
    if (asset.source == EditorRenderAssetSource::GameModel)
    {
        // A spawn point's game model, under the game-data meshes folder.
        std::error_code error;
        const auto root = std::filesystem::weakly_canonical(asset.sourceRoot, error);
        const auto source = std::filesystem::weakly_canonical(
            root / std::filesystem::path(asset.sourceRelativeFile), error);
        if (error || root.empty() || !IsInside(root, source) ||
            !std::filesystem::is_regular_file(source, error))
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Game model escapes or is absent from the meshes folder.", reason);
        const auto fileSize = std::filesystem::file_size(source, error);
        if (error || fileSize > limits_.maximumFileSize)
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Game model exceeds the configured file-size limit.", reason);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fileSize));
        std::ifstream stream(source, std::ios::binary);
        if (!stream.read(reinterpret_cast<char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size())))
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Game model could not be read.", reason);
        EditorStaticAssetGeometry candidate;
        candidate.assetId = asset.assetId;
        candidate.sourceRelativeFile = asset.sourceRelativeFile;
        const EditorStaticGeometryDecodeStatus status =
            DecodeEditorOgfModel(bytes.data(), bytes.size(), candidate, reason);
        if (status == EditorStaticGeometryDecodeStatus::Decoded) geometry = std::move(candidate);
        return status;
    }
    if (asset.objectKind != EditorObjectKind::Static ||
        asset.readiness != EditorRenderAssetReadiness::StaticGeometryDecodeCandidate)
        return Fail(EditorStaticGeometryDecodeStatus::Unsupported,
            "Asset is not a supported static geometry decode candidate.", reason);

    std::error_code error;
    const auto root = std::filesystem::weakly_canonical(libraryRoot, error);
    if (error || !std::filesystem::is_directory(root, error))
        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
            "Object Library root is unavailable.", reason);
    const auto source = std::filesystem::weakly_canonical(
        root / std::filesystem::path(asset.sourceRelativeFile), error);
    if (error || !IsInside(root, source) ||
        !std::filesystem::is_regular_file(source, error))
        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
            "Geometry source escapes or is absent from the Object Library.", reason);
    const auto fileSize = std::filesystem::file_size(source, error);
    if (error || fileSize > limits_.maximumFileSize)
        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
            "Geometry source exceeds the configured file-size limit.", reason);

    std::size_t expectedBytes = 0;
    if (!AddSize(expectedBytes, asset.totalVertices,
            sizeof(EditorGeometryPosition),
            limits_.maximumDecodedBytes) ||
        !AddSize(expectedBytes, asset.totalTriangles,
            sizeof(EditorGeometryTriangle), limits_.maximumDecodedBytes) ||
        !AddSize(expectedBytes, asset.totalTriangles * 3,
            sizeof(EditorGeometryRenderVertex), limits_.maximumDecodedBytes) ||
        !AddSize(expectedBytes, asset.totalTriangles,
            sizeof(EditorGeometryTriangle), limits_.maximumDecodedBytes))
        return Fail(EditorStaticGeometryDecodeStatus::Unsupported,
            "Decoded geometry would exceed the per-asset memory limit.", reason);

    Reader reader(source, fileSize);
    Chunk outer;
    if (!reader.Good() || !ReadChunk(reader, 0, fileSize, outer) ||
        outer.id != ObjectBody)
        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
            "Object body is missing or truncated.", reason);

    Chunk meshesChunk, surfacesChunk;
    bool foundMeshes = false, foundSurfaces = false, foundFlags = false;
    std::uint32_t objectFlags = 0;
    std::uint64_t objectCursor = outer.begin;
    const std::uint64_t objectEnd = outer.begin + outer.size;
    while (objectCursor < objectEnd)
    {
        Chunk chunk;
        if (!ReadChunk(reader, objectCursor, objectEnd, chunk))
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Object chunk table is truncated.", reason);
        if (chunk.id == ObjectMeshes && !foundMeshes)
        {
            meshesChunk = chunk;
            foundMeshes = true;
        }
        else if ((chunk.id == EditorHistoricalSurfaces3Chunk ||
            chunk.id == EditorHistoricalSurfaces2Chunk ||
            chunk.id == EditorHistoricalSurfacesChunk) && !foundSurfaces)
        {
            surfacesChunk = chunk;
            foundSurfaces = true;
        }
        else if (chunk.id == ObjectFlags && !foundFlags && chunk.size >= 4)
            foundFlags = reader.U32(chunk.begin, objectFlags);
        objectCursor = chunk.begin + chunk.size;
    }
    if (!foundMeshes)
        return Fail(EditorStaticGeometryDecodeStatus::Unsupported,
            "Static object has no mesh container.", reason);

    EditorStaticAssetGeometry candidate;
    candidate.assetId = asset.assetId;
    candidate.sourceRelativeFile = asset.sourceRelativeFile;
    candidate.objectFlags = foundFlags ? objectFlags : 0u;
    // Surfaces are optional for geometry: without them every face uses the
    // fallback material, but the mesh still renders.
    if (!foundSurfaces)
        candidate.diagnostics.push_back("Object has no surface chunk.");
    else if (surfacesChunk.size > MaximumSurfaceChunkBytes)
        candidate.diagnostics.push_back("Surface chunk exceeds its size limit.");
    else
    {
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(surfacesChunk.size));
        std::string surfaceReason;
        if (!reader.Read(surfacesChunk.begin, bytes.data(), bytes.size()) ||
            !ParseEditorHistoricalSurfaces(bytes.data(), bytes.size(),
                surfacesChunk.id, candidate.surfaces, &surfaceReason))
        {
            candidate.surfaces.clear();
            candidate.diagnostics.push_back("Surface records are malformed: " + surfaceReason);
        }
    }
    std::uint64_t meshCursor = meshesChunk.begin;
    const std::uint64_t meshEnd = meshesChunk.begin + meshesChunk.size;
    std::size_t meshIndex = 0;
    while (meshCursor < meshEnd)
    {
        if (meshIndex >= limits_.maximumMeshes)
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Mesh count exceeds the configured limit.", reason);
        Chunk wrapper;
        if (!ReadChunk(reader, meshCursor, meshEnd, wrapper))
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Mesh wrapper is truncated.", reason);

        EditorStaticMeshGeometry mesh;
        mesh.meshId = "mesh:" + std::to_string(meshIndex);
        std::uint16_t version = 0;
        bool haveVersion = false;
        bool haveVertices = false;
        bool haveFaces = false;
        std::uint32_t meshFlags = 0;
        std::vector<std::uint32_t> smoothingGroups;
        std::vector<std::int32_t> cornerReferences;   // st_FaceVert::vmref
        std::vector<std::uint32_t> referenceOffsets;  // VMREFS list starts
        std::vector<VMapPoint> referencePoints;
        std::vector<VMap> vmaps;
        bool haveReferences = false, haveVMaps = false;
        int vmapsPriority = 0;
        bool vmapsMalformed = false, referencesMalformed = false;
        struct SurfaceFaces { std::string name; std::vector<std::int32_t> faces; };
        std::vector<SurfaceFaces> surfaceFaces;
        bool surfaceFacesMalformed = false;
        EditorRenderBounds serializedBounds;
        std::uint64_t cursor = wrapper.begin;
        const std::uint64_t end = wrapper.begin + wrapper.size;
        while (cursor < end)
        {
            Chunk chunk;
            if (!ReadChunk(reader, cursor, end, chunk))
                return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                    "Mesh chunk is truncated.", reason);
            const std::uint64_t chunkEnd = chunk.begin + chunk.size;
            if (chunk.id == MeshVersion)
                haveVersion = chunk.size >= 2 && reader.U16(chunk.begin, version);
            else if (chunk.id == MeshName)
            {
                std::uint64_t stringCursor = chunk.begin;
                if (!reader.CString(stringCursor, chunkEnd, mesh.name))
                    return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                        "Mesh name is malformed.", reason);
            }
            else if (chunk.id == MeshFlags)
            {
                std::uint8_t value = 0;
                if (chunk.size >= 1 && reader.U8(chunk.begin, value))
                    meshFlags = value;
            }
            else if (chunk.id == MeshBounds)
            {
                serializedBounds.valid = chunk.size == 24 &&
                    reader.Float(chunk.begin, serializedBounds.minX) &&
                    reader.Float(chunk.begin + 4, serializedBounds.minY) &&
                    reader.Float(chunk.begin + 8, serializedBounds.minZ) &&
                    reader.Float(chunk.begin + 12, serializedBounds.maxX) &&
                    reader.Float(chunk.begin + 16, serializedBounds.maxY) &&
                    reader.Float(chunk.begin + 20, serializedBounds.maxZ);
            }
            else if (chunk.id == MeshVertices)
            {
                std::uint32_t count = 0;
                if (chunk.size < 4 || !reader.U32(chunk.begin, count) ||
                    count == 0 || count > limits_.maximumVerticesPerMesh)
                    return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                        "Vertex count is empty, absent, or excessive.", reason);
                mesh.buffer.positions.reserve(count);
                std::uint64_t positionCursor = chunk.begin + 4;
                const std::uint64_t positionBytes =
                    static_cast<std::uint64_t>(count) * 12;
                if (positionBytes > chunkEnd - positionCursor)
                    return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                        "Vertex position array is truncated.", reason);
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    EditorGeometryPosition point;
                    if (!reader.Float(positionCursor, point.x) ||
                        !reader.Float(positionCursor + 4, point.y) ||
                        !reader.Float(positionCursor + 8, point.z) ||
                        !std::isfinite(point.x) || !std::isfinite(point.y) ||
                        !std::isfinite(point.z))
                        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                            "Vertex position is truncated or non-finite.", reason);
                    mesh.buffer.positions.push_back(point);
                    Include(mesh.bounds, point);
                    positionCursor += 12;
                }
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    std::uint8_t adjacency = 0;
                    if (!reader.U8(positionCursor, adjacency))
                        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                            "Vertex adjacency list is truncated.", reason);
                    ++positionCursor;
                    const std::uint64_t adjacencyBytes =
                        static_cast<std::uint64_t>(adjacency) * 4;
                    if (adjacencyBytes > chunkEnd - positionCursor)
                        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                            "Vertex adjacency list exceeds its chunk.", reason);
                    positionCursor += adjacencyBytes;
                }
                if (positionCursor != chunkEnd)
                    return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                        "Vertex chunk has unexplained trailing bytes.", reason);
                haveVertices = true;
            }
            else if (chunk.id == MeshFaces)
            {
                std::uint32_t count = 0;
                if (chunk.size < 4 || !reader.U32(chunk.begin, count) ||
                    count == 0 || count > limits_.maximumTrianglesPerMesh ||
                    chunk.size - 4 != static_cast<std::uint64_t>(count) * 24)
                    return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                        "Triangle count or face layout is invalid.", reason);
                mesh.buffer.triangles.reserve(count);
                cornerReferences.resize(static_cast<std::size_t>(count) * 3);
                std::uint64_t faceCursor = chunk.begin + 4;
                for (std::uint32_t i = 0; i < count; ++i)
                {
                    // st_Face: three st_FaceVert {int pindex; int vmref;}.
                    std::int32_t indices[3]{};
                    if (!reader.S32(faceCursor, indices[0]) ||
                        !reader.S32(faceCursor + 8, indices[1]) ||
                        !reader.S32(faceCursor + 16, indices[2]) ||
                        !reader.S32(faceCursor + 4, cornerReferences[i * 3]) ||
                        !reader.S32(faceCursor + 12, cornerReferences[i * 3 + 1]) ||
                        !reader.S32(faceCursor + 20, cornerReferences[i * 3 + 2]))
                        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                            "Face record is truncated.", reason);
                    for (std::int32_t index : indices)
                        if (index < 0 || static_cast<std::size_t>(index) >=
                                mesh.buffer.positions.size())
                            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                                "Face contains an out-of-range vertex index.", reason);
                    EditorGeometryTriangle triangle{
                        static_cast<std::uint32_t>(indices[0]),
                        static_cast<std::uint32_t>(indices[1]),
                        static_cast<std::uint32_t>(indices[2])};
                    if (triangle.a == triangle.b || triangle.b == triangle.c ||
                        triangle.c == triangle.a)
                        ++mesh.degenerateTriangles;
                    if (IsZeroArea(mesh.buffer.positions[triangle.a],
                            mesh.buffer.positions[triangle.b],
                            mesh.buffer.positions[triangle.c]))
                        ++mesh.zeroAreaTriangles;
                    mesh.buffer.triangles.push_back(triangle);
                    faceCursor += 24;
                }
                haveFaces = true;
            }
            else if (chunk.id == MeshVMRefs)
            {
                // EMESH_CHUNK_VMREFS: u32 count; per list u8 n, n * st_VMapPt.
                std::uint32_t count = 0;
                std::uint64_t at = chunk.begin + 4;
                referencesMalformed = chunk.size < 4 || !reader.U32(chunk.begin, count) ||
                    count > limits_.maximumVerticesPerMesh * 3;
                referenceOffsets.clear();
                referencePoints.clear();
                for (std::uint32_t i = 0; i < count && !referencesMalformed; ++i)
                {
                    std::uint8_t entries = 0;
                    referenceOffsets.push_back(static_cast<std::uint32_t>(referencePoints.size()));
                    if (at >= chunkEnd || !reader.U8(at, entries) ||
                        static_cast<std::uint64_t>(entries) * 8 > chunkEnd - at - 1 ||
                        referencePoints.size() + entries > MaximumVMapEntriesPerMesh)
                    { referencesMalformed = true; break; }
                    ++at;
                    for (std::uint8_t e = 0; e < entries; ++e, at += 8)
                    {
                        VMapPoint point;
                        reader.S32(at, point.map);
                        reader.S32(at + 4, point.index);
                        referencePoints.push_back(point);
                    }
                }
                referenceOffsets.push_back(static_cast<std::uint32_t>(referencePoints.size()));
                referencesMalformed = referencesMalformed || at != chunkEnd;
                haveReferences = !referencesMalformed;
            }
            else if (chunk.id == MeshSurfaceFaces)
            {
                // EMESH_CHUNK_SFACE: u16 count; per surface: name, u32 n, n ints.
                std::uint16_t count = 0;
                std::uint64_t at = chunk.begin + 2;
                surfaceFacesMalformed = chunk.size < 2 || !reader.U16(chunk.begin, count);
                for (std::uint16_t i = 0; i < count && !surfaceFacesMalformed; ++i)
                {
                    SurfaceFaces record;
                    std::uint32_t faces = 0;
                    if (!reader.CString(at, chunkEnd, record.name) ||
                        chunkEnd - at < 4 || !reader.U32(at, faces) ||
                        static_cast<std::uint64_t>(faces) * 4 > chunkEnd - at - 4 ||
                        faces > limits_.maximumTrianglesPerMesh)
                    { surfaceFacesMalformed = true; break; }
                    at += 4;
                    record.faces.resize(faces);
                    for (std::uint32_t f = 0; f < faces; ++f, at += 4)
                        reader.S32(at, record.faces[f]);
                    surfaceFaces.push_back(std::move(record));
                }
                surfaceFacesMalformed = surfaceFacesMalformed || at != chunkEnd;
            }
            else if ((chunk.id == MeshVMaps2 || chunk.id == MeshVMaps1 ||
                chunk.id == MeshVMaps0) && VMapsPriority(chunk.id) > vmapsPriority)
            {
                // CEditableMesh::LoadMesh prefers VMAPS_2, then VMAPS_1, then
                // VMAPS_0, whatever their order in the file.
                vmapsPriority = VMapsPriority(chunk.id);
                vmaps.clear();
                // EMESH_CHUNK_VMAPS_2: name, u8 dim, u8 polymap, u8 type,
                // u32 n, n*dim floats, n vertex ints, [n polygon ints].
                // VMAPS_1: name, u8 dim, u8 type, u32 n, n*dim floats.
                // VMAPS_0: name, u32 n, n*2 floats (UV).
                std::uint32_t count = 0;
                std::uint64_t at = chunk.begin + 4;
                vmapsMalformed = chunk.size < 4 || !reader.U32(chunk.begin, count) ||
                    count > 256;
                std::size_t totalValues = 0;
                for (std::uint32_t i = 0; i < count && !vmapsMalformed; ++i)
                {
                    VMap map;
                    std::string name;
                    std::uint8_t polymap = 0;
                    if (!reader.CString(at, chunkEnd, name)) { vmapsMalformed = true; break; }
                    if (chunk.id == MeshVMaps2)
                    {
                        if (chunkEnd - at < 7 || !reader.U8(at, map.dimension) ||
                            !reader.U8(at + 1, polymap) || !reader.U8(at + 2, map.type) ||
                            !reader.U32(at + 3, map.records)) { vmapsMalformed = true; break; }
                        at += 7;
                    }
                    else if (chunk.id == MeshVMaps1)
                    {
                        if (chunkEnd - at < 6 || !reader.U8(at, map.dimension) ||
                            !reader.U8(at + 1, map.type) || !reader.U32(at + 2, map.records))
                        { vmapsMalformed = true; break; }
                        at += 6;
                    }
                    else
                    {
                        if (chunkEnd - at < 4 || !reader.U32(at, map.records))
                        { vmapsMalformed = true; break; }
                        at += 4;
                        map.dimension = 2;
                        map.type = 0;
                    }
                    if (map.dimension == 0 || map.dimension > 4)
                    { vmapsMalformed = true; break; }
                    const std::uint64_t valueBytes =
                        static_cast<std::uint64_t>(map.records) * map.dimension * 4;
                    std::uint64_t extra = 0;
                    if (chunk.id == MeshVMaps2)
                        extra = static_cast<std::uint64_t>(map.records) * 4 *
                            (polymap ? 2 : 1);
                    if (valueBytes > chunkEnd - at || extra > chunkEnd - at - valueBytes)
                    { vmapsMalformed = true; break; }
                    // Only 2D UV maps are kept; weight maps are skipped exactly
                    // as the historical render/export code skips them.
                    if (map.type == 0 && map.dimension == 2)
                    {
                        totalValues += static_cast<std::size_t>(map.records) * 2;
                        if (totalValues > MaximumVMapEntriesPerMesh * 2)
                        { vmapsMalformed = true; break; }
                        map.values.resize(static_cast<std::size_t>(map.records) * 2);
                        if (!map.values.empty() &&
                            !reader.Read(at, map.values.data(), map.values.size() * 4))
                        { vmapsMalformed = true; break; }
                    }
                    at += valueBytes + extra;
                    vmaps.push_back(std::move(map));
                }
                vmapsMalformed = vmapsMalformed || at != chunkEnd;
                haveVMaps = !vmapsMalformed;
            }
            else if (chunk.id == MeshSmoothingGroups)
            {
                if (chunk.size % 4 != 0)
                    return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                        "Smoothing-group chunk size is invalid.", reason);
                smoothingGroups.resize(static_cast<std::size_t>(chunk.size / 4));
                for (std::size_t i = 0; i < smoothingGroups.size(); ++i)
                    if (!reader.U32(chunk.begin + i * 4, smoothingGroups[i]))
                        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                            "Smoothing-group chunk is truncated.", reason);
            }
            cursor = chunkEnd;
        }

        if (!haveVersion || version != SupportedMeshVersion)
            return Fail(EditorStaticGeometryDecodeStatus::Unsupported,
                "Mesh version is absent or unsupported.", reason);
        if (!haveVertices || !haveFaces)
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Required static vertex or face chunk is absent.", reason);
        mesh.boundsMismatch = serializedBounds.valid &&
            !BoundsMatch(serializedBounds, mesh.bounds);
        mesh.sourceVertexCount = mesh.buffer.positions.size();
        mesh.smoothingGroupsAreMasks = (meshFlags & (1u << 2)) != 0;
        mesh.smoothingGroupsPresent = !smoothingGroups.empty();
        if (smoothingGroups.empty())
            smoothingGroups.assign(mesh.buffer.triangles.size(),
                mesh.smoothingGroupsAreMasks ? 0u : 0xffffffffu);
        if (smoothingGroups.size() != mesh.buffer.triangles.size())
            return Fail(EditorStaticGeometryDecodeStatus::Malformed,
                "Smoothing-group count does not match triangle count.", reason);
        mesh.zeroSmoothingGroupFaces=static_cast<std::size_t>(std::count(
            smoothingGroups.begin(),smoothingGroups.end(),0u));
        {
            std::vector<std::uint32_t> distinct=smoothingGroups;
            std::sort(distinct.begin(),distinct.end());
            distinct.erase(std::unique(distinct.begin(),distinct.end()),distinct.end());
            mesh.distinctSmoothingGroups=distinct.size();
        }
        // Corner UVs: build-1935 EditMeshRender.cpp / ExportObjectOGF.cpp take
        // the first vmtUV entry of m_VMRefs[face.pv[k].vmref] (one texture
        // stage), skipping weight maps.  Any unusable corner leaves the
        // whole mesh without UVs so its surfaces fall back.
        mesh.uvMapCount = static_cast<std::size_t>(std::count_if(vmaps.begin(),
            vmaps.end(), [](const VMap& map) { return map.type == 0 && map.dimension == 2; }));
        mesh.uvStatus = EditorMeshUvStatus::Available;
        if (!haveReferences || !haveVMaps)
            mesh.uvStatus = referencesMalformed || vmapsMalformed ?
                EditorMeshUvStatus::Invalid : EditorMeshUvStatus::Missing;
        else
        {
            mesh.buffer.cornerUvs.resize(cornerReferences.size());
            const std::size_t referenceCount = referenceOffsets.size() - 1;
            for (std::size_t corner = 0; corner < cornerReferences.size() &&
                mesh.uvStatus == EditorMeshUvStatus::Available; ++corner)
            {
                const std::int32_t reference = cornerReferences[corner];
                if (reference < 0 || static_cast<std::size_t>(reference) >= referenceCount)
                { mesh.uvStatus = EditorMeshUvStatus::Invalid; break; }
                bool found = false;
                for (std::uint32_t entry = referenceOffsets[reference];
                    entry < referenceOffsets[reference + 1]; ++entry)
                {
                    const VMapPoint& point = referencePoints[entry];
                    if (point.map < 0 || static_cast<std::size_t>(point.map) >= vmaps.size())
                    { mesh.uvStatus = EditorMeshUvStatus::Invalid; break; }
                    const VMap& map = vmaps[point.map];
                    if (map.type != 0) continue;
                    if (map.dimension != 2 || point.index < 0 ||
                        static_cast<std::uint32_t>(point.index) >= map.records)
                    { mesh.uvStatus = EditorMeshUvStatus::Invalid; break; }
                    const float u = map.values[static_cast<std::size_t>(point.index) * 2];
                    const float v = map.values[static_cast<std::size_t>(point.index) * 2 + 1];
                    if (!std::isfinite(u) || !std::isfinite(v))
                    { mesh.uvStatus = EditorMeshUvStatus::Invalid; break; }
                    mesh.buffer.cornerUvs[corner] = {u, v};
                    found = true;
                    break;
                }
                if (!found && mesh.uvStatus == EditorMeshUvStatus::Available)
                    mesh.uvStatus = EditorMeshUvStatus::Missing;
            }
            if (mesh.uvStatus != EditorMeshUvStatus::Available)
                mesh.buffer.cornerUvs.clear();
        }
        if (mesh.uvStatus == EditorMeshUvStatus::Available) ++candidate.uvMeshes;
        else
        {
            ++candidate.uvFailedMeshes;
            candidate.diagnostics.push_back(mesh.meshId + " UVs are " +
                ToString(mesh.uvStatus) + "; its surfaces use the fallback material.");
        }

        // Face-to-surface: EMESH_CHUNK_SFACE lists face indices per surface
        // name, matched to the object's surfaces by exact name
        // (CEditableObject::FindSurfaceByName).
        mesh.faceSurfaces.assign(mesh.buffer.triangles.size(), EditorUnassignedSurface);
        if (surfaceFacesMalformed)
            candidate.diagnostics.push_back(mesh.meshId + " surface-face records are malformed.");
        else for (const SurfaceFaces& record : surfaceFaces)
        {
            std::uint32_t surface = EditorUnassignedSurface;
            for (std::size_t i = 0; i < candidate.surfaces.size(); ++i)
                if (candidate.surfaces[i].name == record.name)
                { surface = static_cast<std::uint32_t>(i); break; }
            if (surface == EditorUnassignedSurface) { ++mesh.unknownSurfaceRecords; continue; }
            for (std::int32_t face : record.faces)
            {
                if (face < 0 || static_cast<std::size_t>(face) >= mesh.faceSurfaces.size())
                { ++mesh.unknownSurfaceRecords; continue; }
                if (mesh.faceSurfaces[face] != EditorUnassignedSurface)
                { ++mesh.duplicateFaceAssignments; continue; }
                mesh.faceSurfaces[face] = surface;
            }
        }
        mesh.unassignedFaces = static_cast<std::size_t>(std::count(mesh.faceSurfaces.begin(),
            mesh.faceSurfaces.end(), EditorUnassignedSurface));
        candidate.unassignedFaces += mesh.unassignedFaces;

        std::size_t ignoredZeroArea = 0;
        if (GenerateEditorGeometryCornerNormals(mesh.buffer, smoothingGroups,
                mesh.smoothingGroupsAreMasks, &ignoredZeroArea))
            ++candidate.normalsGeneratedMeshes;
        else
        {
            ++candidate.normalGenerationFailures;
            candidate.diagnostics.push_back(
                "Normal generation failed for " + mesh.meshId + ".");
        }
        mesh.renderVertexCount = mesh.buffer.renderVertices.size();
        if (mesh.smoothingGroupsPresent) ++candidate.smoothingGroupMeshes;
        if (mesh.renderVertexCount > mesh.sourceVertexCount)
            ++candidate.hardEdgeSplitMeshes;
        if (mesh.uvStatus == EditorMeshUvStatus::Available)
        {
            // A UV seam: one source position referenced with two different UVs.
            std::vector<EditorGeometryUv> firstUv(mesh.buffer.positions.size());
            std::vector<unsigned char> seen(mesh.buffer.positions.size(), 0);
            bool seam = false;
            for (std::size_t corner = 0; corner < mesh.buffer.cornerUvs.size() && !seam; ++corner)
            {
                const EditorGeometryTriangle& face = mesh.buffer.triangles[corner / 3];
                const std::uint32_t position = corner % 3 == 0 ? face.a : corner % 3 == 1 ? face.b : face.c;
                const EditorGeometryUv& uv = mesh.buffer.cornerUvs[corner];
                if (!seen[position]) { seen[position] = 1; firstUv[position] = uv; }
                else seam = firstUv[position].u != uv.u || firstUv[position].v != uv.v;
            }
            if (seam) ++candidate.uvSplitMeshes;
        }
        candidate.totalVertices += mesh.buffer.positions.size();
        candidate.totalRenderVertices += mesh.renderVertexCount;
        candidate.totalTriangles += mesh.buffer.triangles.size();
        candidate.degenerateTriangles += mesh.degenerateTriangles;
        candidate.zeroAreaTriangles += mesh.zeroAreaTriangles;
        candidate.boundsMismatches += mesh.boundsMismatch ? 1 : 0;
        candidate.meshes.push_back(std::move(mesh));
        ++meshIndex;
        meshCursor = wrapper.begin + wrapper.size;
    }

    if (candidate.meshes.size() != asset.meshCount ||
        candidate.totalVertices != asset.totalVertices ||
        candidate.totalTriangles != asset.totalTriangles)
        return Fail(EditorStaticGeometryDecodeStatus::Malformed,
            "Decoded geometry does not match inventoried mesh counts.", reason);
    candidate.status = EditorStaticGeometryDecodeStatus::Decoded;
    if (candidate.boundsMismatches != 0)
        candidate.diagnostics.push_back(
            "Computed position bounds differ from serialized mesh bounds.");
    geometry = std::move(candidate);
    if (reason) reason->clear();
    return EditorStaticGeometryDecodeStatus::Decoded;
}
