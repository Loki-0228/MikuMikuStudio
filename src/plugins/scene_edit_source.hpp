#pragma once
#include <mms/scene.h>
#include <cstdint>
#include <memory>

namespace mikumikustudio::plugins {
// Trusted host input provenance. Public clients receive only a borrowed handle
// and semantic flags, never this object or a native scene address. Query runs
// on the owner thread and must neither pump messages nor call foreign code.
class SceneEditSourceProof {
public:
    virtual ~SceneEditSourceProof() = default;
    virtual MmsResult Query(MmsSceneEditSourceV1&) const noexcept = 0;
    // Complete retained allocation/control-block charge if a history node
    // keeps a weak reference after the borrowed input scope has ended.
    virtual std::uint64_t RetainedBytes() const noexcept = 0;
};

// The host owns this scope. Ending it invalidates its borrowed source handle,
// including a candidate prepared before a nested cancellation or retirement.
class ScopedHostSceneEditSource {
public:
    virtual ~ScopedHostSceneEditSource() = default;
    virtual MmsHandle Handle() const noexcept = 0;
};
}
