MmsResult QueryRange(Probe& p) {
    static_assert(offsetof(MmsEvaluationApiV1_28, replaceAccessoryMotionRange) == sizeof(MmsEvaluationApiV1_27));
    static_assert(sizeof(MmsEvaluationApiV1_28) == 656);
    static_assert(sizeof(MmsAccessoryMotionReplaceV1) == 40);
    struct Previous { MmsEvaluationApiV1_27 api; uint64_t canary = 91; } previous;
    const auto query = [&](uint16_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, EvaluationService, 1, minor, bytes, out);
    };
    if (query(27, sizeof(previous), &previous) != MMS_OK || previous.canary != 91 ||
        query(28, sizeof(previous.api), &previous) != MMS_E_ARGUMENT || previous.canary != 91 ||
        query(28, sizeof(p.range), &p.range) != MMS_OK || !p.range.replaceAccessoryMotionRange)
        return p.Fail("accessory 1.28 negotiation changed a previous table or did not install the write callback");
    MmsEvaluationApiV1_4 newest{}, old{};
    std::memcpy(&newest, &p.range, sizeof(newest));
    std::memcpy(&old, &previous.api, sizeof(old));
    MmsEvaluationCapsV1 caps{}, oldCaps{};
    if (newest.h.size != sizeof(p.range) || newest.h.minor != 28 || newest.context != p.base.context ||
        newest.getCapabilities(newest.context, &caps) != MMS_OK ||
        old.getCapabilities(old.context, &oldCaps) != MMS_OK ||
        (caps.flags ^ oldCaps.flags) != MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE ||
        !(caps.flags & MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE))
        return p.Fail("accessory 1.28 capability was not isolated to the versioned prefix");
    p.Log("accessory range 1.28 negotiated write capability with guarded 1.27 prefix");
    return MMS_OK;
}

struct ExpectedKey { int frame; uint32_t selected; ExpectedPose pose; };

constexpr std::array<ExpectedKey, 7> EditedKeys{{
    {-8, MMS_MOTION_KEY_SELECTED, {-20, -.75, 2, .25, 1, 0, 0}},
    {-6, 0, {-12, -.25, 4, .5, 0, 1, 1}},
    {-2, 0, {-4, -.25, 4, .5, 0, 1, -1}},
    {0, 0, {1, 0, 1, 1, 1, 0, 1}},
    {6, 0, {13, .25, 2.5, .75, 1, 1, 0}},
    {10, MMS_MOTION_KEY_SELECTED, {19, .5, 3, .5, 0, 1, -1}},
    {11, 0, {11, 1, 5, .25, 1, 0, -1}},
}};

MmsAccessoryMotionKeyV1 MakeRangeKey(const SceneObjects& objects, const ExpectedKey& key) {
    const auto& v = key.pose;
    const auto parent = v.bone < 0 ? MmsObjectRef{} : objects.model;
    const auto bone = v.bone < 0 ? MmsId{} : objects.bones[size_t(v.bone)];
    const uint32_t kind = v.bone < 0 ? MMS_ACCESSORY_MOTION_PARENT_NONE : MMS_ACCESSORY_MOTION_PARENT_BONE;
    return {Header<MmsAccessoryMotionKeyV1>(), key.frame, key.selected,
        {Header<MmsAccessoryMotionPoseV1>(), {float(v.x), 2, 3}, {float(v.rx), .25f, -.5f},
            float(v.scale), float(v.opacity), v.visible, v.shadow, kind, 0, parent, bone}};
}

MmsResult WriteRange(const Probe& p, MmsHandle source, int first, int last,
    const MmsAccessoryMotionKeyV1* keys = nullptr, size_t count = 0) {
    const MmsAccessoryMotionReplaceV1 edit{Header<MmsAccessoryMotionReplaceV1>(), first, last,
        {keys, count, sizeof(MmsAccessoryMotionKeyV1), 1}};
    return p.range.replaceAccessoryMotionRange(p.base.context, source, &edit);
}

void RangeStatus(const Probe& p, const char* label, MmsResult actual, MmsResult expected) {
    char message[180];
    std::snprintf(message, sizeof(message), "accessory range %s returned %d, expected %d", label, actual, expected);
    p.Log(message);
}

MmsResult Fresh(const Probe& p, Lease& source, SceneObjects& objects) {
    if (const auto status = p.ReadScene(objects, false)) return status;
    return p.Capture(objects.accessory, source.handle);
}

MmsResult ConfirmEdited(const Probe& p, MmsHandle source, const SceneObjects& objects, bool deleted) {
    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto status = p.api.describeAccessoryMotion(p.base.context, source, &info)) return status;
    const auto count = uint32_t(EditedKeys.size()) - uint32_t(deleted);
    if (info.keyCount != count || !Equal(info.object, objects.accessory)) return p.Fail("edited key count or object identity changed");
    std::array<MmsAccessoryMotionKeyV1, EditedKeys.size()> rows{};
    if (const auto status = p.api.readAccessoryMotionKeys(p.base.context, source, 0, count, rows.data())) return status;
    size_t index = 0;
    for (const auto& expected : EditedKeys) {
        if (deleted && expected.frame == -6) continue;
        const auto& row = rows[index++];
        if (!HeaderValid<MmsAccessoryMotionKeyV1>(row.h) || row.frame != expected.frame ||
            row.flags != expected.selected || !Matches(objects, row.pose, expected.pose)) {
            char message[200];
            std::snprintf(message, sizeof(message), "edited row %zu: got frame=%d flags=%u x=%g expected frame=%d flags=%u",
                index - 1, row.frame, row.flags, double(row.pose.position[0]), expected.frame, expected.selected);
            return p.Fail(message);
        }
        if (const auto status = CheckSample(p, source, objects, {row.frame, 30}, expected.pose)) return status;
    }
    return CheckSample(p, source, objects, {5, 30}, {1, 0, 2.25, 19.0 / 24, 1, 0, 1});
}

MmsResult RejectBeforeEdit(Probe& p) {
    if (p.projectOpens != 1) return MMS_E_NOT_READY;
    if (const auto status = Fresh(p, p.original, p.first)) return status;
    if (const auto status = CheckFrozen(p, p.original.handle, p.first, false, p.originalInfo)) return status;
    auto first = MakeRangeKey(p.first, EditedKeys[0]);
    auto last = MakeRangeKey(p.first, EditedKeys[5]);
    const auto reject = [&](const char* label, MmsResult expected, int low, int high,
        const MmsAccessoryMotionKeyV1* keys, size_t count) {
        const auto actual = WriteRange(p, p.original.handle, low, high, keys, count);
        if (actual == expected) return true;
        RangeStatus(p, label, actual, expected);
        return false;
    };
    if (!reject("omitted zero", MMS_E_ARGUMENT, -1, 1, nullptr, 0) ||
        !reject("out-of-range row", MMS_E_ARGUMENT, -8, -6, &last, 1)) return MMS_E_FAILED;
    const auto zero = MakeRangeKey(p.first, EditedKeys[3]);
    std::array rows{first, zero, last};
    rows.back().frame = 0;
    if (!reject("duplicate final frame", MMS_E_ARGUMENT, -8, 10, rows.data(), rows.size())) return MMS_E_FAILED;
    rows.back() = last;
    rows.back().pose.scale = (std::numeric_limits<float>::infinity)();
    if (!reject("non-finite final row", MMS_E_ARGUMENT, -8, 10, rows.data(), rows.size())) return MMS_E_FAILED;
    rows.back() = last;
    rows.back().pose.parentKind = MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED;
    if (!reject("unresolved parent state", MMS_E_ARGUMENT, -8, 10, rows.data(), rows.size())) return MMS_E_FAILED;
    rows.back() = last;
    rows.front().pose.parentBone = {UINT64_MAX, UINT64_MAX};
    if (!reject("unknown BIND bone", MMS_E_NOT_FOUND, -8, 10, rows.data(), rows.size())) return MMS_E_FAILED;
    rows.front() = first;
    ++rows.front().pose.parentModel.generation;
    if (!reject("stale parent generation", MMS_E_STALE, -8, 10, rows.data(), rows.size())) return MMS_E_FAILED;
    MmsResult worker = MMS_OK;
    std::thread thread([&] { worker = WriteRange(p, p.original.handle, -8, -8, &first, 1); });
    thread.join();
    if (worker != MMS_E_THREAD) {
        RangeStatus(p, "worker mutation", worker, MMS_E_THREAD);
        return MMS_E_FAILED;
    }
    Lease current{p.base};
    SceneObjects objects{};
    if (const auto status = Fresh(p, current, objects)) return status;
    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto status = CheckFrozen(p, current.handle, objects, false, info)) return status;
    if (info.sceneRevision != p.originalInfo.sceneRevision) return p.Fail("failed write touched the scene revision");
    p.Log("accessory range 1.28 rejected invalid late rows, BIND and worker requests without changing live keys");
    return MMS_OK;
}

MmsResult EditAcrossZero(Probe& p) {
    std::array<MmsAccessoryMotionKeyV1, EditedKeys.size() - 1> input{};
    for (size_t i = 0; i < input.size(); ++i) input[i] = MakeRangeKey(p.first, EditedKeys[i]);
    input[0].flags = input[5].flags = 0;
    input[1].flags = input[2].flags = input[4].flags = MMS_MOTION_KEY_SELECTED;
    if (const auto status = WriteRange(p, p.original.handle, -8, 10, input.data(), input.size())) return status;
    if (const auto status = Fresh(p, p.edited, p.first)) return status;
    if (const auto status = ConfirmEdited(p, p.edited.handle, p.first, false)) return status;
    if (WriteRange(p, p.original.handle, -8, 10, input.data(), input.size()) != MMS_E_STALE)
        return p.Fail("an earlier capture accepted a changed underlying track");
    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto status = CheckFrozen(p, p.original.handle, p.first, false, info)) return status;
    if (info.captureId != p.originalInfo.captureId) return p.Fail("edit changed the frozen source");
    p.Log("accessory range 1.28 replaced a signed interval atomically and preserved selected metadata and frozen data");
    return MMS_OK;
}

MmsResult CheckEditedStage(Probe& p, unsigned stage) {
    const auto expectedOpens = stage == 8 ? 2u : 1u;
    if (p.projectOpens != expectedOpens) return MMS_E_NOT_READY;
    if (stage == 3) {
        if (const auto status = WriteRange(p, p.edited.handle, -6, -6)) return status;
    }
    SceneObjects objects{};
    Lease source{p.base};
    if (const auto status = Fresh(p, source, objects)) return status;
    if (stage == 5) {
        MmsAccessoryMotionSourceInfoV1 info{};
        if (const auto status = CheckFrozen(p, source.handle, objects, false, info)) return status;
        const auto previous = MakeRangeKey(objects, ExpectedKey{-8, 0, {-24, -.75, 2, .25, 1, 0, 0}});
        if (const auto status = WriteRange(p, p.original.handle, -8, -8, &previous, 1)) return status;
        p.Log("accessory range 1.28 two ordinary undo operations restored original registrations and write eligibility");
        return MMS_OK;
    }
    if (const auto status = ConfirmEdited(p, source.handle, objects, stage != 4 && stage != 6)) return status;
    switch (stage) {
    case 3: p.Log("accessory range 1.28 deleted a signed registration with an empty span"); break;
    case 7: p.Log("accessory range 1.28 two ordinary redo operations restored replaced and deleted registrations"); break;
    case 8:
        if (!Equal(objects.accessory.id, p.first.accessory.id) || Equal(objects.accessory, p.first.accessory) ||
            WriteRange(p, p.edited.handle, -6, -6) != MMS_E_STALE)
            return p.Fail("reopen did not preserve logical identity and reject the older generation");
        p.Log("accessory range 1.28 ordinary PMM reopen restored signed parents and registrations");
        break;
    }
    return MMS_OK;
}

MmsResult CheckAuthorStage(Probe& p, unsigned stage) {
    if (p.projectOpens != (stage == 12 ? 4u : 3u)) return MMS_E_NOT_READY;
    SceneObjects objects{};
    Lease source{p.base};
    if (const auto status = Fresh(p, source, objects)) return status;
    constexpr ExpectedKey change{-8, 0, {-20, -.75, 2, .25, 1, 0, 0}};
    if (stage == 9) {
        MmsAccessoryMotionSourceInfoV1 info{};
        if (const auto status = CheckFrozen(p, source.handle, objects, true, info)) return status;
        const auto same = MakeRangeKey(objects, ExpectedKey{10, 0, {10, .5, 3, .5, 0, 1, 1}});
        if (const auto status = WriteRange(p, source.handle, 10, 10, &same, 1)) return status;
        const auto row = MakeRangeKey(objects, EditedKeys[5]);
        const auto rejected = WriteRange(p, source.handle, 10, 10, &row, 1);
        if (rejected != MMS_E_UNSUPPORTED) {
            RangeStatus(p, "authored overwrite", rejected, MMS_E_UNSUPPORTED);
            return MMS_E_FAILED;
        }
        const auto negative = MakeRangeKey(objects, change);
        if (const auto status = WriteRange(p, source.handle, -8, -8, &negative, 1)) return status;
        p.authored = objects;
        if (const auto status = source.Close()) return status;
        if (const auto status = Fresh(p, source, objects)) return status;
    }
    const auto expected = stage == 10 ? ExpectedPose{-24, -.75, 2, .25, 1, 0, 0} : change.pose;
    if (const auto status = CheckSample(p, source.handle, objects, {-8, 30}, expected)) return status;
    if (const auto status = CheckSample(p, source.handle, objects, {4, 30}, {40, Pi / 2, 1.8, .8, 0, 1, 0})) return status;
    if (const auto status = CheckSample(p, source.handle, objects, {7, 30}, {14, Pi / 4, 2.4, .65, 1, 0, 1})) return status;
    if (stage == 9) p.Log("accessory range 1.28 rejected native changes to positive authored registrations while allowing a negative edit");
    if (stage == 12) {
        if (!Equal(objects.accessory.id, p.authored.accessory.id) || Equal(objects.accessory, p.authored.accessory))
            return p.Fail("authored PMM reopened without the expected new accessory lifetime");
        p.Log("accessory range 1.28 preserved hidden positive authoring through negative edit undo redo and PMM reopen");
    }
    return MMS_OK;
}

MmsResult CheckRangeStage(Probe& p, unsigned stage) {
    switch (stage) {
    case 1: return RejectBeforeEdit(p);
    case 2: return EditAcrossZero(p);
    case 3: case 4: case 5: case 6: case 7: case 8: return CheckEditedStage(p, stage);
    case 9: case 10: case 11: case 12: return CheckAuthorStage(p, stage);
    default: return MMS_E_ARGUMENT;
    }
}
