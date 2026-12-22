#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "history_runtime.hpp"
#include "../../src/legacy_mmhack/tests/device_probe_base.hpp"
#include "manifest.hpp"
#include <MinHook.h>
#include <array>
#include <fstream>
#include <iostream>
#include <memory>

using namespace mikumikustudio;
namespace {
std::array<unsigned, 512> events{};
std::wstring failure;
void Check(bool value, const char* text) { if (!value) throw std::runtime_error(text); }
int WINAPI Message(HWND, LPCWSTR text, LPCWSTR, UINT) { failure = text ? text : L""; return IDOK; }
struct Device : mme_re::mmhack::test::DeviceProbeBase {
    HRESULT STDMETHODCALLTYPE Reset(D3DPRESENT_PARAMETERS*) override { ++events[25]; return D3DERR_DEVICELOST; }
};
struct Environment {
    HWND window = nullptr;
    Device device;
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    std::unique_ptr<D3DRenderer> renderer = std::make_unique<D3DRenderer>();
    Environment() {
        Check(MH_Initialize() == MH_OK, "initialize error-dialog capture");
        Check(MH_CreateHook(reinterpret_cast<void*>(&MessageBoxW), reinterpret_cast<void*>(&Message), nullptr) == MH_OK &&
              MH_EnableHook(reinterpret_cast<void*>(&MessageBoxW)) == MH_OK, "capture startup errors");
        WNDCLASSW wc{}; wc.lpfnWndProc = DefWindowProcW; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"ManifestlessFixture";
        Check(RegisterClassW(&wc) != 0, "register hidden host");
        window = CreateWindowW(wc.lpszClassName, L"Manifestless fixture", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240,
            nullptr, nullptr, wc.hInstance, nullptr);
        Check(window != nullptr, "create hidden host");
        app->EnglishUI() = kUiEnglish;
        app->MainWindow() = window; app->Renderer() = renderer.get(); renderer->device = &device;
        app->WindowLayoutReady() = 1;
        plugins::Initialize(app.get());
        Check(plugins::NativeHistory(app.get()) != nullptr, "initialize the Facade host services");
    }
    ~Environment() {
        legacy_mmd_plugin::Stop();
        plugins::Shutdown();
        renderer->device = nullptr; app->Renderer() = nullptr; app->MainWindow() = nullptr;
        if (window) DestroyWindow(window);
        MH_DisableHook(reinterpret_cast<void*>(&MessageBoxW)); MH_RemoveHook(reinterpret_cast<void*>(&MessageBoxW)); MH_Uninitialize();
    }
};
}
extern "C" __declspec(dllexport) void __cdecl MMSFacadeTestEvent(int event, HRESULT, const void*) {
    if (event >= 0 && size_t(event) < events.size()) ++events[size_t(event)];
}
int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 4, "expected ABI, array flag, mode");
        const int abi = _wtoi(argv[1]); const bool array = _wtoi(argv[2]) != 0;
        const std::wstring mode = argv[3];
        const auto root = std::filesystem::current_path() / L"PLUGINS";
        auto cold = plugins::Discover(root);
        if (mode == L"bad-pair") {
            Check(cold.packages.empty() && !cold.errors.empty(), "malformed factory pair must fail static discovery");
            Check(!GetModuleHandleW(L"candidate.dll"), "static rejection must not execute DLL");
            std::cout << "PASS malformed automatic factory pair rejected before load\n"; return 0;
        }
        Check(cold.errors.empty() && cold.packages.size() == 1, "discover one unregistered third-party DLL");
        const auto entry = cold.packages.front();
        Check(entry.legacyProfile == "mmd_plugin_auto" && entry.major == 0, "defer ABI selection to runtime version");
        Check(!GetModuleHandleW(L"candidate.dll"), "discovery must not execute DLL");
        Check(!std::filesystem::exists(entry.package / L"plugin.json"), "no generated manifest in user package");
        const auto warm = plugins::Discover(root);
        Check(warm.inspectedDlls == 0 && warm.packages.size() == 1 && warm.packages.front().id == entry.id, "warm automatic cache");
        const auto cachePath = root.parent_path() / L"cache/plugins/legacy-discovery.json";
        auto obsolete = plugins::ReadFile(cachePath);
        const auto schema = obsolete.find("\"schemaVersion\":6");
        Check(schema != std::string::npos, "current discovery cache schema");
        obsolete.replace(schema, std::string("\"schemaVersion\":6").size(), "\"schemaVersion\":5");
        { std::ofstream file(cachePath); file << obsolete; }
        const auto migrated = plugins::Discover(root);
        Check(migrated.inspectedDlls > 0 && migrated.packages.size() == 1, "old rejection cache must be re-inspected");
        { std::ofstream file(root / L"config.json"); file << "{\"schemaVersion\":1,\"maxDepth\":3,\"disabledPlugins\":[\"" << entry.id << "\"]}"; }
        Check(plugins::Resolve(plugins::Discover(root), {}).empty(), "generated identity supports disabling");
        std::filesystem::remove(root / L"config.json");
        { std::ofstream file(entry.package / L"plugin.json"); file << "{}"; }
        const auto explicitInvalid = plugins::Discover(root);
        Check(explicitInvalid.packages.empty() && !explicitInvalid.errors.empty(), "invalid explicit manifest must prevent fallback");
        std::filesystem::remove(entry.package / L"plugin.json");
        { std::ofstream changed(entry.entry, std::ios::binary | std::ios::app); changed.put('\0'); }
        const auto changed = plugins::Discover(root);
        Check(changed.packages.size() == 1 && changed.packages.front().id == entry.id &&
              changed.packages.front().legacyEntrySha256 != entry.legacyEntrySha256, "content update needs no hash enrollment");
        Environment env;
        for (int cycle = 0; cycle < 2; ++cycle) {
            events.fill(0); failure.clear();
            legacy_mmd_plugin::Start(env.app.get());
            if (mode == L"bad-version" || mode == L"bad-factory") {
                Check(failure.find(mode == L"bad-version" ? L"unsupported legacy plugin version" : L"version does not match") != std::wstring::npos && !events[20] && !events[30],
                    "unsupported runtime version rejected before factory");
                legacy_mmd_plugin::Stop(); break;
            }
            if (!failure.empty()) std::wcerr << failure << L'\n';
            Check(failure.empty(), "automatic startup failed");
            Check(events[abi <= 2 ? 20 : 30] == 1, "matching runtime factory called once");
            if (abi >= 3) Check(events[31] == 1 && events[35] == 1, "UI lifecycle and provider access");
            if (array) Check(events[50] == 1 && events[45] == 1 && events[48] == 1, "array factory and peer lookup");
            D3DPRESENT_PARAMETERS parameters{};
            Check(legacy_mmd_plugin::ResetDevice(&env.device, &parameters) == D3DERR_DEVICELOST && events[25] == 1,
                "automatic package receives a real dispatch body");
            Check(events[abi <= 2 ? 21 : 100] == 1, "inherited pre callback");
            const bool resetThrew = mode == L"process-throw";
            if (abi >= 2) Check(events[abi == 2 ? 22 : 101] == (resetThrew ? 0 : 1), "matching post callback");
            if (resetThrew) Check(events[33] == 1 && !events[34], "retire after a throwing pre callback");
            if (array) Check(events[102] == 1 && events[103] == 1, "array object callbacks");
            legacy_mmd_plugin::Stop();
            if (mode == L"process-owned" || resetThrew) {
                Check(events[33] == 1 && events[43] == 1 && !events[34] && GetModuleHandleW(L"candidate.dll"),
                      "stop revokes ownership without deleting or unloading the object");
                legacy_mmd_plugin::Stop();
                legacy_mmd_plugin::Start(env.app.get());
                legacy_mmd_plugin::ResetDevice(&env.device, &parameters);
                legacy_mmd_plugin::Stop();
                Check(failure.empty() && events[30] == 1 && events[31] == 1 && events[33] == 1 &&
                      !events[34] && events[100] == 1 && events[101] == (resetThrew ? 0 : 1) && events[25] == 2,
                      "retired process-owned objects must not restart or receive further callbacks");
                break;
            }
            Check(events[abi <= 2 ? 23 : 34] == 1, "matching destruction once");
            if (abi >= 3) Check(events[33] == 1 && events[43] == 1, "stop revokes worker ownership");
            if (array) Check(events[47] == 1 && events[49] == 1, "array teardown");
            Check(!GetModuleHandleW(L"candidate.dll") && !GetModuleHandleW(L"MMDPlugin.dll") &&
                  !GetModuleHandleW(L"native_auto_dependency.dll"), "automatic package and dependencies unload");
        }
        std::cout << "PASS manifestless ABI " << abi << ", array=" << array << ", " << (mode == L"bad-version" ? "version rejection" : "restart/lifecycle/callbacks") << '\n';
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
