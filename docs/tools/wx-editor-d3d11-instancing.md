# wxSDKEditor D3D11 Instancing

Repeated static meshes in the wx-only D3D11 viewport are drawn with
`DrawIndexedInstanced`. All instances of one asset share the asset's immutable
vertex/index buffers; per-instance data comes from a second vertex stream. The
historical renderers (`xrRender_R1/R2`, `XR_3DA`) are neither linked nor
changed.

## Before and after

Before, the renderer walked every visible instance, recomputed its world and
normal matrices, mapped a per-object constant buffer with `WRITE_DISCARD`, and
issued one `DrawIndexed` per instance, then did the same again for every shadow
caster.

Now the main and shadow passes:

1. take culled, prioritized batches from cached scene records (see
   [Render Batching](wx-editor-render-batching.md));
2. write every visible main and shadow instance into one dynamic instance
   buffer with a single `Map(WRITE_DISCARD)` per frame;
3. issue one `DrawIndexedInstanced` per batch, selecting the batch's slice
   with `StartInstanceLocation` (main instances at `[0, main)`, shadow
   instances at `[main, main + shadow)`).

## Instance format

`EditorRenderInstanceData` is renderer-neutral and exactly 160 bytes:

| Offset | Semantic | Format | Content |
|---|---|---|---|
| 0-48 | `INSTANCEWORLD0..3` | 4 x `R32G32B32A32_FLOAT` | world matrix rows (row-vector convention, translation in row 3) |
| 64-112 | `INSTANCENORMAL0..3` | 4 x `R32G32B32A32_FLOAT` | inverse-transpose normal matrix rows |
| 128 | `INSTANCECOLOR` | `R32G32B32A32_FLOAT` | semantic color (neutral gray or selected orange) |
| 144 | `INSTANCEFLAGS` | `R32_UINT` | bit 0 selected, bit 1 mirrored |

Slot 0 stays the 24-byte `POSITION`/`NORMAL` mesh stream. The main and shadow
vertex shaders each get an input layout validated against their own bytecode.
The world matrix uses Scale * RotZ(roll) * RotX(pitch) * RotY(yaw) *
Translation, matching the software renderer and picking. Normal matrices come
from `ComputeEditorNormalMatrix` and keep its singular-transform rejection.

The wireframe overlay reuses the same instance slice. A tiny immutable
per-pass constant buffer (`b1`) recolors unselected instances cyan, while
selected instances stay orange. The old per-object path copied the batch to
change colors.

## Winding and mirrored instances

A negative scale determinant reverses triangle winding. Such records are flagged
mirrored and, when back-face culling is on, are batched separately and drawn
with a `FrontCounterClockwise` rasterizer state. They therefore keep the same
visibility as their unmirrored twins. With culling off, mirrored and normal
instances share one batch. The shadow pass is two-sided as before.
`l01_escape` contains no mirrored instances.

## Buffer growth, overflow and failure handling

* The bulk buffer starts at 256 instances and doubles up to 12,288 (8,192 main
  + 4,096 shadow); the previous buffer is kept if creation fails.
* A frame that cannot use the bulk buffer (capacity limit, creation failure or
  map failure) falls back to a fixed 256-instance chunk buffer created at
  device initialization. It is mapped once per chunk and produces identical
  pixels. Diagnostics report `chunk-fallback`, the chunk count and failures.
* If even a chunk cannot be mapped, that batch is skipped and its instances are
  counted as fallback rather than drawn with stale data.

## Per-object A/B diagnostic

`View > Performance > Per-Object Submission (A/B Diagnostic)` draws through the
fallback buffer with a chunk size of one: one map and one draw per instance.
It reproduces the pre-instancing submission cost on the same scene and camera,
for measurement only.

## Measured results (local, not a portable benchmark)

The data is `l01_escape.level` with its configured Object Library: 3,263
static mesh instances of 114 assets, measured with
`wxSDKEditorRenderBenchmark` on an NVIDIA GeForce RTX 3050, offscreen
1280x720, over a 240-frame 360-degree yaw sweep at the scene-median camera.

| Mode | Main draws | Shadow draws | Instance maps | Renderer CPU avg / p95 | GPU avg |
|---|---|---|---|---|---|
| Instanced, shadows on | 49.5 | 71.8 | 1 | 0.95 / 1.24 ms | 0.94 ms |
| Per-object, shadows on | 819.7 | 1,034 | 1,854 | 1.38 / 2.00 ms | 0.94 ms |
| Instanced, shadows off | 49.5 | 0 | 1 | 0.46 / 0.65 ms | 0.45 ms |
| Per-object, shadows off | 819.7 | 0 | 820 | 0.91 / 1.40 ms | 0.91 ms |

Instancing cuts main draw calls by 16.6x and shadow draw calls by 14.4x. The
largest batch was 195 instances. On this machine both submission paths are far
below a 16 ms frame. Draw submission was therefore **not** the cause of the
reported camera stutter; see
[Camera Motion Performance](wx-editor-camera-motion-performance.md).

## Tests

`wxSDKEditorD3D11Tests` drives the production `EditorD3D11Renderer` on WARP
through an offscreen target (`InitializeOffscreen`, `ReadPixels`). It covers:

* per-instance translation, nonuniform scale, rotation and selected/unselected
  color;
* wireframe recoloring;
* opposite windings and mirrored batches;
* three cube casters sharing one instanced draw on the 2048x2048 map;
* buffer growth (256 to 512 to 1024);
* capacity overflow and injected create/map failures, all pixel-identical to
  the bulk image;
* per-object A/B pixel identity;
* label-region uploads pixel-identical to full-viewport label uploads over
  moved, removed, clipped, overlapping and many labels and a frame without
  labels;
* camera-only detection, pending and skeletal handling, and GPU timestamps;
* offscreen resize and windowed swap-chain present, resize, zero-size and
  release.

`EditorD3D11TestHooks` provides the deterministic failure injection and the
full-viewport label path used as the label reference.
