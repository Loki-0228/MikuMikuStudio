#pragma once
#include "mikumikustudio/build_profile.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class btTransform;

namespace mikumikustudio {
class PhysicsScene;
namespace mdl { struct ModelRecord; struct JointRecord; struct EdgeVertex; }
namespace fileio { class SequentialFileReader; }
namespace plugins::resource_budget { class Collector; }
namespace gpu { struct Vertex; }
namespace pmx21 {
struct GpuSoftVertex {
    unsigned index;
    bool replaceNormal;
    float position[3], normal[3];
};
#if !MMD_ORIGINAL_PROFILE
bool ReadSoftBodies(unsigned char* model, fileio::SequentialFileReader& reader,
                    std::int64_t fileLength, bool utf8);
int CreateJoint(PhysicsScene& scene, mdl::ModelRecord& model,
                mdl::JointRecord& joint, unsigned type);
int CreateJoint(PhysicsScene& scene, mdl::ModelRecord& model, mdl::JointRecord& joint,
                unsigned type, const btTransform& frameA, const btTransform& frameB);
void Forget(unsigned char* model) noexcept;
void SuspendSoftBodies(unsigned char* model) noexcept;
void SetPresent(unsigned char* model, bool present) noexcept;
void CopyState(const unsigned char* source, unsigned char* target);
void ExchangeRenderState(unsigned char* live, unsigned char* sampled) noexcept;
// The playback bracket owns these buffers. A render state borrows one until
// the solver resumes, the topology changes or the bracket is discarded.
struct SoftPose {
    std::uint64_t topology = 0;
    std::vector<GpuSoftVertex> vertices;
};
void CaptureSoftPose(const unsigned char* model, std::shared_ptr<SoftPose>& pose);
bool PrepareSoftBlend(const SoftPose& lower, const SoftPose& upper, std::shared_ptr<SoftPose>& display);
void BlendSoftPose(const SoftPose& lower, const SoftPose& upper, float alpha, SoftPose& display) noexcept;
void SetSoftDisplay(const unsigned char* model, const std::shared_ptr<SoftPose>& pose) noexcept;
std::uint64_t SoftTopologyGeneration(const unsigned char* model) noexcept;
void MeasureResources(const unsigned char* model, plugins::resource_budget::Collector& out);
bool HasSoftBodies(const unsigned char* model);
std::size_t SoftBodyCount(const unsigned char* model);
void SyncSoftBodies(unsigned char* model, bool reset);
void RefreshVertexMorphs(unsigned char* model);
void ApplyImpulses(unsigned char* model);
void CaptureGpuSoftVertices(const unsigned char* model, std::vector<GpuSoftVertex>&);
bool MatchesGpuSoftVertices(const unsigned char* model, const std::vector<GpuSoftVertex>&);
void ApplyGpuSoftVertices(const std::vector<GpuSoftVertex>&, gpu::Vertex* vertices, std::size_t count);
void WriteGpuSoftVertices(unsigned char* model, std::vector<gpu::Vertex>& vertices);
void WriteSoftVertices(unsigned char* model, void* vertices, std::size_t stride,
                       mdl::EdgeVertex* edges, float edgeDistance);
#else
inline void Forget(unsigned char*) noexcept {}
inline void SuspendSoftBodies(unsigned char*) noexcept {}
inline void SetPresent(unsigned char*, bool) noexcept {}
inline void CopyState(const unsigned char*, unsigned char*) {}
inline void ExchangeRenderState(unsigned char*, unsigned char*) noexcept {}
inline bool HasSoftBodies(const unsigned char*) { return false; }
inline std::size_t SoftBodyCount(const unsigned char*) { return 0; }
inline void SyncSoftBodies(unsigned char*, bool) {}
inline void ApplyImpulses(unsigned char*) {}
inline void CaptureGpuSoftVertices(const unsigned char*, std::vector<GpuSoftVertex>& out) { out.clear(); }
inline bool MatchesGpuSoftVertices(const unsigned char*, const std::vector<GpuSoftVertex>& vertices) { return vertices.empty(); }
inline void ApplyGpuSoftVertices(const std::vector<GpuSoftVertex>&, gpu::Vertex*, std::size_t) {}
inline void WriteGpuSoftVertices(unsigned char*, std::vector<gpu::Vertex>&) {}
inline void WriteSoftVertices(unsigned char*, void*, std::size_t, mdl::EdgeVertex*, float) {}
#endif
} // namespace pmx21
} // namespace mikumikustudio
