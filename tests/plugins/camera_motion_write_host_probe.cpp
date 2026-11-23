#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/evaluation.h>
#include <mms/scene.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <thread>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
constexpr wchar_t WindowClass[] = L"MMSCameraMotionWriteProbe";
constexpr UINT Inspect = WM_APP + 0x62;
constexpr MmsString Service{"mms.scene.evaluate", 18};

using CameraKey = MmsCameraMotionKeyV1;
struct Snapshot {
    MmsCameraMotionInfoV1 info{};
    std::vector<CameraKey> keys;
};
struct ParentRig {
    MmsObjectRef model{};
    std::array<MmsId, 2> bones{};
};
struct Probe {
    const MmsHostV1* host;
    MmsEvaluationApiV1_13 read{};
    MmsEvaluationApiV1_14 write{};
    MmsEvaluationApiV1_15 evaluate{};
    MmsEvaluationApiV1_16 authored{};
    MmsEvaluationApiV1_17 curveEdit{};
    MmsEvaluationApiV1_18 positiveEdit{};
    Snapshot original, edited;
    MmsHandle source = 0;
    ParentRig rig{};
    ParentRig reopenedRig{};
    MmsHandle boundSource = 0;
    std::array<CameraKey, 5> proposed{};
    HMODULE module = nullptr;
    HWND window = nullptr;

    const MmsEvaluationApiV1_7& Base() const { return read.base.base.base.base.base.base; }
    void* Context() const { return Base().context; }
    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* message, MmsResult actual = MMS_E_FAILED) const {
        char line[240];
        std::snprintf(line, sizeof(line), "camera write probe failed: %s (status %d)", message, int(actual));
        Log(line);
        return MMS_E_FAILED;
    }
    MmsResult Read(MmsHandle handle, Snapshot& out) const {
        if (const auto result = read.describeCameraMotion(Context(), handle, &out.info); result != MMS_OK) return result;
        if (out.info.keyCount > MMS_MOTION_MAX_KEYS_PER_READ) return MMS_E_ARGUMENT;
        out.keys.resize(out.info.keyCount);
        return read.readCameraMotionKeys(Context(), handle, 0, out.info.keyCount, out.keys.data());
    }
    MmsResult Capture(MmsHandle& handle) const {
        MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>()};
        return write.base.createCameraMotionSource(Context(), &query, &handle);
    }
    MmsResult CaptureSampling(MmsHandle& handle, uint64_t bound = 0) const {
        if (!authored.createCameraSamplingSource) return MMS_E_VERSION;
        const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), bound};
        return authored.createCameraSamplingSource(Context(), &query, &handle);
    }
    MmsResult ReplaceCurves(MmsHandle handle, const MmsCameraCurveReplaceV1& batch) const {
        return curveEdit.replaceNegativeCameraMotionCurves
            ? curveEdit.replaceNegativeCameraMotionCurves(Context(), handle, &batch) : MMS_E_VERSION;
    }
    MmsResult ReplacePositiveCurves(MmsHandle handle, const MmsPositiveCameraCurvesV1& batch) const {
        return positiveEdit.replacePositiveCameraMotionCurves
            ? positiveEdit.replacePositiveCameraMotionCurves(Context(), handle, &batch) : MMS_E_VERSION;
    }
    MmsResult Replace(MmsHandle handle, const MmsCameraMotionReplaceV1& batch) const {
        return write.replaceSignedCameraMotionRange(Context(), handle, &batch);
    }
    MmsResult Sample(MmsHandle handle, MmsTime time, MmsCameraMotionSampleV1& sample) const {
        return evaluate.sampleCameraMotion(Context(), handle, time, &sample);
    }
};

struct Lease {
    const Probe& owner;
    MmsHandle handle = 0;
    ~Lease() { if (handle) owner.Base().release(owner.Context(), handle); }
};

template<class T> bool Identical(const T& left, const T& right) {
    return std::memcmp(&left, &right, sizeof(T)) == 0;
}
bool SameKeys(const Snapshot& a, const Snapshot& b) {
    return a.keys.size() == b.keys.size() && std::equal(a.keys.begin(), a.keys.end(), b.keys.begin(),
                                                      [](const auto& x, const auto& y) { return Identical(x, y); });
}

MmsCameraMotionSampleV1 CameraPose(const CameraKey& key) {
    MmsCameraMotionSampleV1 pose{};
    pose.h = Header<MmsCameraMotionSampleV1>();
    std::copy_n(key.position, 3, pose.position);
    std::copy_n(key.rotation, 3, pose.rotationRadians);
    pose.distance = key.distance;
    pose.fovDegrees = key.fovDegrees;
    pose.orthographic = key.orthographic;
    pose.parentKind = key.parentKind;
    pose.parentModel = key.parentModel;
    pose.parentBone = key.parentBone;
    return pose;
}

MmsResult ExpectSample(const Probe& p, MmsHandle source, MmsTime time, const MmsCameraMotionSampleV1& expected,
                       const char* scenario) {
    MmsCameraMotionSampleV1 sampled{};
    const auto result = p.Sample(source, time, sampled);
    if (result != MMS_OK || !Identical(sampled, expected)) return p.Fail(scenario, result);
    return MMS_OK;
}

MmsResult FrozenOriginalSamples(const Probe& p) {
    if (ExpectSample(p, p.source, {-7, 30}, CameraPose(p.original.keys.front()),
                     "1.15 original frozen negative sample") != MMS_OK ||
        ExpectSample(p, p.source, {1, 2}, CameraPose(p.original.keys[2]),
                     "1.15 original frozen positive sample") != MMS_OK) return MMS_E_FAILED;
    return MMS_OK;
}

MmsResult CheckEditedSamples(const Probe& p, MmsHandle source, const Snapshot& snapshot) {
    const auto& first = snapshot.keys[0];
    const auto& negative = snapshot.keys[1];
    const auto& zero = snapshot.keys[2];
    const auto& curved = snapshot.keys[3];
    const auto& cut = snapshot.keys[4];
    const auto& final = snapshot.keys[5];
    if (ExpectSample(p, source, {-1, 1}, CameraPose(first), "1.15 left endpoint holds") != MMS_OK ||
        ExpectSample(p, source, {2, 1}, CameraPose(final), "1.15 right endpoint holds") != MMS_OK ||
        ExpectSample(p, source, {0, 1}, CameraPose(zero), "1.15 exact frame zero") != MMS_OK ||
        ExpectSample(p, source, {-2, 30}, CameraPose(negative), "1.15 exact negative key") != MMS_OK)
        return MMS_E_FAILED;

    // The negative interval ending at zero is linear: -1/20 s is frame -1.5,
    // a quarter of the way from -2 to zero. Projection stays on the left.
    auto linear = CameraPose(negative);
    const auto quarter = [](double a, double b) { return double(float((3 * a + b) / 4)); };
    for (unsigned axis = 0; axis < 3; ++axis) {
        linear.position[axis] = quarter(negative.position[axis], zero.position[axis]);
        linear.rotationRadians[axis] = quarter(negative.rotation[axis], zero.rotation[axis]);
    }
    linear.distance = quarter(negative.distance, zero.distance);
    linear.fovDegrees = quarter(negative.fovDegrees, zero.fovDegrees);
    if (ExpectSample(p, source, {-1, 20}, linear, "1.15 linear sample between negative key and zero") != MMS_OK)
        return MMS_E_FAILED;

    // Between zero and 18, Z uses x=(0,127), y=(127,127); all other lanes
    // are linear. At frame nine the cubic parameter is 1/2, giving Y=7/8.
    auto nonlinear = CameraPose(zero);
    const auto midpoint = [](double a, double b) { return double(float((a + b) / 2)); };
    for (unsigned axis = 0; axis < 3; ++axis) {
        nonlinear.position[axis] = midpoint(zero.position[axis], curved.position[axis]);
        nonlinear.rotationRadians[axis] = midpoint(zero.rotation[axis], curved.rotation[axis]);
    }
    nonlinear.position[2] = double(float((zero.position[2] + 7 * curved.position[2]) / 8));
    nonlinear.distance = midpoint(zero.distance, curved.distance);
    nonlinear.fovDegrees = midpoint(zero.fovDegrees, curved.fovDegrees);
    // This rational time rounds to frame 19 as a double. Registration
    // still has to test the exact rational boundary before switching.
    constexpr int64_t fine = 10000000000000000LL;
    if (ExpectSample(p, source, {3, 10}, nonlinear, "1.15 upper native curve controls the Z lane") != MMS_OK ||
        ExpectSample(p, source, {37, 60}, CameraPose(curved), "1.15 adjacent native key holds left pose") != MMS_OK ||
        ExpectSample(p, source, {19 * fine - 1, 30 * fine}, CameraPose(curved),
                     "1.15 rational time immediately before cut holds left pose") != MMS_OK ||
        ExpectSample(p, source, {19, 30}, CameraPose(cut), "1.15 exact cut switches projection and pose") != MMS_OK)
        return MMS_E_FAILED;
    return MMS_OK;
}

void Controls(CameraKey& key, unsigned offset) {
    for (unsigned lane = 0; lane < 6; ++lane) {
        key.interpolation[0][lane] = uint8_t(12 + offset + lane);
        key.interpolation[1][lane] = uint8_t(29 + offset + lane);
        key.interpolation[2][lane] = uint8_t(84 + offset + lane);
        key.interpolation[3][lane] = uint8_t(103 + offset + lane);
    }
}

MmsCameraMotionReplaceV1 Batch(const Probe& p) {
    return {Header<MmsCameraMotionReplaceV1>(), -10, 20, {p.proposed.data(), p.proposed.size(), sizeof(CameraKey), 1}};
}

MmsResult Prepare(Probe& p) {
    if (p.source) return MMS_E_CONFLICT;
    if (auto result = p.Capture(p.source); result != MMS_OK) return result;
    if (auto result = p.Read(p.source, p.original); result != MMS_OK) return result;
    const auto& keys = p.original.keys;
    if (keys.size() != 4 || keys[0].frame != -7 || keys[1].frame || keys[2].frame != 15 || keys[3].frame != 31 ||
        p.original.info.playheadFrame != -5 || !(p.original.info.flags & MMS_CAMERA_MOTION_ACTIVE_CAMERA) ||
        keys[0].flags != MMS_MOTION_KEY_SELECTED || keys[2].interpolation[0][0] != 12)
        return p.Fail("1.13 read-only baseline");
    if (FrozenOriginalSamples(p) != MMS_OK) return MMS_E_FAILED;
    MmsCameraMotionSampleV1 workerSample{};
    MmsResult workerStatus = MMS_E_FAILED;
    std::thread worker([&] { workerStatus = p.Sample(p.source, {-7, 30}, workerSample); });
    worker.join();
    if (workerStatus != MMS_OK || !Identical(workerSample, CameraPose(keys.front())))
        return p.Fail("1.15 worker reads a frozen sample", workerStatus);
    for (const auto invalid : {MmsTime{0, 0}, MmsTime{(std::numeric_limits<int64_t>::max)(), 1},
                               MmsTime{(std::numeric_limits<int64_t>::min)(), 1}}) {
        const auto guard = workerSample;
        const auto status = p.Sample(p.source, invalid, workerSample);
        if (status != MMS_E_ARGUMENT || !Identical(workerSample, guard))
            return p.Fail("1.15 invalid rational time leaves output intact", status);
    }

    p.proposed = {keys[0], keys[0], keys[1], keys[2], keys[2]};
    auto& changed = p.proposed[0];
    changed.flags = MMS_MOTION_KEY_NATIVE_CONTROLS;
    changed.position[0] = 8.75;
    changed.rotation[1] = .5;
    changed.distance = -52.5;
    changed.fovDegrees = 48;
    changed.orthographic = 1;
    Controls(changed, 0);
    auto& insertedNegative = p.proposed[1];
    insertedNegative = changed;
    insertedNegative.frame = -2;
    insertedNegative.flags |= MMS_MOTION_KEY_SELECTED;
    insertedNegative.position[1] = 12.5;
    insertedNegative.rotation[2] = -.125;
    insertedNegative.distance = -58;
    insertedNegative.fovDegrees = 58;
    insertedNegative.orthographic = 0;
    Controls(insertedNegative, 4);
    p.proposed[3].frame = 18;
    p.proposed[3].position[2] = -3.25;
    p.proposed[3].orthographic = 0;
    for (unsigned lane = 0; lane < 6; ++lane) {
        p.proposed[3].interpolation[0][lane] = p.proposed[3].interpolation[1][lane] = 0;
        p.proposed[3].interpolation[2][lane] = p.proposed[3].interpolation[3][lane] = 127;
    }
    p.proposed[3].interpolation[1][2] = 127;
    p.proposed[4].frame = 19;
    p.proposed[4].position[2] = 22;
    p.proposed[4].orthographic = 1;
    for (auto& key : p.proposed) {
        key.parentKind = MMS_CAMERA_MOTION_PARENT_NONE;
        key.parentBone = {};
        key.parentModel = {};
    }
    p.Log("camera write 1.13 baseline captured");
    p.Log("camera sample 1.15 negotiated and tested on worker; invalid times preserve output");
    return MMS_OK;
}

MmsResult RejectInvalid(Probe& p) {
    if (!p.source || p.proposed[0].frame != -7) return MMS_E_NOT_READY;
    auto check = [&](const char* scenario, const MmsCameraMotionReplaceV1& batch) {
        const auto status = p.Replace(p.source, batch);
        if (status == MMS_E_ARGUMENT) return true;
        p.Fail(scenario, status);
        return false;
    };

    auto malformed = Batch(p);
    malformed.firstFrame = 21;
    if (!check("reversed range", malformed)) return MMS_E_FAILED;
    malformed = Batch(p);
    malformed.keys.stride -= 1;
    if (!check("truncated stride", malformed)) return MMS_E_FAILED;
    malformed = Batch(p);
    malformed.keys.data = nullptr;
    if (!check("nonempty null span", malformed)) return MMS_E_FAILED;
    auto invalidKeys = p.proposed;
    malformed = Batch(p);
    malformed.keys.data = invalidKeys.data();
    invalidKeys[1].frame = invalidKeys[0].frame;
    if (!check("duplicate frame", malformed)) return MMS_E_FAILED;
    invalidKeys = p.proposed;
    invalidKeys[2].frame = 1;
    if (!check("cross-zero replacement omits frame zero", malformed)) return MMS_E_FAILED;
    invalidKeys = p.proposed;
    invalidKeys.back().frame = 21;
    if (!check("key beyond interval", malformed)) return MMS_E_FAILED;
    invalidKeys = p.proposed;
    invalidKeys[0].interpolation[0][0] = 128;
    if (!check("native control above 127", malformed)) return MMS_E_FAILED;
    invalidKeys = p.proposed;
    invalidKeys.back().position[2] = std::numeric_limits<double>::quiet_NaN();
    if (!check("nonfinite last key", malformed)) return MMS_E_FAILED;
    invalidKeys = p.proposed;
    invalidKeys.back().orthographic = 1;
    invalidKeys.back().distance = 0;
    if (!check("zero orthographic distance on last key", malformed)) return MMS_E_FAILED;
    invalidKeys.back().distance = std::numeric_limits<float>::denorm_min();
    if (!check("unrepresentable orthographic scale on last key", malformed)) return MMS_E_FAILED;

    MmsResult workerResult = MMS_E_FAILED;
    std::thread worker([&] { workerResult = p.Replace(p.source, Batch(p)); });
    worker.join();
    if (workerResult != MMS_E_THREAD) return p.Fail("worker write", workerResult);

    Lease fresh{p};
    Snapshot state;
    if (p.Capture(fresh.handle) != MMS_OK || p.Read(fresh.handle, state) != MMS_OK ||
        state.info.sceneRevision != p.original.info.sceneRevision || !SameKeys(state, p.original))
        return p.Fail("rejected batch preserves every key and scene revision");
    const MmsCameraMotionReplaceV1 unchanged{Header<MmsCameraMotionReplaceV1>(), -10, 20,
        {p.original.keys.data(), 3, sizeof(CameraKey), 1}};
    if (const auto status = p.Replace(p.source, unchanged); status != MMS_OK)
        return p.Fail("identical replacement succeeds", status);
    Lease afterNoop{p};
    Snapshot unchangedState;
    if (p.Capture(afterNoop.handle) != MMS_OK || p.Read(afterNoop.handle, unchangedState) != MMS_OK ||
        unchangedState.info.sceneRevision != p.original.info.sceneRevision || !SameKeys(unchangedState, p.original))
        return p.Fail("identical replacement leaves scene revision and keys unchanged");
    p.Log("camera write invalid batches left scene untouched");
    return MMS_OK;
}

MmsResult Apply(Probe& p) {
    if (!p.source || !p.edited.keys.empty()) return MMS_E_NOT_READY;
    Lease concurrent{p};
    if (const auto result = p.Capture(concurrent.handle); result != MMS_OK) return result;
    const auto batch = Batch(p);
    if (const auto result = p.Replace(p.source, batch); result != MMS_OK) return p.Fail("signed replacement", result);

    Lease fresh{p};
    if (p.Capture(fresh.handle) != MMS_OK || p.Read(fresh.handle, p.edited) != MMS_OK)
        return p.Fail("read committed signed range");
    Snapshot expected;
    expected.keys.assign(p.proposed.begin(), p.proposed.end());
    expected.keys[0].flags |= MMS_MOTION_KEY_SELECTED;
    expected.keys[1].flags &= ~MMS_MOTION_KEY_SELECTED;
    expected.keys[3].flags &= ~MMS_MOTION_KEY_SELECTED;
    expected.keys[4].flags &= ~MMS_MOTION_KEY_SELECTED;
    expected.keys.push_back(p.original.keys.back());
    if (!SameKeys(p.edited, expected) || p.edited.info.playheadFrame != p.original.info.playheadFrame ||
        p.edited.info.sceneGeneration != p.original.info.sceneGeneration || p.edited.info.sceneRevision == p.original.info.sceneRevision)
        return p.Fail("added, modified, removed and outside keys or selection");

    Snapshot old;
    if (p.Read(p.source, old) != MMS_OK || !Identical(old.info, p.original.info) || !SameKeys(old, p.original))
        return p.Fail("original immutable camera snapshot");
    const auto repeated = p.Replace(p.source, batch);
    if (repeated != MMS_E_STALE) return p.Fail("used source is stale", repeated);
    const auto independent = p.Replace(concurrent.handle, batch);
    if (independent != MMS_E_STALE) return p.Fail("independent source from old epoch is stale", independent);
    if (FrozenOriginalSamples(p) != MMS_OK || CheckEditedSamples(p, fresh.handle, p.edited) != MMS_OK)
        return MMS_E_FAILED;
    p.Log("camera write committed one signed range and both stale sources refused");
    p.Log("camera sample 1.15 verified signed linear, native curve, cut, exact projection switch and endpoint hold");
    return MMS_OK;
}

MmsResult DeleteNegativeKey(Probe& p) {
    if (p.edited.keys.size() != 6 || p.edited.keys[1].frame != -2) return MMS_E_NOT_READY;
    Lease source{p};
    if (const auto result = p.Capture(source.handle); result != MMS_OK) return result;
    Snapshot before;
    if (p.Read(source.handle, before) != MMS_OK || !SameKeys(before, p.edited))
        return p.Fail("empty span baseline before deletion");

    const MmsCameraMotionReplaceV1 empty{Header<MmsCameraMotionReplaceV1>(), -3, -1,
                                       {nullptr, 0, sizeof(CameraKey), 1}};
    if (const auto result = p.Replace(source.handle, empty); result != MMS_OK)
        return p.Fail("empty span deletion of negative interval", result);
    Lease fresh{p};
    Snapshot after;
    auto expected = before;
    expected.keys.erase(expected.keys.begin() + 1);
    if (p.Capture(fresh.handle) != MMS_OK || p.Read(fresh.handle, after) != MMS_OK ||
        !SameKeys(after, expected) || after.info.sceneRevision == before.info.sceneRevision)
        return p.Fail("empty span must remove only the key inside its interval");
    Snapshot retained;
    if (p.Read(source.handle, retained) != MMS_OK || !Identical(before.info, retained.info) ||
        !SameKeys(before, retained)) return p.Fail("empty span keeps its source readable and immutable");
    p.Log("camera write empty span removed only frame -2");
    return MMS_OK;
}

MmsResult Verify(Probe& p, WPARAM stage) {
    if (!p.source || p.edited.keys.empty()) return MMS_E_NOT_READY;
    const bool undo = stage == 4;
    const bool reopened = stage == 6;
    Lease source{p};
    Snapshot now;
    if (const auto status = p.Capture(source.handle); status != MMS_OK) return status;
    if (const auto status = p.Read(source.handle, now); status != MMS_OK) return status;
    if (!SameKeys(now, undo ? p.original : p.edited)) return p.Fail("history or PMM key content differs");
    if (!undo && CheckEditedSamples(p, source.handle, now) != MMS_OK) return MMS_E_FAILED;
    if (reopened) {
        if (now.info.sceneGeneration == p.original.info.sceneGeneration || now.info.captureId == p.edited.info.captureId)
            return p.Fail("PMM replacement did not change scene identity");
        Snapshot old;
        if (p.Read(p.source, old) != MMS_OK || !Identical(old.info, p.original.info) || !SameKeys(old, p.original))
            return p.Fail("retained capture after scene replacement");
        if (const auto result = p.Replace(p.source, Batch(p)); result != MMS_E_STALE)
            return p.Fail("old project source rejects write", result);
        if (FrozenOriginalSamples(p) != MMS_OK) return MMS_E_FAILED;
        p.Log("camera write PMM reopened with both native signed control matrices");
        p.Log("camera sample 1.15 fresh and old frozen poses survived PMM save/reopen");
    } else if (undo) p.Log("camera write ordinary undo restored complete signed range");
    else if (stage == 8) p.Log("camera write ordinary undo restored the deleted negative key with native controls");
    else p.Log("camera write ordinary redo restored complete signed range");
    return MMS_OK;
}

constexpr MmsTime HiddenPoint{1, 5}; // frame 6
constexpr MmsTime InteriorStep{17, 60}; // frame 8.5
constexpr MmsTime BeforeZero{-7, 60}; // frame -3.5
MmsResult ExpectX(const Probe& p, MmsHandle source, MmsTime time, double expected, const char* scenario) {
    MmsCameraMotionSampleV1 pose{};
    const auto result = p.authored.base.sampleCameraMotion(p.Context(), source, time, &pose);
    if (result != MMS_OK || !Identical(pose.h, Header<MmsCameraMotionSampleV1>()) || pose.position[0] != expected) {
        char detail[200];
        std::snprintf(detail, sizeof(detail), "%s (X %.9g, expected %.9g)", scenario, pose.position[0], expected);
        return p.Fail(detail, result);
    }
    return MMS_OK;
}

MmsResult PrepareAuthored(Probe& p) {
    if (!p.authored.createCameraSamplingSource) return p.Fail("ordinary startup negotiates 1.16", MMS_E_VERSION);
    if (p.source) return MMS_E_CONFLICT;
    Lease legacy{p}, frozen{p};
    if (const auto result = p.Capture(legacy.handle); result != MMS_OK) return result;
    Snapshot native, authored;
    if (p.Read(legacy.handle, native) != MMS_OK || native.keys.size() != 4 ||
        native.keys[0].frame != -7 || native.keys[1].frame != 0 || native.keys[2].frame != 15 ||
        native.keys[3].frame != 31 || !(native.info.flags & MMS_CAMERA_MOTION_CURVE_OVERRIDE))
        return p.Fail("authored PMM hides X points from registered keys");
    auto preservedPose = CameraPose(native.keys.front());
    const auto guardPose = preservedPose;
    const auto legacyResult = p.Sample(legacy.handle, HiddenPoint, preservedPose);
    if (legacyResult != MMS_E_UNSUPPORTED || !Identical(guardPose, preservedPose))
        return p.Fail("legacy 1.15 source never picks up free curves or writes results on refusal", legacyResult);

    constexpr MmsHandle sentinel = 0x5ca1424974ULL;
    MmsHandle guarded = sentinel;
    const auto budgetResult = p.CaptureSampling(guarded, 1);
    if (budgetResult != MMS_E_MEMORY || guarded != sentinel)
        return p.Fail("1.16 insufficient capture budget leaves output handle unchanged", budgetResult);
    if (const auto result = p.CaptureSampling(frozen.handle); result != MMS_OK)
        return p.Fail("1.16 main thread captures authored camera sampling source", result);
    if (p.Read(frozen.handle, authored) != MMS_OK || !SameKeys(native, authored) ||
        authored.info.retainedBytes <= native.info.retainedBytes)
        return p.Fail("1.16 charges frozen authoring without adding registrations");

    const double zeroX = native.keys[1].position[0];
    const double midpoint = double(float((native.keys[0].position[0] + zeroX) / 2));
    if (ExpectX(p, frozen.handle, {1, 10}, (zeroX + 100) / 2, "1.16 lane leads to hidden point linearly") != MMS_OK ||
        ExpectX(p, frozen.handle, HiddenPoint, 100, "1.16 evaluates hidden point") != MMS_OK ||
        ExpectX(p, frozen.handle, InteriorStep, 100, "1.16 free curve holds left at step") != MMS_OK ||
        ExpectX(p, frozen.handle, {1, 3}, 25, "1.16 free curve switches exactly at authored step") != MMS_OK ||
        ExpectX(p, frozen.handle, BeforeZero, midpoint, "1.16 authored positive lane follows registered negative bridge") != MMS_OK)
        return MMS_E_FAILED;
    MmsCameraMotionSampleV1 workerPose{};
    MmsResult sampleStatus = MMS_E_FAILED;
    MmsResult createStatus = MMS_E_FAILED;
    std::thread worker([&] {
        sampleStatus = p.authored.base.sampleCameraMotion(p.Context(), frozen.handle, InteriorStep, &workerPose);
        createStatus = p.CaptureSampling(guarded);
    });
    worker.join();
    if (sampleStatus != MMS_OK || workerPose.position[0] != 100)
        return p.Fail("1.16 retained authoring can be sampled on a worker", sampleStatus);
    if (createStatus != MMS_E_THREAD || guarded != sentinel)
        return p.Fail("1.16 worker cannot capture or modify the output handle", createStatus);
    p.original = std::move(authored);
    p.source = frozen.handle;
    frozen.handle = 0;
    p.Log("camera sample 1.16 verified hidden authored points, step, negative bridge, worker and capture budget");
    return MMS_OK;
}

MmsResult VerifyAuthoredReplacement(Probe& p) {
    if (!p.source || p.original.keys.size() != 4) return MMS_E_NOT_READY;
    Lease fresh{p};
    if (const auto result = p.CaptureSampling(fresh.handle); result != MMS_OK) return result;
    Snapshot changed, old;
    if (p.Read(fresh.handle, changed) != MMS_OK || p.Read(p.source, old) != MMS_OK ||
        changed.info.sceneGeneration == old.info.sceneGeneration || !Identical(old.info, p.original.info) ||
        !SameKeys(changed, old) || !SameKeys(old, p.original))
        return p.Fail("changed PMM has same registrations and retained source keeps old identity");
    if (ExpectX(p, fresh.handle, HiddenPoint, -75, "1.16 fresh project tracks altered hidden point") != MMS_OK ||
        ExpectX(p, fresh.handle, InteriorStep, -75, "1.16 fresh project step uses altered hidden point") != MMS_OK ||
        ExpectX(p, p.source, HiddenPoint, 100, "1.16 old hidden point remains frozen after changed PMM reload") != MMS_OK ||
        ExpectX(p, p.source, InteriorStep, 100, "1.16 old step remains frozen after changed PMM reload") != MMS_OK)
        return MMS_E_FAILED;
    p.Log("camera sample 1.16 fresh and retained curves diverge only as authored after changed PMM reload");
    return MMS_OK;
}

constexpr MmsTime SignedHiddenPoint{-1, 3}; // frame -10
MmsResult VerifySignedAuthorSamples(const Probe& p, MmsHandle source) {
    if (ExpectX(p, source, {-23, 60}, 26.5, "negative authored lane slopes toward an unregistered point") != MMS_OK ||
        ExpectX(p, source, SignedHiddenPoint, 100, "negative hidden point differs from linear registration") != MMS_OK ||
        ExpectX(p, source, {-7, 30}, 10, "registered destination has original authored endpoint") != MMS_OK)
        return MMS_E_FAILED;
    constexpr int64_t fine = 10000000000000000LL;
    for (const auto time : {MmsTime{-19, 60}, MmsTime{-9 * fine - 1, 30 * fine}, MmsTime{-3, 10}}) {
        MmsCameraMotionSampleV1 pose{};
        const auto status = p.authored.base.sampleCameraMotion(p.Context(), source, time, &pose);
        const uint32_t expected = time.denominator == 10 ? 1u : 0u;
        if (status != MMS_OK || pose.orthographic != expected)
            return p.Fail("unregistered negative projection key switches exactly at its rational time", status);
    }
    return MMS_OK;
}

MmsResult PrepareSignedAuthored(Probe& p) {
    if (!p.authored.createCameraSamplingSource) return p.Fail("signed authored probe negotiates 1.16", MMS_E_VERSION);
    if (p.source) return MMS_E_CONFLICT;
    Lease legacy{p}, frozen{p};
    if (const auto result = p.Capture(legacy.handle); result != MMS_OK) return result;
    Snapshot original;
    if (p.Read(legacy.handle, original) != MMS_OK || original.keys.size() != 5 ||
        original.keys[0].frame != -12 || original.keys[0].flags != MMS_MOTION_KEY_SELECTED ||
        original.keys[1].frame != -7 || original.keys[1].flags != (MMS_MOTION_KEY_SELECTED | MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE) ||
        original.keys[2].frame != 0 || original.keys[3].frame != 15 || original.keys[4].frame != 31 ||
        !(original.info.flags & MMS_CAMERA_MOTION_CURVE_OVERRIDE))
        return p.Fail("1.13 keeps signed registrations and flags, without hidden authored rows");
    MmsCameraMotionSampleV1 sample{};
    if (const auto result = p.Sample(legacy.handle, SignedHiddenPoint, sample); result != MMS_E_UNSUPPORTED)
        return p.Fail("legacy capture cannot sample the signed authored interval", result);
    if (const auto result = p.CaptureSampling(frozen.handle); result != MMS_OK) return result;
    if (VerifySignedAuthorSamples(p, frozen.handle) != MMS_OK) return MMS_E_FAILED;

    // Modify a positive registered camera key through the ordinary 1.14 ABI
    // so File Save must publish a changed PMM without rewriting the signed author.
    const auto check = [&](const CameraKey& before, CameraKey& after) {
        after = before;
        after.position[0] = 42;
        const MmsCameraMotionReplaceV1 batch{Header<MmsCameraMotionReplaceV1>(), 15, 15,
                                           {&after, 1, sizeof(CameraKey), 1}};
        return p.Replace(legacy.handle, batch);
    };
    CameraKey changed{};
    const auto result = check(original.keys[3], changed);
    if (result == MMS_E_BUSY || result == MMS_E_NOT_READY) return result;
    if (result != MMS_OK) return p.Fail("edit positive native key without changing signed author", result);
    Lease fresh{p};
    Snapshot edited;
    auto expected = original;
    expected.keys[3] = changed;
    if (p.CaptureSampling(fresh.handle) != MMS_OK || p.Read(fresh.handle, edited) != MMS_OK ||
        !SameKeys(expected, edited) || edited.info.sceneRevision == original.info.sceneRevision ||
        VerifySignedAuthorSamples(p, fresh.handle) != MMS_OK || VerifySignedAuthorSamples(p, frozen.handle) != MMS_OK)
        return p.Fail("edited live source and old frozen source both keep the negative authored lanes");
    if (p.Read(frozen.handle, original) != MMS_OK) return p.Fail("retain pre-edit source identity for reload");
    p.original = std::move(original);
    p.edited = std::move(edited);
    p.source = frozen.handle;
    frozen.handle = 0;
    p.Log("camera signed author verified hidden negative lane, exact projection step and independence after live edit");
    return MMS_OK;
}

MmsResult VerifySignedAuthorReload(Probe& p) {
    if (!p.source || p.edited.keys.size() != 5) return MMS_E_NOT_READY;
    Lease fresh{p};
    if (const auto result = p.CaptureSampling(fresh.handle); result != MMS_OK) return result;
    Snapshot current, retained;
    if (p.Read(fresh.handle, current) != MMS_OK || p.Read(p.source, retained) != MMS_OK ||
        current.info.sceneGeneration == retained.info.sceneGeneration || !(current.info.flags & MMS_CAMERA_MOTION_CURVE_OVERRIDE) ||
        !SameKeys(current, p.edited) || !SameKeys(retained, p.original) || !Identical(retained.info, p.original.info))
        return p.Fail("saved PMM restores authored row flags while old capture keeps registered values and identity");
    if (VerifySignedAuthorSamples(p, fresh.handle) != MMS_OK || VerifySignedAuthorSamples(p, p.source) != MMS_OK ||
        ExpectX(p, fresh.handle, {1, 2}, 42, "reopen restores changed positive native pose") != MMS_OK ||
        ExpectX(p, p.source, {1, 2}, p.original.keys[3].position[0], "retained source keeps original positive native pose") != MMS_OK)
        return MMS_E_FAILED;
    p.Log("camera signed author restored frozen samples and registered flags after ordinary Save and Open");
    return MMS_OK;
}

template<class T> MmsSpan CurveSpan(const T* rows, uint64_t count) { return {rows, count, sizeof(T), 1}; }

struct CurveInput {
    std::array<std::array<std::array<MmsCameraCurvePointV1, 3>, 9>, 2> points{};
    std::array<std::array<MmsCameraCurveLaneV1, 9>, 2> lanes{};
    std::array<std::array<MmsCameraCurveParentPointV1, 2>, 2> parents{};
    std::array<MmsCameraCurveEditV1, 2> edits{};

    static double Value(const CameraKey& row, unsigned lane) {
        if (lane < 3) return row.position[lane];
        if (lane < 6) return row.rotation[lane - 3];
        if (lane == MMS_CAMERA_CURVE_DISTANCE) return row.distance;
        if (lane == MMS_CAMERA_CURVE_FOV) return row.fovDegrees;
        return row.orthographic;
    }

    static MmsCameraCurvePointV1 Point(int32_t frame, uint32_t mode, double value) {
        return {Header<MmsCameraCurvePointV1>(), frame, mode, value, 0, 0, 1. / 3, 1. / 3};
    }

    explicit CurveInput(const Snapshot& baseline) {
        const auto& left = baseline.keys[0];
        const auto& right = baseline.keys[1];
        for (unsigned lane = 0; lane < 9; ++lane) {
            const auto mode = lane == MMS_CAMERA_CURVE_ORTHOGRAPHIC ? MMS_CAMERA_CURVE_STEP : MMS_CAMERA_CURVE_LINEAR;
            points[0][lane][0] = Point(left.frame, mode, Value(left, lane));
            points[1][lane][0] = points[0][lane][0];
            unsigned n = 1;
            if (lane == MMS_CAMERA_CURVE_X) points[1][lane][n++] = Point(-10, MMS_CAMERA_CURVE_BEZIER, -75);
            if (lane == MMS_CAMERA_CURVE_RY) points[1][lane][n++] = Point(-10, mode, .75);
            if (lane == MMS_CAMERA_CURVE_ORTHOGRAPHIC) points[1][lane][n++] = Point(-10, mode, 1);
            points[1][lane][n++] = Point(right.frame, mode, Value(right, lane));
            lanes[0][lane] = {Header<MmsCameraCurveLaneV1>(), lane, 0, CurveSpan(points[0][lane].data(), 1)};
            lanes[1][lane] = {Header<MmsCameraCurveLaneV1>(), lane, 0, CurveSpan(points[1][lane].data(), n)};
        }
        parents[0][0] = {Header<MmsCameraCurveParentPointV1>(), left.frame, MMS_CAMERA_MOTION_PARENT_NONE, {}, {}};
        parents[1][0] = parents[0][0];
        parents[1][1] = {Header<MmsCameraCurveParentPointV1>(), right.frame, MMS_CAMERA_MOTION_PARENT_NONE, {}, {}};
        edits[0] = {Header<MmsCameraCurveEditV1>(), left.frame, 0, CurveSpan(lanes[0].data(), 9), CurveSpan(parents[0].data(), 1)};
        edits[1] = {Header<MmsCameraCurveEditV1>(), right.frame, 0, CurveSpan(lanes[1].data(), 9), CurveSpan(parents[1].data(), 2)};
    }
    MmsCameraCurveReplaceV1 Batch() const { return {Header<MmsCameraCurveReplaceV1>(), CurveSpan(edits.data(), edits.size())}; }
};

MmsResult CheckChangedCurveSamples(const Probe& p, MmsHandle source) {
    MmsCameraMotionSampleV1 hidden{}, tween{}, justBefore{};
    constexpr int64_t fine = 10000000000000000LL;
    if (p.Sample(source, SignedHiddenPoint, hidden) != MMS_OK || p.Sample(source, {-23, 60}, tween) != MMS_OK ||
        p.Sample(source, {-10 * fine - 1, 30 * fine}, justBefore) != MMS_OK ||
        hidden.position[0] != -75 || hidden.rotationRadians[1] != .75 || hidden.orthographic != 1 ||
        hidden.parentKind != MMS_CAMERA_MOTION_PARENT_NONE || justBefore.orthographic != 0 ||
        std::abs(tween.position[0] - (-10.03125)) > 1.e-4)
        return p.Fail("1.17 new Bezier, radians, and precise negative projection step");
    return MMS_OK;
}

MmsResult PrepareCurveEdit(Probe& p) {
    if (!p.curveEdit.replaceNegativeCameraMotionCurves) return p.Fail("1.17 author editor advertised", MMS_E_VERSION);
    if (p.source) return MMS_E_CONFLICT;
    if (const auto result = p.CaptureSampling(p.source); result != MMS_OK) return result;
    if (p.Read(p.source, p.original) != MMS_OK || p.original.keys.size() != 5 ||
        p.original.keys[0].frame != -12 || p.original.keys[0].flags != MMS_MOTION_KEY_SELECTED ||
        p.original.keys[1].frame != -7 || p.original.keys[1].flags != (MMS_MOTION_KEY_SELECTED | MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE) ||
        p.original.keys[0].parentKind != MMS_CAMERA_MOTION_PARENT_NONE || p.original.keys[1].parentKind != MMS_CAMERA_MOTION_PARENT_NONE ||
        p.original.keys[0].position[0] != 2 || p.original.keys[1].position[0] != 10 ||
        VerifySignedAuthorSamples(p, p.source) != MMS_OK)
        return p.Fail("1.17 registers original endpoint and author fixture");
    return MMS_OK;
}

MmsResult RejectCurveEdits(Probe& p) {
    if (!p.source || p.original.keys.size() != 5) return MMS_E_NOT_READY;
    CurveInput edits(p.original);
    auto invalid = edits.parents[1].back();
    edits.parents[1].back().parentKind = MMS_CAMERA_MOTION_PARENT_UNRESOLVED;
    auto status = p.ReplaceCurves(p.source, edits.Batch());
    if (status != MMS_E_ARGUMENT) return p.Fail("1.17 rejects malformed parent in the last article", status);
    edits.parents[1].back() = invalid;
    auto& lastProjection = edits.points[1][MMS_CAMERA_CURVE_ORTHOGRAPHIC].back();
    lastProjection.interpolation = MMS_CAMERA_CURVE_LINEAR;
    status = p.ReplaceCurves(p.source, edits.Batch());
    if (status != MMS_E_ARGUMENT) return p.Fail("1.17 rejects interpolated projection in the last lane", status);
    lastProjection.interpolation = MMS_CAMERA_CURVE_STEP;
    CurveInput singular(p.original);
    auto& distance = singular.points[1][MMS_CAMERA_CURVE_DISTANCE];
    distance[0].value = distance[1].value = -10;
    distance[0].outSlope = 30; distance[1].inSlope = -30;
    distance[1].interpolation = MMS_CAMERA_CURVE_BEZIER;
    for (auto& mode : singular.points[1][MMS_CAMERA_CURVE_ORTHOGRAPHIC]) mode.value = 1;
    status = p.ReplaceCurves(p.source, singular.Batch());
    if (status != MMS_E_ARGUMENT) return p.Fail("1.17 rejects a singular interior orthographic distance with valid endpoints", status);
    std::thread worker([&] { status = p.ReplaceCurves(p.source, edits.Batch()); });
    worker.join();
    if (status != MMS_E_THREAD) return p.Fail("1.17 edit refuses worker thread", status);
    Lease fresh{p};
    Snapshot actual;
    if (p.CaptureSampling(fresh.handle) != MMS_OK || p.Read(fresh.handle, actual) != MMS_OK ||
        !SameKeys(actual, p.original) || actual.info.sceneRevision != p.original.info.sceneRevision ||
        VerifySignedAuthorSamples(p, fresh.handle) != MMS_OK)
        return p.Fail("1.17 invalid tail could not publish any preceding article, change revision or change sampling");
    p.Log("camera curve 1.17 invalid last article and worker requests preserved both destinations");
    return MMS_OK;
}

MmsResult CommitCurveEdit(Probe& p) {
    if (!p.source || p.original.keys.size() != 5) return MMS_E_NOT_READY;
    if (!p.edited.keys.empty()) return MMS_E_CONFLICT;
    CurveInput edits(p.original);
    const auto batch = edits.Batch();
    const auto editResult = p.ReplaceCurves(p.source, batch);
    if (editResult == MMS_E_NOT_READY || editResult == MMS_E_BUSY) return editResult;
    if (editResult != MMS_OK) return p.Fail("1.17 edits both authors as one ordinary operation", editResult);
    Lease fresh{p}, afterNoop{p};
    Snapshot current, unchanged;
    auto expected = p.original;
    expected.keys[0].flags |= MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE;
    if (p.CaptureSampling(fresh.handle) != MMS_OK || p.Read(fresh.handle, current) != MMS_OK ||
        !SameKeys(expected, current) || current.info.sceneRevision == p.original.info.sceneRevision ||
        CheckChangedCurveSamples(p, fresh.handle) != MMS_OK || VerifySignedAuthorSamples(p, p.source) != MMS_OK)
        return p.Fail("1.17 preserves registrations but changes new samples while the old source stays frozen");
    const auto stale = p.ReplaceCurves(p.source, batch);
    if (stale != MMS_E_STALE) return p.Fail("1.17 retained older source cannot edit again", stale);
    const auto replay = p.ReplaceCurves(fresh.handle, batch);
    if (replay != MMS_OK) return p.Fail("1.17 identical replacement succeeds without a history operation", replay);
    if (p.CaptureSampling(afterNoop.handle) != MMS_OK || p.Read(afterNoop.handle, unchanged) != MMS_OK ||
        !SameKeys(current, unchanged) || current.info.sceneRevision != unchanged.info.sceneRevision ||
        CheckChangedCurveSamples(p, afterNoop.handle) != MMS_OK)
        return p.Fail("1.17 identical replacement must not advance the revision or change the samples");
    p.edited = std::move(current);
    p.Log("camera curve 1.17 committed two author articles, kept stale samples readable, and identical replacement was a no-op");
    return MMS_OK;
}

MmsResult VerifyCurveHistory(Probe& p, WPARAM stage) {
    if (!p.source || p.edited.keys.size() != 5) return MMS_E_NOT_READY;
    Lease fresh{p};
    Snapshot current, retained;
    if (const auto status = p.CaptureSampling(fresh.handle); status != MMS_OK) return status;
    const bool undo = stage == 16;
    if (p.Read(fresh.handle, current) != MMS_OK || p.Read(p.source, retained) != MMS_OK ||
        !SameKeys(current, undo ? p.original : p.edited) || !SameKeys(retained, p.original) ||
        !Identical(retained.info, p.original.info) || VerifySignedAuthorSamples(p, p.source) != MMS_OK)
        return p.Fail("1.17 ordinary history and reload preserve every registration, and original frozen source");
    if ((undo ? VerifySignedAuthorSamples(p, fresh.handle) : CheckChangedCurveSamples(p, fresh.handle)) != MMS_OK)
        return MMS_E_FAILED;
    if (stage == 18) {
        CurveInput edits(p.original);
        auto stale = p.ReplaceCurves(p.source, edits.Batch());
        if (current.info.sceneGeneration == p.original.info.sceneGeneration || stale != MMS_E_STALE)
            return p.Fail("1.17 reopened project leaves older handle readable but unable to author", stale);
        p.Log("camera curve 1.17 saved and reopened custom negative curves with retained original samples");
    } else if (undo) p.Log("camera curve 1.17 one ordinary undo restored both original authors");
    else p.Log("camera curve 1.17 ordinary redo restored both changed authors");
    return MMS_OK;
}

MmsResult RemoveCurveAuthor(Probe& p) {
    if (!p.source || p.edited.keys.size() != 5) return MMS_E_NOT_READY;
    Lease source{p}, after{p};
    Snapshot original, removed;
    if (const auto status = p.CaptureSampling(source.handle); status != MMS_OK) return status;
    if (p.Read(source.handle, original) != MMS_OK || !SameKeys(original, p.edited))
        return p.Fail("1.17 remove starts with both authored destinations");
    const MmsCameraCurveEditV1 row{Header<MmsCameraCurveEditV1>(), -7, MMS_CAMERA_CURVE_REMOVE,
        CurveSpan<MmsCameraCurveLaneV1>(nullptr, 0), CurveSpan<MmsCameraCurveParentPointV1>(nullptr, 0)};
    const MmsCameraCurveReplaceV1 batch{Header<MmsCameraCurveReplaceV1>(), CurveSpan(&row, 1)};
    const auto status = p.ReplaceCurves(source.handle, batch);
    if (status == MMS_E_NOT_READY || status == MMS_E_BUSY) return status;
    if (status != MMS_OK) return p.Fail("1.17 remove author without deleting its destination", status);
    auto expected = original;
    expected.keys[1].flags &= ~MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE;
    if (p.CaptureSampling(after.handle) != MMS_OK || p.Read(after.handle, removed) != MMS_OK ||
        !SameKeys(expected, removed) || removed.info.sceneRevision == original.info.sceneRevision ||
        ExpectX(p, after.handle, SignedHiddenPoint, double(float(5.2)), "1.17 remove restores original linear timing") != MMS_OK ||
        CheckChangedCurveSamples(p, source.handle) != MMS_OK)
        return p.Fail("1.17 remove preserves destination payload and its previously frozen sample");
    p.Log("camera curve 1.17 removal restored linear sampling without deleting the registered destination");
    return MMS_OK;
}

bool TextEquals(MmsString value, const char* expected) {
    const auto length = std::strlen(expected);
    return value.bytes == length && value.data && std::memcmp(value.data, expected, length) == 0;
}
bool ValidId(MmsId id) { return id.lo || id.hi; }

MmsResult CaptureBindRig(const Probe& p, ParentRig& output) {
    constexpr MmsString service{"mms.scene", 9};
    MmsSceneApiV1 scene{};
    if (const auto result = p.host->queryService(p.host->context, service, 1, 0, sizeof(scene), &scene); result != MMS_OK)
        return p.Fail("query public scene ABI for parent identities", result);
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_BONES};
    MmsSnapshotV1 snapshot{};
    if (const auto result = scene.acquire(scene.context, &query, &snapshot); result != MMS_OK) return result;
    struct SceneLease {
        const MmsSceneApiV1& api;
        MmsHandle handle;
        ~SceneLease() { api.release(api.context, handle); }
    } keep{scene, snapshot.handle};
    MmsSpan objects{}, bones{};
    if (scene.objects(scene.context, snapshot.handle, &objects) != MMS_OK || objects.stride != sizeof(MmsObjectV1))
        return p.Fail("read real model from public BIND scene");
    auto& model = output.model;
    const auto* rows = static_cast<const MmsObjectV1*>(objects.data);
    for (uint64_t i = 0; i < objects.count; ++i) {
        if (rows[i].kind != MMS_OBJECT_MODEL || !TextEquals(rows[i].name, "CameraParentRig")) continue;
        if (model.generation) return p.Fail("distinct rig object in public BIND scene");
        model = rows[i].object;
    }
    if (!model.generation || !ValidId(model.id) ||
        scene.readChannel(scene.context, snapshot.handle, model, MMS_CHANNEL_BONES, &bones) != MMS_OK ||
        bones.stride != sizeof(MmsBoneV1) || bones.count < output.bones.size())
        return p.Fail("read named PMX model and bones through public BIND scene");
    const auto* bind = static_cast<const MmsBoneV1*>(bones.data);
    if (!TextEquals(bind[0].name, "CameraParentA") || !TextEquals(bind[1].name, "CameraParentB") ||
        !ValidId(bind[0].id) || !ValidId(bind[1].id) || Identical(bind[0].id, bind[1].id))
        return p.Fail("BIND exposes both named bones and distinct identities");
    output.bones = {bind[0].id, bind[1].id};
    const auto& api = p.Base();
    const MmsEvaluationSourceQueryV1 evaluationQuery{Header<MmsEvaluationSourceQueryV1>(), model};
    Lease evaluation{p};
    if (const auto result = api.createSource(api.context, &evaluationQuery, &evaluation.handle); result != MMS_OK)
        return p.Fail("create public evaluation source for BIND model", result);
    MmsEvaluationSourceInfoV1 info{};
    if (api.describeSource(api.context, evaluation.handle, &info) != MMS_OK ||
        !Identical(info.object, model) || info.boneCount < output.bones.size())
        return p.Fail("evaluation source agrees with public BIND object");
    for (uint32_t i = 0; i < 2; ++i) {
        MmsEvaluationBoneV1 record{};
        if (api.boneAt(api.context, evaluation.handle, i, &record) != MMS_OK || !Identical(record.id, output.bones[i]))
            return p.Fail("evaluation bone ordinal resolves to the public BIND identity");
    }
    return MMS_OK;
}

struct ParentCurveInput {
    CurveInput curves;
    std::array<MmsCameraCurveParentPointV1, 4> binding{};
    ParentCurveInput(const Snapshot& source, const ParentRig& rig) : curves(source) {
        const auto header = Header<MmsCameraCurveParentPointV1>();
        binding[0] = {header, -12, MMS_CAMERA_MOTION_PARENT_NONE, {}, {}};
        binding[1] = {header, -10, MMS_CAMERA_MOTION_PARENT_BONE, rig.model, rig.bones[0]};
        binding[2] = {header, -9, MMS_CAMERA_MOTION_PARENT_BONE, rig.model, rig.bones[1]};
        binding[3] = {header, -7, MMS_CAMERA_MOTION_PARENT_BONE, rig.model, rig.bones[0]};
        curves.edits[1].parents = CurveSpan(binding.data(), binding.size());
    }
};

MmsResult VerifyParentSamples(const Probe& p, MmsHandle source, const ParentRig* rig) {
    struct Check { MmsTime time; int bone; };
    constexpr int64_t fine = 10000000000000000LL;
    constexpr Check checks[] = {
        {{-12, 30}, -1}, {{-10 * fine - 1, 30 * fine}, -1}, {{-1, 3}, 0},
        {{-9 * fine - 1, 30 * fine}, 0}, {{-3, 10}, 1}, {{-17, 60}, 1}, {{-7, 30}, 0}
    };
    for (const auto& check : checks) {
        MmsCameraMotionSampleV1 sample{};
        if (const auto status = p.Sample(source, check.time, sample); status != MMS_OK)
            return p.Fail("sample a frozen camera parent through evaluation ABI", status);
        const auto bound = rig && check.bone >= 0;
        if (sample.parentKind != (bound ? MMS_CAMERA_MOTION_PARENT_BONE : MMS_CAMERA_MOTION_PARENT_NONE) ||
            !Identical(sample.parentModel, bound ? rig->model : MmsObjectRef{}) ||
            !Identical(sample.parentBone, bound ? rig->bones[check.bone] : MmsId{}))
            return p.Fail("frozen authored parent steps at exact rational times and resolves to the expected bone");
    }
    return MMS_OK;
}

MmsResult PrepareCurveParent(Probe& p) {
    ParentRig rig;
    if (const auto result = CaptureBindRig(p, rig); result != MMS_OK) return result;
    if (const auto result = PrepareCurveEdit(p); result != MMS_OK) return result;
    p.rig = rig;
    return VerifyParentSamples(p, p.source, nullptr);
}

MmsResult RejectCurveParent(Probe& p) {
    if (!p.source || p.original.keys.size() != 5) return MMS_E_NOT_READY;
    ParentCurveInput input(p.original, p.rig);
    input.binding.back().parentBone = {UINT64_MAX, UINT64_MAX};
    auto status = p.ReplaceCurves(p.source, input.curves.Batch());
    if (status != MMS_E_NOT_FOUND) return p.Fail("unknown bone ID in final parent record rejects the entire batch", status);
    input.binding.back().parentBone = p.rig.bones[0];
    input.binding.back().parentModel.generation ^= uint64_t(1) << 63;
    status = p.ReplaceCurves(p.source, input.curves.Batch());
    if (status != MMS_E_STALE) return p.Fail("wrong generation for a real model ID rejects the entire batch", status);
    Lease fresh{p};
    Snapshot current;
    if (p.CaptureSampling(fresh.handle) != MMS_OK || p.Read(fresh.handle, current) != MMS_OK ||
        !SameKeys(current, p.original) || current.info.sceneRevision != p.original.info.sceneRevision ||
        VerifySignedAuthorSamples(p, fresh.handle) != MMS_OK || VerifyParentSamples(p, fresh.handle, nullptr) != MMS_OK)
        return p.Fail("rejected parent transaction preserves both registrations, authored samples and revision");
    p.Log("camera parent 1.17 public BIND IDs agree with evaluation; unknown bone and stale generation left the batch untouched");
    return MMS_OK;
}

Snapshot ExpectedParentRows(const Snapshot& original, const ParentRig& rig) {
    auto expected = original;
    expected.keys[0].flags |= MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE;
    expected.keys[1].parentKind = MMS_CAMERA_MOTION_PARENT_BONE;
    expected.keys[1].parentModel = rig.model;
    expected.keys[1].parentBone = rig.bones[0];
    return expected;
}

MmsResult CommitCurveParent(Probe& p) {
    if (!p.source || p.original.keys.size() != 5) return MMS_E_NOT_READY;
    if (p.boundSource) return MMS_E_CONFLICT;
    ParentCurveInput input(p.original, p.rig);
    const auto batch = input.curves.Batch();
    const auto status = p.ReplaceCurves(p.source, batch);
    if (status == MMS_E_BUSY || status == MMS_E_NOT_READY) return status;
    if (status != MMS_OK) return p.Fail("write both negative authors with real PMX parent points", status);
    Lease bound{p};
    const auto expected = ExpectedParentRows(p.original, p.rig);
    if (p.CaptureSampling(bound.handle) != MMS_OK || p.Read(bound.handle, p.edited) != MMS_OK ||
        !SameKeys(expected, p.edited) || p.edited.info.sceneRevision == p.original.info.sceneRevision ||
        VerifyParentSamples(p, bound.handle, &p.rig) != MMS_OK || VerifyParentSamples(p, p.source, nullptr) != MMS_OK ||
        ExpectX(p, bound.handle, SignedHiddenPoint, -75, "parent steps keep local authored X") != MMS_OK)
        return p.Fail("real parent steps and registered destination agree; original sample remains unbound");
    p.boundSource = bound.handle;
    bound.handle = 0;
    p.Log("camera parent 1.17 committed NONE to bone A to bone B to bone A at exact rational boundaries");
    return MMS_OK;
}

MmsResult VerifyCurveParent(Probe& p, WPARAM stage) {
    if (!p.source || !p.boundSource || p.edited.keys.size() != 5) return MMS_E_NOT_READY;
    const bool undo = stage == 24;
    const bool reopen = stage == 26;
    auto rig = p.rig;
    if (reopen) {
        rig = {};
        if (const auto status = CaptureBindRig(p, rig); status != MMS_OK) return status;
        if (rig.model.generation == p.rig.model.generation)
            return p.Fail("PMM reopens with a new model lifetime through BIND");
    }
    Lease fresh{p};
    if (const auto result = p.CaptureSampling(fresh.handle); result != MMS_OK) return result;
    Snapshot current, oldBound, oldUnbound;
    if (p.Read(fresh.handle, current) != MMS_OK || p.Read(p.boundSource, oldBound) != MMS_OK ||
        p.Read(p.source, oldUnbound) != MMS_OK || !SameKeys(oldBound, p.edited) || !SameKeys(oldUnbound, p.original) ||
        !Identical(oldBound.info, p.edited.info) || !Identical(oldUnbound.info, p.original.info) ||
        !SameKeys(current, undo ? p.original : ExpectedParentRows(p.original, rig)) ||
        VerifyParentSamples(p, fresh.handle, undo ? nullptr : &rig) != MMS_OK ||
        VerifyParentSamples(p, p.boundSource, &p.rig) != MMS_OK || VerifyParentSamples(p, p.source, nullptr) != MMS_OK)
        return p.Fail("undo/redo or PMM reload keeps expected current parents and both original frozen captures");
    if (reopen) {
        if (current.info.sceneGeneration == p.edited.info.sceneGeneration) return p.Fail("PMM advances scene identity");
        ParentCurveInput input(p.original, p.rig);
        const auto status = p.ReplaceCurves(fresh.handle, input.curves.Batch());
        if (status != MMS_E_STALE) return p.Fail("old object lifetime cannot be written into reopened PMM", status);
        p.reopenedRig = rig;
        p.Log("camera parent 1.17 reopened parents match new BIND model and bones; retained samples keep the old lifetime");
    } else if (undo) p.Log("camera parent 1.17 ordinary undo returned both key parents and hidden samples to NONE");
    else p.Log("camera parent 1.17 ordinary redo restored both real bone IDs and the stepped parent track");
    return MMS_OK;
}

MmsResult VerifyParentDelete(Probe& p) {
    if (!p.reopenedRig.model.generation || !p.boundSource || p.edited.keys.empty()) return MMS_E_NOT_READY;
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), p.reopenedRig.model};
    Lease gone{p}, fresh{p};
    const auto status = p.Base().createSource(p.Context(), &query, &gone.handle);
    if (status != MMS_E_STALE && status != MMS_E_NOT_FOUND)
        return p.Fail("deleted PMX object is no longer publicly visible", status);
    Snapshot current;
    if (const auto capture = p.CaptureSampling(fresh.handle); capture != MMS_OK) return capture;
    auto expected = p.original;
    expected.keys[0].flags |= MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE;
    if (p.Read(fresh.handle, current) != MMS_OK || !SameKeys(current, expected) ||
        VerifyParentSamples(p, fresh.handle, nullptr) != MMS_OK ||
        VerifyParentSamples(p, p.boundSource, &p.rig) != MMS_OK ||
        ExpectX(p, fresh.handle, SignedHiddenPoint, -75, "model deletion preserves non-parent authored samples") != MMS_OK)
        return p.Fail("ordinary model deletion reconciles current camera parents without mutating old samples");
    p.Log("camera parent 1.17 ordinary model deletion cleared all reachable camera parent points");
    return MMS_OK;
}

constexpr std::array<MmsTime, 5> PositiveCurveTimes{{{0, 1}, {1, 20}, {1, 5}, {1, 3}, {1, 2}}};
constexpr std::array<MmsTime, 5> NegativeCurveTimes{{{-12, 30}, {-1, 3}, {-3, 10}, {-7, 30}, {-1, 60}}};

const CameraKey* KeyAt(const Snapshot& snapshot, int32_t frame) {
    const auto found = std::find_if(snapshot.keys.begin(), snapshot.keys.end(), [=](const auto& key) { return key.frame == frame; });
    return found == snapshot.keys.end() ? nullptr : &*found;
}

template<size_t Count>
MmsResult SameSamples(const Probe& p, MmsHandle reference, MmsHandle live,
    const std::array<MmsTime, Count>& times, const char* scenario) {
    for (const auto time : times) {
        MmsCameraMotionSampleV1 expected{}, actual{};
        if (const auto status = p.Sample(reference, time, expected); status != MMS_OK) return p.Fail(scenario, status);
        if (const auto status = p.Sample(live, time, actual); status != MMS_OK || !Identical(actual, expected))
            return p.Fail(scenario, status);
    }
    return MMS_OK;
}

bool SameNegativeKeys(const Snapshot& a, const Snapshot& b) {
    const auto nonnegative = [](const Snapshot& snapshot) {
        return std::find_if(snapshot.keys.begin(), snapshot.keys.end(), [](const auto& key) { return key.frame >= 0; });
    };
    return std::equal(a.keys.begin(), nonnegative(a), b.keys.begin(), nonnegative(b),
        [](const auto& x, const auto& y) { return Identical(x, y); });
}

struct PositiveCurveInput {
    std::array<std::array<MmsCameraCurvePointV1, 3>, 9> points{};
    std::array<MmsCameraCurveLaneV1, 9> lanes{};
    std::array<MmsCameraCurveParentPointV1, 1> parents{};

    explicit PositiveCurveInput(const Snapshot& baseline) {
        const auto& zero = *KeyAt(baseline, 0);
        const auto& middle = *KeyAt(baseline, 15);
        const auto& last = *KeyAt(baseline, 31);
        for (unsigned i = 0; i < 9; ++i) {
            const auto mode = i == MMS_CAMERA_CURVE_ORTHOGRAPHIC ? MMS_CAMERA_CURVE_STEP : MMS_CAMERA_CURVE_LINEAR;
            auto& lane = points[i];
            lane[0] = CurveInput::Point(0, mode, CurveInput::Value(zero, i));
            unsigned count = 1;
            if (i == MMS_CAMERA_CURVE_X) {
                lane[count++] = CurveInput::Point(6, MMS_CAMERA_CURVE_BEZIER, -76);
                lane[count++] = CurveInput::Point(15, mode, middle.position[0]);
            }
            if (i == MMS_CAMERA_CURVE_Y) lane[count++] = CurveInput::Point(3, mode, 24);
            if (i == MMS_CAMERA_CURVE_RY) lane[count++] = CurveInput::Point(6, mode, .75);
            if (i == MMS_CAMERA_CURVE_ORTHOGRAPHIC) lane[count++] = CurveInput::Point(10, mode, 1);
            if (i == MMS_CAMERA_CURVE_DISTANCE) {
                lane[count++] = CurveInput::Point(15, mode, middle.distance);
                lane[count++] = CurveInput::Point(31, mode, last.distance);
            }
            lanes[i] = {Header<MmsCameraCurveLaneV1>(), i, 0, CurveSpan(lane.data(), count)};
        }
        parents[0] = {Header<MmsCameraCurveParentPointV1>(), 0, MMS_CAMERA_MOTION_PARENT_NONE, {}, {}};
    }

    MmsPositiveCameraCurvesV1 Batch() const {
        return {Header<MmsPositiveCameraCurvesV1>(), 0, 0, CurveSpan(lanes.data(), lanes.size()), CurveSpan(parents.data(), parents.size())};
    }
};

MmsResult CheckPositiveEditSamples(const Probe& p, MmsHandle source) {
    const auto zeroX = KeyAt(p.original, 0)->position[0];
    const double smoothQuarter = (27 * zeroX + 5 * -76.) / 32.;
    MmsCameraMotionSampleV1 between{}, peer{}, x{}, beforeStep{}, step{};
    constexpr int64_t fine = 10000000000000000LL;
    if (p.Sample(source, {1, 20}, between) != MMS_OK || p.Sample(source, {1, 10}, peer) != MMS_OK ||
        p.Sample(source, {1, 5}, x) != MMS_OK || p.Sample(source, {10 * fine - 1, 30 * fine}, beforeStep) != MMS_OK ||
        p.Sample(source, {1, 3}, step) != MMS_OK || !std::isfinite(between.position[0]) ||
        std::abs(between.position[0] - smoothQuarter) > 1.e-4 || peer.position[1] != 24 || x.position[0] != -76 ||
        x.rotationRadians[1] != .75 || x.parentKind != MMS_CAMERA_MOTION_PARENT_NONE ||
        beforeStep.orthographic != KeyAt(p.original, 0)->orthographic || step.orthographic != 1)
        return p.Fail("1.18 local Bezier lane ignores other-lane proxy, keeps radians, and switches precisely at the step");
    return MMS_OK;
}

MmsResult PreparePositiveEdit(Probe& p) {
    if (!p.positiveEdit.replacePositiveCameraMotionCurves) return p.Fail("1.18 positive curve editing advertised", MMS_E_VERSION);
    if (p.source) return MMS_E_CONFLICT;
    if (const auto status = p.CaptureSampling(p.source); status != MMS_OK) return status;
    if (p.Read(p.source, p.original) != MMS_OK || p.original.info.playheadFrame != -5 ||
        !(p.original.info.flags & MMS_CAMERA_MOTION_ACTIVE_CAMERA) || !KeyAt(p.original, -7) ||
        !KeyAt(p.original, 0) || !KeyAt(p.original, 15) || !KeyAt(p.original, 31) || KeyAt(p.original, 6))
        return p.Fail("1.18 begins in camera mode at a negative playhead, with sparse positive registrations");
    const bool negativeAuthor = KeyAt(p.original, -7)->flags & MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE;
    if (negativeAuthor) {
        if (VerifySignedAuthorSamples(p, p.source) != MMS_OK) return MMS_E_FAILED;
        p.Log("camera positive 1.18 baseline has real negative authors to preserve");
    } else if (ExpectX(p, p.source, HiddenPoint, 100, "original positive authored hidden X is loaded") != MMS_OK)
        return MMS_E_FAILED;
    return MMS_OK;
}

MmsResult RejectPositiveEdit(Probe& p) {
    if (!p.source || p.original.keys.empty()) return MMS_E_NOT_READY;
    PositiveCurveInput input(p.original);
    auto batch = input.Batch();
    batch.reserved = 1;
    auto status = p.ReplacePositiveCurves(p.source, batch);
    if (status != MMS_E_ARGUMENT) return p.Fail("1.18 rejects malformed parent request header", status);
    batch.reserved = 0;
    input.parents[0].parentKind = MMS_CAMERA_MOTION_PARENT_UNRESOLVED;
    status = p.ReplacePositiveCurves(p.source, batch);
    if (status != MMS_E_ARGUMENT) return p.Fail("1.18 rejects invalid parent after numerical lanes", status);
    input.parents[0].parentKind = MMS_CAMERA_MOTION_PARENT_NONE;
    input.parents[0].frame = 1;
    status = p.ReplacePositiveCurves(p.source, batch);
    if (status != MMS_E_ARGUMENT) return p.Fail("1.18 rejects a parent track not starting at zero", status);
    input.parents[0].frame = 0;
    std::thread worker([&] { status = p.ReplacePositiveCurves(p.source, batch); });
    worker.join();
    if (status != MMS_E_THREAD) return p.Fail("1.18 refuses an edit from a worker", status);
    Lease fresh{p};
    Snapshot current;
    if (p.CaptureSampling(fresh.handle) != MMS_OK || p.Read(fresh.handle, current) != MMS_OK ||
        !SameKeys(p.original, current) || p.original.info.sceneRevision != current.info.sceneRevision ||
        SameSamples(p, p.source, fresh.handle, PositiveCurveTimes, "invalid parent cannot alter positive samples") != MMS_OK)
        return p.Fail("1.18 rejects invalid parents and worker without publishing registrations or history");
    p.Log("camera positive 1.18 bad parent tail and worker were rejected without changing the scene");
    return MMS_OK;
}

MmsResult CommitPositiveEdit(Probe& p) {
    if (!p.source || p.original.keys.empty()) return MMS_E_NOT_READY;
    if (!p.edited.keys.empty()) return MMS_E_CONFLICT;
    PositiveCurveInput input(p.original);
    const auto batch = input.Batch();
    const auto status = p.ReplacePositiveCurves(p.source, batch);
    if (status == MMS_E_BUSY || status == MMS_E_NOT_READY) return status;
    if (status != MMS_OK) return p.Fail("1.18 replaces the positive track from a negative playhead", status);
    Lease fresh{p}, afterNoop{p};
    Snapshot actual, unchanged;
    if (p.CaptureSampling(fresh.handle) != MMS_OK || p.Read(fresh.handle, actual) != MMS_OK ||
        !SameNegativeKeys(p.original, actual) || actual.info.playheadFrame != -5 ||
        actual.info.sceneRevision == p.original.info.sceneRevision ||
        actual.keys.size() != p.original.keys.size() + 3 || !KeyAt(actual, 3) || !KeyAt(actual, 6) || !KeyAt(actual, 10) ||
        SameSamples(p, p.source, fresh.handle, NegativeCurveTimes, "positive replacement must not alter any negative samples") != MMS_OK ||
        CheckPositiveEditSamples(p, fresh.handle) != MMS_OK)
        return p.Fail("1.18 mirrors positive keys, preserves negative authoring and respects the independent sparse curves");
    const auto stale = p.ReplacePositiveCurves(p.source, batch);
    if (stale != MMS_E_STALE) return p.Fail("1.18 retained input cannot edit again", stale);
    const auto noop = p.ReplacePositiveCurves(fresh.handle, batch);
    if (noop != MMS_OK) return p.Fail("1.18 identical positive curve replacement must succeed", noop);
    if (p.CaptureSampling(afterNoop.handle) != MMS_OK || p.Read(afterNoop.handle, unchanged) != MMS_OK ||
        !SameKeys(actual, unchanged) || actual.info.sceneRevision != unchanged.info.sceneRevision ||
        SameSamples(p, fresh.handle, afterNoop.handle, PositiveCurveTimes, "no-op preserves prior positive curves") != MMS_OK)
        return p.Fail("1.18 identical positive curve replacement creates no edit or revision");
    p.edited = std::move(actual);
    p.Log("camera positive 1.18 replaced sparse lanes from negative playhead, mirrored keys, and replay was a no-op");
    return MMS_OK;
}

MmsResult VerifyPositiveHistory(Probe& p, WPARAM stage) {
    if (!p.source || p.edited.keys.empty()) return MMS_E_NOT_READY;
    Lease fresh{p};
    if (const auto status = p.CaptureSampling(fresh.handle); status != MMS_OK) return status;
    Snapshot current, retained;
    const bool undo = stage == 31;
    if (p.Read(fresh.handle, current) != MMS_OK || p.Read(p.source, retained) != MMS_OK ||
        !SameKeys(current, undo ? p.original : p.edited) || !SameKeys(retained, p.original) ||
        !Identical(retained.info, p.original.info) ||
        SameSamples(p, p.source, fresh.handle, NegativeCurveTimes, "history/reload must keep frozen negative curves unchanged") != MMS_OK)
        return p.Fail("1.18 ordinary history or reopen preserves registrations, original snapshot, and negative samples");
    if ((undo ? SameSamples(p, p.source, fresh.handle, PositiveCurveTimes, "one undo restores original positive author") :
                CheckPositiveEditSamples(p, fresh.handle)) != MMS_OK) return MMS_E_FAILED;
    if (stage == 33) {
        PositiveCurveInput input(p.original);
        const auto stale = p.ReplacePositiveCurves(p.source, input.Batch());
        if (current.info.sceneGeneration == retained.info.sceneGeneration || stale != MMS_E_STALE)
            return p.Fail("1.18 reopened project rejects editing via the prior generation", stale);
        p.Log("camera positive 1.18 ordinary save and reopen restored edited lanes and left old source frozen");
    } else if (undo) p.Log("camera positive 1.18 one ordinary undo restored original authored and registered keys");
    else p.Log("camera positive 1.18 ordinary redo restored the edited and mirrored positive curves");
    return MMS_OK;
}

MmsResult RemovePositiveAuthor(Probe& p) {
    if (!p.source || p.edited.keys.empty()) return MMS_E_NOT_READY;
    Lease source{p}, raw{p}, legacy{p};
    Snapshot before, after;
    if (const auto status = p.CaptureSampling(source.handle); status != MMS_OK) return status;
    if (p.Read(source.handle, before) != MMS_OK || !SameKeys(before, p.edited))
        return p.Fail("1.18 remove starts with authored lane proxies in the native registrations");
    const MmsPositiveCameraCurvesV1 batch{Header<MmsPositiveCameraCurvesV1>(), MMS_CAMERA_CURVE_REMOVE, 0,
        CurveSpan<MmsCameraCurveLaneV1>(nullptr, 0), CurveSpan<MmsCameraCurveParentPointV1>(nullptr, 0)};
    const auto status = p.ReplacePositiveCurves(source.handle, batch);
    if (status == MMS_E_BUSY || status == MMS_E_NOT_READY) return status;
    if (status != MMS_OK) return p.Fail("1.18 removes only the positive authored curves", status);
    if (p.CaptureSampling(raw.handle) != MMS_OK || p.Read(raw.handle, after) != MMS_OK ||
        !SameKeys(before, after) || after.info.sceneRevision == before.info.sceneRevision ||
        SameSamples(p, p.source, raw.handle, NegativeCurveTimes, "remove keeps negative samples unchanged") != MMS_OK ||
        CheckPositiveEditSamples(p, source.handle) != MMS_OK)
        return p.Fail("1.18 removes author but keeps all mirrored registrations and both original frozen author tracks");
    // Legacy capture remains unsupported when a negative author is present.
    // On the positive fixture it now gives the same native-only sampler.
    if (!(KeyAt(p.original, -7)->flags & MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE) &&
        (p.Capture(legacy.handle) != MMS_OK || SameSamples(p, legacy.handle, raw.handle, PositiveCurveTimes,
            "remove restores the legacy native sampler for nonnegative frames") != MMS_OK))
        return MMS_E_FAILED;
    p.Log("camera positive 1.18 removal kept all mirrored keys and restored native sampling");
    return MMS_OK;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM stage, LPARAM arg) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(arg)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, stage, arg);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
        switch (stage) {
        case 1: return Prepare(p);
        case 2: return RejectInvalid(p);
        case 3: return Apply(p);
        case 4: case 5: case 6: case 8: return Verify(p, stage);
        case 7: return DeleteNegativeKey(p);
        case 9: return PrepareAuthored(p);
        case 10: return VerifyAuthoredReplacement(p);
        case 11: return PrepareSignedAuthored(p);
        case 12: return VerifySignedAuthorReload(p);
        case 13: return PrepareCurveEdit(p);
        case 14: return RejectCurveEdits(p);
        case 15: return CommitCurveEdit(p);
        case 16: case 17: case 18: case 20: return VerifyCurveHistory(p, stage);
        case 19: return RemoveCurveAuthor(p);
        case 21: return PrepareCurveParent(p);
        case 22: return RejectCurveParent(p);
        case 23: return CommitCurveParent(p);
        case 24: case 25: case 26: return VerifyCurveParent(p, stage);
        case 27: return VerifyParentDelete(p);
        case 28: return PreparePositiveEdit(p);
        case 29: return RejectPositiveEdit(p);
        case 30: return CommitPositiveEdit(p);
        case 31: case 32: case 33: case 35: return VerifyPositiveHistory(p, stage);
        case 34: return RemovePositiveAuthor(p);
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("unexpected probe exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe{host};
    return *out ? MMS_OK : MMS_E_MEMORY;
}
MmsResult MMS_CALL Start(void* state) {
    static_assert(offsetof(MmsEvaluationApiV1_14, replaceSignedCameraMotionRange) == sizeof(MmsEvaluationApiV1_13));
    static_assert(offsetof(MmsEvaluationApiV1_15, sampleCameraMotion) == sizeof(MmsEvaluationApiV1_14));
    static_assert(offsetof(MmsEvaluationApiV1_16, createCameraSamplingSource) == sizeof(MmsEvaluationApiV1_15));
    static_assert(offsetof(MmsEvaluationApiV1_17, replaceNegativeCameraMotionCurves) == sizeof(MmsEvaluationApiV1_16));
    static_assert(offsetof(MmsEvaluationApiV1_18, replacePositiveCameraMotionCurves) == sizeof(MmsEvaluationApiV1_17));
    static_assert(sizeof(MmsCameraMotionReplaceV1) == 40 && sizeof(MmsCameraMotionKeyV1) == 152);
    static_assert(sizeof(MmsCameraMotionSampleV1) == 120);
    static_assert(sizeof(MmsCameraCurvePointV1) == 56 && sizeof(MmsCameraCurveLaneV1) == 40 &&
                  sizeof(MmsCameraCurveParentPointV1) == 56 && sizeof(MmsCameraCurveEditV1) == 64 &&
                  sizeof(MmsCameraCurveReplaceV1) == 32);
    static_assert(sizeof(MmsPositiveCameraCurvesV1) == 64);
    auto& p = *static_cast<Probe*>(state);
    struct PreviousTable { MmsEvaluationApiV1_13 table{}; uint64_t guard = 0x4c425881; } legacy;
    const auto query = [&](uint32_t minor, uint32_t size, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, size, out);
    };
    if (query(13, sizeof(legacy.table), &legacy.table) != MMS_OK || legacy.guard != 0x4c425881)
        return p.Fail("1.13 sized query must preserve suffix");
    struct PreviousWrite { MmsEvaluationApiV1_14 table{}; uint64_t guard = 0x8e512534; } previous;
    if (query(14, sizeof(legacy.table), &legacy.table) != MMS_E_ARGUMENT || legacy.guard != 0x4c425881 ||
        query(14, sizeof(previous.table), &previous.table) != MMS_OK ||
        previous.guard != 0x8e512534 || !previous.table.replaceSignedCameraMotionRange)
        return p.Fail("1.14 version and table size");
    std::array<unsigned char, sizeof(previous)> guardedBytes{};
    std::memcpy(guardedBytes.data(), &previous, sizeof(previous));
    struct PreviousSample { MmsEvaluationApiV1_15 table{}; uint64_t guard = 0xd41ae234; } samplePrefix;
    if (query(15, sizeof(previous.table), &previous.table) != MMS_E_ARGUMENT ||
        std::memcmp(guardedBytes.data(), &previous, sizeof(previous)) ||
        query(15, sizeof(samplePrefix.table), &samplePrefix.table) != MMS_OK ||
        samplePrefix.guard != 0xd41ae234 || !samplePrefix.table.sampleCameraMotion)
        return p.Fail("1.15 version and guarded 1.14 prefix size");
    const auto version16 = query(16, sizeof(p.authored), &p.authored);
    if (version16 != MMS_E_VERSION) {
        std::array<unsigned char, sizeof(samplePrefix)> guardedSample{};
        std::memcpy(guardedSample.data(), &samplePrefix, sizeof(samplePrefix));
        const auto& authoredHeader = p.authored.base.base.base.base.base.base.base.base.base.h;
        if (version16 != MMS_OK || !p.authored.createCameraSamplingSource || !p.authored.base.sampleCameraMotion ||
            authoredHeader.minor != 16 || authoredHeader.size != sizeof(p.authored) ||
            query(16, sizeof(samplePrefix.table), &samplePrefix.table) != MMS_E_ARGUMENT ||
            std::memcmp(guardedSample.data(), &samplePrefix, sizeof(samplePrefix)))
            return p.Fail("1.16 version and guarded 1.15 prefix size", version16);
    }
    const auto version17 = query(17, sizeof(p.curveEdit), &p.curveEdit);
    if (version17 != MMS_E_VERSION) {
        struct SamplingPrefix { MmsEvaluationApiV1_16 table; uint64_t guard; } prefix{p.authored, 0xa49d90e4};
        std::array<unsigned char, sizeof(prefix)> saved{};
        std::memcpy(saved.data(), &prefix, sizeof(prefix));
        const auto& header = p.curveEdit.base.base.base.base.base.base.base.base.base.base.h;
        if (version16 != MMS_OK || version17 != MMS_OK ||
            !p.curveEdit.replaceNegativeCameraMotionCurves || header.minor != 17 || header.size != sizeof(p.curveEdit) ||
            query(17, sizeof(prefix.table), &prefix.table) != MMS_E_ARGUMENT ||
            std::memcmp(saved.data(), &prefix, sizeof(prefix)))
            return p.Fail("1.17 version and guarded 1.16 prefix size", version17);
    }
    const auto version18 = query(18, sizeof(p.positiveEdit), &p.positiveEdit);
    if (version18 != MMS_E_VERSION) {
        struct EditorPrefix { MmsEvaluationApiV1_17 table; uint64_t guard; } prefix{p.curveEdit, 0x72090c11};
        std::array<unsigned char, sizeof(prefix)> saved{};
        std::memcpy(saved.data(), &prefix, sizeof(prefix));
        const auto& header = p.positiveEdit.base.base.base.base.base.base.base.base.base.base.base.h;
        if (version17 != MMS_OK || version18 != MMS_OK ||
            !p.positiveEdit.replacePositiveCameraMotionCurves || header.minor != 18 || header.size != sizeof(p.positiveEdit) ||
            query(18, sizeof(prefix.table), &prefix.table) != MMS_E_ARGUMENT ||
            std::memcmp(saved.data(), &prefix, sizeof(prefix)))
            return p.Fail("1.18 version and guarded 1.17 prefix size", version18);
    }
    p.read = legacy.table;
    p.write = previous.table;
    p.evaluate = samplePrefix.table;
    if (p.Base().h.size != sizeof(p.read) || p.Base().h.minor != 13 ||
        p.write.base.base.base.base.base.base.base.h.minor != 14 ||
        p.write.base.base.base.base.base.base.base.h.size != sizeof(p.write) ||
        p.evaluate.base.base.base.base.base.base.base.base.h.minor != 15 ||
        p.evaluate.base.base.base.base.base.base.base.base.h.size != sizeof(p.evaluate))
        return p.Fail("negotiated table headers");
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = p.module;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    if (!p.window) { UnregisterClassW(WindowClass, p.module); return MMS_E_FAILED; }
    return MMS_OK;
}
MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.window) {
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
    }
    if (p.source) {
        if (const auto result = p.Base().release(p.Context(), p.source); result != MMS_OK) return result;
        p.source = 0;
    }
    if (p.boundSource) {
        if (const auto result = p.Base().release(p.Context(), p.boundSource); result != MMS_OK) return result;
        p.boundSource = 0;
    }
    p.Log("camera write snapshot released on normal stop");
    return MMS_OK;
}
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
void MMS_CALL Event(void* state, const MmsEventV1* event) {
    auto& p = *static_cast<Probe*>(state);
    if (event->kind == MMS_EVENT_PROJECT_OPENED) p.Log("camera write project opened");
    if (event->kind == MMS_EVENT_PROJECT_SAVED) p.Log("camera write project saved");
}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
