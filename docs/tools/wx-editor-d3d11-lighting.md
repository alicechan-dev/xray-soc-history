# wxSDKEditor D3D11 lighting

Lighting now uses sky/ground hemisphere fill, wrapped directional diffuse, and
optional subtle specular. This preserves curvature with shadows disabled. The
key light is a world-fixed sun by default; see
[Studio Lighting](wx-editor-studio-lighting.md).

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
[Textured preview](wx-editor-d3d11-textured-preview.md)). Tangents, normal
and specular maps, detail textures, lightmaps and historical lighting
shaders are not used.
