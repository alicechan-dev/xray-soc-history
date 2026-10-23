#include "editor_render/EditorStaticMeshGeometry.h"

std::size_t EditorStaticAssetGeometry::MemoryBytes() const
{
    std::size_t result = 0;
    for (const auto& mesh : meshes)
        result += mesh.buffer.MemoryBytes() +
            mesh.faceSurfaces.size() * sizeof(std::uint32_t);
    return result;
}

const char* ToString(EditorMeshUvStatus value)
{
    switch (value)
    {
    case EditorMeshUvStatus::Available: return "Available";
    case EditorMeshUvStatus::Missing: return "Missing";
    case EditorMeshUvStatus::Invalid: return "Invalid";
    }
    return "Unknown";
}

const char* ToString(EditorStaticGeometryDecodeStatus value)
{
    switch (value)
    {
    case EditorStaticGeometryDecodeStatus::Decoded: return "Decoded";
    case EditorStaticGeometryDecodeStatus::Malformed: return "Malformed";
    default: return "Unsupported";
    }
}
