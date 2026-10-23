# wxSDKEditor D3D11 shadows

Cast shadows are independent from surface shading: only Smooth Solid + Shadows
samples the map, and the factor attenuates direct light rather than hemisphere
fill. Smooth Solid remains fully normal shaded when shadows are off.

The wx D3D11 renderer owns one 2048x2048 typeless depth texture with D32 depth
and R32 shader views. It draws resident current-scene static meshes to an
orthographic directional-light pass, then samples it with 3x3 PCF. A small
receiver bias and scale-appropriate rasterizer bias reduce acne. The depth pass
is two-sided so historical meshes with mixed winding still cast.

The light volume follows a stabilized, camera-local 360-unit region instead of
fitting the complete level. This prevents distant Object Library bounds from
reducing nearby shadow resolution to several world units per texel. Nearby
off-screen objects remain eligible casters. This single volume has no cascades
or historical sun/weather rules. Missing, malformed, and skeletal-deferred
assets keep fallbacks and do not cast mesh shadows; runtime markers never cast
shadows.

The key light defaults to a world-fixed sun, so shadows no longer swing while
the camera turns; `View > Shading > Key Light Follows Camera` restores the
camera-relative studio light. The volume is snapped to whole texels in light
space. Casters are filtered by the exact orthographic light volume, distance
and size, with independent instance, batch and triangle budgets, and are drawn
instanced. See [Shadow Caster Filtering](wx-editor-shadow-caster-filtering.md).

In the textured preview, opaque material slots cast as one range per batch.
Alpha-tested slots (`LM_AREF`, `V_AREF`, `D_TREE`, `D_STILL`) cast through a
cutout pixel shader once their texture is resident, so foliage cards cast
leaf-shaped shadows. Blended slots do not cast. The WARP test compares a
plate whose cutout texture is fully transparent (no shadow), half cut (510
shadowed pixels) and opaque (991).

The viewport diagnostic reports active state, caster and receiver counts, map
size, world coverage, and world units per texel. `View > Shading Debug > Shadow
Factor` displays the comparison result directly: white is lit and darker pixels
are shadowed. The D3D11 integration test renders a real nearer occluder into a
depth map and verifies that a farther receiver darkens when sampling it.
