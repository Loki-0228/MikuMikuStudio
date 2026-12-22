#pragma once
#include <mms/bone_motion_curve.h>
#include <mms/cpp/evaluation.hpp>
#include <algorithm>

namespace mms::sdk {
namespace evaluation_detail {
inline MmsResult CheckBoneCurveSource(const MmsEvaluationApiV1& api, MmsHandle source) noexcept {
    if (!source) return MMS_E_NOT_READY;
    if (api.h.size != sizeof(api) || !ValueHeader(api)) return MMS_E_VERSION;
    return api.queryData ? MMS_OK : MMS_E_UNSUPPORTED;
}
inline bool ValidBoneCurvePage(const MmsBoneCurvePageV1& page) noexcept {
    if (!page.totalKeys || page.totalKeys > INT32_MAX || page.firstKey > page.totalKeys ||
        page.keyCount != (std::min)(page.totalKeys - page.firstKey, MMS_BONE_CURVE_PAGE_SIZE)) return false;
    for (std::uint32_t i = 0; i < page.keyCount; ++i) {
        const auto& k = page.keys[i];
        if (k.frame < 0 || k.frame == INT32_MAX || (page.firstKey + i == 0) != (k.frame == 0) ||
            k.interpolation > MMS_BONE_CURVE_BEZIER || k.tangent > MMS_BONE_TANGENT_AUTOMATIC || k.reserved ||
            !std::isfinite(k.value) || !std::isfinite(k.inSlope) || !std::isfinite(k.outSlope) ||
            !(k.inWeight >= .0001 && k.inWeight <= .9999 && k.outWeight >= .0001 && k.outWeight <= .9999))
            return false;
        if (i && (page.keys[i-1].frame >= k.frame || page.keys[i-1].outWeight + k.inWeight > .9999))
            return false;
    }
    return true;
}
} // namespace evaluation_detail

// Borrow the caller's sampling lease. Both functions preserve out on failure.
inline MmsResult ReadBoneCurveInfo(const MmsEvaluationApiV1& api, MmsHandle source,
    std::uint32_t boneIndex, MmsBoneCurveInfoV1& out) noexcept {
    if (const auto r = evaluation_detail::CheckBoneCurveSource(api, source)) return r;
    constexpr char id[] = MMS_EVALUATION_DATA_BONE_CURVES;
    return evaluation_detail::Read(out, [&](auto& value) -> MmsResult {
        const auto r = api.queryData(api.context, source, boneIndex, {id, sizeof(id)-1}, &value, sizeof(value));
        return r == MMS_OK && value.h.size != sizeof(value) ? MMS_E_VERSION : r;
    }, [](const auto& value) {
        if (!evaluation_detail::Id(value.bone) ||
            (value.flags & ~(MMS_BONE_CURVE_AUTHORED | MMS_BONE_CURVE_QUATERNION |
                             MMS_BONE_CURVE_DISCRETE_MASK))) return false;
        const bool authored = (value.flags & MMS_BONE_CURVE_AUTHORED) != 0;
        if (!authored && value.flags) return false;
        for (auto count : value.keyCounts)
            if ((count != 0) != authored || count > INT32_MAX) return false;
        return true;
    });
}

inline MmsResult ReadBoneCurvePage(const MmsEvaluationApiV1& api, MmsHandle source,
    std::uint32_t boneIndex, MmsId bone, std::uint32_t axis, std::uint32_t firstKey,
    MmsBoneCurvePageV1& out) noexcept {
    if (const auto r = evaluation_detail::CheckBoneCurveSource(api, source)) return r;
    if (!evaluation_detail::Id(bone) || axis >= MMS_BONE_CURVE_AXIS_COUNT) return MMS_E_ARGUMENT;
    constexpr char id[] = MMS_EVALUATION_DATA_BONE_CURVE_KEYS;
    return evaluation_detail::Read(out, [&](auto& page) -> MmsResult {
        page.bone = bone;
        page.axis = axis;
        page.firstKey = firstKey;
        const auto r = api.queryData(api.context, source, boneIndex, {id, sizeof(id)-1}, &page, sizeof(page));
        return r == MMS_OK && page.h.size != sizeof(page) ? MMS_E_VERSION : r;
    }, [&](const auto& page) {
        return page.bone.lo == bone.lo && page.bone.hi == bone.hi && page.axis == axis &&
            page.firstKey == firstKey && evaluation_detail::ValidBoneCurvePage(page);
    });
}

// Read independently of the current UI selection. A dormant axis describes
// the stored interval, which may differ from the destination's current one.
inline MmsResult ReadSignedBoneValues(const EvaluationBoneMotionSource& source,
    std::uint32_t keyIndex, MmsSignedBoneValuesV1& out) noexcept {
    if (!source) return MMS_E_NOT_READY;
    const auto& api = source.api();
    if (!api.queryData) return MMS_E_UNSUPPORTED;
    constexpr char id[] = MMS_EVALUATION_DATA_SIGNED_BONE_VALUES;
    return evaluation_detail::Read(out, [&](auto& value) -> MmsResult {
        const auto result = api.queryData(api.context, source.get(), keyIndex,
            {id, sizeof(id) - 1}, &value, sizeof(value));
        return result == MMS_OK && value.h.size != sizeof(value) ? MMS_E_VERSION : result;
    }, [&](const auto& value) {
        if (!evaluation_detail::Id(value.bone) || value.keyIndex != keyIndex || value.frame >= 0 ||
            (value.storedAxes & ~7u) || (value.activeAxes & ~value.storedAxes)) return false;
        int32_t previous = 0;
        for (unsigned i = 0; i < 3; ++i) {
            const auto& a = value.axes[i];
            if (!(value.storedAxes & (1u << i))) {
                if (a.firstFrame || a.lastFrame || a.startValue || a.endValue ||
                    a.outWeight || a.outSlope || a.inWeight || a.inSlope) return false;
                continue;
            }
            if (a.firstFrame >= a.lastFrame || a.lastFrame >= 0 ||
                !std::isfinite(a.startValue) || !std::isfinite(a.endValue) ||
                !std::isfinite(a.outSlope) || !std::isfinite(a.inSlope) ||
                !(a.outWeight >= .0001 && a.inWeight >= .0001 && a.outWeight + a.inWeight <= .9999))
                return false;
            if (value.activeAxes & (1u << i)) {
                if (a.lastFrame != value.frame || (previous && previous != a.firstFrame)) return false;
                previous = a.firstFrame;
            }
        }
        return true;
    });
}
} // namespace mms::sdk
