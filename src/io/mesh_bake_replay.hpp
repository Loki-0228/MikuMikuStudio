#pragma once

#include <cstdint>
#include <vector>
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/deformed_mesh_capture.hpp"
#include <functional>
#include <mms/plugin.h>
#endif

namespace mikumikustudio::mesh_bake_cache {

// True when all live caches can be drawn by the native viewport.
bool SupportsNativeMeshReplay();

// Appends the child sample indices for an active cache, or the time to sample
// a live source. The revision tracks replacement and retiming of bindings.
bool DescribeNativeMeshPlayback(const void* object, double seconds,
    std::uint64_t& revision, std::vector<std::uint64_t>& samples, bool* local = nullptr);

#if !MMD_ORIGINAL_PROFILE
using FrozenPlayback = std::function<MmsResult(double, std::uint64_t,
    bool& local, std::vector<deformed_mesh_capture::Mesh>&)>;
// Empty sampler means the accessory has no cache. Otherwise the sampler pins
// its binding and archive, and returns NOT_FOUND outside the active interval.
MmsResult FreezeAccessoryPlayback(const void*, std::uint64_t limit, std::uint64_t& bytes,
    std::uint64_t& revision, FrozenPlayback&);
#endif

}
