#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/bone_selection_drag.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../plugins/native_pose_scope.hpp"
#endif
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
    // Reject a constrained result that leaves its authored axis.
    const Vec offAxis = Cross(Read(q), fixed);
    return Dot(offAxis, offAxis) < 1e-10f;
}
// Ordinary MMM marker drags rotate an eligible ancestor by the pointer's
// screen-space polar angle (1.2.9.2, RenderPanel.boneControl_CenterMove,
// method 0x06001520). Its separate rig IK handles use a different path.
int Modifiers(MMDApp *app) {
    const bool shift = app->ShiftModifierState() == 3;
    const bool ctrl = app->CtrlModifierState() == 3;
    return shift == ctrl ? 0 : shift ? 1 : 2;
}
bool Fixed(const mdl::BoneRecord &b) {
    return (b.flags & mdl::kBoneFlagFixedAxis) || b.type == mdl::BoneType::FixedAxis;
}
bool Movable(const mdl::BoneRecord &b, bool pmx) {
    return pmx ? (b.flags & mdl::kBoneFlagMovable) != 0
               : b.type == mdl::BoneType::Move || b.type == mdl::BoneType::Ik;
}
} // namespace

void CacheCamera(MMDApp *app, unsigned char *model, const D3DMATRIX &world, const D3DMATRIX &view,
                 const D3DMATRIX &projection, const RECT &viewport) {
    auto &s = app->boneSelectionDrag;
    auto &d = d3dx::Get();
    s.cameraValid = false;
    if (!d.Load())
        return;
    Matrix worldView{}, result{}, inverse{};
    d.multiply(&worldView, reinterpret_cast<const Matrix *>(&world),
               reinterpret_cast<const Matrix *>(&view));
    if (!d.inverse(&inverse, nullptr, &worldView))
        return;
    d.multiply(&result, &worldView, reinterpret_cast<const Matrix *>(&projection));
    std::memcpy(&s.camera, &result, sizeof(result));
    Write(s.cameraPosition, Read(inverse.m[3]));
    s.cameraModel = model;
    s.viewport = viewport;
    s.cameraValid = true;
}
void End(MMDApp *app) { app->boneSelectionDrag.model = nullptr; }
void Begin(MMDApp *app) {
    End(app);
#if !MMD_ORIGINAL_PROFILE
    if (plugins::BoundNativePoseHistory(app))
        return;
#endif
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
    const bool pmx = record->physicsMode == 2;
    // This gesture is for rotation-only markers. Translation controls retain
    // their existing move tool and must never rotate an ancestor by accident.
    if (Movable(bones[index], pmx) || !Editable(app, model, bones[index]))
        return;
    int target = -1, parent = bones[index].parent, depth = 0;
    while (parent >= 0) {
        if (parent >= count || parent == index || ++depth >= count)
            return;
        const auto &b = bones[parent];
        if (target < 0 && (b.flags & mdl::kBoneFlagVisible) && !Fixed(b) &&
            Editable(app, model, b))
            target = parent;
        parent = b.parent;
    }
    if (target < 0 || s.viewport.right <= s.viewport.left ||
        s.viewport.bottom <= s.viewport.top)
        return;
    const Vec origin = Point(bones[target], bones[target].position);
    float clip[4]{};
    const float *m = reinterpret_cast<const float *>(&s.camera);
    for (int i = 0; i < 4; ++i) {
        clip[i] = origin.x * m[i] + origin.y * m[4 + i] + origin.z * m[8 + i] + m[12 + i];
        if (!std::isfinite(clip[i]))
            return;
    }
    if (clip[3] <= 1e-6f)
        return;
    // Use the complete inverse parent basis, including external parenting.
    // A transpose is not an inverse when the parent has authored stretch.
    Matrix inverseParent{};
    if (!d3dx::Get().inverse(&inverseParent, nullptr,
                            reinterpret_cast<const Matrix *>(bones[target].matWorld)))
        return;
    const Vec axis = Unit(Vector(&inverseParent.m[0][0], Read(s.cameraPosition) - origin));
    if (!std::isfinite(Dot(axis, axis)) || Dot(axis, axis) < .5f)
        return;
    s.pivot[0] = s.viewport.left + (1 + clip[0] / clip[3]) * .5f * (s.viewport.right - s.viewport.left);
    s.pivot[1] = s.viewport.top + (1 - clip[1] / clip[3]) * .5f * (s.viewport.bottom - s.viewport.top);
    Write(s.axis, axis);
    s.model = model;
    s.table = bones;
    s.frame = app->CurrentFrame();
    s.picked = index;
    s.target = target;
    s.start = bones[target];
    s.x = app->MouseX();
    s.y = app->MouseY();
    s.angle = 0;
    s.modifiers = Modifiers(app);
    s.pressTime = GetTickCount();
    s.undoCaptured = false;
    const double dx = s.x - s.pivot[0], dy = s.y - s.pivot[1];
    s.haveDirection = dx * dx + dy * dy >= 4;
}
void Update(MMDApp *app) {
    auto &s = app->boneSelectionDrag;
    if (!s.model)
        return;
    if (app->SelectedModel() != s.model || app->CurrentFrame() != s.frame ||
        app->PlaybackActive() || app->EditMode() != ViewportEditMode::Bone ||
        mdl::Bones(s.model) != s.table || mdl::Mdl(s.model)->selectedBone != s.picked ||
        s.target >= static_cast<int>(mdl::Mdl(s.model)->boneCount) ||
        s.picked >= static_cast<int>(mdl::Mdl(s.model)->boneCount) ||
        !Editable(app, s.model, s.table[s.target]) || Fixed(s.table[s.target])) {
        End(app);
        return;
    }
    // MMM distinguishes a click from a marker drag with a 150 ms hold.
    // Once active, even a one-pixel angular move is applied without a deadzone.
    if (GetTickCount() - s.pressTime <= 150)
        return;
    const int x = app->MouseX(), y = app->MouseY(), modifiers = Modifiers(app);
    const double dx = x - s.pivot[0], dy = y - s.pivot[1];
    const bool direction = dx * dx + dy * dy >= 4;
    if (modifiers != s.modifiers || !direction || !s.haveDirection) {
        // Rebase at modifier transitions or a degenerate pivot crossing, so
        // changing sensitivity or resuming a direction cannot jump the pose.
        std::memcpy(s.start.rotQuat, s.table[s.target].rotQuat, sizeof(s.start.rotQuat));
        s.angle = 0;
        s.modifiers = modifiers;
        s.x = x;
        s.y = y;
        s.haveDirection = direction;
        return;
    }
    const double px = s.x - s.pivot[0], py = s.y - s.pivot[1];
    // Signed increments unwrap the +/-pi boundary without changing the
    // reference's one-to-one angular response or accumulating pose error.
    const double delta = std::atan2(px * dy - py * dx, px * dx + py * dy);
    s.x = x;
    s.y = y;
    if (delta == 0)
        return;
    s.angle += delta;
    float q[4];
    std::memcpy(q, s.start.rotQuat, sizeof(q));
    const float speed = modifiers == 1 ? 10.f : modifiers == 2 ? .02f : 1.f;
    Rotate(q, Read(s.axis), static_cast<float>(s.angle * speed));
    const bool pmx = mdl::Mdl(s.model)->physicsMode == 2;
    if (!Constrain(s.table[s.target], pmx,
                   FixedAxis(s.table[s.target], pmx, s.table, mdl::Mdl(s.model)->boneCount), q))
        return;
    auto &bone = s.table[s.target];
    bool changed = false;
    for (int k = 0; k < 4; ++k)
        changed |= std::abs(q[k] - bone.rotQuat[k]) > 1e-7f;
    if (!changed)
        return;
    auto *record = mdl::Mdl(s.model);
    if (!s.undoCaptured) {
        const auto selected = record->boneSelection[s.target];
        record->boneSelection[s.target] = 1;
        PushBoneEditUndo(app);
        record->boneSelection[s.target] = selected;
        s.undoCaptured = true;
    }
    std::memcpy(bone.rotQuat, q, sizeof(q));
    if (record->bonePhysicsState)
        record->bonePhysicsState[s.target] = 1;
    // Registration saves selected channels, including the indirectly edited
    // ancestor. Keep the picked marker active throughout this gesture.
    if (!record->boneSelection[s.target]) {
        record->boneSelection[s.target] = 1;
        if (app->Renderer() && app->PanelDC())
            PostLanguageSweep(app);
    }
    app->SceneModified() = 1;
    app->state.messageSeen = 1;
}
} // namespace mikumikustudio::bone_selection_drag
