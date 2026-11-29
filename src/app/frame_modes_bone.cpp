// ===========================================================================
// Bone-drag stage of the frame driver (VA region 0x475A6E..0x477220)
// ===========================================================================
// When a drag is active and a model/bone is selected, modes 1..6 of the
// SECOND-stage mode field (app+844; the first-stage dispatch at 0x46B121
// reads app+836) are reinterpreted as bone rotation:
//   mode 1 : horizontal handle, rotate around the view's vertical axis
//   mode 2 : vertical handle, rotate around the yaw-only horizontal axis
//   mode 3 : view-plane rotation - the delta of atan2(dx,dy) between the
//            drag origin->previous and origin->current mouse vectors,
//            wrapped to +-6.28 rad
//            MMS: a press in the open quadrants of the rotate cursor (between
//            the ring and the centre, off both bars) starts the movement-driven
//            free rotation from the pose and cursor position at mouse-down
//   modes 4/5/6 : around the selected bone's local axes (columns of the
//            bone matrix at +0xB4 in "direct" mode app+650676==1, else the
//            basis built by 0x40E670)
// The axis is transformed into the bone's frame by the rows of the bone
// matrix (+0xB4/+0xC4/+0xD4) and a delta quaternion (sin/cos of the scaled
// drag angle; 0x476D6D/0x476DA3 contain no additional half-angle multiply)
// is post-multiplied onto the bone's
// rotation quaternion at +0x14C via D3DXQuaternionMultiply, after setting
// the per-bone dirty flag (model+11672 array).
//
// Scale chain (doubles in .data, verified from the instruction stream):
//   base angle = mouse delta * 0.005   (dbl 0x52E9C0)
//   selector A (app+36==3)  -> *5.0    (dbl 0x52A270, coarse)
//   selector B (app+192==3) -> *0.1    (dbl 0x52BEA8, fine)
//   mode 3 wrap constants +-6.28       (dbl 0x52E8E0 / 0x52E8E8)
//   accessory/light drags   *0.01      (dbl 0x52E9C8)
//
// When app+658292 != 0 the same modes edit records instead of the bone:
//   accessory (app+650420==0): records at app+658300, stride 0xAC, fields
//     +0x40/+0x44/+0x48, "%3.2f" echo to edits 715/716/717 (0x2CB..0x2CD);
//   otherwise: records at app+658480, stride 0x8C, fields +0x30/+0x34/+0x38,
//     echo to edits 754/755/756 (0x2F2..0x2F4).
// Movable selection roots retain the propagation from 0x476E42..0x477257.
// Rotation-only selections rotate at their own joints, including selected
// parent/child pairs, using each bone's coordinate axes and constraints.
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include "../plugins/native_model_physics.hpp"

#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/bone_edit_axes.hpp"
#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"

namespace mikumikustudio {
struct BoneTrackballDrag {
    struct Pose {
        float rotation[4], translation[3], worldPoint[3];
        float screenRight[3], screenUp[3]; // parent-local axes at mouse-down
        bool rotate, orbit;
        unsigned char dirty;
    };
    std::map<int, Pose> poses;
    unsigned slot, count;
    int selected, lastX, lastY;
    const mdl::BoneKey* keys;
    double dx = 0, dy = 0;
};

#if !MMD_ORIGINAL_PROFILE
namespace plugins { void PhysicsDraftFieldFilled(MMDApp*, HWND); }
#endif

void ViewWorldAxis(MMDApp* app, int axis, float out[3]);
namespace {

constexpr double kAngBase = 0.004999999888241291; // dbl 0x52E9C0
constexpr double kCoarse = 5.0;       // dbl 0x52A270
constexpr double kFine = 0.10000000149011612; // dbl 0x52BEA8 (0.1f image)
constexpr double kWrap = 6.28;        // dbl 0x52E8E8 (+) / 0x52E8E0 (-)
constexpr double kAccDrag = 0.01;     // dbl 0x52E9C8

float OriginalSinTimes(float angle, float factor) {
#if defined(_M_IX86)
    float sine;
    float result;
    __asm {
        fld angle
        fsin
        fstp sine
        fld sine
        fmul factor
        fstp result
    }
    return result;
#else
    return static_cast<float>(std::sin(angle) * factor);
#endif
}

float OriginalCos(float angle) {
#if defined(_M_IX86)
    float result;
    __asm {
        fld angle
        fcos
        fstp result
    }
    return result;
#else
    return static_cast<float>(std::cos(angle));
#endif
}

// SJIS bone-name needles (.rdata 0x52B7F0..0x52B81C); memcmp lengths in the
// original include the NUL byte.
const char kNeedleStrstr[] = "\x8E\x77";                    // 0x52B7F0
const char kNameR1[] = "\x89\x45\x8E\xE8\x8E\xF1";          // 0x52B7F4 (7)
const char kNameR2[] = "\x89\x45\x82\xD0\x82\xB6";          // 0x52B7FC (7)
const char kNameR3[] = "\x89\x45\x98\x72";                  // 0x52B804 (5)
const char kNameL1[] = "\x8D\xB6\x8E\xE8\x8E\xF1";          // 0x52B80C (7)
const char kNameL2[] = "\x8D\xB6\x82\xD0\x82\xB6";          // 0x52B814 (7)
const char kNameL3[] = "\x8D\xB6\x98\x72";                  // 0x52B81C (5)

float* Vec3Normalize(float v[3]) {
    auto& d = d3dx::Get();
    if (d.Load())
        return d.vec3Normalize(v, v);
    const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len != 0.0f) {
        v[0] /= len;
        v[1] /= len;
        v[2] /= len;
    }
    return v;
}

void QuatMultiply(float out[4], const float a[4], const float b[4]) {
    auto& d = d3dx::Get();
    if (d.Load()) {
        d.quatMultiply(out, a, b);
        return;
    }
    // D3DXQuaternionMultiply: out = b (x) a, layout x,y,z,w
    out[0] = b[3] * a[0] + b[0] * a[3] + b[1] * a[2] - b[2] * a[1];
    out[1] = b[3] * a[1] - b[0] * a[2] + b[1] * a[3] + b[2] * a[0];
    out[2] = b[3] * a[2] + b[0] * a[1] - b[1] * a[0] + b[2] * a[3];
    out[3] = b[3] * a[3] - b[0] * a[0] - b[1] * a[1] - b[2] * a[2];
}

// Rotation channels carry orientation only. Keep this separate from the raw
// multiply: the selected-root orbit below also multiplies position vectors.
void NormalizeRotation(float rotation[4]) {
    double length2 = 0.0;
    for (int i = 0; i < 4; ++i)
        length2 += double(rotation[i]) * rotation[i];
    if (!std::isfinite(length2) || length2 == 0.0) {
        rotation[0] = rotation[1] = rotation[2] = 0.0f;
        rotation[3] = 1.0f;
        return;
    }
    const double inverseLength = 1.0 / std::sqrt(length2);
    for (int i = 0; i < 4; ++i)
        rotation[i] = static_cast<float>(double(rotation[i]) * inverseLength);
}

void ApplyRotation(float rotation[4], const float delta[4]) {
    float before[4], result[4];
    std::memcpy(before, rotation, sizeof(before));
    // Normalize before multiplying as well, so an old drifted pose cannot
    // overflow the float quaternion product during the next edit.
    NormalizeRotation(before);
    QuatMultiply(result, before, delta);
    NormalizeRotation(result);
    std::memcpy(rotation, result, sizeof(result));
}

unsigned char* CurrentModel(MMDApp* app) {
    return app->SelectedModelSlot() < kModelSlotCount ? app->SelectedModel() : nullptr;
}

bool BoneHudAllows(const mdl::ModelRecord& model, const mdl::BoneRecord& bone,
                   bool rotation) noexcept {
    if (model.physicsMode == 2)
        return (bone.flags & (rotation ? mdl::kBoneFlagRotatable : mdl::kBoneFlagMovable)) != 0;
    const bool moveControl = bone.type == mdl::BoneType::Move || bone.type == mdl::BoneType::Ik;
    return moveControl || (rotation && BoneRotatesInPlace(bone.type));
}

bool IsSelectedRoot(unsigned char* model, int index, bool excludeSelected) {
    const auto& record = *mdl::Mdl(model);
    const auto* selected = record.boneSelection;
    if (selected == nullptr || selected[index] == 0)
        return false;
    if (excludeSelected && index == record.selectedBone)
        return false;
    auto* bones = mikumikustudio::mdl::Bones(model);
    const mdl::BoneRecord& bone = bones[index];
    if (!BoneHudAllows(record, bone, false))
        return false;
    const int parent = bone.parent;
    return parent == -1 || selected[parent] == 0;
}

void TransformBoneVector(const mdl::BoneRecord& bone, const float matrix[16],
                         const float in[3], float out[3]) {
    out[0] = matrix[0] * in[0] + matrix[4] * in[1] + matrix[8] * in[2];
    out[1] = matrix[1] * in[0] + matrix[5] * in[1] + matrix[9] * in[2];
    out[2] = matrix[2] * in[0] + matrix[6] * in[1] + matrix[10] * in[2];
}

void BoneWorldPoint(const mdl::BoneRecord& bone, float out[3]) {
    const float rest[3] = {bone.position[0], bone.position[1],
                           bone.position[2]};
    TransformBoneVector(bone, bone.matInit, rest, out);
    out[0] += bone.matInit[12];
    out[1] += bone.matInit[13];
    out[2] += bone.matInit[14];
}

void ApplySelectedRootTranslation(unsigned char* model, const float delta[3]) {
    auto* bones = mikumikustudio::mdl::Bones(model);
    auto* dirty = mikumikustudio::mdl::Mdl(model)->bonePhysicsState;
    const int count = mikumikustudio::mdl::Mdl(model)->boneCount;
    if (bones == nullptr)
        return;
    for (int i = 0; i < count; ++i) {
        if (!IsSelectedRoot(model, i, false))
            continue;
        mdl::BoneRecord& bone = bones[i];
        // `delta` is expressed in world coordinates.  matWorld stores the
        // parent rotation (the local-to-world basis), so use its transpose to
        // write the position channel in the bone's parent-local coordinates.
        float localDelta[3]{};
        const float* parent = bone.matWorld;
        localDelta[0] = parent[0] * delta[0] + parent[1] * delta[1] + parent[2] * delta[2];
        localDelta[1] = parent[4] * delta[0] + parent[5] * delta[1] + parent[6] * delta[2];
        localDelta[2] = parent[8] * delta[0] + parent[9] * delta[1] + parent[10] * delta[2];
        bone.trans[0] += localDelta[0];
        bone.trans[1] += localDelta[1];
        bone.trans[2] += localDelta[2];
        if (dirty != nullptr)
            dirty[i] = 1;
    }
}

void EchoRecord(HWND dialog, int id, const char* format, float value) {
    char text[256]{};
    sprintf_s(text, sizeof(text), format, value);
    SetWindowTextA(GetDlgItem(dialog, id), text);
#if !MMD_ORIGINAL_PROFILE
    if (plugins::BoundPhysicsModelDraft(g_Block)) {
        // The rendered numeric echo is not a new user edit. Preserve the
        // higher precision scratch value on a later OK/selection change.
        plugins::PhysicsDraftFieldFilled(g_Block, GetDlgItem(dialog, id));
    }
#endif
}

bool EditModeRecord(MMDApp* app, int mode) {
    HWND dialog = app->state.frameCopyDialog;
    if (dialog == nullptr)
        return false;
    const int dy = app->MouseY() - app->PreviousMouseY();

    if (mode >= 4 && mode <= 6) {
        const int axis = mode - 4;
        if (app->state.physicsEditorJointPage != 0) {
            // Physics-editor joint page: drag edits the joint rotation
            // (dialog edits 754..756).
            auto* joints =
                static_cast<mikumikustudio::mdl::JointRecord*>(
                    app->state.jointScratchArray);
            const int index = app->state.selectedJointIndex;
            if (joints != nullptr && index >= 0) {
                float& value = joints[index].rotation[axis];
                value = static_cast<float>(value -
                    static_cast<double>(dy) * kAccDrag);
                EchoRecord(dialog, 754 + axis, "%3.2f",
                    value / g_ConvB52B768 * g_ConvA52B760);
            }
        } else {
            // Rigid-body page: drag edits the body rotation (715..717).
            auto* bodies =
                static_cast<mikumikustudio::mdl::RigidRecord*>(
                    app->state.rigidScratchArray);
            const int index = app->state.selectedRigidIndex;
            if (bodies != nullptr && index >= 0) {
                float& value = bodies[index].rotation[axis];
                value = static_cast<float>(value -
                    static_cast<double>(dy) * kAccDrag);
                EchoRecord(dialog, 715 + axis, "%3.2f",
                    value / g_ConvB52B768 * g_ConvA52B760);
            }
        }
        return true;
    }

    if (mode >= 10 && mode <= 12) {
        const int axis = mode - 10;
        constexpr double kStep = 0.05000000074505806;
        if (app->state.physicsEditorJointPage != 0) {
            // Joint position drag (744..746).
            auto* joints =
                static_cast<mikumikustudio::mdl::JointRecord*>(
                    app->state.jointScratchArray);
            const int index = app->state.selectedJointIndex;
            if (joints != nullptr && index >= 0) {
                float& value = joints[index].position[axis];
                value = static_cast<float>(value - dy * kStep);
                EchoRecord(dialog, 744 + axis, "%5.4f", value);
            }
        } else {
            // Rigid body: shift-drag scales the shape size (709..711),
            // plain drag moves the body (712..714).
            auto* bodies =
                static_cast<mikumikustudio::mdl::RigidRecord*>(
                    app->state.rigidScratchArray);
            const int index = app->state.selectedRigidIndex;
            if (bodies != nullptr && index >= 0) {
                const bool scale = app->ShiftModifierActive();
                float& value = scale ? bodies[index].size[axis]
                                     : bodies[index].position[axis];
                value = static_cast<float>(value - dy * kStep);
                if (scale && value < 0.1f)
                    value = 0.1f;
                EchoRecord(dialog, (scale ? 709 : 712) + axis, "%3.2f", value);
            }
        }
        return true;
    }
    return true;
}

double PrecisionMultiplier(MMDApp* app, double coarse) {
    if (app->ShiftModifierActive())
        return coarse;
    if (app->CtrlModifierActive())
        return 0.1;
    return 1.0;
}

void ApplyScreenPlaneBoneMove(MMDApp* app, unsigned char* model, int mode) {
    D3DRenderer* render = app->Renderer();
    if (render == nullptr)
        return;
    const int viewWidth = render->screenWidth;    // wrapper+120036
    const int viewHeight = render->screenHeight;  // wrapper+120040
    const float overlayScale = render->viewScale;  // wrapper+120048
    const int outputWidth = app->RenderWidth();
    const int outputHeight = app->RenderHeight();
    if (viewWidth == 0 || viewHeight == 0 || outputHeight == 0 ||
        overlayScale == 0.0f)
        return;

    const double mouseScale = app->state.selectedClipW;
    float delta[3]{};
    if (mode == 7 || mode == 9) {
        double amount = static_cast<double>(
            app->MouseX() - app->PreviousMouseX());
        amount *= mouseScale / viewWidth;
        amount *= static_cast<double>(outputWidth) / outputHeight;
        if (app->CameraPerspective() != 0)
            amount *= -static_cast<double>(app->CameraDistance()) * 0.9;
        amount /= overlayScale;
        amount *= PrecisionMultiplier(app, 10.0);
        const double yaw = app->CameraRotation()[1];
        delta[0] = static_cast<float>(std::cos(yaw) * amount);
        delta[2] = static_cast<float>(std::sin(yaw) * amount);
        ApplySelectedRootTranslation(model, delta);
    }

    if (mode == 8 || mode == 9) {
        double amount = static_cast<double>(
            app->PreviousMouseY() - app->MouseY());
        amount *= mouseScale / viewHeight;
        if (app->CameraPerspective() != 0)
            amount *= -static_cast<double>(app->CameraDistance()) * 0.95;
        else
            amount *= 1.05;
        amount /= overlayScale;
        amount *= PrecisionMultiplier(app, 10.0);
        const double pitch = -static_cast<double>(app->CameraRotation()[0]);
        const double yaw = -static_cast<double>(app->CameraRotation()[1]);
        delta[0] = static_cast<float>(std::sin(yaw) * std::sin(pitch) * amount);
        delta[1] = static_cast<float>(std::cos(pitch) * amount);
        delta[2] = static_cast<float>(std::cos(yaw) * std::sin(pitch) * amount);
        ApplySelectedRootTranslation(model, delta);
    }
}

void ApplyLocalAxisBoneMove(MMDApp* app, unsigned char* model, int mode) {
    const int selectedIndex = mikumikustudio::mdl::Mdl(model)->selectedBone;
    if (selectedIndex < 0)
        return;
    auto* bones = mikumikustudio::mdl::Bones(model);
    if (bones == nullptr)
        return;
    mdl::BoneRecord& selected = bones[selectedIndex];

    double step = 0.05000000074505806;
    if (app->ShiftModifierActive())
        step = 0.5;
    else if (app->CtrlModifierActive())
        step = 0.004999999888241291;
    const int mouseDelta = mode == 12
        ? app->MouseY() - app->PreviousMouseY()
        : app->PreviousMouseY() - app->MouseY();

    float delta[3]{};
    delta[mode - 10] = static_cast<float>(mouseDelta * step);
    const int coordinateState = EffectiveCoordinateState(app);
    if (coordinateState == 0) {
        float basis[16]{};
        BoneLocalAxes(app, basis);
        const int axis = mode - 10;
        const float amount = delta[axis];
        float local[3] = {
            basis[axis * 4 + 0] * amount,
            basis[axis * 4 + 1] * amount,
            basis[axis * 4 + 2] * amount};
        TransformBoneVector(selected, selected.matInit, local, delta);
    } else if (coordinateState == 2) {
        // View mode is useful for screen-oriented posing; global mode already
        // has the unit world direction in `delta`.
        float viewAxis[3]{};
        ViewWorldAxis(app, mode - 10, viewAxis);
        delta[0] = viewAxis[0] * static_cast<float>(mouseDelta * step);
        delta[1] = viewAxis[1] * static_cast<float>(mouseDelta * step);
        delta[2] = viewAxis[2] * static_cast<float>(mouseDelta * step);
    }
    ApplySelectedRootTranslation(model, delta);
}

}  // namespace

bool BonePoseChannelAllowed(const mdl::ModelRecord& model, int bone, bool rotation) noexcept {
    return BoneHudAllows(model, model.boneTable[bone], rotation);
}

bool SelectedBoneHudAllows(MMDApp* app, bool rotation) noexcept {
    // The same axis cells also operate on the physics editor's own records.
    if (app->state.frameCopyDialog) return true;
    auto* model = CurrentModel(app);
    if (!model) return false;
    const auto& record = *mdl::Mdl(model);
    const int index = record.selectedBone;
    return record.boneTable && index >= 0 && static_cast<unsigned>(index) < record.boneCount &&
        BoneHudAllows(record, record.boneTable[index], rotation);
}

// VA 0x0040E670 - local-axis basis matrix of the selected bone.
// Fills a 16-float matrix: identity, unless the selected bone carries local
// axes (bone+520..528 non-zero and model physicsMode==2 -> orthonormalized
// basis from bone+520 and bone+532) or its name matches one of the arm
// prefixes (memcmp/strstr above) -> 2D basis from the bone->parent(+460)
// direction (bone+308/+312).
void BoneLocalAxesForBone(unsigned char* model, int index, float out[16]) {
    for (int i = 0; i < 16; ++i)
        out[i] = 0.0f;
    out[0] = out[5] = out[10] = out[15] = 1.0f;

    if (model == nullptr || index < 0 ||
        static_cast<unsigned>(index) >= mdl::Mdl(model)->boneCount)
        return;
    auto* bones = mikumikustudio::mdl::Bones(model);
    if (bones == nullptr)
        return;
    const mdl::BoneRecord& bone = bones[index];

    const bool hasAxes = !(bone.localAxes[0] == 0.0f &&
                           bone.localAxes[1] == 0.0f &&
                           bone.localAxes[2] == 0.0f);
    if (hasAxes && mdl::Mdl(model)->physicsMode == 2) {
        float a[3] = {bone.localAxes[0], bone.localAxes[1],
                      bone.localAxes[2]};
        float b[3] = {bone.localAxes[3], bone.localAxes[4],
                      bone.localAxes[5]};
        Vec3Normalize(a);
        Vec3Normalize(b);
        float c[3] = {b[1] * a[2] - b[2] * a[1],
                      b[2] * a[0] - b[0] * a[2],
                      b[0] * a[1] - b[1] * a[0]};
        Vec3Normalize(c);
        c[0] = -c[0];
        c[1] = -c[1];
        c[2] = -c[2];
        float e[3] = {c[2] * a[1] - c[1] * a[2],
                      a[2] * c[0] - c[2] * a[0],
                      a[0] * c[1] - c[0] * a[1]};
        Vec3Normalize(e);
        out[0] = a[0];
        out[1] = a[1];
        out[2] = a[2];
        out[4] = c[0];
        out[5] = c[1];
        out[6] = c[2];
        out[8] = e[0];
        out[9] = e[1];
        out[10] = e[2];
    } else {
        const char* name = bone.name;
        if (!std::memchr(name, 0, sizeof(bone.name)))
            return;
        if (std::memcmp(name, kNameR1, 7) == 0 ||
            std::memcmp(name, kNameR2, 7) == 0 ||
            std::memcmp(name, kNameR3, 5) == 0 ||
            std::memcmp(name, kNameL1, 7) == 0 ||
            std::memcmp(name, kNameL2, 7) == 0 ||
            std::memcmp(name, kNameL3, 5) == 0 ||
            std::strstr(name, kNeedleStrstr) != nullptr) {
            if (bone.tailBone < 0 ||
                static_cast<unsigned>(bone.tailBone) >= mdl::Mdl(model)->boneCount)
                return;
            const mdl::BoneRecord& p = bones[bone.tailBone];
            const float dx = p.position[0] - bone.position[0];
            const float dy = p.position[1] - bone.position[1];
            const float len = std::sqrt(dx * dx + dy * dy);
            if (!std::isfinite(len) || len <= 0.0f)
                return;
            out[0] = dx / len;
            out[1] = dy / len;
            out[4] = -out[1];
            out[5] = out[0];
        }
    }
}
void BoneLocalAxes(MMDApp* app, float out[16]) {
    unsigned char* model = app ? app->SelectedModel() : nullptr;
    BoneLocalAxesForBone(model, model ? mdl::Mdl(model)->selectedBone : -1, out);
}

// Convert a world-space direction into the parent-local frame used by a
// bone's position/rotation channels.  matWorld is the parent rotation-only
// matrix; the transpose is its inverse for the orthonormal PMX basis.
void WorldAxisToParentLocal(const mdl::BoneRecord& bone, const float world[3],
                            float local[3]) {
    const float* parent = bone.matWorld;
    local[0] = parent[0] * world[0] + parent[1] * world[1] + parent[2] * world[2];
    local[1] = parent[4] * world[0] + parent[5] * world[1] + parent[6] * world[2];
    local[2] = parent[8] * world[0] + parent[9] * world[1] + parent[10] * world[2];
}

void ViewWorldAxis(MMDApp* app, int axis, float out[3]) {
    out[0] = out[1] = out[2] = 0.0f;
    if (axis < 0 || axis > 2)
        return;

    float local[3] = {0.0f, 0.0f, 0.0f};
    local[axis] = 1.0f;
    auto& d3 = d3dx::Get();
    if (!d3.Load() || d3.rotX == nullptr || d3.rotY == nullptr ||
        d3.rotZ == nullptr || d3.multiply == nullptr) {
        std::memcpy(out, local, sizeof(local));
        return;
    }

    // SetupFrameWorldTransform applies R = Ry * Rx * Rz to world vectors.
    // View axes are the inverse basis, R^-1 = Rz^-1 * Rx^-1 * Ry^-1;
    // multiplying the inverse rotations in the old order made view mode act
    // like local mode whenever yaw and pitch were both non-zero.
    d3dx::D3DXMATRIXF rx{}, ry{}, rz{}, zrx{}, inverse{};
    d3.rotX(&rx, -app->CameraPitch());
    d3.rotY(&ry, -app->CameraYaw());
    d3.rotZ(&rz, -app->CameraRoll());
    d3.multiply(&zrx, &rz, &rx);
    d3.multiply(&inverse, &zrx, &ry);
    out[0] = inverse.m[0][0] * local[0] +
             inverse.m[1][0] * local[1] +
             inverse.m[2][0] * local[2];
    out[1] = inverse.m[0][1] * local[0] +
             inverse.m[1][1] * local[1] +
             inverse.m[2][1] * local[2];
    out[2] = inverse.m[0][2] * local[0] +
             inverse.m[1][2] * local[1] +
             inverse.m[2][2] * local[2];
    const float length = std::sqrt(out[0] * out[0] + out[1] * out[1] +
                                   out[2] * out[2]);
    if (length > 1.0e-6f) {
        out[0] /= length;
        out[1] /= length;
        out[2] /= length;
    }
}

void BeginBoneTrackballDrag(MMDApp* app) {
    app->boneTrackballDrag.reset();
    auto* model = CurrentModel(app);
    if (!model) return;
    const auto& record = *mdl::Mdl(model);
    const int active = record.selectedBone;
    if (!record.boneTable || active < 0 || unsigned(active) >= record.boneCount) return;

    auto drag = std::make_shared<BoneTrackballDrag>();
    drag->slot = app->SelectedModelSlot();
    drag->count = record.boneCount;
    drag->selected = active;
    drag->keys = record.boneKeys;
    drag->lastX = app->MouseX();
    drag->lastY = app->MouseY();
    float right[3], up[3];
    ViewWorldAxis(app, 0, right);
    ViewWorldAxis(app, 1, up);
    for (unsigned i = 0; i < record.boneCount; ++i) {
        if (i != unsigned(active) && (!record.boneSelection || !record.boneSelection[i])) continue;
        const auto& bone = record.boneTable[i];
        const bool orbit = IsSelectedRoot(model, i, true);
        const bool rotate = BoneHudAllows(record, bone, true) &&
            (i == unsigned(active) || orbit || BoneRotatesInPlace(bone.type));
        if (!orbit && !rotate) continue;
        auto& pose = drag->poses[i];
        pose.rotate = rotate;
        pose.orbit = orbit;
        pose.dirty = record.bonePhysicsState ? record.bonePhysicsState[i] : 0;
        std::memcpy(pose.rotation, bone.rotQuat, sizeof(pose.rotation));
        std::memcpy(pose.translation, bone.trans, sizeof(pose.translation));
        BoneWorldPoint(bone, pose.worldPoint);
        WorldAxisToParentLocal(bone, right, pose.screenRight);
        WorldAxisToParentLocal(bone, up, pose.screenUp);
    }
    app->boneTrackballDrag = std::move(drag);
}

namespace {
// Compute from the target bone without changing the active selection or
// evaluating the hierarchy mid-drag. Every joint sees the same starting pose.
bool BoneRotationParameters(MMDApp* app, unsigned char* model, int sel, int mode,
                            float axis[3], float& ang) {
    auto* bones = mikumikustudio::mdl::Bones(model);
    mdl::BoneRecord& bone = bones[sel];

    const bool selA = app->state.shiftModifierState == 3;  // coarse selector
    const bool selB = app->state.ctrlModifierState == 3;   // fine selector
    const auto scaleOf = [&](float base) -> float {
        if (selA)
            return static_cast<float>(kCoarse * base);
        if (selB)
            return static_cast<float>(kFine * base);
        return base;
    };

    ang = 0.0f;
    axis[0] = axis[1] = axis[2] = 0.0f;
    const float* matInit = bone.matInit;
    const float* matWorld = bone.matWorld;

    if (mode == 1) {
        const float base = static_cast<float>(
            static_cast<double>(app->state.previousMouseX -
                                app->state.mouseX) * kAngBase);
        ang = scaleOf(base);
        const double aX = -static_cast<double>(app->CameraRotation()[0]);
        const double aY = -static_cast<double>(app->CameraRotation()[1]);
        const float ax = static_cast<float>(std::cos(aX));
        const float ay = static_cast<float>(std::sin(aY) * std::sin(aX));
        const float az = static_cast<float>(std::cos(aY) * std::sin(aX));
        axis[0] = matWorld[1] * ax + matWorld[0] * ay + matWorld[2] * az;
        axis[1] = matWorld[6] * az + matWorld[4] * ay + matWorld[5] * ax;
        axis[2] = matWorld[10] * az + matWorld[9] * ax + matWorld[8] * ay;
    } else if (mode == 2) {
        const float base = static_cast<float>(
            static_cast<double>(app->state.previousMouseY -
                                app->state.mouseY) * kAngBase);
        ang = scaleOf(base);
        // MMD 9.32 x64 0x14003319A..0x1400332BD uses positive yaw for
        // both components. Mixing cos(pitch) with sin(-yaw) tilts this
        // axis and reverses its Z component, even after normalization.
        const double yaw = static_cast<double>(app->CameraYaw());
        const float ax = static_cast<float>(std::cos(yaw));
        const float az = static_cast<float>(std::sin(yaw));
        axis[0] = matWorld[0] * ax + matWorld[2] * az;
        axis[1] = matWorld[4] * ax + matWorld[6] * az;
        axis[2] = matWorld[8] * ax + matWorld[10] * az;
    } else if (mode == 3 && app->boneTrackballDrag) {
        const auto& drag = *app->boneTrackballDrag;
        const auto pose = drag.poses.find(sel);
        const double distance = std::hypot(drag.dx, drag.dy);
        if (pose == drag.poses.end() || distance == 0)
            return false;
        ang = static_cast<float>(distance * kAngBase);
        const float cameraX = static_cast<float>(-drag.dy / distance);
        const float cameraY = static_cast<float>(-drag.dx / distance);
        for (unsigned k = 0; k < 3; ++k)
            axis[k] = pose->second.screenRight[k] * cameraX + pose->second.screenUp[k] * cameraY;
    } else if (mode == 3) {
        const double angCurRad = std::atan2(
            static_cast<double>(app->state.mouseX - app->state.dragOriginX),
            static_cast<double>(app->state.mouseY - app->state.dragOriginY));
        const double angPrevRad = std::atan2(
            static_cast<double>(app->state.previousMouseX -
                                app->state.dragOriginX),
            static_cast<double>(app->state.previousMouseY -
                                app->state.dragOriginY));
        float ang1 = static_cast<float>(angCurRad * g_MouseScaleA);
        float ang2 = static_cast<float>(angPrevRad * g_MouseScaleA);
        if (kWrap < static_cast<double>(ang1) - ang2)
            ang2 = static_cast<float>(ang2 + kWrap);
        if (static_cast<double>(ang1) - ang2 < -kWrap)
            ang1 = static_cast<float>(ang1 + kWrap);
        ang = scaleOf(ang1 - ang2);
        const double aX = -static_cast<double>(app->CameraRotation()[0]);
        const double aY = -static_cast<double>(app->CameraRotation()[1]);
        const float ax = -static_cast<float>(std::sin(aX));
        const float ay = static_cast<float>(std::sin(aY) * std::cos(aX));
        const float az = static_cast<float>(std::cos(aY) * std::cos(aX));
        axis[0] = matWorld[1] * ax + matWorld[0] * ay + matWorld[2] * az;
        axis[1] = matWorld[6] * az + matWorld[4] * ay + matWorld[5] * ax;
        axis[2] = matWorld[10] * az + matWorld[9] * ax + matWorld[8] * ay;
    } else {
        // modes 4/5/6 - rotate about the selected coordinate-system axis:
        // local uses the bone's own axes, global uses the world axes, and view uses the
        // screen axes. The axis is expressed in the bone's parent frame,
        // which is the space rotQuat lives in (matWorld is the parent's world basis,
        // so multiplying by its transpose converts a world direction).
        const int coordinateState = EffectiveCoordinateState(app);
        const float base = static_cast<float>(
            static_cast<double>(app->state.previousMouseY -
                                app->state.mouseY) * kAngBase);
        ang = scaleOf(base);
        // "direct" mode selector 0x9EDB4 (physicsEditorJointPage; the pre-promotion call
        // read offset 650076, an unpinned typo of the pinned 650676)
        if (app->state.physicsEditorJointPage == 1) {
            const std::size_t k = static_cast<std::size_t>(mode - 4);
            axis[0] = matWorld[k];
            axis[1] = matWorld[4 + k];
            axis[2] = matWorld[8 + k];
        } else if (coordinateState == 1 || coordinateState == 2) {
            const std::size_t k = static_cast<std::size_t>(mode - 4);
            float worldAxis[3] = {0.0f, 0.0f, 0.0f};
            if (coordinateState == 2)
                ViewWorldAxis(app, static_cast<int>(k), worldAxis);
            else
                worldAxis[k] = 1.0f;
            axis[0] = matWorld[0] * worldAxis[0] + matWorld[1] * worldAxis[1] +
                      matWorld[2] * worldAxis[2];
            axis[1] = matWorld[4] * worldAxis[0] + matWorld[5] * worldAxis[1] +
                      matWorld[6] * worldAxis[2];
            axis[2] = matWorld[8] * worldAxis[0] + matWorld[9] * worldAxis[1] +
                      matWorld[10] * worldAxis[2];
            Vec3Normalize(axis);
        } else {
            float basis[16];
            BoneLocalAxesForBone(model, sel, basis);
            const std::size_t r = static_cast<std::size_t>(mode - 4) * 4;
            const float mx = basis[r];
            const float my = basis[r + 1];
            const float mz = basis[r + 2];
            const float mid0 = matInit[8] * mz + matInit[0] * mx + matInit[4] * my;
            const float mid1 = matInit[9] * mz + matInit[1] * mx + matInit[5] * my;
            const float mid2 = matInit[10] * mz + matInit[6] * my + matInit[2] * mx;
            axis[0] = matWorld[1] * mid1 + matWorld[0] * mid0 + matWorld[2] * mid2;
            axis[1] = matWorld[6] * mid2 + matWorld[4] * mid0 + matWorld[5] * mid1;
            axis[2] = mid2 * matWorld[10] + matWorld[9] * mid1 + matWorld[8] * mid0;
            Vec3Normalize(axis);
        }
    }

    {
        const float dragAxis[] = {axis[0], axis[1], axis[2]};
        // ---- bone edit ------------------------------------------------------
        if ((bone.flags & mdl::kBoneFlagFixedAxis) ==
                mdl::kBoneFlagFixedAxis &&
            (bone.type == mdl::BoneType::UnderIk ||
             bone.type == mdl::BoneType::FixedAxis)) {
            if (mdl::Mdl(model)->physicsMode == 2) {
                axis[0] = bone.axis[0];
                axis[1] = bone.axis[1];
                axis[2] = bone.axis[2];
            } else {
                if (bone.tailBone < 0 ||
                    static_cast<unsigned>(bone.tailBone) >= mdl::Mdl(model)->boneCount)
                    return false;
                const mdl::BoneRecord& p = bones[bone.tailBone];
                axis[0] = p.position[0] - bone.position[0];
                axis[1] = p.position[1] - bone.position[1];
                axis[2] = p.position[2] - bone.position[2];
                Vec3Normalize(axis);
            }
            if (mode == 3 && app->boneTrackballDrag) {
                // Only travel along the allowed rotation contributes, even
                // after a long drag perpendicular to the fixed axis.
                Vec3Normalize(axis);
                const double length = std::hypot(double(dragAxis[0]), double(dragAxis[1]), double(dragAxis[2]));
                if (!std::isfinite(length) || length == 0) return false;
                const double projection = axis[0]*double(dragAxis[0]) + axis[1]*double(dragAxis[1]) +
                                          axis[2]*double(dragAxis[2]);
                ang *= static_cast<float>(std::clamp(projection / length, -1.0, 1.0));
            }
        }
        // View axes, direct-mode bases and authored fixed axes can have a
        // non-unit length. Without this, opposite drags multiply by |dq|^2
        // instead of cancelling, and the conjugate used for orbiting selected
        // roots is not an inverse. Normalize only the edit axis/orientation;
        // leave authored bone stretch and the world matrices untouched.
        const double axisLength2 = double(axis[0]) * axis[0] +
            double(axis[1]) * axis[1] + double(axis[2]) * axis[2];
        if (!std::isfinite(axisLength2) || axisLength2 == 0.0)
            return false;
        const double inverseAxisLength = 1.0 / std::sqrt(axisLength2);
        for (int i = 0; i < 3; ++i)
            axis[i] = static_cast<float>(double(axis[i]) * inverseAxisLength);
        return true;
    }
}

bool ApplyBoneRotation(MMDApp* app, unsigned char* model, int sel, int mode,
                       float dq[4]) {
    if (!BoneHudAllows(*mdl::Mdl(model), mdl::Bones(model)[sel], true))
        return false;
    float axis[3]{}, ang = 0.0f;
    if (!BoneRotationParameters(app, model, sel, mode, axis, ang) ||
        !std::isfinite(ang) || ang == 0.0f)
        return false;
    auto* dirty = mdl::Mdl(model)->bonePhysicsState;
    if (dirty != nullptr)
        dirty[sel] = 1;

    // 0x476D6D/0x476DA3: sin/cos of the FULL drag angle (the 0.5
    // half-angle multiplication does NOT exist in the instruction stream).
    dq[0] = OriginalSinTimes(ang, axis[0]);
    dq[1] = OriginalSinTimes(ang, axis[1]);
    dq[2] = OriginalSinTimes(ang, axis[2]);
    dq[3] = OriginalCos(ang);
    NormalizeRotation(dq);
    ApplyRotation(mdl::Bones(model)[sel].rotQuat, dq);
    return true;
}
}  // namespace

bool BoneRotationAxisWorld(MMDApp* app, unsigned char* model, int index,
                           int axis, float out[3], float* parentAxis) {
    out[0] = out[1] = out[2] = 0.0f;
    if (parentAxis != nullptr)
        parentAxis[0] = parentAxis[1] = parentAxis[2] = 0.0f;
    if (app == nullptr || model == nullptr || index < 0 || axis < 0 || axis > 2 ||
        static_cast<unsigned>(index) >= mdl::Mdl(model)->boneCount ||
        mdl::Bones(model) == nullptr)
        return false;
    const auto& bone = mdl::Bones(model)[index];
    if (!BoneHudAllows(*mdl::Mdl(model), bone, true))
        return false;
    float editAxis[3]{}, angle = 0.0f;
    if (!BoneRotationParameters(app, model, index, axis + 4, editAxis, angle))
        return false;
    TransformBoneVector(bone, bone.matWorld, editAxis, out);
    const double length2 = double(out[0]) * out[0] + double(out[1]) * out[1] +
        double(out[2]) * out[2];
    if (!std::isfinite(length2) || length2 == 0.0) {
        out[0] = out[1] = out[2] = 0.0f;
        return false;
    }
    const double inverseLength = 1.0 / std::sqrt(length2);
    for (int i = 0; i < 3; ++i)
        out[i] = static_cast<float>(double(out[i]) * inverseLength);
    if (parentAxis != nullptr)
        std::memcpy(parentAxis, editAxis, sizeof(editAxis));
    return true;
}

// VA region 0x475A6E..0x477220 - bone-drag stage.
void BoneEditModes(MMDApp* app) {
    const int mode = static_cast<int>(app->state.interactionDragMode);
    if (mode <= 0 || mode > 12)
        return;

    if ((mode <= 6 || mode >= 10) && app->state.frameCopyDialog != nullptr) {
        EditModeRecord(app, mode);
        return;
    }

    unsigned char* model = CurrentModel(app);
    if (model == nullptr)
        return;
    auto* record = mdl::Mdl(model);
    const int sel = record->selectedBone;
    auto* bones = mdl::Bones(model);
    if (bones == nullptr || sel < 0 ||
        static_cast<unsigned>(sel) >= record->boneCount)
        return;
    if (!BoneHudAllows(*record, bones[sel], mode <= 6))
        return;

    if (mode >= 7 && mode <= 9) {
        ApplyScreenPlaneBoneMove(app, model, mode);
        return;
    }
    if (mode >= 10) {
        ApplyLocalAxisBoneMove(app, model, mode);
        return;
    }

    auto* drag = mode == 3 ? app->boneTrackballDrag.get() : nullptr;
    if (drag) {
        if (drag->slot != app->SelectedModelSlot() || drag->selected != sel ||
            drag->count != record->boneCount || drag->keys != record->boneKeys) return;
        if (app->MouseX() == drag->lastX && app->MouseY() == drag->lastY) return;
        // Accumulate pointer travel in the screen plane so a change of gain
        // applies only to new movement. Compose the resulting rotation once.
        const double gain = app->ShiftModifierState() == 3 ? kCoarse :
                            app->CtrlModifierState() == 3 ? kFine : 1.0;
        drag->dx += (double(app->MouseX()) - drag->lastX) * gain;
        drag->dy += (double(app->MouseY()) - drag->lastY) * gain;
        drag->lastX = app->MouseX();
        drag->lastY = app->MouseY();
        for (const auto& [index, pose] : drag->poses) {
            if (pose.rotate) std::memcpy(bones[index].rotQuat, pose.rotation, sizeof(pose.rotation));
            if (pose.orbit) std::memcpy(bones[index].trans, pose.translation, sizeof(pose.translation));
            if (record->bonePhysicsState) record->bonePhysicsState[index] = pose.dirty;
        }
        if (drag->dx == 0 && drag->dy == 0) return;
    }

    float dq[4]{};
    if (ApplyBoneRotation(app, model, sel, mode, dq)) {
        const mdl::BoneRecord& bone = bones[sel];
        auto* dirty = record->bonePhysicsState;

        // Preserve the existing Move/Ik root orbit around the active bone.
        // Selected children inherit this movement through their parents.
        {
            float piv[3]{};
            if (drag) std::memcpy(piv, drag->poses.at(sel).worldPoint, sizeof(piv));
            else BoneWorldPoint(bone, piv);
            const float invq[4] = {-dq[0], -dq[1], -dq[2], dq[3]};
            const int n = mikumikustudio::mdl::Mdl(model)->boneCount;
            for (int i = 0; i < n; ++i) {
                mdl::BoneRecord& ch = bones[i];
                if (!IsSelectedRoot(model, i, true))
                    continue;
                float point[3]{};
                if (drag) {
                    const auto start = drag->poses.find(i);
                    if (start == drag->poses.end() || !start->second.orbit) continue;
                    std::memcpy(point, start->second.worldPoint, sizeof(point));
                } else BoneWorldPoint(ch, point);
                if (dirty != nullptr)
                    dirty[i] = 1;                    // t4 mark (0x476FB2)
                const float off[4] = {
                    point[0] - piv[0], point[1] - piv[1], point[2] - piv[2],
                    0.0f};
                float r1[4], r2[4];
                QuatMultiply(r1, invq, off);         // 0x4770A6
                QuatMultiply(r2, r1, dq);            // 0x4770FB sandwich
                ch.trans[0] += r2[0] - off[0];
                ch.trans[1] += r2[1] - off[1];
                ch.trans[2] += r2[2] - off[2];
                if (BoneHudAllows(*record, ch, true))
                    ApplyRotation(ch.rotQuat, dq);  // 0x4771EB
            }
        }
    }

    const auto* selected = record->boneSelection;
    if (selected == nullptr)
        return;
    for (unsigned i = 0; i < record->boneCount; ++i) {
        if (i == static_cast<unsigned>(sel) || selected[i] == 0)
            continue;
        const auto type = bones[i].type;
        if (!BoneRotatesInPlace(type))
            continue;
        // Unlike movable roots, rotation-only bones have individual pivots.
        // Include selected children so several finger joints can curl in one
        // drag; do not write their position channels or reuse the active axis.
        float jointDelta[4]{};
        ApplyBoneRotation(app, model, static_cast<int>(i), mode, jointDelta);
    }
}

}  // namespace mikumikustudio
