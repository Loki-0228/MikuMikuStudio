#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/bone_selection_drag.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace mikumikustudio::bone_selection_drag {
namespace {
using Matrix = d3dx::D3DXMATRIXF;
struct Vec {
    float x, y, z;
    Vec operator+(Vec b) const { return {x + b.x, y + b.y, z + b.z}; }
    Vec operator-(Vec b) const { return {x - b.x, y - b.y, z - b.z}; }
    Vec operator*(float a) const { return {x * a, y * a, z * a}; }
};
Vec Read(const float *p) { return {p[0], p[1], p[2]}; }
void Write(float *p, Vec v) {
    p[0] = v.x;
    p[1] = v.y;
    p[2] = v.z;
}
float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec Cross(Vec a, Vec b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec Unit(Vec a) {
    const float n = std::sqrt(Dot(a, a));
    return n > 1e-8f ? a * (1 / n) : Vec{};
}
Vec Vector(const float *m, Vec v) {
    return {m[0] * v.x + m[4] * v.y + m[8] * v.z, m[1] * v.x + m[5] * v.y + m[9] * v.z,
            m[2] * v.x + m[6] * v.y + m[10] * v.z};
}
Vec Local(const float *m, Vec v) {
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[4] * v.x + m[5] * v.y + m[6] * v.z,
            m[8] * v.x + m[9] * v.y + m[10] * v.z};
}
Vec Point(const mdl::BoneRecord &b, const float *p) {
    return Vector(b.matInit, Read(p)) + Read(b.matInit + 12);
}
void Normalize(float *q) {
    const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (n > 1e-8f && std::isfinite(n))
        for (int i = 0; i < 4; ++i)
            q[i] /= n;
    else {
        q[0] = q[1] = q[2] = 0;
        q[3] = 1;
    }
}
void Rotate(float *q, Vec axis, float angle) {
    axis = Unit(axis);
    const float s = std::sin(angle * .5f);
    float delta[4]{axis.x * s, axis.y * s, axis.z * s, std::cos(angle * .5f)}, out[4];
    d3dx::Get().quatMultiply(out, q, delta);
    Normalize(out);
    std::memcpy(q, out, sizeof(out));
}
bool Knee(const mdl::BoneRecord &b) {
    return std::strncmp(b.name, "\x8d\xb6\x82\xd0\x82\xb4", 6) == 0 ||
           std::strncmp(b.name, "\x89\x45\x82\xd0\x82\xb4", 6) == 0;
}
bool Editable(MMDApp *app, unsigned char *model, const mdl::BoneRecord &b) {
    const bool pmx = mdl::Mdl(model)->physicsMode == 2;
    if (b.type == mdl::BoneType::InertTip || b.type == mdl::BoneType::CoRotate ||
        (pmx && !(b.flags & 0x0002)))
        return false;
    if ((b.flags & mdl::kBoneFlagFixedAxis) || b.type == mdl::BoneType::FixedAxis) {
        Vec axis = Read(b.axis);
        if (!pmx) {
            if (b.tailBone <= 0 || b.tailBone >= static_cast<int>(mdl::Mdl(model)->boneCount))
                return false;
            axis = Read(mdl::Bones(model)[b.tailBone].position) - Read(b.position);
        }
        if (!std::isfinite(Dot(axis, axis)) || Dot(axis, axis) < 1e-12f)
            return false;
    }
    if (pmx) {
        if (b.twistEnable)
            for (int i = 0; i < 3; ++i)
                if (!std::isfinite(b.ikLimitMin[i]) || !std::isfinite(b.ikLimitMax[i]) ||
                    b.ikLimitMin[i] > b.ikLimitMax[i])
                    return false;
    }
    return !b.hasRigidBody || (app->PlaybackPhysicsMode() != 1 &&
           (app->PlaybackPhysicsMode() != 2 || b.physicsDisabled));
}
Vec FixedAxis(const mdl::BoneRecord &b, bool pmx, const mdl::BoneRecord *bones, int count) {
    if (!pmx && Knee(b))
        return {1, 0, 0};
    if (!(b.flags & mdl::kBoneFlagFixedAxis) && b.type != mdl::BoneType::FixedAxis)
        return {};
    if (pmx)
        return Unit(Read(b.axis));
    return b.tailBone >= 0 && b.tailBone < count
               ? Unit(Read(bones[b.tailBone].position) - Read(b.position))
               : Vec{};
}
// Use the same Euler orders as the PMX IK evaluator; limits are read only.
bool Constrain(const mdl::BoneRecord &b, bool pmx, Vec fixed, float *q) {
    auto &d = d3dx::Get();
    if (Dot(fixed, fixed) > 0) {
        const float twist = Dot(Read(q), fixed);
        Write(q, fixed * twist);
        Normalize(q);
    }
    if (!pmx && Knee(b)) {
        const float angle = std::clamp(2 * std::atan2(q[0], q[3]), -3.14159265f, 0.f);
        q[0] = std::sin(angle * .5f);
        q[1] = q[2] = 0;
        q[3] = std::cos(angle * .5f);
    }
    if (!pmx || !b.twistEnable)
        return true;
    Matrix m{}, mx{}, my{}, mz{}, tmp{}, result{};
    d.matrixRotationQuaternion(&m, q);
    float e[3]{};
    int order = 2;
    constexpr float halfPi = 1.5707963268f;
    if (b.ikLimitMin[0] > -halfPi && b.ikLimitMax[0] < halfPi) {
        order = 0;
        e[0] = std::asin(std::clamp(-m.m[2][1], -1.f, 1.f));
        e[1] = std::atan2(m.m[2][0], m.m[2][2]);
        e[2] = std::atan2(m.m[0][1], m.m[1][1]);
    } else if (b.ikLimitMin[1] > -halfPi && b.ikLimitMax[1] < halfPi) {
        order = 1;
        e[1] = std::asin(std::clamp(-m.m[0][2], -1.f, 1.f));
        e[0] = std::atan2(m.m[1][2], m.m[2][2]);
        e[2] = std::atan2(m.m[0][1], m.m[0][0]);
    } else {
        e[2] = std::asin(std::clamp(-m.m[1][0], -1.f, 1.f));
        e[0] = std::atan2(m.m[1][2], m.m[1][1]);
        e[1] = std::atan2(m.m[2][0], m.m[0][0]);
    }
    for (int i = 0; i < 3; ++i)
        e[i] = std::clamp(e[i], b.ikLimitMin[i], b.ikLimitMax[i]);
    d.rotX(&mx, e[0]);
    d.rotY(&my, e[1]);
    d.rotZ(&mz, e[2]);
    if (order == 0) {
        d.multiply(&tmp, &mz, &mx);
        d.multiply(&result, &tmp, &my);
    } else if (order == 1) {
        d.multiply(&tmp, &mx, &my);
        d.multiply(&result, &tmp, &mz);
    } else {
        d.multiply(&tmp, &my, &mz);
        d.multiply(&result, &tmp, &mx);
    }
    d.quatFromMatrix(q, &result);
    Normalize(q);
    // Euler clamping must not turn an oblique fixed axis into a free joint.
    // Reject that trial; the line search will try a smaller legal rotation.
    const Vec offAxis = Cross(Read(q), fixed);
    return Dot(offAxis, offAxis) < 1e-10f;
}
// Rotate the captured geometry by channel deltas. No hierarchy evaluation or
// physics update is performed inside the solver, and authored stretch is kept.
Matrix Delta(const mdl::BoneRecord &b, const float *q) {
    float before[4];
    std::memcpy(before, b.rotQuat, sizeof(before));
    Normalize(before);
    before[0] = -before[0];
    before[1] = -before[1];
    before[2] = -before[2];
    float delta[4];
    d3dx::Get().quatMultiply(delta, before, q);
    Matrix m{};
    d3dx::Get().matrixRotationQuaternion(&m, delta);
    return m;
}
Vec Apply(const mdl::BoneRecord &b, const Matrix &delta, Vec v) {
    return Vector(b.matWorld, Vector(&delta.m[0][0], Local(b.matWorld, v)));
}
Vec Tip(const State &s, const float q[2][4]) {
    const Vec root = Read(s.origin[0]), joint = Read(s.origin[1]);
    Vec end = joint + Apply(s.start[1], Delta(s.start[1], q[1]), Read(s.tip) - joint);
    return root + Apply(s.start[0], Delta(s.start[0], q[0]), end - root);
}
float Error(const State &s, const float q[2][4], Vec target) {
    const Vec e = Tip(s, q) - target;
    return Dot(e, e);
}
void Solve(MMDApp *app, Vec target, float q[2][4]) {
    const State &s = app->boneSelectionDrag;
    const bool pmx = mdl::Mdl(s.model)->physicsMode == 2;
    Vec fixed[2]{};
    bool editable[2]{};
    for (int j = 0; j < 2; ++j) {
        std::memcpy(q[j], s.start[j].rotQuat, sizeof(q[j]));
        editable[j] = Editable(app, s.model, s.table[s.indices[j]]);
        fixed[j] = FixedAxis(s.start[j], pmx, s.table, mdl::Mdl(s.model)->boneCount);
    }
    // A tiny paired bend escapes the straight-chain singularity for inward
    // drags. Try both signs and retain it only when the endpoint improves.
    float best = Error(s, q, target);
    for (int sign : {-1, 1}) {
        float seed[2][4];
        std::memcpy(seed, q, sizeof(seed));
        const Vec reach = Read(s.tip) - Read(s.origin[0]);
        Vec bend = Unit(Cross(reach, target - Read(s.tip)));
        if (Dot(bend, bend) == 0)
            bend = Unit(Cross(reach, Vec{0, 0, 1}));
        if (Dot(bend, bend) == 0)
            bend = Unit(Cross(reach, Vec{0, 1, 0}));
        for (int j = 0; j < 2; ++j)
            if (editable[j]) {
                Vec axis =
                    Dot(fixed[j], fixed[j]) > 0 ? fixed[j] : Unit(Local(s.start[j].matWorld, bend));
                Rotate(seed[j], axis, sign * (j ? .12f : -.06f));
                if (!Constrain(s.start[j], pmx, fixed[j], seed[j]))
                    std::memcpy(seed[j], q[j], sizeof(seed[j]));
            }
        const float error = Error(s, seed, target);
        if (error < best) {
            std::memcpy(q, seed, sizeof(seed));
            best = error;
        }
    }
    for (int iteration = 0; iteration < 192 && best > 1e-10f; ++iteration) {
        const float previous = best;
        for (int j = 1; j >= 0; --j) {
            if (!editable[j])
                continue;
            const Matrix parentDelta = Delta(s.start[0], q[0]);
            const Vec root = Read(s.origin[0]);
            const Vec pivot =
                j ? root + Apply(s.start[0], parentDelta, Read(s.origin[1]) - root) : root;
            Vec a = Tip(s, q) - pivot, b = target - pivot;
            // Undo the parent's proposed rotation before entering the child's
            // captured parent frame. This is essential at rotated ancestors.
            if (j) {
                Matrix inverse{};
                d3dx::Get().inverse(&inverse, nullptr, &parentDelta);
                a = Apply(s.start[0], inverse, a);
                b = Apply(s.start[0], inverse, b);
            }
            a = Local(s.start[j].matWorld, a);
            b = Local(s.start[j].matWorld, b);
            Vec axis = Dot(fixed[j], fixed[j]) > 0 ? fixed[j] : Unit(Cross(a, b));
            if (Dot(axis, axis) == 0)
                continue;
            a = a - axis * Dot(a, axis);
            b = b - axis * Dot(b, axis);
            float angle = std::clamp(std::atan2(Dot(axis, Cross(a, b)), Dot(a, b)), -.35f, .35f);
            for (int trial = 0; trial < 8; ++trial, angle *= .5f) {
                float candidate[2][4];
                std::memcpy(candidate, q, sizeof(candidate));
                Rotate(candidate[j], axis, angle);
                if (!Constrain(s.start[j], pmx, fixed[j], candidate[j]))
                    continue;
                const float error = Error(s, candidate, target);
                if (std::isfinite(error) && error < best) {
                    std::memcpy(q, candidate, sizeof(candidate));
                    best = error;
                    break;
                }
            }
        }
        if (previous - best < 1e-12f)
            break;
    }
}
} // namespace

void CacheCamera(MMDApp *app, unsigned char *model, const D3DMATRIX &world, const D3DMATRIX &view,
                 const D3DMATRIX &projection, const RECT &viewport) {
    auto &s = app->boneSelectionDrag;
    auto &d = d3dx::Get();
    s.cameraValid = false;
    if (!d.Load())
        return;
    Matrix tmp{}, result{};
    d.multiply(&tmp, reinterpret_cast<const Matrix *>(&world),
               reinterpret_cast<const Matrix *>(&view));
    d.multiply(&result, &tmp, reinterpret_cast<const Matrix *>(&projection));
    std::memcpy(&s.camera, &result, sizeof(result));
    s.cameraModel = model;
    s.viewport = viewport;
    s.cameraValid = true;
}
void End(MMDApp *app) { app->boneSelectionDrag.model = nullptr; }
void Begin(MMDApp *app) {
    End(app);
    auto &s = app->boneSelectionDrag;
    auto *model = app->SelectedModel();
    if (!model || !s.cameraValid || s.cameraModel != model ||
        app->EditMode() != ViewportEditMode::Bone || app->PlaybackActive())
        return;
    auto *record = mdl::Mdl(model);
    auto *bones = mdl::Bones(model);
    const int index = record->selectedBone, count = record->boneCount;
    if (!bones || !record->boneSelection || index < 0 || index >= count)
        return;
    const auto &bone = bones[index];
    const int parent = bone.parent;
    if (parent < 0 || parent >= count || parent == index || bones[parent].parent == index)
        return;
    if (!Editable(app, model, bone) && !Editable(app, model, bones[parent]))
        return;
    Vec tip{};
    if (record->physicsMode == 2 && !(bone.flags & mdl::kBoneFlagTailIsBone))
        tip = Point(bone, bone.tailOffset);
    else if (bone.tailBone >= 0 && bone.tailBone < count && bone.tailBone != index &&
             (record->physicsMode == 2 || bone.tailBone != 0))
        tip = Point(bones[bone.tailBone], bones[bone.tailBone].position);
    else
        return;
    const Vec joint = Point(bone, bone.position),
              root = Point(bones[parent], bones[parent].position);
    if (Dot(tip - joint, tip - joint) < 1e-10f || Dot(joint - root, joint - root) < 1e-10f)
        return;
    Matrix inverse{};
    if (!d3dx::Get().inverse(&inverse, nullptr, reinterpret_cast<const Matrix *>(&s.camera)))
        return;
    const float p[4]{tip.x, tip.y, tip.z, 1};
    const float *m = reinterpret_cast<const float *>(&s.camera);
    for (int i = 0; i < 4; ++i) {
        s.clip[i] = p[0] * m[i] + p[1] * m[4 + i] + p[2] * m[8 + i] + m[12 + i];
        if (!std::isfinite(s.clip[i]))
            return;
    }
    if (s.clip[3] <= 1e-6f || s.viewport.right <= s.viewport.left ||
        s.viewport.bottom <= s.viewport.top)
        return;
    s.model = model;
    s.table = bones;
    s.frame = app->CurrentFrame();
    s.indices[0] = parent;
    s.indices[1] = index;
    s.start[0] = bones[parent];
    s.start[1] = bone;
    Write(s.origin[0], root);
    Write(s.origin[1], joint);
    Write(s.tip, tip);
    s.x = app->MouseX();
    s.y = app->MouseY();
    s.undoCaptured = false;
    std::memcpy(&s.inverseCamera, &inverse, sizeof(inverse));
}
void Update(MMDApp *app) {
    auto &s = app->boneSelectionDrag;
    if (!s.model)
        return;
    if (app->SelectedModel() != s.model || app->CurrentFrame() != s.frame ||
        app->PlaybackActive() || app->EditMode() != ViewportEditMode::Bone ||
        mdl::Bones(s.model) != s.table || mdl::Mdl(s.model)->selectedBone != s.indices[1] ||
        s.indices[0] >= static_cast<int>(mdl::Mdl(s.model)->boneCount) ||
        s.indices[1] >= static_cast<int>(mdl::Mdl(s.model)->boneCount)) {
        End(app);
        return;
    }
    const int dx = app->MouseX() - s.x, dy = app->MouseY() - s.y;
    if (!s.undoCaptured && std::abs(dx) < 3 && std::abs(dy) < 3)
        return;
    float clip[4];
    std::memcpy(clip, s.clip, sizeof(clip));
    clip[0] += 2.f * dx / (s.viewport.right - s.viewport.left) * clip[3];
    clip[1] -= 2.f * dy / (s.viewport.bottom - s.viewport.top) * clip[3];
    const float *m = reinterpret_cast<const float *>(&s.inverseCamera);
    float target[4]{};
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k)
            target[i] += clip[k] * m[4 * k + i];
    if (!std::isfinite(target[3]) || std::abs(target[3]) < 1e-8f)
        return;
    Vec point = Read(target) * (1 / target[3]);
    if (!std::isfinite(Dot(point, point)))
        return;
    float q[2][4];
    Solve(app, point, q);
    bool changed = false;
    for (int j = 0; j < 2; ++j)
        for (int k = 0; k < 4; ++k)
            changed |= std::abs(q[j][k] - s.table[s.indices[j]].rotQuat[k]) > 1e-7f;
    if (!changed)
        return;
    auto *record = mdl::Mdl(s.model);
    if (!s.undoCaptured) {
        const auto selectedParent = record->boneSelection[s.indices[0]];
        record->boneSelection[s.indices[0]] = 1;
        PushBoneEditUndo(app);
        record->boneSelection[s.indices[0]] = selectedParent;
        s.undoCaptured = true;
    }
    for (int j = 0; j < 2; ++j) {
        if (std::memcmp(q[j], s.table[s.indices[j]].rotQuat, sizeof(q[j])) == 0)
            continue;
        std::memcpy(s.table[s.indices[j]].rotQuat, q[j], sizeof(q[j]));
        if (record->bonePhysicsState)
            record->bonePhysicsState[s.indices[j]] = 1;
        // Registration saves selected channels. Include a parent only after
        // it actually moved, so registering the pose retains the whole edit.
        if (!record->boneSelection[s.indices[j]]) {
            record->boneSelection[s.indices[j]] = 1;
            if (app->Renderer() && app->PanelDC())
                PostLanguageSweep(app);
        }
    }
    app->SceneModified() = 1;
    app->state.messageSeen = 1;
}
} // namespace mikumikustudio::bone_selection_drag
