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

The sorted late pass was first blamed for this slowdown. A later
same-session comparison (below) showed the cause is the shadow pass
instead. See
[Material batching](wx-editor-material-batching.md) and
[Texture working set](wx-editor-texture-working-set.md).

### Where the material-fidelity slowdown comes from

Three builds were measured in one session, alternating three times each
on the same `l01_escape` sweep (frame avg ms per run, 480 frames):

| Build | Clay + shadows | Textured + shadows | Textured, no shadows | Blend draws |
|---|---|---|---|---|
| Before the stage (`44c47d797a`) | 0.99, 1.03, 1.05 | 1.12, 1.13, 1.63 | 0.54, 0.56, 0.59 | 46 |
| After the stage (`c2e4eb9842`) | 1.22, 1.26, 1.21 | 1.35, 1.38, 1.50 | 0.58, 0.58, 0.65 | 1,214 |
| Late-pass runs (this change) | 1.22, 1.22, 1.27 | 1.34, 1.54, 1.34 | 0.58, 0.72, 0.96 | 756 |

The +0.2 ms appears in Clay too, which has no late pass. GPU timers place
it in the shadow pass (0.51 ms before, 0.69-0.72 ms after) while the main
pass is unchanged (0.46-0.66 ms). The cause is the default key light,
which moved from (0.35, -1, 0.25) to the build-1935 library key
(1, -1, 1)/sqrt(3). The lower sun stretches the shadow volume: shadow
casters rise from 1,034 to 1,603 and shadow triangles from 1.17 M to
1.52 M. Draw count barely matters on this GPU: 1,214 per-instance blend
draws and 756 merged ones measure the same.

The late pass now groups its sorted instances into runs (see
[Vegetation alpha](wx-editor-vegetation-alpha.md)): about 364 runs for
690 instances, 756 blend draws instead of 1,214 on the last sweep frame.
Building the runs takes 0.05 ms. The copies live in their own instance
buffer; appending them to the frame's instance buffer made its discard
map wait for the GPU, costing 1.1 ms per frame.
`wxSDKEditorRenderBenchmark --compare-late-runs` renders 32 views with
merged runs and with one run per instance and compares the pixels: 0
differ.

The 46 blend draws from before the stage cannot come back without
dropping the far-to-near order between overlapping instances, which the
WARP test with two overlapping blended quads checks.

In the editor the viewport now renders at the display rate while the camera
moves (about 150-165 FPS on the test display). The reported stutter came
from UI-thread geometry decode, GPU upload hitches, timer pacing and duplicate
mouse-move frames rather than draw submission. See
[Camera Motion Performance](wx-editor-camera-motion-performance.md),
[D3D11 Instancing](wx-editor-d3d11-instancing.md),
[Render Batching](wx-editor-render-batching.md) and
[Shadow Caster Filtering](wx-editor-shadow-caster-filtering.md). These are
local observations, not a portable benchmark.
