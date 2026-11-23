#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/dx9_material.h>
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
constexpr wchar_t WindowClass[] = L"MMSCameraWorldProbe";
constexpr UINT Inspect = WM_APP + 0x64;
constexpr MmsString Service{"mms.scene.evaluate", 18};
constexpr MmsTime Zero{0, 1}, Half{1, 2}, One{1, 1}, Negative{-1, 3};
constexpr std::array<double, 3> CameraPosition{3, -4, -21}, CameraAngles{.25, -.5, .375};
constexpr double BoneRotation = .7071067811865475244;

struct Lease {
    explicit Lease(const MmsEvaluationApiV1_4& table) : api(table) {}
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() { Close(); }
    MmsResult Close() {
        if (!value) return MMS_OK;
        const auto result = api.release(api.context, value);
        if (result == MMS_OK) value = 0;
        return result;
    }
    const MmsEvaluationApiV1_4& api;
    MmsHandle value = 0;
};

struct Probe {
    explicit Probe(const MmsHostV1* value) : host(value), cameraHeld(scene), frameHeld(scene) {}
    const MmsHostV1* host;
    MmsEvaluationApiV1_4 scene{};
    MmsEvaluationApiV1_10 boneEdit{};
    MmsEvaluationApiV1_14 cameraEdit{};
    MmsEvaluationApiV1_15 cameraSample{};
    MmsEvaluationApiV1_16 authored{};
    MmsEvaluationApiV1_19 world{};
    MmsDx9MaterialApiV1 material{};
    MmsDx9SceneApiV1 presented{};
    Lease cameraHeld, frameHeld;
    MmsCameraTransformV1 retainedTransform{};
    MmsObjectRef parent{};
    MmsId bone{};
    uint32_t projectOpens = 0;
    D3DMATRIX renderedWorld{}, renderedView{};
    HWND timelineField = nullptr;
    bool renderedHalf = false;
    HMODULE module = nullptr;
    HWND window = nullptr;

    void* Context() const { return scene.context; }
    void Log(const char* message) const { host->log(host->context, 1, {message, std::strlen(message)}); }
    MmsResult Fail(const char* message) const { Log(message); return MMS_E_FAILED; }
    MmsResult Report(const char* operation, MmsResult status) const {
        if (status != MMS_OK) {
            char text[160];
            std::snprintf(text, sizeof(text), "camera world %s returned %d", operation, int(status));
            Log(text);
        }
        return status;
    }
    MmsResult Transform(const Lease& camera, const Lease& frame, MmsTime time, MmsCameraTransformV1& out) const {
        return world.sampleCameraTransform(Context(), camera.value, frame.value, time, &out);
    }
    MmsResult CaptureCamera(Lease& out) const {
        const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return authored.createCameraSamplingSource(Context(), &query, &out.value);
    }
    MmsResult CaptureScene(Lease& out) const {
        const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
        return scene.createSceneSource(Context(), &query, &out.value);
    }
    MmsResult Evaluate(const Lease& source, MmsTime time, Lease& out) const {
        const MmsEvaluationFrameQueryV1 request{Header<MmsEvaluationFrameQueryV1>(), source.value, time, 0, 0, 0, 0};
        return scene.evaluateFrame(Context(), &request, &out.value);
    }
};

bool Equal(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Near(double a, double b, double tolerance = 2e-5) { return std::abs(a - b) <= tolerance; }
using Point = std::array<double, 3>;

Point Apply(const Point& point, const double (&matrix)[16]) {
    Point out{};
    for (size_t column = 0; column < out.size(); ++column) {
        out[column] = matrix[12 + column];
        for (size_t row = 0; row < point.size(); ++row) out[column] += point[row] * matrix[row * 4 + column];
    }
    return out;
}

// Independent point oracle, using scalar axis rotations and the separately
// frozen public bone fields. No matrix is assembled or inverted on this side.
Point Expected(Point point, const MmsCameraMotionSampleV1& camera, const MmsEvaluationScenePoseV1* parent) {
    const Point pivot = parent ? Point{parent->jointPosition[0], parent->jointPosition[1], parent->jointPosition[2]}
                              : Point{camera.position[0], camera.position[1], camera.position[2]};
    for (size_t axis = 0; axis < point.size(); ++axis) point[axis] -= pivot[axis];
    if (parent) {
        const Point relative = point;
        for (size_t axis = 0; axis < point.size(); ++axis) {
            const auto* basis = parent->scaled + 4 * axis;
            point[axis] = relative[0] * basis[0] + relative[1] * basis[1] + relative[2] * basis[2];
        }
    }
    const auto pitch = camera.rotationRadians[0], yaw = camera.rotationRadians[1], roll = camera.rotationRadians[2];
    const Point y{std::cos(yaw) * point[0] + std::sin(yaw) * point[2], point[1],
                  std::cos(yaw) * point[2] - std::sin(yaw) * point[0]};
    const Point x{y[0], std::cos(pitch) * y[1] - std::sin(pitch) * y[2],
                  std::cos(pitch) * y[2] + std::sin(pitch) * y[1]};
    const Point z{std::cos(roll) * x[0] - std::sin(roll) * x[1],
                  std::cos(roll) * x[1] + std::sin(roll) * x[0], x[2]};
    return parent ? Point{z[0] - camera.position[0], z[1] - camera.position[1], z[2] - camera.position[2]}
                  : Point{z[0], z[1], z[2] - camera.distance};
}

bool Matches(const MmsCameraTransformV1& value, const MmsCameraMotionSampleV1& local,
             const MmsEvaluationScenePoseV1* parent) {
    if (value.h.size != sizeof(value) || value.h.major != 1 || value.h.minor ||
        std::memcmp(&value.local, &local, sizeof(local)) != 0) return false;
    for (const auto* matrix : {value.worldToView, value.viewToWorld}) {
        if (matrix[3] != 0 || matrix[7] != 0 || matrix[11] != 0 || matrix[15] != 1) return false;
    }
    for (const Point point : {Point{}, Point{1,0,0}, Point{0,1,0}, Point{0,0,1}, Point{8.75, -1.5, 24.25}}) {
        const auto expected = Expected(point, local, parent);
        const auto inView = Apply(point, value.worldToView);
        const auto inWorld = Apply(expected, value.viewToWorld);
        for (size_t axis = 0; axis < point.size(); ++axis)
            if (!Near(inView[axis], expected[axis]) || !Near(inWorld[axis], point[axis])) return false;
    }
    return true;
}

MmsResult SeedBone(Probe& p) {
    Lease source{p.scene};
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), {}, 0, 0, 0};
    MmsBoneMotionInfoV1 info{};
    MmsBoneMotionTrackV1 target{};
    MmsBoneMotionKeyV1 key{};
    auto* const context = p.Context();
    const auto& motion = p.boneEdit.base.base;
    if (const auto status = motion.createBoneMotionSource(context, &query, &source.value); status != MMS_OK)
        return status;
    if (motion.describeBoneMotion(context, source.value, &info) != MMS_OK || info.trackCount != 2 ||
        !(info.flags & MMS_MOTION_ACTIVE_MODEL) ||
        motion.boneMotionTrackAt(context, source.value, 1, &target) != MMS_OK || target.keyCount != 1 ||
        motion.readBoneMotionKeys(context, source.value, target.firstKey, 1, &key) != MMS_OK || key.frame)
        return p.Fail("camera world fixture expected the second root bone of the selected two-bone PMX");
    p.parent = info.object;
    p.bone = target.bone;
    key.frame = 15;
    key.position[0] = 4;
    key.position[1] = -2;
    key.position[2] = 6;
    key.rotation[1] = key.rotation[3] = BoneRotation;
    key.scale[0] = 2;
    key.scale[4] = 3;
    key.scale[8] = .5;
    const MmsBoneMotionTrackEditV1 row{target.bone, {&key, 1, sizeof(key), 1}};
    const MmsBoneMotionReplaceV1 write{Header<MmsBoneMotionReplaceV1>(), 15, 15, {&row, 1, sizeof(row), 1}};
    const auto status = p.boneEdit.replaceSignedBoneMotionRange(context, source.value, &write);
    if (status == MMS_OK) p.Log("camera world fixture registered a translated rotated nonuniformly scaled real PMX bone");
    return status;
}

MmsResult SeedCamera(Probe& p) {
    Lease existing{p.scene};
    auto* const context = p.Context();
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 0, 0, 0};
    if (const auto status = p.cameraEdit.base.createCameraMotionSource(context, &query, &existing.value); status != MMS_OK)
        return status;
    MmsCameraMotionInfoV1 info{};
    if (p.cameraEdit.base.describeCameraMotion(context, existing.value, &info) != MMS_OK ||
        !(info.flags & MMS_CAMERA_MOTION_ACTIVE_CAMERA) || !p.parent.generation) return MMS_E_NOT_READY;
    MmsCameraMotionKeyV1 zero{};
    bool found = false;
    for (uint32_t i = 0; i < info.keyCount; ++i) {
        if (p.cameraEdit.base.readCameraMotionKeys(context, existing.value, i, 1, &zero) != MMS_OK)
            return p.Fail("camera world fixture could not read the native registration");
        if (!zero.frame) { found = true; break; }
    }
    if (!found) return p.Fail("camera world fixture has no zero-frame registration");
    zero.flags &= MMS_MOTION_KEY_NATIVE_CONTROLS;
    std::copy(CameraPosition.begin(), CameraPosition.end(), zero.position);
    std::copy(CameraAngles.begin(), CameraAngles.end(), zero.rotation);
    zero.parentKind = MMS_CAMERA_MOTION_PARENT_BONE;
    zero.parentModel = p.parent;
    zero.parentBone = p.bone;
    zero.distance = -37;
    zero.fovDegrees = 47;
    zero.orthographic = 0;
    auto end = zero;
    end.frame = 30;
    end.orthographic = 1;
    end.parentKind = MMS_CAMERA_MOTION_PARENT_NONE;
    end.parentModel = {};
    end.parentBone = {};
    const MmsCameraMotionKeyV1 keys[]{zero, end};
    const MmsCameraMotionReplaceV1 write{Header<MmsCameraMotionReplaceV1>(), 0, 30, {keys, 2, sizeof(zero), 1}};
    const auto status = p.cameraEdit.replaceSignedCameraMotionRange(context, existing.value, &write);
    if (status == MMS_OK) p.Log("camera world fixture registered a bound camera and a later unbound orthographic cut");
    return status;
}

MmsResult CheckBound(Probe& p, const Lease& camera, const Lease& frame, MmsTime time, bool moved,
                     MmsCameraTransformV1& value) {
    MmsCameraMotionSampleV1 local{};
    auto* const context = p.Context();
    if (p.cameraSample.sampleCameraMotion(context, camera.value, time, &local) != MMS_OK ||
        local.parentKind != MMS_CAMERA_MOTION_PARENT_BONE || !Equal(local.parentModel.id, p.parent.id) ||
        !Equal(local.parentBone, p.bone) || !std::equal(CameraPosition.begin(), CameraPosition.end(), local.position) ||
        !std::equal(CameraAngles.begin(), CameraAngles.end(), local.rotationRadians) ||
        local.fovDegrees != 47 || local.orthographic) return p.Fail("camera world sampled unexpected local registration");
    MmsEvaluationScenePoseV1 pose{};
    if (p.scene.readBonePose(context, frame.value, 0, 1, &pose) != MMS_OK || !Equal(pose.bone, p.bone))
        return p.Fail("camera world failed to read the registered BIND bone from its independent frame");
    const Point joint = moved ? Point{5, -2, 6} : Point{1, 0, 0};
    for (size_t axis = 0; axis < joint.size(); ++axis)
        if (!Near(joint[axis], pose.jointPosition[axis])) return p.Fail("camera world got an unexpected PMX joint position");
    if (moved && (!Near(pose.scaled[5], 3) || !Near(pose.rigid[5], 1) || std::abs(pose.rigid[2]) < .99))
        return p.Fail("camera world independent PMX pose did not retain the seeded rotation and scale");
    if (const auto status = p.Transform(camera, frame, time, value); status != MMS_OK) return status;
    return Matches(value, local, &pose) ? MMS_OK : p.Fail("camera world bone composition diverged from the point oracle");
}

MmsResult CheckUnbound(Probe& p, const Lease& camera, MmsTime time, double x, uint32_t orthographic) {
    Lease noFrame{p.scene};
    MmsCameraMotionSampleV1 local{};
    MmsCameraTransformV1 value{};
    if (p.cameraSample.sampleCameraMotion(p.Context(), camera.value, time, &local) != MMS_OK ||
        local.parentKind != MMS_CAMERA_MOTION_PARENT_NONE || local.position[0] != x || local.orthographic != orthographic ||
        p.Transform(camera, noFrame, time, value) != MMS_OK || !Matches(value, local, nullptr))
        return p.Fail("camera world unbound signed camera did not match the sampled camera channels and matrix oracle");
    return MMS_OK;
}

MmsResult InspectInitial(Probe& p) {
    if (p.projectOpens != 1) return MMS_E_NOT_READY;
    Lease camera{p.scene};
    if (const auto result = p.CaptureCamera(camera); result != MMS_OK) return result;
    if (const auto result = CheckUnbound(p, camera, Negative, 100, 0); result != MMS_OK) return result;
    p.Log("camera world 1.19 verified an unbound negative authored sample without a scene frame");
    return MMS_OK;
}

MmsResult InspectSeeded(Probe& p) {
    if (p.cameraHeld.value || p.frameHeld.value) return MMS_E_FAILED;
    Lease source{p.scene}, atZero{p.scene}, noFrame{p.scene};
    if (auto result = p.CaptureCamera(p.cameraHeld); result != MMS_OK) return result;
    if (auto result = p.CaptureScene(source); result != MMS_OK) return result;
    if (auto result = p.Evaluate(source, Zero, atZero); result != MMS_OK) return result;
    if (auto result = p.Evaluate(source, Half, p.frameHeld); result != MMS_OK) return result;
    if (auto result = source.Close(); result != MMS_OK) return result;
    MmsCameraTransformV1 start{};
    if (auto result = CheckBound(p, p.cameraHeld, atZero, Zero, false, start); result != MMS_OK) return result;
    if (auto result = CheckBound(p, p.cameraHeld, p.frameHeld, Half, true, p.retainedTransform); result != MMS_OK) return result;
    if (std::equal(std::begin(start.worldToView), std::end(start.worldToView), p.retainedTransform.worldToView))
        return p.Fail("camera world transform did not follow the independently animated parent");
    if (auto result = CheckUnbound(p, p.cameraHeld, One, CameraPosition[0], 1); result != MMS_OK) return result;
    MmsCameraTransformV1 workerValue{};
    MmsResult workerResult = MMS_E_FAILED;
    std::thread worker([&] { workerResult = p.Transform(p.cameraHeld, p.frameHeld, {2, 4}, workerValue); });
    worker.join();
    if (workerResult != MMS_OK || std::memcmp(&workerValue, &p.retainedTransform, sizeof(workerValue)) != 0)
        return p.Fail("camera world worker did not accept the equivalent exact rational time");
    auto canary = p.retainedTransform;
    if (p.Transform(p.cameraHeld, noFrame, Half, canary) != MMS_E_NOT_READY ||
        p.Transform(p.cameraHeld, p.frameHeld, Zero, canary) != MMS_E_ARGUMENT ||
        p.Transform(p.cameraHeld, p.frameHeld, {1, 0}, canary) != MMS_E_ARGUMENT ||
        std::memcmp(&p.retainedTransform, &canary, sizeof(canary)) != 0)
        return p.Fail("camera world error path changed output or accepted a mismatched frame time");
    p.Log("camera world 1.19 verified real translated rotated scaled bone composition, inverse, exact time and worker reads");
    return MMS_OK;
}

MmsResult InspectReload(Probe& p) {
    if (p.projectOpens != 2) return MMS_E_NOT_READY;
    Lease source{p.scene}, camera{p.scene}, frame{p.scene};
    if (auto result = p.CaptureCamera(camera); result != MMS_OK) return result;
    if (auto result = p.CaptureScene(source); result != MMS_OK) return result;
    if (auto result = p.Evaluate(source, Half, frame); result != MMS_OK) return result;
    MmsCameraTransformV1 old{}, fresh{};
    if (p.Transform(p.cameraHeld, p.frameHeld, Half, old) != MMS_OK ||
        std::memcmp(&old, &p.retainedTransform, sizeof(old)) != 0 ||
        p.Transform(camera, frame, Half, fresh) != MMS_OK || old.local.parentKind != MMS_CAMERA_MOTION_PARENT_BONE ||
        fresh.local.parentKind != MMS_CAMERA_MOTION_PARENT_BONE ||
        !Equal(fresh.local.parentModel.id, old.local.parentModel.id) ||
        !Equal(fresh.local.parentBone, old.local.parentBone) ||
        fresh.local.parentModel.generation == old.local.parentModel.generation)
        return p.Fail("camera world PMM reopen altered the old immutable sample or failed to advance the parent lifetime");
    for (size_t i = 0; i < 16; ++i)
        if (!Near(fresh.worldToView[i], old.worldToView[i]) || !Near(fresh.viewToWorld[i], old.viewToWorld[i]))
            return p.Fail("camera world reopened PMM mapping disagrees with its pre-save transform");
    auto canary = fresh;
    if (p.Transform(camera, p.frameHeld, Half, canary) != MMS_E_STALE ||
        p.Transform(p.cameraHeld, frame, Half, canary) != MMS_E_STALE ||
        std::memcmp(&fresh, &canary, sizeof(canary)) != 0)
        return p.Fail("camera world mixed captures should be stale and preserve caller storage");
    p.Log("camera world 1.19 verified ordinary PMM reopen, preserved retained pair and rejected mixed generations");
    return MMS_OK;
}

MmsResult InspectPresented(Probe& p) {
    if (!p.renderedHalf) return MMS_E_NOT_READY;
    for (size_t row = 0; row < 4; ++row) {
        for (size_t column = 0; column < 4; ++column) {
            double device = 0;
            for (size_t index = 0; index < 4; ++index)
                device += double(p.renderedWorld.m[row][index]) * p.renderedView.m[index][column];
            const auto expected = p.retainedTransform.worldToView[row * 4 + column];
            if (!Near(device, expected, 2e-4)) {
                char message[160];
                std::snprintf(message, sizeof(message), "camera world DX9 world times view [%zu,%zu]=%.9g, expected %.9g",
                    row, column, device, expected);
                return p.Fail(message);
            }
        }
    }
    p.Log("camera world 1.19 matches the ordinary DX9 world times view at the bound key");
    return MMS_OK;
}

MmsResult MMS_CALL RecordDx9Material(void*, const MmsDx9MaterialDrawV1*) { return MMS_E_UNSUPPORTED; }
MmsResult MMS_CALL RecordDx9Scene(void* state, const MmsDx9SceneFrameV1* frame, uint32_t phase) {
    auto& p = *static_cast<Probe*>(state);
    wchar_t text[16]{};
    // The render callback's frameSeconds is the playback clock, which stays
    // at its prior time after an ordinary manual timeline seek.
    if (phase == MMS_DX9_SCENE_BEGIN && frame && frame->device && p.timelineField &&
        GetWindowTextW(p.timelineField, text, 16) == 2 && std::wcscmp(text, L"15") == 0) {
        p.renderedHalf = SUCCEEDED(frame->device->GetTransform(D3DTS_WORLD, &p.renderedWorld)) &&
            SUCCEEDED(frame->device->GetTransform(D3DTS_VIEW, &p.renderedView));
    }
    return MMS_E_UNSUPPORTED;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM action, LPARAM data) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, action, data);
    auto& p = *reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    try {
        switch (action) {
        case 1: return InspectInitial(p);
        case 2: return p.Report("seed bone", SeedBone(p));
        case 3: return p.Report("seed camera", SeedCamera(p));
        case 4: return p.Report("verify independent pose", InspectSeeded(p));
        case 5: return InspectReload(p);
        case 6: return InspectPresented(p);
        case 7:
            p.timelineField = reinterpret_cast<HWND>(data);
            p.renderedHalf = false;
            return IsWindow(p.timelineField) ? MMS_OK : MMS_E_ARGUMENT;
        default: return MMS_E_ARGUMENT;
        }
    } catch (...) { return p.Fail("camera world probe threw an exception"); }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe(host);
    return *out ? MMS_OK : MMS_E_MEMORY;
}

MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    static_assert(offsetof(MmsEvaluationApiV1_19, sampleCameraTransform) == sizeof(MmsEvaluationApiV1_18));
    static_assert(sizeof(MmsEvaluationApiV1_19) == 520);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Previous { MmsEvaluationApiV1_18 api{}; uint64_t canary = 73; } previous;
    if (query(18, sizeof(previous), &previous) != MMS_OK || previous.canary != 73 ||
        !previous.api.replacePositiveCameraMotionCurves ||
        query(19, sizeof(previous.api), &previous) != MMS_E_ARGUMENT || previous.canary != 73 ||
        query(4, sizeof(p.scene), &p.scene) != MMS_OK || query(10, sizeof(p.boneEdit), &p.boneEdit) != MMS_OK ||
        query(14, sizeof(p.cameraEdit), &p.cameraEdit) != MMS_OK || query(15, sizeof(p.cameraSample), &p.cameraSample) != MMS_OK ||
        query(16, sizeof(p.authored), &p.authored) != MMS_OK || query(19, sizeof(p.world), &p.world) != MMS_OK ||
        !p.world.sampleCameraTransform) return p.Fail("camera world probe could not negotiate required service versions");
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = p.module;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    p.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
    if (!p.window) { UnregisterClassW(WindowClass, p.module); return MMS_E_FAILED; }
    if (GetEnvironmentVariableW(L"MMS_PROBE_CAMERA_WORLD_DX9", nullptr, 0)) {
        const auto render = [&](MmsString name, uint32_t bytes, void* out) {
            return p.host->queryService(p.host->context, name, 1, 0, bytes, out);
        };
        if (render({MMS_DX9_MATERIAL_SERVICE, sizeof(MMS_DX9_MATERIAL_SERVICE) - 1}, sizeof(p.material), &p.material) != MMS_OK ||
            render({MMS_DX9_SCENE_SERVICE, sizeof(MMS_DX9_SCENE_SERVICE) - 1}, sizeof(p.presented), &p.presented) != MMS_OK ||
            p.material.setRecorder(p.material.context, RecordDx9Material, &p) != MMS_OK ||
            p.presented.setRecorder(p.presented.context, RecordDx9Scene, &p) != MMS_OK) {
            DestroyWindow(p.window);
            UnregisterClassW(WindowClass, p.module);
            p.window = nullptr;
            return p.Fail("camera world probe could not register the DX9 transform observer");
        }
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
    const auto camera = p.cameraHeld.Close(), frame = p.frameHeld.Close();
    if (camera == MMS_OK && frame == MMS_OK) p.Log("camera world retained pair released on normal stop");
    return camera == MMS_OK ? frame : camera;
}

void MMS_CALL Event(void* state, const MmsEventV1* event) {
    if (event->kind != MMS_EVENT_PROJECT_OPENED) return;
    auto& p = *static_cast<Probe*>(state);
    ++p.projectOpens;
    p.Log("camera world project opened");
}
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
