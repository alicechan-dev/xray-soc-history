# wxSDKEditor Render Batching

`EditorRenderBatch.h` is renderer-neutral and wx-free. It turns an
`EditorRenderScene` into a stable set of cached scene records once, and then
culls, prioritizes and groups those records into per-pass batches every frame.

## Cached scene records

`EditorRenderSceneRecords::Build` runs when the render scene changes: on load,
selection, edits or Object Library generation changes (the viewport resubmits
the scene). For every mesh-capable instance it stores:

* the world bounding sphere, from the same corner transform used by the
  software renderer;
* a dense asset slot (asset IDs are strings only at build time);
* the GPU-ready 160-byte instance payload (world matrix, normal matrix,
  semantic color, selected/mirrored flags);
* the scene index, used as a deterministic tie-breaker.

These instances are excluded and counted in diagnostics:

* hidden;
* no asset reference;
* `SkeletalDeferred`;
* bounds-only, unsupported, malformed or missing assets;
* invalid or fallback bounds;
* non-finite or singular transforms.

Normal-matrix safety is unchanged: a uniform 0.001 scale (determinant 1e-9) is
still rejected, while 0.01 is accepted.

Building `l01_escape`'s 4,479 records takes about 2.5-5.7 ms, once. Camera-only
frames never rebuild them, never recompute bounds or matrices, never touch
asset ID strings and never access the filesystem or decode geometry.

## Per-frame culling

`BuildEditorRenderBatches(records, viewport, options, output)` reuses the
output vectors and performs these filters:

* **Main pass**: an exact sphere-plane test against the near, far and four
  side planes. The side test is `|x| - z*tan > r*sqrt(1+tan^2)`. The former
  `|x| > z*tan + r` under-margined by up to about 43% of the radius at 16:9
  and culled visible objects at screen edges. A sampling property test across
  four yaw/pitch views found 37 visible spheres the old formula culled and none
  the new one does. Projected-size culling removes objects whose projected
  radius is below `smallObjectPixels` (1.5 px by default).

  The test is one shared, renderer-neutral helper next to
  `ComputeEditorWireframeCameraBasis`: `MakeEditorViewFrustum(camera)`
  precomputes the planes once per frame, and the inline
  `TestEditorFrustumSphere(frustum, viewCenter, radius)` returns which plane, if
  any, rejects the sphere. The batcher, the Software Diagnostic renderer (which
  maps the result to its per-axis `EditorWireframeCullReason`) and the
  decode-queue visibility priority (`IsSceneInstanceVisible`) all use it, so
  none of them still applies the old under-margined formula.
* **Shadow pass**: see [Shadow Caster Filtering](wx-editor-shadow-caster-filtering.md).
* **Isolate Selected** removes unselected records in both passes.
* **Selected records** are exempt from frustum, size and shadow heuristics.

Culling and batching are timed separately (`cullMilliseconds`,
`batchMilliseconds`).

## Priority, budgets and ordering

If the accepted set exceeds the pass budget (8,192 main, user-selectable up to
4,096 shadow), survivors are chosen globally: selected first, then nearest,
then scene order (`nth_element`). Asset-key order no longer decides which
instances survive.

Batches are keyed by asset slot, pass and culling mode (`None`, `Back`,
`BackMirrored`). They are ordered selected-first, then by nearest instance,
then by key; instances inside a batch use the same priority. The output is a
list of batches over one compact array of record indices. It is deterministic
for identical inputs.

## Camera-only frames

The D3D11 renderer compares a frame signature that covers:

* the record generation;
* the device generation;
* the viewport size;
* every option that affects batching, shading or shadows.

A frame is reported `camera-only` when only the camera changed and nothing was
uploaded. Such frames perform only culling, compaction, one instance-buffer
map, frame constants and draws.

## Measured cost

On `l01_escape`, at the scene-median camera, the 3,263 records take about
0.02 ms to cull and 0.05 ms to batch for the main pass, and 0.03 + 0.06 ms for
shadow selection and batching. The previous per-frame approach rebuilt bounds,
world and normal matrices for every instance, which costs 2.2-3.4 ms for a
single pass over the scene on the same machine (the old renderer did bounds
twice).

## Tests

`EditorRenderBatchTests.cpp` (in `wxSDKEditorModelTests`) covers:

* transform agreement with the software/picking order;
* normal perpendicularity under nonuniform and negative scale;
* mirrored detection;
* exclusion categories;
* deterministic grouping and in-batch priority;
* global budget priority;
* frustum margins and the no-false-negative property, for both the batcher and
  the Software Diagnostic renderer (including the 0.87 r right-plane edge);
* projected-size culling, isolation and selected exemptions;
* invalid viewports;
* mirrored batches;
* shadow volume, filters and budgets;
* world-fixed and camera-following key light;
* light-space texel snapping;
* record invalidation;
* frame-statistics percentiles.
