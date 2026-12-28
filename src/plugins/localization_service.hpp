#pragma once

#include "common.hpp"
#include <mms/localization.h>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <regex>
#include <string>
#include <unordered_map>
#include <vector>

namespace mikumikustudio::plugins {

// Host-owned unified V1.0 localization service (mms.localization).
// Manages registered languages, module scopes, scoped translation rules,
// live language-change broadcasts, and obfuscated visible-text collection.
class LocalizationService {
public:
    struct Client {
        LocalizationService* owner = nullptr;
        std::string id;
        bool retired = false;
    };

    LocalizationService();

    MmsLocalizationApiV1 Api(Client& client);

    // Removes all languages, tables, and subscriptions owned by a plugin client.
    void DropClient(const std::string& id) noexcept;

    // Direct host helpers (used by main window, command 260, and settings UI).
    struct LanguageChoice { std::string code, displayName; };
    std::vector<LanguageChoice> LanguageChoices() const;
    LanguageChoice NextLanguage() const;
    std::string CurrentLanguage() const;
    std::string CurrentFontFamily() const;
    MmsResult SetCurrentLanguage(const std::string& code, bool notify = true);
    std::string CycleLanguage(bool notify = true);
    std::string TranslateString(uint32_t scopeKind, const std::string& scopeId,
                                uint32_t readKind, const std::string& source) const;
    bool TryTranslateString(uint32_t scopeKind, const std::string& scopeId,
                            uint32_t readKind, const std::string& source,
                            std::string& out) const;
    std::string TranslateStringForLanguage(const std::string& languageCode,
                                           uint32_t scopeKind, const std::string& scopeId,
                                           uint32_t readKind, const std::string& source) const;
    void ReportVisible(uint32_t scopeKind, const std::string& scopeId,
                       uint32_t readKind, const std::string& entryHint,
                       const std::string& text);
    void RegisterCoreModule(uint32_t scopeKind, const std::string& moduleId,
                            const std::string& displayName);
    void RegisterCoreRule(const std::string& languageCode, uint32_t matchMode,
                          uint32_t flags, uint32_t scopeKind, uint32_t readKind,
                          const std::string& scopeId, const std::string& source,
                          const std::string& target);

    // Maps built-in language codes to legacy UI byte (0=ja, 1=en, 2=zh-CN).
    // Returns 1 (en) for plugin-added custom languages.
    static unsigned char LegacyUiByteForCode(const std::string& code) noexcept;
    static const char* CodeForLegacyUiByte(unsigned char uiByte) noexcept;

    // Salt-obfuscated entry identifier generator (never exposes raw pointers).
    std::string ComputeEntryHash(uint32_t scopeKind, const std::string& scopeId,
                                 uint32_t readKind, const std::string& entryHint,
                                 const std::string& text) const;

    // Registers a language from host/pack code. Existing language codes are preserved.
    MmsResult RegisterLanguage(const std::string& code, const std::string& displayName,
                               const std::string& fontFamily = {},
                               const std::string& owner = "mms.host");

    // Exports collected visible texts and active rules to a UTF-8 CSV template
    // compatible with LoadCsvRules (scope,source,target,matchMode,caseSensitive,readKind).
    bool ExportCsvTemplate(const std::wstring& filePath,
                           const std::string& filterScopeId = {}) const;

    // Loads a runtime JSON language pack (supports optional displayName/fontFamily).
    MmsResult LoadJsonPack(const std::string& jsonText, MmsHandle* outHandle = nullptr);

    // Loads a UTF-8 CSV rule table (category,source,target[,matchMode[,caseSensitive]]).
    MmsResult LoadCsvRules(const std::string& csvText, const std::string& languageCode,
                           MmsHandle* outHandle = nullptr);

    // Replaces all previously loaded external packs ("mms.pack") with sorted .json/.csv
    // files from dirPath. Missing directory or invalid individual files are skipped.
    // CSV files without a matching registered language suffix (e.g. ".en.csv") default to "zh-CN".
    size_t LoadPacksFromDirectory(const std::wstring& dirPath);

    // Returns the number of loaded external pack tables ("mms.pack").
    size_t LoadedPackCount() const;

private:
    struct LanguageEntry {
        MmsHandle handle = 0;
        std::string owner;
        uint32_t flags = 0;
        std::string code;
        std::string displayName;
        std::string fontFamily;
    };
    struct ModuleEntry {
        std::string owner;
        uint32_t scopeKind = MMS_I18N_SCOPE_HOST_MODULE;
        std::string moduleId;
        std::string displayName;
    };
    struct RuleEntry {
        uint32_t matchMode = MMS_I18N_MATCH_EXACT;
        uint32_t flags = 0;
        uint32_t scopeKind = MMS_I18N_SCOPE_GLOBAL;
        uint32_t readKind = MMS_I18N_KIND_STATIC_UI;
        std::string scopeId;
        std::string source;
        std::string target;
        // Compiled lazily when matchMode == MMS_I18N_MATCH_REGEX.
        bool regexValid = false;
        std::regex compiled;
    };
    struct TableEntry {
        MmsHandle handle = 0;
        std::string owner;
        std::string languageCode;
        std::string displayName;
        std::string fontFamily;
        std::vector<RuleEntry> rules;
    };
    struct Subscription {
        MmsHandle token = 0;
        std::string owner;
        MmsLanguageChangedCallbackV1 callback = nullptr;
        void* user = nullptr;
    };
    struct VisibleEntry {
        uint32_t scopeKind = MMS_I18N_SCOPE_GLOBAL;
        uint32_t readKind = MMS_I18N_KIND_STATIC_UI;
        std::string entryHash;
        std::string scopeId;
        std::string text;
    };

    const char* Intern(const std::string& value) const;
    const LanguageEntry* NextLanguageLocked() const;
    MmsResult CopyOutUtf8(const std::string& value, char* outBuf,
                          uint32_t capacity, uint32_t* outBytes) const;
    void NotifyLanguageChanged(const std::string& newCode) noexcept;
    void InvalidateCacheLocked() noexcept;
    bool TryApplyScopeLocked(const std::string& lang, uint32_t scopeKind,
                             const std::string& scopeId, uint32_t readKind,
                             const std::string& source, std::string& out) const;
    bool TryTranslateLocked(const std::string& lang, uint32_t scopeKind,
                            const std::string& scopeId, uint32_t readKind,
                            const std::string& source, std::string& out) const;
    void EnsureLanguageLocked(const std::string& code, const std::string& displayName,
                              const std::string& fontFamily, const std::string& owner);
    static bool ParseJsonPackTable(const std::string& jsonText, TableEntry& outTable);
    static bool ParseCsvRuleTable(const std::string& csvText, const std::string& languageCode,
                                  TableEntry& outTable);
    static bool RuleMatches(const RuleEntry& rule, const std::string& source,
                            std::string& out);

    mutable std::mutex mutex_;
    mutable std::deque<std::string> internPool_;
    mutable std::unordered_map<std::string, const char*> internMap_;
    mutable std::unordered_map<std::string, std::string> translateCache_;

    std::string currentLanguage_ = "en";
    uint64_t salt_ = 0x4D4D535F4931384Eull;
    MmsHandle nextHandle_ = 1;

    std::vector<LanguageEntry> languages_;
    std::map<std::string, ModuleEntry> modules_;
    std::vector<TableEntry> tables_;
    std::vector<Subscription> subscriptions_;
    std::map<std::string, VisibleEntry> visibleByHash_;
};

// Process-wide accessor used by UI chrome & legacy translation wrappers.
LocalizationService& GlobalLocalizationService();

} // namespace mikumikustudio::plugins
