# wxSDKEditor Preview Scene

Object Library resolution does not change preview geometry. Generic diagnostic
preview markers remain in use; real bounds and meshes require a later audited
mesh/resource bridge.

Converted historical nodes use the existing editable preview path. Origin
metadata may supply a confirmed diagnostic radius/range; unsupported
placeholders use `Unknown`, and nodes without a confirmed source transform are
omitted. No historical renderer or asset lookup is introduced.

The experimental editor now derives a tiny wx-free preview scene from
`EditorTreeModel`. This validates model-to-viewport flow without loading X-Ray
levels, meshes, textures, transforms, or renderer DLLs.

## Derived Scene

`EditorPreviewScene` stores a flat vector of visible preview objects identified
by canonical logical model path. Each object has a label, synthetic position
and size, selection flag, visibility flag, and one preview kind: box, marker,
light, spawn, or unknown. It is not an ECS or scene graph.

`EditorTreePreviewAdapter` rebuilds the scene from stable model pre-order:

* root and folder nodes are excluded;
* object nodes become boxes;
* categories containing `light` become elevated light markers;
* categories containing `spawn` become spawn markers;
* other non-structural nodes become markers;
* X positions advance across a five-column grid and Z advances by row;
* logical paths provide identity and selection matching.

Positions are deterministic placeholders because the neutral model has no real
SDK transforms. Preview state is never serialized and snapshot v2 is unchanged.
A complete rebuild follows selection refresh and all presenter model rebuilds,
including add, rename, move, delete, undo/redo, load, and import.

## Draw List And Software Preview

`EditorPreviewRenderer` implements `IEditorViewportRenderer` but remains
wx-free. It projects world X/Z around the placeholder camera into screen space
and produces `EditorViewportDrawList` line, rectangle, circle, and text
primitives with semantic styles. Selected objects receive a separate highlight
rectangle. Labels can be disabled. The draw list is built on first use after
`Render()`, so only the software backend, which draws it, pays for it.

`wxEditorViewport` translates those semantic primitives to `wxDC` colors and
keeps the existing grid and diagnostic overlay. No graphics API or historical
renderer is connected.

View actions rebuild the derived scene, toggle preview labels, and frame the
selected renderable object by centering the placeholder camera on its synthetic
X/Z position. A folder or empty selection reports a non-fatal status.

Headless tests cover scene add/remove/find/selection/visibility, folder
exclusion, category mapping, deterministic order and placement, path updates
after rename/move/delete, selected highlights, label toggling, empty/zero-size
draw lists, and frame-selected camera behavior. Tests-only builds remain
wxWidgets-free.

Future work may implement another `IEditorViewportRenderer` adapter, but real
assets, picking, gizmos, DirectX/OpenGL/Vulkan, LevelEditor, `xrEProps`, and
runtime renderer targets remain explicitly outside this pass.

The same projection now produces wx-free pick shapes. Left-click selection uses
canonical paths and reverse draw order, while empty space clears selection. See
[wxSDKEditor Preview Picking](wx-editor-picking.md).

Preview positions now come from node-owned transforms rather than traversal
indices. Demo positions are explicit, and selected objects emit semantic X/Z
gizmo lines. See [Transforms](wx-editor-transforms.md) and
[Move Gizmo](wx-editor-gizmo.md).

Placement modes add a transient semantic marker at the prospective X/Z point.
It is not part of `EditorPreviewScene` or document state.

The adapter now resolves a known stable asset ID through the synthetic catalog
before consulting the node category. Unknown and empty IDs deliberately retain
the old category fallback, keeping older and future documents visible. Generic
placement markers use the descriptor preview kind; this remains semantic
placeholder rendering, not a mesh or thumbnail preview.

Nodes carrying an `imported.section.*` ID map to the existing inert Spawn
preview even when the session catalog is unavailable. This keeps saved
development documents inspectable without loading metadata and does not add
mesh, texture, renderer, or runtime-class behavior.

Historical preview uses a separate adapter. It emits generic boxes only for
finite confirmed transforms and identifies them by stable record ID, so
duplicate names remain distinct. Unconfirmed transforms stay in the tree but
are omitted from preview. See [Historical Preview](wx-editor-historical-preview.md).

Converted preview precedence is historical origin class first, then asset ID,
then editable category. Consequently a category edit cannot erase the Glow,
Light, Spawn Point, SceneObject box, or unsupported-placeholder diagnostic.
New synthetic nodes continue to use asset/category behavior.

Resolved historical SceneObjects now use a conservative rotation-safe display
extent derived from real Object Library bounds and instance scale. The software
preview still draws those diagnostic boxes while a parallel `EditorRenderScene`
feeds shared static geometry to the CPU wireframe backend. Bounds remain the
selection policy and fallback. See [Object Bounds Preview](wx-editor-object-bounds-preview.md),
[Render Scene Submission](wx-editor-render-scene-submission.md), and
[Software Wireframe Renderer](wx-editor-software-wireframe-renderer.md).

The preview scene remains the semantic overlay and bounds-picking source. Flat
D3D11 static meshes come from the parallel renderer-neutral render scene.
