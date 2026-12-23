#pragma once

#include "compute.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mikumikustudio::vulkan {

struct ClothNode {
    std::array<float, 3> position{};
    std::array<float, 3> previous{};
    float invMass = 1.0f;  // 0.0 pins the node
    std::uint32_t linkOffset = 0;
    std::uint32_t linkCount = 0;
};

struct ClothLink {
    std::uint32_t target = 0;
    float restLength = 0.0f;
};

struct ClothParams {
    std::array<float, 3> gravity{0.0f, -9.8f, 0.0f};
    float dt = 1.0f / 60.0f;
    float damping = 0.02f;
    float stiffness = 0.85f;
};

// Synchronous GPU cloth/soft-body Verlet + Jacobi distance-constraint step
// backed by the shared Compute wrapper (no windowing or graphics queue required).
class ClothCompute {
public:
    explicit ClothCompute(const std::string& device, bool allowSoftware, bool graphics = false);
    explicit ClothCompute(DeviceView borrowed);
    const Compute& Device() const noexcept { return compute_; }

    // Advances nodes in-place by one fixed step. Throws without mutating nodes on invalid input or NaN/Inf.
    void Step(std::vector<ClothNode>& nodes, const std::vector<ClothLink>& links,
              const ClothParams& params);

private:
    Compute compute_;
    struct alignas(16) GpuNode {
        std::array<float, 4> posInvMass;
        std::array<float, 4> prevDamping;
        std::array<float, 4> gravStiffness;
        std::array<std::uint32_t, 4> linkRange;
    };
    struct alignas(16) GpuLink {
        std::uint32_t target;
        float restLength;
        float pad0;
        float pad1;
    };
    struct alignas(16) GpuResult {
        std::array<float, 4> nextPos;
        std::array<float, 4> nextPrev;
    };
    static_assert(sizeof(GpuNode) == 64 && offsetof(GpuNode, linkRange) == 48);
    static_assert(sizeof(GpuLink) == 16);
    static_assert(sizeof(GpuResult) == 32);

    std::vector<GpuNode> gpuNodes_;
    std::vector<GpuLink> gpuLinks_;
    std::vector<GpuResult> gpuResults_;
};

} // namespace mikumikustudio::vulkan
