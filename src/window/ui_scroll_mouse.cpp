// ===========================================================================
// VA 0x0044BB30 - HandleVScroll  (original: sub_44BB30)
// ===========================================================================
// WM_VSCROLL handler, dispatched from WndProc 0x4C3A10 with lParam = control
// HWND (a2) and wParam = scroll code (a3).  Two controls are recognized:
//
//   control 427 (timeline strip) - wParam low 16 bits (zero-extended,
//   movzx) is the SB_ code; codes 4 and 6+ are ignored (default):
//     0 = SB_LINEUP / 1 = SB_LINEDOWN : delta = -/+ 1
//     2 = SB_PAGEUP / 3 = SB_PAGEDOWN : delta = -/+ this+2388 (page step)
//     5 = SB_THUMBTRACK               : delta = HIWORD(wParam) - this+2392
//   The adjusted field depends on this+760 (0x2F8, kByteOptflag0):
//     set   -> this+645704 (0x9DA48), clamped to [0, this+645708-2]
//     clear -> current model (slot ptr this+1920[this+2320]) +12716,
//              clamped to [0, model+12712-2]
//   Every path ends with PostLanguageSweep (0x42F1E0) exactly once.
//
//   control 534 (alpha slider) - TBM_GETPOS (0x400) read; 100-pos stored to
//   this+672804 (0xA4424) and passed to SetFrameNormalized (0x4C2B80).
//
// Reference: ../translated/MikuMikuDance/fcn_0044bb30.cpp
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/panel_controls.hpp"

namespace mikumikustudio {

namespace {

int QueryWheelScrollLines(bool& pageScroll) noexcept {
    UINT lines = 3;
    if (!SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0))
        lines = 3;
    if (lines == WHEEL_PAGESCROLL) {
        pageScroll = true;
        return 1;
    }
    pageScroll = false;
    return static_cast<int>(lines);
}

void ApplyTimelineWheelDelta(MMDApp* app, int delta, bool pageStep) {
    if (delta == 0)
        return;

    int* position = nullptr;
    int upper = 0;
    if (app->state.optflag[0] != 0) {
        position = &app->DisplayObjectListScrollPosition();
        upper = (std::max)(0, app->DisplayObjectListMatchCount() - 2);
    } else {
        unsigned char* model = app->SelectedModel();
        mikumikustudio::mdl::ModelRecord& record = *mikumikustudio::mdl::Mdl(model);
        position = &record.boneListPos;
        upper = (std::max)(0, record.boneListRows - 2);
    }

    const int step = pageStep
        ? delta * (std::max)(1, app->state.scrollNPage)
        : delta;
    const int before = *position;
    const int after = std::clamp(before + step, 0, upper);
    if (after == before)
        return;
    *position = after;
    PostLanguageSweep(app);                                   // 0x42F1E0
}

}  // namespace

// Forward declarations for functions ported in this wave whose bodies live
// in ui_refresh.cpp / ui_timeline_gfx.cpp (not yet added to
// ported_funcs.hpp; declared here with their original VAs).
void RefreshRequest(int area);        // VA 0x00440AC0
void SetFrameNormalized(int frame);   // VA 0x004C2B80

void HandleVScroll(LPARAM lParam, WPARAM wParam) {
    MMDApp* app = g_Block;
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    const HWND ctrl = reinterpret_cast<HWND>(lParam);          // a2: control HWND
    const std::uint32_t code = LOWORD(wParam);                 // a3: SB_ code

    if (ctrl == GetDlgItem(hwnd, panel::kTimelineVScroll)) {
        if (app->state.optflag[0] != 0) {
            // mode 0x2F8 set: operate on the app timeline frame counter
            switch (code) {
            case 0:  // SB_LINEUP
                --app->DisplayObjectListScrollPosition();
                break;
            case 1:  // SB_LINEDOWN
                ++app->DisplayObjectListScrollPosition();
                break;
            case 2:  // SB_PAGEUP
                app->DisplayObjectListScrollPosition() -=
                    app->state.scrollNPage;
                break;
            case 3:  // SB_PAGEDOWN
                app->DisplayObjectListScrollPosition() +=
                    app->state.scrollNPage;
                break;
            case 5:  // SB_THUMBTRACK
                app->DisplayObjectListScrollPosition() +=
                    static_cast<std::int32_t>(HIWORD(wParam)) -
                    app->state.scrollNPos;
                break;
            default:
                break;
            }
            if (app->DisplayObjectListScrollPosition() < 0)
                app->DisplayObjectListScrollPosition() = 0;
            const int upper = (std::max)(0, app->DisplayObjectListMatchCount() - 2);
            if (app->DisplayObjectListScrollPosition() > upper)
                app->DisplayObjectListScrollPosition() = upper;
        } else {
            unsigned char* model = app->SelectedModel();
            mikumikustudio::mdl::ModelRecord& record = *mikumikustudio::mdl::Mdl(model);
            switch (code) {
            case 0:  // SB_LINEUP
                --record.boneListPos;
                break;
            case 1:  // SB_LINEDOWN
                ++record.boneListPos;
                break;
            case 2:  // SB_PAGEUP
                record.boneListPos -=
                    app->state.scrollNPage;
                break;
            case 3:  // SB_PAGEDOWN
                record.boneListPos +=
                    app->state.scrollNPage;
                break;
            case 5:  // SB_THUMBTRACK
                record.boneListPos +=
                    static_cast<std::int32_t>(HIWORD(wParam)) -
                    app->state.scrollNPos;
                break;
            default:
                break;
            }
            if (record.boneListPos < 0)
                record.boneListPos = 0;
            const int upper = (std::max)(0, record.boneListRows - 2);
            if (record.boneListPos > upper)
                record.boneListPos = upper;
        }
        PostLanguageSweep(app);                                   // 0x42F1E0
        return;
    }

    if (ctrl == GetDlgItem(hwnd, panel::kFrameVolumeSlider)) {
        HWND slider = GetDlgItem(hwnd, panel::kFrameVolumeSlider);
        LRESULT pos = SendMessageA(slider, TBM_GETPOS, 0, 0);
        app->FrameNormalization() = 100 - static_cast<int>(pos);
        SetFrameNormalized(100 - static_cast<int>(pos));          // 0x4C2B80
    }
}

// ===========================================================================
// VA 0x0044BD70 - HandleMouseWheel  (original: sub_44BD70)
// ===========================================================================
// WM_MOUSEWHEEL handler.  delta is the signed 16-bit wheel notch (the
// original signature is __int16; the value is movsx-extended from the
// wParam HIWORD).
//
// While playing (this+4 <= this+657096): drives the timeline strip
// (control 427) with three line-steps per notch - delta <= 0 sends
// SB_LINEDOWN (1) three times, delta > 0 sends SB_LINEUP (0) three times.
// The original re-fetches GetDlgItem(.., 427) before every call (the
// handle is identical each time).
//
// Otherwise the wheel scales a float by delta * 0.05 - x86 runs
// fild/fmul dbl_52D738/fadd/fstp dword (double multiply, one rounding at
// the float store); the x64 twin sub_7FF7CB45F300 is pure SSE single
// precision (movsx/movd/cvtdq2ps, mulss against the dword slot
// 0x7FF7CB552CB0 whose image value IS 0x3D4CCCCD = 0.05f, addss the
// field, movss back) - the port follows the x64 form:
//   camera mode (this+760 set AND this+656432 >= 0) -> this+828 (0x33C)
//   morph-follow special branch (this+760 == 0 && this+650648 &&
//       this+816 == 0 && this+656432 == this+2320 && this+656432 >= 0):
//       this+656849 = 1; this+672812 = 0; PostLanguageSweep2 (0x40D070);
//       this+672812 = 1; this+656850 = 1; then PostViewRefresh (0x40D130)
//       and return
//   otherwise -> this+657628 (0xA08DC)
//   tail (non-special): RefreshRequest(-1) (0x440AC0) then
//       PostViewRefresh (0x40D130).
//
// Reference: ../translated/MikuMikuDance/fcn_0044bd70.cpp
// =========================================================================//
void HandleMouseWheel(int delta) {
    HandleMouseWheel(delta, g_Block->MouseX());
}

void HandleMouseWheel(int delta, int clientX) {
    MMDApp* app = g_Block;
    const std::int16_t wheel = static_cast<std::int16_t>(delta);  // original __int16

    if (clientX <=
        app->SidebarWidth()) {
        // Match the Windows wheel scroll-lines setting and sweep only once.
        if (wheel == 0)
            return;
        bool pageScroll = false;
        const int lines = QueryWheelScrollLines(pageScroll);
        if (lines <= 0)
            return;
        const int notches = (std::max)(1, std::abs(static_cast<int>(wheel)) / WHEEL_DELTA);
        const int direction = (wheel <= 0) ? 1 : -1;
        ApplyTimelineWheelDelta(app, direction * notches * lines, pageScroll);
        return;
    }

    const std::int32_t axis = app->CameraParentModel();
    const std::uint8_t mode = app->state.optflag[0];  // 760

    if ((mode & (axis >= 0 ? 1u : 0u)) != 0) {
        // camera distance: this+828 (float) += wheel * 0.05
        // (x64 0x7FF7CB45F340: cvtdq2ps/mulss 0.05f/addss/movss)
        app->CameraPositionAxis(2) =
            static_cast<float>(wheel) * 0.05f + app->CameraPositionAxis(2);
    } else {
        const bool morphFollow =
            mode == 0 &&
            app->state.followCameraEnabled != 0 &&
            app->PlaybackActive() == 0 &&
            axis == static_cast<int>(app->SelectedModelSlot()) &&
            axis >= 0;
        if (morphFollow) {
            app->state.viewDirty = 1;                       // 656849 (0xA05D1)
            app->WindowLayoutReady() = 0;
            PostLanguageSweep2(app);                              // 0x40D070
            app->WindowLayoutReady() = 1;
            app->state.b6568482 = 1;                       // 656850 (0xA05D2)
            PostViewRefresh(app);                                 // 0x40D130
            return;
        }
        // view angle: this+657628 (float) += wheel * 0.05
        // (x64 0x7FF7CB45F410: same single-precision chain)
        app->CameraDistance() =
            static_cast<float>(wheel) * 0.05f + app->CameraDistance();
    }
    RefreshRequest(-1);       // 0x440AC0
    PostViewRefresh(app);     // 0x40D130
}

}  // namespace mikumikustudio
