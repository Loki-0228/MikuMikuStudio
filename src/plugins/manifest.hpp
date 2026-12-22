#pragma once
#include "json.hpp"
#include "legacy_mmd_layout.hpp"
#include <array>
#include <set>

namespace mikumikustudio::plugins {
using Version = std::array<uint32_t, 3>;
Version ParseVersion(const std::string&);
struct ServiceRequirement { std::string id; uint32_t major, minor; };
struct Dependency { std::string id; Version minimum, maximum; };
struct Manifest {
    enum class Kind { Native, LegacyMme, LegacyMmdPlugin } kind = Kind::Native;
    fs::path file, package, entry;
    fs::path legacyHack;
    fs::path legacyDependencyPackage; // Original package root when the entry import is redirected.
    std::string legacyEntrySha256;
    std::string legacyProfile;
    LegacyMmdVersion legacyMmdVersion = LegacyMmdVersion::V932;
    bool hasLegacyFolderVersion = false;
    std::string id, name;
    Version version{}, minWindows{};
    uint32_t major = 1, minor = 0;
    bool optIn = false;
    bool implicitManifest = false;
    std::vector<std::string> capabilities;
    std::vector<ServiceRequirement> services;
    std::vector<Dependency> dependencies;
    std::vector<fs::path> nativeDependencies;
};
struct DiscoveryConfig {
    uint32_t maxDepth = 3;
    std::set<std::string> disabled, enabled;
    LegacyMmdVersion legacyMmdVersion = LegacyMmdVersion::V932;
};
struct Discovery { DiscoveryConfig config; std::vector<Manifest> packages; std::vector<std::string> diagnostics, errors; size_t inspectedDlls = 0, cachedDlls = 0; };
// Requires every component (including the root) to exist and not be a reparse point.
fs::path PackageFile(const fs::path& root, std::string_view relative);
// Resolve the app-owned provider from the absolute host installation directory.
fs::path LegacyComponentFile(const fs::path& install, std::string_view name);
Manifest ReadManifest(const fs::path&, const Log&);
Manifest ParseManifest(const fs::path&, const Json&, const Log&);
Manifest ReadAutomaticNative(const fs::path&, const Log&);
void DiscoverAdjacentDependencies(Manifest&);
Discovery Discover(const fs::path& root, bool useCache = true);
// Distinct binaries sharing an ID receive a deterministic short-hash suffix in
// Discover(). Identical duplicate IDs keep the first copy, report the ID in
// duplicateIds, and skip extras. Invalid ranges, missing dependencies and
// cycles never load.
std::vector<size_t> Resolve(const Discovery&, const Log&, std::vector<std::string>* duplicateIds = nullptr);
}
