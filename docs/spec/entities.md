# Map entities

Source: the class spawn table in `CoD2SP_s.exe` (1.3) at 0x56f598, read with REA. Each row is
`{ const char* classname; void (*spawn)(entity) }`. Classes that share a spawn function are listed together.

| Classname | Spawn function |
|---|---|
| `info_player_start` | 0x4e84a0 |
| `info_null`, `func_group` | 0x52f580 |
| `info_notnull` | 0x52f590 |
| `info_notnull_big` | 0x52f5f0 |
| `info_grenade_hint` | 0x51e6a0 |
| `info_volume` | 0x52f660 |
| `trigger_use` | 0x52cfd0 |
| `trigger_use_touch` | 0x52cfe0 |
| `trigger_multiple` | 0x528e90 |
| `trigger_radius` | 0x528ee0 |
| `trigger_disk` | 0x529070 |
| `trigger_friendlychain` | 0x529170 |
| `trigger_hurt` | 0x5292a0 |
| `trigger_once` | 0x529300 |
| `trigger_damage` | 0x529540 |
| `trigger_lookat` | 0x529930 |
| `light` | 0x52f650 |
| `misc_model`, `misc_prefab`, `script_struct` | 0x4d7c30 |
| `misc_mg42`, `misc_turret` | 0x51e650 |
| `corona` | 0x52f7e0 |
| `sound_blend` | 0x52f6c0 |
| `script_brushmodel` | 0x533440 |
| `script_model` | 0x533480 |
| `script_origin` | 0x5334d0 |
| `script_vehicle` | 0x512fa0 |
| `script_vehicle_collmap` | 0x512fd0 |

Classes not in this table include path nodes (`node_*`, handled by the path-node loader, string table at 0x5a946c),
`actor_*` spawners, `worldspawn` and vehicle nodes. Their handling is still to be specified.
`worldspawn` (part of it, 0x4fa480…): the `gravity` key (default "800") is parsed with atof and passed to 0x4325d0 (not read further); the
`northyaw` key (default "", stored as "0" when empty) becomes configstring 10 (0x448b80, table 0x815420), which
`getnorthyaw` (0x4f4a30) reads back: at most 31 characters, converted with atof.
`info_player_start` (0x4e84a0) renames the entity: its classname becomes `info_player_deathmatch` (the script string held at
0x1c7f088, registered at 0x506779..0x506794), and it thinks once 100 ms later (handler 0x10, think 0x4e82b0, which drops the
point to the floor, see below). The entity
is not freed and keeps its other keys. The client spawn (0x4e9010) gives the player the classname `player` (string 0x57a69c,
held at 0x1c7f0ac, registered at 0x50692c) and copies no targetname from the spawn point (spawn point choice 0x4e87e0). Scripts rely on the rename:
the animscript goal setup (animscripts/init.gsc:396-415) takes an entity named by an actor's `target` as goal entity, and
replaces one of class `info_player_deathmatch` by the player. Maps target their start squad at the start point (cityhall:
the four allies at level start target `player`, the start point's targetname), so without the rename those actors take the
fixed start point as goal entity, stay at the start and never follow the player's friendly chain.
The start point's think (0x4e82b0) sweeps the player box (-15,-15,0)..(15,15,70) with mask 0x281c011, passing the point itself: up 128 from
its origin (0x591e3c), then down 256 (0x591ffc) from where the first sweep ended, then once with zero length at the final point. The origin
(and the trajectory base) become the end of the second sweep; velocity and trajectory delta are cleared. So the new height lies within
z - 128 .. z + 128 of the old one, and a floor lower than 128 below leaves the point 128 lower, not on the floor. A start-solid result of
the third sweep only prints the warning "WARNING: Spawn point entity %i is in solid at (%i, %i, %i)" (0x583eb8; entity number, then the
integer origin) and the point still moves. The second sweep's hit entity number is stored in the entity word at +0xc (not modelled).
The player does not see this: the client spawn (0x4da4ca, before the first frame, so before the think at level time 100) takes the point's
raw origin and adds 9 to z (0x4e8860, in the choice 0x4e87e0, which looks at the entities of class `info_player_deathmatch` whose flag word +0x124 has bit 0 set and skips a point the occupancy test 0x4e8500 rejects), so a raised start point makes the player fall in the original as well.
The drop is seen by scripts that read the point's origin. Measured with the port's collision on the 27 maps with a start point: five
are not on the floor (88ridge 24 above, duhoc_assault 50 above, elalamein 30 above, rhine 128 or more above, libya 93 below the floor
surface), the others stand on it. The multiplayer executable has no such spawn: its spawn function table (entries at 0x1d9b30..0x1d9bd0 of the
image, names then functions) lists info_null, info_notnull, func_group, the trigger_* classes, light, misc_mg42, misc_turret, corona,
script_brushmodel, script_model, script_origin and script_struct, and contains neither info_player_start nor any mp_*_spawn class. In a multiplayer
world those entities therefore stay plain (classname unchanged, no 100 ms think, never dropped by the engine); the same sweep code exists there only as
the script method `placespawnpoint` (0x50bdc0 in the patch 1.3 MP executable, mask 0x2810011), which the gametype scripts call (docs/spec/mp.md). Implementation: `World::dropPlayerStart` (test `startdrop`). TODO(spec): [stays] the port's host places
the player at the point's z + 8, the exe at + 9.
`misc_model`, `misc_prefab` and `script_struct` share one function. For `misc_model` this matches the map compiler
baking static models into the level; that the entity is then dropped is *inferred*.

## Map keys as script fields

- Native entity fields (table at 0x56f4a8: classname, origin, model, spawnflags, target, targetname, count,
  health, dmg, angles, script_linkname, script_noteworthy, maxhealth, anglelerprate) exist on every entity; the
  integer ones read 0 when the map gives no key. Path nodes have their own table (0x5a93b8: targetname, target,
  animscript, script_linkname, script_noteworthy, origin, angles, radius, spawnflags, type) in zero-filled memory.
- Other keys are typed by `radiant/*.txt` ("float|int|string|vector name" lines, parsed at 0x4686c0, looked up
  by 0x4682d0): int → atoi, float → atof, vector → sscanf "%f %f %f", string → text (entity 0x4f8ff0, node
  0x515bf0). The original sets no field for a key that is neither native nor listed; here such keys stay, typed by
  their text, because engine code reads spawn keys from the same object (TODO).
- `weapon_<name>` with a known weapon spawns an item entity (0x4f96d0 → 0x522c70); the spawn, drop and pickup details are in grenades.md "Item run".


## Trigger touch
- The player touches triggers in G_TouchTriggers (0x4e7320): area entities whose contents match 0x40000000, tested
  with SV_EntityContact (0x447830) against the player's absolute box. Trigger contents (0x528dc0) are 0x40000000
  unless spawnflags & 8, plus 0x40000 / 0x80000 / 0x100000 for spawnflags 1 / 2 / 4 (actor team masks).
- SV_EntityContact: brush models by a zero-length CM_TransformedBoxTrace (0x417c20, mask −1) of the box at the
  entity origin/angles that starts solid; shape flag 0x10 (trigger_radius, spawn 0x528ee0: mins (−r, −r, 0), maxs
  (r, r, height), flags 0x11): the box must reach above the base and below the top, and its centre lie within
  r + half its x width of the axis; shape flag 0x20 (trigger_disk): touches when that distance ≥ r + half width (spawn 0x529070 stores r + 64 in r.maxs, 0x447950 subtracts the 64 again; no z test, z extent ±100000).
- `spawn("trigger_radius", origin, spawnflags, radius, height)` from a script (0x4ece50 stores origin and spawnflags, then the
  class spawn 0x528ee0 runs without spawn keys): radius and height are read as floats from the fourth and fifth arguments, and fewer
  than five arguments raise the script error `USAGE: spawn( "trigger_radius", <origin>, <spawnflags>, <radius>, <height> )`. With
  spawn keys (the map load) the same routine reads the `radius` / `height` keys and reports a missing one as an error. Shipped
  scripts depend on the script form (e.g. maps/88ridge.gsc:717, maps/rhine.gsc:741, 929, 1745, maps/elalamein.gsc:1850,
  maps/tankhunt.gsc:496, maps/_tank.gsc:1232). openiw2 keeps both values in the entity's `radius` / `height` fields, as for a map
  trigger (TODO(spec): whether a script can read `radius` back from such an entity).
- `istouching` (0x4ef100) runs the same test with the shape entity and the other entity's box.
- Actors touch triggers too. The actor frame calls G_TouchTriggers at 0x4ff260 for every actor that is alive (+0x25c), whether it moved or
  not, after its move and prone steps. The area mask depends on the toucher (0x4e732a..0x4e7384): vehicle 8, no sentient 0x400000, client
  0x40000000, else the sentient's team: axis 0x40000, allies 0x80000, neutral 0x100000; another team touches nothing. So a trigger with
  spawnflags 2 | 8 fires for allied actors only. The test uses the actor's box (−15, −15, 0)–(15, 15, 72).
- The touch of trigger_multiple / once / radius / disk (handler 4, 0x528e50) records the pair (0x528cb0, table 0x1c610b4). trigger_friendlychain
  (0x529140) sets the toucher's chain first and then records it. trigger_hurt (0x5291d0) matches every team through its fixed contents and
  skips actors with spawnflags 2. The actor's own touch 0x4ff2f0 has no effect on triggers (its state handlers act on sentients or one entity number).
- Records made in the actor frame (stage 8) become "trigger" notifies in the next frame's stage 3 (0x4dab00). Each record's two entities must
  still be the same (+0x9c); a trigger gets one notify per pass (mark 0x1c628bc), a second record of it stays for the next pass, and the woken
  threads run between passes. `downtown_assault` depends on this: its depot objective ends when an attacker enters `destroy_depot`
  (downtown_assault.gsc:491), which no player can fire.
- TODO(spec): whether the records survive a save; here they do not, and an actor that still stands in the trigger records again next frame.

## Brush-model positions

VAs in the patch 1.3 SP executable. A map entity with a `*N` model (triggers, `script_brushmodel`, `info_volume`,
`script_vehicle_collmap`) gets the brush-model flag (ent +0xa1) from SV_SetBrushModel (0x447780, flag at 0x447808), which takes the
submodel bounds of its model index (state +0xe) and links the entity (0x44b2d0). Its origin is the map's `origin` key; the map
compiler writes that key only for an entity with an origin brush, so most brush entities (5811 of the 6575 on the 54 shipped
maps, none of them rotated at spawn) sit at (0, 0, 0) with their brushes in world coordinates. Which position each reader takes:

- The `.origin` field: the field getter (0x4f9d86 -> 0x4f9da0, type 5 at 0x4f9dce) reads the table entry "origin" (0x56f4b8:
  offset 0xdc, type vector) as a plain vector. An origin-less brush entity reads (0, 0, 0) in the original too, and every script
  computation on it (distances, `moveto` targets, `linkto` offsets, objective positions given as `.origin`) is the original's.
  The field setter (0x4f8d10) writes the trajectory base (+0x20), clears its type and delta and writes the current origin (+0xdc),
  then relinks a linked entity. The header of the MP `sd` gametype asks mappers to give bombzones and bomb triggers an origin
  brush for the same reason (maps/mp/gametypes/sd.gsc:37, :43); all 45 MP bombzone / bombtrigger brushes have the key.
- `getorigin` (0x4ee250): the centre of the linked box for a brush model, the current origin otherwise (campaign.md). This is
  the only script reader that answers the box.
- Goal entity (`setgoalentity`): the working goal of mode 1 is the goal entity's current origin (0x506135), the zero vector for
  an origin-less `info_volume`. animscripts/init.gsc:412 gives such a goal to every spawned actor whose `target` names a volume
  (bergstein, crossroads, demolition, tankhunt, toujane, trainyard); maps/_spawner.gsc then sets a goal node and the volume
  (:2080, :2089), so the zero goal lasts only until the spawner thread runs, in the original as here.
- Sound events: `playsound` / `playsoundasmaster` are events on the entity, and the client plays them at the entity state's
  trajectory base (cent +0xc0, the state at cent +0xa0 plus 0x20; 0x4bb608, 0x4bb63b, 0x4bb690), with no brush-model centre: an
  origin-less brush entity sounds at (0, 0, 0). The one shipped case found: tankhunt plays `piano_crash` on the first `piano_d`
  brush (maps/tankhunt.gsc:499), which has no origin key, so the original starts it at the map origin, about 640 units from the
  falling piano, as openiw2 does. TODO(spec): that brush is still hidden then (`hide`, :478, sets entity flag 0x80 at +0x128,
  0x4efd10; `exploder(50)` shows it after the sound); whether the client gets an event of a hidden entity was not read. During a
  scripted move the base is the start of the move phase (movers.md); openiw2 uses the current origin.
- Loop sounds (`playloopsound`): the entity-loop player (0x4aaf90, sound.md) uses the lerped origin (cent +0x148) and, when the
  state's solid is 0xffffff (a brush model), adds the centre of the submodel's own bounds (table 0xf584a0, mins + (maxs - mins) / 2
  of each inline model, filled at 0x4a2b15), not turned by the angles. An origin-less brush entity's loop therefore plays at its
  box centre.
- Touch and contact (`istouching`, triggers, `setgoalvolume`, use triggers): SV_EntityContact against the brush at its origin and
  angles (see "Trigger touch"); radius damage measures to the box (grenades.md, mp-pmove.md).
- MP `objective_onentity` (1.3 Linux dedicated server 0x8112e04) stores the entity number and marks the entity for broadcast; the
  only shipped caller passes the flag carrier, a player (maps/mp/gametypes/ctf.gsc:1190).

openiw2: `World::scriptGetOrigin` and `World::loopSoundOrigin` implement the two box rules; before, `playloopsound` played at the
origin field. Audit: `tests/test_brushorigin.cpp` (`brushorigin_maps`) loads all 54 maps and checks, for every brush entity, the
origin field against the key, `getorigin` against the linked box (zero only when the box holds the map origin) and the loop-sound
position against origin + submodel centre (about 50 s). Twelve centres lie outside the world box by design: the vehicle collision
templates built around the map origin (`script_vehicle_collmap`) and demolition's two `plane_trigger` brushes. `iw2game --report`
lists, under `[brush_calls]`, every built-in call that got an origin-less brush entity as self or argument (built-in, role,
script site, count). In a full campaign sweep (plain and autoplay runs of the 39 SP maps) these were `isdefined`, `istouching`, `hide` /
`show`, `delete`, `getorigin`, `solid` / `notsolid`, `connectpaths` / `disconnectpaths`, `sethintstring`, `linkto` / `unlink`,
`setgoalvolume`, `setgoalentity`, `moveto`, `getentnum`, `isalive` and one `playsound` (tankhunt, above): apart from `getorigin`, the
goal entity and that sound, none reads a position; getorigin and the goal entity behave as in the original, and the sound does
up to the hidden-entity question above.
