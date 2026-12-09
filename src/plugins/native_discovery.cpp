#include "manifest.hpp"
#include "loader_win32.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include <optional>

namespace mikumikustudio::plugins {
namespace {
std::optional<std::string> EmbeddedManifest(const fs::path& file) {
    // Data-only mapping never runs DllMain or resolves imported dependencies.
    struct Mapping {
        HMODULE handle;
        ~Mapping() { if (handle) FreeLibrary(handle); }
    } mapping{LoadLibraryExW(win32_file_path::Extended(file).c_str(), nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)};
    if (!mapping.handle) throw std::runtime_error("cannot read embedded native metadata");
    const auto resource = FindResourceW(mapping.handle, L"MMS_PLUGIN_MANIFEST_V1", MAKEINTRESOURCEW(10));
    if (!resource) {
        const auto error = GetLastError();
        if (error == ERROR_RESOURCE_TYPE_NOT_FOUND || error == ERROR_RESOURCE_NAME_NOT_FOUND ||
            error == ERROR_RESOURCE_DATA_NOT_FOUND) return {};
        throw std::runtime_error("cannot locate embedded native metadata");
    }
    const auto size = SizeofResource(mapping.handle, resource);
    const auto data = LockResource(LoadResource(mapping.handle, resource));
    if (!data || !size || size > 1024 * 1024) throw std::invalid_argument("invalid embedded native metadata size");
    return std::string(static_cast<const char*>(data), size);
}

std::string DefaultId(const fs::path& file) {
    // Content updates and moving a package preserve its settings identity.
    // Equal filenames intentionally share an ID and are rejected as duplicates.
    const auto name = Utf8(Lower(file.filename().native()));
    uint64_t hash = 14695981039346656037ull;
    for (const unsigned char ch : name) { hash ^= ch; hash *= 1099511628211ull; }
    constexpr char hex[] = "0123456789abcdef";
    std::string id = "auto.native.";
    for (int shift = 60; shift >= 0; shift -= 4) id += hex[(hash >> shift) & 15];
    return id;
}

void AdjacentDependencies(Manifest& manifest) {
    wchar_t systemPath[32768];
    const auto n = GetSystemDirectoryW(systemPath, 32768);
    if (!n || n >= 32768) throw std::runtime_error("cannot locate system directory");
    const fs::path system(std::wstring(systemPath, n));
    std::set<std::wstring> visited;
    std::function<void(const fs::path&)> visit = [&](const fs::path& file) {
        if (!visited.insert(Lower(file.filename().native())).second) return;
        if (visited.size() > 256) throw std::invalid_argument("automatic native dependency limit");
        for (const auto& name : InspectPe(file).imports) {
            const auto lower = Lower(Wide(name));
            if (fs::path(lower).filename().native() != lower || lower.find(L':') != std::wstring::npos)
                throw std::invalid_argument("non-canonical native import name");
            if (manifest.kind == Manifest::Kind::LegacyMmdPlugin &&
                    (lower == L"mmdplugin.dll" || lower == L"mmdfacade.dll" || lower == L"mikumikudance.exe")) continue;
            if (lower.rfind(L"api-ms-", 0) == 0 || lower.rfind(L"ext-ms-", 0) == 0 ||
                fs::is_regular_file(system / lower) || visited.count(lower)) continue;
            const auto adjacent = manifest.package / Wide(name);
            if (!fs::exists(win32_file_path::Extended(adjacent))) continue; // Loader reports missing dependencies before executing code.
            const auto checked = PackageFile(manifest.package, name);
            manifest.nativeDependencies.push_back(checked);
            visit(checked);
        }
    };
    visit(manifest.entry);
}
}

void DiscoverAdjacentDependencies(Manifest& manifest) { AdjacentDependencies(manifest); }

Manifest ReadAutomaticNative(const fs::path& file, const Log& log) {
    const auto entry = PackageFile(file.parent_path(), Utf8(file.filename().native()));
    if (const auto metadata = EmbeddedManifest(entry)) {
        auto json = Json::Parse(*metadata);
        if (json.At("kind").String() != "native") throw std::invalid_argument("embedded metadata requires native kind");
        // The resource belongs to this DLL even if it was renamed after build.
        Json name; name.kind = Json::StringValue; name.text = Utf8(entry.filename().native());
        json.object["entry"] = std::move(name);
        return ParseManifest(entry, json, log);
    }
    Manifest manifest;
    manifest.file = manifest.entry = entry; manifest.package = entry.parent_path();
    manifest.id = DefaultId(entry); manifest.name = Utf8(entry.stem().native());
    manifest.version = {0, 0, 0}; manifest.minWindows = {6, 1, 0};
    manifest.implicitManifest = true;
    AdjacentDependencies(manifest);
    if (log) log(manifest.id + ": native DLL discovered without a manifest; using ABI 1.0 and filename identity");
    return manifest;
}
}
