#pragma once
#include "negative_camera_author_codec.hpp"
#include "mikumikustudio/bone_scale_io.hpp"

namespace mikumikustudio::negative_frames::value_codec {
inline constexpr char kPmmKey[] = "org.mikudancestudio.timeline.negative_value_overrides.v1";

// Little endian v1: version, count, base CRC32, ordered entries, trailing
// CRC32 over the preceding bytes. Each entry has five u32 fields (row,
// identity CRC32, native presence, companion CRC32, lane count), followed
// by lane index and two NCAM-format binary64 keys for each overridden axis.
// The companion remains the sole source of native timing and physics.
inline constexpr std::size_t kIdentityBytes = 36, kNativeBytes = 28;
inline constexpr std::size_t kLaneBytes = 4 + 2 * camera_author_codec::detail::kKeyBytes;
inline constexpr std::size_t kEntryBytes = 20;

inline std::uint32_t Crc(const std::uint8_t* bytes, std::size_t size) {
    bone_scale_io::PrefixFingerprint crc;
    crc.Append(bytes, size);
    return crc.crc32();
}

inline authoring::Family Identity(const std::uint8_t* base, std::int32_t& frame) {
    camera_author_codec::detail::Reader row{base, kIdentityBytes};
    const auto slot = row.U32(), kind = row.U32(), target = row.U32();
    frame = row.I32();
    if (frame_limits::minimum <= frame && frame < 0) {
        if (slot == 255 && kind == 2 && target == 2) return authoring::Family::Camera;
        if (slot < 255 && kind == 0 && target <= INT32_MAX) return authoring::Family::Bone;
    }
    throw std::invalid_argument("invalid negative value owner");
}

class Encoder {
    camera_author_codec::detail::Writer wire_;
    std::uint32_t count_ = 0;
public:
    void Append(std::uint32_t row, const std::uint8_t* base, const std::uint8_t* native,
                const authoring::KeyData& author) {
        std::int32_t frame;
        const auto family = Identity(base, frame);
        if (author.FamilyKind() != family || !author.Author() || !author.Author()->Data().valueOverrides ||
            bool(native) != (author.Native().cameraControlsPresent || author.Native().boneControlsPresent) ||
            (!native && author.Native().physicsPresent))
            throw std::invalid_argument("negative value base mismatch");
        const auto& lanes = author.Author()->Data().lanes;
        if (!count_) { wire_.U32(1); wire_.U32(0); wire_.U32(0); }
        if (wire_.bytes.size() > UINT32_MAX - 4 - kEntryBytes - lanes.size() * kLaneBytes)
            throw std::length_error("negative value record too large");
        wire_.U32(row);
        wire_.U32(Crc(base, kIdentityBytes));
        wire_.U32(native ? 1 : 0);
        wire_.U32(native ? Crc(native, kNativeBytes) : 0);
        wire_.U32(std::uint32_t(lanes.size()));
        for (const auto& lane : lanes) {
            if (lane.track.keys.back().frame != frame)
                throw std::invalid_argument("negative value interval ends on another row");
            wire_.U32(lane.index);
            for (const auto& key : lane.track.keys) camera_author_codec::detail::WriteKey(wire_, key);
        }
        ++count_;
    }
    std::vector<std::uint8_t> Finish(std::uint32_t baseCrc) && {
        if (!count_) return {};
        for (unsigned i = 0; i < 4; ++i) {
            wire_.bytes[4+i] = std::uint8_t(count_ >> (8*i));
            wire_.bytes[8+i] = std::uint8_t(baseCrc >> (8*i));
        }
        wire_.U32(Crc(wire_.bytes.data(), wire_.bytes.size()));
        return std::move(wire_.bytes);
    }
};

// Consume alongside the base rows, including rows whose model was not loaded.
// Keep inactive incoming segments intact. Only the sampler knows whether the
// original predecessor is currently adjacent to this registration.
class Decoder {
    camera_author_codec::detail::Reader wire_{};
    std::uint32_t remaining_ = 0, next_ = 0;
public:
    bool Begin(const std::vector<std::uint8_t>& bytes, std::uint32_t baseCrc, std::uint32_t count) {
        if (bytes.size() < 16 + kEntryBytes + kLaneBytes) return false;
        wire_ = {bytes.data(), bytes.size() - 4};
        camera_author_codec::detail::Reader trailer{bytes.data() + wire_.remaining, 4};
        if (wire_.U32() != 1) return false;
        remaining_ = wire_.U32();
        if (!remaining_ || remaining_ > count || wire_.U32() != baseCrc ||
            remaining_ > wire_.remaining / (kEntryBytes + kLaneBytes) ||
            Crc(bytes.data(), bytes.size() - 4) != trailer.U32()) return false;
        next_ = wire_.U32();
        return next_ < count;
    }
    bool Consume(std::uint32_t row, const std::uint8_t* base, const std::uint8_t* native,
                 authoring::CurvesPtr& curves) try {
        if (!remaining_ || next_ != row) return true;
        if (wire_.U32() != Crc(base, kIdentityBytes) || wire_.U32() != (native ? 1u : 0u) ||
            wire_.U32() != (native ? Crc(native, kNativeBytes) : 0)) return false;
        std::int32_t frame;
        authoring::Track track;
        track.family = Identity(base, frame);
        track.valueOverrides = true;
        const auto width = track.family == authoring::Family::Camera ? 8u : 3u;
        const auto lanes = wire_.U32();
        if (!lanes || lanes > width || lanes > wire_.remaining / kLaneBytes) return false;
        track.lanes.resize(lanes);
        for (auto& lane : track.lanes) {
            lane.index = wire_.U32();
            lane.track.keys.resize(2);
            for (auto& key : lane.track.keys) camera_author_codec::detail::ReadKey(wire_, key);
            if (lane.track.keys.back().frame != frame) return false;
        }
        if (--remaining_) {
            next_ = wire_.U32();
            if (next_ <= row) return false;
        }
        curves = authoring::Freeze(track);
        return true;
    } catch (const std::invalid_argument&) {
        return false;
    } catch (const std::length_error&) {
        return false;
    }
    bool Complete() const noexcept { return !remaining_ && !wire_.remaining; }
};
}
