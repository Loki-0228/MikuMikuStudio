#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include <array>
#include <vector>
// ===========================================================================
// VA 0x004B4260 - direct frame seek / pose rebuild  (0x14F8 bytes)
// ===========================================================================
// __thiscall on the model block:
//
//   SeekModelFrame(model, frame, physicsMode)
//     frame        unsigned frame number (NOT seconds - no x30 rounding)
//     physicsMode  0/1 = no rigid notifications, 2 = notify on mode byte
//                  changes, 3 = full IK-off arming bookkeeping
//
// The stateless sibling of 0x4A31D0 (model_keyframe_advance.cpp): instead
// of advancing per-track cursors it walks each track from its first record
// every call, which is what the 30 call sites want - timeline scrub, play
// start, key registration/deletion, model reload and the VMD load tail
// (0x434B60) all snap the pose to an arbitrary frame.
//
// Key structural facts (live disasm 0x4B4A79..0x4B4ABE):
//   * every walk starts at the track's FIRST record, and the first record
//     of bone b / morph k is record number b / k itself (var_40 = 60*b,
//     var_5C = b; the loader places each track's first key at its own
//     index; record 0 is the shared frame-0 sentinel whose prev chain the
//     walks never follow here);
//   * bones whose type byte (+484) is > 6 (signed setle, negative bytes
//     pass) and != 8 are skipped ENTIRELY (0x4B4A5F), unlike 0x4A31D0
//     which processes them but skips position interpolation;
//   * the terminal zero-fill sets quat w (+344) to 1.0 (fld1), unlike
//     0x4A31D0's terminal which leaves w untouched;
//   * the exact-hit arming and the mid-interpolation re-arm only run for
//     physicsMode == 3; physicsMode == 2 performs plain mode-byte notifies;
//   * the selector window uses an unsigned jae against a SHORT-CIRCUIT
//     carried reference (0x4B51AC `cmp arg_0, ecx; jnb`): when the start
//     window test fails, the end-window condition never evaluates and the
//     reference stays selStart; otherwise it becomes selEnd - semantics
//     identical to 0x4A31D0's two-window structure;
//   * the eased rotation fraction feeds the slerp weights exactly like
//     0x4A31D0 (v175 = sub_4A05A0(...,3,...) at 0x4B52D1), and position
//     easing passes the raw fraction per axis (0x4B5640/0x4B569D/0x4B570A);
//   * return value is the last loop counter (bone count when bones were
//     processed) - the original leaves it in eax and no caller uses it.
//
// Reference: IDA live disassembly of MikuMikuDance.exe v932 (sole source of
// truth; ../translated/ reference files deviate).
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include <Windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/model.hpp"

#include "keyframe_common.hpp"

namespace mikumikustudio {
namespace {

using kfa::CopyIkDisplayFlags;
using kfa::RefreshIkSelectors;
using kfa::CopyBoneKeyVerbatim;
using kfa::WriteBonePrevVerbatim;
using kfa::MirrorBackupsToWorking;
using kfa::MirrorBackupsToCurrent;

// PI/2 as the original double constant at 0x530F48 (0x3FF921FB00000000).
// That value is (double)3.141592f * 0.5 - the x87-era float pi constant
// 0x40490FD8 promoted to double and halved.  C++17 has no std::bit_cast;
// MSVC's __builtin_bit_cast is accepted in constant expressions, so the
// static_assert pins the literal to the original bit pattern.
constexpr double kPiHalfBits = static_cast<double>(3.141592f) * 0.5;
static_assert(__builtin_bit_cast(std::uint64_t, kPiHalfBits) ==
                  0x3FF921FB00000000ULL,
              "pi/2 double constant bit-exact");

double PiHalfBits() {
    return kPiHalfBits;
}
// x86 flt_531134 / x64 flt_7FF7CB552C24: both originals clamp to
// +-0x3F7FFFEF (0.999999f), not 0x3F7FFFFF as first transcribed.
const float kQuatClamp = 0.999999f;

}  // namespace

void kfa::ApplyBoneSeekPhysics(unsigned char* model, int index, mdl::BoneRecord& bone,
    const BoneSeekPhysics& plan) noexcept {
    if (bone.physicsDisabled != plan.mode) {
        NotifyBonePhysicsMode(model, index, plan.mode);
        bone.physicsDisabled = plan.mode;
    }
    if (plan.rearm) {
        bone.rigidIdx = static_cast<std::int32_t>(plan.startFrame);
        MirrorBackupsToWorking(&bone);
    }
}

// ---- VA 0x004B4260 --------------------------------------------------------
namespace {
struct CachedTrackCursor {
    int slot = -1;
    std::uint32_t frame = 0;
    int prevSlot = -1;
    std::uint32_t prevFrame = 0;
};

struct ModelSeekCache {
    const unsigned char* model = nullptr;
    const mdl::DisplayKey* displayKeys = nullptr;
    CachedTrackCursor display{};
    const mdl::MorphKey* morphKeys = nullptr;
    int morphCount = 0;
    std::vector<CachedTrackCursor> morphs;
    const mdl::BoneKey* boneKeys = nullptr;
    int boneCount = 0;
    std::vector<CachedTrackCursor> bones;
    std::uint64_t stamp = 0;
};

ModelSeekCache& FindSeekCache(const unsigned char* model) {
    static thread_local std::array<ModelSeekCache, 16> pool{};
    static thread_local std::uint64_t clock = 0;
    ++clock;
    ModelSeekCache* oldest = &pool[0];
    for (auto& entry : pool) {
        if (entry.model == model) {
            entry.stamp = clock;
            return entry;
        }
        if (entry.stamp < oldest->stamp) oldest = &entry;
    }
    oldest->model = model;
    oldest->displayKeys = nullptr;
    oldest->display = {};
    oldest->morphKeys = nullptr;
    oldest->morphCount = 0;
    oldest->morphs.clear();
    oldest->boneKeys = nullptr;
    oldest->boneCount = 0;
    oldest->bones.clear();
    oldest->stamp = clock;
    return *oldest;
}

template <class KeyT>
int LocateKeyWithCursor(const KeyT* keys, std::size_t capacity, int head,
                        std::uint32_t targetFrame, CachedTrackCursor& cache,
                        bool& resolved) noexcept {
    int cur = head;
    if (cache.slot >= 0 && static_cast<std::size_t>(cache.slot) < capacity) {
        const int s = cache.slot;
        const bool headOk = (s == head && keys[s].frame == cache.frame);
        const bool midOk = (s != head && cache.prevSlot >= 0 &&
                            static_cast<std::size_t>(cache.prevSlot) < capacity &&
                            keys[s].frame == cache.frame &&
                            static_cast<int>(keys[s].previous) == cache.prevSlot &&
                            keys[cache.prevSlot].frame == cache.prevFrame &&
                            static_cast<int>(keys[cache.prevSlot].next) == s);
        if (headOk || midOk) {
            cur = s;
            if (keys[cur].frame >= targetFrame) {
                while (cur != head) {
                    const int prev = static_cast<int>(keys[cur].previous);
                    if (prev < 0 || static_cast<std::size_t>(prev) >= capacity ||
                        static_cast<int>(keys[prev].next) != cur) {
                        cur = head;
                        break;
                    }
                    if (keys[prev].frame < targetFrame) {
                        resolved = true;
                        cache = {cur, keys[cur].frame, prev, keys[prev].frame};
                        return cur;
                    }
                    cur = prev;
                }
                if (cur == head && keys[head].frame >= targetFrame) {
                    resolved = true;
                    cache = {head, keys[head].frame, -1, 0};
                    return head;
                }
            }
        }
    }
    resolved = false;
    if (keys[cur].frame < targetFrame) {
        for (;;) {
            const int next = static_cast<int>(keys[cur].next);
            if (next == 0) break;
            cur = next;
            if (keys[cur].frame >= targetFrame) {
                resolved = true;
                break;
            }
        }
    } else {
        resolved = true;
    }
    if (cur == head) {
        cache = {head, keys[head].frame, -1, 0};
    } else {
        const int prev = static_cast<int>(keys[cur].previous);
        if (prev >= 0 && static_cast<std::size_t>(prev) < capacity)
            cache = {cur, keys[cur].frame, prev, keys[prev].frame};
        else
            cache = {};
    }
    return cur;
}
}  // namespace

int SeekModelFrame(unsigned char* model, int frameArg, int physicsMode) {  // was Sub4B4260
    if(frameArg<0) {
        const int result=SeekModelFrame(model,0,physicsMode);
        negative_frames::EvaluateModel(model,frameArg);
        return result;
    }
    unsigned char* const m = model;
    const std::uint32_t frameU32 = static_cast<std::uint32_t>(frameArg);
    int result = 0;
    auto& seekCache = FindSeekCache(m);

    // ==== section 1: IK master track (0x4B426D) ===========================
    {
        mdl::DisplayKey* const keys = mdl::DisplayKeys(m);
        if (seekCache.displayKeys != keys) {
            seekCache.displayKeys = keys;
            seekCache.display = {};
        }
        const std::size_t displayCap = mdl::KeyPoolCapacity(keys);
        bool resolved = false;
        const int found = LocateKeyWithCursor(keys, displayCap, 0, frameU32,
                                              seekCache.display, resolved);
        if (!resolved) {
            // chain exhausted past a2: terminal variant A (0x4B43A0)
            mikumikustudio::mdl::Mdl(m)->loadComplete = keys[found].visible;
            CopyIkDisplayFlags(m, keys[found]);
            RefreshIkSelectors(m, keys, found, found, false, 0, 0);
        } else {
            if (keys[found].frame == frameU32) {
                // exact hit: variant B (0x4B42BF)
                mikumikustudio::mdl::Mdl(m)->loadComplete = keys[found].visible;
                CopyIkDisplayFlags(m, keys[found]);
                RefreshIkSelectors(m, keys, found, found, true, found, found);
            } else {
                // between keys: variant C (0x4B46BA) - flags/pairs from the
                // PREVIOUS record, forward condition against the found one
                const int prevIdx = static_cast<int>(keys[found].previous);
                mikumikustudio::mdl::Mdl(m)->loadComplete = keys[prevIdx].visible;
                CopyIkDisplayFlags(m, keys[prevIdx]);
                RefreshIkSelectors(m, keys, prevIdx, prevIdx, true, found,
                                   found);
            }
        }
    }

    // ==== section 2: morph tracks (0x4B4917) ==============================
    const int morphCnt = static_cast<int>(mdl::Mdl(m)->morphCount);
    if (morphCnt > 0) {
        mdl::MorphKey* const keys = mdl::MorphKeys(m);
        mikumikustudio::mdl::MorphRecord* const vals = mikumikustudio::mdl::Morphs(m);  // 136-byte structs
        if (seekCache.morphKeys != keys || seekCache.morphCount != morphCnt) {
            seekCache.morphKeys = keys;
            seekCache.morphCount = morphCnt;
            seekCache.morphs.assign(static_cast<std::size_t>(morphCnt), CachedTrackCursor{});
        }
        const std::size_t morphCap = mdl::MorphKeyCapacity(keys);
        for (int k = 0; k < morphCnt; ++k) {
            bool resolved = false;
            const int found = LocateKeyWithCursor(keys, morphCap, k, frameU32,
                                                  seekCache.morphs[static_cast<std::size_t>(k)],
                                                  resolved);
            if (!resolved) {
                // chain exhausted: copy the final value (0x4B49AA)
                vals[k].value = keys[found].value;
                result = k + 1;
                continue;
            }
            const mdl::MorphKey& rec = keys[found];
            float v;
            if (rec.frame == frameU32) {
                v = rec.value;
            } else {
                const mdl::MorphKey& prev = keys[rec.previous];
                const float tF = (float)((double)(frameU32 - prev.frame) /
                                         (double)(std::uint32_t)(
                                             rec.frame - prev.frame));
                const float delta =
                    rec.value - prev.value;
                v = (float)((double)tF * (double)delta +
                            (double)prev.value);
            }
            vals[k].value = v;
            result = k + 1;
        }
    }

    // ==== section 3: bone tracks (0x4B4A42) ===============================
    const int boneCnt = static_cast<int>(mdl::Mdl(m)->boneCount);
    if (boneCnt > 0) {
        mdl::BoneKey* const keys = mdl::BoneKeys(m);
        mikumikustudio::mdl::BoneRecord* const bones = mdl::Bones(m);
        if (seekCache.boneKeys != keys || seekCache.boneCount != boneCnt) {
            seekCache.boneKeys = keys;
            seekCache.boneCount = boneCnt;
            seekCache.bones.assign(static_cast<std::size_t>(boneCnt), CachedTrackCursor{});
        }
        const std::size_t boneCap = mdl::BoneKeyCapacity(keys);
        for (int b = 0; b < boneCnt; ++b) {
            mikumikustudio::mdl::BoneRecord* const bone = &bones[b];
            // type gate (0x4B4A5F): signed setle <= 6 or == 8
            const std::int8_t btype = static_cast<std::int8_t>(bone->type);
            if (!(btype <= static_cast<std::int8_t>(mdl::BoneType::Effector) ||
                  bone->type == mdl::BoneType::FixedAxis))
                continue;

            bool resolved = false;
            const int found = LocateKeyWithCursor(keys, boneCap, b, frameU32,
                                                  seekCache.bones[static_cast<std::size_t>(b)],
                                                  resolved);
            if (!resolved) {
                    // terminal key (0x4B4C8E): copy verbatim
                    const mdl::BoneKey& rec = keys[found];
                    for (int c = 0; c < 4; ++c)
                        bone->rotQuat[c] = rec.rotation[c];
                    for (int c = 0; c < 3; ++c)
                        bone->trans[c] = rec.position[c];
                    kfa::ApplyBoneSeekPhysics(m, b, *bone,
                        kfa::PlanBoneSeekPhysics(*bone, rec, nullptr, false, physicsMode));
                    const int selIdx = bone->slotIndex;
                    if (selIdx >= 0) {
                        const mdl::BoneOrderEntry& window =
                            mdl::BoneOrder(m)[selIdx];
                        const std::uint32_t selStart = window.windowStart;
                        if (rec.frame < selStart && selStart <= frameU32) {
                            // Terminal zero-fill (0x4B4D79..0x4B4DCB): the
                            // original stores six flat zeros for trans[0..2]
                            // then rotQuat[0..2] (0x4A3AB3 fldz, six fst), and
                            // ends with 1.0f in rotQuat[3].  The port reached
                            // those six slots through bone->trans[0..5], which
                            // subscripts the float[3] trans past its end even
                            // though the bytes happen to land on rotQuat; the
                            // two three-element loops below store the same six
                            // floats through their own arrays, and the w
                            // component keeps the fld1 store.
                            // Defect MB-25.
                            for (int c = 0; c < 3; ++c)
                                bone->trans[c] = 0.0f;
                            for (int c = 0; c < 3; ++c)
                                bone->rotQuat[c] = 0.0f;
                            bone->rotQuat[3] = 1.0f;
                        }
                    }
                    result = b + 1;
                    continue;
            }

            const mdl::BoneKey& rec = keys[found];
            const std::uint32_t curFrame = rec.frame;

            if (curFrame == frameU32) {
                // exact hit (0x4B4AD8): copy verbatim
                CopyBoneKeyVerbatim(bone, rec);
                const int nextIdx = static_cast<int>(rec.next);
                const auto* next = physicsMode == 3 && bone->hasRigidBody && nextIdx > 0 ? &keys[nextIdx] : nullptr;
                const auto physics = kfa::PlanBoneSeekPhysics(*bone, rec, next, true, physicsMode);
                kfa::ApplyBoneSeekPhysics(m, b, *bone, physics);
                if (physics.useWorkingPose) MirrorBackupsToCurrent(bone);
                result = b + 1;
                continue;
            }

            // between keys: previous-key blend inputs (0x4B4E8F)
            const int prevIdx = static_cast<int>(rec.previous);
            const mdl::BoneKey& prevRec = keys[prevIdx];
            std::uint32_t prevFrame = prevRec.frame;
            float ppos[3] = {prevRec.position[0], prevRec.position[1],
                             prevRec.position[2]};
            float pq[4] = {prevRec.rotation[0], prevRec.rotation[1],
                           prevRec.rotation[2], prevRec.rotation[3]};

            const auto physics = kfa::PlanBoneSeekPhysics(*bone, prevRec, &rec, false, physicsMode);
            kfa::ApplyBoneSeekPhysics(m, b, *bone, physics);
            if (physics.useWorkingPose) {
                std::memcpy(pq, bone->ikWorkingQuat, sizeof(pq));
                std::memcpy(ppos, bone->ikWorkingPos, sizeof(ppos));
                prevFrame = physics.startFrame;
            }

            // selector window (0x4B5190): the snap reference is carried by
            // the short-circuit - selStart when the start-window test fails,
            // selEnd when both conditions evaluate (disasm 0x4B51AC jnb)
            bool doSnap = false;
            std::uint32_t snapRef = 0;
            const int selIdx = bone->slotIndex;
            if (selIdx >= 0) {
                const mdl::BoneOrderEntry& window =
                    mdl::BoneOrder(m)[selIdx];
                const std::uint32_t selStart = window.windowStart;
                const std::uint32_t selEnd = window.windowEnd;
                if (selStart < curFrame && prevFrame < selStart) {
                    doSnap = true;
                    snapRef = selStart;
                } else if (!(curFrame < selEnd || prevFrame >= selEnd)) {
                    doSnap = true;
                    snapRef = selEnd;
                }
            }
            if (doSnap) {
                if (frameU32 >= snapRef)
                    CopyBoneKeyVerbatim(bone, rec);  // 0x4B51FC
                else
                    WriteBonePrevVerbatim(bone, pq, ppos);  // 0x4B51BA
                result = b + 1;
                continue;
            }

            // full interpolation (0x4B5284): eased rotation fraction drives
            // the slerp, raw fraction eases each position axis
            const float cq[4] = {rec.rotation[0], rec.rotation[1],
                                 rec.rotation[2], rec.rotation[3]};
            // x64 0x7FF7CB4ED26E..A3: sub + cvtsi2ss x2 + divss - the raw
            // fraction divides in SINGLE precision.
            const float tF =
                static_cast<float>(frameU32 - prevFrame) /
                static_cast<float>(static_cast<int>(curFrame) -
                                   static_cast<int>(prevFrame));
            const float eRot = BoneEase(m, 3, found, tF);

#if defined(_M_IX86)
            // x86 0x4B53F7: CRT double acos/sin on float-rounded
            // intermediates; weights divide (sin/s).
            const double dotD = (double)pq[0] * cq[0] +
                                (double)pq[1] * cq[1] +
                                (double)pq[2] * cq[2] +
                                (double)pq[3] * cq[3];
            const float dot = (float)dotD;
            if (static_cast<float>(1.0 - (double)dot * (double)dot) ==
                0.0f) {
                // parallel quaternions: previous key verbatim (0x4B534A)
                for (int c = 0; c < 4; ++c) bone->rotQuat[c] = pq[c];
            } else {
                float dc = dot;
                if (dc > 1.0f)
                    dc = kQuatClamp;
                else if (dc < -1.0f)
                    dc = -kQuatClamp;
                const float th = (float)std::acos((double)dc);
                if ((double)th > PiHalfBits() && (double)dc < 0.0) {
                    // long way around (0x4B53F7)
                    const float th2 = (float)std::acos(-(double)dc);
                    const float s = (float)std::sin((double)th2);
                    const float a0 =
                        (float)((1.0 - (double)eRot) * (double)th2);
                    const float sin0 =
                        (float)std::sin((double)a0);
                    const float w0 =
                        (float)((double)sin0 / (double)s);
                    const float aEnd = (float)((double)eRot * (double)th2);
                    const float sin1 =
                        (float)std::sin((double)aEnd);
                    const float w1 =
                        (float)((double)sin1 / (double)s);
                    for (int c = 0; c < 4; ++c)
                        bone->rotQuat[c] =
                            (float)((double)pq[c] * (double)w0 -
                                    (double)w1 * (double)cq[c]);
                } else {
                    const float s = (float)std::sin((double)th);
                    const float a0 =
                        (float)((1.0 - (double)eRot) * (double)th);
                    const float sin0 =
                        (float)std::sin((double)a0);
                    const float w0 =
                        (float)((double)sin0 / (double)s);
                    const float aEnd = (float)((double)eRot * (double)th);
                    const float sin1 =
                        (float)std::sin((double)aEnd);
                    const float w1 =
                        (float)((double)sin1 / (double)s);
                    for (int c = 0; c < 4; ++c)
                        bone->rotQuat[c] =
                            (float)((double)pq[c] * (double)w0 +
                                    (double)w1 * (double)cq[c]);
                }
            }
#else
            // x64 sub_7FF7CB4EBD90 @ 0x7FF7CB4ED2C4..0x7FF7CB4ED576: SSE
            // single precision - float dot accumulation, acosf/sinf, float
            // angle products.  UNLIKE the advance path, the weights here
            // DIVIDE (divss sin/s at 0x7FF7CB4ED413/0x7FF7CB4ED429), not
            // the reciprocal-multiply the advance copy uses.  The pi/2
            // gate compares against dword_7FF7CB552C1C = 0x3FC90FD8 (the
            // float-exact image of the truncated-double constant).
            const float dot = pq[0] * cq[0] + pq[1] * cq[1] +
                              pq[2] * cq[2] + pq[3] * cq[3];
            if (1.0f - dot * dot == 0.0f) {
                // parallel quaternions: previous key verbatim (0x4B534A)
                for (int c = 0; c < 4; ++c) bone->rotQuat[c] = pq[c];
            } else {
                float dc = dot;
                if (dc > 1.0f)
                    dc = kQuatClamp;
                else if (dc < -1.0f)
                    dc = -kQuatClamp;
                const float th = std::acos(dc);
                if (th > 1.570796012878418f && dc < 0.0f) {
                    // long way around (0x4B53F7)
                    const float th2 = std::acos(-dc);
                    const float s = std::sin(th2);
                    const float w0 = std::sin((1.0f - eRot) * th2) / s;
                    const float w1 = std::sin(eRot * th2) / s;
                    for (int c = 0; c < 4; ++c)
                        bone->rotQuat[c] = pq[c] * w0 - w1 * cq[c];
                } else {
                    const float s = std::sin(th);
                    const float w0 = std::sin((1.0f - eRot) * th) / s;
                    const float w1 = std::sin(eRot * th) / s;
                    for (int c = 0; c < 4; ++c)
                        bone->rotQuat[c] = pq[c] * w0 + w1 * cq[c];
                }
            }
#endif

            // position easing (0x4B55E1) - same type gate again (always
            // true here because of the bone-level gate, kept for fidelity)
            if (btype <= static_cast<std::int8_t>(mdl::BoneType::Effector) ||
                bone->type == mdl::BoneType::FixedAxis) {
                for (int axis = 0; axis < 3; ++axis) {
                    const float delta = rec.position[axis] - ppos[axis];
                    if (delta == 0.0f) {
                        bone->trans[axis] = ppos[axis];
                    } else {
                        const float e = BoneEase(m, axis, found, tF);
                        bone->trans[axis] =
                            (float)((double)e * (double)delta +
                                    (double)ppos[axis]);
                    }
                }
            }
            result = b + 1;
        }
    }
    bone_scale::Evaluate(model, frameArg);
    morph_curve::Evaluate(model, static_cast<double>(frameArg));
#if !MMD_ORIGINAL_PROFILE
    bone_curve::Evaluate(model, static_cast<double>(frameArg));
#endif
    return result;
}

// ---------------------------------------------------------------------------
// VA 0x004220C0 - was Sub4220C0.  SeekSelectedModelToCurrentFrame(app):
// seek the selected model to the current frame and set the re-eval byte.
// Model slot = app+0x780[byte 0x910], frame = app+0x980, third arg
// app+0xA0CC4 (same convention as the 30 other SeekModelFrame call
// sites), then byte 0x9ED95 = 1.
// ---------------------------------------------------------------------------
void SeekSelectedModelToCurrentFrame(MMDApp* app) {
    unsigned char* model = app->SelectedModel();
    SeekModelFrame(model, app->state.currentFrame,
              app->PlaybackPhysicsMode());                         // 0x4220DF
    app->RecordedFrameCountByte1() = 1;                                        // 0x4220E4
}

}  // namespace mikumikustudio
