#pragma once

#include "../plugins/json.hpp"
#include <mms/physics_backend.h>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace mikumikustudio::physics_engine_settings {

// Host-side model of the engine-settings document a physics solver returns
// from MmsPhysicsSolverWithSettingsV1::settingsSchema. The document is UTF-8
// JSON owned by the solver; the host copies it into this schema before the
// dialog or the creation path uses it.
struct Localized {
    std::wstring zh, en, ja;
};
// 0 = Japanese, 1 = English, 2 = Chinese, matching MMDApp::EnglishUI().
const std::wstring& Pick(const Localized& text, int language) noexcept;

struct Option {
    std::string value;
    Localized label;
    bool available = true;
    Localized note;
    bool hasNote = false;
};

enum class Kind { Enum, Int, Float, Bool };

struct Item {
    std::string id;
    Kind kind = Kind::Bool;
    Localized label;
    // Canonical JSON spelling of the default: an option value, a decimal
    // integer, a decimal float, or "true"/"false".
    std::string defaultValue;
    bool hasMinimum = false, hasMaximum = false;
    double minimum = 0, maximum = 0;
    std::vector<Option> options;
};

struct Schema {
    std::vector<Item> items;
    bool Empty() const noexcept { return items.empty(); }
    const Item* Find(std::string_view id) const noexcept;
};

inline constexpr std::size_t kMaximumSchemaBytes = 64u * 1024u;
inline constexpr std::size_t kMaximumValuesBytes = 64u * 1024u;
inline constexpr std::size_t kMaximumItems = 64;
inline constexpr std::size_t kMaximumOptions = 128;
inline constexpr std::size_t kMaximumIdBytes = 64;
inline constexpr std::size_t kMaximumEngineKeyBytes = 256;

// Bounded, strict parser. Rejects unknown kinds, duplicate ids, missing or
// empty labels, enum defaults outside the option list, numeric defaults
// outside the declared range and documents above the byte bound.
bool ParseSchema(std::string_view json, Schema& schema, std::string& error);

// Parses a persisted values object into exactly the schema ids. Unknown ids
// are dropped, missing ids take the item default, and invalid or unavailable
// values are repaired to the default with repaired=true. Invalid JSON is
// treated as an empty object (all defaults).
bool ParseValues(const Schema& schema, std::string_view json,
                 plugins::Json& values, bool& repaired);

// Serializes a normalized values object. Strings are escaped; the result is
// bounded by kMaximumValuesBytes.
std::string SerializeValues(const plugins::Json& values);

// Convenience: defaults only, and parse+repair+serialize in one step.
std::string DefaultValuesJson(const Schema& schema);
std::string NormalizeValuesJson(const Schema& schema, std::string_view json,
                                bool* repaired = nullptr);

// Per-engine values live in the ordinary host settings store
// (data/settings.json beside the EXE) under this section, one object member
// per engine display name.
inline constexpr const char* kSettingsSection = "physicsEngineSettings";

// Empty when absent, unreadable or the engine key is invalid. Never throws.
std::string LoadPersisted(std::string_view engine);
// Merges the engine's values into the settings section. False on IO/validation
// failure; the previous file is left untouched.
bool SavePersisted(std::string_view engine, std::string_view valuesJson);
// Test seam: the same operations against an explicit settings file.
std::string LoadPersistedAt(const std::filesystem::path& settingsFile, std::string_view engine);
bool SavePersistedAt(const std::filesystem::path& settingsFile, std::string_view engine,
                     std::string_view valuesJson);

// Reads the solver's schema, loads the persisted values for its display name,
// sanitizes them and calls MmsPhysicsSolverWithSettingsV1::applySettings before
// the first world creation. MMS_OK when the solver has no engine settings.
MmsResult ApplyPersisted(MmsHandle solver);
MmsResult ApplyPersistedAt(const std::filesystem::path& settingsFile, MmsHandle solver);

}
