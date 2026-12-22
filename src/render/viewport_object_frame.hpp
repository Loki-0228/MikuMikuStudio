#pragma once
#include "viewport_model_pose.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/effect_api.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/playback_timing.hpp"
#include "../../sdk/mms/include/mms/dx12_viewport.h"
#include <algorithm>
#include <memory>

namespace mikumikustudio {

// Sample once before carrier selection. The editing playhead can remain
// stationary for an entire playback range, including subframe rewinds.
struct ViewportFrameTime {
    double seconds = 0;
    std::int32_t frame = 0;
    std::uint64_t scene = 0, revision = 0, physicsStep = 0, reset = 0;
    bool advancing = false, resetPending = false;

    static ViewportFrameTime Sample(MMDApp& app, const double* output = nullptr) {
        const bool advancing = output || app.PlaybackActive();
        const double seconds = output ? *output : advancing ? app.PlaybackCursorSeconds() :
            double(app.CurrentFrame()) / playback_timing::kTimelineFps;
        const double frame = advancing ? std::floor(playback_timing::TimelineFrame(seconds)) : app.CurrentFrame();
        if (!std::isfinite(frame) || frame < INT32_MIN || frame > INT32_MAX)
            throw std::runtime_error("Invalid viewport sample time");
        return {seconds, std::int32_t(frame), app.SceneGeneration(), app.SceneRevision(),
                app.PlaybackPhysicsClock().step, app.PhysicsResetGeneration(), advancing, app.PhysicsResetPending() != 0};
    }
    bool ResetsPhysics(const ViewportFrameTime& previous) const noexcept {
        return scene != previous.scene || reset != previous.reset || (resetPending && !previous.resetPending) ||
               seconds < previous.seconds;
    }
    bool ContinuousDeformation(const ViewportFrameTime& previous) const noexcept {
        if (ResetsPhysics(previous)) return false;
        if (!advancing) return frame == previous.frame && seconds - previous.seconds <= 1e-6;
        return std::int64_t(frame) - previous.frame <= 2;
    }
};

// Draw commands, samplers, shadow matrices and temporal history stay per view.
class ViewportObjectFrame {
    friend class ViewportObjectFrames;
    struct AccessoryPose {
        float position[3], rotation[3], scale, opacity, world[16];
        std::shared_ptr<const std::vector<std::wstring>> materialNames;
    };
    std::array<int, kModelSlotCount> modelIndex_;
    std::array<int, 255> accessoryIndex_;
    std::vector<std::wstring> paths_;
    std::vector<ViewportModelPose> models_;
    std::vector<AccessoryPose> accessories_;

    template<std::size_t N>
    static const wchar_t* CopyPath(std::wstring& owned, const wchar_t (&value)[N]) {
        owned.assign(value, std::find(value, value + N, L'\0'));
        return owned.c_str();
    }
    void Capture(MMDApp& app, const ViewportFrameTime& sample) {
        time = sample;
        CopyPath(projectPath, app.state.envFileName);
        light = app.SceneLight();
        std::copy_n(app.LightDirection(), 3, lightDirection);
        projectedBlend = app.ProjectedShadowBlendEnabled() != 0;
        modelIndex_.fill(-1);
        accessoryIndex_.fill(-1);
        int modelCount = 0, accessoryCount = 0;
        for (int i = 0; i < kModelSlotCount; ++i) modelCount += app.ModelSlot(i) != nullptr;
        for (int i = 0; i < 255; ++i) accessoryCount += app.AccessorySlot(i) != nullptr;
        const int split = app.state.accessoryRenderSplitOrder;
        const int beforeModels = (std::min)(split, accessoryCount);
        objects.clear();
        objects.reserve(modelCount + accessoryCount);
        // Resize before lending any c_str(), including small strings.
        paths_.resize(modelCount + accessoryCount);
        models_.resize(modelCount);
        accessories_.resize(accessoryCount);
        assignmentCounts.clear();
        drawCounts.clear();
        for (std::uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
            auto* raw = app.ModelSlot(slot);
            if (!raw) continue;
            const auto& model = *mdl::Mdl(raw);
            const int index = int(objects.size());
            modelIndex_[slot] = index;
            models_[index].Capture(model);
            const bool visible = display_preview::Visible(model);
            objects.push_back({CopyPath(paths_[index], model.path), MMS_DX12_OBJECT_MODEL, slot,
                model.comboSelIndex + beforeModels, -1, -1, visible ? MMS_DX12_OBJECT_VISIBLE : 0u});
            assignmentCounts.push_back(visible ? model.materialCount : 0u);
            drawCounts.push_back(assignmentCounts.back());
        }
        for (std::uint32_t slot = 0; slot < 255; ++slot) {
            const auto* source = app.AccessorySlot(slot);
            if (!source) continue;
            const int index = int(objects.size()) - modelCount;
            accessoryIndex_[slot] = index;
            auto& pose = accessories_[index];
            std::copy_n(source->position, 3, pose.position);
            std::copy_n(source->rotation, 3, pose.rotation);
            pose.scale = source->scale;
            pose.opacity = source->opacity;
            pose.materialNames = mesh_bake_cache::ImportedMaterialNames(source);
            EffectAccessoryWorldMatrix(app, *source, pose.world);
            const int order = source->order + 1 + (source->order < split ? 0 : modelCount);
            objects.push_back({CopyPath(paths_[objects.size()], source->sourcePath), MMS_DX12_OBJECT_ACCESSORY,
                slot, order, source->parentModel, source->parentBone, source->visible ? MMS_DX12_OBJECT_VISIBLE : 0u});
            assignmentCounts.push_back(0);
            drawCounts.push_back(source->materialCount);
        }
    }

public:
    ViewportObjectFrame() { modelIndex_.fill(-1); accessoryIndex_.fill(-1); }
    ViewportObjectFrame(const ViewportObjectFrame&) = delete;
    ViewportObjectFrame& operator=(const ViewportObjectFrame&) = delete;
    ViewportFrameTime time;
    std::wstring projectPath;
    D3DLIGHT9 light{};
    float lightDirection[3]{};
    bool projectedBlend = false;
    std::vector<MmsDx12SceneObjectV1> objects;
    std::vector<std::uint32_t> assignmentCounts, drawCounts;

    void Describe(MmsDx12ViewportFrameV1& view) const noexcept {
        view.timelineFrame = time.frame;
        view.timelineSeconds = time.seconds;
        view.projectPath = projectPath.c_str();
        view.objects = objects.data();
        view.objectCount = static_cast<std::uint32_t>(objects.size());
        std::copy_n(lightDirection, 3, view.lightDirection);
        std::copy_n(&light.Ambient.r, 3, view.lightColor);
    }

    const ViewportModelPose* Model(std::uint32_t slot) const noexcept {
        const auto i = slot < modelIndex_.size() ? modelIndex_[slot] : -1;
        return i < 0 ? nullptr : &models_[i];
    }
    const AccessoryPose* Accessory(std::uint32_t slot) const noexcept {
        const auto i = slot < accessoryIndex_.size() ? accessoryIndex_[slot] : -1;
        return i < 0 ? nullptr : &accessories_[i];
    }
    MmsDx12ViewportMaterialIdentityV1 MaterialIdentity(bool accessory, std::uint32_t slot,
                                                       std::uint32_t index) const noexcept {
        if (accessory) {
            if (const auto* pose = Accessory(slot)) {
                const auto& names = pose->materialNames;
                const auto* name = names && index < names->size() ? (*names)[index].c_str() : L"";
                return {paths_[models_.size() + accessoryIndex_[slot]].c_str(), name, slot, index};
            }
        } else if (const auto* pose = Model(slot)) {
            return {paths_[modelIndex_[slot]].c_str(), pose->MaterialName(index), slot, index};
        }
        return {L"", L"", slot, index};
    }
};

// Publish on the scene thread and recycle storage only after all readers leave.
class ViewportObjectFrames {
    std::shared_ptr<ViewportObjectFrame> current_;
public:
    using Lease = std::shared_ptr<const ViewportObjectFrame>;
    Lease Capture(MMDApp& app, const ViewportFrameTime& time) {
        auto next = current_.use_count() == 1 ? std::move(current_) : std::make_shared<ViewportObjectFrame>();
        next->Capture(app, time);
        current_ = std::move(next);
        return current_;
    }
    void Reset() noexcept { current_.reset(); }
    const ViewportObjectFrame* operator->() const noexcept { return current_.get(); }
    Lease Borrow() const noexcept { return current_; }
};
} // namespace mikumikustudio
