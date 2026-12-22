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
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include "environment.hpp"
#include "scene_lights.hpp"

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
constexpr uint32_t projectSchema = 10;

enum MaterialMode : uint32_t { Original, Pbr, Subsurface };
enum MaterialStyle : uint32_t { UseToon = 1, UseSphere = 2 };
enum PreviewDenoiser : uint32_t { SpatialDenoiser, RrQuality };

struct MaterialSettings {
    uint32_t mode = Original;
    float roughness = .5f, metallic = 0.f, ior = 1.45f;
    float red = 1.f, green = 1.f, blue = 1.f;
    float emission = 0.f, opacity = 1.f;
    float scattering = .5f, radius = .25f;
    COLORREF scatteringColor = RGB(255, 255, 255);
    uint32_t styles = 0;
    float shadowStrength = 1.f, indirectStrength = 1.f;

    bool HasLightingOverride() const { return shadowStrength != 1.f || indirectStrength != 1.f; }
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
    {L"roughness", L"粗糙度", &MaterialSettings::roughness, .06f, 1},
    {L"metallic", L"金属度", &MaterialSettings::metallic, 0, 1},
    {L"ior", L"折射率（IOR）", &MaterialSettings::ior, 1, 3},
    {L"red", L"颜色倍率 R", &MaterialSettings::red, 0, 2},
    {L"green", L"颜色倍率 G", &MaterialSettings::green, 0, 2},
    {L"blue", L"颜色倍率 B", &MaterialSettings::blue, 0, 2},
    {L"emission", L"自发光强度", &MaterialSettings::emission, 0, 20},
    {L"opacity", L"不透明度倍率", &MaterialSettings::opacity, 0, 1},
    {L"scattering", L"SSS 散射权重", &MaterialSettings::scattering, 0, 1},
    {L"radius", L"SSS 散射距离（模型单位）", &MaterialSettings::radius, .005f, maxScatteringRadius, 100},
};

inline constexpr SettingField<MaterialSettings, float> takeoverFields[] = {
    {L"shadowStrength", L"阴影接管强度", &MaterialSettings::shadowStrength, 0, 1},
    {L"indirectStrength", L"间接光强度", &MaterialSettings::indirectStrength, 0, 4},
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

using ModelFilterKey = std::pair<std::wstring, uint32_t>;
struct ModelFilterKeyLess {
    bool operator()(const ModelFilterKey& a, const ModelFilterKey& b) const {
        const int order = CompareStringOrdinal(a.first.data(), int(a.first.size()),
                                               b.first.data(), int(b.first.size()), TRUE);
        if (order != CSTR_EQUAL) return order == CSTR_LESS_THAN;
        return a.second < b.second;
    }
};

struct LayerSettings {
    uint32_t blendMode = 1; // MMS_DX12_LAYER_BLEND_NORMAL
    float opacity = 1.0f;
    int32_t order = 0;
    bool autoComposite = true;
    bool transparentBackground = true;
    bool publishDirectAov = false;
    bool lightingTakeover = false;
    bool sceneDirect = false;
    bool showEnvironmentBackground = false;
    std::vector<ModelFilterKey> excludedModels;

    bool IsDefault() const {
        return blendMode == 1 && opacity == 1.0f && order == 0 &&
               autoComposite && transparentBackground && !publishDirectAov &&
               !lightingTakeover && !sceneDirect && !showEnvironmentBackground && excludedModels.empty();
    }

    bool IsModelExcluded(std::wstring_view path, uint32_t slot) const {
        for (const auto& entry : excludedModels) {
            if (entry.second == slot &&
                CompareStringOrdinal(entry.first.data(), int(entry.first.size()),
                                     path.data(), int(path.size()), TRUE) == CSTR_EQUAL)
                return true;
        }
        return false;
    }
};

struct EnvironmentMap {
    std::wstring path;
    // Draft, preview and committed settings share immutable pixels. Only the path is saved.
    std::shared_ptr<const EnvironmentImage> image;

    void Load() {
        auto decoded = LoadEnvironment(path);
        if (decoded.pixels.empty()) throw std::runtime_error("Environment image unavailable");
        image = std::make_shared<const EnvironmentImage>(std::move(decoded));
    }
};

struct ProjectSettings {
    Settings render;
    uint32_t accumulationFrames = defaultAccumulationFrames;
    uint32_t previewDenoiser = SpatialDenoiser;
    MaterialOverrides materials;
    std::vector<SceneLight> lights;
    LayerSettings layer;
    EnvironmentMap environment;
};

inline uint32_t ProjectSchemaFor(const ProjectSettings& project) {
    if (project.layer.showEnvironmentBackground) return 10;
    if (!project.environment.path.empty()) return 9;
    if (project.layer.sceneDirect) return 8;
    if (project.layer.lightingTakeover || std::any_of(project.materials.begin(), project.materials.end(),
            [](const auto& item) { return item.second.HasLightingOverride(); })) return 7;
    if (!project.layer.IsDefault()) return 6;
    if (project.previewDenoiser != SpatialDenoiser) return 5;
    return 4;
}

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
    const uint32_t targetSchema = ProjectSchemaFor(project);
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
        write(material.scatteringColor);
        write(material.styles);
        if (targetSchema >= 7)
            for (const auto& field : takeoverFields) write(material.*field.field);
    }
    write(uint32_t(project.lights.size()));
    const auto writeString = [&](const std::wstring& text) {
        write(uint32_t(text.size()));
        for (wchar_t unit : text) write(uint16_t(unit));
    };
    for (const auto& light : project.lights) {
        write(uint32_t(light.type));
        write(uint32_t(light.enabled));
        for (float v : light.position) write(v);
        for (float v : light.rotation) write(v);
        for (float v : light.color) write(v);
        for (float v : {light.intensity, light.range, light.width, light.height,
                        light.innerAngle, light.outerAngle, light.rimPower}) write(v);
        writeString(light.controller);
        writeString(light.iesName);
        write(uint32_t(bool(light.ies)));
        if (light.ies) for (float v : *light.ies) write(v);
    }
    if (targetSchema >= 5) write(project.previewDenoiser);
    if (targetSchema >= 6) {
        write(project.layer.blendMode);
        write(project.layer.opacity);
        write(project.layer.order);
        const uint32_t flags = (project.layer.autoComposite ? 1u : 0u) |
                               (project.layer.transparentBackground ? 2u : 0u) |
                               (project.layer.publishDirectAov ? 4u : 0u) |
                               (project.layer.lightingTakeover ? 8u : 0u) |
                               (project.layer.sceneDirect ? 16u : 0u) |
                               (project.layer.showEnvironmentBackground ? 32u : 0u);
        write(flags);
        write(uint32_t(project.layer.excludedModels.size()));
        for (const auto& [path, slot] : project.layer.excludedModels) {
            writeString(path);
            write(slot);
        }
    }
    if (targetSchema >= 9) writeString(project.environment.path);
    return output;
}

inline bool DecodeProject(MmsBytes bytes, ProjectSettings& project, uint32_t schema = projectSchema) {
    if (!bytes.data) return false;
    project.environment = {};
    project.layer.showEnvironmentBackground = false;
    if (schema < 6) project.layer.sceneDirect = false;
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
        if (schema >= 3 && (!read(material.scatteringColor) || material.scatteringColor > 0x00ffffffu)) return false;
        if (schema >= 4 && (!read(material.styles) || (material.styles & ~(UseToon | UseSphere)))) return false;
        if (schema >= 7) {
            for (const auto& field : takeoverFields) {
                auto& value = material.*field.field;
                if (!read(value) || !field.Valid(value)) return false;
            }
        }
        if (!project.materials.emplace(MaterialKey{std::move(path), slot, index}, material).second) return false;
    }
    if (schema == 1) return remaining == 0;
    if (!read(count) || count > remaining / (sizeof(uint32_t) * 5 + sizeof(float) * 16)) return false;
    const auto readString = [&](std::wstring& text) {
        uint32_t length;
        if (!read(length) || length > 32767 || remaining < size_t(length) * 2) return false;
        text.resize(length);
        for (auto& unit : text) {
            uint16_t value;
            if (!read(value) || !value) return false;
            unit = wchar_t(value);
        }
        return true;
    };
    const auto bounded = [&](float& value, float min, float max) {
        return read(value) && std::isfinite(value) && value >= min && value <= max;
    };
    project.lights.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        SceneLight light;
        uint32_t type, enabled, hasIes;
        if (!read(type) || type >= std::size(sceneLightNames) || !read(enabled) || enabled > 1) return false;
        light.type = SceneLightType(type);
        light.enabled = enabled != 0;
        for (float& v : light.position) if (!bounded(v, -100000, 100000)) return false;
        for (float& v : light.rotation) if (!bounded(v, -360, 360)) return false;
        for (float& v : light.color) if (!bounded(v, 0, 1)) return false;
        if (!bounded(light.intensity, 0, 100000) || !bounded(light.range, 0, 100000) ||
            !bounded(light.width, .001f, 10000) || !bounded(light.height, .001f, 10000) ||
            !bounded(light.innerAngle, 0, 179) || !bounded(light.outerAngle, .1f, 179) ||
            !bounded(light.rimPower, .1f, 16) || !readString(light.controller) ||
            !readString(light.iesName) || !read(hasIes) || hasIes > 1) return false;
        if (hasIes) {
            if (remaining < sizeof(IesSamples)) return false;
            auto profile = std::make_shared<IesSamples>();
            for (float& v : *profile) if (!bounded(v, 0, 1)) return false;
            light.ies = std::move(profile);
        }
        project.lights.push_back(std::move(light));
    }
    if (schema >= 5 && (!read(project.previewDenoiser) || project.previewDenoiser > RrQuality)) return false;
    uint32_t flags = 0;
    if (schema >= 6) {
        uint32_t excludedCount = 0;
        const uint32_t allowedFlags = schema >= 10 ? 127u : schema >= 8 ? 31u : schema >= 7 ? 15u : 7u;
        if (!read(project.layer.blendMode) || project.layer.blendMode > 5u ||
            !bounded(project.layer.opacity, 0.f, 1.f) ||
            !read(project.layer.order) || project.layer.order < -100 || project.layer.order > 100 ||
            !read(flags) || (flags & ~allowedFlags) ||
            !read(excludedCount) || excludedCount > maxMaterials) return false;
        project.layer.autoComposite = (flags & 1u) != 0;
        project.layer.transparentBackground = (flags & 2u) != 0;
        project.layer.publishDirectAov = (flags & 4u) != 0;
        project.layer.lightingTakeover = (flags & 8u) != 0;
        project.layer.sceneDirect = (flags & 16u) != 0;
        project.layer.showEnvironmentBackground = (flags & 32u) != 0;
        project.layer.excludedModels.clear();
        project.layer.excludedModels.reserve(excludedCount);
        for (uint32_t i = 0; i < excludedCount; ++i) {
            std::wstring path;
            uint32_t slot = 0;
            if (!readString(path) || path.empty() || !read(slot)) return false;
            project.layer.excludedModels.emplace_back(std::move(path), slot);
        }
    }
    // Older v10 projects could omit the panorama solely because the retired Toon flag was set.
    if (schema >= 9 && (!readString(project.environment.path) ||
        (project.environment.path.empty() && !project.layer.showEnvironmentBackground && !(flags & 64u)))) return false;
    return remaining == 0;
}
