#pragma once

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/affine_skinning.hpp"
#include <algorithm>
#include <cstring>
#include <type_traits>
#include <vector>

namespace mikumikustudio::playback_timing {

// Rolling, completed fixed-step samples. Display evaluation never becomes the
// starting state of the next simulation tick, and never changes Bullet bodies.
class PhysicsSamples {
    template<class T> static void Capture(std::vector<T>& out, const T* data, unsigned count) {
        if (data && count) {
            out.resize(count);
            if constexpr (std::is_trivially_copyable_v<T>)
                std::memcpy(out.data(), data, std::size_t(count) * sizeof(T));
            else
                std::copy_n(data, count, out.data());
        } else {
            out.clear();
        }
    }
    template<class T> static void Restore(const std::vector<T>& data, T* out) {
        if (out && !data.empty()) {
            if constexpr (std::is_trivially_copyable_v<T>)
                std::memcpy(out, data.data(), data.size() * sizeof(T));
            else
                std::copy(data.begin(), data.end(), out);
        }
    }
    struct MatrixParts {
        float rotation[4], stretch[9];
        bool ready = false;
        bool rigid = false;
    };
    struct BoneSnapshot {
        float matInit[16];
        float matLocal[16];
        float matWorld[16];
        float matExtra[16];
        float trans[3];
        float rotQuat[4];
        float rotQuat2[4];
        float physicsOffset[3];
        float physicsQuat[4];
        float ikBackup[7];
        float ikWorkingPos[3];
        float ikWorkingQuat[4];
        unsigned char hasRigidBody;
        unsigned char physicsDisabled;
        void CaptureFrom(const mdl::BoneRecord& b) noexcept {
            std::memcpy(matInit, b.matInit, sizeof(matInit) * 4);
            std::memcpy(trans, b.trans, sizeof(trans) + sizeof(rotQuat) + sizeof(rotQuat2) +
                sizeof(physicsOffset) + sizeof(physicsQuat) + sizeof(ikBackup));
            std::memcpy(ikWorkingPos, b.ikWorkingPos, sizeof(ikWorkingPos) + sizeof(ikWorkingQuat));
            hasRigidBody = b.hasRigidBody;
            physicsDisabled = b.physicsDisabled;
        }
        void RestoreTo(mdl::BoneRecord& b) const noexcept {
            std::memcpy(b.matInit, matInit, sizeof(matInit) * 4);
            std::memcpy(b.trans, trans, sizeof(trans) + sizeof(rotQuat) + sizeof(rotQuat2) +
                sizeof(physicsOffset) + sizeof(physicsQuat) + sizeof(ikBackup));
            std::memcpy(b.ikWorkingPos, ikWorkingPos, sizeof(ikWorkingPos) + sizeof(ikWorkingQuat));
            b.hasRigidBody = hasRigidBody;
            b.physicsDisabled = physicsDisabled;
        }
    };
    struct ModelSample {
        int slot = 0;
        mdl::ModelRecord* model = nullptr;
        mdl::BoneRecord* boneTable = nullptr;
        mdl::BoneKey* boneKeys = nullptr;
        const void* boneOrderTable = nullptr;
        unsigned boneOrderCount = 0;
        std::vector<BoneSnapshot> bones;
        mutable std::vector<MatrixParts> matrixParts;
        std::vector<mdl::MorphRecord> morphs;
        std::vector<mdl::BoneMorphOffsetRecord> boneMorphs;
        std::vector<mdl::IkChain> ik;
        std::vector<unsigned> boneCursors, morphCursors;
        std::vector<unsigned char> boneActive, morphActive;
        unsigned displayCursor = 0;
        unsigned char displayActive = 0, visible = 0;

        void CaptureFrom(int index, mdl::ModelRecord& m) {
            slot = index; model = &m; boneTable = m.boneTable; boneKeys = m.boneKeys;
            boneOrderTable = m.boneOrderTable; boneOrderCount = m.boneOrderCount;
            bones.resize(m.boneTable ? m.boneCount : 0u);
            for (std::size_t i = 0; i < bones.size(); ++i) bones[i].CaptureFrom(m.boneTable[i]);
            matrixParts.clear();
            Capture(morphs, m.morphs, m.morphCount);
            Capture(boneMorphs, m.boneMorphTable, m.boneMorphCount);
            Capture(ik, m.ikChains, m.ikChainCount);
            Capture(boneCursors, m.boneKeyCursors, m.boneCount);
            Capture(morphCursors, m.morphKeyCursors, m.morphCount);
            Capture(boneActive, m.boneTrackActive, m.boneCount);
            Capture(morphActive, m.morphTrackActive, m.morphCount);
            displayCursor = m.displayKeyCursor; displayActive = m.displayTrackActive;
            visible = m.loadComplete;
        }
        void CopyFrom(const ModelSample& src) {
            slot = src.slot; model = src.model; boneTable = src.boneTable; boneKeys = src.boneKeys;
            boneOrderTable = src.boneOrderTable; boneOrderCount = src.boneOrderCount;
            Capture(bones, src.bones.data(), static_cast<unsigned>(src.bones.size()));
            matrixParts.clear();
            Capture(morphs, src.morphs.data(), static_cast<unsigned>(src.morphs.size()));
            Capture(boneMorphs, src.boneMorphs.data(), static_cast<unsigned>(src.boneMorphs.size()));
            Capture(ik, src.ik.data(), static_cast<unsigned>(src.ik.size()));
            Capture(boneCursors, src.boneCursors.data(), static_cast<unsigned>(src.boneCursors.size()));
            Capture(morphCursors, src.morphCursors.data(), static_cast<unsigned>(src.morphCursors.size()));
            Capture(boneActive, src.boneActive.data(), static_cast<unsigned>(src.boneActive.size()));
            Capture(morphActive, src.morphActive.data(), static_cast<unsigned>(src.morphActive.size()));
            displayCursor = src.displayCursor; displayActive = src.displayActive; visible = src.visible;
        }
        const MatrixParts* PartsForBone(std::size_t index) const {
            // Exact endpoint frames and bones driven only by animation need no decomposition.
            if (matrixParts.empty()) matrixParts.resize(bones.size());
            auto& parts = matrixParts[index];
            if (!parts.ready) {
                const float* matrix = bones[index].matExtra;
                float linear[9] = {
                    matrix[0], matrix[1], matrix[2],
                    matrix[4], matrix[5], matrix[6],
                    matrix[8], matrix[9], matrix[10],
                };
                // Most MMD dynamic bones are unscaled rigid rotations; avoid
                // iterative PolarDecompose when the 3x3 linear block is orthonormal.
                if (affine::LinearIsRotation(linear) && affine::Mat3Det(linear) > 0.0f) {
                    affine::Mat3Identity(parts.stretch);
                    affine::QuaternionFromRotationMatrix(linear, parts.rotation);
                    parts.rigid = true;
                    parts.ready = true;
                } else {
                    parts.rigid = false;
                    parts.ready = affine::PolarDecompose(linear, parts.stretch, parts.rotation);
                }
            }
            return parts.ready ? &parts : nullptr;
        }
        bool Matches(MMDApp& app) const {
            const auto* m = mdl::Mdl(app.ModelSlot(slot));
            return m == model && m && m->boneTable == boneTable && m->boneKeys == boneKeys &&
                m->boneCount == bones.size() && m->morphCount == morphs.size() &&
                m->ikChainCount == ik.size() && m->boneOrderTable == boneOrderTable &&
                m->boneOrderCount == boneOrderCount;
        }
        void RestoreTo() const {
            auto& m = *model;
            if (m.boneTable) {
                for (std::size_t i = 0; i < bones.size(); ++i) bones[i].RestoreTo(m.boneTable[i]);
            }
            Restore(morphs, m.morphs);
            Restore(boneMorphs, m.boneMorphTable); Restore(ik, m.ikChains);
            Restore(boneCursors, m.boneKeyCursors); Restore(morphCursors, m.morphKeyCursors);
            Restore(boneActive, m.boneTrackActive); Restore(morphActive, m.morphTrackActive);
            m.displayKeyCursor = displayCursor; m.displayTrackActive = displayActive; m.loadComplete = visible;
        }
    };
    struct Sample {
        double time = 0;
        std::vector<ModelSample> models;
        void CaptureFrom(MMDApp& app, double seconds) {
            time = seconds;
            std::size_t index = 0;
            for (int slot = 0; slot < kModelSlotCount; ++slot) if (auto* raw = app.ModelSlot(slot)) {
                if (index == models.size()) models.emplace_back();
                models[index++].CaptureFrom(slot, *mdl::Mdl(raw));
            }
            models.resize(index);
        }
        void CopyFrom(const Sample& src) {
            time = src.time;
            models.resize(src.models.size());
            for (std::size_t i = 0; i < src.models.size(); ++i) models[i].CopyFrom(src.models[i]);
        }
        bool Matches(MMDApp& app) const {
            unsigned count = 0;
            for (int slot = 0; slot < kModelSlotCount; ++slot) if (app.ModelSlot(slot)) ++count;
            if (count != models.size()) return false;
            for (const auto& model : models) if (!model.Matches(app)) return false;
            return true;
        }
        void RestoreTo() const { for (const auto& model : models) model.RestoreTo(); }
    } lower_, upper_;
    enum class LastDisplayKind : std::uint8_t { None, Upper, Lower, Blended, Materialized };
    mutable Sample lastDisplayed_;
    double rate_ = 0;
    bool hasLower_ = false;
    mutable LastDisplayKind lastDisplayKind_ = LastDisplayKind::None;
    mutable double lastDisplayTime_ = 0;
    mutable float lastDisplayAlpha_ = 0;
    mutable int lastDisplayMode_ = 0;

    static bool BlendMatrix(float out[16], const ModelSample& from, const ModelSample& to,
                            std::size_t index, float alpha) {
        const auto* left = from.PartsForBone(index);
        if (!left) return false;
        const auto* right = to.PartsForBone(index);
        if (!right) return false;
        const float* a = from.bones[index].matExtra;
        const float* b = to.bones[index].matExtra;
        float q[4], rotation[9];
        affine::BlendSdefQuaternions(q, left->rotation, right->rotation, alpha);
        affine::RotationMatrixFromQuaternion(q, rotation);
        std::memcpy(out, a, sizeof(float) * 16);
        if (left->rigid && right->rigid) {
            for (int r = 0; r < 3; ++r) {
                out[r * 4 + 0] = rotation[r * 3 + 0];
                out[r * 4 + 1] = rotation[r * 3 + 1];
                out[r * 4 + 2] = rotation[r * 3 + 2];
            }
        } else {
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) {
                out[r * 4 + c] = 0;
                for (int k = 0; k < 3; ++k)
                    out[r * 4 + c] += (left->stretch[r * 3 + k] * (1 - alpha) +
                        right->stretch[r * 3 + k] * alpha) * rotation[k * 3 + c];
            }
        }
        for (int c = 0; c < 3; ++c) out[12 + c] = a[12 + c] * (1 - alpha) + b[12 + c] * alpha;
        return true;
    }
    bool ApplyBlendedToApp(float alpha, int mode) const {
        for (std::size_t m = 0; m < lower_.models.size(); ++m) {
            const auto& a = lower_.models[m]; const auto& b = upper_.models[m];
            for (std::size_t i = 0; i < a.bones.size(); ++i) {
                const auto& from = a.bones[i]; const auto& to = b.bones[i];
                if (!from.hasRigidBody || (mode != 1 && (from.physicsDisabled || to.physicsDisabled))) continue;
                if (!a.PartsForBone(i) || !b.PartsForBone(i)) return false;
            }
        }
        lower_.RestoreTo();
        for (std::size_t m = 0; m < lower_.models.size(); ++m) {
            const auto& a = lower_.models[m]; const auto& b = upper_.models[m];
            for (std::size_t i = 0; i < a.bones.size(); ++i) {
                const auto& from = a.bones[i]; const auto& to = b.bones[i];
                if (!from.hasRigidBody || (mode != 1 && (from.physicsDisabled || to.physicsDisabled))) continue;
                auto& bone = a.model->boneTable[i];
                for (int c = 0; c < 3; ++c)
                    bone.ikBackup[c] = from.ikBackup[c] * (1 - alpha) + to.ikBackup[c] * alpha;
                affine::BlendSdefQuaternions(bone.ikBackup + 3, from.ikBackup + 3, to.ikBackup + 3, alpha);
                if (!BlendMatrix(bone.matExtra, a, b, i, alpha)) return false;
            }
        }
        return true;
    }
    void MaterializeLastDisplayed() const {
        if (lastDisplayKind_ == LastDisplayKind::Upper) {
            lastDisplayed_.CopyFrom(upper_);
            lastDisplayKind_ = LastDisplayKind::Materialized;
        } else if (lastDisplayKind_ == LastDisplayKind::Lower) {
            lastDisplayed_.CopyFrom(lower_);
            lastDisplayKind_ = LastDisplayKind::Materialized;
        } else if (lastDisplayKind_ == LastDisplayKind::Blended) {
            lastDisplayed_.CopyFrom(lower_);
            lastDisplayed_.time = lastDisplayTime_;
            const float alpha = lastDisplayAlpha_;
            const int mode = lastDisplayMode_;
            for (std::size_t m = 0; m < lower_.models.size(); ++m) {
                const auto& a = lower_.models[m]; const auto& b = upper_.models[m];
                auto& dst = lastDisplayed_.models[m];
                for (std::size_t i = 0; i < a.bones.size(); ++i) {
                    const auto& from = a.bones[i]; const auto& to = b.bones[i];
                    if (!from.hasRigidBody || (mode != 1 && (from.physicsDisabled || to.physicsDisabled))) continue;
                    auto& bone = dst.bones[i];
                    for (int c = 0; c < 3; ++c)
                        bone.ikBackup[c] = from.ikBackup[c] * (1 - alpha) + to.ikBackup[c] * alpha;
                    affine::BlendSdefQuaternions(bone.ikBackup + 3, from.ikBackup + 3, to.ikBackup + 3, alpha);
                    BlendMatrix(bone.matExtra, a, b, i, alpha);
                }
            }
            lastDisplayKind_ = LastDisplayKind::Materialized;
        }
    }
public:
    void Initialize(MMDApp& app, double time, double rate) {
        rate_ = rate;
        upper_.CaptureFrom(app, time);
        hasLower_ = false;
        lastDisplayKind_ = LastDisplayKind::Upper;
    }
    bool Matches(MMDApp& app, double rate) const {
        return rate == rate_ && upper_.Matches(app) &&
            (!hasLower_ || lower_.Matches(app)) &&
            (lastDisplayKind_ != LastDisplayKind::Materialized || lastDisplayed_.Matches(app));
    }
    // Keep a checkpoint when catch-up yields, without retaining a distant
    // sample that would interpolate across several fixed ticks.
    void Checkpoint(MMDApp& app, double time) {
        if (time == upper_.time) return;
        MaterializeLastDisplayed();
        upper_.CaptureFrom(app, time);
        hasLower_ = false;
    }
    // Re-anchor the simulation endpoint after dropping overdue fixed steps,
    // while keeping the previous completed display sample intact for fallback.
    void RebaseSimulation(MMDApp& app, double time) {
        MaterializeLastDisplayed();
        upper_.CaptureFrom(app, time);
        hasLower_ = false;
    }
    void RestoreSimulation() const { upper_.RestoreTo(); }
    void Complete(MMDApp& app, double time) {
        if (lastDisplayKind_ == LastDisplayKind::Upper) {
            lastDisplayKind_ = LastDisplayKind::Lower;
        } else if (lastDisplayKind_ == LastDisplayKind::Lower ||
                   lastDisplayKind_ == LastDisplayKind::Blended) {
            MaterializeLastDisplayed();
        }
        std::swap(lower_, upper_); upper_.CaptureFrom(app, time);
        hasLower_ = true;
    }
    bool Covers(double time) const {
        const double epsilon = 4 * std::numeric_limits<double>::epsilon() * (std::max)(1.0, std::abs(time));
        const double start = hasLower_ ? lower_.time : upper_.time;
        return time >= start - epsilon && time <= upper_.time + epsilon;
    }
    bool HoldPreviousDisplay(MMDApp& app) const {
        if (lastDisplayKind_ == LastDisplayKind::Upper && upper_.Matches(app)) {
            upper_.RestoreTo();
            return true;
        }
        if (lastDisplayKind_ == LastDisplayKind::Lower && hasLower_ && lower_.Matches(app)) {
            lower_.RestoreTo();
            return true;
        }
        if (lastDisplayKind_ == LastDisplayKind::Blended && hasLower_ &&
            lower_.Matches(app) && upper_.Matches(app) &&
            ApplyBlendedToApp(lastDisplayAlpha_, lastDisplayMode_)) {
            return true;
        }
        if (lastDisplayKind_ == LastDisplayKind::Materialized && lastDisplayed_.Matches(app)) {
            lastDisplayed_.RestoreTo();
            return true;
        }
        if (hasLower_ && lower_.Matches(app)) {
            lower_.RestoreTo();
            return true;
        }
        if (upper_.Matches(app)) {
            upper_.RestoreTo();
            return true;
        }
        return false;
    }
    bool Apply(MMDApp& app, double time) const {
        if (!Covers(time) || !Matches(app, rate_)) return false;
        if (!hasLower_ || time >= upper_.time) {
            upper_.RestoreTo();
            lastDisplayKind_ = LastDisplayKind::Upper;
            return true;
        }
        const int mode = app.NativePhysicsMode();
        const float alpha = float(std::clamp((time - lower_.time) / (upper_.time - lower_.time), 0.0, 1.0));
        if (!ApplyBlendedToApp(alpha, mode)) return false;
        lastDisplayKind_ = LastDisplayKind::Blended;
        lastDisplayTime_ = time;
        lastDisplayAlpha_ = alpha;
        lastDisplayMode_ = mode;
        return true;
    }
};
}
