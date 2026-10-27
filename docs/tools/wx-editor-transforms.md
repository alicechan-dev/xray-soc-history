# wxSDKEditor Transform Model

`EditorTransform` is a wx-free value owned by each `EditorTreeNode`. It stores
position, yaw/pitch/roll, and scale; defaults are zero position/rotation and
unit scale. The model rejects non-finite values. Object-like nodes expose
editable `position.x`, `position.y`, and `position.z`.

Transforms are document state. Snapshot v3 writes all nine values; v1 and v2
remain readable and receive defaults. A malformed v3 transform rejects the
whole load without replacing the current model. Rename and reparent preserve
the node value, while delete/undo restores it through model snapshots.

The preview adapter maps model position directly. Demo objects receive explicit
deterministic positions; imported and legacy nodes use the default origin.
Property and gizmo commits use command history and normal dirty/save points.

This is development-model state only. It is not bound to historical X-Ray
objects, real level formats, assets, `xrEProps`, or LevelEditor.

Synthetic placement supplies the initial transform through the same validated
model API; no additional snapshot field or format revision is required.

Asset descriptors may provide a default transform. Placement replaces only
the prospective X/Z coordinates (with optional snap) and preserves descriptor
defaults such as Point Light Y=1. Snapshot v4 retains the same nine transform
values and adds only the optional asset ID field.

## Rotation convention

Yaw, pitch and roll are the values a historical scene record stores
(`PRotation.y`, `.x`, `.z`). The build-1935 LevelEditor builds an object's
matrix as `mRotate.setHPB(PRotation.y, PRotation.x, PRotation.z)` after a
per-axis scale, then translates (`Editor\LevelEditor\Edit\CustomObject.cpp`;
`Fmatrix::setHPB` in the SDK's `Engine\_matrix.h`). Roll turns first, then
pitch, then yaw, and with row vectors:

- yaw `h` turns local +X toward world +Z: `i = (cos h, 0, sin h)`;
- pitch `p` turns local +Y toward world -Z: `j = (0, cos p, -sin p)`;
- roll `b` turns local +X toward world -Y: `i = (cos b, -sin b, 0)`.

`ComputeEditorTransformBasis` (`editor_model/EditorTransform.h`) is the single
implementation. The D3D11 world matrix (`ComputeEditorWorldMatrix`), the
normal matrix, static-mesh picking, the software wireframe renderer, the
bounds overlay and the viewport's solid-point transform all use it.

Earlier builds of the editor applied each angle with the opposite sign, which
is the inverse rotation for single-axis cases. Every rotated object in a
historical scene was drawn turned the wrong way; on l01_escape that is the
two thirds of the compiled level's matching geometry that lies on rotated
objects (unrotated objects, such as the trader dugout at yaw 0, were
unaffected). The compiled game level confirms the convention independently: with
`setHPB(yaw, pitch, roll)`, 2,908,656 of its 2,943,460 triangles lie on the
scene's own objects (the inverted rotation matched 952,825), and its tree
references (`OGF_TREEDEF2` xforms) equal the scene records' matrices, for
example yaw -0.243 with scale 1.046 gives rows (1.015, 0, -0.252), (0, 1.046,
0), (0.252, 0, 1.015). `EditorStaticMeshTests` pins the single-axis cases and
that matrix; the WARP instancing test draws a yawed quad on the correct side.
