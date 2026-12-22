#include "native_ui_catalog.hpp"
#include "native_menu_snapshot.hpp"
#include "ui_registry.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/viewport_tool_layout.hpp"
#include "mikumikustudio/window_dpi_scope.hpp"
#include "../window/ui_controls.inc"
#include <commctrl.h>
#include <array>
#include <cwchar>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace mikumikustudio::plugins {
namespace {
constexpr char kMenuRoot[] = "mms.catalog.main.menu";
constexpr char kControlsRoot[] = "mms.catalog.main.controls";
constexpr char kWindowsRoot[] = "mms.catalog.windows";
constexpr char kHotspotsRoot[] = "mms.catalog.main.hotspots";
constexpr char kFloatingViewportId[] = "mms.catalog.window.floating_viewport";

MmsResult MenuResult(native_menu_snapshot::Status status) noexcept {
    using Status = native_menu_snapshot::Status;
    switch (status) {
    case Status::ok: return MMS_OK;
    case Status::invalid_argument: return MMS_E_ARGUMENT;
    case Status::invalid_window: return MMS_E_STALE;
    case Status::wrong_thread: return MMS_E_THREAD;
    case Status::limit: case Status::no_memory: return MMS_E_MEMORY;
    case Status::changed: return MMS_E_STALE;
    default: return MMS_E_FAILED;
    }
}

bool SameStructure(const native_menu_snapshot::Snapshot& a,
                   const native_menu_snapshot::Snapshot& b) noexcept {
    if (a.rootMenu != b.rootMenu || a.items.size() != b.items.size()) return false;
    for (std::size_t i = 0; i < a.items.size(); ++i) {
        const auto& x = a.items[i]; const auto& y = b.items[i];
        if (x.menu != y.menu || x.subMenu != y.subMenu || x.position != y.position ||
            x.parent != y.parent || x.type != y.type || x.commandId != y.commandId) return false;
    }
    return true;
}

std::uint32_t WindowDpi(HWND window) noexcept {
    // The same coordinate-space rule as NativeUi::Impl::WindowDpi. In
    // particular, do not scale DPI-virtualized coordinates a second time.
    using Function = UINT(WINAPI*)(HWND);
    static const auto getDpi = reinterpret_cast<Function>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    std::uint32_t value = 96;
    if (getDpi) value = getDpi(window);
    else {
        const HDC dc = GetDC(window);
        if (dc) { value = GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(window, dc); }
    }
    return value < 48 || value > 960 ? 96 : value;
}

bool OwnedWindow(HWND window, DWORD thread) noexcept {
    if (!window || !IsWindow(window)) return false;
    DWORD process = 0;
    return GetWindowThreadProcessId(window, &process) == thread && process == GetCurrentProcessId();
}

MmsResult Bounds(HWND window, HWND main, std::uint32_t dpi, HostUiCatalogEntry& entry) noexcept {
    const WindowDpiScope scope(main);
    RECT rectangle{};
    if (!GetWindowRect(window, &rectangle)) return MMS_E_FAILED;
    SetLastError(ERROR_SUCCESS);
    if (!MapWindowPoints(nullptr, main, reinterpret_cast<POINT*>(&rectangle), 2) &&
        GetLastError() != ERROR_SUCCESS) return MMS_E_FAILED;
    if (rectangle.right < rectangle.left || rectangle.bottom < rectangle.top) return MMS_E_FAILED;
    const double scale = 96.0 / dpi;
    entry.pixelBounds = true;
    entry.leftPx = rectangle.left;
    entry.topPx = rectangle.top;
    entry.rightPx = rectangle.right;
    entry.bottomPx = rectangle.bottom;
    entry.bounds = {float(double(rectangle.left) * scale), float(double(rectangle.top) * scale),
        float((double(rectangle.right) - rectangle.left) * scale),
        float((double(rectangle.bottom) - rectangle.top) * scale)};
    return MMS_OK;
}

std::uint32_t ControlRole(const wchar_t* name) noexcept {
    if (!_wcsicmp(name, L"BUTTON")) return MMS_UI_CATALOG_ROLE_BUTTON;
    if (!_wcsicmp(name, L"EDIT")) return MMS_UI_CATALOG_ROLE_INPUT;
    if (!_wcsicmp(name, L"COMBOBOX")) return MMS_UI_CATALOG_ROLE_COMBO;
    if (!_wcsicmp(name, TRACKBAR_CLASSW)) return MMS_UI_CATALOG_ROLE_SLIDER;
    if (!_wcsicmp(name, L"STATIC")) return MMS_UI_CATALOG_ROLE_LABEL;
    if (!_wcsicmp(name, L"SCROLLBAR")) return MMS_UI_CATALOG_ROLE_SCROLLBAR;
    if (!_wcsicmp(name, WC_TABCONTROLW)) return MMS_UI_CATALOG_ROLE_TABS;
    return MMS_UI_CATALOG_ROLE_UNKNOWN;
}

bool IsCheckableButton(HWND window) noexcept {
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    const unsigned type = static_cast<unsigned>(style & BS_TYPEMASK);
    return type == BS_CHECKBOX || type == BS_AUTOCHECKBOX ||
        type == BS_RADIOBUTTON || type == BS_AUTORADIOBUTTON ||
        type == BS_3STATE || type == BS_AUTO3STATE;
}

const char* MenuCommandId(std::uint32_t commandId) noexcept {
    switch (commandId) {
    // File menu
    case 200: return "mms.command.menu.file.exit";
    case 202: return "mms.command.menu.file.load_pose";
    case 203: return "mms.command.menu.file.save_pose";
    case 204: return "mms.command.menu.file.new";
    case 205: return "mms.command.menu.file.open";
    case 206: return "mms.command.menu.file.load_wav";
    case 207: return "mms.command.menu.file.save";
    case 208: return "mms.command.menu.file.save_as";
    case 209: return "mms.command.menu.file.load_motion";
    case 210: return "mms.command.menu.file.save_motion";
    case 223: return "mms.command.menu.file.render_avi";
    case 276: return "mms.command.menu.file.render_picture";
    case 284: return "mms.command.menu.file.play_wav_with_frame";
    case 297: return "mms.command.menu.file.mute_wav";
    // Edit menu
    case 217: return "mms.command.menu.edit.select_all_bone_frames";
    case 218: return "mms.command.menu.edit.select_all_disp_ik_op_frames";
    case 219: return "mms.command.menu.edit.apply_center_bias";
    case 220: return "mms.command.menu.edit.select_all_facial_frames";
    case 222: return "mms.command.menu.edit.delete_unused_frames";
    case 237: return "mms.command.menu.edit.select_all_camera_frames";
    case 238: return "mms.command.menu.edit.select_all_light_frames";
    case 239: return "mms.command.menu.edit.select_all_self_shadow_frames";
    case 240: return "mms.command.menu.edit.select_all_gravity_frames";
    case 241: return "mms.command.menu.edit.select_all_accessory_frames";
    case 242: return "mms.command.menu.edit.multiply_camera_frames";
    case 250: return "mms.command.menu.edit.force_paste";
    case 251: return "mms.command.menu.edit.multiply_bone_frames";
    case 252: return "mms.command.menu.edit.multiply_facial_frames";
    case 255: return "mms.command.menu.edit.insert_bone_or_camera_frame_line";
    case 256: return "mms.command.menu.edit.delete_bone_or_camera_frame_line";
    case 257: return "mms.command.menu.edit.insert_facial_or_light_frame_line";
    case 258: return "mms.command.menu.edit.delete_facial_or_light_frame_line";
    case 300: return "mms.command.menu.edit.numeric_input";
    case 302: return "mms.command.menu.edit.angle_initialize";
    // View menu
    case 211: return "mms.command.menu.view.info_display";
    case 212: return "mms.command.menu.view.screen_size";
    case 214: return "mms.command.menu.view.character_transparent";
    case 215: return "mms.command.menu.view.coord_axis";
    case 221: return "mms.command.menu.view.ground_shadow";
    case 234: return "mms.command.menu.view.fps_unlimited";
    case 235: return "mms.command.menu.view.fps_30";
    case 236: return "mms.command.menu.view.fps_60";
    case 247: return "mms.command.menu.view.camera_light_tracking";
    case 248: return "mms.command.menu.view.ground_shadow_color";
    case 253: return "mms.command.menu.view.edge_thickness";
    case 254: return "mms.command.menu.view.transparent_ground_shadow";
    case 277: return "mms.command.menu.view.antialiasing";
    case 279: return "mms.command.menu.view.self_shadow";
    case 280: return "mms.command.menu.view.separate_window";
    case 283: return "mms.command.menu.view.character_hide";
    case 286: return "mms.command.menu.view.edge_color";
    case 287: return "mms.command.menu.view.wireframe";
    case 290: return "mms.command.menu.view.fullscreen";
    case 298: return "mms.command.menu.view.mipmap_anisotropic";
    case 299: return "mms.command.menu.view.save_cpu_power";
    // Background menu
    case 213: return "mms.command.menu.background.load_avi";
    case 216: return "mms.command.menu.background.show_avi";
    case 232: return "mms.command.menu.background.load_picture";
    case 233: return "mms.command.menu.background.show_picture";
    case 243: return "mms.command.menu.background.capture_off";
    case 244: return "mms.command.menu.background.capture_mode1";
    case 245: return "mms.command.menu.background.capture_mode2";
    case 246: return "mms.command.menu.background.capture_mode3";
    case 249: return "mms.command.menu.background.accessories_edit";
    case 282: return "mms.command.menu.background.black_background";
    case 288: return "mms.command.menu.background.model_draw_order";
    case 289: return "mms.command.menu.background.model_calc_order";
    // Facial expression menu
    case 224: return "mms.command.menu.facial.lip_sync_vsq";
    case 225: return "mms.command.menu.facial.time_shift_mouth";
    case 226: return "mms.command.menu.facial.delete_lip_frames";
    case 227: return "mms.command.menu.facial.random_blinking";
    case 228: return "mms.command.menu.facial.delete_eye_frames";
    case 229: return "mms.command.menu.facial.register_all_facial_frames";
    case 230: return "mms.command.menu.facial.reset_all_facial_values";
    case 231: return "mms.command.menu.facial.delete_eyebrow_frames";
    // Physical operation menu
    case 264: return "mms.command.menu.physics.display_bodies";
    case 265: return "mms.command.menu.physics.mode_always";
    case 266: return "mms.command.menu.physics.gravity_setting";
    case 267: return "mms.command.menu.physics.about_engine";
    case 268: return "mms.command.menu.physics.init_bodies";
    case 269: return "mms.command.menu.physics.mode_on_off";
    case 270: return "mms.command.menu.physics.mode_trace";
    case 271: return "mms.command.menu.physics.playtime_on_off";
    case 272: return "mms.command.menu.physics.mode_none";
    case 273: return "mms.command.menu.physics.select_physical_bones";
    case 274: return "mms.command.menu.physics.select_physics_on_frames";
    case 275: return "mms.command.menu.physics.toggle_physics_on_off_frames";
    case 285: return "mms.command.menu.physics.floor";
    // Motion capture menu
    case 291: return "mms.command.menu.mocap.kinect";
    case 292: return "mms.command.menu.mocap.capture";
    case 293: return "mms.command.menu.mocap.lr_reverse";
    case 294: return "mms.command.menu.mocap.init_lost_bone";
    case 295: return "mms.command.menu.mocap.display_red_man";
    case 296: return "mms.command.menu.mocap.load_oni";
    // Help menu
    case 201: return "mms.command.menu.help.about";
    case 259: return "mms.command.menu.help.edit_english_name";
    case 260: return "mms.command.menu.help.language_toggle";
    case 261: return "mms.command.menu.help.toon_texture";
    case 262: return "mms.command.menu.help.physics_model";
    case 263: return "mms.command.menu.help.save_enhanced_model";
    case 278: return "mms.command.menu.help.restore_texture";
    case 281: return "mms.command.menu.help.keep_separate_on_top";
    case 301: return "mms.command.menu.help.default_folder_previous";
    case 310: return "mms.command.menu.help.model_default_language";
    case 311: return "mms.command.menu.help.model_auto_translation";
    default: return nullptr;
    }
}

std::uint32_t ControlKind(std::uint32_t role) noexcept {
    if (role == MMS_UI_CATALOG_ROLE_BUTTON) return MMS_UI_BUTTON;
    if (role == MMS_UI_CATALOG_ROLE_INPUT || role == MMS_UI_CATALOG_ROLE_COMBO ||
        role == MMS_UI_CATALOG_ROLE_SLIDER) return MMS_UI_INPUT;
    return MMS_UI_GROUP;
}

std::string StaticLabel(const ui::ControlSpec& spec) {
    if (spec.wtext) return Utf8(std::wstring_view(spec.wtext));
    if (!spec.atext || !*spec.atext) return {};
    // The generated ANSI creation table contains ASCII captions. Refuse an
    // unexpected encoding rather than publishing malformed UTF-8 or reading
    // the current text/value of an EDIT or COMBOBOX.
    std::string result(spec.atext);
    if (!std::all_of(result.begin(), result.end(), [](unsigned char c) { return c < 0x80; }))
        throw std::invalid_argument("native control static caption encoding");
    return result;
}

constexpr int kInterpolationMode = 32940;

struct ControlSemantics {
    const char* label = nullptr;
    const char* commandId = nullptr;
    const char* propertyId = nullptr;
    bool preferLabel = false;
};

// An arrow, a +/- glyph or a shared register caption does not identify the
// destination. Publish the action label without changing the native caption.
constexpr ControlSemantics ActionLabel(const char* label, const char* command) noexcept {
    return {label, command, nullptr, true};
}

ControlSemantics SemanticMetadata(int id) noexcept {
    switch (id) {
    // Timeline region
    case panel::kUndoButton: return {"Undo", "mms.command.timeline.undo", nullptr};
    case panel::kRedoButton: return {"Redo", "mms.command.timeline.redo", nullptr};
    case panel::kPlayButton: return {"Play", "mms.command.timeline.play", nullptr};
    case panel::kPlayStartFrameEdit: return {"Play start frame", nullptr, "mms.property.timeline.play_start_frame"};
    case panel::kPlayStopFrameEdit: return {"Play stop frame", nullptr, "mms.property.timeline.play_stop_frame"};
    case 415: return {"Select frame range", "mms.command.timeline.select_range", nullptr};
    case 416: return {"Select column", "mms.command.timeline.select_column", nullptr};
    case panel::kCurrentFrameEdit: return {"Current frame", nullptr, "mms.property.timeline.current_frame"};
    case 418: return {"Previous frame", "mms.command.timeline.prev_frame", nullptr};
    case 419: return {"Next frame", "mms.command.timeline.next_frame", nullptr};
    case 420: return {"Copy frames", "mms.command.timeline.copy_frames", nullptr};
    case panel::kPasteButton: return {"Paste frames", "mms.command.timeline.paste_frames", nullptr};
    case panel::kForcePasteButton: return {"Force paste", "mms.command.timeline.force_paste", nullptr};
    case panel::kReversePasteButton: return {"Reverse paste frames", "mms.command.timeline.reverse_paste_frames", nullptr};
    case 423: return {"Delete frames", "mms.command.timeline.delete_frames", nullptr};
    case panel::kExpandShrinkButton: return {"Expand or shrink frames", "mms.command.timeline.expand_shrink_frames", nullptr};
    case panel::kRangeStartEdit: return {"Range select start frame", nullptr, "mms.property.timeline.range_start_frame"};
    case panel::kRangeStopEdit: return {"Range select stop frame", nullptr, "mms.property.timeline.range_stop_frame"};
    case panel::kTimelineVScroll: return {"Timeline vertical scrollbar", nullptr, "mms.property.timeline.scroll_y"};
    case panel::kTimelineHScroll: return {"Timeline horizontal scrollbar", nullptr, "mms.property.timeline.scroll_x"};
    case 429: return {"Jump to current frame", "mms.command.timeline.jump_current_frame", nullptr};
    case 532: return {"Next keyframe", "mms.command.timeline.next_keyframe", nullptr};
    case 533: return {"Previous keyframe", "mms.command.timeline.prev_keyframe", nullptr};
    case 558: return {"First frame", "mms.command.timeline.first_frame", nullptr};
    case 559: return {"Last frame", "mms.command.timeline.last_frame", nullptr};

    // Bottom panel / interpolation & playback region
    case panel::kCurveCopyButton: return {"Copy interpolation curve", "mms.command.bottom.curve_copy", nullptr};
    case panel::kCurvePasteButton: return {"Paste interpolation curve", "mms.command.bottom.curve_paste", nullptr};
    case panel::kCurveLinearButton: return {"Reset interpolation curve to linear", "mms.command.bottom.curve_linear", nullptr};
    case panel::kInterpCurveCombo: return {"Interpolation channel", nullptr, "mms.property.bottom.interpolation_channel"};
    case panel::kRegisterScopeCombo: return {"Frame operation scope", nullptr, "mms.property.bottom.register_scope"};
    case panel::kFrameVolumeSlider: return {"Frame volume", nullptr, "mms.property.bottom.frame_volume"};
    case int(curve_editor::kInterpolationCurve): return {"Interpolation curve editor", "mms.command.bottom.open_interpolation_curve_editor", nullptr};
    case kInterpolationMode: return {"Interpolation mode", "mms.command.bottom.interpolation_mode", nullptr};

    // Model / bone / morph region
    case 435: return {"Load model", "mms.command.model.load", nullptr};
    case panel::kMainComboModel: return {"Active model selector", nullptr, "mms.property.model.selected"};
    case 437: return {"Delete model", "mms.command.model.delete", nullptr};
    case 438: return {"Register model display and IK", "mms.command.model.register_disp_ik", nullptr};
    case panel::kModelVisibleCheckbox: return {"Model visible", nullptr, "mms.property.model.visible"};
    case panel::kShadowCheckbox: return {"Model shadow", nullptr, "mms.property.model.shadow"};
    case panel::kAddBlendCheckbox: return {"Model additive blend", nullptr, "mms.property.model.add_blend"};
    case 442: return {"Outside parent settings", "mms.command.model.outside_parent", nullptr};
    case panel::kIkChainCombo: return {"IK chain selector", nullptr, "mms.property.model.ik_chain"};
    case panel::kIkOnRadio: return {"IK on", "mms.command.model.ik_on", nullptr};
    case panel::kIkOffRadio: return {"IK off", "mms.command.model.ik_off", nullptr};
    case panel::kBoneSelectRadio: return {"Bone select mode", "mms.command.model.bone_mode_select", nullptr};
    case panel::kBoneScaleRadio: return {"Bone scale mode", "mms.command.model.bone_mode_scale", nullptr};
    case panel::kBoneMoveRadio: return {"Bone move mode", "mms.command.model.bone_mode_move", nullptr};
    case panel::kBoneRotateRadio: return {"Bone rotate mode", "mms.command.model.bone_mode_rotate", nullptr};
    case panel::kBoneSelectAllButton: return {"Select all bones", "mms.command.model.bone_select_all", nullptr};
    case panel::kBoneResetButton: return {"Reset selected bones", "mms.command.model.bone_reset", nullptr};
    case panel::kBoneCopyButton: return {"Copy bone pose", "mms.command.model.bone_copy", nullptr};
    case panel::kBonePasteButton: return {"Paste bone pose", "mms.command.model.bone_paste", nullptr};
    case panel::kBoneReversePasteButton: return {"Reverse paste bone pose", "mms.command.model.bone_reverse_paste", nullptr};
    case panel::kPhysicsCheckbox: return {"Model physics", nullptr, "mms.property.model.physics_enabled"};
    case panel::kRegisterFrameButton: return {"Register bone keyframe", "mms.command.model.bone_register", nullptr};
    case panel::kSelectUnregisteredButton: return {"Select unregistered bones", "mms.command.model.bone_select_unregistered", nullptr};
    case 502: return ActionLabel("Collapse bone panel", "mms.command.model.bone_panel.collapse");
    case 503: return ActionLabel("Expand bone panel", "mms.command.model.bone_panel.expand");
    // Match selectedMorphs[] and the four combo rows, independent of screen order.
    case panel::kMorphCombo0: return {"Eyebrow morph selector", nullptr, "mms.property.model.morph_lane_0.target"};
    case panel::kMorphSlider0: return {"Eyebrow morph slider", nullptr, "mms.property.model.morph_lane_0.weight"};
    case panel::kMorphEdit0: return {"Eyebrow morph weight", nullptr, "mms.property.model.morph_lane_0.weight"};
    case 507: return ActionLabel("Previous eyebrow morph", "mms.command.model.morph_lane_0.prev_target");
    case 508: return ActionLabel("Next eyebrow morph", "mms.command.model.morph_lane_0.next_target");
    case panel::kMorphCombo1: return {"Eye morph selector", nullptr, "mms.property.model.morph_lane_1.target"};
    case panel::kMorphSlider1: return {"Eye morph slider", nullptr, "mms.property.model.morph_lane_1.weight"};
    case panel::kMorphEdit1: return {"Eye morph weight", nullptr, "mms.property.model.morph_lane_1.weight"};
    case 512: return ActionLabel("Previous eye morph", "mms.command.model.morph_lane_1.prev_target");
    case 513: return ActionLabel("Next eye morph", "mms.command.model.morph_lane_1.next_target");
    case panel::kMorphCombo2: return {"Mouth morph selector", nullptr, "mms.property.model.morph_lane_2.target"};
    case panel::kMorphSlider2: return {"Mouth morph slider", nullptr, "mms.property.model.morph_lane_2.weight"};
    case panel::kMorphEdit2: return {"Mouth morph weight", nullptr, "mms.property.model.morph_lane_2.weight"};
    case 517: return ActionLabel("Previous mouth morph", "mms.command.model.morph_lane_2.prev_target");
    case 518: return ActionLabel("Next mouth morph", "mms.command.model.morph_lane_2.next_target");
    case panel::kMorphCombo3: return {"Other morph selector", nullptr, "mms.property.model.morph_lane_3.target"};
    case panel::kMorphSlider3: return {"Other morph slider", nullptr, "mms.property.model.morph_lane_3.weight"};
    case panel::kMorphEdit3: return {"Other morph weight", nullptr, "mms.property.model.morph_lane_3.weight"};
    case 522: return ActionLabel("Previous other morph", "mms.command.model.morph_lane_3.prev_target");
    case 523: return ActionLabel("Next other morph", "mms.command.model.morph_lane_3.next_target");
    case 524: return ActionLabel("Register eye morph keyframe", "mms.command.model.morph_lane_1.register");
    case 525: return ActionLabel("Register eyebrow morph keyframe", "mms.command.model.morph_lane_0.register");
    case 526: return ActionLabel("Register other morph keyframe", "mms.command.model.morph_lane_3.register");
    case 527: return ActionLabel("Register mouth morph keyframe", "mms.command.model.morph_lane_2.register");
    case 528: return ActionLabel("Collapse morph panel", "mms.command.model.morph_panel.collapse");
    case 529: return ActionLabel("Expand morph panel", "mms.command.model.morph_panel.expand");
    case panel::kPhysicsFrameCheckbox: return {"Physics frame link", nullptr, "mms.property.model.physics_frame_link"};
    case int(curve_editor::kMorphCurve): return {"Eyebrow curve editor", "mms.command.model.open_morph_curve_editor_eyebrow", nullptr};
    case 32904: return {"Eye curve editor", "mms.command.model.open_morph_curve_editor_eye", nullptr};
    case 32905: return {"Mouth curve editor", "mms.command.model.open_morph_curve_editor_mouth", nullptr};
    case 32906: return {"Other morph curve editor", "mms.command.model.open_morph_curve_editor_other", nullptr};

    // Camera region
    case 402: return {"Front view", "mms.command.camera.view_front", nullptr};
    case 403: return {"Back view", "mms.command.camera.view_back", nullptr};
    case 404: return {"Top view", "mms.command.camera.view_top", nullptr};
    case 405: return {"Left view", "mms.command.camera.view_left", nullptr};
    case 406: return {"Right view", "mms.command.camera.view_right", nullptr};
    case 407: return {"Bottom view", "mms.command.camera.view_bottom", nullptr};
    case 411: return {"Repeat playback", nullptr, "mms.property.camera.repeat_playback"};
    case panel::kCameraRefModelCheckbox: return {"Camera reference model", nullptr, "mms.property.camera.ref_model"};
    case 413: return {"Play from frame", nullptr, "mms.property.camera.play_from_frame"};
    case 414: return {"Play to frame", nullptr, "mms.property.camera.play_to_frame"};
    case panel::kPerspectiveCheckbox: return {"Camera perspective", nullptr, "mms.property.camera.perspective"};
    case panel::kFovSlider: case panel::kFovEdit: return {"Camera field of view", nullptr, "mms.property.camera.fov"};
    case panel::kMainComboNormal: return {"Camera parent model", nullptr, "mms.property.camera.parent_model"};
    case panel::kBoneRegisterCombo: return {"Camera parent bone", nullptr, "mms.property.camera.parent_bone"};
    case 451: return {"Reset camera", "mms.command.camera.reset", nullptr};
    case 452: return {"Register camera keyframe", "mms.command.camera.register", nullptr};
    case 453: return ActionLabel("Collapse camera panel", "mms.command.camera.panel.collapse");
    case 454: return ActionLabel("Expand camera panel", "mms.command.camera.panel.expand");
    case panel::kCameraRefBoneCheckbox: return {"Camera reference bone", nullptr, "mms.property.camera.ref_bone"};
    case panel::kFollowCameraCheckbox: return {"Camera follow", nullptr, "mms.property.camera.follow"};
    case panel::kPanOrbitCheckbox: return {"Camera pan orbit", nullptr, "mms.property.camera.pan_orbit"};

    // Light & self-shadow region
    case panel::kLightColorSliderR: case panel::kLightColorEditR: return {"Light red", nullptr, "mms.property.light.color.r"};
    case panel::kLightColorSliderG: case panel::kLightColorEditG: return {"Light green", nullptr, "mms.property.light.color.g"};
    case panel::kLightColorSliderB: case panel::kLightColorEditB: return {"Light blue", nullptr, "mms.property.light.color.b"};
    case panel::kLightDirSliderX: case panel::kLightDirEditX: return {"Light direction X", nullptr, "mms.property.light.direction.x"};
    case panel::kLightDirSliderY: case panel::kLightDirEditY: return {"Light direction Y", nullptr, "mms.property.light.direction.y"};
    case panel::kLightDirSliderZ: case panel::kLightDirEditZ: return {"Light direction Z", nullptr, "mms.property.light.direction.z"};
    case 467: return {"Reset light", "mms.command.light.reset", nullptr};
    case 468: return {"Register light keyframe", "mms.command.light.register", nullptr};
    case 469: return ActionLabel("Collapse light panel", "mms.command.light.panel.collapse");
    case 470: return ActionLabel("Expand light panel", "mms.command.light.panel.expand");
    case panel::kSelfShadowRangeSlider: case panel::kSelfShadowRangeEdit: return {"Self-shadow range", nullptr, "mms.property.light.self_shadow_range"};
    case panel::kEditOffCheckbox: return {"Self-shadow off", "mms.command.light.self_shadow_off", nullptr};
    case panel::kEditMode1Checkbox: return {"Self-shadow mode 1", "mms.command.light.self_shadow_mode1", nullptr};
    case panel::kEditMode2Checkbox: return {"Self-shadow mode 2", "mms.command.light.self_shadow_mode2", nullptr};
    case 565: return {"Register self-shadow keyframe", "mms.command.light.self_shadow_register", nullptr};
    case 566: return ActionLabel("Collapse self-shadow panel", "mms.command.light.self_shadow_panel.collapse");
    case 567: return ActionLabel("Expand self-shadow panel", "mms.command.light.self_shadow_panel.expand");
    case panel::kAdaptiveShadowCheckbox: return {"Adaptive shadow resolution", nullptr, "mms.property.light.adaptive_shadow_resolution"};
    case panel::kShadowFilterCheckbox: return {"Shadow filtering", nullptr, "mms.property.light.shadow_filtering"};

    // Accessory region
    case panel::kAccessoryCombo: return {"Accessory selector", nullptr, "mms.property.accessory.selected"};
    case 472: return {"Load accessory", "mms.command.accessory.load", nullptr};
    case 473: return {"Delete accessory", "mms.command.accessory.delete", nullptr};
    case panel::kMainComboGround: return {"Accessory parent model", nullptr, "mms.property.accessory.parent_model"};
    case panel::kAttachBoneCombo: return {"Accessory parent bone", nullptr, "mms.property.accessory.parent_bone"};
    case panel::kAccessoryVisibleCheckbox: return {"Accessory visible", nullptr, "mms.property.accessory.visible"};
    case panel::kAccessoryAddBlendCheckbox: return {"Accessory additive blend", nullptr, "mms.property.accessory.add_blend"};
    case panel::kAccPosXEdit: return {"Accessory position X", nullptr, "mms.property.accessory.position.x"};
    case panel::kAccPosYEdit: return {"Accessory position Y", nullptr, "mms.property.accessory.position.y"};
    case panel::kAccPosZEdit: return {"Accessory position Z", nullptr, "mms.property.accessory.position.z"};
    case panel::kAccRotXEdit: return {"Accessory rotation X", nullptr, "mms.property.accessory.rotation.x"};
    case panel::kAccRotYEdit: return {"Accessory rotation Y", nullptr, "mms.property.accessory.rotation.y"};
    case panel::kAccRotZEdit: return {"Accessory rotation Z", nullptr, "mms.property.accessory.rotation.z"};
    case panel::kAccScaleXEdit: return {"Accessory scale", nullptr, "mms.property.accessory.scale"};
    case panel::kAccScaleYEdit: return {"Accessory opacity", nullptr, "mms.property.accessory.opacity"};
    case panel::kAccessoryShadowCheckbox: return {"Accessory shadow", nullptr, "mms.property.accessory.shadow"};
    case 487: return {"Register accessory keyframe", "mms.command.accessory.register", nullptr};
    case 488: return ActionLabel("Collapse accessory panel", "mms.command.accessory.panel.collapse");
    case 489: return ActionLabel("Expand accessory panel", "mms.command.accessory.panel.expand");
    case int(curve_editor::kAccessoryCurve): return {"Accessory curve editor", "mms.command.accessory.open_curve_editor", nullptr};

    // Viewport toolbar region
    case panel::kModelEditToggle: return {"Toggle model or camera mode", "mms.command.viewport.toggle_model_edit", nullptr};
    case 537: return {"Viewport move X", "mms.command.viewport.move_x", nullptr};
    case 538: return {"Viewport move Y", "mms.command.viewport.move_y", nullptr};
    case 539: return {"Viewport move Z", "mms.command.viewport.move_z", nullptr};
    case 540: return {"Viewport rotate X", "mms.command.viewport.rotate_x", nullptr};
    case 541: return {"Viewport rotate Y", "mms.command.viewport.rotate_y", nullptr};
    case 542: return {"Viewport rotate Z", "mms.command.viewport.rotate_z", nullptr};
    case panel::kCameraDistanceButton: return {"Reset camera distance", "mms.command.viewport.reset_distance", nullptr};
    case panel::kReadoutPosXEdit: return {"Viewport position X readout", nullptr, "mms.property.viewport.readout_pos_x"};
    case panel::kReadoutPosYEdit: return {"Viewport position Y readout", nullptr, "mms.property.viewport.readout_pos_y"};
    case panel::kReadoutPosZEdit: return {"Viewport position Z readout", nullptr, "mms.property.viewport.readout_pos_z"};
    case panel::kReadoutRotXEdit: return {"Viewport rotation X readout", nullptr, "mms.property.viewport.readout_rot_x"};
    case panel::kReadoutRotYEdit: return {"Viewport rotation Y readout", nullptr, "mms.property.viewport.readout_rot_y"};
    case panel::kReadoutRotZEdit: return {"Viewport rotation Z readout", nullptr, "mms.property.viewport.readout_rot_z"};
    case panel::kReadoutDistEdit: return {"Viewport camera distance readout", nullptr, "mms.property.viewport.readout_distance"};
    case panel::kInfoCheckbox: return {"Info display", nullptr, "mms.property.viewport.info_visible"};
    case panel::kFrameVolumeCheckbox: return {"Frame volume enable", nullptr, "mms.property.viewport.frame_volume_enabled"};
    case 553: return {"Go to frame", "mms.command.viewport.goto_frame", nullptr};
    case panel::kGotoFrameEdit: return {"Go to frame input", nullptr, "mms.property.viewport.goto_frame"};
    case 555: return {"Set viewport view", "mms.command.viewport.set_view", nullptr};
    case panel::kSelfShadowCheckbox: return {"Self-shadow display", nullptr, "mms.property.viewport.self_shadow_visible"};
    case panel::kCoordAxisCheckbox: return {"Coordinate axis display", nullptr, "mms.property.viewport.coord_axis_visible"};
    case panel::kReadoutScaleLabel: return {"Bone scale readout label", nullptr, "mms.property.viewport.readout_scale_label"};
    case 571: return {"Viewport scale X", "mms.command.viewport.scale_x", nullptr};
    case panel::kReadoutScaleXEdit: return {"Viewport scale X readout", nullptr, "mms.property.viewport.readout_scale_x"};
    case 574: return {"Viewport scale Y", "mms.command.viewport.scale_y", nullptr};
    case panel::kReadoutScaleYEdit: return {"Viewport scale Y readout", nullptr, "mms.property.viewport.readout_scale_y"};
    case 576: return {"Viewport scale Z", "mms.command.viewport.scale_z", nullptr};
    case panel::kReadoutScaleZEdit: return {"Viewport scale Z readout", nullptr, "mms.property.viewport.readout_scale_z"};
    default: return {};
    }
}

struct ExtraControl { int id; const char* label; };
constexpr ExtraControl kExtraControls[] = {
    {panel::kForcePasteButton, "Force paste"},
    {panel::kAdaptiveShadowCheckbox, "Adaptive shadow resolution"},
    {panel::kShadowFilterCheckbox, "Shadow filtering"},
    {int(curve_editor::kAccessoryCurve), "Accessory curve editor"},
    {int(curve_editor::kInterpolationCurve), "Interpolation curve editor"},
    {kInterpolationMode, "Interpolation mode"},
    {int(curve_editor::kMorphCurve), "Eyebrow curve editor"},
    // These lane IDs are declared by curve_host::kMorphCurveLane.
    {32904, "Eye curve editor"}, {32905, "Mouth curve editor"}, {32906, "Other morph curve editor"},
};
}

struct NativeUiCatalog::Impl {
    struct Observer {
        Impl* owner = nullptr;
        HWND window = nullptr;
        std::uint64_t instance = 0;
        bool main = false, installed = false;
        Observer(Impl& value, HWND target, std::uint64_t generation, bool root)
            : owner(&value), window(target), instance(generation), main(root) {}
        // If native subclass removal unexpectedly fails, keep the callback
        // context alive but disconnected until that window reaches NCDESTROY.
        // A failed cleanup must never leave a freed context in comctl32.
        static void Release(Observer* self) noexcept {
            if (self->installed && self->window) {
                DWORD_PTR value = 0;
                if (GetWindowSubclass(self->window, Procedure, reinterpret_cast<UINT_PTR>(self), &value) &&
                    value == reinterpret_cast<DWORD_PTR>(self) &&
                    !RemoveWindowSubclass(self->window, Procedure, reinterpret_cast<UINT_PTR>(self))) {
                    self->owner = nullptr;
                    return;
                }
            }
            delete self;
        }
        static std::shared_ptr<Observer> Create(Impl& owner, HWND window, std::uint64_t instance, bool main) {
            return std::shared_ptr<Observer>(new Observer(owner, window, instance, main), Release);
        }
        MmsResult Install() noexcept {
            if (!SetWindowSubclass(window, Procedure, reinterpret_cast<UINT_PTR>(this), reinterpret_cast<DWORD_PTR>(this)))
                return MMS_E_FAILED;
            installed = true;
            return MMS_OK;
        }
        bool Current() const noexcept {
            if (!owner || !installed || !window || !OwnedWindow(window, owner->thread)) return false;
            DWORD_PTR value = 0;
            return GetWindowSubclass(window, Procedure, reinterpret_cast<UINT_PTR>(this), &value) &&
                value == reinterpret_cast<DWORD_PTR>(this);
        }
        static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wp, LPARAM lp,
                                          UINT_PTR id, DWORD_PTR data) noexcept {
            auto* self = reinterpret_cast<Observer*>(data);
            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(window, Procedure, id);
                self->installed = false; self->window = nullptr;
                if (self->owner && self->main) {
                    self->owner->main = nullptr;
                    self->owner->registry.Paint().Bind(nullptr);
                    self->owner->registry.Catalog().Suspend();
                } else if (self->owner) self->owner->registry.Catalog().RetireInstance(self->instance);
                if (!self->owner) {
                    const auto result = DefSubclassProc(window, message, wp, lp);
                    delete self;
                    return result;
                }
            }
            return DefSubclassProc(window, message, wp, lp);
        }
    };

    UiRegistry& registry;
    const DWORD thread = GetCurrentThreadId();
    HWND main;
    NativeEditorLayout editorLayout;
    std::shared_ptr<Observer> mainObserver;
    std::map<int, std::shared_ptr<Observer>> controls;
    std::map<std::string, std::shared_ptr<Observer>> windows;
    native_menu_snapshot::Snapshot menu;
    bool haveMenu = false;
    std::uint64_t menuStructure = 0;
    std::vector<std::uint64_t> menuInstances;

    Impl(UiRegistry& value, HWND window, NativeEditorLayout layout)
        : registry(value), main(window), editorLayout(std::move(layout)) {
        if (!OwnedWindow(main, thread)) throw std::invalid_argument("native catalog owner window/thread");
        mainObserver = Observer::Create(*this, main, registry.NewPresentationInstance(), true);
        if (mainObserver->Install() != MMS_OK) throw std::runtime_error("native catalog owner lifetime observer");
        registry.Paint().Bind(main);
    }
    ~Impl() {
        // The owning NativeUi adapter creates and destroys this module on its
        // UI thread. Detach observers before invalidating the published data.
        windows.clear(); controls.clear(); mainObserver.reset();
        registry.Catalog().Suspend();
        registry.Paint().Bind(nullptr);
    }

    HostUiCatalogEntry Root(const char* id, const char* label, std::uint32_t scope) const {
        HostUiCatalogEntry entry;
        entry.id = id; entry.label = label; entry.scope = scope;
        entry.instance = mainObserver->instance;
        entry.knownFields = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_PRESENTATION;
        return entry;
    }

    MmsResult CaptureControls(HostUiCatalogPublication& publication,
        std::map<int, std::shared_ptr<Observer>>& candidate, std::uint32_t dpi) {
        std::set<int> declared;
        std::uint32_t ordinal = 0;
        const auto add = [&](int id, std::string label, const char* commandId, const char* propertyId) -> MmsResult {
            if (!declared.insert(id).second) return MMS_E_CONFLICT;
            const std::uint32_t order = ordinal++;
            const HWND window = GetDlgItem(main, id);
            if (!window) return MMS_OK; // A declared but absent control is not materialized.
            if (!OwnedWindow(window, thread) || GetParent(window) != main) return MMS_E_STALE;
            std::shared_ptr<Observer> observer;
            const auto previous = controls.find(id);
            if (previous != controls.end() && previous->second->window == window && previous->second->Current())
                observer = previous->second;
            else {
                observer = Observer::Create(*this, window, registry.NewPresentationInstance(), false);
                if (const auto result = observer->Install()) return result;
            }
            wchar_t name[256]{};
            const int length = GetClassNameW(window, name, int(std::size(name)));
            if (length <= 0 || length >= int(std::size(name)) - 1) return MMS_E_FAILED;
            HostUiCatalogEntry entry;
            entry.id = "mms.catalog.main.control." + std::to_string(id);
            entry.parentId = kControlsRoot; entry.label = std::move(label);
            if (commandId) entry.commandId = commandId;
            if (propertyId) entry.propertyId = propertyId;
            entry.instance = observer->instance; entry.scope = MMS_UI_CATALOG_MAIN_CONTROLS;
            entry.ordinal = order; entry.role = ControlRole(name); entry.kind = ControlKind(entry.role);
            entry.knownFields = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE |
                MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS;
            if (IsWindowEnabled(window)) entry.state |= MMS_UI_CATALOG_STATE_ENABLED;
            if (IsWindowVisible(window)) entry.state |= MMS_UI_CATALOG_STATE_VISIBLE;
            if (entry.role == MMS_UI_CATALOG_ROLE_BUTTON && IsCheckableButton(window)) {
                entry.knownFields |= MMS_UI_CATALOG_CHECKED;
                if (SendMessageW(window, BM_GETCHECK, 0, 0) == BST_CHECKED)
                    entry.state |= MMS_UI_CATALOG_STATE_CHECKED;
            }
            if (const auto result = Bounds(window, main, dpi, entry)) return result;
            if (!observer->Current() || GetDlgItem(main, id) != window) return MMS_E_STALE;
            candidate.emplace(id, std::move(observer));
            publication.entries.push_back(std::move(entry));
            return MMS_OK;
        };
        for (const auto& spec : ui::kControls) {
            const auto semantics = SemanticMetadata(spec.id);
            std::string label = semantics.preferLabel ? std::string{} : StaticLabel(spec);
            if (label.empty() && semantics.label) label = semantics.label;
            if (const auto result = add(spec.id, std::move(label), semantics.commandId, semantics.propertyId)) return result;
        }
        for (const auto& extra : kExtraControls) {
            const auto semantics = SemanticMetadata(extra.id);
            if (const auto result = add(extra.id, extra.label, semantics.commandId, semantics.propertyId)) return result;
        }
        return MMS_OK;
    }

    MmsResult CaptureWindows(HostUiCatalogPublication& publication,
        std::map<std::string, std::shared_ptr<Observer>>& candidate,
        std::uint32_t mainDpi, HWND& floatingWindow, std::shared_ptr<Observer>& floatingObserver) {
        struct EnumState {
            DWORD thread = 0;
            HWND main = nullptr;
            std::vector<HWND> handles;
        } state{thread, main, {}};
        EnumThreadWindows(thread, [](HWND hwnd, LPARAM lp) -> BOOL {
            auto& s = *reinterpret_cast<EnumState*>(lp);
            if (hwnd != s.main && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD) == 0 &&
                OwnedWindow(hwnd, s.thread))
                s.handles.push_back(hwnd);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&state));

        HWND detectedFloating = nullptr;
        for (HWND hwnd : state.handles) {
            wchar_t cls[128]{};
            const int len = GetClassNameW(hwnd, cls, int(std::size(cls)));
            if (len > 0 && !_wcsicmp(cls, L"MicWindow")) { detectedFloating = hwnd; break; }
        }

        std::set<std::string> usedIds;
        std::uint32_t ordinal = 0, genericDialogOrdinal = 0;
        for (HWND hwnd : state.handles) {
            if (!OwnedWindow(hwnd, thread)) continue;
            wchar_t cls[128]{};
            const int len = GetClassNameW(hwnd, cls, int(std::size(cls)));
            if (len <= 0 || len >= int(std::size(cls)) - 1) continue;

            std::string id, label, commandId;
            if (!_wcsicmp(cls, L"MicWindow")) {
                id = kFloatingViewportId;
                label = "Floating viewport window";
                commandId = "mms.command.menu.view.separate_window";
            } else if (!_wcsicmp(cls, L"RecWindow")) {
                id = "mms.catalog.window.recording";
                label = "Recording window";
                commandId = "mms.command.menu.file.render_avi";
            } else if (!_wcsicmp(cls, L"MikuMikuStudioCurveEditorWindow")) {
                id = "mms.catalog.window.curve_editor";
                label = "Animation curve editor";
                commandId = "mms.command.bottom.open_interpolation_curve_editor";
            } else if (!_wcsicmp(cls, L"#32770")) {
                const HWND owner = GetWindow(hwnd, GW_OWNER);
                if (owner != main && (!detectedFloating || owner != detectedFloating)) continue;
                if (GetDlgItem(hwnd, 601) && GetDlgItem(hwnd, 606)) {
                    id = "mms.catalog.window.dialog.settings_center";
                    label = "Settings Center";
                    commandId = "mms.command.menu.help.settings_center";
                } else if (GetDlgItem(hwnd, 9201) && GetDlgItem(hwnd, 9202)) {
                    id = "mms.catalog.window.dialog.cache_manager";
                    label = "Cache management";
                    commandId = "mms.command.menu.help.cache_manager";
                } else if (GetDlgItem(hwnd, 9121) && GetDlgItem(hwnd, 9130)) {
                    id = "mms.catalog.window.dialog.autosave";
                    label = "Automatic backup settings";
                    commandId = "mms.command.menu.help.autosave_settings";
                } else if (GetDlgItem(hwnd, 9141) && GetDlgItem(hwnd, 9142)) {
                    id = "mms.catalog.window.dialog.backup_naming";
                    label = "Backup naming";
                    commandId = "mms.command.menu.help.backup_naming";
                } else if (GetDlgItem(hwnd, panel::kGroundShadowSlider) && GetDlgItem(hwnd, panel::kGroundShadowEdit)) {
                    id = "mms.catalog.window.dialog.ground_shadow";
                    label = "Ground shadow color";
                    commandId = "mms.command.menu.view.ground_shadow_color";
                } else if (GetDlgItem(hwnd, panel::kEdgeThicknessEdit) && GetDlgItem(hwnd, panel::kEdgeThicknessSlider)) {
                    id = "mms.catalog.window.dialog.edge_thickness";
                    label = "Edge line thickness";
                    commandId = "mms.command.menu.view.edge_thickness";
                } else if (GetDlgItem(hwnd, panel::kGravityAccelEdit) && GetDlgItem(hwnd, panel::kGravityNoiseCheckbox)) {
                    id = "mms.catalog.window.dialog.gravity";
                    label = "Gravity setting";
                    commandId = "mms.command.menu.physics.gravity_setting";
                } else {
                    id = "mms.catalog.window.dialog." + std::to_string(genericDialogOrdinal++);
                    label = "Native dialog";
                }
            } else {
                continue;
            }
            if (!usedIds.insert(id).second) {
                id += "." + std::to_string(ordinal);
                if (!usedIds.insert(id).second) continue;
            }
            std::shared_ptr<Observer> observer;
            const auto previous = windows.find(id);
            if (previous != windows.end() && previous->second->window == hwnd && previous->second->Current())
                observer = previous->second;
            else {
                observer = Observer::Create(*this, hwnd, registry.NewPresentationInstance(), false);
                if (const auto result = observer->Install()) return result;
            }
            HostUiCatalogEntry entry;
            entry.id = id;
            entry.parentId = kWindowsRoot;
            entry.label = std::move(label);
            entry.commandId = std::move(commandId);
            entry.instance = observer->instance;
            entry.scope = MMS_UI_CATALOG_MAIN_CONTROLS;
            entry.ordinal = ordinal++;
            entry.kind = MMS_UI_GROUP;
            entry.role = MMS_UI_CATALOG_ROLE_UNKNOWN;
            entry.knownFields = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE |
                MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS;
            if (IsWindowEnabled(hwnd)) entry.state |= MMS_UI_CATALOG_STATE_ENABLED;
            if (IsWindowVisible(hwnd)) entry.state |= MMS_UI_CATALOG_STATE_VISIBLE;
            if (const auto result = Bounds(hwnd, main, mainDpi, entry)) return result;
            if (!observer->Current()) return MMS_E_STALE;
            if (id == kFloatingViewportId) {
                floatingWindow = hwnd;
                floatingObserver = observer;
            }
            candidate.emplace(id, std::move(observer));
            publication.entries.push_back(std::move(entry));
        }
        return MMS_OK;
    }

    MmsResult CaptureHotspots(HostUiCatalogPublication& publication, std::uint32_t mainDpi,
        HWND floatingWindow, const std::shared_ptr<Observer>& floatingObserver) const {
        const WindowDpiScope scope(main);
        const auto clientRectOf = [&](HWND child, RECT& out) noexcept -> bool {
            if (!child || !OwnedWindow(child, thread) || !GetWindowRect(child, &out)) return false;
            SetLastError(ERROR_SUCCESS);
            return MapWindowPoints(nullptr, main, reinterpret_cast<POINT*>(&out), 2) != 0 ||
                GetLastError() == ERROR_SUCCESS;
        };
        const auto toDipRect = [](float left, float top, float right, float bottom, std::uint32_t dpi) noexcept -> MmsUiDirtyRectV1 {
            const double scale = 96.0 / (dpi >= 48 && dpi <= 960 ? dpi : 96);
            const float w = right > left ? right - left : 0.0f;
            const float h = bottom > top ? bottom - top : 0.0f;
            return {float(double(left) * scale), float(double(top) * scale),
                float(double(w) * scale), float(double(h) * scale)};
        };
        std::uint32_t ordinal = 0;
        const auto emit = [&](const char* id, const char* parentId, const char* label,
            const char* commandId, const char* propertyId, std::uint64_t instance,
            const MmsUiDirtyRectV1& bounds, bool visible, bool enabled, const RECT* pixels = nullptr,
            bool pointerInput = false, bool paintLayer = false) {
            HostUiCatalogEntry entry;
            entry.id = id;
            entry.parentId = parentId;
            entry.label = label;
            if (commandId) entry.commandId = commandId;
            if (propertyId) entry.propertyId = propertyId;
            entry.instance = instance;
            entry.bounds = bounds;
            // Floating HUD positions are relative to the floating client.
            // Its local coordinates cannot be treated as main-client DIPs.
            entry.localSpaceOnly = instance != mainObserver->instance;
            entry.pointerInput = pointerInput;
            entry.paintLayer = paintLayer;
            if (pixels) {
                entry.pixelBounds = true;
                entry.leftPx = pixels->left;
                entry.topPx = pixels->top;
                entry.rightPx = pixels->right;
                entry.bottomPx = pixels->bottom;
            }
            entry.scope = MMS_UI_CATALOG_MAIN_CONTROLS;
            entry.kind = MMS_UI_BUTTON;
            entry.role = MMS_UI_CATALOG_ROLE_BUTTON;
            entry.ordinal = ordinal++;
            entry.knownFields = MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE |
                MMS_UI_CATALOG_PRESENTATION | MMS_UI_CATALOG_BOUNDS;
            if (enabled) entry.state |= MMS_UI_CATALOG_STATE_ENABLED;
            if (visible) entry.state |= MMS_UI_CATALOG_STATE_VISIBLE;
            publication.entries.push_back(std::move(entry));
        };

        const bool mainEnabled = IsWindowEnabled(main) != FALSE;
        const bool mainVisible = IsWindowVisible(main) != FALSE;
        if (editorLayout) {
            RECT client{};
            if (!GetClientRect(main, &client)) return MMS_E_STALE;
            const auto regions = editorLayout(client);
            const bool shown = regions.visible && mainVisible && !IsIconic(main);
            const auto editor = [&](const char* id, const char* label, const char* command,
                                    const char* property, const RECT& rect, bool enabled, uint32_t part = 0) {
                // Keep the original local origin even when the client clips a region.
                RECT intersection{};
                const bool visible = shown && IntersectRect(&intersection, &client, &rect);
                emit(id, kHotspotsRoot, label, command, property, mainObserver->instance,
                    toDipRect(float(rect.left), float(rect.top), float(rect.right), float(rect.bottom), mainDpi),
                    visible, mainEnabled && enabled, &rect, true, true);
                if (part) {
                    auto axes = std::make_shared<HostTimelinePart>();
                    axes->part = part;
                    // Native timeline regions start inside the client. The
                    // minimum sidebar can extend past a narrow window.
                    axes->rightPx = visible ? intersection.right : rect.right;
                    axes->bottomPx = visible ? intersection.bottom : rect.bottom;
                    if (part != MMS_UI_TIMELINE_TRACKS)
                        axes->columns.assign(regions.columns.begin(),
                            std::lower_bound(regions.columns.begin(), regions.columns.end(), axes->rightPx));
                    if (part != MMS_UI_TIMELINE_RULER)
                        axes->rows.assign(regions.rows.begin(),
                            std::lower_bound(regions.rows.begin(), regions.rows.end(), axes->bottomPx));
                    publication.entries.back().timeline = std::move(axes);
                }
            };
            editor("mms.catalog.main.hotspot.timeline.ruler", "Timeline ruler",
                "mms.command.timeline.scrub_playhead", "mms.property.timeline.current_frame",
                regions.ruler, regions.interactive, MMS_UI_TIMELINE_RULER);
            editor("mms.catalog.main.hotspot.timeline.grid", "Timeline keyframe grid",
                "mms.command.timeline.select_keyframe", nullptr, regions.grid, regions.interactive, MMS_UI_TIMELINE_GRID);
            editor("mms.catalog.main.hotspot.timeline.tracks", "Timeline track list",
                "mms.command.timeline.select_track", nullptr, regions.tracks, regions.interactive, MMS_UI_TIMELINE_TRACKS);
            editor("mms.catalog.main.hotspot.interpolation.curve", "Interpolation curve",
                "mms.command.bottom.edit_interpolation_curve", nullptr, regions.curve, regions.curveEditable);
            auto& curve = publication.entries.back();
            curve.curve = HostCurveClip{(std::min)(curve.rightPx, int32_t(client.right)),
                                        (std::min)(curve.bottomPx, int32_t(client.bottom))};
        }
        RECT vRect{}, hRect{};
        const bool haveTimeline = clientRectOf(GetDlgItem(main, panel::kTimelineVScroll), vRect) &&
            clientRectOf(GetDlgItem(main, panel::kTimelineHScroll), hRect);
        if (haveTimeline) {
            emit("mms.catalog.main.hotspot.layout.sidebar_divider", kHotspotsRoot, "Sidebar divider",
                "mms.command.layout.resize_sidebar", nullptr,
                mainObserver->instance,
                toDipRect(float(vRect.right), 0.0f, float(vRect.right + 9), float(hRect.bottom), mainDpi),
                mainVisible, mainEnabled);
        }

        // Viewport HUD custom-drawn hotspots: use viewport_tool_layout.hpp (the
        // shared draw/hit-test single source of truth). Docked HUD binds to main;
        // floating viewport HUD binds to MicWindow so dock/float transitions
        // retire the old instance cleanly.
        RECT viewRect{};
        std::uint32_t hudDpi = mainDpi;
        const char* hudParent = kHotspotsRoot;
        std::uint64_t hudInstance = mainObserver->instance;
        bool hudVisible = mainVisible, hudEnabled = mainEnabled;
        if (floatingWindow && floatingObserver && floatingObserver->Current()) {
            const WindowDpiScope floatScope(floatingWindow);
            if (GetClientRect(floatingWindow, &viewRect)) {
                hudDpi = WindowDpi(floatingWindow);
                hudParent = kFloatingViewportId;
                hudInstance = floatingObserver->instance;
                hudVisible = IsWindowVisible(floatingWindow) != FALSE;
                hudEnabled = IsWindowEnabled(floatingWindow) != FALSE;
            }
        } else {
            RECT mainClient{};
            if (GetClientRect(main, &mainClient)) {
                viewRect.left = haveTimeline ? vRect.right + 9 : 0;
                viewRect.top = 0;
                viewRect.right = mainClient.right;
                viewRect.bottom = mainClient.bottom;
                RECT infoRect{};
                if (clientRectOf(GetDlgItem(main, panel::kInfoCheckbox), infoRect) && infoRect.top > viewRect.top)
                    viewRect.bottom = infoRect.top;
                else if (haveTimeline && hRect.bottom > viewRect.top)
                    viewRect.bottom = hRect.bottom;
            }
        }
        if (viewRect.right > viewRect.left && viewRect.bottom > viewRect.top) {
            const auto anchor = viewport_tool_layout::Make(viewRect, 1.0f, viewport_tool_layout::kDefaultCorner);
            emit("mms.catalog.main.hotspot.viewport.hud.coord_strip", hudParent,
                "Viewport HUD coordinate space strip", "mms.command.viewport.hud.toggle_coord_space", nullptr,
                hudInstance,
                toDipRect(anchor.X(viewport_tool_layout::kRowLeftUnits), anchor.CoordHitTop(),
                    anchor.X(viewport_tool_layout::kRowRightUnits), anchor.CoordHitBottom(), hudDpi),
                hudVisible, hudEnabled);

            struct AxisSpec { const char* suffix; const char* axisLabel; };
            constexpr AxisSpec kAxes[3] = {{"x", "X"}, {"y", "Y"}, {"z", "Z"}};
            for (int col = 0; col < 3; ++col) {
                const float colLeft = anchor.X(viewport_tool_layout::kColumnHitLeftUnits[col]);
                const float colRight = anchor.X(viewport_tool_layout::kColumnHitRightUnits[col]);
                const std::string rotId = std::string("mms.catalog.main.hotspot.viewport.hud.rotate_") + kAxes[col].suffix;
                const std::string rotLabel = std::string("Viewport HUD rotate ") + kAxes[col].axisLabel;
                const std::string rotCmd = std::string("mms.command.viewport.rotate_") + kAxes[col].suffix;
                emit(rotId.c_str(), hudParent, rotLabel.c_str(), rotCmd.c_str(), nullptr,
                    hudInstance,
                    toDipRect(colLeft, anchor.Y(viewport_tool_layout::kRotateRowTopUnits),
                        colRight, anchor.Y(viewport_tool_layout::kRotateRowBottomUnits), hudDpi),
                    hudVisible, hudEnabled);

                const std::string movId = std::string("mms.catalog.main.hotspot.viewport.hud.move_") + kAxes[col].suffix;
                const std::string movLabel = std::string("Viewport HUD move ") + kAxes[col].axisLabel;
                const std::string movCmd = std::string("mms.command.viewport.move_") + kAxes[col].suffix;
                emit(movId.c_str(), hudParent, movLabel.c_str(), movCmd.c_str(), nullptr,
                    hudInstance,
                    toDipRect(colLeft, anchor.Y(viewport_tool_layout::kMoveRowTopUnits),
                        colRight, anchor.Y(viewport_tool_layout::kMoveRowBottomUnits), hudDpi),
                    hudVisible, hudEnabled);
            }
            const float scaleTop = anchor.ScaleY(viewport_tool_layout::kScaleRowTopUnits);
            const float scaleBottom = anchor.ScaleY(viewport_tool_layout::kScaleRowBottomUnits);
            struct ScaleSpec { const char* id; const char* label; const char* cmd; int column; };
            constexpr ScaleSpec kScales[4] = {
                {"mms.catalog.main.hotspot.viewport.hud.scale_uniform", "Viewport HUD uniform scale", "mms.command.viewport.scale_uniform", 0},
                {"mms.catalog.main.hotspot.viewport.hud.scale_x", "Viewport HUD scale X", "mms.command.viewport.scale_x", 1},
                {"mms.catalog.main.hotspot.viewport.hud.scale_y", "Viewport HUD scale Y", "mms.command.viewport.scale_y", 2},
                {"mms.catalog.main.hotspot.viewport.hud.scale_z", "Viewport HUD scale Z", "mms.command.viewport.scale_z", 3},
            };
            for (const auto& s : kScales) {
                const float leftUnits = anchor.ScaleLeftUnits(s.column);
                const float cellLeft = anchor.X(leftUnits);
                const float cellRight = anchor.X(leftUnits - viewport_tool_layout::kScaleCellWidthUnits);
                emit(s.id, hudParent, s.label, s.cmd, nullptr,
                    hudInstance, toDipRect(cellLeft, scaleTop, cellRight, scaleBottom, hudDpi),
                    hudVisible, hudEnabled);
            }
        }
        return MMS_OK;
    }

    MmsResult Observe(const std::vector<NativeCatalogMenuAlias>& aliases) {
        if (GetCurrentThreadId() != thread) return MMS_E_THREAD;
        if (!main || !mainObserver->Current()) return MMS_E_STALE;
        native_menu_snapshot::Snapshot captured;
        if (const auto result = MenuResult(native_menu_snapshot::Capture(main, {}, captured))) return result;
        const bool replaced = !haveMenu || !SameStructure(menu, captured);
        const std::uint64_t structure = replaced ? registry.NewPresentationInstance() : menuStructure;
        std::vector<std::uint64_t> instances;
        instances.reserve(captured.items.size());
        HostUiCatalogPublication publication;
        publication.availableScopes = MMS_UI_CATALOG_MAIN_MENU | MMS_UI_CATALOG_MAIN_CONTROLS;
        publication.coverageFlags = MMS_UI_CATALOG_MATERIALIZED_MENU | MMS_UI_CATALOG_DECLARED_CONTROLS |
            MMS_UI_CATALOG_INCOMPLETE_NATIVE;
        publication.entries.reserve(captured.items.size() + std::size(ui::kControls) + std::size(kExtraControls) + 32);
        publication.entries.push_back(Root(kMenuRoot, "Main menu (materialized)", MMS_UI_CATALOG_MAIN_MENU));
        publication.entries.push_back(Root(kControlsRoot, "Main controls (declared)", MMS_UI_CATALOG_MAIN_CONTROLS));
        publication.entries.push_back(Root(kWindowsRoot, "Auxiliary and dialog windows (materialized)", MMS_UI_CATALOG_MAIN_CONTROLS));
        publication.entries.push_back(Root(kHotspotsRoot, "Main timeline and HUD hotspots", MMS_UI_CATALOG_MAIN_CONTROLS));
        std::vector<std::string> rowIds;
        rowIds.reserve(captured.items.size());
        std::set<MmsHandle> usedAliases;
        for (std::size_t i = 0; i < captured.items.size(); ++i) {
            const auto& item = captured.items[i];
            if (item.parent != UINT32_MAX && item.parent >= i) return MMS_E_FAILED;
            const NativeCatalogMenuAlias* alias = nullptr;
            for (const auto& possible : aliases) {
                if (possible.menu != item.menu || possible.subMenu != item.subMenu ||
                    (possible.commandId == UINT32_MAX ? !item.subMenu : possible.commandId != item.commandId)) continue;
                if (alias || !possible.element || !ValidId(possible.id)) return MMS_E_CONFLICT;
                alias = &possible;
            }
            HostUiCatalogEntry entry;
            if (alias) {
                if (!usedAliases.insert(alias->element).second) return MMS_E_CONFLICT;
                entry.id = alias->id; entry.reuseElement = alias->element;
                // The backend resolves the original refresh presentation.
                // An unpresented registered alias never receives a fabricated instance.
                entry.instance = 0;
            } else {
                entry.id = "mms.catalog.main.menu.g" + std::to_string(structure) + ".row." + std::to_string(i);
                entry.instance = replaced || !menuInstances.at(i) ? registry.NewPresentationInstance() : menuInstances.at(i);
                entry.knownFields |= MMS_UI_CATALOG_PRESENTATION;
            }
            instances.push_back(entry.instance);
            entry.parentId = item.parent == UINT32_MAX ? kMenuRoot : rowIds[item.parent];
            entry.scope = MMS_UI_CATALOG_MAIN_MENU; entry.ordinal = item.position;
            entry.knownFields |= MMS_UI_CATALOG_ENABLED | MMS_UI_CATALOG_VISIBLE | MMS_UI_CATALOG_CHECKED;
            entry.state = MMS_UI_CATALOG_STATE_VISIBLE;
            if (!(item.state & (MFS_DISABLED | MFS_GRAYED))) entry.state |= MMS_UI_CATALOG_STATE_ENABLED;
            if (item.state & MFS_CHECKED) entry.state |= MMS_UI_CATALOG_STATE_CHECKED;
            if (item.textKnown) { entry.label = Utf8(std::wstring_view(item.text)); entry.knownFields |= MMS_UI_CATALOG_LABEL; }
            if (item.type & MFT_SEPARATOR) { entry.kind = MMS_UI_SEPARATOR; entry.role = MMS_UI_CATALOG_ROLE_SEPARATOR; }
            else if (item.subMenu) { entry.kind = MMS_UI_MENU; entry.role = MMS_UI_CATALOG_ROLE_MENU; }
            else {
                entry.kind = MMS_UI_MENU_ITEM; entry.role = MMS_UI_CATALOG_ROLE_MENU_ITEM;
                if (!alias) if (const char* cmd = MenuCommandId(item.commandId)) entry.commandId = cmd;
            }
            rowIds.push_back(entry.id);
            publication.entries.push_back(std::move(entry));
        }
        const std::uint32_t mainDpi = WindowDpi(main);
        publication.coordinateDpi = mainDpi;
        std::map<int, std::shared_ptr<Observer>> controlCandidate;
        if (const auto result = CaptureControls(publication, controlCandidate, mainDpi)) return result;
        std::map<std::string, std::shared_ptr<Observer>> windowCandidate;
        HWND floatingWindow = nullptr;
        std::shared_ptr<Observer> floatingObserver;
        if (const auto result = CaptureWindows(publication, windowCandidate, mainDpi, floatingWindow, floatingObserver)) return result;
        if (const auto result = CaptureHotspots(publication, mainDpi, floatingWindow, floatingObserver)) return result;
        if (!mainObserver->Current() || GetMenu(main) != reinterpret_cast<HMENU>(captured.rootMenu)) return MMS_E_STALE;
        for (const auto& [id, observer] : controlCandidate)
            if (!observer->Current() || GetDlgItem(main, id) != observer->window) return MMS_E_STALE;
        for (const auto& [id, observer] : windowCandidate)
            if (!observer->Current()) return MMS_E_STALE;
        if (const auto result = registry.Catalog().Publish(publication)) return result;
        // All allocations, observer installation and validation precede the
        // backend publication. These swaps cannot fail or invoke providers.
        menu = std::move(captured); haveMenu = true; menuStructure = structure;
        menuInstances.swap(instances); controls.swap(controlCandidate); windows.swap(windowCandidate);
        // Damage retired pixels only after the new catalog is fully live.
        registry.Paint().Validate();
        return MMS_OK;
    }
};

NativeUiCatalog::NativeUiCatalog(UiRegistry& registry, HWND main, NativeEditorLayout editorLayout)
    : impl_(std::make_unique<Impl>(registry, main, std::move(editorLayout))) {}
NativeUiCatalog::~NativeUiCatalog() = default;
MmsResult NativeUiCatalog::Observe(const std::vector<NativeCatalogMenuAlias>& aliases) noexcept {
    return Boundary([&] { return impl_->Observe(aliases); });
}
}
