# D3D11 Geometry Cache

The GPU cache is keyed by normalized renderer-neutral asset ID. One asset is
flattened into one immutable 32-byte position/normal/UV vertex buffer and one
immutable 32-bit index buffer. The index buffer is ordered by material slot
(opaque, alpha test, blend), and each slot has a small material constant
buffer (see [Material batching](wx-editor-material-batching.md)). All scene
instances share those buffers and supply their world and normal matrices,
color and flags through the per-instance stream (see
[D3D11 Instancing](wx-editor-d3d11-instancing.md)).

Textures have their own GPU cache, keyed by normalized texture ID and shared
by every slot that references the same texture. Its 512 MiB budget evicts
the least recently drawn textures (see
[Texture working set](wx-editor-texture-working-set.md)). A game-data root
change clears both caches, because every material resolves again.

Limits are 512 MiB total, 128 MiB per asset, and 8,192 batches per frame.
Each frame performs the first upload and then further ones only while total
upload time stays under 4 ms (at most four). Selected-object normal
statistics are computed lazily for the selected asset instead of during every
upload, which reduced the slowest upload frame on `l01_escape` from 55.4 ms to
about 7 ms. Selected assets and instances are ordered first. The D3D
draw loop only reads already-decoded CPU geometry with `Find`; it performs no
filesystem access or mesh decoding.

Object Library generation changes clear GPU resources. Device recreation also
starts with an empty GPU cache. Cache state is session-only and is never stored
in snapshots.
