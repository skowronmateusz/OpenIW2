// The scene code of iw2view (scene.cpp): the functions that fill and release a Scene, and the skin batch.
#pragma once
#include "gfx_types.h"

namespace iw2view {
using namespace iw2;

void uploadWaterMap(Uploader& up, WaterMat& w, float seconds);
void updateWaterMaps(Scene& scene, SDL_GPUDevice* dev, float seconds);
Pass classify(const std::string& techset);
SDL_GPUTexture* createTexture(SDL_GPUDevice* dev, SDL_GPUTextureFormat fmt, uint32_t w, uint32_t h, uint32_t levels,
                              uint32_t layers = 1, SDL_GPUTextureType type = SDL_GPU_TEXTURETYPE_2D);
SDL_GPUTexture* loadCubeImage(SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::string& name, uint32_t* sizeOut = nullptr);
SDL_GPUTexture* loadImage(SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::string& name);
Vec3 parseVec3(const std::string& s);
MatInfo sceneMaterial(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::string& name);
const GpuModel* sceneModel(Scene& scene, SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& name);
void buildSkinData(Scene::CpuModel& cm);
const Scene::CpuModel* sceneCpuModel(Scene& scene, SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& name);
const Scene::CpuModel* sceneCpuModelLod(Scene& scene, SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& name, const Scene::CpuModel& base, int lod);

// IW2_BENCH counters: models skinned on the CPU and their vertices since the last reset.
struct SkinStats { uint64_t models = 0, vertices = 0; std::map<std::string, std::pair<int, uint64_t>>* byName = nullptr; };
inline SkinStats g_skinStats;

// Skins one model with a pose into staging memory and computes its drawn-vertex box (vertexBounds).
void skinInto(GpuVertex* out, const Scene::CpuModel::Skin& sk, const assets::XPose& pose, GpuModel& gm);

// The skinning of one gather, queued by skinModel: the models are skinned on all cores into one staging range, uploaded with one
// copy into Scene::skinArena (each model at its own offset). Each job owns its pose; a model skinned twice in one batch keeps the
// later pose, as when the models were skinned one after the other.
class SkinBatch {
public:
    SkinBatch(SDL_GPUDevice* dev, Scene& scene) : dev_(dev), scene_(scene), up_(dev, false) {}
    ~SkinBatch() {
        try { run(); } catch (const std::exception& e) { std::cerr << "warning: skinning: " << e.what() << "\n"; }
    }

    // False when the staging range is full (the caller skins the model into a buffer of its own).
    bool add(const Scene::CpuModel::Skin& sk, const assets::XPose& pose, GpuModel& gm) {
        const uint32_t size = uint32_t(sk.base.size() * sizeof(GpuVertex));
        if (!up_.fits(size)) return false;
        uint32_t offset = 0;
        auto* out = reinterpret_cast<GpuVertex*>(up_.stage(size, offset));
        if (auto [it, fresh] = pending_.try_emplace(&gm, jobs_.size()); !fresh) {
            jobs_[it->second].gm = nullptr;
            it->second = jobs_.size();
        }
        jobs_.push_back({out, offset, &sk, pose, &gm});
        end_ = std::max(end_, offset + size);
        return true;
    }
    // Drops a queued job of a model that is being skinned elsewhere after all (its buffer of its own).
    void forget(const GpuModel& gm) {
        if (auto it = pending_.find(&gm); it != pending_.end()) {
            jobs_[it->second].gm = nullptr;
            pending_.erase(it);
        }
    }
    void run() {
        if (jobs_.empty()) return;
        dispatch_apply_f(jobs_.size(), dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), this, [](void* ctx, size_t i) {
            const Job& j = static_cast<SkinBatch*>(ctx)->jobs_[i];
            if (j.gm) skinInto(j.out, *j.skin, j.pose, *j.gm);
        });
        if (end_ > scene_.skinArenaSize) { // released once the GPU no longer uses it
            if (scene_.skinArena) SDL_ReleaseGPUBuffer(dev_, scene_.skinArena);
            SDL_GPUBufferCreateInfo vb{};
            vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
            vb.size = std::max<uint32_t>(end_ + end_ / 2, 4u << 20);
            scene_.skinArena = SDL_CreateGPUBuffer(dev_, &vb);
            if (!scene_.skinArena) sdlFail("skin arena");
            scene_.skinArenaSize = vb.size;
        }
        up_.copyStaged(0, scene_.skinArena, 0, end_);
        for (const Job& j : jobs_)
            if (j.gm) {
                if (j.gm->vertices && !j.gm->arenaVertices) SDL_ReleaseGPUBuffer(dev_, j.gm->vertices);
                j.gm->vertices = scene_.skinArena, j.gm->vertexOffset = j.offset, j.gm->arenaVertices = true;
                j.gm->arenaBytes = uint32_t(j.skin->base.size() * sizeof(GpuVertex));
            }
        up_.flush();
        jobs_.clear();
        pending_.clear();
        end_ = 0;
    }

private:
    struct Job {
        GpuVertex* out;
        uint32_t offset; // in the staging range and in the arena
        const Scene::CpuModel::Skin* skin;
        assets::XPose pose;
        GpuModel* gm; // null: superseded by a later job for the same model
    };
    SDL_GPUDevice* dev_;
    Scene& scene_;
    Uploader up_;
    std::vector<Job> jobs_;
    std::unordered_map<const GpuModel*, size_t> pending_;
    uint32_t end_ = 0;
};

const GpuModel* skinModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, int entity, const std::string& name,
                          const Scene::CpuModel& cm, const assets::XPose& pose, SkinBatch* batch = nullptr);
const GpuModel* spriteModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::vector<game::FxSprite>& sprites,
                            const Vec3& right, const Vec3& upv);
const GpuModel* cloudModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::vector<game::FxCloud>& clouds,
                           const Vec3& right, const Vec3& upv);
const GpuModel* marksModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs);
using BoneMap = std::unordered_map<std::string, std::pair<std::array<float, 3>, assets::Quat>>;
std::string lowerName(std::string s);
Vec3 worldSunColor(const Vec3& suncolor, float sunlight, float ambient, float diffuseFraction);
void addBones(BoneMap& map, const Scene::CpuModel& cm, const assets::XPose& pose);
assets::XPose attachmentPose(const BoneMap& bones, const Scene::CpuModel& cm, const std::string& tag,
                             const assets::XPose* animated = nullptr);
const assets::XAnim* viewAnim(const fs::Vfs& vfs, const std::string& name);
void releaseScene(SDL_GPUDevice* dev, Scene& scene);
float specColorScaleDvar();
float cosinePowerShiftDvar();
std::vector<uint8_t> lightmapWeightsTable();
std::vector<uint8_t> specularityTable(float shift);
// Lighting re-bake (docs/render-rebake.md): set before each level load; pollRebake installs a finished bake.
extern bool gRebakeWanted, gRebakeAsync;
void pollRebake(SDL_GPUDevice* dev, Scene& scene, bool wait);
Scene loadScene(SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& mapName, bool staticScriptModels);
Scene emptyScene(SDL_GPUDevice* dev);

} // namespace iw2view
