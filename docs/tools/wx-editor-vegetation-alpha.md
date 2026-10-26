# wxSDKEditor Vegetation and Alpha Handling

## Rules

The blender decides how alpha is used. A texture alpha channel alone
never makes a surface transparent: DXT1, DXT3 and DXT5 all carry alpha,
and 937 of the 937 loaded production textures could.

| Path | Alpha test | Blending | Depth write | Preview |
|---|---|---|---|---|
| `LM_AREF`, `V_AREF` | `alpha*255 > Alpha ref` (32 if absent, active at 0) | if `Alpha-blend` | on | AlphaTest / AlphaTestBlend / Blend |
| `D_TREE`, `D_STILL` (trees, bushes, grass cards) | `> 200` | if `Alpha-blend` | on | AlphaTest / AlphaTestBlend |
| `MODEL` with `Use alpha-channel` | `> Alpha ref` | `SRCALPHA/INVSRCALPHA` | on | Blend |
| `MODELEbB` with `Alpha-Blend` | no | `SRCALPHA/INVSRCALPHA` | off | Blend |
| `S_SET` BLEND / ALPHA-ADD | `> Alpha ref` | per token | per blender | Blend |

The alpha test is `D3DCMP_GREATER`, encoded in the shader as
`alpha >= (ref + 0.5) / 255`.

## Cutout approximation

Vegetation blenders usually combine a high alpha-test reference with
blending (`D_TREE` at 200, `Alpha-blend` on). Texels that pass a test of
128 or more are already at least half opaque, so the preview draws them
as a cutout with depth writes and skips the residual blend
(`AlphaTestBlend`, fidelity Approximate). This avoids sorting thousands of
leaf cards per frame. Cutouts also keep their shape in the shadow map
(`ShadowCutoutPS`).

Single-level cutout textures keep their one level, as build 1935 did. An
averaged mip chain would let the alpha test keep more texels at a
distance, until fences and grass cards turned into solid sheets (see
[Mipmap policy](wx-editor-mipmap-policy.md#textures-with-transparent-texels-keep-one-level)).

Lower references with blending, for example `def_trans` (`LM_AREF`,
reference 0, `Alpha-blend`), are real translucency. These draw in the
late pass (see below), cast no shadow and keep the alpha test.

## Late pass and sorting

Slots that blend, or whose editor path turns depth test or depth write
off, draw after all opaque and cutout geometry. The state sequence is:
depth test on (unless the blender disables it), depth write off unless
the path keeps it, and the blend state of the slot (`SRCALPHA/INVSRCALPHA`,
`ONE/ONE`, `SRCALPHA/ONE`, `DESTCOLOR/ZERO`, `DESTCOLOR/SRCCOLOR`).

Instances are sorted far to near by the view depth of their record center
(up to 4,096 per frame; above that the pass falls back to per-batch
order). This is a conservative per-instance sort, not order-independent
transparency: triangles inside one mesh keep their file order. Two
overlapping half-transparent quads of the same asset blend correctly in
a WARP test (195, against 135 when drawn near first).

Sorted instances are grouped into runs, and each run is one instanced
draw from a separate late-pass instance buffer. An instance joins the
latest run of its batch when no run started since then overlaps its
conservative screen footprint. The footprint is the extent of its
bounding sphere in view space, and the search goes back at most 64 runs.
Instances moved past each other then share no pixels, so blending and
depth results equal drawing every instance in sorted order. Consecutive
instances of one batch always merge.

On `l01_escape` this gives about 364 runs for 690 instances, with 756
blend draws instead of 1,214 per frame and no pixel difference over 32
views. WARP tests check four cases:
* two overlapping instances of one batch: one run;
* an overlapping instance of another asset in between: three runs, still
  far to near;
* a non-overlapping one in between: two runs with pixels identical to
  unmerged drawing;
* 4,097 instances: the whole-batch fallback.

See [Performance](wx-editor-d3d11-performance.md).

## Two-sided surfaces

`sf2Sided` surfaces draw without culling, and the side facing the camera
is lit: the normal is flipped by the screen-space geometric normal. This
is equivalent to `EditMeshRender.cpp`, which emits duplicated reversed
faces with inverted normals. 609 production surfaces are two-sided.

## Debugging

View > Material Debug > Alpha Mask shows base-texture alpha as gray with
the alpha test disabled, so cut texels appear black instead of vanishing.
Unsupported blenders and missing textures have their own views. See
[Material debug modes](wx-editor-material-debug-modes.md).

## Production counts

685 alpha-tested surfaces. Alpha modes: AlphaTest 280, AlphaTestBlend 108
(drawn as cutouts), Blend 312. HOM occluder surfaces are excluded: they
are drawn with `editor\wire`. Per level, for example `l06_yantar`, the
used surfaces are AlphaTest 56, AlphaTestBlend 69 and Blend 144, with 117
two-sided.
