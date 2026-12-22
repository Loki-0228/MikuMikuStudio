#pragma once

#include "device_view.hpp"
#include "core/draw_list.hpp"
#include <memory>

namespace mikumikustudio::vulkan {

// The caller owns and serializes the borrowed queue. One submission returns
// triangle triples from far to near, preserving input order at equal depth.
class TriangleSort final : public core::TriangleOrder {
public:
    explicit TriangleSort(DeviceView);
    ~TriangleSort();
    std::vector<std::uint32_t> Sort(const std::vector<DrawVertex>& vertices,
                                    const std::vector<std::uint32_t>& indices,
                                    const std::array<float, 4>& depthTransform) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mikumikustudio::vulkan
