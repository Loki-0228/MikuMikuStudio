// Build as two independent consumers. The native binary reads only mms.scene;
// the legacy binary reads only the Facade's public legacy exports.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <unordered_set>
#include <vector>

namespace {
constexpr wchar_t readMessage[] = L"MMS.NativeAttachment.Read.v1";
constexpr wchar_t probeClass[] = L"MMS.NativeAttachment.Probe";
constexpr wchar_t statusProperty[] = L"MMS.NativeAttachment.Status";
constexpr wchar_t parentProperty[] = L"MMS.NativeAttachment.Parent";
constexpr wchar_t boneProperty[] = L"MMS.NativeAttachment.Bone";
constexpr std::uint64_t objectLimit = 65536;

void ClearProperties(HWND window) noexcept {
    if (!window) return;
    RemovePropW(window, statusProperty);
    RemovePropW(window, parentProperty);
    RemovePropW(window, boneProperty);
}

bool Publish(HWND window, std::uint64_t parent, std::uint64_t bone) noexcept {
    if (!window || !IsWindow(window) || parent > (std::numeric_limits<ULONG_PTR>::max)() ||
        bone > (std::numeric_limits<ULONG_PTR>::max)()) return false;
    // Status is the final publication marker. Zero parent/bone properties
    // describe an observed unparented accessory only when Status is one.
    if (!SetPropW(window, parentProperty, reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(parent))) ||
        !SetPropW(window, boneProperty, reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(bone))) ||
        !SetPropW(window, statusProperty, reinterpret_cast<HANDLE>(ULONG_PTR(1)))) {
        ClearProperties(window);
        return false;
    }
    return true;
}

struct FlagGuard {
    bool& value;
    explicit FlagGuard(bool& flag) noexcept : value(flag) { value = true; }
    ~FlagGuard() { value = false; }
};
}

#if defined(MMS_FACADE_ATTACHMENT_NATIVE) && MMS_FACADE_ATTACHMENT_NATIVE

#include "../../sdk/mms/include/mms/scene.h"

namespace {
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> bool Valid(const T& value) noexcept {
    return value.h.size == sizeof(T) && value.h.major == 1 && value.h.minor == 0;
}
bool Empty(MmsId id) noexcept { return !id.lo && !id.hi; }
bool Same(MmsId a, MmsId b) noexcept { return a.lo == b.lo && a.hi == b.hi; }
struct IdHash {
    size_t operator()(MmsId id) const noexcept {
        return static_cast<size_t>(id.lo ^ (id.hi + UINT64_C(0x9e3779b97f4a7c15) + (id.lo << 6) + (id.lo >> 2)));
    }
};
struct IdEqual { bool operator()(MmsId a, MmsId b) const noexcept { return Same(a, b); } };
template<class Callback> MmsResult Boundary(Callback&& callback) noexcept {
    try { return callback(); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}

struct NativeProbe {
    MmsHostV1 host{};
    MmsSceneApiV1 scene{};
    const DWORD thread = GetCurrentThreadId();
    HMODULE module = nullptr;
    HWND window = nullptr;
    UINT message = 0;
    bool registered = false, started = false, closing = false, reading = false, starting = false;
};

LRESULT ReadAttachment(NativeProbe& probe, WPARAM ordinal) noexcept {
    ClearProperties(probe.window);
    if (GetCurrentThreadId() != probe.thread) return MMS_E_THREAD;
    if (probe.closing || !probe.started) return MMS_E_NOT_READY;
    if (probe.reading || probe.starting) return MMS_E_BUSY;
    if (ordinal > UINT32_MAX) return MMS_E_ARGUMENT;
    FlagGuard guard(probe.reading);
    return Boundary([&]() -> MmsResult {
        const auto& scene = probe.scene;
        if (!scene.describeLiveObjects || !scene.readLiveObjects || !scene.readAccessoryAttachment)
            return MMS_E_UNSUPPORTED;
        MmsSceneObjectListV1 list{Header<MmsSceneObjectListV1>()};
        if (const auto result = scene.describeLiveObjects(scene.context, &list)) return result;
        if (!Valid(list)) return MMS_E_VERSION;
        if (!list.revision) return MMS_E_FAILED;
        if (std::uint64_t(list.models) + list.accessories > objectLimit) return MMS_E_MEMORY;
        if (ordinal >= list.accessories) return MMS_E_ARGUMENT;
        MmsSceneLiveObjectV1 accessory{};
        if (const auto result = scene.readLiveObjects(scene.context, list.revision, MMS_OBJECT_ACCESSORY,
                static_cast<std::uint32_t>(ordinal), 1, &accessory)) return result;
        if (!Valid(accessory)) return MMS_E_VERSION;
        if (accessory.kind != MMS_OBJECT_ACCESSORY || accessory.boneCount ||
            Empty(accessory.object.id) || !accessory.object.generation) return MMS_E_FAILED;
        std::vector<MmsSceneLiveObjectV1> models(list.models);
        if (const auto result = scene.readLiveObjects(scene.context, list.revision, MMS_OBJECT_MODEL,
                0, list.models, models.data())) return result;
        std::unordered_set<MmsId, IdHash, IdEqual> identities;
        identities.insert(accessory.object.id);
        for (const auto& model : models) {
            if (!Valid(model)) return MMS_E_VERSION;
            if (model.kind != MMS_OBJECT_MODEL || Empty(model.object.id) || !model.object.generation ||
                !identities.insert(model.object.id).second) return MMS_E_CONFLICT;
        }
        MmsSceneAttachmentV1 attachment{Header<MmsSceneAttachmentV1>()};
        if (const auto result = scene.readAccessoryAttachment(scene.context, accessory.object, &attachment)) return result;
        if (!Valid(attachment)) return MMS_E_VERSION;
        if (attachment.reserved) return MMS_E_FAILED;
        std::uint64_t parent = 0, bone = 0;
        if (Empty(attachment.parentObject.id)) {
            if (attachment.parentObject.generation || !Empty(attachment.parentBone) ||
                attachment.parentBoneIndex != UINT32_MAX) return MMS_E_FAILED;
        } else {
            if (!attachment.parentObject.generation || Empty(attachment.parentBone) ||
                attachment.parentBoneIndex > static_cast<std::uint32_t>(INT32_MAX)) return MMS_E_FAILED;
            for (std::size_t index = 0; index < models.size(); ++index) {
                const auto& model = models[index];
                if (!Same(model.object.id, attachment.parentObject.id)) continue;
                if (model.object.generation != attachment.parentObject.generation) return MMS_E_STALE;
                if (attachment.parentBoneIndex >= model.boneCount) return MMS_E_FAILED;
                parent = index + 1;
                bone = std::uint64_t(attachment.parentBoneIndex) + 1;
                break;
            }
            if (!parent) return MMS_E_STALE;
        }
        if (probe.closing || !probe.started || !probe.window) return MMS_E_NOT_READY;
        return Publish(probe.window, parent, bone) ? MMS_OK : MMS_E_FAILED;
    });
}

LRESULT CALLBACK ProbeWindow(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    auto* probe = reinterpret_cast<NativeProbe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        probe = static_cast<NativeProbe*>(reinterpret_cast<const CREATESTRUCTW*>(lparam)->lpCreateParams);
        if (!probe) return FALSE;
        SetLastError(ERROR_SUCCESS);
        if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(probe)) && GetLastError()) return FALSE;
        probe->window = window;
    }
    if (probe && probe->message && message == probe->message) return ReadAttachment(*probe, wparam);
    if (message == WM_NCDESTROY) {
        ClearProperties(window);
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        if (probe && probe->window == window) probe->window = nullptr;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!host || !info || !out || host->h.size < sizeof(*host) || info->h.size < sizeof(*info))
            return MMS_E_ARGUMENT;
        if (!Valid(*host) || !Valid(*info)) return MMS_E_VERSION;
        if (!host->queryService) return MMS_E_ARGUMENT;
        auto* probe = new NativeProbe;
        probe->host = *host;
        *out = probe;
        return MMS_OK;
    });
}

MmsResult MMS_CALL Start(void* instance) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!instance) return MMS_E_ARGUMENT;
        auto& probe = *static_cast<NativeProbe*>(instance);
        if (GetCurrentThreadId() != probe.thread) return MMS_E_THREAD;
        if (probe.closing) return MMS_E_NOT_READY;
        if (probe.starting || probe.reading) return MMS_E_BUSY;
        if (probe.started) return MMS_OK;
        FlagGuard guard(probe.starting);
        MmsSceneApiV1 scene{};
        constexpr char service[] = "mms.scene";
        if (const auto result = probe.host.queryService(probe.host.context,
                {service, sizeof(service) - 1}, 1, 0, sizeof(scene), &scene)) return result;
        if (probe.closing) return MMS_E_NOT_READY;
        if (!Valid(scene)) return MMS_E_VERSION;
        if (!scene.describeLiveObjects || !scene.readLiveObjects || !scene.readAccessoryAttachment)
            return MMS_E_UNSUPPORTED;
        probe.message = RegisterWindowMessageW(readMessage);
        if (!probe.message || !GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&ProbeWindow), &probe.module)) return MMS_E_FAILED;
        WNDCLASSEXW type{};
        type.cbSize = sizeof(type); type.lpfnWndProc = ProbeWindow;
        type.hInstance = probe.module; type.lpszClassName = probeClass;
        if (!RegisterClassExW(&type))
            return GetLastError() == ERROR_CLASS_ALREADY_EXISTS ? MMS_E_CONFLICT : MMS_E_FAILED;
        probe.registered = true;
        const auto window = CreateWindowExW(0, probeClass, L"MMS Native Attachment Probe", 0,
            0, 0, 0, 0, HWND_MESSAGE, nullptr, probe.module, &probe);
        if (!window) return MMS_E_FAILED;
        probe.window = window; probe.scene = scene; probe.started = true;
        return MMS_OK;
    });
}

void MMS_CALL Event(void* instance, const MmsEventV1* event) noexcept {
    if (!instance || !event || !Valid(*event)) return;
    auto& probe = *static_cast<NativeProbe*>(instance);
    if (GetCurrentThreadId() == probe.thread && event->kind == MMS_EVENT_UI_CLOSING) {
        probe.closing = true;
        ClearProperties(probe.window);
    }
}

MmsResult MMS_CALL Stop(void* instance) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!instance) return MMS_E_ARGUMENT;
        auto& probe = *static_cast<NativeProbe*>(instance);
        if (GetCurrentThreadId() != probe.thread) return MMS_E_THREAD;
        if (probe.reading || probe.starting) return MMS_E_BUSY;
        probe.started = false; probe.closing = true; probe.scene = {};
        ClearProperties(probe.window);
        if (probe.window && !DestroyWindow(probe.window)) return MMS_E_BUSY;
        if (probe.registered && !UnregisterClassW(probeClass, probe.module) &&
            GetLastError() != ERROR_CLASS_DOES_NOT_EXIST) return MMS_E_BUSY;
        probe.registered = false;
        return MMS_OK;
    });
}

void MMS_CALL Destroy(void* instance) noexcept {
    if (instance && Stop(instance) == MMS_OK) delete static_cast<NativeProbe*>(instance);
}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    std::uint32_t major, std::uint32_t minor, std::uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}

#else

#include <mmsystem.h>
#define MMDPLUGIN_D3DX9_HOOK
#include MMS_MMD_REFERENCE_HEADER
// The reference header's import declarations are unused. All observations
// below resolve the already loaded Facade's public legacy exports dynamically.
#pragma comment(linker, "/NODEFAULTLIB:MMDPlugin")

namespace {
struct LegacyExports {
    std::uint32_t (__cdecl* accessoryId)(int) = nullptr;
    int (__cdecl* modelCount)() = nullptr;
    std::uint32_t (__cdecl* modelId)(int) = nullptr;
    int (__cdecl* boneCount)(int) = nullptr;
    BOOL (WINAPI* attachment)(std::uint64_t, std::uint64_t*, int*) = nullptr;
    bool Resolve() noexcept {
        const auto module = GetModuleHandleW(L"MMDFacade.dll");
        if (!module) return false;
        accessoryId = reinterpret_cast<decltype(accessoryId)>(GetProcAddress(module, "ExpGetAcsID"));
        modelCount = reinterpret_cast<decltype(modelCount)>(GetProcAddress(module, "ExpGetPmdNum"));
        modelId = reinterpret_cast<decltype(modelId)>(GetProcAddress(module, "ExpGetPmdID"));
        boneCount = reinterpret_cast<decltype(boneCount)>(GetProcAddress(module, "ExpGetPmdBoneNum"));
        attachment = reinterpret_cast<decltype(attachment)>(GetProcAddress(module, "GetAcsAttachedPmd"));
        return accessoryId && modelCount && modelId && boneCount && attachment;
    }
};

struct LegacyProbe final : MMDPluginDLL4 {
    const DWORD thread = GetCurrentThreadId();
    const UINT message = RegisterWindowMessageW(readMessage);
    HWND window = nullptr;
    bool closing = false, reading = false;

    ~LegacyProbe() override { stop(); }
    const char* getPluginTitle() const override { return "Native ABI accessory attachment comparison"; }
    void Clear() noexcept {
        if (window && GetWindowThreadProcessId(window, nullptr) == thread) ClearProperties(window);
        window = nullptr;
    }
    void stop() override { closing = true; Clear(); }

    void Read(WPARAM ordinal) {
        if (ordinal > static_cast<WPARAM>(INT_MAX)) return;
        LegacyExports api;
        if (!api.Resolve()) return;
        const auto accessory = api.accessoryId(static_cast<int>(ordinal));
        if (!accessory) return;
        std::uint64_t model = UINT64_MAX;
        int bone = -2;
        const auto bound = api.attachment(accessory, &model, &bone);
        if (closing || !window || api.accessoryId(static_cast<int>(ordinal)) != accessory) return;
        if (!model) {
            if (bound != FALSE || bone != -1) return;
            Publish(window, 0, 0);
            return;
        }
        if (!bound || bone < 0 || model > UINT32_MAX) return;
        const int count = api.modelCount();
        if (count < 0 || static_cast<std::uint64_t>(count) > objectLimit) return;
        std::unordered_set<std::uint32_t> ids;
        int parent = -1;
        for (int index = 0; index < count; ++index) {
            const auto id = api.modelId(index);
            if (!id || !ids.insert(id).second) return;
            if (id == model) parent = index;
        }
        if (parent < 0 || api.boneCount(parent) <= bone || closing || !window) return;
        Publish(window, std::uint64_t(parent) + 1, std::uint64_t(bone) + 1);
    }

    void WndProc(CWPSTRUCT* event) override {
        if (!event || GetCurrentThreadId() != thread) return;
        if (event->message == WM_NCDESTROY && event->hwnd == window) { Clear(); return; }
        if (!message || event->message != message) return;
        wchar_t className[64]{};
        if (GetWindowThreadProcessId(event->hwnd, nullptr) != thread ||
            !GetClassNameW(event->hwnd, className, 64) || lstrcmpW(className, L"Polygon Movie Maker") != 0) return;
        if (window != event->hwnd) { Clear(); window = event->hwnd; }
        ClearProperties(window);
        if (closing || reading) return;
        FlagGuard guard(reading);
        try { Read(event->wParam); }
        catch (...) { ClearProperties(window); }
    }
};
}

extern "C" __declspec(dllexport) int __cdecl version() { return 4; }
extern "C" __declspec(dllexport) MMDPluginDLL4* __cdecl create4(IDirect3DDevice9*) {
    try { return new LegacyProbe; } catch (...) { return nullptr; }
}
extern "C" __declspec(dllexport) void __cdecl destroy4(MMDPluginDLL4* instance) { delete instance; }

#endif
