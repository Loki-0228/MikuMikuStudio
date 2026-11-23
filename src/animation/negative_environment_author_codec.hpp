#pragma once
#include "negative_camera_author_codec.hpp"

namespace mikumikustudio::negative_frames::environment_author_codec {
inline constexpr std::size_t kMaxPayloadBytes = 64u * 1024u * 1024u;

namespace detail {
namespace wire = camera_author_codec::detail;

// NENV v1. The LE header has magic, version, family and mode. Light, shadow,
// gravity and accessory use family tags 1 through 4. Native registration
// has an empty body. Authored lanes carry signed points and editor metadata.
inline constexpr std::uint32_t kMagic = 0x564e454eu;
inline constexpr std::uint32_t kVersion = 1;
inline constexpr std::uint32_t kNative = 1;
inline constexpr std::uint32_t kAuthored = 2;
inline constexpr std::size_t kHeaderBytes = 16;

inline std::uint32_t FamilyTag(authoring::Family family) noexcept {
    switch (family) {
    case authoring::Family::Light: return 1;
    case authoring::Family::Shadow: return 2;
    case authoring::Family::Gravity: return 3;
    case authoring::Family::Accessory: return 4;
    default: return 0;
    }
}

struct LaneSizes {
    std::uint32_t group, keys, controls, geometry;
    static constexpr std::size_t kHeaderBytes = 24;

    std::uint64_t BodyBytes() const noexcept {
        return std::uint64_t(group) + std::uint64_t(keys) * wire::kKeyBytes +
            (std::uint64_t(controls) + geometry) * wire::kControlBytes;
    }

    static LaneSizes From(const authoring::Lane& lane) {
        const auto count = [](std::size_t size) {
            if (size > kMaxPayloadBytes)
                throw std::length_error("negative scalar author exceeds its storage budget");
            return std::uint32_t(size);
        };
        return {count(lane.interpolationGroup.size()), count(lane.track.keys.size()),
            count(lane.nativeControls.size()), count(lane.controlGeometry.size())};
    }
};

inline LaneSizes ReadLane(wire::Reader& reader, unsigned index, bool discrete) {
    if (reader.U32() != index || reader.U32() != std::uint32_t(discrete))
        throw std::invalid_argument("invalid negative scalar author lane");
    const LaneSizes sizes{reader.U32(), reader.U32(), reader.U32(), reader.U32()};
    if (!sizes.keys) throw std::invalid_argument("empty negative scalar author lane");
    return sizes;
}

inline void WriteLane(wire::Writer& writer, const authoring::Lane& lane) {
    const auto sizes = LaneSizes::From(lane);
    writer.U32(lane.index);
    writer.U32(std::uint32_t(lane.track.discrete));
    writer.U32(sizes.group);
    writer.U32(sizes.keys);
    writer.U32(sizes.controls);
    writer.U32(sizes.geometry);
    writer.bytes.insert(writer.bytes.end(), lane.interpolationGroup.begin(), lane.interpolationGroup.end());
    for (const auto& key : lane.track.keys) wire::WriteKey(writer, key);
    for (const auto& control : lane.nativeControls) writer.Doubles(control);
    for (const auto& geometry : lane.controlGeometry) writer.Doubles(geometry);
}
}

inline std::vector<std::uint8_t> Encode(const authoring::KeyData& author) {
    using namespace detail;
    const auto family = FamilyTag(author.FamilyKind());
    const auto authored = author.Semantics() == authoring::Mode::Authored;
    if (!family || (!authored && author.Semantics() != authoring::Mode::Native))
        throw std::invalid_argument("expected native or authored negative scalar data");

    // Immutable KeyData guarantees that the scalar families use no native
    // flags, camera timing, or camera intervals.
    std::uint64_t total = kHeaderBytes;
    if (authored) {
        for (const auto& lane : author.Author()->Data().lanes)
            total += LaneSizes::kHeaderBytes + LaneSizes::From(lane).BodyBytes();
    }
    if (total > kMaxPayloadBytes)
        throw std::length_error("negative scalar author exceeds its storage budget");

    wire::Writer writer;
    writer.bytes.reserve(std::size_t(total));
    writer.U32(kMagic);
    writer.U32(kVersion);
    writer.U32(family);
    writer.U32(authored ? kAuthored : kNative);
    if (authored)
        for (const auto& lane : author.Author()->Data().lanes) WriteLane(writer, lane);
    return std::move(writer.bytes);
}

inline authoring::Ptr Decode(const std::uint8_t* bytes, std::size_t size, authoring::Family expectedFamily) {
    using namespace detail;
    const auto family = FamilyTag(expectedFamily);
    if (!bytes || !family || size < kHeaderBytes || size > kMaxPayloadBytes) return {};
    try {
        wire::Reader reader{bytes, size};
        if (reader.U32() != kMagic || reader.U32() != kVersion || reader.U32() != family)
            return {};
        const auto mode = reader.U32();
        if (mode == kNative) {
            if (reader.remaining) return {};
            return authoring::Make(expectedFamily, authoring::Mode::Native, {});
        }
        if (mode != kAuthored) return {};

        const auto laneCount = authoring::detail::LaneCount(expectedFamily);
        auto scan = reader;
        for (unsigned index = 0; index < laneCount; ++index) {
            const auto sizes = ReadLane(scan, index, authoring::detail::Discrete(expectedFamily, index));
            scan.Take(sizes.BodyBytes());
        }
        if (scan.remaining) return {};

        authoring::Track track;
        track.family = expectedFamily;
        track.lanes.resize(laneCount);
        for (unsigned index = 0; index < laneCount; ++index) {
            auto& lane = track.lanes[index];
            lane.index = index;
            lane.track.discrete = authoring::detail::Discrete(expectedFamily, index);
            const auto sizes = ReadLane(reader, index, lane.track.discrete);
            lane.interpolationGroup.assign(reinterpret_cast<const char*>(reader.Take(sizes.group)), sizes.group);
            lane.track.keys.resize(sizes.keys);
            lane.nativeControls.resize(sizes.controls);
            lane.controlGeometry.resize(sizes.geometry);
            for (auto& key : lane.track.keys) wire::ReadKey(reader, key);
            for (auto& control : lane.nativeControls) reader.Doubles(control);
            for (auto& geometry : lane.controlGeometry) reader.Doubles(geometry);
        }
        return authoring::Make(expectedFamily, authoring::Mode::Authored, {}, authoring::Freeze(track));
    } catch (const std::invalid_argument&) {
        return {};
    } catch (const std::length_error&) {
        return {};
    }
}
} // namespace mikumikustudio::negative_frames::environment_author_codec
