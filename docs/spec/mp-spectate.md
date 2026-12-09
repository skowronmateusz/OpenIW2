# Multiplayer spectating, death view and intermission

How a client that is not playing sees the game: the free spectator camera, following another client, the dead view
before a respawn and the intermission camera at the end of a map. Evidence: VAs in the 1.3 Linux dedicated server
(server side), VAs in the patch 1.3 MP executable (client side and the shared movement code) and the shipped scripts
(`maps/mp/gametypes/*.gsc`). Implementation: `src/game/mpspectate.cpp`, `src/game/pmove.cpp` (`spectatorMove`),
`src/netgame/netmove.cpp`, iw2view, iw2server. Tests: `tests/test_mpspectate.cpp`.

## Session state and movement type

The script field `sessionstate` (docs/spec/mp.md "Client fields") is stored as a number: playing 0, dead 1,
spectator 2, intermission 3. The server gives the client's player state the MP movement type by it: playing 0
(1 while linked), spectator 4, intermission 5, dead 6 (7 while linked). The server's death path sets the type: 7 when the client was at type 1 (linked to an entity), else 6
(0x8101934..0x8101950). These are MP numbers: the SP pmove of this port
uses 4 / 5 for its dead types, so the MP code keeps its own mapping (`mpClientPmType`) and the spectator move is a
separate path of the movement code.

## allowSpectateTeam (0x80fdbe0)

`self allowSpectateTeam(team, allow)` works on a client entity only ("entity %i is not a player", "not an entity").
Each client has a mask of disallowed targets: `none` bit 1, `axis` bit 2, `allies` bit 4, `freelook` bit 0x10. Allowing
clears the bit, disallowing sets it; any other team string is the script error
`team must be "axis", "allies", "none", or "freelook"`. The mask starts empty (everything allowed). A team is allowed
when its bit, at the position of the team number (0 none, 1 axis, 2 allies), is clear; free look is bit 4.
`_spectating.gsc:48-86` sets the mask from `scr_spectatefree` and `scr_spectateenemy` for the team gametypes (own
team always, the enemy only with `scr_spectateenemy`, free look only with `scr_spectatefree`, never `none`); DM does not
call it, so DM spectators may watch anyone and fly freely.

## Spectator think (0x80f4eb2)

Every command of a client in session state spectator:
- The current and previous buttons are kept and the presses accumulated.
- When the script has not forced a target (`spectatorclient` below 0), free look is allowed, the client follows
  someone and button 4 changed since the previous command, the client stops following (below).
- An attack press (button 1) cycles to the next target; otherwise a press of button 0x1000 cycles to the previous
  one.
- While not following (pm_flags 0x400000 clear) the client moves itself: movement type 4, speed 400 with free look
  allowed, else 0 (it cannot move), clip mask 0x800811, and the normal movement code runs.

## Follow cycle (0x80ff4ac)

Only for a client in session state spectator whose `spectatorclient` is below 0. The direction must be 1 or -1 (else
the error `Cmd_FollowCycle_f: bad dir %i`). From the current target (0 when there is none) the client number steps by the
direction, wrapping at the number of client slots, until a client is found whose archived player state exists and whose
team is allowed; that client becomes the target. Back at the start without a match nothing changes. TODO(spec): the
archive test (0x809a0b6); this port accepts an active client that is playing, never the spectator itself.

## Stop following (0x80ff252)

`spectatorclient` and the target become -1. When the client was following, it is placed at the target's eye (the
server's view origin function 0x80f8916, called at 0x80ff2a2: with a 0x300 bit in eFlags the `tag_player` of the turret
named by viewLockEntity, 0x80f892b..0x80f896d, else the origin raised by the view height, 0x80f89b9) moved
40 units back along the view direction and 10 units up along the view's up vector, with an 8-unit box traced from the
eye with mask 0x810011 (the trace end is used); its view gets the target's view angles with the pitch 15 degrees
lower; the velocity and the following flags are cleared.

## End of frame (0x80f6916)

For a spectator:
- A `spectatorclient` set by the script (killcam, `_killcam.gsc`) is followed at the archive time
  (src/game/mpkillcam.cpp); the free follow state is left untouched meanwhile.
- Without a target and without free look the client cycles to the next target by itself.
- While following, the target's player state replaces the client's (pm_flags 0x400000 set). A target that is no longer
  valid ends the following (stop following above).
Clients following a client stop when it dies (0x810175a) or disconnects (0x80f94ce).

## Controls of a spectator

What the client sends and what each side does with it (implemented from the spectator think and the end of frame above;
tests: `tests/test_mpspectate_follow.cpp`).
- **Look.** A spectator turns its view with the mouse like a player: the command's angles are the view, and the server keeps
  them (`delta_angles` of the last spawn added, docs/spec/net.md section 10 "View angles"). Only the intermission (movement
  type 5) ignores the input. A client must not treat a spectator as dead: its health is 0 in the player state it is sent
  (observed on the port's server), and the dead camera (a third-person orbit behind the body of the death, view angles held)
  belongs to the dead movement types 6 / 7 only. iw2view decides it from the server's movement type and the follow bit
  (`netgame::netViewDead`); before, a network spectator's mouse did nothing.
- **Fly.** Movement type 4 as below: the move keys fly along the view, the lean keys (0x40 / 0x80 buttons) go down / up. The
  speed is the player state's `speed` (+80 on the wire): 400 with free look allowed by `allowSpectateTeam`, else 0, which the
  server sends and the client's prediction reads. TODO(spec): `player_spectateSpeedScale` is the dvar default 2 on the server
  and in a network client's prediction.
- **Follow.** An attack press (button 1) steps to the next target, an aim press (button 0x1000) to the previous one, the
  button 4 changing state stops the following (free look allowed). The press is read from the buttons of the commands the server ran
  in the frame, against those of the frame before.
  TODO(spec): the original's own keys for the aim button on the spectator.
- **While following** the spectator does not move itself (the think above moves it only while pm_flags 0x400000 is clear);
  its commands still carry the buttons. Stopping puts it at the target's eye as above and turns its view to the target's
  angles, pitch 15 lower: for a network client by a change of its `delta_angles`, as `setPlayerAngles` does.

### Following over the network

The end of frame copies the target's player state over the spectator's (0x80f6916, above). A network spectator is shown that
copy: its snapshot's player state is the followed client's, with the movement type 0, pm_flags 0x400000 (the follow bit), the
target's client number, health, weapon, view and view state, exactly the state a killcam sends (docs/spec/mp-hud.md "The
recorded view state") but of the frame being sent, with no archive time, so its `frameDeltaTime` is 0
(docs/spec/mp-hud.md "How the client knows it is in a killcam"). The entities and events of the snapshot stay the live
world's. The client then draws the target's view, the "following" lines (`CGAME_FOLLOWING` and the name, below) and no view
weapon of its own, and runs no prediction of its own player. Evidence: the same player-state copy as the killcam, which the
client already draws; the cycling itself is the server's, so the client only has to show the state it is sent. Before this, a
network spectator's follow cycle ran on the server but its snapshots stayed its own, so nothing seemed to change.

The followed client's own body is in the snapshot (the world is live), but the view is its eye, so the client does not draw that
body, as it does not draw its own: the entity whose client number is the player state's is skipped (`RemoteView::players`; the
killcam's entity list lacks the followed client already). Test `mpspectate_follow_e2e`.

## Spectator movement (MP pmove, movement type 4)

The movement dispatch (0x51aac1, jump table 0x51af54) sends type 4 to 0x515e60:
- friction (0x515490): no ground friction (the spectator is never on the ground); type 4 adds a drop of
  speed x frametime x 5; below speed 1 the velocity stops;
- command scale (0x5158e0) of forward and right only: the ps speed x the larger absolute move / (127 x length), x 0.4
  while aiming or leaning, and for type 4 x `player_spectateSpeedScale` (default 2, range 0..20, registered at 0x513a16;
  the same factor in the 3-D scale 0x515810);
- the wish is forward x f + right x r along the full view axes times that scale; with a speed above 0 the up (0x80) and
  down (0x40) buttons add a vertical part with the scale of a full up command. TODO(spec): the exact vertical term
  (0x515f20..0x515f4b);
- accelerate with 8, then the slide move with collision and no gravity (0x530ac0).
So a free spectator flies at 800 units/s by default and stops quickly when the keys are released.

## Client side (0x4cbca0, 0x4cba90)

- pm_type 4: the 2D pass skips three draws that the other types make (0x4c9500, 0x4ca8d0, 0x542740). TODO(spec): which
  HUD parts these are; the crosshair names of everyone are shown (docs/spec/mp-hud.md).
- The client also registers the console commands `follow`, `follownext` and `followprev` (0x4c1d35, 0x4c1e21,
  0x4c1e70). TODO(spec): their server side; not implemented here (attack / 0x1000 presses cycle).
- Following (pm_flags 0x400000), while the scoreboard is hidden: the localized `CGAME_FOLLOWING` at y 40 and the
  target's name at y 65, centred (code 7, TOP; docs/spec/screen-placement.md), scale 1/3, shadowed, white (the colour 0x59d038 is
  1 1 1 1). Not drawn while the killcam shows either (the flag 0x151ad94, which a live follow never sets:
  docs/spec/mp-hud.md "How the client knows it is in a killcam"). The followed client's body is not drawn: its view is the camera.
- pm_type 5: only the scoreboard (docs/spec/mp-scoreboard.md).
- View weapon: the MP view weapon function (VAs in the patch 1.3 MP executable 0x4d6390) returns at once for pm_type 4
  and 5 (0x4d6399..0x4d63ad), so a spectator or a client in intermission sees no gun even though its player state
  still carries a weapon. Only then come the other tests (a flag at 0x1513c40, cg_drawGun, the turret eFlags 0x300).
  Implemented: iw2view's network client hides the view weapon by the server's pm_type
  (`netgame::RemoteView::viewWeaponHidden`).

### The view of a turret user

VAs in the patch 1.3 MP executable. The view calculation (0x4cf98a..0x4cfb5a) starts from the cgame's player state: the
view origin (0x1516608) is the state's origin (ps +0x14) and the view angles its view angles (ps +0xe8). Then it calls
0x4cf5a0 (at 0x4cfb19), and after that the first-person offsets (0x4cee10; 0x4ce890 instead when the third-person
flag 0x1513c40 is set).
- 0x4cf5a0 does nothing unless the state's eFlags (ps +0xa0) have a 0x300 bit. With one, it takes the client entity
  named by the state's viewLockEntity (ps +0x594), and when that entity has a model object, writes the world place of
  its `tag_player` into the view origin (0x4cce70: the tag through the entity's drawn origin and angles, +0x1ec and
  +0x1f8); without the tag it reports "Turret has no bone: tag_player" and the origin stays. With viewLockMode 2 (the
  frame after a shot) and first person it adds a random pitch and yaw from the turret weapon's definition to the view
  angles (the fire jitter of docs/spec/turrets.md).
- The first-person offsets function returns at once with a 0x300 bit (0x4cee27..0x4cee2f), so on a turret nothing of it
  is applied: not the view height (the add of ps +0xf8 at 0x4cef2d), not the bob.
That player state (0x1513c44) is the one the snapshots fill: the interpolation used for a followed state copies the
snapshot's whole (0x4de7e1 in 0x4de7c0), as the prediction does before it runs the commands (0x4debfa in 0x4deae0).
So a state copied from another client on the server, a followed one or a killcam's, gives the same view: the eye of whoever is on the
gun is the gun's `tag_player`, not the place of his body raised by the view height. The body stands behind and below
that point (docs/spec/mp-players.md "The gunner's place").

openiw2: `World::mpTurretEye` (tag_player of a turret at a given aim); the own turret view used it already. The killcam
and the network follow view (`World::mpKillcamViewOrigin`, used by iw2view's killcam camera) and the local follow view
(`World::mpClientView`) now take it for a followed turret user, and leave the bob out. Before, they put the camera at the
followed body's origin plus its view height. Measured with a bot sweeping each of the 30 usable guns of the shipped maps,
that was up to 16 units above the gun's `tag_player` (by the height of the floor below the gun) and 6 to 7 beside it,
and up to 25 above and 29 beside it for a gunner hanging in the air (docs/spec/mp-players.md "Ladder and mantle move types"): the
killcam of a kill from a machine gun looked down on the gun, as if the gunner stood higher than the gun. The gun is aimed by the shown view (next section). Test: `tests/test_mpkillcam_turret.cpp` (the view origin of the host's and the
network client's killcam of a gunner is the turret's tag_player at the aim it had then; a walk past the gun keeps the eye).

### The gun, the jitter and the shake in that view

VAs in the patch 1.3 MP executable.
- **The gun.** The pose of a turret entity (0x4cc3d0) sets three bone controls of its model. For the turret the cgame's
  player state is locked to (eFlags 0x300 bit and viewLockEntity equal to the entity's number, 0x4cc405..0x4cc415) the
  pitch and the yaw are this frame's view angles (0x1516648, 0x151664c) minus the entity's drawn angles (+0x1f8, +0x1fc;
  0x4cc417..0x4cc440, the angle difference 0x429b70). For every other turret they are the entity state's angles2
  (+0x158, +0x15c; 0x4cc445..0x4cc46f): the call that would interpolate them (0x429b00) gets the same value as both
  ends, so an unlocked turret is drawn at what its entity state holds. TODO(spec): [stays: the writers of the client
  entity's state +0x158 are not read] whether that state changes only with a snapshot, i.e. whether an unlocked turret
  turns in steps; iw2view smooths a live unlocked turret between two server frames and draws the turrets of an
  archived frame at that frame's aim. The player state is the followed one in a follow view and
  a killcam, so there too the gun is aimed by the view of the rendered frame: gun and camera turn as one, and the
  barrel keeps its place in the picture however far apart the snapshots are.
- **The order.** 0x4cf5a0 reads `tag_player` (which poses the turret with the view angles as they are then) and only
  afterwards adds the fire jitter to the view angles (0x4cf620..0x4cf676: viewLockMode 2, not third person; a random
  pitch of up to the weapon's vertViewJitter, a random yaw of up to horizViewJitter, fresh in every rendered frame).
  The server sets viewLockMode to 1 in every think of a used turret and to 2 in a think that fired
  (docs/spec/turrets.md), and a followed or archived player state carries that value as it was. So the view jitters
  against the gun on the frames of the shots and on no other.
- **No hand weapon kick.** The view kick of the hand weapon is added inside the first-person offsets function
  (0x4ceebf..0x4cef21), which a turret user's view skips whole (0x4cee27).
- **The screen shake.** A turret's fire event (EV_FIRE_WEAPON_MG42) starts a shake of scale 0.05, 100 ms, radius 100
  at the turret (0x4e1298..0x4e12a6 into 0x4cb210). The shakes are applied after the offsets, in every view
  (0x4cb330 at 0x4cfb33): each of the four slots is weighed by its age on the cgame's time and by the distance of the
  view origin, the turret's `tag_player` here, from its place (0x4cb170). In a killcam the events are those of the
  shown frames (docs/spec/mp-hud.md "Turrets in the killcam"), so the picture shakes with the shown shots only.

openiw2: `World::mpTurretViewAt` gives the view of a turret user for a rendered frame from the view angles: the aim
(view angles minus the turret's angles), the view origin (`tag_player` at that aim), and whether the view jitters
(viewLockMode 2) with the weapon's two jitter angles; `mpKillcamTurretView` for a killcam or follow view,
`mpClientTurretView` for a client of the host's world. iw2view's killcam camera and its follow camera take the origin
from it, draw that turret at its aim (as the own turret is drawn at the own view's), add the jitter while it says so, add
the screen shake evaluated at that origin on the client render time, and leave the hand weapon's view kick out.
The view angles the followed gun is aimed by and the aim its archived entity state holds differ by what the gunner
turned in about a server frame (the turret think takes the angles of the command before; at most 1.2° for a bot
sweeping its arcs in the window test), so the replayed muzzle flash stays on the drawn barrel. The host's follow view
of a live client (not a killcam) interpolates that client's view between server frames (next section).

### Interpolation of the followed view

VAs in the patch 1.3 MP executable. Before the view is built, the cgame's player state is made (0x4deae0). With demo
playback (0x14ee088) or a snapshot whose pm_flags (ps +0xc) have 0x400000 (following) it does not predict: it calls
0x4de7c0 with 0 as argument (0x4def02). That function copies the newer snapshot's whole player state, and when the next
snapshot is later than the current one (+0x8 compared, 0x4de80f), interpolates on the cgame's frame fraction (0x1513c28):
the bob cycle with its wrap at 256, the origin (lerped per axis), and, while the argument is 0, the view angles through
the angle lerp 0x429b00 (the shorter way round). So a followed player (and a killcam) moves on every rendered frame,
not in steps of a server frame. No check of the followed client or of the teleport bit is in that path; the two
snapshots are those the interpolation of the entities also uses.

The full list of what 0x4de7c0 moves between the two snapshots (player state offsets; the rest is the newer one's):
- bob cycle (+0x8): the newer value gets 256 added when it is below the older one (0x4de82a), the difference times the
  fraction goes through the float-to-int helper 0x57f114, which truncates, and is added to the older value (0x4de84d);
- aim spread scale (+0x5d4, 0x4de852);
- origin (+0x14) and velocity (+0x20), per axis in one loop (0x4de8a3..0x4de902), the view angles (+0xe8) in the same
  loop through 0x429b00;
- current view height (+0xf8, 0x4de904), lean fraction (+0x4c, 0x4de920), aim fraction (+0xdc, 0x4de933).
The view built from that state then gets the first-person offsets as the own player's does. The routine is 0x4cee10,
called at 0x4cfb2e when the view is not third person; it returns at once for movement type 5 (the newest snapshot's
ps+4, 0x4cee1b) and for a turret user (eFlags ps+0xa0 with 0x300, 0x4cee2c). Its last steps, after the bob and the
landing dip (0x4cf01f..0x4cf132), are the step offset (0x4cec30, which lowers the view origin's z), the lean offset of the lean fraction
ps+0x4c along the view yaw (0x151664c; call 0x44b380 at 0x4cf15a with roll factor 16 and distance 20, writing the
view origin 0x1516608) and the floor of the eye: z not below the origin z + 8 (the constant at 0x5c40bc,
0x4cf15f..0x4cf187).

The landing dip and the step offset come from the events of the drawn player state. The cgame handles every new event
of its player state as the own client's (CG_EntityEvent with the entity being ps clientNum), and for a followed state
clientNum is the followed client:
- a heavy landing 0x5d..0x73 sets the dip to minus the event parameter, which is the dip pmove computed, and its start
  to cg.time (0x4e0c43..0x4e0c57, then 0x4e0d25..0x4e0d37);
- a landing with fall damage 0x74..0x8a takes the fall height between the fall damage heights at the parameter's
  percent, turns it into a dip as pmove does (above 12 units, capped at 24; 0x4e0cbc..0x4e0d1f), and sets it when it is
  above 0;
- the step event 0x8f (0x4e0e28; not in demo playback or with two client dvars set) sets the step change to what is
  left of the previous one times 0.9 plus parameter - 0x80, clamped to -16..24 (0x4e0ec0, 0x4e0eeb), and its start to
  cg.time; 0x4cec30 lowers the view by (100 - elapsed) * change / 100 for 100 ms.
These are the same rules as for the own player (docs/spec/pmove.md, `game::ViewImpulses`). The follower's copy of the
player state (0x80f6916) is the whole state, so its event ring holds the followed client's step and landing events with
their parameters.

A drawn view that interpolates needs a followed state that changes between the two snapshots. The 1.3 server sends at
most one snapshot per game frame, so every snapshot of a follower carries the state of a new frame. openiw2's server
can send snapshots between the frames (docs/spec/net.md section 10 "Snapshot rate"), but the followed state it copies
for a follower was that of the frame (a bot moves only in the frame), so with three snapshots per frame two pairs of
them carried the same state: the view stood for two snapshot intervals and covered the whole frame in the third, a
20 Hz stutter. Giving a follower one snapshot per frame would end that, but its snapshot rate would then change at
every start and end of a follow, and the clock with it (the time delta rule puts the client one interval behind the
newest snapshot: it stood for about 30 ms at a start and leapt 43 ms at an end). The 1.3 server's rate does not change
there, and neither does its client's clock. So a follower keeps its snapshots between the frames, and each carries the
followed client's record on the way from the frame before to the last frame by the part of the frame that has passed,
as the other players' places in those snapshots are (docs/spec/net.md section 10 "Snapshot rate").

openiw2:
- Host (listen server): `World::mpRecordClientViews` keeps every client's view (mpClientView) at the end of the last two
  server frames; `World::mpClientViewLerp` gives it for a rendered frame on the render fraction (origin lerped, angles the
  shorter way). iw2view's follow camera uses it, and the followed gunner's turret view (`mpClientTurretView`) is computed
  from those interpolated angles, so the gun stays rigid with the camera.
- Network client: `netgame::RemoteView::followView` lerps the followed player state of the two snapshots around the
  drawn time (origin, view height, angles the shorter way), for the follow view and the killcam; the rest of the list
  above goes through `game::lerpMpViewState` (bob cycle truncated, velocity, view height, lean, aim fraction, aim
  spread), and iw2view's follow and killcam camera adds the bob, the landing dip and step offset of the state's ring
  (`game::FollowViewImpulses`), then `game::followViewLean` (lean offset and eye floor).
- Host's own follow: the same offsets from the followed client's record of the last two frames
  (`World::mpClientViewStateLerp`: the view state lerped on the render fraction, the newer frame's player state ring);
  its own spectator state adds none.
- Server: every client keeps a ring of its player state's events with their parameters (`MpClient::psEvents`: the
  movement events of pmove, steps and stance changes included, and its weapon events), archived as
  `ArchivedClient::psRing` and written into a follower's (and a killcam's) copy of the player state. A live follower's
  snapshot between two frames carries `World::mpFollowRecordAt` (the last two frames' records, lerped).
- openiw2 choice, not read in the original: both snap to the newer state instead of interpolating across a respawn (the
  spawn count / the teleport bit 2 of eFlags toggled) or, on the network client, a change of followed client (ps
  clientNum, +204); on the host a change of target needs nothing, each client's own two views are lerped.
Tests: `tests/test_mpfollowsmooth.cpp` (ctest `mpfollowsmooth_e2e`: a network spectator asking for 60 snapshots a second
follows a walking bot and a walking network client; its drawn view, sampled every 2.5 ms of real time, moves in every
render frame and by even steps, and it keeps three snapshots per frame; the listen host's own follow view of the same
two moves in every render frame as well; the drawn time runs with the real time through the follow's start and end;
the walker's landings with their dips reach the network follower's player state and the host's follow view state, and
so do his bob and lean), `tests/iw2view_followcam.sh` (ctest `iw2viewfollowcam_e2e`: the final drawn camera of a
network follow, of a network killcam and of the host's follow moves in at least 97 % of the rendered frames while the
followed player moves, and the followed bob moves the camera in the network and the host follow),
`tests/test_mpkillcam_lerp.cpp` (the truncated bob cycle, the aim spread, the lean offset and eye floor, the step and
landing offsets of a followed ring), `tests/test_mpspectate.cpp` (between two server frames: equal steps, yaw across ±180 the short way, the newer view
across a respawn), `tests/test_clienttime.cpp` (network lerp, target switch, respawn), `tests/iw2view_followsmooth.sh`
(ctest `iw2viewfollowsmooth_e2e`: the host's follow camera of a bot sweeping an MG42 moves in every rendered frame within
a server frame, and the gun turns with it).

What was wrong before: in the host's killcam the followed gun was drawn turning, within every server frame, from where
the live gun had pointed before the last server frame to where the archived gun pointed in the shown frame, because the
front end's smoothing of the turrets (its record of each turret's aim before the last server frame) was not set aside
with the rest of the live interpolation state. With the live gunner still on the gun and looking elsewhere than in the
shown frame, the barrel jumped back and forth across the picture twenty times a second for the whole killcam, firing or
not. The camera, at `tag_player` of the gun at the archived aim interpolated between two frames, and the gun, drawn at
another aim, also moved against each other. The screen shake was evaluated at the spectator's own place and then
overwritten by the killcam camera, and the jitter was not applied to a followed view at all, so the shots themselves
did not shake the killcam.
Tests: `tests/test_mpkillcam_turret.cpp` (killcam Z: the gunner turns the gun without firing, then fires; in every
rendered sample the aim is the view's and the view origin the gun's `tag_player` at it, the aim advances evenly between
server frames, no shake starts and the jitter is off while the shown gunner does not fire, one shake per shown shot
and the jitter on the frames of the shots; the same for the network client's killcam; the gunner's own snapshots carry
viewLockMode 2 only in frames its turret fired) and `tests/iw2view_killcamturret.sh` (ctest `iw2viewkillcamturret_e2e`:
the drawn gun against the final camera of every rendered killcam frame in the game window).

## Dead view

A client in session state dead (`dm.gsc:321`) keeps its body where it died (`cloneplayer`: a corpse entity, entity type 2,
built at 0x52cd00). The MP client does not use the single-player dead view (pitch -15, roll 40): every frame 0x4cfcb0 sets
the third-person flag when `cg_thirdPerson` is set or the movement type is a dead one (6 or more), and the view then goes
through the third-person offset (0x4ce890, chosen at 0x4cfb1e) instead of the first-person one. That offset:

- adds the view height to the view origin (the eye); while dead, the yaw of both the focus and the view becomes the
  player state's dead yaw (an int, facing the killer, docs/spec/mp.md);
- the focus angles are the view angles with the pitch limited to 45; the focus point lies 512 units along them;
- the camera starts 8 units above the eye, the view pitch is halved, and the camera moves back by `cg_thirdPersonRange`
  (default 120) along the view's forward vector, turned by `cg_thirdPersonAngle` (default 0) towards the right vector;
- a box trace (-4..4, mask 0x811, skipping the own client) from the eye to that point; on a hit the camera goes to the
  hit point raised by (1 - fraction) * 32 and a second trace from the eye limits it again;
- the pitch then looks at the focus point (minus the arctangent of the height difference over the horizontal distance,
  at least 1); the yaw is lowered by `cg_thirdPersonAngle`; the roll is left as it was (0).

With the third-person flag the view weapon is not drawn and the local body is (0x4d63b3, 0x4dbbc1); since the dead
client's own entity is not playing, what is seen is the corpse from behind. The view angles do not change while dead
(the command's angles are not applied), so the pitch is the one of the death. It stays
until the gametype respawns the client (`dm.gsc:510-557`). The killcam that some gametypes show first is
docs/spec/mp-hud.md "Killcam".

## Intermission

`endMap` (`dm.gsc:598-684`, `tdm.gsc:711`, ...) sets `game["state"]` to intermission, notifies `intermission`, picks the
winner and puts every client in session state intermission through `spawnIntermission` (`dm.gsc:485-508`): the
client is placed at a random `mp_global_intermission` spawn and looks with its angles. The winner text is the script's:
it sets `cg_objectiveText` on each client, so the scoreboard shows it above the list. With movement type 5 the client
does not move; the 2D pass draws only the scoreboard. The view input is ignored as well: the mouse does not turn the view, which keeps the spawn's angles
(a network client takes them from the server's player state; the move's view-angle routine returns at once for
movement type 5, MP 0x519340 at 0x51934e, docs/spec/net.md section 10 "View angles", and skips the command angles for
the dead types, as SP 0x50b12b does). The view calculation also takes the state's origin and angles as they are for movement
type 5 and goes straight to its end (VAs in the patch 1.3 MP executable: 0x4cf98a..0x4cf9ea), and the first-person offsets
function returns at once for that type (0x4cee1b..0x4cee21): the intermission camera has no weapon view kick, bob, damage
kick, scope sway or screen shake, so the recoil of the shot that ended the round does not play on it. The springs are not
cleared, only not applied. Implemented: `viewOffsetsApply` (src/game/viewweapon.h), used by iw2view's camera in a listen
host and a network client alike. After the script's delay `exitLevel` goes to the next map
(docs/spec/mp.md).
