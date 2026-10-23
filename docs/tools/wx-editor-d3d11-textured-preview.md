# wxSDKEditor D3D11 Textured Preview

The wx-only D3D11 renderer draws historical static objects with their
surface textures, alpha modes and two-sided flags, under the existing
studio lighting and the world-fixed 2048x2048 sun shadow.

## Preview modes (View > Textured Preview)

| Mode | Renderer options |
|---|---|
| Unlit Textured | textured, unlit |
| Shaded Textured | textured, smooth solid lighting, no shadows |
| **Shaded Textured + Shadows** (default) | textured, smooth solid lighting, shadows |
| Solid Clay | the previous untextured preview: one draw per batch |
| Wireframe | wireframe overlay only |

The choice is persisted (`/viewport/preview_mode`).

## Vertex format

32 bytes: `POSITION` (0), `NORMAL` (12), `TEXCOORD0` `R32G32_FLOAT` (24).
Instance data is unchanged (160 bytes, slot 1). See
[UV mapping](wx-editor-historical-uv-mapping.md).

## Material slots

At geometry upload, each asset's faces are grouped by (surface, mesh has
UVs). Each group becomes a material slot with its own index range and a
32-byte material constant buffer (`b2`). Slots are ordered opaque, then
alpha test, then blend. See [Material batching](wx-editor-material-batching.md).

Per frame, a slot settles into one display state:

| State | Look |
|---|---|
| Textured | base texture (`t0`, anisotropic, wrap) |
| Pending | clay (texture still loading) |
| Clay | no game-data root or no texture source |
| Missing texture | magenta checker |
| Unsupported or malformed texture, or device refused it | orange checker |
| Unsupported blender | cyan checker |
| No UVs | flat yellow |
| Unassigned faces | flat grey |

## Shading

`albedo * (hemisphere + camera fill + key * shadow) + specular`, the same
terms as clay with the texel instead of the clay color. Selected instances
blend 35% toward the selection color. Two-sided surfaces are not culled and
light the side facing the camera. The side is decided with the screen-space
geometric normal, so mirrored instances and disabled culling behave
correctly.

## Alpha

* Alpha test discards `alpha < (ref + 0.5) / 255`, matching
  `D3DCMP_GREATER`.
* Blend slots draw after all opaque and cutout slots with SRCALPHA /
  INVSRCALPHA and depth writes off, batches far to near. Ordering is per
  batch, not per triangle.

## Shadows

Opaque slots cast as one range per batch. Alpha-test slots with a resident
texture cast through `ShadowCutoutPS`, so holes stay holes. Blend slots do
not cast. Solid Clay keeps the previous single-range casters.

## Verified

WARP integration tests (`EditorD3D11TexturedTests.cpp`) check pixels for:
UV regions of a quadrant texture; selection tint; a two-surface mesh; a
texture shared by two assets; fifty instances in two instanced draws;
missing, unsupported, malformed, unsupported-blender and no-UV fallbacks;
LM_AREF cutout against an opaque blender on the same alpha texture; blending
over the background and over opaque geometry; two-sided back faces shading
like front faces; textured shading against clay; a DXT1 mip chain; cutout
shadows (none, half and full plates); texture-creation failure; GPU budget
eviction and reload; resize; device re-creation; game-data root change and
removal.

Manual check in the editor with `l01_escape` and `l02_garbage`: textures
resolve automatically, all five modes switch, frame capture runs, picking
and framing work, the detail pane and SDK Data Paths dialog show resolution
status, and the editor exits cleanly.

Visual fidelity to the historical LevelEditor viewport is **not** claimed:
lighting is the editor's studio rig, not historical lightmaps or hemisphere
data.
