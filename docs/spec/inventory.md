# Player weapon inventory

Source: CoD2SP_s.exe 1.3, disassembled with llvm-objdump where Ghidra had no function (built-in addresses from
`docs/spec/builtins.md`). Weapon-definition offsets come from the weapon field table at 0x5a7e80 (12-byte rows
`{name, offset, type}`, 366 rows): `weaponType` 0x78, `weaponClass` 0x7c, `weaponSlot` 0x80, `offhandClass`
0x84, `slotStackable` 0x88, `startAmmo` 0x1c0, `ammoName` 0x1c4, `clipName` 0x1cc, `maxAmmo` 0x1d4,
`clipSize` 0x1d8, `clipOnly` 0x340, `altWeapon` 0x368 (resolved index at 0x36c).

Enum tables (pointer arrays at 0x5a7e00): weaponType `bullet grenade projectile binoculars`; weaponSlot
`none primary primaryb`; weaponClass `rifle mg smg spread pistol grenade rocketlauncher turret non-player item`;
stance `stand duck prone`; offhandClass `None, Frag Grenade, Smoke Grenade`.

## Player state (offsets in the player state)

- 0x518: bitset of owned weapons; 0x530: a second per-weapon bitset cleared on give (meaning not known yet).
- 0x529 / 0x52a: weapon in the `primary` / `primaryb` slot (byte, 0 = none).
- 0xac: current offhand; 0xb0: the weapon in hand (the player state's weapon; PM_Weapon compares the command's weapon byte
  with it, 0x4de94d..0x4de959).
- 0x118 + 4·ammoIndex: stock rounds; 0x318 + 4·clipIndex: loaded rounds. Ammo and clip indices come from the
  weapon's `ammoName` / `clipName`, so weapons with the same name share ammunition (indexes into the ammo and clip
  definition tables at 0x1c64750 / 0x1c64950).

## Functions

- **give (0x531e30)**: nothing if already owned or the class is `turret` / `non-player`. Sets the owned bit.
  `item`: done. Offhand class ≠ None: becomes the current offhand when none is selected (replacement rule via
  0x4dd580 / 0x4dc6d0 not specified yet). Slot `primary`/`primaryb`: stored in the first empty of 0x529, 0x52a.
  Then the `altWeapon` chain is marked owned.
- **giveweapon (0x5376d0)**: errors "Can not give player weapon without having an empty weapon slot" when the
  weapon is not an item, has no offhand class, goes in a primary slot, and both slots are full. Gives the
  weapon, then adds `startAmmo − stock` rounds (when positive) through *add ammo*, filling the clip if the weapon
  was not owned before.
- A `clipOnly` weapon always fills its clip when ammo is added, and the player's stock of it is then set to 0 (0x520ed8).
- **add ammo (0x520e40)**: stock += amount; a `clipOnly` weapon is given as well; the clip is filled (0x520de0:
  move min(clipSize − clip, stock) from stock to clip) when asked or when the weapon was just given; stock is
  clamped to the ammo's `maxAmmo` and the clip to `clipSize`.
- **takeweapon (0x537850)**: zeroes its stock and clip, then removes it (0x4dc8a0, slot details not specified). When the
  removed weapon is the one in hand, 0x4dc8a0 sets 0xb0 to 0 (0x4dc9df..0x4dc9e7, again at 0x4dca48..0x4dca50): the weapon
  leaves the hand at once, with no putaway animation.
- **takeallweapons (0x537960)**: sets the weapon in hand (0xb0) to 0 at once (0x5379f1), then for every weapon zeroes stock
  and clip and removes it (0x4dc8a0). Nothing is in hand afterwards, so the client draws no view weapon until a weapon is
  given and selected again (duhoc_assault.gsc:1336 takes the weapons for the rope climb and gives them back after it).
  Port: the builtins set `$weapon` to "none" and flag `$weapontaken`; the front end then empties the hand of its player
  weapon state machine (`PlayerWeapon::weaponTaken`, PM_BeginWeaponChange with weapon 0, no putaway).
- PM_Weapon's weapon-change step (0x4de880): a weapon in hand that is no longer owned (owned bitset 0x518) starts a change
  to weapon 0 (0x4de982..0x4de9a2, PM_BeginWeaponChange 0x4ddb40 with 0). Port: not modelled, the take builtins above
  already empty the hand. TODO(spec): whether setweaponslotweapon (0x539f40) replacing the weapon in hand goes through the
  same clear.
- **givemaxammo (0x538020)**: add ammo `maxAmmo − stock`.
- **getfractionstartammo (0x538130)**: 1 if `startAmmo` < 1, 0 if stock < 1, else stock / startAmmo.
- **getfractionmaxammo (0x538270)**: as above with clip / `clipSize` for `clipOnly` weapons, otherwise
  stock / `maxAmmo`.
- **getweaponslotweapon (0x539df0)** / **setweaponslotweapon (0x539f40)**: slot names `primary`, `primaryb`
  (error "Unknown weaponslot name %s. Valid weaponslots are "primary" and "primaryb""); setting checks the
  weapon's slot ("Weapon %s goes in the %s weaponslot, not the %s weaponslot.", primary and primaryb are
  interchangeable), removes the old weapon, gives the new one, and moves it to primaryb when it was placed in
  primary by the give while primaryb was requested Then, as giveweapon does, `startAmmo − stock` rounds (when
  positive) go through *add ammo*, filling the clip when the weapon was not owned before (the 1.3 Linux dedicated
  server's builtin 0x80fc088 calls add ammo 0x8104b94 after the give). The gametypes' pistol (`_weapons.gsc:318-319`,
  setWeaponSlotWeapon then giveMaxAmmo) therefore spawns with a full clip.

- **switchtoweapon (0x537c90)**: an unknown name is the script error "unknown weapon '<name>'"; a weapon the player owns is sent
  to the client as the command `sw <weapon index>` (0x532060), and the call returns true (false when not owned). The server does not
  change the weapon in hand there: the client takes it as its selection and PM_Weapon runs the change (drop animation and time of the
  weapon in hand, then the raise of the new one). Port: `$weapon` carries the selection to the front end (`takeScriptedWeapon`), whose
  `PlayerWeapon` runs the drop and the raise (tests/test_playerweapon.cpp, scripted selection); the value is visible to scripts at
  once, while the original keeps the old weapon in `getcurrentweapon` until the raise begins. TODO(spec): that delay. Not done because `$weapon` is also the held weapon for every reader without a view front end (damage weapon, MP server clients, bots, use and pickup code); a separate selection channel needs each of them to apply it.
- **giveweapon, offhand weapons (0x531e30)**: a weapon whose class is 7 or 8 is not given. With no offhand selected the new offhand
  weapon is selected (and the client told with `offhand <index>`, 0x5320b0). With one selected that still has clip + stock rounds
  (0x4dd580) the selection stays. With none left the selection is replaced by the owned weapon of the selected one's offhandClass that
  has rounds and the lowest weapon index (0x4dc6d0; the new weapon counts as owned already but has no rounds yet unless it shares an
  ammo type), else by the new weapon. A weapon with no offhand class takes the first free slot byte when its weaponSlot is 1 or 2
  and the altWeapon chain is given too.
- **takeweapon (0x4dc8a0)**: nothing when not owned; otherwise it leaves its slot (a slotStackable weapon hands the slot to another
  stackable one first, 0x4dc901..0x4dc97e; no single-player weapon file sets slotStackable), clears the owned bit, then clears the owned
  part of its altWeapon chain (stops at the first alternate not owned), and clears the weapon in hand when it was that weapon.

Not implemented from evidence yet (marked TODO in `src/game/inventory.cpp`): the switching of `switchtooffhand`, the slot-ammo
setters' exact clamping, `getammocount`.
