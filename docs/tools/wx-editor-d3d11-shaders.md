# D3D11 Solid Shaders

The mesh shader contract is `POSITION@0` and `NORMAL@12`, stride 24. The vertex
shader outputs world position, normalized inverse-transpose world normal, clip
position, and light-space shadow position. The pixel shader selects unlit,
derivative flat, or interpolated smooth normals and applies hemisphere,
directional, optional specular, selection tint, and optional direct-light
shadow attenuation.

The first backend embeds and compiles a small audited HLSL pair. The vertex
format is only three `float` position values and indices remain `uint32`.

The per-frame constant buffer contains a row-major view-projection matrix. A
reused dynamic per-object buffer contains the row-major world matrix and flat
semantic color. HLSL uses row-vector `mul(position, matrix)` explicitly.

X-Ray editor coordinates are Y-up, with yaw zero looking along positive Z.
The world transform order matches the software oracle: scale, roll about Z,
pitch about X, yaw about Y, then translation. The view and projection are
left-handed and use near/far values 0.05/5000.
