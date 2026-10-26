# wxSDKEditor Mipmap and Filtering Policy

## Source chains are authoritative

A DDS file with several mip levels is uploaded exactly as stored. Nothing
is regenerated, re-encoded or replaced. The original file is never
written.

## Single-level textures

Build-1935 game data contains single-level textures, including 2048 x 2048
terrain. Minified, these alias badly. The texture working set completes
their chain on its loader thread (`GenerateEditorTextureMips`):

* BGRA8 sources are box filtered. Each destination texel averages its
  exact source footprint, so odd dimensions lose no texels (a 5 x 3 level
  averages 2 x 2, 2 x 1, 1 x 2 and 1 x 1 footprints). Alpha is averaged
  like color, as the historical box-filter tools did.
* BC1/BC2/BC3 sources are first decoded to BGRA8 with the Direct3D 10
  block rules: BC1 three-color mode with transparent black when
  `color0 <= color1`, BC2 explicit 4-bit alpha, BC3 interpolated alpha.
  Then they are filtered as above. No compressed mip payload is invented:
  generated levels stay BGRA8.
* The whole decoded chain is limited to 32 MiB per texture
  (`EditorMipGenerationLimits`). Above it the texture keeps one level, and
  `mipNote` says why.

Records report `sourceMipLevels`, `generatedMips` and
`decompressedFromBlocks`, both in the Material Inspector and in the audit.

### Textures with transparent texels keep one level

A single-level texture whose level 0 has any texel with alpha below 255
keeps the file's single level and stays in its stored format
(`EditorTextureHasTransparentTexels`, `keepTransparentSingleLevel`). That
means BC1 transparent black, a BC2 nibble below 15, a BC3 alpha below 255,
or a BGRA8 alpha byte below 255. Its `mipNote` says why.

This is the build-1935 behaviour. `CRender::texture_load` loads the file
with its own level count, and `TW_LoadTextureFromTexture`
(`Editors/ECore/Engine/Texture.cpp`) creates the texture with
`t_from->GetLevelCount()` and copies levels with `D3DX_FILTER_NONE`. The
engine never generated levels.

Generating them would change what the material draws:
* Averaged alpha changes the alpha test. `mtl\mtl_fence4` (DXT1 128 x 128,
  25% of texels pass `def_aref`'s alpha > 33) averages to alpha 64. 56% of
  texels pass at level 4 and 100% at level 6, so distant fences turned
  into solid sheets.
* Averaged color includes the black of transparent DXT1 texels. The
  passing texels darkened from (50, 40, 33) to (13, 10, 8).

On the local data, all 27 single-level textures with transparent texels
are drawn with alpha test or blending: fences, barbed wire, grates, the
grass and bush detail objects (`det\*`, `details\blend`) and
`tree\tree_fuflo`. A few are also used by an opaque surface somewhere,
which then aliases as in build 1935. The 17 fully opaque single-level
textures (all 13 terrain sheets among them) keep their generated chains.
Their alpha is 255 everywhere, so averaging only smooths color.

Coverage-preserving levels (alpha rescaled per level to keep the share
that passes the reference) were not used. The reference belongs to the
surface, not the texture, and the method is not historical.

### Cost

On the local data, decoded surfaces draw 943 textures. 44 of them are
single-level: 17 get a generated chain after BC decoding, and 27 keep
their one level. GPU bytes for all of them grow from 115.3 MB as stored to
349.5 MB, because decoded BGRA8 is 4 to 8 times larger than BC (354.0 MB
when every single-level texture got a chain). Per level the working set
grows modestly: `l01_escape` from 28.9 to 40.0 MB. `l12_stancia` grows
the most, from 24.8 to 82.8 MB (large terrain sheets). Eviction keeps
using the existing GPU byte budget.

## Filtering

View > Texture Filtering is saved in `wxConfig`:

| Filter | Sampler |
|---|---|
| Point | `MIN_MAG_MIP_POINT` |
| Trilinear | `MIN_MAG_MIP_LINEAR` |
| Trilinear, LOD Bias -1 (build 1935) | trilinear with `MipLODBias = -1`, as the editor's `D3DSAMP_MIPMAPLODBIAS` |
| Anisotropic 4x / 8x / 16x | anisotropic, 8x by default |
| Mipmaps (check) | off clamps sampling to level 0, for comparison |

The historical editor used trilinear when `rsFilterLinear` was set (the
default) and point filtering otherwise, with LOD bias -1. The preview
defaults to 8x anisotropic for clarity on the grazing angles of terrain.
The historical setting stays one menu click away.

Samplers are cached by filter, mipmaps and address mode (wrap or clamp).
`samplerCreations` counts creations, and benchmark sweeps create none
while measuring. The clamp sampler serves S_SET `Texture clamp` stages.

## Verification

Model tests check a 1 x 1 chain, 5 x 3 footprint values, alpha
averaging (with the transparency policy off), the byte limit, BC1 four-
and three-color decoding, BC2, BC3, single-level BC chains and untouched
source chains. They also check transparency detection per format,
including BC1 index 3 only in three-color mode, texels outside partial
blocks, and truncated levels. Textures with transparent texels keep one
level, in BC form, with a note. WARP tests check that a minified quad
samples a stored small level (not level-0 red), that mipmaps off keeps
level 0, sampler reuse, and that point filtering keeps pure texel colors
while trilinear blends. A further WARP test tiles a half-transparent
single-level cutout 64 times and minifies it past 1 x 1: it stays about
half see-through. With the policy off, all 1,156 pixels drew solid. The Mip Level debug view showed
plausible level hues in the editor on `l01_escape` (manual capture).

See [DDS texture loader](wx-editor-dds-texture-loader.md) and
[Texture working set](wx-editor-texture-working-set.md).
