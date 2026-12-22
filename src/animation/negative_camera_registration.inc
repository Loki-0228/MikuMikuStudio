// Registration reads a float pose. Compare against what the editor actually
// displays before touching the author's higher-precision points.
bool RegisterCameraEndpoint(MMDApp& app, const Key& old, Key& row,
                            std::array<bool,kModelSlotCount>& parents) {
    sampling::Result pose;
    if (!sampling::Point(authoring::Family::Camera, old, pose)) return false;
    const auto requested = row.values;
    row = old;
    row.selected = true;
    unsigned changed = 0;
    for (unsigned i = 0; i < 11; ++i) {
        if (i == 10 && requested[9] < 0 && pose.values[9] < 0) continue;
        if (requested[i] != (i < 8 ? double(float(pose.values[i])) : pose.values[i])) changed |= 1u << i;
    }
    if (!changed) return true;
    const auto distance = float(requested[6]);
    if ((requested[8] && (!distance || !std::isfinite(-2.f / distance))) ||
        !RememberCameraParents(app, old, parents)) return false;

    if (!old.author || !old.author->Author() || old.author->Author()->Data().valueOverrides) {
        for (unsigned i = 0; i < 11; ++i)
            if (changed & (1u << i)) row.values[i] = requested[i];
        return RememberCameraParents(app, row, parents);
    }
    auto data = old.author->Author()->Data();
    for (auto& lane : data.lanes) {
        const auto i = lane.index;
        if (!(changed & (1u << i))) continue;
        auto& keys = lane.track.keys;
        // Some imported curves extend past this registration. A pose write
        // cannot safely split such a curve or replace its hidden future.
        if (keys.back().frame > row.frame) return false;
        if (keys.back().frame < row.frame) {
            if (!lane.track.discrete) return false;
            auto key = keys.back();
            key.frame = row.frame;
            keys.push_back(key);
        }
        auto& point = keys.back();
        double value = sampling::detail::ValueEndpoint(authoring::Family::Camera, i, requested);
        if (i == 10 && requested[9] < 0) value = 0;
        if (sampling::detail::GlobalBound(authoring::Family::Camera, i, value) != value) return false;
        if (!lane.preservedCameraIntervals.empty()) {
            auto& saved = lane.preservedCameraIntervals.back();
            if (saved.last == row.frame) {
                if (saved.sampleFirst != saved.sourceFirst || saved.sampleLast != saved.sourceLast ||
                    saved.sourceValueLast != point.value) return false;
                saved.geometry[3] = saved.sourceValueLast = value;
            }
        }
        point.value = value;
        row.values[i] = requested[i];
    }
    auto updated = authoring::FreezeOwned(std::move(data));
    if (changed & (1u << 6)) {
        const auto& lane = updated->Data().lanes[6];
        const auto& keys = lane.track.keys;
        if (keys.size() > 1) {
            const auto& a = keys[keys.size() - 2];
            const auto& b = keys.back();
            const bool native = lane.nativeCameraTiming &&
                (native_camera_sampling::detail::NativeGeometry(lane, keys.size() - 1) ||
                 (!lane.preservedCameraIntervals.empty() && lane.preservedCameraIntervals.back().last == b.frame));
            if (native) {
                // The raw player is bounded by its endpoint values, not by
                // the cached scalar handles. A sign change needs a scalar
                // edit if projection can be orthographic on this interval.
                if (!camera_distance::ValidOrthoDistances((std::min)(a.value,b.value),(std::max)(a.value,b.value))) {
                    const auto& mode = updated->Data().lanes[8].track.keys;
                    auto at = std::upper_bound(mode.begin(), mode.end(), a.frame,
                        [](int frame, const auto& key) { return frame < key.frame; });
                    if (at != mode.begin()) --at;
                    if (at->value) return false;
                    while (++at != mode.end() && at->frame < b.frame) if (at->value) return false;
                }
            } else {
                ValueSource source;
                source.axis = 6;
                source.complete = updated;
                if (!ValidCameraValue(source, a, b)) return false;
            }
        }
    }
    row.author = authoring::Make(authoring::Family::Camera, authoring::Mode::Authored,
                                 old.author->Native(), std::move(updated));
    if (!sampling::Point(authoring::Family::Camera, row, pose)) return false;
    for (unsigned i = 0; i < 11; ++i) {
        if (i == 10 && requested[9] < 0) continue;
        if (requested[i] != pose.values[i]) return false;
    }
    return RememberCameraParents(app, row, parents);
}
