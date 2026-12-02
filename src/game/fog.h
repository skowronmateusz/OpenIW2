// World fog (script setcullfog -> server command "fog" -> client 0x4a5770 -> gfx dll R_SetFog 0x1000bb90 / R_SetFogTransition 0x1000bc20,
// per-frame blend 0x100244d0, constants 0x10034db0 + lib/fogcalc.hlsl).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>

namespace iw2::game {

// Argument validation of the shared fog script command 0x4f53f0 (setCullFog 0x4f5580 calls it with the script's near / far / r / g / b / time,
// setExpFog 0x4f5630 with near 0, far 1). Returns the script error text (strings 0x585c8c, 0x585c58, 0x585c18, 0x585bec; "%s" is the
// command name) or an empty string. The checks run in this order; plain float compares against 0.0 / 1.0 (0x591e00, 0x591e20).
inline std::string fogArgError(const char* name, float nearD, float farD, float r, float g, float b, float timeSec) {
    const std::string n = name;
    if (nearD < 0.0f) return n + ": near distance must be >= 0";
    if (farD <= nearD) return n + ": near distance must be less than far distance";
    for (float c : {r, g, b})
        if (c < 0.0f || c > 1.0f) return n + ": red/green/blue color components must be in the range [0, 1]";
    if (timeSec < 0.0f) return n + ": transition time must be >= 0 seconds";
    return {};
}
// setExpFog's own density check (0x4f5697..0x4f56ca, string 0x585b8c): the density must be > 0 and < 1.
inline bool fogDensityValid(float density) { return density > 0.0f && density < 1.0f; }
// setshadowhint (0x4ef700): the entity-state bits 0x2000..0xe000 per argument string (script strings 0x1c7f0a6 "normal" -> 0,
// 0x1c7f132 "never" -> 0x2000, 0x1c7f134 "low_priority" -> 0x4000, 0x1c7f136 "high_priority" -> 0x6000, 0x1c7f130 "always" -> 0x8000,
// 0x1c7f138 "receiver" -> 0xa000). Any other string is a script error (0x587058).
inline bool shadowHintBits(const std::string& s, uint32_t& bits) {
    static const struct { const char* n; uint32_t b; } k[] = {{"normal", 0},       {"never", 0x2000},   {"low_priority", 0x4000},
                                                               {"high_priority", 0x6000}, {"always", 0x8000}, {"receiver", 0xa000}};
    for (const auto& e : k)
        if (s == e.n) return bits = e.b, true;
    return false;
}

// Far-plane distance of the renderer (gfx dll 0x1000aaa0, exe export slot 0x617af0; set from configstring 8 by 0x1000ab00): the r_zfar
// dvar when nonzero, else the linear fog far distance while a linear fog is active, else 0; then the larger of that and the setculldist
// value. 0 = no far plane. Only record type 1 (linear) counts: an exponential fog gives no distance. r_zfar defaults to 0 (0x1000ad7e).
// The plane culls by depth along the view direction (see FxSystem::beyondFar), it is not the projection far clip.
inline float farPlaneDistance(bool linearFogActive, float fogFar, float rZfar, float cullDist) {
    float d = rZfar != 0.0f ? rZfar : (linearFogActive ? fogFar : 0.0f);
    return std::max(d, cullDist);
}
// Shadow-caster score of the gfx dll's selection (0x10028150): distance / largest bounds extent, scaled by the entity hint (always 0,
// high_priority x0.25, low_priority x4); never and the receiver-less skip rules live in the caller. Lower scores win (top 24).
inline float shadowCasterScore(uint32_t hintBits, float dist, float maxExtent) {
    if (hintBits == 0x8000) return 0.0f;
    const float s = dist / maxExtent;
    return hintBits == 0x6000 ? s * 0.25f : hintBits == 0x4000 ? s * 4.0f : s;
}

// Colour of the fixed-function fog stage (gfx dll 0x10035050, called from the state setters 0x10034db0, 0x10039d4b, 0x1003a0dc with
// argument 0 or, for one pass kind, 2): black (alpha 0xff) when the argument is 2, or when the pass's blend state word 0 (material file
// +0x2c, cached at 0x10744c00) has the destination blend field (mask 0xf0) equal to One (0x20); otherwise the scene fog colour
// (0x1070c4c8). With a One destination the fog therefore only scales the source colour (lerp(black, c, f) = c * f) and an additive
// surface fades out with distance instead of turning fog coloured. Returns false for "use the scene colour".
inline bool fogColorIsBlack(uint32_t stateWord0, int arg = 0) { return arg == 2 || (arg == 0 && (stateWord0 & 0xf0u) == 0x20u); }

struct FogParams {
    bool active = false;
    bool exponential = false; // R_SetFog type != 1 (client 0x4a5770: third value < 1 is the density)
    float density = 0;
    float nearDist = 0, farDist = 0;
    uint8_t color[3] = {0, 0, 0}; // 0..255, rounded from the command's 0..1 floats (0x4a5870: * 255, fistp)
};

// Shader constants (0x10034e5f..): scale = -1 / (far - near), shift = far / (far - near); linear factor = dist * scale + shift,
// clamped to 0..1 by the hardware fog register; out = lerp(fogColor, color, factor), dist = radial eye distance.
struct FogConsts {
    float scale = 0, shift = 1;
    float exponent = 0; // fogConsts[FOG_EXPONENT] = -density (0x10034db0: _DAT_1070c1c8 = -[+0x16bfc4]); nonzero selects Fog_ExponentialFactor
    bool exponential = false;
    float color[3] = {0, 0, 0};
    bool active = false;
};

class FogState {
public:
    // "fog <near> <far> <1> <r> <g> <b> <ms>" handled at the client time nowMs (0x4a5770: R_SetFog + transition from nowMs for ms).
    void command(float nearD, float farD, float r, float g, float b, int ms, int64_t nowMs) { set(false, 0, nearD, farD, r, g, b, ms, nowMs); }
    // Exponential fog: "fog <near> <far> <density> ..." with density < 1 (setexpfog sends "fog 0 1 <density> r g b ms").
    void commandExp(float density, float r, float g, float b, int ms, int64_t nowMs) { set(true, density, 0, 1, r, g, b, ms, nowMs); }
    void clear() { *this = FogState{}; }
    // The selected fog record (the transition target). A savegame stores it (the original archives its fog records and the selected
    // index, not the running blend: the gfx dll's transition start and length live outside the 0xa0 record bytes that 0x1000bca0
    // passes to the stream); restore() makes it the current fog at once. Since save format 19 openiw2 also stores a blend that is still
    // running (source record, start and end as offsets from the save time), so a load resumes it instead of jumping to the target
    // (an openiw2 choice, docs/spec/savegame.md "Fog transition").
    const FogParams& target() const { return to_; }
    const FogParams& source() const { return from_; }
    int64_t startMs() const { return start_; }
    int64_t endMs() const { return end_; }
    bool transitioning(int64_t nowMs) const { return to_.active && nowMs < end_; }
    void restore(const FogParams& p, int64_t nowMs) {
        from_ = to_ = p;
        start_ = end_ = nowMs;
    }
    // A blend running at save time: from -> to over [startMs, endMs) (times on the same clock as nowMs of current()).
    void restoreTransition(const FogParams& from, const FogParams& to, int64_t startMs, int64_t endMs) {
        from_ = from;
        to_ = to;
        start_ = startMs;
        end_ = std::max(endMs, startMs);
    }

    // Blend of 0x100244d0: t = (now - start) / (end - start) clamped, near / far / density lerped as floats, colour bytes lerped.
    FogParams current(int64_t nowMs) const {
        if (!to_.active) return {};
        if (nowMs >= end_) return to_;
        const float t = std::clamp(float(nowMs - start_) / float(std::max<int64_t>(end_ - start_, 1)), 0.0f, 1.0f);
        FogParams p;
        p.active = true;
        p.nearDist = (to_.nearDist - from_.nearDist) * t + from_.nearDist;
        p.farDist = (to_.farDist - from_.farDist) * t + from_.farDist;
        p.exponential = to_.exponential;
        p.density = (to_.density - from_.density) * t + from_.density;
        for (int i = 0; i < 3; ++i)
            p.color[i] = uint8_t(float(int(to_.color[i]) - int(from_.color[i])) * t + float(from_.color[i])); // truncated (0x1010ac88)
        return p;
    }
    FogConsts consts(int64_t nowMs) const {
        const FogParams p = current(nowMs);
        FogConsts c;
        if (p.active && p.exponential) {
            c.active = c.exponential = true;
            c.exponent = -p.density;
            for (int i = 0; i < 3; ++i) c.color[i] = float(p.color[i]) / 255.0f;
            return c;
        }
        if (!p.active || p.farDist <= p.nearDist) return c;
        const float s = 1.0f / (p.farDist - p.nearDist);
        c.active = true;
        c.scale = -s;
        c.shift = s * p.farDist;
        for (int i = 0; i < 3; ++i) c.color[i] = float(p.color[i]) / 255.0f;
        return c;
    }

private:
    // 0x100244fa: a current state of another type (no fog included) takes the target at once.
    void set(bool exponential, float density, float nearD, float farD, float r, float g, float b, int ms, int64_t nowMs) {
        from_ = current(nowMs);
        to_.active = true;
        to_.exponential = exponential;
        to_.density = density;
        to_.nearDist = nearD;
        to_.farDist = farD;
        const float v[3] = {r, g, b};
        for (int i = 0; i < 3; ++i) to_.color[i] = uint8_t(std::clamp(std::nearbyint(v[i] * 255.0f), 0.0f, 255.0f));
        start_ = nowMs;
        end_ = nowMs + ms;
        if (!from_.active || from_.exponential != exponential) end_ = start_;
    }
    FogParams from_, to_;
    int64_t start_ = 0, end_ = 0;
};


// The fog "server command" of the script builtins as a configstring (12): "<near> <far> <1 or density> <r> <g> <b> <ms>", the string
// World::fogConfig keeps and a network server announces. Returns false for an empty or unreadable string.
inline bool fogCommandParse(const std::string& cs, float& nearD, float& farD, float& one, float& r, float& g, float& b, int& ms) {
    std::istringstream a(cs);
    float msf = 0;
    if (!(a >> nearD >> farD >> one >> r >> g >> b >> msf)) return false;
    ms = int(msf);
    return true;
}
// Applies one fog command (the text after "fog ") to a client fog state: a third value of 1 or more is a linear fog, below 1 the
// exponential density (client 0x4a5770).
inline bool fogCommandApply(FogState& st, const std::string& arg, int64_t nowMs) {
    float nearD = 0, farD = 0, one = 1, r = 0, g = 0, b = 0;
    int ms = 0;
    if (!fogCommandParse(arg, nearD, farD, one, r, g, b, ms)) return false;
    if (one >= 1.0f) st.command(nearD, farD, r, g, b, ms, nowMs);
    else st.commandExp(one, r, g, b, ms, nowMs);
    return true;
}
// A network client's fog: the server keeps the last fog command in configstring 12 (gamestate and later changes), and the client of
// a joined game never runs the level script, so this is its only source. update() applies the string when it differs from the one
// applied for this level; reset() on a level change (the next level's fog may be the same text).
class FogConfigTracker {
public:
    void reset() { last_.clear(); }
    bool update(const std::string& configstring, FogState& st, int64_t nowMs) {
        if (configstring == last_) return false;
        last_ = configstring;
        return !configstring.empty() && fogCommandApply(st, configstring, nowMs);
    }
private:
    std::string last_;
};

inline std::string fogSummary(const FogConsts& c) {
    if (!c.active) return "off";
    std::ostringstream o;
    if (c.exponential) o << "exponential density " << -c.exponent;
    else o << "linear scale " << c.scale << " shift " << c.shift;
    o << " rgb " << c.color[0] << "," << c.color[1] << "," << c.color[2];
    return o.str();
}

} // namespace iw2::game
