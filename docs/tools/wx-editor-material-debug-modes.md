# wxSDKEditor Material Debug Modes

View > Material Debug replaces the lit texture with a diagnostic view of
the textured preview. The mode is session state only: it is not saved,
does not touch the document, and resets to Lit Texture on restart. A
legend is drawn at the bottom left of the viewport, and the status bar
repeats it when the mode changes.

| Mode | Shows |
|---|---|
| Lit Texture (off) | the normal preview |
| Unlit Texture | texels only: no light, stage color scale or detail |
| Material IDs | one stable color per shader + texture pair (hash), independent of light |
| UV Checker | an 8 x 8 checker per UV tile, tinted by the fractional U/V |
| Normal RGB | the smooth normal as color (shading debug mode) |
| Alpha Mask | base-texture alpha as gray, alpha test disabled (cut texels show black) |
| Mip Level | hue by the mip level the sampler selects; white when the view needs a level smaller than the texture stores |
| Missing Textures | magenta for missing textures, orange for unsupported or failed files, gray elsewhere |
| Unsupported Blender | cyan for unsupported blender classes, gray elsewhere |
| Shadow Factor | white lit, black shadowed (shading debug mode; needs shadows) |

Normal RGB and Shadow Factor reuse `EditorShadingDebugMode`. Choosing one
of them clears the material mode, and the reverse is also true. The
material modes are active only in the textured preview. In Solid Clay or
Wireframe the legend says "inactive" and the status bar says a textured
preview is needed.

Debug views draw blended materials opaque, so `ONE/ONE` or multiply
states do not tint the diagnostic colors. Depth states stay those of the
material. Shadow passes are unchanged.

## Implementation

`EditorD3D11RenderOptions::materialDebug` reaches the pixel shader in the
spare `shadowParameters.w`. Each slot passes its display state (drawn,
missing texture, unsupported texture, unsupported blender, no UVs,
unassigned, clay or loading) in `materialExtra.z`, and its Material ID in
`materialExtra.y`. Mip Level computes `log2` of the texel footprint from
UV derivatives and `GetDimensions`. Diagnostics report the active mode
(`EditorD3D11Diagnostics::materialDebug`), and the frame signature
includes it.

## Verification

WARP tests check the following:
* Unlit Texture keeps 128 gray in a shaded view.
* Material IDs match for equal shader + texture and differ otherwise.
* The UV checker alternates between neighbouring cells.
* Alpha Mask shows the cut half black and the kept half white.
* Mip Level differs between magnified and minified quads.
* Missing Textures and Unsupported Blender show their exact colors.
* Blended materials draw opaque.
* The mode is inactive outside the textured preview.

In the editor, every mode was captured on `l01_escape` through the
automated harness. All of them rendered, and the legend and status text
matched. On that view the terrain is magnified (level 0, red), and the
UV checker shows one cell on the terrain because its UVs span 0-1 over
the whole level. The overhead of the Mip Level view is within run-to-run
noise of Shaded Textured + Shadows (1.28-1.38 ms against 1.36-1.63 ms).
