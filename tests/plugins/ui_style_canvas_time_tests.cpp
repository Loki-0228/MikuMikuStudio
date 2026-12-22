#include "../../src/plugins/manager.hpp"
#include <mms/ui_style.h>
#include <mms/ui_keymap.h>
#include <mms/ui_overlay.h>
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
    MmsUiKeymapApiV1 keymap{};
    MmsUiOverlayApiV1 overlay{};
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
    if (p->host.queryService(p->host.context, S(MMS_UI_KEYMAP_SERVICE), 1, 0, sizeof(p->keymap), &p->keymap) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S(MMS_UI_OVERLAY_SERVICE), 1, 0, sizeof(p->overlay), &p->overlay) != MMS_OK) return MMS_E_FAILED;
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

        // 1b. mms.ui.style 1.0 global semantic theme tokens & override lifecycle (Round 17B)
        MmsUiThemeTokensV1 theme{}; theme.h = plugins::Header<MmsUiThemeTokensV1>();
        CHECK(p.style.getTheme(p.style.context, &theme) == MMS_OK);
        const uint64_t rev0 = theme.themeRevision;
        CHECK(rev0 >= 1u && theme.density == MMS_UI_DENSITY_STANDARD && theme.radiusSmallDip > 0.0f);
        CHECK(p.style.clearThemeOverride(p.style.context) == MMS_E_NOT_FOUND);

        MmsUiThemeOverrideV1 ov{};
        ov.h = plugins::Header<MmsUiThemeOverrideV1>();
        ov.flags = MMS_UI_THEME_DARK;
        ov.density = MMS_UI_DENSITY_COMPACT;
        ov.palette = {plugins::Header<MmsUiPaletteV1>(),
            0xFF1E1E1Eu, 0xFF252526u, 0xFF2D2D30u, 0xFFF0F0F0u,
            0xFFA0A0A0u, 0xFFD47800u, 0xFFFFFFFFu, 0xFF3E3E42u,
            0xFF37373Du, 0xFF666666u};
        ov.popupBg = 0xFF2A2A2Du; ov.divider = 0xFF444448u;
        ov.success = 0xFF4CAF50u; ov.warning = 0xFF00A8FFu; ov.error = 0xFF4444EFu;
        ov.radiusSmallDip = 3.0f; ov.radiusMediumDip = 8.0f;

        // Reject invalid flags / density / radius before accepting valid override
        MmsUiThemeOverrideV1 badOv = ov;
        badOv.flags = MMS_UI_THEME_HIGH_CONTRAST;
        CHECK(p.style.setThemeOverride(p.style.context, &badOv) == MMS_E_ARGUMENT);
        badOv = ov; badOv.density = 9u;
        CHECK(p.style.setThemeOverride(p.style.context, &badOv) == MMS_E_ARGUMENT);
        badOv = ov; badOv.radiusSmallDip = -1.0f;
        CHECK(p.style.setThemeOverride(p.style.context, &badOv) == MMS_E_ARGUMENT);

        CHECK(p.style.setThemeOverride(p.style.context, &ov) == MMS_OK);
        MmsUiThemeTokensV1 theme1{}; theme1.h = plugins::Header<MmsUiThemeTokensV1>();
        CHECK(p.style.getTheme(p.style.context, &theme1) == MMS_OK);
        CHECK(theme1.themeRevision == rev0 + 1u);
        if ((theme1.flags & MMS_UI_THEME_HIGH_CONTRAST) == 0u) {
            CHECK(theme1.source == MMS_UI_THEME_SOURCE_OVERRIDE &&
                  (theme1.flags & MMS_UI_THEME_DARK) != 0u &&
                  theme1.density == MMS_UI_DENSITY_COMPACT &&
                  theme1.popupBg == 0xFF2A2A2Du && theme1.radiusMediumDip == 8.0f &&
                  theme1.palette.windowBg == 0xFF1E1E1Eu && theme1.palette.accent == 0xFFD47800u);
            MmsUiPaletteV1 pal1{}; pal1.h = plugins::Header<MmsUiPaletteV1>();
            CHECK(p.style.getPalette(p.style.context, &pal1) == MMS_OK && pal1.windowBg == 0xFF1E1E1Eu);
        } else {
            CHECK(theme1.source == MMS_UI_THEME_SOURCE_HIGH_CONTRAST);
        }
        CHECK(p.style.clearThemeOverride(p.style.context) == MMS_OK);
        MmsUiThemeTokensV1 theme2{}; theme2.h = plugins::Header<MmsUiThemeTokensV1>();
        CHECK(p.style.getTheme(p.style.context, &theme2) == MMS_OK && theme2.themeRevision == rev0 + 2u &&
              theme2.source != MMS_UI_THEME_SOURCE_OVERRIDE);
        // Re-apply override so we also verify automatic rollback on plugin stop/retire
        CHECK(p.style.setThemeOverride(p.style.context, &ov) == MMS_OK);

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

        // 4. mms.ui.keymap 1.0 (Round 17D)
        auto makeBinding = [](uint32_t vk, uint32_t mod, uint32_t flags, uint32_t prio,
                              const char* cmd, const char* sc) {
            MmsUiKeyBindingV1 b{};
            b.h = plugins::Header<MmsUiKeyBindingV1>();
            b.virtualKey = vk; b.modifiers = mod; b.flags = flags; b.priority = prio;
            std::strncpy(b.commandId, cmd, sizeof(b.commandId) - 1);
            std::strncpy(b.scope, sc, sizeof(b.scope) - 1);
            return b;
        };
        MmsHandle kbBad = 0, kbGlobal = 0, kbVpLow = 0, kbVpHigh = 0, kbUndo = 0, kbSave = 0;
        const auto badPlain = makeBinding('A', MMS_UI_KEYMOD_NONE, MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT, 0, "bad.plain", "global");
        CHECK(p.keymap.registerBinding(p.keymap.context, &badPlain, &kbBad) == MMS_E_ARGUMENT && kbBad == 0);
        const auto bGlobal = makeBinding('G', MMS_UI_KEYMOD_NONE, 0, 10, "global.grab", "global");
        const auto bVpLow  = makeBinding('G', MMS_UI_KEYMOD_NONE, 0, 5, "viewport.grab.low", "viewport.3d");
        const auto bVpHigh = makeBinding('G', MMS_UI_KEYMOD_NONE, 0, 20, "viewport.grab.high", "viewport.3d");
        const auto bUndo   = makeBinding('Z', MMS_UI_KEYMOD_CTRL, MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT, 10, "edit.undo", "global");
        const auto bSave   = makeBinding('S', MMS_UI_KEYMOD_CTRL, 0, 10, "file.save", "global");
        CHECK(p.keymap.registerBinding(p.keymap.context, &bGlobal, &kbGlobal) == MMS_OK && kbGlobal != 0);
        CHECK(p.keymap.registerBinding(p.keymap.context, &bVpLow, &kbVpLow) == MMS_OK && kbVpLow != 0);
        CHECK(p.keymap.registerBinding(p.keymap.context, &bVpHigh, &kbVpHigh) == MMS_OK && kbVpHigh != 0);
        CHECK(p.keymap.registerBinding(p.keymap.context, &bUndo, &kbUndo) == MMS_OK && kbUndo != 0);
        CHECK(p.keymap.registerBinding(p.keymap.context, &bSave, &kbSave) == MMS_OK && kbSave != 0);

        const MmsString vpScopes[2] = {S("viewport.3d"), S("global")};
        CHECK(p.keymap.setActiveScopes(p.keymap.context, vpScopes, 2) == MMS_OK);
        MmsUiKeyResolveResultV1 kRes{}; kRes.h = plugins::Header<MmsUiKeyResolveResultV1>();
        CHECK(p.keymap.resolveKey(p.keymap.context, 'G', MMS_UI_KEYMOD_NONE, &kRes) == MMS_OK &&
              kRes.matched == 1 && kRes.conflictCount == 1 &&
              std::strcmp(kRes.commandId, "viewport.grab.high") == 0 &&
              std::strcmp(kRes.scope, "viewport.3d") == 0);

        // text_input scope protects plain keys for IME and blocks Ctrl shortcuts without ALLOW_IN_TEXT_INPUT.
        const MmsString textScopes[3] = {S("text_input"), S("viewport.3d"), S("global")};
        CHECK(p.keymap.setActiveScopes(p.keymap.context, textScopes, 3) == MMS_OK);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'G', MMS_UI_KEYMOD_NONE, &kRes) == MMS_OK && kRes.matched == 0);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'S', MMS_UI_KEYMOD_CTRL, &kRes) == MMS_OK && kRes.matched == 0);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'Z', MMS_UI_KEYMOD_CTRL, &kRes) == MMS_OK &&
              kRes.matched == 1 && std::strcmp(kRes.commandId, "edit.undo") == 0);

        // queryBindings capacity probe, MMS_E_MEMORY guard, and CONFLICT flag.
        uint32_t kbCount = 0; uint64_t kbRev = 0;
        CHECK(p.keymap.queryBindings(p.keymap.context, S("viewport.3d"), nullptr, 0, &kbCount, &kbRev) == MMS_OK &&
              kbCount == 2 && kbRev > 0);
        MmsUiKeyBindingV1 smallKb[1]{};
        CHECK(p.keymap.queryBindings(p.keymap.context, S("viewport.3d"), smallKb, 1, &kbCount, &kbRev) == MMS_E_MEMORY &&
              kbCount == 2 && smallKb[0].virtualKey == 0);
        MmsUiKeyBindingV1 vpBindings[2]{};
        CHECK(p.keymap.queryBindings(p.keymap.context, S("viewport.3d"), vpBindings, 2, &kbCount, &kbRev) == MMS_OK &&
              kbCount == 2 && (vpBindings[0].flags & MMS_UI_KEYMAP_FLAG_CONFLICT) != 0 &&
              (vpBindings[1].flags & MMS_UI_KEYMAP_FLAG_CONFLICT) != 0);

        // User override beats higher priority and can disable/restore cleanly.
        CHECK(p.keymap.setActiveScopes(p.keymap.context, vpScopes, 2) == MMS_OK);
        CHECK(p.keymap.setUserOverride(p.keymap.context, S("viewport.grab.low"), S("viewport.3d"), 'G', MMS_UI_KEYMOD_NONE) == MMS_OK);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'G', MMS_UI_KEYMOD_NONE, &kRes) == MMS_OK &&
              kRes.matched == 1 && (kRes.flags & MMS_UI_KEYMAP_FLAG_USER_OVERRIDE) != 0 &&
              std::strcmp(kRes.commandId, "viewport.grab.low") == 0);
        CHECK(p.keymap.clearUserOverride(p.keymap.context, S("viewport.grab.low"), S("viewport.3d")) == MMS_OK);
        CHECK(p.keymap.clearUserOverride(p.keymap.context, S("viewport.grab.low"), S("viewport.3d")) == MMS_E_NOT_FOUND);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'G', MMS_UI_KEYMOD_NONE, &kRes) == MMS_OK &&
              std::strcmp(kRes.commandId, "viewport.grab.high") == 0);
        CHECK(p.keymap.unregisterBinding(p.keymap.context, kbVpHigh) == MMS_OK &&
              p.keymap.unregisterBinding(p.keymap.context, kbVpHigh) == MMS_E_NOT_FOUND);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'G', MMS_UI_KEYMOD_NONE, &kRes) == MMS_OK &&
              kRes.conflictCount == 0 && std::strcmp(kRes.commandId, "viewport.grab.low") == 0);

        // Two shortcuts for the same command can converge under one override.
        // Count distinct alternatives and recompute eligibility in text input.
        auto bind = [&](const MmsUiKeyBindingV1& binding) {
            MmsHandle handle = 0;
            CHECK(p.keymap.registerBinding(p.keymap.context, &binding, &handle) == MMS_OK && handle);
            return handle;
        };
        const auto alias = bind(makeBinding('U', MMS_UI_KEYMOD_CTRL, MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT,
                                            0, "edit.undo", "global"));
        CHECK(p.keymap.setUserOverride(p.keymap.context, S("edit.undo"), S("global"), 'Z', MMS_UI_KEYMOD_CTRL) == MMS_OK);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'Z', MMS_UI_KEYMOD_CTRL, &kRes) == MMS_OK &&
              kRes.matched && !kRes.conflictCount && !(kRes.flags & MMS_UI_KEYMAP_FLAG_CONFLICT));
        const auto otherUndo = bind(makeBinding('Z', MMS_UI_KEYMOD_CTRL, 0, 70, "other.undo", "global"));
        CHECK(p.keymap.resolveKey(p.keymap.context, 'Z', MMS_UI_KEYMOD_CTRL, &kRes) == MMS_OK &&
              kRes.conflictCount == 1 && (kRes.flags & MMS_UI_KEYMAP_FLAG_CONFLICT) &&
              std::strcmp(kRes.commandId, "edit.undo") == 0);
        CHECK(p.keymap.setActiveScopes(p.keymap.context, textScopes, 3) == MMS_OK);
        CHECK(p.keymap.resolveKey(p.keymap.context, 'Z', MMS_UI_KEYMOD_CTRL, &kRes) == MMS_OK &&
              kRes.matched && !kRes.conflictCount && !(kRes.flags & MMS_UI_KEYMAP_FLAG_CONFLICT));
        CHECK(p.keymap.clearUserOverride(p.keymap.context, S("edit.undo"), S("global")) == MMS_OK);
        CHECK(p.keymap.unregisterBinding(p.keymap.context, alias) == MMS_OK);
        CHECK(p.keymap.unregisterBinding(p.keymap.context, otherUndo) == MMS_OK);

        // A held F-key is valid only on left click. The prefix has its own
        // diagnostic and cannot win a lookup for the other half of the pair.
        constexpr uint32_t f8 = MMS_UI_KEYMOD_FUNCTION(8);
        for (const auto& invalid : {
                makeBinding(VK_RBUTTON, f8, 0, 0, "bad.right", "global"),
                makeBinding(VK_LBUTTON, f8 | MMS_UI_KEYMOD_CTRL, 0, 0, "bad.mixed", "global"),
                makeBinding(VK_LBUTTON, MMS_UI_KEYMOD_FUNCTION(25), 0, 0, "bad.index", "global"),
                makeBinding(VK_LBUTTON, f8, MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT, 0, "bad.text", "global"),
                makeBinding(VK_LBUTTON, f8, MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT, 0, "bad.flag", "global")})
            CHECK(p.keymap.registerBinding(p.keymap.context, &invalid, &kbBad) == MMS_E_ARGUMENT && !kbBad);
        CHECK(p.keymap.resolveKey(p.keymap.context, VK_RBUTTON, f8, &kRes) == MMS_E_ARGUMENT);
        CHECK(p.keymap.setUserOverride(p.keymap.context, S("edit.undo"), S("global"), VK_RBUTTON, f8) == MMS_E_ARGUMENT);
        const auto pick = bind(makeBinding(VK_LBUTTON, f8, 0, 10, "viewport.pick", "viewport.3d"));
        CHECK(p.keymap.resolveKey(p.keymap.context, VK_LBUTTON, f8, &kRes) == MMS_OK && !kRes.matched);
        CHECK(p.keymap.setActiveScopes(p.keymap.context, vpScopes, 2) == MMS_OK);
        CHECK(manager.ShortcutConflict(VK_F8, 0, false) == "viewport.pick");
        CHECK(manager.ShortcutConflict(VK_F8, MMS_UI_KEYMOD_CTRL, false).empty());
        CHECK(p.keymap.resolveKey(p.keymap.context, VK_F8, 0, &kRes) == MMS_OK && !kRes.matched);
        const auto otherLayer = bind(makeBinding(VK_F8, 0, 0, 20, "global.toggle", "global"));
        CHECK(p.keymap.resolveKey(p.keymap.context, VK_LBUTTON, f8, &kRes) == MMS_OK &&
              kRes.matched && !(kRes.flags & MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT));
        const auto toggle = bind(makeBinding(VK_F8, 0, 0, 20, "viewport.toggle", "viewport.3d"));
        CHECK(p.keymap.resolveKey(p.keymap.context, VK_LBUTTON, f8, &kRes) == MMS_OK &&
              kRes.matched && !kRes.conflictCount && (kRes.flags & MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT) &&
              !(kRes.flags & MMS_UI_KEYMAP_FLAG_CONFLICT) && std::strcmp(kRes.commandId, "viewport.pick") == 0);
        CHECK(p.keymap.resolveKey(p.keymap.context, VK_F8, 0, &kRes) == MMS_OK &&
              kRes.matched && !kRes.conflictCount && (kRes.flags & MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT) &&
              std::strcmp(kRes.commandId, "viewport.toggle") == 0);
        MmsUiKeyBindingV1 vpChords[3]{};
        CHECK(p.keymap.queryBindings(p.keymap.context, S("viewport.3d"), vpChords, 3, &kbCount, &kbRev) == MMS_OK &&
              kbCount == 3 && (vpChords[1].flags & MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT) &&
              (vpChords[2].flags & MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT));
        CHECK(p.keymap.setUserOverride(p.keymap.context, S("viewport.toggle"), S("viewport.3d"), 0, 0) == MMS_OK);
        CHECK(p.keymap.resolveKey(p.keymap.context, VK_LBUTTON, f8, &kRes) == MMS_OK &&
              kRes.keymapRevision > kbRev && !(kRes.flags & MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT));
        CHECK(p.keymap.unregisterBinding(p.keymap.context, pick) == MMS_OK);
        CHECK(manager.ShortcutConflict(VK_LBUTTON, f8, true) == "global.toggle");
        CHECK(p.keymap.unregisterBinding(p.keymap.context, otherLayer) == MMS_OK);
        CHECK(p.keymap.unregisterBinding(p.keymap.context, toggle) == MMS_OK);
        CHECK(manager.ShortcutConflict(VK_LBUTTON, f8, true).empty());
        bind(makeBinding(VK_F8, 0, 0, 0, "timeline.toggle", "timeline"));
        bind(makeBinding(VK_F9, MMS_UI_KEYMOD_CTRL, MMS_UI_KEYMAP_FLAG_ALLOW_IN_TEXT_INPUT, 0, "text.add", "text_input"));
        CHECK(manager.ShortcutConflict(VK_LBUTTON, f8, true).empty());
        CHECK(manager.ShortcutConflict(VK_F8, 0, false) == "timeline.toggle");
        CHECK(manager.ShortcutConflict(VK_F9, MMS_UI_KEYMOD_CTRL, false).empty());
        bind(makeBinding(VK_RBUTTON, MMS_UI_KEYMOD_CTRL, 0, 0, "camera.ctrl", "viewport.camera"));
        CHECK(manager.ShortcutConflict(VK_RBUTTON, MMS_UI_KEYMOD_CTRL, true).empty());
        bind(makeBinding(VK_RBUTTON, MMS_UI_KEYMOD_CTRL, 0, 0, "bone.ctrl", "viewport.bone"));
        CHECK(manager.ShortcutConflict(VK_RBUTTON, MMS_UI_KEYMOD_CTRL, true) == "bone.ctrl");
        CHECK(manager.ShortcutConflict(VK_RBUTTON, MMS_UI_KEYMOD_SHIFT, true).empty());

        // 5. mms.ui.overlay 1.0 (Round 17F: CLIENT_OVERLAY, DETACHED_WINDOW, DESKTOP_PET & restore)
        MmsHandle ovBad = 0, ovDetached = 0, ovPet = 0;
        // Desktop-pet without restore callback must be rejected.
        MmsUiOverlayDescV1 badPet{};
        badPet.h = plugins::Header<MmsUiOverlayDescV1>();
        badPet.mode = MMS_UI_OVERLAY_DESKTOP_PET;
        badPet.flags = MMS_UI_OVERLAY_FLAG_VISIBLE | MMS_UI_OVERLAY_FLAG_PREMULTIPLIED_ARGB;
        badPet.width = 320; badPet.height = 240;
        CHECK(p.overlay.createOverlay(p.overlay.context, &badPet, &ovBad) == MMS_E_ARGUMENT && ovBad == 0);

        // Detached premultiplied ARGB window at negative virtual-screen coords.
        MmsUiOverlayDescV1 detDesc{};
        detDesc.h = plugins::Header<MmsUiOverlayDescV1>();
        detDesc.mode = MMS_UI_OVERLAY_DETACHED_WINDOW;
        detDesc.flags = MMS_UI_OVERLAY_FLAG_VISIBLE | MMS_UI_OVERLAY_FLAG_PREMULTIPLIED_ARGB | MMS_UI_OVERLAY_FLAG_CLICK_THROUGH;
        detDesc.x = -640; detDesc.y = -120; detDesc.width = 16; detDesc.height = 8; detDesc.zOrder = 3;
        CHECK(p.overlay.createOverlay(p.overlay.context, &detDesc, &ovDetached) == MMS_OK && ovDetached != 0);

        // Premultiplied BGRA frame submission + bad stride rejection.
        std::vector<uint8_t> argb(16u * 8u * 4u, 0x80u);
        MmsUiOverlayFrameV1 badFrame{};
        badFrame.h = plugins::Header<MmsUiOverlayFrameV1>();
        badFrame.width = 16; badFrame.height = 8; badFrame.strideBytes = 12; // too small
        badFrame.bgraPremulPixels = argb.data(); badFrame.byteSize = uint32_t(argb.size());
        CHECK(p.overlay.submitPremultipliedFrame(p.overlay.context, ovDetached, &badFrame) == MMS_E_ARGUMENT);
        badFrame.strideBytes = 16u * 4u;
        CHECK(p.overlay.submitPremultipliedFrame(p.overlay.context, ovDetached, &badFrame) == MMS_OK);
        CHECK(p.overlay.setOverlayBounds(p.overlay.context, ovDetached, -320, -60, 32, 16, detDesc.flags) == MMS_OK);
        MmsUiOverlayStateV1 ovSt{}; ovSt.h = plugins::Header<MmsUiOverlayStateV1>();
        CHECK(p.overlay.queryOverlayState(p.overlay.context, ovDetached, &ovSt) == MMS_OK &&
              ovSt.mode == MMS_UI_OVERLAY_DETACHED_WINDOW && ovSt.x == -320 && ovSt.y == -60 &&
              ovSt.width == 32 && ovSt.height == 16 && ovSt.frameRevision == 3);

        // Desktop-pet mode with mandatory restore callback + one-click restoreNormalEditor.
        struct PetRestoreState { uint32_t count = 0; uint32_t lastReason = 0; } petRestore{};
        MmsUiOverlayDescV1 petDesc = badPet;
        petDesc.restoreContext = &petRestore;
        petDesc.onRestoreEditor = [](void* ctx, uint32_t reason) {
            auto* s = static_cast<PetRestoreState*>(ctx);
            ++s->count; s->lastReason = reason;
        };
        uint32_t petActive = 99; uint64_t ovRev = 0;
        CHECK(p.overlay.queryDesktopPetActive(p.overlay.context, &petActive, &ovRev) == MMS_OK && petActive == 0);
        CHECK(p.overlay.createOverlay(p.overlay.context, &petDesc, &ovPet) == MMS_OK && ovPet != 0);
        CHECK(p.overlay.queryDesktopPetActive(p.overlay.context, &petActive, &ovRev) == MMS_OK && petActive == 1);
        CHECK(p.overlay.restoreNormalEditor(p.overlay.context, MMS_UI_OVERLAY_RESTORE_HOTKEY) == MMS_OK &&
              petRestore.count == 1 && petRestore.lastReason == MMS_UI_OVERLAY_RESTORE_HOTKEY);
        CHECK(p.overlay.queryDesktopPetActive(p.overlay.context, &petActive, &ovRev) == MMS_OK && petActive == 0);
        CHECK(p.overlay.destroyOverlay(p.overlay.context, ovDetached) == MMS_OK &&
              p.overlay.destroyOverlay(p.overlay.context, ovDetached) == MMS_E_NOT_FOUND &&
              p.overlay.destroyOverlay(p.overlay.context, ovPet) == MMS_OK);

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
