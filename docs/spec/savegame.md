# Savegames and campaign progress (clean-room notes)

Sources: `CoD2SP_s.exe` disassembly (VAs below), the shipped `maps/_endmission.gsc` and `ui/mission_select/*.menu` (read at runtime from
the iwds, not copied here). Status key: PROVEN = read from code/data, TODO(spec) = not decoded.

## 1. Campaign progress = archived dvars (PROVEN, implemented)

| Dvar | Type | Default | Registered | Meaning |
|---|---|---|---|---|
| `mis_01`..`mis_10` | int, 0..20, flags 0x1001 (archive) | 0 | 0x4d02b4..0x4d0540 | per mission (index = mission offset + 1): 0 locked, n = n levels unlocked, `lowestSkill + 9` (10..13) once all levels are completed |
| `mis_none` | int | 0 | same block | always 0; menu level slots beyond a mission's level count test it |
| `mis_difficulty` | string, 50 chars | `"0"` x 50 (0x581aa0) | ~0x4d05a3..0x4d05d1 | char `5*offset + level` = skill + 1 of the best completed run (0 = not done) |
| `ui_nextMission` | saved cvar | | set by `_endmission.gsc` | 1 = next level follows, 0 = mission done, 2 = campaign finished (victory screen) |

`setmissioncvar(name, value)` (0x4f40b0): `name` must be `mis_01`..`mis_10` or `mis_difficulty` (table 0x5a974c, else script error
"Invalid mission dvar name"); the dvar must exist ("valid name, but was not found"); an int dvar (type 5) takes the int argument,
a string dvar (type 7) the string argument, other types raise "valid name, but invalid type". `setsavedcvar` (0x4ec6b0) sets a plain cvar.

Dvar names compare case-insensitively (lookup 0x431260 -> compare 0x43f6d0); `_endmission.gsc` reads `g_gameSkill` for `g_gameskill`.

Level-end flow (`maps/_endmission.gsc` `nextmission`, run by the level script at the end): `levelEndSave` (maps/_utility.gsc:140: returns when the mission failed, a save is already running or the player is dead; otherwise it
writes the autosave named `levelend` with the AUTOSAVE_AUTOSAVE description and the `autosave_<script>start` level shot, i.e. the file
`autosave/<map>-levelend` by the name rule of section 3), `setLevelCompleted` (mis_difficulty), `updateMissionDvar` (mis_NN), `unlockMissions` (a mission with all prerequisite
missions completed gets `mis_NN = 1`), then `missionsuccess` / `cinematic` -> level change. The mission-select menu shows a mission when
`mis_NN` is non-zero (`MISSION_NN_SHOW_DVAR`) and a level slot via `dvarTest mis_NN showDvar { ... }`.

Persistence: archived dvars are written to `players/<profile>/config.cfg` as `seta name "value"`. openiw2: script writes in the world
are copied into the profile cvars by iw2view every frame (mis_01..mis_10, mis_difficulty) and the file is rewritten. Verified end to end:
moscow `nextmission` at skill 1 gives `mis_01=2`, `mis_difficulty[0]='2'`; demolition `nextmission` then gives `mis_01=11`, `mis_02=1`,
`mis_03=1` (Egypt offset 1 and Not One Step Backwards offset 2 unlocked) and the relaunched mission select shows them enabled. A new game runs `set mis_01 1` (main menu) before loading the first level.

## 2. Savegame files

- `sv_lastSaveGame` is registered with flags 0x1001 (archived, 0x449d78), so it survives a restart in the profile's config.cfg;
  `sv_saveOnStartMap` (0x449da6, default 0, flags 0x1404, global 0x825534). Its two readers (0x449300 and the level start 0x4499ee, which also
  needs byte 0x1b15ac0 clear) queue an autosave request of type 1 with flags 6 and the description `Start Level Save` under the name held in
  ebx (0x44a140, then the queue is processed at once with 0x44a230). The level setup `maps/_load.gsc:45` sets it with `setsavedcvar` to true on every map except `credits`, so
  in the original every started map gets this start save. openiw2 does not honour the dvar; its level-start autosave comes from the scripts'
  `levelStartSave` (maps/_utility.gsc:109, which saves as `levelstart`), so the engine start save is not reproduced. Byte 0x1b15ac0 is the flag `issaverecentlyloaded` (0x4f3da0) returns: a load sets it (0x4e5518, 0x4e6fe7), a new game clears it (0x4d4b39), so a level started from a save does not take the start save. The description pushed at 0x449a13 is `Start Level Save` and the image name (0x56cd07) is empty. TODO(spec): which name ebx holds (a stack buffer of the caller).
- Path: `save/<name>.svg` (reader format 0x5812ec; writer `save\%s.svg` 0x5837c8, built by 0x4e02b0 with the name rule below), screenshot
  `save/<name>.jpg` (0x5812c4). The dvar `sv_lastSaveGame` (0x5799d4, global 0x8254a4) names the last committed save; `loadgame_continue`
  loads it. Autosaves use the `autosave` prefix (0x5810fc), `ui_savegameListAutosave` toggles their listing.
- Name rule (0x4e02e0..0x4e0345): shorter than 64 characters; letters, digits, `_`, `-`; `/` and `\` handled as in `ui::saveFileName`.
  Errors: "filename '%s' is too long", "invalid character (%c)... Must use alphanumeric characters only".
- "internal" names (0x44a2f0, PROVEN): a name is internal when any of its path segments (start of the string, or right after a `/` or `\`)
  begins with `internal` (8 characters, case-insensitive compare 0x43f6d0) followed by `/`. Internal saves never become `sv_lastSaveGame`
  (0x4e055e, 0x4d56a9) and are used by the snd/vid restart (section 4).

### 2.1 File layout (PROVEN: writer 0x4e01f0, reader 0x4d5270)

    +0x000  header, 0x4d8 bytes (2.2)
    +0x4d8  body: zlib 1.1.4 deflate stream of the serialised game state (size = header +0x4d4)
    ...     only when the script debug flag 0x9bef12 is set: dword n, then n x (dword len, len bytes) of the
            script source buffers that are flagged (0x462500); release builds leave it 0

- The body is built in a memory file of capacity 0x280000 bytes (2.5 MB; 0x4e3f0c), state 3 while writing, 4 when complete. The compressor
  0x4d51c0 -> 0x48fc10 (zlib 1.1.4, "deflate 1.1.4" is embedded; 0x48fc10 = init with level 1 (pushed at 0x4d51e5), one deflate call with flush 4 (finish) that must return 1 (stream end), end) writes into 0x1895070 with an output
  bound of `n + 13 - (int)(n * -0.001)` (float 0x5920c8 = -0.001), logging "SaveMemory_CreateCompressedSaveGame: Compressed %d bytes (of %d
  bytes) into %d bytes". The loader inflates with 0x4956b0 ("SaveMemory_DecompressLoad: decompress failed.").
- Writing (0x4d56f0 -> 0x4e03b0 -> 0x4e01f0): the header is copied, +0x4d4 set to the compressed size, then header and body are written to
  `save\temp.svg` (0x5838b4) and the result moved to the final name (0x41cda0 path; failures send `gamesavefailed` and the
  `GAME_SAVE_INSUFFICIENT_FREE_DISK` error). Client commands: `gamesavestart` before, `gamesaved` after.
- Screenshot: the commit 0x4e0502..0x4e0552 tests `header +0x4a8` and then the ADDRESS `header + 0x320` (`lea 0x320(%ebx),%ecx; test %ecx,%ecx;
  jne`), which is never zero, so `screenshotJPEG savegame save/%s` (0x5837a8) is dead code in 1.3: no `.jpg` is written.
- Loading (0x4d5270): open (`G_LoadGame: savegame '%s' not found`), read 0x4d8 header bytes (`bad read`), version must be 0x99 (`wrong version
  (%i, should be %i)`), compressed size +0x4d4 <= 0x280000, read the body, re-registers `ui_campaign` and prints "Save game build number: %s"
  (+0x120) / "Save game changelist: %s" (+0x1a0). `header +0x04` must equal the bsp checksum argument ("the bsp file has changed since the
  game was saved"). The three script fingerprint dwords (+0x14 = [0x9bef44], +0x18 = [0x82d720], +0x1c = [0x9bef54] - [0x9bef50]) are compared
  with the running values; a mismatch sets the runtime byte `header +0x11`, which G_InitGame turns into the error "Save game saved with
  different script files" (0x4d9af2; with 0x4d9800 "Script function count mismatch"). Uncompressed size +0x4d0 <= 0x280000.
- Every load failure above is a drop error: the text is formatted by 0x4e07f0 and raised with kind 1 through 0x42c7f0, which unwinds
  the frame. The error frame 0x42c4f0 fills `com_errorMessage` with the text and `com_errorTitle` with `MENU_ERROR` (0x42c3b0; `MENU_NOTICE`
  only for a server disconnect or a notice key), prints the text once between two lines of asterisks (`ERROR: %s`, string 0x576190) and
  disconnects; with `com_errorMessage` set the UI opens `error_popmenu` over the main menu (UI_SetActiveMenu(1), 0x4c65cb..0x4c65e3).
  So one load attempt gives one console line and a dialog the player has to close before trying again. openiw2: a failed `loadgame` /
  `loadgame_continue` from the menu (e.g. the resume popup's "yes", which runs `loadgame_continue`) prints the banner once
  (`game::loadErrorBanner`), leaves a running level and opens `error_popmenu` over the single-player main menu
  (`netgame::dropErrorDialog`). Without the dialog nothing showed the failure and a player clicked the resume button again and again,
  each click printing the line once more. The openiw2 restart after a death with an unusable save (docs/spec/campaign.md) stays.
  The messages openiw2 raises for its own container ("openiw2 save format ...", "not an openiw2 save") have no counterpart in the original, which cannot read this body; they are openiw2's own texts.

### 2.2 Header (0x4d8 bytes; built by 0x4d4f70, the save state keeps it at +0x1c)

| Offset | Size | Content | Evidence |
|---|---|---|---|
| +0x000 | dword | version 0x99 | 0x4d4fa3; loader 0x4d5270; list 0x4c44a0 accepts 0x75..0x99 |
| +0x004 | dword | bsp checksum (G_WriteGame argument) | 0x4d504b; loader "bsp file has changed" |
| +0x008 | dword | checksum of the uncompressed body, 0x43bc30(buffer, size): the MD4 digest of the buffer (state init 67452301 efcdab89 98badcfe 10325476, update 0x43b3f0, finish 0x43b490; three rounds with the constants 0x5a827999 and 0x6ed9eba1, no sine table), folded to one dword by XOR of its four words. openiw2 writes its own body format and checks it with a CRC-32 instead | 0x4d504e |
| +0x00c | dword | save id (pending-save +0x180, section 4) | 0x4d4fe5 |
| +0x010 | byte | runtime only: set to 1 by the loader | 0x4d5270 local_4c8 |
| +0x011 | byte | runtime only: script files differ (see above) | 0x4d5270 |
| +0x014 | dword | script fingerprint [0x9bef44] | 0x4d5062 |
| +0x018 | dword | script fingerprint [0x82d720] | 0x4d5065 |
| +0x01c | dword | script fingerprint [0x9bef54] - [0x9bef50] | 0x4d5078 |
| +0x020 | 0x100 | `mapname` dvar | 0x4d4ff5 |
| +0x120 | 0x80 | `"%s %s"` of the build `pc_1.3_1_1` and the build date `Thu Mar 30 2006 07:35:42PM` | 0x4d500e |
| +0x1a0 | 0x80 | changelist: empty string in 1.3 | 0x4d503a |
| +0x220 | 0x100 | `ui_campaign` dvar (registered with default `american`, flags 0x1400) | 0x4d50c3 |
| +0x320 | 0x40 | screenshot/image name (script `savegame` 3rd argument, default `$default`) | 0x4d50d9, 0x44a0fc |
| +0x360 | 0x100 | description (script `savegame` 2nd argument); the list shows it, empty = the map name | 0x4d5115, 0x44a0e3 |
| +0x460 | 0x40 | save name (built file name, without `save\` / `.svg`) | 0x4d50f8 |
| +0x4a0 | dword | health percent: `100 * health / maxhealth` converted to int by 0x565994 (float-to-int helper), clamped to 1..100; 1 when either is 0. health = player entity +0x13c ([0x1b1603c]; `savegame` refuses while it is <= 0, "Attempting to save while dead"), max = its client +0x8624 | 0x4d5126..0x4d5173 |
| +0x4a4 | dword | `g_gameskill` (dvar global 0x1c13f7c, registered 0x4d868f) | 0x4d5182 |
| +0x4a8 | byte | 1 when the save type is 0 (a non-autosave), else 0 | 0x4d4f97 |
| +0x4a9 | byte | do-not-record flag: when 0 (always from G_WriteGame) and the name is not internal, the commit sets `sv_lastSaveGame` | 0x4d4f9d, 0x4e0554 |
| +0x4ac | 9 dwords | `struct tm` of the save time (0x427cd0) | 0x4d5188 |
| +0x4d0 | dword | uncompressed body size | 0x4d5192 |
| +0x4d4 | dword | compressed body size (written by 0x4e01f0) | 0x4e026e |

### 2.3 Body: section order of the original (PROVEN order; the inner layouts are raw dumps of the original's structures)

G_WriteGame (0x4e3ef0, "G_WriteGame '%s' '%s'") resets the memory file and writes:

1. 0x462440: two bytes, the script debug flags [0x9bef12], [0x9bef13].
2. 0x4e3070: dword count [0x1cbad9c], then for i = 1..count a byte length and the characters of the name that is the first field of entry i of
   the pointer table 0x1c64548: the weapon definitions. Cgame 0x4a76b0 indexes it with the current weapon after a range check against that count and a test of the owned-weapon bits, and reads a weapon field at +0x1c8; the count is cleared with the weapons at 0x448778 / 0x4a3f54. So this block is the weapon names. Then
   0x4e2c60: a dword count (patched afterwards) and one 0x4e0ac0 string record for each non-zero slot 1..0x84 of 0x1c90988; the table is written by G_RegisterWeapon (0x522bb7), so these are the registered item-weapon entries. The loader
   0x4e4380 reads the count and names and resolves them as weapons ("Weapon index mismatch for '%s'").
   Then 0x4e2b50: nine configstrings (0x4e2740, which names `SV_GetConfigstring`).
3. 0x4e31c0 (game state):
   - dword 0x12345678 placeholder, patched to the size of the level block; dword 0x12345678; level dwords [0x1c60534], [0x1c60530],
     [0x1c61070], words [0x1c610b0], [0x1c610b2], dwords [0x1c60fe0], [0x1c60fec], [0x1c60ff0], [0x1c60fe4], [0x1c60fe8], 0x40 bytes
     0x1c57d88, dword [0x1c61058] (the radius-damage ignore flag).
   - 0x4e2e00: the SAVED dvars as text: 0x433200(buffer, mask 0x400) walks the dvar hash table 0x7805d0 and, for every dvar with
     `flags & 0x400`, appends `name\0value\0` (value text 0x42fe80); written as a dword length, then the text (first call measures).
     So only flag-0x400 dvars come back with a save: `ui_campaign` (flags 0x1400) does, the campaign dvars `mis_*` (0x1001) do not.
   - 0x8000 bytes of 0x1cb2c00; dwords [0x1c61034], [0x1c61038], [0x1c61050]; the values of the dvars `g_gameskill` (0x1c13f7c),
     [0x1c13f88], [0x1c13f34].
   - 0x515570: 0x28 bytes of 0x1c8d990 (path code state); 0x402d60; patch of the first size.
   - 0x461810: script VM state (globals 0x9bef24..0x9bef58, the variable tables).
   - 0x4e2370, 0x4e25e0 (bad places 0x1c90e00).
   - dword [0x1c6050c]; dword 0x1fc (entity size); for each of the 0x800 entities (0x1b15f00, stride 0x1fc) in use (byte +0xa4):
     dword index, then 0x4e1a30 (field-table writer 0x4e1540); dword -1.
   - dword 0x86b8 (client size); the single client with state 2 (+0x85c0): dword index, 0x4e17c0; dword -1.
   - dword 0x21a4; 32 actors 0x4e1d20. dword 0x44; 33 sentients 0x4e1ef0. dword 0x244; 64 vehicles 0x4e2050. 0x512640 (path nodes
     0x1c7fce0 / 0x1c8d984). dword 0xb4; 32 records 0x4e2210 (base [0x1c60524]).
   - 64 records of 0x1c7e5b0 (stride 32): dword + 24 bytes. dword [0x1c628b4] then that many 12-byte records of 0x1c610b4.
   - 0x4e2ce0 (level 0x1c60f60), 0x4b41b0 and 0x4afd40 (client game state 0xf48f../0xf79...), 0x4019e0, 0x44a450 (server 0x825508),
     two configstrings (0x4e2740); patch of the second size; dword 0x12345678; 0x461b50 (script VM threads).
   - Anim trees (0x47bba0, "MAX_ANIM_TREE_SIZE exceeded"): the 32 pointers at 0x1c7e52c, the 64 pointers at 0x1c7e5ac (stride 32) and
     entity +0x1f4 of every used entity; 0x4b4050 (`CG_SaveViewModelAnimTrees`); patch of the last size.
4. The header (0x4d4f70) is filled after the body, so +0x008 / +0x4d0 describe the finished body.

Not decoded, and not needed: the field tables behind 0x4e1540 (entities, clients, actors, ...), the VM writers 0x461810 / 0x461b50 and the cgame blocks.
They are raw images of the original's memory structures, which openiw2 does not have; a byte-compatible body is therefore out of reach.

## 3. Save requests, autosaves and the snd/vid restart (PROVEN)

- `savegame(name [, description [, image]])` (0x4f3a30): refuses while the player is dead (entity +0x13c <= 0, script error "Attempting
  to save while dead"); empty name = `auto`; `levelstart` (case-insensitive) -> file `autosave\<mapname>`, else `autosave\<mapname>-<name>`
  (0x586214 / 0x586204, 64 characters); description default "", image default `$default`. It queues a request of type 1 (autosave) with
  flags 2 (commit) and clears the byte 0x1b15ac1.
- Queue (0x44a140, 3 entries of 0x18c bytes at 0x825538, count 0x8259dc): -1 and "savegame request ignored" while `g_reloading` is set
  (script error "Attempting to save during a restart."); a type-1 request when one was already queued this frame (byte 0x8259e0) -> -2
  ("Multiple Autosaves attempted in same frame", script error "Attempting to save multiple times in a single frame."); a full queue -> -3
  ("Pending Saves limit exceeded"). Entry (0x44a0c0): +0x000 name (63), +0x040 description (255), +0x140 image (63), +0x180 save id
  (type 1: ++[0x1b15ac4], else 0), +0x184 type, +0x188 flags. Returns the save id.
- Processing (0x44a230, once per server frame): nothing while `g_reloading` is set (the queue stays); otherwise each entry is written
  (0x4e4050 -> G_WriteGame; flags & 2 commits, & 6 writes the file) and then 0x44a050 checks its name; the queue and the per-frame
  autosave byte are cleared.
- snd/vid restart while a level runs (`vid_restart` 0x40cd10, `snd_restart` 0x40ce30): when `sv_running` (dvar global 0x747f04,
  registered at 0x42e0f6 with flags 0x1040) is set the command queues a save named `internal/vid_restart` / `internal/snd_restart` (type 0, flags 4, empty description and image)
  instead of restarting. After that save is written 0x44a050 prints "Game saved for vid_restart" / "Game saved for snd_restart" and adds
  `disconnect;vid_restart;loadgame internal/vid_restart` / `disconnect;snd_restart;loadgame internal/snd_restart` to the command buffer:
  the level is saved, the subsystem restarts with no level loaded, and the save is loaded back. Without a level, `snd_restart` restarts
  the sound system (0x444c20, 0x444900) and then runs the `vid_restart` body (`jmp 0x40cd10`).

## 4. Player profile load and the profile list (PROVEN)

- `loadPlayerProfile` uiScript (0x4c4f10): when `ui_playerProfileSelected` is not empty, 0x4274a0 with that name: nothing when it equals
  `com_playerProfile` (case-insensitive) or the profile does not exist (0x4273c0); otherwise the name is written to `players/active.txt`,
  the console command `disconnect` runs, the dvars are reset (0x4333d0(-1, 1)), the profile's `config.cfg` is executed (0x427460), 0x42de10
  runs, and when any registered dvar's value at +8 differs from its value at +0xc (walk of the dvar list 0x7805c4 in 0x4331c0, compare by type
  0x430d70; our reading: current vs latched) the command `snd_restart` is queued. No `vid_restart` is issued (the only `vid_restart;` of the
  UI scripts belongs to `RunMod`, 0x4c5b77).
- `addPlayerProfiles` (0x4c4b80): count 0x11071b0 = 0, ascending flag 0x11072b4 = 1, lists the directories of `players` (0x41dfc0) and
  appends EVERY one to the 64-slot array 0x11071b4: the add loop has no cap (more than 64 directories would overrun the array). The cap
  lives in `createPlayerProfile` (0x4c4d20): count == 0x40 opens `profile_create_too_many_popmenu` (0x4c4d73). The names are sorted with
  the comparator 0x4c4ab0 into the index array 0x11072b8 and `ui_playerProfileCount` is set. (Correction: an earlier note called
  0x4c4c1c..0x4c4cec the savegame list sort; it is this profile list.)

## 5. openiw2 savegame container (implementation choice)

The original body cannot be reproduced (section 2.3), so openiw2 writes its own body behind the original header:

- Header: the 0x4d8-byte layout of 2.2 with version 0x99, so the save list (FEEDER_SAVEGAMES) shows our saves exactly like original ones.
  openiw2 fills +0x004 with the CRC-32 of the bsp file, +0x008 with the CRC-32 of the uncompressed body (not the 0x43bc30 algorithm),
  +0x00c save id, +0x020 map, +0x120 `openiw2`, +0x220 `ui_campaign`, +0x320 image, +0x360 description, +0x460 name, +0x4a0 health percent
  as above, +0x4a4 `g_gameskill`, +0x4a8 type == 0, +0x4ac local time, +0x4d0 / +0x4d4 sizes. The fingerprint dwords +0x14..+0x1c are 0.
- Body: zlib deflate of an openiw2 stream that starts with the magic `OIW2SAVE` and a format version (src/game/savestate.h); an original
  body does not start with it after inflating, and the loader refuses such a file with "not an openiw2 save". Size limits: the
  compressed size keeps G_LoadGame's 0x280000; the uncompressed openiw2 stream is allowed up to 64 MB (our stream is more verbose than
  the original's raw images, e.g. toujane after 5 s is about 3 MB raw / 0.2 MB compressed).
- Format 7 adds the corpse table (64 entity numbers, docs/spec/ai.md "Corpse limit"). Format 8 adds the queued touch records (docs/spec/ai.md, stage 3); formats 1 and 3 to 7 still load.
- Format 16 records how the script files were compiled. A thread frame saves a pc, an index into the instruction list its function compiled to, and that list depends on the developer_script dvar (a bool, default 0, read when a file is compiled): with it off every `/# #/` block and every statement calling a developer-only built-in (println, assert, ...) compiles to nothing, so the same source gives a shorter list (docs/spec/gsc.md "Developer-only built-ins"). openiw2 therefore writes, before the function names, the mode of every loaded file (sorted by path), and a load compiles those files in the saved mode whatever the dvar says now; a file the save does not list uses the dvar. Each frame also stores its function's instruction count, and a load that finds a different count refuses the save ("thread frame does not match the script code") instead of resuming at a shifted pc. Without this a save made in one mode and loaded in the other resumed threads in the middle of other statements: a `waittill` whose operands were popped from a shorter stack gave "stack underflow", and a callback test that had been skipped became a call through undefined. Older saves carry no list: formats up to 12 and the format-15 saves of builds that compiled every developer statement (no developer_script entry in their cvar list) are loaded with every file in mode on; a format-15 save that has the entry uses its saved value for every file. TODO(spec): a save loaded in mode on runs the shipped asserts and prints for the rest of that level (a failing assert ends its thread with a script error), and its later saves keep the mode.
- Format 13 adds the precacheshellshock names (the shell shock config-string table, `precacheshellshock` 0x4f35e0; the records are re-read from the shock files on a load). A thread resumed from a save does not run the level script's precache calls again, so without the table `shellshock` raised "not precached" for a name the script had precached before the save (maps/_utility.gsc:1403-1409 precaches "default" in the load phase and uses it when the player dies). Saves of formats 1 to 12 have no table and the stream holds nothing the names could be rebuilt from, so a shell shock after loading one still fails for a name the level script precached before the save (a fact of the old format, not an open question).
- Format 16 adds three actor fields the original keeps in the actor struct it writes whole: the alive flag (+0x25c, cleared by the die
  callback 0x4ff530), the traverse animscript key (+0x208, copied from the begin node by 0x543760) and the traverse mode (+0x210). The
  state stack was already saved, so an actor saved in the negotiation state (9) came back without its key and ran
  `animscripts/traverse/` with an empty name ("script not found"); a dying actor came back counted as alive. Older formats derive the
  alive flag from the death state on the stack; their traverse key is not in the stream and stays lost.
- Format 19 adds three things. The movement block ends with the view yaw the last step left (player state +0xec, the prone turn pushes a blocked view back toward it); a format 18 block reads it as its saved view yaw. The setshadowhint bits of each entity (entity state +0x10 bits 0x2000..0xe000, 0x4ef700): the original writes the entity state whole, so the hint survives a load there; formats 18 and older load with the default hint. Then the fog transition: a fog blend still running at save time (the source record and the blend's start and end as offsets from the level time) resumes after the load. The original archives only the gfx fog records and the selected index (docs/spec/render-hints.md "Fog across a savegame load"), so resuming the blend is an openiw2 choice; a format 18 save, or a save made after the blend ended, makes the target record current at once as before.
- Format 18 adds the client movement state, see "Client movement state" below. Formats 1 and 3 to 17 still load; a save of format 17 or older gives no state and the front end starts as it did before (standing, at rest, with the spawn slide).
- Format 17 writes a freed entity as its identity only (number, classname, kind flags, its removed script object, then a set
  "freed" flag) and nothing else. The original writes only the entities in use (byte +0xa4, section 3 above), so a freed
  entity's state never comes back; openiw2 keeps freed entities in its list (numbers are not reused, unlike the original's
  0x800 slots), and wrote the whole record for each of them, an actor's full animation tree included (about 100 KB). A long
  level that kills and converts hundreds of actors (toujane_ride) thus wrote saves of more than 200 MB raw, past the 64 MB
  limit of the loader. A loaded freed entity, and every entity freed during play at the next script frame end, also drops its
  animation state, attachments and scripted placement (World::releaseFreedEntityState). Formats up to 16 still load with full
  records.
- The loader accepts formats 1 and 3 to 18 (`saveFormatLoadable`). Formats 13 and 14 were once left out of that list although the
  reader handles them, so such saves were refused with "openiw2 save format 14, expected 15".
- A load rebuilds the actors' predicted state stack (`ActorAi::predicted`, the copy the animscripted pop checks) from the saved stack; the original keeps it in the actor struct, which it writes whole (TODO(spec): not verified byte by byte). Without it a restored actor in the animscripted state could not pop it and re-entered animscripts/scripted main with no arguments ("expected an animation, got undefined", scripted.gsc:22).
- Contents (src/game/savestate.cpp): the script VM (objects, arrays, threads with frames, locals, stacks, references, wait/endon state,
  the woken-thread queue, time and id counters; functions by file + name) and the World state listed there. Cvars: openiw2 keeps
  no dvar flags, so it restores every saved cvar except `mis_*`, `sv_lastSaveGame`, `com_playerProfile` and `ai_corpseCount` (outside the 0x400 set,
  they keep their live values). The 0x400 set is complete for literal flag words: a scan of every register call in the 0x431xxx..0x432xxx band finds
  `sv_saveOnStartMap`, `cg_fov`, `cg_viewVehicleInfluence`, `cg_drawHUD`, `cg_hudCompassMaxRange`, `ui_campaign`, `ui_nextMission`, `g_speed`, `g_friendlyNameDist`,
  `g_friendlyfireDist`, `g_friendlyfireUseDist`, `g_friendlyfireUseTime`, and no flag word loaded into a register. Script dvars (setcvar, created with flags 0) are outside
  it; openiw2 restores them on purpose, see savestate.cpp. TODO(spec): what refills them after a load in a fresh process. Per-entity runtime that is
  rebuilt rather than restored (animation playback, AI state machine, paths, vehicles, turrets, missiles, perception) is listed as
  TODO(spec) in the header of savestate.cpp.
- Player on a turret: the saved player eFlags (0x300 bits), use state and each turret's in-use flag and owner are restored; the player's turret
  reference (ps+0x568) is rebound to the turret that names the player as owner, with its view clamp recomputed from the arcs. A save that says
  "on a turret" with no such turret drops the on-turret state. Without the rebind the client kept the turret view (fov 55, no gun, no way off).
  The original needs no rebind: the turret use (0x51db8d) stores the turret's entity NUMBER (the word at entity +8) in ps+0x568, and its readers
  (0x534ce6, 0x535141) multiply it by the entity stride to index the entity array. The field lies inside the client record that is saved whole
  (next paragraph) and is not one of the pointer fields the writer converts, so it comes back as the same number, and entity numbers are kept by the
  save. openiw2 holds a pointer instead of the number, hence the rebind.
- Client movement state (format 18). The original saves the client record whole: 0x4e17c0 copies the 0x86b8-byte client (the player state is
  its first part) and writes it delta-coded against a baseline; before that it clears the player-state event ring (client +0x80..+0xa4, the
  stores at 0x4e17e9..0x4e182f) and converts the two entity pointers at +0x8674 / +0x8678 to entity numbers; the loader 0x4e1910 (called from
  0x4e4fbf) reads the record back and does nothing else to it, so a load continues with the saved velocity, stance, view height and transition,
  pm flags and time, view angles and so on, and does not run the spawn (no spawn slide, no stand-up). openiw2's client state lives in the front
  end, not in the world, so the front end hands a copy to the world before each server frame and the save writes it after the world state:
  a presence byte, then velocity, on-ground, ladder state and surface normal, the jump state (flag, origin z, last jump stamp), pm_time, the
  stance and the view-height target, current view height and the running transition (start stamp, direction), lean, the aim-down-sights flags,
  the mantle state, the foliage stamp, the movement flags (backward, spawn slide, landing timer, prone aim latch), aim spread, bob cycle, the
  hold-breath flag, timer and scale, the prone body yaw, the smoothed horizontal velocity, and the view pitch and yaw. Time stamps are written
  as offsets from the client clock and re-based on load. Not saved, as in the original: the event ring (footsteps, jumps and landings are
  produced again by the moves that follow), the third-person animation events and the landing result that was already applied to health, and
  the per-command history (rebuilt by the next command). The origin comes from the player entity and the movement type from the link and
  health state, which the world restores itself. A load that finds the block restores these and skips the spawn slide; a save without it
  (format 17 or older, or a world no front end fed) keeps the old behaviour: standing, at rest, the origin and yaw of the player entity,
  the spawn slide of 100 ms.

## 6. Save/load menu drawing (FEEDER_SAVEGAMES, ui/save_load.menu)

- UI_SAVEGAME_SHOT (ownerdraw 258, handler 0x4c3c00, PROVEN): finds the selected row (0x4c3ba0, index map 0x1106db0); no selection ->
  material `unknownsave` (0x581340, registered via 0x617ac0). Otherwise the entry's +8 string (= header +0x320, the image name; script
  default `$default`) is registered (0x617ac4, cached by name in 0x11073d0 / handle 0x11073cc, case-insensitive compare); an empty name
  or a failed registration falls back to `unknownsave`. The quad covers the item rect (0x4d4790 with the ownerdraw's colour argument).
  A menu comment says that each save has its own picture under save/images/; that does not match 1.3: no per-save picture exists (section 2.1).
- UI_SAVEGAMENAME (262) and `textsavegame` items show the UI-state strings +0x31e / +0x41e that the feeder selection 0x4c6050 fills.
  TODO(spec): their draw handlers (font, wrapping of the multi-line detail text) are not decoded; openiw2 draws them with the item's
  text settings.
- openiw2 (apps/iw2view): saves are written to `IW2_SAVE_DIR` (default `<pref>/save`, the app's preference folder, when the binary
  runs from the application bundle; `<main dir>/save` for a development build), `save/autosave/` rows are listed as
  `autosave/<name>` while `ui_savegameListAutosave` is set (TODO(spec): the exe's directory walk), uiScripts `Loadgame` ("loadgame %s"
  of `ui_savegame`) and `DelSavegame` work, console `loadgame <name>` / `loadgame_continue` load a save, and a death / mission failure
  (loadgame_continue 0x4d9f90) loads `sv_lastSaveGame`, restarting the level only when no such save exists. `vid_restart` /
  `snd_restart` during a level follow section 3 (save `internal/<cmd>`, then `disconnect;<cmd>;loadgame internal/<cmd>`); the
  subsystem restart itself is not implemented (logged), so the visible effect is a save + reload of the level state.
