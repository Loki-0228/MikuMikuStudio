#pragma once
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/gpu_model.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>

namespace mikumikustudio {

class ViewportBonePreparation {
public:
    struct Pose {
        std::array<std::vector<gpu::Bone>, kModelSlotCount> models;
        d3dx::FnVecQuat quaternion = nullptr;
    };

    ~ViewportBonePreparation() {
        {
            std::lock_guard lock(mutex_);
            stopping_.store(true, std::memory_order_relaxed);
        }
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

    // Called on the UI thread before recording any commands for this frame.
    // Pending work holds only copied matrices. Keep displaying the previous
    // frame until the finished matrices still match the current edit pose.
    bool Poll(MMDApp& app, const Pose*& result) {
        result = nullptr;
        const bool completedWork = inFlight_;
        if (inFlight_) {
            std::unique_ptr<Pose> completed;
            {
                std::lock_guard lock(mutex_);
                if (!finished_) return false;
                completed = std::move(finished_);
            }
            cached_ = std::move(completed);
            inFlight_ = false;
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

        auto pose = std::make_unique<Pose>();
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
        if (!worker_.joinable()) worker_ = std::thread([this] { Run(); });
        {
            std::lock_guard lock(mutex_);
            pending_ = std::move(pose);
        }
        inFlight_ = true;
        wake_.notify_one();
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

    void Run() {
        for (;;) {
            std::unique_ptr<Pose> pose;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [this] { return pending_ || stopping_.load(std::memory_order_relaxed); });
                if (stopping_.load(std::memory_order_relaxed)) return;
                pose = std::move(pending_);
            }
            for (auto& model : pose->models) {
                for (auto& bone : model) {
                    if (stopping_.load(std::memory_order_relaxed)) return;
                    float rotation[4];
                    pose->quaternion(rotation, reinterpret_cast<const d3dx::D3DXMATRIXF*>(bone.matrix));
                    CompleteGpuBone(bone, rotation);
                }
            }
            {
                std::lock_guard lock(mutex_);
                finished_ = std::move(pose);
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread worker_;
    std::atomic<bool> stopping_{false};
    std::unique_ptr<Pose> pending_, finished_;
    std::unique_ptr<Pose> cached_;
    bool inFlight_ = false;
    unsigned missedPoses_ = 0;
};

}  // namespace mikumikustudio
