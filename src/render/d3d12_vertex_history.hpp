#pragma once
#include "mikumikustudio/gpu_model.hpp"
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include "mikumikustudio/model.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace mikumikustudio {

// Each source owns one slice of the scene stamp. Its actual packed offsets
// depend on draw order, carrier selection and the preceding models.
struct PackedVertexSource {
    std::size_t first=0, last=0;
    unsigned vertexBase=(std::numeric_limits<unsigned>::max)(), boneBase=0, materialBase=0;

    bool Matches(const PackedVertexSource& old, const std::vector<std::uint64_t>& stamp,
                 const std::vector<std::uint64_t>& prior, std::size_t ignoreWeights=0) const {
        return vertexBase==old.vertexBase && boneBase==old.boneBase && materialBase==old.materialBase &&
            last-first==old.last-old.first && ignoreWeights<=last-first &&
            std::equal(stamp.begin()+first,stamp.begin()+(last-ignoreWeights),prior.begin()+old.first);
    }
};

// The accessory stamp contains one (slot, mesh, vertex count, subset count)
// tuple per draw source. Replay samples can replace a mesh without replacing
// its identity. Only a common prefix retains all three packed offsets.
inline constexpr std::size_t kAccessoryStampWords = 4;
inline std::size_t MatchingAccessoryPrefix(
        const PackedVertexSource& tail, const std::vector<std::uint64_t>& stamp,
        const std::vector<std::uint64_t>& samples, const PackedVertexSource& old,
        const std::vector<std::uint64_t>& prior, const std::vector<std::uint64_t>& oldSamples) {
    if (tail.vertexBase != old.vertexBase || tail.boneBase != old.boneBase ||
        tail.materialBase != old.materialBase) return 0;
    const auto valid = [](const PackedVertexSource& part, std::size_t size, std::size_t count) {
        return part.first <= part.last && part.last <= size &&
               part.last - part.first == count * kAccessoryStampWords;
    };
    if (!valid(tail, stamp.size(), samples.size()) || !valid(old, prior.size(), oldSamples.size())) return 0;
    const auto count = (std::min)(samples.size(), oldSamples.size());
    for (std::size_t i = 0; i < count; ++i) {
        const auto offset = i * kAccessoryStampWords;
        const auto start = stamp.begin() + tail.first + offset;
        if (samples[i] != oldSamples[i] ||
            !std::equal(start, start + kAccessoryStampWords, prior.begin() + old.first + offset)) return i;
    }
    return count;
}

class PackedVertexHistory {
public:
    const std::vector<std::uint64_t>& Blocks() const { return blocks_; }

    // Sources can share a block at a model boundary. Only compare their
    // own segment, and never clear a change made by an earlier source.
    void Update(std::vector<gpu::Vertex>& dest, std::size_t first, const gpu::Vertex* vertices,
                std::size_t count, std::uint64_t revision) {
        const auto oldSize=dest.size();
        if (first>oldSize || count>dest.max_size()-first)
            throw std::runtime_error("Invalid packed model range");
        const auto end=first+count;
        if (end>oldSize) {
            dest.resize(end);
            blocks_.resize(BlockCount(end));
        }
        for (auto offset=first;offset<end;) {
            const auto block=offset/gpu::kVertexBlockSize;
            const auto next=(std::min)(end,(block+1)*gpu::kVertexBlockSize);
            const auto bytes=(next-offset)*sizeof(gpu::Vertex);
            const auto* src=vertices+(offset-first);
            if (next>oldSize || std::memcmp(dest.data()+offset,src,bytes)!=0) {
                std::memcpy(dest.data()+offset,src,bytes);
                blocks_[block]=revision;
            }
            offset=next;
        }
    }

    std::uint32_t LastMorphScanCount() const noexcept { return lastMorphScanCount_; }

    // Use the final working arrays so duplicate targets, group/flip weights
    // and a return to zero have the same semantics as a full pack. Preserve
    // exact float bits and all previously rebased, immutable attributes.
    bool UpdateMorphs(std::vector<gpu::Vertex>& dest, std::size_t first, const mdl::ModelRecord& model,
                      std::uint64_t revision, const MorphVertexChanges* changes=nullptr) {
        const bool pmx=model.physicsMode==2;
        if (first>dest.size() || model.vertexCount>dest.size()-first ||
            blocks_.size()<BlockCount(first+model.vertexCount) ||
            (pmx ? !model.pmxVertices || model.pmxAdditionalUvCount>4 : !model.rawVertices))
            throw std::runtime_error("Invalid packed morph range");
        bool uvChanged=false;
        const auto update=[&](std::size_t i) {
            const auto index=first+i;
            auto& v=dest[index];
            const auto* position=pmx ? model.pmxVertices[i].position : model.rawVertices[i].position;
            if (std::memcmp(v.position,position,sizeof(v.position))!=0) {
                std::memcpy(v.position,position,sizeof(v.position));
                blocks_[index/gpu::kVertexBlockSize]=revision;
            }
            if (!pmx) return;
            const auto& src=model.pmxVertices[i];
            bool changed=false;
            if (std::memcmp(v.uv,src.uv,sizeof(v.uv))!=0) {
                std::memcpy(v.uv,src.uv,sizeof(v.uv));
                changed=true;
            }
            for (unsigned uv=0;uv<model.pmxAdditionalUvCount;++uv) {
                float packed[4];
                for (unsigned c=0;c<4;++c) packed[c]=src.additionalUvByComponent[c][uv];
                if (std::memcmp(v.additionalUv[uv],packed,sizeof(packed))!=0) {
                    std::memcpy(v.additionalUv[uv],packed,sizeof(packed));
                    changed=true;
                }
            }
            if (changed) {
                blocks_[index/gpu::kVertexBlockSize]=revision;
                uvChanged=true;
            }
        };
        if (!changes || !changes->Sparse() || changes->Count()!=model.vertexCount) {
            lastMorphScanCount_=model.vertexCount;
            for (std::size_t i=0;i<model.vertexCount;++i) update(i);
        } else {
            lastMorphScanCount_=0;
            std::size_t base=0;
            for (auto bits:changes->Words()) {
                while (bits) {
#if defined(_MSC_VER)
                    unsigned long bit;
                    _BitScanForward(&bit,bits);
#else
                    const auto bit=__builtin_ctz(bits);
#endif
                    update(base+bit);
                    ++lastMorphScanCount_;
                    bits &= bits-1;
                }
                base+=32;
            }
        }
        return uvChanged;
    }

    // Start at the first repacked vertex. A partial block shared with the
    // retained prefix must still carry the revision of the replacement.
    void Finish(std::size_t count, std::size_t tail, bool replacedTail, std::uint64_t revision) {
        blocks_.resize(BlockCount(count));
        if (replacedTail && tail<count)
            std::fill(blocks_.begin()+tail/gpu::kVertexBlockSize,blocks_.end(),revision);
    }

private:
    static std::size_t BlockCount(std::size_t count) {
        return (count+gpu::kVertexBlockSize-1)/gpu::kVertexBlockSize;
    }
    std::vector<std::uint64_t> blocks_;
    std::uint32_t lastMorphScanCount_=0;
};
} // namespace mikumikustudio
