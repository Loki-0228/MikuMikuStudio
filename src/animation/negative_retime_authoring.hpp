#pragma once
#include "negative_authoring.hpp"
#include <map>

namespace mikumikustudio::negative_frames::authoring {
// Retiming keeps each interval's normalized time/value shape. Native camera
// slices retain their frozen sampling domain and move only their display span.
inline Ptr Retime(const Ptr& source, const std::map<int, int>& frames) {
    if (!source || source->Semantics() != Mode::Authored || frames.empty()) return source;
    auto data = source->Author()->Data();
    bool changed = false;
    for (auto& lane : data.lanes) {
        const auto old = lane.track.keys;
        for (auto& key : lane.track.keys) {
            const auto found = frames.find(key.frame);
            if (found != frames.end()) { changed |= key.frame != found->second; key.frame = found->second; }
        }
        for (std::size_t i = 1; i < old.size(); ++i) {
            const auto span = std::int64_t(lane.track.keys[i].frame) - lane.track.keys[i - 1].frame;
            if (span <= 0) throw std::invalid_argument("negative retime curve collision");
            const auto previous = std::int64_t(old[i].frame) - old[i - 1].frame;
            if (span == previous) continue;
            const double ratio = double(previous) / double(span);
            lane.track.keys[i - 1].outSlope *= ratio;
            lane.track.keys[i].inSlope *= ratio;
            // Geometry rows are caches, possibly intentionally inactive. Scale
            // their per-frame slopes by the same factor; do not rebuild them.
            if (i < lane.controlGeometry.size()) {
                lane.controlGeometry[i][1] *= ratio;
                lane.controlGeometry[i][3] *= ratio;
            }
        }
        for (auto& interval : lane.preservedCameraIntervals) {
            const auto first = frames.find(interval.first), last = frames.find(interval.last);
            const auto oldSpan = std::int64_t(interval.last) - interval.first;
            if (first != frames.end()) interval.first = first->second;
            if (last != frames.end()) interval.last = last->second;
            const auto span = std::int64_t(interval.last) - interval.first;
            if (span <= 0) throw std::invalid_argument("negative retime camera interval collision");
            if (span != oldSpan) {
                const double ratio = double(oldSpan) / double(span);
                interval.geometry[2] *= ratio; interval.geometry[5] *= ratio;
            }
        }
    }
    return changed ? Make(source->FamilyKind(), source->Semantics(), source->Native(), Freeze(data)) : source;
}
}
