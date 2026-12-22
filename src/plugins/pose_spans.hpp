#pragma once
#include "common.hpp"
#include <mms/pose.h>
#include <cstdint>
#include <cstddef>

namespace mikumikustudio::plugins {
template<class T>
inline bool PoseSpan(const T* data, uint32_t count) noexcept {
    const auto start = reinterpret_cast<uintptr_t>(data);
    return count ? data && start % alignof(T) == 0 && count <= (UINTPTR_MAX - start) / sizeof(T)
                 : data == nullptr;
}
template<class T, class U>
inline bool PoseOverlap(const T* a, uint32_t na, const U* b, uint32_t nb) noexcept {
    const auto x = reinterpret_cast<uintptr_t>(a), y = reinterpret_cast<uintptr_t>(b);
    return na && nb && x < y + size_t(nb) * sizeof(U) && y < x + size_t(na) * sizeof(T);
}

inline bool ValidDisplayOutput(MmsDisplayKeyPreviewV1* out, uint8_t* ik, uint32_t ikCapacity,
                               MmsDisplayParentStateV1* parents, uint32_t parentCapacity) noexcept {
    return PoseSpan(out,1) && Valid(out) && out->h.size == sizeof(*out) &&
        PoseSpan(ik,ikCapacity) && PoseSpan(parents,parentCapacity) &&
        !PoseOverlap(out,1,ik,ikCapacity) && !PoseOverlap(out,1,parents,parentCapacity) &&
        !PoseOverlap(ik,ikCapacity,parents,parentCapacity);
}
}
