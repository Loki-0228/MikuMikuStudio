#pragma once
#include <cstddef>

namespace mikumikustudio::plugins {
// One original MMD x64 layout per host. All in-process legacy consumers
// share the same addresses, including commands, input and worker snapshots.
enum class LegacyMmdVersion { V926, V932 };

struct LegacyMmdLayout {
    LegacyMmdVersion version = LegacyMmdVersion::V932;

    // Offsets in the field table use the 9.32 reference header. Verified on
    // both MMD 9.26 x64 binaries (926 Bridge / 926 CHS) against 9.32 x64:
    // every MMDMainData field from view_width (0xA16E8) through the tail
    // (0xA55DF) sits exactly eight bytes earlier in 9.26.
    constexpr std::size_t Offset(std::size_t reference) const noexcept {
        if (version == LegacyMmdVersion::V932) return reference;
        if (reference >= 0xA16E8 && reference < 0xA55E0) return reference - 8;
        return reference;
    }

    constexpr double VersionDouble() const noexcept {
        return version == LegacyMmdVersion::V926 ? 9.26 : 9.32;
    }
};
}
