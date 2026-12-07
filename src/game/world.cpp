#include "game/world.h"

#include <atomic>
#include "game/axis.h"
#include "game/actorfields.h"
#include "game/actorslide.h"
#include "game/clientinput.h"
#include "game/pmove.h"
#include "game/playerevents.h"
#include "game/triggerdamage.h"

#include "script/builtins_core.h"
#include "script/parser.h"

#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <functional>
#include <set>
#include <sstream>
#include <stdexcept>

namespace iw2::game {

using namespace script;

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool startsWith(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }

// Classes from the executable's spawn table (docs/spec/entities.md) that remain script-visible entities.
// misc_model, misc_prefab, script_struct, func_group, info_null and light are consumed at load (inferred).
const std::set<std::string> kEntityClasses = {
    "info_player_start", "info_notnull", "info_notnull_big", "info_volume", "trigger_use",
    "trigger_use_touch", "trigger_multiple", "trigger_radius", "trigger_disk", "trigger_friendlychain", "trigger_hurt",
    "trigger_once", "trigger_damage", "trigger_lookat", "misc_mg42", "misc_turret", "corona", "sound_blend",
    "script_brushmodel", "script_model", "script_origin", "script_vehicle", "script_vehicle_collmap"};

// Map key/values become typed script fields. Keys named in radiant/*.txt ("<type> <key>", types float, int, string,
// vector; parsed at 0x4686c0, looked up by 0x4682d0) take that type: atoi, atof, sscanf "%f %f %f", or the text
// (entity 0x4f8ff0, node 0x515bf0). Native string fields stay text.
// TODO(spec): [stays: not surveyed] the original drops keys that are neither native nor listed; here they stay, typed by their text
// (numeric text becomes an int or float and three numbers a vector), because engine code reads spawn keys
// (turret arcs, cursorhint, …) from the same object.
Value parseFieldValue(const std::string& key, const std::string& v, const std::map<std::string, char>& keyTypes) {
    if (key == "targetname" || key == "target" || key == "classname" || key == "model" || key == "script_noteworthy")
        return Value(v);
    if (auto t = keyTypes.find(key); t != keyTypes.end()) {
        switch (t->second) {
        case 'i': return Value(int32_t(std::atoi(v.c_str())));
        case 'f': return Value(float(std::atof(v.c_str())));
        case 'v': {
            Vec3 vec{};
            std::sscanf(v.c_str(), "%f %f %f", &vec[0], &vec[1], &vec[2]);
            return Value(vec);
        }
        default: return Value(v);
        }
    }
    char* end = nullptr;
    const long i = std::strtol(v.c_str(), &end, 10);
    if (!v.empty() && *end == 0) return Value(int32_t(i));
    const float f = std::strtof(v.c_str(), &end);
    if (!v.empty() && *end == 0) return Value(f);
    Vec3 vec{};
    int consumed = 0;
    if (std::sscanf(v.c_str(), "%f %f %f%n", &vec[0], &vec[1], &vec[2], &consumed) == 3 && size_t(consumed) == v.size())
        return Value(vec);
    return Value(v);
}

// radiant/*.txt key type lists (0x4686c0): "float|int|string|vector name" per line, // comments.
std::map<std::string, char> loadKeyTypes(const fs::Vfs& vfs) {
    std::map<std::string, char> out;
    for (const std::string& path : vfs.list("radiant/")) {
        if (path.size() < 4 || lower(path.substr(path.size() - 4)) != ".txt") continue;
        const auto data = vfs.read(path);
        if (!data) continue;
        std::istringstream in(std::string(data->begin(), data->end()));
        std::string line;
        while (std::getline(in, line)) {
            if (const size_t c = line.find("//"); c != std::string::npos) line.resize(c);
            std::istringstream ls(line);
            std::string type, name;
            if (!(ls >> type >> name)) continue;
            const char t = type == "float" ? 'f' : type == "int" ? 'i' : type == "string" ? 's' : type == "vector" ? 'v' : 0;
            if (t) out[lower(name)] = t;
        }
    }
    return out;
}

ArrayPtr toArray(const std::vector<ObjectPtr>& objs) {
    auto arr = std::make_shared<Array>();
    int32_t i = 0;
    for (const auto& o : objs) {
        ArrayKey k;
        k.i = i++;
        arr->set(k, Value(o));
    }
    return arr;
}

} // namespace

World::World(const fs::Vfs& vfs, std::string mapName, bool multiplayer, std::shared_ptr<const ScriptNames> scriptNames)
    : vfs_(vfs), mapName_(std::move(mapName)), mp_(multiplayer ? std::make_shared<MpState>() : nullptr), scriptNames_(std::move(scriptNames)), animLib_(vfs), vm_([this](const std::string& p) -> std::optional<std::string> {
          auto d = vfs_.read(p);
          if (!d) return std::nullopt;
          return std::string(d->begin(), d->end());
      }) {
    static std::atomic<uint64_t> nextInstance{1};
    instanceId_ = nextInstance.fetch_add(1);
    // Mission-progress dvars the exe registers at start (archived; docs/spec/savegame.md): mis_01..mis_10 int 0, mis_difficulty string of 50 '0'.
    for (int i = 1; i <= 10; ++i) cvars.emplace(std::string("mis_") + (i < 10 ? "0" : "") + std::to_string(i), "0");
    cvars.emplace("mis_difficulty", std::string(50, '0'));
    // developer (int 0..2) and developer_script (bool), both default 0, flags 0x1000: SP 0x42df7b / 0x42df9d, MP 0x8061e1f / 0x8061e40
    // (docs/spec/gsc.md "Developer-only built-ins"). developer_script is read whenever a script file is compiled.
    cvars.emplace("developer", "0");
    cvars.emplace("developer_script", "0");
    // cg_fov (float 80, 1..160, 0x4a11a9); see cgFov().
    cvars.emplace("cg_fov", "80");
    vm_.setDeveloperScript([this] {
        const auto it = cvars.find("developer_script");
        return it != cvars.end() && std::atoi(it->second.c_str()) != 0;
    });
    auto d = vfs_.read((mp_ ? "maps/mp/" : "maps/") + mapName_ + ".d3dbsp"); // MP: maps/mp/<mapname> (docs/spec/mp.md)
    if (!d) throw std::runtime_error("map not found: " + mapName_);
    bspData_ = std::move(*d);
    bsp_ = std::make_unique<assets::D3dBsp>(bspData_);
    keyTypes_ = loadKeyTypes(vfs_);
    collision_ = std::make_unique<CollisionWorld>(*bsp_);
    loadStaticModels();
    const auto models = bsp_->lump(35);
    for (size_t i = 0; i + 48 <= models.size(); i += 48) {
        Vec3 mn, mx;
        std::memcpy(mn.data(), models.data() + i, 12);
        std::memcpy(mx.data(), models.data() + i + 12, 12);
        submodels_.push_back({mn, mx});
    }
    vm_.print = [this](const std::string& s) { print(s); };
    scriptRng_ = registerCoreBuiltins(vm_, std::getenv("IW2_SCRIPT_SEED") ? uint32_t(std::strtoul(std::getenv("IW2_SCRIPT_SEED"), nullptr, 10)) : 1u); // IW2_SCRIPT_SEED: debug only, varies script randomness
    registerBuiltins();
    registerAnimBuiltins();
    registerCombatBuiltins();
    registerSoundBuiltins();
    registerShellShockBuiltins();
    registerMenuBuiltins();
    registerHudBuiltins();
    registerInventoryBuiltins();
    registerMoverBuiltins();
    registerScriptedAnimBuiltins();
    registerPlayerLinkBuiltins();
    registerCampaignBuiltins();
    registerVehicleBuiltins();
    registerTurretBuiltins();
    registerActorStateBuiltins();
    registerSaveBuiltins();
    if (mp_) {
        const auto before = vm_.builtinRegistrations();
        registerMpBuiltins();
        for (const auto& [name, n] : vm_.builtinRegistrations()) {
            const auto it = before.find(name);
            if (n - (it == before.end() ? 0 : it->second) > 1) mpDuplicateBuiltins_.push_back(name);
        }
    }
    registerMissingStubs();
}

Entity& World::spawnEntity(const std::string& classname) {
    auto e = std::make_unique<Entity>();
    e->obj = vm_.newObject(classname);
    e->classname = classname;
    e->number = nextEntityNumber_++;
    e->obj->set("classname", Value(classname));
    e->obj->set("origin", Value(Vec3{0, 0, 0}));
    e->obj->set("angles", Value(Vec3{0, 0, 0}));
    // Native integer entity fields (table at 0x56f4a8: spawnflags, count, health, dmg, maxhealth) of a zeroed entity.
    for (const char* f : {"spawnflags", "count", "health", "dmg", "maxhealth"}) e->obj->set(f, Value(int32_t(0)));
    if (classname == "script_vehicle") e->obj->set("$takedamage", Value(true)); // 0x50d8f4 (vehicle spawn, ent+0x111 = 1)
    byObject_[e->obj.get()] = e.get();
    entities_.push_back(std::move(e));
    return *entities_.back();
}

Entity* World::entityOf(const Value& v) {
    if (!v.isObject()) return nullptr;
    auto it = byObject_.find(v.asObject().get());
    return it == byObject_.end() ? nullptr : it->second;
}

void World::spawnMapEntities() {
    std::vector<Entity*> mapStartActors;
    const ObjectPtr* playerStart = nullptr;
    std::vector<ObjectPtr> starts;
    // script_struct entities become script structs: the engine runs codescripts/struct::initstructs() once and
    // codescripts/struct::createstruct() per struct, then sets the key/values on it (FUN_004fa5c0,
    // script names from FUN_004eb460).
    vm_.start("codescripts/struct.gsc", "initstructs");
    int mapIndex = -1;
    for (const auto& be : bsp_->entities()) {
        ++mapIndex;
        const std::string* clsp = be.get("classname");
        if (!clsp) continue;
        const std::string cls = *clsp;
        auto fill = [&](const ObjectPtr& o) {
            for (const auto& [k, v] : be.fields) {
                const std::string key = lower(k);
                o->set(key, parseFieldValue(key, v, keyTypes_));
            }
        };
        if (cls == "worldspawn") {
            // SP_worldspawn (0x4fa4cb) stores the "northyaw" key (default "", empty becomes "0") in configstring 10
            // (0x448b80; table 0x815420), which getnorthyaw reads.
            const std::string* ny = be.get("northyaw");
            northYaw_ = ny && !ny->empty() ? *ny : "0";
        } else if (cls == "script_struct") {
            vm_.start("codescripts/struct.gsc", "createstruct");
            const Value list = vm_.level()->get("struct");
            if (list.isArray() && std::get<script::ArrayPtr>(list.v)->size() > 0) {
                const Value st = std::get<script::ArrayPtr>(list.v)->items.back().second;
                if (st.isObject()) fill(st.asObject());
            }
        } else if (startsWith(cls, "node_")) {
            PathNode n;
            n.obj = vm_.newObject(cls);
            n.type = cls;
            // Native node fields (table 0x5a93b8) live in zero-filled hunk memory (0x5166fc → 0x426f30), so the
            // numeric ones read 0 when the map gives no key.
            n.obj->set("radius", Value(0.0f));
            n.obj->set("spawnflags", Value(int32_t(0)));
            n.obj->set("origin", Value(Vec3{0, 0, 0}));
            n.obj->set("angles", Value(Vec3{0, 0, 0}));
            fill(n.obj);
            n.obj->set("type", Value(pathNodeTypeName(cls))); // engine field with a getter (0x515b60)
            n.typeNum = pathNodeTypeNum(cls);
            const Value sf = n.obj->get("spawnflags");
            n.spawnflags = sf.isInt() ? sf.asInt() : 0;
            // Node key parse (0x52d280 via 0x52d0b0, key table 0x5a9670): the yaw (+0x20) starts at the sentinel -1; the
            // "angles" key (type 0xb, 0x52d1f4) is read as "%f %f %f" and only AngleNormalize360(angles[1]) (0x4240a0) is
            // stored. A yaw still at -1 becomes 0, any other yaw sets spawnflag 0x8000 (0x52d2ba..0x52d2cd): "node has an
            // angle", which the node facing (0x505dcc, 0x505935) and the goal check (0x4fef89) test. The script field
            // `angles` (type 0xb, getter 0x4f9e21) is (0, yaw, 0).
            bool hasAngles = false;
            for (const auto& [k, v] : be.fields) hasAngles = hasAngles || lower(k) == "angles";
            if (hasAngles) {
                float yaw = n.obj->get("angles").isVector() ? n.obj->get("angles").asVector()[1] : 0.0f;
                while (yaw < 0.0f) yaw += 360.0f;
                while (yaw >= 360.0f) yaw -= 360.0f;
                n.obj->set("angles", Value(Vec3{0.0f, yaw, 0.0f}));
                n.spawnflags |= 0x8000;
                n.obj->set("spawnflags", Value(int32_t(n.spawnflags)));
            }
            nodes_.push_back(std::move(n));
        } else if (cls == "info_grenade_hint") {
            // 0x51e6a0: the origin goes into the hint table (0x1c8f180, at most 512: ERR_DROP "MAX_GRENADE_HINTS (%i)
            // exceeded"), then the entity is freed (0x4d7c30), so scripts never see it.
            if (int(grenadeHints_.size()) >= kMaxGrenadeHints)
                throw std::runtime_error("MAX_GRENADE_HINTS (" + std::to_string(kMaxGrenadeHints) + ") exceeded");
            auto o = vm_.newObject(cls);
            fill(o);
            const Value org = o->get("origin");
            grenadeHints_.push_back(org.isVector() ? org.asVector() : Vec3{0, 0, 0});
        } else if (cls == "info_vehicle_node" || cls == "info_vehicle_node_rotate") {
            auto o = vm_.newObject(cls);
            fill(o);
            vehicleNodes_.push_back(o);
        } else if (startsWith(cls, "actor_")) {
            Entity& e = spawnEntity(cls);
            e.mapIndex = mapIndex;
            e.isSpawner = true;
            fill(e.obj);
            bool hasCount = false;
            for (const auto& [k, v] : be.fields) hasCount = hasCount || lower(k) == "count";
            if (!hasCount) e.obj->set("count", Value(int32_t(1)));
            const Value flags = e.obj->get("spawnflags");
            if (!(flags.isInt() && (flags.asInt() & 1))) mapStartActors.push_back(&e);
        } else if (kEntityClasses.count(cls) || (mp_ && startsWith(cls, "mp_"))) {
            // MP: the spawn points (mp_dm_spawn, mp_tdm_spawn, mp_global_intermission, ...) stay entities the gametypes look
            // up by classname (dm.gsc:107, docs/spec/mp.md).
            Entity& e = spawnEntity(cls);
            e.mapIndex = mapIndex;
            fill(e.obj);
            if (cls == "info_player_start" && !mp_) { // spawn 0x4e84a0: renamed (docs/spec/entities.md); the MP executable has no spawn function for it
                starts.push_back(e.obj);
                e.classname = "info_player_deathmatch";
                e.obj->set("classname", Value("info_player_deathmatch"));
                e.obj->set("$startdrop", Value(true)); // the think 100 ms later (0x4e84e7) drops it to the floor
            }
            if (cls == "trigger_damage") spawnTriggerDamage(e);
            if (cls == "trigger_hurt") { // spawn 0x5292a0: dmg 0 becomes 5; spawnflags 1 (start off) selects handler 6, else 7
                const Value dv = e.obj->get("dmg");
                if (!dv.isNumber() || dv.asInt() == 0) e.obj->set("dmg", Value(int32_t(5)));
                const Value sf = e.obj->get("spawnflags");
                if (sf.isNumber() && (sf.asInt() & 1)) e.obj->set("$hurtOff", Value(true));
            }
        } else if (startsWith(cls, "weapon_") && weapon(cls.substr(7))) {
            // weapon_<name> with a known weapon is an item entity (0x4f96d0 → item spawn 0x522c70).
            // Item spawn details: docs/spec/grenades.md "Item run" (map items think FinishSpawningItem at +100 ms and settle, touch 0x521a90
            // picks them up; World::runItem).
            Entity& e = spawnEntity(cls);
            e.mapIndex = mapIndex;
            fill(e.obj);
        }
    }
    if (!starts.empty()) playerStart = &starts.front();

    dropPathNodes(); // 0x4d9c3e: G_InitGame drops the nodes right after the entity spawn (0x4fa550), before the path data load
    dropSpawners();  // 0x4d9c43: then the spawners (0x5325f0)

    std::vector<std::array<float, 3>> nodePositions;
    for (const auto& n : nodes_) nodePositions.push_back(n.obj->get("origin").isVector() ? n.obj->get("origin").asVector() : Vec3{0, 0, 0});
    try {
        paths_ = PathGraph(bsp_->lump(38), std::move(nodePositions));
    } catch (const std::exception& e) {
        print(std::string("path data: ") + e.what());
    }
    buildFriendlyChains(); // 0x52d630; its errors are fatal except a bad node in a chain (printed, chains cleared)

    Entity& p = spawnEntity("player");
    p.isPlayer = true;
    // Client spawn 0x4e991e-0x4e9945: health = maxhealth = g_player_maxhealth (set by skill, see start()).
    const int maxhealth = std::atoi(cvars["g_player_maxhealth"].c_str());
    p.obj->set("health", Value(int32_t(maxhealth)));
    p.obj->set("maxhealth", Value(int32_t(maxhealth)));
    p.obj->set("team", Value("allies"));
    applySentientFieldDefaults(*p.obj); // the player's sentient (0x4e9010 links one) has the sentient fields too
    if (playerStart) {
        p.obj->set("origin", (*playerStart)->get("origin"));
        p.obj->set("angles", (*playerStart)->get("angles"));
    }
    player_ = &p;

    // AI placed without the SPAWNER flag spawn at load (inferred from the SPAWNER flag description in the
    // aitype scripts: "makes this a spawner instead of a guy").
    mapStartSpawn_ = true;
    for (Entity* sp : mapStartActors) spawnActor(*sp);
    mapStartSpawn_ = false;
}

// The entity clips of the level-start drops (0x515f80, 0x5325f0): both save and zero the contents (+0xc0) of every entity
// whose flags (+0x128) have DYNAMICPATH 0x100 and restore them afterwards. Vehicle collmaps are linked later (0x50dc40 at
// 0x4d9c6f) and actors are not spawned yet, so the clips left are the other script_brushmodels.
// TODO(spec): [stays: not read] the other entity classes linked at 0x4d9c3e.
void World::setLevelStartDropClips() {
    syncEntityClips();
    std::vector<EntityClip> clips;
    for (const EntityClip& c : collision_->entityClips()) {
        const Entity* e = entityByNumber(c.id);
        if (!e || e->classname != "script_brushmodel") continue;
        const Value sf = e->obj->get("spawnflags");
        if (sf.isInt() && (sf.asInt() & 1)) continue; // DYNAMICPATH (flags 0x300, set by 0x53346c)
        clips.push_back(c);
    }
    collision_->setEntityClips(std::move(clips));
}

// Every path node is put on the ground once at level start (0x515f80 → 0x515d70 per node; docs/spec/ai.md "Node drop"):
// a (-15,-15,0)..(15,15,30) box (mask 0x820011, no pass entity) is swept from 1 above the node origin to 256 below it.
// Starting in solid gives "is in solid", no hit "is floating"; either way the node's type (+0) becomes 0 (BAD NODE).
// Otherwise the full actor box (0x56f704 / 0x56f710, (-15,-15,0)..(15,15,72)) is tested at the hit point (start = end);
// in solid there is the same "in solid" case, else the hit point becomes the node origin (+0x14).
void World::dropPathNodes() {
    setLevelStartDropClips();
    char buf[256];
    // Debug opt-out: IW2_NODE_DROP_STRICT=0 keeps a rejected node's type (the port's old behaviour, docs/debug-flags.md).
    static const bool keepRejected = [] {
        const char* v = std::getenv("IW2_NODE_DROP_STRICT");
        return v && v[0] == '0';
    }();
    for (PathNode& n : nodes_) {
        const Value ov = n.obj->get("origin");
        const Vec3 o = ov.isVector() ? ov.asVector() : Vec3{0, 0, 0};
        const Vec3 start{o[0], o[1], o[2] + 1.0f}, end{o[0], o[1], o[2] - 256.0f};
        const TraceResult tr = collision_->trace(start, end, {-15, -15, 0}, {15, 15, 30}, 0x820011u);
        const char* what = nullptr;
        Vec3 hit{};
        if (tr.startSolid || tr.allSolid) {
            what = "is in solid";
        } else if (tr.fraction == 1.0f) {
            what = "is floating";
        } else {
            hit = {start[0], start[1], start[2] + tr.fraction * (end[2] - start[2])}; // 0x515e7e..0x515ed6
            const TraceResult t2 = collision_->trace(hit, hit, {-15, -15, 0}, {15, 15, 72}, 0x820011u);
            if (t2.startSolid || t2.allSolid) what = "is in solid";
        }
        if (what) {
            std::snprintf(buf, sizeof buf, "^3WARNING: Pathnode (%s) at (%g %g %g) %s", pathNodeTypeName(n.type).c_str(), double(o[0]),
                          double(o[1]), double(o[2]), what);
            print(buf);
            // 0x515f6f: the node becomes a BAD NODE (type 0) and keeps its map origin. The drop sphere (radius 15, centre 16
            // above the node) really overlaps a brush for every node the 39-map sweep rejects (e.g. breakout's End node
            // (194 8859 2): 13.5 units from the corner of an AI clip brush), the same test as the exe's 0x416480; a rejected
            // node in a friendly chain then clears the chain fields (0x52d8b0 -> 0x52d5d0, breakout, silotown_assault).
            if (!keepRejected) {
                n.typeNum = 0;
                n.obj->set("type", Value(std::string("BAD NODE"))); // the type getter 0x515b60 reads +0 (name table 0x5a9368)
            }
            continue;
        }
        n.obj->set("origin", Value(hit));
    }
    syncEntityClips();
}

// 0x4fc550 (actor drop to floor): the entity origin z is raised by 1 (0x591e20, written back), then a (-15,-15,0)..(15,15,30)
// box is swept with mask 0x2820011 and no pass entity (0x7ff) from that origin to the original origin 128 (0x591e3c) below.
// Only start-solid (+0x23, 0x4fc5e9) is tested: then the origin stays 1 higher and the result is 1. Otherwise the origin moves to
// start + (end - start) * fraction, which is the end point when nothing is hit (no "floating" case), and the result is 0.
bool World::dropActorToFloor(Entity& e) {
    const Value ov = e.obj->get("origin");
    if (!ov.isVector()) return false;
    const Vec3 o = ov.asVector();
    const Vec3 start{o[0], o[1], o[2] + 1.0f}, end{o[0], o[1], o[2] - 128.0f};
    e.obj->set("origin", Value(start));
    const TraceResult tr = collision_->trace(start, end, {-15, -15, 0}, {15, 15, 30}, 0x2820011u);
    if (tr.startSolid) return true;
    e.obj->set("origin", Value(Vec3{start[0] + (end[0] - start[0]) * tr.fraction, start[1] + (end[1] - start[1]) * tr.fraction,
                                    start[2] + (end[2] - start[2]) * tr.fraction}));
    return false;
}

// 0x4e82b0: the think of the start point, once (the spawn 0x4e84a0 sets the think time to the level time + 100 ms). Three sweeps of the player
// box (-15,-15,0)..(15,15,70) with mask 0x281c011 that pass the point itself: up 128 from the origin to find the head room (0x591e3c), then down
// 256 (0x591ffc) from where that one ended, then one of zero length at the final point, whose start-solid flag only prints "WARNING: Spawn point
// entity %i is in solid at (%i, %i, %i)" (0x583eb8). The point's origin and its trajectory base become the end of the second sweep (a floor
// further than 128 below the old height is not reached: the origin z stays within [z - 128, z + 128]); its velocity and trajectory delta are
// cleared. TODO(spec): [stays: not modelled] the second sweep's hit entity number, which the think stores in the entity word at +0xc.
// The player spawned before this think (the client spawn 0x4da4ca runs ahead of the first frame) and stands at the point's old height + 9 (0x4e8860).
void World::dropPlayerStart(Entity& e) {
    e.obj->set("$startdrop", Value());
    const Value ov = e.obj->get("origin");
    if (!ov.isVector()) return;
    const Vec3 o = ov.asVector();
    const Vec3 mins{-15, -15, 0}, maxs{15, 15, 70};
    const uint32_t mask = 0x281c011u;
    const Vec3 up{o[0], o[1], o[2] + 128.0f};
    const TraceResult t1 = collision_->trace(o, up, mins, maxs, mask);
    const Vec3 top{o[0], o[1], o[2] + (up[2] - o[2]) * t1.fraction};
    const Vec3 down{top[0], top[1], top[2] - 256.0f};
    const TraceResult t2 = collision_->trace(top, down, mins, maxs, mask);
    const Vec3 fin{top[0], top[1], top[2] + (down[2] - top[2]) * t2.fraction};
    if (collision_->trace(fin, fin, mins, maxs, mask).startSolid) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "WARNING: Spawn point entity %i is in solid at (%i, %i, %i)\n", e.number, int(fin[0]), int(fin[1]), int(fin[2]));
        print(buf);
    }
    e.obj->set("origin", Value(fin));
}

// 0x5325f0 (G_InitGame 0x4d9c43, right after the node drop 0x4d9c3e): every spawner (eType 0xa, set by the spawner init
// 0x532740 for an actor_* entity with spawnflags bit 1) is dropped to the floor with 0x4fc550, with the same DYNAMICPATH
// clip rule as the node drop. An allsolid spawner prints "^3Spawner at (%g %g %g) is in solid" (0x58f7ec) with its origin
// before the drop and gets bit 0 of +0xa2 cleared (0x5326d9; TODO(spec): [stays: no reader found] what reads that bit, not modelled).
void World::dropSpawners() {
    setLevelStartDropClips();
    char buf[160];
    for (const auto& ep : entities_) {
        Entity& e = *ep;
        if (!e.isSpawner || e.obj->removed) continue;
        const Value sf = e.obj->get("spawnflags");
        if (!(sf.isInt() && (sf.asInt() & 1))) continue; // a placed actor_* is dropped when it spawns (0x4fc640)
        const Value ov = e.obj->get("origin");
        if (!ov.isVector()) continue;
        const Vec3 o = ov.asVector();
        if (dropActorToFloor(e)) {
            std::snprintf(buf, sizeof buf, "^3Spawner at (%g %g %g) is in solid", double(o[0]), double(o[1]), double(o[2]));
            print(buf);
        }
    }
    syncEntityClips();
}

// Spawns an AI from an actor spawner: copies the spawner's key/values, runs aitype/<class>.gsc::main() on the new
// actor, notifies the spawner "spawned", and starts animscripts/init.gsc::main() (docs/spec/ai.md).
void World::recordSpawnRefusal(const Entity& spawner, const Value& count, const std::string& reason) {
    if (mapStartSpawn_) return;
    SpawnerStats& st = spawnerStats_[spawner.number];
    if (st.initialCount < 0 && count.isInt()) st.initialCount = count.asInt();
    ++st.refusals[reason];
    st.lastRefusal = reason;
    st.lastRefusalMs = timeMs_;
}

Entity* World::spawnActor(Entity& spawner, bool force, const Value& targetname) {
    // 0x532200..0x532229: the bool dvar ai_disableSpawn (registered at 0x4d89d7, default 0; 0x1c14880) refuses every
    // dospawn / stalingradspawn. The map-start actors do not go through this core (0x4fc640 directly).
    if (!mapStartSpawn_) {
        const auto it = cvars.find("ai_disableSpawn");
        if (it != cvars.end() && std::atoi(it->second.c_str()) != 0) {
            print("Attempted spawn prevented by ai_disableSpawn.");
            recordSpawnRefusal(spawner, spawner.obj->get("count"), "ai_disableSpawn");
            return nullptr;
        }
    }
    const Value count = spawner.obj->get("count");
    if (count.isInt() && count.asInt() <= 0) return nullptr;

    const Value tn = spawner.obj->get("targetname");
    const std::string spawnerName = tn.isString() ? tn.toString() : std::string("<unnamed>"); // 0x5875f4
    // dospawn (arg3 == 0, 0x532242) refuses a spawnpoint that would telefrag (0x4e8500, "^3couldn't spawn from %s because
    // spawnpoint would telefrag", 0x58f88c) and, once the level runs (0x1c61048 == 0, 0x532288), one the player can see:
    // the player's eye (0x514f70) sees the actor box at the spawner's origin (0x532100, passing the player and the
    // spawner) -> "^3couldn't spawn from %s because player can see spawnpoint" (0x58f850). Both return undefined.
    // stalingradspawn passes force (arg3 = 1) and skips both tests.
    if (!force) {
        if (spawnWouldTelefrag(spawner)) {
            print("^3couldn't spawn from " + spawnerName + " because spawnpoint would telefrag");
            recordSpawnRefusal(spawner, count, "spawnpoint would telefrag");
            return nullptr;
        }
        if (!levelInitializing_ && player_) {
            const Value so = spawner.obj->get("origin");
            if (so.isVector() && sightToActorBox(eyePosition(*player_), so.asVector(), player_->number, spawner.number)) {
                print("^3couldn't spawn from " + spawnerName + " because player can see spawnpoint");
                recordSpawnRefusal(spawner, count, "player can see spawnpoint");
                return nullptr;
            }
        }
    }
    // The spawned entity is a copy of the spawner (0x4f95b0) with spawnflags bit 0 cleared (0x53234e); the actor spawn
    // 0x4fc640 reads its flags: bit 2 (forcespawn) and bit 4 (undeletable, skipped by 0x4fcaf0). Kept as "$spawnflags"
    // because the port does not copy the script field spawnflags.
    const Value spawnerFlags = spawner.obj->get("spawnflags");
    const int actorFlags = (spawnerFlags.isInt() ? spawnerFlags.asInt() : 0) & ~1;
    // The actor pool has 32 slots (FUN_004fc8d0 scans 0x20 slots of 0x21a4 bytes); a corpse conversion (0x4fdba0 ->
    // 0x4fc960) or a freed entity returns its slot. With no free slot (0x4fc67c) an entity with spawnflags 2 frees one
    // actor (0x4fcaf0, World::freeActorForForceSpawn) and allocates again (0x4fc68c); otherwise, or when that fails too,
    // the fresh entity is freed (0x4d7c30) and dospawn reports "couldn't spawn from %s because there are no free actors"
    // (0x532398), returning undefined; the spawner's count is untouched (it is decremented only after a successful
    // spawn, 0x5325ca).
    {
        auto liveActors = [this] {
            int live = 0;
            for (const auto& e : entities_)
                if (e->isActor && !e->obj->removed && !e->ai.corpse) ++live;
            return live;
        };
        bool full = !actorPoolUnlimited_ && liveActors() >= 32;
        if (full && (actorFlags & 2) && freeActorForForceSpawn()) full = liveActors() >= 32;
        if (full) {
            // a map-start placed actor is freed silently (G_FreeEntity at 0x4fc6aa, which frees its script object too); the
            // message is dospawn's (0x532398)
            if (mapStartSpawn_) freeEntity(spawner);
            else print("^3couldn't spawn from " + spawnerName + " because there are no free actors");
            recordSpawnRefusal(spawner, count, "no free actors");
            return nullptr;
        }
    }
    if (count.isInt()) spawner.obj->set("count", Value(int32_t(count.asInt() - 1)));
    if (!mapStartSpawn_) {
        SpawnerStats& st = spawnerStats_[spawner.number];
        if (st.initialCount < 0 && count.isInt()) st.initialCount = count.asInt();
        ++st.spawned;
        st.lastSpawnMs = timeMs_;
    }

    const std::string cls = spawner.classname;
    Entity& a = spawnEntity(cls);
    a.isActor = true;
    a.obj->kind = "actor";
    // Spawned AI keep the spawner's key/values except its targetname: dospawn copies the spawner (0x4f95b0) and sets the
    // copy's targetname (+0x120) to the optional argument, none without one (0x53233c -> 0x4634c0). Map-start AI (no
    // spawner flag 1) are the placed entity itself (0x4fc640 turns it into the actor), so they keep it; the port spawns
    // a new entity for them and removes the placed one below. A real spawner (flag 1) is never freed by a spawn: the spawn
    // only decrements a positive count (0x5325ca..0x5325d8).
    const Value flags = spawner.obj->get("spawnflags");
    const bool placed = !(flags.isInt() && (flags.asInt() & 1));
    for (const auto& [k, v] : spawner.obj->fields)
        if (k != "spawnflags" && k != "count" && (placed || k != "targetname")) a.obj->set(k, v);
    if (targetname.isDefined()) a.obj->set("targetname", targetname);
    a.obj->set("classname", Value(cls));
    a.obj->set("$spawnflags", Value(int32_t(actorFlags)));
    // 0x4fc640 -> 0x4fc550 (0x4fc66c): an actor spawn without the SPAWNER flag drops the entity to the floor before the actor
    // slot is allocated; dospawn clears the copy's spawnflags bit 0 (0x53234e) and calls 0x4fc640, so runtime spawns are
    // dropped again from the spawner's (already dropped, 0x5325f0) origin. A map-start placed actor is dropped by the exe
    // inside the entity spawn (G_SpawnEntitiesFromString 0x4fa550 -> G_CallSpawn 0x4f9770 -> 0x4fc640), in entity-string
    // order, when only the entities before it are linked: of those only script_brushmodels (contents 1) are in the mask
    // 0x2820011 (script_model 0x2080, actors 0x4000; the player and vehicle collmaps come later). The port spawns these
    // actors at the end of prepareStart, so the drop uses the brush models with a lower entity number (map order).
    if (mapStartSpawn_) {
        const std::vector<EntityClip> all = collision_->entityClips();
        std::vector<EntityClip> before;
        for (const EntityClip& c : all) {
            const Entity* ce = entityByNumber(c.id);
            if (ce && ce->classname == "script_brushmodel" && c.id < spawner.number) before.push_back(c);
        }
        collision_->setEntityClips(std::move(before));
        dropActorToFloor(a);
        collision_->setEntityClips(all);
    } else {
        dropActorToFloor(a);
    }
    a.obj->set("team", Value(startsWith(cls, "actor_axis") ? "axis" : startsWith(cls, "actor_ally") ? "allies" : "neutral"));
    useAnimTree(a, "generic_human"); // AI use the generic_human tree (inferred from animscripts' #using_animtree)
    applyActorFieldDefaults(*a.obj); // docs/spec/ai.md
    // 0x4fc80d: the script goal block (+0x764) starts at the spawn origin (copied to the working goal 0x748 at 0x4fc831,
    // goalradius 4 / goalheight 80 through the setters 0x5061f0 / 0x506220), so a setgoalvolume right after the spawn
    // tests the volume against the spawn point (newvillers spawnedGuySetsGoalVolume).
    a.obj->set("$goalpos", a.obj->get("origin"));
    // movemode is a byte enum shown as "stop", "stop soon", "walk", "run" (getter 0x536960); the zeroed actor
    // starts at "stop". anim_pose (+0x146) starts as string 0; animscripts/init.gsc:220 sets it before anything reads it.
    a.obj->set("movemode", Value("stop"));
    a.obj->set("anim_pose", Value("stand"));
    const std::string aitype = "aitype/" + cls.substr(6) + ".gsc";
    try {
        vm_.start(aitype, "main", {}, Value(a.obj));
    } catch (const std::exception& e) {
        print("aitype " + aitype + ": " + e.what());
    }
    // 0x4fdee0 / spawn 0x532558: animscripts/init runs as a plain thread (not the actor's animscript), then the
    // bottom state (exposed) starts, and only then is the spawner notified "spawned" (0x5325ad).
    try {
        vm_.start("animscripts/init.gsc", "main", {}, Value(a.obj));
    } catch (const std::exception& ex) {
        print(std::string("animscripts/init: ") + ex.what());
    }
    { // 0x4fc7dd: the base look block starts at the spawn angles
        const Value av = a.obj->get("angles");
        const Vec3 sa = av.isVector() ? av.asVector() : Vec3{0, 0, 0};
        setFacing(a, false, sa[0], sa[1]);
    }
    a.ai.baseStateMs = timeMs_;
    aiStart(a, a.ai.stack[0]);
    vm_.notify(spawner.obj, "spawned", {Value(a.obj)});
    // A map-start actor (placed entity) is replaced by its actor; real spawners (flag 1) stay findable (0x5325ca-0x5325d8 only
    // decrement the count; demolition tank() calls dospawn on getentarray("wounded_drag")[0] and then [1]).
    if (placed && count.isInt() && count.asInt() - 1 <= 0) spawner.obj->removed = true;
    return &a;
}

// G_FreeEntity (0x4d7c30) resets the entity (after the unlink 0x419700 at 0x4d7ce3), whose state holds the loop sound index (ent+6, set by
// playloopsound 0x4ef3f0), and the client replays the loops of the entities in its snapshot (0x4aaf90): a freed entity's loops end with it, a
// deleted bomb stops ticking. The same holds for the loops the port starts for an entity by itself: the vehicle's idle / engine blend and turret
// spin voices (0x510be0) and a mounted MG's fire loop (0x51b320), which would otherwise play on from their last origin once the tank or the gun
// is deleted (crossroads: the destroyed tiger's MG kept firing). A freed sound_blend entity is no longer sent, so its loop ends too (0x4ac8a0).
void World::stopEntitySounds(Entity& e) {
    auto stop = [this](int& h) {
        if (h > 0) stopSound(h);
        h = 0;
    };
    if (const Value h = e.obj->get("$loopsound"); h.isNumber()) {
        stopSound(h.asInt());
        e.obj->set("$loopsound", Value());
        e.obj->set("$loopalias", Value());
    }
    if (const Value h = e.obj->get("$blendhandle"); h.isNumber()) {
        stopSound(h.asInt());
        e.obj->set("$blendhandle", Value());
    }
    if (e.vehicle) {
        stop(e.vehicle->idleHandle);
        stop(e.vehicle->engHandle);
        stop(e.vehicle->spinHandle);
    }
    if (e.turret && e.turret->loopHandle > 0) {
        stopSound(e.turret->loopHandle);
        e.turret->loopHandle = -1;
        e.turret->loopSound.clear();
    }
}

void World::deleteEntityScripted(Entity& e) {
    connectEntityPaths(e); // 0x4d7c30: freeing an entity with the DYNAMICPATH flag gives its paths back (0x5197a0)
    // delete (0x4ef570): notify "death" (0x46d0f0), then G_FreeEntity (0x4d7c30), which frees the script object (0x4670b0).
    vm_.notify(e.obj, "death");
    // G_FreeEntity (0x4d7c30, call at 0x4d7d87): an actor's turret (+0x2114) it owns is released (0x549a60), so the gun is usable again.
    if (e.usingTurret) turretStateFinish(e);
    // The actor free (0x4fc960, called at 0x4d7d87 for an entity with an actor): the animscript is killed (0x4fc99f -> 0x53ac40,
    // notify "killanimscript") while the VM runs, so the script thread of a deleted or evicted actor ends with its endon("killanimscript")
    // instead of running on a freed entity.
    if (e.isActor) {
        killActorAnimScript(e);
        releaseSentient(e);      // 0x4fc9d2
        clearActorReferences(e); // 0x4fc9e0..0x4fca43
    }
    stopEntitySounds(e);
    releaseEntityLinks(e);
    vm_.freeObject(e.obj);
}

// G_FreeEntity (0x4d7c30) hands the entity's script object to 0x4670b0 (call at 0x4d7ea7) with no condition on the entity kind, so
// every engine free (exploded grenade or rocket, picked-up item, fired trigger_once, trigger_damage with its remove flag) cancels
// the waits and endons on the object the same way as a scripted delete (docs/spec/gsc-vm.md "Freeing a script object").
// G_FreeEntity's bookkeeping for any entity: its own link goes (0x4d7c71 -> 0x4d6720), then every entity linked to it (head +0x1cc,
// loop 0x4d7c80..0x4d7cb6: the child's link record +0x1d0 and 0x4d6720). 0x4d6720 leaves the child where it is: the trajectories are
// rebased on the current placement with no motion, so the child simply stops following. A corpse clears its slot (0x4d7e31).
void World::releaseEntityLinks(Entity& e) {
    unlinkEntity(e);
    std::vector<int> children;
    for (const auto& [number, link] : links_)
        if (link.parent == e.number) children.push_back(number);
    for (int number : children)
        if (Entity* child = entityByNumber(number)) unlinkEntity(*child);
        else links_.erase(number);
    if (playerLink_ && playerLink_->parent == e.number) playerLink_.reset();
    if (e.isActor && e.ai.corpse) corpses_.release(e.number);
}

// What a freed entity no longer needs: its animation state, attachments and scripted placement. The entity stays in entities_
// (numbers are not reused) with its removed script object.
void World::releaseFreedEntityState(Entity& e) {
    if (e.anim) e.anim.reset();
    e.animTree.clear();
    e.attachments.clear();
    e.scripted.reset();
}

void World::freeEntity(Entity& e) {
    if (e.obj->removed) return; // already freed
    stopEntitySounds(e);
    // Its own link and every link to it go, as in deleteEntityScripted (0x4d7c30, child list ent+0x1cc): a player linked to a
    // deleted trigger (sd.gsc bombzone_think deletes the bomb zones after a plant without unlinking the planter) moves again.
    releaseEntityLinks(e);
    vm_.freeObject(e.obj);
}

void World::start() {
    prepareStart();
    runLevelMain();
}

void World::prepareStart() {
    // maps/_load.gsc sets level.script from getcvar("mapname"), so the cvar must name the running map before the
    // level script starts (docs/spec/ui.md, intro screen).
    cvars["mapname"] = mapName_;
    // Skill-health dvar cluster (registered in FUN_00449b10, defaults per the 1.3 exe): g_gameskill range 0..3
    // (0x446b33, default 1 = Regular), g_player_maxhealth 500, player_healthEasy/Medium/Hard/Fu 500/275/165/115,
    // player_deathInvulnerableTime 1000 ms. The default is the exe's 1: with 0 (Easy) the scripts' low-health cutoff is 0.01
    // and the red screen overlay practically never shows. The front end's difficulty menu sets the cvar before a start.
    if (cvars.find("g_gameskill") == cvars.end()) cvars["g_gameskill"] = "1";
    // ai_corpseCount (0x4d8889, range 0..64, flags 0x1003). DELIBERATE DEVIATION: the exe's default is 5, openiw2's is 20 (corpses.h).
    if (cvars.find("ai_corpseCount") == cvars.end()) cvars["ai_corpseCount"] = std::to_string(kCorpseCountDefault);
    corpses_.setCount(corpseCountDvar()); // G_InitGame 0x4d9a9b
    // ai_playerNearAccuracy / ai_playerNearRange / ai_playerFarAccuracy / ai_playerFarRange (0x4d88c7..0x4d8934, flags 0x1002; float dvars
    // 0..1, 0..max, 0..1, 0..max): the player's accuracy in the AI threat score, see World::threatAccuracy.
    for (const auto& [name, def] : {std::pair<const char*, const char*>{"ai_playerNearAccuracy", "0.5"}, {"ai_playerNearRange", "800"},
                                    {"ai_playerFarAccuracy", "0.1"}, {"ai_playerFarRange", "2000"}})
        if (cvars.find(name) == cvars.end()) cvars[name] = def;
    cvars["player_healthEasy"] = "500";
    cvars["player_healthMedium"] = "275";
    cvars["player_healthHard"] = "165";
    cvars["player_healthFu"] = "115";
    cvars["g_player_maxhealth"] = "500";
    cvars["player_deathInvulnerableTime"] = "1000";
    // FUN_004467b0 ("apply game skill", called once at game start 0x4d8788): pick the per-skill player health
    // into g_player_maxhealth and set player_deathInvulnerableTime to 4000/1000/100/100 ms for skill 0..3.
    // This is the ONLY engine-side skill scaling — damage and NPC health are skill-blind (G_Damage 0x528050).
    static const char* const kSkillHealthCvar[4] = {"player_healthEasy", "player_healthMedium", "player_healthHard", "player_healthFu"};
    static const int kSkillDeathInvulMs[4] = {4000, 1000, 100, 100};
    int skill = std::atoi(cvars["g_gameskill"].c_str());
    if (skill < 0) skill = 0;
    if (skill > 3) skill = 3;
    cvars["g_player_maxhealth"] = cvars[kSkillHealthCvar[skill]];
    cvars["player_deathInvulnerableTime"] = std::to_string(kSkillDeathInvulMs[skill]);
    spawnMapEntities();
    if (carriedPlayer_ && player_) { // persistent level change (reader 0x4e6de0 from 0x4da4d2): weapons, health, stats words
        inventory(*player_) = carriedPlayer_->inventory;
        if (!carriedPlayer_->weapon.empty()) player_->obj->set("$weapon", Value(carriedPlayer_->weapon));
        // Entity range table 0x56eeb0 (0x4e6bc0): +0x13c health, +0x140 maxhealth replace the client spawn's g_player_maxhealth.
        if (carriedPlayer_->health) player_->obj->set("health", Value(int32_t(*carriedPlayer_->health)));
        if (carriedPlayer_->maxhealth) player_->obj->set("maxhealth", Value(int32_t(*carriedPlayer_->maxhealth)));
        // Client range table 0x56eec8 (0x4e5b50): ps+0x108..+0x117; the health / max health copies follow the entity, the dead yaw
        // (+0x10c) is restored. Not carried: stance, origin, view angles, pm_flags.
        playerDeadYaw_ = carriedPlayer_->deadYaw;
        carriedPlayer_.reset();
    }
    linkVehicleNodes();
    initMapTurrets();
    syncEntityClips();
    // 0x516b70 (after the entity spawn 0x4fa5c0, 0x4fdf30; before the first frame 0x4da970): every entity with the DYNAMICPATH
    // flags 0x300 -- set by script_brushmodel spawn 0x533440 when spawnflags bit 1 is set (0x53346c) -- disconnects its paths
    // (0x519860). The level script's main() starts after it: 0x4da470 calls 0x4fa5c0, 0x4fdf30, 0x516b70 and then the
    // main thread (0x46da30 / 0x464ea0 at 0x4da50e), then the first G_RunFrame (0x4da524).
    for (const auto& ep : entities_) {
        if (ep->classname != "script_brushmodel" || ep->obj->removed) continue;
        const Value sf = ep->obj->get("spawnflags");
        if (sf.isInt() && (sf.asInt() & 1)) disconnectEntityPaths(*ep);
    }
    vm_.level()->set("script", Value(mapName_));
}

void World::runLevelMain() {
    // The server spawn runs the frame start 0x44a6a0 (level.time += 50, framenum + 1) at 0x448985 right before 0x4da470,
    // which starts the level's main thread (0x4da50e) and runs the first G_RunFrame (0x4da524): both at level time 50.
    // TODO(spec): [stays: not read] which part of prepareStart's entity spawning the exe does at time 0 (G_InitGame) and which at 50
    // (0x4da470 -> 0x4fa5c0); here all of it is at 0.
    timeMs_ += 50;
    vm_.setTime(timeMs_);
    vm_.start("maps/" + mapName_ + ".gsc", "main", {}, Value(vm_.level())); // self = level: maps/duhoc_assault.gsc main() threads read self fields (inferred)
    // Threads the init code woke by notify were appended to the current frame list (counter 0x9bef20), which the first
    // Scr_RunFrame runs before the next frame's list that holds the timed waits (VM_Notify 0x46ca60, Scr_RunFrame 0x46f5c0).
    vm_.drainReady();
    // The exe's script lists are keyed by a frame counter (0x9bef20): a thread that init code left in `wait 0.05` is in the
    // NEXT frame's list, so something already ran the current one. moscow/matmata need that: matmata's start trigger_multiple
    // (the player stands inside it) must fire and spawn the jeep before ridein's `wait 0.05` ends and does getent("jeep").
    // The exe does run one full G_RunFrame right after starting main (0x4da470: 0x4da524 G_RunFrame(0, 0), no time budget),
    // inside the server spawn 0x4488b0 and before the level counts as loaded (0x448aab -> 0x4da540 clears 0x1c61048).
    // That frame does not advance the time again (the frame start already ran above).
    frame(false);
    levelInitializing_ = false;
}

Entity* World::entityByNumber(int number) {
    for (const auto& e : entities_)
        if (e->number == number) return e.get();
    return nullptr;
}

void World::frame(bool advanceTime) {
    if (advanceTime) timeMs_ += 50;
    if (player_) { // the player's velocity for the AI (TODO(spec): [stays: the host owns the player state] the original reads ps->velocity)
        const Value po = player_->obj->get("origin");
        if (po.isVector()) {
            const Vec3 o = po.asVector();
            if (havePlayerPrev_) player_->velocity = {(o[0] - playerPrev_[0]) * 20.0f, (o[1] - playerPrev_[1]) * 20.0f, (o[2] - playerPrev_[2]) * 20.0f};
            playerPrev_ = o;
            havePlayerPrev_ = true;
        }
    }
    ++frameNumber_; // level.framenum (0x44a6a0)
    if (mp_) mpFrame();
    syncEntityClips();
    if (fxEvents_.size() > 4096) fxEvents_.erase(fxEvents_.begin(), fxEvents_.end() - 4096); // nobody draining
    if (playerKnockbacks_.size() > 64) playerKnockbacks_.clear(); // a host without a player state (iw2game) never drains them
    for (auto& l : loopedFx_)
        if (timeMs_ >= l.nextMs) {
            fxEvents_.push_back({fxNames_[size_t(l.id)], l.origin, Vec3{0, 0, 1}});
            l.nextMs = timeMs_ + int64_t(l.delayS * 1000.0f);
        }
    // G_RunFrame (0x4da970) runs in eight stages (jump table 0x4db27c; stage counter 0x1c6105c, reset by the frame start
    // 0x44a6a0 that adds 50 ms to level.time), then the client end frames (docs/spec/ai.md "Server frame order"):
    //   1 (0x4da99f) 0x4e8160: the player's queued usercmds (0x409ed0 -> 0x4e7ee0 -> ClientThink 0x4e7bc0) and the eye
    //     trail 0x5154b0; 0x4e8180: the moved byte and G_TouchTriggers 0x4e7320 (triggers and items); the level change;
    //   2 (0x4daa14) every entity (from 1) the animation weight update 0x447ec0 -> 0x476960, then the queued "trigger"
    //     touches (0x1c610b4) are taken over;
    //   3 (0x4dab00) those "trigger" notifies are sent, each trigger once per pass; after each pass the current frame's list runs;
    //   4 (0x4dac9c) the animation time step of every entity (from 1);
    //   5 (0x4daefc) what was filed since runs, then the freed objects (0x467150; frame counter 0x9bef20 + 1);
    //   6 (0x4daf94) bad places (0x523a60);
    //   7 (0x4dafc6) 0x409ed0 / 0x5154b0 again (usercmds that arrived since stage 1), and, with ps +0x7c bit 0x20000 (in a
    //     vehicle, the bit VEH_LinkPlayer 0x511624 tests), G_RunEntity of the vehicle at entity +0xf4;
    //   8 (0x4db048) G_RunEntity (0x4da7e0, once per frame per entity, +0x130 = frame number) of every entity in number
    //     order, an entity's link parent (+0x1c8) first;
    //   then (0x4db11d) for every client in use 0x530cf0 and ClientEndFrame (0x4e7f90), then 0x4d9710, 0x517c30, 0x52b070,
    //   0x4da2d0, 0x4da0e0. The server frame end (0x44a900) then processes the save queue (0x44a230) and builds the
    //   snapshot (0x4db2b0).
    vm_.setTime(timeMs_);
    // Stage 1. The player's move itself runs in the front end before this frame; the use part of ClientThink runs here.
    runPlayerUse();
    updatePlayerMoved();
    playerNodeClaim(); // 0x4e826b, before the triggers
    deliverActorTouches(); // stage 3: the actors touched during the previous frame's stage 8
    runTriggers(); // G_TouchTriggers' triggers; their "trigger" notifies are stage 3
    touchItems();  // G_TouchTriggers' items (Touch_Item 0x521a90)
    vm_.drainReady(); // stage 3 (0x4dac2a, also with no touches): the frame's whole list runs here, timed threads included, before the animation step
    // Stages 2 and 4 (0x4dacd0..0x4daeb8): every entity with an animation tree steps it (0x476c80 / 0x476490)
    // and, after each step that ends at a notetrack, runs the threads that notify woke at once (0x46d560 at 0x4dadc3,
    // 0x4da692) before the next entity's animation moves. So a script that waits for one entity's "end" can start
    // waiting for another entity's "end" in the same frame (duhoc_assault: the drag camera and the dragging soldier end
    // together). TODO(spec): [stays: splitting the step is a larger change to the frame order] the exe splits the step at every notetrack; here the threads run after the whole 50 ms step,
    // and the weight update (stage 2, for all entities before any time step) runs inside each entity's update.
    // Stage 2 (0x447ec0 -> 0x476960): the weight update of every entity first, which also moves each node's old time up ...
    for (size_t ei = 0; ei < entities_.size(); ++ei) {
        Entity* e = entities_[ei].get();
        if (e->anim && !e->obj->removed) e->anim->updateWeights(0.05f);
    }
    // ... stage 4 (0x4dacd0): the time step, cut at the first notetrack (0x476c80 fraction * 0.05 + 0.001; the rest of the
    // 50 ms is not played), the woken threads run at once after a cut step.
    for (size_t ei = 0; ei < entities_.size(); ++ei) {
        Entity* e = entities_[ei].get();
        if (!e->anim || e->obj->removed) continue;
        ObjectPtr obj = e->obj;
        bool notified = false;
        e->anim->updateTruncated(0.05f, true, [this, obj, &notified](const std::string& notifyName, const std::string& note) {
            vm_.notify(obj, notifyName, {Value(note)});
            notified = true;
        });
        if (notified) vm_.drainReady();
    }
    for (size_t i = 0; i < pendingNotifies_.size();) {
        if (pendingNotifies_[i].atMs <= timeMs_) {
            const auto p = pendingNotifies_[i];
            pendingNotifies_.erase(pendingNotifies_.begin() + long(i));
            vm_.notify(p.obj, p.name);
        } else {
            ++i;
        }
    }
    vm_.runFrame(timeMs_); // stage 5
    // The entities freed before this point have had their script objects released (0x467150); the original's slot is free again
    // and keeps nothing, so their animation state goes too (an actor's full tree is about 100 KB, and freed entities stay listed).
    for (const auto& ep : entities_)
        if (ep->obj->removed) {
            stopEntitySounds(*ep); // an object freed without freeEntity (the MP paths set the flag directly)
            releaseFreedEntityState(*ep);
        }
    runBadPlaces();        // stage 6
    // Stage 7: the vehicle the player rides runs first.
    if (player_ && (pmFlags_ & 0x20000u) && player_->usingVehicle >= 0)
        if (Entity* v = entityByNumber(player_->usingVehicle)) runEntity(*v);
    runEntityPass(); // stage 8
    debugActorCounts();
    sampleFireMonitor();
    updatePlayerLink(); // ClientEndFrame (0x4e7f90, 0x4db144) after the entity pass
    useEdge_ = 0;
    edgeButtons_ = 0;   // ... which clears the went-down button bits (client +0x8640)
    trimCorpses();      // 0x4db159
    runDeathScreen();
    processSaves(); // 0x44a230 at the server frame end (0x44a91f), after G_RunFrame and before the snapshot
    if (mp_) mpRecordClientViews(); // the views a follower interpolates (src/game/mpspectate.cpp)
    if (mp_) mpKillcamEndFrame(); // spectator follow, archivetime trimming and the frame archive (src/game/mpkillcam.cpp)
    if (mp_ && (mp_->restartState == 1 || mp_->restartQueued)) mpFastRestart(); // the queued fast_restart (map_restart, src/game/mpgametypes.cpp)
}

// G_RunEntity (0x4da7e0): once per frame (+0x130 == level.framenum returns at once); a linked entity runs its parent
// first (stage 8 0x4db082..0x4db08e) and then follows it (0x4d7170); the dispatch 0x4da720 then runs the missile
// (eType 3, G_RunMissile 0x526c30), the item (eType 2, G_RunItem 0x523040), the script model (eType 5, 0x52ccb0) or the
// think (0x4da090: movers, vehicles, turrets, actors). Clients run nothing here. 0x1c61064 holds the running number.
// TODO(spec): [stays: a change of the frame structure, not attempted] the port runs every part that applies to the entity, in this fixed order.
void World::runEntity(Entity& e) {
    if (e.obj->removed || e.isPlayer || e.isSpawner || e.number < 0) return;
    if (size_t(e.number) >= entityRunFrame_.size()) entityRunFrame_.resize(size_t(e.number) + 64, -1);
    if (entityRunFrame_[size_t(e.number)] == frameNumber_) return;
    entityRunFrame_[size_t(e.number)] = frameNumber_;
    if (const auto lit = links_.find(e.number); lit != links_.end())
        if (Entity* parent = entityByNumber(lit->second.parent)) runEntity(*parent);
    const int prevRunning = runEntityNumber_;
    runEntityNumber_ = e.number;
    followLink(e);
    runMover(e);
    if (e.classname == "script_vehicle") thinkVehicle(e);
    if (e.classname == "sound_blend") updateSoundBlend(e);
    if (e.turret && !e.obj->removed) thinkTurret(e);
    if (e.grenade && !e.obj->removed) runGrenade(e);
    else if (e.rocket && !e.obj->removed) runRocket(e);
    if (e.classname.rfind("weapon_", 0) == 0 || e.classname == "playercorpse") runItem(e);
    if (timeMs_ >= 100 && e.classname == "info_player_deathmatch" && !e.obj->removed && e.obj->get("$startdrop").truthy()) dropPlayerStart(e); // spawned at level time 0, thinks at 0 + 100
    if (e.scripted && !e.isActor && !e.obj->removed) updateScriptedAnim(e); // 0x52ccb0
    if (e.isActor) thinkActor(e);
    runEntityNumber_ = prevRunning;
}

void World::runEntityPass() {
    for (size_t i = 0; i < entities_.size(); ++i) runEntity(*entities_[i]); // entities_ is in number order
    runEntityNumber_ = -1;
    pruneMissiles();
    pruneMovers();
}

const std::map<std::string, std::string>* World::weapon(const std::string& name) {
    const std::string key = lower(name);
    auto it = weapons_.find(key);
    if (it == weapons_.end()) {
        std::optional<std::map<std::string, std::string>> def;
        if (auto d = vfs_.read((mp_ ? "weapons/mp/" : "weapons/sp/") + key)) { // MP: the weapons/mp files (docs/spec/mp.md)
            std::string text(d->begin(), d->end());
            std::vector<std::string> parts;
            size_t start = 0;
            for (size_t i = 0; i <= text.size(); ++i)
                if (i == text.size() || text[i] == '\\') { parts.push_back(text.substr(start, i - start)); start = i + 1; }
            if (!parts.empty() && parts[0] == "WEAPONFILE") {
                def.emplace();
                for (size_t i = 1; i + 1 < parts.size(); i += 2) (*def)[lower(parts[i])] = parts[i + 1];
                // The parsed def is normalised (0x507630): a maxDamageRange missing or <= 0 becomes 999999.0 (0x497423f0),
                // a minDamageRange missing or <= 0 becomes 999999.25 (0x497423f2), so a weapon that names only `damage`
                // deals full damage at any distance (docs/spec/weapons.md "Damage range defaults"; the armoredcar turret gun).
                for (const auto& [key, dflt] : std::initializer_list<std::pair<const char*, const char*>>{
                         {"maxdamagerange", "999999.0"}, {"mindamagerange", "999999.25"}}) {
                    const auto it = def->find(key);
                    const float f = it == def->end() ? 0.0f : float(std::atof(it->second.c_str()));
                    if (f <= 0.0f) (*def)[key] = dflt;
                }
            }
        }
        it = weapons_.emplace(key, std::move(def)).first;
    }
    return it->second ? &*it->second : nullptr;
}

int World::nearestNode(const std::array<float, 3>& p) const {
    int best = -1;
    float bestD = 1e30f;
    for (size_t i = 0; i < paths_.size(); ++i) {
        const auto& q = paths_.position(i);
        const float d = (p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + 4.0f * (p[2] - q[2]) * (p[2] - q[2]);
        if (d < bestD) { bestD = d; best = int(i); }
    }
    return best;
}

// An actor thinks once per frame (src/game/actorstate.cpp); corpses no longer think.
// 0x4e8194..0x4e81e5 (0x4e8180, G_RunFrame stage 1): the player's moved byte (+0x86b6), once a frame.
void World::updatePlayerMoved() {
    if (!player_) return;
    const Value pov = player_->obj->get("origin");
    const Vec3 po = pov.isVector() ? pov.asVector() : Vec3{0, 0, 0};
    const float dx = playerLastPos_[0] - po[0], dy = playerLastPos_[1] - po[1];
    playerMoved_ = !(dy * dy + dx * dx < 0.01f);
    playerLastPos_ = po;
}

void World::thinkActor(Entity& e) {
    {
        if (!e.isActor || e.obj->removed || e.ai.corpse) return;
        if (!e.ai.facingInit) initActorFacing(e); // lookforward (+0xe0) follows the look angles (actorfacing.cpp)
        e.ai.thoughtMs = timeMs_;
        e.ai.blockVel = e.velocity; // the block velocity of the previous physics step (+0x230, read by 0x505b80 / 0x505cb0)
        e.velocity = {0, 0, 0}; // set again by this frame's move (moveActor)
        actorThink(e);
        // The move frame 0x504450 (anim-mode step, turn, facing) runs from the thinks of the exposed, grenade, badplace, death,
        // pain, animcustom and negotiation states (0x4fe8d0, 0x520a3e, 0x548b60, 0x54b358, 0x54b8ab, 0x54d483), not from the
        // turret (0x54aba0) or animscripted (0x54b0a0) thinks.
        if (!e.ai.corpse) {
            const int st = e.ai.stack[size_t(e.ai.depth)];
            if (st != AiTurret && st != AiScripted) actorMoveFrame(e);
        }
        // 0x4ff0b5..0x4ff1b8: when the origin differs from the one stored at the previous think (sentient +0x10), the entity
        // is relinked and the move block runs the movement noise 0x5485a0 (alive actors, +0x25c) and the foliage sound
        // 0x548650; an actor that did not move runs neither (its noise sum is kept, not cleared).
        const Value ov = e.obj->get("origin");
        if (!e.ai.corpse && e.ai.prone.haveLast && ov.isVector() && ov.asVector() != e.ai.prone.lastOrigin) {
            actorMoveNoise(e);
            actorFoliageSound(e);
        }
        // Debug (IW2_FLOAT_LOG=1): an actor whose box has no ground within 16 units below it for 10 frames in a row (not in the
        // negotiation state) is printed once per second: number, classname, state, animscript, anim mode, z, ground distance.
        if (static const bool floatLog = std::getenv("IW2_FLOAT_LOG") != nullptr; floatLog && !e.ai.corpse && ov.isVector()) {
            const Vec3 o = ov.asVector();
            const TraceResult tr = collision_->trace(o, {o[0], o[1], o[2] - 256.0f}, {-15, -15, 0}, {15, 15, 72}, 0x820011u, e.number);
            const float gd = tr.startSolid ? 0.0f : tr.fraction * 256.0f;
            const int st = e.ai.stack[size_t(e.ai.depth)];
            e.ai.floatFrames = (gd > 16.0f && st != AiNegotiation) ? e.ai.floatFrames + 1 : 0;
            if (e.ai.floatFrames >= 10 && e.ai.floatFrames % 20 == 10) {
                ++stats.floatingActors;
                print("[float " + std::to_string(timeMs_) + "] #" + std::to_string(e.number) + " " + e.classname + " state " + std::to_string(st) +
                      " script " + e.animScript + " animmode " + std::to_string(e.ai.animMode) + " at " + std::to_string(int(o[0])) + " " + std::to_string(int(o[1])) + " " + std::to_string(o[2]) +
                      " ground " + std::to_string(gd) + (links_.count(e.number) ? " linked" : "") + (e.scripted ? " animscripted" : ""));
            }
        }
        if (!e.ai.corpse) blockFacingNodes(e);
        if (!e.ai.corpse) actorProneFrame(e); // 0x4ff1de: prone refit after a move or turn
        if (!e.ai.corpse) actorDelayedDeath(e); // 0x4ff215
        if (!e.ai.corpse && e.ai.alive) actorTouchTriggers(e); // 0x4ff260: alive actors only (+0x25c), not the dying
    }
}

// 0x4ff215: the delayed death of an actor spared by 0x4ff360, once neither holding state is on its stack: health + 1
// from nobody, hit location 2 (head), means of death 0, at the origin.
void World::actorDelayedDeath(Entity& e) {
    const auto end = e.ai.stack.begin() + e.ai.depth + 1;
    if (!e.ai.deathPending || !isAlive(e) || std::find(e.ai.stack.begin(), end, int(AiScripted)) != end ||
        std::find(e.ai.stack.begin(), end, int(AiNegotiation)) != end)
        return;
    damage(e, nullptr, e.obj->get("health").asInt() + 1, {0, 0, 0}, e.obj->get("origin").asVector(), "MOD_UNKNOWN", "head");
}

// Debug (IW2_AI_DEBUG): every 5 s a count of actors by state/substate, animscript (done: its thread ended) and path.
void World::debugActorCounts() {
    if (std::getenv("IW2_AI_DEBUG") && timeMs_ % 5000 == 0) {
        std::map<std::string, int> counts;
        for (const auto& ep : entities_) {
            const Entity& e = *ep;
            if (!e.isActor || e.obj->removed) continue;
            counts["st" + std::to_string(e.ai.stack[size_t(e.ai.depth)]) + "/" + std::to_string(e.ai.substate) + " " + e.animScript +
                   (e.animScriptThread && vm_.isThreadAlive(e.animScriptThread) ? "" : "(done)") + (e.ai.corpse ? " corpse" : "") +
                   (actorHasPath(e) ? " path" : "")]++;
        }
        std::string line = "AI " + std::to_string(timeMs_ / 1000) + "s:";
        for (const auto& [k, n] : counts) line += " [" + k + "]x" + std::to_string(n);
        print(line);
    }
}

// The actor's move along its path (0x504160 anim mode 1 → 0x505230, then 0x503ec0). The lookahead is updated
// (0x544ca0), then the actor moves along it by the frame distance scaled by how far the far direction turns away
// (dot^0.333, at least 0.6), no further than the lookahead point; the height follows the lookahead slope.
// Stop soon (0x503ec0): once the lookahead reached the end and the end is within a quarter second of travel
// (|velocity|² · 0.0625) the actor has 500 ms left (+0x704); when they are over the path is cleared.
// The frame distance is the horizontal length of this frame's anim delta (0x5041ad: 0x503e40 → 0x478550, current
// weights since the move script choices 0x53af20 / 0x53afe0 clear actor byte +0x220), so an actor whose move script has
// not set a moving animation yet stands still. Not modelled: 0x500d80 (the bumped entity +0x318, the lookahead shrink flag), the facing blend
// (+0x2150), the side offset (+0x73c) and the actor physics (0x501xxx) that clips the move.
void World::moveActor(Entity& e, float dt) {
    ActorPath& p = e.path;
    // A followed actor (+0x2148) skips the path walk (0x5041a3 -> 0x504228): 0x544ca0 only updates the lookahead, with the shrink
    // flag 0x500d80(bumped entity), the desired delta stays zero (0x504262..0x504268), the mode word is 1 and neither the facing
    // nor the stop-soon check 0x503ec0 run. The physics 0x501d00 then calls the yield step 0x501620 (anim mode 1 or 7), which
    // moves the actor out of the followed entity's way (yieldFollowed); it runs with or without a path.
    // The trail ring (+0x2150) is fed here (0x505520 when followed, 0x505230 otherwise) and read by the facing blend 0x505630.
    const bool followed = e.ai.followed != nullptr;
    const bool yieldNow = followed && e.ai.animMode == 1 && actorSlideEnabled() && e.ai.yieldMs != timeMs_;
    if (p.count <= 0 && !yieldNow) return;
    auto o = e.obj->get("origin").asVector();
    float dist = 0.0f;
    if (e.anim && !followed) {
        const AnimDelta d = e.anim->delta(e.ai.animDeltaGoalWeights);
        dist = std::sqrt(d.trans[0] * d.trans[0] + d.trans[1] * d.trans[1]);
    }
    const Vec3 before = o;
    if (p.count > 0) updatePathLook(e, o, followed && followShrink(e, e.ai.bumpedEnt), false);
    if (followed && p.count > 0) e.ai.trail.add(timeMs_, p.lookDir[0], p.lookDir[1]); // 0x505520 (0x504248)
    if (p.count <= 0 && !yieldNow) return;
    float step = 0.0f;
    if (p.count > 0) {
        float turn = p.farDir[1] * p.lookDir[1] + p.farDir[0] * p.lookDir[0];
        if (turn < 1e-6f) turn = 1e-6f;
        float f = std::pow(turn, 0.333f);
        if (f < 0.6f) f = 0.6f;
        step = followed ? 0.0f : f * dist;
        if (step > p.lookDist) step = p.lookDist;
        o[0] += p.lookDir[0] * step;
        o[1] += p.lookDir[1] * step;
        o[2] += p.lookDir[2] * step;
    }
    if (!followed && p.count > 0) {
        // 0x505230 facing direction F, written into the trail ring every walk frame (then 0x504f60 advances it): the
        // lookahead direction, or the far direction (+0x6d4), or their normalised blend by w = (dist * 20 - 95) / 95
        // (0x591e18, 0x592364, 0x592360) clamped to 0..1. The side offset branch (+0x73c) is dead (always 0).
        const float w = (dist * 20.0f - 95.0f) * 0.010526316f;
        std::array<float, 2> f2{p.lookDir[0], p.lookDir[1]};
        if (w > 0.0f) {
            if (!(w < 1.0f)) {
                f2 = p.farDir;
            } else {
                f2 = {w * p.farDir[0] + (1.0f - w) * p.lookDir[0], w * p.farDir[1] + (1.0f - w) * p.lookDir[1]};
                const float l = std::sqrt(f2[0] * f2[0] + f2[1] * f2[1]); // 0x421160
                if (l != 0.0f) f2 = {f2[0] / l, f2[1] / l};
            }
        }
        e.ai.trail.v[size_t(e.ai.trail.idx)] = f2;
        e.ai.trail.advance();
    }
    if (p.count > 0 && !followed) e.ai.walkedMs = timeMs_;
    if (step > 0.0f) {
        // The yaw is not written here: the facing selector (actorFacing, 0x505d80) and turn (0x504ca0) set it and desiredangle.
        const float yaw = std::atan2(p.lookDir[1], p.lookDir[0]) * 180.0f / float(M_PI);
        e.obj->set("$motionyaw", Value(yaw));
    }
    bool grounded = false;
    bool preMoveStop = false; // the slide branch ran 0x503ec0 before the move
    if (actorSlideEnabled()) {
        // The actor slide move (actorslide.cpp, exe 0x5487c0 and callees) instead of the ground snap below. Block set-up from
        // the exe: init 0x500cd0 gives mask 0x2820011 (+0x68), pass entity = the gentity number (+0x3c), ground entity 0x7fe,
        // step 50 ms, gravity zero until 0x501de0 copies the g_gravity dvar (0x1b15ee8, default 800) into +0x44 every frame;
        // the path step 0x504160 sets the mode word +0x40 to 1 (0x5041c7 / 0x504258) before 0x505230 fills the delta.
        // The trace box is the actor r.mins/r.maxs (+0xa8/+0xb4), written once at spawn (0x4fc709..0x4fc731: -15,-15,0 .. 15,15,72) and by no other actor code.
        ActorSlide pm;
        for (int a = 0; a < 3; ++a) {
            pm.origin[a] = before[a];
            pm.moveDelta[a] = o[a] - before[a];
        }
        pm.hitNormal[0] = e.ai.hitNormal[0]; // block +0x100 survives between moves
        pm.hitNormal[1] = e.ai.hitNormal[1];
        pm.dt = dt;
        pm.timeMs = int(dt * 1000.0f + 0.5f);
        pm.mode = 1;
        pm.gravity = gravity();
        pm.mask = e.ai.noPush ? 0x2820011u : 0x820011u; // actor +0x28c, see actorMoveNoise
        pm.groundEnt = uint16_t(e.ai.groundEnt);
        for (int a = 0; a < 3; ++a) pm.velocity[a] = e.ai.slideVel[a]; // the block velocity persists between frames (+0x230)
        const SlideTraceFn fn = [&](const float s[3], const float en[3]) {
            const TraceResult tr = collision_->trace({s[0], s[1], s[2]}, {en[0], en[1], en[2]}, {-15, -15, 0}, {15, 15, 72}, pm.mask, e.number);
            SlideTrace t;
            t.fraction = tr.fraction;
            for (int a = 0; a < 3; ++a) t.normal[a] = tr.normal[a];
            t.surface = tr.contents;
            t.surfFlags = tr.surfaceFlags;
            t.entity = tr.fraction < 1.0f || tr.startSolid ? uint16_t(tr.entity < 0 ? 0x7fe : tr.entity) : uint16_t(0x7ff);
            t.startSolid = tr.startSolid;
            t.allSolid = tr.allSolid;
            return t;
        };
        // 0x503ec0 runs inside the path step (after the delta 0x505230), before the physics: on the pre-move origin and the
        // block velocity of the previous frame (2D for stop soon, 3D for the trigger).
        if (!followed) {
            preMoveStop = true;
            const bool gate = e.ai.slideContact || e.ai.groundEnt != 0x7ff; // 0x503ed5: block +0x20 or ground entity != 0x7ff
            if (e.ai.stopSoonMs == 0 && (!gate || !(p.flags & 0x40))) {
                // 0x50414e: nothing (neither trigger nor stop soon)
            } else if (e.ai.stopSoonMs == 0 && p.traversal > 0) {
                // The trigger: the negotiation state is pushed and the move delta (+0x250) is replaced by (begin point - origin),
                // so this frame's move lands on the begin point (0x503fb0..0x503fda), not short of it.
                if (negotiationTrigger(e, before, true)) {
                    const Vec3& bp = p.pts[size_t(p.traversal)].pos;
                    for (int a = 0; a < 3; ++a) pm.moveDelta[a] = bp[size_t(a)] - before[a];
                }
            } else {
                // Stop soon (0x503fe5..0x50414b). vec = end point - origin (3D). Once the 2D distance is within v2D^2 * 0.0625
                // (and exactly 0 or flag 1) the timer is set to now + 500 ms; while it runs the delta is vec * k with
                // r = 50 / remaining ms and k = (2 - r) * r (divided by the contact normal z with a ground contact), and when it
                // has run out the path is cleared and the delta is vec.
                const PathPoint& end = p.pts[size_t(p.traversal)];
                const float vx = end.pos[0] - before[0], vy = end.pos[1] - before[1], vz = end.pos[2] - before[2];
                const float d2 = vx * vx + vy * vy;
                bool run = true;
                if (e.ai.stopSoonMs == 0) {
                    if (d2 != 0.0f && !(p.flags & 1)) run = false;
                    else if ((e.ai.slideVel[1] * e.ai.slideVel[1] + e.ai.slideVel[0] * e.ai.slideVel[0]) * 0.0625f < d2) run = false;
                    else e.ai.stopSoonMs = timeMs_ + 500;
                }
                if (run) {
                    const int64_t left = e.ai.stopSoonMs - timeMs_;
                    float k = 1.0f;
                    if (left <= 0) {
                        pathClearBudget(p, before);
                        p.count = p.planned = 0;
                        e.ai.detourMs = 0;
                    } else {
                        k = stopSoonScale(int(left), e.ai.slideContact ? e.ai.slideContactNz : 0.0f);
                    }
                    pm.moveDelta[0] = vx * k;
                    pm.moveDelta[1] = vy * k;
                    pm.moveDelta[2] = vz * k;
                }
            }
        }
        bool directMove = false;
        if (yieldNow) {
            e.ai.yieldMs = timeMs_;
            if (!yieldFollowed(e, pm, fn, before)) {
                for (int a = 0; a < 3; ++a) pm.origin[a] = before[a]; // 0x501620 returned 0: no move this frame
            }
        } else if (!followed && e.ai.animMode == 1 && e.ai.movemode != 0) { // 0x501e06: the path mover's dispatch
            // The path mover (0x501e48, 0x500de0 = pathMover): when it returns 0 the actor is moved by its raw delta from the
            // entity origin, without collision (0x501eb6). A successful move ends the step unless the lookahead is steep
            // and the block did not lift the actor (pathSteepUnlifted), or the sentient's node query (0x515040, 192) finds
            // nothing even after a re-query; those take the direct move too.
            if (!pathMover(e, pm, fn, before)) {
                directMove = true;
            } else if (pathSteepUnlifted(p.lookDir[2], pm.moveDelta[2], pm.origin[2], before[2])) {
                directMove = true;
            } else if (e.nodeUnreachable) {
                e.nodeCached = false;
                sentientNode(e);
                directMove = e.nodeUnreachable;
            }
            if (directMove) {
                for (int a = 0; a < 3; ++a) pm.origin[a] = before[a] + pm.moveDelta[a];
                pm.velocity[2] = 0.0f; // +0x238
                p.avoidEnt = 0x7ff;    // +0x6ba
                p.budget = pathDirectBudget(p.budget);
            }
        } else if (!moveBlock(pm, fn)) {
            stuckRecovery(e, pm, before, fn); // movemode stop with a path: the plain block move 0x501f22 and its nudge
        }
        for (int a = 0; a < 3; ++a) o[a] = pm.origin[a];
        for (int a = 0; a < 3; ++a) e.ai.slideVel[a] = pm.velocity[a]; // written back in place (block +0xc)
        e.ai.groundEnt = pm.groundEnt;
        e.ai.slideContact = pm.contact;
        e.ai.slideContactNz = pm.contactNormalZ;
        grounded = pm.groundEnt != 0x7ff;
        linkBumpedActor(e, pm.hitEnt);
        if (static const char* sl = std::getenv("IW2_SLIDE_LOG"); sl && (std::atoi(sl) == e.number || std::atoi(sl) < 0)) {
            std::fprintf(stderr, "[slide %lld] #%d delta (%.1f %.1f %.1f) from (%.1f %.1f %.1f) to (%.1f %.1f %.1f) hitEnt %d blocked %d groundEnt %d hitN (%.2f %.2f) yield %d direct %d\n",
                         (long long)timeMs_, e.number, double(pm.moveDelta[0]), double(pm.moveDelta[1]), double(pm.moveDelta[2]), double(before[0]),
                         double(before[1]), double(before[2]), double(pm.origin[0]), double(pm.origin[1]), double(pm.origin[2]), int(pm.hitEnt),
                         int(pm.blocked), int(pm.groundEnt), double(pm.hitNormal[0]), double(pm.hitNormal[1]), int(yieldNow), int(directMove));
            const SlideTrace st0 = fn(pm.origin, pm.origin);
            const SlideTrace st1 = fn(pm.origin, std::array<float, 3>{pm.origin[0] + pm.moveDelta[0], pm.origin[1] + pm.moveDelta[1], pm.origin[2] + pm.moveDelta[2]}.data());
            std::fprintf(stderr, "[slide probe] at origin: startSolid %d allSolid %d ent %d contents %x; along delta: frac %.3f ent %d startSolid %d n (%.2f %.2f %.2f)\n",
                         int(st0.startSolid), int(st0.allSolid), int(st0.entity), unsigned(st0.surface), double(st1.fraction), int(st1.entity),
                         int(st1.startSolid), double(st1.normal[0]), double(st1.normal[1]), double(st1.normal[2]));
        }
        e.ai.hitNormal[0] = pm.hitNormal[0];
        e.ai.hitNormal[1] = pm.hitNormal[1];
        e.ai.deflected = pm.blocked;
        // groundtype (actor +0x24c = move block +0x28, the surface type of the ground probe); getter 0x5367b0: 0 is undefined,
        // 1..22 the surface table 0x5a0344 (the pmove names), anything else "default".
        e.obj->set("groundtype", pm.surfaceType == 0 ? Value() : Value(std::string(surfaceAliasName(pm.surfaceType >= 23 ? 0 : pm.surfaceType))));
    } else {
        // Stand on the ground: the actor clip mask (0x2820011, without the player-only clip 0x10000 that stands in front of the moscow weapons table and made the commissar rise onto the node height).
        const TraceResult tr = collision_->trace({o[0], o[1], o[2] + 18.0f}, {o[0], o[1], o[2] - 64.0f}, {-15, -15, 0}, {15, 15, 70}, Contents::ActorClipMask);
        grounded = !tr.startSolid && tr.fraction < 1.0f;
        if (grounded) o[2] = tr.endPos[2];
    }
    e.obj->set("origin", Value(o));
    e.velocity = {(o[0] - before[0]) / dt, (o[1] - before[1]) / dt, (o[2] - before[2]) / dt};
    // 0x503ec0: the negotiation branch (stop soon unset, on the ground, flag 0x40, a traversal point): within the squared
    // distance |velocity|^2 * 0.005 + 1e-6 (2D) of the begin point the negotiation state is pushed.
    if (followed || preMoveStop) return; // 0x503ec0 is part of the path walk (the slide branch ran it before the move)
    if (e.ai.stopSoonMs == 0) {
        if (!grounded || !(p.flags & 0x40)) return; // 0x503ee..0x503ef5: not on the ground or no flag 0x40
        if (p.traversal > 0) return; // the trigger ran before the move (above)
    }
    const PathPoint& end = p.pts[size_t(p.traversal)];
    const float ex = end.pos[0] - o[0], ey = end.pos[1] - o[1];
    if (e.ai.stopSoonMs == 0) {
        const float d2 = ex * ex + ey * ey;
        if (d2 != 0.0f && !(p.flags & 1)) return;
        if ((e.velocity[1] * e.velocity[1] + e.velocity[0] * e.velocity[0]) * 0.0625f < d2) return;
        e.ai.stopSoonMs = timeMs_ + 500;
    }
    if (e.ai.stopSoonMs - timeMs_ <= 0) {
        pathClearBudget(p, o);
        p.count = p.planned = 0;
        e.ai.detourMs = 0;
    }
}

// The actor physics for a movement kind other than 1 (block mode +0x40 = actor +0x264: anim mode 4 -> 2, 5 -> 3, 6 -> 4): the
// delta (actor +0x250, already turned by the yaw +0x124 in 0x501d00) goes through the same actor slide block as the path
// step (moveBlock: kind 3 adds the delta without collision, kind 4 slides in 3D, kind 2 is the ground-bound step).
void World::moveActorKind(Entity& e, int kind, const Vec3& delta, float dt) {
    const Vec3 before = e.obj->get("origin").asVector();
    ActorSlide pm;
    for (int a = 0; a < 3; ++a) {
        pm.origin[a] = before[a];
        pm.moveDelta[a] = delta[size_t(a)];
        pm.velocity[a] = e.ai.slideVel[a]; // block +0xc = actor +0x230 (in place, see slideVel)
    }
    pm.hitNormal[0] = e.ai.hitNormal[0];
    pm.hitNormal[1] = e.ai.hitNormal[1];
    pm.dt = dt;
    pm.timeMs = int(dt * 1000.0f + 0.5f);
    pm.mode = kind;
    pm.gravity = gravity();
    pm.mask = e.ai.noPush ? 0x2820011u : 0x820011u;
    pm.groundEnt = uint16_t(e.ai.groundEnt);
    const SlideTraceFn fn = [&](const float s[3], const float en[3]) {
        const TraceResult tr = collision_->trace({s[0], s[1], s[2]}, {en[0], en[1], en[2]}, {-15, -15, 0}, {15, 15, 72}, pm.mask, e.number);
        SlideTrace t;
        t.fraction = tr.fraction;
        for (int a = 0; a < 3; ++a) t.normal[a] = tr.normal[a];
        t.surface = tr.contents;
        t.surfFlags = tr.surfaceFlags;
        t.entity = tr.fraction < 1.0f || tr.startSolid ? uint16_t(tr.entity < 0 ? 0x7fe : tr.entity) : uint16_t(0x7ff);
        t.startSolid = tr.startSolid;
        t.allSolid = tr.allSolid;
        return t;
    };
    if (!moveBlock(pm, fn)) stuckRecovery(e, pm, before, fn);
    const Vec3 o{pm.origin[0], pm.origin[1], pm.origin[2]};
    e.obj->set("origin", Value(o));
    for (int a = 0; a < 3; ++a) e.ai.slideVel[a] = pm.velocity[a];
    e.ai.groundEnt = pm.groundEnt;
    e.ai.slideContact = pm.contact;
    e.ai.slideContactNz = pm.contactNormalZ;
    e.velocity = {(o[0] - before[0]) / dt, (o[1] - before[1]) / dt, (o[2] - before[2]) / dt};
    linkBumpedActor(e, pm.hitEnt);
    e.ai.hitNormal[0] = pm.hitNormal[0];
    e.ai.hitNormal[1] = pm.hitNormal[1];
    e.ai.deflected = pm.blocked;
}

// 0x501d00 after the move block (0x5487c0) returned 0 (the step could not be placed): the block's origin is dropped for
// the entity origin and nudged vertically towards the nearest path node (0x516950: radius 384, height 128, at most 64,
// any type; the nearest by 3D distance², the last on a tie). With dz = node z - origin z (0x592010 = 8, 0x591e00 = 0,
// 0x592390 = -18): dz > 8 gives +8, 0 < dz <= 8 gives dz, dz < -18 gives -8, otherwise 0. The block's vertical velocity (0x238) is cleared; with no node
// found the block's own (partially moved) origin stays.
void World::stuckRecovery(Entity& e, ActorSlide& pm, const Vec3& before, const SlideTraceFn& fn) {
    pm.velocity[2] = 0.0f; // 0x238
    const auto near = nodesInRange(before, 384.0f, 128.0f, 64, 0xffffffffu);
    int best = -1;
    float bestD = 3.4028235e38f;
    for (const auto& [i, d2] : near) {
        const Vec3 p = nodes_[size_t(i)].obj->get("origin").asVector();
        const float dz = p[2] - before[2];
        const float d = d2 + dz * dz;
        if (nearestReplaces(bestD, d)) { bestD = d; best = i; }
    }
    if (std::getenv("IW2_SLIDE_LOG")) {
        std::fprintf(stderr, "[stuck] #%d near %zu best %d", e.number, near.size(), best);
        if (best >= 0) { const Vec3 bp = nodes_[size_t(best)].obj->get("origin").asVector(); std::fprintf(stderr, " at (%.1f %.1f %.1f)", double(bp[0]), double(bp[1]), double(bp[2])); }
        std::fprintf(stderr, "\n");
        if (std::getenv("IW2_SLIDE_NODES"))
            for (const auto& [i, d2] : near) {
                const Vec bp = nodes_[size_t(i)].obj->get("origin").asVector();
                std::fprintf(stderr, "   node %d type %d at (%.1f %.1f %.1f) d2D %.0f\n", i, nodes_[size_t(i)].typeNum, double(bp[0]), double(bp[1]), double(bp[2]), double(d2));
            }
    }
    if (best < 0) return; // no node: the block's partially moved origin stays
    for (int a = 0; a < 3; ++a) pm.origin[a] = before[a];
    const float dz = nodes_[size_t(best)].obj->get("origin").asVector()[2] - before[2];
    pm.origin[2] = before[2] + stuckNudge(dz);
    (void)fn;
}

bool World::negotiationTrigger(Entity& e, const Vec3& o, bool grounded) {
    ActorPath& p = e.path;
    if (!grounded) return false;
    const PathPoint& b = p.pts[size_t(p.traversal)];
    const float dx = b.pos[0] - o[0], dy = b.pos[1] - o[1];
    const float v2 = e.ai.slideVel[0] * e.ai.slideVel[0] + e.ai.slideVel[1] * e.ai.slideVel[1] + e.ai.slideVel[2] * e.ai.slideVel[2];
    if (!negotiationInRange(dx * dx + dy * dy, v2)) return false;
    if (!aiPushState(e, AiNegotiation)) return false;
    if (b.node >= 0) {
        const Value k = nodes_[size_t(b.node)].obj->get("animscript");
        e.ai.negotiationScript = k.isString() ? k.asString() : std::string(); // 0x543760
    }
    return true;
}

void World::useAnimTree(Entity& e, const std::string& tree) {
    const AnimTree* t = animLib_.tree(tree);
    if (!t) throw std::runtime_error("unknown animtree " + tree);
    if (e.animTree == t->name() && e.anim) return;
    e.animTree = t->name();
    e.anim = std::make_unique<AnimState>(*t, animLib_);
}

// setanim and friends (signatures as documented in the shipped animscripts, e.g.
// "setflaggedanimknoballrestart(notifyName, anim, rootAnim, goalWeight, goalTime, rate)"). Defaults are inferred.
// 0x4f5d10 and the inlined copies after the setanim family (0x4f6613 ... 0x4f74fd) and the animscripted start (0x53b86d): unless the
// entity has the no-physics flag (+0x128 & 0x1000) and has a model anim table entry, 0x478220(tree, 1, 0.05) steps the time up to the
// next notetrack at once. It steps from the nodes' old time, so it repeats the frame's step and fires the notetracks of the first
// 50 ms now. Notifies are queued (VM_Notify), the woken threads run later in the frame.
void World::postSetAnimUpdate(Entity& e) {
    if (!e.anim || (e.isActor && e.ai.noPhysicsFlag)) return;
    ObjectPtr obj = e.obj;
    e.anim->updateTruncated(0.05f, true, [this, obj](const std::string& notifyName, const std::string& note) { vm_.notify(obj, notifyName, {Value(note)}); });
}

void World::registerAnimBuiltins() {
    auto node = [this](CallContext& c, const Value& v) -> std::pair<Entity*, int> {
        Entity* e = entityOf(c.self);
        if (!e || !e->anim) throw std::runtime_error("entity has no animtree");
        if (!std::holds_alternative<script::AnimRef>(v.v)) throw std::runtime_error("expected an animation, got " + v.typeName());
        const int n = e->anim->tree().find(std::get<script::AnimRef>(v.v).name);
        if (n < 0) throw std::runtime_error("animation " + std::get<script::AnimRef>(v.v).name + " is not in animtree " + e->animTree);
        return {e, n};
    };
    struct Variant { const char* name; bool flagged, knob, knobAll, restart; };
    static const Variant variants[] = {
        {"setanim", false, false, false, false}, {"setanimrestart", false, false, false, true},
        {"setanimknob", false, true, false, false}, {"setanimknobrestart", false, true, false, true},
        {"setanimknoball", false, true, true, false}, {"setanimknoballrestart", false, true, true, true},
        {"setflaggedanim", true, false, false, false}, {"setflaggedanimrestart", true, false, false, true},
        {"setflaggedanimknob", true, true, false, false}, {"setflaggedanimknobrestart", true, true, false, true},
        {"setflaggedanimknoball", true, true, true, false}, {"setflaggedanimknoballrestart", true, true, true, true},
    };
    for (const Variant& var : variants) {
        vm_.registerBuiltin(var.name, [this, node, var](CallContext& c) {
            size_t i = 0;
            AnimState::SetArgs a;
            if (var.flagged) a.notify = c.arg(i++).toString();
            auto [e, n] = node(c, c.arg(i++));
            if (var.knobAll) {
                a.knobAllRoot = node(c, c.arg(i++)).second;
            }
            a.knob = var.knob;
            a.restart = var.restart;
            if (c.arg(i).isDefined()) a.weight = c.arg(i).asFloat();
            ++i;
            if (c.arg(i).isDefined()) a.blendTime = c.arg(i).asFloat();
            ++i;
            if (c.arg(i).isDefined()) a.rate = c.arg(i).asFloat();
            e->anim->set(n, a);
            postSetAnimUpdate(*e);
            return Value();
        });
    }
    vm_.registerBuiltin("clearanim", [node](CallContext& c) {
        auto [e, n] = node(c, c.arg(0));
        e->anim->clear(n, c.arg(1).isDefined() ? c.arg(1).asFloat() : 0.2f);
        return Value();
    });
    vm_.registerBuiltin("getanimtime", [node](CallContext& c) {
        auto [e, n] = node(c, c.arg(0));
        return Value(e->anim->time(n));
    });
    vm_.registerBuiltin("getanimlength", [this](CallContext& c) {
        if (!std::holds_alternative<script::AnimRef>(c.arg(0).v)) throw std::runtime_error("getanimlength needs an animation");
        const assets::XAnim* a = animLib_.anim(std::get<script::AnimRef>(c.arg(0).v).name);
        return Value(a ? a->length() : 0.0f);
    });
    vm_.registerBuiltin("animhasnotetrack", [this](CallContext& c) {
        if (!std::holds_alternative<script::AnimRef>(c.arg(0).v)) throw std::runtime_error("animhasnotetrack needs an animation");
        const assets::XAnim* a = animLib_.anim(std::get<script::AnimRef>(c.arg(0).v).name);
        const std::string note = lower(c.arg(1).toString());
        if (a)
            for (const auto& n : a->notes)
                if (lower(n.name) == note) return Value(true);
        return Value(false);
    });
}

int World::spawnAllActors() {
    actorPoolUnlimited_ = true;
    std::vector<Entity*> spawners;
    for (const auto& e : entities_)
        if (e->isSpawner && !e->obj->removed) spawners.push_back(e.get());
    int n = 0;
    for (Entity* sp : spawners) n += spawnActor(*sp) != nullptr;
    return n;
}

void World::setPlayerOrigin(const Vec3& origin, const Vec3& angles) {
    if (!player_) return;
    player_->obj->set("origin", Value(origin));
    // A multiplayer gunner faces as his turret pose does (docs/spec/mp-players.md "The gunner's place"): the turret think set them.
    if (!(mp_ && playerOnTurret())) player_->obj->set("angles", Value(angles));
    // A listen host's own move is linked at once too: the network clients' commands of the frame trace against it.
    if (mp_ && !mpRemote_ && mp_->localClient >= 0) mpLinkClient(mp_->localClient);
}

// getorigin (0x4ee250): an entity with the brush-model flag (ent +0xa1, set by SV_SetBrushModel 0x447808, read by SV_LinkEntity 0x44b2d0)
// answers the centre of its linked world box (absmin +0xc4 / absmax +0xd0, each half-summed); every other entity its currentOrigin (+0xdc).
// A brush model's box is its model bounds moved by the origin (rotated ones: brushLinkBounds), so a trigger or script_brushmodel without
// an "origin" key answers its centre, not (0, 0, 0).
Value World::scriptGetOrigin(const ObjectPtr& o) const {
    const Value ov = o->get("origin");
    const Value m = o->get("model");
    Vec3 mn, mx;
    if (!m.isString() || !submodelBounds(m.asString(), mn, mx)) return ov;
    const Vec3 org = ov.isVector() ? ov.asVector() : Vec3{0, 0, 0};
    const Value av = o->get("angles");
    brushLinkBounds(av.isVector() ? av.asVector() : Vec3{0, 0, 0}, mn, mx);
    return Value(Vec3{org[0] + (mn[0] + mx[0]) * 0.5f, org[1] + (mn[1] + mx[1]) * 0.5f, org[2] + (mn[2] + mx[2]) * 0.5f});
}

// The client plays an entity's loop sound (0x4aaf90) at its lerped origin (cent +0x148); for a brush model (entity state solid 0xffffff,
// cent +0x120) it adds the centre of the submodel's own bounds (table 0xf584a0, filled per inline model at 0x4a2b15 as mins + (maxs - mins)
// / 2), not turned by the entity's angles. So an origin-less brush model's loop plays at its box centre.
std::optional<Vec3> World::loopSoundOrigin(const ObjectPtr& o) const {
    const Value ov = o->get("origin");
    if (!ov.isVector()) return std::nullopt;
    Vec3 p = ov.asVector();
    const Value m = o->get("model");
    Vec3 mn, mx;
    if (m.isString() && submodelBounds(m.asString(), mn, mx))
        for (size_t i = 0; i < 3; ++i) p[i] += mn[i] + (mx[i] - mn[i]) * 0.5f;
    return p;
}

bool World::submodelBounds(const std::string& model, Vec3& mins, Vec3& maxs) const {
    if (model.size() < 2 || model[0] != '*') return false;
    const int i = std::atoi(model.c_str() + 1);
    if (i <= 0 || size_t(i) >= submodels_.size()) return false;
    mins = submodels_[size_t(i)].first;
    maxs = submodels_[size_t(i)].second;
    return true;
}

// SV_EntityContact (0x447830): does the box absmin..absmax touch trigger `e`? trigger_radius (shape flags 0x11 at
// ent+0xa2, spawn 0x528ee0: mins (-radius, -radius, 0), maxs (radius, radius, height)) is a vertical cylinder: the
// box must reach above the base and below the top, and the box centre must lie within radius + half the box width
// (x) of the axis. Brush triggers: a zero-length trace of the box against the brush model at the entity's origin and
// angles (CM_TransformedBoxTrace 0x417c20, mask -1) that starts solid.
// trigger_disk (flag 0x20, spawn 0x529070, "radius" only): touches when the centre distance is at least radius + half
// width (triggerDiskContact); only AI-only disks (spawnflags 8) exist in the SP maps.
bool World::triggerContact(Entity& e, const Vec3& absmin, const Vec3& absmax) {
    const Value ov = e.obj->get("origin");
    const Vec3 o = ov.isVector() ? ov.asVector() : Vec3{0, 0, 0};
    if (e.classname == "trigger_radius") {
        const float r = e.obj->get("radius").isNumber() ? e.obj->get("radius").asFloat() : 0.0f;
        const float h = e.obj->get("height").isNumber() ? e.obj->get("height").asFloat() : 0.0f;
        if (!(absmax[2] > o[2]) || !(o[2] + h > absmin[2])) return false;
        const float cx = (absmin[0] + absmax[0]) * 0.5f, cy = (absmin[1] + absmax[1]) * 0.5f;
        const float rr = absmax[0] - cx + r, dx = cx - o[0], dy = cy - o[1];
        return dx * dx + dy * dy < rr * rr;
    }
    if (e.classname == "trigger_disk") {
        const float r = e.obj->get("radius").isNumber() ? e.obj->get("radius").asFloat() : 0.0f;
        return triggerDiskContact(absmin[0], absmax[0], absmin[1], absmax[1], o[0], o[1], r);
    }
    const Value m = e.obj->get("model");
    if (!m.isString() || m.asString().size() < 2 || m.asString()[0] != '*') return false;
    const int model = std::atoi(m.asString().c_str() + 1);
    const Value av = e.obj->get("angles");
    const Vec3 a = av.isVector() ? av.asVector() : Vec3{0, 0, 0};
    return collision_->traceModel(model, o, a, {0, 0, 0}, {0, 0, 0}, absmin, absmax, 0xffffffffu).startSolid;
}

// G_TouchTriggers for the player (0x4e7320): the entities in the player's area whose contents match the client mask
// 0x40000000 are tested with SV_EntityContact (0x447830) against the player's absolute box, and their touch function
// runs. Trigger contents (0x528dc0): 0x40000000 unless spawnflags & 8, so those triggers never fire for the player.
// Inferred: every server frame while touching; trigger_once is removed after it fires. Player box: (-15,-15,0) to
// (15,15,r.maxs[2]) around the origin; ClientThink copies the pmove box into r.mins / r.maxs (0x4e7d68..0x4e7da2), so the
// height follows the stance (playerBoxHeight). G_RunFrame runs this in its first stage (0x4da9aa -> 0x4e8180 ->
// 0x4e829b, for a player with pm_type < 4 and neither noclip (client +0x8628) nor ufo (+0x862c, toggled by 0x4ea170 /
// 0x4ea220, World::cheatNoclip / cheatUfo); the
// "trigger" notifies it queues (0x528cb0) are delivered in the third stage (0x4dab00), before the animation step.
bool World::cheatToggle(bool& flag, const char* on, const char* off) {
    const auto print = [this](const char* key) { clientCommands_.push_back({"print", key}); }; // `print "%s"` (0x584038)
    const auto cv = cvars.find("sv_cheats");
    if (cv == cvars.end() || cv->second.empty() || std::atoi(cv->second.c_str()) == 0) {
        print("GAME_CHEATSNOTENABLED"); // 0x58413c
        return false;
    }
    const Value h = player_ ? player_->obj->get("health") : Value();
    if (!player_ || !h.isNumber() || h.asInt() <= 0) {
        print("GAME_MUSTBEALIVECOMMAND"); // 0x58411c
        return false;
    }
    flag = !flag;
    if (const char* msg = flag ? on : off) print(msg);
    return true;
}

bool World::playerFlag(const char* key) const { return player_ && player_->obj->get(key).truthy(); }

// god / demigod / notarget (0x4e9f90 / 0x4ea030 / 0x4ea0d0) flip a bit of the player entity's flags (+0x128) and print the
// state they leave: the toggle reads the flag itself, so a restored game or a script that set it cannot desynchronise it.
bool World::cheatToggleFlag(const char* key, const char* on, const char* off) {
    bool flag = playerFlag(key);
    const bool t = cheatToggle(flag, on, off);
    if (t && player_) player_->obj->set(key, Value(flag));
    return t;
}

bool World::cheatGod() { return cheatToggleFlag("$godmode", "GAME_GODMODE_ON", "GAME_GODMODE_OFF"); }
bool World::cheatDemigod() { return cheatToggleFlag("$demigod", "GAME_DEMI_GODMODE_ON", "GAME_DEMI_GODMODE_OFF"); }

// openiw2: the god cycle key (F10 by default, command iw2_godmode) steps god on -> demigod on -> off. It runs the cheat gate
// of the god command (sv_cheats, alive) and prints one message per step: GAME_GODMODE_ON, GAME_DEMI_GODMODE_ON, then
// GAME_GODMODE_OFF when the player can die again.
bool World::cheatGodCycle() {
    bool probe = false;
    if (!cheatToggle(probe, nullptr, nullptr) || !player_) return false; // the gate prints its own refusal
    const auto print = [this](const char* key) { clientCommands_.push_back({"print", key}); };
    if (playerFlag("$godmode")) {
        player_->obj->set("$godmode", Value(false));
        player_->obj->set("$demigod", Value(true));
        print("GAME_DEMI_GODMODE_ON");
    } else if (playerFlag("$demigod")) {
        player_->obj->set("$demigod", Value(false));
        print("GAME_GODMODE_OFF");
    } else {
        player_->obj->set("$godmode", Value(true));
        print("GAME_GODMODE_ON");
    }
    return true;
}
bool World::cheatNotarget() { return cheatToggleFlag("$notarget", "GAME_NOTARGETON", "GAME_NOTARGETOFF"); }

int World::playerPmType() const {
    const Value h = player_ ? player_->obj->get("health") : Value();
    return pmClientType(noclip_, ufo_, h.isNumber() ? h.asInt() : 1, playerHasLinkParent());
}

void World::runTriggers() {
    if (!player_ || noclip_ || ufo_ || playerPmType() >= 4) return;
    const Value po = player_->obj->get("origin");
    if (!po.isVector()) return;
    const Vec3 p = po.asVector();
    const Vec3 pmin{p[0] - 15, p[1] - 15, p[2]}, pmax{p[0] + 15, p[1] + 15, p[2] + playerBoxHeight()};
    std::vector<Entity*> fired;
    for (const auto& e : entities_) {
        if (e->obj->removed || e->isSpawner || !startsWith(e->classname, "trigger_")) continue;
        if (e->classname == "trigger_damage" || e->classname == "trigger_lookat" || e->classname == "trigger_use" ||
            e->classname == "trigger_use_touch" || e->classname == "trigger_disk")
            continue;
        if (e->obj->get("$disabled").truthy()) continue;
        const Value sf = e->obj->get("spawnflags");
        // trigger_hurt (spawn 0x5292a0) sets its contents to 0x405c0008 itself, so spawnflags 8 does not exclude it.
        if (e->classname == "trigger_hurt") {
            if (e->obj->get("$hurtOff").truthy() || !triggerContact(*e, pmin, pmax)) continue;
            // Touch function 0x5291d0: the next hit is due at ent+0x15c (spawnflags 0x10: +1000 ms, else +50 ms);
            // G_Damage(other, self, self, no direction, no point, dmg, flags (spawnflags 8) << 2, MOD_TRIGGER_HURT); then
            // spawnflags 0x20 switches it off (handler 6). Spawnflags 2 skips actors (the player is not one).
            // The damage flag 0x20 has no reader: G_Damage and the vehicle filter 0x5122f0 test only bits 2 and 8, and the flags go no further.
            const int flags = sf.isNumber() ? sf.asInt() : 0;
            const Value nt = e->obj->get("$hurtNext");
            if (nt.isNumber() && nt.asInt() > timeMs_) continue;
            e->obj->set("$hurtNext", Value(int32_t(timeMs_ + ((flags & 0x10) ? 1000 : 50))));
            vm_.notify(e->obj, "trigger", {Value(player_->obj)}); // the touch record 0x528cb0
            const Value dv = e->obj->get("dmg");
            damage(*player_, e.get(), dv.isNumber() ? dv.asInt() : 5, Vec3{0, 0, 0}, Vec3{0, 0, 0}, "MOD_TRIGGER_HURT");
            if (flags & 0x20) e->obj->set("$hurtOff", Value(true));
            continue;
        }
        if (sf.isNumber() && (sf.asInt() & 8)) continue;
        if (triggerContact(*e, pmin, pmax)) fired.push_back(e.get());
    }
    for (Entity* e : fired) {
        if (e->obj->removed) continue;
        if (e->classname == "trigger_friendlychain") touchFriendlyChain(*e, *player_); // touch 0x529140
        vm_.notify(e->obj, "trigger", {Value(player_->obj)});
        if (e->classname == "trigger_once") freeEntity(*e);
    }
}

void World::registerBuiltins() {
    auto findEntities = [this](const Value& value, const Value& key) {
        if (!key.isDefined()) throw std::runtime_error("getent/getentarray need a key");
        const std::string k = lower(key.toString());
        std::vector<ObjectPtr> out;
        for (const auto& e : entities_)
            if (!e->obj->removed && e->obj->get(k) == value) out.push_back(e->obj); // spawners included
        return out;
    };
    vm_.registerBuiltin("getent", [findEntities](CallContext& c) -> Value {
        auto r = findEntities(c.arg(0), c.arg(1));
        if (r.size() > 1) throw std::runtime_error("getent used with more than one entity matching " + c.arg(0).toString());
        return r.empty() ? Value() : Value(r[0]);
    });
    vm_.registerBuiltin("getentarray", [this, findEntities](CallContext& c) {
        if (c.argc() == 0) { // getentarray() lists every entity (maps/mp/gametypes/_gameobjects.gsc:3)
            std::vector<ObjectPtr> all;
            for (const auto& e : entities_)
                if (!e->obj->removed) all.push_back(e->obj);
            return Value(toArray(all));
        }
        if (!c.arg(0).isDefined()) throw std::runtime_error("getentarray without arguments is not supported");
        return Value(toArray(findEntities(c.arg(0), c.arg(1))));
    });

    auto findNodes = [this](const Value& value, const Value& key) {
        const std::string k = lower(key.toString());
        std::vector<ObjectPtr> out;
        for (const auto& n : nodes_)
            if (n.obj->get(k) == value) out.push_back(n.obj);
        return out;
    };
    vm_.registerBuiltin("getnode", [findNodes](CallContext& c) -> Value {
        auto r = findNodes(c.arg(0), c.arg(1));
        if (r.size() > 1) throw std::runtime_error("getnode used with more than one node matching " + c.arg(0).toString());
        return r.empty() ? Value() : Value(r[0]);
    });
    vm_.registerBuiltin("getnodearray", [findNodes](CallContext& c) { return Value(toArray(findNodes(c.arg(0), c.arg(1)))); });
    vm_.registerBuiltin("getallnodes", [this](CallContext&) {
        std::vector<ObjectPtr> all;
        for (const auto& n : nodes_) all.push_back(n.obj);
        return Value(toArray(all));
    });
    auto findVehicleNodes = [this](const Value& value, const Value& key) {
        const std::string k = lower(key.toString());
        std::vector<ObjectPtr> out;
        for (const auto& n : vehicleNodes_)
            if (n->get(k) == value) out.push_back(n);
        return out;
    };
    vm_.registerBuiltin("getvehiclenode", [findVehicleNodes](CallContext& c) -> Value {
        auto r = findVehicleNodes(c.arg(0), c.arg(1));
        return r.empty() ? Value() : Value(r[0]);
    });
    vm_.registerBuiltin("getvehiclenodearray", [findVehicleNodes](CallContext& c) { return Value(toArray(findVehicleNodes(c.arg(0), c.arg(1)))); });
    vm_.registerBuiltin("getallvehiclenodes", [this](CallContext&) { return Value(toArray(vehicleNodes_)); });

    vm_.registerBuiltin("getspawnerarray", [this](CallContext&) {
        std::vector<ObjectPtr> out;
        for (const auto& e : entities_)
            if (e->isSpawner && !e->obj->removed) out.push_back(e->obj);
        return Value(toArray(out));
    });
    vm_.registerBuiltin("getspawnerteamarray", [this](CallContext& c) {
        const std::string team = c.arg(0).toString();
        const char* prefix = team == "axis" ? "actor_axis_" : team == "allies" ? "actor_ally_" : "actor_neutral_";
        std::vector<ObjectPtr> out;
        for (const auto& e : entities_) {
            if (!e->isSpawner || e->obj->removed) continue;
            // The spawner's team (entity +0x154) is set by the aitype spawner() through setspawnerteam; every shipped
            // aitype sets the team its class name names, which is the fallback while spawner() is not run (call site: docs/spec/ai.md, G_InitGame 0x4da4fa -> 0x4fdf30).
            const Value st = e->obj->get("$spawnerteam");
            if (st.isDefined() ? st.toString() == team : startsWith(e->classname, prefix)) out.push_back(e->obj);
        }
        return Value(toArray(out));
    });
    // setspawnerteam (0x4f8750): only for an actor spawner ("setspawnerteam can only be applied to AI spawners",
    // 0x585324); "axis" -> entity+0x154 = 1, "allies" -> 2, "neutral" -> 3, else "unknown team '%s', should be axis,
    // allies, or neutral" (0x5852ec).
    vm_.registerBuiltin("setspawnerteam", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isSpawner) throw std::runtime_error("setspawnerteam can only be applied to AI spawners");
        const std::string t = c.arg(0).toString();
        if (t != "axis" && t != "allies" && t != "neutral")
            throw std::runtime_error("unknown team '" + t + "', should be axis, allies, or neutral");
        e->obj->set("$spawnerteam", Value(t));
        return Value();
    });
    // getaiarray(team) (0x4ec9f0) lists actors whose actor +0x25c is set; the die callback (0x4ff530) clears it, so
    // dead actors are left out.
    vm_.registerBuiltin("getaiarray", [this](CallContext& c) {
        std::vector<ObjectPtr> out;
        for (const auto& e : entities_)
            if (!e->obj->removed && e->obj->kind == "actor" && isAlive(*e) && (!c.arg(0).isDefined() || e->obj->get("team") == c.arg(0)))
                out.push_back(e->obj);
        return Value(toArray(out));
    });

    // 0x4f4450: stores GetInt(0) at 0x1c61050; the per-frame actor pass (0x4db31f) then marks allies with drawoncompass.
    vm_.registerBuiltin("drawcompassfriendlies", [this](CallContext& c) {
        drawCompassFriendlies_ = c.arg(0).isDefined() && c.arg(0).truthy();
        return Value();
    });

    // 0x4edff0 / 0x4ee120: a spawner spawns at most once per level time (+0x158 >= level.time returns undefined; set to
    // level.time after a successful spawn, 0x4ee0f2), and the one optional argument (0x46e760, only with exactly one
    // parameter) becomes the new actor's targetname (0x53233c, set on the copy before the actor starts).
    auto doSpawn = [this](CallContext& c, bool force) -> Value {
        Entity* sp = entityOf(c.self);
        if (!sp || !sp->isSpawner) throw std::runtime_error("dospawn can only be called on actor spawners");
        const Value last = sp->obj->get("$lastspawn");
        if (last.isNumber() && last.asInt() >= timeMs_) return Value();
        Entity* a = spawnActor(*sp, force, c.argc() == 1 ? c.arg(0) : Value());
        if (!a) return Value();
        sp->obj->set("$lastspawn", Value(int32_t(timeMs_)));
        return Value(a->obj);
    };
    vm_.registerBuiltin("dospawn", [doSpawn](CallContext& c) { return doSpawn(c, false); });           // 0x4edff0: arg3 = 0
    vm_.registerBuiltin("stalingradspawn", [doSpawn](CallContext& c) { return doSpawn(c, true); });    // 0x4ee120: arg3 = 1
    vm_.registerBuiltin("attach", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("attach on a non-entity");
        e->attachments.push_back({c.arg(0).toString(), c.arg(1).isDefined() ? lower(c.arg(1).toString()) : std::string()});
        return Value();
    });
    vm_.registerBuiltin("detach", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("detach on a non-entity");
        const std::string m = c.arg(0).toString(), t = c.arg(1).isDefined() ? lower(c.arg(1).toString()) : std::string();
        for (auto it = e->attachments.begin(); it != e->attachments.end(); ++it)
            if (lower(it->model) == lower(m) && (t.empty() || it->tag == t)) { e->attachments.erase(it); return Value(); }
        throw std::runtime_error("detach: model " + m + " is not attached");
    });
    vm_.registerBuiltin("detachall", [this](CallContext& c) {
        if (Entity* e = entityOf(c.self)) e->attachments.clear();
        return Value();
    });
    vm_.registerBuiltin("getattachsize", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        return Value(int32_t(e ? e->attachments.size() : 0));
    });
    vm_.registerBuiltin("getattachmodelname", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        const int i = c.arg(0).asInt();
        if (!e || i < 0 || size_t(i) >= e->attachments.size()) throw std::runtime_error("getattachmodelname: bad index");
        return Value(e->attachments[size_t(i)].model);
    });
    vm_.registerBuiltin("getattachtagname", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        const int i = c.arg(0).asInt();
        if (!e || i < 0 || size_t(i) >= e->attachments.size()) throw std::runtime_error("getattachtagname: bad index");
        return Value(e->attachments[size_t(i)].tag);
    });
    vm_.registerBuiltin("useanimtree", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (e && c.arg(0).isDefined()) useAnimTree(*e, std::get<script::AnimTreeRef>(c.arg(0).v).name);
        return Value();
    });
    vm_.registerBuiltin("stopuseanimtree", [this](CallContext& c) {
        if (Entity* e = entityOf(c.self)) { e->anim.reset(); e->animTree.clear(); }
        return Value();
    });
    auto weaponField = [this](const Value& name, const std::string& field) -> std::string {
        const auto* w = weapon(name.toString());
        if (!w) throw std::runtime_error("unknown weapon " + name.toString());
        auto it = w->find(field);
        return it == w->end() ? std::string() : it->second;
    };
    vm_.registerBuiltin("getweaponmodel", [weaponField](CallContext& c) { return Value(weaponField(c.arg(0), "worldmodel")); });
    vm_.registerBuiltin("weaponfightdist", [weaponField](CallContext& c) { return Value(float(std::atof(weaponField(c.arg(0), "fightdist").c_str()))); });
    vm_.registerBuiltin("weaponmaxdist", [weaponField](CallContext& c) { return Value(float(std::atof(weaponField(c.arg(0), "maxdist").c_str()))); });
    vm_.registerBuiltin("weaponclipsize", [weaponField](CallContext& c) { return Value(int32_t(std::atoi(weaponField(c.arg(0), "clipsize").c_str()))); });
    vm_.registerBuiltin("weaponissemiauto", [weaponField](CallContext& c) { return Value(weaponField(c.arg(0), "semiauto") == "1"); });
    vm_.registerBuiltin("weaponisboltaction", [weaponField](CallContext& c) { return Value(weaponField(c.arg(0), "boltaction") == "1"); });
    vm_.registerBuiltin("weapontype", [weaponField](CallContext& c) { return Value(weaponField(c.arg(0), "weapontype")); });
    vm_.registerBuiltin("weaponclass", [weaponField](CallContext& c) { return Value(weaponField(c.arg(0), "weaponclass")); });
    // getmotionangle (0x53f770): with a block velocity (+0x230) of more than 1 unit (2D, squared) its yaw (0x421890) minus the
    // entity yaw (0x423f50); else with a path the look direction's yaw (+0x6c8) minus the entity yaw; else 0.
    vm_.registerBuiltin("getmotionangle", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("not an actor");
        const Value an = e->obj->get("angles");
        const float yaw = an.isVector() ? an.asVector()[1] : 0.0f;
        auto vecYaw = [](float x, float y) {
            if (x == 0.0f && y == 0.0f) return 0.0f;
            float a = std::atan2(y, x) * 180.0f / float(M_PI);
            if (a < 0.0f) a += 360.0f;
            return a;
        };
        auto sub = [](float a, float b) {
            float d = a - b;
            while (d > 180.0f) d -= 360.0f;
            while (d < -180.0f) d += 360.0f;
            return d;
        };
        const float* v = e->ai.slideVel; // the move block velocity, actor +0x230 (see ActorAi::slideVel)
        if (v[0] * v[0] + v[1] * v[1] > 1.0f) return Value(sub(vecYaw(v[0], v[1]), yaw));
        if (e->path.count > 0) return Value(sub(vecYaw(e->path.lookDir[0], e->path.lookDir[1]), yaw));
        return Value(0.0f);
    });
    vm_.registerBuiltin("getentitynumber", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("getentitynumber on a non-entity");
        return Value(int32_t(e->number));
    });
    vm_.registerBuiltin("getentnum", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("getentnum on a non-entity");
        return Value(int32_t(e->number));
    });
    // gethitenttype 0x5400c0: "none" for 0x7ff, "obstacle" when the bumped entity's r.contents (ent +0x128) has bit 0x400, else "world".
    // The bumped entity (+0x318) is written by the actor slide move (World::moveActor; off only with IW2_ACTOR_SLIDE=0).
    vm_.registerBuiltin("gethitenttype", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("gethitenttype on a non-actor");
        const int b = e->ai.bumpedEnt;
        if (b == 0x7ff) return Value(std::string("none"));
        if (b != 0x7fe)
            for (const EntityClip& k : collision_->entityClips())
                if (k.id == b && (k.contents & 0x400)) return Value(std::string("obstacle"));
        return Value(std::string("world"));
    });
    // gethityaw 0x540110: actor-only; errors when the bumped entity (+0x318) is 0x7ff; else the yaw (0x421890, same as getmotionangle's
    // vector yaw) of (-hitNormal.x, -hitNormal.y, 0) with the block's hit normal at actor +0x324 / +0x328.
    vm_.registerBuiltin("gethityaw", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("gethityaw on a non-actor");
        if (e->ai.bumpedEnt == 0x7ff) throw std::runtime_error("nothing was hit");
        return Value(actorHitYaw(e->ai.hitNormal[0], e->ai.hitNormal[1]));
    });
    // lerpposition 0x53fdb0 (origin, angles): actor-only, needs the nophysics anim mode (+0x21c == 8, else "lerpPosition ..."
    // error 0x59127c). Writes the entity angles, the base facing block (0x5048b0: pitch, yaw quantised; target = quantised yaw),
    // the block velocity (+0x230) = (origin - current origin) * 20, zeroes the move delta (+0x250), sets the entity origin
    // and clears the ground entity (+0x23c = 0x7ff).
    vm_.registerBuiltin("lerpposition", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("lerpposition on a non-actor");
        if (e->ai.animModeOverride != 8) throw std::runtime_error("cannot lerp position if animMode is not 'nophysics'");
        if (!c.arg(0).isVector() || !c.arg(1).isVector()) throw std::runtime_error("lerpposition: origin and angles must be vectors");
        const Vec3 org = c.arg(0).asVector(), ang = c.arg(1).asVector();
        const Vec3 cur = e->obj->get("origin").isVector() ? e->obj->get("origin").asVector() : Vec3{0, 0, 0};
        e->obj->set("angles", Value(ang));
        setFacing(*e, false, ang[0], ang[1]);
        for (int a = 0; a < 3; ++a) {
            const float v = (org[size_t(a)] - cur[size_t(a)]) * 20.0f;
            e->velocity[size_t(a)] = v;
            e->ai.blockVel[size_t(a)] = v;
            e->ai.slideVel[a] = v;
        }
        e->obj->set("origin", Value(org));
        e->ai.groundEnt = 0x7ff;
        return Value();
    });
    // isdeflected 0x540220: actor-only; the byte at actor +0x32d (move block +0x109), pushed as an integer.
    vm_.registerBuiltin("isdeflected", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("isdeflected on a non-actor");
        return Value(int32_t(e->ai.deflected ? 1 : 0));
    });
    registerPredictionBuiltins();
    // enablegrenadetouchdamage (0x4f8000): sets entity flag 0x4000 (+0x128); only a trigger_damage (entity type word 0x1c7f0ea) is
    // accepted, else "Currently on supported on damage triggers" (0x58542c). Grenade flight tests only flagged triggers
    // (triggerDamageSegment).
    vm_.registerBuiltin("enablegrenadetouchdamage", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || e->classname != "trigger_damage") throw std::runtime_error("Currently on supported on damage triggers");
        e->obj->set("$grenadetouch", Value(int32_t(1)));
        return Value();
    });
    // getgroundenttype 0x5401c0: actor-only; the ground entity number of the actor move block (actor +0x23c = block +0x18) run through the
    // same classifier as gethitenttype (0x540070): 0x7ff "none", contents bit 0x400 "obstacle", else "world".
    vm_.registerBuiltin("getgroundenttype", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("getgroundenttype on a non-actor");
        const int g = e->ai.groundEnt;
        if (g == 0x7ff) return Value(std::string("none"));
        if (g != 0x7fe)
            for (const EntityClip& k : collision_->entityClips())
                if (k.id == g && (k.contents & 0x400)) return Value(std::string("obstacle"));
        return Value(std::string("world"));
    });
    // AI goals are stored for the movement code; the actor notifies "goal" when it arrives (not implemented yet).
    vm_.registerBuiltin("setgoalnode", [this](CallContext& c) {
        if (c.self.asObject()->get("$goalfrozen").truthy()) return Value(); // IW2_TRAVERSE_SCENE keeps its own goal
        auto o = c.self.asObject();
        if (c.arg(0).isObject()) {
            o->set("$goalpos", c.arg(0).asObject()->get("origin"));
            o->set("$goalent", Value()); // 0x540880 clears the goal entity (+0x77c)
            if (Entity* self = entityOf(c.self); self && !goalVolumeHolds(*self, c.arg(0).asObject()->get("origin").isVector() ? c.arg(0).asObject()->get("origin").asVector() : Vec3{0, 0, 0})) o->set("$goalvolume", Value()); // 0x5408fe..: the volume must contain the new goal
        }
        return Value();
    });
    vm_.registerBuiltin("setgoalpos", [this](CallContext& c) {
        if (c.self.asObject()->get("$goalfrozen").truthy()) return Value(); // IW2_TRAVERSE_SCENE keeps its own goal
        c.self.asObject()->set("$goalpos", c.arg(0));
        c.self.asObject()->set("$goalent", Value());
        if (Entity* self = entityOf(c.self); self && c.arg(0).isVector() && !goalVolumeHolds(*self, c.arg(0).asVector())) c.self.asObject()->set("$goalvolume", Value()); // 0x5409bd
        return Value();
    });
    vm_.registerBuiltin("setgoalentity", [this](CallContext& c) {
        static const bool log = std::getenv("IW2_CHAIN_LOG") != nullptr; // debug: the script site of every setgoalentity
        if (log) print("setgoalentity at " + std::to_string(timeMs_) + " ms from " + c.vm.describeThread(c.thread.id));
        if (c.self.asObject()->get("$goalfrozen").truthy()) return Value();
        c.self.asObject()->set("$goalent", c.arg(0));
        c.self.asObject()->set("$goalvolume", Value()); // 0x540a5f
        return Value();
    });
    // 0x540aa0: errors "cannot set goal volume when a goal entity is set" and "... which does not contain goal position".
    vm_.registerBuiltin("setgoalvolume", [this](CallContext& c) {
        if (c.self.asObject()->get("$goalfrozen").truthy()) return Value();
        Entity* self = entityOf(c.self);
        Entity* vol = entityOf(c.arg(0));
        if (self && vol) {
            if (self->obj->get("$goalent").isObject()) throw std::runtime_error("cannot set goal volume when a goal entity is set");
            const Value gp = self->obj->get("$goalpos");
            if (!triggerContact(*vol, gp.isVector() ? gp.asVector() : Vec3{0, 0, 0}, gp.isVector() ? gp.asVector() : Vec3{0, 0, 0}))
                throw std::runtime_error("cannot set goal volume which does not contain goal position");
        }
        c.self.asObject()->set("$goalvolume", c.arg(0));
        return Value();
    });
    vm_.registerBuiltin("spawn", [this](CallContext& c) {
        Entity& e = spawnEntity(c.arg(0).toString());
        if (c.arg(1).isDefined()) e.obj->set("origin", c.arg(1));
        if (c.arg(2).isDefined()) e.obj->set("spawnflags", c.arg(2));
        // trigger_radius from a script (0x528ee0 without spawn keys): the radius and height are the fourth and fifth arguments; fewer
        // arguments are a script error. The map spawn reads the "radius" / "height" keys instead (docs/spec/entities.md).
        if (e.classname == "trigger_radius") {
            if (c.argc() < 5) throw std::runtime_error("USAGE: spawn( \"trigger_radius\", <origin>, <spawnflags>, <radius>, <height> )");
            e.obj->set("radius", Value(c.arg(3).asFloat()));
            e.obj->set("height", Value(c.arg(4).asFloat()));
        }
        if (e.classname.size() > 7 && lower(e.classname.substr(0, 7)) == "weapon_") scriptSpawnItem(e); // G_SpawnItem 0x522c70
        return Value(e.obj);
    });
    // spawnvehicle(model, targetname, vehicletype, origin, angles): a script_vehicle entity; its path state is
    // created on first use (src/game/vehicles.cpp).
    vm_.registerBuiltin("spawnvehicle", [this](CallContext& c) {
        Entity& e = spawnEntity("script_vehicle");
        e.obj->set("model", c.arg(0));
        e.obj->set("targetname", c.arg(1));
        e.obj->set("vehicletype", c.arg(2));
        if (c.arg(3).isVector()) e.obj->set("origin", c.arg(3));
        if (c.arg(4).isVector()) e.obj->set("angles", c.arg(4));
        // No health is written by spawnvehicle (0x4ecf50), the vehicle spawn 0x511af0 / 0x50d820 or G_Spawn: the entity starts with health 0
        // (zeroed), the scripts of path vehicles set self.health themselves (_crusader.gsc etc.). Engine sounds treat health < 1 as dead (0x510be0).
        e.obj->set("health", Value(int32_t(0)));
        e.obj->set("$takedamage", Value(true)); // 0x50d8f4: ent+0x111 = 1 in the vehicle spawn (0x50d820..0x50d900)
        return Value(e.obj);
    });
    // Load-time hints and profiling markers have no effect on the simulation. Items, models, shaders and strings
    // are remembered in call order: a network server lists them in the gamestate (docs/spec/net.md section 11).
    for (const char* noop : {"precacheturret", "precacherumble", "precachevehicle", "prof_begin", "prof_end"})
        vm_.registerBuiltin(noop, [](CallContext&) { return Value(); });
    for (const char* kind : {"precacheitem", "precachemodel", "precacheshader", "precachestring", "precacheheadicon"}) {
        const std::string k = kind;
        vm_.registerBuiltin(kind, [this, k](CallContext& c) {
            if (c.argc() < 1) return Value();
            const Value& v = c.arg(0);
            std::string name = std::holds_alternative<script::LocalizedString>(v.v)
                                   ? std::get<script::LocalizedString>(v.v).key
                                   : v.toString();
            auto add = [this](const std::string& kind, const std::string& n) {
                auto& list = precached_[kind];
                if (!n.empty() && std::find(list.begin(), list.end(), n) == list.end()) list.push_back(n);
            };
            add(k, name);
            // A precached item registers its world model and its projectile model (in this order) at the time of
            // the call (observed in the 1.3 gamestate).
            if (k == "precacheitem")
                if (const auto* def = weapon(name))
                    for (const char* key : {"worldmodel", "projectilemodel"})
                        if (auto it = def->find(key); it != def->end()) add("precachemodel", it->second);
            return Value();
        });
    }
    // setviewmodel(model): the player's first-person hands model (read by the front end).
    vm_.registerBuiltin("setviewmodel", [](CallContext& c) {
        if (c.self.isObject()) c.self.asObject()->set("$viewmodel", c.arg(0));
        return Value();
    });
    // getviewmodel(): the model setviewmodel stored ("" when none is set; docs/spec/weapons.md "Multiplayer hands model").
    // maps/mp/_utility.gsc saveModel keeps it in pers["savedmodel"] and loadModel sets it again on every later spawn.
    vm_.registerBuiltin("getviewmodel", [](CallContext& c) {
        if (c.self.isObject())
            if (const Value v = c.self.asObject()->get("$viewmodel"); v.isString()) return v;
        return Value(std::string());
    });
    vm_.registerBuiltin("clearenemy", [](CallContext& c) {
        if (c.self.isObject()) c.self.asObject()->set("enemy", Value());
        return Value();
    });
    vm_.registerBuiltin("delete", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("delete on a non-entity");
        if (e->isPlayer) throw std::runtime_error("cannot delete the player");
        deleteEntityScripted(*e);
        return Value();
    });
    vm_.registerBuiltin("setmodel", [this](CallContext& c) {
        c.self.asObject()->set("model", c.arg(0));
        // The model index is taken at this call (a network server lists the name, docs/spec/net.md section 11).
        if (mp_) {
            const std::string m = c.arg(0).toString();
            auto& l = precached_["precachemodel"];
            if (!m.empty() && m[0] != '*' && std::find(l.begin(), l.end(), m) == l.end()) l.push_back(m);
        }
        return Value();
    });
    // makefakeai (0x4f82a0): the entity must be a script_model (eType 5, else "makeFakeAI must be applied to a script_model",
    // string 0x5853c4); it clears ent+0xa2 bits 2|4 (andb $-7), sets the box mins (-15,-15,0) maxs (15,15,72) (0xa8..0xbc), ORs
    // 0x8000 into ent+0xc0 and relinks (0x44b2d0). With ent+0xa2 & 6 clear the entity trace (0x44b840) takes the box path
    // (0x44baef: linked contents against the mask, abs box test 0x419450, box trace 0x417c20) instead of the xmodel collision
    // surfaces, so bullets hit a drone through its box (World::syncEntityClips).
    vm_.registerBuiltin("makefakeai", [this](CallContext& c) {
        const ObjectPtr o = c.self.asObject();
        if (o->get("classname").toString() != "script_model") throw std::runtime_error("makeFakeAI must be applied to a script_model");
        Entity* e = entityOf(c.self);
        const uint32_t contents = (e ? entityContents(*e) : 0x2080u) | 0x8000u;
        o->set("$fakeai_mins", Value(Vec3{-15, -15, 0}));
        o->set("$fakeai_maxs", Value(Vec3{15, 15, 72}));
        o->set("$fakeai", Value(true));
        o->set("$contents", Value(int32_t(contents)));
        return Value();
    });
    // getstance (0x4ee330): only for a client entity ("GetStance is only defined for players.", 0x587544); the string by
    // ps pm_flags (client+0xc): bit 1 -> prone, bit 2 -> crouch, else stand (the three strings are runtime script strings, so
    // which text sits at 0x1c7f0b0 / 0x1c7f056 / 0x1c7f0da is inferred from pm_flags 1 = prone, 2 = crouch, world.h).
    vm_.registerBuiltin("getstance", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("GetStance is only defined for players.");
        return Value(std::string(playerCmd_.stance == 2 ? "prone" : playerCmd_.stance == 1 ? "crouch" : "stand"));
    });
    // meleebuttonpressed (0x5388d0): player-only; (client+0x8640 | client+0x8634) & 4 -> int 1/0. 0x8634 holds the latest usercmd's
    // buttons and 0x8640 the bits that went down since the last frame end (ClientThink 0x4e7e4c..0x4e7e7d); the bit is the melee button (4).
    vm_.registerBuiltin("meleebuttonpressed", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("meleebuttonpressed: entity is not a player");
        return Value(int32_t((scriptButtons() & 4u) ? 1 : 0));
    });
    // Player input queries, all player-only ("entity %i is not a player", 0x590ab8) and all read from the client:
    // attackbuttonpressed (0x538820) = (client+0x8640 | client+0x8634) & 1, usebuttonpressed (0x538770) = (...) & 0x28
    // (+activate 0x8 | +usereload 0x20, the same pair playerweapon.h calls "use"), both int 1/0 (same held | went-down
    // pair as meleebuttonpressed above).
    auto playerOnly = [this](CallContext& c) -> Entity& {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("entity " + std::to_string(e ? e->number : -1) + " is not a player");
        return *e;
    };
    vm_.registerBuiltin("attackbuttonpressed", [this, playerOnly](CallContext& c) {
        playerOnly(c);
        return Value(int32_t((scriptButtons() & 1u) ? 1 : 0));
    });
    vm_.registerBuiltin("usebuttonpressed", [this, playerOnly](CallContext& c) {
        playerOnly(c);
        return Value(int32_t((scriptButtons() & 0x28u) ? 1 : 0));
    });
    // buttonpressed(name) (0x538980): player-only ("not an entity" 0x587de4 for a non-entity self, "entity %i is not a player"),
    // the argument is a string (an empty one is the error "usage: buttonPressed(<button name>)", 0x590a3c). The name is turned
    // into a key number (0x40b880, ClientInput::keyNumber) and the result is the key table's down flag (0x5d2728, set by
    // CL_KeyEvent 0x40c0fd): int 1 while the key is held, 0 when it is not or the name is no key (-1), e.g. the console button
    // names BUTTON_A used by _briefing.
    vm_.registerBuiltin("buttonpressed", [this, playerOnly](CallContext& c) {
        playerOnly(c);
        const std::string name = c.args.empty() ? std::string() : c.arg(0).toString();
        if (name.empty()) throw std::runtime_error("usage: buttonPressed(<button name>)");
        return Value(int32_t(clientInput && clientInput->keyDown(name) ? 1 : 0));
    });
    // getcommandfromkey(name) (0x4ece00): the binding text of the key (key table +8, 0x5d2730), "" when the name is no key
    // or the key is unbound (0x56cd07). moscow_str asks for BUTTON_RSTICK / BUTTON_LSTICK, which are no PC key names.
    vm_.registerBuiltin("getcommandfromkey", [this](CallContext& c) {
        const std::string name = c.args.empty() ? std::string() : c.arg(0).toString();
        return Value(clientInput ? clientInput->commandFromKey(name) : std::string());
    });
    // getplayerangles (0x538600): the vector at client+0xc4 (the player state's view angles).
    vm_.registerBuiltin("getplayerangles", [this, playerOnly](CallContext& c) {
        playerOnly(c);
        return Value(playerCmd_.viewAngles);
    });
    // getnormalizedmovement (0x5386a0): (forwardmove, rightmove, 0) from the signed bytes at client+0x85dc / +0x85dd,
    // each times 0x5920d8 (1/127).
    vm_.registerBuiltin("getnormalizedmovement", [this, playerOnly](CallContext& c) {
        playerOnly(c);
        constexpr float kInv127 = 0.007874015718698502f;
        return Value(Vec3{float(playerCmd_.forward) * kInv127, float(playerCmd_.right) * kInv127, 0.0f});
    });
    // enableaimassist / disableaimassist (0x4f81c0 / 0x4f8230): set / clear the entity flag 0x800 (entity+0x10). Stored as the
    // script-invisible field $aimassist; nothing in the port reads it yet (TODO(spec): [stays: no consumer of the flag is implemented] the console auto-aim consumer).
    vm_.registerBuiltin("enableaimassist", [this](CallContext& c) {
        if (Entity* e = entityOf(c.self)) e->obj->set("$aimassist", Value(int32_t(1)));
        return Value();
    });
    vm_.registerBuiltin("disableaimassist", [this](CallContext& c) {
        if (Entity* e = entityOf(c.self)) e->obj->set("$aimassist", Value(int32_t(0)));
        return Value();
    });
    // pushplayer (0x5407a0): actor-only (the pointer at entity+0x100, error 0x591798); arg true clears, false sets the bit 0x2000000 of actor+0x28c (stored as $nopush;
    // nothing consumes it yet, TODO(spec): [stays: not read] the pmove effect of that bit).
    vm_.registerBuiltin("pushplayer", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isActor) throw std::runtime_error("pushplayer: entity is not an actor");
        e->obj->set("$nopush", Value(int32_t(c.args.empty() || !c.arg(0).truthy() ? 1 : 0)));
        return Value();
    });
    // playerads (0x538a60): player-only (error 0x590ab8 otherwise); returns the float at client +0xb8 (the aim fraction, 0..1).
    vm_.registerBuiltin("playerads", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("playerads: entity is not a player");
        return Value(playerCmd_.adsFrac);
    });
    // isfiring / isthrowinggrenade / ismeleeing (0x539aa0 / 0x539b60 / 0x539c10): player-only (error 0x590ab8 for a non-client);
    // an int from the weapon state ps+0xb4: firing 3, 4, 10, 11; throwing a grenade 12..16 (0xc..0x10); meleeing 10, 11.
    // The value of playerCmd_.weaponState is the front end's copy of ps+0xb4 (world.h).
    auto weaponStateQuery = [this](const char* name, int lo, int hi, std::vector<int> extra) {
        vm_.registerBuiltin(name, [this, lo, hi, extra, name](CallContext& c) {
            Entity* e = entityOf(c.self);
            if (!e || !e->isPlayer) throw std::runtime_error(std::string(name) + ": entity is not a player");
            const int ws = playerCmd_.weaponState;
            bool r = lo <= hi && ws >= lo && ws <= hi;
            for (int x : extra) r = r || ws == x;
            return Value(int32_t(r ? 1 : 0));
        });
    };
    weaponStateQuery("isfiring", 1, 0, {3, 4, 10, 11});
    weaponStateQuery("isthrowinggrenade", 12, 16, {});
    weaponStateQuery("ismeleeing", 1, 0, {10, 11});
    // islookingat (0x5399b0): player method taking an entity; true when it is the crosshair target ps+0x8678 of the last client think
    // (0x535070: trigger_lookat hits, vehicles, actors within the name / enemy distances). Error 0x590ab8 for a non-client self; a
    // bad entity argument raises a script error in the exe (the compare then runs against a null pointer: true when nothing is targeted).
    vm_.registerBuiltin("islookingat", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e || !e->isPlayer) throw std::runtime_error("islookingat: entity is not a player");
        Entity* t = entityOf(c.arg(0));
        if (!t) throw std::runtime_error("islookingat: parameter 0 is not an entity");
        return Value(int32_t(crosshairTarget_ >= 0 && crosshairTarget_ == t->number && !t->obj->removed ? 1 : 0));
    });
    vm_.registerBuiltin("hide", [](CallContext& c) { c.self.asObject()->set("$hidden", Value(true)); return Value(); });
    vm_.registerBuiltin("show", [](CallContext& c) { c.self.asObject()->set("$hidden", Value()); return Value(); });
    // getorigin (0x4ee250): scriptGetOrigin. The `.origin` field is the raw entity origin: the field getter (0x4f9d86 -> 0x4f9da0) reads the
    // table entry "origin" (0x56f4b8: offset 0xdc, type 5) as a plain vector, so an origin-less brush model reads (0, 0, 0) there in the
    // original too (docs/spec/entities.md "Brush-model positions").
    vm_.registerBuiltin("getorigin", [this](CallContext& c) { return scriptGetOrigin(c.self.asObject()); });
    vm_.registerBuiltin("isalive", [this](CallContext& c) {
        Entity* e = entityOf(c.arg(0));
        return Value(e && !e->obj->removed && e->obj->get("health").isDefined() && e->obj->get("health").asInt() > 0);
    });
    vm_.registerBuiltin("isplayer", [this](CallContext& c) { Entity* e = entityOf(c.arg(0)); return Value(e && e->isPlayer); });
    vm_.registerBuiltin("isai", [this](CallContext& c) { Entity* e = entityOf(c.arg(0)); return Value(e && e->obj->kind == "actor"); });
    vm_.registerBuiltin("issentient", [this](CallContext& c) {
        Entity* e = entityOf(c.arg(0));
        return Value(e && (e->isPlayer || e->obj->kind == "actor"));
    });

    vm_.registerBuiltin("getcvar", [this](CallContext& c) { return Value(cvars[c.arg(0).toString()]); });
    vm_.registerBuiltin("getdebugcvar", [this](CallContext& c) { return Value(cvars[c.arg(0).toString()]); });
    vm_.registerBuiltin("getcvarint", [this](CallContext& c) { return Value(int32_t(std::atoi(cvars[c.arg(0).toString()].c_str()))); });
    vm_.registerBuiltin("getdebugcvarint", [this](CallContext& c) { return Value(int32_t(std::atoi(cvars[c.arg(0).toString()].c_str()))); });
    vm_.registerBuiltin("getcvarfloat", [this](CallContext& c) { return Value(float(std::atof(cvars[c.arg(0).toString()].c_str()))); });
    // A localized string value is stored as its reference (the VM keeps it as a string; inferred from
    // matmata.gsc setCvar("ui_deadquote", &"MATMATA_…") read back by the dead quote, 0x4aa2a0).
    vm_.registerBuiltin("setcvar", [this](CallContext& c) {
        const Value v = c.arg(1);
        cvars[c.arg(0).toString()] = std::holds_alternative<LocalizedString>(v.v) ? std::get<LocalizedString>(v.v).key : v.toString();
        return Value();
    });
    // setmissioncvar (0x4f40b0): the name must be one of mis_01..mis_10, mis_difficulty (table 0x5a974c, else "Invalid mission dvar name");
    // the dvar must exist; an int dvar (type 5) takes the int argument, a string dvar (type 7) the string argument; other types error.
    vm_.registerBuiltin("setmissioncvar", [this](CallContext& c) {
        const std::string name = c.arg(0).toString();
        static const char* const valid[] = {"mis_01", "mis_02", "mis_03", "mis_04", "mis_05", "mis_06", "mis_07", "mis_08", "mis_09", "mis_10", "mis_difficulty"};
        bool ok = false;
        for (const char* v : valid) ok = ok || name == v;
        if (!ok) throw std::runtime_error("Invalid mission dvar name: " + name);
        if (name == "mis_difficulty") cvars[name] = c.arg(1).toString();
        else cvars[name] = std::to_string(c.arg(1).asInt());
        return Value();
    });
    vm_.registerBuiltin("setsavedcvar", [this](CallContext& c) { cvars[c.arg(0).toString()] = c.arg(1).toString(); return Value(); });
    vm_.registerBuiltin("getdifficulty", [this](CallContext&) {
        const std::string d = cvars["g_gameskill"];
        static const char* names[] = {"easy", "medium", "hard", "fu"};
        const int i = d.empty() ? 1 : std::clamp(std::atoi(d.c_str()), 0, 3);
        return Value(names[i]);
    });
    // Effects (docs/spec/effects.md). TODO(spec): [stays: taken from shipped calls, the engine parser is not read] the argument order of playfx/playloopedfx is read from the
    // shipped scripts' calls (id, origin[, forward]) and (id, repeat seconds, origin), not from the engine.
    vm_.registerBuiltin("loadfx", [this](CallContext& c) {
        fxNames_.push_back(c.arg(0).toString());
        auto& fx = precached_["loadfx"];
        if (std::find(fx.begin(), fx.end(), fxNames_.back()) == fx.end()) fx.push_back(fxNames_.back());
        return Value(nextFx_++);
    });
    auto fxPath = [this](const Value& id) -> std::string {
        if (!id.isNumber()) return {};
        const int i = id.asInt();
        return i >= 0 && size_t(i) < fxNames_.size() ? fxNames_[size_t(i)] : std::string();
    };
    vm_.registerBuiltin("playfx", [this, fxPath](CallContext& c) {
        const std::string path = fxPath(c.arg(0));
        if (!path.empty() && c.arg(1).isVector()) {
            const Vec3 fwd = c.args.size() > 2 && c.arg(2).isVector() ? c.arg(2).asVector() : Vec3{0, 0, 1};
            mpArchiveEvent({ArchivedEvent::ScriptFx, path, {}, c.arg(1).asVector(), fwd}); // the killcam replays it
            if (mp_ && !mpRemote_) {
                mp_->scriptFx.push_back({path, c.arg(1).asVector(), fwd});
                if (mp_->scriptFx.size() > 256) mp_->scriptFx.erase(mp_->scriptFx.begin());
            }
            if (!mpLiveEffectsHidden()) fxEvents_.push_back({path, c.arg(1).asVector(), fwd});
        }
        return Value();
    });
    vm_.registerBuiltin("playfxontag", [this, fxPath](CallContext& c) {
        const std::string path = fxPath(c.arg(0));
        Entity* e = entityOf(c.arg(1));
        if (path.empty() || !e) return Value();
        Vec3 at = e->obj->get("origin").asVector();
        const auto bones = entityBones(*e);
        std::string tag = c.arg(2).toString();
        for (char& ch : tag) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (auto it = bones.find(tag); it != bones.end()) at = it->second.position;
        // EV_PLAY_FX_ON_TAG: the client plays the effect with an attachment record (entity, tag) (0x4853f0), so the
        // `relative` elements follow the tag.
        mpArchiveEvent({ArchivedEvent::ScriptFx, path, {}, at, Vec3{0, 0, 1}, -1, e->number, false, 0, tag}); // the killcam replays it
        if (!mpLiveEffectsHidden()) fxEvents_.push_back({path, at, Vec3{0, 0, 1}, e->number, tag});
        return Value();
    });
    vm_.registerBuiltin("playloopedfx", [this, fxPath](CallContext& c) {
        if (fxPath(c.arg(0)).empty() || !c.arg(2).isVector()) return Value();
        loopedFx_.push_back({c.arg(0).asInt(), std::max(0.05f, c.arg(1).asFloat()), c.arg(2).asVector(), timeMs_});
        return Value();
    });
    vm_.registerBuiltin("print", [this](CallContext& c) { print(c.arg(0).toString()); return Value(); });
    // getnorthyaw (0x4f4a30): configstring 10 (0x815434, the worldspawn "northyaw" key) copied to a 32-byte
    // buffer (at most 31 characters, 0x553b70) and converted with atof (0x553d7f).
    vm_.registerBuiltin("getnorthyaw", [this](CallContext&) {
        return Value(float(std::atof(northYaw_.substr(0, 31).c_str())));
    });
    // getpartname(model, index) (0x4f5bc0): the model's bone name at index; exactly two arguments.
    vm_.registerBuiltin("getpartname", [this](CallContext& c) {
        if (c.argc() != 2) throw std::runtime_error("Incorrect usage for getpartname()");
        const assets::XModelParts* parts = skeleton(c.arg(0).toString());
        if (!parts) throw std::runtime_error("bad model");
        const int i = c.arg(1).asInt();
        if (i < 0 || size_t(i) >= parts->bones.size())
            throw std::runtime_error("index out of range (0 - " + std::to_string(int(parts->bones.size()) - 1) + ")");
        return Value(parts->bones[size_t(i)].name);
    });
}

void World::registerMissingStubs() {
    if (!scriptNames_) {
        auto names = std::make_shared<ScriptNames>();
        auto& defined = names->defined;
        auto& called = names->called;
        for (const auto& name : vfs_.list()) {
            if (name.size() < 4 || name.substr(name.size() - 4) != ".gsc") continue;
            const auto data = vfs_.read(name);
            try {
                const auto tree = parseScript(std::string_view(reinterpret_cast<const char*>(data->data()), data->size()), name);
                std::function<void(const Node&)> walk = [&](const Node& n) {
                    if (n.kind == NodeKind::Function) defined.insert(lower(n.text));
                    if (n.kind == NodeKind::Call && !n.isPointerCall && n.children.size() > 1 &&
                        n.children[1]->text.find("::") == std::string::npos)
                        called.insert(lower(n.children[1]->text));
                    for (const auto& c : n.children) walk(*c);
                };
                walk(*tree);
            } catch (const std::exception&) {
            }
        }
        scriptNames_ = names;
    }
    const auto& [defined, called] = *scriptNames_;
    for (const auto& f : called)
        if (!defined.count(f) && !vm_.hasBuiltin(f)) {
            stubbed_.insert(f);
            vm_.registerBuiltin(f, [this, f](CallContext&) {
                ++missing_[f];
                return Value();
            });
        }
}

} // namespace iw2::game

namespace iw2::game {
bool World::entityTagOrientation(int number, const std::string& tag, Vec3& origin, std::array<Vec3, 3>& axes, bool& hasAxes) {
    hasAxes = false;
    Entity* e = entityByNumber(number);
    if (!e) return false;
    if (e->vehicle) return entityTagPosition(number, tag, origin);
    const auto bones = entityBones(*e);
    const auto it = bones.find(tag);
    if (it == bones.end()) return false;
    origin = it->second.position;
    for (int k = 0; k < 3; ++k) {
        std::array<float, 3> u{0, 0, 0};
        u[size_t(k)] = 1;
        const auto r = assets::rotate(it->second.rotation, u);
        axes[size_t(k)] = {r[0], r[1], r[2]};
    }
    hasAxes = true;
    return true;
}

bool World::entityTagPosition(int number, const std::string& tag, Vec3& out) {
    Entity* e = entityByNumber(number);
    if (!e) return false;
    if (e->vehicle) { // the vehicle's bone controls (jolt, turret yaw, barrel pitch) move the flash tags
        bool found = false;
        const Vec3 p = vehicleTagPosition(*e, tag.c_str(), found);
        if (found) out = p;
        return found;
    }
    const auto bones = entityBones(*e);
    const auto it = bones.find(tag);
    if (it == bones.end()) return false;
    out = it->second.position;
    return true;
}
} // namespace iw2::game
