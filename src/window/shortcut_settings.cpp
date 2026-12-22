#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "../app/settings_json.hpp"
#include "../plugins/shortcut_conflict.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <set>
#include <fstream>
#include <stdexcept>

namespace mikumikustudio::shortcut_settings {
namespace {
constexpr int kDialogResource = 9282;
// Languages follow MMDApp::EnglishUI(): 0 Japanese, 1 English, 2 Chinese.
constexpr const wchar_t *kUnset[3] = {L"未設定", L"Not set", L"未设置"};
constexpr const wchar_t *kViewGroup[3] = {L"表示", L"View", L"视图"};
constexpr const wchar_t *kTimelineGroup[3] = {L"タイムライン", L"Timeline", L"时间轴"};
constexpr const wchar_t *kKeyGroup[3] = {L"キーフレーム", L"Keyframes", L"关键帧"};
constexpr const wchar_t *kBoneGroup[3] = {L"ボーン", L"Bones", L"骨骼"};
constexpr const wchar_t *kLetterGroup[3] = {L"文字キー", L"Letter keys", L"字母键"};
constexpr const wchar_t *kEditGroup[3] = {L"編集キー", L"Edit keys", L"编辑键"};
constexpr const wchar_t *kNumpadGroup[3] = {L"テンキー", L"Numpad", L"小键盘"};
constexpr const wchar_t *kOtherGroup[3] = {L"その他", L"Other", L"其他"};

// The button actions are dispatched on key down. Surface picking owns a
// mouse sequence and is dispatched by the two viewport window procedures.
constexpr EditableAction kActions[] = {
    {"view.front", 402, {L"表示", L"View", L"视图"}, {L"正面", L"Front view", L"正面"}},
    {"view.back", 403, {L"表示", L"View", L"视图"}, {L"背面", L"Back view", L"背面"}},
    {"view.top", 404, {L"表示", L"View", L"视图"}, {L"上面", L"Top view", L"上面"}},
    {"view.left", 405, {L"表示", L"View", L"视图"}, {L"左面", L"Left view", L"左面"}},
    {"view.right", 406, {L"表示", L"View", L"视图"}, {L"右面", L"Right view", L"右面"}},
    {"view.bottom", 407, {L"表示", L"View", L"视图"}, {L"下面", L"Bottom view", L"下面"}},
    {"view.axis", 557, {L"表示", L"View", L"视图"}, {L"座標軸の表示", L"Axis visibility", L"坐标轴显示"}},
    {"edit.undo", 400, {L"タイムライン", L"Timeline", L"时间轴"}, {L"元に戻す", L"Undo", L"撤销"}},
    {"edit.redo", 401, {L"タイムライン", L"Timeline", L"时间轴"}, {L"やり直し", L"Redo", L"重做"}},
    {"timeline.play", 408, {L"タイムライン", L"Timeline", L"时间轴"}, {L"再生・停止", L"Play / stop", L"播放/停止"}},
    {"timeline.prevFrame", 418, {L"タイムライン", L"Timeline", L"时间轴"}, {L"前のフレーム", L"Previous frame", L"上一帧"}},
    {"timeline.nextFrame", 419, {L"タイムライン", L"Timeline", L"时间轴"}, {L"次のフレーム", L"Next frame", L"下一帧"}},
    {"timeline.prevKey", 533, {L"タイムライン", L"Timeline", L"时间轴"}, {L"前のキーフレーム", L"Previous keyframe", L"上一关键帧"}},
    {"timeline.nextKey", 532, {L"タイムライン", L"Timeline", L"时间轴"}, {L"次のキーフレーム", L"Next keyframe", L"下一关键帧"}},
    {"timeline.firstFrame", 558, {L"タイムライン", L"Timeline", L"时间轴"}, {L"先頭フレーム", L"First frame", L"起始帧"}},
    {"timeline.lastFrame", 559, {L"タイムライン", L"Timeline", L"时间轴"}, {L"最終フレーム", L"Last frame", L"结束帧"}},
    {"key.rangeSelect", 415, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"範囲選択", L"Range select", L"范围选择"}},
    {"key.vSelect", 416, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"縦選択", L"V-select", L"纵选择"}},
    {"key.copy", 420, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"コピー", L"Copy", L"复制"}},
    {"key.paste", 421, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"ペースト", L"Paste", L"粘贴"}},
    {"key.reversePaste", 422, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"反転ペースト", L"Reverse paste", L"反转粘贴"}},
    {"key.delete", 423, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"キーの削除", L"Delete keyframes", L"删除关键帧"}},
    {"key.rangeScale", 424, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"拡大縮小", L"Scale range", L"帧区间缩放"}},
    {"bone.selectAll", 494, {L"ボーン", L"Bones", L"骨骼"}, {L"全て選択", L"Select all", L"全选骨骼"}},
    {"bone.selectUnregistered", 501, {L"ボーン", L"Bones", L"骨骼"}, {L"未登録を選択", L"Select unregistered", L"选择未登记骨骼"}},
    {"bone.register", 500, {L"ボーン", L"Bones", L"骨骼"}, {L"登録", L"Register", L"登记关键帧"}},
    {"bone.reset", 495, {L"ボーン", L"Bones", L"骨骼"}, {L"初期化", L"Reset", L"重置骨骼"}},
    {"bone.copy", 496, {L"ボーン", L"Bones", L"骨骼"}, {L"コピー", L"Copy", L"复制骨骼帧"}},
    {"bone.paste", 497, {L"ボーン", L"Bones", L"骨骼"}, {L"ペースト", L"Paste", L"粘贴骨骼帧"}},
    {"bone.reversePaste", 498, {L"ボーン", L"Bones", L"骨骼"}, {L"反転ペースト", L"Reverse paste", L"反转粘贴骨骼帧"}},
    {"viewport.surfacePick", 0, {L"表示", L"View", L"视图"}, {L"ビューポート表面吸取", L"Viewport surface pick", L"视口表面吸取"}},
};

// Read-only rows. Each chord is consumed before or outside shortcut_settings:
// the polling pump (letters, arrows, Delete, Enter, Tab, numpad), the window
// procedure (Alt+Enter, Esc), a menu command reachable from a letter chord,
// or a plugin. They are shown so the settings page lists the whole map; they
// are not persisted.
constexpr FixedShortcut kFixed[] = {
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"背景の黒化", L"Black background", L"黑色背景开关"}, {L"B", L"B", L"B"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"ペースト", L"Paste", L"粘贴"}, {L"Ctrl+V", L"Ctrl+V", L"Ctrl+V"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"モデル非表示", L"Character non-display", L"模型非显示"}, {L"Shift+V", L"Shift+V", L"Shift+V"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"半透明化", L"Character transparent", L"半透明化"}, {L"V", L"V", L"V"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"コピー", L"Copy", L"复制帧"}, {L"Ctrl+C", L"Ctrl+C", L"Ctrl+C"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"ボーン選択切替", L"Bone selection toggle", L"骨骼选择模式切换"}, {L"C", L"C", L"C"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"全ての表情フレーム登録", L"Register all facial frames", L"登记全部表情帧"}, {L"H", L"H", L"H"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"空フレーム挿入（ボーン/カメラ）", L"Insert frame line (bone/camera)", L"插入帧列（骨骼/相机）"}, {L"I", L"I", L"I"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"列フレーム削除（ボーン/カメラ）", L"Delete frame line (bone/camera)", L"删除帧列（骨骼/相机）"}, {L"K", L"K", L"K"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"空フレーム挿入（表情/照明）", L"Insert frame line (facial/light)", L"插入帧列（表情/照明）"}, {L"U", L"U", L"U"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"列フレーム削除（表情/照明）", L"Delete frame line (facial/light)", L"删除帧列（表情/照明）"}, {L"J", L"J", L"J"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"指定フレームへ", L"Go to frame", L"跳到指定帧"}, {L"G", L"G", L"G"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"セルフ影合成", L"Self-shadow composition", L"自身阴影合成"}, {L"Shift+G", L"Shift+G", L"Shift+G"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"高精度影の案内", L"Fine shadow notice", L"精细阴影提示"}, {L"Ctrl+G", L"Ctrl+G", L"Ctrl+G"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"変換チャンネル切替", L"Switch transform channel", L"切换变换通道"}, {L"L", L"L", L"L"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"上書き保存", L"Save", L"保存"}, {L"Ctrl+S", L"Ctrl+S", L"Ctrl+S"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"未登録ボーンを選択", L"Select unregistered bones", L"选择未登记骨骼"}, {L"S", L"S", L"S"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"再生・停止", L"Play / stop", L"播放/停止"}, {L"P", L"P", L"P"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"別フレームへペースト", L"Paste to specified frame", L"粘贴到指定帧"}, {L"F", L"F", L"F"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"やり直し", L"Redo", L"重做"}, {L"Ctrl+X", L"Ctrl+X", L"Ctrl+X"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"カメラモード", L"Camera mode", L"相机编辑模式"}, {L"X", L"X", L"X"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"元に戻す", L"Undo", L"撤销"}, {L"Ctrl+Z", L"Ctrl+Z", L"Ctrl+Z"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"照明モード", L"Light mode", L"照明编辑模式"}, {L"Z", L"Z", L"Z"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"全て選択", L"Select all bones", L"全选骨骼"}, {L"A", L"A", L"A"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"中心位置バイアス", L"Apply center position bias", L"中心位置偏移"}, {L"D", L"D", L"D"}},
    {{L"文字キー", L"Letter keys", L"字母键"}, {L"ボーンフレーム位置角度補正", L"Multiply bone frame", L"骨骼帧位置角度补正"}, {L"R", L"R", L"R"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"前のフレーム", L"Previous frame", L"上一帧"}, {L"←", L"←", L"←"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"次のフレーム", L"Next frame", L"下一帧"}, {L"→", L"→", L"→"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"前のキーフレーム", L"Previous keyframe", L"上一关键帧"}, {L"Ctrl+←", L"Ctrl+←", L"Ctrl+←"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"次のキーフレーム", L"Next keyframe", L"下一关键帧"}, {L"Ctrl+→", L"Ctrl+→", L"Ctrl+→"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"前の編集対象", L"Previous edit target", L"上一个编辑目标"}, {L"↑", L"↑", L"↑"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"次の編集対象", L"Next edit target", L"下一个编辑目标"}, {L"↓", L"↓", L"↓"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"キーの削除", L"Delete selected keyframes", L"删除选中关键帧"}, {L"Delete", L"Delete", L"Delete"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"キー登録", L"Register keyframe", L"登记关键帧"}, {L"Enter", L"Enter", L"Enter"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"パネルのフォーカス移動", L"Move panel focus", L"切换面板焦点"}, {L"Tab", L"Tab", L"Tab"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"逆方向へフォーカス移動", L"Move focus backwards", L"反向切换焦点"}, {L"Shift+Tab", L"Shift+Tab", L"Shift+Tab"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"自動補間の切替", L"Toggle automatic interpolation", L"切换自动插值"}, {L"]", L"]", L"]"}},
    {{L"編集キー", L"Edit keys", L"编辑键"}, {L"全画面解除・録画終了", L"Leave fullscreen / stop recording", L"退出全屏／结束录制"}, {L"Esc", L"Esc", L"Esc"}},
    {{L"テンキー", L"Numpad", L"小键盘"}, {L"正面プリセット", L"Front view preset", L"正面视角预设"}, {L"テンキー2", L"Numpad 2", L"小键盘2"}},
    {{L"テンキー", L"Numpad", L"小键盘"}, {L"ヨー +90°", L"Yaw +90°", L"偏航 +90°"}, {L"テンキー4", L"Numpad 4", L"小键盘4"}},
    {{L"テンキー", L"Numpad", L"小键盘"}, {L"ヨー −90°", L"Yaw -90°", L"偏航 −90°"}, {L"テンキー6", L"Numpad 6", L"小键盘6"}},
    {{L"テンキー", L"Numpad", L"小键盘"}, {L"ヨー 180°", L"Yaw 180°", L"偏航 180°"}, {L"テンキー8", L"Numpad 8", L"小键盘8"}},
    {{L"テンキー", L"Numpad", L"小键盘"}, {L"上面図", L"Top view", L"顶视图"}, {L"テンキー5", L"Numpad 5", L"小键盘5"}},
    {{L"テンキー", L"Numpad", L"小键盘"}, {L"ローアングル", L"Low angle view", L"近地视角"}, {L"テンキー1", L"Numpad 1", L"小键盘1"}},
    {{L"テンキー", L"Numpad", L"小键盘"}, {L"視点リセット", L"Reset view", L"视角重置"}, {L"テンキー0", L"Numpad 0", L"小键盘0"}},
    {{L"その他", L"Other", L"其他"}, {L"フルスクリーン", L"Fullscreen", L"全屏切换"}, {L"Alt+Enter", L"Alt+Enter", L"Alt+Enter"}},
    {{L"その他", L"Other", L"其他"}, {L"ビューポートモデル吸取（一覧項目から開始・Esc で解除）", L"Viewport model pick (combo item / Esc to cancel)", L"视口模型吸取（下拉菜单选择 / Esc 取消）"}, {L"[ビューポート吸取] / Esc", L"[Viewport Pick] / Esc", L"[视口吸取] / Esc"}},
    {{L"その他", L"Other", L"其他"}, {L"MMV エフェクト有効化（プラグイン）", L"MMV effect toggle (plugin)", L"MMV 效果启用（插件）"}, {L"Ctrl+Shift+E", L"Ctrl+Shift+E", L"Ctrl+Shift+E"}},
    {{L"その他", L"Other", L"其他"}, {L"曲線エディタのショートカット（エディタ内の説明を参照）", L"Curve editor keys (see the editor's own help)", L"曲线编辑器快捷键（见编辑器内说明）"}, {L"—", L"—", L"—"}},
};

constexpr std::size_t kActionCount = std::size(kActions);
constexpr std::size_t kSurfacePick = kActionCount - 1;
static_assert(kActions[kSurfacePick].command == 0);
constexpr WORD kDefaultPick = MAKEWORD(VK_RBUTTON, HOTKEYF_ALT);
constexpr const wchar_t *kLeftClick[3] = {L"左クリック", L"Left click", L"左键单击"};
constexpr const wchar_t *kRightClick[3] = {L"右クリック", L"Right click", L"右键单击"};
constexpr const wchar_t *kPickHint[3] = {
    L"ボーンを選択し、キーを押しながら別のモデルの表面をクリックします。右ドラッグは視点操作です。F10 はメニュー用です。",
    L"Select a bone, hold the key and click another model. Right drag still controls the view. F10 is reserved for menus.",
    L"选中骨骼，按住组合键并单击另一模型的表面。右键拖动仍控制视图。F10 保留给菜单。"};
constexpr const wchar_t *kLeftHint[3] = {
    L"ボーン選択時はこのクリックで表面を吸取します。選択モードの Shift または Ctrl ドラッグは範囲選択のままです。",
    L"With a bone selected, this click picks a surface instead of selecting a bone. Shift or Ctrl drag still box-selects in selection mode.",
    L"已选中骨骼时，此组合单击会吸取表面，原来的选骨操作让位给吸取。选择模式下按住 Shift 或 Ctrl 拖动仍可框选。"};
constexpr const wchar_t *kOccupied[3] = {L"競合する操作　", L"Conflicts with ", L"与以下操作冲突　"};
constexpr const wchar_t *kShortcutTitle[3] = {L"ショートカット設定", L"Keyboard shortcuts", L"快捷键设置"};
constexpr const wchar_t *kShortcutCaption[3] = {L"ショートカット", L"Shortcuts", L"快捷键"};
constexpr const wchar_t *kHintText[3] = {
    L"F1～F24 と Ctrl・Shift を組み合わせられます。Backspace で解除。文字キー・方向キー・Delete・Enter などは固定で、ここでは変更できません。",
    L"Use F1–F24 with optional Ctrl or Shift; Backspace clears. Letter keys, arrows, Delete and Enter are fixed shortcuts and cannot be changed here.",
    L"只能使用 F1～F24，可加 Ctrl 或 Shift，退格键清除。字母键、方向键、Delete、Enter 等是固定快捷键，不能在这里修改。"};
constexpr const wchar_t *kActionLabel[3] = {L"動作(&A)", L"&Action", L"操作(&A)"};
constexpr const wchar_t *kKeyLabel[3] = {L"キー(&K)", L"Shor&tcut", L"快捷键(&K)"};
constexpr const wchar_t *kSaveText[3] = {L"保存", L"Save", L"保存"};
constexpr const wchar_t *kCancelText[3] = {L"キャンセル", L"Cancel", L"取消"};
constexpr const wchar_t *kInvalidText[3] = {
    L"このキーは使用中か、設定できません。F1～F24（Ctrl・Shift 可）だけを使えます。",
    L"This key is in use or unsupported. Use only F1–F24 with optional Ctrl or Shift.",
    L"此组合已占用或不受支持。只能使用 F1～F24（可加 Ctrl 或 Shift）。"};
constexpr const wchar_t *kReadFailure[3] = {
    L"ショートカット設定を開けません。", L"Could not open keyboard settings.", L"无法读取快捷键设置。"};
constexpr const wchar_t *kWriteFailure[3] = {
    L"保存できません。設定を開き直してください。", L"Could not save. Reopen settings and try again.",
    L"保存失败。请重新打开设置后重试。"};
constexpr const wchar_t *kOpenGroup[3] = {L"変更できるショートカット", L"Editable shortcuts", L"可修改的快捷键"};
constexpr const wchar_t *kFixedGroup[3] = {L"固定ショートカット", L"Fixed shortcuts", L"固定快捷键"};

int Language(int value) { return value < 0 ? 0 : value > 2 ? 2 : value; }
const wchar_t *Local(const wchar_t *const texts[3], int language) {
    return texts[Language(language)];
}

using Bindings = std::vector<WORD>;
Bindings Defaults() {
    Bindings result(kActionCount, 0);
    result[kSurfacePick] = kDefaultPick;
    return result;
}
struct Config {
    Bindings bindings = Defaults();
    std::optional<std::string> original;
};
std::optional<Bindings> cached;
thread_local std::array<bool, VK_F24 - VK_F1 + 1> consumedFunctions{};

void Error(HWND owner, int language, const wchar_t *const texts[3]) {
    MessageBoxW(owner, Local(texts, language), Local(kShortcutCaption, language), MB_OK | MB_ICONWARNING);
}

// Letter keys and the numeric keypad are polled independently by the legacy
// input pump. Its handlers cannot be suppressed by consuming a WM_KEYDOWN,
// so only function keys (plus Ctrl/Shift) are offered for rebinding.
// Mouse bindings store the button in the low byte. The high byte holds
// either HOTKEYF modifiers or the VK of the function key held on click.
bool FunctionKey(unsigned key) { return key >= VK_F1 && key <= VK_F24 && key != VK_F10; }
bool Supported(std::size_t action, unsigned chord) {
    if (!chord)
        return true;
    if (chord > 0xffff) return false;
    const auto key = LOBYTE(chord);
    const auto mods = HIBYTE(chord);
    if (action == kSurfacePick) {
        if (FunctionKey(mods)) return key == VK_LBUTTON;
        return (key == VK_LBUTTON || key == VK_RBUTTON) && mods &&
            !(mods & ~(HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT));
    }
    return !(mods & ~(HOTKEYF_SHIFT | HOTKEYF_CONTROL)) && key >= VK_F1 &&
           key <= VK_F24 && !(key == VK_F10 && !HIBYTE(chord));
}

// F8 fires on key down, before an F8 + left click can be distinguished.
// Ctrl+F8, for example, remains available because modifiers match exactly.
WORD Trigger(WORD chord) {
    return LOBYTE(chord) == VK_LBUTTON && FunctionKey(HIBYTE(chord)) ? HIBYTE(chord) : chord;
}
unsigned PluginModifiers(WORD chord) {
    const auto mods = HIBYTE(chord);
    if (FunctionKey(mods)) return MMS_UI_KEYMOD_FUNCTION(mods - VK_F1 + 1);
    return ((mods & HOTKEYF_CONTROL) ? MMS_UI_KEYMOD_CTRL : 0u) |
           ((mods & HOTKEYF_SHIFT) ? MMS_UI_KEYMOD_SHIFT : 0u) |
           ((mods & HOTKEYF_ALT) ? MMS_UI_KEYMOD_ALT : 0u);
}
std::string PluginConflict(std::size_t action, WORD chord) {
    return plugins::ShortcutConflict(LOBYTE(chord), PluginModifiers(chord), action == kSurfacePick);
}
std::wstring Conflict(const Bindings &bindings, std::size_t action, WORD chord, int language) {
    if (!chord) return {};
    for (std::size_t i = 0; i < bindings.size(); ++i) {
        if (i != action && Trigger(bindings[i]) == Trigger(chord))
            return Local(kActions[i].label, language);
    }
    const auto plugin = PluginConflict(action, chord);
    if (plugin.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, plugin.data(), int(plugin.size()), nullptr, 0);
    std::wstring result(count, L' ');
    MultiByteToWideChar(CP_UTF8, 0, plugin.data(), int(plugin.size()), result.data(), count);
    return result;
}

Bindings Decode(const plugins::Json &obj, bool importing = false) {
    if (obj.kind != plugins::Json::Object)
        throw std::invalid_argument("bindings");
    Bindings result = Defaults();
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto it = obj.object.find(kActions[i].id);
        if (it == obj.object.end())
            continue;
        const auto value = it->second.UInt();
        if (!Supported(i, value))
            throw std::invalid_argument("key");
        result[i] = static_cast<WORD>(value);
    }
    std::set<WORD> triggers;
    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto chord = result[i];
        if (chord && !triggers.insert(Trigger(chord)).second)
            throw std::invalid_argument("duplicate");
        if (importing && chord && !PluginConflict(i, chord).empty())
            throw std::invalid_argument("plugin shortcut");
    }
    return result;
}
Config Read() {
    std::string text;
    const auto status = system_settings::ReadSection("shortcuts", text);
    if (status == system_settings::Result::Missing)
        return {};
    if (status != system_settings::Result::Ok)
        throw std::runtime_error("read");
    return {Decode(plugins::Json::Parse(text)), text};
}
std::string Encode(const Config &config) {
    auto obj = plugins::Json::Parse(config.original.value_or("{}"));
    for (std::size_t i = 0; i < config.bindings.size(); ++i)
        obj.object[kActions[i].id] = plugins::Json::Parse(std::to_string(config.bindings[i]));
    return settings_json::Serialize(obj);
}
void Save(const Config &config, const plugins::Json *imported = nullptr) {
    auto object = plugins::Json::Parse(Encode(config));
    if (imported) {
        for (const auto &field : imported->object)
            object.object[field.first] = field.second;
    }
    const auto result = system_settings::CompareExchangeSection(
        "shortcuts", config.original ? &*config.original : nullptr, settings_json::Serialize(object));
    if (result != system_settings::Result::Ok)
        throw std::runtime_error("write");
    cached = config.bindings;
}
// Use the same defaults in the catalog and the viewport if a file is unreadable.
const Bindings &DisplayBindings() {
    if (!cached) {
        try {
            cached = Read().bindings;
        } catch (...) {
            cached = Defaults();
        }
    }
    return *cached;
}
std::wstring RowText(const wchar_t *const group[3], const wchar_t *const label[3], const wchar_t *keys,
                     int language) {
    std::wstring text = Local(group, language);
    text += L" · ";
    text += Local(label, language);
    text += L"    ";
    text += keys;
    return text;
}
std::wstring BindingText(unsigned chord, int language) {
    if (!chord) return Local(kUnset, language);
    const auto mods = HIBYTE(chord);
    const auto key = LOBYTE(chord);
    std::wstring text;
    if (FunctionKey(mods)) text = L"F" + std::to_wstring(mods - VK_F1 + 1) + L"+";
    else {
        if (mods & HOTKEYF_CONTROL) text += L"Ctrl+";
        if (mods & HOTKEYF_SHIFT) text += L"Shift+";
        if (mods & HOTKEYF_ALT) text += L"Alt+";
    }
    if (key == VK_LBUTTON || key == VK_RBUTTON)
        text += Local(key == VK_LBUTTON ? kLeftClick : kRightClick, language);
    else if (key >= VK_F1 && key <= VK_F24)
        text += L"F" + std::to_wstring(key - VK_F1 + 1);
    else text += static_cast<wchar_t>(key);
    return text;
}
void FillList(HWND list, int language, const Bindings &bindings) {
    for (std::size_t i = 0; i < kActionCount; ++i)
        SendMessageW(list, LB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(
                RowText(kActions[i].group, kActions[i].label, BindingText(bindings[i], language).c_str(), language)
                    .c_str()));
    // A listbox copies item text before returning; the temporary above can die.
}
void ReplaceRow(HWND list, int index, const wchar_t *text) {
    const LRESULT selected = SendMessageW(list, LB_GETCURSEL, 0, 0);
    std::wstring copy = text ? text : L"";
    SendMessageW(list, LB_DELETESTRING, index, 0);
    SendMessageW(list, LB_INSERTSTRING, index, reinterpret_cast<LPARAM>(copy.c_str()));
    SendMessageW(list, LB_SETCURSEL, selected, 0);
}

struct Editor {
    int language;
    Config config;
    int selected = 0;
};
constexpr int actionsId = 101, bindingId = 102, mouseId = 103;
WORD MouseSelection(HWND dialog) {
    const auto row = SendDlgItemMessageW(dialog, mouseId, CB_GETCURSEL, 0, 0);
    return static_cast<WORD>(SendDlgItemMessageW(dialog, mouseId, CB_GETITEMDATA, row, 0));
}
void ShowMouseHint(HWND dialog, const Editor &editor, WORD key) {
    const auto conflict = Conflict(editor.config.bindings, kSurfacePick, key, editor.language);
    if (!conflict.empty()) {
        const auto text = std::wstring(Local(kOccupied, editor.language)) + conflict;
        SetDlgItemTextW(dialog, 112, text.c_str());
    } else {
        SetDlgItemTextW(dialog, 112, Local(LOBYTE(key) == VK_LBUTTON ? kLeftHint : kPickHint, editor.language));
    }
}
void ShowBinding(HWND dialog, const Editor& editor) {
    const bool mouse = editor.selected == kSurfacePick;
    const auto key = editor.config.bindings[editor.selected];
    const auto combo = GetDlgItem(dialog, mouseId);
    ShowWindow(GetDlgItem(dialog, bindingId), mouse ? SW_HIDE : SW_SHOW);
    ShowWindow(combo, mouse ? SW_SHOW : SW_HIDE);
    if (!mouse) {
        SetDlgItemTextW(dialog, 112, Local(kHintText, editor.language));
        SendDlgItemMessageW(dialog, bindingId, HKM_SETHOTKEY, key, 0);
        return;
    }
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    const auto add = [&](WORD chord) {
        const auto text = BindingText(chord, editor.language);
        const auto row = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        SendMessageW(combo, CB_SETITEMDATA, row, chord);
        if (chord == key) SendMessageW(combo, CB_SETCURSEL, row, 0);
    };
    add(0);
    for (int button : {VK_RBUTTON, VK_LBUTTON})
        for (int mods : {HOTKEYF_ALT, HOTKEYF_CONTROL, HOTKEYF_SHIFT, HOTKEYF_CONTROL | HOTKEYF_SHIFT,
                         HOTKEYF_CONTROL | HOTKEYF_ALT, HOTKEYF_SHIFT | HOTKEYF_ALT,
                         HOTKEYF_CONTROL | HOTKEYF_SHIFT | HOTKEYF_ALT})
            add(MAKEWORD(button, mods));
    for (int vk = VK_F1; vk <= VK_F24; ++vk)
        if (FunctionKey(vk)) add(MAKEWORD(VK_LBUTTON, vk));
    ShowMouseHint(dialog, editor, key);
}
INT_PTR CALLBACK Dialog(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto *s = reinterpret_cast<Editor *>(GetWindowLongPtrW(w, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        s = reinterpret_cast<Editor *>(lp);
        SetWindowLongPtrW(w, DWLP_USER, reinterpret_cast<LONG_PTR>(s));
        const int l = s->language;
        SetWindowTextW(w, Local(kShortcutTitle, l));
        SetDlgItemTextW(w, 110, Local(kActionLabel, l));
        SetDlgItemTextW(w, 111, Local(kKeyLabel, l));
        SetDlgItemTextW(w, IDOK, Local(kSaveText, l));
        SetDlgItemTextW(w, IDCANCEL, Local(kCancelText, l));
        const auto list = GetDlgItem(w, actionsId);
        const auto hotkey = GetDlgItem(w, bindingId);
        const auto font = reinterpret_cast<HFONT>(SendMessageW(w, WM_GETFONT, 0, 0));
        if (font) {
            SendMessageW(list, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            SendMessageW(hotkey, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        FillList(list, l, s->config.bindings);
        SendMessageW(list, LB_SETCURSEL, 0, 0);
        ShowBinding(w, *s);
        SetFocus(list);
        return TRUE;
    }
    if (!s)
        return FALSE;
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(w, IDCANCEL);
        return TRUE;
    }
    if (msg != WM_COMMAND)
        return FALSE;
    if (LOWORD(wp) == mouseId && HIWORD(wp) == CBN_SELCHANGE && s->selected == kSurfacePick) {
        ShowMouseHint(w, *s, MouseSelection(w));
        return TRUE;
    }
    const bool switching = LOWORD(wp) == actionsId && HIWORD(wp) == LBN_SELCHANGE;
    if (!switching && LOWORD(wp) != IDOK)
        return FALSE;
    const bool mouse = s->selected == kSurfacePick;
    const WORD key = mouse ? MouseSelection(w) :
        static_cast<WORD>(SendDlgItemMessageW(w, bindingId, HKM_GETHOTKEY, 0, 0));
    const bool valid = Supported(s->selected, key);
    const auto conflict = valid && key != s->config.bindings[s->selected] ?
        Conflict(s->config.bindings, s->selected, key, s->language) : std::wstring{};
    if (!valid || !conflict.empty()) {
        if (!valid) Error(w, s->language, kInvalidText);
        else MessageBoxW(w, (std::wstring(Local(kOccupied, s->language)) + conflict).c_str(),
                         Local(kShortcutCaption, s->language), MB_OK | MB_ICONWARNING);
        SendDlgItemMessageW(w, actionsId, LB_SETCURSEL, s->selected, 0);
        SetFocus(GetDlgItem(w, mouse ? mouseId : bindingId));
        return TRUE;
    }
    const int previous = s->selected;
    s->config.bindings[previous] = key;
    ReplaceRow(GetDlgItem(w, actionsId), previous,
               RowText(kActions[previous].group, kActions[previous].label, BindingText(key, s->language).c_str(),
                       s->language)
                   .c_str());
    if (switching) {
        s->selected = static_cast<int>(SendDlgItemMessageW(w, actionsId, LB_GETCURSEL, 0, 0));
        if (s->selected < 0)
            s->selected = previous;
        ShowBinding(w, *s);
    } else {
        try {
            Save(s->config);
            EndDialog(w, IDOK);
        } catch (...) {
            Error(w, s->language, kWriteFailure);
        }
    }
    return TRUE;
}
void ExportFile(const std::filesystem::path &target, const std::string &text) {
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(target.parent_path().c_str(), L"mks", 0, temporary))
        throw std::runtime_error("temporary");
    try {
        std::ofstream out(std::filesystem::path(temporary), std::ios::binary | std::ios::trunc);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << text;
        out.close();
        if (!MoveFileExW(temporary, target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("publish");
    } catch (...) {
        DeleteFileW(temporary);
        throw;
    }
}
} // namespace

const std::vector<EditableAction> &EditableActions() {
    static const std::vector<EditableAction> table(std::begin(kActions), std::end(kActions));
    return table;
}
const std::vector<FixedShortcut> &FixedShortcuts() {
    static const std::vector<FixedShortcut> table(std::begin(kFixed), std::end(kFixed));
    return table;
}
std::wstring ChordText(unsigned chord) {
    return chord ? BindingText(chord, 1) : std::wstring{};
}
WORD SurfacePickChord() { return DisplayBindings()[kSurfacePick]; }
void ObserveFunctionKey(const MSG &message, bool consumed) {
    if (message.wParam < VK_F1 || message.wParam > VK_F24) return;
    if ((message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN) &&
        !(message.lParam & (LPARAM(1) << 30)))
        consumedFunctions[message.wParam - VK_F1] = consumed;
}
bool MatchesSurfacePick(unsigned button, WPARAM mouseFlags) {
    const WORD chord = SurfacePickChord();
    if (LOBYTE(chord) != button) return false;
    const auto held = HIBYTE(chord);
    const auto mods = ((mouseFlags & MK_CONTROL) ? HOTKEYF_CONTROL : 0) |
                      ((mouseFlags & MK_SHIFT) ? HOTKEYF_SHIFT : 0) |
                      ((GetKeyState(VK_MENU) & 0x8000) ? HOTKEYF_ALT : 0);
    if (FunctionKey(held)) {
        if (mods || !(GetKeyState(held) & 0x8000) || consumedFunctions[held - VK_F1]) return false;
    } else if (mods != held) return false;
    // A plugin may have registered or changed a binding since the editor closed.
    return PluginConflict(kSurfacePick, chord).empty();
}
std::wstring EditableText(std::size_t index, int language) {
    if (index >= kActionCount)
        return {};
    return RowText(kActions[index].group, kActions[index].label,
                   BindingText(DisplayBindings()[index], language).c_str(), language);
}
std::wstring FixedText(std::size_t index, int language) {
    const auto &rows = FixedShortcuts();
    if (index >= rows.size())
        return {};
    return RowText(rows[index].group, rows[index].label, Local(rows[index].keys, language), language);
}
void Reload() { cached.reset(); }
bool ValidSection(std::string_view json) {
    try {
        Decode(plugins::Json::Parse(json), true);
        return true;
    } catch (...) {
        return false;
    }
}
void Show(MMDApp *app, HWND owner) {
    try {
        Editor state{app->EnglishUI(), Read()};
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_HOTKEY_CLASS};
        InitCommonControlsEx(&controls);
        if (UiDialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kDialogResource), owner, Dialog,
                              reinterpret_cast<LPARAM>(&state)) == -1)
            throw std::runtime_error("dialog");
    } catch (...) {
        Error(owner, app->EnglishUI(), kReadFailure);
    }
}
void Transfer(MMDApp *app, HWND owner, bool importing) {
    const int l = app->EnglishUI();
    wchar_t path[32768]{};
    if (!importing)
        wcscpy_s(path, L"MMS-shortcuts.json");
    OPENFILENAMEW file{sizeof(file)};
    file.hwndOwner = owner;
    file.lpstrFile = path;
    file.nMaxFile = std::size(path);
    file.lpstrFilter = L"JSON (*.json)\0*.json\0";
    file.lpstrDefExt = L"json";
    file.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (importing ? OFN_FILEMUSTEXIST : OFN_OVERWRITEPROMPT);
    if (!(importing ? GetOpenFileNameW(&file) : GetSaveFileNameW(&file)))
        return;
    if (!TransferFile(path, importing))
        Error(owner, l, importing ? kReadFailure : kWriteFailure);
}
bool TransferFile(const std::filesystem::path &path, bool importing) {
    try {
        const auto live = system_settings::Path();
        std::error_code ec;
        if (path.lexically_normal() == live.lexically_normal() || std::filesystem::equivalent(path, live, ec))
            return false;
        auto current = Read();
        if (importing) {
            auto document = plugins::Json::Parse(plugins::ReadFile(path, 65536));
            if (document.At("format").String() != "mms-shortcuts" || document.At("version").UInt() != 1)
                throw std::invalid_argument("format");
            current.bindings = Decode(document.At("bindings"), true);
            Save(current, &document.At("bindings"));
        } else
            ExportFile(path, "{\"format\":\"mms-shortcuts\",\"version\":1,\"bindings\":" + Encode(current) + "}\n");
        return true;
    } catch (...) {
        return false;
    }
}
bool Handle(MMDApp *app, const MSG &msg) {
    if (msg.message != WM_KEYDOWN || msg.wParam < VK_F1 || msg.wParam > VK_F24 || (msg.lParam & (1LL << 30)))
        return false;
    HWND main = app->MainWindow(), floating = app->FloatingWindow();
    if (msg.hwnd != main && !IsChild(main, msg.hwnd) &&
        (!floating || (msg.hwnd != floating && !IsChild(floating, msg.hwnd))))
        return false;
    if (!IsWindowEnabled(main) || (GetKeyState(VK_MENU) & 0x8000))
        return false;
    wchar_t cls[32]{};
    GetClassNameW(msg.hwnd, cls, std::size(cls));
    if (!_wcsicmp(cls, L"EDIT") || !_wcsnicmp(cls, L"RICHEDIT", 8) || !_wcsicmp(cls, L"COMBOBOX"))
        return false;
    try {
        if (!cached)
            cached = Read().bindings;
    } catch (...) {
        return false;
    }
    BYTE mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000)
        mods |= HOTKEYF_CONTROL;
    if (GetKeyState(VK_SHIFT) & 0x8000)
        mods |= HOTKEYF_SHIFT;
    const auto chord = MAKEWORD(msg.wParam, mods);
    for (std::size_t i = 0; i < cached->size(); ++i) {
        if (!kActions[i].command || (*cached)[i] != chord)
            continue;
        auto button = GetDlgItem(main, kActions[i].command);
        if (!button || !IsWindowEnabled(button))
            return false;
        SendMessageW(button, BM_CLICK, 0, 0);
        return true;
    }
    return false;
}
} // namespace mikumikustudio::shortcut_settings
