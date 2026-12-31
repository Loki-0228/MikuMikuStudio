#include "mikumikustudio/shortcut_settings.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/keyboard_input.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "../app/bone_hierarchy_select.hpp"
#include "../app/settings_json.hpp"
#include "../plugins/shortcut_conflict.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include <imm.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>

namespace mikumikustudio::shortcut_settings {
namespace {
constexpr int kDialogResource = 9282;
constexpr int kListId = 101;
constexpr int kClearId = 104;
constexpr int kHeaderId = 110;
constexpr int kHintId = 112;

constexpr int kColName = 0;
constexpr int kColDesc = 1;
constexpr int kColKey = 2;
constexpr int kColRecord = 3;

// Languages follow MMDApp::EnglishUI(): 0 Japanese, 1 English, 2 Chinese.
constexpr const wchar_t *kUnset[3] = {L"未設定", L"Not set", L"未设置"};
constexpr const wchar_t *kColHeaders[4][3] = {
    {L"操作名", L"Shortcut name", L"快捷键名称"},
    {L"説明", L"Description", L"描述"},
    {L"現在のキー", L"Current key", L"当前按键"},
    {L"", L"", L""},
};
constexpr const wchar_t *kRecordBtn[3] = {L"登録", L"Record", L"录制"};
constexpr const wchar_t *kRecordingBtn[3] = {L"入力待ち…", L"Recording…", L"录制中…"};
constexpr const wchar_t *kClearText[3] = {L"解除", L"Clear", L"清除"};
constexpr const wchar_t *kHeaderHint[3] = {
    L"各行の「登録」をクリックして、任意のキーボード・マウス入力を設定できます。",
    L"Click Record on any row to capture any keyboard or mouse shortcut.",
    L"点击任意行的“录制”按钮，即可捕获任意键盘或鼠标快捷键。",
};
constexpr const wchar_t *kRecordingHint[3] = {
    L"入力待ち：任意のキー（Ctrl/Shift/Alt 併用可）またはマウスボタンを押してください。Esc でキャンセル、Backspace で解除。",
    L"Listening: press any key (with optional Ctrl/Shift/Alt) or mouse button. Esc cancels, Backspace clears.",
    L"正在录制：请按下任意键盘按键（可加 Ctrl/Shift/Alt）或鼠标按键。按 Esc 取消，按 Backspace 清除。",
};
constexpr const wchar_t *kHintText[3] = {
    L"任意のキー・マウスボタンを設定できます。Esc で入力キャンセル、Backspace または「解除」で未設定に戻します。",
    L"Any key or mouse button can be bound. Use Esc to cancel recording, Backspace or Clear to unbind.",
    L"支持自由绑定任意键盘或鼠标按键。录制时按 Esc 取消，按 Backspace 或点击“清除”可解除绑定。",
};
constexpr const wchar_t *kOccupied[3] = {L"競合する操作　", L"Conflicts with ", L"与以下操作冲突　"};
constexpr const wchar_t *kShortcutTitle[3] = {L"ショートカット設定", L"Keyboard shortcuts", L"快捷键设置"};
constexpr const wchar_t *kShortcutCaption[3] = {L"ショートカット", L"Shortcuts", L"快捷键"};
constexpr const wchar_t *kSaveText[3] = {L"保存", L"Save", L"保存"};
constexpr const wchar_t *kCancelText[3] = {L"キャンセル", L"Cancel", L"取消"};
constexpr const wchar_t *kInvalidText[3] = {
    L"このキーは使用中か、設定できません。",
    L"This key combination is in use or unsupported.",
    L"此按键组合已占用或不受支持。",
};
constexpr const wchar_t *kReadFailure[3] = {
    L"ショートカット設定を開けません。", L"Could not open keyboard settings.", L"无法读取快捷键设置。"};
constexpr const wchar_t *kWriteFailure[3] = {
    L"保存できません。設定を開き直してください。", L"Could not save. Reopen settings and try again.",
    L"保存失败。请重新打开设置后重试。"};

constexpr const wchar_t *kLeftClick[3] = {L"左クリック", L"Left click", L"左键"};
constexpr const wchar_t *kRightClick[3] = {L"右クリック", L"Right click", L"右键"};
constexpr const wchar_t *kMiddleClick[3] = {L"中クリック", L"Middle click", L"中键"};
constexpr const wchar_t *kX1Click[3] = {L"マウス戻る (X1)", L"Mouse X1", L"鼠标侧键1"};
constexpr const wchar_t *kX2Click[3] = {L"マウス進む (X2)", L"Mouse X2", L"鼠标侧键2"};
constexpr const wchar_t *kNumpadPrefix[3] = {L"テンキー", L"Numpad ", L"小键盘"};

constexpr const wchar_t *kPickHint[3] = {
    L"キーを押しながらモデル（設定でボーン）をクリックします。裸の左・右クリックは設定できません。F10 はメニュー用です。",
    L"Hold the key and click a model (or a bone when enabled in Viewport settings). Unmodified left/right clicks are reserved. F10 is reserved for menus.",
    L"按住组合键并单击物体（或在视口设置中切换为吸取骨骼）。不支持裸左键/右键。F10 保留给菜单。"};
constexpr const wchar_t *kLeftHint[3] = {
    L"このクリックで吸取を実行します。選択モードの Shift または Ctrl ドラッグは範囲選択のままです。",
    L"This click triggers viewport pick. Shift or Ctrl drag still box-selects in selection mode.",
    L"此组合单击会执行视口吸取。选择模式下按住 Shift 或 Ctrl 拖动仍可框选。"};

// Editable actions. Indices 0..29 preserve their original order so existing
// callers/tests (such as [6] == "view.axis" / command 557) keep working.
constexpr EditableAction kActions[] = {
    {"view.front", 402, {L"表示", L"View", L"视图"}, {L"正面", L"Front view", L"正面"},
     {L"視点を正面に切り替えます。", L"Switch the camera to the front view.", L"切换视图到正面视角。"}},
    {"view.back", 403, {L"表示", L"View", L"视图"}, {L"背面", L"Back view", L"背面"},
     {L"視点を背面に切り替えます。", L"Switch the camera to the back view.", L"切换视图到背面视角。"}},
    {"view.top", 404, {L"表示", L"View", L"视图"}, {L"上面", L"Top view", L"上面"},
     {L"視点を上面に切り替えます。", L"Switch the camera to the top view.", L"切换视图到顶面视角。"}},
    {"view.left", 405, {L"表示", L"View", L"视图"}, {L"左面", L"Left view", L"左面"},
     {L"視点を左面に切り替えます。", L"Switch the camera to the left view.", L"切换视图到左侧视角。"}},
    {"view.right", 406, {L"表示", L"View", L"视图"}, {L"右面", L"Right view", L"右面"},
     {L"視点を右面に切り替えます。", L"Switch the camera to the right view.", L"切换视图到右侧视角。"}},
    {"view.bottom", 407, {L"表示", L"View", L"视图"}, {L"下面", L"Bottom view", L"下面"},
     {L"視点を下面に切り替えます。", L"Switch the camera to the bottom view.", L"切换视图到底面视角。"}},
    {"view.axis", 557, {L"表示", L"View", L"视图"}, {L"座標軸の表示", L"Axis visibility", L"坐标轴显示"},
     {L"座標軸グリッドの表示を切り替えます。", L"Toggle visibility of the world coordinate axes.", L"切换世界坐标轴网格显示。"}},
    {"edit.undo", 400, {L"タイムライン", L"Timeline", L"时间轴"}, {L"元に戻す", L"Undo", L"撤销"},
     {L"直前の編集操作を取り消します。", L"Undo the most recent edit operation.", L"撤销上一步编辑操作。"}},
    {"edit.redo", 401, {L"タイムライン", L"Timeline", L"时间轴"}, {L"やり直し", L"Redo", L"重做"},
     {L"取り消した編集操作をやり直します。", L"Redo the last undone edit operation.", L"重做已撤销的编辑操作。"}},
    {"timeline.play", 408, {L"タイムライン", L"Timeline", L"时间轴"}, {L"再生・停止", L"Play / stop", L"播放/停止"},
     {L"タイムラインの再生と停止を切り替えます。", L"Toggle timeline playback.", L"切换时间轴播放与停止。"}},
    {"timeline.prevFrame", 418, {L"タイムライン", L"Timeline", L"时间轴"}, {L"前のフレーム", L"Previous frame", L"上一帧"},
     {L"現在フレームを 1 フレーム戻します。", L"Step the timeline back by one frame.", L"将当前帧向前移动一帧。"}},
    {"timeline.nextFrame", 419, {L"タイムライン", L"Timeline", L"时间轴"}, {L"次のフレーム", L"Next frame", L"下一帧"},
     {L"現在フレームを 1 フレーム進めます。", L"Step the timeline forward by one frame.", L"将当前帧向后移动一帧。"}},
    {"timeline.prevKey", 533, {L"タイムライン", L"Timeline", L"时间轴"}, {L"前のキーフレーム", L"Previous keyframe", L"上一关键帧"},
     {L"前の登録キーフレームへ移動します。", L"Jump to the previous registered keyframe.", L"跳转到上一个已登记的关键帧。"}},
    {"timeline.nextKey", 532, {L"タイムライン", L"Timeline", L"时间轴"}, {L"次のキーフレーム", L"Next keyframe", L"下一关键帧"},
     {L"次の登録キーフレームへ移動します。", L"Jump to the next registered keyframe.", L"跳转到下一个已登记的关键帧。"}},
    {"timeline.firstFrame", 558, {L"タイムライン", L"Timeline", L"时间轴"}, {L"先頭フレーム", L"First frame", L"起始帧"},
     {L"タイムラインの先頭（フレーム 0）へ移動します。", L"Jump to the first frame (frame 0).", L"跳转到起始帧（第 0 帧）。"}},
    {"timeline.lastFrame", 559, {L"タイムライン", L"Timeline", L"时间轴"}, {L"最終フレーム", L"Last frame", L"结束帧"},
     {L"タイムラインの最終フレームへ移動します。", L"Jump to the last frame of the timeline.", L"跳转到时间轴的最后一帧。"}},
    {"key.rangeSelect", 415, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"範囲選択", L"Range select", L"范围选择"},
     {L"指定したフレーム範囲のキーを選択します。", L"Select keyframes within the entered frame range.", L"选中指定帧范围内的关键帧。"}},
    {"key.vSelect", 416, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"縦選択", L"V-select", L"纵选择"},
     {L"現在フレーム列のキーを縦に選択します。", L"Select all keyframes in the current frame column.", L"纵向选中当前帧列的关键帧。"}},
    {"key.copy", 420, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"コピー", L"Copy", L"复制"},
     {L"選択中のタイムラインキーをコピーします。", L"Copy selected timeline keyframes.", L"复制当前选中的时间轴关键帧。"}},
    {"key.paste", 421, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"ペースト", L"Paste", L"粘贴"},
     {L"コピーしたキーを現在フレームへ貼り付けます。", L"Paste copied keyframes at the current frame.", L"将复制的关键帧粘贴到当前帧。"}},
    {"key.reversePaste", 422, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"反転ペースト", L"Reverse paste", L"反转粘贴"},
     {L"左右を反転してキーを貼り付けます。", L"Paste copied keyframes mirrored left-to-right.", L"左右镜像反转粘贴复制的关键帧。"}},
    {"key.delete", 423, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"キーの削除", L"Delete keyframes", L"删除关键帧"},
     {L"選択中のキーフレームを削除します。", L"Delete the selected keyframes.", L"删除选中的关键帧。"}},
    {"key.rangeScale", 424, {L"キーフレーム", L"Keyframes", L"关键帧"}, {L"拡大縮小", L"Scale range", L"帧区间缩放"},
     {L"選択範囲のキー間隔を拡大・縮小します。", L"Scale spacing across the selected frame range.", L"缩放选中帧区间内的关键帧间距。"}},
    {"bone.selectAll", 494, {L"ボーン", L"Bones", L"骨骼"}, {L"全て選択", L"Select all", L"全选骨骼"},
     {L"モデルの編集対象ボーンをすべて選択します。", L"Select all editable bones on the active model.", L"选中当前模型的全部可编辑骨骼。"}},
    {"bone.selectUnregistered", 501, {L"ボーン", L"Bones", L"骨骼"}, {L"未登録を選択", L"Select unregistered", L"选择未登记骨骼"},
     {L"現在フレームで未登録のボーンを選択します。", L"Select bones without a key at the current frame.", L"选中当前帧尚未登记关键帧的骨骼。"}},
    {"bone.register", 500, {L"ボーン", L"Bones", L"骨骼"}, {L"登録", L"Register", L"登记关键帧"},
     {L"選択ボーンの姿勢を現在フレームに登録します。", L"Register the selected bones' pose at the current frame.", L"将选中骨骼姿态登记到当前帧。"}},
    {"bone.reset", 495, {L"ボーン", L"Bones", L"骨骼"}, {L"初期化", L"Reset", L"重置骨骼"},
     {L"選択ボーンの移動・回転を初期値に戻します。", L"Reset translation and rotation of selected bones.", L"将选中骨骼的位移和旋转重置为默认值。"}},
    {"bone.copy", 496, {L"ボーン", L"Bones", L"骨骼"}, {L"コピー", L"Copy", L"复制骨骼帧"},
     {L"選択ボーンの現在姿勢をコピーします。", L"Copy the current pose of selected bones.", L"复制选中骨骼的当前姿态。"}},
    {"bone.paste", 497, {L"ボーン", L"Bones", L"骨骼"}, {L"ペースト", L"Paste", L"粘贴骨骼帧"},
     {L"コピーしたボーン姿勢を貼り付けます。", L"Paste the copied bone pose.", L"粘贴已复制的骨骼姿态。"}},
    {"bone.reversePaste", 498, {L"ボーン", L"Bones", L"骨骼"}, {L"反転ペースト", L"Reverse paste", L"反转粘贴骨骼帧"},
     {L"コピーしたボーン姿勢を左右反転で貼り付けます。", L"Paste the copied bone pose mirrored left-to-right.", L"左右镜像反转粘贴已复制的骨骼姿态。"}},
    {"bone.selectChild", 0, {L"ボーン", L"Bones", L"骨骼"}, {L"子ボーンを選択", L"Select child bones", L"选择下一级子骨骼"},
     {L"選択中の各ボーンの直下の子ボーンへ移動します（末端ボーンは維持）。",
      L"Move selection to direct child bones (keeps leaves selected).",
      L"切换到选中骨骼的下一级子骨骼（叶骨骼保留选中）。"}},
    {"bone.extendChild", 0, {L"ボーン", L"Bones", L"骨骼"}, {L"子ボーンを追加選択", L"Extend select child bones", L"追加选择下一级子骨骼"},
     {L"現在の選択を保ったまま、直下の子ボーンをすべて追加選択します。",
      L"Add all direct child bones while keeping current selection.",
      L"保留当前选中状态，追加选中全部下一级子骨骼。"}},
    {"bone.selectParent", 0, {L"ボーン", L"Bones", L"骨骼"}, {L"親ボーンを選択", L"Select parent bones", L"选择上一级父骨骼"},
     {L"選択中の各ボーンの親ボーンへ移動します（ルートボーンは維持）。",
      L"Move selection to immediate parent bones (keeps roots selected).",
      L"切换到选中骨骼的上一级父骨骼（根骨骼保留选中）。"}},
    {"bone.extendParent", 0, {L"ボーン", L"Bones", L"骨骼"}, {L"親ボーンを追加選択", L"Extend select parent bones", L"追加选择上一级父骨骼"},
     {L"現在の選択を保ったまま、上の親ボーンを追加選択します。",
      L"Add immediate parent bones while keeping current selection.",
      L"保留当前选中状态，追加选中上一级父骨骼。"}},
    {"viewport.toggleAxisGuide", 0, {L"表示", L"View", L"视图"},
     {L"操作軸ガイドの表示切替", L"Toggle axis guides", L"切换操作轴辅助线显示"},
     {L"ボーン操作軸ガイド（回転環・移動矢印・拡大縮小ハンドル・操作軸）の表示を切り替えます。",
      L"Toggle visibility of bone operation axis guides (rotate ring, move arrow, scale handles, axis mesh).",
      L"切换骨骼操作轴辅助线（旋转环、移动箭头、缩放手柄、3D 操作轴）的显示与隐藏。"}},
    {"viewport.surfacePick", 0, {L"表示", L"View", L"视图"}, {L"ビューポート表面吸取", L"Viewport surface pick", L"视口表面吸取"},
     {L"キー＋クリックでビューポート上のモデルまたはボーンを選択します。",
      L"Hold key and click a model or bone in the viewport to pick it.",
      L"按住组合键并在视口中点击模型或骨骼进行吸取。"}},
};

// Read-only rows shown in the Settings Center catalog. Each chord is consumed
// directly by the legacy input pump, window procedure, or a plugin.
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
constexpr WORD kDefaultPick = 0;

bool IsBoneHierarchyId(const char *id) {
    return std::strcmp(id, "bone.selectChild") == 0 ||
           std::strcmp(id, "bone.extendChild") == 0 ||
           std::strcmp(id, "bone.selectParent") == 0 ||
           std::strcmp(id, "bone.extendParent") == 0;
}

int Language(int value) { return value < 0 ? 0 : value > 2 ? 2 : value; }
const wchar_t *Local(const wchar_t *const texts[3], int language) {
    return texts[Language(language)];
}

using Bindings = std::vector<WORD>;
Bindings Defaults() {
    Bindings result(kActionCount, 0);
    for (std::size_t i = 0; i < kActionCount; ++i) {
        if (std::strcmp(kActions[i].id, "bone.selectChild") == 0)
            result[i] = MAKEWORD(VK_OEM_PLUS, HOTKEYF_CONTROL);
        else if (std::strcmp(kActions[i].id, "bone.extendChild") == 0)
            result[i] = MAKEWORD(VK_OEM_PLUS, HOTKEYF_CONTROL | HOTKEYF_SHIFT);
        else if (std::strcmp(kActions[i].id, "bone.selectParent") == 0)
            result[i] = MAKEWORD(VK_OEM_MINUS, HOTKEYF_CONTROL);
        else if (std::strcmp(kActions[i].id, "bone.extendParent") == 0)
            result[i] = MAKEWORD(VK_OEM_MINUS, HOTKEYF_CONTROL | HOTKEYF_SHIFT);
    }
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

bool FunctionKey(unsigned key) { return key >= VK_F1 && key <= VK_F24 && key != VK_F10; }
bool MouseKey(unsigned key) {
    return key == VK_LBUTTON || key == VK_RBUTTON || key == VK_MBUTTON ||
           key == VK_XBUTTON1 || key == VK_XBUTTON2;
}
bool BareModifierKey(unsigned key) {
    return key == VK_SHIFT || key == VK_CONTROL || key == VK_MENU ||
           key == VK_LSHIFT || key == VK_RSHIFT ||
           key == VK_LCONTROL || key == VK_RCONTROL ||
           key == VK_LMENU || key == VK_RMENU ||
           key == VK_LWIN || key == VK_RWIN ||
           key == VK_CAPITAL || key == VK_NUMLOCK || key == VK_SCROLL;
}

// Mouse bindings store the button in the low byte. The high byte holds
// either HOTKEYF modifiers or the VK of the function key held on click.
// Keyboard bindings accept any non-modifier virtual key with optional
// Ctrl/Shift/Alt modifiers.
bool Supported(std::size_t action, unsigned chord) {
    if (!chord)
        return true;
    if (chord > 0xffff) return false;
    const auto key = LOBYTE(chord);
    const auto mods = HIBYTE(chord);
    if (key == VK_PROCESSKEY || key == VK_PACKET)
        return false;
    if (BareModifierKey(key))
        return false;
    if (MouseKey(key)) {
        if (FunctionKey(mods)) return key == VK_LBUTTON;
        if (mods & ~(HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT))
            return false;
        if (action == kSurfacePick && (key == VK_LBUTTON || key == VK_RBUTTON) && !mods)
            return false;
        return true;
    }
    if (action == kSurfacePick)
        return false;
    if (mods & ~(HOTKEYF_SHIFT | HOTKEYF_CONTROL | HOTKEYF_ALT))
        return false;
    if (key < 0x08 || key > 0xFE)
        return false;
    if (key == VK_F10 && !mods)
        return false;
    return true;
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
        if (!importing && value <= 0xffff &&
            (LOBYTE(value) == VK_PROCESSKEY || LOBYTE(value) == VK_PACKET)) {
            result[i] = 0;
            continue;
        }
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

std::wstring KeyName(unsigned key, int language) {
    switch (key) {
    case VK_LBUTTON: return Local(kLeftClick, language);
    case VK_RBUTTON: return Local(kRightClick, language);
    case VK_MBUTTON: return Local(kMiddleClick, language);
    case VK_XBUTTON1: return Local(kX1Click, language);
    case VK_XBUTTON2: return Local(kX2Click, language);
    case VK_BACK: return L"Backspace";
    case VK_TAB: return L"Tab";
    case VK_CLEAR: return L"Clear";
    case VK_RETURN: return L"Enter";
    case VK_PAUSE: return L"Pause";
    case VK_ESCAPE: return L"Esc";
    case VK_SPACE: return L"Space";
    case VK_PRIOR: return L"PgUp";
    case VK_NEXT: return L"PgDn";
    case VK_END: return L"End";
    case VK_HOME: return L"Home";
    case VK_LEFT: return L"←";
    case VK_UP: return L"↑";
    case VK_RIGHT: return L"→";
    case VK_DOWN: return L"↓";
    case VK_SNAPSHOT: return L"PrintScreen";
    case VK_INSERT: return L"Insert";
    case VK_DELETE: return L"Delete";
    case VK_HELP: return L"Help";
    case VK_APPS: return L"Menu";
    case VK_SLEEP: return L"Sleep";
    case VK_MULTIPLY: return std::wstring(Local(kNumpadPrefix, language)) + L"*";
    case VK_ADD: return std::wstring(Local(kNumpadPrefix, language)) + L"+";
    case VK_SUBTRACT: return std::wstring(Local(kNumpadPrefix, language)) + L"-";
    case VK_DECIMAL: return std::wstring(Local(kNumpadPrefix, language)) + L".";
    case VK_DIVIDE: return std::wstring(Local(kNumpadPrefix, language)) + L"/";
    case VK_BROWSER_BACK: return L"Browser Back";
    case VK_BROWSER_FORWARD: return L"Browser Forward";
    case VK_BROWSER_REFRESH: return L"Browser Refresh";
    case VK_BROWSER_STOP: return L"Browser Stop";
    case VK_BROWSER_SEARCH: return L"Browser Search";
    case VK_BROWSER_FAVORITES: return L"Browser Favorites";
    case VK_BROWSER_HOME: return L"Browser Home";
    case VK_VOLUME_MUTE: return L"Volume Mute";
    case VK_VOLUME_DOWN: return L"Volume Down";
    case VK_VOLUME_UP: return L"Volume Up";
    case VK_MEDIA_NEXT_TRACK: return L"Next Track";
    case VK_MEDIA_PREV_TRACK: return L"Prev Track";
    case VK_MEDIA_STOP: return L"Media Stop";
    case VK_MEDIA_PLAY_PAUSE: return L"Play/Pause";
    case VK_LAUNCH_MAIL: return L"Mail";
    case VK_LAUNCH_MEDIA_SELECT: return L"Media";
    case VK_LAUNCH_APP1: return L"App1";
    case VK_LAUNCH_APP2: return L"App2";
    case VK_OEM_PLUS: return L"+";
    case VK_OEM_MINUS: return L"-";
    case VK_OEM_COMMA: return L",";
    case VK_OEM_PERIOD: return L".";
    case VK_OEM_1: return L";";
    case VK_OEM_2: return L"/";
    case VK_OEM_3: return L"`";
    case VK_OEM_4: return L"[";
    case VK_OEM_5: return L"\\";
    case VK_OEM_6: return L"]";
    case VK_OEM_7: return L"'";
    case VK_OEM_8: return L"OEM8";
    case VK_OEM_102: return L"\\";
    default: break;
    }
    if (key >= VK_F1 && key <= VK_F24)
        return L"F" + std::to_wstring(key - VK_F1 + 1);
    if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
        return std::wstring(Local(kNumpadPrefix, language)) + std::to_wstring(key - VK_NUMPAD0);
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))
        return std::wstring(1, static_cast<wchar_t>(key));
    const UINT scanEx = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
    const UINT scan = scanEx ? (scanEx & 0xFFu) : MapVirtualKeyW(key, MAPVK_VK_TO_VSC);
    if (scan) {
        const bool extended = (scanEx & 0xFF00u) == 0xE000u || (scanEx & 0xFF00u) == 0xE100u;
        const LONG lParam = static_cast<LONG>((scan << 16) | (extended ? (1u << 24) : 0u));
        wchar_t name[64]{};
        if (GetKeyNameTextW(lParam, name, static_cast<int>(std::size(name))) > 0)
            return name;
    }
    return L"VK " + std::to_wstring(key);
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
    text += KeyName(key, language);
    return text;
}

std::wstring NameText(std::size_t index, int language) {
    std::wstring text = Local(kActions[index].group, language);
    text += L" · ";
    text += Local(kActions[index].label, language);
    return text;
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

// ---------------------------------------------------------------------------
// 4-column ListView dialog & live keyboard+mouse recorder
// ---------------------------------------------------------------------------
struct Editor {
    HWND dialog = nullptr;
    HWND list = nullptr;
    int language = 1;
    Config config;
    int selected = 0;
    int recordingRow = -1;
    HIMAGELIST rowImageList = nullptr;
    HIMC savedDialogImc = nullptr;
    HIMC savedListImc = nullptr;
    bool imeSuspended = false;
};

Editor *g_recordingEditor = nullptr;
HHOOK g_recordingHook = nullptr;

// When an IME (e.g. Chinese/Japanese) is active, Windows replaces wParam with
// VK_PROCESSKEY (229) in WM_KEYDOWN. Recover the actual virtual key via IMM or
// the hardware scan code in lParam so recording and dispatch never bind VK 229.
unsigned ResolveMessageKey(const MSG &msg) {
    unsigned key = static_cast<unsigned>(msg.wParam);
    if (key != VK_PROCESSKEY)
        return key;
    if (msg.hwnd) {
        const UINT immVk = ImmGetVirtualKey(msg.hwnd);
        if (immVk != 0 && immVk != VK_PROCESSKEY && immVk != VK_PACKET)
            return immVk;
    }
    const UINT scan = (static_cast<UINT>(msg.lParam) >> 16) & 0xFFu;
    if (scan != 0) {
        const bool extended = (msg.lParam & (LPARAM(1) << 24)) != 0;
        UINT mapped = 0;
        if (extended)
            mapped = MapVirtualKeyW(0xE000u | scan, MAPVK_VSC_TO_VK_EX);
        if (!mapped)
            mapped = MapVirtualKeyW(scan, MAPVK_VSC_TO_VK);
        if (mapped != 0 && mapped != VK_PROCESSKEY && mapped != VK_PACKET)
            return mapped;
    }
    return VK_PROCESSKEY;
}

BYTE CurrentModifiers() {
    BYTE mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= HOTKEYF_CONTROL;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= HOTKEYF_SHIFT;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= HOTKEYF_ALT;
    return mods;
}

BYTE CurrentMouseModifiers(unsigned mouseKey) {
    const BYTE mods = CurrentModifiers();
    if (!mods && mouseKey == VK_LBUTTON) {
        for (unsigned vk = VK_F1; vk <= VK_F24; ++vk) {
            if (FunctionKey(vk) && (GetKeyState(static_cast<int>(vk)) & 0x8000))
                return static_cast<BYTE>(vk);
        }
    }
    return mods;
}

void UpdateHint(Editor &editor, const std::wstring *overrideText = nullptr) {
    if (overrideText) {
        SetDlgItemTextW(editor.dialog, kHintId, overrideText->c_str());
        return;
    }
    if (editor.recordingRow >= 0) {
        SetDlgItemTextW(editor.dialog, kHintId, Local(kRecordingHint, editor.language));
        return;
    }
    if (editor.selected == static_cast<int>(kSurfacePick)) {
        const WORD key = editor.config.bindings[kSurfacePick];
        SetDlgItemTextW(editor.dialog, kHintId, Local(LOBYTE(key) == VK_LBUTTON ? kLeftHint : kPickHint, editor.language));
        return;
    }
    SetDlgItemTextW(editor.dialog, kHintId, Local(kHintText, editor.language));
}

void ListViewSetTextW(HWND list, int row, int col, const wchar_t *text) {
    LVITEMW item{};
    item.iSubItem = col;
    item.pszText = const_cast<wchar_t *>(text);
    SendMessageW(list, LVM_SETITEMTEXTW, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(&item));
}

void RefreshRow(Editor &editor, int row) {
    if (row < 0 || row >= static_cast<int>(kActionCount) || !editor.list)
        return;
    const std::wstring keyText = BindingText(editor.config.bindings[row], editor.language);
    const wchar_t *recText = Local(editor.recordingRow == row ? kRecordingBtn : kRecordBtn, editor.language);
    ListViewSetTextW(editor.list, row, kColKey, keyText.c_str());
    ListViewSetTextW(editor.list, row, kColRecord, recText);
}

void StopRecording(Editor &editor, bool updateHint = true) {
    if (g_recordingHook) {
        UnhookWindowsHookEx(g_recordingHook);
        g_recordingHook = nullptr;
    }
    if (g_recordingEditor == &editor)
        g_recordingEditor = nullptr;
    if (GetCapture() == editor.dialog)
        ReleaseCapture();
    if (editor.imeSuspended) {
        if (editor.list && IsWindow(editor.list))
            ImmAssociateContext(editor.list, editor.savedListImc);
        if (editor.dialog && IsWindow(editor.dialog))
            ImmAssociateContext(editor.dialog, editor.savedDialogImc);
        editor.savedDialogImc = nullptr;
        editor.savedListImc = nullptr;
        editor.imeSuspended = false;
    }
    const int oldRow = editor.recordingRow;
    editor.recordingRow = -1;
    if (oldRow >= 0)
        RefreshRow(editor, oldRow);
    if (updateHint)
        UpdateHint(editor);
}

void ApplyCapturedChord(Editor &editor, int row, WORD chord) {
    StopRecording(editor, false);
    if (row < 0 || row >= static_cast<int>(kActionCount))
        return;
    if (!Supported(static_cast<std::size_t>(row), chord)) {
        const std::wstring msg = Local(kInvalidText, editor.language);
        UpdateHint(editor, &msg);
        return;
    }
    const std::wstring conflict = chord != editor.config.bindings[row]
        ? Conflict(editor.config.bindings, static_cast<std::size_t>(row), chord, editor.language)
        : std::wstring{};
    if (!conflict.empty()) {
        const std::wstring msg = std::wstring(Local(kOccupied, editor.language)) + conflict;
        UpdateHint(editor, &msg);
        return;
    }
    editor.config.bindings[row] = chord;
    RefreshRow(editor, row);
    UpdateHint(editor);
}

bool PointInRecordCell(Editor &editor, int row, POINT screenPt) {
    if (row < 0 || row >= static_cast<int>(kActionCount) || !editor.list)
        return false;
    POINT pt = screenPt;
    ScreenToClient(editor.list, &pt);
    RECT rect{};
    if (!ListView_GetSubItemRect(editor.list, row, kColRecord, LVIR_BOUNDS, &rect))
        return false;
    return PtInRect(&rect, pt) != FALSE;
}

LRESULT CALLBACK RecordMsgHook(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0 && wp == PM_REMOVE && g_recordingEditor && g_recordingEditor->recordingRow >= 0) {
        auto *msg = reinterpret_cast<MSG *>(lp);
        Editor &editor = *g_recordingEditor;
        const int row = editor.recordingRow;
        if (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) {
            const unsigned key = ResolveMessageKey(*msg);
            if (BareModifierKey(key) || key == VK_PROCESSKEY || key == VK_PACKET) {
                msg->message = WM_NULL;
                return CallNextHookEx(g_recordingHook, code, wp, lp);
            }
            const BYTE mods = CurrentModifiers();
            if (key == VK_ESCAPE && !mods) {
                StopRecording(editor);
                msg->message = WM_NULL;
                return CallNextHookEx(g_recordingHook, code, wp, lp);
            }
            if (key == VK_BACK && !mods) {
                ApplyCapturedChord(editor, row, 0);
                msg->message = WM_NULL;
                return CallNextHookEx(g_recordingHook, code, wp, lp);
            }
            ApplyCapturedChord(editor, row, MAKEWORD(key, mods));
            msg->message = WM_NULL;
            return CallNextHookEx(g_recordingHook, code, wp, lp);
        }
        unsigned mouseKey = 0;
        if (msg->message == WM_LBUTTONDOWN) mouseKey = VK_LBUTTON;
        else if (msg->message == WM_RBUTTONDOWN) mouseKey = VK_RBUTTON;
        else if (msg->message == WM_MBUTTONDOWN) mouseKey = VK_MBUTTON;
        else if (msg->message == WM_XBUTTONDOWN)
            mouseKey = GET_XBUTTON_WPARAM(msg->wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
        if (mouseKey) {
            const BYTE mods = CurrentMouseModifiers(mouseKey);
            // Clicking the active Record button again with no modifiers cancels recording.
            if (mouseKey == VK_LBUTTON && !mods && PointInRecordCell(editor, row, msg->pt)) {
                StopRecording(editor);
                msg->message = WM_NULL;
                return CallNextHookEx(g_recordingHook, code, wp, lp);
            }
            // Clicking Cancel stops recording and lets Cancel close the dialog normally.
            HWND cancel = GetDlgItem(editor.dialog, IDCANCEL);
            RECT cancelRect{};
            if (mouseKey == VK_LBUTTON && !mods && cancel && GetWindowRect(cancel, &cancelRect) &&
                PtInRect(&cancelRect, msg->pt)) {
                StopRecording(editor);
                return CallNextHookEx(g_recordingHook, code, wp, lp);
            }
            ApplyCapturedChord(editor, row, MAKEWORD(mouseKey, mods));
            msg->message = WM_NULL;
            return CallNextHookEx(g_recordingHook, code, wp, lp);
        }
    }
    return CallNextHookEx(g_recordingHook, code, wp, lp);
}

void StartRecording(Editor &editor, int row) {
    if (row < 0 || row >= static_cast<int>(kActionCount))
        return;
    if (editor.recordingRow == row) {
        StopRecording(editor);
        return;
    }
    StopRecording(editor, false);
    editor.selected = row;
    editor.recordingRow = row;
    ListView_SetItemState(editor.list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    RefreshRow(editor, row);
    UpdateHint(editor);
    if (!editor.imeSuspended) {
        editor.savedDialogImc = editor.dialog ? ImmAssociateContext(editor.dialog, nullptr) : nullptr;
        editor.savedListImc = editor.list ? ImmAssociateContext(editor.list, nullptr) : nullptr;
        editor.imeSuspended = true;
    }
    g_recordingEditor = &editor;
    g_recordingHook = SetWindowsHookExW(WH_GETMESSAGE, RecordMsgHook, nullptr, GetCurrentThreadId());
    SetCapture(editor.dialog);
}

void SetupColumns(HWND list, int language) {
    RECT rc{};
    GetClientRect(list, &rc);
    const int total = (std::max)(static_cast<int>(rc.right - rc.left - GetSystemMetrics(SM_CXVSCROLL) - 4), 480);
    const int wName = total * 24 / 100;
    const int wKey = total * 22 / 100;
    const int wRec = total * 13 / 100;
    const int wDesc = (std::max)(total - wName - wKey - wRec, 120);
    const int widths[4] = {wName, wDesc, wKey, wRec};
    for (int col = 0; col < 4; ++col) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        column.fmt = col == kColRecord ? LVCFMT_CENTER : LVCFMT_LEFT;
        column.cx = widths[col];
        column.pszText = const_cast<wchar_t *>(Local(kColHeaders[col], language));
        SendMessageW(list, LVM_INSERTCOLUMNW, static_cast<WPARAM>(col), reinterpret_cast<LPARAM>(&column));
    }
}

void FillListView(Editor &editor) {
    for (std::size_t i = 0; i < kActionCount; ++i) {
        const std::wstring name = NameText(i, editor.language);
        const std::wstring key = BindingText(editor.config.bindings[i], editor.language);
        const wchar_t *desc = Local(kActions[i].description, editor.language);
        const wchar_t *rec = Local(kRecordBtn, editor.language);
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = static_cast<int>(i);
        item.pszText = const_cast<wchar_t *>(name.c_str());
        SendMessageW(editor.list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
        ListViewSetTextW(editor.list, static_cast<int>(i), kColDesc, desc);
        ListViewSetTextW(editor.list, static_cast<int>(i), kColKey, key.c_str());
        ListViewSetTextW(editor.list, static_cast<int>(i), kColRecord, rec);
    }
    ListView_SetItemState(editor.list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

int ScalePx(HWND window, int px) {
    UINT dpi = 96;
    if (window) {
        if (HDC dc = GetDC(window)) {
            dpi = static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSY));
            ReleaseDC(window, dc);
        }
    }
    return MulDiv(px, static_cast<int>(dpi ? dpi : 96u), 96);
}

void DrawRecordButton(const NMLVCUSTOMDRAW *cd, const Editor &editor) {
    const int row = static_cast<int>(cd->nmcd.dwItemSpec);
    HDC hdc = cd->nmcd.hdc;
    RECT cell = cd->nmcd.rc;
    const bool selected = ListView_GetItemState(editor.list, row, LVIS_SELECTED) != 0;
    const bool recording = editor.recordingRow == row;

    // Fill cell background first so rounded corners blend cleanly on selected/normal rows.
    FillRect(hdc, &cell, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));

    RECT rect = cell;
    const int padX = ScalePx(editor.list, 10);
    const int padY = ScalePx(editor.list, 3);
    if (rect.right - rect.left > padX * 2 + ScalePx(editor.list, 24))
        InflateRect(&rect, -padX, 0);
    else
        InflateRect(&rect, -ScalePx(editor.list, 3), 0);
    if (rect.bottom - rect.top > padY * 2 + ScalePx(editor.list, 14))
        InflateRect(&rect, 0, -padY);
    else
        InflateRect(&rect, 0, -ScalePx(editor.list, 2));

    const COLORREF fill = recording ? RGB(255, 243, 224) : RGB(253, 253, 253);
    const COLORREF border = recording ? RGB(217, 119, 6)
                          : selected  ? RGB(160, 185, 215)
                                      : RGB(209, 209, 209);
    const COLORREF textColor = recording ? RGB(154, 52, 18) : RGB(26, 26, 26);

    const int radius = ScalePx(editor.list, 6);
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(hdc, brush);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);

    const int oldMode = SetBkMode(hdc, TRANSPARENT);
    const COLORREF oldColor = SetTextColor(hdc, textColor);
    const wchar_t *text = Local(recording ? kRecordingBtn : kRecordBtn, editor.language);
    DrawTextW(hdc, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SetTextColor(hdc, oldColor);
    SetBkMode(hdc, oldMode);
}

INT_PTR CALLBACK Dialog(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto *s = reinterpret_cast<Editor *>(GetWindowLongPtrW(w, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        s = reinterpret_cast<Editor *>(lp);
        s->dialog = w;
        s->list = GetDlgItem(w, kListId);
        SetWindowLongPtrW(w, DWLP_USER, reinterpret_cast<LONG_PTR>(s));
        const int l = s->language;
        SetWindowTextW(w, Local(kShortcutTitle, l));
        SetDlgItemTextW(w, kHeaderId, Local(kHeaderHint, l));
        SetDlgItemTextW(w, kClearId, Local(kClearText, l));
        SetDlgItemTextW(w, IDOK, Local(kSaveText, l));
        SetDlgItemTextW(w, IDCANCEL, Local(kCancelText, l));
        ListView_SetExtendedListViewStyle(
            s->list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
        // Increase ListView row height so the rounded Record button has comfortable padding.
        s->rowImageList = ImageList_Create(1, ScalePx(s->list, 26), ILC_COLOR32, 1, 1);
        if (s->rowImageList)
            ListView_SetImageList(s->list, s->rowImageList, LVSIL_SMALL);
        SetupColumns(s->list, l);
        FillListView(*s);
        UpdateHint(*s);
        SetFocus(s->list);
        return FALSE;
    }
    if (!s)
        return FALSE;
    if (msg == WM_DESTROY) {
        StopRecording(*s, false);
        if (s->rowImageList) {
            if (s->list)
                ListView_SetImageList(s->list, nullptr, LVSIL_SMALL);
            ImageList_Destroy(s->rowImageList);
            s->rowImageList = nullptr;
        }
        return FALSE;
    }
    if (msg == WM_NOTIFY) {
        auto *hdr = reinterpret_cast<NMHDR *>(lp);
        if (hdr->idFrom == kListId) {
            if (hdr->code == LVN_ITEMCHANGED) {
                auto *info = reinterpret_cast<NMLISTVIEW *>(lp);
                if ((info->uChanged & LVIF_STATE) && (info->uNewState & LVIS_SELECTED) &&
                    s->recordingRow < 0) {
                    s->selected = info->iItem;
                    UpdateHint(*s);
                }
                return FALSE;
            }
            if (hdr->code == NM_CLICK) {
                auto *act = reinterpret_cast<NMITEMACTIVATE *>(lp);
                if (act->iItem >= 0) {
                    s->selected = act->iItem;
                    if (act->iSubItem == kColRecord) {
                        StartRecording(*s, act->iItem);
                    } else if (s->recordingRow < 0) {
                        UpdateHint(*s);
                    }
                }
                return TRUE;
            }
            if (hdr->code == NM_CUSTOMDRAW) {
                auto *cd = reinterpret_cast<NMLVCUSTOMDRAW *>(lp);
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                    SetWindowLongPtrW(w, DWLP_MSGRESULT, CDRF_NOTIFYITEMDRAW);
                    return TRUE;
                }
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                    SetWindowLongPtrW(w, DWLP_MSGRESULT, CDRF_NOTIFYSUBITEMDRAW);
                    return TRUE;
                }
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM) &&
                    cd->iSubItem == kColRecord) {
                    DrawRecordButton(cd, *s);
                    SetWindowLongPtrW(w, DWLP_MSGRESULT, CDRF_SKIPDEFAULT);
                    return TRUE;
                }
                return FALSE;
            }
        }
        return FALSE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        StopRecording(*s, false);
        EndDialog(w, IDCANCEL);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == kClearId) {
        if (s->selected >= 0 && s->selected < static_cast<int>(kActionCount))
            ApplyCapturedChord(*s, s->selected, 0);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        StopRecording(*s, false);
        try {
            Save(s->config);
            EndDialog(w, IDOK);
        } catch (...) {
            Error(w, s->language, kWriteFailure);
        }
        return TRUE;
    }
    return FALSE;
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

bool DispatchAction(MMDApp *app, HWND main, std::size_t index) {
    const auto &action = kActions[index];
    if (std::strcmp(action.id, "viewport.toggleAxisGuide") == 0) {
        if (!viewport_corner_settings::ToggleGuideVisible())
            return false;
        if (main) InvalidateRect(main, nullptr, FALSE);
        if (HWND floating = app->FloatingWindow())
            InvalidateRect(floating, nullptr, FALSE);
        PresentViewportPreview(app);
        return true;
    }
    if (IsBoneHierarchyId(action.id)) {
        if (app->CameraMode() != 0 || app->PlaybackActive() != 0)
            return false;
        unsigned char *model = app->SelectedModel();
        if (!model)
            return false;
        const bool children = std::strcmp(action.id, "bone.selectChild") == 0 ||
                              std::strcmp(action.id, "bone.extendChild") == 0;
        const bool extend = std::strcmp(action.id, "bone.extendChild") == 0 ||
                            std::strcmp(action.id, "bone.extendParent") == 0;
        if (bone_hierarchy::Select(mdl::Mdl(model), children, extend)) {
            app->EditMode() = ViewportEditMode::Bone;
            RefreshBoneModePanel(app);
            PostLanguageSweep(app);
            PostLanguageSweep2(app);
        }
        return true;
    }
    if (!action.command)
        return false;
    auto button = GetDlgItem(main, action.command);
    if (!button || !IsWindowEnabled(button))
        return false;
    SendMessageW(button, BM_CLICK, 0, 0);
    return true;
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
        Editor state{};
        state.language = app->EnglishUI();
        state.config = Read();
        INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES};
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
bool MatchesKeyboardBinding(unsigned key, BYTE mods) {
    if (BareModifierKey(key) || MouseKey(key) || key == VK_PROCESSKEY || key == VK_PACKET)
        return false;
    try {
        if (!cached)
            cached = Read().bindings;
    } catch (...) {
        return false;
    }
    const auto chord = MAKEWORD(key, mods);
    const unsigned fallbackKey =
        key == VK_ADD ? VK_OEM_PLUS :
        key == VK_SUBTRACT ? VK_OEM_MINUS : 0;
    const WORD fallbackChord = fallbackKey ? MAKEWORD(fallbackKey, mods) : 0;
    for (std::size_t i = 0; i < cached->size(); ++i) {
        const WORD bound = (*cached)[i];
        if (!bound || MouseKey(LOBYTE(bound)))
            continue;
        if (bound == chord || (fallbackChord && bound == fallbackChord && IsBoneHierarchyId(kActions[i].id)))
            return true;
    }
    return false;
}
bool Handle(MMDApp *app, const MSG &msg) {
    if (msg.message != WM_KEYDOWN || (msg.lParam & (1LL << 30)))
        return false;
    const unsigned key = ResolveMessageKey(msg);
    if (BareModifierKey(key) || key == VK_PROCESSKEY || key == VK_PACKET)
        return false;
    HWND main = app->MainWindow(), floating = app->FloatingWindow();
    if (msg.hwnd != main && !IsChild(main, msg.hwnd) &&
        (!floating || (msg.hwnd != floating && !IsChild(floating, msg.hwnd))))
        return false;
    if (!IsWindowEnabled(main))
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
    const BYTE mods = CurrentModifiers();
    const auto chord = MAKEWORD(key, mods);
    const unsigned fallbackKey =
        key == VK_ADD ? VK_OEM_PLUS :
        key == VK_SUBTRACT ? VK_OEM_MINUS : 0;
    const WORD fallbackChord = fallbackKey ? MAKEWORD(fallbackKey, mods) : 0;
    for (std::size_t i = 0; i < cached->size(); ++i) {
        const WORD bound = (*cached)[i];
        if (!bound || MouseKey(LOBYTE(bound)))
            continue;
        if (bound == chord || (fallbackChord && bound == fallbackChord && IsBoneHierarchyId(kActions[i].id))) {
            if (!DispatchAction(app, main, i))
                return false;
            SuppressPolledKeyUntilRelease(app, static_cast<int>(key));
            return true;
        }
    }
    return false;
}
} // namespace mikumikustudio::shortcut_settings
