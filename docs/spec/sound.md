# Sound

## Files

Shipped sounds are `sound/**.wav` (20,188 files, all RIFF WAVE with 16-bit PCM; 19 are stereo) plus 71 `.mp3`
files (music and long ambient tracks, e.g. `sound/ambient/amb_africa01b.mp3`: MPEG layer 3, 44,100 Hz stereo,
1152 frames per packet, 255.9 s). Checked by scanning every `.wav` in the packs.

### Decoding

- `.wav`: parsed directly (`parseWav`).
- `.mp3`: decoded with the system AudioToolbox framework (`AudioFileOpenWithCallbacks` over the in-memory file +
  `ExtAudioFile` converting to interleaved signed 16-bit PCM at the file's own rate and channel count;
  `src/audio/decode_apple.cpp`). The decoder is chosen by the file extension (`decodeSound`).
- `iw2asset <main> sound-check` decodes every `.wav` and `.mp3` under `sound/`: 20,190 `.wav` and 71 `.mp3`
  decode without errors. `iw2asset <main> sound-info <path>` prints rate, channels and frame count; for the file
  above it reports 11,286,144 frames at 44,100 Hz, matching `afinfo`'s 255.92 s.
- A whole track is decoded on first play and cached as PCM (a 4-minute stereo track is about 45 MB). Streaming is
  not implemented yet.

## Sound aliases (`soundaliases/*.csv`)

CSV text. Rows whose first field is empty or starts with `#` are ignored. The first remaining row names the
columns (`name,sequence,file,vol_min,vol_max,vol_mod,pitch_min,pitch_max,dist_min,dist_max,channel,type,
probability,loop,masterslave,loadspec,subtitle,compression,secondaryaliasname,volumefalloffcurve,startdelay,
speakermap,reverb,lfe percentage`), and columns are found by that name. Several rows may share a name; one of them
is picked at random when the alias plays. `file` is relative to `sound/`.

`loadspec` limits a row to levels: `!a !b` excludes levels `a` and `b`; a plain list includes only the listed
levels; empty means every level.

## Playback (implemented in `src/audio/sound.cpp`; inferred)

- Volume and pitch are drawn uniformly from their min..max ranges.
- `channel local` plays without position. Other sounds fall off linearly from full volume at `dist_min` to
  silence at `dist_max` (10 × `dist_min` when `dist_max` is empty). The `.vfcurve` fall-off curves are not used yet.
- Panning is constant-power by the side component of the direction to the listener.
- `loop looping` repeats the sound until stopped; `secondaryaliasname` starts a second alias with the first.

## Script built-ins

`playsound(alias [, notify])` plays at the entity (without position on the player); with a notify name the
entity gets that notify when the sound ends. Also `playsoundasmaster`, `playlocalsound`, `playloopsound`,
`stoploopsound`, `ambientplay`, `ambientstop`, `musicplay`, `musicstop`. Weapon shots play the weapon's
`fireSoundPlayer` (the local view only; in MP another player is "others", docs/spec/net.md) or `fireSound` (others); reloading and rechambering play `reloadSound` and
`rechamberSound`.

## Music, ambient and loadspec (audio survey, exe evidence)

- `musicplay(alias)` (0x4f3400): unknown alias raises "unknown sound alias '%s'"; otherwise the server sends the client command
  `mu_play <alias>` (0x4a6e2b -> 0x443030: starts the alias in the dedicated music slot, replacing the previous one).
- `musicstop([fade])` (0x4f3470): fade seconds * 1000 rounded (+0.5), negative is an error; sends `mu_stop <ms>`
  (0x4a6e60 -> 0x442fb0): ms 0 stops the music slot at once, otherwise its volume falls linearly to zero over ms.
- `ambientplay(alias [, fade])` (0x4f3800) / `ambientstop([fade])` (0x4f3930): argument validation as in the exe; the state goes
  out as configstring 3 (`n\<alias>\t\<levelTime + fade ms>` / `t\<levelTime + fade ms>`). The client consumer is 0x4a3380, run on a change of
  configstring 3 (0x4a5aee) and at cgame start (0x4a5ccf): it looks up key `n`, reads key `t`, and calls 0x443080 with the fade `t - server time` clamped at 0. An alias of the
  same name keeps playing. An alias with the same file, loop flag, min/max volume and bits 0x780 replaces the slot's alias in place and ramps its volume over the fade (0x4430d1..0x44314e);
  any other alias fades the old slot out (0x442fb0) and starts in the other one of the two ambient slots (0x443164..0x44318f). With no `n` key the lookup gives null and 0x443080 returns at once (0x44308e), so
  `ambientstop` does not stop the sound on the client; no shipped script calls it. Ours follows this, except that a same-file alias crossfades (TODO(spec): needs the alias table in the command handler).
  A network client reads the same configstring: see "Ambient on a network client".
- `snd_fade <vol> <ms>` is emitted by 0x4f3520 (soundfade-like builtin, format "snd_fade %f %i\n").
- `setreverb` / `deactivatereverb` are called by the SP scripts `maps/_ambient.gsc` (line 50 / 53, the per-area ambient reverb table) and `maps/moscow.gsc` (the stone corridor, lines 377-387); the client side is the reverb state machine below, and the Miles DSP behind it stays TODO(spec). `setsoundblend` (0x4f7d10) is called by the rain loops of the shared effects script on `sound_blend` entities: the entity type check comes first (eType 6, else "Entity is not a sound_blend"), then the two aliases and the blend 0..1 are stored (+0x8c / +0x8e / +0x94); the client side is described under "Sound blend entities" below.
- Alias loadspec (0x428f40): a row whose loadspec equals the mode tag `all_sp` loads in every single-player level
  (the fallback compare of the whole spec with the tag); "menu" and "!list" cases follow the same function.
  Effect: bullet_small_flesh (and every other `all_sp` row) was previously dropped.
- Multiplayer: the MP client passes the mode tag `all_mp` instead (the only such tag string in it, VA 0x59b934 in the patch
  1.3 MP executable, pushed for example at 0x431c08 before the alias-file call 0x431250). The shipped MP aliases (the
  shotgun's fire, pump and reload sounds, 219 rows of iw_multiplayer2.csv) carry loadspec `all_mp`; with the SP tag they were
  all dropped, so the Trench Gun fired silently.

## Round 2: ambient, soundfade, volumes, dvars (exe evidence)

- Slot layout of the client sound code (0x442df0 play-into-slot, 0x442fb0 stop/fade-out, table 0x793ce0 current/rate per slot):
  music is slot 0 (`mu_play` / `mu_stop`); ambient uses slots 1/2 alternately (0x443080, `3 - current`). A new ambient alias
  fades the old slot out and itself in over the fade time (rate = volume / ms); the same alias keeps playing. The engine models
  configstring 3 as the client commands `ambient_play <alias> <fade ms>``.
- `soundfade(volume [, seconds])` (0x4f3520) sends `snd_fade <volume> <ms>` (ms = int(seconds * 1000), 0 without the argument).
- Ambient / music aliases must be `streamed` and must not use a 3D channel type (load-time errors at 0x442e47 / 0x442e72).
- Master volume = `snd_volume` (float, default 1.0, range 0..1, archived, 0x4449d6) x `snd_fade` volume x 0.75 (0x443ac4).
  The engine's former default 0.8 was replaced by 0.75.
- `vol_mod` column: group volumes come from `soundaliases/volumemodgroups.def`; the post-parse check (0x429783) multiplies
  `vol_min` and `vol_max` by the group volume and clamps to 0..1; an unknown group gives 0 (0x428c2c). Implemented.
- `dist_max` 0 means 5 x `dist_min` (0x429701); the engine used 10 x (guess) before.
- Registered dvars (0x444900): `snd_khz` (default 44, 0x1021), `snd_bits` (16), `snd_stereo` (1), `snd_volume`,
  `snd_slaveFadeTime` (int, default 500, 0..5000, 0x1081), `snd_enable2D/3D/Stream/Reverb` (default 1, 0x1080),
  `snd_touchStreamFilesOnLoad` (0). `snd_channelvolprio_shellshock/pain/holdbreath` and `snd_enveffectsprio_level/shellshock`
  are priority names (0x506f61..0x506fbc) accepted by `snd_setEnvironmentEffects` (0x444be9) and the script `setreverb`.
- `masterslave` column: `master` sets alias flag 0x2, a number in 0..1 sets slave flag 0x4 with that percentage (+0x134,
  error text "SlavePercentage"). 3141 rows are masters (dialogue); 0.7 / 0.5 slaves are ducked while a master plays, fading
  over `snd_slaveFadeTime` ms (see Round 3).
- Occlusion: the exe imports no Miles occlusion/obstruction call (mss32 imports checked: only `AIL_set_3D_sample_effects_level`, `set_*_reverb_levels`, `set_*_room_type`) and the voice path has no geometry trace, so there is no occlusion to port (evidence by absence). See Round 5 for reverb.
- `speakermap` / `lfe percentage` / voice priority: see Round 7.

## Round 3: ducking, falloff curves

- Duck state (0x793cfc, updated by 0x443bb0 with the elapsed ms): rises by dt / `snd_slaveFadeTime` while any master voice plays,
  falls by the same rate otherwise, clamped 0..1; with `snd_slaveFadeTime` 0 it jumps to 1 or 0. A voice of an alias with
  slave flag 0x4 that is not itself a master is scaled by `1 - duck * (1 - slavePct)` (0x4a0cf0 and the start path 0x4a0ef0).
  Implemented in `Mixer::mix`.
- Distance gain (0x441590, called from 0x49f0b4, 0x49f7da and the blend voices at 0x4a0e8b): `t = dist - dist_min`; `t <= 0` gives 1;
  `dist_min == dist_max` gives 0; `t /= dist_max - dist_min`; `t >= 1` gives 0; otherwise the alias curve is evaluated at t
  (0x420b40: first knot i >= 1 with `t <= x[i]`, linear interpolation between knot i-1 and i). The result multiplies the voice volume.
  Implemented as `Mixer::falloff`.
- `soundaliases/<name>.vfcurve` (parser 0x42a9f0 / 0x42a6e0, 15 curves max): `SNDCURVE`, knot count 2..8, then `x y` pairs, x in 0..1.
  The first knot is forced to (0,1) and the last to (1,0) (the exe prints a warning). The alias `volumefalloffcurve` column names the
  file; an empty column keeps the default curve (0,1)-(1,0) installed at 0x428d22 (alias +0x130, runtime +0x40). Blend voices
  use the curve of the low alias (0x4a0e85).
- Pan law (0x49f000, level setter 0x49ff80 -> backend `set levels(handle, left, right)`): `a` = volume x falloff. A stereo wave
  (channel count 0x14 of the sound == 2) plays `(a, a)`. A mono wave plays `(a (1-p), a p)` with `p = (1 - dot) / 2`, `dot` = unit
  direction to the source (0x4210d0, zero vector stays zero) . listener axis[1] (the left axis, 0x793d94); a mono wave without a
  position uses `p = 0.5` (0x49f5b9 / 0x4a0d22), so a centred mono voice is half as loud per channel. Implemented in `Mixer::gains`.
- Reverb/environment effects: see Round 5.
- `playloopsound` / `stoploopsound` store the handle in the entity as before; the exe-side loop entity bookkeeping was not re-verified.

## Round 4: loop sounds, reverb (exe evidence)

- `playloopsound(alias)` (0x4ef3f0) only writes the alias' configstring index (type 0x11d, 256 entries) into the entity state (ent+6) and
  clears flag bit 0 of ent+0xa2; an unknown alias prints "unknown sound alias '%s'" (0x587118). `stoploopsound` (0x4ef4c0) writes 0.
  The client plays one loop per entity, so the same alias again does not restart it (the engine now matches this; before, it
  restarted the loop).
- `setreverb(priority, roomtype [, dry [, wet [, fade]]])` (0x539380; 2..5 arguments, "Incorrect number of parameters" otherwise;
  defaults dry 1.0, wet 0.5, fade 0): the priority must be `snd_enveffectsprio_level` (1) or `snd_enveffectsprio_shellshock` (2),
  otherwise "priority must be ...". It sends the client command `reverb %i "%s" %g %g %g` (priority, room, dry, wet, fade).
  The client-side `snd_setEnvironmentEffects <priority> <roomstring> <dry> <wet> <fade>` (0x441260, exactly 6 tokens) checks dry
  and wet against 0..1 and the fade as an int, then hands them to the sound backend (0x443ec0); see Round 5.
- Occlusion is not present in the exe (see Round 2).

## Round 5: environment effects (reverb) state machine (exe evidence)

- Server: `setreverb` sends `reverb %i "%s" %g %g %g` (priority 1 = `snd_enveffectsprio_level`, 2 = `..._shellshock`; room, dry default 1.0,
  wet default 0.5, fade seconds default 0; args order in the command is prio, room, dry, wet, fade; 0x539380). `deactivatereverb(prio [, fade])`
  (0x539560, 1..2 args) sends `deactivatereverb %i %g`. Both are player-only. (The earlier comment "dry 0.5, wet 1.0" was a misreading.)
- Client `reverb` -> CG_ReverbCmd 0x4a6350: prio = atoi, dry/wet = atof, fade ms = max(0, round(fade s x 1000)) -> 0x443ec0.
  `deactivatereverb` -> 0x4a6500 -> 0x443fd0.
- Room table (0x5a02e8, index = Miles room type): generic, paddedcell, room, bathroom, livingroom, stoneroom, auditorium, concerthall, cave,
  arena, hangar, carpetedhallway, hallway, stonecorridor, alley, forest, city, mountains, quarry, plain, parkinglot, sewerpipe, underwater,
  drugged, dizzy, psychotic (26 = the EAX presets). Unknown name: error listing the names (0x4411e0).
- State: 3 slots of 0x20 bytes at 0x793d00 (room, cur dry, tgt dry, dry rate, cur wet, tgt wet, wet rate, on); slot 0 is the default
  (generic, dry 1, wet 0, on, 0x444aa4); `0x793d60` points at the active slot. Activate (0x443ec0): the slot stores room and targets, its current
  values continue from the active slot's, rates = (target - cur) / max(fade ms, 1). If the slot is the active one the room type is re-applied
  (0x49fe90); else it becomes active only when no higher slot is on. Deactivate (0x443fd0): clears `on`; if it was the active slot, the next lower
  `on` slot becomes active, inheriting the old current values and ramping to its own targets over the fade. Per frame (0x444290..): cur += dt x rate,
  clamped at the target (rate then 0).
- Application: room type -> `AIL_set_digital_master_room_type` + `AIL_set_3D_room_type`; wet -> `AIL_set_digital_master_reverb_levels(drv, 1.0, wet)`
  and `AIL_set_sample_reverb_levels(handle, 1.0, wet)` for every playing sample/stream. A voice gets wet 0 when `snd_enableReverb` is 0 or its alias has
  flag 0x10 (`reverb` csv column contains `nowetlevel`, parser 0x429130; `fulldrylevel` sets flag 0x8). The dry level of a slot is tracked but
  every consumer reads only the wet level (and Miles' dry arg is the constant 1.0).
- Implemented: `audio/reverb.h` (state machine, tested in tests/test_sound.cpp), `Mixer::reverbCommand/deactivateReverbCommand/voiceWetLevel`,
  alias `noWetLevel`/`fullDryLevel`, iw2view `reverb`/`deactivatereverb` client commands. The reverb DSP itself is inside mss32.dll
  (EAX/software presets), a third-party library that is not analysed, so the mixer renders a tail only for the rooms of the
  openiw2 approximation ("Shell shock room effect" below: `underwater`); the shipped corridor / ambient reverbs of the entry above
  are still inaudible in this port; `fulldrylevel` (flag 0x8) has no consumer found.

## Shell shock room effect (exe evidence) and the openiw2 room approximation

- The shell-shock sound step (0x4b1f90) drives the environment effects as well as the channel volumes. With the record's
  `cg_shock_sound` set and the sound fraction f above 0 (the same f as for the volumes), every client frame activates the
  shell-shock priority (slot 2) with the record's `cg_shock_soundRoomType` and dry = `cg_shock_soundDryLevel` · f,
  wet = `cg_shock_soundWetLevel` · f, fade 0 (0x4b223c..0x4b225e -> 0x443ec0; the room name is passed in a register and looked
  up by 0x4411e0). When f is 0 the slot is deactivated with fade 0 (0x4b2004..0x4b200b -> 0x443fd0), and so does the stop path
  of a record without sound (0x4b1e90 -> 0x4b1ea7). Both shipped explosion shocks (`shock/default.shock`,
  `shock/duhoc_boatexplosion.shock`) use the room `underwater` with dry 1.0 and wet 1.0; pain, hold-breath and the victory
  screen use `generic`. Only aliases with `nowetlevel` (the menu clicks) stay out of the room, so speech (channel `voice`,
  whose shock volume is 1.0 in duhoc_boatexplosion.shock) gets the room effect at full wet while other channels are also
  turned down. Port: `game::shockReverb` (tests/test_shellshock.cpp), applied by iw2view each frame; openiw2 had parsed the
  room and levels and never used them.
- Rendering (openiw2 approximation, not the original): the room DSP is Miles' (Round 5) and is not analysed. `audio/roomfx.h`
  renders rooms that have parameters, so far only `underwater`: each voice sends its signal times its wet level into a mono
  Schroeder reverb (four damped combs, two allpasses) whose output is added to both channels; the dry signal is not changed (the
  exe passes dry 1.0 to Miles). TODO(spec): all its constants (decay about 1.5 s, damping, predelay, gain) are openiw2 choices,
  and the other 25 room types (the level reverbs of `_ambient.gsc`, moscow's `stonecorridor`) are still not rendered. Because
  `default.shock` uses the same room, every explosion shell shock now has this tail too. `IW2_ROOM_FX=0` turns the rendering
  off (docs/debug-flags.md). Tests: tests/test_sound.cpp (`testRoomFx`).

## Round 6: audit (exe evidence)

- `snd_fade` per-frame step: 0x4437a0 receives the elapsed ms as an int (`fildl 4(%esp)`) and the master fade does `vol += dt * rate` (0x443a21), clamps
  at the target (0x443a47..0x443a76, rate cleared); same dt as the ambient slots and reverb ramps. Implemented: `Mixer::mix` calls `fadeStep`
  (it was never stepped before, so `soundfade` / the mission-end `snd_fade 0` never changed the volume).
- The looping-alias lifetime, `speakermap`, `lfe percentage`, voice priority and slot limits are decoded in Round 7 below. Still TODO(spec): the Miles reverb DSP.

## Round 7: slots, priority, loops, columns (exe evidence)

- Alias columns (name table 0x59b2b4, 1-based; parser switch 0x4291c0 -> 0x4295cc): `startdelay` (col 20) is atoi -> alias +0x3c, passed to the 2D / 3D /
  stream start (0x441d79, 0x441dcc, 0x441f28): with a zero start offset the sample is not started now but after the delay (0x49f685..0x49f691);
  the slot end time includes it. `lfe percentage` (col 23) is clamped 0..1 -> alias +0x38 and has no reader anywhere in the sound code (evidence by absence).
  `speakermap` (col 21) is handled by an empty case (0x4295c3): parsed and ignored. `type` (0x428e70): "streamed" (also the string at 0x5757e8) = 2, "loaded" = 1
  (default); 20,909 shipped rows are `streamed` (nearly all dialogue).
- Slot pools (0x49eb80, 0x49ecec): slot indices 0..N-1 are 3D samples (0x441a30; N is the Miles 3D provider's "Maximum supported samples", capped at 32 by 0x49ecec, printed as "%i max 3D channels"; the port uses the cap, TODO(spec) the value of the default provider, `mss_3d_provider` "Miles Fast 2D Positional Audio"), 32..44 are 13 streams (32..34 are the
  dedicated music / ambient slots of 0x442df0), 45..52 are 8 2D samples (0x441990). A 3D sound never falls back to a 2D slot. A play picks the pool by `type` (streamed -> stream pool, 0x441e10) and else by channel
  (0x441d1c, table bytes at 0x441dfc): auto, weapon, voice, item, body use 3D (0x49f740, snd_enable3D); auto2d, menu, local, music, announcer, shellshock use 2D (0x49f470).
- Channel numbers (0x59b334): auto 0, auto2d 1, menu 2, weapon 3, voice 4, item 5, body 6, local 7, music 8, announcer 9, shellshock 10. A slot stores owner (+0:
  entity number, 0x7ff / 0x7fe for world sounds), channel (+4, 0x4417d1), loop stamp (+0xc), end time (+0x10).
- Voice priority = the channel number. Free slot first (0x441990 / 0x441a30 / 0x441ad0); else the steal choice 0x441910(base, count, owner, priority): candidates are slots with
  priority <= the new sound's (the stream window is 10 slots: 0x441e32 uses base 0x23, count 13 - 3); a slot of the new sound's own owner wins over another owner's
  (and an owner-matching best is kept); otherwise the lowest priority, then the earlier end time (a loop has length 0, 0x49f6db, so its end is its start time, 0x441837: loops go before playing one-shots, the oldest loop first). No candidate: the play fails (handle -1 -> 0).
- Generic play 0x4423d0 order: secondary alias first (recursion, 0x442401..0x44243e; an error if the secondary has one itself, 0x578df8); 3D channels are culled when
  dist^2 > dist_max^2 (0x4424e6; 2D channels are not); loop refresh 0x441f80 (a running loop slot with the same owner, alias and second alias name is updated and its stamp
  set to 0x793db8, the call returns 0); for channels other than auto / auto2d / menu and an alias WITHOUT a secondary, 0x441b50 stops the owner's running sounds of the
  same channel in all three pools; then volume/pitch draw (0x442310) and the start.
- Loop lifetime: the per-frame sweep 0x443510 (called from 0x42edfe; skipped while paused, 0x443522) stops every looping slot whose stamp (+0xc) differs from 0x793db8, then
  sets 0x793db8 = 0x793db4 (the sound time in ms). So a loop started through the generic play lives only while its caller keeps re-playing it each frame. Slot stamps start
  as 0x793db8 (0x44182b). Entity loops (`playloopsound`) store a configstring index in the entity state (Round 4) and the client replays them each frame.
  Implemented in `Mixer` as an opt-in: `PlayOptions{owner, dedicated, refresh}` + `sweepLoops(soundTimeMs)`; the port's script/turret loops keep their handle instead.
  The entity-loop re-player is 0x4aaf90 (see "Channel volume slots" below).
  Slot owners proven and passed by the port (`World::playSound(alias, origin, &duration, owner)` -> `PlayOptions.owner`): Bullet_Fire's fire sound = the shooter's entity
  number (0x4b7800 -> 0x4a35c0 -> 0x4423d0); grenade bounce, grenade explosion and rocket explosion = 0x7fe (0x4bb2ec, 0x4bb370, 0x4bb47c); script playsound /
  playsoundasmaster = the entity number (G_AddEvent on self 0x4ef2c0..0x4ef35b, client handler 0x4bb5ea..0x4bb69e). Without the shooter's owner every shot kept its own
  slot for the whole sample (weapon channel, priority 3, no secondary alias), a firefight filled the 3D sample slots and the grenade bounce / explosion aliases (channel
  auto, priority 0, which may only steal priority-0 slots) were refused for as long as the shooting went on (demolition, assault on the German post). With the owner a
  burst holds one slot per shooter (tests/test_soundpool.cpp). Remaining refusals are distance culls or more distinct owners than 3D slots, as in the original.
  TODO(spec): the owners of the other callers of 0x4423d0 (playlocalsound, impact / whizby sounds, projectile explosion sounds, vehicle / turret sounds, exact script-playsound
  event ids in single player; the multiplayer ones are events 0xb3 / 0xb4 on a temporary entity, docs/spec/net.md section 13 "Script sound events"); the port's loops still pass `dedicated` / keep their handle, `sweepLoops` is not wired into the frame.

## Menu music and the level

VAs in the patch 1.3 SP executable. The pause menu is the main menu: ESC in a level calls UI_SetActiveMenu(2), which sets `cl_paused`
and opens `main` (0x4c669b..0x4c66be, name 0x573c90), the menu whose `soundLoop` is `music_mainmenu` (channel menu, not pausable).
So the menu music plays while the game is paused in the original too, and stops within a frame once the menu closes (the loop is
only kept alive by Menu_Paint, see "Stopping sounds"). A level start runs the stop-all and UI_SetActiveMenu(13) closes every menu
before it opens `briefing`, which has no loop, so the music does not carry into the level. openiw2 does the same: the level-change
reset stops every voice (the menu loop included), `closeAll` runs, and `resumeLoop` finds no open menu with a loop
(tests/test_frontend.cpp).

## Battle chatter notify (sound length report)

VAs in the patch 1.3 SP executable. `playsound` / `playsoundasmaster` with a notify name (0x4ef230) adds the notify variant of the
sound event and records the request on the entity (0x4d80b0): the notify string (+0x1b8), the alias index (+0x1ba), the level time
(+0x1c0) and the length +0x1c4 = -1. The client plays the event (0x4bb650 -> 0x4a3610 / 0x4a3660 -> 0x4423d0); the play returns the
sound's length in ms, 0 when nothing started (a 3D channel beyond the lerped dist_max, 0x4424e6, or no free slot). The client then
sends the reliable command `sl <entity> <length>` (format 0x58098c, 0x4bb6b1..0x4bb6c5, skipped when 0xf5bd08 is 1), which the server
handler 0x4e97a0 stores as the larger of the stored and the reported length. The entity think 0x4da7e0 sends the notify once level
time - start >= length, using 5000 ms while no report has arrived (0x4da80a..0x4da827), and clears the request. So a culled line
notifies on the next think. Battle chatter (`battlechatter.gsc:1271`) prints its developer line `Missing Sound: <alias>` when the
notify comes back within 250 ms; German soldiers are usually farther from the player than the chatter rows' dist_max (2800), so the
original prints these lines too. The GE_ aliases are in `iw_battlechatter2.csv` and their files are in the localized packs; openiw2
loads both (tests/test_sound.cpp). openiw2 notifies after the mixer's duration (0 for a culled or refused play): it knows the
result at once. The 5000 ms are only a placeholder until the client's report: the report is skipped only while the client plays a
demo (0xf5bd08 is the demo-playing byte 0x617dbc), and an SP snapshot carries every entity's events (no visibility test), so in
SP play the report always arrives and the placeholder is never the answer.

An entity holds **one** request. The optional third argument of `playsound` / `playsoundasmaster` is an integer flag stored with
the request (+0x1bc); read it as "this line may be interrupted". When a request with a notify arrives while the entity still has
one (0x4d80b0):

1. the entity gets the pending request's notify at once;
2. unless the pending request's flag and the new flag are both set, a script error is raised (0x468ed0): "issued a second
   playsound with notification string before the first finished on entity %i classname %s targetname %s location %g %g %g old
   string %s alias %s at time %i new string %s alias %s at time %i". The new request is then not stored; the old one stays and
   notifies a second time when its sound ends. The sound event itself was added before, so the new sound still plays;
3. otherwise the new request replaces the old one (notify, alias, start time, length -1, flag).

A `playsound` without a notify does not touch the request. Battle chatter and `face.gsc` pass the flag, so a new chatter line on a
soldier ends the wait of his previous one at once and only the new line's end ends the talking (docs/spec/facial.md).
openiw2: `World::requestSoundNotify` keeps the request per entity (`World::SoundNotify`, savegame format 20),
tests/test_soundnotify.cpp.

## Channel volume slots (0x793a34 / 0x793cdc) and the entity-loop re-player

- Table 0x793a34: 5 slots of 0x88 bytes. Per channel c a `{cur, target, step}` float triple at c*12; an active flag at +0x84.
  0x793cdc is a pointer to the highest active slot. Setter (fade) 0x4431f0, clear 0x443390, per-frame step 0x4437a0.
- Application: `master(0x793a24) * slot[ch].cur * voice volume`, with `ch = (alias +0x2c >> 7) & 0xf`. Sites: 0x49f574, 0x49f7ed,
  0x49fb8d, 0x49fdff, 0x4a0d10, 0x4a0eed, 0x4a106c.
- Channel order in the exe (shock volumes and registrations at 0x4a22a2..): auto, auto2d, menu, weapon, voice, item, body, local,
  music, announcer, shellshock; defaults auto .1, auto2d .1, menu 1, weapon .5, voice .2, item .1, body .1, the rest 1. The port keeps a
  name-indexed order (`kShockChannelNames`, `channelIndex`); behaviour is identical because lookups are by name.
- 0x4423d0 (generic play) takes 9 stack args: alias, alias2, frac, owner entity, origin ptr, out handle ptr, a7, a8, a9. It does the
  secondary alias, distance cull, loop refresh (0x441f80), exclusivity stop (0x441b50), volume/pitch draw (0x442310) and start (0x441e10).
- Entity-loop re-player: 0x4aaf90, called per entity every frame from the dispatcher 0x4acf30 (eType at cent +0xa0, jump table
  0x4acfb0). It reads cent word +0xa6 (loopSound configstring index), resolves it via 0x62072a / 0x8aed00 (+4 + idx*8), looks up
  (0x428320) and picks (0x428a20) the alias, then 0x4a3610 (play at an origin, owner = word +0xa8, arg9 = 1, sound length through
  0x4a3540) -> 0x4423d0. Origin = cent +0x148, or, when dword +0x120 == 0xffffff, +0x148 plus the brush model centre
  0xf584a0[word +0xae * 12] (openiw2: `World::loopSoundOrigin`, entities.md "Brush-model positions"). ET_SOUND_BLEND (eType 6) is 0x4ac8a0 via 0x442900 (two aliases at cent +0x12c / +0x12e).
- Not decoded (TODO(spec)): the other callers' owners; brass-delay gating (the bolt-action brass is in weapons.md) and the usercmd
  byte +0xd compared with +0x3d in the binocular cancel (0x4dfa8a).

## Sound blend entities (rain loops)

Client side of `sound_blend` (eType 6; cgame 0x4ac8a0, run per entity every client frame by the dispatcher 0x4acf30). Nothing plays while either
of the two alias indices (entity words +0x12c / +0x12e, from setsoundblend) is zero. Both aliases are looked up and picked (0x428320 /
0x428a20); if either is missing the call ends. The fraction is the entity's blend value lerped between the previous snapshot's value (+0x94)
and the current one (+0x134) by the frame interpolation fraction (0xf708d0). The play goes through 0x442900, which checks the pair is
compatible (0x442650: same file format, flags, channel) and calls the generic play 0x4423d0 with both aliases, the fraction, the owner word
+0xa8, the entity origin (+0x148) and loop-refresh mode. The generic play then:
- culls on the squared distance to the listener against the lerp of the two aliases' dist_max (0x44247b..0x4424e6);
- runs the loop refresh (0x441f80): a running voice of the same aliases and owner is only updated (volume and position), otherwise a voice is
  started in the pool of the first alias' channel (3D channels use the 3D pool, steal rules of 0x441910);
- draws volume and pitch (0x442310) from the lerp of the two aliases' min and max values (volMin/volMax at alias +0x14/+0x18, pitch at +0x1c/+0x20).
The fraction and volume never skip the play, so a silent pair holds a slot too; loops can steal and be stolen (0x441910 ignores the loop flag), and a stolen loop starts again from the sample start. All helpers are replayed every frame at any distance from the player (the SP snapshot 0x44b050 has no PVS test). The owner is the helper's entity number (es+8, 0x4d7993).
A voice that is not refreshed in a frame is removed by the loop sweep, so an entity out of range stops sounding and restarts from the sample
start when it comes back in range.
The shipped rain emitters pair `<alias>_null` (same file, volume 0) with `<alias>`, so a fraction of 0 is silent and 1 is the loud rain.
Implementation: `World::updateSoundBlend` (per server frame; a persistent mixer handle stands for the refresh loop, `Mixer::setBlend`
reports a culled voice so the caller starts it again; freeing the entity stops the voice). The fraction played is the previous snapshot's value
(entity +0x94) plus (the current one's (+0x134) minus it) times the frame interpolation 0xf708d0 (cgame 0x4ac921..0x4ac94f), so a script's step
of 1/(20*seconds) per server frame is spread over the render frames. `World::refreshSoundBlends(lerpFrac)` is called by the host once per rendered
frame; the server frame only moves the previous / current pair on (test `soundblend`).

## Channel volume slots and level changes

The sound system keeps five channel-volume slots (set 0x4431f0, clear 0x443390); the highest active slot applies. The stop-all routine 0x444730 clears slots 1..4 (unless its flag 0x10 is set) and runs on level load and disconnect, so the level-end `setchannelvol` (slot 1, victoryscreen.shock) never reaches the next level. The port keeps these in `audio::ChannelVolumeSlots`. VAs in the patch 1.3 SP executable. The MP executable's counterpart is 0x44f940 (called by its CL_Disconnect 0x40cd10 and by the map load with no keep flags, see `docs/spec/mp.md` "Leaving the game"); it also ends every sample and stream, the music and ambient ones included (`Mixer::stopAll`).

Slot fades. Setting a slot (0x4431f0) stores, per channel, the target, the current output of the highest active slot as the start and a step of (target - start) / max(ms, 1); clearing the current slot (0x443390) starts the same kind of fade from its value to the next lower active slot. The per-frame advance (0x443750 / 0x4437a0) adds elapsed ms times the step and clamps at the target, so a fade is linear in time and ends exactly on the target. The victory-screen fade in iw2view runs over the same curve from full volume.

Shell shock end sounds (0x4b1f90, stop path 0x4b1e90). The exe keeps the absolute time at which `shellshock_end` was started (0xf7e894, 0 = none). While the shock is live (a start time and the record's `cg_shock_sound` set) and the client time has reached start + duration + loopEndDelay, `shellshock_end` starts once, late by the overshoot, which is passed as the sample start offset. A new shock whose end is also already due starts it again. If the clock is before the end again (a new shock replaced the old one) or the shock stops being live (stopshellshock, a record without sound) while the stamp is set, the stamp is cleared and `shellshock_end_abort` is played (the shipped alias is a null sample at volume 0 on the same channel, `announcer`, as the end sound and both are started for entity 0x7ff, so it replaces a running end sound). The port implements this as `game::ShockEndSound` (tests: test_shellshock).

The start offset decides whether an end sound whose time is long past is heard. `shellshock_end` is a streamed alias; the stream start routine (MP client 0x4b7100, reached from the sound start 0x44d5d0 through 0x44d010 with the offset as its seventh argument) opens the stream, reads its length and returns without starting it when the offset is not below the length (0x4b7325..0x4b7350). So a shock that ended more than the sample's length ago and is seen again (the multiplayer client is handed another player state, see docs/spec/mp.md "Per-client player state") starts the end sound with an offset past its end and nothing plays; a shorter overshoot starts it that far in. The multiplayer client's routine is the same (0x4d2d40, stamp 0x151ad64, stop path 0x4d2c40). Implemented: `PlayOptions::startOffsetMs` of the mixer (a non-looping sound is not started at or past its length), passed by iw2view for `shellshock_end`. openiw2 played the whole end sound from its start in that case. Test: tests/test_sound.cpp. TODO(spec): the same rule for a loaded (non-streamed) sample; no caller passes an offset for one.

## Weapon pickup sounds

Touch_Item (0x521a90) calls Pickup_Weapon (0x521170) and, when it took anything, adds an entity event to the player (0x4d8020) with the item's weapon index as parameter. Event 0x90 is a new weapon; Pickup_Weapon sets event 0x91 (0x52165a) when an owned weapon only received ammunition. The client handler (0x4bad52) starts the sound (0x4a34a0) on the player from the weapon registration: 0x90 plays the resolved pickupSound alias, 0x91 the ammoPickupSound alias (table entries +0x1c / +0x20, stride 0x24). The registration (0x4b3b3b..0x4b3ba7) falls back to the fixed aliases `weap_pickup` (0x580434) and `weap_ammo_pickup` (0x580420) when the key is empty. The shipped single-player weapon files leave ammoPickupSound empty (only the BAR sets one), so every ammo-only pickup plays `weap_ammo_pickup`. Implemented in `pickupSoundAlias`; both the touch path and the use key (event 0x90) play it. A key naming an alias that is not loaded falls back too (table +0x1c is the lookup of the pickupSound key, set at 0x4b49e9; +0x20 the lookup of ammoPickupSound, 0x4b3b9d). TODO(spec): the grenade pickup (0x53f0a0) and health items (0x521020) raise the same event with their own item index and are not covered here.

### Grenade and health item pickups

The generic item table (0x5a66f8, stride 0x2c, field +4 = the pickup sound name) also lists four non-weapon items from index 129 on: `item_ammo_stielhandgranate_open` / `_closed` (type 2, Touch_Item branch 0x521020, pickup sound `grenade_pickup`) and `item_health_small` / `item_health_large` (type 3, branch 0x521850, `health_pickup_small` / `health_pickup_large`). The type-clearing loop 0x4dc280..0x4dc28e only covers entries 1..128, so these four keep their types, and their pickup raises event 0x90 with the table index (129..132), which the client handler 0x4bad52 maps through the same sound table (+0x1c = lookup of the entry's sound name, 0x4b4960). They are not reachable in single player, though: no shipped map entity uses any of those four classnames (the only item entities besides weapons are three `item_health` ones in trainyard, and the script `spawn("item_health")` in the spawner script, which are not table names and are rejected like any unknown item), the grenade powerup setup in the load script is commented out, and the level script's lookups for `item_health_large` find nothing. The port therefore spawns no such items; a dropped grenade bag is a weapon item and goes through Pickup_Weapon, so it plays `weap_pickup` / `weap_ammo_pickup` like any weapon (tests/test_itempickup.cpp). `pickupgrenade` (0x53f0a0) is unrelated: it puts a grenade in an AI's hand.

## Interface sounds during a level

The pause menu (and every in-game menu) plays the interface rows of the alias tables: `mouse_over`, `mouse_click` and the
menu's `soundLoop` music (`music_mainmenu`). Those rows carry the loadspec `menu`, so a plain load for a level name does not
include them. Every level start therefore loads two sets: the level's rows and the `menu` rows (`SoundAliases::loadLevel`).
This applies to the first map of a session as well as to restarts and level changes. Loading only the level's rows on a direct
start (`iw2view <main> trainyard`) left the pause menu silent ("menu loop music_mainmenu not started" in the log) until the first
restart reloaded the tables. Covered by `tests/test_sound.cpp` (needs IW2_MAIN).

## Ambient on a network client

A network client takes the level's track from configstring 3 of the server: first the value in the gamestate (the map's
`ambienttrack` as `n\<alias>`, or what `ambientPlay` set), then its changes. `n\<alias>\t\<time>` plays the alias; the fade
is the time minus the server time, 0 when that has passed (a client joining later hears the track at full volume), as the SP
client's consumer 0x4a3380 computes it (see `ambientplay` above). The same alias keeps playing, another fades the old track
out and itself in, as in the `ambient_play` handling above. The SP client ignores a value without `n` (0x44308e), so
`ambientstop` stops nothing there; the network client stops the track on such a value (`t\<time>`). TODO(spec): the MP
client's consumer of configstring 3 is not read; no shipped script calls `ambientstop`, so the two cannot be told apart in
play. `netgame::AmbientConfigTracker` reads the value and `audio::ClientSoundHandles` keeps the voice; the voice ends with
every other at a disconnect and a level load (`Mixer::stopAll`, docs/spec/mp.md "Leaving the game"), and the tracker is
cleared there so the next level's value starts its track. A listen server's own player gets the same track from the ambient
commands of its World, ended the same way.

## Stopping sounds (level load, disconnect, cinematics)

The stop-all routine (0x444730) takes a flag byte; a set bit keeps that part: 1 the reverb layers, 2 the music stream slot (32), 4 the two ambient stream slots (33, 34), 8 the 2D and 3D sample voices, 0x10 the channel-volume slots. With the flags clear it ends every sample voice and closes every open stream slot (music, ambient and the shared streams alike) at once, with no fade, deactivates reverb layers 1 and 2 (0x443fd0 with a fade of 0, which the routine clamps to 1 ms) and clears volume slots 1..4. Music started with `musicplay` and the ambient track live in stream slots, so they are not exempt: no part of the level-end flow keeps them. The port implements this as `Mixer::stopAll(flags)`.

Callers with flags 0 on the paths a level can end by:

- Map load: the client load driver (0x449340) calls the connection reset 0x40c9c0 right after it has recorded the map name (0x40ce90); it sets the master fade (snd_fade state 0x793a28 / 0x793a2c / 0x793a30) to target 0 with a rate that reaches it within a millisecond, then runs the stop-all. The cgame init (0x4a5c10, at 0x4a5cc7) runs it again for the new level, after the server has spawned it. The load end (0x4a3f10) sets the master fade back to target 1.0 at the same one-millisecond rate. Every level change goes through this load: `changelevel`, the next map after the victory screen (`nextlevel`), mission failed, loading a save, a map restart and the console `map` command. So music from the previous level cannot play on, and a `musicplay` of the new level's script starts a fresh track after the stop.
- Disconnect (the routine ending at 0x40e0f3): back to the front end.
- Cinematics (the play command 0x49e690): once the movie opened, the stop-all runs (0x49e752) and the master fade returns to full (0x49e75d); the stop routine of a cinematic (0x49e800, at 0x49e816) runs it again. A scripted `cinematic` between two levels therefore silences the previous level's music before the next map is even requested. A movie that fails to open stops nothing.

Other callers use other flags and are not part of a level end: 0x446110 (flags 6, keeps music and ambient) and 0x41f4a0 (flags 8, streams only); their triggers were not identified.

The victory screen does not stop anything (`openvictoryscreen` only makes the music channel non-pausable, so the level-end theme keeps playing under it); the track ends when the next map's load runs the stop-all.

An open menu's `soundLoop` survives the stop-all because Menu_Paint re-submits it every frame (0x4cf92c, 0x4cfb40, 0x4cfd20 through 0x40fff0 and 0x4423d0): the main menu, open behind the start-up movies, is heard again on the first frame after them. iw2view does the same with `MenuStack::resumeLoop`.

Port notes: iw2view calls the stop-all at the start of the load (before the old world is replaced, so it also drops its stored voice handles for music, ambient, menu loop, shell shock loop and heartbeat), on disconnect and around a cinematic. The load-start master fade to 0 is not modelled: the load is synchronous and the fade is set back to 1 at the load end. TODO(spec): the natural end of a movie was not traced to the stop routine 0x49e800 (the skip path was not either); the port stops all sounds at either end.

## Loops of a freed entity

Every looping sound an entity owns ends with the entity. The client replays an entity's loop (`playloopsound`, entity state ent+6) only while the entity is in its snapshot (re-player 0x4aaf90), and the free G_FreeEntity (0x4d7c30) resets that state, so a deleted bomb stops ticking and a deleted brush model stops humming. The same holds for the sounds the engine itself attaches to an entity: the idle and engine voices and the turret-spin voice of a vehicle (0x510be0) and the fire loop of a mounted MG (0x51b320, entity loop index set from `loopFireSound`).

Bug seen on crossroads (patch 1.3 behavior, openiw2 v0.4.0): after the tiger is destroyed the MG sound kept playing. The tank script (`_tank.gsc` around line 824-838) shuts the MG down on the tank's death with `setmode("manual")`, clears its target and deletes it. The delete cancelled only the script loop (`$loopsound`); the MG's own fire loop voice (`TurretState::loopHandle`) was started by the turret think and nobody stopped it once the entity no longer thought, so it played on at its last origin. A vehicle that is deleted (or freed by the engine) while alive had the same hole for its idle / engine / spin voices, which `updateVehicleEngineSound` only stops while the vehicle still thinks.

Behavior: any entity free (script `delete`, the engine's free, an object marked freed by the multiplayer paths, checked by the end-of-frame sweep) stops the entity's script loop, its sound_blend voice, a vehicle's idle / engine / spin voices and a turret's fire loop. A vehicle that is only destroyed (not freed) already stops its voices through `freevehicle` and the health check. The turret's fire countdown keeps running while the entity thinks, so a gunner's death ends the loop with the stop sound after the countdown, unchanged. Freeing only the vehicle does not free its MG: the MG belongs to the script, which deletes it on the death notify. TODO(spec): the free order of the exe's loop entities for entities created by the engine (sound helper entities, 0x52f6f0) is not re-verified; the port ends their voices with the owner.
Implemented in `World::stopEntitySounds`; test: tests/test_vehsound.cpp (crossroads tiger and its MG shot and deleted, a freed mounted MG).

## Listener

VAs in the patch 1.3 MP executable. The listener setter (0x44c6a0) stores an origin (0xc94f74), a 3 x 3 axis (0xc94f80)
and the client number (0xc94fa4) and marks the listener as set. The client's frame calls it (0x4d005b..0x4d0072) after
the view is computed, with the refdef's view origin (0x1516608) and axis (0x1516614) and the snapshot player state's
clientNum: the listener is the drawn view. In a killcam the drawn view is the followed client's eye (docs/spec/mp-hud.md
"What the killcam client draws"), so the replayed shots and every other positioned sound are heard from the killer's
place and facing; after it the view, and with it the listener, is the own one again. A second call (0x4df374), with an origin and axis
built from another structure, is not decoded (TODO(spec)).
openiw2: iw2view set the listener from the live (dead) view before the killcam camera replaced it, so a killcam was heard
from the victim's body. The listener now follows the killcam camera on every rendered frame of a killcam, and the first
live frame after it puts it back (`KillcamListener`, src/game/killcamlistener.h). Test: tests/test_mpkillcam.cpp.


## A death cuts the speaker's voice (OpenIW2 choice)

What the original does. VAs in the patch 1.3 SP executable unless the MP executable is named.
- The client sound code has no routine that stops the sounds of one owner on all channels. The only per-owner stop is the channel
  exclusivity of the generic play (SP 0x441b50 from 0x44252c, MP 0x44cd50 from 0x44d730): a new sound on a channel other than auto /
  auto2d / menu, without a secondary alias, stops the same owner's sounds of that channel. The other loops over the slot owners are
  the loop refresh (SP 0x441f80, MP 0x44d180), the pause handling (0x442ac1..), the save of the sound state (0x4451b0) and the
  table clears after the stop-all (SP 0x42f0d7 / 0x444d30, MP 0x435356 / 0x435450 / 0x44ff50). The MP position update of a playing
  voice (0x4b8440, 0x4b86a0 -> 0x44c800) moves it with its owner entity and never ends it.
- The MP obituary handler (MP 0x4e03f0) prints the kill line and the centre print only. No MP sound alias is a pain or death
  voice and no shipped MP script plays one; the MP shouts are the quick messages, `playSound` on the player
  (`_quickmessages.gsc:734`, `:746`), channel voice. So in multiplayer a quick message plays to its end after its speaker died,
  following his entity.
- In single player an actor's death plays a death cry through `face.gsc` (`death.gsc:102`, `death.gsc:236-242`), a `generic_death_*`
  alias on channel voice; its start stops the actor's running voice line by the channel exclusivity above. The battle chatter rows
  are channel voice too. The pain rows are channel auto and are not cut. `death.gsc:41-46` clears the talking filler of the face.

OpenIW2 behavior (a deliberate deviation): when an entity dies, every voice-channel sound it speaks stops at once, and in
multiplayer its talking face (docs/spec/facial.md "OpenIW2 extra: MP talking faces") closes. This holds for humans and bots alike
(quick messages, bot chatter, SP dialogue and chatter), in SP and MP, on the listen server and on a network client:
- SP: at the lethal hit of an actor or the player in the damage path, before the "death" notify, so the SP death cry (started
  later by the death animscript) still plays.
- MP game world (listen server): at the start of the player death path (MP death 0x810175a in the Linux dedicated server, `suicide`
  and the bots' own deaths included).
- MP network client: at the obituary of the victim's client (the server sends one for every player death).
Only voice-channel aliases are tracked, per speaker (the sound's entity; on a network client the speaker the server's event names).
The lines a killcam replays are not tracked: the killcam end stops them (docs/spec/mp-hud.md "Script sounds in the killcam").
Pain sounds (channel auto) are not cut, as in the original. A pending `playsound` notify of the stopped line still fires at the
line's planned end. Implemented in `World::stopSpeakerVoices` (src/game/sounds.cpp). Tests: tests/test_mptalk.cpp (listen-server
quick messages and a bot death, network-client obituary), tests/test_facialanim.cpp (breakout: Price killed during a line).
