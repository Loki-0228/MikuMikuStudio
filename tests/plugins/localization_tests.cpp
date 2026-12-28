#include "../../src/plugins/localization_service.hpp"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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

    // 8. LoadCsvRules supports BOM, comments, headers, English scope aliases, regex, substring, case sensitivity.
    const std::string csvPack =
        "\xEF\xBB\xBF"
        "scope,source,target,matchMode,caseSensitive\r\n"
        "# ==================== bones only ====================\r\n"
        u8"bone,全ての親,大环,,\r\n"
        u8"bone,1,1,,\r\n"
        u8"bone,^左(.+)$,L_$1,regex,\r\n"
        u8"bone,Broken(,Bad,regex,\r\n"
        u8"morph,あいう,啊咿呜,substring,\r\n"
        u8"bone,Arm,手臂,exact,case\r\n";
    Check(service.LoadCsvRules(csvPack, "zh-CN") == MMS_OK, "LoadCsvRules ok");
    Check(service.LoadCsvRules("# only comment\n\n", "zh-CN") == MMS_E_ARGUMENT,
          "LoadCsvRules rejects empty/comment-only CSV");

    std::string ruled;
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, u8"全ての親", ruled) &&
          ruled == u8"大环", "CSV bone exact rule matched");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, "1", ruled) &&
          ruled == "1", "CSV bone identity rule reports hit");
    Check(!service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.morph",
                                      MMS_I18N_KIND_READ_VALUE, u8"全ての親", ruled),
          "CSV bone rule does not affect morph scope");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, u8"左腕", ruled) &&
          ruled == u8"L_腕", "CSV bone regex rule matched");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.morph",
                                     MMS_I18N_KIND_READ_VALUE, u8"xあいうy", ruled) &&
          ruled == u8"x啊咿呜y", "CSV morph substring rule matched");
    Check(!service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                      MMS_I18N_KIND_READ_VALUE, "arm", ruled),
          "CSV case-sensitive rule skips lowercase");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, "Arm", ruled) &&
          ruled == u8"手臂", "CSV case-sensitive rule matches exact case");
    Check(!service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                      MMS_I18N_KIND_STATIC_UI, u8"全ての親", ruled),
          "CSV READ_VALUE rule does not affect STATIC_UI");

    // 9. LoadPacksFromDirectory loads .json and .csv, infers language suffix, skips bad files, reloads atomically.
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / L"mms_localization_pack_test";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);
    {
        std::ofstream(tempDir / "01_base.csv", std::ios::binary)
            << u8"bone,センター,重心,,\n";
        std::ofstream(tempDir / "02_bad.json", std::ios::binary)
            << "{not valid json";
        std::ofstream(tempDir / "03_en.en.csv", std::ios::binary)
            << u8"bone,センター,Center,,\n";
        std::ofstream(tempDir / "04_pack.json", std::ios::binary)
            << R"({"language":"zh-CN","rules":[{"scopeKind":1,"scopeId":"mms.model.bone","matchMode":0,"readKind":1,"flags":0,"source":"TestBone","target":"测试骨"}]})";
    }
    const size_t loaded1 = service.LoadPacksFromDirectory(tempDir.wstring());
    const size_t loaded2 = service.LoadPacksFromDirectory(tempDir.wstring());
    Check(loaded1 == 3 && loaded2 == 3 && service.LoadedPackCount() == 3,
          "LoadPacksFromDirectory loads 3 valid packs and replaces cleanly on reload");
    service.SetCurrentLanguage("zh-CN", false);
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, u8"センター", ruled) &&
          ruled == u8"重心", "directory CSV default zh-CN active");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, "TestBone", ruled) &&
          ruled == u8"测试骨", "directory JSON pack active");
    service.SetCurrentLanguage("en", false);
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, u8"センター", ruled) &&
          ruled == "Center", "directory .en.csv inferred language en active");
    fs::remove_all(tempDir, ec);

    // 10. CSV supports English aliases, arbitrary dotted scopeIds, and optional readKind column.
    const std::string multiScopeCsv =
        "scope,source,target,matchMode,caseSensitive,readKind\n"
        u8"bone,^右(.+)$,R_$1,regex,,\n"
        u8"morph,まばたき,瞬き,,,\n"
        u8"group,体(上),上半身,,,\n"
        u8"material,肌,スキン,,,\n"
        u8"ui,File,ファイル,,,\n"
        u8"global,CommonKey,共通値,,,\n"
        u8"MMS.Menu.File,Save Scene,シーンを保存,exact,case,\n"
        u8"mms.,BadScope,Ignored,,,\n"
        u8"org.dxfx12,Ray,レイ,substring,,\n"
        u8"org.dxfx12.menu,Bloom_([0-9]+),ブルーム$1,regex,,read_value\n"
        u8"org.dxfx12.menu,Gain,ゲイン,exact,,1\n";
    Check(service.LoadCsvRules(multiScopeCsv, "ja") == MMS_OK, "LoadCsvRules ja/dotted scopes ok");
    service.SetCurrentLanguage("ja", false);
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, u8"右腕", ruled) &&
          ruled == u8"R_腕", "English alias bone and regex work");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.morph",
                                     MMS_I18N_KIND_READ_VALUE, u8"まばたき", ruled) &&
          ruled == u8"瞬き", "English alias morph works");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.group",
                                     MMS_I18N_KIND_READ_VALUE, u8"体(上)", ruled) &&
          ruled == u8"上半身", "English alias group works");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.material",
                                     MMS_I18N_KIND_READ_VALUE, u8"肌", ruled) &&
          ruled == u8"スキン", "English alias material works");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.core",
                                     MMS_I18N_KIND_STATIC_UI, "File", ruled) &&
          ruled == u8"ファイル", "English alias ui works");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_GLOBAL, "",
                                     MMS_I18N_KIND_READ_VALUE, "CommonKey", ruled) &&
          ruled == u8"共通値", "English alias global works");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.file",
                                     MMS_I18N_KIND_STATIC_UI, "Save Scene", ruled) &&
          ruled == u8"シーンを保存", "dotted HOST_MODULE MMS.Menu.File normalized to mms.menu.file");
    Check(!service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.file",
                                      MMS_I18N_KIND_STATIC_UI, "save scene", ruled),
          "case flag respected");
    Check(!service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.",
                                      MMS_I18N_KIND_STATIC_UI, "BadScope", ruled),
          "malformed dotted scopeId mms. rejected");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_PLUGIN_MOD, "org.dxfx12.menu",
                                     MMS_I18N_KIND_STATIC_UI, "My Ray FX", ruled) &&
          ruled == u8"My レイ FX", "dotted PLUGIN org.dxfx12 inherits to PLUGIN_MOD");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_PLUGIN_MOD, "org.dxfx12.menu",
                                     MMS_I18N_KIND_READ_VALUE, "Bloom_4", ruled) &&
          ruled == u8"ブルーム4", "dotted PLUGIN_MOD with explicit readKind=read_value works");
    Check(service.TryTranslateString(MMS_I18N_SCOPE_PLUGIN_MOD, "org.dxfx12.menu",
                                     MMS_I18N_KIND_READ_VALUE, "Gain", ruled) &&
          ruled == u8"ゲイン", "numeric readKind=1 works");

    // 11. LoadPacksFromDirectory infers .ja.csv suffix.
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);
    {
        std::ofstream(tempDir / "bones.ja.csv", std::ios::binary)
            << u8"bone,Center,センター,,\n";
    }
    Check(service.LoadPacksFromDirectory(tempDir.wstring()) == 1,
          "LoadPacksFromDirectory loads .ja.csv");
    service.SetCurrentLanguage("ja", false);
    Check(service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, "Center", ruled) &&
          ruled == u8"センター", "directory .ja.csv inferred language ja active");
    fs::remove_all(tempDir, ec);

    // 12. Adding new languages from JSON/CSV packs and cleaning them up on reload.
    fs::create_directories(tempDir, ec);
    {
        std::ofstream(tempDir / "01_korean.ko.csv", std::ios::binary)
            << u8"bone,Center,중심,,\n";
        std::ofstream(tempDir / "02_german.json", std::ios::binary)
            << R"({"language":"de","displayName":"Deutsch","fontFamily":"Segoe UI","rules":[{"scopeKind":1,"scopeId":"mms.menu.file","matchMode":0,"readKind":0,"flags":0,"source":"Open","target":"Öffnen"}]})";
    }
    Check(service.LoadPacksFromDirectory(tempDir.wstring()) == 2,
          "LoadPacksFromDirectory loads new ko CSV and de JSON languages");
    Check(service.SetCurrentLanguage("ko", false) == MMS_OK &&
          service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.model.bone",
                                     MMS_I18N_KIND_READ_VALUE, "Center", ruled) &&
          ruled == u8"중심", "auto-added ko language from .ko.csv works");
    Check(service.SetCurrentLanguage("de", false) == MMS_OK &&
          service.CurrentFontFamily() == "Segoe UI" &&
          service.TryTranslateString(MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.file",
                                     MMS_I18N_KIND_STATIC_UI, "Open", ruled) &&
          ruled == u8"Öffnen", "auto-added de language with displayName and fontFamily from JSON works");
    bool foundDeDisplay = false;
    for (const auto& ch : service.LanguageChoices()) {
        if (ch.code == "de" && ch.displayName == "Deutsch") foundDeDisplay = true;
    }
    Check(foundDeDisplay, "JSON displayName registered in LanguageChoices");
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);
    Check(service.LoadPacksFromDirectory(tempDir.wstring()) == 0 &&
          service.CurrentLanguage() == "en",
          "removing pack languages cleans them up and resets active language to en");

    // 13. ExportCsvTemplate round-trip (handles commas/quotes, preserves active translations, respects scope boundaries).
    service.ReportVisible(MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.edit",
                          MMS_I18N_KIND_STATIC_UI, "edit.copy", "Copy, \"All\"");
    service.ReportVisible(MMS_I18N_SCOPE_HOST_MODULE, "mms.menu.edit",
                          MMS_I18N_KIND_STATIC_UI, "edit.paste", "Paste");
    service.ReportVisible(MMS_I18N_SCOPE_HOST_MODULE, "mms.menu2",
                          MMS_I18N_KIND_STATIC_UI, "menu2.item", "ShouldBeFilteredOut");
    service.RegisterCoreRule("en", MMS_I18N_MATCH_EXACT, MMS_I18N_RULE_CASE_SENSITIVE,
                             MMS_I18N_SCOPE_HOST_MODULE, MMS_I18N_KIND_STATIC_UI,
                             "mms.menu.edit", "Paste", "PasteNow");
    const fs::path exportFile = tempDir / "export_template.csv";
    Check(service.ExportCsvTemplate(exportFile.wstring(), "mms.menu"),
          "ExportCsvTemplate succeeds");
    std::string exportedBytes;
    {
        std::ifstream in(exportFile, std::ios::binary);
        exportedBytes.assign((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
    }
    Check(exportedBytes.find("\"Copy, \"\"All\"\"\"") != std::string::npos,
          "ExportCsvTemplate escapes commas and quotes per RFC 4180");
    Check(exportedBytes.find("mms.menu.edit,Paste,PasteNow,exact,case,static_ui") != std::string::npos,
          "ExportCsvTemplate preserves active rule translation and case flag over empty visible entry");
    Check(exportedBytes.find("ShouldBeFilteredOut") == std::string::npos,
          "ExportCsvTemplate filterScopeId respects dot boundary");
    Check(service.LoadCsvRules(exportedBytes, "fr") == MMS_OK,
          "ExportCsvTemplate output re-imports cleanly via LoadCsvRules");
    Check(service.SetCurrentLanguage("fr", false) == MMS_OK,
          "LoadCsvRules auto-registered fr language");
    fs::remove_all(tempDir, ec);

    if (gFailures == 0) std::printf("PASS: localization_tests\n");
    return gFailures == 0 ? 0 : 1;
}
