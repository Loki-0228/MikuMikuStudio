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
    // Asynchronous packing is an optimisation, never a gate: Poll returns true
    // on every call. A finished snapshot that still matches the live pose is
    // handed back and reused; anything else is packed synchronously by the
    // caller for this very frame. Waiting for a snapshot that a moving pose
    // (physics) invalidates again used to cost two empty scheduler ticks per
    // presented frame: at a 15.6 ms timer tick that capped the viewport at
    // roughly one third of its normal rate.
    bool Poll(MMDApp& app, const Pose*& result) {
        result = nullptr;
        // Promote a finished snapshot. A running one never holds up the frame.
        if (inFlight_ && inFlight_->ready.load(std::memory_order_acquire))
            cached_ = std::move(inFlight_);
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
            misses_ = 0;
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
            misses_ = 0;
            return true;
        }

        // The scene outran the snapshot (live physics moves every bone every
        // tick). Packing synchronously costs a fraction of a millisecond, while
        // waiting for another snapshot costs a whole scheduler tick, so the
        // frame always proceeds. Resubmit after two misses: a pose that settles
        // regains the background copy within a tick or two, and a pose that
        // keeps moving only pays one small copy every other tick.
        if (!inFlight_ && (cached_ == nullptr || ++misses_ >= kMissesBeforeSubmit)) {
            misses_ = 0;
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
        }
        return true;
    }

private:
    static constexpr unsigned kMissesBeforeSubmit = 2;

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
    unsigned misses_ = 0;
};

}
