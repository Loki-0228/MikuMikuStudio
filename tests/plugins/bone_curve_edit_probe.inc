// Ordinary DLL commands use the public timeline, evaluation and transaction
// services. The message window only coordinates steps with the desktop driver.
constexpr char kCurveCommandId[] = "org.mms.test.bonecurve.edit";

MmsResult CurveFailure(Probe& p, int line, const char* check, MmsResult actual, MmsResult expected) {
    char message[320];
    std::snprintf(message, sizeof(message), "motion ABI verification failed: curve edit line %d (%d vs %d) %s",
        line, int(actual), int(expected), check);
    p.Log(message);
    return MMS_E_FAILED;
}
#define CURVE_EXPECT(call, expected) do { const auto rc = (call); \
    if (rc != (expected)) return CurveFailure(p, __LINE__, #call, rc, expected); } while (false)
#define CURVE_CHECK(test) do { if (!(test)) return CurveFailure(p, __LINE__, #test, 0, 1); } while (false)

MmsBoneCurveHandleV1 CurveRequest(const Probe& p, bool x) {
    return {Header<MmsBoneCurveHandleV1>(), p.initial.object, p.replacedBone, x ? 0u : 2u,
        x ? MMS_BONE_CURVE_INCOMING : MMS_BONE_CURVE_OUTGOING,
        0, x ? 9 : 8, x ? 7.875 : 2.125, x ? 8.4375 : 5.25};
}

// Derive the expected controls from the fixture, independently of preview.
auto ExpectedCurve(const Probe& p, unsigned axis, unsigned changes) {
    auto keys = p.originalCurves[axis];
    if (axis == 2 && changes >= 1) {
        keys[0].outWeight = 2.125 / 8;
        keys[0].outSlope = 2;
    }
    if (axis == 0 && changes >= 2) {
        keys[0].outSlope = 1; // facing linear chord
        keys[1].interpolation = MMS_BONE_CURVE_BEZIER;
        keys[1].inWeight = .125;
        keys[1].inSlope = .5;
    }
    return keys;
}

MmsResult CheckCurveState(Probe& p, unsigned changes, bool reopened = false) {
    const auto& api = p.motion;
    Lease registration{api}, source{api};
    MotionRows rows;
    CURVE_CHECK(ReadRows(p, registration, rows));
    CURVE_CHECK(Same(rows.info.object, p.initial.object) != reopened && Same(rows.tracks[0].bone, p.replacedBone));
    if (!reopened) {
        CURVE_CHECK(Same(rows.info.activeBone, p.initial.activeBone));
        CURVE_CHECK(rows.info.playheadFrame == p.initial.playheadFrame);
        CURVE_CHECK(std::none_of(rows.keys[0].begin(), rows.keys[0].end(),
            [](const auto& key) { return key.flags & MMS_MOTION_KEY_SELECTED; }));
        const auto* selected = Frame(rows, 1, 16);
        CURVE_CHECK(selected && (selected->flags & MMS_MOTION_KEY_SELECTED));
        if (!changes) CURVE_CHECK(!std::memcmp(rows.info.registeredKeyDigest, p.initial.registeredKeyDigest, 32));
    }
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), rows.info.object};
    CURVE_EXPECT(api.createSource(api.context, &query, &source.value), MMS_OK);
    MmsBoneCurveInfoV1 info{};
    CURVE_EXPECT(mms::sdk::ReadBoneCurveInfo(api, source.value, 0, info), MMS_OK);
    CURVE_CHECK(Same(info.bone, p.replacedBone) &&
        info.flags == (MMS_BONE_CURVE_AUTHORED | MMS_BONE_CURVE_QUATERNION));
    for (unsigned axis = 0; axis < MMS_BONE_CURVE_AXIS_COUNT; ++axis) {
        const auto expected = ExpectedCurve(p, axis, changes);
        MmsBoneCurvePageV1 page{};
        CURVE_EXPECT(mms::sdk::ReadBoneCurvePage(api, source.value, 0, info.bone, axis, 0, page), MMS_OK);
        CURVE_CHECK(info.keyCounts[axis] == 3 && page.totalKeys == 3 && page.keyCount == 3 &&
            !std::memcmp(page.keys, expected.data(), 3 * sizeof(page.keys[0])));
    }
    // At u=1/2, sum the four time and value controls with weights 1,3,3,1.
    MmsBoneChannelsV1 pose{};
    CURVE_EXPECT(api.sampleBone(api.context, source.value, info.bone, {11,60}, &pose), MMS_OK);
    CURVE_CHECK(std::abs(std::abs(pose.rotation[1]) - 1) < 1e-5 && std::abs(pose.rotation[3]) < 1e-5);
    if (changes) {
        CURVE_EXPECT(api.sampleBone(api.context, source.value, info.bone, {283,1920}, &pose), MMS_OK);
        CURVE_CHECK(std::abs(pose.position[2] - 3.6875) < 1e-5);
    } else {
        CURVE_CHECK(std::abs(pose.position[2] - 3.03125) < 1e-5);
    }
    CURVE_EXPECT(api.sampleBone(api.context, source.value, info.bone, {33,160}, &pose), MMS_OK);
    CURVE_CHECK(std::abs(pose.position[0] - (changes == 2 ? 6.3984375 : 6.1875)) < 1e-5);
    return MMS_OK;
}

MmsResult CaptureCurveBaseline(Probe& p) {
    Lease registration{p.motion};
    MotionRows rows;
    CURVE_CHECK(!p.held && ReadRows(p, registration, rows));
    p.initial = rows.info;
    p.replacedBone = rows.tracks[0].bone;
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), rows.info.object};
    CURVE_EXPECT(p.motion.createSource(p.motion.context, &query, &p.held), MMS_OK);
    CURVE_CHECK(!VerifyCurveLease(p.motion, p.held, p.replacedBone, true));
    for (unsigned axis = 0; axis < MMS_BONE_CURVE_AXIS_COUNT; ++axis) {
        MmsBoneCurvePageV1 page{};
        CURVE_EXPECT(mms::sdk::ReadBoneCurvePage(p.motion, p.held, 0, p.replacedBone, axis, 0, page), MMS_OK);
        std::copy_n(page.keys, 3, p.originalCurves[axis].begin());
    }
    const auto request = CurveRequest(p, false);
    const auto& api = p.curves;
    CURVE_EXPECT(api.stage(api.context, 1, p.held, &request), MMS_E_BUSY);
    MmsBoneCurvePreviewV1 out{Header<MmsBoneCurvePreviewV1>()};
    out.value = -101;
    const auto marker = out;
    CURVE_EXPECT(api.preview(api.context, registration.value, &request, &out), MMS_E_UNSUPPORTED);
    bool rejected = false;
    std::thread worker([&] {
        rejected = api.preview(api.context, p.held, &request, &out) == MMS_E_THREAD &&
            api.stage(api.context, 1, p.held, &request) == MMS_E_THREAD;
    });
    worker.join();
    CURVE_CHECK(rejected && !std::memcmp(&marker, &out, sizeof(out)));
    CURVE_EXPECT(CheckCurveState(p, 0), MMS_OK);
    p.Log("motion curve edit unselected root, bare stage, registration and worker guards verified");
    return MMS_OK;
}

struct CurveTransaction {
    const MmsEditApiV1& api;
    MmsHandle id = 0;
    ~CurveTransaction() { if (id) api.cancel(api.context, id); }
};

MmsResult CheckCurveGuards(Probe& p, MmsHandle source, uint64_t revision, bool stale) {
    CurveTransaction tx{p.edit};
    CURVE_EXPECT(p.edit.begin(p.edit.context, Text("Discard bone handle"), revision, &tx.id), MMS_OK);
    const auto& api = p.curves;
    MmsBoneCurvePreviewV1 out{Header<MmsBoneCurvePreviewV1>()};
    out.value = -101;
    const auto marker = out;
    const auto rejects = [&](MmsHandle lease, const MmsBoneCurveHandleV1& r, MmsResult error) -> MmsResult {
        CURVE_EXPECT(api.preview(api.context, lease, &r, &out), error);
        CURVE_CHECK(!std::memcmp(&marker, &out, sizeof(out)));
        CURVE_EXPECT(api.stage(api.context, tx.id, lease, &r), error);
        return MMS_OK;
    };
    const auto request = CurveRequest(p, false);
    if (stale) {
        CURVE_CHECK(!VerifyCurveLease(p.motion, p.held, p.replacedBone, true));
        return rejects(p.held, request, MMS_E_STALE);
    }
    auto invalid = request;
    invalid.axis = 1;
    invalid.lastFrame = 6;
    CURVE_EXPECT(rejects(source, invalid, MMS_E_UNSUPPORTED), MMS_OK);
    invalid.axis = 6;
    invalid.lastFrame = 12;
    invalid.value = -2;
    CURVE_EXPECT(rejects(source, invalid, MMS_E_ARGUMENT), MMS_OK);
    invalid = request;
    invalid.lastFrame = 24;
    CURVE_EXPECT(rejects(source, invalid, MMS_E_STALE), MMS_OK);
    invalid = request;
    ++invalid.model.generation;
    CURVE_EXPECT(rejects(source, invalid, MMS_E_STALE), MMS_OK);
    CURVE_EXPECT(api.stage(api.context, tx.id, source, &request), MMS_OK);
    CURVE_EXPECT(p.edit.prepare(p.edit.context, tx.id), MMS_OK);
    return MMS_OK; // RAII cancels a prepared native change.
}

MmsResult EditCurve(Probe& p, bool x) {
    const auto& api = p.curves;
    Lease source{p.motion};
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), p.initial.object};
    CURVE_EXPECT(p.motion.createSource(p.motion.context, &query, &source.value), MMS_OK);
    MmsEvaluationSourceInfoV1 info{};
    CURVE_EXPECT(p.motion.describeSource(p.motion.context, source.value, &info), MMS_OK);
    auto request = CurveRequest(p, x);
    MmsBoneCurvePreviewV1 out{Header<MmsBoneCurvePreviewV1>()};
    if (!x) {
        auto drag = request;
        constexpr unsigned count = 4096;
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < count; ++i) {
            drag.value = request.value + double(i) / count;
            CURVE_EXPECT(api.preview(api.context, source.value, &drag, &out), MMS_OK);
            CURVE_CHECK(out.changed == 1 && std::abs(out.value - drag.value) < 1e-12);
        }
        const auto ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
        char summary[128];
        std::snprintf(summary, sizeof(summary), "motion curve edit previews=%u ns/preview=%.1f", count, ns/count);
        p.Log(summary);
        CURVE_EXPECT(CheckCurveState(p, 0), MMS_OK);
        CURVE_EXPECT(CheckCurveGuards(p, source.value, info.hostRevision, false), MMS_OK);
        CURVE_EXPECT(CheckCurveState(p, 0), MMS_OK);
        p.Log("motion curve edit pure preview, Step, scale, adjacency, generation and prepared cancel verified");
    }
    CURVE_EXPECT(api.preview(api.context, source.value, &request, &out), MMS_OK);
    const auto expected = ExpectedCurve(p, request.axis, x ? 2 : 1);
    CURVE_CHECK(out.changed == 1 && !out.reserved && out.frame == request.frame && out.value == request.value &&
        !std::memcmp(&out.first, &expected[0], sizeof(out.first)) &&
        !std::memcmp(&out.last, &expected[1], sizeof(out.last)));
    CurveTransaction tx{p.edit};
    CURVE_EXPECT(p.edit.begin(p.edit.context, Text("Adjust bone handle"), info.hostRevision, &tx.id), MMS_OK);
    CURVE_EXPECT(api.stage(api.context, tx.id, source.value, &request), MMS_OK);
    CURVE_EXPECT(api.stage(api.context, tx.id, source.value, &request), MMS_E_CONFLICT);
    request = {};
    CURVE_EXPECT(p.motion.release(p.motion.context, source.value), MMS_OK);
    CURVE_EXPECT(p.motion.describeSource(p.motion.context, source.value, &info), MMS_E_NOT_FOUND);
    source.value = 0;
    CURVE_EXPECT(p.edit.prepare(p.edit.context, tx.id), MMS_OK);
    CURVE_EXPECT(p.edit.commit(p.edit.context, tx.id), MMS_OK);
    tx.id = 0;
    p.Log(x ? "motion curve edit X linear to Bezier committed after release" :
              "motion curve edit Z outgoing committed after release");
    return MMS_OK;
}

MmsResult MMS_CALL InvokeCurve(void* state, MmsObjectRef, MmsSpan, MmsHandle) {
    try {
        auto& p = *static_cast<Probe*>(state);
        if (p.curveAction == 1) {
            MmsTimelineSelectionV1 current{Header<MmsTimelineSelectionV1>()};
            CURVE_EXPECT(p.selection.readTimeline(p.selection.context, &current, nullptr, 0), MMS_OK);
            CURVE_CHECK(current.modelSlot != UINT32_MAX);
            const MmsSelectionKeyV1 selected{MMS_TIMELINE_BONE, current.modelSlot, 1, 16, 0};
            return p.selection.applyTimeline(p.selection.context, &current, MMS_SELECTION_REPLACE, &selected, 1);
        }
        if (p.curveAction == 2 || p.curveAction == 4) return EditCurve(p, p.curveAction == 4);
        if (p.curveAction == 6) {
            MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>()};
            Lease registration{p.motion};
            MmsBoneMotionInfoV1 active{};
            CURVE_EXPECT(p.motion.createBoneMotionSource(p.motion.context, &query, &registration.value), MMS_OK);
            CURVE_EXPECT(p.motion.describeBoneMotion(p.motion.context, registration.value, &active), MMS_OK);
            query.object = active.object;
            Lease current{p.motion};
            CURVE_EXPECT(p.motion.createSource(p.motion.context, &query, &current.value), MMS_OK);
            MmsEvaluationSourceInfoV1 info{};
            CURVE_EXPECT(p.motion.describeSource(p.motion.context, current.value, &info), MMS_OK);
            CURVE_EXPECT(CheckCurveGuards(p, current.value, info.hostRevision, true), MMS_OK);
            p.Log("motion curve edit retained source readable but stale for preview and stage");
            return MMS_OK;
        }
    } catch (...) { return MMS_E_FAILED; }
    return MMS_E_ARGUMENT;
}

MmsResult CurveCommand(Probe& p, WPARAM action) {
    if (action == 3) return CheckCurveState(p, 0);
    if (action == 5) return CheckCurveState(p, 1);
    if (action == 7 || action == 8) return CheckCurveState(p, 2, action == 8);
    if (action == 2) CURVE_EXPECT(CaptureCurveBaseline(p), MMS_OK);
    p.curveAction = action;
    const auto result = p.ui.invoke(p.ui.context, Text(kCurveCommandId), {}, {});
    p.curveAction = 0;
    return result;
}

MmsResult StartCurveProbe(Probe& p) {
    const auto query = [&](const char* name, auto& table) {
        return p.host->queryService(p.host->context, Text(name), 1, 0, sizeof(table), &table);
    };
    if (!p.editCurves) {
        const auto marker = p.curves;
        CURVE_EXPECT(query(MMS_BONE_CURVE_EDIT_SERVICE, p.curves), MMS_E_UNSUPPORTED);
        CURVE_CHECK(!std::memcmp(&marker, &p.curves, sizeof(marker)));
        p.Log("motion curve edit denied without manifest capability");
        return MMS_OK;
    }
    CURVE_EXPECT(query(MMS_BONE_CURVE_EDIT_SERVICE, p.curves), MMS_OK);
    CURVE_EXPECT(query("mms.edit", p.edit), MMS_OK);
    CURVE_EXPECT(query("mms.ui", p.ui), MMS_OK);
    CURVE_EXPECT(query(MMS_SELECTION_SERVICE, p.selection), MMS_OK);
    CURVE_CHECK(p.curves.h.size == sizeof(p.curves) && p.curves.h.major == 1 && !p.curves.h.minor &&
        p.curves.context && p.curves.stage && p.curves.preview);
    CURVE_CHECK(p.edit.h.size == sizeof(p.edit) && p.edit.h.major == 1 && !p.edit.h.minor &&
        p.edit.begin && p.edit.cancel && p.edit.prepare && p.edit.commit);
    CURVE_CHECK(p.selection.h.size == sizeof(p.selection) && p.selection.h.major == 1 &&
        !p.selection.h.minor && p.selection.context && p.selection.beginPanelMove &&
        p.selection.readPanelRange && p.selection.beginPanelMarquee && p.selection.updatePanelMarquee &&
        p.selection.readRows && p.selection.applyRows && p.selection.applyModelGroups);
    CURVE_CHECK(p.ui.registerCommand && p.ui.invoke && p.ui.unregisterItem &&
        p.selection.readTimeline && p.selection.applyTimeline && p.selection.readModelMarks && p.selection.readBoneEdits);
    MmsCommandDescV1 command{};
    command.info.h = Header<MmsCommandDescV1>();
    command.info.id = Text(kCurveCommandId);
    command.info.ownerPlugin = Text("org.mms.test.bonecurve");
    command.info.label = Text("Bone curve probe");
    command.info.flags = MMS_COMMAND_INVOKE_ONLY;
    command.context = &p;
    command.getState = [](void*, MmsObjectRef, MmsCommandStateV1* out) -> MmsResult {
        *out = {Header<MmsCommandStateV1>(), 1, 0, 1, 0, {}};
        return MMS_OK;
    };
    command.invoke = InvokeCurve;
    return p.ui.registerCommand(p.ui.context, &command, &p.curveCommand);
}
#undef CURVE_EXPECT
#undef CURVE_CHECK
