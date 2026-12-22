#pragma once
#include <mms/localization.h>
#include <cstring>
#include <string>

namespace mms::sdk {

class LocalizationClient {
public:
    using LanguageCallback = void (*)(void* user, const std::string& languageCode);

    bool Attach(const MmsHostV1& host, const char* rootModuleId, const char* rootDisplayName,
                LanguageCallback cb = nullptr, void* user = nullptr) noexcept {
        if (!host.queryService) return false;
        const MmsString svc{MMS_LOCALIZATION_SERVICE, sizeof(MMS_LOCALIZATION_SERVICE) - 1};
        MmsLocalizationApiV1 table{};
        if (host.queryService(host.context, svc, 1, 0, sizeof(table), &table) != MMS_OK) {
            return false;
        }
        if (table.h.major != 1 || table.h.minor != 0) return false;
        api_ = table;
        attached_ = true;
        callback_ = cb;
        user_ = user;
        if (rootModuleId && rootModuleId[0]) {
            rootModule_ = rootModuleId;
            RegisterModule(MMS_I18N_SCOPE_PLUGIN, rootModuleId, rootDisplayName ? rootDisplayName : rootModuleId);
        }
        if (api_.subscribeLanguageChanged) {
            api_.subscribeLanguageChanged(api_.context, &LocalizationClient::OnChanged, this, &subToken_);
        }
        char buf[64]{};
        uint32_t bytes = 0;
        if (api_.getCurrentLanguage && api_.getCurrentLanguage(api_.context, buf, sizeof(buf), &bytes) == MMS_OK) {
            currentLanguage_.assign(buf, bytes);
        }
        return true;
    }

    void Detach() noexcept {
        if (attached_ && subToken_ && api_.unsubscribeLanguageChanged) {
            api_.unsubscribeLanguageChanged(api_.context, subToken_);
        }
        subToken_ = 0;
        attached_ = false;
        api_ = {};
        callback_ = nullptr;
        user_ = nullptr;
    }

    void RegisterModule(uint32_t scopeKind, const char* moduleId, const char* displayName) noexcept {
        if (!attached_ || !api_.registerModule || !moduleId) return;
        const char* label = displayName ? displayName : moduleId;
        MmsI18nModuleDescV1 desc{};
        desc.h = {static_cast<uint32_t>(sizeof(desc)), 1, 0};
        desc.scopeKind = scopeKind;
        desc.moduleId = {moduleId, static_cast<uint64_t>(std::strlen(moduleId))};
        desc.displayName = {label, static_cast<uint64_t>(std::strlen(label))};
        api_.registerModule(api_.context, &desc);
    }

    void ReportVisible(uint32_t scopeKind, const char* scopeId, uint32_t readKind,
                       const char* entryHint, const char* textUtf8) noexcept {
        if (!attached_ || !api_.reportVisibleText || !textUtf8) return;
        const char* sc = scopeId ? scopeId : rootModule_.c_str();
        const char* hint = entryHint ? entryHint : "";
        api_.reportVisibleText(api_.context, scopeKind,
                               {sc, static_cast<uint64_t>(std::strlen(sc))},
                               readKind,
                               {hint, static_cast<uint64_t>(std::strlen(hint))},
                               {textUtf8, static_cast<uint64_t>(std::strlen(textUtf8))});
    }

    std::string Translate(uint32_t scopeKind, const char* scopeId, uint32_t readKind,
                          const char* sourceUtf8) const {
        if (!sourceUtf8) return {};
        if (!attached_ || !api_.translate) return sourceUtf8;
        const char* sc = scopeId ? scopeId : rootModule_.c_str();
        char buf[512]{};
        uint32_t bytes = 0;
        const MmsResult r = api_.translate(api_.context, scopeKind,
                                           {sc, static_cast<uint64_t>(std::strlen(sc))},
                                           readKind,
                                           {sourceUtf8, static_cast<uint64_t>(std::strlen(sourceUtf8))},
                                           buf, sizeof(buf), &bytes);
        if (r == MMS_OK) return std::string(buf, bytes);
        if (r == MMS_E_MEMORY && bytes > 0) {
            std::string large(bytes + 1, '\0');
            if (api_.translate(api_.context, scopeKind,
                               {sc, static_cast<uint64_t>(std::strlen(sc))},
                               readKind,
                               {sourceUtf8, static_cast<uint64_t>(std::strlen(sourceUtf8))},
                               large.data(), static_cast<uint32_t>(large.size()), &bytes) == MMS_OK) {
                large.resize(bytes);
                return large;
            }
        }
        return sourceUtf8;
    }

    const std::string& CurrentLanguage() const noexcept { return currentLanguage_; }
    bool Attached() const noexcept { return attached_; }

private:
    static void MMS_CALL OnChanged(void* context, MmsString newCode) noexcept {
        if (!context) return;
        auto* self = static_cast<LocalizationClient*>(context);
        if (newCode.data && newCode.bytes > 0) {
            self->currentLanguage_.assign(newCode.data, newCode.bytes);
        }
        if (self->callback_) {
            try {
                self->callback_(self->user_, self->currentLanguage_);
            } catch (...) {}
        }
    }

    MmsLocalizationApiV1 api_{};
    MmsHandle subToken_ = 0;
    std::string rootModule_;
    std::string currentLanguage_ = "en";
    LanguageCallback callback_ = nullptr;
    void* user_ = nullptr;
    bool attached_ = false;
};

} // namespace mms::sdk
