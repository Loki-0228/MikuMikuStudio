#pragma once

#include <mms/storage.h>

#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

struct Lighting {
    float skyMultiplier = 0.3f;
    float skyIntensity = 1.f;
    float hdrLighting = 1.f;
    float hdrBackground = 1.f;
    float hdrRotation = 0.f;
    float hdrOffsetY = 0.f;
    float sunIntensity = 1.f;
    float exposure = 1.f;
};

struct Settings {
    Lighting lighting;
    uint32_t samplesPerPixel = 4;
    uint32_t maxBounces = 3;
    uint32_t denoisePasses = 2;
    uint32_t reserved = 0;
};

constexpr uint32_t defaultAccumulationFrames = 16;
constexpr uint32_t maxAccumulationFrames = 32;
constexpr uint32_t maxAccumulatedSamples = 128;
constexpr float maxScatteringRadius = 8.f;
constexpr uint32_t maxMaterials = 10000;
constexpr uint32_t projectSchema = 1;

enum MaterialMode : uint32_t { Original, Pbr, Subsurface };

struct MaterialSettings {
    uint32_t mode = Original;
    float roughness = .5f, metallic = 0.f, ior = 1.45f;
    float red = 1.f, green = 1.f, blue = 1.f;
    float emission = 0.f, opacity = 1.f;
    float scattering = .5f, radius = .25f;
};

template<class T, class Value> struct SettingField {
    const wchar_t* key;
    const wchar_t* label;
    Value T::*field;
    Value min, max, legacyMax = 0;

    bool Valid(Value value) const { return std::isfinite(value) && value >= min && value <= max; }
    bool ValidSaved(Value value) const {
        return std::isfinite(value) && value >= min && value <= std::max(max, legacyMax);
    }
};

inline constexpr SettingField<Lighting, float> lightFields[] = {
    {L"SkyMultiplier", L"天空补光", &Lighting::skyMultiplier, 0, 100},
    {L"SkyIntensity", L"天空背景", &Lighting::skyIntensity, 0, 100},
    {L"HdrLighting", L"HDR 补光", &Lighting::hdrLighting, 0, 100},
    {L"HdrBackground", L"HDR 背景", &Lighting::hdrBackground, 0, 100},
    {L"HdrRotation", L"HDR 水平旋转（圈）", &Lighting::hdrRotation, -1, 1},
    {L"HdrOffsetY", L"HDR 纵向偏移", &Lighting::hdrOffsetY, -1, 1},
    {L"SunIntensity", L"主光强度", &Lighting::sunIntensity, 0, 100},
    {L"Exposure", L"曝光倍率", &Lighting::exposure, .001f, 100},
};

inline constexpr SettingField<Settings, uint32_t> qualityFields[] = {
    {L"SamplesPerPixel", L"每帧每像素采样", &Settings::samplesPerPixel, 1, 8, 16},
    {L"MaxBounces", L"最大反弹次数", &Settings::maxBounces, 1, 4, 8},
    {L"DenoisePasses", L"降噪遍数", &Settings::denoisePasses, 0, 2, 3},
};

inline constexpr SettingField<MaterialSettings, float> materialFields[] = {
    {nullptr, L"粗糙度", &MaterialSettings::roughness, .06f, 1},
    {nullptr, L"金属度", &MaterialSettings::metallic, 0, 1},
    {nullptr, L"折射率（IOR）", &MaterialSettings::ior, 1, 3},
    {nullptr, L"颜色倍率 R", &MaterialSettings::red, 0, 2},
    {nullptr, L"颜色倍率 G", &MaterialSettings::green, 0, 2},
    {nullptr, L"颜色倍率 B", &MaterialSettings::blue, 0, 2},
    {nullptr, L"自发光强度", &MaterialSettings::emission, 0, 20},
    {nullptr, L"不透明度倍率", &MaterialSettings::opacity, 0, 1},
    {nullptr, L"SSS 散射权重", &MaterialSettings::scattering, 0, 1},
    {nullptr, L"SSS 散射距离（模型单位）", &MaterialSettings::radius, .005f, maxScatteringRadius, 100},
};

inline uint32_t AccumulationLimit(uint32_t samplesPerPixel) {
    return std::min(maxAccumulationFrames, maxAccumulatedSamples / std::max(samplesPerPixel, 1u));
}

inline void LimitQuality(Settings& settings, uint32_t& accumulationFrames) {
    for (const auto& field : qualityFields) {
        auto& value = settings.*field.field;
        value = std::clamp(value, field.min, field.max);
    }
    accumulationFrames = std::clamp(accumulationFrames, 1u, AccumulationLimit(settings.samplesPerPixel));
}

using MaterialKey = std::tuple<std::wstring, uint32_t, uint32_t>;
using MaterialKeyView = std::tuple<std::wstring_view, uint32_t, uint32_t>;
struct MaterialKeyLess {
    using is_transparent = void;
    bool operator()(MaterialKeyView a, MaterialKeyView b) const {
        auto [pathA, slotA, materialA] = a;
        auto [pathB, slotB, materialB] = b;
        const int order = CompareStringOrdinal(pathA.data(), int(pathA.size()), pathB.data(), int(pathB.size()), TRUE);
        if (order != CSTR_EQUAL) return order == CSTR_LESS_THAN;
        return std::tie(slotA, materialA) < std::tie(slotB, materialB);
    }
};
using MaterialOverrides = std::map<MaterialKey, MaterialSettings, MaterialKeyLess>;

struct ProjectSettings {
    Settings render;
    uint32_t accumulationFrames = defaultAccumulationFrames;
    MaterialOverrides materials;
};

inline ProjectSettings LoadDefaults(const std::filesystem::path& file) {
    ProjectSettings project;
    for (const auto& field : lightFields) {
        wchar_t text[64]{};
        if (!GetPrivateProfileStringW(L"Lighting", field.key, L"", text, ARRAYSIZE(text), file.c_str())) continue;
        wchar_t* end;
        const float value = std::wcstof(text, &end);
        if (end != text && !*end && field.Valid(value)) project.render.lighting.*field.field = value;
    }
    for (const auto& field : qualityFields) {
        const uint32_t value = GetPrivateProfileIntW(L"Quality", field.key, project.render.*field.field, file.c_str());
        if (field.ValidSaved(value)) project.render.*field.field = value;
    }
    const uint32_t limit = GetPrivateProfileIntW(L"Quality", L"AccumulationFrames", defaultAccumulationFrames, file.c_str());
    if (limit >= 1 && limit <= 64) project.accumulationFrames = limit;
    LimitQuality(project.render, project.accumulationFrames);
    return project;
}

inline std::vector<uint8_t> EncodeProject(const ProjectSettings& project) {
    std::vector<uint8_t> output;
    const auto write = [&](auto value) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
        output.insert(output.end(), bytes, bytes + sizeof(value));
    };
    for (const auto& field : lightFields) write(project.render.lighting.*field.field);
    for (const auto& field : qualityFields) write(project.render.*field.field);
    write(project.accumulationFrames);
    write(uint32_t(project.materials.size()));
    for (const auto& [key, material] : project.materials) {
        const auto& [path, slot, index] = key;
        write(uint32_t(path.size()));
        for (const wchar_t unit : path) write(uint16_t(unit));
        write(slot);
        write(index);
        write(material.mode);
        for (const auto& field : materialFields) write(material.*field.field);
    }
    return output;
}

inline bool DecodeProject(MmsBytes bytes, ProjectSettings& project) {
    if (!bytes.data) return false;
    const auto* next = static_cast<const uint8_t*>(bytes.data);
    auto remaining = bytes.bytes;
    const auto read = [&](auto& value) {
        if (remaining < sizeof(value)) return false;
        std::memcpy(&value, next, sizeof(value));
        next += sizeof(value);
        remaining -= sizeof(value);
        return true;
    };
    for (const auto& field : lightFields) {
        auto& value = project.render.lighting.*field.field;
        if (!read(value) || !field.Valid(value)) return false;
    }
    for (const auto& field : qualityFields) {
        auto& value = project.render.*field.field;
        if (!read(value) || !field.ValidSaved(value)) return false;
    }
    uint32_t count;
    if (!read(project.accumulationFrames) || project.accumulationFrames < 1 || project.accumulationFrames > 64 ||
        !read(count) || count > maxMaterials) return false;
    LimitQuality(project.render, project.accumulationFrames);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t length, slot, index;
        if (!read(length) || !length || length > 255 || remaining < length * 2) return false;
        std::wstring path(length, L'\0');
        for (auto& unit : path) {
            uint16_t value;
            if (!read(value) || !value) return false;
            unit = wchar_t(value);
        }
        MaterialSettings material;
        if (!read(slot) || !read(index) || !read(material.mode) || material.mode > Subsurface) return false;
        for (const auto& field : materialFields) {
            auto& value = material.*field.field;
            if (!read(value) || !field.ValidSaved(value)) return false;
            value = std::min(value, field.max);
        }
        if (!project.materials.emplace(MaterialKey{std::move(path), slot, index}, material).second) return false;
    }
    return remaining == 0;
}
