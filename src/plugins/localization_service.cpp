#include "localization_service.hpp"
#include "json.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace mikumikustudio::plugins {
namespace {

MmsString ToMmsString(const char* s) noexcept {
    MmsString out{};
    if (!s) return out;
    out.data = s;
    out.bytes = static_cast<uint64_t>(std::strlen(s));
    return out;
}

std::string FromMmsString(const MmsString& s) {
    if (!s.data || s.bytes == 0) return {};
    return std::string(s.data, s.bytes);
}

std::string AsciiLower(const std::string& in) {
    std::string out = in;
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

bool EqualsInsensitive(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca == cb) continue;
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return true;
}

std::string ReplaceSubstring(const std::string& input, const std::string& pattern,
                             const std::string& replacement, bool caseSensitive,
                             bool& changed) {
    changed = false;
    if (pattern.empty()) return input;
    const std::string haystack = caseSensitive ? input : AsciiLower(input);
    const std::string needle = caseSensitive ? pattern : AsciiLower(pattern);
    std::string out;
    size_t pos = 0;
    while (pos < input.size()) {
        const size_t hit = haystack.find(needle, pos);
        if (hit == std::string::npos) {
            out.append(input, pos, std::string::npos);
            break;
        }
        out.append(input, pos, hit - pos);
        out.append(replacement);
        pos = hit + pattern.size();
        changed = true;
    }
    return changed ? out : input;
}

template <typename T>
MmsHeader MakeHeader() noexcept {
    MmsHeader h{};
    h.size = static_cast<uint32_t>(sizeof(T));
    h.major = 1;
    h.minor = 0;
    return h;
}

bool CheckHeader(const MmsHeader& h, uint32_t expectedSize) noexcept {
    return h.size >= expectedSize && h.major == 1 && h.minor == 0;
}

} // namespace

LocalizationService& GlobalLocalizationService() {
    static LocalizationService instance;
    return instance;
}

LocalizationService::LocalizationService() {
    // Built-in languages in default cycling order: en -> ja -> zh-CN.
    languages_.push_back({nextHandle_++, "mms.host", 0, "en", "English", "Tahoma"});
    languages_.push_back({nextHandle_++, "mms.host", 0, "ja", u8"日本語", "MS PGothic"});
    languages_.push_back({nextHandle_++, "mms.host", 0, "zh-CN", u8"简体中文", "Microsoft YaHei UI"});
    currentLanguage_ = "en";

    // Register core host module scopes so exported tables are readable by default.
    modules_["mms.core"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.core", "MMS Core"};
    modules_["mms.menu.file"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.file", "File Menu"};
    modules_["mms.menu.edit"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.edit", "Edit Menu"};
    modules_["mms.menu.view"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.view", "View Menu"};
    modules_["mms.menu.background"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.background", "Background Menu"};
    modules_["mms.menu.help"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.help", "Help Menu"};
    modules_["mms.panel.camera"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.panel.camera", "Camera Panel"};
    modules_["mms.panel.shadow"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.panel.shadow", "Shadow Panel"};
    modules_["mms.dialog.settings"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.dialog.settings", "System Settings"};
    modules_["mms.dialog.progress"] = {"mms.host", MMS_I18N_SCOPE_HOST_MODULE, "mms.dialog.progress", "Progress Dialog"};
}

const char* LocalizationService::Intern(const std::string& value) const {
    auto it = internMap_.find(value);
    if (it != internMap_.end()) return it->second;
    internPool_.push_back(value);
    const char* ptr = internPool_.back().c_str();
    internMap_.emplace(internPool_.back(), ptr);
    return ptr;
}

MmsResult LocalizationService::CopyOutUtf8(const std::string& value, char* outBuf,
                                           uint32_t capacity, uint32_t* outBytes) const {
    const uint32_t needed = static_cast<uint32_t>(value.size());
    if (outBytes) *outBytes = needed;
    if (!outBuf || capacity == 0) return MMS_E_MEMORY;
    if (capacity <= needed) {
        std::memcpy(outBuf, value.data(), capacity - 1);
        outBuf[capacity - 1] = '\0';
        return MMS_E_MEMORY;
    }
    if (needed > 0) std::memcpy(outBuf, value.data(), needed);
    outBuf[needed] = '\0';
    return MMS_OK;
}

void LocalizationService::InvalidateCacheLocked() noexcept {
    translateCache_.clear();
}

unsigned char LocalizationService::LegacyUiByteForCode(const std::string& code) noexcept {
    if (code == "ja" || code == "ja-JP") return 0;
    if (code == "zh-CN" || code == "zh" || code == "zh-Hans") return 2;
    return 1;
}

const char* LocalizationService::CodeForLegacyUiByte(unsigned char uiByte) noexcept {
    if (uiByte == 0) return "ja";
    if (uiByte == 2) return "zh-CN";
    return "en";
}

std::string LocalizationService::ComputeEntryHash(uint32_t scopeKind,
                                                  const std::string& scopeId,
                                                  uint32_t readKind,
                                                  const std::string& entryHint,
                                                  const std::string& text) const {
    uint64_t h = 14695981039346656037ull ^ salt_;
    auto mix = [&](const void* data, size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < bytes; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
        h ^= 0xFFu;
        h *= 1099511628211ull;
    };
    mix(&scopeKind, sizeof(scopeKind));
    mix(scopeId.data(), scopeId.size());
    mix(&readKind, sizeof(readKind));
    mix(entryHint.data(), entryHint.size());
    if (entryHint.empty()) mix(text.data(), text.size());
    char buf[24]{};
    std::snprintf(buf, sizeof(buf), "h:%016llx", static_cast<unsigned long long>(h));
    return std::string(buf);
}

void LocalizationService::NotifyLanguageChanged(const std::string& newCode) noexcept {
    std::vector<std::pair<MmsLanguageChangedCallbackV1, void*>> snapshot;
    const char* interned = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        interned = Intern(newCode);
        snapshot.reserve(subscriptions_.size());
        for (const auto& sub : subscriptions_) {
            if (sub.callback) snapshot.emplace_back(sub.callback, sub.user);
        }
    }
    const MmsString msg = ToMmsString(interned);
    for (const auto& [cb, user] : snapshot) {
        try {
            cb(user, msg);
        } catch (...) {
            // Isolate plugin callback failures.
        }
    }
}

std::vector<LocalizationService::LanguageChoice> LocalizationService::LanguageChoices() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LanguageChoice> choices;
    choices.reserve(languages_.size());
    for (const auto& entry : languages_)
        choices.push_back({entry.code, entry.displayName});
    return choices;
}

std::string LocalizationService::CurrentLanguage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return currentLanguage_;
}

MmsResult LocalizationService::SetCurrentLanguage(const std::string& code, bool notify) {
    if (code.empty()) return MMS_E_ARGUMENT;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = std::find_if(languages_.begin(), languages_.end(),
                                     [&](const LanguageEntry& e) { return e.code == code; });
        if (it == languages_.end()) return MMS_E_NOT_FOUND;
        if (currentLanguage_ != code) {
            currentLanguage_ = code;
            InvalidateCacheLocked();
            changed = true;
        }
    }
    if (changed && notify) NotifyLanguageChanged(code);
    return MMS_OK;
}

const LocalizationService::LanguageEntry* LocalizationService::NextLanguageLocked() const {
    if (languages_.empty()) return nullptr;
    auto it = std::find_if(languages_.begin(), languages_.end(),
                           [&](const LanguageEntry& entry) { return entry.code == currentLanguage_; });
    if (it == languages_.end() || ++it == languages_.end()) return &languages_.front();
    return &*it;
}

LocalizationService::LanguageChoice LocalizationService::NextLanguage() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto* next = NextLanguageLocked();
    return next ? LanguageChoice{next->code, next->displayName} : LanguageChoice{};
}

std::string LocalizationService::CycleLanguage(bool notify) {
    std::string next;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto* target = NextLanguageLocked();
        if (!target) return currentLanguage_;
        next = target->code;
        if (next != currentLanguage_) {
            currentLanguage_ = next;
            InvalidateCacheLocked();
        }
    }
    if (notify) NotifyLanguageChanged(next);
    return next;
}

bool LocalizationService::RuleMatches(const RuleEntry& rule, const std::string& source,
                                      std::string& out) {
    const bool caseSensitive = (rule.flags & MMS_I18N_RULE_CASE_SENSITIVE) != 0;
    if (rule.matchMode == MMS_I18N_MATCH_EXACT) {
        const bool match = caseSensitive ? (source == rule.source)
                                         : EqualsInsensitive(source, rule.source);
        if (!match) return false;
        out = rule.target;
        return true;
    }
    if (rule.matchMode == MMS_I18N_MATCH_REGEX) {
        if (!rule.regexValid) return false;
        try {
            if (!std::regex_search(source, rule.compiled)) return false;
            out = std::regex_replace(source, rule.compiled, rule.target);
            return true;
        } catch (...) {
            return false;
        }
    }
    if (rule.matchMode == MMS_I18N_MATCH_SUBSTRING) {
        bool changed = false;
        const std::string replaced = ReplaceSubstring(source, rule.source, rule.target,
                                                      caseSensitive, changed);
        if (!changed) return false;
        out = replaced;
        return true;
    }
    return false;
}

bool LocalizationService::TryApplyScopeLocked(const std::string& lang, uint32_t scopeKind,
                                              const std::string& scopeId, uint32_t readKind,
                                              const std::string& source, std::string& out) const {
    // Prefer exact rules first, then regex, then substring within this scope.
    static constexpr uint32_t kOrder[3] = {
        MMS_I18N_MATCH_EXACT, MMS_I18N_MATCH_REGEX, MMS_I18N_MATCH_SUBSTRING
    };
    for (uint32_t mode : kOrder) {
        // Newer tables override older tables in the same scope.
        for (auto tit = tables_.rbegin(); tit != tables_.rend(); ++tit) {
            if (tit->languageCode != lang) continue;
            for (const auto& rule : tit->rules) {
                if (rule.matchMode != mode) continue;
                if (rule.scopeKind != scopeKind || rule.readKind != readKind) continue;
                if (rule.scopeId != scopeId) continue;
                if (RuleMatches(rule, source, out)) return true;
            }
        }
    }
    return false;
}

std::string LocalizationService::TranslateString(uint32_t scopeKind,
                                                 const std::string& scopeId,
                                                 uint32_t readKind,
                                                 const std::string& source) const {
    return TranslateStringForLanguage("", scopeKind, scopeId, readKind, source);
}

std::string LocalizationService::TranslateStringForLanguage(const std::string& languageCode,
                                                            uint32_t scopeKind,
                                                            const std::string& scopeId,
                                                            uint32_t readKind,
                                                            const std::string& source) const {
    if (source.empty()) return source;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string& lang = languageCode.empty() ? currentLanguage_ : languageCode;
    std::string cacheKey;
    cacheKey.reserve(lang.size() + scopeId.size() + source.size() + 16);
    cacheKey.append(lang);
    cacheKey.push_back('\x1f');
    cacheKey.push_back(static_cast<char>('0' + (scopeKind & 0xF)));
    cacheKey.push_back('\x1f');
    cacheKey.append(scopeId);
    cacheKey.push_back('\x1f');
    cacheKey.push_back(static_cast<char>('0' + (readKind & 0xF)));
    cacheKey.push_back('\x1f');
    cacheKey.append(source);
    auto cit = translateCache_.find(cacheKey);
    if (cit != translateCache_.end()) return cit->second;

    std::string result = source;
    bool hit = false;
    // 1. Exact requested scope.
    if (!hit && TryApplyScopeLocked(lang, scopeKind, scopeId, readKind, source, result)) {
        hit = true;
    }
    // 2. Parent plugin scope for PLUGIN_MOD (e.g. "org.dxfx12.menu" -> "org.dxfx12").
    if (!hit && scopeKind == MMS_I18N_SCOPE_PLUGIN_MOD) {
        std::string parent = scopeId;
        while (!hit) {
            const size_t dot = parent.rfind('.');
            if (dot == std::string::npos || dot == 0) break;
            parent.resize(dot);
            if (TryApplyScopeLocked(lang, MMS_I18N_SCOPE_PLUGIN, parent, readKind, source, result)) {
                hit = true;
            }
        }
    }
    // 3. mms.core reuse fallback.
    if (!hit && !(scopeKind == MMS_I18N_SCOPE_HOST_MODULE && scopeId == "mms.core")) {
        if (TryApplyScopeLocked(lang, MMS_I18N_SCOPE_HOST_MODULE, "mms.core", readKind, source, result)) {
            hit = true;
        }
    }
    // 4. GLOBAL fallback.
    if (!hit && scopeKind != MMS_I18N_SCOPE_GLOBAL) {
        if (TryApplyScopeLocked(lang, MMS_I18N_SCOPE_GLOBAL, "", readKind, source, result)) {
            hit = true;
        }
    }
    if (translateCache_.size() > 8192) translateCache_.clear();
    translateCache_.emplace(std::move(cacheKey), result);
    return result;
}

void LocalizationService::ReportVisible(uint32_t scopeKind, const std::string& scopeId,
                                        uint32_t readKind, const std::string& entryHint,
                                        const std::string& text) {
    if (text.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string hash = ComputeEntryHash(scopeKind, scopeId, readKind, entryHint, text);
    auto it = visibleByHash_.find(hash);
    if (it != visibleByHash_.end()) {
        it->second.text = text;
        it->second.scopeId = scopeId;
        it->second.scopeKind = scopeKind;
        it->second.readKind = readKind;
        return;
    }
    if (visibleByHash_.size() >= 65536) return;
    visibleByHash_.emplace(hash, VisibleEntry{scopeKind, readKind, hash, scopeId, text});
}

void LocalizationService::RegisterCoreModule(uint32_t scopeKind, const std::string& moduleId,
                                             const std::string& displayName) {
    if (moduleId.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    modules_[moduleId] = {"mms.host", scopeKind, moduleId, displayName};
}

void LocalizationService::RegisterCoreRule(const std::string& languageCode, uint32_t matchMode,
                                           uint32_t flags, uint32_t scopeKind, uint32_t readKind,
                                           const std::string& scopeId, const std::string& source,
                                           const std::string& target) {
    if (languageCode.empty() || source.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    TableEntry* hostTable = nullptr;
    for (auto& t : tables_) {
        if (t.owner == "mms.host" && t.languageCode == languageCode) {
            hostTable = &t;
            break;
        }
    }
    if (!hostTable) {
        tables_.push_back({nextHandle_++, "mms.host", languageCode, {}});
        hostTable = &tables_.back();
    }
    RuleEntry entry;
    entry.matchMode = matchMode;
    entry.flags = flags;
    entry.scopeKind = scopeKind;
    entry.readKind = readKind;
    entry.scopeId = scopeId;
    entry.source = source;
    entry.target = target;
    if (matchMode == MMS_I18N_MATCH_REGEX) {
        try {
            auto rxFlags = std::regex::ECMAScript;
            if ((flags & MMS_I18N_RULE_CASE_SENSITIVE) == 0) rxFlags |= std::regex::icase;
            entry.compiled = std::regex(source, rxFlags);
            entry.regexValid = true;
        } catch (...) {
            entry.regexValid = false;
        }
    }
    hostTable->rules.push_back(std::move(entry));
    InvalidateCacheLocked();
}

void LocalizationService::DropClient(const std::string& id) noexcept {
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        bool resetLang = false;
        languages_.erase(std::remove_if(languages_.begin(), languages_.end(),
                                        [&](const LanguageEntry& e) {
                                            if (e.owner == id) {
                                                if (e.code == currentLanguage_) resetLang = true;
                                                return true;
                                            }
                                            return false;
                                        }),
                         languages_.end());
        tables_.erase(std::remove_if(tables_.begin(), tables_.end(),
                                     [&](const TableEntry& t) { return t.owner == id; }),
                      tables_.end());
        subscriptions_.erase(std::remove_if(subscriptions_.begin(), subscriptions_.end(),
                                            [&](const Subscription& s) { return s.owner == id; }),
                             subscriptions_.end());
        for (auto it = modules_.begin(); it != modules_.end();) {
            if (it->second.owner == id) it = modules_.erase(it);
            else ++it;
        }
        if (resetLang) currentLanguage_ = "en";
        InvalidateCacheLocked();
    } catch (...) {}
}

MmsResult LocalizationService::LoadJsonPack(const std::string& jsonText, MmsHandle* outHandle) {
    try {
        const auto root = Json::Parse(jsonText);
        if (root.kind != Json::Object) return MMS_E_ARGUMENT;
        const auto langIt = root.object.find("language");
        const auto rulesIt = root.object.find("rules");
        if (langIt == root.object.end() || langIt->second.kind != Json::StringValue ||
            rulesIt == root.object.end() || rulesIt->second.kind != Json::Array) {
            return MMS_E_ARGUMENT;
        }
        const std::string lang = langIt->second.text;
        std::lock_guard<std::mutex> lock(mutex_);
        TableEntry table;
        table.handle = nextHandle_++;
        table.owner = "mms.pack";
        table.languageCode = lang;
        for (const auto& item : rulesIt->second.array) {
            if (item.kind != Json::Object) continue;
            RuleEntry rule;
            auto str = [&](const char* key) -> std::string {
                auto it = item.object.find(key);
                return (it != item.object.end() && it->second.kind == Json::StringValue) ? it->second.text : std::string{};
            };
            auto num = [&](const char* key, uint32_t def) -> uint32_t {
                auto it = item.object.find(key);
                if (it == item.object.end() || it->second.kind != Json::Number) return def;
                return static_cast<uint32_t>(it->second.UInt());
            };
            rule.scopeKind = num("scopeKind", MMS_I18N_SCOPE_GLOBAL);
            rule.scopeId = str("scopeId");
            rule.matchMode = num("matchMode", MMS_I18N_MATCH_EXACT);
            rule.readKind = num("readKind", MMS_I18N_KIND_STATIC_UI);
            rule.flags = num("flags", 0);
            rule.source = str("source");
            rule.target = str("target");
            if (rule.source.empty()) continue;
            if (rule.matchMode == MMS_I18N_MATCH_REGEX) {
                try {
                    auto rxFlags = std::regex::ECMAScript;
                    if ((rule.flags & MMS_I18N_RULE_CASE_SENSITIVE) == 0) rxFlags |= std::regex::icase;
                    rule.compiled = std::regex(rule.source, rxFlags);
                    rule.regexValid = true;
                } catch (...) {
                    rule.regexValid = false;
                }
            }
            table.rules.push_back(std::move(rule));
        }
        const MmsHandle handle = table.handle;
        tables_.push_back(std::move(table));
        InvalidateCacheLocked();
        if (outHandle) *outHandle = handle;
        return MMS_OK;
    } catch (...) {
        return MMS_E_FAILED;
    }
}

MmsLocalizationApiV1 LocalizationService::Api(Client& client) {
    client.owner = this;
    MmsLocalizationApiV1 api{};
    api.h = MakeHeader<MmsLocalizationApiV1>();
    api.context = &client;

    api.registerLanguage = [](void* context, const MmsLanguageDescV1* desc, MmsHandle* outHandle) -> MmsResult {
        if (!context || !desc || !CheckHeader(desc->h, sizeof(MmsLanguageDescV1))) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        const std::string code = FromMmsString(desc->code);
        const std::string display = FromMmsString(desc->displayName);
        if (code.empty() || display.empty()) return MMS_E_ARGUMENT;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            for (auto& existing : c.owner->languages_) {
                if (existing.code == code) {
                    if (outHandle) *outHandle = existing.handle;
                    return MMS_OK;
                }
            }
            const MmsHandle h = c.owner->nextHandle_++;
            c.owner->languages_.push_back({h, c.id, desc->flags, code, display, FromMmsString(desc->fontFamily)});
            if (outHandle) *outHandle = h;
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.unregisterLanguage = [](void* context, MmsHandle handle) -> MmsResult {
        if (!context || handle == 0) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            auto& list = c.owner->languages_;
            const auto it = std::find_if(list.begin(), list.end(),
                                         [&](const LanguageEntry& e) { return e.handle == handle && e.owner == c.id; });
            if (it == list.end()) return MMS_E_NOT_FOUND;
            const bool reset = (it->code == c.owner->currentLanguage_);
            list.erase(it);
            if (reset) c.owner->currentLanguage_ = "en";
            c.owner->InvalidateCacheLocked();
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.listLanguages = [](void* context, MmsLanguageDescV1* outList, uint32_t capacity, uint32_t* outCount) -> MmsResult {
        if (!context || !outCount) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            const uint32_t total = static_cast<uint32_t>(c.owner->languages_.size());
            *outCount = total;
            if (!outList || capacity == 0) return MMS_OK;
            const uint32_t n = std::min(total, capacity);
            for (uint32_t i = 0; i < n; ++i) {
                const auto& e = c.owner->languages_[i];
                MmsLanguageDescV1 d{};
                d.h = MakeHeader<MmsLanguageDescV1>();
                d.flags = e.flags;
                d.code = ToMmsString(c.owner->Intern(e.code));
                d.displayName = ToMmsString(c.owner->Intern(e.displayName));
                d.fontFamily = ToMmsString(c.owner->Intern(e.fontFamily));
                outList[i] = d;
            }
            return n < total ? MMS_E_MEMORY : MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.getCurrentLanguage = [](void* context, char* outCodeUtf8, uint32_t capacity, uint32_t* outBytes) -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            return c.owner->CopyOutUtf8(c.owner->currentLanguage_, outCodeUtf8, capacity, outBytes);
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.setCurrentLanguage = [](void* context, MmsString languageCode) -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            return c.owner->SetCurrentLanguage(FromMmsString(languageCode), true);
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.cycleLanguage = [](void* context, char* outNewCodeUtf8, uint32_t capacity, uint32_t* outBytes) -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            const std::string next = c.owner->CycleLanguage(true);
            return c.owner->CopyOutUtf8(next, outNewCodeUtf8, capacity, outBytes);
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.subscribeLanguageChanged = [](void* context, MmsLanguageChangedCallbackV1 callback,
                                      void* user, MmsHandle* outToken) -> MmsResult {
        if (!context || !callback || !outToken) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            const MmsHandle token = c.owner->nextHandle_++;
            c.owner->subscriptions_.push_back({token, c.id, callback, user});
            *outToken = token;
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.unsubscribeLanguageChanged = [](void* context, MmsHandle token) -> MmsResult {
        if (!context || token == 0) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            auto& subs = c.owner->subscriptions_;
            const auto it = std::find_if(subs.begin(), subs.end(),
                                         [&](const Subscription& s) { return s.token == token && s.owner == c.id; });
            if (it == subs.end()) return MMS_E_NOT_FOUND;
            subs.erase(it);
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.registerModule = [](void* context, const MmsI18nModuleDescV1* desc) -> MmsResult {
        if (!context || !desc || !CheckHeader(desc->h, sizeof(MmsI18nModuleDescV1))) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        const std::string moduleId = FromMmsString(desc->moduleId);
        if (moduleId.empty()) return MMS_E_ARGUMENT;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            c.owner->modules_[moduleId] = {c.id, desc->scopeKind, moduleId, FromMmsString(desc->displayName)};
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.registerTable = [](void* context, MmsString languageCode,
                           const MmsI18nRuleV1* rules, uint32_t count, MmsHandle* outHandle) -> MmsResult {
        if (!context || !outHandle || (count > 0 && !rules)) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        const std::string lang = FromMmsString(languageCode);
        if (lang.empty()) return MMS_E_ARGUMENT;
        try {
            TableEntry table;
            table.owner = c.id;
            table.languageCode = lang;
            table.rules.reserve(count);
            for (uint32_t i = 0; i < count; ++i) {
                const auto& r = rules[i];
                if (!CheckHeader(r.h, sizeof(MmsI18nRuleV1))) return MMS_E_ARGUMENT;
                if (r.matchMode > MMS_I18N_MATCH_SUBSTRING) return MMS_E_ARGUMENT;
                if (r.scopeKind > MMS_I18N_SCOPE_PLUGIN_MOD) return MMS_E_ARGUMENT;
                RuleEntry e;
                e.matchMode = r.matchMode;
                e.flags = r.flags;
                e.scopeKind = r.scopeKind;
                e.readKind = r.readKind;
                e.scopeId = FromMmsString(r.scopeId);
                e.source = FromMmsString(r.source);
                e.target = FromMmsString(r.target);
                if (e.source.empty()) continue;
                if (e.matchMode == MMS_I18N_MATCH_REGEX) {
                    try {
                        auto rxFlags = std::regex::ECMAScript;
                        if ((e.flags & MMS_I18N_RULE_CASE_SENSITIVE) == 0) rxFlags |= std::regex::icase;
                        e.compiled = std::regex(e.source, rxFlags);
                        e.regexValid = true;
                    } catch (...) {
                        e.regexValid = false;
                    }
                }
                table.rules.push_back(std::move(e));
            }
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            table.handle = c.owner->nextHandle_++;
            const MmsHandle h = table.handle;
            c.owner->tables_.push_back(std::move(table));
            c.owner->InvalidateCacheLocked();
            *outHandle = h;
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.unregisterTable = [](void* context, MmsHandle handle) -> MmsResult {
        if (!context || handle == 0) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            auto& tables = c.owner->tables_;
            const auto it = std::find_if(tables.begin(), tables.end(),
                                         [&](const TableEntry& t) { return t.handle == handle && t.owner == c.id; });
            if (it == tables.end()) return MMS_E_NOT_FOUND;
            tables.erase(it);
            c.owner->InvalidateCacheLocked();
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.translate = [](void* context, uint32_t scopeKind, MmsString scopeId,
                       uint32_t readKind, MmsString sourceUtf8,
                       char* outBuf, uint32_t capacity, uint32_t* outBytes) -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            const std::string translated = c.owner->TranslateString(
                scopeKind, FromMmsString(scopeId), readKind, FromMmsString(sourceUtf8));
            return c.owner->CopyOutUtf8(translated, outBuf, capacity, outBytes);
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.reportVisibleText = [](void* context, uint32_t scopeKind, MmsString scopeId,
                               uint32_t readKind, MmsString entryHint, MmsString textUtf8) -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            c.owner->ReportVisible(scopeKind, FromMmsString(scopeId), readKind,
                                   FromMmsString(entryHint), FromMmsString(textUtf8));
            return MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.collectVisibleTexts = [](void* context, MmsString filterScopeId,
                                 MmsI18nVisibleTextV1* outItems, uint32_t capacity,
                                 uint32_t* outCount) -> MmsResult {
        if (!context || !outCount) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            const std::string filter = FromMmsString(filterScopeId);
            std::lock_guard<std::mutex> lock(c.owner->mutex_);
            uint32_t matched = 0;
            uint32_t written = 0;
            for (const auto& [hash, entry] : c.owner->visibleByHash_) {
                if (!filter.empty() && entry.scopeId != filter) {
                    if (!(entry.scopeId.size() > filter.size() &&
                          entry.scopeId.compare(0, filter.size(), filter) == 0 &&
                          entry.scopeId[filter.size()] == '.')) {
                        continue;
                    }
                }
                ++matched;
                if (outItems && written < capacity) {
                    MmsI18nVisibleTextV1 item{};
                    item.h = MakeHeader<MmsI18nVisibleTextV1>();
                    item.scopeKind = entry.scopeKind;
                    item.readKind = entry.readKind;
                    item.entryHash = ToMmsString(c.owner->Intern(entry.entryHash));
                    item.scopeId = ToMmsString(c.owner->Intern(entry.scopeId));
                    item.text = ToMmsString(c.owner->Intern(entry.text));
                    outItems[written++] = item;
                }
            }
            *outCount = matched;
            if (!outItems || capacity == 0) return MMS_OK;
            return written < matched ? MMS_E_MEMORY : MMS_OK;
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    api.translateForLanguage = [](void* context, MmsString languageCode,
                                  uint32_t scopeKind, MmsString scopeId,
                                  uint32_t readKind, MmsString sourceUtf8,
                                  char* outBuf, uint32_t capacity, uint32_t* outBytes) -> MmsResult {
        if (!context) return MMS_E_ARGUMENT;
        auto& c = *static_cast<Client*>(context);
        if (!c.owner || c.retired) return MMS_E_NOT_READY;
        try {
            const std::string translated = c.owner->TranslateStringForLanguage(
                FromMmsString(languageCode), scopeKind, FromMmsString(scopeId),
                readKind, FromMmsString(sourceUtf8));
            return c.owner->CopyOutUtf8(translated, outBuf, capacity, outBytes);
        } catch (...) {
            return MMS_E_FAILED;
        }
    };

    return api;
}

} // namespace mikumikustudio::plugins
