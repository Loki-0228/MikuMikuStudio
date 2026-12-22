#pragma once

#include "compute.hpp"
#include "mikumikustudio/core_scene.hpp"

namespace mikumikustudio::vulkan {

class Skinning final : public core::VertexSkinner {
public:
    explicit Skinning(const std::string& device, bool allowSoftware, bool graphics = false);
    explicit Skinning(DeviceView borrowed);
    const Compute& Device() const noexcept { return compute_; }
    void Deform(const core::Model&, const std::vector<core::Matrix>& skin,
                std::vector<core::Vec3>& positions, std::vector<core::Vec3>& normals) override;

private:
    Compute compute_;
    // std430 layout shared with skin.comp. Every array element occupies one vec4.
    using Lane = std::array<float, 4>;
    struct alignas(16) Vertex {
        Lane position, normal;
        std::array<std::int32_t, 4> bones;
        Lane weights, center, r0, r1;
    };
    struct alignas(16) Bone {
        Lane rows[4], stretch[3], normals[3], rotation;
    };
    struct alignas(16) Result { Lane position, normal; };
    static_assert(sizeof(Vertex) == 112 && offsetof(Vertex, bones) == 32 && offsetof(Vertex, center) == 64);
    static_assert(sizeof(Bone) == 176 && offsetof(Bone, normals) == 112 && offsetof(Bone, rotation) == 160);
    static_assert(sizeof(Result) == 32);
    std::vector<Vertex> vertices_;
    std::vector<Bone> bones_;
    std::vector<Result> results_;
};

} // namespace mikumikustudio::vulkan
