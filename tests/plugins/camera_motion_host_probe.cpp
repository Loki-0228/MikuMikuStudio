#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/cpp/evaluation.hpp>
#include <cstdio>
#include <cstring>
#include <new>
#include <thread>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
using mms::sdk::EvaluationCameraMotionServices;
using mms::sdk::EvaluationCameraMotionSource;
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
constexpr wchar_t WindowClass[] = L"MMSCameraMotionProbe";
constexpr UINT Inspect = WM_APP + 0x61;
constexpr MmsString Service{"mms.scene.evaluate", 18};

struct Probe {
    const MmsHostV1* host;
    EvaluationCameraMotionServices camera;
    MmsEvaluationApiV1 abi{};
    MmsSceneApiV1 scene{};
    EvaluationCameraMotionSource retained;
    MmsCameraMotionInfoV1 original{};
    std::vector<MmsCameraMotionKeyV1> originalKeys;
    HMODULE module = nullptr;
    HWND window = nullptr;
    void Log(const char* message) const { host->log(host->context, 1, {message, std::strlen(message)}); }
};

bool Matches(const MmsCameraMotionKeyV1& row, MmsId bone) {
    return row.parentBone.lo == bone.lo && row.parentBone.hi == bone.hi;
}
bool MatchesBind(Probe& p, const MmsCameraMotionKeyV1& row) {
    MmsSceneQueryV1 request{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_BONES};
    MmsSnapshotV1 snapshot{};
    if (p.scene.acquire(p.scene.context, &request, &snapshot) != MMS_OK) return false;
    MmsSpan bones{};
    const auto result = p.scene.readChannel(p.scene.context, snapshot.handle, row.parentModel, MMS_CHANNEL_BONES, &bones);
    const auto* records = static_cast<const MmsBoneV1*>(bones.data);
    const bool matches = result == MMS_OK && bones.stride == sizeof(MmsBoneV1) && bones.count && Matches(row, records[0].id);
    p.scene.release(p.scene.context, snapshot.handle);
    return matches;
}

MmsResult InspectCamera(Probe& p, WPARAM stage) {
    EvaluationCameraMotionSource source;
    if (const auto result = p.camera.Capture(source); result != MMS_OK) return result;
    MmsCameraMotionInfoV1 info{};
    std::vector<MmsCameraMotionKeyV1> keys;
    if (source.Describe(info) != MMS_OK || source.ReadKeys(0, info.keyCount, keys) != MMS_OK || keys.empty())
        return MMS_E_FAILED;
    const auto& abi = p.abi;
    switch (stage) {
    case 1: {
        if (keys.size() != 4 || info.playheadFrame != -5 || !(info.flags & MMS_CAMERA_MOTION_ACTIVE_CAMERA) ||
            keys[0].frame != -7 || keys[0].flags != MMS_MOTION_KEY_SELECTED || keys[0].position[1] != 10 ||
            keys[0].distance != -45 || keys[0].fovDegrees != 30 || keys[0].parentKind != MMS_CAMERA_MOTION_PARENT_NONE ||
            keys[1].frame != 0 || keys[2].frame != 15 || keys[3].frame != 31 ||
            keys[2].flags != (MMS_MOTION_KEY_SELECTED | MMS_MOTION_KEY_NATIVE_CONTROLS) ||
            keys[2].position[0] != 7.25 || keys[2].distance != -67 || keys[2].fovDegrees != 53 ||
            keys[2].interpolation[0][0] != 12 || (keys[3].flags & MMS_MOTION_KEY_SELECTED)) return MMS_E_FAILED;
        for (const auto& point : keys[0].interpolation) for (const auto n : point) if (n) return MMS_E_FAILED;
        MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>(), 1};
        MmsHandle rejected = 41;
        if (abi.createCameraMotionSource(abi.context, &query, &rejected) != MMS_E_MEMORY || rejected != 41)
            return MMS_E_FAILED;
        query.maxRetainedBytes = 0;
        query.flags = 1;
        if (abi.createCameraMotionSource(abi.context, &query, &rejected) != MMS_E_ARGUMENT || rejected != 41)
            return MMS_E_FAILED;
        query.flags = 0;
        MmsCameraMotionKeyV1 canary{};
        canary.frame = 765;
        if (abi.readCameraMotionKeys(abi.context, source.handle(), 3, 2, &canary) != MMS_E_ARGUMENT || canary.frame != 765 ||
            abi.readCameraMotionKeys(abi.context, source.handle(), 4, 0, nullptr) != MMS_OK) return MMS_E_FAILED;
        MmsEvaluationSourceInfoV1 wrong{};
        if (abi.describeSource(abi.context, source.handle(), &wrong) != MMS_E_UNSUPPORTED) return MMS_E_FAILED;
        bool passed = false;
        std::thread worker([&] {
            EvaluationCameraMotionSource workerSource;
            MmsCameraMotionInfoV1 workerInfo{};
            std::vector<MmsCameraMotionKeyV1> subset;
            passed = p.camera.Capture(workerSource) == MMS_E_THREAD && !workerSource &&
                source.Retain(workerSource) == MMS_OK && workerSource.handle() != source.handle() &&
                workerSource.Describe(workerInfo) == MMS_OK && workerInfo.captureId == info.captureId &&
                workerSource.ReadKeys(2, 1, subset) == MMS_OK && subset[0].interpolation[0][0] == 12 &&
                workerSource.Release() == MMS_OK;
        });
        worker.join();
        if (!passed || source.Retain(p.retained) != MMS_OK) return MMS_E_FAILED;
        p.original = info;
        p.originalKeys = std::move(keys);
        p.Log("camera motion verified signed keys, native controls, selection, thread and lease");
        return MMS_OK;
    }
    case 2: {
        if (info.sceneGeneration == p.original.sceneGeneration || info.captureId == p.original.captureId ||
            keys.size() < 3 || keys[0].frame != -9 || keys[1].frame != -4 || keys[2].frame != 0 ||
            keys[0].parentKind != MMS_CAMERA_MOTION_PARENT_BONE || !MatchesBind(p, keys[0]) ||
            keys[1].parentKind != MMS_CAMERA_MOTION_PARENT_UNRESOLVED || keys[1].parentModel.generation ||
            keys[0].position[0] != 8.5 || keys[0].rotation[0] != 0.25) return MMS_E_FAILED;
        MmsCameraMotionInfoV1 past{};
        std::vector<MmsCameraMotionKeyV1> pastKeys;
        if (p.retained.Describe(past) != MMS_OK || past.captureId != p.original.captureId ||
            past.playheadFrame != p.original.playheadFrame || past.sceneGeneration != p.original.sceneGeneration ||
            p.retained.ReadKeys(0, past.keyCount, pastKeys) != MMS_OK || pastKeys.size() != p.originalKeys.size() ||
            std::memcmp(pastKeys.data(), p.originalKeys.data(), pastKeys.size() * sizeof(pastKeys[0]))) return MMS_E_FAILED;
        p.Log("camera motion verified BIND parent, unresolved parent and retained source after reload");
        return MMS_OK;
    }
    default: return MMS_E_ARGUMENT;
    }
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM action, LPARAM data) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA,
        reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams));
    if (message != Inspect) return DefWindowProcW(window, message, action, data);
    try { return InspectCamera(*reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA)), action); }
    catch (...) { return MMS_E_FAILED; }
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    *out = new (std::nothrow) Probe{host};
    return *out ? MMS_OK : MMS_E_MEMORY;
}
MmsResult MMS_CALL Start(void* state) {
    auto& p = *static_cast<Probe*>(state);
    static_assert(sizeof(MmsEvaluationApiV1) == 848 && offsetof(MmsEvaluationApiV1, createCameraMotionSource) == 448);
    static_assert(sizeof(MmsCameraMotionInfoV1) == 56 && sizeof(MmsCameraMotionKeyV1) == 152);
    const auto query = [&](uint32_t minor, uint32_t bytes, void* out) {
        return p.host->queryService(p.host->context, Service, 1, minor, bytes, out);
    };
    struct Guarded { MmsEvaluationApiV1 api{}; uint64_t canary = 87; } table;
    table.api.h = {31, 7, 9};
    unsigned char initial[sizeof(table)];
    std::memcpy(initial, &table, sizeof(table));
    if (query(1, sizeof(table.api), &table.api) != MMS_E_VERSION ||
        std::memcmp(initial, &table, sizeof(table)) ||
        query(0, sizeof(table.api) - 1, &table.api) != MMS_E_ARGUMENT ||
        std::memcmp(initial, &table, sizeof(table)) ||
        query(0, sizeof(table.api), &table.api) != MMS_OK || table.canary != 87 ||
        table.api.h.size != sizeof(table.api) || table.api.h.major != 1 || table.api.h.minor ||
        EvaluationCameraMotionServices::Query(*p.host, p.camera) != MMS_OK ||
        p.host->queryService(p.host->context, {"mms.scene", 9}, 1, 0, sizeof(p.scene), &p.scene) != MMS_OK)
        return MMS_E_FAILED;
    p.abi = table.api;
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
    const auto released = p.retained.Release();
    if (released == MMS_OK) p.Log("camera motion retained source released on stop");
    return released;
}
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
void MMS_CALL Event(void*, const MmsEventV1*) {}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
