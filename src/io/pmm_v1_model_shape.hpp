#pragma once

#include "mikumikustudio/bone_layout.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include "../plugins/legacy_file_callbacks.hpp"
#include "../model/model_input_snapshot.hpp"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <fcntl.h>
#include <initializer_list>
#include <share.h>
#include <sys/stat.h>
#include <utility>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>

namespace mikumikustudio::pmm_v1 {
// Keep a physical model write-protected until its PMM block is loaded.
// A callback-backed descriptor belongs to the current operation only.
struct ModelFile {
    legacy_mmd_plugin::files::ModelInput input;
    int fd = -1;
    bool Close() noexcept {
        return fd < 0 || input.Close(std::exchange(fd, -1)) == 0;
    }
    ~ModelFile() { Close(); }
};

struct ModelShape {
    std::uint32_t bones = 0, morphs = 0, ik = 0;
    std::wstring path;
    std::unique_ptr<ModelFile> file;
    std::unique_ptr<project_model::InputSnapshot> snapshot;
};

// Disk reads stay a pair of bounds-checked pointer operations. Only a
// logical stream allocates a refill window or calls an input provider.
class MappedBytes {
    const unsigned char* at_;
    std::size_t left_;
public:
    MappedBytes(const unsigned char* data, std::size_t bytes) : at_(data), left_(bytes) {}
    void Skip(std::uint64_t n) {
        if (n > left_) throw std::runtime_error("Incomplete V1 model metadata");
        at_ += static_cast<std::size_t>(n);
        left_ -= static_cast<std::size_t>(n);
    }
    void Copy(void* output, std::size_t n) {
        const auto* start = at_;
        Skip(n);
        std::memcpy(output, start, n);
    }
};

// PMD callbacks can supply individual fields. Preserve the read sequence
// of LoadModelFile, batch only writes to the host-owned snapshot, and stop
// after the last declared joint even when the provider never reports EOF.
class PmdStream {
    ModelFile& file_;
    project_model::InputSnapshot& snapshot_;
    unsigned char buffer_[16384];
    unsigned used_ = 0;

    bool Field(unsigned size, void* value = nullptr, bool optional = false) {
        if (size > sizeof buffer_ - used_) Flush();
        const auto read = file_.input.Read(file_.fd, buffer_ + used_, size);
        if (optional && read == 0) return false;
        if (read != static_cast<int>(size)) throw std::runtime_error("Incomplete V1 PMD field");
        if (value) std::memcpy(value, buffer_ + used_, size);
        used_ += size;
        return true;
    }
    template<class T> T Read() {
        T result;
        Field(sizeof result, &result);
        return result;
    }
    void Records(std::uint32_t count, std::initializer_list<unsigned> fields) {
        for (; count; --count)
            for (auto size : fields) Field(size);
    }
    void Flush() {
        if (used_ && !snapshot_.Append(buffer_, used_)) throw std::runtime_error("Cannot save V1 PMD input");
        used_ = 0;
    }
public:
    PmdStream(ModelFile& file, project_model::InputSnapshot& snapshot) : file_(file), snapshot_(snapshot) {}
    void Capture(ModelShape& shape) {
        Records(1, {4, 20, 256});
        Records(Read<std::uint32_t>(), {38}); // vertices
        Records(Read<std::uint32_t>(), {2});  // indices
        Records(Read<std::uint32_t>(), {16, 4, 12, 12, 1, 1, 4, 20}); // materials
        shape.bones = Read<std::uint16_t>();
        Records(shape.bones, {20, 2, 2, 1, 2, 12});
        shape.ik = Read<std::uint16_t>();
        for (auto n = shape.ik; n; --n) {
            Records(1, {2, 2});
            const auto links = Read<unsigned char>();
            Records(1, {2, 4});
            Records(links, {2});
        }
        shape.morphs = Read<std::uint16_t>();
        for (auto n = shape.morphs; n; --n) {
            Field(20);
            const auto offsets = Read<std::int32_t>();
            if (offsets < 0) throw std::runtime_error("Invalid PMD morph length");
            Field(1);
            Records(offsets, {4, 12});
        }
        Records(Read<unsigned char>(), {2}); // facial frames
        const auto groups = Read<unsigned char>();
        Records(groups, {50});
        Records(Read<std::uint32_t>(), {2, 1}); // bone display frames
        unsigned char english = 0;
        if (Field(1, &english, true)) {
            if (english) {
                Records(1, {20, 256});
                Records(shape.bones, {20});
                if (shape.morphs) Records(shape.morphs - 1, {20});
                Records(groups, {50});
            }
            Records(10, {100}); // toon names
            std::uint32_t count = 0;
            if (Field(4, &count, true)) {
                Records(count, {20, 2, 1, 2, 1, 12, 12, 12, 4, 4, 4, 4, 4, 1});
                if (Field(4, &count, true))
                    Records(count, {20, 4, 4, 12, 12, 12, 12, 12, 12, 24});
            }
        }
        Flush();
    }
};

class PmxStream {
    ModelFile& file_;
    project_model::InputSnapshot& snapshot_;
    std::uint64_t remaining_;
    unsigned char buffer_[64 * 1024];
    std::size_t at_ = 0, end_ = 0;
    bool Refill() {
        if (!remaining_) return false;
        const auto request = static_cast<unsigned>((std::min<std::uint64_t>)(remaining_, sizeof buffer_));
        const int read = file_.input.Read(file_.fd, buffer_, request);
        if (read <= 0 || !snapshot_.Append(buffer_, static_cast<unsigned>(read)))
            throw std::runtime_error("Incomplete V1 model stream");
        at_ = 0;
        end_ = read;
        remaining_ -= end_;
        return true;
    }
public:
    PmxStream(ModelFile& file, project_model::InputSnapshot& snapshot, std::uint64_t remaining)
        : file_(file), snapshot_(snapshot), remaining_(remaining) {}
    // A refill has already saved even the bytes beyond the last shape field.
    void Finish() { while (Refill()) {} }
    void Skip(std::uint64_t n) { Copy(nullptr, n); }
    void Copy(void* output, std::uint64_t size) {
        auto* dest = static_cast<unsigned char*>(output);
        while (size) {
            if (at_ == end_ && !Refill()) throw std::runtime_error("Incomplete V1 model stream");
            const auto n = static_cast<std::size_t>((std::min<std::uint64_t>)(end_ - at_, size));
            if (dest) {
                std::memcpy(dest, buffer_ + at_, n);
                dest += n;
            }
            at_ += n;
            size -= n;
        }
    }
};

template<class Source>
class ModelBytes : public Source {
public:
    using Source::Source;
    template<class T> T Read() {
        T result;
        this->Copy(&result, sizeof result);
        return result;
    }
    std::uint32_t Count() {
        const auto count = Read<std::int32_t>();
        if (count < 0) throw std::runtime_error("Invalid PMX array length");
        return static_cast<std::uint32_t>(count);
    }
    void Text(bool utf8) {
        const auto bytes = Count();
        if (!utf8 && bytes % 2) throw std::runtime_error("Invalid PMX UTF-16 length");
        this->Skip(bytes);
    }
};

template<class Source>
inline void PmdShape(ModelBytes<Source>& wire, ModelShape& shape) {
    wire.Skip(38ull * wire.template Read<std::uint32_t>());
    wire.Skip(2ull * wire.template Read<std::uint32_t>());
    wire.Skip(70ull * wire.template Read<std::uint32_t>());
    shape.bones = wire.template Read<std::uint16_t>();
    wire.Skip(39ull * shape.bones);
    shape.ik = wire.template Read<std::uint16_t>();
    for (std::uint32_t i = 0; i < shape.ik; ++i) {
        wire.Skip(4);
        const auto links = wire.template Read<unsigned char>();
        wire.Skip(6 + 2 * links);
    }
    shape.morphs = wire.template Read<std::uint16_t>();
}

template<class Source>
inline void PmxShape(ModelBytes<Source>& wire, ModelShape& shape) {
    wire.Skip(1); // fourth magic byte follows "PMX"
    const auto version = wire.template Read<float>();
    const auto length = wire.template Read<unsigned char>();
    if ((version != 2.f && (MMD_ORIGINAL_PROFILE || version != 2.1f)) || length < 8)
        throw std::runtime_error("Unsupported PMX model metadata");
    const auto format = wire.template Read<std::array<unsigned char, 8>>();
    wire.Skip(length - format.size());
    if (format[0] > (MMD_ORIGINAL_PROFILE ? 0 : 1) || (!MMD_ORIGINAL_PROFILE && format[1] > 4))
        throw std::runtime_error("Unsupported PMX encoding or UV count");
    const bool utf8 = format[0] == 1;
    for (unsigned i = 2; i < 8; ++i)
        if (format[i] != 1 && format[i] != 2 && format[i] != 4)
            throw std::runtime_error("Invalid PMX index width");
    const auto vertex = format[2], texture = format[3], bone = format[5];
    for (unsigned i = 0; i < 4; ++i) wire.Text(utf8);
    // The four-byte edge scale follows every weight payload.
    const unsigned prefix = 32u + 16u * format[1];
    for (auto n = wire.Count(); n; --n) {
        wire.Skip(prefix);
        switch (wire.template Read<unsigned char>()) {
        case 0: wire.Skip(bone + 4); break;
        case 1: wire.Skip(2 * bone + 8); break;
        case 2: case 4: wire.Skip(4 * bone + 20); break;
        case 3: wire.Skip(2 * bone + 44); break;
        default: throw std::runtime_error("Invalid PMX vertex weight");
        }
    }
    wire.Skip(std::uint64_t(vertex) * wire.Count());
    for (auto n = wire.Count(); n; --n) wire.Text(utf8);
    for (auto n = wire.Count(); n; --n) {
        wire.Text(utf8); wire.Text(utf8);
        wire.Skip(65 + 2 * texture + 1);
        const bool sharedToon = wire.template Read<unsigned char>() != 0;
        wire.Skip(sharedToon ? 1 : texture);
        wire.Text(utf8);
        wire.Skip(4);
    }
    shape.bones = wire.Count();
    for (std::uint32_t i = 0; i < shape.bones; ++i) {
        wire.Text(utf8); wire.Text(utf8);
        wire.Skip(12 + bone + 4);
        const auto flags = wire.template Read<std::uint16_t>();
        wire.Skip(flags & mdl::kBoneFlagTailIsBone ? bone : 12);
        if (flags & mdl::kBoneFlagInheritMask) wire.Skip(bone + 4);
        if (flags & mdl::kBoneFlagFixedAxis) wire.Skip(12);
        if (flags & mdl::kBoneFlagLocalAxes) wire.Skip(24);
        if (flags & mdl::kBoneFlagExternalParent) wire.Skip(4);
        if (flags & mdl::kBoneFlagIk) {
            ++shape.ik;
            wire.Skip(bone + 8);
            for (auto links = wire.Count(); links; --links) {
                wire.Skip(bone);
                if (wire.template Read<unsigned char>() == 1) wire.Skip(24);
            }
        }
    }
    shape.morphs = wire.Count();
}

inline bool ReadStreamShape(ModelFile& file, ModelShape& shape, bool& badSignature) {
    char signature[3];
    if (file.input.Read(file.fd, signature, sizeof signature) != sizeof signature) return false;
    const bool pmd = !std::memcmp(signature, "Pmd", 3);
    if (!pmd && std::memcmp(signature, "PMX", 3)) {
        badSignature = true;
        return false;
    }
    auto snapshot = std::make_unique<project_model::InputSnapshot>();
    if (!snapshot->Create() || !snapshot->Append(signature, sizeof signature)) return false;
    if (pmd) {
        PmdStream(file, *snapshot).Capture(shape);
    } else {
        // The PMX loader starts its sequential reader here and checks every
        // text extent against the remaining length of this descriptor.
        const auto position = _telli64(file.fd);
        const auto length = _filelengthi64(file.fd);
        if (position < 0 || length <= position) return false;
        ModelBytes<PmxStream> wire(file, *snapshot, static_cast<std::uint64_t>(length - position));
        PmxShape(wire, shape);
        wire.Finish();
    }
    if (!file.Close() || !snapshot->Rewind()) return false;
    shape.snapshot = std::move(snapshot);
    return true;
}

inline bool ReadShape(const std::wstring& path, ModelShape& output, bool& badSignature) {
    badSignature = false;
    if (path.empty() || path.size() >= kPathFieldCapacity) return false;
    ModelShape shape;
    auto file = std::make_unique<ModelFile>();
    auto& input = file->input;
    if (input.Open(&file->fd, path.c_str(), _O_BINARY, input.Routed() ? _SH_DENYNO : _SH_DENYWR, _S_IREAD))
        return false;
    try {
        if (!input.Routed()) {
            const auto raw = reinterpret_cast<HANDLE>(_get_osfhandle(file->fd));
            LARGE_INTEGER size{};
            if (!GetFileSizeEx(raw, &size)) return false;
            if (size.QuadPart < 3) { badSignature = true; return false; }
            std::unique_ptr<void, decltype(&CloseHandle)> mapping(
                CreateFileMappingW(raw, nullptr, PAGE_READONLY, 0, 0, nullptr), CloseHandle);
            if (!mapping) return false;
            std::unique_ptr<const void, decltype(&UnmapViewOfFile)> image(
                MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0), UnmapViewOfFile);
            if (!image) return false;
            const auto* signature = static_cast<const unsigned char*>(image.get());
            ModelBytes<MappedBytes> wire(signature + 3, static_cast<std::size_t>(size.QuadPart) - 3);
            if (!std::memcmp(signature, "Pmd", 3)) {
                wire.Skip(4 + 20 + 256);
                PmdShape(wire, shape);
            } else if (!std::memcmp(signature, "PMX", 3)) {
                PmxShape(wire, shape);
            } else {
                image.reset();
                mapping.reset();
                if (!input.ReopenNative(file->fd, path.c_str())) { badSignature = true; return false; }
            }
        }
        if (input.Routed()) {
            if (!ReadStreamShape(*file, shape, badSignature)) return false;
        } else {
            shape.file = std::move(file);
        }
    } catch (const std::runtime_error&) { return false; }
    shape.path = path;
    output = std::move(shape);
    return true;
}
}
