# wxSDKEditor normal generation

Build-1935 `.object` meshes do not provide a confirmed explicit normal stream.
wxSDKEditor preserves source positions/triangles and constructs a separate
render stream containing position plus generated corner normal. Face normals
are normalized before equal-weight adjacency accumulation, matching
`CEditableMesh::GeneratePNormals`. Invalid indices and non-finite inputs fail;
zero-area faces are ignored with bounded diagnostics.

The D3D vertex contract is 24 bytes: `POSITION` float3 at byte 0 and `NORMAL`
float3 at byte 12. The selected-mesh diagnostic reports min/max/average,
distinct directions, zero lengths, and this layout summary.
