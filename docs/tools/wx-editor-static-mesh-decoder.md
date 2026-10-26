# wxSDKEditor Static Mesh Decoder

The decoder now reads mesh flags and chunk `0x1013` smoothing groups and builds
a separate smoothing-compatible corner-normal render stream while retaining
source positions and triangle indices for provenance.

The wx-free `EditorStaticMeshDecoder` reads only build-1935 static mesh version
`0x0011`. It follows `Editors/ECore/Editor/EditMeshIO.cpp`: object chunk
`0x0910` contains numbered meshes, `0x1005` stores a 32-bit vertex count,
12-byte `Fvector` positions and adjacency lists, and `0x1006` stores a 32-bit
triangle count followed by 24-byte `st_Face` records. Direct signed vertex
indices occur at byte offsets 0, 8, and 16. Their serialized order is retained.

Decoding is atomic and rejects truncated ranges, overflow, empty or excessive
counts, non-finite positions, unsupported versions, count mismatches, and
negative or out-of-range indices. Defaults cap files and decoded assets at 96
MiB, meshes at 4,096, and vertices or triangles at 4,000,000 per mesh.
Adjacency values are validated by the metadata stage and are not retained.

The decoder now also reads the object's surface chunk, each corner's `vmref`,
`0x1008` VMREFS, `0x1009` SFACE and the preferred VMAPS chunk. It resolves one
UV per face corner and one surface per face (see
[Historical UV mapping](wx-editor-historical-uv-mapping.md)). Bad UV data
disables UVs for that mesh only, and malformed surface records leave
geometry renderable; both are reported as diagnostics.

It also keeps `EOBJ_CHUNK_FLAGS` (`0x0903`, `CEditableObject::m_Flags`) as
`objectFlags`, 0 when the chunk is absent. The renderer uses `eoHOM`
(bit 3) to draw occluders with `editor\wire`; see
[Material fidelity](wx-editor-material-fidelity.md#hom-occluders-eohom).

The source file (already bounded by the 96 MiB limit) is read into memory
once, and values are parsed from there. Seeking the stream for every 4-byte
value had made the added per-corner parsing five times slower than before;
reading once makes `l01_escape`'s 114 assets decode in 0.41 s instead of the
4.2 s measured before textures (`lex\lex_escape` 191 ms instead of
1,924 ms).

Degenerate and zero-area triangles are counted and preserved. Serialized and
computed bounds are compared with a relative tolerance; a mismatch is a
diagnostic rather than an invented geometry repair. No texture file, shader,
motion, sound, thumbnail, or skeletal payload is loaded by the decoder.

The lawful audit decoded all 583 static candidates: 7,685,336 vertices and
12,446,276 triangles, with zero unsupported/malformed assets, invalid indices,
non-finite positions, or bounds mismatches. It observed 959 repeated-index
degenerates and 984 zero-area triangles. Position/index storage totals
241,579,344 bytes; the largest decoded asset is 11,321,472 bytes.

With UVs, the 583 static assets decode in 14.6 s in total. All 2,374
meshes have usable UVs, and 2,081 of them have UV seams.

The D3D11 backend consumes the same validated positions, UVs and uint32
indices.
Decode remains CPU-owned and outside the per-frame D3D draw loop.
