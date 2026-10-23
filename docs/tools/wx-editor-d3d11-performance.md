# D3D11 Viewport Performance

The old interactive path transformed, clipped, projected, and emitted up to
450,000 individual wx line primitives every frame. That CPU work and the large
number of GDI calls caused camera-rotation latency.

The D3D11 path reuses immutable GPU geometry, cached scene records and
instanced batches. A camera-only frame culls cached bounding spheres, compacts
visible instances into one dynamic instance buffer, updates one frame constant
buffer, issues one draw per batch per pass, and presents.

Measured on `l01_escape.level` (3,263 static mesh instances of 114 assets;
NVIDIA GeForce RTX 3050; offscreen 1280x720 sweep) with shadows on:

* about 820 visible instances per frame;
* main draws: 49.5 instanced vs 819.7 per-object;
* shadow draws: 71.8 instanced vs 1,034 per-object;
* renderer CPU: 0.95 ms (p95 1.24) instanced vs 1.38 ms (p95 2.00) per-object;
* GPU: about 0.94 ms.

The textured preview keeps instancing: the same sweep with textures and
shadows draws 503.5 material-slot draws in 1.09 ms (p95 1.48), against
1.01 ms (p95 1.21) for Solid Clay. Without shadows it is 0.56 ms against
0.44 ms. The cold texture load (330 textures) finishes in 469 ms with no
upload frame above 1.52 ms. See

After the material-fidelity stage (S_SET passes, detail maps, generated
mips, 8x anisotropic sampling, per-instance sorting of the late pass),
three sweeps of the same view gave:

| Mode | Frame avg / p95 ms (3 runs) | Main material draws | Blend draws |
|---|---|---|---|
| Clay, shadows on | 1.31 / 2.60, 1.46 / 2.41, 1.25 / 1.92 | - | - |
| Textured, shadows on | 1.36 / 1.91, 1.63 / 2.54, 1.47 / 2.22 | 1,340.5 | 1,205 |
| Textured, shadows off | 0.74 / 1.47, 0.67 / 1.13, 0.62 / 1.07 | 1,340.5 | 1,205 |
| Textured, shadows on, Mip Level debug | 1.38 / 2.29, 1.28 / 1.92, 1.37 / 2.22 | 1,340.5 | 1,205 |

Clay itself measured 0.24 to 0.45 ms slower than the 1.01 ms recorded
earlier, so the machine was noisier. Within each run, Textured + Shadows
cost 0.05 to 0.22 ms more than Clay + Shadows, against 0.08 ms before.
Performance is **not** equivalent to the previous stage. The sorted late
pass draws about 690 blended instances one by one: 46 blend draws became
about 1,205, and material draws went from 503.5 to 1,340.5. Blend and
depth state changes stay at about 2.5 and 3.6 per frame. Material binds
are about 1,316, texture residency is 100%, and no sampler is created
while measuring. Re-instancing the sorted late pass (sorted instance
upload, runs of equal batches) is the follow-up. See
[Material batching](wx-editor-material-batching.md) and
[Texture working set](wx-editor-texture-working-set.md).

In the editor the viewport now renders at the display rate while the camera
moves (about 150-165 FPS on the test display). The reported stutter came
from UI-thread geometry decode, GPU upload hitches, timer pacing and duplicate
mouse-move frames rather than draw submission. See
[Camera Motion Performance](wx-editor-camera-motion-performance.md),
[D3D11 Instancing](wx-editor-d3d11-instancing.md),
[Render Batching](wx-editor-render-batching.md) and
[Shadow Caster Filtering](wx-editor-shadow-caster-filtering.md). These are
local observations, not a portable benchmark.
