#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <memory>
#include <cstdint>
#include <mms/edit.h>
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
// Press-time guard for native timeline movement. This is deliberately not a
// HistoryChange: an identity map used for validation must never be published.
// Owns pristine native/authored/pose/selection dependencies and object leases.
class KeyMoveSource {
public:
    virtual ~KeyMoveSource() = default;
    virtual bool IsCurrent() const noexcept = 0;
};
// Owning UI thread, serialized against scene edits. Includes every present
// family in the active global/model timeline, even currently unmarked tracks.
// Debits retained records, preparation, leases and guard storage from one
// allowance. Failure clears out, preserves allowance, and changes no scene,
// authoring, clipboard or history state. Planning scratch is not an RSS limit.
MmsResult CaptureGlobalKeyMoveSource(MMDApp&, std::uint64_t& remainingBytes,
    std::unique_ptr<KeyMoveSource>& out) noexcept;
MmsResult CaptureModelKeyMoveSource(MMDApp&, unsigned slot, std::uint64_t& remainingBytes,
    std::unique_ptr<KeyMoveSource>& out) noexcept;

class BoneKeyDeletion;
class DisplayKeyDeletion;
class MorphKeyDeletion;
namespace key_move_source {
// Internal identity-map participants; only the read-only guard above escapes
// their coordinator. Ordinary zero-offset commands retain their null result.
MmsResult Bone(MMDApp&, unsigned, std::shared_ptr<BoneKeyDeletion>&,
    std::shared_ptr<DisplayKeyDeletion>) noexcept;
MmsResult Morph(MMDApp&, unsigned, std::shared_ptr<MorphKeyDeletion>&) noexcept;
MmsResult Display(MMDApp&, unsigned, std::shared_ptr<DisplayKeyDeletion>&) noexcept;
}
}
#endif
