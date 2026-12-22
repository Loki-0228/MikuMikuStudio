#pragma once

#include "device_view.hpp"
#include "mikumikustudio/core_scene.hpp"
#include <cstdint>
#include <memory>
#include <vector>

namespace mikumikustudio::vulkan {

// The caller owns the device and serializes access to the borrowed queue.
class Offscreen {
public:
    // Private framebuffer with synchronous readback via Render.
    Offscreen(DeviceView, std::uint32_t width, std::uint32_t height);
    // Record only. Subpass 0 of the borrowed pass has one color and one
    // depth attachment, both single-sampled. The extent fixes the viewport.
    Offscreen(DeviceView, std::uint32_t width, std::uint32_t height,
              VkRenderPass externalPass, std::uint32_t frameSlots);
    ~Offscreen();
    Offscreen(const Offscreen&) = delete;
    Offscreen& operator=(const Offscreen&) = delete;

    // Indexed triangle list with opaque draws first, then back-to-front
    // transparent draws. The returned rows start at the top of the image.
    Image Render(const std::vector<DrawVertex>& vertices, const std::vector<std::uint32_t>& indices,
                 std::uint32_t opaqueIndices, const core::Matrix& wvp);

    // The caller begins a compatible pass and owns submission. Each draw
    // list uses its own slot until completion. Synchronize before reusing
    // that slot, and finish all outstanding draws before destruction.
    void Record(VkCommandBuffer commands, std::uint32_t slot, const std::vector<DrawVertex>& vertices,
                const std::vector<std::uint32_t>& indices, std::uint32_t opaqueIndices, const core::Matrix& wvp);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mikumikustudio::vulkan
