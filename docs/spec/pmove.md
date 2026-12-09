# Player movement (pmove)

Source: CoD2SP_s.exe 1.3. Decompiled call tree from `Pmove` 0x50cc10. Dvar defaults were read from their registration calls (the
pushes of `name, default, min, max, flags`), and the dvar pointers were mapped to their names.

## Settings

| dvar | default | range | global |
|---|---|---|---|
| g_speed (int) | 190 | | 0x1c14898 |
| g_gravity | 800 | 1.. | |
| friction | 5.5 | 0–100 | 0x1c7efe8 |
| stopspeed | 100 | 0–1000 | 0x1c7efac |
| jump_height | 39 | 0–128 | 0x1cbac4c |
| jump_stepSize | 18 | 0–64 | |
| jump_slowdownEnable | false | | 0x1cbac44 |
| jump_spreadAdd | 64 | 0–512 | 0x1cbac40 |
| player_backSpeedScale | 0.7 | 0–20 | 0x1c7eff8 |
| player_strafeSpeedScale | 0.8 | 0–20 | 0x1c7f02c |
| bg_bobMax | 8 | 0–36 | |
| player_view_pitch_up / _down | 85 | 0–90 | |
| bg_prone_yawcap | 85 | 0–360 | |

Player box at spawn (0x4e9100, constants at 0x5a5bdc): (−15, −15, 0)–(15, 15, 70); view height 60 (0x4e91ae).

## Frame

`Pmove` (0x50cc10) splits the command time into steps of at most 66 ms; `PmoveSingle`
(0x50c4a0) clamps a step to 1–200 ms. The dead ground move (0x508a10) runs once per PmoveSingle at 0x50ca6c, before the ladder check
(0x50ca83), and takes a fixed 20 off the speed (see campaign.md, death slow motion).

## Stances (0x509d10, 0x509840)

- View heights: stand 60, crouch 40, prone 11; box tops: stand 70 (player maxs), crouch 50, prone 30.
- A change of target view height starts a transition. Duration (0x5096a0): to prone 400 ms, to crouch 200 ms from
  standing and 400 ms from prone, to stand 200 ms. The view height follows keyframes {percent, height}
  (0x5096d0 over tables 0x5a9088, 0x5a8fa8, 0x5a9130, 0x5a9018):
  - to prone: 0→40, 11→38, 22→33, 34→25, 45→16, 50→15, 55→16, 70→18, 90→17, 100→11
  - to crouch from stand: 0→60, 1→59.5, 4→58.5, 30→56, 80→44, 90→41.5, 95→40.5, 100→40
  - to crouch from prone: 0→11, 5→10, 30→21, 50→25, 67→31, 83→34, 100→40
  - to stand: 0→40, 5→40.5, 10→41.5, 20→44, 70→56, 96→58.5, 99→59.5, 100→60
- Standing up traces the taller box first. The prone body check 0x4fc000 accepts every position in SP
  (it only computes body angles); the MP game refuses prone positions whose body does not fit (docs/spec/mp-pmove.md
  "Prone body"). The prone body yaw follows the view and the view stays within it ± bg_prone_yawcap in both.
  The button logic is in "Stance requests" below. Mantling: see "Mantle" below.

### Stance requests (0x509d10)

The stance of the player state is pm_flags bit 1 (prone) and bit 2 (crouched); the request is the command's buttons 0x100
(prone) and 0x200 (crouch), neither meaning stand. The routine handles the cases in this order and takes the first that applies:

1. pm_type 4 or above (0x509d73): no stance change; the box top is the player's own maxs z (ps+0x554), the view height target is 8.
2. In a vehicle, eFlags (ps+0x7c) 0x20000 without 0x80000 (0x509da0): standing box, both stance bits cleared, view height
   target 60, event 0x8c with parm 0 on every step.
3. On a turret, eFlags 0x300 (0x509e12): 0x100 alone is prone, 0x200 alone crouched, both standing; no test of room.
   A client that gets on a gun lying down stands up behind it when the gun is a standing one (every map gun of the multiplayer maps
   is `stance stand`), and asking for prone while on it changes nothing. openiw2: `PlayerInput::turretBits` (the front end's own
   move), `holdTurretStance` for the clients whose move does not run on a turret (network clients, bots), which take the stance
   at once (TODO(spec): the ease of the view height).
4. pm_flags 0x8000 (0x509e59): the stance is left as it is.
5. pm_type 1, or eFlags 0x80000 (0x509e64, 0x509e6d): the linked rules (0x50a2c8), below.
6. Everything else: the walking rules.

Only the walking rules (6) trace. Their traces are position tests (start = end = the origin) through the move's trace
function with the player's number as pass entity (ps+0xa8) and the mask pm->tracemask & 0xfdff3fff: the clip mask 0x281c011
without the body bits 0x2000000, 0x8000 and 0x4000, so 0x810011. The result used is the trace's all-solid byte (+0x22).

Stances a script forbids: `allowstand(false)` sets pm_flags 0x400000, `allowcrouch(false)` 0x800000, `allowprone(false)`
0x1000000 (builtins.md). A request for a forbidden stance is replaced before it is acted on: the buttons 0x300 are rewritten
to the replacement and an event that names it is added with parm 0 (0x8c stand, 0x8d crouch, 0x8e prone; 0x4fb3b0), on every
step in which the request is still the forbidden one. The cgame sets the client stance from the event (controls.md "Blocked
stance changes"), so the request normally changes at once.

Walking rules:
- On a ladder (pm_flags 0x20) a crouch or prone request is cleared, with event 0x8c parm 0 (0x509e78).
- Forbidden stances (0x509ebb..0x509f97), only when one of the three flags is set. All three set raises a drop error
  (0x509ed0, text at 0x58c3e0: every stance is disallowed; the caller 0x42c7f0 unwinds the frame).
  - prone requested, prone forbidden: stand when the player stands and standing is allowed; else crouch when crouching is
    allowed; else stand.
  - crouch requested, crouch forbidden: prone when the player stands and prone is allowed; else stand when standing is
    allowed; else prone.
  - stand requested, stand forbidden: prone when the player is prone and prone is allowed; else crouch when crouching is
    allowed; else prone.
- Prone request (0x509f97): nothing when already prone. Otherwise nothing without a ground entity (ps+0x60 = 0x7ff); with
  one, the prone body check (0x4fc000) decides: passed, the prone bit is set; refused, pm_flags 0x10000 is set and, unless
  the buttons hold 0x2000, the event 0x8d (crouched) or 0x8c (standing) with parm 0 gives the request up.
- Crouch request (0x50a0a1): from standing the crouched bit is set with no trace. From prone the crouch box (top 50) is
  tested: free, crouched; blocked, event 0x8e parm 2 unless 0x2000.
- Stand request (0x50a148): from prone the standing box (top = ps+0x554) is tested and, when blocked, the crouch box:
  standing free → both bits cleared; only crouch free → crouched, no event; neither → event 0x8e parm 1 unless 0x2000.
  From crouch the standing box is tested: free, standing; blocked, event 0x8d parm 1 unless 0x2000.

Linked rules (0x50a2c8..0x50a375), for a player linked by script (pm_type 1): no trace and no prone.
- Only the stand and crouch flags count (pm_flags & 0xc00000); both set raises a drop error (0x50a2e4, text at 0x58c408:
  standing and crouching are both disallowed for a linked player).
- A prone request is always replaced: stand (0x8c) when the player stands and standing is allowed; else crouch (0x8d) when
  crouching is allowed; else stand. A crouch request with crouching forbidden becomes stand (0x8c); a stand request with
  standing forbidden becomes crouch (0x8d). The buttons are rewritten and the event added as above.
- Then the stance is the request itself (0x50a362): a crouch button gives crouched, none gives standing. Nothing tests
  whether the box fits, so a linked player whose seat lies inside a clip brush or under a low roof still stands up.

After the rules, and only while no view-height transition is running (0x50a384: the transition start ps+0xd8 is zero), the
view height target follows the stance bits one stage at a time (0x50a392): a prone bit with target 60 gives 40 first, a
cleared prone bit with target 11 gives 40 first. Then the view height runs (0x509840) and box top, eFlags (4 crouched, 8
prone) and the stance bits are written back from the target (0x50a3ec: 40 → top 50 and crouched, 11 → top 30 and prone,
else top ps+0x554 and standing). So the stance never runs ahead of the view height: a change waits for the running
transition to end, the rules are asked again on every step until then (a refused rise still adds its event), and a change
over two stages (stand ↔ prone) runs two transitions and repeats its test for the second.

Port (`updateStance`, src/game/pmove.cpp): the request is `PlayerInput::stance`, the forbidden stances
`PlayerInput::stanceDisallow` (the three pm_flags bits), the replacement `stanceRequestAllowed`. Vehicle and turret (cases 2
and 3) are handled by the callers, which do not run the player move there; eFlags 0x80000 is not set by any modelled path.
The two errors are not raised (no shipped script forbids every stance); they are drop errors (the report call 0x42c7f0 is given
kind 1 and unwinds the frame), not reports that go on, so a script that forbids every stance ends the game in the original.
The stages are kept (stand <-> prone passes through crouch, each stage with its test) and a stage waits for the running view-height
transition: `updateStance` returns before it writes the target while `transitionStartMs` is set, so the next stage starts on the
first step after the transition ended (the end is reached by the step's view-height update, which runs after the stance step, as
in the original where 0x509840 follows the test at 0x50a384). Stand to prone therefore takes the 200 ms to crouch plus 400 ms to
prone; the stance a script or the cgame reads stays the one of the target all that time. Consequences kept from the original: a
request reversed in the middle of a transition is not acted on before it ended (the view height never reverses mid-stage through a
stance request), and the walking rules run on every step, so a blocked rise adds its event on every step of the wait.
Prone timer: when the target goes from crouch to prone (0x50a3b2) the original calls 0x5412e0, which sets pm_flags 0x80000 with a
1800 ms timer (0x708) when no timer is running (pm_time 0); the flag is the one the landing slowdown friction reads (factor 1 in
SP). The 1.3 dedicated server does the same: its stance write-back (0x80e4e8f, reached by the turret-forced stance as well as the
requested one, and only while no view-height transition runs) sets the target 11 from any target other than 60 and 11, and then
calls 0x80dc7ee (0x80e4f39), which is that routine (pm_time 0 -> pm_flags |= 0x80000, pm_time = 1800). So with
`jump_slowdownEnable` (MP default true) the friction after going prone is scaled up by the slowdown factor (2.5 at pm_time
1800, falling with the timer), the walk move's landing timer sees a running timer and leaves it, a jump within the timer is
lowered, and the countdown clears the flag after 1800 ms. Implemented in `updateStance` at both target writes (`startProneTimer`);
tests/test_mpjumpstate.cpp `proneTimer`.

## Movement

- Friction (0x507c80): speed ignores z when walking; below 1 the velocity is zeroed; on the ground
  control = max(speed, stopspeed), drop = control · friction · frametime (×0.3 with ps flag 0x200; landing
  slowdown factor with flag 0x80000), velocity scaled by max(speed − drop, 0)/speed.
- Command scale (0x508140 walking, 0x5080a0 in the air): g_speed ·
  max(|forward| (×player_backSpeedScale when negative, walking only), |right| · player_strafeSpeedScale) /
  (sqrt(forward² + right²) · 127); ×0.4 with ps flag 0x100 or a nonzero ps+0x4c; ×3 / ×6 for pm_type 2 / 3 (ClientThink sets pm_type: noclip flag 2, ufo flag 3, else health > 0: linked 1 / 0, health <= 0: 4 + linked; `pmClientType`);
  walking: ×0.15 prone, ×0.65 crouched, blended during crouch/prone transitions (0x509760), × the weapon's
  `moveSpeedScale` (weapon def +0x264) when > 0; ×0.4 with command flag 0x800.
- Accelerate (0x507eb0): addspeed = wishspeed − v·wishdir; if > 0, accelspeed =
  min(addspeed, max(wishspeed, stopspeed) · frametime · accel), limited by `inertiaMax` (0x507e50).
- Walk move (0x5086f0): accel 9 standing, 12 crouched, 19 prone, 1 on slick surfaces; ×0.25 with
  ps flag 0x200. Air move (0x5085b0): accel 1.
- Jump (0x5416b0, 0x5414d0): needs the jump button newly pressed, at least 500 ms
  since the previous jump, a standing view height; vertical speed = sqrt(2 · jump_height · gravity); sets the
  landing-slowdown flag (applied by 0x541300 only when `jump_slowdownEnable`).

Multiplayer differences (fall damage heights, jump slowdown, inertia): docs/spec/mp-pmove.md.

Implemented in `src/game/pmove.cpp`, including landing damage/slowdown (0x508fe0) and the inertia cap (inert with the
SP dvars, live in MP). Not implemented yet: the movement-direction yaw (0x508390). Ladders: see the Ladder section below.

## Ground, slide and step

PmoveSingle for a normal player: ground trace, stance, pm_time countdown (at 0 it clears pm_flags 0x80000, 0x400,
0x200), walk move when walking else air move, ground trace again.

- Player trace (0x507b00): G_Trace (0x4db7f0 → 0x44bf00) with pm->tracemask, the player's clip mask 0x281c011, and
  the player as pass entity; if it starts solid in contents 0x200c000 (bodies) those bits leave the mask for the rest
  of the move and the trace is repeated.
- Ground trace (0x509480): from origin + 0.25 to origin − 0.25 z (DAT_00591fe0). All solid →
  stuck-in-solid escape (0x5092f0): position tests at origin + the 26 offsets of the table at
  0x56f920 ((0,0,1), (−1,0,1), (0,−1,1), (1,0,1), (0,1,1), the 4 sides at 0, (0,0,−1), the 4 sides
  at −1, then the 12 diagonals); the first free one becomes the origin, dropped by a 1-unit down trace that becomes
  the ground trace; none free → no ground, jump flag and ps+0x74 cleared, done. Start solid → retried from
  origin z − 0.001 to the first end; still start solid → no ground. Fraction 1 → no ground. Velocity z > 0 and
  velocity·normal > 10 → no ground (a jump). Normal z < 0.7 → ground plane but not walking, jump flag cleared. Else
  walking; the origin is never snapped to the trace end.
- Walk move (0x5086f0): jump check (a jump goes to the air move), friction, forward/right flattened, clipped against
  the ground normal and normalised; acceleration 9/12/19, 1 on slick ground (surface flag 2, which also applies
  gravity); then the velocity is clipped against the ground normal and keeps its speed when the clip did not turn it
  around; step slide move without gravity when there is horizontal velocity.
- Air move (0x5085b0): friction, horizontal wish direction, acceleration 1, clipped against a steep ground plane,
  step slide move with gravity.
- Clip (0x507c20): v − n·(d − |d|·0.001), d = v·n.
- Slide move (0x54eac0): with gravity the end vertical speed is v − g·t, the move uses their average
  and the velocity is clipped against the ground plane. Planes: the ground normal, the normalised velocity, then each
  hit (at most 8; more stops the player). Up to 4 traces of the remaining time; all solid → vertical speed 0, done.
  A hit on a plane with normal·plane > 0.999 adds the normal to the clipped velocity. Otherwise the planes are
  sorted by velocity·normal (0x54ea10, insertion sort, ascending); when the smallest is below 0.1 the velocity (and
  the end velocity) are clipped against that plane, then against each further plane they still face (< 0.1); when
  that turns them into the first plane they follow the crease (cross product), and a third plane still faced stops
  the player. With gravity the end velocity becomes the velocity; with pm_time the start velocity is kept.
- Step slide move (0x54f2e0): step 18, 10 prone. After the slide, without ground only a jump may step
  (0x541270: jump_stepSize, limited to the jump's apex ps+0x74 + jump_height). After a hit the slide is repeated from
  up to step + 1 units higher (a trace up; kept when ≥ 1 unit). On a ground plane or after a step a trace goes down
  by the step plus 9 (DAT_00591e88) on ground: hit id (trace+0x1c, a word compared with 1 at 0x54f5e2) 0 → plain
  slide result. G_Trace (0x44bf00) writes 0x7ff there when the fraction is 1 and 0x7fe for the world,
  and an entity hit writes the entity number, so this only happens on a hit on entity 0. Fraction 1 → the origin
  goes down by the step height only; normal z < 0.3 → plain slide result; else land there and clip the velocity. The step is dropped for the plain slide (then stuck to
  ground 9 units below) unless it got further along the velocity (+0.001), or a jump step went above the apex; a
  jump step caps the vertical speed at sqrt(2·g·(apex − z)) (0x541430). On a ground plane a height change of more
  than 0.5 against the plain slide scales the velocity by (1 − |z − start z|/step)·0.8 + 0.2.
- Jump (0x5414d0): also sets ps+0x74 = origin z, pm_time 0, pm_flags 0x80000. The walk move calls 0x541300 while the
  flag is set: pm_time 1200 when landing at least 18 above the jump's origin, else 1800; above 1800 it clears the
  flag; the 0.5 / 0.65 speed factors apply only with jump_slowdownEnable.

## Lean (0x50ade0, 0x440380)

- `+leanleft` / `+leanright` set usercmd button bits 0x40 / 0x80 (CL_CmdButtons near 0x409bfb).
- leanf (ps+0x4c, also a player-state netfield "leanf") targets −1, +1 or 0; leaning needs the ground (or
  pm_type 1). Limit 0.5, or 0.25 at view height 11. It moves towards the limit by ms · limit · (1/350) and back
  to 0 by ms · limit · (1/280). A cube (−8..8) traced from the eye (origin + ps+0xd4) to the eye of the full lean on
  that side (0x440380 called with ±1 at 0x50afbf, roll 16, distance 20: 20 units out) limits |leanf| to
  1 − sqrt(1 − fraction), i.e. the lean whose offset g·20 reaches the hit (g(L) = fraction). The trace end does not
  depend on the current leanf, so the limit is the same every frame and for every step length (a network client that
  predicts with its own frame time settles on the server's value; tracing to the current lean's eye did not, and the
  snapshot corrections moved the view back and forth at a wall). MP does the same: the sign of leanf (0x80e6c43) goes to
  the offset function 0x80b8c98 at 0x80e6cbb with 16 and 20.
  TODO(spec): SP skips the trace for pm_type 1 (0x50af4f), MP does not; the port traces for every pm_type. The trace
  mask is 0x281c011 in SP (0x50afca, pass entity ps+0xa8) and 0x2810011 in MP (0x80e6d0c, pass entity ps+0xcc); both
  include player bodies (0x2000000), the port's movement world traces PlayerSolid without other players' bodies. A nonzero leanf scales movement by 0.4 (0x508140).
- View offset (0x440380, called by cgame at 0x4ae770 with 16 and 20): g = (2 − |leanf|)·leanf, roll = 16·g
  degrees, offset = 20·g·(cos(roll)·right − sin(roll)·up); the view angles are not rolled.
- View weapon: position + (0, −cos r, −sin r)·(1 − adsFrac)·g·1.6 with r = −2g degrees while not fully aimed
  (0x4b61d0), roll −2g (0x4b6420).
- Leaning is refused with ps+0xc & 0x8000, pm_type 4 and above, no ground (except pm_type 1) and ps+0x7c & 0x20300
  (vehicle, turret); the allowleanleft / allowleanright flags 0x2000000 / 0x4000000 cancel the input (0x50adf1..0x50ae2c).

## Aiming (0x4dd020, 0x50bd00, 0x50c5c7)

pm_flags 0x40 = aiming: the aim command (0x1000 or weapon state 0x13/0x14) with a weapon that may aim (0x4dcf70:
aimDownSight, weapon state not 1, 2, 10–16); prone only when the aim was just pressed or not moving (+ pm_flags
0x800). Prone and aiming from the previous step clears forward/right. pm_flags 0x100 = aiming, not prone, weapon
state not 5–9: the ×0.4 of cmdScale.

### Linked player (pm_type 1 and 5, 0x50c881)

The aim spread update (0x4de540, from 0x50c6cb, before this dispatch) counts a player as airborne only when the ground entity is none (0x7ff) and pm_type is not 1, at both the halved decay and the extra increase. A linked player (pm_type 1, whose ground entity is always none) decays and grows as if on the ground.

PmoveSingle dispatches on pm_type through the table at 0x50cbfc: 1 and 5 go to 0x50c881, 2 to 0x50c77b (noclip), 3 to 0x50c800 (ufo), 0 and 4 to
the walking code (0x50c918). The linked branch drops the ladder flag (0x20 gives 0x40000), sets the ground entity to none (ps+0x60 = 0x7ff),
zeroes the velocity and both move commands, then runs the aim command (0x4dd020), the stance change and view height (0x509d10), the pm_time
countdown, the footsteps (0x50a850) and PM_Weapon (0x4dfc30; its first step is the aim fraction 0x4dd0d0). The lean (0x50ade0, called from
0x50b120 before the dispatch) is allowed without ground for pm_type 1 (0x50ae01). The position is the link's (animscripted.md "Player links"):
nothing moves in the branch. So a script-linked player can aim down the sights, crouch and lean (decoytown's ride); the stance change uses the
linked rules of "Stance requests": stand and crouch follow the buttons with no test of room, and prone is never entered (the scripts'
`allowprone(false)` during a ride changes nothing there). The absolute link sets pm_flags 0x8000 (controls frozen) and blocks the buttons.
The player-state events of the branch (the 0x8c / 0x8d of a replaced request) reach the cgame like those of a walking step: iw2view
handles the events of both branches in one place, so none is left in the ring for the first step after the unlink. The port reaches it through
`playerMove` with `ps.pmType` 1 or 5 (`PlayerState::pmType`); before, iw2view skipped pmove for a linked player, so the aim command never ran and
the aim fraction stayed at 0. TODO(spec): the footsteps/bob call is not modelled (zero speed).

View angles of a linked player. The client shows the interpolated player state (CG_InterpolatePlayerState 0x4b9940: origin and, when its first
argument is 0, the view angles by an angle lerp between the previous and the current snapshot, 0x4b9ac7..0x4b9adb, with the frame fraction), and the
mouse look reaches the player state only through the command angles at a server frame. So while linked the whole angle, the look included, is shown
one server frame late and spread over the next interval; the port holds the look back and adds it to the owed link turn when the server frame
has run (`LinkViewSmoother::hold` / `releaseHeld`, src/game/linkview.h); a link turn pushed in that frame is built on the command angles, which carry
the held look (`dropHeld`). A driven vehicle (pm_flags 0x20000) and a network game keep the immediate look. TODO(spec): [stays] which of the three
calls of 0x4b9940 (0x4b9d7f, 0x4b9e0b, 0x4b9eed) a scripted ride takes was not traced.

## Mantle (0x5257f0 check, 0x5259b0 move, 0x524bd0 delta, 0x525b60 yaw cap)

Mantle brushes are found with contents
0x1000000 and surface flags 0x2000000 (MANTLE_ON) / 0x4000000 (MANTLE_OVER); the move follows the delta translation
of player_mantle_up_* (+ player_mantle_over_*) rotated by the mantle yaw.

### Mantle hint

The hint ("press the jump key to mantle", ownerdraw CG_MANTLE_HINT) is drawn from one bit only: bit 8 of the mantle flags
of the player state (the cgame draw, MP 0x4c6050, tests that bit and a draw dvar, cg_drawMantleHint, and nothing else:
no turret, use-hint or pm_type test). The bit is owned by the movement. PmoveSingle clears it at the start of every
step, before the move type dispatch (MP 0x51aab5), so it is dropped for every move type and also on a turret or in a
vehicle, where the movement is skipped afterwards. Only the mantle check of the walking move (0x5257f0 in the
single-player executable, MP 0x512780) sets it again when a ledge is found in range, and the mantle move clears it.
The hint therefore disappears the moment the player is on a turret even if it was shown together with the use hint
("press F to use") a step before. The use search is independent of it (it returns nothing only while mantling).

Implementation: `game::playerMove` clears the bit at the top of every step; the network prediction and the server keep
the bit clear while the client is held by a turret (eFlags 0x300), where no move runs here; the viewer takes the hint
from the state after the move on every frame, including the frames of the turret, vehicle and link branches that do not
run the move. Single-player shares the same rule (same PmoveSingle).

## Ladder (0x50bd90 check, 0x50c070 move, 0x541560 jump, 0x54f409 step, 0x4de91b weapon)

- Grab (0x50bd90): a box 6 units narrower than the player (feet raised to z +8) is swept 8 units (walking) or 30
  units (airborne) along the flat facing, or straight into the stored ladder normal when already climbing in the
  air. A hit on a surface with flag 0x8 sets pm_flags 0x20 and stores the hit normal (ps+0x64). A walking player
  must press forward. No grab while pm_flags 0x40000 (ladder just left) is set, prone, or within 300 ms of a jump.
  Losing the surface clears 0x20 and sets 0x40000; 0x40000 is dropped once walking again.
- Move (0x50c070): first the jump check; if it jumps, the air move runs instead. Otherwise forward climbs with a
  speed scaled by how far the view looks up (looking down climbs down), strafe runs along the ladder plane,
  acceleration 9; without forward the vertical speed decays by gravity, in the air the speed into the wall is
  replaced by a 50 units/s push into the ladder for a mostly vertical climb; then the step slide move.
- Jump on a ladder (0x5416b0 -> 0x5414d0, 0x541640, 0x541560): the normal jump gate applies (newly pressed, 500 ms
  since the last jump, standing view height, pm_flags 0x1000 / 0x4 clear, pm_type below 4); there is no ground
  requirement. The normal jump start runs (vertical speed sqrt(2 · jump_height · gravity)) and the event is the
  ladder jump 0x5b. Then, because pm_flags 0x20 is still set: the vertical speed is multiplied by 0.75 (0x591e38);
  the view forward with z zeroed and normalized is the push direction; when it points into the ladder (dot with
  the ladder normal below 0, 0x5415a5) it is mirrored off the ladder plane (d - 2 (d·n) n, 0x59216c = -2) and
  normalized again; the horizontal velocity becomes direction × `jump_ladderPushVel` (dvar at 0x1cbac3c,
  registered at 0x54122c: default 128, range 0..1024). pm_flags 0x20 is cleared directly (0x54162c), without
  0x40000, so the ladder can be grabbed again 300 ms later. Space therefore jumps the player away from the ladder;
  it does not climb.
- Step slide on a ladder (0x54f2f8, 0x54f409..0x54f421): on a ladder the ground plane counts as absent (no stick to
  ground, no stairs event) and the jump flag 0x80000 is cleared. Airborne, the step-up is normally only tried for a
  jump step; with pm_flags 0x20 set and an upward vertical speed after the slide it is tried as well: a blocked
  slide is repeated from up to 18 units higher (10 prone) and lowered back by the same amount. This is how the
  player gets off at the top: the push into the ladder hits the top edge, the step-up lifts the box over it and
  the lowered position lands on the floor above.
- Weapon (0x4de880, branch 0x4de91b..0x4de947): while pm_flags 0x20 is set the weapon change goes to weapon 0
  (the weapon is put away), the same path as mantling and vehicles; it is raised again when the flag is gone.
  The busy weapon states that skip the whole change check (0x4de883..0x4de8ea) apply as for mantling.
- Jump speed after a recent landing (0x5414d0): with pm_flags 0x80000 and pm_time <= 1800 the squared speed is divided by
  0x541490: 1 + pm_time · 0.000882 (2.5 from 1700 ms), or 1 with jump_slowdownEnable off, its default. So it stays 1.
- pm_flags 4 (mantling) blocks the jump, and so does a target view height (ps+0xd0) of 40 or 11 (0x507c60). TODO(spec): [stays: the button meaning at 0x50c62c is not read] pm_flags 0x1000, set at spawn (0x4e9202) and cleared by the first
  live command without the buttons 0x4001 (0x50c62c), also blocks it; not modelled.
