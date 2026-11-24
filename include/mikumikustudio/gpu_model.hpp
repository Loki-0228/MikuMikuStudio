#pragma once
#include "mikumikustudio/d3d12_skinning.hpp"
#include <atomic>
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
// Owns the model's vertex and vertex-morph inputs. Capture, Matches and Publish
// are UI-thread operations. Build uses owned data only and runs once per capture.
class GpuVertexSnapshot {
public:
    static std::unique_ptr<GpuVertexSnapshot> Capture(const unsigned char* model);
    ~GpuVertexSnapshot();
    bool Build(std::vector<gpu::Vertex>&, unsigned boneBase, unsigned materialBase,
               const std::atomic<bool>& stopping);
    bool Matches(const unsigned char* model) const;
    void Publish(unsigned char* model) const;
private:
    struct Impl;
    explicit GpuVertexSnapshot(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};
void RebaseGpuVertex(gpu::Vertex&, unsigned boneCount, unsigned boneBase, unsigned materialBase);
// Applies vertex/UV morphs and packs the GPU inputs. With geometry=false,
// only parameters, bones and materials are refreshed. The existing vertex
// vector retains its size and contents for callers reusing packed geometry.
bool PrepareGpuModelInput(MMDApp*, unsigned char*, const float world[16], GpuModelInput&,
                          bool geometry = true, const std::vector<gpu::Bone>* preparedBones = nullptr);
}
