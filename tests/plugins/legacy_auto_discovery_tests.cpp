#include "manifest.hpp"
#include "json.hpp"
#include "mikumikustudio/win32_file_path.hpp"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>

using namespace mikumikustudio::plugins;
namespace {
void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct Installation {
    static unsigned serial;
    fs::path root = fs::temp_directory_path() / (L"mms-auto-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++serial));
    Installation() { Check(fs::create_directory(root), "isolated installation already exists"); }
    ~Installation() { std::error_code error; fs::remove_all(mikumikustudio::win32_file_path::Extended(root), error); }
};
unsigned Installation::serial = 0;

void LongPackage(const fs::path& source, const fs::path& dependency) {
    using mikumikustudio::win32_file_path::Extended;
    Installation install;
    const auto root = install.root / std::wstring(120, L'a') / std::wstring(120, L'b');
    const auto plugins = root / L"PLUGINS";
    const auto package = plugins / L"LEGACY/third-party";
    const auto entry = package / source.filename();
    const auto adjacent = package / dependency.filename();
    const auto cache = root / L"cache/plugins/legacy-discovery.json";
    Check(entry.native().size() > MAX_PATH && cache.native().size() > MAX_PATH, "deep installation required");
    Check(fs::create_directories(Extended(package)), "create unique long package");
    fs::copy_file(source, Extended(entry));
    fs::copy_file(dependency, Extended(adjacent));
    for (bool warm : {false, true}) {
        const auto found = Discover(plugins);
        Check(found.errors.empty() && found.diagnostics.empty() && found.packages.size() == 1, "deep legacy plugin discovery");
        const auto& m = found.packages.front();
        Check(m.entry == entry && m.package == package && m.legacyProfile == "mmd_plugin_auto" &&
            m.nativeDependencies == std::vector<fs::path>{adjacent}, "deep legacy entry/dependency identity");
        Check(found.cachedDlls == (warm ? 2 : 0) && found.inspectedDlls == (warm ? 0 : 2), "deep discovery cache roundtrip");
    }
    std::cout << "PASS deep legacy source " << entry.native().size() << ", dependency " << adjacent.native().size()
              << ", discovery cache " << cache.native().size() << " UTF-16 units, cold and warm\n";
}

struct Handle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~Handle() { Close(); }
    void Close() {
        if (value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
            value = INVALID_HANDLE_VALUE;
        }
    }
};

Discovery DiscoverWhileCacheHeld(const fs::path& plugins, const fs::path& cache, DWORD cacheShare) {
    using namespace std::chrono_literals;
    const auto lockPath = cache.parent_path() / L"legacy-discovery.lock";
    Handle lock{CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)};
    Check(lock.value != INVALID_HANDLE_VALUE, "open the installation's cache coordination file");
    OVERLAPPED byte{};
    Check(LockFileEx(lock.value, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &byte),
        "take the discovery cache coordination lock");
    Handle reader{CreateFileW(cache.c_str(), GENERIC_READ, cacheShare, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
    Check(reader.value != INVALID_HANDLE_VALUE, "hold the existing discovery cache file");

    std::promise<void> started;
    auto entered = started.get_future();
    auto pending = std::async(std::launch::async, [&] {
        started.set_value();
        return Discover(plugins);
    });
    const bool workerStarted = entered.wait_for(5s) == std::future_status::ready;
    const bool waited = workerStarted && pending.wait_for(1s) == std::future_status::timeout;
    reader.Close();
    const bool unlocked = UnlockFileEx(lock.value, 0, 1, 0, &byte) != FALSE;
    lock.Close();
    if (pending.wait_for(10s) != std::future_status::ready) {
        std::cerr << "FAIL discovery did not resume after release of the cache reader and lock" << std::endl;
        std::_Exit(EXIT_FAILURE);
    }
    auto discovered = pending.get();
    Check(workerStarted && unlocked && waited, "discovery must wait while another operation owns the cache lock");
    Check(discovered.diagnostics.empty() && discovered.errors.empty(), "contention must not cause discovery cache diagnostics");
    return discovered;
}

void ConcurrentCacheReadWrite(const fs::path& legacyDll) {
    Installation install;
    const auto plugins = install.root / L"PLUGINS";
    const auto cache = install.root / L"cache/plugins/legacy-discovery.json";
    fs::create_directories(plugins / L"first");
    fs::copy_file(legacyDll, plugins / L"first" / legacyDll.filename());
    const auto seeded = Discover(plugins);
    Check(seeded.packages.size() == 1 && seeded.inspectedDlls == 1 && fs::is_regular_file(cache),
        "create a complete cache before checking contention");

    // No sharing here. A reader which opens the JSON before taking the
    // protocol lock will discard a valid cache and inspect the DLL again.
    const auto reader = DiscoverWhileCacheHeld(plugins, cache, 0);
    Check(reader.packages.size() == 1 && reader.inspectedDlls == 0 && reader.cachedDlls == 1,
        "after waiting, discovery must reuse the original warm cache");

    fs::create_directories(plugins / L"second");
    fs::copy_file(legacyDll, plugins / L"second" / legacyDll.filename());
    // The previous cache can be read, but it cannot be replaced while this
    // reader remains open. Adding another DLL requires cache publication.
    const auto publisher = DiscoverWhileCacheHeld(plugins, cache, FILE_SHARE_READ);
    Check(publisher.packages.size() == 2 && publisher.inspectedDlls == 1 && publisher.cachedDlls == 1,
        "the new DLL must extend the retained discovery cache");
    const auto published = Json::Parse(ReadFile(cache));
    Check(published.At("files").Items().size() == 2, "published JSON must include both DLL records");
    const auto warm = Discover(plugins);
    Check(warm.packages.size() == 2 && warm.inspectedDlls == 0 && warm.cachedDlls == 2 && warm.diagnostics.empty(),
        "the next scan must hit both records without retrying publication");
    std::cout << "PASS discovery cache waits for concurrent reads and publication\n";
}
}
int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 4 && std::wstring_view(argv[1]) == L"--long-package") {
            LongPackage(argv[2], argv[3]);
            return 0;
        }
        if (argc == 3 && std::wstring_view(argv[1]) == L"--cache-contention-only") {
            ConcurrentCacheReadWrite(argv[2]);
            return 0;
        }
        Check(argc == 2, "expected original camera");
        Installation install;
        const auto plugins = install.root / L"PLUGINS";
        const auto folder = plugins / L"LEGACY" / L"group" / L"camera";
        fs::create_directories(folder);
        fs::copy_file(argv[1], folder / L"MMDFirstPersonCamera.dll");
        const auto discovered = Discover(plugins);
        Check(discovered.packages.size() == 1, "camera DLL without a manifest was not discovered");
        Check(discovered.packages.front().legacyProfile == "first_person_camera_v4", "wrong automatic camera profile");
        Check(!fs::exists(folder / L"plugin.json"), "discovery must not write manifests into user packages");
        Check(!GetModuleHandleW(L"MMDFirstPersonCamera.dll"), "discovery executed the plugin");
        Check(discovered.inspectedDlls == 1 && discovered.cachedDlls == 0, "cold recognition counters");
        auto warm = Discover(plugins);
        Check(warm.inspectedDlls == 0 && warm.cachedDlls == 1 && warm.packages.size() == 1, "persistent warm cache");
        const auto cache = install.root / L"cache/plugins/legacy-discovery.json";
        Check(fs::is_regular_file(cache) && !fs::exists(install.root / L"data"), "discovery cache is separate from persistent data");
        Check(fs::remove(cache), "remove only the isolated discovery cache");
        auto rebuilt = Discover(plugins);
        Check(rebuilt.inspectedDlls == 1 && rebuilt.cachedDlls == 0 && rebuilt.packages.size() == 1 && fs::is_regular_file(cache),
            "missing cache is rebuilt without changing plugin discovery");
        const auto id = discovered.packages.front().id;
        std::ofstream(plugins / L"config.json") << "{\"schemaVersion\":1,\"maxDepth\":2,\"disabledPlugins\":[\"" << id << "\"]}";
        auto disabled = Discover(plugins);
        Check(Resolve(disabled, {}).empty() && disabled.cachedDlls == 1, "blacklist must apply without reinspection");
        std::ofstream(plugins / L"config.json") << "{\"schemaVersion\":1,\"maxDepth\":1,\"disabledPlugins\":[]}";
        Check(Discover(plugins).packages.empty(), "maxDepth must bound DLL discovery");
        fs::remove(plugins / L"config.json");
        Check(Discover(plugins).packages.size() == 1, "restore depth");
        std::ofstream(folder / L"plugin.json") << "{}";
        auto invalid = Discover(plugins);
        Check(invalid.packages.empty() && !invalid.diagnostics.empty() && invalid.inspectedDlls == 0,
            "invalid manifest must prevent automatic fallback");
        fs::remove(folder / L"plugin.json");
        Check(Discover(plugins).packages.size() == 1, "remove explicit manifest");
        std::ofstream(folder / L"dependency.dll") << "ordinary invalid binary";
        auto dependency = Discover(plugins);
        Check(dependency.packages.size() == 1 && dependency.inspectedDlls == 1 && dependency.cachedDlls == 1,
            "new dependency must not re-inspect unchanged camera");
        auto negative = Discover(plugins);
        Check(negative.inspectedDlls == 0 && negative.cachedDlls == 2, "cache negative results too");
        auto bytes = ReadFile(folder / L"MMDFirstPersonCamera.dll", 32 * 1024 * 1024);
        bytes.back() ^= 1; // Change identity without changing the export table.
        { std::ofstream output(folder / L"MMDFirstPersonCamera.dll", std::ios::binary); output.write(bytes.data(), bytes.size()); }
        auto changed = Discover(plugins);
        Check(changed.packages.size() == 1 && changed.inspectedDlls == 1 && changed.cachedDlls == 1,
            "changed DLL must invalidate only its own record");
        Check(changed.packages.front().legacyProfile == "mmd_plugin_auto", "changed standard DLL uses generic ABI discovery");
        fs::copy_file(argv[1], folder / L"MMDFirstPersonCamera.dll", fs::copy_options::overwrite_existing);
        std::ofstream(install.root / L"cache/plugins/legacy-discovery.json") << "broken cache";
        auto repaired = Discover(plugins);
        Check(repaired.packages.size() == 1 && repaired.inspectedDlls == 2, "corrupt cache must rebuild");
        fs::rename(folder, folder.parent_path() / L"自由分组");
        auto renamed = Discover(plugins);
        Check(renamed.packages.size() == 1 && renamed.packages.front().id == id, "stable ID across directory changes");
        fs::create_directory(plugins / L"ordinary");
        fs::copy_file(argv[1], plugins / L"ordinary/MMDFirstPersonCamera.dll");
        const auto bounded = Discover(plugins);
        Check(bounded.packages.size() == 2 && bounded.cachedDlls == 2 && bounded.inspectedDlls == 1 && Resolve(bounded, {}).empty(),
            "ordinary plugin folders are scanned and duplicate IDs are not activated");
        ConcurrentCacheReadWrite(argv[1]);
        std::cout << "PASS automatic legacy discovery, cache, invalidation and ordinary plugin folders\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
