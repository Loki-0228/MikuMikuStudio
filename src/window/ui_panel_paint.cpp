#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/timeline_ruler.hpp"
#include "mikumikustudio/morph_display_rows.hpp"
#include "timeline_press.hpp"
#include <optional>
#include <algorithm>
#include <type_traits>
// ===========================================================================
// VA 0x00414610 - PanelPaint  (original: sub_414610, ~0x880 bytes)
// ===========================================================================
// Right-panel repaint (called from the scroll handlers and the editor click
// path).  Everything draws onto the offscreen panel DC (this+0x2D4) which
// WM_PAINT (0x47C0A0) later blits to the window at (6,145).
//
// Draw flow (original instruction ranges in parentheses):
//   1. 0x414638  compat DC over the panel bitmap (this+0x2DC); SRCCOPY from
//      the bitmap at (91,0) size (sidebar, listH) erases stale rows of the
//      list column, then DeleteDC.
//   2. 0x414696 / 0x414757  two band-background passes: PS_SOLID 1px pen +
//      solid brush of colour this+0xA063C resp. this+0xA0640; 100 bands,
//      28 px apart, starting y = 30 resp. y = 16 while y < 2816; a band is
//      painted only when its visibility byte (this+0xA04F8, one byte per
//      band, odd bands at +1) is set; Rectangle(91, y, listW, y+13) with
//      listW = (sub1d574)+0x1D4E4.  Pens/brushes restored via the handles
//      saved at entry (oldPen/oldBrush) and deleted in the original order.
//   3. 0x414812  vertical grid lines: rows = (sidebar-84)/13; each row
//      (x = 100+13i) gets a 1 px line from y=16 to listH ((sub1d574)+
//      0x1D4E8) and, every 5th row, a "%-4d" label (DrawGlyph 0x40E290,
//      size 12, at (x-3, 3)).  The selected row (scroll+idx == this+0x980)
//      uses colour this+0xA0650, multiples of 5 this+0xA0654, others
//      this+0xA0658 (unsigned % 5, as the original div).
//   4. 0x414986  zeroes the three column-major edit-mode hit maps
//      (this+0x984 / 0x27A84 / 0x4EB84, 200 ints per visible frame
//      column, `rows` columns) and fills the four fixed-band maps
//      (this+0x75C84..0x765E4) with -1 plus 200 accessory rows at
//      this+0x76904 with 0xFF.
//   5. 0x414A1F  icon DC over this+0x2F0 (11x11 icon sheet, two rows);
//      band rows are SRCAND mask blits from source (44, row) plus SRCPAINT
//      from (22/0, row); negative links use source column 33.
//   6. 0x414A29  display mode (optflag[0] @0x2F8 != 0): four fixed band lists
//      (this+0x374/0x378/0x37C/0x380, record strides 84/40/24/36, band
//      y = 17/31/45/59, flag byte +72/+36/+20/+33) plus the accessory bands
//      (this+0x9D9D0 index array -> pointers at this+0x384, stride 60,
//      y = 73+14k while y < 2873); else bone-edit mode: bone list
//      (model+0x26E8, stride 28, flag +20, link = model+0x2DBC int), morph
//      list (model+0x26E4, stride 20, flag +16, links model+0x2DB8[head],
//      count model+0x2D80) and IK list (model+0x26E0, stride 60, flags +56/
//      +57, links model+0x2DB4[head], count model+0x2D84).  The mask byte
//      used for the IK icon rows is *(*(model+0x26BC) + sizeof(mikumikustudio::mdl::BoneRecord) *head + 0x1EC).
//      The per-record "visibility" byte (+16/+56) is re-derived from the
//      drag-rect (this+0xA05C0..0xA05CC, byte this+0xA05D0) and mode
//      words this+0x24 / this+0xC0 whenever the shared mask
//      (byte this+0xA0189 && dword this+0xA03EB == 0) and a negative link
//      apply.  Row maps: bone this+0x4EB84, morph this+0x27A84, IK
//      this+0x984; sentinels 0 (cleared), -1, -2, -10 (index 0).
//   7. 0x415C6B  SCROLLINFO at this+0x960 for the list scrollbar (control
//      428, SB_CTL): cbSize 28 / fMask SIF_ALL / nMin 0; nMax =
//      max(pos+rows, <listlen>+20, selected+rows/2) - 1, where <listlen>
//      is this+0x9E16C in display mode and model+0x31B0 (+ the extra
//      this+0x9E16C clamp) in bone-edit mode; nPage = rows; nPos = pos.
//   8. 0x415D0E  when dword this+0xA03EB == 0 && byte this+0xA0189 != 0:
//      0x969696 selection box from (this+0xA018C, this+0xA0190) to the
//      clamped corner ((this+4)-6, (this+8)-145); then DeleteDC(icons),
//      PostViewRefresh (0x40D130), and InvalidateRect{left 6, top 145,
//      right sidebar-19, bottom bottom-248} on the main window.
//
// GDI object lifetimes, loop bounds and coordinate constants mirror the
// original instruction stream one-to-one; the repeated per-record drawing
// of the four fixed bands is factored into DrawBandList() (behaviour
// identical, address range annotated).
//
// Reference: ../translated/MikuMikuDance/fcn_00414610.cpp
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include "curve_publication.hpp"

#include <cstdio>
#include <cstdint>
#include <cstring>

#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "timeline_rows.hpp"

namespace mikumikustudio {
namespace {

// --- layout / draw constants from the original instruction stream --------
constexpr int kRowH = 13;         // Height of one band, excluding its separator.
constexpr int kBandH = 14;        // 0x0E  band pitch (icon rows)
constexpr int kBandLastY = 2816;  // 0xB00 band loops run while y < 2816
constexpr int kGridX0 = 100;      // 0x64  first grid-line x
constexpr int kGridTopY = 16;     // 0x10  grid lines start at y = 16
constexpr int kIcon = 11;         // 0x0B  icon square
constexpr int kAccY0 = 73;        // 0x49  first accessory band y
constexpr int kAccLastY = 2873;   //      accessory bands run while y < 2873
constexpr int kSheetMaskX = 44;   // 0x2C  SRCAND source column
constexpr int kSheetOnX = 22;     // 0x16  SRCPAINT "enabled" column
constexpr int kSheetNegX = 33;    // 0x21  SRCPAINT "reverse link" column
constexpr int kSheetAltX = 11;    // 0x0B  SRCPAINT alternate column
constexpr int kSheetOffX = 0;     //      SRCPAINT "disabled" column

// --- row-hit map base (200 ints per band/row) ----------------------------

// --- model object fields (bone-edit mode) ---------------------------------
// Reached through the ModelRecord accessors (morphCount / boneCount /
// morphKeyIndices / boneKeyIndices / boneListSelLine / maxFrame /
// displayRootBone).  The former x86-raw constants (0x2D80/0x2D84/0x2DB4/
// 0x2DB8/0x2DBC/0x31B0/0x3900) drifted from the x64 layout and read
// unrelated fields on the 64-bit build.

// (0x374/0x378/0x37C/0x380 are state.cameraKeyTrack / lightKeyTrack /
// selfShadowKeyTrack / gravityKeyTrack, reached through the
// CameraKeys()/LightKeys()/ShadowKeys()/GravityKeys() accessors; the clean
// erase template is state.bmpPanelSpare, the live drawing bitmap selected
// into PanelDC is state.bmpPanel, and the 11x11 icon sheet is
// state.bmpRes101.)

// Current model slot for the slot-order index (this+0x910) - 0x414F6F.
unsigned char* CurrentModel(MMDApp* app) {
    return app->SelectedModel();
}

std::int64_t PreviewFrame(int dragOffset, std::uint32_t frame, bool selected) noexcept {
    const auto original = static_cast<std::int32_t>(frame);
    return std::int64_t(original) + (original > 0 && selected ? dragOffset : 0);
}

// One fixed global timeline list.  Per-record body of
// 0x414A51 / 0x414B30 / 0x414C10 / 0x414CF0; the accessory band loop
// (0x414E00) keeps its own body because its map is laid out per row.
template <typename Key>
void DrawBandList(MMDApp* app, HDC panel, HDC icons, Key* keys,
                  int bandY, std::int32_t (&map)[200], int rowCount, int dragOffset, int iconLeft) {
    // TEMP(build fix, physics session): the original never sees these
    // four lists null because 0x466D20 (reached via the window proc on
    // WM_CREATE) allocates them before LocalizeUI; that path is not
    // ported yet, so guard until it lands.
    if (keys == nullptr)
        return;
    const std::int32_t scroll = app->state.timelineStartFrame;
    const std::int64_t limit = std::int64_t(scroll) + rowCount;
    // Selected keys can preview before the fixed chain head.
    const bool signedPreview = dragOffset < 0;
    if (!signedPreview && static_cast<std::int32_t>(keys[0].frame) >= limit)
        return;
    int record = 0;
    for (;;) {
        const Key& key = keys[record];
        const auto row = PreviewFrame(dragOffset, key.frame, key.selected != 0) - scroll;
        if (row >= 0 && row < rowCount) {
            const int x = MainPanelVerticalLayout::FramePitch() * int(row) + iconLeft;
            BitBlt(panel, x, bandY, kIcon, kIcon, icons, kSheetMaskX, 0, SRCAND);
            BitBlt(panel, x, bandY, kIcon, kIcon, icons,
                   key.selected ? kSheetOnX : kSheetOffX, 0, SRCPAINT);
            map[row] = record;
        }
        const int next = static_cast<int>(key.next);
        record = next;
        if (next == 0 || (!signedPreview &&
            PreviewFrame(dragOffset, keys[next].frame, keys[next].selected != 0) >= limit))
            return;
    }
}

}  // namespace

static void PaintTimelinePanel(MMDApp* app, bool refreshView, std::optional<bool> rangeSelection = {}) {
    RECT client{};
    GetClientRect(app->MainWindow(), &client);
    const auto layout = MainPanelLayout(app, client.bottom);
    const int sidebar = layout.DesignPixels(app->SidebarWidth());
    const int iconLeft = layout.FrameOrigin() - 5;
    const int listLeft = TimelineLabelRight(app);
    D3DRenderer* sub = app->Renderer();
    // (The 0x1D574 render wrapper's "list width/height" reads below are its
    // screenWidth/screenHeight fields, sub+0x1D4E4/0x1D4E8.)
    const std::int32_t listW = sub->screenWidth;   // sub+0x1D4E4 "list width"
    const std::int32_t listH = sub->screenHeight;  // sub+0x1D4E8 "list height"
    HDC panel = app->PanelDC();
    const std::int32_t scroll = app->state.timelineStartFrame;

    // --- 1. restore list region from the clean template (0x414638) --------
    // The erase source is the SPARE bitmap (x86 this+0x2DC / x64 app+752
    // = bmpPanelSpare): the pristine template drawn at init.  bmpPanel is
    // the live bitmap selected into PanelDC, so copying from it would be a
    // self-copy no-op and every non-band pixel (ruler strip, flagless
    // rows) would keep its previous frame - stacked ruler digits and icon
    // trails.
    HDC dc = CreateCompatibleDC(nullptr);
    SelectObject(dc, reinterpret_cast<HGDIOBJ>(app->state.bmpPanelSpare));
    BitBlt(panel, listLeft, 0, sidebar, listH, dc, listLeft, 0, SRCCOPY);
    DeleteDC(dc);

    // --- 2. band backgrounds (0x414696 / 0x414757) ------------------------
    HPEN pen = CreatePen(
        PS_SOLID, 1,
        app->ThemeColor(UiThemeColor::PanelHeader));
    HBRUSH brush = CreateSolidBrush(
        app->ThemeColor(UiThemeColor::PanelHeader));
    HGDIOBJ oldPen = SelectObject(panel, pen);
    HGDIOBJ oldBrush = SelectObject(panel, brush);
    unsigned char* flags = app->PanelRowFlags() + 1;
    for (int y = 30; y < kBandLastY; y += kBandH * 2, flags += 2) {
        if (*flags)
            Rectangle(panel, listLeft, y, listW, y + kRowH);
    }
    SelectObject(panel, oldPen);
    DeleteObject(pen);
    SelectObject(panel, oldBrush);
    DeleteObject(brush);

    HPEN pen2 = CreatePen(
        PS_SOLID, 1,
        app->ThemeColor(UiThemeColor::PanelBody));
    HBRUSH brush2 = CreateSolidBrush(
        app->ThemeColor(UiThemeColor::PanelBody));
    SelectObject(panel, pen2);
    SelectObject(panel, brush2);
    flags = app->PanelRowFlags();
    for (int y = 16; y < kBandLastY; y += kBandH * 2, flags += 2) {
        if (*flags)
            Rectangle(panel, listLeft, y, listW, y + kRowH);
    }
    SelectObject(panel, oldPen);
    DeleteObject(pen2);
    SelectObject(panel, oldBrush);
    DeleteObject(brush2);

    // --- 3. row labels + grid lines (0x414812) -----------------------------
    const int rows = layout.FrameColumns(app->SidebarWidth());
    if (rows > 0) {
        // Reuse the font and pen across the ruler instead of allocating
        // GDI objects for each frame label and grid line.
        const auto font = CreateFontA(-12, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, SHIFTJIS_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH,
            app->EnglishUI() ? "Arial" : "MS PGothic");
        const auto previousFont = font ? SelectObject(panel, font) : nullptr;
        const auto previousPen = SelectObject(panel, GetStockObject(DC_PEN));
        const auto previousPenColor = GetDCPenColor(panel);
        const auto previousTextColor = GetTextColor(panel);
        const auto previousBackground = SetBkMode(panel, TRANSPARENT);
        const auto drawLabel = [&](int frame, int x, COLORREF color) {
            if (!previousFont || previousFont == HGDI_ERROR) return;
            char label[16];
            const auto length = sprintf_s(label, "%-4d", frame);
            SetTextColor(panel, color);
            TextOutA(panel, x - 3, 3, label, length);
        };

        const int playbackFps = app->PlaybackTiming().playbackFps;
        int x = kGridX0 + layout.NameColumnShift();
        int cursor = app->CurrentFrame();
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        if (timeline_navigation::scrubOwner == app) cursor = timeline_navigation::scrubFrame;
#endif
        for (int idx = 0; idx < rows; ++idx) {
            const auto wideFrame = std::int64_t(scroll) + idx;
            if (wideFrame > frame_limits::maximum) break;
            const auto n = static_cast<std::int32_t>(wideFrame);
            COLORREF color;
            if (n == cursor) {
                color = app->state.themeColors[30];
                drawLabel(n, x, color);
            } else if (timeline_ruler::IsSecond(n, playbackFps)) {
                color = app->ThemeColor(UiThemeColor::Accent);
                if (timeline_ruler::Label(n, playbackFps)) drawLabel(n, x, color);
            } else if (timeline_ruler::Label(n, playbackFps)) {
                color = app->state.themeColors[31];
                drawLabel(n, x, app->state.themeColors[33]);
            } else {
                color = app->state.themeColors[32];
            }
            SetDCPenColor(panel, color);
            MoveToEx(panel, x, kGridTopY, nullptr);
            LineTo(panel, x, listH);
            x += layout.FramePitch();
        }
        SetDCPenColor(panel, previousPenColor);
        SelectObject(panel, previousPen);
        SetTextColor(panel, previousTextColor);
        SetBkMode(panel, previousBackground);
        if (previousFont && previousFont != HGDI_ERROR) SelectObject(panel, previousFont);
        if (font) DeleteObject(font);
    }

    // --- 4. clear the hit maps (0x414986 / 0x4149CB) -----------------------
    // Hit maps are column-major. Only cells inside the published frame
    // interval are addressable by the current gesture.
    timeline_rows::detail::painted.app = nullptr;
    timeline_rows::detail::folded.clear();
    const auto cellCount = std::size_t(rows) * timeline_rows::RowCount;
    std::fill_n(app->state.rowHitBone, cellCount, 0);
    std::fill_n(app->state.rowHitMorph, cellCount, 0);
    std::fill_n(app->state.rowHitIk, cellCount, 0);
    std::fill_n(app->state.rowHitAcc, std::size(app->state.rowHitAcc), -1);
    std::fill_n(app->state.rowHitBand0, timeline_rows::RowCount, -1);
    std::fill_n(app->state.rowHitBand1, timeline_rows::RowCount, -1);
    std::fill_n(app->state.rowHitBand2, timeline_rows::RowCount, -1);
    std::fill_n(app->state.rowHitBand3, timeline_rows::RowCount, -1);

    // --- 5. icon DC over the icon sheet (0x414A1F) -------------------------
    HDC icons = CreateCompatibleDC(nullptr);
    SelectObject(icons, reinterpret_cast<HGDIOBJ>(app->state.bmpRes101));

    // Shared scrollbar + selection-box + refresh tail (0x415C6B..0x415E64).
    // a/b are the two "list length + 20" nMax candidates (second one is the
    // this+0x9E16C clamp applied only in bone-edit mode; both branches pass
    // it, which is a no-op difference for display mode since a == b there).
    auto FinishPanel = [&](std::uint32_t a, std::uint32_t b) {
        const std::int64_t pos=scroll;
        // x64 @0x7FF7CB482963：SCROLLINFO 内嵌在 app+0x1430（cbSize=1Ch、
        // fMask=SIF_ALL），nPage/nPos 落在 app+0x1440/0x1444；HandleHScroll
        // （0x7FF7CB45E060）case 2/3/5 回读的就是这两格。x86 原版把这块临时
        // 结构放在 app+0x960 暂存区、靠地址重叠留住 nPage/nPos——该字节地址
        // 在 x64 布局上不是状态字段（与附属物轨道指针重叠），所以这里改成
        // 局部对象 + 关键字段别名回写状态域（427 竖条的惯用法，见 wm_paint.cpp）。
        SCROLLINFO scrollInfo{};
        scrollInfo.cbSize = sizeof(scrollInfo);
        scrollInfo.fMask = SIF_ALL;
        scrollInfo.nMin=(std::min)(negative_frames::Earliest(app),scroll);
        std::uint32_t nMax=static_cast<std::uint32_t>((std::max)(std::int64_t(0),std::int64_t(pos)+rows));
        if (nMax < a) nMax = a;
        if (nMax < b) nMax = b;
        const std::uint32_t mid =
            static_cast<std::uint32_t>((std::max)(0,app->CurrentFrame())) +
            static_cast<std::uint32_t>(rows / 2);
        if (nMax < mid) nMax = mid;
        scrollInfo.nMax = static_cast<int>((std::min)(nMax,std::uint32_t(frame_limits::maximum))) - 1;
        scrollInfo.nPage = static_cast<DWORD>(rows);
        scrollInfo.nPos = static_cast<int>(pos);
        // 别名回写：不回写则 page/thumb 滚动读到 0，SB_PAGEUP/DOWN 不动、
        // SB_THUMBPOSITION 每次都跳到绝对滑块位置（x64 里这两格永驻 app 结构）。
        app->state.timelineScrollNPage =
            static_cast<std::int32_t>(scrollInfo.nPage);
        app->state.timelineScrollNPos = scrollInfo.nPos;
        SetScrollInfo(GetDlgItem(static_cast<HWND>(app->Hwnd()), panel::kTimelineHScroll), SB_CTL,
                      &scrollInfo,
                      TRUE);

        RECT rc = client;
        if (app->SelectionBoxDragging() != 0 &&
            app->TimelineSelectionChanged() == 0) {
            HPEN box = CreatePen(PS_SOLID, 1, 0x969696);
            SelectObject(panel, box);
            int x2 = layout.DesignX(app->MouseX()) - 6;
            int y2 = layout.DesignY(app->MouseY()) - kTimelineGridTop;
            if (x2 < listLeft) x2 = listLeft;
            if (y2 < 17) y2 = 17;
            if (x2 > sidebar - 28) x2 = sidebar - 28;
            y2 = std::min(y2, layout.DesignPixels(layout.timelineBottom - layout.GridTop()) - 3);
            const int ax = app->SelectionBoxAnchorX();
            const int ay = app->SelectionBoxAnchorY();
            MoveToEx(panel, ax, ay, nullptr);
            LineTo(panel, ax, y2);
            LineTo(panel, x2, y2);
            LineTo(panel, x2, ay);
            LineTo(panel, ax, ay);
            SelectObject(panel, oldPen);
            DeleteObject(box);
        }
        negative_frames::Draw(app,panel,icons,rows,listH);
        DeleteDC(icons);
        // Restoring editor layout after isolated sampling must not evaluate
        // scale transforms or replace authored readouts through this tail.
        if (refreshView && !FrameEditorViewportRebuilding(app) && !negative_frames::BoundDragActive(app))
            PostViewRefresh(app);
        rc.bottom = layout.timelineBottom;
        rc.left = layout.Pixels(6);
        rc.top = layout.GridTop();
        rc.right = app->SidebarWidth() - layout.Pixels(19);
        InvalidateRect(static_cast<HWND>(app->Hwnd()), &rc, FALSE);
    };

    const int dragOffset = negative_frames::NativeDragOffset(app);
    timeline_rows::detail::PaintedHits hits{app, app->MainWindow(), app->SceneGeneration(), scroll, rows};
    if (app->state.optflag[0] != 0) {
        // --- 6a. display mode: four fixed bands + accessory bands ----------
        const std::int64_t limit = std::int64_t(scroll) + rows;
        timeline_rows::VisitFixed(*app, (1u << timeline_rows::FixedRows) - 1,
            [&](auto kind, auto* keys, auto& map) {
                hits.pools[kind] = timeline_rows::detail::PoolOwner(keys);
                DrawBandList(app, panel, icons, keys, 17 + int(kind) * kBandH, map, rows, dragOffset, iconLeft);
                return true;
            });
        // accessory bands (0x414DC7..0x414F17)
        // state.jointLineMap is the 0x9DA50 array: 0x414DB1
        // `lea eax,[esi+9DA50h]` reads the SAME 200-int array
        // PostLanguageSweep memsets to -1 before the joint walk - dual use as
        // the accessory band index source.  (An earlier revision read
        // 0x9D9D0, which stays zero, so the idx<0 break never fired and the
        // band loop dereferenced a null accessory slot at startup.)
        const std::int32_t* idxArr = app->state.jointLineMap;
        int band = 0;
        int bandY = kAccY0;
        while (bandY < kAccLastY) {
            const int idx = idxArr[band];
            if (idx < 0 || idx >= int(std::size(app->state.accKeyTracks)))
                break;
            mdl::AccessoryKey* list = app->AccessoryKeys(idx);
            if (list == nullptr)  // TEMP(build fix): see DrawBandList note
                break;
            int record = 0;
            if (static_cast<std::int32_t>(list[0].frame) < limit) {
                for (;;) {
                    const mdl::AccessoryKey& key = list[record];
                    const auto row = PreviewFrame(dragOffset, key.frame, key.selected != 0) - scroll;
                    if (row >= 0 && row < rows) {
                        const int x = MainPanelVerticalLayout::FramePitch() * int(row) + iconLeft;
                        BitBlt(panel, x, bandY, kIcon, kIcon, icons, kSheetMaskX, 0,
                               SRCAND);
                        BitBlt(panel, x, bandY, kIcon, kIcon, icons,
                               key.selected ? kSheetOnX : kSheetOffX,
                               0, SRCPAINT);
                        app->state.rowHitAcc[static_cast<unsigned>(band) +
                                             200u * row] = record;
                    }
                    const int next = static_cast<int>(key.next);
                    record = next;
                    if (next == 0 ||
                        PreviewFrame(dragOffset, list[next].frame, list[next].selected != 0) >= limit)
                        break;
                }
            }
            ++band;
            bandY += kBandH;
        }
        const std::uint32_t len =
            static_cast<std::uint32_t>(app->LastRegisteredFrame()) + 20;
        timeline_rows::detail::painted = hits;
        FinishPanel(len, len);
    } else {
        // --- 6b. bone-edit mode: bone / morph / IK lists -------------------
        unsigned char* model = CurrentModel(app);
        const std::int64_t limit = std::int64_t(scroll) + rows;

        // model display/IK list (model+0x26E8) - 0x414F6F..0x415122
        mdl::DisplayKey* displayKeys = mdl::DisplayKeys(model);
        const int displayRow = mdl::Mdl(model)->boneListSelLine;
        if (displayRow > 0 && displayRow < 200 &&
            static_cast<std::int32_t>(displayKeys[0].frame) < limit) {
            int record = 0;
            for (;;) {
                const mdl::DisplayKey& key = displayKeys[record];
                const auto row =
                    PreviewFrame(dragOffset, key.frame, key.allocated != 0) - scroll;
                if (row >= 0 && row < rows) {
                    const int x = MainPanelVerticalLayout::FramePitch() * int(row) + iconLeft;
                    const int y = kBandH * displayRow + 17;
                    BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetMaskX, 0, SRCAND);
                    BitBlt(panel, x, y, kIcon, kIcon, icons,
                           key.allocated ? kSheetOnX : kSheetOffX,
                           0, SRCPAINT);
                    app->state.rowHitIk[displayRow + 200 * row] =
                        record != 0 ? record : -10;
                }
                const int next = static_cast<int>(key.next);
                record = next;
                if (next == 0 ||
                    PreviewFrame(dragOffset, displayKeys[next].frame, displayKeys[next].allocated != 0) >= limit)
                    break;
            }
        }

        // morph list (model+0x26E4, 20-byte records) - 0x415129..0x41557A
        mdl::ModelRecord* modelRecord = mdl::Mdl(model);
        hits.model = modelRecord;
        hits.slot = app->SelectedModelSlot();
        hits.scroll = modelRecord->boneListPos;
        hits.pools = timeline_rows::detail::ModelPools(*modelRecord);
        if (static_cast<std::int32_t>(modelRecord->morphCount) > 0) {
            mdl::MorphKey* morphList = mdl::MorphKeys(model);
            const morph_display::Rows morphRows(modelRecord);
            std::int32_t* mapMorph = app->state.rowHitMorph;
            const std::int32_t morphCnt =
                static_cast<std::int32_t>(modelRecord->morphCount);
            for (int head = 0; head < morphCnt; ++head) {
                if (static_cast<std::int32_t>(morphList[head].frame) >= limit ||
                    !morphRows.Any(head, [](int) { return true; }))
                    continue;
                int rec = head;
                for (;;) {
                    mdl::MorphKey& key = morphList[rec];
                    const auto row =
                        PreviewFrame(dragOffset, key.frame, key.allocated != 0) - scroll;
                    if (row >= 0 && row < rows) {
                        // Resolve selection once for the shared key. A row
                        // outside the box must not undo another row's hit.
                        if (rangeSelection && app->TimelineRangeFirstOffset() <= row &&
                            row < app->TimelineRangeLastOffset() &&
                            morphRows.Any(head, [&](int link) {
                                const int trackRow = link < 0 ? -link : link;
                                return trackRow < app->TimelineRangeLastBase() &&
                                    app->TimelineRangeFirstBase() <= trackRow;
                            })) {
                            key.allocated = static_cast<std::uint8_t>(*rangeSelection);
                        }
                        // row drawing (0x415231..0x4154B1)
                        const int x = MainPanelVerticalLayout::FramePitch() * int(row) + iconLeft;
                        morphRows.ForEach(head, [&](int link) {
                            if (link < 0) timeline_rows::detail::folded.push_back(
                                {std::uint32_t(rec), std::uint8_t(row), std::uint8_t(-link), false});
                            if (key.allocated != 0) {
                                if (link >= 0) {
                                    const int y = kBandH * link + 17;
                                    BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetMaskX, 0,
                                           SRCAND);
                                    BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetOnX, 0,
                                           SRCPAINT);
                                } else {
                                    const int y = 17 - kBandH * link;
                                    BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetMaskX, 0,
                                           SRCAND);
                                    BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetNegX, 0,
                                           SRCPAINT);
                                    mapMorph[200 * row - link] = -1;
                                }
                            } else if (link >= 0) {
                                if (mapMorph[200 * row + link] >= 0) {
                                    const int y = kBandH * link + 17;
                                    BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetMaskX, 0,
                                           SRCAND);
                                    BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetOffX, 0,
                                           SRCPAINT);
                                }
                            } else if (mapMorph[200 * row - link] >= 0) {
                                const int y = 17 - kBandH * link;
                                BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetMaskX, 0,
                                       SRCAND);
                                BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetAltX, 0,
                                       SRCPAINT);
                                mapMorph[200 * row - link] = -2;
                            }
                            // final map write (0x4154CB)
                            if (link >= 0)
                                mapMorph[200 * row + link] = rec != 0 ? rec : -10;
                        });
                    }
                    const int next = static_cast<int>(key.next);
                    rec = next;
                    if (next == 0 ||
                        PreviewFrame(dragOffset, morphList[next].frame, morphList[next].allocated != 0) >= limit)
                        break;
                }
            }
        }

        // IK list (model+0x26E0, 60-byte records) - 0x41557A..0x415C6B
        const std::int32_t ikCnt =
            static_cast<std::int32_t>(mdl::Mdl(model)->boneCount);
        const std::uint32_t* ikLinks = mdl::Mdl(model)->boneKeyIndices;
        if (ikCnt > 0 && ikLinks) {
            const timeline_rows::BoneRows boneRows(app, modelRecord);
            std::array<int, timeline_rows::RowCount> links;
            mdl::BoneKey* ikList = mdl::BoneKeys(model);
            mdl::BoneRecord* bones = mdl::Bones(model);
            std::int32_t* mapIk = app->state.rowHitBone;  // old name kMapIk
            for (int head = 0; head < ikCnt; ++head) {    // chain-head index (x)
                if (static_cast<std::int32_t>(ikList[head].frame) >= limit)
                    continue;
                // Collect at most one occurrence per visible row. Walk the
                // key chain once and resolve the mark before drawing any copy.
                unsigned count = 0;
                bool inRange = false;
                boneRows.ForEach(head, [&](int link) {
                    links[count++] = link;
                    const int line = link < 0 ? -link : link;
                    if (rangeSelection && app->TimelineRangeFirstBase() <= line &&
                        line < app->TimelineRangeLastBase()) inRange = true;
                });
                if (!count) continue;
                int rec = head;
                for (;;) {
                    mdl::BoneKey& key = ikList[rec];
                    const auto row = PreviewFrame(dragOffset, key.frame, key.allocated != 0) - scroll;
                    if (row >= 0 && row < rows) {
                        if (inRange && app->TimelineRangeFirstOffset() <= row &&
                            row < app->TimelineRangeLastOffset())
                            key.allocated = static_cast<std::uint8_t>(*rangeSelection);
                        const int sheetY = key.physicsDisabled == 0 && bones[head].hasRigidBody ? kIcon : 0;
                        const int x = MainPanelVerticalLayout::FramePitch() * int(row) + iconLeft;
                        for (unsigned i = 0; i < count; ++i) {
                            const int link = links[i], line = link < 0 ? -link : link;
                            const int y = kBandH * line + 17;
                            auto& hit = mapIk[200 * row + line];
                            const bool selected = key.allocated != 0;
                            const bool aggregate = link < 0;
                            if (aggregate) timeline_rows::detail::folded.push_back(
                                {std::uint32_t(rec), std::uint8_t(row), std::uint8_t(line), true});
                            // A selected member takes precedence over later
                            // unselected members sharing the same header.
                            const bool marked = selected || (aggregate && hit == -1);
                            // A mixed header has one icon but two independent
                            // hit maps. Preserve the morph selection on screen.
                            const bool highlight = marked || (aggregate && app->state.rowHitMorph[200 * row + line] == -1);
                            if (aggregate || selected || hit >= 0) {
                                const int icon = aggregate ? (highlight ? kSheetNegX : kSheetAltX)
                                                           : (selected ? kSheetOnX : kSheetOffX);
                                BitBlt(panel, x, y, kIcon, kIcon, icons, kSheetMaskX, sheetY, SRCAND);
                                BitBlt(panel, x, y, kIcon, kIcon, icons, icon,
                                       aggregate && highlight ? 0 : sheetY, SRCPAINT);
                            }
                            hit = aggregate ? (marked ? -1 : -2) : (rec ? rec : -10);
                        }
                    }
                    const int next = static_cast<int>(key.next);
                    rec = next;
                    if (next == 0 ||
                        PreviewFrame(dragOffset, ikList[next].frame, ikList[next].allocated != 0) >= limit)
                        break;
                }
            }
        }
        const std::uint32_t a =
            static_cast<std::uint32_t>(mdl::Mdl(model)->maxFrame) + 20;
        const std::uint32_t b =
            static_cast<std::uint32_t>(app->LastRegisteredFrame()) + 20;
        timeline_rows::detail::painted = hits;
        FinishPanel(a, b);
    }
}

void PanelPaint(MMDApp* app) {
    interpolation_ui::RefreshInterval(app);
    PaintTimelinePanel(app, true);
}

void PaintTimelineKeys(MMDApp* app) { PaintTimelinePanel(app, false); }

void timeline_press::ApplyRangeAndPaint(MMDApp* app, bool select) {
    PaintTimelinePanel(app, true, select);
}

}  // namespace mikumikustudio
