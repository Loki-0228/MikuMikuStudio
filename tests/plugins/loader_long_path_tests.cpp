#include "loader_win32.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include <iostream>

using namespace mikumikustudio::plugins;
using mikumikustudio::win32_file_path::Extended;

namespace {
void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void CheckModuleFile(HMODULE module, const fs::path& expected) {
    wchar_t name[32768];
    const DWORD count = GetModuleFileNameW(module, name, 32768);
    Require(module && count && count < 32768, "missing loaded module");
    Require(fs::equivalent(Extended(name), Extended(expected)), "loaded module differs from requested file");
}

void CheckNativePackage(const fs::path& package, const fs::path& entrySource, const fs::path& dependencySource) {
    Manifest native;
    native.id = "test.loader.long-path";
    native.package = package;
    native.entry = package / L"long-path-plugin.dll";
    const auto dependency = package / L"libraries" / dependencySource.filename();
    native.nativeDependencies.push_back(dependency);
    fs::create_directories(Extended(dependency.parent_path()));
    fs::copy_file(entrySource, Extended(native.entry));
    fs::copy_file(dependencySource, Extended(dependency));
    std::cout << "native package entry and dependency lengths: " << native.entry.native().size()
              << ", " << dependency.native().size() << '\n';

    NativeLoader loader;
    // A byte-identical foreign copy with the same basename must remain foreign.
    auto foreign = LoadLibraryExW(Extended(dependencySource).c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    CheckModuleFile(foreign, dependencySource);
    SetEnvironmentVariableW(L"MMS_NATIVE_AUTO_ATTACHED", nullptr);
    bool rejected = false;
    try { loader.Load(native, {}); }
    catch (const std::invalid_argument& error) {
        rejected = std::string(error.what()).find("DLL basename already loaded from another path") != std::string::npos;
        if (!rejected) throw;
    }
    Require(rejected && !GetModuleHandleW(native.entry.filename().c_str()), "foreign dependency was accepted");
    Require(!GetEnvironmentVariableW(L"MMS_NATIVE_AUTO_ATTACHED", nullptr, 0), "entry ran before rejection");
    Require(FreeLibrary(foreign) && !GetModuleHandleW(dependency.filename().c_str()), "foreign dependency retained");

    // Exercise the loader's initial mapping as well as a package DLL that
    // Windows already knows by its extended-length name.
    for (bool preload : {false, true}) {
        HMODULE held = nullptr;
        if (preload) {
            held = LoadLibraryExW(Extended(dependency).c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            CheckModuleFile(held, dependency);
        }
        {
            auto code = loader.Load(native, {});
            CheckModuleFile(code.entry, native.entry);
            auto dep = GetModuleHandleW(dependency.filename().c_str());
            CheckModuleFile(dep, dependency);
            const auto factory = reinterpret_cast<MmsPluginGetApiFn>(GetProcAddress(code.entry, "MMSPluginGetApi"));
            MmsPluginApiV1 api{};
            Require(factory && factory(1, 0, sizeof(api), &api) == MMS_OK && api.create, "native factory failed");
            const auto value = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(dep, "MMSNativeAutoDependency"));
            Require(value && value() == 42, "package dependency export failed");
        }
        if (held) Require(FreeLibrary(held), "failed to release the preloaded dependency");
        Require(!GetModuleHandleW(native.entry.filename().c_str()) && !GetModuleHandleW(dependency.filename().c_str()),
                "package DLLs remained loaded after release");
    }
}

void CheckLegacyPackage(const fs::path& package, const fs::path& source) {
    Manifest legacy;
    legacy.id = "test.loader.long-legacy";
    legacy.kind = Manifest::Kind::LegacyMmdPlugin;
    legacy.major = 3;
    legacy.package = package;
    legacy.entry = package / L"long-legacy-plugin.dll";
    fs::copy_file(source, Extended(legacy.entry));
    legacy.legacyEntrySha256 = Sha256(source);
    for (bool fallback : {false, true}) {
        {
            NativeLoader loader(fallback);
            auto code = loader.Load(legacy, {});
            CheckModuleFile(code.entry, legacy.entry);
            const auto version = reinterpret_cast<int(__cdecl*)()>(GetProcAddress(code.entry, "version"));
            Require(version && version() == 3, "legacy ABI 3 export failed");
        }
        Require(!GetModuleHandleW(legacy.entry.filename().c_str()), "legacy entry retained after release");
    }
}
}

int wmain(int argc, wchar_t** argv) {
    try {
        Require(argc == 5, "expected scratch directory, native entry, dependency and legacy entry");
        const auto root = fs::absolute(argv[1]) / (L"package-" + std::to_wstring(GetCurrentProcessId()) +
                                                   L"-" + std::to_wstring(GetTickCount64()));
        Require(fs::create_directories(Extended(root)), "expected new scratch directory");
        auto deep = root;
        while (deep.native().size() <= MAX_PATH)
            deep /= L"long-component-12345678901234567890";
        CheckNativePackage(deep, fs::absolute(argv[2]), fs::absolute(argv[3]));
        CheckLegacyPackage(deep, fs::absolute(argv[4]));
        fs::remove_all(Extended(root));
        std::cout << "PASS long package paths, module identity, foreign dependency rejection and reload\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
