#pragma once
#include "ui_registry.hpp"
#include "ui_curve_options.hpp"
#include <cmath>
#include <cstring>
#include <variant>

namespace mikumikustudio::plugins {

// A command may change the editor or edit the current interval, never both.
// No window handle, plugin-owned data or callback survives the invocation.
class CurveParameterCommands {
    using Source = MmsUiCurveParametersV1;
    using Point = MmsUiGeometryPointV1;
    using Settings = MmsUiCurveSettingsV1;
    using Options = MmsUiCurveOptionsV1;
    struct Request {
        UiClient* owner;
        Source source;
        unsigned handle;
        Point requested, effective;
    };
    struct SettingsRequest {
        UiClient* owner;
        Settings source;
        Options options;
    };
    std::variant<std::monostate, Request, SettingsRequest> pending_;
    bool reading_ = false;
    UiClient* validating_ = nullptr;
    struct Guard {
        bool& active;
        UiClient*& owner;
        Guard(bool& flag, UiClient*& current, UiClient& client) : active(flag), owner(current) {
            active = true;
            owner = &client;
        }
        ~Guard() { owner = nullptr; active = false; }
    };
    static MmsResult Access(const UiClient& c) noexcept {
        if (!c.curveParametersAllowed || !c.curveEditAllowed) return MMS_E_UNSUPPORTED;
        return c.stopping || !c.inputActive ? MMS_E_NOT_READY : MMS_OK;
    }
    static MmsResult SettingsAccess(const UiClient& c) noexcept {
        if (!c.curveSettingsAllowed) return MMS_E_UNSUPPORTED;
        return c.stopping || !c.inputActive ? MMS_E_NOT_READY : MMS_OK;
    }
    MmsResult CaptureSettings(UiClient& c, Settings& s) const {
        if (auto r = SettingsAccess(c)) return r;
        if (!readSettings) return MMS_E_UNSUPPORTED;
        const auto epoch = c.registry->Refresh().ProjectEpoch();
        s = {Header<Settings>(), epoch};
        if (auto r = readSettings(s)) return r;
        if (validating_ != &c) return MMS_E_STALE;
        if (auto r = SettingsAccess(c)) return r;
        if (epoch != s.projectEpoch || epoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
        if (!Valid(&s) || s.h.size != sizeof(s) || !epoch || !s.settingsRevision ||
            !ValidCurveOptions(s.kind, s.options) || s.axisMask != ChannelAxes(s.kind, s.options.channel).Mask() ||
            (s.kind == MMS_TIMELINE_CAMERA ? (s.ownerSlot != UINT32_MAX || s.boneIndex != UINT32_MAX)
                                           : s.ownerSlot == UINT32_MAX)) return MMS_E_FAILED;
        return MMS_OK;
    }
    MmsResult Resolve(const SettingsRequest& request) const {
        Settings live{};
        if (auto r = CaptureSettings(*request.owner, live)) return r;
        if (std::memcmp(&live, &request.source, sizeof(live))) return MMS_E_STALE;
        return ValidCurveOptions(live.kind, request.options) ? MMS_OK : MMS_E_ARGUMENT;
    }
    static bool InRange(const Source& s, Point p) noexcept {
        return std::isfinite(p.x) && std::isfinite(p.y) && p.x >= s.xMin && p.x <= s.xMax &&
            (s.mode != MMS_UI_CURVE_RATE ||
             (p.y >= 0 && p.y <= 127 && std::trunc(p.x) == p.x && std::trunc(p.y) == p.y));
    }
    MmsResult Capture(UiClient& c, Source& s, CurveRead mode) const {
        if (auto r = Access(c)) return r;
        if (!read) return MMS_E_UNSUPPORTED;
        const auto epoch = c.registry->Refresh().ProjectEpoch();
        s = {Header<Source>(), epoch};
        if (auto r = read(s, mode)) return r;
        if (validating_ != &c) return MMS_E_STALE;
        if (auto r = Access(c)) return r;
        if (epoch != s.projectEpoch || epoch != c.registry->Refresh().ProjectEpoch()) return MMS_E_STALE;
        constexpr unsigned editable = MMS_UI_CURVE_EDITABLE | MMS_UI_CURVE_CONTROLS;
        if ((s.flags & editable) != editable || (s.flags & (MMS_UI_CURVE_PREVIEW | MMS_UI_CURVE_STEP)))
            return MMS_E_NOT_READY;
        const bool rate = s.mode == MMS_UI_CURVE_RATE;
        constexpr unsigned blocked = MMS_UI_CURVE_FIRST_BLOCKED | MMS_UI_CURVE_SECOND_BLOCKED;
        const auto rateFlags = MMS_UI_CURVE_LINKED | ((s.flags & MMS_UI_CURVE_LINKED) ? blocked : 0u);
        if (!Valid(&s) || !s.curveRevision || !epoch ||
            (!rate && s.mode != MMS_UI_CURVE_VALUE) ||
            (s.kind != MMS_TIMELINE_CAMERA && s.kind != MMS_TIMELINE_BONE) ||
            (s.flags & ~(editable | (rate ? rateFlags : MMS_UI_CURVE_LINEAR))) ||
            (rate && (!s.selectedCount || s.xMin != 0 || s.xMax != 127 || s.yMin != 0 || s.yMax != 127)) ||
            !std::isfinite(s.xMax - s.xMin) || !std::isfinite(s.yMax - s.yMin) ||
            s.xMin >= s.xMax || s.yMin >= s.yMax ||
            !std::isfinite(s.startValue) || !std::isfinite(s.endValue)) return MMS_E_FAILED;
        for (unsigned i = 0; i < 2; ++i)
            if (!InRange(s, s.controls[i]) || !(s.weights[i] >= 0 && s.weights[i] <= 1)) return MMS_E_FAILED;
        return MMS_OK;
    }
    MmsResult Resolve(Request& request, CurveRead mode) const {
        if (!preview) return MMS_E_UNSUPPORTED;
        Source live{};
        if (auto r = Capture(*request.owner, live, mode)) return r;
        // All 160 bytes are initialized value fields, including the original
        // weights. Large absolute frame numbers can hide weight changes.
        if (std::memcmp(&live, &request.source, sizeof(live))) return MMS_E_STALE;
        if (!InRange(live, request.requested)) return MMS_E_ARGUMENT;
        if (live.flags & (request.handle == MMS_UI_CURVE_FIRST ? MMS_UI_CURVE_FIRST_BLOCKED :
                                                                MMS_UI_CURVE_SECOND_BLOCKED))
            return MMS_E_UNSUPPORTED;
        if (auto r = preview(live, request.handle, request.requested, request.effective)) return r;
        if (validating_ != request.owner) return MMS_E_STALE;
        return InRange(live, request.effective) ? MMS_OK : MMS_E_FAILED;
    }
    bool Available(UiClient& c) const {
        const auto& input = c.registry->Input();
        return !GetCapture() && !input.Active() && gate && gate() && validating_ == &c;
    }
public:
    CurveParameterReader read;
    CurveParameterPreview preview;
    CurveParameterCommit commit;
    CurveSettingsReader readSettings;
    CurveSettingsCommit commitSettings;
    std::function<bool()> gate;
    bool Reading() const noexcept { return reading_; }
    bool Pending() const noexcept { return pending_.index() != 0; }
    void Retire(UiClient& c) noexcept {
        // During either provider read the request lives on the stack, not
        // in the pending slot. Retirement also revokes that in-flight check.
        if (validating_ == &c) validating_ = nullptr;
        if (auto* p = std::get_if<Request>(&pending_); p && p->owner == &c) p->owner = nullptr;
        if (auto* p = std::get_if<SettingsRequest>(&pending_); p && p->owner == &c) p->owner = nullptr;
    }
    MmsResult ReadSettings(UiClient& c, Settings* out) {
        if (auto r = SettingsAccess(c)) return r;
        if (!Valid(out)) return MMS_E_ARGUMENT;
        auto& router = c.registry->Input();
        if (router.Busy() || router.Completing()) return MMS_E_BUSY;
        Guard guard(reading_, validating_, c);
        Settings live{};
        if (auto r = CaptureSettings(c, live)) return r;
        *out = live;
        return MMS_OK;
    }
    MmsResult ApplySettings(UiClient& c, const Settings* source, const Options* options) {
        if (auto r = SettingsAccess(c)) return r;
        if (!Valid(source) || !options) return MMS_E_ARGUMENT;
        if (c.registry->CommandOwner() != &c) return MMS_E_NOT_READY;
        if (Pending()) return MMS_E_CONFLICT;
        if (!commitSettings) return MMS_E_UNSUPPORTED;
        auto& router = c.registry->Input();
        if (router.Busy() || router.Completing()) return MMS_E_BUSY;
        Guard guard(reading_, validating_, c);
        if (!Available(c)) return MMS_E_BUSY;
        const SettingsRequest request{&c, *source, *options};
        if (auto r = Resolve(request)) return r;
        if (c.registry->CommandOwner() != &c || !Available(c)) return MMS_E_BUSY;
        pending_ = request;
        return MMS_OK;
    }
    MmsResult Read(UiClient& c, Source* out, bool panelPress = false) {
        if (auto r = Access(c)) return r;
        if (!Valid(out)) return MMS_E_ARGUMENT;
        auto& router = c.registry->Input();
        if (reading_ || (!panelPress && router.Busy()) || router.Completing()) return MMS_E_BUSY;
        Guard guard(reading_, validating_, c);
        Source live{};
        if (auto r = Capture(c, live, CurveRead::Selection)) return r;
        *out = live;
        return MMS_OK;
    }
    MmsResult Evaluate(UiClient& c, const Source* source, unsigned handle, const Point* point,
                       Point* out, bool apply, bool panelPreview = false) {
        if (auto r = Access(c)) return r;
        if (!Valid(source) || !point || (!apply && !out) ||
            (handle != MMS_UI_CURVE_FIRST && handle != MMS_UI_CURVE_SECOND)) return MMS_E_ARGUMENT;
        if (apply) {
            if (c.registry->CommandOwner() != &c) return MMS_E_NOT_READY;
            if (Pending()) return MMS_E_CONFLICT;
            if (!commit) return MMS_E_UNSUPPORTED;
        }
        auto& router = c.registry->Input();
        if (reading_ || ((apply || !panelPreview) && router.Busy()) || router.Completing()) return MMS_E_BUSY;
        Guard guard(reading_, validating_, c);
        if (apply && !Available(c)) return MMS_E_BUSY;
        Request request{&c, *source, handle, *point, {}};
        // A new edit must reject a silent selection replacement before
        // queueing. High-frequency previews use the published snapshot.
        if (auto r = Resolve(request, apply ? CurveRead::Selection : CurveRead::Published)) return r;
        if (apply) {
            if (c.registry->CommandOwner() != &c || !Available(c)) return MMS_E_BUSY;
            pending_ = request;
        } else *out = request.effective;
        return MMS_OK;
    }
    MmsResult Finish(UiClient& c, MmsResult result, bool& completing) noexcept {
        if (!Pending()) return result;
        auto queued = pending_;
        pending_ = std::monostate{};
        if (result) return result;
        if (c.registry->InCallback() || completing || reading_) return MMS_E_STALE;
        Guard guard(completing, validating_, c);
        return Boundary([&]() -> MmsResult {
            if (const auto* settings = std::get_if<SettingsRequest>(&queued)) {
                if (settings->owner != &c || !commitSettings) return MMS_E_STALE;
                if (!Available(c)) return MMS_E_BUSY;
                if (auto r = Resolve(*settings)) return r;
                if (!Available(c)) return MMS_E_BUSY;
                return commitSettings(settings->source, settings->options);
            }
            auto& request = std::get<Request>(queued);
            if (request.owner != &c || !commit) return MMS_E_STALE;
            if (!Available(c)) return MMS_E_BUSY;
            const auto expected = request.effective;
            // The writer rechecks the actual selection after callback exit.
            if (auto r = Resolve(request, CurveRead::Published)) return r;
            if (expected.x != request.effective.x || expected.y != request.effective.y) return MMS_E_STALE;
            if (!Available(c)) return MMS_E_BUSY;
            return commit(request.source, request.handle, request.requested, request.effective);
        });
    }
};
}
