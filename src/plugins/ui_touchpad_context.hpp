#pragma once

#include <windows.h>
#include <InteractionContext.h>
#include <cmath>
#include <memory>
#include <new>

namespace mms_gesture {

// One UI-thread context per precision touchpad sequence. The cursor stays
// fixed during the gesture. NInput uses the device coordinates and settings
// to turn the contacts into a cumulative screen-space transform.
class TouchpadContext final {
    struct Api {
        // SDK 26100 lacks the declaration. Some supported builds export
        // ProcessPointerFramesInteractionContext2 only by documented ordinal.
        using Process = HRESULT (WINAPI *)(HINTERACTIONCONTEXT, UINT32, UINT32, const POINTER_TYPE_INFO*);
        HMODULE module = LoadLibraryExW(L"ninput.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        decltype(&CreateInteractionContext) create{};
        decltype(&DestroyInteractionContext) destroy{};
        decltype(&RegisterOutputCallbackInteractionContext) listen{};
        decltype(&SetInteractionConfigurationInteractionContext) configure{};
        decltype(&SetPropertyInteractionContext) property{};
        Process process{};

        Api() noexcept {
            if (!module) return;
            create = reinterpret_cast<decltype(create)>(GetProcAddress(module, "CreateInteractionContext"));
            destroy = reinterpret_cast<decltype(destroy)>(GetProcAddress(module, "DestroyInteractionContext"));
            listen = reinterpret_cast<decltype(listen)>(GetProcAddress(module, "RegisterOutputCallbackInteractionContext"));
            configure = reinterpret_cast<decltype(configure)>(GetProcAddress(module, "SetInteractionConfigurationInteractionContext"));
            property = reinterpret_cast<decltype(property)>(GetProcAddress(module, "SetPropertyInteractionContext"));
            process = reinterpret_cast<Process>(GetProcAddress(module, "ProcessPointerFramesInteractionContext2"));
            if (!process) process = reinterpret_cast<Process>(GetProcAddress(module, MAKEINTRESOURCEA(2507)));
        }
        ~Api() { if (module) FreeLibrary(module); }
    };
    static const Api& api() noexcept {
        static const Api functions;
        return functions;
    }
    HINTERACTIONCONTEXT context_{};
    // Lazily allocate only for coalesced input. Reuse across strokes.
    static constexpr UINT32 maxFrames = 128;
    struct History {
        POINTER_TOUCH_INFO samples[maxFrames * 2];
        POINTER_TYPE_INFO packets[maxFrames * 2];
    };
    std::unique_ptr<History> history_;
    double x_{}, y_{}, zoom_{1};
    bool failed_{};

    static void CALLBACK receive(void* user, const INTERACTION_CONTEXT_OUTPUT* out) noexcept {
        auto& self = *static_cast<TouchpadContext*>(user);
        if (!out || out->interactionId != INTERACTION_ID_MANIPULATION || out->inputType != PT_TOUCHPAD ||
            (out->interactionFlags & INTERACTION_FLAG_CANCEL)) {
            self.failed_ = true;
            return;
        }
        const auto& value = out->arguments.manipulation.cumulative;
        if (!std::isfinite(value.translationX) || !std::isfinite(value.translationY) ||
            !std::isfinite(value.scale) || value.scale <= 0) {
            self.failed_ = true;
            return;
        }
        self.x_ = value.translationX;
        self.y_ = value.translationY;
        self.zoom_ = value.scale;
    }

    bool start() noexcept {
        const auto& a = api();
        const INTERACTION_CONTEXT_CONFIGURATION config{
            INTERACTION_ID_MANIPULATION,
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_X |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_TRANSLATION_Y |
            INTERACTION_CONFIGURATION_FLAG_MANIPULATION_SCALING};
        return supported() && SUCCEEDED(a.create(&context_)) && context_ &&
               SUCCEEDED(a.listen(context_, receive, this)) &&
               SUCCEEDED(a.configure(context_, 1, &config)) &&
               SUCCEEDED(a.property(context_, INTERACTION_CONTEXT_PROPERTY_MEASUREMENT_UNITS, 1)) &&
               SUCCEEDED(a.property(context_, INTERACTION_CONTEXT_PROPERTY_FILTER_POINTERS, FALSE));
    }

public:
    using ReadHistory = BOOL (WINAPI *)(UINT32, UINT32*, UINT32*, POINTER_TOUCH_INFO*);
    TouchpadContext() noexcept = default;
    TouchpadContext(const TouchpadContext&) = delete;
    TouchpadContext& operator=(const TouchpadContext&) = delete;
    ~TouchpadContext() { reset(); }

    static bool supported() noexcept {
        const auto& a = api();
        return a.create && a.destroy && a.listen && a.configure && a.property && a.process;
    }
    void reset() noexcept {
        if (context_) api().destroy(context_);
        context_ = nullptr;
        x_ = y_ = 0;
        zoom_ = 1;
        failed_ = false;
    }

    // The caller owns frame de-duplication and resets at each stream boundary.
    // Unrecognized initial frames still succeed with the identity transform.
    bool update(const POINTER_TOUCH_INFO* samples, UINT32 count, double& x, double& y, double& zoom,
                UINT32 id = 0, ReadHistory read = nullptr) noexcept {
        if (!samples || !count || count > 2) return false;
        POINTER_TYPE_INFO frame[2]{};
        auto* packets = frame;
        UINT32 rows = 1;
        // Windows returns the newest row first, which is also the order
        // expected by ProcessPointerFramesInteractionContext2. The first
        // movement can span most of a short slide if older rows are lost.
        if (id && read && (samples[0].pointerInfo.historyCount > 1 ||
                (count == 2 && samples[1].pointerInfo.historyCount > 1))) {
            if (!history_) history_.reset(new (std::nothrow) History{});
            UINT32 entries = maxFrames, columns = count;
            if (history_ && read(id, &entries, &columns, history_->samples) && entries > 1 && columns == count &&
                history_->samples[0].pointerInfo.frameId == samples[0].pointerInfo.frameId &&
                history_->samples[0].pointerInfo.sourceDevice == samples[0].pointerInfo.sourceDevice &&
                history_->samples[0].pointerInfo.hwndTarget == samples[0].pointerInfo.hwndTarget) {
                rows = entries < maxFrames ? entries : maxFrames;
                // Use the exact row already validated by the router.
                for (UINT32 i = 0; i < count; ++i) history_->samples[i] = samples[i];
                samples = history_->samples;
                packets = history_->packets;
            }
        }
        const auto& first = samples[0].pointerInfo;
        for (UINT32 i = 0; i < rows * count; ++i) {
            const auto& p = samples[i].pointerInfo;
            const auto& row = samples[i - i % count].pointerInfo;
            if (p.pointerType != PT_TOUCHPAD || !p.sourceDevice || p.sourceDevice != first.sourceDevice ||
                p.hwndTarget != first.hwndTarget || p.frameId != row.frameId || (i % count && p.pointerId == row.pointerId) ||
                (p.pointerId != first.pointerId && (count == 1 || p.pointerId != samples[1].pointerInfo.pointerId)) ||
                (p.pointerFlags & (POINTER_FLAG_CANCELED | POINTER_FLAG_CAPTURECHANGED))) return false;
            packets[i].type = PT_TOUCHPAD;
            packets[i].touchInfo = samples[i];
        }
        if ((!context_ && !start()) || FAILED(api().process(context_, rows, count, packets)) || failed_) {
            reset();
            return false;
        }
        x = x_;
        y = y_;
        zoom = zoom_;
        return true;
    }
};

} // namespace mms_gesture
