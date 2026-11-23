MmsResult QueryTail(Probe& p) {
    using Latest = MmsEvaluationApiV1_31;
    static_assert(offsetof(Latest, describeAccessoryTail) == sizeof(MmsEvaluationApiV1_30));
    static_assert(offsetof(Latest, replaceAccessoryTailCurves) == 680 && sizeof(Latest) == 688);
    struct Previous { MmsEvaluationApiV1_30 api; uint64_t guard = 91; } previous;
    const auto query = [&](uint16_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, EvaluationService, 1, minor, bytes, out);
    };
    if (query(30, sizeof(previous), &previous) != MMS_OK || previous.guard != 91 ||
        query(31, sizeof(previous.api), &previous) != MMS_E_ARGUMENT || previous.guard != 91 ||
        query(31, sizeof(p.tail), &p.tail) != MMS_OK || !p.tail.describeAccessoryTail ||
        !p.tail.replaceAccessoryTailCurves)
        return p.Fail("accessory tail negotiation did not preserve the guarded 1.30 prefix");
    MmsEvaluationApiV1_4 latest{}, old{};
    std::memcpy(&latest, &p.tail, sizeof(latest));
    std::memcpy(&old, &previous.api, sizeof(old));
    MmsEvaluationCapsV1 caps{}, oldCaps{};
    if (latest.h.size != sizeof(p.tail) || latest.h.minor != 31 || latest.context != p.base.context ||
        latest.getCapabilities(latest.context, &caps) != MMS_OK || old.getCapabilities(old.context, &oldCaps) != MMS_OK ||
        (caps.flags ^ oldCaps.flags) != MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE ||
        !(caps.flags & MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE))
        return p.Fail("accessory tail capability disagrees with the negotiated 1.30 and 1.31 tables");
    p.Log("accessory tail 1.31 negotiated with guarded 1.30 prefix");
    return MMS_OK;
}

template<class T> MmsSpan Span(const T* data, size_t count) { return {data, count, sizeof(T), 1}; }

struct TailEdit {
    std::array<std::array<MmsEnvironmentCurvePointV1, 3>, 10> points{};
    std::array<MmsEnvironmentCurveLaneV1, 10> lanes{};
    std::array<MmsCameraCurveParentPointV1, 3> parents{};
    MmsAccessoryTailEditV1 request{};

    explicit TailEdit(const SceneObjects& objects, int first = -4) {
        constexpr std::array<std::array<double, 10>, 3> values{{
            {20, 2, 3, -.25, .25, -.5, 2, .25, 1, 0},
            {32, 2, 3,  .25, .25, -.5, 3, .50, 0, 1},
            {44, 2, 3,  .75, .25, -.5, 4, .75, 1, 0},
        }};
        const std::array frames{first, first / 2, 0};
        for (uint32_t lane = 0; lane < lanes.size(); ++lane) {
            for (size_t i = 0; i < frames.size(); ++i) {
                const uint32_t mode = lane >= 8 ? MMS_ENVIRONMENT_CURVE_STEP :
                    lane == 0 && i == 1 ? MMS_ENVIRONMENT_CURVE_BEZIER : MMS_ENVIRONMENT_CURVE_LINEAR;
                points[lane][i] = {Header<MmsEnvironmentCurvePointV1>(), frames[i], mode, values[i][lane],
                    0, 0, 1. / 3, 1. / 3};
            }
            lanes[lane] = {Header<MmsEnvironmentCurveLaneV1>(), lane, 0, Span(points[lane].data(), frames.size())};
        }
        parents[0] = {Header<MmsCameraCurveParentPointV1>(), first, MMS_ACCESSORY_MOTION_PARENT_BONE,
            objects.model, objects.bones[0]};
        parents[1] = {Header<MmsCameraCurveParentPointV1>(), first / 2, MMS_ACCESSORY_MOTION_PARENT_BONE,
            objects.model, objects.bones[1]};
        parents[2] = {Header<MmsCameraCurveParentPointV1>(), 0, MMS_ACCESSORY_MOTION_PARENT_BONE,
            objects.model, objects.bones[0]};
        request = {Header<MmsAccessoryTailEditV1>(), MMS_ACCESSORY_CURVE_AUTHORED, 0,
            Span(lanes.data(), lanes.size()), Span(parents.data(), parents.size())};
    }

    static MmsAccessoryTailEditV1 Mode(uint32_t mode) {
        return {Header<MmsAccessoryTailEditV1>(), mode, 0,
            Span<MmsEnvironmentCurveLaneV1>(nullptr, 0), Span<MmsCameraCurveParentPointV1>(nullptr, 0)};
    }
};

MmsResult WriteTail(const Probe& p, MmsHandle source, const MmsAccessoryTailEditV1& request) {
    return p.tail.replaceAccessoryTailCurves(p.base.context, source, &request);
}

bool TailInfoMatches(const MmsAccessoryTailInfoV1& info, uint32_t mode, int frame) {
    return HeaderValid<MmsAccessoryTailInfoV1>(info.h) && info.mode == mode && info.firstFrame == frame;
}

MmsResult DescribeTail(const Probe& p, MmsHandle source, uint32_t mode, int first) {
    MmsAccessoryTailInfoV1 info{};
    if (const auto status = p.tail.describeAccessoryTail(p.base.context, source, &info)) return status;
    if (TailInfoMatches(info, mode, first)) return MMS_OK;
    char message[210];
    std::snprintf(message, sizeof(message), "accessory tail info first=%d mode=%u, expected first=%d mode=%u",
        info.firstFrame, info.mode, first, mode);
    return p.Fail(message);
}

MmsResult CheckLiveTailX(const Probe& p, double expected) {
    using GetPosition = float (__cdecl*)(int);
    const auto address = GetProcAddress(GetModuleHandleW(nullptr), "ExpGetAcsX");
    GetPosition read{};
    static_assert(sizeof(address) == sizeof(read));
    std::memcpy(&read, &address, sizeof(read));
    if (!read) return p.Fail("accessory live position export missing");
    const auto x = read(0);
    if (Near(x, expected)) return MMS_OK;
    char message[140];
    std::snprintf(message, sizeof(message), "accessory live X at frame -2 is %g, expected %g", double(x), expected);
    return p.Fail(message);
}

constexpr ExpectedPose FirstSigned{-24, -.75, 2, .25, 1, 0, 0};
constexpr ExpectedPose HalfSigned{-2, .5, 3, .75, 0, 1, 1};
constexpr ExpectedPose LastSigned{-10, .25, 4, .5, 0, 1, -1};
constexpr ExpectedPose ZeroPose{0, 0, 1, 1, 1, 0, -1};
constexpr ExpectedPose Inserted{20, .25, 4, .5, 0, 1, -1};
constexpr ExpectedPose AuthoredMid{32, .25, 3, .5, 0, 1, 1};
constexpr ExpectedPose NativeMid{-10, .25, 2.5, .75, 0, 1, -1};
constexpr ExpectedPose LegacyMid{-5, .125, 2.5, .75, 0, 1, -1};

MmsResult ReadAndCheckRegistered(const Probe& p, MmsHandle source, const SceneObjects& objects, int first,
    MmsAccessoryMotionSourceInfoV1& info) {
    struct Key { int frame; uint32_t flags; ExpectedPose pose; };
    constexpr std::array<Key, 6> keys{{
        {-8, MMS_MOTION_KEY_SELECTED, FirstSigned},
        {-4, MMS_MOTION_KEY_SELECTED, LastSigned},
        {-1, 0, Inserted},
        {0, 0, ZeroPose},
        {10, MMS_MOTION_KEY_SELECTED, {10, .5, 3, .5, 0, 1, 1}},
        {11, 0, {11, 1, 5, .25, 1, 0, -1}},
    }};
    if (const auto status = p.api.describeAccessoryMotion(p.base.context, source, &info)) return status;
    const auto count = uint32_t(first == 0 ? 3 : first == -1 ? 6 : 5);
    if (!HeaderValid<MmsAccessoryMotionSourceInfoV1>(info.h) || !Equal(info.object, objects.accessory) ||
        info.keyCount != count || !info.captureId || !info.sceneGeneration)
        return p.Fail("accessory tail changed registered count or captured identity");
    std::array<MmsAccessoryMotionKeyV1, keys.size()> rows{};
    if (const auto status = p.api.readAccessoryMotionKeys(p.base.context, source, 0, count, rows.data())) return status;
    size_t index = 0;
    for (const auto& key : keys) {
        if ((first == 0 && key.frame < 0) || (first != -1 && key.frame == -1)) continue;
        const auto& row = rows[index++];
        if (row.frame != key.frame || row.flags != key.flags || !Matches(objects, row.pose, key.pose)) {
            char message[220];
            std::snprintf(message, sizeof(message), "accessory tail registration index %zu frame=%d flags=%u x=%g",
                index - 1, row.frame, row.flags, double(row.pose.position[0]));
            return p.Fail(message);
        }
    }
    return MMS_OK;
}

MmsResult CheckTailState(const Probe& p, MmsHandle source, const SceneObjects& objects, uint32_t mode, int first,
    MmsAccessoryMotionSourceInfoV1& info) {
    if (const auto status = DescribeTail(p, source, mode, first)) return status;
    if (const auto status = ReadAndCheckRegistered(p, source, objects, first, info)) return status;
    if (const auto status = CheckSample(p, source, objects, {0, 1}, ZeroPose)) return status;
    if (const auto status = CheckSample(p, source, objects, {4, 30}, {40, Pi / 2, 1.8, .8, 0, 1, 0})) return status;
    if (first == 0) return CheckSample(p, source, objects, {-2, 30}, ZeroPose);
    if (const auto status = CheckSample(p, source, objects, {-6, 30}, HalfSigned)) return status;
    if (const auto status = CheckSample(p, source, objects, {-4, 30}, LastSigned)) return status;
    if (first == -1) {
        if (const auto status = CheckSample(p, source, objects, {-1, 30}, Inserted)) return status;
        return CheckSample(p, source, objects, {-2, 30}, {10, .25, 4, .5, 0, 1, -1});
    }
    if (mode == MMS_ACCESSORY_CURVE_NATIVE) return CheckSample(p, source, objects, {-2, 30}, NativeMid);
    if (mode == MMS_ACCESSORY_CURVE_LEGACY) return CheckSample(p, source, objects, {-2, 30}, LegacyMid);

    if (const auto status = CheckSample(p, source, objects, {-7, 60}, {21.875, -.125, 2.25, .3125, 1, 0, 0}))
        return status;
    if (const auto status = CheckSample(p, source, objects, {-2 * Large - 1, 30 * Large}, {32, .25, 3, .5, 1, 0, 0}))
        return status;
    if (const auto status = CheckSample(p, source, objects, {-2, 30}, AuthoredMid)) return status;
    return CheckSample(p, source, objects, {-1, 30 * Large}, {44, .75, 4, .75, 0, 1, 1});
}

MmsResult FreshTail(const Probe& p, Lease& source, SceneObjects& objects) {
    if (const auto status = p.ReadScene(objects, false)) return status;
    return p.Capture(objects.accessory, source.handle);
}

MmsResult CheckFrozenTails(const Probe& p) {
    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto status = CheckTailState(p, p.original.handle, p.first, MMS_ACCESSORY_CURVE_LEGACY, -4, info))
        return status;
    if (info.captureId != p.originalInfo.captureId || info.sceneRevision != p.originalInfo.sceneRevision)
        return p.Fail("frozen original source identity changed");
    return p.authoredTail.handle ?
        CheckTailState(p, p.authoredTail.handle, p.first, MMS_ACCESSORY_CURVE_AUTHORED, -4, info) : MMS_OK;
}

MmsResult RejectTail(Probe& p) {
    if (const auto status = FreshTail(p, p.original, p.first)) return status;
    if (const auto status = CheckTailState(p, p.original.handle, p.first, MMS_ACCESSORY_CURVE_LEGACY, -4, p.originalInfo))
        return status;
    TailEdit edit(p.first);
    const auto reject = [&](MmsResult expected, const char* label) {
        const auto actual = WriteTail(p, p.original.handle, edit.request);
        if (actual == expected) return true;
        char message[180];
        std::snprintf(message, sizeof(message), "accessory tail %s returned %d, expected %d", label, actual, expected);
        p.Log(message);
        return false;
    };
    edit.points[9][2].frame = -1;
    if (!reject(MMS_E_ARGUMENT, "late lane missing zero")) return MMS_E_FAILED;
    edit.points[9][2].frame = 0;
    edit.request.mode = MMS_ACCESSORY_CURVE_NATIVE;
    if (!reject(MMS_E_ARGUMENT, "native mode carrying authored spans")) return MMS_E_FAILED;
    edit.request.mode = MMS_ACCESSORY_CURVE_AUTHORED;
    edit.request.reserved = 1;
    if (!reject(MMS_E_ARGUMENT, "unknown reserved field")) return MMS_E_FAILED;
    edit.request.reserved = 0;
    edit.parents[1].parentBone = {UINT64_MAX, UINT64_MAX};
    if (!reject(MMS_E_NOT_FOUND, "unknown hidden BIND bone")) return MMS_E_FAILED;
    edit.parents[1].parentBone = p.first.bones[1];
    ++edit.parents[1].parentModel.generation;
    if (!reject(MMS_E_STALE, "stale hidden BIND target")) return MMS_E_FAILED;
    --edit.parents[1].parentModel.generation;
    MmsAccessoryTailInfoV1 workerInfo{}, canary{Header<MmsAccessoryTailInfoV1>(), 42, 72};
    const auto before = canary;
    MmsResult read = MMS_E_FAILED, write = MMS_OK;
    std::thread worker([&] {
        read = p.tail.describeAccessoryTail(p.base.context, p.original.handle, &workerInfo);
        write = WriteTail(p, p.original.handle, edit.request);
    });
    worker.join();
    if (read != MMS_OK || write != MMS_E_THREAD || !TailInfoMatches(workerInfo, MMS_ACCESSORY_CURVE_LEGACY, -4) ||
        p.tail.describeAccessoryTail(p.base.context, 0, &canary) == MMS_OK ||
        std::memcmp(&before, &canary, sizeof(canary)))
        return p.Fail("accessory tail worker read/write or failure output contract failed");
    Lease fresh{p.base};
    SceneObjects objects{};
    if (const auto status = FreshTail(p, fresh, objects)) return status;
    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto status = CheckTailState(p, fresh.handle, objects, MMS_ACCESSORY_CURVE_LEGACY, -4, info))
        return status;
    if (info.sceneRevision != p.originalInfo.sceneRevision) return p.Fail("rejected tail writes changed scene revision");
    if (const auto status = CheckLiveTailX(p, LegacyMid.x)) return status;
    p.Log("accessory tail 1.31 rejected invalid late rows stale BIND and worker writes atomically");
    return MMS_OK;
}

MmsResult ChangeTailTopology(const Probe& p, MmsHandle source, bool insert) {
    const MmsAccessoryMotionKeyV1 key{Header<MmsAccessoryMotionKeyV1>(), -1, 0,
        {Header<MmsAccessoryMotionPoseV1>(), {20, 2, 3}, {.25f, .25f, -.5f}, 4, .5f, 0, 1,
            MMS_ACCESSORY_MOTION_PARENT_NONE, 0, {}, {}}};
    const MmsAccessoryMotionReplaceV1 edit{Header<MmsAccessoryMotionReplaceV1>(), -1, -1,
        Span(insert ? &key : nullptr, insert ? 1u : 0u)};
    return p.tail.base.base.base.replaceAccessoryMotionRange(p.base.context, source, &edit);
}

MmsResult CheckTailStage(Probe& p, unsigned stage) {
    if (!stage || stage > 23) return MMS_E_ARGUMENT;
    const auto opens = stage <= 12 ? 1u : stage <= 14 ? 2u : stage <= 18 ? stage - 12 :
        stage <= 20 ? 7u : stage <= 22 ? 8u : 9u;
    if (p.projectOpens != opens) return MMS_E_NOT_READY;
    if (stage == 1) return RejectTail(p);
    Lease source{p.base};
    SceneObjects objects{};
    if (const auto status = FreshTail(p, source, objects)) return status;
    const bool moved = stage == 9 || stage == 11 || stage == 20 || stage == 21;
    const auto first = stage == 18 ? 0 : moved ? -1 : -4;
    const auto mode = stage == 3 || stage == 5 || stage == 14 || stage == 15 ? MMS_ACCESSORY_CURVE_NATIVE :
        stage == 4 || stage == 7 || moved || (stage >= 16 && stage <= 18) ?
            MMS_ACCESSORY_CURVE_LEGACY : MMS_ACCESSORY_CURVE_AUTHORED;
    const TailEdit edit(objects);
    const auto request = mode == MMS_ACCESSORY_CURVE_AUTHORED ? edit.request : TailEdit::Mode(mode);
    if (stage == 2 || stage == 3 || stage == 4 || stage == 14) {
        if (const auto status = WriteTail(p, source.handle, request)) return status;
        if (WriteTail(p, source.handle, request) != MMS_E_STALE)
            return p.Fail("older accessory source accepted an actual tail edit");
        if (const auto status = source.Close()) return status;
        if (const auto status = p.Capture(objects.accessory, source.handle)) return status;
        if (stage == 2 && p.base.retain(p.base.context, source.handle, &p.authoredTail.handle) != MMS_OK)
            return p.Fail("could not retain the authored tail across project reload");
    } else if (stage == 9 || stage == 10 || stage == 20 || stage == 22) {
        if (const auto status = ChangeTailTopology(p, source.handle, stage == 9 || stage == 20)) return status;
        if (const auto status = source.Close()) return status;
        if (const auto status = p.Capture(objects.accessory, source.handle)) return status;
    }

    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto status = CheckTailState(p, source.handle, objects, mode, first, info)) return status;
    if (const auto status = CheckFrozenTails(p)) return status;
    const auto liveX = mode == MMS_ACCESSORY_CURVE_AUTHORED ? AuthoredMid.x :
        mode == MMS_ACCESSORY_CURVE_NATIVE ? NativeMid.x : stage == 18 ? ZeroPose.x : moved ? 10. : LegacyMid.x;
    if (const auto status = CheckLiveTailX(p, liveX)) return status;

    if (stage == 2 || stage == 4 || stage == 18) {
        if (const auto status = WriteTail(p, source.handle, request)) return status;
        Lease current{p.base};
        MmsAccessoryMotionSourceInfoV1 checked{};
        if (const auto status = p.Capture(objects.accessory, current.handle)) return status;
        if (const auto status = CheckTailState(p, current.handle, objects, mode, first, checked)) return status;
        if (checked.sceneRevision != info.sceneRevision) return p.Fail("equivalent tail write created a new revision");
    }
    if (stage >= 13 && (!Equal(objects.accessory.id, p.first.accessory.id) || Equal(objects.accessory, p.first.accessory) ||
        !Equal(objects.bones[0], p.first.bones[0]) || !Equal(objects.bones[1], p.first.bones[1]) ||
        WriteTail(p, p.authoredTail.handle, TailEdit::Mode(MMS_ACCESSORY_CURVE_LEGACY)) != MMS_E_STALE))
        return p.Fail("ordinary Open lost BIND identities or accepted a stale writer");
    if (stage == 18 && (WriteTail(p, source.handle, TailEdit::Mode(MMS_ACCESSORY_CURVE_NATIVE)) != MMS_E_NOT_FOUND ||
        WriteTail(p, source.handle, edit.request) != MMS_E_NOT_FOUND))
        return p.Fail("native or authored tail on a source without a negative anchor did not return Not Found");

    switch (stage) {
    case 2: p.Log("accessory tail 1.31 authored dual BIND and exact open-interval boundaries"); break;
    case 6: p.Log("accessory tail 1.31 ordinary Undo restored authored and native modes"); break;
    case 8: p.Log("accessory tail 1.31 ordinary Redo restored the authored interval"); break;
    case 12: p.Log("accessory tail 1.31 last-key insertion deletion and Undo deactivated and restored the carrier"); break;
    case 13: p.Log("accessory tail 1.31 ordinary Open restored authored curves and retained BIND identity"); break;
    case 15: p.Log("accessory tail 1.31 ordinary Open restored native tail mode"); break;
    case 17: p.Log("accessory tail 1.31 corrupt binding fell back to legacy and stayed cleared on recovery save"); break;
    case 18: p.Log("accessory tail 1.31 verified an empty negative track and immutable earlier sources"); break;
    case 23: p.Log("accessory tail 1.31 dormant tail survived PMM reopen and reactivated when the later key was removed"); break;
    }
    return MMS_OK;
}
