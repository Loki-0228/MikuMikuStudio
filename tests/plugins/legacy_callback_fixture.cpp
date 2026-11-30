// Compiled against the upstream declarations, independently of host slot constants.
#if MMD_TEST_ABI == 1
#include "../../../refs/mmd_plugin.h"
#else
#include "fixtures/legacy_callbacks.hpp"
#endif
#include "../../include/mikumikustudio/legacy_effect_callbacks.hpp"
#include <stdexcept>
#include <thread>
#include <vector>
#include <cstdio>
#include <array>
#if MMD_TEST_ABI == 4
#include "legacy_callback_worker_scene.hpp"
extern "C" __declspec(dllexport) void __cdecl MMSFixtureReadWorkerScene(WorkerSceneSample*, bool);
extern "C" __declspec(dllexport) bool __cdecl MMSFixtureHookEffect(ID3DXEffect*, int);
#endif
namespace {
constexpr UINT kWindowProbe = WM_USER + 0x71;
constexpr UINT kQueueProbe = WM_USER + 0x72, kQueueRewritten = WM_USER + 0x73;
constexpr UINT kObserverProbe = WM_USER + 0x74;
void Event(int value, HRESULT result = S_OK, const void* pointer = nullptr) {
    using Callback = void(__cdecl*)(int, HRESULT, const void*);
    auto callback = reinterpret_cast<Callback>(GetProcAddress(GetModuleHandleW(nullptr), "MMSFacadeTestEvent"));
    if (callback) callback(value, result, pointer);
}
void RenderEvent(int event, HRESULT result = S_OK, const void* parameters = nullptr) {
    Event(event, result, parameters);
    wchar_t selected[16]{};
    GetEnvironmentVariableW(L"MMDFACADE_TEST_RENDER_THROW", selected, 16);
    if (_wtoi(selected) == event) throw std::runtime_error("render callback fixture");
}
#if MMD_TEST_ABI == 4
void TraceEffect(int phase, LPCWSTR filename, HRESULT result);
#endif
template<class Base, int EventBase>
struct RenderProbe : Base {
    using Base::Base;
#if MMD_TEST_ABI == 4
    bool tracedDevice[4]{};
    void TraceDevice(unsigned index, const wchar_t* method, HRESULT result = S_OK) {
        if (tracedDevice[index] || !GetEnvironmentVariableW(L"MMS_TEST_DEVICE_BRIDGE", nullptr, 0)) return;
        tracedDevice[index] = true;
        TraceEffect(1000 + int(index), method, result);
    }
    void SetViewport(const D3DVIEWPORT9*) override { TraceDevice(0, L"SetViewport"); }
    void PostSetViewport(const D3DVIEWPORT9*, HRESULT& result) override { TraceDevice(1, L"SetViewport", result); }
    void SetRenderState(D3DRENDERSTATETYPE, DWORD) override { TraceDevice(2, L"SetRenderState"); }
    void PostSetRenderState(D3DRENDERSTATETYPE, DWORD, HRESULT& result) override { TraceDevice(3, L"SetRenderState", result); }
#endif

    void BeginScene() override { RenderEvent(EventBase); }
    void EndScene() override { RenderEvent(EventBase + 2); }
    void DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minimum, UINT vertices, UINT start, UINT count) override {
        const std::array<long long, 6> parameters{type, base, minimum, vertices, start, count};
        RenderEvent(EventBase + 4, S_OK, &parameters);
    }
    void Clear(DWORD count, const D3DRECT* rectangles, DWORD flags, D3DCOLOR color, float depth, DWORD stencil) override {
        const std::array<long long, 6> parameters{count, reinterpret_cast<intptr_t>(rectangles), flags, color, static_cast<long long>(depth * 1000), stencil};
        RenderEvent(EventBase + 6, S_OK, &parameters);
    }
    void Present(const RECT* source, const RECT* destination, HWND window, const RGNDATA* dirty) override {
        const std::array<long long, 6> parameters{reinterpret_cast<intptr_t>(source), reinterpret_cast<intptr_t>(destination),
            reinterpret_cast<intptr_t>(window), reinterpret_cast<intptr_t>(dirty), 0, 0};
        RenderEvent(EventBase + 8, S_OK, &parameters);
    }
#if MMD_TEST_ABI != 1
    void PostClear(DWORD count, const D3DRECT* rectangles, DWORD flags, D3DCOLOR color, float depth, DWORD stencil, HRESULT& result) override {
        const std::array<long long, 6> parameters{count, reinterpret_cast<intptr_t>(rectangles), flags, color, static_cast<long long>(depth * 1000), stencil};
        RenderEvent(EventBase + 7, result, &parameters); result = S_OK;
    }
    void PostPresent(const RECT* source, const RECT* destination, HWND window, const RGNDATA* dirty, HRESULT& result) override {
        const std::array<long long, 6> parameters{reinterpret_cast<intptr_t>(source), reinterpret_cast<intptr_t>(destination),
            reinterpret_cast<intptr_t>(window), reinterpret_cast<intptr_t>(dirty), 0, 0};
        RenderEvent(EventBase + 9, result, &parameters); result = S_OK;
    }
    void PostBeginScene(HRESULT& result) override { RenderEvent(EventBase + 1, result); result = S_OK; }
    void PostEndScene(HRESULT& result) override { RenderEvent(EventBase + 3, result); result = S_OK; }
    void PostDrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minimum, UINT vertices, UINT start, UINT count, HRESULT& result) override {
        const std::array<long long, 6> parameters{type, base, minimum, vertices, start, count};
        RenderEvent(EventBase + 5, result, &parameters);
        result = S_OK;
    }
#endif
};
#if MMD_TEST_ABI <= 2
#if MMD_TEST_ABI == 1
using ResetBase = MMDPluginDLL1;
#else
using ResetBase = MMDPluginDLL2;
#endif
struct Plugin final : RenderProbe<ResetBase, 200> {
    explicit Plugin(IDirect3DDevice9* device) { Event(20, S_OK, device); }
    ~Plugin() override { Event(23); }
    void Reset(D3DPRESENT_PARAMETERS* parameters) override {
        Event(21, S_OK, parameters);
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_THROW", nullptr, 0)) throw std::runtime_error("reset fixture");
    }
#if MMD_TEST_ABI == 2
    void PostReset(D3DPRESENT_PARAMETERS* parameters, HRESULT& result) override {
        Event(22, result, parameters);
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_POST_THROW", nullptr, 0)) throw std::runtime_error("post fixture");
        result = S_OK; // Must not conceal a failed device reset from MMS.
    }
#endif
};
ResetBase* CreateResetPlugin(IDirect3DDevice9* device) {
    if (GetEnvironmentVariableW(L"MMDFACADE_TEST_FACTORY_NULL", nullptr, 0)) return nullptr;
    if (GetEnvironmentVariableW(L"MMDFACADE_TEST_FACTORY_THROW", nullptr, 0))
        throw std::runtime_error("reset factory fixture");
    return new Plugin(device);
}
#else
#if MMD_TEST_ABI == 4
using ObserverBase = MMDPluginDLL4;
#define FIXTURE_CREATE create4
#define FIXTURE_DESTROY destroy4
#define FIXTURE_CREATE_ARRAY createArray4
#define FIXTURE_DESTROY_ARRAY destroyArray4
#else
using ObserverBase = MMDPluginDLL3;
#define FIXTURE_CREATE create3
#define FIXTURE_DESTROY destroy3
#define FIXTURE_CREATE_ARRAY createArray3
#define FIXTURE_DESTROY_ARRAY destroyArray3
#endif
std::vector<int> outsideMessageIds;
#if MMD_TEST_ABI == 4
void TraceEffect(int phase, LPCWSTR filename, HRESULT result) {
    wchar_t path[32768]{};
    const auto length = GetEnvironmentVariableW(L"MMS_EFFECT_FIXTURE_TRACE", path, 32768);
    if (!length || length >= 32768) return;
    const auto file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    char source[4096]{};
    if (filename) WideCharToMultiByte(CP_UTF8, 0, filename, -1, source, sizeof(source), nullptr, nullptr);
    char line[4300]{};
    const auto bytes = std::snprintf(line, sizeof(line), "%d\t%08lX\t%lu\t%s\n",
        phase, static_cast<unsigned long>(result), GetCurrentThreadId(), source);
    DWORD written = 0;
    if (bytes > 0 && size_t(bytes) < sizeof(line)) WriteFile(file, line, DWORD(bytes), &written, nullptr);
    CloseHandle(file);
}
struct EffectObserver : ObserverBase {
    bool peer = false;
    explicit EffectObserver(bool isPeer = false) : peer(isPeer) {}
    int EffectMode() const {
        wchar_t value[16]{};
        GetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", value, 16);
        return _wtoi(value);
    }
    void D3DXCreateEffectFromFileExW(IDirect3DDevice9*& device, LPCWSTR& filename,
            const D3DXMACRO*& macros, ID3DXInclude*& include, LPCSTR& skip, DWORD& flags,
            ID3DXEffectPool*& pool, ID3DXEffect**& effect, ID3DXBuffer**& errors) override {
        const int mode = EffectMode();
        if (!mode) return;
        if (mode == 8) { TraceEffect(90, filename, S_OK); return; }
        if (peer) { Event(93); flags |= 8; return; }
        mikumikustudio::legacy_mmd_plugin::EffectFileArguments frame{
            device, filename, macros, include, skip, flags, pool, effect, errors};
        Event(90, S_OK, &frame);
        device = frame.device; macros = frame.macros; include = frame.include;
        skip = frame.skipConstants; flags = frame.flags; pool = frame.pool;
        effect = frame.effect; errors = frame.errors;
        // This pointer belongs to the DLL and must survive deferred teardown.
        filename = mode == 9 ? frame.filename : L"callback-rewrite.fx";
        Event(92);
        if (mode == 2) throw std::runtime_error("effect pre fixture");
    }
    void PostD3DXCreateEffectFromFileExW(IDirect3DDevice9*& device, LPCWSTR& filename,
            const D3DXMACRO*& macros, ID3DXInclude*& include, LPCSTR& skip, DWORD& flags,
            ID3DXEffectPool*& pool, ID3DXEffect**& effect, ID3DXBuffer**& errors, HRESULT& result) override {
        const int mode = EffectMode();
        if (!mode) return;
        if (mode == 8) {
            TraceEffect(91, filename, result);
            if (SUCCEEDED(result) && effect && *effect && !MMSFixtureHookEffect(*effect, 8))
                throw std::runtime_error("product Effect method hook installation failed");
            return;
        }
        if (peer) { Event(94, result); result = S_OK; return; }
        mikumikustudio::legacy_mmd_plugin::EffectFileArguments frame{
            device, filename, macros, include, skip, flags, pool, effect, errors};
        Event(91, result, &frame);
        result = S_FALSE;
        Event(95);
        if (mode == 4) throw std::runtime_error("effect post fixture");
    }
};
#else
using EffectObserver = ObserverBase;
#endif
using PeerRenderProbe = RenderProbe<EffectObserver, 220>;
struct Peer final : PeerRenderProbe {
    void Reset(D3DPRESENT_PARAMETERS* parameters) override { Event(102, S_OK, parameters); }
    void PostReset(D3DPRESENT_PARAMETERS* parameters, HRESULT& result) override {
        Event(103, result, parameters);
    }
#if MMD_TEST_ABI == 4
    Peer() : PeerRenderProbe(true) {}
#endif
    const char* getPluginTitle() const override { return "ABI 3 peer observer"; }
    void start() override {
        Event(45, S_OK, this);
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_PEER_THROW", nullptr, 0)) throw std::runtime_error("peer start fixture");
    }
    void stop() override { Event(46); }
    void WndProc(CWPSTRUCT* message) override {
        if (message->message == WM_SHOWWINDOW) Event(51);
        if (message->message == kObserverProbe) Event(82, S_OK, message);
        if (message->message == WM_COMMAND && message->wParam == MAKEWPARAM(0x1234, EN_CHANGE)) Event(87, S_OK, message);
    }
    void GetMsgProc(int code, MSG* message) override {
        if (message->message == kQueueRewritten) {
            Event(63, code);
            if (message->wParam != WPARAM(0x123456789abcdefLL)) throw std::runtime_error("peer missed rewritten message");
            message->pt.y = 456;
        }
    }
    void MsgProc(int code, MSG* message) override {
        if (message->message == kQueueRewritten) { Event(64, code); message->pt.y = 789; }
    }
    void MouseProc(WPARAM message, MOUSEHOOKSTRUCT* mouse) override {
        if (mouse->dwExtraInfo == ULONG_PTR(0x4d4d53)) {
            if (mouse->pt.x != 321) throw std::runtime_error("mouse change not shared with peer");
            Event(73, HRESULT(message), mouse);
            mouse->pt.y = 654;
        }
    }
    void KeyBoardProc(WPARAM key, LPARAM flags) override {
        if (key == VK_F24) Event(74, HRESULT(flags));
    }
    std::pair<bool, LRESULT> WndProc(HWND, UINT message, WPARAM wp, LPARAM) override {
        if (message == kWindowProbe && wp == 0x4d4d53) Event(55);
        return {false, -111};
    }
    ~Peer() override { Event(47); }
};
struct Plugin final : RenderProbe<EffectObserver, 210> {
#if MMD_TEST_ABI == 4
    static void TraceResetParameters(int phase, const D3DPRESENT_PARAMETERS* parameters, HRESULT result) {
        wchar_t dimensions[48]{};
        if (parameters) swprintf_s(dimensions, L"%ux%u", parameters->BackBufferWidth, parameters->BackBufferHeight);
        TraceEffect(phase, dimensions, result);
    }
#endif
    void Reset(D3DPRESENT_PARAMETERS* parameters) override {
        Event(100, S_OK, parameters);
#if MMD_TEST_ABI == 4
        TraceResetParameters(1100, parameters, S_OK);
#endif
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_OBSERVER_RESET_THROW", nullptr, 0))
            throw std::runtime_error("observer reset fixture");
    }
    void PostReset(D3DPRESENT_PARAMETERS* parameters, HRESULT& result) override {
        Event(101, result, parameters);
#if MMD_TEST_ABI == 4
        TraceResetParameters(1101, parameters, result);
#endif
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_OBSERVER_POST_RESET_THROW", nullptr, 0))
            throw std::runtime_error("observer post reset fixture");
        result = S_OK;
    }
    int messageId = -1;
    explicit Plugin(IDirect3DDevice9*) { outsideMessageIds.clear(); Event(30); }
    ~Plugin() override { Event(34); }
    const char* getPluginTitle() const override {
        Event(44);
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_TITLE_THROW", nullptr, 0))
            throw std::runtime_error("title fixture");
        return "ABI 3 regression observer";
    }
    void start() override {
        Event(31);
        const auto provider = GetModuleHandleW(L"MMDPlugin.dll");
        const auto allocate = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(provider, "createWM_APP_ID"));
        const auto reserve = reinterpret_cast<bool(__cdecl*)(int,int)>(GetProcAddress(provider, "reserveWM_APP_ID"));
        const auto window = reinterpret_cast<HWND(__cdecl*)()>(GetProcAddress(provider, "getHWND"));
        const auto find = reinterpret_cast<MMDPluginDLL3*(__cdecl*)(const char*)>(
            GetProcAddress(provider, "?getDLL3Object@mmp@@YAPEAUMMDPluginDLL3@@PEBD@Z"));
        if (!find || find("ABI 3 regression observer") != this || find(nullptr) || find("missing plugin"))
            throw std::runtime_error("title lookup during start");
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_PEER", nullptr, 0)) {
            const auto peer = find("ABI 3 peer observer");
            if (!peer || peer == this) throw std::runtime_error("peer unavailable during start");
            Event(48, S_OK, peer);
        }
        if (!allocate || !reserve || !window) throw std::runtime_error("missing message exports");
        messageId = allocate();
        if (messageId < WM_APP || messageId + 3 > WM_APP + 0x3fff ||
            !reserve(messageId + 1, messageId + 3) || reserve(messageId, messageId + 1))
            throw std::runtime_error("message allocation or reservation contract");
        Event(35, messageId, window());
    }
    void stop() override {
        const auto find = reinterpret_cast<MMDPluginDLL3*(__cdecl*)(const char*)>(
            GetProcAddress(GetModuleHandleW(L"MMDPlugin.dll"), "?getDLL3Object@mmp@@YAPEAUMMDPluginDLL3@@PEBD@Z"));
        if (!find || find("ABI 3 regression observer")) throw std::runtime_error("retiring object remains discoverable");
        int id = 0; bool reserved = true;
        std::thread worker([&] {
            const auto provider = GetModuleHandleW(L"MMDPlugin.dll");
            const auto allocate = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(provider, "createWM_APP_ID"));
            const auto reserve = reinterpret_cast<bool(__cdecl*)(int,int)>(GetProcAddress(provider, "reserveWM_APP_ID"));
            id = allocate(); reserved = reserve(0x9800, 0x9800);
        });
        worker.join();
        if (id != -1 || reserved) throw std::runtime_error("retired worker acquired message ownership");
        Event(43); Event(33);
    }
    void WndProc(CWPSTRUCT* message) override {
        if (message->message == kObserverProbe) {
            Event(81, S_OK, message);
            if (message->lParam == 3) { Event(88); Event(89); return; }
            if (message->lParam == 4) throw std::runtime_error("CWP observer fixture");
            // The Windows observer contract cannot modify the actual message.
            *message = {};
            return;
        }
        if (message->message == WM_COMMAND && message->wParam == MAKEWPARAM(0x1234, EN_CHANGE)) Event(86, S_OK, message);
        if (message->message == WM_SHOWWINDOW) Event(32);
        if (message->message == unsigned(messageId)) Event(37);
        if (message->message == unsigned(messageId + 3)) Event(38);
        if (message->message == WM_COMMAND && LOWORD(message->wParam) == messageId) Event(39);
        for (const auto id : outsideMessageIds) {
            if (message->message == unsigned(id)) Event(40);
            if (message->message == unsigned(id + 2)) Event(41);
            if (message->message == WM_COMMAND && LOWORD(message->wParam) == id) Event(42);
        }
    }
    void QueueHook(int event, int code, MSG* message) {
        if (message->message != kQueueProbe || message->wParam != 0x4d4d53) return;
        Event(event, code, message->hwnd);
        if (message->lParam == 3) { Event(65); Event(66); return; }
        if (message->lParam == 4) {
            message->message = WM_NULL;
            throw std::runtime_error("queue hook fixture");
        }
        message->message = kQueueRewritten;
        message->wParam = WPARAM(0x123456789abcdefLL);
        message->lParam = LPARAM(0x1122334455667788LL);
        message->pt.x = 123;
    }
    void GetMsgProc(int code, MSG* message) override { QueueHook(61, code, message); }
    void MsgProc(int code, MSG* message) override { QueueHook(62, code, message); }
    void MouseProc(WPARAM message, MOUSEHOOKSTRUCT* mouse) override {
        if (mouse->dwExtraInfo != ULONG_PTR(0x4d4d53)) return;
        Event(71, HRESULT(message), mouse);
        const auto action = mouse->wHitTestCode;
        if (action == 3) { Event(75); Event(76); return; }
        mouse->pt.x = 321;
        if (action == 4) throw std::runtime_error("mouse fixture");
    }
    void KeyBoardProc(WPARAM key, LPARAM flags) override {
        if (key != VK_F24) return;
        Event(72, HRESULT(flags), reinterpret_cast<const void*>(flags));
        if ((flags & 0xffff) == 3) { Event(75); Event(76); }
        if ((flags & 0xffff) == 4) throw std::runtime_error("keyboard fixture");
    }
    std::pair<bool, LRESULT> WndProc(HWND window, UINT message, WPARAM wp, LPARAM lp) override {
        if (message != kWindowProbe || wp != 0x4d4d53) return {false, 0};
        Event(52, S_OK, window);
        if (lp == 2) return {false, -222};
        if (lp == 3) Event(53);
        if (lp == 4) throw std::runtime_error("window result fixture");
        if (lp == 5 && SendMessageW(window, kWindowProbe, wp, 2) != LRESULT(0x13579abcdefLL))
            throw std::runtime_error("nested window callback did not reach host");
        if (lp == 5) Event(79);
        if (lp == 6) {
            MSG queued{};
            if (!PostMessageW(window, kQueueProbe, wp, 1) ||
                !PeekMessageW(&queued, window, kQueueProbe, kQueueProbe, PM_REMOVE) || queued.message != kQueueRewritten)
                throw std::runtime_error("nested retrieval callback missing");
            MSG filtered{}; filtered.hwnd = window; filtered.message = kQueueProbe;
            filtered.wParam = wp; filtered.lParam = 1;
            CallMsgFilterW(&filtered, 0x6000);
            Event(79);
        }
        if (lp == 7 || lp == 8) {
            SendMessageW(window, kWindowProbe, wp, lp == 7 ? 4 : 3);
            Event(78, S_OK, this);
            if (SendMessageW(window, kWindowProbe, wp, 1) != LRESULT(0x13579abcdefLL))
                throw std::runtime_error("retiring nested package still receives callbacks");
        }
        return {true, LRESULT(0x123456789abcdefLL)};
    }
};
#endif
}
#if defined(MMD_TEST_AUTO_DEP)
extern "C" __declspec(dllimport) int MMSNativeAutoDependency();
// A second complete ABI pair must not override the runtime version selection.
extern "C" __declspec(dllexport) void* __cdecl create2(IDirect3DDevice9*) { return nullptr; }
extern "C" __declspec(dllexport) void __cdecl destroy2(void*) { Event(499); }
#endif
extern "C" __declspec(dllexport) int __cdecl version() {
#if defined(MMD_TEST_AUTO_DEP)
    if (MMSNativeAutoDependency() != 42) return 99;
    wchar_t automaticVersion[16]{};
    if (GetEnvironmentVariableW(L"MMS_TEST_AUTOMATIC_VERSION", automaticVersion, 16)) return _wtoi(automaticVersion);
#endif
    return GetEnvironmentVariableW(L"MMDFACADE_TEST_WRONG_VERSION", nullptr, 0) ? (MMD_TEST_ABI == 4 ? 3 : 4) : MMD_TEST_ABI;
}
extern "C" __declspec(dllexport) bool __cdecl MMSFixtureInstallForeignEffect(ID3DXEffect* effect, void* function) {
    const auto hook = reinterpret_cast<void*(__cdecl*)(ID3DXEffect*, void*)>(GetProcAddress(
        GetModuleHandleW(L"MMDPlugin.dll"), "?HookEffectGetDesc@mmp@@YAP6AJPEAUID3DXEffect@@PEAU_D3DXEFFECT_DESC@@@Z0P6AJ01@Z@Z"));
    return hook && hook(effect, function);
}
#if MMD_TEST_ABI == 1
extern "C" __declspec(dllexport) MMDPluginDLL1* __cdecl create1(IDirect3DDevice9* device) { return CreateResetPlugin(device); }
extern "C" __declspec(dllexport) void __cdecl destroy1(MMDPluginDLL1* object) { delete object; }
#elif MMD_TEST_ABI == 2
namespace {
using OwnDescription = HRESULT(WINAPI*)(ID3DXEffect*, void*);
OwnDescription ownOriginalDescription = nullptr;
HRESULT WINAPI OwnDescriptionCallback(ID3DXEffect* effect, void* description) {
    Event(1003);
    return ownOriginalDescription(effect, description);
}
}
extern "C" __declspec(dllexport) bool __cdecl MMSFixtureReplaceForeignEffect(ID3DXEffect* effect) {
    const auto hook = reinterpret_cast<OwnDescription(__cdecl*)(ID3DXEffect*, OwnDescription)>(GetProcAddress(
        GetModuleHandleW(L"MMDPlugin.dll"), "?HookEffectGetDesc@mmp@@YAP6AJPEAUID3DXEffect@@PEAU_D3DXEFFECT_DESC@@@Z0P6AJ01@Z@Z"));
    if (!hook) return false;
    ownOriginalDescription = hook(effect, &OwnDescriptionCallback);
    return ownOriginalDescription != nullptr;
}
extern "C" __declspec(dllexport) MMDPluginDLL2* __cdecl create2(IDirect3DDevice9* device) { return CreateResetPlugin(device); }
extern "C" __declspec(dllexport) void __cdecl destroy2(MMDPluginDLL2* object) { delete object; }
#else
extern "C" __declspec(dllexport) int __cdecl MMSFixtureAllocateOutsideCallback() {
    const auto provider = GetModuleHandleW(L"MMDPlugin.dll");
    const auto allocate = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(provider, "createWM_APP_ID"));
    const auto reserve = reinterpret_cast<bool(__cdecl*)(int,int)>(GetProcAddress(provider, "reserveWM_APP_ID"));
    const int id = allocate();
    if (id < WM_APP || id + 2 >= 0xc000 || !reserve(id + 1, id + 2)) return -1;
    outsideMessageIds.push_back(id);
    return id;
}
#if MMD_TEST_ARRAY
extern "C" __declspec(dllexport) ObserverBase** __cdecl FIXTURE_CREATE_ARRAY(IDirect3DDevice9* device, int* count) {
    Event(50);
    *count = 2;
    if (GetEnvironmentVariableW(L"MMDFACADE_TEST_ARRAY_NULL", nullptr, 0)) return nullptr;
    auto objects = new ObserverBase*[2]{new Plugin(device), new Peer};
    if (GetEnvironmentVariableW(L"MMDFACADE_TEST_ARRAY_COUNT", nullptr, 0)) *count = -1;
    return objects;
}
extern "C" __declspec(dllexport) void __cdecl FIXTURE_DESTROY_ARRAY(ObserverBase** objects) {
    delete objects[0]; delete objects[1]; delete[] objects;
    Event(49);
}
#else
extern "C" __declspec(dllexport) ObserverBase* __cdecl FIXTURE_CREATE(IDirect3DDevice9* device) {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                      reinterpret_cast<LPCWSTR>(&FIXTURE_CREATE), &module);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(module, path, MAX_PATH);
    if (wcsstr(path, L"observer-peer.dll")) return new Peer;
    return new Plugin(device);
}
extern "C" __declspec(dllexport) void __cdecl FIXTURE_DESTROY(ObserverBase* object) { delete object; }
#endif
#endif
#if MMD_TEST_ABI == 4
namespace {
void* detachQueryToken = nullptr;
unsigned* detachQueryResult = nullptr;
}
extern "C" __declspec(dllexport) void __cdecl MMSFixtureSetDetachQuery(void* token, unsigned* result) {
    detachQueryToken = token;
    detachQueryResult = result;
}
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_DETACH && !reserved && detachQueryResult) {
        using Pending = bool(__cdecl*)(void*);
        const auto pending = reinterpret_cast<Pending>(GetProcAddress(GetModuleHandleW(L"MMDPlugin.dll"), "MMSLegacyEffectOwnerPending"));
        *detachQueryResult = pending ? (pending(detachQueryToken) ? 2u : 1u) : 3u;
    }
    return TRUE;
}
extern "C" __declspec(dllexport) HRESULT WINAPI MMSFixtureDescriptionCallback(ID3DXEffect*, D3DXEFFECT_DESC*) {
    return 203;
}
namespace {
using Description = HRESULT(WINAPI*)(ID3DXEffect*, D3DXEFFECT_DESC*);
Description originalDescription = nullptr;
int descriptionMode = 0;
HRESULT WINAPI HookedDescription(ID3DXEffect* effect, D3DXEFFECT_DESC* desc) {
    if (descriptionMode == 7) {
        Event(99, S_OK, effect);
        return originalDescription(effect, desc);
    }
    if (descriptionMode == 8) {
        const auto result = originalDescription(effect, desc);
        TraceEffect(97, L"ID3DXEffect::GetDesc", result);
        return result;
    }
    if (descriptionMode == 4) {
        WorkerSceneSample sample{};
        MMSFixtureReadWorkerScene(&sample, false);
        Event(98, descriptionMode, &sample);
    } else Event(97, descriptionMode);
    if (descriptionMode == 3) throw std::runtime_error("Effect method fixture");
    return originalDescription(effect, desc);
}
}
extern "C" __declspec(dllexport) bool __cdecl MMSFixtureHookEffect(ID3DXEffect* effect, int mode) {
    const auto hook = reinterpret_cast<Description(__cdecl*)(ID3DXEffect*, Description)>(GetProcAddress(
        GetModuleHandleW(L"MMDPlugin.dll"), "?HookEffectGetDesc@mmp@@YAP6AJPEAUID3DXEffect@@PEAU_D3DXEFFECT_DESC@@@Z0P6AJ01@Z@Z"));
    if (!hook) return false;
    descriptionMode = mode;
    originalDescription = hook(effect, HookedDescription);
    return originalDescription != nullptr;
}
extern "C" __declspec(dllexport) void* __cdecl MMSFixtureForeignDescription(ID3DXEffect* effect) {
    descriptionMode = 4;
    originalDescription = reinterpret_cast<Description>((*reinterpret_cast<void***>(effect))[3]);
    return reinterpret_cast<void*>(&HookedDescription);
}
#endif
