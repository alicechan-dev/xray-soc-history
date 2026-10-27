# Historical Spawn Point Decoder

## Editable Conversion Boundary

The one-way converter preserves the confirmed transform, section, subtype,
flags, and respawn/environment scalars. Runtime packet and attachment content
is not copied; only validated byte counts and an explicit omission warning are
stored in read-only origin metadata. No entity, factory, config, script, or
visual is resolved. Runtime-entity records remain partial conversions.

Class ID 6 is `OBJCLASS_SPAWNPOINT`, owned by `CSpawnPoint`. The class enum is
in `Editors/ECore/Editor/SceneClassList.h`; the canonical body contract is in
`Editors/LevelEditor/Edit/SpawnPoint.cpp` and `SpawnPoint.h`. Editor subtype
values are defined in `Editors/LevelEditor/Edit/LevelGameDef.h`.

## Source Boundary

`CSpawnPoint::Save` writes the shared `CCustomObject` chunks and version
`0x0014`. A runtime-entity record writes an entity section string and a
length-prefixed `NET_Packet`. Historical load calls `create_entity(section)`
and then `ISE_Abstract::Spawn_Read(packet)`. Rendering may load a visual,
motion, animation, icon, or attached shape. None of those operations are part
of this decoder.

Dependency-free legacy subtypes are `ptRPoint` (0) and `ptEnvMod` (1). A valid
runtime entity is represented as `ptSpawnPoint` (2), implied by the presence
of entity-reference and packet chunks rather than a serialized type chunk.

## Confirmed Layout And Safety Tiers

| Chunk | Historical field | Layout | Presence | Safety tier | Decision |
|---:|---|---|---|---|---|
| `0xE411` | version | `u16` | required | Safe Inert Scalar | require `0x0014` |
| `0xE417` | editor subtype | `u32` | legacy only | Safe Inert Scalar | decode 0/1; type 2 requires entity layout |
| `0xE413` | respawn metadata | `u8 team`, `u8 type`, `u16 reserved` | subtype 0 | Safe Inert Scalar | decode exactly |
| `0xE422` | environment modifier | 3 floats, color, float, 2 colors | subtype 1 | Safe Inert Scalar | decode finite floats and raw colors |
| `0xE419` | entity section | stringZ | runtime entity | Safe Inert String | expose read-only; never resolve |
| `0xE420` | server spawn packet | `u32 size` plus bytes | runtime entity | Runtime-Coupled / Retained Opaque Data | validate envelope; read only the leading fields (see Game Models) |
| `0xE421` | attached object | nested serialized object bytes | optional | Retained Opaque Data | report size only |
| `0xE418` | flags | `u32` | optional legacy constant | Safe Inert Scalar | retain raw when present |

Shared motion chunks remain bounded opaque metadata. No independent game-type
mask or custom-data field is serialized by `CSpawnPoint::Save`; such data may
exist inside the runtime packet and is deliberately not inspected.

## Production Audit

The bounded read-only audit scanned all 4,334 class-6 records in 17 lawful
local scenes. Every record is named, transformed, and version `0x0014`; body
sizes are 131 to 951 bytes.

- 4,327 runtime-entity records contain terminated section strings and exact
  packet envelopes. There are 101 distinct sections, string lengths 5 to 31,
  and opaque packet sizes 64 to 820 bytes.
- 244 runtime entities also contain an opaque attachment of 185 to 189 bytes.
- 7 records are environment modifiers with type 1 and 28-byte data. Radius is
  4 to 50; power is 1; view distance is 300; fog density is 1. All floats are
  finite.
- No respawn-point subtype, specialized flags chunk, unknown child, malformed
  field, or unsupported version occurred.

The decoder classifies the 7 dependency-free environment modifiers as
`Supported`. The 4,327 runtime entities are `Partial` because their packet is
factory-dependent opaque data. There are zero `Unsupported` and zero
`Malformed` real records.

## Read-Only Projection

Properties and Scene Inspector expose subtype, inert section, packet and
attachment sizes, safe subtype values, raw colors/flags, provenance, retained
chunk counts, and diagnostics. They never display packet bytes or resolve a
section. Preview uses the existing semantic Spawn cross marker and may append
the inert section to its label. It does not instantiate an entity, draw an
attached shape, run a script, or infer faction/team data; the one model it
draws is described under Game Models.

Limits remain stricter than the observed data: 4 MiB body, 64 child chunks,
4,096-byte strings, 1 MiB per opaque packet/attachment, and 32 retained
unknown/unsupported chunks. Chunk bounds, duplicates, required layouts,
versions, subtype conflicts, packet lengths, strings, and finite floats are
validated. Malformed specialized data preserves the generic record.

This historical decoder is separate from the editable imported-LTX `$spawn`
prototype workflow. It cannot place, edit, save, or export historical spawn
records. With classes 1, 2, 3, and 6 decoded, 21,990 of 22,767 observed records
(96.6%) have specialized read-only coverage. The next migration stage should
stabilize this four-class document/model boundary before adding minor classes.

Converted Spawn Point markers retain class-first preview semantics after
editable category/transform changes. Packet and attachment bytes remain absent;
only allowlisted bounded byte-count summaries may enter snapshot provenance.

## Game Models

The build-1935 LevelEditor draws a runtime entity's game model at the spawn
transform (`CSpawnPoint::CLE_Visual`, `SpawnPoint.cpp`). wxSDKEditor does the
same for the models it can find, without creating an entity:

- `ReadEditorHistoricalSpawnPacket` (`editor_scene/objects/
  EditorHistoricalSpawnPacket.h`) reads the leading fields exactly as
  xrSE_Factory does: `CSE_Abstract::Spawn_Read` (M_SPAWN, section, name, game
  id, RP, position, angle, respawn/ID/parent/phantom, flags, version, then
  script version, client data, spawn ID and probability by version), the
  state block size (which counts its own two bytes), and
  `CSE_ALifeObject::STATE_Read` (probability, graph ID, distance, direct
  control, node, spawn ID, group control, flags, custom data and story ID by
  version; story ID is a u32). The next string is
  `CSE_Visual::visual_name` for visual entities and is kept as a candidate.
  The rest of the packet stays opaque; the spawn-point decoder stores the
  packet version and candidate only.
- A candidate counts only when `gamedata\meshes\<name>.ogf` exists under the
  configured game-data root, lies inside its `meshes` folder, is at most
  32 MB and is a supported skeleton model (`EditorRenderAssetRegistry::
  SetGameModels`). Names that escape the folder (`..`, absolute paths) are
  skipped by a lexical-relative check.
- `DecodeEditorOgfModel` (`editor_assets/EditorOgfModel.h`) reads OGF format
  4 MT_SKELETON_RIGID and MT_SKELETON_ANIM models: one mesh and surface per
  OGF_CHILDREN child (texture and engine shader from OGF_TEXTURE), 1-link and
  2-link vertices, u16 indices in .object face order. Vertices are drawn as
  stored, which is the bind pose. Animated creatures therefore stand in their
  bind pose (often a T-pose); the build-1935 editor played their startup
  motion, so their pose is **approximate**. Rigid models (doors, boxes,
  weapons, lamps) are exact.
- Properties show the candidate as "Game Model" (`meshes\<name>.ogf` and the
  packet version) or "none read from the packet"; the scene-open Output line
  reports `spawn_models=N`.

On l01_escape, 1,004 spawn packets yield 716 candidates naming 142 distinct
models, of which 132 exist and decode (577 placements, 0 failures, about
50 ms to register). The trader, his door, the ammo boxes, weapons, radio,
lamps and gas cylinder in the trader's room are among them.
