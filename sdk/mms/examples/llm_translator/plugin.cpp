#include <mms/cpp/ui.hpp>
#include <mms/localization.h>
#include "ods_writer.hpp"

#include <Windows.h>
#include <commdlg.h>
#include <winhttp.h>
#include <algorithm>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comdlg32.lib")

using mms::sdk::Header;
using mms::sdk::Text;

namespace {

constexpr const char* kModuleRoot = "org.example.llm_translator";
constexpr const char* kModuleMenu = "org.example.llm_translator.menu";

// Default 3D animation software terminology system prompt tuned for DeepSeek.
constexpr const char* kDefaultDeepSeekPrompt =
    "You are a professional localization engineer specializing in 3D animation, "
    "rigging, shader/VFX, and motion-authoring software (MMD/MikuMikuStudio/Blender/Maya style). "
    "Translate each UI string concisely using standard 3D animation terminology. "
    "Preserve placeholders (%s, %d, {0}), hotkeys (&F), and file extensions verbatim. "
    "Return ONLY a valid JSON array of translated strings matching the input order.";

enum class ApiMode {
    DeepSeek = 0, // OpenAI-compatible default: https://api.deepseek.com/v1
    OpenAI   = 1, // OpenAI-compatible custom endpoint
    Claude   = 2  // Anthropic Messages API: https://api.anthropic.com/v1
};

enum CtrlId : int {
    IDC_TARGET_LANG      = 1001,
    IDC_SCOPE_FILTER     = 1002,
    IDC_INC_REPLACE      = 1003,
    IDC_INC_HOOK         = 1004,
    IDC_INC_EXISTING     = 1005,
    IDC_ENABLE_LLM       = 1006,
    IDC_PROVIDER         = 1007,
    IDC_BASE_URL         = 1008,
    IDC_API_KEY          = 1009,
    IDC_MODEL            = 1010,
    IDC_FETCH_MODELS     = 1011,
    IDC_STYLE_PROMPT     = 1012,
    IDC_OUTPUT_PATH      = 1013,
    IDC_BROWSE_OUT       = 1014,
    IDC_STATUS_LABEL     = 1015
};

std::wstring ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

std::string ToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::string GetControlUtf8(HWND dlg, int id) {
    HWND ctrl = GetDlgItem(dlg, id);
    if (!ctrl) return {};
    const int len = GetWindowTextLengthW(ctrl);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len + 1), L'\0');
    GetWindowTextW(ctrl, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    return ToUtf8(buf);
}

std::string JsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 4);
    for (unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string JsonUnescapeAt(const std::string& s, size_t& pos) {
    std::string out;
    if (pos >= s.size() || s[pos] != '"') return out;
    ++pos;
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < s.size()) {
            char n = s[pos++];
            switch (n) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(n); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// Extracts top-level string array elements from a JSON array substring (e.g. ["a","b"]).
std::vector<std::string> ParseJsonStringArray(const std::string& text) {
    std::vector<std::string> out;
    size_t start = text.find('[');
    if (start == std::string::npos) return out;
    size_t pos = start + 1;
    while (pos < text.size()) {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n' || text[pos] == ',')) ++pos;
        if (pos >= text.size() || text[pos] == ']') break;
        if (text[pos] == '"') {
            out.push_back(JsonUnescapeAt(text, pos));
        } else {
            ++pos;
        }
    }
    return out;
}

// Extracts "id" strings from an OpenAI/Anthropic /models response.
std::vector<std::string> ParseModelIds(const std::string& json) {
    std::vector<std::string> ids;
    size_t pos = 0;
    while ((pos = json.find("\"id\"", pos)) != std::string::npos) {
        pos += 4;
        while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == ':')) ++pos;
        if (pos < json.size() && json[pos] == '"') {
            std::string id = JsonUnescapeAt(json, pos);
            if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end()) {
                ids.push_back(std::move(id));
            }
        }
    }
    return ids;
}

bool HttpRequest(const std::string& fullUrl, const wchar_t* method,
                 const std::wstring& extraHeaders, const std::string& body,
                 std::string& outResponse, DWORD& outStatus) {
    outResponse.clear();
    outStatus = 0;
    const std::wstring wUrl = ToWide(fullUrl);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[1024]{};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(wUrl.c_str(), 0, 0, &uc)) return false;

    HINTERNET hSession = WinHttpOpen(L"MMS-LLM-Translator/1.0",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 10000, 15000, 30000, 60000);

    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); return false; }

    const DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, method, pathBuf, nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return false; }

    BOOL ok = WinHttpSendRequest(hReq,
                                 extraHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : extraHeaders.c_str(),
                                 extraHeaders.empty() ? 0 : static_cast<DWORD>(extraHeaders.size()),
                                 body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
                                 static_cast<DWORD>(body.size()),
                                 static_cast<DWORD>(body.size()), 0);
    if (ok) ok = WinHttpReceiveResponse(hReq, nullptr);
    if (ok) {
        DWORD statusSize = sizeof(outStatus);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &statusSize, WINHTTP_NO_HEADER_INDEX);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(hReq, chunk.data(), avail, &read) || read == 0) break;
            chunk.resize(read);
            outResponse += chunk;
        }
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok && outStatus >= 200 && outStatus < 300;
}

std::string ExtractAssistantContent(ApiMode mode, const std::string& responseJson) {
    const char* key = (mode == ApiMode::Claude) ? "\"text\"" : "\"content\"";
    size_t pos = responseJson.find(key);
    if (pos == std::string::npos) return {};
    pos += std::strlen(key);
    while (pos < responseJson.size() && (responseJson[pos] == ' ' || responseJson[pos] == '\t' || responseJson[pos] == ':')) ++pos;
    if (pos >= responseJson.size() || responseJson[pos] != '"') return {};
    return JsonUnescapeAt(responseJson, pos);
}

std::string TrimTrailingSlash(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

struct ExportOptions {
    std::string targetLang = "zh-CN";
    std::string scopeFilter;
    bool includeReplaceTable = true;
    bool includeHookTable = true;
    bool includeExisting = false;
    bool enableLlm = false;
    ApiMode mode = ApiMode::DeepSeek;
    std::string baseUrl = "https://api.deepseek.com/v1";
    std::string apiKey;
    std::string model = "deepseek-chat";
    std::string stylePrompt = kDefaultDeepSeekPrompt;
    std::wstring outputPath;
};

struct ExportSummary {
    bool ok = false;
    uint32_t totalCollected = 0;
    uint32_t exportedHookRows = 0;
    uint32_t exportedReplaceRows = 0;
    uint32_t skippedExisting = 0;
    uint32_t llmTranslated = 0;
    std::string error;
};

struct UiStrings {
    const wchar_t* dlgTitle;
    const wchar_t* targetLang;
    const wchar_t* scopeFilter;
    const wchar_t* groupExport;
    const wchar_t* incReplace;
    const wchar_t* incHook;
    const wchar_t* incExisting;
    const wchar_t* enableLlm;
    const wchar_t* groupLlm;
    const wchar_t* provider;
    const wchar_t* provDeepSeek;
    const wchar_t* provOpenAi;
    const wchar_t* provClaude;
    const wchar_t* baseUrl;
    const wchar_t* apiKey;
    const wchar_t* model;
    const wchar_t* fetchModels;
    const wchar_t* stylePrompt;
    const wchar_t* outputOds;
    const wchar_t* browse;
    const wchar_t* statusReady;
    const wchar_t* btnExport;
    const wchar_t* btnClose;
    const wchar_t* statusNeedKey;
    const wchar_t* statusFetching;
    const wchar_t* statusFetchedFmt;
    const wchar_t* statusFetchedSuffix;
    const wchar_t* statusFetchFail;
    const wchar_t* statusTranslating;
    const wchar_t* statusExporting;
    const wchar_t* statusDone;
    const wchar_t* msgBoxTitle;
    const wchar_t* msgExportOk;
    const wchar_t* msgCollected;
    const wchar_t* msgReplaceRows;
    const wchar_t* msgHookRows;
    const wchar_t* msgSkipped;
    const wchar_t* msgLlmTranslated;
    const wchar_t* msgNote;
    const wchar_t* msgExportFailTitle;
    const wchar_t* fileFilter;
    const char* menuLabel;
    const char* menuDesc;
};

constexpr UiStrings kStringsEn{
    L"Language Pack Export & LLM Translator (mms.localization 1.0)",
    L"Target Language (BCP-47):",
    L"Scope Filter (empty=All):",
    L"Export Settings",
    L"Include ReplaceTable sheet (rule table)",
    L"Include HookTextTable sheet (visible UI text)",
    L"Include entries already translated in target language",
    L"Auto-translate missing entries via LLM before export",
    L"LLM API (Optional — External Plugin Only)",
    L"Provider:",
    L"DeepSeek (Default)",
    L"OpenAI Compatible",
    L"Claude (Anthropic)",
    L"Base URL:",
    L"API Key:",
    L"Model:",
    L"Fetch Models",
    L"Style Prompt (default: 3D Animation Terminology):",
    L"Output .ods:",
    L"Browse…",
    L"Ready. Select options and click Export (.ods).",
    L"Export (.ods)",
    L"Close",
    L"Enter an API Key before fetching models.",
    L"Fetching models…",
    L"Fetched ",
    L" models.",
    L"Fetch models failed (HTTP ",
    L"Translating via LLM and exporting .ods…",
    L"Exporting .ods…",
    L"Export complete.",
    L"LLM Translator (mms.localization 1.0)",
    L"Exported .ods successfully:\n",
    L"\n\nCollected visible texts: ",
    L"\nReplaceTable rows: ",
    L"\nHookTextTable rows: ",
    L"\nSkipped (already translated): ",
    L"\nLLM translated: ",
    L"\n\nNote: ",
    L"Export Failed",
    L"OpenDocument Spreadsheet (*.ods)\0*.ods\0All Files (*.*)\0*.*\0",
    "Export Language Pack (.ods)…",
    "Open language pack export & LLM translation settings dialog.",
};

constexpr UiStrings kStringsZh{
    L"语言包导出与 LLM 翻译工具 (mms.localization 1.0)",
    L"目标语言 (BCP-47)：",
    L"作用域筛选（留空=全部）：",
    L"导出设置",
    L"包含 ReplaceTable 工作表（替换规则表）",
    L"包含 HookTextTable 工作表（可见界面文本）",
    L"包含目标语言已翻译的条目",
    L"导出前通过 LLM 自动翻译缺失条目",
    L"LLM API（可选 — 仅外部插件使用）",
    L"服务商：",
    L"DeepSeek（默认）",
    L"OpenAI 兼容接口",
    L"Claude (Anthropic)",
    L"接口地址：",
    L"API 密钥：",
    L"模型：",
    L"获取模型",
    L"风格提示词（默认：3D 动画专业术语）：",
    L"输出 .ods：",
    L"浏览…",
    L"就绪。选择选项后点击“导出 (.ods)”。",
    L"导出 (.ods)",
    L"关闭",
    L"请先填写 API 密钥再获取模型列表。",
    L"正在获取模型列表…",
    L"已获取 ",
    L" 个模型。",
    L"获取模型失败（HTTP ",
    L"正在通过 LLM 翻译并导出 .ods…",
    L"正在导出 .ods…",
    L"导出完成。",
    L"LLM 翻译工具 (mms.localization 1.0)",
    L"成功导出 .ods 文件：\n",
    L"\n\n采集可见文本数：",
    L"\nReplaceTable 行数：",
    L"\nHookTextTable 行数：",
    L"\n跳过（已有翻译）：",
    L"\nLLM 翻译条数：",
    L"\n\n备注：",
    L"导出失败",
    L"OpenDocument 电子表格 (*.ods)\0*.ods\0所有文件 (*.*)\0*.*\0",
    "导出语言包 (.ods)…",
    "打开语言包导出与 LLM 翻译设置对话框。",
};

constexpr UiStrings kStringsJa{
    L"言語パック出力・LLM 翻訳ツール (mms.localization 1.0)",
    L"対象言語 (BCP-47)：",
    L"スコープ絞込（空=すべて）：",
    L"出力設定",
    L"ReplaceTable シートを含める（置換ルール表）",
    L"HookTextTable シートを含める（表示 UI テキスト）",
    L"対象言語で翻訳済みの項目を含める",
    L"出力前に LLM で未翻訳項目を自動翻訳する",
    L"LLM API（任意 — 外部プラグイン専用）",
    L"プロバイダ：",
    L"DeepSeek（既定）",
    L"OpenAI 互換",
    L"Claude (Anthropic)",
    L"ベース URL：",
    L"API キー：",
    L"モデル：",
    L"モデル取得",
    L"スタイルプロンプト（既定：3D アニメ専門用語）：",
    L"出力 .ods：",
    L"参照…",
    L"準備完了。オプションを選択して「出力 (.ods)」をクリックしてください。",
    L"出力 (.ods)",
    L"閉じる",
    L"モデル一覧を取得する前に API キーを入力してください。",
    L"モデル一覧を取得中…",
    L"",
    L" 件のモデルを取得しました。",
    L"モデル取得に失敗しました（HTTP ",
    L"LLM で翻訳して .ods を出力中…",
    L".ods を出力中…",
    L"出力が完了しました。",
    L"LLM 翻訳ツール (mms.localization 1.0)",
    L".ods ファイルを出力しました：\n",
    L"\n\n収集した表示テキスト数：",
    L"\nReplaceTable 行数：",
    L"\nHookTextTable 行数：",
    L"\nスキップ（翻訳済み）：",
    L"\nLLM 翻訳件数：",
    L"\n\n備考：",
    L"出力失敗",
    L"OpenDocument スプレッドシート (*.ods)\0*.ods\0すべてのファイル (*.*)\0*.*\0",
    "言語パックを出力 (.ods)…",
    "言語パック出力と LLM 翻訳設定ダイアログを開きます。",
};

const UiStrings& GetStrings(const std::string& langCode) {
    if (langCode.size() >= 2 && langCode[0] == 'z' && langCode[1] == 'h') return kStringsZh;
    if (langCode.size() >= 2 && langCode[0] == 'j' && langCode[1] == 'a') return kStringsJa;
    return kStringsEn;
}

struct TranslatorPlugin {
    MmsHostV1 host{};
    mms::sdk::CommandUi controls;
    MmsLocalizationApiV1 i18n{};
    MmsHandle langSub = 0;
    MmsHandle langTables[3]{};
    std::string currentLang = "en";
    ExportOptions lastOptions;

    TranslatorPlugin(const MmsHostV1& h, mms::sdk::UiServices ui, const MmsLocalizationApiV1& loc) noexcept
        : host(h), controls(std::move(ui)), i18n(loc) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring dir(exePath);
        const auto slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) dir.resize(slash + 1);
        lastOptions.outputPath = dir + L"languages\\visible_texts_export.ods";
    }

    std::string LookupLang(const std::string& lang, uint32_t scopeKind, const std::string& scopeId,
                           uint32_t readKind, const std::string& source) const {
        if (!i18n.translateForLanguage || source.empty()) return source;
        char buf[1024]{};
        uint32_t bytes = 0;
        const MmsResult r = i18n.translateForLanguage(
            i18n.context,
            {lang.data(), static_cast<uint64_t>(lang.size())},
            scopeKind,
            {scopeId.data(), static_cast<uint64_t>(scopeId.size())},
            readKind,
            {source.data(), static_cast<uint64_t>(source.size())},
            buf, sizeof(buf), &bytes);
        if (r == MMS_OK) return std::string(buf, bytes);
        return source;
    }

    std::vector<std::string> TranslateBatchLlm(const ExportOptions& opts,
                                               const std::vector<std::string>& sources,
                                               std::string& outErr) const {
        std::vector<std::string> results(sources.size());
        if (sources.empty()) return results;
        if (opts.apiKey.empty()) {
            outErr = ToUtf8(GetStrings(currentLang).statusNeedKey);
            return {};
        }
        const std::string base = TrimTrailingSlash(opts.baseUrl);
        const std::string userPayload = [&] {
            std::string arr = "Target language: " + opts.targetLang + "\nInput JSON array:\n[";
            for (size_t i = 0; i < sources.size(); ++i) {
                if (i) arr += ",";
                arr += "\"" + JsonEscape(sources[i]) + "\"";
            }
            arr += "]";
            return arr;
        }();

        std::string url;
        std::wstring headers;
        std::string body;
        if (opts.mode == ApiMode::Claude) {
            url = base + "/messages";
            headers = L"Content-Type: application/json\r\nx-api-key: " + ToWide(opts.apiKey) +
                      L"\r\nanthropic-version: 2023-06-01\r\n";
            body = "{\"model\":\"" + JsonEscape(opts.model) +
                   "\",\"max_tokens\":4096,\"system\":\"" + JsonEscape(opts.stylePrompt) +
                   "\",\"messages\":[{\"role\":\"user\",\"content\":\"" + JsonEscape(userPayload) + "\"}]}";
        } else {
            url = base + "/chat/completions";
            headers = L"Content-Type: application/json\r\nAuthorization: Bearer " + ToWide(opts.apiKey) + L"\r\n";
            body = "{\"model\":\"" + JsonEscape(opts.model) +
                   "\",\"temperature\":0.2,\"messages\":[{\"role\":\"system\",\"content\":\"" +
                   JsonEscape(opts.stylePrompt) +
                   "\"},{\"role\":\"user\",\"content\":\"" + JsonEscape(userPayload) + "\"}]}";
        }

        std::string response;
        DWORD status = 0;
        if (!HttpRequest(url, L"POST", headers, body, response, status)) {
            if (currentLang.size() >= 2 && currentLang[0] == 'z' && currentLang[1] == 'h')
                outErr = "HTTP 请求失败（状态码 " + std::to_string(status) + "）。";
            else if (currentLang.size() >= 2 && currentLang[0] == 'j' && currentLang[1] == 'a')
                outErr = "HTTP リクエストに失敗しました（ステータス " + std::to_string(status) + "）。";
            else
                outErr = "HTTP request failed (status " + std::to_string(status) + ").";
            return {};
        }
        const std::string content = ExtractAssistantContent(opts.mode, response);
        const auto parsed = ParseJsonStringArray(content);
        if (parsed.size() != sources.size()) {
            if (currentLang.size() >= 2 && currentLang[0] == 'z' && currentLang[1] == 'h')
                outErr = "LLM 返回了 " + std::to_string(parsed.size()) + " 条结果（预期 " + std::to_string(sources.size()) + " 条）。";
            else if (currentLang.size() >= 2 && currentLang[0] == 'j' && currentLang[1] == 'a')
                outErr = "LLM が " + std::to_string(parsed.size()) + " 件返しました（期待値 " + std::to_string(sources.size()) + " 件）。";
            else
                outErr = "LLM returned " + std::to_string(parsed.size()) + " items (expected " + std::to_string(sources.size()) + ").";
            return {};
        }
        return parsed;
    }

    ExportSummary RunExport(const ExportOptions& opts) {
        ExportSummary sum;
        if (!i18n.collectVisibleTexts) {
            if (currentLang.size() >= 2 && currentLang[0] == 'z' && currentLang[1] == 'h')
                sum.error = "mms.localization 的 collectVisibleTexts 不可用。";
            else if (currentLang.size() >= 2 && currentLang[0] == 'j' && currentLang[1] == 'a')
                sum.error = "mms.localization の collectVisibleTexts が利用できません。";
            else
                sum.error = "mms.localization collectVisibleTexts is unavailable.";
            return sum;
        }
        const auto slash = opts.outputPath.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            CreateDirectoryW(opts.outputPath.substr(0, slash).c_str(), nullptr);
        }

        uint32_t total = 0;
        const MmsString filterStr{opts.scopeFilter.data(), static_cast<uint64_t>(opts.scopeFilter.size())};
        i18n.collectVisibleTexts(i18n.context, filterStr, nullptr, 0, &total);
        std::vector<MmsI18nVisibleTextV1> items(total);
        if (total > 0) {
            uint32_t got = 0;
            i18n.collectVisibleTexts(i18n.context, filterStr, items.data(), total, &got);
            items.resize(got);
        }
        sum.totalCollected = static_cast<uint32_t>(items.size());

        struct RowData {
            std::string entryHash;
            uint32_t scopeKind = 0;
            uint32_t readKind = 0;
            std::string scopeId;
            std::string source;
            std::string enVal;
            std::string jaVal;
            std::string zhVal;
            std::string targetVal;
            bool hasTarget = false;
        };

        std::vector<RowData> rows;
        std::vector<size_t> missingIndices;
        for (const auto& item : items) {
            RowData rd;
            rd.entryHash.assign(item.entryHash.data ? item.entryHash.data : "", item.entryHash.bytes);
            rd.scopeKind = item.scopeKind;
            rd.readKind = item.readKind;
            rd.scopeId.assign(item.scopeId.data ? item.scopeId.data : "", item.scopeId.bytes);
            rd.source.assign(item.text.data ? item.text.data : "", item.text.bytes);
            rd.enVal = LookupLang("en", rd.scopeKind, rd.scopeId, rd.readKind, rd.source);
            const std::string ja = LookupLang("ja", rd.scopeKind, rd.scopeId, rd.readKind, rd.source);
            const std::string zh = LookupLang("zh-CN", rd.scopeKind, rd.scopeId, rd.readKind, rd.source);
            const std::string tgt = LookupLang(opts.targetLang, rd.scopeKind, rd.scopeId, rd.readKind, rd.source);
            rd.jaVal = (ja != rd.source) ? ja : "";
            rd.zhVal = (zh != rd.source) ? zh : "";
            rd.targetVal = (tgt != rd.source) ? tgt : "";
            rd.hasTarget = !rd.targetVal.empty() || opts.targetLang == "en";

            if (!opts.includeExisting && rd.hasTarget) {
                ++sum.skippedExisting;
                continue;
            }
            if (!rd.hasTarget) missingIndices.push_back(rows.size());
            rows.push_back(std::move(rd));
        }

        if (opts.enableLlm && !missingIndices.empty()) {
            constexpr size_t kBatchSize = 25;
            for (size_t offset = 0; offset < missingIndices.size(); offset += kBatchSize) {
                const size_t end = (std::min)(missingIndices.size(), offset + kBatchSize);
                std::vector<std::string> batch;
                batch.reserve(end - offset);
                for (size_t k = offset; k < end; ++k) batch.push_back(rows[missingIndices[k]].source);
                std::string err;
                const auto translated = TranslateBatchLlm(opts, batch, err);
                if (!err.empty()) {
                    sum.error = err;
                    break;
                }
                for (size_t k = offset; k < end; ++k) {
                    auto& row = rows[missingIndices[k]];
                    row.targetVal = translated[k - offset];
                    if (opts.targetLang == "zh-CN") row.zhVal = row.targetVal;
                    if (opts.targetLang == "ja") row.jaVal = row.targetVal;
                    ++sum.llmTranslated;
                }
            }
        }

        std::vector<llm_translator::OdsSheet> sheets;
        const bool extraTargetCol = (opts.targetLang != "en" && opts.targetLang != "ja" && opts.targetLang != "zh-CN");

        if (opts.includeReplaceTable) {
            llm_translator::OdsSheet replaceSheet;
            replaceSheet.name = "ReplaceTable";
            std::vector<std::string> header = {"ScopeKind", "ScopeId", "MatchMode", "CaseSensitive", "ReadKind", "Source", "en", "ja", "zh-CN"};
            if (extraTargetCol) header.push_back(opts.targetLang);
            replaceSheet.rows.push_back({header});
            for (const auto& rd : rows) {
                const std::string sk = std::to_string(rd.scopeKind);
                const std::string rk = (rd.readKind == MMS_I18N_KIND_READ_VALUE) ? "READ_VALUE" : "STATIC_UI";
                std::vector<std::string> cells = {sk, rd.scopeId, "EXACT", "0", rk, rd.source, rd.enVal, rd.jaVal, rd.zhVal};
                if (extraTargetCol) cells.push_back(rd.targetVal);
                replaceSheet.rows.push_back({cells});
                ++sum.exportedReplaceRows;
            }
            sheets.push_back(std::move(replaceSheet));
        }

        if (opts.includeHookTable) {
            llm_translator::OdsSheet hookSheet;
            hookSheet.name = "HookTextTable";
            std::vector<std::string> header = {"EntryHash", "ScopeId", "MatchMode", "CaseSensitive", "ReadKind", "SourceText", "en", "ja", "zh-CN"};
            if (extraTargetCol) header.push_back(opts.targetLang);
            hookSheet.rows.push_back({header});
            for (const auto& rd : rows) {
                const std::string rk = (rd.readKind == MMS_I18N_KIND_READ_VALUE) ? "READ_VALUE" : "STATIC_UI";
                std::vector<std::string> cells = {rd.entryHash, rd.scopeId, "EXACT", "0", rk, rd.source, rd.enVal, rd.jaVal, rd.zhVal};
                if (extraTargetCol) cells.push_back(rd.targetVal);
                hookSheet.rows.push_back({cells});
                ++sum.exportedHookRows;
            }
            sheets.push_back(std::move(hookSheet));
        }

        if (sheets.empty()) {
            if (currentLang.size() >= 2 && currentLang[0] == 'z' && currentLang[1] == 'h')
                sum.error = "请至少选择一个要导出的工作表。";
            else if (currentLang.size() >= 2 && currentLang[0] == 'j' && currentLang[1] == 'a')
                sum.error = "出力するシートを少なくとも 1 つ選択してください。";
            else
                sum.error = "Select at least one sheet to export.";
            return sum;
        }
        sum.ok = llm_translator::WriteOdsFile(opts.outputPath.c_str(), sheets);
        if (!sum.ok && sum.error.empty()) {
            if (currentLang.size() >= 2 && currentLang[0] == 'z' && currentLang[1] == 'h')
                sum.error = "写入 .ods 文件失败（是否已在 Excel 中打开？）。";
            else if (currentLang.size() >= 2 && currentLang[0] == 'j' && currentLang[1] == 'a')
                sum.error = ".ods ファイルの書き込みに失敗しました（Excel 等で開いていませんか？）。";
            else
                sum.error = "Failed to write .ods file (is it open in Excel?).";
        }
        return sum;
    }
};

struct DialogState {
    TranslatorPlugin* plugin = nullptr;
    bool running = true;
};

HWND AddCtrl(HWND dlg, const wchar_t* cls, const wchar_t* text, DWORD style, int id,
             int x, int y, int w, int h, DWORD exStyle = 0) {
    HWND c = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, dlg,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                             GetModuleHandleW(nullptr), nullptr);
    if (c) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
    return c;
}

void ApplyProviderDefaultUrl(HWND dlg, ApiMode mode) {
    if (mode == ApiMode::DeepSeek) {
        SetDlgItemTextW(dlg, IDC_BASE_URL, L"https://api.deepseek.com/v1");
        SetDlgItemTextW(dlg, IDC_MODEL, L"deepseek-chat");
    } else if (mode == ApiMode::OpenAI) {
        SetDlgItemTextW(dlg, IDC_BASE_URL, L"https://api.openai.com/v1");
        SetDlgItemTextW(dlg, IDC_MODEL, L"gpt-4o-mini");
    } else {
        SetDlgItemTextW(dlg, IDC_BASE_URL, L"https://api.anthropic.com/v1");
        SetDlgItemTextW(dlg, IDC_MODEL, L"claude-3-5-sonnet-20241022");
    }
}

void FillDialogControls(HWND dlg, TranslatorPlugin& p) {
    const auto& o = p.lastOptions;
    const auto& s = GetStrings(p.currentLang);
    AddCtrl(dlg, L"STATIC", s.targetLang, 0, -1, 14, 14, 168, 20);
    HWND langCombo = AddCtrl(dlg, L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, IDC_TARGET_LANG, 186, 10, 118, 160);
    if (p.i18n.listLanguages) {
        uint32_t count = 0;
        p.i18n.listLanguages(p.i18n.context, nullptr, 0, &count);
        std::vector<MmsLanguageDescV1> langs(count);
        if (count > 0) {
            p.i18n.listLanguages(p.i18n.context, langs.data(), count, &count);
            for (uint32_t i = 0; i < count; ++i) {
                std::string code(langs[i].code.data ? langs[i].code.data : "", langs[i].code.bytes);
                SendMessageW(langCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ToWide(code).c_str()));
            }
        }
    }
    SetWindowTextW(langCombo, ToWide(o.targetLang).c_str());

    AddCtrl(dlg, L"STATIC", s.scopeFilter, 0, -1, 322, 14, 176, 20);
    AddCtrl(dlg, L"EDIT", ToWide(o.scopeFilter).c_str(), ES_AUTOHSCROLL | WS_TABSTOP, IDC_SCOPE_FILTER, 502, 10, 190, 22, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"BUTTON", s.groupExport, BS_GROUPBOX, -1, 12, 40, 680, 76);
    AddCtrl(dlg, L"BUTTON", s.incReplace, BS_AUTOCHECKBOX | WS_TABSTOP, IDC_INC_REPLACE, 22, 58, 326, 20);
    AddCtrl(dlg, L"BUTTON", s.incHook, BS_AUTOCHECKBOX | WS_TABSTOP, IDC_INC_HOOK, 356, 58, 326, 20);
    AddCtrl(dlg, L"BUTTON", s.incExisting, BS_AUTOCHECKBOX | WS_TABSTOP, IDC_INC_EXISTING, 22, 84, 326, 20);
    AddCtrl(dlg, L"BUTTON", s.enableLlm, BS_AUTOCHECKBOX | WS_TABSTOP, IDC_ENABLE_LLM, 356, 84, 326, 20);
    CheckDlgButton(dlg, IDC_INC_REPLACE, o.includeReplaceTable ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_INC_HOOK, o.includeHookTable ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_INC_EXISTING, o.includeExisting ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_ENABLE_LLM, o.enableLlm ? BST_CHECKED : BST_UNCHECKED);

    AddCtrl(dlg, L"BUTTON", s.groupLlm, BS_GROUPBOX, -1, 12, 126, 680, 184);
    AddCtrl(dlg, L"STATIC", s.provider, 0, -1, 22, 148, 76, 20);
    HWND prov = AddCtrl(dlg, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, IDC_PROVIDER, 102, 144, 196, 120);
    SendMessageW(prov, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.provDeepSeek));
    SendMessageW(prov, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.provOpenAi));
    SendMessageW(prov, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.provClaude));
    SendMessageW(prov, CB_SETCURSEL, static_cast<WPARAM>(o.mode), 0);

    AddCtrl(dlg, L"STATIC", s.baseUrl, 0, -1, 312, 148, 78, 20);
    AddCtrl(dlg, L"EDIT", ToWide(o.baseUrl).c_str(), ES_AUTOHSCROLL | WS_TABSTOP, IDC_BASE_URL, 394, 144, 286, 22, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"STATIC", s.apiKey, 0, -1, 22, 178, 76, 20);
    AddCtrl(dlg, L"EDIT", ToWide(o.apiKey).c_str(), ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, IDC_API_KEY, 102, 174, 196, 22, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"STATIC", s.model, 0, -1, 312, 178, 78, 20);
    HWND modelCombo = AddCtrl(dlg, L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, IDC_MODEL, 394, 174, 180, 180);
    SetWindowTextW(modelCombo, ToWide(o.model).c_str());
    AddCtrl(dlg, L"BUTTON", s.fetchModels, BS_PUSHBUTTON | WS_TABSTOP, IDC_FETCH_MODELS, 582, 173, 98, 24);

    AddCtrl(dlg, L"STATIC", s.stylePrompt, 0, -1, 22, 206, 420, 20);
    AddCtrl(dlg, L"EDIT", ToWide(o.stylePrompt).c_str(),
            ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, IDC_STYLE_PROMPT, 22, 228, 658, 70, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"STATIC", s.outputOds, 0, -1, 14, 326, 86, 20);
    AddCtrl(dlg, L"EDIT", o.outputPath.c_str(), ES_AUTOHSCROLL | WS_TABSTOP, IDC_OUTPUT_PATH, 104, 322, 482, 22, WS_EX_CLIENTEDGE);
    AddCtrl(dlg, L"BUTTON", s.browse, BS_PUSHBUTTON | WS_TABSTOP, IDC_BROWSE_OUT, 594, 321, 98, 24);

    AddCtrl(dlg, L"STATIC", s.statusReady, 0, IDC_STATUS_LABEL, 14, 362, 466, 20);
    AddCtrl(dlg, L"BUTTON", s.btnExport, BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 488, 358, 106, 26);
    AddCtrl(dlg, L"BUTTON", s.btnClose, BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 602, 358, 90, 26);
}

ExportOptions ReadOptions(HWND dlg) {
    ExportOptions o;
    o.targetLang = GetControlUtf8(dlg, IDC_TARGET_LANG);
    if (o.targetLang.empty()) o.targetLang = "zh-CN";
    o.scopeFilter = GetControlUtf8(dlg, IDC_SCOPE_FILTER);
    o.includeReplaceTable = IsDlgButtonChecked(dlg, IDC_INC_REPLACE) == BST_CHECKED;
    o.includeHookTable = IsDlgButtonChecked(dlg, IDC_INC_HOOK) == BST_CHECKED;
    o.includeExisting = IsDlgButtonChecked(dlg, IDC_INC_EXISTING) == BST_CHECKED;
    o.enableLlm = IsDlgButtonChecked(dlg, IDC_ENABLE_LLM) == BST_CHECKED;
    const LRESULT sel = SendDlgItemMessageW(dlg, IDC_PROVIDER, CB_GETCURSEL, 0, 0);
    o.mode = (sel == 1) ? ApiMode::OpenAI : (sel == 2 ? ApiMode::Claude : ApiMode::DeepSeek);
    o.baseUrl = GetControlUtf8(dlg, IDC_BASE_URL);
    o.apiKey = GetControlUtf8(dlg, IDC_API_KEY);
    o.model = GetControlUtf8(dlg, IDC_MODEL);
    o.stylePrompt = GetControlUtf8(dlg, IDC_STYLE_PROMPT);
    o.outputPath = ToWide(GetControlUtf8(dlg, IDC_OUTPUT_PATH));
    return o;
}

LRESULT CALLBACK ExportWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_CREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        st = static_cast<DialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        if (st && st->plugin) FillDialogControls(hwnd, *st->plugin);
        return 0;
    }
    if (msg == WM_COMMAND && st && st->plugin) {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        if (id == IDC_PROVIDER && code == CBN_SELCHANGE) {
            const LRESULT sel = SendDlgItemMessageW(hwnd, IDC_PROVIDER, CB_GETCURSEL, 0, 0);
            ApplyProviderDefaultUrl(hwnd, sel == 1 ? ApiMode::OpenAI : (sel == 2 ? ApiMode::Claude : ApiMode::DeepSeek));
            return 0;
        }
        if (id == IDC_BROWSE_OUT) {
            const auto& s = GetStrings(st->plugin->currentLang);
            wchar_t fileBuf[MAX_PATH]{};
            std::wstring cur = ToWide(GetControlUtf8(hwnd, IDC_OUTPUT_PATH));
            wcsncpy_s(fileBuf, cur.c_str(), _TRUNCATE);
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = s.fileFilter;
            ofn.lpstrFile = fileBuf;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrDefExt = L"ods";
            ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
            if (GetSaveFileNameW(&ofn)) {
                SetDlgItemTextW(hwnd, IDC_OUTPUT_PATH, fileBuf);
            }
            return 0;
        }
        if (id == IDC_FETCH_MODELS) {
            const auto& s = GetStrings(st->plugin->currentLang);
            const auto opts = ReadOptions(hwnd);
            if (opts.apiKey.empty()) {
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, s.statusNeedKey);
                return 0;
            }
            SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, s.statusFetching);
            UpdateWindow(hwnd);
            const std::string url = TrimTrailingSlash(opts.baseUrl) + "/models";
            const std::wstring headers = (opts.mode == ApiMode::Claude)
                ? (L"x-api-key: " + ToWide(opts.apiKey) + L"\r\nanthropic-version: 2023-06-01\r\n")
                : (L"Authorization: Bearer " + ToWide(opts.apiKey) + L"\r\n");
            std::string resp;
            DWORD status = 0;
            if (HttpRequest(url, L"GET", headers, {}, resp, status)) {
                const auto ids = ParseModelIds(resp);
                HWND modelCombo = GetDlgItem(hwnd, IDC_MODEL);
                SendMessageW(modelCombo, CB_RESETCONTENT, 0, 0);
                for (const auto& m : ids) {
                    SendMessageW(modelCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(ToWide(m).c_str()));
                }
                if (!ids.empty()) SetWindowTextW(modelCombo, ToWide(ids[0]).c_str());
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL,
                    (std::wstring(s.statusFetchedFmt) + std::to_wstring(ids.size()) + s.statusFetchedSuffix).c_str());
            } else {
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL,
                    (std::wstring(s.statusFetchFail) + std::to_wstring(status) + L").").c_str());
            }
            return 0;
        }
        if (id == IDOK) {
            const auto& s = GetStrings(st->plugin->currentLang);
            const auto opts = ReadOptions(hwnd);
            st->plugin->lastOptions = opts;
            SetDlgItemTextW(hwnd, IDC_STATUS_LABEL,
                opts.enableLlm ? s.statusTranslating : s.statusExporting);
            UpdateWindow(hwnd);
            const auto sum = st->plugin->RunExport(opts);
            if (sum.ok) {
                std::wstring msg = std::wstring(s.msgExportOk) + opts.outputPath +
                    s.msgCollected + std::to_wstring(sum.totalCollected) +
                    s.msgReplaceRows + std::to_wstring(sum.exportedReplaceRows) +
                    s.msgHookRows + std::to_wstring(sum.exportedHookRows) +
                    s.msgSkipped + std::to_wstring(sum.skippedExisting) +
                    s.msgLlmTranslated + std::to_wstring(sum.llmTranslated);
                if (!sum.error.empty()) msg += std::wstring(s.msgNote) + ToWide(sum.error);
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, s.statusDone);
                MessageBoxW(hwnd, msg.c_str(), s.msgBoxTitle, MB_OK | MB_ICONINFORMATION);
            } else {
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, ToWide(sum.error).c_str());
                MessageBoxW(hwnd, ToWide(sum.error).c_str(), s.msgExportFailTitle, MB_OK | MB_ICONERROR);
            }
            return 0;
        }
        if (id == IDCANCEL) {
            st->running = false;
            DestroyWindow(hwnd);
            return 0;
        }
    }
    if (msg == WM_CLOSE && st) {
        st->running = false;
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowExportDialog(TranslatorPlugin& plugin) {
    static const wchar_t* kClassName = L"MmsLlmTranslatorExportWnd";
    WNDCLASSW wc{};
    wc.lpfnWndProc = ExportWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClassName;
    RegisterClassW(&wc);

    DialogState state{&plugin, true};
    if (plugin.i18n.getCurrentLanguage) {
        char buf[64]{};
        uint32_t bytes = 0;
        if (plugin.i18n.getCurrentLanguage(plugin.i18n.context, buf, sizeof(buf), &bytes) == MMS_OK && bytes > 0) {
            plugin.currentLang.assign(buf, bytes);
        }
    }
    const auto& s = GetStrings(plugin.currentLang);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    RECT rc{0, 0, 704, 396};
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    const int x = (std::max)(0, (GetSystemMetrics(SM_CXSCREEN) - width) / 2);
    const int y = (std::max)(0, (GetSystemMetrics(SM_CYSCREEN) - height) / 2);
    HWND hwnd = CreateWindowExW(
        exStyle, kClassName,
        s.dlgTitle,
        style,
        x, y, width, height, nullptr, nullptr, GetModuleHandleW(nullptr), &state);
    if (!hwnd) return;
    MSG msg{};
    while (state.running && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

static void MMS_CALL onLanguageChanged(void* user, MmsString newCode) noexcept {
    if (!user) return;
    auto* p = static_cast<TranslatorPlugin*>(user);
    if (newCode.data && newCode.bytes > 0) {
        p->currentLang.assign(newCode.data, newCode.bytes);
    }
}

static MmsResult MMS_CALL getState(void*, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {};
    out->h = Header<MmsCommandStateV1>();
    out->enabled = out->visible = 1;
    return MMS_OK;
}

static MmsResult MMS_CALL invokeExport(void* context, MmsObjectRef, MmsSpan, MmsHandle) noexcept {
    auto* p = static_cast<TranslatorPlugin*>(context);
    if (!p) return MMS_E_ARGUMENT;
    ShowExportDialog(*p);
    return MMS_OK;
}

static MmsResult MMS_CALL create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    if (!out) return MMS_E_ARGUMENT;
    *out = nullptr;
    if (!host || !info || host->h.size < sizeof(*host) || info->h.size < sizeof(*info)) return MMS_E_ARGUMENT;
    if (host->h.major != 1 || info->h.major != 1) return MMS_E_VERSION;

    mms::sdk::UiServices ui;
    MmsResult r = mms::sdk::UiServices::Query(*host, ui);
    if (r != MMS_OK) return r;

    MmsLocalizationApiV1 loc{};
    r = host->queryService(host->context, Text(MMS_LOCALIZATION_SERVICE), 1, 0, sizeof(loc), &loc);
    if (r != MMS_OK) return r;

    auto* p = new (std::nothrow) TranslatorPlugin(*host, std::move(ui), loc);
    if (!p) return MMS_E_MEMORY;
    *out = p;
    return MMS_OK;
}

static void RegisterTranslatorTables(TranslatorPlugin& p) noexcept {
    if (!p.i18n.registerTable) return;
    auto rule = [](const char* scopeId, const char* src, const char* tgt) {
        MmsI18nRuleV1 r{Header<MmsI18nRuleV1>()};
        r.matchMode = MMS_I18N_MATCH_EXACT;
        r.scopeKind = MMS_I18N_SCOPE_PLUGIN_MOD;
        r.readKind = MMS_I18N_KIND_STATIC_UI;
        r.scopeId = Text(scopeId);
        r.source = Text(src);
        r.target = Text(tgt);
        return r;
    };
    const MmsI18nRuleV1 enRules[] = {
        rule(kModuleMenu, "Export Language Pack (.ods)…", kStringsEn.menuLabel),
    };
    const MmsI18nRuleV1 jaRules[] = {
        rule(kModuleMenu, "Export Language Pack (.ods)…", kStringsJa.menuLabel),
    };
    const MmsI18nRuleV1 zhRules[] = {
        rule(kModuleMenu, "Export Language Pack (.ods)…", kStringsZh.menuLabel),
    };
    p.i18n.registerTable(p.i18n.context, Text("en"), enRules, 1, &p.langTables[0]);
    p.i18n.registerTable(p.i18n.context, Text("ja"), jaRules, 1, &p.langTables[1]);
    p.i18n.registerTable(p.i18n.context, Text("zh-CN"), zhRules, 1, &p.langTables[2]);
}

static MmsResult MMS_CALL start(void* instance) noexcept {
    auto* p = static_cast<TranslatorPlugin*>(instance);
    if (!p) return MMS_E_ARGUMENT;

    if (p->i18n.getCurrentLanguage) {
        char buf[64]{};
        uint32_t bytes = 0;
        if (p->i18n.getCurrentLanguage(p->i18n.context, buf, sizeof(buf), &bytes) == MMS_OK && bytes > 0) {
            p->currentLang.assign(buf, bytes);
        }
    }
    if (p->i18n.registerModule) {
        MmsI18nModuleDescV1 rootMod{Header<MmsI18nModuleDescV1>(), MMS_I18N_SCOPE_PLUGIN, 0,
                                    Text(kModuleRoot), Text("LLM Translator")};
        p->i18n.registerModule(p->i18n.context, &rootMod);
        MmsI18nModuleDescV1 menuMod{Header<MmsI18nModuleDescV1>(), MMS_I18N_SCOPE_PLUGIN_MOD, 0,
                                    Text(kModuleMenu), Text("LLM Translator Menu")};
        p->i18n.registerModule(p->i18n.context, &menuMod);
    }
    RegisterTranslatorTables(*p);
    if (p->i18n.subscribeLanguageChanged) {
        p->i18n.subscribeLanguageChanged(p->i18n.context, onLanguageChanged, p, &p->langSub);
    }
    if (p->i18n.reportVisibleText) {
        p->i18n.reportVisibleText(p->i18n.context, MMS_I18N_SCOPE_PLUGIN_MOD, Text(kModuleMenu),
                                  MMS_I18N_KIND_STATIC_UI, Text("menu.export_ods"),
                                  Text("Export Language Pack (.ods)…"));
    }

    const auto& s = GetStrings(p->currentLang);
    mms::sdk::CommandUiSpec spec;
    spec.id = "org.example.llm_translator.export_ods";
    spec.owner = kModuleRoot;
    spec.label = s.menuLabel;
    spec.description = s.menuDesc;
    spec.context = p;
    spec.getState = getState;
    spec.invoke = invokeExport;
    spec.menu.id = "org.example.llm_translator.menu";
    spec.order = 50;
    return p->controls.Register(spec);
}

static void MMS_CALL onEvent(void*, const MmsEventV1*) noexcept {}

static MmsResult MMS_CALL stop(void* instance) noexcept {
    auto* p = static_cast<TranslatorPlugin*>(instance);
    if (!p) return MMS_OK;
    if (p->i18n.unregisterTable) {
        for (auto& tbl : p->langTables) {
            if (tbl) { p->i18n.unregisterTable(p->i18n.context, tbl); tbl = 0; }
        }
    }
    if (p->langSub && p->i18n.unsubscribeLanguageChanged) {
        p->i18n.unsubscribeLanguageChanged(p->i18n.context, p->langSub);
        p->langSub = 0;
    }
    return p->controls.Close();
}

static void MMS_CALL destroy(void* instance) noexcept {
    delete static_cast<TranslatorPlugin*>(instance);
}

} // namespace

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor,
                                              uint32_t outBytes, MmsPluginApiV1* out) {
    if (!out || outBytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    const MmsPluginApiV1 api{Header<MmsPluginApiV1>(), create, start, onEvent, stop, destroy};
    std::memcpy(out, &api, sizeof(api));
    return MMS_OK;
}
