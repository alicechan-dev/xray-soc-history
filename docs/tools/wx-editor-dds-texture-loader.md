# wxSDKEditor DDS Texture Loader

`DecodeEditorDdsTexture` (`editor_assets/EditorDdsTexture.{h,cpp}`)
validates and decodes one 2D DDS image in memory. It is self-contained. No
external image converter, D3DX, FreeImage or historical runtime DLL is
involved.

## Supported layouts

| Source | Output | Notes |
|---|---|---|
| FourCC `DXT1` | `BC1_UNORM` | blocks copied as-is |
| FourCC `DXT3` | `BC2_UNORM` | blocks copied as-is |
| FourCC `DXT5` | `BC3_UNORM` | blocks copied as-is |
| 32-bit RGB, masks `00ff0000/0000ff00/000000ff`, alpha `ff000000` | `B8G8R8A8_UNORM` | passthrough |
| same masks, no alpha | `B8G8R8A8_UNORM` | alpha set to 255 |
| 24-bit RGB | `B8G8R8A8_UNORM` | expanded |
| 16-bit `R5G6B5` | `B8G8R8A8_UNORM` | expanded with rounding |

Texels keep the DDS's own encoding: no sRGB conversion, matching the
historical fixed-function sampling. Every stored mip level is uploaded.
The loader keeps single-level files single-level. The texture working set
then completes the chain of fully opaque ones on its loader thread (BC
decoded to BGRA8, box filtered). Textures with transparent texels keep
one level, as build 1935 did. Stored chains are never replaced. See
[Mipmap policy](wx-editor-mipmap-policy.md).

## Rejected

* **UnsupportedFormat**: cube maps, volume textures, DX10 headers, other
  FourCC codes, luminance and other channel layouts, dimensions above the
  limit, block-compressed images whose top level is not a whole number of
  4x4 blocks (Direct3D 10+ requirement), decoded size above the limit.
* **Malformed**: short files, wrong magic, header or pixel-format size,
  zero dimensions, mip counts beyond the dimensions or limit, truncated mip
  data.

The output texture is assigned only on success.

## Limits (`EditorDdsLimits`)

Dimension 4096, 16 mip levels, 32 MB per file, 96 MB decoded.

## Production result

All 929 referenced and present local textures decode: DXT1 894, DXT3 28,
DXT5 6, BGRA8 1, together 112.5 MB GPU-ready. 44 of them have a single mip
level.

## Tests

`EditorMaterialTests.cpp`: BC1 single level and four-level chain, BC2,
BC3, A8R8G8B8, X8R8G8B8, R8G8B8, R5G6B5, invalid magic and header size,
short file, zero size, truncated mip, excessive mip count, unaligned BC,
DX10, cube map, luminance, dimension, decoded-size and file-size limits.
