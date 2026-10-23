# wxSDKEditor D3D11 lighting

Lighting uses a normalized studio rig (ambient share with a sky/ground
ratio plus wrapped directional diffuse, peaking at exactly 1.0) and
optional subtle specular. It also offers the build-1935 library preview
lights and an unlit view (the historical editor default). View > Lighting
selects the rig; see [Studio Lighting](wx-editor-studio-lighting.md) and
[Color space](wx-editor-material-color-space.md).

The standalone wx D3D11 backend renders neutral editor colors with one fixed
directional light, 0.32 ambient intensity, and 0.82 Lambert diffuse intensity.
Selected objects retain an orange semantic tint. `Shaded Mesh Preview` can
switch to unlit neutral color without changing the scene.

Build-1935 meshes expose positions, indexed faces, adjacency, and a smoothing
group chunk, but no confirmed explicit normal stream. Normals are generated
once during bounded static-geometry decode by deterministic area-weighted
accumulation over preserved winding. Zero-area triangles are ignored and
invalid/non-finite input fails safely. This is a conservative preview policy,
not historical material recovery.

The textured preview multiplies the same light terms with the surface
texel instead of the neutral clay color. Specular is still added on top,
and two-sided surfaces are lit on the side facing the camera (see
[Textured preview](wx-editor-d3d11-textured-preview.md)). `BmmDold`
detail maps multiply the result by `detail * 2`. Blenders with
`Lighting = 0` stay unlit. Tangents, normal and specular maps, lightmaps
and historical lighting shaders are not used.
