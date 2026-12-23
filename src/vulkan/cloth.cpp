#include "cloth.hpp"
#include "cloth_spv.hpp"
#include "device_view.hpp"

#include <cmath>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace mikumikustudio::vulkan {

ClothCompute::ClothCompute(const std::string& device, bool allowSoftware, bool graphics)
    : compute_(mms_cloth_spv, std::size(mms_cloth_spv), device, graphics) {
    if (compute_.Software() && !allowSoftware)
        throw std::runtime_error("Vulkan device " + compute_.DeviceName() +
                                 " is software. Use --allow-software to run on it.");
}

ClothCompute::ClothCompute(DeviceView borrowed)
    : compute_(mms_cloth_spv, std::size(mms_cloth_spv), borrowed) {}

void ClothCompute::Step(std::vector<ClothNode>& nodes, const std::vector<ClothLink>& links,
                        const ClothParams& params) {
    const std::size_t count = nodes.size();
    if (!count) return;
    if (count > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("cloth node count exceeds uint32_t");
    if (!std::isfinite(params.dt) || params.dt < 0.0f ||
        !std::isfinite(params.damping) || params.damping < 0.0f || params.damping > 1.0f ||
        !std::isfinite(params.stiffness) || params.stiffness < 0.0f || params.stiffness > 1.0f)
        throw std::invalid_argument("invalid cloth simulation parameters");
    const float dt2 = params.dt * params.dt;
    const std::array<float, 3> gdt2{
        params.gravity[0] * dt2, params.gravity[1] * dt2, params.gravity[2] * dt2};
    for (float v : gdt2)
        if (!std::isfinite(v)) throw std::invalid_argument("non-finite cloth gravity*dt^2");

    gpuNodes_.resize(count);
    gpuResults_.resize(count);
    gpuLinks_.resize(std::max<std::size_t>(links.size(), 1));
    for (std::size_t i = 0; i < links.size(); ++i) {
        const auto& l = links[i];
        if (l.target >= count) throw std::invalid_argument("cloth link target out of range");
        if (!std::isfinite(l.restLength) || l.restLength < 0.0f)
            throw std::invalid_argument("invalid cloth link rest length");
        gpuLinks_[i] = {l.target, l.restLength, 0.0f, 0.0f};
    }
    if (links.empty()) gpuLinks_[0] = {0u, 0.0f, 0.0f, 0.0f};

    for (std::size_t i = 0; i < count; ++i) {
        const auto& n = nodes[i];
        for (int c = 0; c < 3; ++c) {
            if (!std::isfinite(n.position[c]) || !std::isfinite(n.previous[c]))
                throw std::invalid_argument("non-finite cloth node state");
        }
        if (!std::isfinite(n.invMass) || n.invMass < 0.0f)
            throw std::invalid_argument("invalid cloth node invMass");
        if (static_cast<std::size_t>(n.linkOffset) > links.size() ||
            static_cast<std::size_t>(n.linkCount) > links.size() - n.linkOffset)
            throw std::invalid_argument("cloth node link range out of bounds");
        gpuNodes_[i] = {
            {n.position[0], n.position[1], n.position[2], n.invMass},
            {n.previous[0], n.previous[1], n.previous[2], params.damping},
            {gdt2[0], gdt2[1], gdt2[2], params.stiffness},
            {n.linkOffset, n.linkCount, 0u, 0u}
        };
    }

    compute_.Run(gpuNodes_.data(), count * sizeof(GpuNode),
                 gpuLinks_.data(), gpuLinks_.size() * sizeof(GpuLink),
                 gpuResults_.data(), count * sizeof(GpuResult),
                 static_cast<std::uint32_t>(count));

    for (const auto& r : gpuResults_) {
        for (int c = 0; c < 3; ++c) {
            if (!std::isfinite(r.nextPos[c]) || !std::isfinite(r.nextPrev[c]))
                throw std::runtime_error("non-finite Vulkan cloth result");
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        for (int c = 0; c < 3; ++c) {
            nodes[i].position[c] = gpuResults_[i].nextPos[c];
            nodes[i].previous[c] = gpuResults_[i].nextPrev[c];
        }
    }
}

} // namespace mikumikustudio::vulkan
