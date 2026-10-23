# wxSDKEditor studio lighting

View > Lighting selects one of three rigs (stored in `wxConfig`, never in the
document):

* **Studio Lighting** (default): a normalized model,
  `light = A * lerp(groundRatio, 1, hemi(N.y)) + (1 - A) * wrap(N.L) * shadow`.
  The ambient share is `A` = 0.45 (View > Lighting > Ambient Strength...),
  the ground ratio 0.6 and the diffuse wrap 0.08. A surface facing the key
  with the sky above receives exactly 1.0, so lit texels are never brighter
  than unlit ones and never systematically darker. Shadows attenuate only
  the direct part.
* **Build-1935 Library Preview Lights**: the two directional lights of
  `EditLibrary.cpp`, (1,-1,1) at 1.0 and (1,-1,-1) at 0.5, without ambient.
* **Unlit (build-1935 default)**: the texel times white diffuse, as the
  historical editor drew with `rsLighting` off.

The key direction defaults to (1,-1,1)/sqrt(3), the library preview key,
and is set by View > Lighting > Light Direction... (azimuth 0 = +Z, 90 = +X;
elevation above the horizon; default 225 / 35). It is a world-fixed sun.
`View > Shading > Key Light Follows Camera` instead transforms it from
camera space into world space each frame. The optional broad
non-metallic specular (strength 0.10, power 24) is added after the texel
multiply.

The earlier rig (0.75 key, 0.28/0.09 hemisphere, 0.14 camera fill) peaked
below 1 on most surfaces and darkened textures. Its replacement is
explained in [Color space](wx-editor-material-color-space.md).

Normals are transformed in world space with a row-vector inverse-transpose
3x3 matrix and renormalized in the vertex shader. Nonuniform and negative scale
are supported; singular transforms fall back instead of submitting NaNs.
