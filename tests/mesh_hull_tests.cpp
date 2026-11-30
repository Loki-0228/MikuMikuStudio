#include "../src/physics/mesh_hull.hpp"
#include "../src/physics/mesh_hull_source.hpp"
#include "mikumikustudio/model_layout.hpp"
#include "mikumikustudio/subrecord_layout.hpp"

#include <mms/physics_backend.h>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace hull = mikumikustudio::mesh_hull;
namespace mdl = mikumikustudio::mdl;

namespace {

int failures = 0;

void Check(bool value, const char* label) {
    if (value) return;
    ++failures;
    std::printf("FAIL %s\n", label);
}

mdl::PmxVertex PmxPoint(float x, float y, float z, int b0 = -1, float w0 = 0,
                        int b1 = -1, float w1 = 0) {
    mdl::PmxVertex vertex{};
    vertex.position[0] = x; vertex.position[1] = y; vertex.position[2] = z;
    vertex.weightType = mdl::PmxWeightType::bdef4;
    for (int slot = 0; slot < 4; ++slot) vertex.bone[slot] = -1;
    vertex.bone[0] = b0; vertex.weight[0] = w0;
    vertex.bone[1] = b1; vertex.weight[1] = w1;
    return vertex;
}

mdl::PmdVertex PmdPoint(float x, float y, float z, int b0, int b1, int percent) {
    mdl::PmdVertex vertex{};
    vertex.position[0] = x; vertex.position[1] = y; vertex.position[2] = z;
    vertex.bone[0] = static_cast<std::int16_t>(b0);
    vertex.bone[1] = static_cast<std::int16_t>(b1);
    vertex.weightPercent = static_cast<std::int8_t>(percent);
    return vertex;
}

hull::RigidCandidate Candidate(std::uint32_t index, std::uint32_t shape, int bone,
                               float tx = 0, float ty = 0, float tz = 0) {
    hull::RigidCandidate candidate{};
    candidate.bodyIndex = index;
    candidate.shape = shape;
    candidate.boneIndex = bone;
    candidate.initialWorld[0] = candidate.initialWorld[5] = candidate.initialWorld[10] = 1;
    candidate.initialWorld[12] = tx;
    candidate.initialWorld[13] = ty;
    candidate.initialWorld[14] = tz;
    candidate.initialWorld[15] = 1;
    return candidate;
}

hull::ModelInput Model(hull::VertexFormat format, const void* vertices, std::uint32_t count,
                       std::uint32_t bones, const hull::RigidCandidate* rigids,
                       std::uint32_t rigidCount) {
    hull::ModelInput input{};
    input.format = format;
    input.vertices = vertices;
    input.vertexCount = count;
    input.boneCount = bones;
    input.rigids = rigids;
    input.rigidCount = rigidCount;
    return input;
}

void CheckPmdTransform() {
    std::vector<mdl::PmdVertex> vertices;
    for (int corner = 0; corner < 8; ++corner) {
        vertices.push_back(PmdPoint(float(corner & 1), float((corner >> 1) & 1),
                                    float((corner >> 2) & 1), 0, -1, 100));
    }
    auto rigid = Candidate(3, MMS_PHYSICS_SHAPE_BOX, 0, 10, 20, 30);
    const auto model = Model(hull::VertexFormat::Pmd, vertices.data(),
                             static_cast<std::uint32_t>(vertices.size()), 2, &rigid, 1);
    std::vector<hull::Hull> hulls;
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.size() == 1 && hulls[0].bodyIndex == 3 && hulls[0].points.size() == 24,
          "PMD cube produces one body-local hull");
    if (hulls.size() != 1 || hulls[0].points.size() != 24) return;
    const auto& points = hulls[0].points;
    bool shifted = true;
    for (int corner = 0; corner < 8; ++corner) {
        const float expected[3] = {
            float(corner & 1) - 10.f, float((corner >> 1) & 1) - 20.f,
            float((corner >> 2) & 1) - 30.f};
        for (int axis = 0; axis < 3; ++axis)
            if (std::abs(points[std::size_t(corner) * 3 + axis] - expected[axis]) > 1e-4f)
                shifted = false;
    }
    Check(shifted, "captured world translation is removed from every point");

    // 90 degrees about +Y: local = R^T * (p - t).
    auto rotated = Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0, 10, 20, 30);
    const float pi = 3.14159265358979f;
    const float c = std::cos(pi / 2), s = std::sin(pi / 2);
    // Column-major R = [[c,0,s],[0,1,0],[-s,0,c]].
    rotated.initialWorld[0] = c; rotated.initialWorld[1] = 0; rotated.initialWorld[2] = -s;
    rotated.initialWorld[4] = 0; rotated.initialWorld[5] = 1; rotated.initialWorld[6] = 0;
    rotated.initialWorld[8] = s; rotated.initialWorld[9] = 0; rotated.initialWorld[10] = c;
    std::vector<mdl::PmdVertex> origin{PmdPoint(0, 0, 0, 0, -1, 100),
                                       PmdPoint(1, 0, 0, 0, -1, 100),
                                       PmdPoint(0, 1, 0, 0, -1, 100),
                                       PmdPoint(0, 0, 1, 0, -1, 100)};
    const auto rotatedModel = Model(hull::VertexFormat::Pmd, origin.data(), 4, 2, &rotated, 1);
    std::vector<hull::Hull> rotatedHulls;
    hull::BuildHulls(&rotatedModel, 1, {}, rotatedHulls);
    Check(rotatedHulls.size() == 1 && rotatedHulls[0].points.size() == 12,
          "rotated body still produces a hull");
    if (rotatedHulls.size() == 1 && rotatedHulls[0].points.size() == 12) {
        const auto& p = rotatedHulls[0].points;
        Check(std::abs(p[0] - 30.f) < 1e-4f && std::abs(p[1] + 20.f) < 1e-4f &&
              std::abs(p[2] + 10.f) < 1e-4f,
              "body-local mapping inverts the captured rotation");
    }
}

void CheckPmxThresholds() {
    std::vector<mdl::PmxVertex> vertices{
        PmxPoint(0, 0, 0, 0, .6f, 1, .4f),
        PmxPoint(1, 0, 0, 0, .5f, 1, .5f),
        PmxPoint(0, 1, 0, 0, .4f, 1, .6f),
        PmxPoint(0, 0, 1, 0, .3f, 1, .7f),
        PmxPoint(1, 1, 1, 0, .2f, 1, .8f),
        PmxPoint(0, 1, 1, 0, .55f, 1, .45f),
        PmxPoint(1, 0, 1, 0, .51f, 1, .49f),
    };
    hull::RigidCandidate rigids[2] = {Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0),
                                      Candidate(1, MMS_PHYSICS_SHAPE_BOX, 1)};
    const auto model = Model(hull::VertexFormat::Pmx, vertices.data(),
                             static_cast<std::uint32_t>(vertices.size()), 2, rigids, 2);
    std::vector<hull::Hull> hulls;
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.size() == 2, "PMX vertices above 0.5 feed each of their bones");
    std::size_t bone0 = 0, bone1 = 0;
    for (const auto& entry : hulls) {
        if (entry.bodyIndex == 0) bone0 = entry.points.size() / 3;
        if (entry.bodyIndex == 1) bone1 = entry.points.size() / 3;
    }
    // bone0: .6, .5, .55, .51 ; bone1: .5, .6, .7, .8
    Check(bone0 == 4 && bone1 == 4, "PMX weight threshold keeps exactly the >= 0.5 slots");
    Check(!hull::PmxInfluencesBone(vertices[2], 0, 2) &&
          hull::PmxInfluencesBone(vertices[2], 1, 2),
          "a 0.4 weight does not claim the vertex");
    Check(!hull::PmxInfluencesBone(vertices[0], 2, 2) &&
          !hull::PmxInfluencesBone(vertices[0], 0, 0),
          "invalid bone indices and counts are rejected");
}

void CheckPmdThresholds() {
    std::vector<mdl::PmdVertex> vertices{
        PmdPoint(0, 0, 0, 0, 1, 60), PmdPoint(1, 0, 0, 0, 1, 50),
        PmdPoint(0, 1, 0, 0, 1, 80), PmdPoint(0, 0, 1, 0, 1, 100),
        PmdPoint(1, 1, 1, 0, 1, 49), PmdPoint(0, 1, 1, 0, 1, 20),
        PmdPoint(1, 0, 1, 0, 1, 0), PmdPoint(1, 1, 0, 0, 1, 40),
    };
    hull::RigidCandidate rigids[2] = {Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0),
                                      Candidate(1, MMS_PHYSICS_SHAPE_SPHERE, 1)};
    const auto model = Model(hull::VertexFormat::Pmd, vertices.data(),
                             static_cast<std::uint32_t>(vertices.size()), 2, rigids, 2);
    std::vector<hull::Hull> hulls;
    hull::BuildHulls(&model, 1, {}, hulls);
    std::size_t bone0 = 0, bone1 = 0;
    for (const auto& entry : hulls) {
        if (entry.bodyIndex == 0) bone0 = entry.points.size() / 3;
        if (entry.bodyIndex == 1) bone1 = entry.points.size() / 3;
    }
    Check(bone0 == 4 && bone1 == 4,
          "PMD splits at 50 percent between bone[0] and bone[1]");
    Check(!hull::PmdInfluencesBone(vertices[4], 0, 2) &&
          hull::PmdInfluencesBone(vertices[4], 1, 2),
          "below 50 percent a PMD vertex belongs to bone[1]");
}

void CheckSkips() {
    std::vector<mdl::PmdVertex> corners{
        PmdPoint(0, 0, 0, 0, -1, 100), PmdPoint(1, 0, 0, 0, -1, 100),
        PmdPoint(0, 1, 0, 0, -1, 100), PmdPoint(0, 0, 1, 0, -1, 100)};
    auto plane = Candidate(0, MMS_PHYSICS_SHAPE_PLANE, 0);
    auto model = Model(hull::VertexFormat::Pmd, corners.data(), 4, 2, &plane, 1);
    std::vector<hull::Hull> hulls;
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.empty(), "plane bodies keep their analytic primitive");

    auto missingBone = Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, -1);
    model = Model(hull::VertexFormat::Pmd, corners.data(), 4, 2, &missingBone, 1);
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.empty(), "rigid records without a bone keep the primitive");

    std::vector<mdl::PmdVertex> coincident(8, PmdPoint(2, 3, 4, 0, -1, 100));
    auto valid = Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0);
    model = Model(hull::VertexFormat::Pmd, coincident.data(), 8, 2, &valid, 1);
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.empty(), "coincident points are rejected as degenerate");

    std::vector<mdl::PmdVertex> collinear;
    for (int i = 0; i < 8; ++i) collinear.push_back(PmdPoint(float(i), 2.f * i, 3.f * i, 0, -1, 100));
    model = Model(hull::VertexFormat::Pmd, collinear.data(), 8, 2, &valid, 1);
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.empty(), "collinear points are rejected as degenerate");

    std::vector<mdl::PmdVertex> finite = corners;
    finite[0].position[0] = std::numeric_limits<float>::quiet_NaN();
    model = Model(hull::VertexFormat::Pmd, finite.data(), 4, 2, &valid, 1);
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.empty(), "non-finite positions do not define a hull");

    auto singular = Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0);
    singular.initialWorld[0] = 0; singular.initialWorld[5] = 0; singular.initialWorld[10] = 0;
    model = Model(hull::VertexFormat::Pmd, corners.data(), 4, 2, &singular, 1);
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.empty(), "a singular initial transform keeps the primitive");
}

void CheckCaps() {
    std::vector<mdl::PmdVertex> many;
    for (int i = 0; i < 3000; ++i) {
        const float t = float(i) * 0.37f;
        many.push_back(PmdPoint(std::cos(t) * (1 + i % 7), std::sin(t) * (1 + i % 5),
                                float(i % 11) * 0.5f, 0, -1, 100));
    }
    auto rigid = Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0);
    auto model = Model(hull::VertexFormat::Pmd, many.data(),
                       static_cast<std::uint32_t>(many.size()), 2, &rigid, 1);
    std::vector<hull::Hull> hulls;
    hull::Limits limits;
    limits.maximumPointsPerBody = 16;
    limits.maximumPointsTotal = 20;
    hull::BuildHulls(&model, 1, limits, hulls);
    Check(hulls.size() == 1 && hulls[0].points.size() / 3 == 16,
          "per-body cap samples the accepted cloud deterministically");
    hull::RigidCandidate rigids[2] = {Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0),
                                      Candidate(1, MMS_PHYSICS_SHAPE_SPHERE, 0)};
    const auto two = Model(hull::VertexFormat::Pmd, many.data(),
                           static_cast<std::uint32_t>(many.size()), 2, rigids, 2);
    hulls.clear();
    hull::BuildHulls(&two, 1, limits, hulls);
    std::size_t total = 0;
    for (const auto& entry : hulls) total += entry.points.size() / 3;
    Check(hulls.size() == 2 && total <= 20 && hulls[0].points.size() / 3 == 16 &&
          hulls[1].points.size() / 3 == 4,
          "the global point budget is enforced across bodies");
    hull::Limits tiny;
    tiny.maximumPointsPerBody = 3;
    hulls.clear();
    hull::BuildHulls(&model, 1, tiny, hulls);
    Check(hulls.empty(), "a per-body cap below four points yields no hull");
}

void CheckDuplicateBodies() {
    std::vector<mdl::PmdVertex> corners{
        PmdPoint(0, 0, 0, 0, -1, 100), PmdPoint(1, 0, 0, 0, -1, 100),
        PmdPoint(0, 1, 0, 0, -1, 100), PmdPoint(0, 0, 1, 0, -1, 100)};
    hull::RigidCandidate rigids[2] = {Candidate(0, MMS_PHYSICS_SHAPE_SPHERE, 0),
                                      Candidate(0, MMS_PHYSICS_SHAPE_BOX, 0)};
    const auto model = Model(hull::VertexFormat::Pmd, corners.data(), 4, 2, rigids, 2);
    std::vector<hull::Hull> hulls;
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.size() == 1, "a body appears at most once in the hull list");
}

void CheckPublishedModelBuild() {
    std::vector<mdl::PmdVertex> pmdVertices{
        PmdPoint(0, 0, 0, 0, -1, 100), PmdPoint(1, 0, 0, 0, -1, 100),
        PmdPoint(0, 1, 0, 0, -1, 100), PmdPoint(0, 0, 1, 0, -1, 100)};
    std::vector<mdl::PmxVertex> pmxVertices{
        PmxPoint(0, 0, 0, 0, 1), PmxPoint(1, 0, 0, 0, 1),
        PmxPoint(0, 1, 0, 0, 1), PmxPoint(0, 0, 1, 0, 1)};
    mdl::RigidRecord pmdRigids[2]{};
    pmdRigids[0].body = reinterpret_cast<void*>(std::uintptr_t(0x10));
    pmdRigids[0].boneIndex = 0;
    pmdRigids[1].body = nullptr;
    pmdRigids[1].boneIndex = 1;
    auto pmd = std::make_unique<mdl::ModelRecord>();
    pmd->vertexCount = 4;
    pmd->rawVertices = pmdVertices.data();
    pmd->boneCount = 2;
    pmd->rigidCount = 2;
    pmd->rigidTable = pmdRigids;
    auto pmx = std::make_unique<mdl::ModelRecord>();
    pmx->vertexCount = 4;
    pmx->pmxVertices = pmxVertices.data();
    pmx->boneCount = 2;
    mdl::RigidRecord pmxRigid{};
    pmxRigid.body = reinterpret_cast<void*>(std::uintptr_t(0x20));
    pmxRigid.boneIndex = 1;
    pmx->rigidCount = 1;
    pmx->rigidTable = &pmxRigid;
    auto empty = std::make_unique<mdl::ModelRecord>();
    const mdl::ModelRecord* records[4] = {pmd.get(), nullptr, pmx.get(), empty.get()};
    const auto set = mikumikustudio::mesh_hull_source::Build(records, 4);
    Check(set.models.size() == 2, "model build keeps only usable models");
    if (set.models.size() != 2) return;
    Check(set.models[0].format == hull::VertexFormat::Pmd &&
          set.models[0].vertices == pmdVertices.data() && set.models[0].vertexCount == 4 &&
          set.models[0].boneCount == 2 && set.models[0].rigidCount == 1 &&
          set.models[0].rigids[0].boneIndex == 0 &&
          set.models[0].rigids[0].body == reinterpret_cast<const btRigidBody*>(std::uintptr_t(0x10)),
          "PMD vertices and bound rigid bodies are published");
    Check(set.models[1].format == hull::VertexFormat::Pmx &&
          set.models[1].vertices == pmxVertices.data() && set.models[1].rigidCount == 1,
          "PMX vertices and bound rigid bodies are published");
}

void CheckInverse() {
    float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float inverse[16]{};
    Check(hull::InvertAffine(identity, inverse) && inverse[0] == 1 && inverse[5] == 1 &&
          inverse[10] == 1 && inverse[15] == 1, "identity inverse is exact");
    float translated[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, -2, 7, 1};
    Check(hull::InvertAffine(translated, inverse) && inverse[12] == -5 && inverse[13] == 2 &&
          inverse[14] == -7, "translation is inverted");
    float singular[16]{};
    Check(!hull::InvertAffine(singular, inverse), "singular matrices are rejected");
    float nonfinite[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0,
                           std::numeric_limits<float>::infinity(), 1};
    Check(!hull::InvertAffine(nonfinite, inverse), "non-finite matrices are rejected");
}

void CheckRestInverseOverridesPosedWorld() {
    // Model vertices stay in rest pose (centered around (0, 10, 0)), while the
    // rigid body's current world matrix is posed far away (e.g. frame 0 of a
    // saved PMM where center bone moved by (-4, 0, +12)). With restInverse set
    // to the rest-pose inverse transform (translation (0, -10, 0)), the hull
    // must remain centered at local origin rather than drifting by the pose.
    std::vector<mdl::PmxVertex> vertices;
    for (int corner = 0; corner < 8; ++corner) {
        vertices.push_back(PmxPoint(
            (corner & 1) ? 0.5f : -0.5f,
            10.f + ((corner & 2) ? 0.5f : -0.5f),
            (corner & 4) ? 0.5f : -0.5f, 0, 1.f));
    }
    auto posed = Candidate(0, MMS_PHYSICS_SHAPE_BOX, 0, -4.f, 10.f, 12.f);
    posed.hasRestInverse = true;
    posed.restInverse[0] = posed.restInverse[5] = posed.restInverse[10] = posed.restInverse[15] = 1.f;
    posed.restInverse[13] = -10.f;
    const auto model = Model(hull::VertexFormat::Pmx, vertices.data(),
                             static_cast<std::uint32_t>(vertices.size()), 1, &posed, 1);
    std::vector<hull::Hull> hulls;
    hull::BuildHulls(&model, 1, {}, hulls);
    Check(hulls.size() == 1 && hulls[0].points.size() == 24,
          "posed rigid body with restInverse still produces one hull");
    if (hulls.size() == 1 && hulls[0].points.size() == 24) {
        bool centered = true;
        for (int corner = 0; corner < 8; ++corner) {
            const float expected[3] = {
                (corner & 1) ? 0.5f : -0.5f,
                (corner & 2) ? 0.5f : -0.5f,
                (corner & 4) ? 0.5f : -0.5f};
            for (int axis = 0; axis < 3; ++axis)
                if (std::abs(hulls[0].points[std::size_t(corner) * 3 + axis] - expected[axis]) > 1e-4f)
                    centered = false;
        }
        Check(centered, "restInverse maps rest vertices to rigid-local space independent of posed world");
    }
}

}  // namespace

int main() {
    CheckPmdTransform();
    CheckPmxThresholds();
    CheckPmdThresholds();
    CheckSkips();
    CheckCaps();
    CheckDuplicateBodies();
    CheckPublishedModelBuild();
    CheckInverse();
    CheckRestInverseOverridesPosedWorld();
    std::printf("mesh hull failures=%d\n", failures);
    return failures ? 1 : 0;
}
