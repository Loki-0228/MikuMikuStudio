#include "../../src/plugins/localization_service.hpp"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace mikumikustudio::plugins;

namespace {
int gFailures = 0;

void Check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++gFailures;
    }
}

MmsString Str(const char* s) {
    MmsString out{};
    out.data = s;
    out.bytes = s ? static_cast<uint32_t>(std::strlen(s)) : 0;
    return out;
}

template <typename T>
MmsHeader Hdr() {
    MmsHeader h{};
    h.size = static_cast<uint32_t>(sizeof(T));
    h.major = 1;
    h.minor = 0;
    return h;
}

std::string TranslateVia(MmsLocalizationApiV1& api, uint32_t scopeKind, const char* scopeId,
                         uint32_t readKind, const char* src) {
    char buf[256]{};
    uint32_t bytes = 0;
    const MmsResult r = api.translate(api.context, scopeKind, Str(scopeId), readKind,
                                      Str(src), buf, sizeof(buf), &bytes);
    Check(r == MMS_OK, "translate returned MMS_OK");
    return std::string(buf, bytes);
}

struct NotifyState {
    int count = 0;
    std::string lastCode;
};

void MMS_CALL OnLangChanged(void* user, MmsString newCode) {
    auto* st = static_cast<NotifyState*>(user);
    ++st->count;
    st->lastCode.assign(newCode.data, newCode.bytes);
}
} // namespace

int main() {
    LocalizationService service;
    LocalizationService::Client hostClient{&service, "test.host", false};
    LocalizationService::Client pluginClient{&service, "test.plugin", false};
    auto hostApi = service.Api(hostClient);
    auto pluginApi = service.Api(pluginClient);

    // 1. Default language is "en".
    Check(service.CurrentLanguage() == "en", "default language is en");

    // 2. Built-in list order: en -> ja -> zh-CN.
    uint32_t langCount = 0;
    MmsLanguageDescV1 langs[8]{};
    Check(hostApi.listLanguages(hostApi.context, langs, 8, &langCount) == MMS_OK, "listLanguages ok");
    Check(langCount == 3, "3 built-in languages");
    Check(std::string(langs[0].code.data, langs[0].code.bytes) == "en", "lang[0] is en");
    Check(std::string(langs[1].code.data, langs[1].code.bytes) == "ja", "lang[1] is ja");
    Check(std::string(langs[2].code.data, langs[2].code.bytes) == "zh-CN", "lang[2] is zh-CN");

    // 3. Register plugin language and subscribe to language broadcasts.
    NotifyState notify;
    MmsHandle subToken = 0;
    Check(pluginApi.subscribeLanguageChanged(pluginApi.context, OnLangChanged, &notify, &subToken) == MMS_OK,
          "subscribe ok");

    MmsLanguageDescV1 fr{};
    fr.h = Hdr<MmsLanguageDescV1>();
    fr.code = Str("fr");
    fr.displayName = Str("Francais");
    fr.fontFamily = Str("Segoe UI");
    MmsHandle frHandle = 0;
    Check(pluginApi.registerLanguage(pluginApi.context, &fr, &frHandle) == MMS_OK && frHandle != 0,
          "registerLanguage fr ok");

    // Cycle order: en -> ja -> zh-CN -> fr -> en.
    Check(service.NextLanguage().displayName == u8"日本語" && service.CurrentLanguage() == "en" && !notify.count,
          "preview Japanese without changing the current language or sending a notification");
    Check(service.CycleLanguage(true) == "ja" && notify.lastCode == "ja", "cycle en -> ja");
    Check(service.NextLanguage().displayName == u8"简体中文", "preview Simplified Chinese");
    Check(service.CycleLanguage(true) == "zh-CN" && notify.lastCode == "zh-CN", "cycle ja -> zh-CN");
    Check(service.NextLanguage().displayName == "Francais", "preview a registered plugin language");
    Check(service.CycleLanguage(true) == "fr" && notify.lastCode == "fr", "cycle zh-CN -> fr");
    Check(service.NextLanguage().displayName == "English", "preview wraparound in English");
    Check(service.CycleLanguage(true) == "en" && notify.lastCode == "en", "cycle fr -> en");
    Check(notify.count == 4, "4 change broadcasts received");

    // 4. Register scoped translation rules and test precedence + match modes + readKind.
    MmsI18nModuleDescV1 mod{};
    mod.h = Hdr<MmsI18nModuleDescV1>();
    mod.scopeKind = MMS_I18N_SCOPE_PLUGIN_MOD;
    mod.moduleId = Str("org.demo.menu");
    mod.displayName = Str("Demo Menu");
    Check(pluginApi.registerModule(pluginApi.context, &mod) == MMS_OK, "registerModule ok");

    std::vector<MmsI18nRuleV1> rules(5);
    for (auto& r : rules) r.h = Hdr<MmsI18nRuleV1>();

    // Global exact
    rules[0].matchMode = MMS_I18N_MATCH_EXACT;
    rules[0].scopeKind = MMS_I18N_SCOPE_GLOBAL;
    rules[0].readKind = MMS_I18N_KIND_STATIC_UI;
    rules[0].source = Str("Open");
    rules[0].target = Str("GlobalOpen");

    // Core exact overrides global
    rules[1].matchMode = MMS_I18N_MATCH_EXACT;
    rules[1].scopeKind = MMS_I18N_SCOPE_HOST_MODULE;
    rules[1].readKind = MMS_I18N_KIND_STATIC_UI;
    rules[1].scopeId = Str("mms.core");
    rules[1].source = Str("Open");
    rules[1].target = Str("CoreOpen");

    // Plugin mod exact overrides core
    rules[2].matchMode = MMS_I18N_MATCH_EXACT;
    rules[2].flags = MMS_I18N_RULE_CASE_SENSITIVE;
    rules[2].scopeKind = MMS_I18N_SCOPE_PLUGIN_MOD;
    rules[2].readKind = MMS_I18N_KIND_STATIC_UI;
    rules[2].scopeId = Str("org.demo.menu");
    rules[2].source = Str("Open");
    rules[2].target = Str("DemoOpen");

    // Regex rule for dynamic READ_VALUE
    rules[3].matchMode = MMS_I18N_MATCH_REGEX;
    rules[3].scopeKind = MMS_I18N_SCOPE_PLUGIN;
    rules[3].readKind = MMS_I18N_KIND_READ_VALUE;
    rules[3].scopeId = Str("org.demo");
    rules[3].source = Str("^Arm_([0-9]+)$");
    rules[3].target = Str("BoneArm$1");

    // Substring rule
    rules[4].matchMode = MMS_I18N_MATCH_SUBSTRING;
    rules[4].scopeKind = MMS_I18N_SCOPE_PLUGIN;
    rules[4].readKind = MMS_I18N_KIND_STATIC_UI;
    rules[4].scopeId = Str("org.demo");
    rules[4].source = Str("Shader");
    rules[4].target = Str("Shd");

    MmsHandle tableHandle = 0;
    Check(pluginApi.registerTable(pluginApi.context, Str("zh-CN"), rules.data(),
                                  static_cast<uint32_t>(rules.size()), &tableHandle) == MMS_OK,
          "registerTable ok");
    Check(service.SetCurrentLanguage("zh-CN", true) == MMS_OK, "switch to zh-CN ok");

    Check(TranslateVia(hostApi, MMS_I18N_SCOPE_PLUGIN_MOD, "org.demo.menu",
                       MMS_I18N_KIND_STATIC_UI, "Open") == "DemoOpen",
          "PLUGIN_MOD overrides core and global");
    Check(TranslateVia(hostApi, MMS_I18N_SCOPE_PLUGIN_MOD, "org.demo.menu",
                       MMS_I18N_KIND_STATIC_UI, "open") == "CoreOpen",
          "case-sensitive PLUGIN_MOD rule skipped, falls back to core");
    Check(TranslateVia(hostApi, MMS_I18N_SCOPE_PLUGIN_MOD, "org.demo.menu",
                       MMS_I18N_KIND_READ_VALUE, "Arm_12") == "BoneArm12",
          "READ_VALUE regex inherits parent PLUGIN scope");
    Check(TranslateVia(hostApi, MMS_I18N_SCOPE_PLUGIN_MOD, "org.demo.menu",
                       MMS_I18N_KIND_STATIC_UI, "My Shader Pack") == "My Shd Pack",
          "SUBSTRING rule replaces inline");
    Check(TranslateVia(hostApi, MMS_I18N_SCOPE_PLUGIN_MOD, "org.demo.menu",
                       MMS_I18N_KIND_READ_VALUE, "Open") == "Open",
          "STATIC_UI rule does not affect READ_VALUE");

    // 5. Visible text collection uses obfuscated hash, never raw pointers.
    Check(pluginApi.reportVisibleText(pluginApi.context, MMS_I18N_SCOPE_PLUGIN_MOD,
                                      Str("org.demo.menu"), MMS_I18N_KIND_STATIC_UI,
                                      Str("menu.export"), Str("Export Scene")) == MMS_OK,
          "reportVisibleText ok");
    MmsI18nVisibleTextV1 items[4]{};
    uint32_t itemCount = 0;
    Check(hostApi.collectVisibleTexts(hostApi.context, Str("org.demo"), items, 4, &itemCount) == MMS_OK,
          "collectVisibleTexts ok");
    Check(itemCount == 1, "1 visible text matched prefix org.demo");
    const std::string hash(items[0].entryHash.data, items[0].entryHash.bytes);
    Check(hash.size() == 18 && hash.compare(0, 2, "h:") == 0, "entryHash is obfuscated h:<16 hex>");
    Check(std::string(items[0].text.data, items[0].text.bytes) == "Export Scene",
          "visible text itself is plaintext UTF-8");

    // 6. DropClient removes plugin languages, tables, and subscriptions.
    service.SetCurrentLanguage("fr", false);
    service.DropClient("test.plugin");
    Check(service.CurrentLanguage() == "en", "DropClient resets removed active language to en");
    Check(hostApi.listLanguages(hostApi.context, langs, 8, &langCount) == MMS_OK && langCount == 3,
          "DropClient removed plugin language");
    const int before = notify.count;
    service.CycleLanguage(true);
    Check(notify.count == before, "DropClient removed plugin subscription");

    // 7. LoadJsonPack works for runtime cached packs.
    const char* jsonPack = R"({"language":"zh-CN","rules":[{"scopeKind":0,"scopeId":"","matchMode":0,"readKind":0,"flags":0,"source":"Render","target":"渲染"}]})";
    Check(service.LoadJsonPack(jsonPack) == MMS_OK, "LoadJsonPack ok");
    service.SetCurrentLanguage("zh-CN", false);
    Check(TranslateVia(hostApi, MMS_I18N_SCOPE_GLOBAL, "", MMS_I18N_KIND_STATIC_UI, "Render") == "渲染",
          "LoadJsonPack rule active");

    if (gFailures == 0) std::printf("PASS: localization_tests\n");
    return gFailures == 0 ? 0 : 1;
}
