// Floating window for project-wide frame rate scaling.
//
// The window owns the frame-rate controls, the Preview and Apply buttons, the
// report area and the Copy report button; the conversion itself lives in the
// backend declared by frame_rate_correction.hpp.  This file never applies
// anything on its own and never writes a file:
//
//   * Preview parses the two values and calls Prepare.  A successful Prepare
//     stores the Plan and the Report and arms Apply; the report area then shows
//     the summary only, and the project is still untouched.
//   * Apply runs only from the Apply button and only while a plan is stored.  A
//     failed Apply keeps the plan (the user may retry) and shows the message; a
//     successful Apply drops the plan, renders the detailed per-key report,
//     states that the result is in memory only, and then calls RequestSaveAs
//     once so the backend can run the real Save As flow.  No second
//     confirmation is shown and nothing here claims the project was saved.
//   * Editing a conversion option drops the stored plan, clears the report area
//     and disarms Apply.
//   * Close (and the system close button) only closes the window.
//
// Hints are short: one line at the top for the scope and the frame-0 anchor,
// and one line at the bottom saying what Apply does and that same-frame keys
// merge.  The conversion formula is deliberately not shown: a tooltip is the
// only place it would belong, and the comctl32 tooltip in this environment
// implements only the ANSI message set (TTM_ADDTOOLW registers nothing,
// TTM_SETMAXTIPWIDTH answers -1), so it cannot carry Japanese or Chinese text.
// The report carries the numbers that matter instead: the source and current
// frame rate, and for every key its exact frame and the frame it took.
//
// The report area is a scrollable read-only edit holding the whole detail list:
// the UI never trims it and Copy report copies that same complete text.  Only
// the backend may leave entries out, and it says so through
// Report::detailsTruncated and Report::omittedDetailCount, which the report
// prints.  The window is a plain Win32 window created by this module, so it
// needs no host message loop support and no core library beyond MMDApp's inline
// accessors; a background test can compile just this file with a stub backend.
// It uses user32 and gdi32 only.
//
// Layout: every string is measured in all three languages and the window is
// sized once for the widest of them, so switching the UI language never moves a
// control and no language is clipped.  The border between the client edge and
// the content is the drag area (the caption drags as usual).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>

#include "mikumikustudio/frame_rate_correction.hpp"
#include "mikumikustudio/mmd_app.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace mikumikustudio {
namespace frame_rate_correction {
namespace {

// ---------------------------------------------------------------------------
// Control ids (private to this window; the ids are not part of the interface).
// ---------------------------------------------------------------------------
enum : int {
    kIdTabs = 1300,
    kIdOriginalLabel = 1301,
    kIdOriginalEdit,
    kIdCurrentLabel,
    kIdCurrentEdit,
    kIdPreview,
    kIdApply,
    kIdCopy,
    kIdClose,
    kIdReport,
    kIdStatus,
    kIdHint,
    kIdDirectAdjacentFrames,
    // Tab 2: Local percentage scaling controls
    kIdPercentLabel,
    kIdPercentEdit,
    kIdScopeSelected,
    kIdScopeRange,
    kIdRangeStartLabel,
    kIdRangeStartEdit,
    kIdRangeEndLabel,
    kIdRangeEndEdit,
    kIdAnchorLabel,
    kIdAnchorCombo,
    kIdAnchorFrameEdit,
    kIdIncludeBones,
    kIdIncludeMorphs,
    kIdIncludeDisplay,
    kIdAutoRepair,
    kIdTimelinePreview,
};

// ---------------------------------------------------------------------------
// Text.  Language 0 Japanese, 1 English, 2 Chinese - the same order as
// MMDApp::EnglishUI() and the rest of the port.
// ---------------------------------------------------------------------------
struct Text {
    const wchar_t* ja;
    const wchar_t* en;
    const wchar_t* zh;
};

const wchar_t* Tr(unsigned language, const Text& text) {
    return language == 0 ? text.ja : language == 1 ? text.en : text.zh;
}

const Text kTitle{L"キーフレーム拡縮", L"Keyframe scaling", L"关键帧缩放"};
const Text kMenuText{L"キーフレーム拡縮…", L"Keyframe scaling…", L"关键帧缩放…"};
const Text kOriginalLabel{L"元のFPS", L"Original FPS", L"原帧率"};
const Text kCurrentLabel{L"現在のFPS", L"Current FPS", L"现帧率"};
const Text kDirectAdjacentFrames{L"連続フレームを直接切り替える", L"Switch adjacent frames directly",
                                 L"连续帧直接切换"};
const Text kTabFullFps{L"全体フレームレート拡縮", L"Full-project FPS", L"全帧改帧率"};
const Text kTabLocalPercent{L"部分パーセント拡縮", L"Local % scaling", L"局部百分比缩放"};
const Text kPercentLabel{L"拡縮率 (%)", L"Scale (%)", L"缩放百分比 (%)"};
const Text kScopeSelected{L"選択キーフレーム", L"Selected keys", L"当前选中关键帧"};
const Text kScopeRange{L"フレーム範囲", L"Frame range", L"指定帧区间"};
const Text kRangeStartLabel{L"開始", L"Start", L"起始帧"};
const Text kRangeEndLabel{L"終了", L"End", L"结束帧"};
const Text kAnchorLabel{L"拡縮中心", L"Scale center", L"缩放中心"};
const Text kAnchorStart{L"範囲開始フレーム", L"Range start", L"区间起始帧"};
const Text kAnchorZero{L"フレーム 0", L"Frame 0", L"第 0 帧"};
const Text kAnchorEnd{L"範囲終了フレーム", L"Range end", L"区间结束帧"};
const Text kAnchorCustom{L"指定フレーム", L"Custom frame", L"指定中心帧"};
const Text kLegendAnchor{L"拡縮中心", L"Anchor", L"缩放中心"};
const Text kIncludeBones{L"ボーン", L"Bones", L"骨骼"};
const Text kIncludeMorphs{L"モーフ", L"Morphs", L"表情"};
const Text kIncludeDisplay{L"表示・IK・外親", L"Disp/IK/OP", L"显示·IK·外亲"};
const Text kAutoRepair{L"カーブと非整数フレームを自動修復", L"Auto-repair curves & non-integer frames", L"自动修复曲线与非整数帧"};
const Text kTimelineBefore{L"変更前", L"Before", L"原分布"};
const Text kTimelineAfter{L"変更後", L"After", L"缩放后"};
const Text kLegendUnselected{L"未選択", L"Unselected", L"未选帧"};
const Text kLegendMoved{L"移動", L"Moved", L"移动帧"};
const Text kLegendOverwrite{L"上書き", L"Overwrite", L"覆盖"};
const Text kLegendCrossed{L"交差", L"Crossed", L"跨越"};
const Text kLocalHint{L"", L"", L""};
const Text kLocalConverted{
    L"部分拡縮が完了しました（メモリ上に適用済み）。",
    L"Local scaling complete (applied in memory).",
    L"局部缩放完成（已应用于内存）。"};
const Text kBadPercent{
    L"0 より大きく 10000 以下のパーセント値を入力してください（例：125.5）。",
    L"Enter a percentage above 0 and at most 10000 (for example 125.5).",
    L"请输入大于 0 且不超过 10000 的百分比数值（例如 125.5）。"};
const Text kBadRange{
    L"有効な非負の開始・終了フレームを入力してください。",
    L"Enter valid nonnegative start and end frames (start <= end).",
    L"请输入有效的非负起始帧和结束帧（起始帧 ≤ 结束帧）。"};
const Text kBadAnchor{
    L"有効な非負の拡縮中心フレームを入力してください。",
    L"Enter a valid nonnegative anchor frame.",
    L"请输入有效的非负缩放中心帧。"};
const Text kLocalSelectedKeys{L"選択キー", L"Selected keys", L"选中关键帧"};
const Text kLocalUnselectedKeys{L"未選択キー", L"Unselected keys", L"未选关键帧"};
const Text kLocalMovedKeys{L"移動キー", L"Moved keys", L"移动关键帧"};
const Text kLocalOverwritten{L"未選択を上書き", L"Overwrites unselected", L"覆盖未选帧"};
const Text kLocalCrossed{L"未選択を交差", L"Crosses unselected", L"跨越未选帧"};
const Text kLocalMergedSelected{L"選択キー統合", L"Merged selected", L"合并选中键"};
const Text kLocalRepairedCurves{L"修復カーブ", L"Repaired curves", L"修复曲线"};
const Text kLocalOverwriteRow{L"上書き · 元フレーム %d → %d（未選択フレーム %d）",
                              L"Overwrite · frame %d → %d (unselected frame %d)",
                              L"覆盖 · 原帧 %d → %d（未选帧 %d）"};
const Text kLocalCrossedRow{L"交差 · 元フレーム %d → %d（未選択フレーム %d）",
                            L"Crossed · frame %d → %d (unselected frame %d)",
                            L"跨越 · 原帧 %d → %d（未选帧 %d）"};
const Text kLocalMergedRow{L"統合 · 元フレーム %d → %d（グループ先頭 %d）",
                           L"Merged · frame %d → %d (group start %d)",
                           L"合并 · 原帧 %d → %d（组首帧 %d）"};
const Text kLocalRoundedRow{L"整数化 · 元フレーム %d → %d（%ls %ls）",
                            L"Rounded · frame %d → %d (%ls %ls)",
                            L"取整 · 原帧 %d → %d（%ls %ls）"};
const Text kLocalPreviewOk{
    L"プレビュー完了。タイムライン上で衝突・交差を確認できます。",
    L"Preview ready. Check the timeline strip for overwrites and crossings.",
    L"预览完成，可在时间轴对照条中查看覆盖与跨越情况。"};
const Text kPreviewText{L"プレビュー", L"Preview", L"预览"};
const Text kCancelPreviewText{L"プレビュー解除", L"Cancel preview", L"取消预览"};
const Text kApplyText{L"適用", L"Apply", L"应用"};
const Text kCopyText{L"レポートをコピー", L"Copy report", L"复制报告"};
const Text kCloseText{L"閉じる", L"Close", L"关闭"};

// The one line at the bottom, kept deliberately short: what happens after
// Apply, and the one thing about the conversion a user has to know up front.
const Text kHint{
    L"圧縮すると動きが失われる場合があります。適用後はプロジェクトの「名前を付けて保存」を自動で開きます。",
    L"Compression may lose motion detail. Save As opens for the project after applying.",
    L"压缩可能造成动作损失，应用后自动另存为工程。"};

const Text kReady{L"「プレビュー」で変更内容を確認できます。",
                  L"Press Preview to see what the conversion would change.",
                  L"点击预览查看将要发生的改变。"};
const Text kPreviewOk{L"プレビュー完了。まだ何も変更していません。",
                      L"Preview ready. Nothing has been changed yet.",
                      L"预览完成，尚未改动工程。"};
const Text kConverted{
    L"修正が完了しました。「名前を付けて保存」をキャンセルしても修正は取り消されません。",
    L"Correction complete; cancelling Save As does not undo it.",
    L"修正完成；取消另存为不会撤销修正。"};
const Text kBadNumber{L"0 より大きく 1000 以下の数値を入力してください（例：29.97）。",
                      L"Enter a number greater than 0 and at most 1000 (for example 29.97).",
                      L"请输入大于 0 且不超过 1000 的数值（例如 29.97）。"};
const Text kPrepareFailed{L"プレビューに失敗しました。", L"The preview failed.",
                          L"预览失败。"};
const Text kApplyFailed{
    L"適用に失敗しました。プロジェクトは変更されていません。",
    L"The apply failed. The project is unchanged.", L"应用失败，工程未改动。"};
const Text kBadClipboard{L"レポートをコピーできませんでした。",
                         L"The report could not be copied.",
                         L"无法复制报告。"};
const Text kCopied{L"レポートをコピーしました。", L"Report copied.",
                   L"报告已复制。"};
// A report that cannot be built is refused before anything is applied: the
// conversion happens after the text exists, so a failure here leaves the project
// exactly as it was.
const Text kOutOfMemory{
    L"レポートが大きすぎて作成できません（メモリ不足）。今回は何も適用していません。",
    L"The report is too large to build (out of memory); nothing was applied.",
    L"报告过大，内存不足；本次修正未执行。"};
const Text kReportTooLarge{L"レポートが大きすぎて表示できません。",
                           L"The report is too large to display.",
                           L"报告过大，无法显示。"};

const Text kInputKeys{L"入力キー", L"Input keys", L"输入关键帧"};
const Text kOutputKeys{L"出力キー", L"Output keys", L"输出关键帧"};
const Text kInsertedHoldKeys{L"追加したカット保持キー", L"Added camera hold keys", L"新增镜头保持帧"};
const Text kMergeGroups{L"統合グループ", L"Merge groups", L"合并组"};
const Text kMergedKeys{L"統合されたキー", L"Merged keys", L"合并的键"};
const Text kRoundedKeys{L"整数化したキー", L"Rounded keys", L"取整的关键帧"};
const Text kMaxError{L"最大サンプル誤差", L"Max sampled value error",
                     L"最大采样误差"};
const Text kWorstChannel{L"最大誤差のチャンネル",
                         L"Channel with the largest error", L"误差最大的通道"};
const Text kExamined{L"対象", L"Examined", L"检查范围"};
const Text kModels{L"モデル", L"models", L"模型"};
const Text kAccessories{L"アクセサリ", L"accessories", L"附件"};
const Text kMmvTracks{L"MMV トラック", L"MMV tracks", L"MMV 轨道"};
const Text kMeshCaches{L"メッシュキャッシュ", L"mesh caches", L"网格缓存"};

const Text kSummaryOnly{
    L"まだ適用していません。適用すると、丸められたフレームと統合されたキーの詳細を表示します。",
    L"Not applied yet; Apply to see the rounded frames and the merged keys in detail.",
    L"尚未应用；应用后显示取整的帧与被合并的键的明细。"};
const Text kDetailHeader{L"変更の詳細：", L"Change details:", L"变更明细："};
const Text kExactWord{L"正確", L"exact", L"精确"};
// A report row is built as channel + separator + this tail.  The channel is
// deliberately not part of a format string: a long Chinese model name plus a
// tab name plus an FX path can exceed any fixed buffer, and swprintf_s would
// fail (and abort through its invalid parameter handler) on the overflow, so
// only the short numbers are formatted into a fixed-size buffer.
const wchar_t kRowSeparator[] = L" · ";
const Text kRoundedRow{L"丸め · フレーム %d → %d（%ls %ls）",
                       L"Rounded · frame %d → %d (%ls %ls)",
                       L"取整 · 帧 %d → %d（%ls %ls）"};
const Text kMergedRow{
    L"統合 · キー フレーム %d → 統合先 %d（グループ %d–%d、%ls %ls）",
    L"Merged · key frame %d → target %d (group %d–%d, %ls %ls)",
    L"合并 · 原键帧 %d → 目标帧 %d（组 %d–%d，%ls %ls）"};
const Text kBackendCapNote{
    L"バックエンドの上限により %llu 件の詳細が省略されています。",
    L"The backend's budget omitted %llu detail entries.",
    L"后端预算省略了 %llu 条明细。"};
// The report is not a statement about the file: Apply corrects the project in
// memory and then asks for Save As, and the report stays on screen whether the
// user saves or cancels.  It must therefore never assume either outcome.
const Text kReportNote{
    L"このレポートは今回の修正の記録です。保存されたかどうかは「名前を付けて保存」の結果によります。",
    L"This report records the correction; whether it is saved depends on the Save As result.",
    L"本报告记录本次修正；保存状态以另存为结果为准。"};

// ---------------------------------------------------------------------------
// Layout constants.  kPad is both the outer padding and the drag margin.
// ---------------------------------------------------------------------------
constexpr int kPad = 14;
constexpr int kGap = 10;
constexpr int kRowGap = 6;
constexpr int kRowH = 24;
constexpr int kLabelFieldGap = 8;
constexpr int kButtonH = 26;
constexpr int kButtonGap = 8;
constexpr int kButtonPad = 18;
constexpr int kMinInnerW = 460;
constexpr int kReportLines = 12;
// A rate field is a client-edged box (WS_EX_CLIENTEDGE, 2 px per side) with
// kFieldTextMargin pixels of text margin on both sides, plus slack, so the
// number never touches the frame of the box.  kRowH leaves the same room
// vertically for the font plus the edge.
constexpr int kClientEdge = 2;
constexpr int kFieldTextMargin = 4;
constexpr int kFieldPad = 2 * (kClientEdge + kFieldTextMargin) + 12;
constexpr int kLabelPad = 8;

const wchar_t kClassName[] = L"MikuMikuStudioFrameRateCorrection";
const wchar_t kTimelineClassName[] = L"MikuMikuStudioLocalTimelinePreview";

// ---------------------------------------------------------------------------
// Fonts: the port picks the panel family by UI language (see
// src/window/ui_panel_sweep.cpp); the same three keep Latin, kana and han
// legible, and the size comes from the system message font.
// ---------------------------------------------------------------------------
HFONT MakeFont(unsigned language) {
    LOGFONTW font{};
    NONCLIENTMETRICSW metrics{sizeof(NONCLIENTMETRICSW)};
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics,
                             0))
        font = metrics.lfMessageFont;
    if (font.lfHeight == 0) font.lfHeight = -12;
    const wchar_t* face = language == 0   ? L"MS PGothic"
                          : language == 1 ? L"Arial"
                                          : L"Microsoft YaHei UI";
    wcscpy_s(font.lfFaceName, face);
    font.lfCharSet = DEFAULT_CHARSET;
    font.lfQuality = CLEARTYPE_QUALITY;
    font.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
    return CreateFontIndirectW(&font);
}

void ApplyFont(HWND window, HFONT font) {
    if (font == nullptr) return;
    for (HWND child = GetWindow(window, GW_CHILD); child != nullptr;
         child = GetWindow(child, GW_HWNDNEXT))
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
}

// Text padding inside the two rate fields, on top of their client edge.  It is
// applied again after every font change, because setting the font makes the
// control recompute its own margins.
void ApplyFieldMargins(HWND window) {
    for (const int id : {kIdOriginalEdit, kIdCurrentEdit, kIdPercentEdit,
                         kIdRangeStartEdit, kIdRangeEndEdit, kIdAnchorFrameEdit}) {
        HWND ctrl = GetDlgItem(window, id);
        if (ctrl != nullptr)
            SendMessageW(ctrl, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                         MAKELPARAM(kFieldTextMargin, kFieldTextMargin));
    }
}

// ---------------------------------------------------------------------------
// Numbers.  "29.97" must survive the round trip; a trailing unit, a comma or a
// non-finite value is refused before the backend is ever called.
// ---------------------------------------------------------------------------
bool ParseRate(const std::wstring& text, double& out) {
    const std::size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return false;
    const std::size_t last = text.find_last_not_of(L" \t\r\n");
    const std::wstring body = text.substr(first, last - first + 1);
    if (body.empty() || body.size() > 32) return false;
    wchar_t* end = nullptr;
    const double value = std::wcstod(body.c_str(), &end);
    if (end == nullptr || *end != L'\0') return false;
    if (!std::isfinite(value) || value <= 0.0 || value > 1000.0) return false;
    out = value;
    return true;
}

bool ParsePercent(const std::wstring& text, double& out) {
    const std::size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return false;
    const std::size_t last = text.find_last_not_of(L" \t\r\n");
    const std::wstring body = text.substr(first, last - first + 1);
    if (body.empty() || body.size() > 32) return false;
    wchar_t* end = nullptr;
    const double value = std::wcstod(body.c_str(), &end);
    if (end == nullptr || *end != L'\0') return false;
    if (!std::isfinite(value) || value <= 0.0 || value > 10000.0) return false;
    out = value;
    return true;
}

bool ParseNonNegativeInt(const std::wstring& text, std::int32_t& out) {
    const std::size_t first = text.find_first_not_of(L" \t\r\n");
    if (first == std::wstring::npos) return false;
    const std::size_t last = text.find_last_not_of(L" \t\r\n");
    const std::wstring body = text.substr(first, last - first + 1);
    if (body.empty() || body.size() > 16) return false;
    wchar_t* end = nullptr;
    const long long value = std::wcstoll(body.c_str(), &end, 10);
    if (end == nullptr || *end != L'\0') return false;
    if (value < 0 || value > 10000000) return false;
    out = static_cast<std::int32_t>(value);
    return true;
}

std::wstring FormatRate(double value) {
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.10g", value);
    return buffer;
}

std::wstring FormatNumber(double value) {
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.6g", value);
    return buffer;
}

std::wstring ControlText(HWND control) {
    if (control == nullptr) return std::wstring();
    const int length = GetWindowTextLengthW(control);
    if (length <= 0) return std::wstring();
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    const int got = GetWindowTextW(control, text.data(), length + 1);
    text.resize(got > 0 ? static_cast<std::size_t>(got) : 0u);
    return text;
}

// ---------------------------------------------------------------------------
// Report text.
// ---------------------------------------------------------------------------
std::wstring SummaryText(unsigned language, const Rates& rates,
                         const Report& report) {
    const auto number = [](std::uint64_t value) {
        return static_cast<unsigned long long>(value);
    };
    wchar_t line[512]{};
    std::wstring text;
    swprintf_s(line, L"%ls %s \u2192 %ls %s", Tr(language, kOriginalLabel),
               FormatRate(rates.originalFPS).c_str(),
               Tr(language, kCurrentLabel),
               FormatRate(rates.currentFPS).c_str());
    text += line;
    text += L"\r\n";
    swprintf_s(line, L"%ls %llu \u2192 %ls %llu", Tr(language, kInputKeys),
               number(report.inputKeys), Tr(language, kOutputKeys),
               number(report.outputKeys));
    text += line;
    text += L"\r\n";
    if (report.insertedHoldKeys != 0) {
        swprintf_s(line, L"%ls %llu", Tr(language, kInsertedHoldKeys),
                   number(report.insertedHoldKeys));
        text += line;
        text += L"\r\n";
    }
    swprintf_s(line, L"%ls %llu / %ls %llu", Tr(language, kMergeGroups),
               number(report.mergeGroups), Tr(language, kMergedKeys),
               number(report.mergedKeys));
    text += line;
    text += L"\r\n";
    swprintf_s(line, L"%ls %llu", Tr(language, kRoundedKeys),
               number(report.roundedKeys));
    text += line;
    text += L"\r\n";
    swprintf_s(line, L"%ls %s", Tr(language, kMaxError),
               FormatNumber(report.maxSampledValueError).c_str());
    text += line;
    if (!report.worstChannel.empty()) {
        text += L" \u00b7 ";
        text += Tr(language, kWorstChannel);
        text += L": ";
        text += report.worstChannel;
    }
    text += L"\r\n";
    swprintf_s(line, L"%ls %ls %llu \u00b7 %ls %llu \u00b7 %ls %llu \u00b7 %ls %llu",
               Tr(language, kExamined), Tr(language, kModels),
               number(report.models), Tr(language, kAccessories),
               number(report.accessories), Tr(language, kMmvTracks),
               number(report.mmvTracks), Tr(language, kMeshCaches),
               number(report.meshCaches));
    text += line;
    text += L"\r\n";
    return text;
}

std::wstring ChangeRow(unsigned language, const FrameChange& change) {
    // Only the numbers go into the fixed buffer, and the channel is appended by
    // concatenation, so a channel of any length survives intact.
    wchar_t tail[256]{};
    if (change.kind == FrameChange::ChangeKind::Merged)
        swprintf_s(tail, Tr(language, kMergedRow), change.originalFrame,
                   change.newFrame, change.mergeFirstFrame,
                   change.mergeLastFrame, Tr(language, kExactWord),
                   FormatNumber(change.exactFrame).c_str());
    else
        swprintf_s(tail, Tr(language, kRoundedRow), change.originalFrame,
                   change.newFrame, Tr(language, kExactWord),
                   FormatNumber(change.exactFrame).c_str());
    std::wstring row = change.channel;
    row += kRowSeparator;
    row += tail;
    return row;
}

// The summary alone, as Preview shows it.
std::wstring PreviewText(unsigned language, const Rates& rates,
                         const Report& report) {
    std::wstring text = SummaryText(language, rates, report);
    text += Tr(language, kSummaryOnly);
    return text;
}

// The whole thing, as a successful Apply shows it: every rounded key and every
// key that lost its own slot, what the backend's budget left out, and an
// explicit reminder that nothing has been written to a file yet.  The list is
// never trimmed here: the report area scrolls, and Copy report copies exactly
// this text.
std::wstring DetailText(unsigned language, const Rates& rates,
                        const Report& report) {
    std::wstring text = SummaryText(language, rates, report);
    text += Tr(language, kDetailHeader);
    text += L"\r\n";
    wchar_t line[512]{};
    for (const FrameChange& change : report.changes) {
        text += ChangeRow(language, change);
        text += L"\r\n";
    }
    if (report.detailsTruncated) {
        swprintf_s(line, Tr(language, kBackendCapNote),
                   static_cast<unsigned long long>(report.omittedDetailCount));
        text += line;
        text += L"\r\n";
    }
    text += Tr(language, kReportNote);
    return text;
}

enum class StatusKind {
    Ready,
    PreviewOk,
    LocalPreviewOk,
    Converted,
    LocalConverted,
    Copied,
    CopyFailed,
    BadNumber,
    BadPercent,
    BadRange,
    BadAnchor,
    PrepareFailed,
    ApplyFailed,
    OutOfMemory,
    Backend,  // the message the backend returned, shown verbatim
};

std::wstring StatusText(const std::wstring& backendMessage,
                        StatusKind status, unsigned language) {
    switch (status) {
        case StatusKind::Ready: return Tr(language, kReady);
        case StatusKind::PreviewOk: return Tr(language, kPreviewOk);
        case StatusKind::LocalPreviewOk: return Tr(language, kLocalPreviewOk);
        case StatusKind::Converted: return Tr(language, kConverted);
        case StatusKind::LocalConverted: return Tr(language, kLocalConverted);
        case StatusKind::Copied: return Tr(language, kCopied);
        case StatusKind::CopyFailed: return Tr(language, kBadClipboard);
        case StatusKind::BadNumber: return Tr(language, kBadNumber);
        case StatusKind::BadPercent: return Tr(language, kBadPercent);
        case StatusKind::BadRange: return Tr(language, kBadRange);
        case StatusKind::BadAnchor: return Tr(language, kBadAnchor);
        case StatusKind::PrepareFailed: return Tr(language, kPrepareFailed);
        case StatusKind::ApplyFailed: return Tr(language, kApplyFailed);
        case StatusKind::OutOfMemory: return Tr(language, kOutOfMemory);
        default: return backendMessage;
    }
}

std::wstring LocalSummaryText(unsigned language, const LocalScaleReport& report) {
    const auto num = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    wchar_t line[512]{};
    std::wstring text;
    swprintf_s(line, L"%ls %s%% · %d–%d → %d–%d",
               Tr(language, kPercentLabel), FormatNumber(report.percent).c_str(),
               report.sourceStart, report.sourceEnd,
               report.resultStart, report.resultEnd);
    text += line;
    text += L"\r\n";
    swprintf_s(line, L"%ls %llu · %ls %llu · %ls %llu",
               Tr(language, kLocalSelectedKeys), num(report.selectedKeys),
               Tr(language, kLocalUnselectedKeys), num(report.unselectedKeys),
               Tr(language, kLocalMovedKeys), num(report.movedKeys));
    text += line;
    text += L"\r\n";
    swprintf_s(line, L"%ls %llu · %ls %llu · %ls %llu",
               Tr(language, kLocalOverwritten), num(report.overwrittenUnselectedKeys),
               Tr(language, kLocalCrossed), num(report.crossedUnselectedKeys),
               Tr(language, kLocalMergedSelected), num(report.mergedSelectedKeys));
    text += line;
    text += L"\r\n";
    swprintf_s(line, L"%ls %llu · %ls %llu",
               Tr(language, kRoundedKeys), num(report.roundedKeys),
               Tr(language, kLocalRepairedCurves), num(report.repairedCurves));
    text += line;
    text += L"\r\n";
    return text;
}

std::wstring LocalDetailText(unsigned language, const LocalScaleReport& report) {
    std::wstring text = LocalSummaryText(language, report);
    if (!report.conflicts.empty()) {
        text += Tr(language, kDetailHeader);
        text += L"\r\n";
        wchar_t tail[256]{};
        for (const auto& c : report.conflicts) {
            if (c.kind == LocalConflict::Kind::OverwriteUnselected)
                swprintf_s(tail, Tr(language, kLocalOverwriteRow),
                           c.originalFrame, c.newFrame, c.otherFrame);
            else if (c.kind == LocalConflict::Kind::CrossedUnselected)
                swprintf_s(tail, Tr(language, kLocalCrossedRow),
                           c.originalFrame, c.newFrame, c.otherFrame);
            else if (c.kind == LocalConflict::Kind::MergedSelected)
                swprintf_s(tail, Tr(language, kLocalMergedRow),
                           c.originalFrame, c.newFrame, c.otherFrame);
            else
                swprintf_s(tail, Tr(language, kLocalRoundedRow),
                           c.originalFrame, c.newFrame, Tr(language, kExactWord),
                           FormatNumber(c.exactFrame).c_str());
            text += c.channel;
            text += kRowSeparator;
            text += tail;
            text += L"\r\n";
        }
    }
    return text;
}

bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    bool copied = false;
    if (EmptyClipboard()) {
        const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory != nullptr) {
            void* target = GlobalLock(memory);
            if (target != nullptr) {
                std::memcpy(target, text.c_str(), bytes);
                GlobalUnlock(memory);
                // The clipboard owns the block once this succeeds.
                copied = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
                if (!copied) GlobalFree(memory);
            } else {
                GlobalFree(memory);
            }
        }
    }
    CloseClipboard();
    return copied;
}

// ---------------------------------------------------------------------------
// Window metrics, measured once for the widest language.
// ---------------------------------------------------------------------------
struct Metric {
    int clientW = 0;
    int clientH0 = 0;
    int clientH1 = 0;
    RECT tabs{};
    // Tab 0: full-project FPS
    RECT originalLabel{};
    RECT originalEdit{};
    RECT currentLabel{};
    RECT currentEdit{};
    RECT directAdjacentFrames{};
    // Tab 1: local percentage scaling
    RECT percentLabel{};
    RECT percentEdit{};
    RECT scopeSelected{};
    RECT scopeRange{};
    RECT rangeStartLabel{};
    RECT rangeStartEdit{};
    RECT rangeEndLabel{};
    RECT rangeEndEdit{};
    RECT anchorLabel{};
    RECT anchorCombo{};
    RECT anchorFrameEdit{};
    RECT includeBones{};
    RECT includeMorphs{};
    RECT includeDisplay{};
    RECT autoRepair{};
    RECT timelinePreview{};
    // Shared controls (Tab 0 & Tab 1 positions)
    RECT preview0{}, apply0{}, copy0{}, close0{}, report0{}, status0{};
    RECT preview1{}, apply1{}, copy1{}, close1{}, report1{}, status1{};
    RECT hint{};
};

int TextWidth(HDC dc, const wchar_t* text) {
    SIZE size{};
    GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
    return size.cx;
}

int WrappedHeight(HDC dc, const wchar_t* text, int width) {
    RECT rect{0, 0, width, 0};
    DrawTextW(dc, text, -1, &rect, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    return rect.bottom - rect.top;
}

int ButtonWidth(HDC dc, unsigned language, const Text& text) {
    return TextWidth(dc, Tr(language, text)) + 2 * kButtonPad;
}

Metric ComputeMetric() {
    Metric metric;
    HDC dc = GetDC(nullptr);
    int labelW = 0, fieldW = 64, buttonRowW = 0, lineH = 16, wordH = 0;
    int previewW = 0, applyW = 0, copyW = 0, closeW = 0;
    int directAdjacentW = 0;
    // Dynamic Tab 1 widths across all 3 languages so nothing ever clips.
    int pctLabelW = 0, scopeSelW = 0, scopeRngW = 0, startLblW = 0, endLblW = 0;
    int anchorLblW = 0, anchorComboW = 0;
    int bonesW = 0, morphsW = 0, dispW = 0, repairW = 0;
    const int checkPadding = GetSystemMetrics(SM_CXMENUCHECK) + 12;
    const int comboPadding = GetSystemMetrics(SM_CXVSCROLL) + 22;
    for (unsigned language = 0; language < 3; ++language) {
        HFONT font = MakeFont(language);
        HGDIOBJ previous = SelectObject(dc, font);
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        lineH = std::max<int>(lineH, tm.tmHeight + 2);
        labelW = std::max(labelW, TextWidth(dc, Tr(language, kOriginalLabel)));
        labelW = std::max(labelW, TextWidth(dc, Tr(language, kCurrentLabel)));
        fieldW = std::max(fieldW, TextWidth(dc, L"1000") + kFieldPad);
        directAdjacentW = std::max(directAdjacentW,
            TextWidth(dc, Tr(language, kDirectAdjacentFrames)) + checkPadding);
        pctLabelW = std::max(pctLabelW, TextWidth(dc, Tr(language, kPercentLabel)));
        scopeSelW = std::max(scopeSelW, TextWidth(dc, Tr(language, kScopeSelected)) + checkPadding);
        scopeRngW = std::max(scopeRngW, TextWidth(dc, Tr(language, kScopeRange)) + checkPadding);
        startLblW = std::max(startLblW, TextWidth(dc, Tr(language, kRangeStartLabel)));
        endLblW = std::max(endLblW, TextWidth(dc, Tr(language, kRangeEndLabel)));
        anchorLblW = std::max(anchorLblW, TextWidth(dc, Tr(language, kAnchorLabel)));
        for (const Text* t : {&kAnchorStart, &kAnchorZero, &kAnchorEnd, &kAnchorCustom})
            anchorComboW = std::max(anchorComboW, TextWidth(dc, Tr(language, *t)) + comboPadding);
        bonesW = std::max(bonesW, TextWidth(dc, Tr(language, kIncludeBones)) + checkPadding);
        morphsW = std::max(morphsW, TextWidth(dc, Tr(language, kIncludeMorphs)) + checkPadding);
        dispW = std::max(dispW, TextWidth(dc, Tr(language, kIncludeDisplay)) + checkPadding);
        repairW = std::max(repairW, TextWidth(dc, Tr(language, kAutoRepair)) + checkPadding);
        previewW = std::max(previewW, std::max(ButtonWidth(dc, language, kPreviewText),
                                               ButtonWidth(dc, language, kCancelPreviewText)));
        applyW = std::max(applyW, ButtonWidth(dc, language, kApplyText));
        copyW = std::max(copyW, ButtonWidth(dc, language, kCopyText));
        closeW = std::max(closeW, ButtonWidth(dc, language, kCloseText));
        buttonRowW = std::max(buttonRowW, previewW + applyW + copyW + closeW +
                                               3 * kButtonGap);
        SelectObject(dc, previous);
        DeleteObject(font);
    }
    const int pctEditW = 64;
    const int frameEditW = 58;
    const int row1W = pctLabelW + 6 + pctEditW + kGap + scopeSelW + 6 + scopeRngW + 8 +
                      startLblW + 4 + frameEditW + 8 + endLblW + 4 + frameEditW;
    const int row2W = anchorLblW + 6 + anchorComboW + 6 + frameEditW;
    const int row3W = bonesW + 8 + morphsW + 8 + dispW + 10 + repairW;
    const int labelColumn = labelW + kLabelPad;
    const int fieldsW = labelColumn + kLabelFieldGap + fieldW;
    const int innerW = std::max({580, row1W, row2W, row3W, fieldsW + kGap + directAdjacentW, buttonRowW});
    for (unsigned language = 0; language < 3; ++language) {
        HFONT font = MakeFont(language);
        HGDIOBJ previous = SelectObject(dc, font);
        wordH = std::max(wordH, WrappedHeight(dc, Tr(language, kHint), innerW));
        wordH = std::max(wordH, WrappedHeight(dc, Tr(language, kLocalHint), innerW));
        SelectObject(dc, previous);
        DeleteObject(font);
    }
    ReleaseDC(nullptr, dc);
    const int tabBarH = 26;
    const int timelineH = 78;
    const int localAreaH = kRowH * 4 + kRowGap * 3 + timelineH + kGap;
    const int reportH = 9 * lineH;
    const int statusH = lineH + 6;
    int y = kPad;
    metric.tabs = {kPad, y, kPad + innerW, y + tabBarH};
    const int bodyTop = y + tabBarH + kGap;

    // Tab 0 layout (full-project FPS)
    int ty = bodyTop;
    metric.originalLabel = {kPad, ty + 2, kPad + labelColumn, ty + kRowH};
    metric.originalEdit = {kPad + labelColumn + kLabelFieldGap, ty,
                           kPad + labelColumn + kLabelFieldGap + fieldW, ty + kRowH};
    ty += kRowH + kRowGap;
    metric.currentLabel = {kPad, ty + 2, kPad + labelColumn, ty + kRowH};
    metric.currentEdit = {kPad + labelColumn + kLabelFieldGap, ty,
                          kPad + labelColumn + kLabelFieldGap + fieldW, ty + kRowH};
    const int optionX = kPad + fieldsW + kGap;
    metric.directAdjacentFrames = {optionX, ty, optionX + directAdjacentW, ty + kRowH};

    // Tab 1 layout (local % scaling) - dynamically measured across all 3 languages
    int ly = bodyTop;
    int lx = kPad;
    metric.percentLabel = {lx, ly + 2, lx + pctLabelW + 4, ly + kRowH}; lx += pctLabelW + 6;
    metric.percentEdit = {lx, ly, lx + pctEditW, ly + kRowH}; lx += pctEditW + kGap;
    metric.scopeSelected = {lx, ly, lx + scopeSelW, ly + kRowH}; lx += scopeSelW + 6;
    metric.scopeRange = {lx, ly, lx + scopeRngW, ly + kRowH}; lx += scopeRngW + 8;
    metric.rangeStartLabel = {lx, ly + 2, lx + startLblW + 2, ly + kRowH}; lx += startLblW + 4;
    metric.rangeStartEdit = {lx, ly, lx + frameEditW, ly + kRowH}; lx += frameEditW + 8;
    metric.rangeEndLabel = {lx, ly + 2, lx + endLblW + 2, ly + kRowH}; lx += endLblW + 4;
    metric.rangeEndEdit = {lx, ly, std::max(lx + frameEditW, kPad + innerW), ly + kRowH};
    ly += kRowH + kRowGap;

    lx = kPad;
    metric.anchorLabel = {lx, ly + 2, lx + anchorLblW + 4, ly + kRowH}; lx += anchorLblW + 6;
    metric.anchorCombo = {lx, ly, lx + anchorComboW, ly + 120}; lx += anchorComboW + 6;
    metric.anchorFrameEdit = {lx, ly, lx + frameEditW, ly + kRowH};
    ly += kRowH + kRowGap;

    lx = kPad;
    metric.includeBones = {lx, ly, lx + bonesW, ly + kRowH}; lx += bonesW + 8;
    metric.includeMorphs = {lx, ly, lx + morphsW, ly + kRowH}; lx += morphsW + 8;
    metric.includeDisplay = {lx, ly, lx + dispW, ly + kRowH}; lx += dispW + 10;
    metric.autoRepair = {lx, ly, kPad + innerW, ly + kRowH};
    ly += kRowH + kRowGap;

    metric.timelinePreview = {kPad, ly, kPad + innerW, ly + timelineH};

    // Shared controls below Tab 0 (compact, no wasted gap)
    int y0 = bodyTop + kRowH * 2 + kRowGap + kGap;
    int x = kPad;
    metric.preview0 = {x, y0, x + previewW, y0 + kButtonH}; x += previewW + kButtonGap;
    metric.apply0 = {x, y0, x + applyW, y0 + kButtonH}; x += applyW + kButtonGap;
    metric.copy0 = {x, y0, x + copyW, y0 + kButtonH}; x += copyW + kButtonGap;
    metric.close0 = {x, y0, x + closeW, y0 + kButtonH};
    y0 += kButtonH + kGap;
    metric.report0 = {kPad, y0, kPad + innerW, y0 + reportH};
    y0 += reportH + kGap;
    metric.status0 = {kPad, y0, kPad + innerW, y0 + statusH};
    y0 += statusH + kPad;
    metric.clientH0 = y0;

    // Shared controls below Tab 1
    int y1 = bodyTop + localAreaH;
    x = kPad;
    metric.preview1 = {x, y1, x + previewW, y1 + kButtonH}; x += previewW + kButtonGap;
    metric.apply1 = {x, y1, x + applyW, y1 + kButtonH}; x += applyW + kButtonGap;
    metric.copy1 = {x, y1, x + copyW, y1 + kButtonH}; x += copyW + kButtonGap;
    metric.close1 = {x, y1, x + closeW, y1 + kButtonH};
    y1 += kButtonH + kGap;
    metric.report1 = {kPad, y1, kPad + innerW, y1 + reportH};
    y1 += reportH + kGap;
    metric.status1 = {kPad, y1, kPad + innerW, y1 + statusH};
    y1 += statusH + kPad;
    metric.clientH1 = y1;

    metric.hint = {kPad, kPad, kPad + innerW, kPad + wordH + 2};
    metric.clientW = kPad * 2 + innerW;
    return metric;
}

// The metric depends only on the system fonts, so it is measured once.
const Metric& Metrics() {
    static const Metric metric = ComputeMetric();
    return metric;
}

void Place(HWND control, const RECT& rect) {
    if (control == nullptr) return;
    SetWindowPos(control, nullptr, rect.left, rect.top, rect.right - rect.left,
                 rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

void ApplyLayout(HWND window, int activeTab = 0) {
    const Metric& metric = Metrics();
    Place(GetDlgItem(window, kIdTabs), metric.tabs);
    Place(GetDlgItem(window, kIdOriginalLabel), metric.originalLabel);
    Place(GetDlgItem(window, kIdOriginalEdit), metric.originalEdit);
    Place(GetDlgItem(window, kIdCurrentLabel), metric.currentLabel);
    Place(GetDlgItem(window, kIdCurrentEdit), metric.currentEdit);
    Place(GetDlgItem(window, kIdDirectAdjacentFrames), metric.directAdjacentFrames);
    Place(GetDlgItem(window, kIdPercentLabel), metric.percentLabel);
    Place(GetDlgItem(window, kIdPercentEdit), metric.percentEdit);
    Place(GetDlgItem(window, kIdScopeSelected), metric.scopeSelected);
    Place(GetDlgItem(window, kIdScopeRange), metric.scopeRange);
    Place(GetDlgItem(window, kIdRangeStartLabel), metric.rangeStartLabel);
    Place(GetDlgItem(window, kIdRangeStartEdit), metric.rangeStartEdit);
    Place(GetDlgItem(window, kIdRangeEndLabel), metric.rangeEndLabel);
    Place(GetDlgItem(window, kIdRangeEndEdit), metric.rangeEndEdit);
    Place(GetDlgItem(window, kIdAnchorLabel), metric.anchorLabel);
    Place(GetDlgItem(window, kIdAnchorCombo), metric.anchorCombo);
    Place(GetDlgItem(window, kIdAnchorFrameEdit), metric.anchorFrameEdit);
    Place(GetDlgItem(window, kIdIncludeBones), metric.includeBones);
    Place(GetDlgItem(window, kIdIncludeMorphs), metric.includeMorphs);
    Place(GetDlgItem(window, kIdIncludeDisplay), metric.includeDisplay);
    Place(GetDlgItem(window, kIdAutoRepair), metric.autoRepair);
    Place(GetDlgItem(window, kIdTimelinePreview), metric.timelinePreview);
    const bool t1 = (activeTab == 1);
    Place(GetDlgItem(window, kIdPreview), t1 ? metric.preview1 : metric.preview0);
    Place(GetDlgItem(window, kIdApply), t1 ? metric.apply1 : metric.apply0);
    Place(GetDlgItem(window, kIdCopy), t1 ? metric.copy1 : metric.copy0);
    Place(GetDlgItem(window, kIdClose), t1 ? metric.close1 : metric.close0);
    Place(GetDlgItem(window, kIdReport), t1 ? metric.report1 : metric.report0);
    Place(GetDlgItem(window, kIdHint), metric.hint);
    Place(GetDlgItem(window, kIdStatus), t1 ? metric.status1 : metric.status0);

    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    const DWORD exStyle = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE));
    RECT outer{0, 0, metric.clientW, t1 ? metric.clientH1 : metric.clientH0};
    AdjustWindowRectEx(&outer, style, FALSE, exStyle);
    SetWindowPos(window, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top,
                 SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
}

// ---------------------------------------------------------------------------
// One instance per application.
// ---------------------------------------------------------------------------
struct Instance {
    HWND window = nullptr;
    MMDApp* app = nullptr;
    HFONT font = nullptr;
    unsigned language = 1;
    bool ready = false;  // controls exist and the initial texts are in place
    int activeTab = 0;   // 0 = full-project FPS, 1 = local % scaling
    PlanPtr plan;
    Report report;
    Rates preparedRates;
    bool hasReport = false;
    bool detailed = false;  // the report area shows the detailed list
    // Tab 1 state
    LocalPlanPtr localPlan;
    LocalScaleReport localReport;
    bool hasLocalReport = false;
    // The detail text is built before Apply and kept here, so a successful
    // conversion never has to allocate a large string on its way to Save As.
    std::wstring detailText;
    std::wstring backendMessage;
    StatusKind status = StatusKind::Ready;
};

std::map<MMDApp*, Instance>& Registry() {
    static std::map<MMDApp*, Instance> registry;
    return registry;
}

std::mutex& RegistryLock() {
    static std::mutex lock;
    return lock;
}

Instance* Find(MMDApp* app) {
    if (app == nullptr) return nullptr;
    const auto it = Registry().find(app);
    return it == Registry().end() ? nullptr : &it->second;
}

Instance* InstanceOf(HWND window) {
    return Find(reinterpret_cast<MMDApp*>(
        GetWindowLongPtrW(window, GWLP_USERDATA)));
}

// The status line is never worth a crash: it is called from inside window
// procedures, so an allocation failure falls back to an empty line instead of
// escaping into the host's message loop.
void SetStatus(HWND window, Instance& instance, StatusKind status,
               const std::wstring& backendMessage = std::wstring()) {
    try {
        instance.status = status;
        instance.backendMessage = backendMessage;
        SetWindowTextW(GetDlgItem(window, kIdStatus),
                       StatusText(instance.backendMessage, instance.status,
                                  instance.language)
                           .c_str());
    } catch (...) {
        SetWindowTextW(GetDlgItem(window, kIdStatus), L"");
    }
}

void DrawDiamond(HDC dc, int cx, int cy, int r, COLORREF fill, COLORREF border) {
    POINT pts[4] = {{cx, cy - r}, {cx + r, cy}, {cx, cy + r}, {cx - r, cy}};
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    Polygon(dc, pts, 4);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);
}

void DrawExclamation(HDC dc, int cx, int cy, COLORREF color) {
    HPEN pen = CreatePen(PS_SOLID, 2, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    MoveToEx(dc, cx, cy - 5, nullptr);
    LineTo(dc, cx, cy + 1);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    HBRUSH brush = CreateSolidBrush(color);
    RECT dot{cx - 1, cy + 3, cx + 2, cy + 6};
    FillRect(dc, &dot, brush);
    DeleteObject(brush);
}

void DrawMarker(HDC dc, int cx, int cy, TimelineMarkerKind kind) {
    const COLORREF gray = RGB(120, 124, 130);
    const COLORREF grayBorder = RGB(76, 80, 86);
    const COLORREF red = RGB(212, 48, 48);
    const COLORREF redBorder = RGB(148, 24, 24);
    switch (kind) {
        case TimelineMarkerKind::Unselected:
            DrawDiamond(dc, cx, cy, 4, gray, grayBorder);
            break;
        case TimelineMarkerKind::Moved:
            DrawDiamond(dc, cx, cy, 4, red, redBorder);
            break;
        case TimelineMarkerKind::OverwriteConflict:
            DrawExclamation(dc, cx, cy, red);
            break;
        case TimelineMarkerKind::CrossedUnselected:
            DrawExclamation(dc, cx, cy, gray);
            break;
    }
}

LRESULT CALLBACK TimelinePreviewProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        RECT rc{};
        GetClientRect(window, &rc);
        FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
        DrawEdge(dc, &rc, EDGE_SUNKEN, BF_RECT);

        HWND parent = GetParent(window);
        Instance* instance = parent != nullptr ? InstanceOf(parent) : nullptr;
        const unsigned lang = instance ? instance->language : 1;
        HFONT font = instance && instance->font ? instance->font : nullptr;
        HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));

        const int labelW = 54;
        const int trackLeft = rc.left + labelW + 8;
        const int trackRight = std::max(trackLeft + 20, static_cast<int>(rc.right - 14));
        const int rowBeforeY = rc.top + 22;
        const int rowAfterY = rc.top + 44;
        const int legendY = rc.top + 61;

        RECT beforeLabel{rc.left + 6, rowBeforeY - 8, rc.left + labelW, rowBeforeY + 8};
        RECT afterLabel{rc.left + 6, rowAfterY - 8, rc.left + labelW, rowAfterY + 8};
        DrawTextW(dc, Tr(lang, kTimelineBefore), -1, &beforeLabel,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        DrawTextW(dc, Tr(lang, kTimelineAfter), -1, &afterLabel,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        HPEN railPen = CreatePen(PS_SOLID, 1, RGB(180, 184, 190));
        HGDIOBJ oldPen = SelectObject(dc, railPen);
        MoveToEx(dc, trackLeft, rowBeforeY, nullptr);
        LineTo(dc, trackRight, rowBeforeY);
        MoveToEx(dc, trackLeft, rowAfterY, nullptr);
        LineTo(dc, trackRight, rowAfterY);
        SelectObject(dc, oldPen);
        DeleteObject(railPen);

        if (instance && instance->hasLocalReport) {
            const auto& r = instance->localReport;
            std::int32_t minF = std::min({r.sourceStart, r.resultStart, r.anchorFrame});
            std::int32_t maxF = std::max({r.sourceEnd, r.resultEnd, r.anchorFrame});
            for (const auto& m : r.beforeMarkers) {
                minF = std::min(minF, m.frame);
                maxF = std::max(maxF, m.frame);
            }
            for (const auto& m : r.afterMarkers) {
                minF = std::min(minF, m.frame);
                maxF = std::max(maxF, m.frame);
            }
            const double span = std::max(1.0, static_cast<double>(maxF - minF));
            const auto xOf = [&](std::int32_t f) {
                return trackLeft + static_cast<int>(
                    ((static_cast<double>(f - minF)) / span) * (trackRight - trackLeft));
            };

            // Playhead-style vertical anchor line spanning both tracks.
            const int ax = xOf(r.anchorFrame);
            const COLORREF anchorColor = RGB(0, 120, 215);
            HPEN anchorPen = CreatePen(PS_SOLID, 2, anchorColor);
            HGDIOBJ prevPen = SelectObject(dc, anchorPen);
            MoveToEx(dc, ax, rc.top + 8, nullptr);
            LineTo(dc, ax, rowAfterY + 9);
            SelectObject(dc, prevPen);
            DeleteObject(anchorPen);

            POINT tri[3] = {{ax - 5, rc.top + 3}, {ax + 5, rc.top + 3}, {ax, rc.top + 10}};
            HBRUSH triBrush = CreateSolidBrush(anchorColor);
            HPEN triPen = CreatePen(PS_SOLID, 1, anchorColor);
            HGDIOBJ prevBrush = SelectObject(dc, triBrush);
            prevPen = SelectObject(dc, triPen);
            Polygon(dc, tri, 3);
            SelectObject(dc, prevBrush);
            SelectObject(dc, prevPen);
            DeleteObject(triBrush);
            DeleteObject(triPen);

            for (const auto& m : r.beforeMarkers)
                DrawMarker(dc, xOf(m.frame), rowBeforeY, m.kind);
            for (const auto& m : r.afterMarkers)
                DrawMarker(dc, xOf(m.frame), rowAfterY, m.kind);
        }

        // Legend row
        struct LegendItem { TimelineMarkerKind kind; const Text* label; };
        const LegendItem items[4] = {
            {TimelineMarkerKind::Unselected, &kLegendUnselected},
            {TimelineMarkerKind::Moved, &kLegendMoved},
            {TimelineMarkerKind::OverwriteConflict, &kLegendOverwrite},
            {TimelineMarkerKind::CrossedUnselected, &kLegendCrossed},
        };
        int lx = rc.left + 12;
        for (const auto& item : items) {
            DrawMarker(dc, lx, legendY + 4, item.kind);
            lx += 10;
            const wchar_t* text = Tr(lang, *item.label);
            const int tw = TextWidth(dc, text);
            RECT lr{lx, legendY - 4, lx + tw + 4, legendY + 12};
            DrawTextW(dc, text, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            lx += tw + 18;
        }
        // Anchor vertical line legend item
        {
            const COLORREF anchorColor = RGB(0, 120, 215);
            HPEN ap = CreatePen(PS_SOLID, 2, anchorColor);
            HGDIOBJ op = SelectObject(dc, ap);
            MoveToEx(dc, lx, legendY - 2, nullptr);
            LineTo(dc, lx, legendY + 10);
            SelectObject(dc, op);
            DeleteObject(ap);
            lx += 8;
            const wchar_t* text = Tr(lang, kLegendAnchor);
            const int tw = TextWidth(dc, text);
            RECT lr{lx, legendY - 4, lx + tw + 4, legendY + 12};
            DrawTextW(dc, text, -1, &lr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        if (oldFont) SelectObject(dc, oldFont);
        EndPaint(window, &ps);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

void UpdateTabVisibility(HWND window, Instance& instance) {
    const int tab0Show = instance.activeTab == 0 ? SW_SHOW : SW_HIDE;
    const int tab1Show = instance.activeTab == 1 ? SW_SHOW : SW_HIDE;
    for (const int id : {kIdOriginalLabel, kIdOriginalEdit, kIdCurrentLabel,
                         kIdCurrentEdit, kIdDirectAdjacentFrames})
        ShowWindow(GetDlgItem(window, id), tab0Show);
    for (const int id : {kIdPercentLabel, kIdPercentEdit, kIdScopeSelected,
                         kIdScopeRange, kIdRangeStartLabel, kIdRangeStartEdit,
                         kIdRangeEndLabel, kIdRangeEndEdit, kIdAnchorLabel,
                         kIdAnchorCombo, kIdAnchorFrameEdit, kIdIncludeBones,
                         kIdIncludeMorphs, kIdIncludeDisplay, kIdAutoRepair,
                         kIdTimelinePreview})
        ShowWindow(GetDlgItem(window, id), tab1Show);
    SetWindowTextW(GetDlgItem(window, kIdHint), L"");
    ShowWindow(GetDlgItem(window, kIdHint), SW_HIDE);
}

void UpdatePreviewButtonText(HWND window, const Instance& instance) {
    const bool hasPlan = instance.activeTab == 0
                             ? (instance.plan != nullptr)
                             : (instance.localPlan != nullptr);
    SetWindowTextW(GetDlgItem(window, kIdPreview),
                   Tr(instance.language, hasPlan ? kCancelPreviewText : kPreviewText));
}

void UpdateEnabledState(HWND window, Instance& instance) {
    const bool available = Available(instance.app);
    EnableWindow(GetDlgItem(window, kIdDirectAdjacentFrames), available);
    const bool isRange = IsDlgButtonChecked(window, kIdScopeRange) == BST_CHECKED;
    EnableWindow(GetDlgItem(window, kIdRangeStartEdit), available && isRange);
    EnableWindow(GetDlgItem(window, kIdRangeEndEdit), available && isRange);
    const bool isCustomAnchor =
        SendDlgItemMessageW(window, kIdAnchorCombo, CB_GETCURSEL, 0, 0) == 3;
    EnableWindow(GetDlgItem(window, kIdAnchorFrameEdit), available && isCustomAnchor);
    UpdatePreviewButtonText(window, instance);
    EnableWindow(GetDlgItem(window, kIdPreview), available ? TRUE : FALSE);
    const bool canApply = instance.activeTab == 0
                              ? (available && instance.plan != nullptr)
                              : (available && instance.localPlan != nullptr);
    EnableWindow(GetDlgItem(window, kIdApply), canApply ? TRUE : FALSE);
    const bool canCopy = instance.activeTab == 0 ? instance.hasReport : instance.hasLocalReport;
    EnableWindow(GetDlgItem(window, kIdCopy), canCopy ? TRUE : FALSE);
    EnableWindow(GetDlgItem(window, kIdClose), TRUE);
}

// Builds the whole detail text.  This runs before anything is applied, and it is
// the only place where a report of arbitrary size is turned into a string: a
// failure here must be handled before the project is touched, never after.
bool TryBuildDetailText(unsigned language, const Rates& rates,
                        const Report& report, std::wstring& text) {
    try {
        text = DetailText(language, rates, report);
        return true;
    } catch (...) {
        text.clear();
        return false;
    }
}

// Shows the report.  The detailed text is normally the one built before Apply;
// the fallback path (a language change, or a report shown without a prebuilt
// text) rebuilds it, and any allocation failure degrades to a short message
// rather than escaping into a window procedure.
void ShowReport(HWND window, Instance& instance) {
    HWND report = GetDlgItem(window, kIdReport);
    if (instance.activeTab == 1) {
        if (!instance.hasLocalReport) {
            SetWindowTextW(report, L"");
            return;
        }
        try {
            const std::wstring text = LocalDetailText(instance.language, instance.localReport);
            SetWindowTextW(report, text.c_str());
        } catch (...) {
            SetWindowTextW(report, Tr(instance.language, kReportTooLarge));
        }
        return;
    }
    if (!instance.hasReport) {
        SetWindowTextW(report, L"");
        return;
    }
    try {
        const std::wstring text =
            instance.detailed && !instance.detailText.empty()
                ? instance.detailText
                : (instance.detailed
                       ? DetailText(instance.language, instance.preparedRates,
                                    instance.report)
                       : PreviewText(instance.language, instance.preparedRates,
                                     instance.report));
        SetWindowTextW(report, text.c_str());
    } catch (...) {
        SetWindowTextW(report, Tr(instance.language, kReportTooLarge));
    }
}

void FillLocalCombos(HWND window, unsigned language) {
    HWND anchor = GetDlgItem(window, kIdAnchorCombo);
    const int anchorSel = static_cast<int>(SendMessageW(anchor, CB_GETCURSEL, 0, 0));
    SendMessageW(anchor, CB_RESETCONTENT, 0, 0);
    SendMessageW(anchor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(language, kAnchorStart)));
    SendMessageW(anchor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(language, kAnchorZero)));
    SendMessageW(anchor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(language, kAnchorEnd)));
    SendMessageW(anchor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Tr(language, kAnchorCustom)));
    SendMessageW(anchor, CB_SETCURSEL, anchorSel >= 0 ? anchorSel : 0, 0);
}

void SetLanguage(HWND window, Instance& instance, unsigned language) {
    instance.language = language;
    HFONT font = MakeFont(language);
    if (font != nullptr) {
        if (instance.font != nullptr) DeleteObject(instance.font);
        instance.font = font;
        ApplyFont(window, font);
        ApplyFieldMargins(window);
    }
    HWND tabs = GetDlgItem(window, kIdTabs);
    if (tabs != nullptr) {
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = const_cast<wchar_t*>(Tr(language, kTabFullFps));
        SendMessageW(tabs, TCM_SETITEMW, 0, reinterpret_cast<LPARAM>(&item));
        item.pszText = const_cast<wchar_t*>(Tr(language, kTabLocalPercent));
        SendMessageW(tabs, TCM_SETITEMW, 1, reinterpret_cast<LPARAM>(&item));
    }
    SetWindowTextW(window, Tr(language, kTitle));
    SetWindowTextW(GetDlgItem(window, kIdHint), L"");
    SetWindowTextW(GetDlgItem(window, kIdOriginalLabel),
                   Tr(language, kOriginalLabel));
    SetWindowTextW(GetDlgItem(window, kIdCurrentLabel),
                   Tr(language, kCurrentLabel));
    SetWindowTextW(GetDlgItem(window, kIdDirectAdjacentFrames),
                   Tr(language, kDirectAdjacentFrames));
    SetWindowTextW(GetDlgItem(window, kIdPercentLabel), Tr(language, kPercentLabel));
    SetWindowTextW(GetDlgItem(window, kIdScopeSelected), Tr(language, kScopeSelected));
    SetWindowTextW(GetDlgItem(window, kIdScopeRange), Tr(language, kScopeRange));
    SetWindowTextW(GetDlgItem(window, kIdRangeStartLabel), Tr(language, kRangeStartLabel));
    SetWindowTextW(GetDlgItem(window, kIdRangeEndLabel), Tr(language, kRangeEndLabel));
    SetWindowTextW(GetDlgItem(window, kIdAnchorLabel), Tr(language, kAnchorLabel));
    SetWindowTextW(GetDlgItem(window, kIdIncludeBones), Tr(language, kIncludeBones));
    SetWindowTextW(GetDlgItem(window, kIdIncludeMorphs), Tr(language, kIncludeMorphs));
    SetWindowTextW(GetDlgItem(window, kIdIncludeDisplay), Tr(language, kIncludeDisplay));
    SetWindowTextW(GetDlgItem(window, kIdAutoRepair), Tr(language, kAutoRepair));
    FillLocalCombos(window, language);
    SetWindowTextW(GetDlgItem(window, kIdPreview), Tr(language, kPreviewText));
    SetWindowTextW(GetDlgItem(window, kIdApply), Tr(language, kApplyText));
    SetWindowTextW(GetDlgItem(window, kIdCopy), Tr(language, kCopyText));
    SetWindowTextW(GetDlgItem(window, kIdClose), Tr(language, kCloseText));
    SetWindowTextW(GetDlgItem(window, kIdStatus),
                   StatusText(instance.backendMessage, instance.status, language)
                       .c_str());
    // The prebuilt text belongs to the language it was built in; dropping it
    // makes ShowReport render the list again in the new language.
    instance.detailText.clear();
    ShowReport(window, instance);
    InvalidateRect(GetDlgItem(window, kIdTimelinePreview), nullptr, TRUE);
    UpdateEnabledState(window, instance);
}

void CenterOnOwner(HWND window, HWND owner) {
    RECT windowRect{};
    if (!GetWindowRect(window, &windowRect)) return;
    const int width = windowRect.right - windowRect.left;
    const int height = windowRect.bottom - windowRect.top;
    RECT ownerRect{};
    RECT area{};
    if (owner != nullptr && IsWindow(owner) && GetWindowRect(owner, &ownerRect))
        area = ownerRect;
    else if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0))
        area = {0, 0, GetSystemMetrics(SM_CXSCREEN),
                GetSystemMetrics(SM_CYSCREEN)};
    HMONITOR monitor = MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(MONITORINFO)};
    if (monitor != nullptr && GetMonitorInfoW(monitor, &info)) area = info.rcWork;
    int x = area.left + ((area.right - area.left) - width) / 2;
    int y = area.top + ((area.bottom - area.top) - height) / 2;
    x = std::max<int>(area.left, std::min<int>(x, area.right - width));
    y = std::max<int>(area.top, std::min<int>(y, area.bottom - height));
    SetWindowPos(window, nullptr, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---------------------------------------------------------------------------
// Commands.
// ---------------------------------------------------------------------------
// Drops the prepared plan: any parameter change makes it describe a conversion
// the user no longer asked for.
void InvalidatePlan(HWND window, Instance& instance) {
    if (instance.activeTab == 0) {
        instance.plan.reset();
        instance.hasReport = false;
        instance.detailed = false;
        instance.report = Report{};
        instance.detailText.clear();
    } else {
        instance.localPlan.reset();
        instance.hasLocalReport = false;
        instance.localReport = LocalScaleReport{};
        InvalidateRect(GetDlgItem(window, kIdTimelinePreview), nullptr, TRUE);
    }
    SetWindowTextW(GetDlgItem(window, kIdReport), L"");
    SetStatus(window, instance, StatusKind::Ready);
    UpdateEnabledState(window, instance);
}

void OnParameterChanged(HWND window, Instance& instance) {
    if (!instance.ready) return;  // the initial texts are not a user edit
    InvalidatePlan(window, instance);
}

void OnPreviewLocal(HWND window, Instance& instance) {
    if (!Available(instance.app)) return;
    double percent = 100.0;
    if (!ParsePercent(ControlText(GetDlgItem(window, kIdPercentEdit)), percent)) {
        InvalidatePlan(window, instance);
        SetStatus(window, instance, StatusKind::BadPercent);
        return;
    }
    LocalScaleOptions options;
    options.percent = percent;
    options.scope = IsDlgButtonChecked(window, kIdScopeRange) == BST_CHECKED
                        ? LocalScope::FrameRange
                        : LocalScope::SelectedKeys;
    if (options.scope == LocalScope::FrameRange) {
        if (!ParseNonNegativeInt(ControlText(GetDlgItem(window, kIdRangeStartEdit)), options.rangeStart) ||
            !ParseNonNegativeInt(ControlText(GetDlgItem(window, kIdRangeEndEdit)), options.rangeEnd) ||
            options.rangeEnd < options.rangeStart) {
            InvalidatePlan(window, instance);
            SetStatus(window, instance, StatusKind::BadRange);
            return;
        }
    }
    const int anchorIdx = static_cast<int>(SendDlgItemMessageW(window, kIdAnchorCombo, CB_GETCURSEL, 0, 0));
    options.anchor = anchorIdx == 1 ? LocalAnchor::FrameZero
                     : anchorIdx == 2 ? LocalAnchor::RangeEnd
                     : anchorIdx == 3 ? LocalAnchor::CustomFrame
                                      : LocalAnchor::RangeStart;
    if (options.anchor == LocalAnchor::CustomFrame) {
        if (!ParseNonNegativeInt(ControlText(GetDlgItem(window, kIdAnchorFrameEdit)), options.customAnchorFrame)) {
            InvalidatePlan(window, instance);
            SetStatus(window, instance, StatusKind::BadAnchor);
            return;
        }
    }
    options.afterRange = AfterRangeBehavior::KeepInPlace;
    options.includeBones = IsDlgButtonChecked(window, kIdIncludeBones) == BST_CHECKED;
    options.includeMorphs = IsDlgButtonChecked(window, kIdIncludeMorphs) == BST_CHECKED;
    options.includeDisplay = IsDlgButtonChecked(window, kIdIncludeDisplay) == BST_CHECKED;
    options.autoRepairCurvesAndFrames = IsDlgButtonChecked(window, kIdAutoRepair) == BST_CHECKED;

    LocalPlanPtr plan;
    LocalScaleReport report;
    std::wstring error;
    if (!PrepareLocal(*instance.app, options, plan, report, error)) {
        instance.localPlan.reset();
        instance.hasLocalReport = false;
        instance.localReport = LocalScaleReport{};
        SetWindowTextW(GetDlgItem(window, kIdReport), L"");
        InvalidateRect(GetDlgItem(window, kIdTimelinePreview), nullptr, TRUE);
        SetStatus(window, instance,
                  error.empty() ? StatusKind::PrepareFailed : StatusKind::Backend,
                  error);
        UpdateEnabledState(window, instance);
        return;
    }
    instance.localPlan = std::move(plan);
    instance.localReport = std::move(report);
    instance.hasLocalReport = true;
    ShowReport(window, instance);
    InvalidateRect(GetDlgItem(window, kIdTimelinePreview), nullptr, TRUE);
    SetStatus(window, instance, instance.localPlan != nullptr ? StatusKind::LocalPreviewOk
                                                              : StatusKind::PrepareFailed);
    UpdateEnabledState(window, instance);
}

void OnApplyLocal(HWND window, Instance& instance) {
    if (instance.localPlan == nullptr || !Available(instance.app)) {
        UpdateEnabledState(window, instance);
        return;
    }
    std::wstring error;
    if (!ApplyLocal(*instance.app, instance.localPlan, error)) {
        SetStatus(window, instance,
                  error.empty() ? StatusKind::ApplyFailed : StatusKind::Backend,
                  error);
        UpdateEnabledState(window, instance);
        return;
    }
    instance.localPlan.reset();
    ShowReport(window, instance);
    InvalidateRect(GetDlgItem(window, kIdTimelinePreview), nullptr, TRUE);
    SetStatus(window, instance, StatusKind::LocalConverted);
    UpdateEnabledState(window, instance);
}

void OnPreview(HWND window, Instance& instance) {
    if (!Available(instance.app)) return;
    double original = 0.0, current = 0.0;
    if (!ParseRate(ControlText(GetDlgItem(window, kIdOriginalEdit)), original) ||
        !ParseRate(ControlText(GetDlgItem(window, kIdCurrentEdit)), current)) {
        InvalidatePlan(window, instance);
        SetStatus(window, instance, StatusKind::BadNumber);
        return;
    }
    Rates rates;
    rates.originalFPS = original;
    rates.currentFPS = current;
    rates.directAdjacentFrames =
        IsDlgButtonChecked(window, kIdDirectAdjacentFrames) == BST_CHECKED;
    PlanPtr plan;
    Report report;
    std::wstring error;
    if (!Prepare(*instance.app, rates, plan, report, error)) {
        // A refused Prepare leaves nothing behind to apply.
        instance.plan.reset();
        instance.hasReport = false;
        instance.detailed = false;
        instance.report = Report{};
        instance.detailText.clear();
        SetWindowTextW(GetDlgItem(window, kIdReport), L"");
        SetStatus(window, instance,
                  error.empty() ? StatusKind::PrepareFailed : StatusKind::Backend,
                  error);
        UpdateEnabledState(window, instance);
        return;
    }
    // Copying the report is the second place a large detail list is allocated
    // (after the text itself), and it happens before anything is applied.
    try {
        instance.report = report;
    } catch (...) {
        InvalidatePlan(window, instance);
        SetStatus(window, instance, StatusKind::OutOfMemory);
        return;
    }
    instance.plan = plan;
    instance.preparedRates = rates;
    instance.hasReport = true;
    instance.detailed = false;  // Preview shows the summary only
    instance.detailText.clear();
    ShowReport(window, instance);
    SetStatus(window, instance, instance.plan != nullptr ? StatusKind::PreviewOk
                                                        : StatusKind::PrepareFailed);
    UpdateEnabledState(window, instance);
}

void OnApply(HWND window, Instance& instance) {
    if (instance.plan == nullptr) {
        UpdateEnabledState(window, instance);
        return;
    }
    if (!Available(instance.app)) {
        UpdateEnabledState(window, instance);
        return;
    }
    // Build the whole detail report first.  It is the largest allocation this
    // window ever makes, and it must succeed before the project is converted: a
    // failure afterwards would leave the correction applied but unseen, inside a
    // window procedure, and would never reach RequestSaveAs.
    std::wstring detail;
    if (!TryBuildDetailText(instance.language, instance.preparedRates,
                            instance.report, detail)) {
        SetStatus(window, instance, StatusKind::OutOfMemory);
        UpdateEnabledState(window, instance);
        return;  // the project is untouched
    }
    std::wstring error;
    if (!Apply(*instance.app, instance.plan, error)) {
        // The backend left the project alone; the plan stays so the user may
        // correct the cause and press Apply again.  Nothing is shown as a modal
        // box: the message goes to the status line.  The report area still holds
        // the preview, because the detail text is installed only on success.
        SetStatus(window, instance,
                  error.empty() ? StatusKind::ApplyFailed : StatusKind::Backend,
                  error);
        UpdateEnabledState(window, instance);
        return;
    }
    instance.plan.reset();  // never apply one plan twice
    // Put up the text that was built before the conversion, without allocating a
    // second large buffer here, and only then ask for Save As: a cancelled Save
    // As still leaves the report readable.
    instance.detailed = true;
    instance.detailText = std::move(detail);
    SetWindowTextW(GetDlgItem(window, kIdReport), instance.detailText.c_str());
    SetStatus(window, instance, StatusKind::Converted);
    UpdateEnabledState(window, instance);
    // One call, on success only, and the backend owns the real Save As flow.
    RequestSaveAs(*instance.app);
}

void OnCopy(HWND window, Instance& instance) {
    const bool has = instance.activeTab == 0 ? instance.hasReport : instance.hasLocalReport;
    if (!has) {
        UpdateEnabledState(window, instance);
        return;
    }
    const std::wstring text = ControlText(GetDlgItem(window, kIdReport));
    SetStatus(window, instance,
              CopyTextToClipboard(window, text) ? StatusKind::Copied
                                                : StatusKind::CopyFailed);
}

// ---------------------------------------------------------------------------
// The window itself.
// ---------------------------------------------------------------------------
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam,
                            LPARAM lparam) {
    switch (message) {
        case WM_NCCREATE: {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
            SetWindowLongPtrW(window, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            return DefWindowProcW(window, message, wparam, lparam);
        }
        case WM_CREATE: {
            Instance* instance = InstanceOf(window);
            if (instance == nullptr) return -1;
            const DWORD staticStyle = WS_CHILD | WS_VISIBLE;
            const auto add = [window](const wchar_t* className,
                                      const wchar_t* text, DWORD style,
                                      DWORD exStyle, int id) {
                return CreateWindowExW(
                    exStyle, className, text, style, 0, 0, 10, 10, window,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                    GetModuleHandleW(nullptr), nullptr);
            };
            add(WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TCS_TABS, 0, kIdTabs);
            {
                TCITEMW item{};
                item.mask = TCIF_TEXT;
                item.pszText = const_cast<wchar_t*>(Tr(instance->language, kTabFullFps));
                SendDlgItemMessageW(window, kIdTabs, TCM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
                item.pszText = const_cast<wchar_t*>(Tr(instance->language, kTabLocalPercent));
                SendDlgItemMessageW(window, kIdTabs, TCM_INSERTITEMW, 1, reinterpret_cast<LPARAM>(&item));
                SendDlgItemMessageW(window, kIdTabs, TCM_SETCURSEL, 0, 0);
            }
            add(L"STATIC", L"", staticStyle | SS_LEFT, 0, kIdOriginalLabel);
            // The two rate fields are the only editable controls, so they are the
            // only ones that carry a client edge: an editable box has to look
            // like a box even before the caret is in it.
            add(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                 ES_AUTOHSCROLL | ES_LEFT,
                WS_EX_CLIENTEDGE, kIdOriginalEdit);
            add(L"STATIC", L"", staticStyle | SS_LEFT, 0, kIdCurrentLabel);
            add(L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                 ES_AUTOHSCROLL | ES_LEFT,
                WS_EX_CLIENTEDGE, kIdCurrentEdit);
            add(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                   BS_AUTOCHECKBOX, 0, kIdDirectAdjacentFrames);
            // Tab 1 controls (local percentage scaling)
            add(L"STATIC", L"", WS_CHILD | SS_LEFT, 0, kIdPercentLabel);
            add(L"EDIT", L"100", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_LEFT,
                WS_EX_CLIENTEDGE, kIdPercentEdit);
            add(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, 0, kIdScopeSelected);
            add(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_AUTORADIOBUTTON, 0, kIdScopeRange);
            add(L"STATIC", L"", WS_CHILD | SS_LEFT, 0, kIdRangeStartLabel);
            add(L"EDIT", L"0", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_LEFT,
                WS_EX_CLIENTEDGE, kIdRangeStartEdit);
            add(L"STATIC", L"", WS_CHILD | SS_LEFT, 0, kIdRangeEndLabel);
            add(L"EDIT", L"30", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_LEFT,
                WS_EX_CLIENTEDGE, kIdRangeEndEdit);
            add(L"STATIC", L"", WS_CHILD | SS_LEFT, 0, kIdAnchorLabel);
            add(L"COMBOBOX", L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 0, kIdAnchorCombo);
            add(L"EDIT", L"0", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | ES_LEFT,
                WS_EX_CLIENTEDGE, kIdAnchorFrameEdit);
            add(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 0, kIdIncludeBones);
            add(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 0, kIdIncludeMorphs);
            add(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 0, kIdIncludeDisplay);
            add(L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 0, kIdAutoRepair);
            add(kTimelineClassName, L"", WS_CHILD, 0, kIdTimelinePreview);

            add(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                    BS_PUSHBUTTON,
                0, kIdPreview);
            add(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                    BS_PUSHBUTTON,
                0, kIdApply);
            add(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                    BS_PUSHBUTTON,
                0, kIdCopy);
            add(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                    BS_PUSHBUTTON,
                0, kIdClose);
            add(L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE |
                                 ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                0, kIdReport);
            add(L"STATIC", L"", staticStyle | SS_LEFT, 0, kIdHint);
            add(L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_READONLY |
                                 ES_AUTOHSCROLL,
                0, kIdStatus);
            // Four pixels of text padding inside each rate field, on top of the
            // client edge, so the number never touches the frame of the box.
            ApplyFieldMargins(window);
            // The report holds the whole detail list, so lift the edit control's
            // default text limit: a long conversion must not be cut off here.
            // Copy report reads this same control, so what is copied is what is
            // on screen, in full.
            SendMessageW(GetDlgItem(window, kIdReport), EM_SETLIMITTEXT, 0, 0);
            // The dialog has no getter for the project's rates, so both fields
            // start from the Rates defaults; the user edits them from there.
            SetWindowTextW(GetDlgItem(window, kIdOriginalEdit),
                           FormatRate(Rates{}.originalFPS).c_str());
            SetWindowTextW(GetDlgItem(window, kIdCurrentEdit),
                           FormatRate(Rates{}.currentFPS).c_str());
            CheckDlgButton(window, kIdDirectAdjacentFrames,
                           Rates{}.directAdjacentFrames ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(window, kIdScopeSelected, BST_CHECKED);
            CheckDlgButton(window, kIdIncludeBones, BST_CHECKED);
            CheckDlgButton(window, kIdIncludeMorphs, BST_CHECKED);
            CheckDlgButton(window, kIdIncludeDisplay, BST_CHECKED);
            CheckDlgButton(window, kIdAutoRepair, BST_CHECKED);
            ApplyLayout(window, 0);
            SetLanguage(window, *instance, instance->language);
            UpdateTabVisibility(window, *instance);
            instance->ready = true;
            return 0;
        }
        case WM_NOTIFY: {
            Instance* instance = InstanceOf(window);
            if (instance == nullptr) return 0;
            const auto* hdr = reinterpret_cast<const NMHDR*>(lparam);
            if (hdr != nullptr && hdr->idFrom == kIdTabs && hdr->code == TCN_SELCHANGE) {
                const int sel = static_cast<int>(SendDlgItemMessageW(window, kIdTabs, TCM_GETCURSEL, 0, 0));
                instance->activeTab = sel == 1 ? 1 : 0;
                ApplyLayout(window, instance->activeTab);
                UpdateTabVisibility(window, *instance);
                ShowReport(window, *instance);
                SetStatus(window, *instance, StatusKind::Ready);
                UpdateEnabledState(window, *instance);
                return 0;
            }
            return 0;
        }
        case WM_COMMAND: {
            Instance* instance = InstanceOf(window);
            if (instance == nullptr) return 0;
            const int id = LOWORD(wparam);
            const int code = HIWORD(wparam);
            if (id == kIdPreview && code == BN_CLICKED) {
                if (instance->activeTab == 0) {
                    if (instance->plan != nullptr) InvalidatePlan(window, *instance);
                    else OnPreview(window, *instance);
                } else {
                    if (instance->localPlan != nullptr) InvalidatePlan(window, *instance);
                    else OnPreviewLocal(window, *instance);
                }
                return 0;
            }
            if (id == kIdApply && code == BN_CLICKED) {
                if (instance->activeTab == 0) OnApply(window, *instance);
                else OnApplyLocal(window, *instance);
                return 0;
            }
            if (id == kIdCopy && code == BN_CLICKED) {
                OnCopy(window, *instance);
                return 0;
            }
            if (id == kIdClose && code == BN_CLICKED) {
                DestroyWindow(window);
                return 0;
            }
            if ((id == kIdOriginalEdit || id == kIdCurrentEdit ||
                 id == kIdPercentEdit || id == kIdRangeStartEdit ||
                 id == kIdRangeEndEdit || id == kIdAnchorFrameEdit) && code == EN_CHANGE) {
                OnParameterChanged(window, *instance);
                return 0;
            }
            if ((id == kIdDirectAdjacentFrames || id == kIdScopeSelected ||
                 id == kIdScopeRange || id == kIdIncludeBones ||
                 id == kIdIncludeMorphs || id == kIdIncludeDisplay ||
                 id == kIdAutoRepair) && code == BN_CLICKED) {
                OnParameterChanged(window, *instance);
                return 0;
            }
            if (id == kIdAnchorCombo && code == CBN_SELCHANGE) {
                OnParameterChanged(window, *instance);
                return 0;
            }
            return 0;
        }
        case WM_ACTIVATE: {
            if (LOWORD(wparam) != WA_INACTIVE) {
                if (Instance* instance = InstanceOf(window); instance != nullptr)
                    UpdateEnabledState(window, *instance);
            }
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(window);
            return 0;
        case WM_ERASEBKGND: {
            RECT client{};
            GetClientRect(window, &client);
            FillRect(reinterpret_cast<HDC>(wparam), &client,
                     GetSysColorBrush(COLOR_BTNFACE));
            return 1;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wparam);
            HWND control = reinterpret_cast<HWND>(lparam);
            // A read-only EDIT reports here as well: keep the field background
            // of the report and status areas, the rest of the text is
            // transparent over the dialog face.
            if (control == GetDlgItem(window, kIdReport) ||
                control == GetDlgItem(window, kIdStatus)) {
                SetBkColor(dc, GetSysColor(COLOR_WINDOW));
                SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
                return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
            }
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wparam);
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
        }
        case WM_NCHITTEST: {
            const LRESULT hit = DefWindowProcW(window, message, wparam, lparam);
            if (hit != HTCLIENT) return hit;
            POINT point{static_cast<short>(LOWORD(lparam)),
                        static_cast<short>(HIWORD(lparam))};
            ScreenToClient(window, &point);
            RECT client{};
            GetClientRect(window, &client);
            // The padding between the client edge and the content drags the
            // window; the controls keep their own hit testing.
            if (point.x < kPad || point.y < kPad ||
                point.x >= client.right - kPad || point.y >= client.bottom - kPad)
                return HTCAPTION;
            return HTCLIENT;
        }
        case WM_NCDESTROY: {
            MMDApp* app = reinterpret_cast<MMDApp*>(
                GetWindowLongPtrW(window, GWLP_USERDATA));
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            std::lock_guard<std::mutex> guard(RegistryLock());
            const auto it = Registry().find(app);
            if (it != Registry().end()) {
                if (it->second.font != nullptr) DeleteObject(it->second.font);
                Registry().erase(it);
            }
            return DefWindowProcW(window, message, wparam, lparam);
        }
        default:
            break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

// The window class belongs to this module.  Registration happens before the
// first window exists, so WM_ERASEBKGND has to paint the face colour.
bool RegisterDialogClass() {
    static const bool registered = [] {
        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_TAB_CLASSES};
        InitCommonControlsEx(&icc);
        WNDCLASSEXW tl{sizeof(WNDCLASSEXW)};
        tl.style = CS_HREDRAW | CS_VREDRAW;
        tl.lpfnWndProc = TimelinePreviewProc;
        tl.hInstance = GetModuleHandleW(nullptr);
        tl.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        tl.hbrBackground = nullptr;
        tl.lpszClassName = kTimelineClassName;
        RegisterClassExW(&tl);

        WNDCLASSEXW cls{sizeof(WNDCLASSEXW)};
        cls.style = CS_HREDRAW | CS_VREDRAW;
        cls.lpfnWndProc = WindowProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        // The build does not define UNICODE, so IDC_ARROW is an ANSI resource
        // id; the cast is the same idiom the other host windows use.
        cls.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        cls.hbrBackground = nullptr;
        cls.lpszClassName = kClassName;
        return RegisterClassExW(&cls) != 0;
    }();
    return registered;
}

}  // namespace

void ShowDialog(MMDApp* app, bool visible) {
    if (app == nullptr) return;
    if (!RegisterDialogClass()) return;
    HWND owner = app->MainWindow();
    const Metric& metric = Metrics();
    Instance* instance = nullptr;
    {
        std::lock_guard<std::mutex> guard(RegistryLock());
        const auto existing = Registry().find(app);
        if (existing != Registry().end()) instance = &existing->second;
    }
    if (instance == nullptr) {
        // The instance goes in first, because WM_CREATE runs inside
        // CreateWindowExW and has to find it.  The window is created outside
        // the lock: a destroyed-on-create window would otherwise re-enter
        // WM_NCDESTROY while the lock is held.
        Instance fresh;
        fresh.app = app;
        fresh.language = app->EnglishUI();
        {
            std::lock_guard<std::mutex> guard(RegistryLock());
            const auto inserted = Registry().emplace(app, std::move(fresh));
            instance = &inserted.first->second;
        }
        const DWORD style =
            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
        const DWORD exStyle = WS_EX_CONTROLPARENT | WS_EX_TOOLWINDOW;
        RECT outer{0, 0, metric.clientW, metric.clientH0};
        AdjustWindowRectEx(&outer, style, FALSE, exStyle);
        HWND window = CreateWindowExW(
            exStyle, kClassName, L"", style, 0, 0, outer.right - outer.left,
            outer.bottom - outer.top, owner, nullptr, GetModuleHandleW(nullptr),
            app);
        if (window == nullptr) {
            std::lock_guard<std::mutex> guard(RegistryLock());
            Registry().erase(app);
            return;
        }
        instance->window = window;
        CenterOnOwner(window, owner);
    }
    if (instance->window == nullptr) return;
    const unsigned language = app->EnglishUI();
    if (instance->language != language)
        SetLanguage(instance->window, *instance, language);
    UpdateEnabledState(instance->window, *instance);
    if (visible) {
        ShowWindow(instance->window, SW_SHOW);
        SetForegroundWindow(instance->window);
    }
}

void RefreshMenu(MMDApp* app) {
    if (app == nullptr) return;
    const unsigned language = app->EnglishUI();
    HWND main = app->MainWindow();
    if (main != nullptr) {
        HMENU bar = GetMenu(main);
        HMENU edit = bar != nullptr ? GetSubMenu(bar, 1) : nullptr;
        if (edit != nullptr) {
            const wchar_t* text = Tr(language, kMenuText);
            const UINT flags =
                MF_STRING | (Available(app) ? MF_ENABLED : MF_GRAYED);
            if (GetMenuState(edit, kMenuCommand, MF_BYCOMMAND) ==
                static_cast<UINT>(-1)) {
                const int count = GetMenuItemCount(edit);
                if (count > 0 && (GetMenuState(edit, count - 1, MF_BYPOSITION) & MF_SEPARATOR) == 0)
                    AppendMenuW(edit, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(edit, flags, kMenuCommand, text);
            } else {
                ModifyMenuW(edit, kMenuCommand, MF_BYCOMMAND | flags,
                            kMenuCommand, text);
            }
        }
    }
    // An open dialog follows the host language; this is the hook the host's
    // Localize pass already calls.
    if (Instance* instance = Find(app);
        instance != nullptr && instance->window != nullptr) {
        if (instance->language != language)
            SetLanguage(instance->window, *instance, language);
        UpdateEnabledState(instance->window, *instance);
    }
}

bool HandleCommand(MMDApp* app, unsigned id) {
    if (app == nullptr || id != kMenuCommand) return false;
    ShowDialog(app);
    return true;
}

}  // namespace frame_rate_correction
}  // namespace mikumikustudio
