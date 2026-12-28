#pragma once

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/affine_skinning.hpp"
#include "mikumikustudio/pmx21.hpp"
#include "../plugins/timeline_selection_signal.hpp"
#include <algorithm>
#include <cstring>
#include <type_traits>
#include <vector>

namespace mikumikustudio::playback_timing {

// Restore the start pose before restarting loop audio and presentation.
void RestartLoop(MMDApp& app, int firstFrame);

// Rolling, completed fixed-step samples. Display evaluation never becomes the
// starting state of the next simulation tick, and never changes Bullet bodies.
class PhysicsSamples {
    enum class RestoreKind { Solver, Endpoint, Blend };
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
        const mdl::MorphRecord* morphTable = nullptr;
        const mdl::BoneMorphOffsetRecord* boneMorphTable = nullptr;
        const mdl::IkChain* ikTable = nullptr;
        const void* boneOrderTable = nullptr;
        unsigned boneOrderCount = 0;
        std::vector<BoneSnapshot> bones;
        std::vector<std::size_t> dynamicBoneIndices;
        mutable std::vector<MatrixParts> matrixParts;
        std::vector<mdl::MorphRecord> morphs;
        std::vector<mdl::BoneMorphOffsetRecord> boneMorphs;
        std::vector<mdl::IkChain> ik;
        std::vector<mdl::BoneOrderEntry> selectors;
        std::vector<unsigned> boneCursors, morphCursors;
        std::vector<unsigned char> boneActive, morphActive;
        unsigned displayCursor = 0;
        unsigned char displayActive = 0, visible = 0;
#if !MMD_ORIGINAL_PROFILE
        std::shared_ptr<pmx21::SoftPose> cloth;
        mutable std::shared_ptr<pmx21::SoftPose> blendedCloth;
        const unsigned char* Raw() const noexcept { return reinterpret_cast<const unsigned char*>(model); }
        bool ClothMatches() const noexcept {
            return pmx21::SoftTopologyGeneration(Raw()) == (cloth ? cloth->topology : 0);
        }
#endif

        void CaptureFrom(int index, mdl::ModelRecord& m) {
            slot = index; model = &m; boneTable = m.boneTable; boneKeys = m.boneKeys;
#if !MMD_ORIGINAL_PROFILE
            pmx21::CaptureSoftPose(Raw(), cloth);
            if (!cloth) blendedCloth.reset();
#endif
            morphTable = m.morphs; boneMorphTable = m.boneMorphTable; ikTable = m.ikChains;
            boneOrderTable = m.boneOrderTable; boneOrderCount = m.boneOrderCount;
            Capture(selectors, static_cast<const mdl::BoneOrderEntry*>(boneOrderTable), boneOrderCount);
            bones.resize(m.boneTable ? m.boneCount : 0u);
            dynamicBoneIndices.clear();
            for (std::size_t i = 0; i < bones.size(); ++i) {
                bones[i].CaptureFrom(m.boneTable[i]);
                if (bones[i].hasRigidBody) dynamicBoneIndices.push_back(i);
            }
            matrixParts.clear();
            Capture(morphs, m.morphs, m.morphCount);
            Capture(boneMorphs, m.boneMorphTable, (std::max)(0, m.boneMorphCount));
            Capture(ik, m.ikChains, m.ikChainCount);
            Capture(boneCursors, m.boneKeyCursors, m.boneCount);
            Capture(morphCursors, m.morphKeyCursors, m.morphCount);
            Capture(boneActive, m.boneTrackActive, m.boneCount);
            Capture(morphActive, m.morphTrackActive, m.morphCount);
            displayCursor = m.displayKeyCursor; displayActive = m.displayTrackActive;
            visible = m.loadComplete;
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
#if !MMD_ORIGINAL_PROFILE
            if (m != model || !ClothMatches()) return false;
#endif
            return m == model && m && m->boneTable == boneTable && m->boneKeys == boneKeys &&
                m->boneCount == bones.size() && m->morphs == morphTable && m->morphCount == morphs.size() &&
                m->boneMorphTable == boneMorphTable && m->boneMorphCount >= 0 &&
                static_cast<unsigned>(m->boneMorphCount) == boneMorphs.size() && m->ikChains == ikTable &&
                m->ikChainCount == ik.size() && m->boneOrderTable == boneOrderTable &&
                m->boneOrderCount == boneOrderCount &&
                (selectors.empty() || std::equal(selectors.begin(), selectors.end(),
                    static_cast<const mdl::BoneOrderEntry*>(boneOrderTable),
                    [](const auto& a, const auto& b) { return a.boneIndex == b.boneIndex; }));
        }
        bool ChangesPlaybackTracks() const noexcept {
            const auto differs = [](const auto& stored, const auto* live) {
                return live && !stored.empty() &&
                    std::memcmp(stored.data(), live, stored.size() * sizeof(*live)) != 0;
            };
            return model->displayKeyCursor != displayCursor || model->displayTrackActive != displayActive ||
                differs(boneCursors, model->boneKeyCursors) || differs(morphCursors, model->morphKeyCursors) ||
                differs(boneActive, model->boneTrackActive) || differs(morphActive, model->morphTrackActive);
        }
        void RestoreTo(RestoreKind kind) const {
#if !MMD_ORIGINAL_PROFILE
            if (cloth) {
                if (kind == RestoreKind::Solver) pmx21::SetSoftDisplay(Raw(), {});
                else pmx21::SetSoftDisplay(Raw(), kind == RestoreKind::Blend ? blendedCloth : cloth);
            }
#endif
            auto& m = *model;
            if (m.boneTable) {
                for (std::size_t i = 0; i < bones.size(); ++i) bones[i].RestoreTo(m.boneTable[i]);
            }
            // RefreshIkSelectors also changes the link and its active window.
            // The display track can go inactive before the next solver step.
            Restore(selectors, static_cast<mdl::BoneOrderEntry*>(m.boneOrderTable));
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
        bool Matches(MMDApp& app) const {
            unsigned count = 0;
            for (int slot = 0; slot < kModelSlotCount; ++slot) if (app.ModelSlot(slot)) ++count;
            if (count != models.size()) return false;
            for (const auto& model : models) if (!model.Matches(app)) return false;
            return true;
        }
        void RestoreTo(MMDApp& app, RestoreKind kind = RestoreKind::Endpoint) const {
#if !MMD_ORIGINAL_PROFILE
            // Restoring an endpoint can bypass the track walker entirely.
            // Only compare while a worker consumes timeline snapshots.
            const bool changed = plugins::TrackingTimelineSnapshots(&app) &&
                std::any_of(models.begin(), models.end(),
                            [](const auto& model) { return model.ChangesPlaybackTracks(); });
#endif
            for (const auto& model : models) model.RestoreTo(kind);
#if !MMD_ORIGINAL_PROFILE
            if (changed) plugins::InvalidateTimelineSnapshot(&app);
#endif
        }
    } lower_, upper_;
    enum class LastDisplayKind : std::uint8_t { None, Upper, Lower, Blended, PreviousBlend, Materialized };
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
    bool ApplyBlendedToApp(MMDApp& app, float alpha, int mode) const {
        for (std::size_t m = 0; m < lower_.models.size(); ++m) {
            const auto& a = lower_.models[m]; const auto& b = upper_.models[m];
#if !MMD_ORIGINAL_PROFILE
            if (a.cloth && (!b.cloth || !pmx21::PrepareSoftBlend(*a.cloth, *b.cloth, a.blendedCloth)))
                return false;
#endif
            for (const std::size_t i : a.dynamicBoneIndices) {
                const auto& from = a.bones[i]; const auto& to = b.bones[i];
                if (mode != 1 && (from.physicsDisabled || to.physicsDisabled)) continue;
                if (!a.PartsForBone(i) || !b.PartsForBone(i)) return false;
            }
        }
#if !MMD_ORIGINAL_PROFILE
        // Another model can reject the candidate. Keep the last published
        // buffer intact until all decompositions and cloth mappings passed.
        for (std::size_t m = 0; m < lower_.models.size(); ++m) {
            const auto& a = lower_.models[m];
            if (a.cloth) pmx21::BlendSoftPose(*a.cloth, *upper_.models[m].cloth, alpha, *a.blendedCloth);
        }
#endif
        lower_.RestoreTo(app, RestoreKind::Blend);
        for (std::size_t m = 0; m < lower_.models.size(); ++m) {
            const auto& a = lower_.models[m]; const auto& b = upper_.models[m];
            for (const std::size_t i : a.dynamicBoneIndices) {
                const auto& from = a.bones[i]; const auto& to = b.bones[i];
                if (mode != 1 && (from.physicsDisabled || to.physicsDisabled)) continue;
                auto& bone = a.model->boneTable[i];
                for (int c = 0; c < 3; ++c)
                    bone.ikBackup[c] = from.ikBackup[c] * (1 - alpha) + to.ikBackup[c] * alpha;
                affine::BlendSdefQuaternions(bone.ikBackup + 3, from.ikBackup + 3, to.ikBackup + 3, alpha);
                if (!BlendMatrix(bone.matExtra, a, b, i, alpha)) return false;
            }
        }
        return true;
    }
    // The left endpoint already belongs to lastDisplayed_. Blend in place
    // before the right endpoint is recycled for another solver step.
    void MaterializeBlend(const Sample& right) const {
        lastDisplayed_.time = lastDisplayTime_;
        const float alpha = lastDisplayAlpha_;
        const int mode = lastDisplayMode_;
        for (std::size_t m = 0; m < lastDisplayed_.models.size(); ++m) {
            auto& a = lastDisplayed_.models[m];
            const auto& b = right.models[m];
#if !MMD_ORIGINAL_PROFILE
            // Retain the accepted display data when recycling either endpoint.
            // No extra interpolation or node copy is needed on a catch-up miss.
            if (a.cloth) a.cloth.swap(a.blendedCloth);
#endif
            for (const std::size_t i : a.dynamicBoneIndices) {
                auto& from = a.bones[i];
                const auto& to = b.bones[i];
                if (mode != 1 && (from.physicsDisabled || to.physicsDisabled)) continue;
                float matrix[16], quaternion[4];
                if (!BlendMatrix(matrix, a, b, i, alpha)) continue;
                affine::BlendSdefQuaternions(quaternion, from.ikBackup + 3, to.ikBackup + 3, alpha);
                for (int c = 0; c < 3; ++c)
                    from.ikBackup[c] = from.ikBackup[c] * (1 - alpha) + to.ikBackup[c] * alpha;
                std::memcpy(from.ikBackup + 3, quaternion, sizeof(quaternion));
                std::memcpy(from.matExtra, matrix, sizeof(matrix));
            }
        }
        lastDisplayKind_ = LastDisplayKind::Materialized;
    }
    // A checkpoint discards the old bracket. Keep the displayed endpoint
    // by exchanging buffers, including the track cursors and link selectors.
    void RetireBracket(bool replaceUpper) {
        if (lastDisplayKind_ == LastDisplayKind::PreviousBlend) {
            MaterializeBlend(lower_);
        } else if (lastDisplayKind_ == LastDisplayKind::Blended) {
            std::swap(lastDisplayed_, lower_);
            MaterializeBlend(upper_);
        } else if (lastDisplayKind_ == LastDisplayKind::Lower) {
            std::swap(lastDisplayed_, lower_);
            lastDisplayKind_ = LastDisplayKind::Materialized;
        } else if (lastDisplayKind_ == LastDisplayKind::Upper && replaceUpper) {
            std::swap(lastDisplayed_, upper_);
            lastDisplayKind_ = LastDisplayKind::Materialized;
        }
        hasLower_ = false;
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
            ((lastDisplayKind_ != LastDisplayKind::Materialized && lastDisplayKind_ != LastDisplayKind::PreviousBlend) ||
             lastDisplayed_.Matches(app));
    }
    // Keep a checkpoint when catch-up yields, without retaining a distant
    // sample that would interpolate across several fixed ticks.
    void Checkpoint(MMDApp& app, double time) {
        if (time != upper_.time) CaptureCheckpoint(app, time);
    }
    // After executing a step the pose may have changed even if two
    // adjacent times round to the same double at a distant origin.
    void CaptureCheckpoint(MMDApp& app, double time) {
        RetireBracket(true);
        upper_.CaptureFrom(app, time);
    }
    // The solver pose is already stored, either by Checkpoint or by the
    // previous pass. A debt-only pass can still have a blended live model.
    // Advance only the endpoint time and invalidate the old bracket.
    void SkipTo(double time) {
        RetireBracket(false);
        upper_.time = time;
    }
    bool RestoreSimulation(MMDApp& app) const {
        if (!upper_.Matches(app)) return false;
        upper_.RestoreTo(app, RestoreKind::Solver);
        return true;
    }
    void Complete(MMDApp& app, double time) {
        if (lastDisplayKind_ == LastDisplayKind::Upper) {
            lastDisplayKind_ = LastDisplayKind::Lower;
        } else if (lastDisplayKind_ == LastDisplayKind::Blended) {
            // Keep both old endpoints until the next display succeeds. The
            // normal path never needs to copy or blend the previous pose again.
            std::swap(lastDisplayed_, lower_);
            lastDisplayKind_ = LastDisplayKind::PreviousBlend;
        } else if (lastDisplayKind_ == LastDisplayKind::Lower) {
            std::swap(lastDisplayed_, lower_);
            lastDisplayKind_ = LastDisplayKind::Materialized;
        } else if (lastDisplayKind_ == LastDisplayKind::PreviousBlend) {
            MaterializeBlend(lower_);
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
        if (lastDisplayKind_ == LastDisplayKind::PreviousBlend) MaterializeBlend(lower_);
        if (lastDisplayKind_ == LastDisplayKind::Upper && upper_.Matches(app)) {
            upper_.RestoreTo(app);
            return true;
        }
        if (lastDisplayKind_ == LastDisplayKind::Lower && hasLower_ && lower_.Matches(app)) {
            lower_.RestoreTo(app);
            return true;
        }
        if (lastDisplayKind_ == LastDisplayKind::Blended && hasLower_ &&
            lower_.Matches(app) && upper_.Matches(app) &&
            ApplyBlendedToApp(app, lastDisplayAlpha_, lastDisplayMode_)) {
            return true;
        }
        if (lastDisplayKind_ == LastDisplayKind::Materialized && lastDisplayed_.Matches(app)) {
            lastDisplayed_.RestoreTo(app);
            return true;
        }
        // A newly captured endpoint may fit a replacement table even
        // though the last displayed pose no longer does. Never publish it.
        return false;
    }
    bool Apply(MMDApp& app, double time, float exactFraction = -1.f) const {
        if (!Covers(time) || !Matches(app, rate_)) return false;
        if (!hasLower_ || (exactFraction < 0 && time >= upper_.time)) {
            upper_.RestoreTo(app);
            lastDisplayKind_ = LastDisplayKind::Upper;
            return true;
        }
        const int mode = app.NativePhysicsMode();
        const float alpha = exactFraction >= 0 ? exactFraction :
            float(std::clamp((time - lower_.time) / (upper_.time - lower_.time), 0.0, 1.0));
        if (!ApplyBlendedToApp(app, alpha, mode)) return false;
        lastDisplayKind_ = LastDisplayKind::Blended;
        lastDisplayTime_ = time;
        lastDisplayAlpha_ = alpha;
        lastDisplayMode_ = mode;
        return true;
    }
};
}
