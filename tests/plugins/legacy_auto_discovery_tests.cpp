#include "manifest.hpp"
#include "loader_win32.hpp"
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

void CheckLegacyEntryOrder() {
    Discovery d;
    d.packages.resize(3);
    for (auto& package : d.packages) package.kind = Manifest::Kind::LegacyMmdPlugin;
    auto& consumer = d.packages[0];
    auto& provider = d.packages[1];
    auto& other = d.packages[2];
    consumer.id = "a"; consumer.entry = L"group/child.dll";
    provider.id = "z"; provider.entry = L"group/Core.dll";
    other.id = "b"; other.entry = L"other/core.dll";
    consumer.nativeDependencies = {L"group/core.dll", L"group/ordinary.dll"};
    Check(Resolve(d, {}) == std::vector<size_t>{1, 0, 2}, "start the matching library entry before its consumer");
    d.config.disabled.insert(provider.id);
    Check(Resolve(d, {}) == std::vector<size_t>{2}, "a disabled provider must not run via a consumer");
    d.config.disabled.clear();
    provider.nativeDependencies = {consumer.entry};
    Check(Resolve(d, {}) == std::vector<size_t>{2}, "a dependency cycle cannot launch either participant");
}

void LongPackage(const fs::path& source, const fs::path& dependency, LegacyMmdVersion layout) {
    using mikumikustudio::win32_file_path::Extended;
    Installation install;
    const auto root = install.root / std::wstring(120, L'a') / std::wstring(120, L'b');
    const auto plugins = root / L"PLUGINS";
    const auto package = plugins / (layout == LegacyMmdVersion::V926 ? L"legacy926" : L"legacy932") / L"third-party";
    const auto entry = package / source.filename();
    const auto adjacent = package / dependency.filename();
    const auto cache = root / L"cache/plugins/legacy-discovery.json";
    Check(entry.native().size() > MAX_PATH && cache.native().size() > MAX_PATH, "deep installation required");
    Check(fs::create_directories(Extended(package)), "create unique long package");
    const auto generation = root / L"cache" / L"m" / std::wstring(52, L'a');
    Check(LegacyLoadDirectory(generation) == generation, "never guess a short name for a missing directory");
    Check(fs::create_directories(Extended(generation)), "create full cache digest directory");
    const auto loadDirectory = LegacyLoadDirectory(generation);
    Check(loadDirectory.is_absolute() && loadDirectory.native().size() <= generation.native().size() &&
          fs::equivalent(Extended(loadDirectory), Extended(generation)), "loader directory keeps the full cache identity");
    std::wstring spelling(32768, L'\0');
    const DWORD length = GetShortPathNameW(Extended(generation).c_str(), spelling.data(), DWORD(spelling.size()));
    if (length && length < spelling.size()) {
        spelling.resize(length);
        const auto alias = mikumikustudio::win32_file_path::Ordinary(spelling);
        if (alias.native().size() < generation.native().size())
            Check(SamePath(loadDirectory, alias), "use the verified shorter spelling when available");
    } else {
        Check(loadDirectory == generation, "preserve the full digest path without short names");
    }
    fs::copy_file(source, Extended(entry));
    fs::copy_file(dependency, Extended(adjacent));
    for (bool warm : {false, true}) {
        const auto found = Discover(plugins);
        Check(found.errors.empty() && found.diagnostics.empty() && found.packages.size() == 1, "deep legacy plugin discovery");
        Check(found.config.legacyMmdVersion == layout, "deep legacy plugin folder selects the expected MMD layout");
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

void CheckLegacyMmdVersion(const fs::path& plugins, const std::string& id) {
    // config.json no longer accepts legacyMmdVersion; layout comes from legacy926 / legacy932.
    std::ofstream(plugins / L"config.json") << R"({"schemaVersion":1,"maxDepth":2,"disabledPlugins":[")"
        << id << R"("],"enabledPlugins":["example.enabled"],"legacyMmdVersion":"9.32"})";
    const auto found = Discover(plugins);
    Check(found.packages.size() == 1 && found.inspectedDlls == 1 && found.cachedDlls == 0,
        "folder layout discovery stays independent of discovery cache");
    Check(found.config.legacyMmdVersion == LegacyMmdVersion::V926 && found.errors.empty(),
        "LEGACY926 folder selects MMD 9.26 layout even if config.json has legacyMmdVersion");
    Check(found.config.maxDepth == 2 && found.config.enabled.count("example.enabled") &&
        found.config.disabled.count(id) && Resolve(found, {}).empty(), "keep activation settings");
    fs::remove(plugins / L"config.json");
    Check(Discover(plugins).config.legacyMmdVersion == LegacyMmdVersion::V926, "LEGACY926 layout applies without config.json");
}

void CheckMmeCallbacks(const fs::path& complete, const fs::path& incomplete) {
    Installation install;
    const auto plugins = install.root / L"PLUGINS";
    const auto folder = plugins / L"LEGACY932";
    const auto entry = folder / L"MMEffect.dll";
    const auto cache = install.root / L"cache/plugins/legacy-discovery.json";
    fs::create_directories(folder);
    fs::copy_file(complete, entry);
    const auto hash = Sha256(entry);
    const auto valid = [&](const Discovery& d) {
        Check(d.errors.empty() && d.packages.size() == 1, "recognize an independent callback build");
        const auto& m = d.packages.front();
        Check(m.kind == Manifest::Kind::LegacyMme && m.legacyEntrySha256 == hash &&
              m.id == "org.mikumikustudio.legacy.mme" && m.legacyHack.empty() &&
              m.version == Version{} && m.implicitManifest, "stable MME identity without inventing a version");
    };
    const auto cold = Discover(plugins);
    valid(cold);
    Check(cold.inspectedDlls == 1 && !cold.cachedDlls, "initial static MME recognition");
    auto exports = InspectLegacyExports(entry);
    for (const auto* name : LegacyMmeCallbacks) {
        exports.erase(name);
        const auto* missing = MissingMmeCallback(exports);
        Check(missing && std::string_view(missing) == name, "all eleven MME callbacks are required");
        exports.insert(name);
    }
    // Recreate the old negative result without changing the file stamp.
    auto old = ReadFile(cache);
    const auto replace = [&](std::string from, std::string to) {
        const auto at = old.find(from);
        Check(at != std::string::npos, "expected discovery cache field");
        old.replace(at,from.size(),to);
    };
    replace("\"schemaVersion\":6", "\"schemaVersion\":5");
    replace("\"profile\":\"mme_callbacks\"", "\"profile\":\"\"");
    replace("\"error\":\"\"", "\"error\":\"unsupported MME build\"");
    { std::ofstream out(cache); out << old; }
    const auto rebuilt = Discover(plugins);
    valid(rebuilt);
    Check(rebuilt.inspectedDlls == 1 && !rebuilt.cachedDlls, "discard old rejection of the same DLL");
    const auto warm = Discover(plugins);
    valid(warm);
    Check(!warm.inspectedDlls && warm.cachedDlls == 1, "reuse updated MME discovery cache");
    std::ofstream(plugins / L"config.json") << R"({"schemaVersion":1,"maxDepth":3,"disabledPlugins":["org.mikumikustudio.legacy.mme"]})";
    const auto disabled = Discover(plugins);
    valid(disabled);
    Check(disabled.config.disabled.count(cold.packages.front().id) && Resolve(disabled,{}).empty(),
          "existing MME disable preference survives");
    fs::remove(plugins / L"config.json");
    fs::rename(entry,folder / L"Renderer.dll");
    valid(Discover(plugins));
    fs::copy_file(incomplete,entry);
    const auto partial = Discover(plugins);
    Check(partial.packages.size() == 1 && partial.errors.size() == 1 &&
          partial.errors.front().find("legacy MME missing direct export OnResetDevice") != std::string::npos,
          "an incomplete callback build reports the precise missing function");
    Check(!GetModuleHandleW(L"MMEffect.dll") && !GetModuleHandleW(L"Renderer.dll") &&
          Sha256(folder / L"Renderer.dll") == hash, "discovery leaves both candidates alone");
    std::cout << "PASS MME callback discovery, cache migration, disable preferences and incomplete exports\n";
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
        CheckLegacyEntryOrder();
        if (argc == 4 && std::wstring_view(argv[1]) == L"--mme-callbacks") {
            CheckMmeCallbacks(argv[2], argv[3]);
            return 0;
        }
        if (argc == 4 && std::wstring_view(argv[1]) == L"--long-package") {
            LongPackage(argv[2], argv[3], LegacyMmdVersion::V932);
            LongPackage(argv[2], argv[3], LegacyMmdVersion::V926);
            return 0;
        }
        if (argc == 3 && std::wstring_view(argv[1]) == L"--cache-contention-only") {
            ConcurrentCacheReadWrite(argv[2]);
            return 0;
        }
        Check(argc == 2, "expected legacy plugin dll");
        Installation install;
        const auto plugins = install.root / L"PLUGINS";
        const auto folder = plugins / L"LEGACY926" / L"group" / L"plugin";
        fs::create_directories(folder);
        fs::copy_file(argv[1], folder / L"LegacyFixture.dll");
        const auto discovered = Discover(plugins);
        Check(discovered.packages.size() == 1, "legacy DLL without a manifest was not discovered");
        Check(discovered.packages.front().legacyProfile == "mmd_plugin_auto", "wrong automatic legacy profile");
        Check(discovered.config.legacyMmdVersion == LegacyMmdVersion::V926, "LEGACY926 selects MMD 9.26 layout automatically");
        Check(!fs::exists(folder / L"plugin.json"), "discovery must not write manifests into user packages");
        Check(!GetModuleHandleW(L"LegacyFixture.dll"), "discovery executed the plugin");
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
        Check(fs::remove(cache), "start version selection with a cold discovery cache");
        CheckLegacyMmdVersion(plugins, id);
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
        auto bytes = ReadFile(folder / L"LegacyFixture.dll", 32 * 1024 * 1024);
        bytes.back() ^= 1; // Change identity without changing the export table.
        { std::ofstream output(folder / L"LegacyFixture.dll", std::ios::binary); output.write(bytes.data(), bytes.size()); }
        auto changed = Discover(plugins);
        Check(changed.packages.size() == 1 && changed.inspectedDlls == 1 && changed.cachedDlls == 1,
            "changed DLL must invalidate only its own record");
        Check(changed.packages.front().legacyProfile == "mmd_plugin_auto", "changed standard DLL uses generic ABI discovery");
        fs::copy_file(argv[1], folder / L"LegacyFixture.dll", fs::copy_options::overwrite_existing);
        std::ofstream(install.root / L"cache/plugins/legacy-discovery.json") << "broken cache";
        auto repaired = Discover(plugins);
        Check(repaired.packages.size() == 1 && repaired.inspectedDlls == 2, "corrupt cache must rebuild");
        fs::rename(folder, folder.parent_path() / L"自由分组");
        auto renamed = Discover(plugins);
        Check(renamed.packages.size() == 1 && renamed.packages.front().id == id, "stable ID across directory changes");
        fs::create_directory(plugins / L"ordinary");
        fs::copy_file(argv[1], plugins / L"ordinary/LegacyFixture.dll");
        const auto bounded = Discover(plugins);
        std::vector<std::string> duplicates;
        const auto resolved = Resolve(bounded, {}, &duplicates);
        Check(bounded.packages.size() == 2 && bounded.cachedDlls == 2 && bounded.inspectedDlls == 1 &&
              resolved.size() == 1 && resolved.front() == 0 && duplicates == std::vector<std::string>{id},
            "ordinary plugin folders are scanned, duplicate IDs keep first copy and report duplicate");
        ConcurrentCacheReadWrite(argv[1]);
        std::cout << "PASS automatic legacy discovery, cache, invalidation and ordinary plugin folders\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
