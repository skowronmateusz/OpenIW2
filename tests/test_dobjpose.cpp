// The skeleton of an entity made of several models (docs/spec/xmodel.md "Attached models"), on hand-built skeletons.
#include <cmath>
#include <iostream>

#include "game/dobjpose.h"

using namespace iw2;
using namespace iw2::game;

static int failures = 0;
#define CHECK(c)                                                                         \
    do {                                                                                 \
        if (!(c)) { std::cout << "FAIL line " << __LINE__ << ": " #c "\n"; ++failures; } \
    } while (0)

static bool nearV(const std::array<float, 3>& a, float x, float y, float z) {
    return std::abs(a[0] - x) < 1e-4f && std::abs(a[1] - y) < 1e-4f && std::abs(a[2] - z) < 1e-4f;
}
static bool nearQ(const assets::Quat& a, const assets::Quat& b) {
    const float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return std::abs(std::abs(d) - 1.0f) < 1e-4f;
}

static assets::XModelParts makeParts(std::initializer_list<std::tuple<const char*, int, std::array<float, 3>>> bones) {
    assets::XModelParts p;
    for (const auto& [name, parent, off] : bones) {
        assets::XBone b;
        b.name = name;
        b.parent = parent;
        b.localOffset = off;
        if (parent < 0) ++p.rootCount;
        p.bones.push_back(b);
    }
    return p;
}

int main() {
    const float h = std::sqrt(0.5f);
    const assets::Quat z90{0, 0, h, h}; // 90 degrees about z: x -> y

    // The body: A at the origin, B 10 along x (turned 90 degrees about z by its "animation"), TAG 5 along B's y.
    const assets::XModelParts body = makeParts({{"A", -1, {0, 0, 0}}, {"B", 0, {10, 0, 0}}, {"TAG", 1, {0, 5, 0}}});
    assets::XPose bodyPose;
    bodyPose.position = {{0, 0, 0}, {10, 0, 0}, {5, 0, 0}};
    bodyPose.rotation = {assets::Quat{}, z90, z90};
    DObjBoneMap bones;
    const auto bodyKeys = dobjBoneKeys(body);
    CHECK(bodyKeys.size() == 3 && bodyKeys[1] == "b" && bodyKeys[2] == "tag"); // lower-case keys
    dobjAddBones(bones, bodyKeys, bodyPose);

    // A "head": root b (the body has it), child c (its own), grandchild d.
    const assets::XModelParts head = makeParts({{"b", -1, {0, 0, 0}}, {"c", 0, {1, 0, 0}}, {"d", 1, {0, 0, 3}}});
    const auto headKeys = dobjBoneKeys(head);
    {
        // No animation: melded root follows the body's bone, the others hang on it with their base local transform.
        const assets::XPose p = dobjAttachedPose(bones, head, headKeys, "", nullptr);
        CHECK(nearV(p.position[0], 10, 0, 0) && nearQ(p.rotation[0], z90));
        CHECK(nearV(p.position[1], 10, 1, 0) && nearQ(p.rotation[1], z90));
        CHECK(nearV(p.position[2], 10, 1, 3));
    }
    {
        // Animated: the head's own bones take the animation's local transforms (c moved to 2 along x and turned by z90
        // against its parent), on top of the body's bone.
        assets::XPose anim;
        anim.position = {{0, 0, 0}, {2, 0, 0}, {2, 0, 3}};
        anim.rotation = {assets::Quat{}, z90, z90};
        const assets::XPose p = dobjAttachedPose(bones, head, headKeys, "", &anim);
        CHECK(nearV(p.position[0], 10, 0, 0) && nearQ(p.rotation[0], z90));
        CHECK(nearV(p.position[1], 10, 2, 0));
        CHECK(nearQ(p.rotation[1], assets::multiply(z90, z90)));
        CHECK(nearV(p.position[2], 10, 2, 3));
        // A tag that no earlier model has: the model is melded like one without a tag.
        const assets::XPose q = dobjAttachedPose(bones, head, headKeys, "tag_missing", &anim);
        CHECK(nearV(q.position[0], 10, 0, 0) && nearV(q.position[1], 10, 2, 0) && nearV(q.position[2], 10, 2, 3));
    }
    {
        // A melded model whose root is its own bone stays at the entity's origin (root: no parent to hang on).
        const assets::XModelParts loose = makeParts({{"x", -1, {0, 0, 0}}, {"b", 0, {7, 0, 0}}, {"y", 1, {1, 0, 0}}});
        const assets::XPose p = dobjAttachedPose(bones, loose, dobjBoneKeys(loose), "", nullptr);
        CHECK(nearV(p.position[0], 0, 0, 0));
        CHECK(nearV(p.position[1], 10, 0, 0)); // the duplicate follows the body's b, not its own parent
        CHECK(nearV(p.position[2], 10, 1, 0)); // and its child hangs on the duplicate
    }
    {
        // Attached to a tag: the root hangs on the tag bone; a bone whose name an earlier model has is not melded, and no
        // animation moves it (an animation moves only the first bone of a name).
        const assets::XModelParts gun = makeParts({{"r", -1, {0, 0, 0}}, {"b", 0, {0, 0, 2}}, {"m", 1, {1, 0, 0}}});
        assets::XPose anim;
        anim.position = {{0, 0, 0}, {0, 0, 9}, {4, 0, 9}};
        anim.rotation = {assets::Quat{}, assets::Quat{}, assets::Quat{}};
        const assets::XPose p = dobjAttachedPose(bones, gun, dobjBoneKeys(gun), "Tag", &anim);
        CHECK(nearV(p.position[0], 5, 0, 0) && nearQ(p.rotation[0], z90));
        CHECK(nearV(p.position[1], 5, 0, 2)); // base local offset, not the animated 9
        CHECK(nearV(p.position[2], 5, 4, 2)); // m is the gun's own bone: animated local offset 4 along x, turned by the tag
        // An animated root of a tagged model is composed with the tag bone.
        anim.position[0] = {1, 0, 0};
        anim.position[1] = {1, 0, 9};
        anim.position[2] = {5, 0, 9};
        const assets::XPose q = dobjAttachedPose(bones, gun, dobjBoneKeys(gun), "tag", &anim);
        CHECK(nearV(q.position[0], 5, 1, 0));
    }
    {
        // The first model that has a name keeps it.
        DObjBoneMap m = bones;
        assets::XPose other;
        other.position = {{99, 99, 99}};
        other.rotation = {assets::Quat{}};
        dobjAddBones(m, {"b"}, other);
        CHECK(nearV(m.at("b").first, 10, 0, 0));
    }
    std::cout << (failures ? "dobjpose: FAILED\n" : "dobjpose: ok\n");
    return failures ? 1 : 0;
}
