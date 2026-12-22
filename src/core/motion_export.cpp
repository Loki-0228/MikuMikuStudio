#include "motion_export.hpp"
#include "mikumikustudio/frame_limits.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include "iconv_input.hpp"
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace mikumikustudio::core {
namespace {

constexpr std::size_t headerSize = 30 + 20 + 4;
constexpr std::size_t rowSize = 111;
constexpr std::size_t tailSize = 5 * 4;
static_assert(sizeof(float) == 4 && sizeof(char32_t) == 4);

// Both encodings are stateless. Reuse descriptors for all fields in one
// export and reject best-fit substitutions, as in text_encoding::EncodeExact.
class Names {
    iconv_t encode_ = iconv_open("CP932", "UTF-32LE");
    iconv_t decode_ = iconv_open("UTF-32LE", "CP932");
    static constexpr auto invalid = static_cast<std::size_t>(-1);
public:
    Names() = default;
    Names(const Names&) = delete;
    Names& operator=(const Names&) = delete;
    ~Names() {
        if (encode_ != reinterpret_cast<iconv_t>(-1)) iconv_close(encode_);
        if (decode_ != reinterpret_cast<iconv_t>(-1)) iconv_close(decode_);
    }

    const char* Write(const std::u32string& name, std::uint8_t* field, std::size_t width) {
        if (encode_ == reinterpret_cast<iconv_t>(-1) || decode_ == reinterpret_cast<iconv_t>(-1))
            return "CP932 converter unavailable";
        if (name.empty()) return width == 15 ? "empty bone name" : nullptr;
        if (name.size() > width) return "name exceeds CP932 byte limit";
        for (char32_t c : name)
            if (c < 32 || c == 127 || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
                return "invalid character in name";

        const char* src = reinterpret_cast<const char*>(name.data());
        char* dst = reinterpret_cast<char*>(field);
        std::size_t size = name.size() * sizeof(char32_t), space = width;
        const auto result = ConvertName(encode_, src, size, dst, space);
        if (result == invalid && errno == E2BIG) return "name exceeds CP932 byte limit";
        if (result || size) return "name cannot be encoded as CP932";

        // A successful iconv can still map two different names to one byte
        // sequence, for example the yen sign and the backslash.
        char32_t decoded[20];
        src = reinterpret_cast<char*>(field);
        dst = reinterpret_cast<char*>(decoded);
        size = width - space;
        space = sizeof(decoded);
        if (ConvertName(decode_, src, size, dst, space) || size ||
            sizeof(decoded) - space != name.size() * sizeof(char32_t) ||
            !std::equal(name.begin(), name.end(), decoded))
            return "name does not round-trip through CP932";
        return nullptr;
    }
};

bool UniqueFrames(const std::vector<BoneKey>& keys) {
    for (std::size_t i = 1; i < keys.size(); ++i) {
        if (keys[i - 1].frame == keys[i].frame) return false;
        if (keys[i - 1].frame < keys[i].frame) continue;
        // The editor normally supplies ordered tracks. Validate unordered
        // input without changing its record order or copying entire keys.
        std::vector<std::uint32_t> frames;
        frames.reserve(keys.size());
        for (const auto& key : keys) frames.push_back(key.frame);
        std::sort(frames.begin(), frames.end());
        return std::adjacent_find(frames.begin(), frames.end()) == frames.end();
    }
    return true;
}

bool WriteKey(const BoneKey& key, std::uint8_t* row) {
    if (key.frame > std::uint32_t(frame_limits::maximum)) return false;
    for (float value : key.translation) if (!std::isfinite(value)) return false;
    for (float value : key.rotation) if (!std::isfinite(value)) return false;
    for (auto value : key.interpolation) if (value > 127) return false;

    // Unaligned little-endian fields, matching DecodeVmd.
    std::memcpy(row + 15, &key.frame, 4);
    std::memcpy(row + 19, key.translation.data(), 12);
    std::memcpy(row + 31, key.rotation.data(), 16);
    auto* curves = row + 47;
    // Match legacy_bake_vmd::WriteBone. Each 16-byte lane repeats the
    // remaining control columns. Only bytes 0, 4, 8 and 12 drive that lane.
    for (unsigned lane = 0; lane < 4; ++lane)
        std::copy_n(key.interpolation.data() + lane, 16 - lane, curves + 16 * lane);
    if (!key.physics) {
        curves[2] = 0x63;
        curves[3] = 0x0f;
    } else if (curves[2] == 0x63 && curves[3] == 0x0f) {
        curves[2] = 0; // avoid an accidental 3939 marker on an enabled key
    }
    return true;
}
} // namespace

bool EncodeBoneVmd(const std::u32string& modelName, const Motion& motion,
                   Bytes& output, std::string& error) try {
    if (modelName == U"\u30ab\u30e1\u30e9\u30fb\u7167\u660e") {
        error = "VMD model name is reserved for camera and light motion";
        return false;
    }
    Names names;
    Bytes encoded(headerSize);
    constexpr char signature[] = "Vocaloid Motion Data 0002";
    std::memcpy(encoded.data(), signature, sizeof(signature));
    if (const auto* reason = names.Write(modelName, encoded.data() + 30, 20)) {
        error = std::string("VMD model (20 bytes): ") + reason;
        return false;
    }

    // Bound the result by both the vector capacity and ByteInput's undo
    // count limit so every successful export can be read back.
    const auto limit = std::min<std::size_t>(std::numeric_limits<std::int32_t>::max() / 3,
        (encoded.max_size() - headerSize - tailSize) / rowSize);
    std::size_t count = 0;
    for (const auto& track : motion.bones) {
        if (track.keys.size() > limit - count) {
            error = "Too many bone keys for VMD";
            return false;
        }
        count += track.keys.size();
    }
    if (!count) {
        error = "No bone keys to export";
        return false;
    }
    encoded.resize(headerSize + rowSize * count + tailSize);
    const auto total = static_cast<std::uint32_t>(count);
    std::memcpy(encoded.data() + 50, &total, 4);
    std::unordered_set<std::u32string_view> used;
    auto* row = encoded.data() + headerSize;
    for (std::size_t i = 0; i < motion.bones.size(); ++i) {
        const auto& track = motion.bones[i];
        if (track.keys.empty()) continue;
        std::uint8_t name[15]{};
        if (const auto* reason = names.Write(track.name, name, sizeof(name))) {
            error = "VMD bone track " + std::to_string(i + 1) + " (15 bytes): " + reason;
            return false;
        }
        if (!used.insert(track.name).second || !UniqueFrames(track.keys)) {
            error = "Duplicate name or frame in VMD bone track " + std::to_string(i + 1);
            return false;
        }
        for (const auto& key : track.keys) {
            std::memcpy(row, name, sizeof(name));
            if (!WriteKey(key, row)) {
                error = "Invalid VMD bone key on track " + std::to_string(i + 1) +
                        " at frame " + std::to_string(key.frame);
                return false;
            }
            row += rowSize;
        }
    }
    // resize zero-initialized the five remaining section counts.
    output = std::move(encoded);
    error.clear();
    return true;
} catch (const std::bad_alloc&) {
    error = "Out of memory encoding bone VMD";
    return false;
} catch (const std::length_error&) {
    error = "Bone VMD is too large";
    return false;
}

} // namespace mikumikustudio::core
