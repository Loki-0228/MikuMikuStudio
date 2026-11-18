#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/legacy_effect_callbacks.hpp"
#include "../../src/legacy_mmhack/tests/device_probe_base.hpp"
#include <d3dx9.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace mikumikustudio;
using namespace mikumikustudio::legacy_mmd_plugin;
namespace {
std::vector<int> events;
std::wstring mode;
EffectFileArguments replacement{}, observedPre{}, observedPost{};
bool realCompiler = false, extendedCompiler = false;
std::atomic<bool> methodEntered{false}, methodResume{false};
bool nestedCompile = false, insideNestedCompile = false;
decltype(&D3DXCreateEffectFromFileExW) nestedEntry = nullptr;
HRESULT nestedResult = E_FAIL;
HRESULT observedResult = S_OK;
using FileCompiler = decltype(&D3DXCreateEffectCompilerFromFileW);
FileCompiler originalCompiler = nullptr;
unsigned compilerCalls = 0;
HWND compilerPumpWindow = nullptr;
bool pumpCompilerWindow = false, compileFromWindow = false;
IDirect3DDevice9* windowCompileDevice = nullptr;
HRESULT WINAPI CountCompiler(LPCWSTR path, const D3DXMACRO* macros,
        ID3DXInclude* include, DWORD flags, ID3DXEffectCompiler** effect, ID3DXBuffer** errors) {
    ++compilerCalls;
    if (pumpCompilerWindow) {
        pumpCompilerWindow = false;
        SendMessageW(compilerPumpWindow, WM_USER + 0x71, WPARAM(0x4d4d53), 1);
    }
    return originalCompiler(path, macros, include, flags, effect, errors);
}
int Count(int id) { return int(std::count(events.begin(), events.end(), id)); }
void Check(bool condition, const char* text) { if (!condition) throw std::runtime_error(text); }
struct IncludeProbe final : ID3DXInclude {
    IDirect3DDevice9* device;
    decltype(&D3DXCreateEffectFromFileExW) compile;
    unsigned opened = 0, closed = 0, included = 0;
    bool good = true, rejectOpen = false;
    const char contents[18] = "float included;\n";
    const char rootContents[64] = "#include \"probe.fxh\"\ntechnique Test { pass P {} }";
    IncludeProbe(IDirect3DDevice9* d, decltype(compile) c) : device(d), compile(c) {}
    void Nested() {
        const int beforePre = Count(90), beforePost = Count(91);
        ID3DXEffect* effect = nullptr;
        ID3DXBuffer* errors = nullptr;
        const auto hr = compile(device, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &effect, &errors);
        std::printf("include nested hr=%08lX callbacks=%d/%d effect=%d\n", static_cast<unsigned long>(hr),
            Count(90) - beforePre, Count(91) - beforePost, effect != nullptr);
        good &= SUCCEEDED(hr) && effect && effect->GetTechniqueByName("Test") &&
            Count(90) == beforePre + 1 && Count(91) == beforePost + 1;
        if (errors) errors->Release();
        if (effect) effect->Release();
    }
    HRESULT STDMETHODCALLTYPE Open(D3DXINCLUDE_TYPE type, LPCSTR name, LPCVOID parent, LPCVOID* data, UINT* bytes) override {
        ++opened;
        std::printf("include Open kind=%u name=%s parent=%p root=%p\n", unsigned(type), name, parent, rootContents);
        const bool root = std::strcmp(name, "include-outer.fx") == 0;
        if (!root) ++included;
        good &= type == D3DXINC_LOCAL && (root || std::strcmp(name, "probe.fxh") == 0);
        // The compiler's parent pointer can be null or compiler-owned. The
        // proxy must forward it unchanged, not substitute our source pointer.
        Nested();
        if (rejectOpen) { *data = nullptr; *bytes = 0; return E_ACCESSDENIED; }
        *data = root ? rootContents : contents;
        *bytes = UINT(std::strlen(static_cast<const char*>(*data)));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Close(LPCVOID data) override {
        ++closed;
        good &= data == contents || data == rootContents;
        Nested();
        return S_OK;
    }
};
bool Same(const EffectFileArguments& a, const EffectFileArguments& b) {
    return a.device == b.device && a.filename == b.filename && a.macros == b.macros &&
        a.include == b.include && a.skipConstants == b.skipConstants && a.flags == b.flags &&
        a.pool == b.pool && a.effect == b.effect && a.errors == b.errors;
}
HRESULT Body(EffectFileArguments& a, void* context) {
    Check(GetLastError() == 111, "pre callback must preserve incoming last error");
    Check(GetModuleHandleW(L"observer.dll") != nullptr && Count(34) == 0,
        "parameter-owning DLL survives compiler after pre stop/throw");
    auto expected = *static_cast<EffectFileArguments*>(context);
    if (mode != L"pre-throw") {
        expected = replacement;
        Check(wcscmp(a.filename, L"callback-rewrite.fx") == 0, "DLL-owned rewritten filename remains valid");
        expected.filename = a.filename;
        if (mode == L"array") expected.flags |= 8;
    }
    Check(Same(a, expected), "all nine reference arguments reach compiler, or roll back on exception");
    events.push_back(96);
    SetLastError(222);
    return E_ACCESSDENIED;
}
}
extern "C" __declspec(dllexport) void __cdecl MMSFacadeTestEvent(int value, HRESULT result, const void* pointer) {
    events.push_back(value);
    if (value == 97 && result == 2) Stop();
    if (value == 98) {
        methodEntered.store(true);
        while (!methodResume.load()) Sleep(1);
    }
    if (value == 52 && compileFromWindow) {
        compileFromWindow = false;
        ID3DXEffect* effect = nullptr;
        ID3DXBuffer* errors = nullptr;
        nestedResult = nestedEntry(windowCompileDevice, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &effect, &errors);
        if (!effect || !effect->GetTechniqueByName("Test")) nestedResult = E_FAIL;
        if (errors) errors->Release();
        if (effect) effect->Release();
    }
    if (value == 90) {
        auto& frame = *const_cast<EffectFileArguments*>(static_cast<const EffectFileArguments*>(pointer));
        observedPre = frame;
        if (realCompiler) frame.skipConstants = extendedCompiler ? "unused" : nullptr;
        else frame = replacement;
        if (nestedCompile && !insideNestedCompile) {
            insideNestedCompile = true;
            ID3DXEffect* nestedEffect = nullptr;
            ID3DXBuffer* nestedErrors = nullptr;
            nestedResult = nestedEntry(frame.device, L"missing-nested.fx", nullptr, nullptr,
                nullptr, 0, nullptr, &nestedEffect, &nestedErrors);
            if (nestedErrors) nestedErrors->Release();
            if (!nestedEffect || !nestedEffect->GetTechniqueByName("Test")) nestedResult = E_FAIL;
            if (nestedEffect) nestedEffect->Release();
            insideNestedCompile = false;
        }
        if (mode == L"pre-stop") Stop();
    }
    if (value == 91) {
        observedPost = *static_cast<const EffectFileArguments*>(pointer);
        observedResult = result;
        if (mode == L"post-stop") Stop();
    }
    SetLastError(999);
}
int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::wcscmp(argv[1], L"native-include") == 0) {
        // A separate baseline process: no legacy host and no MinHook setup.
        const auto hwnd = CreateWindowW(L"STATIC", L"Native include baseline", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        auto* native = Direct3DCreate9(D3D_SDK_VERSION);
        D3DPRESENT_PARAMETERS parameters{};
        parameters.Windowed = TRUE; parameters.SwapEffect = D3DSWAPEFFECT_DISCARD; parameters.hDeviceWindow = hwnd;
        IDirect3DDevice9* dev = nullptr;
        if (!native || FAILED(native->CreateDevice(0, D3DDEVTYPE_HAL, hwnd,
                D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &parameters, &dev))) return 2;
        std::ofstream("callback-rewrite.fx") << "float unused; technique Test { pass P {} }";
        IncludeProbe include(dev, &D3DXCreateEffectFromFileExW);
        ID3DXEffect* effect = nullptr;
        ID3DXBuffer* errors = nullptr;
        const auto result = D3DXCreateEffectFromFileExW(dev, L"include-outer.fx", nullptr, &include,
            nullptr, 0, nullptr, &effect, &errors);
        std::printf("native include result=%08lX opened=%u closed=%u\n", static_cast<unsigned long>(result), include.opened, include.closed);
        if (errors) errors->Release();
        if (effect) effect->Release();
        dev->Release(); native->Release(); DestroyWindow(hwnd);
        return SUCCEEDED(result) ? 0 : 1;
    }
    HWND window = nullptr;
    auto app = std::make_unique<MMDApp>();
    auto renderer = std::make_unique<D3DRenderer>();
    mme_re::mmhack::test::DeviceProbeBase device;
    IDirect3D9* d3d = nullptr;
    IDirect3DDevice9* real = nullptr;
    HMODULE olderCompiler = nullptr;
    try {
        mode = argc > 1 ? argv[1] : L"effect";
        window = CreateWindowW(L"STATIC", L"Effect callback test", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(window != nullptr, "hidden host window");
        app->MainWindow() = window; app->Renderer() = renderer.get(); renderer->device = &device;
        olderCompiler = LoadLibraryW(L"d3dx9_32.dll");
        Check(olderCompiler != nullptr, "load D3DX32 alongside imported D3DX43");
        // Obtain addresses before the host installs hooks, like a plugin that
        // caches compiler pointers during DLL initialization.
        const auto olderFile = reinterpret_cast<decltype(&D3DXCreateEffectFromFileW)>(
            GetProcAddress(olderCompiler, "D3DXCreateEffectFromFileW"));
        const auto olderExtended = reinterpret_cast<decltype(&D3DXCreateEffectFromFileExW)>(
            GetProcAddress(olderCompiler, "D3DXCreateEffectFromFileExW"));
        Check(olderFile && olderExtended, "D3DX32 W/ExW exports");
        Start(app.get());
        Check(Count(31) == 1, "ABI4 fixture starts");
        D3DXMACRO macros[]{{"test", "1"}, {nullptr, nullptr}};
        ID3DXEffect* output = nullptr;
        ID3DXBuffer* errors = nullptr;
        EffectFileArguments arguments{&device, L"original.fx", nullptr, nullptr, nullptr, 1, nullptr, &output, &errors};
        const auto original = arguments;
        replacement = {reinterpret_cast<IDirect3DDevice9*>(0x1111), nullptr, macros,
            reinterpret_cast<ID3DXInclude*>(0x2222), "skip", 4,
            reinterpret_cast<ID3DXEffectPool*>(0x3333), nullptr, nullptr};
        events.clear();
        SetLastError(111);
        const auto result = CompileEffectFile(arguments, Body, const_cast<EffectFileArguments*>(&original));
        Check(GetLastError() == 222, "compiler last error survives post callbacks and teardown");
        Check(Count(90) == 1 && Count(92) == 1 && Count(96) == 1 && Same(observedPre, original),
            "pre callback receives original frame once before compiler");
        const bool preRetired = mode == L"pre-throw" || mode == L"pre-stop";
        const bool retired = preRetired || mode == L"post-throw" || mode == L"post-stop";
        Check(Count(91) == (preRetired ? 0 : 1), "post skipped for retired package");
        if (!preRetired) Check(observedResult == E_ACCESSDENIED && Same(observedPost, arguments),
            "post callback receives real result and rewritten arguments");
        Check(result == (preRetired || mode == L"post-throw" ? E_ACCESSDENIED : mode == L"array" ? S_OK : S_FALSE),
            "post result mutation and exception rollback");
        if (mode == L"array") Check(Count(93) == 1 && Count(94) == 1 &&
            std::find(events.begin(), events.end(), 92) < std::find(events.begin(), events.end(), 93) &&
            std::find(events.begin(), events.end(), 95) < std::find(events.begin(), events.end(), 94),
            "array callbacks run in object order before and after compiler");
        if (retired) Check(Count(33) == 1 && Count(34) == 1 && !GetModuleHandleW(L"observer.dll") &&
            std::find(events.begin(), events.end(), 96) < std::find(events.begin(), events.end(), 34),
            "retire exactly once after compiler returns");
        if (!retired) {
            // Exercise the production MME compiler/cache body with actual D3DX
            // objects. This does not simulate a full MMEffect render session.
            std::ofstream("callback-rewrite.fx") << "float unused; technique Test { pass P {} }";
            d3d = Direct3DCreate9(D3D_SDK_VERSION);
            Check(d3d != nullptr, "real D3D9 factory");
            D3DPRESENT_PARAMETERS parameters{};
            parameters.Windowed = TRUE; parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
            parameters.hDeviceWindow = window;
            Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED,
                &parameters, &real)), "real D3D9 device");
            const auto compiler = LoadLibraryW(L"d3dx9_43.dll");
            const auto create = compiler ? GetProcAddress(compiler, "D3DXCreateEffectFromFileW") : nullptr;
            Check(create != nullptr, "real D3DX43 compiler");
            const auto extended = reinterpret_cast<decltype(&D3DXCreateEffectFromFileExW)>(
                GetProcAddress(compiler, "D3DXCreateEffectFromFileExW"));
            Check(extended != nullptr, "real ExW entry");
            const auto parse = GetProcAddress(compiler, "D3DXCreateEffectCompilerFromFileW");
            Check(parse != nullptr, "real D3DX file parser");
            const auto initialized = MH_Initialize();
            Check(initialized == MH_OK || initialized == MH_ERROR_ALREADY_INITIALIZED, "compiler call probe initialization");
            Check(MH_CreateHook(reinterpret_cast<void*>(parse), CountCompiler,
                reinterpret_cast<void**>(&originalCompiler)) == MH_OK &&
                MH_EnableHook(reinterpret_cast<void*>(parse)) == MH_OK, "count real file compiler calls");
            realCompiler = true;
            for (int iteration = 0; iteration < 7; ++iteration) {
                extendedCompiler = iteration == 2;
                events.clear(); output = nullptr; errors = nullptr;
                EffectFileArguments frame{real, L"missing-original.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors};
                HRESULT hr;
                if (iteration < 3) hr = CompileLegacyEffectFile(frame, reinterpret_cast<void*>(create));
                else if (iteration == 3) hr = reinterpret_cast<decltype(&D3DXCreateEffectFromFileW)>(create)(
                    real, frame.filename, nullptr, nullptr, 0, nullptr, &output, &errors);
                else if (iteration == 4) hr = extended(real, frame.filename, nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
                else if (iteration == 5) hr = D3DXCreateEffectFromFileW(real, frame.filename, nullptr, nullptr, 0, nullptr, &output, &errors);
                else hr = D3DXCreateEffectFromFileExW(real, frame.filename, nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
                if (errors) errors->Release();
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && Count(90) == 1 && Count(91) == 1,
                    "cache, dynamic and static W/ExW paths each produce one callback pair and usable effect");
                output->Release(); output = nullptr;
                if (iteration == 0) Check(compilerCalls == 1, "first compile calls native file compiler");
                if (iteration == 1) Check(compilerCalls == 1, "cache hit keeps callbacks but avoids native file compiler");
            }
            events.clear(); output = nullptr; errors = nullptr;
            for (int i = 0; i < 2; ++i) {
                events.clear(); output = nullptr; errors = nullptr;
                const auto hr = i ? olderExtended(real, L"missing-original.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors)
                                  : olderFile(real, L"missing-original.fx", nullptr, nullptr, 0, nullptr, &output, &errors);
                if (errors) errors->Release();
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && Count(90) == 1 && Count(91) == 1,
                    "pre-captured D3DX32 pointers dispatch once alongside D3DX43");
                output->Release(); output = nullptr;
            }
            events.clear(); output = nullptr; errors = nullptr;
            SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", L"9");
            std::ofstream("include-outer.fx") << "#include \"probe.fxh\"\ntechnique Test { pass P {} }";
            for (int route = 0; route < 3; ++route) {
                events.clear(); output = nullptr; errors = nullptr;
                // Native D3DX43 itself faults when its parser is recursively
                // re-entered from a child include (native-include baseline).
                // Use the other loaded compiler to validate host dispatch
                // without replacing or masking that native limitation.
                IncludeProbe include(real, route == 1 ? extended : olderExtended);
                EffectFileArguments frame{real, L"include-outer.fx", nullptr, &include, nullptr, 0, nullptr, &output, &errors};
                const auto hr = route == 0 ? extended(real, frame.filename, nullptr, &include, nullptr, 0, nullptr, &output, &errors)
                    : route == 1 ? olderFile(real, frame.filename, nullptr, &include, 0, nullptr, &output, &errors)
                    : CompileLegacyEffectFile(frame, reinterpret_cast<void*>(create));
                if (errors) errors->Release();
                std::printf("include route=%d hr=%08lX open=%u close=%u callbacks=%d/%d good=%d identity=%d\n", route,
                    static_cast<unsigned long>(hr), include.opened, include.closed, Count(90), Count(91), include.good,
                    observedPost.include == &include);
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && include.good &&
                    include.included >= 1 && include.opened == include.closed &&
                    Count(90) == 1 + int(include.opened + include.closed) && Count(91) == Count(90) && observedPost.include == &include,
                    "custom include Open/Close nested compilations each dispatch, retaining original include identity");
                output->Release(); output = nullptr;
            }
            events.clear(); output = nullptr; errors = nullptr;
            IncludeProbe failingInclude(real, olderExtended);
            failingInclude.rejectOpen = true;
            const auto failedIncludeResult = extended(real, L"include-outer.fx", nullptr, &failingInclude,
                nullptr, 0, nullptr, &output, &errors);
            if (errors) errors->Release();
            Check(failedIncludeResult == (mode == L"array" ? S_OK : S_FALSE) && FAILED(observedResult) &&
                !output && failingInclude.good && failingInclude.closed == 0 && Count(90) == Count(91),
                "failed include preserves native failure for post callbacks and restores nested dispatch state");
            events.clear(); output = nullptr; errors = nullptr;
            const auto afterIncludeFailure = extended(real, L"callback-rewrite.fx", nullptr, nullptr,
                nullptr, 0, nullptr, &output, &errors);
            if (errors) errors->Release();
            Check(SUCCEEDED(afterIncludeFailure) && output && Count(90) == 1 && Count(91) == 1,
                "normal callback dispatch resumes after an include failure");
            output->Release(); output = nullptr;
            events.clear(); output = nullptr; errors = nullptr;
            std::ofstream("message-outer.fx") << "float messageProbe; technique Test { pass P {} }";
            compilerPumpWindow = window; windowCompileDevice = real; nestedEntry = extended;
            compileFromWindow = true; pumpCompilerWindow = true; nestedResult = E_FAIL;
            EffectFileArguments messageFrame{real, L"message-outer.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors};
            const auto messageResult = CompileLegacyEffectFile(messageFrame, reinterpret_cast<void*>(create));
            if (errors) errors->Release();
            Check(SUCCEEDED(messageResult) && SUCCEEDED(nestedResult) && output && !compileFromWindow &&
                Count(90) == 2 && Count(91) == 2, "compiler message dispatch can initiate independent effect compilation");
            output->Release(); output = nullptr;
            SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", L"1");
            events.clear(); output = nullptr; errors = nullptr;
            nestedEntry = extended; nestedCompile = true;
            const auto nestedOuterResult = extended(real, L"missing-outer.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
            nestedCompile = false;
            if (errors) errors->Release();
            Check(SUCCEEDED(nestedOuterResult) && SUCCEEDED(nestedResult) && output && Count(90) == 2 && Count(91) == 2,
                "plugin-initiated nested compile receives its own callback pair");
            output->Release(); output = nullptr;
            events.clear();
            HRESULT workerResult = E_FAIL;
            std::thread worker([&] {
                ID3DXEffect* workerEffect = nullptr;
                workerResult = extended(real, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &workerEffect, nullptr);
                if (workerEffect) workerEffect->Release();
            });
            worker.join();
            Check(SUCCEEDED(workerResult) && Count(90) == 0, "non-host thread forwards without calling UI-owned plugin objects");
            for (const auto stopMode : {L"pre-stop", L"post-stop"}) {
                if (wcscmp(stopMode, L"post-stop") == 0) {
                    renderer->device = real;
                    Start(app.get());
                }
                mode = stopMode;
                SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", mode == L"pre-stop" ? L"3" : L"5");
                events.clear(); output = nullptr; errors = nullptr;
                const auto hr = extended(real, L"missing-original.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
                if (errors) errors->Release();
                Check(SUCCEEDED(hr) && output && output->GetTechniqueByName("Test") && Count(90) == 1 &&
                    Count(91) == (mode == L"pre-stop" ? 0 : 1) && Count(34) == 1 && !GetModuleHandleW(L"observer.dll"),
                    "stop inside direct export callback keeps DLL parameter alive through real compiler and unloads afterward");
                output->Release(); output = nullptr;
            }
            events.clear(); output = nullptr; errors = nullptr;
            const auto stoppedResult = extended(real, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0, nullptr, &output, &errors);
            if (errors) errors->Release();
            Check(SUCCEEDED(stoppedResult) && output && Count(90) == 0 && Count(91) == 0,
                "retained compiler entry forwards normally after host stop");
            output->Release(); output = nullptr;
            // Exercise the actual provider exports from a loaded plugin DLL.
            // Host retirement must preserve its object/code until the method
            // returns, including a worker that the UI must not wait on.
            mode = L"effect";
            SetEnvironmentVariableW(L"MMDFACADE_TEST_EFFECT", L"1");
            renderer->device = real;
            for (int hookMode = 1; hookMode <= 6; ++hookMode) {
                Start(app.get());
                Check(GetModuleHandleW(L"observer.dll") != nullptr, "hook fixture restarts");
                output = nullptr;
                Check(SUCCEEDED(extended(real, L"callback-rewrite.fx", nullptr, nullptr, nullptr, 0,
                    nullptr, &output, nullptr)) && output, "effect before method hook");
                const auto install = reinterpret_cast<bool(__cdecl*)(ID3DXEffect*, int)>(
                    GetProcAddress(GetModuleHandleW(L"observer.dll"), "MMSFixtureHookEffect"));
                if (hookMode == 5) {
                    const auto callback = reinterpret_cast<void*(__cdecl*)(ID3DXEffect*)>(
                        GetProcAddress(GetModuleHandleW(L"observer.dll"), "MMSFixtureForeignDescription"));
                    const auto foreignInstall = reinterpret_cast<bool(__cdecl*)(ID3DXEffect*, void*)>(
                        GetProcAddress(GetModuleHandleW(L"reset.dll"), "MMSFixtureInstallForeignEffect"));
                    Check(callback && foreignInstall && foreignInstall(output, callback(output)),
                        "ABI2 package installs ABI4 package's callback");
                } else Check(install && install(output, hookMode >= 4 ? 4 : hookMode), "plugin installs exported HookEffectGetDesc");
                events.clear();
                D3DXEFFECT_DESC description{};
                HRESULT methodResult = E_FAIL;
                if (hookMode >= 4) {
                    methodEntered.store(false); methodResume.store(false);
                    std::thread methodWorker([&] { methodResult = output->GetDesc(&description); });
                    for (unsigned attempt = 0; attempt < 5000 && !methodEntered.load(); ++attempt) Sleep(1);
                    const bool entered = methodEntered.load();
                    bool replaced = true;
                    if (hookMode == 5 && entered) {
                        const auto replace = reinterpret_cast<bool(__cdecl*)(ID3DXEffect*)>(
                            GetProcAddress(GetModuleHandleW(L"reset.dll"), "MMSFixtureReplaceForeignEffect"));
                        D3DXEFFECT_DESC updated{};
                        replaced = replace && replace(output) && SUCCEEDED(output->GetDesc(&updated)) && updated.Techniques == 1;
                    }
                    if (hookMode == 6) {
                        Check(!StopForClose(window) && IsWindow(window), "accepted close waits for worker");
                    } else Stop();
                    const bool alive = GetModuleHandleW(L"observer.dll") && Count(34) == 0 &&
                        (hookMode != 5 || (GetModuleHandleW(L"reset.dll") && Count(23) == 0));
                    methodResume.store(true); methodWorker.join();
                    Check(entered && replaced && alive, "superseded worker keeps both packages alive until return");
                } else methodResult = output->GetDesc(&description);
                Check(hookMode == 3 ? FAILED(methodResult) : SUCCEEDED(methodResult), "hook result or contained exception");
                if (hookMode == 1) Stop();
                MSG queued{};
                while (PeekMessageW(&queued, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&queued); DispatchMessageW(&queued);
                }
                Check(Count(34) == 1 && !GetModuleHandleW(L"observer.dll"), "method callback package destroyed and unloaded once");
                Check(SUCCEEDED(output->GetDesc(&description)) && description.Techniques == 1,
                    "surviving effect restored after package unload");
                output->Release(); output = nullptr;
                Stop();
                if (hookMode == 6) {
                    Check(!IsWindow(window), "approved close completes after worker returns");
                    window = nullptr; app->MainWindow() = nullptr;
                }
                std::printf("method hook lifecycle mode=%d passed\n", hookMode);
            }
            realCompiler = false;
            MH_DisableHook(reinterpret_cast<void*>(parse));
            MH_RemoveHook(reinterpret_cast<void*>(parse));
            FreeLibrary(compiler);
        }
        Stop();
        Check(!GetModuleHandleW(L"observer.dll"), "normal stop unloads fixture");
        if (real) real->Release();
        if (d3d) d3d->Release();
        if (olderCompiler) FreeLibrary(olderCompiler);
        renderer->device = nullptr; app->Renderer() = nullptr; app->MainWindow() = nullptr;
        DestroyWindow(window);
        std::puts("PASS ABI4 effect callbacks, references, lifetime and compiler integration");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        Stop();
        if (real) real->Release();
        if (d3d) d3d->Release();
        if (olderCompiler) FreeLibrary(olderCompiler);
        renderer->device = nullptr; app->Renderer() = nullptr; app->MainWindow() = nullptr;
        if (window) DestroyWindow(window);
        return 1;
    }
}
