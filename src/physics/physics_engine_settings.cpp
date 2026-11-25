#include "physics_engine_settings.hpp"
#include "../plugins/physics_solver_registry.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/system_settings.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>

namespace mikumikustudio::physics_engine_settings {
namespace {

using plugins::Json;

bool ValidId(std::string_view id) {
    if (id.empty() || id.size() > kMaximumIdBytes) return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) return false;
    return true;
}

void Quote(std::string& out, std::string_view value) {
    out += '"';
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
        else if (c < 32) { out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15]; }
        else out += char(c);
    }
    out += '"';
}

bool IntegerText(std::string_view text, std::int64_t& value) {
    if (text.empty()) return false;
    std::size_t pos = 0;
    bool negative = false;
    if (text[0] == '-') { negative = true; pos = 1; }
    if (pos == text.size()) return false;
    if (text[pos] == '0' && text.size() - pos > 1) return false;
    std::uint64_t magnitude = 0;
    for (; pos < text.size(); ++pos) {
        const char c = text[pos];
        if (c < '0' || c > '9') return false;
        magnitude = magnitude * 10 + std::uint64_t(c - '0');
        if (magnitude > (std::uint64_t(1) << 62)) return false;
    }
    value = negative ? -std::int64_t(magnitude) : std::int64_t(magnitude);
    return true;
}

bool FloatText(std::string_view text, double& value) {
    if (text.empty()) return false;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value,
                                        std::chars_format::general);
    return parsed.ec == std::errc() && parsed.ptr == text.data() + text.size() &&
        std::isfinite(value);
}

std::string FormatFloat(double value) {
    char text[64];
    const auto result = std::to_chars(text, text + sizeof text, value);
    return result.ec == std::errc() ? std::string(text, result.ptr) : std::string();
}

bool LocalizedText(const Json& value, Localized& out) {
    if (value.kind != Json::Object) return false;
    const auto read = [&](const char* key, std::wstring& text) {
        const auto found = value.object.find(key);
        if (found == value.object.end()) return true;
        if (found->second.kind != Json::StringValue) return false;
        try { text = plugins::Wide(found->second.text); } catch (...) { return false; }
        return true;
    };
    if (!read("zh", out.zh) || !read("en", out.en) || !read("ja", out.ja)) return false;
    return !out.zh.empty() || !out.en.empty() || !out.ja.empty();
}

bool OptionalLocalized(const Json& owner, const char* key, Localized& out, bool& present) {
    const auto found = owner.object.find(key);
    if (found == owner.object.end()) { present = false; return true; }
    if (!LocalizedText(found->second, out)) return false;
    present = true;
    return true;
}

bool ItemKind(const Json& value, Kind& kind) {
    if (value.kind != Json::StringValue) return false;
    const auto& text = value.text;
    if (text == "enum") kind = Kind::Enum;
    else if (text == "int") kind = Kind::Int;
    else if (text == "float") kind = Kind::Float;
    else if (text == "bool") kind = Kind::Bool;
    else return false;
    return true;
}

bool NumberBounds(const Json& item, Item& out, std::string& error, bool integral) {
    const auto read = [&](const char* key, bool& present, double& value) {
        const auto found = item.object.find(key);
        if (found == item.object.end()) { present = false; return true; }
        if (found->second.kind != Json::Number) return false;
        if (integral) {
            std::int64_t parsed = 0;
            if (!IntegerText(found->second.text, parsed)) return false;
            value = double(parsed);
            present = true;
            return true;
        }
        if (!FloatText(found->second.text, value)) return false;
        present = true;
        return true;
    };
    if (!read("min", out.hasMinimum, out.minimum) || !read("max", out.hasMaximum, out.maximum)) {
        error = integral ? "item " + out.id + ": min/max must be integers"
                         : "item " + out.id + ": min/max must be finite numbers";
        return false;
    }
    if (out.hasMinimum && out.hasMaximum && out.minimum > out.maximum) {
        error = "item " + out.id + ": min exceeds max";
        return false;
    }
    return true;
}

bool ParseItem(const Json& value, Item& item, std::string& error) {
    if (value.kind != Json::Object) { error = "item must be an object"; return false; }
    const auto id = value.object.find("id");
    if (id == value.object.end() || id->second.kind != Json::StringValue ||
        !ValidId(id->second.text)) { error = "item has an invalid id"; return false; }
    item.id = id->second.text;
    const auto kind = value.object.find("kind");
    if (kind == value.object.end() || !ItemKind(kind->second, item.kind)) {
        error = "item " + item.id + ": unknown kind";
        return false;
    }
    const auto label = value.object.find("label");
    if (label == value.object.end() || !LocalizedText(label->second, item.label)) {
        error = "item " + item.id + ": label must be a non-empty object with zh/en/ja";
        return false;
    }
    const auto def = value.object.find("default");
    if (def == value.object.end()) { error = "item " + item.id + ": missing default"; return false; }

    switch (item.kind) {
    case Kind::Enum: {
        if (def->second.kind != Json::StringValue) { error = "item " + item.id + ": default must be a string"; return false; }
        const auto options = value.object.find("options");
        if (options == value.object.end() || options->second.kind != Json::Array ||
            options->second.array.empty() || options->second.array.size() > kMaximumOptions) {
            error = "item " + item.id + ": options must be a non-empty bounded array";
            return false;
        }
        for (const auto& raw : options->second.array) {
            if (raw.kind != Json::Object) { error = "item " + item.id + ": option must be an object"; return false; }
            Option option;
            const auto optionValue = raw.object.find("value");
            if (optionValue == raw.object.end() || optionValue->second.kind != Json::StringValue ||
                optionValue->second.text.empty() || optionValue->second.text.size() > 128) {
                error = "item " + item.id + ": option has an invalid value";
                return false;
            }
            option.value = optionValue->second.text;
            const auto available = raw.object.find("available");
            if (available != raw.object.end()) {
                if (available->second.kind != Json::Boolean) {
                    error = "item " + item.id + ": option available must be a boolean";
                    return false;
                }
                option.available = available->second.text == "true";
            }
            const auto optionLabel = raw.object.find("label");
            if (optionLabel != raw.object.end()) {
                if (!LocalizedText(optionLabel->second, option.label)) {
                    error = "item " + item.id + ": option label must be a non-empty object with zh/en/ja";
                    return false;
                }
            } else {
                try {
                    const auto wide = plugins::Wide(option.value);
                    option.label.zh = option.label.en = option.label.ja = wide;
                } catch (...) {
                    error = "item " + item.id + ": option label is not valid UTF-8";
                    return false;
                }
            }
            if (!OptionalLocalized(raw, "note", option.note, option.hasNote)) {
                error = "item " + item.id + ": option note must be a localized string";
                return false;
            }
            if (!item.options.empty() && std::any_of(item.options.begin(), item.options.end(),
                    [&](const Option& other) { return other.value == option.value; })) {
                error = "item " + item.id + ": duplicate option value";
                return false;
            }
            item.options.push_back(std::move(option));
        }
        bool found = false;
        for (const auto& option : item.options)
            if (option.value == def->second.text && option.available) found = true;
        if (!found) { error = "item " + item.id + ": default is not an available option"; return false; }
        item.defaultValue = def->second.text;
        return true;
    }
    case Kind::Int: {
        if (def->second.kind != Json::Number) { error = "item " + item.id + ": default must be an integer"; return false; }
        std::int64_t parsed = 0;
        if (!IntegerText(def->second.text, parsed)) { error = "item " + item.id + ": default must be an integer"; return false; }
        if (!NumberBounds(value, item, error, true)) return false;
        if ((item.hasMinimum && double(parsed) < item.minimum) ||
            (item.hasMaximum && double(parsed) > item.maximum)) {
            error = "item " + item.id + ": default is outside min/max";
            return false;
        }
        item.defaultValue = std::to_string(parsed);
        return true;
    }
    case Kind::Float: {
        if (def->second.kind != Json::Number) { error = "item " + item.id + ": default must be a number"; return false; }
        double parsed = 0;
        if (!FloatText(def->second.text, parsed)) { error = "item " + item.id + ": default must be finite"; return false; }
        if (!NumberBounds(value, item, error, false)) return false;
        if ((item.hasMinimum && parsed < item.minimum) || (item.hasMaximum && parsed > item.maximum)) {
            error = "item " + item.id + ": default is outside min/max";
            return false;
        }
        item.defaultValue = FormatFloat(parsed);
        return !item.defaultValue.empty();
    }
    case Kind::Bool:
        if (def->second.kind != Json::Boolean) { error = "item " + item.id + ": default must be a boolean"; return false; }
        item.defaultValue = def->second.text;
        return true;
    }
    return false;
}

bool DefaultBool(const Item& item) { return item.defaultValue == "true"; }

Json StringValue(std::string text) {
    Json value; value.kind = Json::StringValue; value.text = std::move(text); return value;
}
Json NumberValue(std::string text) {
    Json value; value.kind = Json::Number; value.text = std::move(text); return value;
}
Json BooleanValue(bool value) {
    Json json; json.kind = Json::Boolean; json.text = value ? "true" : "false"; return json;
}

void SerializeInto(std::string& out, const Json& value) {
    switch (value.kind) {
    case Json::Null: out += "null"; break;
    case Json::Boolean: case Json::Number: out += value.text; break;
    case Json::StringValue: Quote(out, value.text); break;
    case Json::Array:
        out += '[';
        for (std::size_t i = 0; i < value.array.size(); ++i) {
            if (i) out += ',';
            SerializeInto(out, value.array[i]);
        }
        out += ']';
        break;
    case Json::Object:
        out += '{';
        for (auto item = value.object.begin(); item != value.object.end(); ++item) {
            if (item != value.object.begin()) out += ',';
            Quote(out, item->first);
            out += ':';
            SerializeInto(out, item->second);
        }
        out += '}';
        break;
    }
}

bool ValidEngineKey(std::string_view engine) {
    if (engine.empty() || engine.size() > kMaximumEngineKeyBytes) return false;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, engine.data(), int(engine.size()),
                               nullptr, 0) > 0;
}

}  // namespace

const std::wstring& Pick(const Localized& text, int language) noexcept {
    if (language == 2 && !text.zh.empty()) return text.zh;
    if (language == 1 && !text.en.empty()) return text.en;
    if (language == 0 && !text.ja.empty()) return text.ja;
    if (!text.en.empty()) return text.en;
    if (!text.zh.empty()) return text.zh;
    return text.ja;
}

const Item* Schema::Find(std::string_view id) const noexcept {
    for (const auto& item : items)
        if (item.id == id) return &item;
    return nullptr;
}

bool ParseSchema(std::string_view json, Schema& schema, std::string& error) {
    schema.items.clear();
    error.clear();
    Json root;
    try { root = Json::Parse(json, kMaximumSchemaBytes); }
    catch (...) { error = "schema is not valid JSON or exceeds the size limit"; return false; }
    if (root.kind != Json::Object) { error = "schema root must be an object"; return false; }
    const auto version = root.object.find("schemaVersion");
    if (version == root.object.end() || version->second.kind != Json::Number ||
        version->second.text != "1") { error = "unsupported schemaVersion"; return false; }
    const auto items = root.object.find("items");
    if (items == root.object.end() || items->second.kind != Json::Array) {
        error = "schema items must be an array";
        return false;
    }
    if (items->second.array.size() > kMaximumItems) { error = "schema has too many items"; return false; }
    for (const auto& raw : items->second.array) {
        Item item;
        if (!ParseItem(raw, item, error)) { schema.items.clear(); return false; }
        if (schema.Find(item.id)) { error = "duplicate item id: " + item.id; schema.items.clear(); return false; }
        schema.items.push_back(std::move(item));
    }
    return true;
}

bool ParseValues(const Schema& schema, std::string_view json, Json& values, bool& repaired) {
    repaired = false;
    values = Json{};
    values.kind = Json::Object;
    Json source;
    if (!json.empty()) {
        try { source = Json::Parse(json, kMaximumValuesBytes); }
        catch (...) { repaired = true; }
    }
    const bool usable = source.kind == Json::Object;
    if (!json.empty() && !usable) repaired = true;
    for (const auto& item : schema.items) {
        Json stored;
        bool present = false;
        if (usable) {
            const auto found = source.object.find(item.id);
            if (found != source.object.end()) { stored = found->second; present = true; }
        }
        Json normalized;
        switch (item.kind) {
        case Kind::Enum: {
            bool matched = false;
            if (present && stored.kind == Json::StringValue) {
                for (const auto& option : item.options) {
                    if (option.value == stored.text && option.available) { matched = true; break; }
                }
            }
            if (!matched && present) repaired = true;
            normalized = StringValue(matched ? stored.text : item.defaultValue);
            break;
        }
        case Kind::Int: {
            std::int64_t parsed = 0;
            bool matched = present && stored.kind == Json::Number;
            if (matched) {
                matched = IntegerText(stored.text, parsed);
                if (matched && ((item.hasMinimum && double(parsed) < item.minimum) ||
                                (item.hasMaximum && double(parsed) > item.maximum))) matched = false;
            }
            if (!matched && present) repaired = true;
            normalized = NumberValue(matched ? std::to_string(parsed) : item.defaultValue);
            break;
        }
        case Kind::Float: {
            double parsed = 0;
            bool matched = present && stored.kind == Json::Number;
            if (matched) {
                matched = FloatText(stored.text, parsed);
                if (matched && ((item.hasMinimum && parsed < item.minimum) ||
                                (item.hasMaximum && parsed > item.maximum))) matched = false;
            }
            if (!matched && present) repaired = true;
            normalized = NumberValue(matched ? stored.text : item.defaultValue);
            break;
        }
        case Kind::Bool: {
            bool matched = present && stored.kind == Json::Boolean;
            if (!matched && present) repaired = true;
            normalized = BooleanValue(matched ? stored.text == "true" : DefaultBool(item));
            break;
        }
        }
        values.object.emplace(item.id, std::move(normalized));
    }
    return true;
}

std::string SerializeValues(const Json& values) {
    std::string out;
    SerializeInto(out, values);
    if (out.size() > kMaximumValuesBytes) return {};
    return out;
}

std::string DefaultValuesJson(const Schema& schema) {
    bool repaired = false;
    Json values;
    ParseValues(schema, {}, values, repaired);
    return SerializeValues(values);
}

std::string NormalizeValuesJson(const Schema& schema, std::string_view json, bool* repaired) {
    bool changed = false;
    Json values;
    ParseValues(schema, json, values, changed);
    if (repaired) *repaired = changed;
    return SerializeValues(values);
}

std::string LoadPersistedAt(const std::filesystem::path& settingsFile, std::string_view engine) {
    if (settingsFile.empty() || !ValidEngineKey(engine)) return {};
    try {
        std::string section;
        const auto result = system_settings::Store(settingsFile).ReadSection(kSettingsSection, section);
        if (result != system_settings::Result::Ok) return {};
        const auto root = Json::Parse(section, kMaximumValuesBytes);
        if (root.kind != Json::Object) return {};
        const auto found = root.object.find(std::string(engine));
        if (found == root.object.end() || found->second.kind != Json::Object) return {};
        return SerializeValues(found->second);
    } catch (...) { return {}; }
}

bool SavePersistedAt(const std::filesystem::path& settingsFile, std::string_view engine,
                     std::string_view valuesJson) {
    if (settingsFile.empty() || !ValidEngineKey(engine)) return false;
    try {
        const auto values = Json::Parse(valuesJson, kMaximumValuesBytes);
        if (values.kind != Json::Object) return false;
        const auto normalized = SerializeValues(values);
        if (normalized.empty()) return false;
        std::string section = "{";
        Quote(section, engine);
        section += ':';
        section += normalized;
        section += '}';
        return system_settings::Store(settingsFile).WriteSection(kSettingsSection, section) ==
            system_settings::Result::Ok;
    } catch (...) { return false; }
}

std::string LoadPersisted(std::string_view engine) {
    return LoadPersistedAt(system_settings::Path(), engine);
}

bool SavePersisted(std::string_view engine, std::string_view valuesJson) {
    return SavePersistedAt(system_settings::Path(), engine, valuesJson);
}

MmsResult ApplyPersistedAt(const std::filesystem::path& settingsFile, MmsHandle solver) {
    if (!physics_solver::HasEngineSettings(solver)) return MMS_OK;
    const auto schemaJson = physics_solver::EngineSettingsSchemaJson(solver);
    if (schemaJson.empty()) return MMS_OK;
    Schema schema;
    std::string error;
    if (!ParseSchema(schemaJson, schema, error)) {
        runtime_log::Trace("PHYSICS engine settings schema rejected: %s", error.c_str());
        return MMS_E_UNSUPPORTED;
    }
    const auto engine = physics_solver::EngineNameUtf8(solver);
    const auto persisted = LoadPersistedAt(settingsFile, engine);
    const auto values = NormalizeValuesJson(schema, persisted);
    if (values.empty()) {
        runtime_log::Trace("PHYSICS engine settings values rejected for %s", engine.c_str());
        return MMS_E_FAILED;
    }
    return physics_solver::ApplyEngineSettings(solver, values);
}

MmsResult ApplyPersisted(MmsHandle solver) {
    return ApplyPersistedAt(system_settings::Path(), solver);
}

}
