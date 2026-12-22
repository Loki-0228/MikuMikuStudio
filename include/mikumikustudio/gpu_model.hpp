#pragma once
#include "mikumikustudio/d3d12_skinning.hpp"
#include <atomic>
namespace mikumikustudio {
class MMDApp;
struct GpuOutlineView {
    float offsetX, offsetY, distance, fovDegrees;
    bool orthographic = false;
};
// Batched skinning takes one distance per model. Capture the display pose on
// the owner thread, then reuse it with each camera's MMD WORLD and view eye.
struct GpuOutlineAnchor {
    float point[3]{};
    float edgeScale = 0.f;
    static GpuOutlineAnchor Capture(const unsigned char* model) noexcept;
    float Distance(const float world[16], const GpuOutlineView& view) const noexcept;
};
struct GpuModelInput {
    std::vector<gpu::Vertex> vertices;
    std::vector<gpu::Bone> bones;
    std::vector<gpu::Material> materials;
    gpu::Parameters parameters{};
};
void CompleteGpuBone(gpu::Bone&, const float rotation[4]);
// A renderer can pack models directly into one contiguous stream. A reusable
// record is a pure function of its matrix under the same native math routine
// and floating-point controls, independent of model slot or draw order.
struct GpuBoneStream {
    std::vector<gpu::Bone>& records;
    std::size_t reusable = 0, written = 0, reused = 0;
    unsigned control = 0;
    bool cacheable = false;

    void CheckSource(bool native, unsigned currentControl) noexcept {
        if (!native || currentControl != control) {
            reusable = 0;
            cacheable = false;
        }
    }
};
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
// Authored model-local stream for consumers that explicitly request it.
bool PrepareGpuBindVertices(const unsigned char* model, std::vector<gpu::Vertex>& output);
// Per-evaluation scratch. A bit means a position or UV was written, not
// necessarily changed. Dense models use the contiguous comparison instead.
class MorphVertexChanges {
public:
    void Reset(std::uint32_t count, std::uint64_t restoreEntries) {
        count_=count;
        sparse_=restoreEntries*2<count;
        if (sparse_) words_.assign((std::size_t(count)+31)/32,0u);
        else words_.clear();
    }
    // A known empty write set is sparse, with no words to clear or scan.
    // Use Reset before marking any subsequent writes.
    void ResetEmpty(std::uint32_t count) noexcept {
        count_=count;
        sparse_=true;
        words_.clear();
    }
    bool Sparse() const noexcept { return sparse_; }
    std::uint32_t Count() const noexcept { return count_; }
    const std::vector<std::uint32_t>& Words() const noexcept { return words_; }
    // The evaluator has validated the index and owns complete 32-bit words.
    void Mark(std::uint32_t index) noexcept { words_[index/32] |= 1u<<(index%32); }
private:
    std::uint32_t count_=0;
    bool sparse_=false;
    std::vector<std::uint32_t> words_;
};
// Refresh the working arrays without packing immutable skinning attributes.
void RefreshGpuVertexMorphs(unsigned char* model, MorphVertexChanges* changes = nullptr);
// Applies vertex/UV morphs and packs the GPU inputs. With geometry=false,
// only parameters, bones and materials are refreshed. The existing vertex
// vector retains its size and contents for callers reusing packed geometry.
// With a stream, model bones are appended there and out.bones is untouched.
bool PrepareGpuModelInput(MMDApp*, unsigned char*, const float world[16], GpuModelInput&,
                          bool geometry = true, GpuBoneStream* stream = nullptr);
}
