#pragma once

#include "mikumikustudio/draw_scene.hpp"
#include <vulkan/vulkan.h>

namespace mikumikustudio::vulkan {

// All borrowed handles refer to one logical device. The owner outlives
// every pass, and a job serializes access to the shared queue.
struct DeviceView {
    VkPhysicalDevice adapter;
    VkDevice device;
    VkQueue queue;
    std::uint32_t family;
};
using core::DrawVertex;
using core::Image;

} // namespace mikumikustudio::vulkan
