#include "mikumikustudio/core_scene.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "vmd_bytes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include "iconv_input.hpp"
#endif

namespace mikumikustudio::core {
namespace {

// CP932 is stateless and all its characters fit in the BMP. One conversion
// descriptor per motion keeps separate imports independent.
class Cp932 {
#if !defined(_WIN32)
    iconv_t converter_ = iconv_open("UTF-32LE", "CP932");
#endif
public:
    Cp932() = default;
    Cp932(const Cp932&) = delete;
    Cp932& operator=(const Cp932&) = delete;
    ~Cp932() {
#if !defined(_WIN32)
        if (converter_ != reinterpret_cast<iconv_t>(-1)) iconv_close(converter_);
#endif
    }

    bool Name(const std::uint8_t* field, std::size_t width, std::u32string& name,
              bool stopAtLf = false) {
        std::size_t size = 0;
        while (size < width && field[size] && !(stopAtLf && field[size] == '\n')) ++size;
        name.clear();
        if (!size) return true;
        const auto* bytes = reinterpret_cast<const char*>(field);
#if defined(_WIN32)
        wchar_t decoded[20];
        const int count = MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, bytes,
                                               static_cast<int>(size), decoded, 20);
        if (!count) return false;
        name.assign(decoded, decoded + count);
#else
        if (converter_ == reinterpret_cast<iconv_t>(-1)) return false;
        char32_t decoded[20];
        auto* output = reinterpret_cast<char*>(decoded);
        std::size_t remaining = sizeof(decoded);
        if (ConvertName(converter_, bytes, size, output, remaining) != 0 || size) return false;
        name.assign(decoded, (sizeof(decoded) - remaining) / sizeof(char32_t));
#endif
        return true;
    }
};

// ByteInput has checked every count and record extent. VMD records are
// little-endian and unaligned, including the frame after a 15-byte name.
template<class T>
T Value(const std::uint8_t* bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool Finite(const std::uint8_t* bytes, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        if (!std::isfinite(Value<float>(bytes + i * 4))) return false;
    return true;
}

bool ReadKey(const std::uint8_t* bytes, BoneKey& key) {
    if (!Finite(bytes + 19, 7)) return false;
    std::memcpy(key.translation.data(), bytes + 19, 3 * sizeof(float));
    std::memcpy(key.rotation.data(), bytes + 31, 4 * sizeof(float));
    key.physics = Value<std::uint16_t>(bytes + 49) != 3939;
    // X, Y, Z and rotation each own a 16-byte block. Match the editor's
    // channel order for bone_key_sampling::Ease, skipping redundant bytes.
    for (unsigned row = 0; row < 4; ++row) {
        for (unsigned channel = 0; channel < 4; ++channel) {
            const auto point = bytes[47 + channel * 16 + row * 4];
            if (point > 127) return false;
            key.interpolation[row * 4 + channel] = point;
        }
    }
    return true;
}

bool ReadKey(const std::uint8_t* bytes, MorphKey& key) {
    key.weight = Value<float>(bytes + 19);
    return std::isfinite(key.weight);
}

template<class Key>
void OrderTracks(std::vector<Motion::Track<Key>>& tracks) {
    for (auto& track : tracks) {
        auto& keys = track.keys;
        const auto before = [](const Key& a, const Key& b) { return a.frame < b.frame; };
        if (!std::is_sorted(keys.begin(), keys.end(), before))
            std::stable_sort(keys.begin(), keys.end(), before);
        // Registering the same frame again replaces the entire earlier key.
        std::size_t used = 0;
        for (const auto& key : keys) {
            if (used && keys[used - 1].frame == key.frame) --used;
            keys[used++] = key;
        }
        keys.resize(used);
    }
}

template<class Key>
bool ReadTracks(const vmd_read::ByteInput& input, std::size_t start, std::uint32_t count,
                std::size_t stride, Cp932& decoder, std::vector<Motion::Track<Key>>& tracks) {
    std::unordered_map<std::u32string, std::size_t> index;
    std::u32string name;
    for (std::uint32_t i = 0; i < count; ++i, start += stride) {
        const auto* bytes = input.Data(start);
        if (!decoder.Name(bytes, 15, name, true)) return false;
        Key key;
        key.frame = Value<std::uint32_t>(bytes + 15);
        if (!ReadKey(bytes, key)) return false;
        const auto entry = index.try_emplace(name, tracks.size());
        if (entry.second) tracks.push_back({name, {}});
        tracks[entry.first->second].keys.push_back(key);
    }
    OrderTracks(tracks);
    return true;
}

bool ReadOptionalSections(const vmd_read::ByteInput& input, Cp932& decoder, Motion& decoded) {
    const std::size_t cameraStride = input.version == 1 ? 36 : 61;
    for (std::size_t i = 0; i < input.cameraCount; ++i)
        if (!Finite(input.Data(input.cameraOffset + 4 + i * cameraStride + 4), 7)) return false;
    for (std::size_t i = 0; i < input.lightCount; ++i)
        if (!Finite(input.Data(input.lightOffset + 4 + i * 28 + 4), 6)) return false;
    for (std::size_t i = 0; i < input.shadowCount; ++i)
        if (!Finite(input.Data(input.shadowOffset + 4 + i * 9 + 5), 1)) return false;
    if (!input.displayCount) return true;
    std::unordered_map<std::u32string, std::size_t> index;
    std::u32string name;
    std::size_t at = input.displayOffset + 4;
    for (std::uint32_t i = 0; i < input.displayCount; ++i) {
        const auto frame = Value<std::uint32_t>(input.Data(at));
        const auto entries = Value<std::uint32_t>(input.Data(at + 5));
        at += 9;
        for (std::uint32_t j = 0; j < entries; ++j, at += 21) {
            if (!decoder.Name(input.Data(at), 20, name)) return false;
            const auto entry = index.try_emplace(name, decoded.ik.size());
            if (entry.second) decoded.ik.push_back({name, {}});
            decoded.ik[entry.first->second].keys.push_back({frame, *input.Data(at + 20) != 0});
        }
    }
    OrderTracks(decoded.ik);
    return true;
}

} // namespace

bool DecodeVmd(Bytes bytes, Motion& motion, std::string& error) try {
    vmd_read::ByteInput input;
    if (!input.LoadBytes(std::move(bytes))) {
        error = "Invalid or truncated VMD";
        return false;
    }
    if (input.maximumFrame > std::uint32_t(frame_limits::maximum)) {
        error = "VMD frame exceeds the editor limit";
        return false;
    }
    Cp932 decoder;
    std::u32string model;
    const std::size_t nameSize = input.version == 1 ? 10 : 20;
    if (!decoder.Name(input.Data(30), nameSize, model)) {
        error = "Invalid VMD model name (CP932)";
        return false;
    }
    if (model == U"\u30ab\u30e1\u30e9\u30fb\u7167\u660e") {
        error = "Expected a model VMD, received a camera and light motion";
        return false;
    }
    Motion decoded;
    const std::size_t boneStart = 30 + nameSize + 4;
    const std::size_t morphStart = boneStart + std::size_t(input.boneCount) * 111 + 4;
    if (!ReadTracks(input, boneStart, input.boneCount, 111, decoder, decoded.bones)) {
        error = "Invalid VMD bone key or CP932 name";
        return false;
    }
    if (!ReadTracks(input, morphStart, input.morphCount, 23, decoder, decoded.morphs)) {
        error = "Invalid VMD morph key or CP932 name";
        return false;
    }
    if (!ReadOptionalSections(input, decoder, decoded)) {
        error = "Invalid VMD camera, light, shadow or IK data";
        return false;
    }
    motion = std::move(decoded);
    error.clear();
    return true;
} catch (const std::bad_alloc&) {
    error = "Out of memory decoding VMD";
    return false;
} catch (const std::length_error&) {
    error = "VMD is too large";
    return false;
}

} // namespace mikumikustudio::core
