# Compiled Game Level Layer

`View > Show Compiled Game Level` (on by default, saved as
`/viewport/show_compiled_level`) draws the geometry of a level's compiled game
data that the open historical scene's own objects do not cover, as read-only
named parts. The build-1935 editor never read this file; it is shown because
the SDK sources and the game data in a lawful dump are not always the same
revision of a level.

## Why it exists

The game never reads a `.level` file. xrLC compiles the editor scene into
`gamedata\levels\<name>\level` (render geometry), `level.cform`,
`level.spawn` and the rest, baking every object's faces into material
batches without object names. l01_escape's compiled level is format 12 while
the build-1935 compiler writes 11, so it was built later, from a newer
revision of the scene. That revision contains the trader's underground room
(walls, vault, floor, cage, shelves, lockers, desk, chairs, a static door),
which no record of the 1935 `l01_escape.level` and none of the 627 objects
describe, although the 1935 scene already places the trader, his door and
the room's props there as spawn points. The newest object in the Object
Library was last edited on 2004-10-11; the room's own textures
(`crete\crete_podval`, `door\door_trader`) exist in the game data and are
used by no `.object`.

Every object record of the scene decodes and resolves to an Object Library
entry; the 123 records the editor does not specialize are AI ways (96), sound
environments (17), sound sources and particle emitters, none of which carries
geometry, and l01_escape has no group records. The room is absent from the
source data, not hidden in it.

## Reading the compiled level

`ReadEditorCompiledLevel` (`editor_assets/EditorCompiledLevel.h`) reads
XRCL_PRODUCTION_VERSION 12 as `xr_3da\xrRender_R1\FStaticRender_Loader.cpp`
does, with LZH-compressed chunks expanded by the scene decompressor:

| Chunk | Content | Read |
|---|---|---|
| fsL_HEADER2 (1) | u32 version | must be 12 |
| fsL_SHADERS (2) | count, `engine shader/texture,lmap...` strings | engine shader and base texture |
| fsL_VB (10) | per buffer: D3D9 declaration, vertex count, vertices | float3 position; D3DCOLOR or float3 normal; float2 UV or short2/short4 UV / 2048 |
| fsL_IB (9) | per buffer: count, u16 indices | bounds-checked |
| fsL_VISUALS (3) | one OGF per visual, by chunk number | leaf visuals; group links |
| fsL_SECTORS (8) | one chunk per sector, fsP_Root (2) | sector of each leaf visual |

Leaf visuals use OGF_VCONTAINER and OGF_ICONTAINER ranges. MT_NORMAL holds
world-space vertices (`r1_decl_lmap` or `r1_decl_vert`). MT_PROGRESSIVE draws
its first OGF_P_LODS slide window, which is full detail. MT_TREE (xrMU models:
trees, bushes and repeated props) holds model-space vertices placed by
OGF_TREEDEF2's xform, with UVs quantized by 32768/16. MT_HIERRARHY and MT_LOD
group visuals through OGF_CHILDREN_L; walking each sector's root through them
assigns every leaf visual its sector. Invalid ranges skip the visual. The
file, chunk sizes and visual count are bounded. l01_escape has one sector.

## What is drawn

`BuildEditorCompiledLevelRemainder` compares the compiled triangles with every
Object Library placement of the open scene (spawn point game models are not
compared). Only what the game draws can stand in for compiled geometry:
eoHOM occluders and surfaces whose xrLC shader (`shaders_xrlc.xr`) has no
Rendering flag cover nothing, so a collision box or occluder in front of a
compiled wall cannot hide it.

1. **On scene geometry:** a compiled triangle lies on a scene triangle when
   it is on its plane (5 cm), inside its edges (1 cm) and faces the way the
   scene surface is drawn (either way for a two-sided surface; a mirrored
   placement turns it). The centroid finds a candidate; all three corners on
   that triangle prove the whole of it, a triangle being convex. xrLC
   compiles each object face into triangles on the same plane; with the
   build-1935 rotation convention (see `wx-editor-transforms.md`) 98.3% of
   l01_escape lies on the scene's objects.
2. **Moved copies:** a compiled triangle still uncovered whose centroid lies
   over a parallel scene triangle with the same texture, within 0.5 m of its
   plane, may be the later revision's version of that surface.
3. **Exact cover:** every other candidate (centroid on scene geometry but a
   corner off it, a moved copy, a compiled-only triangle) is clipped in its
   own plane by the parallel scene triangles on that plane (for a moved
   copy: those with the same texture within 0.5 m). Scene triangles grown by
   the 1 cm edge tolerance that leave nothing cover the triangle or confirm
   the moved copy. Anything left is open space in the 1935 scene:
   - a moved copy with any part past the scene's surface stays whole;
   - a triangle that scene triangles flush with it (within 1 mm) cover in
     part keeps only its uncovered pieces, so it fills the opening without
     lying on (and flickering with) the scene's surface. Pieces carry
     interpolated positions, normals and UVs and reach 1 mm past their edges
     so no crack opens where scene triangles meet them at other vertices;
   - a triangle only near a scene surface (a curve faceted differently, a
     revision's offset) is drawn whole: cutting along the other surface
     would open a seam, and the two are apart enough not to fight over depth.
4. **Islands:** the compiled triangles near anything uncovered are welded
   (1 cm) into edge-connected islands. A moved copy stays only where it
   shares an edge with compiled-only or partly covered geometry, so a room
   does not come loose from the remodelled wall it continues; islands of
   moved copies alone are dropped, so they cannot show through the scene's
   own surface.

The kept triangles become **parts**: triangles joined by shared edges or with
centroids in neighbouring 2 m cells form one part. Parts are numbered by size,
then position (`compiled_000`, ...), and each records its fsL_VISUALS and
fsL_SECTORS chunk numbers, its partly covered and moved-copy triangles and
its bounds. Each part is one read-only render asset (`compiled:<scene>/<label>`)
with one mesh and surface per shader entry, so parts are culled, drawn and
picked on their own.

On l01_escape: 2,943,460 compiled triangles; 2,894,605 lie on the scene's
objects, 114 moved copies are dropped, and 48,741 are kept in 267 parts
(1,450 islands), including 9,136 partly covered triangles drawn as 17,660
piece triangles and 994 joining moved-copy triangles. 27,003 triangles were
clipped against 290,984 scene triangles on their plane. `compiled_000` is
the trader's dugout, stairwell and room: 20,142 triangles, 27 surfaces, 28
visuals, centre (-249.0, -8.9, -131.0). Three parts between (-166, -23, -354)
and (-121, -27, -384) hold 10,249 triangles; most others are strips of a few
hundred triangles or fewer where a later revision's surface reaches past the
1935 one.

## Checking for holes

`wxSDKEditorRenderBenchmark` traces rendered views to find where the editor
shows empty space although the game draws something (`tests/EditorViewTrace.h`):

```
wxSDKEditorRenderBenchmark --level <file.level> --library <objects dir>
    --game-data <root> --hide-game-invisible --size 640x360
    --trace-view <folder> [--camera x,y,z,yaw,pitch | --trace-cameras <file>
    | --trace-box x0,y0,z0,x1,y1,z1,step] [--trace-stride N] [--trace-untextured]
```

Each view is rendered in the textured preview (with `--hide-game-invisible`
as View > Show Game-Invisible Geometry off), cleared to magenta so that no
texel passes for empty space, and read back. A ray through every N-th pixel
is cast against the scene's drawn triangles, every compiled triangle and the
kept parts. The game draws the compiled level alone and culls back faces,
so the first front-facing compiled triangle is what the game shows; alpha-
tested and blended entries (56 of 475 in l01_escape: foliage, `def_aref`
grates and fences, glows, glass) are looked past. Each traced pixel falls in
one class:

| Class | Pixel | Game | Problem |
|---|---|---|---|
| 0 | empty | a dropped compiled triangle; a scene surface lies on it | yes |
| 1 | empty | a dropped compiled triangle; no scene surface there | yes |
| 2 | empty | a dropped moved copy | yes |
| 3 | empty | a kept compiled triangle | yes |
| 4, 5, 6 | empty | nothing (back faces only, or nothing in reach) | no |
| 7 | drawn | a dropped compiled triangle in front of what is drawn | yes |
| 8 | drawn | a moved copy in front of what is drawn | no |

One view (`--camera`) prints every class with the compiled shader entry,
visual and triangle behind it (and the scene object and texture on it), and
writes `view.ppm` and `trace.ppm` with the classes coloured. `--trace-cameras`
reads `x,y,z,yaw,pitch` lines; `--trace-box` takes the points of a grid that
the game shows as enclosed open space (from 98 directions: no compiled back
face first, at most 10 open, a compiled floor 0.8 to 2.5 m below, a ceiling
above, nothing within 0.3 m) and looks from each in 18 directions (yaw every
60 degrees, pitch -40, 0, 40). These print one line per view with a problem,
write its images, and sum up the classes.

The trader's bunker in l01_escape (`--trace-box
-261.75,-12.75,-141.75,-238.25,-4.25,-120.25,1`): 70 enclosed points from the
dugout's stairwell down to the room, 1,260 views at 640x360. Successive runs
over it found what the rules above now avoid:

- moved copies dropped up to 0.5 m past the edge of the 1935 surface they
  copy: 38,060 traced rays in 278 views (class 2) on the stairwell's walls
  and steps and the dugout's walls (a first run without the camera filters);
- wedges up to 5 cm wide where a compiled triangle reached past a wall
  within the old 5 cm edge slack: about 600 rays in 46 views (classes 0, 1
  and 7, `ston\ston_walls1_1`);
- seams along the vault's ribs where pieces were cut along a scene surface
  only near their plane: 641 rays in 62 views (class 3);
- single-pixel cracks at T-junctions along the cuts (class 3).

Two false alarms were taken out of the trace itself: stone texels shaded to
exactly the editor's background grey (hence the magenta clear), and gaps
between leaves (alpha tested in the game as well).

With the rules above:

| Run | Views | Traced pixels | Empty where the game shows geometry |
|---|---|---|---|
| hardware, every 4th pixel | 1,260 | 18.1 million | 0 |
| hardware, every pixel | 1,260 | 290.3 million | 5 |
| WARP, 1.5 m grid, every 2nd pixel | 324 | 18.7 million | 2 (two of the 5) |

Four of the five pixels are rays that meet a triangle of the 1935 dugout
(`traders_diggings`) 0.00 to 0.06 mm inside its edge: hairline rasterizer
cracks along that object's own mesh, under which the game's copy of the
surface is rightly dropped. The fifth lies on the edge of a cut piece. The
other problem rays (class 7, 132 in the every-pixel run) are thin geometry
a few centimetres off its compiled copy, mostly the game's `prop_provod_05`
wire beside the dugout's own rope (`mtl\mtl_rope2-1`): the editor shows the
1935 rope there, not a hole.

## Materials and lighting

Compiled surfaces go through the same material path as object surfaces:
the engine shader resolves through `shaders.xr` to its blender class and pass
(opaque, alpha test, blend), the base texture through the texture index and
`textures.ltx`, and the decoded vertex normals (D3DCOLOR, or the tree's
xform-rotated normals) shade them under View > Lighting, Material Debug
modes and shadows. The WARP tests draw a compiled `def_aref` surface alpha-
tested and two compiled quads whose normals face toward and away from the
key light at different brightness.

## Runtime behaviour

`EditorCompiledLevelBuilder` runs the job on a worker thread with copies of
the scene's placements, decodes the scene's objects itself (the editor's
cache and queue are not touched), and returns the parts once. The coverage
step spreads the scene objects over up to eight further threads; the
moved-copy and exact-cover steps visit only scene objects whose bounds reach
the triangles in question. A new scene, Object Library or game-data root cancels
and restarts it; exceptions, including out-of-memory, end the job with a
reason instead of the editor. The background timer installs the parts
(`EditorRenderAssetRegistry::SetCompiledLevel`, source `CompiledLevel`; the
static mesh decoder copies each part's prebuilt geometry on request) and
writes an Output line such as:

`Compiled game level: ...\levels\l01_escape\level, 2943460 triangles;
2894605 lie on the scene's own objects and 114 are moved copies of them;
48741 are drawn as 267 read-only parts (9136 partly covered and 994 joining
moved-copy triangles kept); 3263 placements of 114 scene assets compared
(... ms).`

The opened-scene line shows `compiled_level=building` while it runs. On
l01_escape the comparison takes about 5 seconds, after about 0.8 s to read
the file. The geometry cache holds up to 4,096 entries (l01_escape needs 246
Object Library assets, 132 game models and 267 parts); its byte limits bound
the memory. The editor and its 32-bit test tools are
linked `/LARGEADDRESSAWARE` (4 GB of address space on 64-bit Windows).

Drawing the parts costs little (`wxSDKEditorRenderBenchmark`, l01_escape,
1280x720, 240-frame yaw sweeps, NVIDIA GeForce RTX 3050):

| Sweep | Layer | Textured + shadows | Clay + shadows |
|---|---|---|---|
| Default camera | off | 1.443 ms, 1,032.1 draws | 1.396 ms, 86.8 draws |
| Default camera | on | 1.472 ms, 1,136.0 draws | 1.359 ms, 153.7 draws |
| In the trader's room | off | 1.142 ms, 1,023.9 draws | 1.088 ms, 85.6 draws |
| In the trader's room | on | 1.170 ms, 1,141.6 draws | 1.128 ms, 151.0 draws |

(average wall-clock frame interval and main draws per frame; the room sweep
is at (-241.5, -10.6, -134.0).)

## Inspecting parts

Clicking a part selects and highlights it. Properties list what it is, its
label and asset ID, the compiled file, its fsL_VISUALS and fsL_SECTORS chunk
numbers, its triangle, partly covered and moved-copy counts, its centre and
size, and
the clicked surface's shader entry, engine shader and texture. The Material
Inspector shows the part's surfaces with the clicked one selected, marked
"[compiled game level: read-only, no source object in this SDK]". The Scene
Inspector lists the parts under "Compiled Game Level" and selects the clicked
one. The scene tree has no node for them. Hiding the layer removes them from
drawing and picking.

## Limits

- Only the base texture of each shader entry is used; compiled lightmaps,
  vertex colors and hemisphere terms are not applied, so parts are lit like
  objects, by the editor's lights.
- No object names or transforms survive compilation: a part is named by its
  place in the remainder, and its geometry is world space. Parts are
  read-only. They are not part of the editable snapshot: one-way conversion
  stores Object Library references, and a part has no source object to
  reference; storing its triangles would make the snapshot carry game data
  the SDK does not own.
- A part's label depends on the scene it complements; another Object Library
  or scene revision can renumber the parts.
- A level without `gamedata\levels\<scene stem>\level`, or with another
  format version, shows no layer; the Output line says why.
