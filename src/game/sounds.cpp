// Script sound built-ins and weapon sounds (docs/spec/sound.md). Mixing and output belong to the front end,
// which installs World::playSound / World::stopSound.
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include "audio/sound.h"
#include "game/fog.h"
#include "game/world.h"

namespace iw2::game {

using namespace script;

// openiw2: the variant stamp of a script sound event raised now (MP only; 0 elsewhere: a random variant).
int World::soundStamp() const { return mp_ && !mpRemote_ ? int(uint32_t(timeMs_) | 1u) : 0; }

int World::startSound(const std::string& alias, const Vec3* origin, int owner, float* seconds) {
    if (seconds) *seconds = 0;
    if (fxQuiet_) return 0;
    float duration = 0;
    const int handle = notedPlay(alias, origin, &duration, owner);
    if (seconds) *seconds = std::max(0.0f, duration);
    // openiw2: the speaker's mouth (docs/spec/facial.md). Here the sound's entity is known; a network client's sound events go
    // through mpRemoteEntitySound.
    if (mp_ && !mpRemote_ && handle && owner >= 0) mpTalkSound(alias, origin, owner, duration);
    if (handle && owner >= 0 && !killcamNoting()) noteSpeakerVoice(owner, alias, handle, duration);
    return handle;
}

// OpenIW2 choice (docs/spec/sound.md "A death cuts the speaker's voice"). Only voice-channel aliases are noted; a replayed killcam
// line is not (the killcam end stops it). A sound of unknown length is kept for kVoiceUnknownMs.
void World::noteSpeakerVoice(int entity, const std::string& alias, int handle, float seconds) {
    constexpr int64_t kVoiceUnknownMs = 30000;
    if (entity < 0 || handle <= 0 || !soundIsVoice || !soundIsVoice(alias.substr(0, alias.find('#')))) return;
    auto& list = speakerVoices_[entity];
    std::erase_if(list, [&](const SpeakerVoice& v) { return v.endMs <= timeMs_; });
    list.push_back({handle, timeMs_ + (seconds > 0 ? int64_t(seconds * 1000.0f) : kVoiceUnknownMs)});
}

void World::stopSpeakerVoices(int entity) {
    if (const auto it = speakerVoices_.find(entity); it != speakerVoices_.end()) {
        for (const SpeakerVoice& v : it->second)
            if (v.endMs > timeMs_) stopSound(v.handle);
        speakerVoices_.erase(it);
    }
    mpTalk_.erase(entity);
}

// 0x4d80b0, after the sound event was added: the entity keeps one request. A pending one notifies at once; unless it and the new
// one both carry the flag this is a script error and the old request stays (it notifies again when its sound ends).
void World::requestSoundNotify(const ObjectPtr& obj, const std::string& notify, const std::string& alias, bool interruptible, float seconds) {
    if (!obj || notify.empty()) return;
    // openiw2 knows the sound's length at once (0 when nothing played), where the original waits for the client's report.
    SoundNotify req{timeMs_ + int64_t(seconds * 1000.0f), obj, notify, alias, timeMs_, interruptible};
    for (auto& p : pendingNotifies_) {
        if (p.obj != obj) continue;
        vm_.notify(obj, p.name);
        if (!p.interruptible || !interruptible) {
            const Entity* e = entityOf(Value(obj));
            const Value o = obj->get("origin"), tn = obj->get("targetname");
            const Vec3 at = o.isVector() ? o.asVector() : Vec3{0, 0, 0};
            char loc[96];
            std::snprintf(loc, sizeof loc, "%g %g %g", double(at[0]), double(at[1]), double(at[2]));
            throw std::runtime_error("issued a second playsound with notification string before the first finished on entity " +
                                     std::to_string(e ? e->number : -1) + " classname " + (e ? e->classname : std::string()) + " targetname " +
                                     (tn.isString() ? tn.asString() : std::string()) + " location " + loc + " old string " + p.name + " alias " +
                                     p.alias + " at time " + std::to_string(p.startMs) + " new string " + notify + " alias " + alias + " at time " +
                                     std::to_string(timeMs_));
        }
        p = std::move(req);
        return;
    }
    pendingNotifies_.push_back(std::move(req));
}

void World::registerSoundBuiltins() {
    // The position of a sound event on self: the client plays playsound / playsoundasmaster at the entity state's trajectory base
    // (cent +0xc0 = state +0x20, 0x4bb608 / 0x4bb690; the origin field setter 0x4f8d10 writes the same base), with no brush-model centre.
    // An origin-less brush model therefore sounds at (0, 0, 0) in the original too (docs/spec/entities.md "Brush-model positions").
    // TODO(spec): [stays: during a scripted move the base is the start of the move phase (movers.md); here the current origin].
    auto originOf = [](const CallContext& c) -> std::optional<Vec3> {
        if (!c.self.isObject()) return std::nullopt;
        const Value o = c.self.asObject()->get("origin");
        if (!o.isVector()) return std::nullopt;
        return o.asVector();
    };
    // setblur(amount, time) (0x4f3340): sends "scr_blur <time*1000> <amount> 0 1" to the client.
    vm_.registerBuiltin("setblur", [this](CallContext& c) {
        const float amount = c.arg(0).asFloat(), time = c.arg(1).asFloat();
        // Argument errors (0x4f3358..0x4f33c9, script error 0x468ed0 with the argument number in 0x9bef1c): time < 0 ->
        // "Time must be positive" (0x586600, arg 2), then amount < 0 -> "Blur value must be greater than 0" (0x5865dc, arg 1).
        if (time < 0) throw std::runtime_error("Time must be positive");
        if (amount < 0) throw std::runtime_error("Blur value must be greater than 0");
        clientCommands_.push_back({"scr_blur", std::to_string(int(time * 1000.0f)) + " " + std::to_string(amount) + " 0 1"});
        return Value();
    });
    // setreverb(priority, roomtype [, dry [, wet [, fade]]]) (0x539380; 2..5 arguments, defaults dry 1.0, wet 0.5, fade 0) and
    // deactivatereverb(priority [, fade]) (0x539560): player-only (error 0x590ab8 for another entity); the priority must be one of the
    // two snd_enveffectsprio_* names (level -> 1, shellshock -> 2). They send the player the client command
    // `reverb %i "%s" %g %g %g` / `deactivatereverb %i %g` (0x44a3b0). The client state is audio/reverb.h.
    auto reverbPrio = [](const CallContext& c) {
        const std::string p = c.arg(0).toString();
        if (p == "snd_enveffectsprio_level") return 1;
        if (p == "snd_enveffectsprio_shellshock") return 2;
        throw std::runtime_error("priority must be 'snd_enveffectsprio_level' or 'snd_enveffectsprio_shellshock'\n");
    };
    for (const char* name : {"setreverb", "deactivatereverb"}) {
        const bool set = name[0] == 's';
        vm_.registerBuiltin(name, [this, name, set, reverbPrio](CallContext& c) {
            Entity* e = entityOf(c.self);
            if (!e || !e->isPlayer) throw std::runtime_error(std::string(name) + ": entity is not a player");
            const size_t n = c.args.size();
            if (set ? (n < 2 || n > 5) : (n < 1 || n > 2)) throw std::runtime_error("Incorrect number of parameters\n");
            const int prio = reverbPrio(c);
            char buf[256];
            if (set) {
                const float dry = n > 2 ? c.arg(2).asFloat() : 1.0f, wet = n > 3 ? c.arg(3).asFloat() : 0.5f,
                            fade = n > 4 ? c.arg(4).asFloat() : 0.0f;
                std::snprintf(buf, sizeof buf, "%i \"%s\" %g %g %g", prio, c.arg(1).toString().c_str(), double(dry), double(wet), double(fade));
                clientCommands_.push_back({"reverb", buf});
            } else {
                std::snprintf(buf, sizeof buf, "%i %g", prio, double(n > 1 ? c.arg(1).asFloat() : 0.0f));
                clientCommands_.push_back({"deactivatereverb", buf});
            }
            return Value();
        });
    }
    // setexpfog(density, r, g, b, time) (0x4f5630 -> the shared 0x4f53f0): exactly 5 arguments, density in (0, 1) (error 0x585b8c), then the
    // shared colour / time checks; sends "fog 0 1 <density> <r> <g> <b> <time*1000>" (the client takes a third value < 1 as the exponential
    // density: FogState::commandExp, R_SetFog arg7). The shared sender (0x4f5512) skips the command and the
    // AI sight update when the global 0x1c61048 is 2. That global is the level-start state (1 + whether a savegame stream is being
    // read, set at 0x4d99cb, cleared at 0x4da5c6 when the spawn ends): 2 only while a level is restored from a save. A restore does not run
    // main() again (the fog and the AI sight limit come from the save, savestate.cpp), so the skip is never reachable here.
    vm_.registerBuiltin("setexpfog", [this](CallContext& c) {
        if (c.args.size() != 5) throw std::runtime_error("Incorrect number of parameters\n");
        const float d = c.arg(0).asFloat(), r = c.arg(1).asFloat(), g = c.arg(2).asFloat(), b = c.arg(3).asFloat(), t = c.arg(4).asFloat();
        if (!fogDensityValid(d)) throw std::runtime_error("setExpFog: distance must be greater than 0 and less than 1");
        if (const std::string e = fogArgError("setExpFog", 0.0f, 1.0f, r, g, b, t); !e.empty()) throw std::runtime_error(e);
        char buf[160];
        std::snprintf(buf, sizeof buf, "%g %g %g %g %g %g %.0f", 0.0, 1.0, double(d), double(r), double(g), double(b), double(t * 1000.0f));
        clientCommands_.push_back({"fog", buf});
        fogConfig_ = buf;
        // 0x4e96e0 on "0 1 <density> ...": only a density of 1 or more sets the AI sight limit ((1 - 0) * 0.828)^2; a valid density is < 1,
        // so the limit is always cleared here.
        fogSightSq_ = d >= 1.0f ? 0.828f * 0.828f : 3.4028235e38f;
        return Value();
    });
    // setculldist(distance) (0x4f5700): exactly 1 argument; configstring 8 = "%g" (the renderer's far cull distance). Consumer: client
    // 0x4a56d0 -> R_SetCullDist (gfx dll 0x1000ab00) -> farPlaneDistance (fog.h, docs/spec/render-hints.md); read via World::cullDist().
    vm_.registerBuiltin("setculldist", [this](CallContext& c) {
        if (c.args.size() != 1) throw std::runtime_error("Incorrect number of parameters\n");
        cullDist_ = c.arg(0).asFloat();
        return Value();
    });
    // soundexists(alias) (0x4ef380 -> 0x428320): is there a sound alias of that name (hash lookup, case-insensitive).
    vm_.registerBuiltin("soundexists", [this](CallContext& c) { return Value(soundExists(c.arg(0).toString())); });
    // setshadowhint(name) (0x4ef700): replaces the entity state bits 0x2000..0xe000 by the hint's value (shadowHintBits in fog.h); an unknown
    // name is the script error 0x587058. Render only: the bits are stored in Entity::shadowHint.
    // Consumers: the client maps the bits to refEntity render flags (0x4c1e2a, 0x4aacb0) and the gfx dll's shadow-caster selection
    // scores them (shadowCasterScore in fog.h, docs/spec/render-hints.md). No shadow pass here. The bits are part of the entity state the
    // original writes whole with the entity, so they travel with a save (save format 19, savestate.cpp).
    vm_.registerBuiltin("setshadowhint", [this](CallContext& c) {
        Entity* e = entityOf(c.self);
        if (!e) throw std::runtime_error("setshadowhint: not an entity");
        uint32_t bits = 0;
        if (!shadowHintBits(c.arg(0).toString(), bits))
            throw std::runtime_error("setshadowhint argument must be \"normal\", \"never\", \"high_priority\", \"low_priority\", \"always\", or \"receiver\".");
        e->shadowHint = bits;
        return Value();
    });
    // savegame / savegamenocommit / commitsave / issaverecentlyloaded / issavesuccessful: src/game/savestate.cpp.
    // Proven no-ops: playrumble 0x4f8bf0, stoprumble 0x4f8c10, playrumbleonpos 0x4f8b20 and giveachievement 0x4f8b50 are each a single
    // `ret` (byte c3) in CoD2SP_s.exe 1.3; the arguments are not even read (the interpreter drops them).
    vm_.registerBuiltin("stoprumble", [](CallContext&) { return Value(); });
    vm_.registerBuiltin("playrumble", [](CallContext&) { return Value(); });
    vm_.registerBuiltin("playrumbleonpos", [](CallContext&) { return Value(); });
    vm_.registerBuiltin("playlooprumble", [](CallContext&) { return Value(); }); // 0x4f8c00: a single `ret` as well
    vm_.registerBuiltin("giveachievement", [](CallContext&) { return Value(); });
    // setcullfog(near, far, r, g, b, time) (0x4f5580 -> 0x4f53f0): exactly 6 arguments, then the fogArgError checks; sends
    // "fog <near> <far> 1 <r> <g> <b> <time*1000>" (format "%g %g %g %g %g %g %.0f" 0x585bd4). Same 0x1c61048 skip as setexpfog (never reachable here).
    vm_.registerBuiltin("setcullfog", [this](CallContext& c) {
        if (c.args.size() != 6) throw std::runtime_error("Incorrect number of parameters\n");
        const float nr = c.arg(0).asFloat(), fr = c.arg(1).asFloat(), r = c.arg(2).asFloat(), g = c.arg(3).asFloat(), b = c.arg(4).asFloat(),
                    t = c.arg(5).asFloat();
        if (const std::string e = fogArgError("setCullFog", nr, fr, r, g, b, t); !e.empty()) throw std::runtime_error(e);
        char buf[160];
        std::snprintf(buf, sizeof buf, "%g %g %g %g %g %g %.0f", double(nr), double(fr), 1.0, double(r), double(g), double(b), double(t * 1000.0f));
        clientCommands_.push_back({"fog", buf});
        fogConfig_ = buf;
        const float lim = (fr - nr) * 0.828f + nr;
        fogSightSq_ = lim * lim; // 0x4e96e0: the AI sight limit of linear fog (0x1c61038)
        return Value();
    });
    // MP: the call is also queued for the network server, which sends it to every client as a temporary event entity (event 0xb3 for
    // playSound, 0xb4 for playSoundAsMaster) at the entity's origin, truncated to whole units (the entity allocator 0x811efc4);
    // docs/spec/net.md section 13 "Script sound events", docs/spec/mp-chat.md "Quick messages".
    auto queueEntitySound = [this, originOf](const CallContext& c, bool master) {
        if (!mp_ || mpRemote_ || c.argc() < 1) return;
        const auto o = originOf(c);
        if (!o) return;
        const std::string alias = c.arg(0).toString();
        if (alias.empty()) return;
        const Vec3 at{std::trunc((*o)[0]), std::trunc((*o)[1]), std::trunc((*o)[2])};
        const int stamp = soundStamp();
        const Entity* self = entityOf(c.self);
        mp_->entitySounds.push_back({alias, at, master, stamp});
        mp_->entitySounds.back().speaker = self && self->isPlayer ? mpClientOf(*self) : -1;
        if (mp_->entitySounds.size() > 512) mp_->entitySounds.erase(mp_->entitySounds.begin(), mp_->entitySounds.begin() + 256);
        ArchivedEvent ev{ArchivedEvent::ScriptSound, alias, {}, at};
        ev.shooter = master ? 1 : 0;
        ev.owner = self ? self->number : -1;
        ev.surface = stamp;
        mpArchiveEvent(std::move(ev)); // the killcam replays it (docs/spec/mp-hud.md "Script sounds in the killcam")
    };
    // MP: while the listen server's own client watches a killcam, the live script sounds are not heard (the replay plays the archived ones).
    auto killcamMuted = [this] { return mp_ && !mpRemote_ && mpLocalInKillcam(); };
    vm_.registerBuiltin("playsound", [this, originOf, queueEntitySound, killcamMuted](CallContext& c) {
        if (c.argc() > 0) noteSound(c.arg(0).toString());
        queueEntitySound(c, false);
        const auto o = originOf(c);
        // MP: only the local client's own entity is heard without a position (docs/spec/mp-hud.md).
        const bool local = c.self.isObject() && entityOf(c.self) && entityOf(c.self)->isPlayer && (!mp_ || entityOf(c.self) == player_);
        // 0x4ef2c0..0x4ef35b queues the alias on the entity itself (G_AddEvent 0x4d8020); the client plays it (0x4bb5ea..0x4bb69e -> 0x4a3610 /
        // 0x4a3660 -> 0x4423d0) with the entity number as the slot owner, so the entity's channel replaces its own previous sound.
        const Entity* self = entityOf(c.self);
        if (killcamMuted() && c.args.size() < 2) return Value(); // a notify still needs its sound's end
        float seconds = 0;
        startSound(audio::soundVariantName(c.arg(0).toString(), soundStamp()), local || !o ? nullptr : &*o, self ? self->number : -1, &seconds);
        // 0x4ef230: a second argument is the notify, a third the integer flag of the request.
        if (c.args.size() > 1 && c.self.isObject())
            requestSoundNotify(c.self.asObject(), c.arg(1).toString(), c.arg(0).toString(), c.args.size() > 2 && c.arg(2).asInt() != 0, seconds);
        return Value();
    });
    vm_.registerBuiltin("playsoundasmaster", [this, originOf, queueEntitySound, killcamMuted](CallContext& c) {
        if (c.argc() > 0) noteSound(c.arg(0).toString());
        queueEntitySound(c, true);
        const auto o = originOf(c);
        const Entity* self = entityOf(c.self);
        if (killcamMuted() && c.args.size() < 2) return Value();
        float seconds = 0;
        startSound(audio::soundVariantName(c.arg(0).toString(), soundStamp()), o ? &*o : nullptr, self ? self->number : -1, &seconds);
        if (c.args.size() > 1 && c.self.isObject())
            requestSoundNotify(c.self.asObject(), c.arg(1).toString(), c.arg(0).toString(), c.args.size() > 2 && c.arg(2).asInt() != 0, seconds);
        return Value();
    });
    vm_.registerBuiltin("playlocalsound", [this](CallContext& c) {
        if (c.argc() > 0) noteSound(c.arg(0).toString());
        startSound(c.arg(0).toString(), nullptr);
        return Value();
    });
    vm_.registerBuiltin("playloopsound", [this](CallContext& c) {
        if (c.argc() > 0) noteSound(c.arg(0).toString());
        if (!c.self.isObject()) return Value();
        const auto obj = c.self.asObject();
        // 0x4ef3f0 only stores the alias' configstring index in the entity state (ent+6) and clears flag bit 0 of ent+0xa2; the
        // client keeps one running loop, so the same alias again does not restart it.
        const std::string alias = c.arg(0).toString();
        if (const Value h = obj->get("$loopsound"); h.isNumber()) {
            if (obj->get("$loopalias").toString() == alias) return Value();
            stopSound(h.asInt());
        }
        const auto o = loopSoundOrigin(obj); // the origin, plus the submodel centre for a brush model (0x4aaf90)
        obj->set("$loopsound", Value(int32_t(startSound(alias, o ? &*o : nullptr))));
        obj->set("$loopalias", Value(alias));
        return Value();
    });
    vm_.registerBuiltin("stoploopsound", [this](CallContext& c) {
        if (!c.self.isObject()) return Value();
        const auto obj = c.self.asObject();
        if (const Value h = obj->get("$loopsound"); h.isNumber()) stopSound(h.asInt());
        obj->set("$loopsound", Value());
        obj->set("$loopalias", Value());
        return Value();
    });
    // Fade seconds (argument `i`, default 0) as milliseconds, truncated like the configstring time (0x4f3800: x1000 via 0x565994).
    auto fadeMs = [](const CallContext& c, size_t i) { return c.args.size() > i ? int(c.arg(i).asFloat() * 1000.0f) : 0; };
    // soundfade(volume [, time]) (0x4f3520): sends every client "snd_fade <volume> <ms>"; ms is 0 without the time argument.
    vm_.registerBuiltin("soundfade", [this, fadeMs](CallContext& c) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%f %i", double(c.arg(0).asFloat()), fadeMs(c, 1));
        clientCommands_.push_back({"snd_fade", buf});
        return Value();
    });
    // ambientplay(alias [, fade]) (0x4f3800): 1 or 2 arguments; errors for an empty alias, a negative fade and an unknown
    // alias. The original publishes configstring 3 "n\<alias>\t\<levelTime + fade ms>" and the client starts the ambient
    // loop. The configstring is modelled as client commands ambient_play <alias> <fade ms> (client 0x443080: a new alias fades the old track out and itself in, the same alias is kept).
    vm_.registerBuiltin("ambientplay", [this, fadeMs](CallContext& c) {
        if (c.args.size() < 1 || c.args.size() > 2) throw std::runtime_error("Incorrect number of parameters\n");
        const std::string alias = c.arg(0).toString();
        if (alias.empty())
            throw std::runtime_error("ambientPlay: alias name cannot be the empty string... use stop or fade version\n");
        if (c.args.size() == 2 && c.arg(1).asFloat() < 0) throw std::runtime_error("ambientPlay: fade time must be >= 0\n");
        if (!soundExists(alias)) throw std::runtime_error("unknown sound alias '" + alias + "'");
        clientCommands_.push_back({"ambient_play", alias + " " + std::to_string(fadeMs(c, 1))});
        ambientConfig_ = "n\\" + alias + "\\t\\" + std::to_string(timeMs() + fadeMs(c, 1));
        return Value();
    });
    // ambientstop([fade]) (0x4f3930): negative fade is an error; configstring 3 "t\<levelTime + fade ms>", which the SP client ignores
    // (0x44308e): no client command is sent. A network client reads the configstring (docs/spec/sound.md "Ambient on a network client").
    vm_.registerBuiltin("ambientstop", [this, fadeMs](CallContext& c) {
        if (c.args.size() > 1) throw std::runtime_error("Incorrect number of parameters\n");
        if (c.args.size() == 1 && c.arg(0).asFloat() < 0) throw std::runtime_error("ambientStop: fade time must be >= 0\n");
        ambientConfig_ = "t\\" + std::to_string(timeMs() + fadeMs(c, 0));
        return Value();
    });
    // musicplay(alias) (0x4f3400): unknown alias is a script error; sends the client "mu_play <alias>".
    vm_.registerBuiltin("musicplay", [this](CallContext& c) {
        const std::string alias = c.arg(0).toString();
        if (!soundExists(alias)) throw std::runtime_error("unknown sound alias '" + alias + "'");
        clientCommands_.push_back({"mu_play", alias});
        return Value();
    });
    // musicstop([fade seconds]) (0x4f3470): sends the client "mu_stop <ms>" with ms = int(fade * 1000 + 0.5); negative is an error.
    vm_.registerBuiltin("musicstop", [this](CallContext& c) {
        if (c.args.size() > 1) throw std::runtime_error("Incorrect number of parameters\n");
        int ms = 0;
        if (c.args.size() == 1) {
            const float f = c.arg(0).asFloat() * 1000.0f;
            ms = int(f + 0.5f);
            if (ms < 0) throw std::runtime_error("musicStop: fade time must be >= 0\n");
        }
        clientCommands_.push_back({"mu_stop", std::to_string(ms)});
        return Value();
    });
}

} // namespace iw2::game
