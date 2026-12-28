#include "mikumikustudio/ui_metrics.hpp"
#include "mikumikustudio/pmx21.hpp"
#include "mikumikustudio/physics_scale.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/bone_transform_context.hpp"
#include "mikumikustudio/perf_timing.hpp"
// ===========================================================================
// Physics frame update: 0x004B22F0 / 0x004B3460 / 0x004B25D0 + the physics
// section of the FrameDriver (0x0046F0D0..0x0046FEB8 core)
// ===========================================================================
// Original per-frame flow (verified from the binary):
//   FrameDriver 0x46F0xx region, three "physics blocks" sharing one Bullet
//   world (scene->world, app+0x9EDB0):
//     block 1/2 (0x46F12C / 0x46F412): catch-up loops.  While the physics
//       cursor app+0x9E64C is behind the target time, each tick runs
//       [morph apply 0x4970B0 + SetPhysicsMode 0x4A9220 per model (ordered
//       by model+0x2D7D), kinematic sync 0x4B22F0 per model (reverse slot
//       order), world->stepSimulation(1/60, 10, 1/60)] and advances the
//       cursor by 1/60 (dbl_52EA08).  flt_52EA00 = dbl_52EA08 = 1/60.
//     block 3 (0x46FC77): per-model [morph apply 0x4970B0 (0x46FCB1) +
//       SetPhysicsMode], then - gated on
//       (app+0xA066C moved | app+0x9EDB5 settle | app+0x330 frame advanced)
//       and model count 1..3 and app+0xA0B74==0 - the settle section:
//         all models: 0x4B22F0 (kinematic sync)
//         stepSimulation (twice when dragged with 3 models)
//         app+0x9EDB5: 3x [all models: 0x4B3460 (reseat) + step], clear
//         all models: 0x4B25D0 (physics readback into the bones)
//         clear app+0xA066C
//       then a second per-model [morph apply 0x4970B0 (0x46FE93) +
//       SetPhysicsMode(a2=1)] pass (0x46FE5F).  (0x4970B0 was labelled
//       "IK" in early notes - it is the morph application pass; the CCD IK
//       solve runs inside BoneFrameTransform 0x493A60 phase D, reached via
//       SetPhysicsMode.)
//     0x46F7FF: while not playing (app+0xA03E8==0) app+0x9EDB5 is set
//       every frame, so idle frames also settle (hair stays crisp).
//   stepSimulation is reached through vtable slot 7 (+0x1C) loaded into
//   eax ("call eax" - byte pattern search for FF/2 disp8 finds nothing);
//   parameters timeStep == fixedTimeStep == 1/60f, maxSubSteps = 10.
//
// btRigidBody::saveKinematicState (0x4F1000) reads the motion state into
// m_worldTransform before deriving velocities - stock bullet 2.75 already
// behaves this way (verified against the repo's bullet-2.75 source), so
// 0x4B22F0 only has to write the motion state.
//
// Port scope / deviations (docs/ARCHITECTURE.md section 8):
//   - 0x4970B0 (morph application) is ported as ModelApplyMorphs and is
//     called in both ordered per-model passes, matching 0x46FCB1/0x46FE93.
//   - The block 1/2 catch-up loops (frame-step 0x46F12C / playing 0x46F3D6,
//     cursor 0x9E64C driven by 0x9E654 + wall clock, clamped by 0x9E658)
//     live in playback_catchup.cpp (PlaybackCatchup), called by FrameDriver
//     right before this settle section.
//   - 0x4B3460 / x64 sub_7FF7CB4E45D0 resets only the CURRENT transform
//     plus the four velocity slots (linear/angular, current and
//     interpolation); the interpolation world transform is NOT rewritten
//     and neither clearForces nor the motion state nor activation is
//     touched (write sequence 0x7FF7CB4E4856..0x7FF7CB4E4927).  The port
//     uses the matching public Bullet setters rather than writing
//     implementation-private members.
//   - The original guards the "not playing -> settle" set with a
//     selection-UI local (var_14A1 && app+0x2F8==0 && app+0x9ED90==0);
//     the port applies it unconditionally at section entry.
//   - x64 gates the flow twice where x86 (the outline above) gates once:
//     gate A 0x7FF7CB44B8E7 (pump counter app+0xA1E18 == 0) skips the
//     whole section, gate B 0x7FF7CB44C65B (accessory dialog app+0xA166D
//     != 0) skips only the pose passes / world pass / readback / moved
//     clear.  On x64 the readback loop and the moved clear sit INSIDE the
//     settle gate (0x7FF7CB44C73D jumps past them to 0x7FF7CB44C85F),
//     unlike the x86 0x46FE34 layout above; the port follows x64.
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikumikustudio/d3dx_dyn.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <optional>
#include <thread>
#include <vector>

#include "btBulletDynamicsCommon.h"

#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/bone_pose_safety.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "../app/frame_state_dump.hpp"
#include "../app/playback_step_audit.hpp"
#include "playback_constraint.hpp"
#include "physics_parallel_pool.hpp"
#include "physics_gravity.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../plugins/physics_solver_registry.hpp"
#include "mesh_hull_source.hpp"
#endif

namespace mikumikustudio {

using d3dx::D3DXMATRIXF;

namespace {

// ---- D3DX-equivalent 4x4 helpers (exact same formulas, row-major) --------
// The follow-matrix chain (0x4B22F0/0x4B3460) calls the REAL d3dx9_32.dll:
// D3DXMatrixMultiply is pure x87 there (every element = four extended
// products summed on the FPU stack, one rounding at the store) and the
// rotation builders use fsin/fcos.  MSVC SSE float chains drift by ULPs,
// which moves every kinematic hair target, so route these through the
// runtime-resolved DLL exactly like bone_transform.cpp does; the plain
// float versions remain only as a no-DLL fallback.
namespace {
// ---- D3DX-equivalent 4x4 helpers (exact same formulas, row-major) --------
// D3DXMatrixMultiply(out, a, b): out = a * b.
void MatMul(float* out, const float* a, const float* b) {
    float r[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r[i * 4 + j] = a[i * 4 + 0] * b[0 * 4 + j] +
                           a[i * 4 + 1] * b[1 * 4 + j] +
                           a[i * 4 + 2] * b[2 * 4 + j] +
                           a[i * 4 + 3] * b[3 * 4 + j];
    std::memcpy(out, r, sizeof r);
}

void MatTranslation(float* out, float x, float y, float z) {
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = out[5] = out[10] = out[15] = 1.0f;
    out[12] = x; out[13] = y; out[14] = z;
}

void MatRotX(float* out, float a) {
    const float c = std::cos(a), s = std::sin(a);
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = 1.0f; out[5] = c; out[6] = s; out[9] = -s; out[10] = c;
    out[15] = 1.0f;
}

void MatRotY(float* out, float a) {
    const float c = std::cos(a), s = std::sin(a);
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = c; out[2] = -s; out[5] = 1.0f; out[8] = s; out[10] = c;
    out[15] = 1.0f;
}

void MatRotZ(float* out, float a) {
    const float c = std::cos(a), s = std::sin(a);
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = c; out[1] = s; out[4] = -s; out[5] = c; out[10] = 1.0f;
    out[15] = 1.0f;
}

// D3DXQuaternionRotationMatrix (largest-diagonal form).
void QuatFromMatrix(float out[4], const float* m) {
    const float trace = m[0] + m[5] + m[10];
    if (trace > 0.0f) {
        float s = std::sqrt(trace + 1.0f);
        out[3] = s * 0.5f;
        s = 0.5f / s;
        out[0] = (m[6] - m[9]) * s;
        out[1] = (m[8] - m[2]) * s;
        out[2] = (m[1] - m[4]) * s;
        return;
    }
    int i = 0;
    if (m[5] > m[0]) i = 1;
    if (m[10] > m[4 * i + i]) i = 2;
    static const int kNext[3] = {1, 2, 0};
    const int j = kNext[i];
    const int k = kNext[j];
    float s = std::sqrt(m[4 * i + i] - m[4 * j + j] - m[4 * k + k] + 1.0f);
    float q[4];
    q[i] = 0.5f * s;
    s = 0.5f / s;
    q[3] = (m[4 * k + j] - m[4 * j + k]) * s;
    q[j] = (m[4 * j + i] + m[4 * i + j]) * s;
    q[k] = (m[4 * k + i] + m[4 * i + k]) * s;
    std::memcpy(out, q, sizeof q);
}

// D3DXQuaternionMultiply(out, a, b): out = a * b (x,y,z,w).
// Components are accumulated into a temporary because the actual
// D3DXQuaternionMultiply allows the output to alias an input, and the
// parentless RotateGrant path below calls this as D3dxQuatMul(q, q, rot).
// Writing out[0] first would overwrite a[0], which the remaining components
// still read, so the fallback returned a wrong quaternion whenever the DLL
// was unavailable. The D3DX path is unchanged and already has this property.
// Defect CB-10.
void QuatMul(float out[4], const float a[4], const float b[4]) {
    float r[4];
    r[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    r[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    r[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    r[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    std::memcpy(out, r, sizeof r);
}

// D3DXMatrixInverse (cofactor form; returns false on singular matrix).
bool MatInverse(float* out, const float* m) {
    float dst[16];
    dst[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] -
             m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
             m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    dst[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] +
             m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
             m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    dst[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] -
             m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
             m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    dst[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] +
              m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
              m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    dst[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] +
             m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
             m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    dst[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] -
             m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
             m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    dst[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] +
             m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
             m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    dst[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] -
              m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
              m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    dst[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] -
             m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    dst[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] +
             m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
             m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    dst[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] -
              m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
              m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    dst[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] +
              m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
              m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    dst[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] +
             m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
             m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    dst[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] -
             m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    dst[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] +
              m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    dst[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] -
              m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
              m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    const float det = m[0] * dst[0] + m[4] * dst[1] + m[8] * dst[2] +
                      m[12] * dst[3];
    if (std::fabs(det) < 1e-12f)
        return false;
    const float inv = 1.0f / det;
    for (int i = 0; i < 16; ++i)
        out[i] = dst[i] * inv;
    return true;
}

// sub_0x401400 - transpose the body's raw transform into a D3DX matrix.
// The btTransform basis stores rows; the D3DX matrix gets the transpose,
// origin copied verbatim (matches 0x401400 byte for byte).
void TransformToMatrix(float out[16], const btTransform& t) {
    const btMatrix3x3& b = t.getBasis();
    const btVector3& o = t.getOrigin();
    out[0] = b[0].x();  out[1] = b[1].x();  out[2] = b[2].x();  out[3] = 0.0f;
    out[4] = b[0].y();  out[5] = b[1].y();  out[6] = b[2].y();  out[7] = 0.0f;
    out[8] = b[0].z();  out[9] = b[1].z();  out[10] = b[2].z(); out[11] = 0.0f;
    out[12] = o.x();    out[13] = o.y();    out[14] = o.z();    out[15] = 1.0f;
}

// The reverse of the above (the raw writes at 0x4B25D0/0x4B3460 body+16):
// basis rows = D3DX columns.
void MatrixToBasis(btTransform* t, const float* m) {
    t->getBasis().setValue(
        m[0], m[4], m[8],
        m[1], m[5], m[9],
        m[2], m[6], m[10]);
    t->setOrigin(btVector3(m[12], m[13], m[14]));
}

inline float F32(const unsigned char* p, std::size_t off) {
    return *reinterpret_cast<const float*>(p + off);
}

inline float& F32R(unsigned char* p, std::size_t off) {
    return *reinterpret_cast<float*>(p + off);
}

#if defined(MIKUMIKUSTUDIO_D3DX_STATIC_IMPORTS)
// The import slots already dispatch to the current MME hooks. Rigid sync
// and readback only need one entry per operation.
D3DXMATRIXF* D3dxRotX(D3DXMATRIXF* o, float a) { return d3dx::D3DXMatrixRotationX(o, a); }
D3DXMATRIXF* D3dxRotY(D3DXMATRIXF* o, float a) { return d3dx::D3DXMatrixRotationY(o, a); }
D3DXMATRIXF* D3dxRotZ(D3DXMATRIXF* o, float a) { return d3dx::D3DXMatrixRotationZ(o, a); }
D3DXMATRIXF* D3dxMul(D3DXMATRIXF* o, const D3DXMATRIXF* a, const D3DXMATRIXF* b) {
    return d3dx::D3DXMatrixMultiply(o, a, b);
}
float* D3dxVec3Normalize(float o[3], const float* src) { return d3dx::D3DXVec3Normalize(o, src); }
D3DXMATRIXF* D3dxTranslation(D3DXMATRIXF* o, float x, float y, float z) {
    return d3dx::D3DXMatrixTranslation(o, x, y, z);
}
D3DXMATRIXF* D3dxInverse(D3DXMATRIXF* o, const D3DXMATRIXF* m) {
    return d3dx::D3DXMatrixInverse(o, nullptr, m);
}
float* D3dxQuatFromMatrix(float out[4], const D3DXMATRIXF* m) {
    return d3dx::D3DXQuaternionRotationMatrix(out, m);
}
float* D3dxQuatMul(float out[4], const float a[4], const float b[4]) {
    return d3dx::D3DXQuaternionMultiply(out, a, b);
}
#else
D3DXMATRIXF* D3dxRotX(D3DXMATRIXF* o, float a) {
    auto* api = &d3dx::Get();
    if (api->Load() && api->rotX) return api->rotX(o, a);
    MatRotX(reinterpret_cast<float*>(o), a);
    return o;
}
D3DXMATRIXF* D3dxRotY(D3DXMATRIXF* o, float a) {
    auto* api = &d3dx::Get();
    if (api->Load() && api->rotY) return api->rotY(o, a);
    MatRotY(reinterpret_cast<float*>(o), a);
    return o;
}
D3DXMATRIXF* D3dxRotZ(D3DXMATRIXF* o, float a) {
    auto* api = &d3dx::Get();
    if (api->Load() && api->rotZ) return api->rotZ(o, a);
    MatRotZ(reinterpret_cast<float*>(o), a);
    return o;
}
D3DXMATRIXF* D3dxMul(D3DXMATRIXF* o, const D3DXMATRIXF* a, const D3DXMATRIXF* b) {
    auto* api = &d3dx::Get();
    if (api->Load())
        return api->multiply(o, a, b);
    MatMul(reinterpret_cast<float*>(o), reinterpret_cast<const float*>(a),
           reinterpret_cast<const float*>(b));
    return o;
}
float* D3dxVec3Normalize(float o[3], const float* src) {
    auto* api = &d3dx::Get();
    if (api->Load() && api->vec3Normalize)
        return api->vec3Normalize(o, src);
    float x = src[0], y = src[1], z = src[2];
    float len = std::sqrt(x * x + y * y + z * z);
    if (len > 0.0f) {
        o[0] = x / len;
        o[1] = y / len;
        o[2] = z / len;
    } else {
        o[0] = x;
        o[1] = y;
        o[2] = z;
    }
    return o;
}
D3DXMATRIXF* D3dxTranslation(D3DXMATRIXF* o, float x, float y, float z) {
    auto* api = &d3dx::Get();
    if (api->Load())
        return api->translation(o, x, y, z);
    MatTranslation(reinterpret_cast<float*>(o), x, y, z);
    return o;
}
D3DXMATRIXF* D3dxInverse(D3DXMATRIXF* o, const D3DXMATRIXF* m) {
    auto* api = &d3dx::Get();
    if (api->Load())
        return api->inverse(o, nullptr, m);
    return MatInverse(reinterpret_cast<float*>(o),
                      reinterpret_cast<const float*>(m)) ? o : nullptr;
}
float* D3dxQuatFromMatrix(float out[4], const D3DXMATRIXF* m) {
    auto* api = &d3dx::Get();
    if (api->Load())
        return api->quatFromMatrix(out, m);
    QuatFromMatrix(out, reinterpret_cast<const float*>(m));
    return out;
}
float* D3dxQuatMul(float out[4], const float a[4], const float b[4]) {
    auto* api = &d3dx::Get();
    if (api->Load())
        return api->quatMultiply(out, a, b);
    QuatMul(out, a, b);
    return out;
}
#endif
}  // namespace
}  // namespace

void BuildRigidFollowBase(float out[16], const mdl::RigidRecord& rigid, const float* boneRest) {
    D3DXMATRIXF t;
    auto* o = reinterpret_cast<D3DXMATRIXF*>(out);
    D3dxRotZ(o, rigid.rotation[2]);
    D3dxRotX(&t, rigid.rotation[0]);
    D3dxMul(o, o, &t);
    D3dxRotY(&t, rigid.rotation[1]);
    D3dxMul(o, o, &t);
    D3dxTranslation(&t, rigid.position[0], rigid.position[1],
                    rigid.position[2]);
    D3dxMul(o, o, &t);
    if (boneRest) {
        D3dxTranslation(&t, boneRest[0], boneRest[1], boneRest[2]);
        D3dxMul(o, o, &t);
    }
}

namespace {
// The bone-follow matrix is the rigid rest placement followed by the
// bone deformation. Reseating can supply a center bone for an unlinked body.
void BuildFollowMatrix(float out[16], unsigned char* m,
                       const mdl::RigidRecord& rigid, int boneOverride) {
    const auto* bones = mdl::Bones(m);
    const int boneCount = mdl::Mdl(m)->boneCount;
    const int bone = boneOverride >= 0 ? boneOverride : rigid.boneIndex;
    // Deliberate hardening: the original code sign-extends the rigid record's bone
    // index and scales it by the bone stride with no upper bound,
    // including the centerBone fallback path (0x1400C4745/0x1400C474C), allowing an
    // out-of-range index to read and write adjacent application state. The port
    // bounds the index against the model bone count and drops the bone link.
    // Defect CB-01.
    const auto* linked = bone >= 0 && bone < boneCount ? &bones[bone] : nullptr;
    // An unbound PMX body already stores its model-space position. The
    // fallback center contributes only its deformation during a reset.
    const bool pmxFallback = boneOverride >= 0 && mdl::Mdl(m)->physicsMode == 2;
    BuildRigidFollowBase(out, rigid, linked && !pmxFallback ? linked->position : nullptr);
    if (linked) {
        auto* matrix = reinterpret_cast<D3DXMATRIXF*>(out);
        D3dxMul(matrix, matrix, reinterpret_cast<const D3DXMATRIXF*>(linked->matInit));
    }
}

bool FiniteMatrix(const float* matrix) {
    for (int i = 0; i < 16; ++i)
        if (!std::isfinite(matrix[i])) return false;
    return true;
}

bool FiniteVector(const btVector3& value) {
    return std::isfinite(value.x()) && std::isfinite(value.y()) &&
           std::isfinite(value.z());
}

bool FiniteTransform(const btTransform& value) {
    return FiniteVector(value.getOrigin()) &&
           FiniteVector(value.getBasis()[0]) &&
           FiniteVector(value.getBasis()[1]) &&
           FiniteVector(value.getBasis()[2]);
}

bool FollowTransform(btTransform& pose, unsigned char* model, int index, const mdl::RigidRecord& rigid) {
    float follow[16];
    const int fallback = rigid.mode && rigid.boneIndex < 0 ? mdl::Mdl(model)->centerBone : -1;
    if (!physics_scale::Follow(model, index, follow))
        BuildFollowMatrix(follow, model, rigid, fallback);
    if (!FiniteMatrix(follow)) return false;
    pose.setIdentity();
    MatrixToBasis(&pose, follow);
    return true;
}

// A failed solver step must not write NaNs into bone matrices or later keys.
// Repair only damaged bodies; normal simulation keeps the original write set.
void RecoverBodyState(unsigned char* model, int index, const mdl::RigidRecord& rigid) {
    auto* body = static_cast<btRigidBody*>(rigid.body);
    if (!body) return;
    if (FiniteTransform(body->getWorldTransform()) &&
        FiniteTransform(body->getInterpolationWorldTransform()) &&
        FiniteVector(body->getLinearVelocity()) &&
        FiniteVector(body->getAngularVelocity())) return;
    btTransform pose = body->getWorldTransform();
#if MMD_ORIGINAL_PROFILE
    float follow[16];
    BuildFollowMatrix(follow, model, rigid, -1);
    if (FiniteMatrix(follow)) {
        pose.setIdentity();
        MatrixToBasis(&pose, follow);
    } else if (!FiniteTransform(pose)) {
#else
    if (!FollowTransform(pose, model, index, rigid) && !FiniteTransform(pose)) {
#endif
        if (auto* motion = body->getMotionState()) motion->getWorldTransform(pose);
        if (!FiniteTransform(pose)) pose.setIdentity();
    }
    const btVector3 zero(0, 0, 0);
    body->setWorldTransform(pose);
#if !MMD_ORIGINAL_PROFILE
    body->updateInertiaTensor();
#endif
    body->setInterpolationWorldTransform(pose);
    if (auto* motion = body->getMotionState()) motion->setWorldTransform(pose);
    body->setLinearVelocity(zero);
    body->setAngularVelocity(zero);
    body->setInterpolationLinearVelocity(zero);
    body->setInterpolationAngularVelocity(zero);
    body->clearForces();
    body->activate(true);
}

inline btRigidBody* BodyOf(const mdl::RigidRecord& rigid) {
    return static_cast<btRigidBody*>(rigid.body);
}

// VA 0x004B3460 / x64 sub_7FF7CB4E45D0 - the settle reseat.  The x64 write
// sequence (0x7FF7CB4E4856..0x7FF7CB4E4927) is:
//   body+0x10..0x4F  <- follow transform (m_worldTransform, 4x16B rows)
//   body+0x150 = 0   (m_linearVelocity, 16B)
//   body+0x160 = 0   (m_angularVelocity, 16B)
//   body+0x90  = 0   (m_interpolationLinearVelocity, 16B)
//   body+0xA0  = 0   (m_interpolationAngularVelocity, 16B)
// and NOTHING else: the interpolation world transform (+0x50) keeps its old
// pose, clearForces is not called, the motion state is not written and the
// body is not activated.  (The earlier "resets both the current and
// interpolation transforms" claim came from the x86 notes and is wrong.)
void ReseatRigidBody(btRigidBody* body, const btTransform& transform) {
    const btVector3 zero(0.0f, 0.0f, 0.0f);
    body->setWorldTransform(transform);
#if !MMD_ORIGINAL_PROFILE
    if (!body->isStaticOrKinematicObject()) body->updateInertiaTensor();
#endif
    body->setLinearVelocity(zero);
    body->setAngularVelocity(zero);
    body->setInterpolationLinearVelocity(zero);
    body->setInterpolationAngularVelocity(zero);
}

#if MMD_ORIGINAL_PROFILE
// The over-stretch teleport inside the readback (x64 sub_7FF7CB4E3470,
// inline sequence 0x7FF7CB4E3798..0x7FF7CB4E384C) is a SMALLER reset: the
// world transform rows (+0x10..0x40) are stored and only the current
// velocity slots are zeroed (+0x150, +0x160).  The interpolation velocity
// slots (+0x90/+0xA0) are left alone - this is NOT sub_7FF7CB4E45D0.
void StopBodyAt(btRigidBody* body, const btTransform& transform) {
    const btVector3 zero(0.0f, 0.0f, 0.0f);
    body->setWorldTransform(transform);
    body->setLinearVelocity(zero);
    body->setAngularVelocity(zero);
}
#else
void LimitStretch(btRigidBody& first, btRigidBody& second, float* firstMatrix,
                  float* secondMatrix, double limit) {
    const double inverseFirst = first.isStaticOrKinematicObject() ? 0.0 : first.getInvMass();
    const double inverseSecond = second.isStaticOrKinematicObject() ? 0.0 : second.getInvMass();
    const double total = inverseFirst + inverseSecond;
    if (!(total > 0) || !std::isfinite(total)) return;
    double axis[3], distanceSquared = 0, separationSpeed = 0;
    for (int component = 0; component < 3; ++component) {
        axis[component] = double(secondMatrix[12 + component]) - firstMatrix[12 + component];
        distanceSquared += axis[component] * axis[component];
    }
    const double distance = std::sqrt(distanceSquared);
    if (distance < limit + 2.0 || !std::isfinite(distance)) return;
    for (int component = 0; component < 3; ++component) {
        axis[component] /= distance;
        separationSpeed += axis[component] * (double(second.getLinearVelocity()[component]) -
                                               first.getLinearVelocity()[component]);
    }
    const double firstShare = inverseFirst / total;
    const double secondShare = inverseSecond / total;
    btVector3 firstPosition(0,0,0), secondPosition(0,0,0);
    auto firstVelocity = first.getLinearVelocity();
    auto secondVelocity = second.getLinearVelocity();
    for (int component = 0; component < 3; ++component) {
        const double center = secondShare * firstMatrix[12 + component] + firstShare * secondMatrix[12 + component];
        const double span = axis[component] * limit;
        firstPosition[component] = btScalar(center - firstShare * span);
        secondPosition[component] = btScalar(center + secondShare * span);
        if (separationSpeed > 0) {
            const double correction = axis[component] * separationSpeed;
            firstVelocity[component] = btScalar(firstVelocity[component] + firstShare * correction);
            secondVelocity[component] = btScalar(secondVelocity[component] - secondShare * correction);
        }
    }
    const auto move = [](btRigidBody& body, float* matrix, const btVector3& position,
                         const btVector3& velocity) {
        auto pose = body.getWorldTransform();
        pose.setOrigin(position);
        body.setWorldTransform(pose);
        body.setInterpolationWorldTransform(pose);
        if (auto* motion = body.getMotionState()) motion->setWorldTransform(pose);
        body.setLinearVelocity(velocity);
        body.setInterpolationLinearVelocity(velocity);
        body.activate(true);
        TransformToMatrix(matrix, pose);
    };
    if (!FiniteVector(firstPosition) || !FiniteVector(secondPosition) ||
        !FiniteVector(firstVelocity) || !FiniteVector(secondVelocity)) return;
    if (inverseFirst > 0) move(first, firstMatrix, firstPosition, firstVelocity);
    if (inverseSecond > 0) move(second, secondMatrix, secondPosition, secondVelocity);
}
#endif

#ifdef MIKUMIKUSTUDIO_DIAG
// ---- rigid-body state dumps under MIKUMIKUSTUDIO_STATE_DUMP_DIR ---------
// (porting-era A/B tooling; see frame_state_dump.hpp for the gate)

template <typename T>
void WriteStateWords(std::FILE* stream, const char* name, const T& value) {
    std::fprintf(stream, "],\"%s\":[", name);
    const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
    for (std::size_t word = 0; word < sizeof(value) / 4; ++word) {
        if (word != 0)
            std::fputc(',', stream);
        std::uint32_t bits = 0;
        std::memcpy(&bits, bytes + 4 * word, sizeof(bits));
        std::fprintf(stream, "\"%08X\"", bits);
    }
}

void WriteEmptyStateField(std::FILE* stream, const char* name) {
    std::fprintf(stream, "],\"%s\":[", name);
}

void DumpRigidBodyState(MMDApp* app, const char* fileName) {
    char directory[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableA(
        "MIKUMIKUSTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return;

    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\%s", directory, fileName);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "wb") != 0 || stream == nullptr)
        return;

    std::fputs("{\n  \"schema\": 1,\n  \"models\": [", stream);
    bool firstModel = true;
    // port diagnostic: bound = model-slot capacity (kModelSlotCount)
    for (unsigned slot = 0; slot < static_cast<unsigned>(kModelSlotCount);
         ++slot) {
        // Model slots are pointers.  The old x86 address expression used a
        // four-byte stride and silently walked through the middle of entries
        // in the x64 build, making diagnostic output (and any future caller
        // copied from it) observe arbitrary models.
        auto* model = app->ModelSlot(slot);
        if (model == nullptr)
            continue;
        auto* rigids = mdl::Rigids(model);
        const int count = static_cast<int>(mdl::Mdl(model)->rigidCount);
        if (!firstModel)
            std::fputc(',', stream);
        firstModel = false;
        std::fprintf(stream, "\n    {\"slot\": %u, \"rigid_count\": %d, "
                             "\"rigids\": [", slot, count);
        if (rigids != nullptr && count >= 0 && count <= 100000) {
            for (int i = 0; i < count; ++i) {
                if (i != 0)
                    std::fputc(',', stream);
                const mdl::RigidRecord& rec = rigids[i];
                btRigidBody* body = BodyOf(rec);
                std::fprintf(stream,
                    "{\"index\":%d,\"bone\":%d,\"mode\":%d,"
                    "\"world_bits\":[",
                    i, rec.boneIndex,
                    static_cast<int>(static_cast<signed char>(rec.mode)));
                if (body != nullptr) {
                    const auto* transform = reinterpret_cast<const unsigned char*>(
                        &body->getWorldTransform());
                    for (int word = 0; word < 16; ++word) {
                        if (word != 0)
                            std::fputc(',', stream);
                        std::uint32_t value = 0;
                        std::memcpy(&value, transform + 4 * word, 4);
                        std::fprintf(stream, "\"%08X\"", value);
                    }
                }
                if (body != nullptr) {
                    WriteStateWords(stream, "interpolation_world_bits",
                                    body->getInterpolationWorldTransform());
                    WriteStateWords(stream, "interpolation_linear_bits",
                                    body->getInterpolationLinearVelocity());
                    WriteStateWords(stream, "interpolation_angular_bits",
                                    body->getInterpolationAngularVelocity());
                    WriteStateWords(stream, "linear_bits",
                                    body->getLinearVelocity());
                    WriteStateWords(stream, "angular_bits",
                                    body->getAngularVelocity());
                } else {
                    WriteEmptyStateField(stream, "interpolation_world_bits");
                    WriteEmptyStateField(stream, "interpolation_linear_bits");
                    WriteEmptyStateField(stream, "interpolation_angular_bits");
                    WriteEmptyStateField(stream, "linear_bits");
                    WriteEmptyStateField(stream, "angular_bits");
                }
                std::fputs("]}", stream);
            }
        }
        std::fputs("]}", stream);
    }
    if (!firstModel)
        std::fputc('\n', stream);
    std::fputs("  ]\n}\n", stream);
    std::fclose(stream);
}

void DumpWorldSolverInfo(btDiscreteDynamicsWorld* world) {
    char directory[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableA(
        "MIKUMIKUSTUDIO_STATE_DUMP_DIR", directory, MAX_PATH);
    if (length == 0 || length >= MAX_PATH || world == nullptr)
        return;

    CreateDirectoryA(directory, nullptr);
    char path[MAX_PATH]{};
    std::snprintf(path, sizeof(path), "%s\\physics_world.json", directory);
    std::FILE* stream = nullptr;
    if (fopen_s(&stream, path, "wb") != 0 || stream == nullptr)
        return;

    const btContactSolverInfo& info = world->getSolverInfo();
    const auto* worldBytes = reinterpret_cast<const unsigned char*>(world);
    const auto* infoBytes = reinterpret_cast<const unsigned char*>(&info);
    std::fprintf(stream,
                 "{\n  \"solver_info_offset\": %u,\n"
                 "  \"solver_info_size\": %u,\n  \"words\": [",
                 static_cast<unsigned>(infoBytes - worldBytes),
                 static_cast<unsigned>(sizeof(info)));
    for (std::size_t i = 0; i < sizeof(info) / 4; ++i) {
        if (i != 0)
            std::fputc(',', stream);
        std::uint32_t word = 0;
        std::memcpy(&word, infoBytes + i * 4, 4);
        std::fprintf(stream, "\"%08X\"", word);
    }
    std::fputs("]\n}\n", stream);
    std::fclose(stream);
}

#endif  // MIKUMIKUSTUDIO_DIAG

}  // namespace

// VA 0x004B22F0 - push kinematic rigid bodies to the bones.
// For every mode==0 record the bone-follow transform is written into the
// body's motion state; btRigidBody::saveKinematicState (called from
// stepSimulation) pulls it into m_worldTransform and derives velocities.
static void ModelKinematicSyncImpl(unsigned char* m, bool scaleAlreadySynced) {
    MMD_PERF_SCOPE(PhysicsSync);
    if (!scaleAlreadySynced) physics_scale::Sync(m);
    const int count = mdl::Mdl(m)->rigidCount;
    if (count <= 0) {
        pmx21::SyncSoftBodies(m, false);
        return;
    }
    mdl::RigidRecord* rigids = mdl::Rigids(m);
    for (int i = 0; i < count; ++i) {
        const mdl::RigidRecord& rec = rigids[i];
        if (rec.mode != 0)
            continue;
        btRigidBody* body = BodyOf(rec);
        if (body == nullptr)
            continue;                                       // port guard
        btTransform tr;
        if (!FollowTransform(tr, m, i, rec)) continue;
        if (btMotionState* ms = body->getMotionState())
            ms->setWorldTransform(tr);
    }
    pmx21::SyncSoftBodies(m, false);
}
void ModelKinematicSync(unsigned char* m) {
    ModelKinematicSyncImpl(m, false);
}

// VA 0x004B3460 / x64 sub_7FF7CB4E45D0 - reseat dynamic rigid bodies onto
// their bone-follow pose.  Teleports every mode>0 body to the follow
// transform and stops it (current transform + the four velocity slots only;
// see ReseatRigidBody for the exact x64 write set).
void ModelDynamicReseat(unsigned char* m) {
    physics_scale::Sync(m, true);
    const int count = mdl::Mdl(m)->rigidCount;
    if (count <= 0) {
        pmx21::SyncSoftBodies(m, true);
        return;
    }
    mdl::RigidRecord* rigids = mdl::Rigids(m);
#ifdef MIKUMIKUSTUDIO_DIAG
    static int reseatCalls = 0;
    const bool traceReseat = getenv("MIKUMIKUSTUDIO_TRACE_RESEAT") != nullptr;
    if (traceReseat && reseatCalls < 12) {
        int active = 0;
        for (int i = 0; i < count; ++i)
            if (static_cast<signed char>(rigids[i].mode) > 0)
                ++active;
        std::fprintf(stderr,
                     "RESEAT call=%d count=%d active(rec80>0)=%d\n",
                     reseatCalls, count, active);
    }
    ++reseatCalls;
#endif
    for (int i = 0; i < count; ++i) {
        const mdl::RigidRecord& rec = rigids[i];
        if (static_cast<signed char>(rec.mode) <= 0)
            continue;
        btRigidBody* body = BodyOf(rec);
        if (body == nullptr)
            continue;                                       // port guard
#ifdef MIKUMIKUSTUDIO_DIAG
        if (traceReseat && reseatCalls <= 3) {
            const int id = body->m_debugBodyId;
            if (id == 3) {
                unsigned bits;
                const float ox = body->getWorldTransform().getOrigin().getX();
                std::memcpy(&bits, &ox, 4);
                std::fprintf(stderr,
                             "RESEAT body3 iter=%d rec80=%d pre_origin=%08X\n",
                             reseatCalls, (int)rec.mode, bits);
            }
        }
#endif
        btTransform tr;
        if (!FollowTransform(tr, m, i, rec)) continue;
        ReseatRigidBody(body, tr);
    }
    pmx21::SyncSoftBodies(m, true);
}

// VA 0x004B25D0 - pull the simulation result back into the bones.
//  part 1: over-stretched joints (distance - limit >= 2) teleport body B
//          onto the clamped position of body A and stop it.
//  part 2: bone world matrix (+52) = rigid offset matrix (+108) *
//          body world transform.
//  part 3: local matrix (+116) = world * inverse(parent world); physics
//          pose pos +0x188 / quat +0x194 derived from it, plus the
//          type-5 and limit-flag corrections and the mode==2 collapse.
namespace {
struct ReadbackMath {
    const BoneTransformContext* context = nullptr;

    void Mul(D3DXMATRIXF* out, const D3DXMATRIXF* a, const D3DXMATRIXF* b) const {
        if (context) context->MultiplyMatrix(reinterpret_cast<float*>(out),
            reinterpret_cast<const float*>(a), reinterpret_cast<const float*>(b));
        else D3dxMul(out, a, b);
    }
    bool Inverse(D3DXMATRIXF* out, const D3DXMATRIXF* a) const {
        return context ? context->InvertMatrix(reinterpret_cast<float*>(out), reinterpret_cast<const float*>(a))
                       : D3dxInverse(out, a) != nullptr;
    }
    void Translation(D3DXMATRIXF* out, float x, float y, float z) const {
        if (context) MatTranslation(reinterpret_cast<float*>(out), x, y, z);
        else D3dxTranslation(out, x, y, z);
    }
    void QuatFromMatrix(float out[4], const D3DXMATRIXF* a) const {
        if (context) context->QuaternionFromMatrix(out, reinterpret_cast<const float*>(a));
        else D3dxQuatFromMatrix(out, a);
    }
    void QuatMul(float out[4], const float a[4], const float b[4]) const {
        if (context) context->MultiplyQuaternion(out, a, b);
        else D3dxQuatMul(out, a, b);
    }
};

void ReadbackBone(mdl::ModelRecord& model, const int bi, unsigned mode, const ReadbackMath& math) {
    const int boneCount = model.boneCount;
    mdl::BoneRecord& bone = model.boneTable[bi];
    float* world = bone.matInit;
    float* local = bone.matLocal;
    const int parent = bone.parent;
    float inv[16];
    bool haveLocal;
    if (parent < 0) {
        std::memcpy(local, world, 16 * sizeof(float));
        haveLocal = true;
    } else {
        struct ParentInvCache {
            const mdl::BoneRecord* bone = nullptr;
            float matInit[16]{};
            float inv[16]{};
            bool valid = false;
        };
        static thread_local ParentInvCache invCache;
        const mdl::BoneRecord* parentBone = &model.boneTable[parent];
        if (invCache.valid && invCache.bone == parentBone &&
            std::memcmp(invCache.matInit, parentBone->matInit, sizeof(invCache.matInit)) == 0) {
            std::memcpy(inv, invCache.inv, sizeof(inv));
            haveLocal = true;
        } else if (math.Inverse(reinterpret_cast<D3DXMATRIXF*>(inv),
                                reinterpret_cast<const D3DXMATRIXF*>(parentBone->matInit))) {
            invCache.bone = parentBone;
            std::memcpy(invCache.matInit, parentBone->matInit, sizeof(invCache.matInit));
            std::memcpy(invCache.inv, inv, sizeof(invCache.inv));
            invCache.valid = true;
            haveLocal = true;
        } else {
            invCache.valid = false;
            haveLocal = false;
        }
        if (haveLocal) {
            math.Mul(reinterpret_cast<D3DXMATRIXF*>(local),
                     reinterpret_cast<const D3DXMATRIXF*>(world),
                     reinterpret_cast<const D3DXMATRIXF*>(inv));
        }
    }
    if (!haveLocal) {
        // singular parent world matrix: original falls straight through
        // to the +244 copy below.
        std::memcpy(bone.matExtra, bone.matInit,
                    sizeof(bone.matExtra));               // 0x4B419x
        return;
    }

    float* q = bone.ikBackup + 3;                         // +0x194
    math.QuatFromMatrix(q, reinterpret_cast<const D3DXMATRIXF*>(local));

    // +0x188 position = translation of T(p) * local * T(-p); the
    // T(p) * local product is kept for the mode==2 branch below.
    float work[16], pos[16], t[16];
    math.Translation(reinterpret_cast<D3DXMATRIXF*>(t), bone.position[0],
                    bone.position[1], bone.position[2]);
    math.Mul(reinterpret_cast<D3DXMATRIXF*>(work),
            reinterpret_cast<const D3DXMATRIXF*>(t),
            reinterpret_cast<const D3DXMATRIXF*>(local));
    math.Translation(reinterpret_cast<D3DXMATRIXF*>(t), -bone.position[0],
                    -bone.position[1], -bone.position[2]);
    math.Mul(reinterpret_cast<D3DXMATRIXF*>(pos),
            reinterpret_cast<const D3DXMATRIXF*>(work),
            reinterpret_cast<const D3DXMATRIXF*>(t));
    std::memcpy(bone.ikBackup, pos + 12, 3 * sizeof(float));

    const int target = bone.tailIdx;
    // Intentional hardening: the original code sign-extends bone.tailIdx and
    // multiplies it by the bone stride with no upper bound (0x1400C3B6D,
    // 0x1400C3C41, 0x1400C3DD6/0x1400C3E14/0x1400C3E52, 0x1400C40FD,
    // 0x1400C41D1, 0x1400C432E/0x1400C436C/0x1400C43AA); an out-of-range
    // tail index therefore reads and writes adjacent application state. This port
    // treats an out-of-range tail index as a missing one and falls back to the bone
    // itself.
    // Defect CB-01.
    mdl::BoneRecord& tb =
        target >= 0 && target < boneCount ? model.boneTable[target] : bone;

    if (bone.type == mdl::BoneType::RotateGrant) {        // tail type
        float conj[4] = {-tb.physicsQuat[0], -tb.physicsQuat[1],
                         -tb.physicsQuat[2], tb.physicsQuat[3]};
        float out[4];
        math.QuatMul(out, conj, q);
        std::memcpy(q, out, sizeof out);
    }
    if ((bone.flags & mdl::kBoneFlagRotInherit) != 0) {
        float limit[4];
        math.QuatFromMatrix(limit, reinterpret_cast<const D3DXMATRIXF*>(
                                       tb.matLocal));
        if (limit[3] > 1.0f) limit[3] = 1.0f;
        if (limit[3] < -1.0f) limit[3] = -1.0f;
        // x64 0x7FF7CB4E3C85: acosf (float CRT), then subss with the
        // truncated-pi float 0x4048F5C3.
        float angle = std::acos(limit[3]);
        if (limit[3] < 0.0f)
            angle -= 3.140000104904175f;                 // 0x529xxx
        // Original 0x4B2CED / x64 0x7FF7CB4E3CD6: ((y*y + x*x) + z*z)
        // through sqrtf.
        const float axisLen = std::sqrt(limit[1] * limit[1] +
                                        limit[0] * limit[0] +
                                        limit[2] * limit[2]);
        if (angle != 0.0f && axisLen >= 0.00000011920929f) {
            const float a = angle * bone.inheritRatio;
            // x64 0x7FF7CB4E3D0E/0x7FF7CB4E3D5F: sinf/cosf and a
            // divss sin/axisLen.
            const float s = std::sin(a) / axisLen;
            const float rot[4] = {-limit[0] * s, -limit[1] * s,
                                  -limit[2] * s,
                                  std::cos(a)};
            // Multiplication order differs per unrolled original path:
            // parent>=0 (0x4B2DB6) computes rot*q; parent<0 (0x4B3339)
            // computes q*rot in place.
            float out[4];
            if (parent >= 0)
                math.QuatMul(out, rot, q);
            else
                math.QuatMul(q, q, rot);
            if (parent >= 0)
                std::memcpy(q, out, sizeof out);
        }
    }
    if ((bone.flags & mdl::kBoneFlagTransInherit) != 0) {
        for (int c = 0; c < 3; ++c)
            bone.physicsOffset[c] -= tb.physicsOffset[c] * bone.inheritRatio;
    }
    if (mode == 2) {
        // mode 2: collapse the physics pose onto the bone position and
        // rebuild the local/world matrices around it.
        std::memset(bone.trans, 0, sizeof(bone.trans));
        std::memset(bone.ikBackup, 0, 3 * sizeof(float));
        work[12] = work[13] = work[14] = 0.0f;
        math.Translation(reinterpret_cast<D3DXMATRIXF*>(t),
                        -bone.position[0], -bone.position[1],
                        -bone.position[2]);
        math.Mul(reinterpret_cast<D3DXMATRIXF*>(local),
                reinterpret_cast<const D3DXMATRIXF*>(t),
                reinterpret_cast<const D3DXMATRIXF*>(work));
        math.Translation(reinterpret_cast<D3DXMATRIXF*>(t),
                        bone.position[0], bone.position[1],
                        bone.position[2]);
        math.Mul(reinterpret_cast<D3DXMATRIXF*>(local),
                reinterpret_cast<const D3DXMATRIXF*>(local),
                reinterpret_cast<const D3DXMATRIXF*>(t));
        if (parent >= 0)
            math.Mul(reinterpret_cast<D3DXMATRIXF*>(world),
                    reinterpret_cast<const D3DXMATRIXF*>(local),
                    reinterpret_cast<const D3DXMATRIXF*>(
                        model.boneTable[parent].matInit));
    }
    RepairBonePose(bone.ikBackup, bone.ikBackup + 3,
                   bone.trans, bone.rotQuat);
    std::memcpy(bone.matExtra, bone.matInit, sizeof(bone.matExtra));
}
}

void BonePhysicsReadbackPrivate(mdl::ModelRecord& model, int bone, unsigned mode,
    const BoneTransformContext& context) {
    ReadbackBone(model, bone, mode, {&context});
}

void ModelPhysicsReadback(unsigned char* m) {
    MMD_PERF_SCOPE(PhysicsReadback);
    mdl::BoneRecord* bones = mdl::Bones(m);
    mdl::RigidRecord* rigids = mdl::Rigids(m);
    const int rcount = mdl::Mdl(m)->rigidCount;
    const int boneCount = mdl::Mdl(m)->boneCount;
    mdl::JointRecord* joints = mdl::Joints(m);
    const int jcount = mdl::Mdl(m)->jointCount;

    // ---- part 1: joint overstretch clamp ------------------------------
    // Pre-convert all rigid-body transforms to matrices once so the joint
    // loop (875 joints × 2 bodies) reuses the cached values instead of
    // calling TransformToMatrix 1750 times (only 635 unique bodies exist).
    thread_local std::vector<float> bodyMats;
    bodyMats.resize(static_cast<std::size_t>(rcount) * 16);
    for (int i = 0; i < rcount; ++i) {
        RecoverBodyState(m, i, rigids[i]);
        btRigidBody* body = BodyOf(rigids[i]);
        if (body) TransformToMatrix(&bodyMats[16 * i], body->getWorldTransform());
    }

    for (int j = 0; j < jcount; ++j) {
        const mdl::JointRecord& joint = joints[j];
        if (joint.constraint < 0) continue;
        const int ra = joint.rigidA;
        const int rb = joint.rigidB;
        if (ra < 0 || ra >= rcount || rb < 0 || rb >= rcount)
            continue;                                       // port guard
        btRigidBody* bodyA = BodyOf(rigids[ra]);
        btRigidBody* bodyB = BodyOf(rigids[rb]);
        if (bodyA == nullptr || bodyB == nullptr)
            continue;                                       // port guard
        float* maPtr = &bodyMats[16 * ra];
        float* mbPtr = &bodyMats[16 * rb];
        // Original 0x4B26B5 / x64 0x7FF7CB4E3660..0x7FF7CB4E36D9: d2 =
        // ((dy*dy + dx*dx) + dz*dz) and everything downstream runs single
        // precision - sqrtf, the (dist - limit) comiss, divss limit/dist
        // for k, and the (mb-ma)*k products as mulss into the translation.
        const float dy = maPtr[13] - mbPtr[13], dx = maPtr[12] - mbPtr[12],
                    dz = maPtr[14] - mbPtr[14];
        const float d2 = dy * dy + dx * dx + dz * dz;
        const float limit = joint.radiusBound;
        if (!std::isfinite(limit) || limit < 0.0f) continue;
#if !MMD_ORIGINAL_PROFILE
        const float safeBound = limit + 1.999f;
        if (d2 >= safeBound * safeBound)
            LimitStretch(*bodyA, *bodyB, maPtr, mbPtr, limit);
#else
        if (!std::isfinite(d2)) {
            const double delta[3] = {double(mbPtr[12]) - maPtr[12],
                                     double(mbPtr[13]) - maPtr[13],
                                     double(mbPtr[14]) - maPtr[14]};
            const double distance = std::sqrt(delta[0] * delta[0] +
                delta[1] * delta[1] + delta[2] * delta[2]);
            if (!std::isfinite(distance) || distance - limit < 2.0) continue;
            const double scale = double(limit) / distance;
            btTransform pose = bodyB->getWorldTransform();
            pose.setOrigin(btVector3(float(double(maPtr[12]) + delta[0] * scale),
                float(double(maPtr[13]) + delta[1] * scale),
                float(double(maPtr[14]) + delta[2] * scale)));
            if (FiniteTransform(pose)) {
                StopBodyAt(bodyB, pose);
                TransformToMatrix(&bodyMats[16 * rb], bodyB->getWorldTransform());
            }
            continue;
        }
        const float safeBound = limit + 1.999f;
        if (d2 < safeBound * safeBound)
            continue;
        const float dist = std::sqrt(d2);
        if (dist - limit < 2.0f)
            continue;
        const float k = limit / dist;
        float ma[16], t[16];
        std::memcpy(ma, maPtr, sizeof(ma));
        D3dxTranslation(reinterpret_cast<D3DXMATRIXF*>(t),
                        (mbPtr[12] - ma[12]) * k,
                        (mbPtr[13] - ma[13]) * k,
                        (mbPtr[14] - ma[14]) * k);
        D3dxMul(reinterpret_cast<D3DXMATRIXF*>(ma),
                reinterpret_cast<const D3DXMATRIXF*>(ma),
                reinterpret_cast<const D3DXMATRIXF*>(t));
        btTransform tr = bodyB->getWorldTransform();
        tr.setOrigin(btVector3(ma[12], ma[13], ma[14]));
        StopBodyAt(bodyB, tr);   // x64 inline reset, see StopBodyAt
        TransformToMatrix(&bodyMats[16 * rb], bodyB->getWorldTransform());
#endif
    }

    // ---- part 2: dynamic bodies drive the bone world matrices ---------
    for (int i = 0; i < rcount; ++i) {
        const mdl::RigidRecord& rec = rigids[i];
        if (static_cast<signed char>(rec.mode) <= 0)
            continue;
        const int bone = rec.boneIndex;
        // Deliberate hardening: the original checks only for a negative index
        // (0x1400C39D2/0x1400C39D7/0x1400C39D9) and then scales rec.boneIndex
        // by the 0x270 bone stride to write directly into bones[bi].matInit
        // (0x1400C3A2F/0x1400C3A39) without an upper bound, so an out-of-range
        // index overwrites adjacent application state. The port rejects the
        // record and leaves the bone matrix unchanged.
        // Defect CB-01.
        if (bone < 0 || bone >= boneCount)
            continue;
        btRigidBody* body = BodyOf(rec);
        if (body == nullptr)
            continue;                                       // port guard
        // Original 0x4B29CE routes this through the real D3DXMatrixMultiply
        // (x87, one rounding per element); an SSE float chain drifts 1-2 ULP
        // into every physics bone. Reuse cached bodyMats[16 * i] from part 1.
        D3dxMul(reinterpret_cast<D3DXMATRIXF*>(bones[bone].matInit),
                reinterpret_cast<const D3DXMATRIXF*>(rec.invTransform),
                reinterpret_cast<const D3DXMATRIXF*>(&bodyMats[16 * i]));
    }

    physics_scale::Readback(m);

    // ---- part 3: derive the per-bone physics pose ----------------------
    for (int i = 0; i < rcount; ++i) {
        const mdl::RigidRecord& rigid = rigids[i];
        if (static_cast<signed char>(rigid.mode) <= 0)
            continue;
        const int bi = rigid.boneIndex;
        // Deliberate hardening: the original sign-extends rec.boneIndex and
        // tests only its sign (0x1400C39D2/0x1400C39D9) before indexing the
        // bones table throughout this readback, so an out-of-range bone index
        // reads and writes adjacent application state. The port skips such a
        // record.
        // Defect CB-01.
        if (bi < 0 || bi >= boneCount)
            continue;
        ReadbackBone(*mdl::Mdl(m), bi, rigid.mode, {});
    }
    physics_scale::FinishReadback(m);
}

mdl::GravityKey physics_gravity::Current(MMDApp& app) {
    mdl::GravityKey input{};
    input.acceleration = app.GravityMagnitude();
    std::memcpy(input.direction, app.GravityDirection(), sizeof(input.direction));
    input.noise = app.GravityNoise();
    input.noiseEnabled = app.GravityNoiseEnabled();
    return input;
}

void physics_gravity::Step(btDiscreteDynamicsWorld& world, const mdl::GravityKey& input,
                           float& timer, float seconds, playback_timing::PhysicsClock* clock) {
    const auto windRandom = [&] {
        return clock ? clock->NextWindRandom() : std::rand();
    };
    // ---- random-wind / gravity-noise block (0x46F582..0x46F6B4) ----------
    // With the noise mode byte 0xA0CD4 set, this REPLACES the normal
    // per-pass gravity apply (both branches jump to 0x46F7DB, right past
    // the normal setGravity at 0x46F7D9 - everything else in the pass,
    // including the settle steps, still runs): the wind timer (0x9EDCC)
    // accumulates the real dt and every 0.5s a gravity perturbation is
    // applied through world vtable slot
    // 0x34 (setGravity - the MMD "wind" is a randomized gravity vector).
    //   strength = rand()*10.0/32767.0 * [0x9EDC8] + [0x9EDC4]
    //   axis     = (rand()*0.2/32767.0 - 0.100000001490116 + [0x9EDBx])
    //              * strength   (x87 doubles, float stores; constants
    //                          0x52C170/0x52E9F8/0x52E9F0/0x52BEA8)
    // x64 (0x7FF7CB44BECF..0x7FF7CB44BF98) computes the same chain in
    // single precision (cvtdq2ps + mulss/divss/addss) with float
    // constants: divisor 0x7FF7CB552D30 = 0x46FFFE00 = 32767.0f EXACTLY
    // (an earlier audit note read this as 32768.0f/0x47000000 - that is a
    // misread; the bytes are 00 FE FF 46), 0.2f at 0x7FF7CB552D2C, 0.1f
    // at 0x7FF7CB552B38 and 10.0f preloaded from 0x7FF7CB552980.  The
    // divisor below therefore stays 32767.0 in BOTH paths; only the
    // arithmetic precision differs (see the #if paths).
    // Vector element order is (0x9EDB8, 0x9EDBC, 0x9EDC0, 0).
    if (input.noiseEnabled) {
        // x64 0x7FF7CB44BEA4..0x7FF7CB44BEC9: the timer accumulates with a
        // single float add (addss, result stored back unconditionally) and
        // the compare is `comiss xmm0,[0x7FF7CB55298C=0.5f]; jbe skip` -
        // the perturbation fires only when the timer is STRICTLY greater
        // than 0.5; an exactly-0.5 timer does not fire.
        timer += seconds;
        if (timer > 0.5f) {                          // flt_52960C
#if defined(_MSC_VER) && defined(_M_IX86)
            // x87 transcription of 0x46F5BA..0x46F66E: every intermediate
            // stays extended; strength is stored to a FLOAT slot at
            // 0x46F5DF and reloaded for each component multiply.
            const int strengthInt =
                input.noise;          // fimul (integer)
            const float gravmag = input.acceleration;
            static const double kTen = 10.0;            // dbl_52C170
            static const double kRandMax = 32767.0;     // dbl_52E9F8
            static const double kNoise = 0.20000000298023224;   // 52E9F0
            static const double kOffset = 0.10000000149011612;  // 52BEA8
            int rStrength = windRandom(), rX = windRandom(),
                rY = windRandom(), rZ = windRandom();
            float strengthF, e0, e1, e2;
            const float dirX = input.direction[0],
                        dirY = input.direction[1],
                        dirZ = input.direction[2];
            __asm {
                fild        rStrength
                fmul        qword ptr [kTen]
                fdiv        qword ptr [kRandMax]
                fimul       strengthInt
                fadd        gravmag
                fstp        strengthF
                fild        rX
                fmul        qword ptr [kNoise]
                fdiv        qword ptr [kRandMax]
                fsub        qword ptr [kOffset]
                fadd        dirX
                fmul        strengthF
                fstp        e0
                fild        rY
                fmul        qword ptr [kNoise]
                fdiv        qword ptr [kRandMax]
                fsub        qword ptr [kOffset]
                fadd        dirY
                fmul        strengthF
                fstp        e1
                fild        rZ
                fmul        qword ptr [kNoise]
                fdiv        qword ptr [kRandMax]
                fsub        qword ptr [kOffset]
                fadd        dirZ
                fmul        strengthF
                fstp        e2
            }
            world.setGravity(btVector3(e0, e1, e2));
            timer = 0.0f;                     // 0x46F6AC
#else
            // x64 0x7FF7CB44BECF..0x7FF7CB44BFB7: the SAME chain as the
            // x87 block but in single precision - cvtdq2ps + mulss 10.0f
            // + divss 32767.0f (0x46FFFE00) for the strength, then per
            // axis mulss 0.2f / divss 32767.0f / subss 0.1f / addss dir /
            // mulss strength.  The strength stays a float value end to
            // end (no double round-trip).
            const int rStrength = windRandom();
            const float noise =
                static_cast<float>(input.noise);
            const float gravmag = input.acceleration;
            const float strength =
                ((static_cast<float>(rStrength) * 10.0f) / 32767.0f) *
                    noise + gravmag;
            const float e0 =
                ((static_cast<float>(windRandom()) * 0.2f) / 32767.0f -
                 0.1f + input.direction[0]) * strength;
            const float e1 =
                ((static_cast<float>(windRandom()) * 0.2f) / 32767.0f -
                 0.1f + input.direction[1]) * strength;
            const float e2 =
                ((static_cast<float>(windRandom()) * 0.2f) / 32767.0f -
                 0.1f + input.direction[2]) * strength;
            world.setGravity(btVector3(e0, e1, e2));
            timer = 0.0f;                     // 0x46F6AC
#endif
        }
        return;
    }
    // ---- normal per-pass gravity apply (0x46F6B9..0x46F7D9) ------------
    // Runs every physics pass with the noise mode off: an all-zero
    // direction gets Y nudged to 0.1f (flt_0x529624), the direction goes
    // through the real D3DXVec3Normalize, and each gravity component is
    // (n_i*mag)*10.0f.  x64 0x7FF7CB44C0C1..0x7FF7CB44C0E9 runs that
    // product as two mulss (mag, then the preloaded 10.0f) - single
    // precision, one rounding per multiply.  The wind block above jumps
    // to 0x46F7DB - right past this setGravity - and physics-off
    // (A0CC4<=0) skips both.
    {
        float dir[3] = {input.direction[0], input.direction[1], input.direction[2]};
        if (dir[0] == 0.0f && dir[1] == 0.0f && dir[2] == 0.0f)
            dir[1] = 0.1f;                  // flt 0x529624
        D3dxVec3Normalize(dir, dir);                          // 0x46F741
        const float mag = input.acceleration;
        world.setGravity(btVector3(
            (dir[0] * mag) * 10.0f,
            (dir[1] * mag) * 10.0f,
            (dir[2] * mag) * 10.0f));                         // 0x46F7D9
    }
}

static void ResetTimelineWorld(btDiscreteDynamicsWorld& world) {
    if (auto* dynamics = dynamic_cast<DynamicsWorld*>(&world)) dynamics->ResetLocalTime();
    world.getConstraintSolver()->reset();
    auto& objects = world.getCollisionObjectArray();
    for (int i = 0; i < objects.size(); ++i) {
        auto* body = btRigidBody::upcast(objects[i]);
        if (!body || (body->isStaticObject() && !body->isKinematicObject())) continue;
        if (body->isKinematicObject() && body->getMotionState()) {
            btTransform pose;
            body->getMotionState()->getWorldTransform(pose);
            ReseatRigidBody(body, pose);
        }
        body->setInterpolationWorldTransform(body->getWorldTransform());
        body->clearForces();
        body->activate(true);
    }
    auto* dispatcher = world.getDispatcher();
    for (int i = 0; i < dispatcher->getNumManifolds(); ++i)
        dispatcher->clearManifold(dispatcher->getManifoldByIndexInternal(i));
}

// Physics section of the FrameDriver (original 0x46F0D0..0x46FEB8 core).
// The timeline scheduler drives the native world in fixed steps. A visual
// pass reuses the last simulated pose without updating the rigid bodies.
static void RunPhysicsFrame(MMDApp* app, unsigned char selActive, float timelineStep,
                            playback_timing::FixedStepAudit* audit = nullptr) {
    using Phase = playback_timing::FixedStepAudit;
    auto& s = *app;
    const bool timeline = timelineStep >= 0.f;
    const bool initializing = timeline && timelineStep == 0.f;
    const bool visualOnly = s.PlaybackActive() && !timeline;
    const bool pausedTrace = !MMD_ORIGINAL_PROFILE && s.NativePhysicsMode() == 3 &&
        !timeline && !s.PlaybackActive();
    const bool moved = s.state.physicsBodiesMoved != 0;
    auto* trackedModel = s.PlaybackActive() && selActive && !s.state.optflag[0] && !s.FrameStepPlayback()
        ? s.SelectedModel() : nullptr;
    auto* skippedModel = timeline && !initializing ? trackedModel : nullptr;
    std::array<unsigned char*, kModelSlotCount> activeModels{};
    std::array<unsigned, kModelSlotCount> activeSlots{};
    std::size_t activeModelCount = 0;
    const bool preSyncedScale = !visualOnly && (!pausedTrace || moved || s.PhysicsResetPending());
    for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
        if (auto* model = app->ModelSlot(static_cast<int>(slot))) {
            activeModels[activeModelCount] = model;
            activeSlots[activeModelCount] = slot;
            ++activeModelCount;
            bone_scale::RestoreTransforms(model);
            if (preSyncedScale && model != skippedModel) physics_scale::Sync(model);
        }
    }
    // Bisect switch for the crash investigation: with MIKUMIKUSTUDIO_SKIP_PHYSICS
    // set, this frame's whole physics update (kinematic sync, stepSimulation and
    // readback) is a no-op.  If the heap-corruption crashes disappear, the
    // corruption is inside the physics build/step; if they stay, the physics
    // world is only another victim.  Unset in the shipped case costs one cached
    // environment probe.
    static const bool skipPhysics = [] {
        char value[8]{};
        return GetEnvironmentVariableA("MIKUMIKUSTUDIO_SKIP_PHYSICS", value,
                                       sizeof(value)) > 0 &&
               value[0] != '\0' && value[0] != '0';
    }();
    if (skipPhysics)
        return;
    // ---- gate A: the shared message-seen / pump counter ------------------
    // ONE field in both originals (x64 app+0xA1E18 / x86 app+0xA0D6C =
    // state.messageSeen), with three jobs: the Present gate in section 9 of
    // FrameDriver, the pump-region gates, and this physics gate. Every
    // window message (MainWndProc entry) and each dialog-proc entry point
    // resets it to 1; the pump prologue (AdvanceFrameRenderGate,
    // 0x7FF7CB44755E..0x7FF7CB4475DD / x86 0x46B0B1..0x46B117, called at the
    // top of FrameDriver) refreshes it to 1 while playing ([0x368]/[0x330]),
    // while the idle-physics suppress toggle is OFF ([0xA54CC] / x86
    // 0xA4420 = FrameVolumeControlEnabled, menu 299) or while the modeless
    // model-edge dialog is open ([0xA1B98] / x86 0xA0B50 = FrameRangeDialog,
    // menu 259); otherwise it walks 1->2->3->0.  0x7FF7CB44B8E7
    // (`cmp [app+0xA1E18],0 / jz -> 0x7FF7CB44C8D6`, x86 twin 0x46EFBE)
    // skips the ENTIRE physics section - wind, gravity, settle request,
    // pose passes, world pass and readback - once it has decayed to 0, i.e.
    // two pump passes after the last trigger dropped.  A mouse hovering the
    // window keeps it alive through WM_MOUSEMOVE, like the original.
    // (PlaybackCatchup is not behind this gate in the port: the x64
    // catch-up blocks share it but can only run while playing, which
    // already holds the counter open.)
    if (!timeline && s.state.messageSeen == 0)
        return;                       // 0x7FF7CB44B8E7 -> 0x7FF7CB44C8D6
    ui_metrics::Add(ui_metrics::Physics);
    PhysicsScene* scene = s.Physics();
    if (scene == nullptr)
        return;
    btDiscreteDynamicsWorld* world = scene->world;   // slot 64 / 0x40
    if (world == nullptr)
        return;
#if !MMD_ORIGINAL_PROFILE
    // Publish a lazy hull source only on simulation frames when an external
    // solver advertises MMS_PHYSICS_CAP_MESH_HULLS. Steady-state steps pay
    // zero matrix-inversion or allocation cost; Build() runs only if the
    // external solver creates or recreates its world during this frame.
    const mdl::ModelRecord* liveHullRecords[kModelSlotCount]{};
    std::optional<mesh_hull_source::Scope> liveHullScope;
    std::optional<physics_backend::LiveModelScope> liveModelScope;
    const auto activeSolver = physics_solver::Active();
    const bool hybridActive = physics_backend::HasHybridAssignments();
    const bool needLiveRecords = !visualOnly && (hybridActive ||
        (physics_solver::WantsMeshHulls(activeSolver) && !physics_solver::OfflineBakeOnly(activeSolver)));
    if (needLiveRecords) {
        for (std::size_t idx = 0; idx < activeModelCount; ++idx)
            liveHullRecords[activeSlots[idx]] = mdl::Mdl(activeModels[idx]);
        if (hybridActive)
            liveModelScope.emplace(liveHullRecords, kModelSlotCount);
        // Scope is lazy: Build() only runs if an external solver actually creates a world requesting mesh hulls.
        liveHullScope.emplace(liveHullRecords, kModelSlotCount);
    }
#endif
    const int count = s.NativePhysicsMode();
    const auto& timing = s.PlaybackTiming();
    double simulationRate = timeline ? playback_timing::SimulationRate(timing)
                                     : playback_timing::PhysicsRate(timing);
    auto* nativeWorld = dynamic_cast<DynamicsWorld*>(world);
#if !MMD_ORIGINAL_PROFILE
    const bool preview = nativeWorld && !timeline && !s.PlaybackActive() &&
        !s.FrameStepPlayback() && !s.RecordingWindow();
    physics_preview::Budget::Plan previewPlan{};
    if (preview) {
        previewPlan = nativeWorld->previewBudget.Begin(playback_timing::PhysicsRate(timing),
            pausedTrace ? 1.f / 30.f : g_CatchupDtBudget);
        simulationRate = previewPlan.rate;
    } else if (nativeWorld) {
        nativeWorld->previewBudget.Reset();
    }
#else
    constexpr bool preview = false;
#endif
    const float fixedStep = static_cast<float>(1.0 / simulationRate);
    if (!visualOnly && (!pausedTrace || moved) && count > 0) {
        auto& solver = world->getSolverInfo();
        const auto tuned = bake::SolverSettings(timing.physics, simulationRate);
        solver.m_erp = tuned.erp;
        solver.m_globalCfm = tuned.cfm;
        solver.m_numIterations = tuned.solverIterations;
#if !MMD_ORIGINAL_PROFILE
        if (nativeWorld) {
            nativeWorld->SetRateCompensation(simulationRate);
            // External solvers receive the same time base as the built-in
            // path: authored seconds per output second, steps per output
            // second and the rate the host calibrated ERP/CFM and soft
            // damping to. The authored step stays 1 / SimulationRate.
            physics_backend::StepTiming stepTiming;
            stepTiming.referenceRateHz =
                static_cast<std::uint32_t>(timing.physics.parameterReferenceRateHz);
            if (timeline) {
                stepTiming.timelineSpeed = static_cast<float>(playback_timing::Speed(timing));
                stepTiming.stepRateHz =
                    static_cast<std::uint32_t>(playback_timing::PhysicsRate(timing));
                // Only real-time playback is under a per-frame budget. Frame-step
                // recording and image sequence export compute every fixed step,
                // so their solvers must not trade internal substeps for speed.
                stepTiming.frameBudgetSeconds = nativeWorld->IsOffline() || s.FrameStepPlayback()
                    ? 0.f : static_cast<float>(playback_timing::kPhysicsCatchUpBudgetSeconds);
            } else {
                // Idle preview plans its own step rate; plain idle uses the
                // requested physics rate. Both run at authored speed. Only the
                // preview loop is a per-frame catch-up budget.
                stepTiming.timelineSpeed = 1.f;
                const long rate = std::lround(preview ? previewPlan.rate : simulationRate);
                stepTiming.stepRateHz = static_cast<std::uint32_t>((std::max)(1L, rate));
                stepTiming.frameBudgetSeconds = preview
                    ? static_cast<float>(playback_timing::kPhysicsCatchUpBudgetSeconds) : 0.f;
            }
            nativeWorld->SetStepTiming(stepTiming);
        }
#endif
        // Never retain pointers to history-owned joints. The native world
        // skips this scan until its constraints or solver parameters change.
        if (!nativeWorld || nativeWorld->UpdateSpringTuning(tuned.jointErp, tuned.cfm)) {
            for (int i = 0; i < world->getNumConstraints(); ++i) {
                auto* joint = dynamic_cast<PlaybackSpringConstraint*>(world->getConstraint(i));
                if (joint && joint->HasAnySprings())
                    joint->SetSolverParameters(tuned.jointErp, tuned.cfm);
            }
        }
    }
    if (!visualOnly && (!pausedTrace || moved) && count > 0) {
        auto input = physics_gravity::Current(s);
        if (initializing) input.noiseEnabled = 0;
        if (!input.noiseEnabled && input.direction[0] == 0.f &&
            input.direction[1] == 0.f && input.direction[2] == 0.f)
            s.GravityY() = 0.1f;
        physics_gravity::Step(*world, input, s.state.gravityNoiseTimer,
                              timeline ? timelineStep : s.DeltaTime(),
                              timeline ? &s.PlaybackPhysicsClock() : nullptr);
    }
    // 0x46F575: `cmp [ebx+0xA0CC4], 0 / jle 0x46F7DB` - A0CC4 == 0
    // ("physical operation: no calculation") skips the random-wind block
    // AND the normal gravity apply (both jump to 0x46F7DB) and continues
    // into the settle request, the pose passes and the readback.
    // The early `return` the port used to have here skipped the second
    // pose pass, leaving the +0x16C/+0x178 pose block on the physics
    // source instead of restoring the kinematic one (proven by the
    // AllStar physics-off A/B: orig F-pose = identity, port F-pose =
    // the physics-source quaternion).
    unsigned char** models = s.ModelSlots();
#ifdef MIKUMIKUSTUDIO_DIAG
    char stageCaptureValue[2]{};
    static LONG stagesCaptured = 0;
    // Arm on the first executable physics pass, including the synchronous
    // PMM-load pass.  Waiting for optflag[0] to clear observes a world that has
    // already been stepped and makes the original/MikuMikuStudio solver inputs
    // incomparable.
    const bool captureStages =
        GetEnvironmentVariableA("MIKUMIKUSTUDIO_AB_PHYSICS_STAGES",
                                stageCaptureValue,
                                sizeof(stageCaptureValue)) == 1 &&
        stageCaptureValue[0] == '1' &&
        // Startup executes an empty-scene physics pass before a PMM is
        // chosen.  Do not consume the one-shot capture there: the useful
        // baseline is the first pass that actually owns model rigid bodies.
        s.ModelSlots()[0] != nullptr &&
        InterlockedCompareExchange(&stagesCaptured, 1, 0) == 0;
    if (captureStages)
        ArmBoneTransformIkProbe();
    if (captureStages)
        DumpWorldSolverInfo(world);
#endif

    // 0x46F7DB..0x46F808: the settle request sits inside the
    // "selection active" gate - var_14A1 (selActive, from FrameDriver
    // 0x46DCA6) && app+0x2F8 == 0 && app+0x9ED90 == 0.  Without the gate
    // idle load frames keep re-requesting the 3x settle passes, stepping
    // the world four times per frame instead of once (proven by the
    // body-3 origin write-watch: original alternates proceed/sync, the
    // port emitted two proceedToTransform writes per sync).
    if (!visualOnly && !pausedTrace && selActive != 0 &&
        s.state.optflag[0] == 0 &&        // 0x2F8 model-mode flag
        s.state.frameStepPlayback == 0) {     // 0x9ED90 frame-step flag
        // 0x46F7FF / x64 0x7FF7CB44C12E: `cmp [app+0xA137C],0 / jnz` -
        // 0xA137C 是上一趟泵的 selActive 滞留闩锁（泵尾 0x7FF7CB456F21
        // 写回，App 初始化 0x7FF7CB42CA4C 清零）。settle 只在上升沿
        // （上一趟未激活）请求一次；跟踪持续激活期间闩锁抑制重复请求。
        if (s.state.selectionActiveLatch == 0)
            s.PhysicsResetPending() = 1;
    }

    // ---- gate B: accessory-edit dialog flag (x64 0x7FF7CB44C65B) --------
    // `cmp [app+0xA166D],0 / jnz -> 0x7FF7CB44C8D6` (the same landing label
    // gate A jumps to) skips ONLY the two pose passes, the world pass, the
    // readback and the moved-flag clear below.  The gravity/wind blocks and
    // the settle request above have already run by then - the previous
    // top-of-function early return on accessoryEditDialogOpen (which also killed gravity and
    // the settle request) did not match x64.
    if (s.state.accessoryEditDialogOpen != 0)
        return;                       // 0x7FF7CB44C65B -> 0x7FF7CB44C8D6

#ifdef MIKUMIKUSTUDIO_DIAG
    int stepCount = 0;
    const char* stepLabels[16]{};
    const bool traceSteps = getenv("MIKUMIKUSTUDIO_TRACE_STEPS") != nullptr;
    if (traceSteps) {
        // All application worlds are constructed by SceneConstruct.
        const float localTime =
            static_cast<const DynamicsWorld*>(world)->LocalTime();
        unsigned localBits = 0;
        std::memcpy(&localBits, &localTime, 4);
        fprintf(stderr,
                "PHYSFRAME enter settle=%d count=%d localTime=%08X\n",
                (int)(s.PhysicsResetPending() != 0), count,
                localBits);
    }
    auto stepWorld = [world, fixedStep, &stepCount, &stepLabels](const char* label) {
        if (stepCount < 16) stepLabels[stepCount] = label;
        ++stepCount;
        world->stepSimulation(fixedStep, 1, fixedStep);  // 0x46F206
    };
#else
    auto stepWorld = [world, fixedStep](const char*) {
        world->stepSimulation(fixedStep, 1, fixedStep);  // 0x46F206
    };
#endif

    // var_14C8 - the MAIN step's timeStep.  Initialised in PlaybackCatchup
    // (0x46EFDE = app+0xA06BC, overwritten with 1/fps in frame-step mode at
    // 0x46F00D) and DECREMENTED by 1/60 per catch-up substep (0x46F226 and
    // the BLOCK 2 twin): the settle main step steps only the REMAINDER of
    // the frame's dt, not the full dt again.  Stepping the full dt here
    // double-counts the catch-up substeps - in recording mode that is a
    // 1.5x physics overdrive every pass, which progressively destabilises
    // the spring/constraint solver (the ③-C upside-down explosion).
    // The extra step (0x46FD7F) and the settle steps (0x46FE0C) push
    // flt_52EA00 for BOTH timeStep and fixedTimeStep - they stay 1/60.
    float mainTimeStep = g_CatchupDtBudget;
#ifdef MIKUMIKUSTUDIO_DIAG
    // DIAGNOSTIC ONLY: force the main step's timeStep to probe which
    // per-pass dt the original effectively runs at in real time.
    if (const char* forced = getenv("MIKUMIKUSTUDIO_FORCE_MAINDT"))
        mainTimeStep = static_cast<float>(atof(forced));
    // DIAGNOSTIC ONLY: zero the substep accumulator after the first
    // (load) physics pass, isolating the load-pass main substep from the
    // idle evolution.
    static bool zeroLocalTimeAfterLoad =
        getenv("MIKUMIKUSTUDIO_ZERO_LT_AFTER_LOAD") != nullptr;
#endif

    // Per-model morph application + pose source selection, ordered by the
    // PMM model-display order (the x86 field was model+0x2D7D).
    const int posePassMode = !visualOnly && s.PhysicsResetPending() != 0
                       ? 0
                       : count;
    // Both pose passes use display order, with scene slot as the tie breaker.
    // Build the order once instead of scanning every slot for every possible row.
    std::array<unsigned, kModelSlotCount> poseOrder;
    auto poseEnd = poseOrder.begin();
    for (std::size_t idx = 0; idx < activeModelCount; ++idx) {
        const auto* model = activeModels[idx];
        if (model == skippedModel) continue;
        const unsigned order = mdl::Mdl(model)->comboSelIndex2;
        if (order <= kModelSlotCount) *poseEnd++ = order * kModelSlotCount + activeSlots[idx];
    }
    std::sort(poseOrder.begin(), poseEnd);
    const auto updatePose = [&](int afterPhysics, int physicsMode, bool applyMorphs) {
        for (auto it = poseOrder.begin(); it != poseEnd; ++it) {
            auto* model = models[*it % kModelSlotCount];
            if (applyMorphs) ModelApplyMorphs(model);
            SetPhysicsMode(model, afterPhysics, models, physicsMode);
        }
    };
    updatePose(0, posePassMode, true);
    if (audit) audit->End(Phase::Pose);
    // Kinect publishes its latest pose after playback catch-up. Stage that
    // kinematic input for the next simulation tick without stepping here.
    if (visualOnly && trackedModel && count > 0) ModelKinematicSyncImpl(trackedModel, false);
#ifdef MIKUMIKUSTUDIO_DIAG
    if (captureStages)
        DumpFrameEntryState(app, "physics_pose0.json", false);
#endif

    // Settle section gate (0x46FCEF; x64 0x7FF7CB44C6E5..0x7FF7CB44C73D,
    // `test eax,edx / jz 0x7FF7CB44C85F`): moved | settle | frame advanced,
    // model count 1..3, no seek pending (frameCopyDialog app+0xA1BC8 == 0).
    const bool settle = s.PhysicsResetPending() != 0;
    const bool frameAdv = s.PlaybackActive() != 0;           // 0x330
    const bool runWorldPass = count == 1 || count == 2 ||
        (count == 3 && (moved || settle || frameAdv));
#ifdef MIKUMIKUSTUDIO_DIAG
    // DIAGNOSTIC ONLY (never set in production): MIKUMIKUSTUDIO_IDLE_NO_STEP=1
    // skips the world pass entirely on passes with no settle/moved/frame
    // activity, freezing the post-seek state so a capture can tell whether
    // a rendering divergence originates in the seek pass itself or in the
    // idle substep evolution that follows it.
    const bool idleNoStep = getenv("MIKUMIKUSTUDIO_IDLE_NO_STEP") != nullptr &&
        !(moved || settle || frameAdv);
#else
    constexpr bool idleNoStep = false;
#endif
    if (!visualOnly && runWorldPass && !idleNoStep &&
        s.state.frameCopyDialog == 0) {
        // Third bisect level (crash investigation): with
        // MIKUMIKUSTUDIO_SKIP_PHYSICS_SYNC set, only the per-model kinematic
        // sync (the segment that pushes bone transforms into the rigid bodies
        // and therefore into the broadphase) is skipped; the solver and the
        // readback keep running.
        static const bool skipSync = [] {
            char value[8]{};
            return GetEnvironmentVariableA("MIKUMIKUSTUDIO_SKIP_PHYSICS_SYNC",
                                           value, sizeof(value)) > 0 &&
                   value[0] != '\0' && value[0] != '0';
        }();
        static const bool parallelModelPhysics = [] {
            const char* value = std::getenv("MMS_PARALLEL_MODEL_PHYSICS");
            return !value || value[0] != '0';
        }();
        bool anySoftModels = false;
        bool isHybrid = false;
#if !MMD_ORIGINAL_PROFILE
        isHybrid = hybridActive;
        for (std::size_t idx = 0; idx < activeModelCount; ++idx) {
            if (pmx21::HasSoftBodies(activeModels[idx])) {
                anySoftModels = true;
                break;
            }
        }
#endif
        const bool canParallelModels = parallelModelPhysics && !anySoftModels && !isHybrid &&
            preSyncedScale && activeModelCount >= 2;
        const auto runParallelModels = [&](auto&& fn) {
            if (!canParallelModels) {
                for (std::size_t idx = 0; idx < activeModelCount; ++idx) fn(idx);
                return;
            }
            PhysicsParallelPool::Instance().ParallelFor(
                activeModelCount,
                [&](std::size_t, std::size_t idx) { fn(idx); });
        };
        if (!skipSync) {
            runParallelModels([&](std::size_t idx) {
                if (activeModels[idx] != skippedModel)
                    ModelKinematicSyncImpl(activeModels[idx], preSyncedScale);  // 0x46FD4D
            });
        }
#ifdef MIKUMIKUSTUDIO_DIAG
        if (captureStages)
            DumpRigidBodyState(app, "physics_sync.rigids.json");
        if (captureStages)
            DumpFrameEntryState(app, "physics_sync.json", false);
#endif

        // 0x46FDBB..0x46FDCA: the single-step path pushes var_14C8 as
        // timeStep (fixedTimeStep stays flt_52EA00 = 1/60).  In the
        // moved && count==3 path (0x46FD7F) BOTH the main and extra
        // steps push flt_52EA00 - var_14C8 is skipped entirely there.
        const float mainDt = timeline ? timelineStep :
            (moved && count == 3) ? fixedStep : mainTimeStep;
#ifdef MIKUMIKUSTUDIO_DIAG
        if (stepCount < 16) stepLabels[stepCount] = "main";
        ++stepCount;
#endif
        // Second bisect level (crash investigation): skipping only the solver
        // steps keeps the scene build/sync/readback, so a crash that survives
        // here comes from the build side rather than from the solver.
        static const bool skipStep = [] {
            char value[8]{};
            return GetEnvironmentVariableA("MIKUMIKUSTUDIO_SKIP_PHYSICS_STEP",
                                           value, sizeof(value)) > 0 &&
                   value[0] != '\0' && value[0] != '0';
        }();
        if (initializing) {
            // Establish the starting pose without hidden settle ticks. Those
            // ticks advance time outside the scheduler and vary with FPS.
            for (int j = 0; j < kModelSlotCount; ++j)
                if (models[j] != nullptr) ModelDynamicReseat(models[j]);
            ResetTimelineWorld(*world);
            s.PhysicsResetPending() = 0;
            s.NotifyPhysicsReset();
#if !MMD_ORIGINAL_PROFILE
            if (!s.FrameStepPlayback() && activeSolver && !hybridActive &&
                !physics_solver::OfflineBakeOnly(activeSolver))
                physics_backend::PrepareWorld(*world);
#endif
        }
        if (pausedTrace && settle) {
            // A deliberate seek reseats the world without advancing time.
            for (int j = 0; j < kModelSlotCount; ++j)
                if (models[j] != nullptr) ModelDynamicReseat(models[j]);
            ResetTimelineWorld(*world);
            s.PhysicsResetPending() = 0;
            s.NotifyPhysicsReset();
        }
#if !MMD_ORIGINAL_PROFILE
        if (preview && settle && !pausedTrace) {
            // Reseat once before the budgeted solve. Repeating reset/step three
            // times after it bypasses the preview budget and discards motion.
            for (int j = 0; j < kModelSlotCount; ++j)
                if (models[j] != nullptr) ModelDynamicReseat(models[j]);
            ResetTimelineWorld(*world);
            s.PhysicsResetPending() = 0;
            s.NotifyPhysicsReset();
        }
#endif
        if (!skipStep && !initializing && (!pausedTrace || moved)) {
            MMD_PERF_SCOPE(PhysicsStep);
#if !MMD_ORIGINAL_PROFILE
            if (preview) {
                const bool reseated = settle && !pausedTrace;
                const float dt = reseated ? fixedStep : moved ? (std::max)(fixedStep, previewPlan.seconds)
                                                              : previewPlan.seconds;
                const int maxSteps = reseated ? 1 : previewPlan.maxSteps;
                const auto begin = std::chrono::steady_clock::now();
                const int due = world->stepSimulation(dt, maxSteps, fixedStep);
                nativeWorld->previewBudget.Observe(
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count(),
                    (std::min)(due, maxSteps));
            } else
#endif
            {
                const int idleLimit = std::clamp(playback_timing::PhysicsRate(timing) / 6, 10, 8192);
                const int maxSteps = timeline ? 1 : idleLimit;
                if (audit) audit->BeginWorld();
                world->stepSimulation(pausedTrace ? 1.f / 30.f : mainDt, maxSteps, fixedStep);
                if (audit) audit->EndWorld();
            }
        }
        if (!preview && !pausedTrace && !timeline && moved && count == 3)
            stepWorld("extra");                              // 0x46FD97
#ifdef MIKUMIKUSTUDIO_DIAG
        if (captureStages)
            DumpRigidBodyState(app, "physics_step.rigids.json");
        if (captureStages)
            DumpFrameEntryState(app, "physics_step.json", false);
#endif

        if (settle && !preview && !pausedTrace && !initializing) {
#if !MMD_ORIGINAL_PROFILE
            if (timeline)
                s.PlaybackPhysicsClock().InvalidateVisualBridge(s.PlaybackCursorSeconds());
#endif
            for (int iter = 3; iter >= 1; --iter) {
                // x64 twin: 255 count-down walk (mov edi, 0FFh at 0x7FF7CB44C7E8).
                for (int j = 0; j < kModelSlotCount; ++j)
                    if (models[j] != nullptr && models[j] != skippedModel)
                        ModelDynamicReseat(models[j]);      // 0x46FDF7
#ifdef MIKUMIKUSTUDIO_DIAG
                if (captureStages) {
                    char name[64]{};
                    std::snprintf(name, sizeof(name),
                                  "physics_settle_pre%d.rigids.json", 4 - iter);
                    DumpRigidBodyState(app, name);
                }
#endif
                if (audit) audit->BeginWorld();
                stepWorld("settle");
                if (audit) audit->EndWorld();
#ifdef MIKUMIKUSTUDIO_DIAG
                if (captureStages) {
                    char name[64]{};
                    std::snprintf(name, sizeof(name),
                                  "physics_settle_post%d.rigids.json", 4 - iter);
                    DumpRigidBodyState(app, name);
                }
#endif
            }
            s.PhysicsResetPending() = 0;
            s.NotifyPhysicsReset();
        }
#ifdef MIKUMIKUSTUDIO_DIAG
        if (captureStages)
            DumpRigidBodyState(app, "physics_settle.rigids.json");
        if (captureStages)
            DumpFrameEntryState(app, "physics_settle.json", false);
#endif

        // 0x46FE34..0x46FE58: on x86 the readback loop and the 0xA066C
        // clear sit AFTER the world-pass gate (label 0x46FE34) and run
        // even when the gate skipped every step.  x64 MOVED both inside:
        // the settle-gate failure at 0x7FF7CB44C73D jumps to
        // 0x7FF7CB44C85F - PAST the 255-slot readback walk (mov edi,0FFh
        // at 0x7FF7CB44C83C, sub_7FF7CB4E3470 per model) and past the
        // moved clear (`mov byte [app+0xA1678],0` at 0x7FF7CB44C857).
        // ModelPhysicsReadback only touches module-level bone_scale::states when
        // physics_scale::HasScaledState(model) is true. Parallelize when no model
        // has active scaled rigids; otherwise keep serial.
        bool anyScaledModels = false;
        for (std::size_t idx = 0; idx < activeModelCount; ++idx) {
            if (physics_scale::HasScaledState(activeModels[idx])) {
                anyScaledModels = true;
                break;
            }
        }
        if (canParallelModels && !anyScaledModels) {
            runParallelModels([&](std::size_t idx) {
                ModelPhysicsReadback(activeModels[idx]);        // 0x46FE49
            });
        } else {
            for (std::size_t idx = 0; idx < activeModelCount; ++idx)
                ModelPhysicsReadback(activeModels[idx]);        // 0x46FE49
        }
        if (audit) audit->End(Phase::Readback);
#ifdef MIKUMIKUSTUDIO_DIAG
        if (captureStages)
            DumpRigidBodyState(app, "physics_readback.rigids.json");
        if (captureStages)
            DumpFrameEntryState(app, "physics_readback.json", false);
#endif
        s.state.physicsBodiesMoved = 0;                       // 0x7FF7CB44C857
    }

#ifdef MIKUMIKUSTUDIO_DIAG
    if (traceSteps && stepCount > 0) {
        fprintf(stderr, "PHYSFRAME steps=%d settle=%d moved=%d count=%d labels=",
                stepCount, (int)settle, (int)moved, count);
        for (int i = 0; i < stepCount && i < 16; ++i)
            fprintf(stderr, "%s%s", i ? "," : "",
                    stepLabels[i] ? stepLabels[i] : "?");
        fprintf(stderr, "\n");
    }
#endif

    // Second pose pass with afterPhysics = 1 and physicsMode = model
    // count (0x46FE5F; x64
    // 0x7FF7CB44C85F..0x7FF7CB44C8D4). Pass 0 already applied morphs and
    // physics does not alter morph weights, so pass 1 skips ModelApplyMorphs.
    updatePose(1, count, false);
#ifdef MIKUMIKUSTUDIO_DIAG
    if (zeroLocalTimeAfterLoad) {
        static_cast<DynamicsWorld*>(world)->ResetLocalTime();
        zeroLocalTimeAfterLoad = false;
    }
    if (captureStages)
        DumpFrameEntryState(app, "physics_pose1.json", false);
#endif
}

void PhysicsFrame(MMDApp* app, unsigned char selActive) {
    RunPhysicsFrame(app, selActive, -1.f);
}

void StepPlaybackPhysics(MMDApp* app, unsigned char selActive, float seconds) {
    RunPhysicsFrame(app, selActive, seconds);
}

void playback_timing::StepWithAudit(MMDApp* app, unsigned char selection, float seconds,
                                    FixedStepAudit& audit, bool worldDetail) {
    const auto* scene = worldDetail && app ? app->Physics() : nullptr;
    PlaybackWorldScope scope(scene ? scene->world : nullptr, audit);
    RunPhysicsFrame(app, selection, seconds, &audit);
    audit.End(FixedStepAudit::PostPose);
}

}  // namespace mikumikustudio
