# wxSDKEditor Material Batching

Textures do not split instancing. Batches stay per asset (and cull mode),
exactly as in [Render Batching](wx-editor-render-batching.md). Inside a batch
the renderer issues one `DrawIndexedInstanced` per material slot over the
same instance slice. The per-frame instance buffer is still mapped once.

## Slots

An asset's index buffer is reordered at upload so each slot is one
contiguous range: opaque slots (including fallbacks and faces without UVs),
then alpha-test slots, then blend slots. Therefore:

* main pass: one draw per opaque or alpha-test slot per batch;
* blend pass: one draw per blend slot per batch, batches far to near, depth
  read-only;
* shadow pass: one draw for the whole opaque prefix, plus one per alpha-test
  slot (cutout shader when its texture is resident). Blend slots do not
  cast;
* Solid Clay and the wireframe overlay: one draw per batch over all slots.

State changes are filtered: material constant buffers, the base texture and
the rasterizer state (two-sided slots are never culled) are rebound only
when they differ from the previous draw. A slot's constant buffer is updated
only when its display state changes. Settled slots skip all work until the
texture cache changes.

## Counters

`EditorD3D11Diagnostics`: `materialDraws`, `blendDrawCalls`,
`blendBatches`, `shadowCutoutDraws`, `materialBinds`, `textureBinds`,
`materialConstantUpdates`, per-state slot counts, `texturesResident`,
`textureGpuBytes`, `textureUploadsThisFrame`, `textureUploadFailures`,
`textureEvictions`, `textureUploadMilliseconds`. Frame captures and the
headless benchmark report material draws, texture binds, textured, pending
and fallback slots, and texture uploads.

## Measured (l01_escape, 360-degree sweep, RTX 3050, 1280x720)

| Mode | Frame avg / p95 ms | GPU avg ms | Main draws | Shadow draws |
|---|---|---|---|---|
| Clay, shadows on | 1.01 / 1.21 | 1.01 | 49.5 | 71.8 |
| Textured, shadows on | 1.09 / 1.48 | 1.08 | 503.5 | 116.8 |
| Clay, shadows off | 0.44 / 0.59 | 0.43 | 49.5 | 0 |
| Textured, shadows off | 0.56 / 0.80 | 0.53 | 503.5 | 0 |

Textured frames: 501 textured slots, 2 fallback, 81 cutout shadow draws,
46 blend draws, 523 texture binds, one instance map. The per-object A/B
mode still costs 1.85 ms in clay.

### Late pass after the material-fidelity stage

Slots now carry their own blend and depth states, and the late pass sorts
instances far to near. Blended instances are no longer drawn as one
instanced range per batch. On the same sweep there are about 690 sorted
instances, about 1,205 blend draws (from 46) and 1,340.5 material draws
(from 503.5). State changes stay low: about 2.5 blend and 3.6 depth state
changes per frame, because consecutive items mostly share a state.

The late pass now draws runs: sorted instances of one batch whose
neighbours in the sort share no screen area are copied, in sorted order,
to a late-pass instance buffer and drawn as one instanced draw. On the
same sweep this gives about 364 runs, 756 blend draws and 956.4 material
draws, with pixels identical to per-instance drawing. Frame time is
unchanged, because draw count was not the cost; see
[D3D11 performance](wx-editor-d3d11-performance.md).

In the editor (vsync-bound mouse-look capture, 746x631): Solid Clay
155.8 fps, interval p95 7.79 ms; Shaded Textured + Shadows 155.3 fps, p95
7.28 ms.
