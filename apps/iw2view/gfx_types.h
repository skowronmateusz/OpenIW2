// The basic types of iw2view's renderer: vectors and matrices, the camera, the GPU uploader, the batch and material types and the
// Scene (the GPU side of a loaded level). Shared by main.cpp, scene.cpp and renderer.h.
#pragma once
#include "view_common.h"

namespace iw2view {
using namespace iw2;

[[noreturn]] inline void sdlFail(const std::string& what) { throw std::runtime_error(what + ": " + SDL_GetError()); }

// ---------------------------------------------------------------------------------------------
// Math (column-major 4x4)

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
// AngleDelta (0x423f50): a − b wrapped to [−180, 180].
inline float angleDelta(float a, float b) {
    float d = a - b;
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline Vec3 normalize(Vec3 a) {
    const float l = std::sqrt(dot(a, a));
    return l > 0 ? a * (1.0f / l) : a;
}

using Mat4 = std::array<float, 16>;
inline Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int rr = 0; rr < 4; ++rr) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a[size_t(k * 4 + rr)] * b[size_t(c * 4 + k)];
            r[size_t(c * 4 + rr)] = s;
        }
    return r;
}

struct Camera {
    Vec3 pos;
    float yaw = 0, pitch = 0; // degrees; yaw 0 looks along +X, pitch positive looks down (game convention)
    float roll = 0;           // degrees; positive tilts the right vector down (AngleVectors)
    float fovX43 = 80.0f;     // cg_fov: horizontal field of view of a 4:3 screen (default 80, 0x4a10f0)
    float jitterX = 0, jitterY = 0; // enhanced TAA: sub-pixel offset of the projection in NDC (0 = none; docs/render-enhanced.md)
    bool hasBasis = false;          // enhanced reflection probe faces: an explicit forward / right instead of the angles
    Vec3 basisF, basisR;

    Vec3 forward() const {
        if (hasBasis) return basisF;
        const float cy = std::cos(yaw * float(M_PI) / 180), sy = std::sin(yaw * float(M_PI) / 180);
        const float cp = std::cos(pitch * float(M_PI) / 180), sp = std::sin(pitch * float(M_PI) / 180);
        return {cy * cp, sy * cp, -sp};
    }
    Vec3 right() const { return hasBasis ? basisR : normalize(cross(forward(), {0, 0, 1})); }

    Mat4 viewProj(float aspect, float zNear = 4.0f, bool depthHack = false) const {
        const Vec3 f = forward(), r0 = right(), u0 = cross(r0, f);
        const float cr = std::cos(roll * float(M_PI) / 180), sr = std::sin(roll * float(M_PI) / 180);
        const Vec3 r = hasBasis ? r0 : r0 * cr + u0 * -sr, u = cross(r, f);
        const Mat4 view = {r.x, u.x, -f.x, 0, r.y, u.y, -f.y, 0, r.z, u.z, -f.z, 0,
                           -dot(r, pos), -dot(u, pos), dot(f, pos), 1};
        const float fovY = 2.0f * std::atan(std::tan(fovX43 * float(M_PI) / 360.0f) * 0.75f);
        const float t = 1.0f / std::tan(fovY / 2);
        const Mat4 proj = depthHack ? game::depthHackProjection(t / aspect, t, zNear) : game::sceneProjection(t / aspect, t, zNear);
        Mat4 m = mul(proj, view);
        if (jitterX != 0.0f || jitterY != 0.0f) // clip.xy += jitter * clip.w
            for (int c = 0; c < 4; ++c) m[size_t(c * 4)] += jitterX * m[size_t(c * 4 + 3)], m[size_t(c * 4 + 1)] += jitterY * m[size_t(c * 4 + 3)];
        return m;
    }
};

// The renderer far plane (farPlaneDistance: linear fog far or setculldist, whichever is larger; r_zfar is taken as 0, its default is
// not decoded) as a depth-along-view test for the effect culls. The projection itself has no far plane.
inline void setFxFar(game::FxSystem& fx, const Camera& cam, const game::FogParams& fog, float cullDist) {
    const Vec3 f = cam.forward();
    fx.viewForward = {f.x, f.y, f.z};
    fx.farDist = game::farPlaneDistance(fog.active && !fog.exponential, fog.farDist, 0.0f, cullDist);
}

// The four side planes of the view frustum for the effect gate frustumCull (0x486e90): inward normals through the eye;
// the vertical field of view is fixed by fovX43 at 4:3 (viewProj above), the horizontal one follows the aspect.
inline void setFxFrustum(game::FxSystem& fx, const Camera& cam, float aspect) {
    const Vec3 f = cam.forward(), r = cam.right(), u = cross(r, f);
    const float ty = std::tan(cam.fovX43 * 0.5f * float(M_PI) / 180.0f) * 0.75f, tx = ty * aspect;
    auto plane = [&](Vec3 n) {
        const float l = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
        n = {n.x / l, n.y / l, n.z / l};
        return std::array<float, 4>{n.x, n.y, n.z, n.x * cam.pos.x + n.y * cam.pos.y + n.z * cam.pos.z};
    };
    auto comb = [&](float a, const Vec3& v, float b, const Vec3& w) { return Vec3{a * v.x + b * w.x, a * v.y + b * w.y, a * v.z + b * w.z}; };
    fx.viewPlanes = {plane(comb(tx, f, 1, r)), plane(comb(tx, f, -1, r)), plane(comb(ty, f, -1, u)), plane(comb(ty, f, 1, u))};
}


// ---------------------------------------------------------------------------------------------
// GPU upload helper: stages data in one transfer buffer and flushes when it is full.

class Uploader {
public:
    // wait = false: per-frame uploads. The copy pass is submitted without waiting for its fence (the queue runs
    // command buffers in submission order, and the staging buffer is cycled by the map call).
    explicit Uploader(SDL_GPUDevice* dev, bool wait = true) : dev_(dev), wait_(wait) {}
    ~Uploader() { flush(); }

    // Releases the pooled staging buffers (before the device is destroyed).
    static void releasePool(SDL_GPUDevice* dev) {
        auto& pool = freeBuffers();
        for (auto it = pool.begin(); it != pool.end();) {
            if (it->first == dev) {
                SDL_ReleaseGPUTransferBuffer(dev, it->second);
                it = pool.erase(it);
            } else
                ++it;
        }
    }

    void buffer(SDL_GPUBuffer* dst, const void* data, uint32_t size) {
        uint32_t done = 0;
        while (done < size) {
            const uint32_t chunk = std::min(size - done, kSize);
            const uint32_t off = reserve(chunk);
            std::memcpy(mapped_ + off, static_cast<const uint8_t*>(data) + done, chunk);
            SDL_GPUTransferBufferLocation src{tb_, off};
            SDL_GPUBufferRegion region{dst, done, chunk};
            SDL_UploadToGPUBuffer(pass(), &src, &region, false);
            done += chunk;
        }
    }

    // Staging memory for `size` bytes without an upload (copyStaged records it); `fits` says whether it is still in the current
    // staging buffer (no flush in between).
    bool fits(uint32_t size) const { return size <= kSize && (!cmd_ || ((used_ + 255u) & ~255u) + size <= kSize); }
    uint8_t* stage(uint32_t size, uint32_t& offset) {
        offset = reserve(size);
        return mapped_ + offset;
    }
    void copyStaged(uint32_t offset, SDL_GPUBuffer* dst, uint32_t dstOffset, uint32_t size) {
        SDL_GPUTransferBufferLocation src{tb_, offset};
        SDL_GPUBufferRegion region{dst, dstOffset, size};
        SDL_UploadToGPUBuffer(pass(), &src, &region, false);
    }

    // Reserves staging memory for `size` bytes uploaded to the start of dst and returns it; the caller fills it before the next
    // call on this uploader.
    void* bufferSpace(SDL_GPUBuffer* dst, uint32_t size) {
        if (size > kSize) throw std::runtime_error("buffer too large for staging buffer");
        const uint32_t off = reserve(size);
        SDL_GPUTransferBufferLocation src{tb_, off};
        SDL_GPUBufferRegion region{dst, 0, size};
        SDL_UploadToGPUBuffer(pass(), &src, &region, false);
        return mapped_ + off;
    }

    void texture(SDL_GPUTexture* dst, uint32_t level, uint32_t layer, uint32_t w, uint32_t h, const void* data, uint32_t size) {
        if (size > kSize) throw std::runtime_error("texture level too large for staging buffer");
        const uint32_t off = reserve(size);
        std::memcpy(mapped_ + off, data, size);
        SDL_GPUTextureTransferInfo src{};
        src.transfer_buffer = tb_;
        src.offset = off;
        SDL_GPUTextureRegion region{};
        region.texture = dst;
        region.mip_level = level;
        region.layer = layer;
        region.w = w;
        region.h = h;
        region.d = 1;
        SDL_UploadToGPUTexture(pass(), &src, &region, false);
    }

    void flush() {
        if (!cmd_) return;
        SDL_UnmapGPUTransferBuffer(dev_, tb_);
        SDL_EndGPUCopyPass(copy_);
        if (wait_) {
            SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd_);
            SDL_WaitForGPUFences(dev_, true, &fence, 1);
            SDL_ReleaseGPUFence(dev_, fence);
        } else {
            SDL_SubmitGPUCommandBuffer(cmd_);
        }
        freeBuffers().emplace_back(dev_, tb_);
        tb_ = nullptr;
        cmd_ = nullptr;
        copy_ = nullptr;
        mapped_ = nullptr;
        used_ = 0;
    }

private:
    static constexpr uint32_t kSize = 64u << 20;

    // Staging buffers are pooled per device: creating a 64 MB buffer for every Uploader (several per frame) was costly.
    static std::vector<std::pair<SDL_GPUDevice*, SDL_GPUTransferBuffer*>>& freeBuffers() {
        static std::vector<std::pair<SDL_GPUDevice*, SDL_GPUTransferBuffer*>> pool;
        return pool;
    }
    void acquireBuffer() {
        auto& pool = freeBuffers();
        for (auto it = pool.begin(); it != pool.end(); ++it)
            if (it->first == dev_) {
                tb_ = it->second;
                pool.erase(it);
                return;
            }
        SDL_GPUTransferBufferCreateInfo info{};
        info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        info.size = kSize;
        tb_ = SDL_CreateGPUTransferBuffer(dev_, &info);
        if (!tb_) sdlFail("SDL_CreateGPUTransferBuffer");
    }

    uint32_t reserve(uint32_t size) {
        uint32_t aligned = (used_ + 255u) & ~255u;
        if (cmd_ && aligned + size > kSize) {
            flush();
            aligned = 0;
        }
        if (!cmd_) {
            acquireBuffer();
            mapped_ = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(dev_, tb_, true));
            cmd_ = SDL_AcquireGPUCommandBuffer(dev_);
            metal::watchCommandBuffer(cmd_);
            copy_ = SDL_BeginGPUCopyPass(cmd_);
        }
        used_ = aligned + size;
        return aligned;
    }
    SDL_GPUCopyPass* pass() { return copy_; }

    SDL_GPUDevice* dev_;
    bool wait_ = true;
    SDL_GPUTransferBuffer* tb_ = nullptr;
    SDL_GPUCommandBuffer* cmd_ = nullptr;
    SDL_GPUCopyPass* copy_ = nullptr;
    uint8_t* mapped_ = nullptr;
    uint32_t used_ = 0;
};

// ---------------------------------------------------------------------------------------------
// Scene

// r_polygonOffsetScale / r_polygonOffsetBias defaults (1.3 renderer dvars registered at 0x1000adaa / 0x1000adce).
constexpr float kPolygonOffsetScale = -1.0f, kPolygonOffsetBias = -1.0f;
constexpr SDL_GPUFrontFace kFrontFace = SDL_GPU_FRONTFACE_CLOCKWISE;

struct GpuVertex {
    float pos[3];
    float normal[3];
    uint8_t color[4];
    float uv[2];
    float lmUv[2];
    float light[3];
    float tangent[3];  // lib/normalmap.hlsl frame, read by the l_point pass
    float binormal[3];
    float wave[2] = {0, 0}; // flag techniques: cloth wave weight (vertex alpha / 255) and offset scale (model scale); see flag_flap
};
static_assert(sizeof(GpuVertex) == 88);

enum class Pass { Opaque, AlphaTest, Blend, Additive, Multiply, Sky, Skip, Water, Objective };
// The enhanced mode's screen-space terms (AO, contact and the moving objects' ray-traced shadows, from the opaque depth) for a pass:
// 0 opaque surfaces take them, 2 alpha and additive blends where they lie on the opaque surface (decals, terrain blend layers),
// 1 never (a multiplying blend darkens the surface under it, which has them already).
inline int enhScreenMode(Pass p) { return int(game::blendScreenTerms(p == Pass::Blend || p == Pass::Additive || p == Pass::Multiply, p == Pass::Multiply)); }
// Grouping of world surfaces into batches; the last six fields are the draw-list fields of Batch.
using BatchKey = std::tuple<int, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int, int>; // last: static model probeLit

struct Batch {
    Pass pass = Pass::Opaque;
    int texture = 0;   // index into Scene::textures
    int lightmap = -1; // -1 = none, -2 = per-vertex light from the light grid
    bool fullbright = false;
    int polygonOffset = 0; // mtlPolygonOffset level 0..2 (material state bits)
    int cull = 0;          // mtlCullFace: 0 none, 1 back, 2 front
    uint32_t firstIndex = 0, indexCount = 0;
    bool scroll = false; // see MatInfo::scroll
    // *_spec techniques (lmap_s: lib/phong.hlsl): indices into Scene::textures of the normalMap / specularMap, -1 = none.
    int normalTex = -1, specTex = -1;
    uint8_t normalState = 0, specState = 0; // MaterialTexture::samplerState of the two maps
    int pointNormalTex = -1; // normalMap of the l_point techniques, -1 for the flat default
    uint8_t pointNormalState = 0;
    uint8_t colorState = 0; // MaterialTexture::samplerState of the colorMap
    assets::AlphaFunc alphaFunc = assets::AlphaFunc::None; // see MatInfo::alphaFunc
    int detail = -1; // Scene::details index
    bool alphaOne = false; // see MatInfo::alphaOne
    int fxKind = 0;        // see MatInfo::fxKind
    float fxParm[2] = {0, 0};
    int sort = 0, materialOrder = 0; // see MatInfo
    bool emissive = false, multiplyFog = false, pointLit = false, pointBlend = false; // see MatInfo
    bool probeLit = false; // model batches: see MatInfo::probeLit (normal map pointNormalTex, specular map specTex)
    // Static world batches (Scene::batches): the range of Scene::cullPieces whose indices make up the batch, in index order.
    uint32_t pieceFirst = 0, pieceCount = 0;
};

// A cullable index range of a static world batch (docs/spec/render-hints.md "World and static model culling"): one world soup, or one
// surface of one LOD of one static model.
struct CullPiece {
    uint32_t firstIndex = 0, indexCount = 0; // into Scene::cpuIndices (the static index buffer)
    int32_t owner = 0;                       // >= 0: Scene::staticModels index; < 0: world soup box -(owner + 1) in Scene::soupBoxes
    int32_t lod = 0;                         // static models: the LOD the range belongs to
};

// A placed static model (misc_model) as the culls see it: origin, scale, world box over all its LODs and the LOD distances.
struct StaticModelInstance {
    float origin[3] = {0, 0, 0};
    float scale = 1.0f;
    float mins[3] = {1e30f, 1e30f, 1e30f}, maxs[3] = {-1e30f, -1e30f, -1e30f};
    float lodDist[4] = {0, 0, 0, 0};
    int lodCount = 0;
};

struct Lightmap {
    SDL_GPUTexture* coeffs = nullptr; // 3-layer array (R, G, B coefficients)
    SDL_GPUTexture* sun = nullptr;
};

struct MatInfo {
    Pass pass;
    int texture;
    // Flag technique set: vertex alpha is the wave weight, drawn opaque (assets::drawnVertexColor).
    bool flag = false;
    // mtlPolygonOffset: bits 4–5 of the material's second state word (file offset 0x30; statemap variable table of
    // the 1.3 renderer at 0x1018fe20: mask 0x30 of loadBits[1], values "0" / "1" / "2" = 0 / 0x10 / 0x20).
    int polygonOffset = 0;
    // mtlCullFace: bits 14–15 of state word 0 (file offset 0x2c; mask 0xc000, values None / Back / Front = 0x4000 /
    // 0x8000 / 0xc000, 1.3 renderer table 0x1018fa10), set as D3DRS_CULLMODE through {0, NONE, CCW, CW} (0x10190704,
    // 0x1003cb13). Here 0 none, 1 back (D3DCULL_CCW), 2 front (D3DCULL_CW).
    int cull = 0;
    // For Pass::Water `texture` indexes Scene::waters.
    bool scroll = false; // techset `*_scroll` (the scroll technique subtracts the game-time value from the V coordinate)
    uint8_t normalState = 0, specState = 0; // MaterialTexture::samplerState
    int pointNormalTex = -1; // see Batch
    uint8_t pointNormalState = 0;
    uint8_t colorState = 0; // MaterialTexture::samplerState of the colorMap
    assets::AlphaFunc alphaFunc = assets::AlphaFunc::None; // mtlAlphaTest (state word 0), docs/spec/material.md "Alpha test"
    int detail = -1; // Scene::details index (technique set *_detail)
    // Effect techniques that read the post-sun scene copy / $floatz (docs/spec/effects.md "Sprite vertices, $floatz and the
    // post-sun copy"): 1 = effect_zfeather* (zfeather.tech, fxParm[0] = featherParms.x), 2 = distortion (distortion_floatz.tech,
    // fxParm = distortionScale.xy). Both are material constants (constant table at file offset 0x40).
    int fxKind = 0;
    float fxParm[2] = {0, 0};
    int normalTex = -1, specTex = -1; // techset `phong_*_spec*`: normalMap / specularMap images (Scene::textures indices)
    bool waterBlend = false; // mtlBlendOp != Disable (bits 8-10 of state word 0: 0 Disable, 1 Add; inferred, see nofog.sm)
    // The pixel shader writes alpha 1 instead of texture × vertex alpha: the phong_* / ambient_* replace technique sets run the
    // lmap / lprobe / lprobe_sm_ambient shaders with USE_ALPHA 0 (materials/shaders/lib/lightmap.hlsl, lightprobe.hlsl:
    // "fragment.color.a = 1.0f"), and the nofog / fogged state maps write that alpha unblended for mtlBlendOp Disable
    // (separateAlphaBlendFunc Disable, One, Zero). Some models carry vertex alpha 0 (viewmodel_tokarev, crates), which the
    // glow pass would otherwise read as sky (fs_glow_setup nonSky = saturate(4 · alpha)) and bleed the sky colour over.
    bool alphaOne = false;
    int sort = 0;        // draw sort byte (material file offset 0x0d)
    int materialOrder = 0; // assets::materialOrder of the first use of the technique set and of the material
    bool emissive = false;    // effect* technique sets: no lit technique, so drawn in the emissive walk after the post-sun copy
    bool multiplyFog = false; // effect_multiply: the fogged techniques add the multiply_fog pass (effect_multiply_nofog has none)
    bool pointLit = false;    // the technique set has a "pointlight no fog" technique
    bool pointBlend = false;  // ... which is l_point_blend (light scaled by the surface alpha)
    // phong_* technique set: an entity model surface is lit by its light-probe technique (lprobe*: normal-mapped probe, sun and, for
    // _spec sets, specular per pixel; docs/spec/material.md "Model lighting techniques").
    bool probeLit = false;
};

// water.techset / water_l_sun.tech (lib/water.hlsl): waterColor constant and the cubicEnvMap reflection cube.
struct WaterMat {
    SDL_GPUTexture* cube = nullptr;
    float color[3] = {0, 0, 0};
    SDL_GPUTexture* normalMap = nullptr;       // FFT map, updated every frame (semantic-5 texture entry)
    std::shared_ptr<game::WaterSim> sim;
    bool blend = false; // mtlBlendOp != Disable: SrcAlpha/InvSrcAlpha, no depth write (nofog.sm); else One/Zero + depth write
};

// A model uploaded for dynamic (entity) drawing, in model space.
struct GpuModel {
    SDL_GPUBuffer* vertices = nullptr;
    uint32_t vertexOffset = 0; // byte offset of the model's vertices in `vertices` (the skinned entities share Scene::skinArena)
    bool arenaVertices = false; // `vertices` is (or was, before it grew) Scene::skinArena, not a buffer of this model
    uint32_t arenaBytes = 0;    // the size of its vertices in the arena (last skinning)
    SDL_GPUBuffer* indices = nullptr;
    std::vector<Batch> batches;
    // Model-space box of the drawn vertices (for skinned models: of the last skinning), for the dynamic light surface test.
    bool hasBounds = false;
    float mins[3] = {0, 0, 0}, maxs[3] = {0, 0, 0};
    float headerMins[3] = {0, 0, 0}, headerMaxs[3] = {0, 0, 0}; // xmodel header bounds (entity cull, docs/spec/render-hints.md "Entity cull")
};

// Largest offset of the flag cloth wave (flag_flap in the shaders: 5 * weight * the sum of the three amplitudes 1.5, 0.6, 0.34, times the
// offset scale); the cull boxes of flag surfaces are padded by it so the moving cloth is never culled.
constexpr float kFlagWaveMaxOffset = 5.0f * (1.5f + 0.6f + 0.34f);

// Box of a vertex array's positions; waving (flag) vertices widen it by the largest wave offset.
inline void vertexBounds(const std::vector<GpuVertex>& verts, GpuModel& gm) {
    gm.hasBounds = !verts.empty();
    for (int a = 0; a < 3; ++a) gm.mins[a] = 1e30f, gm.maxs[a] = -1e30f;
    for (const GpuVertex& v : verts) {
        const float pad = v.wave[0] != 0.0f ? kFlagWaveMaxOffset * std::abs(v.wave[1]) : 0.0f;
        for (int a = 0; a < 3; ++a) {
            gm.mins[a] = std::min(gm.mins[a], v.pos[a] - pad);
            gm.maxs[a] = std::max(gm.maxs[a], v.pos[a] + pad);
        }
    }
}

// The lighting re-bake running on a thread (docs/render-rebake.md "Stage 4"): the level shows the shipped lightmaps until it is done.
struct RebakeJob {
    std::thread worker;
    std::atomic<bool> done{false};
    std::optional<game::rebake::BakeResult> result;
    std::string message; // what the bake printed (printed by the main thread when the result is installed)
    ~RebakeJob() {
        if (worker.joinable()) worker.join();
    }
};

struct Scene {
    SDL_GPUBuffer* vertices = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    SDL_GPUBuffer* tbn = nullptr;           // world vertices' tangent + binormal (6 floats each), parallel to `vertices`
    SDL_GPUTexture* lmWeightTex = nullptr;  // "$lightmapweights" (32 x 32 RGBA8): (alpha, green) of the normal map -> 4 lightmap coefficient weights
    SDL_GPUTexture* specularity = nullptr;  // "$specularity" lookup (32 x 256 L8): U = specular power, V = N.H
    std::vector<SDL_GPUTexture*> textures; // [0] = white
    struct Detail { int tex; uint8_t state; float scale[2]; }; // material detailMap + detailScale.xy (lib/shade.hlsl USE_DETAIL)
    std::vector<Detail> details;
    std::vector<Lightmap> lightmaps;
    Lightmap dummyLightmap;
    std::vector<Batch> batches;
    // Culling data of `batches` (Renderer::cullWorld): the pieces, the world soup boxes (mins xyz, maxs xyz), the static models and a
    // CPU copy of the static index buffer the per-frame index list is built from.
    std::vector<CullPiece> cullPieces;
    std::vector<std::array<float, 6>> soupBoxes;
    std::vector<StaticModelInstance> staticModels;
    std::vector<uint32_t> cpuIndices;
    // Cells and portals (game/portalvis.h), the soup box of each world soup (-1: none), and per cell the static models whose box
    // overlaps the cell bounds (static models overlapping no cell are in `outsideStaticModels`).
    game::VisWorld vis;
    std::vector<int> soupBoxOfSoup;
    std::vector<std::vector<int>> cellStaticModels;
    std::vector<int> outsideStaticModels;
    SDL_GPUTexture* sky = nullptr;
    std::vector<WaterMat> waters;
    std::unique_ptr<game::CollisionWorld> collision;
    game::MarkSystem marks;
    game::OutdoorMap outdoor; // "$outdoor" (game/outdoor.h), built on first use by a Cloud with particle_cloud_outdoor
    std::unique_ptr<assets::LightGrid> grid;
    std::vector<game::MapLight> mapLights;   // enhanced: the map's light entities (specular of baked lights)
    std::vector<float> smodelLight;          // static-model lighting blocks, 28 floats per instance (fs_smodel)
    SDL_GPUBuffer* smodelLightBuf = nullptr; // the same on the GPU (storage buffer)
    struct SmodelLightSrc { float centre[3]; float direct, indirect; }; // the static-model lighting block's inputs, to refresh it when the light grid is re-baked
    std::vector<SmodelLightSrc> smodelSrc;
    std::shared_ptr<RebakeJob> rebakeJob; // a lighting re-bake still running
    uint64_t gridEpoch = 0;               // counts the light grid's replacements (caches of its samples key on it)
    std::vector<uint8_t> texReflect; // enhanced: reflective surface class per Scene::textures index (0 none, 1 water, 2 glass / ice, 3 metal)
    uint32_t skySize = 0; // edge of the sky cube (enhanced reflections build a mip chain of it)
    uint64_t serial = 0; // distinct per loaded scene (caches keyed on a scene, e.g. the enhanced light-grid lattice)
    std::unordered_map<std::string, int> imageIndex;
    std::unordered_map<std::string, MatInfo> matCache;
    std::map<std::string, int> techsetRanks; // technique set name -> first-use order
    int materialsSeen = 0;                   // materials registered so far
    std::unordered_map<std::string, std::optional<GpuModel>> models;
    // Brush submodels "*N" of script_brushmodel entities (lump 35 index → batches into `vertices` / `indices`, in model
    // space), drawn with the world shaders per entity at its origin/angles while the entity is not hidden
    // (docs/spec/d3dbsp.md "Brush models"). Empty without a level (then they are baked into `batches`).
    std::unordered_map<int, std::vector<Batch>> brushBatches;
    std::unordered_map<int, std::array<float, 6>> brushBounds; // per brush model: local mins xyz, maxs xyz of its drawn soups' vertices
    // CPU-side models for skinned (animated) drawing.
    struct CpuModel {
        assets::XModelParts parts;
        std::vector<assets::XSurface> surfaces;
        std::vector<MatInfo> materials;
        // The model's LODs (docs/spec/render-hints.md "Model LOD"): distances, surface file names and material names; this entry holds
        // LOD 0, the lower ones are loaded on first use by sceneCpuModelLod.
        float lodDist[4] = {0, 0, 0, 0};
        int lodCount = 0;
        std::vector<std::string> lodNames;
        std::vector<std::vector<std::string>> lodMaterials;
        float headerMins[3] = {0, 0, 0}, headerMaxs[3] = {0, 0, 0}; // xmodel header bounds (entity cull)
        // The drawn surfaces as skinModel uploads them, built once when the model is loaded (buildSkinData): per drawn vertex
        // its skinning data and the fields that do not depend on the pose; the index list and the batches.
        struct Skin {
            assets::SkinStream stream;
            std::vector<GpuVertex> base;
            std::vector<uint32_t> indices;
            std::vector<Batch> batches;
        } skin;
        std::vector<std::string> boneKeys; // the bone names in lower case (BoneMap keys)
    };
    std::unordered_map<std::string, std::optional<CpuModel>> cpuModels;
    // Per (entity, model) skinned models drawn: index buffer and batches; the vertices, re-filled every frame, are in skinArena
    // (entities) or in a buffer of the model's own (the view model).
    std::map<std::pair<int, std::string>, GpuModel> skinned;
    // The skinned entity vertices of the last gather, one model after the other (SkinBatch); grown when a gather needs more.
    SDL_GPUBuffer* skinArena = nullptr;
    uint32_t skinArenaSize = 0;
    std::unordered_map<std::string, bool> cloudOutdoor; // cloud shader -> its technique set is particle_cloud_outdoor (cloudModel)
    Vec3 sunDirection{0, 0, 1};
    Vec3 sunColor{1, 1, 1};
    Camera start;
};

// L8 height map with mips (the r_rendererInUse = dx9 path 0x1002cbd0 + 0x1002cc70, format D3DFMT_L8).

} // namespace iw2view
