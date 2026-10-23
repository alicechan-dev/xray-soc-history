# wxSDKEditor active scene working set

The working set is renderer-neutral session state keyed by normalized asset ID.
It records instance count, selection priority, availability, static eligibility,
skeletal deferral, and missing references. It rebuilds whenever the active
render scene changes and never enters snapshot output.

Switching documents replaces render instances immediately. Bounded CPU/GPU
caches may retain reusable assets, but stale instances, markers, labels, and
selection do not survive scene replacement. Decode happens on a background worker before drawing; the
frame performs bounded uploads, visibility submission, shadow pass, shaded
pass, optional wireframe, world overlay, labels, and one Present.

A change in the scene's set of asset IDs also resets the
[texture working set](wx-editor-texture-working-set.md). Queued texture loads
of the previous scene are cancelled, while resident textures stay reusable.
Selection and transform edits do not reset it.

A fresh audit of `l01_escape.level` found 4,479 scene records, 1,216 of them
without an asset reference, and 3,263 static mesh instances of 114 unique
static assets (0 skeletal, 0 missing, 0 mirrored). Sixty-six assets repeat,
covering 3,215 instances; the most repeated is `trees\bush_green5` with 561
instances.
