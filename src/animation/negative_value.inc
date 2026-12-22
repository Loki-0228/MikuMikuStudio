// Included after negative_rate.inc. Reads reuse the active owner's sorted
// index. A write replaces one immutable incoming author in common history.
namespace {
using ValueFamily = authoring::Family;
template<class T, class Selected>
bool UnmarkedChain(const T* keys, std::size_t capacity, std::size_t index, Selected selected) noexcept {
    if (!keys || index >= capacity) return false;
    for (std::size_t count = 0; count < capacity; ++count) {
        if (selected(keys[index])) return false;
        const auto next = std::size_t(keys[index].next);
        if (!next) return true;
        if (next >= capacity || keys[next].frame <= keys[index].frame) return false;
        index = next;
    }
    return false;
}

// Only this track participates in a scalar edit. Do not retain or rescan
// unrelated positive keys, physics or scale control bytes at publication.
bool ValueMarksCurrent(MMDApp& app, const State& state, const unsigned char* model, const ValueSource& value) noexcept {
    if (!value.selected && (app.CurrentFrame() <= value.pointFirst || app.CurrentFrame() > value.pointLast)) return false;
    if (model) {
        const auto& record = *mdl::Mdl(model);
        if (record.selectedBone != value.bone || !UnmarkedChain(record.boneKeys, mdl::BoneKeyCapacity(record),
                value.bone, [](const auto& key) { return key.allocated; })) return false;
    } else if (!UnmarkedChain(app.CameraKeys(), mdl::KeyPoolCapacity(app.CameraKeys()), 0,
                             [](const auto& key) { return key.selected; })) return false;
    const auto& order = state.rateOrder;
    if (!order.valid || order.generation != value.generation || order.model != model) return false;
    const int target = model ? value.bone : int(Global::Camera);
    const auto& indices = order.indices;
    auto it = std::lower_bound(indices.begin(), indices.end(), target,
        [&](auto i, int t) { return state.keys[i].target < t; });
    for (; it != indices.end() && state.keys[*it].target == target; ++it) {
        const auto& key = state.keys[*it];
        if (bool(key.selected) != (value.selected && key.frame == value.last)) return false;
    }
    return true;
}

MmsResult FindValueSegment(MMDApp& app, int bone, unsigned axis, bool positiveSelection,
                           ValueSource& source, std::size_t& left, std::size_t& right) {
    const bool camera = app.CameraMode() != 0;
    const unsigned slot = camera ? UINT32_MAX : app.SelectedModelSlot();
    const auto* model = camera || slot >= kModelSlotCount ? nullptr : app.ModelSlot(slot);
    if (camera ? bone != -1 : !model || bone < 0 || mdl::Mdl(model)->selectedBone != bone)
        return MMS_E_STALE;
    const int target = camera ? int(Global::Camera) : bone;
    const int playhead = int(app.CurrentFrame());
    const auto found = states.find(&app);
    if (found == states.end()) return !positiveSelection && playhead < 0 ? MMS_E_UNSUPPORTED : MMS_E_NOT_FOUND;
    auto& state = found->second;
    const auto& keys = state.keys;
    const auto& order = RateOrder(state, model);
    const auto begin = std::lower_bound(order.begin(), order.end(), target,
        [&](auto i, int value) { return keys[i].target < value; });
    auto end = begin;
    auto selected = order.end();
    for (; end != order.end() && keys[*end].target == target; ++end) {
        if (!keys[*end].selected) continue;
        if (positiveSelection || selected != order.end()) return MMS_E_UNSUPPORTED;
        selected = end;
    }
    const bool marked = selected != order.end();
    if (!marked && (positiveSelection || playhead >= 0)) return MMS_E_NOT_FOUND;
    if (axis >= (camera ? 8u : 3u)) return MMS_E_UNSUPPORTED;
    const auto at = marked ? selected : std::lower_bound(begin, end, playhead,
        [&](auto i, int frame) { return keys[i].frame < frame; });
    if (at == begin || at == end) return MMS_E_UNSUPPORTED;
    left = *(at - 1);
    right = *at;
    const auto& a = keys[left];
    const auto& b = keys[right];
    if (!Current(app, a) || !Current(app, b) || a.frame >= b.frame || b.frame >= 0) return MMS_E_STALE;
    source = {state.keysGeneration, slot, axis, bone, a.frame, b.frame, marked, a.frame, b.frame};
    if (camera && b.author && b.author->Author() && !b.author->Author()->Data().valueOverrides) {
        source.complete = b.author->Author();
        const auto& points = source.complete->Data().lanes[axis].track.keys;
        const auto targetFrame = marked ? b.frame : playhead;
        const auto upper = std::lower_bound(points.begin(), points.end(), targetFrame,
            [](const auto& p, int frame) { return p.frame < frame; });
        // Author lanes can start at different times. Never edit a clamped
        // region, or a segment that would also move a registered endpoint.
        if (upper == points.begin() || upper == points.end() ||
            (upper - 1)->frame < a.frame || upper->frame > b.frame) return MMS_E_UNSUPPORTED;
        source.pointFirst = (upper - 1)->frame;
        source.pointLast = upper->frame;
    } else if (axis == 6) source.orthographic = a.values[8] != 0;
    else if (axis == 7 && !(a.values[7] >= 1 && a.values[7] <= 179 && b.values[7] >= 1 && b.values[7] <= 179))
        return MMS_E_UNSUPPORTED;
    return MMS_OK;
}

// Restrict the underlying cubic to a retained sample window. Endpoints
// come from actual player samples, never from the analytic inverse. The
// two inner control vectors scale with the retained parameter span.
bool ProjectRetainedSlice(const curve_editor::NativeCameraInterval& interval,
                          animation_curve::Key& a, animation_curve::Key& b) noexcept {
    if (native_camera_sampling::SamplePreserved(interval, a.frame).value != a.value ||
        native_camera_sampling::SamplePreserved(interval, b.frame).value != b.value) return false;
    const auto& c = interval.controls;
    const double domain = double(interval.sourceLast) - interval.sourceFirst;
    const double from = (interval.sampleFirst - interval.sourceFirst) / domain;
    const double to = (interval.sampleLast - interval.sourceFirst) / domain;
    const double lo = native_curve_sample::Parameter(c[0] / 127., c[2] / 127., from);
    const double hi = native_curve_sample::Parameter(c[0] / 127., c[2] / 127., to);
    if (!(lo < hi && from < to)) return false;
    const auto delta = [&](unsigned axis, double u) {
        const double v = 1 - u;
        return (hi - lo) / 127. * (v*v*c[axis] + 2*v*u*(c[axis+2] - c[axis]) + u*u*(127 - c[axis+2]));
    };
    a.outWeight = delta(0, lo) / (to - from);
    b.inWeight = delta(0, hi) / (to - from);
    if (!(a.outWeight > 0 && b.inWeight > 0)) return false;
    const double rate = (interval.sourceValueLast - interval.sourceValueFirst) / (double(b.frame) - a.frame);
    a.outSlope = rate * delta(1, lo) / a.outWeight;
    b.inSlope = rate * delta(1, hi) / b.inWeight;
    return true;
}

// Ignore the scalar display proxy when the retained domain or raw timing
// actually drives playback. Preserve the other side in absolute value units.
MmsResult ReadCameraSegment(const ValueSource& source, animation_curve::Track& track) {
    const auto& lane = source.complete->Data().lanes[source.axis];
    const auto& points = lane.track.keys;
    const auto hi = std::lower_bound(points.begin(), points.end(), source.pointLast,
        [](const auto& p, int frame) { return p.frame < frame; });
    const auto end = std::size_t(hi - points.begin());
    track.discrete = false;
    track.keys.assign(hi - 1, hi + 1);
    auto& x = track.keys[0];
    auto& y = track.keys[1];
    if (y.interpolation == animation_curve::Interpolation::Step) return MMS_OK;
    if (y.interpolation == animation_curve::Interpolation::Linear) {
        x.outSlope = y.inSlope = (y.value - x.value) / (double(y.frame) - x.frame);
        return MMS_OK;
    }
    if (!lane.nativeCameraTiming) return MMS_OK;
    const auto& saved = lane.preservedCameraIntervals;
    const auto interval = std::lower_bound(saved.begin(), saved.end(), y.frame,
        [](const auto& item, int frame) { return item.last < frame; });
    const double span = double(y.frame) - x.frame;
    std::array<double, 4> controls;
    if (interval != saved.end() && interval->last == y.frame &&
        native_camera_sampling::detail::PreservedCurrent(lane, *interval, true)) {
        if (interval->oneFrameHold && double(interval->sourceLast) - interval->sourceFirst == 1) {
            y.interpolation = animation_curve::Interpolation::Step;
            return MMS_OK;
        }
        if (interval->sampleFirst != interval->sourceFirst || interval->sampleLast != interval->sourceLast) {
            std::string error;
            return ProjectRetainedSlice(*interval, x, y) && animation_curve::ValidateSigned(track, error) ?
                MMS_OK : MMS_E_UNSUPPORTED;
        }
        if (interval->sourceValueFirst != x.value || interval->sourceValueLast != y.value) return MMS_E_UNSUPPORTED;
        controls = interval->controls;
    } else if (native_camera_sampling::detail::NativeGeometry(lane, end)) {
        if (span == 1) {
            y.interpolation = animation_curve::Interpolation::Step;
            return MMS_OK;
        }
        controls = lane.nativeControls[end];
    } else return MMS_OK;
    if (!(controls[0] > 0 && controls[2] < 127 && controls[0] < controls[2])) return MMS_E_UNSUPPORTED;
    const double rate = (y.value - x.value) / span;
    x.outWeight = controls[0] / 127.;
    y.inWeight = (127. - controls[2]) / 127.;
    x.outSlope = rate * controls[1] / controls[0];
    y.inSlope = rate * (127. - controls[3]) / (127. - controls[2]);
    std::string error;
    return animation_curve::ValidateSigned(track, error) ? MMS_OK : MMS_E_UNSUPPORTED;
}

MmsResult ReadIncomingValue(const Key& a, const Key& b, const ValueSource& source, animation_curve::Track& track) {
    const auto axis = source.axis;
    if (source.complete) return ReadCameraSegment(source, track);
    const auto family = b.model ? ValueFamily::Bone : ValueFamily::Camera;
    if (b.author && b.author->Author()) {
        const auto& data = b.author->Author()->Data();
        if (!data.valueOverrides) return MMS_E_UNSUPPORTED;
        for (const auto& lane : data.lanes) if (lane.index == axis) {
            if (!sampling::detail::MatchesInterval(*b.author->Author(), lane, a.frame, b.frame, a.values, b.values))
                return MMS_E_UNSUPPORTED;
            track = lane.track;
            return MMS_OK;
        }
    }
    track = {};
    track.keys.resize(2);
    auto& x = track.keys[0];
    auto& y = track.keys[1];
    x.frame = a.frame;
    y.frame = b.frame;
    x.tangent = y.tangent = animation_curve::Tangent::Free;
    x.value = sampling::detail::ValueEndpoint(family, axis, a.values);
    y.value = sampling::detail::ValueEndpoint(family, axis, b.values);
    const double span = double(b.frame) - a.frame;
    const double slope = (y.value - x.value) / span;
    const bool native = b.author && (b.model ? b.author->Native().boneControlsPresent :
                                             b.author->Native().cameraControlsPresent);
    if (!native) {
        x.outSlope = y.inSlope = slope;
        y.interpolation = animation_curve::Interpolation::Linear;
    } else if (!b.model && span == 1) {
        y.interpolation = animation_curve::Interpolation::Step;
    } else {
        const auto controls = ReadRate(b.author->Native(), axis < 3 ? axis : axis < 6 ? 3 : axis - 2);
        // Vertical or crossed native handles have no lossless representation
        // as weighted scalar tangents. Leave these to the Rate editor.
        if (!controls[0] || controls[2] == 127 || controls[0] >= controls[2]) return MMS_E_UNSUPPORTED;
        x.outWeight = controls[0] / 127.0;
        y.inWeight = (127 - controls[2]) / 127.0;
        x.outSlope = slope * controls[1] / controls[0];
        y.inSlope = slope * (127 - controls[3]) / (127 - controls[2]);
        y.interpolation = animation_curve::Interpolation::Bezier;
    }
    if (b.model ? !bone_curve::ValidComponent(x.outSlope) || !bone_curve::ValidComponent(y.inSlope) :
                  std::abs(x.value) > 1e8 || std::abs(y.value) > 1e8) return MMS_E_UNSUPPORTED;
    return MMS_OK;
}

void UpdateCameraSegment(authoring::Lane& lane, const animation_curve::Track& segment) {
    auto& points = lane.track.keys;
    const auto hi = std::lower_bound(points.begin(), points.end(), segment.keys[1].frame,
        [](const auto& p, int frame) { return p.frame < frame; });
    const auto end = std::size_t(hi - points.begin());
    auto& a = points[end - 1];
    auto& b = points[end];
    const auto& x = segment.keys[0];
    const auto& y = segment.keys[1];
    a.outWeight = x.outWeight;
    a.outSlope = x.outSlope;
    a.tangent = x.tangent;
    b.inWeight = y.inWeight;
    b.inSlope = y.inSlope;
    b.tangent = y.tangent;
    b.interpolation = animation_curve::Interpolation::Bezier;
    if (!lane.nativeCameraTiming) return;
    // Keep raw bytes for round trips, but never revive this row's old
    // timing when a later edit happens to restore its proxy geometry.
    if (end < lane.controlGeometry.size()) lane.controlGeometry[end] = {-1, 0, -1, 0};
    auto& saved = lane.preservedCameraIntervals;
    const auto retained = std::lower_bound(saved.begin(), saved.end(), b.frame,
        [](const auto& item, int frame) { return item.last < frame; });
    if (retained != saved.end() && retained->last == b.frame) saved.erase(retained);
}
}

bool ValidCameraValue(const ValueSource& source, const animation_curve::Key& a,
                      const animation_curve::Key& b) noexcept {
    if (!source.complete && source.axis < 6) return true;
    if (!(std::abs(a.outSlope) <= 1e8 && std::abs(b.inSlope) <= 1e8)) return false;
    if (source.axis != 6) return true;
    // Most previews stay entirely on one side of the camera plane.
    // The convex hull then proves safety even with many projection keys.
    if (camera_distance::SafeDistanceHull(a, b)) return true;
    if (!source.complete) return !source.orthographic ||
        camera_distance::ValidOrthoDistanceSegment(a, b, a.frame, b.frame);
    // Projection switches may not coincide with a distance key. Check the
    // cubic extrema only on the parts actually sampled as orthographic.
    const auto& mode = source.complete->Data().lanes[8].track.keys;
    auto it = std::upper_bound(mode.begin(), mode.end(), a.frame,
        [](int frame, const auto& key) { return frame < key.frame; });
    bool ortho = (it == mode.begin() ? mode.front() : *std::prev(it)).value != 0;
    int from = a.frame;
    while (from < b.frame) {
        const int to = it == mode.end() ? b.frame : (std::min)(b.frame, it->frame);
        if (ortho && !camera_distance::ValidOrthoDistanceSegment(a, b, from, to)) return false;
        if (to == b.frame) break;
        ortho = (it++)->value != 0;
        from = to;
    }
    return true;
}

MmsResult ReadValue(MMDApp& app, int bone, unsigned axis, bool positiveSelection,
                    ValueSource& source, animation_curve::Track& track) noexcept {
    return plugins::Boundary([&]() -> MmsResult {
        std::size_t left, right;
        if (auto r = FindValueSegment(app, bone, axis, positiveSelection, source, left, right)) return r;
        const auto& keys = states.find(&app)->second.keys;
        if (auto r = ReadIncomingValue(keys[left], keys[right], source, track)) return r;
        source.outSlope = track.keys[0].outSlope;
        source.inSlope = track.keys[1].inSlope;
        return MMS_OK;
    });
}

MmsResult PlanValue(MMDApp& app, const ValueSource& source, const animation_curve::Track& segment,
                    std::shared_ptr<plugins::HistoryChange>& out) noexcept {
    out.reset();
    return plugins::Boundary([&]() -> MmsResult {
        std::size_t left, right;
        ValueSource live;
        if (FindValueSegment(app, source.bone, source.axis, false, live, left, right) || !(source == live))
            return MMS_E_STALE;
        auto& state = states.find(&app)->second;
        const auto& a = state.keys[left];
        const auto& b = state.keys[right];
        animation_curve::Track current;
        if (auto r = ReadIncomingValue(a, b, live, current)) return r;
        if (authoring::detail::SameCurve(current, segment)) return MMS_OK;
        std::string error;
        if (segment.keys.size() != 2 || segment.discrete || segment.keys[0].frame != source.pointFirst ||
            segment.keys[1].frame != source.pointLast ||
            segment.keys[0].value != current.keys[0].value || segment.keys[1].value != current.keys[1].value ||
            current.keys[1].interpolation == animation_curve::Interpolation::Step ||
            segment.keys[1].interpolation != animation_curve::Interpolation::Bezier ||
            !animation_curve::ValidateSigned(segment, error) ||
            !ValidCameraValue(live, segment.keys[0], segment.keys[1])) return MMS_E_ARGUMENT;
        authoring::Track data;
        data.family = b.model ? ValueFamily::Bone : ValueFamily::Camera;
        data.valueOverrides = true;
        if (b.author && b.author->Author()) data = b.author->Author()->Data();
        if (live.complete) UpdateCameraSegment(data.lanes[source.axis], segment);
        else {
            auto pos = std::lower_bound(data.lanes.begin(), data.lanes.end(), source.axis,
                [](const auto& lane, unsigned axis) { return lane.index < axis; });
            if (pos == data.lanes.end() || pos->index != source.axis) pos = data.lanes.emplace(pos);
            pos->index = source.axis;
            pos->track = segment;
        }
        const auto native = b.author ? b.author->Native() : authoring::NativeData{};
        const auto family = data.family;
        auto after = authoring::Make(family, authoring::Mode::Authored, native, authoring::FreezeOwned(std::move(data)));
        auto edit = std::make_shared<IntervalEdit>(app, source.slot, state);
        if (!ValueMarksCurrent(app, state, edit->model, source)) return MMS_E_STALE;
        if (live.complete) {
            std::array<bool, kModelSlotCount> parents{};
            if (!RememberCameraParents(app, b, parents)) return MMS_E_STALE;
            for (unsigned i = 0; i < parents.size(); ++i) if (parents[i])
                edit->parents.push_back(NegativeChange::RetainMoveOwner(app, MMS_OBJECT_MODEL, i));
        }
        edit->value = source;
        edit->patches.push_back({right, b.target, b.frame, b.values, b.author, std::move(after)});
        out = std::move(edit);
        return MMS_OK;
    });
}
