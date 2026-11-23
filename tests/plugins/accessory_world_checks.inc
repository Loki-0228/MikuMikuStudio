constexpr MmsTime PositiveTime{7, 30};
constexpr MmsTime NegativeTime{-6, 30};
constexpr std::array<std::array<double, 3>, 2> RestOrigins{{{2, -3, 4}, {-5, 1, 3}}};

MmsResult QueryWorld(Probe& p) {
    static_assert(offsetof(MmsEvaluationApiV1_27, sampleAccessoryTransform) == sizeof(MmsEvaluationApiV1_26));
    static_assert(sizeof(MmsEvaluationApiV1_27) == 648);
    static_assert(sizeof(MmsAccessoryTransformV1) == 168);
    struct Previous { MmsEvaluationApiV1_26 api; uint64_t canary = 97; } old;
    const auto query = [&](uint16_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, EvaluationService, 1, minor, bytes, out);
    };
    if (query(26, sizeof(old), &old) != MMS_OK || old.canary != 97 ||
        query(27, sizeof(old.api), &old) != MMS_E_ARGUMENT || old.canary != 97 ||
        query(20, sizeof(p.signedScene), &p.signedScene) != MMS_OK || !p.signedScene.evaluateSignedFrame ||
        !p.signedScene.createSignedSceneSource || query(27, sizeof(p.world), &p.world) != MMS_OK ||
        !p.world.sampleAccessoryTransform) return p.Fail("accessory world negotiation or old table boundary failed");
    MmsEvaluationApiV1_4 newest{}, previous{};
    std::memcpy(&newest, &p.world, sizeof(newest));
    std::memcpy(&previous, &old.api, sizeof(previous));
    MmsEvaluationCapsV1 caps{}, oldCaps{};
    if (newest.h.size != sizeof(p.world) || newest.h.minor != 27 || newest.context != p.base.context ||
        newest.getCapabilities(newest.context, &caps) != MMS_OK ||
        previous.getCapabilities(previous.context, &oldCaps) != MMS_OK ||
        (caps.flags ^ oldCaps.flags) != MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM ||
        !(caps.flags & MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM))
        return p.Fail("accessory world capability disagrees with the versioned prefix");
    p.Log("accessory world 1.27 verified version and capability with guarded 1.26 prefix");
    return MMS_OK;
}

MmsResult CaptureRig(const Probe& p, Lease& rig) {
    const MmsEvaluationSignedSceneQueryV1 query{Header<MmsEvaluationSignedSceneQueryV1>(), 0,
        MMS_EVALUATION_SIGNED_SCENE_SKELETON, 0};
    return p.signedScene.createSignedSceneSource(p.base.context, &query, &rig.handle);
}

MmsResult EvaluateRig(const Probe& p, MmsHandle rig, MmsTime time, Lease& frame) {
    const MmsEvaluationFrameQueryV1 query{Header<MmsEvaluationFrameQueryV1>(), rig, time, 0, 0, 0, 0};
    return p.signedScene.evaluateSignedFrame(p.base.context, &query, &frame.handle);
}

using Point = std::array<double, 3>;
using Matrix = std::array<double, 16>;

Point TransformPoint(const Point& point, const float* matrix) {
    Point transformed{};
    for (size_t column = 0; column < transformed.size(); ++column) {
        transformed[column] = matrix[12 + column];
        for (size_t row = 0; row < point.size(); ++row)
            transformed[column] += point[row] * matrix[row * 4 + column];
    }
    return transformed;
}

// Transform four independent points with scalar geometry. Reconstructing rows
// from those points avoids sharing the host's matrix multiplication kernel.
Matrix ExpectedWorld(const MmsAccessoryMotionPoseV1& local, int index, const float* bone) {
    std::array<Point, 4> points{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}}};
    constexpr std::array<size_t, 3> order{2, 0, 1};
    for (auto& point : points) {
        for (auto& axis : point) axis *= local.scale * 10.0;
        for (size_t axis : order) {
            const auto a = (axis + 1) % 3, b = (axis + 2) % 3;
            const double angle = local.rotation[axis];
            const double cosine = std::cos(angle), sine = std::sin(angle);
            const double alpha = point[a], beta = point[b];
            point[a] = alpha * cosine - beta * sine;
            point[b] = alpha * sine + beta * cosine;
        }
        for (size_t axis = 0; axis < point.size(); ++axis) point[axis] += local.position[axis];
        if (bone) {
            for (size_t axis = 0; axis < point.size(); ++axis) point[axis] += RestOrigins[size_t(index)][axis];
            point = TransformPoint(point, bone);
        }
    }
    Matrix expected{};
    for (size_t column = 0; column < 3; ++column) {
        expected[12 + column] = points[3][column];
        for (size_t row = 0; row < 3; ++row)
            expected[row * 4 + column] = points[row][column] - points[3][column];
    }
    expected[15] = 1;
    return expected;
}

bool CloseMatrix(const float* actual, const Matrix& expected) {
    for (size_t i = 0; i < expected.size(); ++i)
        if (!std::isfinite(actual[i]) || std::abs(double(actual[i]) - expected[i]) >
            0.00008 * (1.0 + std::abs(expected[i]))) return false;
    return true;
}

MmsResult CheckWorld(const Probe& p, MmsHandle source, MmsHandle frame, MmsTime time,
    const SceneObjects& objects, int parent, MmsAccessoryTransformV1& out) {
    if (const auto status = p.world.sampleAccessoryTransform(p.base.context, source, frame, time, &out))
        return status;
    MmsAccessoryMotionPoseV1 local{};
    if (const auto status = p.api.sampleAccessoryMotion(p.base.context, source, time, &local)) return status;
    if (!HeaderValid<MmsAccessoryTransformV1>(out.h) ||
        !HeaderValid<MmsAccessoryMotionPoseV1>(out.local.h) ||
        std::memcmp(&local, &out.local, sizeof(local)))
        return p.Fail("accessory world query changed the frozen local motion");
    if (parent < 0) {
        if (local.parentKind != MMS_ACCESSORY_MOTION_PARENT_NONE ||
            !CloseMatrix(out.localToWorld, ExpectedWorld(local, parent, nullptr)))
            return p.Fail("unbound accessory matrix differed from scaled rotation and translation");
        return MMS_OK;
    }
    if (local.parentKind != MMS_ACCESSORY_MOTION_PARENT_BONE ||
        !Equal(local.parentModel, objects.model) || !Equal(local.parentBone, objects.bones[parent]))
        return p.Fail("accessory world resolved the wrong frozen parent");
    MmsEvaluationSceneModelV1 model{};
    MmsEvaluationScenePoseV1 pose{};
    if (const auto status = p.base.frameModelAt(p.base.context, frame, 0, &model)) return status;
    if (const auto status = p.base.readBonePose(p.base.context, frame, 0, uint32_t(parent), &pose)) return status;
    if (!Equal(model.object, local.parentModel) || !Equal(pose.bone, local.parentBone))
        return p.Fail("the frozen parent frame did not identify the fixture's parent bone");
    if (CloseMatrix(out.localToWorld, ExpectedWorld(local, parent, pose.scaled)))
        return p.Fail("attachment fixture did not distinguish a scaled bone from its rigid matrix");
    if (!CloseMatrix(out.localToWorld, ExpectedWorld(local, parent, pose.rigid)))
        return p.Fail("attached accessory matrix differed from rigid bone and nonzero rest origin");
    return MMS_OK;
}

bool WorldFailure(const Probe& p, MmsHandle source, MmsHandle frame, MmsTime time, MmsResult expected) {
    MmsAccessoryTransformV1 value{};
    value.localToWorld[0] = 987;
    const auto before = value;
    const auto result = p.world.sampleAccessoryTransform(p.base.context, source, frame, time, &value);
    if (result == expected && !std::memcmp(&before, &value, sizeof(value))) return true;
    char message[200];
    std::snprintf(message, sizeof(message), "accessory world failure status %d expected %d, or touched caller output",
        int(result), int(expected));
    p.Log(message);
    return false;
}

MmsResult CheckWorldInitial(Probe& p) {
    if (const auto status = CaptureRig(p, p.rig)) return status;
    if (const auto status = EvaluateRig(p, p.rig.handle, PositiveTime, p.positive)) return status;
    if (const auto status = EvaluateRig(p, p.rig.handle, NegativeTime, p.negative)) return status;
    if (const auto status = CheckWorld(p, p.original.handle, p.positive.handle, PositiveTime, p.first, 1,
            p.firstPositive)) return status;
    if (const auto status = CheckWorld(p, p.original.handle, p.negative.handle, NegativeTime, p.first, 0,
            p.firstNegative)) return status;
    MmsAccessoryTransformV1 sample{};
    if (const auto status = CheckWorld(p, p.original.handle, 0, {4 * Large - 1, 30 * Large}, p.first, -1, sample))
        return status;
    Lease hidden{p.base}, zero{p.base};
    if (const auto status = EvaluateRig(p, p.rig.handle, {4, 30}, hidden)) return status;
    if (const auto status = CheckWorld(p, p.original.handle, hidden.handle, {8, 60}, p.first, 0, sample)) return status;
    if (const auto status = EvaluateRig(p, p.rig.handle, {0, 1}, zero)) return status;
    if (const auto status = CheckWorld(p, p.original.handle, zero.handle, {0, 30}, p.first, -1, sample)) return status;
    p.Log("accessory world 1.27 verified hidden parent cuts and signed rigid matrices with nonzero rest origins");
    if (!WorldFailure(p, p.original.handle, 0, PositiveTime, MMS_E_NOT_READY) ||
        !WorldFailure(p, p.original.handle, 0, NegativeTime, MMS_E_NOT_READY) ||
        !WorldFailure(p, p.original.handle, p.rig.handle, PositiveTime, MMS_E_UNSUPPORTED) ||
        !WorldFailure(p, p.original.handle, p.negative.handle, PositiveTime, MMS_E_ARGUMENT) ||
        !WorldFailure(p, p.original.handle, p.positive.handle, {1, 0}, MMS_E_ARGUMENT) ||
        !WorldFailure(p, p.original.handle, UINT64_MAX, PositiveTime, MMS_E_NOT_FOUND) ||
        !WorldFailure(p, p.rig.handle, p.positive.handle, PositiveTime, MMS_E_UNSUPPORTED) ||
        !WorldFailure(p, UINT64_MAX, p.positive.handle, PositiveTime, MMS_E_NOT_FOUND)) return MMS_E_FAILED;
    MmsResult worker = MMS_E_FAILED;
    std::thread run([&] {
        MmsAccessoryTransformV1 sampled{};
        worker = CheckWorld(p, p.original.handle, p.negative.handle, {-12, 60}, p.first, 0, sampled);
    });
    run.join();
    if (worker != MMS_OK) return worker;
    p.Log("accessory world 1.27 verified worker-safe rational pairing and atomic invalid frame rejection");
    return MMS_OK;
}

MmsResult CheckWorldReplacement(Probe& p, unsigned stage) {
    MmsAccessoryTransformV1 past{};
    if (const auto status = CheckWorld(p, p.original.handle, p.negative.handle, NegativeTime, p.first, 0, past))
        return status;
    if (!std::equal(std::begin(past.localToWorld), std::end(past.localToWorld), std::begin(p.firstNegative.localToWorld)))
        return p.Fail("replacement changed the old paired accessory world matrix");
    if (stage == 4) {
        p.Log("accessory world 1.27 verified frozen pair after both live objects were removed");
        return MMS_OK;
    }
    SceneObjects live{};
    if (const auto status = p.ReadScene(live, false)) return status;
    Lease rig{p.base}, frame{p.base}, source{p.base};
    if (const auto status = p.Capture(live.accessory, source.handle)) return status;
    if (const auto status = CaptureRig(p, rig)) return status;
    if (const auto status = EvaluateRig(p, rig.handle, NegativeTime, frame)) return status;
    MmsAccessoryTransformV1 fresh{};
    if (const auto status = CheckWorld(p, source.handle, frame.handle, NegativeTime, live, 0, fresh)) return status;
    if (!WorldFailure(p, source.handle, p.negative.handle, NegativeTime, MMS_E_STALE) ||
        !WorldFailure(p, p.original.handle, frame.handle, NegativeTime, MMS_E_STALE)) return MMS_E_FAILED;
    if (stage == 2) p.Log("accessory world 1.27 verified reloaded pair and stale cross-project rejection");
    return MMS_OK;
}

MmsResult CheckLiveWorld(Probe& p, MmsTime time, const MmsAccessoryTransformV1& expected) {
    const auto exe = GetModuleHandleW(nullptr);
    using TimeFn = float (__cdecl*)();
    using MatrixFn = float* (__cdecl*)(float*, int);
    const auto timeAddress = GetProcAddress(exe, "ExpGetFrameTime");
    const auto matrixAddress = GetProcAddress(exe, "ExpGetAcsWorldMat");
    TimeFn getTime{};
    MatrixFn getMatrix{};
    static_assert(sizeof(getTime) == sizeof(timeAddress) && sizeof(getMatrix) == sizeof(matrixAddress));
    std::memcpy(&getTime, &timeAddress, sizeof(getTime));
    std::memcpy(&getMatrix, &matrixAddress, sizeof(getMatrix));
    if (!getTime || !getMatrix) return p.Fail("native accessory matrix export missing");
    const int64_t frame = time.numerator * 30 / int64_t(time.denominator);
    // The legacy export expresses a stopped signed frame as uint32 seconds.
    const float renderTime = static_cast<float>(double(uint32_t(frame)) / 30.0);
    if (!Near(getTime(), renderTime))
        return MMS_E_NOT_READY;
    float live[16]{};
    if (getMatrix(live, 0) != live) return p.Fail("native accessory matrix export did not return its output");
    Matrix oracle{};
    std::copy(std::begin(expected.localToWorld), std::end(expected.localToWorld), oracle.begin());
    if (!CloseMatrix(live, oracle)) {
        auto& pending = p.liveMatrixPending[time.numerator < 0 ? 0 : 1];
        if (!pending) {
            char message[240];
            std::snprintf(message, sizeof(message), "waiting for native accessory transform at %lld: origin (%g,%g,%g) expected (%g,%g,%g)",
                static_cast<long long>(time.numerator), double(live[12]), double(live[13]), double(live[14]),
                oracle[12], oracle[13], oracle[14]);
            p.Log(message);
            pending = true;
        }
        return MMS_E_NOT_READY;
    }
    p.Log(time.numerator >= 0 ? "accessory world 1.27 matched native attachment renderer on ordinary positive seek" :
        "accessory world 1.27 matched native attachment renderer on ordinary negative seek");
    return MMS_OK;
}
