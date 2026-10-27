# Project

## What this is

An unofficial restoration workspace for the historical **X-Ray /
S.T.A.L.K.E.R.: Shadow of Chernobyl build 1935** source snapshot. The
`restoration-1935` branch makes the 2003-era tree build and run with
**Visual Studio 2022**, **CMake** and **Win32**, and rebuilds the missing
SDK tooling in a safe, auditable way. It contains no original game assets.

The work has two tracks:

| Track | Goal | State |
|---|---|---|
| Engine and runtime | Compile and run the historical engine (`xrCore`, `xrCDB`, `xrLUA`, `xrXMLParser`, `xrParticles`, `xrCompress`, `xrSE_Factory`, `xrNetServer`, `xrSound`, `XR_3DA`, `xrCPU_Pipe`, `xrRender_R1`, `xrRender_R2`, `xrGame`) | Builds in Win32 Debug; starts, loads scripts and ALife data and enters level loading; still experimental (see [README](../../README.md)) |
| SDK and tools | Restore editors, converters and validators | CMake shells for many historical tools; the main new work is the standalone **wxSDKEditor** |

## wxSDKEditor

`Editors/wxSDKEditor` is a new, standalone level editor built with
wxWidgets and Direct3D 11. It is **not** a port of the historical Borland /
VCL LevelEditor. It reads build-1935 data directly from documented formats
and never loads the historical editor, runtime or renderer DLLs.

What it does today, in the order it was built:

* Editable documents: tree model, properties, selection, undo/redo command
  history, snapshots (development format v5), dockable layout.
* Historical scenes: `.level` files open read-only (probe, bounded
  decompression, decoders for scene objects, lights, glows and spawn
  points) and convert one way into an editable snapshot with immutable
  origin metadata. There is no `.level` export.
* Object Library: the `.object` files are indexed read-only, and static
  meshes are decoded with bounded readers (positions, faces, smoothing
  groups, UVs, surfaces).
* Viewport: a Direct3D 11 renderer (hardware or WARP) with instancing,
  frustum culling, shadow maps, smooth/flat shading, picking, a move
  gizmo, placement, overlays and performance capture. A software
  wireframe backend remains for diagnostics.
* Historical materials: surfaces are classified through `shaders.xr`, DDS
  textures load in the background, and the textured preview follows each
  blender's editor pass. There is also a read-only Material Inspector and
  Material Debug views (see [Current state](current-state.md)).

Code layout:

| Path | Content |
|---|---|
| `include/editor_model`, `src/editor_model` | wx-free document, tree and command model |
| `include/editor_app`, `include/editor_ui`, `include/editor_view` (+ `src/`) | presenter, GUI-neutral UI interfaces, camera framing, move gizmo, picking and preview drawing |
| `include/editor_scene`, `src/editor_scene` | historical `.level` probing, decoding and conversion |
| `include/editor_assets`, `src/editor_assets` | Object Library, mesh decoder, surfaces, `shaders.xr`, DDS, game-data root, `textures.ltx` |
| `include/editor_render`, `src/editor_render` | renderer-neutral scene, batching, working sets, inspection; `d3d11/` holds the Direct3D 11 renderer |
| `src/*.cpp` (wx) | `MainFrame`, viewport host, panes (Object Library, Scene Inspector, Material Inspector, ...) |
| `tests/` | headless model tests, WARP renderer tests, the read-only production audit and benchmark |

## Build and test

wxSDKEditor and its tests are opt-in and Win32-only. wxWidgets comes from
vcpkg (`wxwidgets:x86-windows`); it is not vendored.

```bash
cmake -S . -B build-wx-sdk-editor-check -G "Visual Studio 17 2022" -A Win32 \
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake \
  -DBUILD_XR_WX_SDK_EDITOR=ON -DBUILD_XR_WX_SDK_EDITOR_MODEL_TESTS=ON
cmake --build build-wx-sdk-editor-check --config Release --target wxSDKEditor \
  wxSDKEditorModelTests wxSDKEditorD3D11Tests wxSDKEditorMaterialAudit \
  wxSDKEditorRenderBenchmark -- //m:1 //v:minimal //clp:ErrorsOnly
```

| Target | Purpose |
|---|---|
| `wxSDKEditor` | the editor |
| `wxSDKEditorModelTests` | headless, wx-free and D3D-free tests; also builds alone with only `-DBUILD_XR_WX_SDK_EDITOR_MODEL_TESTS=ON` (tests-only configuration) |
| `wxSDKEditorD3D11Tests` | pixel tests of the production renderer on WARP |
| `wxSDKEditorMaterialAudit` | read-only audit of surfaces, materials and textures over local data |
| `wxSDKEditorRenderBenchmark` | headless viewport benchmark of a `.level` |

The audit and benchmark take the Object Library **objects directory** for
`--library`, the game-data root (the folder holding `textures\` and
`shaders.xr`) for `--game-data`, and one or more `--level` files. These
paths point to the user's own local data and are never committed.

## Key documents

* [Experimental wxWidgets SDK Editor](../tools/wx-sdk-editor.md)
* [SDK restoration plan](../tools/sdk-restoration-plan.md) and
  [Tools and SDK status](../tools/status.md)
* [Material fidelity](../tools/wx-editor-material-fidelity.md),
  [Textured preview](../tools/wx-editor-d3d11-textured-preview.md),
  [D3D11 performance](../tools/wx-editor-d3d11-performance.md)
