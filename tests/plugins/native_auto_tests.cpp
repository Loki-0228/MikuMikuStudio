#include "manager.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include <fstream>
#include <cstdio>
using namespace mikumikustudio::plugins;
#define CHECK(x) do { if (!(x)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #x); } while(false)
namespace {
void Write(const fs::path& path, const std::string& text) { std::ofstream file(path, std::ios::binary); file << text; CHECK(bool(file)); }
void LoadAndInvoke(const fs::path& root, const std::string& id) {
    Manager manager(root / L"userdata", [](const std::string& message) { std::puts(message.c_str()); });
    manager.Load(root / L"PLUGINS");
    const auto status = manager.Status();
    CHECK(status.size() == 1 && status[0].id == id && status[0].stage == "started");
    CHECK(manager.Ui().commands.count(id + ".ping") == 1);
    UiClient caller{&manager.Ui(), "test.caller"};
    const auto api = manager.Ui().Api(caller); const auto command = id + ".ping";
    SetEnvironmentVariableW(L"MMS_NATIVE_AUTO_INVOKED", nullptr);
    CHECK(api.invoke(api.context, Text(command), {}, {}) == MMS_OK);
    CHECK(GetEnvironmentVariableW(L"MMS_NATIVE_AUTO_INVOKED", nullptr, 0) != 0);
    CHECK(manager.Stop() && manager.Ui().commands.empty());
}
void LongPackage(const fs::path& root, const fs::path& plain, const fs::path& embedded,
        const fs::path& dependency, const fs::path& manifest) {
    using mikumikustudio::win32_file_path::Extended;
    const auto plugins = root / L"PLUGINS";
    const auto package = plugins / std::wstring(120, L'p') / std::wstring(120, L'q');
    const auto entry = package / L"original-name.dll";
    const auto adjacent = package / L"native_auto_dependency.dll";
    CHECK(entry.native().size() > MAX_PATH && fs::create_directories(Extended(package)));
    fs::copy_file(dependency, Extended(adjacent));
    for (const auto& binary : {plain, embedded}) {
        fs::copy_file(binary, Extended(entry), fs::copy_options::overwrite_existing);
        const auto found = Discover(plugins);
        CHECK(found.errors.empty() && found.packages.size() == 1);
        const auto& m = found.packages.front();
        CHECK(m.entry == entry && m.package == package && m.nativeDependencies == std::vector<fs::path>{adjacent});
        CHECK(binary == embedded ? m.id == "org.example.embedded-native" : m.id.rfind("auto.native.", 0) == 0);
        LoadAndInvoke(root, m.id);
        CHECK(!GetModuleHandleW(entry.filename().c_str()) && !GetModuleHandleW(adjacent.filename().c_str()));
    }
    fs::copy_file(manifest, Extended(package / L"plugin.json"));
    const auto declared = Discover(plugins);
    CHECK(declared.errors.empty() && declared.packages.size() == 1);
    const auto& m = declared.packages.front();
    CHECK(m.file == package / L"plugin.json" && m.entry == entry && m.nativeDependencies == std::vector<fs::path>{adjacent});
    LoadAndInvoke(root, m.id);
    std::printf("PASS %zu-character native entry, %zu-character dependency, raw/embedded/external packages\n",
        entry.native().size(), adjacent.native().size());
}
}
int wmain(int argc, wchar_t** argv) {
    try {
        CHECK(argc == 5 || argc == 6);
        const auto base = fs::absolute(argv[1]) / (L"native-auto-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        CHECK(fs::create_directories(base));
        // Only the host's top-level Alembic path is reserved. A third-party
        // package can use the same file name for its own native entry.
        const auto helpers = base / L"reserved/plugins";
        CHECK(fs::create_directories(helpers / L"nested"));
        fs::copy_file(argv[2], helpers / L"MmsAlembicIO.dll");
        const auto nested = helpers / L"nested/MmsAlembicIO.dll";
        fs::copy_file(argv[2], nested);
        fs::copy_file(argv[4], nested.parent_path() / L"native_auto_dependency.dll");
        const auto selection = Discover(helpers);
        CHECK(selection.errors.empty() && selection.packages.size() == 1);
        CHECK(SamePath(selection.packages.front().entry, nested));
        for (bool embedded : {false, true}) {
            const auto root = base / (embedded ? L"embedded" : L"plain");
            const auto package = root / L"PLUGINS/third-party";
            CHECK(fs::create_directories(package));
            const auto entry = package / L"任意名称.dll";
            fs::copy_file(argv[embedded ? 3 : 2], entry);
            fs::copy_file(argv[4], package / L"native_auto_dependency.dll");
            SetEnvironmentVariableW(L"MMS_NATIVE_AUTO_ATTACHED", nullptr);
            auto discovered = Discover(root / L"PLUGINS");
            CHECK(discovered.errors.empty() && discovered.packages.size() == 1);
            const auto& m = discovered.packages.front(); const auto id = m.id;
            CHECK(m.kind == Manifest::Kind::Native && m.nativeDependencies.size() == 1 && SamePath(m.entry, entry));
            CHECK(!GetEnvironmentVariableW(L"MMS_NATIVE_AUTO_ATTACHED", nullptr, 0));
            CHECK(!GetModuleHandleW(entry.filename().c_str()));
            CHECK(!fs::exists(package / L"plugin.json"));
            if (embedded) CHECK(id == "org.example.embedded-native" && m.version == (Version{1,2,3}));
            else CHECK(id.rfind("auto.native.", 0) == 0);
            LoadAndInvoke(root, id);
            CHECK(!GetModuleHandleW(entry.filename().c_str()));
            const auto moved = root / L"PLUGINS/moved";
            fs::rename(package, moved);
            CHECK(Discover(root / L"PLUGINS").packages.front().id == id);
            Write(root / L"PLUGINS/config.json", "{\"schemaVersion\":1,\"maxDepth\":3,\"disabledPlugins\":[\"" + id + "\"]}");
            CHECK(Resolve(Discover(root / L"PLUGINS"), {}).empty());
            fs::remove(root / L"PLUGINS/config.json");
            Write(moved / L"plugin.json", "invalid json");
            auto invalid = Discover(root / L"PLUGINS"); CHECK(invalid.packages.empty() && !invalid.errors.empty());
            fs::remove(moved / L"plugin.json");
            // Identical copies keep the first entry and report the duplicate ID.
            fs::create_directory(root / L"PLUGINS/duplicate");
            fs::copy_file(moved / entry.filename(), root / L"PLUGINS/duplicate" / entry.filename());
            fs::copy_file(moved / L"native_auto_dependency.dll", root / L"PLUGINS/duplicate/native_auto_dependency.dll");
            const auto copies = Discover(root / L"PLUGINS");
            CHECK(copies.errors.empty() && copies.packages.size() == 2);
            std::vector<std::string> duplicates;
            CHECK(Resolve(copies, {}, &duplicates) == std::vector<size_t>{0});
            CHECK(duplicates == std::vector<std::string>{id});
        }
        if (argc == 6) LongPackage(base / L"long", argv[2], argv[3], argv[4], argv[5]);
        std::puts("PASS raw native DLL discovery, embedded metadata, dependency, UI registration and teardown");
        return 0;
    } catch (const std::exception& error) { std::fprintf(stderr, "FAIL %s\n", error.what()); return 1; }
}
