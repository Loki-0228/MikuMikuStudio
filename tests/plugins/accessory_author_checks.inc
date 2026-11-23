MmsResult QueryAuthoring(Probe& p) {
    static_assert(offsetof(MmsEvaluationApiV1_29, replaceNegativeAccessoryMotionCurves) == sizeof(MmsEvaluationApiV1_28));
    static_assert(sizeof(MmsEvaluationApiV1_29) == 664);
    struct Previous { MmsEvaluationApiV1_28 api; uint64_t canary = 91; } previous;
    const auto query = [&](uint16_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, EvaluationService, 1, minor, bytes, out);
    };
    if (query(28, sizeof(previous), &previous) != MMS_OK || previous.canary != 91 ||
        query(29, sizeof(previous.api), &previous) != MMS_E_ARGUMENT || previous.canary != 91 ||
        query(29, sizeof(p.authoring), &p.authoring) != MMS_OK || !p.authoring.replaceNegativeAccessoryMotionCurves)
        return p.Fail("accessory author negotiation did not protect the 1.28 prefix or install 1.29");
    MmsEvaluationApiV1_4 newest{}, old{};
    std::memcpy(&newest, &p.authoring, sizeof(newest));
    std::memcpy(&old, &previous.api, sizeof(old));
    MmsEvaluationCapsV1 caps{}, oldCaps{};
    if (newest.h.size != sizeof(p.authoring) || newest.h.minor != 29 || newest.context != p.base.context ||
        newest.getCapabilities(newest.context, &caps) != MMS_OK ||
        old.getCapabilities(old.context, &oldCaps) != MMS_OK ||
        (caps.flags ^ oldCaps.flags) != MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE ||
        !(caps.flags & MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE))
        return p.Fail("accessory author capability did not match the negotiated version");
    p.Log("accessory author 1.29 negotiated with guarded 1.28 prefix");
    return MMS_OK;
}

template<class T> MmsSpan Span(const T* data, size_t count) {
    return {data, count, sizeof(T), 1};
}

struct AuthoringEdit {
    std::array<std::array<MmsEnvironmentCurvePointV1, 3>, 10> points{};
    std::array<MmsEnvironmentCurveLaneV1, 10> lanes{};
    std::array<MmsCameraCurveParentPointV1, 3> parents{};
    std::array<MmsAccessoryCurveEditV1, 2> rows{};

    explicit AuthoringEdit(const SceneObjects& objects) {
        constexpr std::array<std::array<double, 10>, 3> values{{
            {-24, 2, 3, -.75, .25, -.5, 2, .25, 1, 0},
            {-2, 2, 3, .5, .25, -.5, 3, .75, 0, 1},
            {-10, 2, 3, .25, .25, -.5, 4, .5, 0, 1},
        }};
        for (uint32_t lane = 0; lane < lanes.size(); ++lane) {
            for (size_t key = 0; key < points[lane].size(); ++key) {
                const auto interpolation = lane >= 8 ? MMS_ENVIRONMENT_CURVE_STEP :
                    lane == 0 && key == 1 ? MMS_ENVIRONMENT_CURVE_BEZIER : MMS_ENVIRONMENT_CURVE_LINEAR;
                points[lane][key] = {Header<MmsEnvironmentCurvePointV1>(), -8 + int32_t(key) * 2, interpolation,
                    values[key][lane], 0, 0, 1.0 / 3, 1.0 / 3};
            }
            lanes[lane] = {Header<MmsEnvironmentCurveLaneV1>(), lane, 0, Span(points[lane].data(), points[lane].size())};
        }
        parents[0] = {Header<MmsCameraCurveParentPointV1>(), -8, MMS_ACCESSORY_MOTION_PARENT_BONE, objects.model,
            objects.bones[0]};
        parents[1] = {Header<MmsCameraCurveParentPointV1>(), -6, MMS_ACCESSORY_MOTION_PARENT_BONE, objects.model,
            objects.bones[1]};
        parents[2] = {Header<MmsCameraCurveParentPointV1>(), -4, MMS_ACCESSORY_MOTION_PARENT_NONE, {}, {}};
        rows[0] = Mode(-8, MMS_ACCESSORY_CURVE_NATIVE);
        rows[1] = {Header<MmsAccessoryCurveEditV1>(), -4, MMS_ACCESSORY_CURVE_AUTHORED,
            Span(lanes.data(), lanes.size()), Span(parents.data(), parents.size())};
    }

    static MmsAccessoryCurveEditV1 Mode(int32_t frame, uint32_t mode) {
        return {Header<MmsAccessoryCurveEditV1>(), frame, mode,
            Span<MmsEnvironmentCurveLaneV1>(nullptr, 0), Span<MmsCameraCurveParentPointV1>(nullptr, 0)};
    }
};

MmsResult WriteAuthoring(const Probe& p, MmsHandle source, const MmsAccessoryCurveEditV1* rows, size_t count) {
    const MmsAccessoryCurveReplaceV1 request{Header<MmsAccessoryCurveReplaceV1>(), Span(rows, count)};
    return p.authoring.replaceNegativeAccessoryMotionCurves(p.base.context, source, &request);
}

MmsResult CheckMode(const Probe& p, MmsHandle source, const SceneObjects& objects, uint32_t mode) {
    constexpr ExpectedPose endpoint{-10, .25, 4, .5, 0, 1, -1};
    constexpr ExpectedPose authored{-2, .5, 3, .75, 0, 1, 1};
    constexpr ExpectedPose native{-24, -.75, 3, .375, 1, 0, 0};
    constexpr ExpectedPose legacy{-17, -.25, 3, .375, 1, 0, 0};
    MmsAccessoryMotionKeyV1 row{};
    if (const auto status = p.api.readAccessoryMotionKeys(p.base.context, source, 1, 1, &row)) return status;
    if (!HeaderValid<MmsAccessoryMotionKeyV1>(row.h) || row.frame != -4 ||
        row.flags != MMS_MOTION_KEY_SELECTED || !Matches(objects, row.pose, endpoint))
        return p.Fail("accessory author edit did not update the selected registered endpoint");
    if (const auto status = CheckSample(p, source, objects, {-4, 30}, endpoint)) return status;
    const auto expected = mode == MMS_ACCESSORY_CURVE_AUTHORED ? authored : mode == MMS_ACCESSORY_CURVE_NATIVE ? native : legacy;
    if (const auto status = CheckSample(p, source, objects, {-6, 30}, expected)) return status;
    if (mode == MMS_ACCESSORY_CURVE_AUTHORED) {
        if (const auto status = CheckSample(p, source, objects, {-15, 60}, {-20.5625, -.4375, 2.25, .375, 1, 0, 0}))
            return status;
        if (const auto status = CheckSample(p, source, objects, {-6 * Large - 1, 30 * Large}, {-2, .5, 3, .75, 1, 0, 0}))
            return status;
    }
    return CheckSample(p, source, objects, {4, 30}, {40, Pi / 2, 1.8, .8, 0, 1, 0});
}

MmsResult RejectAuthors(Probe& p) {
    if (p.projectOpens != 1) return MMS_E_NOT_READY;
    if (const auto status = p.ReadScene(p.first, false)) return status;
    if (const auto status = p.Capture(p.first.accessory, p.original.handle)) return status;
    if (const auto status = CheckFrozen(p, p.original.handle, p.first, true, p.originalInfo)) return status;
    AuthoringEdit edit(p.first);
    const auto rejected = [&](MmsResult expected, const char* label) {
        const auto actual = WriteAuthoring(p, p.original.handle, edit.rows.data(), edit.rows.size());
        if (actual == expected) return true;
        char detail[160];
        std::snprintf(detail, sizeof(detail), "accessory author %s returned %d, expected %d", label, actual, expected);
        p.Log(detail);
        return false;
    };
    edit.points[0][0].frame = -7;
    if (!rejected(MMS_E_ARGUMENT, "late invalid incoming extent")) return MMS_E_FAILED;
    edit.points[0][0].frame = -8;
    const auto oldBone = edit.parents[1].parentBone;
    edit.parents[1].parentBone = {UINT64_MAX, UINT64_MAX};
    if (!rejected(MMS_E_NOT_FOUND, "unknown hidden BIND bone")) return MMS_E_FAILED;
    edit.parents[1].parentBone = oldBone;
    ++edit.parents[1].parentModel.generation;
    if (!rejected(MMS_E_STALE, "stale hidden parent")) return MMS_E_FAILED;
    --edit.parents[1].parentModel.generation;
    MmsResult worker = MMS_OK;
    std::thread thread([&] { worker = WriteAuthoring(p, p.original.handle, edit.rows.data(), edit.rows.size()); });
    thread.join();
    if (worker != MMS_E_THREAD) return p.Fail("worker could mutate accessory authoring");
    Lease fresh{p.base};
    if (const auto status = p.Capture(p.first.accessory, fresh.handle)) return status;
    MmsAccessoryMotionSourceInfoV1 untouched{};
    if (const auto status = CheckFrozen(p, fresh.handle, p.first, true, untouched)) return status;
    if (untouched.sceneRevision != p.originalInfo.sceneRevision)
        return p.Fail("a rejected author request changed the scene revision");
    p.Log("accessory author 1.29 rejected invalid late edits, BIND identities and worker mutation atomically");
    return MMS_OK;
}

MmsResult CheckAuthorStage(Probe& p, unsigned stage) {
    if (stage == 1) return RejectAuthors(p);
    const auto project = stage <= 8 ? 1u : stage == 9 ? 2u : stage == 10 ? 3u : 4u;
    if (p.projectOpens != project) return MMS_E_NOT_READY;
    SceneObjects objects{};
    Lease source{p.base};
    if (const auto status = p.ReadScene(objects, false)) return status;
    if (const auto status = p.Capture(objects.accessory, source.handle)) return status;
    const auto mode = stage == 3 || stage == 5 ? MMS_ACCESSORY_CURVE_NATIVE :
        stage == 4 || stage >= 10 ? MMS_ACCESSORY_CURVE_LEGACY : MMS_ACCESSORY_CURVE_AUTHORED;
    if (stage == 2) {
        AuthoringEdit edit(objects);
        if (const auto status = WriteAuthoring(p, source.handle, edit.rows.data(), edit.rows.size())) return status;
        if (WriteAuthoring(p, source.handle, edit.rows.data(), edit.rows.size()) != MMS_E_STALE)
            return p.Fail("earlier accessory source accepted a changed signed authoring track");
        if (const auto status = p.Capture(objects.accessory, p.authoredNegative.handle)) return status;
        if (const auto status = CheckMode(p, p.authoredNegative.handle, objects, mode)) return status;
        p.Log("accessory author 1.29 verified authored endpoints, hidden Bezier and exact stepped BIND");
        return MMS_OK;
    }
    if (stage == 3 || stage == 4) {
        const auto row = AuthoringEdit::Mode(-4, mode);
        if (const auto status = WriteAuthoring(p, source.handle, &row, 1)) return status;
        if (const auto status = source.Close()) return status;
        if (const auto status = p.Capture(objects.accessory, source.handle)) return status;
        if (stage == 4) p.Log("accessory author 1.29 switched native and legacy modes while preserving the endpoint");
    }
    if (stage == 7) {
        MmsAccessoryMotionSourceInfoV1 info{};
        if (const auto status = CheckFrozen(p, source.handle, objects, true, info)) return status;
        p.Log("accessory author 1.29 ordinary undo restored the original registration and modes");
    } else if (const auto status = CheckMode(p, source.handle, objects, mode)) return status;
    if (stage == 8) p.Log("accessory author 1.29 ordinary redo restored the authored interval");
    if (stage == 9) {
        const auto row = AuthoringEdit::Mode(-4, MMS_ACCESSORY_CURVE_NATIVE);
        if (!Equal(objects.accessory.id, p.first.accessory.id) || Equal(objects.accessory, p.first.accessory) ||
            !Equal(objects.bones[1], p.first.bones[1]) ||
            WriteAuthoring(p, p.authoredNegative.handle, &row, 1) != MMS_E_STALE)
            return p.Fail("accessory reopen did not retain BIND identity or reject a stale lifetime");
        p.Log("accessory author 1.29 ordinary PMM reopen restored authoring and stable BIND identity");
    }
    if (stage == 10) p.Log("accessory author 1.29 stale optional record fell back to raw keys and preserved positive authors");
    if (stage == 11) p.Log("accessory author 1.29 reopened recovery save without changing the retained snapshots");
    MmsAccessoryMotionSourceInfoV1 frozen{};
    if (const auto status = CheckFrozen(p, p.original.handle, p.first, true, frozen)) return status;
    return CheckMode(p, p.authoredNegative.handle, p.first, MMS_ACCESSORY_CURVE_AUTHORED);
}
