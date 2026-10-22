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
