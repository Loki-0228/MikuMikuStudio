#pragma once

#include <cstddef>
#include <cstdint>

namespace mikumikustudio::model_indices {

// Four-byte CPU records in both loaders, including the legacy PMD half-word.
void* Allocate(std::size_t bytes);
bool ReleaseWatched(void* data) noexcept;

// Read before taking or comparing a snapshot. Zero requires an exact byte
// comparison. A nonzero revision identifies one allocation and write epoch.
std::uint64_t Observe(const void* data, std::size_t bytes);

}  // namespace mikumikustudio::model_indices
