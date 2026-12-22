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

struct TranslatorPlugin {
    MmsHostV1 host{};
    mms::sdk::CommandUi controls;
    MmsLocalizationApiV1 i18n{};
    MmsHandle langSub = 0;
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
            outErr = "API Key is empty.";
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
            outErr = "HTTP request failed (status " + std::to_string(status) + ").";
            return {};
        }
        const std::string content = ExtractAssistantContent(opts.mode, response);
        const auto parsed = ParseJsonStringArray(content);
        if (parsed.size() != sources.size()) {
            outErr = "LLM returned " + std::to_string(parsed.size()) +
                     " items (expected " + std::to_string(sources.size()) + ").";
            return {};
        }
        return parsed;
    }

    ExportSummary RunExport(const ExportOptions& opts) {
        ExportSummary sum;
        if (!i18n.collectVisibleTexts) {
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
            sum.error = "Select at least one sheet to export.";
            return sum;
        }
        sum.ok = llm_translator::WriteOdsFile(opts.outputPath.c_str(), sheets);
        if (!sum.ok && sum.error.empty()) {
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
    AddCtrl(dlg, L"STATIC", L"Target Language (BCP-47):", 0, -1, 14, 14, 150, 18);
    HWND langCombo = AddCtrl(dlg, L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, IDC_TARGET_LANG, 170, 10, 140, 160);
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

    AddCtrl(dlg, L"STATIC", L"Scope Filter (empty=All):", 0, -1, 326, 14, 140, 18);
    AddCtrl(dlg, L"EDIT", ToWide(o.scopeFilter).c_str(), ES_AUTOHSCROLL | WS_TABSTOP, IDC_SCOPE_FILTER, 470, 10, 160, 22, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"BUTTON", L"Export Settings", BS_GROUPBOX, -1, 12, 40, 618, 72);
    AddCtrl(dlg, L"BUTTON", L"Include ReplaceTable sheet (rule table)", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_INC_REPLACE, 22, 58, 290, 18);
    AddCtrl(dlg, L"BUTTON", L"Include HookTextTable sheet (visible UI text)", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_INC_HOOK, 322, 58, 298, 18);
    AddCtrl(dlg, L"BUTTON", L"Include entries already translated in target language", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_INC_EXISTING, 22, 82, 300, 18);
    AddCtrl(dlg, L"BUTTON", L"Auto-translate missing entries via LLM before export", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_ENABLE_LLM, 322, 82, 298, 18);
    CheckDlgButton(dlg, IDC_INC_REPLACE, o.includeReplaceTable ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_INC_HOOK, o.includeHookTable ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_INC_EXISTING, o.includeExisting ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dlg, IDC_ENABLE_LLM, o.enableLlm ? BST_CHECKED : BST_UNCHECKED);

    AddCtrl(dlg, L"BUTTON", L"LLM API (Optional — External Plugin Only)", BS_GROUPBOX, -1, 12, 120, 618, 178);
    AddCtrl(dlg, L"STATIC", L"Provider:", 0, -1, 22, 142, 70, 18);
    HWND prov = AddCtrl(dlg, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, IDC_PROVIDER, 96, 138, 180, 120);
    SendMessageW(prov, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"DeepSeek (Default)"));
    SendMessageW(prov, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"OpenAI Compatible"));
    SendMessageW(prov, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Claude (Anthropic)"));
    SendMessageW(prov, CB_SETCURSEL, static_cast<WPARAM>(o.mode), 0);

    AddCtrl(dlg, L"STATIC", L"Base URL:", 0, -1, 292, 142, 68, 18);
    AddCtrl(dlg, L"EDIT", ToWide(o.baseUrl).c_str(), ES_AUTOHSCROLL | WS_TABSTOP, IDC_BASE_URL, 362, 138, 256, 22, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"STATIC", L"API Key:", 0, -1, 22, 172, 70, 18);
    AddCtrl(dlg, L"EDIT", ToWide(o.apiKey).c_str(), ES_PASSWORD | ES_AUTOHSCROLL | WS_TABSTOP, IDC_API_KEY, 96, 168, 210, 22, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"STATIC", L"Model:", 0, -1, 320, 172, 42, 18);
    HWND modelCombo = AddCtrl(dlg, L"COMBOBOX", L"", CBS_DROPDOWN | WS_VSCROLL | WS_TABSTOP, IDC_MODEL, 362, 168, 168, 180);
    SetWindowTextW(modelCombo, ToWide(o.model).c_str());
    AddCtrl(dlg, L"BUTTON", L"Fetch Models", BS_PUSHBUTTON | WS_TABSTOP, IDC_FETCH_MODELS, 536, 167, 82, 24);

    AddCtrl(dlg, L"STATIC", L"Style Prompt (default: 3D Animation Terminology):", 0, -1, 22, 200, 320, 18);
    AddCtrl(dlg, L"EDIT", ToWide(o.stylePrompt).c_str(),
            ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, IDC_STYLE_PROMPT, 22, 220, 596, 68, WS_EX_CLIENTEDGE);

    AddCtrl(dlg, L"STATIC", L"Output .ods:", 0, -1, 14, 312, 80, 18);
    AddCtrl(dlg, L"EDIT", o.outputPath.c_str(), ES_AUTOHSCROLL | WS_TABSTOP, IDC_OUTPUT_PATH, 96, 308, 444, 22, WS_EX_CLIENTEDGE);
    AddCtrl(dlg, L"BUTTON", L"Browse…", BS_PUSHBUTTON | WS_TABSTOP, IDC_BROWSE_OUT, 548, 307, 82, 24);

    AddCtrl(dlg, L"STATIC", L"Ready. Select options and click Export (.ods).", 0, IDC_STATUS_LABEL, 14, 346, 420, 20);
    AddCtrl(dlg, L"BUTTON", L"Export (.ods)", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 442, 342, 94, 26);
    AddCtrl(dlg, L"BUTTON", L"Close", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 544, 342, 86, 26);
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
            wchar_t fileBuf[MAX_PATH]{};
            std::wstring cur = ToWide(GetControlUtf8(hwnd, IDC_OUTPUT_PATH));
            wcsncpy_s(fileBuf, cur.c_str(), _TRUNCATE);
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.hwndOwner = hwnd;
            ofn.lpstrFilter = L"OpenDocument Spreadsheet (*.ods)\0*.ods\0All Files (*.*)\0*.*\0";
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
            const auto opts = ReadOptions(hwnd);
            if (opts.apiKey.empty()) {
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, L"Enter an API Key before fetching models.");
                return 0;
            }
            SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, L"Fetching models…");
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
                    (L"Fetched " + std::to_wstring(ids.size()) + L" models.").c_str());
            } else {
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL,
                    (L"Fetch models failed (HTTP " + std::to_wstring(status) + L").").c_str());
            }
            return 0;
        }
        if (id == IDOK) {
            const auto opts = ReadOptions(hwnd);
            st->plugin->lastOptions = opts;
            SetDlgItemTextW(hwnd, IDC_STATUS_LABEL,
                opts.enableLlm ? L"Translating via LLM and exporting .ods…" : L"Exporting .ods…");
            UpdateWindow(hwnd);
            const auto sum = st->plugin->RunExport(opts);
            if (sum.ok) {
                std::wstring msg = L"Exported .ods successfully:\n" + opts.outputPath +
                    L"\n\nCollected visible texts: " + std::to_wstring(sum.totalCollected) +
                    L"\nReplaceTable rows: " + std::to_wstring(sum.exportedReplaceRows) +
                    L"\nHookTextTable rows: " + std::to_wstring(sum.exportedHookRows) +
                    L"\nSkipped (already translated): " + std::to_wstring(sum.skippedExisting) +
                    L"\nLLM translated: " + std::to_wstring(sum.llmTranslated);
                if (!sum.error.empty()) msg += L"\n\nNote: " + ToWide(sum.error);
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, L"Export complete.");
                MessageBoxW(hwnd, msg.c_str(), L"LLM Translator (mms.localization 1.0)", MB_OK | MB_ICONINFORMATION);
            } else {
                SetDlgItemTextW(hwnd, IDC_STATUS_LABEL, ToWide(sum.error).c_str());
                MessageBoxW(hwnd, ToWide(sum.error).c_str(), L"Export Failed", MB_OK | MB_ICONERROR);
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
    const int width = 656;
    const int height = 416;
    const int x = (GetSystemMetrics(SM_CXSCREEN) - width) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - height) / 2;
    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME, kClassName,
        L"Language Pack Export & LLM Translator (mms.localization 1.0)",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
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

static MmsResult MMS_CALL start(void* instance) noexcept {
    auto* p = static_cast<TranslatorPlugin*>(instance);
    if (!p) return MMS_E_ARGUMENT;

    if (p->i18n.registerModule) {
        MmsI18nModuleDescV1 rootMod{Header<MmsI18nModuleDescV1>(), MMS_I18N_SCOPE_PLUGIN, 0,
                                    Text(kModuleRoot), Text("LLM Translator")};
        p->i18n.registerModule(p->i18n.context, &rootMod);
        MmsI18nModuleDescV1 menuMod{Header<MmsI18nModuleDescV1>(), MMS_I18N_SCOPE_PLUGIN_MOD, 0,
                                    Text(kModuleMenu), Text("LLM Translator Menu")};
        p->i18n.registerModule(p->i18n.context, &menuMod);
    }
    if (p->i18n.subscribeLanguageChanged) {
        p->i18n.subscribeLanguageChanged(p->i18n.context, onLanguageChanged, p, &p->langSub);
    }
    if (p->i18n.reportVisibleText) {
        p->i18n.reportVisibleText(p->i18n.context, MMS_I18N_SCOPE_PLUGIN_MOD, Text(kModuleMenu),
                                  MMS_I18N_KIND_STATIC_UI, Text("menu.export_ods"),
                                  Text("Export Language Pack (.ods)…"));
    }

    mms::sdk::CommandUiSpec spec;
    spec.id = "org.example.llm_translator.export_ods";
    spec.owner = kModuleRoot;
    spec.label = "Export Language Pack (.ods)…";
    spec.description = "Open language pack export & LLM translation settings dialog.";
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
