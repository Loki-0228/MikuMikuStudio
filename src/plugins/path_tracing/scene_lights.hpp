#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <locale>
#include <memory>
#include <sstream>
#include <string_view>
#include <vector>

enum SceneLightType : uint32_t {
    DirectionalLight, DiskLight, PointLight, PointLightIes, RectangleLight,
    RimLight, SphereLight, SpotLight, SpotLightIes, TubeLight
};

inline constexpr const wchar_t* sceneLightNames[] = {
    L"方向光 · Directional", L"圆盘灯 · Disk", L"点光 · Point", L"IES 点光 · Point IES",
    L"矩形灯 · Rectangle", L"轮廓光 · Rim", L"球形灯 · Sphere", L"聚光 · Spot",
    L"IES 聚光 · Spot IES", L"管形灯 · Tube"
};

constexpr unsigned iesAzimuths = 128;
constexpr unsigned iesElevations = 65;
using IesSamples = std::array<float, iesAzimuths * iesElevations>;

struct SceneLight {
    SceneLightType type = PointLight;
    bool enabled = true;
    std::array<float, 3> position{0, 15, -10};
    std::array<float, 3> rotation{35, 0, 0};
    std::array<float, 3> color{1, 1, 1};
    float intensity = 30, range = 80, width = 2, height = 1;
    float innerAngle = 20, outerAngle = 35, rimPower = 2;
    std::wstring iesName, controller;
    std::shared_ptr<const IesSamples> ies;
};

inline bool IsIes(SceneLightType type) { return type == PointLightIes || type == SpotLightIes; }

inline std::shared_ptr<const IesSamples> ReadIesProfile(const std::filesystem::path& path) {
    if (std::filesystem::file_size(path) > 16 * 1024 * 1024) return {};
    std::ifstream in(path);
    in.imbue(std::locale::classic());
    std::string line;
    while (std::getline(in, line) && line.find("TILT=") != 0) {}
    if (line != "TILT=NONE" && line != "TILT=NONE\r") return {};

    std::string text((std::istreambuf_iterator<char>(in)), {});
    std::replace(text.begin(), text.end(), ',', ' ');
    std::istringstream numbers(text);
    numbers.imbue(std::locale::classic());
    unsigned lamps, nV, nH, type, units;
    float lumens, multiplier, ignored;
    if (!(numbers >> lamps >> lumens >> multiplier >> nV >> nH >> type >> units) ||
        type != 1 || !nV || !nH || uint64_t(nV) * nH > 1000000 ||
        !std::isfinite(multiplier) || multiplier <= 0) return {};
    for (int i = 0; i < 6; ++i) if (!(numbers >> ignored)) return {};
    std::vector<float> vertical(nV), horizontal(nH), candela(size_t(nV) * nH);
    const auto read = [&](std::vector<float>& values, float maximum) {
        for (float& v : values)
            if (!(numbers >> v) || !std::isfinite(v) || v < 0 || v > maximum) return false;
        return true;
    };
    if (!read(vertical, 180) || !read(horizontal, 360) || horizontal.front() != 0 ||
        !std::is_sorted(vertical.begin(), vertical.end(), std::less<float>{}) ||
        !std::is_sorted(horizontal.begin(), horizontal.end(), std::less<float>{}) ||
        std::adjacent_find(vertical.begin(), vertical.end()) != vertical.end() ||
        std::adjacent_find(horizontal.begin(), horizontal.end()) != horizontal.end() ||
        !read(candela, std::numeric_limits<float>::max()))
        return {};
    const float peak = *std::max_element(candela.begin(), candela.end());
    if (peak <= 0) return {};

    auto result = std::make_shared<IesSamples>();
    const auto interval = [](const std::vector<float>& angles, float angle) {
        const size_t lower = std::clamp<size_t>(
            size_t(std::upper_bound(angles.begin(), angles.end(), angle) - angles.begin()), 1, angles.size()) - 1;
        return std::pair<size_t, size_t>{lower, std::min(lower + 1, angles.size() - 1)};
    };
    const auto blend = [](float angle, float lower, float upper) {
        return upper > lower ? std::clamp((angle - lower) / (upper - lower), 0.f, 1.f) : 0.f;
    };
    const auto mix = [](float a, float b, float t) { return a + (b - a) * t; };
    for (unsigned x = 0; x < iesAzimuths; ++x) {
        float azimuth = 360.f * x / iesAzimuths;
        if (horizontal.back() <= 180) azimuth = std::min(azimuth, 360.f - azimuth);
        if (horizontal.back() <= 90) azimuth = std::min(azimuth, 180.f - azimuth);
        const auto [h0, h1] = interval(horizontal, azimuth);
        const float h = blend(azimuth, horizontal[h0], horizontal[h1]);
        for (unsigned y = 0; y < iesElevations; ++y) {
            const float theta = 180.f * y / (iesElevations - 1);
            if (theta < vertical.front() || theta > vertical.back()) continue;
            const auto [v0, v1] = interval(vertical, theta);
            const float v = blend(theta, vertical[v0], vertical[v1]);
            const float a = mix(candela[h0 * nV + v0] / peak, candela[h0 * nV + v1] / peak, v);
            const float b = mix(candela[h1 * nV + v0] / peak, candela[h1 * nV + v1] / peak, v);
            (*result)[size_t(x) * iesElevations + y] = mix(a, b, h);
        }
    }
    return result;
}

inline constexpr const wchar_t* controllerMorphNames[] = {
    L"Intensity", L"Dimmer", L"Red", L"Green", L"Blue",
    L"Range", L"Width", L"Height", L"InnerAngle", L"OuterAngle", L"RimPower"
};
inline constexpr wchar_t controllerBoneName[] = L"Light";

inline bool WriteLightController(const std::filesystem::path& path, const std::array<float, 3>& position) {
    // PMX 2.0, UTF-16LE, one visible movable bone and one fully transparent triangle.
    std::vector<char> data;
    const auto number = [&](auto value) {
        const auto* bytes = reinterpret_cast<const char*>(&value);
        data.insert(data.end(), bytes, bytes + sizeof(value));
    };
    const auto byte = [&](uint8_t value) { number(value); };
    const auto string = [&](std::wstring_view value) {
        number(int32_t(value.size() * 2));
        for (wchar_t ch : value) number(uint16_t(ch));
    };
    const auto floats = [&](std::initializer_list<float> values) {
        for (float value : values) number(value);
    };
    data.insert(data.end(), {'P','M','X',' '});
    number(2.f);
    byte(8);
    for (const auto v : std::array<uint8_t, 8>{0, 0, 1, 1, 1, 1, 1, 1}) byte(v);
    string(path.stem().wstring()); string(L"DXR Light Controller");
    string(L"Light bone: position and rotation. Morphs: light parameters."); string(L"");
    number(int32_t(3));
    for (unsigned i = 0; i < 3; ++i) {
        floats({position[0] + (i == 1 ? .01f : 0.f), position[1] + (i == 2 ? .01f : 0.f), position[2],
                0, 0, 1, 0, 0});
        byte(0); byte(0); number(1.f);
    }
    number(int32_t(3)); byte(0); byte(1); byte(2);
    number(int32_t(0)); // textures
    number(int32_t(1));
    string(L"Controller"); string(L"Controller");
    floats({1,1,1,0, 0,0,0, 0, 0,0,0});
    byte(0); floats({0,0,0,0,0});
    byte(255); byte(255); byte(0); byte(1); byte(0);
    string(L""); number(int32_t(3));
    number(int32_t(1));
    string(controllerBoneName); string(controllerBoneName);
    floats({position[0], position[1], position[2]});
    byte(255); number(int32_t(0)); number(uint16_t(0x001e));
    floats({0,0,1});

    const auto morph = [&](const wchar_t* name, uint8_t panel) {
        string(name); string(name); byte(panel); byte(1);
        // A zero delta keeps these sliders keyframeable without deforming the model.
        number(int32_t(1)); byte(0); floats({0,0,0});
    };
    number(int32_t(std::size(controllerMorphNames) + 1));
    // MMS reserves native morph index zero in its slider edit path.
    morph(L"base", 0);
    for (const auto* name : controllerMorphNames) morph(name, 4);
    number(int32_t(2));
    string(L"Root"); string(L"Root"); byte(1);
    number(int32_t(1)); byte(0); byte(0);
    string(L"表情"); string(L"Expressions"); byte(1);
    number(int32_t(std::size(controllerMorphNames)));
    for (uint8_t i = 1; i <= std::size(controllerMorphNames); ++i) { byte(1); byte(i); }
    number(int32_t(0)); number(int32_t(0));
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    return bool(out.write(data.data(), std::streamsize(data.size())).flush());
}
