// Enhanced rendering mode (docs/render-enhanced.md): an openiw2 addition with no counterpart in the original. The default renderer
// keeps the original look; r_enhanced 1 selects a separate set of pipelines (16-bit float scene target, dynamic sun shadows, tone
// mapping, bloom, auto exposure, EDR output). This header holds the pure maths of that mode so it can be tested without a GPU; the
// shaders in apps/iw2view/shaders_enhanced.metal.inc implement the same formulas.
#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "game/viewprojection.h"

namespace iw2::game {

// ---- settings ----------------------------------------------------------------------------------------------------------------------

// Sun shadow quality: map size and cascade count (docs/render-enhanced.md "Sun shadows").
struct SunShadowQuality {
    int resolution = 0;  // texels per side of one cascade, 0 = off
    int cascades = 0;    // 1 or 2
    float radius[2] = {0.0f, 0.0f}; // world units covered around the camera by each cascade (sphere radius)
    int pcfTaps = 0;     // receiver filter taps
};

inline SunShadowQuality sunShadowQuality(int level) {
    switch (level) {
        case 1: return {1024, 1, {1200.0f, 0.0f}, 4};
        case 2: return {2048, 1, {1600.0f, 0.0f}, 8};
        case 3: return {2048, 2, {700.0f, 2800.0f}, 12};
        default: return {};
    }
}

// World (static) sun shadow cascades: the world and static models, cached and re-rendered only when the camera has moved a quarter
// of a cascade's radius (docs/render-enhanced.md "World sun shadows").
struct WorldShadowQuality {
    int resolution = 0;
    int cascades = 0;
    float radius[3] = {0.0f, 0.0f, 0.0f};
    int pcfTaps = 0;
};

inline WorldShadowQuality worldShadowQuality(int level) {
    switch (level) {
        case 1: return {2048, 2, {1100.0f, 4500.0f, 0.0f}, 8};
        case 2: return {2048, 3, {700.0f, 2400.0f, 8000.0f}, 12};
        default: return {};
    }
}

// The centre of a cached cascade: the camera position snapped to a world grid of a quarter radius in x and y (z keeps the camera
// height), so the cascade is re-rendered only when that snapped point changes.
inline std::array<float, 3> cascadeCentre(const float cam[3], float radius) {
    const float step = radius * 0.25f;
    return {std::round(cam[0] / step) * step, std::round(cam[1] / step) * step, std::round(cam[2] / step) * step};
}

// Depth reach towards the sun that keeps every caster of a world box in the map: the box's extent along the sun direction beyond
// the cascade centre, at least `minimum`.
inline float casterReachForBounds(const float towardsSun[3], const float centre[3], const float mins[3], const float maxs[3], float minimum) {
    float reach = minimum;
    for (int k = 0; k < 8; ++k) {
        const float p[3] = {(k & 1) ? maxs[0] : mins[0], (k & 2) ? maxs[1] : mins[1], (k & 4) ? maxs[2] : mins[2]};
        const float d = (p[0] - centre[0]) * towardsSun[0] + (p[1] - centre[1]) * towardsSun[1] + (p[2] - centre[2]) * towardsSun[2];
        reach = std::max(reach, d);
    }
    return reach;
}

struct EnhancedSettings {
    bool enabled = false;    // r_enhanced (latched when the renderer starts)
    int preset = 1;          // r_enhPreset: 0 low, 1 medium, 2 high, 3 ultra (high plus ray-traced global illumination), 4 custom
    bool tonemap = true;     // r_enhTonemap: highlight shoulder instead of the clip at 1
    bool bloom = true;       // r_enhBloom: bloom of the light above display white (the original glow chain stays)
    bool autoExposure = true; // r_enhAutoExposure
    bool edr = true;         // r_enhEdr: extended dynamic range output on displays that support it
    int sunShadows = 2;      // r_enhSunShadows: 0 off, 1 low, 2 medium, 3 high (sunShadowQuality)
    int worldShadows = 1;    // r_enhWorldShadows: 0 off, 1 two cascades, 2 three cascades (worldShadowQuality)
    bool ao = true;          // r_enhAO: ground-truth ambient occlusion on the baked / probe light
    float aoStrength = 0.7f; // r_enhAOStrength (0..1)
    bool contactShadows = true; // r_enhContactShadows: short screen-space rays towards the sun
    bool taa = true;         // r_enhTAA: temporal anti-aliasing (jittered projection, motion vectors, history clamp)
    bool ggx = true;         // r_enhGGX: GGX sun specular and reflections from the spec / gloss maps
    float specScale = 1.0f;  // r_enhSpecScale (0..4)
    float envScale = 0.35f;  // r_enhEnvScale: strength of the sky / screen-space reflections (0..2)
    bool ssr = true;         // r_enhSSR: screen-space reflections (needs TAA's history)
    bool lightShadows = true; // r_enhLightShadows: shadows of the dynamic (effect) lights, up to 4 lights
    bool mapLightSpec = true; // r_enhMapLightSpec: GGX specular from the map's baked light entities near the camera (diffuse stays baked)
    bool probes = true;      // r_enhProbes: local reflection cubes captured when the map loads (instead of the sky alone)
    float volumetric = 0.0f; // r_enhVolumetric: strength of the sun shafts (light scattered in the air, 0 = off, up to 2)
    int grade = 0;           // r_enhGrade: colour grade, 0 neutral, 1 period film (contrast, desaturation, warm shadows, grain)
    bool metalFx = false;    // r_enhMetalFX: MetalFX temporal anti-aliasing instead of ours (needs TAA on and a MetalFX GPU / build)
    bool rtShadows = true;   // r_enhRTShadows: ray-traced sun and lamp shadows of the moving objects (GPU family 9+)
    bool rtLightShadows = true; // r_enhRTLightShadows: ray-traced shadows of the effect lights (muzzle flashes, explosions; GPU family 9+)
    bool playerShadow = true; // r_enhPlayerShadow: a shadow-only body of the player (sun shadows, ray tracing), never drawn in the view
    bool rtBeyondView = true; // r_enhRTBeyondView: objects behind the camera (within kRtBeyondViewRange) in the ray tracing (CPU skinning)
    bool rtContactAO = true; // r_enhRTContactAO: ray-traced contact occlusion of the moving objects (GPU family 9+)
    bool rtGI = false;       // r_enhRTGI: ray-traced one-bounce indirect light of the moving objects (GPU family 9+; on in the ultra preset only)
    bool rtReflections = true; // r_enhRTReflections: ray-traced reflections on water and the reflective surfaces (GPU family 9+)
    bool rebake = false;     // r_enhRebake: our own lighting re-bake instead of the shipped lightmaps (docs/render-rebake.md; Metal ray tracing build only); no preset turns it on
    float renderScale = 1.0f; // r_enhRenderScale: scene resolution as a fraction of the 3D output, upscaled by MetalFX (0.5..1)
    bool dynRes = false;     // r_enhDynRes: MetalFX's render scale follows the GPU frame time, r_enhRenderScale its upper bound
    float dynResFps = 60.0f; // r_enhDynResFps: the frame rate dynamic resolution aims for (0 = the display's refresh rate)
    float outputScale = 1.0f; // r_enhOutputScale: the 3D output (scene, anti-aliasing, post) as a fraction of the window (0.5..1); the HUD stays native
    float dof = 0.0f;        // r_enhDOF: depth of field while aiming down the sights (0 = off, 1 = default strength, up to 2)
    float motionBlur = 0.0f; // r_enhMotionBlur: motion blur amount (0 = off, 1 = one frame of motion)
    bool gridPerPixel = true; // r_enhGridPerPixel: light-grid lattice per model instead of one sample
    int motionDebug = 0;     // r_enhMotionDebug: 1 shows the motion vectors, 2 the AO (red) / contact shadow (green) image
    float bloomIntensity = 0.06f; // r_enhBloomIntensity
    float exposureBias = 0.0f;    // r_enhExposureBias (EV)
};

// ---- quality presets (r_enhPreset, docs/render-enhanced.md "Presets") -------------------------------------------------------------
// Our own design. r_enhPreset is 0 low, 1 medium, 2 high, 3 ultra or 4 custom. Every option of the Enhanced graphics page holds a
// concrete value: picking low..ultra writes that preset's value into each of them, and changing one of them by hand makes the preset
// custom (the options keep their values). A config written before this design may hold -1 ("as the preset") or nothing: on load
// such an option takes the value of the preset saved with it, so the picture of that config stays the same.
constexpr int kEnhPresetCustom = 4;
constexpr int kEnhPresetDefault = 1; // medium
struct EnhPresetOption {
    const char* cvar;
    std::array<const char*, 4> values; // low, medium, high, ultra
    // The value the option had while unset in a config written before it was part of the presets (nullptr: the preset's value).
    const char* unsetBefore = nullptr;
};
inline const std::vector<EnhPresetOption>& enhPresetOptions() {
    static const std::vector<EnhPresetOption> options = {
        {"r_enhSunShadows", {"1", "2", "3", "3"}},
        {"r_enhWorldShadows", {"0", "1", "2", "2"}},
        {"r_enhRTShadows", {"1", "1", "1", "1"}},
        {"r_enhPlayerShadow", {"1", "1", "1", "1"}},
        {"r_enhAO", {"0", "1", "1", "1"}},
        {"r_enhRTContactAO", {"1", "1", "1", "1"}},
        {"r_enhContactShadows", {"0", "1", "1", "1"}},
        {"r_enhTAA", {"0", "1", "1", "1"}},
        // MetalFX and its render resolution scale with the preset (needs TAA, so not in low; where the GPU or build has no MetalFX
        // the cvars have no effect and the scene is drawn at the window size). GPU times in docs/render-enhanced.md "Presets".
        {"r_enhMetalFX", {"0", "1", "1", "1"}, "0"},
        {"r_enhRenderScale", {"1", "0.5", "0.67", "0.67"}, "1"},
        // Dynamic resolution (docs/render-enhanced.md "Dynamic resolution"): on where the preset's render scale leaves it room to
        // go down (high, ultra); medium's 0.5 is already its lower bound. Off in a config written before it.
        {"r_enhDynRes", {"0", "0", "1", "1"}, "0"},
        // The 3D output below the window size (docs/render-enhanced.md "3D output scale"): a performance option, so a preset pick sets
        // it, but no preset lowers it (how soft it looks depends on the display's pixel density, which a preset does not know).
        {"r_enhOutputScale", {"1", "1", "1", "1"}},
        {"r_enhGGX", {"1", "1", "1", "1"}},
        {"r_enhSSR", {"0", "1", "1", "1"}},
        {"r_enhRTReflections", {"1", "1", "1", "1"}},
        {"r_enhLightShadows", {"0", "1", "1", "1"}},
        {"r_enhRTLightShadows", {"1", "1", "1", "1"}},
        {"r_enhRTGI", {"0", "0", "0", "1"}}, // ultra = high + ray-traced global illumination (where the GPU has ray tracing)
        {"r_enhRTBeyondView", {"1", "1", "1", "1"}},
        {"r_enhMapLightSpec", {"0", "1", "1", "1"}},
        {"r_enhProbes", {"0", "1", "1", "1"}},
        {"r_enhVolumetric", {"0", "0", "0.35", "0.35"}},
        {"r_enhBloom", {"1", "1", "1", "1"}},
        {"r_enhAutoExposure", {"0", "1", "1", "1"}},
    };
    return options;
}
// The page's taste options: not part of a preset. A pick leaves them as they are and changing one keeps the preset.
inline const std::array<const char*, 4>& enhTasteOptions() {
    static const std::array<const char*, 4> taste = {"r_enhGrade", "r_enhMotionBlur", "r_enhDOF", "r_enhEdr"};
    return taste;
}
inline bool enhNameIs(const char* a, const char* b) {
    for (; *a && *b; ++a, ++b)
        if (std::tolower(static_cast<unsigned char>(*a)) != std::tolower(static_cast<unsigned char>(*b))) return false;
    return *a == *b;
}
inline const EnhPresetOption* enhPresetOption(const char* cvar) {
    for (const EnhPresetOption& o : enhPresetOptions())
        if (enhNameIs(o.cvar, cvar)) return &o;
    return nullptr;
}
// A value that holds a number of 0 or more (an option's own value); "", -1 and text do not.
inline bool enhConcrete(const std::string& v) {
    if (v.empty()) return false;
    char* end = nullptr;
    const double d = std::strtod(v.c_str(), &end);
    return end != v.c_str() && d >= 0.0;
}
// The preset a value of r_enhPreset names: 0..4; unset, negative or text = medium.
inline int enhPresetFrom(const std::string& v) {
    if (!enhConcrete(v)) return kEnhPresetDefault;
    return std::clamp(int(std::atof(v.c_str())), 0, kEnhPresetCustom);
}
// The values an option takes from the preset (custom: medium's, for an option with no value of its own).
inline const char* enhPresetValue(int preset, const EnhPresetOption& o) {
    return o.values[size_t(preset >= 0 && preset < kEnhPresetCustom ? preset : kEnhPresetDefault)];
}
using EnhCvarWrites = std::vector<std::pair<std::string, std::string>>;
using EnhCvarGet = std::function<std::string(const char*)>;
// Picking preset 0..3: every option gets its value (custom writes nothing).
inline EnhCvarWrites enhPresetPick(int preset) {
    EnhCvarWrites w;
    if (preset < 0 || preset >= kEnhPresetCustom) return w;
    for (const EnhPresetOption& o : enhPresetOptions()) w.emplace_back(o.cvar, o.values[size_t(preset)]);
    return w;
}
// Every option holds the preset's value (compared as numbers, so "1" and "1.0" match).
inline bool enhPresetMatches(int preset, const EnhCvarGet& get) {
    if (preset < 0 || preset >= kEnhPresetCustom) return false;
    for (const EnhPresetOption& o : enhPresetOptions()) {
        const std::string v = get(o.cvar);
        if (!enhConcrete(v) || std::fabs(std::atof(v.c_str()) - std::atof(o.values[size_t(preset)])) > 1e-4) return false;
    }
    return true;
}
// A loaded config (migration): an option without a concrete value takes the saved preset's value; then, when a preset 0..3 is
// saved but an option differs from it, the preset becomes custom. r_enhRebake (no row, no preset) -1 becomes 0.
inline EnhCvarWrites enhPresetResolve(const EnhCvarGet& get) {
    EnhCvarWrites w;
    const int preset = enhPresetFrom(get("r_enhPreset"));
    if (!enhConcrete(get("r_enhPreset"))) w.emplace_back("r_enhPreset", std::to_string(preset));
    // A config with any enhanced setting saved was written by an earlier version: an option that joined the presets later had its
    // old default there while unset (a new profile has no enhanced setting at all and takes the preset's values).
    bool written = !get("r_enhanced").empty() || !get("r_enhPreset").empty();
    for (const EnhPresetOption& o : enhPresetOptions()) written = written || !get(o.cvar).empty();
    for (const char* t : enhTasteOptions()) written = written || !get(t).empty();
    for (const EnhPresetOption& o : enhPresetOptions())
        if (!enhConcrete(get(o.cvar))) w.emplace_back(o.cvar, written && o.unsetBefore && get(o.cvar).empty() ? o.unsetBefore : enhPresetValue(preset, o));
    if (const std::string r = get("r_enhRebake"); !r.empty() && !enhConcrete(r)) w.emplace_back("r_enhRebake", "0");
    const auto after = [&](const char* n) {
        for (auto it = w.rbegin(); it != w.rend(); ++it)
            if (enhNameIs(it->first.c_str(), n)) return it->second;
        return get(n);
    };
    if (preset != kEnhPresetCustom && !enhPresetMatches(preset, after)) w.emplace_back("r_enhPreset", std::to_string(kEnhPresetCustom));
    return w;
}
// After `name` was set (the menu page, a --cvar): r_enhPreset 0..3 writes the preset's values; an option set to a value other than
// the preset's makes the preset custom. `get` sees the new value.
inline EnhCvarWrites enhPresetAfterSet(const std::string& name, const EnhCvarGet& get) {
    if (enhNameIs(name.c_str(), "r_enhPreset")) return enhPresetPick(enhPresetFrom(get("r_enhPreset")));
    if (!enhPresetOption(name.c_str())) return {};
    const int preset = enhPresetFrom(get("r_enhPreset"));
    if (preset == kEnhPresetCustom || enhPresetMatches(preset, get)) return {};
    return {{"r_enhPreset", std::to_string(kEnhPresetCustom)}};
}

// The same on a cvar map whose names may differ in case (a profile's config.cfg, the menu store): a write replaces the entry of
// any case under the written name.
inline std::string enhMapGet(const std::map<std::string, std::string>& m, const char* n) {
    if (const auto it = m.find(n); it != m.end()) return it->second;
    for (const auto& [k, v] : m)
        if (enhNameIs(k.c_str(), n)) return v;
    return {};
}
inline void enhMapSet(std::map<std::string, std::string>& m, const std::string& n, const std::string& v) {
    for (auto it = m.begin(); it != m.end();) it = (it->first != n && enhNameIs(it->first.c_str(), n.c_str())) ? m.erase(it) : std::next(it);
    m[n] = v;
}
inline void enhMapApply(std::map<std::string, std::string>& m, const EnhCvarWrites& w) {
    for (const auto& [k, v] : w) enhMapSet(m, k, v);
}
// A loaded config: enhPresetResolve on the map.
inline void enhMapResolve(std::map<std::string, std::string>& m) {
    enhMapApply(m, enhPresetResolve([&](const char* n) { return enhMapGet(m, n); }));
    for (const char* n : {"r_enhPreset", "r_enhRebake"}) // the page's spelling for every entry it reads
        if (const std::string v = enhMapGet(m, n); !v.empty()) enhMapSet(m, n, v);
    for (const char* n : enhTasteOptions())
        if (const std::string v = enhMapGet(m, n); !v.empty()) enhMapSet(m, n, v);
    for (const EnhPresetOption& o : enhPresetOptions()) enhMapSet(m, o.cvar, enhMapGet(m, o.cvar));
}
// Setting `name` on the map, then what the preset rules write after it (enhPresetAfterSet).
inline void enhMapSetOption(std::map<std::string, std::string>& m, const std::string& name, const std::string& value) {
    const EnhPresetOption* o = enhPresetOption(name.c_str());
    std::string canonical = o ? o->cvar : enhNameIs(name.c_str(), "r_enhPreset") ? "r_enhPreset" : name; // the page's spelling
    for (const char* t : enhTasteOptions())
        if (enhNameIs(name.c_str(), t)) canonical = t;
    enhMapSet(m, canonical, value);
    enhMapApply(m, enhPresetAfterSet(canonical, [&](const char* n) { return enhMapGet(m, n); }));
}

// Reads the settings from a cvar lookup that returns "" for an unset cvar. An option without a concrete value (unset, or the -1 of
// an old config that was not resolved) has the preset's value; custom counts as medium there.
inline EnhancedSettings enhancedSettings(const std::function<std::string(const char*)>& rawGet) {
    EnhancedSettings s;
    const int base = enhPresetFrom(rawGet("r_enhPreset"));
    const auto get = [&](const char* n) {
        std::string v = rawGet(n);
        if (enhConcrete(v)) return v;
        if (const EnhPresetOption* o = enhPresetOption(n)) return std::string(enhPresetValue(base, *o));
        return v;
    };
    auto num = [&](const char* n, float& out) {
        const std::string v = get(n);
        if (v.empty()) return false;
        out = float(std::atof(v.c_str()));
        return out >= 0.0f;
    };
    float f = 0.0f;
    s.enabled = num("r_enhanced", f) && f != 0.0f;
    s.preset = base;
    if (num("r_enhTonemap", f)) s.tonemap = f != 0.0f;
    if (num("r_enhBloom", f)) s.bloom = f != 0.0f;
    if (num("r_enhAutoExposure", f)) s.autoExposure = f != 0.0f;
    if (num("r_enhEdr", f)) s.edr = f != 0.0f;
    if (num("r_enhSunShadows", f)) s.sunShadows = std::clamp(int(f), 0, 3);
    if (num("r_enhGridPerPixel", f)) s.gridPerPixel = f != 0.0f;
    if (num("r_enhWorldShadows", f)) s.worldShadows = std::clamp(int(f), 0, 2);
    if (num("r_enhAO", f)) s.ao = f != 0.0f;
    if (num("r_enhAOStrength", f)) s.aoStrength = std::clamp(f, 0.0f, 1.0f);
    if (num("r_enhContactShadows", f)) s.contactShadows = f != 0.0f;
    if (num("r_enhTAA", f)) s.taa = f != 0.0f;
    if (num("r_enhGGX", f)) s.ggx = f != 0.0f;
    if (num("r_enhSpecScale", f)) s.specScale = std::clamp(f, 0.0f, 4.0f);
    if (num("r_enhEnvScale", f)) s.envScale = std::clamp(f, 0.0f, 2.0f);
    if (num("r_enhSSR", f)) s.ssr = f != 0.0f;
    if (num("r_enhLightShadows", f)) s.lightShadows = f != 0.0f;
    if (num("r_enhMapLightSpec", f)) s.mapLightSpec = f != 0.0f;
    if (num("r_enhProbes", f)) s.probes = f != 0.0f;
    if (num("r_enhVolumetric", f)) s.volumetric = std::clamp(f, 0.0f, 2.0f);
    if (num("r_enhGrade", f)) s.grade = std::clamp(int(f), 0, 1);
    if (num("r_enhMotionBlur", f)) s.motionBlur = std::clamp(f, 0.0f, 2.0f);
    if (num("r_enhDOF", f)) s.dof = std::clamp(f, 0.0f, 2.0f);
    if (num("r_enhMetalFX", f)) s.metalFx = f != 0.0f;
    if (num("r_enhRenderScale", f)) s.renderScale = std::clamp(f, 0.5f, 1.0f);
    if (num("r_enhDynRes", f)) s.dynRes = f != 0.0f;
    if (num("r_enhDynResFps", f)) s.dynResFps = f > 0.0f ? std::clamp(f, 20.0f, 240.0f) : 0.0f;
    if (num("r_enhOutputScale", f)) s.outputScale = std::clamp(f, 0.5f, 1.0f);
    if (num("r_enhRTReflections", f)) s.rtReflections = f != 0.0f;
    if (num("r_enhRTShadows", f)) s.rtShadows = f != 0.0f;
    if (num("r_enhRTContactAO", f)) s.rtContactAO = f != 0.0f;
    if (num("r_enhRTLightShadows", f)) s.rtLightShadows = f != 0.0f;
    if (num("r_enhRTBeyondView", f)) s.rtBeyondView = f != 0.0f;
    if (num("r_enhRTGI", f)) s.rtGI = f != 0.0f;
    if (num("r_enhPlayerShadow", f)) s.playerShadow = f != 0.0f;
    if (num("r_enhRebake", f)) s.rebake = f != 0.0f; // no preset turns it on
    if (num("r_enhMotionDebug", f)) s.motionDebug = std::clamp(int(f), 0, 2);
    if (num("r_enhBloomIntensity", f)) s.bloomIntensity = std::clamp(f, 0.0f, 1.0f);
    if (const std::string v = get("r_enhExposureBias"); !v.empty()) s.exposureBias = std::clamp(float(std::atof(v.c_str())), -2.0f, 2.0f); // signed
    return s;
}

// The scene's sample count at the renderer start (docs/render-enhanced.md "Multisampling"): r_aaSamples, except in enhanced mode
// with TAA (MetalFX needs TAA, so it is covered too), which draws one sample: the temporal filter resolves the edges over frames,
// and multisampled RGBA16F targets are expensive. Like r_aaSamples it is fixed when the renderer starts: switching TAA on or off
// in the menu changes the sample count at the next start.
inline int enhancedSceneSamples(const EnhancedSettings& s, int aaSamples) { return s.enabled && s.taa ? 1 : aaSamples; }

// ---- tone mapping ------------------------------------------------------------------------------------------------------------------

// The scene is shaded in the original's display (gamma) encoding. The tone curve works on that encoding per channel: the identity up to
// the knee, so every value the original could show is shown unchanged, then an exponential shoulder that reaches `white`
// asymptotically with slope 1 at the knee (C1). SDR: white 1. EDR: white = the display headroom in the same encoding.
constexpr float kToneKnee = 0.8f;

inline float toneShoulder(float x, float knee, float white) {
    if (x <= knee) return x;
    const float span = white - knee;
    if (span <= 0.0f) return white;
    return knee + span * (1.0f - std::exp(-(x - knee) / span));
}

// sRGB transfer function (IEC 61966-2-1), extended past 1 with the same power segment (extended linear sRGB of the EDR swapchain).
inline float srgbToLinear(float c) {
    const float a = std::fabs(c);
    const float l = a <= 0.04045f ? a / 12.92f : std::pow((a + 0.055f) / 1.055f, 2.4f);
    return c < 0.0f ? -l : l;
}
inline float linearToSrgb(float l) {
    const float a = std::fabs(l);
    const float c = a <= 0.0031308f ? a * 12.92f : 1.055f * std::pow(a, 1.0f / 2.4f) - 0.055f;
    return l < 0.0f ? -c : c;
}

// The tone curve's white for a display: SDR 1; EDR the headroom (linear multiple of SDR white) in display encoding, capped.
inline float toneWhite(float headroomLinear) {
    if (headroomLinear <= 1.0f) return 1.0f;
    return linearToSrgb(std::min(headroomLinear, 16.0f));
}

// ---- auto exposure -----------------------------------------------------------------------------------------------------------------

// Exposure in EV (a factor of 2^ev on linear light). The target moves the frame's mean log2 luminance towards `keyLog2` by `strength`
// (0 = no adaptation, 1 = full), clamped to [minEv, maxEv] so readability does not suffer.
struct ExposureParams {
    float keyLog2 = -3.0f;   // calibrated on the original look (docs/render-enhanced.md "Auto exposure")
    float strength = 0.3f;
    float minEv = -0.4f, maxEv = 0.5f;
    float tauBrighten = 1.2f, tauDarken = 0.5f; // seconds (eyes adapt to darkness slower than to light)
};

inline float exposureTargetEv(float meanLog2Lum, const ExposureParams& p, float biasEv = 0.0f) {
    return std::clamp((p.keyLog2 - meanLog2Lum) * p.strength, p.minEv, p.maxEv) + biasEv;
}

// One step of exponential adaptation over dt seconds (frame-rate independent).
inline float adaptExposureEv(float current, float target, float dt, const ExposureParams& p) {
    const float tau = target > current ? p.tauBrighten : p.tauDarken;
    if (dt <= 0.0f || tau <= 0.0f) return dt > 0.0f ? target : current;
    return current + (target - current) * (1.0f - std::exp(-dt / tau));
}

// ---- bloom -------------------------------------------------------------------------------------------------------------------------

// Mip levels of the bloom chain for a scene of w x h: the first level is half size, each next one half again, down to about 8 pixels
// on the short side, at most 7 levels.
inline int bloomLevels(int w, int h) {
    int n = 0;
    for (int s = std::min(w, h) / 2; s >= 8 && n < 7; s /= 2) ++n;
    return std::max(n, 1);
}

// Soft-knee threshold on linear luminance: 0 below threshold - knee, quadratic through the knee, linear above (continuous).
inline float bloomWeight(float lum, float threshold, float knee) {
    const float soft = std::clamp(lum - threshold + knee, 0.0f, 2.0f * knee);
    const float curve = knee > 0.0f ? soft * soft / (4.0f * knee + 1e-5f) : 0.0f;
    const float w = std::max(curve, lum - threshold);
    return lum > 0.0f ? w / std::max(lum, 1e-5f) : 0.0f;
}

// ---- sun shadows -------------------------------------------------------------------------------------------------------------------

using Mat4c = std::array<float, 16>; // column-major, m[col * 4 + row], clip = M * world (Metal depth 0..1)

struct SunShadowFit {
    Mat4c viewProj{};
    float texelWorld = 0.0f; // world units per shadow texel
    float depthRange = 0.0f; // world units mapped to depth 0..1
};

// Orthographic sun view around a sphere (center, radius). The light looks along -towardsSun. The sphere's centre is snapped to whole
// texels in the light plane so the map does not shimmer when the camera moves; casters up to `casterReach` units beyond the sphere
// towards the sun are kept in the depth range.
inline SunShadowFit fitSunShadow(const float towardsSun[3], const float center[3], float radius, float casterReach, int resolution) {
    float f[3] = {-towardsSun[0], -towardsSun[1], -towardsSun[2]};
    const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (float& c : f) c /= fl > 0.0f ? fl : 1.0f;
    const float up0[3] = {std::fabs(f[2]) > 0.99f ? 1.0f : 0.0f, 0.0f, std::fabs(f[2]) > 0.99f ? 0.0f : 1.0f};
    float r[3] = {f[1] * up0[2] - f[2] * up0[1], f[2] * up0[0] - f[0] * up0[2], f[0] * up0[1] - f[1] * up0[0]};
    const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    for (float& c : r) c /= rl;
    const float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const float texel = 2.0f * radius / float(resolution);
    auto dot3 = [](const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    const float cx = std::floor(dot3(center, r) / texel) * texel, cy = std::floor(dot3(center, u) / texel) * texel;
    const float cz = dot3(center, f);
    const float zNear = cz - radius - casterReach, zFar = cz + radius;
    const float sx = 1.0f / radius, sz = 1.0f / (zFar - zNear);
    SunShadowFit out;
    Mat4c& m = out.viewProj;
    // row 0: (dot(p, r) - cx) / R; row 1: (dot(p, u) - cy) / R; row 2: (dot(p, f) - zNear) / (zFar - zNear); row 3: 1
    for (int k = 0; k < 3; ++k) {
        m[size_t(k * 4 + 0)] = r[k] * sx;
        m[size_t(k * 4 + 1)] = u[k] * sx;
        m[size_t(k * 4 + 2)] = f[k] * sz;
        m[size_t(k * 4 + 3)] = 0.0f;
    }
    m[12] = -cx * sx;
    m[13] = -cy * sx;
    m[14] = -zNear * sz;
    m[15] = 1.0f;
    out.texelWorld = texel;
    out.depthRange = zFar - zNear;
    return out;
}

inline std::array<float, 4> mulPoint(const Mat4c& m, const float p[3]) {
    std::array<float, 4> o{};
    for (int row = 0; row < 4; ++row) o[size_t(row)] = m[size_t(row)] * p[0] + m[size_t(4 + row)] * p[1] + m[size_t(8 + row)] * p[2] + m[size_t(12 + row)];
    return o;
}

// Fade of the dynamic shadow towards the edge of the last cascade (1 inside, 0 at the edge): the last 15 % of the radius.
inline float shadowEdgeFade(float distFromCenter, float radius) {
    const float start = radius * 0.85f;
    if (distFromCenter <= start) return 1.0f;
    return std::clamp(1.0f - (distFromCenter - start) / (radius - start), 0.0f, 1.0f);
}

// ---- per-pixel light grid ----------------------------------------------------------------------------------------------------------

// Lattice of light-grid points over a model's world box: the light grid's own nodes (32 x 32 x 64 units, world-aligned,
// docs/spec/lightgrid.md) that enclose the box, every k-th node per axis so there are at most 4 points per axis. Sampling at nodes
// lets the renderer cache the samples across frames; the fragment shader interpolates trilinearly between them, which is the grid's
// own interpolation (assets::LightGrid::sample).
struct ProbeLattice {
    int n[3] = {1, 1, 1};
    int node0[3] = {0, 0, 0}; // grid node index of point (0, 0, 0)
    int stride[3] = {1, 1, 1}; // nodes between points
    float origin[3] = {0, 0, 0};
    float step[3] = {1, 1, 1};
    int count() const { return n[0] * n[1] * n[2]; }
};

constexpr float kGridCell[3] = {32.0f, 32.0f, 64.0f};

inline ProbeLattice probeLattice(const float mins[3], const float maxs[3]) {
    ProbeLattice l;
    for (int a = 0; a < 3; ++a) {
        const int lo = int(std::floor(mins[a] / kGridCell[a]));
        int hi = int(std::ceil(maxs[a] / kGridCell[a]));
        if (hi <= lo) hi = lo + 1;
        const int cells = hi - lo;
        const int k = std::max(1, (cells + 2) / 3);
        l.n[a] = (cells + k - 1) / k + 1;
        l.node0[a] = lo;
        l.stride[a] = k;
        l.origin[a] = float(lo) * kGridCell[a];
        l.step[a] = float(k) * kGridCell[a];
    }
    return l;
}

// ---- ambient occlusion ----------------------------------------------------------------------------------------------------------------

// Ground-truth ambient occlusion (Jimenez et al. 2016), the cosine-weighted visible arc of one slice: n = the angle of the normal
// projected into the slice, from the view vector; h0 <= n <= h1 the horizon angles on both sides (radians, from the view vector).
// Returns the slice's visibility in 0..1 (1 for an unoccluded slice whose horizons lie flat at -pi/2 + n and pi/2 + n).
inline float gtaoSliceVisibility(float n, float h0, float h1) {
    const float hp = 1.5707963f;
    h0 = n + std::max(h0 - n, -hp);
    h1 = n + std::min(h1 - n, hp);
    const float cn = std::cos(n), sn = std::sin(n);
    const float a = -std::cos(2.0f * h0 - n) + cn + 2.0f * h0 * sn;
    const float b = -std::cos(2.0f * h1 - n) + cn + 2.0f * h1 * sn;
    return 0.25f * (a + b);
}

// ---- materials ------------------------------------------------------------------------------------------------------------------

// The Phong exponent of a specular map alpha (the $specularity column it selects: t = (32 a - 0.5) / 30, P = ln 0.1 / ln cos((180 - 175 t)
// / 4 degrees)) and the GGX alpha of the Blinn-Phong match alpha = sqrt(2 / (P + 2)), clamped to [0.03, 1]. The shaders use the same.
inline float phongPowerOfSpecAlpha(float a) {
    const float t = std::clamp((a * 32.0f - 0.5f) / 30.0f, 0.0f, 1.0f);
    return std::log(0.1f) / std::log(std::cos((180.0f - 175.0f * t) * 3.14159265f / 720.0f));
}
inline float ggxAlphaOfPower(float p) { return std::clamp(std::sqrt(2.0f / (p + 2.0f)), 0.03f, 1.0f); }

// ---- map lights -------------------------------------------------------------------------------------------------------------------

// A light entity of the map as the enhanced specular uses it (our own model of keys the engine never reads: origin, radius,
// intensity, _color, and for spot lights the target's position with fov_inner / fov_outer in degrees).
struct MapLight {
    float pos[3] = {0, 0, 0};
    float radius = 300.0f;
    float color[3] = {1, 1, 1}; // _color times intensity
    float dir[3] = {0, 0, -1};  // spot axis
    float cosOuter = -2.0f, cosInner = -1.0f; // spot cone (cosOuter < -1: a point light)
};
// Our falloff of a map light: (1 - d / r)^2 inside the radius, times the spot cone (smooth between the outer and inner angles).
inline float mapLightFalloff(const MapLight& l, const float p[3]) {
    const float v[3] = {l.pos[0] - p[0], l.pos[1] - p[1], l.pos[2] - p[2]};
    const float d = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (d >= l.radius) return 0.0f;
    float f = (1.0f - d / l.radius) * (1.0f - d / l.radius);
    if (l.cosOuter >= -1.0f && d > 0.0f) {
        const float c = -(v[0] * l.dir[0] + v[1] * l.dir[1] + v[2] * l.dir[2]) / d;
        const float t = std::clamp((c - l.cosOuter) / std::max(l.cosInner - l.cosOuter, 1e-4f), 0.0f, 1.0f);
        f *= t * t * (3.0f - 2.0f * t);
    }
    return f;
}

// Baked-light shadows of moving objects take only local lamps: a light whose radius is at most 1500 units and whose origin is
// within 1500 units of the camera (large fill lights far away would cast a meaningless point shadow at a cost), and that reaches
// within 600 units of the camera.
inline bool bakedShadowLightNearCamera(const MapLight& l, const float cam[3]) {
    const float dx = l.pos[0] - cam[0], dy = l.pos[1] - cam[1], dz = l.pos[2] - cam[2];
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    return l.radius <= 1500.0f && d <= 1500.0f && d - l.radius <= 600.0f;
}

// ---- atmosphere and grading ------------------------------------------------------------------------------------------------------

// Henyey-Greenstein phase function for scattering angle cos theta (between the view ray and the direction towards the light) and
// asymmetry g (> 0: forward scattering, bright towards the sun). Normalised over the sphere.
inline float henyeyGreenstein(float cosTheta, float g) {
    const float d = 1.0f + g * g - 2.0f * g * cosTheta;
    return (1.0f - g * g) / (4.0f * 3.14159265f * d * std::sqrt(d));
}

// The "period film" grade of display-encoded colour: an S-curve around mid grey (contrast k), saturation s, a warm lift of the
// shadows. Neutral grey stays grey; 0 and 1 stay put.
inline std::array<float, 3> periodFilmGrade(const std::array<float, 3>& c, float k = 1.15f, float s = 0.8f) {
    std::array<float, 3> o{};
    const float l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
    for (int i = 0; i < 3; ++i) {
        float v = l + (c[size_t(i)] - l) * s;
        const float x = std::clamp(v, 0.0f, 1.0f);
        const float sc = x < 0.5f ? 0.5f * std::pow(2.0f * x, k) : 1.0f - 0.5f * std::pow(2.0f - 2.0f * x, k);
        v = sc + (v - x); // keep values above 1 (HDR / EDR) as they were beyond the curve
        o[size_t(i)] = v;
    }
    const float warm = 0.03f * (1.0f - std::clamp(l * 2.0f, 0.0f, 1.0f)); // shadows a little warmer
    o[0] += warm, o[2] -= warm;
    return o;
}

// Depth of field while aiming (our own simple model, an openiw2 extra): the blur radius in pixels of a point at depth w, for the
// focus depth f, ADS fraction a and strength s. The eye is focused on the front sight, like a shooter's: the front sight and the
// target stay sharp, the near weapon (rear sight, receiver, hands) is blurred. The scene is sharp from f - kDofSharpMargin on out
// (nothing beyond the sight blurs: the target stays readable at any range) and fully blurred at f - kDofFullNear and nearer, linear
// between. The full radius is 2.5 px times the strength. No focus (f <= 0, no view model in sight) means no blur.
// w and f are the depths the shader reads from $floatz through the world's clip-z line (clipDepthLine); the view model is in that
// space too, offset by about 4 (its depth-hack near term against the world's, see viewModelDofDepth).
constexpr float kDofSharpMargin = 1.5f, kDofFullNear = 4.5f;
inline float aimDofRadius(float w, float focus, float ads, float strength) {
    if (focus <= 0.0f) return 0.0f;
    const float nearK = std::clamp((focus - kDofSharpMargin - w) / (kDofFullNear - kDofSharpMargin), 0.0f, 1.0f);
    return 2.5f * strength * std::clamp(ads, 0.0f, 1.0f) * nearK;
}

// The focus depth: the depth of the view-model sample nearest the crosshair (the front sight sits on the aim point). Sample i is at
// offset (dx[i], dy[i]) from the screen centre; vm[i] marks a view-model sample. 0 when there is none.
inline float aimDofFocus(const float* depth, const bool* vm, const float* dx, const float* dy, size_t n) {
    float f = 0.0f, best = 1e30f;
    for (size_t i = 0; i < n; ++i) {
        const float d2 = dx[i] * dx[i] + dy[i] * dy[i];
        if (vm[i] && d2 < best) best = d2, f = depth[i];
    }
    return f;
}

// The depth the depth-of-field pass reads for a view-model point at view distance d: $floatz holds clip z, k d - zNearHack for the
// depth-hack class, while the pass inverts the world's line k d' - zNear k (zNear 4), so d' = d + zNear - zNearHack / k.
inline float viewModelDofDepth(float d, float zNearHack, float zNearWorld = 4.0f) {
    return d + zNearWorld - zNearHack / kProjectionScale;
}

// ---- point light shadows ---------------------------------------------------------------------------------------------------------

// The six faces of a point light's shadow: face f looks along +X, -X, +Y, -Y, +Z, -Z; its right / up axes are our own fixed choice
// (the shader picks the face by the major axis of the light-to-point vector and projects with the same axes). Tile (f % 3, f / 3).
struct CubeFace { float fwd[3], right[3], up[3]; };
inline CubeFace cubeFace(int f) {
    CubeFace c{};
    const int axis = f / 2;
    const float sgn = (f & 1) ? -1.0f : 1.0f;
    c.fwd[axis] = sgn;
    float up[3] = {0, 0, 1};
    if (axis == 2) up[0] = 1, up[2] = 0;
    // right = fwd x up
    c.right[0] = c.fwd[1] * up[2] - c.fwd[2] * up[1];
    c.right[1] = c.fwd[2] * up[0] - c.fwd[0] * up[2];
    c.right[2] = c.fwd[0] * up[1] - c.fwd[1] * up[0];
    for (int k = 0; k < 3; ++k) c.up[k] = up[k];
    return c;
}
inline int cubeFaceOf(const float v[3]) {
    const float ax = std::fabs(v[0]), ay = std::fabs(v[1]), az = std::fabs(v[2]);
    if (ax >= ay && ax >= az) return v[0] >= 0.0f ? 0 : 1;
    if (ay >= az) return v[1] >= 0.0f ? 2 : 3;
    return v[2] >= 0.0f ? 4 : 5;
}
// Depth (0..1) of a point at distance d along a face's forward axis, for near n and far f.
inline float cubeFaceDepth(float d, float n, float f) { return f / (f - n) - f * n / ((f - n) * d); }

// ---- temporal anti-aliasing ------------------------------------------------------------------------------------------------------

// Halton low-discrepancy sequence (base b) at index i >= 1, in [0, 1).
inline float halton(int i, int b) {
    float f = 1.0f, r = 0.0f;
    for (; i > 0; i /= b) {
        f /= float(b);
        r += f * float(i % b);
    }
    return r;
}

// Sub-pixel projection jitter of frame n for a w x h target, in NDC: Halton (2, 3) over 8 frames, centred, one pixel wide.
inline std::array<float, 2> taaJitter(uint32_t frame, int w, int h, uint32_t phases = 8) {
    const int i = int(frame % std::max(phases, 1u)) + 1;
    return {(halton(i, 2) - 0.5f) * 2.0f / float(w), (halton(i, 3) - 0.5f) * 2.0f / float(h)};
}

// ---- motion vectors ----------------------------------------------------------------------------------------------------------------

inline Mat4c mulMat(const Mat4c& a, const Mat4c& b) {
    Mat4c r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            float v = 0.0f;
            for (int k = 0; k < 4; ++k) v += a[size_t(k * 4 + row)] * b[size_t(c * 4 + k)];
            r[size_t(c * 4 + row)] = v;
        }
    return r;
}

// General 4 x 4 inverse (cofactors); returns false for a singular matrix.
inline bool invertMat(const Mat4c& m, Mat4c& out) {
    const float* a = m.data();
    float inv[16];
    inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] + a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
    inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] - a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
    inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] + a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
    inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] - a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
    inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] - a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
    inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] + a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
    inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] - a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
    inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] + a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
    inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] + a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
    inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] - a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
    inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] + a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
    inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] - a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
    inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] - a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
    inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] + a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
    inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] - a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
    inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] + a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
    const float det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
    if (det == 0.0f || !std::isfinite(det)) return false;
    for (int i = 0; i < 16; ++i) out[size_t(i)] = inv[i] / det;
    return true;
}

// Camera motion of a pixel of the static scene (docs/render-enhanced.md "Motion vectors"): the pixel's NDC position and its clip-space
// z ($floatz, the clip z before the divide) rebuild the clip position (w from the projection's z = zA * w + zB); the inverse of this
// frame's view-projection gives the world point, the previous frame's view-projection its previous NDC. Returns current - previous NDC.
inline std::array<float, 2> cameraMotion(float ndcX, float ndcY, float clipZ, float zA, float zB, const Mat4c& invViewProj, const Mat4c& prevViewProj) {
    const float w = zA != 0.0f ? (clipZ - zB) / zA : 1.0f;
    const float clip[4] = {ndcX * w, ndcY * w, clipZ, w};
    float world[4] = {0, 0, 0, 0};
    for (int row = 0; row < 4; ++row)
        for (int k = 0; k < 4; ++k) world[row] += invViewProj[size_t(k * 4 + row)] * clip[k];
    const float p[3] = {world[0] / world[3], world[1] / world[3], world[2] / world[3]};
    const auto prev = mulPoint(prevViewProj, p);
    return {ndcX - prev[0] / prev[3], ndcY - prev[1] / prev[3]};
}

// zA, zB of a view-projection: clip z = zA * clip w + zB for every point (projection with w = view depth).
inline std::array<float, 2> clipDepthLine(const Mat4c& vp, const float eye[3], const float fwd[3]) {
    const float p1[3] = {eye[0] + fwd[0] * 100.0f, eye[1] + fwd[1] * 100.0f, eye[2] + fwd[2] * 100.0f};
    const float p2[3] = {eye[0] + fwd[0] * 1000.0f, eye[1] + fwd[1] * 1000.0f, eye[2] + fwd[2] * 1000.0f};
    const auto c1 = mulPoint(vp, p1), c2 = mulPoint(vp, p2);
    const float a = (c2[2] - c1[2]) / (c2[3] - c1[3]);
    return {a, c1[2] - a * c1[3]};
}

// ---- reflection probes (docs/render-enhanced.md "Reflection probes") -------------------------------------------------------------
// Our own design: the maps carry no reflection probes. Probe positions come from points known to be in playable space (the light
// grid's points), each with its portal cell (-1 outside every cell).

// Picks at most cap of the points: first one per cell (the point nearest the mean of the cell's points), cells with more points
// first, then farthest-point sampling (the point farthest from all picked ones) for the rest. Returns indices into pts.
inline std::vector<int> placeProbes(const std::vector<std::array<float, 3>>& pts, const std::vector<int>& ptCell, size_t cap) {
    std::vector<int> out;
    if (pts.empty() || cap == 0) return out;
    struct Acc { double s[3] = {0, 0, 0}; int n = 0; };
    std::vector<Acc> acc;
    for (size_t i = 0; i < pts.size(); ++i) {
        const int c = ptCell[i];
        if (c < 0) continue;
        if (size_t(c) >= acc.size()) acc.resize(size_t(c) + 1);
        for (int a = 0; a < 3; ++a) acc[size_t(c)].s[a] += pts[i][size_t(a)];
        ++acc[size_t(c)].n;
    }
    std::vector<int> cells;
    for (size_t c = 0; c < acc.size(); ++c) if (acc[c].n > 0) cells.push_back(int(c));
    std::stable_sort(cells.begin(), cells.end(), [&](int a, int b) { return acc[size_t(a)].n > acc[size_t(b)].n; });
    std::vector<int> best(acc.size(), -1);
    std::vector<float> bestD(acc.size(), 0.0f);
    for (size_t i = 0; i < pts.size(); ++i) {
        const int c = ptCell[i];
        if (c < 0) continue;
        const Acc& m = acc[size_t(c)];
        float d = 0;
        for (int a = 0; a < 3; ++a) { const float e = pts[i][size_t(a)] - float(m.s[a] / m.n); d += e * e; }
        if (best[size_t(c)] < 0 || d < bestD[size_t(c)]) best[size_t(c)] = int(i), bestD[size_t(c)] = d;
    }
    std::vector<float> minD(pts.size(), 3.4e38f);
    auto take = [&](int i) {
        out.push_back(i);
        for (size_t k = 0; k < pts.size(); ++k) {
            float d = 0;
            for (int a = 0; a < 3; ++a) { const float e = pts[k][size_t(a)] - pts[size_t(i)][size_t(a)]; d += e * e; }
            minD[k] = std::min(minD[k], d);
        }
    };
    for (const int c : cells) {
        if (out.size() >= cap) return out;
        take(best[size_t(c)]);
    }
    if (out.empty()) take(0);
    while (out.size() < cap) {
        size_t far = 0;
        for (size_t k = 1; k < pts.size(); ++k) if (minD[k] > minD[far]) far = k;
        if (minD[far] <= 0.0f) break; // every point is a probe
        take(int(far));
    }
    return out;
}

// Points near the world's geometry: inside a world surface box grown by margin, counting only boxes at most maxBoxSize along each
// axis (the sky box and other huge pieces would take in the empty air above a map). A 256-unit occupancy grid over the boxes.
inline std::vector<std::array<float, 3>> pointsNearBoxes(const std::vector<std::array<float, 3>>& pts,
                                                         const std::vector<std::array<float, 6>>& boxes, float margin,
                                                         float maxBoxSize) {
    constexpr float kCell = 256.0f;
    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
    std::vector<const std::array<float, 6>*> use;
    for (const auto& b : boxes) {
        if (b[3] - b[0] > maxBoxSize || b[4] - b[1] > maxBoxSize || b[5] - b[2] > maxBoxSize || b[3] < b[0]) continue;
        use.push_back(&b);
        for (int a = 0; a < 3; ++a) mn[a] = std::min(mn[a], b[size_t(a)] - margin), mx[a] = std::max(mx[a], b[size_t(a + 3)] + margin);
    }
    std::vector<std::array<float, 3>> out;
    if (use.empty()) return out;
    int dim[3];
    for (int a = 0; a < 3; ++a) dim[a] = std::max(1, int(std::ceil((mx[a] - mn[a]) / kCell)));
    std::vector<uint8_t> occ(size_t(dim[0]) * size_t(dim[1]) * size_t(dim[2]), 0);
    auto cellOf = [&](float v, int a) { return std::clamp(int(std::floor((v - mn[a]) / kCell)), 0, dim[a] - 1); };
    for (const auto* b : use) {
        int lo[3], hi[3];
        for (int a = 0; a < 3; ++a) lo[a] = cellOf((*b)[size_t(a)] - margin, a), hi[a] = cellOf((*b)[size_t(a + 3)] + margin, a);
        for (int z = lo[2]; z <= hi[2]; ++z)
            for (int y = lo[1]; y <= hi[1]; ++y)
                for (int x = lo[0]; x <= hi[0]; ++x) occ[(size_t(z) * size_t(dim[1]) + size_t(y)) * size_t(dim[0]) + size_t(x)] = 1;
    }
    for (const auto& p : pts) {
        bool inside = true;
        for (int a = 0; a < 3; ++a) inside = inside && p[size_t(a)] >= mn[a] && p[size_t(a)] < mx[a];
        if (inside && occ[(size_t(cellOf(p[2], 2)) * size_t(dim[1]) + size_t(cellOf(p[1], 1))) * size_t(dim[0]) + size_t(cellOf(p[0], 0))])
            out.push_back(p);
    }
    return out;
}

// The probe index grid: a box of cells over the world bounds (cell size at least minCell, grown until the grid has at most
// maxCells cells), one byte per cell: 0 the sky cube, k > 0 probe k - 1.
struct ProbeGridInfo {
    float origin[3] = {0, 0, 0};
    float cell = 128.0f;
    int dims[3] = {0, 0, 0};
    size_t count() const { return size_t(dims[0]) * size_t(dims[1]) * size_t(dims[2]); }
    size_t index(int x, int y, int z) const { return (size_t(z) * size_t(dims[1]) + size_t(y)) * size_t(dims[0]) + size_t(x); }
};
inline ProbeGridInfo probeGridInfo(const float mins[3], const float maxs[3], float minCell, size_t maxCells) {
    ProbeGridInfo g;
    g.cell = minCell;
    for (;;) {
        size_t n = 1;
        for (int a = 0; a < 3; ++a) {
            g.origin[a] = mins[a];
            g.dims[a] = std::max(1, int(std::ceil((maxs[a] - mins[a]) / g.cell)));
            n *= size_t(g.dims[a]);
        }
        if (n <= maxCells) return g;
        g.cell *= 1.25f;
    }
}

// Each grid cell takes the nearest probe in the portal cell of its centre, else the nearest in a portal cell next to it (adjacent),
// else the nearest probe; a centre outside every cell takes the nearest probe outside every cell, else the nearest.
inline std::vector<uint8_t> assignProbes(const ProbeGridInfo& g, const std::vector<std::array<float, 3>>& probes,
                                         const std::vector<int>& probeCell, const std::function<int(const float[3])>& cellOf,
                                         const std::function<bool(int, int)>& adjacent) {
    std::vector<uint8_t> out(g.count(), 0);
    if (probes.empty()) return out;
    const size_t n = std::min<size_t>(probes.size(), 255);
    for (int z = 0; z < g.dims[2]; ++z)
        for (int y = 0; y < g.dims[1]; ++y)
            for (int x = 0; x < g.dims[0]; ++x) {
                const float p[3] = {g.origin[0] + (float(x) + 0.5f) * g.cell, g.origin[1] + (float(y) + 0.5f) * g.cell,
                                    g.origin[2] + (float(z) + 0.5f) * g.cell};
                const int c = cellOf(p);
                int best[3] = {-1, -1, -1}; // same cell, adjacent cell, any
                float bestD[3] = {0, 0, 0};
                for (size_t k = 0; k < n; ++k) {
                    float d = 0;
                    for (int a = 0; a < 3; ++a) { const float e = probes[k][size_t(a)] - p[a]; d += e * e; }
                    const int pc = probeCell[k];
                    const int tier = pc == c ? 0 : (c >= 0 && pc >= 0 && adjacent(c, pc)) ? 1 : 2;
                    for (int t = tier; t < 3; ++t)
                        if (best[t] < 0 || d < bestD[t]) best[t] = int(k), bestD[t] = d;
                }
                const int k = best[0] >= 0 ? best[0] : best[1] >= 0 ? best[1] : best[2];
                out[g.index(x, y, z)] = uint8_t(k + 1);
            }
    return out;
}


// ---- stage 5: MetalFX and ray tracing (docs/render-enhanced.md "Stage 5") ---------------------------------------------------------

// Ray tracing is used only on GPUs with hardware intersection (Apple GPU family 9: M3 and later); earlier Apple GPUs run it in
// software and keep the shadow maps. forcedOff: IW2_NO_METAL_RT.
// MetalFX temporal scaling takes the projection jitter and the motion in input pixels with y down. Our jitter is an NDC offset of
// the projection (x right, y up): pixels = (x * W / 2, -y * H / 2). Our motion is current minus previous unjittered NDC; MetalFX's
// points from the current pixel to the previous one: scale (-W / 2, H / 2). Checked: a pan converges with these signs only.
inline std::array<float, 2> metalFxJitterPixels(float ndcX, float ndcY, unsigned w, unsigned h) {
    return {ndcX * float(w) * 0.5f, -ndcY * float(h) * 0.5f};
}
inline std::array<float, 2> metalFxMotionScale(unsigned w, unsigned h) { return {-float(w) * 0.5f, float(h) * 0.5f}; }

// The scene's render scale: below 1 only while MetalFX does the anti-aliasing (it upscales; our TAA works at the output size).
inline float effectiveRenderScale(float scale, bool metalFxActive) { return metalFxActive ? std::clamp(scale, 0.5f, 1.0f) : 1.0f; }
// Jitter phases while upscaling: 8 per output pixel area, 8 x (1 / scale)^2 (so each output pixel gets about 8 samples).
inline uint32_t taaJitterPhases(float scale) { return uint32_t(std::ceil(8.0f / (scale * scale) - 1e-3f)); }
// The 3D output scale (docs/render-enhanced.md "3D output scale"): the size the scene, its anti-aliasing (our TAA or MetalFX's
// output) and the post passes run at, as a fraction of the window; the composite stretches it to the window and draws the HUD there.
// Enhanced mode only, never for the reflection probe captures (their own size).
inline float effectiveOutputScale(float scale, bool enhanced, bool probeCapture) {
    return enhanced && !probeCapture ? std::clamp(scale, 0.5f, 1.0f) : 1.0f;
}
// The render size for an output size and scale: rounded, at least 1 x 1.
inline std::array<uint32_t, 2> renderSize(uint32_t w, uint32_t h, float scale) {
    return {std::max(1u, uint32_t(std::lround(float(w) * scale))), std::max(1u, uint32_t(std::lround(float(h) * scale)))};
}

// ---- dynamic resolution (docs/render-enhanced.md "Dynamic resolution") -------------------------------------------------------------
// Our own design. With MetalFX upscaling, the render scale follows the GPU time of the frame's command buffer: a smoothed time above
// downAbove of the frame budget steps the scale down (to the step predicted to take `aim` of the budget, at least one step); a time
// predicted at the next step up below upBelow steps it up by one. The scale is on a ladder (multiples of `step`, and the upper bound
// itself) so the render-size targets are made again only at a step, and each change waits for holdDown / holdUp new samples (the band
// between the two thresholds and the longer wait upwards are the hysteresis). The time is assumed to scale with the pixel count
// (scale squared); the fixed part of the frame makes a real step down save less, which the next step down after holdDown covers.
// TODO(spec): the thresholds and holds were chosen by reasoning, not tuned in live play on several GPUs.
struct DynResParams {
    float targetMs = 1000.0f / 60.0f; // the frame budget
    float minScale = 0.5f, maxScale = 1.0f;
    float step = 0.05f;
    float downAbove = 0.92f, upBelow = 0.80f, aim = 0.85f;
    float smoothing = 0.15f; // weight of a new sample in the running mean
    int holdDown = 8, holdUp = 45;
};
struct DynResState {
    float scale = 1.0f;
    float avgMs = 0.0f;
    int since = 0;
    bool primed = false;
};
constexpr float kDynResEps = 1e-4f;
// The frame budget for a target rate (0: the display's rate, 60 when that is unknown).
inline float dynResBudgetMs(float fps, float displayHz) {
    const float f = fps > 0.0f ? fps : (displayHz > 1.0f ? displayHz : 60.0f);
    return 1000.0f / f;
}
// The ladder's step below / above s (the upper bound is on the ladder; the lower bound is a multiple of the step).
inline float dynResBelow(float s, const DynResParams& p) {
    const float k = std::ceil(s / p.step - kDynResEps) - 1.0f;
    return std::clamp(k * p.step, p.minScale, p.maxScale);
}
inline float dynResAbove(float s, const DynResParams& p) {
    const float k = std::floor(s / p.step + kDynResEps) + 1.0f;
    return std::clamp(k * p.step, p.minScale, p.maxScale);
}
// The GPU time at scale `to` for a time measured at scale `from` (the pixel count).
inline float dynResPredictMs(float ms, float from, float to) { return from > 0.0f ? ms * (to * to) / (from * from) : ms; }
// Back to the upper bound, no samples (dynamic resolution off, MetalFX off or held, a new bound).
inline void dynResReset(DynResState& st, const DynResParams& p) { st = DynResState{}, st.scale = p.maxScale; }
// One sample (the GPU time of a frame, ms); true when the scale changed.
inline bool dynResUpdate(DynResState& st, const DynResParams& p, double gpuMs) {
    if (!(gpuMs > 0.0)) return false;
    if (st.scale > p.maxScale + kDynResEps || st.scale < p.minScale - kDynResEps) st.scale = std::clamp(st.scale, p.minScale, p.maxScale);
    const float sample = std::min(float(gpuMs), 2.0f * p.targetMs); // a hitch (a load, a pipeline compile) counts as two budgets at most
    st.avgMs = st.primed ? st.avgMs + p.smoothing * (sample - st.avgMs) : sample;
    st.primed = true;
    ++st.since;
    if (st.avgMs > p.targetMs * p.downAbove && st.since >= p.holdDown && st.scale > p.minScale + kDynResEps) {
        const float want = st.scale * std::sqrt(p.targetMs * p.aim / st.avgMs);
        const float next = std::clamp(std::min(dynResBelow(st.scale, p), std::floor(want / p.step + kDynResEps) * p.step), p.minScale, p.maxScale);
        st.avgMs = dynResPredictMs(st.avgMs, st.scale, next), st.scale = next, st.since = 0;
        return true;
    }
    if (st.since >= p.holdUp && st.scale < p.maxScale - kDynResEps) {
        const float next = dynResAbove(st.scale, p);
        if (dynResPredictMs(st.avgMs, st.scale, next) < p.targetMs * p.upBelow) {
            st.avgMs = dynResPredictMs(st.avgMs, st.scale, next), st.scale = next, st.since = 0;
            return true;
        }
    }
    return false;
}
// MetalFX's input content scale range for render scales minScale..maxScale: the output / input ratio, 1 / maxScale .. 1 / minScale,
// clamped to what the device supports (supportedMin / supportedMax, 0 = unknown).
inline std::array<float, 2> metalFxContentScaleRange(float minScale, float maxScale, float supportedMin, float supportedMax) {
    float lo = 1.0f / std::max(maxScale, 1e-3f), hi = 1.0f / std::max(minScale, 1e-3f);
    if (supportedMin > 0.0f) lo = std::max(lo, supportedMin), hi = std::max(hi, supportedMin);
    if (supportedMax > 0.0f) hi = std::min(hi, supportedMax), lo = std::min(lo, supportedMax);
    return {lo, hi};
}

// Ray-traced reflections: surfaces up to this GGX alpha (as the screen-space rays), rays up to this many units.
constexpr float kRtReflectionMaxAlpha = 0.45f, kRtReflectionRange = 6000.0f;
// Ray-traced shadows of the moving objects: the sun's cone (tan of the half angle; wider than the real sun's 0.27 degrees, as the
// soft edge of the baked shadows), the lamps' size for their soft edge (units) and the contact occlusion's ray length (units).
constexpr float kRtSunConeTan = 0.012f, kRtLampSize = 6.0f, kRtContactRange = 40.0f;
// Moving shadows in the temporal filter (TAA and MetalFX's reactive mask, docs/render-enhanced.md): where the AO image's contact
// channel (the moving objects' ray-traced sun shadow, contact shadows) changed by kTaaShadowChangeStart .. kTaaShadowChangeFull since
// the last frame at the reprojected position, the history weight falls from the usual 0.9 to kTaaShadowHistoryWeight: the ground
// under a moving shadow is still, so its motion vectors and the colour clamp of a textured ground would keep the old shadow
// (a shadow trailing behind the player).
// The screen-space terms (AO, contact shadows and the moving objects' ray-traced shadows, made from the opaque depth) for a surface
// (docs/render-enhanced.md "Blended surfaces and the moving shadows"): an opaque surface takes them; an alpha or additive blend only
// where it lies on the opaque surface behind it (a decal, a terrain blend layer: the shader compares the depths), so the layer does
// not paint unshadowed ground over the shadowed base; a multiplying blend never, since it darkens a base that has them already.
enum class ScreenTerms { Take = 0, Never = 1, OnOpaque = 2 };
inline ScreenTerms blendScreenTerms(bool blended, bool multiplies) {
    return !blended ? ScreenTerms::Take : multiplies ? ScreenTerms::Never : ScreenTerms::OnOpaque;
}
// Non-finite values (docs/render-enhanced.md): the guard's per-tile counts summed; garbage in a slot (NaN, negative) counts as 0
// so a read of a buffer still being written never resets the history by itself; any non-finite pixel resets it.
inline float nanGuardSum(const float* cells, size_t n) {
    float s = 0.0f;
    for (size_t i = 0; i < n; ++i) if (std::isfinite(cells[i]) && cells[i] > 0.0f && cells[i] < 1e7f) s += cells[i];
    return s;
}
inline bool nanGuardResets(float count) { return count >= 0.5f; }
constexpr float kTaaShadowChangeStart = 0.08f, kTaaShadowChangeFull = 0.3f, kTaaShadowHistoryWeight = 0.2f;
inline float taaShadowHistoryWeight(float change) {
    const float t = std::clamp((change - kTaaShadowChangeStart) / (kTaaShadowChangeFull - kTaaShadowChangeStart), 0.0f, 1.0f);
    return 0.9f + (kTaaShadowHistoryWeight - 0.9f) * (t * t * (3.0f - 2.0f * t));
}
// Water (the water technique, drawn without the AO pass's sun channel): where it takes the moving objects' sun shadow from. The ray
// traced shadows replace the shadow map when they are on, so the water traces its own ray there; otherwise it samples the same
// cascades the opaque surfaces use. None without sun (or without a map to sample).
enum class WaterSunShadow { None = 0, ShadowMap = 1, RayTraced = 2 };
inline WaterSunShadow waterSunShadowSource(bool sunLit, bool rayTracedShadowsNow, int shadowMapCascades) {
    if (!sunLit) return WaterSunShadow::None;
    if (rayTracedShadowsNow) return WaterSunShadow::RayTraced;
    return shadowMapCascades > 0 ? WaterSunShadow::ShadowMap : WaterSunShadow::None;
}
// How much of the water's colour a full moving-object shadow takes away (the glint of the sun goes entirely).
constexpr float kWaterShadowDarken = 0.4f;
// The player's shadow body does not shadow the view model or what is at the eye: its weight in a shadow ray rises smoothly from 0 at
// kPlayerBodyShadowFadeNear to 1 at kPlayerBodyShadowFadeFar units from the eye (a hard cut at one distance showed as a straight edge).
constexpr float kPlayerBodyShadowFadeNear = 24.0f, kPlayerBodyShadowFadeFar = 40.0f;
inline float playerBodyShadowWeight(float distToEye) {
    const float t = std::clamp((distToEye - kPlayerBodyShadowFadeNear) / (kPlayerBodyShadowFadeFar - kPlayerBodyShadowFadeNear), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
// The effect lights' size for the soft edge of their ray-traced shadows (units; a muzzle flash or an explosion's core).
constexpr float kRtEffectLightSize = 4.0f;
// Objects outside the view that still go into the ray tracing scene (reflections, shadows): within this many units of the eye.
constexpr float kRtBeyondViewRange = 1500.0f;
inline bool withinRtBeyondViewRange(float dx, float dy, float dz) { return dx * dx + dy * dy + dz * dz <= kRtBeyondViewRange * kRtBeyondViewRange; }

// ---- ray-traced global illumination (docs/render-enhanced.md "Ray-traced global illumination") ----------------------------------------
// One cosine-weighted ray a frame per half-size pixel against the moving objects; a hit sends back the previous frame's image at that
// point. Rays are `kRtGiRange` units long (the hit's light fades over the outer half), the radiance of a hit is capped at
// `kRtGiRadianceCap` (display encoding, 1 = white; highlights and the sun's glare must not become light sources), the accumulated
// image takes `kRtGiBlend` of the new frame, and the scene shaders add it scaled by `kRtGiStrength`.
constexpr float kRtGiRange = 300.0f, kRtGiRadianceCap = 1.5f, kRtGiBlend = 0.12f, kRtGiStrength = 1.0f, kRtGiOcclusionRange = 200.0f;

// A cosine-weighted direction about the unit normal n from two uniform numbers in [0, 1) (the kernel's sampling): the density is
// proportional to the cosine with the normal, so a ray's radiance is the irradiance divided by pi without a further weight.
inline std::array<float, 3> cosineHemisphereDir(const float n[3], float u1, float u2) {
    const float up[3] = {std::fabs(n[2]) < 0.9f ? 0.0f : 1.0f, 0.0f, std::fabs(n[2]) < 0.9f ? 1.0f : 0.0f};
    float t1[3] = {n[1] * up[2] - n[2] * up[1], n[2] * up[0] - n[0] * up[2], n[0] * up[1] - n[1] * up[0]};
    const float l = std::sqrt(t1[0] * t1[0] + t1[1] * t1[1] + t1[2] * t1[2]);
    for (float& c : t1) c /= l;
    const float t2[3] = {n[1] * t1[2] - n[2] * t1[1], n[2] * t1[0] - n[0] * t1[2], n[0] * t1[1] - n[1] * t1[0]};
    const float a = 6.2831853f * u1, r = std::sqrt(u2), z = std::sqrt(1.0f - u2);
    std::array<float, 3> d{};
    for (int k = 0; k < 3; ++k) d[size_t(k)] = t1[k] * (std::cos(a) * r) + t2[k] * (std::sin(a) * r) + n[k] * z;
    return d;
}

// How much of a hit's light counts at distance `dist` along a ray of length `range`: all of it up to half the range, then a smooth
// (smoothstep) fall to nothing at the end, so a moving object entering the range does not pop.
inline float giHitFade(float dist, float range) {
    const float t = std::clamp((dist / range - 0.5f) / 0.5f, 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

// Whether the previous frame's accumulated value at a reprojected point is still the same surface: its view depth against the depth
// the point has now (a moving object, a disocclusion and a new surface all differ).
inline bool giHistoryAccepted(float historyDepth, float expectedDepth) {
    return std::fabs(historyDepth - expectedDepth) < std::max(expectedDepth * 0.03f, 6.0f);
}

// The accumulation: the new frame's weight is 1 where the history was rejected, else `blend`.
inline float giAccumulate(float previous, float current, bool historyAccepted, float blend) {
    const float w = historyAccepted ? blend : 1.0f;
    return previous + (current - previous) * w;
}

// Frames of the accumulation that matter (the weight of a frame n frames old is below 5 %): about 2.3 / blend for the exponential average.
inline int giEffectiveFrames(float blend) { return blend > 0.0f ? int(std::ceil(std::log(0.05f) / std::log(1.0f - std::min(blend, 0.999f)))) : 0; }

inline bool metalRayTracingAllowed(bool supportsRaytracing, bool apple9, bool forcedOff) {
    return supportsRaytracing && apple9 && !forcedOff;
}
// MetalFX while paused (docs/render-enhanced.md "MetalFX while paused"): a single-player pause (a menu over a frozen world)
// shows the scaler's last output again instead of running it; a multiplayer world never pauses.
inline bool metalFxHold(bool clPaused, bool multiplayer) { return clPaused && !multiplayer; }

// GPU command-buffer errors (docs/render-enhanced.md "GPU errors"): what the error of a command buffer the GPU did not finish
// means. Metal's text names the driver's reason; without one the MTLCommandBufferError code decides (2 timeout, 4 access revoked).
//   Stuck:   this buffer's work did not end (a hang, a timeout, work cut off for holding up the display);
//   Ignored: dropped unrun, because the driver no longer runs this process's work after its earlier errors;
//   Other:   anything else (a buffer discarded while the GPU recovered from another one's error, out of memory, ...).
// The GPU guard (docs/render-enhanced.md "GPU errors"). After a command buffer the GPU did not run to the end, the native Metal
// work (ray tracing, MetalFX) is held for holdMs: the frame then needs only SDL's own passes, and the scaler is not handed work
// the GPU may drop. Every such error starts (or extends) that cooldown. A strike is only an error of our own work
// (GpuErrorBlame::Own: the driver names this process's buffer as the cause); errors from outside (another process's hang, a GPU
// restart: the buffer was a victim) and the buffers dropped behind a failure are only the cooldown, never a strike. Errors that
// arrive during a hold (the buffers queued behind the failed one) extend it and are no new strike. A second strike holds for the
// rest of the run. Slow frames are only reported, never a strike.
constexpr uint64_t kGpuGuardHoldMs = 30000;
constexpr int kGpuGuardMaxStrikes = 2;
struct GpuGuard {
    uint64_t seenErrors = 0;
    uint64_t seenOwn = 0;
    uint64_t holdUntilMs = 0;
    int strikes = 0;
    bool forGood = false;
    bool held = false;      // a hold is on (and its end not reported yet)
    bool struckHere = false; // the hold on now already counted one strike
    bool holding(uint64_t nowMs) const { return forGood || (held && nowMs < holdUntilMs); }
};
enum class GpuGuardEvent { None = 0, Held = 1, HeldForGood = 2, Released = 3, HeldNoStrike = 4 };
// errors: the count of failed command buffers so far; own: of them, those our own work caused. Returns what changed with this call.
// HeldNoStrike: a cooldown that no strike belongs to (the errors came from outside).
inline GpuGuardEvent gpuGuardUpdate(GpuGuard& g, uint64_t errors, uint64_t own, uint64_t nowMs, uint64_t holdMs = kGpuGuardHoldMs) {
    if (g.forGood) return g.seenErrors = errors, g.seenOwn = own, GpuGuardEvent::None;
    const bool newOwn = own > g.seenOwn, newAny = errors > g.seenErrors;
    g.seenErrors = errors, g.seenOwn = own;
    if (newOwn || newAny) {
        const bool wasHolding = g.holding(nowMs);
        if (!wasHolding) g.struckHere = false;
        g.held = true;
        g.holdUntilMs = nowMs + holdMs; // the buffers queued behind the failed one extend the same hold
        if (newOwn && !g.struckHere) {
            g.struckHere = true;
            if (++g.strikes >= kGpuGuardMaxStrikes) { g.forGood = true; return GpuGuardEvent::HeldForGood; }
            return wasHolding ? GpuGuardEvent::None : GpuGuardEvent::Held;
        }
        return wasHolding ? GpuGuardEvent::None : GpuGuardEvent::HeldNoStrike;
    }
    if (g.held && nowMs >= g.holdUntilMs) { g.held = false, g.struckHere = false; return GpuGuardEvent::Released; }
    return GpuGuardEvent::None;
}

// A moving object in the ray tracing scene (docs/render-enhanced.md "GPU errors"): its drawn-vertex box and its model-to-world
// transform must be finite and of a size a model can have. Triangles spread over a huge range (a pose gone wrong, vertices read
// from the wrong place) all overlap each other in the bottom-level structure, and every ray then tests nearly all of them: one
// such object makes a frame's rays take seconds. Such an object is left out of the scene for that frame.
constexpr float kRtItemMaxExtent = 8192.0f, kRtItemMaxCoord = 1.0e6f;
inline bool rtItemSane(const float mins[3], const float maxs[3], const float* transform16) {
    for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(mins[a]) || !std::isfinite(maxs[a])) return false;
        if (maxs[a] < mins[a] || maxs[a] - mins[a] > kRtItemMaxExtent) return false;
        if (std::abs(mins[a]) > kRtItemMaxCoord || std::abs(maxs[a]) > kRtItemMaxCoord) return false;
    }
    for (int k = 0; k < 16; ++k)
        if (!std::isfinite(transform16[k]) || std::abs(transform16[k]) > kRtItemMaxCoord) return false;
    return true;
}

// IW2_OFFSCREEN=WxH (docs/debug-flags.md): the size of the offscreen image live play is drawn into; off when unset or malformed.
struct OffscreenSize {
    bool on = false;
    uint32_t w = 0, h = 0;
};
inline OffscreenSize parseOffscreenSize(const char* text) {
    OffscreenSize o;
    if (!text) return o;
    unsigned w = 0, h = 0;
    char x = 0, tail = 0;
    if (std::sscanf(text, "%u%c%u%c", &w, &x, &h, &tail) != 3 || x != 'x') return o;
    if (w < 64 || h < 64 || w > 16384 || h > 16384) return o;
    o.on = true, o.w = w, o.h = h;
    return o;
}
// A frame's GPU work above kGpuSlowMs is reported in the log (a report only: nothing is switched off for it).
constexpr double kGpuSlowMs = 250.0;
inline bool gpuTimeIsSlow(double gpuMs) { return gpuMs > kGpuSlowMs; }
enum class GpuErrorKind { Other = 0, Stuck = 1, Ignored = 2 };
inline GpuErrorKind gpuErrorKind(int code, const std::string& text) {
    auto has = [&](const char* k) { return text.find(k) != std::string::npos; };
    if (has("ErrorSubmissionsIgnored")) return GpuErrorKind::Ignored;
    if (has("ErrorHang") || has("ErrorTimeout") || has("ErrorImpactingInteractivity")) return GpuErrorKind::Stuck;
    if (has("kIOGPUCommandBufferCallbackError")) return GpuErrorKind::Other;
    return code == 2 ? GpuErrorKind::Stuck : code == 4 ? GpuErrorKind::Ignored : GpuErrorKind::Other;
}
// Whose fault an error is, for the GPU guard (docs/render-enhanced.md "GPU errors"). The driver's text names it ("Caused GPU Hang
// Error" for the buffer that hung; "victim of GPU error/recovery" for one thrown away while the GPU recovered, whoever's hang it
// was); an encoder reported as faulted (MTLCommandBufferEncoderInfo, when the buffer's error options ask for it) is ours too.
// Without the driver's words Metal's code decides: 2 timeout, 3 page fault, 9 invalid resource, 12 stack overflow are the work's
// own; the rest (internal, out of memory, not permitted, ...) is not known to be ours.
//   Own:      this process's work caused it: a strike;
//   External: a victim of another buffer's or process's error: the cooldown only;
//   Dropped:  dropped unrun after earlier errors: the cooldown only;
//   Unknown:  no sign whose it is: the cooldown only.
enum class GpuErrorBlame { Unknown = 0, Own = 1, External = 2, Dropped = 3 };
inline GpuErrorBlame gpuErrorBlame(int code, const std::string& text) {
    auto has = [&](const char* k) { return text.find(k) != std::string::npos; };
    if (has("InnocentVictim") || has("victim of")) return GpuErrorBlame::External;
    if (has("ErrorSubmissionsIgnored") || has("Ignored (for")) return GpuErrorBlame::Dropped;
    if (has("Caused GPU") || has("[encoder faulted") || has("ErrorHang") || has("ErrorTimeout") || has("ErrorImpactingInteractivity") ||
        has("ErrorPageFault") || has("ErrorInvalidResource") || has("ErrorStackOverflow"))
        return GpuErrorBlame::Own;
    if (has("kIOGPUCommandBufferCallbackError")) return GpuErrorBlame::Unknown;
    if (code == 4) return GpuErrorBlame::Dropped;
    return code == 2 || code == 3 || code == 9 || code == 12 ? GpuErrorBlame::Own : GpuErrorBlame::Unknown;
}
inline const char* gpuErrorBlameName(GpuErrorBlame b) {
    return b == GpuErrorBlame::Own ? "own" : b == GpuErrorBlame::External ? "external (victim)" : b == GpuErrorBlame::Dropped ? "dropped" : "unknown";
}

// ---- shadow-only player body (r_enhPlayerShadow, docs/render-enhanced.md "Player shadow") ---------------------------------------
// Our own design: the first-person player has no body, so the sun shadow and the ray tracing get one that is never drawn in the
// view. Its models come from the multiplayer character that uses the same view hands (character/mp_*.gsc set the view hands,
// the body, the head and the helmet together); the single-player view hands pick that character.
struct PlayerBodyModels {
    std::string body, head, hat;
};
inline PlayerBodyModels playerBodyForHands(const std::string& hands) {
    auto has = [&](const char* k) { return hands.find(k) != std::string::npos; };
    if (has("british_bare")) // mp_british_africa_paul.gsc:4-8
        return {"xmodel/playerbody_british_africa01", "xmodel/head_british_paul", "xmodel/helmet_british_afrca"};
    if (has("british")) // mp_british_normandy_paul.gsc (viewmodel_hands_british; the _wet variant too)
        return {"xmodel/playerbody_british_normandy01", "xmodel/head_british_paul", "xmodel/helmet_british_normandy"};
    if (has("russian")) // mp_russian_coat_jon.gsc
        return {"xmodel/playerbody_russian_coat01", "xmodel/head_russian_winter_jon", "xmodel/helmet_russian_padded_b"};
    if (has("german_winter")) // mp_german_winterlight.gsc
        return {"xmodel/playerbody_german_winterlight", "xmodel/head_german_winter_jon", "xmodel/helmet_german_winter_jon"};
    if (has("german")) // mp_axis_default.gsc
        return {"xmodel/playerbody_german_normandy01", "xmodel/head_german_normandy_josh", "xmodel/helmet_german_normandy"};
    // viewmodel_hands_cloth (mp_american_normandy_david.gsc) and anything else
    return {"xmodel/playerbody_american_normandy01", "xmodel/head_us_ranger_david", "xmodel/helmet_us_ranger_generic"};
}
// Single player: the weapon files give the view hands, so they do not tell the campaign. The player wears the uniform of the
// friendly squad instead: the body model of an allied actor ("character_british_afrca_body", "character_russian_winter_body", ...)
// picks the multiplayer character of the same army and region. false when the model names none of them.
inline bool playerBodyForSquadModel(const std::string& model, PlayerBodyModels& out) {
    auto has = [&](const char* k) { return model.find(k) != std::string::npos; };
    if (has("british")) {
        out = playerBodyForHands(has("normandy") ? "viewmodel_hands_british" : "viewmodel_hands_british_bare");
        return true;
    }
    if (has("russian")) return out = playerBodyForHands("viewmodel_hands_russian"), true;
    if (has("american") || has("ranger") || has("_us_")) return out = playerBodyForHands("viewmodel_hands_cloth"), true;
    return false;
}
// The anim type of mp/playeranim.script for a weapon: the multiplayer weapon file's (<name>_mp) when it names one (single-player
// weapon files say "none"), else the weapon class ("rifle", "smg", "pistol", ...); "none" without a weapon.
inline std::string playerBodyAnimType(const std::string& mpAnimType, const std::string& weaponClass) {
    auto lower = [](std::string v) {
        for (char& c : v) c = char(std::tolower(static_cast<unsigned char>(c)));
        return v;
    };
    const std::string t = lower(mpAnimType);
    if (!t.empty() && t != "none") return t;
    const std::string c = lower(weaponClass);
    return c.empty() ? "none" : c;
}
// The command's forward / right move signs of the body from its velocity at the view yaw (degrees): the anim script picks the
// run, back-pedal and strafe animations from them. Below 10 units per second the body stands.
inline void playerBodyMoves(float vx, float vy, float yawDeg, float& forward, float& right) {
    forward = right = 0.0f;
    if (vx * vx + vy * vy < 100.0f) return;
    const float yr = yawDeg * 3.14159265f / 180.0f;
    const float f = vx * std::cos(yr) + vy * std::sin(yr), r = vx * std::sin(yr) - vy * std::cos(yr);
    const float len = std::sqrt(vx * vx + vy * vy);
    if (std::fabs(f) > 0.38f * len) forward = f > 0 ? 1.0f : -1.0f;
    if (std::fabs(r) > 0.38f * len) right = r > 0 ? 1.0f : -1.0f;
}

} // namespace iw2::game
