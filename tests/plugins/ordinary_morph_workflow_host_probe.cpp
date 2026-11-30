#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mms/evaluation.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <new>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
constexpr wchar_t WindowClass[] = L"MMSOrdinaryMorphWorkflowProbe";
constexpr UINT Capture = WM_APP + 0x74, DropVsq = WM_APP + 0x75, InsertMorphKey = WM_APP + 0x76;
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }

struct Probe {
    const MmsHostV1* host = nullptr;
    MmsSceneApiV1 scene{};
    MmsEvaluationApiV1 motion{};
    HWND window = nullptr;
    HMODULE module = nullptr;
};

struct MotionLease {
    const MmsEvaluationApiV1& api;
    MmsHandle handle = 0;
    ~MotionLease() { if (handle) api.release(api.context, handle); }
};

MmsResult WriteKey(const Probe& probe, unsigned trackIndex, int frame) {
    const auto& api = probe.motion;
    MotionLease source{api};
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>()};
    if (auto result = api.createMorphMotionSource(api.context, &query, &source.handle)) return result;
    MmsMorphMotionTrackV1 track{};
    if (auto result = api.morphMotionTrackAt(api.context, source.handle, trackIndex, &track)) return result;
    const MmsMorphMotionKeyV1 key{Header<MmsMorphMotionKeyV1>(), frame, 0, .875f, 0};
    const MmsMorphMotionTrackEditV1 row{track.morph, {&key, 1, sizeof(key), 1}};
    const MmsMorphMotionReplaceV1 edit{Header<MmsMorphMotionReplaceV1>(), frame, frame, {&row, 1, sizeof(row), 1}};
    return api.replaceSignedMorphMotionRange(api.context, source.handle, &edit);
}

MmsResult ExportMotion(const Probe& probe, unsigned sequence) {
    const auto fail = [&](const char* message, MmsResult result = MMS_E_FAILED) {
        probe.host->log(probe.host->context, 1, {message, std::strlen(message)});
        return result;
    };
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_MORPHS};
    MmsSnapshotV1 snapshot{};
    if (auto result = probe.scene.acquire(probe.scene.context, &query, &snapshot)) return result;
    struct SceneLease {
        const MmsSceneApiV1& api;
        MmsHandle handle;
        ~SceneLease() { api.release(api.context, handle); }
    } sceneLease{probe.scene, snapshot.handle};
    MmsSpan objects{};
    if (auto result = probe.scene.objects(probe.scene.context, snapshot.handle, &objects)) return result;
    if (!objects.count) return MMS_E_NOT_READY;
    if (!objects.data || objects.count != 1 || objects.stride != sizeof(MmsObjectV1))
        return fail("ordinary morph probe: expected a single model in the scene snapshot");
    const auto& model = *static_cast<const MmsObjectV1*>(objects.data);
    if (model.kind != MMS_OBJECT_MODEL) return fail("ordinary morph probe: expected a model identity");
    MmsSpan names{};
    if (auto result = probe.scene.readChannel(probe.scene.context, snapshot.handle, model.object, MMS_CHANNEL_MORPHS, &names))
        return result;
    if (!names.count || names.count > 512 || names.stride != sizeof(MmsMorphV1) || !names.data) {
        char message[160]{};
        std::snprintf(message, sizeof(message), "ordinary morph probe: invalid BIND morph count=%llu stride=%u expected=%zu",
            static_cast<unsigned long long>(names.count), names.stride, sizeof(MmsMorphV1));
        return fail(message);
    }
    const auto* defs = static_cast<const MmsMorphV1*>(names.data);

    MotionLease motionLease{probe.motion};
    const MmsEvaluationSourceQueryV1 request{Header<MmsEvaluationSourceQueryV1>(), model.object, 0, 0, 0};
    void* ctx = probe.motion.context;
    if (auto result = probe.motion.createMorphMotionSource(ctx, &request, &motionLease.handle))
        return fail("ordinary morph probe: capture of the registered morphs failed", result);
    MmsMorphMotionInfoV1 info{};
    if (auto result = probe.motion.describeMorphMotion(ctx, motionLease.handle, &info)) return result;
    if (info.trackCount != names.count || info.keyCount > MMS_MOTION_MAX_KEYS_PER_READ)
        return fail("ordinary morph probe: track roster differs from BIND or exceeds the probe budget");
    std::vector<MmsMorphMotionKeyV1> keys(info.keyCount);
    if (auto result = probe.motion.readMorphMotionKeys(ctx, motionLease.handle, 0, info.keyCount, keys.data())) return result;
    std::vector<MmsMorphMotionTrackV1> tracks(info.trackCount);
    for (uint32_t i = 0; i < info.trackCount; ++i) {
        if (auto result = probe.motion.morphMotionTrackAt(ctx, motionLease.handle, i, &tracks[i])) return result;
        const auto& track = tracks[i];
        if (track.firstKey > info.keyCount || track.keyCount > info.keyCount - track.firstKey) return MMS_E_FAILED;
    }
    wchar_t filename[64]{};
    if (swprintf_s(filename, L"motion-%u.tsv", sequence) < 0) return MMS_E_FAILED;
    FILE* output = nullptr;
    if (_wfopen_s(&output, filename, L"wb") || !output) return MMS_E_FAILED;
    bool ok = std::fprintf(output, "frame\t%d\t%u\n", info.playheadFrame, info.flags) >= 0;
    for (uint32_t i = 0; i < info.trackCount && ok; ++i) {
        const auto& track = tracks[i];
        const auto* def = std::find_if(defs, defs + names.count, [&](const auto& row) { return Same(row.id, track.morph); });
        ok = def != defs + names.count && def->name.data && def->name.bytes <= 320 &&
            std::fprintf(output, "track\t%u\t%u\t%.*s\n", i, track.flags, int(def->name.bytes), def->name.data) >= 0;
        for (uint32_t j = 0; j < track.keyCount && ok; ++j) {
            const auto& key = keys[track.firstKey + j];
            ok = std::fprintf(output, "key\t%u\t%d\t%.9g\t%u\n", i, key.frame, double(key.weight), key.flags) >= 0;
        }
    }
    return std::fclose(output) == 0 && ok ? MMS_OK : MMS_E_FAILED;
}

MmsResult DeliverDrop() {
    HWND editor = nullptr;
    for (HWND candidate = nullptr; (candidate = FindWindowExW(nullptr, candidate, L"Polygon Movie Maker", nullptr));) {
        DWORD pid = 0;
        GetWindowThreadProcessId(candidate, &pid);
        if (pid == GetCurrentProcessId()) { editor = candidate; break; }
    }
    if (!editor) return MMS_E_NOT_READY;
    wchar_t path[4096]{};
    const auto count = GetFullPathNameW(L"lip-drop.VSQ", DWORD(std::size(path)), path, nullptr);
    if (!count || count >= std::size(path) || GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return MMS_E_NOT_FOUND;
    const auto block = GlobalAlloc(GHND, sizeof(DROPFILES) + (size_t(count) + 2) * sizeof(wchar_t));
    if (!block) return MMS_E_MEMORY;
    auto* payload = static_cast<DROPFILES*>(GlobalLock(block));
    if (!payload) { GlobalFree(block); return MMS_E_FAILED; }
    payload->pFiles = sizeof(DROPFILES);
    payload->fWide = TRUE;
    std::copy_n(path, count, reinterpret_cast<wchar_t*>(payload + 1));
    GlobalUnlock(block);
    SendMessageW(editor, WM_DROPFILES, reinterpret_cast<WPARAM>(block), 0);
    return MMS_OK;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM first, LPARAM second) {
    if (message == WM_NCCREATE) {
        const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(second);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
    }
    const auto* probe = reinterpret_cast<const Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (probe && message == Capture) {
        try { return ExportMotion(*probe, static_cast<unsigned>(first)); }
        catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
        catch (...) { return MMS_E_FAILED; }
    }
    if (probe && message == DropVsq) return DeliverDrop();
    if (probe && message == InsertMorphKey) return WriteKey(*probe, static_cast<unsigned>(first), static_cast<int>(second));
    return DefWindowProcW(window, message, first, second);
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** state) {
    auto* probe = new (std::nothrow) Probe;
    if (!probe) return MMS_E_MEMORY;
    probe->host = host;
    *state = probe;
    return MMS_OK;
}
MmsResult MMS_CALL Start(void* state) {
    auto& probe = *static_cast<Probe*>(state);
    const auto& host = *probe.host;
    constexpr MmsString scene{"mms.scene", 9}, evaluation{"mms.scene.evaluate", 18};
    if (auto status = host.queryService(host.context, scene, 1, 0, sizeof(probe.scene), &probe.scene)) return status;
    if (auto status = host.queryService(host.context, evaluation, 1, 0, sizeof(probe.motion), &probe.motion)) return status;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&WindowProc), &probe.module)) return MMS_E_FAILED;
    WNDCLASSW klass{};
    klass.lpfnWndProc = WindowProc;
    klass.hInstance = probe.module;
    klass.lpszClassName = WindowClass;
    if (!RegisterClassW(&klass)) return MMS_E_FAILED;
    probe.window = CreateWindowExW(0, WindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, probe.module, &probe);
    if (!probe.window) { UnregisterClassW(WindowClass, probe.module); return MMS_E_FAILED; }
    return MMS_OK;
}
MmsResult MMS_CALL Stop(void* state) {
    auto& probe = *static_cast<Probe*>(state);
    if (!probe.window) return MMS_OK;
    DestroyWindow(probe.window);
    UnregisterClassW(WindowClass, probe.module);
    probe.window = nullptr;
    return MMS_OK;
}
void MMS_CALL Event(void*, const MmsEventV1*) {}
void MMS_CALL Destroy(void* state) { delete static_cast<Probe*>(state); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
