# wxSDKEditor Direct3D 11 Renderer

Smooth Solid now uses smoothing-aware corner normals, an explicit validated
inverse-transpose normal matrix, studio lighting, independent shadows, and
bounded selected-normal diagnostics.

The wx-only backend now consumes position-plus-generated-normal streams,
renders neutral directional shading, and optionally performs one directional
shadow-map pass before the main pass. It remains independent of every
historical renderer/runtime class and preserves Software Diagnostic fallback.

The opt-in Win32 `wxSDKEditor` now owns a standalone Direct3D 11 viewport
backend. It uses Windows SDK `d3d11`, `dxgi`, and `d3dcompiler` only; it does
not link or instantiate `xrRender_R1`, `xrRender_R2`, `XR_3DA`, or `xrGame`.

The CPU caches renderer-neutral scene records (bounding spheres and GPU-ready
instance payloads) per scene, culls them per frame with exact sphere-plane
tests, and groups repeated assets into deterministic batches (see
[Render Batching](wx-editor-render-batching.md)). D3D11 draws each batch with
one `DrawIndexedInstanced` from a single per-frame instance-buffer upload (see
[D3D11 Instancing](wx-editor-d3d11-instancing.md)). Camera-only frames update
visibility, the compacted instance list, frame constants and draws; resident
immutable geometry is reused.

Rendering is static triangles with semantic selection color, optional
wireframe overlay, configurable back-face culling (mirrored instances keep
correct winding), and direct static-mesh triangle picking for selection.
Picking follows what is drawn: with culling on, back faces of one-sided
surfaces are skipped (mirrored instances compensated, two-sided surfaces
always count), and surfaces hidden by View > Show Game-Invisible Geometry
are passed through. The frame clears to the build-1935 editor's
`DEFAULT_CLEARCOLOR` 0x00555555 (neutral gray), so empty space reads as
background rather than as a dark surface. With
the textured preview (the default), each asset is drawn per material slot.
Slots use the historical surface texture, the blender's alpha test or
blending, and the two-sided flag. Fallback colors cover missing textures,
unsupported textures or blenders, and faces without UVs (see
[Textured preview](wx-editor-d3d11-textured-preview.md)). Pass states
follow each blender's editor path, including S_SET blend tokens and
`BmmDold` detail maps (see [Material fidelity](wx-editor-material-fidelity.md)).
Skeletal meshes, animation, environment maps and lightmaps are not
implemented.

`InitializeOffscreen`/`ReadPixels` render the same pipeline into a texture for
the WARP integration tests and the headless `wxSDKEditorRenderBenchmark`.
GPU timestamp queries (shadow, main, overlay) are reported a few frames late
and never block a windowed frame.

The software diagnostic renderer remains selectable under **View > Renderer
Backend** and is the automatic fallback when D3D11 initialization or present
fails.
