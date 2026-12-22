// Independently check the PMM fixture with only the public motion and
// sampling services. A registration at a union frame is not a scalar key.
const char* VerifyCurveLease(const MmsEvaluationApiV1& api, MmsHandle source, MmsId bone, bool quaternion) {
    using namespace mms::sdk;
    const auto ctx = api.context;
    MmsEvaluationBoneV1 channel{};
    MmsBoneCurveInfoV1 info{};
    if (api.boneAt(ctx, source, 0, &channel) != MMS_OK || !Same(channel.id, bone) ||
        api.queryData(ctx, source, 0, Text(MMS_EVALUATION_DATA_BONE_CURVES), nullptr, 0) != MMS_OK ||
        api.queryData(ctx, source, 0, Text(MMS_EVALUATION_DATA_BONE_CURVE_KEYS), nullptr, 0) != MMS_OK ||
        ReadBoneCurveInfo(api, source, 0, info) != MMS_OK || !Same(info.bone, bone) ||
        info.flags != (MMS_BONE_CURVE_AUTHORED | (quaternion ? MMS_BONE_CURVE_QUATERNION : 0u)))
        return "curve source identity or rotation mode";
    constexpr int middle[]{9, 6, 8, 11, 22, 15, 12, 13, 14};
    constexpr double values[][3]{
        {0,9,24}, {-2,4,6}, {1,3,2}, {0,0,45}, {170,-510,735.125}, {0,0,-30},
        {1,2.5,4}, {1,1.8125,2.5}, {1,1.4375,1.75}
    };
    for (unsigned axis = 0; axis < MMS_BONE_CURVE_AXIS_COUNT; ++axis) {
        MmsBoneCurvePageV1 page{};
        if (info.keyCounts[axis] != 3 || ReadBoneCurvePage(api, source, 0, bone, axis, 0, page) != MMS_OK ||
            page.keyCount != 3 || page.totalKeys != 3) return "axis count or read";
        const uint32_t mode = axis == 1 ? MMS_BONE_CURVE_STEP :
            axis == 2 ? MMS_BONE_CURVE_BEZIER : MMS_BONE_CURVE_LINEAR;
        for (unsigned k = 0; k < 3; ++k) {
            const auto& v = page.keys[k];
            if (v.frame != (k == 0 ? 0 : k == 1 ? middle[axis] : 24) || v.value != values[axis][k] ||
                v.interpolation != mode || v.tangent != MMS_BONE_TANGENT_FREE ||
                v.inSlope != -.25 || v.outSlope != .5 || v.inWeight != .125 || v.outWeight != .625)
                return "independent key, winding or tangent";
        }
        MmsBoneCurvePageV1 tail{};
        if (ReadBoneCurvePage(api, source, 0, bone, axis, 1, tail) != MMS_OK || tail.keyCount != 2 ||
            std::memcmp(page.keys + 1, tail.keys, 2 * sizeof(page.keys[0]))) return "axis-relative paging";
    }
    MmsBoneChannelsV1 pose{};
    if (api.sampleBone(ctx, source, bone, {11,60}, &pose) != MMS_OK) return "sample independent curves";
    const auto close = [](double x, double y) { return std::abs(x-y) < 1e-5; };
    if (!close(pose.position[0], 5.5) || !close(pose.position[1], -2) || !close(pose.position[2], 3.03125) ||
        !close(pose.scale[0], 1.6875) || !close(pose.scale[4], 1.34375) || !close(pose.scale[8], 1.171875) ||
        !close(std::abs(pose.rotation[1]), quaternion ? 1 : 0) ||
        !close(std::abs(pose.rotation[3]), quaternion ? 0 : 1) ||
        !close(pose.rotation[0], 0) || !close(pose.rotation[2], 0)) return "rotation union or fractional pose";
    return nullptr;
}

const char* InspectCurveSource(Probe& p) {
    const auto& api = p.motion;
    auto* ctx = api.context;
    Lease registered{api}, current{api};
    MotionRows rows;
    if (!ReadRows(p, registered, rows)) return "curve fixture registrations";
    const auto bone = rows.tracks[0].bone;
    for (int frame : {0,6,8,9,11,12,13,14,15,22,24})
        if (!Frame(rows, 0, frame)) return "missing registration in the union";
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), rows.info.object};
    const bool quaternion = p.valuePass == 1;
    const auto created = quaternion ?
        api.createSourceChannels(ctx, &query, MMS_EVALUATION_CAP_BONE_CHANNELS, &current.value) :
        api.createSource(ctx, &query, &current.value);
    if (created != MMS_OK) return "independent sampling lease";
    if (const auto* error = VerifyCurveLease(api, current.value, bone, quaternion)) return error;
    MmsBoneCurveInfoV1 native{};
    if (mms::sdk::ReadBoneCurveInfo(api, current.value, 1, native) != MMS_OK || native.flags ||
        api.queryData(ctx, current.value, 1, Text(MMS_EVALUATION_DATA_BONE_CURVE_KEYS), nullptr, 0) != MMS_E_UNSUPPORTED ||
        api.queryData(ctx, registered.value, 0, Text(MMS_EVALUATION_DATA_BONE_CURVES), nullptr, 0) != MMS_E_UNSUPPORTED)
        return "native row or wrong source type";
    MmsBoneCurvePageV1 wrong{};
    if (mms::sdk::ReadBoneCurvePage(api, current.value, 0, native.bone, 0, 0, wrong) != MMS_E_STALE)
        return "wrong axis owner";
    if (p.held) {
        if (Same(rows.info.object, p.initial.object) || !Same(bone, p.replacedBone) ||
            std::memcmp(rows.info.registeredKeyDigest, p.initial.registeredKeyDigest, 32))
            return "different registrations or persistent identity";
        const char* failure = nullptr;
        constexpr unsigned count = 8192;
        double ns = 0;
        std::thread reader([&] {
            failure = VerifyCurveLease(api, p.held, bone, !quaternion);
            if (failure) return;
            MmsBoneCurvePageV1 page{};
            const auto start = std::chrono::steady_clock::now();
            for (unsigned i = 0; i < count; ++i) {
                if (mms::sdk::ReadBoneCurvePage(api, p.held, 0, bone, 4, 0, page) != MMS_OK ||
                    page.keyCount != 3 || page.keys[2].value != 735.125) {
                    failure = "worker curve page";
                    return;
                }
            }
            ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / count;
        });
        reader.join();
        if (failure) return failure;
        if (api.release(ctx, p.held) != MMS_OK) return "release sampling lease";
        const auto old = p.held;
        p.held = 0;
        if (mms::sdk::ReadBoneCurveInfo(api, old, 0, native) != MMS_E_NOT_FOUND) return "released sampling lease";
        char summary[144];
        std::snprintf(summary, sizeof(summary),
            "motion previous sampling lease verified quaternion=%u pages=%u ns/page=%.1f", unsigned(!quaternion), count, ns);
        p.Log(summary);
    }
    p.initial = rows.info;
    p.replacedBone = bone;
    if (api.retain(ctx, current.value, &p.held) != MMS_OK) return "retain sampling lease";
    ++p.valuePass;
    p.Log(quaternion ? "motion independent quaternion verified" : "motion independent Euler verified");
    return nullptr;
}
