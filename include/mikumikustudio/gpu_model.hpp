#pragma once
#include "mikumikustudio/d3d12_skinning.hpp"
namespace mikumikustudio {
class MMDApp;
struct GpuModelInput {
    std::vector<gpu::Vertex> vertices;
    std::vector<gpu::Bone> bones;
    std::vector<gpu::Material> materials;
    gpu::Parameters parameters{};
};
void CompleteGpuBone(gpu::Bone&, const float rotation[4]);
bool MatchesGpuBoneMatrices(const unsigned char* model, const std::vector<gpu::Bone>&);
// Applies vertex/UV morphs then packs the GPU inputs; performs no CPU skinning.
bool PrepareGpuModelInput(MMDApp*, unsigned char*, const float world[16], GpuModelInput&,
                          bool geometry = true, const std::vector<gpu::Bone>* preparedBones = nullptr);
}
