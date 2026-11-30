// Player inventory built-ins. Behaviour follows CoD2SP_s.exe 1.3 (docs/spec/inventory.md):
// giveweapon 0x5376d0, takeweapon 0x537850, takeallweapons 0x537960, givemaxammo 0x538020,
// getfractionstartammo 0x538130, getfractionmaxammo 0x538270, getweaponslotweapon 0x539df0,
// setweaponslotweapon 0x539f40, give 0x531e30, add ammo 0x520e40, fill clip 0x520de0.
#include "game/world.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace iw2::game {

using namespace script;

namespace {

std::string lowerCopy(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

const char* const kSlotNames[3] = {"none", "primary", "primaryb"};

int slotIndex(const std::string& name) {
    const std::string n = lowerCopy(name);
    for (int i = 1; i < 3; ++i)
        if (n == kSlotNames[i]) return i;
    throw std::runtime_error("Unknown weaponslot name " + name + ". Valid weaponslots are \"primary\" and \"primaryb\"");
}

} // namespace

std::string World::weaponField(const std::string& weaponName, const char* key) {
    const auto* def = weapon(weaponName);
    if (!def) return {};
    auto it = def->find(lowerCopy(key));
    return it == def->end() ? std::string() : it->second;
}

int World::weaponInt(const std::string& weaponName, const char* key) { return std::atoi(weaponField(weaponName, key).c_str()); }

// 0x4b7090: when the current weapon is slotStackable (+0x88), the owned weapon with the lowest index of the same weaponSlot
// (+0x80) that is slotStackable and has clip + stock rounds is selected (0x4b8360; no SP weapon file sets the key). Then,
// when the current weapon sits in a stored slot (0x4dca70), slot 1 and then slot 2 are tried for clip + stock rounds.
// TODO(spec): [stays: 0x4b7410 not read] the fallback cycle 0x4b7410 (ammo required) for a current weapon outside both slots.
std::string World::outOfAmmoSwitch(const Inventory& inv, const std::string& current) {
    auto rounds = [&](const std::string& w) {
        auto a = inv.ammo.find(weaponField(w, "ammoName")), c = inv.clip.find(weaponField(w, "clipName"));
        return (a == inv.ammo.end() ? 0 : a->second) + (c == inv.clip.end() ? 0 : c->second);
    };
    if (weaponInt(current, "slotStackable") != 0)
      for (const auto& w : inv.owned)
        if (w != current && weaponField(w, "weaponSlot") == weaponField(current, "weaponSlot") && weaponInt(w, "slotStackable") != 0 &&
            rounds(w) > 0)
            return w;
    for (int s = 1; s <= 2; ++s)
        if (!inv.slot[s].empty() && inv.slot[s] != current && rounds(inv.slot[s]) > 0) return inv.slot[s];
    return {};
}

void World::weaponExhausted(Entity& p, const std::string& weapon) {
    const std::string w = lowerCopy(weapon);
    Inventory& inv = inventory(p);
    inv.ammo[weaponField(w, "ammoName")] = 0;
    inv.clip[weaponField(w, "clipName")] = 0;
    const bool owned = inv.owned.count(w) != 0;
    takeWeapon(inv, w);
    if (owned && lowerCopy(p.obj->get("$weapon").toString()) == w) {
        p.obj->set("$weapon", Value("none"));
        p.obj->set("$weapontaken", Value(true));
    }
}

Inventory& World::inventory(Entity& player) {
    if (!player.isPlayer) throw std::runtime_error("entity " + std::to_string(player.number) + " is not a player");
    return inventories_[player.number];
}

// Loaded rounds move from stock into the clip up to clipSize (0x520de0).
void World::fillClip(Inventory& inv, const std::string& w) {
    const std::string a = weaponField(w, "ammoName"), c = weaponField(w, "clipName");
    const int room = weaponInt(w, "clipSize") - inv.clip[c];
    const int take = std::min(room, inv.ammo[a]);
    if (take <= 0) return;
    inv.ammo[a] -= take;
    inv.clip[c] += take;
}

// Adds stock ammo (0x520e40): clip-only weapons are given as well and always fill the clip, and on a non-actor (the player:
// gentity +0x100 is 0, 0x520ed8) their stock is then zeroed; otherwise the clip is filled when asked and the stock clamped to
// maxAmmo. The clip is clamped to clipSize.
void World::addAmmo(Inventory& inv, const std::string& w, int amount, bool fillClipToo) {
    const std::string a = weaponField(w, "ammoName"), c = weaponField(w, "clipName");
    inv.ammo[a] += amount;
    const bool clipOnly = weaponInt(w, "clipOnly") != 0;
    if (clipOnly) giveWeapon(inv, w);
    if (fillClipToo || clipOnly) fillClip(inv, w);
    inv.ammo[a] = clipOnly ? 0 : std::min(inv.ammo[a], weaponInt(w, "maxAmmo"));
    inv.clip[c] = std::min(inv.clip[c], weaponInt(w, "clipSize"));
}

// Gives a weapon (0x531e30). Returns false if already owned or a turret / non-player weapon. Items are only
// marked owned. An offhand weapon becomes the current offhand when there is none. With one selected that still has rounds
// (clip + stock, 0x4dd580) the selection stays; with none left it is replaced (0x531ed7..0x531f1a) by the first owned weapon of
// the selected offhand's class that has rounds (0x4dc6d0, the lowest weapon index; the port walks the owned names in alphabetical
// order, TODO(spec): the weapon index order only matters with two such weapons), else by the new weapon. Primaries take the
// first empty slot. The altWeapon chain is given too.
bool World::giveWeapon(Inventory& inv, const std::string& name) {
    const std::string w = lowerCopy(name);
    if (inv.owned.count(w)) return false;
    const std::string cls = lowerCopy(weaponField(w, "weaponClass"));
    if (cls == "turret" || cls == "non-player") return false;
    inv.owned.insert(w);
    if (cls == "item") return true;
    const std::string offhandClass = lowerCopy(weaponField(w, "offhandClass"));
    if (!offhandClass.empty() && offhandClass != "none") {
        if (inv.offhand.empty()) {
            inv.offhand = w;
            return true;
        }
        auto rounds = [&](const std::string& n) { return inv.ammo[weaponField(n, "ammoName")] + inv.clip[weaponField(n, "clipName")]; };
        if (rounds(inv.offhand) > 0) return true;
        const std::string selectedClass = lowerCopy(weaponField(inv.offhand, "offhandClass"));
        std::string replacement;
        for (const std::string& o : inv.owned)
            if (lowerCopy(weaponField(o, "offhandClass")) == selectedClass && rounds(o) > 0) {
                replacement = o;
                break;
            }
        inv.offhand = replacement.empty() ? w : replacement;
        return true;
    }
    const std::string slot = lowerCopy(weaponField(w, "weaponSlot"));
    if (slot == "primary" || slot == "primaryb") {
        if (inv.slot[1].empty()) inv.slot[1] = w;
        else if (inv.slot[2].empty()) inv.slot[2] = w;
    }
    for (std::string alt = lowerCopy(weaponField(w, "altWeapon")); !alt.empty() && !inv.owned.count(alt);
         alt = lowerCopy(weaponField(alt, "altWeapon")))
        inv.owned.insert(alt);
    return true;
}

// Removes a weapon from the inventory and its slots (0x4dc8a0), then the owned part of its altWeapon chain (0x4dc99c..0x4dc9d9, it
// stops at the first alternate the player does not own). A weapon in a slot that is slotStackable (def +0x88) hands the slot to
// another owned weapon of that kind (0x4dc901..0x4dc97e); no single-player weapon file sets slotStackable, so that is not modelled.
void World::takeWeapon(Inventory& inv, const std::string& name) {
    const std::string w = lowerCopy(name);
    if (!inv.owned.erase(w)) return;
    for (std::string alt = lowerCopy(weaponField(w, "altWeapon")); !alt.empty() && inv.owned.count(alt); alt = lowerCopy(weaponField(alt, "altWeapon")))
        inv.owned.erase(alt);
    for (auto& s : inv.slot)
        if (s == w) s.clear();
    if (inv.offhand == w) inv.offhand.clear();
}

void World::logLoadout(script::CallContext& c, const char* call, const std::string& arg) {
    if (loadoutLog.size() >= 400) return;
    const std::string bt = vm_.backtrace(c.thread); // " < file:line function [self ..] {local ..}" per frame, innermost last
    std::string site = "?";
    if (const size_t p = bt.rfind(" < "); p != std::string::npos) {
        site = bt.substr(p + 3);
        site = site.substr(0, site.find(" [self"));
        site = site.substr(0, site.find(" {"));
    }
    loadoutLog.push_back({timeMs_, call, arg, site});
}

void World::registerInventoryBuiltins() {
    auto player = [this](CallContext& c) -> Entity& {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("not an entity");
        inventory(*e);
        return *e;
    };
    auto known = [this](const Value& v) {
        const std::string w = lowerCopy(v.toString());
        // "none" is weapon index 0 in the original and is accepted (its numbers are all 0).
        if (w != "none" && !weapon(w)) throw std::runtime_error("Unknown weapon " + v.toString() + ".");
        return w;
    };
    // setorigin (0x538410): players only ("entity %i is not a player"); SetClientOrigin (0x4e8890) puts the player
    // state at the origin raised by 1, toggles the teleport bit (eFlags 2) and copies it to the entity.
    vm_.registerBuiltin("setorigin", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("entity " + std::to_string(e ? e->number : -1) + " is not a player");
        Vec3 o = c.arg(0).asVector();
        o[2] += 1.0f;
        e->obj->set("origin", Value(o));
        playerTeleport_ = o;
        return Value();
    });
    // setplayerangles (0x538560 → SetClientViewAngle 0x4e8940). TODO(spec): [stays: 0x4e8940 turns a prone player's delta through limits that are not fully read] the prone pitch limits of 0x4e8940.
    vm_.registerBuiltin("setplayerangles", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("entity " + std::to_string(e ? e->number : -1) + " is not a player");
        playerViewAngles_ = c.arg(0).asVector();
        e->obj->set("angles", Value(Vec3{0, (*playerViewAngles_)[1], 0}));
        return Value();
    });
    vm_.registerBuiltin("giveweapon", [this, player, known](CallContext& c) {
        Entity& p = player(c);
        Inventory& inv = inventory(p);
        const std::string w = known(c.arg(0));
        logLoadout(c, "giveweapon", w);
        const bool had = inv.owned.count(w) != 0;
        const std::string cls = lowerCopy(weaponField(w, "weaponClass")), oc = lowerCopy(weaponField(w, "offhandClass"));
        const std::string slot = lowerCopy(weaponField(w, "weaponSlot"));
        if (cls != "item" && (oc.empty() || oc == "none") && (slot == "primary" || slot == "primaryb") && !had &&
            !inv.slot[1].empty() && !inv.slot[2].empty())
            throw std::runtime_error("Can not give player weapon without having an empty weapon slot");
        const bool added = giveWeapon(inv, w);
        // MP (VAs in the 1.3 Linux dedicated server: giveweapon 0x80f9b8c, 0x80f9cf5): a newly owned weapon sends the
        // client the reliable command I "1".
        if (added && mp_)
            if (const int cl = mpClientOf(p); cl >= 0) mp_->clientCommands.push_back({cl, "I \"1\""});
        const int missing = weaponInt(w, "startAmmo") - inv.ammo[weaponField(w, "ammoName")];
        if (missing > 0) addAmmo(inv, w, missing, !had);
        if (p.obj->get("$weapon").toString().empty() && inv.offhand != w) p.obj->set("$weapon", Value(w));
        return Value();
    });
    vm_.registerBuiltin("setautopickup", [this](CallContext& c) {
        autoPickup_ = c.arg(0).truthy();
        return Value();
    });
    vm_.registerBuiltin("takeweapon", [this, player, known](CallContext& c) {
        Inventory& inv = inventory(player(c));
        const std::string w = known(c.arg(0));
        logLoadout(c, "takeweapon", w);
        inv.ammo[weaponField(w, "ammoName")] = 0;
        inv.clip[weaponField(w, "clipName")] = 0;
        const bool owned = inv.owned.count(w) != 0;
        takeWeapon(inv, w);
        // 0x4dc8a0 clears the player state's weapon (ps+0xb0) when it is the one taken (0x4dc9df..0x4dc9e7): it leaves the
        // hand at once, without a putaway (docs/spec/inventory.md).
        Entity& p = player(c);
        if (owned && lowerCopy(p.obj->get("$weapon").toString()) == w) {
            p.obj->set("$weapon", Value("none"));
            p.obj->set("$weapontaken", Value(true));
        }
        return Value();
    });
    vm_.registerBuiltin("takeallweapons", [this, player](CallContext& c) {
        Entity& p = player(c);
        logLoadout(c, "takeallweapons", "");
        inventory(p) = Inventory{};
        // 0x5379f1: the player state's weapon (ps+0xb0) is set to 0 at once, so the weapon in hand disappears without a
        // putaway (duhoc_assault.gsc:1336, the rope climb).
        const Value held = p.obj->get("$weapon");
        if (held.isString() && !held.asString().empty() && lowerCopy(held.asString()) != "none") p.obj->set("$weapontaken", Value(true));
        p.obj->set("$weapon", Value("none"));
        return Value();
    });
    vm_.registerBuiltin("hasweapon", [this, player](CallContext& c) {
        return Value(inventory(player(c)).owned.count(lowerCopy(c.arg(0).toString())) != 0);
    });
    vm_.registerBuiltin("getcurrentweapon", [player](CallContext& c) {
        const Value w = player(c).obj->get("$weapon");
        return w.isString() ? w : Value("none");
    });
    // switchtoweapon (0x537c90): an unknown name is the script error "unknown weapon '<name>'" (0x590a60); a weapon the player owns
    // is handed to the client as the command "sw <weapon index>" (0x532060, 0x58f704) and the call returns true, otherwise false.
    // The server's weapon in hand does not change there: the client takes the weapon as its selection and the player-state weapon
    // changes through PM_Weapon's drop and raise. Port: `$weapon` is the channel to the front end (takeScriptedWeapon), which sets the
    // selection and runs the drop/raise of PlayerWeapon; the value is visible to scripts at once, TODO(spec): the original keeps the old
    // weapon in getcurrentweapon until the raise starts.
    vm_.registerBuiltin("switchtoweapon", [this, player](CallContext& c) {
        Entity& p = player(c);
        const std::string w = lowerCopy(c.arg(0).toString());
        if (w == "none" || !weapon(w)) throw std::runtime_error("unknown weapon '" + c.arg(0).toString() + "'"); // "none" is index 0: unknown too
        const bool owned = inventory(p).owned.count(w) != 0;
        if (owned) p.obj->set("$weapon", Value(w));
        return Value(owned);
    });
    vm_.registerBuiltin("switchtooffhand", [this, player](CallContext& c) {
        Inventory& inv = inventory(player(c));
        const std::string w = lowerCopy(c.arg(0).toString());
        if (inv.owned.count(w)) inv.offhand = w;
        return Value();
    });
    vm_.registerBuiltin("getcurrentoffhand", [this, player](CallContext& c) {
        const Inventory& inv = inventory(player(c));
        return Value(inv.offhand.empty() ? std::string("none") : inv.offhand);
    });
    vm_.registerBuiltin("givemaxammo", [this, player, known](CallContext& c) {
        Inventory& inv = inventory(player(c));
        const std::string w = known(c.arg(0));
        addAmmo(inv, w, weaponInt(w, "maxAmmo") - inv.ammo[weaponField(w, "ammoName")], false);
        return Value();
    });
    // Stock (or clip for clip-only weapons) over maxAmmo (clipSize); 1 when the maximum is below 1, 0 when empty.
    vm_.registerBuiltin("getfractionmaxammo", [this, player, known](CallContext& c) {
        Inventory& inv = inventory(player(c));
        const std::string w = known(c.arg(0));
        const bool clipOnly = weaponInt(w, "clipOnly") != 0;
        const int max = clipOnly ? weaponInt(w, "clipSize") : weaponInt(w, "maxAmmo");
        const int have = clipOnly ? inv.clip[weaponField(w, "clipName")] : inv.ammo[weaponField(w, "ammoName")];
        if (max < 1) return Value(1.0f);
        if (have < 1) return Value(0.0f);
        return Value(float(have) / float(max));
    });
    vm_.registerBuiltin("getfractionstartammo", [this, player, known](CallContext& c) {
        Inventory& inv = inventory(player(c));
        const std::string w = known(c.arg(0));
        const int start = weaponInt(w, "startAmmo");
        const int have = inv.ammo[weaponField(w, "ammoName")];
        if (start < 1) return Value(1.0f);
        if (have < 1) return Value(0.0f);
        return Value(float(have) / float(start));
    });
    vm_.registerBuiltin("getweaponslotweapon", [this, player](CallContext& c) {
        const Inventory& inv = inventory(player(c));
        const std::string& w = inv.slot[slotIndex(c.arg(0).toString())];
        return Value(w.empty() ? std::string("none") : w);
    });
    vm_.registerBuiltin("setweaponslotweapon", [this, player](CallContext& c) {
        Entity& p = player(c);
        Inventory& inv = inventory(p);
        const int s = slotIndex(c.arg(0).toString());
        const std::string w = lowerCopy(c.arg(1).toString());
        logLoadout(c, "setweaponslotweapon", lowerCopy(c.arg(0).toString()) + " " + w);
        if (w != "none" && !weapon(w)) throw std::runtime_error("Unknown weapon " + c.arg(1).toString() + ".");
        if (w != "none") {
            const std::string ws = lowerCopy(weaponField(w, "weaponSlot"));
            const int need = ws == "primary" ? 1 : ws == "primaryb" ? 2 : 0;
            if (need != s && !(need >= 1 && s >= 1))
                throw std::runtime_error("Weapon " + w + " goes in the " + kSlotNames[need] + " weaponslot, not the " + kSlotNames[s] + " weaponslot.");
        }
        if (!inv.slot[s].empty()) takeWeapon(inv, inv.slot[s]);
        if (w != "none") {
            // With primary filled and primaryb empty, a weapon for primaryb is first placed in primary by the
            // give; the engine then moves it to primaryb.
            const bool moveToB = s == 2 && inv.slot[1].empty() == false && inv.slot[2].empty();
            // MP (VAs in the 1.3 Linux dedicated server, 0x80fc285..0x80fc30d): for primaryb with primary empty the
            // give lands in primary, then the primary byte moves to primaryb and primary is cleared.
            const bool mpMoveToB = mp_ && s == 2 && inv.slot[1].empty();
            const bool given = giveWeapon(inv, w);
            if (moveToB && inv.slot[2] != w) inv.slot[2] = w;
            if (mpMoveToB && inv.slot[1] == w) {
                inv.slot[2] = w;
                inv.slot[1].clear();
            }
            // Then, like giveweapon, startAmmo - stock rounds (when positive) through add ammo, filling the clip when the
            // weapon was not owned before.
            const int missing = weaponInt(w, "startAmmo") - inv.ammo[weaponField(w, "ammoName")];
            if (missing > 0) addAmmo(inv, w, missing, given);
        }
        return Value();
    });
    auto slotWeapon = [this, player](CallContext& c) -> std::pair<Inventory*, std::string> {
        Inventory& inv = inventory(player(c));
        return {&inv, inv.slot[slotIndex(c.arg(0).toString())]};
    };
    vm_.registerBuiltin("getweaponslotammo", [this, slotWeapon](CallContext& c) {
        auto [inv, w] = slotWeapon(c);
        return Value(int32_t(w.empty() ? 0 : inv->ammo[weaponField(w, "ammoName")]));
    });
    vm_.registerBuiltin("setweaponslotammo", [this, slotWeapon](CallContext& c) {
        auto [inv, w] = slotWeapon(c);
        if (!w.empty()) inv->ammo[weaponField(w, "ammoName")] = std::clamp(c.arg(1).asInt(), 0, weaponInt(w, "maxAmmo"));
        return Value();
    });
    vm_.registerBuiltin("getweaponslotclipammo", [this, slotWeapon](CallContext& c) {
        auto [inv, w] = slotWeapon(c);
        return Value(int32_t(w.empty() ? 0 : inv->clip[weaponField(w, "clipName")]));
    });
    vm_.registerBuiltin("setweaponslotclipammo", [this, slotWeapon](CallContext& c) {
        auto [inv, w] = slotWeapon(c);
        if (!w.empty()) inv->clip[weaponField(w, "clipName")] = std::clamp(c.arg(1).asInt(), 0, weaponInt(w, "clipSize"));
        return Value();
    });
    // getammocount(weapon) (0x4f4540): player-only; stock rounds (ps+0x118[def+0x1c8]) plus loaded rounds
    // (ps+0x318[def+0x1d0]); 0 for an unknown weapon name (the weapon index lookup 0x4dc5f0 returns 0).
    vm_.registerBuiltin("getammocount", [this, player](CallContext& c) {
        Inventory& inv = inventory(player(c));
        const std::string w = lowerCopy(c.arg(0).toString());
        if (w == "none" || !weapon(w)) return Value(int32_t(0));
        return Value(int32_t(inv.ammo[weaponField(w, "ammoName")] + inv.clip[weaponField(w, "clipName")]));
    });
    vm_.registerBuiltin("setweaponclipammo", [this, player, known](CallContext& c) {
        Inventory& inv = inventory(player(c));
        const std::string w = known(c.arg(0));
        inv.clip[weaponField(w, "clipName")] = std::clamp(c.arg(1).asInt(), 0, weaponInt(w, "clipSize"));
        return Value();
    });
}

} // namespace iw2::game
