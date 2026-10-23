# wxSDKEditor Material Security

The textured preview reads historical data; it never writes it.

* `.object`, `.level`, `shaders.xr` and DDS files are opened read-only with
  `std::ifstream`. No file under the Object Library or game-data root is
  created, renamed or modified. Textures are never copied into the
  repository.
* No external image-conversion executable is run, and no historical
  runtime, renderer or editor DLL is loaded.
* Texture references are normalized and validated before use (see
  [Historical textures](wx-editor-historical-textures.md)): traversal,
  absolute, UNC, drive, stream, wildcard and control-character references
  are rejected and reported, never repaired.
* The catalog lists only the configured texture root, skips symlinks and
  junctions, and bounds depth (32) and file count (200,000). Case-only
  collisions are reported `Ambiguous`, never guessed.
* Opening a texture re-checks with link-resolved canonical paths that the
  file lies inside the texture root.
* Every parser is bounded: surface count and string lengths, shader-library
  size (16 MB) and blender count, surface chunk size (4 MB), VMAP and VMREF
  entry counts, DDS dimensions, mip count, file and decoded size, decoded
  bytes waiting for upload, and the GPU texture budget.
* Paths are session state. The game-data root is stored in the user's
  wxConfig only. Documents, snapshots and conversions contain neither
  absolute paths nor GPU resources. Diagnostics name textures by their
  root-relative IDs.
* Only two fixed folder names beside the configured Object Library are
  probed automatically. No drive is scanned.

## Verification

Before and after the production audit, the benchmark runs and the GUI
session, SHA-256 hashes were compared for all 2,226 files under the texture
folders plus `shaders.xr`, and for the 644 `.object` and `.level` files. All
were identical.
