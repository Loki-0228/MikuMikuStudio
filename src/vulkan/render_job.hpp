#pragma once

#include "offscreen.hpp"
#include "triangle_sort.hpp"
#include "mikumikustudio/core_camera.hpp"
#include "core/draw_list.hpp"

namespace mikumikustudio::vulkan {

// Cache immutable PMX topology, splitting vertices only at material boundaries.
// Render consumes one sampled pose without advancing the animation or physics.
class RenderJob {
public:
    RenderJob(DeviceView device, const core::Model& model, std::uint32_t width, std::uint32_t height);
    RenderJob(DeviceView device, const core::Model& model, std::uint32_t width, std::uint32_t height,
              VkRenderPass externalPass, std::uint32_t frameSlots);
    Image Render(const core::Pose& pose, const core::CameraPose& camera);
    void Record(VkCommandBuffer commands, std::uint32_t slot, const core::Pose&, const core::CameraPose&);
private:
    Offscreen pass_;
    TriangleSort sort_;
    core::DrawList mesh_;
};

} // namespace mikumikustudio::vulkan
