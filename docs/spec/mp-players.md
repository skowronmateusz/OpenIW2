# Multiplayer player models and animation (third person)

How a multiplayer client other than the local one is drawn: the model the gametype gives it, the player animation
script that picks its animations from the movement state, the weapon in its hands and the body left after a death.
Evidence: VAs in the patch 1.3 MP executable (the client; "MP" below), VAs in the 1.3 Linux dedicated server ("lnxded",
as in docs/spec/mp.md) and the shipped files under `main/` cited as `file:line`. Implementation:
`src/game/playeranimscript.*` (the script), `src/game/mpplayers.*` (the per-client driver), the third-person branch of
`apps/iw2view` (drawing).

## Model composition (script side)

The engine does not choose the player's look; the gametype does it with ordinary entity built-ins.
- `_teams.gsc:420-476` (`setPlayerModels`, run from the team module's init, `_teams.gsc:33`) picks one `mptype`
  script per side from `game["allies"]` and the `*_soldiertype` entries, precaches it and stores its `main` as
  `game["allies_model"]` / `game["axis_model"]`.
- `_teams.gsc:478-488` (`model`, called by every gametype at spawn, e.g. `dm.gsc:424`) detaches everything and runs the
  team's function, then stores the result of `_utility.gsc:155` (`saveModel`: model, view model and every attachment
  with its tag) in `pers["savedmodel"]`.
- An `mptype` script (`mptype/american_normandy.gsc:2-30`) picks one of several `character/mp_*` scripts at random;
  those set a `playerbody_*` model (through `codescripts/character.gsc`, `setModelFromArray`) and `attach` a head and a
  hat with an empty tag (`character/mp_american_normandy_braeburn.gsc:4-7`).

So a spawned client entity carries a body model plus attachments exactly as an SP drone or actor does. Attachments with
an empty tag share the body's skeleton (bones of the same name follow the body), as in the SP renderer.

## The weapon in the hands

The world model of the client's current weapon is the weapon file's `worldModel` key (`weapons/mp/thompson_mp`: an
`xmodel/weapon_*` name). The client game attaches it to the body at `tag_weapon_right` (string 0x5b4270, referenced
from the client's entity code at MP 0x4bf475 and 0x513430). It is not one of the script attachments: `detachAll` in
`_teams.gsc:480` does not remove it and `getAttachSize` does not count it. TODO(spec): which of the two sites is the
third-person player body, and the left-hand tag (0x5b4298) users.

## The animation tree

The client resolves, once (MP 0x4fb490 → 0x4fb3c0), the tree `multiplayer` (`animtrees/multiplayer.atr`) and four of its
nodes by name: `root` (0x5af144), `torso` (0x5b73e8), `legs` (0x5b73e0) and `turning` (0x5b73d8).
In the tree file (`multiplayer.atr:9-558`) `main` has two blend children: `torso`, holding the `pt_*` animations, and
`legs`, holding the `pl_*` and the full-body `pb_*` animations (the naming rule is the comment at
`multiplayer.atr:1-7`). A `pt_` animation has tracks for the upper body only (for `pt_stand_shoot`: `j_spine1` and every
bone above it); a `pb_` animation has tracks for the whole skeleton.

Port rule: a "both" command plays its animation on the `legs` node and ends the torso's; a "legs" command plays on
`legs`; a "torso" command plays on `torso`. The `turning` node (in-place turns) is not used.

### The torso against the legs

A client's animation state has two parts, the legs and the torso, each with the number of the animation it plays (from
the entity state's legsAnim and torsoAnim). When a part's number changes, toggle bit included, the client gives the part
its new animation (MP 0x4f9d80 → 0x4f9850): the part's old animation goes to goal weight 0 and the new one to goal
weight 1 over the part's blend time (0x4f9b0b..0x4f9c73; "Blend times"). For the torso part the routine also sets the
two nodes, over the same blend time:
- the torso gets an animation: `torso` to goal weight 1 and `legs` to goal weight 0.01 (0x4f9c90..0x4f9d07; the constant
  is the pushed float 0x3c23d70a);
- the torso gets none (number 0): `torso` to goal weight 0 and `legs` to goal weight 1 (0x4f9d11..0x4f9d74).
The legs part leaves the two nodes alone. There is no per-bone mask: by the blend rule of docs/spec/animtree.md a bone's
sums are divided by its weight sum, so an upper-body bone is (1 × torso + 0.01 × legs) / 1.01, the torso's animation at
99 %, while a bone only the legs' animation has tracks for keeps that pose in full. A torso animation (a throw, a reload,
a shot) therefore moves the arms as it would alone, whatever the legs play.

openiw2: `paTorsoWeights` (src/game/mpplayers.cpp), called by `playPaCommand` for a torso part and when the torso ends
(`paEndTorso`: its hold ran out, or a "both" command). Before this rule both nodes stayed at weight 1 and a torso
animation over a run showed half way between the two (the arms up to 63° from the throw's pose in the test). Test
`tests/test_mpthrowlive.cpp` (the node weights, the arms within 2° of the throw alone and the legs equal to the run
alone); `tests/iw2view_livethrow.sh` reads the `legs` node's weight of every torso throw on a network client.

### Blend times

The blend time of a part's new animation (ms, the part's field +0x18, set in 0x4f9850):
- Every animation entry has one (entry +0x40): the number after the script's `blendtime` modifier, which is stored in
  the animation named by the body part the modifier follows (0x4f81bd..0x4f81cc), so it belongs to the animation and the
  last one in the file counts for every command that plays it; an animation without one has -1 (0x4f765d, 0x4f7693). In
  `mp/playeranim.script` eleven animations have one: the four jump takeoffs and `pb_chicken_dance_crouch` 100, the two
  landings and the two shellshock animations 50, and the two standing grenade throws 10 (`playeranim.script:933-941`;
  the stick grenade's standing item at `:929` names `pb_stand_grenade_throw` without the modifier and gets the 10 too).
- The legs' first animation (the part had none): 0 (0x4f996e..0x4f997e).
- A part that gets no animation (the torso's end): 200 (0x4f9991).
- A floor applies when the entry's time is 0 or less and when the part gets no animation (0x4f999a..0x4f99e1): 120 when
  the new animation has a move speed ("Animation rate from the movement"); else 250 when the old one had; else 170.
- The time left of a stance change is a floor for every blend (0x4f99e6..0x4f9a07). When the legs get an animation whose
  crouch group or prone group differs from that of the legs' old animation, the client's stance-change time (client
  info +0x4ac) becomes now + 400 (0x4f9902..0x4f995c). The groups are read from a 64-bit mask in the entry (+0x58): bit
  n is set when the block of move type n plays the animation with a body part other than `torso` (0x4f7eee..0x4f7f13;
  body part numbers from the table at 0x5d8c80: legs 1, torso 2, both 3). Crouch group (0x4f9750): move types 2, 6, 7,
  39 and 40 (idlecr, walkcr, walkcrbk and the two crouched stumbles); prone group (0x4f97b0): 3, 8 and 9 (idleprone,
  walkprone, walkpronebk). An animation only events play (a throw, a jump) is in neither group, so a crouched "both"
  throw out of the crouched idle blends in over 400 ms and the idle comes back over 400 ms.

openiw2: `paBlendMs` and `playPaCommand` (src/game/mpplayers.cpp); the script parser fills each part's blend time and
stance groups (`PaPart::blendMs`, `PaPart::stance`, src/game/playeranimscript.cpp). The first-person shadow body plays
its commands the same way (src/game/playershadowbody.cpp). Tests `tests/test_mpthrowlive.cpp` (the rule, the stock
script's values, the times a body blends with) and `tests/test_mpplayers.cpp` (the parser).

## The player animation script

`mp/playeranim.script` is a text file of three sections; keywords are matched without regard to case (the engine's
keyword tables are upper case, the file is mostly lower case). `//` starts a comment.

1. `DEFINES` (`playeranim.script:25-34`): lines `set <condition type> <name> = <value> AND <value> ...`. A defined name
   may then be used as a value of that condition type and stands for all its values (e.g. a weapon-class name covering
   two classes).
2. `ANIMATIONS`: `STATE <name> { ... }` blocks. Only the `COMBAT` state has content (`playeranim.script:98-833`). Inside,
   one block per move type, each a list of items.
3. `EVENTS` (`playeranim.script:834` on): one block per event name, each a list of items.

An item is a condition list followed by a `{ }` block of commands. The condition list is `default` (always true) or
`<type> <values>` pairs separated by commas; values of one type are joined with `AND` and the condition holds when the
current value is any of them. Flag types (`firing`) take no value. All pairs must hold. Items are tried in file order
and the first one that holds is used (the rule stated at `playeranim.script:39-40`). An empty block matches and does
nothing (`playeranim.script:839-842`: firing on a mounted MG plays no torso animation).

A command line is `<body part> <animation> [modifiers]`, body part `legs`, `torso` or `both` (table at MP 0x5d8c88).
Modifiers seen in the file: `duration <ms>` (how long a torso event holds the torso), `blendtime <ms>`, `turretanim`
(the turret pose, "On a turret"), `sound <alias>`.
When an item lists several commands, one is chosen at random each time the item is played (lnxded 0x80d96ee:
`rand() % count` over the item's 16-byte commands, then 0x80d92e8 plays it).

Keyword tables (MP, 8-byte entries, string pointer first):
- move types at 0x5d8a90, index 0 unused: idle 1, idlecr 2, idleprone 3, walk 4, walkbk 5, walkcr 6, walkcrbk 7,
  walkprone 8, walkpronebk 9, run 10, runbk 11, runcr 12, runcrbk 13, turnright 14, turnleft 15, turnrightcr 16,
  turnleftcr 17, climbup 18, climbdown 19, the mantle types 20-30, flinch 31-34, stumble 35-40;
- events at 0x5d8be0: pain 0, death 1, fireweapon 2, jump 3, jumpbk 4, land 5, dropweapon 6, raiseweapon 7, climbmount
  8, climbdismount 9, reload 10, crouch_to_prone 11, prone_to_crouch 12, stand_to_crouch 13, crouch_to_stand 14,
  stand_to_prone 15, prone_to_stand 16, meleeattack 17, shellshock 18;
- condition types at 0x5d8d80: playeranimtype, weaponclass, mounted, movetype, underhand, crouching, firing,
  weapon_position, strafing; weapon classes at 0x5d8cf0 (rifle, mg, smg, spread, pistol, grenade, rocketlauncher,
  turret, non-player, item); weapon positions hip / ads (0x5d8d48); strafing not / left / right (0x5d8d60).

The stance of the local (host) client comes from its recorded view state (docs/spec/mp-hud.md, "The recorded view
state": view height target 11 / 40 / 60, velocity, lean), set every frame by the host's front end; bots and network
clients fill their input from their own movement. Without it the host's body would stay standing: its death animation
and its body in a bot's killcam would be the standing ones. The dead state's target (8) is not a stance and is ignored.

Condition values for a client:
- `playerAnimType`: the weapon file's `playerAnimType` key (thompson_mp: `thompson`, colt_mp: `other`), one of the names
  in `mp/playeranimtypes.txt` (the engine reports `Unknown playerAnimType "%s" in "%s"` otherwise, 0x5bdedd). Without
  a weapon: `none`. TODO(spec): the value with no weapon.
- `weaponclass`: the weapon file's `weaponClass` key.
- `movetype`: the current move type (below).
- `weapon_position`: `ads` while aiming down the sights, else `hip`.
- `strafing`: set by the footsteps step from the user command (MP 0x5187df..0x5188a5, condition index 8 through the
  condition setter 0x4f9360): with a non-zero forward move it is `not` (diagonals included, forward or backward); with no
  forward move and a non-zero right move it is `right` for a positive and `left` for a negative right move; with neither
  the step leaves the condition as it was (this port sets `not`; the idle blocks do not test it). This matches the
  file's own note that it is never left or right when moving backwards (`playeranim.script:80`). The run, walk and
  crouched blocks of the COMBAT state pick sideways animations with it (for example `playeranim.script:306-310`).
- `mounted`: `mg42` while the client uses a map turret (eFlags 0x300; lnxded 0x80d9afc..0x80d9b5d in the condition
  update 0x80d9a1c, which the movement runs every command); `firing`: the command's attack button (0x80d9b9f..0x80d9bfb).
  Only the mounted items of the move-type blocks test `firing` (`playeranim.script:102-108`).
- `underhand`, `crouching`: these hold false.

## Move type from the movement (MP 0x518740, the MP footsteps step)

After the move the footsteps step calls the script player (MP 0x4f9190) with the move type (the first argument 3 is
consistent with the `COMBAT` state; TODO(spec)):
- slower than `player_moveThreshhold` (default 10, docs/spec/pmove.md) on the ground: idle by stance from the view
  height target (0x518d1f / 0x518d2d): 11 → `idleprone`, 40 → `idlecr`, else `idle`; TODO(spec) the turn types 14-17
  chosen there;
- moving, prone (0x5189d3): `walkpronebk` when the command's forward move is negative, else `walkprone`;
- moving, crouched (0x5189ff): backwards `walkcrbk` / `runcrbk`, else `walkcr` / `runcr`;
- moving, standing (0x518a98): backwards `walkbk` / `runbk`, else `walk` / `run`.
Walk against run is the same "slow" flag that picks the slower bob factors (docs/spec/pmove.md, bob cycle): aiming
slowdown (pm_flags 0x100) or leaning. A damage timer in the player state drives the hit reactions (VAs in the 1.3 Linux dedicated server): finishPlayerDamage
sets it (docs/spec/mp.md), the move decreases it by the elapsed ms (ps +0x90, 0x80e2700) and the footsteps step compares it with
the duration ps +0x94 minus `player_dmgtimer_stumbleTime` (default 500), at least 0 (0x80e5790). Above that threshold a standing
idle becomes a flinch chosen by the hit's yaw (0x80e5672: 315..45 `flinch_forward`, 45..135 `flinch_left`, 135..225
`flinch_backward`, else `flinch_right`), and a moving client uses the stumble types: `stumble_forward` / `stumble_backward`
for run, `stumble_walk_*` for walk, `stumble_crouch_*` for crouch (types 31-40). Prone has no reaction. The movement scale from the
timer (0x80e1f20) is 1 with the default `player_dmgtimer_minScale` of 0, so it is not implemented.

## Movement direction of bots and puppets

The move type's backward variants and the strafing condition come from the signs of the user command's forward and
right moves (above). Two kinds of client have no key presses:
- A bot moves along a direction, turned into forward / right components against its view yaw. While it strafes around
  an enemy its view carries an aim error of a few degrees, so the raw forward component is almost never zero and every
  strafe would play the forward or backward run. The bot's animation input takes the eight key directions instead: a
  component counts (as its sign) when it is at least tan(22.5 deg) of the larger one, else it is zero. The physical move
  keeps the raw direction. This is a port rule (the original has no bots).
- A network client's puppet: the entity state carries no command (the server sends legsAnim only for the climb, mantle,
  jump and landing animations, "Animation numbers on the wire"). The puppet's forward / right signs come from its
  horizontal velocity (pos.trDelta) against the entity's yaw with the same eight-direction rule, so a back-pedal plays
  the backward type and a sideways run the strafing animations. TODO(spec): the original client plays the server's
  legs animation from the entity state for every move type; this port chooses the move type on the client.

## Aiming and the walk of a puppet

VAs in the 1.3 Linux dedicated server and the patch 1.3 MP executable. The player state to entity state copy (0x80dfcc2)
takes the aim flag, pm_flags 0x40, into the entity's eFlags as 0x40000 (0x80dfec3..0x80dfef3, with 0x20000 for a pm_type above
5 and the lean fraction ps+0x4c into the entity's leanf at +0xd4, 0x80dfeff). The movement's slowdown flag, pm_flags 0x100
(aiming, not prone, weapon state not 5-9; docs/spec/pmove.md "Aiming"), is not copied. The server's footsteps step reads it
when it picks walk against run (section "Move type from the movement"), and the animation it chose travels in the entity's
legsAnim / torsoAnim (ps+0x7c / ps+0x84 to +0xcc / +0xd0, 0x80dfe37, 0x80dfe46) every frame; the 1.3 client plays those nodes
and has no aim-slow input of its own (the cgame's entity drawing and event code, 0x4d4000..0x4e2000, never tests 0x40000; the
player script condition `weapon_position` of the local player state reads the same bit of the player state's eFlags, 0x4f958f).

OpenIW2 sends legsAnim only for the animations the client cannot derive (climbs, mantles, jumps, landings), so a puppet runs
the move-type rule itself, with two inputs from the entity state: the aim flag (the server sets eFlags 0x40000 from the
client's pm_flags 0x40 as the original does) and the lean fraction. A puppet walks when it aims and is not prone, or leans, and
its `weapon_position` condition is `ads` while the flag is set. Deliberate deviation: the server's slowdown flag is also off
in weapon states 5-9 (aim held while the weapon is raised, put away or reloaded), which the client cannot see, so a puppet
that holds the aim through those states walks where the server's body runs. The killcam's archived puppets carry the archived
aim flag the same way (`MpViewState::adsHeld`).

## Ladder and mantle move types

VAs in the 1.3 Linux dedicated server. The footsteps step (0x80e572c, called by the move at 0x80e9066) picks a move
type and calls the script player (0x80d94a6, arguments: the player state, state 3, the move type, 1) in this order:
- On a map turret (eFlags 0x300, 0x80e57ff): the idle of the stance (`idleprone` with pm_flags 1, `idlecr` with
  pm_flags 2, else `idle`, 0x80e5815..0x80e589d), nothing else.
- In the air (groundEntityNum 1023, 0x80e58b8) with pm_type other than 1 (linked) and pm_flags 0x20 (on a ladder,
  docs/spec/pmove.md): within 300 ms of the last jump (command time minus ps +0x70, at most 299, 0x80e58e9..0x80e58f8)
  the step ends without choosing; otherwise `climbup` (type 18) while the vertical velocity (ps +0x28) is zero or up,
  `climbdown` (19) while it goes down (0x80e5960..0x80e59b6). The climb also advances the bob cycle (docs/spec/pmove.md).
- In the air otherwise, and after the climb choice: the step ends there unless a stance change is under way (pm_flags
  & 3 differ from the stance of the view height target, 0x80e1532: 40 → 2, 11 → 1, else 0; 0x80e5a26..0x80e5a34), so
  the animation that started before the player left the ground goes on.
- On the ground: the idle / walk / run types of the previous section.
The mantle move (0x80de260, while mantling) plays move type 20 + the mantle animation index each step (0x80de357..
0x80de377). The index comes from the mantle transition table (0x8184d00, 12-byte entries {up animation, over animation,
height}, the same table as the single-player one, docs/spec/pmove.md "Mantle") by the mantle's transition (+8 of the
mantle state at ps +0x5bc): the up animation while the mantle time (+4) is at most the up animation's length, then the
over animation (0x80dd1b2). The move types are named by the table at 0x81848c0 (8-byte entries): 20 `mantle_root`,
21..27 `mantle_up_57` .. `mantle_up_21`, 28..30 `mantle_over_high`, `mantle_over_mid`, `mantle_over_low`; the
`playeranim.script` blocks of 18, 19 and 21..30 play `pb_climbup`, `pb_climbdown` and the `mp_mantle_*` animations on both
body parts (`playeranim.script:703-806`). A mantle is in the air, so the footsteps step chooses nothing over it.

The mantle move is part of the move, which does not run for a client on a turret, so a mounted client never plays a
mantle type: the turret rule decides. openiw2 takes the climb and mantle input from the client's recorded view state,
which keeps what the last move before the use recorded; it now ignores both while the client is on a turret
(`World::mpAnimContext`). Before, a client whose last move was a mantle (the use is tested after the move, see
docs/spec/mp.md "Use search of every client"; before that test was in place, a use and a jump in one command next to
the .30 cal of mp_carentan started a mantle and got him on the gun) kept the mantle type on the gun: no turret pose,
so not placed, 5 units above the floor for as long as he stayed.

openiw2 applies the climb and the mantle types, the 300 ms hold after a jump on a ladder and the airborne hold: the
server's clients carry their ground state in the recorded view state (`MpViewState::onGround`, from the movement of
bots, network clients and the host alike), and while it is false and the client neither climbs nor mantles the driver
keeps the move type it chose last. openiw2's movement sets the stance and its view height target together, so the
stance-change exception never applies there. The turret rule comes first, as in the list above: a client on a turret
gets its stance's idle whatever its ground state says. openiw2 had applied the airborne hold to a mounted client too. A
client whose last movement left the ground in the frame it got on (use and jump in one command; a bot whose jump fell
on the frame of its use press) kept the animation it had, its legs never played the turret animation, and so the turret
code never placed it ("The gunner's place"): it hung where it got on, 11.5 units above the floor (the first frame of a
jump), without the gunner's pose, for as long as it stayed on the gun. Measured on all three guns of mp_carentan with a
bot and with a network client. In free play before the fix (12 bots, dm, 10 minutes of mp_toujane) 4 of 17 uses of a
gun began about 30 units above the floor beside the gun (in a jump or on the cover next to it: not told apart), and all four
bots stayed there without the pose until they got off; on mp_carentan 2 of 14 uses began 31 and 32 units up (at the
sandbag MG42 and from the wall top beside the upstairs MG42) and one bot at the .30 cal stayed without the pose. After
it none of 25 uses (mp_toujane, mp_carentan) began off the floor or stayed without the pose, and a
bot sent to each of the 30 map guns of the stock maps, with and without a jump wish in every frame, stood posed on
the floor at its place on every frame. Test `tests/test_mpturretmount.cpp`.

What reaches the other clients: the player state's legs and torso animations (ps +0x7c, ps +0x84) go into the
entity state's legsAnim and torsoAnim (0x80dfe37..0x80dfe4c, the player state to entity state copy), so every client
plays the server's choice. openiw2's clients choose the move type themselves from the entity state (stance flags,
velocity, docs/spec/net.md section 11), which carries nothing about a ladder, a mantle, a jump or a landing, so the
server sends in legsAnim (number and toggle bit as in "Animation numbers on the wire") what the client cannot derive:
the animation it plays for a climb or mantle move type, and the jump or landing animation from its event until the
driver chooses a move type again (so for the whole time in the air) or another event's animation takes the legs; 0 for
anything else. The second end matters when a landing and a grenade throw fall into one server frame: the movement's
landing plays first and the throw's "both" animation replaces it on the server's legs (in the original the entity state
then carries the throw's number, the last one written), so the landing must not be sent: a client that got it played it
over the throw its event had just started and showed no throw at all (1 of 113 throws in a measured game; test
`tests/test_mpthrowlive.cpp`). A climb or mantle number makes
the client use the move type whose animation that is; any other number is played on the legs as it is (restarted when
the number or its toggle bit changes) and no move type is chosen while it lasts. The killcam's archived players carry
the value the server sent in the archived frame.

## Animation numbers on the wire

The animation list the player animation code works with has one entry per entry of the multiplayer tree's animation
table: the setup (lnxded 0x80d72e6) takes the table's entry count (0x80d7309 -> 0x80c0ff0, stored at +0xc000 of the
shared animation data) and fills list entry i from table entry i (0x80d7369..0x80d75c2; entry 0 is the root; 8-byte table
entries, a leaf's name from its animation, 0x80c0ee0). legsAnim and torsoAnim are a list entry number plus a toggle bit
0x200: the client strips the bit before it uses the number (MP 0x4f98af, 0x4fb180, 0x4fb1c8), sets the part's animation
anew when the whole value differs from the one it plays (0x4f9db0 -> 0x4f9850), so a flipped bit starts the same
animation again, and rejects a number at or above the entry count (0x4f98b5). `TODO(spec)`: when the 1.3 server flips
the bit; openiw2 flips it at every jump or landing animation it sends. Observed on the 1.3 server: legsAnim 650 and 639 (0x200 +
138, 0x200 + 127) next to 153. The table's entry order is the tree builder's (children in reverse file order, a node's
children in consecutive entries, docs/spec/animtree.md "Child order"), not the file order openiw2's `AnimTree` keeps;
`TODO(spec)`: the exact entry order (no simple ordering of `multiplayer.atr` tried puts a standing idle at 153 and a run
at 127). openiw2 sends its own tree node numbers with the toggle bit, so its server and client agree with each other.
For each entry the setup also keeps (0x80d747f..0x80d75b4): the length in ms (at least 500), and the move speed, the
length of the animation's delta translation from its start to its end divided by its length in seconds (0 for a node
without an animation or of length 0). While parsing `playeranim.script` every animation named in a `climbup` or
`climbdown` block with a non-zero move speed is flagged as a ladder animation (move type 18 or 19, flag 2,
0x80d7d5a..0x80d7dd8).

## Jumps and landings

VAs in the 1.3 Linux dedicated server. The movement code calls the event function (0x80d96ee) with the player state
and an event number from the `EVENTS` table (jump 3, jumpbk 4, land 5); the last argument says whether the call is
forced (docs/spec/mp-players.md "Events"):
- a jump (the jump check 0x80dcca8): `jump`, or `jumpbk` when the command's forward move (command +0x1c) is negative,
  forced (0x80dcdd2..0x80dce1e);
- losing the ground with nothing below: when the ground trace finds nothing (0x80e3acc) while the player still had
  ground, a second trace 64 units down (0x80e36aa, constant 0x8155048) that also finds nothing plays `jump` / `jumpbk`
  the same way, forced (0x80e3762..0x80e37ae);
- leaving the ground upwards: the ground trace's case of a player moving up and away from the plane (vertical velocity
  above 0, velocity along the normal above 10, 0x80e3ae7..0x80e3b24), not on a ladder (pm_flags 0x20, 0x80e3ad6):
  `jump` / `jumpbk`, not forced (0x80e3b26..0x80e3b72);
- the end of a mantle over the top (mantle flag 1, when the mantle time reaches its total, 0x80de3eb..0x80de42f):
  `jump`, forced;
- a landing (the crash land 0x80e30c4, 0x80e326b..0x80e32ec): `land`, forced, when the fall height is above 12 (0x8155030).
These calls happen inside the move, before the footsteps step chooses the move type, so the items' `movetype`
conditions see the move type of the previous step. The `jump` items play their takeoff animation with `duration 5`
(`playeranim.script:1127-1173`): the legs hold ends at once, and what keeps the takeoff on the legs is the airborne
hold of the footsteps step until the landing. openiw2: the movement keeps the last event in the player
state (`PlayerState::animEvent`; an unforced one does not replace a forced one of the same step) with a count of the
events added; the recorded view state carries them, the animation driver takes an event when the count changed (so a
command the server runs in pieces loses nothing) and plays it before the move type with the previous move type.

## Animation rate from the movement

MP client 0x4f9d80 (the same routine serves the server's copy of the player animation, MP 0x5012eb -> 0x4fb150), for
the legs and for the torso part each: when the part plays an entry with a non-zero move speed, it measures how fast the
entity moved since its last sample and sets the animation's rate to that speed over the move speed:
- the sample is the entity state's origin (+0x18) and the time of the newest snapshot (MP 0x15cf978, set in
  CG_ProcessSnapshots at 0x4dfdde); a new rate is computed only when that time differs from the sample's; without a
  sample or with a move speed of 0 the rate is 1 and the sample is taken (0x4f9f55..0x4f9f79);
- distance: the change of the origin's height for a ladder animation, else the 3D distance (0x426960); rate =
  distance / (elapsed ms x 0.001) / move speed (0x4f9e41..0x4f9e5c);
- below 0.1: 0.1, except below 0.01 a ladder animation stops (rate 0) (0x4f9e7c..0x4f9eb0);
- above 2: a ladder animation at most 4; otherwise a move speed above 150 gives 2, a move speed of at least 20 at most
  3 - (move speed - 20) / 130, a smaller one at most 3 (0x4f9ebc..0x4f9f4c);
- the rate goes into the part's animation in the tree (0x4f9f81..0x4f9f9c).
So a climb on the spot stops the climb animation and walking slower or faster than the animation plays it slower or
faster. The dedicated server runs the same rule on its own player animation of each client: lnxded 0x80da42a reads
the same constants (0.01, 150 and 130 at 0x81531f0..0x8153204); 0x80dbdbc calls it twice, for the entity state's
legsAnim (+0xcc, 0x80dbe7e) and torsoAnim (+0xd0, 0x80dbea9). 0x80dbdbc is called at 0x80f7aac from the end of every
playing client's frame (0x80f7516, docs/spec/mp.md; also reached from ClientSpawn at 0x80f947b) and at 0x8107db4 from
0x8107d30 (TODO(spec): that routine's role). A client standing still plays the stance's idle, an animation without a
move speed, so its rate stays 1; the rule changes only how fast an animation's time runs, not the shape of the pose,
so a client whose animation runs slowly is still hit where it stands (see "Hit locations"; tests/test_mpstillhit.cpp).
openiw2 applies it in the driver to the legs and torso nodes of every client each world frame (50 ms on the server; on
a network client from the puppet's origin as the snapshots place it), a node's move speed from its animation's delta
translation (a blend node has none).

## On a turret

VAs: lnxded and MP as above. A client on a map turret has the turret bits 0x300 in its player state's eFlags; the player
state to entity state copy puts them into the entity state's eFlags and, with them set, the player state's
viewLockEntity (ps +0x594) into otherEntityNum (+0x74; 0x80dfe76..0x80dfe91). The footsteps step plays the idle of the
stance (see "Ladder and mantle move types"), and with the condition `mounted` the idle blocks choose `standMG42_aim`, or
`standMG42_fire` while the attack is held (`proneMG42_*` prone), on both body parts with the `turretanim` modifier
(`playeranim.script:100-196`); `fireweapon` plays nothing then (`playeranim.script:839-842`).
- No hand weapon: the client builds the body's model without the weapon of the entity state while eFlags has 0x300
  (MP 0x4fb258..0x4fb273, in the routine that builds the model from the client info, 0x4fb250).
- The pose: after the animation update a client with eFlags 0x300 is posed from its turret (MP 0x4dc789..0x4dc797 ->
  0x4dbe60): only while its legs play an animation flagged as a turret animation (animation entry +0x50 bit 4,
  0x4dbec1). The flag is set by the script parser on the `turretanim` modifier (0x4f812c..0x4f8155: bit 4 ORed into +0x50 of the
  command's animation entry, entries of 0x68 bytes; the modifier is an error unless the part is `both`, 0x4f8158..0x4f8169),
  so it belongs to the animation and holds for any command that plays it, with the turret entity of otherEntityNum present (otherEntityNum 64..1022) and its model
  having `tag_weapon` (0x4ccd00; a warning otherwise). Inputs as in the single-player gunner pose step
  (docs/spec/turrets.md "Gunner pose step"): the yaw of `tag_weapon` with the turret's bone controls, the turret
  weapon's `animHorRotateInc` (+0x564), and h = the client's height in the turret's frame minus the tag's. The probe
  over the node's height children and their yaw grandchildren and the final weights are the same (0x4dc030..0x4dc4f0;
  children in the tree builder's order), the blend times reach the goals within one frame (constant over the frame
  time, 0x4dc22e..0x4dc265), and when the probe stops at the first or after the last child that child alone gets
  weight 1 (0x4dc502..0x4dc55f); the actor's pitch bound has no counterpart. Then the drawn place (0x4dc567..0x4dc6bb,
  "The gunner's place").
### Turret pose blend

The original poses a gunner in every client frame and gives each weight a blend time that is the same for all of them over the
frame, so the weights of the probed nodes move to their goals together and stay in proportion (0x4dc22e..0x4dc265). openiw2 poses
once per 50 ms world frame and draws the frames between world frames from the animation state of the frame before, advanced by the
drawn frame's part of the frame (`game::clientAnimState`), so the pose has to leave that state on the way to the goals. The probe
sets every weight under the turret node to zero; the blend time the single-player pose step derives from the weight read after
that (turrets.md "Gunner pose step", 1 / (|weight - goal| * 20)) is, here, a different time for every node and starts every
weight from nothing: the mix of the sibling animations that the body was drawn with swung from the goals' proportions to their
squares and back at every world frame, a 20 Hz shake of the body on a gun that stood still (measured 0.2 units of the head and
wrists on the .30 cal of mp_carentan, 0.5 units while the gun turned). The pose now puts every weight back to what it was before
the probe and gives all of them the same blend time of two world frames: the world frame's own step takes them half way and the
drawn frames of the next world frame finish it, which is continuous with the next step while the gun turns evenly; a gun that
stands still keeps the goals, and nothing moves. A gunner's body is then one world frame behind the gun's aim.

The drawn frames of a world frame take the weights of a player's body from the state before the world frame to the state after
it (`game::clientAnimStateBetween`), not towards the goals the frame before had left: the pose sets new goals in every world frame,
and when the turret animation changes (a burst of fire starts or ends, the whole mix switches at once) the old goals kept the new
animation at no weight for the whole frame and let it start at a third of its weight at the next one, a step of the body of 1 to
2 units on the drawn head and wrists, seen in a network client on a gun that a bot fired in bursts. A node that starts in the
frame plays from its start to the time it has after the frame.

Test `tests/test_mpturretidle.cpp`: human gunners of every gun of the 15 multiplayer maps (the stance of the gun set to duck and
prone as well: the maps' guns are all standing guns, MG42 and .30 cal; no MG34 exists in the game files), bot gunners, and a
killcam replay (the listen host's own and a network client's), watched by a network client and on the listen host: no change of the
turret animation but at the start and end of a burst, a drawn body that does not move on a still gun, drawn weights that step
into a world frame as they step inside it, an even step through the world frames while the gun turns.

### The gunner's place

The server runs the same probe in the turret think of a client user (MP 0x51c860 -> 0x51bdf0, every server frame after
viewLockMode is set back to 1 at 0x51c700; same guards: the legs animation's turret flag 0x51be31, tag_weapon 0x50f470) on
its own copy of the body's animation, and then moves the client (0x51c53c..0x51c6eb):
- The pose in the turret's frame: the turret node's delta at its weights (0x48cda0) turned about the vertical by the tag
  yaw (0x429190), plus tag_weapon's x and y; the height is the client's own height in the turret's frame (the up axis of
  the turret's angles dotted with client origin minus turret origin, 0x51bf1c..0x51bf3f), so the pose does not lift or
  lower him. The yaw is the delta's yaw (0x429520) plus the tag yaw. The result is taken through the turret's origin and
  angles (0x42a740 / 0x428390) into the world.
- The player state's origin (ps+0x14) becomes that place, then a point trace (0x461910, mask 0x2810011, skipping the
  client) from the place raised by the current view height (ps+0xf8) down to 60 units below the place sets its height to
  where the trace stops (when it stops); entity currentOrigin follows the player state, currentAngles become the pose's
  angles (0x42a790), and the entity is linked again (0x460be0). So the server's body, its hit boxes and the view stand
  where the animation has the hands on the gun's grips, on the ground below.
- openiw2 deviation: the server's trace leaves out the client bodies (mask 0x810011, the original's own clip mask without
  0x2000000). The place moves with the gun's yaw without a test of room, so the gunner's box can slide against a client
  standing next to him; that client then starts its move inside the gunner's box, the move drops the body contents for
  that move (0x507b00) and it walks into the gunner's place. With the original's mask the trace then stops on its head:
  the gunner is set up there, rides up with it when it jumps, and once it has left nothing is within 60 units below, so
  he stays in the air for as long as he is on the gun, with his hit boxes up there while his view (the turret's
  tag_player) is right. Seen in free play (mp_carentan, tdm, 10 bots of skill 2, 60 minutes: one gunner of the sandbag
  MG42 hung 84 units up for the rest of his time on the gun). Test `tests/test_mpturretmount.cpp` (a client in the
  gunner's place, on every gun of mp_carentan).
- Until the legs play the turret animation (the first frames on the gun) nothing moves the client: he stays where he got on.
  The use itself has no height or distance test beyond the use search's (docs/spec/controls.md): a client can get on from
  any place the search offers the gun from, also from a wall top or sandbags beside it, and the release puts him back there.
The client's drawing does the same with the entity it draws (0x4dc567..0x4dc6bb): the drawn origin (lerpOrigin, cent +0x1ec)
and angles (lerpAngles, +0x1f8) become the pose's, and a point trace (0x4de690, mask 0x2810011, skipping the client) from
the place at the turret's height down to the place keeps the body from being drawn through the world below the gun.
openiw2: `World::mpTurretPlace` (server and drawn variant), called by the turret think of a multiplayer client
(`World::thinkPlayerTurret`, the origin and the angles) and after the pose in `World::mpPlayersFrame` (the angles on the host,
which the bots' and network clients' moves set from the view). A network client's puppet is not placed by the client: it is
drawn at the origin and the angles of its entity state, which are the server's pose place (the rule above, run in the
server's turret think) and are drawn between the snapshots like every player's. The client poses its own copy of the body
once per world frame (50 ms), not once per drawn frame as the original does; placed from that pose in the world frames
(as openiw2 did before) and drawn at the entity state's origin in the frames between, the body jumped between the two
places every 50 ms while they differed: in the frames in which a client gets on a gun and the server's origin is still on
its way there (measured 16 units apart, 0.4 % of all drawn frames of the moving players of a 12-bot game with a step of
more than twice their speed, none after). Placed from the pose in every drawn frame instead, a gunner who sweeps the
gun turned in steps (measured in the same game: 378 drawn frames in 55 s in which his yaw step changed by more than 3
degrees, against 2 at the entity state's place). A client
without a body animation (no multiplayer tree, headless tools) is held 34 units behind the gun as in single player.
Test `tests/test_mpgunner.cpp` (a bot on a sandbag MG42 and on a .30 cal of mp_carentan: hands at the grips, behind the gun,
on the ground, hit at the head; the watcher's puppet at the server's place, its hands at the grips of the watcher's copy of
the gun, and left at its entity state's place by a world frame).

The stance of a gunner is the turret's: the movement takes it from the eFlags turret bits (docs/spec/pmove.md "Stance requests", case 3),
so a client that lay down before it got on, or asks for prone on it, is drawn and hit standing behind a standing gun, at the gun, not
lying on the ground below it (the body's controls of "Lean and torso controls" are off on a turret).
openiw2: `World::mpTurretOf` (the server's turret use, or for a network client's puppet the map entity that the entity
state's otherEntityNum names), `World::mpTurretPose` once per world frame (blend time of two world frames, see "Turret pose blend"), the weapon
model cleared while mounted.

## Events

- `fireweapon` when the client fires, `reload` when a reload starts, `jump` on a jump: the first matching item's
  command; a torso command holds the torso for its `duration`, or for the animation's length when it has none.
  A body part whose remaining hold is over 49 ms refuses a new animation unless the call forces it (0x80d90d6). The move-type
  animation is never forced; `fireweapon`, `jump`, `land`, `reload` and the death are forced, so a newer one cuts an older one;
  raising and dropping the weapon and the stance changes are not.
- The routine that gives a body part an animation (MP server 0x80d90d6; its callers say whether the call sets the hold
  and whether it is forced). For a "legs" or a "both" part the legs take the animation unless their hold has more than
  49 ms left and the call is not forced (0x80d913c..0x80d914b); they are held for the duration when the call sets holds
  (0x80d9194..0x80d91a0). The duration it is given is the command's plus 50 ms (0x80d930c..0x80d9313), and the command's
  is the animation's own (its entry +0x48) unless the `duration` modifier set it (the parser, MP 0x4f7ec3..0x4f7ed5 and
  0x4f811d): with the 49 ms rule a hold therefore lasts the whole duration. A "both" part then goes on to the torso with
  animation 0 (0x80d91d3..0x80d91dd), a "torso" part starts there with its own animation: the torso refuses it while its
  hold has more than 49 ms left and the call is not forced (0x80d91e4..0x80d91f6); otherwise the torso gets the
  animation (none for "both") and, when the call sets holds, is held for the duration too (0x80d9216..0x80d9241). The
  move type's step calls it without holds and not forced (0x80d95bc..0x80d95e0), on every step; the events call it with
  holds (0x80d97ac..0x80d97c1).
  So a forced "both" event (a throw standing still, a jump, a landing) ends a torso animation that is still held (the
  reload the throw interrupted, a shot), and for the event's duration the torso takes nothing that is not forced. And a
  move type's torso command waits while the torso is held: the only ones in the shipped script are the flinches
  (`playeranim.script:215-273`), so a hit does not replace a throw, a reload or a shot on the torso; the flinch starts
  when the hold has run out, if the client still flinches then.
  openiw2: `playPaCommand` (its `forced` argument; the torso's hold of a "both" part for an event's command; the holds
  last the duration plus `kPaHoldPadMs`, before this they ended 50 ms early) and `paTorsoWaits` for the move type's
  step. Two differences remain on a network client's puppets, which get the events and the legs' jump or landing
  animation but not the torso's animation number: a jump or landing the server sends is played without force, so it
  leaves a held torso animation (a torso throw goes on through a landing that ended it on the server); and puppets do
  not flinch (the damage timer reaches only the hit client), so the flinch rule shows on the server's own bodies only.
  Before, a "both" part left a held torso animation alone even when forced: a throw standing still during a reload
  showed the reload on the upper body, on the legs only the throw. And the move type's torso command replaced a held
  torso animation: the throw of a client that was hit a moment before never showed (when the grenade leaves, the weapon
  class changes and the flinch item is chosen again in the same frame), or was replaced by the flinch of a later hit.
  Test `tests/test_mpthrowlive.cpp` (a reload and then a throw standing still; a hit and then a throw; on the server and
  on a network client's puppet).
- `death` (lnxded `player_die` 0x810175a → 0x80d96ee, event 1, forced): the event function returns −1 when the player
  is dead already (pm_type above 5) and the event is not death, or when no item matches; otherwise it plays the chosen
  command and returns its duration, which becomes the last argument of `CodeCallback_PlayerKilled`
  (`deathAnimDuration`, docs/spec/mp.md). `dm.gsc:381` passes it to `cloneplayer`. The `DEATH` block
  (`playeranim.script:1264-1316`) chooses by move type: prone, crouched idle, running backwards, running or crouch
  running sideways, crouch running, running, and a standing default, several with random alternatives.
  The match does not recompute the conditions: the event takes the client number (ps +0xcc) to the item matcher
  0x80d9068, which reads the per-client condition table the movement filled (the condition setter 0x80d9806). The
  move type condition (index 3) is written by the script player of the footsteps step at 0x80d958f, and only once an item
  of that move type matched; strafing by the same step ("Conditions"). Neither finishPlayerDamage nor the death path
  (0x810175a..0x8101977, which only sets pm_type 6 or 7 before the event) touches them. So the death sees the move type and
  strafing of the last move before the fatal hit: the damage timer that hit sets (a stumble or flinch type on the next
  step) plays no part, and the damage type (MOD_GRENADE_SPLASH, a bullet, a melee) and the hit direction do not enter the
  choice either; the `DEATH` block tests no other condition. The alternative is picked with `rand()` modulo the
  item's command count (0x80d977a..0x80d979b).
  openiw2: the step stores `condMoveType` / `condStrafing` per client (`World::mpPlayersFrame`), and `World::mpDeathAnim`
  matches with them. Test `tests/test_mpplayers.cpp` (explosive deaths standing still, running forward, back, left and
  right, crouched, crouch running and prone).
  The duration the command routine 0x80d92e8 returns: the command's duration plus 50 ms (above) when its legs or both
  part was given the animation, else −1 (0x80d9361..0x80d936b, 0x80d948c..0x80d94a1). openiw2: `World::mpDeathAnim`
  returns the command's duration, or the animation's length when the script gives none, without the 50 ms (TODO: add
  them together with a test of the value the kill callback gets).

## Grenade throws

The weapon the playeranimtype and weaponclass conditions read is chosen by the 1.3 Linux dedicated server's 0x80ebd22
(called from the condition update 0x80d9a1c of the move): the offhand weapon (player state +0xd0) while the offhand flag
0x10 of the player state's flags (+0xc) is set, else the weapon in hand (+0xd4); a client on a turret (flag 0x20000)
reads the turret's weapon. So while a client holds a grenade the move-type animations are those of weaponclass grenade
(standing still: the pull-pin hold of `playeranim.script:132-136`, crouched `:165-171`, prone `:204-206`).
The offhand use (0x80efb12) sets that flag, adds the use-offhand entity event (0xa6, parm the offhand weapon) and then
calls the event function with fireweapon (event 2, forced, 0x80efbe9..0x80efc07); the `EVENTS` block's grenade items
(`playeranim.script:914-942`: prone, crouched still, crouched moving, standing still and standing moving, the stick
grenade by its playerAnimType) play the throw on both or on the torso.
OpenIW2: the server's clients hold the grenade from their prepare event (0xa5) while their recorded weapon state is
one of the offhand states (12..16), and the throw event plays the grenade's fireweapon item with the grenade's
conditions; a network client's puppet does the same from the entity events 0xa5 and 0xa6 (it keeps the hold until the
throw or the death; for a killcam that starts during a hold the server lets the puppet meet the prepare event,
docs/spec/mp-hud.md "The live world and the killcam"). Test `tests/test_mpgrenadeanim.cpp`. TODO(spec): the original's flag 0x10 is set by the offhand
use itself; the exact state that sets it for the hold before the throw (the pull-back) is not analysed (this port: the
prepare event).

What ends a throw animation early. The weapon is back in the hands 0.31 s after the throw event (the grenade's
`fireTime` 0.3 s, then the weapon's `quickRaiseTime` 0.01 s, docs/spec/controls.md "Offhand"), while the throw
animations last 1250 ms (standing), 1133 ms (crouched) and 700 ms (prone). The events of what the thrower does next are
forced ("Events": fireweapon, reload, the jump and the landing of "Jumps and landings"), so in the original too a shot or
a reload 0.4 s after the throw replaces the throw with the shot's or the reload's animation on the torso, and a jump or
a landing, which are "both" commands, replaces a throw on the legs and ends one on the torso. A reload of an empty clip
starts by itself once the weapon is back. openiw2 keeps all of that for players; its bots avoid what they can
(docs/spec/mp-bots.md "After a throw").

Measured with real processes (a dedicated tdm server, nine veteran bots on mp_carentan, 20 slots, a network client
logging its puppets with `IW2_ANIM_TRACE`, 330 s each). Before the changes of this section, of 113 throws:
- 84 played to the end and 6 ended with the thrower's death;
- 1 never showed: the landing of the same frame was sent in place of the throw ("Ladder and mantle move types");
- 22 started and were replaced after 400..1000 ms by the thrower's own shot (12), reload (6) or jump (4), 16 of them
  during the swing (the first three fifths of the animation);
- each of the 94 torso throws was drawn half way to the legs' animation ("The torso against the legs").
A longer run in one process (ten veteran bots on mp_toujane, 329 throws) showed two more: a throw standing still during a
reload, which kept the reload on the upper body (4 throws), and the throw of a client hit a moment before, replaced by
its flinch (1; "Events").
After them, of 104 throws: 87 played to the end, 11 ended with the thrower's death, 6 were replaced after the swing (each
by the thrower's shot); none never showed, none was replaced during the swing, and every one of the 91 torso throws had
the `legs` node at 0.01. Tests: `tests/iw2view_livethrow.sh` (the same setup, 25 throws) and
`tests/test_mpthrowlive.cpp`.

## The body (cloneplayer)

`cloneplayer(deathAnimDuration)` leaves a body entity where the player died (`dm.gsc:381`, `_deathicons.gsc` reads its
origin). Port: the body copies the player's model and attachments and plays the death animation chosen at the death,
holding its last frame; the player entity itself is not drawn while its `sessionstate` is not `playing`.
A network client draws a body with the model and attachments its client had when the body appeared, from a copy it
keeps per body (docs/spec/net.md section 11, "Entities", bodies), so a body stays drawn after its client leaves.
The body (cloneplayer 0x80fcc76 in the 1.3 Linux dedicated server) is an entity of handler class 12 in entity slot 64 + (counter % 8).
It lives until a later cloneplayer takes its slot; no timer removes it. Its think runs deathAnimDuration ms after the clone
and clears eFlags 0x80000. cloneplayer drops no weapon: a dropped weapon is the gametype script's own call.
The body starts a gravity trajectory (type 5) at the level time with the victim's velocity; a positive horizontal part is capped by
`g_clonePlayerMaxVelocity` (default 80, 0x80fcdd1). It is a physics object run by the item step each frame (0x810a0c8 -> 0x8107de6,
as for items) with the dead client's box and clip mask 0x10001; its ground stays 1023, so after touching the floor it is re-based to
gravity every frame and rests by the trace. Unlike an item it has none of the settle step at the end (entity byte +0xfc is 0).

## Hit locations

Bullets hit a client on the bone hit boxes of its posed body and attachments (docs/spec/collision.md "Hit boxes"), as
actors: Bullet_Fire of the MP server (VAs in the 1.3 Linux dedicated server) passes the same priority maps as the SP
executable (0x8187c1f for rifleBullet weapons, else 0x8187c0c; selected at 0x811ff02 / 0x811ff0e) to its locational
trace (0x810a5cc) with mask 0x2802831, which takes the client contents 0x2000000 (set at 0x80f56eb). The location
name reaches the gametype's damage callback; `dm.gsc:312` makes a "head" kill MOD_HEAD_SHOT (the other gametypes test the same single name). Deliberate deviation: OpenIW2 hands the callback "head" for a "helmet" hit, so a helmet kill is a head shot (obituary icon, means of death) like a head kill; the scripts alone would count it as a plain bullet kill. The damage is first
scaled by the attacker weapon's location multiplier (`loc*` keys of the weapon file, weapon +0x5b0; read at 0x8101ae2,
multiplied and truncated at 0x8101bdc..0x8101bf6, before CodeCallback_PlayerDamage 0x81183b8), the same rule as the
SP G_Damage (combat.cpp `hitLocationMultiplier`). TODO(spec): the server site that marks a client entity for hit boxes
(OpenIW2 marks every multiplayer client with a body model). `World::debugBulletLocation` traces one bullet for tests.

## Lean and torso controls

VAs: the patch 1.3 MP executable (cgame) and the 1.3 Linux dedicated server. The body of a client is posed with bone controls
on top of its animation, in the client for drawing (MP 0x4faff0 applies them, MP 0x4fa8c0 computes them from the entity state and the
client's view) and in the server for its hit boxes and sight (the same pair: apply 0x80dbc70, compute 0x80db362). The tags that
take them are the model's `back_low`, `back_mid`, `back_up`, `neck`, `head` and `pelvis` (their words registered at
0x8122ae6..0x8122b47 in the server, table of their word addresses 0x8184ca8; MP 0x5d8e18) and `tag_origin` (the root; word at server
0x88532c2 / MP 0x19439c2). A control is three angles (degrees) per tag, `tag_origin` also a shift. Each frame the angles move to
their targets by at most 0.36 per millisecond of the frame (MP 0x5c420c; the shift moves at a rate of its own).
TODO(spec): that smoothing; openiw2 applies the targets at once.

The inputs: the entity state's leanf (the player state's lean fraction, copied at 0x80dfeff), its eFlags (8 prone, 4 crouched; either turret bit, 0x100 or 0x200, clears all controls, 0x4fa8d3: a gunner is
posed by the turret, "On a turret"), torsoPitchAngle / waistPitchAngle / torsoHeightOffset (entity state +0xe8,
+0xec, +0xe4, written at 0x80dffd6..0x80e0010) and the leg and torso yaw differences of the client info. openiw2 implements the lean
alone: the other inputs are zero (TODO(spec), the torso pitch, the waist and the yaw splits; the shadow body of the local player has its
own approximation of the pitch).

The lean part, with g = (2 - |leanf|) * leanf (the factor of the view offset, docs/spec/pmove.md "Lean") and A = 46.25 g degrees
(0x4fa9d7):
- standing or crouched: `tag_origin` rolls 3.75 g about the forward axis (0x4fac2d); A is multiplied by 1.25 standing, and
  crouched leaning left (0x4fabfb..0x4fac29); `back_low` and `back_mid` roll 0.5 A each, `back_up` -0.6 A, `head` -0.3 A (so the
  head ends nearly upright over a leaned trunk); `tag_origin` is shifted sideways by -g times 2.5 leaning right, 5 leaning left, 12.5
  leaning left crouched (0x4faa0d..0x4faa45; a positive y is left, so a right lean shifts to the right);
- prone: the lean turns the upper body about the vertical axis instead: `back_low` (yaw -1.2 A, roll 0.3 A), `back_mid` (yaw
  -0.2 A, roll 0.2 A), `back_up` (yaw A, roll -0.2 A), `head` (roll -0.15 A), the same shift (0x4faa84..0x4fabeb), no root roll.
The three angles are about the model's lateral, vertical and forward axes (pitch, yaw, roll as for every control, docs/spec/xmodel.md): a
standing lean is a roll about the forward axis, a prone one a yaw about the vertical. The controls turn each tag about its own origin in
model axes, not in the tag's own frame (the spine tags have their own rotated frames; the prone case, which puts the lean in the yaw, only
makes sense in model axes). `assets::applyModelControls`.
At the extremes (leanf 0.5) the head is 13..15 units to the side of where the upright body has it and 2 units lower, and the chest bone
moves about half as far (tests/test_mplean.cpp). The eye of the view (0x440380) moves by 20 g.

Consequences: the body behind a wall is leaned out where the player's view is, so bullets (the hit boxes of the posed body, "Hit
locations") and the bots' sight (the head and chest points of the posed body) find the head and the shoulder of a leaning player, and
what stays behind the wall is not hit. openiw2: `World::leanedPose` (src/game/combat.cpp, from `Entity::leanf` / `leanStance`, which the
movers fill from the recorded view state, the front end from the entity state's leanf and the killcam from the archived view state),
used by `entityModels` (hit boxes, tag positions, the bots' aim point) and by the viewer's drawing; `World::leanShifts` gives the bots'
sight the head and chest bone's shift. The antilag rewinds the lean with the place (the archive frames carry the view state;
`PlaceHistory` of snapshot times carries it for the snapshots between frames), the killcam replays the archived lean for every body it
draws, and a network client's puppet takes it from the entity state (`RemotePlayer::lean`).

## Faces

The original MP never moves a player's face for speech: the tree has no face node and the player animation script no face
command; the body animations carry their own face tracks (blinks, a moving jaw in deaths, mantles and the like; docs/spec/facial.md "Data"). The head is an attached
model whose bones are part of the player's skeleton (docs/spec/xmodel.md "Attached models"). OpenIW2 adds a moving mouth for
voice lines as an extra (docs/spec/facial.md "OpenIW2 extra: MP talking faces").

## Not covered (TODO(spec))

Torso pitch to the view (entity state fields `fTorsoPitch` / `fWaistPitch` / `fTorsoHeight`, strings at 0x5aa600 /
0x5aa60c / 0x5aa5b0, feed the controls of "Lean and torso controls"): the body is drawn with the animation pose and the lean only. Leg yaw against
the torso, the turning node, the drawn place of a client on a turret (below), flinches, stumbles, the transition events
(stand_to_crouch ...), sounds of commands.
