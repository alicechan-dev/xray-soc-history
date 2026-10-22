# wxSDKEditor studio lighting

Smooth Solid uses a neutral clay-oriented model: 0.75 directional key,
sky/ground hemisphere terms of 0.28/0.09, a small 0.08 diffuse wrap, and an
optional broad non-metallic specular of strength 0.10 and power 24. Hemisphere
fill uses world-normal Y, so back-facing surfaces remain readable without a
uniform ambient wash. Shadow attenuation affects direct diffuse/specular only,
never hemisphere fill.

The key direction (0.35, -1.0, 0.25) is a world-fixed sun by default, so
lighting and shadows stay put while the camera turns. `View > Shading > Key
Light Follows Camera` (stored in `wxConfig`) instead transforms it from camera
space into world space each frame, the Blender-style studio behavior that was
previously always on. A subtle 0.14 camera-facing fill keeps surfaces
turned away from the key readable without erasing direct-light shadow contrast.

Normals are transformed in world space with a row-vector inverse-transpose
3x3 matrix and renormalized in the vertex shader. Nonuniform and negative scale
are supported; singular transforms fall back instead of submitting NaNs.
