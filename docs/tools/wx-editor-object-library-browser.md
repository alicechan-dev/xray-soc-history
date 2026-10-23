# Object Library Browser

The former Load action is now `Configure...`; the SDK data root persists in the
user profile and its index restores automatically. Scope filters show all
indexed entries, assets used by the current scene, or unresolved current-scene
references. `Clear Session Cache` does not modify source assets.

The dockable **Object Library** pane is separate from the spawn-metadata Asset
Browser. It offers explicit Load/Clear actions, filtering, a read-only entry
list, source-relative provenance, confirmed counts/flags/references, parser
status, and diagnostics. Its wxAUI pane state participates in the normal
perspective lifecycle.

Without a scene selection, View > Material Inspector shows the selected
entry's surfaces, shaders and texture resolution
([Material Inspector](wx-editor-material-inspector.md)).

Activation reports that placement is deferred. There are no thumbnails,
previews, resource loads, or generic-box placement claims. **Tools > Object
Library Summary...** reports bounded aggregate counts.

The summary now also reports renderer-neutral readiness and aggregate mesh,
vertex, and triangle counts. These are metadata diagnostics, not thumbnails or
real mesh rendering. Selection properties expose the resolved asset readiness
and real bounds without loading referenced resources.

The detail pane now lists, per selected entry, how many meshes carry a UV
vertex map, the game-data root status, and every surface. For each surface
it shows the name, two-sided flag, engine shader with blender class and
alpha mode (or why it is unresolved), texture reference with its resolution
(path relative to the texture root, `Missing`, `Ambiguous` or
`InvalidReference`), UV map name, xrLC shader and game material. No texture
is opened for the pane.

The renderer builds a separate active-scene working set from catalog IDs; it
does not upload all 627 catalog entries. Used/missing/deferred browser filters
remain a follow-up UI refinement.
