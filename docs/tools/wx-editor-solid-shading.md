# wxSDKEditor Smooth Solid shading

The standalone D3D11 viewport provides Unlit, Flat, Smooth Solid, and Smooth
Solid + Shadows modes. Unlit shows semantic base color. Flat derives one
world-space face normal with screen derivatives. Smooth modes interpolate
build-1935-compatible corner normals and apply neutral studio lighting.
The normal solid presentation defaults to a neutral gray clay color with
object bounds, mesh wireframe, and wireframe overlay disabled. Those diagnostic
overlays remain available from View, but no longer obscure surface gradients.

The previous result looked flat primarily because smoothing-group metadata was
discarded and all corners sharing a source position were collapsed into one
area-weighted normal. The GPU stream and `NORMAL` semantic already existed.
Selected orange is now a base tint multiplied by the same lighting, preserving
surface gradients. Shading is editor-only and has no historical material
fidelity.
