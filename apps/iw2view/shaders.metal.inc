// Map viewer shaders (MSL), written for this project as an own reimplementation. The behaviour (formulas, technique structure) was
// read from the shipped game shaders and is reproduced for fidelity; the comments below cite the source file and, in places, a
// single expression. This is not a mechanical translation and no shader files are included in this repository.
// Blocks inside #ifdef IW2_ENHANCED belong to the enhanced rendering mode (docs/render-enhanced.md): an openiw2 addition of our own
// design, not derived from the shipped shaders, compiled only into the enhanced shader library.
R"MSL(
#include <metal_stdlib>
using namespace metal;
#ifndef IW2_MIP
#define IW2_MIP // enhanced render scale: a texture mip bias on the material samples (empty in the default library)
#endif

struct VertexIn {
    float3 position [[attribute(0)]];
    float3 normal   [[attribute(1)]];
    float4 color    [[attribute(2)]];
    float2 uv       [[attribute(3)]];
    float2 lmUv     [[attribute(4)]];
    float3 light    [[attribute(5)]];
    float3 tangent  [[attribute(6)]];
    float3 binormal [[attribute(7)]];
    float2 wave     [[attribute(8)]]; // flag techniques: x = cloth wave weight (vertex alpha), y = offset scale; 0 elsewhere
};

struct VertexUniforms {
    float4x4 viewProj;
    float4 eye;
    float4x4 model;
};

struct VertexOut {
    float4 position [[position]];
    float3 normal;
    float4 color;
    float2 uv;
    float2 lmUv;
    float3 light;
    float3 eyeVec;
};

// Fixed-function alpha test on the shader's output alpha (docs/spec/material.md "Alpha test"): mode 1 GE128, 2 GT0, 3 LT128, otherwise none.
static bool alpha_rejected(float mode, float alpha) {
    if (mode > 3.5) mode -= 8.0; // alpha-to-coverage encoding (docs/spec/material.md "Multisampling")
    const float a8 = rint(saturate(alpha) * 255.0);
    if (mode > 2.5) return a8 >= 128.0;
    if (mode > 1.5) return a8 == 0.0;
    if (mode > 0.5) return a8 < 128.0;
    return false;
}

// Alpha-tested pass with multisampling: params.x is the function + 8 and the output alpha is the coverage. GE128 becomes a
// one-pixel ramp around the reference, so an edge covers part of the samples instead of flipping a whole pixel.
static bool uses_coverage_ramp(float mode) { return mode > 8.5 && mode < 9.5; }
static float coverage_alpha(float mode, float alpha) {
    if (!uses_coverage_ramp(mode)) return 1.0;
    return saturate((alpha - 128.0 / 255.0) / max(fwidth(alpha), 1e-4) + 0.5);
}

// Clip position of a world / model vertex, shared by every vertex shader that draws world or model surfaces. Every overlaid pass (a
// decal reusing the triangles of the surface under it, the l_point light passes, the multiply fog pass) relies on bit-identical
// depth to pass LessEqual. Sharing the source expression is not enough: with fast math the compiler contracts and reorders the
// multiply-adds differently in each vertex function, depending on what else that function computes. Explicit fma calls fix the
// rounding of every step, so vs_main and vs_spec agree on every vertex.
static float4 world_clip(float4x4 viewProj, float4x4 model, float3 p, float depthBias) {
    const float4 w = fma(model[2], float4(p.z), fma(model[1], float4(p.y), fma(model[0], float4(p.x), model[3])));
    float4 c = fma(viewProj[3], float4(w.w), fma(viewProj[2], float4(w.z), fma(viewProj[1], float4(w.y), viewProj[0] * float4(w.x))));
    c.z = fma(depthBias, c.w, c.z); // polygon offset: constant depth bias (D3DRS_DEPTHBIAS)
    return c;
}

// Flag cloth wave of the lit flag techniques (docs/spec/material.md "Flag techniques", assets::flagWave): three travelling
// sine waves over (1 - u, 1 - v), weighted by the vertex alpha, move the vertex along its normal in model space and tilt the
// normal towards the tangent frame. gameTime.w is the render time in seconds (vertex uniform slot 1, every vertex shader
// that draws flag surfaces through the lit techniques). A zero weight leaves position and normal unchanged.
struct GameTimeU { float4 gameTime; float4 rigid; }; // rigid.x = 1: static model flags stay unbent (fog in the scene)
struct ClothWave { float length, angleDeg, speed, amp; };
static void flag_flap(float2 wave, float2 uv, float seconds, float3 tangent, float3 binormal, thread float3& p, thread float3& n) {
    if (wave.x == 0.0) return;
    const ClothWave k[3] = {{1.73, 4.0, 0.9, 1.5}, {0.75, -10.0, 1.5, 0.6}, {0.31, 15.0, 1.2, 0.34}};
    const float2 c = 1.0 - uv;
    float sum = 0.0, slopeU = 0.0, slopeV = 0.0;
    for (int i = 0; i < 3; ++i) {
        const float ang = k[i].angleDeg * (M_PI_F / 180.0);
        const float du = cos(ang) / k[i].length, dv = sin(ang) / k[i].length;
        const float phase = 2.0 * M_PI_F * (du * c.x + dv * c.y + k[i].speed * seconds);
        sum += k[i].amp * sin(phase);
        slopeU += k[i].amp * du * cos(phase);
        slopeV += k[i].amp * dv * cos(phase);
    }
    p += n * (5.0 * wave.x * sum * wave.y);
    const float tu = atan(slopeU) * wave.x, tv = atan(slopeV) * wave.x;
    n = tu * tangent + tv * binormal + sqrt(max(0.0, 1.0 - (tu * tu + tv * tv))) * n;
}

vertex VertexOut vs_main(VertexIn in [[stage_in]], constant VertexUniforms& u [[buffer(0)]], constant GameTimeU& gt [[buffer(1)]]) {
    VertexOut o;
    float3 pos = in.position, nrm = in.normal;
    flag_flap(in.wave, in.uv, gt.gameTime.w, in.tangent, in.binormal, pos, nrm);
    o.position = world_clip(u.viewProj, u.model, pos, u.eye.w);
    o.normal = (u.model * float4(nrm, 0.0)).xyz;
    o.color = in.color;
    o.uv = in.uv;
    o.lmUv = in.lmUv;
    o.light = in.light;
    o.eyeVec = (u.model * float4(pos, 1.0)).xyz - u.eye.xyz;
    return o;
}

struct FragmentUniforms {
    float4 sunDirection;   // xyz: direction towards the sun
    float4 sunColor;       // rgb: sun color * intensity
    float4 lmWeights;      // weights applied to the four lightmap coefficients
    float4 params;
    float4 ambient;        // entity light: rgb ambient from the light grid, w = sun visibility         // x: alpha test (1 = on), y: 1 = lightmap, 2 = vertex light, 3 = entity light, z: lightmap scale, w: fullbright
    float4 scroll;         // x: V offset subtracted from uv (the scroll technique subtracts the game-time value from the V coordinate)
    float4 fogParams;      // x: 1 = fog on, y: scale, z: shift (linear factor = dist * scale + shift, lib/fogcalc.hlsl)
    float4 fogColor;       // rgb
    float4 probe[6];       // light-grid coefficients R0,R1,G0,G1,B0,B1; used when sunDirection.w > 0.5
};

static float probe_smooth(float t) { return (3.0 - 2.0 * t) * t * t; }
// lightprobe.hlsl ProbeLighting(N): cube-weight the eight light-grid corner colours (mirrors assets::LightGrid::weights).
static float3 probe_lighting(float3 n, constant FragmentUniforms& u) {
    const float t0 = n.x * 0.81649655 + n.z * 0.57735026;
    const float t1 = n.x * -0.40824828 + n.y * 0.70710677 + n.z * 0.57735026;
    const float t2 = n.x * -0.40824828 - n.y * 0.70710677 + n.z * 0.57735026;
    const float m = max(max(abs(t0), abs(t1)), max(abs(t2), 1e-6));
    const float a = probe_smooth((t0 / m + 1.0) * 0.5), b = probe_smooth((t1 / m + 1.0) * 0.5);
    const float s0 = probe_smooth(0.5 - t2 / m * 0.5), s1 = probe_smooth((t2 / m + 1.0) * 0.5);
    const float4 w0 = float4((1 - a) * (1 - b), (1 - b) * a, (1 - a) * b, b * a) * s0;
    const float4 w1 = float4((1 - a) * (1 - b), (1 - b) * a, (1 - a) * b, b * a) * s1;
    return float3(dot(w0, u.probe[0]) + dot(w1, u.probe[1]), dot(w0, u.probe[2]) + dot(w1, u.probe[3]), dot(w0, u.probe[4]) + dot(w1, u.probe[5]));
}

#ifdef IW2_ENHANCED
// Enhanced mode (docs/render-enhanced.md): probe_lighting with the coefficients interpolated from the model's light-grid lattice.
static float3 probe_lighting_c(float3 n, thread const float4* c) {
    const float t0 = n.x * 0.81649655 + n.z * 0.57735026;
    const float t1 = n.x * -0.40824828 + n.y * 0.70710677 + n.z * 0.57735026;
    const float t2 = n.x * -0.40824828 - n.y * 0.70710677 + n.z * 0.57735026;
    const float m = max(max(abs(t0), abs(t1)), max(abs(t2), 1e-6));
    const float a = probe_smooth((t0 / m + 1.0) * 0.5), b = probe_smooth((t1 / m + 1.0) * 0.5);
    const float s0 = probe_smooth(0.5 - t2 / m * 0.5), s1 = probe_smooth((t2 / m + 1.0) * 0.5);
    const float4 w0 = float4((1 - a) * (1 - b), (1 - b) * a, (1 - a) * b, b * a) * s0;
    const float4 w1 = float4((1 - a) * (1 - b), (1 - b) * a, (1 - a) * b, b * a) * s1;
    return float3(dot(w0, c[0]) + dot(w1, c[1]), dot(w0, c[2]) + dot(w1, c[3]), dot(w0, c[4]) + dot(w1, c[5]));
}
#endif

static float3 apply_fog(float3 rgb, float dist, constant FragmentUniforms& u) {
    if (u.fogParams.x < 0.5) return rgb;
    const float f = u.fogParams.w != 0.0 ? exp(dist * u.fogParams.w) : dist * u.fogParams.y + u.fogParams.z; // Fog_ExponentialFactor / Fog_LinearFactor
    return mix(u.fogColor.rgb, rgb, clamp(f, 0.0, 1.0)); // Fog_PixelCalc
}

fragment float4 fs_main(VertexOut in [[stage_in]],
                        constant FragmentUniforms& u [[buffer(0)]],
                        texture2d<float> colorMap [[texture(0)]],
                        texture2d_array<float> lmCoeffs [[texture(1)]],
                        texture2d<float> lmSun [[texture(2)]],
                        sampler colorSampler [[sampler(0)]],
                        sampler lmSampler [[sampler(1)]],
                        sampler sunSampler [[sampler(2)]],
                        texture2d<float> detailMap [[texture(3)]],
                        sampler detailSampler [[sampler(3)]]
#ifdef IW2_ENHANCED
                        , ENH_FS_ARGS(4)
#endif
                        ) {
    const float2 uv = in.uv - float2(0.0, u.scroll.x);
    float4 tex0 = colorMap.sample(colorSampler, uv IW2_MIP);
    // Detail texture (shade library, USE_DETAIL variant): the detail sample, centred on 0.5, is added to the base colour before the vertex colour multiply.
    if (u.scroll.y > 0.5) tex0.rgb += detailMap.sample(detailSampler, in.uv * u.scroll.zw IW2_MIP).rgb - 0.5;
    float4 base = tex0 * in.color;
    if (!uses_coverage_ramp(u.params.x) && alpha_rejected(u.params.x, base.a)) discard_fragment();
    const float outA = u.params.x > 3.5 ? coverage_alpha(u.params.x, base.a) : u.params.x < -0.5 ? 1.0 : base.a; // params.x -1: USE_ALPHA 0 technique (MatInfo::alphaOne)

    if (u.params.y > 4.5) { // multiply fog fix-up (second pass of vertcol_mul_lfog / _efog, stateMap multiply_fog: One, One):
        // adds (1 - Cm) · fogColor · (1 - f), so a multiply decal darkens the unfogged colour only (lib/multiply_fog.hlsl).
        float4 t = colorMap.sample(colorSampler, in.uv IW2_MIP);
        const float3 oneMinusCm = in.color.a - t.rgb * in.color.rgb * in.color.a;
        const float d = length(in.eyeVec);
        const float f = u.fogParams.w != 0.0 ? exp(d * u.fogParams.w) : d * u.fogParams.y + u.fogParams.z;
        return float4(oneMinusCm * saturate(1.0 - f) * u.fogColor.rgb, 1.0);
    }
    if (u.params.y > 3.5) { // effect_multiply: blends the texture towards white by the vertex alpha, no light
        float4 t = colorMap.sample(colorSampler, in.uv IW2_MIP);
        return float4((1.0 - in.color.a) + t.rgb * in.color.rgb * in.color.a, 1.0);
    }
    float3 light;
#ifdef IW2_ENHANCED
    float3 enhExtraSpec = 0.0;
#endif
    if (u.params.w > 0.5) {
        light = float3(1.0);
    } else if (u.params.y > 2.5) {
        float ndl = max(dot(normalize(in.normal), u.sunDirection.xyz), 0.0);
#ifdef IW2_ENHANCED
        const float3 wpE = in.eyeVec + eu.eye.xyz;
        float sunE = u.ambient.w;
        float3 amb = u.sunDirection.w > 0.5 ? probe_lighting(normalize(in.normal), u) : u.ambient.rgb;
        if (du.lattice.w > 0.5) amb = enh_lattice_probe(wpE, normalize(in.normal), du, lattice, sunE);
        if (sunE * ndl > 0.0 && du.step.w < 0.5) {
            const float2 wv = enh_world_sun(wpE, normalize(in.normal), ENH_WORLD_SHADOWS);
            sunE = min(sunE, mix(1.0, wv.x, wv.y)) * enh_sun_shadow(wpE, normalize(in.normal), eu, shadowMap, shadowSampler);
        }
        const float2 aoE = ENH_AO(in.position);
        light = (amb + ENH_GI(in.position)) * aoE.x + sunE * aoE.y * ndl * u.sunColor.rgb;
#else
        const float3 amb = u.sunDirection.w > 0.5 ? probe_lighting(normalize(in.normal), u) : u.ambient.rgb;
        light = amb + u.ambient.w * ndl * u.sunColor.rgb;
#endif
    } else if (u.params.y > 1.5) {
        light = in.light; // baked per vertex from the light grid
#ifdef IW2_ENHANCED
        // Static models: the baked light holds sunVis * N.L * sun (lmUv.x = the model's sun visibility); the dynamic shadow takes
        // its share of that term away.
        const float ndlS = max(dot(normalize(in.normal), u.sunDirection.xyz), 0.0);
        if (ndlS > 0.0) { // the world cascades replace the model's one baked sun bit where they reach; moving casters multiply
            const float3 wpS = in.eyeVec + eu.eye.xyz;
            const float2 wv = enh_world_sun(wpS, normalize(in.normal), ENH_WORLD_SHADOWS);
            float visS = mix(in.lmUv.x, wv.x, wv.y);
            if (visS > 0.0) visS *= enh_sun_shadow(wpS, normalize(in.normal), eu, shadowMap, shadowSampler);
            light += (visS - in.lmUv.x) * ndlS * u.sunColor.rgb;
            const float2 aoS = ENH_AO(in.position); // AO on the baked probe part, the contact shadow on the sun part
            const float3 sunPart = min(light, float3(visS * ndlS) * u.sunColor.rgb);
            light = (light - sunPart) * aoS.x + sunPart * aoS.y + ENH_GI(in.position);
        } else {
            light = light * ENH_AO(in.position).x + ENH_GI(in.position);
        }
#endif
    } else if (u.params.y > 0.5) {
        float4 r = lmCoeffs.sample(lmSampler, in.lmUv, 0);
        float4 g = lmCoeffs.sample(lmSampler, in.lmUv, 1);
        float4 b = lmCoeffs.sample(lmSampler, in.lmUv, 2);
        float3 lm = float3(dot(r, u.lmWeights), dot(g, u.lmWeights), dot(b, u.lmWeights)) * u.params.z;
        float sunVis = lmSun.sample(sunSampler, in.lmUv).r;
        float ndl = max(dot(normalize(in.normal), u.sunDirection.xyz), 0.0);
#ifdef IW2_ENHANCED
        if (sunVis > 0.0 && ndl > 0.0) {
            const float3 wpW = in.eyeVec + eu.eye.xyz;
            const float2 wv = enh_world_sun(wpW, normalize(in.normal), ENH_WORLD_SHADOWS);
            sunVis = min(sunVis, mix(1.0, wv.x, wv.y)) * enh_sun_shadow(wpW, normalize(in.normal), eu, shadowMap, shadowSampler);
        }
        const float2 aoW = ENH_AO(in.position);
        lm = lm * aoW.x + ENH_GI(in.position);
        sunVis *= aoW.y;
        if (eu.bsParams.x > 0.5) lm -= enh_baked_shadow_loss(in.eyeVec + eu.eye.xyz, normalize(in.normal), lm, ENH_BAKED_SHADOW);
        // (blended surfaces have no screen-space depth of their own: their reflection needs the ray tracing)
        if (du.origin.x > 0.5 && eu.specParams.x > 0.5 && (du.origin.w < 0.5 || eu.rtParams.x > 0.5)) {
            // reflective surface class without a specular map (water, glass / ice, metal): our own GGX parameters
            const int cls = int(du.origin.x + 0.5);
            const float3 f0 = cls == 3 ? base.rgb * 0.6 : float3(0.02);
            const float pw = cls == 1 ? 600.0 : cls == 2 ? 200.0 : 40.0;
            const float3 nW = normalize(in.normal), vW = normalize(-in.eyeVec);
            const float occ = saturate(dot(lm + sunVis * ndl * u.sunColor.rgb, float3(0.333)) * 1.5);
            enhExtraSpec = enh_ggx_sun(nW, vW, u.sunDirection.xyz, f0, pw) * u.sunColor.rgb * sunVis * eu.specParams.y +
                           enh_reflection(in.eyeVec + eu.eye.xyz, nW, vW, f0, pw, in.position, ENH_REFLECT, true) * occ * eu.specParams.z +
                           enh_map_light_spec(in.eyeVec + eu.eye.xyz, nW, vW, f0, pw, eu) * saturate(dot(lm, float3(0.333)) * 3.0) * eu.specParams.y;
            if (cls == 1) base.rgb *= 0.85; // water darkens under its own reflection
        }
#endif
        light = lm + sunVis * ndl * u.sunColor.rgb;
    } else {
        float ndl = max(dot(normalize(in.normal), u.sunDirection.xyz), 0.0);
        light = float3(0.45) + ndl * u.sunColor.rgb * 0.6;
    }
#ifdef IW2_ENHANCED
    return float4(apply_fog(base.rgb * light + enhExtraSpec, length(in.eyeVec), u), outA);
#else
    return float4(apply_fog(base.rgb * light, length(in.eyeVec), u), outA);
#endif
}

struct SkyOut {
    float4 position [[position]];
    float3 dir;
};

vertex SkyOut vs_sky(VertexIn in [[stage_in]], constant VertexUniforms& u [[buffer(0)]]) {
    SkyOut o;
    o.position = u.viewProj * float4(in.position, 1.0);
    o.dir = in.position - u.eye.xyz;
    return o;
}

fragment float4 fs_sky(SkyOut in [[stage_in]], texturecube<float> sky [[texture(0)]], sampler s [[sampler(0)]]) {
    return float4(sky.sample(s, in.dir).rgb, 1.0);
}
// water_l_sun.tech / lib/water.hlsl. normalMap = the FFT-generated map (src/game/watersim.cpp), only .r is read.
struct WaterOut {
    float4 position [[position]];
    float4 color;
    float2 uv;
    float3 eyeVector;
};

vertex WaterOut vs_water(VertexIn in [[stage_in]], constant VertexUniforms& u [[buffer(0)]]) {
    WaterOut o;
    o.position = u.viewProj * (u.model * float4(in.position, 1.0));
    o.color = in.color;
    o.uv = in.uv;
    o.eyeVector = (u.model * float4(in.position, 1.0)).xyz - u.eye.xyz;
    return o;
}

static float water_turbulance(texture2d<float> normalMap, sampler sm, float2 uv) {
    float t = 0.0, scale = 1.0;
    for (int i = 0; i < 3; ++i) { // lacunarity 3.7, scaleRate 0.6
        t += normalMap.sample(sm, uv).r * scale;
        uv *= 3.7;
        scale *= 0.6;
    }
    return t;
}

fragment float4 fs_water(WaterOut in [[stage_in]], constant FragmentUniforms& u [[buffer(0)]],
                         texturecube<float> cubicEnvMap [[texture(0)]], texture2d<float> normalMap [[texture(1)]],
                         sampler s [[sampler(0)]], sampler sm [[sampler(1)]]
#ifdef IW2_ENHANCED
                         , ENH_FS_ARGS(2)
#endif
                         ) {
    float3 eyeDir = normalize(in.eyeVector);
    float2 uv = in.uv;
    float h = 0.5; // one parallax iteration
    float error = h - normalMap.sample(sm, uv * 0.5).x;
    h -= error;
    uv = uv + error * eyeDir.xy * (1.5 / 64.0);
    float h00 = water_turbulance(normalMap, sm, uv);
    float h10 = water_turbulance(normalMap, sm, uv + float2(0.5 / 128.0, 0.0));
    float h01 = water_turbulance(normalMap, sm, uv + float2(0.0, 0.5 / 128.0));
    float3 n = normalize(float3(h10 - h00, h01 - h00, 1.0));
    float3 r = reflect(eyeDir, n);
    float specularDot = max(0.0, dot(r, u.sunDirection.xyz));
    r.z = abs(r.z);
    float4 env = cubicEnvMap.sample(s, r);
#ifdef IW2_ENHANCED
    // screen-space reflection of the scene where the ray hits it, the water's own cube elsewhere (docs/render-enhanced.md)
    if (eu.ssrParams.z > 0.5 || eu.rtParams.x > 0.5) // (ray-traced reflections need no history: off-screen hits take the probe)
        env.rgb = enh_reflection_color(in.eyeVector + eu.eye.xyz, normalize(r), 0.05, in.position, eu, cubicEnvMap, s, probeIdx, histTex, histSampler, depthTex, depthSampler ENH_RT_PASS);
#endif
    float3 diffuse = u.ambient.rgb * n.z; // waterColor.rgb
    float3 lit = mix(diffuse, env.rgb, env.a);
#ifdef IW2_ENHANCED
    // moving objects' sun shadow on the water: darkens it and takes the sun's glint away (docs/render-enhanced.md "Water shadows")
    const float sunVis = enh_water_sun(in.eyeVector + eu.eye.xyz, u.sunDirection.xyz, in.position.xy, eu, shadowMap, shadowSampler ENH_RT_PASS);
    lit *= mix(1.0 - eu.waterParams.z, 1.0, sunVis);
    specularDot *= sunVis;
#endif
    lit += pow(specularDot, 64.0) * u.sunColor.rgb;
    return float4(apply_fog(lit, length(in.eyeVector), u), in.color.a);
}
// lmap_s (techniques lmap_s*, shaders lib/lightmap.hlsl + phong.hlsl + normalmap.hlsl with USE_SPECULAR). World geometry only.
// Constants: lightSpecular0 = lightColor0 * r_specularColorScale (default 1).
struct SpecVertexIn {
    float3 position [[attribute(0)]];
    float3 normal   [[attribute(1)]];
    float4 color    [[attribute(2)]];
    float2 uv       [[attribute(3)]];
    float2 lmUv     [[attribute(4)]];
    float3 tangent  [[attribute(6)]];
    float3 binormal [[attribute(7)]];
};

struct SpecVertexUniforms {
    float4x4 viewProj;
    float4 eye;
    float4x4 model;
    float4 sun; // lightPosition0 (direction towards the sun)
};

struct SpecVertexOut {
    float4 position [[position]];
    float3 normal;
    float3 tangent;
    float3 binormal;
    float4 color;
    float2 uv;
    float2 lmUv;
    float3 halfAngle;
    float3 eyeVec;
};

vertex SpecVertexOut vs_spec(SpecVertexIn in [[stage_in]], constant SpecVertexUniforms& u [[buffer(0)]]) {
    SpecVertexOut o;
    const float3 wp = (u.model * float4(in.position, 1.0)).xyz;
    o.position = world_clip(u.viewProj, u.model, in.position, u.eye.w); // same expression as vs_main (decals on spec surfaces)
    o.normal = (u.model * float4(in.normal, 0.0)).xyz;
    o.tangent = (u.model * float4(in.tangent, 0.0)).xyz;
    o.binormal = (u.model * float4(in.binormal, 0.0)).xyz;
    o.color = in.color;
    o.uv = in.uv;
    o.lmUv = in.lmUv;
    o.halfAngle = normalize(normalize(u.eye.xyz - wp) + u.sun.xyz); // Phong_VertexSetup
    o.eyeVec = wp - u.eye.xyz;
    return o;
}

fragment float4 fs_spec(SpecVertexOut in [[stage_in]],
                        constant FragmentUniforms& u [[buffer(0)]],
                        texture2d<float> colorMap [[texture(0)]],
                        texture2d_array<float> lmCoeffs [[texture(1)]],
                        texture2d<float> lmSun [[texture(2)]],
                        texture2d<float> normalMap [[texture(3)]],
                        texture2d<float> specularMap [[texture(4)]],
                        texture2d<float> specularity [[texture(5)]],
                        texture2d<float> lmWeightMap [[texture(6)]],
                        texture2d<float> detailMap [[texture(7)]],
                        sampler colorSampler [[sampler(0)]],
                        sampler lmSampler [[sampler(1)]],
                        sampler sunSampler [[sampler(2)]],
                        sampler normalSampler [[sampler(3)]],
                        sampler specSampler [[sampler(4)]],
                        sampler specularitySampler [[sampler(5)]],
                        sampler lmWeightSampler [[sampler(6)]],
                        sampler detailSampler [[sampler(7)]]
#ifdef IW2_ENHANCED
                        , ENH_FS_ARGS(8)
#endif
                        ) {
    // Textured diffuse with the detail variant: same detail add as above (detail scale in lmWeights.xy, flag in .z)
    float4 tex = colorMap.sample(colorSampler, in.uv IW2_MIP);
    if (u.lmWeights.z > 0.5) tex.rgb += detailMap.sample(detailSampler, in.uv * u.lmWeights.xy IW2_MIP).rgb - 0.5;
    float4 base = tex * in.color;
    if (!uses_coverage_ramp(u.params.x) && alpha_rejected(u.params.x, base.a)) discard_fragment();
    const float outA = u.params.x > 3.5 ? coverage_alpha(u.params.x, base.a) : u.params.x < -0.5 ? 1.0 : base.a; // params.x -1: USE_ALPHA 0 technique (MatInfo::alphaOne)
    if (u.params.w > 0.5) return float4(apply_fog(base.rgb, length(in.eyeVec), u), outA);
    // Normal_GetSample (PC: channels wy = alpha, green) and Normal_DecodeNormalizedWorldSpace: N + (2x-1) T + (2y-1) B.
    const float4 ns = normalMap.sample(normalSampler, in.uv IW2_MIP);
    const float3 n = normalize(in.normal + (2.0 * ns.a - 1.0) * in.tangent + (2.0 * ns.g - 1.0) * in.binormal);
    float4 r = lmCoeffs.sample(lmSampler, in.lmUv, 0);
    float4 g = lmCoeffs.sample(lmSampler, in.lmUv, 1);
    float4 b = lmCoeffs.sample(lmSampler, in.lmUv, 2);
    // The three lightmap coefficient weights come from sampling the lightmap-weights texture ($lightmapweights, gfx 0x1000ff10) with the normal-map sample
    const float4 cw = lmWeightMap.sample(lmWeightSampler, float2(ns.a, ns.g));
#ifdef IW2_ENHANCED
    float3 lm = float3(dot(r, cw), dot(g, cw), dot(b, cw)) * u.params.z;
#else
    const float3 lm = float3(dot(r, cw), dot(g, cw), dot(b, cw)) * u.params.z;
#endif
#ifdef IW2_ENHANCED
    float vis = lmSun.sample(sunSampler, in.lmUv).r;
    if (vis > 0.0 && dot(u.sunDirection.xyz, n) > 0.0) {
        const float3 wpW = in.eyeVec + eu.eye.xyz;
        const float2 wv = enh_world_sun(wpW, n, ENH_WORLD_SHADOWS);
        vis = min(vis, mix(1.0, wv.x, wv.y)) * enh_sun_shadow(wpW, n, eu, shadowMap, shadowSampler);
    }
    const float2 aoW = ENH_AO(in.position);
    lm = lm * aoW.x + ENH_GI(in.position);
    vis *= aoW.y;
    if (eu.bsParams.x > 0.5) lm -= enh_baked_shadow_loss(in.eyeVec + eu.eye.xyz, n, lm, ENH_BAKED_SHADOW);
#else
    const float vis = lmSun.sample(sunSampler, in.lmUv).r; // * dynamicShadowSampler (no dynamic shadows: 1)
#endif
    const float3 sunDiffuse = vis * max(dot(u.sunDirection.xyz, n), 0.0) * u.sunColor.rgb;
    // Phong_SpecularLighting / Phong_SpecularVisibility.
    const float4 ss = specularMap.sample(specSampler, in.uv IW2_MIP);
    const float nh = dot(normalize(in.halfAngle), n);
    const float3 strength = float3(specularity.sample(specularitySampler, float2(ss.a, nh)).r);
#ifdef IW2_ENHANCED
    float3 spec;
    if (eu.specParams.x > 0.5) { // GGX sun specular and reflections (docs/render-enhanced.md "Materials")
        const float3 vE = normalize(-in.eyeVec);
        const float pw = enh_phong_power(ss.a);
        spec = enh_ggx_sun(n, vE, u.sunDirection.xyz, ss.rgb, pw) * u.sunColor.rgb * vis * u.sunDirection.w * eu.specParams.y;
        const float occ = saturate(dot(lm + sunDiffuse, float3(0.333)) * 1.5);
        spec += enh_reflection(in.eyeVec + eu.eye.xyz, n, vE, ss.rgb, pw, in.position, ENH_REFLECT) * occ * eu.specParams.z;
        spec += enh_map_light_spec(in.eyeVec + eu.eye.xyz, n, vE, ss.rgb, pw, eu) * saturate(dot(lm, float3(0.333)) * 3.0) * eu.specParams.y;
    } else {
        spec = mix(0.3, 1.0, vis) * (u.sunColor.rgb * ss.rgb * strength) * u.sunDirection.w;
    }
#else
    const float3 spec = mix(0.3, 1.0, vis) * (u.sunColor.rgb * ss.rgb * strength) * u.sunDirection.w; // lightSpecular0 = lightColor0 * r_specularColorScale (sunDirection.w, default 1)
#endif
    return float4(apply_fog(base.rgb * (lm + sunDiffuse) + spec, length(in.eyeVec), u), outA);
}
// Light-probe techniques of the phong_* technique sets for scene entities (lprobe, lprobe_s, lprobe_a*, lprobe_dtl*, lprobe_flag*;
// docs/spec/material.md "Model lighting techniques"): the lit pass of every xmodel entity whose surface has no lightmap. Per pixel:
// the normal map perturbs the interpolated normal (the same decode as fs_spec), the light-grid probe is evaluated for that normal, the
// sun adds visibility * max(0, N.L) * sunColor, and the _s variants add the Phong specular of the specular map with the per-vertex
// half angle, scaled by mix(0.3, 1, visibility).
struct ProbeVertexUniforms {
    float4x4 viewProj;
    float4 eye;
    float4x4 model;
    float4 sun; // lightPosition0 (direction towards the sun)
};
struct ProbeVertexOut {
    float4 position [[position]];
    float3 normal;
    float3 tangent;
    float3 binormal;
    float4 color;
    float2 uv;
    float3 halfAngle;
    float3 eyeVec;
};
vertex ProbeVertexOut vs_probe(VertexIn in [[stage_in]], constant ProbeVertexUniforms& u [[buffer(0)]], constant GameTimeU& gt [[buffer(1)]]) {
    ProbeVertexOut o;
    float3 pos = in.position, nrm = in.normal;
    flag_flap(in.wave, in.uv, gt.gameTime.w, in.tangent, in.binormal, pos, nrm); // lprobe_flag*: the cloth wave of vs_main
    o.position = world_clip(u.viewProj, u.model, pos, u.eye.w); // same expression as vs_main (overlays on model surfaces)
    const float3 wp = (u.model * float4(pos, 1.0)).xyz;
    o.normal = (u.model * float4(nrm, 0.0)).xyz;
    o.tangent = (u.model * float4(in.tangent, 0.0)).xyz;
    o.binormal = (u.model * float4(in.binormal, 0.0)).xyz;
    o.color = in.color;
    o.uv = in.uv;
    o.halfAngle = normalize(normalize(u.eye.xyz - wp) + u.sun.xyz); // Phong_VertexSetup
    o.eyeVec = wp - u.eye.xyz;
    return o;
}
// u.params: x alpha test, y 1 = specular map, z 1 = normal map, w fullbright; u.lmWeights: xy detail scale, z 1 = detail;
// u.sunColor.w: r_specularColorScale; u.scroll.x: V offset (tread scroll).
fragment float4 fs_probe(ProbeVertexOut in [[stage_in]],
                         constant FragmentUniforms& u [[buffer(0)]],
                         texture2d<float> colorMap [[texture(0)]],
                         texture2d<float> normalMap [[texture(1)]],
                         texture2d<float> specularMap [[texture(2)]],
                         texture2d<float> specularity [[texture(3)]],
                         texture2d<float> detailMap [[texture(4)]],
                         sampler colorSampler [[sampler(0)]],
                         sampler normalSampler [[sampler(1)]],
                         sampler specSampler [[sampler(2)]],
                         sampler specularitySampler [[sampler(3)]],
                         sampler detailSampler [[sampler(4)]]
#ifdef IW2_ENHANCED
                         , ENH_FS_ARGS(5)
#endif
                         ) {
    const float2 uv = in.uv - float2(0.0, u.scroll.x);
    float4 tex = colorMap.sample(colorSampler, uv IW2_MIP);
    if (u.lmWeights.z > 0.5) tex.rgb += detailMap.sample(detailSampler, uv * u.lmWeights.xy IW2_MIP).rgb - 0.5; // lib/shade.hlsl USE_DETAIL
    const float4 base = tex * in.color;
    if (!uses_coverage_ramp(u.params.x) && alpha_rejected(u.params.x, base.a)) discard_fragment();
    const float outA = u.params.x > 3.5 ? coverage_alpha(u.params.x, base.a) : u.params.x < -0.5 ? 1.0 : base.a;
    if (u.params.w > 0.5) return float4(apply_fog(base.rgb, length(in.eyeVec), u), outA);
    float3 n = in.normal;
    if (u.params.z > 0.5) { // Normal_GetSample (wy = alpha, green) and Normal_DecodeNormalizedWorldSpace
        const float4 ns = normalMap.sample(normalSampler, uv IW2_MIP);
        n += (2.0 * ns.a - 1.0) * in.tangent + (2.0 * ns.g - 1.0) * in.binormal;
    }
    n = normalize(n);
    float vis = u.ambient.w; // lightColor0.a: the entity's sun visibility (* dynamicShadowSampler, no dynamic shadows: 1)
    float3 probe = u.sunDirection.w > 0.5 ? probe_lighting(n, u) : u.ambient.rgb;
#ifdef IW2_ENHANCED
    const float3 wpE = in.eyeVec + eu.eye.xyz;
    if (du.lattice.w > 0.5) probe = enh_lattice_probe(wpE, n, du, lattice, vis);
    if (vis > 0.0 && dot(u.sunDirection.xyz, n) > 0.0) {
        const float2 wv = enh_world_sun(wpE, n, ENH_WORLD_SHADOWS);
        vis = min(vis, mix(1.0, wv.x, wv.y)) * enh_sun_shadow(wpE, n, eu, shadowMap, shadowSampler);
    }
    const float2 aoP = ENH_AO(in.position);
    probe = probe * aoP.x + ENH_GI(in.position);
    vis *= aoP.y;
#endif
    const float3 sunDiffuse = vis * max(dot(u.sunDirection.xyz, n), 0.0) * u.sunColor.rgb;
    float3 spec = float3(0.0);
    if (u.params.y > 0.5) { // Phong_SpecularLighting / Phong_SpecularVisibility
        const float4 ss = specularMap.sample(specSampler, uv IW2_MIP);
        const float nh = dot(normalize(in.halfAngle), n);
        const float3 strength = float3(specularity.sample(specularitySampler, float2(ss.a, nh)).r);
        spec = mix(0.3, 1.0, vis) * (u.sunColor.rgb * ss.rgb * strength) * u.sunColor.w;
#ifdef IW2_ENHANCED
        if (eu.specParams.x > 0.5) {
            const float3 vE = normalize(-in.eyeVec);
            const float pw = enh_phong_power(ss.a);
            spec = enh_ggx_sun(n, vE, u.sunDirection.xyz, ss.rgb, pw) * u.sunColor.rgb * vis * u.sunColor.w * eu.specParams.y;
            const float occ = saturate(dot(probe + sunDiffuse, float3(0.333)) * 1.5);
            if (du.origin.w < 0.5) spec += enh_reflection(wpE, n, vE, ss.rgb, pw, in.position, ENH_REFLECT) * occ * eu.specParams.z;
            spec += enh_map_light_spec(wpE, n, vE, ss.rgb, pw, eu) * saturate(dot(probe, float3(0.333)) * 3.0) * eu.specParams.y;
        }
#endif
    }
    return float4(apply_fog(base.rgb * (probe + sunDiffuse) + spec, length(in.eyeVec), u), outA);
}
// Static models (lprobe_sm*: docs/spec/material.md "Model lighting techniques", static-model lighting texture). Like the light-probe
// techniques per pixel (normal map, sun, the _s specular), but the probe is the model's own eight coefficients blended with weights
// linear in the cube coordinates (the 2 x 2 x 2 texel block read with trilinear filtering) and the sun visibility comes with them.
// The geometry is baked into world space; lmUv.y carries the instance, whose coefficients are 7 float4 in a storage buffer
// (R0, R1, G0, G1, B0, B1, (sun, 0, 0, 0)).
#ifdef IW2_ENHANCED
#define SMODEL_BUF 4
#else
#define SMODEL_BUF 1
#endif
struct SModelOut {
    float4 position [[position]];
    float3 normal;
    float3 tangent;
    float3 binormal;
    float4 color;
    float2 uv;
    float3 halfAngle;
    float3 eyeVec;
    float inst [[flat]];
    float bakedSun [[flat]];
};
vertex SModelOut vs_smodel(VertexIn in [[stage_in]], constant ProbeVertexUniforms& u [[buffer(0)]], constant GameTimeU& gt [[buffer(1)]]) {
    SModelOut o;
    float3 pos = in.position, nrm = in.normal;
    if (gt.rigid.x < 0.5) flag_flap(in.wave, in.uv, gt.gameTime.w, in.tangent, in.binormal, pos, nrm); // lprobe_flag_sm*: only the no-fog variant bends
    o.position = world_clip(u.viewProj, u.model, pos, u.eye.w);
    const float3 wp = (u.model * float4(pos, 1.0)).xyz;
    o.normal = (u.model * float4(nrm, 0.0)).xyz;
    o.tangent = (u.model * float4(in.tangent, 0.0)).xyz;
    o.binormal = (u.model * float4(in.binormal, 0.0)).xyz;
    o.color = in.color;
    o.uv = in.uv;
    o.halfAngle = normalize(normalize(u.eye.xyz - wp) + u.sun.xyz);
    o.eyeVec = wp - u.eye.xyz;
    o.inst = in.lmUv.y;
    o.bakedSun = in.lmUv.x;
    return o;
}
static float3 probe_lighting_linear(float3 n, thread const float4* c) {
    const float t0 = n.x * 0.81649655 + n.z * 0.57735026;
    const float t1 = n.x * -0.40824828 + n.y * 0.70710677 + n.z * 0.57735026;
    const float t2 = n.x * -0.40824828 - n.y * 0.70710677 + n.z * 0.57735026;
    const float m = max(max(abs(t0), abs(t1)), max(abs(t2), 1e-6));
    const float a = (t0 / m + 1.0) * 0.5, b = (t1 / m + 1.0) * 0.5, z = (t2 / m + 1.0) * 0.5;
    const float4 w0 = float4((1 - a) * (1 - b), (1 - b) * a, (1 - a) * b, b * a) * (1.0 - z);
    const float4 w1 = float4((1 - a) * (1 - b), (1 - b) * a, (1 - a) * b, b * a) * z;
    return float3(dot(w0, c[0]) + dot(w1, c[1]), dot(w0, c[2]) + dot(w1, c[3]), dot(w0, c[4]) + dot(w1, c[5]));
}
fragment float4 fs_smodel(SModelOut in [[stage_in]],
                          constant FragmentUniforms& u [[buffer(0)]],
                          texture2d<float> colorMap [[texture(0)]],
                          texture2d<float> normalMap [[texture(1)]],
                          texture2d<float> specularMap [[texture(2)]],
                          texture2d<float> specularity [[texture(3)]],
                          texture2d<float> detailMap [[texture(4)]],
                          sampler colorSampler [[sampler(0)]],
                          sampler normalSampler [[sampler(1)]],
                          sampler specSampler [[sampler(2)]],
                          sampler specularitySampler [[sampler(3)]],
                          sampler detailSampler [[sampler(4)]],
                          const device float4* smodel [[buffer(SMODEL_BUF)]]
#ifdef IW2_ENHANCED
                          , ENH_FS_ARGS(5)
#endif
                          ) {
    float4 tex = colorMap.sample(colorSampler, in.uv IW2_MIP);
    if (u.lmWeights.z > 0.5) tex.rgb += detailMap.sample(detailSampler, in.uv * u.lmWeights.xy IW2_MIP).rgb - 0.5;
    const float4 base = tex * in.color;
    if (!uses_coverage_ramp(u.params.x) && alpha_rejected(u.params.x, base.a)) discard_fragment();
    const float outA = u.params.x > 3.5 ? coverage_alpha(u.params.x, base.a) : u.params.x < -0.5 ? 1.0 : base.a;
    if (u.params.w > 0.5) return float4(apply_fog(base.rgb, length(in.eyeVec), u), outA);
    float3 n = in.normal;
    if (u.params.z > 0.5) {
        const float4 ns = normalMap.sample(normalSampler, in.uv IW2_MIP);
        n += (2.0 * ns.a - 1.0) * in.tangent + (2.0 * ns.g - 1.0) * in.binormal;
    }
    n = normalize(n);
    const int i0 = int(in.inst + 0.5) * 7;
    float4 c[6];
    for (int j = 0; j < 6; ++j) c[j] = smodel[i0 + j];
    float vis = smodel[i0 + 6].x;
    float3 probe = probe_lighting_linear(n, c);
#ifdef IW2_ENHANCED
    const float3 wpE = in.eyeVec + eu.eye.xyz;
    if (vis > 0.0 && dot(u.sunDirection.xyz, n) > 0.0) {
        const float2 wv = enh_world_sun(wpE, n, ENH_WORLD_SHADOWS);
        vis = mix(vis, wv.x, wv.y) * enh_sun_shadow(wpE, n, eu, shadowMap, shadowSampler);
    }
    const float2 aoS = ENH_AO(in.position);
    probe = probe * aoS.x + ENH_GI(in.position);
    vis *= aoS.y;
    if (eu.bsParams.x > 0.5) probe -= enh_baked_shadow_loss(wpE, n, probe, ENH_BAKED_SHADOW);
#endif
    const float3 sunDiffuse = vis * max(dot(u.sunDirection.xyz, n), 0.0) * u.sunColor.rgb;
    float3 spec = float3(0.0);
    if (u.params.y > 0.5) {
        const float4 ss = specularMap.sample(specSampler, in.uv IW2_MIP);
        const float nh = dot(normalize(in.halfAngle), n);
        const float3 strength = float3(specularity.sample(specularitySampler, float2(ss.a, nh)).r);
        spec = mix(0.3, 1.0, vis) * (u.sunColor.rgb * ss.rgb * strength) * u.sunColor.w;
#ifdef IW2_ENHANCED
        if (eu.specParams.x > 0.5) {
            const float3 vE = normalize(-in.eyeVec);
            const float pw = enh_phong_power(ss.a);
            spec = enh_ggx_sun(n, vE, u.sunDirection.xyz, ss.rgb, pw) * u.sunColor.rgb * vis * u.sunColor.w * eu.specParams.y;
            const float occ = saturate(dot(probe + sunDiffuse, float3(0.333)) * 1.5);
            spec += enh_reflection(wpE, n, vE, ss.rgb, pw, in.position, ENH_REFLECT) * occ * eu.specParams.z;
            spec += enh_map_light_spec(wpE, n, vE, ss.rgb, pw, eu) * saturate(dot(probe, float3(0.333)) * 3.0) * eu.specParams.y;
        }
#endif
    }
    return float4(apply_fog(base.rgb * (probe + sunDiffuse) + spec, length(in.eyeVec), u), outA);
}
// ---- glow / bloom post chain (materials/shaders/glow_setup.hlsl, filter_symmetric_N.hlsl, glow_apply_bloom/sky_bleed.hlsl) ----
struct GlowU {
    float4 a; // setup: xy = dest texel size (inv width/height), blur: xy = step in uv, z = radius, apply: x = bloom intensity, y = sky bleed intensity
    float4 b; // setup: x = cutoff, y = cutoff rescale, z = desaturation, apply: xyz = nearPlaneOrg
    float4 c; // apply: xyz = nearPlaneDx
    float4 d; // apply: xyz = nearPlaneDy
};
struct GlowVOut {
    float4 position [[position]];
    float2 uv;
};
vertex GlowVOut vs_fs(uint vid [[vertex_id]]) {
    GlowVOut o;
    const float2 p = float2(float((vid << 1) & 2u), float(vid & 2u));
    o.position = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = float2(p.x, 1.0 - p.y);
    return o;
}
fragment float4 fs_copy(GlowVOut in [[stage_in]], texture2d<float> src [[texture(0)]], sampler s [[sampler(0)]]) {
    return float4(src.sample(s, in.uv).rgb, 1.0);
}
// The blurred screen over the scene: u.x = quad alpha, premultiplied for the One / InvSrcAlpha pipeline; the image's alpha is not used.
fragment float4 fs_feedback_blend(GlowVOut in [[stage_in]], constant float4& u [[buffer(0)]], texture2d<float> src [[texture(0)]], sampler s [[sampler(0)]]) {
    return float4(src.sample(s, in.uv).rgb * u.x, u.x);
}
// Final brightness pass (docs/spec/ui.md "Brightness"): the r_gamma ramp of the original (gfx 0x10011fd0) applied to the finished 8-bit frame.
// u.x = r_gamma, u.y = 1 / r_gamma; entry i = round(65535 * pow(i / 255, 1 / r_gamma)) / 65535 (identity at r_gamma 1).
fragment float4 fs_gamma(GlowVOut in [[stage_in]], constant float4& u [[buffer(0)]], texture2d<float> src [[texture(0)]], sampler s [[sampler(0)]]) {
    const float3 idx = round(saturate(src.sample(s, in.uv).rgb) * 255.0);
    const float3 v = idx / 255.0;
    const float3 o = u.x == 1.0 ? v : round(65535.0 * pow(v, float3(u.y))) / 65535.0;
    return float4(o, 1.0);
}
float4 glowSample(texture2d<float> scene, texture2d<float> postSun, sampler s, float2 uv, constant GlowU& u) {
#ifdef IW2_ENHANCED
    const float4 px = saturate(scene.sample(s, uv)); // the original glow sees the scene as the 8-bit original does; light above 1 goes to the enhanced bloom
#else
    const float4 px = scene.sample(s, uv);
#endif
    const float intensity = dot(px.rgb, float3(0.299, 0.587, 0.114));
    float3 rgb = intensity >= u.b.x ? 1.0 + (px.rgb - 1.0) * u.b.y : float3(0.0);
    const float nonSky = saturate(4.0 * max(px.a, postSun.sample(s, uv).a));
    return float4(rgb * nonSky, 1.0 - nonSky);
}
fragment float4 fs_glow_setup(GlowVOut in [[stage_in]], constant GlowU& u [[buffer(0)]], texture2d<float> scene [[texture(0)]], texture2d<float> postSun [[texture(1)]],
                              sampler s [[sampler(0)]]) {
    const float2 h = 0.5 * u.a.xy;
    float4 c = glowSample(scene, postSun, s, in.uv + float2(-h.x, -h.y), u) + glowSample(scene, postSun, s, in.uv + float2(-h.x, h.y), u) +
               glowSample(scene, postSun, s, in.uv + float2(h.x, h.y), u) + glowSample(scene, postSun, s, in.uv + float2(h.x, -h.y), u);
    c *= 0.25;
    const float intensity = dot(c.rgb, float3(0.299, 0.587, 0.114));
    c.rgb = mix(c.rgb, float3(intensity), u.b.z);
    return c;
}
// One pass of the screen filter chain: each tap (xy = uv offset, w = weight) samples both sides. src/game/glow_filter.h builds the taps.
struct FilterU {
    float4 tap[8];
    float4 count;
};
fragment float4 fs_glow_blur(GlowVOut in [[stage_in]], constant FilterU& u [[buffer(0)]], texture2d<float> src [[texture(0)]], sampler s [[sampler(0)]]) {
    float4 sum = float4(0.0);
    const int n = int(u.count.x);
    for (int i = 0; i < n; ++i) sum += u.tap[i].w * (src.sample(s, in.uv + u.tap[i].xy) + src.sample(s, in.uv - u.tap[i].xy));
    return sum;
}
// out.a = bleed * skyBleedIntensity, out.rgb = sky * out.a + blurred.rgb * bloomIntensity; blended One, InvSrcAlpha (material state word 0).
fragment float4 fs_glow_apply(GlowVOut in [[stage_in]], constant GlowU& u [[buffer(0)]], texture2d<float> glow [[texture(0)]], texturecube<float> sky [[texture(1)]],
                              sampler s [[sampler(0)]], sampler cs [[sampler(1)]]) {
    const float4 blurred = glow.sample(s, in.uv);
    const float3 dir = u.b.xyz + (in.uv.x - 0.5) * u.c.xyz + (in.uv.y - 0.5) * u.d.xyz;
    const float3 skyRgb = sky.sample(cs, dir).rgb;
    const float a = saturate(blurred.a * 2.0) * u.a.y;
    return float4(skyRgb * a + blurred.rgb * u.a.x, a);
}
// Bloom only: the blurred image times the bloom intensity, blended One, One.
fragment float4 fs_glow_bloom(GlowVOut in [[stage_in]], constant GlowU& u [[buffer(0)]], texture2d<float> glow [[texture(0)]], sampler s [[sampler(0)]]) {
    const float4 blurred = glow.sample(s, in.uv);
    return float4(blurred.rgb * u.a.x, blurred.a);
}

// Dynamic point light, technique l_point (lib/light_point.hlsl): the distance to the light, divided by its radius, indexes the linear falloff ramp;
// colour = diffuse * light colour * max(0, N.L) * falloff, added to the lit scene (lib/phong.hlsl Phong_Lighting with L = normalize of the
// light delta, lib/light_point.hlsl). Every l_point shader variant defines USE_SPECULAR 0, so the Phong specular term of the technique is
// zero and absent here. The normal comes from the material's normal map (lib/normalmap.hlsl); the flat default map leaves the
// interpolated normal.
struct DLightU {
    float4 light;  // xyz position, w radius
    float4 color;  // rgb
    float4 params; // x: alpha test, y: depth probe, z: PRE_ALPHA_BLEND, w: material has a normal map
    float4 eye;
    float4 ramp[4]; // images/falloff_linear.iwi texels / 255 (16 x 1, bilinear, clamp)
    float4 detail;  // xy: detailScale, z: l_point_dtl
#ifdef IW2_ENHANCED
    // the light's shadow: [0] the atlas (x on, y near, z radius, w index); [1] stage 5 ray traced (x on, yz 1 / frame size, w channel).
    // In this block, not in slot 1: slot 1 holds the frame's enhanced uniforms for the scene draws between the light draws.
    float4 ls[2];
#endif
};
struct DLightVertexOut {
    float4 position [[position]];
    float3 normal;
    float3 tangent;
    float3 binormal;
    float4 color;
    float2 uv;
    float3 eyeVec;
};
struct DLightVertexIn { // SpecVertexIn plus the flag wave (attribute 8, see VertexIn); the l_point pipelines read one buffer
    float3 position [[attribute(0)]];
    float3 normal   [[attribute(1)]];
    float4 color    [[attribute(2)]];
    float2 uv       [[attribute(3)]];
    float3 tangent  [[attribute(6)]];
    float3 binormal [[attribute(7)]];
    float2 wave     [[attribute(8)]];
};
vertex DLightVertexOut vs_dlight(DLightVertexIn in [[stage_in]], constant VertexUniforms& u [[buffer(0)]], constant GameTimeU& gt [[buffer(1)]]) {
    DLightVertexOut o;
    // l_point_flag: the same cloth wave as the lit pass, so the additive light lands on the moved cloth.
    float3 pos = in.position, nrm = in.normal;
    flag_flap(in.wave, in.uv, gt.gameTime.w, in.tangent, in.binormal, pos, nrm);
    o.position = world_clip(u.viewProj, u.model, pos, u.eye.w);
    o.normal = (u.model * float4(nrm, 0.0)).xyz;
    o.tangent = (u.model * float4(in.tangent, 0.0)).xyz;
    o.binormal = (u.model * float4(in.binormal, 0.0)).xyz;
    o.color = in.color;
    o.uv = in.uv;
    o.eyeVec = (u.model * float4(pos, 1.0)).xyz - u.eye.xyz;
    return o;
}
fragment float4 fs_dlight(DLightVertexOut in [[stage_in]], constant DLightU& u [[buffer(0)]], texture2d<float> colorMap [[texture(0)]], texture2d<float> normalMap [[texture(1)]], texture2d<float> detailMap [[texture(2)]], sampler s [[sampler(0)]], sampler normalSampler [[sampler(1)]], sampler detailSampler [[sampler(2)]]
#ifdef IW2_ENHANCED
                          , depth2d<float> lightShadow [[texture(3)]], sampler lightShadowSampler [[sampler(3)]]
                          , texture2d<float> rtLights [[texture(4)]], sampler rtLightsSampler [[sampler(4)]]
#endif
                          ) {
    float4 tex = colorMap.sample(s, in.uv);
    if (u.detail.z > 0.5) tex.rgb += detailMap.sample(detailSampler, in.uv * u.detail.xy).rgb - 0.5; // lib/shade.hlsl USE_DETAIL
    const float4 base = tex * in.color;
    if (alpha_rejected(u.params.x, base.a)) discard_fragment();
    if (u.params.y > 0.5) return float4(1.0, 0.0, 0.0, 1.0); // IW2_DEPTH_PROBE
    const float3 wp = in.eyeVec + u.eye.xyz;
    const float3 delta = (u.light.xyz - wp) / u.light.w;
    const float d = length(delta);
    float3 n = in.normal;
    if (u.params.w > 0.5) {
        const float4 ns = normalMap.sample(normalSampler, in.uv);
        n += (2.0 * ns.a - 1.0) * in.tangent + (2.0 * ns.g - 1.0) * in.binormal;
    }
    const float ndl = max(dot(normalize(n), delta / max(d, 1e-5)), 0.0);
#ifdef IW2_ENHANCED
    float lsh = u.ls[0].x > 0.5 && ndl > 0.0 ? enh_light_shadow(wp - u.light.xyz, normalize(in.normal), u.ls[0], lightShadow, lightShadowSampler) : 1.0;
    if (u.ls[1].x > 0.5) lsh = rtLights.sample(rtLightsSampler, in.position.xy * u.ls[1].yz)[int(u.ls[1].w + 0.5)];
#endif
    const float x = clamp(saturate(d) * 16.0 - 0.5, 0.0, 15.0);
    const int i0 = int(floor(x)), i1 = min(i0 + 1, 15);
    const float f = mix(u.ramp[i0 >> 2][i0 & 3], u.ramp[i1 >> 2][i1 & 3], x - float(i0));
    // l_point_blend (PRE_ALPHA_BLEND): the light is scaled by the surface alpha.
#ifdef IW2_ENHANCED
    return float4(base.rgb * u.color.rgb * (ndl * f * lsh) * (u.params.z > 0.5 ? base.a : 1.0), 1.0);
#else
    return float4(base.rgb * u.color.rgb * (ndl * f) * (u.params.z > 0.5 ? base.a : 1.0), 1.0);
#endif
}

// Technique set "objective" (objective_base.tech / objective_base.hlsl): a pulsing gold silhouette of objective models.
// facing = -(view-space normal).z, here -dot(normal, camera forward); colour = mix(min, max, 0.5 - 0.5 sin(2 pi (facing / 2 +
// gameTime.z))) * (luminance + 0.5), luminance = dot(0.333, texture rgb); alpha = texture alpha (added with SRC_ALPHA, ONE).
struct ObjectiveU {
    float4 forward; // xyz: camera forward (world), w: gameTime.z
};
fragment float4 fs_objective(VertexOut in [[stage_in]], constant ObjectiveU& u [[buffer(0)]], texture2d<float> colorMap [[texture(0)]],
                             sampler s [[sampler(0)]]) {
    const float4 tex = colorMap.sample(s, in.uv);
    const float luminance = dot(float3(0.333), tex.rgb);
    const float facing = -dot(normalize(in.normal), u.forward.xyz);
    const float k = 0.5 - sin((facing * 0.5 + u.forward.w) * 3.14159 * 2.0) * 0.5;
    const float4 c = mix(float4(0.25, 0.15, 0.0, 1.0), float4(1.0, 1.0, 0.5, 1.0), k) * (luminance + 0.5);
    return float4(c.rgb, tex.a);
}

// "build floatz" technique (build_floatz.tech / build_floatz_atest(_scroll).tech, lib/float_z_build(_alphatest).hlsl): colour =
// clip-space z; the alpha-test variant discards pixels whose alpha (vertex colour times the colour map) is below the 128 / 255 reference.
struct FloatzOut {
    float4 position [[position]];
    float4 color;
    float2 uv;
    float dist;
};
vertex FloatzOut vs_floatz(VertexIn in [[stage_in]], constant VertexUniforms& u [[buffer(0)]]) {
    FloatzOut o;
    o.position = world_clip(u.viewProj, u.model, in.position, u.eye.w);
    o.color = in.color;
    o.uv = in.uv;
    o.dist = o.position.z - u.eye.w * o.position.w; // the depth bias moves the depth test only
    return o;
}
struct FloatzFU { float4 p; }; // x: alpha test
fragment float4 fs_floatz(FloatzOut in [[stage_in]], constant FloatzFU& u [[buffer(0)]], texture2d<float> colorMap [[texture(0)]],
                          sampler cs [[sampler(0)]]) {
    if (u.p.x > 0.5 && (in.color * colorMap.sample(cs, in.uv)).a < 128.0 / 255.0) discard_fragment();
    return float4(in.dist);
}

struct EffectVU {
    float4x4 viewProj;
    float4 eye;
    float4x4 model;
    float4 parms;   // distortionScale.xy, or featherParms.x in .x and the OUTDOOR switch in .y
    float4 outMin;  // worldOutdoorLookupMatrix: mins (xyz); w = outdoorFeatherParms.x (r_outdoorFeather)
    float4 outInv;  // 1 / (maxs - mins)
};
// clipSpaceLookupScale / Offset for the full-window viewport (0x1003eae0): (0.5 w / W, -0.5 h / H, 0, 1) and
// ((x + w / 2 + 0.5) / W, (y + h / 2 + 0.5) / H, 0, 0). The +0.5 texel term is D3D9's pixel-centre convention; Metal samples
// texel centres at (x + 0.5) / W from the same projected position, so it is left out here.
constant float4 kLookupScale = float4(0.5, -0.5, 0.0, 1.0);
constant float4 kLookupOffset = float4(0.5, 0.5, 0.0, 0.0);

// lib/distortion.hlsl with USE_FLOAT_Z 1 (distortion_floatz.tech): tangent / binormal come in the normal / light slots.
struct DistOut {
    float4 position [[position]];
    float4 color;
    float2 uv;
    float4 tangent;
    float4 binormal;
    float4 worldPos;
    float distance;
};
vertex DistOut vs_distort(VertexIn in [[stage_in]], constant EffectVU& u [[buffer(0)]]) {
    DistOut o;
    o.position = u.viewProj * (u.model * float4(in.position, 1.0));
    o.color = in.color;
    o.uv = in.uv;
    o.worldPos = o.position * kLookupScale + o.position.w * kLookupOffset;
    const float4 flip = float4(1.0, -1.0, 1.0, 1.0);
    o.tangent = u.parms.x * flip * kLookupScale * (u.viewProj * (u.model * float4(in.normal, 0.0)));
    o.binormal = -u.parms.y * flip * kLookupScale * (u.viewProj * (u.model * float4(in.light, 0.0)));
    o.distance = o.position.z;
    return o;
}
fragment float4 fs_distort(DistOut in [[stage_in]], constant FragmentUniforms& fu [[buffer(0)]],
                           texture2d<float> normalMap [[texture(0)]], texture2d<float> postSun [[texture(1)]],
                           texture2d<float> floatZ [[texture(2)]], sampler ns [[sampler(0)]], sampler cs [[sampler(1)]],
                           sampler zs [[sampler(2)]]) {
    const float4 dmap = normalMap.sample(ns, in.uv);
    const float2 distortion = dmap.xy * 2.0 - 1.0;
    const float4 offsetPos = in.worldPos + distortion.x * in.tangent + distortion.y * in.binormal;
    const float4 sampleOffset = postSun.sample(cs, offsetPos.xy / offsetPos.w);
    const float4 sampleWorld = postSun.sample(cs, in.worldPos.xy / in.worldPos.w);
    const float depthOffset = floatZ.sample(zs, offsetPos.xy / offsetPos.w).r;
    const float4 screen = depthOffset < in.distance ? sampleWorld : sampleOffset;
    return float4(in.color.rgb * screen.rgb, in.color.a * dmap.a);
}

// lib/z_feather.hlsl (zfeather.tech / zfeather_add.tech, no fog variants of the OUTDOOR test).
struct FeatherOut {
    float4 position [[position]];
    float4 color;
    float2 uv;
    float z;          // texCoordsAndDist.z = clip z · featherParms.x
    float feather;    // featherParms.x
    float4 screen;
    float3 outdoorMapPos; // OUTDOOR: mul(position, worldOutdoorLookupMatrix)
    float outdoor;        // > 0.5: OUTDOOR variant; holds outdoorFeatherParms.x in outdoorK
    float outdoorK;
};
vertex FeatherOut vs_feather(VertexIn in [[stage_in]], constant EffectVU& u [[buffer(0)]]) {
    FeatherOut o;
    const float4 world = u.model * float4(in.position, 1.0);
    o.position = u.viewProj * world;
    o.uv = in.uv;
    o.color = in.color;
    o.feather = u.parms.x;
    o.z = o.position.z * u.parms.x;
    o.color.a *= saturate(o.z); // near-camera attenuation
    o.screen = o.position * kLookupScale + o.position.w * kLookupOffset;
    o.outdoorMapPos = (world.xyz - u.outMin.xyz) * u.outInv.xyz;
    o.outdoor = u.parms.y;
    o.outdoorK = u.outMin.w;
    return o;
}
fragment float4 fs_feather(FeatherOut in [[stage_in]], constant FragmentUniforms& u [[buffer(0)]],
                           texture2d<float> colorMap [[texture(0)]], texture2d<float> floatZ [[texture(1)]],
                           texture2d<float> outdoorMap [[texture(2)]], sampler cs [[sampler(0)]], sampler zs [[sampler(1)]],
                           sampler os [[sampler(2)]]) {
    const float dist = floatZ.sample(zs, in.screen.xy / in.screen.w).r;
    const float diff = dist * in.feather - in.z;
    float4 c = in.color * colorMap.sample(cs, in.uv);
    c.a *= saturate(abs(diff));
    if (in.outdoor > 0.5) { // OUTDOOR: fade where the point is below the outdoor height map
        const float outdoorDiff = in.outdoorMapPos.z - outdoorMap.sample(os, in.outdoorMapPos.xy).r;
        c.a *= saturate(outdoorDiff * in.outdoorK);
    }
    return c; // no-fog variant (technique type 0x18)
}
)MSL"
