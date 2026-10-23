# wxSDKEditor Object Library configuration

`Configure...` selects an SDK data root once. It may contain `_objects_` or the
lawful build-1935 `objects` layout, or may be that directory itself. Its
canonical path is stored only in the user's `wxConfig` profile and is never
serialized into snapshots or committed files.

Startup restores and validates the path and builds the read-only metadata index
without decoding geometry or uploading GPU buffers. If no root exists when a
level opens, discovery checks only five ancestors of that explicitly opened
scene. A unique candidate requires confirmation before persistence; absence or
ambiguity leaves the level open with fallbacks. No drive-wide/network scan or
script, DLL, or plugin loading occurs.

**Tools > SDK Data Paths** shows both roots with a validation status: the
Object Library root (entries indexed) and the separate game-data root used
for textures and `shaders.xr` (textures indexed, blenders loaded). The
game-data root has Browse, Detect and Clear. It persists under
`/textures/game_data_root` and is otherwise detected only from two fixed
folder names beside the Object Library (see
[Historical textures](wx-editor-historical-textures.md)).
