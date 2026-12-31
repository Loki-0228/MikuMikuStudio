#pragma once
#include "settings_json.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include <algorithm>
#include <array>
#include <iomanip>
#include <locale>
#include <sstream>

namespace mikumikustudio::window_settings {
inline constexpr int kMaxBottomPanelExtra = 10000;

inline std::string BottomPanelExtraJson(const std::array<int, 11>& extra) {
    std::string out = "[";
    for (std::size_t i = 0; i < extra.size(); ++i) {
        if (i) out += ',';
        out += std::to_string(std::clamp(extra[i], 0, kMaxBottomPanelExtra));
    }
    out += ']';
    return out;
}

inline void ReadBottomPanelExtra(const settings_json::Json& json, std::array<int, 11>& target) {
    const auto found = json.object.find("bottomPanelExtra");
    if (found == json.object.end() || found->second.kind != settings_json::Json::Array) return;
    target.fill(0);
    const auto& items = found->second.array;
    const std::size_t count = (std::min)(items.size(), target.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (items[i].kind != settings_json::Json::Number) continue;
        const auto& text = items[i].text;
        if (text.empty() || text.find_first_not_of("-0123456789") != std::string::npos) continue;
        char* end = nullptr;
        const auto value = std::strtoll(text.c_str(), &end, 10);
        if (end && !*end && value >= 0) {
            target[i] = static_cast<int>((std::min)(value, static_cast<long long>(kMaxBottomPanelExtra)));
        }
    }
}

inline bool LoadBottomPanelSizing(const system_settings::Store& store, MMDApp& app) noexcept {
    std::string body;
    if (store.ReadSection("window", body) != system_settings::Result::Ok) return false;
    try {
        const auto object = settings_json::Object(body);
        if (object.object.find("bottomPanelExtra") == object.object.end()) return false;
        ReadBottomPanelExtra(object, app.bottomPanelSizing.extra);
        return true;
    } catch (...) {
        return false;
    }
}

inline bool LoadBottomPanelSizing(MMDApp& app) noexcept {
    try {
        const auto path = system_settings::Path();
        return !path.empty() && LoadBottomPanelSizing(system_settings::Store(path), app);
    } catch (...) {
        return false;
    }
}

inline bool SaveBottomPanelSizing(const system_settings::Store& store, const MMDApp& app) noexcept {
    const auto& extra = app.bottomPanelSizing.extra;
    const bool anyNonZero = std::any_of(extra.begin(), extra.end(), [](int v) { return v > 0; });
    if (!anyNonZero) {
        std::string body;
        if (store.ReadSection("window", body) != system_settings::Result::Ok) return true;
        try {
            const auto object = settings_json::Object(body);
            if (object.object.find("bottomPanelExtra") == object.object.end()) return true;
        } catch (...) {
            return false;
        }
    }
    return store.WriteSection("window",
        "{\"bottomPanelExtra\":" + BottomPanelExtraJson(extra) + "}") == system_settings::Result::Ok;
}

inline bool SaveBottomPanelSizing(const MMDApp& app) noexcept {
    try {
        const auto path = system_settings::Path();
        return !path.empty() && SaveBottomPanelSizing(system_settings::Store(path), app);
    } catch (...) {
        return false;
    }
}

inline std::string Snapshot(MMDApp& app, int x, int y, int width, int height,
    int maximized, int floating, int physics, int check119, int check12d) {
    std::string out = "{";
    auto number = [&](const char* name, auto value) {
        if (out.size() > 1) out += ',';
        out += settings_json::Quote(name) + ':' + std::to_string(value);
    };
    number("x",x); number("y",y); number("width",width); number("height",height);
    number("maximized",maximized); number("renderWidth",app.RenderWidth()); number("renderHeight",app.RenderHeight());
    number("sidebarWidth",app.FloatingWindow() ? app.SeparateWindowSidebarWidth() : app.SidebarWidth());
    number("uiLanguage",app.EnglishUI()); number("floating",floating);
    number("floatingMaximized",app.SeparateWindowMaximized());
    number("floatingX",app.SeparateWindowX()); number("floatingY",app.SeparateWindowY());
    number("floatingWidth",app.SeparateWindowWidth()); number("floatingHeight",app.SeparateWindowHeight());
    number("physicsFrame",physics); number("frameVolume",int(app.FrameVolumeControlEnabled()));
    number("frameNormalization",app.FrameNormalization());
    const float sidebarRatio = app.SidebarRatio();
    std::ostringstream ratio;
    ratio.imbue(std::locale::classic());
    ratio << std::fixed << std::setprecision(6) << (std::isfinite(sidebarRatio) ? sidebarRatio : -1.0f);
    out += ",\"sidebarRatio\":" + ratio.str();
    out += ",\"bottomPanelExtra\":" + BottomPanelExtraJson(app.bottomPanelSizing.extra);
    number("menu119",check119); number("menu12d",check12d);
    auto path = [&](const char* name, const wchar_t* value) { out += ',' + settings_json::Quote(name) + ':' + settings_json::Quote(std::wstring_view(value)); };
    path("modelDirectory",app.DirModel()); path("accessoryDirectory",app.DirAccs()); path("waveDirectory",app.DirWave());
    path("poseDirectory",app.DirPose()); path("motionDirectory",app.DirMotion()); path("userDirectory",app.DirUser()); path("backgroundDirectory",app.DirBg());
    return out + '}';
}
inline void ReadPath(const settings_json::Json& json, const char* name, wchar_t* target) {
    auto found = json.object.find(name);
    if (found == json.object.end() || found->second.kind != settings_json::Json::StringValue) return;
    try {
        const auto value = plugins::Wide(found->second.text);
        if (value.size() < 1000 && value.find(L'\0') == std::wstring::npos) wcscpy_s(target,1000,value.c_str());
    } catch (...) { /* Keep the valid default for malformed path text. */ }
}
}
