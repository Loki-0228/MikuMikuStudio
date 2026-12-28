// ===========================================================================
// 操作柄停靠角的程序目录设置。接口与约束见同名头文件。
//
// 生产设置存于 data/settings.json 的 viewport 节。
// 显式 LoadFrom/SaveTo 保留旧 INI 工具接口，供迁移与独立测试使用。
//
// 解析规则（严格）：
//   * 只认 [viewport] 节内的 corner= 行；节名写在方括号里、单独成行。
//   * 值必须整行就是 tl/tr/bl/br 之一（大小写不敏感），前后只允许空白。
//     corner=tl1、corner=tl x 这类带尾巴的值一律判非法。
//   * 读不到合法值就回退默认右下，绝不猜。
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "settings_json.hpp"
#include <Windows.h>

#include <mutex>
#include <atomic>
#include <algorithm>
#include <string>

#include "mikumikustudio/viewport_corner_settings.hpp"

namespace mikumikustudio {
namespace viewport_corner_settings {
namespace {

std::mutex g_mutex;
Corner g_corner = viewport_tool_layout::kDefaultCorner;
bool g_loaded = false;

const wchar_t* Token(Corner corner) {
    switch (corner) {
    case Corner::TopLeft: return L"tl";
    case Corner::TopRight: return L"tr";
    case Corner::BottomLeft: return L"bl";
    case Corner::BottomRight: return L"br";
    }
    return L"br";
}

bool IsSpace(char c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

char LowerAscii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// 大小写不敏感的定长比较（两侧都是 ASCII）。
bool EqNoCase(const char* text, size_t length, const char* expect) {
    size_t i = 0;
    for (; i < length && expect[i] != '\0'; ++i)
        if (LowerAscii(text[i]) != expect[i])
            return false;
    return i == length && expect[i] == '\0';
}

// 值必须整行恰好是 tl/tr/bl/br：长度 2，后面没有尾巴。
bool TokenToCorner(const char* text, size_t length, Corner* out) {
    if (length != 2)
        return false;
    struct Entry { char a, b; Corner corner; };
    static constexpr Entry kEntries[] = {
        {'t', 'l', Corner::TopLeft}, {'t', 'r', Corner::TopRight},
        {'b', 'l', Corner::BottomLeft}, {'b', 'r', Corner::BottomRight}};
    for (const Entry& entry : kEntries) {
        if (LowerAscii(text[0]) == entry.a && LowerAscii(text[1]) == entry.b) {
            *out = entry.corner;
            return true;
        }
    }
    return false;
}

// 整体失败时 *out 保持默认：非法值不是"部分读到"，直接回退。
bool Parse(const char* data, size_t size, Corner* out) {
    size_t pos = 0;
    if (size >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB &&
        static_cast<unsigned char>(data[2]) == 0xBF)
        pos = 3;                                  // 跳过 UTF-8 BOM
    bool inViewportSection = false;
    while (pos < size) {
        size_t end = pos;
        while (end < size && data[end] != '\n' && data[end] != '\r')
            ++end;
        size_t begin = pos;
        size_t last = end;
        while (begin < last && IsSpace(data[begin]))
            ++begin;
        while (last > begin && IsSpace(data[last - 1]))
            --last;
        if (last > begin) {
            if (data[begin] == '[' && data[last - 1] == ']') {
                // 节名行：只认 [viewport]（大小写不敏感）。
                inViewportSection = EqNoCase(data + begin + 1,
                                             last - begin - 2, "viewport");
            } else if (inViewportSection) {
                size_t eq = begin;
                while (eq < last && data[eq] != '=')
                    ++eq;
                if (eq < last && EqNoCase(data + begin, eq - begin, "corner")) {
                    if (!TokenToCorner(data + eq + 1, last - (eq + 1), out))
                        return false;             // 值带尾巴等：整体回退
                    return true;
                }
            }
        }
        if (end >= size)
            break;
        pos = end + 1;
        if (data[end] == '\r' && pos < size && data[pos] == '\n')
            ++pos;
    }
    return false;
}

// 只在绝对路径上补目录：相对路径（含 %VAR% 展开失败时的字面量）不建目录。
bool LooksAbsolute(const std::wstring& dir) {
    if (dir.size() >= 3 && dir[1] == L':' &&
        (dir[2] == L'\\' || dir[2] == L'/'))
        return true;
    return dir.size() >= 2 && dir[0] == L'\\' && dir[1] == L'\\';
}

}  // namespace

std::wstring SettingsPath() {
    return system_settings::Path().wstring();
}

bool LoadFrom(const std::wstring& path, Corner* out) {
    if (out == nullptr)
        return false;
    *out = viewport_tool_layout::kDefaultCorner;
    if (path.empty())
        return false;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;                      // 缺文件：默认值已就位
    char data[1024]{};
    DWORD read = 0;
    const BOOL ok = ReadFile(file, data, sizeof(data) - 1, &read, nullptr);
    CloseHandle(file);
    if (ok == FALSE)
        return false;
    return Parse(data, static_cast<size_t>(read), out);
}

bool SaveTo(const std::wstring& path, Corner corner) {
    if (path.empty())
        return false;
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos &&
        LooksAbsolute(path.substr(0, slash)))
        CreateDirectoryW(path.substr(0, slash).c_str(), nullptr);
    const std::wstring temp = path + L".tmp";
    std::string body = "[viewport]\r\ncorner=";
    for (const wchar_t* p = Token(corner); *p != L'\0'; ++p)
        body.push_back(static_cast<char>(*p));
    body += "\r\n";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, body.data(),
                              static_cast<DWORD>(body.size()), &written,
                              nullptr);
    CloseHandle(file);
    if (ok == FALSE || written != body.size()) {
        DeleteFileW(temp.c_str());
        return false;
    }
    // 临时文件 + 原子替换，避免写一半的 ini 被下次启动读到。
    if (!MoveFileExW(temp.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

namespace {
bool ReadLegIkPoleEnabled() noexcept {
    try {
        std::string section;
        if (system_settings::ReadSection("viewport", section) == system_settings::Result::Ok)
            return settings_json::Bool(settings_json::Object(section), "legIkPoleEnabled", false);
    } catch (...) {}
    return false;
}

std::atomic<bool>& LegIkPoleValue() noexcept {
    static std::atomic<bool> enabled{ReadLegIkPoleEnabled()};
    return enabled;
}

bool ReadMultiKeyBatchDragEnabled() noexcept {
    try {
        std::string section;
        if (system_settings::ReadSection("viewport", section) == system_settings::Result::Ok)
            return settings_json::Bool(settings_json::Object(section), "multiKeyBatchDragEnabled", false);
    } catch (...) {}
    return false;
}

std::atomic<bool>& MultiKeyBatchDragValue() noexcept {
    static std::atomic<bool> enabled{ReadMultiKeyBatchDragEnabled()};
    return enabled;
}

bool ReadModelComboViewportPickEnabled() noexcept {
    try {
        std::string section;
        if (system_settings::ReadSection("viewport", section) == system_settings::Result::Ok)
            return settings_json::Bool(settings_json::Object(section), "modelComboViewportPickEnabled", true);
    } catch (...) {}
    return true;
}

std::atomic<bool>& ModelComboViewportPickValue() noexcept {
    static std::atomic<bool> enabled{ReadModelComboViewportPickEnabled()};
    return enabled;
}

bool ReadShortcutViewportPickBoneEnabled() noexcept {
    try {
        std::string section;
        if (system_settings::ReadSection("viewport", section) == system_settings::Result::Ok)
            return settings_json::Bool(settings_json::Object(section), "shortcutViewportPickBoneEnabled", false);
    } catch (...) {}
    return false;
}

std::atomic<bool>& ShortcutViewportPickBoneValue() noexcept {
    static std::atomic<bool> enabled{ReadShortcutViewportPickBoneEnabled()};
    return enabled;
}

bool ReadVideoExportFrameProgressEnabled() noexcept {
    try {
        std::string section;
        if (system_settings::ReadSection("viewport", section) == system_settings::Result::Ok)
            return settings_json::Bool(settings_json::Object(section), "videoExportFrameProgressEnabled", true);
    } catch (...) {}
    return true;
}

std::atomic<bool>& VideoExportFrameProgressValue() noexcept {
    static std::atomic<bool> enabled{ReadVideoExportFrameProgressEnabled()};
    return enabled;
}

int ReadGuideOpacity() {
    std::string body;
    if (system_settings::ReadSection("viewport", body) == system_settings::Result::Ok) try {
        const auto value = settings_json::UInt(settings_json::Object(body), "guideOpacity", 100);
        if (value <= 100) return static_cast<int>(value);
    } catch (...) {}
    return 100;
}
std::atomic<int>& GuideOpacityValue() {
    static std::atomic<int> opacity{ReadGuideOpacity()};
    return opacity;
}

bool ReadGuideVisible() noexcept {
    try {
        std::string section;
        if (system_settings::ReadSection("viewport", section) == system_settings::Result::Ok)
            return settings_json::Bool(settings_json::Object(section), "guideVisible", true);
    } catch (...) {}
    return true;
}
std::atomic<bool>& GuideVisibleValue() noexcept {
    static std::atomic<bool> visible{ReadGuideVisible()};
    return visible;
}

constexpr std::array<std::uint32_t, 3> kDefaultGuideAxisRgb = {
    0xFF0000u, 0x00FF00u, 0x0000FFu};

bool ParseHexRgb(const std::string& text, std::uint32_t& out) noexcept {
    std::size_t start = 0;
    if (!text.empty() && text[0] == '#') start = 1;
    if (text.size() - start != 6) return false;
    std::uint32_t value = 0;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char ch = text[i];
        std::uint32_t nibble = 0;
        if (ch >= '0' && ch <= '9') nibble = static_cast<std::uint32_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') nibble = static_cast<std::uint32_t>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') nibble = static_cast<std::uint32_t>(ch - 'A' + 10);
        else return false;
        value = (value << 4) | nibble;
    }
    out = value & 0x00FFFFFFu;
    return true;
}

std::string FormatHexRgb(std::uint32_t rgb) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out(7, '#');
    rgb &= 0x00FFFFFFu;
    for (int i = 0; i < 6; ++i)
        out[6 - i] = kHex[(rgb >> (i * 4)) & 0xFu];
    return out;
}

std::array<std::uint32_t, 3> ReadGuideAxisColors() noexcept {
    auto colors = kDefaultGuideAxisRgb;
    try {
        std::string body;
        if (system_settings::ReadSection("viewport", body) != system_settings::Result::Ok)
            return colors;
        const auto root = settings_json::Object(body);
        const auto it = root.object.find("guideAxisColors");
        if (it == root.object.end() || it->second.kind != plugins::Json::Array ||
            it->second.array.size() != 3)
            return colors;
        for (int axis = 0; axis < 3; ++axis) {
            const auto& entry = it->second.array[axis];
            std::uint32_t parsed = colors[axis];
            if (entry.kind == plugins::Json::StringValue) {
                if (ParseHexRgb(entry.text, parsed))
                    colors[axis] = parsed;
            } else if (entry.kind == plugins::Json::Number) {
                const auto v = entry.UInt();
                if (v <= 0x00FFFFFFu)
                    colors[axis] = static_cast<std::uint32_t>(v);
            }
        }
    } catch (...) {}
    return colors;
}

struct GuideAxisColorState {
    std::array<std::atomic<std::uint32_t>, 3> rgb{
        kDefaultGuideAxisRgb[0], kDefaultGuideAxisRgb[1], kDefaultGuideAxisRgb[2]};
    std::atomic<std::uint64_t> revision{1};
    GuideAxisColorState() noexcept {
        const auto loaded = ReadGuideAxisColors();
        for (int i = 0; i < 3; ++i)
            rgb[i].store(loaded[i], std::memory_order_relaxed);
    }
};

GuideAxisColorState& GuideAxisColorsValue() noexcept {
    static GuideAxisColorState state;
    return state;
}
}
bool LegIkPoleEnabled() noexcept {
    return LegIkPoleValue().load(std::memory_order_relaxed);
}

bool SetLegIkPoleEnabled(bool enabled) noexcept {
    if (system_settings::WriteSection("viewport", enabled
        ? "{\"legIkPoleEnabled\":true}" : "{\"legIkPoleEnabled\":false}") != system_settings::Result::Ok)
        return false;
    LegIkPoleValue().store(enabled, std::memory_order_relaxed);
    return true;
}

bool MultiKeyBatchDragEnabled() noexcept {
    return MultiKeyBatchDragValue().load(std::memory_order_relaxed);
}

bool SetMultiKeyBatchDragEnabled(bool enabled) noexcept {
    if (system_settings::WriteSection("viewport", enabled
        ? "{\"multiKeyBatchDragEnabled\":true}" : "{\"multiKeyBatchDragEnabled\":false}") != system_settings::Result::Ok)
        return false;
    MultiKeyBatchDragValue().store(enabled, std::memory_order_relaxed);
    return true;
}

bool ModelComboViewportPickEnabled() noexcept {
    return ModelComboViewportPickValue().load(std::memory_order_relaxed);
}

bool SetModelComboViewportPickEnabled(bool enabled) noexcept {
    if (system_settings::WriteSection("viewport", enabled
        ? "{\"modelComboViewportPickEnabled\":true}" : "{\"modelComboViewportPickEnabled\":false}") != system_settings::Result::Ok)
        return false;
    ModelComboViewportPickValue().store(enabled, std::memory_order_relaxed);
    return true;
}

bool ShortcutViewportPickBoneEnabled() noexcept {
    return ShortcutViewportPickBoneValue().load(std::memory_order_relaxed);
}

bool SetShortcutViewportPickBoneEnabled(bool enabled) noexcept {
    if (system_settings::WriteSection("viewport", enabled
        ? "{\"shortcutViewportPickBoneEnabled\":true}" : "{\"shortcutViewportPickBoneEnabled\":false}") != system_settings::Result::Ok)
        return false;
    ShortcutViewportPickBoneValue().store(enabled, std::memory_order_relaxed);
    return true;
}

bool VideoExportFrameProgressEnabled() noexcept {
    return VideoExportFrameProgressValue().load(std::memory_order_relaxed);
}

bool SetVideoExportFrameProgressEnabled(bool enabled) noexcept {
    if (system_settings::WriteSection("viewport", enabled
        ? "{\"videoExportFrameProgressEnabled\":true}" : "{\"videoExportFrameProgressEnabled\":false}") != system_settings::Result::Ok)
        return false;
    VideoExportFrameProgressValue().store(enabled, std::memory_order_relaxed);
    return true;
}

bool GuideVisible() noexcept {
    return GuideVisibleValue().load(std::memory_order_relaxed);
}
bool SetGuideVisible(bool visible) noexcept {
    if (system_settings::WriteSection("viewport", visible
        ? "{\"guideVisible\":true}" : "{\"guideVisible\":false}") != system_settings::Result::Ok)
        return false;
    GuideVisibleValue().store(visible, std::memory_order_relaxed);
    return true;
}
bool ToggleGuideVisible() noexcept {
    return SetGuideVisible(!GuideVisible());
}
int GuideOpacity() { return GuideOpacityValue().load(std::memory_order_relaxed); }
void PreviewGuideOpacity(int percent) {
    GuideOpacityValue().store(std::clamp(percent, 0, 100), std::memory_order_relaxed);
}
std::uint32_t DefaultGuideAxisRgb(int axis) noexcept {
    return kDefaultGuideAxisRgb[std::clamp(axis, 0, 2)];
}
std::uint32_t GuideAxisRgb(int axis) noexcept {
    return GuideAxisColorsValue().rgb[std::clamp(axis, 0, 2)].load(std::memory_order_relaxed) & 0x00FFFFFFu;
}
std::uint32_t GuideAxisColor(int axis) noexcept {
    return 0xFF000000u | GuideAxisRgb(axis);
}
std::array<std::uint32_t, 3> GuideAxisColors() noexcept {
    auto& state = GuideAxisColorsValue();
    return {
        state.rgb[0].load(std::memory_order_relaxed) & 0x00FFFFFFu,
        state.rgb[1].load(std::memory_order_relaxed) & 0x00FFFFFFu,
        state.rgb[2].load(std::memory_order_relaxed) & 0x00FFFFFFu};
}
bool HasCustomGuideAxisColors() noexcept {
    const auto colors = GuideAxisColors();
    return colors[0] != kDefaultGuideAxisRgb[0] ||
           colors[1] != kDefaultGuideAxisRgb[1] ||
           colors[2] != kDefaultGuideAxisRgb[2];
}
void PreviewGuideAxisColors(const std::array<std::uint32_t, 3>& rgb) noexcept {
    auto& state = GuideAxisColorsValue();
    bool changed = false;
    for (int i = 0; i < 3; ++i) {
        const std::uint32_t value = rgb[i] & 0x00FFFFFFu;
        if (state.rgb[i].exchange(value, std::memory_order_relaxed) != value)
            changed = true;
    }
    if (changed)
        state.revision.fetch_add(1, std::memory_order_relaxed);
}
bool SaveGuideAxisColors() noexcept {
    const auto colors = GuideAxisColors();
    const std::string json = "{\"guideAxisColors\":[\"" +
        FormatHexRgb(colors[0]) + "\",\"" +
        FormatHexRgb(colors[1]) + "\",\"" +
        FormatHexRgb(colors[2]) + "\"]}";
    return system_settings::WriteSection("viewport", json) == system_settings::Result::Ok;
}
std::uint64_t GuideColorsRevision() noexcept {
    return GuideAxisColorsValue().revision.load(std::memory_order_relaxed);
}
void Reload() {
    {
        std::lock_guard<std::mutex> guard(g_mutex);
        g_loaded = false;
        g_corner = viewport_tool_layout::kDefaultCorner;
    }
    PreviewGuideOpacity(ReadGuideOpacity());
    GuideVisibleValue().store(ReadGuideVisible(), std::memory_order_relaxed);
    PreviewGuideAxisColors(ReadGuideAxisColors());
    LegIkPoleValue().store(ReadLegIkPoleEnabled(), std::memory_order_relaxed);
    MultiKeyBatchDragValue().store(ReadMultiKeyBatchDragEnabled(), std::memory_order_relaxed);
    ModelComboViewportPickValue().store(ReadModelComboViewportPickEnabled(), std::memory_order_relaxed);
    ShortcutViewportPickBoneValue().store(ReadShortcutViewportPickBoneEnabled(), std::memory_order_relaxed);
    VideoExportFrameProgressValue().store(ReadVideoExportFrameProgressEnabled(), std::memory_order_relaxed);
}
bool SaveGuideOpacity() {
    return system_settings::WriteSection("viewport", "{\"guideOpacity\":" +
        std::to_string(GuideOpacity()) + "}") == system_settings::Result::Ok;
}

Corner Current() {
    std::lock_guard<std::mutex> guard(g_mutex);
    if (!g_loaded) {
        g_loaded = true;
        std::string body;
        const auto result = system_settings::ReadSection("viewport", body);
        if (result == system_settings::Result::Ok) try {
            const auto object = settings_json::Object(body);
            const auto token = settings_json::String(object, "corner", "br");
            TokenToCorner(token.data(), token.size(), &g_corner);
        } catch (...) { g_corner = viewport_tool_layout::kDefaultCorner; }
        else if (result == system_settings::Result::Missing) {
            LoadFrom(local_data::File(L"viewport.ini").wstring(), &g_corner);
            std::string token;
            for (const wchar_t* p = Token(g_corner); *p; ++p) token += char(*p);
            system_settings::CompareExchangeSection("viewport", nullptr, "{\"corner\":" + settings_json::Quote(token) + "}");
        }
    }
    return g_corner;
}

bool Set(Corner corner) {
    bool saved = false;
    {
        std::lock_guard<std::mutex> guard(g_mutex);
        g_corner = corner;      // 本次运行立刻生效，与是否写盘无关
        g_loaded = true;
        std::string token;
        for (const wchar_t* p = Token(corner); *p; ++p) token += char(*p);
        saved = system_settings::WriteSection("viewport", "{\"corner\":" + settings_json::Quote(token) + "}") ==
            system_settings::Result::Ok;
    }
    return saved;
}

void ResetCacheForTest(Corner corner) {
    std::lock_guard<std::mutex> guard(g_mutex);
    g_corner = corner;
    g_loaded = true;
}

}  // namespace viewport_corner_settings
}  // namespace mikumikustudio
