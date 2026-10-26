# wxSDKEditor Historical Materials

The standalone wxSDKEditor previews build-1935 static objects with their
historical surfaces: one texture, one UV set, the engine shader's alpha
behaviour and the two-sided flag. Everything is read from the `.object`
file and the game-data root's `shaders.xr`. Nothing is inferred from later
SDK generations. No historical runtime or renderer DLL is loaded.

Code: `editor_assets/EditorHistoricalMaterial.{h,cpp}`,
`editor_assets/EditorGameDataRoot.{h,cpp}`.

## Surface records

`CEditableObject::Load` (`Editors/ECore/Editor/EditObjectIO.cpp`) reads one
of three layouts; `ParseEditorHistoricalSurfaces` decodes all three and
requires the chunk to be consumed exactly.

| Chunk | Id | Record |
|---|---|---|
| `EOBJ_CHUNK_SURFACES3` | `0x0907` | name, shader, xrLC shader, game material, texture, vmap (stringZ); u32 flags, u32 FVF, u32 tc count |
| `EOBJ_CHUNK_SURFACES2` | `0x0906` | as SURFACES3 without the game material |
| `EOBJ_CHUNK_SURFACES` | `0x0905` | name, shader, u8 two-sided, u32 FVF, u32 tc count, texture, vmap; the xrLC shader is `default` |

Only `CSurface::sf2Sided` (bit 0) is interpreted. A surface declaring zero
texture-coordinate sets is malformed. Every production surface declares
exactly one.

## Shader library (`shaders.xr`)

`CResourceManager::OnDeviceCreate` (`xr_3da/ResourceManager_Loader.cpp`)
reads top-level chunk 2: one sub-chunk per blender. Each starts with
`CBlender_DESC` padded to 176 bytes: class id stored as a reversed u64,
`cName[128]`, `cComputer[32]`, `cTime`, and version at byte 172. Property
records follow (`Editors/ECore/Engine/Properties.h`): u32 type, stringZ name,
then a payload sized by type: marker 0, matrix/constant/texture 64,
integer/float 12, bool 4, token 8 + 68 per item, CLSID 16. Unknown types end
the walk and mark the blender's properties incomplete. Compressed
(`shENGINE`) libraries are reported unsupported.

## Alpha classification

The renderer follows the editor compile path (`C.bEditor`) of each blender
class in `xr_3da/xrRender_R1/Blender_*.cpp`. Alpha test is `D3DCMP_GREATER`
(`xr_3da/Device_create.cpp`): a texel survives when `alpha * 255 > ref`.

| Blender class | Editor path | Preview mode |
|---|---|---|
| `LM`, `V`, `BmmD` | no alpha test, no blending | Opaque |
| `BmmDold` | base, then detail map `MODULATE2X` | Opaque with detail stage |
| `LmEbB` | environment map stage (not drawn), `Blend_SET` | Opaque, Partial |
| `LM_AREF`, `V_AREF` | alpha test at `Alpha ref` (32 if absent); blend if `Alpha-blend` | AlphaTest, AlphaTestBlend, or Blend when the reference is below 128 |
| `D_TREE`, `D_STILL` | alpha test at 200; blend if `Alpha-blend` | AlphaTest or AlphaTestBlend |
| `MODEL` | blend with `Alpha ref` when `Use alpha-channel` | Opaque or Blend |
| `MODELEbB` | blend when `Alpha-Blend`, no depth write; environment map not drawn | Blend or Opaque, Partial |
| `S_SET` | one stage, `Blending` token (SET, BLEND, ADD, MUL, MUL_2X, ALPHA-ADD, 2r/4r) | per token; mode 6 Unsupported |
| `LmBmmD`, `LaEmB`, anything else | not confirmed | **Unsupported** (cyan checker) |

The pass states, S_SET tokens, detail maps and fidelity levels are
described in [Material fidelity](wx-editor-material-fidelity.md).

A DDS alpha channel never makes a surface transparent by itself. Only the
blender decides. `AlphaTestBlend` is drawn as a cutout, so the residual
blend over surviving texels is not applied.

Material statuses: `Resolved`, `NoShaderLibrary` (no `shaders.xr`; drawn
opaque), `UnknownShader`, `UnsupportedBlender`, `MissingTexture` (empty
reference), `InvalidTexture` (unsafe reference).

## Production audit (read-only)

`wxSDKEditorMaterialAudit` over the local build-1935 Object Library
(627 objects, 583 static) and its `shaders.xr` (159 blenders):

* 8,625 surfaces: 8,600 SURFACES3, 5 SURFACES2, 20 legacy SURFACES; 609
  two-sided; all with one texture-coordinate set;
* all 8,625 resolved; the 4 `S_SET` surfaces (`def_add`) now draw as
  additive, unlit, late-pass materials;
* the 13 surfaces of the 10 HOM occluder objects (`eoHOM`) are drawn with
  `editor\wire` (`E_WIRE`) instead of their own shaders; see
  [Material fidelity](wx-editor-material-fidelity.md#hom-occluders-eohom);
* alpha modes: Opaque 7,925, AlphaTest 280, AlphaTestBlend 108, Blend 312;
* fidelity: Exact 8,483, Approximate 122, Partial 20;
* blender classes: LM 6,163, V 1,700, LM_AREF 397, D_TREE 147, V_AREF 92,
  BmmDold 40, D_STILL 26, MODEL 23, E_WIRE 13, MODELEbB 11, LmEbB 9,
  S_SET 4.

## Not supported

Environment-map stages, `S_SET` mode 6, `textures.ltx` detail
associations (used only by the game's level passes; shown as metadata in
the [Material Inspector](wx-editor-material-inspector.md)), lightmaps,
`.thm` metadata (absent from the local data), animation of `.seq`
textures (their first frame is shown), video textures,
xrLC shader semantics, game-material semantics, and per-triangle
transparency sorting.

See [Historical UV mapping](wx-editor-historical-uv-mapping.md),
[Historical textures](wx-editor-historical-textures.md) and
[Textured preview](wx-editor-d3d11-textured-preview.md).
