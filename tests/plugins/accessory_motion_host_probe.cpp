#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#ifdef MMS_ACCESSORY_DELETE_PROBE
#include <shlobj.h>
#include <cwchar>
#endif
#include <mms/evaluation.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <new>
#include <string>
#include <thread>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> bool HeaderValid(MmsHeader h) { return h.size == sizeof(T) && h.major == 1 && h.minor == 0; }
#ifdef MMS_ACCESSORY_WORLD_PROBE
constexpr wchar_t WindowClass[] = L"MMSAccessoryWorldProbe";
#elif defined(MMS_ACCESSORY_RANGE_PROBE)
constexpr wchar_t WindowClass[] = L"MMSAccessoryRangeProbe";
#elif defined(MMS_ACCESSORY_AUTHOR_PROBE)
constexpr wchar_t WindowClass[] = L"MMSAccessoryAuthorProbe";
#elif defined(MMS_ACCESSORY_POSITIVE_PROBE)
constexpr wchar_t WindowClass[] = L"MMSAccessoryPositiveProbe";
#elif defined(MMS_ACCESSORY_TAIL_PROBE)
constexpr wchar_t WindowClass[] = L"MMSAccessoryTailProbe";
#elif defined(MMS_ACCESSORY_DELETE_PROBE)
constexpr wchar_t WindowClass[] = L"MMSAccessoryDeleteProbe";
#else
constexpr wchar_t WindowClass[] = L"MMSAccessoryMotionProbe";
#endif
constexpr UINT Inspect = WM_APP + 0x74;
#ifdef MMS_ACCESSORY_DELETE_PROBE
constexpr UINT DropReplacement = WM_APP + 0x75;
#endif
constexpr MmsString EvaluationService{"mms.scene.evaluate", 18};
constexpr MmsString SceneService{"mms.scene", 9};
constexpr int64_t Large = INT64_C(1) << 56;
constexpr double Pi = 3.14159265358979323846;

bool Equal(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Equal(MmsObjectRef a, MmsObjectRef b) { return Equal(a.id, b.id) && a.generation == b.generation; }
[[maybe_unused]] bool Near(float actual, double expected) { return std::abs(double(actual) - expected) <= .00002; }

struct Lease {
    explicit Lease(const MmsEvaluationApiV1& api) : api(api) {}
    ~Lease() { Close(); }
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    MmsResult Close() {
        if (!handle) return MMS_OK;
        const auto result = api.release(api.context, handle);
        if (result == MMS_OK) handle = 0;
        return result;
    }
    const MmsEvaluationApiV1& api;
    MmsHandle handle = 0;
};

struct SceneObjects {
    MmsObjectRef accessory{}, model{};
    std::array<MmsId, 2> bones{};
};

struct Probe {
    explicit Probe(const MmsHostV1* host) : host(host), original(base)
#ifdef MMS_ACCESSORY_WORLD_PROBE
        , rig(base), positive(base), negative(base)
#elif defined(MMS_ACCESSORY_RANGE_PROBE)
        , edited(base)
#elif defined(MMS_ACCESSORY_AUTHOR_PROBE)
        , authoredNegative(base)
#elif defined(MMS_ACCESSORY_POSITIVE_PROBE)
        , authoredPositive(base)
#elif defined(MMS_ACCESSORY_TAIL_PROBE)
        , authoredTail(base)
#endif
    {}
    const MmsHostV1* host;
    MmsSceneApiV1 scene{};
    MmsEvaluationApiV1 base{};
    MmsEvaluationApiV1& api = base;
    Lease original;
    SceneObjects first{};
    MmsAccessoryMotionSourceInfoV1 originalInfo{};
#ifdef MMS_ACCESSORY_WORLD_PROBE
    MmsEvaluationApiV1 signedScene;
    MmsEvaluationApiV1 world;
    Lease rig, positive, negative;
    MmsAccessoryTransformV1 firstPositive{}, firstNegative{};
    bool liveMatrixPending[2]{};
#elif defined(MMS_ACCESSORY_RANGE_PROBE)
    MmsEvaluationApiV1 range;
    Lease edited;
    SceneObjects authored{};
#elif defined(MMS_ACCESSORY_AUTHOR_PROBE)
    MmsEvaluationApiV1 authoring;
    Lease authoredNegative;
#elif defined(MMS_ACCESSORY_POSITIVE_PROBE)
    MmsEvaluationApiV1 authoring;
    Lease authoredPositive;
#elif defined(MMS_ACCESSORY_TAIL_PROBE)
    MmsEvaluationApiV1 tail;
    Lease authoredTail;
#endif
    HWND window = nullptr;
    HMODULE module = nullptr;
    unsigned projectOpens = 0;
#ifdef MMS_ACCESSORY_DELETE_PROBE
    MmsObjectRef restored{}, replacement{};
    std::array<MmsObjectRef, 4> removed{};
    unsigned removedCount = 0;
    MmsSceneEditApiV1 sceneEdit{};
    MmsSceneEditApiV1 sceneImport{};
    MmsObjectRef imported{};
    MmsResult removalTaskResult = MMS_E_NOT_READY;
    bool removalTaskPending = false;
#endif

    void Log(const char* text) const { host->log(host->context, 1, {text, std::strlen(text)}); }
    MmsResult Fail(const char* text) const { Log(text); return MMS_E_FAILED; }

    MmsResult Capture(MmsObjectRef accessory, MmsHandle& handle, uint64_t limit = 0) const {
        const MmsEvaluationSourceQueryV1 request{Header<MmsEvaluationSourceQueryV1>(), accessory, limit, 0, 0};
        return api.createAccessoryMotionSource(base.context, &request, &handle);
    }

    MmsResult ReadScene(SceneObjects& objects, bool empty) const {
        const MmsSceneQueryV1 request{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME,
            empty ? 0u : MMS_CHANNEL_BONES};
        MmsSnapshotV1 snapshot{};
        if (const auto status = scene.acquire(scene.context, &request, &snapshot)) return status;
        struct Release {
            const MmsSceneApiV1& scene;
            MmsHandle handle;
            ~Release() { scene.release(scene.context, handle); }
        } release{scene, snapshot.handle};
        MmsSpan rows{};
        if (const auto status = scene.objects(scene.context, snapshot.handle, &rows)) return status;
        if (empty) return rows.count == 0 ? MMS_OK : Fail("expected no object after opening the empty PMM");
        if (rows.count != 2 || rows.stride != sizeof(MmsObjectV1) || !rows.data || rows.recordVersion != 1)
            return Fail("public scene did not expose exactly the PMX and the X attachment");
        for (uint64_t i = 0; i < rows.count; ++i) {
            const auto& row = static_cast<const MmsObjectV1*>(rows.data)[i];
            if (row.kind == MMS_OBJECT_ACCESSORY) objects.accessory = row.object;
            if (row.kind == MMS_OBJECT_MODEL) objects.model = row.object;
        }
        if (!objects.accessory.generation || !objects.model.generation)
            return Fail("missing public accessory or model identity");
        MmsSpan bones{};
        if (const auto status = scene.readChannel(scene.context, snapshot.handle, objects.model, MMS_CHANNEL_BONES, &bones))
            return status;
        if (!bones.data || bones.count != objects.bones.size() || bones.stride != sizeof(MmsBoneV1) || bones.recordVersion != 1)
            return Fail("PMX did not expose both parent bones in the BIND snapshot");
        for (size_t i = 0; i < objects.bones.size(); ++i) objects.bones[i] = static_cast<const MmsBoneV1*>(bones.data)[i].id;
        return MMS_OK;
    }
};

#ifndef MMS_ACCESSORY_DELETE_PROBE
struct ExpectedPose {
    double x, rx, scale, opacity;
    uint32_t visible, shadow;
    int bone;
};

bool Matches(const SceneObjects& objects, const MmsAccessoryMotionPoseV1& pose, ExpectedPose expected) {
    if (!HeaderValid<MmsAccessoryMotionPoseV1>(pose.h) || pose.reserved ||
        !Near(pose.position[0], expected.x) || !Near(pose.position[1], 2) || !Near(pose.position[2], 3) ||
        !Near(pose.rotation[0], expected.rx) || !Near(pose.rotation[1], .25) || !Near(pose.rotation[2], -.5) ||
        !Near(pose.scale, expected.scale) || !Near(pose.opacity, expected.opacity) ||
        pose.visible != expected.visible || pose.shadowEnabled != expected.shadow) return false;
    if (expected.bone == -1) return pose.parentKind == MMS_ACCESSORY_MOTION_PARENT_NONE &&
        Equal(pose.parentModel, MmsObjectRef{}) && Equal(pose.parentBone, MmsId{});
    return pose.parentKind == MMS_ACCESSORY_MOTION_PARENT_BONE && Equal(pose.parentModel, objects.model) &&
        Equal(pose.parentBone, objects.bones[expected.bone]);
}

MmsResult CheckSample(const Probe& p, MmsHandle source, const SceneObjects& objects, MmsTime time, ExpectedPose expected) {
    MmsAccessoryMotionPoseV1 pose{};
    if (const auto result = p.api.sampleAccessoryMotion(p.api.context, source, time, &pose)) return result;
    if (Matches(objects, pose, expected)) return MMS_OK;
    char message[320];
    std::snprintf(message, sizeof(message),
        "accessory sample %lld/%llu: x=%g rx=%g scale=%g opacity=%g visible=%u shadow=%u parent=%u/%llx",
        static_cast<long long>(time.numerator), static_cast<unsigned long long>(time.denominator),
        double(pose.position[0]), double(pose.rotation[0]), double(pose.scale), double(pose.opacity), pose.visible,
        pose.shadowEnabled, pose.parentKind, static_cast<unsigned long long>(pose.parentBone.lo));
    return p.Fail(message);
}
#endif

#if !defined(MMS_ACCESSORY_POSITIVE_PROBE) && !defined(MMS_ACCESSORY_TAIL_PROBE) && !defined(MMS_ACCESSORY_DELETE_PROBE)
MmsResult CheckFrozen(const Probe& p, MmsHandle source, const SceneObjects& objects, bool authored,
                      MmsAccessoryMotionSourceInfoV1& info) {
    constexpr std::array<int32_t, 5> frames{-8, -4, 0, 10, 11};
    constexpr std::array<uint32_t, 5> flags{MMS_MOTION_KEY_SELECTED, MMS_MOTION_KEY_SELECTED, 0, MMS_MOTION_KEY_SELECTED, 0};
    constexpr std::array<ExpectedPose, 5> expected{{
        {-24, -.75, 2, .25, 1, 0, 0}, {-8, -.25, 4, .5, 0, 1, -1}, {0, 0, 1, 1, 1, 0, -1},
        {10, .5, 3, .5, 0, 1, 1}, {11, 1, 5, .25, 1, 0, -1},
    }};
    if (const auto result = p.api.describeAccessoryMotion(p.api.context, source, &info)) return result;
    if (!HeaderValid<MmsAccessoryMotionSourceInfoV1>(info.h) || !Equal(info.object, objects.accessory) ||
        !info.captureId || !info.sceneGeneration || !info.retainedBytes || info.keyCount != frames.size() || info.flags)
        return p.Fail("accessory source info changed its identity, charge, or registered key count");
    std::array<MmsAccessoryMotionKeyV1, frames.size()> rows{};
    if (const auto status = p.api.readAccessoryMotionKeys(p.api.context, source, 0, uint32_t(rows.size()), rows.data()))
        return status;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (!HeaderValid<MmsAccessoryMotionKeyV1>(rows[i].h) || rows[i].frame != frames[i] || rows[i].flags != flags[i] ||
            !Matches(objects, rows[i].pose, expected[i])) {
            char message[224];
            std::snprintf(message, sizeof(message), "accessory registered row %zu: frame=%d flags=%u x=%g parent=%u/%llx",
                i, rows[i].frame, rows[i].flags, double(rows[i].pose.position[0]), rows[i].pose.parentKind,
                static_cast<unsigned long long>(rows[i].pose.parentBone.lo));
            return p.Fail(message);
        }
        if (const auto status = CheckSample(p, source, objects, {frames[i], 30}, expected[i])) return status;
    }
    MmsAccessoryMotionKeyV1 selected{};
    const auto read = p.api.readAccessoryMotionKeys;
    if (read(p.api.context, source, 3, 1, &selected) != MMS_OK || selected.frame != 10 ||
        !Matches(objects, selected.pose, expected[3])) return p.Fail("accessory paging changed a row");
    if (const auto status = CheckSample(p, source, objects, {-9, 30}, expected[0])) return status;
    if (const auto status = CheckSample(p, source, objects, {-6, 30}, {-16, -.5, 3, .375, 1, 0, 0})) return status;
    if (const auto status = CheckSample(p, source, objects, {-4 * Large - 1, 30 * Large}, {-8, -.25, 4, .5, 1, 0, 0}))
        return status;
    if (const auto status = CheckSample(p, source, objects, {-2, 30}, {-4, -.125, 2.5, .75, 0, 1, -1})) return status;
    if (const auto status = CheckSample(p, source, objects, {-1, 30 * Large}, {0, 0, 1, 1, 0, 1, -1})) return status;
    if (const auto status = CheckSample(p, source, objects, {12, 30}, expected.back())) return status;
    if (!authored) return CheckSample(p, source, objects, {5, 30}, {0, 0, 2, .75, 1, 0, -1});

    // The cut is closer than a double ULP, so distinct discrete state requires rational bracketing.
    if (const auto status = CheckSample(p, source, objects, {4 * Large - 1, 30 * Large}, {40, Pi / 2, 1.8, .8, 1, 0, -1}))
        return status;
    if (const auto status = CheckSample(p, source, objects, {4, 30}, {40, Pi / 2, 1.8, .8, 0, 1, 0})) return status;
    if (const auto status = CheckSample(p, source, objects, {9, 60}, {107.0 / 3.0, 11 * Pi / 24, 1.9, .775, 0, 1, 0}))
        return status;
    return CheckSample(p, source, objects, {7, 30}, {14, Pi / 4, 2.4, .65, 1, 0, 1});
}
#endif

#if !defined(MMS_ACCESSORY_RANGE_PROBE) && !defined(MMS_ACCESSORY_AUTHOR_PROBE) && !defined(MMS_ACCESSORY_POSITIVE_PROBE) && !defined(MMS_ACCESSORY_TAIL_PROBE) && !defined(MMS_ACCESSORY_DELETE_PROBE)
MmsResult CheckInitial(Probe& p) {
    if (p.projectOpens != 1) return MMS_E_NOT_READY;
    if (const auto status = p.ReadScene(p.first, false)) return status;
    Lease source{p.base};
    if (const auto status = p.Capture(p.first.accessory, source.handle)) return status;
    if (const auto status = p.api.retain(p.api.context, source.handle, &p.original.handle)) return status;
    if (const auto status = source.Close()) return status;
    if (const auto status = CheckFrozen(p, p.original.handle, p.first, true, p.originalInfo)) return status;
    p.Log("accessory motion 1.0 verified signed registration, hidden curves, rational cuts and BIND parents");

    MmsHandle canary = 77;
    if (p.Capture(p.first.accessory, canary, 1) != MMS_E_MEMORY || canary != 77 ||
        p.Capture(p.first.model, canary) != MMS_E_UNSUPPORTED || canary != 77 ||
        p.Capture({{UINT64_MAX, UINT64_MAX}, 1}, canary) != MMS_E_NOT_FOUND || canary != 77)
        return p.Fail("accessory source capture accepted an invalid identity or tiny budget, or touched its failure output");
    MmsAccessoryMotionPoseV1 pose{};
    pose.position[0] = 1234;
    const auto poseBefore = pose;
    MmsAccessoryMotionKeyV1 key{};
    key.frame = 1234;
    const auto keyBefore = key;
    if (p.api.sampleAccessoryMotion(p.api.context, p.original.handle, {1, 0}, &pose) != MMS_E_ARGUMENT ||
        std::memcmp(&pose, &poseBefore, sizeof(pose)) ||
        p.api.readAccessoryMotionKeys(p.api.context, p.original.handle, p.originalInfo.keyCount, 1, &key) != MMS_E_ARGUMENT ||
        std::memcmp(&key, &keyBefore, sizeof(key))) return p.Fail("accessory read failure touched its caller output");

    MmsResult worker = MMS_E_FAILED, capture = MMS_E_FAILED;
    MmsHandle rejected = 99;
    MmsAccessoryMotionSourceInfoV1 copied{};
    std::thread thread([&] {
        worker = CheckFrozen(p, p.original.handle, p.first, true, copied);
        capture = p.Capture(p.first.accessory, rejected);
    });
    thread.join();
    if (worker != MMS_OK || copied.captureId != p.originalInfo.captureId || capture != MMS_E_THREAD || rejected != 99)
        return p.Fail("accessory worker reads or UI-thread capture ownership failed");
    p.Log("accessory motion 1.0 verified worker reads, capture ownership, failure output and memory limit");
    return MMS_OK;
}

MmsResult CheckReplacement(Probe& p, unsigned stage) {
    if (p.projectOpens != stage) return MMS_E_NOT_READY;
    MmsHandle canary = 77;
    if (p.Capture(p.first.accessory, canary) != MMS_E_STALE || canary != 77)
        return p.Fail("prior accessory lifetime accepted as a live object");
    MmsAccessoryMotionSourceInfoV1 old{};
    if (const auto status = CheckFrozen(p, p.original.handle, p.first, true, old)) return status;
    if (old.captureId != p.originalInfo.captureId || old.sceneGeneration != p.originalInfo.sceneGeneration)
        return p.Fail("ordinary project replacement changed the retained source identity");
    SceneObjects live{};
    if (const auto status = p.ReadScene(live, stage == 4)) return status;
    if (stage == 4) {
        p.Log("accessory motion 1.0 verified an old snapshot after the live accessory and its parent were removed");
        return MMS_OK;
    }
    Lease source{p.base};
    if (const auto status = p.Capture(live.accessory, source.handle)) return status;
    MmsAccessoryMotionSourceInfoV1 fresh{};
    if (const auto status = CheckFrozen(p, source.handle, live, stage == 2, fresh)) return status;
    if (fresh.captureId == old.captureId || fresh.sceneGeneration == old.sceneGeneration ||
        live.accessory.generation == p.first.accessory.generation || live.model.generation == p.first.model.generation ||
        !Equal(live.accessory.id, p.first.accessory.id) || !Equal(live.model.id, p.first.model.id) ||
        !Equal(live.bones[0], p.first.bones[0]) || !Equal(live.bones[1], p.first.bones[1]))
        return p.Fail("reopened accessory or model had no new lifetime or lost its logical identity");
    if (stage == 2) p.Log("accessory motion 1.0 verified ordinary save and reopen with authored and registered keys");
    else p.Log("accessory motion 1.0 verified native sparse playback after slot reuse and immutable earlier authored capture");
    return MMS_OK;
}
#endif

#ifdef MMS_ACCESSORY_WORLD_PROBE
#include "accessory_world_checks.inc"
#elif defined(MMS_ACCESSORY_RANGE_PROBE)
#include "accessory_range_checks.inc"
#elif defined(MMS_ACCESSORY_AUTHOR_PROBE)
#include "accessory_author_checks.inc"
#elif defined(MMS_ACCESSORY_POSITIVE_PROBE)
#include "accessory_positive_checks.inc"
#elif defined(MMS_ACCESSORY_TAIL_PROBE)
#include "accessory_tail_checks.inc"
#elif defined(MMS_ACCESSORY_DELETE_PROBE)
#include "accessory_delete_checks.inc"

MmsResult DeliverReplacementDrop(HWND editor) {
    DWORD pid = 0;
    wchar_t windowClass[64]{};
    if (GetWindowThreadProcessId(editor, &pid) != GetCurrentThreadId() || pid != GetCurrentProcessId() ||
        !GetClassNameW(editor, windowClass, int(std::size(windowClass))) ||
        std::wcscmp(windowClass, L"Polygon Movie Maker") != 0)
        return MMS_E_ARGUMENT;
    wchar_t path[4096]{};
    const auto length = GetEnvironmentVariableW(L"MMS_TEST_ACCESSORY_DROP_PATH", path, DWORD(std::size(path)));
    if (!length || length >= std::size(path) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
        return MMS_E_NOT_FOUND;
    const auto block = GlobalAlloc(GHND, sizeof(DROPFILES) + (size_t(length) + 2) * sizeof(wchar_t));
    if (!block) return MMS_E_MEMORY;
    auto* payload = static_cast<DROPFILES*>(GlobalLock(block));
    if (!payload) { GlobalFree(block); return MMS_E_FAILED; }
    payload->pFiles = sizeof(DROPFILES);
    payload->fWide = TRUE;
    std::copy_n(path, length, reinterpret_cast<wchar_t*>(payload + 1));
    GlobalUnlock(block);
    // The editor consumes this shell block with DragFinish.
    SendMessageW(editor, WM_DROPFILES, reinterpret_cast<WPARAM>(block), 0);
    return MMS_OK;
}
#endif

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM stage, LPARAM arg) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(arg)->lpCreateParams));
#ifdef MMS_ACCESSORY_DELETE_PROBE
    if (message == DropReplacement) return DeliverReplacementDrop(reinterpret_cast<HWND>(stage));
#endif
    if (message != Inspect) return DefWindowProcW(window, message, stage, arg);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
#ifdef MMS_ACCESSORY_RANGE_PROBE
        return CheckRangeStage(p, unsigned(stage));
#elif defined(MMS_ACCESSORY_AUTHOR_PROBE)
        return CheckAuthorStage(p, unsigned(stage));
#elif defined(MMS_ACCESSORY_POSITIVE_PROBE)
        return CheckPositiveStage(p, unsigned(stage));
#elif defined(MMS_ACCESSORY_TAIL_PROBE)
        return CheckTailStage(p, unsigned(stage));
#elif defined(MMS_ACCESSORY_DELETE_PROBE)
        return CheckDeleteStage(p, unsigned(stage));
#else
        switch (stage) {
        case 1: {
            const auto status = CheckInitial(p);
#ifdef MMS_ACCESSORY_WORLD_PROBE
            if (status == MMS_OK) return CheckWorldInitial(p);
#endif
            return status;
        }
        case 2: case 3: case 4: {
            const auto status = CheckReplacement(p, unsigned(stage));
#ifdef MMS_ACCESSORY_WORLD_PROBE
            if (status == MMS_OK) return CheckWorldReplacement(p, unsigned(stage));
#endif
            return status;
        }
#ifdef MMS_ACCESSORY_WORLD_PROBE
        case 5: return CheckLiveWorld(p, {7, 30}, p.firstPositive);
        case 6: return CheckLiveWorld(p, {-6, 30}, p.firstNegative);
#endif
        default: return MMS_E_ARGUMENT;
        }
#endif
    } catch (...) { return p.Fail("accessory motion probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    static_assert(offsetof(MmsEvaluationApiV1, createAccessoryMotionSource) == 608);
    static_assert(sizeof(MmsEvaluationApiV1) == 848 && offsetof(MmsEvaluationApiV1, queryData) == 792);
    const auto query = [&](MmsString service, uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, service, 1, minor, bytes, out);
    };
    struct EvaluationTable { MmsEvaluationApiV1 api{}; uint64_t canary = 73; } evaluationTable;
    if (query(EvaluationService, 0, sizeof(evaluationTable.api), &evaluationTable.api) != MMS_OK || evaluationTable.canary != 73 ||
        !HeaderValid<MmsEvaluationApiV1>(evaluationTable.api.h) || !evaluationTable.api.getCapabilities ||
        !evaluationTable.api.retain || !evaluationTable.api.release || !evaluationTable.api.createAccessoryMotionSource ||
        !evaluationTable.api.describeAccessoryMotion || !evaluationTable.api.readAccessoryMotionKeys || !evaluationTable.api.sampleAccessoryMotion ||
        query(SceneService, 0, sizeof(p.scene), &p.scene) != MMS_OK ||
        !HeaderValid<MmsSceneApiV1>(p.scene.h) || !p.scene.acquire || !p.scene.objects ||
        !p.scene.readChannel || !p.scene.release)
        return p.Fail("accessory probe could not negotiate the complete unified 1.0 service tables");
    const auto rejectedEvaluation = [&](uint32_t minor, uint32_t bytes, MmsResult expected) {
        EvaluationTable unchanged;
        unchanged.api.h = {31, 7, 9};
        unsigned char original[sizeof(unchanged)];
        std::memcpy(original, &unchanged, sizeof(unchanged));
        return query(EvaluationService, minor, bytes, &unchanged.api) == expected && unchanged.canary == 73 &&
            std::memcmp(original, &unchanged, sizeof(unchanged)) == 0;
    };
    if (!rejectedEvaluation(0, 608, MMS_E_ARGUMENT) || !rejectedEvaluation(0, 640, MMS_E_ARGUMENT) ||
        !rejectedEvaluation(0, 768, MMS_E_ARGUMENT) ||
        !rejectedEvaluation(0, sizeof(MmsEvaluationApiV1) - 1, MMS_E_ARGUMENT))
        return p.Fail("accessory evaluation prefix query did not preserve its entire output");
    for (uint32_t minor = 1; minor <= 35; ++minor)
        if (!rejectedEvaluation(minor, sizeof(MmsEvaluationApiV1), MMS_E_VERSION))
            return p.Fail("accessory evaluation historical minor query did not preserve its entire output");
    p.api = evaluationTable.api;
    MmsEvaluationCapsV1 caps{};
    if (p.api.getCapabilities(p.api.context, &caps) != MMS_OK || !HeaderValid<MmsEvaluationCapsV1>(caps.h) ||
        !(caps.flags & MMS_EVALUATION_CAP_ACCESSORY_MOTION))
        return p.Fail("accessory motion capability is absent from the unified 1.0 table");
#ifdef MMS_ACCESSORY_WORLD_PROBE
    if (const auto status = QueryWorld(p); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_RANGE_PROBE)
    if (const auto status = QueryRange(p); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_AUTHOR_PROBE)
    if (const auto status = QueryAuthoring(p); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_POSITIVE_PROBE)
    if (const auto status = QueryPositiveAuthoring(p); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_TAIL_PROBE)
    if (const auto status = QueryTail(p); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_DELETE_PROBE)
    constexpr MmsString service{MMS_SCENE_EDIT_SERVICE, sizeof(MMS_SCENE_EDIT_SERVICE) - 1};
    struct Table { MmsSceneEditApiV1 api{}; uint64_t canary = 91; } table;
    if (query(service, 0, sizeof(table.api), &table.api) != MMS_OK || table.canary != 91 ||
        !HeaderValid<MmsSceneEditApiV1>(table.api.h) || !table.api.removeAccessory ||
        !table.api.importAccessory || !table.api.setAccessoryAttachment)
        return p.Fail("attachment scene edit service negotiation failed");
    const auto rejectedEdit = [&](unsigned minor, unsigned bytes, MmsResult expected) {
        Table unchanged;
        unchanged.api.h = {31, 7, 9};
        unsigned char original[sizeof(unchanged)];
        std::memcpy(original, &unchanged, sizeof(unchanged));
        return query(service, minor, bytes, &unchanged.api) == expected && unchanged.canary == 91 &&
            std::memcmp(original, &unchanged, sizeof(unchanged)) == 0;
    };
    if (!rejectedEdit(0, 48, MMS_E_ARGUMENT) ||
        !rejectedEdit(0, 56, MMS_E_ARGUMENT) || !rejectedEdit(0, 64, MMS_E_ARGUMENT) ||
        !rejectedEdit(0, sizeof(MmsSceneEditApiV1) - 1, MMS_E_ARGUMENT))
        return p.Fail("attachment scene edit prefix query did not preserve output");
    for (unsigned minor = 1; minor <= 4; ++minor)
        if (!rejectedEdit(minor, sizeof(MmsSceneEditApiV1), MMS_E_VERSION))
            return p.Fail("attachment scene edit nonzero minor query did not preserve output");
    p.sceneEdit = table.api;
    p.sceneImport = table.api;
#endif
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = p.module;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    if (!p.window) { UnregisterClassW(WindowClass, p.module); return MMS_E_FAILED; }
    p.Log("accessory motion discovered with the complete unified 1.0 table and capability bit");
    return MMS_OK;
}

void MMS_CALL Event(void* state, const MmsEventV1* event) {
    auto& p = *static_cast<Probe*>(state);
    if (event->kind == MMS_EVENT_PROJECT_OPENED) ++p.projectOpens;
#ifdef MMS_ACCESSORY_DELETE_PROBE
    if (event->kind == MMS_EVENT_OBJECT_REMOVED) {
        if (p.removedCount < p.removed.size()) p.removed[p.removedCount] = event->object;
        ++p.removedCount;
    }
#endif
}

MmsResult MMS_CALL Stop(void* state) {
    auto& p = *static_cast<Probe*>(state);
    if (p.window) {
        DestroyWindow(p.window);
        UnregisterClassW(WindowClass, p.module);
        p.window = nullptr;
    }
#ifdef MMS_ACCESSORY_WORLD_PROBE
    for (auto* lease : {&p.negative, &p.positive, &p.rig})
        if (const auto status = lease->Close(); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_RANGE_PROBE)
    if (const auto status = p.edited.Close(); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_AUTHOR_PROBE)
    if (const auto status = p.authoredNegative.Close(); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_POSITIVE_PROBE)
    if (const auto status = p.authoredPositive.Close(); status != MMS_OK) return status;
#elif defined(MMS_ACCESSORY_TAIL_PROBE)
    if (const auto status = p.authoredTail.Close(); status != MMS_OK) return status;
#endif
    const auto result = p.original.Close();
    if (result == MMS_OK) p.Log("accessory motion 1.0 retained source released on normal shutdown");
    return result;
}

void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
