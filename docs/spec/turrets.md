# Turrets

Turret entities (`misc_turret`, `misc_mg42`, `spawnturret`) and the script methods on them and on their AI
gunners, read with REA from `CoD2SP_s.exe` (1.3). Implementation: `src/game/turrets.cpp`. Most methods have no
Ghidra procedure; they were read by raw-carving the executable at the method address.

## Path node types

The `type` field of path nodes is an engine field with a getter (node field table at 0x5a93b8: `type` → 0x515b60).
The node spawn table at 0x56fea8 maps
classnames to types 1–18 (`node_pathnode` 1, `node_cover_stand` 2, `node_cover_crouch` 3, `node_cover_crouch_window` 4,
`node_cover_prone` 5, `node_cover_right` 6, `node_cover_left` 7, `node_cover_wide_right` 8, `node_cover_wide_left` 9,
`node_concealment_stand` 10, `_crouch` 11, `_prone` 12, `node_reacquire` 13, `node_balcony` 14, `node_scripted` 15,
`node_negotiation_begin` 16, `node_negotiation_end` 17, `node_turret` 18); an unknown `node_*` class is an error
("%s doesn't have a spawn function", 0x52d400). Names (table 0x5a9368): "BAD NODE", "Path", "Cover Stand",
"Cover Crouch", "Cover Crouch Window", "Cover Prone", "Cover Right", "Cover Left", "Cover Wide Right",
"Cover Wide Left", "Conceal Stand", "Conceal Crouch", "Conceal Prone", "Reacquire", "Balcony", "Scripted", "Begin",
"End", "Turret". `maps/_load.gsc::auto_mg42Link` matches turrets to nodes of type "Turret".

## Turret setup (0x51dd80, spawn function 0x51e650, `spawnturret` 0x4ed0c0)

- `misc_turret` / `misc_mg42` need the `weaponinfo` key (error otherwise); `spawnturret(classname, origin,
  weaponinfo)` spawns the entity and sets it up the same way. At most 32 turrets (0x20 check).
- Arcs come from the map keys `rightarc`, `leftarc`, `toparc`, `bottomarc`, else from the weapon (`rightArc`, …).
  Right and top arcs are negated and clamped to ≤ 0, left and bottom clamped to ≥ 0.
- Convergence: `yawconvergencetime`, else `convergencetime`; `pitchconvergencetime`. Suppression time, AI and
  player spread from the weapon. The time units the original stores (it converts with ftol) are not checked.

## Turret methods

| Method | Behaviour (turret info flags at +8) |
|---|---|
| `setmode(m)` (0x4f01f0) | "auto_ai" flags 1\|2, "manual" clears 1 and 2, "manual_ai" 1 only, "auto_nonai" 2 only |
| `getturretowner()` (0x4f0300) | the user while the turret is in use (entity +0x112, owner +0xf4) |
| `isturretactive(t)` (0x4f47b0) | the in-use flag |
| `startfiring()` / `stopfiring()` (0x4f0000 / 0x4f00a0) | flag 4 |
| `isfiringturret()` (0x4eea60) | turret +4 ≠ 0 (set by the turret think; false here) |
| `settargetentity(e)` / `cleartargetentity()` (0x4f03c0 / 0x4f07c0) | script target (+0x10) |
| `getturrettarget()` (0x4f0b90) | target being engaged (+0x14 when flag 0x40; chosen by the think; nothing here) |
| `setaispread(f)` (0x4f04b0) | +0x84 |
| `setconvergencetime(t, ["yaw"\|"pitch"])` (0x4f05f0) | default yaw |
| `setsuppressiontime(t)` (0x4f0710) | +0x58 |
| `setturretteam(team)` (0x4f0870) | "axis" 1, "allies" 2, else error |
| `setturretignoregoals(b)` (0x4f0980) | flag 0x2000 |
| `maketurretusable()` / `maketurretunusable()` (0x4f0a40 / 0x4f0ae0) | flag 0x1000 |
| `setrightarc` / `setleftarc` / `settoparc` / `setbottomarc` (0x4f8440…0x4f85f0) | as at setup |
| `setdefaultdroppitch(p)` (0x4f8680) | +0x4c |

Errors: "entity type [%s] is not a turret" (0x5872f8) or "entity is not a turret" (0x5853ac).

## Gunner methods (actors)

- `canuseturret(t)` / `useturret(t)` (0x53f280 / 0x53f100 → 0x51d6d0): yes if the actor already owns the turret;
  no if the turret is in use by someone else; otherwise the enemy rules below decide. `useturret`
  records the turret on the actor (+0x2114) or clears it, and returns 1 or 0 (`animscripts/utility.gsc::tryTurret`
  reads it).
- Enemy rules, automatic turrets (flag 2) directly, manual turrets only when the actor has an enemy closer than 256
  units (3D distance² from the actor's origin to the enemy's origin below 65536, 0x51d640; with no enemy or one farther
  away the turret is usable). 0x51d3c0, in order, each "yes" ends the check:
  1. The actor is linked to another turret H (+0x2114) that names the actor as its owner: the new turret is usable only when
     H is strictly closer to the actor in the plane than the new one (0x51d330); otherwise no.
  2. No enemy: yes.
  3. Let R be the actor's record of the enemy (the `SentientInfo` of docs/spec/ai.md, +0x10 last known time, +0x18 last known
     origin). Yes when the record's age (level time - last known time) is at least the turret's suppression time (+0x58), or
     the enemy's origin is not within the turret's max range (3D distance² below +0x5c), or the enemy's origin is 64 or more
     units (planar) from R's last known origin.
  4. Enemy currently visible (R +0x00 set): yes when the turret can aim at it (0x51ba20, the same aim rule as target
     validity). Enemy not visible: yes when the turret's forward vector (from its angles, with pitch) has a dot
     product of at least 0 with the vector from the turret's origin to the enemy's origin, i.e. the enemy is in the
     front half space.
  5. Otherwise the answer is the "obstructed" flag of a sight test (0x51c260): the line from a point just ahead of the
     barrel to the enemy's eye, mask 0x801803 ignoring the actor and the enemy, obstructed by a hit or by smoke visibility
     below 0.2. The start point: the turret's `tag_weapon` position W and `tag_aim` position Q; planar unit vector
     from Q to W, scaled by 30 and added to W's x and y, with Q's height. Either tag missing: no. So an enemy that stands
     in clear view but outside what the gun can aim at makes the turret unusable, one hidden from the barrel makes it usable.
- `stopuseturret()` (0x53f200 → 0x549a60): notifies the turret "turret_deactivate" if it was active, clears the
  in-use flag and owner, notifies "turretownerchange".
- `getturret()` (0x53f8e0): the turret if the actor is its owner.
- `setturretanim(anim)` (0x53f860): the animation's node in the actor's tree (0x46e530) at actor +0x2118 and the flag
  +0x211a = 1; the turret pose step below drives that node.

## Turret think (0x51d250; implemented in `src/game/turretthink.cpp`)

Setup also sets flags 0x1003, team 3, and maxRange² from the `maxrange` key or the
weapon's `maxRange` (unlimited when ≤ 0). Weapon fields (table 0x5a8d74…0x5a8e1c):
leftArc 0x528, rightArc 0x52c, topArc 0x530, bottomArc 0x534, accuracy 0x538, aiSpread 0x53c, playerSpread 0x540,
minVertTurnSpeed 0x544, minHorTurnSpeed 0x548, maxVertTurnSpeed 0x54c, maxHorTurnSpeed 0x550, pitchConvergenceTime
0x554, yawConvergenceTime 0x558, suppressionTime 0x55c, maxRange 0x560; fireTime 0x204 (ms).

Every frame per turret: nothing while a player uses it; the fire countdown drops by 50 ms; then
- automatic without AI ("auto_nonai"): keep the engaged sentient for 4 s after engagement or while valid; check one
  more enemy sentient per frame (round robin; turret team 1 → allies, 2 → axis, others none) and switch when it is valid
  and closer. Valid (0x51c2c0): closer than maxRange², aimable inside the arcs from `tag_flash` (0x51ba20: the eye,
  else the origin + 2, else the eye at pitch 0), clear trace (mask 0x801). Else the script target, else idle.
- AI gunner: the rules of 0x51c630 (automatic) and 0x51cc80 (manual), see "Gunner target choice" below: the gunner's
  enemy when visible and aimable, the remembered threat (+0x60) and the suppression of the engaged sentient's last known
  position, the script target, else idle; a result of 0 makes the gunner give the turret up (0x54b020).
- AI flag without a gunner: state 0. Manual without a gunner: the script target in range, else idle.

Engaging a sentient (0x51bef0): a new target restarts the engagement clock. Until the yaw convergence time has passed
the turret first aims 63 units beside the target (perpendicular to the line of fire, on the side the target faces),
then closes in by offset · (33 + 30 · remaining fraction); afterwards it aims at the target. The state (0x51bd40) goes
idle → aiming (2) when within 5° of the wanted angles or 250 ms after engaging, and aiming → firing (1) after the yaw
convergence time; each change notifies "turretstatechange". `isfiringturret` is state ≠ 0; `getturrettarget` returns
the engaged target.

Turning (0x51b610 / 0x51b4e0): with a target, the rate that reaches the wanted angles by the end of the pitch / yaw
convergence time (else one frame), clamped to the weapon's min/max vert/hor turn speeds; without one 200°/s. The
turret angles (entity +0x70 pitch, +0x74 yaw, relative) are published as `$turretangles` for the renderer.

### Turret shot (0x51b250 → 0x51ada0; `World::shootTurret`, `src/game/turretshot.h`)

`shootturret` (0x51b250 → 0x51ada0): countdown = fireTime · 3; a bullet from `tag_flash` along the barrel, or towards
the aim point (turret info +0x18) when all of the following hold. VAs in the patch 1.3 SP executable.

The muzzle frame (0x51ab60) depends on the user. Without a client user it is the model's `tag_flash` and the axes of
the turret's angles plus its aim. With a client user (+0xfc) the axes are those of the user's view angles
(AngleVectors of the player state's view angles), and the start is the user's view origin (0x4e8b70: on a turret the
turret's `tag_player`) moved along the view's forward axis by the distance from that view origin to `tag_flash`. The view
clamp keeps the view angles at the turret's angles plus its aim, so the direction is the same as the barrel's; only the
start differs: it lies on the view line, above the barrel by the height of the eye over it, and the bullets go where
the reticle is. The 1.3 Linux dedicated server does the same (0x810a880, called by the shot 0x810a982; view origin
0x80f8916, axes 0x80f8af8). openiw2: `World::shootTurret` (`World::lastTurretShot` keeps the bullet's start and end for
the tests); a bot on a gun tests its line of fire from that start (docs/spec/mp-bots.md "Turrets"). Tests
`tests/test_turretads.cpp` (single player), `tests/test_mpturretsweep.cpp` (every gun of the stock MP maps).
- The aim-point step is enabled (the third argument, below).
- Flag 0x80 of the turret info is written first (0x51ae0b..0x51ae5b): set when the dot of the barrel direction and aim point
  − muzzle is not above 0, cleared otherwise. No reader of it was found in the turret code.
- An engaged entity (+0x14) exists and the barrel, as it points now, meets it (0x51acf0): a segment from the muzzle along
  the barrel, as long as the distance from the muzzle to the entity's origin, tested against that one entity by 0x44c5b0
  with a zero box and every contents bit. An entity without contents (a `script_origin` target, a dead actor) never passes,
  so a turret given such a target by `settargetentity` shoots straight down the barrel. Sentients are tested with their
  linked box (-15, -15, 0)..(15, 15, 72 for actors / the stance height for the player). TODO(spec): the clip model trace
  of other entities (0x44b260 / 0x4191a0 after the box overlap) is not modelled; they count as not met.
Then the point (0x51ae9d..0x51aec4): while the yaw convergence time is still running (+0x54 + +0x24 − level time > 0;
+0x54 is the yaw convergence time in ms, the setup stores it at 0x51e26a) or the smoke visibility from the muzzle to the
aim point (0x48b090) is below 0.2 (0x592020), the near miss 0x550740; otherwise the small offset 0x5501e0. Either result
replaces the barrel direction only when its dot with it is above 0.95 (0x59238c). With v the unit vector muzzle → aim
point, up the muzzle frame's third axis and c = unit(v × up), both draw two rand() values u1, u2 (state >> 17, / 32768) in
that order:
- 0x5501e0: aim point + (2 u1 − 1) · 8 · c + (2 u2 − 1) · 8 · up (8: 0x592010).
- 0x550740: aim point − 16 · v (0x5a5be8 = 15, + 1) + side · sqrt(1350) · c (0x592188 through the square root 0x565e40,
  cached in 0x5a9924 whose 6969.0 marks "not computed") + (2 u2 − 1) · 3 · up (0x592028); side is −1 when u1 ≤ 0.5
  (0x592180), else +1. At 300 units this is about 7° off the aim point, at 40 units it leaves the 0.95 cone, so a gunner
  close to his target fires along the barrel until the convergence time is over.
The bullet's end (0x5312b0 → 0x531210, range 8192): muzzle + 8192 · direction + the disc of 0x531170 (angle r1 · 360 / 32768
degrees, radius r2 / 32768, two more draws) scaled by tan(spread) · 8192 on the frame's right and up axes; the frame keeps
its own right and up after the forward axis is replaced. Spread is aiSpread (+0x84), or playerSpread (+0x88) when the user is a
client (+0xfc). All draws use the game's rand() state (0x5a56f4). Projectile weapons (weaponType ≠ 0) go to 0x531a40
instead; every shipped weapon file of class `turret` is a bullet weapon, so that path is not ported. Tests
`tests/test_turretshot.cpp`, `tests/test_turretshotworld.cpp`.

The aim-point step is chosen by the
third argument of 0x51ada0 (tested at 0x51ae05): 0x51b250 passes 0 when the turret's user is a client (user +0xfc set,
0x51b26e..0x51b27c) and the turret's flag 0x40 otherwise (0x51b296..0x51b2a5). So a player on a turret always shoots
along the barrel, even when an engaged target and flag 0x40 are still on the turret from an AI gunner or a script
(decoytown: an MG42 that AI used first bent the player's bullets towards the old aim point while the view stayed
within the 0.95 cone). The bullet takes the weapon definition of the turret entity's own weapon (0x51ada0 reads the
weapon table 0x1c64548 at the entity's weapon byte +2 into the shot's +0x3c, which Bullet_Fire reads for rifleBullet +0x31c,
armorPiercing +0x320 and the damage), so its means of death, hit-location priority and pass-through follow the turret
weapon. Every shipped SP turret weapon has rifleBullet set. Test `tests/test_spturretbullet.cpp`. Scripts (`maps/_mg42.gsc`) call it
every 0.1 s while `isfiringturret()`.

## AI gunner turret state

`useturret` records the turret on the actor (+0x2114). The actor's exposed state (0x5496f0) then enters the turret
state (state 2 of the table at 0x56f720): start 0x549960 takes the free turret, think 0x54aba0 keeps it while the
actor is inside its goal + 92 units (0x502760; not checked with `setturretignoregoals`) and runs the turret weapon's
`script` animscript (movemode 0, anim mode 1, 0x54ae56); 0x549a60 releases it. After the script start the actor must
still own the turret (0x54afd0; the mg42 animscripts call `stopuseturret` when the gunner is more than 90 units away),
else it gives the turret up (0x54b020) and becomes exposed. Then +0x220 = 0 and the pose step runs. Implemented in
`src/game/actorturret.cpp`.

### Gun aim with an AI gunner (0x51c630 automatic, 0x51cc80 manual, from the turret think 0x51d250)

VAs in the patch 1.3 SP executable. An unmanned AI turret rests at the drop pitch (0x51b8a0 with 0, 0x51d2e2): muzzle up, stock on
whatever is behind it. Taking the gun over does not by itself change that:
- Not arrived (flag 0x20 clear or an origin slide offset not 0; 0x51c647.., 0x51cc9e..): wanted angles (drop pitch, yaw 0), firing
  state 0, turn with the plain 200°/s rate (0x51cc24 / 0x51ce2b). The gunner does not engage yet.
- Arrived with something to engage: the aim at the target as before.
- Arrived, automatic, nothing to engage: idle (0x51b850), then wanted angles (0, 0) with the tracking rates (0x51b8a0 with 1, 0x51cc15).
- Arrived, manual, a script target that cannot be engaged (out of range, not valid): the same (0, 0) turn (0x51ce9f). Manual without
  any target: idle only, the gun stays where it is (0x51ceb0).
A gun left at the drop pitch swings tag_weapon down by up to its 30 units behind tag_aim, so the height probe below leaves the
animated range and the gunner stands with the stock at his waist; that is why the levelling matters to the pose.
The firing-state write of 0x51b8a0 is the state 0 of `turretSetState`.

### Gunner target choice (0x51c630, `World::turretGunnerThink`; manual 0x51cc80, `World::turretManualThink`)

Dispatch in the turret think (0x51d2ca..0x51d328): the owner counts as a gunner only while the bottom entry of its state stack
(actor +0x8) is the turret state; otherwise the turret behaves as unmanned. AI turret without gunner: drop pitch. Automatic with
gunner: 0x51c630. Everything else: 0x51cc80 (gunner or none). A result of 0 from either makes the gunner give the turret up
(0x54b020); the gunner's own think then notices (0x54afd0) and becomes exposed.

Terms: E = the gunner's enemy (sentient +0x1c), replaced by H when flag 0x10 is set and H exists. H = turret +0x60, a threat the
gun has to answer: set by the first hit (0x54af30) and by rule 4 below. S = turret +0x10, the script target. I(x) = the gunner's
record of x (`SentientInfo`). "Clear" (0x51c260): gunner eye to x's eye (0x514f70), no hit with mask 0x801803 ignoring both, and
smoke visibility (0x48b090) at least 0.2. Near = 3D squared distance from the turret origin below 65536 (256 units). "Fresh" =
the last known time is younger than the suppression time and the last known position is within 64 units of x in the plane
(0x420f00 against 4096). Levelling = 0x51b8a0 with 1: state 0, wanted (0, 0), tracking rates; its result is the result of the
turn (0x51b610): 1 when both axes reached the wanted angle in this step (|delta| <= rate * 0.05 s), else 0.

1. Not arrived: the drop-pitch turn above, result 1.
2. No E: H is forgotten when I(H).ignoreUntil is not in the future; then every sentient of the enemy team (table {0, 2, 1, 0, 0}
   over the gunner's team, none for 0) gets ignoreUntil 0 (0x54e3f0). Go to step 6.
3. E exists: I(E).ignoreUntil = now + 2000: enemy selection leaves him out while the gun handles him, which keeps a gunner from
   losing the turret to a closer choice. When E has ignoreme or is out of maxRange (squared, turret origin), go to step 5 with no
   current record. When I(E) is visible and the sentient aim of 0x51c1a0 works (convergence as usual, firing): flag 0x10 cleared,
   ignoreUntil 0, result 1.
4. Only when the gunner's bottom state is at least 1 s old, otherwise go to step 5. F = the turret's forward (entity angles, without the gun's own
   rotation) has a non-negative dot product with the vector to E. E becomes the new H when all of these hold: H is empty, or H is
   not E and I(H).ignoreUntil is not in the future; I(E) is visible or E is not in front (F false); E is fresh; E is clear. Then
   a near E also gets ignoreUntil 0. If E did not become H and an H exists: H is dropped unless fresh and clear. If H is kept and
   is E (the gun cannot aim at him, the gunner can see him):
   - flag 0x10 clear and F true: level the gun (0x51ca98). Not there yet: a near E gets ignoreUntil 0, result 1.
   - otherwise, or once levelled: ignoreUntil 0, result 0: the gunner leaves the gun to fight. No turn happens in this frame on the
     flag 0x10 or not-in-front branch.
5. S is forgotten for this think when it is E's entity.
6. Suppression. When the engaged target (+0x14) is a sentient X: with X not ignored and I(X) younger than the suppression time, aim
   (0x51be80, firing) at I(X)'s last known x, y and z = the previous aim point height when flag 0x40 is set, else last known z + 32.
   That works: tracking turn, ignoreUntil 0, H cleared when it is X, result 1. It failed (outside the arcs): go on with step 7, record = I(X).
   X ignored or stale: I(X).lastKnown = 0 and go on. Not a sentient or nothing engaged: the record of step 3, if any, gets lastKnown 0.
7. S within maxRange of the turret: non-sentient: 0x51c1e0, result 1 when aimed. Sentient with a visible I(S): 0x51c1a0, result 1
   when aimed.
8. Idle (0x51b850) unless the current record is visible; level the gun; result 1.

Manual (0x51cc80). With a gunner: not arrived as in step 1. When H exists, or E is within maxRange of the turret and within 256 units of
the gunner himself (squared values, 0x51cd03..0x51cd38), the whole of 0x51c630 runs and its result counts. Otherwise flag 0x10 is
cleared and I(E).ignoreUntil = now + 2000, or without E 0x54e3f0. Then, with or without a gunner, S within maxRange: non-sentient 0x51c1e0, result 1 whatever
it returned; sentient 0x51c1a0 with convergence argument 0. Both pass flag 4 (`startfiring`) as "firing": without it they aim but
0x51bd40 holds state 0. Not aimed: with gunner and S level the gun, else idle. Result 1.

The convergence argument is only the fraction's time base in 0x51bef0 (the gate before it reads +0x54). With 0 the closing offset of
later frames divides by zero, gives no usable point, and the plain aim follows; the first offset shot still happens. The port takes
the plain aim directly. That last step is inferred from the x87 result, not from a run.

### Gunner pose step (0x549ba0, from 0x54ae93; `World::turretPoseStep`)

Without it the setturretanim blend node has no weighted leaf and the gunner shows the reference pose (T-pose).
- Aborts (exposed state, return 1): the turret model has no `tag_weapon` ("WARNING: aborting turret behavior since
  'tag_weapon' does not exist", turret released when owned, +0x2114 cleared); no setturretanim ("... no turret animation
  specified", 0x54b020); no `tag_aim` when the gunner is outside the animated height range ("... 'tag_aim' does not
  exist"). A node or height child without children is the error "anim '%s' has no children".
- Input: `tag_weapon` in the turret model's space with its bone controls (0x4725f0 / 0x4d7460: quaternion + origin), its yaw
  (0x420270 frame, 0x421920 `atan2(f.y, f.x)`), h = the gunner's link offset height (tagInfo +0x3c: the actor is linked to
  the turret by the state start 0x549960) minus the tag's height, weapon `animHorRotateInc` (+0x564).
- Children in the exe's order, which is the reverse of the .atr file (docs/spec/animtree.md "Child order"): the node's
  children are gunner heights (ascending delta height), theirs turret yaw steps.
- Probe (descendants zeroed at once, 0x4789a0 with 0): child i to weight 1 (blend 1, rate 1); f = count·0.5 − yaw / inc
  clamped to [0, count − 1] (the centre is half a step off the middle grandchild, as in the exe), grandchild trunc(f) to
  1 − frac, the next to frac (when not 0), weights < 0.001 → 0; the child's delta at its current time by goal weights
  (0x4785d0) gives z; stop at the first child with z ≥ h.
- Final weights (zeroed again; blend time 1 / (|weight − goal| · 20), 0 when equal, the weight read after the zeroing):
  the probed child's two grandchildren; 0 < i < count: child i = t = (h − z(i−1)) / (z(i) − z(i−1)), child i−1 = 1 − t
  and its two grandchildren; else the probed child = 1 and, once the gunner has arrived (turret flag 0x20, offsets 0),
  the pitch bound +0xa8: angle = acos of the dot of (2D dist, tag_weapon.z − tag_aim.z) and (2D dist, h' − tag_aim.z)
  normalized (h' = link z − last probed z; 90 when the dot < 0, 0 when > 1), i = 0: pitch − angle with flags
  0x200 / ~0x400, i = count: pitch + angle with 0x600. Inside the range +0xa8 moves back by 0.1 per step and 0x200 is
  cleared once it passes topArc (0x400 set) or bottomArc; not arrived clears 0x200.
- Pose: the node's delta (0x4785d0) turned by the tag yaw (0x423570) + tag_weapon, yaw = delta yaw (0x423900) + tag yaw,
  into the turret entity frame (0x424ad0 / 0x422770 / 0x424b70). First step (flag 0x20 clear): flag set, offsets gunner −
  pose at turret info +0x90 (origin) / +0x9c (angles, 0x423fd0); every step they slide (0x53b9a0 / 0x53ba60, 0.05 s,
  540°/s). Entity angles = the result, facing blocks 0x504950 / 0x5049a0. Unlinked turret: +0x264 = 1, +0x250 = xy
  difference, physics 0x501d00; linked turret: origin = pose (0x54ab68). Velocities +0x230 / +0x250 zeroed, return 0.
- Turret turn (0x51b610, `World::turretTurn`): with flags 0x200 and 0x100 the pitch turns at 360°/s; after the step, with 0x200,
  a pitch beyond +0xa8 (above it with 0x400, below without) becomes the bone-control drop e+0x78 = pitch − (+0xa8) (0x51b7a3;
  tag_aim / tag_aim_animated turn by pitch − drop, tag_flash by drop), otherwise 0x100 is cleared. e+0x78 is zeroed at the start of
  every turret think (0x51d279).
- Obstruction check (0x54a8bc..0x54ab4d, `World::turretObstruction`, unlinked turret only, after the move): the move bumped an
  entity (+0x318 ≠ 0x7ff), the state was set ≥ 1 s ago (+0x20), topArc ≤ pitch ≤ bottomArc, rightArc ≤ yaw ≤ leftArc and the
  slide offsets are 0. A bumped non-sentient (gentity +0x104 = 0; the world 0x7fe included): yaw < 0 → rightArc + 1, else
  leftArc − 1 ("WARNING: capping rightarc/leftarc of turret at (%.2f, %.2f, %.2f) to %.2f"); an arc crossing 0 is set to 0 and
  the gunner detaches ("WARNING: AI %d at (...) with turret angles (%.2f, %.2f) detaching from turret due to obstruction").
  A bumped sentient detaches at once. Detach = 0x54b020 + exposed (return 1).
- Start (0x549960): refuses any turret in use (+0x112), keeping the recorded turret; clears keepclaimednode /
  keepclaimednodeingoal and releases a claimed node (0x5191a0).
- Savegame version 4 stores +0x2118 / +0x211a and the turret's +0x90 / +0x9c / +0xa8 / e+0x78.
- A bumped player who is not of the gunner's enemy team: after giving the turret up the gunner notifies "trigger" with the player
  (0x54aafa..0x54ab45). Start also makes the enemy team selectable again (0x54e3f0), drops the path (0x503e10), and clears flag 0x10 and +0x60
  unless its argument, the state being left, is pain (6). The think takes over the gunner's own node when usable (0x54ae32..0x54ae51).
- Gunner on steep ground. VAs in the patch 1.3 SP executable. The pose only reaches the gunner through the actor physics: the xy
  difference is the desired delta (+0x250, 0x54a862..0x54a888), and the move block 0x5487c0 turns a delta into a velocity only when the
  ground probe found walkable ground (0x548110). With no ground, or a plane below 0.7 (0x5484aa, ground invalid), it runs the airborne
  branch 0x5480d0: velocity only, gravity on. The pose step zeroes +0x230 every frame (0x54aa2b), so such a gunner stays where he is and
  keeps animating from the pose while the gun turns. The branch at 0x54a84d tests the link parent (+0x1c8) of the turret, not of the gunner (ebx is loaded from the turret at 0x54a6cc,
  and is reloaded with the gunner only at 0x54a85e), so a gunner on an unlinked turret is never placed directly. A gunner taking a gun left at the drop
  pitch can be carried onto such ground: tag_weapon is up to 22 units further forward until the gun has
  levelled, and the pose moves back by that much afterwards (turret flag 0x20 and the offsets, "Gun aim with an AI gunner"). elalamein
  has two such guns (misc_turret at (-5439, -10725, 74) and (-5243, -9977, 54)). The physics rule is checked against the executable; whether
  the original's collision yields the same plane at those exact spots is not. Tested in test_actorslide.
- TODO(spec): 0x4e7150(+0x294, +0x298); the
  actor-turret link itself (the port computes the link height from the current origins); the pathToEnemy reset of 0x54ac80 with an
  enemy (0x502fc0 reads the node relation 0x517ed0, not loaded). The string at actor +0x21a0 is a debug label.

## Fire view shake (player on a turret)

Two effects shake the first-person view while the player fires a mounted turret. Neither reads a view-kick field of the turret
weapon: the shipped turret weapon files (mg42_bipod_*, 30cal_*, mg42_tank_*) define no gunKick / viewKick keys, so the fire
impulse of the player weapon is zero for them.

1. View jitter (cgame 0x4aee10, run before the view offsets and the screen shake in the per-frame view setup). The weapon keys
   `horizViewJitter` (def +0x57c) and `vertViewJitter` (def +0x580) are floats in degrees (0.5 / 0.5 in the shipped single-player turret
   weapons and the MP .30 cal files, 0.15 / 0.15 in the MP MG42 files). While the player is on a turret (ps eflags 0x300), the view-lock word ps+0x564 is 2 and `cl_paused` is 0, every
   rendered frame adds `crandom() * vertViewJitter` to the view pitch and then `crandom() * horizViewJitter` to the yaw
   (crandom = 2 * rand / 32768 - 1). The draws are fresh every frame and are not accumulated or decayed, so the view buzzes by up
   to +-0.5 degrees for as long as the turret keeps firing. The view-lock word is set to 1 by the turret idle think (0x51b2b0 and
   0x51b140) and to 2 by the fire function 0x51b250 right after the shot (0x51ada0), so it is 2 exactly in frames where the
   think fired. Implemented as `World::playerTurretFireJitter` (the lock word is `playerViewLocked_`) and
   `turretViewJitter` (src/game/viewweapon.cpp); iw2view adds the result next to the recoil view kick.
   TODO(spec): the value 2 of ps+0x564 is only read as "fired this think"; other writers (0x51b150, 0x51b45a) set 1 and 0 for
   getting on and off.
2. Screen shake (cgame 0x4bf5e0 / 0x4bf700). The fire event 0xaf also adds a shake of scale 0.05, 100 ms, radius 100 at the
   turret origin (`ViewShake`). With the eye (tag_player) about 50 units from the origin the peak is about 0.02 degrees, so
   it is nearly invisible; the jitter above is the visible part. Constants checked in the 1.3 executable: 18 / 16 / 10 degree
   gains, 8 pi / 15 pi / 12 pi rates, 600 ms time base.

## useby and freeing a turret

- `useby(user)` (0x4ef020) notifies "trigger" with the user, then runs the entity type's use function from the handler table
  (0x5a5740, 11 words per type): both turret types (handlers 20 and 21, words 220 and 231) use 0x51db50, the same function
  that puts the player on the gun. It has no test for a user already on the turret, so a player on the gun gets on again: the
  saved origin (+0x74) and stance (+0x68) are taken from where he is now. Port: the `useby` builtin calls
  `World::playerUseTurret` for the player (single player and the network server; not in a network client).
- G_FreeEntity (0x4d7c30) runs 0x51da40 for an entity with turret info (+0x10c, test at 0x4d7e60): a client user gets off
  through 0x51b3d0 (stance and saved origin + 1 back, as getting off with the use key), an actor user gives the turret up
  (0x54b020); then the info is freed. No other turret is touched, so a turret whose target entity is freed keeps the pointer.
  Port: `World::thinkPlayerTurret` does the client release when it finds its turret freed (no notify: the object is gone).
- toujane_ride.gsc:856..862 relies on both: when the player is on that MG (defend_mg42), the script uses it
  for him again, makes it unusable and deletes it, so the player is put down where he stands behind the gun.
- Test `tests/test_turretshotworld.cpp`.

## Getting off: the view

Getting off (0x51b3d0) puts the user back at the saved origin + 1 (0x4e8890) and then sets his view with
SetClientViewAngle (0x4e8940), passing the user's entity angles. The client think writes the entity angles after every
command as (0, view yaw, 0) (0x4e7dd9..0x4e7e0a), so the view comes back level, with the yaw it had on the gun and no
roll: a user who looked up or down the gun's arc does not keep that pitch. The 1.3 Linux dedicated server is the same
(0x810b9a4 -> 0x810a708, which also toggles the teleport bit of eFlags, -> 0x80f85d8; the entity angles at
0x80f6588..0x80f65aa). openiw2: `World::turretReleaseView` (the front end takes it as a view angle request; a network
client gets it as delta angles; a bot's own view follows). Tests `tests/test_turretads.cpp`,
`tests/test_mpturretlife.cpp`, `tests/test_mpturretsweep.cpp`.

## Not implemented (TODO)

- Projectile turret weapons (0x531a40 from the turret shot); no shipped `turret` class weapon is one.
- See the TODO(spec) markers above for the remaining open points.

## Hint strings (sethintstring 0x4f0ec0)

- Valid on `trigger_use`, `trigger_use_touch` (hint index byte entity +3) and actors (+0x2124); anything else errors
  "The setHintString command only works on trigger_use entities and actors.". A plain empty-string first argument clears the
  hint (index 0xff / -1); every other call builds the text with 0x4eb9b0 (`src/game/hintstring.h`, name "Hint String").
- Buffer (max 1024 bytes, "<name> is too long. Max length is 1024"): a localized reference (`&"KEY"`) is validated by 0x4eb800
  (only for references longer than one character: alphanumerics and `_`), separated from the text before it by 0x14. A plain
  value is introduced by 0x15 when it is the first argument or follows a localized one; plain values in a row are concatenated.
  0x14 / 0x15 / 0x16 inside plain text is the error "bad escape character (%i) present in string" (checked before the first
  letter, 0x4eb860). Plain text with letters warns (error with dvar `loc_warningsAsErrors`; both default 0) and with dvar
  `loc_warnings` gets the prefix "UNLOCALIZED: ". Bytes outside 0x1f..0x7f are copied as `.`.
- Entity arguments (iprintln / iprintlnbold, e.g. the connected message; MP builder 0x504700 in the patch 1.3 MP executable): a
  value of type entity (type 1) must be a player (class check 0x483490 == 0x15, otherwise a script error; the player-less
  case reports the message at 0x5bb5dc) and contributes its name followed by `^7` (format 0x5abf38, client name at +0x2784). That branch only
  runs the length check and the 0x15 introducer (0x5048c7) and then jumps straight to the byte copy (0x5049f1 / 0x5049fa): it
  skips the bad-escape check, the letter check with its warning (0x504905..0x504998) and the UNLOCALIZED prefix, so a player
  name never warns. The copy still replaces 0x14 / 0x15 / 0x16 with `.`. Only plain string values go through the letter
  check. `HintArg::entityName` marks such an argument; sethintstring (turrets) passes plain script values, an entity there is not a
  string and is not given this treatment.
- The letter warning is not a port defect on maps whose scripts pass a key name: `duhoc_assault_guns.gsc:102` sets each artillery gun
  trigger's hint to a localized string reference plus, as a second plain argument, the use-key name read from `getKeyBinding(getUseKey())`
  (default binding `F`), so the original prints the warning four times when duhoc_assault loads (four guns). The same pattern is
  `toujane_ride.gsc:982` and `downtown_sniper.gsc:303` (key names from `getKeyBinding`).
- The text goes into one of 32 configstrings (0x4cd + slot, 0x4f0da0): the first empty slot, or the slot already holding the
  same text; when all 32 differ the error "Too many different hintstring values. Max allowed is 32 different strings" is raised and
  the index stays -1. The table is shared with the weapons' useHintString / dropHintString that G_RegisterWeapon (0x522ba0)
  registers (def +0x574 / +0x578). OpenIW2 does not register weapons, so those slots are not counted; the original fits the shipped scripts' strings next to them, so the port, which holds fewer strings, never overflows where the original does not.
- Client reader 0x496e80 ("Hint String", from 0x4a9ac0): scans pieces delimited by 0x14 (localized follows) / 0x15 (plain follows)
  / 0x16, localizes the flagged ones (0x496dd0), enforces 1024 bytes and rewrites "&&<digit>" into 0x16 markers (a `&&0` is
  an error). `World::hintStringText` joins the pieces; TODO(spec): the &&N parameter substitution of 0x496e80 past 0x49704d
  and where plain pieces are localized are not decoded ("&&1" is replaced by the use key in the HUD as before).
- HINT_INHERIT (-1, only settable on trigger_use(_touch)): the cgame draw indexes the icon array at -1, which is the tracer
  material (0xf5b4a4), and shows the hint string when its index is >= 0. The shipped scripts never use it (the only `setcursorhint` call in the SP scripts is HINT_NONE; no SP script file mentions HINT_INHERIT), so it is not drawn here.
- Every hint name in the shipped scripts is accepted by the setcursorhint rule (case-insensitive HINT_NONE, HINT_ACTIVATE,
  HINT_HEALTH, HINT_FRIENDLY): only HINT_NONE occurs.
- A player on a vehicle: the crosshair (0x4bd000) reads the weapon byte of the entity at ps+0x568 (cg 0xf70e50; VEH_LinkPlayer stores
  the vehicle there, 0x511774); the vehicle setup writes it (0x50d8a3) as the weapon index of its turretWeapon.
- restoredefaultdroppitch (0x51cf10): tag poses are the dobj's (including the turret bone controls); the points are carried to the
  world by the full entity angles (e+0xe8) at the origin, not the yaw alone.
- Compass ping of a turret shot (0x4bb069): the user's centity byte +0x140 is "in the current snapshot" (0x4a4336).

## Screen shake time base

The shake (0x4bf540 elapsed time, 0x4bf700 sine phase T) reads the client time 0xf708dc, which advances every drawn frame. OpenIW2 therefore
evaluates ViewShake at the render time of each frame (`clientRenderTimeMs`: server time - 50 + interpolation fraction * 50), not at the 20 Hz
server time; the offset then changes smoothly between server steps (tested in test_recoil).

## Field of view on a turret

CG_CalcFov (0x4ae7b0) first computes the weapon's aim zoom and then, while the player's eFlags carry 0x300 (on a turret,
0xf70964), replaces the result by the constant 55 (0x592078). Mounting a turret while aiming therefore drops the aim zoom,
and every turret view uses 55. The aim fraction itself is untouched (PM_Weapon does not run on a turret) and resumes after
dismounting. openiw2: `game::viewFov` (src/game/viewweapon.h), used by iw2view in single-player and multiplayer; test
`tests/test_recoil.cpp`.

## Scope overlay on a turret

The scope overlay (0x4bcdd0, drawing through 0x4bca90) has only callers inside the crosshair draw 0x4bd760 (and its helpers
0x4bd000 / 0x4bd520). 0x4bd760 takes the hand-weapon path, which is the only one that reaches the overlay for a hand weapon,
only while eFlags (0xf70964) carry none of 0x300; on a turret it draws the turret reticle (0x4bcef0) instead. The aim fraction
is not reset (see above), so a sniper overlay disappears on mounting and comes back on dismounting while the player still aims.
openiw2: `game::scopeOverlayAlpha` (src/game/viewweapon.h), applied to every overlay-alpha use in iw2view (SP and MP);
test `tests/test_recoil.cpp`. TODO(spec): in a vehicle 0x4bd000 draws the overlay only for a value of 0xf7099c in 17..22,
not modelled.

## Multiplayer

VAs in the 1.3 Linux dedicated server. Every client can be on a map turret: the server keeps the turret use state per
client (the player-state fields that the SP game keeps for its single player). The positioning of a client behind the gun
(0x810aa50, which warns when `tag_weapon` is missing) reads the client of the turret's owner through the client array.

Turret shot (0x810a982): the attacker is the turret's user, or the world entity when nobody is on it. The bullet
(0x8120484 -> 0x811fe90, `Bullet_Fire_Extended`) takes the turret's weapon definition (rifleBullet, armorPiercing, damage,
range) and gets the turret entity itself as the inflictor. Event 0xaf (EV_FIRE_WEAPON_MG42) is sent on the turret. The
player damage (0x8101b40) takes the weapon from the inflictor's entity weapon (+200), so `CodeCallback_PlayerDamage`, the
death and the obituary name the turret weapon (for example `mg42_bipod_stand_mp`), not the gunner's weapon in hand, and
the means of death follows the turret weapon's rifleBullet (`MOD_RIFLE_BULLET` for the shipped MP turrets). The weapon
class settings (`scr_allow_*`) only control the menu weapons; they do not touch turrets.

Getting a client off its turret besides the use press (VAs in the 1.3 Linux dedicated server; the release itself is
0x810b9a4, the getting-off code above):
- The turret think (0x810bb0a) aims and fires only while the owner entity's turret byte (+0x162) is 1 and the owner's
  client is in session state playing (gclient +0x26a8, the field the `sessionstate` setter 0x80f7efc writes: 0 playing,
  1 dead, 2 spectator, 3 intermission); otherwise it releases the turret (0x810bb6e). A client put into another session
  state, spectator or intermission, is taken off the gun by the next think.
- ClientSpawn (0x80f910e) begins with a release: when the client's player state has pm_flags 0x800000 (the flag the
  end-of-frame update sets for a playing or dead client that does not follow another, docs/spec/mp-chat.md) and eFlags
  0x300, the turret named by viewLockEntity (ps +0x594) is released (0x80f9139..0x80f9172) before the spawn clears the
  client. `spawnIntermission` (`dm.gsc:485-508`, the same in the other gametypes) sets the session state intermission
  and calls `spawn`, so a gunner at the end of the map is off the gun before the intermission view starts; with movement
  type 5 he fires nothing (the PM_Weapon early-out for pm_type >= 4, docs/spec/net.md section 13).
The release clears the turret bits of eFlags and the view lock (above), so the client learns it from the next
snapshot. openiw2: `World::thinkPlayerTurret` releases a multiplayer user whose session state is not playing, and the MP
`spawn` method releases the client's turret first (the local player's and a network client's; the spawn place wins over
the place the release would put the player back to). The client's predicted turret fire
(`netgame::RemoteView::predictTurret`, docs/spec/net.md section 10 "Predicted turret fire") follows the PM_Weapon rule:
no predicted shot, and the predicted fire loop stops, while the player state's pm_type is 4 or more, and none while it
follows another client (a killcam of a killer on a turret copies his turret bits; the cgame predicts nothing then,
docs/spec/net.md section 10). Tests `tests/test_mpturretdamage.cpp` (a local and a network gunner at endMap),
`tests/test_mpturretview.cpp` (a network gunner holding attack at endMap, on a listen and a dedicated server; pm_type 5
and a followed state on the turret).

openiw2: the local player uses the turret code of the SP game; a non-local client (network client) uses the same use,
think and release with its own state (`MpClient::turretUse`) swapped in once per server frame (src/game/mpturret.cpp): a
use press (+activate or +usereload) on a usable turret mounts it, the server then holds the client where his posed turret
animation puts him (docs/spec/mp-players.md "The gunner's place"; 34 units behind the gun only without a body animation), aims the turret from the client's usercmd angles, fires with attack every fireTime, and releases it on a second
press, on death and on disconnect. While the client is on a turret, its usercmds move nothing and fire no hand weapon.
The turret is the inflictor of its bullets (`World::fireBullet`, `World::damageWeapon`). Test `tests/test_mpturretdamage.cpp`.
The per-client pass runs the turret think only for a client that is the turret's owner and has the turret bits; any other
kept use state is cleared, so the turret code never places or turns a client who is not behind the gun. The server's
movement takes the position the turret code gave a mounted (or just released) client as its own, without clearing the
player state (tests/test_mpnetcombat.cpp).

What the client learns (VAs in the 1.3 Linux dedicated server; player-state offsets are the wire offsets of net.md):
- Getting on (0x810c3de): viewLockMode (ps+0x590) is set to 1 and viewLockEntity (ps+0x594) to the turret's entity
  number; the eFlags (ps+0xa0) get 0x100 for a prone turret stance, 0x200 for crouch and 0x300 for stand. Each think
  sets viewLockMode back to 1 (0x810b8a3) and to 2 right after a shot (0x810b83f). Getting off (0x810ba83..0x810bac2)
  clears the 0x300 bits, viewLockMode to 0 and viewLockEntity to 1023.
- The turret's aim (pitch and yaw relative to its angles, after the arc clamp) is kept in the turret entity's angles2
  [0] and [1] (written by the turret code at 0x810b729..0x810b79d and 0x810c562..0x810c5d6), so it reaches every client.
- A shot (0x810a982, at 0x810aa3a) adds the event 0xaf (EV_FIRE_WEAPON_MG42) to the turret entity, its parm the gunner's
  entity number. The bullet's damage is the server's. The 1.3 MP client's fire event handler (VAs in the patch 1.3 MP
  executable, 0x4d7143..0x4d7197) takes an eType 9 entity as a turret, marks it as its own when the player state has a
  0x300 bit and viewLockEntity is that entity, and plays the muzzle flash (0x4d5c50) with that flag. openiw2: the
  server keeps a four-event ring per turret in the turret's entity state (eventSequence, events, eventParms); the
  front end runs each new 0xaf as the turret's shot without damage (`World::mpRemoteTurretFire`: flash bolted on
  tag_flash, view shake, fire countdown), and the fire loop / cooldown sounds
  follow. The shot function takes the world entity (number 1022) in place of
  a user that is the "none" entity (0x810a988..0x810a999), so the parm would be 1022 then; its only caller is the think of
  a gun with a client user (0x810b831, behind the test of the user's client pointer at 0x810b813), so every shot has a
  gunner. openiw2 sends 1022 for a shot without one (a script's).
- The own flag of the flash (0x4d7143..0x4d7197: not in third person, the player state has a 0x300 bit and
  viewLockEntity is the firing entity) picks the effect inside 0x4d5c50: the weapon info's viewFlashEffect (+0xc0) for the
  own turret, worldFlashEffect (+0xc4) for every other one, both bolted on the turret's `tag_flash`. Single player is the
  same (0x4b7892..0x4b78af, 0x4b6660; 0xf48e44 / 0xf48e48). The shown player state is the own one, or the followed
  client's in a spectator's follow view and in a killcam, so the gun of the client being watched flashes as the own.
  openiw2: `World::turretShownAsOwn`; the archived turret shot keeps both effect names and the gunner's client, and the
  network front end marks the followed client's turret (`World::mpSetRemoteFollowTurret`). Tests
  `tests/test_mpturretlife.cpp` (host: own gun, another client's gun), `tests/test_mpturretview.cpp` (network gunner
  and watcher), `tests/test_mpkillcam_turret.cpp` (host and network killcam), `tests/test_turretads.cpp` (single player),
  `tests/test_mpturretsweep.cpp` (a dedicated server shows the world effect).
- The bullet (0x810a9f4 -> 0x8120484 -> 0x811fe90): the attacker is the user, the weapon entity is the turret, and the
  time given to the antilag rewind (0x811fc76) is read from the game's time global 0x864c56c (0x810a9eb), not from a
  command. That global is the level time: the game's init stores its time argument there (0x8109101) and every server
  frame stores the frame's time, after keeping the old one as the previous time (0x810a149..0x810a156). The rewind
  moves the players only when the level time is more than one server frame (1000 / sv_fps ms) past the time it is given
  (0x811fca8..0x811fcca), so with the level time itself nothing is moved: a turret's bullet meets the players where they
  are. openiw2 rewinds only around a hand weapon's shot (`World::fireAntilagTime`); the turret's bullet runs in
  the turret think, outside that scope, which is the same. The bullet hit event (0xb6 / 0xb7, docs/spec/net.md section 13) gets the turret's entity
  number as its source entity (0x8120148). The cgame (0x4d7ae0 -> 0x4d7a50) plays the impact, then rolls
  `cg_tracerchance` for a tracer from the source entity's `tag_flash` (0x4d7930; the turret's, as the client poses it)
  unless the source is the own client in first person, which a turret never is: the gunner sees the tracers of his own
  gun too. openiw2: the server sends a turret's bullet hits with the turret's map entity number as the source
  (`MpState::BulletHit::turretMapIndex`), a network client plays them with the tracer from that turret
  (`World::mpRemoteBulletHit`) and traces nothing itself for another client's gun in a live view. Its own gun's shots are
  predicted (docs/spec/net.md section 10) and traced locally, so the server's hit events for the own gun are not played
  again; while following another client (a killcam's replay, where no hit events are sent, or a spectator's view) every
  gun's shot is traced locally and the turret hit events are skipped. Test `tests/test_mpturretview.cpp` (the gunner
  traces one bullet per flash and plays no hit event; the watcher traces none and plays the server's).
- The gun's own animation (VAs in the patch 1.3 MP executable). The cgame gives an eType 9 entity a tree of three
  nodes: a root, the weapon's idleAnim (def +0x18, node 1) and its fireAnim (def +0x20, node 2) (0x4cc350, called when
  the entity's model object is made, 0x4cdbd3..0x4cdbe5). Single player has no such tree (its turret pose callback
  0x4ab0d0 ends after the three bone controls).
  - The server's bit: the think of a gun with a client user clears eFlags 0x40 on the turret entity, counts the fire
    delay down by 50 and, when the delay has run out and the user holds attack, restarts the delay at fireTime, fires and
    sets 0x40 (the 1.3 Linux dedicated server 0x810b8ad..0x810b921). The think of a gun without a client clears it
    (0x810bedc..0x810bee8). So the bit is set exactly in the server frames that fired: every frame for the MG42 (fireTime
    50 ms), every second frame for the .30 cal (100 ms), whose bit alternates from snapshot to snapshot.
  - Which animation: in the pose callback of the turret (0x4cc3d0, after its three bone controls), node 1 (idle) when
    the shown player state has a 0x300 bit in eFlags and its view lock entity is this turret (0x4cc4d6..0x4cc4f7; no
    third-person test), otherwise node 2 (fire) when the entity's eFlags have 0x40 and node 1 when not
    (0x4cc4f9..0x4cc508). The own gun, and the followed client's gun in a spectator's view or a killcam, therefore never
    plays the fire animation.
  - How it is set (0x4cc509..0x4cc51e -> 0x48d3f0): root 0, goal weight 1, blend time 0.1 s, rate 1, no notify, restart
    flag 0. 0x48d3f0 is the MP build's copy of the knob set of docs/spec/xanim.md (0x478c40: the same calls in the same
    order, the knob clear 0x48d190, which matches 0x4789e0 but for the registers used, the node set 0x48d780, the
    restart 0x48dc20 only with the flag): the other child of
    the root goes to weight 0 over the knob's time, the set animation to 1 over 0.1 s. Without the restart flag the fire
    animation is not started again by a shot: it runs on while the bit stays set and starts at 0 only after its weight
    has dropped to 0 (a node that is no longer alive is released).
  - Its clock: each client frame steps the trees of all entities of the snapshot by the frame time in seconds (0x4cfbb0:
    two calls taken to be the time step and the weight update of docs/spec/xanim.md in that order, 0x48b100 and 0x48ac30,
    not compared in detail; the frame time 0x1513c2c is the client time minus the frame
    before's, 0 when it went back, 0x4cfe3f..0x4cfe5e). The animation therefore runs on the client's render clock, not
    in server frames.
  - The stock data: `standMG42gun_fire_foward` (the standing and crouching guns) loops, 5 frames at 30 frames a second
    (6 cycles a second); `proneMG42gun_fire_forward_medium` loops, 5 frames at 24; the idle animations have 2 frames and
    do not loop. The stock idle pose is the bind pose (within 0.001 units on every bone), so the tags the client draws
    are where the server's bind-pose tags are; the fire animation moves the gun body (`mg01`, `tag_aim_animated`,
    `tag_flash`) by about a quarter of a unit.
  - openiw2: `TurretState::firing` is the bit (set and cleared by `World::thinkPlayerTurret` and `World::thinkTurret`),
    sent as eFlags 0x40 of the turret's entity state; the killcam archive keeps it with the turret's aim, so a replay
    shows the gun as it was. `World::turretDrawPose` keeps the three-node tree per gun, steps it by the render time
    between two calls, sets the wanted animation (`World::turretDrawnFiring`) and returns the pose with the bone controls
    on it; iw2view draws every multiplayer turret with it. The server's own tags (bullet start, the eye, the gunner's
    place) stay on the bind pose with the controls. Tests `tests/test_mpturretanim.cpp` (the bit with the MG42's and the
    .30 cal's fire, cleared without attack and on a free gun; the weight over 0.1 s of render time, the rate, no restart
    per shot, nothing moving without render time, the way back to idle, the own gun idle while firing, the idle pose
    against the bind pose, no tree in single player), `tests/test_mpturretview.cpp` (the bit reaches the gunner's and a
    watcher's client; the watcher's gun wants the fire animation, the gunner's does not), `tests/test_mpkillcam_turret.cpp`
    (the replayed gun carries the bit of its frames, not the live one).
- The fire loop and its end are the server's (0x810b926, run every frame for a turret with a client user, 0x810bb61,
  and for one without a client, 0x810bed7): the entity state's loopSound (+0x84) is cleared, and while the fire
  countdown (turret info +0x28, fireTime · 3 after a shot) runs it is the turret's loopFireSound index (info byte
  +0x40) and the countdown drops by 50; when it ends and stopFireSound (+0x42) is set, loopSound is cleared again and
  the sound event 0xb3 with the stop sound's index goes on the turret (0x811f32e -> G_AddEvent). The four bytes
  +0x40..+0x43 are loopFireSound, loopFireSoundPlayer, stopFireSound, stopFireSoundPlayer (weapon def +0xb0..+0xbc,
  set at 0x810c826..0x810c902; the weapon field table entries at 0x8186c58..0x8186c7c); this function reads only the
  first and the third. Getting off (0x810b9a4) zeroes the countdown and loopSound without a stop sound. The cgame's
  0xb3 handler (VAs in the patch 1.3 MP executable, 0x4e18c3) plays the configstring sound of the event parameter at
  the entity; the cgame checks a snapshot's events when it becomes the next one of the drawn pair (docs/spec/net.md
  section 11, "Grenade bounces"), so the shots and the stop are paced by the client's clock.
  openiw2 had kept the client's own fire countdown, restarted by each arriving shot event, with the shots taken from
  the newest snapshot as it arrived: on a bursty path (a phone hotspot) a stretch of 150 ms without a snapshot ran
  the countdown out, the cooldown sound played and the loop stopped while attack was held, and the late shots then
  came at once (in 0.2.5 as well). Now the server sends the loop in loopSound and the stop as event 0xb3
  (`TurretState::stopSounds`), and the network client takes the shots, the stop sound and the loop from the newer
  snapshot of its drawn pair (`RemoteView::turretEvents`, `World::mpSetRemoteTurretSound`), only from a snapshot newer
  than the last one checked (the pair steps back with a clock reset); its world runs no fire countdown sound of its own.
  Which variant the gunner hears: in multiplayer the plain one, like everybody else. The server's fire sound function
  reads only the turret info bytes +0x40 (loopFireSound) and +0x42 (stopFireSound) (0x810b954, 0x810b979, 0x810b98f);
  the bytes +0x41 / +0x43 of the player variants are written at setup (0x810c88e, 0x810c902) and read nowhere in the
  turret code (0x810a708..0x810c910). The client plays the entity state's loopSound for every entity type alike, as
  the alias the configstring names (VAs in the patch 1.3 MP executable: 0x4cc230 -> 0x4c0600, no weapon lookup), and
  the stop sound as the event 0xb3 (0x4e18c3); the field table of the MP executable names def +0xb4 / +0xbc (0x5dbab4 /
  0x5dbacc) but no instruction reads those offsets from a def of the table 0x1728200, and the fire event's own-turret
  flag goes only to the muzzle flash. The player variants are single player's (0x51b320 with a client owner). openiw2
  had played loopFireSoundPlayer / stopFireSoundPlayer for the gunner this process shows (the host's own gun, a network
  client's own gun); now every multiplayer gun sounds with loopFireSound / stopFireSound at the gun (a positional
  channel with a distance range), for its gunner too. Tests: tests/test_mpturretview.cpp (for the gunner's and a
  watcher's front end: a stretch without snapshots while attack is held keeps the loop and plays no stop sound; the
  release plays the stop sound once and ends the loop; both hear loopFireSound / stopFireSound and never the player
  variants; an older snapshot and the newer one again replay nothing), tests/test_mpturretsound.cpp (the host's own gun
  and a bot's: the plain aliases at the turret).
  The ammo counter keeps the hand weapon: the server does not change ps.weapon on a turret (no write in 0x810a708..
  0x810c5f0). The single-player ammo ownerdraw (0x4a7987..0x4a7a1b) tests only its fade (0x4a7600) and the weapon, no
  turret bit; the MP HUD registers `hud_fade_ammodisplay` with 0 (docs/spec/mp-hud.md), so the counter of the hand weapon
  stays on screen on a turret. The MP executable's ammo ownerdraws are the readers of that dvar (0x166e050, read at
  0x4c3a24, 0x4c3b02, 0x4c40ad and 0x4c4209, each before a call of the fade 0x4c3800); none of them reads the player
  state's eFlags (0x1513ce4, whose readers are all elsewhere: the crosshair 0x4c9540, three small gate functions
  0x4ca2d0..0x4ca3a6, the turret pose 0x4cc405 / 0x4cc4d6, the view 0x4cee27..0x4cf75a and the view weapon 0x4d67cc).
  openiw2's ammo counter has no turret test either.
- The teleport bit: getting on does not touch bit 2 of the user's eFlags (0x810c3de..0x810c5f0 only sets and clears the
  0x300 bits); getting off does: the function that puts the user back at the saved origin toggles it (0x810a708, at
  0x810a76f..0x810a778; called by the release 0x810ba7e), so no client interpolates the user from the gun to that
  place. 0x810a708 is the server's general placement of a client (its other caller, 0x8100cde, is a console command that
  reads an origin and angles from its arguments). The client spawn takes a playing client with a 0x300 bit off its gun
  through the same release (0x80f9139..0x80f9172), keeps the bit (0x80f923f..0x80f9245) and toggles it itself
  (0x80f9352), so the spawn of a client on a gun leaves the bit as it was. openiw2 had toggled the bit only with a
  spawn; now `MpClient::teleports` counts the turret releases and the bit is the parity of spawns plus those
  (`mpTeleportBit`). Tests `tests/test_mpturretanim.cpp`, `tests/test_mpturretview.cpp` (the gunner's
  player state: unchanged by getting on, toggled by getting off).
- The hint: the use hint of a gun in reach and the drop hint of a client on a gun are weapon hints of the turret weapon
  (docs/spec/mp.md "Use search of every client"). The cursor hint draw shows them like any weapon hint: the weapon's
  hudIcon, twice as wide with wideListIcon (the stock guns set it), beside the localized hint string; it has no test of
  the turret bits (VAs in the patch 1.3 SP executable: 0x4a9960..0x4a9f20 never read the eFlags 0xf70964; in the patch
  1.3 MP executable 0x4c5a30..0x4c5f10 never read 0x1513ce4). openiw2 had drawn no hint at all while on a turret; now
  the drop hint is drawn (`cursorHintIcon`, tests/test_cursorhint.cpp; the hint itself: tests/test_mpturretsweep.cpp;
  the draw in iw2view is not covered by a test).
- The reticle: with a 0x300 bit and a view lock entity the MP crosshair function draws only the turret reticle (VAs in
  the patch 1.3 MP executable: 0x4c9500, the test at 0x4c9549..0x4c956a, -> 0x4c8da0): cg_drawTurretCrosshair on,
  cl_paused 0, the turret weapon's reticleCenter present and cg_crosshairAlpha at least 0.01; a square of
  reticleCenterSize virtual units centred on the screen, in the crosshair colour (0x4c8e1e -> 0x4c8d50: (0.25, 1,
  0.25) with pm_flags 0x100000, else white), alpha cg_crosshairAlpha. Single player is the same with its colour
  function (0x4bcef0, 0x4bcf7c -> 0x4bce70, which also has the enemy red; the vehicle weapon's reticle 0x4bd000 takes
  it too, 0x4bd07f). The fov with a turret bit is 55 times
  cg_fovScale (0x4cf294..0x4cf2b1). openiw2 had drawn the reticle white always; it now takes the crosshair colour
  (`crosshairRgb`, without the enemy red in multiplayer; tests/test_cursorhint.cpp). The draw itself (iw2view) is not
  covered by a test.
- The kill feed and the scoreboard: a turret kill's obituary names the turret weapon, so its row shows the gun's
  killIcon 2.8 line heights wide (wideKillIcon) and mirrored (flipKillIcon), and the kill counts for the gunner like
  any other (tests/test_mpturretdamage.cpp: the icon, its size and flip, the gunner's score and the victim's deaths).
- The player state to entity state copy (0x80dfe64) copies eFlags, and with any 0x300 bit set puts viewLockEntity in
  the entity's otherEntityNum: the other clients see who is on which turret.

The stock data (checked by `tests/test_mpturretsweep.cpp` on every gun of the fifteen stock maps in dm, tdm, sd, ctf and
hq, and `tests/test_mpturretlife.cpp`): only `mg42_bipod_stand_mp` and `30cal_stand_mp` are placed (classes
`misc_turret` and `misc_mg42`; none on mp_breakout, mp_harbor and mp_rhine; the game type's set through
`script_gameobjectname`). Every .30 cal carries map keys `toparc` / `bottomarc` 15 (its weapon file says 10); the MG42s
have 15 by map key or by their weapon file; no gun has side arc keys, so those are the weapon's: 45 for the MG42, 30 for
the .30 cal. fireTime is 0.05 s (MG42) and 0.1 s (.30 cal): one bullet per 50 ms server frame, or every second one;
playerSpread 0.5 (1 in `30cal_prone_mp`); damage 35. The weapon files name no fireSound, tracer or shell eject effect
and have no overheat keys. The duck and prone weapon files (`mg42_bipod_duck_mp`, `mg42_bipod_prone_mp`,
`30cal_prone_mp`) are used by no stock gun; a gun set up with one sets the turret bit 0x200 / 0x100 of its stance. For
each gun the sweep checks: not offered from in front, offered from behind with the weapon's use hint, the turret bits,
the saved origin, the drop hint, the user's place on the floor behind the gun, the eye at `tag_player` outside solid,
the view clamp at the four arcs, the rate of fire, the bullet's start and spread, the world flash, the release (origin,
view, free gun) and the turn back to the rest pitch. The eye-to-muzzle line may cross the sill the gun stands on
(mp_farmhouse); the bullets start beyond it. The life of a mount: of two clients that press use in one frame one gets
the gun; a gunner that is killed, moved to the spectators or leaves the server frees it at the next think, the fire
countdown stops and the gun turns back to rest; a fast restart frees it.

openiw2 sends these fields from the per-client turret state (for a dedicated server's client 0, whose player state is
the World's own, from the World's player fields). The network front end (src/netgame/remoteview.cpp) maps
viewLockEntity to its copy of the map turret and calls `World::mpSetRemoteTurret`: the local turret view, eye, HUD,
view clamp (the arcs as when getting on) and jitter follow, the hand weapon is hidden, and the client World runs no
turret think of its own, and none for its copies of the other turrets: every copy is aimed by angles2 of its entity state
alone (`World::thinkTurret` returns in a network client's world; before, the copy of a gun another client was on counted
as unmanned and was turned towards the drop pitch and yaw 0 after each snapshot, so that client's hands were drawn up to
12 units off the grips; `tests/test_mpgunner.cpp`). The prediction runs no command while the eFlags have a 0x300 bit (the server holds the
player behind the gun), and iw2view keeps sending its commands on the turret (angles and buttons only). A client on a
dedicated server whose MP client is 0 runs its use through the World's player use with its usercmd. Test
`tests/test_mpturretview.cpp` (listen and dedicated, UDP).
TODO(spec): the client's own movement code for the 0x300 bits (it is not read; openiw2 skips the move). The third-person
animation and pose of a client on a turret are in docs/spec/mp-players.md ("The gunner's place"). The SP turret shot still uses the
shooter's own weapon definition for the bullet type (the same Bullet_Fire_Extended arguments are expected but were not compared).
The first-person camera impulses use the same client time: the landing stamp (0x4babdb) and the dip curve (0x4ae62f), the
step offset (0x4baca5, 0x4addb1) and the damage kick (0x4ba2a7, 0x4ae3ce). OpenIW2 stamps and evaluates all three at
`clientRenderTimeMs`, so the landing dip moves every drawn frame instead of in 50 ms steps (tested in test_viewimpulses).

The same holds for everything else the client draws: HUD fades and hudelem timers (0x4a9bd0, 0x4c1f30), fog transitions
(0x4a5770), the screen fade (0x4bda70), shellshock kick and sound (0x4b24a0) and the refdef time the renderer uses for water and
shader time (stored from cg.time at 0x4afc99). iw2view reads all of them through one render clock (`cgNowMs`); the server
time stays only for simulation input, cache keys and debug output, each marked on its line (checked by test_renderclock).
