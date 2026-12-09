# Faces: lip movement and facial animation

Sources: the shipped scripts, animation trees, models and animations (cited as `file.gsc:line`), and static analysis of the
patch 1.3 SP executable, the patch 1.3 MP executable and the 1.3 Linux dedicated server. Addresses are VAs in the patch 1.3 SP
executable unless a line says otherwise.

## Summary

- The engine has no facial animation system. Neither executable holds a name for a jaw, lip or face bone, nor a "lip sync"
  feature: the only bone names in the code are tags (`tag_eye`, `tag_flash`, `tag_weapon_right` ...), `j_head` and `J_Spine4`.
  A face moves because an ordinary animation with tracks for the face bones plays in the entity's animation tree, and because
  the head model's bones are part of the entity's skeleton (docs/spec/xmodel.md "Attached models").
- Sound and animation are not coupled by the engine. Scripts start both and wait for the sound's end notify
  (docs/spec/sound.md "Battle chatter notify").
- SP faces are driven by `maps/_anim.gsc`, not by `animscripts/face.gsc`: the animation half of `face.gsc` is switched off in the
  shipped data.
- Original MP does not animate faces for speech. The MP tree has no face node and no script or code path adds one.
- OpenIW2 extra (not in the original): in MP a player's mouth moves while one of his voice lines plays ("MP talking faces" below).

## Data

- A character is a body model plus attached models (`character/*.gsc`): a head, a helmet or hat, gear. The head is attached
  without a tag. The face bones are in the head model only. `head_us_ranger_preston` has 26 bones: `j_spine4` (root), `j_neck`,
  `j_head`, `j_jaw`, `j_chin_skinroll`, `j_helmet`, `j_head_end`, `tag_eye`, and pairs or groups of `j_brow_*`, `j_cheek_*`,
  `j_eye_lid_*`, `j_eyeball_*`, `j_levator_*`, `j_lip_top_*`, `j_lip_bot_*`, `j_mouth_*`. The body model ends at `j_spine4`,
  `j_neck`, `j_head`; a helmet has `j_helmet` only.
- All 24 head models that the MP character scripts attach have `j_jaw` and the lip bones (`head_german_winter_jon` has no eye
  and brow bones).
- Animations with face tracks:
  - `generic_talker_allies` and `generic_talker_axis`: looping, 185 frames at 30 frames per second, 23 face bones; `j_jaw` has a
    rotation key on almost every frame. These are the generic "mouth is talking" loops.
  - 139 animations named `*_head` (of 3,670 shipped animations): one per scripted line, lip-synced to it by the animators. Most
    carry a `dialog` notetrack near the start (`bergstein_rnd_sc01_01_t2_head`: 240 frames, `dialog` at fraction 0.0375).
  - Full-body scripted animations with the face tracks baked in.
- `generic_human.atr` has these top-level nodes under the root: `combat_stand`, `notetracktest`, `notetracktest_looping`, `body`
  (line 15), `mortar`, `scripted_look_straight` (the `*_head` animations and the `generic_look*` set) and `scripted_talking`
  (`generic_talker_axis`, `generic_talker_allies`). There is no node named `facial`. That name exists only in 34
  `stalingrad_*.atr` trees which no script uses and whose `facial_*` animations are not shipped.
- The MP tree `multiplayer.atr` has `main` (`torso`, `legs`) and `turning` under the root, nothing for the face.
  `mp/playeranim.script` has no face command. 320 of the 326 MP player animations carry a `j_jaw` track; in 225 of them it is
  constant. The others (deaths, mantles, melee, grenade throws, reloads, the MG42 fire set) move the jaw as part of the body
  animation, and some idles animate the eyelids and eyeballs (`pb_stand_alert`). So original MP faces blink and grimace with
  the body animation; nothing in them follows speech.

## SP: what the scripts do

### `animscripts/face.gsc` (animation half is dead)

`anim.useFacialAnims` is set to false at `maps/_load.gsc:75` and `animscripts/init.gsc:37` and never set to true. With it false:

- `InitCharacterFace` (`face.gsc:7-21`) and `SetIdleFace` (`face.gsc:106-116`) return at once; `PlayIdleFace` (`face.gsc:177-180`)
  and the face animation chooser (`face.gsc:141`) too. `SetIdleFaceDelayed` (`face.gsc:97-102`) only stores a field and calls into
  battle chatter.
- `PlayFaceThread` (`face.gsc:186-208`) plays the sound and returns. With a notify string it calls `playsound` with a notify name
  made from a fixed prefix and the string and with the third argument true, and a helper (`face.gsc:430-435`) passes the sound's
  end on as the caller's notify. Without one it is a plain `playsound`.
- `SaySpecificDialogue` (`face.gsc:133-137`) starts `PlayFaceThread` as a thread. `SayGenericDialogue` (`face.gsc:25-95`) builds
  an alias `generic_<type>_<voice>_<n>` and does the same; it is used for pain, death and melee sounds (`pain.gsc:65`,
  `death.gsc:242`, `melee.gsc:295`).

So `face.gsc` gives a character a voice but never moves its face.

### `maps/_anim.gsc` (the live paths)

1. **Talking filler**, `anim_facialFiller(msg, lookTarget)` (`_anim.gsc:1348-1400`). It sets `generic_talker_allies`
   (`generic_talker_axis` for a character of team axis, `_anim.gsc:1377-1379`) as the restarted knob of its parent with weight 1,
   sets the node `scripted_talking` to weight **5** over 0.1 s, waits for the notify `msg` on the character and clears
   `scripted_talking` over 0.1 s. With a look target it also turns the head towards it (`_anim.gsc:1409`, `1487`). It ends early
   on a new look target. It is used for
   - a scripted line without an animation: `anim_single` plays the sound through `SaySpecificDialogue` with a notify and runs the
     filler until that notify (`_anim.gsc:393-397`);
   - battle chatter: `battlechatter.gsc:1259-1266` plays the alias with the alias as notify name and the third argument true, and
     runs the filler until that notify.
2. **Head animation**, `anim_facialAnim` (`_anim.gsc:1327-1346`). A level registers `level.scr_face[animname][scene]` with a
   `*_head` animation (112 assignments in the `maps/*_anim.gsc` files). The function blends `scripted_look_straight` to weight 1
   over 0.5 s and sets the head animation as the flagged, restarted knob under it. `delayedDialogue` (`_anim.gsc:1538-1547`)
   starts the sound when the head animation reports its `dialog` notetrack, so the sound follows the animation, not the other way
   round. When the animation ends the node is cleared (`_anim.gsc:1549-1558`, `462`).
3. **Full-body animation with a line**: the sound is started without a notify (`_anim.gsc:393`) and the face tracks are part of
   the body animation.

`death.gsc:41-46` clears the look and talking nodes when a character dies.

Weight 5 against the body's weight 1 means the face bones are 5/6 talker and 1/6 body where both have tracks (docs/spec/xanim.md
"Weights and time": sibling weights are normalised per bone; a bone that only the talker names is fully the talker's).

## Engine features the scripts rely on

- **Animation weights above 1.** `setanim` and its relatives (0x4f6930) default to weight 1, blend time 0.2 s and rate 1, and
  raise an error only for a negative weight, blend time or rate. The node setter (0x478f10) has no upper limit, so weight 5 is
  stored as given.
- **One skeleton per entity** with the head's bones in it, and an animation moving the first bone of each name
  (docs/spec/xmodel.md "Attached models").
- **Notetracks of a flagged animation** reaching the script as notifies (docs/spec/xanim.md).
- **The sound end notify** with one request per entity and the third `playsound` argument (docs/spec/sound.md "Sound end
  notify").

## Original MP

Checked in the patch 1.3 MP executable and the 1.3 Linux dedicated server: no string names a face bone or a face animation; the
only "voice" strings belong to the voice chat and the voice channel of the mixer. None of the 65 script files under `maps/mp` calls an animation built-in or
names an animation tree (player animations come from `mp/playeranim.script`, docs/spec/mp-players.md), and that file and `multiplayer.atr`
hold nothing for the face. Script sounds reach the clients as events that carry an alias and a position, not the speaking entity
(docs/spec/net.md "Script sound events"), so a client could not even tell whose mouth to move. Result: in original MP a player's
face shows the face tracks of the body animations and never moves for speech (quick messages
`maps/mp/gametypes/_quickmessages.gsc:724-750`).

## OpenIW2 extra: MP talking faces

Not in the original. It changes only what is drawn: no tree node, no savegame field, no script-visible state, and tag queries
(`tag_eye`, hit boxes) are not affected. The one addition on the network is the speaker's client number in the script sound
event, in a field the original leaves 0 (docs/spec/net.md "Script sound events").

- **Trigger.** A sound that starts in an MP world with a duration above 0 and an alias on the `voice` channel (the quick
  messages and the bot chatter of docs/spec/mp-bots.md are such rows; any other voice row started on a player counts too).
- **Speaker.** Always a known player, never a guess where the speaker can be known:
  - In the game's own world (single process, listen host, the server) it is the entity the sound was started on, when that is
    a player. A sound without a player's entity moves no mouth.
  - The server puts the speaking client's number + 1 into the script sound event (`otherEntityNum`), or 1023 for a sound
    that is not a client's, which moves no face. A network client gives the line to that client's entity in its view: a puppet, or the local player for its own
    lines. The local player is not drawn, so its own lines move no face, whoever stands next to it. A named client without an
    entity in the view moves no face either. In a killcam the local client's own body is a puppet of the replay; a line of
    its own in the replay moves that puppet's face.
  - Only an event that names nobody on a network client (a 1.3 server never fills the field) falls back to the place: the
    player nearest to the event's position within 48 units, the local player included, so a line at the local player's own
    place is taken as his and moves no face.
- **Time.** The line lasts from the start for the sound's duration. A new line of the same player replaces the old one. Time is
  the render clock (`clientRenderTimeMs`), so the mouth moves at the frame rate.
- **Weight.** `w` rises from 0 to 1 over the first 100 ms and falls back to 0 over the 100 ms after the line's end (the SP
  filler's blend time). A player who is dead or not playing has `w = 0`.
- **Pose.** With `w > 0` the pose of the player's models is `(1 × P + 5w × T) / (1 + 5w)` per bone, weighted like two sibling
  nodes of weights 1 and `5w`: `P` is the pose of the player's tree, `T` is `generic_talker_allies` (`generic_talker_axis` for
  team axis), looping from the line's start. Bones that the talker does not name keep `P`. This is the SP filler's mix.


A death closes the mouth at once: the speaker's line and its talk state end with him (docs/spec/sound.md "A death cuts the
speaker's voice"), so a respawned player does not go on talking. SP faces need nothing: `death.gsc:41-46` clears the talking filler.

## OpenIW2 state before this spec, measured

Runs of `iw2game` with the mixer and of `iw2view --shot`, with `IW2_FACE_TRACE=1` (docs/debug-flags.md):

- breakout, the squad leader's first scripted line (a line without an animation): `scripted_talking` at weight 5 with
  `generic_talker_allies` from the sound's start to its end; the gap between an upper and a lower lip bone in the tree pose
  moves between 0.3 and 1.9 units, and is still at 0.34 in the second before the line.
- bergstein, the opening line: the `*_head` animation plays and its sound starts at the `dialog` notetrack; the lip gap moves
  between 0.3 and 1.9 units in the tree pose and the drawn head shows it (0.91 at 3 s, 1.16 at 5 s).
- In both runs the server-side skeleton kept the jaw and the lips at the head model's base pose (a lip gap of 0.33 and 0.41
  for the whole line).

So the script, tree and drawn layers already worked. Two things did not match the original:

1. The server-side skeleton posed attached models from their base pose, so the head's own bones never moved there, and the
   viewer used inferred attachment rules. Fixed by docs/spec/xmodel.md "Attached models". Server-side queries of a head's own
   bones (`tag_eye`, the hit boxes on them) now follow the animation as the drawn head does. `tag_eye` itself hardly moves: over
   90 s each of bergstein, breakout, moscow and downtown_assault its place differs from the base place by at most 0.091 units
   and its rotation by at most 0.0001 (quaternion components).
2. The sound end notify kept a list of notifies instead of one request per entity, so the end of a replaced line could end the
   talking of the next one, and the third `playsound` argument was ignored. Fixed by docs/spec/sound.md "Battle chatter notify".

## Implementation and tests

- `src/game/dobjpose.cpp` (attached models), used by `World::entityModels` and the viewer's entity gathering.
- `src/game/sounds.cpp` (`World::requestSoundNotify`: the per-entity request), `src/game/world.cpp` (the notify), savegame
  format 20.
- `src/game/mptalk.cpp` (the MP extra: `World::mpTalkSound` from the sound starts that have an entity and from
  `World::mpRemoteEntitySound` with the event's speaker, `mpTalkWeight`, `mpTalkOverlay`), `MpState::EntitySound::speaker`,
  `WorldGame::entitySoundEvent`, `RemoteView::apply`,
  `AnimState::poseWithOverlay`; the viewer mixes the talker into the pose of a player's attached models (the talker names no
  bone of a body model).
- `World::debugFaceSample` and `IW2_FACE_TRACE` report a head's jaw and lip gap per layer.
- Tests: `tests/test_dobjpose.cpp`, `tests/test_soundnotify.cpp`, `tests/test_facialanim.cpp` (bergstein and breakout lines),
  `tests/test_mptalk.cpp` (bot chatter, a quick message of the shipped script, a network client's sound events: the local
  player's own line next to a mate, a named puppet, an absent speaker, an event that names nobody),
  `tests/test_mpbotchatter_net.cpp` (the speaker field over the network, a client's own quick message),
  `tests/iw2view_face.sh` (the drawn head, SP and MP).
