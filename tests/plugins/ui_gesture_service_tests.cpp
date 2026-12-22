// Exercise manifest preflight and queryService through separate native plugins.
// No physical digitizer, native editor window or render device is required.
#include "manager.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include <mms/ui_gesture.h>
#include <mms/ui_hud.h>
#include "ui_registry.hpp"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace mikumikustudio { bool D3D12NativeAvailable() { return false; } }
namespace fs = std::filesystem;
using namespace mikumikustudio::plugins;
using Query = MmsResult (MMS_CALL *)(const char*, uint32_t, uint32_t, uint32_t, void*);
#define CHECK(x) do { if (!(x)) throw std::runtime_error(std::to_string(__LINE__) + " " #x); } while (false)

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
constexpr bool enabled = true;
#else
constexpr bool enabled = false;
#endif

static fs::path Package(const fs::path& plugins, const fs::path& fixture, const std::string& name,
                        bool input, bool gesture, int requiredMinor = -1) {
    const auto package = plugins / name;
    CHECK(fs::create_directories(package));
    const auto entry = "gesture-" + name + ".dll";
    auto dll = package / entry;
    CHECK(fs::copy_file(fixture, dll));
    std::ofstream manifest(package / "plugin.json", std::ios::binary);
    manifest << R"({"schemaVersion":1,"id":"org.example.gesture-)" << name
             << R"(","name":"Gesture test","version":"1.0.0","kind":"native","abi":{"major":1,"minMinor":0},)"
             << R"("entry":")" << entry << R"(","architecture":"x64","minWindows":"6.1.7601","capabilities":["ui.command")";
    if (input) manifest << R"(,"ui.input")";
    if (gesture) manifest << R"(,"ui.gesture")";
    if (name == "both" || name == "required" || name == "input") manifest << R"(,"ui.hud")";
    manifest << R"(],"requiresServices":[)";
    if (requiredMinor >= 0)
        manifest << R"({"id":"mms.ui.gesture","major":1,"minMinor":)" << requiredMinor << '}';
    manifest << R"(],"dependencies":[],"nativeDependencies":[],"reloadPolicy":"restart"})";
    manifest.close();
    CHECK(manifest);
    return dll.make_preferred();
}

static Query Loaded(const fs::path& dll) {
    const auto module = GetModuleHandleW(dll.c_str());
    CHECK(module);
    const auto query = reinterpret_cast<Query>(GetProcAddress(module, "MmsTestQueryService"));
    CHECK(query);
    return query;
}

static void Rejected(Query query, uint32_t major, uint32_t minor, uint32_t bytes, MmsResult expected) {
    alignas(8) std::array<unsigned char, sizeof(MmsUiGestureApiV1)> buffer;
    buffer.fill(0x5a);
    const auto original = buffer;
    CHECK(query(MMS_UI_GESTURE_SERVICE, major, minor, bytes, buffer.data()) == expected);
    CHECK(buffer == original);
}

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "overlay_hud_checks.inc"
#include "editor_hud_checks.inc"
#endif
static void Run(const fs::path& root, const fs::path& fixture) {
    const auto plugins = root / "PLUGINS";
    const auto both = Package(plugins, fixture, "both", true, true);
    const auto input = Package(plugins, fixture, "input", true, false);
    const auto gesture = Package(plugins, fixture, "gesture", false, true);
    const auto required = Package(plugins, fixture, "required", true, true, 0);
    const auto denied = Package(plugins, fixture, "denied", true, false, 0);
    const auto wrongVersion = Package(plugins, fixture, "version", true, true, 1);
    Manager manager(root / "data", [](const auto& text) { std::cout << text << '\n'; });
    manager.Load(plugins);
    const auto statuses = manager.Status();
    CHECK(statuses.size() == 6);
    const auto preflight = [&](const fs::path& dll, MmsResult expected) {
        const auto id = "org.example." + dll.stem().string();
        const auto match = std::find_if(statuses.begin(), statuses.end(), [&](const auto& s) { return s.id == id; });
        CHECK(match != statuses.end());
        if (expected == MMS_OK) {
            CHECK(match->stage == "started");
            CHECK(Loaded(dll));
        } else {
            CHECK(match->stage == "failed");
            CHECK(match->error.find("required service unavailable: " MMS_UI_GESTURE_SERVICE " result=" +
                                    std::to_string(expected)) != std::string::npos);
            CHECK(!GetModuleHandleW(dll.c_str()));
        }
    };
    constexpr auto deniedResult = enabled ? MMS_E_UNSUPPORTED : MMS_E_NOT_FOUND;
    preflight(required, enabled ? MMS_OK : MMS_E_NOT_FOUND);
    preflight(denied, deniedResult);
    preflight(wrongVersion, enabled ? MMS_E_VERSION : MMS_E_NOT_FOUND);
    const auto query = Loaded(both);
    const auto inputQuery = Loaded(input);
    constexpr uint32_t size = sizeof(MmsUiGestureApiV1);
    Rejected(inputQuery, 1, 0, size, deniedResult);
    Rejected(Loaded(gesture), 1, 0, size, deniedResult);
    MmsUiHudApiV1 deniedHud{};
    CHECK(Loaded(gesture)(MMS_UI_HUD_SERVICE, 1, 0, sizeof deniedHud, &deniedHud) == deniedResult);
    CHECK(!deniedHud.context);
    MmsUiInputApiV1 existing{};
    CHECK(inputQuery(MMS_UI_INPUT_SERVICE, 1, 0, sizeof(existing), &existing) == MMS_OK);
    CHECK(existing.context && existing.registerRegion && existing.invalidatePanelMapping);
    if (enabled) {
        Rejected(query, 2, 0, size, MMS_E_VERSION);
        Rejected(query, 1, 1, size, MMS_E_VERSION);
        Rejected(query, 1, 0, size - 1, MMS_E_ARGUMENT);
        CHECK(query(MMS_UI_GESTURE_SERVICE, 1, 0, size, nullptr) == MMS_E_ARGUMENT);
        MmsUiGestureApiV1 api{};
        MmsResult result = MMS_OK;
        std::thread([&] { result = query(MMS_UI_GESTURE_SERVICE, 1, 0, size, &api); }).join();
        CHECK(result == MMS_E_THREAD && !api.context);
        std::thread([&] { result = query(MMS_UI_HUD_SERVICE, 1, 0, sizeof deniedHud, &deniedHud); }).join();
        CHECK(result == MMS_E_THREAD && !deniedHud.context);
        CHECK(query(MMS_UI_GESTURE_SERVICE, 1, 0, size, &api) == MMS_OK);
        CHECK(api.h.size == size && api.h.major == 1 && api.h.minor == 0);
        CHECK(api.context && api.queryCaps && api.bind && api.unbind && api.cancel);
        struct { MmsUiGestureApiV1 table; uint64_t tail; } large{{}, 42};
        CHECK(Loaded(required)(MMS_UI_GESTURE_SERVICE, 1, 0, sizeof(large), &large) == MMS_OK);
        CHECK(large.table.context && large.table.context != api.context && large.tail == 42);
        // A client who only owns an input table cannot borrow the gesture slots.
        MmsUiGestureCapsV1 caps{{sizeof(caps), 1, 0}};
        CHECK(api.queryCaps(existing.context, 1, &caps) == MMS_E_UNSUPPORTED);
        std::thread([&] { result = api.queryCaps(api.context, 1, &caps); }).join();
        CHECK(result == MMS_E_THREAD);
    } else {
        Rejected(query, 1, 0, size, MMS_E_NOT_FOUND);
    }
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    RunEditorHud(manager, query, inputQuery, Loaded(required));
    RunOverlayHud(manager, query, Loaded(required));
#else
    MmsUiHudApiV1 hud{};
    CHECK(query(MMS_UI_HUD_SERVICE, 1, 0, sizeof hud, &hud) == MMS_E_NOT_FOUND);
#endif
    CHECK(manager.Stop());
    CHECK(!GetModuleHandleW(both.c_str()) && !GetModuleHandleW(input.c_str()) && !GetModuleHandleW(gesture.c_str()));
}

int wmain(int argc, wchar_t** argv) {
    if (argc != 3) {
        std::cerr << "usage: ui_gesture_service_tests <output-parent> <lifecycle.dll>\n";
        return 2;
    }
    try {
        const auto root = fs::absolute(argv[1]) /
            ("run-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
        CHECK(fs::create_directories(root));
        CHECK(SetEnvironmentVariableW(L"MMS_ABI_PROBE_LOG", nullptr));
        Run(root, fs::absolute(argv[2]));
        std::cout << "PASS gesture service DLL negotiation, enabled=" << enabled << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}
