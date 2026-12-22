// Feed NInput in memory. No global input injection, cursor motion or window
// activation. NInput uses a live PT_TOUCHPAD device to interpret coordinates.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "ui_touchpad_context.hpp"
#include "ui_touchpad_device.hpp"
#include <cstdio>
#include <type_traits>

namespace {
using mms_gesture::TouchpadContext;
static_assert(!std::is_copy_constructible_v<TouchpadContext>);
static_assert(!std::is_copy_assignable_v<TouchpadContext>);

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); return 1; \
} } while (false)

int Skip(const char* reason) {
    std::printf("SKIP precision touchpad replay: %s\n", reason);
    return 77;
}

enum class Motion { right, left, down, expand, squeeze };

int Replay(TouchpadContext& context, HANDLE device, Motion motion, double& x, double& y, double& zoom) {
    context.reset();
    POINTER_TOUCH_INFO samples[2]{};
    for (int step = 0; step <= 11; ++step) {
        const int offset = 90 * (step == 11 ? 10 : step);
        for (int i = 0; i < 2; ++i) {
            auto& p = samples[i].pointerInfo;
            p.pointerType = PT_TOUCHPAD;
            p.pointerId = i + 1;
            p.frameId = step + 2;
            p.historyCount = 1;
            p.dwTime = 100 + 10 * step;
            p.sourceDevice = device;
            p.pointerFlags = POINTER_FLAG_CONFIDENCE | (step == 11 ? POINTER_FLAG_UP :
                POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT |
                (step == 0 ? POINTER_FLAG_NEW | POINTER_FLAG_DOWN : POINTER_FLAG_UPDATE));
            // Touchpad pixels are the fixed screen anchor, even on a pinch.
            p.ptPixelLocationRaw = p.ptPixelLocation = {400, 400};
            POINT pt{3000 + i * 4000, 3000};
            switch (motion) {
            case Motion::right: pt.x += offset; break;
            case Motion::left: pt.x -= offset; break;
            case Motion::down: pt.y += offset; break;
            case Motion::expand: pt.x += i ? offset : -offset; break;
            case Motion::squeeze: pt.x += i ? -offset : offset; break;
            }
            p.ptHimetricLocation = p.ptHimetricLocationRaw = pt;
        }
        // Exercise both simultaneous and staggered contact transitions.
        const bool staggered = motion == Motion::left || motion == Motion::squeeze;
        if (staggered && step == 0) {
            auto first = samples[0];
            --first.pointerInfo.frameId;
            first.pointerInfo.dwTime -= 10;
            CHECK(context.update(&first, 1, x, y, zoom));
            CHECK(x == 0 && y == 0 && zoom == 1);
            samples[0].pointerInfo.pointerFlags = POINTER_FLAG_CONFIDENCE | POINTER_FLAG_INRANGE |
                POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE;
        }
        if (staggered && step == 11)
            samples[1].pointerInfo.pointerFlags = POINTER_FLAG_CONFIDENCE | POINTER_FLAG_INRANGE |
                POINTER_FLAG_INCONTACT | POINTER_FLAG_UPDATE;
        const double oldX = x, oldY = y, oldZoom = zoom;
        CHECK(context.update(samples, 2, x, y, zoom));
        if (staggered && step == 11) {
            auto& last = samples[1].pointerInfo;
            ++last.frameId;
            last.dwTime += 10;
            last.pointerFlags = POINTER_FLAG_CONFIDENCE | POINTER_FLAG_UP;
            CHECK(context.update(samples + 1, 1, x, y, zoom));
        }
        if (step == 0) CHECK(x == 0 && y == 0 && zoom == 1);
        if (step == 11) CHECK(x == oldX && y == oldY && zoom == oldZoom);
    }
    std::printf("motion %d: x=%.3f y=%.3f scale=%.4f\n", int(motion), x, y, zoom);
    return 0;
}
} // namespace

int main() {
    TouchpadContext context;
    double x = 6, y = 7, zoom = 8;
    POINTER_TOUCH_INFO bad[2]{};
    CHECK(!context.update(nullptr, 1, x, y, zoom));
    CHECK(!context.update(bad, 0, x, y, zoom));
    CHECK(!context.update(bad, 3, x, y, zoom));
    bad[0].pointerInfo.pointerType = PT_TOUCH;
    CHECK(!context.update(bad, 1, x, y, zoom));
    CHECK(x == 6 && y == 7 && zoom == 8);
    if (!TouchpadContext::supported()) return Skip("NInput touchpad API unavailable");
    const auto device = gesture_fixture::FindTouchpad();
    if (!device) return Skip("no two-contact precision touchpad");
    TOUCHPAD_PARAMETERS_V1 settings{};
    settings.versionNumber = TOUCHPAD_PARAMETERS_VERSION_1;
    constexpr UINT getTouchpadParameters = 0x00AE; // SPI_GETTOUCHPADPARAMETERS
    if (!SystemParametersInfoW(getTouchpadParameters, sizeof settings, &settings, 0) ||
        !settings.touchpadActive || (!settings.panEnabled && !settings.zoomEnabled))
        return Skip("touchpad navigation disabled or settings unavailable");
    if (settings.panEnabled) {
        CHECK(!Replay(context, device, Motion::right, x, y, zoom));
        CHECK(std::abs(x) > 1 && std::abs(y) < .01 && std::abs(zoom - 1) < .001);
        const double right = x;
        CHECK(!Replay(context, device, Motion::left, x, y, zoom));
        CHECK(x * right < 0 && std::abs(y) < .01 && std::abs(zoom - 1) < .001);
        CHECK(!Replay(context, device, Motion::down, x, y, zoom));
        CHECK(y * right > 0 && std::abs(x) < .01 && std::abs(zoom - 1) < .001);
    }
    if (settings.zoomEnabled) {
        CHECK(!Replay(context, device, Motion::expand, x, y, zoom));
        CHECK(zoom > 1 && std::abs(x) < .01 && std::abs(y) < .01);
        CHECK(!Replay(context, device, Motion::squeeze, x, y, zoom));
        CHECK(zoom < 1 && std::abs(x) < .01 && std::abs(y) < .01);
    }
    std::printf("PASS NInput touchpad replay, pan=%d pinch=%d reverse=%d\n",
                !!settings.panEnabled, !!settings.zoomEnabled, !!settings.scrollDirectionReversed);
    return 0;
}
