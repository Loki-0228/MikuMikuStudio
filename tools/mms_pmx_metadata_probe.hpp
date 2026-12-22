#pragma once

#include "mms_format_probe.hpp"
#include "../src/core/pmx_text.hpp"

#include <string>

namespace mikumikustudio::format_probe {

enum class PmxMetadataStatus { Absent, Unsupported, Truncated, Invalid, MetadataOk, IoError, BudgetExceeded };

inline constexpr std::array<std::string_view, 4> kPmxMetadataFields{
    "name_local", "name_en", "comment_local", "comment_en"};
inline constexpr std::size_t kMaxPmxFieldBytes = 64 * 1024;
inline constexpr std::size_t kMaxPmxTextBytes = 256 * 1024;

struct PmxMetadataResult {
    Result header{};
    PmxMetadataStatus status = PmxMetadataStatus::Absent;
    std::size_t bytesExamined = 0;
    std::array<std::u32string, kPmxMetadataFields.size()> fields{};
};

// Use the existing native-header interpretation for reporting, but gate text
// preview on the standard layout emitted by tools/pmxlib.py. Read only the
// length and contents of each field; do not sample bytes beyond the fourth.
template<class ReadAt>
PmxMetadataResult InspectPmxMetadata(std::uint64_t fileSize, ReadAt readAt) {
    using namespace pmx_metadata_detail;
    PmxMetadataResult out;
    const auto read = [&](std::uint64_t offset, char* data, std::size_t count) {
        if (!readAt(offset, data, count)) {
            out.status = PmxMetadataStatus::IoError;
            return false;
        }
        out.bytesExamined += count;
        return true;
    };

    std::array<char, kPrefixSize> prefix{};
    auto prefixSize = static_cast<std::size_t>((std::min)(fileSize, std::uint64_t{kHeaderSize}));
    if (prefixSize && !read(0, prefix.data(), prefixSize)) {
        out.header.status = Status::IoError;
        return out;
    }
    if (!StartsWith({prefix.data(), prefixSize}, kPmxMagic)) {
        // Identify other headers without probing any PMM footer in this mode.
        const auto fullSize = static_cast<std::size_t>((std::min)(fileSize, std::uint64_t{kPrefixSize}));
        if (fullSize > prefixSize &&
            !read(prefixSize, prefix.data() + prefixSize, fullSize - prefixSize)) {
            out.header.status = Status::IoError;
            return out;
        }
        prefixSize = fullSize;
    }
    out.header = ProbePrefix({prefix.data(), prefixSize});
    if (out.header.format != Format::Pmx) return out;
    if (out.header.status != Status::Recognized) {
        out.status = PmxMetadataStatus::Truncated;
        return out;
    }
    if (prefix[3] != ' ') {
        out.status = PmxMetadataStatus::Invalid;
        return out;
    }
    if (out.header.version == "other" || out.header.encoding == "other" ||
        static_cast<unsigned char>(prefix[8]) > 8) {
        out.status = PmxMetadataStatus::Unsupported;
        return out;
    }
    if (static_cast<unsigned char>(prefix[8]) != 8 ||
        static_cast<unsigned char>(prefix[10]) > 4 ||
        !std::all_of(prefix.begin() + 11, prefix.begin() + kHeaderSize,
                     [](char width) { return width == 1 || width == 2 || width == 4; })) {
        out.status = PmxMetadataStatus::Invalid;
        return out;
    }

    const bool utf16 = out.header.encoding == "utf-16le";
    auto offset = std::uint64_t{kHeaderSize};
    std::size_t textBytes = 0;
    std::array<std::u32string, kPmxMetadataFields.size()> fields;
    for (auto& field : fields) {
        std::array<char, 4> length{};
        if (length.size() > fileSize - offset) {
            out.status = PmxMetadataStatus::Truncated;
            return out;
        }
        if (!read(offset, length.data(), length.size())) return out;
        offset += length.size();
        const auto count = LittleEndian(length.data(), length.size());
        // PMX lengths are signed little-endian byte counts, even for UTF-16LE.
        if ((count & 0x80000000u) || (utf16 && count % 2)) {
            out.status = PmxMetadataStatus::Invalid;
            return out;
        }
        if (count > kMaxPmxFieldBytes || count > kMaxPmxTextBytes - textBytes) {
            out.status = PmxMetadataStatus::BudgetExceeded;
            return out;
        }
        if (count > fileSize - offset) {
            out.status = PmxMetadataStatus::Truncated;
            return out;
        }
        if (!count) continue;
        std::string bytes(count, '\0');
        if (!read(offset, bytes.data(), bytes.size())) return out;
        offset += count;
        textBytes += count;
        field.reserve(utf16 ? count / 2 : count);
        if (!(utf16 ? DecodeUtf16Le(bytes, field) : DecodeUtf8(bytes, field))) {
            out.status = PmxMetadataStatus::Invalid;
            return out;
        }
    }
    out.fields.swap(fields);
    out.status = PmxMetadataStatus::MetadataOk;
    return out;
}

}  // namespace mikumikustudio::format_probe
