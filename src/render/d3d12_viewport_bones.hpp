#pragma once
#include "mikumikustudio/gpu_model.hpp"

#include <algorithm>
#include <xmmintrin.h>

namespace mikumikustudio {

// Only the completed model prefix contains full GPU bones. Accessories append
// transform-only records after Finish, even when their matrices look identical.
class ViewportBonePreparation {
public:
    explicit ViewportBonePreparation(std::vector<gpu::Bone>& bones) : stream_{bones} {}

    GpuBoneStream& Begin(bool allowReuse) {
        const unsigned control = _mm_getcsr() & ~0x3fu;
        stream_.reusable = allowReuse && control == stream_.control
            ? (std::min)(completed_, stream_.records.size()) : 0;
        completed_ = 0; // An interrupted gather must not publish its partial output.
        stream_.written = stream_.reused = 0;
        stream_.control = control;
        stream_.cacheable = allowReuse;
        return stream_;
    }

    void Finish() {
        stream_.records.resize(stream_.written);
        completed_ = stream_.cacheable ? stream_.written : 0;
    }

private:
    GpuBoneStream stream_;
    std::size_t completed_ = 0;
};

}  // namespace mikumikustudio
