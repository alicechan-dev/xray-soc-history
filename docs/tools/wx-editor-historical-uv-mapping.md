# wxSDKEditor Historical UV Mapping

`EditorStaticMeshDecoder` resolves one texture coordinate per face corner
and the surface of every face. The rules come from build-1935
`CEditableMesh::LoadMesh` (`Editors/ECore/Editor/EditMeshIO.cpp`),
`EditMeshRender.cpp` and `ExportObjectOGF.cpp`.

## Chunks

| Chunk | Id | Layout |
|---|---|---|
| `EMESH_CHUNK_FACES` | `0x1006` | u32 count, `st_Face` = three `{int pindex; int vmref;}` (24 bytes) |
| `EMESH_CHUNK_VMREFS` | `0x1008` | u32 count; per list u8 n, n x `st_VMapPt {int vmap_index; int index;}` |
| `EMESH_CHUNK_SFACE` | `0x1009` | u16 count; per surface: name, u32 n, n face indices |
| `EMESH_CHUNK_VMAPS_0` | `0x1007` | name, u32 n, n UV pairs |
| `EMESH_CHUNK_VMAPS_1` | `0x1011` | name, u8 dim, u8 type, u32 n, n * dim floats |
| `EMESH_CHUNK_VMAPS_2` | `0x1012` | name, u8 dim, u8 polymap, u8 type, u32 n, n * dim floats, n vertex ints, [n polygon ints] |

`LoadMesh` prefers VMAPS_2 over VMAPS_1 over VMAPS_0 whatever their file
order, and so does the decoder. `EVMType`: 0 = UV, 1 = weight.

## Corner UV rule

For texture stage *t* the historical code takes the *t*-th UV entry of
`m_VMRefs[face.pv[k].vmref]`, skipping weight-map entries. Static surfaces
have one stage, so the decoder takes the **first UV-type entry** of each
corner's VMREF list. A reference out of range, a map index out of range, a
non-2D UV map, a record index out of range or a non-finite value marks the
mesh `Invalid`. A corner without any UV entry marks it `Missing`. Either way
the mesh keeps its geometry, its UVs are dropped as a whole, a diagnostic
names the mesh, and its surfaces draw the yellow no-UV fallback.

## Surfaces per face

SFACE records match object surfaces by exact name
(`CEditableObject::FindSurfaceByName`). Faces no record assigns stay
`EditorUnassignedSurface` (grey fallback). Unknown names, out-of-range
faces and duplicate assignments are counted rather than repaired.

## Render vertices

`GenerateEditorGeometryCornerNormals` keys render vertices on source
position, corner normal and corner UV, so a vertex is split exactly where
normals or UVs differ (UV seams). Render triangles stay one-to-one with
source faces, which keeps per-face surfaces aligned. `uvSplitMeshes` counts
meshes in which one source position carries two different UVs.

## Production audit

Over the 583 static objects: 2,374 meshes, all `Available`; 2,081 with UV
seams; no unassigned faces, unknown SFACE records or duplicate
assignments; 1,058 corners whose VMREF list holds more than one entry
resolve through the first UV entry.

## Tests

`EditorMaterialTests.cpp` builds synthetic objects with one and two
surfaces, seams, weight-before-UV entries, corrupt VMREFs, unknown SFACE
names, legacy and mislabelled surface chunks, and checks determinism.
