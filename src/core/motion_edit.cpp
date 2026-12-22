#include "motion_edit.hpp"
#include "evaluate.hpp"
#include "mikumikustudio/frame_limits.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::core {
namespace {

bool ValidName(const std::u32string& name) {
    return !name.empty() && std::all_of(name.begin(), name.end(), [](char32_t c) {
        return c && c <= 0x10ffff && (c < 0xd800 || c > 0xdfff);
    });
}

bool ValidKey(const BoneKey& key) {
    if (key.frame > frame_limits::maximum) return false;
    for (float v : key.translation) if (!std::isfinite(v)) return false;
    for (auto point : key.interpolation) if (point > 127) return false;
    float norm = 0;
    for (float v : key.rotation) norm += v * v;
    return std::isfinite(norm) && norm >= 1.e-16f;
}

} // namespace

MotionEdit::MotionEdit(Motion motion) : motion_(std::move(motion)) {
    // The decoder orders and deduplicates keys. Preserve the same search
    // invariant when callers construct a motion directly.
    for (const auto& track : motion_.bones)
        for (std::size_t i = 1; i < track.keys.size(); ++i)
            if (track.keys[i - 1].frame >= track.keys[i].frame)
                throw std::invalid_argument("bone keys must be strictly increasing");
}

std::size_t MotionEdit::Find(const std::u32string& name) const {
    const auto& tracks = motion_.bones;
    const auto it = std::find_if(tracks.begin(), tracks.end(), [&](const auto& t) { return t.name == name; });
    return static_cast<std::size_t>(it - tracks.begin());
}

BoneKey MotionEdit::Sample(const std::u32string& name, std::uint32_t frame) const {
    if (frame > frame_limits::maximum) throw std::out_of_range("invalid bone frame");
    const auto track = Find(name);
    if (track == motion_.bones.size()) return SampleBoneTrack({}, frame);
    return SampleBoneTrack(motion_.bones[track].keys, frame);
}

void MotionEdit::Apply(const Change& change) {
    if (!change.addedTrack.empty()) {
        motion_.bones.push_back({change.addedTrack, {change.after}});
        return;
    }
    auto& keys = motion_.bones[change.track].keys;
    if (change.before) keys[change.index] = change.after;
    else keys.insert(keys.begin() + change.index, change.after);
}

bool MotionEdit::Set(const std::u32string& name, const BoneKey& key) {
    if (!ValidName(name) || !ValidKey(key)) return false;
    Change change{Find(name), 0, {}, {}, key};
    if (change.track == motion_.bones.size()) {
        change.addedTrack = name;
    } else {
        const auto& keys = motion_.bones[change.track].keys;
        const auto it = std::lower_bound(keys.begin(), keys.end(), key.frame,
            [](const BoneKey& a, std::uint32_t frame) { return a.frame < frame; });
        change.index = static_cast<std::size_t>(it - keys.begin());
        if (it != keys.end() && it->frame == key.frame) {
            if (it->translation == key.translation && it->rotation == key.rotation) return false;
            change.before = *it;
            change.after.physics = it->physics;
            change.after.interpolation = it->interpolation;
        }
    }

    // Leave the previous branch available until both allocations succeed.
    history_.push_back(std::move(change));
    try {
        Apply(history_.back());
    } catch (...) {
        history_.pop_back();
        throw;
    }
    if (cursor_ + 1 < history_.size()) {
        if (saved_ && *saved_ > cursor_) saved_.reset();
        history_[cursor_] = std::move(history_.back());
        history_.resize(cursor_ + 1);
    }
    ++cursor_;
    return true;
}

bool MotionEdit::Undo() {
    if (!CanUndo()) return false;
    const auto& change = history_[--cursor_];
    if (!change.addedTrack.empty()) {
        motion_.bones.pop_back();
    } else {
        auto& keys = motion_.bones[change.track].keys;
        if (change.before) keys[change.index] = *change.before;
        else keys.erase(keys.begin() + change.index);
    }
    return true;
}

bool MotionEdit::Redo() {
    if (!CanRedo()) return false;
    Apply(history_[cursor_]);
    ++cursor_;
    return true;
}

} // namespace mikumikustudio::core
