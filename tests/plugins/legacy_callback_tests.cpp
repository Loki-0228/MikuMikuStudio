#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "../../src/plugins/history_runtime.hpp"
#include "../../src/legacy_mmhack/tests/device_probe_base.hpp"
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <thread>

using namespace mikumikustudio;
namespace {
constexpr UINT kWindowProbe = WM_USER + 0x71;
constexpr UINT kQueueProbe = WM_USER + 0x72, kQueueRewritten = WM_USER + 0x73;
constexpr UINT kObserverProbe = WM_USER + 0x74;
std::vector<int> events;
HRESULT observedResult;
const void* resetParameters;
const void* observedParameters;
const void* createdDevice;
const void* peerObject;
const void* queriedPeer;
bool stopInReset = false;
int stopInObserverReset = 0;
bool observerResetFrameAlive = false;
struct ResetObservation { int event; HRESULT result; const void* parameters; };
std::vector<ResetObservation> resetObservations;
struct RenderObservation { int event; HRESULT result; std::array<long long, 6> parameters; };
std::vector<RenderObservation> renderObservations;
int stopInRender = 0;
bool renderFrameAlive = false;
bool renderNativeFrameAlive = false;
bool stopInNativeRender = false;
IDirect3DDevice9* reenterRenderDevice = nullptr;
bool stopInTitle = false;
bool stopInWindow = false;
bool stopInMessage = false;
bool stopInInput = false;
bool stopInObserver = false;
MOUSEHOOKSTRUCT observedMouse{};
WPARAM observedMouseMessage = 0;
LPARAM observedKeyFlags = 0;
int restoredContextId = -1;
bool nestedFrameAlive = false;
CWPSTRUCT observedCwp{}, peerCwp{};
DWORD observerThread = 0;
int hookCode = -999;
HWND hookWindow = nullptr;
MSG lastFilterMessage{};
int filterTailCalls = 0;
LRESULT CALLBACK FilterTail(int code, WPARAM wp, LPARAM data) {
    if (code >= 0 && data) {
        const auto& message = *reinterpret_cast<MSG*>(data);
        if (message.message == kQueueRewritten || message.message == kQueueProbe) {
            lastFilterMessage = message;
            ++filterTailCalls;
        }
    }
    return CallNextHookEx(nullptr, code, wp, data);
}
int allocatedMessage = -1;
HWND pluginWindow = nullptr;
void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
int Count(int event) { return int(std::count(events.begin(), events.end(), event)); }
LRESULT CALLBACK TestWindowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == kObserverProbe) {
        events.push_back(83);
        return (wp == WPARAM(0x123456789abcdefLL) && lp == LPARAM(0x1122334455667788LL)) ? 0x123456 : -1;
    }
    if (message == kWindowProbe && wp == 0x4d4d53) {
        events.push_back(60);
        return LRESULT(0x13579abcdefLL);
    }
    return DefWindowProcW(window, message, wp, lp);
}
struct Device : mme_re::mmhack::test::DeviceProbeBase {
    HRESULT result = D3DERR_DEVICELOST;
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS*) override { events.push_back(25); return result; }
    void NativeEvent(int event) {
        events.push_back(event);
        if (stopInNativeRender) legacy_mmd_plugin::Stop();
        renderNativeFrameAlive = !Count(34) && GetModuleHandleW(L"observer.dll");
    }
    HRESULT STDMETHODCALLTYPE Clear(DWORD count, const D3DRECT* rectangles, DWORD flags, D3DCOLOR color, float depth, DWORD stencil) override {
        NativeEvent(233);
        renderObservations.push_back({233, result, {count, reinterpret_cast<intptr_t>(rectangles), flags, color, static_cast<long long>(depth * 1000), stencil}});
        return result;
    }
    HRESULT STDMETHODCALLTYPE Present(const RECT* source, const RECT* destination, HWND window, const RGNDATA* dirty) override {
        NativeEvent(234);
        renderObservations.push_back({234, result, {reinterpret_cast<intptr_t>(source), reinterpret_cast<intptr_t>(destination),
            reinterpret_cast<intptr_t>(window), reinterpret_cast<intptr_t>(dirty), 0, 0}});
        return result;
    }
    HRESULT STDMETHODCALLTYPE BeginScene() override { NativeEvent(230); return result; }
    HRESULT STDMETHODCALLTYPE EndScene() override { NativeEvent(231); return result; }
    HRESULT STDMETHODCALLTYPE DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT base, UINT minimum, UINT vertices, UINT start, UINT count) override {
        NativeEvent(232);
        renderObservations.push_back({232, result, {type, base, minimum, vertices, start, count}});
        return result;
    }
};
struct StartupMessages {
    inline static StartupMessages* active = nullptr;
    HWND owner;
    const wchar_t* expected = nullptr;
    const unsigned char language;
    const bool duplicate;
    const bool mixed;
    unsigned count = 0;
    bool unexpected = false;
    using SetHook = HHOOK(WINAPI*)(int, HOOKPROC, HINSTANCE, DWORD);
    using Unhook = BOOL(WINAPI*)(HHOOK);
    using NextHook = LRESULT(WINAPI*)(HHOOK, int, WPARAM, LPARAM);
    inline static SetHook originalSetHook = nullptr;
    inline static Unhook originalUnhook = nullptr;
    inline static NextHook originalNextHook = nullptr;
    static constexpr std::array<int, 5> observerHooks{WH_CALLWNDPROC, WH_MSGFILTER, WH_MOUSE, WH_GETMESSAGE, WH_KEYBOARD};
    std::array<unsigned, observerHooks.size()> installations{};
    std::array<HHOOK, observerHooks.size()> installed{};
    HHOOK mouseHook = nullptr, keyboardHook = nullptr;
    HOOKPROC mouseProc = nullptr, keyboardProc = nullptr;
    bool inputProbe = false;
    unsigned nextCalls = 0;
    int nextCode = 0;
    WPARAM nextWp = 0;
    LPARAM nextLp = 0;
    static constexpr LRESULT nextResult = LRESULT(0x123456789abLL);

    StartupMessages(HWND window, const std::wstring& mode) : owner(window),
        language(mode == L"duplicate-ja" ? kUiJapanese : mode == L"duplicate-en" ? kUiEnglish : kUiChinese),
        duplicate(mode == L"duplicate-zh" || mode == L"duplicate-en" || mode == L"duplicate-ja" || mode == L"invalid-manifest"),
        mixed(mode == L"invalid-manifest") {
        if (duplicate) {
            constexpr const wchar_t* reasons[] = {
                L"同じ ID のプラグインが複数あります。インストール先を 1 つだけ残してください。",
                L"duplicate plugin identity; select one installed copy",
                L"检测到多个同 ID 的插件，请只保留一个安装副本。"};
            expected = reasons[language];
        }
        if (mode == L"unsupported") expected = L"不支持此旧版 MMDPlugin 配置。";
        if (mode == L"wrong-version") expected = L"旧版 MMDPlugin 的版本与所选配置的创建和销毁函数不匹配。";
        if (mode == L"create-null") expected = L"旧版 MMDPlugin 拒绝创建插件实例。";
        if (mode == L"create-throw") expected = L"reset factory fixture";
        Check(MH_Initialize() == MH_OK, "initialize test-local notification hook");
        active = this;
        Check(MH_CreateHook(reinterpret_cast<void*>(&MessageBoxW),
            reinterpret_cast<void*>(&Observe), nullptr) == MH_OK, "capture startup notification");
        Check(MH_EnableHook(reinterpret_cast<void*>(&MessageBoxW)) == MH_OK, "enable startup notification capture");
        Check(MH_CreateHook(reinterpret_cast<void*>(&SetWindowsHookExW), reinterpret_cast<void*>(&InstallHook),
                           reinterpret_cast<void**>(&originalSetHook)) == MH_OK, "capture real input hook registration");
        Check(MH_CreateHook(reinterpret_cast<void*>(&UnhookWindowsHookEx), reinterpret_cast<void*>(&RemoveHook),
                           reinterpret_cast<void**>(&originalUnhook)) == MH_OK, "capture input hook retirement");
        Check(MH_CreateHook(reinterpret_cast<void*>(&CallNextHookEx), reinterpret_cast<void*>(&Next),
                           reinterpret_cast<void**>(&originalNextHook)) == MH_OK, "capture downstream input hook call");
        for (auto entry : {reinterpret_cast<void*>(&SetWindowsHookExW), reinterpret_cast<void*>(&UnhookWindowsHookEx),
                           reinterpret_cast<void*>(&CallNextHookEx)})
            Check(MH_EnableHook(entry) == MH_OK, "enable input hook probes");
    }
    ~StartupMessages() {
        MH_DisableHook(reinterpret_cast<void*>(&MessageBoxW));
        MH_RemoveHook(reinterpret_cast<void*>(&MessageBoxW));
        for (auto entry : {reinterpret_cast<void*>(&SetWindowsHookExW), reinterpret_cast<void*>(&UnhookWindowsHookEx),
                           reinterpret_cast<void*>(&CallNextHookEx)}) {
            MH_DisableHook(entry); MH_RemoveHook(entry);
        }
        MH_Uninitialize();
        active = nullptr;
    }
    static HHOOK WINAPI InstallHook(int kind, HOOKPROC proc, HINSTANCE module, DWORD thread) {
        const auto result = originalSetHook(kind, proc, module, thread);
        const auto hook = std::find(observerHooks.begin(), observerHooks.end(), kind);
        if (hook != observerHooks.end() && proc != FilterTail) {
            auto& self = *active;
            self.unexpected |= !result || module != nullptr || thread != GetCurrentThreadId();
            const auto index = static_cast<size_t>(hook - observerHooks.begin());
            if (result) {
                self.unexpected |= self.installed[index] != nullptr;
                ++self.installations[index];
                self.installed[index] = result;
            }
            if (kind == WH_MOUSE) { self.mouseHook = result; self.mouseProc = proc; }
            if (kind == WH_KEYBOARD) { self.keyboardHook = result; self.keyboardProc = proc; }
        }
        return result;
    }
    void VerifyObserverHooks(unsigned expectedCount) const {
        for (size_t i = 0; i < installations.size(); ++i) {
            if (installations[i] != expectedCount)
                throw std::runtime_error("observer hook " + std::to_string(observerHooks[i]) + " installed " +
                    std::to_string(installations[i]) + " times, expected " + std::to_string(expectedCount));
        }
    }
    static BOOL WINAPI RemoveHook(HHOOK hook) {
        const auto result = originalUnhook(hook);
        if (result) {
            for (auto& live : active->installed)
                if (live == hook) live = nullptr;
            if (active->mouseHook == hook) active->mouseHook = nullptr;
            if (active->keyboardHook == hook) active->keyboardHook = nullptr;
        }
        return result;
    }
    static LRESULT WINAPI Next(HHOOK hook, int code, WPARAM wp, LPARAM lp) {
        auto& self = *active;
        if (!self.inputProbe) return originalNextHook(hook, code, wp, lp);
        ++self.nextCalls; self.nextCode = code; self.nextWp = wp; self.nextLp = lp;
        return nextResult;
    }
    LRESULT Input(bool mouse, int code, WPARAM wp, LPARAM lp) {
        Check(mouse ? mouseHook != nullptr : keyboardHook != nullptr, "input hook registered with Windows");
        const auto before = nextCalls;
        inputProbe = true;
        const auto result = (mouse ? mouseProc : keyboardProc)(code, wp, lp);
        inputProbe = false;
        Check(nextCalls == before + 1 && nextCode == code && nextWp == wp && nextLp == lp && result == nextResult,
              "input hook preserves downstream parameters and full return value");
        return result;
    }
    static int WINAPI Observe(HWND owner, LPCWSTR text, LPCWSTR title, UINT flags) {
        auto& self = *active;
        ++self.count;
        constexpr const wchar_t* titles[] = {L"MMDFacade：旧プラグインの読み込みに失敗しました",
            L"MMDFacade: Failed to load legacy plugin", L"MMDFacade：旧插件加载失败"};
        self.unexpected |= !self.expected || owner != self.owner || !text || !title ||
            wcscmp(title, titles[self.language]) != 0 || flags != (MB_OK | MB_ICONERROR) ||
            !wcsstr(text, self.expected);
        if (text && self.duplicate) {
            const auto* id = wcsstr(text, L"io.github.mmd-next.bullet3-mms");
            const auto* reason = wcsstr(text, self.expected);
            self.unexpected |= !id || !reason || wcsstr(id + 1, L"io.github.mmd-next.bullet3-mms") ||
                wcsstr(reason + 1, self.expected);
            if (self.mixed)
                self.unexpected |= !wcsstr(text, L"坏插件_日本語😀\\plugin.json") ||
                    !wcsstr(text, L"不支持此旧版 MMDPlugin 配置。");
        }
        if (text && self.language != kUiEnglish)
            for (const auto* raw : {L"duplicate plugin identity", L"unsupported legacy MMDPlugin profile",
                                    L"version does not match", L"factory refused the host"})
                self.unexpected |= wcsstr(text, raw) != nullptr;
        return IDOK;
    }
    void Verify() const {
        Check(!unexpected && count == (expected ? 1u : 0u), "exactly the expected startup error is reported");
    }
};
}
extern "C" __declspec(dllexport) void __cdecl MMSFacadeTestEvent(int value, HRESULT result, const void* pointer) {
    events.push_back(value);
    if (value == 20) createdDevice = pointer;
    if (value == 21) resetParameters = pointer;
    if (value == 22) { observedResult = result; observedParameters = pointer; }
    if (value == 21 && stopInReset) legacy_mmd_plugin::Stop();
    if (value >= 100 && value <= 103) resetObservations.push_back({value, result, pointer});
    if (value == stopInObserverReset) {
        legacy_mmd_plugin::Stop();
        observerResetFrameAlive = !Count(34) && !Count(47) && GetModuleHandleW(L"observer.dll");
    }
    if (value >= 200 && value <= 229) {
        renderObservations.push_back({value, result, pointer ? *static_cast<const std::array<long long, 6>*>(pointer) : std::array<long long, 6>{}});
        if (value == stopInRender) {
            legacy_mmd_plugin::Stop();
            renderFrameAlive = !Count(34) && !Count(47) && GetModuleHandleW(L"observer.dll");
        }
        if (value == 210 && reenterRenderDevice)
            Check(legacy_mmd_plugin::EndScene(reenterRenderDevice) == D3DERR_DEVICELOST,
                "callback-initiated device call forwards without recursive notification");
    }
    if (value == 44 && stopInTitle) legacy_mmd_plugin::Stop();
    if (value == 53 && stopInWindow) legacy_mmd_plugin::Stop();
    if (value == 65 && stopInMessage) legacy_mmd_plugin::Stop();
    if (value == 75 && stopInInput) legacy_mmd_plugin::Stop();
    if (value == 88 && stopInObserver) legacy_mmd_plugin::Stop();
    if (value == 71) { observedMouse = *static_cast<const MOUSEHOOKSTRUCT*>(pointer); observedMouseMessage = WPARAM(result); }
    if (value == 72) observedKeyFlags = reinterpret_cast<LPARAM>(pointer);
    if (value == 78) nestedFrameAlive = Count(33) == 0 && Count(34) == 0 && GetModuleHandleW(L"observer.dll") != nullptr;
    if (value == 79) {
        const auto allocate = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(GetModuleHandleW(nullptr), "MMSLegacyMmdAllocateMenuId"));
        restoredContextId = allocate ? allocate() : -1;
    }
    if (value == 81 || value == 86) { observedCwp = *static_cast<const CWPSTRUCT*>(pointer); observerThread = GetCurrentThreadId(); }
    if (value == 82 || value == 87) peerCwp = *static_cast<const CWPSTRUCT*>(pointer);
    if (value == 61 || value == 62) { hookCode = result; hookWindow = reinterpret_cast<HWND>(const_cast<void*>(pointer)); }
    if (value == 45) peerObject = pointer;
    if (value == 48) queriedPeer = pointer;
    if (value == 35) { allocatedMessage = result; pluginWindow = reinterpret_cast<HWND>(const_cast<void*>(pointer)); }
}
int wmain(int argc, wchar_t** argv) {
    HWND window = nullptr;
    HHOOK filterTail = nullptr;
    IDirect3D9* d3d = nullptr;
    IDirect3DDevice9* real = nullptr;
    std::unique_ptr<MMDApp> app;
    std::unique_ptr<D3DRenderer> renderer;
    Device device;
    try {
        const std::wstring mode = argc > 1 ? argv[1] : L"enabled";
        const bool resetHasPost = argc < 3 || std::wstring(argv[2]) != L"1";
        const bool privateDesktop = argc > 3;
        if (privateDesktop) {
            Check(argc == 5 && std::wstring(argv[3]) == L"--expect-private-desktop",
                  "invalid private desktop arguments");
            const auto desktop = GetThreadDesktop(GetCurrentThreadId());
            wchar_t name[256]{};
            BOOL receivesInput = TRUE;
            Check(desktop && GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), nullptr) &&
                  GetUserObjectInformationW(desktop, UOI_IO, &receivesInput, sizeof(receivesInput), nullptr) &&
                  !receivesInput && std::wstring(name) == argv[4], "verify requested non-input desktop");
            std::printf("Verified non-input desktop: %ls\n", name);
        }
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = TestWindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = L"MMDFacadeCallbackTestWindow";
        Check(RegisterClassW(&windowClass) != 0, "register downstream host window procedure");
        window = CreateWindowW(windowClass.lpszClassName, L"MMDFacade callback test", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(window != nullptr, "hidden window creation");
        filterTail = SetWindowsHookExW(WH_MSGFILTER, FilterTail, nullptr, GetCurrentThreadId());
        Check(filterTail != nullptr, "install downstream filter chain probe");
        StartupMessages messages(window, mode);
        app = std::make_unique<MMDApp>();
        std::memset(&app->state, 0, sizeof(app->state));
        app->EnglishUI() = messages.language;
        renderer = std::make_unique<D3DRenderer>();
        app->MainWindow() = window;
        app->Renderer() = renderer.get();
        renderer->device = &device;
        // The merged Facade attaches to the ordinary host's service manager.
        app->WindowLayoutReady() = 1;
        plugins::Initialize(app.get());
        Check(plugins::NativeHistory(app.get()) != nullptr, "initialize native services for callback tests");
        const auto getHostWindow = reinterpret_cast<HWND(__cdecl*)()>(GetProcAddress(GetModuleHandleW(nullptr), "MMSLegacyMmdGetWindow"));
        const auto findPlugin = reinterpret_cast<void*(__cdecl*)(const char*)>(GetProcAddress(GetModuleHandleW(nullptr), "MMSLegacyMmdFindPlugin"));
        Check(findPlugin && !findPlugin("ABI 3 regression observer"), "no object before host start");
        Check(getHostWindow && !getHostWindow(), "window unavailable before legacy host start");
        legacy_mmd_plugin::Start(app.get());
        messages.Verify();
        const bool rejected = mode == L"disabled" || mode == L"unsupported" || mode == L"wrong-version";
        if (!rejected && !messages.duplicate && mode != L"device-only") messages.VerifyObserverHooks(1);
        if (mode == L"device-only") {
            Check(events == std::vector<int>{20} && createdDevice == &device && getHostWindow() == window &&
                  GetModuleHandleW(L"reset.dll") && !GetModuleHandleW(L"observer.dll"),
                  "device-only factory borrows the host device without an observer");
            const auto order = resetHasPost ? std::vector<int>{21, 25, 22} : std::vector<int>{21, 25};
            for (const HRESULT result : std::array<HRESULT, 2>{S_OK, D3DERR_DEVICELOST}) {
                events.clear();
                D3DPRESENT_PARAMETERS parameters{};
                device.result = result;
                Check(legacy_mmd_plugin::ResetDevice(&device, &parameters) == result && events == order &&
                      resetParameters == &parameters && (!resetHasPost ||
                      (observedParameters == &parameters && observedResult == result)),
                      "device-only Reset preserves callback order, parameters and native result");
            }
            events.clear();
            legacy_mmd_plugin::Stop();
            Check(events == std::vector<int>{23} && !getHostWindow() && !GetModuleHandleW(L"reset.dll"),
                  "device-only stop destroys and unloads the client once");
        } else if (rejected) {
            Check(events.empty(), "rejected/disabled package executed a factory");
            legacy_mmd_plugin::Stop();
        } else if (messages.duplicate) {
            messages.VerifyObserverHooks(0);
            Check(GetModuleHandleW(L"reset.dll") && !GetModuleHandleW(L"observer.dll"),
                  "duplicate identical copies keep only the first client");
            legacy_mmd_plugin::Stop();
        } else if (mode == L"create-null" || mode == L"create-throw") {
            Check(!Count(20) && !Count(23) && !GetModuleHandleW(L"reset.dll"),
                "failed reset factory unloads without destroying a nonexistent object");
            Check(Count(30) == 1 && Count(31) == 1 && findPlugin("ABI 3 regression observer"),
                "factory failure preserves unrelated observer");
            legacy_mmd_plugin::Stop();
            Check(Count(33) == 1 && Count(34) == 1 && !GetModuleHandleW(L"observer.dll"),
                "surviving observer stops and unloads once");
        } else {
            Check(Count(20) == 1 && createdDevice == &device, "reset factory / borrowed device");
            Check(Count(30) == 1 && Count(31) == 1, "ABI 3 factory / start");
            if (mode == L"array") Check(Count(50) == 1, "array factory is called once");
            const auto object = findPlugin("ABI 3 regression observer");
            if (mode == L"peer" || mode == L"array") Check(Count(45) == 1 && Count(48) == 1 && peerObject == queriedPeer &&
                peerObject == findPlugin("ABI 3 peer observer") && peerObject != object,
                "start can discover a different plugin by its title and retain the same live object");
            Check(object && !findPlugin(nullptr) && !findPlugin("missing plugin") &&
                  !findPlugin("abi 3 regression observer"), "exact title lookup returns a borrowed object");
            void* workerObject = object;
            std::thread findWorker([&] { workerObject = findPlugin("ABI 3 regression observer"); }); findWorker.join();
            Check(!workerObject, "borrowed object cannot escape to a foreign thread");
            SetEnvironmentVariableW(L"MMDFACADE_TEST_TITLE_THROW", L"1");
            Check(!findPlugin("ABI 3 regression observer"), "throwing title does not escape provider boundary");
            SetEnvironmentVariableW(L"MMDFACADE_TEST_TITLE_THROW", nullptr);
            Check(findPlugin("ABI 3 regression observer") == object, "title exception restores host callback state");
            Check(Count(35) == 1 && pluginWindow == window && allocatedMessage >= WM_APP && allocatedMessage < 0xc000,
                  "provider window and reference message range");
            HWND workerWindow = nullptr;
            std::thread worker([&] { workerWindow = getHostWindow(); }); worker.join();
            Check(workerWindow == window, "getHWND works outside the UI callback thread");
            const auto outside = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(GetModuleHandleW(L"observer.dll"), "MMSFixtureAllocateOutsideCallback"));
            Check(outside != nullptr, "outside-callback fixture export");
            const auto uiMessage = outside();
            int workerMessage = -1;
            std::thread allocateWorker([&] { workerMessage = outside(); }); allocateWorker.join();
            Check(uiMessage >= WM_APP && workerMessage >= WM_APP && uiMessage != workerMessage,
                  "UI and worker requests resolve the calling DLL without an active callback");
            for (int id : {uiMessage, workerMessage}) {
                SendMessageW(window, id, 0, 0);
                SendMessageW(window, id + 2, 0, 0);
                SendMessageW(window, WM_COMMAND, id, 0);
            }
            Check(Count(40) == 2 && Count(41) == 2 && Count(42) == 2,
                  "outside-callback requests retain their plugin ownership");
            const auto facade = GetModuleHandleW(L"MMDFacade.dll");
            const auto unowned = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(facade, "createWM_APP_ID"));
            const auto version = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(facade, "getMMDPluginVersion"));
            const auto module = reinterpret_cast<HMODULE(__cdecl*)()>(GetProcAddress(facade, "getMMDPluginModule"));
            Check(version && version() == 40 && module && module() == facade &&
                !GetModuleHandleW(L"MMDPlugin.dll"), "MMDPlugin exports use the combined module");
            Check(unowned && unowned() == -1, "unowned caller cannot borrow the last active plugin");
            const auto retiredMessage = allocatedMessage;
            SendMessageW(window, allocatedMessage, 0, 0);
            SendMessageW(window, allocatedMessage + 3, 0, 0);
            SendMessageW(window, WM_COMMAND, allocatedMessage, 0);
            Check(Count(37) == 1 && Count(38) == 1 && Count(39) == 1,
                  "allocated and reserved private messages and menu command reach their owner");
            Check(PostMessageW(window, allocatedMessage, 0, 0) != FALSE, "queue private plugin message");
            MSG posted{};
            Check(PeekMessageW(&posted, window, allocatedMessage, allocatedMessage, PM_NOREMOVE) != FALSE,
                  "peek queued private message");
            Check(Count(37) == 1, "PM_NOREMOVE must not dispatch plugin callbacks");
            Check(PeekMessageW(&posted, window, allocatedMessage, allocatedMessage, PM_REMOVE) != FALSE,
                  "remove queued private message");
            Check(Count(37) == 1, "message retrieval must wait for actual dispatch");
            DispatchMessageW(&posted);
            Check(Count(37) == 1, "posted dispatch does not synthesize a WH_CALLWNDPROC callback");
            SendMessageW(window, WM_SHOWWINDOW, FALSE, 0);
            Check(Count(32) == 1, "ABI 3 window observer regression");
            if (mode == L"peer" || mode == L"array")
                Check(Count(51) == 1, "second object receives its window callback exactly once");
            const auto peerCalls = Count(55);
            Check(SendMessageW(window, kWindowProbe, 0x4d4d53, 1) == LRESULT(0x123456789abcdefLL) &&
                  Count(52) == 1 && Count(55) == peerCalls && Count(60) == 0,
                  "handled window result keeps all 64 bits and skips peers and the host");
            Check(SendMessageW(window, kWindowProbe, 0x4d4d53, 2) == LRESULT(0x13579abcdefLL) && Count(60) == 1,
                  "false ignores the plugin result and reaches the host");
            Check(Count(55) == peerCalls + ((mode == L"peer" || mode == L"array") ? 1 : 0),
                  "unhandled window message continues to the second object");
            const auto beforeNested = Count(52);
            Check(SendMessageW(window, kWindowProbe, 0x4d4d53, 5) == LRESULT(0x123456789abcdefLL) &&
                  Count(52) == beforeNested + 2 && Count(60) == 2, "nested sends reenter plugin before reaching host");
            Check(restoredContextId >= 0, "nested dispatch restores outer plugin context");
            const auto beforePost = Count(52);
            Check(PostMessageW(window, kWindowProbe, 0x4d4d53, 1) != FALSE, "post a handled window message");
            Check(PeekMessageW(&posted, window, kWindowProbe, kWindowProbe, PM_NOREMOVE) && Count(52) == beforePost,
                  "window result callback waits for dispatch");
            Check(PeekMessageW(&posted, window, kWindowProbe, kWindowProbe, PM_REMOVE), "remove handled message");
            DispatchMessageW(&posted);
            Check(Count(52) == beforePost + 1 && Count(60) == 2, "posted message can also be consumed");
            const bool hasPeer = mode == L"peer" || mode == L"array";
            const auto child = CreateWindowW(windowClass.lpszClassName, L"child", WS_CHILD, 0, 0, 20, 20,
                                            window, nullptr, GetModuleHandleW(nullptr), nullptr);
            const auto separate = CreateWindowW(windowClass.lpszClassName, L"separate", WS_POPUP, 0, 0, 20, 20,
                                               nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            Check(child && separate, "additional thread windows");
            for (const auto target : {window, child, separate}) {
                const auto before = events.size();
                Check(SendMessageW(target, kObserverProbe, WPARAM(0x123456789abcdefLL), LPARAM(0x1122334455667788LL)) == 0x123456,
                      "observer cannot rewrite target window parameters");
                Check(observedCwp.hwnd == target && observedCwp.message == kObserverProbe &&
                      observedCwp.wParam == WPARAM(0x123456789abcdefLL) && observedCwp.lParam == LPARAM(0x1122334455667788LL),
                      "thread hook forwards complete CWP for main, child and separate top-level windows");
                if (hasPeer) Check(peerCwp.hwnd == target && peerCwp.message == kObserverProbe && peerCwp.wParam == observedCwp.wParam,
                                   "each observer sees the original CWP payload");
                const std::vector<int> order(events.begin() + before, events.end());
                Check(order == (hasPeer ? std::vector<int>{81,82,83} : std::vector<int>{81,83}),
                      "CWP observers run exactly once before target procedure");
            }
            SendMessageW(window, WM_COMMAND, MAKEWPARAM(0x1234, EN_CHANGE), reinterpret_cast<LPARAM>(child));
            Check(Count(86) == 1 && observedCwp.lParam == reinterpret_cast<LPARAM>(child) &&
                  (!hasPeer || Count(87) == 1), "unowned control notifications reach all observers");
            const auto beforeCross = Count(81);
            std::atomic<bool> sent{false};
            LRESULT crossResult = 0;
            std::thread sender([&] {
                DWORD_PTR result = 0;
                const auto ok = SendMessageTimeoutW(separate, kObserverProbe, WPARAM(0x123456789abcdefLL),
                    LPARAM(0x1122334455667788LL), SMTO_ABORTIFHUNG | SMTO_BLOCK, 5000, &result);
                crossResult = ok ? LRESULT(result) : -1;
                sent.store(true);
            });
            while (!sent.load()) {
                PeekMessageW(&posted, nullptr, 0, 0, PM_NOREMOVE);
                Sleep(1);
            }
            sender.join();
            Check(crossResult == 0x123456 && Count(81) == beforeCross + 1 && observerThread == GetCurrentThreadId(),
                  "cross-thread send dispatches observation on the owning UI thread");
            const auto beforePostedCwp = Count(81), beforePostedWnd = Count(83);
            Check(PostMessageW(separate, kObserverProbe, WPARAM(0x123456789abcdefLL), LPARAM(0x1122334455667788LL)) &&
                  PeekMessageW(&posted, separate, kObserverProbe, kObserverProbe, PM_REMOVE), "posted CWP control case");
            DispatchMessageW(&posted);
            Check(Count(81) == beforePostedCwp && Count(83) == beforePostedWnd + 1, "posted message reaches window without CWP observation");
            DestroyWindow(child); DestroyWindow(separate);
            Check(PostMessageW(window, kQueueProbe, 0x4d4d53, 1) != FALSE, "post retrieval hook probe");
            for (UINT removal : {PM_NOREMOVE, PM_REMOVE}) {
                Check(PeekMessageW(&posted, window, kQueueProbe, kQueueProbe, removal) != FALSE, "retrieve hook probe");
                Check(posted.message == kQueueRewritten && posted.wParam == WPARAM(0x123456789abcdefLL) &&
                      posted.lParam == LPARAM(0x1122334455667788LL) && posted.pt.x == 123 &&
                      (!hasPeer || posted.pt.y == 456), "retrieval preserves full message writes and peer chain");
                Check(hookCode == HC_ACTION && hookWindow == window, "GetMsgProc receives hook code and target window");
            }
            Check(Count(61) == 2 && Count(63) == (hasPeer ? 2 : 0), "peek and remove each invoke retrieval callback once");
            Check(PostThreadMessageW(GetCurrentThreadId(), kQueueProbe, 0x4d4d53, 1) != FALSE, "post thread hook probe");
            Check(GetMessageW(&posted, reinterpret_cast<HWND>(-1), kQueueProbe, kQueueProbe) > 0 &&
                  posted.message == kQueueRewritten && !hookWindow && Count(61) == 3,
                  "GetMessage also exposes thread messages without a target window");
            for (int code : {MSGF_MENU, MSGF_DIALOGBOX, 0x6000}) {
                MSG filtered{}; filtered.hwnd = window; filtered.message = kQueueProbe;
                filtered.wParam = 0x4d4d53; filtered.lParam = 1;
                CallMsgFilterW(&filtered, code);
                Check(lastFilterMessage.message == kQueueRewritten && lastFilterMessage.lParam == LPARAM(0x1122334455667788LL) &&
                      (!hasPeer || lastFilterMessage.pt.y == 789) && hookCode == code && hookWindow == window,
                      "modal and application filters retain message writes through peer and Windows hook chain");
            }
            Check(Count(62) == 3 && Count(64) == (hasPeer ? 3 : 0) && filterTailCalls == 3, "filter callback and hook chain count");
            for (const int code : {HC_ACTION, HC_NOREMOVE}) {
                MOUSEHOOKSTRUCT mouse{}; mouse.pt = {10, 20}; mouse.hwnd = window;
                mouse.wHitTestCode = HTCLIENT; mouse.dwExtraInfo = 0x4d4d53;
                messages.Input(true, code, WM_MOUSEWHEEL, reinterpret_cast<LPARAM>(&mouse));
                Check(observedMouseMessage == WM_MOUSEWHEEL && observedMouse.pt.x == 10 && observedMouse.pt.y == 20 &&
                      observedMouse.hwnd == window && observedMouse.wHitTestCode == HTCLIENT &&
                      mouse.pt.x == 321 && (!hasPeer || mouse.pt.y == 654), "mouse payload and per-object mutable chain");
                const auto flags = LPARAM(0xffffffffe17b0001LL);
                messages.Input(false, code, VK_F24, flags);
                Check(observedKeyFlags == flags, "keyboard repeat/scan/state flags retain LPARAM bits");
            }
            Check(Count(71) == 2 && Count(72) == 2 && Count(73) == (hasPeer ? 2 : 0) && Count(74) == (hasPeer ? 2 : 0),
                  "input callbacks delivered to every active object");
            const auto beforeNegative = events.size();
            messages.Input(true, -1, WM_MOUSEMOVE, 1); // Must not dereference data for a negative code.
            messages.Input(false, -1, VK_F24, 1);
            Check(events.size() == beforeNegative, "negative input codes bypass plugins");
            const auto previousGet = Count(61), previousFilter = Count(62);
            restoredContextId = -1;
            Check(SendMessageW(window, kWindowProbe, 0x4d4d53, 6) == LRESULT(0x123456789abcdefLL) &&
                  Count(61) == previousGet + 1 && Count(62) == previousFilter + 1 && restoredContextId >= 0,
                  "nested message pump runs retrieval/filter callbacks and restores outer context");
            const bool renderPeer = mode == L"peer" || mode == L"array";
            const D3DRECT clearRectangle{3, 5, 17, 19};
            const RECT presentSource{7, 11, 31, 37}, presentDestination{13, 17, 41, 43};
            const RGNDATA dirty{};
            const auto renderCall = [&](int method) {
                if (method == 0) return legacy_mmd_plugin::BeginScene(&device);
                if (method == 1) return legacy_mmd_plugin::EndScene(&device);
                if (method == 3) return legacy_mmd_plugin::Clear(&device, 1, &clearRectangle, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x80abcdefu, 0.625f, 23);
                if (method == 4) return legacy_mmd_plugin::Present(&device, &presentSource, &presentDestination, window, &dirty);
                return legacy_mmd_plugin::DrawIndexedPrimitive(&device, D3DPT_TRIANGLELIST, -7, 11, 13, 17, 19);
            };
            for (int method = 0; method < 5; ++method) {
                events.clear(); renderObservations.clear();
                Check(renderCall(method) == D3DERR_DEVICELOST, "render post callbacks cannot hide native failure");
                const int offset = method * 2;
                std::vector<int> expected{200 + offset, 210 + offset};
                if (renderPeer) expected.push_back(220 + offset);
                expected.push_back(230 + method);
                if (resetHasPost) expected.push_back(201 + offset);
                expected.push_back(211 + offset);
                if (renderPeer) expected.push_back(221 + offset);
                Check(events == expected, "all inherited/array render callbacks surround one native call");
                for (const auto& item : renderObservations) {
                    if (item.event < 230 && item.event % 2) Check(item.result == D3DERR_DEVICELOST,
                        "each render observer receives unmodified native result");
                    if (method == 2) Check(item.parameters == std::array<long long, 6>{D3DPT_TRIANGLELIST, -7, 11, 13, 17, 19},
                        "indexed draw preserves all six parameter widths and signedness");
                    if (method == 3) Check(item.parameters == std::array<long long, 6>{1, reinterpret_cast<intptr_t>(&clearRectangle),
                        D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x80abcdefu, 625, 23}, "Clear parameters and pointer identity");
                    if (method == 4) Check(item.parameters == std::array<long long, 6>{reinterpret_cast<intptr_t>(&presentSource),
                        reinterpret_cast<intptr_t>(&presentDestination), reinterpret_cast<intptr_t>(window), reinterpret_cast<intptr_t>(&dirty), 0, 0},
                        "Present rectangles, window and dirty region identity");
                }
            }
            D3DPRESENT_PARAMETERS parameters{};
            events.clear();
            resetObservations.clear();
            if (mode == L"throw") SetEnvironmentVariableW(L"MMDFACADE_TEST_THROW", L"1");
            if (mode == L"post-throw") SetEnvironmentVariableW(L"MMDFACADE_TEST_POST_THROW", L"1");
            if (mode == L"stop") stopInReset = true;
            const auto result = legacy_mmd_plugin::ResetDevice(&device, &parameters);
            Check(result == D3DERR_DEVICELOST, "PostReset must not hide device failure");
            if (mode == L"throw") {
                Check(Count(21) == 1 && Count(23) == 1 && !Count(22) && Count(25) == 1,
                    "throw must destroy before unload, without post callback");
                SetEnvironmentVariableW(L"MMDFACADE_TEST_THROW", nullptr);
            } else {
                const auto before = std::find(events.begin(), events.end(), 21);
                const auto actual = std::find(events.begin(), events.end(), 25);
                const auto after = std::find(events.begin(), events.end(), 22);
                Check(before < actual && (mode == L"stop" || !resetHasPost ? after == events.end() : actual < after),
                    "pre / actual Reset / post order, no post callback after stop request");
                if (mode != L"stop" && resetHasPost) Check(observedResult == result && observedParameters == &parameters,
                    "post result and parameter identity");
            }
            Check(Count(100) == (mode == L"stop" ? 0 : 1) && Count(101) == (mode == L"stop" ? 0 : 1),
                "inherited ABI 3/4 Reset and PostReset are dispatched");
            const bool hasResetPeer = mode == L"peer" || mode == L"array";
            Check(Count(102) == int(hasResetPeer) && Count(103) == int(hasResetPeer),
                "peer and array objects receive Reset and PostReset exactly once");
            Check(Count(25) == 1, "native Reset is executed exactly once");
            for (const auto event : {100, 101, 102, 103}) {
                const auto callback = std::find(events.begin(), events.end(), event);
                if (callback == events.end()) continue;
                const auto native = std::find(events.begin(), events.end(), 25);
                Check(event % 2 ? native < callback : callback < native,
                    "inherited and array callbacks surround native Reset");
            }
            for (const auto& item : resetObservations)
                Check(item.parameters == &parameters && ((item.event % 2) == 0 || item.result == result),
                    "each observer sees actual HRESULT and shared parameter identity");
            Check(PostMessageW(window, retiredMessage + 3, 0, 0) != FALSE, "queue message before retirement");
            legacy_mmd_plugin::Stop();
            Check(!messages.mouseHook && !messages.keyboardHook, "both input hooks uninstalled after stop");
            Check(!getHostWindow(), "public window cleared after host stop");
            Check(!findPlugin("ABI 3 regression observer"), "stopped object is not discoverable");
            SetEnvironmentVariableW(L"MMDFACADE_TEST_POST_THROW", nullptr);
            Check(Count(23) == 1 && Count(33) == 1 && Count(34) == 1, "exactly once reset destruction / observer stop / destruction");
            Check(Count(43) == 1, "worker requests are revoked before plugin stop joins them");
            if (mode == L"peer" || mode == L"array") Check(Count(46) == 1 && Count(47) == 1 &&
                !findPlugin("ABI 3 peer observer") && !GetModuleHandleW(L"observer-peer.dll"),
                "peer object is stopped, destroyed and undiscoverable after unload");
            const auto stoppedCount = events.size();
            SendMessageW(window, WM_SHOWWINDOW, FALSE, 0);
            MSG afterStop{}; afterStop.hwnd = window; afterStop.message = kQueueProbe; afterStop.wParam = 0x4d4d53;
            CallMsgFilterW(&afterStop, MSGF_MENU);
            Check(PostMessageW(window, kQueueProbe, 0x4d4d53, 1) != FALSE &&
                  PeekMessageW(&posted, window, kQueueProbe, kQueueProbe, PM_REMOVE) && posted.message == kQueueProbe,
                  "retrieval hook removed after stop");
            Check(events.size() == stoppedCount, "observer called after stop");
            Check(!GetModuleHandleW(L"reset.dll") && !GetModuleHandleW(L"observer.dll") &&
                !GetModuleHandleW(L"MMDPlugin.dll"), "legacy DLLs did not unload");
            Check(GetModuleHandleW(L"MMDFacade.dll") == facade, "native services retain the shared Facade");
            if (mode == L"enabled" || mode == L"array") {
                for (int method = 0; method < 5; ++method) {
                    events.clear(); legacy_mmd_plugin::Start(app.get()); messages.Verify(); events.clear();
                    stopInNativeRender = true;
                    Check(renderCall(method) == D3DERR_DEVICELOST, "stop during native operation preserves result");
                    stopInNativeRender = false;
                    Check(renderNativeFrameAlive && Count(34) == 1 && !Count(211 + method * 2),
                        "native operation retains plugin until return and suppresses post after stop");
                    legacy_mmd_plugin::Stop();
                    Check(Count(23) == 1 && Count(34) == 1, "native stop destroys once");
                }
                events.clear(); legacy_mmd_plugin::Start(app.get()); messages.Verify(); events.clear();
                reenterRenderDevice = &device;
                Check(renderCall(0) == D3DERR_DEVICELOST, "outer render survives callback reentry");
                reenterRenderDevice = nullptr;
                Check(Count(230) == 1 && Count(231) == 1 && !Count(202) && !Count(212) && !Count(222),
                    "reentrant native call runs once without recursively dispatching plugins");
                legacy_mmd_plugin::Stop();
                for (int selected = 210; selected <= 219; ++selected) for (bool stop : {false, true}) {
                    events.clear(); renderFrameAlive = renderNativeFrameAlive = false;
                    legacy_mmd_plugin::Start(app.get()); messages.Verify(); events.clear();
                    if (stop) stopInRender = selected;
                    else SetEnvironmentVariableW(L"MMDFACADE_TEST_RENDER_THROW", std::to_wstring(selected).c_str());
                    Check(renderCall((selected - 210) / 2) == D3DERR_DEVICELOST, "render failure/stop preserves native result");
                    stopInRender = 0; SetEnvironmentVariableW(L"MMDFACADE_TEST_RENDER_THROW", nullptr);
                    Check(renderNativeFrameAlive && Count(34) == 1,
                        "retiring observer lives through native call then is destroyed once");
                    if (stop) Check(renderFrameAlive, "stop does not destroy the executing render callback");
                    Check(Count(230 + (selected - 210) / 2) == 1, "render retirement preserves exactly one native call");
                    if (!(selected % 2)) Check(!Count(selected + 1), "retired pre callback has no post callback");
                    if (mode == L"array") Check(!Count(selected + 10) && Count(47) == 1 && Count(49) == 1,
                        "render failure/stop retires the entire array without calling later object");
                    legacy_mmd_plugin::Stop();
                    Check(Count(23) == 1 && Count(33) == 1 && !GetModuleHandleW(L"observer.dll"),
                        "render retirement completes all package teardown once");
                }
                for (int resetCase = 0; resetCase < 4; ++resetCase) {
                    events.clear(); resetObservations.clear(); observerResetFrameAlive = false;
                    legacy_mmd_plugin::Start(app.get());
                    messages.Verify();
                    events.clear();
                    const wchar_t* flag = resetCase == 0 ? L"MMDFACADE_TEST_OBSERVER_RESET_THROW" :
                        resetCase == 1 ? L"MMDFACADE_TEST_OBSERVER_POST_RESET_THROW" : nullptr;
                    if (flag) SetEnvironmentVariableW(flag, L"1");
                    stopInObserverReset = resetCase == 2 ? 100 : resetCase == 3 ? 101 : 0;
                    Check(legacy_mmd_plugin::ResetDevice(&device, &parameters) == D3DERR_DEVICELOST,
                        "observer failure/stop preserves device HRESULT");
                    Check(Count(25) == 1, "failure/stop does not skip or duplicate native Reset");
                    if (flag) SetEnvironmentVariableW(flag, nullptr);
                    stopInObserverReset = 0;
                    Check(Count(100) == 1 && Count(101) == (resetCase == 0 || resetCase == 2 ? 0 : 1),
                        "observer pre failure/stop suppresses post callback");
                    Check(Count(102) == (mode == L"array" && (resetCase == 1 || resetCase == 3) ? 1 : 0) && !Count(103),
                        "retiring array does not call remaining objects");
                    if (resetCase >= 2) Check(observerResetFrameAlive, "stop keeps active callback DLL and objects alive");
                    legacy_mmd_plugin::Stop();
                    Check(Count(23) == 1 && Count(33) == 1 && Count(34) == 1,
                        "reset failure/stop destroys each package once");
                    if (mode == L"array") Check(Count(46) == 1 && Count(47) == 1 && Count(49) == 1,
                        "reset failure/stop destroys entire array once");
                    Check(!GetModuleHandleW(L"observer.dll") && !GetModuleHandleW(L"reset.dll"),
                        "reset failure/stop unloads modules");
                }
            }
            if (mode == L"array") {
                Check(Count(49) == 1, "one paired array destruction");
                for (const auto flag : {L"MMDFACADE_TEST_PEER_THROW", L"MMDFACADE_TEST_ARRAY_COUNT", L"MMDFACADE_TEST_ARRAY_NULL"}) {
                    events.clear(); messages.count = 0;
                    const bool startFailure = wcscmp(flag, L"MMDFACADE_TEST_PEER_THROW") == 0;
                    const bool nullArray = wcscmp(flag, L"MMDFACADE_TEST_ARRAY_NULL") == 0;
                    messages.expected = startFailure ? L"插件启动回调失败。" : L"旧版 MMDPlugin 返回了无效的对象数组。";
                    SetEnvironmentVariableW(flag, L"1");
                    legacy_mmd_plugin::Start(app.get());
                    SetEnvironmentVariableW(flag, nullptr);
                    messages.Verify();
                    Check(Count(50) == 1 && Count(49) == (nullArray ? 0 : 1), "failed array has exactly one paired cleanup");
                    Check(Count(33) == (startFailure ? 1 : 0) && Count(46) == (startFailure ? 1 : 0),
                          "only attempted starts receive stop, including the throwing object");
                    Check(!findPlugin("ABI 3 regression observer") && !findPlugin("ABI 3 peer observer") &&
                          !GetModuleHandleW(L"observer.dll"), "failed array is not retained in object lookup");
                    legacy_mmd_plugin::Stop();
                }
            }
            if (mode == L"peer" || mode == L"array") {
                events.clear(); messages.count = 0; messages.expected = nullptr;
                nestedFrameAlive = false;
                legacy_mmd_plugin::Start(app.get());
                messages.Verify();
                events.clear();
                Check(SendMessageW(window, kWindowProbe, 0x4d4d53, 7) == LRESULT(0x123456789abcdefLL) &&
                      nestedFrameAlive && Count(52) == 2 && Count(33) == 1 && Count(34) == 1,
                      "nested exception retains the active frame in multi-object installations");
                if (mode == L"array") {
                    Check(Count(46) == 1 && Count(47) == 1 && Count(49) == 1 && Count(55) == 0,
                          "array retirement revokes every object then destroys the array once after unwind");
                } else {
                    Check(Count(46) == 0 && Count(47) == 0 && Count(55) == 2 && findPlugin("ABI 3 peer observer"),
                          "unrelated package continues nested dispatch while failed package is pending retirement");
                }
                legacy_mmd_plugin::Stop();
            }
            if (mode == L"enabled" || mode == L"title-stop" || mode == L"window-stop" || mode == L"window-throw" ||
                mode == L"queue-stop" || mode == L"queue-throw" || mode == L"filter-stop" || mode == L"filter-throw" ||
                mode == L"mouse-stop" || mode == L"mouse-throw" || mode == L"key-stop" || mode == L"key-throw" ||
                mode == L"nested-stop" || mode == L"nested-throw" || mode == L"cwp-stop" || mode == L"cwp-throw") {
                parameters = {};
                parameters.Windowed = TRUE;
                parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
                parameters.hDeviceWindow = window;
                if (privateDesktop) {
                    IDirect3D9Ex* extended = nullptr;
                    Check(SUCCEEDED(Direct3DCreate9Ex(D3D_SDK_VERSION, &extended)), "Direct3DCreate9Ex");
                    d3d = extended;
                    parameters.BackBufferWidth = 320;
                    parameters.BackBufferHeight = 240;
                    parameters.BackBufferFormat = D3DFMT_A8R8G8B8;
                    parameters.BackBufferCount = 1;
                    IDirect3DDevice9Ex* deviceEx = nullptr;
                    Check(SUCCEEDED(extended->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                        D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, nullptr, &deviceEx)), "real D3D9Ex device creation");
                    real = deviceEx;
                } else {
                    d3d = Direct3DCreate9(D3D_SDK_VERSION);
                    Check(d3d != nullptr, "Direct3DCreate9");
                    Check(SUCCEEDED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window,
                        D3DCREATE_SOFTWARE_VERTEXPROCESSING, &parameters, &real)), "real D3D9 device creation");
                }
                renderer->device = real;
                events.clear();
                legacy_mmd_plugin::Start(app.get());
                messages.Verify();
                Check(createdDevice == real && Count(20) == 1, "real device borrowed by factory");
                Check(allocatedMessage != retiredMessage, "restart must not reuse a queued message ID");
                const auto beforeStale = events.size();
                SendMessageW(window, retiredMessage, 0, 0);
                SendMessageW(window, retiredMessage + 3, 0, 0);
                SendMessageW(window, WM_COMMAND, retiredMessage, 0);
                while (PeekMessageW(&posted, window, retiredMessage, retiredMessage + 3, PM_REMOVE)) DispatchMessageW(&posted);
                Check(events.size() == beforeStale, "retired messages do not change owners after restart");
                events.clear();
                const auto reset = legacy_mmd_plugin::ResetDevice(real, &parameters);
                const std::vector<int> resetOrder = resetHasPost ? std::vector<int>{21,100,22,101} : std::vector<int>{21,100,101};
                Check(SUCCEEDED(reset) && events == resetOrder && (!resetHasPost || observedResult == reset),
                    "real D3D9 Reset callback pair");
                events.clear(); renderObservations.clear();
                Check(SUCCEEDED(legacy_mmd_plugin::Clear(real, 0, nullptr, D3DCLEAR_TARGET, 0xff123456, 1.0f, 0)), "real Clear with inherited callbacks");
                Check(SUCCEEDED(legacy_mmd_plugin::BeginScene(real)), "real BeginScene with inherited callbacks");
                Check(SUCCEEDED(legacy_mmd_plugin::EndScene(real)), "real EndScene with inherited callbacks");
                Check(Count(200) == 1 && Count(210) == 1 && Count(211) == 1 && Count(201) == int(resetHasPost) &&
                      Count(202) == 1 && Count(212) == 1 && Count(213) == 1 && Count(203) == int(resetHasPost),
                    "real scene pre/post callbacks and ABI1 boundary");
                const auto presented = legacy_mmd_plugin::Present(real, nullptr, nullptr, window, nullptr);
                Check(SUCCEEDED(presented), "real Present with inherited callbacks");
                Check(Count(206) == 1 && Count(216) == 1 && Count(217) == 1 && Count(207) == int(resetHasPost) &&
                      Count(208) == 1 && Count(218) == 1 && Count(219) == 1 && Count(209) == int(resetHasPost),
                    "real Clear/Present callbacks and ABI1 boundary");
                if (mode == L"title-stop") {
                    stopInTitle = true;
                    Check(!findPlugin("ABI 3 regression observer"), "stop in title must not return a retired object");
                    Check(!getHostWindow() && Count(33) == 1 && Count(34) == 1,
                          "stop in title is deferred until callback returns then destroys exactly once");
                    stopInTitle = false;
                }
                if (mode == L"window-stop" || mode == L"window-throw") {
                    stopInWindow = mode == L"window-stop";
                    const auto expected = stopInWindow ? LRESULT(0x123456789abcdefLL) : LRESULT(0x13579abcdefLL);
                    Check(SendMessageW(window, kWindowProbe, 0x4d4d53, stopInWindow ? 3 : 4) == expected,
                          "stop preserves a handled result; exception falls through to the host");
                    Check(!findPlugin("ABI 3 regression observer") && Count(33) == 1 && Count(34) == 1,
                          "window callback retirement happens once after callback returns");
                    if (stopInWindow) Check(!getHostWindow(), "deferred host stop completed");
                    stopInWindow = false;
                }
                if (mode == L"queue-stop" || mode == L"queue-throw" || mode == L"filter-stop" || mode == L"filter-throw") {
                    const bool filter = mode.rfind(L"filter-", 0) == 0;
                    stopInMessage = mode == L"queue-stop" || mode == L"filter-stop";
                    MSG message{}; message.hwnd = window; message.message = kQueueProbe;
                    message.wParam = 0x4d4d53; message.lParam = stopInMessage ? 3 : 4;
                    if (filter) { CallMsgFilterW(&message, MSGF_DIALOGBOX); message = lastFilterMessage; }
                    else {
                        Check(PostMessageW(window, message.message, message.wParam, message.lParam) != FALSE, "queue retiring probe");
                        Check(PeekMessageW(&message, window, kQueueProbe, kQueueProbe, PM_REMOVE) != FALSE, "retrieve retiring probe");
                    }
                    Check(message.message == kQueueProbe && message.wParam == 0x4d4d53 &&
                          message.lParam == (stopInMessage ? 3 : 4), "failed hook rolls back only its message mutation");
                    Check(!findPlugin("ABI 3 regression observer") && Count(33) == 1 && Count(34) == 1 &&
                          !GetModuleHandleW(L"observer.dll"), "hook retirement destroys and unloads once");
                    if (stopInMessage) {
                        Check(!getHostWindow() && Count(66) == 1 &&
                              std::find(events.begin(), events.end(), 66) < std::find(events.begin(), events.end(), 33),
                              "host stop waits until message callback returns");
                    }
                    stopInMessage = false;
                }
                if (mode == L"mouse-stop" || mode == L"mouse-throw" || mode == L"key-stop" || mode == L"key-throw") {
                    const bool mouse = mode.rfind(L"mouse-", 0) == 0;
                    stopInInput = mode == L"mouse-stop" || mode == L"key-stop";
                    MOUSEHOOKSTRUCT data{}; data.pt = {10, 20}; data.hwnd = window;
                    data.dwExtraInfo = 0x4d4d53; data.wHitTestCode = stopInInput ? 3 : 4;
                    messages.Input(mouse, HC_ACTION, mouse ? WM_MOUSEMOVE : VK_F24,
                                   mouse ? reinterpret_cast<LPARAM>(&data) : LPARAM(stopInInput ? 3 : 4));
                    Check(data.pt.x == 10 && data.pt.y == 20, "failed mouse callback restores its input mutation");
                    Check(!findPlugin("ABI 3 regression observer") && Count(33) == 1 && Count(34) == 1 &&
                          !GetModuleHandleW(L"observer.dll"), "input callback cleanup destroys and unloads once");
                    if (stopInInput) Check(!getHostWindow() && !messages.mouseHook && !messages.keyboardHook && Count(76) == 1 &&
                        std::find(events.begin(), events.end(), 76) < std::find(events.begin(), events.end(), 33),
                        "input callback returns before deferred host stop and hook removal");
                    if (!stopInInput) {
                        Check(getHostWindow() == window && GetModuleHandleW(L"reset.dll") &&
                              std::none_of(messages.installed.begin(), messages.installed.end(), [](HHOOK h) { return h; }),
                              "last observer failure removes all five hooks and keeps the device client");
                        events.clear();
                        const auto order = resetHasPost ? std::vector<int>{21, 22} : std::vector<int>{21};
                        Check(SUCCEEDED(legacy_mmd_plugin::ResetDevice(real, &parameters)) && events == order,
                              "device callbacks survive the last observer failure");
                    }
                    stopInInput = false;
                }
                if (mode == L"nested-stop" || mode == L"nested-throw") {
                    stopInWindow = mode == L"nested-stop";
                    Check(SendMessageW(window, kWindowProbe, 0x4d4d53, stopInWindow ? 8 : 7) == LRESULT(0x123456789abcdefLL),
                          "outer callback returns normally after nested stop or exception");
                    Check(nestedFrameAlive && Count(78) == 1 && Count(52) == 2 && Count(33) == 1 && Count(34) == 1 &&
                          std::find(events.begin(), events.end(), 78) < std::find(events.begin(), events.end(), 33) &&
                          !GetModuleHandleW(L"observer.dll"), "retirement waits for outermost callback and revokes new dispatch immediately");
                    if (stopInWindow) Check(!getHostWindow(), "nested stop completes after the outer frame");
                    stopInWindow = false;
                }
                if (mode == L"cwp-stop" || mode == L"cwp-throw") {
                    stopInObserver = mode == L"cwp-stop";
                    const auto beforeHost = Count(83);
                    Check(SendMessageW(window, kObserverProbe, WPARAM(0x123456789abcdefLL), stopInObserver ? 3 : 4) == -1 &&
                          Count(83) == beforeHost + 1, "CWP retirement still delivers the original message to the window");
                    Check(Count(33) == 1 && Count(34) == 1 && !GetModuleHandleW(L"observer.dll"),
                          "actual CWP hook stop/exception cleans up once before target dispatch");
                    if (stopInObserver) Check(!getHostWindow() && Count(89) == 1 &&
                        std::find(events.begin(), events.end(), 89) < std::find(events.begin(), events.end(), 33),
                        "observer callback returns before deferred stop");
                    stopInObserver = false;
                }
                legacy_mmd_plugin::Stop();
                real->Release(); real = nullptr;
                d3d->Release(); d3d = nullptr;
            }
        }
        plugins::Shutdown();
        Check(!GetModuleHandleW(L"MMDFacade.dll"), "release Facade on native service shutdown");
        if (mode == L"device-only") {
            messages.VerifyObserverHooks(0);
            std::printf("PASS device-only ABI %d without observer hooks\n", resetHasPost ? 2 : 1);
        }
        renderer->device = nullptr;
        app->Renderer() = nullptr;
        app->MainWindow() = nullptr;
        UnhookWindowsHookEx(filterTail); filterTail = nullptr;
        DestroyWindow(window); window = nullptr;
        std::puts("PASS MMDFacade callback lifecycle");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        legacy_mmd_plugin::Stop();
        plugins::Shutdown();
        if (renderer) renderer->device = nullptr;
        if (app) { app->Renderer() = nullptr; app->MainWindow() = nullptr; }
        if (real) real->Release();
        if (d3d) d3d->Release();
        if (filterTail) UnhookWindowsHookEx(filterTail);
        if (window) DestroyWindow(window);
        return 1;
    }
}
