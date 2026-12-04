// Compile separately as a native service consumer and as a reference-header
// legacy plugin. Neither binary contains the other plugin factory.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include "../../sdk/mms/include/mms/scene.h"
#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

namespace {
constexpr wchar_t readMessage[] = L"MMS.NativeFlags.Read.v1";
constexpr wchar_t probeClass[] = L"MMS.NativeFlags.Probe";
constexpr wchar_t legacyValue[] = L"MMS.NativeFlags.LegacyValue";
constexpr std::uint64_t allFlags = (UINT64_C(1) << 11) - 1;

template<class T> bool Valid(const T* value) noexcept {
    return value && value->h.size >= sizeof(*value) && value->h.major == 1 && value->h.minor == 0;
}
template<class Callback> MmsResult Boundary(Callback&& callback) noexcept {
    try { return callback(); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}
}

#if defined(MMS_FACADE_FLAGS_NATIVE) && MMS_FACADE_FLAGS_NATIVE

namespace {
struct NativeProbe {
    MmsHostV1 host{};
    MmsSceneApiV1 scene{};
    DWORD thread = GetCurrentThreadId();
    HMODULE module = nullptr;
    HWND window = nullptr;
    UINT message = 0;
    bool registered = false, started = false, closing = false, reading = false;
};

LRESULT ReadFlags(NativeProbe& probe) noexcept {
    if (GetCurrentThreadId() != probe.thread) return MMS_E_THREAD;
    if (probe.closing || !probe.started || !probe.scene.readEditorFlags) return MMS_E_NOT_READY;
    if (probe.reading) return MMS_E_BUSY;
    probe.reading = true;
    struct Guard { bool& reading; ~Guard() { reading = false; } } guard{probe.reading};
    return Boundary([&]() -> MmsResult {
        MmsSceneEditorFlagsV1 flags{{sizeof(flags), 1, 0}, 0, 0};
        const auto result = probe.scene.readEditorFlags(probe.scene.context, &flags);
        if (result != MMS_OK) return result < 0 ? result : MMS_E_FAILED;
        if (probe.closing) return MMS_E_NOT_READY;
        if (!Valid(&flags)) return MMS_E_VERSION;
        if ((flags.known & allFlags) != allFlags) return MMS_E_UNSUPPORTED;
        return static_cast<MmsResult>((flags.enabled & allFlags) + 1);
    });
}

LRESULT CALLBACK ProbeWindow(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
    auto* probe = reinterpret_cast<NativeProbe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        probe = static_cast<NativeProbe*>(create->lpCreateParams);
        if (!probe) return FALSE;
        SetLastError(ERROR_SUCCESS);
        if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(probe)) && GetLastError())
            return FALSE;
        probe->window = window;
    }
    if (probe && probe->message && message == probe->message) return ReadFlags(*probe);
    if (message == WM_NCDESTROY) {
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        if (probe && probe->window == window) probe->window = nullptr;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!host || !info || !out || host->h.size < sizeof(*host) || info->h.size < sizeof(*info))
            return MMS_E_ARGUMENT;
        if (!Valid(host) || !Valid(info)) return MMS_E_VERSION;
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
        if (probe.started) return MMS_OK;
        constexpr char service[] = "mms.scene";
        MmsSceneApiV1 scene{};
        const auto result = probe.host.queryService(probe.host.context,
            {service, sizeof(service) - 1}, 1, 0, sizeof(scene), &scene);
        if (result != MMS_OK) return result;
        if (!Valid(&scene)) return MMS_E_VERSION;
        if (!scene.readEditorFlags) return MMS_E_UNSUPPORTED;
        probe.message = RegisterWindowMessageW(readMessage);
        if (!probe.message || !GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&ProbeWindow), &probe.module)) return MMS_E_FAILED;
        WNDCLASSEXW type{};
        type.cbSize = sizeof(type);
        type.lpfnWndProc = ProbeWindow;
        type.hInstance = probe.module;
        type.lpszClassName = probeClass;
        if (!RegisterClassExW(&type))
            return GetLastError() == ERROR_CLASS_ALREADY_EXISTS ? MMS_E_CONFLICT : MMS_E_FAILED;
        probe.registered = true;
        const auto window = CreateWindowExW(0, probeClass, L"MMS Native Flags Probe", 0,
            0, 0, 0, 0, HWND_MESSAGE, nullptr, probe.module, &probe);
        if (!window) return MMS_E_FAILED;
        probe.window = window;
        probe.scene = scene;
        probe.started = true;
        return MMS_OK;
    });
}

void MMS_CALL Event(void* instance, const MmsEventV1* event) noexcept {
    if (!instance || !Valid(event)) return;
    auto& probe = *static_cast<NativeProbe*>(instance);
    if (GetCurrentThreadId() == probe.thread && event->kind == MMS_EVENT_UI_CLOSING) probe.closing = true;
}

MmsResult MMS_CALL Stop(void* instance) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!instance) return MMS_E_ARGUMENT;
        auto& probe = *static_cast<NativeProbe*>(instance);
        if (GetCurrentThreadId() != probe.thread) return MMS_E_THREAD;
        if (probe.reading) return MMS_E_BUSY;
        probe.started = false;
        probe.closing = true;
        probe.scene = {};
        if (probe.window && !DestroyWindow(probe.window)) return MMS_E_BUSY;
        if (probe.registered && !UnregisterClassW(probeClass, probe.module)) {
            if (GetLastError() != ERROR_CLASS_DOES_NOT_EXIST) return MMS_E_BUSY;
        }
        probe.registered = false;
        return MMS_OK;
    });
}

void MMS_CALL Destroy(void* instance) noexcept {
    if (!instance) return;
    if (Stop(instance) == MMS_OK) delete static_cast<NativeProbe*>(instance);
}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    std::uint32_t major, std::uint32_t minor, std::uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}

#else

#include <mmsystem.h>
#define MMDPLUGIN_D3DX9_HOOK
#include MMS_MMD_REFERENCE_HEADER
// The reference's unused import declarations request this library. This probe
// uses only its inline fixed-RVA getter, so it needs no MMDPlugin import at all.
#pragma comment(linker, "/NODEFAULTLIB:MMDPlugin")

static_assert(offsetof(mmp::MMDMainData, ground_shadow_enabled) == 0x13E8);
static_assert(offsetof(mmp::MMDMainData, character_transparency) == 0x9FA72);
static_assert(offsetof(mmp::MMDMainData, camera_light_tracking) == 0x9FCA0);
static_assert(offsetof(mmp::MMDMainData, play_from_current_frame) == 0x9FCA1);
static_assert(offsetof(mmp::MMDMainData, ground_shadow_transparency) == 0x9FCA2);
static_assert(offsetof(mmp::MMDMainData, self_shadow_enabled) == 0xA10F8);
static_assert(offsetof(mmp::MMDMainData, black_background) == 0xA1104);
static_assert(offsetof(mmp::MMDMainData, character_hidden) == 0xA1105);
static_assert(offsetof(mmp::MMDMainData, menu_11c_flag) == 0xA1106);
static_assert(offsetof(mmp::MMDMainData, menu_11d_flag) == 0xA1107);
static_assert(offsetof(mmp::MMDMainData, show_wireframe) == 0xA1154);

namespace {
// Keep the ordinary reference getter and its GetModuleHandleW import visible
// to the same general binding used by unmodified legacy plugins.
__declspec(noinline) mmp::MMDMainData* ReferenceRoot() { return mmp::getMMDMainData(); }

std::uint64_t LegacyFlags(const mmp::MMDMainData& root) noexcept {
    return (root.ground_shadow_enabled ? MMS_SCENE_EDITOR_GROUND_SHADOW : 0) |
        (root.character_transparency ? MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY : 0) |
        (root.camera_light_tracking ? MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING : 0) |
        (root.play_from_current_frame ? MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME : 0) |
        (root.ground_shadow_transparency ? MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY : 0) |
        (root.self_shadow_enabled ? MMS_SCENE_EDITOR_SELF_SHADOW : 0) |
        (root.black_background ? MMS_SCENE_EDITOR_BLACK_BACKGROUND : 0) |
        (root.character_hidden ? MMS_SCENE_EDITOR_CHARACTER_HIDDEN : 0) |
        (root.menu_11c_flag ? MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE : 0) |
        (root.menu_11d_flag ? MMS_SCENE_EDITOR_FLOOR_VISIBLE : 0) |
        (root.show_wireframe ? MMS_SCENE_EDITOR_WIREFRAME : 0);
}

struct LegacyProbe final : MMDPluginDLL4 {
    const DWORD thread = GetCurrentThreadId();
    const UINT message = RegisterWindowMessageW(readMessage);
    HWND window = nullptr;

    ~LegacyProbe() override { Clear(); }
    const char* getPluginTitle() const override { return "Native ABI editor flags comparison"; }
    void Clear() noexcept {
        if (window && GetWindowThreadProcessId(window, nullptr) == thread) RemovePropW(window, legacyValue);
        window = nullptr;
    }
    void stop() override { Clear(); }
    void WndProc(CWPSTRUCT* event) override {
        if (!event || GetCurrentThreadId() != thread) return;
        if (event->message == WM_NCDESTROY && event->hwnd == window) { Clear(); return; }
        if (!message || event->message != message) return;
        wchar_t className[64]{};
        if (!GetClassNameW(event->hwnd, className, 64) || lstrcmpW(className, L"Polygon Movie Maker") != 0)
            return;
        if (window != event->hwnd) { Clear(); window = event->hwnd; }
        // Zero is an explicit failed observation; it is never the encoding of
        // an all-disabled mask, which is one. Never retain the last good value.
        RemovePropW(window, legacyValue);
        const auto* root = ReferenceRoot();
        if (!root) return;
        const auto value = LegacyFlags(*root) + 1;
        SetPropW(window, legacyValue, reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(value)));
    }
};
}

extern "C" __declspec(dllexport) int __cdecl version() { return 4; }
extern "C" __declspec(dllexport) MMDPluginDLL4* __cdecl create4(IDirect3DDevice9*) {
    try { return new LegacyProbe; } catch (...) { return nullptr; }
}
extern "C" __declspec(dllexport) void __cdecl destroy4(MMDPluginDLL4* instance) { delete instance; }

#endif
