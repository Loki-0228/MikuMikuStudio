// MAINTENANCE: production editor behind include/mikumikustudio/animation_curve_editor.hpp.
// This file owns the shared modeless Win32 curve window used by the host and by
// MMV.  It depends on the pure-CPU curve core (animation_curve.cpp) only; it
// does not include any other port header, so both callers can link it unchanged.
//
// Design notes
// ------------
// * Every mutation of the channel data goes through Source::apply.  A failed
//   apply leaves the editor state exactly as it was and only writes an error
//   line into the status control, so background tests never see a message box.
// * Sources may use the host's common journal, with read-only canonical
//   refresh after traversal. Other sources keep local snapshot stacks and
//   commit each step with the same apply callback.
// * Switching source and re-activating the window re-read the source.  The
//   freshly read channels are adopted unchanged; the local undo stacks are only
//   dropped when the read data actually differs, which is what keeps an
//   external edit visible instead of being overwritten by a stale copy.
// * The window is modeless and fully silent while hidden: Open(owner, session,
//   false) shows nothing, pops nothing and reports every diagnostic through the
//   status control.
// * Comparison display (Source::comparisonEnabled and friends) is read-only
//   sugar around the same single-writer model: the main curve is the current
//   channel and the only editable one, while the comparison curves are drawn
//   behind it from data the editor never writes.  Switching a comparison mode
//   therefore calls no Source::apply at all.  A source that leaves the
//   comparison members empty keeps the plain control set and draws its visible
//   background channels. See include/mikumikustudio/animation_curve_comparison.hpp
//   for the exact non-constant rule the range filter uses.
// * The channel tree groups tracks by stable collection paths. Checkboxes
//   control visibility, including all descendants of a collection; clicking a
//   leaf activates that curve without clearing other visible curves. Space
//   toggles visibility and Enter activates a leaf or expands a collection.
//   Rebuilding after a native read preserves expansion; reopening starts with
//   the source's requested bone branch. The active leaf carries a filled dot.
// * Comparison display is one segmented control of three touching push-like
//   segments in the visual order "same group - free - four groups".  The stored
//   mode values keep their meaning (1 same group, 2 four groups, 3 free), so
//   only the visual order is 1-3-2.  One click picks a segment, which is what
//   makes it the highlighted one.  The off state is internal only: it is what a
//   source without comparison support holds, and no window offers an off entry.
// * The display flag Channel::selected is the whole truth of what is drawn: a
//   tick means "this curve is on screen".  An automatic segment is a way to
//   compute that set, so picking it writes the result into the flags
//   (MaterializeCompareMask), keeps the main curve visible, and also restores
//   the active curve to Source::initialMainChannel.  A manual show/hide and a
//   double click leave the automatic segment: they move the display to the free
//   segment first, which carries the set that is on screen right now, and then
//   change only the row they name - the active curve is theirs to keep.  The
//   range filter button follows the same rule: one click, one run, its result
//   written into the flags and shown through the free segment, without moving
//   the active curve.  A refused mode write changes nothing at all and reports
//   the reason, and no mode path ever writes curve data.
// * The hint line above the status control explains the control under the
//   pointer.  It is a control of its own, so a hover can never overwrite the
//   persistent status or error text; leaving the control clears the hint only.
//
// Control ids (children of the editor window; the regression test in
// tests/animation_curve_editor_tests.cpp mirrors these numbers):
//   1001 source label        1002 source combo
//   1003 read motion         1004 write motion     1005 reserved
//   1006 view label          1007 view combo       1008 tool label
//   1009 tool combo          1010 fit all          1011 fit time
//   1012 shortcut toggle     1013 shortcut text
//   1014 channel label       1015 channel list     1016 select all channels
//   1020 curve canvas        1030 panel mode       1031 interval panel
//   1032 MMD readout
//   1040 frame label         1041 frame edit       1042 value label
//   1043 value edit          1044 interpolation label 1045 interpolation combo
//   1046 tangent label       1047 tangent combo
//   1048 in slope label      1049 in slope edit
//   1050 out slope label     1051 out slope edit
//   1052 in weight label     1053 in weight edit
//   1054 out weight label    1055 out weight edit
//   1056 add key             1057 delete key        1058 apply key
//   1059 undo                1060 redo
//   1070 bake first label    1071 bake first edit  1072 bake last label
//   1073 bake last edit      1074 bake step label  1075 bake step edit
//   1076 bake run
//   1080 status text         1081 compare label
//   1082 compare segment: same group (left)
//   1087 compare segment: free (middle)
//   1086 compare segment: four groups (right)
//   1083 compare range filter 1085 hover hint text
//
// The comparison controls exist only while the current source declares
// comparison support; LayoutEditor hides them and leaves the other rows where
// they were for every other source.  The hint line exists for every source.
//
// Test hooks (WM_APP, answered by the editor window; read-only geometry on top
// of the real message paths used by background tests):
//   kHookPointForKey  = WM_APP+300  wParam = key index in the active channel,
//                                   returns MAKELPARAM(canvas client x, y) or
//                                   (-1,-1) when the key is not visible.
//   kHookPointForFrame= WM_APP+301  wParam = frame, returns the canvas client
//                                   point of that frame at the active key value.
//   kHookMmdControls  = WM_APP+302  lParam = double[4], returns TRUE when the
//                                   MMD panel can show the selected interval and
//                                   fills the displayed 0..127 controls.
//   kHookKeyCount     = WM_APP+303  wParam = channel index or -1 for the active
//                                   channel, returns the key count, or -1.
//   kHookView         = WM_APP+304  lParam = double[4] {timeStart, timeEnd,
//                                   valueLow, valueHigh}, returns viewMode.
//   kHookBarPoint     = WM_APP+305  wParam = 1 time bar / 2 value bar,
//                                   lParam = 0 centre, 1 low end, 2 high end,
//                                   returns MAKELPARAM(client x, y) of that
//                                   range-bar segment.
//   kHookFocusId      = WM_APP+306  returns the control id that currently has
//                                   the keyboard focus, 0 for the editor
//                                   window itself, -1 for no focus.
//   kHookCompare      = WM_APP+308  lParam = int[12]: [0] comparison mode,
//                                   [1] main channel index or -1, [2] drawn
//                                   comparison curve count, [3..10] their
//                                   channel indices, [11] hidden channel count.
//                                   Returns the mode.
//   kHookCompareRange = WM_APP+309  lParam = double[3] {first, last, source}
//                                   with source 1 for the selected keys, 2 for
//                                   the range fields and 0 for no span at all.
//                                   Returns 1 when a span exists.
//   kHookChannelVisible = WM_APP+310 wParam = channel index, returns 1 when the
//                                   curve is shown, 0 when it is hidden and -1
//                                   for an index outside the channel list.
//   kHookHoverHint    = WM_APP+311  returns the hint currently shown, 0 for
//                                   none: 1 channel list, 2 comparison mode,
//                                   3 range filter, 4 add key, 5 delete key,
//                                   6 apply key, 7 canvas, 8 MMD handles,
//                                   9 time bar, 10 value bar.
//   WM_APP+398       returns native construction evidence: bit 0 means the
//                    outer CreateWindowEx returned; bit 1 means the complete
//                    native controls and subclasses were installed.
//
// Playhead: while the window is visible and Session::currentFrame is set, a
// WM_TIMER tick about 25 times a second repaints only the columns the playhead
// left and entered.  A hidden editor runs no timer and repaints nothing, and a
// tick never reads or writes channel data.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>
#include <windowsx.h>
#include <objidl.h>
#include "mikumikustudio/gdiplus_compat.hpp"

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

#include "mikumikustudio/animation_curve_comparison.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "../animation/curve_preset.hpp"
#include "mikumikustudio/interpolation_link.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <limits>
#include <locale.h>
#include <map>
#include <optional>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "curve_editor_theme.hpp"
#include "interpolation_curve_handles.hpp"
#include "curve_editor_selection.hpp"
#include "curve_editor_segments.hpp"
#include "curve_editor_scrub.hpp"
#include "curve_editor_axis.hpp"
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "curve_editor_gestures.hpp"
#endif
#include "curve_editor_value_panel.hpp"
#include "curve_editor_channel_scroll.hpp"
#include "ui_control_layout.hpp"


#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace mikumikustudio {
namespace curve_editor {
namespace {

using animation_curve::Interpolation;
using animation_curve::Key;
using animation_curve::Sample;
using animation_curve::Tangent;
using animation_curve::Track;
using curve_comparison::IsConstantOverRange;
using curve_comparison::IsVarying;

// ---------------------------------------------------------------------------
// Layout constants, all in logical pixels at 96 DPI.
// ---------------------------------------------------------------------------
constexpr int kMargin = 8;
constexpr int kGap = 6;             // never below the 4 logical pixel minimum
constexpr int kRowHeight = 22;
constexpr int kButtonHeight = 24;
constexpr int kStatusHeight = 24;
constexpr int kHintHeight = 20;
constexpr int kChannelWidth = 210;
constexpr int kBarThickness = 36;   // time bar at the bottom, value bar at the right
constexpr int kMmdSquare = 168;
constexpr int kMmdColumn = 340;
constexpr int kHelpHeight = 96;
constexpr int kMinimumClientWidth = 820;
constexpr int kMinimumClientHeight = 560;
constexpr int kDefaultClientWidth = 1180;
constexpr int kDefaultClientHeight = 760;
constexpr int kUndoDepth = 64;
constexpr double kMinimumTimeSpan = 1.0;
constexpr double kMinimumValueSpan = 1.0e-5;
constexpr double kFramesPerSecond = 30.0;
constexpr double kHandleHitRadius = 5.0;
constexpr int kHandleSize = 7;      // key square, logical pixels
// Three persistent handle modes, followed by four one-shot slope presets.
constexpr int kTangentAutomatic = 2;
constexpr int kTangentFlat = 3;
constexpr int kTangentEaseIn = 5;
constexpr int kTangentEaseOut = 6;
constexpr int kGripSize = 9;        // range bar end grip, logical pixels

enum : int {
    kIdSourceLabel = 1001, kIdSourceCombo = 1002,
    kIdReadMotion = 1003, kIdWriteMotion = 1004,
    kIdViewLabel = 1006, kIdViewCombo = 1007, kIdToolLabel = 1008, kIdToolCombo = 1009,
    kIdFitAll = 1010, kIdFitRange = 1011, kIdShortcutToggle = 1012, kIdShortcutText = 1013,
    kIdChannelLabel = 1014, kIdChannelList = 1015, kIdChannelAll = 1016, kIdChannelInvert = 1017,
    kIdCanvas = 1020, kIdPlay = 1021, kIdPreviousFrame = 1022, kIdNextFrame = 1023,
    kIdTimelineFrame = 1024, kIdSeekFrame = 1025,
    kIdPreviousKey = 1026, kIdNextKey = 1027,
    kIdMiniMode = 1030, kIdMmdPanel = 1031, kIdMmdReadout = 1032,
    kIdMmdX1 = 1096, kIdMmdY1 = 1097, kIdMmdX2 = 1098, kIdMmdY2 = 1099,
    kIdFrameLabel = 1040, kIdFrameEdit = 1041,
    kIdValueLabel = 1042, kIdValueEdit = 1043,
    kIdInterpolationLabel = 1044, kIdInterpolationCombo = 1045,
    kIdTangentLabel = 1046, kIdTangentCombo = 1047,
    kIdInSlopeLabel = 1048, kIdInSlopeEdit = 1049,
    kIdOutSlopeLabel = 1050, kIdOutSlopeEdit = 1051,
    kIdInWeightLabel = 1052, kIdInWeightEdit = 1053,
    kIdOutWeightLabel = 1054, kIdOutWeightEdit = 1055,
    kIdAddKey = 1056, kIdDeleteKey = 1057, kIdApplyKey = 1058,
    kIdUndo = 1059, kIdRedo = 1060,
    kIdBakeFirstLabel = 1070, kIdBakeFirstEdit = 1071,
    kIdBakeLastLabel = 1072, kIdBakeLastEdit = 1073,
    kIdBakeStepLabel = 1074, kIdBakeStepEdit = 1075,
    kIdBakeRun = 1076,
    kIdStatus = 1080,
    kIdCompareLabel = 1081, kIdCompareSameGroup = 1082,
    kIdCompareFilter = 1083,
    kIdHoverHint = 1085, kIdCompareAllGroups = 1086, kIdCompareFree = 1087,
    kIdMouseReadout = 1095,
};

// Where the span a filter run uses comes from.
enum : int { kSpanNone = 0, kSpanKeys = 1, kSpanFields = 2 };

constexpr UINT kHookPointForKey = WM_APP + 300;
constexpr UINT kHookPointForFrame = WM_APP + 301;
constexpr UINT kHookMmdControls = WM_APP + 302;
constexpr UINT kHookKeyCount = WM_APP + 303;
constexpr UINT kHookView = WM_APP + 304;
constexpr UINT kHookBarPoint = WM_APP + 305;
constexpr UINT kHookFocusId = WM_APP + 306;
constexpr UINT kHookPlayheadState = WM_APP + 307;
constexpr UINT kHookCompare = WM_APP + 308;
constexpr UINT kHookCompareRange = WM_APP + 309;
constexpr UINT kHookChannelVisible = WM_APP + 310;
constexpr UINT kHookHoverHint = WM_APP + 311;

// Playhead refresh.  The timer only repaints the columns the playhead leaves
// and enters; it never reads or writes channel data.
constexpr UINT_PTR kPlayheadTimer = 1;
constexpr UINT kPlayheadIntervalMs = 40;  // about 25 Hz
constexpr UINT kSourceChangedMessage = WM_APP + 401;
constexpr UINT kInterfaceScaleMessage = WM_APP + 402;
constexpr UINT kDpiChangedMessage = 0x02E0; // WM_DPICHANGED at WINVER 0x0601.
thread_local int g_interfacePercent = 100;
constexpr UINT_PTR kSourceChangedTimer = 2;
// Key frames are std::int32_t in the curve core, so this is the largest frame
// the editor accepts from an edit box or a drag.
constexpr long long kMaximumFrame = 2147483647;

const wchar_t kEditorClass[] = L"MikuMikuStudioCurveEditorWindow";
const wchar_t kCanvasClass[] = L"MikuMikuStudioCurveCanvasWindow";
const wchar_t kMmdClass[] = L"MikuMikuStudioCurveMmdWindow";

// ---------------------------------------------------------------------------
// Localisation.  Language 0 is Japanese, 1 English, 2 Chinese.
// ---------------------------------------------------------------------------
enum Str {
    StrTitle, StrSource, StrReadMotion, StrWriteMotion,
    StrView, StrViewValue, StrViewSpeed, StrTool, StrToolSelect, StrToolPan,
    StrFitAll, StrFitRange, StrShortcuts, StrShortcutsText,
    StrChannels, StrSelectAll, StrInvertSelection, StrMmdTitle, StrKeyFrame, StrKeyValue,
    StrInterpolation, StrTangent, StrInSlope, StrOutSlope, StrInWeight, StrOutWeight,
    StrAddKey, StrDeleteKey, StrApply, StrUndo, StrRedo,
    StrBakeFirst, StrBakeLast, StrBakeStep, StrBakeRun,
    StrStep, StrLinear, StrBezier,
    StrTanFree, StrTanAligned, StrTanFlat, StrTanLinear, StrTanAutomatic, StrTanEaseIn, StrTanEaseOut,
    StrReady, StrNoSource, StrNoRead, StrNoApply, StrReadFailed, StrApplyRejected, StrSourceChanged, StrSelectionChanged,
    StrInvalidTrack, StrNeedChannel, StrNoSelection, StrFrameExists, StrFrameSelected,
    StrInvalidFrame,
    StrInvalidNumber, StrDragConflict, StrDragNativeValueLocked, StrDragNativeFrameZeroLocked, StrAdded, StrDeleted, StrMoved, StrSelectedKeys,
    StrUndone, StrRedone, StrNothingUndo, StrNothingRedo, StrBakeDone, StrBakeFailed,
    StrNoChannels, StrMotionReadDone, StrMotionWriteDone, StrMotionFailed,
    StrMmdNoInterval, StrMmdDiscrete, StrMmdStep, StrMmdEqual, StrMmdOvershoot,
    StrDiscreteNoSpeed, StrNoKeys, StrSingleKeyForFrame, StrCleared,
    StrCompare, StrCompareSameGroup, StrCompareAllGroups, StrCompareFree,
    StrCompareFilter, StrCompareRangeHead, StrCompareFromKeys, StrCompareFromFields,
    StrCompareKeptHead, StrCompareKeptTail, StrCompareNoRange, StrCompareFilterFree,
    StrCompareEmptyCurve,
    StrCompareModeHead, StrCompareModeFailed,
    StrHiddenCurve,
    StrChannelShown, StrChannelHidden, StrActiveCurve,
    StrHintChannelList, StrHintCompareMode, StrHintCompareFilter,
    StrHintAddKey, StrHintDeleteKey, StrHintApplyKey, StrHintInterpolation, StrHintTangent,
    StrHintCanvas, StrHintMmdHandles, StrHintTimeBar, StrHintValueBar, StrHintNavigation,
    StrHistoryUnavailable,StrHistoryFailed,StrHistoryRefreshPending,StrHistoryRefreshChanged
};

const wchar_t *T(unsigned language, Str id) {
    const bool zh = language == 2, en = language == 1;
    switch (id) {
    case StrHistoryUnavailable:return zh?L"宿主共同历史暂不可用。":en?L"The host history is unavailable.":L"ホストの共通履歴を利用できません。";
    case StrHistoryFailed:return zh?L"宿主拒绝了该编辑操作。":en?L"The host refused the editing operation.":L"ホストが編集操作を拒否しました。";
    case StrHistoryRefreshPending:return zh?L"操作已提交，正在等待重新读取数据。":en?L"The operation committed; data refresh is pending.":L"操作は確定済みです。データの再読込を待っています。";
    case StrHistoryRefreshChanged:return zh?L"刷新期间共同历史已变化，正在等待重新读取数据。":en?L"History changed during refresh; a new read is pending.":L"再読込中に共通履歴が変化しました。再読込を待っています。";
    case StrTitle: return zh ? L"曲线编辑器" : en ? L"Curve editor" : L"カーブエディター";
    case StrInvertSelection: return zh ? L"反选" : en ? L"Invert" : L"反転";
    case StrSource: return zh ? L"源" : en ? L"Source" : L"ソース";
    case StrReadMotion: return zh ? L"读取动作" : en ? L"Read motion" : L"モーション読込";
    case StrWriteMotion: return zh ? L"写入动作" : en ? L"Write motion" : L"モーション書出";
    case StrView: return zh ? L"视图" : en ? L"View" : L"表示";
    case StrViewValue: return zh ? L"数值贝塞尔" : en ? L"Value Bézier" : L"値ベジェ";
    case StrViewSpeed: return zh ? L"数值速度" : en ? L"Value speed" : L"値の速度";
    case StrTool: return zh ? L"工具" : en ? L"Tool" : L"ツール";
    case StrToolSelect: return zh ? L"选择" : en ? L"Select" : L"選択";
    case StrToolPan: return zh ? L"平移" : en ? L"Pan" : L"パン";
    case StrFitAll: return zh ? L"适配全部" : en ? L"Fit all" : L"全体表示";
    case StrFitRange: return zh ? L"适配时间" : en ? L"Fit time" : L"時間フィット";
    case StrShortcuts: return zh ? L"快捷键说明" : en ? L"Shortcuts" : L"ショートカット";
    case StrShortcutsText:
        return zh ? L"中键或空格加左键：双轴平移。滚轮纵移，Shift 横移，Alt 横缩，Ctrl 纵缩，Ctrl+Alt 双缩。Home 适配全部，F 适配时间，H 平移工具，V 选择工具。范围条中央拖动平移，两端拖动缩放；点击横条或纵条的中段或两端后，方向键执行同样的平移或缩放，按住 Shift 步长为十倍。Insert 添加，Delete 删除，Ctrl+Z 撤销，Ctrl+Y 或 Ctrl+Shift+Z 重做。点击或拖动顶部帧刻度切换主时间轴。Tab 在控件间移动焦点；输入框保留文字编辑快捷键。"
                  : en ? L"Middle button or Space+drag: two-axis pan. Wheel pans vertically, Shift pans horizontally, Alt zooms time, Ctrl zooms value, Ctrl+Alt zooms both. Home fits all, F fits the time, H selects the pan tool, V the select tool. Drag the range bar centre to pan and its ends to zoom; after clicking the middle or an end of the time or value bar the arrow keys pan or zoom the same way, ten times further with Shift. Insert adds, Delete removes, Ctrl+Z undoes, Ctrl+Y or Ctrl+Shift+Z redoes. Click or drag the top frame ruler to seek the main timeline. Tab moves focus; text fields retain their own editing keys."
                       : L"中ボタンまたはスペース＋ドラッグ：2 軸パン。ホイールは縦移動、Shift は横移動、Alt は時間ズーム、Ctrl は値ズーム、Ctrl+Alt は両方。Home で全体表示、F で時間フィット、H でパンツール、V で選択ツール。範囲バーの中央で移動、両端でズーム。時間バーまたは値バーの中央・両端をクリックした後は方向キーでも同じ移動・ズームができ、Shift で 10 倍になります。Insert で追加、Delete で削除、Ctrl+Z で元に戻し、Ctrl+Y または Ctrl+Shift+Z でやり直します。上部のフレーム目盛をクリック・ドラッグして移動します。Tab でフォーカスを移動します。入力欄は文字編集キーを保持します。";
    case StrChannels: return zh ? L"通道" : en ? L"Channels" : L"チャンネル";
    case StrSelectAll: return zh ? L"全选" : en ? L"Select all" : L"全選択";
    case StrMmdTitle: return zh ? L"MMD 速率" : en ? L"MMD rate" : L"MMD 補間率";
    case StrKeyFrame: return zh ? L"帧" : en ? L"Frame" : L"フレーム";
    case StrKeyValue: return zh ? L"数值" : en ? L"Value" : L"値";
    case StrInterpolation: return zh ? L"插值" : en ? L"Interpolation" : L"補間";
    case StrTangent: return zh ? L"切线" : en ? L"Tangent" : L"接線";
    case StrInSlope: return zh ? L"入斜率" : en ? L"In slope" : L"入力傾き";
    case StrOutSlope: return zh ? L"出斜率" : en ? L"Out slope" : L"出力傾き";
    case StrInWeight: return zh ? L"入权重" : en ? L"In weight" : L"入力重み";
    case StrOutWeight: return zh ? L"出权重" : en ? L"Out weight" : L"出力重み";
    case StrAddKey: return zh ? L"添加关键帧" : en ? L"Add key" : L"キー追加";
    case StrDeleteKey: return zh ? L"删除关键帧" : en ? L"Delete key" : L"キー削除";
    case StrApply: return zh ? L"应用" : en ? L"Apply" : L"適用";
    case StrUndo: return zh ? L"撤销" : en ? L"Undo" : L"元に戻す";
    case StrRedo: return zh ? L"重做" : en ? L"Redo" : L"やり直し";
    case StrBakeFirst: return zh ? L"起始帧" : en ? L"Start" : L"開始";
    case StrBakeLast: return zh ? L"结束帧" : en ? L"End" : L"終了";
    case StrBakeStep: return zh ? L"步长" : en ? L"Step" : L"間隔";
    case StrBakeRun: return zh ? L"烘焙选中通道" : en ? L"Bake selected channels" : L"選択チャンネルをベイク";
    case StrStep: return zh ? L"阶跃" : en ? L"Step" : L"ステップ";
    case StrLinear: return zh ? L"线性" : en ? L"Linear" : L"リニア";
    case StrBezier: return zh ? L"贝塞尔" : en ? L"Bezier" : L"ベジェ";
    case StrTanFree: return zh ? L"自由" : en ? L"Free" : L"フリー";
    case StrTanAligned: return zh ? L"对齐" : en ? L"Aligned" : L"整列";
    case StrTanFlat: return zh ? L"水平" : en ? L"Flat" : L"水平";
    case StrTanLinear: return zh ? L"拉直" : en ? L"Straighten" : L"直線化";
    case StrTanAutomatic: return zh ? L"自动" : en ? L"Automatic" : L"自動";
    case StrTanEaseIn: return zh ? L"缓入" : en ? L"Ease in" : L"イーズイン";
    case StrTanEaseOut: return zh ? L"缓出" : en ? L"Ease out" : L"イーズアウト";
    case StrReady: return zh ? L"就绪。" : en ? L"Ready." : L"準備完了。";
    case StrNoSource: return zh ? L"没有可用的源。" : en ? L"No source is available." : L"利用できるソースがありません。";
    case StrNoRead: return zh ? L"该源没有读取回调，编辑已禁用。" : en ? L"The source has no read callback; editing is disabled." : L"このソースには読み込みコールバックがなく、編集できません。";
    case StrNoApply: return zh ? L"该源没有写入回调，编辑已禁用。" : en ? L"The source has no apply callback; editing is disabled." : L"このソースには書き込みコールバックがなく、編集できません。";
    case StrReadFailed: return zh ? L"读取失败：" : en ? L"Read failed: " : L"読み込みに失敗しました：";
    case StrApplyRejected: return zh ? L"写入被拒绝，编辑状态未更改：" : en ? L"The write was rejected; the editing state is unchanged: " : L"書き込みが拒否されました。編集状態は変更されていません：";
    case StrSourceChanged: return zh ? L"主界面中的关键帧已更改，已刷新曲线。请重试本次编辑。" : en ? L"The main window changed the keys. Curves have been refreshed; retry this edit." : L"メイン画面でキーが変更されました。カーブを更新しました。編集をやり直してください。";
    case StrSelectionChanged: return zh ? L"关键帧选区已更改，已刷新参数。请重试本次编辑。" : en ? L"The key selection changed. Fields have been refreshed; retry this edit." : L"キーの選択が変更されました。パラメーターを更新しました。編集をやり直してください。";
    case StrInvalidTrack: return zh ? L"修改无效：" : en ? L"Invalid change: " : L"変更が無効です：";
    case StrNeedChannel: return zh ? L"请先选择一个通道。" : en ? L"Select a channel first." : L"先にチャンネルを選択してください。";
    case StrNoSelection: return zh ? L"没有选中的关键帧。" : en ? L"No keyframe is selected." : L"選択されたキーがありません。";
    case StrFrameExists: return zh ? L"该帧已有关键帧：" : en ? L"A key already exists at frame " : L"このフレームには既にキーがあります：";
    case StrInvalidFrame: return zh ? L"帧号必须是 0 到 2147483647 之间的整数。" : en ? L"The frame must be an integer from 0 to 2147483647." : L"フレームは 0～2147483647 の整数で入力してください。";
    case StrFrameSelected:
        // Pressing add on an existing frame selects that key instead of
        // writing anything, so this is an informational line, not an error.
        return zh ? L"该帧已有关键帧，已选中它：帧 " : en ? L"A key already exists at frame " : L"このフレームには既にキーがあります。選択しました：フレーム ";
    case StrInvalidNumber: return zh ? L"请输入有效数字。" : en ? L"Enter a valid number." : L"有効な数値を入力してください。";
    case StrDragConflict: return zh ? L"拖动被拒绝：目标帧与现有键冲突，关键帧未移动。" : en ? L"Drag rejected: the target frames collide with existing keys; no key moved." : L"ドラッグは拒否されました。移動先が既存のキーと衝突するため、キーは移動していません。";
    case StrDragNativeValueLocked: return zh ? L"原生插值模式仅支持左右拖动关键帧的帧号，不支持上下拖动修改单轴数值。修改独立通道数值请切换自由曲线。" : en ? L"Native interpolation only allows dragging frame timing; vertical value dragging is disabled. Switch to Free Curves to edit a single channel value." : L"ネイティブ補間ではフレームの左右移動のみ可能です。単軸の値を上下ドラッグで変更するには自由曲線に切り替えてください。";
    case StrDragNativeFrameZeroLocked: return zh ? L"原生插值模式下零帧关键帧不能拖动。修改独立通道数值请切换自由曲线。" : en ? L"Native interpolation does not allow dragging frame 0. Switch to Free Curves to edit a single channel value." : L"ネイティブ補間ではフレーム 0 のキーは移動できません。単軸の値を編集するには自由曲線に切り替えてください。";
    case StrAdded: return zh ? L"已添加关键帧，帧 " : en ? L"Key added at frame " : L"キーを追加しました：フレーム ";
    case StrDeleted: return zh ? L"已删除关键帧，数量 " : en ? L"Keys deleted: " : L"キーを削除しました：";
    case StrMoved: return zh ? L"已移动关键帧，数量 " : en ? L"Keys moved: " : L"キーを移動しました：";
    case StrSelectedKeys: return zh ? L"已选中关键帧，数量 " : en ? L"Keys selected: " : L"キーを選択しました：";
    case StrUndone: return zh ? L"已撤销。" : en ? L"Undone." : L"元に戻しました。";
    case StrRedone: return zh ? L"已重做。" : en ? L"Redone." : L"やり直しました。";
    case StrNothingUndo: return zh ? L"没有可撤销的操作。" : en ? L"Nothing to undo." : L"元に戻す操作はありません。";
    case StrNothingRedo: return zh ? L"没有可重做的操作。" : en ? L"Nothing to redo." : L"やり直す操作はありません。";
    case StrBakeDone: return zh ? L"已烘焙通道，数量 " : en ? L"Channels baked: " : L"ベイクしたチャンネル数：";
    case StrBakeFailed: return zh ? L"烘焙失败：" : en ? L"Baking failed: " : L"ベイクに失敗しました：";
    case StrNoChannels: return zh ? L"请先选择至少一个通道。" : en ? L"Select at least one channel." : L"少なくとも 1 つのチャンネルを選択してください。";
    case StrMotionReadDone: return zh ? L"已读取动作并重新载入。" : en ? L"Motion read and reloaded." : L"モーションを読み込み、再読込しました。";
    case StrMotionWriteDone: return zh ? L"已写入动作。" : en ? L"Motion written." : L"モーションを書き出しました。";
    case StrMotionFailed: return zh ? L"动作操作失败：" : en ? L"Motion action failed: " : L"モーション操作に失敗しました：";
    case StrMmdNoInterval: return zh ? L"请选择区间结束的关键帧。" : en ? L"Select the key that ends the interval." : L"区間の終端キーを選択してください。";
    case StrMmdDiscrete: return zh ? L"离散通道没有贝塞尔手柄。" : en ? L"A discrete channel has no Bezier handles." : L"離散チャンネルにハンドルはありません。";
    case StrMmdStep: return zh ? L"阶跃区间无法用原版手柄表示。" : en ? L"A step interval cannot be shown with MMD handles." : L"ステップ区間はハンドルで表現できません。";
    case StrMmdEqual: return zh ? L"端点数值相等，原版按差值归一化，无法表示。" : en ? L"The endpoints are equal; MMD normalises by the difference, so this cannot be shown." : L"端点の値が等しく、差分で正規化するため表現できません。";
    case StrMmdOvershoot: return zh ? L"该区间超出手柄可表示范围（过冲或权重越界），请用完整曲线编辑。" : en ? L"This interval is outside the handle range (overshoot or weight limits); edit the full curve instead." : L"この区間はハンドルで表現できません（オーバーシュートまたは重み超過）。完全なカーブで編集してください。";
    case StrDiscreteNoSpeed: return zh ? L"离散通道不显示速度曲线。" : en ? L"A discrete channel has no speed curve." : L"離散チャンネルに速度カーブはありません。";
    case StrNoKeys: return zh ? L"当前通道没有关键帧。" : en ? L"The current channel has no keys." : L"現在のチャンネルにキーがありません。";
    case StrSingleKeyForFrame: return zh ? L"修改帧号需要只选中一个关键帧。" : en ? L"Editing the frame requires exactly one selected key." : L"フレームの変更は 1 つのキーだけを選択したときに行えます。";
    case StrCleared: return zh ? L"已清除选择。" : en ? L"Selection cleared." : L"選択を解除しました。";
    case StrCompare: return zh ? L"对比" : en ? L"Compare" : L"比較";
    case StrCompareSameGroup: return zh ? L"同组变化" : en ? L"Same group" : L"同グループ";
    case StrCompareAllGroups: return zh ? L"四组对比" : en ? L"Four groups" : L"4 グループ";
    case StrCompareFree: return zh ? L"自由显示" : en ? L"Free" : L"自由表示";
    case StrCompareFilter:
        return zh ? L"筛选非常值" : en ? L"Select non-constant" : L"変化を選択";
    case StrCompareRangeHead: return zh ? L"对比范围 " : en ? L"Comparison range " : L"比較範囲 ";
    case StrCompareFromKeys:
        return zh ? L"（来自选中关键帧）" : en ? L" (from the selected keys)" : L"（選択キーから）";
    case StrCompareFromFields:
        return zh ? L"（来自范围字段）" : en ? L" (from the range fields)" : L"（範囲欄から）";
    case StrCompareKeptHead: return zh ? L"：已勾选 " : en ? L": " : L"：変化するカーブ ";
    case StrCompareKeptTail:
        return zh ? L" 条非常值曲线，主曲线始终保留。"
                  : en ? L" non-constant curves; the main curve is always kept."
                       : L" 本を選択しました。メインカーブは常に残します。";
    case StrCompareNoRange:
        return zh ? L"没有可用的时间段：请选中至少两个关键帧，或在起止帧字段里填写帧号。"
                  : en ? L"No usable range: select at least two keys, or fill the start and end frame fields."
                       : L"利用できる範囲がありません。2 つ以上のキーを選択するか、開始・終了フレーム欄に入力してください。";
    case StrCompareFilterFree:
        return zh ? L"，显示已切到自由显示。" : en ? L", the display switched to the free mode."
                                               : L"。表示を自由表示に切り替えました。";
    case StrCompareEmptyCurve:
        return zh ? L"该曲线还没有关键帧，不参与对比显示。"
                  : en ? L"That curve has no keys yet and takes no part in the comparison display."
                       : L"そのカーブにはまだキーが無く、比較表示の対象外です。";
    case StrCompareModeHead: return zh ? L"对比模式：" : en ? L"Comparison mode: " : L"比較モード：";
    case StrCompareModeFailed:
        return zh ? L"对比模式保存失败，模式未更改："
                  : en ? L"The comparison mode could not be stored; the mode is unchanged: "
                       : L"比較モードを保存できませんでした。モードは変更していません：";
    case StrHiddenCurve:
        return zh ? L"当前轨道已隐藏，单击列表中的轨道名称即可恢复显示。"
                  : en ? L"The active track is hidden. Click its name in the list to show it again."
                       : L"編集中のトラックは非表示です。一覧の名前をクリックすると再表示します。";
    case StrChannelShown: return zh ? L"已显示曲线：" : en ? L"Curve shown: " : L"表示：";
    case StrChannelHidden: return zh ? L"已隐藏曲线：" : en ? L"Curve hidden: " : L"非表示：";
    case StrActiveCurve: return zh ? L"活动曲线：" : en ? L"Active curve: " : L"編集カーブ：";
    // Hover hints: one short line per control, shown in the hint line above the
    // status control while the pointer rests on that control.
    case StrHintChannelList:
        return zh ? L"点击通道名编辑，勾选框或 Ctrl+单击切换显示，Shift+单击连续加选，Ctrl+A 全选可用轨道。勾选也决定烘焙范围。"
                  : en ? L"Click a name to edit. Ctrl-click toggles a track, Shift-click adds a range, Ctrl+A checks all populated tracks. Checks also set the bake scope."
                       : L"名前で編集、Ctrl+クリックで表示切替、Shift+クリックで範囲追加、Ctrl+A でキーのある全トラックを選択。チェックはベイク対象にもなります。";
    case StrHintCompareMode:
        return zh ? L"对比模式（三段）：左段同组变化显示当前曲线同分类的已登记变化曲线，中段自由显示只显示列表里勾选的曲线，右段四组对比显示四个分类的曲线；点任一段会立即选中该段，并把活动曲线恢复到打开窗口时的主表情并显示它。"
                  : en ? L"Comparison mode (three segments): the left segment shows the registered curves that change in this curve's own group, the middle one shows only what the list has ticked, the right one shows all four groups; clicking a segment selects it at once and returns the active curve to the expression the window was opened for, showing it."
                       : L"比較モード（3 分割）：左は同じ分類で変化する登録済みカーブ、中央は一覧で選択したカーブのみ、右は 4 分類のカーブを表示します。押した段がすぐ選択され、編集カーブは起動時のメイン表情に戻して表示します。";
    case StrHintCompareFilter:
        return zh ? L"筛选非常值（单击执行一次）：按选中两个以上关键帧的最小最大帧（否则用起止帧字段）勾选该范围内有变化的曲线，并把显示切到自由显示；活动曲线保持不变，状态栏会写明实际范围。"
                  : en ? L"Select non-constant (one click, one run): ticks the curves that change inside the span (the smallest and largest of two or more selected keys, else the start and end fields) and switches the display to the free mode; the active curve does not move and the status line names the span that was used."
                       : L"変化を選択（1 回だけ実行）：選択キー 2 つ以上の最小最大（なければ開始・終了欄）の区間で変化するカーブを選択し、表示を自由表示に切り替えます。編集カーブは変わりません。使用した範囲はステータス行に表示します。";
    case StrHintAddKey:
        return zh ? L"按输入的帧号添加关键帧。也可右键在当前曲线按时间插帧，或双击曲线插帧。已有帧只选中。"
                  : en ? L"Add a key at the entered frame. Right-click to insert on the active curve or double-click a curve. Existing keys are selected."
                       : L"指定フレームにキーを追加します。右クリックで現在の曲線に、ダブルクリックでその曲線に追加できます。既存のキーは選択します。";
    case StrHintDeleteKey:
        return zh ? L"删除关键帧：删除选中的关键帧，可用撤销恢复。"
                  : en ? L"Delete key: removes the selected keys; undo restores them."
                       : L"キー削除：選択中のキーを削除します。元に戻すで復元できます。";
    case StrHintApplyKey:
        return zh ? L"应用（Enter）：把帧号、数值、斜率和权重写入选中的关键帧，可撤销。插值与切线按钮点击后立即生效。"
                  : en ? L"Apply (Enter): writes frame, value, slopes and weights to the selected key. Interpolation and tangent buttons apply immediately. Undo is available."
                       : L"適用（Enter）：フレーム・値・傾き・重みを選択キーに書き込みます。補間と接線のボタンは即時適用します。元に戻せます。";
    case StrHintInterpolation:
        return zh ? L"插值立即应用到所选关键帧之前的区间，可撤销。阶跃和线性不读取手柄斜率；贝塞尔读取斜率与权重。"
                  : en ? L"Applies immediately to the interval before each selected key. Step and Linear ignore handles; Bezier uses slopes and weights. Undo is available."
                       : L"選択キーの前の区間へ即時適用します。ステップと線形はハンドルを使わず、ベジェは傾きと重みを使います。元に戻せます。";
    case StrHintTangent:
        return zh ? L"自由、对齐、自动是手柄模式；右侧水平、拉直、缓入、缓出是一次性预设。点击立即应用于所选关键帧两侧；需要手柄时会切换为贝塞尔，可撤销。"
                  : en ? L"Free, Aligned and Auto are handle modes. Flat, Straighten, Ease in and Ease out are one-shot presets. Applies to both sides immediately, enabling Bezier where needed. Undo is available."
                       : L"自由・整列・自動はハンドルモードです。水平・直線化・イーズイン・イーズアウトは一度だけ適用するプリセットです。両側へ即時適用し、必要な区間をベジェに切り替えます。元に戻せます。";
    case StrHintCanvas:
        return zh ? L"画布：单击选中关键帧，拖动移动，空白拖动框选；拖动选中关键帧的红色叉号手柄调整曲线；Alt+单击关键帧在线性与双侧贝塞尔之间切换，Alt+单击手柄拉直该侧。滚轮纵移，Shift 横移，Alt 横缩，Ctrl 纵缩，Home 全部显示，F 适配时间，H/V 切换平移与选择。"
                  : en ? L"Canvas: click a key to select it, drag to move it, drag empty space to box-select; drag the red X handles of selected keys to shape the curve; Alt-click a key to toggle linear / two-sided Bezier, Alt-click a handle to straighten that side. Wheel pans, Shift pans sideways, Alt zooms time, Ctrl zooms value, Home fits all, F fits the time, H and V pick the pan or select tool."
                       : L"キャンバス：キーをクリックで選択、ドラッグで移動、空白ドラッグで範囲選択。選択キーの赤い×印のハンドルをドラッグでカーブ調整。Alt+クリックでキーを線形／両側ベジェ切替、ハンドルを Alt+クリックでその側を直線化。ホイール縦移動、Shift 横移動、Alt 時間ズーム、Ctrl 値ズーム、Home 全体表示、F 時間フィット、H/V でパンと選択を切替。";
    case StrHintMmdHandles:
        return zh ? L"控制点：拖动手柄同步坐标；输入整数后按 Enter 更新，可撤销。横坐标 1–126，纵坐标 0–127，起始点横坐标须小于终止点。"
                  : en ? L"Control points: drag handles to update coordinates, or enter integers and press Enter. X: 1-126, Y: 0-127; start X must be less than end X. Undo is available."
                       : L"制御点：ドラッグで座標を更新、整数入力後 Enter で適用。X: 1–126、Y: 0–127、始点 X < 終点 X。元に戻すも可能です。";
    case StrHintNavigation:
        return zh ? L"帧导航：从左至右为上一关键帧、上一帧、下一帧、下一关键帧。关键帧跳转跟随当前通道。"
                  : en ? L"Navigation: previous key, previous frame, next frame, next key. Key navigation uses the active channel."
                       : L"移動：前のキー、前のフレーム、次のフレーム、次のキー。キー移動は現在のチャンネルが対象です。";
    case StrHintTimeBar:
        return zh ? L"时间条：双击将滑块中心移到点击位置，缩放不变。拖中央平移，拖两端缩放；方向键同样有效，Shift 步长十倍。"
                  : en ? L"Time bar: double-click to centre the thumb here without zooming. Drag the middle to pan, ends to zoom; arrow keys do the same, Shift moves ten times further."
                       : L"時間バー：ダブルクリック位置へ中央を移動（倍率維持）。中央で移動、両端でズーム。方向キーも使用可、Shift で 10 倍。";
    case StrHintValueBar:
        return zh ? L"数值条：双击将滑块中心移到点击位置，缩放不变。拖中央平移，拖两端缩放；方向键同样有效，Shift 步长十倍。"
                  : en ? L"Value bar: double-click to centre the thumb here without zooming. Drag the middle to pan, ends to zoom; arrow keys do the same, Shift moves ten times further."
                       : L"値バー：ダブルクリック位置へ中央を移動（倍率維持）。中央で移動、両端でズーム。方向キーも使用可、Shift で 10 倍。";
    }
    return L"";
}

// ---------------------------------------------------------------------------
// Small helpers.
// ---------------------------------------------------------------------------
int Scale(int value, int dpi) { return MulDiv(value, dpi, 96); }

std::wstring Widen(const std::string &text) {
    if (text.empty()) return std::wstring();
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return std::wstring();
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), &out[0], size);
    return out;
}

std::wstring FormatNumber(double value) {
    wchar_t buffer[64] = {};
    std::swprintf(buffer, 64, L"%.6g", value);
    return buffer;
}

std::wstring FormatInteger(long long value) { return std::to_wstring(value); }

bool ParseDoubleText(const std::wstring &text, double &out) {
    std::wstring trimmed = text;
    while (!trimmed.empty() && iswspace(trimmed.front())) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && iswspace(trimmed.back())) trimmed.pop_back();
    if (trimmed.empty()) return false;
    wchar_t *end = nullptr;
    _locale_t locale = _create_locale(LC_NUMERIC, "C");
    const double parsed = _wcstod_l(trimmed.c_str(), &end, locale);
    _free_locale(locale);
    if (!end || end == trimmed.c_str()) return false;
    while (*end && iswspace(*end)) ++end;
    if (*end) return false;
    if (!std::isfinite(parsed)) return false;
    out = parsed;
    return true;
}

bool ParseIntegerText(const std::wstring &text, long long &out) {
    double parsed = 0;
    if (!ParseDoubleText(text, parsed)) return false;
    if (parsed != std::floor(parsed)) return false;
    if (parsed < -2147483648.0 || parsed > 2147483647.0) return false;
    out = static_cast<long long>(parsed);
    return true;
}

std::wstring ControlText(HWND parent, int id) {
    HWND control = GetDlgItem(parent, id);
    if (!control) return std::wstring();
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(control, &text[0], length + 1);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

void SetControlText(HWND parent, int id, const std::wstring &text) {
    if (HWND control = GetDlgItem(parent, id)) {
        if (ControlText(parent, id) != text) SetWindowTextW(control, text.c_str());
    }
}

double NiceStep(double span, int target) {
    if (!(span > 0.0) || target < 1) return 1.0;
    const double raw = span / target;
    const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    const double normalised = raw / magnitude;
    const double step = normalised <= 1.0 ? 1.0 : normalised <= 2.0 ? 2.0 : normalised <= 5.0 ? 5.0 : 10.0;
    return step * magnitude;
}

bool SameTrack(const Track &left, const Track &right) {
    if (left.discrete != right.discrete) return false;
    if (left.keys.size() != right.keys.size()) return false;
    for (std::size_t index = 0; index < left.keys.size(); ++index) {
        const Key &a = left.keys[index];
        const Key &b = right.keys[index];
        if (a.frame != b.frame || a.value != b.value || a.inSlope != b.inSlope || a.outSlope != b.outSlope ||
            a.inWeight != b.inWeight || a.outWeight != b.outWeight || a.interpolation != b.interpolation ||
            a.tangent != b.tangent)
            return false;
    }
    return true;
}

// Decides whether a re-read is an external edit of the animation.  Channel
// labels, units and the Channel::selected view flag are deliberately ignored:
// a read that only renames or re-units channels must not throw away the local
// selection or the undo stacks, while any change of a key value, slope, weight,
// frame or discrete flag still counts as an external change.
bool SameCurveData(const std::vector<Channel> &left, const std::vector<Channel> &right) {
    if (left.size() != right.size()) return false;
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (left[index].id != right[index].id) return false;
        if (left[index].base != right[index].base) return false;
        if (left[index].minimum != right[index].minimum) return false;
        if (left[index].maximum != right[index].maximum) return false;
        if (!SameTrack(left[index].track, right[index].track) ||
            left[index].nativeControls != right[index].nativeControls ||
            left[index].keyFrameGroup != right[index].keyFrameGroup ||
            left[index].preservedCameraIntervals != right[index].preservedCameraIntervals) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// GDI+ lifetime.  The host never shuts GDI+ down, so the process keeps its
// token for the whole run and the launcher icon is always drawn antialiased.
// ---------------------------------------------------------------------------
ULONG_PTR GdiPlusToken() {
    static ULONG_PTR token = 0;
    static bool started = false;
    if (!started) {
        started = true;
        Gdiplus::GdiplusStartupInput input;
        if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) token = 0;
    }
    return token;
}

// ---------------------------------------------------------------------------
// Editor state.
// ---------------------------------------------------------------------------
struct Snapshot {
    std::vector<Channel> channels;
    std::size_t active = 0;
    std::set<std::size_t> selection;
};

struct SourceState {
    std::uint64_t channelGeneration = 0;
    bool loaded = false;
    bool valid = false;
    std::wstring reason;
    std::vector<Channel> channels;
    std::size_t active = 0;
    std::set<std::size_t> selection;
    // Keep history payloads at stable addresses. In particular MSVC's set move
    // constructor can allocate a sentinel, while moving a node owner cannot.
    std::vector<std::unique_ptr<Snapshot>> undo;
    std::vector<std::unique_ptr<Snapshot>> redo;
    std::wstring status;
    bool statusError = false;
    HistoryState externalState{};
    std::uint64_t observedHistoryRevision = 0;
    bool externalReady = false, externalObserved = false, externalReadPending = false;
    // Comparison display.  compareMode is the choice the host remembers for
    // this source; kCompareOff means the source offers no comparison at all,
    // which is the only place that state is used.
    int compareMode = kCompareOff;
    bool valuePanel = false;
    std::string channelAnchor, keyAnchorChannel;
    int keyAnchorFrame = -1;
    std::map<std::string, bool> expandedCollections;
};
using SourceStates=std::vector<SourceState>;

enum class Drag { None, Seek, Pan, MiddlePan, Keys, Rubber, TimeBarPan, TimeBarZoomLow, TimeBarZoomHigh,
                  ValueBarPan, ValueBarZoomLow, ValueBarZoomHigh, Handle };

struct PaintSurface {
    HDC dc=nullptr;
    HBITMAP bitmap=nullptr;
    HGDIOBJ previous=nullptr;
    int width=0,height=0;
    void Reset(){
        if(dc&&previous)SelectObject(dc,previous);
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
        dc=nullptr;bitmap=nullptr;previous=nullptr;width=height=0;
    }
    ~PaintSurface(){Reset();}
    bool Resize(HDC target,int w,int h){
        if(dc&&width==w&&height==h)return true;
        Reset();dc=CreateCompatibleDC(target);bitmap=CreateCompatibleBitmap(target,w,h);
        if(!dc||!bitmap){Reset();return false;}
        previous=SelectObject(dc,bitmap);width=w;height=h;return true;
    }
};
struct ScopedDcState {
    HDC dc;
    int saved;
    explicit ScopedDcState(HDC value)noexcept:dc(value),saved(value?SaveDC(value):0){}
    ~ScopedDcState(){if(saved)RestoreDC(dc,saved);}
};
struct ScopedSelectedObject {
    HDC dc;
    HGDIOBJ previous;
    ScopedSelectedObject(HDC target,HGDIOBJ object)noexcept:dc(target),previous(SelectObject(target,object)){}
    ~ScopedSelectedObject(){if(previous&&previous!=HGDI_ERROR)SelectObject(dc,previous);}
};
struct NativePaint {
    HWND window;
    PAINTSTRUCT paint{};
    HDC dc;
    explicit NativePaint(HWND value)noexcept:window(value),dc(BeginPaint(value,&paint)){}
    ~NativePaint(){EndPaint(window,&paint);}
};
class SamplingBatch;
struct DeferredCanvasPaint {
    std::weak_ptr<void> session;
    HWND window=nullptr;
    bool pending=false;
};
struct DeferredHandleRestore {
    std::weak_ptr<void> session;
    std::size_t source=0;
    Channel* channel=nullptr;
    std::uint64_t generation=0;
    std::vector<Key> keys;
    bool pending=false;
};
// A panel gesture edits the interval the panel displayed when the handle was
// pressed. Timer ticks and host queries may recompute the current-frame
// interval, so the release commits this snapshot rather than whatever interval
// happens to be active by then. Selection is deliberately not part of it.
struct MmdDragTarget {
    std::weak_ptr<void> session;
    std::size_t source=0;
    std::size_t channel=0;
    std::string channelId;
    std::uint64_t generation=0;
    std::size_t endKey=0;
    std::int32_t startFrame=0,endFrame=0;
    bool valuePanel=false;
    bool pending=false;
};
struct TrackExtent {
    bool valid = false;
    double first = 0, last = 100;
    double low = -1, high = 1;
    double speedLow = -1, speedHigh = 1;
};

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
thread_local GestureHost gestureHost;
#endif

struct Editor {
    std::shared_ptr<void> motionSession = std::make_shared<char>();
    unsigned activeCalls = 0;
    bool windowDestroyed = false;
    // Set only by Open after the outer CreateWindowEx call has returned.
    // WM_CREATE and its synchronous native messages cannot invoke providers.
    bool nativeCreateReturned = false, nativeControlsCreated = false;
    HWND window = nullptr;
    HWND canvas = nullptr;
    HWND mmd = nullptr;
    PaintSurface canvasSurface,mmdSurface;
    void *owner = nullptr;
    std::shared_ptr<Session> session = std::make_shared<Session>();
    std::size_t sourceIndex = 0;
    std::shared_ptr<SourceStates> states;
    std::set<std::string> pendingSources;
    bool sourceChangePosted = false;
    bool externalCallbackActive = false, externalOperationActive = false;
    SamplingBatch* samplingBatch = nullptr;
    // Separate from cache association: owned callable destruction and the
    // final Session-pin release still borrow the old Channel storage.
    SamplingBatch* samplingBorrow = nullptr;
    DeferredHandleRestore deferredHandleRestore;
    DeferredCanvasPaint deferredCanvasPaint,deferredMmdPaint;
    std::uint64_t deferredPaintSerial=0;
    // Display-only query caches belong to this exact Session version. They
    // never authorize navigation or stand in for a failed provider query.
    bool transportFrameKnown=false,transportPlayingKnown=false;
    double transportFrame=0;
    bool transportPlaying=false;
    std::vector<HTREEITEM> channelItems;
    std::map<HTREEITEM, std::string> collectionItems;
    bool rebuildingChannels = false;
    std::string channelTreeSource;
    std::wstring channelTreeShape;
    int channelWidth = kChannelWidth; // Logical pixels; retained across window resizing.
    bool resizingChannels = false;
    int pendingChannelWidth = kChannelWidth;
    bool deferLayoutPaint = false;

    HFONT font = nullptr;
    HBRUSH themeShell = nullptr;
    bool advancedExpanded = true;
    int systemDpi = 96;
    int interfacePercent = 100;
    POINT layoutScroll{};
    bool layingOut = false;
    bool refreshingScale = false;
    bool scaleRefreshPending = false;
    std::optional<RECT> pendingDpiBounds;
    bool helpExpanded = false;

    int Pixels(int logical) const { return MulDiv(logical, systemDpi * interfacePercent, 9600); }
    int LogicalPixels(int pixels) const { return MulDiv(pixels, 9600, systemDpi * interfacePercent); }
    double HandleHitRadius() const {
        return (kHandleHitRadius * systemDpi / 96.0 + 2.0) * interfacePercent / 100.0;
    }

    int viewMode = 0;  // 0 = value curve, 1 = analytic speed curve
    int tool = 0;      // 0 = select, 1 = pan
    double timeStart = 0, timeEnd = 100;
    double valueLow = -1, valueHigh = 1;
    double speedLow = -1, speedHigh = 1;

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    // Do not enter a channel sampler from the pointer dispatcher. The last
    // normal view clamp supplied the same limits used for wheel navigation.
    TrackExtent navigationExtent{};
    struct Navigation {
        uint64_t sequence{};
        int mode{};
        struct Range { double start{}, end{}, low{}, high{}; };
        Range original{}, origin{};
        double anchorX{}, anchorY{};
        bool pair{};
    } navigation;
    bool Navigating() const noexcept { return navigation.sequence != 0; }
#else
    bool Navigating() const noexcept { return false; }
#endif

    // Canvas geometry in canvas client coordinates.
    RECT plot = {};
    RECT timeBar = {};
    RECT valueBar = {};
    POINT mousePoint = {};
    bool mouseInPlot = false;
    // Preserve the displayed overview after a double click, until the view
    // changes again. Otherwise auto-padding would move the thumb a second time.
    struct CenteredBar {
        bool valid=false;
        int mode=0;
        double low=0,high=1,start=0,end=1;
        bool Matches(double first,double last) const {
            // ClampView reconstructs endpoints around their centre; tolerate
            // its rounding only, not a meaningful navigation change.
            const auto same=[](double a,double b){return std::abs(a-b)<=
                8*std::numeric_limits<double>::epsilon()*std::max({1.0,std::abs(a),std::abs(b)});};
            return valid && same(start,first) && same(end,last);
        }
    } centeredTime,centeredValue;

    Drag drag = Drag::None;
    POINT dragOrigin = {};
    double savedTimeStart = 0, savedTimeEnd = 0, savedValueLow = 0, savedValueHigh = 0;
    double savedBarLow = 0, savedBarHigh = 1;
    int savedBarFirst = 0, savedBarLast = 1;
    std::vector<Key> dragBase;
    // Bezier handle drag on the canvas: key index and side (true = out).
    std::size_t handleKey = 0;
    bool handleOutSide = false;
    POINT handleLastPoint = {};
    std::set<std::size_t> dragSelection;
    int singleClickFrame = -1;
    long long dragFrameDelta = 0;
    double dragValueDelta = 0;
    bool dragMoved = false;
    bool dragValueLockedNotified = false;
    bool rubberAdd = false;
    RECT rubber = {};
    bool spaceDown = false;
    int hoverKey = -1;

    // MMD panel.
    bool mmdEnabled = false;
    value_panel::Geometry miniGeometry;
    std::wstring mmdReason;
    std::array<double, 4> mmdControls = {{0, 0, 0, 0}};
    int mmdEndKey = 0;
    int mmdDragHandle = -1;
    POINT mmdDragOrigin = {};
    std::array<double, 4> mmdDragBase = {};
    bool mmdFollowPlayhead = false;
    MmdDragTarget mmdDragTarget;

    // Range-bar keyboard focus: 0 = none, 1 = time bar, 2 = value bar, with the
    // clicked segment in barZone (0 = centre pan, 1 = low edge, 2 = high edge).
    int barFocus = 0;
    int barZone = 0;

    // Playhead refresh.  playheadFrame is the frame as of the last tick and
    // lastPlayheadFrame the one before it, which is what the narrow repaint
    // band is built from.
    double playheadFrame = std::numeric_limits<double>::quiet_NaN();
    double lastPlayheadFrame = std::numeric_limits<double>::quiet_NaN();
    bool playheadTimerRunning = false;
    long long playheadTicks = 0;
    long long playheadInvalidations = 0;

    // Hover help.  hoverHint holds the Str value of the hint line currently
    // shown, or -1 when the pointer rests on nothing that explains itself.  The
    // hint never touches SourceState::status, so an error line stays readable.
    int hoverHint = -1;
};

struct LayoutActivity {
    Editor& editor;
    bool& active;
    LayoutActivity(Editor& editor, bool& active) : editor(editor), active(active) { active = true; }
    ~LayoutActivity() {
        active = false;
        if (editor.scaleRefreshPending && !editor.windowDestroyed &&
            !editor.layingOut && !editor.refreshingScale) {
            editor.scaleRefreshPending = false;
            PostMessageW(editor.window, kInterfaceScaleMessage, 0, 0);
        }
    }
};

constexpr UINT kNativeConstructionHook = WM_APP + 398;
bool ConstructionAction(UINT message) noexcept {
    switch(message){
    case WM_COMMAND: case WM_NOTIFY: case WM_TIMER: case WM_ACTIVATE: case WM_SHOWWINDOW:
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_CHAR: case WM_SYSCHAR:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP: case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MOUSEMOVE: case WM_MOUSELEAVE: case WM_MOUSEWHEEL:
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_CAPTURECHANGED: case WM_CANCELMODE:
        return true;
    default:return false;
    }
}
bool HandleNativeConstruction(Editor& editor,HWND window,UINT message,WPARAM wparam,LRESULT& result){
    if(message==kNativeConstructionHook){
        // Read-only evidence: bit 0 means the native call returned, bit 1
        // means WM_CREATE completed its controls/subclasses successfully.
        result=(editor.nativeCreateReturned?1:0)|(editor.nativeControlsCreated?2:0);return true;
    }
    if(editor.nativeCreateReturned)return false;
    if(message==WM_PAINT||message==WM_PRINTCLIENT){
        // Validate a real paint region even while callbacks are unavailable.
        // Neither custom child is allowed to sample channels in this phase.
        RECT client{};GetClientRect(window,&client);
        if(message==WM_PAINT){NativePaint paint(window);
            if(paint.dc)FillRect(paint.dc,&client,editor.themeShell?editor.themeShell:GetSysColorBrush(COLOR_BTNFACE));}
        else if(wparam)FillRect(reinterpret_cast<HDC>(wparam),&client,editor.themeShell?editor.themeShell:GetSysColorBrush(COLOR_BTNFACE));
        result=0;return true;
    }
    if(message==kSourceChangedMessage){editor.sourceChangePosted=false;result=0;return true;}
    if(message==WM_SIZE||message==kInterfaceScaleMessage||message==kDpiChangedMessage||
       ConstructionAction(message)||(message>=WM_APP&&message<=WM_APP+400)){
        result=0;return true;
    }
    // In particular, WM_CREATE/CLOSE/DESTROY/NCDESTROY and native child
    // cleanup must still run their ordinary message chains.
    return false;
}

std::mutex g_registryMutex;
std::vector<Editor *> g_editors;

// DestroyWindow is synchronous, including when a provider calls it. Keep the
// Editor allocation until every native/public entry and provider call unwinds.
// The session token separately retires continuations after same-window Open.
struct RetiredContinuation {};
class EditorLease {
    Editor* editor_;
    std::shared_ptr<void> session_;
    std::shared_ptr<Session> storage_;
    std::shared_ptr<SourceStates> states_;
    std::size_t source_;
public:
    explicit EditorLease(Editor* editor) noexcept : editor_(editor),
        session_(editor ? editor->motionSession : nullptr), storage_(editor ? editor->session : nullptr),
        states_(editor ? editor->states : nullptr),
        source_(editor ? editor->sourceIndex : 0) {
        if(editor_)++editor_->activeCalls;
    }
    explicit EditorLease(Editor& editor) noexcept : EditorLease(&editor) {}
    EditorLease(const EditorLease&)=delete;
    EditorLease& operator=(const EditorLease&)=delete;
    ~EditorLease(){
        // Releasing a retired Session can run user capture destructors. Keep
        // the Editor allocation leased through those callbacks as well.
        ReleaseStorage();
        if(editor_&&!--editor_->activeCalls&&editor_->windowDestroyed)delete editor_;
    }
    void ReleaseStorage()noexcept{
        // Detach the complete old pair before releasing any user captures.
        // States are destroyed first while their original Session is pinned;
        // both releases finish before activeCalls can delete the Editor.
        auto retiredSession=std::move(storage_);
        auto retiredStates=std::move(states_);
    }
    void PinCurrentStorage()noexcept{
        // Neither shared_ptr copy invokes a user callback. Snapshot both from
        // one generation before retiring either of this lease's previous pins.
        auto nextSession=editor_ ? editor_->session : nullptr;
        auto nextStates=editor_ ? editor_->states : nullptr;
        storage_.swap(nextSession);states_.swap(nextStates);
    }
    bool CurrentSession()const noexcept {
        return editor_&&!editor_->windowDestroyed&&
            !session_.owner_before(editor_->motionSession)&&!editor_->motionSession.owner_before(session_);
    }
    void RequireSession()const {if(!CurrentSession())throw RetiredContinuation{};}
    bool CurrentSource()const noexcept{return CurrentSession()&&source_==editor_->sourceIndex;}
    void RequireCurrent()const {
        if(!CurrentSource())throw RetiredContinuation{};
    }
};

class OpenAttempt {
    Editor& editor_;
    EditorLease lease_;
    bool complete_=false;
public:
    explicit OpenAttempt(Editor& editor) noexcept : editor_(editor),lease_(editor) {}
    ~OpenAttempt(){
        if(complete_||!lease_.CurrentSession())return;
        // Failed setup owns only this exact session. A nested replacement is
        // already someone else's successful Open and must survive our unwind.
        if(editor_.window&&IsWindow(editor_.window))DestroyWindow(editor_.window);
        if(lease_.CurrentSession()&&(!editor_.window||!IsWindow(editor_.window))){
            std::lock_guard<std::mutex> guard(g_registryMutex);
            g_editors.erase(std::remove(g_editors.begin(),g_editors.end(),&editor_),g_editors.end());
            editor_.windowDestroyed=true;
        }
    }
    void Complete()noexcept{complete_=true;}
    void PinCurrentStorage()noexcept{lease_.PinCurrentStorage();}
};

// Pin the original Session through callable copying: a user copy constructor
// may Open/Close too. Check identity before invocation, and destroy the local
// copy plus its storage pin before the final check, since either release can
// retire the window.
template<class Callback,class... Args>
auto InvokeProvider(Editor& editor,const Callback& callback,Args&&... args)
    -> decltype(callback(std::forward<Args>(args)...)) {
    if(!editor.nativeCreateReturned)throw std::logic_error("curve provider entered during native construction");
    EditorLease lease(editor);
    try {
        if constexpr(std::is_void_v<decltype(callback(std::forward<Args>(args)...))>) {
            {
                auto owned=callback;
                lease.RequireCurrent();
                owned(std::forward<Args>(args)...);
            }
            lease.ReleaseStorage();
            lease.RequireCurrent();
        }else{
            auto result=[&]{
                auto owned=callback;
                lease.RequireCurrent();
                return owned(std::forward<Args>(args)...);
            }();
            lease.ReleaseStorage();
            lease.RequireCurrent();
            return result;
        }
    }catch(...){lease.ReleaseStorage();lease.RequireCurrent();throw;}
}

bool SameSessionOwner(const std::weak_ptr<void>& token,const std::shared_ptr<void>& current)noexcept{
    return !token.owner_before(current)&&!current.owner_before(token);
}
void DeferCanvasPaint(Editor& editor,HWND window)noexcept{
    DeferredCanvasPaint* pending=window==editor.canvas?&editor.deferredCanvasPaint:
        window==editor.mmd?&editor.deferredMmdPaint:nullptr;
    if(!pending||!window)return;
    pending->session=editor.motionSession;pending->window=window;pending->pending=true;
    ++editor.deferredPaintSerial;
}
void FlushDeferredCanvasPaint(Editor& editor)noexcept{
    if(editor.externalCallbackActive||editor.samplingBorrow)return;
    for(auto* pending:{&editor.deferredCanvasPaint,&editor.deferredMmdPaint}){
        if(!pending->pending)continue;
        const bool current=!editor.windowDestroyed&&SameSessionOwner(pending->session,editor.motionSession)&&
            pending->window&&(pending->window==editor.canvas||pending->window==editor.mmd)&&IsWindow(pending->window);
        const HWND window=pending->window;pending->pending=false;
        pending->session.reset();pending->window=nullptr;
        // Invalidate only: pumping WM_PAINT here would reenter the provider.
        if(current)InvalidateRect(window,nullptr,FALSE);
    }
}

struct ExternalOperation {
    Editor& editor;
    EditorLease lease;
    bool Editor::*member;
    bool previous;
    ExternalOperation(Editor& value,bool Editor::*field,bool activate=true) noexcept : editor(value),lease(value),
        member(field),previous(value.*field) {if(activate)editor.*member=true;}
    ~ExternalOperation(){
        if(lease.CurrentSession())editor.*member=previous;
        lease.ReleaseStorage();
        if(lease.CurrentSession())FlushDeferredCanvasPaint(editor);
    }
};

void ReleaseChannelPayload(Editor& editor,EditorLease& continuation,std::vector<Channel>& channels){
    if(continuation.CurrentSource()){
        ExternalOperation operation(editor,&Editor::externalOperationActive);
        ExternalOperation callback(editor,&Editor::externalCallbackActive);
        {auto retired=std::move(channels);}
    }else{auto retired=std::move(channels);}
    continuation.RequireCurrent();
}

// Transport prequeries run before this operation starts. Keep both the
// callable copy and its final release behind the same authoring/callback gate,
// then validate again after the guards have released their Session pins.
// A void writer may have taken effect before throwing; never retry it here.
template<class Callback,class Argument>
void InvokeTransportWriter(Editor& editor,const Callback& writer,Argument argument){
    EditorLease continuation(editor);
    try{
        {
            ExternalOperation operation(editor,&Editor::externalOperationActive);
            ExternalOperation callback(editor,&Editor::externalCallbackActive);
            InvokeProvider(editor,writer,argument);
        }
        continuation.ReleaseStorage();
        continuation.RequireCurrent();
    }catch(...){
        continuation.ReleaseStorage();
        continuation.RequireCurrent();
        throw;
    }
}

enum class TransportQueryStatus { Missing, Busy, Failed, Ready };
template<class T>struct TransportQueryResult {
    TransportQueryStatus status=TransportQueryStatus::Missing;
    T value{};
    bool cached=false;
    bool HasDisplayValue()const noexcept{return status==TransportQueryStatus::Ready||cached;}
    bool Unavailable()const noexcept{return status==TransportQueryStatus::Busy||status==TransportQueryStatus::Failed;}
};
bool UsableFrameNumber(double value)noexcept{
    const double first=double((std::numeric_limits<long long>::min)());
    return std::isfinite(value)&&value>=first&&value<-first;
}
TransportQueryResult<double> QueryCurrentFrame(Editor& editor,bool displayCache=false){
    if(!editor.session->currentFrame)return {};
    if(editor.externalCallbackActive)return {TransportQueryStatus::Busy,editor.transportFrame,
        displayCache&&editor.transportFrameKnown};
    try{
        ExternalOperation callback(editor,&Editor::externalCallbackActive);
        const double value=InvokeProvider(editor,editor.session->currentFrame);
        if(UsableFrameNumber(value)){editor.transportFrame=value;editor.transportFrameKnown=true;}
        return {TransportQueryStatus::Ready,value,false};
    }catch(const RetiredContinuation&){throw;}
    catch(...){return {TransportQueryStatus::Failed,0,false};}
}
TransportQueryResult<bool> QueryIsPlaying(Editor& editor,bool displayCache=false){
    if(!editor.session->isPlaying)return {};
    if(editor.externalCallbackActive)return {TransportQueryStatus::Busy,editor.transportPlaying,
        displayCache&&editor.transportPlayingKnown};
    try{
        ExternalOperation callback(editor,&Editor::externalCallbackActive);
        const bool value=InvokeProvider(editor,editor.session->isPlaying);
        editor.transportPlaying=value;editor.transportPlayingKnown=true;
        return {TransportQueryStatus::Ready,value,false};
    }catch(const RetiredContinuation&){throw;}
    catch(...){return {TransportQueryStatus::Failed,false,false};}
}
double DisplayCurrentFrame(Editor& editor){
    const auto query=QueryCurrentFrame(editor,true);
    return query.HasDisplayValue()&&UsableFrameNumber(query.value)?query.value:std::numeric_limits<double>::quiet_NaN();
}

Source& CurrentSource(Editor& editor);
bool ReadSource(Editor& editor,std::vector<Channel>& channels,std::wstring& error) {
    const auto language=editor.session->language;
    ExternalOperation callbackGuard(editor,&Editor::externalCallbackActive);
    try {
        const auto& callback=CurrentSource(editor).read;
        return callback&&InvokeProvider(editor,callback,channels,error);
    }catch(const RetiredContinuation&){throw;}
    catch(...){error=T(language,StrReadFailed);return false;}
}

Source &CurrentSource(Editor &editor) {
    static Source empty;
    if (editor.sourceIndex >= editor.session->sources.size()) return empty;
    return editor.session->sources[editor.sourceIndex];
}

SourceState &CurrentState(Editor &editor) {
    static SourceState empty;
    if (!editor.states||editor.sourceIndex >= editor.states->size()) return empty;
    return (*editor.states)[editor.sourceIndex];
}

bool RestoreDeferredHandle(Editor& editor)noexcept{
    auto& pending=editor.deferredHandleRestore;
    if(!pending.pending)return false;
    const bool current=SameSessionOwner(pending.session,editor.motionSession)&&
        pending.source==editor.sourceIndex&&pending.generation==CurrentState(editor).channelGeneration;
    Channel* target=nullptr;
    if(current)for(auto& channel:CurrentState(editor).channels)if(&channel==pending.channel){target=&channel;break;}
    pending.pending=false;pending.session.reset();pending.channel=nullptr;
    if(target){
        target->track.keys.swap(pending.keys);
        ++CurrentState(editor).channelGeneration;
        DeferCanvasPaint(editor,editor.canvas);
    }
    pending.keys.clear();return target!=nullptr;
}

struct SamplingView {
    RECT plot{},timeBar{},valueBar{},canvasClient{},windowClient{};
    POINT layoutScroll{};
    int systemDpi=0,interfacePercent=0,mode=0;
    Drag drag=Drag::None;
    long long frameDelta=0;
    std::array<std::uint64_t,7> numbers{};
    static std::uint64_t Bits(double value)noexcept{std::uint64_t bits;std::memcpy(&bits,&value,sizeof bits);return bits;}
    explicit SamplingView(const Editor& editor)noexcept:plot(editor.plot),timeBar(editor.timeBar),valueBar(editor.valueBar),
        layoutScroll(editor.layoutScroll),systemDpi(editor.systemDpi),interfacePercent(editor.interfacePercent),
        mode(editor.viewMode),drag(editor.drag),frameDelta(editor.dragFrameDelta),
        numbers{Bits(editor.timeStart),Bits(editor.timeEnd),Bits(editor.valueLow),Bits(editor.valueHigh),
            Bits(editor.speedLow),Bits(editor.speedHigh),Bits(editor.dragValueDelta)}{
        if(editor.canvas)GetClientRect(editor.canvas,&canvasClient);
        if(editor.window)GetClientRect(editor.window,&windowClient);
    }
    bool Matches(const Editor& editor)const noexcept{
        const SamplingView other(editor);
        return EqualRect(&plot,&other.plot)&&EqualRect(&timeBar,&other.timeBar)&&EqualRect(&valueBar,&other.valueBar)&&
            EqualRect(&canvasClient,&other.canvasClient)&&EqualRect(&windowClient,&other.windowClient)&&
            layoutScroll.x==other.layoutScroll.x&&layoutScroll.y==other.layoutScroll.y&&
            systemDpi==other.systemDpi&&interfacePercent==other.interfacePercent&&mode==other.mode&&
            drag==other.drag&&frameDelta==other.frameDelta&&numbers==other.numbers;
    }
};

void RequireInsertionView(Editor& editor,const EditorLease& continuation,const SamplingView& view){
    continuation.RequireCurrent();
    if(!view.Matches(editor)){
        // The input point belongs to the original view. Request a fresh paint,
        // but never pump it while an insertion provider is still on the stack.
        DeferCanvasPaint(editor,editor.canvas);FlushDeferredCanvasPaint(editor);
        throw RetiredContinuation{};
    }
}

struct InsertionWriteBoundary {
    const SamplingView* view=nullptr;
    bool started=false;
};

bool InvokeInsertionWriter(Editor& editor,const decltype(Source::apply)& callback,
    const std::vector<Channel>& channels,std::wstring& error,InsertionWriteBoundary* insertion){
    if(!insertion||!insertion->view)return InvokeProvider(editor,callback,channels,error);
    if(!editor.nativeCreateReturned)throw std::logic_error("curve provider entered during native construction");
    EditorLease continuation(editor);
    try{
        const bool accepted=[&]{
            auto owned=callback;
            // A copy constructor is still preparation. Only entry into the
            // actual writer body ends the input geometry requirement.
            RequireInsertionView(editor,continuation,*insertion->view);
            insertion->started=true;
            return owned(channels,error);
        }();
        continuation.ReleaseStorage();continuation.RequireCurrent();
        return accepted;
    }catch(...){
        // A rejected or throwing copy releases its owned target before this
        // check. Its final capture and Session pins may change the view too.
        continuation.ReleaseStorage();continuation.RequireCurrent();
        if(!insertion->started)RequireInsertionView(editor,continuation,*insertion->view);
        throw;
    }
}

// A batch belongs only to one read-only slice. It never survives channel
// adoption or a write. The cache key is the actual Channel address, including
// detached bake inputs; equal ids are not interchangeable storage.
class SamplingBatch {
    Editor& editor_;
    EditorLease lease_;
    SamplingBatch* parent_=nullptr;
    std::uint64_t generation_;
    bool geometryRetired_=false;
    bool finished_=false;
    // MSVC's empty map allocates its head node. Pure CPU slices, including
    // no-allocation gesture cancellation, must not construct this cache.
    std::optional<std::map<const Channel*,decltype(Channel::sample)>> callbacks_;
    void RequireCurrent()const{
        lease_.RequireCurrent();
        if(CurrentState(editor_).channelGeneration!=generation_)throw RetiredContinuation{};
        if(geometryRetired_){
            DeferCanvasPaint(editor_,editor_.canvas);
            FlushDeferredCanvasPaint(editor_);
            throw RetiredContinuation{};
        }
    }
    void ObserveView(const SamplingView& before){
        lease_.RequireCurrent();
        if(!before.Matches(editor_)){geometryRetired_=true;DeferCanvasPaint(editor_,editor_.canvas);}
    }
public:
    explicit SamplingBatch(Editor& editor):editor_(editor),lease_(editor),generation_(CurrentState(editor).channelGeneration){
        if(editor.externalCallbackActive)throw std::logic_error("nested curve sampling");
        parent_=editor.samplingBatch;
        if(parent_)parent_->RequireCurrent();else editor.samplingBatch=editor.samplingBorrow=this;
    }
    SamplingBatch(const SamplingBatch&)=delete;
    ~SamplingBatch(){if(!finished_)try{Finish();}catch(...){}}
    Sample Evaluate(const Channel& channel,double frame){
        if(finished_)throw std::logic_error("finished curve sampling batch");
        RequireCurrent();
        if(editor_.externalCallbackActive)throw std::logic_error("nested curve sampling");
        if(parent_)return parent_->Evaluate(channel,frame);
        if(!channel.sample)return animation_curve::Evaluate(channel.track,frame);
        if(!callbacks_)callbacks_.emplace();
        auto found=callbacks_->find(&channel);
        if(found==callbacks_->end()){
            // Install an empty node before copying a user target. Allocation
            // failure cannot strand a copied callback outside the guarded cache.
            found=callbacks_->try_emplace(&channel).first;
            const SamplingView before(editor_);
            try{
            {
                ExternalOperation operation(editor_,&Editor::externalOperationActive);
                ExternalOperation callback(editor_,&Editor::externalCallbackActive);
                found->second=channel.sample;
                RequireCurrent();
            }
            }catch(...){ObserveView(before);throw;}
            ObserveView(before);
            RequireCurrent();
        }
        Sample result;
        const SamplingView before(editor_);
        try{
        {
            ExternalOperation operation(editor_,&Editor::externalOperationActive);
            ExternalOperation callback(editor_,&Editor::externalCallbackActive);
            result=found->second(channel,frame);
            RequireCurrent();
        }
        }catch(...){ObserveView(before);throw;}
        ObserveView(before);
        RequireCurrent();
        if(!std::isfinite(result.value)||!std::isfinite(result.derivative))
            throw std::runtime_error("invalid native curve sample");
        return result;
    }
    void Finish(){
        if(finished_)return;
        finished_=true;
        if(!parent_){
            const SamplingView before(editor_);
            if(editor_.samplingBatch==this)editor_.samplingBatch=nullptr;
            if(lease_.CurrentSource()){
                ExternalOperation operation(editor_,&Editor::externalOperationActive);
                ExternalOperation callback(editor_,&Editor::externalCallbackActive);
                callbacks_.reset();
            }else callbacks_.reset();
            lease_.ReleaseStorage();
            if(lease_.CurrentSource()&&!before.Matches(editor_)){
                geometryRetired_=true;DeferCanvasPaint(editor_,editor_.canvas);
            }
        }
        else lease_.ReleaseStorage();
        if(!parent_){
            if(editor_.samplingBorrow==this)editor_.samplingBorrow=nullptr;
            if(lease_.CurrentSource())RestoreDeferredHandle(editor_);
            FlushDeferredCanvasPaint(editor_);
        }
        RequireCurrent();
    }
};

// Work locals and every nested slice unwind before owned samplers and pins
// are released. A retirement during that final release supersedes the body's
// exception, so a caller cannot continue an old result under a new Session.
template<class Work>
auto WithSamplingSlice(Editor& editor,Work&& work)->decltype(work()){
    SamplingBatch samples(editor);
    try{
        if constexpr(std::is_void_v<decltype(work())>){
            work();samples.Finish();return;
        }else{
            auto result=work();samples.Finish();return result;
        }
    }catch(...){samples.Finish();throw;}
}

Sample SampleChannel(Editor& editor,const Channel& channel,double frame){
    if(editor.samplingBatch)return editor.samplingBatch->Evaluate(channel,frame);
    return WithSamplingSlice(editor,[&]{return editor.samplingBatch->Evaluate(channel,frame);});
}

Channel *ActiveChannel(Editor &editor) {
    SourceState &state = CurrentState(editor);
    if (state.channels.empty()) return nullptr;
    if (state.active >= state.channels.size()) state.active = state.channels.size() - 1;
    return &state.channels[state.active];
}

Track *ActiveTrack(Editor &editor) {
    Channel *channel = ActiveChannel(editor);
    return channel ? &channel->track : nullptr;
}

// The channel list tick is the display flag of that curve, so a hidden active
// curve is a curve the canvas does not draw - keys and tangent handles
// included.  Editing it stays possible through the key fields and the MMD
// panel, and one click or a double click in the list brings it back.
bool ActiveChannelVisible(Editor &editor) {
    SourceState &state = CurrentState(editor);
    if (state.channels.empty()) return false;
    return state.channels[std::min(state.active, state.channels.size() - 1)].selected;
}

std::size_t ActiveKeyIndex(Editor &editor) {
    SourceState &state = CurrentState(editor);
    if (state.selection.empty()) return static_cast<std::size_t>(-1);
    return *state.selection.rbegin();
}

void SetStatus(Editor &editor, const std::wstring &text, bool error) {
    SourceState &state = CurrentState(editor);
    state.status = text;
    state.statusError = error;
    if (HWND status = GetDlgItem(editor.window, kIdStatus)) SetWindowTextW(status, text.c_str());
    if (editor.window) InvalidateRect(GetDlgItem(editor.window, kIdStatus), nullptr, TRUE);
}

void ClampState(SourceState &state) {
    if (state.channels.empty()) {
        state.active = 0;
        state.selection.clear();
        return;
    }
    if (state.active >= state.channels.size()) state.active = state.channels.size() - 1;
    const std::size_t keyCount = state.channels[state.active].track.keys.size();
    for (auto it = state.selection.begin(); it != state.selection.end();) {
        if (*it >= keyCount)
            it = state.selection.erase(it);
        else
            ++it;
    }
}

// ---------------------------------------------------------------------------
// Forward declarations of the interaction and painting entry points.
// ---------------------------------------------------------------------------
void LayoutEditor(Editor &editor);
void RevealLayoutControl(Editor &editor, HWND control);
void RefreshEditorsUi(Editor &editor);
void InvalidateCanvas(Editor &editor);
void UpdateMmdPanel(Editor &editor);
void ApplyMmdCoordinateFields(Editor &editor);
void OnPlayheadTimer(Editor &editor, bool pullSelection = true);
void FitAll(Editor &editor);
void ApplyLanguage(Editor &editor);
void PopulateChannels(Editor &editor);
void SyncSelectionToList(Editor &editor);
void UpdateWindowTitle(Editor &editor);
void FillSourceCombo(Editor &editor);
void UpdateCompareUi(Editor &editor);
void MaterializeCompareMask(Editor &editor);
void UpdateKeyFields(Editor &editor);
void UpdateBakeFields(Editor &editor);
void UpdateEnabledState(Editor &editor);
bool PullKeySelection(Editor &editor, bool publishUi = true, bool ownedOperation = false);
void PublishKeySelection(Editor &editor,bool ownedOperation=false);

// ---------------------------------------------------------------------------
// Hover help.  The hint line is a control of its own above the status line:
// showing or clearing it never touches the persistent status or error text, so
// a failed write stays readable while the pointer explains a control.
// ---------------------------------------------------------------------------
// One hint per control that explains itself; -1 means "nothing to say".
int HintForControl(int id) {
    switch (id) {
    case kIdChannelList: return StrHintChannelList;
    case kIdCompareSameGroup:
    case kIdCompareAllGroups:
    case kIdCompareFree: return StrHintCompareMode;
    case kIdCompareFilter: return StrHintCompareFilter;
    case kIdAddKey: return StrHintAddKey;
    case kIdDeleteKey: return StrHintDeleteKey;
    case kIdApplyKey: return StrHintApplyKey;
    case kIdInterpolationCombo: return StrHintInterpolation;
    case kIdTangentCombo: return StrHintTangent;
    case kIdMiniMode:
    case kIdMmdX1: case kIdMmdY1: case kIdMmdX2: case kIdMmdY2: return StrHintMmdHandles;
    case kIdPreviousKey: case kIdPreviousFrame: case kIdNextFrame: case kIdNextKey: return StrHintNavigation;
    default: return -1;
    }
}

// Stable numbers for the hint hook; 0 means no hint is shown.
int HoverHintCode(int hint) {
    switch (hint) {
    case StrHintChannelList: return 1;
    case StrHintCompareMode: return 2;
    case StrHintCompareFilter: return 3;
    case StrHintAddKey: return 4;
    case StrHintDeleteKey: return 5;
    case StrHintApplyKey: return 6;
    case StrHintCanvas: return 7;
    case StrHintMmdHandles: return 8;
    case StrHintTimeBar: return 9;
    case StrHintValueBar: return 10;
    case StrHintInterpolation: return 11;
    case StrHintTangent: return 12;
    default: return 0;
    }
}

void ApplyHoverHintText(Editor &editor) {
    const auto lang = editor.session->language;
    std::wstring text = editor.hoverHint >= 0 ? T(lang, static_cast<Str>(editor.hoverHint)) : L"";
    if (editor.hoverHint == StrHintMmdHandles && CurrentState(editor).valuePanel)
        text = lang == 2 ? L"数值贝塞尔按帧和实际数值调整手柄。可输入小数，按 Enter 应用。两个控制点的帧号须在区间内依次递增。"
             : lang == 1 ? L"Value Bézier uses frame and value. Enter applies fractional coordinates. Keep both frames in order inside the interval."
                         : L"値ベジェはフレームと値で調整します。小数入力後 Enter で適用。制御点は区間内で時間順に指定します。";
    SetControlText(editor.window, kIdHoverHint, text);
}

void SetHoverHint(Editor &editor, int hint) {
    if(hint==StrHintCanvas)hint=-1;
    if (editor.hoverHint == hint) return;
    editor.hoverHint = hint;
    ApplyHoverHintText(editor);
}

// Arms the WM_MOUSELEAVE notification, which is the only reliable "the pointer
// left this control" signal for a child that has no capture.
void TrackMouseLeave(HWND window) {
    TRACKMOUSEEVENT track = {};
    track.cbSize = sizeof(track);
    track.dwFlags = TME_LEAVE;
    track.hwndTrack = window;
    TrackMouseEvent(&track);
}

// ---------------------------------------------------------------------------
// Comparison display.  The source declares whether it takes part at all; the
// comparison curves themselves are always derived from the channel data, so a
// mode switch never writes anything back to the source.
// ---------------------------------------------------------------------------
bool ComparisonSupported(Editor &editor) {
    if (editor.sourceIndex >= editor.session->sources.size()) return false;
    const Source &source = editor.session->sources[editor.sourceIndex];
    return source.comparisonEnabled || source.readComparisonMode != nullptr ||
           source.writeComparisonMode != nullptr;
}

// Channels drawn behind the main curve, in channel order.  The display flag is
// the whole truth here: an automatic mode writes its result into those flags the
// moment it is picked (MaterializeCompareMask), so the list ticks, the canvas
// and this list always describe the same set of curves.  A curve that is not
// ticked is never drawn, and a curve without keys has nothing to draw.  Only a
// source that declares comparison support honours kCompareOff; a plain source
// (camera, bone, light ...) always shows its visible registered curves.
std::vector<std::size_t> ComparedChannels(Editor &editor) {
    std::vector<std::size_t> compared;
    SourceState &state = CurrentState(editor);
    if (state.channels.empty()) return compared;
    if (ComparisonSupported(editor) && state.compareMode == kCompareOff) return compared;
    const std::size_t main = std::min(state.active, state.channels.size() - 1);
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        if (index == main) continue;
        const Channel &channel = state.channels[index];
        if (!curve_comparison::IsRegistered(channel.track)) continue;
        if (!channel.selected) continue;
        compared.push_back(index);
    }
    return compared;
}

// ---------------------------------------------------------------------------
// Canvas transforms.
// ---------------------------------------------------------------------------
double PlotWidth(const Editor &editor) {
    return static_cast<double>(editor.plot.right - editor.plot.left);
}

double PlotHeight(const Editor &editor) {
    return static_cast<double>(editor.plot.bottom - editor.plot.top);
}

bool TimeToX(const Editor &editor, double frame, double &x) {
    const double span = editor.timeEnd - editor.timeStart;
    if (!(span > 0.0) || PlotWidth(editor) <= 0) return false;
    x = editor.plot.left + (frame - editor.timeStart) / span * PlotWidth(editor);
    return true;
}

bool XToTime(const Editor &editor, double x, double &frame) {
    const double span = editor.timeEnd - editor.timeStart;
    if (!(span > 0.0) || PlotWidth(editor) <= 0) return false;
    frame = editor.timeStart + (x - editor.plot.left) / PlotWidth(editor) * span;
    return true;
}

void ValueRange(const Editor &editor, double &low, double &high) {
    if (editor.viewMode == 0) {
        low = editor.valueLow;
        high = editor.valueHigh;
    } else {
        low = editor.speedLow;
        high = editor.speedHigh;
    }
}

bool ValueToY(const Editor &editor, double value, double &y) {
    double low = 0, high = 0;
    ValueRange(editor, low, high);
    if (!(high > low) || PlotHeight(editor) <= 0) return false;
    y = editor.plot.bottom - (value - low) / (high - low) * PlotHeight(editor);
    return true;
}

bool YToValue(const Editor &editor, double y, double &value) {
    double low = 0, high = 0;
    ValueRange(editor, low, high);
    if (!(high > low) || PlotHeight(editor) <= 0) return false;
    value = low + (editor.plot.bottom - y) / PlotHeight(editor) * (high - low);
    return true;
}

// Key position including the live drag preview.
POINT KeyPoint(Editor &editor, std::size_t index) {
    POINT point = {-1, -1};
    if (!editor.states||editor.sourceIndex >= editor.states->size()) return point;
    SourceState &state = (*editor.states)[editor.sourceIndex];
    if (state.channels.empty()) return point;
    const Channel &active = state.channels[state.active];
    if (index >= active.track.keys.size()) return point;
    Key key = active.track.keys[index];
    if (editor.drag == Drag::Keys && editor.dragSelection.count(index)) {
        key.frame = static_cast<std::int32_t>(key.frame + editor.dragFrameDelta);
        key.value += editor.dragValueDelta;
    }
    double x = 0, y = 0;
    if (!TimeToX(editor, static_cast<double>(key.frame), x)) return point;
    if (editor.viewMode == 0) {
        if (!ValueToY(editor, key.value, y)) return point;
    } else {
        const Sample sample = SampleChannel(editor,active,static_cast<double>(key.frame));
        if (!ValueToY(editor, sample.derivative * kFramesPerSecond, y)) return point;
    }
    point.x = static_cast<LONG>(std::lround(x));
    point.y = static_cast<LONG>(std::lround(y));
    return point;
}

int KeyAtPoint(Editor &editor, POINT point, double radius) {
    return WithSamplingSlice(editor,[&]{
    SourceState &state = CurrentState(editor);
    if (state.channels.empty()) return -1;
    const Channel &active = state.channels[state.active];
    int best = -1;
    double bestDistance = radius;
    for (std::size_t index = 0; index < active.track.keys.size(); ++index) {
        const POINT centre = KeyPoint(editor, index);
        if (centre.x < 0) continue;
        const double dx = static_cast<double>(point.x - centre.x);
        const double dy = static_cast<double>(point.y - centre.y);
        const double distance = std::sqrt(dx * dx + dy * dy);
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = static_cast<int>(index);
        }
    }
    return best;
    });
}

// Screen point of a key's Bezier handle on one side (value view only).  False
// when the side has no curved interval: a straight side shows no handle.
bool HandlePoint(const Editor &editor, const Track &track, std::size_t key, bool outSide, POINT &point) {
    if (editor.viewMode != 0 || key >= track.keys.size() || track.discrete) return false;
    const std::size_t end = outSide ? key + 1 : key;
    if (end == 0 || end >= track.keys.size()) return false;
    if (track.keys[end].interpolation != Interpolation::Bezier) return false;
    if (animation_curve::SideIsStraight(track, key, outSide)) return false;
    const Key &k = track.keys[key];
    const double span = static_cast<double>(track.keys[end].frame) - track.keys[end - 1].frame;
    if (!(span > 0.0)) return false;
    const double weight = outSide ? k.outWeight : k.inWeight;
    const double slope = outSide ? k.outSlope : k.inSlope;
    const double dt = weight * span * (outSide ? 1.0 : -1.0);
    double x = 0, y = 0;
    if (!TimeToX(editor, k.frame + dt, x) || !ValueToY(editor, k.value + slope * dt, y)) return false;
    if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 1e6 || std::fabs(y) > 1e6) return false;
    point.x = static_cast<LONG>(std::lround(x));
    point.y = static_cast<LONG>(std::lround(y));
    return true;
}

// Handle of a selected key under the pointer: returns the key, or -1.
int HandleAtPoint(Editor &editor, POINT point, double &bestDistance, bool &outSide) {
    SourceState &state = CurrentState(editor);
    if (state.channels.empty() || editor.viewMode != 0) return -1;
    const Track &track = state.channels[state.active].track;
    int best = -1;
    for (const std::size_t index : state.selection) {
        for (bool side : {false, true}) {
            POINT handle{};
            if (!HandlePoint(editor, track, index, side, handle)) continue;
            const double distance = std::hypot(double(point.x - handle.x), double(point.y - handle.y));
            if (distance <= bestDistance) {
                bestDistance = distance;
                best = static_cast<int>(index);
                outSide = side;
            }
        }
    }
    return best;
}
// ---------------------------------------------------------------------------
// Editing transactions.
// ---------------------------------------------------------------------------
bool ReadRegisteredSource(Editor &editor, bool publishUi = true);
bool RefreshExternalSource(Editor& editor, bool report = true, bool ownedOperation = false);
void PollExternalHistory(Editor& editor);

bool QueryExternalHistory(Editor& editor, bool report) {
    auto& state=CurrentState(editor);
    if(editor.externalCallbackActive)return false;
    std::wstring error;HistoryState current{};bool accepted=false;
    if(editor.session->history.query&&editor.session->history.traverse){
        ExternalOperation callback(editor,&Editor::externalCallbackActive);
        try{accepted=InvokeProvider(editor,editor.session->history.query,current,error);}
        catch(const RetiredContinuation&){throw;}
        catch(...){error=T(editor.session->language,StrHistoryUnavailable);}
    }else error=T(editor.session->language,StrHistoryUnavailable);
    state.externalReady=accepted;
    if(accepted)state.externalState=current;
    else if(report)SetStatus(editor,error.empty()?T(editor.session->language,StrHistoryUnavailable):error,true);
    return accepted;
}

bool CheckSourceCurrentPayload(Editor &editor) {
    Source &source = CurrentSource(editor);
    if(source.externalHistory){
        if(!QueryExternalHistory(editor,true)){UpdateEnabledState(editor);return false;}
        if(CurrentState(editor).externalReadPending){
            RefreshExternalSource(editor,true,true);return false;
        }
    }
    std::vector<Channel> latest;
    std::wstring error;
    bool accepted=false;
    try{
        accepted=ReadSource(editor,latest,error);
    }catch(const RetiredContinuation&){throw;}
    catch(...){error.clear();}
    if (!accepted) {
        if(source.externalHistory){
            auto& state=CurrentState(editor);state.valid=false;state.externalReadPending=true;
            state.reason=std::wstring(T(editor.session->language,StrReadFailed))+error;UpdateEnabledState(editor);
        }
        SetStatus(editor, std::wstring(T(editor.session->language, StrReadFailed)) + error, true);
        return false;
    }
    editor.pendingSources.erase(source.id);
    if (SameCurveData(CurrentState(editor).channels, latest)) return true;
    // Native keyboard/mouse edits may bypass the menu notification. Compare
    // with the host before every write, including undo and redo.
    if(source.externalHistory)RefreshExternalSource(editor,true,true);else ReadRegisteredSource(editor);
    SetStatus(editor, T(editor.session->language, StrSourceChanged), true);
    return false;
}

bool CheckSourceCurrent(Editor& editor){
    if(editor.externalOperationActive||editor.externalCallbackActive)return false;
    EditorLease continuation(editor);bool current=false;
    {
        // latest's sample capture destructors are still part of this read-only
        // preflight. They may retire it, but cannot start nested authoring.
        ExternalOperation operation(editor,&Editor::externalOperationActive);
        current=CheckSourceCurrentPayload(editor);
    }
    continuation.ReleaseStorage();continuation.RequireCurrent();return current;
}

void AdoptWrittenChannels(Editor &editor, std::vector<Channel> channels) {
    EditorLease continuation(editor);
    SourceState &state = CurrentState(editor);
    {
        auto retired=std::move(state.channels);
        ++state.channelGeneration;
        state.channels=std::move(channels);
    }
    continuation.RequireCurrent();
    // Publication already succeeded. Keep its detached channels as a fallback
    // before any canonical read or display-map allocation can fail.
    state.valid=false;
    try {
        std::vector<Channel> canonical;
        std::wstring error;
        if (ReadSource(editor,canonical,error)) {
            std::map<std::string, bool> display;
            for (const auto &channel : state.channels) display[channel.id] = channel.selected;
            for (auto &channel : canonical) {
                const auto found = display.find(channel.id);
                if (found != display.end()) channel.selected = found->second;
            }
            {
                auto retired=std::move(state.channels);
                ++state.channelGeneration;
                state.channels=std::move(canonical);
            }
            continuation.RequireCurrent();
            state.valid=true;state.reason.clear();
        }else{
            state.reason=std::wstring(T(editor.session->language,StrReadFailed))+error;
        }
    }catch(const RetiredContinuation&){throw;}
    catch(...){
        continuation.RequireCurrent();
        state.valid=false;state.reason.clear();
    }
}

// All payloads move without invoking Channel.sample's user copy constructor.
// Keep a moved source slot until acceptance, so failure restores without an
// allocation and never puts an old node into a replacement Session.
using SnapshotOwner=std::unique_ptr<Snapshot>;
static_assert(std::is_nothrow_move_constructible_v<SnapshotOwner>);
static_assert(std::is_nothrow_move_assignable_v<SnapshotOwner>);
static_assert(noexcept(std::declval<Snapshot&>().channels.swap(std::declval<Snapshot&>().channels)));
static_assert(noexcept(std::declval<Snapshot&>().selection.swap(std::declval<Snapshot&>().selection)));
class LocalWriteRollback {
    Editor& editor_;
    EditorLease lease_;
    Snapshot& before_;
    SnapshotOwner* requested_;
    std::vector<SnapshotOwner>* source_;
    bool active_=true,valid_;
public:
    LocalWriteRollback(Editor& editor,Snapshot& before,SnapshotOwner* requested=nullptr,
        std::vector<SnapshotOwner>* source=nullptr) noexcept : editor_(editor),lease_(editor),before_(before),
        requested_(requested),source_(source),valid_(CurrentState(editor).valid) {}
    ~LocalWriteRollback(){Restore();}
    void Restore()noexcept{
        if(!active_)return;
        active_=false;
        if(!lease_.CurrentSource())return;
        auto& state=CurrentState(editor_);
        ++state.channelGeneration;
        state.channels.swap(before_.channels);
        state.active=before_.active;state.selection.swap(before_.selection);state.valid=valid_;
        if(source_&&requested_)(*source_).back()=std::move(*requested_);
    }
    void Accepted()noexcept{active_=false;}
    void RequireCurrent()const{lease_.RequireCurrent();}
};

bool CommitLocalChannels(Editor& editor,std::vector<Channel> next,const std::wstring& success,
    InsertionWriteBoundary* insertion){
    auto& state=CurrentState(editor);
    auto previous=std::make_unique<Snapshot>();previous->active=state.active;previous->selection=state.selection;
    state.undo.reserve(state.undo.size()+1);
    previous->channels.swap(state.channels);
    ++state.channelGeneration;
    LocalWriteRollback rollback(editor,*previous);
    bool published=false;
    try{
        std::wstring error;
        const bool accepted=InvokeInsertionWriter(editor,CurrentSource(editor).apply,std::as_const(next),error,insertion);
        if(!accepted){
            rollback.Restore();rollback.RequireCurrent();
            RefreshEditorsUi(editor);
            SetStatus(editor,std::wstring(T(editor.session->language,StrApplyRejected))+error,true);
            return false;
        }
        published=true;rollback.Accepted();
        {
            auto retiredRedo=std::move(state.redo);
            SnapshotOwner retiredOldest;
            state.undo.push_back(std::move(previous));
            if(state.undo.size()>static_cast<std::size_t>(kUndoDepth)){
                retiredOldest=std::move(state.undo.front());
                state.undo.erase(state.undo.begin());
            }
            AdoptWrittenChannels(editor,std::move(next));
        }
        rollback.RequireCurrent();
        ClampState(state);
        if(state.valid)PublishKeySelection(editor,true);
        RefreshEditorsUi(editor);
        SetStatus(editor,state.valid?success:state.reason,!state.valid);
        return true;
    }catch(const RetiredContinuation&){throw;}
    catch(...){
        if(!published)rollback.Restore();
        rollback.RequireCurrent();
        if(published){state.valid=false;state.reason.clear();}
        RefreshEditorsUi(editor);
        SetStatus(editor,T(editor.session->language,StrHistoryFailed),true);
        return published;
    }
}

bool CommitPreparedChannels(Editor &editor, std::vector<Channel>& next, const std::wstring &success,
                            bool linkMmdHandles,InsertionWriteBoundary* insertion) {
    SourceState &state = CurrentState(editor);
    Source &source = CurrentSource(editor);
    // Value-curve tangents are governed by Free/Aligned, not the legacy
    // 0..127 panel's automatic adjacent-control setting.
    bool linkAdjacent=false;
    if(linkMmdHandles&&source.linkAdjacentControls){
        try{
            ExternalOperation callback(editor,&Editor::externalCallbackActive);
            linkAdjacent=InvokeProvider(editor,source.linkAdjacentControls);
        }catch(const RetiredContinuation&){throw;}
        catch(...){SetStatus(editor,T(editor.session->language,StrHistoryFailed),true);return false;}
    }
    if (linkAdjacent) {
        // Detect explicit edits before linking: derived neighbour changes must
        // not cascade along the entire track or overwrite another edited handle.
        // Only interpolation geometry is needed here. Copying whole Channels
        // would also run an unrelated user Channel.sample copy constructor.
        std::vector<Channel> explicitChannels(next.size());
        for(std::size_t c=0;c<next.size();++c){
            explicitChannels[c].track=next[c].track;
            explicitChannels[c].nativeControls=next[c].nativeControls;
            explicitChannels[c].controlGeometry=next[c].controlGeometry;
        }
        for (std::size_t c=0;c<next.size()&&c<state.channels.size();++c) {
            const auto& old=state.channels[c].track;const auto& edited=explicitChannels[c].track;
            if(old.discrete||old.keys.size()!=edited.keys.size())continue;
            bool sameKeys=true;
            for(std::size_t k=0;k<old.keys.size();++k)
                if(old.keys[k].frame!=edited.keys[k].frame||old.keys[k].value!=edited.keys[k].value)sameKeys=false;
            if(!sameKeys)continue;
            for(std::size_t end=1;end<edited.keys.size();++end) {
                std::array<double,4> before{},after{};
                if(!ReadChannelControls(state.channels[c],end,before)||!ReadChannelControls(explicitChannels[c],end,after))continue;
                for(bool start : {true,false}) {
                    const int pair=start?0:2;
                    if(before[pair]==after[pair]&&before[pair+1]==after[pair+1])continue;
                    if((start&&end==1)||(!start&&end+1>=edited.keys.size()))continue;
                    const auto adjacent=start?end-1:end+1;
                    std::array<double,4> neighbor{},oldNeighbor{},explicitNeighbor{};
                    if(!ReadChannelControls(next[c],adjacent,neighbor)||
                       !ReadChannelControls(state.channels[c],adjacent,oldNeighbor)||
                       !ReadChannelControls(explicitChannels[c],adjacent,explicitNeighbor))continue;
                    const int target=start?2:0;
                    if(oldNeighbor[target]!=explicitNeighbor[target]||oldNeighbor[target+1]!=explicitNeighbor[target+1])continue;
                    if(!interpolation_link::Mirror(neighbor,after,start))continue;
                    std::string detail;
                    if(!SetChannelControls(next[c],adjacent,neighbor,detail)) {
                        SetStatus(editor,Widen(detail),true);return false;
                    }
                }
            }
        }
    }
    // Rotation and scale axes share one native easing lane. Apply a handle
    // change to its siblings before the single host write.
    for (std::size_t c = 0; c < next.size() && c < state.channels.size(); ++c) {
        if (next[c].interpolationGroup.empty()) continue;
        // A native subdivision already handles its linked lanes. Indices no
        // longer identify the same intervals after inserting/deleting a key.
        const auto& previousKeys = state.channels[c].track.keys;
        const auto& nextKeys = next[c].track.keys;
        if (previousKeys.size() != nextKeys.size() ||
            !std::equal(previousKeys.begin(), previousKeys.end(), nextKeys.begin(),
                [](const Key& a, const Key& b) { return a.frame == b.frame; })) continue;
        for (std::size_t end = 1; end < next[c].track.keys.size(); ++end) {
            std::array<double,4> before{}, after{};
            const auto& previous = state.channels[c];
            if (!ReadChannelControls(previous, end, before) && !ReadMmdFallback(previous, end, before)) continue;
            if (!ReadChannelControls(next[c], end, after) || before == after) continue;
            for (Channel &sibling : next) {
                if (sibling.interpolationGroup != next[c].interpolationGroup) continue;
                std::string detail;
                if (!SetChannelControls(sibling, end, after, detail)) {
                    SetStatus(editor, Widen(detail), true);
                    return false;
                }
            }
        }
    }
    if (!state.valid) {
        SetStatus(editor, state.reason.empty() ? T(editor.session->language, StrNoRead) : state.reason, true);
        return false;
    }
    for (const Channel &channel : next) {
        std::string error;
        if (!animation_curve::Validate(channel.track, error)) {
            SetStatus(editor, std::wstring(T(editor.session->language, StrInvalidTrack)) + Widen(error), true);
            return false;
        }
    }
    if (!source.apply) {
        SetStatus(editor, T(editor.session->language, StrNoApply), true);
        return false;
    }
    if(source.externalHistory&&SameCurveData(state.channels,next)){
        SetStatus(editor,success,false);return true;
    }
    if(!source.externalHistory)return CommitLocalChannels(editor,std::move(next),success,insertion);
    std::wstring error;
    bool accepted=false;
    // next is owned by this call, so a provider can retire the source without
    // invalidating its input. Retirement unwinds before local history or the
    // canonical read can act on an already-published host edit.
    try{accepted=InvokeInsertionWriter(editor,source.apply,std::as_const(next),error,insertion);}catch(const RetiredContinuation&){throw;}
    catch(...){error=T(editor.session->language,StrHistoryFailed);}
    if (!accepted) {
        std::wstring message = T(editor.session->language, StrApplyRejected);
        if (!error.empty()) message += error;
        else if (state.reason.empty()) message += T(editor.session->language, StrReady);
        SetStatus(editor, message, true);
        return false;
    }
    // A successful host write is already committed. Canonical refresh is
    // read-only and may be retried; never retain a second undo snapshot.
    state.valid=false;state.externalReadPending=true;
    RefreshExternalSource(editor,true,true);
    ClampState(state);
    if(state.valid)PublishKeySelection(editor,true);
    RefreshEditorsUi(editor);
    SetStatus(editor, state.valid ? success : state.reason, !state.valid);
    return true;
}

bool CommitChannels(Editor &editor, std::vector<Channel> next, const std::wstring &success,
                    bool linkMmdHandles = false,const SamplingView* insertionView = nullptr) {
    EditorLease continuation(editor);
    InsertionWriteBoundary insertion{insertionView};
    try{
        // CheckSourceCurrent's latest channels can run capture destructors on
        // either return path. Do not hand old prepared data to a new Session.
        const bool current=CheckSourceCurrent(editor);
        continuation.RequireCurrent();
        if(insertionView)RequireInsertionView(editor,continuation,*insertionView);
        bool accepted=false;
        {
            ExternalOperation operation(editor,&Editor::externalOperationActive);
            if(current){
                if(insertionView)RequireInsertionView(editor,continuation,*insertionView);
                accepted=CommitPreparedChannels(editor,next,success,linkMmdHandles,insertionView?&insertion:nullptr);
            }
            // Parameters otherwise outlive our local leases. Empty this one
            // explicitly and validate after its last sample capture release.
            ReleaseChannelPayload(editor,continuation,next);
        }
        continuation.ReleaseStorage();continuation.RequireCurrent();
        if(insertionView&&!insertion.started)RequireInsertionView(editor,continuation,*insertionView);
        return accepted;
    }catch(...){
        ReleaseChannelPayload(editor,continuation,next);
        continuation.ReleaseStorage();continuation.RequireCurrent();
        if(insertionView&&!insertion.started)RequireInsertionView(editor,continuation,*insertionView);
        throw;
    }
}

std::vector<Channel> CopyChannels(Editor &editor) {
    EditorLease continuation(editor);std::vector<Channel> channels;
    try{
        {
            ExternalOperation operation(editor,&Editor::externalOperationActive);
            ExternalOperation callback(editor,&Editor::externalCallbackActive);
            channels=CurrentState(editor).channels;
        }
        continuation.ReleaseStorage();continuation.RequireCurrent();
        return channels;
    }catch(...){
        ReleaseChannelPayload(editor,continuation,channels);
        continuation.ReleaseStorage();continuation.RequireCurrent();throw;
    }
}

bool ApplySnapshot(Editor& editor,const Snapshot& snapshot,std::wstring& error){
    // snapshot is privately moved out of its retained stack slot. Its channels
    // remain independent of both the live source and a replacement Session.
    return InvokeProvider(editor,CurrentSource(editor).apply,snapshot.channels,error);
}

void TraverseExternalHistory(Editor& editor,bool redo){
    auto& state=CurrentState(editor);
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    if(!QueryExternalHistory(editor,true)){UpdateEnabledState(editor);return;}
    if(state.externalReadPending){RefreshExternalSource(editor);return;}
    if(!(redo?state.externalState.canRedo:state.externalState.canUndo)){
        SetStatus(editor,T(editor.session->language,redo?StrNothingRedo:StrNothingUndo),true);UpdateEnabledState(editor);return;
    }
    ExternalOperation operation(editor,&Editor::externalOperationActive);
    bool committed=false;std::wstring error;
    {
        ExternalOperation callback(editor,&Editor::externalCallbackActive);
        try{committed=InvokeProvider(editor,editor.session->history.traverse,redo,error);}catch(const RetiredContinuation&){throw;}
        catch(...){error=T(editor.session->language,StrHistoryFailed);}
    }
    if(!committed){
        QueryExternalHistory(editor,false);UpdateEnabledState(editor);
        SetStatus(editor,error.empty()?T(editor.session->language,StrHistoryFailed):error,true);return;
    }
    // The operation has succeeded even if the following read fails. Disable
    // further edits until a timer/Refresh canonical read succeeds.
    state.valid=false;state.externalReadPending=true;
    if(RefreshExternalSource(editor,true,true))SetStatus(editor,T(editor.session->language,redo?StrRedone:StrUndone),false);
}
void TraverseLocalHistory(Editor& editor,bool redo){
    if (!CheckSourceCurrent(editor)) return;
    ExternalOperation operation(editor,&Editor::externalOperationActive);
    auto& state=CurrentState(editor);
    auto& source=redo?state.redo:state.undo;
    auto& destination=redo?state.undo:state.redo;
    if(source.empty()||!CurrentSource(editor).apply){
        SetStatus(editor,T(editor.session->language,redo?StrNothingRedo:StrNothingUndo),true);
        return;
    }
    auto previous=std::make_unique<Snapshot>();previous->active=state.active;previous->selection=state.selection;
    destination.reserve(destination.size()+1);
    SnapshotOwner requested=std::move(source.back()); // Leave an empty restoration slot.
    previous->channels.swap(state.channels);
    ++state.channelGeneration;
    LocalWriteRollback rollback(editor,*previous,&requested,&source);
    bool published=false;
    try{
        std::wstring error;
        if(!ApplySnapshot(editor,*requested,error)){
            rollback.Restore();rollback.RequireCurrent();
            RefreshEditorsUi(editor);
            SetStatus(editor,std::wstring(T(editor.session->language,StrApplyRejected))+error,true);return;
        }
        published=true;rollback.Accepted();
        source.pop_back();destination.push_back(std::move(previous));
        state.active=requested->active;state.selection.swap(requested->selection);
        AdoptWrittenChannels(editor,std::move(requested->channels));
        rollback.RequireCurrent();ClampState(state);
        RefreshEditorsUi(editor);
        SetStatus(editor,state.valid?T(editor.session->language,redo?StrRedone:StrUndone):state.reason,!state.valid);
    }catch(const RetiredContinuation&){throw;}
    catch(...){
        if(!published)rollback.Restore();
        rollback.RequireCurrent();
        if(published){state.valid=false;state.reason.clear();}
        RefreshEditorsUi(editor);SetStatus(editor,T(editor.session->language,StrHistoryFailed),true);
    }
}
void UndoOnce(Editor &editor) {
    if(CurrentSource(editor).externalHistory){TraverseExternalHistory(editor,false);return;}
    TraverseLocalHistory(editor,false);
}

void RedoOnce(Editor &editor) {
    if(CurrentSource(editor).externalHistory){TraverseExternalHistory(editor,true);return;}
    TraverseLocalHistory(editor,true);
}

// Reads the current source.  `adopted` reports whether the freshly read data
// differs from the local copy, which is how an external edit is detected.
bool ReadCurrentSource(Editor &editor, bool *adopted) {
    EditorLease continuation(editor);
    Source &source = CurrentSource(editor);
    SourceState &state = CurrentState(editor);
    if (!source.read) {
        state.valid = false;
        state.reason = T(editor.session->language, StrNoRead);
        if (adopted) *adopted = false;
        return false;
    }
    std::vector<Channel> channels;
    std::wstring error;
    const bool accepted=ReadSource(editor,channels,error);
    continuation.RequireCurrent();
    if (!accepted) {
        ReleaseChannelPayload(editor,continuation,channels);
        state.valid = false;
        state.reason = std::wstring(T(editor.session->language, StrReadFailed)) + (error.empty() ? std::wstring() : error);
        if (adopted) *adopted = false;
        return false;
    }
    const bool changed = !state.loaded || !SameCurveData(state.channels, channels);
    {
        ExternalOperation callback(editor,&Editor::externalCallbackActive);
        auto retired=std::move(state.channels);
        ++state.channelGeneration;
        state.channels=std::move(channels);
    }
    continuation.RequireCurrent();
    state.loaded = true;
    state.valid = true;
    state.reason.clear();
    ClampState(state);
    // The host hands its own display flags over with the channels.  A read is
    // the one place they enter the editor, so this is where an automatic
    // comparison mode re-establishes its mask: otherwise a re-read would leave
    // the list claiming curves the canvas does not draw.
    MaterializeCompareMask(editor);
    if (adopted) *adopted = changed;
    return true;
}

void ReadAndAdopt(Editor &editor, bool dropHistoryOnChange) {
    if(CurrentSource(editor).externalHistory){
        if(RefreshExternalSource(editor))FitAll(editor);return;
    }
    SourceState &state = CurrentState(editor);
    bool changed = false;
    const bool ok = ReadCurrentSource(editor, &changed);
    if (!ok) {
        RefreshEditorsUi(editor);
        InvalidateCanvas(editor);
        // An invalid source keeps whatever it last had, disables editing and
        // states the reason in the status line.
        SetStatus(editor, state.reason, true);
        return;
    }
    if (changed && dropHistoryOnChange) {
        state.undo.clear();
        state.redo.clear();
        state.selection.clear();
    }
    // A read that only renamed channels keeps the local selection, the undo
    // stacks and every key value; the new labels are simply adopted.
    RefreshEditorsUi(editor);
    UpdateWindowTitle(editor);
    FillSourceCombo(editor);
    FitAll(editor);
    if (state.status.empty()) SetStatus(editor, T(editor.session->language, StrReady), false);
}

// External registration changes data, while the editor's view remains local.
// Match selection by frame because insertion can change every following index.
bool ReadRegisteredSource(Editor &editor, bool publishUi) {
    SourceState &state = CurrentState(editor);
    std::map<std::string, bool> display;
    std::string activeId;
    std::set<std::int32_t> selectedFrames;
    for (const Channel &channel : state.channels) display[channel.id] = channel.selected;
    if (state.active < state.channels.size()) {
        const Channel &active = state.channels[state.active];
        activeId = active.id;
        for (std::size_t index : state.selection)
            if (index < active.track.keys.size()) selectedFrames.insert(active.track.keys[index].frame);
    }
    bool changed = false;
    if (!ReadCurrentSource(editor, &changed)) {
        if (publishUi) {
            RefreshEditorsUi(editor);
            InvalidateCanvas(editor);
            SetStatus(editor, state.reason, true);
        }
        return false;
    }
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        Channel &channel = state.channels[index];
        const auto previous = display.find(channel.id);
        if (previous != display.end()) channel.selected = previous->second;
        if (channel.id == activeId) state.active = index;
    }
    if (changed) {
        state.undo.clear();
        state.redo.clear();
    }
    state.selection.clear();
    if (state.active < state.channels.size()) {
        const auto &keys = state.channels[state.active].track.keys;
        for (std::size_t index = 0; index < keys.size(); ++index)
            if (selectedFrames.count(keys[index].frame)) state.selection.insert(index);
    }
    PullKeySelection(editor,publishUi,true);
    if (publishUi) {
        RefreshEditorsUi(editor);
        UpdateWindowTitle(editor);
        FillSourceCombo(editor);
        InvalidateCanvas(editor);
        if (changed || state.statusError) SetStatus(editor, T(editor.session->language, StrReady), false);
    }
    return changed;
}

bool RefreshExternalSource(Editor& editor,bool report,bool ownedOperation){
    auto& state=CurrentState(editor);
    if((editor.externalOperationActive&&!ownedOperation)||editor.externalCallbackActive)return false;
    if(!QueryExternalHistory(editor,report)){UpdateEnabledState(editor);return false;}
    const auto revision=state.externalState.revision;
    bool changed=false;
    {
        ExternalOperation operation(editor,&Editor::externalOperationActive);
        // Publish the controls only after the canonical read and its revision
        // have both been validated. A successful write is pending during this
        // read; disabling then re-enabling its focused edit would lose focus.
        try{changed=ReadRegisteredSource(editor,false);}catch(const RetiredContinuation&){throw;}
        catch(...){
            state.valid=false;state.reason=T(editor.session->language,StrHistoryRefreshPending);
        }
    }
    const bool queried=QueryExternalHistory(editor,report);
    if(state.valid&&queried&&state.externalState.revision==revision){
        state.observedHistoryRevision=revision;state.externalObserved=true;state.externalReadPending=false;
        if(changed||state.statusError)SetStatus(editor,T(editor.session->language,StrReady),false);
    }else{
        state.externalReadPending=true;
        if(state.valid){state.valid=false;state.reason=T(editor.session->language,StrHistoryRefreshChanged);}
        if(report)SetStatus(editor,state.reason.empty()?T(editor.session->language,StrHistoryRefreshPending):state.reason,true);
    }
    RefreshEditorsUi(editor);
    UpdateWindowTitle(editor);
    FillSourceCombo(editor);
    return state.valid&&queried&&!state.externalReadPending;
}
void PollExternalHistory(Editor& editor){
    if(!CurrentSource(editor).externalHistory||editor.externalOperationActive||editor.externalCallbackActive)return;
    auto& state=CurrentState(editor);
    if(!QueryExternalHistory(editor,false)){UpdateEnabledState(editor);return;}
    if(editor.Navigating()||editor.drag!=Drag::None||editor.mmdDragHandle>=0){UpdateEnabledState(editor);return;}
    if(state.externalReadPending||!state.externalObserved||state.observedHistoryRevision!=state.externalState.revision)
        RefreshExternalSource(editor,false);
    else UpdateEnabledState(editor); // Limits can remove undo/redo without changing revision.
}
void ProcessSourceChanges(Editor &editor) {
    editor.sourceChangePosted = false;
    if (editor.Navigating() || editor.drag != Drag::None || editor.mmdDragHandle >= 0 || editor.externalOperationActive || editor.externalCallbackActive) {
        // Only poll while a drag or host callback delays an actual pending update.
        SetTimer(editor.window, kSourceChangedTimer, kPlayheadIntervalMs, nullptr);
        return;
    }
    KillTimer(editor.window, kSourceChangedTimer);
    std::set<std::string> pending;
    pending.swap(editor.pendingSources);
    for (std::size_t index = 0; index < editor.session->sources.size(); ++index) {
        if (!pending.count(editor.session->sources[index].id)) continue;
        if (index == editor.sourceIndex) {
            if(CurrentSource(editor).externalHistory)RefreshExternalSource(editor);else ReadRegisteredSource(editor);
        }
        // SwitchSource reads inactive sources on entry and only drops history
        // when their native data actually changed.
    }
}

// ---------------------------------------------------------------------------
// Geometry, fitting and layout.
// ---------------------------------------------------------------------------
const Channel *ChannelForTrack(Editor &editor, const Track &track) {
    for (const Channel &channel : CurrentState(editor).channels)
        if (&channel.track == &track) return &channel;
    return nullptr;
}
Sample SampleTrack(Editor &editor, const Track &track, double frame) {
    const Channel *channel = ChannelForTrack(editor, track);
    return channel ? SampleChannel(editor,*channel,frame) : animation_curve::Evaluate(track, frame);
}
TrackExtent ExtentOf(Editor& editor,const Track &track, const Channel *channel = nullptr) {
    return WithSamplingSlice(editor,[&]{
    TrackExtent extent;
    if (track.keys.empty()) return extent;
    extent.valid = true;
    extent.first = std::max(0.0, double(track.keys.front().frame));
    extent.last = std::max(extent.first, double(track.keys.back().frame));
    if (extent.last - extent.first < 1.0) {
        extent.first = std::max(0.0, extent.first - 1.0);
        extent.last += 1.0;
    }
    double low = track.keys.front().value, high = track.keys.front().value;
    double speedLow = 0, speedHigh = 0;
    bool first = true;
    for (const Key &key : track.keys) {
        low = std::min(low, key.value);
        high = std::max(high, key.value);
        const Sample sample = channel ? SampleChannel(editor,*channel,static_cast<double>(key.frame))
                                     : animation_curve::Evaluate(track,static_cast<double>(key.frame));
        const double speed = sample.derivative * kFramesPerSecond;
        if (first) {
            speedLow = speedHigh = speed;
            first = false;
        } else {
            speedLow = std::min(speedLow, speed);
            speedHigh = std::max(speedHigh, speed);
        }
    }
    // Sample interior points so an overshooting automatic curve still fits.
    const double span = extent.last - extent.first;
    for (int step = 0; step <= 32; ++step) {
        const double frame = extent.first + span * step / 32.0;
        const Sample sample = channel ? SampleChannel(editor,*channel,frame) : animation_curve::Evaluate(track,frame);
        low = std::min(low, sample.value);
        high = std::max(high, sample.value);
        const double speed = sample.derivative * kFramesPerSecond;
        speedLow = std::min(speedLow, speed);
        speedHigh = std::max(speedHigh, speed);
    }
    const double padding = std::max(1.0e-4, (high - low) * 0.12);
    extent.low = low - padding;
    extent.high = high + padding;
    const double speedPadding = std::max(1.0e-3, (speedHigh - speedLow) * 0.12);
    extent.speedLow = speedLow - speedPadding;
    extent.speedHigh = speedHigh + speedPadding;
    return extent;
    });
}

TrackExtent VisibleExtent(Editor &editor) {
    return WithSamplingSlice(editor,[&]{
    TrackExtent extent;
    const auto merge = [&](const TrackExtent &other) {
        if (!other.valid) return;
        if (!extent.valid) { extent = other; return; }
        extent.first = std::min(extent.first, other.first);
        extent.last = std::max(extent.last, other.last);
        extent.low = std::min(extent.low, other.low);
        extent.high = std::max(extent.high, other.high);
        extent.speedLow = std::min(extent.speedLow, other.speedLow);
        extent.speedHigh = std::max(extent.speedHigh, other.speedHigh);
    };
    const Track *active = ActiveTrack(editor);
    if (active && ActiveChannelVisible(editor)) merge(ExtentOf(editor,*active, ChannelForTrack(editor, *active)));
    const SourceState &state = CurrentState(editor);
    for (const std::size_t index : ComparedChannels(editor))
        merge(ExtentOf(editor,state.channels[index].track, &state.channels[index]));
    if (!extent.valid && active) merge(ExtentOf(editor,*active, ChannelForTrack(editor, *active)));
    return extent;
    });
}

// Horizontal window of the selected keys on one track.  Stale indices are
// skipped instead of read.  One key has no extent of its own, so the window
// grows one frame on both sides and then slides back inside 0..kMaximumFrame;
// several keys keep exactly their smallest and largest frame.
bool SelectedKeyWindow(const Track &track,const std::set<std::size_t> &selection,
                       double &first,double &last) {
    bool any = false;
    for (const std::size_t index : selection) {
        if (index >= track.keys.size()) continue;
        const double frame = std::clamp(static_cast<double>(track.keys[index].frame),
                                        0.0,static_cast<double>(kMaximumFrame));
        if (!any) {
            first = last = frame;
            any = true;
        } else {
            first = std::min(first, frame);
            last = std::max(last, frame);
        }
    }
    if (!any) return false;
    if (last - first < 1.0) {
        first -= 1.0;
        last += 1.0;
        if (first < 0.0) {
            last -= first;
            first = 0.0;
        }
        if (last > static_cast<double>(kMaximumFrame)) {
            first -= last - static_cast<double>(kMaximumFrame);
            last = static_cast<double>(kMaximumFrame);
        }
        first = std::max(0.0, first);
    }
    return true;
}

// Value and speed bounds of one selected frame span, measured through the
// active channel's own sampler.  The sampler keeps the native curve semantics,
// so an automatic tangent stays where the whole curve puts it; a truncated
// copy would recompute it at the cut and fit a different curve.  Selected
// endpoints, keys inside the span and interior samples contribute, and nothing
// outside the span does.
TrackExtent SelectedExtent(Editor &editor,const Track &track,const Channel &channel,
                           double first,double last) {
    TrackExtent extent;
    if (!std::isfinite(first) || !std::isfinite(last) || !(last >= first)) return extent;
    extent.valid = true;
    extent.first = first;
    extent.last = last;
    bool firstSample = true;
    double low = 0, high = 0, speedLow = 0, speedHigh = 0;
    const auto include = [&](double value,double speed) {
        if (firstSample) {
            low = high = value;
            speedLow = speedHigh = speed;
            firstSample = false;
        } else {
            low = std::min(low, value);
            high = std::max(high, value);
            speedLow = std::min(speedLow, speed);
            speedHigh = std::max(speedHigh, speed);
        }
    };
    for (const Key &key : track.keys) {
        const double frame = static_cast<double>(key.frame);
        if (frame < first || frame > last) continue;
        include(key.value, SampleChannel(editor,channel,frame).derivative * kFramesPerSecond);
    }
    const double span = last - first;
    for (int step = 0; step <= 32; ++step) {
        const double frame = first + span * step / 32.0;
        const Sample sample = SampleChannel(editor,channel,frame);
        include(sample.value, sample.derivative * kFramesPerSecond);
    }
    const double padding = std::max(1.0e-4, (high - low) * 0.12);
    extent.low = low - padding;
    extent.high = high + padding;
    const double speedPadding = std::max(1.0e-3, (speedHigh - speedLow) * 0.12);
    extent.speedLow = speedLow - speedPadding;
    extent.speedHigh = speedHigh + speedPadding;
    return extent;
}

// Fit all: a valid selection on the active track decides the span; otherwise
// the visible curves do, exactly as before.  Selection fitting uses the active
// channel's own sampler and only the selected span, so a comparison channel or
// a key outside the selection cannot enlarge the view.
void FitAll(Editor &editor) {
    WithSamplingSlice(editor,[&]{
    SourceState &state = CurrentState(editor);
    const Track *track = ActiveTrack(editor);
    const Channel *channel = ActiveChannel(editor);
    double selectedFirst = 0, selectedLast = 0;
    TrackExtent extent;
    if (track && channel && SelectedKeyWindow(*track, state.selection, selectedFirst, selectedLast))
        extent = SelectedExtent(editor, *track, *channel, selectedFirst, selectedLast);
    else
        extent = VisibleExtent(editor);
    if (!extent.valid) {
        editor.timeStart = 0;
        editor.timeEnd = 100;
        editor.valueLow = -1;
        editor.valueHigh = 1;
        editor.speedLow = -1;
        editor.speedHigh = 1;
    } else {
        editor.timeStart = extent.first;
        editor.timeEnd = extent.last;
        editor.valueLow = extent.low;
        editor.valueHigh = extent.high;
        editor.speedLow = extent.speedLow;
        editor.speedHigh = extent.speedHigh;
    }
    InvalidateCanvas(editor);
    });
}

// Fit time: only the horizontal bounds move.  A valid selection decides the
// span, otherwise the visible time extent does; both value bounds and both
// speed bounds keep the values they already had.
void FitRange(Editor &editor) {
    WithSamplingSlice(editor,[&]{
    SourceState &state = CurrentState(editor);
    const Track *track = ActiveTrack(editor);
    double first = 0, last = 100;
    if (!(track && SelectedKeyWindow(*track, state.selection, first, last))) {
        const TrackExtent extent = VisibleExtent(editor);
        if (extent.valid) {
            first = extent.first;
            last = extent.last;
        }
    }
    editor.timeStart = first;
    editor.timeEnd = last;
    InvalidateCanvas(editor);
    });
}

void CanvasMetrics(Editor &editor) {
    if (!editor.canvas) return;
    RECT client = {};
    GetClientRect(editor.canvas, &client);
    const int bar = editor.Pixels(kBarThickness);
    editor.plot.left = client.left + editor.Pixels(46);
    // Mouse coordinates share the existing status row; only the ruler remains here.
    editor.plot.top = client.top + editor.Pixels(24);
    editor.plot.right = client.right - bar;
    editor.plot.bottom = client.bottom - bar;
    if (editor.plot.right < editor.plot.left + 20) editor.plot.right = editor.plot.left + 20;
    if (editor.plot.bottom < editor.plot.top + 20) editor.plot.bottom = editor.plot.top + 20;
    editor.timeBar = {editor.plot.left,editor.plot.bottom,editor.plot.right,client.bottom};
    editor.valueBar = {editor.plot.right,editor.plot.top,client.right,editor.plot.bottom};

    // The range endpoints are key centres. Reserve room for the key and
    // its hover ring inside the paper, away from the ruler and range bars.
    const int inset=std::min({(editor.Pixels(kHandleSize)+1)/2+3,
        int(PlotWidth(editor))/4,int(PlotHeight(editor))/4});
    InflateRect(&editor.plot,-inset,-inset);
}

RECT CanvasPaper(const Editor& editor) {
    return {editor.timeBar.left,editor.valueBar.top,editor.valueBar.left,editor.timeBar.top};
}

bool OnCanvasPaper(const Editor& editor, POINT point) {
    const RECT paper=CanvasPaper(editor);
    return PtInRect(&paper,point)!=FALSE;
}

void ClipToPaper(const Editor& editor, Gdiplus::Graphics& graphics) {
    const RECT r=CanvasPaper(editor);
    graphics.SetClip(Gdiplus::Rect(r.left,r.top,r.right-r.left,r.bottom-r.top));
}

bool MouseCoordinates(Editor& editor,double& frame,double& value) {
    return editor.mouseInPlot && OnCanvasPaper(editor,editor.mousePoint) &&
        XToTime(editor,editor.mousePoint.x,frame) && YToValue(editor,editor.mousePoint.y,value) &&
        std::isfinite(frame) && std::isfinite(value);
}

void RefreshMouseReadout(Editor& editor) {
    const bool zh=editor.session->language==2,en=editor.session->language==1;
    const wchar_t* mouse=zh?L"鼠标":en?L"Mouse":L"マウス";
    const wchar_t* frameLabel=zh?L"帧":en?L"Frame":L"フレーム";
    const wchar_t* valueLabel=T(editor.session->language,editor.viewMode==0?StrViewValue:StrViewSpeed);
    double frame=0,value=0;
    wchar_t text[256]{};
    if(MouseCoordinates(editor,frame,value))
        swprintf_s(text,L"%s    %s %.2f    %s %.3f",mouse,frameLabel,frame,valueLabel,value);
    else
        swprintf_s(text,L"%s    %s --    %s --",mouse,frameLabel,valueLabel);
    if(HWND control=GetDlgItem(editor.window,kIdMouseReadout)) {
        wchar_t previous[256]{};GetWindowTextW(control,previous,256);
        if(wcscmp(previous,text)!=0)SetWindowTextW(control,text);
    }
}

void UpdateMouseReadout(Editor& editor,POINT point,bool inside=true) {
    editor.mousePoint=point;
    editor.mouseInPlot=inside && OnCanvasPaper(editor,point);
    RefreshMouseReadout(editor);
}

// ---------------------------------------------------------------------------
// Canvas painting.
// ---------------------------------------------------------------------------
// Builds the screen polyline of one track.  The main curve and every
// background comparison curve go through this one function, so they can never
// drift apart in how they are sampled.
bool CurvePoints(Editor &editor, const Channel& channel, std::vector<POINT> &points) {
    const Track& track=channel.track;
    points.clear();
    if (track.keys.empty()) return false;
    if (editor.viewMode == 1 && track.discrete) return false;
    const int width = static_cast<int>(PlotWidth(editor));
    if (width <= 1) return false;
    points.reserve(static_cast<std::size_t>(width) + 1);
    for (int offset = 0; offset <= width; ++offset) {
        const double x = editor.plot.left + offset;
        double frame = 0;
        if (!XToTime(editor, x, frame)) continue;
        const Sample sample = SampleChannel(editor,channel,frame);
        const double value = editor.viewMode == 0 ? sample.value : sample.derivative * kFramesPerSecond;
        double y = 0;
        if (!ValueToY(editor, value, y)) continue;
        if (!std::isfinite(y)) continue;
        const double clamped = std::max(-20000.0, std::min(20000.0, y));
        points.push_back(POINT{static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(clamped))});
    }
    return points.size() >= 2;
}

COLORREF ChannelColour(const Channel&channel){
    const auto separator=channel.id.find_last_of('/');
    const std::string axis=separator==std::string::npos?channel.id:channel.id.substr(separator+1);
    if(axis=="x"||axis=="rx"||axis=="sx")return curve_editor_theme::Curve(RGB(222,76,104));
    if(axis=="y"||axis=="ry"||axis=="sy")return curve_editor_theme::Curve(RGB(116,161,43));
    if(axis=="z"||axis=="rz"||axis=="sz")return curve_editor_theme::Curve(RGB(55,139,222));
    if(axis=="distance")return curve_editor_theme::Curve(RGB(157,113,226));
    if(axis=="fov")return curve_editor_theme::Curve(RGB(219,155,45));
    unsigned hash=2166136261u;
    for(unsigned char c:channel.id){hash^=c;hash*=16777619u;}
    // Scatter related channel IDs across the full hue circle while keeping
    // each channel's colour stable across refreshes and editor openings.
    hash^=hash>>16;hash*=0x7feb352du;hash^=hash>>15;hash*=0x846ca68bu;hash^=hash>>16;
    const double hue=double(hash&0xffffu)/65536.0*6.0;
    const double saturation=0.56+double((hash>>16)&255u)/255.0*0.18;
    const double value=0.76+double((hash>>24)&255u)/255.0*0.12;
    const double chroma=value*saturation;
    const double x=chroma*(1.0-std::fabs(std::fmod(hue,2.0)-1.0)),m=value-chroma;
    double r=0,g=0,b=0;
    switch(int(hue)){
    case 0:r=chroma;g=x;break;
    case 1:r=x;g=chroma;break;
    case 2:g=chroma;b=x;break;
    case 3:g=x;b=chroma;break;
    case 4:r=x;b=chroma;break;
    default:r=chroma;b=x;break;
    }
    return RGB(std::lround((r+m)*255.0),std::lround((g+m)*255.0),std::lround((b+m)*255.0));
}

struct PreparedCurve {
    COLORREF colour=0;
    std::vector<POINT> points;
};
void DrawCurve(Editor &editor, HDC dc,const PreparedCurve& curve) {
    if(curve.points.size()<2)return;
    const auto& points=curve.points;const auto colour=curve.colour;
    GdiFlush();
    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    ClipToPaper(editor,graphics);
    std::vector<Gdiplus::Point> line;line.reserve(points.size());
    for(const auto& point:points)line.emplace_back(point.x,point.y);
    Gdiplus::Pen pen(Gdiplus::Color(255,GetRValue(colour),GetGValue(colour),GetBValue(colour)),1.6f);
    graphics.DrawLines(&pen,line.data(),int(line.size()));
}

// The comparison curves are background: they are drawn before the main curve,
// carry no keys and take no part in any mouse hit test, so they can only ever
// be read. They keep their channel colour at a fraction of its opacity, so
// the grid already painted into the DC keeps showing through and the fully
// opaque main curve stays in front.  The translucency is real GDI+ alpha
// blending (SourceOver) over the inherited DC content, clipped to the plot
// rect so nothing leaks into the bars.
void DrawComparisonCurves(Editor &editor, HDC dc,const std::vector<PreparedCurve>& curves) {
    if (curves.empty()) return;
    GdiPlusToken();  // idempotent: make sure GDI+ is up before the first stroke
    GdiFlush();      // commit earlier GDI drawing (grid) so it shows through
    Gdiplus::Graphics graphics(dc);
    graphics.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    ClipToPaper(editor,graphics);
    std::vector<Gdiplus::Point> line;
    for (const auto& curve:curves) {
        const auto& points=curve.points;if(points.size()<2)continue;
        const COLORREF colour=curve.colour;
        Gdiplus::Pen pen(Gdiplus::Color(172,GetRValue(colour),GetGValue(colour),GetBValue(colour)),1.2f);
        line.clear();
        line.reserve(points.size());
        for (const POINT &point : points)
            line.push_back(Gdiplus::Point(static_cast<INT>(point.x), static_cast<INT>(point.y)));
        graphics.DrawLines(&pen, line.data(), static_cast<INT>(line.size()));
    }
}

void DrawGrid(Editor &editor, HDC dc) {
    const auto paper=CanvasPaper(editor);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, curve_editor_theme::muted);
    HPEN grid = CreatePen(PS_SOLID, 1, curve_editor_theme::grid);
    HPEN zero = CreatePen(PS_SOLID, 1, curve_editor_theme::zero);
    HGDIOBJ oldPen = SelectObject(dc, grid);

    // Grid lines are counted by integer index, never by `x += step`: far from the
    // origin a step below the value's precision leaves the sum unchanged, and the
    // loop - and with it the paint and MMS - never finished.
    constexpr long long kMaxGridLines = 64;
    double low = 0, high = 0;
    ValueRange(editor, low, high);
    if (high > low && std::isfinite(low) && std::isfinite(high)) {
        const int rows=std::clamp(editor.LogicalPixels(int(PlotHeight(editor)))/18,1,5);
        const double step = NiceStep(high - low, rows);
        const double firstIndex = std::ceil(low / step);
        const double lastIndex = std::floor(high / step);
        if (std::isfinite(firstIndex) && lastIndex - firstIndex < kMaxGridLines &&
            firstIndex + 1.0 != firstIndex)
        for (double index = firstIndex; index <= lastIndex; index += 1.0) {
            const double value = index * step;
            double y = 0;
            if (!ValueToY(editor, value, y)) continue;
            const int row = static_cast<int>(std::lround(y));
            SelectObject(dc,value==0?zero:grid);
            MoveToEx(dc, paper.left, row, nullptr);
            LineTo(dc, paper.right, row);
            const std::wstring label = FormatNumber(value);
            RECT text = {editor.Pixels(2),row-editor.Pixels(7),paper.left-editor.Pixels(7),row+editor.Pixels(8)};
            DrawTextW(dc, label.c_str(), -1, &text, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
    if (editor.timeEnd > editor.timeStart && std::isfinite(editor.timeStart) &&
        std::isfinite(editor.timeEnd)) {
        const double step = std::max(1.0, NiceStep(editor.timeEnd - editor.timeStart, 10));
        const double firstIndex = std::ceil(editor.timeStart / step);
        const double lastIndex = std::floor(editor.timeEnd / step);
        if (std::isfinite(firstIndex) && lastIndex - firstIndex < kMaxGridLines &&
            firstIndex + 1.0 != firstIndex)
        for (double index = firstIndex; index <= lastIndex; index += 1.0) {
            const double frame = index * step;
            double x = 0;
            if (!TimeToX(editor, frame, x)) continue;
            const int column = static_cast<int>(std::lround(x));
            SelectObject(dc,frame==0?zero:grid);
            MoveToEx(dc, column, paper.top, nullptr);
            LineTo(dc, column, paper.bottom);
            const std::wstring label = FormatInteger(static_cast<long long>(std::llround(frame)));
            RECT text = {column-editor.Pixels(20),paper.top-editor.Pixels(19),column+editor.Pixels(20),paper.top-editor.Pixels(2)};
            DrawTextW(dc, label.c_str(), -1, &text, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
    SelectObject(dc, oldPen);
    DeleteObject(grid);
    DeleteObject(zero);
}

struct PreparedKey {POINT centre{};bool selected=false,hover=false;};
void DrawKeys(Editor &editor, HDC dc,const std::vector<PreparedKey>& keys,COLORREF colour) {
    if(keys.empty())return;
    const float radius=float(editor.Pixels(kHandleSize))/2.0f;
    GdiFlush();Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    ClipToPaper(editor,graphics);
    Gdiplus::Pen outline(Gdiplus::Color(255,GetRValue(colour),GetGValue(colour),GetBValue(colour)),1.4f);
    Gdiplus::Pen selectedOutline(Gdiplus::Color(255,204,145,19),1.2f);
    Gdiplus::SolidBrush paper(Gdiplus::Color(255,GetRValue(curve_editor_theme::paper),GetGValue(curve_editor_theme::paper),GetBValue(curve_editor_theme::paper)));
    Gdiplus::SolidBrush selectedFill(Gdiplus::Color(255,255,210,69));
    Gdiplus::Pen hoverOutline(Gdiplus::Color(255,80,101,133),1.0f);
    for (const auto& key:keys) {
        const POINT centre = key.centre;
        if (centre.x < 0) continue;
        const bool selected = key.selected;
        const Gdiplus::RectF shape(float(centre.x)-radius,float(centre.y)-radius,radius*2,radius*2);
        graphics.FillEllipse(selected?&selectedFill:&paper,shape);
        graphics.DrawEllipse(selected?&selectedOutline:&outline,shape);
    }
    for(const auto& key:keys)if(key.hover&&!key.selected){
        const POINT centre = key.centre;
        if (centre.x >= 0) {
            graphics.DrawEllipse(&hoverOutline,float(centre.x)-radius-2,float(centre.y)-radius-2,radius*2+4,radius*2+4);
        }
    }
}

struct PreparedTangent {POINT key{},handle{};};
void DrawTangents(Editor &editor, HDC dc,const std::vector<PreparedTangent>& tangents) {
    if(tangents.empty())return;
    ScopedDcState clip(dc);
    const auto paper=CanvasPaper(editor);
    IntersectClipRect(dc,paper.left,paper.top,paper.right,paper.bottom);
    const HGDIOBJ oldPen = SelectObject(dc, GetStockObject(BLACK_PEN));
    for(const auto& tangent:tangents){
        MoveToEx(dc, tangent.key.x, tangent.key.y, nullptr);
        LineTo(dc, tangent.handle.x, tangent.handle.y);
    }
    const HPEN pen = CreatePen(PS_SOLID, editor.Pixels(interpolation_ui::kHandleWidth),
                               interpolation_ui::kHandleColor);
    if (pen) {
        SelectObject(dc, pen);
        const int radius = editor.Pixels(interpolation_ui::kHandleRadius);
        for (const auto& tangent : tangents)
            interpolation_ui::DrawHandleCross(dc, tangent.handle, radius);
    }
    SelectObject(dc, oldPen);
    if (pen) DeleteObject(pen);
}

void DrawPlayhead(Editor &editor, HDC dc,double frame) {
    if (!UsableFrameNumber(frame)) return;
    double x = 0;
    if (!TimeToX(editor, frame, x)) return;
    if (x < editor.plot.left || x > editor.plot.right) return;
    HPEN pen = CreatePen(PS_SOLID, 1, curve_editor_theme::accent);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    const auto paper=CanvasPaper(editor);
    MoveToEx(dc, static_cast<int>(std::lround(x)), paper.top, nullptr);
    LineTo(dc, static_cast<int>(std::lround(x)), paper.bottom);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    const std::wstring caption=FormatInteger(static_cast<long long>(std::llround(frame)));
    SIZE size{};GetTextExtentPoint32W(dc,caption.c_str(),int(caption.size()),&size);
    const int width=std::min(int(paper.right-paper.left),std::max(editor.Pixels(20),int(size.cx)+editor.Pixels(8)));
    const int left=std::clamp(int(std::lround(x))-width/2,int(paper.left),int(paper.right)-width);
    RECT flag={left,paper.top-editor.Pixels(20),left+width,paper.top-editor.Pixels(2)};
    HBRUSH fill=CreateSolidBrush(curve_editor_theme::accent);FillRect(dc,&flag,fill);DeleteObject(fill);
    const COLORREF previous=SetTextColor(dc,curve_editor_theme::accentText);SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,caption.c_str(),-1,&flag,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
    SetTextColor(dc,previous);
}

struct BarRange {
    double fullLow = 0, fullHigh = 1;
};

BarRange TimeBarRange(const Editor &editor) {
    BarRange range;
    if (editor.drag == Drag::TimeBarPan || editor.drag == Drag::TimeBarZoomLow ||
        editor.drag == Drag::TimeBarZoomHigh)
        return {editor.savedBarLow, editor.savedBarHigh};
    const auto& centered=editor.centeredTime;
    if(centered.Matches(editor.timeStart,editor.timeEnd))
        return {centered.low,centered.high};
    double low = editor.timeStart, high = editor.timeEnd;
    const TrackExtent extent = VisibleExtent(const_cast<Editor &>(editor));
    if (extent.valid) {
        low = std::min(low, extent.first);
        high = std::max(high, extent.last);
    }
    const double padding = std::max(1.0, (high - low) * 0.05);
    range.fullLow = std::max(0.0, low - padding);
    range.fullHigh = high + padding;
    return range;
}

BarRange ValueBarRange(const Editor &editor) {
    BarRange range;
    if (editor.drag == Drag::ValueBarPan || editor.drag == Drag::ValueBarZoomLow ||
        editor.drag == Drag::ValueBarZoomHigh)
        return {editor.savedBarLow, editor.savedBarHigh};
    double low = 0, high = 0;
    ValueRange(editor, low, high);
    const auto& centered=editor.centeredValue;
    if(centered.mode==editor.viewMode && centered.Matches(low,high))
        return {centered.low,centered.high};
    const TrackExtent extent = VisibleExtent(const_cast<Editor &>(editor));
    if (extent.valid) {
        low = std::min(low, editor.viewMode == 0 ? extent.low : extent.speedLow);
        high = std::max(high, editor.viewMode == 0 ? extent.high : extent.speedHigh);
    }
    const double padding = std::max(1.0e-4, (high - low) * 0.5);
    range.fullLow = low - padding;
    range.fullHigh = high + padding;
    return range;
}

void BarPixels(const Editor &editor, bool time, int &first, int &last) {
    const bool dragging = time
        ? editor.drag == Drag::TimeBarPan || editor.drag == Drag::TimeBarZoomLow || editor.drag == Drag::TimeBarZoomHigh
        : editor.drag == Drag::ValueBarPan || editor.drag == Drag::ValueBarZoomLow || editor.drag == Drag::ValueBarZoomHigh;
    if (dragging) {
        first = editor.savedBarFirst;
        last = editor.savedBarLast;
        return;
    }
    const RECT &bar = time ? editor.timeBar : editor.valueBar;
    first = (time ? bar.left : bar.top) + editor.Pixels(4);
    last = std::max(first + 1, static_cast<int>(time ? bar.right : bar.bottom) - editor.Pixels(4));
}

double MapToBar(double value, double low, double high, int first, int last) {
    if (!(high > low)) return first;
    const double t = (value - low) / (high - low);
    return first + t * (last - first);
}

double MapFromBar(double position, double low, double high, int first, int last) {
    if (last == first) return low;
    const double t = (position - first) / static_cast<double>(last - first);
    return low + t * (high - low);
}

// Screen rows of the value bar window: `top` carries the upper view value and
// `bottom` the lower one, so the mapping descends as the value rises.
void ValueBarEdges(const Editor &editor, int &top, int &bottom,const BarRange* prepared=nullptr) {
    RECT inner = editor.valueBar;
    InflateRect(&inner, -editor.Pixels(3), -editor.Pixels(2));
    const BarRange range = prepared?*prepared:ValueBarRange(editor);
    double low = 0, high = 0;
    ValueRange(editor, low, high);
    int first = 0, last = 0;
    BarPixels(editor, false, first, last);
    top = static_cast<int>(std::lround(MapToBar(high, range.fullLow, range.fullHigh, last, first)));
    bottom = static_cast<int>(std::lround(MapToBar(low, range.fullLow, range.fullHigh, last, first)));
}

// The range bars are overview rulers: ticks cover the complete data/view
// range, rather than repeating the zoomed plot scale. Choose 1/2/5 intervals
// from the pixel length and the widest label so resizing never crowds labels.
void DrawBarTicks(Editor& editor,HDC dc,bool time,const BarRange& range){
    const RECT& bar=time?editor.timeBar:editor.valueBar;
    const double span=range.fullHigh-range.fullLow;
    if(!(span>0)||!std::isfinite(span))return;
    int first=0,last=0;BarPixels(editor,time,first,last);
    const int length=last-first;
    if(length<=0)return;
    const int saved=SaveDC(dc);
    IntersectClipRect(dc,bar.left,bar.top,bar.right,bar.bottom);
    LOGFONTW font{};
    GetObjectW(editor.font,sizeof(font),&font);
    font.lfHeight=-editor.Pixels(10);
    font.lfEscapement=font.lfOrientation=0;
    HFONT horizontal=CreateFontIndirectW(&font);
    if(horizontal)SelectObject(dc,horizontal);
    SIZE labelSize{};
    for(double value:{range.fullLow,range.fullHigh}){
        const std::wstring label=time?FormatInteger(static_cast<long long>(std::lround(value))):FormatNumber(value);
        SIZE size{};GetTextExtentPoint32W(dc,label.c_str(),int(label.size()),&size);
        labelSize.cx=std::max(labelSize.cx,size.cx);
    }
    const int spacing=std::max(editor.Pixels(48),int(labelSize.cx)+editor.Pixels(16));
    const int count=std::clamp(length/std::max(1,spacing),1,32);
    const double major=time?std::max(1.0,NiceStep(span,count)):NiceStep(span,count);
    if(!(major>0)||!std::isfinite(major)){RestoreDC(dc,saved);if(horizontal)DeleteObject(horizontal);return;}
    double minor=major/5.0;
    if(time&&minor<1.0)minor=major;
    const double begin=std::ceil(range.fullLow/minor),end=std::floor(range.fullHigh/minor);
    HPEN pen=CreatePen(PS_SOLID,1,curve_editor_theme::border);
    SelectObject(dc,pen);SetTextColor(dc,curve_editor_theme::muted);SetBkMode(dc,TRANSPARENT);
    HFONT vertical=nullptr;
    if(!time){font.lfEscapement=font.lfOrientation=900;vertical=CreateFontIndirectW(&font);if(vertical)SelectObject(dc,vertical);SetTextAlign(dc,TA_LEFT|TA_BASELINE);}
    // Bound every floating-point loop, including tiny or extreme value spans.
    for(int tick=0;tick<192;++tick){
        const double index=begin+tick;
        if(index>end||(tick>0&&index==begin))break;
        const double value=index*minor;
        const bool primary=std::abs(value/major-std::round(value/major))<1.0e-6;
        const int position=int(std::lround(MapToBar(value,range.fullLow,range.fullHigh,time?first:last,time?last:first)));
        const int size=editor.Pixels(primary?4:2);
        if(time){
            const int y=bar.top+editor.Pixels(18);
            MoveToEx(dc,position,y,nullptr);LineTo(dc,position,y+size);
        }else{
            const int x=bar.left+editor.Pixels(21);
            MoveToEx(dc,x,position,nullptr);LineTo(dc,x+size,position);
        }
        if(!primary)continue;
        const std::wstring label=time?FormatInteger(static_cast<long long>(std::lround(value))):FormatNumber(value);
        SIZE sizeText{};GetTextExtentPoint32W(dc,label.c_str(),int(label.size()),&sizeText);
        if(time){
            RECT text={std::max(first,std::min(position-int(sizeText.cx)/2,last-int(sizeText.cx))),bar.top+editor.Pixels(22),last,bar.bottom};
            DrawTextW(dc,label.c_str(),int(label.size()),&text,DT_LEFT|DT_SINGLELINE|DT_NOPREFIX);
        }else{
            const int half=int(sizeText.cx)/2;
            if(position-half<first||position+half>last)continue;
            TextOutW(dc,bar.right-editor.Pixels(2),position+half,label.c_str(),int(label.size()));
        }
    }
    RestoreDC(dc,saved);
    if(vertical)DeleteObject(vertical);
    if(horizontal)DeleteObject(horizontal);
    DeleteObject(pen);
}
void DrawTimeBar(Editor &editor, HDC dc,const BarRange& range) {
    const RECT &bar = editor.timeBar;
    RECT inner = bar;
    inner.bottom=inner.top+editor.Pixels(16);
    HBRUSH back = CreateSolidBrush(curve_editor_theme::track);
    FillRect(dc, &inner, back);
    DeleteObject(back);
    FrameRect(dc, &inner, GetSysColorBrush(COLOR_3DSHADOW));

    int first = 0, last = 0;
    BarPixels(editor, true, first, last);
    const int left = static_cast<int>(std::lround(MapToBar(editor.timeStart, range.fullLow, range.fullHigh, first, last)));
    const int right = static_cast<int>(std::lround(MapToBar(editor.timeEnd, range.fullLow, range.fullHigh, first, last)));
    RECT window = {left, inner.top + 1, std::max(right, left + 2), inner.bottom - 1};
    HBRUSH fill = CreateSolidBrush(curve_editor_theme::selection);
    FillRect(dc, &window, fill);
    DeleteObject(fill);
    FrameRect(dc, &window, GetSysColorBrush(COLOR_3DSHADOW));
    const int grip = editor.Pixels(kGripSize);
    RECT lowGrip = {window.left - grip / 2, window.top, window.left + grip / 2 + 1, window.bottom + 1};
    RECT highGrip = {window.right - grip / 2, window.top, window.right + grip / 2 + 1, window.bottom + 1};
    HBRUSH gripBrush = CreateSolidBrush(curve_editor_theme::grip);
    FillRect(dc, &lowGrip, gripBrush);
    FillRect(dc, &highGrip, gripBrush);
    DeleteObject(gripBrush);
    DrawBarTicks(editor,dc,true,range);
}

void DrawValueBar(Editor &editor, HDC dc,const BarRange& range) {
    const RECT &bar = editor.valueBar;
    RECT inner = bar;
    inner.right=inner.left+editor.Pixels(16);
    HBRUSH back = CreateSolidBrush(curve_editor_theme::track);
    FillRect(dc, &inner, back);
    DeleteObject(back);
    FrameRect(dc, &inner, GetSysColorBrush(COLOR_3DSHADOW));

    int top = 0, bottom = 0;
    ValueBarEdges(editor, top, bottom,&range);
    RECT window = {inner.left + 1, top, inner.right - 1, std::max(bottom, top + 2)};
    HBRUSH fill = CreateSolidBrush(curve_editor_theme::selection);
    FillRect(dc, &window, fill);
    DeleteObject(fill);
    FrameRect(dc, &window, GetSysColorBrush(COLOR_3DSHADOW));
    const int grip = editor.Pixels(kGripSize);
    RECT lowGrip = {window.left, window.bottom - grip / 2, window.right + 1, window.bottom + grip / 2 + 1};
    RECT highGrip = {window.left, window.top - grip / 2, window.right + 1, window.top + grip / 2 + 1};
    HBRUSH gripBrush = CreateSolidBrush(curve_editor_theme::grip);
    FillRect(dc, &lowGrip, gripBrush);
    FillRect(dc, &highGrip, gripBrush);
    DeleteObject(gripBrush);
    DrawBarTicks(editor,dc,false,range);
}

struct PreparedCanvas {
    PreparedCurve active;
    std::vector<PreparedCurve> compared;
    std::vector<PreparedKey> keys;
    std::vector<PreparedTangent> tangents;
    BarRange timeRange,valueRange;
};
PreparedCanvas PrepareCanvas(Editor& editor){
    return WithSamplingSlice(editor,[&]{
    PreparedCanvas prepared;CanvasMetrics(editor);
    const auto& state=CurrentState(editor);
    for(const auto index:ComparedChannels(editor)){
        if(index>=state.channels.size())continue;
        PreparedCurve curve;curve.colour=ChannelColour(state.channels[index]);
        if(CurvePoints(editor,state.channels[index],curve.points))prepared.compared.push_back(std::move(curve));
    }
    if(ActiveChannelVisible(editor)&&state.active<state.channels.size()){
        const auto& active=state.channels[state.active];prepared.active.colour=ChannelColour(active);
        CurvePoints(editor,active,prepared.active.points);
        prepared.keys.reserve(active.track.keys.size());
        for(std::size_t index=0;index<active.track.keys.size();++index)
            prepared.keys.push_back({KeyPoint(editor,index),state.selection.count(index)!=0,
                editor.hoverKey>=0&&std::size_t(editor.hoverKey)==index});
        if(editor.viewMode==0)for(const auto index:state.selection){
            if(index>=prepared.keys.size()||prepared.keys[index].centre.x<0)continue;
            for(const bool outSide:{false,true}){POINT handle{};
                if(HandlePoint(editor,active.track,index,outSide,handle))
                    prepared.tangents.push_back({prepared.keys[index].centre,handle});}
        }
    }
    prepared.timeRange=TimeBarRange(editor);prepared.valueRange=ValueBarRange(editor);
    // User closure destruction and all its Session pins precede BeginPaint,
    // surface allocation, font selection, Graphics construction and BitBlt.
    return prepared;
    });
}

void PaintCanvas(Editor &editor, HDC dc,double playhead,const PreparedCanvas& prepared) {
    ScopedDcState dcState(dc);
    RECT client = {};
    GetClientRect(editor.canvas, &client);
    // The complete axis surround follows the ruler theme, including corners.
    HBRUSH background = CreateSolidBrush(curve_editor_theme::ruler);
    FillRect(dc, &client, background);
    DeleteObject(background);
    CanvasMetrics(editor);

    curve_editor_theme::Fill(dc,CanvasPaper(editor),curve_editor_theme::paper);
    ScopedSelectedObject selectedFont(dc,editor.font ? editor.font : GetStockObject(DEFAULT_GUI_FONT));
    DrawGrid(editor, dc);
    DrawComparisonCurves(editor, dc,prepared.compared);
    DrawTangents(editor, dc,prepared.tangents);
    DrawCurve(editor, dc,prepared.active);
    DrawPlayhead(editor, dc,playhead);
    DrawKeys(editor, dc,prepared.keys,prepared.active.colour);

    const Track *track = ActiveTrack(editor);
    std::wstring notice;
    if (track && !ActiveChannelVisible(editor)) notice = T(editor.session->language, StrHiddenCurve);
    else if (!track || track->keys.empty()) notice = T(editor.session->language, StrNoKeys);
    else if (editor.viewMode == 1 && track->discrete) notice = T(editor.session->language, StrDiscreteNoSpeed);
    if (!notice.empty()) {
        SetTextColor(dc, curve_editor_theme::muted);
        RECT text = editor.plot;
        text.left += editor.Pixels(6);
        text.top += editor.Pixels(6);
        DrawTextW(dc, notice.c_str(), -1, &text, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    if (editor.drag == Drag::Rubber) {
        ScopedDcState clip(dc);
        const auto paper=CanvasPaper(editor);
        IntersectClipRect(dc,paper.left,paper.top,paper.right,paper.bottom);
        HPEN pen = CreatePen(PS_DOT, 1, RGB(64, 64, 64));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, editor.rubber.left, editor.rubber.top, editor.rubber.right, editor.rubber.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }

    DrawTimeBar(editor, dc,prepared.timeRange);
    DrawValueBar(editor, dc,prepared.valueRange);

    RECT frame = client;
    FrameRect(dc, &frame, GetSysColorBrush(COLOR_3DSHADOW));
}

// ---------------------------------------------------------------------------
// MMD 0..127 panel.
// ---------------------------------------------------------------------------
// The gesture target is current only while its session, source, channel
// generation and endpoint frames all still match the live editor state.
bool MmdDragTargetMatches(Editor &editor,const MmdDragTarget &target) {
    if(!target.pending||editor.windowDestroyed)return false;
    if(!SameSessionOwner(target.session,editor.motionSession))return false;
    if(target.source!=editor.sourceIndex)return false;
    const SourceState &state=CurrentState(editor);
    if(target.generation!=state.channelGeneration || target.valuePanel!=state.valuePanel)return false;
    // The panel edits the active channel; a selection change inside the same
    // channel generation must retire the gesture instead of committing the
    // previously displayed channel.
    if(state.active!=target.channel)return false;
    if(target.channel>=state.channels.size())return false;
    const Channel &channel=state.channels[target.channel];
    if(channel.id!=target.channelId)return false;
    if(target.endKey==0||target.endKey>=channel.track.keys.size())return false;
    return channel.track.keys[target.endKey-1].frame==target.startFrame &&
        channel.track.keys[target.endKey].frame==target.endFrame;
}
bool MmdDragTargetCurrent(Editor &editor) {
    return editor.mmdDragHandle>=0&&MmdDragTargetMatches(editor,editor.mmdDragTarget);
}
// Identifies the gesture record itself, not just the state it describes, so a
// nested message that installed a new gesture is left untouched.
bool SameMmdDragTarget(const MmdDragTarget &left,const MmdDragTarget &right) {
    return left.pending==right.pending&&left.valuePanel==right.valuePanel&&left.source==right.source&&left.channel==right.channel&&
        left.channelId==right.channelId&&left.generation==right.generation&&
        left.endKey==right.endKey&&left.startFrame==right.startFrame&&left.endFrame==right.endFrame&&
        !left.session.owner_before(right.session)&&!right.session.owner_before(left.session);
}
// Writes into `target` the interval the panel currently displays, plus the
// identity that must still hold when a commit follows.  No user callable runs
// here and no editor state changes, so the mouse press and the coordinate
// Enter share this pure snapshot.
bool CaptureMmdDragTarget(Editor &editor,MmdDragTarget &target) {
    if(!editor.mmdEnabled||editor.mmdEndKey<=0)return false;
    const SourceState &state=CurrentState(editor);
    if(state.active>=state.channels.size())return false;
    const Channel &channel=state.channels[state.active];
    const std::size_t endKey=static_cast<std::size_t>(editor.mmdEndKey);
    if(endKey>=channel.track.keys.size())return false;
    MmdDragTarget captured;
    captured.session=editor.motionSession;
    captured.source=editor.sourceIndex;
    captured.valuePanel=state.valuePanel;
    captured.channel=state.active;
    captured.channelId=channel.id;
    captured.generation=state.channelGeneration;
    captured.endKey=endKey;
    captured.startFrame=channel.track.keys[endKey-1].frame;
    captured.endFrame=channel.track.keys[endKey].frame;
    captured.pending=true;
    target=std::move(captured);
    return true;
}
// Pins the displayed interval into the live gesture record.
bool SnapshotMmdDragTarget(Editor &editor) {
    MmdDragTarget target;
    if(!CaptureMmdDragTarget(editor,target))return false;
    editor.mmdDragTarget=std::move(target);
    return true;
}
void ClearMmdDragTarget(Editor &editor) {
    editor.mmdDragHandle=-1;
    editor.mmdDragTarget=MmdDragTarget{};
}
void ComputeMmdControls(Editor &editor) {
    // A live gesture owns the displayed interval and both handle pairs. A
    // playhead tick, source notification or host query must not rewrite the
    // preview or retarget the release under the pointer.
    if(MmdDragTargetCurrent(editor))return;
    TransportQueryResult<double> frame;
    bool followsFrame=false;
    {const auto* track=ActiveTrack(editor);followsFrame=editor.mmdFollowPlayhead&&track&&track->keys.size()>1&&editor.session->currentFrame;}
    if(followsFrame){
        frame=QueryCurrentFrame(editor,true);
        if(!frame.HasDisplayValue()){
            // Controls are editor-wide, while source/channel data can change.
            // A stale coordinate display must never authorize another source.
            editor.mmdEnabled=false;editor.mmdEndKey=-1;
            editor.mmdReason=T(editor.session->language,StrReadFailed);return;
        }
    }
    editor.mmdEnabled = false;
    editor.mmdReason.clear();
    editor.mmdEndKey = -1;
    SourceState &state = CurrentState(editor);
    if (state.channels.empty()) {
        editor.mmdReason = T(editor.session->language, StrNeedChannel);
        return;
    }
    const Track &track = state.channels[state.active].track;
    if (state.selection.empty() && !editor.mmdFollowPlayhead) {
        editor.mmdReason = T(editor.session->language, StrNoSelection);
        return;
    }
    std::size_t endKey = ActiveKeyIndex(editor);
    if(followsFrame&&track.keys.size()>1){
        if(UsableFrameNumber(frame.value)){
            auto at=std::lower_bound(track.keys.begin()+1,track.keys.end(),frame.value,[](const Key& key,double f){return key.frame<f;});
            endKey=at==track.keys.end()?track.keys.size()-1:std::size_t(at-track.keys.begin());
        }
    }
    if (endKey == 0 || endKey >= track.keys.size()) {
        editor.mmdReason = T(editor.session->language, StrMmdNoInterval);
        return;
    }
    const Key &start = track.keys[endKey - 1];
    const Key &end = track.keys[endKey];
    editor.mmdEndKey = static_cast<int>(endKey);
    if (track.discrete) {
        editor.mmdReason = T(editor.session->language, StrMmdDiscrete);
        return;
    }
    const Channel &channel = state.channels[state.active];
    if (state.valuePanel) {
        if (end.interpolation == Interpolation::Step) {
            editor.mmdReason = T(editor.session->language, StrMmdStep);
        } else if (value_panel::Read(track, endKey, editor.miniGeometry)) {
            editor.mmdControls = editor.miniGeometry.controls;
            editor.mmdEnabled = true;
        } else {
            editor.mmdReason = T(editor.session->language, StrMmdNoInterval);
        }
        return;
    }
    if (!channel.nativeControls.empty()) {
        std::array<double,4> native{};
        if (ReadChannelControls(channel, endKey, native)) {
            editor.mmdControls = native;
            editor.mmdEnabled = true;
            return;
        }
    }
    const auto showFallback = [&] {
        if (!ReadMmdFallback(channel, endKey, editor.mmdControls)) return false;
        editor.mmdEnabled = true;
        editor.mmdReason = editor.session->language == 2 ? L"原版速率 · 修改将替换此段数值贝塞尔"
            : editor.session->language == 1 ? L"MMD rate · Editing replaces this value segment"
            : L"MMD 補間率 · 編集するとこの値区間を置き換えます";
        return true;
    };
    if (end.interpolation == Interpolation::Step) {
        if (showFallback()) return;
        editor.mmdReason = T(editor.session->language, StrMmdStep);
        return;
    }
    if (end.value == start.value) {
        if (showFallback()) return;
        editor.mmdReason = T(editor.session->language, StrMmdEqual);
        return;
    }
    std::array<double, 4> controls = {{0, 0, 0, 0}};
    if (end.interpolation == Interpolation::Linear) {
        // The core stores a straight interval as Interpolation::Linear and the
        // stored slopes may still be zero, so the diagonal handles are derived
        // from the weights here.  Displaying the raw slopes would show an S
        // curve that the source does not actually have.
        const double x1 = std::floor(start.outWeight * 127.0 + 0.5);
        const double x2 = std::floor((1.0 - end.inWeight) * 127.0 + 0.5);
        if (x1 >= 1.0 && x2 <= 126.0 && x1 < x2) {
            controls = {{x1, x1, x2, x2}};
            editor.mmdControls = controls;
            editor.mmdEnabled = true;
            return;
        }
        editor.mmdReason = T(editor.session->language, StrMmdOvershoot);
        return;
    }
    if (!animation_curve::GetMmdControls(track, endKey, controls)) {
        if (showFallback()) return;
        editor.mmdReason = T(editor.session->language, StrMmdOvershoot);
        return;
    }
    editor.mmdControls = controls;
    editor.mmdEnabled = true;
}

POINT PanelPoint(Editor& editor, const RECT& square, double x, double y) {
    const auto& g = editor.miniGeometry;
    const bool value = CurrentState(editor).valuePanel;
    const double u = value ? (x-g.first)/(g.last-g.first) : x/127.0;
    const double v = value ? (y-g.low)/(g.high-g.low) : y/127.0;
    return {square.left + LONG(std::lround(u*(square.right-square.left))),
            square.bottom - LONG(std::lround(v*(square.bottom-square.top)))};
}

void PaintMmd(Editor &editor, HDC dc) {
    ScopedDcState dcState(dc);
    RECT client = {};
    GetClientRect(editor.mmd, &client);
    HBRUSH background = CreateSolidBrush(curve_editor_theme::shell);
    FillRect(dc, &client, background);
    DeleteObject(background);
    ScopedSelectedObject selectedFont(dc,editor.font ? editor.font : GetStockObject(DEFAULT_GUI_FONT));

    const int margin = editor.Pixels(6);
    RECT square = {margin, margin, client.right - margin, client.bottom - margin};
    const int side = std::min(square.right - square.left, square.bottom - square.top);
    square.right = square.left + side;
    square.bottom = square.top + side;

    HBRUSH paper = CreateSolidBrush(curve_editor_theme::paper);
    FillRect(dc, &square, paper);
    DeleteObject(paper);
    if (editor.mmdEnabled) {
        FrameRect(dc, &square, GetSysColorBrush(COLOR_3DSHADOW));
    } else {
        FrameRect(dc, &square, GetSysColorBrush(COLOR_GRAYTEXT));
    }
    IntersectClipRect(dc,square.left+1,square.top+1,square.right-1,square.bottom-1);
    const bool value = editor.mmdEnabled && CurrentState(editor).valuePanel;
    const auto& g = editor.miniGeometry;
    HPEN diagonal = CreatePen(PS_SOLID, 1, curve_editor_theme::grid);
    HGDIOBJ oldPen = SelectObject(dc, diagonal);
    // "far" is a legacy Windows macro, so the second point needs its own name.
    const POINT origin = value ? PanelPoint(editor,square,g.first,g.startValue) : POINT{square.left,square.bottom};
    const POINT opposite = value ? PanelPoint(editor,square,g.last,g.endValue) : POINT{square.right,square.top};
    MoveToEx(dc, origin.x, origin.y, nullptr);
    LineTo(dc, opposite.x, opposite.y);
    SelectObject(dc, oldPen);
    DeleteObject(diagonal);

    if (editor.mmdEnabled) {
        const std::array<double, 4> &c = editor.mmdControls;
        const POINT p0 = origin;
        const POINT p3 = opposite;
        const POINT p1 = PanelPoint(editor,square,c[0],c[1]);
        const POINT p2 = PanelPoint(editor,square,c[2],c[3]);
        const auto&state=CurrentState(editor);
        HPEN curve = CreatePen(PS_SOLID, 1, editor.mmdEnabled&&state.active<state.channels.size() ? ChannelColour(state.channels[state.active]) : RGB(140, 140, 140));
        oldPen = SelectObject(dc, curve);
        POINT points[4] = {p0, p1, p2, p3};
        PolyBezier(dc, points, 4);
        SelectObject(dc, oldPen);
        DeleteObject(curve);
        const int radius = editor.Pixels(interpolation_ui::kHandleRadius);
        const int width = editor.Pixels(interpolation_ui::kHandleWidth);
        const auto withPen = [&](int stroke, COLORREF color, const auto& draw) {
            HPEN pen = CreatePen(PS_SOLID, stroke, color);
            if (!pen) return;
            {
                ScopedSelectedObject selected(dc, pen);
                draw();
            }
            DeleteObject(pen);
        };
        withPen(width, curve_editor_theme::mmdLink, [&] { interpolation_ui::DrawControlLinks(dc, points); });
        const auto crosses = [&] {
            interpolation_ui::DrawHandleCross(dc, p1, radius);
            interpolation_ui::DrawHandleCross(dc, p2, radius);
        };
        // Separate each handle from its link and the curve even with identical palette inks.
        withPen(width + 2 * editor.Pixels(1), curve_editor_theme::paper, crosses);
        withPen(width, curve_editor_theme::mmdHandle, crosses);
    } else {
        SetTextColor(dc, curve_editor_theme::muted);
        RECT text = square;
        text.left += editor.Pixels(4);
        text.top += editor.Pixels(4);
        DrawTextW(dc, L"—", -1, &text, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    }
}

// ---------------------------------------------------------------------------
// Control synchronisation.
// ---------------------------------------------------------------------------
std::wstring SourceLabel(const Session &session, std::size_t index) {
    if (index < session.sources.size()) return session.sources[index].label;
    return std::wstring();
}

void UpdateWindowTitle(Editor &editor) {
    std::wstring title = T(editor.session->language, StrTitle);
    const std::wstring label = SourceLabel(*editor.session, editor.sourceIndex);
    if (!label.empty()) title += L" — " + label;
    if (editor.sourceIndex < editor.session->sources.size()) {
        const std::string &id = editor.session->sources[editor.sourceIndex].id;
        if (!id.empty()) title += L" [" + Widen(id) + L"]";
    }
    SetWindowTextW(editor.window, title.c_str());
}

void SyncMmdCoordinateFields(Editor &editor) {
    const int ids[]={kIdMmdX1,kIdMmdY1,kIdMmdX2,kIdMmdY2};
    for(int i=0;i<4;++i)
        SetControlText(editor.window,ids[i],editor.mmdEnabled?FormatNumber(editor.mmdControls[i]):L"");
}

void UpdateMmdPanel(Editor &editor) {
    const unsigned lang=editor.session->language;
    auto& state=CurrentState(editor);
    if (CurrentSource(editor).id=="bones.free") state.valuePanel=true;
    if (CurrentSource(editor).id=="bones") state.valuePanel=false;
    const bool value=state.valuePanel;
    SendDlgItemMessageW(editor.window,kIdMiniMode,CB_SETCURSEL,value?1:0,0);
    for(int row=0;row<2;++row){
        SetControlText(editor.window,1100+row*3,lang==2?(row?L"终点":L"起点"):lang==1?(row?L"End":L"Start"):(row?L"終点":L"始点"));
        SetControlText(editor.window,1101+row*3,value ? (lang==2?L"帧":L"F") : L"X");
        SetControlText(editor.window,1102+row*3,value ? (lang==2?L"值":lang==1?L"V":L"値") : L"Y");
    }
    if (editor.hoverHint==StrHintMmdHandles) ApplyHoverHintText(editor);
    ComputeMmdControls(editor);
    SyncMmdCoordinateFields(editor);
    std::wstring readout;
    if (editor.mmdEnabled) {
        if (const Track* track=ActiveTrack(editor);track && editor.mmdEndKey>0 &&
            std::size_t(editor.mmdEndKey)<track->keys.size())
            readout=std::wstring(editor.session->language==2?L"区间 ":editor.session->language==1?L"Range ":L"区間 ")+
                FormatInteger(track->keys[editor.mmdEndKey-1].frame)+L"–"+FormatInteger(track->keys[editor.mmdEndKey].frame)+
                (editor.session->language==2?L" 帧":L"");
        if (!editor.mmdReason.empty()) readout = editor.mmdReason;
    } else {
        readout = editor.mmdReason;
    }
    SetControlText(editor.window, kIdMmdReadout, readout);
    if (editor.mmd) InvalidateRect(editor.mmd, nullptr, FALSE);
}

void UpdateKeyFields(Editor &editor) {
    const auto current=QueryCurrentFrame(editor,true);
    if(current.Unavailable()&&!current.cached)return;
    SourceState &state = CurrentState(editor);
    Track *track = ActiveTrack(editor);
    const std::size_t index = ActiveKeyIndex(editor);
    const bool hasKey = track && index != static_cast<std::size_t>(-1) && index < track->keys.size();
    if(!hasKey&&current.status==TransportQueryStatus::Ready&&!UsableFrameNumber(current.value))return;
    long long frame = 0;
    double value = 0;
    if(current.HasDisplayValue()&&UsableFrameNumber(current.value))frame=static_cast<long long>(std::llround(current.value));
    if (hasKey) {
        frame = track->keys[index].frame;
        value = track->keys[index].value;
    } else if (track && !track->keys.empty()) {
        value = SampleTrack(editor, *track, static_cast<double>(frame)).value;
    }
    SetControlText(editor.window, kIdFrameEdit, FormatInteger(frame));
    SetControlText(editor.window, kIdValueEdit, FormatNumber(value));
    if (hasKey) {
        const Key &key = track->keys[index];
        SetControlText(editor.window, kIdInSlopeEdit, FormatNumber(key.inSlope));
        SetControlText(editor.window, kIdOutSlopeEdit, FormatNumber(key.outSlope));
        SetControlText(editor.window, kIdInWeightEdit, FormatNumber(key.inWeight));
        SetControlText(editor.window, kIdOutWeightEdit, FormatNumber(key.outWeight));
        if (HWND combo = GetDlgItem(editor.window, kIdInterpolationCombo)) {
            int row = static_cast<int>(key.interpolation);
            for (const auto selected : state.selection)
                if (selected < track->keys.size() && track->keys[selected].interpolation != key.interpolation) row = -1;
            SendMessageW(combo, CB_SETCURSEL, row, 0);
        }
        if (HWND combo = GetDlgItem(editor.window, kIdTangentCombo)) {
            const auto modeRow = [](Tangent mode) {
                return mode == Tangent::Automatic ? kTangentAutomatic : mode == Tangent::Aligned ? 1 : 0;
            };
            int row = modeRow(key.tangent);
            for (const auto selected : state.selection)
                if (selected < track->keys.size() && modeRow(track->keys[selected].tangent) != row) row = -1;
            SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(row), 0);
        }
    } else {
        for (int id : {kIdInterpolationCombo, kIdTangentCombo})
            SendMessageW(GetDlgItem(editor.window, id), CB_SETCURSEL, WPARAM(-1), 0);
    }
    (void)state;
}

void SyncSelectionToList(Editor &editor) {
    HWND list = GetDlgItem(editor.window, kIdChannelList);
    if (!list) return;
    SourceState &state = CurrentState(editor);
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        if(index<editor.channelItems.size()) TreeView_SetCheckState(list, editor.channelItems[index], state.channels[index].selected);
    }
    if(state.active<editor.channelItems.size()) TreeView_SelectItem(list,editor.channelItems[state.active]);
}

// The same, but without moving the caret: a click on one row may only change
// that row, so the rows the user did not touch keep their state and their
// caret stays where the pointer left it.
void SyncVisibilityToList(Editor &editor) {
    HWND list = GetDlgItem(editor.window, kIdChannelList);
    if (!list) return;
    SourceState &state = CurrentState(editor);
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        if(index<editor.channelItems.size()) TreeView_SetCheckState(list,editor.channelItems[index],state.channels[index].selected);
    }
    std::map<HTREEITEM,std::pair<unsigned,unsigned>> totals;
    for(std::size_t index=0;index<editor.channelItems.size();++index)
        for(HTREEITEM parent=TreeView_GetParent(list,editor.channelItems[index]);parent;parent=TreeView_GetParent(list,parent)){
            auto&count=totals[parent];++count.first;if(state.channels[index].selected)++count.second;
        }
    for(const auto&entry:editor.collectionItems){const auto count=totals[entry.first];TreeView_SetCheckState(list,entry.first,count.first&&count.first==count.second);}
}

// The row text.  A filled dot marks the active editable curve, because the
// ticks now mean "shown" and no longer move the active curve on their own.
std::wstring ChannelRowText(const Channel &channel, bool active) {
    std::wstring text = active ? L"\u25CF " : L"";
    text += channel.label.empty() ? Widen(channel.id) : channel.label;
    if (!channel.unit.empty()) text += L" (" + channel.unit + L")";
    return text;
}

void PopulateChannels(Editor &editor) {
    HWND list = GetDlgItem(editor.window, kIdChannelList);
    if (!list) return;
    SourceState &state = CurrentState(editor);
    const std::size_t active = state.channels.empty() ? 0 : std::min(state.active, state.channels.size() - 1);
    if(editor.rebuildingChannels)return;
    std::wstring shape=Widen(CurrentSource(editor).id);
    for(const auto& channel:state.channels){
        shape+=L"\n"+Widen(channel.id)+L"\t"+channel.label+L"\t"+channel.unit;
        for(const auto& group:channel.collections)shape+=L"\r"+Widen(group.id)+L"\t"+group.label;
    }
    if(shape==editor.channelTreeShape&&editor.channelItems.size()==state.channels.size()){
        editor.rebuildingChannels=true;
        for(std::size_t index=0;index<state.channels.size();++index){
            const std::wstring text=ChannelRowText(state.channels[index],index==active)+L"    ";
            TVITEMW item{};item.mask=TVIF_TEXT;item.hItem=editor.channelItems[index];item.pszText=const_cast<wchar_t*>(text.c_str());
            SendMessageW(list,TVM_SETITEMW,0,reinterpret_cast<LPARAM>(&item));
        }
        SyncVisibilityToList(editor);
        editor.rebuildingChannels=false;
        return;
    }
    editor.channelTreeShape=std::move(shape);
    editor.rebuildingChannels=true;
    if(editor.channelTreeSource==CurrentSource(editor).id)
        for(const auto&entry:editor.collectionItems)
            state.expandedCollections[entry.second]=(TreeView_GetItemState(list,entry.first,TVIS_EXPANDED)&TVIS_EXPANDED)!=0;
    editor.channelTreeSource=CurrentSource(editor).id;
    SendMessageW(list,WM_SETREDRAW,FALSE,0);
    TreeView_DeleteAllItems(list);
    editor.collectionItems.clear();editor.channelItems.assign(state.channels.size(),nullptr);
    std::map<std::string,HTREEITEM> groups;
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        HTREEITEM parent=TVI_ROOT;std::string path;
        for(const auto&collection:state.channels[index].collections){
            if(!path.empty())path+="/";path+=collection.id;
            const auto found=groups.find(path);
            if(found!=groups.end()){parent=found->second;continue;}
            TVINSERTSTRUCTW insert{};insert.hParent=parent;insert.hInsertAfter=TVI_LAST;
            insert.item.mask=TVIF_TEXT|TVIF_PARAM;
            const std::wstring label=collection.label+L"    ";
            insert.item.pszText=const_cast<wchar_t*>(label.c_str());insert.item.lParam=0;
            parent=reinterpret_cast<HTREEITEM>(SendMessageW(list,TVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&insert)));
            groups[path]=parent;editor.collectionItems[parent]=path;
        }
        const std::wstring text = ChannelRowText(state.channels[index], index == active)+L"    ";
        TVINSERTSTRUCTW insert{};insert.hParent=parent;insert.hInsertAfter=TVI_LAST;
        insert.item.mask=TVIF_TEXT|TVIF_PARAM;insert.item.pszText=const_cast<wchar_t*>(text.c_str());insert.item.lParam=index+1;
        editor.channelItems[index]=reinterpret_cast<HTREEITEM>(SendMessageW(list,TVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&insert)));
    }
    const std::string&initial=CurrentSource(editor).initialExpandedCollection;
    for(const auto&entry:groups){
        const auto remembered=state.expandedCollections.find(entry.first);
        const bool initialBranch=initial.empty()||initial==entry.first||
            initial.rfind(entry.first+"/",0)==0||entry.first.rfind(initial+"/",0)==0;
        if(remembered!=state.expandedCollections.end()?remembered->second:initialBranch)
            TreeView_Expand(list,entry.second,TVE_EXPAND);
    }
    SyncVisibilityToList(editor);
    if(active<editor.channelItems.size()){
        bool visible=true;
        for(HTREEITEM parent=TreeView_GetParent(list,editor.channelItems[active]);parent;parent=TreeView_GetParent(list,parent))
            visible=visible&&((TreeView_GetItemState(list,parent,TVIS_EXPANDED)&TVIS_EXPANDED)!=0);
        if(visible)TreeView_SelectItem(list,editor.channelItems[active]);
    }
    editor.rebuildingChannels=false;
    SendMessageW(list,WM_SETREDRAW,TRUE,0);InvalidateRect(list,nullptr,FALSE);
}

// Refreshes the source combo in place.  The language switch and a re-read both
// need the current labels without disturbing the view/tool/key combos.
void FillSourceCombo(Editor &editor) {
    HWND combo = GetDlgItem(editor.window, kIdSourceCombo);
    if (!combo) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (const Source &source : editor.session->sources) {
        const std::wstring text = source.label.empty() ? Widen(source.id) : source.label;
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(editor.sourceIndex), 0);
}

// The optional Source::localizedLabel owns the displayed source name; a source
// without it keeps the plain label, which is what the current MMV plugin does.
void RefreshSourceLabels(Editor &editor) {
    const unsigned language = editor.session->language;
    for (Source &source : editor.session->sources) {
        if (!source.localizedLabel) continue;
        std::wstring localized = InvokeProvider(editor,source.localizedLabel,language);
        if (!localized.empty()) source.label = std::move(localized);
    }
}

void UpdateBakeFields(Editor &editor) {
    Track *track = ActiveTrack(editor);
    if (!track || track->keys.empty()) return;
    SetControlText(editor.window, kIdBakeFirstEdit, FormatInteger(track->keys.front().frame));
    SetControlText(editor.window, kIdBakeLastEdit, FormatInteger(track->keys.back().frame));
}

void UpdateEnabledState(Editor &editor) {
    SourceState &state = CurrentState(editor);
    Source &source = CurrentSource(editor);
    const bool valid = state.valid;
    const bool historyReady=!source.externalHistory||(state.externalReady&&!state.externalReadPending);
    const bool writable = valid && source.apply != nullptr && historyReady;
    const bool hasChannel = !state.channels.empty();
    const bool hasSelection = !state.selection.empty();

    // Editing controls: disabled while the source is invalid or read-only so a
    // refused write can never be started, and the reason stays in the status.
    for (int id : {kIdFrameEdit, kIdValueEdit, kIdInterpolationCombo, kIdTangentCombo, kIdInSlopeEdit,
                   kIdOutSlopeEdit, kIdInWeightEdit, kIdOutWeightEdit, kIdApplyKey, kIdAddKey, kIdDeleteKey,
                   kIdUndo, kIdRedo, kIdBakeFirstEdit, kIdBakeLastEdit, kIdBakeStepEdit, kIdBakeRun}) {
        EnableWindow(GetDlgItem(editor.window, id), (writable && hasChannel) ? TRUE : FALSE);
    }
    if(source.externalHistory){
        EnableWindow(GetDlgItem(editor.window,kIdUndo),state.externalReady&&!state.externalReadPending&&state.externalState.canUndo);
        EnableWindow(GetDlgItem(editor.window,kIdRedo),state.externalReady&&!state.externalReadPending&&state.externalState.canRedo);
    }
    // Navigation and view selection only change what is on screen, so they stay
    // available for a source that can be read but not written.
    for (int id : {kIdFitAll, kIdFitRange, kIdViewCombo, kIdToolCombo, kIdChannelList, kIdChannelAll, kIdChannelInvert}) {
        EnableWindow(GetDlgItem(editor.window, id), hasChannel ? TRUE : FALSE);
    }
    EnableWindow(GetDlgItem(editor.window, kIdDeleteKey), writable && hasSelection && ActiveChannelVisible(editor));
    EnableWindow(GetDlgItem(editor.window, kIdApplyKey), writable && hasSelection && state.selection.size()==1);
    const Track* track = ActiveTrack(editor);
    const bool handles = writable && hasSelection && track && !track->discrete;
    const bool hasInterval = handles && std::any_of(state.selection.begin(), state.selection.end(),
        [track](std::size_t index) { return index > 0 && index < track->keys.size(); });
    EnableWindow(GetDlgItem(editor.window, kIdInterpolationCombo), hasInterval);
    EnableWindow(GetDlgItem(editor.window, kIdTangentCombo), handles && track->keys.size() > 1);
    EnableWindow(GetDlgItem(editor.window, kIdBakeRun), writable ? TRUE : FALSE);
    EnableWindow(GetDlgItem(editor.window, kIdReadMotion), (valid && historyReady && source.readMotion) ? TRUE : FALSE);
    EnableWindow(GetDlgItem(editor.window, kIdWriteMotion), (valid && source.writeMotion) ? TRUE : FALSE);
    if (editor.mmd) {
        EnableWindow(editor.mmd, editor.mmdEnabled && writable ? TRUE : FALSE);
        InvalidateRect(editor.mmd, nullptr, FALSE);
    }
    for(int id:{kIdMmdX1,kIdMmdY1,kIdMmdX2,kIdMmdY2})
        EnableWindow(GetDlgItem(editor.window,id),editor.mmdEnabled && writable);
    // Comparison depends on what is on screen, never on the ability to write,
    // so a read-only source that offers comparison keeps the controls usable.
    UpdateCompareUi(editor);
}

// ---------------------------------------------------------------------------
// Comparison display controls.
// ---------------------------------------------------------------------------
std::wstring CompareModeLabel(Editor &editor, int mode) {
    switch (mode) {
    case kCompareAllGroups: return T(editor.session->language, StrCompareAllGroups);
    case kCompareFree: return T(editor.session->language, StrCompareFree);
    default: return T(editor.session->language, StrCompareSameGroup);
    }
}

// The span the filter button would use right now: the smallest and largest
// frame of the selected keys while at least two of them are selected, and the
// two range fields otherwise.  The two returned bounds are always ordered.
bool CompareSpan(Editor &editor, double &first, double &last, int &source) {
    SourceState &state = CurrentState(editor);
    first = last = 0;
    source = kSpanNone;
    if (state.channels.empty()) return false;
    const std::size_t active = std::min(state.active, state.channels.size() - 1);
    const Track &track = state.channels[active].track;
    if (state.selection.size() >= 2 && !track.keys.empty()) {
        bool any = false;
        double low = 0, high = 0;
        for (const std::size_t index : state.selection) {
            if (index >= track.keys.size()) continue;
            const double frame = static_cast<double>(track.keys[index].frame);
            if (!any) {
                low = high = frame;
                any = true;
            } else {
                low = std::min(low, frame);
                high = std::max(high, frame);
            }
        }
        if (any) {
            first = low;
            last = high;
            source = kSpanKeys;
            return true;
        }
    }
    long long low = 0, high = 0;
    if (ParseIntegerText(ControlText(editor.window, kIdBakeFirstEdit), low) &&
        ParseIntegerText(ControlText(editor.window, kIdBakeLastEdit), high)) {
        if (low > high) std::swap(low, high);
        first = static_cast<double>(low);
        last = static_cast<double>(high);
        source = kSpanFields;
        return true;
    }
    return false;
}

// The three mode buttons act as one radio group, so the checked state is
// written for all of them at once; BM_SETCHECK alone would leave a stale check
// on the previous button.
void UpdateCompareUi(Editor &editor) {
    const bool supported = ComparisonSupported(editor);
    SourceState &state = CurrentState(editor);
    const BOOL usable = (supported && !state.channels.empty()) ? TRUE : FALSE;
    const struct {
        int id;
        int mode;
    } buttons[] = {
        {kIdCompareSameGroup, kCompareSameGroup},
        {kIdCompareAllGroups, kCompareAllGroups},
        {kIdCompareFree, kCompareFree},
    };
    for (const auto &button : buttons) {
        HWND control = GetDlgItem(editor.window, button.id);
        if (!control) continue;
        const bool pressed = usable && state.compareMode == button.mode;
        SendMessageW(control, BM_SETCHECK, pressed ? BST_CHECKED : BST_UNCHECKED, 0);
        EnableWindow(control, usable);
    }
    EnableWindow(GetDlgItem(editor.window, kIdCompareFilter), usable);
}

// Enters a source: the main curve named by the source, then the comparison
// mode the host remembers for it, then the controls that show both.
// Puts the main curve back on the channel Source::initialMainChannel names and
// makes sure that channel is shown again.  A source that names none, or names
// an unknown id, keeps the curve the user selected.  Returns true when the
// active channel moved.
bool ApplyInitialMainChannel(Editor &editor) {
    SourceState &state = CurrentState(editor);
    Source &source = CurrentSource(editor);
    if (source.initialMainChannel.empty() || state.channels.empty()) return false;
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        if (state.channels[index].id != source.initialMainChannel) continue;
        const bool moved = state.active != index;
        state.active = index;
        // Activation always shows the row: it may have been hidden by a click.
        state.channels[index].selected = true;
        return moved;
    }
    return false;
}

// Writes the result of an automatic mode into the display flags.  This is what
// keeps the list ticks and the canvas in step: an automatic mode is a way to
// compute a set of curves, and the set it computes becomes the visible set.  A
// tick therefore always means "this curve is on screen".  The main curve stays
// visible; a curve without keys has nothing to draw and stays unticked.
void MaterializeCompareMask(Editor &editor) {
    SourceState &state = CurrentState(editor);
    if (!ComparisonSupported(editor)) return;
    if (state.compareMode == kCompareOff || state.compareMode == kCompareFree) return;
    if (state.channels.empty()) return;
    const std::size_t main = std::min(state.active, state.channels.size() - 1);
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        if (index == main) {
            state.channels[index].selected = true;
            continue;
        }
        Channel &channel = state.channels[index];
        bool visible = curve_comparison::IsRegistered(channel.track);
        if (visible && state.compareMode == kCompareSameGroup) {
            visible = channel.group >= 0 && state.channels[main].group >= 0 &&
                      channel.group == state.channels[main].group;
        } else if (visible && state.compareMode == kCompareAllGroups) {
            visible = channel.group >= 0;
        }
        if (visible && !IsVarying(channel.track)) visible = false;
        channel.selected = visible;
    }
}

void LoadCompareMode(Editor &editor) {
    if (!ComparisonSupported(editor)) {
        CurrentState(editor).compareMode = kCompareOff;
        return;
    }
    // The window offers no "off" mode, so a host that has nothing stored, or
    // stored the internal off state, starts on the same-group display.
    int mode=-1;
    if(CurrentSource(editor).readComparisonMode){
        ExternalOperation callback(editor,&Editor::externalCallbackActive);
        mode=InvokeProvider(editor,CurrentSource(editor).readComparisonMode);
    }
    if (mode < kCompareSameGroup || mode >= kCompareModeCount) mode = kCompareSameGroup;
    CurrentState(editor).compareMode = mode;
}

// A morph source opens on the 0..1 weight window whatever its keys hold.
// Only the display bounds move: key values, channel limits, the speed window
// and an explicit Fit all keep their own values.
void ApplyMorphDefaultValueRange(Editor &editor) {
    if (CurrentSource(editor).id != "morph") return;
    editor.valueLow = 0;
    editor.valueHigh = 1;
}

void EnterSource(Editor &editor) {
    ApplyInitialMainChannel(editor);
    LoadCompareMode(editor);
    // Read the host selection for the resolved main channel before the first
    // visible paint. Local-history sources otherwise wait for a timer/input
    // and initially show a disabled MMD panel containing only its diagonal.
    PullKeySelection(editor, false);
    LayoutEditor(editor);
    RefreshEditorsUi(editor);
    ApplyMorphDefaultValueRange(editor);
}

// Stores a mode with the host and adopts it only when the host accepted it, so
// what the window shows and what the host remembers can never drift apart.  A
// refused write leaves the mode, the display flags and the active curve exactly
// as they were.
//
// An automatic mode (same group, four groups) is also the documented way back to
// the main expression: it restores that curve, shows it, and writes its result
// into the display flags.  The free display keeps the active curve and the
// display set the user has: it is the mode a manual show/hide and a double click
// enter, and neither of those may be undone by picking the segment.
bool SetCompareMode(Editor &editor, int mode, std::wstring &error,
                    const std::vector<unsigned char>* preparedMask=nullptr) {
    error.clear();
    if (mode < kCompareSameGroup || mode >= kCompareModeCount) return false;
    if (!ComparisonSupported(editor)) return false;
    if(preparedMask&&preparedMask->size()!=CurrentState(editor).channels.size())return false;
    if(mode!=CurrentState(editor).compareMode&&CurrentSource(editor).writeComparisonMode){
        try{
            ExternalOperation callback(editor,&Editor::externalCallbackActive);
            if(!InvokeProvider(editor,CurrentSource(editor).writeComparisonMode,mode,error))return false;
        }catch(const RetiredContinuation&){throw;}
        catch(...){error=T(editor.session->language,StrCompareModeFailed);return false;}
    }
    auto& state=CurrentState(editor);
    // Provider acceptance is final. Publish the mode and prepared display set
    // together, before an allocating or reentrant native UI update can fail.
    state.compareMode = mode;
    if(preparedMask)for(std::size_t c=0;c<preparedMask->size();++c)state.channels[c].selected=(*preparedMask)[c]!=0;
    if (mode == kCompareFree) {
        UpdateCompareUi(editor);
        InvalidateCanvas(editor);
        return true;
    }
    const bool moved = ApplyInitialMainChannel(editor);
    if (moved) state.selection.clear();
    RefreshEditorsUi(editor);
    if (moved) FitAll(editor);
    return true;
}

// A segment was pressed.  An automatic segment always re-applies, so pressing it
// again regenerates its set after manual show/hide work moved the display to the
// free segment.
void ChangeCompareMode(Editor &editor, int mode) {
    if (!ComparisonSupported(editor)) return;
    SourceState &state = CurrentState(editor);
    if (mode == state.compareMode && mode == kCompareFree) {
        UpdateCompareUi(editor);
        return;
    }
    std::wstring error;
    if (!SetCompareMode(editor, mode, error)) {
        std::wstring message = T(editor.session->language, StrCompareModeFailed);
        if (!error.empty()) message += error;
        SetStatus(editor, message, true);
        UpdateCompareUi(editor);
        return;
    }
    SetStatus(editor, std::wstring(T(editor.session->language, StrCompareModeHead)) + CompareModeLabel(editor, mode),
              false);
}

// A manual show/hide and a double click leave the automatic modes: the display
// moves to the free segment, which carries the set that is on screen right now.
// Nothing an automatic mode had hidden comes back, and the active curve is not
// touched.  A refused mode write keeps mode, flags and active curve as they were
// and reports the reason, so the manual change never half-applies.
bool EnterFreeForManualDisplay(Editor &editor) {
    SourceState &state = CurrentState(editor);
    if (!ComparisonSupported(editor)) return true;
    if (state.compareMode == kCompareOff || state.compareMode == kCompareFree) return true;
    std::wstring error;
    if (SetCompareMode(editor, kCompareFree, error)) return true;
    std::wstring message = T(editor.session->language, StrCompareModeFailed);
    if (!error.empty()) message += error;
    SetStatus(editor, message, true);
    UpdateCompareUi(editor);
    return false;
}

// One click, one run: the filter shows and ticks every curve that really
// changes inside the span, reports the span it used in the status line and
// hands the result to the free mode.  The active curve stays where it is, and
// only the view flag Channel::selected changes, so no curve data is written.
void RunCompareFilter(Editor &editor) {
    SourceState &state = CurrentState(editor);
    const unsigned language = editor.session->language;
    double first = 0, last = 0;
    int source = kSpanNone;
    if (!CompareSpan(editor, first, last, source)) {
        SetStatus(editor, T(language, StrCompareNoRange), true);
        return;
    }

    const std::size_t main = state.channels.empty() ? 0 : std::min(state.active, state.channels.size() - 1);
    std::vector<unsigned char> mask(state.channels.size());
    int kept = 0;
    for (std::size_t index = 0; index < state.channels.size(); ++index) {
        const Channel &channel = state.channels[index];
        double held = 0;
        const bool registered = curve_comparison::IsRegistered(channel.track);
        const bool constant = registered && IsConstantOverRange(channel.track, first, last, held);
        // The main curve keeps its tick whatever the span says; a curve without
        // keys has nothing to draw and is never ticked into the display, so a
        // tick keeps meaning "this curve is on screen".
        mask[index] = (index == main) || (registered && !constant);
        if (index != main && registered && !constant) ++kept;
    }
    const std::wstring head = T(language, StrCompareRangeHead) + FormatNumber(first) + L" – " +
                              FormatNumber(last) +
                              T(language, source == kSpanKeys ? StrCompareFromKeys : StrCompareFromFields);
    const std::wstring message = head + T(language, StrCompareKeptHead) + FormatInteger(kept) +
                                T(language, StrCompareKeptTail);
    const std::wstring acceptedMessage=message+T(language,StrCompareFilterFree);
    // The filter result is exactly what the free mode shows, so the display
    // follows it; a host that refuses to store that mode keeps the previous one
    // and the message says so instead of pretending the switch happened.
    std::wstring error;
    if (SetCompareMode(editor, kCompareFree, error, &mask)) {
        SyncSelectionToList(editor);
        SetStatus(editor, acceptedMessage, false);
    } else {
        SetStatus(editor, message+T(language, StrCompareModeFailed)+error, true);
    }
    UpdateCompareUi(editor);
    InvalidateCanvas(editor);
}

void RefreshEditorsUi(Editor &editor) {
    // An automatic mode owns the display flags.  Re-applying its mask here also
    // covers a re-read from the host, which hands back the host's own flags:
    // the list must never claim a curve the canvas does not draw.  In the free
    // segment the flags are the user's and this call does nothing.
    MaterializeCompareMask(editor);
    PopulateChannels(editor);
    UpdateKeyFields(editor);
    UpdateMmdPanel(editor);
    UpdateEnabledState(editor);
    UpdateCompareUi(editor);
    InvalidateCanvas(editor);
}

void ClampView(Editor &editor);

void InvalidateCanvas(Editor &editor) {
    // Every view change repaints through here, so the view bounds hold for
    // the wheel, the range bars and their keys alike.
    ClampView(editor);
    RefreshMouseReadout(editor);
    if (editor.canvas) InvalidateRect(editor.canvas, nullptr, FALSE);
}

// Repaint the ruler flag and the columns the playhead left and entered. The playhead is
// read from the session at paint time, so nothing here touches channel data.
void InvalidatePlayhead(Editor &editor) {
    if (!editor.canvas) return;
    CanvasMetrics(editor);
    bool any = false;
    RECT band = {};
    const double frames[2] = {editor.lastPlayheadFrame, editor.playheadFrame};
    for (const double frame : frames) {
        if (!std::isfinite(frame)) continue;
        double x = 0;
        if (!TimeToX(editor, frame, x)) continue;
        if (x < editor.plot.left || x > editor.plot.right) continue;
        const auto paper=CanvasPaper(editor);
        RECT piece = {static_cast<LONG>(std::lround(x)) - 2, paper.top,
                      static_cast<LONG>(std::lround(x)) + 3, paper.bottom};
        if (piece.left < paper.left) piece.left = paper.left;
        if (piece.right > paper.right) piece.right = paper.right;
        if (piece.right <= piece.left) continue;  // the column is off screen
        if (!any) {
            band = piece;
            any = true;
        } else {
            UnionRect(&band, &band, &piece);
        }
    }
    if (!any) return;
    const auto paper=CanvasPaper(editor);
    // Even the maximum ten-digit frame caption only needs a local strip.
    const auto radius=editor.Pixels(120);
    const RECT ruler{std::max(paper.left,band.left-radius),0,std::min(paper.right,band.right+radius),paper.top};
    InvalidateRect(editor.canvas, &ruler, FALSE);
    InvalidateRect(editor.canvas, &band, FALSE);
}

// The playhead timer exists only while the window is on screen and the session
// reports a current frame: a hidden editor costs nothing and never repaints.
void UpdatePlayheadTimer(Editor &editor) {
    if(!editor.nativeCreateReturned)return;
    const bool wanted = editor.window && (editor.session->currentFrame || editor.session->history.query) &&
                        IsWindowVisible(editor.window) != FALSE;
    if (wanted && !editor.playheadTimerRunning) {
        if (SetTimer(editor.window, kPlayheadTimer, kPlayheadIntervalMs, nullptr) != 0)
            editor.playheadTimerRunning = true;
    } else if (!wanted && editor.playheadTimerRunning) {
        KillTimer(editor.window, kPlayheadTimer);
        editor.playheadTimerRunning = false;
    }
}

void PublishKeySelection(Editor& editor,bool ownedOperation){
    if(editor.externalCallbackActive||(!ownedOperation&&editor.externalOperationActive))return;
    const auto* channel=ActiveChannel(editor);
    if(!channel||!CurrentSource(editor).writeKeySelection)return;
    // Both arguments belong to this call. Never pass a live Channel string or
    // selection container through a provider's nested message loop.
    const std::string channelId=channel->id;
    std::vector<int> frames;
    for(auto index:CurrentState(editor).selection)
        if(index<channel->track.keys.size())frames.push_back(channel->track.keys[index].frame);
    ExternalOperation callback(editor,&Editor::externalCallbackActive);
    InvokeProvider(editor,CurrentSource(editor).writeKeySelection,channelId,std::as_const(frames));
}
bool PullKeySelection(Editor& editor,bool publishUi,bool ownedOperation){
    if(editor.externalCallbackActive||(!ownedOperation&&editor.externalOperationActive))return false;
    if(editor.Navigating()||editor.drag!=Drag::None||editor.mmdDragHandle>=0)return false;
    EditorLease continuation(editor);
    const auto* channel=ActiveChannel(editor);
    if(!channel||!CurrentSource(editor).readKeySelection)return false;
    const std::string channelId=channel->id;
    const auto active=CurrentState(editor).active;
    const auto keyCount=channel->track.keys.size();
    std::vector<int> frames;
    try{
        {
            ExternalOperation callback(editor,&Editor::externalCallbackActive);
            frames=InvokeProvider(editor,CurrentSource(editor).readKeySelection,channelId);
        }
        // UI publication may sample an unselected curve. Leave the provider's
        // callback gate and release every read pin before reacquiring its lane.
        continuation.ReleaseStorage();continuation.RequireCurrent();
    }catch(...){
        continuation.ReleaseStorage();continuation.RequireCurrent();throw;
    }
    auto& state=CurrentState(editor);
    // No live Channel is used across the call. Authoring/source refresh is
    // gated while it runs; Open retires InvokeProvider's Session. Reacquire
    // and validate the lane before comparing returned frames, without copying
    // every dense VMD key on each unchanged playhead tick.
    if(state.active!=active||active>=state.channels.size()||state.channels[active].id!=channelId||
        state.channels[active].track.keys.size()!=keyCount)throw RetiredContinuation{};
    const auto& keys=state.channels[active].track.keys;
    // The usual timer tick observes the same selection. Compare its frame
    // addresses directly, without allocating another set of every baked key.
    if(frames.size()==state.selection.size()){
        auto frame=frames.begin();bool same=true;
        for(auto index:state.selection){
            if(index>=keys.size()||keys[index].frame!=*frame++){same=false;break;}
        }
        if(same)return false;
    }
    FrameSelectionCursor wanted(frames);
    std::set<std::size_t> selected;
    for(std::size_t index=0;index<keys.size();++index)
        if(wanted.Contains(keys[index].frame))selected.emplace_hint(selected.end(),index);
    if(selected==state.selection)return false;
    state.selection.swap(selected);
    if(publishUi){UpdateKeyFields(editor);UpdateMmdPanel(editor);UpdateEnabledState(editor);InvalidateCanvas(editor);}
    return true;
}
const wchar_t* TransportCaption(unsigned language,bool playing)noexcept{
    return language==0?(playing?L"停止":L"再生"):language==1?(playing?L"Stop":L"Play"):(playing?L"停止":L"播放");
}
const wchar_t* PlayCaption(Editor& editor){
    const auto query=QueryIsPlaying(editor,true);
    if(query.Unavailable()&&!query.cached)return nullptr;
    return TransportCaption(editor.session->language,query.HasDisplayValue()&&query.value);
}
void UpdatePlayCaption(Editor& editor){
    if(const auto* caption=PlayCaption(editor))SetControlText(editor.window,kIdPlay,caption);
}
void SeekTimeline(Editor& editor,int frame,bool pullSelection=true){
    frame=std::clamp(frame,0,int(kMaximumFrame));
    const auto playing=QueryIsPlaying(editor);
    if(playing.Unavailable())return;
    if(!playing.value){
        const auto current=QueryCurrentFrame(editor);
        if(current.Unavailable())return;
        if(current.status==TransportQueryStatus::Ready){
            if(!UsableFrameNumber(current.value)||current.value==frame)return;
        }
    }
    if(editor.session->seek)InvokeTransportWriter(editor,editor.session->seek,frame);
    OnPlayheadTimer(editor,pullSelection);
    editor.mmdFollowPlayhead=true;
    UpdateMmdPanel(editor);
}
void SeekAtPoint(Editor& editor,POINT point){
    double frame=0;
    if(XToTime(editor,std::clamp(point.x,editor.plot.left,editor.plot.right),frame))
        SeekTimeline(editor,int(std::clamp(std::round(frame),0.0,double(kMaximumFrame))));
}
void SeekAdjacentKey(Editor& editor,bool next){
    {const auto* track=ActiveTrack(editor);
        if(!track||track->keys.empty()||!editor.session->currentFrame||!editor.session->seek)return;}
    const auto query=QueryCurrentFrame(editor);
    if(query.status!=TransportQueryStatus::Ready||!UsableFrameNumber(query.value))return;
    const double frame=query.value;
    int target=0;bool found=false;
    {
        const Track* track=ActiveTrack(editor);
        if(!track||track->keys.empty())return;
        if(next){
            const auto it=std::upper_bound(track->keys.begin(),track->keys.end(),frame,
                [](double value,const Key& key){return value<key.frame;});
            if(it!=track->keys.end()){target=it->frame;found=true;}
        }else{
            const auto it=std::lower_bound(track->keys.begin(),track->keys.end(),frame,
                [](const Key& key,double value){return key.frame<value;});
            if(it!=track->keys.begin()){target=std::prev(it)->frame;found=true;}
        }
    }
    if(found)SeekTimeline(editor,target);
    OnPlayheadTimer(editor);
}
void OnPlayheadTimer(Editor &editor,bool pullSelection) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    // A hidden editor does no work at all: no frame query, no repaint.
    if (!editor.window || IsWindowVisible(editor.window) == FALSE) return;
    PollExternalHistory(editor);
    if (!editor.session->currentFrame) return;
    if(pullSelection)PullKeySelection(editor);
    UpdatePlayCaption(editor);
    const auto query=QueryCurrentFrame(editor);
    if(query.status!=TransportQueryStatus::Ready||!UsableFrameNumber(query.value))return;
    const double frame=query.value;
    ++editor.playheadTicks;
    if(GetFocus()!=GetDlgItem(editor.window,kIdTimelineFrame))
        SetControlText(editor.window,kIdTimelineFrame,FormatInteger(static_cast<long long>(std::llround(frame))));
    if (std::isfinite(editor.playheadFrame) && frame == editor.playheadFrame) return;
    editor.lastPlayheadFrame = editor.playheadFrame;
    editor.playheadFrame = frame;
    if(editor.mmdDragHandle<0){editor.mmdFollowPlayhead=true;UpdateMmdPanel(editor);}
    ++editor.playheadInvalidations;
    InvalidatePlayhead(editor);
}

// ---------------------------------------------------------------------------
// Editing commands.
// ---------------------------------------------------------------------------
void AddKey(Editor &editor) {
    if (!CheckSourceCurrent(editor)) return;
    Track *track = ActiveTrack(editor);
    if (!track) {
        SetStatus(editor, T(editor.session->language, StrNeedChannel), true);
        return;
    }
    long long frame = 0;
    double value = 0;
    if (!ParseIntegerText(ControlText(editor.window, kIdFrameEdit), frame) || frame < 0 || frame > kMaximumFrame) {
        SetStatus(editor, T(editor.session->language, StrInvalidFrame), true);
        return;
    }
    if (!ParseDoubleText(ControlText(editor.window, kIdValueEdit), value)) {
        SetStatus(editor, T(editor.session->language, StrInvalidNumber), true);
        return;
    }
    for (std::size_t existing = 0; existing < track->keys.size(); ++existing) {
        if (track->keys[existing].frame == static_cast<std::int32_t>(frame)) {
            // Adding over an existing frame never writes: it selects that key
            // and loads its values, which is what the user expects here.
            SourceState &state = CurrentState(editor);
            state.selection.clear();
            state.selection.insert(existing);
            UpdateKeyFields(editor);
            UpdateMmdPanel(editor);
            UpdateEnabledState(editor);
            InvalidateCanvas(editor);
            SetStatus(editor,
                      std::wstring(T(editor.session->language, StrFrameSelected)) + FormatInteger(frame), false);
            return;
        }
    }
    std::vector<Channel> next = CopyChannels(editor);
    Track &working = next[CurrentState(editor).active].track;
    Key key;
    key.frame = static_cast<std::int32_t>(frame);
    key.value = value;
    auto position = std::lower_bound(working.keys.begin(), working.keys.end(), key.frame,
                                     [](const Key &candidate, std::int32_t frame) { return candidate.frame < frame; });
    const std::size_t index = static_cast<std::size_t>(position - working.keys.begin());
    working.keys.insert(position, key);
    animation_curve::UpdateAutomatic(working);
    const std::wstring message = std::wstring(T(editor.session->language, StrAdded)) + FormatInteger(frame);
    if (CommitChannels(editor, std::move(next), message)) {
        SourceState &state = CurrentState(editor);
        state.selection.clear();
        state.selection.insert(index);
        UpdateKeyFields(editor);
        UpdateMmdPanel(editor);
        UpdateEnabledState(editor);
        InvalidateCanvas(editor);
    }
}

void DeleteSelectedKeys(Editor &editor) {
    if (!CheckSourceCurrent(editor)) return;
    PullKeySelection(editor);
    if (!ActiveChannelVisible(editor)) {
        SetStatus(editor,T(editor.session->language,StrHiddenCurve),true);
        return;
    }
    SourceState &state = CurrentState(editor);
    Track *track = ActiveTrack(editor);
    if (!track || state.selection.empty()) {
        SetStatus(editor, T(editor.session->language, StrNoSelection), true);
        return;
    }
    std::vector<Channel> next = CopyChannels(editor);
    Track &working = next[state.active].track;
    std::vector<Key> kept;
    kept.reserve(working.keys.size());
    for (std::size_t index = 0; index < working.keys.size(); ++index) {
        if (state.selection.count(index)) continue;
        kept.push_back(working.keys[index]);
    }
    const std::size_t removed = working.keys.size() - kept.size();
    working.keys = std::move(kept);
    // Removing a key changes the neighbourhood of the remaining automatic keys,
    // so their slopes are recomputed before the transaction is committed.
    animation_curve::UpdateAutomatic(working);
    const std::wstring message = std::wstring(T(editor.session->language, StrDeleted)) + FormatInteger(static_cast<long long>(removed));
    if (CommitChannels(editor, std::move(next), message)) {
        state.selection.clear();
        UpdateKeyFields(editor);
        UpdateMmdPanel(editor);
        UpdateEnabledState(editor);
    }
}

// Handle editing must not leave Linear/Step intervals ignoring the new slopes.
// Seed newly enabled Bezier intervals with their chord, preserving the other
// handle of a neighbouring key before changing the requested key's mode.
void EnableBezierHandles(Track& track, std::size_t key) {
    if (track.discrete || key >= track.keys.size()) return;
    for (const std::size_t end : {key, key + 1}) {
        if (end == 0 || end >= track.keys.size() || track.keys[end].interpolation == Interpolation::Bezier) continue;
        std::string error;
        for (const auto index : {end - 1, end}) {
            if (track.keys[index].tangent == Tangent::Automatic)
                animation_curve::SetTangent(track, index, Tangent::Free, error);
            track.keys[index].tangent = Tangent::Free;
        }
        const double slope = (track.keys[end].value - track.keys[end - 1].value) /
            (double(track.keys[end].frame) - track.keys[end - 1].frame);
        track.keys[end - 1].outSlope = track.keys[end].inSlope = slope;
        track.keys[end].interpolation = Interpolation::Bezier;
    }
}

void ApplyCurveChoice(Editor& editor, int id) {
    const int row = int(SendMessageW(GetDlgItem(editor.window, id), CB_GETCURSEL, 0, 0));
    if (!CheckSourceCurrent(editor)) return;
    PullKeySelection(editor);
    SourceState& state = CurrentState(editor);
    Track* track = ActiveTrack(editor);
    if (!track || track->discrete || state.selection.empty() ||
        !IsWindowEnabled(GetDlgItem(editor.window, id)) || row < 0) {
        UpdateKeyFields(editor);
        return;
    }
    auto next = CopyChannels(editor);
    Channel& channel = next[state.active];
    Track& working = channel.track;
    std::string error;
    if (id == kIdTangentCombo && row >= kTangentFlat && row <= kTangentEaseOut) {
        // Visit each interval once. Adjacent selected keys must not turn
        // each other's easing back into a straight line.
        animation_curve::UpdateAutomatic(working);
        for (std::size_t end = 1; end < working.keys.size(); ++end) {
            const bool startSelected = state.selection.count(end - 1) != 0;
            const bool endSelected = state.selection.count(end) != 0;
            if (!startSelected && !endSelected) continue;
            const bool easeIn = row == kTangentEaseIn && (endSelected || end == 1);
            const bool easeOut = row == kTangentEaseOut && (startSelected || end + 1 == working.keys.size());
            const animation_curve::preset::Shape shape{
                easeOut || (row == kTangentFlat && startSelected),
                easeIn || (row == kTangentFlat && endSelected)};
            if (channel.nativeControls.empty()) {
                shape.Apply(working, end);
            } else {
                // Even a constant Euler axis may own the rate for the whole
                // rotation. Its scalar slopes alone cannot express that rate.
                if (!SetChannelControls(channel, end, shape.Rate(), error)) {
                    SetStatus(editor, Widen(error), true);
                    UpdateKeyFields(editor);
                    return;
                }
                working.keys[end-1].tangent = working.keys[end].tangent = Tangent::Free;
            }
        }
    } else for (const auto key : state.selection) {
        if (key >= working.keys.size()) continue;
        if (id == kIdInterpolationCombo) {
            if (key > 0 && row <= int(Interpolation::Bezier))
                working.keys[key].interpolation = static_cast<Interpolation>(row);
            continue;
        }
        if (row > kTangentAutomatic) continue;
        EnableBezierHandles(working, key);
        const Tangent tangent = row == 0 ? Tangent::Free : row == 1 ? Tangent::Aligned : Tangent::Automatic;
        if (!animation_curve::SetTangent(working, key, tangent, error)) {
            SetStatus(editor, Widen(error), true);
            UpdateKeyFields(editor);
            return;
        }
    }
    animation_curve::UpdateAutomatic(working);
    // Re-selecting a mode (or reapplying an unchanged preset) must not create
    // an undo entry or discard redo. Compare every selected key's result, not
    // just the highlighted row, because a multi-selection can contain different modes.
    if (!SameTrack(*track, working) || channel.nativeControls != state.channels[state.active].nativeControls)
        CommitChannels(editor, std::move(next), T(editor.session->language, StrReady));
    // A refusal must restore the highlight too; presets never stay selected.
    UpdateKeyFields(editor);
    UpdateMmdPanel(editor);
    UpdateEnabledState(editor);
}

void ApplyKeyFields(Editor &editor) {
    if (!CheckSourceCurrent(editor)) return;
    if (PullKeySelection(editor)) {
        SetStatus(editor, T(editor.session->language, StrSelectionChanged), true);
        return;
    }
    SourceState &state = CurrentState(editor);
    Track *track = ActiveTrack(editor);
    if (!track) {
        SetStatus(editor, T(editor.session->language, StrNeedChannel), true);
        return;
    }
    if (state.selection.size() != 1) {
        SetStatus(editor, T(editor.session->language, StrSingleKeyForFrame), true);
        return;
    }
    const std::size_t index = *state.selection.begin();
    if (index >= track->keys.size()) return;
    long long frame = 0;
    double value = 0, inSlope = 0, outSlope = 0, inWeight = 0, outWeight = 0;
    if (!ParseIntegerText(ControlText(editor.window, kIdFrameEdit), frame) || frame < 0 || frame > kMaximumFrame) {
        SetStatus(editor, T(editor.session->language, StrInvalidFrame), true);
        return;
    }
    if (!ParseDoubleText(ControlText(editor.window, kIdValueEdit), value) ||
        !ParseDoubleText(ControlText(editor.window, kIdInSlopeEdit), inSlope) ||
        !ParseDoubleText(ControlText(editor.window, kIdOutSlopeEdit), outSlope) ||
        !ParseDoubleText(ControlText(editor.window, kIdInWeightEdit), inWeight) ||
        !ParseDoubleText(ControlText(editor.window, kIdOutWeightEdit), outWeight)) {
        SetStatus(editor, T(editor.session->language, StrInvalidNumber), true);
        return;
    }

    std::vector<Channel> next = CopyChannels(editor);
    Track &working = next[state.active].track;
    for (std::size_t other = 0; other < working.keys.size(); ++other) {
        if (other == index) continue;
        if (working.keys[other].frame == static_cast<std::int32_t>(frame)) {
            SetStatus(editor, std::wstring(T(editor.session->language, StrFrameExists)) + FormatInteger(frame), true);
            return;
        }
    }
    Key moved = working.keys[index];
    const bool inChanged = ControlText(editor.window, kIdInSlopeEdit) != FormatNumber(moved.inSlope);
    const bool outChanged = ControlText(editor.window, kIdOutSlopeEdit) != FormatNumber(moved.outSlope);
    moved.frame = static_cast<std::int32_t>(frame);
    // Display text uses six significant digits. Untouched fields must not
    // quantize the authored value/weights and create a phantom host edit.
    if(ControlText(editor.window,kIdValueEdit)!=FormatNumber(moved.value))moved.value=value;
    if (inChanged) moved.inSlope = inSlope;
    if (outChanged) moved.outSlope = outSlope;
    if(ControlText(editor.window,kIdInWeightEdit)!=FormatNumber(moved.inWeight))moved.inWeight=inWeight;
    if(ControlText(editor.window,kIdOutWeightEdit)!=FormatNumber(moved.outWeight))moved.outWeight=outWeight;
    if (inChanged || outChanged) {
        if (moved.tangent == Tangent::Aligned) {
            const double slope = inChanged && outChanged ? 0.5 * (inSlope + outSlope) : inChanged ? inSlope : outSlope;
            moved.inSlope = moved.outSlope = slope;
        } else moved.tangent = Tangent::Free;
    }

    // Rebuild the key vector so the frame order stays strictly increasing.
    std::vector<Key> rebuilt;
    rebuilt.reserve(working.keys.size());
    std::size_t insertion = 0;
    bool placed = false;
    for (std::size_t other = 0; other < working.keys.size(); ++other) {
        if (other == index) continue;
        if (!placed && working.keys[other].frame > moved.frame) {
            insertion = rebuilt.size();
            placed = true;
        }
        rebuilt.push_back(working.keys[other]);
    }
    if (!placed) insertion = rebuilt.size();
    rebuilt.insert(rebuilt.begin() + static_cast<std::ptrdiff_t>(insertion), moved);
    working.keys = std::move(rebuilt);

    if (inChanged || outChanged) {
        EnableBezierHandles(working, insertion);
        working.keys[insertion].inSlope = moved.inSlope;
        working.keys[insertion].outSlope = moved.outSlope;
        working.keys[insertion].tangent = moved.tangent;
    }
    animation_curve::UpdateAutomatic(working);
    if (CommitChannels(editor, std::move(next), T(editor.session->language, StrReady))) {
        state.selection.clear();
        state.selection.insert(insertion);
        UpdateKeyFields(editor);
        UpdateMmdPanel(editor);
        UpdateEnabledState(editor);
    }
}

void SelectAllChannels(Editor &editor) {
    if(!EnterFreeForManualDisplay(editor))return;
    auto& state = CurrentState(editor);
    for (Channel &channel : state.channels) channel.selected = curve_comparison::IsRegistered(channel.track);
    SyncVisibilityToList(editor);UpdateEnabledState(editor);InvalidateCanvas(editor);
    SetStatus(editor, T(editor.session->language, StrReady), false);
}

void InvertChannels(Editor &editor) {
    if(!EnterFreeForManualDisplay(editor))return;
    SourceState& state=CurrentState(editor);
    for(Channel& channel:state.channels){
        channel.selected=!channel.selected;
        if(ComparisonSupported(editor)&&!curve_comparison::IsRegistered(channel.track))channel.selected=false;
    }
    SyncVisibilityToList(editor);UpdateEnabledState(editor);InvalidateCanvas(editor);
    SetStatus(editor,T(editor.session->language,StrReady),false);
}

void RunBake(Editor &editor) {
    EditorLease continuation(editor);
    SourceState &state = CurrentState(editor);
    if (state.channels.empty()) {
        SetStatus(editor, T(editor.session->language, StrNeedChannel), true);
        return;
    }
    long long first = 0, last = 0, step = 0;
    if (!ParseIntegerText(ControlText(editor.window, kIdBakeFirstEdit), first) ||
        !ParseIntegerText(ControlText(editor.window, kIdBakeLastEdit), last) ||
        !ParseIntegerText(ControlText(editor.window, kIdBakeStepEdit), step)) {
        SetStatus(editor, T(editor.session->language, StrInvalidNumber), true);
        return;
    }
    bool any = false;
    for (const Channel &channel : state.channels) any = any || channel.selected;
    if (!any) {
        SetStatus(editor, T(editor.session->language, StrNoChannels), true);
        return;
    }
    std::vector<Channel> next;
    try{
    next=CopyChannels(editor);
    std::vector<std::pair<std::size_t,Track>> baked;
    std::wstring failure;
    const bool ready=WithSamplingSlice(editor,[&]{
    for (std::size_t index=0;index<next.size();++index) {
        const Channel& channel=next[index];
        if (!channel.selected) continue;
        Track output;
        std::string error;
        // The core refuses a partial range and reports it; the message is shown
        // verbatim instead of being replaced by a generic failure text.
        if (!animation_curve::Bake(channel.track, static_cast<std::int32_t>(first), static_cast<std::int32_t>(last),
                                   static_cast<std::int32_t>(step), output, error)) {
            failure=std::wstring(T(editor.session->language, StrBakeFailed))+Widen(error);
            return false;
        }
        if (channel.sample) {
            for (auto& key : output.keys) {
                key.value = SampleChannel(editor,channel,key.frame).value;
                if (!std::isfinite(key.value)) {
                    failure=T(editor.session->language, StrBakeFailed);return false;
                }
                key.inSlope = key.outSlope = 0;
            }
            for (std::size_t i = 1; i < output.keys.size(); ++i) {
                const auto& a = output.keys[i - 1]; const auto& b = output.keys[i];
                const double slope = (b.value - a.value) / (double(b.frame) - a.frame);
                output.keys[i - 1].outSlope = output.keys[i].inSlope = slope;
            }
        }
        baked.emplace_back(index,std::move(output));
    }
    return true;
    });
    if(!ready){
        ReleaseChannelPayload(editor,continuation,next);
        SetStatus(editor,failure,true);return;
    }
    for(auto& output:baked){
        auto& channel=next[output.first];
        {
            ExternalOperation operation(editor,&Editor::externalOperationActive);
            ExternalOperation callback(editor,&Editor::externalCallbackActive);
            channel.sample={};
        }
        continuation.RequireCurrent();
        channel.track = std::move(output.second);
        channel.nativeControls.clear(); channel.controlGeometry.clear();
        channel.preservedCameraIntervals.clear();
    }
    const std::wstring message = std::wstring(T(editor.session->language, StrBakeDone)) + FormatInteger(baked.size());
    if (CommitChannels(editor, std::move(next), message)) {
        continuation.RequireCurrent();
        UpdateBakeFields(editor);
        InvalidateCanvas(editor);
    }
    ReleaseChannelPayload(editor,continuation,next);
    continuation.ReleaseStorage();continuation.RequireCurrent();
    }catch(...){
        ReleaseChannelPayload(editor,continuation,next);
        continuation.ReleaseStorage();continuation.RequireCurrent();throw;
    }
}

void RunReadMotion(Editor &editor) {
    const bool external = CurrentSource(editor).externalHistory;
    if(external&&!CheckSourceCurrent(editor))return;
    decltype(Source::readMotion) callback;
    try{callback=CurrentSource(editor).readMotion;}
    catch(...){SetDlgItemTextW(editor.window,kIdStatus,T(editor.session->language,StrHistoryFailed));return;}
    if (!callback) return;
    const std::weak_ptr<void> lifetime = editor.motionSession;
    const auto language = editor.session->language;
    const auto window = editor.window;
    const bool previous = editor.externalOperationActive;
    editor.externalOperationActive = true;
    std::wstring error;bool accepted=false;
    try{accepted=callback(window,error);}catch(...){error=T(language,StrHistoryFailed);}
    // Do not even restore the old guard through a reference after a callback
    // destroyed the editor or Open replaced its session during a modal loop.
    if(!IsWindowSessionCurrent(window,lifetime))return;
    editor.externalOperationActive = previous;
    if (!accepted) {
        SetStatus(editor, std::wstring(T(editor.session->language, StrMotionFailed)) + error, true);
        return;
    }
    if(external){CurrentState(editor).valid=false;CurrentState(editor).externalReadPending=true;}
    ReadAndAdopt(editor, true);
    if(CurrentState(editor).valid)SetStatus(editor, T(editor.session->language, StrMotionReadDone), false);
}

void RunWriteMotion(Editor &editor) {
    if (!CheckSourceCurrent(editor)) return;
    // The callback may destroy the source vector and channels it was called
    // from. Keep both callable and export snapshot independent of that owner.
    decltype(Source::writeMotion) callback;
    std::vector<Channel> channels;
    try{callback=CurrentSource(editor).writeMotion;if(!callback)return;channels=CurrentState(editor).channels;}
    catch(...){SetDlgItemTextW(editor.window,kIdStatus,T(editor.session->language,StrHistoryFailed));return;}
    const std::weak_ptr<void> lifetime = editor.motionSession;
    const auto language = editor.session->language;
    const auto window = editor.window;
    const bool previous = editor.externalOperationActive;
    editor.externalOperationActive = true;
    std::wstring error;
    bool accepted = false;
    try{accepted=callback(window, channels, error);}catch(...){error=T(language,StrHistoryFailed);}
    if(!IsWindowSessionCurrent(window,lifetime))return;
    editor.externalOperationActive = previous;
    if (!accepted) {
        SetStatus(editor, std::wstring(T(editor.session->language, StrMotionFailed)) + error, true);
        return;
    }
    SetStatus(editor, T(editor.session->language, StrMotionWriteDone), false);
}

// ---------------------------------------------------------------------------
// Source switching and refresh.
// ---------------------------------------------------------------------------
void SwitchSource(Editor &editor, std::size_t index) {
    if (index >= editor.session->sources.size()) return;
    HWND tree=GetDlgItem(editor.window,kIdChannelList);
    for(const auto&entry:editor.collectionItems)
        CurrentState(editor).expandedCollections[entry.second]=(TreeView_GetItemState(tree,entry.first,TVIS_EXPANDED)&TVIS_EXPANDED)!=0;
    editor.sourceIndex = index;
    SourceState &state = CurrentState(editor);
    if(CurrentSource(editor).externalHistory){
        ReadAndAdopt(editor,false);EnterSource(editor);return;
    }
    if (!state.loaded) {
        ReadAndAdopt(editor, false);
        // Entering a source is where its initial main channel and its
        // remembered comparison mode apply; later reads keep both.
        EnterSource(editor);
    } else {
        // Re-reading keeps external writes visible; the local history is only
        // discarded when the source actually changed under us.
        bool changed = false;
        if (ReadCurrentSource(editor, &changed) && changed) {
            state.undo.clear();
            state.redo.clear();
            state.selection.clear();
        }
        LayoutEditor(editor);
        RefreshEditorsUi(editor);
        FitAll(editor);
        // A switch back to a loaded source skips EnterSource; the same morph
        // entry window applies after the automatic fit.
        ApplyMorphDefaultValueRange(editor);
        if (!state.valid) SetStatus(editor, state.reason, true);
    }
    UpdateWindowTitle(editor);
    UpdateBakeFields(editor);
}

// ---------------------------------------------------------------------------
// Canvas interaction.
// ---------------------------------------------------------------------------
// The view is bounded by the active track: MMD frames and values are modest,
// and an unbounded multiplicative zoom ran into magnitudes where drawing
// lost precision.  Time spans one frame up to three times the key span (at
// least 300 frames); values 1/1000 up to 50 times the data span, measured
// against at least one unit.  The view centre stays within one maximum span
// of the data, so panning cannot drift to extreme coordinates either.
namespace {
void BoundSpan(double &low, double &high, double minSpan, double maxSpan,
               double dataLow, double dataHigh) {
    if (!std::isfinite(low) || !std::isfinite(high) || !(high > low)) {
        low = dataLow;
        high = dataHigh;
    }
    double span = std::clamp(high - low, minSpan, maxSpan);
    double centre = 0.5 * (low + high);
    centre = std::clamp(centre, dataLow - maxSpan, dataHigh + maxSpan);
    low = centre - span * 0.5;
    high = centre + span * 0.5;
}
}  // namespace

void ClampTimeView(Editor &editor, const TrackExtent& extent) {
    const double first = extent.valid ? extent.first : 0.0;
    const double last = extent.valid ? extent.last : 100.0;
    const double maxSpan = std::max(300.0, 3.0 * (last - first));
    BoundSpan(editor.timeStart, editor.timeEnd, kMinimumTimeSpan, maxSpan, first, last);
    if (editor.timeStart < 0.0) {
        editor.timeEnd -= editor.timeStart;
        editor.timeStart = 0.0;
    }
}

void ClampValueView(Editor &editor, const TrackExtent& extent) {
    const auto bound = [](double &low, double &high, double dataLow, double dataHigh) {
        const double reference = std::max(1.0, dataHigh - dataLow);
        BoundSpan(low, high, std::max(kMinimumValueSpan, reference * 1.0e-3),
                  reference * 50.0, dataLow, dataHigh);
    };
    if (editor.viewMode == 0)
        bound(editor.valueLow, editor.valueHigh, extent.valid ? extent.low : -1.0,
              extent.valid ? extent.high : 1.0);
    else
        bound(editor.speedLow, editor.speedHigh, extent.valid ? extent.speedLow : -1.0,
              extent.valid ? extent.speedHigh : 1.0);
}

void ClampView(Editor &editor) {
    WithSamplingSlice(editor,[&]{
        const auto extent = VisibleExtent(editor);
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        editor.navigationExtent = extent;
#endif
        ClampTimeView(editor, extent);
        ClampValueView(editor, extent);
    });
}

void ZoomTime(Editor &editor, double anchorFrame, double factor) {
    editor.timeStart = anchorFrame + (editor.timeStart - anchorFrame) * factor;
    editor.timeEnd = anchorFrame + (editor.timeEnd - anchorFrame) * factor;
    ClampTimeView(editor, VisibleExtent(editor));
}

void ZoomValue(Editor &editor, double anchorValue, double factor) {
    if (editor.viewMode == 0) {
        editor.valueLow = anchorValue + (editor.valueLow - anchorValue) * factor;
        editor.valueHigh = anchorValue + (editor.valueHigh - anchorValue) * factor;
    } else {
        editor.speedLow = anchorValue + (editor.speedLow - anchorValue) * factor;
        editor.speedHigh = anchorValue + (editor.speedHigh - anchorValue) * factor;
    }
    ClampValueView(editor, VisibleExtent(editor));
}

void PanTime(Editor &editor, double deltaFrames) {
    deltaFrames = std::max(deltaFrames, -editor.timeStart);
    editor.timeStart += deltaFrames;
    editor.timeEnd += deltaFrames;
}

void PanValue(Editor &editor, double deltaValue) {
    if (editor.viewMode == 0) {
        editor.valueLow += deltaValue;
        editor.valueHigh += deltaValue;
    } else {
        editor.speedLow += deltaValue;
        editor.speedHigh += deltaValue;
    }
}

void CommitKeyDrag(Editor &editor) {
    SourceState &state = CurrentState(editor);
    if (!editor.dragMoved || editor.dragSelection.empty()) return;
    Track *track = ActiveTrack(editor);
    if (!track) return;
    std::vector<Channel> next = CopyChannels(editor);
    Track &working = next[state.active].track;

    const auto& group=next[state.active].keyFrameGroup;
    if(!group.empty()){
        const auto selection=editor.dragSelection;
        if(*selection.rbegin()>=editor.dragBase.size())return;
        const auto selectedBefore=state.selection;
        for(auto& channel:next){
            if(channel.keyFrameGroup!=group)continue;
            const auto& keys=channel.track.keys;
            if(keys.size()!=editor.dragBase.size()||!std::equal(keys.begin(),keys.end(),editor.dragBase.begin(),
                [](const Key& lhs,const Key& rhs){return lhs.frame==rhs.frame;})){
                SetStatus(editor,T(editor.session->language,StrDragConflict),true);
                return;
            }
            for(auto index:selection)
                channel.track.keys[index].frame+=static_cast<int>(editor.dragFrameDelta);
        }
        const auto message=std::wstring(T(editor.session->language,StrMoved))+
            FormatInteger(static_cast<long long>(selection.size()));
        if(CommitChannels(editor,std::move(next),message)){
            state.selection=selectedBefore;
            UpdateKeyFields(editor);
            UpdateMmdPanel(editor);
            UpdateEnabledState(editor);
        }
        return;
    }

    std::set<std::int32_t> targets;
    for (std::size_t index = 0; index < working.keys.size(); ++index) {
        if (editor.dragSelection.count(index)) {
            const long long frame = static_cast<long long>(working.keys[index].frame) + editor.dragFrameDelta;
            if (frame < 0 || frame > kMaximumFrame) {
                SetStatus(editor, T(editor.session->language, StrInvalidFrame), true);
                return;
            }
            if (!targets.insert(static_cast<std::int32_t>(frame)).second) {
                SetStatus(editor, T(editor.session->language, StrDragConflict), true);
                return;
            }
        }
    }
    for (std::size_t index = 0; index < working.keys.size(); ++index) {
        if (editor.dragSelection.count(index)) continue;
        if (targets.count(working.keys[index].frame)) {
            SetStatus(editor, T(editor.session->language, StrDragConflict), true);
            return;
        }
    }

    // Applying one uniform delta keeps the relative order of the moved keys,
    // but a key dragged past a neighbour has to change places with it, so the
    // rebuilt vector is sorted again and the selection follows its keys.
    struct Entry {
        Key key;
        std::size_t origin;
    };
    std::vector<Entry> entries;
    entries.reserve(working.keys.size());
    for (std::size_t index = 0; index < working.keys.size(); ++index) {
        Key key = working.keys[index];
        if (editor.dragSelection.count(index)) {
            key.frame = static_cast<std::int32_t>(key.frame + editor.dragFrameDelta);
            key.value += editor.dragValueDelta;
        }
        entries.push_back(Entry{key, index});
    }
    std::stable_sort(entries.begin(), entries.end(),
                     [](const Entry &left, const Entry &right) { return left.key.frame < right.key.frame; });
    std::vector<Key> movedKeys;
    movedKeys.reserve(entries.size());
    std::map<std::size_t, std::size_t> movedIndex;
    for (std::size_t index = 0; index < entries.size(); ++index) {
        movedKeys.push_back(entries[index].key);
        movedIndex[entries[index].origin] = index;
    }
    working.keys = std::move(movedKeys);
    std::set<std::size_t> keep;
    for (const std::size_t index : editor.dragSelection) {
        const auto found = movedIndex.find(index);
        if (found != movedIndex.end()) keep.insert(found->second);
    }
    const std::wstring message =
        std::wstring(T(editor.session->language, StrMoved)) + FormatInteger(static_cast<long long>(keep.size()));
    if (CommitChannels(editor, std::move(next), message)) {
        state.selection = keep;
        UpdateKeyFields(editor);
        UpdateMmdPanel(editor);
        UpdateEnabledState(editor);
    }
}

// One undoable shape edit of the active track (Alt-click on a key or handle),
// leaving `key` selected so its handles stay visible.
template <typename Edit>
void EditKeyShape(Editor &editor, std::size_t key, Edit edit) {
    SourceState &state = CurrentState(editor);
    if (state.channels.empty() || state.channels[state.active].track.discrete) return;
    std::vector<Channel> next = CopyChannels(editor);
    Track &working = next[state.active].track;
    if (key >= working.keys.size()) return;
    edit(working);
    if (CommitChannels(editor, std::move(next), T(editor.session->language, StrReady))) {
        state.selection.clear();
        state.selection.insert(key);
        UpdateKeyFields(editor);
        UpdateMmdPanel(editor);
        UpdateEnabledState(editor);
    }
    InvalidateCanvas(editor);
}

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
bool RouteCanvasGesture(Editor& editor, UINT msg, WPARAM wp, LPARAM lp) noexcept {
    if (!gestureHost.dispatch || gestureHost.owner != editor.owner || !editor.canvas) return false;
    if (msg == WM_POINTERDOWN || msg == WM_POINTERUPDATE || msg == WM_POINTERUP ||
        msg == WM_POINTERCAPTURECHANGED || msg == WM_NCDESTROY)
        return gestureHost.dispatch(editor.canvas, msg, wp, lp);
    if (!editor.Navigating()) return false;
    // SetControlText refreshes the frame field during playback. Its Win32
    // edit notifications are not user commands and must not cancel a pan.
    if (msg == WM_COMMAND && (HIWORD(wp) == EN_UPDATE || HIWORD(wp) == EN_CHANGE)) return false;
    if (msg == WM_KEYDOWN && wp != VK_ESCAPE) msg = WM_CANCELMODE;
    if (msg == kInterfaceScaleMessage || msg == WM_HSCROLL || msg == WM_VSCROLL)
        msg = WM_CANCELMODE;
    return gestureHost.dispatch(editor.canvas, msg, wp, lp);
}
#endif

void CancelDrag(Editor &editor) {
    EditorLease continuation(editor);
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (editor.Navigating()) RouteCanvasGesture(editor, WM_CANCELMODE, 0, 0);
#endif
    const bool samplingCallback=editor.samplingBorrow!=nullptr;
    if (editor.drag == Drag::Keys && editor.dragMoved&&!samplingCallback) InvalidateCanvas(editor);
    if (editor.drag == Drag::Handle) {
        // The handle drag previews in place; put the original keys back.
        // The saved keys already own the complete pre-gesture value. Restore
        // them without allocating, including while Open prepares a replacement.
        if(samplingCallback){
            // Keep the preview's key buffer stable until copying, invocation,
            // callable destruction and the last sampling pin have all ended.
            // Moving the saved plain keys into this record cannot allocate.
            auto& pending=editor.deferredHandleRestore;
            pending.keys.swap(editor.dragBase);
            pending.session=editor.motionSession;pending.source=editor.sourceIndex;
            pending.channel=ActiveChannel(editor);pending.generation=CurrentState(editor).channelGeneration;
            pending.pending=true;
        }else if (Track *track = ActiveTrack(editor)) track->keys.swap(editor.dragBase);
        if(!samplingCallback)InvalidateCanvas(editor);
    }
    editor.drag = Drag::None;
    editor.dragMoved = false;
    editor.dragValueLockedNotified = false;
    editor.dragSelection.clear();
    editor.dragFrameDelta = 0;
    editor.dragValueDelta = 0;
    ClearMmdDragTarget(editor);
    if (GetCapture() == editor.canvas) ReleaseCapture();
    continuation.RequireCurrent();
}

void CancelMmdDrag(Editor& editor) {
    if (editor.mmdDragHandle < 0) return;
    EditorLease lease(editor);
    editor.mmdControls = editor.mmdDragBase;
    ClearMmdDragTarget(editor);
    if (GetCapture() == editor.mmd) ReleaseCapture();
    lease.RequireCurrent();
    SyncMmdCoordinateFields(editor);
    lease.RequireCurrent();
    if (editor.mmd) InvalidateRect(editor.mmd, nullptr, FALSE);
}

void CancelCanvasDrag(Editor& editor) {
    if (editor.drag == Drag::None) return;
    CancelDrag(editor);
    if (!editor.samplingBorrow) InvalidateCanvas(editor);
}

void CancelLayoutDrags(Editor& editor) {
    CancelMmdDrag(editor);
    CancelCanvasDrag(editor);
}

void SelectKeyRange(Editor &editor, const RECT &box, bool additive) {
    SourceState &state = CurrentState(editor);
    Track *track = ActiveTrack(editor);
    if (!track) return;
    auto selected=WithSamplingSlice(editor,[&]{
    auto selected=additive?state.selection:std::set<std::size_t>{};
    for (std::size_t index = 0; index < track->keys.size(); ++index) {
        const POINT centre = KeyPoint(editor, index);
        if (centre.x < 0) continue;
        if (centre.x >= box.left && centre.x <= box.right && centre.y >= box.top && centre.y <= box.bottom)
            selected.insert(index);
    }
    return selected;
    });
    state.selection.swap(selected);
    if(!additive)state.keyAnchorFrame=-1;
    UpdateKeyFields(editor);
    UpdateMmdPanel(editor);
    UpdateEnabledState(editor);
    InvalidateCanvas(editor);
    SetStatus(editor, std::wstring(T(editor.session->language, StrSelectedKeys)) +
                          FormatInteger(static_cast<long long>(state.selection.size())),
              false);
}

int TimeBarZone(Editor &editor, POINT point) {
    // 0 = pan, 1 = low (left/top) grip, 2 = high (right/bottom) grip, -1 = miss.
    const RECT &bar = editor.timeBar;
    if (!PtInRect(&bar,point)) return -1;
    RECT inner = bar;
    InflateRect(&inner, -editor.Pixels(2), -editor.Pixels(3));
    const BarRange range = TimeBarRange(editor);
    int first = 0, last = 0;
    BarPixels(editor, true, first, last);
    const int left = static_cast<int>(std::lround(MapToBar(editor.timeStart, range.fullLow, range.fullHigh, first, last)));
    const int right = static_cast<int>(std::lround(MapToBar(editor.timeEnd, range.fullLow, range.fullHigh, first, last)));
    const int grip = std::max(editor.Pixels(kGripSize), editor.Pixels(4));
    if (std::abs(point.x - left) <= grip) return 1;
    if (std::abs(point.x - right) <= grip) return 2;
    if (point.x > left && point.x < right) return 0;
    return -1;
}

int ValueBarZone(Editor &editor, POINT point) {
    const RECT &bar = editor.valueBar;
    if (!PtInRect(&bar,point)) return -1;
    RECT inner = bar;
    InflateRect(&inner, -editor.Pixels(3), -editor.Pixels(2));
    int top = 0, bottom = 0;
    ValueBarEdges(editor, top, bottom);
    const int grip = std::max(editor.Pixels(kGripSize), editor.Pixels(4));
    // Zone 1 is the low-value (bottom) edge and zone 2 the high-value (top)
    // edge, matching the time bar where zone 1 is the left edge.
    if (std::abs(point.y - bottom) <= grip) return 1;
    if (std::abs(point.y - top) <= grip) return 2;
    if (point.y > top && point.y < bottom) return 0;
    return -1;
}

bool CenterBarAtPoint(Editor& editor,POINT point) {
    CanvasMetrics(editor);
    const bool time=PtInRect(&editor.timeBar,point)!=FALSE;
    if(!time && !PtInRect(&editor.valueBar,point))return false;
    SetFocus(editor.canvas);
    CancelDrag(editor);
    const BarRange range=time?TimeBarRange(editor):ValueBarRange(editor);
    int first=0,last=0;BarPixels(editor,time,first,last);
    double low=editor.timeStart,high=editor.timeEnd;
    if(!time)ValueRange(editor,low,high);
    const double span=high-low;
    if(!(span>0) || !std::isfinite(span) || !std::isfinite(range.fullHigh-range.fullLow))return true;
    const double center=MapFromBar(time?point.x:point.y,
        time?range.fullLow:range.fullHigh,time?range.fullHigh:range.fullLow,first,last);
    // Clamp the translation, never either edge independently: span is invariant.
    const double next=std::clamp(center-span*.5,range.fullLow,std::max(range.fullLow,range.fullHigh-span));
    if(time){editor.timeStart=next;editor.timeEnd=next+span;}
    else if(editor.viewMode==0){editor.valueLow=next;editor.valueHigh=next+span;}
    else {editor.speedLow=next;editor.speedHigh=next+span;}
    auto& centered=time?editor.centeredTime:editor.centeredValue;
    centered={true,editor.viewMode,range.fullLow,range.fullHigh,next,next+span};
    editor.barFocus=time?1:2;editor.barZone=0;
    UpdateMouseReadout(editor,point);
    InvalidateCanvas(editor);
    return true;
}

void CanvasMouseDown(Editor &editor, UINT flags, POINT point) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    EditorLease continuation(editor);
    SetFocus(editor.canvas);
    continuation.RequireCurrent();
    CanvasMetrics(editor);
    continuation.RequireCurrent();
    editor.hoverKey = -1;
    const bool space = (GetKeyState(VK_SPACE) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;

    ClearMmdDragTarget(editor);

    const auto paper=CanvasPaper(editor);
    if(editor.session->seek && point.x>=paper.left && point.x<paper.right &&
       point.y>=0 && point.y<paper.top){
        editor.drag=Drag::Seek;SetCapture(editor.canvas);continuation.RequireCurrent();
        SeekAtPoint(editor,point);return;
    }
    const int timeZone = TimeBarZone(editor, point);
    if (timeZone >= 0) {
        editor.barFocus = 1;
        editor.barZone = timeZone;
        editor.savedTimeStart = editor.timeStart;
        editor.savedTimeEnd = editor.timeEnd;
        editor.savedValueLow = editor.valueLow;
        editor.savedValueHigh = editor.valueHigh;
        const BarRange range = TimeBarRange(editor);
        editor.savedBarLow = range.fullLow;
        editor.savedBarHigh = range.fullHigh;
        BarPixels(editor, true, editor.savedBarFirst, editor.savedBarLast);
        editor.drag = timeZone == 0 ? Drag::TimeBarPan : timeZone == 1 ? Drag::TimeBarZoomLow : Drag::TimeBarZoomHigh;
        editor.dragOrigin = point;
        SetCapture(editor.canvas);
        return;
    }
    const int valueZone = ValueBarZone(editor, point);
    if (valueZone >= 0) {
        editor.barFocus = 2;
        editor.barZone = valueZone;
        editor.savedTimeStart = editor.timeStart;
        editor.savedTimeEnd = editor.timeEnd;
        ValueRange(editor, editor.savedValueLow, editor.savedValueHigh);
        const BarRange range = ValueBarRange(editor);
        editor.savedBarLow = range.fullLow;
        editor.savedBarHigh = range.fullHigh;
        BarPixels(editor, false, editor.savedBarFirst, editor.savedBarLast);
        editor.drag = valueZone == 0 ? Drag::ValueBarPan : valueZone == 1 ? Drag::ValueBarZoomLow : Drag::ValueBarZoomHigh;
        editor.dragOrigin = point;
        SetCapture(editor.canvas);
        return;
    }

    if (!PtInRect(&paper,point)) return;

    // Middle button and Space+left take the navigation branch even when the
    // pointer is over a key, so hovering a key never hijacks a pan.
    editor.barFocus = 0;
    if (editor.tool == 1 || space) {
        editor.savedTimeStart = editor.timeStart;
        editor.savedTimeEnd = editor.timeEnd;
        editor.savedValueLow = editor.valueLow;
        editor.savedValueHigh = editor.valueHigh;
        editor.drag = Drag::Pan;
        editor.dragOrigin = point;
        SetCapture(editor.canvas);
        return;
    }

    SourceState &state = CurrentState(editor);
    Track *track = ActiveTrack(editor);
    if (!track) return;
    const double hitRadius = editor.HandleHitRadius();

    if (!ActiveChannelVisible(editor)) {
        SetStatus(editor,T(editor.session->language,StrHiddenCurve),true);
        return;
    }
    // Dense curves often put a handle within a few pixels of a key. Pick the
    // closer marker, keeping Alt-click available for an overlapping handle.
    double nearest = hitRadius;
    bool handleOut = false;
    const int handleHit = HandleAtPoint(editor, point, nearest, handleOut);
    const int hit = alt && handleHit >= 0 ? -1 : KeyAtPoint(editor, point, nearest);
    if (handleHit >= 0 && hit < 0) {
        if (alt) {
            EditKeyShape(editor, static_cast<std::size_t>(handleHit), [&](Track &working) {
                animation_curve::StraightenSide(working, static_cast<std::size_t>(handleHit), handleOut);
            });
            return;
        }
        editor.drag = Drag::Handle;
        editor.dragBase = track->keys;
        editor.handleKey = static_cast<std::size_t>(handleHit);
        editor.handleOutSide = handleOut;
        editor.dragOrigin = point;
        editor.handleLastPoint = point;
        editor.dragMoved = false;
        SetCapture(editor.canvas);
        return;
    }

    // Alt-click on a key: a linear key gets two Bezier handles, a curved key
    // becomes linear.
    if (hit >= 0 && alt) {
        const std::size_t key = static_cast<std::size_t>(hit);
        const bool linear = animation_curve::KeyIsLinear(*track, key);
        EditKeyShape(editor, key, [&](Track &working) {
            if (linear) animation_curve::MakeKeyBezier(working, key);
            else animation_curve::MakeKeyLinear(working, key);
        });
        return;
    }
    const bool additive = (flags & (MK_CONTROL | MK_SHIFT)) != 0;
    if (hit >= 0) {
        const auto index=std::size_t(hit);
        const auto& id=state.channels[state.active].id;
        if(flags & MK_SHIFT){
            auto anchor=state.selection.empty()?index:*state.selection.rbegin();
            if(anchor>=track->keys.size())anchor=index;
            if(state.keyAnchorChannel==id && state.keyAnchorFrame>=0){
                const auto it=std::lower_bound(track->keys.begin(),track->keys.end(),state.keyAnchorFrame,
                    [](const Key& k,int frame){return k.frame<frame;});
                if(it!=track->keys.end() && it->frame==state.keyAnchorFrame)
                    anchor=std::size_t(it-track->keys.begin());
            }
            state.keyAnchorChannel=id;
            state.keyAnchorFrame=track->keys[anchor].frame;
            for(auto k=std::min(anchor,index);k<=std::max(anchor,index);++k)
                state.selection.insert(state.selection.end(),k);
        }else{
            state.keyAnchorChannel=id;
            state.keyAnchorFrame=track->keys[index].frame;
        }
        if (!state.selection.count(static_cast<std::size_t>(hit))) {
            if (!additive) state.selection.clear();
            state.selection.insert(static_cast<std::size_t>(hit));
        } else if (additive && !(flags & MK_SHIFT)) {
            state.selection.erase(static_cast<std::size_t>(hit));
            PublishKeySelection(editor);
            UpdateKeyFields(editor);
            UpdateMmdPanel(editor);
            UpdateEnabledState(editor);
            InvalidateCanvas(editor);
            return;
        }
        // Seeking can close the editor, replace its Session on this HWND, or
        // switch sources. Do not carry references into the old channel/state
        // through that callback, even when the native canvas survives it.
        const std::string channelId=ActiveChannel(editor)->id;
        const int keyFrame=track->keys[static_cast<std::size_t>(hit)].frame;
        // This press has a new local selection; mouse-up publishes it. The
        // synchronous seek refresh must not replace it with the host's old
        // selection before the key/handle gesture has even been established.
        SeekTimeline(editor,keyFrame,false);
        continuation.RequireCurrent();
        Channel* currentChannel=ActiveChannel(editor);
        if(!currentChannel||currentChannel->id!=channelId)return;
        auto& currentState=CurrentState(editor);
        auto& currentTrack=currentChannel->track;
        if(std::none_of(currentTrack.keys.begin(),currentTrack.keys.end(),
            [keyFrame](const Key& key){return key.frame==keyFrame;}))return;
        editor.drag = Drag::Keys;
        editor.dragBase = currentTrack.keys;
        editor.dragSelection = currentState.selection;
        // Keep the full selection until release so a drag still moves the group.
        editor.singleClickFrame = !additive && currentState.selection.size() > 1 ? keyFrame : -1;
        if(!currentChannel->keyFrameGroup.empty()){
            if(keyFrame==0)editor.dragSelection.clear();
            else if(!currentTrack.keys.empty()&&currentTrack.keys.front().frame==0)editor.dragSelection.erase(0);
        }
        editor.dragOrigin = point;
        editor.dragMoved = false;
        editor.dragValueLockedNotified = false;
        editor.dragFrameDelta = 0;
        editor.dragValueDelta = 0;
        SetCapture(editor.canvas);
        continuation.RequireCurrent();
        const auto selectedCount=CurrentState(editor).selection.size();
        UpdateKeyFields(editor);
        UpdateMmdPanel(editor);
        UpdateEnabledState(editor);
        InvalidateCanvas(editor);
        SetStatus(editor, std::wstring(T(editor.session->language, StrSelectedKeys)) +
                              FormatInteger(static_cast<long long>(selectedCount)),
                  false);
        return;
    }
    editor.drag = Drag::Rubber;
    editor.rubberAdd = additive;
    editor.rubber.left = editor.rubber.right = point.x;
    editor.rubber.top = editor.rubber.bottom = point.y;
    editor.dragOrigin = point;
    SetCapture(editor.canvas);
}

void CanvasMouseMove(Editor &editor, POINT point) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    if(editor.drag==Drag::Seek){SeekAtPoint(editor,point);return;}
    if (editor.drag == Drag::None) {
        const int hit = ActiveChannelVisible(editor) && OnCanvasPaper(editor,point)
            ? KeyAtPoint(editor, point, editor.HandleHitRadius()) : -1;
        if (hit != editor.hoverKey) {
            editor.hoverKey = hit;
            InvalidateCanvas(editor);
        }
        return;
    }
    if (editor.drag == Drag::Pan || editor.drag == Drag::MiddlePan) {
        double anchorFrame = 0, anchorValue = 0;
        XToTime(editor, editor.dragOrigin.x, anchorFrame);
        YToValue(editor, editor.dragOrigin.y, anchorValue);
        double frame = 0, value = 0;
        XToTime(editor, point.x, frame);
        YToValue(editor, point.y, value);
        PanTime(editor, anchorFrame - frame);
        PanValue(editor, value - anchorValue);
        InvalidateCanvas(editor);
        return;
    }
    if (editor.drag == Drag::TimeBarPan || editor.drag == Drag::TimeBarZoomLow || editor.drag == Drag::TimeBarZoomHigh) {
        const BarRange range = TimeBarRange(editor);
        int first = 0, last = 0;
        BarPixels(editor, true, first, last);
        const double moved = MapFromBar(point.x, range.fullLow, range.fullHigh, first, last);
        const double anchor = MapFromBar(editor.dragOrigin.x, range.fullLow, range.fullHigh, first, last);
        const double delta = moved - anchor;
        if (editor.drag == Drag::TimeBarPan) {
            const double bounded = std::clamp(delta, range.fullLow - editor.savedTimeStart,
                                              range.fullHigh - editor.savedTimeEnd);
            editor.timeStart = editor.savedTimeStart + bounded;
            editor.timeEnd = editor.savedTimeEnd + bounded;
        } else {
            const double fixed = editor.drag == Drag::TimeBarZoomLow ? editor.savedTimeEnd : editor.savedTimeStart;
            const double moving = editor.drag == Drag::TimeBarZoomLow
                ? std::clamp(editor.savedTimeStart + delta, range.fullLow, fixed - kMinimumTimeSpan)
                : std::clamp(editor.savedTimeEnd + delta, fixed + kMinimumTimeSpan, range.fullHigh);
            if (editor.drag == Drag::TimeBarZoomLow) {
                editor.timeEnd = fixed;
                editor.timeStart = moving;
            } else {
                editor.timeStart = fixed;
                editor.timeEnd = moving;
            }
            if (editor.timeEnd - editor.timeStart < kMinimumTimeSpan) {
                if (editor.drag == Drag::TimeBarZoomLow) editor.timeStart = editor.timeEnd - kMinimumTimeSpan;
                else editor.timeEnd = editor.timeStart + kMinimumTimeSpan;
            }
        }
        InvalidateCanvas(editor);
        return;
    }
    if (editor.drag == Drag::ValueBarPan || editor.drag == Drag::ValueBarZoomLow || editor.drag == Drag::ValueBarZoomHigh) {
        const BarRange range = ValueBarRange(editor);
        int first = 0, last = 0;
        BarPixels(editor, false, first, last);
        const double moved = MapFromBar(point.y, range.fullHigh, range.fullLow, first, last);
        const double anchor = MapFromBar(editor.dragOrigin.y, range.fullHigh, range.fullLow, first, last);
        const double delta = moved - anchor;
        const double savedLow = editor.savedValueLow;
        const double savedHigh = editor.savedValueHigh;
        if (editor.drag == Drag::ValueBarPan) {
            const double bounded = std::clamp(delta, range.fullLow - savedLow, range.fullHigh - savedHigh);
            if (editor.viewMode == 0) {
                editor.valueLow = savedLow + bounded;
                editor.valueHigh = savedHigh + bounded;
            } else {
                editor.speedLow = savedLow + bounded;
                editor.speedHigh = savedHigh + bounded;
            }
        } else {
            const double fixed = editor.drag == Drag::ValueBarZoomLow ? savedHigh : savedLow;
            const double moving = editor.drag == Drag::ValueBarZoomLow
                ? std::clamp(savedLow + delta, range.fullLow, fixed - kMinimumValueSpan)
                : std::clamp(savedHigh + delta, fixed + kMinimumValueSpan, range.fullHigh);
            if (editor.drag == Drag::ValueBarZoomLow) {
                if (editor.viewMode == 0) {
                    editor.valueHigh = fixed;
                    editor.valueLow = moving;
                } else {
                    editor.speedHigh = fixed;
                    editor.speedLow = moving;
                }
            } else {
                if (editor.viewMode == 0) {
                    editor.valueLow = fixed;
                    editor.valueHigh = moving;
                } else {
                    editor.speedLow = fixed;
                    editor.speedHigh = moving;
                }
            }
            double currentLow = 0, currentHigh = 0;
            ValueRange(editor, currentLow, currentHigh);
            if (currentHigh - currentLow < kMinimumValueSpan) {
                if (editor.viewMode == 0) {
                    if (editor.drag == Drag::ValueBarZoomLow) editor.valueLow = editor.valueHigh - kMinimumValueSpan;
                    else editor.valueHigh = editor.valueLow + kMinimumValueSpan;
                } else {
                    if (editor.drag == Drag::ValueBarZoomLow) editor.speedLow = editor.speedHigh - kMinimumValueSpan;
                    else editor.speedHigh = editor.speedLow + kMinimumValueSpan;
                }
            }
        }
        InvalidateCanvas(editor);
        return;
    }
    if (editor.drag == Drag::Keys) {
        const auto* channel=ActiveChannel(editor);
        const bool linkedNative=channel&&!channel->keyFrameGroup.empty();
        if(editor.dragSelection.empty()){
            if(linkedNative && !editor.dragValueLockedNotified &&
               (std::abs(point.x - editor.dragOrigin.x) >= 4 || std::abs(point.y - editor.dragOrigin.y) >= 4)){
                editor.dragValueLockedNotified = true;
                SetStatus(editor, T(editor.session->language, StrDragNativeFrameZeroLocked), true);
            }
            return;
        }
        double startFrame = 0, currentFrame = 0;
        if(!XToTime(editor, editor.dragOrigin.x, startFrame)||!XToTime(editor, point.x, currentFrame))return;
        long long deltaFrame = static_cast<long long>(std::llround(currentFrame - startFrame));
        double deltaValue = 0;
        if (editor.viewMode == 0 && !linkedNative) {
            double startValue = 0, currentValue = 0;
            YToValue(editor, editor.dragOrigin.y, startValue);
            YToValue(editor, point.y, currentValue);
            deltaValue = currentValue - startValue;
        } else if (editor.viewMode == 0 && linkedNative && !editor.dragValueLockedNotified &&
                   std::abs(point.y - editor.dragOrigin.y) >= 4) {
            editor.dragValueLockedNotified = true;
            SetStatus(editor, T(editor.session->language, StrDragNativeValueLocked), true);
        }
        long long minimumDelta = -static_cast<long long>(kMaximumFrame);
        long long maximumDelta = static_cast<long long>(kMaximumFrame);
        for (const std::size_t index : editor.dragSelection) {
            if (index >= editor.dragBase.size()) continue;
            const long long frame = editor.dragBase[index].frame;
            minimumDelta = std::max(minimumDelta, -frame);
            maximumDelta = std::min(maximumDelta, static_cast<long long>(kMaximumFrame) - frame);
            // Native interpolation handles belong to ordered key intervals.
            // A group moves until it meets the first unselected key.
            if(linkedNative){
                if(index>0&&!editor.dragSelection.count(index-1))
                    minimumDelta=std::max(minimumDelta,editor.dragBase[index-1].frame-frame+1);
                if(index+1<editor.dragBase.size()&&!editor.dragSelection.count(index+1))
                    maximumDelta=std::min(maximumDelta,editor.dragBase[index+1].frame-frame-1);
            }
        }
        deltaFrame = std::clamp(deltaFrame, minimumDelta, maximumDelta);
        if (deltaFrame != editor.dragFrameDelta || deltaValue != editor.dragValueDelta) {
            editor.dragFrameDelta = deltaFrame;
            editor.dragValueDelta = deltaValue;
            editor.dragMoved = deltaFrame != 0 || deltaValue != 0.0;
            InvalidateCanvas(editor);
        }
        return;
    }
    if (editor.drag == Drag::Rubber) {
        const auto paper=CanvasPaper(editor);
        point.x=std::clamp(point.x,paper.left,paper.right-1);
        point.y=std::clamp(point.y,paper.top,paper.bottom-1);
        editor.rubber.left = std::min(editor.dragOrigin.x, point.x);
        editor.rubber.right = std::max(editor.dragOrigin.x, point.x);
        editor.rubber.top = std::min(editor.dragOrigin.y, point.y);
        editor.rubber.bottom = std::max(editor.dragOrigin.y, point.y);
        InvalidateCanvas(editor);
        return;
    }
    if (editor.drag == Drag::Handle) {
        if (point.x == editor.handleLastPoint.x && point.y == editor.handleLastPoint.y) return;
        Track *track = ActiveTrack(editor);
        if (!track) return;
        if (point.x == editor.dragOrigin.x && point.y == editor.dragOrigin.y) {
            if (editor.dragMoved) {
                track->keys = editor.dragBase;
                editor.dragMoved = false;
                InvalidateCanvas(editor);
            }
            editor.handleLastPoint = point;
            return;
        }
        double frame = 0, value = 0;
        if (!XToTime(editor, point.x, frame) || !YToValue(editor, point.y, value)) return;
        // Preview from the original keys each move, so clamping never drifts.
        Track preview = *track;
        preview.keys = editor.dragBase;
        if (animation_curve::MoveHandle(preview, editor.handleKey, editor.handleOutSide, frame, value)) {
            track->keys = std::move(preview.keys);
            editor.dragMoved = true;
            editor.handleLastPoint = point;
            InvalidateCanvas(editor);
        }
        return;
    }
}

void CanvasMouseUp(Editor &editor, POINT point) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    EditorLease continuation(editor);
    const Drag drag = editor.drag;
    // Windows can deliver the final pointer position only with button-up.
    if (drag == Drag::Keys || drag == Drag::Handle || drag == Drag::Rubber)
        CanvasMouseMove(editor,point);
    continuation.RequireCurrent();
    // A native host rejects publications while a mouse gesture owns capture.
    // Finish ownership first, but keep its detached preview/base/deltas until
    // the single commit below. WM_CAPTURECHANGED must not cancel that preview.
    editor.drag=Drag::None;
    if(GetCapture()==editor.canvas)ReleaseCapture();
    continuation.RequireCurrent();
    if (drag == Drag::Seek) {
        SeekAtPoint(editor,point);
        continuation.RequireCurrent();
    } else if (drag == Drag::Rubber) {
        const bool trivial = std::abs(point.x - editor.dragOrigin.x) < 4 && std::abs(point.y - editor.dragOrigin.y) < 4;
        if (trivial) {
            if (!editor.rubberAdd) {
                CurrentState(editor).selection.clear();
                CurrentState(editor).keyAnchorFrame=-1;
                UpdateKeyFields(editor);
                UpdateMmdPanel(editor);
                UpdateEnabledState(editor);
                InvalidateCanvas(editor);
                SetStatus(editor, T(editor.session->language, StrCleared), false);
            }
        } else {
            SelectKeyRange(editor, editor.rubber, editor.rubberAdd);
        }
    } else if (drag == Drag::Keys) {
        if (editor.dragMoved) CommitKeyDrag(editor);
        else if (editor.singleClickFrame >= 0 && !editor.dragValueLockedNotified) {
            const Track* track = ActiveTrack(editor);
            if (track) {
                const auto key = std::lower_bound(track->keys.begin(), track->keys.end(), editor.singleClickFrame,
                    [](const Key& value, int frame) { return value.frame < frame; });
                if (key != track->keys.end() && key->frame == editor.singleClickFrame) {
                    CurrentState(editor).selection = {std::size_t(key - track->keys.begin())};
                    UpdateKeyFields(editor);
                    UpdateMmdPanel(editor);
                    UpdateEnabledState(editor);
                    SetStatus(editor, std::wstring(T(editor.session->language, StrSelectedKeys)) + L"1", false);
                }
            }
        }
    } else if (drag == Drag::Handle) {
        Track *track = ActiveTrack(editor);
        if (track && editor.dragMoved) {
            // Commit the previewed keys as one undo step: restore the original
            // first so the undo snapshot holds the pre-drag curve.
            std::vector<Key> moved = std::move(track->keys);
            track->keys = editor.dragBase;
            std::vector<Channel> next = CopyChannels(editor);
            next[CurrentState(editor).active].track.keys = std::move(moved);
            if (CommitChannels(editor, std::move(next), T(editor.session->language, StrReady))) {
                UpdateKeyFields(editor);
                UpdateMmdPanel(editor);
            }
        }
    }
    editor.drag = Drag::None;
    editor.dragMoved = false;
    editor.dragValueLockedNotified = false;
    editor.dragSelection.clear();
    editor.dragFrameDelta = 0;
    editor.dragValueDelta = 0;
    if (GetCapture() == editor.canvas) ReleaseCapture();
    continuation.RequireCurrent();
    if(drag==Drag::Keys||drag==Drag::Rubber)PublishKeySelection(editor);
    InvalidateCanvas(editor);
}

void CanvasWheel(Editor &editor, WPARAM wparam, POINT point) {
    const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
    if (delta == 0) return;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    const double steps = static_cast<double>(delta) / WHEEL_DELTA;
    double anchorFrame = 0, anchorValue = 0;
    XToTime(editor, point.x, anchorFrame);
    YToValue(editor, point.y, anchorValue);
    const double zoom = std::pow(0.85, steps);
    if (alt && control) {
        ZoomTime(editor, anchorFrame, zoom);
        ZoomValue(editor, anchorValue, zoom);
    } else if (alt) {
        ZoomTime(editor, anchorFrame, zoom);
    } else if (control) {
        ZoomValue(editor, anchorValue, zoom);
    } else if (shift) {
        PanTime(editor, -steps * (editor.timeEnd - editor.timeStart) * 0.1);
    } else {
        PanValue(editor, steps * (editor.viewMode == 0 ? editor.valueHigh - editor.valueLow
                                                       : editor.speedHigh - editor.speedLow) *
                              0.1);
    }
    InvalidateCanvas(editor);
}

// ---------------------------------------------------------------------------
// Range-bar keyboard control.  Clicking the centre or an end of either bar
// focuses that segment; the arrow keys then pan or drag that edge by one frame
// (time bar) or 2% of the current span (value bar), ten times further with
// Shift.  A span never shrinks below the minimum the mouse gestures use.
// ---------------------------------------------------------------------------
void BarArrowKey(Editor &editor, WPARAM key, bool shift) {
    if (editor.barFocus == 0) return;
    const double factor = shift ? 10.0 : 1.0;
    if (editor.barFocus == 1) {
        if (key != VK_LEFT && key != VK_RIGHT) return;
        const double direction = key == VK_LEFT ? -1.0 : 1.0;
        const double step = factor * direction;
        if (editor.barZone == 0) {
            PanTime(editor, step);
        } else if (editor.barZone == 1) {
            editor.timeStart = std::max(0.0, editor.timeStart + step);
            if (editor.timeEnd - editor.timeStart < kMinimumTimeSpan) editor.timeStart = editor.timeEnd - kMinimumTimeSpan;
        } else {
            editor.timeEnd += step;
            if (editor.timeEnd - editor.timeStart < kMinimumTimeSpan) editor.timeEnd = editor.timeStart + kMinimumTimeSpan;
        }
    } else {
        if (key != VK_UP && key != VK_DOWN) return;
        const double direction = key == VK_UP ? 1.0 : -1.0;
        double low = 0, high = 0;
        ValueRange(editor, low, high);
        const double step = factor * direction * (high - low) * 0.02;
        if (editor.barZone == 0) {
            PanValue(editor, step);
        } else if (editor.barZone == 1) {
            if (editor.viewMode == 0) {
                editor.valueLow += step;
                if (editor.valueHigh - editor.valueLow < kMinimumValueSpan)
                    editor.valueLow = editor.valueHigh - kMinimumValueSpan;
            } else {
                editor.speedLow += step;
                if (editor.speedHigh - editor.speedLow < kMinimumValueSpan)
                    editor.speedLow = editor.speedHigh - kMinimumValueSpan;
            }
        } else {
            if (editor.viewMode == 0) {
                editor.valueHigh += step;
                if (editor.valueHigh - editor.valueLow < kMinimumValueSpan)
                    editor.valueHigh = editor.valueLow + kMinimumValueSpan;
            } else {
                editor.speedHigh += step;
                if (editor.speedHigh - editor.speedLow < kMinimumValueSpan)
                    editor.speedHigh = editor.speedLow + kMinimumValueSpan;
            }
        }
    }
    InvalidateCanvas(editor);
}

// ---------------------------------------------------------------------------
// Tab navigation.  The host message loop never calls IsDialogMessage, so the
// controls are subclassed locally: a Tab press moves the focus itself instead
// of being forwarded to the control.  The order is the reading order of the
// window rather than the z-order the controls happen to have.
// ---------------------------------------------------------------------------
const int kTabOrder[] = {
    kIdSourceCombo, kIdReadMotion, kIdWriteMotion,
    kIdPreviousKey,kIdPreviousFrame,kIdNextFrame,kIdNextKey,kIdPlay,kIdTimelineFrame,kIdSeekFrame,
    kIdViewCombo, kIdToolCombo, kIdFitAll, kIdFitRange,
    kIdCompareSameGroup, kIdCompareFree, kIdCompareAllGroups, kIdCompareFilter,
    kIdChannelList, kIdChannelInvert, kIdChannelAll, kIdCanvas, kIdMiniMode, kIdMmdPanel,
    kIdMmdX1,kIdMmdY1,kIdMmdX2,kIdMmdY2,
    kIdFrameEdit, kIdValueEdit, kIdInterpolationCombo, kIdTangentCombo,
    1090,
    kIdInSlopeEdit, kIdOutSlopeEdit, kIdInWeightEdit, kIdOutWeightEdit,
    kIdApplyKey, kIdAddKey, kIdDeleteKey, kIdUndo, kIdRedo,
    kIdBakeFirstEdit, kIdBakeLastEdit, kIdBakeStepEdit, kIdBakeRun,
};

bool IsTabStop(HWND window, int id) {
    HWND control = GetDlgItem(window, id);
    if (!control) return false;
    if (IsWindowVisible(control) == FALSE) return false;
    if (IsWindowEnabled(control) == FALSE) return false;
    return (GetWindowLongPtrW(control, GWL_STYLE) & WS_TABSTOP) != 0;
}

void MoveFocusByTab(Editor &editor, HWND current, bool backwards) {
    if (!editor.window) return;
    const int count = static_cast<int>(sizeof(kTabOrder) / sizeof(kTabOrder[0]));
    int start = 0;
    for (int index = 0; index < count; ++index) {
        if (GetDlgItem(editor.window, kTabOrder[index]) == current) {
            start = index;
            break;
        }
    }
    const int direction = backwards ? -1 : 1;
    for (int step = 1; step <= count; ++step) {
        const int index = ((start + direction * step) % count + count) % count;
        if (!IsTabStop(editor.window, kTabOrder[index])) continue;
        HWND target = GetDlgItem(editor.window, kTabOrder[index]);
        EditorLease lease(editor);
        RevealLayoutControl(editor, target);
        lease.RequireSession();
        SetFocus(target);
        // Dialog behaviour: a text field is selected so typing replaces it.
        wchar_t className[32] = {};
        GetClassNameW(target, className, 32);
        if (wcscmp(className, L"Edit") == 0) SendMessageW(target, EM_SETSEL, 0, -1);
        return;
    }
}

Editor *EditorForChild(HWND hwnd) {
    HWND parent = GetParent(hwnd);
    return parent ? reinterpret_cast<Editor *>(GetWindowLongPtrW(parent, GWLP_USERDATA)) : nullptr;
}

void ApplyFromRegisterShortcut(Editor& editor,LPARAM keyData) {
    // MMS PumpEnterRegisterFrame uses Enter, excludes Alt+Enter and held-key
    // repeats. Keep this local to the curve editor's existing Apply operation.
    if((keyData&(LPARAM(1)<<30)) || (keyData&(LPARAM(1)<<29)) ||
       (GetKeyState(VK_MENU)&0x8000) || editor.drag!=Drag::None || editor.mmdDragHandle>=0)return;
    if(IsWindowEnabled(GetDlgItem(editor.window,kIdApplyKey)))
        SendMessageW(editor.window,WM_COMMAND,MAKEWPARAM(kIdApplyKey,BN_CLICKED),0);
}

void DeleteFromShortcut(Editor& editor,LPARAM keyData) {
    if((keyData&(LPARAM(1)<<30)) || (keyData&(LPARAM(1)<<29)) ||
       (GetKeyState(VK_MENU)&0x8000) || editor.drag!=Drag::None || editor.mmdDragHandle>=0)return;
    if(IsWindowEnabled(GetDlgItem(editor.window,kIdDeleteKey)))
        SendMessageW(editor.window,WM_COMMAND,MAKEWPARAM(kIdDeleteKey,BN_CLICKED),0);
}

// Keep the editor's authoring keys inside this window. Text fields retain
// native undo, deletion, insertion/paste and IME handling; no main-window
// shortcut is synthesized. Dispatch through the same enabled buttons as clicks.
bool EditingShortcut(Editor& editor, HWND target, UINT message, WPARAM key, LPARAM data) {
    if(message!=WM_KEYDOWN)return false;
    wchar_t name[32]{};GetClassNameW(target,name,32);
    if(_wcsicmp(name,L"EDIT")==0)return false;
    const bool control=(GetKeyState(VK_CONTROL)&0x8000)!=0;
    const bool shift=(GetKeyState(VK_SHIFT)&0x8000)!=0;
    int command=0;
    if(control&&!shift&&key=='A' && (target==editor.canvas || target==GetDlgItem(editor.window,kIdChannelList))){
        if((data&(LPARAM(1)<<30)) || (GetKeyState(VK_MENU)&0x8000) ||
           editor.drag!=Drag::None || editor.mmdDragHandle>=0)return true;
        if(target!=editor.canvas){
            SelectAllChannels(editor);
        }else if(!ActiveChannelVisible(editor)){
            SetStatus(editor,T(editor.session->language,StrHiddenCurve),true);
        }else if(auto* track=ActiveTrack(editor)){
            auto& state=CurrentState(editor);
            std::set<std::size_t> all;
            for(std::size_t k=0;k<track->keys.size();++k)all.insert(all.end(),k);
            state.selection.swap(all);
            state.keyAnchorFrame=-1;
            UpdateKeyFields(editor);
            UpdateMmdPanel(editor);
            UpdateEnabledState(editor);
            InvalidateCanvas(editor);
            SetStatus(editor,std::wstring(T(editor.session->language,StrSelectedKeys))+
                FormatInteger(static_cast<long long>(state.selection.size())),false);
            PublishKeySelection(editor);
        }
        return true;
    }
    if(control&&key=='Z')command=shift?kIdRedo:kIdUndo;
    else if(control&&key=='Y')command=kIdRedo;
    else if(!control&&!shift&&key==VK_INSERT)command=kIdAddKey;
    else if(key==VK_DELETE)command=kIdDeleteKey;
    if(!command)return false;
    if((data&(LPARAM(1)<<30)) || (data&(LPARAM(1)<<29)) ||
       (GetKeyState(VK_MENU)&0x8000) || editor.drag!=Drag::None || editor.mmdDragHandle>=0 ||
       !IsWindowEnabled(editor.window))return true;
    const HWND button=GetDlgItem(editor.window,command);
    if(button&&IsWindowEnabled(button))
        SendMessageW(editor.window,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),reinterpret_cast<LPARAM>(button));
    return true;
}

// Shared by every subclassed control: Tab keeps moving the focus, hovering
// explains the control in the hint line, and destruction drops the bookkeeping
// entry.  Returns true when the message is fully answered by `result`.
bool HandleChildMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam, LRESULT &result) {
    const int id=GetDlgCtrlID(hwnd);
    if(auto* editor=EditorForChild(hwnd)){
        if(!editor->nativeCreateReturned){
            // Suppress authoring/navigation, not the native control's own
            // focus, capture, cancellation, timer, visibility or cleanup chain.
            // Return before every custom edit/shortcut/hover handler as well.
            if((message>=WM_KEYFIRST&&message<=WM_KEYLAST)||
               (message>=WM_MOUSEFIRST&&message<=WM_MOUSELAST)||
               message==WM_MOUSEHOVER||message==WM_MOUSELEAVE||message==WM_CONTEXTMENU){
                result=0;return true;
            }
            return false;
        }
    }
    if(auto* editor=EditorForChild(hwnd)) {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        if (editor->Navigating() && (message == WM_KEYDOWN || message == WM_LBUTTONDOWN ||
            message == WM_MBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MOUSEWHEEL) &&
            RouteCanvasGesture(*editor, message, wparam, lparam)) { result=0; return true; }
#endif
        if(EditingShortcut(*editor,hwnd,message,wparam,lparam)){result=0;return true;}
    }
    const bool coordinate=id>=kIdMmdX1&&id<=kIdMmdY2;
    if(coordinate && message==WM_KEYDOWN && wparam==VK_RETURN){
        if(!(lparam&(LPARAM(1)<<30)) && !(lparam&(LPARAM(1)<<29)) && !(GetKeyState(VK_MENU)&0x8000))
            if(auto* editor=EditorForChild(hwnd))ApplyMmdCoordinateFields(*editor);
        result=0;return true;
    }
    if(coordinate && message==WM_CHAR && wparam==L'\r'){result=0;return true;}
    // The mode strips handle Enter themselves. Routing them through numeric
    // Apply would submit unrelated text fields instead of the focused choice.
    const bool parameter=id==kIdFrameEdit||id==kIdValueEdit||
        id==kIdInSlopeEdit||id==kIdOutSlopeEdit||id==kIdInWeightEdit||id==kIdOutWeightEdit;
    if(parameter && message==WM_KEYDOWN && wparam==VK_RETURN){
        if(auto* editor=EditorForChild(hwnd))ApplyFromRegisterShortcut(*editor,lparam);
        result=0;return true;
    }
    if(parameter && message==WM_CHAR && wparam==L'\r'){result=0;return true;}
    if(message==WM_KEYDOWN&&wparam==VK_RETURN&&GetDlgCtrlID(hwnd)==kIdTimelineFrame){
        SendMessageW(GetParent(hwnd),WM_COMMAND,MAKEWPARAM(kIdSeekFrame,BN_CLICKED),0);
        result=0;return true;
    }
    if (message == WM_KEYDOWN && wparam == VK_TAB) {
        if (Editor *editor = EditorForChild(hwnd)) {
            MoveFocusByTab(*editor, hwnd, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            result = 0;
            return true;
        }
    }
    if (message == WM_GETDLGCODE && lparam) {
        const auto *msg = reinterpret_cast<const MSG *>(lparam);
        if (msg->message == WM_KEYDOWN && msg->wParam == VK_TAB) {
            result = DLGC_WANTTAB;
            return true;
        }
    }
    if (message == WM_MOUSEMOVE) {
        Editor *editor = EditorForChild(hwnd);
        const int hint = editor ? HintForControl(GetDlgCtrlID(hwnd)) : -1;
        if (editor && hint >= 0) {
            TrackMouseLeave(hwnd);
            SetHoverHint(*editor, hint);
        }
    } else if (message == WM_MOUSELEAVE) {
        if (Editor *editor = EditorForChild(hwnd)) SetHoverHint(*editor, -1);
    }
    return false;
}

// The row under a client point, or -1 when the point is past the last row.
int TreeChannel(HWND tree, HTREEITEM item) {
    if(!item)return -1;
    TVITEMW value{};value.mask=TVIF_PARAM;value.hItem=item;
    if(!SendMessageW(tree,TVM_GETITEMW,0,reinterpret_cast<LPARAM>(&value))||value.lParam<=0)return -1;
    return static_cast<int>(value.lParam-1);
}
HTREEITEM ChannelTreeHit(HWND tree,POINT point,UINT&flags){
    TVHITTESTINFO hit{};hit.pt=point;
    TreeView_HitTest(tree,&hit);flags=hit.flags;return hit.hItem;
}
void ToggleCollection(Editor&editor,HTREEITEM item){
    const auto found=editor.collectionItems.find(item);
    if(found==editor.collectionItems.end())return;
    const std::string path=found->second;
    if(!EnterFreeForManualDisplay(editor))return;
    item=nullptr;
    for(const auto&entry:editor.collectionItems)if(entry.second==path){item=entry.first;break;}
    if(!item)return;
    HWND tree=GetDlgItem(editor.window,kIdChannelList);
    const bool show=!TreeView_GetCheckState(tree,item);
    SourceState&state=CurrentState(editor);
    for(std::size_t index=0;index<editor.channelItems.size();++index){
        HTREEITEM parent=editor.channelItems[index];
        while(parent&&parent!=item)parent=TreeView_GetParent(tree,parent);
        if(parent)state.channels[index].selected=show;
    }
    SyncVisibilityToList(editor);UpdateEnabledState(editor);InvalidateCanvas(editor);
}

// One click shows or hides exactly one curve.  The active editing curve, the key
// selection and every other row stay as they were.  In an automatic mode the
// click first moves the display to the free segment, which carries the set that
// is already on screen, so the click only ever changes the curve it names.
void ToggleChannelVisible(Editor &editor, int item) {
    SourceState &state = CurrentState(editor);
    if (item < 0 || static_cast<std::size_t>(item) >= state.channels.size()) return;
    const auto index = static_cast<std::size_t>(item);
    // A curve without keys has nothing to draw, so showing it would promise a
    // picture that never appears.  Only a source with the comparison display is
    // held to this: for a plain source the tick is the bake scope.
    if (ComparisonSupported(editor) && state.compareMode != kCompareOff &&
        !curve_comparison::IsRegistered(state.channels[index].track) && !state.channels[index].selected) {
        SetStatus(editor, T(editor.session->language, StrCompareEmptyCurve), true);
        return;
    }
    if (!EnterFreeForManualDisplay(editor)) return;
    SourceState &currentState = CurrentState(editor);
    if (index >= currentState.channels.size()) return;
    Channel &channel = currentState.channels[index];
    currentState.channelAnchor=channel.id;
    channel.selected = !channel.selected;
    // Re-syncing the ticks can move the caret of a list box that does not hold
    // the focus, so it is saved and put back: showing or hiding a curve must
    // never move the caret away from the row the user is on.
    HWND list = GetDlgItem(editor.window, kIdChannelList);
    const HTREEITEM caret = list ? TreeView_GetSelection(list) : nullptr;
    SyncVisibilityToList(editor);
    if (list && caret) TreeView_SelectItem(list, caret);
    UpdateEnabledState(editor);
    InvalidateCanvas(editor);
    SetStatus(editor, T(editor.session->language, channel.selected ? StrChannelShown : StrChannelHidden) +
                          ChannelRowText(channel, false),
              false);
}

// Clicking a leaf or pressing Enter activates and shows it. Other visibility
// flags stay intact; manual activation switches automatic comparison to free.
void ActivateChannel(Editor &editor, int item) {
    SourceState &state = CurrentState(editor);
    if (item < 0 || static_cast<std::size_t>(item) >= state.channels.size()) return;
    if (!EnterFreeForManualDisplay(editor)) return;
    const std::size_t index = static_cast<std::size_t>(item);
    state.channels[index].selected = true;
    state.channelAnchor=state.channels[index].id;
    if (state.active != index) {
        state.keyAnchorFrame=-1;
        state.active = index;
        state.selection.clear();
    }
    PullKeySelection(editor);
    PopulateChannels(editor);
    UpdateKeyFields(editor);
    UpdateMmdPanel(editor);
    UpdateBakeFields(editor);
    UpdateEnabledState(editor);
    FitAll(editor);
    SetStatus(editor, T(editor.session->language, StrActiveCurve) + ChannelRowText(state.channels[index], false), false);
}

// Follow the tree's displayed order. The source may interleave tracks from
// different collections, and collapsed branches are not part of a click range.
void AddChannelRange(Editor& editor, HWND tree, int channel) {
    if (!EnterFreeForManualDisplay(editor)) return;
    auto& state=CurrentState(editor);
    if(channel<0 || std::size_t(channel)>=state.channels.size())return;
    std::vector<std::size_t> rows;
    std::size_t from=SIZE_MAX,to=SIZE_MAX;
    if(state.channelAnchor.empty() && state.active<state.channels.size())
        state.channelAnchor=state.channels[state.active].id;
    for(auto item=TreeView_GetRoot(tree);item;item=TreeView_GetNextVisible(tree,item)){
        const int n=TreeChannel(tree,item);
        if(n<0 || std::size_t(n)>=state.channels.size())continue;
        if(state.channels[n].id==state.channelAnchor)from=rows.size();
        if(n==channel)to=rows.size();
        rows.push_back(std::size_t(n));
    }
    if(to==SIZE_MAX)return;
    if(from==SIZE_MAX){
        from=to;
        state.channelAnchor=state.channels[channel].id;
    }
    if(from>to)std::swap(from,to);
    for(;from<=to;++from){
        auto& lane=state.channels[rows[from]];
        if(curve_comparison::IsRegistered(lane.track))lane.selected=true;
    }
    SyncVisibilityToList(editor);
    UpdateEnabledState(editor);
    InvalidateCanvas(editor);
    SetStatus(editor,T(editor.session->language,StrReady),false);
}

// Keyboard parity with the mouse: the arrow keys only move the caret, Space
// shows or hides the caret row and Enter activates it.
bool ChannelListKey(Editor &editor, HWND tree, WPARAM key) {
    HTREEITEM item=TreeView_GetSelection(tree);
    const int channel=TreeChannel(tree,item);
    if(key==VK_SPACE){
        if(channel>=0)ToggleChannelVisible(editor,channel);else ToggleCollection(editor,item);
        return true;
    }
    if(key==VK_RETURN){
        if(channel>=0)ActivateChannel(editor,channel);
        else if(item)TreeView_Expand(tree,item,TVE_TOGGLE);
        return true;
    }
    return false;
}
constexpr UINT_PTR kTabSubclassId = 0x54414253;

LRESULT CALLBACK ChannelListSubclassProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                         UINT_PTR subclassId, DWORD_PTR) {
    EditorLease lease(EditorForChild(hwnd));
    try {
    if(auto* busy=EditorForChild(hwnd))
        if((busy->externalOperationActive||busy->externalCallbackActive)&&
            (message==WM_KEYDOWN||message==WM_SYSKEYDOWN||message==WM_LBUTTONDOWN||
             message==WM_LBUTTONUP||message==WM_LBUTTONDBLCLK))return 0;
    LRESULT shared=0;
    if(HandleChildMessage(hwnd,message,wparam,lparam,shared))return shared;
    Editor*editor=EditorForChild(hwnd);
    if(editor&&!editor->rebuildingChannels){
        if(message==WM_LBUTTONDOWN||message==WM_LBUTTONDBLCLK){
            UINT flags=0;HTREEITEM item=ChannelTreeHit(hwnd,POINT{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)},flags);
            if(item&&(flags&(TVHT_ONITEMSTATEICON|TVHT_ONITEMLABEL|TVHT_ONITEMICON)) &&
               (wparam&(MK_CONTROL|MK_SHIFT))){
                const int channel=TreeChannel(hwnd,item);
                if(channel>=0){
                    SetFocus(hwnd);TreeView_SelectItem(hwnd,item);
                    if(message==WM_LBUTTONDOWN){
                        if(wparam&MK_SHIFT)AddChannelRange(*editor,hwnd,channel);
                        else ToggleChannelVisible(*editor,channel);
                    }
                    return 0;
                }
            }
            if(item&&(flags&TVHT_ONITEMSTATEICON)){
                SetFocus(hwnd);TreeView_SelectItem(hwnd,item);
                if(message==WM_LBUTTONDOWN){
                    const int channel=TreeChannel(hwnd,item);
                    if(channel>=0)ToggleChannelVisible(*editor,channel);else ToggleCollection(*editor,item);
                }
                return 0;
            }
            if(item&&(flags&(TVHT_ONITEMLABEL|TVHT_ONITEMICON))){
                const int channel=TreeChannel(hwnd,item);
                if(channel>=0){SetFocus(hwnd);TreeView_SelectItem(hwnd,item);ActivateChannel(*editor,channel);return 0;}
            }
        }
        if(message==WM_KEYDOWN&&ChannelListKey(*editor,hwnd,wparam))return 0;
    }
    if(message==WM_DESTROY){
        HIMAGELIST states=TreeView_GetImageList(hwnd,TVSIL_STATE);
        TreeView_SetImageList(hwnd,nullptr,TVSIL_STATE);
        if(states)ImageList_Destroy(states);
    }
    if(message==WM_NCDESTROY)RemoveWindowSubclass(hwnd,ChannelListSubclassProc,subclassId);
    return DefSubclassProc(hwnd,message,wparam,lparam);
    }catch(const RetiredContinuation&){return 0;}
    catch(...){return 0;}
}

LRESULT CALLBACK TabSubclassProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam,
                                 UINT_PTR subclassId, DWORD_PTR) {
    EditorLease lease(EditorForChild(hwnd));
    try {
    LRESULT shared = 0;
    if (HandleChildMessage(hwnd, message, wparam, lparam, shared)) return shared;
    if (message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL) {
        // A mode strip is backed by a combo whose selection can write keys.
        // Off-control wheels belong to the canvas, even with keyboard focus.
        wchar_t type[32]{};
        if (GetClassNameW(hwnd, type, ARRAYSIZE(type)) && !_wcsicmp(type, WC_COMBOBOXW)) {
            const auto dropped = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0);
            lease.RequireSession();
            if (!dropped) {
                if (GetCapture()) return 0;
                const HWND hit = WindowFromPoint({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
                lease.RequireSession();
                if (hit != hwnd && !IsChild(hwnd, hit))
                    return DefWindowProcW(hwnd, message, wparam, lparam);
            }
        }
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, TabSubclassProc, subclassId);
    return DefSubclassProc(hwnd, message, wparam, lparam);
    }catch(const RetiredContinuation&){return 0;}
    catch(...){return 0;}
}

void SubclassControl(Editor &editor, int id, SUBCLASSPROC procedure) {
    HWND control = GetDlgItem(editor.window, id);
    if (!control) return;
    DWORD_PTR existing = 0;
    if (GetWindowSubclass(control, procedure, kTabSubclassId, &existing)) return;
    SetWindowSubclass(control, procedure, kTabSubclassId, 0);
}

void InstallTabNavigation(Editor &editor) {
    for (const int id : kTabOrder) {
        SubclassControl(editor, id, id == kIdChannelList ? &ChannelListSubclassProc : &TabSubclassProc);
    }
}

// ---------------------------------------------------------------------------
// MMD panel interaction.
// ---------------------------------------------------------------------------
RECT MmdSquare(Editor &editor) {
    RECT client = {};
    GetClientRect(editor.mmd, &client);
    const int margin = editor.Pixels(6);
    RECT square = {margin, margin, client.right - margin, client.bottom - margin};
    const int side = std::min(square.right - square.left, square.bottom - square.top);
    square.right = square.left + side;
    square.bottom = square.top + side;
    return square;
}

POINT MmdHandlePoint(Editor &editor, int index) {
    return PanelPoint(editor,MmdSquare(editor),editor.mmdControls[index*2],editor.mmdControls[index*2+1]);
}

void MmdMouseDown(Editor &editor, POINT point) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    EditorLease continuation(editor);
    SetFocus(editor.mmd);
    continuation.RequireCurrent();
    if (!editor.mmdEnabled) return;
    const int radius = editor.Pixels(7);
    for (int index = 0; index < 2; ++index) {
        const POINT handle = MmdHandlePoint(editor, index);
        if (std::abs(point.x - handle.x) <= radius && std::abs(point.y - handle.y) <= radius) {
            // Pin the displayed interval before the capture can deliver a
            // nested notification that recomputes the panel.
            if (!SnapshotMmdDragTarget(editor)) return;
            const MmdDragTarget target = editor.mmdDragTarget;
            editor.mmdDragHandle = index;
            editor.mmdDragOrigin = point;
            editor.mmdDragBase = editor.mmdControls;
            SetCapture(editor.mmd);
            continuation.RequireCurrent();
            if (!MmdDragTargetCurrent(editor) || GetCapture() != editor.mmd) {
                // A synchronous capture notification cancelled this gesture or
                // installed a different one. Retire only the record this press
                // installed, and release only the capture it owns.
                const bool ours = editor.mmdDragHandle == index && editor.mmdDragTarget.pending &&
                    SameMmdDragTarget(editor.mmdDragTarget, target);
                if (ours) {
                    ClearMmdDragTarget(editor);
                    if (GetCapture() == editor.mmd) {
                        ReleaseCapture();
                        continuation.RequireCurrent();
                    }
                } else if (editor.mmdDragHandle < 0 && !editor.mmdDragTarget.pending &&
                           GetCapture() == editor.mmd) {
                    // No gesture claims the panel capture any more; drop a
                    // stale capture this press may still own.
                    ReleaseCapture();
                    continuation.RequireCurrent();
                }
                UpdateMmdPanel(editor);
            }
            return;
        }
    }
}

std::array<double, 4> MmdDragControlsAtPoint(Editor &editor, POINT point) {
    auto controls = editor.mmdDragBase;
    if (point.x == editor.mmdDragOrigin.x && point.y == editor.mmdDragOrigin.y) return controls;
    const RECT square = MmdSquare(editor);
    const int side = std::max(1, static_cast<int>(square.right - square.left));
    const double u = std::clamp(double(point.x - square.left)/side,0.0,1.0);
    const double v = std::clamp(double(square.bottom - point.y)/side,0.0,1.0);
    const int offset = editor.mmdDragHandle * 2;
    if (editor.mmdDragTarget.valuePanel) {
        const auto& g=editor.miniGeometry;
        const double span=g.last-g.first;
        const double gap=span*0.0002;
        const double low=offset ? controls[0]+gap : g.first+gap;
        const double high=offset ? g.last-gap : controls[2]-gap;
        if (low<=high) controls[offset]=std::clamp(g.first+span*u,low,high);
        controls[offset+1]=g.low+(g.high-g.low)*v;
    } else {
        const double low=offset ? controls[0]+1 : 1;
        const double high=offset ? 126 : controls[2]-1;
        if (low<=high) controls[offset]=std::clamp(std::round(u*127),low,high);
        controls[offset+1]=std::round(v*127);
    }
    return controls;
}

void MmdMouseMove(Editor &editor, POINT point) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    if (editor.mmdDragHandle < 0) return;
    EditorLease continuation(editor);
    if (!MmdDragTargetCurrent(editor)) {
        // The interval under the gesture no longer belongs to this session or
        // channel. Abandon it instead of retargeting the release.
        const HWND window = editor.mmd;
        ClearMmdDragTarget(editor);
        if (GetCapture() == window) ReleaseCapture();
        continuation.RequireCurrent();
        UpdateMmdPanel(editor);
        return;
    }
    if (!editor.mmdEnabled) return;
    const auto controls = MmdDragControlsAtPoint(editor, point);
    if (controls == editor.mmdControls) return;
    editor.mmdControls = controls;
    SyncMmdCoordinateFields(editor);
    continuation.RequireCurrent();
    if (editor.mmd) InvalidateRect(editor.mmd, nullptr, FALSE);
}

bool CommitPanelControls(Editor& editor, const MmdDragTarget& target, const std::array<double,4>& controls) {
    EditorLease continuation(editor);
    if(!MmdDragTargetMatches(editor,target))return false;
    auto next=CopyChannels(editor);
    continuation.RequireCurrent();
    if(!MmdDragTargetMatches(editor,target) || target.channel>=next.size())return false;
    auto& lane=next[target.channel];
    auto& keys=lane.track.keys;
    if(lane.id!=target.channelId || !target.endKey || target.endKey>=keys.size() ||
        keys[target.endKey-1].frame!=target.startFrame || keys[target.endKey].frame!=target.endFrame)return false;
    const auto lang=editor.session->language;
    std::string error;
    if(target.valuePanel){
        if(!value_panel::Apply(lane.track,target.endKey,controls)){
            SetStatus(editor,lang==2?L"控制点超出有效范围，请检查帧间距和数值。":
                lang==1?L"Check the spacing and values of the control points.":L"制御点の間隔と値を確認してください。",true);
            return false;
        }
    } else if(!SetChannelControls(lane,target.endKey,controls,error)){
        SetStatus(editor,std::wstring(T(lang,StrApplyRejected))+Widen(error),true);
        return false;
    }
    if(!CommitChannels(editor,std::move(next),T(lang,StrReady),!target.valuePanel))return false;
    continuation.RequireCurrent();
    UpdateKeyFields(editor);UpdateMmdPanel(editor);UpdateEnabledState(editor);
    return true;
}

void ApplyMmdCoordinateFields(Editor &editor) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    if(!editor.mmdEnabled || !CurrentState(editor).valid || !CurrentSource(editor).apply ||
       editor.drag!=Drag::None || editor.mmdDragHandle>=0)return;
    // Pin the interval the readout displays before reading the edited text.
    // The typed fields must commit to that interval, never to the selected key
    // or to an interval a moving playhead picked while the text was parsed.
    MmdDragTarget target;
    if(!CaptureMmdDragTarget(editor,target))return;
    EditorLease continuation(editor);
    std::array<double,4> controls=editor.mmdControls;
    const int ids[]={kIdMmdX1,kIdMmdY1,kIdMmdX2,kIdMmdY2};
    const auto lang=editor.session->language;
    for(int i=0;i<4;++i){
        const auto text=ControlText(editor.window,ids[i]);
        if(target.valuePanel){
            // Preserve the original double when the user edited only its neighbour.
            if(text==FormatNumber(controls[i]) || ParseDoubleText(text,controls[i]))continue;
            SetStatus(editor,T(lang,StrInvalidNumber),true);
        } else {
            long long value=0;
            if(ParseIntegerText(text,value)&&value>=0&&value<=127&&
               (i%2 || (value>=1&&value<=126))){
                controls[i]=double(value);
                continue;
            }
            SetStatus(editor,T(lang,StrHintMmdHandles),true);
        }
        SetFocus(GetDlgItem(editor.window,ids[i]));
        SendMessageW(GetDlgItem(editor.window,ids[i]),EM_SETSEL,0,-1);
        continuation.RequireCurrent();
        return;
    }
    if(controls[0]>=controls[2] ||
        (target.valuePanel && (controls[0]<=target.startFrame || controls[2]>=target.endFrame))){
        SetStatus(editor,lang==2?L"两个控制点的横坐标必须在区间内，且起点小于终点。":
            lang==1?L"Keep both control points inside the interval, with the first before the second.":
                    L"両制御点を区間内で始点、終点の順に指定してください。",true);
        return;
    }
    continuation.RequireCurrent();
    if(controls!=editor.mmdControls) CommitPanelControls(editor,target,controls);
}

void MmdMouseUp(Editor &editor, POINT point) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    if (editor.mmdDragHandle < 0) return;
    EditorLease continuation(editor);
    const auto base = editor.mmdDragBase;
    auto applied = MmdDragControlsAtPoint(editor, point);
    const MmdDragTarget target = editor.mmdDragTarget;
    // The release is the only commit point. Retire the mutable gesture state
    // before the synchronous capture notification can reenter the editor,
    // then validate the pinned target again without it.
    ClearMmdDragTarget(editor);
    if (GetCapture() == editor.mmd) ReleaseCapture();
    continuation.RequireCurrent();
    if (!MmdDragTargetMatches(editor, target)) {
        UpdateMmdPanel(editor);
        return;
    }
    if (applied == base) {
        UpdateMmdPanel(editor);
        return;
    }
    if (!CommitPanelControls(editor,target,applied)) UpdateMmdPanel(editor);
}

// ---------------------------------------------------------------------------
// Font, layout and language.
// ---------------------------------------------------------------------------
int ResolveDpi(HWND window) {
    using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
    static GetDpiForWindowFn getter = reinterpret_cast<GetDpiForWindowFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
    if (getter && window) {
        const UINT dpi = getter(window);
        if (dpi >= 48) return static_cast<int>(dpi);
    }
    HDC screen = GetDC(nullptr);
    const int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen) ReleaseDC(nullptr, screen);
    return dpi >= 48 ? dpi : 96;
}

HFONT CreateUiFont(int dpi, int percent) {
    NONCLIENTMETRICSW metrics = {};
    metrics.cbSize = sizeof(metrics);
    using SpiForDpiFn = BOOL(WINAPI *)(int, UINT, void *, UINT, UINT);
    static SpiForDpiFn forDpi = reinterpret_cast<SpiForDpiFn>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SystemParametersInfoForDpi")));
    bool ok = false;
    if (forDpi) ok = forDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, static_cast<UINT>(dpi)) != FALSE;
    if (!ok) ok = SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0) != FALSE;
    auto& font = metrics.lfMessageFont;
    if (!ok && (percent == 100 || !GetObjectW(GetStockObject(DEFAULT_GUI_FONT), sizeof(font), &font)))
        return nullptr;
    font.lfHeight = MulDiv(font.lfHeight, percent, 100);
    font.lfWidth = MulDiv(font.lfWidth, percent, 100);
    return CreateFontIndirectW(&font);
}

int MeasureTextWidth(Editor &editor, const wchar_t *text) {
    HDC dc = GetDC(editor.window);
    if (!dc) return editor.Pixels(40);
    HGDIOBJ oldFont = SelectObject(dc, editor.font ? editor.font : GetStockObject(DEFAULT_GUI_FONT));
    SIZE size = {};
    GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
    SelectObject(dc, oldFont);
    ReleaseDC(editor.window, dc);
    return size.cx;
}

void MoveControl(Editor &editor, int id, int x, int y, int width, int height) {
    ui::MoveLayoutControl(editor.window, id, x - editor.layoutScroll.x, y - editor.layoutScroll.y,
                          width, height, editor.deferLayoutPaint);
}

RECT LayoutBounds(const Editor& editor, RECT client) {
    if (editor.interfacePercent > 100) {
        client.right = std::max(client.right, LONG(editor.Pixels(kMinimumClientWidth)));
        client.bottom = std::max(client.bottom, LONG(editor.Pixels(kMinimumClientHeight)));
    }
    return client;
}

int ChannelWidthLimit(const Editor& editor) {
    RECT client{}; GetClientRect(editor.window, &client);
    const int width = editor.LogicalPixels(LayoutBounds(editor, client).right);
    return std::clamp(width - 24 - 8 - 560, 180, 440);
}

LRESULT CALLBACK ChannelSplitterProc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto& editor = *reinterpret_cast<Editor*>(data);
    EditorLease lease(editor);
    try {
    LRESULT constructing=0;if(HandleNativeConstruction(editor,hwnd,message,wp,constructing))return constructing;
    auto setWidth = [&](int width) {
        const int next = std::clamp(width, 180, ChannelWidthLimit(editor));
        if (editor.channelWidth == next) return;
        editor.channelWidth = next;
        editor.deferLayoutPaint = true;
        LayoutEditor(editor);
        editor.deferLayoutPaint = false;
        RedrawWindow(editor.window, nullptr, nullptr,
            RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW);
    };
    switch (message) {
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZEWE))); return TRUE;
    case WM_LBUTTONDOWN:
        editor.pendingChannelWidth = editor.channelWidth;
        editor.resizingChannels = true; SetFocus(hwnd); SetCapture(hwnd); return 0;
    case WM_MOUSEMOVE:
        if (editor.resizingChannels) {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; MapWindowPoints(hwnd, editor.window, &point, 1);
            editor.pendingChannelWidth = std::clamp(editor.LogicalPixels(point.x + editor.layoutScroll.x) - 12 - 4, 180, ChannelWidthLimit(editor));
            SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZEWE)));
        } return 0;
    case WM_LBUTTONUP:
        if (editor.resizingChannels) {
            // Mouse-up may be newer than the last coalesced mouse move.
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; MapWindowPoints(hwnd, editor.window, &point, 1);
            editor.pendingChannelWidth = std::clamp(editor.LogicalPixels(point.x + editor.layoutScroll.x) - 12 - 4, 180, ChannelWidthLimit(editor));
            editor.resizingChannels = false;
            setWidth(editor.pendingChannelWidth);
        }
        if (GetCapture() == hwnd) ReleaseCapture(); return 0;
    case WM_LBUTTONDBLCLK: setWidth(kChannelWidth); return 0;
    case WM_CAPTURECHANGED: editor.resizingChannels = false; return 0;
    case WM_CANCELMODE:
        editor.resizingChannels = false;
        if (GetCapture() == hwnd) ReleaseCapture(); return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && editor.resizingChannels) {SendMessageW(hwnd, WM_CANCELMODE, 0, 0); return 0;}
        if (wp == VK_LEFT || wp == VK_RIGHT) {setWidth(editor.channelWidth + (wp == VK_LEFT ? -1 : 1) * ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 10)); return 0;}
        if (wp == VK_HOME) {setWidth(kChannelWidth); return 0;}
        break;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
    case WM_PRINTCLIENT: {
        PAINTSTRUCT ps{}; HDC dc = message == WM_PAINT ? BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(wp);
        RECT r{}; GetClientRect(hwnd, &r); curve_editor_theme::Fill(dc, r, curve_editor_theme::shell);
        // The left panel's right edge is draggable without a visible divider.
        if (message == WM_PAINT) EndPaint(hwnd, &ps); return 0;
    }
    case WM_SETFOCUS:
    case WM_KILLFOCUS: InvalidateRect(hwnd, nullptr, FALSE); break;
    case WM_NCDESTROY: RemoveWindowSubclass(hwnd, ChannelSplitterProc, id); break;
    }
    LRESULT shared = 0;
    if (HandleChildMessage(hwnd, message, wp, lp, shared)) return shared;
    return DefSubclassProc(hwnd, message, wp, lp);
    }catch(const RetiredContinuation&){return 0;}
    catch(...){return 0;}
}

int ScrollbarMetric(int metric, int dpi) {
    using MetricsForDpi = int(WINAPI *)(int, UINT);
    static const auto forDpi = reinterpret_cast<MetricsForDpi>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi")));
    return forDpi ? forDpi(metric, static_cast<UINT>(dpi)) : GetSystemMetrics(metric);
}

RECT UpdateLayoutViewport(Editor& editor, const EditorLease& lease) {
    const HWND window = editor.window;
    RECT client{};
    GetClientRect(window, &client);
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const bool hasHorizontal = (style & WS_HSCROLL) != 0;
    const bool hasVertical = (style & WS_VSCROLL) != 0;
    if (editor.interfacePercent == 100 && !hasHorizontal && !hasVertical) {
        editor.layoutScroll = {};
        return client;
    }

    const int minWidth = editor.interfacePercent > 100 ? editor.Pixels(kMinimumClientWidth) : 0;
    const int minHeight = editor.interfacePercent > 100 ? editor.Pixels(kMinimumClientHeight) : 0;
    const int barWidth = ScrollbarMetric(SM_CXVSCROLL, editor.systemDpi);
    const int barHeight = ScrollbarMetric(SM_CYHSCROLL, editor.systemDpi);
    const int fullWidth = client.right + (hasVertical ? barWidth : 0);
    const int fullHeight = client.bottom + (hasHorizontal ? barHeight : 0);
    // Adding either scrollbar can make the other axis overflow.
    const bool horizontal = fullWidth < minWidth ||
        (fullHeight < minHeight && fullWidth - barWidth < minWidth);
    const bool vertical = fullHeight - (horizontal ? barHeight : 0) < minHeight;
    if (hasHorizontal != horizontal) {
        ShowScrollBar(window, SB_HORZ, horizontal);
        lease.RequireSession();
    }
    if (hasVertical != vertical) {
        ShowScrollBar(window, SB_VERT, vertical);
        lease.RequireSession();
    }
    GetClientRect(window, &client);
    const RECT bounds = LayoutBounds(editor, client);
    const auto updateAxis = [&](int axis, LONG page, LONG extent, LONG& offset) {
        offset = std::clamp(offset, 0L, std::max(0L, extent - page));
        if (extent > page) {
            SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0,
                            int(extent - 1), static_cast<UINT>(page), int(offset)};
            SetScrollInfo(window, axis, &info, TRUE);
            lease.RequireSession();
        }
    };
    updateAxis(SB_HORZ, client.right, bounds.right, editor.layoutScroll.x);
    updateAxis(SB_VERT, client.bottom, bounds.bottom, editor.layoutScroll.y);
    return bounds;
}

void LayoutEditor(Editor &editor) {
    if (!editor.window || editor.layingOut || IsIconic(editor.window)) return;
    EditorLease lease(editor);
    LayoutActivity layout(editor, editor.layingOut);
    const RECT client = UpdateLayoutViewport(editor, lease);
    std::optional<ui::LayoutBatch> batch;
    if (editor.refreshingScale || editor.interfacePercent > 100) batch.emplace();
    auto S=[&](int v){return editor.Pixels(v);};
    const int margin=S(12),gap=S(8),height=S(26),pitch=height+gap;
    const int sidebar=S(std::clamp(editor.channelWidth,180,ChannelWidthLimit(editor)));
    const int left=margin+sidebar+gap,right=client.right-margin;
    const int width=right-left,label=S(48),fieldGap=S(16);
    auto put=[&](int id,int x,int y,int w,int h){
        HWND c=GetDlgItem(editor.window,id);
        if(id==1002||id==1007||id==1009||id==kIdMiniMode||id==1045||id==1047)
            SendMessageW(c,CB_SETITEMHEIGHT,WPARAM(-1),S(20));
        MoveControl(editor,id,x,y,w,h);
    };
    auto tag=[&](int id,int x,int y,int w,int h){
        HWND c=GetDlgItem(editor.window,id);
        SetWindowLongPtrW(c,GWL_STYLE,GetWindowLongPtrW(c,GWL_STYLE)|SS_CENTERIMAGE);
        put(id,x,y,w,h);
    };
    auto field=[&](int lid,int cid,int x,int y,int w){
        tag(lid,x,y,label,height);put(cid,x+label+gap,y,w-label-gap,height);
    };
    // Toolbar groups stay fixed while the panel divider moves below them.
    const int first=margin+S(40),second=margin+S(kChannelWidth)+gap,secondBox=second+S(40),group=S(160);
    const int groupEnd=secondBox+group,action=groupEnd+S(16);
    const int compactWidth = MulDiv(900, editor.interfacePercent, 100);
    const int actionWidth = S(client.right < compactWidth ? 76 : 88);
    int y=margin;
    tag(kIdSourceLabel,margin,y,S(32),height);
    put(kIdSourceCombo,first,y,groupEnd-first,height);
    put(kIdReadMotion,action,y,actionWidth,height);
    put(kIdWriteMotion,action+actionWidth+gap,y,actionWidth,height);
    y+=pitch;
    tag(kIdViewLabel,margin,y,S(32),height);put(kIdViewCombo,first,y,group,height);
    tag(kIdToolLabel,second,y,S(32),height);put(kIdToolCombo,secondBox,y,group,height);
    put(kIdFitAll,action,y,actionWidth,height);
    put(kIdFitRange,action+actionWidth+gap,y,actionWidth,height);
    y+=pitch;
    bool transport=editor.session->seek!=nullptr;
    int x=first;
    const int transportIds[]={kIdPreviousKey,kIdPreviousFrame,kIdNextFrame,kIdNextKey,kIdPlay,kIdTimelineFrame,kIdSeekFrame};
    for(int id:transportIds)ShowWindow(GetDlgItem(editor.window,id),transport?SW_SHOW:SW_HIDE);
    const int available=right-(action+2*actionWidth+gap)-S(16);
    const int transportWidth=std::min(S(320),available),transportLeft=right-transportWidth;
    ShowWindow(GetDlgItem(editor.window,kIdShortcutToggle),SW_HIDE);
    if(transport){
        const int playWidth=S(transportWidth<S(260)?56:72),stepGap=S(4);
        const int navigationWidth=transportWidth-playWidth-gap,usable=navigationWidth-3*stepGap;
        const int steps[]={kIdPreviousKey,kIdPreviousFrame,kIdNextFrame,kIdNextKey};
        for(int i=0;i<4;++i)put(steps[i],transportLeft+usable*i/4+i*stepGap,margin,usable*(i+1)/4-usable*i/4,height);
        put(kIdPlay,right-playWidth,margin,playWidth,height);
        put(kIdTimelineFrame,transportLeft,margin+pitch,navigationWidth,height);
        put(kIdSeekFrame,right-playWidth,margin+pitch,playWidth,height);
        EnableWindow(GetDlgItem(editor.window,kIdPlay),editor.session->setPlaying!=nullptr);
    }
    bool compare=ComparisonSupported(editor);
    for(int id:{kIdCompareLabel,kIdCompareSameGroup,kIdCompareFree,kIdCompareAllGroups,kIdCompareFilter})ShowWindow(GetDlgItem(editor.window,id),compare?SW_SHOW:SW_HIDE);
    if(compare){tag(kIdCompareLabel,margin,y,S(32),height);x=first;for(int id:{kIdCompareSameGroup,kIdCompareFree,kIdCompareAllGroups}){put(id,x,y,S(104),height);x+=S(104);}put(kIdCompareFilter,x+gap,y,S(136),height);y+=pitch;}

    const int statusTop=client.bottom-margin-S(kStatusHeight);
    const int hintTop=statusTop-gap-S(kHintHeight),bakeTop=hintTop-S(12)-height;
    const int columns=width>=S(840)?4:2;
    const int advancedRows=columns==4?1:2;
    const int advancedHeight=std::max(S(36),advancedRows*pitch-gap);
    const int actionOffset=3*pitch+S(30)+(editor.advancedExpanded?advancedHeight+gap:0);
    const int coordinateBlock=height+2*pitch+S(32);
    // Use the free space beside the baking row for the coordinate fields.
    // This enlarges the square without needlessly shortening the main plot.
    const int leftExtra=hintTop-gap-(bakeTop-S(12));
    const int miniLimit=bakeTop-S(12)-y-S(100)-S(12)-coordinateBlock+leftExtra;
    const int preferredMini=editor.advancedExpanded?std::clamp(sidebar-S(42),S(138),S(240)):S(148);
    const int miniSide=std::min(preferredMini,std::max(S(100),miniLimit));
    const int stripHeight=std::max(miniSide+coordinateBlock-leftExtra,actionOffset+height);
    const int stripTop=bakeTop-S(12)-stripHeight;
    const int helpHeight=0;
    const int canvasBottom=stripTop-S(12)-(helpHeight?helpHeight+gap:0);
    tag(kIdChannelLabel,margin,y,sidebar-2*S(48)-2*gap,height);
    put(kIdChannelInvert,margin+sidebar-2*S(48)-gap,y,S(48),height);
    put(kIdChannelAll,margin+sidebar-S(48),y,S(48),height);
    put(kIdChannelList,margin,y+pitch,sidebar,std::max(height,canvasBottom-y-pitch));
    if (!batch) curve_editor_channel_scroll::Layout(GetDlgItem(editor.window,kIdChannelList));
    put(1111,margin+sidebar,y,gap,std::max(height,hintTop-y-gap));
    put(kIdCanvas,left,y,width,std::max(S(100),canvasBottom-y));
    ShowWindow(GetDlgItem(editor.window,kIdShortcutText),helpHeight?SW_SHOW:SW_HIDE);
    if(helpHeight)put(kIdShortcutText,left,canvasBottom+gap,width,helpHeight);

    // The selector and both coordinate rows share a centered column.
    const int side=miniSide,panelY=stripTop+height;
    put(kIdMiniMode,margin,stripTop,sidebar,height);
    put(kIdMmdPanel,margin+(sidebar-side)/2,panelY,side,side);
    const int coordinateY=panelY+side+gap;
    const int nameWidth=S(34),axisWidth=S(14),axisCell=(sidebar-nameWidth-gap)/2;
    for(int row=0;row<2;++row){
        const int cy=coordinateY+row*pitch;
        tag(1100+row*3,margin,cy,nameWidth,height);
        const int x=margin+nameWidth, y=x+axisCell+gap;
        tag(1101+row*3,x,cy,axisWidth,height);
        put(kIdMmdX1+row*2,x+axisWidth,cy,axisCell-axisWidth,height);
        tag(1102+row*3,y,cy,axisWidth,height);
        put(kIdMmdY1+row*2,y+axisWidth,cy,margin+sidebar-y-axisWidth,height);
    }
    put(kIdMmdReadout,margin,coordinateY+2*pitch,sidebar,S(24));
    int half=(width-fieldGap)/2;
    field(kIdFrameLabel,kIdFrameEdit,left,stripTop,half);
    field(kIdValueLabel,kIdValueEdit,left+half+fieldGap,stripTop,width-half-fieldGap);
    field(kIdInterpolationLabel,kIdInterpolationCombo,left,stripTop+pitch,width);
    field(kIdTangentLabel,kIdTangentCombo,left,stripTop+2*pitch,width);

    int moreY=stripTop+3*pitch;
    SetControlText(editor.window,1090,editor.advancedExpanded?L"收起斜率与权重":L"展开斜率与权重");
    put(1090,left,moreY,S(136),S(22));
    SetControlText(editor.window,1094,editor.advancedExpanded?L"上下拖动 · Ctrl 精调 · Shift 快调 · Enter 应用":L"Enter 应用当前参数");
    ShowWindow(GetDlgItem(editor.window,1094),SW_SHOW);
    tag(1094,left+S(148),moreY,std::max(S(100),width-S(148)),S(22));
    const int lids[]={kIdInSlopeLabel,kIdOutSlopeLabel,kIdInWeightLabel,kIdOutWeightLabel};
    const int cids[]={kIdInSlopeEdit,kIdOutSlopeEdit,kIdInWeightEdit,kIdOutWeightEdit};
    const int applyWidth=S(editor.session->language==1?60:32),fieldsRight=right-applyWidth-gap;
    int cell=(fieldsRight-left-(columns-1)*fieldGap)/columns;
    for(int i=0;i<4;++i){
        ShowWindow(GetDlgItem(editor.window,lids[i]),editor.advancedExpanded?SW_SHOW:SW_HIDE);
        ShowWindow(GetDlgItem(editor.window,cids[i]),editor.advancedExpanded?SW_SHOW:SW_HIDE);
        int column=i%columns,row=i/columns,fx=left+column*(cell+fieldGap);
        int fw=column==columns-1?fieldsRight-fx:cell;
        const int rowOffset=advancedRows==1?(advancedHeight-height)/2:0;
        field(lids[i],cids[i],fx,moreY+S(30)+row*pitch+rowOffset,fw);
    }
    ShowWindow(GetDlgItem(editor.window,kIdApplyKey),editor.advancedExpanded?SW_SHOW:SW_HIDE);
    put(kIdApplyKey,right-applyWidth,moreY+S(30),applyWidth,advancedHeight);
    int buttons[]={kIdAddKey,kIdDeleteKey,kIdUndo,kIdRedo};
    int usable=width-3*gap;
    for(int i=0;i<4;++i){int bx=left+usable*i/4+i*gap;put(buttons[i],bx,stripTop+actionOffset,usable*(i+1)/4-usable*i/4,height);}

    int bakeButton=S(132),pairsWidth=width-bakeButton-gap,pair=pairsWidth/3;
    int bakeLabels[]={kIdBakeFirstLabel,kIdBakeLastLabel,kIdBakeStepLabel};
    int bakeEdits[]={kIdBakeFirstEdit,kIdBakeLastEdit,kIdBakeStepEdit};
    for(int i=0;i<3;++i)field(bakeLabels[i],bakeEdits[i],left+i*pair,bakeTop,pair-gap);
    put(kIdBakeRun,right-bakeButton,bakeTop,bakeButton,height);
    put(kIdHoverHint,margin,hintTop,client.right-2*margin,S(kHintHeight));
    const int readoutWidth=std::min(S(340),(int(client.right)-2*margin)/2);
    put(kIdStatus,margin,statusTop,client.right-2*margin-readoutWidth-gap,S(kStatusHeight));
    put(kIdMouseReadout,right-readoutWidth,statusTop,readoutWidth,S(kStatusHeight));
    if (batch) {
        batch->Commit();
        lease.RequireSession();
        curve_editor_channel_scroll::Layout(GetDlgItem(editor.window, kIdChannelList));
        lease.RequireSession();
        RedrawWindow(editor.window, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    }
    if(editor.canvas){CanvasMetrics(editor);InvalidateCanvas(editor);}
    if(editor.mmd)InvalidateRect(editor.mmd,nullptr,FALSE);
}

void SetLayoutScroll(Editor& editor, POINT offset) {
    RECT viewport{};
    GetClientRect(editor.window, &viewport);
    const RECT bounds = LayoutBounds(editor, viewport);
    offset.x = std::clamp(offset.x, 0L, bounds.right - viewport.right);
    offset.y = std::clamp(offset.y, 0L, bounds.bottom - viewport.bottom);
    if (offset.x == editor.layoutScroll.x && offset.y == editor.layoutScroll.y) return;
    editor.layoutScroll = offset;
    editor.mouseInPlot = false;
    editor.hoverKey = -1;
    LayoutEditor(editor);
}

void ScrollLayout(Editor& editor, int axis, WORD request) {
    SCROLLINFO info{sizeof(info), SIF_ALL};
    if (!GetScrollInfo(editor.window, axis, &info) || info.nMax < int(info.nPage)) return;
    POINT offset = editor.layoutScroll;
    LONG& position = axis == SB_HORZ ? offset.x : offset.y;
    switch (request) {
    case SB_LINEUP: position -= editor.Pixels(24); break;
    case SB_LINEDOWN: position += editor.Pixels(24); break;
    case SB_PAGEUP: position -= static_cast<LONG>(info.nPage); break;
    case SB_PAGEDOWN: position += static_cast<LONG>(info.nPage); break;
    case SB_TOP: position = 0; break;
    case SB_BOTTOM: position = info.nMax; break;
    case SB_THUMBTRACK: position = info.nTrackPos; break;
    default: return;
    }
    SetLayoutScroll(editor, offset);
}

void RevealLayoutControl(Editor& editor, HWND control) {
    if (!control || editor.interfacePercent == 100) return;
    RECT viewport{};
    GetClientRect(editor.window, &viewport);
    const RECT bounds = LayoutBounds(editor, viewport);
    if (EqualRect(&viewport, &bounds)) return;
    RECT rect{};
    if (!GetWindowRect(control, &rect)) return;
    MapWindowPoints(nullptr, editor.window, reinterpret_cast<POINT*>(&rect), 2);
    const auto reveal = [](LONG first, LONG last, LONG extent) {
        if (last - first >= extent && first <= 0 && last >= extent) return 0L;
        if (first < 0 || last - first >= extent) return first;
        return std::max(0L, last - extent);
    };
    SetLayoutScroll(editor, {editor.layoutScroll.x + reveal(rect.left, rect.right, viewport.right),
                             editor.layoutScroll.y + reveal(rect.top, rect.bottom, viewport.bottom)});
}

void FillCombos(Editor &editor) {
    const unsigned language = editor.session->language;
    if (HWND combo = GetDlgItem(editor.window, kIdViewCombo)) {
        const int previous = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrViewValue)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrViewSpeed)));
        SendMessageW(combo, CB_SETCURSEL, previous < 0 ? static_cast<WPARAM>(editor.viewMode) : static_cast<WPARAM>(previous), 0);
    }
    if (HWND combo = GetDlgItem(editor.window, kIdToolCombo)) {
        const int previous = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrToolSelect)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrToolPan)));
        SendMessageW(combo, CB_SETCURSEL, previous < 0 ? static_cast<WPARAM>(editor.tool) : static_cast<WPARAM>(previous), 0);
    }
    if (HWND combo = GetDlgItem(editor.window, kIdInterpolationCombo)) {
        const int previous = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrStep)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrLinear)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrBezier)));
        SendMessageW(combo, CB_SETCURSEL, previous < 0 ? 2 : static_cast<WPARAM>(previous), 0);
    }
    if (HWND combo = GetDlgItem(editor.window, kIdTangentCombo)) {
        SetPropW(combo, L"CurveLanguage", reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(language)));
        const int previous = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrTanFree)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrTanAligned)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrTanAutomatic)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrTanFlat)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrTanLinear)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrTanEaseIn)));
        SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, StrTanEaseOut)));
        SendMessageW(combo, CB_SETCURSEL, previous < 0 ? kTangentAutomatic : static_cast<WPARAM>(previous), 0);
    }
    FillSourceCombo(editor);
}

void ApplyLanguage(Editor &editor) {
    UpdatePlayCaption(editor);
    const unsigned language = editor.session->language;
    SetControlText(editor.window,kIdSeekFrame,language==0?L"移動":language==1?L"Go":L"跳转");
    // A source that offers localizedLabel renames itself for this language; a
    // source without it keeps the plain label, so both callers work.
    RefreshSourceLabels(editor);
    SetControlText(editor.window, kIdSourceLabel, T(language, StrSource));
    SetControlText(editor.window, kIdViewLabel, T(language, StrView));
    SetControlText(editor.window, kIdToolLabel, T(language, StrTool));
    SetControlText(editor.window, kIdChannelLabel, T(language, StrChannels));
    const HWND miniMode = GetDlgItem(editor.window, kIdMiniMode);
    SendMessageW(miniMode, CB_RESETCONTENT, 0, 0);
    for (Str name : {StrMmdTitle, StrViewValue})
        SendMessageW(miniMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(T(language, name)));
    SetControlText(editor.window, kIdFrameLabel, T(language, StrKeyFrame));
    SetControlText(editor.window, kIdValueLabel, T(language, StrKeyValue));
    SetControlText(editor.window, kIdInterpolationLabel, T(language, StrInterpolation));
    SetControlText(editor.window, kIdTangentLabel, T(language, StrTangent));
    SetControlText(editor.window, kIdInSlopeLabel, T(language, StrInSlope));
    SetControlText(editor.window, kIdOutSlopeLabel, T(language, StrOutSlope));
    SetControlText(editor.window, kIdInWeightLabel, T(language, StrInWeight));
    SetControlText(editor.window, kIdOutWeightLabel, T(language, StrOutWeight));
    SetControlText(editor.window, kIdBakeFirstLabel, T(language, StrBakeFirst));
    SetControlText(editor.window, kIdBakeLastLabel, T(language, StrBakeLast));
    SetControlText(editor.window, kIdBakeStepLabel, T(language, StrBakeStep));
    SetControlText(editor.window, kIdReadMotion, T(language, StrReadMotion));
    SetControlText(editor.window, kIdWriteMotion, T(language, StrWriteMotion));
    SetControlText(editor.window, kIdFitAll, T(language, StrFitAll));
    SetControlText(editor.window, kIdFitRange, T(language, StrFitRange));
    SetControlText(editor.window, kIdShortcutToggle, T(language, StrShortcuts));
    SetControlText(editor.window, kIdChannelAll, T(language, StrSelectAll));
    SetControlText(editor.window, kIdChannelInvert, T(language, StrInvertSelection));
    SetControlText(editor.window, kIdAddKey, T(language, StrAddKey));
    SetControlText(editor.window, kIdDeleteKey, T(language, StrDeleteKey));
    SetControlText(editor.window, kIdApplyKey, T(language, StrApply));
    SetControlText(editor.window, kIdUndo, T(language, StrUndo));
    SetControlText(editor.window, kIdRedo, T(language, StrRedo));
    SetControlText(editor.window, kIdBakeRun, T(language, StrBakeRun));
    SetControlText(editor.window, kIdShortcutText, T(language, StrShortcutsText));
    SetControlText(editor.window, kIdCompareLabel, T(language, StrCompare));
    SetControlText(editor.window, kIdCompareSameGroup, T(language, StrCompareSameGroup));
    SetControlText(editor.window, kIdCompareFree, T(language, StrCompareFree));
    SetControlText(editor.window, kIdCompareAllGroups, T(language, StrCompareAllGroups));
    SetControlText(editor.window, kIdCompareFilter, T(language, StrCompareFilter));
    FillCombos(editor);
    UpdateWindowTitle(editor);
    LayoutEditor(editor);
    UpdateMmdPanel(editor);
    // The option lists and the range readout follow the language too.
    UpdateCompareUi(editor);
    // A hint that is on screen while the language changes is retranslated.
    ApplyHoverHintText(editor);
    // Repaint the status with the current text under the new language rules.
    SourceState &state = CurrentState(editor);
    if (state.status.empty()) SetStatus(editor, T(language, StrReady), false);
    else {
        bool modeStatus = false;
        for (unsigned previous = 0; previous < 3; ++previous)
            modeStatus = modeStatus || state.status.rfind(T(previous, StrCompareModeHead), 0) == 0;
        if (modeStatus)
            SetStatus(editor, std::wstring(T(language, StrCompareModeHead)) + CompareModeLabel(editor, state.compareMode), false);
        else SetStatus(editor, state.status, state.statusError);
    }
}

// ---------------------------------------------------------------------------
// Control creation.
// ---------------------------------------------------------------------------
void SetEditMargins(const Editor& editor, HWND control) {
    const int margin = editor.Pixels(4);
    SendMessageW(control, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin));
}

HWND MakeControl(Editor &editor, const wchar_t *className, const wchar_t *text, DWORD style, int id) {
    EditorLease construction(editor);construction.RequireSession();
    const bool edit = wcscmp(className, L"EDIT") == 0;
    HWND control = CreateWindowExW(edit ? WS_EX_CLIENTEDGE : 0, className, text,
                                   WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, editor.window,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    construction.RequireSession();
    if (!control) throw std::runtime_error("curve control creation failed");
    if (editor.font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(editor.font), TRUE);
    construction.RequireSession();
    if (edit) {
        SetEditMargins(editor, control);
        construction.RequireSession();
        SendMessageW(control, EM_SETLIMITTEXT, 64, 0);
        construction.RequireSession();
    }
    return control;
}

void ApplyEditorScale(Editor& editor, int dpi, int percent, const RECT* dpiBounds = nullptr) {
    if (editor.systemDpi == dpi && editor.interfacePercent == percent && !dpiBounds) return;
    if (editor.layingOut || editor.refreshingScale) {
        if (dpiBounds) editor.pendingDpiBounds = *dpiBounds;
        editor.scaleRefreshPending = true;
        return;
    }
    EditorLease lease(editor);
    LayoutActivity refresh(editor, editor.refreshingScale);
    const HFONT font = CreateUiFont(dpi, percent);
    if (!font) return;
    using OwnedFont = std::unique_ptr<std::remove_pointer_t<HFONT>, decltype(&DeleteObject)>;
    OwnedFont nextFont(font, DeleteObject);

    // Pixel-space drag origins belong to the previous layout. Retire only
    // those gestures, keeping committed keys, the view and the playhead.
    const HWND capture = GetCapture();
    CancelLayoutDrags(editor);
    if (capture && GetCapture() == capture &&
        (capture == editor.mmd || capture == GetDlgItem(editor.window, 1111))) {
        ReleaseCapture();
        lease.RequireSession();
    }

    editor.systemDpi = dpi;
    editor.interfacePercent = percent;
    const OwnedFont oldFont(std::exchange(editor.font, nextFont.release()), DeleteObject);
    for (HWND child = GetWindow(editor.window, GW_CHILD); child && !editor.windowDestroyed;) {
        const HWND next = GetWindow(child, GW_HWNDNEXT);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        if (editor.windowDestroyed) return;
        wchar_t className[32]{};
        GetClassNameW(child, className, ARRAYSIZE(className));
        if (_wcsicmp(className, L"Edit") == 0) SetEditMargins(editor, child);
        child = next;
    }
    if (editor.windowDestroyed) return;
    TreeView_SetItemHeight(GetDlgItem(editor.window, kIdChannelList), editor.Pixels(23));
    if (editor.windowDestroyed) return;
    if (dpiBounds) {
        SetWindowPos(editor.window, nullptr, dpiBounds->left, dpiBounds->top,
                     dpiBounds->right - dpiBounds->left, dpiBounds->bottom - dpiBounds->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (editor.windowDestroyed) return;
    }

    editor.hoverKey = -1;
    editor.mouseInPlot = false;
    LayoutEditor(editor);
    if (editor.windowDestroyed) return;
    if (const HWND focused = GetFocus(); focused && GetParent(focused) == editor.window)
        RevealLayoutControl(editor, focused);
}

LRESULT CALLBACK StatusBarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
    auto* editor = reinterpret_cast<Editor*>(data);
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, StatusBarProc, id);
    if (editor && CurrentState(*editor).statusError) {
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            curve_editor_theme::PaintErrorBanner(hwnd, dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        if (msg == WM_PRINTCLIENT) {
            curve_editor_theme::PaintErrorBanner(hwnd, reinterpret_cast<HDC>(wp));
            return 0;
        }
        if (msg == WM_ERASEBKGND) return 1;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void CreateControls(Editor &editor) {
    EditorLease construction(editor);
    const unsigned language = editor.session->language;
    // Build only native controls here. Open initializes providers after the
    // outer CreateWindowEx has returned, including its return-hook messages.
    MakeControl(editor,L"BUTTON",TransportCaption(language,false),WS_TABSTOP|BS_PUSHBUTTON,kIdPlay);
    MakeControl(editor,L"BUTTON",L"上一关键帧",WS_TABSTOP|BS_PUSHBUTTON,kIdPreviousKey);
    MakeControl(editor,L"BUTTON",L"上一帧",WS_TABSTOP|BS_PUSHBUTTON,kIdPreviousFrame);
    MakeControl(editor,L"BUTTON",L"下一帧",WS_TABSTOP|BS_PUSHBUTTON,kIdNextFrame);
    MakeControl(editor,L"BUTTON",L"下一关键帧",WS_TABSTOP|BS_PUSHBUTTON,kIdNextKey);
    MakeControl(editor,L"EDIT",L"0",WS_TABSTOP|ES_AUTOHSCROLL|ES_NUMBER,kIdTimelineFrame);
    MakeControl(editor,L"BUTTON",language==0?L"移動":language==1?L"Go":L"跳转",WS_TABSTOP|BS_PUSHBUTTON,kIdSeekFrame);

    // The library lives in both the EXE and MMV.dll. Custom child classes must
    // use their parent's module, not an implicit EXE instance.
    const auto instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(editor.window, GWLP_HINSTANCE));
    MakeControl(editor, L"STATIC", T(language, StrSource), SS_LEFT, kIdSourceLabel);
    MakeControl(editor, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kIdSourceCombo);
    MakeControl(editor, L"BUTTON", T(language, StrReadMotion), WS_TABSTOP | BS_PUSHBUTTON, kIdReadMotion);
    MakeControl(editor, L"BUTTON", T(language, StrWriteMotion), WS_TABSTOP | BS_PUSHBUTTON, kIdWriteMotion);
    MakeControl(editor, L"STATIC", T(language, StrView), SS_LEFT, kIdViewLabel);
    MakeControl(editor, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kIdViewCombo);
    MakeControl(editor, L"STATIC", T(language, StrTool), SS_LEFT, kIdToolLabel);
    MakeControl(editor, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kIdToolCombo);
    MakeControl(editor, L"BUTTON", T(language, StrFitAll), WS_TABSTOP | BS_PUSHBUTTON, kIdFitAll);
    MakeControl(editor, L"BUTTON", T(language, StrFitRange), WS_TABSTOP | BS_PUSHBUTTON, kIdFitRange);
    MakeControl(editor, L"BUTTON", T(language, StrShortcuts), WS_TABSTOP | BS_AUTOCHECKBOX, kIdShortcutToggle);
    MakeControl(editor, L"STATIC", T(language, StrShortcutsText), SS_LEFT, kIdShortcutText);
    MakeControl(editor, L"STATIC", T(language, StrCompare), SS_LEFT, kIdCompareLabel);
    // One segmented control: three touching push-like radio buttons in the
    // visual order same group - free - four groups.  WS_GROUP on the first and
    // on the filter button closes the radio group around the three segments.
    MakeControl(editor, L"BUTTON", T(language, StrCompareSameGroup),
                WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON | BS_PUSHLIKE, kIdCompareSameGroup);
    MakeControl(editor, L"BUTTON", T(language, StrCompareFree),
                WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE, kIdCompareFree);
    MakeControl(editor, L"BUTTON", T(language, StrCompareAllGroups),
                WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE, kIdCompareAllGroups);
    MakeControl(editor, L"BUTTON", T(language, StrCompareFilter), WS_TABSTOP | WS_GROUP | BS_PUSHBUTTON,
                kIdCompareFilter);
    MakeControl(editor, L"STATIC", T(language, StrChannels), SS_LEFT, kIdChannelLabel);
    MakeControl(editor, WC_TREEVIEWW, L"", WS_TABSTOP | WS_VSCROLL | WS_BORDER | WS_CLIPSIBLINGS | TVS_NOHSCROLL | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_CHECKBOXES, kIdChannelList);
    SendMessageW(GetDlgItem(editor.window,kIdChannelList),CCM_SETUNICODEFORMAT,TRUE,0);
    MakeControl(editor,L"STATIC",language==2?L"调整通道栏宽度":language==1?L"Resize channel panel":L"チャンネル欄の幅を変更",SS_NOTIFY,1111);
    SetWindowSubclass(GetDlgItem(editor.window,1111),ChannelSplitterProc,1111,reinterpret_cast<DWORD_PTR>(&editor));
    MakeControl(editor, L"BUTTON", T(language, StrSelectAll), WS_TABSTOP | BS_PUSHBUTTON, kIdChannelAll);
    MakeControl(editor, L"BUTTON", T(language, StrInvertSelection), WS_TABSTOP | BS_PUSHBUTTON, kIdChannelInvert);

    editor.canvas = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10,
                                    editor.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCanvas)), instance, nullptr);
    construction.RequireSession();
    if(!editor.canvas)throw std::runtime_error("curve canvas creation failed");
    SetWindowLongPtrW(editor.canvas, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&editor));
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (gestureHost.attach && gestureHost.owner == editor.owner)
        gestureHost.attach(editor.canvas);
#endif

    MakeControl(editor, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, kIdMiniMode);
    editor.mmd = CreateWindowExW(0, kMmdClass, L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, editor.window,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdMmdPanel)), instance, nullptr);
    construction.RequireSession();
    if(!editor.mmd)throw std::runtime_error("curve MMD panel creation failed");
    SetWindowLongPtrW(editor.mmd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&editor));
    MakeControl(editor, L"STATIC", L"", SS_CENTER|SS_CENTERIMAGE|SS_ENDELLIPSIS, kIdMmdReadout);
    for(int row=0;row<2;++row){
        MakeControl(editor,L"STATIC",L"",SS_LEFT,1100+row*3);
        MakeControl(editor,L"STATIC",L"X",SS_LEFT,1101+row*3);
        MakeControl(editor,L"EDIT",L"",WS_TABSTOP|ES_CENTER|ES_AUTOHSCROLL,kIdMmdX1+row*2);
        MakeControl(editor,L"STATIC",L"Y",SS_LEFT,1102+row*3);
        MakeControl(editor,L"EDIT",L"",WS_TABSTOP|ES_CENTER|ES_AUTOHSCROLL,kIdMmdY1+row*2);
    }

    MakeControl(editor, L"STATIC", T(language, StrKeyFrame), SS_LEFT, kIdFrameLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdFrameEdit);
    MakeControl(editor, L"STATIC", T(language, StrKeyValue), SS_LEFT, kIdValueLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdValueEdit);
    MakeControl(editor, L"STATIC", T(language, StrInterpolation), SS_LEFT, kIdInterpolationLabel);
    MakeControl(editor, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kIdInterpolationCombo);
    MakeControl(editor, L"STATIC", T(language, StrTangent), SS_LEFT, kIdTangentLabel);
    MakeControl(editor, L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, kIdTangentCombo);
    MakeControl(editor, L"STATIC", T(language, StrInSlope), SS_LEFT, kIdInSlopeLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdInSlopeEdit);
    MakeControl(editor, L"STATIC", T(language, StrOutSlope), SS_LEFT, kIdOutSlopeLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdOutSlopeEdit);
    MakeControl(editor, L"STATIC", T(language, StrInWeight), SS_LEFT, kIdInWeightLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdInWeightEdit);
    MakeControl(editor, L"STATIC", T(language, StrOutWeight), SS_LEFT, kIdOutWeightLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdOutWeightEdit);
    MakeControl(editor, L"BUTTON", T(language, StrAddKey), WS_TABSTOP | BS_PUSHBUTTON, kIdAddKey);
    MakeControl(editor, L"BUTTON", T(language, StrDeleteKey), WS_TABSTOP | BS_PUSHBUTTON, kIdDeleteKey);
    MakeControl(editor, L"BUTTON", T(language, StrApply), WS_TABSTOP | BS_PUSHBUTTON, kIdApplyKey);
    MakeControl(editor, L"BUTTON", T(language, StrUndo), WS_TABSTOP | BS_PUSHBUTTON, kIdUndo);
    MakeControl(editor, L"BUTTON", T(language, StrRedo), WS_TABSTOP | BS_PUSHBUTTON, kIdRedo);

    MakeControl(editor, L"STATIC", T(language, StrBakeFirst), SS_LEFT, kIdBakeFirstLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdBakeFirstEdit);
    MakeControl(editor, L"STATIC", T(language, StrBakeLast), SS_LEFT, kIdBakeLastLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdBakeLastEdit);
    MakeControl(editor, L"STATIC", T(language, StrBakeStep), SS_LEFT, kIdBakeStepLabel);
    MakeControl(editor, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, kIdBakeStepEdit);
    MakeControl(editor, L"BUTTON", T(language, StrBakeRun), WS_TABSTOP | BS_PUSHBUTTON, kIdBakeRun);
    MakeControl(editor,L"BUTTON",L"收起斜率与权重",WS_TABSTOP|BS_PUSHBUTTON,1090);
    MakeControl(editor,L"STATIC",L"上下拖动 · Ctrl 精调 · Shift 快调",SS_LEFT,1094);
    MakeControl(editor, L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, kIdHoverHint);
    HWND statusControl = MakeControl(editor, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, kIdStatus);
    SetWindowSubclass(statusControl, StatusBarProc, 0x53544154, reinterpret_cast<DWORD_PTR>(&editor));
    MakeControl(editor, L"STATIC", L"", SS_RIGHT | SS_CENTERIMAGE | SS_ENDELLIPSIS, kIdMouseReadout);

    FillCombos(editor);
}

// ---------------------------------------------------------------------------
// Command dispatch.
// ---------------------------------------------------------------------------
void SelectMiniMode(Editor& editor, bool value) {
    EditorLease lease(editor);
    auto& before=CurrentState(editor);
    if(editor.drag!=Drag::None || editor.mmdDragHandle>=0 || before.valuePanel==value){
        SendDlgItemMessageW(editor.window,kIdMiniMode,CB_SETCURSEL,before.valuePanel?1:0,0);
        return;
    }
    // Native bones store shared 0..127 rates. True value handles belong to
    // the matching free-curve source. Preserve identity by channel ID and time.
    const auto& sources=editor.session->sources;
    if(CurrentSource(editor).id==(value?"bones":"bones.free")){
        const auto counterpart=std::find_if(sources.begin(),sources.end(),[value](const Source& s){
            return s.id==(value?"bones.free":"bones");
        });
        if(counterpart==sources.end()){
            UpdateMmdPanel(editor);
            return;
        }
        std::string id;
        std::vector<int> frames;
        if(const auto* channel=ActiveChannel(editor)){
            id=channel->id;
            for(auto k:before.selection)
                if(k<channel->track.keys.size())frames.push_back(channel->track.keys[k].frame);
        }
        const auto next=std::size_t(counterpart-sources.begin());
        const double start=editor.timeStart,end=editor.timeEnd;
        const double low=editor.valueLow,high=editor.valueHigh;
        const double speedLow=editor.speedLow,speedHigh=editor.speedHigh;
        SwitchSource(editor,next);
        lease.RequireSession();
        if(editor.sourceIndex!=next)return;
        auto& after=CurrentState(editor);
        if(after.valid){
            auto it=std::find_if(after.channels.begin(),after.channels.end(),[&](const Channel& c){return c.id==id;});
            if(it!=after.channels.end()){
                after.active=std::size_t(it-after.channels.begin());
                after.selection.clear();
                for(int frame:frames){
                    const auto& keys=it->track.keys;
                    const auto key=std::lower_bound(keys.begin(),keys.end(),frame,[](const Key& k,int f){return k.frame<f;});
                    if(key!=keys.end()&&key->frame==frame)after.selection.insert(std::size_t(key-keys.begin()));
                }
                if(after.channels.size()==before.channels.size())
                    for(std::size_t i=0;i<after.channels.size();++i)
                        if(after.channels[i].id==before.channels[i].id)after.channels[i].selected=before.channels[i].selected;
                editor.timeStart=start;editor.timeEnd=end;
                editor.valueLow=low;editor.valueHigh=high;
                editor.speedLow=speedLow;editor.speedHigh=speedHigh;
                RefreshEditorsUi(editor);
                SyncSelectionToList(editor);
                UpdateBakeFields(editor);
            }
        }
        SendDlgItemMessageW(editor.window,kIdSourceCombo,CB_SETCURSEL,next,0);
        UpdateWindowTitle(editor);
    } else {
        before.valuePanel=value;
        UpdateMmdPanel(editor);
    }
    UpdateEnabledState(editor);
}

void HandleCommand(Editor &editor, WPARAM wparam) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    const int id = LOWORD(wparam);
    const int code = HIWORD(wparam);
    switch (id) {
    case kIdMiniMode:
        if (code == CBN_SELCHANGE) {
            const auto mode=SendDlgItemMessageW(editor.window,id,CB_GETCURSEL,0,0);
            if(mode==0 || mode==1) SelectMiniMode(editor,mode==1);
        }
        return;
    case kIdSourceCombo:
        if (code == CBN_SELCHANGE) {
            const int selected = static_cast<int>(SendMessageW(GetDlgItem(editor.window, kIdSourceCombo), CB_GETCURSEL, 0, 0));
            if (selected >= 0) SwitchSource(editor, static_cast<std::size_t>(selected));
            UpdateBakeFields(editor);
            UpdateEnabledState(editor);
        }
        return;
    case kIdViewCombo:
        if (code == CBN_SELCHANGE) {
            const int selected = static_cast<int>(SendMessageW(GetDlgItem(editor.window, kIdViewCombo), CB_GETCURSEL, 0, 0));
            if (selected >= 0) editor.viewMode = selected;
            UpdateMmdPanel(editor);
            InvalidateCanvas(editor);
        }
        return;
    case kIdToolCombo:
        if (code == CBN_SELCHANGE) {
            const int selected = static_cast<int>(SendMessageW(GetDlgItem(editor.window, kIdToolCombo), CB_GETCURSEL, 0, 0));
            if (selected >= 0) editor.tool = selected;
        }
        return;
    case kIdInterpolationCombo:
    case kIdTangentCombo:
        if (code == CBN_SELCHANGE) ApplyCurveChoice(editor, id);
        return;
    case kIdChannelList:
        // The list never reaches WM_COMMAND: ChannelListSubclassProc answers its
        // mouse and caret keys itself, because the built-in list box selection
        // would clear the other rows and would not toggle an already shown one.
        return;
    case kIdAddKey: AddKey(editor); return;
    case kIdDeleteKey: DeleteSelectedKeys(editor); return;
    case kIdApplyKey: ApplyKeyFields(editor); return;
    case kIdUndo: UndoOnce(editor); return;
    case kIdRedo: RedoOnce(editor); return;
    case kIdPlay:
        if(editor.session->setPlaying){
            const auto query=QueryIsPlaying(editor);
            if(query.Unavailable())return;
            InvokeTransportWriter(editor,editor.session->setPlaying,!query.value);
        }
        UpdatePlayCaption(editor);return;
    case kIdPreviousFrame: case kIdNextFrame:
        if(editor.session->currentFrame){
            const auto query=QueryCurrentFrame(editor);
            if(query.status!=TransportQueryStatus::Ready||!UsableFrameNumber(query.value))return;
            SeekTimeline(editor,int(std::clamp(std::round(query.value)+(id==kIdNextFrame?1:-1),0.0,double(kMaximumFrame))));
        }
        OnPlayheadTimer(editor);
        return;
    case kIdPreviousKey: case kIdNextKey: SeekAdjacentKey(editor,id==kIdNextKey);return;
    case kIdSeekFrame:{
        long long frame=0;
        if(ParseIntegerText(ControlText(editor.window,kIdTimelineFrame),frame)&&frame>=0&&frame<=kMaximumFrame){SeekTimeline(editor,int(frame));OnPlayheadTimer(editor);}
        return;
    }
    case kIdFitAll: FitAll(editor); return;
    case kIdFitRange: FitRange(editor); return;
    case kIdShortcutToggle:
        if (code == BN_CLICKED) {
            editor.helpExpanded = IsDlgButtonChecked(editor.window, kIdShortcutToggle) == BST_CHECKED;
            LayoutEditor(editor);
        }
        return;
    case kIdCompareSameGroup:
        if (code == BN_CLICKED) ChangeCompareMode(editor, kCompareSameGroup);
        return;
    case kIdCompareAllGroups:
        if (code == BN_CLICKED) ChangeCompareMode(editor, kCompareAllGroups);
        return;
    case kIdCompareFree:
        if (code == BN_CLICKED) ChangeCompareMode(editor, kCompareFree);
        return;
    case kIdCompareFilter:
        if (code == BN_CLICKED) RunCompareFilter(editor);
        return;
    case kIdChannelAll: SelectAllChannels(editor); return;
    case kIdChannelInvert: InvertChannels(editor); return;
    case kIdBakeRun: RunBake(editor); return;
    case kIdReadMotion: RunReadMotion(editor); return;
    case kIdWriteMotion: RunWriteMotion(editor); return;
    default:
        return;
    }
}

// ---------------------------------------------------------------------------
// Window procedures.
// ---------------------------------------------------------------------------
void BufferedPaint(Editor& editor,HWND hwnd,HDC dc,const RECT& dirty,bool miniature,double playhead,
    const PreparedCanvas* prepared=nullptr){
    RECT client{};GetClientRect(hwnd,&client);
    auto& surface=miniature?editor.mmdSurface:editor.canvasSurface;
    if(!surface.Resize(dc,std::max(1L,client.right),std::max(1L,client.bottom))){
        if(miniature)PaintMmd(editor,dc);else PaintCanvas(editor,dc,playhead,*prepared);return;
    }
    const HDC originalDc=surface.dc;
    ScopedDcState dcState(originalDc);
    IntersectClipRect(originalDc,dirty.left,dirty.top,dirty.right,dirty.bottom);
    if(miniature)PaintMmd(editor,originalDc);else PaintCanvas(editor,originalDc,playhead,*prepared);
    BitBlt(dc,dirty.left,dirty.top,dirty.right-dirty.left,dirty.bottom-dirty.top,originalDc,dirty.left,dirty.top,SRCCOPY);
}
enum class InsertionTarget { Curve, ActiveTime };
struct PreparedInsertion {
    InsertionTarget target;
    std::vector<Channel> channels;
    std::string channelId;
    std::set<std::size_t> selection;
    std::size_t index=0;
    int frame=0;
    bool inserted=false;
};

// Insertion owns one complete channel copy for the entire hit-test operation.
// Its sampler is therefore already private: do not copy a std::function at
// every pixel. This does not change the separate painting/sample entry points.
Sample SampleInsertionChannel(Editor& editor,const Channel& channel,double frame,const SamplingView& view){
    EditorLease continuation(editor);Sample result;
    try{
        RequireInsertionView(editor,continuation,view);
        {
            ExternalOperation callback(editor,&Editor::externalCallbackActive);
            result=channel.sample ? channel.sample(channel,frame) : animation_curve::Evaluate(channel.track,frame);
            RequireInsertionView(editor,continuation,view);
        }
        continuation.ReleaseStorage();RequireInsertionView(editor,continuation,view);
    }catch(...){
        continuation.ReleaseStorage();RequireInsertionView(editor,continuation,view);throw;
    }
    if(!std::isfinite(result.value)||(editor.viewMode==1&&!std::isfinite(result.derivative)))
        throw std::runtime_error("invalid insertion sample");
    return result;
}

bool PrepareInsertionPayload(Editor& editor,POINT point,PreparedInsertion& prepared,EditorLease& continuation,
    const SamplingView& view){
    RequireInsertionView(editor,continuation,view);
    prepared.channels=CopyChannels(editor);
    RequireInsertionView(editor,continuation,view);
    const auto& state=CurrentState(editor);
    std::size_t hit=state.active;
    double hitFrame=0;
    const int radius=editor.Pixels(6);
    if (prepared.target == InsertionTarget::ActiveTime) {
        if (hit<prepared.channels.size() && !prepared.channels[hit].selected && !prepared.channels[hit].track.keys.empty()) {
            SetStatus(editor,T(editor.session->language,StrHiddenCurve),true);
            return false;
        }
        // A right click addresses only the active lane and the pointer's time.
        if (hit >= prepared.channels.size() ||
            !XToTime(editor, std::clamp(point.x,editor.plot.left,editor.plot.right), hitFrame)) return false;
    } else {
        std::vector<std::size_t> candidates=ComparedChannels(editor);
        if(ActiveChannelVisible(editor))candidates.insert(candidates.begin(),state.active);
        double best=double(radius*radius)+1;
        hit=prepared.channels.size();
        // Match the visible curve near the pointer, preferring the active curve at
        // intersections. Sampling a small pixel band also works on steep slopes.
        for(const std::size_t c:candidates){
            if(c>=prepared.channels.size())continue;
            const auto& channel=prepared.channels[c];const auto& track=channel.track;
            if(track.keys.empty() || (editor.viewMode==1&&track.discrete))continue;
            for(int x=std::max(int(editor.plot.left),int(point.x)-radius);x<=std::min(int(editor.plot.right),int(point.x)+radius);++x){
                double frame=0,y=0;if(!XToTime(editor,x,frame))continue;
                const Sample value=SampleInsertionChannel(editor,channel,frame,view);
                RequireInsertionView(editor,continuation,view);
                if(!ValueToY(editor,editor.viewMode?value.derivative*kFramesPerSecond:value.value,y)||!std::isfinite(y))continue;
                const double distance=double(x-point.x)*(x-point.x)+(y-point.y)*(y-point.y);
                if(distance+.25<best){best=distance;hitFrame=frame;hit=c;}
            }
        }
        if(hit==prepared.channels.size())return false;
    }
    const Channel& channel=prepared.channels[hit];
    int frame=int(std::clamp(std::round(hitFrame),0.0,double(kMaximumFrame)));
    // Double-clicking a visible key selects it even when zoomed out.
    if (prepared.target == InsertionTarget::Curve) {
        double nearest = radius;
        for (const Key& key : channel.track.keys) {
            double x=0,y=0;
            if (!TimeToX(editor,key.frame,x) || std::abs(x-point.x)>nearest) continue;
            double value = key.value;
            if (editor.viewMode == 1) {
                value = SampleInsertionChannel(editor,channel,key.frame,view).derivative*kFramesPerSecond;
                RequireInsertionView(editor,continuation,view);
            }
            if (!ValueToY(editor,value,y)) continue;
            const double distance = std::hypot(x-point.x,y-point.y);
            if (distance <= nearest) {
                nearest = distance;
                frame = key.frame;
            }
        }
    }
    const auto existing=std::lower_bound(channel.track.keys.begin(),channel.track.keys.end(),frame,
        [](const Key& key,int f){return key.frame<f;});
    prepared.channelId=channel.id;prepared.frame=frame;
    prepared.index=std::size_t(existing-channel.track.keys.begin());
    if(existing==channel.track.keys.end() || existing->frame!=frame){
        std::string error;
        // Native samplers must preserve their own evaluator, including linked
        // lanes. The editor never substitutes their scalar display proxy.
        if(channel.sample || !channel.nativeControls.empty() || !channel.interpolationGroup.empty()){
            std::wstring detail;bool accepted=false;
            const auto& subdivide=CurrentSource(editor).subdivide;
            if(subdivide){
                ExternalOperation callback(editor,&Editor::externalCallbackActive);
                if(!editor.nativeCreateReturned)throw std::logic_error("curve provider entered during native construction");
                // Copy once for this subdivision. Its copy constructor may
                // change the view, so validate before entering the body too.
                auto owned=subdivide;
                RequireInsertionView(editor,continuation,view);
                accepted=owned(prepared.channels,hit,frame,prepared.index,detail);
                RequireInsertionView(editor,continuation,view);
            }
            RequireInsertionView(editor,continuation,view);
            if(!accepted){
                SetStatus(editor,detail.empty()?L"当前来源没有提供原生曲线细分。骨骼可切换到自由曲线。":detail,true);return false;
            }
        }else if(channel.track.keys.empty()){
            Key first{};
            first.frame=frame;
            first.value=channel.base;
            first.interpolation=channel.track.discrete ? Interpolation::Step : Interpolation::Linear;
            prepared.channels[hit].track.keys.push_back(first);
        }else if(animation_curve::InsertPreservingShape(prepared.channels[hit].track,frame,prepared.index,error)!=animation_curve::InsertResult::Inserted){
            SetStatus(editor,L"此位置无法在当前权重限制内保持原曲线，请选择其他帧。",true);return false;
        }
        if(hit>=prepared.channels.size()||prepared.channels[hit].id!=prepared.channelId||
            prepared.index>=prepared.channels[hit].track.keys.size()||
            prepared.channels[hit].track.keys[prepared.index].frame!=frame){
            SetStatus(editor,L"细分结果没有保留目标通道和关键帧，原曲线已保留。",true);return false;
        }
        prepared.inserted=true;
    }
    // The node is prepared before apply accepts anything. Canonical readback
    // may change its numeric index; its existing node can be rekeyed later.
    prepared.selection.insert(prepared.index);return true;
}

bool PrepareInsertion(Editor& editor,POINT point,PreparedInsertion& prepared,const SamplingView& view){
    EditorLease continuation(editor);bool ready=false;
    try{
        RequireInsertionView(editor,continuation,view);
        {
            ExternalOperation operation(editor,&Editor::externalOperationActive);
            ready=PrepareInsertionPayload(editor,point,prepared,continuation,view);
        }
        continuation.ReleaseStorage();RequireInsertionView(editor,continuation,view);return ready;
    }catch(...){
        continuation.ReleaseStorage();RequireInsertionView(editor,continuation,view);throw;
    }
}

void InsertCurveKeyAtPoint(Editor& editor,POINT point,UINT flags,InsertionTarget target) {
    if(editor.externalOperationActive||editor.externalCallbackActive)return;
    EditorLease continuation(editor);PreparedInsertion prepared{target};
    std::optional<SamplingView> inputView;
    bool commitOwnsPreflight=false;
    try{
    CanvasMetrics(editor);
    inputView.emplace(editor);
    if(!OnCanvasPaper(editor,point) || (target==InsertionTarget::Curve && editor.tool==1) ||
       (flags&(MK_CONTROL|MK_SHIFT)) || (GetKeyState(VK_SPACE)&0x8000) || (GetKeyState(VK_MENU)&0x8000))return;
    CancelDrag(editor);RequireInsertionView(editor,continuation,*inputView);
    SetFocus(editor.canvas);RequireInsertionView(editor,continuation,*inputView);
    if(!CurrentState(editor).valid || !CurrentSource(editor).apply)return;
    if(!PrepareInsertion(editor,point,prepared,*inputView)){
        ReleaseChannelPayload(editor,continuation,prepared.channels);
        RequireInsertionView(editor,continuation,*inputView);return;
    }
    if(prepared.inserted){
        // CommitChannels owns the remaining preflight and validates the view
        // again immediately before its writer handoff.
        const std::wstring success=std::wstring(T(editor.session->language,StrAdded))+FormatInteger(prepared.frame);
        commitOwnsPreflight=true;
        if(!CommitChannels(editor,std::move(prepared.channels),success,false,&*inputView))return;
    }else{
        ReleaseChannelPayload(editor,continuation,prepared.channels);
        RequireInsertionView(editor,continuation,*inputView);
        SetStatus(editor,T(editor.session->language,StrFrameSelected)+FormatInteger(prepared.frame),false);
    }
    continuation.RequireCurrent();
    auto& state=CurrentState(editor);
    const auto channel=std::find_if(state.channels.begin(),state.channels.end(),[&](const Channel& value){return value.id==prepared.channelId;});
    if(channel==state.channels.end())return;
    const auto key=std::lower_bound(channel->track.keys.begin(),channel->track.keys.end(),prepared.frame,
        [](const Key& value,int frame){return value.frame<frame;});
    if(key==channel->track.keys.end()||key->frame!=prepared.frame)return;
    auto selected=prepared.selection.extract(prepared.selection.begin());
    selected.value()=std::size_t(key-channel->track.keys.begin());
    state.active=std::size_t(channel-state.channels.begin());state.selection.clear();state.selection.insert(std::move(selected));
    state.keyAnchorChannel=channel->id;state.keyAnchorFrame=prepared.frame;
    editor.mmdFollowPlayhead=false;
    RefreshEditorsUi(editor);
    PublishKeySelection(editor);
    }catch(...){
        ReleaseChannelPayload(editor,continuation,prepared.channels);
        continuation.ReleaseStorage();continuation.RequireCurrent();
        if(inputView&&!commitOwnsPreflight)RequireInsertionView(editor,continuation,*inputView);
        throw;
    }
}

LRESULT CALLBACK CanvasProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto *editor = reinterpret_cast<Editor *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!editor) return DefWindowProcW(hwnd, message, wparam, lparam);
    EditorLease lease(editor);
    try {
    LRESULT constructing=0;if(HandleNativeConstruction(*editor,hwnd,message,wparam,constructing))return constructing;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (RouteCanvasGesture(*editor, message, wparam, lparam)) return 0;
#endif
    if((editor->externalOperationActive||editor->externalCallbackActive)&&
        (message==WM_KEYDOWN||message==WM_SYSKEYDOWN||message==WM_LBUTTONDOWN||
         message==WM_LBUTTONUP||message==WM_LBUTTONDBLCLK||message==WM_MBUTTONDOWN||
         message==WM_MBUTTONUP||message==WM_RBUTTONUP||message==WM_MOUSEMOVE))return 0;
    const auto arrow = [] { return LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW)); };
    const auto sizeAll = [] { return LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_SIZEALL)); };
    const auto hand = [] { return LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_HAND)); };
    switch (message) {
    case WM_PAINT: {
        if(editor->externalCallbackActive){DeferCanvasPaint(*editor,hwnd);NativePaint paint(hwnd);return 0;}
        // Query before BeginPaint, surface Resize/SaveDC, or selecting a font.
        // A provider can retire this window without invalidating a borrowed DC.
        const auto deferredBefore=editor->deferredPaintSerial;
        try{
        const double playhead=DisplayCurrentFrame(*editor);
        const PreparedCanvas prepared=PrepareCanvas(*editor);
        NativePaint paint(hwnd);
        BufferedPaint(*editor,hwnd,paint.dc,paint.paint.rcPaint,false,playhead,&prepared);
        }catch(...){
            if(lease.CurrentSession()&&editor->canvas==hwnd){
                const bool deferred=editor->deferredPaintSerial!=deferredBefore;
                ValidateRect(hwnd,nullptr);
                // A nested paint or geometry retirement may already have
                // flushed its invalidation. Do not erase that replacement work.
                if(deferred){DeferCanvasPaint(*editor,hwnd);FlushDeferredCanvasPaint(*editor);}
            }
            throw;
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PRINTCLIENT: {
        if(editor->externalCallbackActive)return 0;
        // Standard repaint-into-a-DC entry point: the host can composite the
        // canvas and the hidden regression exercises the whole painting path.
        const double playhead=DisplayCurrentFrame(*editor);
        const PreparedCanvas prepared=PrepareCanvas(*editor);
        PaintCanvas(*editor, reinterpret_cast<HDC>(wparam),playhead,prepared);
        return 0;
    }
    case WM_SIZE:
        CanvasMetrics(*editor);
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_LBUTTONDOWN:
        if (editor->drag != Drag::None) return 0;
        editor->mmdFollowPlayhead=false;
        CanvasMouseDown(*editor, static_cast<UINT>(wparam), POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_LBUTTONDBLCLK:
        if (editor->drag != Drag::None) return 0;
        if(!CenterBarAtPoint(*editor,POINT{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)}))
            InsertCurveKeyAtPoint(*editor,POINT{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)},UINT(wparam),InsertionTarget::Curve);
        return 0;
    case WM_MBUTTONDOWN: {
        if (editor->drag != Drag::None) return 0;
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        SetFocus(hwnd);
        CanvasMetrics(*editor);
        editor->savedTimeStart = editor->timeStart;
        editor->savedTimeEnd = editor->timeEnd;
        editor->savedValueLow = editor->valueLow;
        editor->savedValueHigh = editor->valueHigh;
        editor->drag = Drag::MiddlePan;
        editor->dragOrigin = point;
        SetCapture(hwnd);
        return 0;
    }
    case WM_LBUTTONUP:
        if (editor->drag != Drag::None && editor->drag != Drag::MiddlePan)
            CanvasMouseUp(*editor, POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_MBUTTONUP:
        if (editor->drag == Drag::MiddlePan)
            CanvasMouseUp(*editor, POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_RBUTTONUP:
        if (editor->drag == Drag::None && !(wparam & (MK_LBUTTON | MK_MBUTTON)))
            InsertCurveKeyAtPoint(*editor,POINT{GET_X_LPARAM(lparam),GET_Y_LPARAM(lparam)},UINT(wparam),InsertionTarget::ActiveTime);
        return 0;
    case WM_MOUSEMOVE: {
        const POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        TrackMouseLeave(hwnd);
        CanvasMetrics(*editor);
        // The three canvas regions explain themselves separately: the plot
        // area carries the keys and the navigation gestures, the time bar the
        // horizontal range and the value bar the vertical one.
        if (PtInRect(&editor->timeBar, point))
            SetHoverHint(*editor, StrHintTimeBar);
        else if (PtInRect(&editor->valueBar, point))
            SetHoverHint(*editor, StrHintValueBar);
        else if (OnCanvasPaper(*editor, point))
            SetHoverHint(*editor, StrHintCanvas);
        else
            SetHoverHint(*editor, -1);
        CanvasMouseMove(*editor, point);
        UpdateMouseReadout(*editor,point);
        return 0;
    }
    case WM_MOUSELEAVE:
        SetHoverHint(*editor, -1);
        UpdateMouseReadout(*editor,{},false);
        return 0;
    case WM_MOUSEWHEEL: {
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        // A focused canvas also gets wheels outside its bounds. Keep the
        // range and drag origins stable until the pointer is released.
        if (GetCapture() || editor->drag != Drag::None || WindowFromPoint(point) != hwnd) return 0;
        lease.RequireSession();
        if (!ScreenToClient(hwnd, &point)) return 0;
        CanvasMetrics(*editor);
        if (PtInRect(&editor->timeBar, point) || PtInRect(&editor->valueBar, point)) return 0;
        CanvasWheel(*editor, wparam, point);
        UpdateMouseReadout(*editor,point);
        return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if(EditingShortcut(*editor,hwnd,message,wparam,lparam))return 0;
        switch (wparam) {
        case VK_RETURN:
            if(message==WM_KEYDOWN)ApplyFromRegisterShortcut(*editor,lparam);
            return 0;
        case VK_DELETE:
            if(message==WM_KEYDOWN)DeleteFromShortcut(*editor,lparam);
            return 0;
        case VK_TAB:
            // The canvas is a tab stop too, so Tab leaves it towards the next
            // control in the reading order.
            MoveFocusByTab(*editor, hwnd, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
            BarArrowKey(*editor, wparam, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        case VK_SPACE:
            editor->spaceDown = true;
            SetCursor(sizeAll());
            return 0;
        case 'V':
            editor->tool = 0;
            SendMessageW(GetDlgItem(editor->window, kIdToolCombo), CB_SETCURSEL, 0, 0);
            return 0;
        case 'H':
            editor->tool = 1;
            SendMessageW(GetDlgItem(editor->window, kIdToolCombo), CB_SETCURSEL, 1, 0);
            return 0;
        case 'F':
            FitRange(*editor);
            return 0;
        case VK_HOME:
            FitAll(*editor);
            return 0;
        case VK_ESCAPE:
            CancelDrag(*editor);
            InvalidateCanvas(*editor);
            return 0;
        default:
            return 0;
        }
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wparam == VK_SPACE) {
            editor->spaceDown = false;
            SetCursor(arrow());
            return 0;
        }
        return 0;
    case WM_CANCELMODE:
    case WM_CAPTURECHANGED:
        // Losing the capture always clears the transient drag state so the next
        // press cannot continue a stale gesture.
        CancelCanvasDrag(*editor);
        return 0;
    case WM_KILLFOCUS:
        editor->spaceDown = false;
        CancelDrag(*editor);
        InvalidateCanvas(*editor);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            if (editor->tool == 1 || editor->spaceDown) {
                SetCursor(sizeAll());
                return TRUE;
            }
            POINT point = {};
            GetCursorPos(&point);
            ScreenToClient(hwnd, &point);
            if (editor->drag == Drag::Keys || (editor->drag == Drag::None && KeyAtPoint(*editor, point, 6.0) >= 0)) {
                SetCursor(hand());
                return TRUE;
            }
        }
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
    }catch(const RetiredContinuation&){return 0;}
    catch(...){return 0;}
}

LRESULT CALLBACK MmdProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto *editor = reinterpret_cast<Editor *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!editor) return DefWindowProcW(hwnd, message, wparam, lparam);
    EditorLease lease(editor);
    try {
    LRESULT constructing=0;if(HandleNativeConstruction(*editor,hwnd,message,wparam,constructing))return constructing;
    switch (message) {
    case WM_KEYDOWN:
        if(EditingShortcut(*editor,hwnd,message,wparam,lparam))return 0;
        if(wparam==VK_RETURN){ApplyFromRegisterShortcut(*editor,lparam);return 0;}
        if(wparam==VK_ESCAPE && editor->mmdDragHandle>=0){
            ClearMmdDragTarget(*editor);
            if(GetCapture()==hwnd)ReleaseCapture();
            lease.RequireCurrent();
            UpdateMmdPanel(*editor);return 0;
        }
        break;
    case WM_PAINT: {
        if(editor->externalCallbackActive)DeferCanvasPaint(*editor,hwnd);
        NativePaint paint(hwnd);
        if(editor->externalCallbackActive)return 0;
        BufferedPaint(*editor,hwnd,paint.dc,paint.paint.rcPaint,true,std::numeric_limits<double>::quiet_NaN());
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PRINTCLIENT:
        if(editor->externalCallbackActive)return 0;
        PaintMmd(*editor, reinterpret_cast<HDC>(wparam));
        return 0;
    case WM_LBUTTONDOWN:
        MmdMouseDown(*editor, POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_MOUSEMOVE:
        TrackMouseLeave(hwnd);
        SetHoverHint(*editor, StrHintMmdHandles);
        MmdMouseMove(*editor, POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_MOUSELEAVE:
        SetHoverHint(*editor, -1);
        return 0;
    case WM_LBUTTONUP:
        MmdMouseUp(*editor, POINT{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    case WM_CANCELMODE:
        CancelMmdDrag(*editor);
        return 0;
    case WM_CAPTURECHANGED:
        if(editor->mmdDragHandle>=0){
            ClearMmdDragTarget(*editor);
            UpdateMmdPanel(*editor);
        }
        return 0;
    case WM_KILLFOCUS:
        if(editor->mmdDragHandle>=0){
            ClearMmdDragTarget(*editor);
            if(GetCapture()==hwnd)ReleaseCapture();
            lease.RequireCurrent();
            UpdateMmdPanel(*editor);
        }
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
    }catch(const RetiredContinuation&){return 0;}
    catch(...){return 0;}
}

LRESULT HandleHook(Editor &editor, UINT message, WPARAM wparam, LPARAM lparam) {
    if(editor.externalCallbackActive&&(message==WM_APP+396||message==WM_APP+394||
        message==kHookPointForKey||message==kHookPointForFrame||message==kHookBarPoint))return 0;
    switch (message) {
    case WM_APP+397: {
        if(!lparam)return FALSE;
        auto* values=reinterpret_cast<std::uint64_t*>(lparam);const auto& state=CurrentState(editor);
        values[0]=state.undo.size();values[1]=state.redo.size();values[2]=state.externalReadPending;
        values[3]=state.externalReady;values[4]=state.observedHistoryRevision;return TRUE;
    }
    case WM_APP+396: {
        // Read-only sampling evidence for native-host speed regressions.
        if(!lparam)return FALSE;
        const auto& channels=CurrentState(editor).channels;
        const auto index=std::size_t(wparam);if(index>=channels.size())return FALSE;
        auto* values=reinterpret_cast<double*>(lparam);
        const auto& channel=channels[index];
        const auto sample=WithSamplingSlice(editor,[&]{return SampleChannel(editor,channel,values[0]);});
        values[1]=sample.value;values[2]=sample.derivative;return TRUE;
    }
    case WM_APP+394: {
        if(!lparam)return FALSE;
        CanvasMetrics(editor);
        const auto out=WithSamplingSlice(editor,[&]{
        CurveEditorAxisState out{};
        out.plot=editor.plot;out.timeBar=editor.timeBar;out.valueBar=editor.valueBar;
        BarPixels(editor,true,out.timeFirst,out.timeLast);
        BarPixels(editor,false,out.valueFirst,out.valueLast);
        const auto time=TimeBarRange(editor),value=ValueBarRange(editor);
        out.timeLow=time.fullLow;out.timeHigh=time.fullHigh;
        out.valueLow=value.fullLow;out.valueHigh=value.fullHigh;
        out.timeStart=editor.timeStart;out.timeEnd=editor.timeEnd;
        ValueRange(editor,out.viewLow,out.viewHigh);
        out.mouseValid=MouseCoordinates(editor,out.mouseFrame,out.mouseValue);
        out.viewMode=editor.viewMode;
        return out;
        });
        *reinterpret_cast<CurveEditorAxisState*>(lparam)=out;
        return TRUE;
    }
    case kHookPointForKey: {
        CanvasMetrics(editor);
        const POINT point=WithSamplingSlice(editor,[&]{return KeyPoint(editor,static_cast<std::size_t>(wparam));});
        return MAKELPARAM(point.x, point.y);
    }
    case kHookPointForFrame: {
        CanvasMetrics(editor);
        const POINT point=WithSamplingSlice(editor,[&]{
        double value = 0;
        if (Track *track = ActiveTrack(editor))
            value = SampleTrack(editor, *track, static_cast<double>(static_cast<long long>(wparam))).value;
        double x = 0, y = 0;
        if (!TimeToX(editor, static_cast<double>(static_cast<long long>(wparam)), x) || !ValueToY(editor, value, y))
            return POINT{-1,-1};
        return POINT{static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y))};
        });
        return MAKELPARAM(point.x,point.y);
    }
    case kHookMmdControls: {
        ComputeMmdControls(editor);
        if (lparam) {
            auto *out = reinterpret_cast<double *>(lparam);
            for (std::size_t index = 0; index < 4; ++index) out[index] = editor.mmdControls[index];
        }
        return editor.mmdEnabled ? TRUE : FALSE;
    }
    case kHookKeyCount: {
        SourceState &state = CurrentState(editor);
        const long long index = static_cast<long long>(wparam);
        if (index < 0) {
            if (state.channels.empty()) return -1;
            return static_cast<LRESULT>(state.channels[state.active].track.keys.size());
        }
        if (static_cast<std::size_t>(index) >= state.channels.size()) return -1;
        return static_cast<LRESULT>(state.channels[static_cast<std::size_t>(index)].track.keys.size());
    }
    case kHookView: {
        CanvasMetrics(editor);
        if (lparam) {
            auto *out = reinterpret_cast<double *>(lparam);
            out[0] = editor.timeStart;
            out[1] = editor.timeEnd;
            out[2] = editor.valueLow;
            out[3] = editor.valueHigh;
        }
        return static_cast<LRESULT>(editor.viewMode);
    }
    case kHookBarPoint: {
        return WithSamplingSlice(editor,[&]() -> LRESULT {
        // wParam = 1 time bar / 2 value bar, lParam = 0 centre, 1 low end,
        // 2 high end.  Returns the canvas client point of that segment.
        CanvasMetrics(editor);
        const int barKind = static_cast<int>(wparam);
        const int segment = static_cast<int>(lparam);
        if (barKind == 1) {
            RECT inner = editor.timeBar;
            InflateRect(&inner, -editor.Pixels(2), -editor.Pixels(3));
            const BarRange range = TimeBarRange(editor);
            int first = 0, last = 0;
            BarPixels(editor, true, first, last);
            const int left =
                static_cast<int>(std::lround(MapToBar(editor.timeStart, range.fullLow, range.fullHigh, first, last)));
            const int right =
                static_cast<int>(std::lround(MapToBar(editor.timeEnd, range.fullLow, range.fullHigh, first, last)));
            const int x = segment == 0 ? (left + right) / 2 : segment == 1 ? left : right;
            return MAKELPARAM(x, (editor.timeBar.top + editor.timeBar.bottom) / 2);
        }
        if (barKind == 2) {
            int top = 0, bottom = 0;
            ValueBarEdges(editor, top, bottom);
            // Segment 1 is the low-value (bottom) edge, 2 the high-value (top).
            const int y = segment == 0 ? (top + bottom) / 2 : segment == 1 ? bottom : top;
            return MAKELPARAM((editor.valueBar.left + editor.valueBar.right) / 2, y);
        }
        return MAKELPARAM(-1, -1);
        });
    }
    case kHookCompare: {
        // Read-only view of the comparison state; see the header comment for
        // the layout of the int[12] the caller provides.
        const std::vector<std::size_t> compared = ComparedChannels(editor);
        SourceState &state = CurrentState(editor);
        if (lparam) {
            auto *out = reinterpret_cast<int *>(lparam);
            for (int index = 0; index < 12; ++index) out[index] = 0;
            out[0] = state.compareMode;
            out[1] = state.channels.empty() ? -1 : static_cast<int>(std::min(state.active, state.channels.size() - 1));
            out[2] = static_cast<int>(compared.size());
            for (std::size_t position = 0; position < compared.size() && position < 8; ++position)
                out[3 + position] = static_cast<int>(compared[position]);
            int hidden = 0;
            for (const Channel &channel : state.channels) hidden += channel.selected ? 0 : 1;
            out[11] = hidden;
        }
        return static_cast<LRESULT>(state.compareMode);
    }
    case kHookCompareRange: {
        // lParam = double[3] {first, last, source}; source 1 means the selected
        // keys, 2 the range fields and 0 that no span is available at all.
        double first = 0, last = 0;
        int source = kSpanNone;
        const bool available = CompareSpan(editor, first, last, source);
        if (lparam) {
            auto *out = reinterpret_cast<double *>(lparam);
            out[0] = first;
            out[1] = last;
            out[2] = static_cast<double>(source);
        }
        return available ? 1 : 0;
    }
    case kHookChannelVisible: {
        // wParam = channel index: 1 shown, 0 hidden, -1 outside the list.
        SourceState &state = CurrentState(editor);
        const long long index = static_cast<long long>(wparam);
        if (index < 0 || static_cast<std::size_t>(index) >= state.channels.size()) return -1;
        return state.channels[static_cast<std::size_t>(index)].selected ? 1 : 0;
    }
    case kHookHoverHint:
        return static_cast<LRESULT>(HoverHintCode(editor.hoverHint));
    case kHookFocusId: {
        HWND focused = GetFocus();
        if (!focused) return -1;
        for (const int id : kTabOrder) {
            if (GetDlgItem(editor.window, id) == focused) return static_cast<LRESULT>(id);
        }
        return 0;
    }
    case kHookPlayheadState: {
        // lParam = long long[3]: timer running, ticks that passed the
        // visibility gate, and ticks that repainted something.
        if (lparam) {
            auto *out = reinterpret_cast<long long *>(lparam);
            out[0] = editor.playheadTimerRunning ? 1 : 0;
            out[1] = editor.playheadTicks;
            out[2] = editor.playheadInvalidations;
        }
        return 0;
    }
    default:
        return 0;
    }
}

LRESULT DrawChannelMarker(Editor&editor,NMTVCUSTOMDRAW&draw){
    if(draw.nmcd.dwDrawStage==CDDS_PREPAINT)return CDRF_NOTIFYITEMDRAW;
    if(draw.nmcd.dwDrawStage==CDDS_ITEMPREPAINT){
        if(curve_editor_theme::loaded){
            const bool selected=(draw.nmcd.uItemState&CDIS_SELECTED)!=0;
            draw.clrText=curve_editor_theme::text;
            draw.clrTextBk=selected?curve_editor_theme::selection:curve_editor_theme::paper;
            draw.nmcd.uItemState&=~CDIS_SELECTED;
        }
        return CDRF_NOTIFYPOSTPAINT;
    }
    if(draw.nmcd.dwDrawStage!=CDDS_ITEMPOSTPAINT)return CDRF_DODEFAULT;
    HWND tree=draw.nmcd.hdr.hwndFrom;
    HTREEITEM item=reinterpret_cast<HTREEITEM>(draw.nmcd.dwItemSpec);
    // Collections use the first descendant's colour; leaves are exact legends.
    HTREEITEM leaf=item;
    while(leaf&&TreeChannel(tree,leaf)<0)leaf=TreeView_GetChild(tree,leaf);
    const int index=TreeChannel(tree,leaf);
    const auto&state=CurrentState(editor);
    if(index<0||std::size_t(index)>=state.channels.size())return CDRF_DODEFAULT;
    RECT text{};
    if(!TreeView_GetItemRect(tree,item,&text,TRUE))return CDRF_DODEFAULT;
    const int radius=std::max(2,editor.Pixels(3));
    const int x=text.right-editor.Pixels(6),y=(text.top+text.bottom)/2;
    const int saved=SaveDC(draw.nmcd.hdc);
    RECT client{};GetClientRect(tree,&client);
    IntersectClipRect(draw.nmcd.hdc,client.left,client.top,client.right,client.bottom);
    HBRUSH brush=CreateSolidBrush(ChannelColour(state.channels[index]));
    SelectObject(draw.nmcd.hdc,brush);SelectObject(draw.nmcd.hdc,GetStockObject(NULL_PEN));
    Ellipse(draw.nmcd.hdc,x-radius,y-radius,x+radius+1,y+radius+1);
    RestoreDC(draw.nmcd.hdc,saved);DeleteObject(brush);
    return CDRF_DODEFAULT;
}

LRESULT CALLBACK EditorProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    Editor *editor = reinterpret_cast<Editor *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto *create = reinterpret_cast<CREATESTRUCTW *>(lparam);
        editor = static_cast<Editor *>(create->lpCreateParams);
        editor->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(editor));
        return TRUE;
    }
    if (!editor) return DefWindowProcW(hwnd, message, wparam, lparam);

    EditorLease lease(editor);
    try {
    LRESULT constructing=0;if(HandleNativeConstruction(*editor,hwnd,message,wparam,constructing))return constructing;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (editor->Navigating() && message != WM_NCDESTROY &&
        (message < WM_POINTERUPDATE || message > WM_POINTERHWHEEL) &&
        RouteCanvasGesture(*editor, message, wparam, lparam)) return 0;
#endif
    switch (message) {
    case WM_NOTIFY:{
        auto*header=reinterpret_cast<NMHDR*>(lparam);
        if(header&&header->idFrom==kIdChannelList&&header->code==NM_CUSTOMDRAW)
            return DrawChannelMarker(*editor,*reinterpret_cast<NMTVCUSTOMDRAW*>(lparam));
        break;
    }
    case WM_KEYDOWN:
        if(EditingShortcut(*editor,hwnd,message,wparam,lparam))return 0;
        if(wparam==VK_RETURN){ApplyFromRegisterShortcut(*editor,lparam);return 0;}
        break;
    case WM_APP+393: {
        auto* bounds=reinterpret_cast<double*>(lparam);
        Track* track=ActiveTrack(*editor);std::size_t key=ActiveKeyIndex(*editor);
        bounds[0]=0.0001;bounds[1]=0.9999;
        if(track&&key<track->keys.size()){
            if(wparam==kIdInWeightEdit&&key>0)bounds[1]=0.9999-track->keys[key-1].outWeight;
            if(wparam==kIdOutWeightEdit&&key+1<track->keys.size())bounds[1]=0.9999-track->keys[key+1].inWeight;
        }
        bounds[1]=std::max(bounds[0],bounds[1]);return 1;
    }
    case kSourceChangedMessage:
        ProcessSourceChanges(*editor);
        return 0;
    case WM_CREATE:
        editor->systemDpi = ResolveDpi(hwnd);
        editor->interfacePercent = g_interfacePercent;
        editor->font = CreateUiFont(editor->systemDpi, editor->interfacePercent);
        curve_editor_theme::Load(editor->session->theme);
        editor->themeShell = CreateSolidBrush(curve_editor_theme::shell);
        CreateControls(*editor);
        lease.RequireSession();
        curve_editor_theme::Apply(hwnd);
        lease.RequireSession();
        curve_editor_segments::Apply(hwnd);
        lease.RequireSession();
        curve_editor_scrub::Apply(hwnd);
        lease.RequireSession();
        TreeView_SetBkColor(GetDlgItem(hwnd,kIdChannelList),curve_editor_theme::paper);
        TreeView_SetTextColor(GetDlgItem(hwnd,kIdChannelList),curve_editor_theme::text);
        TreeView_SetLineColor(GetDlgItem(hwnd,kIdChannelList),curve_editor_theme::border);
        TreeView_SetItemHeight(GetDlgItem(hwnd,kIdChannelList),editor->Pixels(23));
        InstallTabNavigation(*editor);
        curve_editor_channel_scroll::Attach(GetDlgItem(hwnd,kIdChannelList));
        lease.RequireSession();
        editor->nativeControlsCreated=true;
        return 0;
    case WM_SHOWWINDOW:
        UpdatePlayheadTimer(*editor);
        return 0;
    case WM_TIMER:
        if (wparam == kSourceChangedTimer) {
            ProcessSourceChanges(*editor);
            return 0;
        }
        if (wparam == kPlayheadTimer) {
            OnPlayheadTimer(*editor);
            return 0;
        }
        break;
    case WM_SIZE:
        if (!editor->refreshingScale) {
            CancelLayoutDrags(*editor);
            if (wparam != SIZE_MINIMIZED) LayoutEditor(*editor);
        }
        return 0;
    case WM_CANCELMODE:
        CancelLayoutDrags(*editor);
        return 0;
    case WM_HSCROLL:
    case WM_VSCROLL:
        if (!lparam && editor->interfacePercent > 100) {
            ScrollLayout(*editor, message == WM_HSCROLL ? SB_HORZ : SB_VERT, LOWORD(wparam));
            return 0;
        }
        break;
    case kInterfaceScaleMessage: {
        const auto bounds = std::exchange(editor->pendingDpiBounds, std::nullopt);
        ApplyEditorScale(*editor, ResolveDpi(hwnd), g_interfacePercent, bounds ? &*bounds : nullptr);
        return 0;
    }
    case kDpiChangedMessage:
        if (LOWORD(wparam) >= 48) {
            editor->pendingDpiBounds.reset();
            ApplyEditorScale(*editor, LOWORD(wparam), g_interfacePercent, reinterpret_cast<const RECT*>(lparam));
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto *info = reinterpret_cast<MINMAXINFO *>(lparam);
        const int dpi = editor->systemDpi;
        info->ptMinTrackSize.x = Scale(kMinimumClientWidth, dpi) + Scale(16, dpi);
        info->ptMinTrackSize.y = Scale(kMinimumClientHeight, dpi) + Scale(39, dpi);
        return 0;
    }
    case WM_COMMAND:
        if(editor->externalOperationActive||editor->externalCallbackActive)return 0;
        if(LOWORD(wparam)==1090){editor->advancedExpanded=!editor->advancedExpanded;LayoutEditor(*editor);return 0;}
        HandleCommand(*editor, wparam);
        if(LOWORD(wparam)>=kIdAddKey&&LOWORD(wparam)<=kIdRedo)PublishKeySelection(*editor);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wparam) != WA_INACTIVE) {
            NotifySourceChanged(editor->owner, CurrentSource(*editor).id);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        // Forward a wheel that the parent received to the canvas under the
        // pointer, so navigation works while an edit box holds the focus.
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        HWND target = WindowFromPoint(point);
        if (editor->canvas && (target == editor->canvas || IsChild(editor->canvas, target))) {
            SendMessageW(editor->canvas, WM_MOUSEWHEEL, wparam, lparam);
            return 0;
        }
        break;
    }
    case WM_ERASEBKGND:
    case WM_PRINTCLIENT: {
        RECT client{};GetClientRect(hwnd,&client);
        FillRect(reinterpret_cast<HDC>(wparam),&client,editor->themeShell?editor->themeShell:GetSysColorBrush(COLOR_BTNFACE));
        return 1;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        HWND control = reinterpret_cast<HWND>(lparam);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc,curve_editor_theme::text);
        const bool field=message==WM_CTLCOLOREDIT||message==WM_CTLCOLORLISTBOX;
        SetBkColor(dc,field?curve_editor_theme::paper:curve_editor_theme::shell);
        if (field&&curve_editor_theme::paperBrush)return reinterpret_cast<LRESULT>(curve_editor_theme::paperBrush);
        if (control == GetDlgItem(hwnd, kIdStatus) && CurrentState(*editor).statusError) SetTextColor(dc, curve_editor_theme::errorText);
        // The hover hint is grey helper text, never an error line.
        else if (control == GetDlgItem(hwnd, kIdHoverHint)) SetTextColor(dc, curve_editor_theme::muted);
        return reinterpret_cast<LRESULT>(editor->themeShell?editor->themeShell:GetSysColorBrush(COLOR_BTNFACE));
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if(!editor->nativeControlsCreated){
            // A required child may fail before InstallTabNavigation attaches
            // the tree's ordinary image-list cleanup subclass.
            if(const auto tree=GetDlgItem(hwnd,kIdChannelList)){
                const auto states=TreeView_GetImageList(tree,TVSIL_STATE);
                TreeView_SetImageList(tree,nullptr,TVSIL_STATE);
                if(states)ImageList_Destroy(states);
            }
        }
        break;
    case WM_NCDESTROY: {
        KillTimer(hwnd, kSourceChangedTimer);
        if (editor->playheadTimerRunning) {
            KillTimer(hwnd, kPlayheadTimer);
            editor->playheadTimerRunning = false;
        }
        if (editor->font) DeleteObject(editor->font);
        if (editor->themeShell) DeleteObject(editor->themeShell);
        editor->font=nullptr;editor->themeShell=nullptr;
        {
            std::lock_guard<std::mutex> guard(g_registryMutex);
            g_editors.erase(std::remove(g_editors.begin(), g_editors.end(), editor), g_editors.end());
            if(g_editors.empty())curve_editor_theme::Release();
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        editor->windowDestroyed=true;
        return 0;
    }
    default:
        break;
    }
    if (message >= WM_APP && message <= WM_APP + 400) return HandleHook(*editor, message, wparam, lparam);
    return DefWindowProcW(hwnd, message, wparam, lparam);
    }catch(const RetiredContinuation&){
        // A nested Open may have installed a healthy new session on this very
        // HWND during WM_CREATE. Returning -1 would destroy that replacement.
        return message==WM_CREATE&&editor->windowDestroyed ? -1 : 0;
    }catch(...){return message==WM_CREATE ? -1 : 0;}
}

HINSTANCE ModuleHandleFor(void *address) {
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(address), &module))
        return module;
    return GetModuleHandleW(nullptr);
}

bool RegisterEditorClasses() {
    static std::once_flag once;
    static bool registered = false;
    std::call_once(once, [] {
        const HINSTANCE instance = ModuleHandleFor(reinterpret_cast<void *>(&EditorProc));
        WNDCLASSEXW editorClass = {};
        editorClass.cbSize = sizeof(editorClass);
        editorClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        editorClass.lpfnWndProc = EditorProc;
        editorClass.hInstance = instance;
        editorClass.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        editorClass.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        editorClass.lpszClassName = kEditorClass;
        if (!RegisterClassExW(&editorClass)) return;

        WNDCLASSEXW canvasClass = {};
        canvasClass.cbSize = sizeof(canvasClass);
        canvasClass.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        canvasClass.lpfnWndProc = CanvasProc;
        canvasClass.hInstance = instance;
        canvasClass.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        canvasClass.hbrBackground = nullptr;
        canvasClass.lpszClassName = kCanvasClass;
        if (!RegisterClassExW(&canvasClass)) return;

        WNDCLASSEXW mmdClass = {};
        mmdClass.cbSize = sizeof(mmdClass);
        mmdClass.style = CS_HREDRAW | CS_VREDRAW;
        mmdClass.lpfnWndProc = MmdProc;
        mmdClass.hInstance = instance;
        mmdClass.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        mmdClass.hbrBackground = nullptr;
        mmdClass.lpszClassName = kMmdClass;
        if (!RegisterClassExW(&mmdClass)) return;
        registered = true;
    });
    return registered;
}

Editor *FindEditor(void *owner) {
    std::lock_guard<std::mutex> guard(g_registryMutex);
    for (Editor *editor : g_editors) {
        if (editor->owner == owner) return editor;
    }
    return nullptr;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public entry points.
// ---------------------------------------------------------------------------
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
void SetGestureHost(GestureHost host) noexcept {
    gestureHost = host;
}

bool GestureBounds(HWND canvas, uint32_t source, RECT& paper, uint32_t& dpi) noexcept {
    auto* editor = FindEditor(gestureHost.owner);
    if (!editor || !editor->nativeCreateReturned || editor->canvas != canvas ||
        editor->externalOperationActive || editor->externalCallbackActive || editor->samplingBorrow ||
        editor->drag != Drag::None || editor->mmdDragHandle >= 0 || editor->resizingChannels ||
        editor->layingOut || editor->refreshingScale || !IsWindowVisible(canvas) ||
        !IsWindowEnabled(canvas) || !IsWindowEnabled(editor->window) || IsIconic(editor->window)) return false;
    // In Select mode let Windows promote the pen to the existing precision
    // key/handle path. Pan mode gives the pen a reversible view-only drag.
    if (source == MMS_UI_GESTURE_SOURCE_PEN && editor->tool != 1) return false;
    CanvasMetrics(*editor);
    paper = CanvasPaper(*editor);
    dpi = editor->systemDpi;
    return !IsRectEmpty(&paper) && PlotWidth(*editor) > 0 && PlotHeight(*editor) > 0;
}

bool Navigate(HWND canvas, const MmsUiGestureEventV1& e, uint32_t dpi) noexcept {
    auto* editor = FindEditor(gestureHost.owner);
    if (!editor || editor->canvas != canvas) return false;
    auto& view = *editor;
    auto& nav = view.navigation;
    if (e.phase == MMS_UI_GESTURE_BEGIN) {
        if (nav.sequence) return false;
        nav.sequence = e.sequenceId;
        nav.mode = view.viewMode;
        nav.original.start = view.timeStart;
        nav.original.end = view.timeEnd;
        ValueRange(view, nav.original.low, nav.original.high);
        nav.origin = nav.original;
    }
    if (!nav.sequence || nav.sequence != e.sequenceId) return false;
    if (nav.mode != view.viewMode) { nav = {}; return false; }
    double& low = nav.mode ? view.speedLow : view.valueLow;
    double& high = nav.mode ? view.speedHigh : view.valueHigh;
    if (e.phase == MMS_UI_GESTURE_CANCEL) {
        view.timeStart = nav.original.start; view.timeEnd = nav.original.end;
        low = nav.original.low; high = nav.original.high;
        nav = {};
    } else {
        if (!nav.pair && e.contacts.count == 2) {
            // Rebase at the second finger without losing the pre-drag view
            // for Esc. A touchpad can already have moved on the first frame.
            nav.origin = {view.timeStart, view.timeEnd, low, high};
            const auto* pair = static_cast<const MmsUiContactV1*>(e.contacts.data);
            nav.anchorX = (pair[0].clientPx.x + pair[1].clientPx.x) * .5;
            nav.anchorY = (pair[0].clientPx.y + pair[1].clientPx.y) * .5;
            nav.pair = true;
        }
        if (e.gesture) {
            const auto& origin = nav.origin;
            const double dx = e.translationDip.x * dpi / 96.0, dy = e.translationDip.y * dpi / 96.0;
            const double tx = (nav.anchorX - view.plot.left) / PlotWidth(view);
            const double ty = (view.plot.bottom - nav.anchorY) / PlotHeight(view);
            const double time = origin.end - origin.start, value = origin.high - origin.low;
            // The transform is cumulative. Clamp spans before anchoring so
            // the cursor stays still even when a zoom reaches its limit.
            double width = time, height = value;
            if (e.scale != 1.0) {
                view.timeStart = origin.start;
                view.timeEnd = origin.start + time / e.scale;
                low = origin.low;
                high = origin.low + value / e.scale;
                ClampTimeView(view, view.navigationExtent);
                ClampValueView(view, view.navigationExtent);
                width = view.timeEnd - view.timeStart;
                height = high - low;
            }
            view.timeStart = origin.start + tx * (time - width) - dx * width / PlotWidth(view);
            view.timeEnd = view.timeStart + width;
            low = origin.low + ty * (value - height) + dy * height / PlotHeight(view);
            high = low + height;
            ClampTimeView(view, view.navigationExtent);
            ClampValueView(view, view.navigationExtent);
            view.hoverKey = -1;
        }
        if (e.phase == MMS_UI_GESTURE_END) nav = {};
        if (!e.gesture) return true;
    }
    InvalidateRect(canvas, nullptr, FALSE);
    // Updating the readout sends control messages. Keep the editor leased,
    // and make no further use of its state after that call.
    EditorLease lease(view);
    RefreshMouseReadout(view);
    return true;
}
#endif
bool ReadMmdFallback(const Channel &channel, std::size_t end, std::array<double,4> &out) {
    const auto& keys = channel.track.keys;
    if (end == 0 || end >= keys.size()) return false;
    const auto& rates = channel.mmdFallback;
    const auto at = std::lower_bound(rates.begin(), rates.end(), keys[end].frame,
        [](const MmdRateInterval& rate, int frame) { return rate.last < frame; });
    if (at == rates.end() || at->first != keys[end-1].frame || at->last != keys[end].frame) return false;
    out = at->controls;
    return true;
}
bool ReadChannelControls(const Channel &channel, std::size_t end, std::array<double,4> &out) {
    if (end > 0 && end < channel.track.keys.size() && end < channel.nativeControls.size() &&
        end < channel.controlGeometry.size()) {
        const Key &a = channel.track.keys[end-1], &b = channel.track.keys[end];
        const std::array<double,4> geometry = {a.outWeight, a.outSlope, b.inWeight, b.inSlope};
        if (b.interpolation == Interpolation::Linear && a.value == b.value) {
            out = {42.,42.,85.,85.};
            return true;
        }
        if (b.interpolation == Interpolation::Bezier && geometry == channel.controlGeometry[end]) {
            out = channel.nativeControls[end]; return true;
        }
        return animation_curve::GetMmdControls(channel.track, end, out);
    }
    if (animation_curve::GetMmdControls(channel.track, end, out)) return true;
    if (end == 0 || end >= channel.track.keys.size() || end >= channel.nativeControls.size()) return false;
    out = channel.nativeControls[end];
    return true;
}
bool SetChannelControls(Channel &channel, std::size_t end, const std::array<double,4> &controls, std::string &error) {
    if (end == 0 || end >= channel.track.keys.size()) return false;
    if (channel.track.keys[end].value != channel.track.keys[end-1].value) {
        if (!animation_curve::SetMmdControls(channel.track, end, controls, error)) return false;
    } else {
        Track timing = channel.track;
        for (Key &key : timing.keys) key.value = key.frame;
        if (!animation_curve::SetMmdControls(timing, end, controls, error)) return false;
        channel.track.keys[end-1].outWeight = timing.keys[end-1].outWeight;
        channel.track.keys[end].inWeight = timing.keys[end].inWeight;
        channel.track.keys[end-1].outSlope = channel.track.keys[end].inSlope = 0;
        channel.track.keys[end].interpolation = Interpolation::Bezier;
        channel.track.keys[end-1].tangent = channel.track.keys[end].tangent = animation_curve::Tangent::Free;
    }
    if (!channel.nativeControls.empty() || !channel.mmdFallback.empty()) {
        channel.nativeControls.resize(channel.track.keys.size());
        channel.controlGeometry.resize(channel.track.keys.size());
        channel.nativeControls[end] = controls;
        const Key &a = channel.track.keys[end-1], &b = channel.track.keys[end];
        channel.controlGeometry[end] = {a.outWeight, a.outSlope, b.inWeight, b.inSlope};
    }
    return true;
}
void *Open(void *owner, Session session, bool visible) {
    try {
    INITCOMMONCONTROLSEX common = {};
    common.dwSize = sizeof(common);
    common.dwICC = ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&common);
    GdiPlusToken();
    if (!RegisterEditorClasses()) return nullptr;

    auto nextSession=std::make_shared<Session>(std::move(session));

    if (Editor *existing = FindEditor(owner)) {
        // Only native hooks can reenter Open before the first native call
        // returns. Do not replace a Session on a partially built HWND.
        if(!existing->nativeCreateReturned)return nullptr;
        EditorLease allocation(existing);
        auto nextToken=std::make_shared<char>();
        auto nextStates=std::make_shared<SourceStates>(nextSession->sources.size());
        // Retire gestures while they still belong to the old Session. A
        // transport writer can Open here from a captured ruler drag; clearing
        // it after replacing the Session would instead cancel a new gesture.
        CancelDrag(*existing);
        allocation.RequireCurrent();
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        // A nested Open may defer the router's CANCEL until dispatch ends.
        // Never apply that session's snapshot to its replacement.
        existing->navigation = {};
#endif
        if(GetCapture()==existing->mmd)ReleaseCapture();
        allocation.RequireCurrent();
        // Invalidate continuations belonging to the previous session before
        // replacing callbacks or channel storage under a nested modal loop.
        existing->motionSession = std::move(nextToken);
        existing->samplingBatch=nullptr;
        existing->samplingBorrow=nullptr;
        existing->deferredHandleRestore=DeferredHandleRestore{};
        existing->deferredCanvasPaint=DeferredCanvasPaint{};
        existing->deferredMmdPaint=DeferredCanvasPaint{};
        EditorLease continuation(existing);
        OpenAttempt attempt(*existing);
        existing->externalOperationActive = existing->externalCallbackActive = false;
        existing->transportFrameKnown=existing->transportPlayingKnown=false;
        existing->transportFrame=0;existing->transportPlaying=false;
        existing->playheadFrame=existing->lastPlayheadFrame=std::numeric_limits<double>::quiet_NaN();
        existing->mmdEnabled=false;existing->mmdEndKey=-1;ClearMmdDragTarget(*existing);existing->mmdReason.clear();
        KillTimer(existing->window, kSourceChangedTimer);
        existing->pendingSources.clear();
        {
            // Destroy old providers only after the live containers have been
            // replaced. A final capture release may synchronously Close/Open;
            // it must never reenter assignment of that same live Session (or
            // destruction of the same channel/sample vector).
            auto retiredSession=std::move(existing->session);
            auto retiredStates=std::move(existing->states);
            existing->session=std::move(nextSession);
            existing->sourceIndex=existing->session->initialSource<existing->session->sources.size()
                ? existing->session->initialSource : 0;
            existing->states=std::move(nextStates);
            continuation.PinCurrentStorage();
            attempt.PinCurrentStorage();
            // The allocation lease started on the old version; do not retain
            // its last captures until after a successful Open's final check.
            allocation.ReleaseStorage();
        }
        continuation.RequireSession();
        SetControlText(existing->window,kIdPlay,TransportCaption(existing->session->language,false));
        SetControlText(existing->window,kIdFrameEdit,L"");
        SetControlText(existing->window,kIdValueEdit,L"");
        continuation.RequireSession();
        curve_editor_theme::Load(existing->session->theme);
        if(existing->themeShell)DeleteObject(existing->themeShell);
        existing->themeShell=CreateSolidBrush(curve_editor_theme::shell);
        curve_editor_theme::Apply(existing->window);
        continuation.RequireSession();
        curve_editor_segments::Apply(existing->window);
        continuation.RequireSession();
        existing->channelTreeSource.clear();
        PopulateChannels(*existing);
        continuation.RequireSession();
        ApplyLanguage(*existing);
        continuation.RequireSession();
        ReadAndAdopt(*existing, false);
        continuation.RequireSession();
        // Re-opening an existing window is how the host hands it a new morph,
        // so the initial main channel and the remembered mode are re-read here.
        EnterSource(*existing);
        continuation.RequireSession();
        UpdateBakeFields(*existing);
        continuation.RequireSession();
        SetControlText(existing->window, kIdBakeStepEdit, L"1");
        continuation.RequireSession();
        if (visible) {
            ShowWindow(existing->window, SW_SHOW);
            continuation.RequireSession();
            SetForegroundWindow(existing->window);
            continuation.RequireSession();
        }
        attempt.Complete();
        return existing->window;
    }

    auto prepared = std::make_unique<Editor>();
    auto *editor = prepared.get();
    editor->owner = owner;
    editor->session = std::move(nextSession);
    editor->sourceIndex =
        editor->session->initialSource < editor->session->sources.size() ? editor->session->initialSource : 0;
    editor->states=std::make_shared<SourceStates>(editor->session->sources.size());
    {
        std::lock_guard<std::mutex> guard(g_registryMutex);
        g_editors.push_back(editor);
    }
    prepared.release(); // Registry owns it until WM_NCDESTROY; leases defer delete.
    EditorLease continuation(editor);
    OpenAttempt attempt(*editor);

    const HINSTANCE instance = ModuleHandleFor(reinterpret_cast<void *>(&EditorProc));
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    const DWORD exStyle = WS_EX_CONTROLPARENT;
    const int dpi = ResolveDpi(nullptr);
    HWND window = CreateWindowExW(exStyle, kEditorClass, L"", style, CW_USEDEFAULT, CW_USEDEFAULT,
                                  Scale(kDefaultClientWidth, dpi) + Scale(16, dpi),
                                  Scale(kDefaultClientHeight, dpi) + Scale(39, dpi), static_cast<HWND>(owner), nullptr,
                                  instance, editor);
    if (!window) {
        if(!editor->windowDestroyed){
            std::lock_guard<std::mutex> guard(g_registryMutex);
            g_editors.erase(std::remove(g_editors.begin(), g_editors.end(), editor), g_editors.end());
            editor->windowDestroyed=true;
        }
        return nullptr;
    }
    continuation.RequireSession();
    editor->nativeCreateReturned=true;
    if (editor->interfacePercent != g_interfacePercent) {
        ApplyEditorScale(*editor, ResolveDpi(window), g_interfacePercent);
        continuation.RequireSession();
    }
    ApplyLanguage(*editor);
    continuation.RequireSession();
    ReadAndAdopt(*editor, false);
    continuation.RequireSession();
    UpdateBakeFields(*editor);
    continuation.RequireSession();
    SetControlText(editor->window, kIdBakeStepEdit, L"1");
    continuation.RequireSession();
    LayoutEditor(*editor);
    continuation.RequireSession();
    SetStatus(*editor, T(editor->session->language, StrReady), false);
    continuation.RequireSession();
    UpdatePlayheadTimer(*editor);
    continuation.RequireSession();
    // Keep the original setup order: canonical data and fields are ready
    // before the initial channel/comparison/selection entry callbacks.
    EnterSource(*editor);
    continuation.RequireSession();
    if(!editor->pendingSources.empty()&&!editor->sourceChangePosted)
        editor->sourceChangePosted=PostMessageW(window,kSourceChangedMessage,0,0)!=FALSE;
    if (visible) {
        ShowWindow(window, SW_SHOW);
        continuation.RequireSession();
        SetForegroundWindow(window);
        continuation.RequireSession();
    }
    attempt.Complete();
    return window;
    }catch(const RetiredContinuation&){return nullptr;}
    catch(...){return nullptr;}
}

void CloseOwned(void *owner) {
    std::vector<HWND> windows;
    {
        std::lock_guard<std::mutex> guard(g_registryMutex);
        for (Editor *editor : g_editors) {
            if (editor->owner == owner) windows.push_back(editor->window);
        }
    }
    for (HWND window : windows) {
        if (IsWindow(window)) DestroyWindow(window);
    }
}

std::weak_ptr<void> CaptureWindowSession(void* window) {
    std::lock_guard<std::mutex> guard(g_registryMutex);
    for(const auto* editor:g_editors)if(editor->window==window)return editor->motionSession;
    return {};
}
bool IsWindowSessionCurrent(void* window, const std::weak_ptr<void>& session) {
    std::lock_guard<std::mutex> guard(g_registryMutex);
    for(const auto* editor:g_editors)if(editor->window==window)
        return !session.owner_before(editor->motionSession)&&!editor->motionSession.owner_before(session);
    return false;
}

void RefreshInterfaceScale(int percent) {
    g_interfacePercent = std::clamp(percent, 100, 200);
    const DWORD thread = GetCurrentThreadId();
    std::vector<HWND> windows;
    {
        std::lock_guard<std::mutex> guard(g_registryMutex);
        for (const Editor* editor : g_editors) {
            if (GetWindowThreadProcessId(editor->window, nullptr) == thread)
                windows.push_back(editor->window);
        }
    }
    // Each HWND handles the refresh under its ordinary window lifetime lease.
    for (const HWND window : windows) {
        if (!CaptureWindowSession(window).expired()) SendMessageW(window, kInterfaceScaleMessage, 0, 0);
    }
}

void SetLanguage(void *owner, unsigned language) {
    Editor *editor = FindEditor(owner);
    if (!editor||!editor->nativeCreateReturned) return;
    EditorLease lease(editor);
    try {
    if (language > 2) language = 2;
    editor->session->language = language;
    ApplyLanguage(*editor);
    }catch(const RetiredContinuation&){}
    catch(...){}
}

bool OwnsWindow(void* owner, void* window) {
    Editor* editor = FindEditor(owner);
    const HWND target = static_cast<HWND>(window);
    return editor && target && IsWindow(editor->window) &&
        (target == editor->window || IsChild(editor->window, target));
}

void NotifySourceChanged(void *owner, const std::string &sourceId) {
    Editor *editor = FindEditor(owner);
    if (!editor || !IsWindow(editor->window)) return;
    if (GetWindowThreadProcessId(editor->window, nullptr) != GetCurrentThreadId()) return;
    const auto match = std::find_if(editor->session->sources.begin(), editor->session->sources.end(),
                                   [&](const Source &source) { return source.id == sourceId; });
    if (match == editor->session->sources.end()) return;
    editor->pendingSources.insert(sourceId);
    if (editor->nativeCreateReturned&&!editor->sourceChangePosted)
        editor->sourceChangePosted = PostMessageW(editor->window, kSourceChangedMessage, 0, 0) != FALSE;
}
void NotifyOwnedChanged(void *owner) noexcept {
    try {
        Editor *editor = FindEditor(owner);
        if (!editor) return;
        for (const Source &source : editor->session->sources) NotifySourceChanged(owner, source.id);
    } catch (...) {
        // Native commands also notify from a destructor. A failed allocation
        // may defer the redraw, but must not turn a completed edit into a crash.
        // CheckSourceCurrent verifies the host again before any editor write.
    }
}

void DrawLauncher(void *hdcPointer, int x, int y, int width, int height, bool pressed, bool disabled, bool focused) {
    HDC dc = static_cast<HDC>(hdcPointer);
    if (!dc || width <= 0 || height <= 0) return;
    GdiPlusToken();

    RECT button = {x, y, x + width, y + height};
    DWORD frameState = DFCS_BUTTONPUSH;
    if (pressed) frameState |= DFCS_PUSHED;
    if (disabled) frameState |= DFCS_INACTIVE;
    DrawFrameControl(dc, &button, DFC_BUTTON, frameState);

    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    if (dpi < 48) dpi = 96;
    const int side = std::min(width, height);
    int logical = static_cast<int>(std::lround(side * 96.0 / dpi));
    if (logical < 1) logical = 1;
    const bool regularAsset = logical >= 21;
    int inset;
    if (logical == 18 || logical == 20 || logical == 22 || logical == 24)
        inset = std::max(1, MulDiv(2, dpi, 96));
    else
        inset = std::max(1, (side + 5) / 11);

    if (focused) {
        RECT focusRect = button;
        InflateRect(&focusRect, -inset, -inset);
        if (focusRect.right > focusRect.left && focusRect.bottom > focusRect.top) DrawFocusRect(dc, &focusRect);
    }

    const int offset = pressed ? std::max(1, MulDiv(1, dpi, 96)) : 0;
    const int iconSize = side - 2 * inset;
    const int iconLeft = x + (width - iconSize) / 2 + offset;
    const int iconTop = y + (height - iconSize) / 2 + offset;
    RECT icon = {iconLeft, iconTop, iconLeft + iconSize, iconTop + iconSize};
    const int iconSide = icon.right - icon.left;
    if (iconSide <= 2) return;
    const double viewport = regularAsset ? 20.0 : 14.0;
    const double scale = iconSide / viewport;

    Gdiplus::Graphics graphics(dc);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    const COLORREF colour = GetSysColor(disabled ? COLOR_GRAYTEXT : COLOR_BTNTEXT);
    const Gdiplus::Color penColour(255, GetRValue(colour), GetGValue(colour), GetBValue(colour));
    const auto map = [&](double u, double v) {
        return Gdiplus::PointF(static_cast<Gdiplus::REAL>(icon.left + u * scale),
                               static_cast<Gdiplus::REAL>(icon.top + v * scale));
    };

    Gdiplus::GraphicsPath boxPath;
    const double box = regularAsset ? 18.5 : 12.5;
    const Gdiplus::PointF corners[4] = {map(1.5, 1.5), map(box, 1.5), map(box, box), map(1.5, box)};
    boxPath.AddLine(corners[0], corners[1]);
    boxPath.AddLine(corners[1], corners[2]);
    boxPath.AddLine(corners[2], corners[3]);
    boxPath.CloseFigure();
    Gdiplus::Pen boxPen(penColour, static_cast<Gdiplus::REAL>(1.0 * scale));
    boxPen.SetLineJoin(Gdiplus::LineJoinMiter);
    graphics.DrawPath(&boxPen, &boxPath);

    Gdiplus::GraphicsPath curvePath;
    if (regularAsset) {
        curvePath.AddBezier(map(4.0, 13.5), map(11.5, 13.5), map(8.5, 6.5), map(16.0, 6.5));
    } else {
        curvePath.AddBezier(map(4.0, 9.0), map(7.75, 9.0), map(6.25, 5.0), map(10.0, 5.0));
    }
    Gdiplus::Pen curvePen(penColour, static_cast<Gdiplus::REAL>(1.5 * scale));
    curvePen.SetStartCap(Gdiplus::LineCapRound);
    curvePen.SetEndCap(Gdiplus::LineCapRound);
    graphics.DrawPath(&curvePen, &curvePath);
}

}  // namespace curve_editor
}  // namespace mikumikustudio
