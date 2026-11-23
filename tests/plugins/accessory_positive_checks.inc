MmsResult QueryPositiveAuthoring(Probe& p) {
    static_assert(offsetof(MmsEvaluationApiV1_30, replacePositiveAccessoryMotionCurves) ==
        sizeof(MmsEvaluationApiV1_29));
    static_assert(sizeof(MmsEvaluationApiV1_30) == 672);
    struct Previous { MmsEvaluationApiV1_29 api; uint64_t canary = 91; } previous;
    const auto query = [&](uint16_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, EvaluationService, 1, minor, bytes, out);
    };
    if (query(29, sizeof(previous), &previous) != MMS_OK || previous.canary != 91 ||
        query(30, sizeof(previous.api), &previous) != MMS_E_ARGUMENT || previous.canary != 91 ||
        query(30, sizeof(p.authoring), &p.authoring) != MMS_OK || !p.authoring.replacePositiveAccessoryMotionCurves)
        return p.Fail("accessory positive negotiation did not protect 1.29 or install 1.30");
    MmsEvaluationApiV1_4 newest{}, old{};
    std::memcpy(&newest, &p.authoring, sizeof(newest));
    std::memcpy(&old, &previous.api, sizeof(old));
    MmsEvaluationCapsV1 caps{}, oldCaps{};
    if (newest.h.size != sizeof(p.authoring) || newest.h.minor != 30 || newest.context != p.base.context ||
        newest.getCapabilities(newest.context, &caps) != MMS_OK || old.getCapabilities(old.context, &oldCaps) != MMS_OK ||
        (caps.flags ^ oldCaps.flags) != MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE ||
        !(caps.flags & MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE))
        return p.Fail("accessory positive capability did not match the negotiated version");
    p.Log("accessory positive 1.30 negotiated with guarded 1.29 prefix");
    return MMS_OK;
}

template<class T> MmsSpan Span(const T* data, size_t count) {
    return {data, count, sizeof(T), 1};
}

struct PositiveEdit {
    std::array<std::array<MmsEnvironmentCurvePointV1, 3>, 10> points{};
    std::array<MmsEnvironmentCurveLaneV1, 10> lanes{};
    std::array<MmsCameraCurveParentPointV1, 3> parents{};
    MmsPositiveAccessoryCurvesV1 request{};

    explicit PositiveEdit(const SceneObjects& objects) {
        const auto point = [&](unsigned lane, size_t index, int frame, double value, uint32_t interpolation) {
            points[lane][index] = {Header<MmsEnvironmentCurvePointV1>(), frame, interpolation, value,
                0, 0, 1. / 3, 1. / 3};
        };
        constexpr std::array<double, 10> zero{10, 2, 3, .125, .25, -.5, 2, .9, 1, 0};
        constexpr std::array<int, 10> last{12, 0, 0, 4, 0, 0, 8, 10, 3, 7};
        constexpr std::array<double, 10> end{-4, 2, 3, .625, .25, -.5, 6, .4, 0, 1};
        for (unsigned lane = 0; lane < lanes.size(); ++lane) {
            const auto interpolation = lane >= 8 ? MMS_ENVIRONMENT_CURVE_STEP : MMS_ENVIRONMENT_CURVE_LINEAR;
            point(lane, 0, 0, zero[lane], interpolation);
            size_t count = 1;
            if (lane == 0) point(lane, count++, 6, 32, MMS_ENVIRONMENT_CURVE_BEZIER);
            if (last[lane]) point(lane, count++, last[lane], end[lane], interpolation);
            lanes[lane] = {Header<MmsEnvironmentCurveLaneV1>(), lane, 0, Span(points[lane].data(), count)};
        }
        parents[0] = {Header<MmsCameraCurveParentPointV1>(), 0, MMS_ACCESSORY_MOTION_PARENT_BONE, objects.model, objects.bones[1]};
        parents[1] = {Header<MmsCameraCurveParentPointV1>(), 5, MMS_ACCESSORY_MOTION_PARENT_BONE, objects.model, objects.bones[0]};
        parents[2] = {Header<MmsCameraCurveParentPointV1>(), 9, MMS_ACCESSORY_MOTION_PARENT_NONE, {}, {}};
        request = {Header<MmsPositiveAccessoryCurvesV1>(), 0, 0, Span(lanes.data(), lanes.size()),
            Span(parents.data(), parents.size())};
    }

    static MmsPositiveAccessoryCurvesV1 Remove() {
        return {Header<MmsPositiveAccessoryCurvesV1>(), MMS_ACCESSORY_POSITIVE_CURVE_REMOVE, 0,
            Span<MmsEnvironmentCurveLaneV1>(nullptr, 0), Span<MmsCameraCurveParentPointV1>(nullptr, 0)};
    }
};

MmsResult WritePositive(const Probe& p, MmsHandle source, const MmsPositiveAccessoryCurvesV1& request) {
    return p.authoring.replacePositiveAccessoryMotionCurves(p.base.context, source, &request);
}

MmsResult CheckLivePosition(const Probe& p, float expected) {
    using GetPosition = float (__cdecl*)(int);
    const auto address = GetProcAddress(GetModuleHandleW(nullptr), "ExpGetAcsX");
    GetPosition read{};
    static_assert(sizeof(address) == sizeof(read));
    std::memcpy(&read, &address, sizeof(read));
    if (!read) return p.Fail("native accessory position export missing");
    const auto value = read(0);
    if (Near(value, expected)) return MMS_OK;
    char message[160];
    std::snprintf(message, sizeof(message), "accessory live X at negative playhead: received %g, expected %g",
        double(value), double(expected));
    return p.Fail(message);
}

constexpr ExpectedPose EditedZero{10, .125, 2, .9, 1, 0, 1};
constexpr ExpectedPose SignedKey{-10, .25, 4, .5, 0, 1, -1};
constexpr ExpectedPose OriginalZero{0, 0, 1, 1, 1, 0, -1};

MmsResult CheckSigned(const Probe& p, MmsHandle source, const SceneObjects& objects, bool edited,
                      double registeredZeroOpacity = .9) {
    if (const auto status = CheckSample(p, source, objects, {-6, 30}, {-2, .5, 3, .75, 0, 1, 1})) return status;
    if (const auto status = CheckSample(p, source, objects, {-4, 30}, SignedKey)) return status;
    const auto terminal = edited ? ExpectedPose{0, .1875, 3, (.5 + registeredZeroOpacity) / 2, 0, 1, -1}
                                  : ExpectedPose{-5, .125, 2.5, .75, 0, 1, -1};
    return CheckSample(p, source, objects, {-2, 30}, terminal);
}

MmsResult CheckOriginalPositive(const Probe& p, MmsHandle source, const SceneObjects& objects) {
    if (const auto status = CheckSigned(p, source, objects, false)) return status;
    if (const auto status = CheckSample(p, source, objects, {0, 30}, OriginalZero)) return status;
    return CheckSample(p, source, objects, {4, 30}, {40, Pi / 2, 1.8, .8, 0, 1, 0});
}

double PmmOpacity(double opacity, unsigned saves) {
    // The native PMM byte truncates float opacity to hundredths on each save.
    for (unsigned i = 0; i < saves; ++i)
        opacity = static_cast<float>(static_cast<int>(static_cast<double>(static_cast<float>(opacity)) * 100)) / 100.f;
    return opacity;
}

MmsResult CheckEditedPositive(const Probe& p, MmsHandle source, const SceneObjects& objects, bool authored,
                              bool signedRows, unsigned mirrorSaves = 0) {
    constexpr std::array<int, 12> frames{-8, -4, 0, 3, 4, 5, 6, 7, 8, 9, 10, 12};
    constexpr std::array<ExpectedPose, frames.size()> expected{{
        {-24, -.75, 2, .25, 1, 0, 0}, SignedKey, EditedZero, {21, .5, 3.5, .75, 0, 0, 1},
        {10 + 22 * (20. / 27), .625, 4, .7, 0, 0, 1}, {820. / 27, .625, 4.5, .65, 0, 0, 0},
        {32, .625, 5, .6, 0, 0, 0}, {26, .625, 5.5, .55, 0, 1, 0},
        {20, .625, 6, .5, 0, 1, 0}, {14, .625, 6, .45, 0, 1, -1},
        {8, .625, 6, .4, 0, 1, -1}, {-4, .625, 6, .4, 0, 1, -1},
    }};
    const auto raw = [&](size_t index) {
        auto pose = expected[index];
        if (index >= 2) pose.opacity = PmmOpacity(pose.opacity, mirrorSaves);
        return pose;
    };
    const auto exact = [&](size_t index) { return authored ? expected[index] : raw(index); };
    const size_t skip = signedRows ? 0 : 2;
    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto status = p.api.describeAccessoryMotion(p.base.context, source, &info)) return status;
    if (!HeaderValid<MmsAccessoryMotionSourceInfoV1>(info.h) || !Equal(info.object, objects.accessory) ||
        info.keyCount != frames.size() - skip) return p.Fail("accessory native registration mirror is not the lane frame union");
    std::array<MmsAccessoryMotionKeyV1, frames.size()> rows{};
    if (const auto status = p.api.readAccessoryMotionKeys(p.base.context, source, 0, info.keyCount, rows.data())) return status;
    for (size_t i = skip; i < frames.size(); ++i) {
        const auto& row = rows[i - skip];
        const auto flags = frames[i] < 0 || frames[i] == 10 ? MMS_MOTION_KEY_SELECTED : 0u;
        if (!HeaderValid<MmsAccessoryMotionKeyV1>(row.h) || row.frame != frames[i] || row.flags != flags ||
            !Matches(objects, row.pose, raw(i))) {
            char message[240];
            std::snprintf(message, sizeof(message), "accessory mirror frame %d: got frame=%d x=%g opacity=%g flags=%u",
                frames[i], row.frame, double(row.pose.position[0]), double(row.pose.opacity), row.flags);
            return p.Fail(message);
        }
    }
    if (const auto status = CheckSample(p, source, objects, {0, 30}, exact(2))) return status;
    if (const auto status = CheckSample(p, source, objects, {3, 60},
            {authored ? 13.4375 : 10., authored ? .3125 : .125, 2.75,
                authored ? .825 : (raw(2).opacity + raw(3).opacity) / 2, 1, 0, 1})) return status;
    if (const auto status = CheckSample(p, source, objects, {5 * Large - 1, 30 * Large},
            {authored ? 820. / 27 : 10 + 22 * (20. / 27), .625, 4.5, exact(5).opacity, 0, 0, 1})) return status;
    if (const auto status = CheckSample(p, source, objects, {5, 30}, exact(5))) return status;
    if (const auto status = CheckSample(p, source, objects, {9, 30}, exact(9))) return status;
    return signedRows ? CheckSigned(p, source, objects, true, raw(2).opacity)
                      : CheckSample(p, source, objects, {-2, 30}, exact(2));
}

MmsResult RejectPositive(Probe& p) {
    if (p.projectOpens != 1) return MMS_E_NOT_READY;
    if (const auto status = p.ReadScene(p.first, false)) return status;
    if (const auto status = p.Capture(p.first.accessory, p.original.handle)) return status;
    if (const auto status = CheckOriginalPositive(p, p.original.handle, p.first)) return status;
    if (const auto status = p.api.describeAccessoryMotion(p.base.context, p.original.handle, &p.originalInfo)) return status;
    if (const auto status = CheckLivePosition(p, -5)) return status;
    PositiveEdit edit(p.first);
    auto rejected = [&](MmsResult expected, const char* label) {
        const auto result = WritePositive(p, p.original.handle, edit.request);
        if (result == expected) return true;
        char message[160];
        std::snprintf(message, sizeof(message), "accessory positive %s returned %d, expected %d", label, result, expected);
        p.Log(message);
        return false;
    };
    edit.points[9][0].frame = 1;
    if (!rejected(MMS_E_ARGUMENT, "late lane missing zero")) return MMS_E_FAILED;
    edit.points[9][0].frame = 0;
    edit.request.flags = MMS_ACCESSORY_POSITIVE_CURVE_REMOVE;
    if (!rejected(MMS_E_ARGUMENT, "remove with authored payload")) return MMS_E_FAILED;
    edit.request.flags = 0;
    const auto bone = edit.parents[1].parentBone;
    edit.parents[1].parentBone = {UINT64_MAX, UINT64_MAX};
    if (!rejected(MMS_E_NOT_FOUND, "unknown BIND bone")) return MMS_E_FAILED;
    edit.parents[1].parentBone = bone;
    ++edit.parents[1].parentModel.generation;
    if (!rejected(MMS_E_STALE, "old parent generation")) return MMS_E_FAILED;
    --edit.parents[1].parentModel.generation;
    MmsResult worker = MMS_OK;
    std::thread thread([&] { worker = WritePositive(p, p.original.handle, edit.request); });
    thread.join();
    if (worker != MMS_E_THREAD) return p.Fail("worker accepted a positive accessory edit");
    Lease current{p.base};
    if (const auto status = p.Capture(p.first.accessory, current.handle)) return status;
    MmsAccessoryMotionSourceInfoV1 untouched{};
    if (const auto status = p.api.describeAccessoryMotion(p.base.context, current.handle, &untouched)) return status;
    if (untouched.sceneRevision != p.originalInfo.sceneRevision)
        return p.Fail("rejected accessory edit changed the current scene revision");
    if (const auto status = CheckOriginalPositive(p, current.handle, p.first)) return status;
    p.Log("accessory positive 1.30 rejected invalid lanes BIND and worker mutations atomically");
    return MMS_OK;
}

MmsResult CheckPositiveStage(Probe& p, unsigned stage) {
    if (stage == 1) return RejectPositive(p);
    if (stage < 2 || stage > 14) return MMS_E_ARGUMENT;
    const auto opens = stage <= 8 ? 1u : stage <= 10 ? 2u : stage == 11 ? 3u : stage <= 13 ? 4u : 5u;
    if (p.projectOpens != opens) return MMS_E_NOT_READY;
    SceneObjects objects{};
    Lease source{p.base};
    if (const auto status = p.ReadScene(objects, false)) return status;
    if (const auto status = p.Capture(objects.accessory, source.handle)) return status;
    const bool signedRows = stage <= 11;
    const bool authored = stage == 2 || stage == 4 || stage == 6 || stage == 8 || stage == 9 || stage == 12;
    const unsigned mirrorSaves = stage == 11 ? 2 : stage == 9 || stage == 10 || stage == 14 ? 1 : 0;
    if (stage == 2 || stage == 12) {
        if (stage == 12) {
            if (const auto status = CheckSample(p, source.handle, objects, {-2, 30}, OriginalZero)) return status;
            if (const auto status = CheckLivePosition(p, 0)) return status;
        }
        PositiveEdit edit(objects);
        if (const auto status = WritePositive(p, source.handle, edit.request)) return status;
        if (WritePositive(p, source.handle, edit.request) != MMS_E_STALE)
            return p.Fail("replaying a replacement using its old accessory source was not rejected");
        if (const auto status = source.Close()) return status;
        if (const auto status = p.Capture(objects.accessory, source.handle)) return status;
        if (stage == 2 && p.base.retain(p.base.context, source.handle, &p.authoredPositive.handle) != MMS_OK)
            return p.Fail("could not retain the edited accessory track for later scene replacement");
    } else if (stage == 3 || stage == 10 || stage == 13) {
        const auto remove = PositiveEdit::Remove();
        if (const auto status = WritePositive(p, source.handle, remove)) return status;
        if (const auto status = source.Close()) return status;
        if (const auto status = p.Capture(objects.accessory, source.handle)) return status;
    }
    if (stage == 5) {
        if (const auto status = CheckOriginalPositive(p, source.handle, objects)) return status;
    } else if (const auto status = CheckEditedPositive(p, source.handle, objects, authored, signedRows, mirrorSaves)) {
        return status;
    }
    if (const auto status = CheckLivePosition(p, stage == 5 ? -5.f : signedRows ? 0.f : 10.f)) return status;

    if (stage >= 9) {
        const auto remove = PositiveEdit::Remove();
        if (!Equal(objects.accessory.id, p.first.accessory.id) || objects.accessory.generation == p.first.accessory.generation ||
            !Equal(objects.bones[0], p.first.bones[0]) || !Equal(objects.bones[1], p.first.bones[1]) ||
            WritePositive(p, p.authoredPositive.handle, remove) != MMS_E_STALE)
            return p.Fail("accessory project reopen did not retain BIND ids and retire the stale writer");
    }
    if (const auto status = CheckOriginalPositive(p, p.original.handle, p.first)) return status;
    if (const auto status = CheckEditedPositive(p, p.authoredPositive.handle, p.first, true, true)) return status;
    switch (stage) {
    case 2: p.Log("accessory positive 1.30 updated live signed playhead and retained registered negative authors"); break;
    case 3: p.Log("accessory positive 1.30 removed authored curves and retained their native registration mirror"); break;
    case 6: p.Log("accessory positive 1.30 ordinary undo and redo restored authored and native layers"); break;
    case 9: p.Log("accessory positive 1.30 reopened authored curves and rejected the retained stale writer"); break;
    case 11: p.Log("accessory positive 1.30 reopened the native mirror and preserved negative authors"); break;
    case 14: p.Log("accessory positive 1.30 held effective zero without negative registrations through save and reopen"); break;
    default: break;
    }
    return MMS_OK;
}
