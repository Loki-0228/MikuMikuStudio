// MAINTENANCE: Keep with the legacy observer PE and provider loading contract.
#include "loader_win32.hpp"

#include <iostream>
#include <stdexcept>
#include <string_view>

using namespace mikumikustudio::plugins;

namespace {
constexpr wchar_t attachMarker[] = L"MMS_TEST_LEGACY_OBSERVER_ATTACHED";
const auto windowMarker = reinterpret_cast<HWND>(UINT_PTR{1});
constexpr int menuIdMarker = 12345;

void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool Attached() {
    return GetEnvironmentVariableW(attachMarker, nullptr, 0) != 0;
}

Manifest Entry(const fs::path& file) {
    Manifest manifest;
    manifest.kind = Manifest::Kind::LegacyMmdPlugin;
    manifest.major = 3;
    manifest.package = file.parent_path();
    manifest.entry = file;
    manifest.id = "test.legacy.observer";
    manifest.legacyEntrySha256 = Sha256(file);
    return manifest;
}

void CheckRejected(NativeLoader& loader, const fs::path& provider, const fs::path& entry) {
    bool rejected = false;
    try {
        loader.Load(Entry(entry), {}, provider);
    } catch (const std::invalid_argument& error) {
        rejected = std::string_view(error.what()) == "legacy MMDPlugin missing direct export destroy3";
    }
    Check(rejected, "invalid destroy3 export was not rejected by PE preflight");
    Check(!Attached(), "DllMain ran before PE rejection");
    Check(!GetModuleHandleW(entry.filename().c_str()), "rejected entry remains loaded");
    Check(!GetModuleHandleW(provider.filename().c_str()), "provider was left loaded by rejection");
    auto automatic = Entry(entry);
    automatic.major = 0;
    automatic.legacyProfile = "mmd_plugin_auto";
    rejected = false;
    try { loader.Load(automatic, {}, provider); }
    catch (const std::invalid_argument& error) {
        rejected = std::string_view(error.what()) == "legacy MMDPlugin missing direct export destroy3";
    }
    Check(rejected && !Attached(), "automatic discovery must not accept a forwarded destroy3");
}
} // namespace

extern "C" __declspec(dllexport) HWND __cdecl MMSLegacyMmdGetWindow() { return windowMarker; }
extern "C" __declspec(dllexport) int __cdecl MMSLegacyMmdAllocateMenuId() { return menuIdMarker; }
extern "C" __declspec(dllexport) bool __cdecl MMSLegacyMmdReserveMessageIds(int first, int last) {
    return first == 0x9100 && last == 0x91ff;
}

int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 5, "expected provider, direct, missing and forwarded DLLs");
        SetEnvironmentVariableW(attachMarker, nullptr);
        const auto provider = fs::absolute(argv[1]);
        const auto direct = fs::absolute(argv[2]);
        NativeLoader loader;
        {
            auto wrongAbi = Entry(direct);
            wrongAbi.major = 2;
            bool rejected = false;
            try { loader.Load(wrongAbi, {}, provider); }
            catch (const std::invalid_argument& error) {
                rejected = std::string_view(error.what()) == "legacy MMDPlugin missing direct export create2";
            }
            Check(rejected && !Attached(), "ABI 2 must not use ABI 3 factories or run DllMain");
        }
        CheckRejected(loader, provider, fs::absolute(argv[4]));
        const auto missing = fs::absolute(argv[3]);
        {
            const auto loaded = loader.Load(Entry(missing), {}, provider);
            Check(loaded.entry && Attached() && GetProcAddress(loaded.entry, "create3") &&
                  !GetProcAddress(loaded.entry, "destroy3"), "ABI 3 single factory without destroy3");
        }
        Check(!GetModuleHandleW(missing.filename().c_str()), "preflight without construction must not retain code");
        SetEnvironmentVariableW(attachMarker, nullptr);
        {
            const auto loaded = loader.Load(Entry(direct), {}, provider);
            Check(loaded.entry && Attached(), "direct exports did not load or fixture marker failed");
            Check(GetProcAddress(loaded.entry, "destroy3") != nullptr, "direct destroy3 is missing");
        }
        Check(!GetModuleHandleW(direct.filename().c_str()), "direct entry was not unloaded");
        Check(!GetModuleHandleW(provider.filename().c_str()), "provider was not unloaded");
        SetEnvironmentVariableW(attachMarker, nullptr);
        {
            const auto independent = loader.Load(Entry(direct), {});
            Check(independent.entry && Attached() && !GetModuleHandleW(L"MMDPlugin.dll"),
                  "independent observer loaded without a compatibility provider");
        }
        std::cout << "PASS legacy observer export preflight\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n';
        return 1;
    }
}
