#include "editor_render/EditorGeometryBuffer.h"
#include "editor_app/EditorStartupTimeline.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <unordered_map>

std::size_t EditorGeometryBuffer::MemoryBytes() const
{
    return positions.size() * sizeof(EditorGeometryPosition) +
        normals.size() * sizeof(EditorGeometryNormal) +
        triangles.size() * sizeof(EditorGeometryTriangle) +
        cornerUvs.size() * sizeof(EditorGeometryUv) +
        renderVertices.size() * sizeof(EditorGeometryRenderVertex) +
        renderTriangles.size() * sizeof(EditorGeometryTriangle);
}

namespace
{
struct RenderVertexKey
{
    std::uint32_t position = 0;
    std::uint32_t nx = 0, ny = 0, nz = 0;
    std::uint32_t u = 0, v = 0;
    bool operator==(const RenderVertexKey& other) const
    {
        return position == other.position && nx == other.nx &&
            ny == other.ny && nz == other.nz && u == other.u && v == other.v;
    }
};
struct RenderVertexKeyHash
{
    std::size_t operator()(const RenderVertexKey& value) const
    {
        std::size_t result = value.position;
        result = result * 16777619u ^ value.nx;
        result = result * 16777619u ^ value.ny;
        result = result * 16777619u ^ value.nz;
        result = result * 16777619u ^ value.u;
        return result * 16777619u ^ value.v;
    }
};
std::uint32_t FloatBits(float value)
{
    std::uint32_t result = 0;
    std::memcpy(&result, &value, sizeof(result));
    return result;
}
bool CompatibleSmoothingGroup(std::uint32_t current, std::uint32_t adjacent,
    bool maskMode)
{
    if (maskMode) return current != 0 && (current & adjacent) != 0;
    return current == 0xffffffffu || current == adjacent;
}
}

bool GenerateEditorGeometryCornerNormals(EditorGeometryBuffer& buffer,
    const std::vector<std::uint32_t>& smoothingGroups,
    bool smoothingGroupsAreMasks, std::size_t* ignoredZeroAreaTriangles)
{
    const auto normalStarted = std::chrono::steady_clock::now();
    if (ignoredZeroAreaTriangles) *ignoredZeroAreaTriangles = 0;
    buffer.renderVertices.clear();
    buffer.renderTriangles.clear();
    if (smoothingGroups.size() != buffer.triangles.size())
    {
        buffer.normalStatus = EditorGeometryNormalStatus::NormalGenerationFailed;
        return false;
    }
    std::vector<EditorGeometryNormal> faceNormals(buffer.triangles.size());
    std::vector<std::vector<std::size_t>> adjacency(buffer.positions.size());
    for (std::size_t face = 0; face < buffer.triangles.size(); ++face)
    {
        const auto triangle = buffer.triangles[face];
        if (triangle.a >= buffer.positions.size() || triangle.b >= buffer.positions.size() ||
            triangle.c >= buffer.positions.size()) return false;
        const auto& a = buffer.positions[triangle.a];
        const auto& b = buffer.positions[triangle.b];
        const auto& c = buffer.positions[triangle.c];
        const double abx=b.x-a.x, aby=b.y-a.y, abz=b.z-a.z;
        const double acx=c.x-a.x, acy=c.y-a.y, acz=c.z-a.z;
        const double nx=aby*acz-abz*acy, ny=abz*acx-abx*acz,
            nz=abx*acy-aby*acx;
        const double length=std::sqrt(nx*nx+ny*ny+nz*nz);
        if (!std::isfinite(length) || length <= 1.0e-10)
        {
            if (ignoredZeroAreaTriangles) ++*ignoredZeroAreaTriangles;
            continue;
        }
        faceNormals[face] = {static_cast<float>(nx/length),
            static_cast<float>(ny/length),static_cast<float>(nz/length)};
        adjacency[triangle.a].push_back(face);
        adjacency[triangle.b].push_back(face);
        adjacency[triangle.c].push_back(face);
    }
    std::unordered_map<RenderVertexKey,std::uint32_t,RenderVertexKeyHash> vertices;
    const bool haveUvs = buffer.cornerUvs.size() == buffer.triangles.size() * 3;
    bool any = false;
    for (std::size_t face = 0; face < buffer.triangles.size(); ++face)
    {
        const std::uint32_t sourceIndices[3] = {buffer.triangles[face].a,
            buffer.triangles[face].b,buffer.triangles[face].c};
        EditorGeometryTriangle output{};
        std::uint32_t* outputIndices[3] = {&output.a,&output.b,&output.c};
        for (int corner=0;corner<3;++corner)
        {
            EditorGeometryNormal normal{};
            if (faceNormals[face].x != 0 || faceNormals[face].y != 0 ||
                faceNormals[face].z != 0)
            {
                for (std::size_t adjacent : adjacency[sourceIndices[corner]])
                    if (CompatibleSmoothingGroup(smoothingGroups[face],
                            smoothingGroups[adjacent],smoothingGroupsAreMasks))
                    {
                        normal.x += faceNormals[adjacent].x;
                        normal.y += faceNormals[adjacent].y;
                        normal.z += faceNormals[adjacent].z;
                    }
                const double length=std::sqrt(static_cast<double>(normal.x)*normal.x+
                    static_cast<double>(normal.y)*normal.y+
                    static_cast<double>(normal.z)*normal.z);
                if (length <= 1.0e-10)
                    normal = faceNormals[face];
                else
                {
                    normal.x=static_cast<float>(normal.x/length);
                    normal.y=static_cast<float>(normal.y/length);
                    normal.z=static_cast<float>(normal.z/length);
                }
                any = true;
            }
            else normal={0,1,0};
            const EditorGeometryUv uv=haveUvs?buffer.cornerUvs[face*3+corner]:EditorGeometryUv{};
            const RenderVertexKey key{sourceIndices[corner],FloatBits(normal.x),
                FloatBits(normal.y),FloatBits(normal.z),FloatBits(uv.u),FloatBits(uv.v)};
            const auto inserted=vertices.emplace(key,
                static_cast<std::uint32_t>(buffer.renderVertices.size()));
            if(inserted.second) buffer.renderVertices.push_back(
                {buffer.positions[sourceIndices[corner]],normal,uv});
            *outputIndices[corner]=inserted.first->second;
        }
        buffer.renderTriangles.push_back(output);
    }
    buffer.normalStatus=any?EditorGeometryNormalStatus::NormalsGenerated:
        EditorGeometryNormalStatus::NormalGenerationFailed;
    if(!any){buffer.renderVertices.clear();buffer.renderTriangles.clear();}
    GetEditorStartupTimeline().RecordOnce(EditorStartupPhase::NormalGeneration,
        std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - normalStarted).count());
    return any;
}

bool GenerateEditorGeometryNormals(EditorGeometryBuffer& buffer,
    std::size_t* ignoredZeroAreaTriangles)
{
    if (ignoredZeroAreaTriangles) *ignoredZeroAreaTriangles = 0;
    buffer.normals.assign(buffer.positions.size(), {});
    for (const EditorGeometryPosition& p : buffer.positions)
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
        {
            buffer.normals.clear();
            buffer.normalStatus = EditorGeometryNormalStatus::NormalGenerationFailed;
            return false;
        }
    for (const EditorGeometryTriangle& triangle : buffer.triangles)
    {
        if (triangle.a >= buffer.positions.size() ||
            triangle.b >= buffer.positions.size() ||
            triangle.c >= buffer.positions.size())
        {
            buffer.normals.clear();
            buffer.normalStatus = EditorGeometryNormalStatus::NormalGenerationFailed;
            return false;
        }
        const auto& a = buffer.positions[triangle.a];
        const auto& b = buffer.positions[triangle.b];
        const auto& c = buffer.positions[triangle.c];
        const double abx = static_cast<double>(b.x) - a.x;
        const double aby = static_cast<double>(b.y) - a.y;
        const double abz = static_cast<double>(b.z) - a.z;
        const double acx = static_cast<double>(c.x) - a.x;
        const double acy = static_cast<double>(c.y) - a.y;
        const double acz = static_cast<double>(c.z) - a.z;
        const double nx = aby * acz - abz * acy;
        const double ny = abz * acx - abx * acz;
        const double nz = abx * acy - aby * acx;
        const double lengthSquared = nx * nx + ny * ny + nz * nz;
        if (!std::isfinite(lengthSquared) || lengthSquared <= 1.0e-20)
        {
            if (ignoredZeroAreaTriangles) ++*ignoredZeroAreaTriangles;
            continue;
        }
        for (std::uint32_t index : {triangle.a, triangle.b, triangle.c})
        {
            buffer.normals[index].x += static_cast<float>(nx);
            buffer.normals[index].y += static_cast<float>(ny);
            buffer.normals[index].z += static_cast<float>(nz);
        }
    }
    bool any = false;
    for (EditorGeometryNormal& normal : buffer.normals)
    {
        const double length = std::sqrt(static_cast<double>(normal.x) * normal.x +
            static_cast<double>(normal.y) * normal.y +
            static_cast<double>(normal.z) * normal.z);
        if (std::isfinite(length) && length > 1.0e-10)
        {
            normal.x = static_cast<float>(normal.x / length);
            normal.y = static_cast<float>(normal.y / length);
            normal.z = static_cast<float>(normal.z / length);
            any = true;
        }
        else
            normal = {0.0f, 1.0f, 0.0f};
    }
    buffer.normalStatus = any ? EditorGeometryNormalStatus::NormalsGenerated :
        EditorGeometryNormalStatus::NormalGenerationFailed;
    if (!any) buffer.normals.clear();
    return any;
}

const char* ToString(EditorGeometryNormalStatus value)
{
    switch (value)
    {
    case EditorGeometryNormalStatus::NormalsAvailable: return "NormalsAvailable";
    case EditorGeometryNormalStatus::NormalsGenerated: return "NormalsGenerated";
    case EditorGeometryNormalStatus::NormalGenerationFailed: return "NormalGenerationFailed";
    default: return "PositionsAndIndices";
    }
}
