#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace mikumikustudio::format_probe {
namespace pmx_metadata_detail {

inline constexpr std::size_t kHeaderSize = 17;

inline std::uint32_t LittleEndian(const char* data, std::size_t size) {
    std::uint32_t n = 0;
    for (std::size_t i = 0; i < size; ++i)
        n |= std::uint32_t{static_cast<unsigned char>(data[i])} << (i * 8);
    return n;
}

inline bool DecodeUtf8(std::string_view bytes, std::u32string& out) {
    for (std::size_t i = 0; i < bytes.size();) {
        const auto lead = static_cast<unsigned char>(bytes[i++]);
        if (lead < 0x80) {
            out.push_back(lead);
            continue;
        }
        char32_t value, minimum;
        unsigned tail;
        if (lead >= 0xC2 && lead <= 0xDF) {
            value = lead & 0x1F;
            tail = 1;
            minimum = 0x80;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            value = lead & 0x0F;
            tail = 2;
            minimum = 0x800;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            value = lead & 0x07;
            tail = 3;
            minimum = 0x10000;
        } else {
            return false;
        }

        if (tail > bytes.size() - i) return false;
        for (; tail; --tail) {
            const auto next = static_cast<unsigned char>(bytes[i++]);
            if ((next & 0xC0) != 0x80) return false;
            value = (value << 6) | (next & 0x3F);
        }
        if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
            return false;
        out.push_back(value);
    }
    return true;
}

inline bool DecodeUtf16Le(std::string_view bytes, std::u32string& out) {
    if (bytes.size() % 2) return false;
    for (std::size_t i = 0; i < bytes.size();) {
        auto value = LittleEndian(bytes.data() + i, 2);
        i += 2;
        if (value >= 0xD800 && value <= 0xDBFF) {
            if (bytes.size() - i < 2) return false;
            const auto low = LittleEndian(bytes.data() + i, 2);
            if (low < 0xDC00 || low > 0xDFFF) return false;
            i += 2;
            value = 0x10000 + ((value - 0xD800) << 10) + (low - 0xDC00);
        } else if (value >= 0xDC00 && value <= 0xDFFF) {
            return false;
        }
        out.push_back(static_cast<char32_t>(value));
    }
    return true;
}

}  // namespace pmx_metadata_detail
}  // namespace mikumikustudio::format_probe
