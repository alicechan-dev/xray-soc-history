# Next Steps

## Where the work left off

The material-fidelity stage (`c65b3ffeb3` to `c2e4eb9842`), late-pass
runs (`f2aa6f7b0d`), texture sequences (`595b121469`), HOM occluders
(`5a67e35e67`), single-level cutouts (`21ab108360`), game-invisible
geometry and culled picking (`06ab988010`), the historical background
(`2234a660b9`), the rotation fix (`c9799f2272`), spawn models
(`6fbdd2587b`) and the compiled game level layer (`80f2557b97`) are
committed locally; each built and passed the model and WARP tests on its
own (see [Current state](current-state.md)). The immediate housekeeping:

1. Review and push the local commits to `origin/restoration-1935`.
2. Do a hand-driven pass of the new features: View > Lighting, View >
   Texture Filtering, View > Material Debug, and View > Material Inspector
   on a few levels. Note camera feel with Shaded Textured + Shadows,
   because shadowed frames got about 0.2 ms slower (see below).

## Priority order

### 1. Decide the cost of the historical key light

Late-pass instancing (`f2aa6f7b0d`) brings blend draws from 1,214 to 756
with identical pixels, but no frame-time change.

Measurements then traced the real shadowed-frame slowdown (about 0.2 ms
in Clay and Textured) to the shadow pass. The default key light is now
the build-1935 library key (1, -1, 1). It is lower than the old
(0.35, -1, 0.25), so the shadow volume collects 55% more casters.

Options:
* keep it, since it is the documented historical direction;
* tighten the shadow caster distance or volume for low suns;
* use a steeper default for the studio rig only.

This is a fidelity decision for the user. Measure with
`wxSDKEditorRenderBenchmark` (GPU shadow ms, shadow casters).

### 2. Animate `.seq` texture sequences (optional)

Done in `595b121469`: sequences show their frame of time 0 and are marked
Approximate.

Animating them would need:
* every listed frame resident;
* a per-frame texture choice: `time / (1000 / fps)`, wrapping, or
  ping-pong when `cycled`;
* a viewport that redraws continuously while a sequence is visible (it
  draws on demand today).

Only frames named in the sequence may be used.

### 3. Environment-map stages

`LmEbB` (9 surfaces) and `MODELEbB` (11) are Partial: the base texture is
drawn without its environment-map stage. Their editor compile path blends
the base over a reflection cube map (`BLENDTEXTUREALPHA`). This needs
cube-map loading (19 cube maps exist in the data) and a reflection vector.
Model it only from the blender sources.

### 4. Per-surface diagnostics in the Scene Inspector

The audit's unresolved-texture categories and the Material Inspector's
slot warnings are not yet visible per scene. A read-only Scene Inspector
view could list the level's surfaces with problems.

### 5. Skeletal meshes

44 Object Library assets are skeletal and still deferred. Decoding bones,
weights and a bind-pose preview is a separate, larger stage.

### Later or deliberately out of scope

* `S_SET` mode 6 (MUL_2X B^D): no production surface uses it.
* Lightmaps and hemisphere data are level-compiler output, not `.object`
  data.
* Historical material editing: not enabled. It needs an explicit design
  for what may change and how it is saved.
* Minor scene-class decoders, one audited class at a time. There is no
  `.level` export.
* Order-independent or per-triangle transparency.

## Outside the editor

The broader restoration still lists runtime work and tools, such as:
* runtime correctness issues in the game;
* synthetic fixtures for `xr_unpack`;
* a read-only LTX validator.

See "Recommended Next Actions" in [Tools and SDK status](../tools/status.md)
and re-check which items are already done before picking one.

## How to run a stage

Follow [Working rules](working-rules.md): one validated slice at a time,
synthetic tests first, then the read-only audit and benchmark on local
data, hashes before and after, docs updated, commits split by stage.
