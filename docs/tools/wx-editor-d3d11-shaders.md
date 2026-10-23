# D3D11 Solid Shaders

The mesh shader contract is `POSITION@0`, `NORMAL@12` and `TEXCOORD0@24`,
stride 32, plus the 160-byte per-instance stream in slot 1. The vertex shader
outputs world position, normalized inverse-transpose world normal, clip
position, light-space shadow position, texture coordinate, instance color
and a selected flag.

The pixel shader first computes the slot's base color (`MaterialColor`):
clay instance color, texture sample (`t0`, `s0`: anisotropic 8x, wrap) or
flat fallback tint, an optional 8x8 checker, alpha test at
`(ref + 0.5) / 255` (build-1935 `D3DCMP_GREATER`), and a 35% blend toward
the selection color. It then selects unlit, derivative flat or interpolated
smooth normals. Two-sided slots flip the normal toward the camera using the
screen-space geometric normal. It applies hemisphere, directional, camera
fill, optional specular and optional shadow attenuation. Material constants
live in `b2` (tint and parameters, 32 bytes per slot). See
[Textured preview](wx-editor-d3d11-textured-preview.md).

`ShadowVS` passes the texture coordinate on. `ShadowCutoutPS` discards
texels below the slot's alpha reference for alpha-tested casters. Opaque
casters still use no pixel shader.

The per-frame constant buffer contains the row-major view-projection and
light matrices plus lighting parameters. HLSL uses row-vector
`mul(position, matrix)` explicitly. All shaders are embedded, audited HLSL
compiled at device creation (`vs_4_0`/`ps_4_0`).

X-Ray editor coordinates are Y-up, with yaw zero looking along positive Z.
The world transform order matches the software oracle: scale, roll about Z,
pitch about X, yaw about Y, then translation. The view and projection are
left-handed and use near/far values 0.05/5000. Front faces are clockwise on
screen, as in Direct3D's default.
