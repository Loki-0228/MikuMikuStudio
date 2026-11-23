// Included by scene_host.cpp in its full-profile, private capture namespace.
namespace environment_sampling = negative_frames::sampling;
using EnvironmentValues = environment_sampling::Values;
using SignedEnvironmentKey = negative_frames::detail::Key;

constexpr std::array EnvironmentFamilies{
    environment_sampling::Family::Light, environment_sampling::Family::Shadow,
    environment_sampling::Family::Gravity};
constexpr std::array EnvironmentKinds{
    curve_host::Kind::Light, curve_host::Kind::Shadow, curve_host::Kind::Gravity};

EnvironmentValues NativeEnvironmentValues(const mdl::LightKey& key) {
    return {key.direction[0], key.direction[1], key.direction[2], key.color[0], key.color[1], key.color[2]};
}

EnvironmentValues NativeEnvironmentValues(const mdl::SelfShadowKey& key) {
    return {double(key.mode), key.distance};
}

EnvironmentValues NativeEnvironmentValues(const mdl::GravityKey& key) {
    return {key.acceleration, key.direction[0], key.direction[1], key.direction[2],
        double(key.noise), double(key.noiseEnabled)};
}

bool PackEnvironment(uint32_t track, const EnvironmentValues& values, MmsEnvironmentValuesV1& out) noexcept {
    if (!environment_sampling::detail::Finite(values)) return false;
    switch (track) {
    case MMS_ENVIRONMENT_LIGHT:
        out.light = {{float(values[0]), float(values[1]), float(values[2])},
            {float(values[3]), float(values[4]), float(values[5])}};
        return true;
    case MMS_ENVIRONMENT_SHADOW:
        if (values[0] < 0 || values[0] > 2 || std::trunc(values[0]) != values[0]) return false;
        out.shadow = {float(values[1]), uint32_t(values[0])};
        return true;
    case MMS_ENVIRONMENT_GRAVITY:
        if (values[4] < INT32_MIN || values[4] > INT32_MAX || std::trunc(values[4]) != values[4] ||
            (values[5] != 0 && values[5] != 1)) return false;
        out.gravity = {{float(values[1]), float(values[2]), float(values[3])}, float(values[0]),
            int32_t(values[4]), uint32_t(values[5])};
        return true;
    }
    return false;
}

bool InterpolateEnvironment(uint32_t track, const MmsEnvironmentMotionKeyV1& left,
    const MmsEnvironmentMotionKeyV1& right, double frame, uint32_t flags, MmsEnvironmentValuesV1& out) noexcept {
    out = left.value;
    const auto span = right.frame - left.frame;
    const auto elapsed = frame - left.frame;
    const auto fraction = elapsed / span;
    switch (track) {
    case MMS_ENVIRONMENT_LIGHT: {
        const auto nativeMix = [t = float(fraction)](float a, float b) { return t * (b - a) + a; };
        for (unsigned axis = 0; axis < 3; ++axis) {
            out.light.direction[axis] = nativeMix(left.value.light.direction[axis], right.value.light.direction[axis]);
            out.light.color[axis] = nativeMix(left.value.light.color[axis], right.value.light.color[axis]);
            if (!std::isfinite(out.light.direction[axis]) || !std::isfinite(out.light.color[axis])) return false;
        }
        return true;
    }
    case MMS_ENVIRONMENT_SHADOW:
        if (span == 1 && (flags & MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW)) {
            out.shadow.distance += float(elapsed) * (right.value.shadow.distance - left.value.shadow.distance);
        }
        return std::isfinite(out.shadow.distance);
    case MMS_ENVIRONMENT_GRAVITY: {
        const auto nativeMix = [fraction](float a, float b) { return float(double(b - a) * fraction + a); };
        const auto& a = left.value.gravity;
        const auto& b = right.value.gravity;
        const auto step = std::int64_t(b.noise) - a.noise;
        // Widen the signed subtraction and the final addition, while keeping
        // the host's truncation of the delta before it adds the lower noise.
        const auto noise = std::int64_t(a.noise) + std::int64_t(double(step) * fraction);
        out.gravity.noise = int32_t(noise);
        out.gravity.acceleration = nativeMix(a.acceleration, b.acceleration);
        if (!std::isfinite(out.gravity.acceleration)) return false;
        for (unsigned axis = 0; axis < 3; ++axis) {
            out.gravity.direction[axis] = nativeMix(a.direction[axis], b.direction[axis]);
            if (!std::isfinite(out.gravity.direction[axis])) return false;
        }
        return true;
    }
    }
    return false;
}

} // namespace

struct FrozenEnvironmentTracks {
    std::array<std::vector<SignedEnvironmentKey>, 3> negative;
    std::array<SignedEnvironmentKey, 3> zero;
    std::array<std::vector<curve_editor::Channel>, 3> positive;
    std::array<uint64_t, 3> poolIdentity{};
    std::array<std::array<uint64_t, 2>, 3> positiveAuthorStamp{};

    bool SampleTrack(uint32_t track, const std::vector<MmsEnvironmentMotionKeyV1>& keys,
        const EvaluationTime& time, uint32_t flags, MmsEnvironmentValuesV1& out) const {
        int floor = time.SignedDiscreteFrame();
        // Keep a continuous value rounded below the upcoming discrete key.
        double frame = (std::min)(time.Frame(), std::nextafter(double(floor) + 1, double(floor)));
        if (floor < 0 && !negative[track].empty()) {
            const auto& rows = negative[track];
            const auto upper = std::upper_bound(rows.begin(), rows.end(), floor,
                [](int frame, const auto& key) { return frame < key.frame; });
            const auto& lower = upper == rows.begin() ? rows.front() : *std::prev(upper);
            const auto family = EnvironmentFamilies[track];
            environment_sampling::Result result{};
            const bool sampled = frame <= lower.frame
                ? environment_sampling::Point(family, lower, result)
                : environment_sampling::Interval(family, lower, upper == rows.end() ? zero[track] : *upper, frame, result);
            return sampled && PackEnvironment(track, result.values, out);
        }
        // With no negative keys the ordinary player holds the effective frame
        // zero, including any positive override. Negative intervals themselves
        // use the raw native zero endpoint, as EvaluateGlobals does.
        frame = (std::max)(0., frame);
        floor = (std::max)(0, floor);
        if (!positive[track].empty()) {
            EnvironmentValues values{};
            return curve_host::SampleEnvironmentAuthoring(EnvironmentKinds[track], positive[track], frame, floor, values)
                && PackEnvironment(track, values, out);
        }
        const auto upper = std::upper_bound(keys.begin(), keys.end(), floor,
            [](int frame, const auto& key) { return frame < key.frame; });
        if (upper == keys.begin()) return false;
        const auto& lower = *std::prev(upper);
        if (upper == keys.end() || frame == lower.frame) {
            out = lower.value;
            return true;
        }
        return InterpolateEnvironment(track, lower, *upper, frame, flags, out);
    }

    MmsResult Sample(const EnvironmentKeys& keys, const EvaluationTime& time, uint32_t flags,
        MmsEnvironmentMotionSampleV1& out) const {
        MmsEnvironmentValuesV1 light{}, shadow{}, gravity{};
        if (!SampleTrack(MMS_ENVIRONMENT_LIGHT, keys[MMS_ENVIRONMENT_LIGHT], time, flags, light) ||
            !SampleTrack(MMS_ENVIRONMENT_SHADOW, keys[MMS_ENVIRONMENT_SHADOW], time, flags, shadow) ||
            !SampleTrack(MMS_ENVIRONMENT_GRAVITY, keys[MMS_ENVIRONMENT_GRAVITY], time, flags, gravity))
            return MMS_E_FAILED;
        out = {Header<MmsEnvironmentMotionSampleV1>(), light.light, shadow.shadow, gravity.gravity};
        return MMS_OK;
    }
};

namespace {

template<class Key> MmsResult CaptureNativeEnvironment(const Key* pool, uint32_t track,
    FrozenEnvironmentTracks& frozen, EnvironmentKeys& keys, uint64_t& bytes, uint64_t limit) {
    const auto capacity = mdl::KeyPoolCapacity(pool);
    frozen.poolIdentity[track] = mdl::KeyPoolIdentity(pool);
    if (!pool || !capacity || !frozen.poolIdentity[track]) return MMS_E_NOT_READY;
    if (pool[0].frame || pool[0].previous) return MMS_E_FAILED;
    frozen.zero[track].values = NativeEnvironmentValues(pool[0]);
    auto& rows = keys[track];
    for (size_t index = 0;;) {
        const auto& key = pool[index];
        MmsEnvironmentMotionKeyV1 record{};
        record.h = Header<MmsEnvironmentMotionKeyV1>();
        record.frame = int32_t(key.frame);
        if (key.selected) record.flags = MMS_MOTION_KEY_SELECTED;
        if (!PackEnvironment(track, NativeEnvironmentValues(key), record.value)) return MMS_E_FAILED;
        AppendMotionRecord(rows, record, bytes, limit);
        const auto next = key.next;
        if (!next) return MMS_OK;
        if (next >= capacity || pool[next].previous != index || pool[next].frame <= key.frame ||
            pool[next].frame > frame_limits::maximum) return MMS_E_FAILED;
        index = next;
    }
}

MmsResult CaptureEnvironmentMotion(MMDApp& app, uint64_t limit, EvaluationData& data, uint32_t trackMask = 7) {
    static_assert(int(negative_frames::Global::Gravity) - int(negative_frames::Global::Light) == 2);
    uint64_t bytes = 0;
    ChargeBoneMotion(bytes, 1, sizeof(EvaluationData) + sizeof(EnvironmentMotionData) +
        sizeof(FrozenEnvironmentTracks) + 384, limit);
    auto motion = std::make_shared<EnvironmentMotionData>();
    auto frozen = std::make_shared<FrozenEnvironmentTracks>();
    struct SignedCapture {
        EnvironmentMotionData& motion;
        FrozenEnvironmentTracks& frozen;
        uint64_t& bytes;
        uint64_t limit;
        uint32_t trackMask;
        bool valid = true;
    } capture{*motion, *frozen, bytes, limit, trackMask};
    negative_frames::VisitRegisteredEnvironmentKeys(app, &capture, [](void* context, const SignedEnvironmentKey& source) {
        auto& c = *static_cast<SignedCapture*>(context);
        if (!c.valid) return;
        const auto index = uint32_t(source.target - int(negative_frames::Global::Light));
        if (!(c.trackMask & (1u << index))) return;
        MmsEnvironmentMotionKeyV1 row{};
        if (source.frame < frame_limits::minimum || !PackEnvironment(index, source.values, row.value) ||
            (source.author && source.author->FamilyKind() != EnvironmentFamilies[index])) {
            c.valid = false;
            return;
        }
        row.h = Header<MmsEnvironmentMotionKeyV1>();
        row.frame = source.frame;
        if (source.selected) row.flags = MMS_MOTION_KEY_SELECTED;
        if (source.author && source.author->Semantics() == negative_frames::authoring::Mode::Authored) {
            row.flags |= MMS_ENVIRONMENT_KEY_AUTHORED;
            c.motion.info.authoredTracks |= 1u << index;
        }
        ChargeBoneMotion(c.bytes, negative_frames::authoring::RetainedBytes(source.author), 1, c.limit);
        ChargeBoneMotion(c.bytes, negative_frames::authoring::RetainedBytes(source.zeroIncoming), 1, c.limit);
        SignedEnvironmentKey detached;
        detached.frame = source.frame;
        detached.target = source.target;
        detached.values = source.values;
        detached.author = source.author;
        detached.zeroIncoming = source.zeroIncoming;
        detached.zeroIncomingFrom = source.zeroIncomingFrom;
        AppendMotionRecord(c.frozen.negative[index], detached, c.bytes, c.limit);
        AppendMotionRecord(c.motion.keys[index], row, c.bytes, c.limit);
    });
    if (!capture.valid) return MMS_E_FAILED;
    const auto less = [](const auto& a, const auto& b) { return a.frame < b.frame; };
    for (uint32_t track = 0; track < frozen->negative.size(); ++track) {
        if (!(trackMask & (1u << track))) continue;
        auto& rows = frozen->negative[track];
        std::sort(rows.begin(), rows.end(), less);
        if (std::adjacent_find(rows.begin(), rows.end(),
            [](const auto& a, const auto& b) { return a.frame == b.frame; }) != rows.end())
            return MMS_E_FAILED;
        std::sort(motion->keys[track].begin(), motion->keys[track].end(), less);
        auto& tail = motion->tails[track];
        tail = {Header<MmsEnvironmentTailInfoV1>(), track, MMS_ENVIRONMENT_CURVE_LEGACY, 0, 0};
        if (!rows.empty()) {
            tail.firstFrame = rows.back().frame;
            const auto active = negative_frames::detail::ActiveZeroIncoming(rows.back(), EnvironmentFamilies[track]);
            if (active) {
                frozen->zero[track].author = active;
                if (active->Semantics() == negative_frames::authoring::Mode::Authored) {
                    tail.mode = MMS_ENVIRONMENT_CURVE_AUTHORED;
                    motion->info.authoredTracks |= 1u << track;
                } else {
                    tail.mode = MMS_ENVIRONMENT_CURVE_NATIVE;
                }
            }
        }
    }
    if (trackMask & (1u << MMS_ENVIRONMENT_LIGHT)) {
        if (auto result = CaptureNativeEnvironment(app.LightKeys(), MMS_ENVIRONMENT_LIGHT, *frozen, motion->keys,
            bytes, limit); result != MMS_OK) return result;
    }
    if (trackMask & (1u << MMS_ENVIRONMENT_SHADOW)) {
        if (auto result = CaptureNativeEnvironment(app.ShadowKeys(), MMS_ENVIRONMENT_SHADOW, *frozen, motion->keys,
            bytes, limit); result != MMS_OK) return result;
    }
    if (trackMask & (1u << MMS_ENVIRONMENT_GRAVITY)) {
        if (auto result = CaptureNativeEnvironment(app.GravityKeys(), MMS_ENVIRONMENT_GRAVITY, *frozen, motion->keys,
            bytes, limit); result != MMS_OK) return result;
    }
    for (uint32_t track = 0; track < motion->keys.size(); ++track) {
        if (!(trackMask & (1u << track))) continue;
        frozen->positiveAuthorStamp[track] = curve_host::EnvironmentAuthoringStamp(app, EnvironmentKinds[track]);
        uint64_t authorBytes = 0;
        if (!curve_host::CaptureEnvironmentSampling(app, EnvironmentKinds[track], limit - bytes,
            frozen->positive[track], authorBytes)) return MMS_E_UNSUPPORTED;
        ChargeBoneMotion(bytes, authorBytes, 1, limit);
        if (!frozen->positive[track].empty()) {
            motion->info.authoredTracks |= 1u << track;
            for (auto& row : motion->keys[track])
                if (row.frame >= 0) row.flags |= MMS_ENVIRONMENT_KEY_AUTHORED;
        }
        if (motion->keys[track].size() > UINT32_MAX) return MMS_E_MEMORY;
        motion->info.keyCounts[track] = uint32_t(motion->keys[track].size());
    }
    motion->info.sceneGeneration = app.SceneGeneration();
    motion->info.sceneRevision = app.SceneRevision();
    if (trackMask == 7) {
        motion->sample = [frozen](const EnvironmentKeys& keys, const EvaluationTime& time, uint32_t flags,
            MmsEnvironmentMotionSampleV1& out) {
            return frozen->Sample(keys, time, flags, out);
        };
    }
    motion->tracks = std::move(frozen);
    data.retainedBytes = bytes;
    data.environmentMotion = std::move(motion);
    return MMS_OK;
}
