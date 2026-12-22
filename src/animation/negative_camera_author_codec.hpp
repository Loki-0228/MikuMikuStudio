#pragma once
#include "negative_authoring.hpp"
#include <cstddef>
#include <cstring>

namespace mikumikustudio::negative_frames::camera_author_codec {
inline constexpr std::size_t kMaxPayloadBytes = 64u * 1024u * 1024u;

namespace detail {
// NCAM v1, little endian. Header: magic, version, native flags (bit 0
// only), then 24 native bytes. Exactly 11 lanes follow in index order.
// Lane: index, flags (discrete, camera timing), group/key/control/geometry/
// interval counts (all u32), then the five arrays in that order. The group
// is an opaque byte string, without a terminator. Number fields in a key
// and interval are written in declaration order, including a u32 flags word
// for an interval's two booleans (hold, transport). Floats are binary64.
inline constexpr std::uint32_t kMagic = 0x4d41434eu;
inline constexpr std::uint32_t kVersion = 1;
inline constexpr unsigned kLaneCount = 11;
inline constexpr std::size_t kHeaderBytes = 36;
inline constexpr std::size_t kLaneHeaderBytes = 28;
inline constexpr std::size_t kKeyBytes = 52;
inline constexpr std::size_t kControlBytes = 32;
inline constexpr std::size_t kIntervalBytes = 132;
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);

struct Writer {
    std::vector<std::uint8_t> bytes;

    void U32(std::uint32_t v) {
        for (unsigned i = 0; i < 4; ++i) bytes.push_back(std::uint8_t(v >> (8 * i)));
    }
    void I32(std::int32_t v) { U32(static_cast<std::uint32_t>(v)); }
    void F64(double v) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        for (unsigned i = 0; i < 8; ++i) bytes.push_back(std::uint8_t(bits >> (8 * i)));
    }
    template<std::size_t N> void Doubles(const std::array<double, N>& values) {
        for (double v : values) F64(v);
    }
};

struct Reader {
    const std::uint8_t* cursor;
    std::size_t remaining;

    const std::uint8_t* Take(std::uint64_t count) {
        if (count > remaining) throw std::invalid_argument("truncated negative camera author");
        const auto* current = cursor;
        cursor += std::size_t(count);
        remaining -= std::size_t(count);
        return current;
    }
    std::uint32_t U32() {
        const auto* bytes = Take(4);
        std::uint32_t result = 0;
        for (unsigned i = 0; i < 4; ++i) result |= std::uint32_t(bytes[i]) << (8 * i);
        return result;
    }
    std::int32_t I32() {
        const auto bits = U32();
        const auto value = bits < 0x80000000u ? std::int64_t(bits) : std::int64_t(bits) - 0x100000000ll;
        return static_cast<std::int32_t>(value);
    }
    double F64() {
        const auto* bytes = Take(8);
        std::uint64_t bits = 0;
        for (unsigned i = 0; i < 8; ++i) bits |= std::uint64_t(bytes[i]) << (8 * i);
        double result = 0;
        std::memcpy(&result, &bits, sizeof(result));
        return result;
    }
    template<std::size_t N> void Doubles(std::array<double, N>& values) {
        for (auto& v : values) v = F64();
    }
};

struct LaneSize {
    std::uint32_t flags, group, keys, controls, geometry, intervals;

    std::uint64_t BodyBytes() const noexcept {
        return std::uint64_t(group) + std::uint64_t(keys) * kKeyBytes +
            (std::uint64_t(controls) + geometry) * kControlBytes + std::uint64_t(intervals) * kIntervalBytes;
    }
};

inline LaneSize ReadLaneSize(Reader& reader, unsigned index) {
    if (reader.U32() != index) throw std::invalid_argument("unordered negative camera author lanes");
    const LaneSize size{reader.U32(), reader.U32(), reader.U32(), reader.U32(), reader.U32(), reader.U32()};
    if ((size.flags & ~3u) || bool(size.flags & 1u) != (index >= 8) || !size.keys ||
        size.intervals >= size.keys || (index >= 8 && (size.flags & 2u)) ||
        (size.intervals && !(size.flags & 2u)))
        throw std::invalid_argument("invalid negative camera author lane header");
    return size;
}

inline std::uint32_t Count(std::size_t size) {
    if (size > kMaxPayloadBytes) throw std::length_error("negative camera author exceeds its storage budget");
    return static_cast<std::uint32_t>(size);
}

inline LaneSize Size(const authoring::Lane& lane) {
    return {std::uint32_t(lane.track.discrete) | (std::uint32_t(lane.nativeCameraTiming) << 1),
        Count(lane.interpolationGroup.size()), Count(lane.track.keys.size()), Count(lane.nativeControls.size()),
        Count(lane.controlGeometry.size()), Count(lane.preservedCameraIntervals.size())};
}

inline void WriteKey(Writer& writer, const animation_curve::Key& key) {
    writer.I32(key.frame);
    writer.F64(key.value); writer.F64(key.inSlope); writer.F64(key.outSlope);
    writer.F64(key.inWeight); writer.F64(key.outWeight);
    writer.U32(std::uint32_t(key.interpolation)); writer.U32(std::uint32_t(key.tangent));
}

inline void ReadKey(Reader& reader, animation_curve::Key& key) {
    key.frame = reader.I32();
    key.value = reader.F64(); key.inSlope = reader.F64(); key.outSlope = reader.F64();
    key.inWeight = reader.F64(); key.outWeight = reader.F64();
    key.interpolation = static_cast<animation_curve::Interpolation>(reader.U32());
    key.tangent = static_cast<animation_curve::Tangent>(reader.U32());
}

inline void WriteInterval(Writer& writer, const curve_editor::NativeCameraInterval& interval) {
    writer.I32(interval.first); writer.I32(interval.last);
    writer.I32(interval.sourceFirst); writer.I32(interval.sourceLast);
    writer.F64(interval.sampleFirst); writer.F64(interval.sampleLast);
    writer.F64(interval.sourceValueFirst); writer.F64(interval.sourceValueLast);
    writer.Doubles(interval.controls); writer.Doubles(interval.geometry);
    writer.U32(std::uint32_t(interval.oneFrameHold) | (std::uint32_t(interval.transportTiming) << 1));
}

inline void ReadInterval(Reader& reader, curve_editor::NativeCameraInterval& interval) {
    interval.first = reader.I32(); interval.last = reader.I32();
    interval.sourceFirst = reader.I32(); interval.sourceLast = reader.I32();
    interval.sampleFirst = reader.F64(); interval.sampleLast = reader.F64();
    interval.sourceValueFirst = reader.F64(); interval.sourceValueLast = reader.F64();
    reader.Doubles(interval.controls); reader.Doubles(interval.geometry);
    const auto flags = reader.U32();
    if (flags & ~3u) throw std::invalid_argument("invalid negative camera author interval flags");
    interval.oneFrameHold = (flags & 1u) != 0;
    interval.transportTiming = (flags & 2u) != 0;
}
}

inline std::vector<std::uint8_t> Encode(const authoring::KeyData& author) {
    using namespace detail;
    // Make and Freeze are the only construction paths for these immutable objects.
    if (author.FamilyKind() != authoring::Family::Camera || author.Semantics() != authoring::Mode::Authored ||
        !author.Author() || author.Author()->Data().valueOverrides)
        throw std::invalid_argument("expected authored negative camera data");
    const auto& lanes = author.Author()->Data().lanes;
    std::uint64_t total = kHeaderBytes + kLaneCount * kLaneHeaderBytes;
    for (const auto& lane : lanes) total += Size(lane).BodyBytes();
    if (total > kMaxPayloadBytes) throw std::length_error("negative camera author exceeds its storage budget");

    Writer writer;
    writer.bytes.reserve(std::size_t(total));
    writer.U32(kMagic); writer.U32(kVersion); writer.U32(author.Native().cameraControlsPresent ? 1u : 0u);
    writer.bytes.insert(writer.bytes.end(), author.Native().cameraControls.begin(), author.Native().cameraControls.end());
    for (const auto& lane : lanes) {
        const auto size = Size(lane);
        writer.U32(lane.index); writer.U32(size.flags); writer.U32(size.group); writer.U32(size.keys);
        writer.U32(size.controls); writer.U32(size.geometry); writer.U32(size.intervals);
        writer.bytes.insert(writer.bytes.end(), lane.interpolationGroup.begin(), lane.interpolationGroup.end());
        for (const auto& key : lane.track.keys) WriteKey(writer, key);
        for (const auto& control : lane.nativeControls) writer.Doubles(control);
        for (const auto& geometry : lane.controlGeometry) writer.Doubles(geometry);
        for (const auto& interval : lane.preservedCameraIntervals) WriteInterval(writer, interval);
    }
    return std::move(writer.bytes);
}

inline authoring::Ptr Decode(const std::uint8_t* bytes, std::size_t size) {
    using namespace detail;
    if (!bytes || size < kHeaderBytes + kLaneCount * (kLaneHeaderBytes + kKeyBytes) || size > kMaxPayloadBytes)
        return {};
    try {
        Reader reader{bytes, size};
        if (reader.U32() != kMagic || reader.U32() != kVersion) return {};
        const auto flags = reader.U32();
        if (flags & ~1u) return {};
        authoring::NativeData native{};
        native.cameraControlsPresent = (flags & 1u) != 0;
        const auto* controls = reader.Take(native.cameraControls.size());
        std::copy_n(controls, native.cameraControls.size(), native.cameraControls.begin());
        authoring::detail::ValidateNative(authoring::Family::Camera, native);

        // Verify every count and the exact payload boundary before allocating.
        auto scan = reader;
        for (unsigned i = 0; i < kLaneCount; ++i) scan.Take(ReadLaneSize(scan, i).BodyBytes());
        if (scan.remaining) return {};

        authoring::Track track;
        track.family = authoring::Family::Camera;
        track.lanes.resize(kLaneCount);
        for (unsigned i = 0; i < kLaneCount; ++i) {
            auto& lane = track.lanes[i];
            const auto counts = ReadLaneSize(reader, i);
            lane.index = i;
            lane.track.discrete = (counts.flags & 1u) != 0;
            lane.nativeCameraTiming = (counts.flags & 2u) != 0;
            lane.interpolationGroup.assign(reinterpret_cast<const char*>(reader.Take(counts.group)), counts.group);
            lane.track.keys.resize(counts.keys);
            lane.nativeControls.resize(counts.controls);
            lane.controlGeometry.resize(counts.geometry);
            lane.preservedCameraIntervals.resize(counts.intervals);
            for (auto& key : lane.track.keys) ReadKey(reader, key);
            for (auto& control : lane.nativeControls) reader.Doubles(control);
            for (auto& geometry : lane.controlGeometry) reader.Doubles(geometry);
            for (auto& interval : lane.preservedCameraIntervals) ReadInterval(reader, interval);
        }
        return authoring::Make(authoring::Family::Camera, authoring::Mode::Authored, native, authoring::Freeze(track));
    } catch (const std::invalid_argument&) {
        return {};
    } catch (const std::length_error&) {
        return {};
    }
}
}
