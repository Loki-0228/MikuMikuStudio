#include "manifest.hpp"
#include "legacy_discovery.hpp"
#include "loader_win32.hpp"
#include "mikumikustudio/win32_file_path.hpp"
#include <charconv>
#include <iterator>

namespace mikumikustudio::plugins {
namespace {
using win32_file_path::Extended;
using win32_file_path::Ordinary;
fs::path AbsolutePackagePath(const fs::path& path) {
    const auto ordinary = Ordinary(path.native());
    return (ordinary.is_absolute() ? ordinary : fs::absolute(ordinary)).lexically_normal();
}
void CheckId(const std::string& id) { if (!ValidId(id) || id == "mms" || id.rfind("mms.", 0) == 0) throw std::invalid_argument("invalid plugin ID: " + id); }
bool Plain(const fs::path& p) { auto a = GetFileAttributesW(Extended(p).c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT); }
void Unknown(const Json& j, std::initializer_list<const char*> known, const Log& log) {
    for (const auto& [key, value] : j.object)
        if (std::find(known.begin(), known.end(), key) == known.end() && log) log("ignored unknown field: " + key);
}
bool IsSha256Hex(std::string_view s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
std::string MakeUniqueId(const std::string& base, const std::string& digest, const std::set<std::string>& used) {
    constexpr size_t kMaxId = 128;
    const auto build = [&](const std::string& suffix) {
        const size_t keep = base.size() + suffix.size() <= kMaxId ? base.size() : (kMaxId > suffix.size() ? kMaxId - suffix.size() : 0);
        return base.substr(0, keep) + suffix;
    };
    for (size_t len : {size_t(8), size_t(12), size_t(16)}) {
        if (digest.size() >= len) {
            const auto candidate = build("." + digest.substr(0, len));
            if (ValidId(candidate) && candidate != "mms" && candidate.rfind("mms.", 0) != 0 && !used.count(candidate))
                return candidate;
        }
    }
    for (unsigned n = 2; n < 10000; ++n) {
        const auto candidate = build("-" + std::to_string(n));
        if (ValidId(candidate) && candidate != "mms" && candidate.rfind("mms.", 0) != 0 && !used.count(candidate))
            return candidate;
    }
    return {};
}
void DisambiguateDuplicateIds(Discovery& result, const Log& log) {
    std::set<std::wstring> explicitEntryNames;
    std::map<std::string, size_t> explicitCountById;
    std::set<std::string> usedIds;
    for (const auto& m : result.packages) {
        usedIds.insert(m.id);
        if (!m.implicitManifest) {
            ++explicitCountById[m.id];
            if (!m.entry.empty()) explicitEntryNames.insert(Lower(m.entry.filename().native()));
        }
    }
    std::map<std::string, std::vector<size_t>> groups;
    for (size_t i = 0; i < result.packages.size(); ++i) {
        const auto& m = result.packages[i];
        if (m.implicitManifest) {
            const bool sameIdExplicit = explicitCountById.count(m.id) && explicitCountById[m.id] == 1;
            const bool sameDllExplicit = !m.entry.empty() &&
                explicitEntryNames.count(Lower(m.entry.filename().native())) != 0;
            if (sameIdExplicit || sameDllExplicit) continue;
        }
        groups[m.id].push_back(i);
    }
    for (auto& [id, indices] : groups) {
        if (indices.size() < 2) continue;
        std::sort(indices.begin(), indices.end(), [&](size_t a, size_t b) {
            const auto& ma = result.packages[a];
            const auto& mb = result.packages[b];
            if (ma.implicitManifest != mb.implicitManifest) return !ma.implicitManifest;
            return Lower(ma.entry.lexically_normal().native()) < Lower(mb.entry.lexically_normal().native());
        });
        std::vector<std::string> digests(indices.size());
        for (size_t k = 0; k < indices.size(); ++k) {
            const auto& m = result.packages[indices[k]];
            if (IsSha256Hex(m.legacyEntrySha256)) digests[k] = m.legacyEntrySha256;
            else if (!m.entry.empty()) {
                try { digests[k] = Sha256(m.entry); } catch (const std::exception&) {}
            }
        }
        std::set<std::string> seenDigests;
        if (!digests[0].empty()) seenDigests.insert(digests[0]);
        for (size_t k = 1; k < indices.size(); ++k) {
            if (digests[k].empty() || seenDigests.count(digests[k])) continue;
            auto& m = result.packages[indices[k]];
            const auto candidate = MakeUniqueId(id, digests[k], usedIds);
            if (candidate.empty()) continue;
            if (log) log(id + ": reassigned duplicate ID for distinct binary " +
                         Utf8(m.entry.filename().native()) + " -> " + candidate);
            m.id = candidate;
            usedIds.insert(candidate);
            seenDigests.insert(digests[k]);
        }
    }
}
}
Version ParseVersion(const std::string& s) {
    Version v{}; size_t begin = 0;
    for (unsigned i = 0; i < 3; ++i) {
        auto end = s.find('.', begin); if (i == 2) end = s.size();
        if (end == std::string::npos || end == begin) throw std::invalid_argument("invalid version: " + s);
        auto result = std::from_chars(s.data() + begin, s.data() + end, v[i]);
        if (result.ec != std::errc{} || result.ptr != s.data() + end) throw std::invalid_argument("invalid version: " + s);
        begin = end + 1;
    }
    return v;
}
fs::path PackageFile(const fs::path& root, std::string_view relative) {
    if (relative.empty() || relative.find(':') != std::string_view::npos || relative.find('\0') != std::string_view::npos)
        throw std::invalid_argument("invalid package path");
    fs::path rel(Wide(relative)); if (rel.is_absolute() || rel.has_root_path()) throw std::invalid_argument("absolute package path");
    fs::path current = AbsolutePackagePath(root);
    // Check ancestors too: a regular package below a junction is still outside
    // the declared discovery tree. Do not canonicalize through that junction.
    for (fs::path p = current; !p.empty();) {
        if (!Plain(p)) throw std::invalid_argument("missing path or reparse point: " + Utf8(p.native()));
        auto parent = p.parent_path(); if (parent == p) break; p = parent;
    }
    for (const auto& part : rel) {
        const auto name = part.native();
        if (name.empty() || name == L"." || name == L".." || name.back() == L'.' || name.back() == L' ' || name.find_first_of(L"<>\"|?*") != std::wstring::npos)
            throw std::invalid_argument("non-canonical package path");
        current /= part; if (!Plain(current)) throw std::invalid_argument("missing file or reparse point: " + Utf8(current.native()));
    }
    if (!fs::is_regular_file(Extended(current))) throw std::invalid_argument("entry is not a file"); return current;
}
fs::path LegacyComponentFile(const fs::path& install, std::string_view name) {
    if (!install.is_absolute()) throw std::invalid_argument("component installation path must be absolute");
    if (fs::exists(Extended(install / Wide(name)))) return PackageFile(install, name);
    const auto absoluteInstall = AbsolutePackagePath(install);
    const auto root = absoluteInstall / L"plugins";
    std::vector<fs::path> found;
    size_t count = 0;
    if (fs::exists(Extended(root))) {
        if (!Plain(root)) throw std::invalid_argument("invalid component root");
        for (fs::recursive_directory_iterator it(Extended(root)), end; it != end; ++it) {
            if (++count > 32768 || it.depth() > 64) throw std::invalid_argument("component discovery limit");
            if (!Plain(it->path())) { it.disable_recursion_pending(); continue; }
            if (Lower(it->path().filename().native()) == Lower(Wide(name)))
                found.push_back(PackageFile(absoluteInstall, Utf8(Ordinary(it->path().native()).lexically_relative(absoluteInstall).native())));
        }
    }
    if (found.size() != 1) throw std::invalid_argument(std::string(name) +
        (found.empty() ? " compatibility component is missing" : " has ambiguous locations in PLUGINS"));
    return found.front();
}
Manifest ReadManifest(const fs::path& file, const Log& log) {
    const auto absolute = AbsolutePackagePath(file);
    PackageFile(absolute.parent_path(), Utf8(absolute.filename().native()));
    return ParseManifest(absolute, Json::Parse(ReadFile(Extended(absolute))), log);
}
Manifest ParseManifest(const fs::path& file, const Json& j, const Log& log) {
    Manifest m; m.file = AbsolutePackagePath(file); m.package = m.file.parent_path();
    PackageFile(m.package, Utf8(m.file.filename().native()));
    if (j.At("schemaVersion").UInt() != 1) throw std::invalid_argument("unsupported manifest schema");
    m.id = j.At("id").String(); CheckId(m.id); m.name = j.At("name").String();
    if (m.name.empty()) throw std::invalid_argument("empty name");
    m.version = ParseVersion(j.At("version").String());
    const auto kind = j.At("kind").String();
    if (kind != "native" && j.object.count("startup"))
        throw std::invalid_argument("startup requests require a native plugin");
    if (kind == "legacy_mme") {
        m.kind = Manifest::Kind::LegacyMme; m.major = m.minor = 0;
        if (j.At("architecture").String() != "x64") throw std::invalid_argument("expected x64");
        m.minWindows = ParseVersion(j.At("minWindows").String());
        if (j.At("reloadPolicy").String() != "restart") throw std::invalid_argument("expected restart reloadPolicy");
        m.entry = PackageFile(m.package, j.At("entry").String());
        if (j.object.count("hack")) m.legacyHack = PackageFile(m.package, j.At("hack").String());
        if (SamePath(m.entry, m.legacyHack) || Lower(m.entry.extension().native()) != L".dll" ||
            (!m.legacyHack.empty() && Lower(m.legacyHack.extension().native()) != L".dll"))
            throw std::invalid_argument("legacy MME requires two distinct DLLs");
        for (const auto* field : {"abi", "capabilities", "requiresServices", "dependencies", "nativeDependencies"})
            if (j.object.count(field)) throw std::invalid_argument(std::string("legacy MME does not use native ABI field: ") + field);
        Unknown(j, {"schemaVersion", "id", "name", "version", "kind", "entry", "hack", "architecture", "minWindows", "reloadPolicy"}, log);
        return m;
    }
    if (kind == "legacy_mmdplugin") {
        m.kind = Manifest::Kind::LegacyMmdPlugin; m.major = 3; m.minor = 0;
        if (j.At("architecture").String() != "x64" || j.At("reloadPolicy").String() != "restart")
            throw std::invalid_argument("legacy MMDPlugin requires x64 and restart");
        const auto profile = j.At("profile").String();
        m.legacyProfile = profile;
        if (j.object.count("optIn")) {
            const auto& optIn = j.At("optIn");
            if (optIn.kind != Json::Boolean) throw std::invalid_argument("optIn must be a boolean");
            m.optIn = optIn.text == "true";
        }
        if (profile == "device_reset_v1") m.major = 1;
        else if (profile == "device_reset_v2") m.major = 2;
        else if (profile == "window_observer_v4") m.major = 4;
        else if (profile == "dll_entry") m.major = 0;
        else if (profile != "window_observer_v3")
            throw std::invalid_argument("unsupported legacy MMDPlugin profile");
        m.minWindows = ParseVersion(j.At("minWindows").String());
        m.entry = PackageFile(m.package, j.At("entry").String());
        if (Lower(m.entry.extension().native()) != L".dll") throw std::invalid_argument("entry must be a DLL");
        m.legacyEntrySha256 = j.At("sha256").String();
        if (m.legacyEntrySha256.size() != 64 || m.legacyEntrySha256.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::invalid_argument("legacy MMDPlugin requires a lowercase SHA-256");
        constexpr std::string_view allowed[] = {"schemaVersion", "id", "name", "version", "kind", "entry", "sha256",
            "profile", "architecture", "minWindows", "reloadPolicy", "optIn"};
        for (const auto& field : j.object)
            if (std::find(std::begin(allowed), std::end(allowed), field.first) == std::end(allowed))
                throw std::invalid_argument("unsupported legacy MMDPlugin field: " + field.first);
        return m;
    }
    if (kind != "native") throw std::invalid_argument("unsupported plugin kind");
    if (j.object.count("optIn")) {
        const auto& optIn = j.At("optIn");
        if (optIn.kind != Json::Boolean) throw std::invalid_argument("optIn must be a boolean");
        m.optIn = optIn.text == "true";
    }
    const auto& abi = j.At("abi"); m.major = abi.At("major").UInt(); m.minor = abi.At("minMinor").UInt();
    if (m.major != 1 || m.minor != 0) throw std::invalid_argument("unsupported plugin ABI");
    if (j.At("architecture").String() != "x64") throw std::invalid_argument("expected x64");
    m.minWindows = ParseVersion(j.At("minWindows").String());
    if (j.At("reloadPolicy").String() != "restart") throw std::invalid_argument("expected restart reloadPolicy");
    m.entry = PackageFile(m.package, j.At("entry").String());
    if (Lower(m.entry.extension().native()) != L".dll") throw std::invalid_argument("entry must be a DLL");
    for (const auto& cap : j.At("capabilities").Items()) {
        auto s = cap.String(); if (!ValidId(s)) throw std::invalid_argument("invalid capability"); m.capabilities.push_back(s);
    }
    if (m.capabilities.empty()) throw std::invalid_argument("empty capabilities");
    std::set<std::string> serviceIds, dependencyIds;
    for (const auto& s : j.At("requiresServices").Items()) {
        ServiceRequirement r{s.At("id").String(), s.At("major").UInt(), s.At("minMinor").UInt()};
        if (!ValidId(r.id) || !serviceIds.insert(r.id).second) throw std::invalid_argument("invalid/duplicate required service");
        m.services.push_back(r);
    }
    for (const auto& d : j.At("dependencies").Items()) {
        Dependency dep{d.At("id").String(), ParseVersion(d.At("minVersion").String()), ParseVersion(d.At("maxVersionExclusive").String())};
        CheckId(dep.id); if (dep.minimum >= dep.maximum || !dependencyIds.insert(dep.id).second) throw std::invalid_argument("invalid/duplicate dependency");
        m.dependencies.push_back(dep);
    }
    std::set<std::wstring> paths;
    for (const auto& d : j.At("nativeDependencies").Items()) {
        auto p = PackageFile(m.package, d.String());
        if (SamePath(p, m.entry) || Lower(p.extension().native()) != L".dll" || !paths.insert(Lower(p.native())).second)
            throw std::invalid_argument("invalid/duplicate native dependency");
        m.nativeDependencies.push_back(p);
    }
    Unknown(j, {"schemaVersion", "id", "name", "version", "kind", "abi", "entry", "architecture", "minWindows", "capabilities", "requiresServices", "dependencies", "nativeDependencies", "reloadPolicy", "optIn", "startup"}, log);
    return m;
}
Discovery Discover(const fs::path& directory, bool useCache) {
    Discovery result; const fs::path root = AbsolutePackagePath(directory);
    auto log = [&](const std::string& s) { result.diagnostics.push_back(s); };
    auto fail = [&](const std::string& s) { log(s); result.errors.push_back(s); };
    if (!fs::exists(Extended(root))) return result;
    if (!Plain(root)) { fail("plugin root is a reparse point or unreadable"); return result; }
    const auto config = root / L"config.json";
    if (fs::exists(Extended(config))) try {
        PackageFile(root, "config.json"); auto j = Json::Parse(ReadFile(Extended(config))); DiscoveryConfig c;
        if (j.At("schemaVersion").UInt() != 1) throw std::invalid_argument("unsupported config schema");
        c.maxDepth = j.At("maxDepth").UInt();
        if (c.maxDepth > 64) throw std::invalid_argument("maxDepth exceeds 64");
        for (const auto& item : j.At("disabledPlugins").Items()) { auto id = item.String(); CheckId(id); c.disabled.insert(id); }
        if (j.object.count("enabledPlugins"))
            for (const auto& item : j.At("enabledPlugins").Items()) { auto id = item.String(); CheckId(id); c.enabled.insert(id); }
        Unknown(j, {"schemaVersion", "maxDepth", "disabledPlugins", "enabledPlugins"}, log);
        result.config = std::move(c);
    } catch (const std::exception& e) { log(std::string("config: ") + e.what() + "; using defaults"); }
    LegacyDiscovery automatic(root, result, useCache);
    size_t visited = 0;
    bool sawLegacy926 = false;
    bool sawLegacy932 = false;
    std::function<void(const fs::path&, uint32_t, bool, bool, LegacyMmdVersion)> scan =
        [&](const fs::path& dir, uint32_t depth, bool legacy, bool hasFolderVersion, LegacyMmdVersion folderVersion) {
        const auto recordPackages = [&](size_t before) {
            for (size_t i = before; i < result.packages.size(); ++i) {
                auto& pkg = result.packages[i];
                if (hasFolderVersion) {
                    pkg.hasLegacyFolderVersion = true;
                    pkg.legacyMmdVersion = folderVersion;
                    if (pkg.kind == Manifest::Kind::LegacyMme || pkg.kind == Manifest::Kind::LegacyMmdPlugin) {
                        if (folderVersion == LegacyMmdVersion::V926) sawLegacy926 = true;
                        else sawLegacy932 = true;
                    }
                }
            }
        };
        if (++visited > 32768) throw std::runtime_error("discovery directory limit");
        if ((depth || legacy) && GetFileAttributesW(Extended(dir / L"plugin.json").c_str()) != INVALID_FILE_ATTRIBUTES) {
            const size_t before = result.packages.size();
            try { result.packages.push_back(ReadManifest(dir / L"plugin.json", log)); }
            catch (const std::exception& e) { fail(Utf8((dir / L"plugin.json").native()) + ": " + e.what()); }
            recordPackages(before);
            return;
        }
        std::vector<fs::path> children;
        std::error_code ec;
        for (fs::directory_iterator it(Extended(dir), fs::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec)) {
            if (ec) { fail("directory read failed: " + Utf8(dir.native())); break; }
            children.push_back(dir / it->path().filename());
        }
        std::sort(children.begin(), children.end(), [](const auto& a, const auto& b) { return Lower(a.native()) < Lower(b.native()); });
        // Flat manifests take precedence over auto detection too. If one is
        // invalid, do not bypass it by loading a neighboring DLL automatically.
        bool flatManifest = false;
        if (!depth) for (const auto& p : children) {
                auto name = Lower(p.filename().native()); constexpr std::wstring_view suffix = L".plugin.json";
                if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                    flatManifest = true;
                    const size_t before = result.packages.size();
                    try { result.packages.push_back(ReadManifest(p, log)); }
                    catch (const std::exception& e) { fail(Utf8(p.native()) + ": " + e.what()); }
                    recordPackages(before);
                }
        }
        const auto isExcludedRuntimeStem = [](const std::wstring& stem) {
            if (stem == L"mmdplugin" || stem == L"mmhack" || stem == L"mmeffect" ||
                stem == L"mmdfacade" || stem == L"d3d9" || stem == L"ucrtbase")
                return true;
            for (const auto* prefix : {L"d3dx9_", L"vcruntime", L"msvcp", L"msvcr", L"python", L"cudart", L"api-ms-win-"})
                if (stem.rfind(prefix, 0) == 0) return true;
            return false;
        };
        const size_t dirPackagesBefore = result.packages.size();
        const std::wstring dirNameLower = Lower(dir.filename().native());
        fs::path sameNameDllCandidate;
        std::vector<fs::path> fallbackDllCandidates;
        for (const auto& p : children) {
            if (!Plain(p)) continue;
            if (fs::is_directory(Extended(p))) {
                // LEGACY932 / LEGACY926 are explicit namespaces, each with its own depth origin
                // and implied MMD x64 layout version.
                const auto folder = Lower(p.filename().native());
                if (!legacy && !depth && folder == L"legacy932") scan(p, 0, true, true, LegacyMmdVersion::V932);
                else if (!legacy && !depth && folder == L"legacy926") scan(p, 0, true, true, LegacyMmdVersion::V926);
                else if (depth < result.config.maxDepth) {
                    if (!legacy && !depth && folder == L"legacy")
                        log("config: top-level plugins/legacy has been replaced by legacy932 and legacy926; move plugins into legacy932 or legacy926");
                    scan(p, depth + 1, legacy, hasFolderVersion, folderVersion);
                }
            } else if (!flatManifest) {
                // Bundled adapters retain their specific static markers;
                // other native DLLs are identified by their direct ABI export.
                const auto name = Lower(p.filename().native());
                // The host loads its Alembic helper on first use. A nested DLL
                // with this name still belongs to the enclosing plugin package.
                if (name == L"mmdplugin.dll" || (!legacy && !depth && name == L"mmsalembicio.dll")) continue;
                if (Lower(p.extension().native()) == L".dll") {
                    const size_t before = result.packages.size();
                    bool native = false;
                    try { native = HasNativeFactory(PackageFile(dir, Utf8(p.filename().native()))); }
                    catch (const std::exception& e) { log(Utf8(p.native()) + ": DLL inspection: " + e.what()); }
                    if (native) {
                        try { result.packages.push_back(ReadAutomaticNative(p, log)); }
                        catch (const std::exception& e) { fail(Utf8(p.native()) + ": " + e.what()); }
                    } else if (!automatic.Inspect(p) && hasFolderVersion && depth >= 1) {
                        const auto stem = Lower(p.stem().native());
                        if (!isExcludedRuntimeStem(stem)) {
                            if (stem == dirNameLower) sameNameDllCandidate = p;
                            fallbackDllCandidates.push_back(p);
                        }
                    }
                    recordPackages(before);
                }
            }
        }
        if (!flatManifest && result.packages.size() == dirPackagesBefore) {
            const fs::path* promoted = nullptr;
            if (!sameNameDllCandidate.empty()) promoted = &sameNameDllCandidate;
            else if (fallbackDllCandidates.size() == 1) promoted = &fallbackDllCandidates.front();
            if (promoted) {
                const size_t before = result.packages.size();
                if (automatic.PromoteDllEntry(*promoted))
                    recordPackages(before);
            }
        }
    };
    try { scan(root, 0, false, false, LegacyMmdVersion::V932); } catch (const std::exception& e) { fail(e.what()); result.packages.clear(); }
    if (sawLegacy926 && !sawLegacy932) {
        result.config.legacyMmdVersion = LegacyMmdVersion::V926;
    } else if (sawLegacy926 && sawLegacy932) {
        log("legacy discovery: found plugins in both legacy926 and legacy932; enabling isolated per-layout 9.26 and 9.32 Facade views");
    }
    DisambiguateDuplicateIds(result, log);
    automatic.Save();
    return result;
}
std::vector<size_t> Resolve(const Discovery& d, const Log& log, std::vector<std::string>* duplicateIds) {
    // Explicit manifest packages (plugin.json / .plugin.json / embedded manifest)
    // take precedence over manifest-less loose DLLs that share the same ID or
    // the same entry DLL filename, preventing silent double-kill on accidental
    // loose-copy installs while preserving duplicate rejection for equal peers.
    std::set<std::wstring> explicitEntryNames;
    std::map<std::string, size_t> explicitCountById;
    for (const auto& m : d.packages) {
        if (!m.implicitManifest) {
            ++explicitCountById[m.id];
            if (!m.entry.empty()) explicitEntryNames.insert(Lower(m.entry.filename().native()));
        }
    }
    std::map<std::wstring, size_t> legacyEntries;
    std::vector<bool> superseded(d.packages.size(), false);
    std::map<std::string, std::vector<size_t>> ids;
    for (size_t i = 0; i < d.packages.size(); ++i) {
        const auto& m = d.packages[i];
        if (m.implicitManifest) {
            const bool sameIdExplicit = explicitCountById.count(m.id) && explicitCountById[m.id] == 1;
            const bool sameDllExplicit = !m.entry.empty() &&
                explicitEntryNames.count(Lower(m.entry.filename().native())) != 0;
            if (sameIdExplicit || sameDllExplicit) {
                superseded[i] = true;
                if (log) log(m.id + ": ignoring loose DLL without manifest superseded by explicit package");
                continue;
            }
        }
        ids[m.id].push_back(i);
        if (m.kind == Manifest::Kind::LegacyMmdPlugin && !m.entry.empty())
            legacyEntries.emplace(Lower(m.entry.lexically_normal().native()), i);
    }
    std::vector<unsigned> state(d.packages.size()); std::vector<size_t> order;
    if (duplicateIds) duplicateIds->clear();
    for (const auto& [id, entries] : ids) {
        if (entries.size() > 1) {
            if (duplicateIds && !d.config.disabled.count(id))
                duplicateIds->push_back(id);
            if (log) log(id + ": duplicate ID; keeping first copy and skipping duplicate");
            for (size_t k = 1; k < entries.size(); ++k) state[entries[k]] = 3;
        }
    }
    std::function<bool(size_t)> visit = [&](size_t n) {
        if (superseded[n]) return false;
        if (state[n]) return state[n] == 2;
        const auto& m = d.packages[n]; state[n] = 1;
        if (d.config.disabled.count(m.id) ||
            (m.optIn && !d.config.enabled.count(m.id))) {
            if (log) log(m.id + ": duplicate ID or disabled");
            state[n] = 3;
            return false;
        }
        bool ok = true;
        for (const auto& dep : m.dependencies) {
            auto i = ids.find(dep.id);
            if (i == ids.end()) { ok = false; break; }
            const size_t next = i->second.front(); const auto& target = d.packages[next];
            if (target.version < dep.minimum || target.version >= dep.maximum || !visit(next)) { ok = false; break; }
        }
        // A DLL can export both a plugin factory and a library API. Its start
        // initializes the services used by dependent start callbacks. Match
        // original full paths here, before per-package cache copies are made.
        if (ok && m.kind == Manifest::Kind::LegacyMmdPlugin && !legacyEntries.empty()) {
            for (const auto& path : m.nativeDependencies) {
                const auto target = legacyEntries.find(Lower(path.lexically_normal().native()));
                if (target != legacyEntries.end() && !visit(target->second)) { ok = false; break; }
            }
        }
        state[n] = ok ? 2 : 3; if (ok) order.push_back(n); else if (log) log(m.id + ": unavailable dependency, version conflict or cycle"); return ok;
    };
    for (const auto& [id, entries] : ids) {
        visit(entries.front());
    }
    return order;
}
}
