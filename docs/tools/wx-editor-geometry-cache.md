# wxSDKEditor Geometry Cache

Cached static geometry includes the generated smoothing-aware render stream;
normal generation and hard-edge splitting occur once during decode, never per
frame.

`EditorRenderGeometryCache` is presenter-owned, session-only derived state. It
is bound to the explicitly selected Object Library root and asset registry,
keys entries by normalized asset ID, and lazily decodes a static asset once on
its first visible request. Repeated requests are memory-only cache hits.

The default cache permits 512 entries, 96 MiB per asset, and 256 MiB total
position/index storage. It does not evict in this first pass; requests beyond a
limit retain bounds fallback and a diagnostic result. Success transitions asset
readiness from `StaticGeometryDecodeCandidate` to `StaticGeometryDecoded`.
Unsupported or malformed results are cached as failures. Clear restores each
entry's original readiness and releases all geometry; Object Library reload
clears the old cache before rebuilding the registry.

The cache is not serialized, does not alter command history or dirty state,
and performs no writes. Rendering may cause a first lazy read, but no further
filesystem access occurs for a cached asset.

Background decoding uses `EditorGeometryDecodeWorker`: the viewport submits at
most two jobs, carrying copies of the asset metadata and library root, to one
worker thread that runs `EditorStaticMeshDecoder`. Finished results are
recorded on the UI thread with `Store`, which applies exactly the budgets,
statistics and readiness transitions of the synchronous `Request`. The cache
and registry therefore remain single-threaded. Generation changes discard
stale results, and results for a different library root are ignored.
`Request` remains for synchronous callers such as the tests and the headless
benchmark.

For D3D11, active-scene assets are prepared on scene submission and uploaded
under a per-frame budget. The decode queue orders selected assets first, then
assets whose world bounds intersect the camera frustum, then nearest camera
depth. Hidden and distant references remain behind useful viewport work, and
already decoded assets are not queued again. Camera-only frames use `Find` and
never decode.
