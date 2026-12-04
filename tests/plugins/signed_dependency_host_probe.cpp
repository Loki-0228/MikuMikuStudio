#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/dx12_viewport.h>
#include <mms/evaluation.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <new>
#include <thread>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
constexpr wchar_t WindowClass[] = L"MMSSignedDependencyProbe";
constexpr UINT Inspect = WM_APP + 0x69;
constexpr MmsTime Disabled{-2, 5}, Enabled{-1, 5};
constexpr MmsTime BeforeEnabled{-((int64_t(1) << 60) + 1), uint64_t(5) << 60};
constexpr uint32_t AttachBone = 0, TipBone = 2;
using Point = std::array<float, 3>;
constexpr Point Origin{0, 0, 0}, DriverPoint{8, 3, 0}, ReplacementPoint{-11, 4, 0};
constexpr Point StraightTip{2, 0, 0}, SolvedTip{8, 5, 0}, DetachedTip{0, 2, 0};

bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }
bool Named(MmsString value, const char* expected) {
    const auto bytes = std::strlen(expected);
    return value.data && value.bytes == bytes && std::memcmp(value.data, expected, bytes) == 0;
}
bool Near(float a, float b) { return std::abs(a - b) < 2e-3f; }

struct Lease {
    explicit Lease(const MmsEvaluationApiV1& api) : api(api) {}
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() { Close(); }
    MmsResult Close() {
        if (!handle) return MMS_OK;
        const auto result = api.release(api.context, handle);
        if (result == MMS_OK) handle = 0;
        return result;
    }
    const MmsEvaluationApiV1& api;
    MmsHandle handle = 0;
};

struct BindLease {
    explicit BindLease(const MmsSceneApiV1& api) : api(api) {}
    BindLease(const BindLease&) = delete;
    BindLease& operator=(const BindLease&) = delete;
    ~BindLease() { if (snapshot.handle) api.release(api.context, snapshot.handle); }
    const MmsSceneApiV1& api;
    MmsSnapshotV1 snapshot{};
};

struct Models {
    MmsObjectRef driver{}, follower{};
};

struct Poses {
    MmsEvaluationScenePoseV1 driver{}, attach{}, tip{};
};

struct Probe {
    explicit Probe(const MmsHostV1* host) : host(host), savedSource(scene), savedFrame(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1 scene{};
    MmsEvaluationApiV1 boneEdit{};
    MmsEvaluationApiV1 signedScene{};
    MmsSceneApiV1 bind{};
    MmsSceneEditApiV1 edit{};
    MmsDx12ViewportApiV1 viewport{};
    Lease savedSource, savedFrame;
    Models initial{}, reopened{}, restored{};
    std::array<MmsObjectRef, 2> removed{};
    std::array<MmsId, 3> physicsIds{};
    unsigned removals = 0;
    bool removalPending = false;
    bool checkPhysics = false;
    MmsResult removalStatus = MMS_E_NOT_READY;
    Poses savedPoses{};
    uint32_t projectOpens = 0;
    HMODULE module = nullptr;
    HWND window = nullptr, timeline = nullptr;
    std::array<std::array<Point, 3>, 2> observed{};
    std::array<bool, 2> observedReady{};

    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text) const { Log(text); return MMS_E_FAILED; }
    MmsResult Report(const char* operation, MmsResult result) const {
        if (result != MMS_OK && result != MMS_E_NOT_READY) {
            char message[160];
            std::snprintf(message, sizeof(message), "signed dependency %s returned %d", operation, int(result));
            Log(message);
        }
        return result;
    }
    bool CheckPoint(const char* label, const float* actual, const Point& expected) const {
        if (std::equal(expected.begin(), expected.end(), actual, Near)) return true;
        char message[256];
        std::snprintf(message, sizeof(message), "signed dependency %s=(%.6g, %.6g, %.6g), expected (%.6g, %.6g, %.6g)",
            label, actual[0], actual[1], actual[2], expected[0], expected[1], expected[2]);
        Log(message);
        return false;
    }
    MmsResult Capture(Lease& out) const {
        const MmsEvaluationSignedSceneQueryV1 query{Header<MmsEvaluationSignedSceneQueryV1>(), 0,
            MMS_EVALUATION_SIGNED_SCENE_SKELETON, 0};
        return signedScene.createSignedSceneSource(scene.context, &query, &out.handle);
    }
    MmsResult Evaluate(const Lease& source, MmsTime time, Lease& out) const {
        const MmsEvaluationFrameQueryV1 query{Header<MmsEvaluationFrameQueryV1>(), source.handle, time, 0, 0, 0, 0};
        return signedScene.evaluateSignedFrame(scene.context, &query, &out.handle);
    }
    MmsResult ReadBindModels(Models& out, const MmsTime* exact = nullptr) const {
        const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND,
            exact ? 0u : MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_BONES, {}, exact ? *exact : MmsTime{0, 1}, {}};
        BindLease lease{bind};
        if (const auto status = bind.acquire(bind.context, &query, &lease.snapshot); status != MMS_OK) return status;
        MmsSpan objects{};
        if (const auto status = bind.objects(bind.context, lease.snapshot.handle, &objects); status != MMS_OK) return status;
        if (objects.stride != sizeof(MmsObjectV1) || objects.recordVersion != 1 || objects.count > 2 || !objects.data)
            return Fail("signed dependency unexpected PMX fixture object set");
        for (uint64_t i = 0; i < objects.count; ++i) {
            const auto& object = static_cast<const MmsObjectV1*>(objects.data)[i];
            if (object.kind != MMS_OBJECT_MODEL) return MMS_E_FAILED;
            if (Named(object.name, "Driver")) out.driver = object.object;
            else if (Named(object.name, "Follower")) out.follower = object.object;
            else return Fail("signed dependency bind object did not match the generated PMX names");
        }
        return MMS_OK;
    }
    MmsResult ReadPoses(const Lease& frame, const Models& models, Poses& out) const {
        MmsEvaluationFrameInfoV1 info{};
        if (const auto status = scene.describeFrame(scene.context, frame.handle, &info); status != MMS_OK) return status;
        if (info.modelCount != (models.driver.generation ? 2u : 1u)) return MMS_E_FAILED;
        bool haveDriver = !models.driver.generation, haveFollower = false;
        for (uint32_t i = 0; i < info.modelCount; ++i) {
            MmsEvaluationSceneModelV1 model{};
            if (const auto status = scene.frameModelAt(scene.context, frame.handle, i, &model); status != MMS_OK) return status;
            if (Same(models.driver, model.object) && model.boneCount == 1) {
                if (const auto status = scene.readBonePose(scene.context, frame.handle, i, 0, &out.driver); status != MMS_OK)
                    return status;
                haveDriver = true;
            } else if (Same(models.follower, model.object) && model.boneCount == 4) {
                if (const auto status = scene.readBonePose(scene.context, frame.handle, i, AttachBone, &out.attach); status != MMS_OK)
                    return status;
                if (const auto status = scene.readBonePose(scene.context, frame.handle, i, TipBone, &out.tip); status != MMS_OK)
                    return status;
                haveFollower = true;
            }
        }
        return haveDriver && haveFollower ? MMS_OK : MMS_E_NOT_FOUND;
    }
    MmsResult CheckPoses(const Poses& poses, const Point& driver, const Point& root, const Point& tip) const {
        return CheckPoint("driver root", poses.driver.jointPosition, driver) &&
            CheckPoint("follower attachment", poses.attach.jointPosition, root) &&
            CheckPoint("IK tip", poses.tip.jointPosition, tip) ? MMS_OK : MMS_E_FAILED;
    }
};

MmsResult SeedDriver(Probe& p, MmsObjectRef expected, const Point& position) {
    Lease source{p.scene};
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), {}, 0, 0, 0};
    const auto& api = p.boneEdit;
    if (const auto status = api.createBoneMotionSource(p.scene.context, &query, &source.handle); status != MMS_OK)
        return status;
    MmsBoneMotionInfoV1 info{};
    MmsBoneMotionTrackV1 track{};
    MmsBoneMotionKeyV1 key{};
    if (api.describeBoneMotion(p.scene.context, source.handle, &info) != MMS_OK ||
        !(info.flags & MMS_MOTION_ACTIVE_MODEL) || !Same(info.object, expected) || info.trackCount != 1 ||
        api.boneMotionTrackAt(p.scene.context, source.handle, 0, &track) != MMS_OK || track.keyCount != 1 ||
        api.readBoneMotionKeys(p.scene.context, source.handle, track.firstKey, 1, &key) != MMS_OK || key.frame)
        return p.Fail("signed dependency expected Driver as active single-bone PMX");
    key.frame = -12;
    key.flags = MMS_MOTION_KEY_NATIVE_CONTROLS | MMS_MOTION_KEY_PHYSICS_KNOWN;
    std::copy(position.begin(), position.end(), key.position);
    constexpr uint8_t linear[]{20, 20, 107, 107};
    for (unsigned point = 0; point < 4; ++point) std::fill_n(key.interpolation + 4 * point, 4, linear[point]);
    std::copy_n(linear, 4, key.scaleInterpolation);
    auto next = key;
    next.frame = -6;
    const MmsBoneMotionKeyV1 keys[]{key, next};
    const MmsBoneMotionTrackEditV1 row{track.bone, {keys, 2, sizeof(key), 1}};
    const MmsBoneMotionReplaceV1 request{Header<MmsBoneMotionReplaceV1>(), -12, -6, {&row, 1, sizeof(row), 1}};
    return p.boneEdit.replaceSignedBoneMotionRange(p.scene.context, source.handle, &request);
}

MmsResult InspectFixtures(Probe& p) {
    if (auto result = p.ReadBindModels(p.initial); result != MMS_OK) return result;
    if (!p.initial.driver.generation || !p.initial.follower.generation) return MMS_E_NOT_READY;
    if (auto result = SeedDriver(p, p.initial.driver, DriverPoint); result != MMS_OK) return result;
    p.Log("signed dependency seeded real Driver PMX negative bone motion");
    return MMS_OK;
}

MmsResult CheckFrame(Probe& p, const Lease& source, const Models& models, MmsTime time,
    const Point& driver, const Point& root, const Point& tip) {
    Lease frame{p.scene};
    Poses poses{};
    if (auto result = p.Evaluate(source, time, frame); result != MMS_OK) return result;
    if (auto result = p.ReadPoses(frame, models, poses); result != MMS_OK) return result;
    return p.CheckPoses(poses, driver, root, tip);
}

MmsResult InspectSigned(Probe& p) {
    Lease display{p.scene};
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), p.initial.follower, 0, 0, 0};
    if (auto result = p.scene.createSourceChannels(p.scene.context, &query, MMS_EVALUATION_CAP_DISPLAY,
            &display.handle); result != MMS_OK) return result;
    MmsEvaluationSourceInfoV1 info{};
    MmsEvaluationSelectorV1 selector{};
    if (p.scene.describeSourceDisplay(p.scene.context, display.handle, &info) != MMS_OK || info.ikCount != 1 ||
        p.scene.selectorAt(p.scene.context, display.handle, 0, &selector) != MMS_OK ||
        !(selector.flags & MMS_EVALUATION_SELECTOR_GLOBAL))
        return p.Fail("signed dependency fixture does not expose one real IK chain and a global selector");
    if (auto result = p.Capture(p.savedSource); result != MMS_OK) return result;
    if (auto result = CheckFrame(p, p.savedSource, p.initial, Disabled, DriverPoint, Origin, StraightTip); result != MMS_OK)
        return result;
    if (auto result = CheckFrame(p, p.savedSource, p.initial, BeforeEnabled, DriverPoint, Origin, StraightTip); result != MMS_OK)
        return result;
    if (auto result = p.Evaluate(p.savedSource, Enabled, p.savedFrame); result != MMS_OK) return result;
    if (auto result = p.ReadPoses(p.savedFrame, p.initial, p.savedPoses); result != MMS_OK) return result;
    if (auto result = p.CheckPoses(p.savedPoses, DriverPoint, DriverPoint, SolvedTip); result != MMS_OK) return result;
    MmsResult workerStatus = MMS_E_FAILED;
    Poses workerPoses{};
    std::thread worker([&] {
        Lease frame{p.scene};
        workerStatus = p.Evaluate(p.savedSource, {-6, 30}, frame);
        if (workerStatus == MMS_OK) workerStatus = p.ReadPoses(frame, p.initial, workerPoses);
    });
    worker.join();
    if (workerStatus != MMS_OK || std::memcmp(&workerPoses, &p.savedPoses, sizeof(Poses)))
        return p.Fail("signed dependency worker did not match the retained render-independent pose");
    p.Log("signed dependency 1.20 verified a real two-model external parent and IK at an exact negative cut and on a worker");
    return MMS_OK;
}

MmsResult InspectSeek(Probe& p, bool enabled) {
    const auto time = enabled ? Enabled : Disabled;
    Models live{};
    if (auto result = p.ReadBindModels(live, &time); result != MMS_OK) return result;
    if (!Same(live.driver, p.initial.driver) || !Same(live.follower, p.initial.follower)) return MMS_E_STALE;
    if (p.viewport.setPreprocess) {
        const unsigned index = enabled ? 1u : 0u;
        if (!p.observedReady[index]) return MMS_E_NOT_READY;
        const auto& sample = p.observed[index];
        if (!p.CheckPoint("DX12 Driver matrix", sample[0].data(), DriverPoint) ||
            !p.CheckPoint("DX12 Follower matrix", sample[1].data(), enabled ? DriverPoint : Origin) ||
            !p.CheckPoint("DX12 IK tip matrix", sample[2].data(), enabled ? SolvedTip : StraightTip)) return MMS_E_FAILED;
        p.Log(enabled ? "signed dependency ordinary DX12 pose agrees at frame -6" :
            "signed dependency ordinary DX12 pose agrees at frame -12");
    }
    p.Log(enabled ? "signed dependency ordinary timeline reached frame -6" :
        "signed dependency ordinary timeline reached frame -12");
    return MMS_OK;
}

MmsResult CheckRetained(Probe& p) {
    Lease replay{p.scene};
    Poses recorded{}, recomputed{};
    if (auto result = p.ReadPoses(p.savedFrame, p.initial, recorded); result != MMS_OK) return result;
    if (auto result = p.Evaluate(p.savedSource, Enabled, replay); result != MMS_OK) return result;
    if (auto result = p.ReadPoses(replay, p.initial, recomputed); result != MMS_OK) return result;
    if (std::memcmp(&recorded, &p.savedPoses, sizeof(Poses)) || std::memcmp(&recomputed, &p.savedPoses, sizeof(Poses)))
        return p.Fail("signed dependency saved frame or replayed snapshot changed after the live scene changed");
    return MMS_OK;
}

MmsResult CheckModelPhysics(Probe& p, MmsObjectRef object) {
    if (!p.checkPhysics) return MMS_OK;
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME,
        MMS_CHANNEL_RIGIDS | MMS_CHANNEL_JOINTS, {}, {}, {&object, 1, sizeof(object), 1}};
    BindLease lease{p.bind};
    if (auto result = p.bind.acquire(p.bind.context, &query, &lease.snapshot); result != MMS_OK) return result;
    MmsSpan rigids{}, joints{};
    if (auto result = p.bind.readChannel(p.bind.context, lease.snapshot.handle, object, MMS_CHANNEL_RIGIDS, &rigids);
        result != MMS_OK) return result;
    if (auto result = p.bind.readChannel(p.bind.context, lease.snapshot.handle, object, MMS_CHANNEL_JOINTS, &joints);
        result != MMS_OK) return result;
    if (!rigids.data || rigids.count != 2 || rigids.stride != sizeof(MmsRigidV1) ||
        !joints.data || joints.count != 1 || joints.stride != sizeof(MmsJointV1))
        return p.Fail("unexpected published model physics definitions");
    const auto* bodies = static_cast<const MmsRigidV1*>(rigids.data);
    const auto& spring = *static_cast<const MmsJointV1*>(joints.data);
    if (bodies[0].mode != 0 || bodies[1].mode != 1 || !Near(bodies[1].mass, 1.f) ||
        spring.kind != MMS_JOINT_SPRING6DOF || !Same(spring.bodyA, bodies[0].id) ||
        !Same(spring.bodyB, bodies[1].id) || !Near(spring.springs[0], 2.f) || !Near(spring.springs[2], 4.f))
        return p.Fail("model physics definitions or joint body links changed");
    const std::array<MmsId, 3> ids{bodies[0].id, bodies[1].id, spring.id};
    if ((p.physicsIds[0].lo || p.physicsIds[0].hi) &&
        !std::equal(ids.begin(), ids.end(), p.physicsIds.begin(), [](MmsId a, MmsId b) { return Same(a, b); }))
        return p.Fail("model physics element IDs changed across restoration");
    p.physicsIds = ids;
    return MMS_OK;
}

MmsResult InspectReopen(Probe& p) {
    if (p.projectOpens != 1) return MMS_E_NOT_READY;
    if (auto result = p.ReadBindModels(p.reopened); result != MMS_OK) return result;
    if (!Same(p.initial.driver.id, p.reopened.driver.id) || !Same(p.initial.follower.id, p.reopened.follower.id) ||
        p.initial.driver.generation == p.reopened.driver.generation || p.initial.follower.generation == p.reopened.follower.generation)
        return p.Fail("signed dependency ordinary reopen failed to preserve BIND IDs and advance generations");
    Lease source{p.scene};
    if (auto result = p.Capture(source); result != MMS_OK) return result;
    if (auto result = CheckFrame(p, source, p.reopened, BeforeEnabled, DriverPoint, Origin, StraightTip); result != MMS_OK)
        return result;
    if (auto result = CheckFrame(p, source, p.reopened, Enabled, DriverPoint, DriverPoint, SolvedTip); result != MMS_OK)
        return result;
    if (auto result = CheckRetained(p); result != MMS_OK) return result;
    if (auto result = CheckModelPhysics(p, p.reopened.driver); result != MMS_OK) return result;
    p.Log("signed dependency preserved negative selector and IK after ordinary PMM reopen and retained the original scene");
    return MMS_OK;
}

MmsResult InspectDeleted(Probe& p, bool replacement) {
    Models live{};
    if (auto result = p.ReadBindModels(live); result != MMS_OK) return result;
    if (replacement != bool(live.driver.generation) || !Same(live.follower, p.reopened.follower)) return MMS_E_NOT_READY;
    if (replacement) {
        if (Same(live.driver, p.reopened.driver)) return p.Fail("signed dependency reused a removed Driver generation");
        if (auto result = SeedDriver(p, live.driver, ReplacementPoint); result != MMS_OK) return result;
    }
    Lease source{p.scene};
    if (auto result = p.Capture(source); result != MMS_OK) return result;
    if (auto result = CheckFrame(p, source, live, Enabled, replacement ? ReplacementPoint : Origin, Origin, DetachedTip);
        result != MMS_OK) return result;
    if (auto result = CheckRetained(p); result != MMS_OK) return result;
    p.Log(replacement ? "signed dependency replacement Driver motion did not hijack the detached negative selector" :
        "signed dependency ordinary target deletion detached negative selector and preserved IK and old snapshots");
    return MMS_OK;
}

MmsResult QueueModelRemoval(Probe& p, bool stale) {
    const auto& edit = p.edit;
    if (!edit.removeModel) return p.Fail("model removal service is missing");
    if (p.removalPending) return MMS_E_CONFLICT;
    void* context = edit.context;
    if (!stale) {
        if (edit.removeModel(context, p.reopened.driver) != MMS_E_BUSY)
            return p.Fail("model removal admitted an arbitrary UI callback");
        MmsResult result = MMS_OK;
        std::thread worker([&] { result = edit.removeModel(context, p.reopened.driver); });
        worker.join();
        if (result != MMS_E_THREAD) return p.Fail("model removal admitted a worker thread");
    }
    const auto run = stale ? +[](void* context) {
        auto& p = *static_cast<Probe*>(context);
        p.removalPending = false;
        p.removalStatus = p.edit.removeModel(p.edit.context, p.reopened.driver) == MMS_E_STALE
            ? MMS_OK : p.Fail("model removal admitted an old restored generation");
    } : +[](void* context) {
        auto& p = *static_cast<Probe*>(context);
        p.removalPending = false;
        const auto& edit = p.edit;
        if (edit.removeModel(edit.context, {}) != MMS_E_ARGUMENT) {
            p.removalStatus = p.Fail("model removal admitted an invalid reference");
            return;
        }
        p.removalStatus = edit.removeModel(edit.context, p.reopened.driver);
    };
    MmsHandle task{};
    const auto result = p.host->enqueueUi(p.host->context, run, [](void* context) {
        auto& p = *static_cast<Probe*>(context);
        p.removalPending = false;
        p.removalStatus = MMS_E_CANCELLED;
    }, &p, &task);
    p.removalPending = result == MMS_OK;
    return result;
}

MmsResult InspectRestored(Probe& p, bool reopen) {
    if (reopen && p.projectOpens < 2) return MMS_E_NOT_READY;
    Models live{};
    if (auto result = p.ReadBindModels(live); result != MMS_OK) return result;
    if (!live.driver.generation) return MMS_E_NOT_READY;
    const auto previous = p.restored.driver.generation ? p.restored.driver : p.reopened.driver;
    if (!Same(live.driver.id, previous.id) || live.driver.generation == previous.generation ||
        !Same(live.follower.id, p.reopened.follower.id) ||
        (live.follower.generation != p.reopened.follower.generation) != reopen)
        return p.Fail("model restoration lost logical identities or used an incorrect runtime generation");
    Lease source{p.scene};
    if (auto result = p.Capture(source); result != MMS_OK) return result;
    if (auto result = CheckFrame(p, source, live, BeforeEnabled, DriverPoint, Origin, StraightTip); result != MMS_OK)
        return result;
    if (auto result = CheckFrame(p, source, live, Enabled, DriverPoint, DriverPoint, SolvedTip); result != MMS_OK)
        return result;
    if (auto result = CheckRetained(p); result != MMS_OK) return result;
    if (auto result = CheckModelPhysics(p, live.driver); result != MMS_OK) return result;
    p.restored = live;
    return MMS_OK;
}

MmsResult CheckRemovalEvent(Probe& p, unsigned count) {
    if (p.removals < count) return MMS_E_NOT_READY;
    const auto expected = count == 1 ? p.reopened.driver : p.restored.driver;
    if (p.removals != count || !Same(p.removed[count - 1], expected))
        return p.Fail("model removal event did not carry the last live reference exactly once");
    return MMS_OK;
}

MmsResult MMS_CALL ObserveViewport(void* state, const MmsDx12ViewportFrameV1* prefix) {
    auto& p = *static_cast<Probe*>(state);
    if (!p.timeline || !prefix || prefix->h.major != 1 || prefix->h.size < sizeof(MmsDx12ViewportFrameV1))
        return MMS_E_UNSUPPORTED;
    wchar_t text[16]{};
    GetWindowTextW(p.timeline, text, static_cast<int>(std::size(text)));
    const bool enabled = std::wcscmp(text, L"-6") == 0;
    if (!enabled && std::wcscmp(text, L"-12") != 0) return MMS_E_UNSUPPORTED;
    const auto& frame = *prefix;
    const unsigned index = enabled ? 1u : 0u;
    bool driver = false, follower = false;
    if (!frame.readObject || !frame.offscreen || (frame.objectCount && !frame.objects)) return MMS_E_UNSUPPORTED;
    for (uint32_t i = 0; i < frame.objectCount; ++i) {
        const auto& object = frame.objects[i];
        if (object.kind != MMS_DX12_OBJECT_MODEL || !object.sourcePath) continue;
        const auto* slash = std::wcsrchr(object.sourcePath, L'\\');
        const auto* name = slash ? slash + 1 : object.sourcePath;
        const auto read = [&](int32_t bone, Point& point) {
            MmsDx12ObjectValueV1 value{};
            value.h = Header<MmsDx12ObjectValueV1>();
            if (frame.readObject(frame.offscreen, object.kind, object.slot, nullptr, bone, &value) != MMS_OK ||
                !(value.flags & MMS_DX12_OBJECT_MATRIX)) return false;
            std::copy_n(value.values + 12, point.size(), point.begin());
            return true;
        };
        if (_wcsicmp(name, L"Driver.pmx") == 0) driver = read(0, p.observed[index][0]);
        else if (_wcsicmp(name, L"Follower.pmx") == 0)
            follower = read(AttachBone, p.observed[index][1]) && read(TipBone, p.observed[index][2]);
    }
    p.observedReady[index] = driver && follower;
    return MMS_E_UNSUPPORTED;
}

// The viewport invokes preprocess only for the plugin that owns its base
// pass. Register an empty postprocess list to observe the stock renderer.
MmsResult MMS_CALL FinishViewport(void*, const MmsDx12ViewportFrameV1*) { return MMS_OK; }
void MMS_CALL RetireViewport(void*, uint64_t) {}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM action, LPARAM data) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, action, data);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
        switch (action) {
        case 1: return p.Report("seed Driver", InspectFixtures(p));
        case 2: return p.Report("check signed frames", InspectSigned(p));
        case 3: return p.Report("seek -12", InspectSeek(p, false));
        case 4: return p.Report("seek -6", InspectSeek(p, true));
        case 5: return p.Report("ordinary project reopen", InspectReopen(p));
        case 6: return p.Report("ordinary target deletion", InspectDeleted(p, false));
        case 7: return p.Report("replacement motion", InspectDeleted(p, true));
        case 8:
            p.timeline = reinterpret_cast<HWND>(data);
            p.observedReady = {};
            return IsWindow(p.timeline) ? MMS_OK : MMS_E_ARGUMENT;
        case 9: return QueueModelRemoval(p, false);
        case 10:
            if (p.removalPending) return MMS_E_NOT_READY;
            p.Report("model deletion task", p.removalStatus);
            return p.removalStatus == MMS_OK ? MMS_OK : MMS_E_FAILED;
        case 11: return InspectRestored(p, false);
        case 12: return QueueModelRemoval(p, true);
        case 13: return InspectRestored(p, true);
        case 14: return CheckRemovalEvent(p, 1);
        case 15: return CheckRemovalEvent(p, 2);
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("signed dependency probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    const auto query = [&](const char* service, uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, {service, std::strlen(service)}, 1, minor, bytes, out);
    };
    if (query("mms.scene.evaluate", 0, sizeof(p.scene), &p.scene) != MMS_OK ||
        query("mms.scene.evaluate", 0, sizeof(p.boneEdit), &p.boneEdit) != MMS_OK ||
        query("mms.scene.evaluate", 0, sizeof(p.signedScene), &p.signedScene) != MMS_OK ||
        query("mms.scene", 0, sizeof(p.bind), &p.bind) != MMS_OK || !p.signedScene.createSignedSceneSource ||
        !p.signedScene.evaluateSignedFrame || !p.boneEdit.replaceSignedBoneMotionRange || !p.bind.acquire)
        return p.Fail("signed dependency could not negotiate the required C ABI tables");
    const auto removeRequested = GetEnvironmentVariableW(L"MMS_PROBE_UNDOABLE_MODEL_REMOVAL", nullptr, 0) != 0;
    p.checkPhysics = GetEnvironmentVariableW(L"MMS_PROBE_MODEL_RIGIDS", nullptr, 0) != 0;
    if (removeRequested) {
        struct Table { MmsSceneEditApiV1 api{}; uint64_t canary = 93; } table;
        if (query(MMS_SCENE_EDIT_SERVICE, 0, sizeof(table.api), &table.api) != MMS_OK || table.canary != 93 ||
            !table.api.removeModel || !table.api.setAccessoryAttachment ||
            table.api.h.size != sizeof(table.api) || table.api.h.major != 1 ||
            table.api.h.minor != 0)
            return p.Fail("model removal service negotiation failed");
        const auto rejectedEdit = [&](unsigned minor, unsigned bytes, MmsResult expected) {
            Table unchanged;
            unchanged.api.h = {31, 7, 9};
            unsigned char original[sizeof(unchanged)];
            std::memcpy(original, &unchanged, sizeof(unchanged));
            return query(MMS_SCENE_EDIT_SERVICE, minor, bytes, &unchanged.api) == expected && unchanged.canary == 93 &&
                std::memcmp(original, &unchanged, sizeof(unchanged)) == 0;
        };
        if (!rejectedEdit(0, 48, MMS_E_ARGUMENT) ||
            !rejectedEdit(0, 56, MMS_E_ARGUMENT) || !rejectedEdit(0, 64, MMS_E_ARGUMENT) ||
            !rejectedEdit(0, sizeof(MmsSceneEditApiV1) - 1, MMS_E_ARGUMENT))
            return p.Fail("model removal scene edit prefix query did not preserve output");
        for (unsigned minor = 1; minor <= 4; ++minor)
            if (!rejectedEdit(minor, sizeof(MmsSceneEditApiV1), MMS_E_VERSION))
                return p.Fail("model removal scene edit nonzero minor query did not preserve output");
        p.edit = table.api;
    }
    const bool observeDx12 = GetEnvironmentVariableW(L"MMS_PROBE_SIGNED_DEPENDENCY_DX12", nullptr, 0) != 0;
    const auto& viewport = p.viewport;
    if (observeDx12 && (query(MMS_DX12_VIEWPORT_SERVICE, 0, sizeof(p.viewport), &p.viewport) != MMS_OK ||
        !p.viewport.setPreprocess || !viewport.setCallbacks))
        return p.Fail("signed dependency could not negotiate DX12 live observation");
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = p.module;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    if (!p.window) { UnregisterClassW(WindowClass, p.module); return MMS_E_FAILED; }
    if (observeDx12 && (p.viewport.setPreprocess(viewport.context, ObserveViewport, &p) != MMS_OK ||
        viewport.setCallbacks(viewport.context, FinishViewport, RetireViewport, &p) != MMS_OK)) {
        p.viewport.setPreprocess(viewport.context, nullptr, nullptr);
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
        return p.Fail("signed dependency could not register the DX12 viewport observer");
    }
    return MMS_OK;
}

MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.window) {
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
    }
    const auto frame = p.savedFrame.Close(), source = p.savedSource.Close();
    if (frame == MMS_OK && source == MMS_OK) p.Log("signed dependency released retained frame and source on normal stop");
    return frame != MMS_OK ? frame : source;
}

void MMS_CALL Event(void* state, const MmsEventV1* event) {
    auto& p = *static_cast<Probe*>(state);
    if (event->kind == MMS_EVENT_PROJECT_OPENED) ++p.projectOpens;
    if (event->kind == MMS_EVENT_OBJECT_REMOVED && p.edit.removeModel && p.reopened.driver.generation &&
        Same(event->object.id, p.reopened.driver.id)) {
        if (p.removals < p.removed.size()) p.removed[p.removals] = event->object;
        ++p.removals;
    }
}
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
