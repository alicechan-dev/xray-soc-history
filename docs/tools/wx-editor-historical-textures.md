# wxSDKEditor Historical Textures

Surface texture references name a texture without an extension, relative
to `$game_textures$`, which build-1935 `fsgame.ltx` maps to
`$game_data$\textures\`. The engine opened `<reference>.dds` there. The
editor resolves references the same way, read-only.

Code: `editor_assets/EditorHistoricalTexture.{h,cpp}`,
`editor_assets/EditorGameDataRoot.{h,cpp}`.

## Game-data root

The user configures one **game-data root**: a folder containing `textures\`
and `shaders.xr`, or the `textures` folder itself (its parent is then the
game-data root). It is separate from the Object Library root, persisted in
wxConfig under `/textures/game_data_root`, and shown with a validation
status in **Tools > SDK Data Paths**.

When none is configured, the editor checks two fixed candidates beside the
Object Library root (`<parent>\gamedata`, `<parent>\gamedata_unpacked`), and
prefers one that also has `shaders.xr`. Nothing else is scanned. A detected
root is used for the session and reported in Output; **Detect** in the
dialog persists it. If no root can be found when a level is opened, the
editor asks once per session. Without a root, surfaces draw as clay.

## Reference normalization

`NormalizeEditorTextureReference` maps `/` to `\` and ASCII letters to
lower case (Windows file-system semantics). It rejects empty and overlong
references, control characters, drive, stream and wildcard characters
(`: * ? " < > |`), leading separators (absolute and UNC paths), empty
components, `.`/`..` and components ending in a dot or space.

## Catalog

`EditorHistoricalTextureCatalog` lists `<texture root>\**\*.dds` once
(metadata only; no texture is opened) and indexes them by normalized
relative path. Links and junctions are skipped. Depth and file counts are
bounded. Two files that differ only by letter case make that ID
`Ambiguous` rather than picking one. Resolution statuses: `Resolved`,
`Missing`, `Ambiguous`, `InvalidReference`, `NoCatalog`.

`LoadEditorHistoricalTexture` opens a resolved file only after confirming,
with link-resolved canonical paths, that it lies inside the texture root.

## Local inventory

The local build-1935 data holds 2,183 DDS files (471 MB): DXT1 1,488,
DXT3 536, DXT5 78 (+15 cube maps), A8R8G8B8 58 (+1 cube), R5G6B5 4, DXT1
cube 3. 19 cube maps, no case collisions, 472 files with a single mip level.
There are no `.thm` files.

The 627 objects reference 936 distinct textures. 929 resolve and decode.
7 are absent from the data: `prop\prop_vagon_iov`, `prop\prop_vagon_iov2`,
`prop\prop_vagon_iov_d`, `prop\prop_vagon_iov_gr`, `prop\prop_w`,
`water\water_pool1`, `water\water_pool2`. They draw the magenta checker.

`wxSDKEditorMaterialAudit` classifies each unresolved reference from a
read-only listing of the texture tree (names only). It reports the
expected file, role (base or detail), materials, assets and levels:

| Reference | Category | Used by |
|---|---|---|
| `water\water_pool1` | texture sequence (`.seq`, 15 fps, 50 frames; frames exist as `.dds`) | 5 assets, 5 levels |
| `water\water_pool2` | texture sequence (`.seq`, 25 fps, 50 frames; frames exist as `.dds`) | 4 assets, 4 levels |
| `prop\prop_vagon_iov`, `_iov2`, `_iov_d`, `_iov_gr` | metadata only: named in `textures.ltx`, no file | 4 `iov\vagon_*` assets, `l04_darkdolina` |
| `prop\prop_w` | genuinely absent | `antenna_home`, `l10u_radar_bunker` |

`CTexture::Load` (`SH_Texture.cpp`) treats `<name>.seq` as an animated
sequence: an optional `cycled` line, the frame rate, then one frame
texture per line, chosen by time. The preview does not animate textures,
so these surfaces keep the magenta checker. No frame is substituted and
no texture is fabricated.

`textures.ltx` (419 `[association]` and 742 `[specification]` entries) is
parsed read-only as metadata; see
[Material Inspector](wx-editor-material-inspector.md).

Per level (static instances, textures, decoded MB, missing):

| Level | Instances | Textures | MB | Missing |
|---|---|---|---|---|
| l01_escape | 3,263 | 339 | 28.0 | water_pool1 |
| l02_garbage | 1,153 | 278 | 21.4 | water_pool1 |
| l03_agroprom | 1,170 | 262 | 29.7 | water_pool2 |
| l04_darkdolina | 28 | 132 | 17.4 | 4 vagon textures, water_pool1 |
| l04u_darklab | 111 | 110 | 8.2 | - |
| l05_bar-rostok | 641 | 315 | 25.3 | - |
| l06_yantar | 876 | 398 | 30.6 | - |
| l07_military | 1,360 | 192 | 20.7 | water_pool2 |
| l08_deadcity | 1,313 | 274 | 22.1 | water_pool2 |
| l09_swamp | 2,827 | 76 | 7.6 | water_pool1 |
| l10_radar | 420 | 279 | 21.2 | - |
| l10u_radar_bunker | 165 | 108 | 12.2 | prop_w |
| l10u_secret_lab | 68 | 75 | 6.7 | - |
| l12_stancia | 182 | 172 | 24.3 | - |
| l12u_sarcofag | 61 | 80 | 9.1 | - |
| l13_generators | 1,611 | 206 | 17.4 | water_pool1 |
| l13u_warlab | 154 | 102 | 11.1 | - |

See [DDS loader](wx-editor-dds-texture-loader.md),
[Texture working set](wx-editor-texture-working-set.md) and
[Material security](wx-editor-material-security.md).
