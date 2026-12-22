#pragma once
#include <mms/ui_curve_edit.h>

namespace mikumikustudio::plugins {
struct CurveAxes {
    int first, last;
    constexpr uint32_t Mask() const noexcept {
        return first < 0 ? 0u : (1u << last) - (1u << first);
    }
};

// Half-open interval shared by the host menus, the plot and command validation.
constexpr CurveAxes ChannelAxes(uint32_t kind, uint32_t channel) noexcept {
    const bool camera = kind == MMS_TIMELINE_CAMERA;
    if (!camera && kind != MMS_TIMELINE_BONE) return {-1, -1};
    if (channel <= MMS_UI_CURVE_CHANNEL_Z) return {int(channel), int(channel) + 1};
    if (channel == MMS_UI_CURVE_CHANNEL_ROTATION) return {3, 6};
    if (camera) {
        if (channel == MMS_UI_CURVE_CHANNEL_CAMERA_DISTANCE) return {6, 7};
        if (channel == MMS_UI_CURVE_CHANNEL_CAMERA_FOV) return {7, 8};
        if (channel == MMS_UI_CURVE_CHANNEL_CAMERA_ALL) return {0, 8};
    } else {
        if (channel == MMS_UI_CURVE_CHANNEL_BONE_SCALE) return {6, 9};
        if (channel == MMS_UI_CURVE_CHANNEL_BONE_ALL) return {0, 9};
    }
    return {-1, -1};
}

constexpr bool ValidCurveOptions(uint32_t kind, const MmsUiCurveOptionsV1& options) noexcept {
    const auto mask = ChannelAxes(kind, options.channel).Mask();
    if (!mask || (options.flags & ~MMS_UI_CURVE_LINKED)) return false;
    if (options.mode == MMS_UI_CURVE_RATE) return options.axis == MMS_UI_CURVE_AXIS_AUTO;
    return options.mode == MMS_UI_CURVE_VALUE && (options.axis == MMS_UI_CURVE_AXIS_AUTO ||
        (options.axis < 9 && (mask & (1u << options.axis))));
}
}
