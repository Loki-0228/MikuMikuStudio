#pragma once

#include <mms/ui_gesture.h>
#include <cmath>
#include <cstdint>

namespace mms_gesture {

// One instance per routed sequence. Only sample values survive a call.
// The host owns capture, routing, cancellation and the edit transaction.
class Recognizer final {
public:
    void reset() noexcept { *this = {}; }

    // A pending BEGIN/UPDATE succeeds with gesture == 0. On false the host
    // cancels the sequence, including an END without a recognized gesture.
    bool update(MmsUiGestureEventV1& event, uint32_t allowed, double slopDip, uint64_t holdUs,
                MmsUiGeometryPointV1 padTranslationDip = {}, double padScale = 1) noexcept {
        if (event.phase == MMS_UI_GESTURE_CANCEL) {
            reset();
            return true;
        }
        if (event.phase == MMS_UI_GESTURE_BEGIN) reset();
        event.gesture = 0;
        event.centerDip = {};
        event.translationDip = {};
        event.scale = 1;
        event.rotationRad = 0;
        if (!std::isfinite(slopDip) || slopDip < 0 || !validFrame(event)) return reject();

        const auto* contacts = static_cast<const MmsUiContactV1*>(event.contacts.data);
        const bool pair = event.contacts.count == 2;
        const bool rebase = event.contacts.count != count_;
        const bool ending = event.phase == MMS_UI_GESTURE_END;
        const Point first = contacts[0].localDip;
        event.centerDip = first;
        if (pair) {
            if (!(allowed & (MMS_UI_GESTURE_PAN | MMS_UI_GESTURE_PINCH | MMS_UI_GESTURE_ROTATE)))
                return reject();
            const Point second = contacts[1].localDip;
            event.centerDip = {first.x * 0.5 + second.x * 0.5, first.y * 0.5 + second.y * 0.5};
        }
        if (rebase) {
            // A second contact starts navigation from the current view. Never
            // carry a pending tap or a previous drag into the pair.
            count_ = event.contacts.count;
            ids_[0] = contacts[0].contactId;
            if (pair) ids_[1] = contacts[1].contactId;
            origin_ = event.centerDip;
            startUs_ = event.timeUs;
            recognized_ = 0;
        }
        lastUs_ = event.timeUs;
        // Both touchpad contacts point at the cursor. Windows has already
        // resolved movement thresholds and scaling in device coordinates.
        if (event.source == MMS_UI_GESTURE_SOURCE_TOUCHPAD) {
            if (!std::isfinite(padTranslationDip.x) || !std::isfinite(padTranslationDip.y) ||
                !std::isfinite(padScale) || padScale <= 0) return reject();
            if (pair) {
                if (padTranslationDip.x || padTranslationDip.y) recognized_ |= MMS_UI_GESTURE_PAN;
                if (padScale != 1) recognized_ |= MMS_UI_GESTURE_PINCH;
                event.gesture = recognized_ & allowed;
                if (event.gesture & MMS_UI_GESTURE_PAN) event.translationDip = padTranslationDip;
                if (event.gesture & MMS_UI_GESTURE_PINCH) event.scale = padScale;
            }
            if (ending) reset();
            return !ending || event.gesture != 0;
        }
        const Point offset{event.centerDip.x - origin_.x, event.centerDip.y - origin_.y};
        const double travel = std::hypot(offset.x, offset.y);
        if (!std::isfinite(travel)) return reject();
        if (pair) {
            if (travel > slopDip) recognized_ |= MMS_UI_GESTURE_PAN;
            const Point second = contacts[1].localDip;
            if (!transform(event, {second.x - first.x, second.y - first.y}, allowed, slopDip))
                return reject();
        } else if (travel > slopDip) {
            recognized_ = MMS_UI_GESTURE_DRAG;
        } else if (ending && !recognized_) {
            recognized_ = lastUs_ - startUs_ >= holdUs ? MMS_UI_GESTURE_LONG_PRESS : MMS_UI_GESTURE_TAP;
        }
        // Latch movement even if not bound. Returning to the origin cannot
        // turn an unhandled drag into a tap or long press.
        event.gesture = recognized_ & allowed;
        if (event.gesture & (MMS_UI_GESTURE_DRAG | MMS_UI_GESTURE_PAN)) event.translationDip = offset;
        if (!ending) return true;
        reset();
        return event.gesture != 0;
    }

private:
    using Point = MmsUiGeometryPointV1;

    bool reject() noexcept {
        reset();
        return false;
    }

    bool validFrame(const MmsUiGestureEventV1& event) const noexcept {
        const auto& span = event.contacts;
        if (!span.data || !span.count || span.count > 2 || span.count < count_ ||
            span.recordVersion != 1 || span.stride != sizeof(MmsUiContactV1) || event.timeUs < lastUs_)
            return false;
        if (!count_) {
            if (event.phase != MMS_UI_GESTURE_BEGIN) return false;
        } else if (event.phase != MMS_UI_GESTURE_UPDATE && event.phase != MMS_UI_GESTURE_END) {
            return false;
        }
        const auto* contacts = static_cast<const MmsUiContactV1*>(span.data);
        bool released = false;
        for (uint64_t i = 0; i < span.count; ++i) {
            const auto& c = contacts[i];
            if (!c.contactId || (i && c.contactId == contacts[0].contactId) ||
                !std::isfinite(c.localDip.x) || !std::isfinite(c.localDip.y))
                return false;
            if (i >= count_) {
                if (c.phase != MMS_UI_CONTACT_DOWN) return false;
            } else {
                if (c.contactId != ids_[i]) return false;
                if (c.phase == MMS_UI_CONTACT_UP) released = true;
                else if (c.phase != MMS_UI_CONTACT_MOVE && c.phase != MMS_UI_CONTACT_STATIONARY) return false;
            }
        }
        return released == (event.phase == MMS_UI_GESTURE_END);
    }

    bool transform(MmsUiGestureEventV1& event, Point axis, uint32_t allowed, double slopDip) noexcept {
        if (!(allowed & (MMS_UI_GESTURE_PINCH | MMS_UI_GESTURE_ROTATE))) return true;
        const double span = std::hypot(axis.x, axis.y);
        if (!std::isfinite(span)) return false;
        if (!baseSpan_) {
            if (span <= slopDip) return true;
            baseSpan_ = span;
        }
        if ((allowed & MMS_UI_GESTURE_PINCH) && span > 0) {
            scale_ = span / baseSpan_;
            if (!std::isfinite(scale_) || scale_ <= 0) return false;
            if (std::abs(span - baseSpan_) > slopDip) recognized_ |= MMS_UI_GESTURE_PINCH;
        }
        if (allowed & MMS_UI_GESTURE_ROTATE) {
            // Local Y points down. Unwrap across +/-pi, but don't infer a
            // half turn when the contacts overlap and separate again.
            if (span > slopDip) {
                constexpr double turn = 6.28318530717958647692;
                const double angle = std::atan2(axis.y, axis.x);
                if (haveAngle_) rotation_ += std::remainder(angle - lastAngle_, turn);
                lastAngle_ = angle;
                if (!std::isfinite(rotation_)) return false;
                if (std::abs(rotation_) * (baseSpan_ * 0.5) > slopDip) recognized_ |= MMS_UI_GESTURE_ROTATE;
            }
            haveAngle_ = span > slopDip;
        }
        if (recognized_ & MMS_UI_GESTURE_PINCH) event.scale = scale_;
        if (recognized_ & MMS_UI_GESTURE_ROTATE) event.rotationRad = rotation_;
        return true;
    }

    Point origin_{};
    uint64_t ids_[2]{}, count_ = 0, startUs_ = 0, lastUs_ = 0;
    double baseSpan_ = 0, scale_ = 1, lastAngle_ = 0, rotation_ = 0;
    uint32_t recognized_ = 0;
    bool haveAngle_ = false;
};

} // namespace mms_gesture
