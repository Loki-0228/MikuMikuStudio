#include "render_job.hpp"

namespace mikumikustudio::vulkan {

RenderJob::RenderJob(DeviceView device, const core::Model& model, std::uint32_t width, std::uint32_t height)
    : pass_(device, width, height), sort_(device), mesh_(model, width, height) {}

RenderJob::RenderJob(DeviceView device, const core::Model& model, std::uint32_t width, std::uint32_t height,
                     VkRenderPass externalPass, std::uint32_t frameSlots)
    : pass_(device, width, height, externalPass, frameSlots), sort_(device), mesh_(model, width, height) {}

Image RenderJob::Render(const core::Pose& pose, const core::CameraPose& camera) {
    const auto wvp = mesh_.Prepare(pose, camera, &sort_);
    return pass_.Render(mesh_.Vertices(), mesh_.Indices(), mesh_.OpaqueCount(), wvp);
}

void RenderJob::Record(VkCommandBuffer commands, std::uint32_t slot, const core::Pose& pose,
                       const core::CameraPose& camera) {
    const auto wvp = mesh_.Prepare(pose, camera, &sort_);
    pass_.Record(commands, slot, mesh_.Vertices(), mesh_.Indices(), mesh_.OpaqueCount(), wvp);
}

} // namespace mikumikustudio::vulkan
