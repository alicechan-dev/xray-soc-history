# wxSDKEditor Material Fidelity

How closely the D3D11 textured preview reproduces the build-1935 editor's
own material passes, and where it deliberately does not. Every rule below
comes from the editor compile path (`CBlender_Compile::bEditor`) of
`Editors/ECore/Engine/Blenders`, which is byte-identical to
`xr_3da/xrRender_R1`, and from the data in `shaders.xr`. Nothing is
inferred from later SDK generations.

Code: `editor_assets/EditorHistoricalMaterial.{h,cpp}` (resolver),
`editor_render/d3d11/EditorD3D11Renderer.cpp` (pass states).

## Material model

`ResolveEditorHistoricalMaterial` turns a surface plus its blender into an
`EditorHistoricalMaterial`. Besides the alpha mode it carries the editor
pass states:

| Field | Historical source |
|---|---|
| `blendOp` | `PassSET_Blend_*` / S_SET `Blending` token |
| `alphaTest`, `alphaReferenceValue` | `D3DRS_ALPHAFUNC = D3DCMP_GREATER` against the blender reference |
| `depthTest`, `depthWrite` | `PassSET_ZB(test, write)`; S_SET `Z-test` / `Z-write` |
| `lit` | `D3DRS_LIGHTING`; S_SET `Lighting` |
| `colorScale` | `D3DTOP_MODULATE2X` / `4X` (S_SET "2r" / "4r" modes) |
| `clampAddress` | S_SET `Texture clamp` |
| `baseScaleU/V`, `detailScaleU/V` | `CMatrix` stage transforms (chunk 1 of `shaders.xr`) at time 0 |
| `detailReference` | `CBlender_BmmD` detail stage (`Detail map` texture) |
| `textureFromBlender` | literal stage texture names (`CBlender_Compile::Stage_Texture`, `ParseName`) |
| `homOccluder` | the object is `eoHOM`: the surface is drawn with `editor\wire` (see below) |
| `fidelity`, `fidelityNote` | how faithfully the preview draws this path |

## Editor paths by blender class

| Class | Editor path | Preview |
|---|---|---|
| `LM`, `V`, `BmmD` (`CBlender_B`) | `ZB(TRUE,TRUE)`, `Blend_SET`, lit, `MODULATE` diffuse | Opaque, Exact |
| `BmmDold` (`CBlender_BmmD`) | base `MODULATE` diffuse, then detail map `MODULATE2X` | Opaque with a detail stage, Exact |
| `LM_AREF`, `V_AREF` | alpha test at `Alpha ref` (32 if absent, active even at 0); `SRCALPHA/INVSRCALPHA` if `Alpha-blend`; depth write on | AlphaTest, AlphaTestBlend or Blend |
| `D_TREE`, `D_STILL` | alpha test at 200; blend if `Alpha-blend` | AlphaTest or AlphaTestBlend |
| `MODEL` | `Use alpha-channel`: `Blend_BLEND(TRUE, aref)`; else `Blend_SET` | Opaque or Blend |
| `MODELEbB` | env map stage, base `BLENDTEXTUREALPHA`; `Alpha-Blend`: `ZB(TRUE,FALSE)` + blend | Opaque or Blend, Partial |
| `LmEbB` | env map stage; editor path always `Blend_SET` | Opaque, Partial |
| `S_SET` (`CBlender_Screen_SET`) | one stage; the `Blending` token selects the pass | see below |
| `LmBmmD` | not created by the build-1935 editor palette | Unsupported |
| `LaEmB`, other classes | not modelled | Unsupported (cyan checker) |

`AlphaTestBlend` (blending with an alpha-test reference of 128 or more and
depth writes) is drawn as a cutout: surviving texels are at least half
opaque, so the residual blend is skipped. Its fidelity is `Approximate`
with the note "Drawn as a cutout". A texture's alpha channel never makes a
surface transparent by itself; only the blender does. See
[Vegetation alpha](wx-editor-vegetation-alpha.md).

### S_SET

`S_SET` is no longer drawn as an unsupported checker, and it is not drawn
as an ordinary opaque material either. Each `Blending` token maps to the
exact pass `CBlender_Screen_SET::Compile` emits:

| Token | Mode | Blend | Alpha test | Color scale |
|---|---|---|---|---|
| 0 | SET | none | no | 1 |
| 1 | BLEND | `SRCALPHA/INVSRCALPHA` | `Alpha ref` | 1 |
| 2 | ADD | `ONE/ONE` | no | 1 |
| 3 | MUL | `DESTCOLOR/ZERO` | no | 1 |
| 4 | MUL_2X | `DESTCOLOR/SRCCOLOR` | no | 1 |
| 5 | ALPHA-ADD | `SRCALPHA/ONE` | `Alpha ref` | 1 |
| 6 | MUL_2X (B^D) | two stages blended by diffuse alpha | - | Unsupported |
| 7 | SET (2r) | none | no | 2 |
| 8 | BLEND (2r) | `SRCALPHA/INVSRCALPHA` | `Alpha ref` | 2 |
| 9 | BLEND (4r) | `SRCALPHA/INVSRCALPHA` | `Alpha ref` | 4 |

`Z-test`, `Z-write`, `Lighting` and `Texture clamp` come from the
blender's own properties. The four production `S_SET` surfaces use
`def_shaders\def_add` (ADD, Z-test on, Z-write off, Lighting off). They now
draw additively, unlit, in the sorted late pass, and cast no shadow. Mode 6
stays Unsupported.

### Detail maps (`BmmDold`)

`CBlender_BmmD` binds the detail texture named by its `Detail map` section
(for example `levels\asfalt`) with the stage's `CMatrix` transform. The
preview samples it with `detailScaleU/V` and multiplies the base color by
`detail * 2` (`MODULATE2X`). Every production detail transform is a
constant scale (for example `001c`, 125 x 125). Animated transforms would
be shown at time 0 and marked `Approximate`. A missing detail texture
leaves the base stage alone and is reported (`detailMissingSlots`, Material
Inspector warning).

### Textures named by the blender

`$base0` is the surface texture. `$null` leaves only the diffuse color
(`whiteBase`). Any other literal name, such as `act\act_glass_universal` in
`models\antigas_glass`, replaces the surface texture, exactly as
`CBlender_Compile::Stage_Texture` does. Five production surfaces use a
blender's own base texture.

### HOM occluders (`eoHOM`)

An object whose `EOBJ_CHUNK_FLAGS` (0x0903) has `eoHOM` (bit 3) is an
occlusion mesh, not level geometry. `CEditableObject::IsStatic()` is false
for it, so xrLC never sees it; `SceneBuilder::BuildHOMModel` writes it
only to `level.hom`, and the game never draws it.

The build-1935 editor never draws its surface shaders either.
`CEditableObject::Render` (`Editors/ECore/Editor/EditObjectEditor.cpp`)
draws every edge in black (`RenderEdge(parent,0,0x00000000)`, wireframe,
nearer), then every surface with `Device.m_WireShader` instead of the
surface's own shader. That shader is `editor\wire`
(`CBlender_Editor_Wire`, class `E_WIRE` in `shaders.xr`): `ZB(TRUE,TRUE)`,
no blending, no lighting, `DIFFUSE * TFACTOR` with no texture. The
surface FVF (`0x112`) has no vertex color and `TFACTOR` is white, so the
fill is opaque, unlit white. Two-sided surfaces keep their duplicated back
faces (`FillRenderBuffer`).

The textured preview does the same (`EditorHomOccluderMaterial`): every
slot of a HOM object is `E_WIRE`, white, unlit, opaque, needs no UVs, and
requests no texture. A black wireframe pass of the HOM instances follows
the opaque pass, before blended surfaces. HOM objects cast no shadow in
the textured preview, since they have no light-map shadows in the game.
Fidelity is Exact. Solid Clay, a non-historical view, keeps drawing them
as plain geometry.

Without this, HOM meshes drew their placeholder surface shader. For
example, `lex\lex_escape_homa` in `l01_escape` is a 650 x 490 m occluder
with `def_shaders\def_aref` and `mtl\mtl_fence4` mapped at about 3 texels
per metre. It drew as large flat brown slabs and bars over the level. One
of its pieces plugs the trader bunker's doorway, hiding the stairs down.

View > Show Game-Invisible Geometry hides them (see below).

### Surfaces the game never draws (xrLC `flRendering`)

Every surface also names a level-compiler shader (`m_ShaderXRLCName`). The
game-data root reads `shaders_xrlc.xr`, `Shader_xrLC_LIB`'s flat array of
144-byte `Shader_xrLC` records: `Name[128]`, flags, `vert_translucency`,
`vert_ambient`, `lm_density` (`Editors/ECore/Engine/Shader_xrLC.h`). Names
match case-insensitively, as `Shader_xrLC_LIB::Get` does with `stricmp`.
xrLC skips faces whose shader lacks `flRendering`
(`if (!F->Shader().flags.bRendering) continue;`): they are collision or
shadow only and the game never draws them. The build-1935 editor still drew
them with their engine shader; it loaded the library only for building.

Such a material is `gameInvisible`, with `compilerShaderKnown` and
`compilerShaderFlags` for the Material Inspector. On the local data, 147
surfaces in 104 assets: `def_shaders\def_kolizion` 33 (collision walls,
flags Collision, LIGHT_Vertex), `flora\flora_collision` 113 (tree collision
shapes) and `props\invisible_shadow` 1. One `def_kolizion` surface of
`lex\lex_escape_zabor` is an invisible boundary wall of 55,000 m² around
`l01_escape`. Its engine shader is opaque `def_shaders\def_vertex` and its
texture `prop\prop_Lampa_G_red` is 8 x 8 and fully transparent, so the
build-1935 editor, and this preview with the switch on, drew it as solid
black.

View > Show Game-Invisible Geometry (on by default, as build 1935 drew
it; saved in `wxConfig`) hides what the game never draws. Off:
* `HideEditorHomOccluders` marks the instances of `eoHOM` assets invisible:
  not drawn, decoded, framed against or picked;
* the renderer skips `gameInvisible` slots in the main, late, wireframe
  and clay passes (`drawGameInvisibleSurfaces`), and clicks pass through
  them (`EditorStaticMeshRay::skipSurface`).

`gameInvisible` slots are sorted after the other slots of their category
and never cast preview shadows. The historical editor had no such switch.

## Fidelity levels

| Level | Meaning |
|---|---|
| Exact | every stage of the editor path is drawn |
| Approximate | drawn with a documented simplification (cutout instead of blend, transform at time 0) |
| Partial | a stage is omitted (environment map, invalid detail reference) |
| Unsupported | no confirmed interpretation; cyan fallback checker |

## Production audit (read-only)

`wxSDKEditorMaterialAudit` over the local Object Library (627 objects, 583
static, 2,374 meshes) with its `shaders.xr` (159 blenders):

* 8,625 surfaces, all `Resolved`; none Unsupported;
* 10 HOM occluder objects with 13 surfaces, drawn as `E_WIRE`; 11
  instances in 10 of the 17 levels;
* fidelity: Exact 8,483, Approximate 122, Partial 20 (12 surfaces use an
  animated `.seq` texture shown at its first frame);
* alpha modes: Opaque 7,925, AlphaTest 280, AlphaTestBlend 108, Blend 312;
* blend ops: none 8,205, `SRCALPHA/INVSRCALPHA` 416, `ONE/ONE` 4;
* 685 alpha-tested, 609 two-sided, 17 unlit (13 of them HOM), 40 with a
  detail stage, 5 with a blender-named base texture;
* classes: LM 6,163, V 1,700, LM_AREF 397, D_TREE 147, V_AREF 92, BmmDold
  40, D_STILL 26, MODEL 23, E_WIRE 13, MODELEbB 11, LmEbB 9, S_SET 4.

## Diagnostics

* `wxSDKEditorRenderBenchmark ... --camera x,y,z,yaw,pitch --find-black
  [--hide-game-invisible] [--dump <folder>]` renders 21 shaded textured
  views around the camera, finds pure-black (0,0,0) pixels and names the
  asset surface under each sampled one (culled picks), with its material
  and texture. `--dump` writes the views as PPM. This traced the black
  wall in `l01_escape` to the `def_kolizion` surface above: 1.06% black
  pixels with the switch on, 0.01% (dark texels) with it off.
* `wxSDKEditorModelTests --trace-rays <objects> <level> <game-data> x y z
  pitchMin pitchMax` casts rays from a point and counts first hits per
  asset surface, with each material.

## Not supported

Environment-map stages (`LmEbB`, `MODELEbB`), `S_SET` mode 6, animation
of texture sequences (`.seq` textures show their frame of time 0; see
[Historical textures](wx-editor-historical-textures.md)), video textures
(`.avi`), lightmaps, the game's level passes (R1
`lmap_dt` / `vert_dt` detail via `textures.ltx`), xrLC shader and
game-material semantics, and order-independent transparency. Historical
material editing is not enabled.

See [Color space](wx-editor-material-color-space.md),
[Mipmap policy](wx-editor-mipmap-policy.md),
[Material Inspector](wx-editor-material-inspector.md),
[Material debug modes](wx-editor-material-debug-modes.md) and
[Historical materials](wx-editor-historical-materials.md).
