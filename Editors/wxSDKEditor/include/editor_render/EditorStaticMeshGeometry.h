#ifndef XR_WX_SDK_EDITOR_EDITOR_STATIC_MESH_GEOMETRY_H
#define XR_WX_SDK_EDITOR_EDITOR_STATIC_MESH_GEOMETRY_H

#include "editor_assets/EditorHistoricalMaterial.h"
#include "editor_render/EditorGeometryBuffer.h"
#include "editor_render/EditorRenderMeshMetadata.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

enum class EditorStaticGeometryDecodeStatus
{
    Decoded,
    Unsupported,
    Malformed
};

// Face-to-surface value for faces that no valid SFACE record assigns.
constexpr std::uint32_t EditorUnassignedSurface = 0xffffffffu;

enum class EditorMeshUvStatus : std::uint8_t
{
    Available,  // every corner resolved through VMREFS to a finite UV
    Missing,    // a corner has no UV-type vertex-map entry
    Invalid     // a reference, map index or UV value is out of range
};

struct EditorStaticMeshGeometry
{
    std::string meshId;
    std::string name;
    EditorGeometryBuffer buffer;
    EditorRenderBounds bounds;
    std::size_t degenerateTriangles = 0;
    std::size_t zeroAreaTriangles = 0;
    bool boundsMismatch = false;
    bool smoothingGroupsPresent = false;
    bool smoothingGroupsAreMasks = false;
    std::size_t sourceVertexCount = 0;
    std::size_t renderVertexCount = 0;
    std::size_t zeroSmoothingGroupFaces = 0;
    std::size_t distinctSmoothingGroups = 0;
    // Surface index per triangle (EditorUnassignedSurface when unassigned);
    // aligned with buffer.triangles and buffer.renderTriangles.
    std::vector<std::uint32_t> faceSurfaces;
    EditorMeshUvStatus uvStatus = EditorMeshUvStatus::Missing;
    std::size_t uvMapCount = 0;
    std::size_t unassignedFaces = 0;
    std::size_t duplicateFaceAssignments = 0;
    std::size_t unknownSurfaceRecords = 0;
};

struct EditorStaticAssetGeometry
{
    std::string assetId;
    std::string sourceRelativeFile;
    // EOBJ_CHUNK_FLAGS (CEditableObject::m_Flags); 0 when absent.
    std::uint32_t objectFlags = 0;
    // Object surfaces in serialized order; faceSurfaces index into this.
    std::vector<EditorHistoricalSurface> surfaces;
    EditorStaticGeometryDecodeStatus status =
        EditorStaticGeometryDecodeStatus::Unsupported;
    std::vector<EditorStaticMeshGeometry> meshes;
    std::size_t totalVertices = 0;
    std::size_t totalRenderVertices = 0;
    std::size_t totalTriangles = 0;
    std::size_t degenerateTriangles = 0;
    std::size_t zeroAreaTriangles = 0;
    std::size_t boundsMismatches = 0;
    std::size_t normalsAvailableMeshes = 0;
    std::size_t normalsGeneratedMeshes = 0;
    std::size_t normalGenerationFailures = 0;
    std::size_t smoothingGroupMeshes = 0;
    std::size_t hardEdgeSplitMeshes = 0;
    std::size_t uvMeshes = 0;
    std::size_t uvFailedMeshes = 0;
    std::size_t uvSplitMeshes = 0;
    std::size_t unassignedFaces = 0;
    std::vector<std::string> diagnostics;

    std::size_t MemoryBytes() const;
};

const char* ToString(EditorStaticGeometryDecodeStatus value);
const char* ToString(EditorMeshUvStatus value);

#endif
