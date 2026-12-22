#pragma once

#include "mikumikustudio/core_scene.hpp"
#include <cstddef>
#include <optional>

namespace mikumikustudio::core {

// A VMD pose edit owns the motion. Each successful registration is one undo
// step, including the creation of the bone's first track.
class MotionEdit {
public:
    explicit MotionEdit(Motion motion = {});
    const Motion& Data() const noexcept { return motion_; }
    BoneKey Sample(const std::u32string& name, std::uint32_t frame) const;
    // Replacing a pose preserves that key's curve and physics switch.
    // Invalid requests and identical replacements leave the redo branch intact.
    bool Set(const std::u32string& name, const BoneKey& key);
    bool Undo();
    bool Redo();
    bool CanUndo() const noexcept { return cursor_ != 0; }
    bool CanRedo() const noexcept { return cursor_ < history_.size(); }
    bool Dirty() const noexcept { return saved_ != cursor_; }
    void MarkSaved() noexcept { saved_ = cursor_; }

private:
    struct Change {
        std::size_t track, index;
        std::u32string addedTrack;
        std::optional<BoneKey> before;
        BoneKey after;
    };

    std::size_t Find(const std::u32string& name) const;
    void Apply(const Change& change);
    Motion motion_;
    std::vector<Change> history_;
    std::size_t cursor_ = 0;
    std::optional<std::size_t> saved_ = 0;
};

} // namespace mikumikustudio::core
