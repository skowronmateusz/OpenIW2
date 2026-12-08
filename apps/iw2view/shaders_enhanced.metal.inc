// Enhanced rendering mode shaders (docs/render-enhanced.md). An openiw2 addition with no counterpart in the original: our own design
// from public techniques (orthographic sun shadow maps with percentage-closer filtering, a progressive downsample / upsample bloom,
// log-average auto exposure, a highlight shoulder tone curve). Nothing here comes from the shipped game shaders.
//
// The enhanced shader library is kEnhancedPrefix + the default library (shaders.metal.inc, compiled with IW2_ENHANCED defined, which
// turns on its hooks) + kEnhancedSource. The default library without the define is unchanged.

// ---- prefix: definitions the hooks in the default library use --------------------------------------------------------------------
R"MSL(
#include <metal_stdlib>
using namespace metal;
#define IW2_ENHANCED 1
// Stage 5 ray queries (IW2_ENH_RT, defined in front of this prefix only on GPUs with hardware ray tracing): the scene at fragment
// buffer 6 (metal::SceneRT::kSceneBufferIndex), above SDL's uniform and storage buffers.
#ifdef IW2_ENH_RT
#include <metal_raytracing>
#define ENH_RT_ARG , metal::raytracing::instance_acceleration_structure rtScene [[buffer(6)]], const device float* rtVtx [[buffer(7)]], \
    const device uint* rtIdx [[buffer(8)]], const device uint4* rtTab [[buffer(9)]], texture2d_array<float> rtAlpha [[texture(20)]]
#define ENH_RT_PARAM , metal::raytracing::instance_acceleration_structure rtScene, const device float* rtVtx, const device uint* rtIdx, \
    const device uint4* rtTab, texture2d_array<float> rtAlpha
#define ENH_RT_PASS , rtScene, rtVtx, rtIdx, rtTab, rtAlpha
#else
#define ENH_RT_ARG
#define ENH_RT_PARAM
#define ENH_RT_PASS
#endif

// Fragment uniform slot 1: per frame.
struct EnhFragU {
    float4x4 shadowVP[2];  // world -> shadow clip (x, y in -1..1, z in 0..1) per cascade
    float4 shadowParams;   // x: cascades (0 = off), y: 1 / map size (one cascade), z: normal offset in world units per texel, w: filter taps
    float4 shadowSphere[2]; // xyz centre, w radius per cascade
    float4 eye;            // xyz camera position
    float4 shadowBias;     // x: depth bias (0..1 depth units), y: shadow strength (1 = full)
    float4x4 worldVP[3];   // world (static) sun cascades, world -> shadow clip
    float4 worldSphere[3]; // xyz centre, w radius
    float4 worldParams;    // x: cascades (0 = off), y: 1 / map size, z: normal offset in texels, w: filter taps
    float4 worldBias;      // xyz: depth bias per cascade (0..1 depth units)
    float4 aoParams;       // xy: 1 / frame size, z: AO strength (0 = off), w: 1 = contact shadows
    float4x4 viewProj;     // this frame's (jittered) view-projection: screen-space reflections
    float4x4 prevViewProj; // the previous frame's: where a reflected point was in the history image
    float4 ssrParams;      // x, y: clip z = x * w + y; z: 1 = reflections on (history valid); w: $floatz sky threshold
    float4 specParams;     // x: 1 = GGX specular, y: specular scale, z: environment reflection scale, w: environment mip count
    float4 mlPos[8];       // map lights near the camera: xyz position, w radius
    float4 mlColor[8];     // rgb colour times intensity, w: cos of the inner spot angle
    float4 mlDir[8];       // xyz spot axis, w: cos of the outer spot angle (< -1: point light)
    float4 mlParams;       // x: count
    float4 bsPos[2];       // baked-light shadows of moving objects (b4): xyz light position, w radius
    float4 bsColor[2];     // rgb the light's colour times intensity, w: its tile row in the light shadow atlas
    float4 bsParams;       // x: count, y: near plane
    float4 probeGrid[2];   // reflection probes: xyz grid origin, w 1 / cell size; xyz cells per axis, w > 0.5: probes present
    float4 mipBias;        // x: log2 of the render scale (stage 5), the material textures' mip bias
    float4 rtParams;       // stage 5 ray queries: x 1 = ray-traced reflections, y their roughness (GGX alpha) cutoff, z their range, w debug colours
    float4 giParams;       // ray-traced global illumination: x strength (0 = off; the image is texture t + 7)
    float4 waterParams;    // water: x source of its moving-object sun shadow (0 none, 1 shadow map, 2 ray traced), y frame, z darkening
};
#define IW2_MIP , bias(eu.mipBias.x)
// Fragment uniform slot 2: per draw (model items).
struct EnhDrawU {
    float4 lattice; // x: first point, y, z, w: points per axis (w > 0.5: lattice present)
    float4 origin;  // xyz: world position of point (0, 0, 0); w > 0.5: no screen-space AO / contact shadows (view model, blended)
    float4 step;    // xyz: world distance between points; w > 0.5: no dynamic sun shadow (effect sprites)
};
#define ENH_FS_ARGS(t) constant EnhFragU& eu [[buffer(1)]], constant EnhDrawU& du [[buffer(2)]], const device float4* lattice [[buffer(3)]], \
    depth2d<float> shadowMap [[texture(t)]], sampler shadowSampler [[sampler(t)]], \
    depth2d_array<float> worldShadow [[texture(t + 1)]], sampler worldSampler [[sampler(t + 1)]], \
    texture2d<float> aoTex [[texture(t + 2)]], sampler aoSampler [[sampler(t + 2)]], \
    texture2d_array<float> envCube [[texture(t + 3)]], sampler envSampler [[sampler(t + 3)]], \
    texture2d<float> histTex [[texture(t + 4)]], sampler histSampler [[sampler(t + 4)]], \
    texture2d<float> depthTex [[texture(t + 5)]], sampler depthSampler [[sampler(t + 5)]], \
    depth2d<float> lightAtlas [[texture(t + 6)]], sampler lightAtlasSampler [[sampler(t + 6)]], \
    texture2d<float> giTex [[texture(t + 7)]], sampler giSampler [[sampler(t + 7)]], \
    const device uchar* probeIdx [[buffer(5)]] ENH_RT_ARG
#define ENH_BAKED_SHADOW eu, du, lightAtlas, lightAtlasSampler, aoTex, aoSampler, in.position
#define ENH_WORLD_SHADOWS eu, worldShadow, worldSampler
#define ENH_REFLECT eu, envCube, envSampler, probeIdx, histTex, histSampler, depthTex, depthSampler ENH_RT_PASS

constant float2 kEnhPoisson[12] = {
    float2(-0.326, -0.406), float2(-0.840, -0.074), float2(-0.696, 0.457), float2(-0.203, 0.621),
    float2(0.962, -0.195), float2(0.473, -0.480), float2(0.519, 0.767), float2(0.185, -0.893),
    float2(0.507, 0.064), float2(0.896, 0.412), float2(-0.322, -0.933), float2(-0.792, -0.598)};

// Dynamic sun visibility of a world point from the shadow map of the moving casters (1 = lit). Normal offset against acne, a small
// rotated Poisson disk of hardware-filtered compare taps, the last cascade fades out towards its edge.
static float enh_sun_shadow_c(float3 wp, float3 n, constant EnhFragU& eu, depth2d<float> sm, sampler ss, int tapsOverride, int c) {
    const int cascades = int(eu.shadowParams.x + 0.5);
    const float dist = distance(wp, eu.shadowSphere[c].xyz);
    const float radius = eu.shadowSphere[c].w;
    if (dist >= radius) return 1.0;
    const float texelWorld = 2.0 * radius * eu.shadowParams.y;
    const float3 p = wp + n * (eu.shadowParams.z * texelWorld);
    const float4 sc = eu.shadowVP[c] * float4(p, 1.0);
    float2 uv = sc.xy * float2(0.5, -0.5) + 0.5;
    if (any(uv < 0.0) || any(uv > 1.0) || sc.z >= 1.0) return 1.0;
    uv.x = (uv.x + float(c)) / float(cascades);
    const float ref = sc.z - eu.shadowBias.x;
    const int taps = tapsOverride > 0 ? tapsOverride : int(eu.shadowParams.w + 0.5);
    float lit = 0.0;
    if (taps <= 1) {
        lit = sm.sample_compare(ss, uv, ref);
    } else {
        const float ang = fract(52.9829189 * fract(dot(wp.xy, float2(0.06711056, 0.00583715)))) * 6.2831853;
        const float2x2 rot = float2x2(float2(cos(ang), sin(ang)), float2(-sin(ang), cos(ang)));
        const float2 texel = float2(eu.shadowParams.y / float(cascades), eu.shadowParams.y) * 1.5;
        for (int i = 0; i < taps; ++i) lit += sm.sample_compare(ss, uv + (rot * kEnhPoisson[i]) * texel, ref);
        lit /= float(taps);
    }
    const float start = radius * 0.85;
    const float fade = (c == cascades - 1 && dist > start) ? saturate(1.0 - (dist - start) / (radius - start)) : 1.0;
    return mix(1.0, lit, fade * eu.shadowBias.y);
}
// The first cascade hands over to the second over the outer tenth of its radius (a blend, not a switch).
static float enh_sun_shadow(float3 wp, float3 n, constant EnhFragU& eu, depth2d<float> sm, sampler ss, int tapsOverride = 0) {
    const int cascades = int(eu.shadowParams.x + 0.5);
    if (cascades <= 0) return 1.0;
    if (cascades == 1) return enh_sun_shadow_c(wp, n, eu, sm, ss, tapsOverride, 0);
    const float d0 = distance(wp, eu.shadowSphere[0].xyz) / eu.shadowSphere[0].w;
    if (d0 <= 0.8) return enh_sun_shadow_c(wp, n, eu, sm, ss, tapsOverride, 0);
    if (d0 >= 0.9) return enh_sun_shadow_c(wp, n, eu, sm, ss, tapsOverride, 1);
    return mix(enh_sun_shadow_c(wp, n, eu, sm, ss, tapsOverride, 0), enh_sun_shadow_c(wp, n, eu, sm, ss, tapsOverride, 1), (d0 - 0.8) * 10.0);
}

// Sun visibility of a water surface point from the moving objects (docs/render-enhanced.md "Water shadows"): the shadow map's
// cascades, or one ray a frame towards a point of the sun's cone (the TAA history smooths it) where the ray-traced shadows are on.
static float enh_water_sun(float3 wp, float3 sun, float2 px, constant EnhFragU& eu, depth2d<float> sm, sampler ss ENH_RT_PARAM) {
    const float mode = eu.waterParams.x;
    if (mode < 0.5 || sun.z <= 0.0) return 1.0;
    if (mode < 1.5) return enh_sun_shadow(wp, float3(0.0, 0.0, 1.0), eu, sm, ss);
#ifdef IW2_ENH_RT
    const float3 t1 = normalize(cross(sun, abs(sun.z) < 0.9 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0))), t2 = cross(sun, t1);
    const uint2 g = uint2(px);
    uint h = g.x * 1973u + g.y * 9277u + uint(eu.waterParams.y) * 26699u;
    h = (h ^ (h >> 13)) * 0x5bd1e995u;
    const float a = float((h ^ (h >> 15)) & 0xffffu) / 65535.0 * 6.2831853;
    h = (h ^ (h >> 11)) * 0x27d4eb2du;
    const float rr = sqrt(float((h ^ (h >> 15)) & 0xffffu) / 65535.0) * 0.012; // the sun's cone, as the opaque surfaces' (kRtSunConeTan)
    metal::raytracing::ray r;
    r.origin = wp + float3(0.0, 0.0, 1.0);
    r.direction = normalize(sun + (t1 * cos(a) + t2 * sin(a)) * rr);
    r.min_distance = 0.05;
    r.max_distance = 3000.0;
    // the moving objects (mask 2) block fully, the player's shadow body (8) with a weight rising with the distance from the eye
    // (game::playerBodyShadowWeight: 24 to 40 units), as in the ray-traced shadows of the opaque surfaces
    metal::raytracing::intersector<metal::raytracing::instancing> isect;
    isect.accept_any_intersection(true);
    isect.assume_geometry_type(metal::raytracing::geometry_type::triangle);
    float vis = 1.0;
    if (isect.intersect(r, rtScene, 2u).type != metal::raytracing::intersection_type::none) vis = 0.0;
    else {
        const float bodyW = smoothstep(24.0, 40.0, distance(wp, eu.eye.xyz));
        if (bodyW > 0.0 && isect.intersect(r, rtScene, 8u).type != metal::raytracing::intersection_type::none) vis = 1.0 - bodyW;
    }
    return vis; // (full strength: the map's strength uniform is only set when the shadow map is rendered)
#else
    return 1.0;
#endif
}

// Sun visibility from the cached world cascades (the world and static models): x = visibility, y = weight (0 outside the cascades,
// fading over the outer 15 % of the last one). The callers combine it with the baked mask: min(mask, mix(1, x, y)).
static float2 enh_world_sun(float3 wp, float3 n, constant EnhFragU& eu, depth2d_array<float> wsm, sampler ss, int tapsOverride = 0) {
    const int cascades = int(eu.worldParams.x + 0.5);
    if (cascades <= 0) return float2(1.0, 0.0);
    int c = -1;
    float dist = 0.0;
    for (int i = 0; i < cascades; ++i) {
        dist = distance(wp.xy, eu.worldSphere[i].xy);
        if (dist < eu.worldSphere[i].w * (i == cascades - 1 ? 1.0 : 0.9)) { c = i; break; }
    }
    if (c < 0) return float2(1.0, 0.0);
    const float radius = eu.worldSphere[c].w;
    const float texelWorld = 2.0 * radius * eu.worldParams.y;
    const float4 sc = eu.worldVP[c] * float4(wp + n * (eu.worldParams.z * texelWorld), 1.0);
    const float2 uv = sc.xy * float2(0.5, -0.5) + 0.5;
    if (any(uv < 0.0) || any(uv > 1.0) || sc.z >= 1.0 || sc.z <= 0.0) return float2(1.0, 0.0);
    const float ref = sc.z - eu.worldBias[c];
    const int taps = tapsOverride > 0 ? tapsOverride : int(eu.worldParams.w + 0.5);
    const float ang = fract(52.9829189 * fract(dot(wp.xy, float2(0.06711056, 0.00583715)))) * 6.2831853;
    const float2x2 rot = float2x2(float2(cos(ang), sin(ang)), float2(-sin(ang), cos(ang)));
    const float2 texel = float2(eu.worldParams.y * 1.5);
    float lit = 0.0;
    for (int i = 0; i < taps; ++i) {
        const float2 q = uv + (rot * kEnhPoisson[i]) * texel;
        lit += wsm.sample_compare(ss, q, uint(c), ref);
    }
    lit /= float(max(taps, 1));
    const float start = radius * 0.85;
    const float weight = (c == cascades - 1 && dist > start) ? saturate(1.0 - (dist - start) / (radius - start)) : 1.0;
    return float2(lit, weight);
}

// A blended surface counts as lying on the opaque one when the view depths differ by less than this fraction or these units.
constant float kEnhOnOpaqueRel = 0.01, kEnhOnOpaqueAbs = 2.0;
// A blended surface (du.origin.w 2: a decal, a terrain blend layer) that lies on the opaque surface behind it: its view depth
// (Metal's fragment position w is 1 / w) matches the one the AO image was made from (its z), so the AO image's factors hold for it
// too. Over a still opaque surface an alpha blend of a shadowed layer and a shadowed base stays shadowed once (no double darkening).
static bool enh_screen_terms(float4 fragPos, constant EnhFragU& eu, constant EnhDrawU& du, texture2d<float> aoTex, sampler as) {
    if (du.origin.w < 0.5) return true;
    if (du.origin.w < 1.5) return false;
    const float w = 1.0 / max(fragPos.w, 1e-6), aw = aoTex.sample(as, fragPos.xy * eu.aoParams.xy).b;
    // (plus the depth's own change over a half-size AO pixel, so a slope seen at a grazing angle still counts)
    return abs(aw - w) < max(max(w * kEnhOnOpaqueRel, kEnhOnOpaqueAbs), 3.0 * fwidth(w));
}
// Screen-space ambient occlusion and contact shadow at a fragment: x = factor on the baked / probe light, y = factor on the sun.
static float2 enh_screen_ao(float4 fragPos, constant EnhFragU& eu, constant EnhDrawU& du, texture2d<float> aoTex, sampler as) {
    if ((eu.aoParams.z <= 0.0 && eu.aoParams.w < 0.5) || !enh_screen_terms(fragPos, eu, du, aoTex, as)) return float2(1.0);
    const float2 a = aoTex.sample(as, fragPos.xy * eu.aoParams.xy).rg;
    return float2(mix(1.0, a.x, eu.aoParams.z), eu.aoParams.w > 0.5 ? a.y : 1.0);
}
#define ENH_AO(pos) enh_screen_ao(pos, eu, du, aoTex, aoSampler)
// Ray-traced global illumination (docs/render-enhanced.md): the light the moving objects bounce onto the surface, times the strength.
// The caller adds it to the baked light, where the surface's own colour multiplies it like any light; zero where it is off and for
// the surfaces without screen-space terms (view model, blended).
static float3 enh_screen_gi(float4 fragPos, constant EnhFragU& eu, constant EnhDrawU& du, texture2d<float> giTex, sampler gs) {
    if (eu.giParams.x <= 0.0 || du.origin.w > 0.5) return float3(0.0);
    return giTex.sample(gs, fragPos.xy * eu.aoParams.xy).rgb * eu.giParams.x;
}
#define ENH_GI(pos) enh_screen_gi(pos, eu, du, giTex, giSampler)

// ---- specular: GGX from the spec / gloss maps, environment and screen-space reflections (docs/render-enhanced.md "Materials") ----

// Roughness (GGX alpha) of a specular map alpha: the Phong exponent of the $specularity column it selects (docs/spec/material.md
// via scene.cpp specularityTable: P = ln 0.1 / ln cos((180 - 175 t) / 4 degrees)), then the Blinn-Phong to GGX match
// alpha = sqrt(2 / (P + 2)).
static float enh_phong_power(float specAlpha) {
    const float t = saturate((specAlpha * 32.0 - 0.5) / 30.0);
    return log(0.1) / log(cos((180.0 - 175.0 * t) * (3.14159265 / 720.0)));
}
static float enh_ggx_alpha(float power) { return clamp(sqrt(2.0 / (power + 2.0)), 0.03, 1.0); }

// Sun specular: GGX distribution, height-correlated Smith visibility, Schlick Fresnel from f0 = the specular map colour. Scaled by
// 2 pi / (P + 2), the ratio of the Phong lobe's peak to its energy, so a highlight keeps about the original's brightness at its
// centre while its shape, tail and grazing Fresnel follow GGX.
static float3 enh_ggx_sun(float3 n, float3 v, float3 l, float3 f0, float power) {
    const float a = enh_ggx_alpha(power), a2 = a * a;
    const float3 h = normalize(v + l);
    const float nl = saturate(dot(n, l)), nv = max(dot(n, v), 1e-3), nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
    if (nl <= 0.0) return 0.0;
    const float d = a2 / (3.14159265 * pow(nh * nh * (a2 - 1.0) + 1.0, 2.0));
    const float vis = 0.5 / (nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2));
    const float3 f = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    return d * vis * f * nl * (6.2831853 / (power + 2.0));
}

// Specular of the map's baked lights near the camera (game::mapLightFalloff; diffuse stays in the lightmap). No shadows: the caller
// scales it by an occlusion from the surface's own baked light.
static float3 enh_map_light_spec(float3 wp, float3 n, float3 v, float3 f0, float power, constant EnhFragU& eu) {
    float3 sum = 0.0;
    const int count = int(eu.mlParams.x + 0.5);
    for (int i = 0; i < count; ++i) {
        const float3 d = eu.mlPos[i].xyz - wp;
        const float dist = length(d);
        if (dist >= eu.mlPos[i].w || dist < 1e-3) continue;
        float f = (1.0 - dist / eu.mlPos[i].w);
        f *= f;
        const float3 l = d / dist;
        if (eu.mlDir[i].w >= -1.0) {
            const float c = dot(-l, eu.mlDir[i].xyz);
            const float t = saturate((c - eu.mlDir[i].w) / max(eu.mlColor[i].w - eu.mlDir[i].w, 1e-4));
            f *= t * t * (3.0 - 2.0 * t);
        }
        if (f <= 0.0) continue;
        sum += enh_ggx_sun(n, v, l, f0, power) * eu.mlColor[i].rgb * f;
    }
    return sum;
}

// Reflection: the sky cube (blurred with roughness through its mips) or, where a screen-space ray hits the opaque depth, the
// previous frame's image at that point. Returns the reflected light times the roughness-aware Fresnel.
// The environment: a plain cube (the original water's), or the enhanced face array: cube 0 the sky, cube k the reflection probe
// k - 1 that the probe index grid gives the cell of the point moved 8 units along the reflected ray (off the surface).
static float3 enh_env(texturecube<float> env, sampler es, const device uchar* pidx, constant EnhFragU& eu, float3 wp, float3 r, float lod) {
    return env.sample(es, r, level(lod)).rgb;
}
// The face array: six layers per cube in the order and orientation of a Metal cube (+x, -x, +y, -y, +z, -z), so a sky cube's
// faces copy over unchanged. (SDL 3.4.20 gives Metal a cube array's layer count as its cube count, hence no real cube array.)
static float3 enh_env(texture2d_array<float> env, sampler es, const device uchar* pidx, constant EnhFragU& eu, float3 wp, float3 r, float lod) {
    uint cube = 0;
    if (eu.probeGrid[1].w > 0.5) {
        const float3 c = floor((wp + r * 8.0 - eu.probeGrid[0].xyz) * eu.probeGrid[0].w);
        const float3 d = eu.probeGrid[1].xyz;
        if (all(c >= 0.0) && all(c < d)) cube = uint(pidx[uint(c.x + d.x * (c.y + d.y * c.z))]);
    }
    const float3 a = abs(r);
    uint face;
    float2 st;
    float ma;
    if (a.x >= a.y && a.x >= a.z) ma = a.x, face = r.x >= 0.0 ? 0 : 1, st = r.x >= 0.0 ? float2(-r.z, -r.y) : float2(r.z, -r.y);
    else if (a.y >= a.z) ma = a.y, face = r.y >= 0.0 ? 2 : 3, st = r.y >= 0.0 ? float2(r.x, r.z) : float2(r.x, -r.z);
    else ma = a.z, face = r.z >= 0.0 ? 4 : 5, st = r.z >= 0.0 ? float2(r.x, -r.y) : float2(-r.x, -r.y);
    const float2 uv = st / max(ma, 1e-6) * 0.5 + 0.5;
    return env.sample(es, uv, cube * 6 + face, level(lod)).rgb;
}
#ifdef IW2_ENH_RT
// Instance masks of the ray tracing scene (metal::SceneRT): the static world 1, the moving objects 2, the alpha-tested world 4, the
// player's shadow-only body 8. A ray meets the alpha-tested world only as whole triangles (every traversal is opaque): the
// shader tests the nearest one's alpha and, where it is cut out, goes on behind it, at most IW2_RT_ALPHA_STEPS triangles deep.
#define IW2_RT_MASK_OPAQUE 0x03
#define IW2_RT_MASK_ALPHA 0x04
#define IW2_RT_ALPHA_STEPS 6
// Alpha test of a ray's hit on an alpha-tested world triangle (stage 5): the triangle's UVs from the world buffers, its
// material's alpha mask layer and alpha function from the geometry table (x first index, y layer, z the AlphaFunc).
static bool rt_alpha_pass(uint geom, uint prim, float2 bary, const device float* vtx, const device uint* idx, const device uint4* tab,
                          texture2d_array<float> masks) {
    constexpr sampler ms(filter::linear, address::repeat);
    const uint4 t = tab[geom];
    const uint i0 = idx[t.x + prim * 3], i1 = idx[t.x + prim * 3 + 1], i2 = idx[t.x + prim * 3 + 2];
    const float2 uv = float2(vtx[i0 * 22 + 7], vtx[i0 * 22 + 8]) * (1.0 - bary.x - bary.y) + float2(vtx[i1 * 22 + 7], vtx[i1 * 22 + 8]) * bary.x +
                      float2(vtx[i2 * 22 + 7], vtx[i2 * 22 + 8]) * bary.y;
    const float a = rint(saturate(masks.sample(ms, uv, t.y).r) * 255.0);
    return t.z == 1 ? a >= 128.0 : t.z == 2 ? a > 0.0 : t.z == 3 ? a < 128.0 : true; // GE128, GT0, LT128 pass
}
// Ray-traced reflection (docs/render-enhanced.md "Stage 5"): one mirror ray against the scene. A hit that is on screen and in front
// of the opaque depth takes the previous frame's image there (textured, lit, with the moving objects); another hit takes the
// reflection probe of its own cell; a miss takes the environment as before (sky or probe). Returns false where the ray tracing is off or the surface too rough.
template <typename E>
static bool enh_rt_reflection(float3 wp, float3 r, float a, constant EnhFragU& eu, E env, sampler es,
                              const device uchar* pidx, texture2d<float> hist, sampler hs, texture2d<float> dep, sampler ds
                              ENH_RT_PARAM, thread float3& outRefl) {
    if (eu.rtParams.x < 0.5 || a > eu.rtParams.y) return false;
    metal::raytracing::ray ray;
    ray.origin = wp + r * 1.0;
    ray.direction = r;
    ray.min_distance = 0.5;
    ray.max_distance = eu.rtParams.z;
    // The opaque scene first, then the alpha-tested world in front of that hit, triangle by triangle: no query here ever hands
    // triangle candidates back to the shader (docs/render-enhanced.md "GPU errors").
    metal::raytracing::intersection_query<metal::raytracing::instancing, metal::raytracing::triangle_data> q;
    metal::raytracing::intersection_params qp;
    qp.assume_geometry_type(metal::raytracing::geometry_type::triangle);
    qp.force_opacity(metal::raytracing::forced_opacity::opaque);
    q.reset(ray, rtScene, IW2_RT_MASK_OPAQUE, qp); // not the player's shadow-only body (instance mask 8)
    q.next();
    const bool solidHit = q.get_committed_intersection_type() != metal::raytracing::intersection_type::none;
    float hitDist = solidHit ? q.get_committed_distance() : ray.max_distance;
    bool hit = solidHit;
    float from = ray.min_distance;
    for (int card = 0; card < IW2_RT_ALPHA_STEPS; ++card) {
        metal::raytracing::ray ar = ray;
        ar.min_distance = from;
        ar.max_distance = hitDist;
        q.reset(ar, rtScene, IW2_RT_MASK_ALPHA, qp);
        q.next();
        if (q.get_committed_intersection_type() == metal::raytracing::intersection_type::none) break;
        const float d = q.get_committed_distance();
        if (rt_alpha_pass(q.get_committed_geometry_id(), q.get_committed_primitive_id(), q.get_committed_triangle_barycentric_coord(), rtVtx,
                          rtIdx, rtTab, rtAlpha)) {
            hitDist = d, hit = true;
            break;
        }
        from = max(d + 0.05, d * 1.0001); // through the cut-out part of this triangle
    }
    const float lod = a * eu.specParams.w;
    if (!hit) {
        outRefl = eu.rtParams.w > 0.5 ? float3(0, 0, 4) : enh_env(env, es, pidx, eu, wp, r, lod); // nothing in the way: as without ray tracing
        return true;
    }
    const float3 hp = ray.origin + r * hitDist;
    const float4 c = eu.viewProj * float4(hp, 1.0);
    if (c.w > 1.0 && eu.ssrParams.z > 0.5) {
        const float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (all(uv >= 0.0) && all(uv <= 1.0)) {
            const float cz = dep.sample(ds, uv).r;
            const float ws = cz < eu.ssrParams.w ? (cz - eu.ssrParams.y) / eu.ssrParams.x : 1e9;
            if (abs(c.w - ws) < max(c.w * 0.03, 8.0)) { // the hit is the visible surface there
                const float4 pc = eu.prevViewProj * float4(hp, 1.0);
                const float2 puv = float2(pc.x / pc.w * 0.5 + 0.5, 0.5 - pc.y / pc.w * 0.5);
                if (all(puv >= 0.0) && all(puv <= 1.0)) {
                    outRefl = eu.rtParams.w > 0.5 ? float3(4, 0, 0) : max(hist.sample(hs, puv).rgb, 0.0);
                    return true;
                }
            }
        }
    }
    outRefl = eu.rtParams.w > 0.5 ? float3(0, 4, 0) : enh_env(env, es, pidx, eu, hp - r * 16.0, r, lod); // the probe of the hit's cell
    return true;
}
#endif
template <typename E>
static float3 enh_reflection_color(float3 wp, float3 r, float a, float4 fragPos, constant EnhFragU& eu, E env, sampler es,
                                   const device uchar* pidx, texture2d<float> hist, sampler hs, texture2d<float> dep, sampler ds
                                   ENH_RT_PARAM, bool allowSsr = true) {
    float3 refl = enh_env(env, es, pidx, eu, wp, r, a * eu.specParams.w);
#ifdef IW2_ENH_RT
    if (allowSsr && enh_rt_reflection(wp, r, a, eu, env, es, pidx, hist, hs, dep, ds ENH_RT_PASS, refl)) return refl;
#endif
    if (allowSsr && eu.ssrParams.z > 0.5 && a < 0.45) { // screen-space ray in $floatz, 20 steps up to ~1000 units
        const float noise = fract(52.9829189 * fract(dot(fragPos.xy, float2(0.06711056, 0.00583715))));
        float t = 4.0 + noise * 8.0;
        for (int i = 0; i < 20; ++i) {
            const float3 q = wp + r * t;
            const float4 c = eu.viewProj * float4(q, 1.0);
            if (c.w <= 1.0) break;
            const float2 uv = float2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
            if (any(uv < 0.0) || any(uv > 1.0)) break;
            const float cz = dep.sample(ds, uv).r;
            if (cz < eu.ssrParams.w) {
                const float ws = (cz - eu.ssrParams.y) / eu.ssrParams.x;
                const float diff = c.w - ws;
                if (diff > 0.0 && diff < max(t * 0.08, 6.0)) {
                    const float4 pc = eu.prevViewProj * float4(q, 1.0);
                    const float2 puv = float2(pc.x / pc.w * 0.5 + 0.5, 0.5 - pc.y / pc.w * 0.5);
                    if (all(puv >= 0.0) && all(puv <= 1.0)) {
                        const float2 edge = saturate(min(puv, 1.0 - puv) * 10.0);
                        const float conf = edge.x * edge.y * saturate(1.0 - (a - 0.25) * 5.0) * saturate(1.0 - float(i) / 20.0 * 0.5);
                        refl = mix(refl, max(hist.sample(hs, puv).rgb, 0.0), conf);
                    }
                    break;
                }
            }
            t *= 1.25;
        }
    }
    return refl;
}
// Screen-space rays only for the reflective surface classes and water (allowSsr); other specular surfaces reflect the sky alone.
static float3 enh_reflection(float3 wp, float3 n, float3 v, float3 f0, float power, float4 fragPos, constant EnhFragU& eu, texture2d_array<float> env,
                             sampler es, const device uchar* pidx, texture2d<float> hist, sampler hs, texture2d<float> dep, sampler ds
                             ENH_RT_PARAM, bool allowSsr = false) {
    const float a = enh_ggx_alpha(power);
    const float nv = saturate(dot(n, v));
    const float3 refl = enh_reflection_color(wp, reflect(-v, n), a, fragPos, eu, env, es, pidx, hist, hs, dep, ds ENH_RT_PASS, allowSsr);
    const float3 f = f0 + (max(float3(1.0 - a), f0) - f0) * pow(1.0 - nv, 5.0);
    return refl * f;
}

// Shadow of a dynamic point light (docs/render-enhanced.md "Shadowed effect lights"): the face of the light-to-point vector v in the
// light's 3 x 2 tile block of the atlas (game::cubeFace axes), 4 compare taps. ls: x on, y near, z far, w the light's tile row.
static float enh_light_shadow(float3 v, float3 n, float4 ls, depth2d<float> atlas, sampler ss) {
    v += n * 1.0 - normalize(v) * 0.5; // normal offset and a small pull towards the light
    const float3 a = abs(v);
    int face;
    float3 fwd, up;
    if (a.x >= a.y && a.x >= a.z) face = v.x >= 0.0 ? 0 : 1, fwd = float3(sign(v.x), 0, 0), up = float3(0, 0, 1);
    else if (a.y >= a.z) face = v.y >= 0.0 ? 2 : 3, fwd = float3(0, sign(v.y), 0), up = float3(0, 0, 1);
    else face = v.z >= 0.0 ? 4 : 5, fwd = float3(0, 0, sign(v.z)), up = float3(1, 0, 0);
    const float3 right = cross(fwd, up);
    const float d = dot(v, fwd);
    float2 uv = float2(dot(v, right), dot(v, up)) / d * float2(0.5, -0.5) + 0.5;
    const float2 tex = 1.0 / float2(atlas.get_width(), atlas.get_height());
    const float2 tileSize = float2(1.0 / 3.0, 1.0 / (2.0 * 6.0)); // 4 dynamic lights + 2 baked lights
    uv = clamp(uv, 1.5 * tex / tileSize, 1.0 - 1.5 * tex / tileSize);
    const float2 base = float2(float(face % 3), float(face / 3) + 2.0 * ls.w) * tileSize;
    const float ref = ls.z / (ls.z - ls.y) - ls.z * ls.y / ((ls.z - ls.y) * d) - 0.0005;
    float lit = 0.0;
    for (int k = 0; k < 4; ++k) {
        const float2 o = float2((k & 1) ? 0.5 : -0.5, (k & 2) ? 0.5 : -0.5) * tex;
        lit += atlas.sample_compare(ss, base + uv * tileSize + o, ref);
    }
    return lit * 0.25;
}

// Shadows of moving objects in the map's baked lights (docs/render-enhanced.md "Baked light shadows"): for the strongest lights near
// the camera the light shadow atlas holds the moving casters; where a point is in such a shadow, our estimate of that light's
// contribution (game::mapLightFalloff times N.L times its colour), at most the baked light itself, is taken away.
static float enh_light_shadow(float3 v, float3 n, float4 ls, depth2d<float> atlas, sampler ss);
static float3 enh_baked_shadow_loss(float3 wp, float3 n, float3 baked, constant EnhFragU& eu, constant EnhDrawU& du, depth2d<float> atlas,
                                    sampler ss, texture2d<float> aoTex, sampler as, float4 fragPos) {
    float3 loss = 0.0;
    const int count = int(eu.bsParams.x + 0.5);
    // stage 5: the lamps' visibility traced against the moving objects (the AO image's alpha, weighted by each lamp's light)
    const bool traced = eu.bsParams.z > 0.5;
    const float tracedVis = traced && enh_screen_terms(fragPos, eu, du, aoTex, as) ? aoTex.sample(as, fragPos.xy * eu.aoParams.xy).a : 1.0;
    for (int i = 0; i < count; ++i) {
        const float3 d = eu.bsPos[i].xyz - wp;
        const float dist = length(d);
        if (dist >= eu.bsPos[i].w || dist < 1e-3) continue;
        const float ndl = dot(n, d / dist);
        if (ndl <= 0.0) continue;
        const float sh = traced ? tracedVis : enh_light_shadow(wp - eu.bsPos[i].xyz, n, float4(1.0, eu.bsParams.y, eu.bsPos[i].w, eu.bsColor[i].w), atlas, ss);
        if (sh >= 1.0) continue;
        float f = 1.0 - dist / eu.bsPos[i].w;
        loss += (1.0 - sh) * eu.bsColor[i].rgb * (f * f * ndl);
    }
    return min(loss, baked);
}

// The model's light-grid lattice (one point = six coefficient vectors + the sun bit) interpolated at a world point.
static float3 probe_lighting_c(float3 n, thread const float4* c);
static float3 enh_lattice_probe(float3 wp, float3 n, constant EnhDrawU& du, const device float4* lat, thread float& sunOut) {
    const int3 dims = int3(du.lattice.yzw + 0.5);
    const float3 g = clamp((wp - du.origin.xyz) / du.step.xyz, float3(0.0), float3(dims - 1));
    const int3 i0 = min(int3(floor(g)), dims - 2);
    const float3 f = g - float3(i0);
    float4 c[6] = {float4(0.0), float4(0.0), float4(0.0), float4(0.0), float4(0.0), float4(0.0)};
    float sun = 0.0;
    for (int k = 0; k < 8; ++k) {
        const int3 o = int3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        const int3 q = i0 + o;
        const float w = (o.x ? f.x : 1.0 - f.x) * (o.y ? f.y : 1.0 - f.y) * (o.z ? f.z : 1.0 - f.z);
        const int base = (int(du.lattice.x + 0.5) + (q.z * dims.y + q.y) * dims.x + q.x) * 7;
        for (int j = 0; j < 6; ++j) c[j] += w * lat[base + j];
        sun += w * lat[base + 6].x;
    }
    sunOut = sun;
    return probe_lighting_c(n, c);
}
)MSL"
