#ifndef MMS_LOCALIZATION_H
#define MMS_LOCALIZATION_H

#include "plugin.h"

/* Unified V1.0 localization / i18n service: language registration & discovery,
   module scoping, scoped translation tables (exact / regex / substring with
   case sensitivity and control-kind classification), live language-change
   broadcasts, and obfuscated visible-text collection for external tools.

   NOTE: This ABI intentionally does NOT include any built-in LLM API or
   third-party binary/text-hook injection interface. External translation tools
   consume collectVisibleTexts() and publish language packs via standard tables. */
#define MMS_LOCALIZATION_SERVICE "mms.localization"

/* Match mode for scoped translation rules. */
#define MMS_I18N_MATCH_EXACT     0u /* Whole string must match. */
#define MMS_I18N_MATCH_REGEX     1u /* Regular expression match (ECMAScript syntax). */
#define MMS_I18N_MATCH_SUBSTRING 2u /* Character-by-character substring replacement. */

/* Scope kind for readability and conflict precedence. */
#define MMS_I18N_SCOPE_GLOBAL       0u
#define MMS_I18N_SCOPE_HOST_MODULE  1u
#define MMS_I18N_SCOPE_PLUGIN       2u
#define MMS_I18N_SCOPE_PLUGIN_MOD   3u

/* Control read kind: distinguishes static UI labels from dynamic data reads. */
#define MMS_I18N_KIND_STATIC_UI   0u /* Menus, buttons, captions, tooltips, dialogs. */
#define MMS_I18N_KIND_READ_VALUE  1u /* Dynamic names read from assets (model/bone/morph). */

/* Rule flags. */
#define MMS_I18N_RULE_CASE_SENSITIVE 1u

#pragma pack(push, 8)
typedef struct MmsLanguageDescV1 {
    MmsHeader h;
    uint32_t flags, reserved;
    MmsString code;        /* BCP-47 tag, e.g. "en", "ja", "zh-CN". */
    MmsString displayName; /* Human-readable native label, e.g. "English", "日本語", "简体中文". */
    MmsString fontFamily;  /* Optional preferred UI font fallback (UTF-8), may be empty. */
} MmsLanguageDescV1;

typedef struct MmsI18nModuleDescV1 {
    MmsHeader h;
    uint32_t scopeKind;    /* MMS_I18N_SCOPE_HOST_MODULE or MMS_I18N_SCOPE_PLUGIN_MOD. */
    uint32_t reserved;
    MmsString moduleId;    /* Stable dotted ID, e.g. "mms.menu.file", "org.dxfx12.menu". */
    MmsString displayName; /* Readable label for exported tables and settings UI. */
} MmsI18nModuleDescV1;

typedef struct MmsI18nRuleV1 {
    MmsHeader h;
    uint32_t matchMode;    /* MMS_I18N_MATCH_* */
    uint32_t flags;        /* MMS_I18N_RULE_* */
    uint32_t scopeKind;    /* MMS_I18N_SCOPE_* */
    uint32_t readKind;     /* MMS_I18N_KIND_* */
    MmsString scopeId;     /* Empty for GLOBAL; moduleId or pluginId otherwise. */
    MmsString source;      /* Exact text, regex pattern, or substring pattern (UTF-8). */
    MmsString target;      /* Replacement text (UTF-8). */
} MmsI18nRuleV1;

typedef struct MmsI18nVisibleTextV1 {
    MmsHeader h;
    uint32_t scopeKind;    /* MMS_I18N_SCOPE_* */
    uint32_t readKind;     /* MMS_I18N_KIND_* */
    MmsString entryHash;   /* Obfuscated/salted stable entry identifier (never raw pointer). */
    MmsString scopeId;     /* Readable scope ID (e.g. "mms.menu.file", "org.dxfx12.menu"). */
    MmsString text;        /* Unencrypted UTF-8 visible display text. */
} MmsI18nVisibleTextV1;

typedef void (MMS_CALL *MmsLanguageChangedCallbackV1)(void* user, MmsString newLanguageCode);

typedef struct MmsLocalizationApiV1 {
    MmsHeader h;
    void* context;

    /* Language registry and switching. */
    MmsResult (MMS_CALL *registerLanguage)(void* context, const MmsLanguageDescV1* desc, MmsHandle* outHandle);
    MmsResult (MMS_CALL *unregisterLanguage)(void* context, MmsHandle handle);
    MmsResult (MMS_CALL *listLanguages)(void* context, MmsLanguageDescV1* outList, uint32_t capacity, uint32_t* outCount);
    MmsResult (MMS_CALL *getCurrentLanguage)(void* context, char* outCodeUtf8, uint32_t capacity, uint32_t* outBytes);
    MmsResult (MMS_CALL *setCurrentLanguage)(void* context, MmsString languageCode);
    MmsResult (MMS_CALL *cycleLanguage)(void* context, char* outNewCodeUtf8, uint32_t capacity, uint32_t* outBytes);

    /* Change notification subscription (fired on host or plugin switch). */
    MmsResult (MMS_CALL *subscribeLanguageChanged)(void* context, MmsLanguageChangedCallbackV1 callback,
                                                   void* user, MmsHandle* outToken);
    MmsResult (MMS_CALL *unsubscribeLanguageChanged)(void* context, MmsHandle token);

    /* Module scope registration (recommended for all host & plugin modules). */
    MmsResult (MMS_CALL *registerModule)(void* context, const MmsI18nModuleDescV1* desc);

    /* Scoped translation tables & lookup (reuses identical translations). */
    MmsResult (MMS_CALL *registerTable)(void* context, MmsString languageCode,
                                        const MmsI18nRuleV1* rules, uint32_t count, MmsHandle* outHandle);
    MmsResult (MMS_CALL *unregisterTable)(void* context, MmsHandle handle);
    MmsResult (MMS_CALL *translate)(void* context, uint32_t scopeKind, MmsString scopeId,
                                    uint32_t readKind, MmsString sourceUtf8,
                                    char* outBuf, uint32_t capacity, uint32_t* outBytes);

    /* Visible text reporting & collection for external translation pack tools. */
    MmsResult (MMS_CALL *reportVisibleText)(void* context, uint32_t scopeKind, MmsString scopeId,
                                            uint32_t readKind, MmsString entryHint, MmsString textUtf8);
    MmsResult (MMS_CALL *collectVisibleTexts)(void* context, MmsString filterScopeId,
                                              MmsI18nVisibleTextV1* outItems, uint32_t capacity, uint32_t* outCount);

    /* Non-mutating lookup for any registered language code (no switch / broadcast). */
    MmsResult (MMS_CALL *translateForLanguage)(void* context, MmsString languageCode,
                                               uint32_t scopeKind, MmsString scopeId,
                                               uint32_t readKind, MmsString sourceUtf8,
                                               char* outBuf, uint32_t capacity, uint32_t* outBytes);
} MmsLocalizationApiV1;
#pragma pack(pop)

#ifdef __cplusplus
static_assert(sizeof(MmsLanguageDescV1) == 64 &&
              offsetof(MmsLanguageDescV1, code) == 16 &&
              offsetof(MmsLanguageDescV1, displayName) == 32 &&
              offsetof(MmsLanguageDescV1, fontFamily) == 48,
              "MmsLanguageDescV1 1.0 layout");
static_assert(sizeof(MmsI18nModuleDescV1) == 48 &&
              offsetof(MmsI18nModuleDescV1, moduleId) == 16 &&
              offsetof(MmsI18nModuleDescV1, displayName) == 32,
              "MmsI18nModuleDescV1 1.0 layout");
static_assert(sizeof(MmsI18nRuleV1) == 72 &&
              offsetof(MmsI18nRuleV1, scopeId) == 24 &&
              offsetof(MmsI18nRuleV1, source) == 40 &&
              offsetof(MmsI18nRuleV1, target) == 56,
              "MmsI18nRuleV1 1.0 layout");
static_assert(sizeof(MmsI18nVisibleTextV1) == 64 &&
              offsetof(MmsI18nVisibleTextV1, entryHash) == 16 &&
              offsetof(MmsI18nVisibleTextV1, scopeId) == 32 &&
              offsetof(MmsI18nVisibleTextV1, text) == 48,
              "MmsI18nVisibleTextV1 1.0 layout");
static_assert(sizeof(MmsLocalizationApiV1) == 136 &&
              offsetof(MmsLocalizationApiV1, registerLanguage) == 16 &&
              offsetof(MmsLocalizationApiV1, cycleLanguage) == 56 &&
              offsetof(MmsLocalizationApiV1, registerModule) == 80 &&
              offsetof(MmsLocalizationApiV1, translate) == 104 &&
              offsetof(MmsLocalizationApiV1, collectVisibleTexts) == 120 &&
              offsetof(MmsLocalizationApiV1, translateForLanguage) == 128,
              "MmsLocalizationApiV1 1.0 layout");
#endif
#endif
