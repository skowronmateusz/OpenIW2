# Models: `xmodel`, `xmodelparts`, `xmodelsurfs` (version 20)

Sources: static analysis of `CoD2SP_s.exe` (1.3) and `gfx_d3d_x86_s.dll` (1.0) with REA 6.7.0 + Ghidra 12.1.4.
Checked on every shipped model: all 1,533 `xmodel` files and their LODs parse, and every `xmodelsurfs` file is
consumed to its last byte.

A model is three files. `xmodel/<model>` lists the LODs and materials. `xmodelparts/<lod0 name>` holds the
skeleton, shared by all LODs. `xmodelsurfs/<lod name>` holds the geometry of each LOD.
Loader functions: `FUN_0047d180`, `FUN_0047cd90`, `FUN_0047ceb0`, `FUN_0047ca50`, `FUN_0047d8c0`. The surfaces are parsed by
the renderer export `FUN_1002d480`.

## `xmodel/<name>`

| Field | Type | Notes |
|---|---|---|
| version | int16 | must be 20 ("out of date (version %d, expecting %d)") |
| flags | uint8 | |
| mins, maxs | float[3] × 2 | bounds |
| 4 × LOD | `float distance; char name[]` | an empty name ends the useful LODs |
| collision LOD | int32 | inferred meaning (−1 in samples) |
| collision surface count | uint32 | then per surface: `uint32 triCount; triCount × 48 bytes; float mins[3], maxs[3]; int32 bone; uint32 contents; int32 surfaceFlags` |
| per non-empty LOD | `int16 count; count × char material[]` | one material per surface, in surface order |

Then one hit box per skeleton bone: `float mins[3], maxs[3]` in bone space (`FUN_0047d180`; see
`docs/spec/collision.md`, "Hit boxes").

## `xmodelparts/<lod0 name>` (skeleton)

| Field | Type |
|---|---|
| version | int16 = 20 |
| child bone count | int16 |
| root bone count | int16 (total must be < 128: "has more than %d bones") |
| per child bone | `uint8 parent; float offset[3]; int16 qx, qy, qz` |
| per bone (roots first) | `char name[]` |
| per bone | `uint8` hit location (read by the hit-box trace `FUN_00473d20` at parts+0x10) |

The parent is an absolute bone index (the loader stores `index − parent` internally).
The rotation is a quaternion with components scaled by 32767; `w` is rebuilt as `round(sqrt(32767² − x² − y² − z²))`
(`FUN_0047c6f0`). Root bones are at the origin with identity rotation. The base pose is composed
parent-first (`FUN_0047c780`): `rotation = parent.rotation × local`, and
`position = parent.position + rotate(parent.rotation, offset)`.

## `xmodelsurfs/<lod name>` (geometry)

`int16 version = 20; int16 surfaceCount` (must match the material count, "File conflict" otherwise), then each surface:

| Field | Type |
|---|---|
| tile mode | uint8 (inferred) |
| vertex count | int16 |
| triangle count | int16 |
| rigid bone | int16; `−1` means a skinned surface, followed by one more int16 (size of the weight table) |
| vertices | see below |
| indices | `triangleCount × 3 × uint16` |

Vertex: `float normal[3]; uint8 color[4]; float uv[2]; float binormal[3]; float tangent[3]`, then (in the shipped bren model the
first vector follows +V and the second +U, matching the binormal-before-tangent order of the renderer's vertex layout; both are
unit vectors perpendicular to the normal):

- rigid surface: `float position[3]` in the space of the rigid bone;
- skinned surface: `uint8 extraWeights; int16 bone; float offset[3]`. If `extraWeights > 0`, an unknown `uint8`
  follows, then `extraWeights × { int16 bone; float offset[3]; uint16 weight }`.

Each offset is relative to its bone. The first bone's weight is inferred as `1 − Σ(extra weights / 65535)`.
The rendered bind pose of `character_german_afrca_body` and `vehicle_panzer_ii` looks correct.

## Attached models (one skeleton per entity)

VAs in the patch 1.3 SP executable. An entity's drawable object is built (0x473390) from a list of models: the body first, then
the attached models in attach order, each with a tag name (may be empty) and a flag. All their bones form one list, at most 127
("has more than %d bones"); every model gets a start index in it and an attach bone, "none" by default.

- **Tag.** For a model with a tag name, the earlier models are searched for a bone of that name (case-insensitive like every bone
  name lookup). When found, it becomes the model's attach bone. When not found, a warning that names the part is printed (string
  0x57bdc0) and the model keeps "none", exactly like a model without a tag.
- **Melding.** For every model without an attach bone, each of its bones whose name an earlier model already has is a duplicate
  of the first bone of that name in the list (0x472660, lookup 0x4725f0). If such a model's root bone is not a duplicate, a
  warning says that the model is melded but its root part was not found. The body itself never has duplicates. A model with an
  attach bone has no duplicates, even when names repeat.
- **Skeleton** (0x472af0), per bone in list order:
  - a duplicate takes the transform of the bone it duplicates;
  - a root bone of a model with an attach bone is its local transform composed with the attach bone's transform;
  - a root bone otherwise is its local transform in entity space;
  - every other bone is its local transform composed with its parent's (the parent is in the same model).
- **Animation** (0x475320). An animation's bone track is bound to the **first** bone of that name in the list. A later bone of
  the same name gets no animation and keeps the base local transform (identity and no offset for a root bone,
  docs/spec/xanim.md).

What this means for a character: the head is attached without a tag, so its `j_spine4`, `j_neck` and `j_head` follow the body's
bones, and its own bones (jaw, lips, brows, eyes, `tag_eye`) hang below them and take the tracks of whatever animation the
entity's tree plays. A weapon attached to `tag_weapon_right` hangs its root on that bone. A helmet attached without a tag has one
bone, `j_helmet`, which the head model has too, so it follows the head's.

openiw2: `src/game/dobjpose.cpp` (`dobjAttachedPose`), used for server-side tag and hit-box queries (`World::entityModels`) and
by the viewer; tests/test_dobjpose.cpp. A tree pose is computed per model, so a later model's bones are animated only where no
earlier model has the name, which is the same rule.
