# wxSDKEditor Shadow Caster Filtering

The wx D3D11 viewport keeps its single 2048x2048 directional shadow map. This
page describes which instances are drawn into it and how the light volume is
defined.

## Key light

The key light is a **world-fixed sun** by default: `studioLighting.keyDirection`
(0.35, -1.0, 0.25) is used directly as a world direction, so shadows stay put
while the camera turns. `View > Shading > Key Light Follows Camera` restores the
previous studio behavior, where the direction is expressed in the camera's
right/up/forward basis. The choice is stored in `wxConfig`
(`/viewport/key_light_follows_camera`) and never in documents.

Before this change the light always followed the camera, so every shadow swung
around the scene during rotation. That became very visible once camera motion
rendered smoothly.

## Light volume

`ComputeEditorShadowVolume` builds the orthographic light volume used by both
caster filtering and rasterization. The renderer uploads its `viewProjection`
unchanged, so the two can never disagree.

* The focus is 81 units (0.45 x 180) ahead of the camera. The volume is 360 x
  360 units, with depth 0.1 to 720 units, and the eye sits 360 units back
  along the light direction. These are the same constants as before.
* The basis matches `XMMatrixLookAtLH(eye, target, +Y)`; a vertical light falls
  back to +Z as "up".
* The focus is snapped to whole shadow-map texels **in light space**.
  Previously it was snapped in world space. With a world-fixed light the texel
  grid is now fixed in the world, so camera translation moves the covered area
  without shimmering edges. A test verifies that a fixed world point moves by
  whole texels while the camera translates.

## Caster filters

Applied per cached record in `BuildEditorRenderBatches` (shadow pass):

1. **Isolate Selected**: unselected records are removed.
2. **Small casters**: bounding radius below 0.20 world units
   (View > Performance > Shadow Small-Object Threshold, 0-10).
3. **Distance**: nearest surface farther than 360 units from the camera
   (Shadow Caster Distance, 25-1000).
4. **Light volume**: the bounding sphere does not intersect the orthographic
   box in light space (`|x| > 180 + r`, `|y| > 180 + r`, or outside the depth
   range). Such casters cannot write to the map at all.

Selected records are exempt from all four filters. Survivors are prioritized
selected-first, then by distance, then by scene order. The shadow pass has
budgets independent of the main pass:

* instances: up to 4,096 (View > Performance > Maximum Shadow Casters, 64-4,096);
* batches: 512 per frame;
* triangles: 12,000,000. A batch that would exceed the triangle budget is
  trimmed to its nearest instances rather than dropped.

Skipped batches and instances are reported. When shadows are off, or the
shading mode is not Smooth Solid + Shadows, shadow selection and batching are
skipped entirely. Lighting keeps using the same key direction, so toggling
shadows does not change the light.

## Observed counts (l01_escape, local)

At the default camera after load, the GUI diagnostics reported:

* 1,020 casters in 75 instanced draws;
* culled by volume 1,172, by distance 1,036, by size 35, by budget 0;
* about 1.2 million shadow triangles.

Shadow selection plus batching costs about 0.1 ms of CPU per frame. The GPU
time for the clear plus the shadow pass was 0.5-1.9 ms on an RTX 3050,
depending on viewport and camera. These are local observations, not a
portable benchmark.

## Not implemented

There are no cascades, no historical sun or weather rules, and no
per-material or alpha-tested shadows. Skeletal, missing and unsupported assets
still do not cast mesh shadows.
