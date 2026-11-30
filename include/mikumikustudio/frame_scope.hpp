#pragma once

namespace mikumikustudio {
// Stored in combo item data so translating a label cannot change its scope.
enum class FrameScope {
    NamedTrack = 0,
    AllFrames,
    Display,
    SelectedBones,
    SelectedMorphs,
    AllMorphs,
    AllBones,
    Bone,
    Morph,
};

// The low byte identifies the scope. The remaining bits identify a model
// track by index even when labels are localized, duplicated, or truncated.
constexpr unsigned FrameTrackItem(FrameScope scope, unsigned index) noexcept {
    return (index << 8) | static_cast<unsigned>(scope);
}
constexpr FrameScope FrameItemScope(unsigned item) noexcept {
    return static_cast<FrameScope>(item & 0xffu);
}
constexpr unsigned FrameItemIndex(unsigned item) noexcept { return item >> 8; }
}
