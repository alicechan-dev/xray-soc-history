# wxSDKEditor camera controls

The wx-only viewport uses RMB free-look. Drag right looks right and drag up
looks up. The old vertical behavior was inverted because downward-growing
window Y was added to a pitch convention that the camera projection negates.
Horizontal yaw was already correct.

`View > Camera Controls` stores independent horizontal/vertical inversion and
mouse sensitivity in `wxConfig`; these user preferences never alter a document,
snapshot, history, or repository file. RMB capture anchors its first motion,
clamps pitch to +/-89 degrees, wraps yaw, hides/restores the cursor, and is
released on button-up, focus loss, destruction, and shutdown.

W/S moves along the full camera forward vector (yaw and pitch), A/D along its
horizontal right vector, and Q/E world-down/world-up. Mouse rotation and
movement are exponentially smoothed with wall-clock time and settle exactly,
so frame rate does not change speed. `View > Camera Controls > Movement
Speed...` sets 0.5-50 units per second; the mouse wheel still adjusts it.

While any of this motion is active the viewport renders continuously at the
display rate. Every paint advances the camera first, so mouse-move repaints
never show a duplicate frame. See
[Camera Motion Performance](wx-editor-camera-motion-performance.md).

## Frame Selected

`View > Frame Selected` aims the camera at the center of the selected object's
transformed world bounds. The distance fits the bounding sphere in the
60-degree vertical field of view (at least 2 units). Every candidate view
looks straight at that center, so the object stays in the middle of the
viewport.

The preferred view keeps the current yaw and looks 25 degrees down. At that
distance this always puts the camera above the top of the bounding sphere. Older
builds reset yaw and pitch to zero and put the camera at the center's height,
toward -Z. On sloped terrain that often placed it inside or behind a hill.

If a static mesh blocks the line of sight, the next candidate in a fixed order
is tried:

1. The current heading at 25, 45 and 70 degrees down.
2. Headings +45, -45, +90, -90, +135, -135 and 180 degrees from it, at 25
   degrees down.
3. The same headings at 45 degrees down, then at 70 degrees down.

The first clear candidate wins. If all 24 are blocked, the preferred view is
used anyway. For the same scene, selection and starting yaw, the result is
always the same.

The line-of-sight test casts a ray from the candidate camera to the bounds
center. It uses the same triangle intersection as click selection
(`CastEditorStaticMeshRay` in `EditorStaticMeshPicking`) and these rules:

- Only static meshes whose geometry is already decoded in the CPU geometry
  cache are tested.
- The selected object is ignored.
- Hits inside the selected object's bounds box are ignored. Terrain under a
  bush's base does not count as blocking.
- Testing stops at the first hit.

The candidate order and choice live in the wx-free `EditorCameraFraming` module.
`EditorViewportController::FrameCameraOn` applies the chosen pose.
`wxEditorViewport` only supplies the scene, the cache and the selected path.
Preview objects without render bounds still use the placeholder sphere built
from their size, with the same candidates and occlusion test.
`wxSDKEditorModelTests` covers these cases:

- An unobstructed target stays centered with the yaw unchanged.
- A low wall raises the camera.
- A wall that blocks the target at every elevation leads to a turn onto a clear
  heading.
- With every candidate blocked, the preferred view is used.
