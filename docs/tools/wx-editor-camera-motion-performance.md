# wxSDKEditor Camera Motion Performance

This page records how the reported "large scenes stutter / freeze while moving
the camera" problem was measured and fixed in the wx-only D3D11 viewport. All
numbers are local observations on one machine (NVIDIA GeForce RTX 3050, vsync
around 165 Hz, docked viewport about 426x576), using `l01_escape.level` with
its configured Object Library. They are not a portable benchmark.

## What was measured

The initial hypothesis was per-object draw submission. Measurement did not
support it as the cause. With the headless benchmark, the renderer needed
about 1-2 ms of CPU and about 1 ms of GPU per frame for this scene, in either
submission mode (see [D3D11 Instancing](wx-editor-d3d11-instancing.md)).

The editor itself showed four separate problems:

| Problem | Evidence | Effect |
|---|---|---|
| Geometry decode on the UI thread | The slowest single decodes were `lex\lex_escape` 1.9-2.8 s, `lex_escape_terrain` 0.6-1.1 s and `lex_escape_zabor` 0.36-0.59 s; 9-12 of 114 assets took over 50 ms. The viewport timer decoded one asset per tick on the UI thread. | Multi-second freezes while moving the camera during level load (reported by the user). |
| Heavy GPU upload | Uploads hashed every vertex normal into an `unordered_set`; the slowest upload frame was 55.4 ms. | Hitches right after assets finished decoding. |
| Timer-paced rendering | Only a 33 ms `wxTimer` drove frames. Windows rounds it to about 47 ms: 214 frames in 10 s, average interval 46.7 ms (21.4 FPS). | Low frame rate and uneven cadence for keyboard motion. |
| Duplicate frames during mouse look | Mouse-move repaints presented frames without advancing the camera. A 10 s manual right-drag capture ran at 149 FPS, but only 754 of 1,491 frames (51%) changed the camera. | Judder during manual rotation, while a scripted sweep (1,161/1,162 camera frames) looked smooth. |

## Fixes

1. **Background decode.** `EditorGeometryDecodeWorker` runs
   `EditorStaticMeshDecoder` (file read, parse, normal generation) on one
   worker thread. Jobs carry copies of the asset metadata and library root; at
   most two are in flight. The UI thread only stores finished results through
   `EditorRenderGeometryCache::Store`, which keeps the same budgets, statistics
   and readiness transitions as `Request`. Cache and registry stay
   single-threaded. Scene or library changes cancel by generation; stale
   results are discarded. Destruction joins the worker, so closing during a
   large decode waits for that decode to finish.
2. **Cheaper uploads.** Selected-object normal statistics are computed once
   per asset, on demand, from the CPU geometry. Each frame performs the first
   upload and then further ones only while total upload time stays under
   4 ms (at most four). The slowest upload frame is now 6.4-7.1 ms.
3. **Continuous rendering while the camera moves.** `wxEVT_IDLE` repaints
   immediately while `EditorViewportController::IsAnimating()` is true or a
   sweep runs. `IsAnimating()` covers held keys, unsettled smoothed rotation
   and decaying velocity, which now settle exactly. `Present(1, 0)` paces to
   the display. Idle viewports fall back to the timer. Hidden or occluded
   windows and a guard against non-blocking presents prevent spinning.
4. **Every frame advances the camera.** `AdvanceCamera()` runs at the start of
   every paint (time-based, so motion speed is unchanged). Mouse-move repaints
   therefore show the newest camera instead of repeating the previous view.

## Results after the fixes

These are 10 s GUI captures (`View > Performance`) with geometry resident
unless noted. The sweep rows were measured after fixes 1-3. The replayed
right-drag row was measured after all four fixes; it is the scenario fix 4
targets.

| Scenario | FPS | Interval p50 / p95 / max | Camera-changing frames |
|---|---|---|---|
| Scripted 360 deg sweep **during load** (worker decoding) | 165.0 | 6.05 / 6.52 ms / one capture-start artifact* | 1,586 / 1,651 |
| Sweep, instanced, shadows on | 163.7 | 6.04 / 7.24 / 21.9 ms | 1,445 / 1,638 |
| Sweep, per-object A/B, shadows on | 163.6 | 6.05 / 6.56 / 25.0 ms | 1,609 / 1,636 |
| Sweep, shadows off | 165.0 | 6.04 / 6.50 / 8.5 ms | 1,650 / 1,651 |
| Sweep, small-object culling off | 165.0 | 6.05 / 6.44 / 7.2 ms | 1,624 / 1,651 |
| Sweep from the user's raised camera, diagnostics on | 116.2 | 8.30 / 10.81 / 25.0 ms | 1,161 / 1,162 |
| Replayed right-drag mouse look (601 mouse moves) | 151.4 | 6.03 / 6.72 / 51.2 ms** | 1,490 / 1,514 |

\* The first interval then spanned the level-open work done before the capture
began. Captures now start their interval clock at the capture, and intervals
across resizes or backend switches are excluded.
\** This is the idle-timer frame before the drag started inside the capture
window.

The user confirmed that manual camera motion no longer freezes or lags after
fixes 1-4. The later key-light change is described in
[Shadow Caster Filtering](wx-editor-shadow-caster-filtering.md).

## Diagnostics

* `View > Render Asset Diagnostics` draws a bounded set of short overlay lines.
  They include a rolling 120-frame interval, paint and GPU distribution; scene,
  record and exclusion counts; draws and batches; shadow filters; CPU stage
  times; GPU timestamps; instance-buffer state; and residency.
* `View > Performance > Capture Frame Statistics (10 s)` and `Run Camera Sweep
  Benchmark (10 s)` append exactly one summary line to Output. The line holds
  the frame count, FPS, interval percentiles and count over 50 ms; paint,
  renderer and GPU distributions; per-stage averages (controller, UI share of
  asset work, preview projection, overlay build, cull, batch, shadow select and
  batch, geometry and instance upload, shadow and main submit, overlay draw,
  labels, present); visible instances, draws, casters and triangles; and the
  camera-only fraction.
* `wxSDKEditorRenderBenchmark --level <file> --library <objects root>` repeats
  the A/B on real data headlessly: load, decode timings, record audit, the
  reconstruction-versus-cached CPU cost, and four 240-frame sweeps with GPU
  timestamps. Inputs are opened read-only.

## Remaining bottlenecks

* With rendering at about 1 ms, the largest per-frame CPU costs are now
  outside the renderer:
  * overlay build: about 1.4 ms (it rebuilds an `unordered_map` over all
    instances by logical path);
  * preview projection: about 0.8-1.7 ms (`controller_.Render()` projects
    every preview object even in D3D mode);
  * label rendering: about 1.4-2.9 ms whenever labels or diagnostics are
    visible (a full-viewport GDI DIB per frame).

  None prevents vsync-rate rendering on this machine, but each is the next
  candidate on slower hardware.
* Decodes are serialized on one worker. The largest asset (about 2 s) delays
  only its own residency, but closing the editor during it waits for it.
* The status bar and diagnostic texts are not localized; capture summaries go
  to the Output pane only.
