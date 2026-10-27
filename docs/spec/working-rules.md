# Working Rules

These rules apply to every stage. Most were set by the stage specifications
and kept since.

## Branch and history

* Work directly on `restoration-1935`. Do not create branches or
  worktrees, and do not touch existing stashes.
* Inspect `git status` first. Never overwrite or discard existing work, and
  never `git add .`: stage explicit paths only.
* Commit separately by stage, in development order. Each commit must build
  and pass the tests on its own. End messages with the agreed
  `Co-Authored-By` line.
* Do not commit build folders, logs, caches, screenshots, benchmark output,
  extracted or copied game data, or local SDK paths.

## Historical data is read-only

* Never modify historical `.object` or `.level` files, textures,
  `shaders.xr`, archives or runtime game data.
* Never modify the old historical editor sources (`Editor/`,
  `Editors/ECore`, `Editors/!old`, ...), `xrGame`, `XR_3DA`, `xrRender_R1`
  or `xrRender_R2` during editor stages.
* Editor stages change only `Editors/wxSDKEditor/` and `docs/`.
* Before and after any run on local data, record SHA-256, size and
  timestamp of the `.object`/`.level` files and of the texture folders plus
  `shaders.xr`, and compare them.
* The editor's GUI writes user preferences (`HKCU\Software\wxSDKEditor`).
  Export the key before an automated GUI run and restore it afterwards.

## Evidence

* Implement only what the build-1935 sources or the data show. Cite the
  source file (for example the editor compile path in
  `Editors/ECore/Engine/Blenders`).
* Do not invent shader semantics. Do not fabricate missing textures or
  compressed mip payloads. Do not download third-party assets. Do not load
  or execute scripts.
* Do not hide problems: no raising ambient to mask gamma, and no drawing
  unsupported blenders as ordinary opaque materials. Use explicit fallbacks
  and fidelity levels instead.
* View settings and diagnostic modes must never dirty the document or
  command history.

## Validation for every stage

1. Headless model tests with synthetic fixtures only.
2. WARP pixel tests for renderer behaviour.
3. Tests-only configure and build, the combined build (editor, model tests,
   D3D11 tests, audit, benchmark), the normal configure, and
   `git diff --check`.
4. The read-only audit over all objects and levels, and the benchmark
   against the previous baseline. Report regressions with numbers; never
   claim equivalent performance without measurements.
5. A GUI check. Say explicitly what was automated and what was not done by
   hand. Visual fidelity is never "verified" from a successful build.
6. Update `docs/tools` and the pages in this folder.
