# Current State

Branch `restoration-1935`. The last seventeen commits (the
material-fidelity stage, late-pass runs, texture sequences, HOM occluders,
single-level cutouts, game-invisible geometry and picking, the historical
background, the rotation fix, spawn models, the compiled game level and
these pages) are local and not yet pushed to `origin`.

## Latest milestone: historical material fidelity

The textured viewport now follows the build-1935 editor's own material
passes, taken from its blender sources (`Editors/ECore/Engine/Blenders`,
editor compile path) and `shaders.xr`.

| Commit | What it added |
|---|---|
| `c65b3ffeb3` | Normalized lighting and View > Lighting (Studio, build-1935 library preview lights, Unlit, shadows, light direction, ambient strength) |
| `1b5154fed6` | Generated mip chains for single-level textures (no invented compressed data) and View > Texture Filtering (8x anisotropic by default) |
| `ff696f86b1` | Blender pass states, S_SET by blend token, `BmmDold` detail maps, a late pass sorted per object, fidelity levels |
| `08ff0b6ce0` | View > Material Debug: Unlit Texture, Material IDs, UV Checker, Normal RGB, Alpha Mask, Mip Level, Missing Textures, Unsupported Blender, Shadow Factor |
| `756d44078a` | Read-only Material Inspector pane and read-only `textures.ltx` metadata |
| `bc2948eda2` | Audit classifies unresolved textures; benchmark reports material statistics |
| `c2e4eb9842` | Documentation (six new pages, fifteen updated) |

Key findings behind these changes:

* The darker shaded look came from lighting, not colour space. Build 1935
  never enables sRGB, and its editor's default view is unlit.
* `textures.ltx` detail associations are used only by the game's level
  passes, never by the editor path, so the preview shows them as metadata
  and does not apply them.
* `.seq` files are animated texture sequences (`CTexture::Load`), not
  missing textures.

## Measured on the local build-1935 data

* 627 objects (583 static, 44 skeletal deferred); 8,625 surfaces, all
  resolved: fidelity Exact 8,483, Approximate 122, Partial 20, Unsupported 0
  (including the texture sequences below).
* 943 drawn textures referenced, 939 load. Of 44 single-level textures,
  17 opaque ones get generated chains and 27 cutouts keep one level. GPU
  texture bytes rise from 115.3 MB as stored to 349.5 MB in total; per
  level, for example, `l01_escape` goes from 28.9 to 40.0 MB.
* 4 unresolved references: the `prop\prop_vagon_iov*` textures (named
  only in `textures.ltx`). `prop\prop_w` (genuinely absent) is named only
  by a HOM occluder and is not drawn. The two water sequences resolve
  since the texture-sequence commit.
* Frames with shadows are about 0.2 ms slower than before the stage, in
  Clay as well as Textured: on `l01_escape`, Textured + Shadows went from
  1.12 ms to about 1.35 ms and Clay + Shadows from 1.0 ms to 1.22 ms. The
  cause is the shadow pass (0.51 to 0.70 ms GPU). The new default key
  light, the lower build-1935 library key, raises shadow casters from 1,034
  to 1,603. The blend draw count was ruled out.

## Texture sequences (`595b121469`)

* `.seq` textures resolve in `CTexture::Load` order (`.avi`, `.seq`,
  `.dds`). The preview draws the first listed frame that has a `.dds` and
  marks the material Approximate.
* The water pools now draw their first frame instead of the checker.
* `fx_fire1`, `fx_lavahell1` and `fx_wood_fire` now draw their sequence's
  first frame instead of a same-named static `.dds`.
* Model and WARP tests cover parsing, precedence, skipped frames, the
  first-dot name cut, video and ambiguity. GUI check on `l01_escape`:
  status "Textures loaded: 320 / 320 (failed 0)", the Missing Textures
  view shows no magenta, and the inspector shows the water texture
  resident from `water_pool1_000.dds`.

## Single-level cutouts keep one level

* Generated mips (`1b5154fed6`) averaged alpha, so distant cutouts turned
  solid. `mtl\mtl_fence4`'s 25% passing texels became 100% at level 6,
  darkened by transparent black. Build 1935 never generated levels
  (`TW_LoadTextureFromTexture` keeps the file's level count).
* Single-level textures with any alpha below 255 now keep their one level
  in BC form. On the local data that is 27 textures, all drawn with alpha
  test or blending (fences, barbed wire, grates, grass and bush detail
  objects, `tree_fuflo`). The 17 fully opaque ones, all 13 terrain sheets
  among them, keep generated chains. Total GPU bytes go from 354.0 to
  349.5 MB.
* A WARP test minifies a tiled half-transparent cutout past 1 x 1. It stays
  about half see-through; with the old policy all 1,156 pixels drew solid.

## Rotation, spawn models, compiled game level (`c9799f2272`, `6fbdd2587b`, `80f2557b97`)

* **Rotation fix.** Object matrices are now `setHPB(yaw, pitch, roll)`
  after the scale, as `CCustomObject` in the build-1935 LevelEditor builds
  them. Every renderer, the picker and the overlays had applied each angle
  with the opposite sign, so every rotated object was turned the wrong way.
  The compiled level confirms it: its tree xforms equal the scene matrices,
  and 98.8% of its triangles lie on scene objects (32% with the old
  rotation). See `docs/tools/wx-editor-transforms.md`.
* **Spawn models.** Spawn points draw their game model
  (`gamedata\meshes\<visual>.ogf`) as `CSpawnPoint::CLE_Visual` did. The
  visual name is read from the runtime packet's leading fields; OGF
  skeleton models decode at their bind pose. l01_escape: 132 models, 577
  placements, 0 failures. Creatures stand in their bind pose (approximate).
* **Compiled game level.** The game data is a later revision than the
  SDK's `.level` (compiled format 12; the 1935 compiler writes 11). Its
  trader room (18,717 triangles) has no source object, though the 1935
  scene already places the trader and the room's props there. View > Show
  Compiled Game Level (on, saved) draws the compiled triangles the scene's
  objects do not cover, dropping moved copies (within 0.5 m of a surface
  with the same texture that lies under all of them): 48,741 of 2,943,460
  in l01_escape. Built on a worker thread (about 5 s), read-only,
  selectable. See
  `docs/tools/wx-editor-compiled-level.md`.
* **Compiled parts.** The kept compiled triangles are welded into islands
  (moved copies stay only where they join compiled-only or partly covered
  geometry) and grouped into read-only parts `compiled_000`... with their
  fsL_VISUALS and fsL_SECTORS origin. Clicking a part fills Properties,
  selects the clicked surface in the Material Inspector and the part in the
  Scene Inspector. Compiled surfaces resolve through shaders.xr and are
  shaded with their decoded normals; WARP tests pin both. Parts are not
  converted into editable snapshots (they have no source object to
  reference).
* **Holes closed.** The user's views of the trader's bunker still showed
  the background: behind the crates by the door, along the stairwell's
  steps and right wall, between the vault's ribs. Ray tracing those views
  against the scene and the raw compiled level found four causes, all
  fixed: eoHOM and collision geometry (no xrLC Rendering flag) covered
  compiled walls; scene faces turned the other way covered them; a moved
  copy was dropped up to 0.5 m past the 1935 surface's edge; and coverage
  was judged at the centroid, corners and samples with 5 cm of edge slack,
  dropping strips up to 5 cm wide. Coverage is now exact: each candidate is
  clipped in its plane by the parallel scene triangles the game draws
  (1 cm edge tolerance); a partly covered triangle keeps only its uncovered
  pieces (cut along flush surfaces only, 1 mm overlap against T-junction
  cracks). l01_escape: 2,894,605 covered, 114 moved copies dropped, 48,741
  kept in 267 parts (9,136 partly covered as 17,660 piece triangles);
  `compiled_000` (dugout, stairwell, room) 20,142. About 5 s. The geometry
  cache now holds 4,096 entries (it held 512, which 246 assets, 132 game
  models and 267 parts outgrow).
* **Hole audit.** `wxSDKEditorRenderBenchmark --trace-view` renders views
  (cleared to magenta) and classifies every traced pixel against the
  game's view: the first front-facing compiled triangle, past alpha-tested
  and blended ones. `--trace-box` sweeps a grid's enclosed open-space
  points in 18 directions. Trader bunker, 1 m grid, 70 points, 1,260 views:
  no background pixel where the game shows geometry at every 4th pixel
  (18.1 million); 5 of 290.3 million at every pixel, four of them hairline
  cracks along the 1935 dugout's own mesh edges; WARP (324 views, 18.7
  million) finds two of the same. Frame cost with the layer: +0.03 ms
  textured with shadows (1.443 to 1.472 ms default camera, 1.142 to 1.170
  ms in the room), about 100 more draws for the 267 parts.
* **Crash fixed.** The first GUI run ended in `std::terminate`: the
  worker had no exception guard, and a dangling temporary gave it an empty
  scene, so it kept all 2.9 million triangles and ran out of the 2 GB
  address space. The worker now catches exceptions, the presenter keeps
  the scene alive, and the editor and its 32-bit test tools are
  `/LARGEADDRESSAWARE`.
* Verified: model tests (compiled level parse/refusals, coverage, moved
  copies, registry, decoder, scene, view filter, builder and cancellation;
  spawn packets; OGF; rotation cases; mutation checks for state size,
  2-link UVs, path escape, winding and tree transposition), WARP tests
  (game model drawn with culled back faces), the l01_escape benchmark, the
  user's GUI session (room present), an automated GUI click on a room wall
  (status names `default / mtl\mtl_angar_a_d`; Material Inspector shows
  the 37 compiled surfaces), and data
  hashes (645 object/level files, 2,217 textures, 576 model files
  unchanged).
* Not verified: levels other than l01_escape with the compiled layer;
  creature poses against the 1935 editor.

## Game-invisible geometry, picking, background (`06ab988010`, `2234a660b9`)

* The black wall seen from the trader bunker is an invisible collision
  wall: a `def_shaders\def_kolizion` surface of `lex\lex_escape_zabor`,
  55,000 m² around the level, game material `materials\fake`, with a fully
  transparent 8 x 8 texture on an opaque `def_vertex` engine shader. In
  `shaders_xrlc.xr`, `def_kolizion` has no Rendering flag, so xrLC leaves
  the faces out and the game never draws them. The build-1935 editor drew
  it black.
* `shaders_xrlc.xr` is now read; 147 surfaces in 104 assets are
  game-invisible. View > Show Game-Invisible Geometry (saved; on = as build
  1935) hides them and the HOM occluders, and clicks pass through them.
* Mouse picking skips back faces the renderer culls, including the mirror
  case. Picks had selected invisible walls behind what was clicked.
* The background is the build-1935 `DEFAULT_CLEARCOLOR` gray (0x555555).
  The old dark teal (14,17,19) read as "flat dark teal surfaces" wherever
  space was empty (sky, under the terrain).
* The trader dugout (`traders_diggings`, October 2004) is the stairwell,
  front room and arch. The room behind the arch exists only in the
  compiled game level (see the next section). The dugout is not rotated
  (yaw 0), so the rotation fix did not change it.
* Verified: model and WARP tests (with mutation checks), the
  `--find-black` diagnostic (1.06% to 0.01% black pixels from inside the
  dugout), and the user's GUI session (toggle off, bunker clean).

## HOM occluders (`5a67e35e67`)

* Found from the user's `l01_escape` session: the flat brown slabs and
  bars around the trader bunker were `lex\lex_escape_homa`, an occlusion
  mesh (`eoHOM`, object flags `0x08`). It is 650 x 490 m and carries a
  placeholder `def_aref` / `mtl\mtl_fence4` surface at about 3 texels per
  metre.
* The build-1935 editor never drew HOM surfaces with their own shader.
  `CEditableObject::Render` uses black edges plus `editor\wire` (unlit
  white, no texture), and the game only uses HOM objects as occluders
  (`level.hom`).
* The preview now does the same: `E_WIRE` slots, a black edge pass, and no
  shadow in the textured preview. The Material Inspector, Object Library
  details and audit report HOM objects: 10 objects, 13 surfaces, 11
  instances in 10 levels. `prop\prop_w` is no longer requested, because
  only a HOM surface names it.
* Model and WARP tests cover the material, the flag decode, the
  inspector, the white fill with black edges, no shadow, and Solid Clay.
  A mutation that drops the flag fails them. The GUI shows white occluder
  pieces with black edges near the bunker, and the inspector shows
  `E_WIRE` / Exact. Data hashes are unchanged.

## Late-pass instancing (`f2aa6f7b0d`)

* The late pass groups sorted instances into instanced runs. An instance
  joins its batch's run when nothing drawn since overlaps it on screen.
  This gives 756 instead of 1,214 blend draws per frame, with identical
  pixels (`--compare-late-runs`, 32 views).
* Frame time is unchanged, because draw count was not the cost.
* New WARP tests cover single-run, interleaved, non-overlapping and
  over-limit cases.

## Verified

* Every commit built and passed the model tests and the WARP renderer tests.
* Tests-only build, combined build, normal configure and `git diff --check`
  all pass.
* GUI checks were automated (posted window messages and screenshots) on
  `l01_escape`. All lighting, filtering and debug modes rendered, and the
  inspector followed the selection. Settings did not dirty the document,
  and the editor closed cleanly.
* Historical data unchanged: 644 `.object`/`.level` files and 2,226 texture
  files plus `shaders.xr`, compared by SHA-256, size and timestamp.

## Not verified

* Hand-driven use of this stage: camera feel, and levels other than
  `l01_escape` in the GUI.
* Side-by-side comparison with the historical LevelEditor, which was not
  run. No visual-fidelity claim rests on build success alone.

## Earlier milestones (already on `origin`)

The editor shell and document model, historical scene inspection and
one-way conversion (17 scenes, 22,767 records, zero integrity failures), the
Object Library bridge, static mesh decoding, the D3D11 renderer with
instancing and shadows, and the first textured preview. See the
checkpoints in [SDK restoration plan](../tools/sdk-restoration-plan.md).
