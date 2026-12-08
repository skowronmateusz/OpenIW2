// A part of iw2view's main() (the frame's draw items: world models, the view weapon, the shadow body and the killcam), included by main.cpp inside the function at this point.
// It is not a unit of its own: the code is lambdas over the locals of main(), so it only compiles in that scope.
// Split off from main.cpp to keep every source file small.
        auto gatherItems = [&](const Camera& viewCam) {
            std::vector<DrawItem> items;
            // stage 5: the ray-tracing-only list is this frame's too; without a level it must be empty, not the last level's
            // items (their models are freed with the level's scene: prepareSceneRT read them after leaving a level)
            renderer.rtExtraItems.clear();
            if (!world) return items;
            levelCaches.bind(*world); // a level rebuilt since the caches were filled (a fast restart) takes none of their entries
            // View frustum (Gribb-Hartmann planes of the view-projection; 32:9 aspect so any window is covered) used to skip
            // the CPU skinning of animated entities that cannot be seen. The player's view model is never culled.
            const Mat4 cullVp = viewCam.viewProj(3.6f);
            std::array<std::array<float, 4>, 5> cullPlanes{};
            {
                auto row = [&](int i) { return std::array<float, 4>{cullVp[size_t(i)], cullVp[size_t(4 + i)], cullVp[size_t(8 + i)], cullVp[size_t(12 + i)]}; };
                const auto r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
                for (int k = 0; k < 4; ++k) {
                    cullPlanes[0][size_t(k)] = r3[size_t(k)] + r0[size_t(k)];
                    cullPlanes[1][size_t(k)] = r3[size_t(k)] - r0[size_t(k)];
                    cullPlanes[2][size_t(k)] = r3[size_t(k)] + r1[size_t(k)];
                    cullPlanes[3][size_t(k)] = r3[size_t(k)] - r1[size_t(k)];
                    cullPlanes[4][size_t(k)] = r2[size_t(k)]; // near (depth range 0..w)
                }
                for (auto& pl : cullPlanes) {
                    const float len = std::sqrt(pl[0] * pl[0] + pl[1] * pl[1] + pl[2] * pl[2]);
                    for (float& v : pl) v /= len;
                }
            }
            static const bool noCull = std::getenv("IW2_NO_CULL") != nullptr; // debug: disable the culling above
            // Entity cull (0x100087e0, docs/spec/render-hints.md "Entity cull"): the summed header bounds of the entity's models at its
            // origin (no rotation, scale 1) against the planes above and the far plane.
            std::vector<game::ViewPlane> entityPlanes;
            for (const auto& pl : cullPlanes) entityPlanes.push_back({{pl[0], pl[1], pl[2]}, pl[3]});
            if (const float farD = rendererFarDist(); farD != 0.0f) {
                const Vec3 vf = viewCam.forward();
                const float eyeP[3] = {viewCam.pos.x, viewCam.pos.y, viewCam.pos.z}, fwdP[3] = {vf.x, vf.y, vf.z};
                entityPlanes.push_back(game::farViewPlane(eyeP, fwdP, farD));
            }
            auto entityVisible = [&](const std::vector<std::pair<const float*, const float*>>& bounds, const script::Vec3& origin) {
                if (noCull) return true;
                std::vector<std::array<float, 3>> mn, mx;
                for (const auto& [lo, hi] : bounds) mn.push_back({lo[0], lo[1], lo[2]}), mx.push_back({hi[0], hi[1], hi[2]});
                const float org[3] = {origin[0], origin[1], origin[2]};
                float bmin[3], bmax[3];
                game::dobjCullBox(reinterpret_cast<const float(*)[3]>(mn.data()), reinterpret_cast<const float(*)[3]>(mx.data()), int(mn.size()), org,
                                  1.0f, bmin, bmax);
                return !game::boxOutsidePlanes(entityPlanes.data(), int(entityPlanes.size()), bmin, bmax);
            };
            const game::FogParams fogNow = world->clientFog.current(cgNowMs());
            Uploader up(dev, false);
            SkinBatch skinBatch(dev, scene); // the entities' skinning, run in parallel (skinModel)
            // Model LOD of the CPU-skinned entities (docs/spec/render-hints.md "Model LOD"): one distance per entity from its drawn origin
            // (scale 1), every attached model its own LOD from it; -1 = the model is not drawn (its tags are still posed). IW2_NO_CULL keeps
            // LOD 0. The player's view model is not an entity here and always draws LOD 0.
            const float lodEye[3] = {viewCam.pos.x, viewCam.pos.y, viewCam.pos.z};
            const game::LodView entityLodView = game::lodView(lodEye, viewCam.fovX43, renderer.lodScaleDvar, renderer.lodBiasDvar);
            auto skinLod = [&](int entity, const std::string& model, const std::string& key, const Scene::CpuModel& cm, const assets::XPose& pose,
                               float lodDist) -> const GpuModel* {
                static const bool noLod = std::getenv("IW2_NO_LOD") != nullptr;
                int lod = noCull || noLod ? 0 : game::lodForDistance(cm.lodDist, cm.lodCount, lodDist);
                if (lod < 0) return nullptr;
                const Scene::CpuModel* use = lod > 0 ? sceneCpuModelLod(scene, dev, vfs, model, cm, lod) : &cm;
                if (!use) use = &cm, lod = 0;
                return skinModel(scene, dev, up, entity, lod > 0 ? key + "#lod" + std::to_string(lod) : key, *use, pose, &skinBatch);
            };
            ++renderStamp;
            for (const auto& e : world->entities()) {
                // Every item this entity adds carries its setshadowhint "receiver" state (refEntity flag 0x100, docs/spec/render-hints.md
                // "setshadowhint"): with r_depthPrepassModels 0 only such models enter $floatz (docs/spec/material.md).
                struct ReceiverMark {
                    std::vector<DrawItem>& v;
                    size_t first;
                    bool on;
                    ~ReceiverMark() { for (size_t i = first; i < v.size(); ++i) v[i].shadowReceiver = on; }
                } receiverMark{items, items.size(), e->shadowHint == 0xa000};
                // Multiplayer clients other than the local one are drawn in third person (docs/spec/mp-players.md).
                if (e->obj->removed || e->isSpawner || (e->isPlayer && !world->mpPlayerDrawn(*e)) || e->obj->get("$hidden").truthy()) continue;
                const script::Value m = e->obj->get("model");
                if (m.isString() && e->classname == "script_brushmodel" && m.asString().size() > 1 && m.asString()[0] == '*') {
                    // Brush model at the entity's interpolated origin/angles (vertices are model-local; loadScene).
                    const auto bm = scene.brushBatches.find(std::atoi(m.asString().c_str() + 1));
                    const script::Value o = e->obj->get("origin"), a = e->obj->get("angles");
                    if (bm == scene.brushBatches.end() || !o.isVector()) continue;
                    auto ov = o.asVector();
                    auto av = a.isVector() ? a.asVector() : script::Vec3{0, 0, 0};
                    if (auto pv = lerpPrev.find(e->number); pv != lerpPrev.end()) {
                        for (int k = 0; k < 3; ++k) {
                            ov[size_t(k)] = pv->second.first[size_t(k)] + (ov[size_t(k)] - pv->second.first[size_t(k)]) * lerpFrac;
                            const float d = std::remainder(av[size_t(k)] - pv->second.second[size_t(k)], 360.0f);
                            av[size_t(k)] = pv->second.second[size_t(k)] + d * lerpFrac;
                        }
                    }
                    DrawItem it; // drawn by the world passes (Renderer::draw), with its baked lightmaps
                    it.worldBatches = &bm->second;
                    it.transform = entityTransform({ov[0], ov[1], ov[2]}, {av[0], av[1], av[2]});
                    // Renderer near / far plane box cull (docs/spec/render-hints.md; the dll culls brush-model entities by a world box,
                    // 0x10009210). TODO(spec): [0x10008900 not read] the side planes and the dll's own box builder 0x10008900; IW2_NO_CULL disables this.
                    if (!noCull) {
                        const auto bb = scene.brushBounds.find(bm->first);
                        if (bb != scene.brushBounds.end()) {
                            float wmn[3], wmx[3];
                            game::transformedBoxBounds(&bb->second[0], &bb->second[3], it.transform.data(), wmn, wmx);
                            const Vec3 fw = viewCam.forward();
                            const float eye[3] = {viewCam.pos.x, viewCam.pos.y, viewCam.pos.z}, fwd[3] = {fw.x, fw.y, fw.z};
                            const float farD = game::farPlaneDistance(fogNow.active && !fogNow.exponential, fogNow.farDist, 0.0f, world->cullDist());
                            if (game::boxCulledByDepthPlanes(wmn, wmx, eye, fwd, farD)) continue;
                        }
                    }
                    items.push_back(it);
                    continue;
                }
                if (!m.isString() || m.asString().rfind("xmodel/", 0) != 0) continue;
                const script::Value o = e->obj->get("origin"), a = e->obj->get("angles");
                if (!o.isVector()) continue;
                auto ov = o.asVector();
                auto av = a.isVector() ? a.asVector() : script::Vec3{0, 0, 0};
                // CG_CalcEntityLerpPositions (0x4acca0): entities the server moves every frame (TR_INTERPOLATE) are
                // drawn between the previous and the latest server frame at cg.frameInterpolation (0xf708d0):
                // origin lerped (0x4acb90), angles by LerpAngle (0x4acc10 → 0x423ee0). The anim poses follow the client frame too (0x4afb70
                // advances every entity's DObj anim per client frame: clientAnimState below, docs/spec/vehicles.md "Client anim time").
                // TODO(spec): [trajectory types not read] entities with other trajectory types (evaluated at cg.time).
                if (auto pv = lerpPrev.find(e->number); pv != lerpPrev.end()) {
                    for (int k = 0; k < 3; ++k) {
                        ov[size_t(k)] = pv->second.first[size_t(k)] + (ov[size_t(k)] - pv->second.first[size_t(k)]) * lerpFrac;
                        const float d = std::remainder(av[size_t(k)] - pv->second.second[size_t(k)], 360.0f);
                        av[size_t(k)] = pv->second.second[size_t(k)] + d * lerpFrac;
                    }
                }
                // IW2_NET_TRACE: the drawn (post-lerp) origin of every other player per rendered frame (docs/debug-flags.md).
                if (static const bool netTrace = std::getenv("IW2_NET_TRACE") != nullptr;
                    netTrace && (e->isPlayer || m.asString().rfind("xmodel/projectile_", 0) == 0))
                    log::tracef("net", "nettrace rt=%lld t=%lld client=%d org=%.2f,%.2f,%.2f ang=%.1f,%.1f,%.1f ent=%d us=%llu\n", static_cast<long long>(SDL_GetTicksNS() / 1000000ull),
                                static_cast<long long>(netClient ? netTraceClock : cgNowMs()),
                                e->obj->get("$client").isInt() ? e->obj->get("$client").asInt() : e->isPlayer ? -1 : -2 - e->number, double(ov[0]), double(ov[1]), double(ov[2]),
                                double(av[0]), double(av[1]), double(av[2]), e->number, static_cast<unsigned long long>(netTraceFrameUs));
                DrawItem base;
                base.transform = entityTransform({ov[0], ov[1], ov[2]}, {av[0], av[1], av[2]});
                const float entityOrigin[3] = {ov[0], ov[1], ov[2]};
                const float entityLodDist = game::lodDistance(entityLodView, entityOrigin, 1.0f);
                // gameTime.z of the *_scroll techniques (texscroll.hlsl subtracts it from V): frac(t), t = scene time - the refEntity
                // material time (gfx 0x1002f6a0 / 0x1002fa49). The cgame (0x4ac839) sets the material time only for a vehicle whose
                // accumulator (entityState +0x5c) is >= 0: (cg.time - trunc((next - cur) * cg.frameInterpolation) - cur) * 0.001, cur /
                // next = centity +0x5c / +0xfc (currentState at +0, nextState at +0xa0, copies at 0x4a4395 / 0x4a4480); so
                // t = (cur + trunc((next - cur) * frac)) * 0.001. Otherwise the material time stays 0 (memset 0x4ac7b0) and t is
                // the scene time.
                {
                    const double sceneMs = double(cgNowMs());
                    double t = sceneMs * 0.001;
                    if (e->vehicle) {
                        const int next = e->vehicle->texScroll;
                        const auto pv = prevTexScroll.find(e->number);
                        const int cur = pv != prevTexScroll.end() ? pv->second : next;
                        if (cur >= 0) t = double(cur + int(double(next - cur) * double(lerpFrac))) * 0.001;
                    }
                    base.scrollV = float(t - std::floor(t));
                }
                // The light grid sample of the entity's items, taken once it is known to be drawn (after the culls below).
                auto lightBase = [&]() {
                    assets::LightGridCoeffs c;
                    float sun = 1.0f;
                    if (scene.grid && scene.grid->sample({ov[0], ov[1], ov[2] + 4.0f}, c, sun)) {
                        const auto l = assets::LightGrid::evaluate(c, {0, 0, 1});
                        base.ambient[0] = l[0]; base.ambient[1] = l[1]; base.ambient[2] = l[2];
                        base.sunVisibility = sun;
                        storeProbe(base, c);
                    }
                };
                const auto corpse = world ? game::World::corpseVehicle(*e) : std::nullopt;
                if ((e->vehicle && e->vehicle->info) || corpse) {
                    // A freed vehicle's wreck (eType 0xd) goes through the same client path (0x4acd30 -> 0x4ac2b0) with the fields
                    // freevehicle left (turret, body tilt, steer, suspension travel); its wheels are still placed on the ground.
                    // Vehicle turret (cgame 0x4ac2b0 bone controls on tag_turret / tag_barrel; es+0x70 pitch, es+0x74 yaw, lerped).
                    // TODO(spec): [bone control order unproven] which control gets the pitch and which the yaw is a hypothesis (yaw on tag_turret, pitch on tag_barrel).
                    const Scene::CpuModel* vm = sceneCpuModel(scene, dev, vfs, m.asString());
                    if (!vm) continue;
                    lightBase();
                    float tp = e->vehicle ? e->vehicle->turretPitch : corpse->turretPitch, ty = e->vehicle ? e->vehicle->turretYaw : corpse->turretYaw;
                    const float bodyPitch = e->vehicle ? e->vehicle->joltPitch : corpse->bodyPitch, bodyRoll = e->vehicle ? e->vehicle->joltRoll : corpse->bodyRoll;
                    const float travel = e->vehicle ? e->vehicle->info->suspensionTravel : corpse->travel, steer = e->vehicle ? e->vehicle->steerAngle : corpse->steer;
                    if (auto pt = prevTurret.find(e->number); pt != prevTurret.end()) {
                        tp = pt->second.first + angleDelta(tp, pt->second.first) * lerpFrac;
                        ty = pt->second.second + angleDelta(ty, pt->second.second) * lerpFrac;
                    }
                    std::vector<assets::BoneControl> ctl;
                    for (size_t bi = 0; bi < vm->parts.bones.size(); ++bi) {
                        const std::string& n = vm->boneKeys[bi];
                        if (n == "tag_body") ctl.push_back({int(bi), assets::anglesQuat(bodyPitch, 0, bodyRoll), {0, 0, 0}});
                        else if (n == "tag_turret") ctl.push_back({int(bi), assets::anglesQuat(0, ty, 0), {0, 0, 0}});
                        else if (n == "tag_barrel") ctl.push_back({int(bi), assets::anglesQuat(tp, 0, 0), {0, 0, 0}});
                    }
                    // Script-animated vehicles (the flak88 firing recoil) are drawn at the client-frame anim time like actors (0x4afb70
                    // advances the DObj of every entity per client frame), not at the last 20 Hz server frame.
                    assets::XPose vpose;
                    if (auto pa = prevAnim.find(e->number); e->anim && pa != prevAnim.end() && lerpFrac < 1.0f)
                        vpose = game::clientAnimState(pa->second, lerpFrac).pose(vm->parts);
                    else
                        vpose = e->anim ? e->anim->pose(vm->parts) : assets::bindPose(vm->parts);
                    // Wheel suspension (cgame 0x4ac2b0): each wheel bone is moved to the ground under it.
                    if (world)
                        for (const auto& wc : game::vehicleWheelControls(world->collision(), vm->parts, vpose, {ov[0], ov[1], ov[2]},
                                                                         {av[0], av[1], av[2]}, travel, steer, e->number))
                            ctl.push_back(wc);
                    const assets::XPose drawnPose = assets::applyControls(vm->parts, vpose, ctl);
                    DrawItem it = base;
                    it.model = skinLod(e->number, m.asString(), m.asString(), *vm, drawnPose, entityLodDist);
                    if (it.model) items.push_back(it);
                    {
                        // Vehicle flash / fx tags from the drawn pose (lerped turret controls, jolt, wheels) like actors and turrets:
                        // 0x48abb0 reads the client entity and skeleton for every entity type (World::vehicleTagPosition is the
                        // server-side position only).
                        BoneMap vbones;
                        addBones(vbones, *vm, drawnPose);
                        recordDrawnTags(e->number, vbones, {ov[0], ov[1], ov[2]}, {av[0], av[1], av[2]});
                    }
                    continue;
                }
                // Actors and animated script_models (drones: spawn("script_model") + useanimtree + attach head/gun, maps/_drones.gsc) are
                // skinned with the blended pose and carry their attachments.
                if (e->isActor || ((e->anim || !e->attachments.empty()) && !e->turret)) {
                    // Animated: skin the body with the blended pose and attach head/helmet/etc.
                    static const bool kcTrace = std::getenv("IW2_KILLCAM_TRACE") != nullptr;
                    const Scene::CpuModel* body = sceneCpuModel(scene, dev, vfs, m.asString());
                    bool vis = noCull;
                    if (!vis && body) {
                        std::vector<std::pair<const float*, const float*>> bounds{{body->headerMins, body->headerMaxs}};
                        for (const auto& at : e->attachments)
                            if (const Scene::CpuModel* am = sceneCpuModel(scene, dev, vfs, at.model)) bounds.push_back({am->headerMins, am->headerMaxs});
                        if (const std::string wm = world->mpPlayerWeaponModel(*e); !wm.empty())
                            if (const Scene::CpuModel* wmodel = sceneCpuModel(scene, dev, vfs, wm)) bounds.push_back({wmodel->headerMins, wmodel->headerMaxs});
                        vis = entityVisible(bounds, ov);
                    }
                    if (kcTrace && ((e->isPlayer && world->mpKillcamSwapped()) || (netKillcam.active && e->obj->get("$deathanim").isDefined())))
                        log::tracef("killcam", "kctrace draw t=%lld ent=%d org=%.1f,%.1f,%.1f vis=%d body=%d anim=%d model=%s\n", static_cast<long long>(world->timeMs()), e->number, // [server time]
                                    double(ov[0]), double(ov[1]), double(ov[2]), int(vis), int(body != nullptr), int(e->anim != nullptr), m.asString().c_str());
                    bool rtOnlyEntity = false; // stage 5: behind the camera, near: for the ray tracing only
                    if (!vis && renderer.rtWantsBeyondView() && game::withinRtBeyondViewRange(ov[0] - viewCam.pos.x, ov[1] - viewCam.pos.y, ov[2] - viewCam.pos.z))
                        vis = rtOnlyEntity = true;
                    if (!vis) continue; // anim state already stepped
                    if (!body) continue;
                    struct MarkRtOnly { // the entity's items (body, attachments) are marked at the end of this branch, whichever way it leaves
                        std::vector<DrawItem>& v; size_t from; bool on;
                        ~MarkRtOnly() { if (on) for (size_t i = from; i < v.size(); ++i) v[i].rtOnly = true; }
                    } markRtOnly{items, items.size(), rtOnlyEntity};
                    lightBase();
                    assets::XPose pose;
                    const game::AnimState* animNow = e->anim.get();
                    std::optional<game::AnimState> tmpAnim;
                    if (auto pa = prevAnim.find(e->number); e->anim && pa != prevAnim.end() && lerpFrac < 1.0f) {
                        // No notifies: they already fired in the server frame. A player's weights go from the frame's start to its end (a
                        // gunner's pose mix is set per server frame, game::clientAnimStateBetween).
                        tmpAnim.emplace(e->isPlayer ? game::clientAnimStateBetween(pa->second, *e->anim, lerpFrac) : game::clientAnimState(pa->second, lerpFrac));
                        animNow = &*tmpAnim;
                        pose = tmpAnim->pose(body->parts);
                    } else {
                        pose = e->anim ? e->anim->pose(body->parts) : assets::bindPose(body->parts);
                    }
                    pose = world->leanedPose(*e, body->parts, pose); // a leaning client's body (docs/spec/mp-players.md "Lean and torso controls")
                    // Prone tilt (cgame 0x4c1cc0 / 0x4c1b90): a DObj control on tag_origin, rotation pitch (0x423970) times
                    // roll (0x423a10, corpse blend only) = anglesQuat(pitch, 0, roll), lift on z. The fraction uses cg.time,
                    // which lies between the two snapshots it interpolates (0x4a4c10): the effect time below.
                    const int64_t cgTime = cgNowMs();
                    static const bool noTilt = std::getenv("IW2_NO_PRONE_TILT") != nullptr;
                    if (float tiltPitch = 0, tiltRoll = 0, tiltLift = 0; !noTilt && world->actorProneTilt(*e, cgTime, tiltPitch, tiltRoll, tiltLift)) {
                        for (size_t bi = 0; bi < body->parts.bones.size(); ++bi) {
                            if (body->boneKeys[bi] != "tag_origin") continue;
                            pose = assets::applyControls(body->parts, pose,
                                                         std::vector<assets::BoneControl>{{int(bi), assets::anglesQuat(tiltPitch, 0, tiltRoll), {0, 0, tiltLift}}});
                            break;
                        }
                    }
                    DrawItem it = base;
                    it.model = skinLod(e->number, m.asString(), m.asString(), *body, pose, entityLodDist);
                    if (it.model) items.push_back(it);
                    BoneMap bones;
                    addBones(bones, *body, pose);
                    for (const auto& at : e->attachments) {
                        const Scene::CpuModel* am = sceneCpuModel(scene, dev, vfs, at.model);
                        if (!am) continue;
                        // Facial bones (j_jaw, j_mouth_*, ...) exist only in the head parts and carry tracks in the full-body
                        // anims (animscripts/face.gsc): pose the attachment from the anim too.
                        std::optional<assets::XPose> animated;
                        if (animNow) animated = animNow->pose(am->parts);
                        const assets::XPose ap = attachmentPose(bones, *am, at.tag, animated ? &*animated : nullptr);
                        addBones(bones, *am, ap);
                        DrawItem ai = base;
                        ai.model = skinLod(e->number, at.model, at.model + "@" + at.tag, *am, ap, entityLodDist);
                        if (ai.model) items.push_back(ai);
                    }
                    // The weapon world model in a multiplayer client's hands (tag_weapon_right, docs/spec/mp-players.md).
                    if (const std::string wm = world->mpPlayerWeaponModel(*e); !wm.empty())
                        if (const Scene::CpuModel* wmodel = sceneCpuModel(scene, dev, vfs, wm)) {
                            const assets::XPose wp = attachmentPose(bones, *wmodel, "tag_weapon_right");
                            addBones(bones, *wmodel, wp);
                            DrawItem wi = base;
                            wi.model = skinLod(e->number, wm, wm + "@tag_weapon_right", *wmodel, wp, entityLodDist);
                            if (wi.model) items.push_back(wi);
                        }
                    recordDrawnTags(e->number, bones, {ov[0], ov[1], ov[2]}, {av[0], av[1], av[2]});
                    // IW2_GUNNER_DUMP: a drawn client on a turret, its drawn wrists against the gun's tag_weapon (docs/debug-flags.md).
                    if (static const bool gunnerDump = std::getenv("IW2_GUNNER_DUMP") != nullptr; gunnerDump && e->isPlayer)
                        if (const int gc = world->mpClientOfNumber(e->number); gc >= 0)
                            if (game::Entity* gt = world->mpTurretOf(gc)) {
                                game::Vec3 grip{};
                                const Mat4 gm = entityTransform({ov[0], ov[1], ov[2]}, {av[0], av[1], av[2]});
                                auto wrist = [&](const char* n) {
                                    const auto b = bones.find(n);
                                    if (b == bones.end()) return game::Vec3{0, 0, 0};
                                    const auto& v = b->second.first;
                                    return game::Vec3{gm[0] * v[0] + gm[4] * v[1] + gm[8] * v[2] + gm[12], gm[1] * v[0] + gm[5] * v[1] + gm[9] * v[2] + gm[13],
                                                      gm[2] * v[0] + gm[6] * v[1] + gm[10] * v[2] + gm[14]};
                                };
                                // The gun as it is drawn (the turret's pitch and yaw lerped from the frame before, as the turret model below).
                                float gunPitch = gt->turret ? gt->turret->pitch : 0.0f, gunYaw = gt->turret ? gt->turret->yaw : 0.0f;
                                const float livePitch = gunPitch, liveYaw = gunYaw;
                                if (auto pt = prevTurret.find(gt->number); gt->turret && pt != prevTurret.end()) {
                                    gunPitch = pt->second.first + angleDelta(gunPitch, pt->second.first) * lerpFrac;
                                    gunYaw = pt->second.second + angleDelta(gunYaw, pt->second.second) * lerpFrac;
                                    gt->turret->pitch = gunPitch;
                                    gt->turret->yaw = gunYaw;
                                }
                                const bool gripOk = world->entityTagPosition(gt->number, "tag_weapon", grip);
                                if (gt->turret) gt->turret->pitch = livePitch, gt->turret->yaw = liveYaw;
                                if (gripOk) {
                                    const game::Vec3 l = wrist("j_wrist_le"), r = wrist("j_wrist_ri"), h = wrist("j_head");
                                    std::printf("gunnerdraw client %d origin %.3f %.3f %.3f yaw %.3f grip %.3f %.3f %.3f wristL %.3f wristR %.3f headZ %.3f turretYaw %.3f pitch %.3f legs %d us %lld dist %.1f\n", gc,
                                                double(ov[0]), double(ov[1]), double(ov[2]), double(av[1]), double(grip[0]), double(grip[1]), double(grip[2]),
                                                double(std::hypot(l[0] - grip[0], l[1] - grip[1], l[2] - grip[2])), double(std::hypot(r[0] - grip[0], r[1] - grip[1], r[2] - grip[2])),
                                                double(h[2] - ov[2]), double(gunYaw), double(gunPitch), world->mpTurretPoseNode(gc),
                                                static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()),
                                                double(entityLodDist));
                                }
                            }
                    continue;
                }
                if (e->turret) {
                    // Turrets are posed by their bone controls (cgame 0x4ab0d0): the turret's pitch and yaw relative
                    // to its angles; the player's turret follows the view (view angles − base, already clamped).
                    const Scene::CpuModel* tm = sceneCpuModel(scene, dev, vfs, m.asString());
                    if (!tm) continue;
                    lightBase();
                    float tp = e->turret->pitch, ty = e->turret->yaw;
                    if (auto pt = prevTurret.find(e->number); pt != prevTurret.end()) { // CG_CalcEntityLerpPositions-style smoothing
                        tp = pt->second.first + angleDelta(tp, pt->second.first) * lerpFrac;
                        ty = pt->second.second + angleDelta(ty, pt->second.second) * lerpFrac;
                    }
                    if (world->playerOnTurret() && e->turret->owner == world->player()->obj && playerTurretPose) {
                        tp = playerTurretPose->first;
                        ty = playerTurretPose->second;
                    }
                    const bool followed = followTurretPose.frame == renderFrameNo && followTurretPose.entity == e->number;
                    if (followed) { // the followed client's turret: the shown view's aim
                        tp = followTurretPose.pitch;
                        ty = followTurretPose.yaw;
                    }
                    static const bool kcTurretTrace = std::getenv("IW2_KILLCAM_TRACE") != nullptr;
                    if (kcTurretTrace && (world->mpKillcamSwapped() || netKillcam.active || followed))
                        log::tracef("killcam", "kctrace turret t=%lld lerp=%.2f ent=%d followed=%d aim=%.3f,%.3f state=%.3f,%.3f\n",
                                    static_cast<long long>(world->timeMs()), double(lerpFrac), e->number, int(followed), double(tp), double(ty), // [server time]
                                    double(e->turret->pitch), double(e->turret->yaw));
                    // Multiplayer: the gun's idle / fire animation under the controls, stepped on the render clock (the patch 1.3 MP
                    // executable 0x4cc3d0, 0x4cfbb0; docs/spec/turrets.md "The gun's own animation").
                    const std::optional<assets::XPose> tanim = world->turretDrawPose(*e, tm->parts, tp, ty, cgNowMs());
                    const assets::XPose tpose =
                        tanim ? *tanim : assets::controlledPose(tm->parts, game::World::turretBoneControls(tm->parts, tp, ty, e->turret->drop));
                    DrawItem it = base;
                    it.model = skinLod(e->number, m.asString(), m.asString(), *tm, tpose, entityLodDist);
                    if (it.model) items.push_back(it);
                    {
                        BoneMap tbones;
                        addBones(tbones, *tm, tpose);
                        recordDrawnTags(e->number, tbones, {ov[0], ov[1], ov[2]}, {av[0], av[1], av[2]});
                    }
                    continue;
                }
                const GpuModel* gm = sceneModel(scene, dev, vfs, m.asString());
                if (!gm) continue;
                bool rtOnlyModel = false;
                if (!entityVisible({{gm->headerMins, gm->headerMaxs}}, ov)) {
                    if (!renderer.rtWantsBeyondView() || !game::withinRtBeyondViewRange(ov[0] - viewCam.pos.x, ov[1] - viewCam.pos.y, ov[2] - viewCam.pos.z))
                        continue;
                    rtOnlyModel = true; // stage 5: for the ray tracing only
                }
                lightBase();
                DrawItem it = base;
                it.model = gm;
                it.rtOnly = rtOnlyModel;
                items.push_back(it);
            }
            skinBatch.run();
            // Effects after the entities: bolted world effects follow this frame's drawn tags (recordDrawnTags).
            playWorldFx();
            fxSystem.viewRight = {fxRight.x, fxRight.y, fxRight.z};
            fxSystem.viewUp = {fxUp.x, fxUp.y, fxUp.z};
            for (const auto& d : fxSystem.takeDecals(cgNowMs()))
                scene.marks.impactMark(d.material, d.origin, d.dir, d.rotation, d.rgba, d.size, cgNowMs());
            if (const GpuModel* mm = marksModel(scene, dev, up, vfs)) {
                DrawItem it;
                it.model = mm;
                it.transform = kIdentity;
                it.ambient[0] = it.ambient[1] = it.ambient[2] = 1.0f;
                it.sunVisibility = 0;
                items.push_back(it);
                scene.marks.markDrawn(cgNowMs()); // TODO(spec): [view cull not read] the per-mark view cull (0x486e30)
            }
            // Effects are evaluated at the drawn time (cg.time in the original, per client frame): the server time minus the one
            // frame the drawn state lags plus the interpolation fraction, so particles move smoothly instead of at 20 Hz.
            const int64_t fxNow = fxTime();
            auto fxSprites = fxSystem.sprites(fxNow);
            game::sortFxSpritesBackToFront(fxSprites, viewCam.pos, viewCam.forward());
            if (std::getenv("IW2_FX_DEBUG"))
                for (size_t i = 0; i < fxSprites.size(); i += std::max<size_t>(1, fxSprites.size() / 12)) {
                    const auto& d = fxSprites[i];
                    std::cerr << "fx sprite " << i << "/" << fxSprites.size() << " " << d.shader << " pos " << d.position[0] << "," << d.position[1] << ","
                              << d.position[2] << " size " << d.size << " rgba " << d.rgba[0] << "," << d.rgba[1] << "," << d.rgba[2] << "," << d.rgba[3] << "\n";
                }
            if (!world->mpLocalInKillcam()) world->setFxSightBlockers(fxSystem.sightBlockers());
            // Emitter models (shell casings, 0x48d7d0): static xmodels at the particle position and angles.
            for (const auto& fm : fxSystem.models()) {
                const GpuModel* gm = sceneModel(scene, dev, vfs, fm.model);
                if (!gm) continue;
                DrawItem it;
                it.model = gm;
                it.transform = entityTransform({fm.pos[0], fm.pos[1], fm.pos[2]}, {fm.angles[0], fm.angles[1], fm.angles[2]}, fm.scale);
                if (fm.hasAxes) { // relative Emitter: world axis rows from the tag
                    const float k = fm.scale;
                    it.transform = {fm.axes[0][0] * k, fm.axes[0][1] * k, fm.axes[0][2] * k, 0, fm.axes[1][0] * k, fm.axes[1][1] * k, fm.axes[1][2] * k, 0,
                                    fm.axes[2][0] * k, fm.axes[2][1] * k, fm.axes[2][2] * k, 0, fm.pos[0], fm.pos[1], fm.pos[2], 1};
                }
                it.ambient[0] = it.ambient[1] = it.ambient[2] = 1.0f;
                it.sunVisibility = 0;
                items.push_back(it);
            }
            bool outdoorFeather = false; // zfeather_outdoor sprites read "$outdoor" too
            {
                std::set<std::string> seen;
                for (const auto& sp : fxSprites)
                    if (!outdoorFeather && seen.insert(sp.shader).second) outdoorFeather = sceneMaterial(scene, dev, up, vfs, sp.shader).fxKind == 3;
            }
            if ((!fxSystem.clouds().empty() || outdoorFeather) && world && !scene.outdoor.valid()) {
                // The renderer builds "$outdoor" when the world loads (0x10020c80); here on the first cloud (it needs the
                // collision world). 0x100207f0: CM_BoxTrace with model 0, a point box, contents 0x2001.
                scene.outdoor.build([&](float x, float y, float top, float bottom) {
                    const game::TraceResult tr = world->collision().traceWorld({x, y, top}, {x, y, bottom}, {0, 0, 0}, {0, 0, 0}, 0x2001);
                    return top + (bottom - top) * tr.fraction;
                });
                if (const char* dump = std::getenv("IW2_OUTDOOR_DUMP")) { // 512 x 512 PGM of the outdoor image (row 0 = mins.y)
                    if (FILE* f = std::fopen(dump, "wb")) {
                        std::fprintf(f, "P5 512 512 255\n");
                        std::fwrite(scene.outdoor.image().data(), 1, scene.outdoor.image().size(), f);
                        std::fclose(f);
                    }
                }
                if (std::getenv("IW2_FX_DEBUG"))
                    std::cerr << "outdoor map bounds " << scene.outdoor.mins()[0] << "," << scene.outdoor.mins()[1] << "," << scene.outdoor.mins()[2] << " .. "
                              << scene.outdoor.maxs()[0] << "," << scene.outdoor.maxs()[1] << "," << scene.outdoor.maxs()[2] << "\n";
            }
            if (const GpuModel* cm = cloudModel(scene, dev, up, vfs, fxSystem.clouds(), fxRight, fxUp)) {
                DrawItem it;
                it.model = cm;
                it.effects = true;
                it.transform = kIdentity;
                it.ambient[0] = it.ambient[1] = it.ambient[2] = 1.0f;
                it.sunVisibility = 0;
                items.push_back(it);
            }
            if (std::getenv("IW2_FX_DEBUG"))
                for (const auto& c : fxSystem.clouds())
                    std::cerr << "fx cloud " << c.shader << " pos " << c.origin[0] << "," << c.origin[1] << "," << c.origin[2] << " size " << c.size << "\n";
            if (const GpuModel* fxm = spriteModel(scene, dev, up, vfs, fxSprites, fxRight, fxUp)) {
                DrawItem it;
                it.model = fxm;
                it.effects = it.fxOrdered = true;
                it.transform = kIdentity;
                it.ambient[0] = it.ambient[1] = it.ambient[2] = 1.0f;
                it.sunVisibility = 0;
                items.push_back(it);
            }
            up.flush();
            // stage 5: the items only the ray tracing sees go to their own list, so nothing else draws them
            for (DrawItem& it : items)
                if (it.rtOnly) renderer.rtExtraItems.push_back(it);
            items.erase(std::remove_if(items.begin(), items.end(), [](const DrawItem& it) { return it.rtOnly; }), items.end());
            return items;
        };
        // First-person weapon: hands and gun posed by the weapon's current view-model animation and drawn in
        // camera space. The gun's root follows the hands' tag_weapon bone (inferred from the skeletons).
        game::PlayerWeapon pweapon;
        // EV_FIRE_WEAPON (0x4b7800): the flash, and the brass unless the weapon is boltAction (0x4b79d1: a bolt-action casing
        // comes out with event 0xa2 when the bolt is worked, PlayerWeapon::Event::EjectBrass).
        auto viewShot = [&]() {
            viewFlash->pending = true;
            if (pweapon.number("boltAction") == 0) viewFlash->brassPending = true;
        };
        game::ViewWeaponMotion vmMotion;
        game::RecoilKick recoil;
        int hostWeaponStatePrev = 0; // the host's weapon state of the previous frame (its offhand prepare event)
        unsigned turretJitterSeed = 12345; // turret view jitter RNG
        game::ViewShake viewShake; // cgame 0x4bf5e0 / 0x4bf700: MG42 fire and earthquake shake
        game::AimBlend aimBlend; // the view model aim layers' cross-fade (0x4b25e0)
        std::string aimBlendWeapon;
        game::ViewImpulses viewImp; // damage kick, landing dip
        int lastLandSeq = 0;
        int lastEventSeq = 0; // player-state events handled so far (ps.eventSeq)
        int netDeltaApplied[3] = {0, 0, 0}; // the server's delta_angles the view has turned by (ps+84)
        netgame::Predictor netPredictor; // network game: own-player prediction (docs/spec/net.md section 10)
        netgame::PredictedWeapon netPredictedWeapon; // network game: own weapon, counters and shots (docs/spec/net.md section 10)
        netgame::PredictedTurret netPredictedTurret; // network game: own map-turret fire (docs/spec/net.md section 10)
        int netWeaponSnapshot = -1; // the snapshot message the predicted weapon was last compared with
        netgame::AdsSpawnReset netAdsReset;
        std::pair<const net::GameClient*, int> netPredictorFor{nullptr, -1}; // the connection and gamestate it belongs to
        int64_t netDrawNowMs = 0; // the client time of the last prediction (correction decay)
        bool breathWeapon = false; // the equipped weapon has a scope reticle and is not an item (hold-breath weapons, 0x4dd350)
        game::V3 gunBobAngles{0, 0, 0}; // cgame 0x4b4a90
        game::V3 rawGunBob{0, 0, 0}, rawGunBobPrev{0, 0, 0}; // 0xf79940..48 as stored by 0x4b4a90 (no reticle factor); 0x4ae210 sees last frame's
        // The command's weapon (cg.weaponSelect): follows the scripts' weapon changes (switchtoweapon, giveweapon set
        // $weapon) and weapnext; PM_Weapon in PlayerWeapon drops the old one and raises it, then $weapon follows.
        std::string weaponSelect, weaponWritten, prevSelect;
        netgame::NetWeaponSelection netWeaponSelection;
        game::HealthOverlay healthOverlay; // the MP low-health overlay (ownerdraw 109)
        int healthOverlayPm = -1;          // pm_type of the previous frame (a spawn resets the overlay) // network client: when the selection follows the server (syncWeapon)
        int healthOverlayResets = 0;       // World::mpRespawnResets seen (a respawn or a killcam's identity change resets the overlay)
        game::KillcamListener killcamListener; // the sound listener follows the killcam camera (src/game/killcamlistener.h)
        auto syncWeapon = [&]() {
            if (!world || !world->player()) return;
            pweapon.lookup = [&](const std::string& n) { return world->weapon(n); };
            pweapon.mpAnimRates = world->multiplayer(); // the MP client scales action anims to their weapon times (weapons.md)
            pweapon.animLength = [&](const std::string& n) {
                const assets::XAnim* an = n.empty() ? nullptr : viewAnim(vfs, n);
                return an && !an->looping ? an->length() : 0.0f;
            };
            pweapon.aliasLoaded = [&](const std::string& n) { return aliases.exists(n); };
            pweapon.animSpan = [&](const std::string& n) -> std::optional<std::pair<int, float>> {
                const assets::XAnim* an = n.empty() ? nullptr : viewAnim(vfs, n);
                if (!an) return std::nullopt;
                return std::make_pair(an->keyCount() - 1, float(an->frameRate));
            };
            pweapon.findOffhand = [&](const std::string& cls) { return world->playerOffhandFor(cls); };
            pweapon.binocularDef = [&]() { return world->binocularWeapon(); };
            // The weapon's clip and stock are the player state's (clip by clipName, stock by ammoName; the inventory): only for owned
            // weapons, so a weapon that was just dropped or swapped never writes its old counters back.
            auto wfield = [&](const std::string& w, const char* key) -> std::string {
                const auto* d = world->weapon(w);
                if (!d) return {};
                const auto it = d->find(key);
                return it == d->end() ? std::string() : it->second;
            };
            pweapon.readAmmo = [&, wfield](const std::string& n) -> std::optional<std::pair<int, int>> {
                if (!world || !world->player()) return std::nullopt;
                game::Inventory& inv = world->inventory(*world->player());
                std::string k = n;
                for (char& ch : k) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                if (!inv.owned.count(k)) return std::nullopt;
                return std::make_pair(inv.clip[wfield(k, "clipname")], inv.ammo[wfield(k, "ammoname")]);
            };
            pweapon.writeAmmo = [&, wfield](const std::string& n, int clip, int stock) {
                if (!world || !world->player()) return;
                game::Inventory& inv = world->inventory(*world->player());
                std::string k = n;
                for (char& ch : k) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                if (!inv.owned.count(k)) return;
                inv.clip[wfield(k, "clipname")] = clip;
                inv.ammo[wfield(k, "ammoname")] = stock;
            };
            if (world->player()->obj->get("$weapontaken").truthy()) {
                world->player()->obj->set("$weapontaken", script::Value());
                pweapon.weaponTaken();
            }
            const script::Value w = world->player()->obj->get("$weapon");
            // No weapon ("none", ps weapon 0) means nothing in hand, as at the start of moscow (only the potato).
            std::string name = w.isString() && !w.asString().empty() && w.asString() != "none" ? w.asString() : std::string();
            if (const char* forced = std::getenv("IW2_WEAPON")) name = forced; // debug override
            // A network client: the snapshots carry the server's weapon, which lags behind this client's own change, so it is
            // no scripted change; the selection follows the server command `a` and, at a spawn, the player state's weapon
            // (docs/spec/net.md section 10 "Weapon selection").
            if (netClient) {
                if (const net::ClientSnapshot* s0 = netClient->latest())
                    netWeaponSelection.snapshot(netgame::readPs(s0->ps).pmType, netClient->gamestates, name,
                                                world->inventory(*world->player()).owned, weaponSelect);
                weaponWritten = name;
            } else if (game::takeScriptedWeapon(name, weaponWritten)) {
                weaponSelect = name; // a respawn's same weapon too
            }
            if (!pweapon.equipped() && !pweapon.holstered()) // the first weapon is in hand at once
                if (const auto* def = world->weapon(weaponSelect)) pweapon.equip(weaponSelect, *def);
        };
        auto writeWeapon = [&]() {
            if (!world || !world->player() || !game::writesHeldWeapon(pweapon, weaponSelect)) return;
            world->player()->obj->set("$weapon", script::Value(pweapon.name()));
            weaponWritten = pweapon.name();
        };
        // The gun's rotation relative to the view: sway and rotation offsets (0x4b51a0, 0x4b5730), gun bob (0x4b4d10), gun kick (0x4b5d10).
        auto gunRelativeAngles = [&]() {
            auto rt = vmMotion.rot();
            const auto gk = recoil.gunKick();
            for (size_t k = 0; k < 3; ++k) rt[k] += gunBobAngles[k] + gk[k];
            return rt;
        };
        // One source for the first-person weapon poser (docs/spec/mp-hud.md "The recorded view state"): the client's own
        // weapon (pweapon with its motion, aim-blend, bob and recoil state) or the killcam's followed weapon (the recorded view
        // state with the killcam rig's own motion, aim-blend, bob and recoil state). Both are posed by poseViewWeapon.
        struct ViewWeaponSource {
            std::function<std::string(const char*)> field; // the view weapon's file fields (the offhand's during a throw)
            std::string handsName, gunName;               // xmodel paths
            std::string animName;                          // the action animation ("" bind pose)
            float animFrame = 0;                           // its frame (looping already applied)
            float adsFrac = 0;
            float aimUp = 0, aimDown = 0;                  // the aim layers' weights (game::AimBlend)
            game::V3 move{}, rot{};                        // the placement offsets: motion, plus gun bob and gun kick in rot
            std::shared_ptr<ViewFlash> flash;              // the muzzle flash and brass tags and their pending plays
            int skinKey = -1;                              // the skinned-model cache key (-1 the own weapon, -2 the killcam's)
        };
        // The first-person weapon pass (0x4b69b0): hands and gun posed from the action animation and the two aim animations,
        // placed with the movement, sway, bob and kick offsets; the muzzle flash and the brass bolted to the gun's tags.
        auto poseViewWeapon = [&](std::vector<DrawItem>& items, const Camera& c, const ViewWeaponSource& s, bool drawn) { // drawn = 0x4b69b0's third argument (0 under the scope overlay)
            const Scene::CpuModel* hands = s.handsName.empty() ? nullptr : sceneCpuModel(scene, dev, vfs, s.handsName);
            const Scene::CpuModel* gun = s.gunName.empty() ? nullptr : sceneCpuModel(scene, dev, vfs, s.gunName);
            const assets::XAnim* an = s.animName.empty() ? nullptr : viewAnim(vfs, s.animName);
            // The view model's anim tree (0x4b2c90, 0x4b25e0): the current action animation (idle, fire, reload...) with
            // weight 1 and both aim animations: adsUpAnim at time = aim fraction, adsDownAnim at time = 1 - aim fraction,
            // their weights cross-fading over 0.5 s (game::AimBlend); all are children of the root, so the engine's calc
            // adds them and divides by the weight sum (docs/spec/xanim.md, "Blending").
            std::vector<assets::PoseLayer> layers;
            if (an) layers.push_back({an, s.animFrame, 1.0f});
            if (!std::getenv("IW2_VM_NOADS")) {
                for (const bool up : {true, false}) {
                    const float wgt = up ? s.aimUp : s.aimDown;
                    if (wgt <= 0) continue;
                    const float t = up ? s.adsFrac : 1.0f - s.adsFrac;
                    if (const assets::XAnim* ads = viewAnim(vfs, s.field(up ? "adsUpAnim" : "adsDownAnim")))
                        layers.push_back({ads, t * float(std::max(0, ads->numFrames - 1)), wgt});
                }
            }
            DrawItem base;
            if (!std::getenv("IW2_NO_DEPTH_HACK")) { base.depthMax = 0.2f; base.zNear = 0.1f; } // TODO(spec): [flag writer not found] the cgame side that sets the 0x8 group flag for the view model; the projection _43 swap (0x1003e6a0)
            // Stance, movement and aiming offsets (forward, right, up; pitch, yaw, roll) from ViewWeaponMotion, the gun bob (0x4b4d10)
            // and the gun kick (0x4b5d10) already in the source's rotation; the position in camera-relative space (relTransform).
            const game::V3& mv = s.move;
            const game::V3& rt = s.rot;
            const Vec3 vmFwd = c.forward(), vmRight = c.right(), vmUp = cross(vmRight, vmFwd);
            const auto vmOff = game::viewModelOffset({vmFwd.x, vmFwd.y, vmFwd.z}, {vmRight.x, vmRight.y, vmRight.z}, {vmUp.x, vmUp.y, vmUp.z},
                                                     {mv[0], mv[1], mv[2]});
            base.transform = entityTransform(c.pos + Vec3{vmOff[0], vmOff[1], vmOff[2]}, {c.pitch + rt[0], c.yaw + rt[1], rt[2]});
            base.relTransform = entityTransform({vmOff[0], vmOff[1], vmOff[2]}, {c.pitch + rt[0], c.yaw + rt[1], rt[2]});
            if (const char* dbg = std::getenv("IW2_VIEWMODEL_DEBUG")) {
                // Debug: show the view model from outside, `dist` units ahead, turned by `yaw` degrees.
                float dist = 40, turn = 180;
                std::sscanf(dbg, "%f,%f", &dist, &turn);
                base.transform = entityTransform(c.pos + c.forward() * dist, {0, c.yaw + turn, 0});
                base.relTransform = entityTransform(c.forward() * dist, {0, c.yaw + turn, 0});
            }
            assets::LightGridCoeffs lc;
            float sun = 1.0f;
            if (scene.grid && scene.grid->sample({c.pos.x, c.pos.y, c.pos.z}, lc, sun)) {
                const auto l = assets::LightGrid::evaluate(lc, {0, 0, 1});
                base.ambient[0] = l[0]; base.ambient[1] = l[1]; base.ambient[2] = l[2];
                base.sunVisibility = sun;
                storeProbe(base, lc);
            }
            Uploader up(dev, false);
            BoneMap bones;
            if (hands) {
                const assets::XPose hp = an ? assets::blendPose(hands->parts, layers) : assets::bindPose(hands->parts);
                addBones(bones, *hands, hp);
                DrawItem it = base;
                it.model = skinModel(scene, dev, up, s.skinKey, s.handsName, *hands, hp);
                if (it.model) items.push_back(it);
            }
            if (gun) {
                assets::XPose gp = an ? assets::blendPose(gun->parts, layers) : assets::bindPose(gun->parts);
                if (const auto tw = bones.find("tag_weapon"); tw != bones.end()) {
                    for (size_t i = 0; i < gp.position.size(); ++i) {
                        const auto o = assets::rotate(tw->second.second, gp.position[i]);
                        gp.position[i] = {tw->second.first[0] + o[0], tw->second.first[1] + o[1], tw->second.first[2] + o[2]};
                        gp.rotation[i] = assets::multiply(tw->second.second, gp.rotation[i]);
                    }
                }
                DrawItem it = base;
                it.model = skinModel(scene, dev, up, s.skinKey, s.gunName, *gun, gp);
                if (it.model) items.push_back(it);
                if (s.flash) {
                    const std::shared_ptr<ViewFlash>& vf = s.flash;
                    BoneMap gunBones;
                    addBones(gunBones, *gun, gp);
                    const auto tf = gunBones.find("tag_flash");
                    vf->valid = tf != gunBones.end();
                    if (vf->valid) {
                        const auto& m = base.transform; // columns: forward, left, up, origin (entityTransform)
                        const auto& q = tf->second.first;
                        for (int k = 0; k < 3; ++k) vf->pos[size_t(k)] = q[0] * m[size_t(k)] + q[1] * m[size_t(4 + k)] + q[2] * m[size_t(8 + k)] + m[size_t(12 + k)];
                        // The tag's own axes (0x48abb0 gives the attachment's origin AND axis rows, used as the effect axes by 0x485479):
                        // the bone rotation applied to x / y / z, then the view model's rotation.
                        auto tagAxes = [&](const assets::Quat& rq) {
                            game::FxAxes ax{};
                            for (int a = 0; a < 3; ++a) {
                                std::array<float, 3> e{0, 0, 0};
                                e[size_t(a)] = 1;
                                const auto r = assets::rotate(rq, e);
                                for (int k = 0; k < 3; ++k) ax[size_t(a)][size_t(k)] = r[0] * m[size_t(k)] + r[1] * m[size_t(4 + k)] + r[2] * m[size_t(8 + k)];
                            }
                            return ax;
                        };
                        vf->axes = tagAxes(tf->second.second);
                        if (std::getenv("IW2_FX_DEBUG"))
                            std::cerr << "view flash tag axes f " << vf->axes[0][0] << "," << vf->axes[0][1] << "," << vf->axes[0][2]
                                      << " model f " << m[0] << "," << m[1] << "," << m[2] << "\n";
                        if (std::getenv("IW2_FX_DEBUG")) std::cerr << "view flash tag " << vf->pos[0] << "," << vf->pos[1] << "," << vf->pos[2] << " pending " << vf->pending << " fx \"" << s.field("viewFlashEffect") << "\"\n";
                        // CG_EjectWeaponBrass (0x4b7730) for the local client: shellEjectEffect bolted on the view weapon's tag_brass.
                        const auto tb = gunBones.find("tag_brass");
                        vf->brassValid = tb != gunBones.end();
                        if (vf->brassValid) {
                            const auto& qb = tb->second.first;
                            for (int k = 0; k < 3; ++k) vf->brassPos[size_t(k)] = qb[0] * m[size_t(k)] + qb[1] * m[size_t(4 + k)] + qb[2] * m[size_t(8 + k)] + m[size_t(12 + k)];
                            vf->brassAxes = tagAxes(tb->second.second);
                        }
                        if (vf->brassPending && world) {
                            vf->brassPending = false;
                            const std::string path = s.field("shellEjectEffect");
                            if (vf->brassValid && !path.empty() && path != "none") {
                                auto bolt = std::make_shared<game::FxBolt>([vf](game::FxTag& o) { // tag_brass origin + axes (0x48abb0)
                                    o.origin = vf->brassPos;
                                    o.axes = vf->brassAxes;
                                    o.hasAxes = true;
                                    return vf->brassValid;
                                });
                                const game::FVec f{m[0], m[1], m[2]}, l{m[4], m[5], m[6]}, u{m[8], m[9], m[10]};
                                fxSystem.playBolted(efx(path), bolt, game::FxAxes{f, l, u}, fxTime() - (std::getenv("IW2_FX_MS") ? std::atoi(std::getenv("IW2_FX_MS")) : 0));
                            }
                        }
                        if (vf->pending && world) {
                            const bool play = game::consumeViewFlash(vf->pending, drawn); // cleared in every posed frame (0x4b6c13), played only when drawn (0x4b6c37)
                            const std::string path = s.field("viewFlashEffect");
                            if (play && !path.empty()) {
                                auto bolt = std::make_shared<game::FxBolt>([vf](game::FxTag& o) { // tag_flash origin + axes (0x48abb0)
                                    o.origin = vf->pos;
                                    o.axes = vf->axes;
                                    o.hasAxes = true;
                                    return vf->valid;
                                });
                                const game::FVec f{m[0], m[1], m[2]}, l{m[4], m[5], m[6]}, u{m[8], m[9], m[10]};
                                fxSystem.playBolted(efx(path), bolt, game::FxAxes{f, l, u}, fxTime() - (std::getenv("IW2_FX_MS") ? std::atoi(std::getenv("IW2_FX_MS")) : 0)); // IW2_FX_MS: debug age
                            }
                        }
                    }
                }
            }
            up.flush();
        };
        // The client's own view weapon through the shared poser.
        auto addViewModel = [&](std::vector<DrawItem>& items, const Camera& c, bool drawn = true) {
            if (!pweapon.equipped() && !pweapon.binocularsUp()) return; // binoculars also with the hand weapon holstered (vehicle)
            ViewWeaponSource s;
            s.field = [&](const char* k) { return pweapon.field(k); };
            // MP: the hands the player's character script set (setviewmodel, docs/spec/weapons.md "Multiplayer hands model").
            s.handsName = pweapon.handModel();
            if (world && world->multiplayer() && !pweapon.binocularsUp() && world->player())
                if (const script::Value vmv = world->player()->obj->get("$viewmodel"); vmv.isString())
                    s.handsName = game::viewHandsModel(true, vmv.asString(), s.handsName);
            s.gunName = pweapon.gunModel();
            s.animName = pweapon.anim();
            if (const assets::XAnim* an = viewAnim(vfs, s.animName)) {
                const float last = float(std::max(0, an->numFrames - 1));
                const float f = pweapon.animTime() * pweapon.animRate() * float(an->frameRate); // MP: the slot rate (weapons.md)
                s.animFrame = pweapon.animLoops() && last > 0 ? std::fmod(f, last) : std::min(f, last);
                if (std::getenv("IW2_VM_TRACE")) log::Trace("vm") << "vm anim " << s.animName << " frame " << s.animFrame << "/" << an->numFrames << " t " << pweapon.animTime() << " hands '" << s.handsName << "' gun '" << s.gunName << "'\n";
            }
            if (const char* forced = std::getenv("IW2_VM_ANIM")) { // debug: "anim,frame"
                std::string spec = forced;
                const auto comma = spec.find(',');
                if (viewAnim(vfs, spec.substr(0, comma))) {
                    s.animName = spec.substr(0, comma);
                    s.animFrame = comma == std::string::npos ? 0.0f : std::stof(spec.substr(comma + 1));
                }
            }
            s.adsFrac = pweapon.adsFrac();
            s.aimUp = aimBlend.up();
            s.aimDown = aimBlend.down();
            s.move = vmMotion.move();
            s.rot = vmMotion.rot();
            for (int k = 0; k < 3; ++k) s.rot[size_t(k)] += gunBobAngles[size_t(k)]; // 0x4b4d10
            {
                const auto gk = recoil.gunKick(); // 0x4b5d10
                for (int k = 0; k < 3; ++k) s.rot[size_t(k)] += gk[size_t(k)];
            }
            s.flash = viewFlash;
            s.skinKey = -1;
            poseViewWeapon(items, c, s, drawn);
        };
        // r_enhPlayerShadow (our own design, docs/render-enhanced.md "Player shadow"): the player's shadow-only body. game::PlayerShadowBody
        // (src/game/playershadowbody.h) poses it from the player's state with the multiplayer anim tree and mp/playeranim.script, in
        // render time; it is placed at the eye's ground point and handed to the renderer's shadowOnlyItems: the sun cascades and
        // the ray tracing see it, no view pass draws it.
        struct ShadowBodyInput {
            Vec3 ground{};        // the origin under the eye
            float yaw = 0, pitch = 0;
            float vx = 0, vy = 0; // the horizontal velocity
            int viewHeightTarget = 60;
            int64_t renderMs = 0; // the client render clock of this frame (cgNowMs)
            bool excluded = false; // dead, spectating or in the killcam
        };
        struct ShadowBodyState {
            bool scriptLoaded = false;
            std::unique_ptr<game::PlayerAnimScript> script;
            std::map<std::string, std::string> mpAnimType; // weapon -> the multiplayer weapon file's playerAnimType
            uint64_t squadInstance = 0;                    // single player: the level instance the squad's uniform was looked up for
            std::optional<game::PlayerBodyModels> squadModels;
            // What belongs to a level instance goes (the pose state points into its animation data); the script and the weapon
            // files' types are the game files' and stay.
            void dropLevel() { squadInstance = 0, squadModels.reset(); } // the body itself goes with the level caches
        };
        ShadowBodyState shadowBody;
        // The body's state for this frame (the stepped animation), false when it is off: on a turret, in a vehicle, linked, dead.
        auto updateShadowBody = [&](const ShadowBodyInput& in) -> bool {
            ShadowBodyState& b = shadowBody;
            const bool off = !world || !renderer.enh.enabled || !renderer.enh.playerShadow;
            if (!b.scriptLoaded) {
                b.scriptLoaded = true;
                if (const auto bytes = vfs.read("mp/playeranim.script")) {
                    auto sc = std::make_unique<game::PlayerAnimScript>();
                    if (sc->parse(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()))) b.script = std::move(sc);
                }
            }
            if (!world || !b.script) return false;
            game::PlayerShadowBody& body = levelCaches.shadowBody.get(*world, *b.script) /* keyed by the level instance, not the World's address */;
            game::PlayerShadowInput pi;
            if (world) {
                pi.onTurret = world->playerOnTurret();
                pi.inVehicle = (world->playerPmFlags() & 0x20000) != 0;
                pi.linked = world->playerLinked();
                pi.dead = world->playerDeadWeaponless();
                pi.spectating = in.excluded;
            }
            pi.spectating |= off;
            pi.renderMs = in.renderMs;
            pi.viewHeightTarget = in.viewHeightTarget;
            pi.yaw = in.yaw, pi.pitch = in.pitch, pi.vx = in.vx, pi.vy = in.vy;
            // the weapon's anim type: its multiplayer file's (single-player files say "none"), else its class
            if (pweapon.equipped()) {
                pi.weapon = pweapon.name();
                auto mt = b.mpAnimType.find(pi.weapon);
                if (mt == b.mpAnimType.end()) {
                    std::string type;
                    if (const auto f = vfs.read("weapons/mp/" + pi.weapon + "_mp")) {
                        const std::string text(reinterpret_cast<const char*>(f->data()), f->size());
                        const std::string key = "\\playerAnimType\\";
                        if (const size_t at = text.find(key); at != std::string::npos) {
                            const size_t from = at + key.size();
                            type = text.substr(from, text.find('\\', from) - from);
                        }
                    }
                    mt = b.mpAnimType.emplace(pi.weapon, type).first;
                }
                pi.mpAnimType = mt->second;
                pi.weaponClass = pweapon.field("weaponClass");
            }
            pi.weaponState = pweapon.stateNumber(), pi.clip = pweapon.clip(), pi.adsFrac = pweapon.adsFrac(), pi.aiming = pweapon.viewAiming();
            return body.update(pi);
        };
        auto addShadowBody = [&](const ShadowBodyInput& in) {
            renderer.shadowOnlyItems.clear();
            if (!updateShadowBody(in)) return;
            ShadowBodyState& b = shadowBody;
            game::PlayerShadowBody& animBody = levelCaches.shadowBody.get(*world, *b.script) /* keyed by the level instance, not the World's address */; // updateShadowBody built it for this level instance
            const std::string weapon = pweapon.equipped() ? pweapon.name() : std::string();
            // the models: the multiplayer character with the player's view hands
            std::string hands = pweapon.handModel();
            if (world->multiplayer() && world->player())
                if (const script::Value vmv = world->player()->obj->get("$viewmodel"); vmv.isString()) hands = game::viewHandsModel(true, vmv.asString(), hands);
            game::PlayerBodyModels models = game::playerBodyForHands(hands);
            if (!world->multiplayer()) { // single player: the friendly squad's uniform (an allied actor's body model)
                if (b.squadInstance != world->instanceId()) {
                    b.squadInstance = world->instanceId(), b.squadModels.reset();
                    for (const auto& e : world->entities()) {
                        if (!e->isActor || e->obj->removed || e->obj->get("team").toString() != "allies") continue;
                        game::PlayerBodyModels sm;
                        if (game::playerBodyForSquadModel(e->obj->get("model").toString(), sm)) { b.squadModels = sm; break; }
                    }
                }
                if (b.squadModels) models = *b.squadModels;
            }
            const Scene::CpuModel* body = sceneCpuModel(scene, dev, vfs, models.body);
            if (!body) return;
            Uploader up(dev, false);
            DrawItem base;
            base.transform = entityTransform(in.ground, {0, in.yaw, 0});
            const assets::XPose pose = animBody.pose(body->parts);
            DrawItem it = base;
            it.model = skinModel(scene, dev, up, -3, models.body, *body, pose);
            if (it.model) renderer.shadowOnlyItems.push_back(it);
            BoneMap bones;
            addBones(bones, *body, pose);
            for (const std::string& m : {models.head, models.hat}) {
                const Scene::CpuModel* am = m.empty() ? nullptr : sceneCpuModel(scene, dev, vfs, m);
                if (!am) continue;
                const assets::XPose animated = animBody.pose(am->parts);
                const assets::XPose ap = attachmentPose(bones, *am, "", &animated);
                addBones(bones, *am, ap);
                DrawItem ai = base;
                ai.model = skinModel(scene, dev, up, -3, m, *am, ap);
                if (ai.model) renderer.shadowOnlyItems.push_back(ai);
            }
            if (!weapon.empty())
                if (const std::string wm = pweapon.field("worldModel"); !wm.empty()) {
                    const std::string wmPath = wm.rfind("xmodel/", 0) == 0 ? wm : "xmodel/" + wm;
                    if (const Scene::CpuModel* wmodel = sceneCpuModel(scene, dev, vfs, wmPath)) {
                        const assets::XPose wp = attachmentPose(bones, *wmodel, "tag_weapon_right");
                        DrawItem wi = base;
                        wi.model = skinModel(scene, dev, up, -3, wmPath, *wmodel, wp);
                        if (wi.model) renderer.shadowOnlyItems.push_back(wi);
                    }
                }
            up.flush();
        };
        // Killcam (docs/spec/mp-hud.md "Killcam", "The recorded view state"): the local killcam reads the followed client's
        // recorded view state from the archived frame, the network killcam from the followed player state the server sent;
        // both feed the killcam rig, the killcam's own copy of the first-person state the own view keeps (movement and sway
        // offsets, aim cross-fade, gun bob, recoil springs, muzzle flash), stepped once per rendered frame, and the shared
        // poser draws the killer's weapon from it. The camera takes the recorded eye and angles plus the rig's view kick,
        // view bob and the aim zoom, as the own view does.
        struct KillcamRig {
            bool active = false;
            game::World::MpKillcamView view;      // this frame's killcam view (the HUD, scope overlay and crosshair read it)
            game::ViewWeaponMotion motion;
            game::RecoilKick recoil;
            game::AimBlend aim;
            game::V3 gunBob{}, rawGunBob{}, rawGunBobPrev{};
            std::array<float, 2> bobAngles{0, 0};
            std::shared_ptr<ViewFlash> flash = std::make_shared<ViewFlash>();
            std::string weapon, viewWeapon, animKey; // the record last seen: a change restarts the animation clock
            int animMsSeen = -1;                      // the record's animation time last seen
            float animMs = 0;                         // the animation clock (advanced by the frame time between records)
            int fireCount = -1;                       // the followed client's shots already kicked and flashed
            int64_t lastTicks = -1;                   // SDL ticks of the last step
        } killcamRig;
        auto killcamField = [&](const std::string& weapon, const char* key) -> std::string {
            const auto* def = world ? world->weapon(weapon) : nullptr;
            if (!def) return std::string();
            std::string k = key; // weapon file keys are stored lower case
            for (char& ch : k) ch = char(std::tolower(static_cast<unsigned char>(ch)));
            const auto it = def->find(k);
            return it == def->end() ? std::string() : it->second;
        };
        auto killcamNumber = [&](const std::string& weapon, const char* key) { return float(std::atof(killcamField(weapon, key).c_str())); };
#include "killcam_camera.inc" // killcamRigStep, killcamCamera
        // The killcam's scope overlay alpha (0x4bc8a0 on the copied player state): the followed weapon's overlay at the
        // recorded aim fraction; 0 without a killcam.
        auto killcamScopeAlpha = [&]() -> float {
            if (!killcamRig.active || killcamRig.view.onTurret()) return 0.0f; // on a turret 0x4bd760 draws no overlay
            const game::MpViewState& vs = killcamRig.view.view;
            const std::string& vw = vs.viewWeapon.empty() ? killcamRig.view.weapon : vs.viewWeapon;
            const std::string shader = killcamField(vw, "adsOverlayShader"), reticle = killcamField(vw, "adsOverlayReticle");
            if (shader.empty() && (reticle.empty() || reticle == "none")) return 0.0f;
            return game::scopeOverlayAlpha(true, vs.adsFrac, killcamNumber(vw, vs.adsHeld ? "adsZoomInFrac" : "adsZoomOutFrac"));
        };
        // The followed client's view weapon through the shared poser: the recorded animation at the rig's clock (the
        // idle loops), the recorded aim fraction with the rig's aim cross-fade, the rig's offsets, bob, kick and flash.
        auto addKillcamViewModel = [&](std::vector<DrawItem>& items, const Camera& c, const game::World::MpKillcamView& v) {
            const game::MpViewState& vs = v.view;
            const std::string& vw = vs.viewWeapon.empty() ? v.weapon : vs.viewWeapon;
            // A followed turret user has no view weapon: the view weapon pass stops with eFlags 0x300 (0x4b6d40), as for the
            // own turret use (docs/spec/mp-hud.md "A turret user in the killcam").
            if (v.onTurret() || !world->weapon(vw)) return;
            KillcamRig& r = killcamRig;
            ViewWeaponSource s;
            s.field = [&, vw](const char* k) { return killcamField(vw, k); };
            auto xm = [](std::string m) { return m.empty() || m.rfind("xmodel/", 0) == 0 ? m : "xmodel/" + m; };
            // The hands: the client's setviewmodel hands (as the own view, the character's hands also during a throw).
            s.handsName = xm(!v.hands.empty() ? v.hands : killcamField(vw, "handModel"));
            s.gunName = xm(killcamField(vw, "gunModel"));
            s.animName = killcamField(vw, vs.animKey.empty() ? "idleAnim" : vs.animKey.c_str());
            if (s.animName.empty()) s.animName = killcamField(vw, "idleAnim");
            if (const assets::XAnim* an = viewAnim(vfs, s.animName)) {
                const float last = float(std::max(0, an->numFrames - 1));
                const float f = r.animMs * 0.001f * float(an->frameRate);
                const bool loops = vs.weaponState == 0 || vs.animKey.empty() || vs.animKey == "idleAnim" || vs.animKey == "emptyIdleAnim";
                s.animFrame = loops && last > 0 ? std::fmod(f, last) : std::min(f, last);
            }
            if (std::getenv("IW2_VM_TRACE")) log::Trace("vm") << "killcam vm hands '" << s.handsName << "' gun '" << s.gunName << "' anim " << s.animName << " frame " << s.animFrame << " ads " << vs.adsFrac << "\n";
            s.adsFrac = vs.adsFrac;
            s.aimUp = r.aim.up();
            s.aimDown = r.aim.down();
            s.move = r.motion.move();
            s.rot = r.motion.rot();
            for (int k = 0; k < 3; ++k) s.rot[size_t(k)] += r.gunBob[size_t(k)];
            {
                const auto gk = r.recoil.gunKick();
                for (int k = 0; k < 3; ++k) s.rot[size_t(k)] += gk[size_t(k)];
            }
            s.flash = r.flash;
            s.skinKey = -2;
            // Under the scope overlay the gun is posed but not drawn, as the own view's (0x4b6d7c).
            if (killcamScopeAlpha() > 0) {
                std::vector<DrawItem> scratch;
                poseViewWeapon(scratch, c, s, false);
            } else {
                poseViewWeapon(items, c, s, true);
            }
        };
        // gatherItems with the archived frame swapped into the entities; the live interpolation state does not apply to it.
        auto gatherKillcamItems = [&](const Camera& c, float frac) {
            levelCaches.bind(*world);
            if (!world->mpKillcamView(frac).active) return gatherItems(c); // network killcam: the server sent the archived frame
            world->mpKillcamApply(frac);
            std::map<int, std::pair<script::Vec3, script::Vec3>> savedLerp;
            std::map<int, game::AnimState> savedAnim;
            savedLerp.swap(lerpPrev);
            savedAnim.swap(prevAnim);
            // The turrets are drawn as the shown frame has them (an unlocked turret is drawn at its entity state's angles,
            // 0x4cc445 in the MP executable), not turning in from where the live turret pointed before the last server frame.
            auto savedTurret = std::exchange(prevTurret, {});
            // The archived frame before the shown one is the "before the server frame" state the bodies are advanced from.
            for (const auto& e : world->entities())
                if (const game::AnimState* pa = world->mpKillcamPrevAnim(e->number)) prevAnim.emplace(e->number, *pa);
            auto items = gatherItems(c);
            savedLerp.swap(lerpPrev);
            savedAnim.swap(prevAnim);
            prevTurret = std::move(savedTurret);
            world->mpKillcamRestore();
            return items;
        };

        // HUD: script elements, crosshair and ammo counter, laid out on a 640x480 virtual screen
        // (alignment rules are inferred; see docs/spec/ui.md).
        assets::Localization loc;
        loc.load(vfs, language);
        for (const auto& [k, t] : ui::mpext::localizedStrings(language)) loc.add(k, t); // the extension panel's texts (docs/spec/mp-ui.md)
        for (const auto& [k, t] : ui::voteext::localizedStrings(language)) loc.add(k, t); // openiw2's vote menus (docs/spec/mp-vote.md)
        for (const auto& [k, t] : ui::openIw2Strings(language)) loc.add(k, t); // the OpenIW2 options page
        for (const auto& [k, t] : ui::openIw2StringOverrides(language)) loc.set(k, t); // corrected Polish strings (docs/debug-flags.md)
