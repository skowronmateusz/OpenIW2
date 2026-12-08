// iw2view's scene code: textures and materials, the level and its models (static, skinned, sprites, clouds, marks), the lighting
// re-bake and the loading of a level into a Scene (scene.h).
#include "scene.h"

namespace iw2view {

void uploadWaterMap(Uploader& up, WaterMat& w, float seconds) {
    std::vector<std::vector<uint8_t>> levels;
    w.sim->updateL8(seconds, levels);
    uint32_t dim = uint32_t(w.sim->size());
    for (size_t l = 0; l < levels.size(); ++l, dim = std::max(1u, dim / 2))
        up.texture(w.normalMap, uint32_t(l), 0, dim, dim, levels[l].data(), uint32_t(levels[l].size()));
}

// Regenerates every water normal map for the given time in seconds (1002cd30: once per frame, r_drawWater on).
void updateWaterMaps(Scene& scene, SDL_GPUDevice* dev, float seconds) {
    if (scene.waters.empty()) return;
    Uploader up(dev, false);
    for (auto& w : scene.waters)
        if (w.sim && w.normalMap) uploadWaterMap(up, w, seconds);
}

Pass classify(const std::string& techset) {
    if (techset == "sky") return Pass::Sky;
    if (techset == "water") return Pass::Water;
    if (techset == "tools" || techset.rfind("tools", 0) == 0) return Pass::Skip;
    // Technique set "distortion" (iw_07.iwd materials/techniques/distortion.tech, shaders/lib/distortion.hlsl): the colorMap is a
    // du/dv map that only offsets a lookup of the resolved scene (sampler.resolvedPostSun); the output is the scene sample times
    // the vertex colour, alpha = vertex alpha · map alpha. Its texels are never shown as colours (drawn as a sprite they gave the
    // green / red halo around fires, gfx_distortion_heat). The scene-copy refraction pass is implemented for effect sprites (below).
    // What the shipped files fix: distortion.techset maps the emissive variants to distortion.tech (stateMap nofog: the
    // material's blend) and the feathered ones to distortion_floatz.tech; the vertex shader offsets the projected position by
    // du·T' + dv·B' with T' = distortionScale.x · (1,-1,1,1) · clipSpaceLookupScale · clip(tangent), B' likewise with
    // -distortionScale.y and the binormal (non-float-z: map in [0,1], start shifted by -(T' + B'), T' and B' doubled).
    // Found in the 1.3 DLL: clipSpaceLookupScale = (0.5 w / W, -0.5 h / H, 0, 1) and
    // clipSpaceLookupOffset = ((x + w / 2 + 0.5) / W, (y + h / 2 + 0.5) / H, 0, 0) for the viewport (x, y, w, h) in a W x H
    // target (0x1003eae0, constants at 0x1070c2e0 / 0x1070c2f0); sampler resolvedPostSun (code sampler 0xe, switch
    // 0x10038dd0) is the render target 0x1070eb54, which render command 0x100310a0 sets by a StretchRect of the back buffer
    // (0x1002eeb0) when r_distortion (default 1) or the glow chain needs it, else "none" (0xe).
    // Frame order (scene builder 0x100254a9..0x10025671; commands dispatch through the table at 0x10190518, 0x1003417c): draw
    // lists with technique type 1 "sky" and 6 "lightmap no fog" (0x10021cf0), then 0x10021d80, then the post-sun resolve
    // (command 0x19 = 0x100310a0, emitted by 0x10022510 at 0x100255b9 when the view flag +4 is set), later the effects with
    // technique type 0x18 "emissive feathered no fog" when r_zFeather (0x101ce694, default 1) is on and $floatz (0x101d489c)
    // exists, else 0x15 "emissive no fog" (types: name table built at 0x1001c0d1..). So distortion samples the opaque scene
    // and, with the default r_zFeather, runs distortion_floatz.tech, which needs the float-z target.
    // Sprite vertices (docs/spec/effects.md "Sprite vertices, $floatz and the post-sun copy"): tangent = -(half width vector),
    // binormal = half height vector (billboard: -width * view row 1, height * view row 2). The post-sun copy only happens when the
    // scene viewport equals the window. $floatz = R32F target of clip z built by technique type 2 "build floatz" (sky: max extent).
    // Implemented in Renderer::draw (post-sun copy + $floatz from the depth buffer) and fs_distort; as a world / model material it
    // stays skipped (only effect sprites carry the tangent / binormal); sprites keep it through MatInfo::fxKind 2.
    if (techset == "distortion") return Pass::Skip;
    // Technique set "objective" (objective.techset: every lit variant -> objective_base.tech, stateMap objective.sm): the glowing
    // twin of an objective model (weapon_tt30_obj, military_tntbomb_obj, ...), added over the scene, never opaque.
    if (techset == "objective") return Pass::Objective;
    if (techset.find("_add") != std::string::npos) return Pass::Additive;
    // effect_multiply -> vertcol_mul.tech -> mul.hlsl: multiplied into the framebuffer (DST_COLOR, ZERO), unlit.
    if (techset == "effect_multiply") return Pass::Multiply;
    if (techset.find("blend") != std::string::npos || techset.rfind("effect", 0) == 0) return Pass::Blend;
    if (techset.find("alphatest") != std::string::npos) return Pass::AlphaTest;
    return Pass::Opaque;
}

SDL_GPUTexture* createTexture(SDL_GPUDevice* dev, SDL_GPUTextureFormat fmt, uint32_t w, uint32_t h, uint32_t levels,
                              uint32_t layers, SDL_GPUTextureType type) {
    SDL_GPUTextureCreateInfo info{};
    info.type = type;
    info.format = fmt;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = layers;
    info.num_levels = levels;
    SDL_GPUTexture* t = SDL_CreateGPUTexture(dev, &info);
    if (!t) sdlFail("SDL_CreateGPUTexture");
    return t;
}

SDL_GPUTexture* loadCubeImage(SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::string& name, uint32_t* sizeOut) {
    const auto data = vfs.read("images/" + name + ".iwi");
    if (!data) return nullptr;
    try {
        const auto img = assets::parseIwi(*data);
        if (img.faceCount != 6) return nullptr;
        const auto& l0 = img.levels[0];
        SDL_GPUTexture* tex = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, uint32_t(l0.width), uint32_t(l0.height), 1, 6,
                                            SDL_GPU_TEXTURETYPE_CUBE);
        if (sizeOut) *sizeOut = uint32_t(l0.width);
        for (int f = 0; f < 6; ++f) {
            const auto rgba = assets::decodeToRgba(img, 0, f);
            up.texture(tex, 0, uint32_t(f), uint32_t(l0.width), uint32_t(l0.height), rgba.data(), uint32_t(rgba.size()));
        }
        return tex;
    } catch (const std::exception& e) {
        std::cerr << "warning: sky image " << name << ": " << e.what() << "\n";
        return nullptr;
    }
}

SDL_GPUTexture* loadImage(SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::string& name) {
    const auto data = vfs.read("images/" + name + ".iwi");
    if (!data) return nullptr;
    try {
        const auto img = assets::parseIwi(*data);
        if (img.faceCount != 1) return nullptr;
        const auto f = img.header.format;
        const bool bc = f == assets::IwiFormat::DXT1 || f == assets::IwiFormat::DXT3 || f == assets::IwiFormat::DXT5;
        const bool bcOk = bc && img.header.width % 4 == 0 && img.header.height % 4 == 0;
        // Only keep mips that stay block-aligned for compressed formats.
        uint32_t levels = uint32_t(img.levels.size());
        if (bcOk)
            for (uint32_t l = 0; l < img.levels.size(); ++l)
                if (img.levels[l].width % 4 || img.levels[l].height % 4) { levels = std::max(1u, l); break; }

        SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        if (bcOk) fmt = f == assets::IwiFormat::DXT1   ? SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM
                        : f == assets::IwiFormat::DXT3 ? SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM
                                                       : SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM;
        SDL_GPUTexture* tex = createTexture(dev, fmt, uint32_t(img.header.width), uint32_t(img.header.height), levels);
        for (uint32_t l = 0; l < levels; ++l) {
            const auto& lvl = img.levels[l];
            if (bcOk) {
                up.texture(tex, l, 0, uint32_t(lvl.width), uint32_t(lvl.height), lvl.faces[0].data(), uint32_t(lvl.faces[0].size()));
            } else {
                const auto rgba = assets::decodeToRgba(img, int(l));
                up.texture(tex, l, 0, uint32_t(lvl.width), uint32_t(lvl.height), rgba.data(), uint32_t(rgba.size()));
            }
        }
        return tex;
    } catch (const std::exception& e) {
        std::cerr << "warning: image " << name << ": " << e.what() << "\n";
        return nullptr;
    }
}

Vec3 parseVec3(const std::string& s) {
    Vec3 v;
    std::istringstream in(s);
    in >> v.x >> v.y >> v.z;
    return v;
}

MatInfo sceneMaterial(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::string& name) {
    if (auto it = scene.matCache.find(name); it != scene.matCache.end()) return it->second;
    MatInfo mi{Pass::Opaque, 0};
    if (const auto md = vfs.read("materials/" + name)) {
        if (md->size() > 0x30) {
            mi.polygonOffset = ((*md)[0x30] >> 4) & 3;
            const int cf = ((*md)[0x2d] >> 6) & 3; // bits 14–15 of the word at 0x2c
            mi.cull = cf == 2 ? 1 : cf == 3 ? 2 : 0;
            mi.waterBlend = (((*md)[0x2d]) & 7) != 0; // blendOp, bits 8-10
            mi.alphaFunc = assets::decodeAlphaFunc(uint32_t((*md)[0x2c]) | uint32_t((*md)[0x2d]) << 8);
        }
        try {
            const auto m = assets::parseMaterial(*md);
            mi.pass = classify(m.techniqueSet);
            mi.flag = assets::isFlagTechniqueSet(m.techniqueSet);
            mi.sort = md->size() > 0x0d ? (*md)[0x0d] : 0;
            mi.materialOrder = assets::materialOrder(scene.techsetRanks.try_emplace(m.techniqueSet, int(scene.techsetRanks.size())).first->second, scene.materialsSeen++);
            if (const auto ts = vfs.read("materials/techniquesets/" + m.techniqueSet + ".techset")) {
                const std::string text(ts->begin(), ts->end());
                mi.pointLit = text.find("\"pointlight no fog\"") != std::string::npos;
                mi.pointBlend = text.find("l_point_blend") != std::string::npos;
            }
            mi.emissive = m.techniqueSet.rfind("effect", 0) == 0;
            mi.multiplyFog = m.techniqueSet == "effect_multiply";
            // The state maps pass the blend through from the material, so it decides the pass, not the technique set name
            // (effect_multiply_nofog multiplies, nine unlit_blend materials add).
            if (md->size() > 0x30 && (mi.pass == Pass::Blend || mi.pass == Pass::Additive || mi.pass == Pass::Multiply)) {
                const uint32_t word0 = uint32_t((*md)[0x2c]) | uint32_t((*md)[0x2d]) << 8;
                const assets::MaterialBlend blend = assets::decodeMaterialBlend(word0);
                if (blend == assets::MaterialBlend::Additive) mi.pass = Pass::Additive;
                else if (blend == assets::MaterialBlend::Multiply) mi.pass = Pass::Multiply;
                else if (blend == assets::MaterialBlend::Alpha) mi.pass = Pass::Blend;
            }
            if (m.techniqueSet == "distortion" || m.techniqueSet.rfind("effect_zfeather", 0) == 0) {
                const bool dist = m.techniqueSet == "distortion";
                mi.fxKind = dist ? 2 : m.techniqueSet.rfind("effect_zfeather_outdoor", 0) == 0 ? 3 : 1;
                for (const auto& c : m.constants)
                    if (c.name == (dist ? "distortionScale" : "featherParms")) mi.fxParm[0] = c.value[0], mi.fxParm[1] = c.value[1];
            }
            if (mi.pass == Pass::Water) {
                WaterMat wm;
                for (const auto& t : m.textures)
                    if (t.samplerName == "cubicEnvMap") wm.cube = loadCubeImage(dev, up, vfs, t.imageName);
                for (const auto& t : m.textures)
                    if (t.semantic == assets::TextureSemantic::Water && t.water.size >= 2) {
                        game::WaterParams wp;
                        wp.size = t.water.size;
                        wp.lx = t.water.lx, wp.ly = t.water.ly, wp.amplitude = t.water.amplitude, wp.v = t.water.v;
                        wp.windX = t.water.windX, wp.windY = t.water.windY;
                        wm.sim = std::make_shared<game::WaterSim>(wp);
                        uint32_t lv = 1;
                        for (int d = wp.size; d > 1; d /= 2) ++lv;
                        wm.normalMap = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, uint32_t(wp.size), uint32_t(wp.size), lv);
                        uploadWaterMap(up, wm, 0.0f);
                    }
                for (const auto& c : m.constants)
                    if (c.name == "waterColor") wm.color[0] = c.value[0], wm.color[1] = c.value[1], wm.color[2] = c.value[2];
                wm.blend = mi.waterBlend;
                mi.texture = int(scene.waters.size());
                scene.waters.push_back(wm);
                scene.matCache.emplace(name, mi);
                return mi;
            }
            mi.scroll = m.techniqueSet.size() > 7 && m.techniqueSet.compare(m.techniqueSet.size() - 7, 7, "_scroll") == 0;
            mi.alphaOne = mi.pass == Pass::Opaque && (m.techniqueSet.rfind("phong_", 0) == 0 || m.techniqueSet.rfind("ambient_", 0) == 0);
            mi.probeLit = m.techniqueSet.rfind("phong_", 0) == 0;
            for (const auto& t : m.textures)
                if (t.samplerName == "colorMap") { mi.colorState = t.samplerState; break; }
            const std::string& img = m.colorImage();
            auto imageSlot = [&](const std::string& image) {
                auto it = scene.imageIndex.find(image);
                if (it == scene.imageIndex.end()) {
                    SDL_GPUTexture* t = nullptr;
                    if (image == "$black") { // built-in image: 1.3 DLL 0x10010920 fills "$black" with one colour (0, 0, 0, 0xff) via 0x10010170 ("$white": 255, 255, 255, 0xff); a 1x1 texture samples the same
                        const uint8_t black[4] = {0, 0, 0, 255};
                        t = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, 1, 1);
                        up.texture(t, 0, 0, 1, 1, black, 4);
                    } else t = loadImage(dev, up, vfs, image);
                    int idx = 0;
                    if (t) {
                        idx = int(scene.textures.size());
                        scene.textures.push_back(t);
                    }
                    it = scene.imageIndex.emplace(image, idx).first;
                }
                return it->second;
            };
            if (mi.pass == Pass::Sky) {
                if (!scene.sky) scene.sky = loadCubeImage(dev, up, vfs, img, &scene.skySize);
            } else if (!img.empty() && (img == "$black" || (img[0] != '$' && (mi.pass != Pass::Skip || mi.fxKind == 2)))) { // the "black" material (technique set "tools") is a UI background
                mi.texture = imageSlot(img);
                // The l_point techniques of every phong_* techset sample material.normalMap; "$identitynormalmap" is the flat default.
                if (m.techniqueSet.rfind("phong_", 0) == 0)
                    for (const auto& t : m.textures)
                        if (t.semantic == assets::TextureSemantic::Normal && t.samplerName == "normalMap" && !t.imageName.empty() && t.imageName[0] != '$') {
                            mi.pointNormalTex = imageSlot(t.imageName);
                            mi.pointNormalState = t.samplerState;
                        }
                // phong_*_spec* techsets (lmap_s / lprobe_s): normalMap (semantic 3) + specularMap (semantic 4).
                if (m.techniqueSet.rfind("phong_", 0) == 0 && m.techniqueSet.find("_spec") != std::string::npos)
                    for (const auto& t : m.textures) {
                        if (t.imageName.empty() || t.imageName[0] == '$') continue;
                        if (t.semantic == assets::TextureSemantic::Normal && t.samplerName == "normalMap") { mi.normalTex = imageSlot(t.imageName); mi.normalState = t.samplerState; }
                        if (t.semantic == assets::TextureSemantic::Specular && t.samplerName == "specularMap") { mi.specTex = imageSlot(t.imageName); mi.specState = t.samplerState; }
                    }
                // phong_*_detail techsets (lmap_dtl / lmap_a_dtl / lprobe_dtl / l_point_dtl and the _s variants): detailMap + detailScale.
                if (m.techniqueSet.rfind("phong_", 0) == 0 && m.techniqueSet.find("_detail") != std::string::npos)
                    for (const auto& t : m.textures) {
                        if (t.imageName.empty() || t.imageName[0] == '$' || t.samplerName != "detailMap") continue;
                        Scene::Detail dt{imageSlot(t.imageName), t.samplerState, {1.0f, 1.0f}};
                        for (const auto& c : m.constants)
                            if (c.name == "detailScale") dt.scale[0] = c.value[0], dt.scale[1] = c.value[1];
                        mi.detail = int(scene.details.size());
                        scene.details.push_back(dt);
                    }
            }
        } catch (const std::exception& e) {
            std::cerr << "warning: material " << name << ": " << e.what() << "\n";
        }
    }
    scene.matCache.emplace(name, mi);
    return mi;
}

// Loads an xmodel's LOD 0 into GPU buffers for entity drawing (cached; nullptr if it cannot be loaded).
const GpuModel* sceneModel(Scene& scene, SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& name) {
    if (auto it = scene.models.find(name); it != scene.models.end()) return it->second ? &*it->second : nullptr;
    auto& slot = scene.models[name];
    try {
        const auto md = vfs.read(name);
        if (!md) throw std::runtime_error("missing");
        const auto xm = assets::parseXModel(*md);
        const auto pd = vfs.read("xmodelparts/" + xm.lods.at(0).name);
        const auto sd = vfs.read("xmodelsurfs/" + xm.lods.at(0).name);
        if (!pd || !sd) throw std::runtime_error("missing parts or surfs");
        const auto surfs = assets::parseXModelSurfs(*sd, assets::parseXModelParts(*pd));
        Uploader up(dev);
        std::vector<GpuVertex> verts;
        std::vector<uint32_t> indices;
        GpuModel gm;
        for (size_t si = 0; si < surfs.size(); ++si) {
            const MatInfo mi = si < xm.lods[0].materials.size() ? sceneMaterial(scene, dev, up, vfs, xm.lods[0].materials[si]) : MatInfo{Pass::Opaque, 0};
            if (mi.pass == Pass::Skip || mi.pass == Pass::Sky) continue;
            const uint32_t base = uint32_t(verts.size());
            for (const auto& v : surfs[si].vertices) {
                GpuVertex g{};
                std::memcpy(g.pos, v.position.data(), 12);
                std::memcpy(g.normal, v.normal.data(), 12);
                std::memcpy(g.tangent, v.tangent.data(), 12);
                std::memcpy(g.binormal, v.binormal.data(), 12);
                { const auto c = assets::drawnVertexColor(mi.flag, v.color); std::memcpy(g.color, c.data(), 4); }
                if (mi.flag) g.wave[0] = float(v.color[3]) / 255.0f, g.wave[1] = 1.0f;
                g.uv[0] = v.uv[0];
                g.uv[1] = v.uv[1];
                g.light[0] = g.light[1] = g.light[2] = 1.0f;
                verts.push_back(g);
            }
            Batch b;
            b.pass = mi.pass;
            b.sort = mi.sort, b.materialOrder = mi.materialOrder, b.emissive = mi.emissive, b.pointLit = mi.pointLit, b.pointBlend = mi.pointBlend, b.pointNormalTex = mi.pointNormalTex, b.pointNormalState = mi.pointNormalState; b.probeLit = mi.probeLit, b.specTex = mi.specTex, b.specState = mi.specState;
            b.texture = mi.texture;
            b.lightmap = -3;
            b.polygonOffset = mi.polygonOffset;
            b.cull = mi.cull;
        b.scroll = mi.scroll;
            b.detail = mi.detail;
            b.alphaOne = mi.alphaOne;
            b.colorState = mi.colorState;
            b.alphaFunc = mi.alphaFunc;
            b.firstIndex = uint32_t(indices.size());
            for (uint16_t i : surfs[si].indices) indices.push_back(base + i);
            b.indexCount = uint32_t(indices.size()) - b.firstIndex;
            gm.batches.push_back(b);
        }
        if (verts.empty()) throw std::runtime_error("no drawable surfaces");
        SDL_GPUBufferCreateInfo vb{};
        vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        vb.size = uint32_t(verts.size() * sizeof(GpuVertex));
        gm.vertices = SDL_CreateGPUBuffer(dev, &vb);
        SDL_GPUBufferCreateInfo ib{};
        ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        ib.size = uint32_t(indices.size() * 4);
        gm.indices = SDL_CreateGPUBuffer(dev, &ib);
        up.buffer(gm.vertices, verts.data(), vb.size);
        up.buffer(gm.indices, indices.data(), ib.size);
        up.flush();
        vertexBounds(verts, gm);
        for (int a = 0; a < 3; ++a) gm.headerMins[a] = xm.mins[size_t(a)], gm.headerMaxs[a] = xm.maxs[size_t(a)];
        slot = std::move(gm);
        return &*slot;
    } catch (const std::exception& e) {
        std::cerr << "warning: model " << name << ": " << e.what() << "\n";
        slot.reset();
        return nullptr;
    }
}

// Flattens a loaded CPU model's drawn surfaces (materials not skipped) for skinModel and keeps its lower-case bone names.
void buildSkinData(Scene::CpuModel& cm) {
    for (const auto& b : cm.parts.bones) {
        std::string n = b.name;
        for (char& c : n) c = char(std::tolower(static_cast<unsigned char>(c)));
        cm.boneKeys.push_back(std::move(n));
    }
    auto& sk = cm.skin;
    for (size_t si = 0; si < cm.surfaces.size(); ++si) {
        const MatInfo mi = si < cm.materials.size() ? cm.materials[si] : MatInfo{Pass::Opaque, 0};
        if (mi.pass == Pass::Skip || mi.pass == Pass::Sky) continue;
        const uint32_t base = uint32_t(sk.base.size());
        for (const auto& v : cm.surfaces[si].vertices) {
            GpuVertex g{};
            { const auto c = assets::drawnVertexColor(mi.flag, v.color); std::memcpy(g.color, c.data(), 4); }
            if (mi.flag) g.wave[0] = float(v.color[3]) / 255.0f, g.wave[1] = 1.0f;
            g.uv[0] = v.uv[0];
            g.uv[1] = v.uv[1];
            sk.base.push_back(g);
            sk.stream.add(v);
        }
        Batch b;
        b.pass = mi.pass;
        b.sort = mi.sort, b.materialOrder = mi.materialOrder, b.emissive = mi.emissive, b.pointLit = mi.pointLit, b.pointBlend = mi.pointBlend, b.pointNormalTex = mi.pointNormalTex, b.pointNormalState = mi.pointNormalState; b.probeLit = mi.probeLit, b.specTex = mi.specTex, b.specState = mi.specState;
        b.texture = mi.texture;
        b.lightmap = -3;
        b.polygonOffset = mi.polygonOffset;
        b.cull = mi.cull;
        b.scroll = mi.scroll;
        b.detail = mi.detail;
        b.alphaOne = mi.alphaOne;
        b.colorState = mi.colorState;
        b.alphaFunc = mi.alphaFunc;
        b.firstIndex = uint32_t(sk.indices.size());
        for (uint16_t i : cm.surfaces[si].indices) sk.indices.push_back(base + i);
        b.indexCount = uint32_t(sk.indices.size()) - b.firstIndex;
        sk.batches.push_back(b);
    }
}

const Scene::CpuModel* sceneCpuModel(Scene& scene, SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& name) {
    if (auto it = scene.cpuModels.find(name); it != scene.cpuModels.end()) return it->second ? &*it->second : nullptr;
    auto& slot = scene.cpuModels[name];
    try {
        const auto md = vfs.read(name);
        if (!md) throw std::runtime_error("missing");
        const auto xm = assets::parseXModel(*md);
        const auto pd = vfs.read("xmodelparts/" + xm.lods.at(0).name);
        const auto sd = vfs.read("xmodelsurfs/" + xm.lods.at(0).name);
        if (!pd || !sd) throw std::runtime_error("missing parts or surfs");
        Scene::CpuModel cm;
        cm.parts = assets::parseXModelParts(*pd);
        cm.surfaces = assets::parseXModelSurfs(*sd, cm.parts);
        Uploader up(dev);
        for (const auto& mn : xm.lods[0].materials) cm.materials.push_back(sceneMaterial(scene, dev, up, vfs, mn));
        up.flush();
        for (size_t k = 0; k < xm.lods.size() && k < 4; ++k) {
            cm.lodDist[k] = xm.lods[k].distance;
            cm.lodNames.push_back(xm.lods[k].name);
            cm.lodMaterials.push_back(xm.lods[k].materials);
        }
        cm.lodCount = int(cm.lodNames.size());
        for (int a = 0; a < 3; ++a) cm.headerMins[a] = xm.mins[size_t(a)], cm.headerMaxs[a] = xm.maxs[size_t(a)];
        slot = std::move(cm);
        buildSkinData(*slot);
        return &*slot;
    } catch (const std::exception& e) {
        std::cerr << "warning: model " << name << ": " << e.what() << "\n";
        slot.reset();
        return nullptr;
    }
}

// LOD `lod` (> 0) of a CPU model: its surfaces (skinned with the LOD 0 skeleton, which every LOD shares) and materials, cached under
// "<name>#lod<k>". Null when the files are missing.
const Scene::CpuModel* sceneCpuModelLod(Scene& scene, SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& name, const Scene::CpuModel& base, int lod) {
    const std::string key = name + "#lod" + std::to_string(lod);
    if (auto it = scene.cpuModels.find(key); it != scene.cpuModels.end()) return it->second ? &*it->second : nullptr;
    auto& slot = scene.cpuModels[key];
    try {
        if (lod <= 0 || lod >= base.lodCount) throw std::runtime_error("no such LOD");
        const auto sd = vfs.read("xmodelsurfs/" + base.lodNames[size_t(lod)]);
        if (!sd) throw std::runtime_error("missing surfs " + base.lodNames[size_t(lod)]);
        Scene::CpuModel cm;
        cm.parts = base.parts;
        cm.surfaces = assets::parseXModelSurfs(*sd, cm.parts);
        Uploader up(dev);
        for (const auto& mn : base.lodMaterials[size_t(lod)]) cm.materials.push_back(sceneMaterial(scene, dev, up, vfs, mn));
        up.flush();
        slot = std::move(cm);
        buildSkinData(*slot);
        return &*slot;
    } catch (const std::exception& e) {
        std::cerr << "warning: model " << name << " lod " << lod << ": " << e.what() << "\n";
        slot.reset();
        return nullptr;
    }
}


// Skins one model with a pose into staging memory and computes its drawn-vertex box (vertexBounds). The staging memory may be
// uncached, so it is only written.
void skinInto(GpuVertex* out, const Scene::CpuModel::Skin& sk, const assets::XPose& pose, GpuModel& gm) {
    const size_t count = sk.base.size();
    gm.hasBounds = count != 0;
    for (int a = 0; a < 3; ++a) gm.mins[a] = 1e30f, gm.maxs[a] = -1e30f;
    for (size_t k = 0; k < count; ++k) {
        GpuVertex g = sk.base[k];
        std::array<float, 3> p, n, tangent, binormal;
        sk.stream.skin(k, pose, p, n, tangent, binormal);
        std::memcpy(g.pos, p.data(), 12);
        std::memcpy(g.normal, n.data(), 12);
        std::memcpy(g.tangent, tangent.data(), 12);
        std::memcpy(g.binormal, binormal.data(), 12);
        const float pad = g.wave[0] != 0.0f ? kFlagWaveMaxOffset * std::abs(g.wave[1]) : 0.0f;
        for (int a = 0; a < 3; ++a) {
            gm.mins[a] = std::min(gm.mins[a], g.pos[a] - pad);
            gm.maxs[a] = std::max(gm.maxs[a], g.pos[a] + pad);
        }
        out[k] = g;
    }
}


// Skins a CPU model with a pose for drawing; returns the model to draw. With a batch the model goes into the batch's shared buffer
// when the batch runs, otherwise (or when the batch is full) into a vertex buffer of its own at once.
const GpuModel* skinModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, int entity, const std::string& name,
                          const Scene::CpuModel& cm, const assets::XPose& pose, SkinBatch* batch) {
    ++g_skinStats.models;
    const auto& sk = cm.skin;
    const size_t count = sk.base.size();
    g_skinStats.vertices += count;
    if (g_skinStats.byName) { auto& e = (*g_skinStats.byName)[name]; ++e.first; e.second += count; }
    if (count == 0) return nullptr;
    auto key = std::make_pair(entity, name);
    auto it = scene.skinned.find(key);
    if (it == scene.skinned.end()) {
        GpuModel gm;
        SDL_GPUBufferCreateInfo ib{};
        ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        ib.size = uint32_t(sk.indices.size() * 4);
        gm.indices = SDL_CreateGPUBuffer(dev, &ib);
        up.buffer(gm.indices, sk.indices.data(), ib.size);
        gm.batches = sk.batches;
        it = scene.skinned.emplace(key, gm).first;
    }
    GpuModel& gm = it->second;
    if (batch && batch->add(sk, pose, gm)) return &gm;
    if (batch) batch->forget(gm);
    if (!gm.vertices || gm.arenaVertices) { // a buffer of its own
        SDL_GPUBufferCreateInfo vb{};
        vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        vb.size = uint32_t(count * sizeof(GpuVertex));
        gm.vertices = SDL_CreateGPUBuffer(dev, &vb);
        gm.vertexOffset = 0;
        gm.arenaVertices = false;
    }
    skinInto(static_cast<GpuVertex*>(up.bufferSpace(gm.vertices, uint32_t(count * sizeof(GpuVertex)))), sk, pose, gm);
    return &gm;
}

// Builds camera-facing quads for effect sprites into a per-frame model (size = half width; inferred).
const GpuModel* spriteModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::vector<game::FxSprite>& sprites,
                            const Vec3& right, const Vec3& upv) {
    if (sprites.empty()) return nullptr;
    constexpr uint32_t kMax = 16384;
    auto key = std::make_pair(-2, std::string("fx"));
    auto it = scene.skinned.find(key);
    if (it == scene.skinned.end()) {
        GpuModel gm;
        SDL_GPUBufferCreateInfo vb{};
        vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        vb.size = kMax * 4 * sizeof(GpuVertex);
        gm.vertices = SDL_CreateGPUBuffer(dev, &vb);
        SDL_GPUBufferCreateInfo ib{};
        ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        ib.size = kMax * 6 * 4;
        gm.indices = SDL_CreateGPUBuffer(dev, &ib);
        std::vector<uint32_t> idx;
        for (uint32_t q = 0; q < kMax; ++q)
            for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(q * 4 + k);
        up.buffer(gm.indices, idx.data(), uint32_t(idx.size() * 4));
        it = scene.skinned.emplace(key, gm).first;
    }
    // Runs of one shader (a batch binds one texture); the caller's order (back to front, game/fxsort.h) is kept.
    std::vector<std::pair<const std::string*, std::vector<const game::FxSprite*>>> runs;
    for (const auto& s : sprites) {
        if (runs.empty() || *runs.back().first != s.shader) runs.push_back({&s.shader, {}});
        runs.back().second.push_back(&s);
    }
    std::vector<GpuVertex> verts;
    std::vector<Batch> batches;
    for (const auto& [shaderP, list] : runs) {
        const std::string& shader = *shaderP;
        const MatInfo mi = sceneMaterial(scene, dev, up, vfs, shader);
        if ((mi.pass == Pass::Skip && mi.fxKind != 2) || mi.pass == Pass::Sky) continue;
        Batch b;
        b.pass = mi.pass == Pass::Opaque || mi.pass == Pass::AlphaTest || mi.fxKind == 2 ? Pass::Blend : mi.pass;
        b.sort = mi.sort, b.materialOrder = mi.materialOrder, b.emissive = mi.emissive, b.pointLit = mi.pointLit, b.pointBlend = mi.pointBlend, b.pointNormalTex = mi.pointNormalTex, b.pointNormalState = mi.pointNormalState; b.probeLit = mi.probeLit, b.specTex = mi.specTex, b.specState = mi.specState;
        b.texture = mi.texture;
        b.colorState = mi.colorState;
        b.lightmap = -3;
        b.fullbright = true;
        b.fxKind = mi.fxKind;
        b.fxParm[0] = mi.fxParm[0], b.fxParm[1] = mi.fxParm[1];
        b.firstIndex = uint32_t(verts.size() / 4 * 6);
        for (const auto* s : list) {
            if (verts.size() / 4 >= kMax) break;
            if (s->cylinder) {
                // 1.3 DLL 0x100401f0: d = normalize(A − B); p1 = (d.z, −d.x, d.y) minus its d part, normalised; p2 = p1 × d
                // (0x10059bd0). Ring k (k = 0..n−1, (cos, sin) turned by 2π/n each step from (1, 0)): A + (p1·sin + p2·cos)·rA with
                // texcoord (t, 1) and B + (p1·sin + p2·cos)·rB with (t, 0), t += 1/n; a closing copy of pair 0 with t = 1;
                // triangles (b, b+1, b+3), (b+3, b+2, b) per step (drawn here as the quad b, b+1, b+3, b+2). Colour = the bytes.
                const Vec3 A{s->beamA[0], s->beamA[1], s->beamA[2]}, B{s->beamB[0], s->beamB[1], s->beamB[2]};
                Vec3 d = A + B * -1.0f;
                const float dl = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                if (dl != 0.0f) d = d * (1.0f / dl);
                Vec3 p1{d.z, -d.x, d.y};
                const float pd = -(d.x * p1.x + d.z * p1.z + p1.y * d.y);
                p1 = p1 + d * pd;
                const float pl = std::sqrt(p1.x * p1.x + p1.y * p1.y + p1.z * p1.z);
                if (pl != 0.0f) p1 = p1 * (1.0f / pl);
                const Vec3 p2{p1.y * d.z - p1.z * d.y, p1.z * d.x - d.z * p1.x, d.y * p1.x - p1.y * d.x};
                const int n = std::max(1, s->segments);
                const float stepT = 1.0f / float(n), ang = stepT * 6.2831855f;
                const float C = std::cos(ang), S = std::sin(ang);
                std::vector<std::pair<Vec3, Vec3>> ring; // (A side, B side)
                std::vector<float> ts;
                float co = 1.0f, si = 0.0f, t = 0.0f;
                for (int k = 0; k < n; ++k) {
                    ring.push_back({A + p1 * (si * s->widthA) + p2 * (co * s->widthA), B + p1 * (si * s->widthB) + p2 * (co * s->widthB)});
                    ts.push_back(t);
                    t += stepT;
                    const float ns = si * C + co * S, nc = co * C - si * S;
                    si = ns, co = nc;
                }
                ring.push_back(ring[0]);
                ts.push_back(1.0f);
                for (int k = 0; k < n && verts.size() / 4 < kMax; ++k) {
                    const Vec3 q[4] = {ring[size_t(k)].first, ring[size_t(k)].second, ring[size_t(k) + 1].second, ring[size_t(k) + 1].first};
                    const float quv[4][2] = {{ts[size_t(k)], 1}, {ts[size_t(k)], 0}, {ts[size_t(k) + 1], 0}, {ts[size_t(k) + 1], 1}};
                    for (int v = 0; v < 4; ++v) {
                        GpuVertex g{};
                        g.pos[0] = q[v].x; g.pos[1] = q[v].y; g.pos[2] = q[v].z;
                        g.normal[2] = 1;
                        for (int ch = 0; ch < 4; ++ch) g.color[ch] = uint8_t(std::clamp(s->rgba[ch], 0.0f, 1.0f) * 255.0f);
                        g.uv[0] = quv[v][0];
                        g.uv[1] = quv[v][1];
                        verts.push_back(g);
                    }
                }
                continue;
            }
            const Vec3 c{s->position[0], s->position[1], s->position[2]};
            // 1.3 DLL 0x1003fb00: with L / U the view's left / up axes (view +0x18 / +0x24) and angle a: R = w(cos a · L − sin a · U),
            // V = h(cos a · U + sin a · L); corners C + R + V (u0, v0), C − R + V (u1, v0), C − R − V (u1, v1), C + R − V (u0, v1).
            // Here right = −L, so r = −R = w(cos a · right + sin a · up), u = V = h(cos a · up − sin a · right).
            const float hw = s->size, hh = s->size2 >= 0 ? s->size2 : s->size;
            const float ra = s->rotation * 0.017453292f, rc = std::cos(ra), rs = std::sin(ra);
            Vec3 r = (right * rc + upv * rs) * hw, u = (upv * rc + right * -rs) * hh;
            if (s->oriented) {
                // OrientedParticle (renderer type 7, 1.3 DLL 0x1003ffe0): from the axis row 0 d (refEntity +0x14), 0x10059bd0 gives
                // p = normalize((d.z, −d.x, d.y) − d (d · that)) and q = p × d; R = w(cos a · p − sin a · q), V = h(cos a · q + sin a · p)
                // (a = 0: R = w p, V = h q), then the particle corner builder 0x1003f560 (C + R + V (u0, v0), …). r = −R, u = V here.
                const Vec3 d{s->orientDir[0], s->orientDir[1], s->orientDir[2]};
                Vec3 pv{d.z, -d.x, d.y};
                pv = pv + d * -(d.x * pv.x + d.z * pv.z + pv.y * d.y);
                const float pl = std::sqrt(pv.x * pv.x + pv.y * pv.y + pv.z * pv.z);
                if (pl != 0) pv = pv * (1.0f / pl);
                const Vec3 qv{pv.y * d.z - pv.z * d.y, pv.z * d.x - pv.x * d.z, pv.x * d.y - pv.y * d.x};
                const Vec3 R = s->rotation == 0 ? pv * hw : (pv * rc + qv * -rs) * hw;
                u = s->rotation == 0 ? qv * hh : (qv * rc + pv * rs) * hh;
                r = R * -1.0f;
            }
            const Vec3 nr = r * -1.0f, nu = u * -1.0f;
            Vec3 corners[4] = {c + nr + nu, c + r + nu, c + r + u, c + nr + u};
            float uv[4][2] = {{s->uv[0], s->uv[3]}, {s->uv[2], s->uv[3]}, {s->uv[2], s->uv[1]}, {s->uv[0], s->uv[1]}};
            if (s->beam) { // tracer quad (0x4b7d90): B + w, B - w, A - w, A + w with uv (1,1) (1,0) (0,0) (0,1)
                const Vec3 a{s->beamA[0], s->beamA[1], s->beamA[2]}, bb{s->beamB[0], s->beamB[1], s->beamB[2]};
                const Vec3 w{s->beamPerp[0], s->beamPerp[1], s->beamPerp[2]};
                corners[0] = bb + w * s->widthB; corners[1] = bb + w * -s->widthB;
                corners[2] = a + w * -s->widthA; corners[3] = a + w * s->widthA;
                const float tuv[4][2] = {{1, 1}, {1, 0}, {0, 0}, {0, 1}};
                std::memcpy(uv, tuv, sizeof uv);
                if (s->beamTail) { // 0x100409c0: A + w (s0,t0), A - w (s1,t0), B - w (s1,t1), B + w (s0,t1)
                    corners[0] = a + w * s->widthA; corners[1] = a + w * -s->widthA;
                    corners[2] = bb + w * -s->widthB; corners[3] = bb + w * s->widthB;
                    const float t2[4][2] = {{s->uv[0], s->uv[1]}, {s->uv[2], s->uv[1]}, {s->uv[2], s->uv[3]}, {s->uv[0], s->uv[3]}};
                    std::memcpy(uv, t2, sizeof uv);
                }
            }
            for (int k = 0; k < 4; ++k) {
                GpuVertex g{};
                g.pos[0] = corners[k].x; g.pos[1] = corners[k].y; g.pos[2] = corners[k].z;
                g.normal[2] = 1;
                if (mi.fxKind == 2 && !s->beam) {
                    // Distortion reads code.tangent / code.binormal: the quad writer 0x1003f560 stores tangent = −A (minus the
                    // width vector R) and binormal = B (the height vector V) in all four vertices; here −R = r and V = u. Carried
                    // in the normal / light slots, which the distortion shader reads as tangent / binormal.
                    g.normal[0] = r.x, g.normal[1] = r.y, g.normal[2] = r.z;
                    g.light[0] = u.x, g.light[1] = u.y, g.light[2] = u.z;
                } else if (mi.fxKind == 2 && s->beamTail) {
                    // Tail / Line quad (type 8, builder 0x100409c0): the 64-byte vertex carries
                    // binormal (+0x28) = B − A and tangent (+0x34) = c, the unit vector normalize((A − cam) × (B − cam)).
                    g.normal[0] = s->beamPerp[0], g.normal[1] = s->beamPerp[1], g.normal[2] = s->beamPerp[2];
                    g.light[0] = s->beamB[0] - s->beamA[0], g.light[1] = s->beamB[1] - s->beamA[1], g.light[2] = s->beamB[2] - s->beamA[2];
                } else if (mi.fxKind == 2) {
                    g.normal[2] = 0; // tracer / cylinder geometry: no shipped distortion user (census in docs/spec/effects.md)
                }
                for (int ch = 0; ch < 4; ++ch) g.color[ch] = uint8_t(std::clamp(s->rgba[ch], 0.0f, 1.0f) * 255.0f);
                g.uv[0] = uv[k][0];
                g.uv[1] = uv[k][1];
                verts.push_back(g);
            }
        }
        b.indexCount = uint32_t(verts.size() / 4 * 6) - b.firstIndex;
        if (b.indexCount) batches.push_back(b);
    }
    if (verts.empty()) return nullptr;
    up.buffer(it->second.vertices, verts.data(), uint32_t(verts.size() * sizeof(GpuVertex)));
    it->second.batches = batches;
    return &it->second;
}
// Cloud elements (renderer type 6, 1.3 DLL 0x10041370): every cloud draws the same static 1024-quad buffer (0x10011ca0, built
// below) with the particle_cloud(_outdoor) shader, done on the CPU here: view x / y are the view right / up
// (docs/spec/effects.md "Cloud elements"). The outdoor map test of particle_cloud_outdoor drops whole flakes below.
const GpuModel* cloudModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs, const std::vector<game::FxCloud>& clouds,
                           const Vec3& right, const Vec3& upv) {
    if (clouds.empty()) return nullptr;
    constexpr uint32_t kQuads = 1024, kMaxClouds = 64;
    static std::array<std::array<float, 3>, kQuads> points = [] {
        std::array<std::array<float, 3>, kQuads> pts{};
        uint32_t holdrand = 1; // MSVC rand(): holdrand = holdrand * 214013 + 2531011, (holdrand >> 16) & 0x7fff
        auto crand = [&] { holdrand = holdrand * 214013u + 2531011u; return int((holdrand >> 16) & 0x7fff); };
        uint32_t q = 0;
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 8; ++j)
                for (int k = 0; k < 16; ++k, ++q) {
                    pts[q][0] = (float(crand()) * 3.0518509e-05f + float(i)) * 0.25f - 1.0f;
                    pts[q][1] = (float(crand()) * 3.0518509e-05f + float(j)) * 0.25f - 1.0f;
                    pts[q][2] = (float(crand()) * 3.0518509e-05f + float(k)) * 0.125f - 1.0f;
                }
        return pts;
    }();
    auto key = std::make_pair(-4, std::string("cloud"));
    auto it = scene.skinned.find(key);
    if (it == scene.skinned.end()) {
        GpuModel gm;
        SDL_GPUBufferCreateInfo vb{};
        vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        vb.size = kMaxClouds * kQuads * 4 * sizeof(GpuVertex);
        gm.vertices = SDL_CreateGPUBuffer(dev, &vb);
        SDL_GPUBufferCreateInfo ib{};
        ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        ib.size = kMaxClouds * kQuads * 6 * 4;
        gm.indices = SDL_CreateGPUBuffer(dev, &ib);
        std::vector<uint32_t> idx;
        for (uint32_t qd = 0; qd < kMaxClouds * kQuads; ++qd)
            for (uint32_t k : {0u, 1u, 2u, 2u, 1u, 3u}) idx.push_back(qd * 4 + k);
        up.buffer(gm.indices, idx.data(), uint32_t(idx.size() * 4));
        it = scene.skinned.emplace(key, gm).first;
    }
    std::map<std::string, std::vector<const game::FxCloud*>> byShader;
    for (const auto& c : clouds) byShader[c.shader].push_back(&c);
    std::vector<GpuVertex> verts;
    std::vector<Batch> batches;
    size_t drawn = 0, coveredFlakes = 0;
    for (const auto& [shader, list] : byShader) {
        const MatInfo mi = sceneMaterial(scene, dev, up, vfs, shader);
        if (mi.pass == Pass::Skip || mi.pass == Pass::Sky) continue;
        // technique set particle_cloud_outdoor -> particle_cloud_outdoor.hlsl (OUTDOOR 1); read once per shader
        auto [outdoorIt, firstUse] = scene.cloudOutdoor.try_emplace(shader, false);
        if (firstUse)
            if (const auto md = vfs.read("materials/" + shader)) {
                try { outdoorIt->second = assets::parseMaterial(*md).techniqueSet == "particle_cloud_outdoor"; } catch (...) {}
            }
        const bool outdoorTest = outdoorIt->second;
        const bool useOutdoor = outdoorTest && scene.outdoor.valid() && !std::getenv("IW2_NO_OUTDOOR");
        Batch b;
        b.pass = mi.pass == Pass::Opaque || mi.pass == Pass::AlphaTest ? Pass::Blend : mi.pass;
        b.sort = mi.sort, b.materialOrder = mi.materialOrder, b.emissive = mi.emissive, b.pointLit = mi.pointLit, b.pointBlend = mi.pointBlend, b.pointNormalTex = mi.pointNormalTex, b.pointNormalState = mi.pointNormalState; b.probeLit = mi.probeLit, b.specTex = mi.specTex, b.specState = mi.specState;
        b.texture = mi.texture;
        b.colorState = mi.colorState;
        b.lightmap = -3;
        b.fullbright = true;
        b.firstIndex = uint32_t(verts.size() / 4 * 6);
        for (const game::FxCloud* c : list) {
            if (drawn >= kMaxClouds) break;
            ++drawn;
            // particleCloudMatrix (0x10041230): (width, 0, 0, height) when width == height or A ~ B (each squared component
            // difference <= 1e-6, 0x1003f260); else d = normalize(B - A) * height in view space (0x100410e0) and 0x10041180:
            // if d.x < 0.001 and d.y < 0.001 (signed compares, 0x1019be64) again (width, 0, 0, height), otherwise
            // m = (d.y, -d.x, d.x, d.y) with m.xy scaled to length width and m.zw scaled by the same factor when |d.xy| < width.
            const Vec3 A{c->origin[0], c->origin[1], c->origin[2]}, B{c->prev[0], c->prev[1], c->prev[2]};
            float m[4] = {c->width, 0, 0, c->height};
            const Vec3 dAB = B + A * -1.0f;
            const bool same = dAB.x * dAB.x <= 1.0000001e-06f && dAB.y * dAB.y <= 1.0000001e-06f && dAB.z * dAB.z <= 1.0000001e-06f;
            if (c->width != c->height && !same) {
                const float l = std::sqrt(dAB.x * dAB.x + dAB.y * dAB.y + dAB.z * dAB.z);
                const Vec3 d = dAB * (c->height / l);
                const float vx = d.x * right.x + d.y * right.y + d.z * right.z, vy = d.x * upv.x + d.y * upv.y + d.z * upv.z;
                if (!(vx < 0.001f) || !(vy < 0.001f)) {
                    m[0] = vy, m[1] = -vx, m[2] = vx, m[3] = vy;
                    const float len = std::sqrt(m[0] * m[0] + m[1] * m[1]);
                    const float f = 1.0f / len * c->width;
                    m[0] *= f, m[1] *= f;
                    if (len < c->width) m[2] *= f, m[3] *= f;
                }
            }
            const Vec3 ax0 = Vec3{c->axis[0][0], c->axis[0][1], c->axis[0][2]} * c->size;
            const Vec3 ax1 = Vec3{c->axis[1][0], c->axis[1][1], c->axis[1][2]} * c->size;
            const Vec3 ax2 = Vec3{c->axis[2][0], c->axis[2][1], c->axis[2][2]} * c->size;
            static const float tc[4][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
            Vec3 off[4];
            for (int k = 0; k < 4; ++k) {
                const float su = tc[k][0] - 0.5f, sv = tc[k][1] - 0.5f;
                off[k] = right * (su * m[0] + sv * m[2]) + upv * (su * m[1] + sv * m[3]);
            }
            for (const auto& pt : points) {
                const Vec3 ctr = A + ax0 * pt[0] + ax1 * pt[1] + ax2 * pt[2];
                // The outdoor map coordinate comes from the point alone (all four vertices share it), so a covered flake has
                // alpha 0 over its whole quad: it is left out.
                if (useOutdoor && scene.outdoor.covered({ctr.x, ctr.y, ctr.z})) { ++coveredFlakes; continue; }
                for (int k = 0; k < 4; ++k) {
                    GpuVertex g{};
                    const Vec3 w = ctr + off[k];
                    g.pos[0] = w.x; g.pos[1] = w.y; g.pos[2] = w.z;
                    g.normal[2] = 1;
                    for (int ch = 0; ch < 4; ++ch) g.color[ch] = c->rgba[ch];
                    g.uv[0] = tc[k][0];
                    g.uv[1] = tc[k][1];
                    verts.push_back(g);
                }
            }
        }
        b.indexCount = uint32_t(verts.size() / 4 * 6) - b.firstIndex;
        if (b.indexCount) batches.push_back(b);
    }
    if (std::getenv("IW2_FX_DEBUG")) std::cerr << "fx clouds " << drawn << " flakes drawn " << verts.size() / 4 << " covered " << coveredFlakes << "\n";
    if (verts.empty()) return nullptr;
    up.buffer(it->second.vertices, verts.data(), uint32_t(verts.size() * sizeof(GpuVertex)));
    it->second.batches = batches;
    return &it->second;
}
// Impact marks (game/marks.h) into a per-frame model: one batch per (material, lightmap), drawn in the blend pass
// with the lightmap of the surface each fragment came from (mark +0x20, the surface's lightmap, FUN_10002a00).
// The renderer's mark entry (refexport slot 0x68, 0x10024320) only copies the vertices into a type-1 draw record under the mark's
// material, so depth offset and culling are the material's own state, as for any batch.
const GpuModel* marksModel(Scene& scene, SDL_GPUDevice* dev, Uploader& up, const fs::Vfs& vfs) {
    const auto& marks = scene.marks.marks();
    if (marks.empty()) return nullptr;
    constexpr uint32_t kMaxVerts = 1024 * 9, kMaxIdx = 1024 * 7 * 3;
    auto key = std::make_pair(-3, std::string("marks"));
    auto it = scene.skinned.find(key);
    if (it == scene.skinned.end()) {
        GpuModel gm;
        SDL_GPUBufferCreateInfo vb{};
        vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        vb.size = kMaxVerts * sizeof(GpuVertex);
        gm.vertices = SDL_CreateGPUBuffer(dev, &vb);
        SDL_GPUBufferCreateInfo ib{};
        ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
        ib.size = kMaxIdx * 4;
        gm.indices = SDL_CreateGPUBuffer(dev, &ib);
        it = scene.skinned.emplace(key, gm).first;
    }
    std::map<std::pair<std::string, int>, std::vector<const game::Mark*>> groups;
    for (const auto& m : marks) groups[{m.material, m.lightmap}].push_back(&m);
    std::vector<GpuVertex> verts;
    std::vector<uint32_t> idx;
    std::vector<Batch> batches;
    for (const auto& [k, list] : groups) {
        const MatInfo mi = sceneMaterial(scene, dev, up, vfs, k.first);
        if (mi.pass == Pass::Skip || mi.pass == Pass::Sky) continue;
        Batch b;
        b.pass = mi.pass == Pass::Additive ? Pass::Additive : Pass::Blend;
        b.sort = mi.sort, b.materialOrder = mi.materialOrder, b.emissive = mi.emissive, b.pointLit = mi.pointLit, b.pointBlend = mi.pointBlend, b.pointNormalTex = mi.pointNormalTex, b.pointNormalState = mi.pointNormalState; b.probeLit = mi.probeLit, b.specTex = mi.specTex, b.specState = mi.specState;
        b.texture = mi.texture;
        b.colorState = mi.colorState;
        b.lightmap = k.second < int(scene.lightmaps.size()) ? k.second : -3;
        b.polygonOffset = mi.polygonOffset;
        b.firstIndex = uint32_t(idx.size());
        for (const game::Mark* m : list) {
            if (verts.size() + m->vertices.size() > kMaxVerts) break;
            const uint32_t base = uint32_t(verts.size());
            for (const auto& mv : m->vertices) {
                GpuVertex g{};
                std::memcpy(g.pos, mv.position.data(), 12);
                std::memcpy(g.normal, mv.normal.data(), 12);
                std::memcpy(g.color, mv.rgba.data(), 4);
                g.uv[0] = mv.uv[0];
                g.uv[1] = mv.uv[1];
                g.lmUv[0] = mv.lightmapUv[0];
                g.lmUv[1] = mv.lightmapUv[1];
                verts.push_back(g);
            }
            for (uint32_t t = 1; t + 1 < m->vertices.size(); ++t)
                for (uint32_t v : {base, base + t, base + t + 1}) idx.push_back(v);
        }
        b.indexCount = uint32_t(idx.size()) - b.firstIndex;
        if (b.indexCount) batches.push_back(b);
    }
    if (verts.empty() || idx.empty()) return nullptr;
    up.buffer(it->second.vertices, verts.data(), uint32_t(verts.size() * sizeof(GpuVertex)));
    up.buffer(it->second.indices, idx.data(), uint32_t(idx.size() * 4));
    it->second.batches = batches;
    return &it->second;
}

// Bone transforms by lower-case name, accumulated over a body and its attachments.
using BoneMap = std::unordered_map<std::string, std::pair<std::array<float, 3>, assets::Quat>>;

std::string lowerName(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Sun colour from the worldspawn keys (gfx DLL derive step 0x10004e00, 0x10004ef6..0x10004f2b): (sunlight − ambient) · (1 −
// diffuseFraction) · suncolor with suncolor normalised so its largest component is 1 (0x1005e300). Absent keys: ambient 0,
// diffuseFraction 0.5 (r_lightTweakDiffuseFraction), sunlight 1. TODO(spec): [constant upload not traced] that this RGB is exactly the shader's lightColor0.
Vec3 worldSunColor(const Vec3& suncolor, float sunlight, float ambient, float diffuseFraction) {
    const float mx = std::max({suncolor.x, suncolor.y, suncolor.z});
    const float k = mx > 0 ? 1.0f / mx : 1.0f;
    return suncolor * (k * (sunlight - ambient) * (1.0f - diffuseFraction));
}

void addBones(BoneMap& map, const Scene::CpuModel& cm, const assets::XPose& pose) {
    if (map.empty()) map.reserve(256);
    for (size_t i = 0; i < cm.boneKeys.size(); ++i) map.emplace(cm.boneKeys[i], std::make_pair(pose.position[i], pose.rotation[i]));
}

// Poses an attached model. All models on an entity share one skeleton: bones whose names already exist (on the
// body or an earlier attachment) follow them; a tag places the model's root bone at that bone (inferred rules).
assets::XPose attachmentPose(const BoneMap& bones, const Scene::CpuModel& cm, const std::string& tag,
                             const assets::XPose* animated) {
    const assets::XModelParts& att = cm.parts;
    assets::XPose pose = assets::bindPose(att);
    const auto tagIt = tag.empty() ? bones.end() : bones.find(lowerName(tag));
    for (size_t i = 0; i < att.bones.size(); ++i) {
        const auto it = tag.empty() ? bones.find(cm.boneKeys[i]) : bones.end();
        if (it != bones.end()) {
            pose.position[i] = it->second.first;
            pose.rotation[i] = it->second.second;
        } else if (att.bones[i].parent < 0 && tagIt != bones.end()) {
            pose.position[i] = tagIt->second.first;
            pose.rotation[i] = tagIt->second.second;
        } else if (att.bones[i].parent >= 0) {
            const size_t p = size_t(att.bones[i].parent);
            assets::Quat lr = att.bones[i].localRotation;
            auto lo = att.bones[i].localOffset;
            if (animated) { // local transform of the animated pose relative to its parent
                const auto& pr = animated->rotation[p];
                const assets::Quat inv{-pr.x, -pr.y, -pr.z, pr.w};
                lr = assets::multiply(inv, animated->rotation[i]);
                lo = assets::rotate(inv, {animated->position[i][0] - animated->position[p][0], animated->position[i][1] - animated->position[p][1],
                                          animated->position[i][2] - animated->position[p][2]});
            }
            pose.rotation[i] = assets::multiply(pose.rotation[p], lr);
            const auto o = assets::rotate(pose.rotation[p], lo);
            pose.position[i] = {pose.position[p][0] + o[0], pose.position[p][1] + o[1], pose.position[p][2] + o[2]};
        }
    }
    return pose;
}

// Cached view-model animations (xanim/<name>); nullptr when missing.
const assets::XAnim* viewAnim(const fs::Vfs& vfs, const std::string& name) {
    static std::map<std::string, std::optional<assets::XAnim>> cache;
    auto [it, inserted] = cache.try_emplace(lowerName(name));
    if (inserted) {
        try {
            if (const auto d = vfs.read("xanim/" + lowerName(name))) it->second = assets::parseXAnim(*d);
        } catch (const std::exception& e) {
            std::cerr << "warning: xanim " << name << ": " << e.what() << "\n";
        }
    }
    return it->second ? &*it->second : nullptr;
}

// Releases a scene's GPU resources (used when the level changes).
void releaseScene(SDL_GPUDevice* dev, Scene& scene) {
    scene.rebakeJob.reset(); // joins a re-bake still running (it reads the scene's textures)
    auto buf = [&](SDL_GPUBuffer* b) { if (b) SDL_ReleaseGPUBuffer(dev, b); };
    auto tex = [&](SDL_GPUTexture* t) { if (t) SDL_ReleaseGPUTexture(dev, t); };
    buf(scene.vertices);
    buf(scene.indices);
    buf(scene.tbn);
    tex(scene.specularity);
    tex(scene.lmWeightTex);
    for (size_t i = 1; i < scene.textures.size(); ++i) tex(scene.textures[i]); // [0] is the shared white texture
    for (auto& lm : scene.lightmaps) { tex(lm.coeffs); tex(lm.sun); }
    tex(scene.sky);
    for (auto& [name, m] : scene.models)
        if (m) { buf(m->vertices); buf(m->indices); }
    for (auto& [key, m] : scene.skinned) {
        if (!m.arenaVertices) buf(m.vertices);
        buf(m.indices);
    }
    buf(scene.skinArena);
    buf(scene.smodelLightBuf);
    scene = Scene{};
}

// "$specularity" (gfx DLL 0x1000fd60 -> generator 0x10029710, shift argument 0): 32 columns x 256 rows of L8, stored at
// y * 32 + x. Column x has t = clamp(x / 30, 0, 1) and exponent P = ln 0.1 / ln cos((180 - 175 t) / 4 degrees), i.e. cos^P
// reaches 0.1 at that angle (column 31: P = 30). Row y is N.H = y / 255 and the byte is round(255 * (y / 255)^P).
// U = specularMap.a (the power), V = N.H, sampled with linear filtering and clamped (sampler state 0x32 at 0x10038e0a).
// r_specularColorScale (gfx DLL dvar 0x101ce638, default 1, range 0.01..100): lightSpecular0 = lightColor0 * scale. IW2_SPEC_SCALE sets it.
float specColorScaleDvar() {
    static const float v = [] {
        const char* e = std::getenv("IW2_SPEC_SCALE");
        return e ? std::clamp(float(std::atof(e)), 0.01f, 100.0f) : 1.0f;
    }();
    return v;
}

// r_cosinePowerMapShift (dvar 0x101ce680, default 0, range -1..1): 0x10034000 passes it as arg 1 of 0x1000d3a0 -> 0x10029710, which adds it
// to x / 30 before the 0..1 clamp (FILD x; FMUL 1/30; FADD shift at 0x10029741). IW2_COS_SHIFT sets it.
float cosinePowerShiftDvar() {
    static const float v = [] {
        const char* e = std::getenv("IW2_COS_SHIFT");
        return e ? std::clamp(float(std::atof(e)), -1.0f, 1.0f) : 0.0f;
    }();
    return v;
}

// "$lightmapweights" (gfx 0x1000ff10 -> basis 0x1000fdf0): 32 x 32 A8R8G8B8. Texel (row i, column j) holds the weights of the direction
// v = (2(j+.5)/32 - 1, 2(i+.5)/32 - 1, sqrt(1 - x^2 - y^2)) (outside the unit disc: x, y normalised, z = 0); w0 = clamp(1 - acos(z) / acos(1/sqrt 3)),
// azimuth a = atan2(y, x) * 3 / 2pi - 0.75 wrapped into [0, 3): a < 1: w1 = 1 - a, w2 = a; a < 2: w2 = 2 - a, w3 = a - 1; else w1 = a - 2, w3 = 3 - a;
// w1..w3 are scaled by 1 - w0. Bytes are B,G,R,A = w0,w1,w2,w3, so the sampled rgba is (w2, w1, w0, w3) and a flat normal gives (0, 0, 1, 0).
// Rounded as the DLL does: byte = (int)(w * 255 + 2^-30) (0x1019be00).
std::vector<uint8_t> lightmapWeightsTable() {
    std::vector<uint8_t> t(32 * 32 * 4);
    for (int i = 0; i < 32; ++i)
        for (int j = 0; j < 32; ++j) {
            float x = (float(j) + 0.5f) / 32.0f * 2.0f - 1.0f, y = (float(i) + 0.5f) / 32.0f * 2.0f - 1.0f;
            float z2 = 1.0f - (x * x + y * y);
            if (!(z2 > 0.0f)) {
                const float len = std::sqrt(x * x + y * y);
                if (len != 0.0f) { x /= len; y /= len; }
                z2 = 0.0f;
            }
            const float z = std::sqrt(z2);
            float a = std::atan2(y, x) * 0.47746482f - 0.75f;
            if (a < 0.0f) a += 3.0f;
            else if (a > 3.0f) a -= 3.0f;
            float w[4];
            if (a < 1.0f) { w[3] = 0; w[1] = 1.0f - a; w[2] = a; }
            else if (a < 2.0f) { a -= 1.0f; w[1] = 0; w[2] = 1.0f - a; w[3] = a; }
            else { a -= 2.0f; w[2] = 0; w[1] = a; w[3] = 1.0f - a; }
            w[0] = std::clamp(1.0f - std::acos(z) * 1.0467734f, 0.0f, 1.0f);
            for (int k = 1; k < 4; ++k) w[k] *= 1.0f - w[0];
            uint8_t* px = &t[(size_t(i) * 32 + size_t(j)) * 4];
            px[0] = uint8_t(int(w[2] * 255.0f + 9.313225746154785e-10f)); // R = w2
            px[1] = uint8_t(int(w[1] * 255.0f + 9.313225746154785e-10f)); // G = w1
            px[2] = uint8_t(int(w[0] * 255.0f + 9.313225746154785e-10f)); // B = w0
            px[3] = uint8_t(int(w[3] * 255.0f + 9.313225746154785e-10f)); // A = w3
        }
    return t;
}

std::vector<uint8_t> specularityTable(float shift) {
    std::vector<uint8_t> t(32 * 256);
    for (int x = 0; x < 32; ++x) {
        double P = 30.0;
        if (x != 31) {
            const double u = std::clamp(double(float(x) * 0.033333335f + shift), 0.0, 1.0);
            P = std::log(0.1) / std::log(std::cos((180.0 - 175.0 * u) * 0.004363323251406352));
        }
        for (int y = 0; y < 256; ++y) {
            const float v = float(std::pow(double(float(y) * 0.003921569f), P) * 255.0);
            t[size_t(y) * 32 + size_t(x)] = uint8_t(std::lrint(double(v) + 9.313225746154785e-10)); // + 2^-30 (0x1019be00)
        }
    }
    return t;
}

// Lighting re-bake (docs/render-rebake.md, docs/debug-flags.md). Set before each level load: r_enhanced with r_enhRebake 1; async: in a window
// the bake runs on a thread and the level starts with the shipped lightmaps (a single shot waits for it).
bool gRebakeWanted = false, gRebakeAsync = false;

// Everything the bake needs, copied so that it can run on a thread while the scene goes on.
struct RebakeInput {
    SDL_GPUDevice* dev = nullptr;
    game::rebake::TraceScene scene;
    game::rebake::Config cfg;
    std::vector<std::vector<game::rebake::LmTriangle>> tris;
    std::shared_ptr<std::vector<uint8_t>> lightmapLump; // the shipped lightmaps (the bake's reference and fill)
    size_t lightmapCount = 0;
    float sun[3] = {0, 0, 1}, sunCol[3] = {1, 1, 1};
    std::vector<std::array<float, 3>> gridPoints;
    std::vector<std::array<float, 24>> gridShipped;
    std::string path;      // the cache file ("" : none)
    std::string mapName;
    bool verify = false;
    bool saveToCache = true;
};

// The bake itself: nullopt and a message if the tracer or the bake failed. Writes the cache file. Safe on a thread.
static std::optional<game::rebake::BakeResult> runRebake(RebakeInput& in, std::string& message) {
    namespace rb = game::rebake;
    const auto t0 = std::chrono::steady_clock::now();
    std::string error;
    auto tracer = rebake::makeTracer(in.dev, in.scene, in.cfg, error);
    if (!tracer) {
        message = "rebake: " + error + "; shipped lightmaps\n";
        return std::nullopt;
    }
    if (in.verify) { // the Metal kernels against the CPU reference on a few texels (slow; the CPU tracer has no textures: use IW2_REBAKE_ALPHA=0)
        std::ostringstream o;
        for (size_t li = 0; li < in.tris.size(); ++li) {
            if (in.tris[li].empty()) continue;
            const rb::TexelSet tset = rb::rasterizeTexels(rb::kCoeffRes, in.tris[li]);
            std::vector<rb::TexelPoint> pts;
            for (size_t i = 0; i < tset.texels.size() && pts.size() < 12; i += 1237) {
                const rb::Texel& t = tset.texels[i];
                if (t.state != rb::TexelState::Inside) continue;
                rb::TexelPoint p;
                std::memcpy(p.pos, t.pos, 12), std::memcpy(p.n, t.n, 12), std::memcpy(p.t, t.t, 12), std::memcpy(p.b, t.b, 12);
                pts.push_back(p);
            }
            if (pts.size() < 4) continue;
            auto cpu = rb::makeCpuTracer(in.scene, in.cfg);
            std::vector<float> gs, cs, gk, ck, gl, cl, hg, hc;
            tracer->sun(pts, in.sun, gs), cpu->sun(pts, in.sun, cs), tracer->sky(pts, gk), cpu->sky(pts, ck), tracer->lamps(pts, gl), cpu->lamps(pts, cl);
            tracer->gridSky(pts, hg), cpu->gridSky(pts, hc);
            float ds = 0, dk = 0, dl = 0, dg = 0, ml = 0;
            for (size_t i = 0; i < pts.size(); ++i) ds = std::max(ds, std::fabs(gs[i] - cs[i]));
            for (size_t i = 0; i < gk.size(); ++i) dk = std::max(dk, std::fabs(gk[i] - ck[i]));
            for (size_t i = 0; i < gl.size(); ++i) dl = std::max(dl, std::fabs(gl[i] - cl[i])), ml = std::max(ml, cl[i]);
            for (size_t i = 0; i < hg.size(); ++i) dg = std::max(dg, std::fabs(hg[i] - hc[i]));
            o << "rebake verify: lightmap " << li << ", " << pts.size() << " texels, largest difference Metal vs CPU: sun " << ds << ", sky " << dk << ", lamps " << dl
              << " (largest lamp value " << ml << "), grid sky " << dg << "\n";
            break;
        }
        message += o.str();
    }
    const auto lump = std::span<const uint8_t>(*in.lightmapLump);
    std::vector<assets::LightmapParts> parts;
    std::vector<rb::ShippedLightmap> shipped;
    for (size_t i = 0; i < in.lightmapCount; ++i) {
        parts.push_back(assets::splitLightmap(lump.subspan(i * assets::D3dBsp::kLightmapBytes, assets::D3dBsp::kLightmapBytes)));
        rb::ShippedLightmap sl;
        sl.coeff[0] = parts.back().coeffR.data(), sl.coeff[1] = parts.back().coeffG.data(), sl.coeff[2] = parts.back().coeffB.data();
        sl.sun = parts.back().sun.data();
        shipped.push_back(sl);
    }
    auto result = rb::bakeMap(*tracer, in.tris, shipped, in.sun, in.sunCol, in.scene.lamps, in.cfg);
    if (!result) {
        message += "rebake: the bake failed; shipped lightmaps\n";
        return std::nullopt;
    }
    if (!in.gridPoints.empty() && !rb::bakeGrid(*tracer, *result, in.gridPoints, in.gridShipped, in.cfg)) message += "rebake: the light grid could not be baked; shipped grid\n";
    result->stats.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!in.path.empty() && in.saveToCache && !rb::saveCache(in.path, *result)) message += "rebake: the cache file could not be written\n";
    return result;
}

// Puts a finished bake into the scene (main thread): the lightmap textures, the light grid and the static-model lighting block.
static void installRebake(SDL_GPUDevice* dev, Scene& scene, game::rebake::BakeResult& result, const std::string& mapName, bool fromCache, const std::string& message,
                          const char* residualDir) {
    namespace rb = game::rebake;
    std::cout << message;
    const rb::Stats& st = result.stats;
    std::cout << "rebake: " << mapName << (fromCache ? " (cache)" : "") << ": " << st.bakedLightmaps << "/" << st.lightmaps << " lightmaps, " << st.coeffTexels
              << " coefficient texels, " << st.sunTexels << " sun texels, " << st.sharedTexels << " shared (shipped kept); sun IoU facing " << st.sunFacing.iou()
              << " all " << st.sunAll.iou() << " (shipped-only " << st.sunFacing.onlyA << ", baked-only " << st.sunFacing.onlyB << " of " << st.sunFacing.either
              << "); c1..3/c0 shipped " << st.shippedDirRatio[0] << " " << st.shippedDirRatio[1] << " " << st.shippedDirRatio[2] << " baked " << st.bakedDirRatio[0] << " "
              << st.bakedDirRatio[1] << " " << st.bakedDirRatio[2] << "; sky gain " << st.gain[0] << " " << st.gain[1] << " " << st.gain[2] << " on " << st.fitTexels
              << " texels, lamp gain " << st.lampGain << " on " << st.lampFitTexels << ", bounce gain " << st.bounceGain << ", last correction " << st.correction[0] << " "
              << st.correction[1] << " " << st.correction[2] << "; luminance ratio fit " << st.lumRatioFit << " all " << st.lumRatioAll << " (sky and lamps only "
              << st.lumRatioNoBounce << "), colour error " << st.chromaErr << ", by class sky-lit " << st.classRatio[0] << " (" << st.classTexels[0] << ") lamp-lit "
              << st.classRatio[1] << " (" << st.classTexels[1] << ") other " << st.classRatio[2] << " (" << st.classTexels[2] << "), within 25 % " << st.within25 << "; "
              << st.seconds << " s\n";
    if (st.gridPoints)
        std::cout << "rebake: light grid " << st.gridPoints << " points (mean shipped " << st.gridShippedMean << ", mean sky visibility " << st.gridSkyMean << ", open-air points " << st.gridOpenShare << " with ratio " << st.gridOpenRatio << "): ratio " << st.gridRatioBefore << " (within 25 % " << st.gridWithin25Before << ") with the lightmaps' gains, "
                  << st.gridRatio << " (within 25 % " << st.gridWithin25 << ") after a correction of " << st.gridCorrection[0] << " " << st.gridCorrection[1] << " "
                  << st.gridCorrection[2] << "\n";
    if (residualDir && *residualDir) { // IW2_REBAKE_RESIDUAL=<dir>: the re-baked / shipped light as a colour (blue darker, white equal, red brighter, black not traced)
        std::error_code ec;
        std::filesystem::create_directories(std::string(residualDir) + "/" + mapName, ec);
        for (size_t i = 0; i < result.lightmaps.size(); ++i) {
            const rb::LightmapResult& r = result.lightmaps[i];
            if (r.ratio.empty()) continue;
            char nm[64];
            std::snprintf(nm, sizeof nm, "/lm%02zu_ratio.ppm", i);
            std::ofstream f(std::string(residualDir) + "/" + mapName + nm, std::ios::binary | std::ios::trunc);
            f << "P6\n512 512\n255\n";
            f.write(reinterpret_cast<const char*>(r.ratio.data()), std::streamsize(r.ratio.size()));
        }
        std::cout << "rebake: residual images written to " << residualDir << "/" << mapName << "\n";
    }
    // The textures: RGBA16F coefficients in the sampled channel order (the shader's dot products stay as they are) and the sun mask at 1024^2.
    Uploader up(dev);
    for (size_t i = 0; i < scene.lightmaps.size() && i < result.lightmaps.size(); ++i) {
        const rb::LightmapResult& r = result.lightmaps[i];
        if (!r.baked) continue;
        const size_t layer = size_t(rb::kCoeffRes) * size_t(rb::kCoeffRes) * 8;
        SDL_GPUTexture* c = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, 512, 512, 1, 3, SDL_GPU_TEXTURETYPE_2D_ARRAY);
        SDL_GPUTexture* sn = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, 1024, 1024, 1);
        for (uint32_t l = 0; l < 3; ++l) up.texture(c, 0, l, 512, 512, reinterpret_cast<const uint8_t*>(r.coeffs.data()) + l * layer, uint32_t(layer));
        up.texture(sn, 0, 0, 1024, 1024, r.sun.data(), uint32_t(r.sun.size()));
        up.flush();
        SDL_ReleaseGPUTexture(dev, scene.lightmaps[i].coeffs);
        SDL_ReleaseGPUTexture(dev, scene.lightmaps[i].sun);
        scene.lightmaps[i].coeffs = c, scene.lightmaps[i].sun = sn;
    }
    // The light grid: models and entities sample the re-baked points from now on; the static models' lighting block is made again from it.
    // (The light baked into the vertices of the static models that do not use the block stays as loaded: it follows at the next load, from the cache.)
    if (scene.grid && !result.grid.empty() && scene.grid->setEntryCoefficients(result.grid)) {
        ++scene.gridEpoch;
        if (scene.smodelLightBuf && scene.smodelSrc.size() * 28 == scene.smodelLight.size()) {
            for (size_t i = 0; i < scene.smodelSrc.size(); ++i) {
                const Scene::SmodelLightSrc& src = scene.smodelSrc[i];
                assets::LightGridCoeffs cc;
                float sc = 1.0f;
                if (!scene.grid->sample({src.centre[0], src.centre[1], src.centre[2]}, cc, sc)) continue;
                assets::LightGrid::smodelLighting(cc, sc, src.direct, src.indirect);
                float* o = &scene.smodelLight[i * 28];
                for (int ch = 0; ch < 3; ++ch)
                    for (int h = 0; h < 2; ++h)
                        for (int k = 0; k < 4; ++k) *o++ = cc[size_t(ch)][size_t(h * 4 + k)];
                *o++ = sc;
            }
            Uploader sup(dev);
            sup.buffer(scene.smodelLightBuf, scene.smodelLight.data(), uint32_t(scene.smodelLight.size() * sizeof(float)));
        }
    }
}

// Installs a finished background bake (or, with `wait`, waits for it). Called every frame.
void pollRebake(SDL_GPUDevice* dev, Scene& scene, bool wait) {
    if (!scene.rebakeJob) return;
    if (!scene.rebakeJob->done.load() && !wait) return;
    std::shared_ptr<RebakeJob> job = std::move(scene.rebakeJob);
    if (job->worker.joinable()) job->worker.join();
    if (job->result) installRebake(dev, scene, *job->result, "(background)", false, job->message, nullptr);
    else std::cout << job->message;
}

// Writes the texel images of IW2_REBAKE_DUMP (stage 1), and with r_enhRebake replaces the lightmap textures and the light grid by our own bake (from the
// cache when there is one, else on a thread when `gRebakeAsync`). Anything that goes wrong leaves the shipped data in place.
static void applyRebake(SDL_GPUDevice* dev, Scene& scene, const assets::D3dBsp& bsp, std::span<const uint8_t> mapBytes, const std::vector<GpuVertex>& verts,
                        const std::string& mapName) {
    namespace rb = game::rebake;
    const char* dump = std::getenv("IW2_REBAKE_DUMP");
    if ((!dump || !*dump) && !gRebakeWanted) return;
    auto tris = rb::collectLightmapTriangles(bsp);
    if (dump && *dump) {
        const size_t n = rb::exportTexelImages(std::string(dump) + "/" + mapName, tris, rb::kCoeffRes);
        std::cout << "rebake: " << n << " lightmaps' texel images written to " << dump << "/" << mapName << "\n";
    }
    if (!gRebakeWanted) return;
    if (!rebake::available(dev)) {
        std::cout << "rebake: not available (needs the patched SDL and Metal ray tracing); shipped lightmaps\n";
        return;
    }
    rb::Config cfg;
    if (const char* e = std::getenv("IW2_REBAKE_SUN_CONE")) cfg.sunConeDegrees = std::max(0.0f, float(std::atof(e)));
    if (const char* e = std::getenv("IW2_REBAKE_SKY_RAYS")) cfg.skyRays = std::clamp(std::atoi(e), 1, 4096);
    if (const char* e = std::getenv("IW2_REBAKE_SUN_RAYS")) cfg.sunRays = std::clamp(std::atoi(e), 1, 4096);
    if (const char* e = std::getenv("IW2_REBAKE_BOUNCES")) cfg.bounces = std::clamp(std::atoi(e), 0, 8);
    if (const char* e = std::getenv("IW2_REBAKE_BOUNCE_RAYS")) cfg.bounceRays = std::clamp(std::atoi(e), 1, 4096);
    if (const char* e = std::getenv("IW2_REBAKE_ALBEDO_GAMMA")) cfg.albedoGamma = std::clamp(float(std::atof(e)), 0.2f, 5.0f);
    if (const char* e = std::getenv("IW2_REBAKE_ALBEDO_SAT")) cfg.albedoSat = std::clamp(float(std::atof(e)), 0.0f, 1.0f);
    if (const char* e = std::getenv("IW2_REBAKE_BOUNCE_GAIN_SCALAR")) cfg.bounceGainPerChannel = std::atoi(e) == 0;
    if (const char* e = std::getenv("IW2_REBAKE_LIGHTMAP_GAIN")) cfg.lightmapGain = std::atoi(e) != 0;
    // IW2_REBAKE_ALPHA: 0 the alpha-tested surfaces do not cast, 1 (default) they cast where their alpha test passes, 2 they cast as solid.
    const int alphaMode = std::getenv("IW2_REBAKE_ALPHA") ? std::clamp(std::atoi(std::getenv("IW2_REBAKE_ALPHA")), 0, 2) : 1;
    const bool models = !std::getenv("IW2_REBAKE_CASTERS") || std::atoi(std::getenv("IW2_REBAKE_CASTERS")) != 0;
    const bool gridBake = !std::getenv("IW2_REBAKE_NO_GRID") && scene.grid && !scene.grid->empty();
    const char* residualDir = std::getenv("IW2_REBAKE_RESIDUAL");
    cfg.residualView = residualDir && *residualDir;
    cfg.alphaCasters = alphaMode != 0;
    const float sun[3] = {scene.sunDirection.x, scene.sunDirection.y, scene.sunDirection.z};
    const float sunCol[3] = {scene.sunColor.x, scene.sunColor.y, scene.sunColor.z};
    const std::string settings = rb::settingsString(cfg, sun, scene.mapLights,
                                                    "alphamode" + std::to_string(alphaMode) + (models ? " models" : " nomodels") + (gridBake ? " grid" : " nogrid") +
                                                        " lmgain" + std::to_string(cfg.lightmapGain) + " gbch" + std::to_string(cfg.bounceGainPerChannel) + " albedo" +
                                                        std::to_string(cfg.albedoGamma) + "," + std::to_string(cfg.albedoSat) + " suncol" + std::to_string(sunCol[0]) + "," +
                                                        std::to_string(sunCol[1]) + "," + std::to_string(sunCol[2]));
    const std::string dir = rb::cacheDir();
    const std::string path = dir.empty() ? std::string() : dir + "/" + mapName + "-" + rb::cacheKey(rb::fnv1a64(mapBytes.data(), mapBytes.size()), settings) + ".bin";
    if (!path.empty() && !std::getenv("IW2_REBAKE_NOCACHE") && !cfg.residualView) { // the residual view is never cached (nor read from the cache)
        std::optional<rb::BakeResult> cached = rb::loadCache(path);
        if (cached && cached->lightmaps.size() == scene.lightmaps.size() && (!gridBake || cached->grid.size() == scene.grid->entryCount())) {
            installRebake(dev, scene, *cached, mapName, true, "", nullptr);
            return;
        }
    }
    // The scene the rays see: the opaque triangles of the world and its static models in one group, then each alpha-tested batch as a group
    // of its own (tested per ray candidate against its colour map's alpha, or solid with IW2_REBAKE_ALPHA=2). Glass and water do not cast.
    // IW2_REBAKE_CASTERS=0 leaves the static models out (their vertices follow the BSP's).
    auto in = std::make_shared<RebakeInput>();
    rb::TraceScene& ts = in->scene;
    ts.positions.reserve(verts.size() * 3);
    ts.vertexUv.reserve(verts.size() * 2);
    for (const GpuVertex& v : verts) {
        ts.positions.insert(ts.positions.end(), v.pos, v.pos + 3);
        ts.vertexUv.insert(ts.vertexUv.end(), v.uv, v.uv + 2);
    }
    const size_t bspVerts = bsp.vertices().size();
    auto addTris = [&](const Batch& b) {
        const uint32_t first = uint32_t(ts.indices.size());
        for (uint32_t k = 0; k + 2 < b.indexCount; k += 3) {
            const uint32_t* t = &scene.cpuIndices[size_t(b.firstIndex) + k];
            if (!models && (t[0] >= bspVerts || t[1] >= bspVerts || t[2] >= bspVerts)) continue;
            ts.indices.insert(ts.indices.end(), t, t + 3);
            rb::SceneTri st;
            st.lm = b.lightmap >= 0 ? b.lightmap : -1;
            st.tex = b.texture > 0 ? b.texture : -1;
            for (int c = 0; c < 3; ++c) {
                const GpuVertex& v = verts[t[c]];
                st.uv[c * 2] = v.lmUv[0], st.uv[c * 2 + 1] = v.lmUv[1];
                for (int e = 0; e < 3; ++e) st.light[e] += v.light[e] / 3.0f;
            }
            ts.tris.push_back(st);
        }
        return std::pair<uint32_t, uint32_t>(first, uint32_t(ts.indices.size()) - first);
    };
    for (const Batch& b : scene.batches)
        if (b.pass == Pass::Opaque && b.indexCount >= 3) addTris(b);
    if (!ts.indices.empty()) ts.ranges.push_back({0, uint32_t(ts.indices.size()), -1, 1, -1});
    std::unordered_map<int, int32_t> layerOf;
    for (const Batch& b : scene.batches) {
        if (b.pass != Pass::AlphaTest || b.indexCount < 3 || alphaMode == 0) continue;
        const bool tested = alphaMode == 1 && b.texture > 0 && size_t(b.texture) < scene.textures.size();
        const auto [first, count] = addTris(b);
        if (count < 3) continue;
        if (!tested) { // solid: part of an opaque group of its own
            ts.ranges.push_back({first, count, -1, 1, -1});
            continue;
        }
        auto [li, fresh] = layerOf.try_emplace(b.texture, int32_t(layerOf.size()));
        ts.ranges.push_back({first, count, li->second, uint32_t(b.alphaFunc == assets::AlphaFunc::None ? 1 : int(b.alphaFunc)), b.texture});
    }
    for (SDL_GPUTexture* t : scene.textures) ts.textures.push_back(t);
    ts.lamps = scene.mapLights;
    ts.lightmaps = int(scene.lightmaps.size());
    in->dev = dev;
    in->cfg = cfg;
    in->tris = std::move(tris);
    const auto lump = bsp.lump(assets::BspLump::Lightmaps);
    in->lightmapLump = std::make_shared<std::vector<uint8_t>>(lump.begin(), lump.end());
    in->lightmapCount = bsp.lightmapCount();
    std::memcpy(in->sun, sun, sizeof sun), std::memcpy(in->sunCol, sunCol, sizeof sunCol);
    if (gridBake) in->gridPoints = scene.grid->points(), in->gridShipped = scene.grid->entryCoefficients();
    in->path = path;
    in->mapName = mapName;
    in->verify = std::getenv("IW2_REBAKE_VERIFY") != nullptr;
    in->saveToCache = !cfg.residualView;
    if (!gRebakeAsync) { // wait for it
        std::string message;
        auto result = runRebake(*in, message);
        if (!result) {
            std::cout << message;
            return;
        }
        installRebake(dev, scene, *result, mapName, false, message, residualDir);
        return;
    }
    auto job = std::make_shared<RebakeJob>();
    RebakeJob* jp = job.get();
    jp->worker = std::thread([in, jp] {
        jp->result = runRebake(*in, jp->message);
        jp->done.store(true);
    });
    scene.rebakeJob = std::move(job);
    std::cout << "rebake: " << mapName << ": baking in the background (the shipped lightmaps show until it is done)\n";
}

Scene loadScene(SDL_GPUDevice* dev, const fs::Vfs& vfs, const std::string& mapName, bool staticScriptModels) {
    Scene scene;
    static uint64_t serials = 0;
    scene.serial = ++serials;
    const std::string path = "maps/" + mapName + ".d3dbsp";
    const auto data = vfs.read(path);
    if (!data) throw std::runtime_error("map not found: " + path);
    const assets::D3dBsp bsp(*data);
    scene.collision = std::make_unique<game::CollisionWorld>(bsp);
    scene.marks.setWorld(bsp, vfs);
    scene.outdoor.setBounds(bsp, vfs);
    Uploader up(dev);

    // White fallback texture.
    {
        const uint8_t white[4] = {255, 255, 255, 255};
        SDL_GPUTexture* t = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, 1, 1);
        up.texture(t, 0, 0, 1, 1, white, 4);
        scene.textures.push_back(t);
    }

    auto material = [&](const std::string& name) { return sceneMaterial(scene, dev, up, vfs, name); };
    // Registered in soup order first (the 1.3 renderer's soup loader 0x10002a00): that fixes the first-use order of the technique sets.
    for (const auto& soup : bsp.soups()) material(bsp.materials()[soup.material].name);
    std::vector<MatInfo> mats;
    for (const auto& bm : bsp.materials()) mats.push_back(material(bm.name));
    // Enhanced specular of the baked lights (docs/render-enhanced.md "Map light specular"): the light entities, spot axes from their
    // targets (our own reading of keys the engine never reads).
    {
        std::unordered_map<std::string, std::array<float, 3>> targets;
        for (const auto& e : bsp.entities())
            if (const std::string* tn = e.get("targetname"); tn && e.get("origin")) {
                const Vec3 o = parseVec3(*e.get("origin"));
                targets[*tn] = {o.x, o.y, o.z};
            }
        for (const auto& e : bsp.entities()) {
            const std::string* cls = e.get("classname");
            if (!cls || *cls != "light" || !e.get("origin")) continue;
            game::MapLight l;
            const Vec3 o = parseVec3(*e.get("origin"));
            l.pos[0] = o.x, l.pos[1] = o.y, l.pos[2] = o.z;
            if (const std::string* r = e.get("radius")) l.radius = std::max(1.0f, float(std::atof(r->c_str())));
            else if (const std::string* lt = e.get("light")) l.radius = std::max(1.0f, float(std::atof(lt->c_str())));
            const float inten = e.get("intensity") ? float(std::atof(e.get("intensity")->c_str())) : 1.0f;
            Vec3 col{1, 1, 1};
            if (const std::string* c = e.get("_color")) col = parseVec3(*c);
            l.color[0] = col.x * inten, l.color[1] = col.y * inten, l.color[2] = col.z * inten;
            if (const std::string* t = e.get("target"); t && targets.count(*t) && e.get("fov_outer")) {
                const auto& tp = targets[*t];
                Vec3 d{tp[0] - o.x, tp[1] - o.y, tp[2] - o.z};
                const float dl = std::sqrt(dot(d, d));
                if (dl > 1e-3f) {
                    l.dir[0] = d.x / dl, l.dir[1] = d.y / dl, l.dir[2] = d.z / dl;
                    const float outer = float(std::atof(e.get("fov_outer")->c_str()));
                    const float inner = e.get("fov_inner") ? float(std::atof(e.get("fov_inner")->c_str())) : outer * 0.5f;
                    l.cosOuter = std::cos(outer * 0.5f * float(M_PI) / 180.0f), l.cosInner = std::cos(std::min(inner, outer) * 0.5f * float(M_PI) / 180.0f);
                }
            }
            scene.mapLights.push_back(l);
        }
    }
    // Enhanced reflections (docs/render-enhanced.md "Materials"): the reflective surface classes of the world's materials (surface
    // type, surfaceFlags bits 20-24, src/game/playerevents.cpp names), per colour texture: 1 water, 2 glass / ice, 3 metal.
    for (size_t i = 0; i < mats.size(); ++i) {
        const int type = int((bsp.materials()[i].surfaceFlags >> 20) & 0x1f);
        const uint8_t cls = type == 20 ? 1 : (type == 9 || type == 12) ? 2 : type == 13 ? 3 : 0;
        if (!cls || mats[i].texture < 0) continue;
        if (scene.texReflect.size() <= size_t(mats[i].texture)) scene.texReflect.resize(size_t(mats[i].texture) + 1, 0);
        scene.texReflect[size_t(mats[i].texture)] = std::max(scene.texReflect[size_t(mats[i].texture)], cls);
    }

    // Lightmaps.
    const auto lmLump = bsp.lump(assets::BspLump::Lightmaps);
    for (size_t i = 0; i < bsp.lightmapCount(); ++i) {
        const auto parts = assets::splitLightmap(lmLump.subspan(i * assets::D3dBsp::kLightmapBytes, assets::D3dBsp::kLightmapBytes));
        Lightmap lm;
        lm.coeffs = createTexture(dev, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, 512, 512, 1, 3, SDL_GPU_TEXTURETYPE_2D_ARRAY);
        up.texture(lm.coeffs, 0, 0, 512, 512, parts.coeffR.data(), uint32_t(parts.coeffR.size()));
        up.texture(lm.coeffs, 0, 1, 512, 512, parts.coeffG.data(), uint32_t(parts.coeffG.size()));
        up.texture(lm.coeffs, 0, 2, 512, 512, parts.coeffB.data(), uint32_t(parts.coeffB.size()));
        lm.sun = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, 1024, 1024, 1);
        up.texture(lm.sun, 0, 0, 1024, 1024, parts.sun.data(), uint32_t(parts.sun.size()));
        scene.lightmaps.push_back(lm);
    }
    {
        const uint8_t zero[4 * 3] = {};
        scene.dummyLightmap.coeffs = createTexture(dev, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, 1, 1, 1, 3, SDL_GPU_TEXTURETYPE_2D_ARRAY);
        for (uint32_t l = 0; l < 3; ++l) up.texture(scene.dummyLightmap.coeffs, 0, l, 1, 1, zero, 4);
        scene.dummyLightmap.sun = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, 1, 1, 1);
        up.texture(scene.dummyLightmap.sun, 0, 0, 1, 1, zero, 1);
    }

    // Vertices.
    std::vector<GpuVertex> verts(bsp.vertices().size());
    for (size_t i = 0; i < verts.size(); ++i) {
        const auto& v = bsp.vertices()[i];
        GpuVertex& g = verts[i];
        std::memcpy(g.pos, v.position.data(), 12);
        std::memcpy(g.normal, v.normal.data(), 12);
        std::memcpy(g.tangent, v.tangent.data(), 12);
        std::memcpy(g.binormal, v.binormal.data(), 12);
        std::memcpy(g.color, v.color.data(), 4);
        std::memcpy(g.uv, v.uv.data(), 8);
        std::memcpy(g.lmUv, v.lightmapUv.data(), 8);
    }

    // Brush submodels (lump 35, 48-byte rows; the 1.3 renderer loader 0x10002df0 keeps the soup count from +0x1c and
    // the first soup from +0x18, -1 when the count is 0). Model 0 is the static world; the soups of a submodel are
    // stored relative to its entity origin. With a running level, the submodels of script_brushmodel entities are not
    // baked into the world but drawn per entity (hide() sets bit 0x80 of ent+0x128, 0x4efd10; show() clears it,
    // 0x4efcb0), so hidden exploder / collapse pieces and moving brush models show their scripted state.
    // TODO(spec): [draw path not traced] the client-side draw path (entity → brush model → R_Add*) was not traced; drawing at the entity's
    // lerped origin/angles mirrors the collision model trace (0x417c20).
    std::vector<int> soupOwner(bsp.soups().size(), 0);
    if (!staticScriptModels) {
        for (const auto& e : bsp.entities()) {
            const std::string* cls = e.get("classname");
            const std::string* model = e.get("model");
            if (!cls || *cls != "script_brushmodel" || !model || model->size() < 2 || (*model)[0] != '*') continue;
            const int n = std::atoi(model->c_str() + 1);
            if (n <= 0) continue;
            const auto [first, count] = bsp.modelSoups(n);
            for (size_t k = 0; k < count; ++k) soupOwner[first + k] = n;
        }
    }

    // Batches: group soups by (pass, texture, lightmap) and emit global 32-bit indices.
    std::map<BatchKey, std::vector<uint32_t>> groups;
    std::map<BatchKey, std::vector<CullPiece>> groupPieces; // per static world group: its pieces, firstIndex relative to the group
    std::map<int, std::map<BatchKey, std::vector<uint32_t>>> brushGroups;
    for (size_t si = 0; si < bsp.soups().size(); ++si) {
        const auto& s = bsp.soups()[si];
        const MatInfo& mi = mats[s.material];
        if (mi.pass == Pass::Skip) continue;
        // Brush-model water soups go into the entity's batches (drawn by the water pass at its transform); a scan of every
        // brush submodel of the 27 shipped SP maps found water only in duhoc_assault *26 / duhoc_defend *128 (water_section,
        // material water_duhoc) and no sky soup, so sky soups of brush models are dropped: no shipped map reaches that path.
        if (soupOwner[si] > 0 && mi.pass == Pass::Sky) continue;
        const int lm = s.lightmap < scene.lightmaps.size() ? int(s.lightmap) : -1;
        // Specular only on lightmapped soups with both maps present (lmap_s); IW2_NO_SPEC disables it.
        static const bool noSpec = std::getenv("IW2_NO_SPEC") != nullptr;
        const bool spec = !noSpec && lm >= 0 && mi.normalTex > 0 && mi.specTex > 0 &&
                          (mi.pass == Pass::Opaque || mi.pass == Pass::AlphaTest || mi.pass == Pass::Blend);
        const BatchKey key{int(mi.pass), mi.texture, lm, mi.polygonOffset, mi.cull, spec ? mi.normalTex : -1, spec ? mi.specTex : -1, spec ? int(mi.normalState) : 0, spec ? int(mi.specState) : 0, mi.detail, int(mi.alphaOne), int(mi.colorState), int(mi.alphaFunc), mi.sort, mi.materialOrder, int(mi.emissive), int(mi.multiplyFog), int(mi.pointLit), int(mi.pointBlend), mi.pointNormalTex, int(mi.pointNormalState), 0};
        auto& dst = (soupOwner[si] > 0 ? brushGroups[soupOwner[si]] : groups)[key];
        const uint32_t pieceStart = uint32_t(dst.size());
        for (uint32_t k = 0; k < s.indexCount; ++k) dst.push_back(s.firstVertex + bsp.indices()[s.firstIndex + k]);
        if (soupOwner[si] == 0) {
            // The soup's own box from its indexed vertices (0x10002700), tested on its own each frame (Renderer::cullWorld).
            std::array<float, 6> box{1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f};
            for (uint32_t k = 0; k < s.indexCount; ++k) {
                const auto& pos = bsp.vertices()[s.firstVertex + bsp.indices()[s.firstIndex + k]].position;
                for (int a = 0; a < 3; ++a) {
                    box[size_t(a)] = std::min(box[size_t(a)], pos[size_t(a)]);
                    box[size_t(3 + a)] = std::max(box[size_t(3 + a)], pos[size_t(a)]);
                }
            }
            scene.soupBoxes.push_back(box);
            if (scene.soupBoxOfSoup.size() <= si) scene.soupBoxOfSoup.resize(si + 1, -1);
            scene.soupBoxOfSoup[si] = int(scene.soupBoxes.size()) - 1;
            groupPieces[key].push_back({pieceStart, s.indexCount, -int32_t(scene.soupBoxes.size()), 0});
        }
        if (soupOwner[si] > 0) {
            auto bb = scene.brushBounds.try_emplace(soupOwner[si], std::array<float, 6>{1e30f, 1e30f, 1e30f, -1e30f, -1e30f, -1e30f}).first;
            for (uint32_t k = 0; k < s.indexCount; ++k) {
                const auto& pos = bsp.vertices()[s.firstVertex + bsp.indices()[s.firstIndex + k]].position;
                for (int a = 0; a < 3; ++a) {
                    bb->second[size_t(a)] = std::min(bb->second[size_t(a)], pos[size_t(a)]);
                    bb->second[size_t(3 + a)] = std::max(bb->second[size_t(3 + a)], pos[size_t(a)]);
                }
            }
        }
    }
    // Sun from worldspawn (needed for baking model light).
    for (const auto& e : bsp.entities()) {
        const std::string* cls = e.get("classname");
        if (!cls || *cls != "worldspawn") continue;
        float light = 1.0f, ambient = 0.0f, diffuseFraction = 0.5f;
        if (auto sl = e.get("sunlight")) light = std::stof(*sl);
        if (auto am = e.get("ambient")) ambient = std::stof(*am);
        if (auto c = e.get("suncolor")) scene.sunColor = worldSunColor(parseVec3(*c), light, ambient, diffuseFraction);
        if (auto d = e.get("sundirection")) {
            const Vec3 a = parseVec3(*d);
            Camera c;
            c.pitch = a.x;
            c.yaw = a.y;
            scene.sunDirection = c.forward();
        }
    }
    scene.grid = std::make_unique<assets::LightGrid>(bsp.lump(2), bsp.lump(3));
    const assets::LightGrid& grid = *scene.grid;

    // Static models placed by entities (world-space copies, lit per vertex from the light grid). Every LOD of every model is baked;
    // Renderer::cullWorld draws the LOD the original picks per frame (docs/spec/render-hints.md "Model LOD"). LOD 0 of every model is
    // baked first and the lower LODs after all of them, so the materials of LOD 0 register in the same order as before.
    struct ModelLod { std::vector<assets::XSurface> surfaces; std::vector<MatInfo> materials; };
    struct ModelData {
        std::vector<ModelLod> lods; // [0] loaded with the model, the rest by the second pass
        std::vector<std::string> lodNames;
        std::vector<std::string> lodMaterials[4];
        float lodDist[4] = {0, 0, 0, 0};
        std::optional<assets::XModelParts> parts;
        bool lowerLoaded = false;
    };
    std::unordered_map<std::string, std::optional<ModelData>> modelCache;
    // The placement and light of one model instance, kept for the second (lower LOD) pass.
    struct Placed {
        size_t instance;
        ModelData* model;
        Vec3 origin, ax0, ax1, ax2;
        float scale;
        assets::LightGridCoeffs coeffs;
        float sunVis;
        bool haveGrid;
    };
    std::vector<Placed> placed;
    auto bakeLod = [&](const Placed& pl, int lod) {
        const ModelLod& ml = pl.model->lods[size_t(lod)];
        StaticModelInstance& inst = scene.staticModels[pl.instance];
        auto xf = [&](const std::array<float, 3>& v, float k, bool translate) {
            Vec3 r = pl.ax0 * (v[0] * k) + pl.ax1 * (v[1] * k) + pl.ax2 * (v[2] * k);
            return translate ? r + pl.origin : r;
        };
        for (size_t si = 0; si < ml.surfaces.size(); ++si) {
            const auto& surf = ml.surfaces[si];
            const MatInfo mi = si < ml.materials.size() ? ml.materials[si] : MatInfo{Pass::Opaque, 0};
            if (mi.pass == Pass::Skip) continue;
            const uint32_t base = uint32_t(verts.size());
            const float pad = mi.flag ? kFlagWaveMaxOffset * std::abs(pl.scale) : 0.0f;
            for (const auto& v : surf.vertices) {
                GpuVertex g{};
                const Vec3 p = xf(v.position, pl.scale, true), n = normalize(xf(v.normal, 1.0f, false));
                g.pos[0] = p.x; g.pos[1] = p.y; g.pos[2] = p.z;
                const float pc[3] = {p.x, p.y, p.z};
                for (int k = 0; k < 3; ++k) {
                    inst.mins[k] = std::min(inst.mins[k], pc[k] - pad);
                    inst.maxs[k] = std::max(inst.maxs[k], pc[k] + pad);
                }
                g.normal[0] = n.x; g.normal[1] = n.y; g.normal[2] = n.z;
                const Vec3 tangent = normalize(xf(v.tangent, 1.0f, false)), binormal = normalize(xf(v.binormal, 1.0f, false));
                g.tangent[0] = tangent.x; g.tangent[1] = tangent.y; g.tangent[2] = tangent.z;
                g.binormal[0] = binormal.x; g.binormal[1] = binormal.y; g.binormal[2] = binormal.z;
                { const auto c = assets::drawnVertexColor(mi.flag, v.color); std::memcpy(g.color, c.data(), 4); }
                // Baked into world space: the wave runs in model space before the placement, so its offset takes the model scale.
                // A visible static model is drawn as a type-2 scene record (1.3 DLL 0x10023fe0), i.e. with the "lightprobe smodel"
                // technique (docs/spec/material.md "Model lighting techniques"), which the flag technique set bends in its no-fog variant
                // only: with fog in the scene the cloth stays rigid (gameTime uniform lane 4, vs_smodel). No shipped map places a flag as a
                // misc_model (the CTF flags are trigger_radius entities, drawn as dynamic models), so only other maps reach this path.
                if (mi.flag) g.wave[0] = float(v.color[3]) / 255.0f, g.wave[1] = pl.scale;
                g.uv[0] = v.uv[0]; g.uv[1] = v.uv[1];
                g.lmUv[0] = pl.sunVis; // no lightmap: x is the sun visibility (enhanced shadows), y the instance (vs_smodel)
                g.lmUv[1] = float(pl.instance);
                const float ndl = std::max(0.0f, dot(n, scene.sunDirection));
                std::array<float, 3> probe = {0.45f, 0.45f, 0.45f};
                if (pl.haveGrid) probe = assets::LightGrid::evaluate(pl.coeffs, {n.x, n.y, n.z});
                g.light[0] = probe[0] + pl.sunVis * ndl * scene.sunColor.x;
                g.light[1] = probe[1] + pl.sunVis * ndl * scene.sunColor.y;
                g.light[2] = probe[2] + pl.sunVis * ndl * scene.sunColor.z;
                verts.push_back(g);
            }
            const BatchKey key{int(mi.pass), mi.texture, -2, mi.polygonOffset, mi.cull, -1, mi.probeLit ? mi.specTex : -1, 0, mi.probeLit ? int(mi.specState) : 0, mi.probeLit ? mi.detail : -1, int(mi.alphaOne), int(mi.colorState), int(mi.alphaFunc), mi.sort, mi.materialOrder, int(mi.emissive), int(mi.multiplyFog), int(mi.pointLit), int(mi.pointBlend), mi.pointNormalTex, int(mi.pointNormalState), int(mi.probeLit)};
            auto& dst = groups[key];
            groupPieces[key].push_back({uint32_t(dst.size()), uint32_t(surf.indices.size()), int32_t(pl.instance), lod});
            for (uint16_t i : surf.indices) dst.push_back(base + i);
        }
    };
    size_t modelCount = 0;
    for (const auto& e : bsp.entities()) {
        const std::string* cls = e.get("classname");
        const std::string* model = e.get("model");
        if (!cls || !model || (*cls != "misc_model" && !(staticScriptModels && *cls == "script_model"))) continue;
        if (model->rfind("xmodel/", 0) != 0) continue;
        auto& cached = modelCache[*model];
        if (!cached) {
            const auto md = vfs.read(*model);
            if (!md) {
                // The original's xmodel registration prints this and continues with an empty model (VAs 0x47c030, format string
                // 0x57c368); the static-model loader skips it (0x4151f0 returns false). The shipped duhoc_assault has one
                // misc_model "xmodel/sign_minefield2." (the trailing dot is a typo in the map data), so the message is expected
                // once on that map.
                std::cerr << "^1ERROR: Cannot find xmodel '" << *model << "'.\n";
                cached = ModelData{};
            } else {
                try {
                    const auto xm = assets::parseXModel(*md);
                    const auto pd = vfs.read("xmodelparts/" + xm.lods.at(0).name);
                    const auto sd = vfs.read("xmodelsurfs/" + xm.lods.at(0).name);
                    if (!pd || !sd) throw std::runtime_error("missing parts or surfs");
                    ModelData d;
                    d.parts = assets::parseXModelParts(*pd);
                    d.lods.emplace_back();
                    d.lods[0].surfaces = assets::parseXModelSurfs(*sd, *d.parts);
                    for (const auto& mn : xm.lods[0].materials) d.lods[0].materials.push_back(material(mn));
                    for (size_t k = 0; k < xm.lods.size() && k < 4; ++k) {
                        d.lodNames.push_back(xm.lods[k].name);
                        d.lodMaterials[k] = xm.lods[k].materials;
                        d.lodDist[k] = xm.lods[k].distance;
                    }
                    cached = std::move(d);
                } catch (const std::exception& ex) {
                    std::cerr << "warning: " << *model << ": " << ex.what() << "\n";
                    cached = ModelData{};
                }
            }
        }
        if (cached->lods.empty() || cached->lods[0].surfaces.empty()) continue;

        Vec3 origin, angles;
        float scale = 1.0f;
        if (auto o = e.get("origin")) origin = parseVec3(*o);
        if (auto a = e.get("angles")) angles = parseVec3(*a);
        else if (auto a1 = e.get("angle")) angles.y = std::stof(*a1);
        if (auto sc = e.get("modelscale")) scale = std::stof(*sc);
        const float d2r = float(M_PI) / 180;
        const float sp = std::sin(angles.x * d2r), cp = std::cos(angles.x * d2r);
        const float sy = std::sin(angles.y * d2r), cy = std::cos(angles.y * d2r);
        const float sr = std::sin(angles.z * d2r), cr = std::cos(angles.z * d2r);
        Placed pl{};
        pl.model = &*cached;
        pl.origin = origin;
        pl.ax0 = Vec3{cp * cy, cp * sy, -sp};
        pl.ax1 = Vec3{sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, sr * cp};
        pl.ax2 = Vec3{cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp};
        pl.scale = scale;
        // One light-grid sample at the model origin, as the original does per model (inferred).
        pl.sunVis = 1.0f;
        pl.haveGrid = grid.sample({origin.x, origin.y, origin.z + 4.0f}, pl.coeffs, pl.sunVis);
        pl.instance = scene.staticModels.size();
        StaticModelInstance inst;
        inst.origin[0] = origin.x, inst.origin[1] = origin.y, inst.origin[2] = origin.z;
        inst.scale = scale;
        inst.lodCount = int(pl.model->lodNames.size());
        for (int k = 0; k < inst.lodCount; ++k) inst.lodDist[k] = pl.model->lodDist[k];
        scene.staticModels.push_back(inst);
        bakeLod(pl, 0);
        {   // the static-model lighting block (docs/spec/material.md "Model lighting techniques"): the grid at the centre of the model's
            // box, coefficients times indirectLightScale, sun times directLightScale (misc_model keys, default 1, negative rejected),
            // as the texture's bytes. TODO(spec): the gndLt path (constant colour) for the models the DLL sends there.
            const StaticModelInstance& si = scene.staticModels[pl.instance];
            auto keyScale = [&](const char* k) {
                const std::string* v = e.get(k);
                return v ? std::max(0.0f, float(std::atof(v->c_str()))) : 1.0f;
            };
            assets::LightGridCoeffs c = pl.coeffs;
            float sun = pl.sunVis;
            if (!pl.haveGrid)
                for (auto& ch : c) ch.fill(0.45f);
            assets::LightGridCoeffs cc;
            float sc = 1.0f;
            if (grid.sample({0.5f * (si.mins[0] + si.maxs[0]), 0.5f * (si.mins[1] + si.maxs[1]), 0.5f * (si.mins[2] + si.maxs[2])}, cc, sc)) c = cc, sun = sc;
            scene.smodelSrc.push_back({{0.5f * (si.mins[0] + si.maxs[0]), 0.5f * (si.mins[1] + si.maxs[1]), 0.5f * (si.mins[2] + si.maxs[2])}, keyScale("directLightScale"), keyScale("indirectLightScale")});
            assets::LightGrid::smodelLighting(c, sun, keyScale("directLightScale"), keyScale("indirectLightScale"));
            for (int ch = 0; ch < 3; ++ch)
                for (int h = 0; h < 2; ++h)
                    for (int k = 0; k < 4; ++k) scene.smodelLight.push_back(c[size_t(ch)][size_t(h * 4 + k)]);
            scene.smodelLight.insert(scene.smodelLight.end(), {sun, 0.0f, 0.0f, 0.0f});
        }
        placed.push_back(pl);
        ++modelCount;
    }
    // Second pass: the lower LODs (each model's LOD files and materials once, then every instance of it).
    size_t lowerLods = 0;
    for (Placed& pl : placed) {
        ModelData& md = *pl.model;
        if (!md.lowerLoaded) {
            md.lowerLoaded = true;
            for (size_t k = 1; k < md.lodNames.size(); ++k) {
                ModelLod ml;
                try {
                    const auto sd = vfs.read("xmodelsurfs/" + md.lodNames[k]);
                    if (!sd) throw std::runtime_error("missing surfs " + md.lodNames[k]);
                    ml.surfaces = assets::parseXModelSurfs(*sd, *md.parts);
                    for (const auto& mn : md.lodMaterials[k]) ml.materials.push_back(material(mn));
                } catch (const std::exception& ex) {
                    std::cerr << "warning: lod " << k << " of " << md.lodNames[0] << ": " << ex.what() << "\n";
                    ml = ModelLod{};
                }
                md.lods.push_back(std::move(ml));
            }
        }
        for (size_t k = 1; k < md.lods.size(); ++k) {
            bakeLod(pl, int(k));
            ++lowerLods;
        }
    }
    std::cout << "placed " << modelCount << " static models (" << modelCache.size() << " unique, " << lowerLods << " lower LODs baked)\n";
    if (!scene.smodelLight.empty()) {
        SDL_GPUBufferCreateInfo bi{};
        bi.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
        bi.size = uint32_t(scene.smodelLight.size() * sizeof(float));
        scene.smodelLightBuf = SDL_CreateGPUBuffer(dev, &bi);
        if (!scene.smodelLightBuf) sdlFail("static model lighting buffer");
        Uploader sup(dev);
        sup.buffer(scene.smodelLightBuf, scene.smodelLight.data(), bi.size);
    }
    // Cells and portals for the portal flood (docs/spec/render-hints.md "World and static model culling").
    scene.vis = game::parseVisWorld(bsp.lump(4), bsp.lump(10), bsp.lump(11), bsp.lump(17), bsp.lump(22), bsp.lump(23), bsp.lump(24), bsp.lump(25),
                                    bsp.lump(26));
    scene.cellStaticModels.assign(scene.vis.cells.size(), {});
    for (size_t i = 0; i < scene.staticModels.size(); ++i) {
        const StaticModelInstance& m = scene.staticModels[i];
        bool any = false;
        for (size_t c = 0; c < scene.vis.cells.size(); ++c) {
            const game::VisCell& cell = scene.vis.cells[c];
            bool overlap = true;
            for (int a = 0; a < 3; ++a) overlap = overlap && m.mins[a] <= cell.maxs[a] && m.maxs[a] >= cell.mins[a];
            if (overlap) scene.cellStaticModels[c].push_back(int(i)), any = true;
        }
        if (!any) scene.outsideStaticModels.push_back(int(i));
    }

    std::vector<uint32_t> indices;
    auto emitBatches = [&](const auto& grouped, std::vector<Batch>& out) {
    for (const auto& [key, idx] : grouped) {
        Batch b;
        b.pass = Pass(std::get<0>(key));
        b.texture = std::get<1>(key);
        b.lightmap = std::get<2>(key);
        b.polygonOffset = std::get<3>(key);
        b.cull = std::get<4>(key);
        b.normalTex = std::get<5>(key);
        b.specTex = std::get<6>(key);
        b.normalState = uint8_t(std::get<7>(key));
        b.specState = uint8_t(std::get<8>(key));
        b.detail = std::get<9>(key);
        b.alphaOne = std::get<10>(key) != 0;
        b.colorState = uint8_t(std::get<11>(key));
        b.alphaFunc = assets::AlphaFunc(std::get<12>(key));
        b.sort = std::get<13>(key);
        b.materialOrder = std::get<14>(key);
        b.emissive = std::get<15>(key) != 0;
        b.multiplyFog = std::get<16>(key) != 0;
        b.pointLit = std::get<17>(key) != 0;
        b.pointBlend = std::get<18>(key) != 0;
        b.pointNormalTex = std::get<19>(key);
        b.pointNormalState = uint8_t(std::get<20>(key));
        b.probeLit = std::get<21>(key) != 0;
        b.firstIndex = uint32_t(indices.size());
        b.indexCount = uint32_t(idx.size());
        indices.insert(indices.end(), idx.begin(), idx.end());
        if (&out == &scene.batches)
            if (const auto gp = groupPieces.find(key); gp != groupPieces.end()) {
                b.pieceFirst = uint32_t(scene.cullPieces.size());
                b.pieceCount = uint32_t(gp->second.size());
                for (CullPiece pc : gp->second) {
                    pc.firstIndex += b.firstIndex;
                    scene.cullPieces.push_back(pc);
                }
            }
        out.push_back(b);
    }
    };
    emitBatches(groups, scene.batches);
    for (const auto& [n, bgroups] : brushGroups) emitBatches(bgroups, scene.brushBatches[n]);

    SDL_GPUBufferCreateInfo vb{};
    vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vb.size = uint32_t(verts.size() * sizeof(GpuVertex));
    scene.vertices = SDL_CreateGPUBuffer(dev, &vb);
    SDL_GPUBufferCreateInfo ib{};
    ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    ib.size = uint32_t(indices.size() * 4);
    scene.indices = SDL_CreateGPUBuffer(dev, &ib);
    if (!scene.vertices || !scene.indices) sdlFail("SDL_CreateGPUBuffer");
    up.buffer(scene.vertices, verts.data(), vb.size);
    up.buffer(scene.indices, indices.data(), ib.size);
    scene.cpuIndices = indices;
    {
        // Tangent frame of the BSP vertices (lib/normalmap.hlsl Normal_VertexSetup); static-model vertices appended after them have none.
        std::vector<float> tbn(verts.size() * 6, 0.0f);
        for (size_t i = 0; i < bsp.vertices().size(); ++i) {
            std::memcpy(&tbn[i * 6], bsp.vertices()[i].tangent.data(), 12);
            std::memcpy(&tbn[i * 6 + 3], bsp.vertices()[i].binormal.data(), 12);
        }
        SDL_GPUBufferCreateInfo tb{};
        tb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
        tb.size = uint32_t(tbn.size() * sizeof(float));
        scene.tbn = SDL_CreateGPUBuffer(dev, &tb);
        if (!scene.tbn) sdlFail("SDL_CreateGPUBuffer");
        up.buffer(scene.tbn, tbn.data(), tb.size);
        const auto lut = specularityTable(cosinePowerShiftDvar());
        scene.specularity = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, 32, 256, 1);
        up.texture(scene.specularity, 0, 0, 32, 256, lut.data(), uint32_t(lut.size()));
        const auto wl = lightmapWeightsTable();
        scene.lmWeightTex = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 32, 32, 1);
        up.texture(scene.lmWeightTex, 0, 0, 32, 32, wl.data(), uint32_t(wl.size()));
    }
    up.flush();

    // Sun and spawn point from the entity string.
    for (const auto& e : bsp.entities()) {
        const std::string* cls = e.get("classname");
        if (!cls) continue;
        if (*cls == "worldspawn") {
            float light = 1.0f, ambient = 0.0f, diffuseFraction = 0.5f;
            if (auto s = e.get("sunlight")) light = std::stof(*s);
            if (auto am = e.get("ambient")) ambient = std::stof(*am);
            if (auto c = e.get("suncolor")) scene.sunColor = worldSunColor(parseVec3(*c), light, ambient, diffuseFraction);
            if (auto d = e.get("sundirection")) {
                const Vec3 a = parseVec3(*d); // pitch yaw roll; the resulting forward vector points towards the sun
                Camera c;
                c.pitch = a.x;
                c.yaw = a.y;
                scene.sunDirection = c.forward();
            }
        } else if (*cls == "info_player_start" && scene.start.pos.x == 0 && scene.start.pos.y == 0) {
            if (auto o = e.get("origin")) scene.start.pos = parseVec3(*o) + Vec3{0, 0, 60};
            if (auto a = e.get("angles")) scene.start.yaw = parseVec3(*a).y;
            else if (auto a1 = e.get("angle")) scene.start.yaw = std::stof(*a1);
        }
    }

    applyRebake(dev, scene, bsp, *data, verts, mapName);
    size_t tris = indices.size() / 3;
    std::cout << "loaded " << mapName << ": " << scene.batches.size() << " batches, " << tris << " triangles, "
              << scene.textures.size() << " textures, " << scene.lightmaps.size() << " lightmaps\n";
    return scene;
}

// The front end (main menu) runs without a level: a scene with only the shared white texture, a dummy lightmap and
// empty geometry buffers. `collision` stays null, which the main loop reads as "no level loaded".
Scene emptyScene(SDL_GPUDevice* dev) {
    Scene scene;
    Uploader up(dev);
    const uint8_t white[4] = {255, 255, 255, 255};
    SDL_GPUTexture* t = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, 1, 1);
    up.texture(t, 0, 0, 1, 1, white, 4);
    scene.textures.push_back(t);
    const uint8_t zero[4 * 3] = {};
    scene.dummyLightmap.coeffs = createTexture(dev, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, 1, 1, 1, 3, SDL_GPU_TEXTURETYPE_2D_ARRAY);
    for (uint32_t l = 0; l < 3; ++l) up.texture(scene.dummyLightmap.coeffs, 0, l, 1, 1, zero, 4);
    scene.dummyLightmap.sun = createTexture(dev, SDL_GPU_TEXTUREFORMAT_R8_UNORM, 1, 1, 1);
    up.texture(scene.dummyLightmap.sun, 0, 0, 1, 1, zero, 1);
    SDL_GPUBufferCreateInfo vb{};
    vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vb.size = sizeof(GpuVertex);
    scene.vertices = SDL_CreateGPUBuffer(dev, &vb);
    SDL_GPUBufferCreateInfo ib{};
    ib.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    ib.size = 4;
    scene.indices = SDL_CreateGPUBuffer(dev, &ib);
    if (!scene.vertices || !scene.indices) sdlFail("SDL_CreateGPUBuffer");
    return scene;
}


} // namespace iw2view
