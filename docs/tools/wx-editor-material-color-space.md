# wxSDKEditor Material Color Space and Lighting

## Finding

Shaded textured views looked darker than textures in the historical
editor. The cause is lighting normalization, not color space.

* Build 1935 never enables sRGB: there is no `D3DSAMP_SRGBTEXTURE` or
  `D3DRS_SRGBWRITEENABLE` anywhere in the engine or editor sources. The
  only gamma control is the `rs_c_gamma` ramp (default 1.0).
* The wxSDKEditor pipeline is UNORM end to end as well: DDS texels are
  uploaded in their own encoding, the swap chain and offscreen targets are
  `R8G8B8A8_UNORM`, and no shader linearizes or re-encodes. A WARP test
  draws a mid-gray texel (128) unlit and reads back 128 (an sRGB view
  would give about 55, an sRGB target about 188).
* The historical editor's default is **unlit**. `Editors/ECore/Editor/
  Device.cpp` sets `rsStatistic | rsFilterLinear | rsFog | rsDrawGrid`,
  so `rsLighting` is off. `UI_Main.cpp` then sets `D3DRS_AMBIENT` to
  white, and `m_DefaultMat` is white: surfaces show their texels unchanged.

The previous studio rig multiplied texels by `hemisphere + fill + key`,
which peaked below 1 on most surfaces. That made textures darker than the
unlit editor showed them. Ambient brightness was not raised to hide this.
The lighting model was normalized instead.

## View > Lighting

Session-independent view preferences are stored in `wxConfig`. They never
touch the document, its dirty flag or command history.

| Item | Behaviour |
|---|---|
| Studio Lighting | normalized studio rig (default) |
| Build-1935 Library Preview Lights | the two directional lights of `EditLibrary.cpp` |
| Unlit (build-1935 default) | texel times white diffuse, like `rsLighting` off |
| Shadows | shadow map on or off for the lit rigs |
| Light Direction... | azimuth / elevation of the key (default 225 / 35, the library key (1,-1,1)) |
| Ambient Strength... | share of exposure supplied by ambient light (default 45%) |

### Studio rig

```
light = A * lerp(groundRatio, 1, hemi(N.y)) + (1 - A) * wrap(N.L) * shadow
color = saturate(texel * light * colorScale) * detail + specular
```

The ambient share is `A` = 0.45, the ground ratio 0.6, and the wrap 0.08;
the key is (1,-1,1)/sqrt(3). A surface facing the key with the sky above
receives exactly 1.0, so no lit texel is brighter than unlit. Shadows
attenuate only the direct part. The optional specular (0.10, power 24) is
added after the texel multiply.

### Library preview rig

`EditLibrary.cpp` lights the object preview with two directional lights:
(1,-1,1) at diffuse 1.0 and (1,-1,-1) at diffuse 0.5, without ambient.
The rig reproduces this as `saturate(key * shadow + fill * 0.5)`. This is
the closest documented build-1935 lit look, though it is harsher than the
studio rig.

### Unlit

The texel is multiplied by white, the stage color scale and the detail
factor, so the result matches the historical unlit editor. Blenders with
`Lighting = 0` (S_SET `def_add`) always draw this way, even in lit views.

## Verification

WARP tests compare an unlit 128 gray against 128, and the lit studio and
library pixels against the CPU model `EvaluateEditorStudioLight`. They
also check that smooth shading has smaller neighbouring steps than flat
shading on a curved arc. Model tests cover both rigs and the angle
conversions. The darker-texture finding was checked visually in the
editor on `l01_escape` (Studio, Library and Unlit captures). The visual
match against the historical editor itself was not checked side by side,
because the historical editor was not run.

See [Studio lighting](wx-editor-studio-lighting.md) and
[Material fidelity](wx-editor-material-fidelity.md).
