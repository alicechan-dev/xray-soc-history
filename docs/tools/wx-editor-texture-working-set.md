# wxSDKEditor Texture Working Set

`EditorTextureWorkingSet` (`editor_render/EditorTextureWorkingSet.{h,cpp}`)
is the CPU side of the textured preview. It is renderer-neutral, wx-free
and D3D-free.

## Flow

1. The renderer settles each visible material slot every frame, selected and
   nearest batches first. A slot whose texture is not resident calls
   `Request(id, selected, rank)`. Alpha-tested shadow casters follow with
   lower priority.
2. `Request` resolves the ID through the game-data root's catalog. Missing,
   ambiguous and invalid references settle immediately. Resolved ones are
   queued. A `.seq` texture resolves to the `.dds` of its frame of time 0,
   and its record keeps the sequence details (`EditorTextureRecord::sequence`).
3. The viewport timer calls `Pump()`, which stores finished loads and hands
   queued IDs to one background thread, best priority first, at most two in
   flight. The thread reads and decodes the DDS
   (`LoadEditorHistoricalTexture`) from copies of the paths only. A fully
   opaque single-level texture then gets a generated mip chain
   (`GenerateEditorTextureMips`; BC sources are decoded to BGRA8 first,
   32 MiB per chain). One with transparent texels keeps its single level,
   as build 1935 did, and its `mipNote` says why. Records keep
   `sourceMipLevels`, `generatedMips`,
   `decompressedFromBlocks` and `mipNote`. The record map is touched only
   on the UI thread. See [Mipmap policy](wx-editor-mipmap-policy.md).
4. The renderer uploads `Ready` textures within a per-frame budget (8
   textures or 4 ms; the first always proceeds), then calls
   `MarkResident`, which releases the CPU texels.

Generated chains raise the GPU working set. Measured by
`wxSDKEditorMaterialAudit` over all levels (MB as stored, then with
generated mips): `l01_escape` 28.9 / 40.0, `l06_yantar` 31.1 / 51.7,
`l09_swamp` 8.4 / 29.0, `l12_stancia` 24.8 / 82.8. The 512 MB GPU budget
and eviction are unchanged.

## States

`Queued`, `Loading`, `Ready` (CPU texels), `Resident` (GPU only),
`Missing`, `Ambiguous`, `InvalidReference`, `Unsupported`, `Malformed`,
`Unavailable` (no root).

## Bounds and invalidation

* Loading pauses while decoded-but-unuploaded texels exceed 192 MB.
* A different scene asset set (level switch, objects added or removed)
  calls `Reset()`. Queued and loading work is cancelled, stale results are
  dropped, and decoded-but-unuploaded texels and failure records are
  discarded. Resident textures stay, since their GPU copies remain valid.
* A different game-data root (generation change) clears everything. The
  renderer then drops its GPU textures and re-resolves materials.
* The renderer keeps GPU textures under a 512 MB budget. Textures not drawn
  this frame are evicted least-recently-drawn first and reported with
  `MarkEvicted`, so a later request reloads them. Device loss calls
  `MarkAllEvicted`.

## Measured (l01_escape, RTX 3050, 1280x720)

Cold load while the camera turns: 330 textures in 469 ms (208 ms of loader
work, slowest file 3.1 ms), 177 frames with uploads, slowest texture-upload
frame 1.52 ms, peak 3.4 MB waiting for upload; 27.9 MB resident.

## Status

The status bar shows `Loading Textures: loaded / requested (failed n)`, then
`Textures loaded: ...` once. The count includes textures still resident from
a previous level. The viewport statistics overlay shows slot, draw,
residency and queue counts.

## Tests

`EditorMaterialTests.cpp`: unavailable without a root; immediate
missing/invalid states; synchronous loading; cube maps unsupported;
residency releasing texels; reset semantics; eviction; selected-then-nearest
order on the loader thread; ready-bytes back-pressure; root change.
