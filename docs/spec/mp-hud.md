# Multiplayer HUD and feedback

What the multiplayer player sees about other players: the kill feed, the "you killed" messages, the compass, the icons
over heads, the name under the crosshair, the hit direction, the gametype sounds and the killcam. Server-side VAs are
VAs in the 1.3 Linux dedicated server; client-side VAs are VAs in the patch 1.3 MP executable. Script references are
`maps/mp/gametypes/*.gsc` lines. Client team numbers (client info +0x2c): 0 none (DM), 1 axis, 2 allies, 3 spectator.

## Obituary (kill feed)

### Server: `obituary(victim, attacker, weapon, meansOfDeath)` (0x8113128)
Called by every gametype from its player-killed callback (`dm.gsc:316`, `tdm.gsc:401`, `ctf.gsc:470`, ...). It makes a
temporary event entity (event 0xc6) that every client receives (server flag 8, broadcast):
- the victim's entity number (+0x74);
- the attacker's entity number when argument 1 is an entity, else 1022 (no attacker; +0x78);
- one byte: when the means of death is `MOD_MELEE` (7), `MOD_HEAD_SHOT` (8), `MOD_CRUSH` (9), `MOD_FALLING` (11) or
  `MOD_SUICIDE` (12), the means-of-death index with bit 0x80 set; otherwise the weapon's index (argument 2).
  Argument 2 is the gametype's `sWeapon` from the player-killed callback, i.e. the weapon of the damage (the inflictor's,
  docs/spec/mp.md "Player damage"): a grenade kill shows the grenade's icon.

### Client (0x4e03f0)
- Icon: with bit 0x80 the means of death picks a fixed material: melee `killiconmelee`, head shot `killiconheadshot`,
  crush `killiconcrush`, falling `killiconfalling`, suicide `killiconsuicide`, trigger hurt (13) and anything else
  `killicondied`. Without the bit the weapon's `killIcon` (weapon file) is the icon; an empty `killIcon` gives
  `killicondied`. The icon is 1.4 line heights high and 1.4 wide, 2.8 wide with the weapon's `wideKillIcon` set; the
  weapon's `flipKillIcon` mirrors it horizontally. The fixed icons are always 1.4 x 1.4.
- Victim out of 0..63 is an error ("CG_Obituary: target out of range"); a victim or attacker whose client info is not
  valid ends the handler without a line.
- Names: the victim's name (at most 31 characters) followed by `^7`; the attacker's name (31 characters) followed by
  `^7`. Each name gets its team colour (0x4d9e50): axis `g_TeamColor_Axis`, allies `g_TeamColor_Allies`, every other
  team white. The two colour dvars are server dvars (registered at 0x8108acb..0x8108b3b, flags 0x1100) with the
  defaults (1, 0.5, 0.5, 1) for axis and (0.5, 0.5, 1, 1) for allies.
- An attacker equal to the victim, or no attacker, gives a line without an attacker name (icon and victim only).
- The line goes into the game-message window (0x405530): attacker name, the icon, victim name, in that order, with the
  same lifetime, fade and scroll as the other game messages (docs/spec/ui.md). Nothing is added while the killcam is
  showing (0x151ad94). openiw2 gets the same result on the server: it sends no obituary event to a client in a killcam,
  and the listen host queues none for its own view then ("The live world and the killcam"; a 1.3 server sends the event
  and leaves the test to the client, "How the client knows it is in a killcam").
- When the local client is the attacker of another player: a centre print of `CGAME_YOUKILLED` with the victim's
  name; when the local client is the victim of another player: `CGAME_YOUWEREKILLED` with the attacker's name. With
  both on the same (non-zero) team the text is the teammate form: the name in red after the localized
  `CGAME_TEAMMATE` (the format has the reference `&&2` coloured `^1`). No centre print while the killcam is showing.
  The centre print (0x4c8020) localizes the text, wraps it at 75 characters and keeps it for 2000 ms; a new one
  replaces the current one only with an equal or higher priority (the obituary uses 9.6). Drawn each frame by 0x4c8360 with the text
  call 0x5322c0, horizontal code 7 and vertical code 3 (BOTTOM), scale ftol(9.6) / 32, style 3, white; the rows, their
  placement and the row height are in docs/spec/screen-placement.md "HUD text call sites" (the text sits near the bottom of the window:
  cg_centerPrintY, default -60, is an offset from the bottom). The font is chosen by scale as everywhere (the same document).
  The alpha comes from 0x4c2860 with a 100 ms fade at the end. 0x4c8020 stores cg.time + 2000 as the start (0x4c81bc..0x4c81cd)
  and 0x4c8360 passes it with the duration ftol(cg_centertime * 1000) (cg_centertime registered at 0x4be823, default 5,
  flags 0x1080) to 0x4c2860, which returns nothing once cg.time - start reaches the duration (an earlier time, before
  the start, still counts as shown at full alpha). The print therefore lasts cg_centertime + 2 s, 7 s by default, and
  fades over its last 100 ms; the draw clears the stored start once it is gone (0x4c83a1), which also ends the
  priority hold. `game::mpCenterPrintAlpha` implements this; iw2view still shows it 2 s (not yet switched).
- When the local client was killed, the attacker's name is also kept (0x15195cc). Its only reader is ownerdraw 50
  (`CG_KILLER` in ui/menudefinition.h): the text "Fragged by %s" (draw 0x4c64a0 from the ownerdraw switch at 0x4c6813,
  its text for the item size 0x4c6470). No shipped MP menu uses that ownerdraw, so nothing shows it; the name is
  cleared at 0x4dac2c once a 100 ms fade from the time at 0x15195b8 has run out. Not implemented (nothing draws it).

Implemented: `obituary` (mphud.cpp) records the event for the local client's front end (`World::takeMpObituaries`);
`game::obituaryLine` builds the line (texts, team colours, icon and its size) and the centre print; iw2view draws the
line in the game-message window with the icon inline (one space on each side of it, exactly one space glyph: docs/spec/screen-placement.md) and the
centre print placed as above (docs/spec/screen-placement.md; `cg_centerPrintY` default -60, registered at
0x4be55a), scale ftol(9.6) / 32, shadowed, with a 100 ms fade at the end (0x4c8360).

## Vote display (0x4cb5b0)

Two yellow text rows at the left of the 4:3 box while a vote runs: the seconds left with the vote's text, and the yes
and no counts with the keys that vote. The rows, their placement and their data (configstrings 15..18, the player
state's voted bit) are in docs/spec/mp-vote.md "Client".

## Game-message window position (0x4cad60)

The MP client draws the game-message window (iprintln lines and obituaries) with x 6 and character height 12, but its
y is not the SP constant 100: it is taken from the HUD menu named `Compass` (looked up after loading `ui_mp/hud.txt` by
0x4c0ab0, which keeps the menu rect's y and height) as round(y - (cg_hudCompassSize - 1) * height + 12). The stock rect
(`ui_mp/hud.menu:235`, bottom-aligned, y -140, height 160) gives -128 at size 1, i.e. the window's newest row sits just
above the compass and older rows stack upwards, clear of the clock and team scores at the top of the screen.
cg_hudCompassSize is the float dvar registered at 0x4be150 (default 1). Implemented: `game::mpGameMessageWindowY`,
measured from the bottom of the 640x480 screen. The call to the window draw (0x406a20, at 0x4cadec) passes horizontal code 1 (LEFT:
x 6 is from the window's left edge, not the 4:3 box) and vertical code 3 (BOTTOM), docs/spec/screen-placement.md.

## Head icons (0x4dbcc0)

Per player entity, for the local client's view:
- The script head icon: `headicon` (a precached head icon, `precacheHeadIcon`) and `headiconteam` (`allies`, `axis`,
  `none`; engine fields with setters 0x80f81d4 / 0x80f82b6). It is drawn when the icon is set and the team is `none`, or
  the local client is a spectator, or the team equals the local client's team. Size `cg_scriptIconSize` (default 0,
  0..100) + 10 world units.
- After it, one of: the local client's own body during the killcam (`headiconyouinkillcam`, size
  `cg_youInKillCamSize` default 6); a client with the connection-interrupted flag (entity flag 0x80,
  `headicondisconnected`, `cg_connectionIconSize`); for a teammate (or with the local client a spectator) the voice icon
  while talking, else `headicontalkballoon` while the entity flag 0x200000 (chatting) is set, size `cg_voiceIconSize`.
- Placement (0x4dbba0, called with the icon material, the size dvar, a vertical offset and the constant-size flag): the local client's
  own entity is skipped in first person (the killcam draws it, 0x4dbcc0). The icon is a world sprite above the head. With a posed body
  (a drawn body model whose skeleton has the tag, found through the entity's body table) the position is the tag `j_head` of that
  body (tag word 0x19439b6, resolved at 0x4cce70) with z + 21 (0x5c4494); without one the entity's origin with z + 82 (0x5c4490).
  The offset (0 for the script icon, 16 more per further icon) is added to z. Size = size dvar + 10 world units (0x5c3d34); with
  `cg_constantSizeHeadIcons` (default 0) the size × 0.0043 (0x5c4060) is a screen fraction instead and the sprite carries the renderer
  flags 0x3000 (0x2000: constant screen size, 0x1000: the sprite stands on its point instead of being centred on it, its z raised by
  half its height; the 1.3 MP renderer 0x1003ff40 / 0x1003fb20). The sprite has a minimum screen radius `cg_headIconMinScreenRadius`
  (default 0.02, 0..1, passed to the renderer as its fifth argument). The call is the renderer's world-sprite entry (command 0x13,
  written by 0x100219d0 of the MP renderer; queued as a type 4 draw item).
- Depth: the sprite is drawn with its material's state, so the depth test is the material's (state word 1, mask 0xe, docs/spec/material.md):
  the nation icons `headicon_american`, `_british`, `_german`, `_russian`, `headicon_quickmessage` and the talk balloon test LessEqual and
  are hidden by the map, the numbered and `_xenon` variants, `headicon_dead*`, the voice and disconnected icons and the objective points
  (`objpoint_*`) use no depth test and show through walls. Nothing writes depth.

The gametypes set the icons in `_friendicons.gsc:69-133` (team games with `scr_drawfriend`) and
`_quickmessages.gsc:731-767` (the talking icon while a quick message plays).

Implemented: `World::mpHeadIcons()` lists the script head icons for the local view (position from the `j_head` tag + 21, else origin z + 82;
the material's depth test); iw2view projects them and draws them over the scene, and hides an icon whose material tests the depth when the
map is between the eye and its point (`World::mpHeadIconSeen`). Deliberate deviation: the test is made on the icon's point, so an icon
half behind a corner is drawn whole or not at all, where the renderer's per-pixel test would cut it; a constant-size icon is raised by
its half height on the screen. TODO(spec): the screen unit of the constant size and of the minimum radius (the renderer's constant-size
path 0x1003fd90 is not decoded; iw2view takes fractions of the screen height), the voice / connection / killcam icons (no voice or
connection state offline).

## Crosshair names (0x4c97c0)

With `cg_drawCrosshairNames` (default 1) and not during the killcam: every frame a trace from the view origin 8192 units
along the view direction (contents mask 0x2000001, the local client ignored, 0x4c9700) that hits a client (entity
number < 64) remembers that client and the time. The name is drawn for 150 ms after the last hit, its alpha fading
out over the last 100 ms (0x4c2860). Only a teammate's name is drawn (or any name when the local client is a
spectator); with team 0 (DM) nothing is drawn, so enemies are never named. Text: the name; position x
`cg_drawCrosshairNamesPosX` (default 300, 0..640), y `cg_drawCrosshairNamesPosY` (default 180, 0..480) + 16, text scale
1/3, style 3 (shadowed), white. The text call passes horizontal code 0 and vertical code 0 (the 4:3 box's left edge and the top), the
position is the baseline's (docs/spec/screen-placement.md). The colour (0x4c98a7..0x4c9948): white, except
when the named client is the one whose health the snapshot carries (0x1519e5c / 0x1519e60, copied each snapshot at
0x4df9da..0x4df9ec from player state +0x138 client and +0x13c health): f = health * 0.01 clamped to 0..1, then
(1, 2f, 0) up to f = 0.5 and (2(1 - f), 1, 0) above, red through yellow to green. TODO(spec): the server's writer of
those two player state fields (they are not among the port's networked player state fields).

Implemented: `World::mpCrosshairClient()` (the trace); iw2view keeps the time and draws the name. On a network client the trace ignores the local player entity (slot 0 has no client entity; the trace would start inside the player's own box and report no client); test `mpcrosshair_names_e2e`.

## Compass (0x4dafe0)

- Nothing player-related is drawn for a spectator (team 3). With team 0 (DM) no friendlies are drawn.
- Friendlies: every player entity of the snapshot on the local client's team that is not dead (entity flag 0x20000)
  updates its slot (time, x, y, yaw); a slot updated in the last 800 ms is drawn except the local client: the arrow
  `objective_friendly` (or `objective_friendly_chat` blinking with a 500 ms period for 3 s after a quick message's `pingPlayer`,
  docs/spec/mp-chat.md "Compass ping"; not tied to voice chat), turned by
  its yaw, size `cg_hudCompassSize` × 10, placed as the SP friendly arrows (docs/spec/ui.md). The server also sends one
  teammate outside the snapshot per frame (player state +0x5a4, read by the client at snapshot +0x5b0; `iCompassFriendInfo`). Its choice (0x4fe9c0, run from the client end of frame at 0x5011fc): nothing for team 0 or
  3; otherwise the slots after the last chosen one (+0x2838; from 0 after none) are walked with wrap-around over the
  64 entities, and the first in use with a client that is playing, on the same team, not the receiver and for which the
  snapshot inclusion test 0x4568e0 fails (not linked or entity svFlags 1: out; svFlags 0x18: in; otherwise the PVS
  from the receiver's point) is taken; its position relative to the receiver and its yaw are packed into
  the field, and the slot becomes the new start. Not sent by openiw2.
- Sound pings (0x4daed0): when a player entity starts a sound with a compass ping (the weapon fire sound, 0x4d72a3;
  0x4e1300), for any client but the local one and not a spectator: the ping lasts the sound's length; the shooter is
  an enemy when the local team is 0 or differs from the shooter's team, and only an enemy ping stores the position.
  A friendly ping draws `compassping_friendlyfiring` over the arrow; an enemy ping draws `compassping_enemyfiring` at
  the stored position; both fade over `cg_hudCompassSoundPingFadeTime`. Ping drawing works also in DM (team 0).
- Objectives: as in SP (ownerdraw 86) for the objectives of the local client's player state.

Implemented: `World::compassFriendlies()` lists the local client's living teammates in MP, `compassPing` uses the MP
enemy rule for clients, and weapon fire of a non-local client pings the compass.

## Objectives (`objective_*` in MP)

- `objective_add(index, state [, origin [, icon]])` (0x811299c): at least 2 arguments, index 0..15, state `empty`,
  `invisible` or `current` (error texts at 0x815bb80, 0x815bc00, 0x815bc60). Unlike SP there is no text argument.
- `objective_onEntity(index, entity)` (0x8112e04): the objective's position follows the entity.
- `objective_team(index, team)` (0x8112f8a): `allies`, `axis` or `none`; a team objective is shown only to that
  team's clients. TODO(spec): where the filter is applied (server per client or client).
- `objective_position`, `objective_icon`, `objective_state`, `objective_delete` as in SP.
  TODO(spec): whether the MP compass pulses a new current objective (the SP ring start); the MP variants here do not stamp it.

The gametypes use them for flags and radios (`ctf.gsc:1088-1244`, `hq.gsc`), and `_objpoints.gsc` draws the same goals
as world HUD elements (`setWayPoint`).

Implemented: the MP variants above; `World::objectives()` positions follow their entity; `mpObjectiveVisible` filters
by team.

## Waypoint HUD elements

`hudelem setWayPoint(constantSize)` (0x81044c0) turns the element into type 13: the client skips it in the 2D pass
(0x4dddf0) and draws it as a world sprite (0x4ddee0 -> 0x4ddd30 -> 0x4ddcb0) at the element's (x, y, z) with its material,
radius = its width (with `scaleOverTime`, 0x4dce00), white with the element's alpha; with `constantSize` the radius × 0.0043
is a screen fraction. `_deathicons.gsc:56-68` (dead teammates) and `ctf.gsc:1365` use it.

Implemented: `setWayPoint` marks the element; iw2view projects it like the head icons.

## Hit direction and damage feedback

- `finishPlayerDamage` passes the point and direction on to the engine's player damage (0x80fb170 -> 0x8102886); the
  client shows the hit direction icons as in SP (docs/spec/ui.md, `hit_direction`, `cg_hudDamageIcon*`). Implemented:
  the local player's accumulated damage keeps the direction (as SP G_Damage), so the icons point at the attacker.
- Every client has its own damage feedback (P_DamageFeedback 0x4e7040 at the client's frame end): the damage of the
  frame with its direction becomes damageEvent (ps+0xf8, counted up), damageYaw / damagePitch (+0xfc / +0x100, bytes of
  the direction's angles; 255 / 255 for damage without a direction, as a fall) and damageCount (+0x104, damage * 100 /
  maxhealth, at most 127); a dead client gets none. They are fields of the network player state (`damageEvent`,
  `damageYaw`, `damagePitch`, `damageCount`), and the client handles a new damageEvent as the local player does:
  the view kick, the aim spread and, unless the damage came from the world, a direction icon. openiw2 kept them for the
  listen host's own player only: a network client got no view kick and no direction icons for any damage. Now the
  server keeps them per client (`MpClient::damage*`, `World::mpClientDamageFeedback`) and writes them into the player
  state; the client's world takes a changed damageEvent as new feedback (`World::mpSetRemoteDamageFeedback`).
  `viewkick` on another client fills that client's fields as on the local player (TODO(spec): the MP method's VA; the
  single-player one is 0x4f7a40; not covered by a test).
  Test: tests/test_mpnetcombat.cpp (a network client falls from a height: its snapshot carries a new damage event
  from the world with a count, and its front end's world takes it).
- The MP cgame's damage feedback (0x4dfee0) is the single-player routine of docs/spec/ui.md "Damage feedback" with these
  differences: the kick size is count × 0.2 (the constant at 0x5c40d0; there is no `cg_viewKickScale` / `cg_viewKickMax`
  in the MP client), at least 5 and at most 90; the rest is the same (world damage: pitch kick −size, no roll, no icon
  slot 0x4dff3b..0x4dff64; flash end time 0x1519f8c = client time + 500, kick start 0x1519f54 = the snapshot time, the
  "Health" menu's visible flag behind the stamp 0x151a644, 0x4e013d..0x4e0181).
- Red flash (0x4c99f0, called at 0x4cbdb6 right before the direction icons 0x4c9ac0): as in single player, |remaining ms ×
  pitch kick × 0.002| capped at 5, times 0.2 × 0.7 as the alpha of a (0.2, 0, 0) fill of the whole screen through the white
  material (0x1979108, registered at 0x531f08). A fall is damage from the world: its pitch kick is the whole kick, so every
  damaging fall flashes the screen dark red for half a second (alpha from 0.7 down), whatever health is left. The 2D pass
  (0x4cbca0) draws the flash and the icons only with `cg_draw2D`, while the HUD is shown (0x1519e48) and no menu covers it.
- When it runs. With prediction (the usual case) the predicted player state is compared with the one before the frame's
  prediction (0x4e03b0, called at 0x4deee7). While the next snapshot's player state follows another client (pm_flags
  0x400000), in demo playback, with `cg_nopredict` or `cg_synchronousClients`, the next snapshot's player state is
  compared with the current snapshot's instead (0x4dfc64..0x4dfcca): a spectator or killcam viewer gets the flash, kick
  and icons of the client he follows. Both need a changed damageEvent and a damageCount other than 0.
- A hard landing gives nothing more on the screen: the cgame's handler of the landing events with damage (0x74..0x8a,
  0x4e0c5c..0x4e0d3d) plays the surface's landing sound and `land_damage` and, for the own client, dips the view
  (docs/spec/mp-pmove.md); it starts no blur and no shell shock, and the gametype scripts start a shell shock (whose
  screen blend smears the picture) only for explosive means of death (`_shellshock.gsc:8-12`), not for `MOD_FALLING`.
- The server's routine (0x80f481c) sets damageCount to 0 first, for every client that is not dead (pm_type at most
  5; 0x80f4835..0x80f4843), and only then, with damage in the frame, counts damageEvent up and stores the new count
  (0x80f4a6b..0x80f4a88). So only the snapshots of the damage's own frame carry a count; the next frame's have the new
  damageEvent with a count of 0, which is no feedback. The cgame does not miss the frame because it takes every
  snapshot it received in order (0x4dfda0). openiw2's front end reads the newest snapshot once per drawn frame, so
  `RemoteView::damageFeedback` walks all snapshots received since the last frame; before, a drawn frame longer than a
  game frame lost the feedback. Test: tests/test_mpnetcombat.cpp (the feedback of a snapshot that is no longer the
  newest when the front end looks).
- Change of identity (0x4df9f1..0x4dfafc, in the routine that takes the next snapshot): when the next snapshot's player
  state has another clientNum or another spawn count (stats[5], ps+0x140; the server's client spawn stores the old value
  + 1, 0x80f926d..0x80f92d5) than the current one's, the current snapshot's player state is overwritten with the next
  one's before the comparison and the respawn reset runs, so neither the damage feedback nor the player-state events
  fire for the difference between two players or two lives.
- Respawn reset (0x4e0190): the predicted player state becomes the snapshot's, both kicks and the kick's start time
  become 0, the 8 icon slots are cleared (0x4e024c..0x4e0284), and the low-health overlay restarts (below). The flash end
  time is not cleared, but with a pitch kick of 0 the flash is over.
- openiw2: `ViewImpulses::damage` takes the scale (0.6 in a single-player game, 0.2 in multiplayer); the flash is
  `ViewImpulses::damageFlashAlpha`; the server writes the spawn count into stats[5]; `RemoteView::apply` takes the
  feedback of the followed client too and treats a changed clientNum or spawn count as the change of identity
  (`World::mpRemoteIdentityChanged`: no feedback, kicks and icons cleared). `RemoteView::followEvents` applies the same rule to the
  followed player state's event ring: at another followed client or spawn count it only takes the new sequence, so a
  switch of follow target plays none of the new target's earlier shots, reloads or throws; before, up to four old shots
  of the new target played at every switch (fire sound, muzzle flash, tracer and impact). The kick and flash of the
  follow and killcam view weapon count the followed client's shots the same way (`game::FollowShotCount`). The step and landing offsets of a followed
  view (`game::FollowViewImpulses`, host and network) restart at another followed client or spawn count as well
  (tests/test_mpkillcam_lerp.cpp). Test:
  tests/test_mpfollowswitch.cpp (ctest `mpfollowswitch_e2e`). Before, the MP kick was three times too
  strong, there was no red flash, a follower saw no feedback and a changed damageEvent with a count of 0 (the first
  snapshot of a new life) gave a stray direction icon. Tests: tests/test_viewimpulses.cpp (flash and scale),
  tests/test_mpnetcombat.cpp (a network client's fall flashes; spawn count and identity change).
- The hit marker for the attacker is script: `_damagefeedback.gsc` shows `damage_feedback` on a client HUD element and
  plays `MP_hit_alert` with `playLocalSound`.
- openiw2 option `iw2_hitMarker` 2 ("red on kill"; docs/debug-flags.md): in multiplayer the marker is that script element, so the
  kill has to reach the client's draw. The script gives the order: the damage callback applies the damage with
  `finishPlayerDamage` (`dm.gsc:268`), which can kill, and only then calls `updateDamageFeedback`
  (`dm.gsc:274`; `_damagefeedback.gsc:29-31` sets the alpha and restarts the fade at the level time). The death path therefore
  stamps the killer's `hud_damagefeedback` element with the game time of the kill (`$killms`, `World::mpPlayerDie`), and the
  hit is a kill when the stamp equals the element's `$fadestart`. A snapshot has no field for it: `encodeHudElem` sends the
  element's colour and fade colour red for a kill, and `decodeHudElem` restores the stamp from that. The client draws the
  element white in every mode but 2 (`hitMarkerHudTint`), so the red carrier never shows by itself. A later hit that does not
  kill restarts the fade at a time the stamp does not equal. Tests: tests/test_mpkillmarker.cpp (server stamp),
  tests/test_mplisten.cpp (wire round trip, network client), tests/test_hitmarker.cpp (tint).

## Low-health overlay

The red full screen of the MP HUD is the menu "Low Health" of `ui_mp/hud.menu` (in the single-player HUD the same
menu is commented out): one full-screen item with the `overlay_low_health` background and ownerdraw 109
(CG_PLAYER_LOW_HEALTH_OVERLAY, draw 0x4c5250). It does not read the damage feedback: it follows the health fraction.
- Fraction (0x4c4a00): the snapshot player state's health / maxhealth clamped to 0..1; 0 when either is 0 or pm_type
  is 6 (dead). At 0 nothing is drawn.
- Pulse step (0x4c5000), once per drawn frame with the cgame time: a fraction lower than the last one and below
  `hud_healthOverlay_pulseStart` (float, default 0.35) restarts the pulses (pulse level 0, the drop time now). When
  the running step has ended: below the threshold the overlay becomes active; not active and not below: nothing
  changes. Active: the next step starts now from the current target. While the level is below 4 the three phases
  repeat: to level alpha (1, 0.8, 0.6, 0.3 for levels 0..3) over `hud_healthOverlay_phaseOne_pulseDuration` (150 ms),
  to that times `phaseTwo_toAlphaMultiplier` (0.7) over `phaseTwo_pulseDuration` (320 ms), to the level alpha times
  `phaseThree_toAlphaMultiplier` (0.6) over `phaseThree_pulseDuration` (400 ms); each target clamped to 0..1. After the
  third phase the level goes up once the drop time + `hud_healthOverlay_regenPauseTime` (5000 ms) − 3 × (the three
  durations) has passed. At level 4 the overlay ends: inactive, to `phaseEnd_toAlpha` (0) over `phaseEnd_pulseDuration`
  (700 ms). A new drop during that fade waits for it to end.
- Alpha (0x4c4fb0): linear from the step's start value to its target over the step's duration, the target after it.
  The item is drawn with its colour and that alpha over the whole screen.
- A respawn of the predicted player state (0x4e0190) resets it: inactive, no step, level 0, target the end alpha, last
  fraction 1. The reset runs wherever the respawn reset does (docs above, "Change of identity"): on a spawn and when the
  snapshot's player state has another clientNum or spawn count, so at a killcam's start and end too. A killcam's player
  state is the killer's, so the overlay's state follows the killer's health fraction there (openiw2 does not draw the
  overlay during a killcam, and draws it from the followed health in a network spectator's live follow, test
  tests/iw2view_follow.sh); the identity change at its end resets it before the own life is drawn. openiw2 reset the overlay only when pm_type came back to 0, which the killcam's player
  state (pm_type 0) and the next life (0) never did, so the red went on after the respawn. Now the front end also resets
  it on every respawn reset (`World::mpRespawnResets`, `healthOverlayResetDue`). Tests: tests/test_healthoverlay.cpp,
  tests/test_mpnetcombat.cpp (each identity change counts as a reset).
- The dvars are registered at 0x4c35d0..0x4c37bf (ints 0..1000 for the durations, 0..10000 for the pause; floats 0..1).
So the pulsing overlay shows for a fall or a hit that leaves the player below 35 % health and not for one that leaves
more, in the original as well; the weaker red of any damage is the red flash of the damage feedback above, not this
overlay (the shipped `_healthoverlay.gsc` only regenerates health and plays the breathing sounds below its 0.35 cutoff).
Test: tests/test_mpnetcombat.cpp (a network client's fall that leaves 23 health: its front end's player has that health
and the overlay pulses from that fraction).

openiw2 had no ownerdraw 109 and its front end drew the single-player HUD menus in multiplayer as well, so the overlay
was missing for every kind of damage, on a network client and on the listen host. Implemented: src/game/healthoverlay.h
(`HealthOverlay`), drawn by iw2view from the MP HUD's "Low Health" menu (ui_mp/hud.txt) in a multiplayer game, reset when
the player state's pm_type returns to 0. TODO(spec): the overlay's place in the HUD menu draw order (drawn before the
health bar here). Test: tests/test_healthoverlay.cpp.

## Sounds from the gametype scripts

`playLocalSound(alias)` (0x80fd990) needs a client (`entity %i is not a player`) and sends only that client the sound
command (`s <index>`): announcer lines (`tdm.gsc:1150-1172`), the hit alert, the breathing of `_healthoverlay.gsc`.
`playSound` and `playSoundAsMaster` on an entity are positional for every client: the server sends them as temporary event entities
(docs/spec/net.md section 13, "Script sound events").

The command is reliable and has the letter `s` (0x73) with one number: the alias's sound index (the sound
configstring is 590 + index), registered on first use like the other script sounds. A sound registered after the
gamestate reaches the clients as a configstring change before the command, so the client can resolve the index (the
hit alert is usually first played during the game).

Implemented: `playLocalSound` on a client plays only when that client is the local one; on any other client the
network server sends that client `s <index>` and the client plays the alias without a position; `playSound` and weapon fire
sounds of other clients are positional (only the local client's own shots are played without position).

## HUD fade dvars

The MP client registers its HUD fade dvars at 0x4c3430 with other defaults than single player (range 0..30 s each):
`hud_fade_ammodisplay` 0, `hud_fade_healthbar` 2, `hud_fade_compass` 0, `hud_fade_stance` 1.7, `hud_fade_offhand` 0
(`hud_fadeout_speed` 0.1, range 0..1, and the bool `hud_enable` 1 between them). The fade helper (0x4c3800) returns 1
when the dvar is 0, so with the defaults the ammo counter, weapon name, firemode icon (all read `hud_fade_ammodisplay`,
0x4c3a10 / 0x4c3ae0), compass and offhand icons never fade in MP: they are visible right after a spawn, before any shot or
weapon change. The helper returns 0 when `hud_enable` is 0, when the word 0x1519e48 is 0, or when bit 8 of 0x96b654 is
set with the byte 0x96b658 clear (TODO(spec): what those two flags are), and otherwise fades over the last 700 ms of the dvar's time from the touch. The health bar (2 s) and stance (1.7 s) keep
their timed fades as in single player.

## Game messages in the log

`iprintln` / `iprintlnbold` send the message as a localized reference with its arguments (docs/spec/net.md section 10).
The client localizes it (cgame 0x496e80, src/game/textmessage.h; "&&1" takes the first argument) before it shows it;
iw2view writes that localized text to stdout (`[gm]` / `[gmb]`), never the raw `&"MP_CONNECTED"` reference.
An entity argument must be a player (else the script error "Entity is not a player") and is sent as its name followed by
`^7` (message builder at VAs in the 1.3 Linux dedicated server 0x8110720, format at 0x8110844); `dm.gsc` passes the
connecting player to `MP_CONNECTED` this way. Before, openiw2 sent the entity's debug text instead of the name.
The arguments are joined by the same builder as in single player (the 1.3 Linux dedicated server's 0x8110720, the shape
of 0x4eb9b0 in docs/spec/turrets.md): a localized-string argument (value type 3) is preceded by 0x14 when text comes before
it (0x81107ca..0x81107d6); a player argument (0x81108a2) and a plain value (0x81109e0) are preceded by 0x15 when they start a
plain run. The respawn-weapon message (`dm.gsc:927` / `dm.gsc:929`) passes the weapon's localized name from
`_weapons.gsc:788` as its argument, so the client gets the message key, 0x14 and the weapon key, and localizes both (the
segment rules of src/game/textmessage.h). The network path of openiw2 used to put 0x15 before every argument, so a network
client showed the weapon's raw key (`WEAPON_MP40`) where the listen server's own client showed the name; now both use
`World::gameMessageText`.
TODO(spec): whether the original also echoes these messages to its console.

## Killcam

### The script side
- `_killcam.gsc:8-15`: `scr_killcam` (default "1") is stored in `level.killcam`; when it is above 0 the script calls
  `setarchive(true)`. `:24-35` re-reads it every second; on a change the archive is switched on when the killcam or
  `g_antilag` is above 0, else off.
- `dm.gsc:328-345`: only a kill by another player asks for a killcam (`attackerNum` = the killer's entity number); a
  suicide or a world kill does not. `dm.gsc:379-385`: after the 2 s death delay the victim runs the killcam with
  `delay` 2, the `psOffsetTime` argument of the killed callback and the respawn flag, then waits to respawn.
- `_killcam.gsc:45-48`: the victim becomes a spectator of the killer: `sessionstate` "spectator", `spectatorclient`
  the killer, `archivetime` = delay + 7 (9 s), `psoffsettime` the callback's offset. `:51-54` allows every spectate
  team. `:57` waits one server frame so that the code can shorten `archivetime`; `:59-67` when the result is not above
  `delay` the killcam is abandoned (dead, no spectator client, both times 0).
- `:69-159` the HUD: two half-transparent black bars (640 x 112, at y 0 and 368, fullscreen alignment, not in split
  screen), the title `MP_KILLCAM` (font scale 3.5, y 30, centred on the safe area, top), the skip text (respawn or skip
  variant, scale 2, y 70) and a tenths timer (scale 3.5, 32 units above the bottom) counting down
  `archivetime - delay`. All of them are created with `archived` false.
- `:161-164` / `:178-199`: the killcam ends after `archivetime - 0.05` s, on a new press of the use button (a press
  that is already held at the start does not count), or when the player spawns. `:166-175` removes the HUD, sets
  "dead", `spectatorclient` -1, both times 0, and restores the gametype's spectate permissions.

### The fields
The client field table (lnxded 0x8157d94..) gives `spectatorclient` as an int at gclient +0x26ac, `archivetime` as a
float field stored as integer milliseconds at +0x26b4 (setter 0x80f8420: seconds times 1000, truncated toward zero;
getter 0x80f8460: milliseconds times 0.001), `psoffsettime` as an int at +0x27a4 (setter 0x80f8482). The
`psoffsettime` getter (0x80f84a4) reads +0x26b4, so reading `self.psoffsettime` in a script gives `archivetime` in
milliseconds; no shipped script reads it. `killcamentity` does not exist in 1.3: the camera always follows the
killer's own player state (a grenade or artillery kill shows the thrower's view).

### The archive
- `setarchive(enable)` (builtin 0x81178ea -> 0x8093312) stores the flag and, the first time it is on, allocates the
  archive buffers; `setarchive(false)` keeps them. Without the flag nothing is archived and every archive lookup fails.
- Every server frame the server archives the frame (0x809b016, only while the server is running and the flag is on):
  the server time, every client's player state and every entity's state. Frames are numbered; the per-frame client
  index is a ring of 1200 entries (0x80990a5, 1200 x 8 bytes allocated at 0x8093358), and a frame whose data was
  overwritten in the 32 MB data ring is no longer valid (0x80990d4).
- Lookup (0x8099c04) for a time T ms back: with `sv_fps` (int dvar 0x8093ed7, default 20, 10..1000) the start frame
  is `current - T * sv_fps / 1000`. A start older than 1200 frames is clamped and T is rewritten to
  `(current - start) * 1000 / sv_fps`; a negative start becomes 0 and T is rewritten likewise. From the start frame it
  takes the first valid frame up to the current one; when none is valid T becomes 0 and the lookup fails.
- Snapshot of a client (0x809a408): its `archivetime` (0x8108e36) goes through the lookup, the trimmed value is
  written back (0x8108e52), and the entities of the snapshot come from the archived frame, with the snapshot time
  offset by `server time - archived frame time`. The client therefore receives old snapshots and draws them as live:
  the replay happens on the server, the client needs no replay code.
- The spectator's player state (0x80f69c4..0x80f6ad7, run every frame): a negative `archivetime` becomes 0. Then,
  while the followed client has no archived player state at `archivetime - psoffsettime` (0x809a0b6; a time of 0 or
  less takes the live state, 0x8099d30, of an active client) or the spectate permissions forbid its team (0x80f6dd0,
  bit per team at +0x2740): with `archivetime` 0 following stops (`spectatorclient` -1), else `archivetime` goes
  down by 50 ms and the lookup is repeated. The found player state is copied as the spectator's view: first person,
  the killer's position, view angles and weapon.

### How the client knows it is in a killcam
The follow bit alone does not say it: a spectator's live follow sets the same bit (docs/spec/mp-spectate.md "Following
over the network"). The difference is the player state field at +0x7a4 (`frameDeltaTime` in the field table, 32 bits):
- Server (VAs in the 1.3 Linux dedicated server): the frame loop's end of frame of every client (0x810a463) clears it
  (0x80f7536). The archived player state lookup (0x809a0b6) adds `server time - archived frame time` to it when it
  takes the state from an archived frame (0x809a3ea); the path without an archived frame (an archive time of 0) adds
  nothing. So it is 0 in a live view and a live follow, and the age of the shown frame in a killcam.
- Client (VAs in the patch 1.3 MP executable): 0x4df3d0 sets the killcam flag (0x151ad94) when the snapshot's field is
  not 0 and clears it when it is 0 again (0x4df3fd, 0x4df467). The flag is what hides the "following" lines, the kill
  feed's new lines and the kill centre print.

openiw2: the server writes the age of the archived frame into that field of a killcam's player state and 0 into every
other one; a network client takes `World::MpKillcamView::replay` from it, and the host's killcam view sets `replay`
itself. The view of a live follow is built like a killcam's (view weapon, ammo, health, camera) with `replay` false.
The event rings of players and turrets start afresh only when a killcam starts or ends, which swaps them for archived
ones; a live follow keeps them, so its start plays no old shot and loses no event.
Tests: tests/test_mpspectate_follow.cpp, tests/test_mpkillcam_record.cpp, tests/test_mpkillcam_turret.cpp,
tests/iw2view_follow.sh.

### What the killcam client draws
- The copy (0x80f6916, after the lookup above) takes the followed client's whole archived player state (0x26a8 bytes)
  over the spectator's; of the entity flags (ps+0xa0) the spectator's own bit 0x100000 is kept (0x80f6ba0..0x80f6c56),
  and the movement flags (ps+0xc) lose 0x800000 and get the follow bit 0x400000 (0x80f6c5c..0x80f6c87), the bit the
  cgame tests. Then 0x8104882 with flag 2 rebuilds only the current HUD-element part of the player state
  (+0x7a8, 31 slots of 0x80 bytes) from the spectator's own elements. 0x8104882 puts an element (0x8628f80, 1024 slots
  of 0x8c bytes) into a client's player state when it is in use, its team (+0x84) is 0 or the client's team (gclient
  +0x274c) and its client (+0x80) is 0x3ff (everyone) or the client; with `archived` (+0x88) set it goes into the
  archived part (+0x1728, flag 1), else into the current part (flag 2). So the killcam shows the killer's archived
  elements (the default for `archived`), and the victim's own non-archived ones (the killcam bars, title and timer).
- The client draws the copied player state as its own: the ammo counter, weapon name, firemode icon, health bar,
  compass and view weapon are the killer's.
- The killcam snapshot (0x809a408) adds `server time - archived frame time` to four time fields of every archived entity
  state (0x809a903..0x809a990, each only when not 0). The archived player state lookup (0x809a0b6) does the same for
  times of the player state, again only when not 0: the fields at +0x0, +0x10, +0x44, +0x70, +0xfc and +0x5dc,
  `frameDeltaTime` (above), and in each of the 31 HUD element slots of the archived part (+0x1728) the fade start
  (+0x28; a result later than the server time becomes the server time), the scale start (+0x48), the move start (+0x60)
  and the timer's end (+0x68) (0x809a29b..0x809a3dc). So a replayed element looks as it did at the shown time: fades,
  scales and moves run again, and a timer shows what it showed then. VAs in the patch 1.3 MP executable: the client
  fades an element (0x4dd760..0x4dd7c5) by the client time (0x1513c30) minus the element's fade start against its fade
  time (+0x2c), the colour at +0x20 once that is reached, else a blend from the colour at +0x24.
- A new element has `archived` set (0x8103352). Of the shipped scripts the score and team score elements clear it
  (`_hud_playerscore.gsc:40`, `_hud_teamscore.gsc:40`); the hit marker sets it (`_damagefeedback.gsc:20`).
- The killer's hit marker (`_damagefeedback.gsc:14-21`; `:29-31` sets alpha 1 and fades it to 0 over 1 s) therefore
  flashes in the killcam after each replayed hit, the killing one included. Its sound is a `playLocalSound` to the
  killer (`:32`), a server command that the archive does not replay. A hit the killer makes while the killcam runs is not
  in the shown frames and shows nothing then.

openiw2: every archived frame keeps the state of the archived elements as it was (`ArchivedFrame::hud`; an element that
did not change shares the record of the frame before). The killcam shows the followed client's elements of the shown
frame (its owner and team then), their times moved forward as above (`mpHudElemShift`), on a network client and on the
listen host (`World::mpHudElemsShown`). Elements destroyed since are shown, elements made later are not. openiw2's kill
marker stamp (src/game/hitmarker.h) is moved with the fade start, so the killing hit stays red with "red on kill".
Tests: tests/test_mpkillcam.cpp, tests/test_mplisten.cpp, tests/iw2view_killcamturret.sh, tests/iw2view_killcamthrow.sh.

### What a follower sees of the HUD elements
The server builds every client's two element parts (0x8109dfa, 0x8104882 with flag 3, called at 0x810a431) before the
clients' end of frame (0x810a463). The end of frame of a client that follows another (0x80f6916), live or in the
killcam, copies the followed client's player state over its own and rebuilds only the current part from its own elements
(flag 2, 0x80f6c48). So a live follow, too, shows the followed client's archived elements (its hit marker among them)
and the spectator's own elements that have `archived` false. openiw2 does the same (`World::mpHudElemsShown`).
Tests: tests/test_mpspectate_follow.cpp.

- The snapshot entities come from the archived frame, so their events (the killer's fire event, the impact and tracer
  events of its bullets) reach the client again: it hears the shots and sees the view weapon fire, the muzzle flash
  and the impacts of the replayed frames.

### Turrets in the killcam
- A map turret is an entity like any other in the archive (0x809b016 keeps every entity's state), and the killcam's snapshot takes
  all its entities from the archived frame (0x809a408). What the turret's entity state carries is therefore the turret as it
  was in the shown frame: its aim (angles2, set by the turret think around 0x810b729), its fire loop sound (the loop sound
  field, set while the fire countdown runs, 0x810b926) and its event ring with the shot events (EV_FIRE_WEAPON_MG42 0xaf,
  added at 0x810aa3a with the gunner's entity number) and the stop-sound event 0xb3 at the end of the loop (0x810b926).
- The client plays those events as it does live ones (the MG42 event handler 0x4b7800: the weapon's worldFlashEffect on the
  turret's tag_flash, its fireSound, the view shake; the loop sound of the entity state; the stop sound event). The replay of
  a frame in which the followed player fired a mounted gun therefore shows its muzzle flash, tracers, impacts and sounds,
  and a frame in which a turret stood idle (a player walking past it) shows no fire, whatever the live turret does while
  the killcam runs: nothing of the live server state reaches a killcam client except the time.
- openiw2: the archived entity of a turret keeps its weapon, aim, loop sound alias and the running counts of its shots and
  stop sounds, the frame keeps the shot events (flash, fire sound, muzzle) and the stop sounds. The local killcam shows no
  live turret flash, fire sound, shake or loop while it runs (the loop state goes on silently and sounds again after it),
  replays the shot events of each newly shown frame and starts, changes and stops the loops of the shown frame; the
  turret's aim is the archived one while the frame is drawn, in steps of a frame (the followed client's own turret is
  aimed by the shown view instead, docs/spec/mp-spectate.md "The gun, the jitter and the shake in that view"). The network killcam sends each turret's aim, loop and event
  ring from the archived frame: a ring built from the counts of the frames newly shown to that client, starting empty with
  the killcam, so the client's first sight of a ring in a killcam plays what it holds. The tracers and impacts of a network
  client's replayed shots come from the client's own trace of the shot (no bullet hit events are sent in a killcam; live,
  another client's turret bullets come as the server's hit events with the turret as their source, docs/spec/turrets.md
  "Multiplayer"). TODO(spec): the ring's sequence at a killcam's start and end on the original's client (the
  entity's event sequence of the archived state against the live one; here both sides restart their played sequences).

### A turret user in the killcam
- The killcam's copy of the followed client's player state (0x80f6916) takes the whole state, eFlags with the turret bits
  (0x100 / 0x200 / 0x300 by turret stance, set at mount 0x810c3de) and viewLockMode / viewLockEntity (ps +0x590 / +0x594)
  included. The archive keeps them with the rest of the frame's player state.
- The client draws a copied state with turret bits exactly as its own turret use: the MP view weapon function (VAs in
  the patch 1.3 MP executable 0x4d6390) tests the turret eFlags 0x300 and draws nothing then (docs/spec/mp-spectate.md),
  so no hand weapon, hands or view-weapon muzzle flash; the fov is the turret's and the crosshair is only the turret
  weapon's reticle, without a scope overlay (VAs in the patch 1.3 SP executable: CG_CalcFov 0x4ae8a8..0x4ae8b4, the
  crosshair function 0x4bd760 -> 0x4bcef0; docs/spec/weapons.md). The MP executable's copies: the fov 55 with a turret
  bit at 0x4cf294..0x4cf2a0, the crosshair function 0x4c9500 -> the turret reticle 0x4c8da0 (docs/spec/turrets.md
  "Multiplayer").
- openiw2: the archived client keeps its turret bits, viewLockMode and the turret's entity number; the network killcam
  writes them into eFlags (+160), viewLockMode (+1424) and viewLockEntity (+1428, the turret's wire number) of the
  followed player state; both killcam views report the turret use, and the front end then draws no view weapon, the
  turret fov and the turret's reticle.
- The view origin of such a state is the turret's `tag_player`, without view height or bob (docs/spec/mp-spectate.md
  "The view of a turret user").

### The dead view before the killcam
Player death on the server (0x810175a) calls LookAtKiller (0x810160a) after the killed callback: the player state's
dead yaw (an int) is the yaw (vectoyaw 0x80a4d5a: 0 for a zero vector, otherwise atan2 in degrees in [0, 360)) from the
victim's current origin to the attacker's, else to the inflictor's (each only when it is not the victim), else the
victim's own yaw; the float is truncated toward zero. The order differs from the SP one (inflictor first). The client
draws the dead view with that yaw (pitch -15, roll 40, as in SP). Implemented in `World::mpDeadYaw`.

### Antilag
VAs in the 1.3 Linux dedicated server.
- `g_antilag` is a bool dvar, default on (registered at 0x8108b76, flags 0x1005). It shares the archive:
  `_killcam.gsc:30` keeps the archive switched on for antilag even with the killcam off. Without the archive every
  lookup below fails and nothing is rewound.
- The time: when an active client's user command is run (0x8090de9..0x8090e10) the server keeps the command's
  `serverTime` as the client's antilag time (0x80f5614, gclient +0x289c): a time more than 1000 ms before the level time
  becomes level time - 1000; the stored value is replaced unless the new one is both older than it and older than the
  level time (so it only goes back while it is still ahead of the level time).
- The fire: the weapon fire event (0x80f546e) fires with the stored antilag time while `g_antilag` is on, else with the
  level time. The bullet fire (0x8120484) rewinds before its traces (0x811fc76) and restores after them (0x811fdec);
  both the single bullet and the spread (shotgun) pellets are inside. Projectiles, grenades and melee are not rewound.
- The rewind (0x811fc76): only with `g_antilag` on and the time more than one server frame (1000 / `sv_fps` ms) before
  the level time. For every client slot that is connected and in session state playing and has an archived origin at
  the time, the live origin is saved, the entity unlinked, its origin set to the archived one and linked again (so its
  hit boxes are there for the traces). Only the origin moves, not the angles or the animation. Every playing client is
  moved, the shooter too (its own traces skip it anyway). The restore puts the saved origins back the same way.
- The archived origin (0x8099dac): with the frame length f = 1000 / `sv_fps` and the server time rounded down to a
  frame, `back` = (rounded time - time) / f frames. The older sample is looked up `(back + 2) * f` ms back, the newer
  one `(back + 1) * f` ms back (the constants 2 and 1 at 0x817db80 / 0x817db84) through the archived player state
  lookup (0x809a0b6); a missing older one is searched further back, a missing newer one further forward, 10 tries each,
  one frame per try. The result is `(1 - k) * older + k * newer` with k = (time mod f) / (frame span between the two
  samples) (0x809bf50); only the older one: the older one; only the newer one: the newer one; none: no rewind. With
  these offsets the two samples are the frames on both sides of a time between frames; for a time exactly on a frame k
  is 0 and the frame before it is taken.

Implemented: `World::mpAntilagRewind` / `mpAntilagRestore` / `mpArchivedClientOrigin` (src/game/mpkillcam.cpp; the
archive keeps each client's origin), called around the bullet traces of `World::clientFire` when a network client fires
(src/netgame/worldgame.cpp keeps the antilag time). The port's archive stores each frame under its own server time, so
the lookups are the original's. The bots and the host fire with the level time (nothing to rewind). A shooter who gets the snapshots between the
game frames is rewound through the places of those snapshots instead of the frame archive, also within the last
frame (`game::PlaceHistory`, docs/spec/net.md section 10 "Snapshot rate"). The openiw2 client
sends its clock's time as the command's server time; that is the time it draws the other players at, except for the
moment after a stretch without snapshots in which the drawn time lies behind the clock (at most 150 ms; the rewound
places are then ahead of the drawn ones by that lag x the players' speed; docs/spec/net.md section 10 "Drawn time").
`TODO(spec)`: the 1.3 client's command time (the original client side is not analysed here).

### Implemented (src/game/mpkillcam.cpp)
The archive keeps the last 1200 server frames (60 s at 50 ms frames): per entity with a model its origin, angles,
model, attachments, weighted animation nodes and hidden flag, per client its session state, eye position, view angles,
weapon and hands model. `setarchive`, the millisecond rounding of `archivetime`, the lookup and trimming rule and the
spectator's 50 ms step-down run at the end of every server frame, so the killcam's one-frame wait sees the trimmed
time. The scripts store the killer's entity number in `spectatorclient`; client entities are not numbered 0..n-1 in
this port, so the followed client is the one whose entity has that number. Not modelled: the spectate permission test
(the killcam allows every team), the `psoffsettime` getter quirk, and `psOffsetTime` of the killed callback (0 offline).

The front end, while the local client is a spectator with a `spectatorclient` and a positive `archivetime`, draws the
archived frame at `now - archivetime` (interpolated between the two frames around it, as live frames are: origins and
angles between the frames, the bodies' animation advanced from the frame before by the fraction, the idle view
animation with the drawn time): the camera at the killer's archived eye and view angles, the killer's weapon view model
in its idle animation, every other entity at its archived state, entities missing from that frame hidden, and the local
client's own body in third person (the local client's body is therefore animated like the other clients, with its own
shots and aim). A bot's archived view is its controller's view angles (bots have no user command: docs/spec/mp-bots.md
keeps the view on the shot and turns it at the skill's rate on ladders), its eye at the archived origin plus its
movement view height; it is archived at the end of the same server frame as every client (after its move of that
frame). The script HUD of the killcam is drawn as usual;
the alignment `center_safearea` is taken as the centre. The HUD reads the followed client's archived state: its
weapon, clip and stock (ammo counter, weapon name, firemode icon) and its health; script elements with `archived` true
(the default) are shown by the followed client's ownership and team, those with `archived` false by the local
client's. Every archived frame also keeps the client events raised during it (the shots' fire sounds with the
shooter, the impact effects and sounds, the tracers); while the local client is in the killcam, the live ones are not
shown and the events of each newly shown archived frame are replayed (the followed client's own shots as its sound
without a position). The MP client (VAs in the patch 1.3 MP executable) runs no player-state
prediction while the player state's movement flag 0x400000 is set (the test at 0x4deb14 branches past the predictor),
so the killcam view is the received player state itself; this port draws a shot of frame n from the start of the
interval the view draws toward frame n (TODO(spec): when the original client plays the archived snapshot's events
relative to its interpolation): its sound, impacts and tracers are replayed then, and the view model plays its
fire animation (lastShotAnim for the shot that emptied the clip) from the same moment and its viewFlashEffect bolted to
the gun's tag_flash once per shot, as the live view weapon does. The view weapon's state (its animation, the aim
fraction and its zoom, reloads, the bolt cycle, raises and drops, grenade throws, the bob and the recoil) comes from
the recorded view state below. TODO(spec): HUD elements as they were at the archived time (the live elements are
used, without the archived ones made after the shown frame: openiw2 keeps each element's creation time, so a death icon
of a kill during the killcam is not drawn in it; an element removed since stays away), the killer's team at that time, the shared-ammo group sum for the killer's stock, the HUD fade touches during
the killcam, the followed client's world-model muzzle flash, and the safe-area margins.

Missiles, explosions and shell shock in the killcam. The archive keeps whole entity states (0x809b016), so a missile
of an archived frame is in the replay with its trajectory even when it was freed since (a grenade that exploded), and
the explosion event of its frame is sent again. openiw2 keeps per archived missile (grenade, smoke grenade, rocket) its
position and angle trajectories, and per frame the explosions raised during it (weapon, point, direction, surface).
The local killcam draws a freed entity of the shown frame from its archived state (its removed flag is cleared only
for the drawing) and replays each newly shown frame's explosions (the surface sound, the impact effect, the weapon's
explosion effect and sound) without logging or archiving them again; live explosions are not shown while the local
client is in the killcam. The player-state copy of 0x80f6916 takes the followed client's shell-shock fields too
(ps+0x5d8 index, +0x5dc start, +0x5e0 duration): the killcam shows the killer's archived shock, not the victim's own
(the blur, the sounds and the mouse and movement effects all read it). Out of the killcam the victim's own shock is
shown again until a spawn clears it (docs/spec/mp.md "Client spawn"). The archive keeps each client's shock fields.

Script sounds in the killcam. A script sound event (`playSound` / `playSoundAsMaster` on an entity, the bots' chatter;
docs/spec/net.md section 13 "Script sound events") is a temporary entity of the snapshot it is raised in. The killcam client
receives the archived snapshots instead of the live ones, so it gets the events of the replayed frames and none of the live
ones (the same reasoning as for the other events of an archived frame above). OpenIW2 keeps each script sound in the
archived frame it was raised in (the alias, the whole-unit origin, the master flag and the speaking entity). A network
client in the killcam gets a new event entity for each one of a frame newly shown to it and no live script sound event;
the live ones raised during the killcam are not sent after it either (they would be heard late). The listen server's own
player in the killcam hears the archived ones as its frames are shown and not the live ones (a `playSound` with a notify
name still plays, since the script waits for its end). TODO(spec): the master flag's effect on the client is not known
(net.md); it is replayed as it was.
The original client picks one of the alias's entries at random each time it plays the event, so a replayed line may sound
different from the live one. OpenIW2 extension: each script sound carries a variant stamp (the server's world time when it
was raised; in the event's otherwise unused time2, +88), archived with it; every client, live and in the killcam, picks the
alias entry from the stamp, so a line sounds the same everywhere and in the replay. A stamp 0 (a 1.3 server) picks at random.
The replay's voices end with the killcam. openiw2 notes every sound a killcam's replay starts and stops the ones still sounding at the
moment the killcam ends, on the listen host and on a network client (where the end is the killcam-end marker of the snapshot,
"Effects in the killcam"). That covers the script sounds, the shots' fire sounds (the followed client's own and the others'), the
reload, melee, raise and put-away sounds of the followed client, the steps, jumps and landings, the explosions' sounds, the grenade
bounces, the bullet impacts' sounds, the melee hit, and a turret's shot sounds. Not in it, so not touched: the live world's sounds that
were muted during the killcam or that start after it, the server's own sound commands (`playLocalSound`, live), and the loop sounds,
which follow their own entity state (a replayed turret's loop ends when the shown frame has none).
TODO(spec): the original's behavior at killcam end is not known: no analysis of the 1.3 client's sound system at the view change was
done, and openiw2 ends the replayed voices with the killcam so that no line of a replay is heard over the live game.

Effects in the killcam (openiw2; src/game/killcamfx.cpp). The effects on screen are those of the replayed moment, not of the
live world: a smoke screen thrown after the shown moment is not there, one thrown before it is there at the age it had then
(a smoke grenade's cloud lives 60 s, the length of the archive), and one that ended before it is gone. The front end keeps one
effect system on its draw clock, so the killcam changes only what is put into it and when each effect began. When the killcam
starts (or the shown frame jumps back) the effects running are dropped and the archive's explosions and script effects
(`playfx`) of the frames before the first shown one begin again, each at the shown frame's time minus the time of its frame (the
effect is played at the drawn time minus that age; the system runs it forward in 100 ms steps, so what an emitter started on the
way, a cloud's puffs, begins at its own time). They are played without sound and without marks (the marks stay in the world).
From then on the explosions and script effects of each newly shown frame are replayed at age 0 as before, and the live ones
are not shown (script `playfx` of the live world is hidden like the live explosions; looped effects of the map run on, starting
again with the next frame after the drop). When the killcam ends the same is done the other way: the effects running (the
killcam's) are dropped and the archive's explosions and script effects of all frames begin again at their age now, so a smoke
thrown during the killcam is there. The sight blockers of the effects, which bots and turrets read, are not updated from the
killcam's effects. Effects bolted to an entity (`playfxontag`, with the entity and the tag) and the rocket trails are archived
the same way as script effects (kind script effect, with the owner entity and the tag) and replayed bolted to the archived
entity of the shown frame; the live ones are hidden while a killcam runs. The archive keeps a separate effect log of 400 s
(Explosion and script-effect events with their frame times), longer than the 60 s of frames, because the longest effect of
the shipped maps and scripts lives well under that: an effect that began before the first archived frame but is still
alive at the shown moment is seeded from the log with its age, so a cloud thrown 75 s before the shown moment is not lost
and one older than 400 s is gone (openiw2's choice, decided from the longest effect length in the effect files).
Explosion marks (decals): the world keeps the marks as made. While a killcam shows frame t, marks created after t are set
aside (not drawn) and come back when it ends, and the marks of replayed explosions are drawn as replay marks, which are
removed again at the end; at the end the marks of explosions that were never played live (made during the killcam, so at or after
the frame of entry) are made then, so the ground after a killcam holds exactly what happened. Bullet impacts are treated the same
way: the effect of every impact and the mark that the material table gives where the effect data has none are archived with the
shot; the replay plays them with their marks (replay marks), the shots made while the killcam ran are hidden, and at its end the
marks of those shots are made (only the marks: their effects were never shown and are not replayed).
A network client gets the same from the server: at the start and the end of its killcam the snapshot carries an
explosion event with a negative `time2` (-1 entering, with the replay's delay in the origin's x; -2 exiting; the client drops
its running effects and, entering, sets its replay state), followed by one explosion event per archived explosion with its age in
ms in `time2` (grenade or rocket, the same fields as a live one) and one script-effect event per archived script effect
(event type 0xe0, the effect's configstring index plus one in the event parameter, the age in `time2`); the client plays those
without sound and, while entering, without marks, at the drawn time minus the age. A script effect bolted to an entity (playfxontag,
a rocket's trail) carries the entity's wire number plus one in the other-entity field (+116) and the tag's name as a string
configstring (index plus one in +216); the client resolves the number to a puppet (a client, the local view for its own number, the
own body in a killcam replay), a script model of the snapshot or a map entity once the snapshot's models are in, and plays the effect
bolted to the tag; one whose entity is not there yet is tried again with the next snapshot while the event lasts. In a killcam the
bolted effects of the shown frames follow the archived missile of that frame (the archived missiles have wire numbers of their own), and
one whose entity is not in the shown frame (a rocket that exploded since) is not sent, as one on the followed client, whose body is not
drawn. The impacts of the archived frames are the 1.3 bullet-hit events again (docs/spec/net.md section 13), sent as they were to
the spectator, except the followed client's own shots (the client traces them from the sent eye) and the events that were not
for it; when the killcam ends the shots made while it ran follow as seeds with their age in `time2`, which the client plays as marks
only (the newest 48). The live events of the killcam's time are not sent again in the snapshot that ends it or after (they are in
the seeds): an effect or impact of its last 300 ms would otherwise play twice. A seed's marks are made when its frame is at or
after the frame of entry (the same rule on the host and on a client). Looped effects of the map are entities of
type 8 carrying the effect's configstring index plus one (field at offset 216) and the loop delay in ms in the second angle
(offset 108); the client resets and restarts them with the drop, so a reset restores script and looped effects. Effect names
are announced as configstrings (`effects_`).
Decision, not a finding: the original's client behaviour at the start and the end of a killcam for effects that were already running
could not be read (the analysis tool is broken in this environment), so what is described above is openiw2's own design: the effects
on screen are replaced by those of the archive as they stood. TODO(spec): compare it with the 1.3 client when the binary can be analysed
again (what it does with running effects and marks when the archived snapshots begin and end).

### The live world and the killcam (openiw2)
A killcam shows and plays the replayed moment only. What the 1.3 game gives for this: the killcam snapshot is built from the
archived frame (entity states and the followed player state), so no entity event of the live world reaches a client in a
killcam, and the events of the archived frame's entities come again; server commands are not archived, so prints, chat lines,
score updates and `playLocalSound` reach the client live; the client adds nothing to the kill feed while the killcam shows
(the obituary handler's test, "Obituary" above). openiw2's rules, for a network client (the server's snapshot) and for the
listen server's own player (its world is the server's, so the live side is hidden in place):

| Live while a client is in a killcam | Network client | The listen server's own player |
|---|---|---|
| explosion (sound, effect, shake, marks) | the event is not sent; when the killcam ends the still running effects are seeded without sound ("Effects in the killcam") | hidden; seeded the same way |
| bullet impact, tracer, fire sound, muzzle flash | impact events not sent; the puppets carry their archived event rings | hidden |
| grenade bounce (sound, impact-table effect) | the live grenades are not in the snapshot; a bounce made during the killcam is blanked in the grenade's ring when the killcam ends (the client would otherwise play the last four of a grenade it sees for the first time) | hidden |
| other players' steps, jumps, landings | archived rings | hidden |
| script sound (`playSound`, bot chatter), script effect (`playFx`, `playFxOnTag`) | not sent | hidden ("Script sounds in the killcam") |
| turret fire loop, shots, stop sound | archived turret state | the live loops are silent |
| obituary (kill feed line, the kill's centre print) | the event entity is not put into a killcam snapshot | not queued for the front end (`obituary`, src/game/mphud.cpp) |
| body of a kill, dropped weapons | bodies and items of the shown frame | drawn from the archive |
| script HUD element with `archived` true made after the shown frame (a death icon) | not sent | not drawn |
| compass: team mates, chat ping, turret use flag | the puppets carry the archived place, ping bit and turret bits | team mates of the shown frame |
| script `earthquake` | (a server-side effect in openiw2: none is sent) | not started |
| a missile's water splash | not sent | hidden |
| melee hit sound, a cooked grenade going off in the hand (sound, effect) | never sent (open, below) | hidden; kept with the frame and replayed |
| print, chat, score, `playLocalSound` (hit sound, announcer), menu commands | live (server commands) | live |

Of the replayed frames a killcam plays, once each: the explosions, the script sounds and effects, the bullet impacts with the
shooters' tracers, the puppets' event rings (fire, reload, bolt, raise, put away, melee, pull-back and throw, steps), the
turrets, and the grenades' bounces. For the bounces the local killcam archives the bounce's sound and effect as events of
the frame (the effect flagged, so its mark is not made again when a killcam ends); the network server gives each archived
grenade an event ring of its own per spectator, to which every newly shown frame adds the bounces its bounce count gained
against the frame before (the archived entity keeps the count and the surface type of the last impact), and sends it with
the archived missile like a live grenade's ring (docs/spec/net.md section 13 "Grenade bounces"). An archived entity keeps
its wire number for as long as some spectator is shown it (`kArchivedKeyHoldMs` after it was last sent): the snapshots of
the other clients do not show it, and freeing the number there let the next event entity take it, so the replayed grenade
came back under another number, which a client takes for a new grenade (its last bounces played again).

The spectator's own body is one of the puppets ("Network clients" below): it plays its archived events like the others,
so a client sees and hears its own last seconds as the killer did: its shots with their impacts and tracers, its reloads,
its steps, and its grenade's pull-back and throw (the third-person hold and throw animations, docs/spec/mp-players.md
"Grenade throws"). Before, the network client skipped every event of its own client number, also in a killcam, where the
own entity only exists as that puppet: the usual killcam, in which the killer looks at the client it kills, showed the
client standing still with its weapon while its grenade flew off. The server's fire sound archive keeps both aliases of a
shot (the one for the others at the muzzle and the shooter's own): the local killcam plays the followed client's shots
with the shooter's own alias without a position (the own-view test of the fire sound holds for the followed client, whose
number the player state carries) and everybody else's at the muzzle, the local client's own body included; the local
client's tracers are archived too (live they are not drawn: the view model's muzzle stands for them).

A puppet that holds a grenade in the first shown frame. The puppet's hold starts with its prepare event (0xa5,
docs/spec/mp-players.md "Grenade throws"), and a client that meets a ring for the first time takes the events in it as old
("Network clients" below), so a killcam that started between a pull-back and the throw showed the body with its weapon in
hand until the throw event came. The server knows the archived frame: a puppet whose recorded weapon state in the
killcam's first frame is one of the offhand states (12..16) and whose ring's newest offhand event is a prepare event (no
throw event after it among the ring's four) is sent, for the first 100 ms of the killcam (two snapshots at 20 Hz, so a
client that skips one still meets it), with the ring's sequence as it was before that prepare event; after that it gets
the real sequence, and the events between the prepare event and the killcam's first frame are sent as event 0 as long as
the ring holds them, since they happened before the shown span. The client so plays the prepare event alone and the
puppet holds the grenade from the killcam's first frames; a prepare event left in the ring by a cancelled throw or an
earlier life starts nothing, since the recorded state is not an offhand one. `TODO(spec)`: whether the 1.3 client takes
the pose from the entity state's torso animation (+208) rather than from the event; out of a killcam (a client that
connects, or leaves a killcam, while another player holds a grenade) the first sight of a ring starts no hold.

The listen server's own player touches no item while it is not playing (a spectator, also one in a killcam), as the other
clients (`World::touchItems`; the pickup sound would otherwise be heard in the killcam).

Open:
- `TODO(spec)`: whether the 1.3 client's sound command handler (`playLocalSound`) or its print handlers test the killcam;
  openiw2 plays and prints them live.
- `TODO(spec)`: which client's bit of an event entity's client mask (docs/spec/net.md section 13 "Bullet hit events": the
  flesh impact hidden from the victim, the victim's own hit sound) the 1.3 snapshot tests in a killcam, the spectator's or
  the followed client's. openiw2 uses the spectator's own number, so the flesh impact of a hit on the spectator's own body
  is not shown in its killcam and its own hit sound is heard there; with the followed client's number the replay would be
  that client's view in this too.
- `TODO(spec)`: a script `earthquake` and a missile's water splash of a replayed frame are not replayed; live ones are hidden
  on the listen host.
- `TODO(spec)`: whose team the 1.3 compass tests in a killcam (openiw2: the local client's).
- A HUD element removed since the shown frame stays away (a death icon of the replayed seconds that has timed out since), and
  script models spawned after the shown frame still appear; objectives are live.
- A sound of the live world that started before the killcam plays to its end (an explosion in the two seconds between the
  death and the killcam, `_killcam.gsc`, is heard live and once more when the replay reaches its frame near the end).
- The listen host hears the other players' reload, bolt and raise sounds neither live nor in the replay; only the
  followed client's.
- A network client gets no melee hit sound (the events 0xad / 0xae) and nothing of a grenade that goes off in another
  player's hand (event 200), live or replayed: openiw2's server sends neither.
Tests: tests/test_mpkillcam_live.cpp (both paths over a real server and client connection: nothing of a loud live world in a
killcam, each event of a loud replayed span once, the viewer's own span, and the team deathmatch scripts' own flow with a
grenade that goes off during and before the killcam), tests/test_mpgrenadeanim.cpp (the own body's hold and throw, a killcam
that starts between the pull-back and the throw with and without the recorded offhand state),
tests/iw2view_killcamthrow.sh (a dedicated server, a bot and a window client: the own throw in the killcam).

### Network clients (src/netgame/worldgame.cpp, src/netgame/remoteview.cpp)
As in the original the replay is built by the server: while a network client is a spectator following a client with
a positive `archivetime`, its snapshot's player state is the followed client's archived one at `now - archivetime`
(movement type 0, pm_flags the follow bit 0x400000 with the recorded stance and aim bits, eFlags 0 — the followed
client's own entity flags are not archived; origin, view height, view angles, health,
the current weapon with its clip and stock, the hands model), the other players are sent at their archived origin
and view angles, the followed client is not sent as an entity, and the archived HUD elements are chosen by the
followed client's ownership and team. The archived entity list skips only the entity of the sent player state's client
number (VAs in the 1.3 Linux dedicated server: 0x8098f34 compares each archived entity with it), which in the killcam
is the followed client: the spectator's own player is sent like the others, at its archived place while it was still
playing, and the client draws it as a puppet of its own (its live view slot stays the camera) and plays the events of its
archived ring and the impacts of its archived shots as for every other puppet: to the 1.3 client it is a player entity
whose number is not the player state's, and nothing is predicted while the follow bit is set. The followed client's
archived shots travel in the player state's event ring (`eventSequence` ps+164, `events[4]` ps+168, `eventParms[4]`
ps+184, the field offsets of the 1.3 server's player-state field table); openiw2 sets the sequence to the archived
shot count and fills the newest four with fire (0x9e) or fire last shot (0xa0) and the weapon byte. A following
client plays each new one once as its view's shot: the fire sound without a position, the impact and tracer of a
trace from the sent eye along the sent view, and the view model's fire animation (lastShotAnim for the last shot) and
view flash from that moment, as in the local killcam. The client sees the follow bit and runs no prediction: the camera is the sent
eye and view angles, interpolated between snapshots. The snapshot time stays the live server time.
The killcam snapshot sends the missiles of the archived frame instead of the live ones (also those freed since), as
general entities with their archived trajectories; their times (and the shell shock's start in the player state) are
moved by the replay's delay (live server time - archived frame time), as the snapshot time stays live, so the
client's trajectory evaluation at its drawn time gives the archived flight. Each explosion of a frame newly shown to
the spectator becomes a new explosion event entity of that spectator's snapshots (kEventLifeMs, like the live ones);
the live explosion events are not sent to it. TODO(spec): the original's snapshot time offset and archived entity
numbers (openiw2 gives the archived missiles wire numbers of its own). Dropped weapons are sent as they are in the shown frame, and moved models at their position of that frame (the archive keeps whole
entity states). Not done: script models spawned after the frame still appear.

Bodies in the killcam. The archive keeps whole entity states (0x809b016), and a body of the body queue is an entity
(64 + slot), so the replay shows the bodies of the shown frame, not the live ones: the victim is its puppet up to the
frame of its death (the client entity leaves the snapshot in the frame `cloneplayer` runs, `dm.gsc`, same frame as the
kill), its body from that frame on, and a body that the queue of 8 reused since is still shown (with many players a
slot turns over within the 9 s of a replay; the live list then no longer has the victim's body). openiw2 archives each
body's slot, client, death animation, reuse bit and birth time and sends them with the live body's wire form in the
frame's time. The body's model is the client's own copy of its client's info, taken when the body was reset
(docs/spec/net.md section 11 "Entities", bodies). A client starts the death animation when
it first sees a body with eFlags 0x80000 and shows the last frame otherwise, so a body older than the replay's first
frame does not die again; openiw2 sets the bit for the first 500 ms of a body (TODO(spec): the bit's real meaning
and when the 1.3 server clears it, and how the 1.3 client poses a body it first sees late). The local killcam already
draws bodies from the archive, also those freed since.

The client draws about two snapshots behind the newest: when the newest no longer has the follow bit, the drawn time
is still in the replay. The camera, the view weapon and the puppets then stay on the older, followed snapshot until
the drawn pair has no follow bit. A followed client that was dead in the shown frame (the kill came soon after its
spawn) has no weapon in that frame: nothing is drawn in its hands.
TODO(spec): the 1.3 snapshot time offset, the archived script entities and their entity events (the impacts are
traced again by the client, not sent), the followed client's other weapons, and a differential check of the wire fields against the 1.3 server.

### The recorded view state (openiw2)
In the original the killcam client runs its ordinary first-person code on the copied player state: the weapon state
and its timers, the aim fraction, the bob cycle, the velocity and the view heights are all in the copy, and the fire
events reach the client in the copied event ring, so the view weapon animates, kicks and bobs, and the scope overlay
appears, exactly as for the client's own play. openiw2 therefore records one view state per client and frame
(`MpViewState`, src/game/mpkillcam.h), filled by whoever moves the client, bots (the bot's weapon state machine and its
movement state), network clients (the server's copy of their weapon state machine, src/netgame/netcombat.cpp, and
their movement state) and the host's own front end (its weapon and movement state, passed in with its command), and
both killcam paths draw from that record alone: the local killcam reads it from the archived frame, the network
killcam from the followed player state the server wrote from the same archived frame. A spawn clears the record (the
client spawn clears the whole client but its persistent part, docs/spec/mp.md "Client spawn"): the frame of the spawn is
archived before the client's mover records again, and with the record of the last life a killcam of a client killed in
the middle of a throw or a reload showed that weapon state for one frame at its respawn. The record holds the player
state's weapon and the weapon whose definition the view model uses (the offhand grenade during a throw), the weapon
state number, the view animation as its weapon-file key (`idleAnim`, `fireAnim`, `reloadEmptyAnim`, `holdFireAnim`,
...) with its elapsed time, the aim fraction and its direction, the bob cycle, the velocity, the lean and the two
view heights, plus the client's event ring (sequence and the newest four events with their weapon parameters: fire,
last shot, reload and its start / end, rechamber, raise, put away, melee swipe, offhand prepare and throw), and the client's view angles and eye of every client
kind (a network client's from its newest command). A network client's commands carry the view kick of its recoil
(docs/spec/net.md section 10 "View angles"), so its recorded angles hold the kick as it had it; the host's own player
and the bots send no commands and their recorded angles hold none. The record says which it is
(`ArchivedClient::kickInView`).

Where it goes on the wire (the followed player state of a killcam snapshot): the followed client's number in
`clientNum` (+204, as the copy of the whole player state gives it), its stance and aim bits in `pm_flags` (+12,
with the spectator's follow bit kept), `bobCycle` (+8), `velocity` (+32), `leanFraction` (+76), `weaponstate` (+216),
`weaponPositionFraction` (+220), `targetViewHeight` (+244), `currentViewHeight` (+248), the event ring (+164..+196),
and two fields with an openiw2 meaning: `weaponAnim` (+1488) carries the index of the view animation's weapon-file key
in the table of src/game/mpkillcam.h, `aimDownSightDelay` (+224, 32 bits) the animation's elapsed time in ms (the
original's cgame derives the animation from state changes and events and its 16-bit weaponTime counts the state down;
TODO(spec): the 1.3 weapon animation numbering), and `offhandWeapon` (+208) names the view weapon only while the state
is an offhand one (12..16). `movementDir` (+156, 8 bits on the wire; openiw2's move does not use it) of a followed
player state has an openiw2 meaning as well: 1 says the view angles hold the followed client's view kick
(`kPsFollowKick` / `kFollowKickInView`, src/netgame/worldgame.h). No pm_flags bit is free for it: the 1.3 follow routine
uses 0x400000, 0x800000, 0x1000000 and 0x2000000 itself (0x80f6c82..0x80f6d19), a script method sets 0x4000000
(0x80fd2fb) and the field has 27 bits on the wire. The puppets of a killcam snapshot (the other players at their archived places) carry their archived stance
bits, weapon, lean and event ring instead of the live ones. Tests of the mark: tests/test_mpnetcombat.cpp (`ownShots`: set in
the record of a network client and in the followed player state of the killcam its victim gets, not set for the host's own
player), tests/test_mpkillcam_record.cpp (not set for a bot).

The client side is one code path: iw2view poses the killer's view weapon with the same function as its own (hands and
gun models, the action and the two aim animations with the aim cross-fade, the movement and sway offsets, the gun
bob and the recoil kick, the view flash and the brass), from a view-weapon source filled by the record; the camera
gets the view bob and the aim zoom from the recorded aim fraction, and the scope overlay and the crosshair read the
record's weapon and aim fraction (so a scoped killer's aim shows the overlay, not the hip crosshair). The recoil that
moves the gun is the client's own, driven by the recorded shots, as in the original. The view kick is not: in the
original the cgame's kick angles reach nothing but its own commands (docs/spec/net.md section 10 "View angles"), and
the kick a follower sees is the one in the followed view angles. openiw2 does the same for a record that holds the
kick (a network client's) and adds the kick of the client's own recoil only for a record without it (the host's own
player, a bot); before, it added it for every record.

### Interpolation of the followed view
While the follow flag stops prediction (0x4deb14), the client builds its drawn player state with
CG_InterpolatePlayerState (0x4de7c0, called with grab-angles 0): it copies the newer snapshot's whole player state
(0x26a8 bytes) and, when the newer snapshot is later than the older one, interpolates by the frame fraction
(0x1513c28) between the two: the bob cycle (ps+8, the newer value taken 256 higher when it is below the older one,
rounded), the origin (ps+0x14) and view angles (LerpAngle 0x429b00, ps+0xe8), the velocity (ps+0x20), the current view
height (ps+0xf8), the lean (ps+0x4c), the aim fraction (ps+0xdc) and one float at ps+0x5d4 (TODO(spec): its meaning;
openiw2 records nothing there). Every other field is the newer snapshot's. The view weapon's animations run in the
client's animation tree, advanced by the render frame time (TODO(spec): the exact restart rule from the 1.3 weapon
state and events), so they never step at the snapshot rate.

openiw2 (`lerpMpViewState`, src/game/mpkillcam.cpp) draws the recorded view state the same way in both killcam paths,
between the record before and the shown one at the render frame's fraction (the local killcam between the archived
frames n - 1 and n, the network killcam between the two drawn snapshots): the fields above are interpolated, the
discrete ones (weapon, weapon state, animation key, aim flag, target view height, spread) are the shown record's. The
recorded animation time stands in for the client's own animation clock: it runs from the older record's time to the
newer one's when both name the same animation of the same weapon (and the time did not go back), else the animation
started within the interval and its time is the newer record's minus the rest of the interval, not below 0. The view
weapon is posed from that time each rendered frame, so it rises by the render step and joins the next interval without
a jump. Before this, the killcam rig took the record's time when it changed and added the frame time in between, and
the aim fraction, bob cycle, velocity and view height were the newer record's, so the view weapon moved in 50 ms steps.
Other players' bodies are not part of this record: the local killcam advances them from the frame before by the fraction (above),
the network killcam draws the archived snapshot's entities like live ones.

Divergences found and removed (the network path before this record): no aim fraction at all (a scoped kill replayed
from the hip, unzoomed), the receiver's own number left in `clientNum`, a network killer archived with pitch 0 and a
standing eye, the puppets with their live stance and live shots during the replay, and a bot's grenade throw outside
its weapon state machine (no pull-back and throw animation, locally either). Bots now throw through the offhand
states of the shared weapon state machine (the solved arc is kept until the throw event).
