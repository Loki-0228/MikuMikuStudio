#pragma once

#include "mikumikustudio/bone_layout.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

namespace mikumikustudio::pmm_v1 {
// V1 omits these three array lengths. Pin the model used to determine them
// until the real loader has consumed the corresponding PMM model block.
struct ModelShape {
    std::uint32_t bones = 0, morphs = 0, ik = 0;
    std::wstring path;
    std::shared_ptr<void> file;
};

class ModelBytes {
    const unsigned char* at_;
    std::size_t left_;
public:
    ModelBytes(const void* data, std::size_t bytes)
        : at_(static_cast<const unsigned char*>(data)), left_(bytes) {}
    const unsigned char* Take(std::uint64_t n) {
        if (n > left_) throw std::runtime_error("Incomplete V1 model metadata");
        const auto* result = at_;
        at_ += n;
        left_ -= static_cast<std::size_t>(n);
        return result;
    }
    template<class T> T Read() {
        T result;
        std::memcpy(&result, Take(sizeof result), sizeof result);
        return result;
    }
    std::uint32_t Count() {
        const auto count = Read<std::int32_t>();
        if (count < 0) throw std::runtime_error("Invalid PMX array length");
        return static_cast<std::uint32_t>(count);
    }
    void Text() { Take(Count()); }
};

inline void PmdShape(ModelBytes& wire, ModelShape& shape) {
    wire.Take(4 + 20 + 256); // version, name and comment
    wire.Take(38ull * wire.Read<std::uint32_t>());
    wire.Take(2ull * wire.Read<std::uint32_t>());
    wire.Take(70ull * wire.Read<std::uint32_t>());
    shape.bones = wire.Read<std::uint16_t>();
    wire.Take(39ull * shape.bones);
    shape.ik = wire.Read<std::uint16_t>();
    for (std::uint32_t i = 0; i < shape.ik; ++i) {
        wire.Take(4);
        const auto links = wire.Read<unsigned char>();
        wire.Take(6 + 2 * links);
    }
    shape.morphs = wire.Read<std::uint16_t>();
}

inline void PmxShape(ModelBytes& wire, ModelShape& shape) {
    wire.Take(1); // fourth magic byte follows "PMX"
    const auto version = wire.Read<float>();
    const auto length = wire.Read<unsigned char>();
    if ((version != 2.f && (MMD_ORIGINAL_PROFILE || version != 2.1f)) || length < 8)
        throw std::runtime_error("Unsupported PMX model metadata");
    const auto* format = wire.Take(length);
    for (unsigned i = 2; i < 8; ++i)
        if (format[i] != 1 && format[i] != 2 && format[i] != 4)
            throw std::runtime_error("Invalid PMX index width");
    const auto vertex = format[2], texture = format[3], bone = format[5];
    for (unsigned i = 0; i < 4; ++i) wire.Text();
    for (auto n = wire.Count(); n; --n) {
        wire.Take(32u + 16u * format[1]);
        switch (wire.Read<unsigned char>()) {
        case 0: wire.Take(bone); break;
        case 1: wire.Take(2 * bone + 4); break;
        case 2: case 4: wire.Take(4 * bone + 16); break;
        case 3: wire.Take(2 * bone + 40); break;
        default: throw std::runtime_error("Invalid PMX vertex weight");
        }
        wire.Take(4);
    }
    wire.Take(std::uint64_t(vertex) * wire.Count());
    for (auto n = wire.Count(); n; --n) wire.Text();
    for (auto n = wire.Count(); n; --n) {
        wire.Text(); wire.Text();
        wire.Take(65 + 2 * texture + 1);
        const bool sharedToon = wire.Read<unsigned char>() != 0;
        wire.Take(sharedToon ? 1 : texture);
        wire.Text();
        wire.Take(4);
    }
    shape.bones = wire.Count();
    for (std::uint32_t i = 0; i < shape.bones; ++i) {
        wire.Text(); wire.Text();
        wire.Take(12 + bone + 4);
        const auto flags = wire.Read<std::uint16_t>();
        wire.Take(flags & mdl::kBoneFlagTailIsBone ? bone : 12);
        if (flags & mdl::kBoneFlagInheritMask) wire.Take(bone + 4);
        if (flags & mdl::kBoneFlagFixedAxis) wire.Take(12);
        if (flags & mdl::kBoneFlagLocalAxes) wire.Take(24);
        if (flags & mdl::kBoneFlagExternalParent) wire.Take(4);
        if (flags & mdl::kBoneFlagIk) {
            ++shape.ik;
            wire.Take(bone + 8);
            for (auto links = wire.Count(); links; --links) {
                wire.Take(bone);
                if (wire.Read<unsigned char>() == 1) wire.Take(24);
            }
        }
    }
    shape.morphs = wire.Count();
}

inline bool ReadShape(const std::wstring& path, ModelShape& output, bool& badSignature) {
    badSignature = false;
    std::wstring modelTemplate;
    const auto effect = legacy_mmd_plugin::ResolveEffekseerModel(path.c_str(), modelTemplate);
    if (effect < 0 || path.empty() || path.size() >= kPathFieldCapacity) return false;
    const auto raw = CreateFileW(effect ? modelTemplate.c_str() : path.c_str(), GENERIC_READ,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw == INVALID_HANDLE_VALUE) return false;
    ModelShape shape;
    shape.file = std::shared_ptr<void>(raw, CloseHandle);
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(raw, &size) || size.QuadPart < 3) { badSignature = true; return false; }
    std::unique_ptr<void, decltype(&CloseHandle)> mapping(
        CreateFileMappingW(raw, nullptr, PAGE_READONLY, 0, 0, nullptr), CloseHandle);
    if (!mapping) return false;
    std::unique_ptr<const void, decltype(&UnmapViewOfFile)> image(
        MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0), UnmapViewOfFile);
    if (!image) return false;
    ModelBytes wire(image.get(), static_cast<std::size_t>(size.QuadPart));
    const auto* signature = wire.Take(3);
    try {
        if (std::memcmp(signature, "Pmd", 3) == 0) PmdShape(wire, shape);
        else if (std::memcmp(signature, "PMX", 3) == 0) PmxShape(wire, shape);
        else { badSignature = true; return false; }
    } catch (const std::runtime_error&) { return false; }
    shape.path = path;
    output = std::move(shape);
    return true;
}
}
