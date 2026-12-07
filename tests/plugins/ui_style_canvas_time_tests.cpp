#include "../../src/plugins/manager.hpp"
#include <mms/ui_style.h>
#include <mms/ui_canvas.h>
#include <mms/animation_time.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace mikumikustudio {
bool D3D12NativeAvailable() { return false; }
}

namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

MmsString S(const char* text) { return {text, std::strlen(text)}; }

struct ProbePlugin {
    MmsHostV1 host{};
    MmsUiStyleApiV1 style{};
    MmsUiCanvasApiV1 canvas{};
    MmsAnimationTimeApiV1 animTime{};
};

ProbePlugin* activeProbe = nullptr;

MmsResult MMS_CALL ProbeCreate(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    auto* p = new ProbePlugin();
    p->host = *host;
    activeProbe = p;
    *out = p;
    return MMS_OK;
}
MmsResult MMS_CALL ProbeStart(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (p->host.queryService(p->host.context, S("mms.ui.style"), 1, 0, sizeof(p->style), &p->style) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S("mms.ui.canvas"), 1, 0, sizeof(p->canvas), &p->canvas) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S("mms.animation.time"), 1, 0, sizeof(p->animTime), &p->animTime) != MMS_OK) return MMS_E_FAILED;
    return MMS_OK;
}
void MMS_CALL ProbeOnEvent(void*, const MmsEventV1*) {}
MmsResult MMS_CALL ProbeStop(void*) { return MMS_OK; }
void MMS_CALL ProbeDestroy(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (activeProbe == p) activeProbe = nullptr;
    delete p;
}
}  // namespace

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(MmsPluginApiV1)) return MMS_E_ARGUMENT;
    *out = {plugins::Header<MmsPluginApiV1>(), &ProbeCreate, &ProbeStart, &ProbeOnEvent, &ProbeStop, &ProbeDestroy};
    return MMS_OK;
}

int main() {
    try {
        const auto exe = GetModuleHandleW(nullptr);
        CHECK(exe != nullptr);
        wchar_t buf[32768]{};
        const auto len = GetModuleFileNameW(exe, buf, 32768);
        CHECK(len > 0 && len < 32768);
        const auto scratch = fs::path(buf).parent_path() /
            (L"ui-style-canvas-time-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(scratch);

        plugins::Manager manager(scratch, [](const std::string&) {});
        CHECK(manager.AttachInternalPlugin(exe, "org.example.style-canvas-time") == MMS_OK);
        CHECK(activeProbe != nullptr);
        auto& p = *activeProbe;

        // 1. mms.ui.style 1.0
        MmsUiStyleMetricsV1 metrics{}; metrics.h = plugins::Header<MmsUiStyleMetricsV1>();
        CHECK(p.style.getMetrics(p.style.context, &metrics) == MMS_OK);
        CHECK(metrics.dpi >= 48 && metrics.scalePercent >= 50 && metrics.baseFontDip > 0.0f && metrics.rowHeightDip > 0.0f);

        MmsUiPaletteV1 palette{}; palette.h = plugins::Header<MmsUiPaletteV1>();
        CHECK(p.style.getPalette(p.style.context, &palette) == MMS_OK);
        CHECK((palette.windowBg >> 24) == 0xFFu && (palette.textPrimary >> 24) == 0xFFu && (palette.accent >> 24) == 0xFFu);

        float px = 0.0f, dip = 0.0f;
        CHECK(p.style.dipToPx(p.style.context, 24.0f, &px) == MMS_OK && px > 0.0f);
        CHECK(p.style.pxToDip(p.style.context, px, &dip) == MMS_OK && std::fabs(dip - 24.0f) < 1e-3f);
        CHECK(p.style.dipToPx(p.style.context, std::numeric_limits<float>::quiet_NaN(), &px) == MMS_E_ARGUMENT);

        // 2. mms.ui.canvas 1.0
        MmsUiCanvasDescV1 cdesc{plugins::Header<MmsUiCanvasDescV1>(), 32u, 24u, 96u, 0u};
        MmsHandle ch = 0;
        CHECK(p.canvas.create(p.canvas.context, &cdesc, &ch) == MMS_OK && ch != 0);
        // Reject oversized canvas
        MmsUiCanvasDescV1 huge{plugins::Header<MmsUiCanvasDescV1>(), 8192u, 8192u, 96u, 0u};
        MmsHandle bad = 0;
        CHECK(p.canvas.create(p.canvas.context, &huge, &bad) == MMS_E_ARGUMENT && bad == 0);

        // Clear to opaque black (0xFF000000), push clip [4,4,10,10], fill red [0,0,32,24]
        CHECK(p.canvas.clear(p.canvas.context, ch, 0xFF000000u) == MMS_OK);
        MmsUiCanvasRectV1 clip{4.0f, 4.0f, 10.0f, 10.0f};
        MmsUiCanvasRectV1 full{0.0f, 0.0f, 32.0f, 24.0f};
        CHECK(p.canvas.pushClip(p.canvas.context, ch, &clip) == MMS_OK);
        CHECK(p.canvas.fillRect(p.canvas.context, ch, &full, 0xFF0000FFu) == MMS_OK); // RGBA red = R=0xFF, G=0, B=0, A=0xFF

        uint32_t hit = 99u;
        CHECK(p.canvas.hitTestRect(p.canvas.context, ch, &full, 6.0f, 6.0f, &hit) == MMS_OK && hit == 1u);
        CHECK(p.canvas.hitTestRect(p.canvas.context, ch, &full, 1.0f, 1.0f, &hit) == MMS_OK && hit == 0u);
        CHECK(p.canvas.popClip(p.canvas.context, ch) == MMS_OK);
        CHECK(p.canvas.popClip(p.canvas.context, ch) == MMS_E_STALE);

        // Stroke green border and draw blue diagonal pixel
        MmsUiCanvasRectV1 box{20.0f, 2.0f, 8.0f, 8.0f};
        CHECK(p.canvas.strokeRect(p.canvas.context, ch, &box, 1.0f, 0xFF00FF00u) == MMS_OK);
        CHECK(p.canvas.drawLine(p.canvas.context, ch, 0.0f, 0.0f, 3.0f, 0.0f, 0xFFFF0000u) == MMS_OK); // RGBA blue = B=0xFF

        MmsUiCanvasPixelsV1 pxView{}; pxView.h = plugins::Header<MmsUiCanvasPixelsV1>();
        CHECK(p.canvas.acquirePixels(p.canvas.context, ch, &pxView) == MMS_OK);
        CHECK(pxView.width == 32u && pxView.height == 24u && pxView.strideBytes == 128u && pxView.data != nullptr);
        // Destroy must fail while leased
        CHECK(p.canvas.destroy(p.canvas.context, ch) == MMS_E_BUSY);
        // Verify pixel (0,0) is blue (BGRA: B=255, G=0, R=0, A=255)
        CHECK(pxView.data[0] == 255u && pxView.data[1] == 0u && pxView.data[2] == 0u && pxView.data[3] == 255u);
        // Verify pixel (6,6) is red (BGRA: B=0, G=0, R=255, A=255)
        const uint8_t* p66 = pxView.data + 6u * pxView.strideBytes + 6u * 4u;
        CHECK(p66[0] == 0u && p66[1] == 0u && p66[2] == 255u && p66[3] == 255u);
        // Verify pixel (1,1) remained cleared black
        const uint8_t* p11 = pxView.data + 1u * pxView.strideBytes + 1u * 4u;
        CHECK(p11[0] == 0u && p11[1] == 0u && p11[2] == 0u && p11[3] == 255u);
        // Verify pixel (20,2) is green stroke (BGRA: B=0, G=255, R=0, A=255)
        const uint8_t* p202 = pxView.data + 2u * pxView.strideBytes + 20u * 4u;
        CHECK(p202[0] == 0u && p202[1] == 255u && p202[2] == 0u && p202[3] == 255u);

        CHECK(p.canvas.releasePixels(p.canvas.context, pxView.lease) == MMS_OK);
        CHECK(p.canvas.destroy(p.canvas.context, ch) == MMS_OK);
        CHECK(p.canvas.destroy(p.canvas.context, ch) == MMS_E_NOT_FOUND);

        // 3. mms.animation.time 1.0
        MmsAnimationTimingV1 timing{}; timing.h = plugins::Header<MmsAnimationTimingV1>();
        CHECK(p.animTime.getTiming(p.animTime.context, &timing) == MMS_OK);
        CHECK(timing.timelineFpsNumerator == 30u && timing.timelineFpsDenominator == 1u &&
              timing.minFrame < 0 && timing.maxFrame > 0);

        MmsTime t{}; double f = 0.0;
        CHECK(p.animTime.frameToTime(p.animTime.context, 45.0, &t) == MMS_OK && t.numerator == 3 && t.denominator == 2);
        CHECK(p.animTime.timeToFrame(p.animTime.context, t, &f) == MMS_OK && std::fabs(f - 45.0) < 1e-9);
        CHECK(p.animTime.frameToTime(p.animTime.context, -15.0, &t) == MMS_OK && t.numerator == -1 && t.denominator == 2);
        CHECK(p.animTime.timeToFrame(p.animTime.context, t, &f) == MMS_OK && std::fabs(f + 15.0) < 1e-9);
        CHECK(p.animTime.timeToFrame(p.animTime.context, {1, 0}, &f) == MMS_E_ARGUMENT);

        int32_t clamped = 0;
        CHECK(p.animTime.clampFrame(p.animTime.context, (std::numeric_limits<int32_t>::max)(), &clamped) == MMS_OK && clamped == timing.maxFrame);
        CHECK(p.animTime.clampFrame(p.animTime.context, (std::numeric_limits<int32_t>::min)(), &clamped) == MMS_OK && clamped == timing.minFrame);

        MmsTime q{};
        // 10.7 frames = 107 / 300 seconds
        CHECK(p.animTime.quantizeTime(p.animTime.context, {107, 300}, MMS_TIME_QUANTIZE_NEAREST, &q) == MMS_OK && q.numerator == 11 && q.denominator == 30);
        CHECK(p.animTime.quantizeTime(p.animTime.context, {107, 300}, MMS_TIME_QUANTIZE_FLOOR, &q) == MMS_OK && q.numerator == 10 && q.denominator == 30);
        CHECK(p.animTime.quantizeTime(p.animTime.context, {107, 300}, MMS_TIME_QUANTIZE_CEIL, &q) == MMS_OK && q.numerator == 11 && q.denominator == 30);
        CHECK(p.animTime.quantizeTime(p.animTime.context, {107, 300}, 99u, &q) == MMS_E_ARGUMENT);

        CHECK(manager.Stop());
        std::error_code ec;
        fs::remove_all(scratch, ec);
        std::printf("ui_style_canvas_time_tests: PASS (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
