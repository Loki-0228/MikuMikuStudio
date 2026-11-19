#pragma once
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/gpu_model.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "viewport_preparation_worker.hpp"

#include <array>
#include <cstring>
#include <memory>

namespace mikumikustudio {

class ViewportBonePreparation {
public:
    struct Pose {
        std::array<std::vector<gpu::Bone>, kModelSlotCount> models;
        d3dx::FnVecQuat quaternion = nullptr;
    };

    explicit ViewportBonePreparation(ViewportPreparationWorker& worker) : worker_(worker) {}

    // Called on the UI thread before recording any commands for this frame.
    // Pending work holds only copied matrices. Keep displaying the previous
    // frame until the finished matrices still match the current edit pose.
    bool Poll(MMDApp& app, const Pose*& result) {
        result = nullptr;
        const bool completedWork = inFlight_ != nullptr;
        if (inFlight_) {
            if (!inFlight_->ready.load(std::memory_order_acquire)) return false;
            cached_ = std::move(inFlight_);
        }
        bool populated = false;
        bool matches = cached_ != nullptr;
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            const auto* model = LoadedModel(app, slot);
            populated |= model != nullptr;
            if (matches) {
                const auto& bones = cached_->models[slot];
                matches = model ? MatchesGpuBoneMatrices(model, bones) : bones.empty();
            }
        }
        if (!populated) {
            cached_.reset();
            missedPoses_ = 0;
            return true;
        }

        // Use the same D3DX routine as synchronous packing. A substituted
        // import stays on the caller thread with the other plugin hooks.
        auto& api = d3dx::Get();
        if (!api.Load()) return true;
        const auto quaternion = reinterpret_cast<d3dx::FnVecQuat>(
            GetProcAddress(api.module, "D3DXQuaternionRotationMatrix"));
        if (!quaternion || api.quatFromMatrix != quaternion) return true;
        if (matches && cached_->quaternion == quaternion) {
            result = cached_.get();
            missedPoses_ = 0;
            return true;
        }
        // Keep gestures visible if their poses change faster than this thread
        // can publish. The synchronous packer handles this one frame.
        if (completedWork && ++missedPoses_ == 2) {
            missedPoses_ = 0;
            return true;
        }

        auto pose = std::make_shared<PendingPose>();
        pose->quaternion = quaternion;
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            const auto* model = LoadedModel(app, slot);
            if (!model) continue;
            auto& copy = pose->models[slot];
            copy.resize(mdl::Mdl(model)->boneCount);
            const auto* bones = mdl::Mdl(model)->boneTable;
            for (size_t i = 0; i < copy.size(); ++i)
                std::memcpy(copy[i].matrix, bones[i].matInit, sizeof(copy[i].matrix));
        }
        worker_.Submit([pose](const std::atomic<bool>& stopping) {
            for (auto& model : pose->models) {
                for (auto& bone : model) {
                    if (stopping.load(std::memory_order_relaxed)) return;
                    float rotation[4];
                    pose->quaternion(rotation, reinterpret_cast<const d3dx::D3DXMATRIXF*>(bone.matrix));
                    CompleteGpuBone(bone, rotation);
                }
            }
            pose->ready.store(true, std::memory_order_release);
        });
        inFlight_ = std::move(pose);
        return false;
    }

private:
    static const unsigned char* LoadedModel(MMDApp& app, int slot) {
        const auto* model = app.ModelSlot(slot);
        if (!model) return nullptr;
        const auto& record = *mdl::Mdl(model);
        return record.loadComplete && record.vertexCount && record.boneCount && record.materialCount
            ? model : nullptr;
    }

    struct PendingPose : Pose {
        std::atomic<bool> ready{false};
    };

    ViewportPreparationWorker& worker_;
    std::shared_ptr<PendingPose> inFlight_, cached_;
    unsigned missedPoses_ = 0;
};

}  // namespace mikumikustudio
