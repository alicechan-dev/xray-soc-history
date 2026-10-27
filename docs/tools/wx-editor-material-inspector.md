# wxSDKEditor Material Inspector

A read-only pane (View > Material Inspector) that explains how the preview
draws one object's materials. It edits nothing: no document change, no
dirty flag, no command history. Historical material editing is not
enabled.

Code: `editor_render/EditorMaterialInspection.{h,cpp}` (wx-free builder),
`src/wxMaterialInspector.{h,cpp}` (pane), `MainFrame::RefreshMaterialInspector`.

## What it inspects

The selected scene object wins. Without one, the selected Object Library
entry is used. The header shows:

* asset ID and whether it came from the scene or the Object Library;
* source file (library-relative), meshes, surfaces, triangles,
  unassigned faces;
* geometry status (decoded, or "not decoded": face counts are known only
  for assets the viewport has decoded);
* UV status per mesh;
* the game-data root summary, including `textures.ltx` counts;
* for a HOM occluder (`eoHOM`), a line saying it is drawn with
  `editor\wire` and never drawn by the game. Its slots show Blender Class
  `E_WIRE`, Texture Status "not drawn: HOM occluder", unlit, no shadow
  (see [Material fidelity](wx-editor-material-fidelity.md#hom-occluders-eohom)).

Each surface is a slot in the list. Slots with warnings are prefixed with
`!`. Selecting a slot shows its rows:

| Row | Content |
|---|---|
| Surface, Engine Shader, Blender Class | from the `.object` and `shaders.xr` |
| Material Status, Fidelity | resolver status and fidelity note |
| Compiler Shader, Game Material | xrLC shader and game material as stored; the xrLC shader's `shaders_xrlc.xr` flags in brackets |
| In Game | for an xrLC shader without Rendering: "not drawn" (collision or shadow only) |
| Surface Texture, Base Texture (blender) | the surface reference, and a blender's own texture if it replaces it |
| Texture Status, Texture File | working-set state (Queued, Ready, Resident, Missing, ...) or catalog resolution |
| Dimensions, Format, Mip Levels | when the viewport has loaded the texture; generated levels are marked |
| Mip Note | why a single-level texture kept one level |
| Texture Sequence | for a `.seq` texture: the shown frame, frame count, rate and `cycled` |
| textures.ltx Association / Specification | metadata only (see below) |
| Alpha Policy, Blending, Depth Test / Write | the editor pass states |
| Sidedness, Lighting, Color Scale, Casts Shadow, Texture Address | as resolved |
| Base / Detail UV Scale, Detail Texture, Detail Status | stage transforms and the BmmD detail map |
| UV Map, Faces | vertex map name; triangles and meshes using the slot |
| Warning | unresolved material, non-Exact fidelity, missing texture or detail, unused slot, meshes without UVs |

## Refresh

The frame's 100 ms background timer rebuilds the inspection only while
the pane is shown, and only when a key changes. The key covers the asset,
its origin, geometry presence, texture working-set counts, the game-data
generation and the library size. Texture progress therefore updates the
pane without per-frame work. The inspection reads only what the editor
already holds: it requests no texture, decodes nothing and opens no file.
Selecting a different slot keeps the asset, and a rebuild keeps the
selected slot.

## textures.ltx

`$game_textures$\textures.ltx` is evidenced in build 1935:
`CResourceManager::OnDeviceCreate` reads `[association]` (detail texture
and scale) and `CTexture::Preload` reads `[specification]` (bump mode,
material). `CBlender_Compile` uses an association only when compiling a
level element with `bDetail` (R1 `lmap_dt` / `vert_dt`). The editor path
(`bEditor`) compiles the base stage only. The preview therefore never
applies these entries. The inspector shows them as metadata, labelled
"game level passes only; not drawn by the editor path".
`EditorTextureDescriptions` parses the file read-only (4 MiB limit). The
local file has 419 associations and 742 specifications. There are no
`.thm` files in the local data.

## Verification

Model tests cover a decoded asset with a resolved, an unsupported and an
unused slot, the texture states, `textures.ltx` metadata, the no-game-data
case, the Object Library-only case and an unknown asset. In the editor
(automated harness, `l01_escape`), clicking a tree selected
`trees\tree_topol1` and the pane listed its 5 slots. Selecting slot 1
showed `D_TREE`, Approximate (cutout). The title stayed clean and
Undo/Redo stayed disabled.
