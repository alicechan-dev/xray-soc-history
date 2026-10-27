# wxSDKEditor Viewport Host

**Shaded Textured + Shadows** is now the default presentation: historical
surface textures and alpha modes under studio lighting and the sun shadow.
**View > Textured Preview** switches between Unlit Textured, Shaded Textured,
Shaded Textured + Shadows, Solid Clay (the previous neutral presentation)
and Wireframe. The choice persists. The viewport owns the CPU texture working
set and pumps its loader from the 33 ms timer. The status bar reports texture
loading, and the statistics overlay reports material slots, draws, binds,
fallbacks and resident texture memory. See
[Textured preview](wx-editor-d3d11-textured-preview.md).

Object bounds and real-mesh wireframe are off by default and remain explicit
diagnostic toggles in the View menu.

During historical-scene resolution, real geometry appears progressively in
selected/visible/nearest order. A large alphabetically early terrain asset can
no longer monopolize the first solid frames while nearby object geometry waits
for decode.

While the camera moves (held movement keys, smoothed mouse-look rotation,
decaying velocity, or a benchmark sweep) the viewport repaints from
`wxEVT_IDLE` and paces to the display with `Present(1, 0)`. When nothing
moves it falls back to the 33 ms timer, which Windows delivers about every
47 ms. Every paint advances the camera to the current time, so mouse-move
repaints never present a stale view. Geometry decoding runs on a background
worker, so camera input stays responsive while a level loads. `View >
Performance` holds small-object culling, the shadow caster settings, the
per-object A/B diagnostic, a 10 s frame-statistics capture and a 10 s 360 deg
camera sweep; each capture writes one summary line to Output. See
[Camera Motion Performance](wx-editor-camera-motion-performance.md).

View > Shading selects Unlit, Flat, Smooth Solid, or Smooth Solid + Shadows.
The preference is stored in `wxConfig` and does not dirty documents. Shading
Debug provides bounded session-only inspection modes.

`wxSDKEditor` now has a dedicated viewport host ready for later renderer
integration without linking any historical render target.

## Architecture And Ownership

The wx-free `EditorViewportController` owns `EditorViewportState`: dimensions,
focus, pointer/buttons, a small placeholder camera, grid visibility, and
deterministic tick counters. It accepts an injected `IEditorViewportRenderer`.

`wxEditorViewport` owns both the controller and a
`NullEditorViewportRenderer`. The null backend receives resize/render calls but
creates no device and draws nothing. The wx control handles platform events and
uses buffered 2D painting for the current fallback. `MainFrame` owns the wx
control and only invokes grid, reset, and focus commands.

## Current Surface

The non-dockable wxAUI center pane paints a dark neutral background, an optional
2D grid, center axes, and diagnostic text for size, mouse/focus state, camera
values, and the explicit message `Renderer is not connected`. It remains
always visible after layout reset.

Development-only input proves event flow:

* right-button drag changes placeholder yaw and pitch;
* wheel adjusts movement speed between documented bounds;
* focused W/S move Z, A/D move X, and Q/E move Y;
* focus loss clears held movement state;
* View -> Viewport Grid toggles the grid;
* View -> Reset Viewport Camera restores `(0, 1, -5)`, zero angles, and speed 5;
* View -> Focus Viewport transfers keyboard focus.

This is not scene camera logic. It has no picking, gizmos, assets, matrices,
graphics API, swap chain, or X-Ray renderer calls.

Headless tests cover resize clamping and renderer notification, focus and
pointer transitions, right drag, wheel speed, focused/unfocused movement,
deterministic ticks, grid toggling, camera reset, and render-boundary
invocation. Tests-only configuration includes no wx headers and does not
discover or link wxWidgets.

Future integration should implement `IEditorViewportRenderer` in a separate,
target-local adapter while preserving the state/controller contract. Old
`xrEProps`, LevelEditor, and runtime renderer targets remain untouched.

The first concrete consumer is now the wx-free `EditorPreviewRenderer`. It
converts a derived synthetic preview scene into semantic screen-space draw-list
primitives; `wxEditorViewport` alone maps those primitives to wx colors. See
[wxSDKEditor Preview Scene](wx-editor-preview-scene.md).

Left-button presses now use shared wx-free projection/pick shapes to select a
preview path. Right-button camera rotation remains separate. See [wxSDKEditor
Preview Picking](wx-editor-picking.md).

Selected preview objects now expose X/Z move handles. Dragging previews
temporarily, release commits once, Escape cancels, and optional 1.0-unit grid
snap defaults off. No real renderer or 3D gizmo is connected.

The viewport overlay reports the current tool and prospective placement
coordinates. Placement uses the inverse of the same wx-free projection used by
drawing/picking; crosshair feedback is transient. Right drag remains camera-only.

The View menu exposes renderer backend selection, Filled Mesh Preview,
Wireframe Overlay, Backface Culling, Isolate Selected, Object Bounds, and
diagnostic software-wireframe controls. View > Lighting (rig, shadows,
light direction, ambient strength) and View > Texture Filtering (filter,
mipmaps) are saved in `wxConfig`. View > Material Debug is session-only
and draws its legend at the bottom left of the viewport. View > Show
Game-Invisible Geometry (on, saved in `wxConfig`) hides HOM occluders and
surfaces whose xrLC shader is not rendered, which the game never draws;
clicks then pass through them. See
[Material fidelity](wx-editor-material-fidelity.md#surfaces-the-game-never-draws-xrlc-flrendering).
View > Show Compiled Game Level (on, saved in `wxConfig`) draws the geometry
that exists only in the level's compiled game data; see
[Compiled game level](wx-editor-compiled-level.md).
View > Material Inspector opens the read-only material pane. None of these changes the
document or its history. See
[Material color space](wx-editor-material-color-space.md),
[Mipmap policy](wx-editor-mipmap-policy.md),
[Material debug modes](wx-editor-material-debug-modes.md) and
[Material Inspector](wx-editor-material-inspector.md).
Projected bounds, picking, selection, and framing share the same conservative
real-bounds extent when a reference resolves. Static source positions/indices
are handled by standalone D3D11 filled/depth rendering by default. The bounded
CPU wireframe pass remains selectable. Picking remains bounds-based.
