#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "mikumikustudio/undo_storage.hpp"
#include "mikumikustudio/display_capacity.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/recording_state.hpp"
#include "mikumikustudio/key_pool.hpp"
// ===========================================================================
// CommandDispatch family: File/Play/Edit/View menu cases (0x47E8A0)
// ===========================================================================
// Cases 200..250 (0xC8..0xFA) of the 368-case switch in CommandDispatch
// (0x47E8A0): file open/save dialogs (GetOpenFileNameW/GetSaveFileNameW),
// modal editor dialogs (DialogBoxParamA), menu check toggles
// (CheckMenuItem), confirmations (MessageBox) and frame-maintenance loops.
//   PORTING NOTE: stub migrated from src/unported/stubs.cpp (phase
//   scaffolding); real body filled by parallel port.  Reference:
//   ../translated/MikuMikuDance/fcn_0047e8a0.cpp
//
// Family semantics:
//   * The dispatch is thiscall: ebp == the app object (0x47E8F4 mov ebp,ecx),
//     so every [ebp+off] below is app field `off`.
//   * The file-open cases share the CommandImpl pattern: SetCurrentDirectoryW
//     (exe dir) -> OPENFILENAMEW with original filter/title strings ->
//     loader call (stubbed, VA recorded) -> dirty flag byte 0xA0B0D.
//   * DialogBoxParamA calls keep their original template ids (EN/JP) and
//     unported dialog procs as file-local extern stubs (see "Unported
//     dependencies" below; stubs.cpp must not be touched).
//   * 0xD4/0xDB/0xDE gate on the UI option flag byte 0x2F8 (kByteOptflag0).
//
// Case map (id -> original VA, jumptable 0x48F30C / index byte 0x48F650
// verified by coordinator - do not re-verify):
//   200:0x48BCF9  201:0x48E17F  202:0x487A6A  203:0x48789C  204:0x4898F9
//   205:0x489950  206:0x4876EC  207:0x489AF7  208:0x489B12  209:0x487E44
//   210:0x487BD0  211:0x47EAC7  212:0x47E90A  213:0x487091  214:0x487FA0
//   215:0x47FBF5  216:0x4871F9  217:0x4831EA  218:0x4832C8  219:0x48817E
//   220:0x483258  221:0x47FC97  222:0x48835D  223:0x489C62  224:0x488AE8
//   225:0x488DDE  226:0x488BD4  227:0x48944B  228:0x4890A7  229:0x48B4DF
//   230:0x48DACB  231:0x489279  232:0x487266  233:0x4873DB  234:0x48801B
//   235:0x488071  236:0x4880C7  237:0x483339  238:0x48338D  239:0x4833DA
//   240:0x483427  241:0x483474  242:0x48811D  243:0x489760  244:0x4897CE
//   245:0x489835  246:0x48989C  247:0x489E10  248:0x489F5B  249:0x48A03B
//   250:0x485387
//
// Implemented elsewhere (SKIP, do not re-implement):
//   200 (File: New), 0xC9 (About), 0xCA (load VPD), 0xCB (save VPD),
//   0xCC (reset), 0xCD (open PMM), 0xCE (open WAV), 0xCF/0xD3 (play/pause),
//   0xD0 (save PMM), 0xD1 (load VMD), 0xD2 (save VMD), 0xD5 (load AVI),
//   0xD6/0xD7/0xD8 (display toggles), 0xD9/0xDA/0xDC (select-all frames) -
//   all live in command_dispatch.cpp / command_impl.cpp.
//
// Ported in this file (id -> behaviour -> VA; all verified against the
// IDA disassembly of sub_47E8A0):
//   212 (0xD4, 0x47E90A)  screen-size dialog (sub_40ECE0, tpl 0x28D/0x25F);
//                         on OK re-run model/physics/render init chain
//   219 (0xDB, 0x48817E)  model-offset dialog (sub_40EEF0, tpl 0x28B/0x258);
//                         on OK add app+0xA08E4/8/C to every root-bone frame
//                         position, then PanelPaint + undo-record + dirty
//   221 (0xDD, 0x47FC97)  model-panel display toggle: app+0x918 byte +
//                         CheckMenuItem(0xDD, MF_CHECKED/UNCHECKED)
//   222 (0xDE, 0x48835D)  delete unused frames: clear used-flags, walk the
//                         bone/morph/accessory frame chains marking
//                         duplicates (x87 "<=" idiom), DeleteMarkedKeyframes purge,
//                         "%d point was deleted." report
//   223 (0xDF, 0x489C62)  output AVI: GetSaveFileNameW ("AVI files(*.avi)",
//                         Flags 6) + AVI-out options dialog (sub_40F2F0,
//                         tpl 0x28E/0x260) + Sub464760/Sub45E820
//   224 (0xE0, 0x488AE8)  load VSQ: OPENFILENAMEW ("vsq files(*.vsq)",
//                         "UserFile\Vsq", defext "vsq"), LoadVsqFile (VSQ load)
//   225 (0xE1, 0x488DDE)  frame-shift dialog (sub_40F0B0,
//                         tpl 0x28F/0x267): drop chain frames while
//                         (frame0 + app+0xA08F4) <= 0
//   226 (0xE2, 0x488BD4)  delete lip frames: confirm + PurgeMorphFrames(3)
//   227 (0xE3, 0x48944B)  randomly register blinking: find "まばたき" morph
//                         (9-byte name), blink dialog (sub_40F1E0,
//                         tpl 0x290/0x269), rand()-driven keyframes at
//                         frame/+2/+3/+6 via RegisterMorphKeyCurrent
//   228 (0xE4, 0x4890A7)  delete eyes frames: confirm + PurgeMorphFrames(2)
//   231 (0xE7, 0x489279)  delete eyebrow frames: confirm + PurgeMorphFrames(1)
//   232 (0xE8, 0x487266)  load background picture (multi-format filter,
//                         defext "bmp", DirBg/"UserFile\BackGround"),
//                         LoadBackgroundPicture (was Sub4337A0) + dirty
//   233 (0xE9, 0x4873DB)  accessory-bone display toggle (app+0x9E428 +
//                         0xE9 menu check, gated on app+0x9E42C)
//   234/235/236 (0xEA/0xEB/0xEC) FPS-cap radios: 1000/30/60 into
//                         app+0xA08E0 + menu checks
//   237..241 (0xED..0xF1) select all frames of the four global tracks
//                         (camera/light/self-shadow/gravity), followed by the 255
//                         accessory tables ("record used or first record"
//                         quirk) + PanelPaint.  Defect B2-10.
//   242 (0xF2, 0x48811D)  camera-frame multiply dialog (sub_44D2D0, tpl 0x291/
//                         0x26F); NOTE inverted gate (runs when 0x2F8 != 0)
//   243..246 (0xF3..0xF6) panel-mode radios: app+0x9EB84 0..3 + menu checks
//   247 (0xF7, 0x489E10)  undo on/off toggle: app+0x9ED98 + 0xF7 check +
//                         0x217 checkbox, camera floats cleared, reload
//                         chain + PostModelReload/PostViewRefresh/
//                         PostLanguageSweep2
//   248 (0xF8, 0x489F5B)  modeless ground-shadow-color dialog (sub_42DFF0, tpl 0x292/0x270)
//                         stored into app+0xA0B14, SW_SHOW
//   249 (0xF9, 0x48A03B)  modal accessory-settings dialog (sub_44CA40, tpl 0x293/0x273)
//   250 (0xFA, 0x485387)  paste to difference flame: confirm (accessary/
//                         bone by 0x2F8), selection clears, accessary
//                         record replay (app+0x370, 0x34 stride,
//                         Sub414110) or bone paste (undo records at
//                         model+0x26EC..0x2700, 0x24 snapshots,
//                         ResetBoneKeyCursor, record replay app+0x354, 0x54
//                         stride, RegisterBoneKey) + refresh chain
//   229 (0xE5, 0x48B4DF)  clear all frames: used-flags cleared, every
//                         morph gets a frame-0 keyframe at the current
//                         frame, watermark + undo record + refresh
//   230 (0xE6, 0x48DACB)  reset morph weights: table weights zeroed,
//                         panel morph sliders/edits (0x1F9..0x209) reset
// Cases 251..302 (View/option menu) are ported in command_view_menu.cpp;
// 282..287 menu toggles sit between 0x48B624 and 0x48DACB in the original
// (out of scope here).
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/force_paste.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/wic_mov_recorder.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include <Windows.h>
#include "mikumikustudio/recording_output_path.hpp"
#include <commctrl.h>
#include <commdlg.h>

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>

#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../plugins/native_global_commands.hpp"
#include "../plugins/native_camera_follow.hpp"
#include "../plugins/native_pose_scope.hpp"
#include "../plugins/native_object_commands.hpp"
#include "../plugins/native_morph_reset.hpp"
#include "../plugins/native_center_offset.hpp"
#include "../plugins/native_key_commands.hpp"
#include "../plugins/native_key_paste.hpp"
#include "../plugins/native_history_commands.hpp"
#include "../plugins/native_picture_history.hpp"
#include "../plugins/history_runtime.hpp"
#include "../plugins/native_camera_multiply.hpp"
#include "../plugins/native_morph_category.hpp"
#include "../plugins/native_morph_tools.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "mikumikustudio/runtime_log.hpp"
#endif
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include <algorithm>
#include <cmath>
#include <cerrno>
#include <limits>
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/mf_h264_recorder.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/playback_timing.hpp"

#include "dialog_scaffold.hpp"
#include "playback_timing_ui.hpp"
#include "export_save_prompt.hpp"
#include "export_physics_start.hpp"

namespace mikumikustudio {

// ---------------------------------------------------------------------------
// No offset-style app-state accesses remain in this file.  The one
// file-local offset below is a MODEL-object field (not app state),
// reached through model pointer arithmetic.
// ---------------------------------------------------------------------------
// D3D wrapper fields (the 0x1D574 render subsystem object reached via
// app->Renderer(); layout in d3d_wrapper.hpp): stereoEnabled (+0x1D566,
// stereo-3D gate byte), maxTextureWidth/maxTextureHeight (+0x1D568/+0x1D56C,
// D3DCAPS9 caps).

// ---------------------------------------------------------------------------
// Japanese strings, byte-exact Shift-JIS as in the binary.
// ---------------------------------------------------------------------------
// 0x52FC88: "不要ポイントの削除" (delete-unused-frame caption, 0xDE)
static const char kCaptionDelUnusedJp[] =
    "\x95\x73\x97\x76"                     // 不要
    "\x83\x7C\x83\x43\x83\x93\x83\x67"     // ポイント
    "\x82\xCC\x8D\xED\x8F\x9C";            // の削除
// 0x52FB60: "リップフレーム削除" (delete-lip-frame caption, 0xE2)
static const char kCaptionDelLipJp[] =
    "\x83\x8A\x83\x62\x83\x76\x83\x74\x83\x8C\x81\x5B\x83\x80"  // リップフレーム
    "\x8D\xED\x8F\x9C";                                        // 削除
// 0x52FB08: "リップのフレームを全て削除します\n表情フレームの変更は元に戻せません\n\nよろしいですか？"
static const char kMsgDelLipJp[] =
    "\x83\x8A\x83\x62\x83\x76\x82\xCC"     // リップの
    "\x83\x74\x83\x8C\x81\x5B\x83\x80\x82\xF0"  // フレームを
    "\x91\x53\x82\xC4\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"  // 全て削除します
    "\x95\x5C\x8F\xEE\x83\x74\x83\x8C\x81\x5B\x83\x80"  // 表情フレーム
    "\x82\xCC\x95\xCF\x8D\x58\x82\xCD"    // の変更は
    "\x8C\xB3\x82\xC9\x96\xDF\x82\xB9\x82\xDC\x82\xB9\x82\xF1\n\n"  // 元に戻せません
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48";  // よろしいですか？
// 0x52FA58: "目のフレームを全て削除します\n表情フレームの変更は元に戻せません\n\nよろしいですか？"
static const char kMsgDelEyesJp[] =
    "\x96\xDA\x82\xCC\x83\x74\x83\x8C\x81\x5B\x83\x80\x82\xF0"  // 目のフレームを
    "\x91\x53\x82\xC4\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"  // 全て削除します
    "\x95\x5C\x8F\xEE\x83\x74\x83\x8C\x81\x5B\x83\x80"  // 表情フレーム
    "\x82\xCC\x95\xCF\x8D\x58\x82\xCD"    // の変更は
    "\x8C\xB3\x82\xC9\x96\xDF\x82\xB9\x82\xDC\x82\xB9\x82\xF1\n\n"  // 元に戻せません
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48";  // よろしいですか？
// 0x52F9A8: "まゆのフレームを全て削除します\n表情フレームの変更は元に戻せません\n\nよろしいですか？"
static const char kMsgDelEyebrowJp[] =
    "\x82\xDC\x82\xE4\x82\xCC\x83\x74\x83\x8C\x81\x5B\x83\x80\x82\xF0"  // まゆのフレームを
    "\x91\x53\x82\xC4\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"  // 全て削除します
    "\x95\x5C\x8F\xEE\x83\x74\x83\x8C\x81\x5B\x83\x80"  // 表情フレーム
    "\x82\xCC\x95\xCF\x8D\x58\x82\xCD"    // の変更は
    "\x8C\xB3\x82\xC9\x96\xDF\x82\xB9\x82\xDC\x82\xB9\x82\xF1\n\n"  // 元に戻せません
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48";  // よろしいですか？
// 0x52FAAC: "新規作成" - the original reuses this string as the JP caption
// of the delete-eyes / delete-eyebrow confirmations (shared constant).
static const char kCaptionNewJp[] =
    "\x90\x56\x8B\x4B\x8D\xEC\x90\xAC";  // 新規作成
// 0x52F900: "このモデルの表情に「まばたき」がない為\n自動リップブランクはできません"
static const char kMsgNoBlinkMorphJp[] =
    "\x82\xB1\x82\xCC\x83\x82\x83\x66\x83\x8B\x82\xCC\x95\x5C\x8F\xEE\x82\xC9"
    "\x81\x68\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x81\x68\x82\xAA\x82\xC8\x82\xA2"
    "\x88\xD7\n\x8E\xA9\x93\xAE\x83\x8A\x83\x62\x83\x76\x83\x56\x83\x93\x83\x4E"
    "\x82\xCD\x82\xC5\x82\xAB\x82\xDC\x82\xB9\x82\xF1";
// 0x52A570: "まばたきランダム登録"
static const char kCaptionRegBlinkJp[] =
    "\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x83\x89\x83\x93\x83\x5F\x83\x80\x93\x6F\x98\x5E";
// 0x52F8A0: "まばたき追加" (blink-count report caption)
static const char kCaptionBlinkCntJp[] =
    "\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x92\xC7\x89\xC1";
// x64 0x7FF7CB54EB38 (x86 0x52FC9C): "%d個のポイントを削除しました" - the
// delete-unused-frames report format (case 222, JP branch of
// "%d point was deleted.").
static const char kFmtPointsDeletedJp[] =
    "%d"
    "\x8C\xC2"                                // 個
    "\x82\xCC"                                // の
    "\x83\x7C\x83\x43\x83\x93\x83\x67"        // ポイント
    "\x82\xF0"                                // を
    "\x8D\xED\x8F\x9C"                        // 削除
    "\x82\xB5\x82\xDC\x82\xB5\x82\xBD";       // しました
// x64 0x7FF7CB54EF80 (x86 0x52F8B0): "%d回のまばたきを追加しました" - the
// random-blink-registration report format (case 227, JP branch of
// "%d blinking is registerd").
static const char kFmtBlinksAddedJp[] =
    "%d"
    "\x89\xF1"                                // 回
    "\x82\xCC"                                // の
    "\x82\xDC\x82\xCE\x82\xBD\x82\xAB"        // まばたき
    "\x82\xF0"                                // を
    "\x92\xC7\x89\xC1"                        // 追加
    "\x82\xB5\x82\xDC\x82\xB5\x82\xBD";       // しました
// 0x52F99C: "まばたき" + NULs - the blink-morph name compared by 9 bytes.
static const char kNameMabataki[] =
    "\x82\xDC\x82\xCE\x82\xBD\x82\xAB\x00\x00\x00\x00";
// 0x530A88: "別コピー先へペースト" (case 250 caption)
static const char kCaptionPasteJp[] =
    "\x95\xCA\xCC\xDA\xB0\xD1\x82\xD6\xCD\xDF\xB0\xBD\xC4";
// 0x5309A0: accessary paste confirmation (case 250)
static const char kMsgPasteAccJp[] =
    "\x8C\xBB\x8D\xDD\x83\x52\x83\x73\x81\x5B\x97\xCC\x88\xE6\x82\xC9"
    "\x8A\x69\x94\x5B\x82\xB3\x82\xEA\x82\xC4\x82\xA2\x82\xE9"
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x82\xCC\x83\x74\x83\x8C"
    "\x81\x5B\x83\x80\x83\x66\x81\x5B\x83\x5E\x82\xF0\n"
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x96\xBC\x82\xF0\x96\xB3"
    "\x8E\x8B\x82\xB5\x82\xC4\x91\x80\x8D\xEC\x91\xCE\x8F\xDB"
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x82\xCC\x83\x74\x83\x8C"
    "\x81\x5B\x83\x80\x82\xF0\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n\n"
    "\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48";
// 0x5308C8: bone paste confirmation (case 250)
static const char kMsgPasteBoneJp[] =
    "\x8C\xBB\x8D\xDD\x83\x52\x83\x73\x81\x5B\x97\xCC\x88\xE6\x82\xC9"
    "\x8A\x69\x94\x5B\x82\xB3\x82\xEA\x82\xC4\x82\xA2\x82\xE9"
    "\x83\x74\x83\x8C\x81\x5B\x83\x80\x83\x66\x81\x5B\x83\x5E\x82\xF0"
    "\x83\x7B\x81\x5B\x83\x93\x96\xBC\x82\xF0\x96\xB3\x8E\x8B\x82\xB5"
    "\x82\xC4\n\x91\x80\x8D\xEC\x91\xCE\x8F\xDB\x83\x7B\x81\x5B\x83\x93"
    "\x28\x89\xE6\x96\xCA\x8D\xB6\x8F\xE3\x82\xC9\x95\x5C\x8E\xA6\x29"
    "\x82\xF0\x91\x49\x91\xF0\x82\xB5\x82\xC4\n\x8D\xED\x8F\x9C\x82\xB5"
    "\x82\xDC\x82\xB7\n\n\x82\xE6\x82\xEB\x82\xB5\x82\xA2\x82\xC5\x82\xB7"
    "\x82\xA9\x81\x48";
// 0x530878 / 0x530834: "操作対象アクセサリ/ボーン(画面左上に表示)を選択して下さい"
static const char kMsgSelectAccJp[] =
    "\x91\x80\x8D\xEC\x91\xCE\x8F\xDB\x83\x41\x83\x4E\x83\x5A\x83\x54"
    "\x83\x8A\x28\x89\xE6\x96\xCA\x8D\xB6\x8F\xE3\x82\xC9\x95\x5C\x8E\xA6"
    "\x29\x82\xF0\x91\x49\x91\xF0\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2";
static const char kMsgSelectBoneJp[] =
    "\x91\x80\x8D\xEC\x91\xCE\x8F\xDB\x83\x7B\x81\x5B\x83\x93\x28\x89\xE6"
    "\x96\xCA\x8D\xB6\x8F\xE3\x82\xC9\x95\x5C\x8E\xA6\x29\x82\xF0\x91\x49"
    "\x91\xF0\x82\xB5\x82\xC4\x89\xBA\x82\xB3\x82\xA2";

// 0x529688: swprintf_s format L"\0\0%s%s" - leading NULs make the original
// call (which passes NO varargs) write an empty string; the %s slots are
// never consumed.  Kept byte-identical; the two dummy args below are never
// read (only silence the compiler's format-string warning).
static const wchar_t kFmt529688[] = L"\x0\x0%s%s";

// 0x52B834: "このPCで処理できる大きさを超えています" (canvas-size dialog
// "too big for your PC!" JP text, 0x40ECE0; x64 0x7FF7CB54F9E8 is
// byte-identical)
static const char kMsgCanvasTooBigJp[] =
    "\x82\xB1\x82\xCC\x50\x43\x82\xC5"   // このPCで
    "\x8F\x88\x97\x9D\x82\xC5\x82\xAB"   // 処理でき
    "\x82\xE9\x91\xE5\x82\xAB\x82\xB3"   // る大きさ
    "\x82\xF0\x92\xB4\x82\xA6\x82\xC4"   // を超えて
    "\x82\xA2\x82\xDC\x82\xB7";          // います
// 0x52B884: "終了フレームが開始フレームより小さいです" (AVI end<start JP
// text, 0x40F2F0).  The bytes mix SJIS kanji with half-width katakana
// (ﾌﾚｰﾑ = CC DA B0 D1) exactly as stored in the binary - copied verbatim.
static const char kMsgEndLessJp[] =
    "\x98\x5E\x89\xE6"        // 終了
    "\x8F\x49\x97\xB9"        // ﾌﾚｰﾑ (JIS X 0212 form of フレーム)
    "\xCC\xDA\xB0\xD1"        // ﾌﾚｰﾑ (half-width)
    "\x82\xAA"                // が
    "\x98\x5E\x89\xE6"        // 終了
    "\x8A\x4A\x8E\x6E"        // 開始
    "\xCC\xDA\xB0\xD1"        // ﾌﾚｰﾑ (half-width)
    "\x82\xE6\x82\xE8\x82\xE0"  // よりも
    "\x8F\xAC\x82\xB3\x82\xA2\x82\xC5\x82\xB7";  // 小さいです
// 0x52B784: "カメラ" / 0x52D390: "照明" / 0x52D398: "セルフ影" /
// 0x52D3A4: "重力" - accessory-type combo entries of the modal dialog
// (0x44CA40), sent as wide strings (SendMessageW).
static const wchar_t kAccTypeCameraJp[] = L"\x30AB\x30E1\x30E9";       // カメラ
static const wchar_t kAccTypeLightJp[] = L"\x7167\x660E";              // 照明
static const wchar_t kAccTypeSelfShadowJp[] = L"\x30BB\x30EB\x30D5\x5F71";  // セルフ影
static const wchar_t kAccTypeGravityJp[] = L"\x91CD\x529B";            // 重力

// 0x529679: the original's "Locale" label - a zero-initialised string blob,
// so the canvas "too big" MessageBox caption is EMPTY (the original pushes
// this address directly as lpCaption).
static const char kEmptyCaption529679[] = "";

// ---------------------------------------------------------------------------
// External targets ported in other translation units (declared here with
// their original VAs; bodies in the files noted on each line).
// ---------------------------------------------------------------------------
void PanelPaint(MMDApp* app);                       // VA 0x00414610 (ui_panel_paint.cpp)
void SelectionReeval(MMDApp* app);                  // VA 0x00430510 (ui_selection_reeval.cpp)

// ---------------------------------------------------------------------------
// Dependencies ported in other translation units - call sites preserved via
// these file-local declarations.  The dialog procs are implemented below
// ("Dialog proc implementations").
// ---------------------------------------------------------------------------
void RefreshMainWindowViewport(MMDApp* app);  // VA 0x0042C810 (ui_viewport_refresh.cpp) viewport refresh
void AviBgOverlayRefresh(MMDApp* app);             // VA 0x004168D0 (bg_overlay.cpp)
void PicBgOverlayRefresh(MMDApp* app);             // VA 0x00417130 (bg_overlay.cpp)
bool PostDeviceReset(MMDApp* app);             // VA 0x00440DB0 (device_reset.cpp)
void LayoutViewportPanels(MMDApp* app);             // VA 0x0040CAC0, was Sub40CAC0
                                                   // (ui_viewport_layout.cpp)
void SnapshotSelectedKeysForUndo(unsigned char* model, int frame);  // VA 0x004A1510, was Sub4A1510 (model_keyframe_edit.cpp)
int SeekModelFrame(unsigned char* model, int frame, int physicsMode);  // VA 0x004B4260 (model_frame_seek.cpp) frame seek
void DeleteMarkedKeyframes(MMDApp* app);                       // VA 0x004316B0 (command_control_400.cpp) frame
                                                   // cleanup (delete unused)
void LoadVsqFile(MMDApp* app, const wchar_t* path);  // VA 0x00435FE0 VSQ load
void CopyDirPathW(wchar_t* dest, const wchar_t* src); // VA 0x0042AE20 (media_load.cpp) path copy
// 0x42AE40 path copy - real port in src/media/media_load.cpp as CopyPathW
void CopyPathW(wchar_t* dest, const wchar_t* src);
void RegisterMorphKeyCurrent(unsigned char* model, int morph,
               int frame);                         // VA 0x0049EEE0 frame
                                                   // register (blink keys)
void RefreshLightPanel(MMDApp* app);                       // VA 0x00411070 (ui_frame_refresh.cpp) undo chain
void RefreshSelfShadowPanel(MMDApp* app);                       // VA 0x00411B90 (ui_frame_refresh.cpp) undo chain
void ApplyGravityTrack(MMDApp* app);                       // VA 0x00412330 (track_apply.cpp) undo chain
void ApplyAccessoryTrack(MMDApp* app, int slot);             // VA 0x00413120 (accessory_paste.cpp) accessory
                                                   // reload (undo chain)
void SyncAccessoryEditPanel(MMDApp* app);                       // VA 0x004134E0 (ui_frame_refresh.cpp) undo chain
void InitPlaybackGlobalTracks(MMDApp* app, double frame);       // playback_state.cpp
// 0x4337A0 picture load - real port in src/media/media_load.cpp
void LoadBackgroundPicture(MMDApp* app);
                                                   // load (0xE8)
int PasteAccessoryKeyRecord(MMDApp* app, void* rec, int useSelectedSlot);  // VA 0x00414110, was Sub414110
                                                   // accessary paste step (returns
                                                   // int: 0 stops the replay loop)
void ResetBoneKeyCursor(unsigned char* model);              // VA 0x004A4940 frame
                                                   // paste helper (0xFA)
bool RegisterBoneKey(unsigned char* model, unsigned char* rec, int frameOffset,
                   unsigned char useSelected);  // VA 0x0049D880
                                                   // paste step (0xFA)
void IdentityCtor(void* obj);                         // VA 0x004C46F0 ctor
void* ConstructArrayElements(void* block, std::uint32_t elementSize,
                             std::uint32_t count,
                             void* ctor);          // VA 0x00401150, was Sub401150

// 32-bit multiply with the original's overflow idiom (mul/seto/neg/or):
// returns 0xFFFFFFFF when the product overflows (case 250 allocations).
std::uint32_t MulOrMax(std::uint32_t a, std::uint32_t b) {
    const std::uint64_t r = static_cast<std::uint64_t>(a) * b;
    return r > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<std::uint32_t>(r);
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
// Active model = slot array at this+0x780 indexed by byte this+0x910
// (sub_47E8A0 pattern; the original re-derives it on every use).
static unsigned char* ActiveModel(MMDApp* app) {
    return app->SelectedModel();
}

HWND MainHwnd(MMDApp* app) {
    return static_cast<HWND>(app->Hwnd());  // app+0xA06B8
}

// Shared tail of the morph-frame purge cases 226/228/231 (and the 225
// variant): undo record, panel repaint, selection re-eval, dirty flag.
void FramePurgeTail(MMDApp* app) {
    unsigned char* model = ActiveModel(app);
    SeekModelFrame(model, app->state.currentFrame,
              app->PlaybackPhysicsMode());
    PanelPaint(app);      // 0x414610
    SelectionReeval(app); // 0x430510
    app->SceneModified() = 1;
}

// Category commands use MorphPanel, not the PMX deformation type (vertex,
// bone, group...). Keep the frame-zero track head and release every successor.
void PurgeMorphFrames(MMDApp* app, std::uint8_t panel) {
    unsigned char* model = ActiveModel(app);
    if (!model) return;
    auto* record = mdl::Mdl(model);
    auto* keys = mdl::MorphKeys(model);
    for (std::uint32_t m = 0; m < record->morphCount; ++m) {
        if (static_cast<std::uint8_t>(record->morphs[m].panel) != panel) continue;
        auto next = keys[m].next;
        keys[m] = {};
        const auto morphCapacity1 = mdl::MorphKeyCapacity(keys);
        for (std::size_t visited = 0; next >= record->morphCount &&
             next < morphCapacity1 && visited < morphCapacity1; ++visited) {
            const auto following = keys[next].next;
            keys[next] = {};
            next = following;
        }
        record->morphs[m].value = 0.0f;
    }
}

// ---------------------------------------------------------------------------
// Dialog proc implementations - original VAs recorded.  All procs reach the
// app state through the g_Block global (the original's `Block` at 0x54593C,
// ebp of sub_47E8A0); every message returns 0 unless noted, exactly like
// the original (no DefDlgProc anywhere).  The "owned-mode topmost" dance is
// the original's SetWindowPos(hDlg, HWND_TOPMOST, 0,0,0,0, 3) gated on the
// app+0xA0D38 owner-handle byte.
// ---------------------------------------------------------------------------

// Forward declarations of the in-file dependency stubs defined below (the
// dialog procs reference them before their definitions).
int FillCodecCombo(DShowRecorder* recorder, HWND hCombo, char english);  // VA 0x00408F20, was Sub408F20
void RebindCodecOnComboChange(DShowRecorder* recorder, int sel, HWND hButton, char english);  // VA 0x00409730, was Sub409730
void ShowCodecConfigDialog(DShowRecorder* recorder, HWND hDlg);  // VA 0x004092A0, was Sub4092A0
void ApplyCameraFrameMultiplyDialog(MMDApp* app, HWND hDlg);  // VA 0x0043DAD0, was Sub43DAD0
void BuildAccessoryOrderArray(MMDApp* app, int count);        // VA 0x00439C90, was Sub439C90
void ApplyAccessorySettingsDialog(MMDApp* app, int count, HWND hDlg);  // VA 0x00439D00, was Sub439D00
LRESULT __stdcall GroundShadowColorEditSubclassProc(HWND, UINT, WPARAM, LPARAM);  // VA 0x0040F730, was Sub40F730

// VA 0x0040ECE0 - screen-size dialog proc (template caption "screen size" /
// 出力画面サイズ変更; case 212, tpl 0x28D/0x25F).
// WM_INITDIALOG: topmost, edits 0x26D/0x26E pre-filled with "%3d" of
// app+0xA08D4/0xA08D8 (render w/h), focus + select-all on 0x26D.  OK: atol
// both edits; when either exceeds the D3D wrapper caps (maxTextureWidth/
// maxTextureHeight, +0x1D568/+0x1D56C) a "too big for your PC!" MessageBox (EN/JP) with an
// EMPTY caption (the original pushes the zero-initialised blob at
// 0x529679) is shown; otherwise the values land in app+0xA08D4/0xA08D8 and
// EndDialog(1).  Cancel: EndDialog(2).
INT_PTR __stdcall ScreenSizeDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                    LPARAM lParam) {  // was Sub40ECE0, VA 0x0040ECE0
    MMDApp* app = g_Block;
    (void)lParam;
    char text[0x100];
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        sprintf_s(text, 0x100, "%3d",
                  app->RenderWidth());
        PrefillEdit(hDlg, panel::kScreenWidthEdit, text);
        sprintf_s(text, 0x100, "%3d",
                  app->RenderHeight());
        PrefillEdit(hDlg, panel::kScreenHeightEdit, text);
        SelectAllEdit(hDlg, panel::kScreenWidthEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == 1) {  // IDOK
            const int w = ReadIntFromEdit(hDlg, panel::kScreenWidthEdit);
            const int h = ReadIntFromEdit(hDlg, panel::kScreenHeightEdit);
            const D3DRenderer* sub = app->Renderer();
            if (w > sub->maxTextureWidth ||  // 0x1D568
                h > sub->maxTextureHeight) {  // 0x1D56C
                LegacyUiMessageBoxA(hDlg,
                            app->EnglishUI() != 0 ? "too big for your PC!"
                                                  : kMsgCanvasTooBigJp,
                            kEmptyCaption529679, 0);
            } else {
                app->RenderWidth() = w;
                app->RenderHeight() = h;
                EndDialog(hDlg, 1);
            }
        } else if (LOWORD(wParam) == 2) {  // IDCANCEL
            EndDialog(hDlg, 2);
        }
    }
    return 0;
}

// VA 0x0040EEF0 - model-offset dialog proc (case 219, tpl 0x28B/0x258).
// WM_INITDIALOG: topmost, edits 0x259/0x25A/0x25B pre-filled "0.0", focus +
// select-all on 0x259.  OK: atof each edit into the model-offset floats
// app+0xA08E4/0xA08E8/0xA08EC and EndDialog(1).  Cancel: EndDialog(2).
INT_PTR __stdcall ModelOffsetDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                     LPARAM lParam) {  // was Sub40EEF0, VA 0x0040EEF0
    MMDApp* app = g_Block;
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        PrefillEdit(hDlg, panel::kBiasXEdit, "0.0");
        PrefillEdit(hDlg, panel::kBiasYEdit, "0.0");
        PrefillEdit(hDlg, panel::kBiasZEdit, "0.0");
        SelectAllEdit(hDlg, panel::kBiasXEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == 1) {  // IDOK
            app->state.modelOffsetX = ReadFloatFromEdit(hDlg, panel::kBiasXEdit);
            app->state.modelOffsetY = ReadFloatFromEdit(hDlg, panel::kBiasYEdit);
            app->state.modelOffsetZ = ReadFloatFromEdit(hDlg, panel::kBiasZEdit);
            EndDialog(hDlg, 1);
        } else if (LOWORD(wParam) == 2) {  // IDCANCEL
            EndDialog(hDlg, 2);
        }
    }
    return 0;
}

// VA 0x0040F0B0 - frame-shift dialog proc (template caption "frame number
// to shift" / シフトするﾌﾚｰﾑ数; case 225, tpl 0x28F/
// 0x267).  WM_INITDIALOG: topmost, edit 0x268 pre-filled "0", focus +
// select-all.  OK: app+0xA08F4 = atol(edit 0x268) and EndDialog(1).
// Cancel: EndDialog(2).
#if !MMD_ORIGINAL_PROFILE
struct MorphToolSession {
    MMDApp* app;
    plugins::NativeMorphToolsPlan* plan;
    int shift=0,start=0,end=0;
};
static bool ReadMorphToolInteger(HWND dialog,int id,int& value) {
    char text[64]{};const auto length=GetDlgItemTextA(dialog,id,text,int(sizeof text));
    if(length<=0||length>=int(sizeof text)-1)return false;
    errno=0;char* end=nullptr;const auto number=std::strtoll(text,&end,10);
    if(errno==ERANGE||end==text||*end||number<(std::numeric_limits<int>::min)()||number>(std::numeric_limits<int>::max)())return false;
    value=int(number);return true;
}
#endif
INT_PTR __stdcall FrameShiftDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                    LPARAM lParam) {  // was Sub40F0B0, VA 0x0040F0B0
    MMDApp* app = g_Block;
#if !MMD_ORIGINAL_PROFILE
    auto* session=msg==WM_INITDIALOG?reinterpret_cast<MorphToolSession*>(lParam):reinterpret_cast<MorphToolSession*>(GetWindowLongPtrW(hDlg,DWLP_USER));
    if(msg==WM_INITDIALOG&&session)SetWindowLongPtrW(hDlg,DWLP_USER,lParam);
    if(session)app=session->app;
#endif
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        PrefillEdit(hDlg, panel::kShiftFramesEdit, "0");
        SelectAllEdit(hDlg, panel::kShiftFramesEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == 1) {  // IDOK
#if !MMD_ORIGINAL_PROFILE
            if(session){int shift=0;const auto status=ReadMorphToolInteger(hDlg,panel::kShiftFramesEdit,shift)?session->plan->ReadShift(shift):MMS_E_ARGUMENT;
                if(status!=MMS_OK){runtime_log::Write("PLUGIN_ABI mouth shift input refused: %d",status);MessageBeep(MB_ICONWARNING);return TRUE;}
                session->shift=shift;EndDialog(hDlg,1);return TRUE;}
#endif
            app->MorphFrameShift() = ReadIntFromEdit(hDlg, panel::kShiftFramesEdit);
            EndDialog(hDlg, 1);
        } else if (LOWORD(wParam) == 2) {  // IDCANCEL
            EndDialog(hDlg, 2);
        }
    }
    return 0;
}

// VA 0x0040F1E0 - blink-register dialog proc (case 227, tpl 0x290/0x269).
// WM_INITDIALOG: topmost only.  OK: app+0xA08F8/0xA08FC = atol(edits
// 0x26A/0x26B) and EndDialog(1).  Cancel: EndDialog(2).
INT_PTR __stdcall BlinkRegisterDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                       LPARAM lParam) {  // was Sub40F1E0, VA 0x0040F1E0
    MMDApp* app = g_Block;
#if !MMD_ORIGINAL_PROFILE
    auto* session=msg==WM_INITDIALOG?reinterpret_cast<MorphToolSession*>(lParam):reinterpret_cast<MorphToolSession*>(GetWindowLongPtrW(hDlg,DWLP_USER));
    if(msg==WM_INITDIALOG&&session)SetWindowLongPtrW(hDlg,DWLP_USER,lParam);
    if(session)app=session->app;
#endif
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == 1) {  // IDOK
#if !MMD_ORIGINAL_PROFILE
            if(session){int start=0,end=0;const auto status=ReadMorphToolInteger(hDlg,panel::kBlinkStartEdit,start)&&ReadMorphToolInteger(hDlg,panel::kBlinkEndEdit,end)?
                    session->plan->ReadBlink(start,end):MMS_E_ARGUMENT;
                if(status!=MMS_OK){runtime_log::Write("PLUGIN_ABI random blink input refused: %d",status);MessageBeep(MB_ICONWARNING);return TRUE;}
                session->start=start;session->end=end;EndDialog(hDlg,1);return TRUE;}
#endif
            app->BlinkStartFrame() = ReadIntFromEdit(hDlg, panel::kBlinkStartEdit);
            app->BlinkEndFrame() = ReadIntFromEdit(hDlg, panel::kBlinkEndEdit);
            EndDialog(hDlg, 1);
        } else if (LOWORD(wParam) == 2) {  // IDCANCEL
            EndDialog(hDlg, 2);
        }
    }
    return 0;
}

#if !MMD_ORIGINAL_PROFILE
static bool TryBoundMorphTool(MMDApp* app,plugins::NativeMorphTool tool) noexcept {
    auto* bound=plugins::BoundNativePoseHistory(app);
    auto* history=bound?bound:plugins::NativeHistory(app);
    if(!history)return false;
    static thread_local bool dialogActive=false;if(dialogActive||app->state.optflag[0])return true;
    const auto result=plugins::Boundary([&]()->MmsResult{
        plugins::NativeMorphToolsPlan plan;const auto begin=plan.Begin(*app,tool);
        if(begin==MMS_E_NOT_FOUND&&tool==plugins::NativeMorphTool::RandomBlink){
            LegacyUiMessageBoxA(MainHwnd(app),app->EnglishUI()?"You cannot register blinking because this model has not facial motion of 'blink'.":kMsgNoBlinkMorphJp,
                app->EnglishUI()?"randomly register blinking":kCaptionRegBlinkJp,MB_TOPMOST);return MMS_OK;}
        if(begin!=MMS_OK)return begin;const auto binding=bound?plugins::BoundNativePoseGeneration(app):0;
        const unsigned slot=app->SelectedModelSlot();
        struct Scope{bool& active;Scope(bool& value):active(value){active=true;}~Scope(){active=false;}} scope(dialogActive);
        const bool blink=tool==plugins::NativeMorphTool::RandomBlink;MorphToolSession session{app,&plan};app->state.enterKeyState=1;
        const auto response=UiDialogBoxParamA(static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(blink?(app->EnglishUI()?0x290:0x269):(app->EnglishUI()?0x28F:0x267)),MainHwnd(app),
            blink?BlinkRegisterDlgProc:FrameShiftDlgProc,reinterpret_cast<LPARAM>(&session));
        if(response==-1)return MMS_E_FAILED;if(response!=IDOK)return MMS_OK;
        const bool sameHistory=bound?(plugins::BoundNativePoseHistory(app)==history&&plugins::BoundNativePoseGeneration(app)==binding)
                                    :(!plugins::BoundNativePoseHistory(app)&&plugins::NativeHistory(app)==history);
        if(!sameHistory)return MMS_E_STALE;
        std::shared_ptr<plugins::HistoryChange> change;if(auto status=plan.Take(change))return status;
        if(change){
            if(!bound){if(auto status=plugins::GuardOrdinaryTimelineChange(*app,*history,int(slot),change))return status;}
            std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
            if(auto status=history->PrepareNative(blink?plugins::kRandomBlinkHistoryLabel:plugins::kShiftLipHistoryLabel,std::move(change),transaction,plugins::SharedHistory::NativeIntent::ExplicitCommit))return status;
            if(auto status=history->CommitNative(std::move(transaction)))return status;
            if(!bound)plugins::DiscardOrdinaryTimelineRedo(*app,int(slot));
            // The native edit is already committed. Optional Win32/curve UI
            // work cannot turn that publication into a reported refusal.
            plugins::Boundary([&]()->MmsResult{bake::ScopedUiInputGate gate;plugins::PublishBoundPoseEdit(*app,*history,false);
                curve_editor::NotifyOwnedChanged(app->MainWindow());return MMS_OK;});}
        if(blink){app->BlinkStartFrame()=session.start;app->BlinkEndFrame()=session.end;
            plugins::Boundary([&]()->MmsResult{char text[0x100]{};if(app->EnglishUI())sprintf_s(text,"%u blinking is registerd",plan.BlinkCount());else sprintf_s(text,kFmtBlinksAddedJp,int(plan.BlinkCount()));
                LegacyUiMessageBoxA(MainHwnd(app),text,app->EnglishUI()?"register blinking":kCaptionBlinkCntJp,MB_TOPMOST);return MMS_OK;});
        }else app->MorphFrameShift()=session.shift;
        return MMS_OK;
    });
    if(result!=MMS_OK)runtime_log::Write("PLUGIN_ABI native morph tool refused: %d",result);return true;
}
#endif

// VA 0x0040F2F0 - AVI-output options dialog proc (case 223, tpl 0x28E/
// 0x260).  WM_INITDIALOG: topmost; edits 0x261/0x262 copy the main-window
// frame edits (0x199/0x19A), 0x263 gets "30", 0x264/0x265 show the render
// size "%5d" and are disabled; checkbox 0x266 is checked when app+0xA06CC
// (else disabled); 0x326/0x327 disabled when the D3D wrapper stereo byte
// (stereoEnabled, +0x1D566) is clear; FillCodecCombo (method of the 0xA06C0 codec obj) fills
// the codec combo 0x274 and the selection is saved to app+0xA0CD8; the
// "test" button 0x2D4 starts disabled.  OK: start/end/fps edits ->
// app+0xA0B00/0xA0B04/0xA0B08, checkboxes -> app+0xA0B0C (0x266),
// app+0xA0D61 (0x326) and app+0xA0D64 (0x327, 1..2); EndDialog(1) only
// when end >= start, else a "WARNING" MessageBox (EN/JP).  Cancel:
// EndDialog(2).  CBN_SELCHANGE on 0x274 -> RebindCodecOnComboChange (codec
// bind) + app+0xA0CD8 update; button 0x2D4 -> ShowCodecConfigDialog (the
// codec's own config dialog + state capture).
namespace {
struct VideoRecordingParameters {
    int start, end, width, height, stereoWidthMultiplier;
    float fps;
    bool includeWave, closeAfterExport, stereo;
    bool physicsStartEnabled;
    int physicsStart;

    void Apply(MMDApp& app) const {
        app.AviRecordStartFrame() = start;
        app.AviRecordEndFrame() = end;
        app.AviIncludeWave() = includeWave;
        app.AviCloseAfterExport() = closeAfterExport;
        app.AviStereoOutput() = stereo;
        app.AviStereoWidthMultiplier() = stereoWidthMultiplier;
        app.AviOutputWidth() = width;
        app.AviOutputHeight() = height;
        app.AviRecordFps() = fps;
        app.LastVideoExportFps() = fps;
        app.ExportPhysicsStartEnabled() = physicsStartEnabled;
        app.ExportPhysicsStartFrame() = physicsStart;
    }
};

struct VideoExportOptions {
    HWND owner;
    std::uint64_t scene;
    wchar_t path[kPathFieldCapacity]{};
    std::optional<VideoRecordingParameters> parameters;
#if !MMD_ORIGINAL_PROFILE
    recording_output_path::Selection approved;
#endif

    bool Current(MMDApp* app) const {
        return app && IsWindow(owner) && app->MainWindow() == owner &&
            app->SceneGeneration() == scene && !app->sceneRecoveryPending &&
            !app->SceneMutationInProgress() && !app->PlaybackActive() && !app->RecordingWindow();
    }
};

bool ChooseVideoDestination(MMDApp* app, HWND owner, wchar_t (&path)[kPathFieldCapacity]) {
    OPENFILENAMEW picker{};
    picker.lStructSize = sizeof(picker);
    picker.hwndOwner = owner;
    picker.lpstrFile = path;
    picker.nMaxFile = kPathFieldCapacity;
    picker.lpstrInitialDir = (GetMenuState(GetMenu(MainHwnd(app)), 0x12D, 0) & MF_CHECKED)
        ? app->DirUser() : L"UserFile";
    picker.nFilterIndex = 1;
    picker.lpstrTitle = app->EnglishUI() ? L"output video file" : L"動画出力";
#if MMD_ORIGINAL_PROFILE
    picker.lpstrFilter = L"AVI files (*.avi)\0*.avi\0";
    picker.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;
    picker.lpstrDefExt = L"avi";
#else
    // The encoder decides the final extension in the settings dialog.
    picker.lpstrFilter = L"Video files (*.mp4;*.avi;*.mov)\0*.mp4;*.avi;*.mov\0MP4 video (*.mp4)\0*.mp4\0AVI video (*.avi)\0*.avi\0PNG transparent MOV (*.mov)\0*.mov\0";
    picker.Flags = OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    picker.lpstrDefExt = L"mp4";
#endif
    return GetUiSaveFileNameW(&picker) != FALSE;
}

void AddVideoDestinationButton(HWND dialog, MMDApp* app) {
    RECT bounds{152, 30, 252, 46};
    if (!MapDialogRect(dialog, &bounds)) return;
    const HWND button = CreateWindowExW(0, L"BUTTON", image_sequence::Text(app,
        L"更改输出文件…", L"Change output file…", L"出力ファイルを変更…"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, dialog,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kVideoChangeDestinationButton)),
        static_cast<HINSTANCE>(app->HInstance()), nullptr);
    if (!button) return;
    SendMessageW(button, WM_SETFONT, SendMessageW(dialog, WM_GETFONT, 0, 0), FALSE);
    SetWindowPos(button, GetDlgItem(dialog, panel::kAviEndFrameEdit), 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

#if !MMD_ORIGINAL_PROFILE
bool ConfirmVideoSelection(MMDApp* app, HWND dialog, const wchar_t* destination,
                           recording_output_path::Selection& selected) {
    DWORD error = recording_output_path::ReadSelection(destination, selected);
    if (error == ERROR_SUCCESS && selected.path.size() >= kPathFieldCapacity)
        error = ERROR_FILENAME_EXCED_RANGE;
    if (error != ERROR_SUCCESS) {
        const auto message = recording_output_path::FailureMessage(destination, error, app->EnglishUI());
        MessageBoxW(dialog, message.c_str(), recording_output_path::FailureCaption(app->EnglishUI()),
                    MB_OK | MB_ICONERROR);
        return false;
    }
    if (!selected.existing) return true;

    std::wstring message = image_sequence::Text(app,
        L"以下视频文件已存在，是否覆盖？", L"This video file already exists. Replace it?",
        L"次の動画ファイルはすでに存在します。上書きしますか？");
    message += L"\n\n";
    message += selected.path;
    return MessageBoxW(dialog, message.c_str(), image_sequence::Text(app,
        L"确认覆盖", L"Confirm replacement", L"上書きの確認"),
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}
#endif
}

INT_PTR __stdcall AviOutDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                LPARAM lParam) {  // was Sub40F2F0, VA 0x0040F2F0
    MMDApp* app = g_Block;
    if (msg == WM_INITDIALOG) SetWindowLongPtrW(hDlg, DWLP_USER, lParam);
    auto* options = reinterpret_cast<VideoExportOptions*>(GetWindowLongPtrW(hDlg, DWLP_USER));
    if (options && (msg == WM_COMMAND || msg == WM_INITDIALOG) && !options->Current(app)) {
        EndDialog(hDlg, IDCANCEL);
        return TRUE;
    }
    if (const auto handled = export_save_prompt::HandleMessage(hDlg, app, msg, wParam, lParam)) return handled;
    if (export_physics_start::Handle(hDlg, msg, wParam)) return TRUE;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        LocalizeChineseDialog(app, hDlg);
#if MMD_ORIGINAL_PROFILE
        SetWindowTextW(hDlg, app->EnglishUI() == 1 ? L"AVI Output Settings"
            : app->EnglishUI() == 2 ? L"AVI 输出设置" : L"AVI出力設定");
#else
        SetWindowTextW(hDlg, app->EnglishUI() == 1
            ? L"Video Export Settings"
            : app->EnglishUI() == 2 ? L"视频导出设置" : L"動画出力設定");
#endif
        char startText[256]{}, endText[256]{};
        GetDlgItemTextA(app->MainWindow(), panel::kPlayStartFrameEdit, startText, sizeof startText);
        GetDlgItemTextA(app->MainWindow(), panel::kPlayStopFrameEdit, endText, sizeof endText);
        std::int32_t start = 0, end = 0;
        frame_limits::ParsePlaybackBound(startText, start);
        frame_limits::ParsePlaybackBound(endText, end);
        std::int32_t defaultStart = (std::max)(0, start);
        std::uint32_t defaultEnd;
        std::int32_t resolvedEnd = 0;
        if (end != 0 && frame_limits::ResolveRange(
                start, end, app->LastRegisteredFrame(), defaultStart, resolvedEnd, true)) {
            defaultEnd = static_cast<std::uint32_t>(resolvedEnd);
        } else {
            defaultEnd = (std::max)(static_cast<std::uint32_t>(defaultStart),
                                    image_sequence::DefaultEndFrame(app));
        }
        char fpsText[32]{};
        std::to_chars(fpsText, fpsText + sizeof fpsText - 1, app->LastVideoExportFps());
        // Set complete values: selection replacement can append frame defaults
        // or insert dimensions into text already set by the aspect-ratio handler.
        SetDlgItemInt(hDlg, panel::kAviStartFrameEdit, defaultStart, FALSE);
        SetDlgItemInt(hDlg, panel::kAviEndFrameEdit, defaultEnd, FALSE);
        SetDlgItemTextA(hDlg, panel::kAviFpsEdit, fpsText);
        SetDlgItemInt(hDlg, panel::kAviWidthEdit, app->RenderWidth(), TRUE);
        SetDlgItemInt(hDlg, panel::kAviHeightEdit, app->RenderHeight(), TRUE);
        const wchar_t* closeText = app->EnglishUI() == 1
            ? L"Close MMS after successful export"
            : app->EnglishUI() == 2 ? L"导出成功后关闭 MMS"
                                    : L"出力成功後にMMSを終了";
        SetWindowTextW(GetDlgItem(hDlg, panel::kAviCloseAfterExportCheckbox),
                       closeText);
        CheckDlgButton(hDlg, panel::kAviCloseAfterExportCheckbox, BST_UNCHECKED);
        export_physics_start::Initialize(hDlg, app);
        export_save_prompt::Initialize(hDlg, app);
        const WaveAudioContext* audio = app->Audio();
        const bool audioAvailable = audio != nullptr && audio->dataSize > 0 &&
                                    audio->path[0] != L'\0';
        EnableWindow(GetDlgItem(hDlg, panel::kAviWaveCheckbox), audioAvailable);
        CheckDlgButton(hDlg, panel::kAviWaveCheckbox,
                       audioAvailable ? BST_CHECKED : BST_UNCHECKED);
        const D3DRenderer* sub = app->Renderer();
        if (sub->stereoEnabled == 0) {  // 0x1D566
            EnableWindow(GetDlgItem(hDlg, panel::kAvi3dVisionCheckbox), FALSE);
            EnableWindow(GetDlgItem(hDlg, panel::kAviLeftHalfCheckbox), FALSE);
        }
        app->AviCodecSelection() = FillCodecCombo(
            app->Recorder(), GetDlgItem(hDlg, panel::kAviCodecCombo),
            app->EnglishUI());
        if (options) AddVideoDestinationButton(hDlg, app);
#if MMD_ORIGINAL_PROFILE
        EnableWindow(GetDlgItem(hDlg, panel::kAviSettingsButton), FALSE);
#else
        EnableWindow(GetDlgItem(hDlg, panel::kAviSettingsButton), TRUE);
        if (const wchar_t* extension = wcsrchr(options ? options->path : app->AviOutputPath(), L'.');
            extension && _wcsicmp(extension, L".mov") == 0) {
            const HWND combo = GetDlgItem(hDlg, panel::kAviCodecCombo);
            const int rows = static_cast<int>(SendMessageW(combo, CB_GETCOUNT, 0, 0));
            for (int row = 0; row < rows; ++row) {
                if (SendMessageW(combo, CB_GETITEMDATA, row, 0) != kNativePngMovCodec) continue;
                SendMessageW(combo, CB_SETCURSEL, row, 0);
                app->AviCodecSelection() = row;
                app->Recorder()->selectedCodec = kNativePngMovCodec;
                EnableWindow(GetDlgItem(hDlg, panel::kAviWaveCheckbox), FALSE);
                CheckDlgButton(hDlg, panel::kAviWaveCheckbox, BST_UNCHECKED);
                break;
            }
        }
#endif
    } else if (msg == WM_COMMAND) {
        if (options && LOWORD(wParam) == panel::kVideoChangeDestinationButton && HIWORD(wParam) == BN_CLICKED) {
            recording_state::Guard choosing(hDlg, recording_state::Operation::VideoOptions);
            if (!choosing) return TRUE;
            wchar_t candidate[kPathFieldCapacity]{};
            wcscpy_s(candidate, options->path);
            const bool picked = ChooseVideoDestination(app, hDlg, candidate);
            if (!IsWindow(hDlg)) return TRUE;
            if (!options->Current(app)) {
                EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }
            if (picked) wcscpy_s(options->path, candidate);
            return TRUE;
        }
        if (LOWORD(wParam) == 1) {  // IDOK
            recording_state::Guard confirming(hDlg, recording_state::Operation::VideoOptions);
            if (!confirming) return TRUE;
            const LRESULT codecKind = SendMessageW(
                GetDlgItem(hDlg, panel::kAviCodecCombo), CB_GETITEMDATA,
                SendMessageW(GetDlgItem(hDlg, panel::kAviCodecCombo),
                             CB_GETCURSEL, 0, 0), 0);
            wchar_t* outputPath = options ? options->path : app->AviOutputPath();
            wchar_t* slash = wcsrchr(outputPath, L'\\');
            wchar_t* forwardSlash = wcsrchr(outputPath, L'/');
            if (forwardSlash != nullptr && (slash == nullptr || forwardSlash > slash))
                slash = forwardSlash;
            wchar_t* ext = wcsrchr(outputPath, L'.');
            if (ext == nullptr || (slash != nullptr && ext < slash))
                ext = outputPath + wcslen(outputPath);
#if MMD_ORIGINAL_PROFILE
            if (codecKind < -1) {
                MessageBoxW(hDlg, L"This MMD 9.32 profile supports AVI output only.",
                            L"AVI export", MB_OK | MB_ICONERROR);
                return TRUE;
            }
            const wchar_t* wantedExtension = L".avi";
#else
            const wchar_t* wantedExtension =
                (codecKind == kBuiltInH264Codec || codecKind == kSystemH264Codec)
                    ? L".mp4" : codecKind == kNativePngMovCodec ? L".mov" : L".avi";
#endif
            const auto extensionCapacity = kPathFieldCapacity - static_cast<std::size_t>(ext - outputPath);
            if (wcslen(wantedExtension) >= extensionCapacity) {
                const auto message = recording_output_path::FailureMessage(
                    outputPath, ERROR_FILENAME_EXCED_RANGE, app->EnglishUI());
                MessageBoxW(hDlg, message.c_str(),
                    recording_output_path::FailureCaption(app->EnglishUI()), MB_OK | MB_ICONERROR);
                EndDialog(hDlg, IDCANCEL);
                return TRUE;
            }

            const auto startFrame = ReadIntFromEdit(hDlg, panel::kAviStartFrameEdit);
            const auto endFrame = ReadIntFromEdit(hDlg, panel::kAviEndFrameEdit);
            bool physicsStartEnabled = false;
            int physicsStart = 0;
            if (!export_physics_start::Read(hDlg, app, startFrame, physicsStartEnabled, physicsStart)) return TRUE;
            const float fps = ReadFloatFromEdit(hDlg, panel::kAviFpsEdit);
            const bool stereo = IsDlgButtonChecked(hDlg, panel::kAvi3dVisionCheckbox) == BST_CHECKED;
            const auto width = ReadIntFromEdit(hDlg, panel::kAviWidthEdit);
            const auto height = ReadIntFromEdit(hDlg, panel::kAviHeightEdit);
            const bool dimensionsValid =
                width >= 2 && height >= 2 && width <= 16384 && height <= 16384;
#if !MMD_ORIGINAL_PROFILE
            if (codecKind == kNativePngMovCodec && stereo) {
                MessageBoxW(hDlg, L"透明 MOV 输出暂不支持 3D Vision。请关闭该选项。", L"MOV export", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
#endif
            if (!recording_state::ValidFps(fps)) {
                const wchar_t* messages[] = {
                    L"フレームレートは 0.001 から 240 の範囲で指定してください。",
                    L"Frame rate must be between 0.001 and 240 FPS.",
                    L"帧率必须在 0.001 到 240 FPS 之间。"};
                MessageBoxW(hDlg, messages[app->EnglishUI() <= 2 ? app->EnglishUI() : 1],
                    L"FPS", MB_OK | MB_ICONWARNING);
            } else if (endFrame >= startFrame && dimensionsValid) {
                const bool containerChanged = _wcsicmp(ext, wantedExtension) != 0;
                const std::wstring destination = containerChanged
                    ? std::wstring(outputPath, ext) + wantedExtension : std::wstring(outputPath);
                if (!recording_output_path::ProtectBackgroundVideo(hDlg, destination.c_str(),
                        app->AviBackgroundPath(), app->EnglishUI())) return TRUE;
#if !MMD_ORIGINAL_PROFILE
                if (options) {
                    recording_output_path::Selection selected;
                    const bool confirmed = ConfirmVideoSelection(app, hDlg, destination.c_str(), selected);
                    if (!IsWindow(hDlg)) return TRUE;
                    if (!options->Current(app)) {
                        EndDialog(hDlg, IDCANCEL);
                        return TRUE;
                    }
                    if (!confirmed) return TRUE;
                    wcscpy_s(outputPath, kPathFieldCapacity, selected.path.c_str());
                    options->approved = std::move(selected);
                } else
#endif
                // The Save dialog only confirmed the path it returned. A
                // container change can name a different existing output.
                if (containerChanged) {
                    const DWORD attributes = GetFileAttributesW(destination.c_str());
                    const DWORD error = attributes == INVALID_FILE_ATTRIBUTES ? GetLastError() : ERROR_SUCCESS;
                    if (error == ERROR_ACCESS_DENIED || error == ERROR_SHARING_VIOLATION ||
                        (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))) {
                        const auto message = recording_output_path::FailureMessage(destination.c_str(),
                            error == ERROR_SUCCESS ? ERROR_ACCESS_DENIED : error, app->EnglishUI());
                        MessageBoxW(hDlg, message.c_str(),
                            recording_output_path::FailureCaption(app->EnglishUI()), MB_OK | MB_ICONERROR);
                        return TRUE;
                    }
                    if (attributes != INVALID_FILE_ATTRIBUTES) {
                        std::wstring message = image_sequence::Text(app,
                            L"所选编码器将写入以下文件。该文件已存在，是否覆盖？",
                            L"The selected encoder will write to this existing file. Replace it?",
                            L"選択したエンコーダーは次の既存ファイルに出力します。上書きしますか？");
                        message += L"\n\n";
                        message += destination;
                        const int answer = MessageBoxW(hDlg, message.c_str(), image_sequence::Text(app,
                            L"确认覆盖", L"Confirm replacement", L"上書きの確認"),
                            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
                        if (!IsWindow(hDlg)) return TRUE;
                        if (options && !options->Current(app)) {
                            EndDialog(hDlg, IDCANCEL);
                            return TRUE;
                        }
                        if (answer != IDYES)
                            return TRUE;
                    }
                    wcscpy_s(ext, extensionCapacity, wantedExtension);
                }
                const VideoRecordingParameters parameters{startFrame, endFrame, width, height,
                    1 + (IsDlgButtonChecked(hDlg, panel::kAviLeftHalfCheckbox) != BST_CHECKED), fps,
                    IsDlgButtonChecked(hDlg, panel::kAviWaveCheckbox) == BST_CHECKED,
                    IsDlgButtonChecked(hDlg, panel::kAviCloseAfterExportCheckbox) == BST_CHECKED, stereo,
                    physicsStartEnabled, physicsStart};
                if (options) options->parameters = parameters;
                else parameters.Apply(*app);
                EndDialog(hDlg, 1);
            } else if (!dimensionsValid) {
#if MMD_ORIGINAL_PROFILE
                MessageBoxW(hDlg, L"Resolution must be between 2 and 16384.",
                            L"AVI export", MB_OK | MB_ICONWARNING);
#else
                MessageBoxW(hDlg,
                    L"分辨率必须在 2 到 16384 之间。\n"
                    L"Resolution must be between 2 and 16384.",
                    L"导出设置 / Export settings", MB_OK | MB_ICONWARNING);
#endif
            } else if (app->EnglishUI() != 0) {
                LegacyUiMessageBoxA(hDlg, "End frame is less than start frame!",
                            "WARNING", 0);
            } else {
                LegacyUiMessageBoxA(hDlg, kMsgEndLessJp, "WARNING", 0);
            }
        } else if (LOWORD(wParam) == 2) {  // IDCANCEL
            EndDialog(hDlg, 2);
        } else if (HIWORD(wParam) == 1 /*CBN_SELCHANGE*/) {
            if (reinterpret_cast<HWND>(lParam) == GetDlgItem(hDlg, panel::kAviCodecCombo)) {
                const LRESULT sel = SendMessageA(GetDlgItem(hDlg, panel::kAviCodecCombo),
                                                 CB_GETCURSEL, 0, 0);
                if (app->AviCodecSelection() != sel) {
                    const LRESULT codec = SendMessageW(
                        GetDlgItem(hDlg, panel::kAviCodecCombo), CB_GETITEMDATA,
                        sel, 0);
                    if (codec == kSystemH264Codec)
                        ResetH264HardwareEncoderState();
                    const WaveAudioContext* audio = app->Audio();
                    const bool audioAvailable = codec != kNativePngMovCodec &&
                        audio != nullptr && audio->dataSize > 0 && audio->path[0] != L'\0';
                    EnableWindow(GetDlgItem(hDlg, panel::kAviWaveCheckbox), audioAvailable);
                    if (!audioAvailable)
                        CheckDlgButton(hDlg, panel::kAviWaveCheckbox, BST_UNCHECKED);
                    RebindCodecOnComboChange(app->Recorder(),
                              static_cast<int>(codec), GetDlgItem(hDlg, panel::kAviSettingsButton),
                              app->EnglishUI());
                    app->AviCodecSelection() =
                        static_cast<std::int32_t>(sel);
                }
            }
        } else if (HIWORD(wParam) == EN_CHANGE &&
                   (LOWORD(wParam) == panel::kAviWidthEdit ||
                    LOWORD(wParam) == panel::kAviHeightEdit)) {
            static bool updatingAspect = false;
            if (!updatingAspect) {
                const int baseW = std::max(1, app->RenderWidth());
                const int baseH = std::max(1, app->RenderHeight());
                const int entered = std::max(1, ReadIntFromEdit(
                    hDlg, static_cast<int>(LOWORD(wParam))));
                char aspectText[32]{};
                updatingAspect = true;
                if (LOWORD(wParam) == panel::kAviWidthEdit) {
                    sprintf_s(aspectText, "%d", std::max(1, (entered * baseH + baseW / 2) / baseW));
                    SetWindowTextA(GetDlgItem(hDlg, panel::kAviHeightEdit), aspectText);
                } else {
                    sprintf_s(aspectText, "%d", std::max(1, (entered * baseW + baseH / 2) / baseH));
                    SetWindowTextA(GetDlgItem(hDlg, panel::kAviWidthEdit), aspectText);
                }
                updatingAspect = false;
            }
        } else if (LOWORD(wParam) == 0x2D4) {
            const LRESULT selection = SendMessageW(
                GetDlgItem(hDlg, panel::kAviCodecCombo), CB_GETCURSEL, 0, 0);
            const LRESULT codecKind = SendMessageW(
                GetDlgItem(hDlg, panel::kAviCodecCombo), CB_GETITEMDATA,
                selection, 0);
#if MMD_ORIGINAL_PROFILE
            if (codecKind >= 0) ShowCodecConfigDialog(app->Recorder(), hDlg);
#else
            if (codecKind == kBuiltInH264Codec || codecKind == kSystemH264Codec) {
                // Full encoder-settings window (all editable options of the
                // encoder used for export, incl. rate control CBR/VBR) - the
                // pending export geometry from the dialog's edits so the
                // window enumerates the same MFT the export will use.
                int width = ReadIntFromEdit(hDlg, panel::kAviWidthEdit);
                if (width >= 2 && width <= 16384 &&
                    IsDlgButtonChecked(hDlg, panel::kAvi3dVisionCheckbox) == BST_CHECKED &&
                    IsDlgButtonChecked(hDlg, panel::kAviLeftHalfCheckbox) != BST_CHECKED)
                    width *= 2; // Side-by-side output encodes both eyes in one frame.
                const int height = ReadIntFromEdit(hDlg, panel::kAviHeightEdit);
                const float fps = ReadFloatFromEdit(hDlg, panel::kAviFpsEdit);
                ShowH264EncoderSettingsDialog(
                    hDlg, codecKind == kSystemH264Codec,
                    app->H264AverageBitrate(), width, height, fps,
                    app->EnglishUI(),
                    reinterpret_cast<void*>(SendMessageW(
                        GetDlgItem(hDlg, panel::kAviSettingsButton),
                        WM_GETFONT, 0, 0)));
            } else if (codecKind != kNativePngMovCodec)
                ShowCodecConfigDialog(app->Recorder(), hDlg);
#endif
        }
    }
    return 0;
}

// VA 0x0044D2D0 - camera-frame multiply dialog proc (template caption
// "multiply of camera frame position-angle" / ｶﾒﾗﾌﾚｰﾑ位置角度補正; case 242,
// tpl 0x291/0x26F).
// WM_INITDIALOG: topmost; the 8 scale/edit pairs 0x2AE..0x2BD are
// pre-filled ("1.0" on the even ids, "0.0" on the odd ids), focus +
// select-all on 0x2AE.  OK: ApplyCameraFrameMultiplyDialog (reads the 16
// edits into the camera frame transform scale/offset) then EndDialog(1).
// Cancel: EndDialog(2).
#if !MMD_ORIGINAL_PROFILE
struct CameraMultiplySession {
    MMDApp* app;
    plugins::NativeCameraMultiplyPlan* plan;
};
#endif
INT_PTR __stdcall CameraFrameMultiplyDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                             LPARAM lParam) {  // was Sub44D2D0, VA 0x0044D2D0
    MMDApp* app = g_Block;
#if !MMD_ORIGINAL_PROFILE
    auto* session = msg == WM_INITDIALOG ? reinterpret_cast<CameraMultiplySession*>(lParam) :
        reinterpret_cast<CameraMultiplySession*>(GetWindowLongPtrW(hDlg, DWLP_USER));
    if (msg == WM_INITDIALOG) SetWindowLongPtrW(hDlg, DWLP_USER, reinterpret_cast<LONG_PTR>(session));
    if (session) app = session->app;
#endif
    (void)lParam;
    if (msg == WM_INITDIALOG) {
        MakeDialogTopmostIfRequested(app, hDlg);
        for (int i = 0; i < 16; i += 2) {
            PrefillEdit(hDlg, panel::kCamMulPosXScaleEdit + i, "1.0");
        }
        for (int j = 0; j < 16; j += 2) {
            PrefillEdit(hDlg, panel::kCamMulPosXOffsetEdit + j, "0.0");
        }
        SelectAllEdit(hDlg, panel::kCamMulPosXScaleEdit);
    } else if (msg == WM_COMMAND) {
        if (LOWORD(wParam) == 1) {  // IDOK
#if !MMD_ORIGINAL_PROFILE
            if (session) {
                if (const auto result = session->plan->ReadDialog(hDlg)) {
                    runtime_log::Write("PLUGIN_ABI camera multiply input refused: %d", result);
                    const wchar_t* message[] = {L"値が無効か、編集中のデータが変更されました。データは変更されていません。",
                        L"The values are invalid or the source changed while editing. No data was changed.",
                        L"输入值无效，或编辑期间源数据已改变。数据未改变。"};
                    MessageBoxW(hDlg, message[app->EnglishUI() <= 2 ? app->EnglishUI() : 1], L"MMS", MB_OK | MB_ICONERROR);
                    return 0;
                }
                EndDialog(hDlg, 1);
                return 0;
            }
#endif
            ApplyCameraFrameMultiplyDialog(app, hDlg);
            EndDialog(hDlg, 1);
            return 0;
        }
        if (LOWORD(wParam) == 2) {  // IDCANCEL
            EndDialog(hDlg, 2);
            return 0;
        }
    }
    return 0;
}

// VA 0x0042DFF0 - modeless ground-shadow-color dialog proc (template caption
// "ground shadow color" / 地面影色設定; case 248, tpl 0x292/
// 0x270).  WM_INITDIALOG: topmost; the value edit 0x272 is subclassed
// (old wndproc saved to app+0xA0B18, new proc sub_40F730) and filled with
// the projected-shadow material's ambient intensity; the trackbar gets range
// 0..200, a tic every 100 and position (int)(value*100).  WM_COMMAND
// IDCANCEL: DestroyWindow + app+0xA0B14=0 (returns 1).  WM_HSCROLL:
// app+0xA0D6C=1, material ambient RGBA takes TBM_GETPOS/100.0,
// and the edit is refreshed (returns 1).
INT_PTR __stdcall GroundShadowColorDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                           LPARAM lParam) {  // was Sub42DFF0, VA 0x0042DFF0
    MMDApp* app = g_Block;
    (void)lParam;
    char text[0x100];
    switch (msg) {
    case WM_INITDIALOG:
        MakeDialogTopmostIfRequested(app, hDlg);
        LocalizeChineseDialog(app, hDlg);
        reinterpret_cast<void*&>(app->GroundShadowColorEditProc()) = reinterpret_cast<void*>(
            GetWindowLongPtrA(GetDlgItem(hDlg, panel::kGroundShadowEdit), GWLP_WNDPROC));
        SetWindowLongPtrA(GetDlgItem(hDlg, panel::kGroundShadowEdit), GWLP_WNDPROC,
                       reinterpret_cast<LONG_PTR>(GroundShadowColorEditSubclassProc));
        sprintf_s(text, 0x100, "%3.2f", app->ProjectedShadowAmbientIntensity());
        PrefillEdit(hDlg, panel::kGroundShadowEdit, text);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETRANGEMIN, 0, 0);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETRANGEMAX, 0, 200);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETTICFREQ, 0x64, 0);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider), TBM_SETPOS, 1,
                     static_cast<LPARAM>(
                         static_cast<int>(app->ProjectedShadowAmbientIntensity() * 100.0)));
        break;
    case WM_COMMAND:
        if (LOWORD(wParam) == 2) {  // IDCANCEL
            DestroyWindow(hDlg);
            app->GroundShadowColorDialog() = 0;
            return 1;
        }
        break;
    case WM_HSCROLL: {
        app->state.messageSeen = 1;  // flag set first
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryCommitBoundProjectedShadowSlider(app, hDlg, LOWORD(wParam))) return 1;
#endif
        const float v = static_cast<float>(
            static_cast<double>(SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowSlider),
                                             TBM_GETPOS, 0, 0)) /
            100.0);
        app->SetProjectedShadowAmbient(v);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowEdit), EM_SETSEL, 0,
                     GetWindowTextLengthA(GetDlgItem(hDlg, panel::kGroundShadowEdit)));
        sprintf_s(text, 0x100, "%3.2f", v);
        SendMessageA(GetDlgItem(hDlg, panel::kGroundShadowEdit), EM_REPLACESEL, 0,
                     (LPARAM)text);
        return 1;
    }
    }
    return 0;
}

// Port of the original file-scope global at 0x545934: accessory/effect list
// count captured at WM_INITDIALOG (CB_GETCOUNT of the main combo 0x1D7).
// The original global is only ever touched by sub_44CA40, so a file-local
// static is behaviourally identical.
static int g_accOrderCount = 0;

// Reorder the dialog's scratch data only. OK applies it to the accessories;
// Cancel discards it. Use the same move for buttons and drag-and-drop.
bool MoveAccessoryOrderItem(MMDApp* app,HWND dialog,int from,int to) {
    if(!app||!dialog)return false;
#if !MMD_ORIGINAL_PROFILE
    if(plugins::BoundNativePoseHistory(app)&&!plugins::BoundAccessorySettingsDialog(app,dialog))return false;
#endif
    const HWND list=GetDlgItem(dialog,panel::kOrderListBox);
    if(!list||!IsWindow(list))return false;
    auto** order=static_cast<mdl::AccessoryRecord**>(app->AccessoryOrderArray());
    const auto count=SendMessageW(list,LB_GETCOUNT,0,0);
    if(!order||g_accOrderCount<=0||g_accOrderCount>255||count!=g_accOrderCount||
       from<0||to<0||from>=count||to>=count||from==to)return false;
    try {
        const auto length=SendMessageW(list,LB_GETTEXTLEN,from,0);
        if(length<0)return false;
        std::wstring text(static_cast<std::size_t>(length)+1,L'\0');
        if(SendMessageW(list,LB_GETTEXT,from,reinterpret_cast<LPARAM>(text.data()))==LB_ERR)return false;
        const auto data=SendMessageW(list,LB_GETITEMDATA,from,0);
        const auto previousSelection=SendMessageW(list,LB_GETCURSEL,0,0);
        // Keep the original row until the new row, position and item identity
        // are ready. A failing insert must never erase the source item.
        const int insertion=to>from?to+1:to;
        const auto inserted=SendMessageW(list,LB_INSERTSTRING,insertion,reinterpret_cast<LPARAM>(text.c_str()));
        if(inserted==LB_ERR||inserted==LB_ERRSPACE)return false;
        const auto rollback=[&] {
            SendMessageW(list,LB_DELETESTRING,inserted,0);
            SendMessageW(list,LB_SETCURSEL,previousSelection,0);
        };
        // Never rotate the scratch array against a listbox implementation
        // that inserted the row elsewhere.
        if(inserted!=insertion||SendMessageW(list,LB_SETITEMDATA,inserted,data)==LB_ERR) {
            rollback();return false;
        }
        if(SendMessageW(list,LB_DELETESTRING,from+(to<from?1:0),0)==LB_ERR) {
            rollback();return false;
        }
        if(to<from)std::rotate(order+to,order+from,order+from+1);
        else std::rotate(order+from,order+from+1,order+to+1);
        SendMessageW(list,LB_SETCURSEL,to,0);
        SetDlgItemTextW(dialog,panel::kAccessoryNameEdit,text.c_str());
        return true;
    } catch(const std::exception&) {
        // Allocation happens before the first list or scratch-data mutation.
        // No exception may escape into the dialog's Win32 callback.
        return false;
    }
}

// A drop is an insertion between rows, including below the final row. Scroll
// during dragging, but never accept a drop outside the list's client area.
int AccessoryOrderDropIndex(HWND list,POINT cursor,bool scroll) {
    if(!list||!IsWindow(list))return -1;
    if(scroll)LBItemFromPt(list,cursor,TRUE);
    POINT client=cursor;if(!ScreenToClient(list,&client))return -1;
    RECT bounds{};if(!GetClientRect(list,&bounds))return -1;
    if(!PtInRect(&bounds,client))return -1;
    const int count=static_cast<int>(SendMessageW(list,LB_GETCOUNT,0,0));
    if(count<=0)return -1;
    const int item=LBItemFromPt(list,cursor,FALSE);
    RECT row{};
    if(item>=0&&item<count&&SendMessageW(list,LB_GETITEMRECT,item,reinterpret_cast<LPARAM>(&row))!=LB_ERR)
        return item+(client.y>=(row.top+row.bottom)/2?1:0);
    if(SendMessageW(list,LB_GETITEMRECT,count-1,reinterpret_cast<LPARAM>(&row))!=LB_ERR&&client.y>=row.bottom)return count;
    return -1;
}

// VA 0x0044CA40 - modal accessory-order dialog proc (case 249, tpl 0x293/
// 0x273).  WM_INITDIALOG: topmost; the main-window accessory combo 0x1D7
// is copied into the dialog list 0x274 (CB_GETCOUNT/CB_GETLBTEXT ->
// LB_ADDSTRING), BuildAccessoryOrderArray rebuilds the order array (app+0xA0B1C, new
// 4*count), the count edit 0x27B shows app+0xA0B20 ("%d") and the list
// selection is cleared (-1).
//   0x276/0x277 (up/down): the selected item is swapped with its neighbour
//      in the listbox AND the order array.
//   0x278 (OK): count edit -> app+0xA0B20, ApplyAccessorySettingsDialog commits the reorder,
//      the main combo 0x1D7 is rebuilt from the list, the type combo 0x1B2
//      gets the four fixed entries ("camera"/"light"/"s shadow"/"grav" EN,
//      wide JP equivalents) plus every item of 0x1D7, EndDialog(1) and the
//      order array is freed.  IDCANCEL(2): EndDialog(2) + free.
//   633: rename - when the focus is not on edit 0x27B, the text of edit
//      0x275 replaces the selected list item (cancelled when the selection
//      is out of range or the edit is empty).
//   CBN_SELCHANGE on 0x274: edit 0x275 shows the selected item's text.
//   EN_CHANGE on 0x27B: the count is clamped to [0..count] (text rewritten
//      only when clamped) and the list selection reflects it (-1 when out
//      of range).
INT_PTR __stdcall AccessorySettingsDlgProc(HWND hDlg, UINT msg, WPARAM wParam,
                                           LPARAM lParam) {  // was Sub44CA40, VA 0x0044CA40
    MMDApp* app = g_Block;
    wchar_t text[0x100];
    static const UINT dragMessage=RegisterWindowMessageW(L"commctrl_DragListMsg");
    if(dragMessage&&msg==dragMessage&&lParam) {
        const auto& drag=*reinterpret_cast<const DRAGLISTINFO*>(lParam);
        const HWND list=GetDlgItem(hDlg,panel::kOrderListBox);
        if(drag.hWnd!=list)return FALSE;
        LRESULT result=0;
        if(drag.uNotification==DL_BEGINDRAG) {
            const int from=LBItemFromPt(list,drag.ptCursor,FALSE);
            POINT client=drag.ptCursor;RECT bounds{};
            const bool inside=ScreenToClient(list,&client)&&GetClientRect(list,&bounds)&&PtInRect(&bounds,client);
            const bool valid=inside&&g_accOrderCount>0&&g_accOrderCount<=255&&
                SendMessageW(list,LB_GETCOUNT,0,0)==g_accOrderCount&&
                app->AccessoryOrderArray()&&from>=0&&from<g_accOrderCount;
            SetWindowLongPtrW(hDlg,DWLP_USER,valid?from+1:0);
            if(valid) {
                SendMessageW(list,LB_SETCURSEL,from,0);
                SendMessageW(hDlg,WM_COMMAND,MAKEWPARAM(panel::kOrderListBox,LBN_SELCHANGE),reinterpret_cast<LPARAM>(list));
            }
            result=valid?TRUE:FALSE;
        } else if(drag.uNotification==DL_DRAGGING) {
            const int insertion=GetWindowLongPtrW(hDlg,DWLP_USER)?AccessoryOrderDropIndex(list,drag.ptCursor,true):-1;
            DrawInsert(hDlg,list,insertion);
            result=insertion>=0?DL_MOVECURSOR:DL_STOPCURSOR;
        } else if(drag.uNotification==DL_DROPPED||drag.uNotification==DL_CANCELDRAG) {
            const int from=static_cast<int>(GetWindowLongPtrW(hDlg,DWLP_USER))-1;
            const int insertion=AccessoryOrderDropIndex(list,drag.ptCursor,false);
            DrawInsert(hDlg,list,-1);
            SetWindowLongPtrW(hDlg,DWLP_USER,0);
            if(drag.uNotification==DL_DROPPED&&from>=0&&insertion>=0)
                MoveAccessoryOrderItem(app,hDlg,from,insertion>from?insertion-1:insertion);
        }
        SetWindowLongPtrW(hDlg,DWLP_MSGRESULT,result);
        return TRUE;
    }
    if (msg == WM_INITDIALOG) {
#if !MMD_ORIGINAL_PROFILE
        if(plugins::BoundNativePoseHistory(app)) {
            if(!plugins::InitializeBoundAccessorySettings(app,hDlg,g_accOrderCount)) {EndDialog(hDlg,2);return 0;}
            MakeDialogTopmostIfRequested(app,hDlg);
            SetWindowLongPtrW(hDlg,DWLP_USER,0);
            MakeDragList(GetDlgItem(hDlg,panel::kOrderListBox));
            return 0;
        }
#endif
        if(app->AccessoryOrderArray()) {EndDialog(hDlg,2);return 0;}
        MakeDialogTopmostIfRequested(app, hDlg);
        const HWND main = MainHwnd(app);
        g_accOrderCount = static_cast<int>(
            SendMessageW(GetDlgItem(main, panel::kAccessoryCombo), CB_GETCOUNT, 0, 0));
        if(g_accOrderCount<0||g_accOrderCount>255) {g_accOrderCount=0;EndDialog(hDlg,2);return 0;}
        reinterpret_cast<unsigned char*&>(app->AccessoryOrderArray()) = static_cast<unsigned char*>(
            std::calloc(g_accOrderCount, sizeof(mdl::AccessoryRecord*)));
        const auto cancelInitialization=[&] {
            std::free(app->AccessoryOrderArray());app->AccessoryOrderArray()=nullptr;
            g_accOrderCount=0;EndDialog(hDlg,2);
        };
        if(g_accOrderCount&&!app->AccessoryOrderArray()) {cancelInitialization();return 0;}
        for (int i = 0; i < g_accOrderCount; ++i) {
            const auto length=SendMessageW(GetDlgItem(main,panel::kAccessoryCombo),CB_GETLBTEXTLEN,i,0);
            if(length<0||length>=sizeof(text)/sizeof(*text)||
               SendMessageW(GetDlgItem(main,panel::kAccessoryCombo),CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(text))==CB_ERR||
               SendMessageW(GetDlgItem(hDlg,panel::kOrderListBox),LB_ADDSTRING,0,reinterpret_cast<LPARAM>(text))!=i) {
                cancelInitialization();return 0;
            }
        }
        BuildAccessoryOrderArray(app, g_accOrderCount);
        swprintf_s(text, 0x64, L"%d",
                  app->state.accessoryRenderSplitOrder);
        SetWindowTextW(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), text);
        SendMessageW(GetDlgItem(hDlg, panel::kOrderListBox), LB_SETCURSEL,
                     0xFFFFFFFF, 0);
        SetWindowLongPtrW(hDlg,DWLP_USER,0);
        MakeDragList(GetDlgItem(hDlg,panel::kOrderListBox));
        return 0;
    }
    if (msg != WM_COMMAND) {
        return 0;
    }
    if (LOWORD(wParam) != 633) {
        switch (LOWORD(wParam)) {
        case 0x276: {  // move up
            const LRESULT sel = SendMessageW(GetDlgItem(hDlg, panel::kOrderListBox),
                                             LB_GETCURSEL, 0, 0);
            MoveAccessoryOrderItem(app,hDlg,static_cast<int>(sel),static_cast<int>(sel)-1);
            return 0;
        }
        case 0x277: {  // move down
            const LRESULT sel = SendMessageW(GetDlgItem(hDlg, panel::kOrderListBox),
                                             LB_GETCURSEL, 0, 0);
            if(sel!=LB_ERR)MoveAccessoryOrderItem(app,hDlg,static_cast<int>(sel),static_cast<int>(sel)+1);
            return 0;
        }
        case 0x278: {  // OK: commit the new order
#if !MMD_ORIGINAL_PROFILE
            if(plugins::AcceptBoundAccessorySettings(app,hDlg))return 0;
#endif
            const auto list=GetDlgItem(hDlg,panel::kOrderListBox);
            if(g_accOrderCount<0||g_accOrderCount>255||
               SendMessageW(list,LB_GETCOUNT,0,0)!=g_accOrderCount||
               (g_accOrderCount&&!app->AccessoryOrderArray())) {
                SendMessageW(hDlg,WM_COMMAND,IDCANCEL,0);return 0;
            }
            for(int i=0;i<g_accOrderCount;++i) {
                const auto length=SendMessageW(list,LB_GETTEXTLEN,i,0);
                if(length<0||length>=sizeof(text)/sizeof(*text)) {
                    SendMessageW(hDlg,WM_COMMAND,IDCANCEL,0);return 0;
                }
            }
            const HWND main = MainHwnd(app);
            const LRESULT previousScope = SendMessageW(
                GetDlgItem(main, panel::kRegisterScopeCombo), CB_GETCURSEL, 0, 0);
            mdl::AccessoryRecord* scopeAccessory = nullptr;
            if (previousScope >= 4) {
                for (int slot = 0; slot < 255; ++slot) {
                    auto* accessory = app->AccessorySlot(slot);
                    if (accessory && accessory->order == previousScope - 4) {
                        scopeAccessory = accessory;
                        break;
                    }
                }
            }
            app->state.accessoryRenderSplitOrder =
                ReadIntFromEdit(hDlg, panel::kAccessoryOrderEdit, 256);
            ApplyAccessorySettingsDialog(app, g_accOrderCount, hDlg);
            app->SceneModified() = 1;
            InvalidateRect(MainHwnd(app), nullptr, FALSE);
            SendMessageW(GetDlgItem(main, panel::kAccessoryCombo), CB_RESETCONTENT, 0, 0);
            for (int j = 0; j < g_accOrderCount; ++j) {
                SendMessageW(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETTEXT, j,
                             (LPARAM)text);
                SendMessageW(GetDlgItem(main, panel::kAccessoryCombo), CB_ADDSTRING, 0,
                             (LPARAM)text);
            }
            const auto* selected = app->AccessorySlot(app->SelectedAccessorySlot());
            SendMessageW(GetDlgItem(main, panel::kAccessoryCombo), CB_SETCURSEL,
                         selected ? selected->order : static_cast<WPARAM>(-1), 0);
            SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_RESETCONTENT, 0, 0);
            if (app->EnglishUI() != 0) {
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)L"camera");
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)L"light");
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)L"s shadow");
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)L"grav");
            } else {
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeCameraJp);
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeLightJp);
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeSelfShadowJp);
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)kAccTypeGravityJp);
            }
            wchar_t buf[256];
            const LRESULT n = SendMessageW(GetDlgItem(main, panel::kAccessoryCombo),
                                           CB_GETCOUNT, 0, 0);
            for (LRESULT k = 0; k < n; ++k) {
                SendMessageW(GetDlgItem(main, panel::kAccessoryCombo), CB_GETLBTEXT, k,
                             (LPARAM)buf);
                SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_ADDSTRING, 0,
                             (LPARAM)buf);
            }
            const LRESULT restoredScope = scopeAccessory ? scopeAccessory->order + 4
                : previousScope < 4 ? previousScope : CB_ERR;
            SendMessageW(GetDlgItem(main, panel::kRegisterScopeCombo), CB_SETCURSEL, restoredScope, 0);
            EndDialog(hDlg, 1);
            if (app->AccessoryOrderArray() != nullptr) {
                free(app->AccessoryOrderArray());
                app->AccessoryOrderArray() = nullptr;
            }
            return 0;
        }
        case 2:  // IDCANCEL
            EndDialog(hDlg, 2);
            if (app->AccessoryOrderArray() != nullptr) {
                free(app->AccessoryOrderArray());
                app->AccessoryOrderArray() = nullptr;
            }
            return 0;
        }
        if (HIWORD(wParam) == 1 /*CBN_SELCHANGE*/) {
            const LRESULT sel = SendMessageW(GetDlgItem(hDlg, panel::kOrderListBox),
                                             LB_GETCURSEL, 0, 0);
            if (sel >= 0) {
                SendMessageW(GetDlgItem(hDlg, panel::kOrderListBox), LB_GETTEXT, sel,
                             (LPARAM)text);
                SendMessageW(GetDlgItem(hDlg, panel::kAccessoryNameEdit), EM_SETSEL, 0,
                             GetWindowTextLengthW(GetDlgItem(hDlg, panel::kAccessoryNameEdit)));
                SendMessageW(GetDlgItem(hDlg, panel::kAccessoryNameEdit), EM_REPLACESEL, 0,
                             (LPARAM)text);
            }
            return 0;
        }
        if (reinterpret_cast<HWND>(lParam) != GetDlgItem(hDlg, panel::kAccessoryOrderEdit) ||
            HIWORD(wParam) != 0x300 /*EN_CHANGE*/) {
            return 0;
        }
        {
            GetWindowTextW(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), text, 256);
            int orderIdx = _wtoi(text);
            if (orderIdx > 0) {
                if (orderIdx > g_accOrderCount) {
                    orderIdx = g_accOrderCount;
                    swprintf_s(text, 0x64, L"%d", g_accOrderCount);
                    SetWindowTextW(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), text);
                    SendMessageW(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), EM_SETSEL,
                                 0, GetWindowTextLengthW(GetDlgItem(hDlg, panel::kAccessoryOrderEdit)));
                }
            } else {
                orderIdx = 0;
                // SetWindowText sends EN_CHANGE even when the text is already
                // "0". Do not recursively rewrite a valid zero boundary.
                if (std::wcscmp(text, L"0") != 0) {
                    SetWindowTextW(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), L"0");
                    SendMessageW(GetDlgItem(hDlg, panel::kAccessoryOrderEdit), EM_SETSEL, 0, 1);
                }
            }
            const bool below = orderIdx < g_accOrderCount;
            SendMessageW(GetDlgItem(hDlg, panel::kOrderListBox), LB_SETCURSEL,
                         below ? static_cast<WPARAM>(orderIdx)
                               : static_cast<WPARAM>(0xFFFFFFFF),
                         0);
        }
        return 0;
    }
    // LOWORD == 633: rename the selected list item from edit 0x275 (the
    // original's IDCANCEL id - the dialog never closes on it).
    try { if (GetFocus() != GetDlgItem(hDlg, panel::kAccessoryOrderEdit)) {
        const auto list = GetDlgItem(hDlg, panel::kOrderListBox);
        const LRESULT sel = SendMessageW(list, LB_GETCURSEL, 0, 0);
        GetWindowTextW(GetDlgItem(hDlg, panel::kAccessoryNameEdit), text, 256);
        char encodedName[100]{};
        if (text[0] != 0 && !text_encoding::EncodeDisplay(encodedName, sizeof encodedName, text)) {
            MessageBoxW(hDlg, L"名称过长，请缩短名称。 / Name is too long.", L"配件 / Accessory", MB_OK);
            return 0;
        }
        if (text[0] != 0 && sel < g_accOrderCount && sel >= 0 &&
            SendMessageW(list,LB_GETCOUNT,0,0)==g_accOrderCount) {
#if !MMD_ORIGINAL_PROFILE
            if(plugins::BoundNativePoseHistory(app)&&!plugins::BoundAccessorySettingsDialog(app,hDlg))return 0;
#endif
            const auto data=SendMessageW(list,LB_GETITEMDATA,sel,0);
            const auto inserted=SendMessageW(list,LB_INSERTSTRING,sel,reinterpret_cast<LPARAM>(text));
            if(inserted==LB_ERR||inserted==LB_ERRSPACE)return 0;
            if(inserted!=sel||SendMessageW(list,LB_SETITEMDATA,inserted,data)==LB_ERR||
                SendMessageW(list,LB_DELETESTRING,sel+1,0)==LB_ERR) {
                SendMessageW(list,LB_DELETESTRING,inserted,0);
                SendMessageW(list,LB_SETCURSEL,sel,0);return 0;
            }
            SendMessageW(list,LB_SETCURSEL,sel,0);
        }
    } } catch(const std::exception&) { return 0; }
    return 0;
}

// ---------------------------------------------------------------------------
// Dependencies of the dialog procs above.  0x408F20 / 0x409730 / 0x4092A0
// (AVI codec combo fill / bind / test) have real bodies in
// src/app/dshow_record_graph.cpp; the forward declarations above are their
// only in-file reference.  The dialog procs themselves are ported below.
// ---------------------------------------------------------------------------
// VA 0x0043DAD0 - thiscall app method (this = Block): reads the 16
// dialog edits (0x2AE..0x2BD) and applies the scale/offset pairs to every
// used camera-frame record of the camera key table (0x54-stride over
// 0xCD140 bytes, transform floats at +0x10..+0x24, frame-count int at
// +0x44; the three rotation edits enter as -deg*pi/180), then
// ReloadModels (0x42E640) + PostViewRefresh + dirty (app+0xA0B4D).
void ApplyCameraFrameMultiplyDialog(MMDApp* app, HWND hDlg) {  // was Sub43DAD0, VA 0x0043DAD0
    auto& s = *app;
    char text[256];
    float v[16];
    static const int kEditIds[16] = {686, 687, 688, 689, 690, 691, 692, 693,
                                     694, 695, 696, 697, 698, 699, 700, 701};
    for (int i = 0; i < 16; ++i) {
        GetWindowTextA(GetDlgItem(hDlg, kEditIds[i]), text, 20);
        v[i] = static_cast<float>(atof(text));
    }
    // slot map from the decompile: 686..687 -> +0x10 tx scale/offset,
    // 688..689 -> +0x14 ty, 690..691 -> +0x18 tz, 692..693 -> +0x1C rx
    // (offset enters as -deg*pi/180), 694..695 -> +0x20 ry (+deg), 696..697
    // -> +0x24 rz (+deg), 698..699 -> +0x0C scale/offset, 700..701 -> the
    // frame-count int at +0x44 (scale in double, offset added in double).
    const double kPi = 3.141592025756836;  // .rdata double 0x52BA60
    auto* keys = app->CameraKeys();
    for (std::size_t index = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(keys)); index < poolCapacity; ++index) {
        auto& rec = keys[index];
        if (rec.selected == 0)
            continue;                                          // 0x43B558
        auto apply = [&](float& f, float scale, float delta) {
            if (scale != 1.0f || delta != 0.0f) {
                f = f * scale + delta;
            }
        };
        apply(rec.eye[0], v[0], v[1]);                                 // 0x10
        apply(rec.eye[1], v[2], v[3]);                                 // 0x14
        apply(rec.eye[2], v[4], v[5]);                                 // 0x18
        apply(rec.target[0], v[6], static_cast<float>(-v[7] * kPi / 180.0));  // 0x1C
        apply(rec.target[1], v[8], static_cast<float>(v[9] * kPi / 180.0));   // 0x20
        apply(rec.target[2], v[10], static_cast<float>(v[11] * kPi / 180.0)); // 0x24
        apply(rec.distance, v[12], v[13]);                               // 0x0C
        if (v[14] != 1.0f || v[15] != 0.0f) {                  // +0x44 int
            std::int32_t& n = rec.fov;
            n = static_cast<std::int32_t>(
                static_cast<double>(n) * v[14] + v[15]);
        }
    }
    ReloadModels(app);                                          // 0x42E640
    PostViewRefresh(app);                                       // 0x40D130
    s.SceneModified() = 1;                            // 0xA0B4D dirty
}
// VA 0x00439C90 - thiscall app method (this = Block): rebuilds the
// accessory order index array (app+0xA0B1C) from the 255 accessory
// objects (table at app+0x9DD70, order byte at obj+1181), then
// Sub42F1E0 + Sub40D070.
void BuildAccessoryOrderArray(MMDApp* app, int count) {  // was Sub439C90, VA 0x00439C90
    void** order = static_cast<void**>(
        app->AccessoryOrderArray());   // 0xA0B1C
    for (int i = 0; i < count; ++i) {
        for (int j = 0; j < 255; ++j) {
            mdl::AccessoryRecord* acc = app->AccessorySlot(j);
            if (acc != nullptr && acc->order == i) {
                order[i] = acc;                                 // 0x439CC6
                break;
            }
        }
    }
    PostLanguageSweep(app);                                     // 0x42F1E0
    PostLanguageSweep2(app);                                    // 0x40D070
}
// VA 0x00439D00 - thiscall app method (this = Block): commits the reorder
// - order byte (obj+1181) and name (obj+568) updated from the dialog list
// 0x274 (LB_GETTEXT per row). Keep selection attached to its accessory slot
// and preserve timeline row selections while the display order changes.
void ApplyAccessorySettingsDialog(MMDApp* app, int count, HWND hDlg) {  // was Sub439D00, VA 0x00439D00
    mdl::AccessoryRecord** order = static_cast<mdl::AccessoryRecord**>(
        app->AccessoryOrderArray());   // 0xA0B1C
    wchar_t text[256];
    const HWND list = GetDlgItem(hDlg, panel::kOrderListBox);                   // 0x274
    for (int i = 0; i < count; ++i) {
        mdl::AccessoryRecord* acc = order[i];
        if (acc == nullptr)
            continue;
        acc->order = static_cast<unsigned char>(i);             // 0x439D2D
        SendMessageW(list, LB_GETTEXT, i,
                     reinterpret_cast<LPARAM>(text));
        text_encoding::EncodeDisplay(acc->name, sizeof acc->name, text);
    }
    SyncAccessoryEditPanel(app);                                             // 0x4134E0
    PostLanguageSweep(app);                                     // 0x42F1E0
    PostLanguageSweep2(app);                                    // 0x40D070
}
// VA 0x0040F730 - edit-box subclass wndproc installed on the modeless
// dialog value edit (0x272). Keep normal EDIT painting/selection behavior
// and commit brightness on Enter or focus loss.
LRESULT __stdcall GroundShadowColorEditSubclassProc(HWND hWnd, UINT uMsg,
                                                    WPARAM wParam,
                                                    LPARAM lParam) {  // was Sub40F730, VA 0x0040F730
    auto* app = g_Block;
    if (uMsg == WM_KILLFOCUS || (uMsg == WM_KEYDOWN && wParam == VK_RETURN)) {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryCommitBoundProjectedShadowText(app, hWnd)) {
            if (uMsg == WM_KEYDOWN) return 0;
            return CallWindowProcA(app->GroundShadowColorEditProc(), hWnd, uMsg, wParam, lParam);
        }
#endif
        char text[64]{};
        GetWindowTextA(hWnd, text, sizeof(text));
        char* end = nullptr;
        float value = std::strtof(text, &end);
        if (end != text && std::isfinite(value)) {
            value = std::clamp(value, 0.0f, 2.0f);
            app->SetProjectedShadowAmbient(value);
            app->state.messageSeen = 1;
            SendDlgItemMessageW(GetParent(hWnd), panel::kGroundShadowSlider,
                               TBM_SETPOS, TRUE, static_cast<LPARAM>(value * 100.f));
        }
        sprintf_s(text, "%3.2f", app->ProjectedShadowAmbientIntensity());
        SetWindowTextA(hWnd, text);
        if (uMsg == WM_KEYDOWN) return 0;
    }
    if (uMsg == WM_CHAR && wParam == VK_RETURN) return 0;
    return CallWindowProcA(app->GroundShadowColorEditProc(), hWnd, uMsg, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Case 250 ("paste to another frame", F key) preconditions.  The command
// needs (1) frame data copied for the current mode - bone frames in model
// mode, accessory frames in display mode - and (2) a target to paste onto (a
// selected bone / a selected accessory).  Both misses used to end in a silent
// `break`, which is exactly the field report "the OK button does nothing":
// the confirmation was shown, the user pressed OK and no paste happened
// because there was nothing to paste.  Factored into a pure predicate so a
// regression test can pin the three outcomes independently of the dialog.
// ---------------------------------------------------------------------------
enum class PasteFrameGate {
    Ready,            // clipboard filled and a target selected
    NoClipboardData,  // nothing copied for this mode
    NoTarget,         // nothing selected to paste onto
};

PasteFrameGate PasteFrameGateOf(bool accessoryMode,
                                std::uint32_t copiedFrames,
                                bool targetSelected) {
    if (copiedFrames == 0)
        return PasteFrameGate::NoClipboardData;
    if (!targetSelected)
        return PasteFrameGate::NoTarget;
    return PasteFrameGate::Ready;
}

int ForcePasteMorphTarget(const MMDApp* app) {
    if (!app || app->state.optflag[0] != 0) return -1;
    const auto* raw = app->SelectedModel();
    if (!raw) return -1;
    const auto* model = mdl::Mdl(raw);
    if (!model->displayFrames || !model->morphs) return -1;
    int target = -1;
    for (unsigned i = 0; i < mikumikustudio::mdl::FacialFrameCount(*model); ++i) {
        const auto& row = model->displayFrames[i];
        if (!row.selected || mikumikustudio::mdl::FrameTargetIndex(row) >= model->morphCount ||
            model->morphs[mikumikustudio::mdl::FrameTargetIndex(row)].panel == mdl::MorphPanel::system) continue;
        if (target >= 0 && target != mikumikustudio::mdl::FrameTargetIndex(row)) return -2;
        target = mikumikustudio::mdl::FrameTargetIndex(row);
    }
    return target;
}

bool ForcePasteMorphKeys(MMDApp* app, int target) {
    if (!app || app->state.optflag[0] != 0 || app->PlaybackActive() || app->FrameStepPlayback()) return false;
    auto* model = app->SelectedModel();
    if (!model || !mdl::Morphs(model) || !mdl::MorphKeys(model) || target < 0 ||
        static_cast<unsigned>(target) >= mdl::Mdl(model)->morphCount ||
        mdl::Morphs(model)[target].panel == mdl::MorphPanel::system) return false;
    const auto count = app->ClipboardCounts().morphs;
    const auto* source = app->MorphClipboard();
    if (!count || !source || app->CurrentFrame() < 0) return false;
    for (unsigned i = 0; i < count; ++i)
        if (!std::isfinite(source[i].value) ||
            std::uint64_t(source[i].frame) + app->CurrentFrame() > INT_MAX) return false;
    auto* keys = mdl::MorphKeys(model);
    for (std::size_t i = 0; i < mdl::MorphKeyCapacity(keys); ++i) keys[i].allocated = 0;
    ResetMorphKeyCursor(model);
    for (unsigned i = 0; i < count; ++i)
        if (!RegisterMorphKeyAtIndex(model, target, source[i].frame + app->CurrentFrame(), source[i].value))
            return false;
    app->SceneModified() = 1;
    app->state.lastRegisteredFrame = (std::max)(app->state.lastRegisteredFrame, mdl::Mdl(model)->maxFrame);
    return true;
}

void RefreshForcePasteControls(MMDApp* app) {
    if (!app) return;
    const auto& counts = app->ClipboardCounts();
    const bool enabled = !app->PlaybackActive() && !app->FrameStepPlayback() &&
        (app->state.optflag[0] != 0 ? counts.accessories != 0 :
            (app->SelectedModel() && (counts.bones != 0 || counts.morphs != 0)));
    EnableWindow(GetDlgItem(app->MainWindow(), panel::kForcePasteButton), enabled);
    EnableMenuItem(GetMenu(app->MainWindow()), panel::kForcePasteButton,
                   enabled ? MF_ENABLED : MF_GRAYED);
}

void CmdFileMenu(MMDApp* app, HWND hwnd, std::uint16_t id, std::uint16_t notify) {
    (void)notify;
    switch (id) {
    // ------------------------------------------------------------------
    // 212 (0x0047E90A): screen-size dialog.  DialogBoxParamA template
    // 0x28D (EN) / 0x25F (JP), proc sub_40ECE0 which stores the typed
    // width/height into app+0xA08D4/0xA08D8 and returns 1 (OK) / 2
    // (cancel).  On OK the whole model/render chain is re-initialised.
    // ------------------------------------------------------------------
    case 212: {
        app->state.enterKeyState = 1;  // 0xBC
        const std::intptr_t result = UiDialogBoxParamA(
            static_cast<HINSTANCE>(app->HInstance()),  // this+0 hInstance
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x28D : 0x25F),
            MainHwnd(app), ScreenSizeDlgProc, 0);
        if (result == 2) {  // IDCANCEL
            break;
        }
        app->SceneModified() = 1;
        RefreshMainWindowViewport(app);                                 // model init
        if (app->state.aviBackgroundEnabled == 1) {
            AviBgOverlayRefresh(app);                     // AVI bg overlay
        }
        if (app->state.pictureBackgroundEnabled != 0) {
            PicBgOverlayRefresh(app);                     // picture bg overlay
        }
        LayoutViewportPanels(app);                                 // render ops
        InvalidateRect(MainHwnd(app), nullptr, FALSE);
        break;
    }

    // ------------------------------------------------------------------
    // 219 (0x0048817E): model-offset dialog.  DialogBoxParamA template
    // 0x28B (EN) / 0x258 (JP), proc sub_40EEF0 which stores three floats
    // into app+0xA08E4/0xA08E8/0xA08EC.  On OK every existing root-bone
    // frame of the active model gets the offset added to its stored
    // position (+0x1C/+0x20/+0x24); PanelPaint + SelectionReeval +
    // undo-record + dirty + undo-available flags follow.  The bone index
    // for a frame is the key's `previous` link field; frames whose bone is not a root
    // (parent != -1) are skipped; the parent chain is walked when the
    // frame counter exceeds the bone count.
    // ------------------------------------------------------------------
    case 219: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryEditBoundCenterOffset(app)) break;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        app->state.dialogFlags[6] = 1;
        app->state.enterKeyState = 1;
        const std::intptr_t result = UiDialogBoxParamA(
            static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x28B : 0x258),
            MainHwnd(app), ModelOffsetDlgProc, 0);
        if (result == 2) {  // IDCANCEL
            break;
        }
        unsigned char* model = ActiveModel(app);
        SnapshotSelectedKeysForUndo(model, app->state.currentFrame);
        std::int32_t frameIdx = 0;  // ebx: counts frames (incl. skipped)
        // Runtime pool capacity, resolved once for the whole sweep; the loop
        // body re-reads the active model, which does not change here.
        const std::size_t boneKeyCapacity = mdl::BoneKeyCapacity(*mdl::Mdl(model));
        for (std::size_t frameIdx = 0;
             frameIdx < boneKeyCapacity; ++frameIdx) {
            model = ActiveModel(app);
            mdl::BoneKey* const keys = mdl::BoneKeys(model);
            mdl::BoneKey& key = keys[frameIdx];
            if (key.allocated != 0) {
                const std::int32_t boneCount =
                    static_cast<std::int32_t>(mdl::Mdl(model)->boneCount);
                std::int32_t bone = static_cast<std::int32_t>(frameIdx);
                if (bone >= boneCount) {
                    do {
                        bone = static_cast<std::int32_t>(keys[bone].previous);
                    } while (bone >= boneCount);
                }
                const mdl::BoneRecord* const bones = mdl::Bones(model);
                // root bone only (parent == -1); 0x48824B tests the
                // RESOLVED bone (uVar22 after the previous-chain walk)
                if (bones[bone].parent == -1) {
                    key.position[0] += app->state.modelOffsetX;
                    key.position[1] += app->state.modelOffsetY;
                    key.position[2] += app->state.modelOffsetZ;
                }
            }
        }
        PanelPaint(app);      // 0x414610
        SelectionReeval(app); // 0x430510
        model = ActiveModel(app);
        SeekModelFrame(model, app->state.currentFrame,
                  app->PlaybackPhysicsMode());
        app->SceneModified() = 1;
        app->PhysicsResetPending() = 1;
        break;
    }

    // ------------------------------------------------------------------
    // 221 (0x0047FC97): projected ground-shadow toggle. Flips app+0x918 and
    // the 0xDD menu checkmark.
    // ------------------------------------------------------------------
    case 221: {
        app->state.dialogFlags[8] = 1;
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryToggleBoundProjectedShadowFlag(app, 0)) break;
#endif
        if (app->state.groundShadowEnabled != 0) {
            app->state.groundShadowEnabled = 0;
            CheckMenuItem(GetMenu(MainHwnd(app)), 0xDD, MF_UNCHECKED);
        } else {
            app->state.groundShadowEnabled = 1;
            CheckMenuItem(GetMenu(MainHwnd(app)), 0xDD, MF_CHECKED);
        }
        break;
    }

    // ------------------------------------------------------------------
    // 222 (0x0048835D): delete unused frames.  Clears the used flag of
    // every frame (bone +0x38 / morph +0x10 / acc +0x14), then walks the
    // per-bone/per-morph/per-accessory frame chains and marks a frame when
    // its transform (or frame number / IK-name list / camera records)
    // EQUALS both neighbours: each component test is
    //   flag=1; fucompp; test $0x44; jnp keep-1; flag=0
    // i.e. equal (C3 alone -> odd parity -> keep 1), unequal or unordered
    // (NaN -> 0); all 14 per-component flags AND to 1 only for exact
    // duplicates.  DeleteMarkedKeyframes then purges the marked frames and a MessageBox
    // reports the count.
    // ------------------------------------------------------------------
    case 222: {
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
#if !MMD_ORIGINAL_PROFILE
        std::uint32_t boundDeleted = 0; MmsResult boundResult = MMS_OK;
        if (plugins::TryDeleteUnusedBoundKeys(app, boundDeleted, boundResult)) {
            if (boundResult == MMS_OK) {
                app->state.enterKeyState = 1;
                char text[0x100];
                sprintf_s(text, sizeof text, app->EnglishUI() ? "%u point was deleted." : kFmtPointsDeletedJp, boundDeleted);
                LegacyUiMessageBoxA(MainHwnd(app), text, app->EnglishUI() ? "delete unused frame" : kCaptionDelUnusedJp, MB_TOPMOST);
            } else if (boundResult != MMS_E_BUSY) {
                const wchar_t* message[] = {L"不要フレームを削除できませんでした。データは変更されていません。",
                    L"Unused frames could not be deleted. No data was changed.", L"无法删除多余帧，数据未改变。"};
                MessageBoxW(MainHwnd(app), message[app->EnglishUI() <= 2 ? app->EnglishUI() : 1], L"MMS", MB_OK | MB_ICONERROR);
            }
            break;
        }
#endif
        app->state.dialogFlags[4] = 1;
        // clear the used flags of all three frame tables
        {
            unsigned char* m = ActiveModel(app);
            mdl::BoneKey* f = mdl::BoneKeys(m);
            const std::size_t boneKeyCapacity = mdl::BoneKeyCapacity(*mdl::Mdl(m));
            for (std::size_t i = 0; i < boneKeyCapacity; ++i)
                f[i].allocated = 0;
        }
        {
            unsigned char* m = ActiveModel(app);
            mdl::MorphKey* f = mdl::MorphKeys(m);
            const auto morphCapacity2 = mdl::MorphKeyCapacity(f);
            for (std::size_t i = 0; i < morphCapacity2; ++i)
                f[i].allocated = 0;
        }
        {
            unsigned char* m = ActiveModel(app);
            mdl::DisplayKey* f = mdl::DisplayKeys(m);
            for (std::size_t i = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(f)); i < poolCapacity; ++i)
                f[i].allocated = 0;
        }

        std::int32_t deleted = 0;  // var_A38

        // ---- bone frames ---------------------------------------------
        unsigned char* model = ActiveModel(app);
        const std::int32_t boneCount =
            static_cast<std::int32_t>(mdl::Mdl(model)->boneCount);
        // The original stores this counter in 16 bits while the bone count is 32 bits
        // (0x14004CB47 inc cx, 0x14004CB5E movzx eax, cx, 0x14004CB61
        // cmp eax, [rsi + 0x3110]), so a count above 65535 can never satisfy the bound;
        // the port deliberately widens the counter to 32 bits.
        // Defect B2-09.
        for (std::int32_t b = 0; b < boneCount; ++b) {
            model = ActiveModel(app);
            mikumikustudio::mdl::BoneRecord* boneFrames =
                mikumikustudio::mdl::Bones(model);
            const mdl::BoneType type = boneFrames[b].type;
            if (type == mdl::BoneType::InertTip ||
                type == mdl::BoneType::Effector) {
                continue;
            }
            auto* frames = mdl::BoneKeys(model);
            std::int32_t cur = frames[b].next;           // chain head
            if (cur == 0) {
                continue;
            }
            std::int32_t next = frames[cur].next;
            if (next == 0) {
                continue;
            }
            for (;;) {
                const std::int32_t prev = frames[cur].previous;
                const float curX = frames[cur].position[0];
                const float curY = frames[cur].position[1];
                const float curZ = frames[cur].position[2];
                const float curQx = frames[cur].rotation[0];
                const float curQy = frames[cur].rotation[1];
                const float curQz = frames[cur].rotation[2];
                const float curQw = frames[cur].rotation[3];
                const float pX = frames[prev].position[0];
                const float pY = frames[prev].position[1];
                const float pZ = frames[prev].position[2];
                const float pQx = frames[prev].rotation[0];
                const float pQy = frames[prev].rotation[1];
                const float pQz = frames[prev].rotation[2];
                const float pQw = frames[prev].rotation[3];
                const float nX = frames[next].position[0];
                const float nY = frames[next].position[1];
                const float nZ = frames[next].position[2];
                const float nQx = frames[next].rotation[0];
                const float nQy = frames[next].rotation[1];
                const float nQz = frames[next].rotation[2];
                const float nQw = frames[next].rotation[3];
                // 0x4884AB: equality per component (NaN -> false), all 14
                // flags ANDed (0x488660..0x4886a4).
                const bool all = (curX == pX) && (curY == pY) && (curZ == pZ) &&
                                 (curQx == pQx) && (curQy == pQy) &&
                                 (curQz == pQz) && (curQw == pQw) &&
                                 (curX == nX) && (curY == nY) && (curZ == nZ) &&
                                 (curQx == nQx) && (curQy == nQy) &&
                                 (curQz == nQz) && (curQw == nQw);
                const auto scale=bone_scale::Key(model, cur);
                const bool sameScale=scale.v==bone_scale::Key(model, prev).v && scale.v==bone_scale::Key(model, next).v;
                if (all && sameScale) {
                    ++deleted;
                    frames[cur].allocated = 1;
                }
                // advance the chain
                model = ActiveModel(app);
                frames = mdl::BoneKeys(model);
                cur = frames[cur].next;
                next = frames[cur].next;
                if (next == 0) {
                    break;
                }
            }
        }

        // ---- morph frames --------------------------------------------
        model = ActiveModel(app);
        const std::int32_t morphCount =
            static_cast<std::int32_t>(mdl::Mdl(model)->morphCount);
        // Counter widened for the same reason as the bone walk above: the original
        // code indexes the 32-bit morph count with 16 bits
        // (0x14004CB6D movzx r9d, r12w, 0x14004CC3D inc r9w, 0x14004CC54
        // cmp eax, [rcx + 0x310c]).
        // Defect B2-09.
        for (std::int32_t m = 0; m < morphCount; ++m) {
            model = ActiveModel(app);
            auto* frames = mdl::MorphKeys(model);
            std::int32_t cur = frames[m].next;
            if (cur == 0) {
                continue;
            }
            std::int32_t next = frames[cur].next;
            if (next == 0) {
                continue;
            }
            for (;;) {
                const std::int32_t prev = frames[cur].previous;
                // Same equality idiom as the bone walk (0x48862F area).
                const bool hit =
                    (frames[cur].value ==
                     frames[prev].value) &&
                    (frames[cur].value ==
                     frames[next].value);
                if (hit) {
                    ++deleted;
                    frames[cur].allocated = 1;
                }
                model = ActiveModel(app);
                frames = mdl::MorphKeys(model);
                cur = frames[cur].next;
                next = frames[cur].next;
                if (next == 0) {
                    break;
                }
            }
        }

        // ---- accessory / camera / light frames -----------------------
        // These are the model DisplayKey records (x86 0x1C-stride):
        // next/previous chain, visible byte, ikStates name list and
        // selectorStates camera records - accessed through the typed
        // record so the x64 layout (40-byte stride) stays correct.
        model = ActiveModel(app);
        mdl::DisplayKey* frames = mdl::DisplayKeys(model);
        std::int32_t cur = static_cast<std::int32_t>(frames->next);
        if (cur != 0) {
            std::int32_t next = static_cast<std::int32_t>(frames[cur].next);
            while (next != 0) {
                const std::int32_t prev =
                    static_cast<std::int32_t>(frames[cur].previous);
                const std::uint8_t typeByte = frames[cur].visible;
                const mdl::DisplayKey& fPrev = frames[prev];
                const mdl::DisplayKey& fNext = frames[next];
                if (fPrev.visible == typeByte && fNext.visible == typeByte) {
                    // IK name lists of the neighbours must match byte-exact
                    std::uint8_t nameOk = 1;
                    const std::int32_t ikCount = static_cast<std::int32_t>(
                        mdl::Mdl(model)->ikChainCount);
                    if (ikCount > 0) {
                        unsigned char* m2 = ActiveModel(app);  // re-derived
                        mdl::DisplayKey* f2 = mdl::DisplayKeys(m2);
                        const std::int32_t p1 =
                            static_cast<std::int32_t>(f2[cur].next);
                        const char* x1 = reinterpret_cast<const char*>(
                            mdl::IkStates(f2[p1]));
                        const std::int32_t p2 =
                            static_cast<std::int32_t>(f2[cur].previous);
                        const char* x2 = reinterpret_cast<const char*>(
                            mdl::IkStates(f2[p2]));
                        const char* y = reinterpret_cast<const char*>(
                            mdl::IkStates(f2[cur]));
                        for (std::int32_t k = 0; k < ikCount; ++k) {
                            if (x2[k] != y[k] || x1[k] != y[k]) {
                                nameOk = 0;
                                break;
                            }
                        }
                    }
                    if (nameOk != 0) {
                        // 8-byte camera records must match
                        const std::int32_t camCount = static_cast<std::int32_t>(
                            mdl::Mdl(model)->boneOrderCount);
                        const auto* currentStates = mdl::SelectorStates(frames[cur]);
                        const auto* previousStates = mdl::SelectorStates(fPrev);
                        const auto* nextStates = mdl::SelectorStates(fNext);
                        bool camOk = true;
                        for (std::int32_t j = 0; j < camCount; ++j) {
                            if (currentStates[j].modelIndex != previousStates[j].modelIndex ||
                                currentStates[j].boneIndex != previousStates[j].boneIndex ||
                                currentStates[j].modelIndex != nextStates[j].modelIndex ||
                                currentStates[j].boneIndex != nextStates[j].boneIndex) {
                                camOk = false;
                                break;
                            }
                        }
                        if (camOk) {
                            ++deleted;
                            frames[cur].allocated = 1;
                        }
                    }
                }
                // advance the chain
                model = ActiveModel(app);
                frames = mdl::DisplayKeys(model);
                cur = static_cast<std::int32_t>(frames[cur].next);
                next = static_cast<std::int32_t>(frames[cur].next);
            }
        }

        // ---- purge marked frames and report --------------------------
        DeleteMarkedKeyframes(app);                              // 0x4316B0
        app->state.enterKeyState = 1;
        char text[0x100];
        if (app->EnglishUI() != 0) {
            sprintf_s(text, 0x100, "%d point was deleted.", deleted);
            LegacyUiMessageBoxA(MainHwnd(app), text, "delete unused frame", MB_TOPMOST);
        } else {
            sprintf_s(text, 0x100, kFmtPointsDeletedJp, deleted);
            LegacyUiMessageBoxA(MainHwnd(app), text, kCaptionDelUnusedJp, MB_TOPMOST);
        }
        app->SceneModified() = 1;
        break;
    }

    // ------------------------------------------------------------------
    // 224 (0x00488AE8): load VSQ.  SetCurrentDirectoryW(exe dir), empty
    // file buffer (kFmt529688), OPENFILENAMEW: filter "vsq files(*.vsq)",
    // initial dir "UserFile\Vsq", defext "vsq", title "load vsq data"
    // (EN) / JP, Flags 0x1000; on OK LoadVsqFile(app, path) (VSQ load) and
    // dirty.  Owner = app+0xA0D38 when set, else the main window.
    // ------------------------------------------------------------------
    case 224: {
        SetCurrentDirectoryW(app->ExeDir());
        app->state.enterKeyState = 1;
        wchar_t path[0x100];
        swprintf_s(path, 0x100, kFmt529688, L"", L"");
        OPENFILENAMEW ofn;
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner =
            app->state.floatingWindow != 0
                ? reinterpret_cast<HWND>(app->state.floatingWindow)
                : MainHwnd(app);
        ofn.lpstrFilter = L"vsq files(*.vsq)\0*.vsq\0";
        ofn.lpstrFile = path;
        ofn.nMaxFile = 0x100;
        ofn.Flags = OFN_FILEMUSTEXIST;
        ofn.lpstrInitialDir = L"UserFile\\Vsq";
        ofn.lpstrDefExt = L"vsq";
        wchar_t fileTitle[0x100];
        ofn.nMaxFileTitle = 0x100;
        ofn.lpstrFileTitle = fileTitle;
        ofn.lpstrTitle = app->EnglishUI() != 0
                             ? L"load vsq data"          // 0x52FBF0
                             : L"vsq\x30C7\x30FC\x30BF\x8AAD\x8FBC";  // 0x52FBDC
        if (GetUiOpenFileNameW(&ofn)) {
            LoadVsqFile(app, path);                     // 0x435FE0 VSQ load
        }
        break;
    }

    // ------------------------------------------------------------------
    // 223 (0x00489C62): output AVI.  GetSaveFileNameW ("AVI files(*.avi)",
    // defext "avi", Flags 6, initial dir "UserFile" or DirUser when the
    // 0x12D menu gate is checked); dir-copy into DirUser + path-copy into
    // app+0x9EB90, then the AVI-out options dialog (sub_40F2F0, tpl 0x28E EN /
    // 0x260 JP) and Sub464760 / Sub45E820 depending on app+0xA0D61.
    // ------------------------------------------------------------------
    case 223: {
        recording_state::Guard choosing(app, recording_state::Operation::VideoOptions);
        if (!choosing) break;
        VideoExportOptions options{MainHwnd(app), app->SceneGeneration()};
        if (!options.Current(app)) break;
        app->state.dialogFlags[3] = 1;
        app->state.enterKeyState = 1;
        SetCurrentDirectoryW(app->ExeDir());
        if (!ChooseVideoDestination(app, options.owner, options.path) || !options.Current(app)) break;
        app->state.enterKeyState = 1;
        const std::intptr_t r = UiDialogBoxParamA(
            static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x28E : 0x260),
            options.owner, AviOutDlgProc, reinterpret_cast<LPARAM>(&options));
        if (r != IDOK || !options.Current(app) || !options.parameters) break;
        if (!recording_output_path::ProtectBackgroundVideo(options.owner, options.path,
                app->AviBackgroundPath(), app->EnglishUI())) break;
        const recording_output_path::Selection* approved = nullptr;
#if !MMD_ORIGINAL_PROFILE
        if (options.approved.path.empty()) break;
        approved = &options.approved;
#endif
        CopyPathW(app->AviOutputPath(), options.path);
        options.parameters->Apply(*app);
        if ((GetMenuState(GetMenu(MainHwnd(app)), 0x12D, 0) & 8) != 0) {
            wchar_t directory[kPathFieldCapacity]{};
            CopyDirPathW(app->DirUser(), ExtractDirFromPath(directory, app->AviOutputPath(), kPathFieldCapacity));
        }
        if (app->AviStereoOutput() != 0) {
            StartAviRecordFullscreen(app, approved);  // 0x464760
        } else {
            StartAviRecordWindow(app, approved);  // 0x45E820
        }
        break;
    }

    // ------------------------------------------------------------------
    // 225 (0x00488DDE): morph-frame cleanup.  DialogBoxParamA (sub_40F0B0,
    // tpl 0x28F EN / 0x267 JP) lets the user type a frame shift
    // (app+0xA08F4).  On OK every type-3 (lip) morph's frame chain is
    // walked: the first frame of the chain is the morph's own record, then
    // each successor; a frame is dropped (relinked out of the chain and its
    // record zeroed) while (frame0 + shift) <= 0, and the walk stops once
    // the shifted value turns positive; the chain tail ends the walk.
    // ------------------------------------------------------------------
    case 225: {
#if !MMD_ORIGINAL_PROFILE
        if(TryBoundMorphTool(app,plugins::NativeMorphTool::MouthShift))break;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        app->state.enterKeyState = 1;
        const std::intptr_t r = UiDialogBoxParamA(
            static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x28F : 0x267),
            MainHwnd(app), FrameShiftDlgProc, 0);
        if (r == 2) {  // IDCANCEL
            break;
        }
        unsigned char* model = ActiveModel(app);
        const std::int32_t morphCount =
            static_cast<std::int32_t>(mdl::Mdl(model)->morphCount);
        // The original keeps this counter in 16 bits against the 32-bit morph
        // count (0x14004D22E movzx r10d, r12w, 0x14004D480 inc r10w,
        // 0x14004D497 cmp r9d, [rsi + 0x310c]), so a count above 65535 never
        // satisfies the bound; the port deliberately widens it to 32 bits.
        // Defect B2-09.
        for (std::int32_t m = 0; m < morphCount; ++m) {
            model = ActiveModel(app);
            const mdl::MorphRecord* const morphs = mdl::Morphs(model);
            if (morphs[m].panel != mdl::MorphPanel::mouth) {
                continue;
            }
            auto* frames = mdl::MorphKeys(model);
            std::int32_t cur = frames[m].next;  // chain head
            if (cur == 0) {
                continue;
            }
            for (;;) {
                model = ActiveModel(app);
                frames = mdl::MorphKeys(model);
                const std::int32_t next = frames[cur].next;
                if (next != 0) {
                    if (cur == m) {  // self-loop edge (original 0x488F61)
                        cur = next;
                        continue;
                    }
                    std::int32_t v = frames[cur].frame +
                                     app->MorphFrameShift();
                    frames[cur].frame =
                        v;
                    if (v > 0) {
                        cur = frames[cur].next;
                        continue;  // stop dropping, keep walking
                    }
                    // drop cur: relink m's chain past it, zero its record
                    const std::int32_t oldNext =
                        frames[cur].next;
                    frames[m].next =
                        oldNext;
                    frames[cur].frame = 0;
                    frames[cur].next = 0;
                    frames[cur].previous = 0;
                    frames[cur].allocated = 0;
                    frames[cur].value = 0.0f;
                    cur = oldNext;
                    continue;
                }
                // chain tail reached
                if (cur == m) {
                    break;
                }
                std::int32_t v = frames[cur].frame +
                                 app->MorphFrameShift();
                frames[cur].frame = v;
                if (v > 0) {
                    break;
                }
                frames[m].next =
                    frames[cur].next;
                frames[cur].frame = 0;
                frames[cur].next = 0;
                frames[cur].previous = 0;
                frames[cur].allocated = 0;
                frames[cur].value = 0.0f;
                break;
            }
        }
        FramePurgeTail(app);
        break;
    }

    // ------------------------------------------------------------------
    // 226 (0x00488BD4): delete all lip frames.  Confirmation MessageBox
    // (EN "Trying to delete all lip frame...", JP) with MB_OKCANCEL +
    // MB_TOPMOST, then PurgeMorphFrames(app, 3) and the shared purge tail.
    // ------------------------------------------------------------------
    case 226: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryPurgeBoundMorphCategory(app, 3)) break;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        app->state.enterKeyState = 1;
        const int r = ShowUiMessage(app, MainHwnd(app), UiMessage::DeleteLipFrames,
                                    MB_OKCANCEL | MB_TOPMOST);
        if (r != IDOK) {
            break;
        }
        PurgeMorphFrames(app, 3);
        FramePurgeTail(app);
        break;
    }

    // ------------------------------------------------------------------
    // 227 (0x0048944B): randomly register blinking.  Searches the morph
    // table for the 9-byte "まばたき" name; without it an error MessageBox
    // is shown.  Otherwise the blink dialog (sub_40F1E0, tpl 0x290 EN /
    // 0x269 JP) supplies the frame range app+0xA08F8..0xA08FC; for each
    // random step q = rand()*230/32768 a blink sequence of 4 keyframes
    // (value 0/1/1/0 at frame, +2, +3, +6) is registered on the blink
    // morph via RegisterMorphKeyCurrent, using the app+0x9EB7F blink-phase byte.
    // ------------------------------------------------------------------
    case 227: {
#if !MMD_ORIGINAL_PROFILE
        if(TryBoundMorphTool(app,plugins::NativeMorphTool::RandomBlink))break;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        unsigned char* model = ActiveModel(app);
        const std::int32_t morphCount =
            static_cast<std::int32_t>(mdl::Mdl(model)->morphCount);
        std::int32_t blinkMorph = -1;  // ebx = (uint16) search index
        if (morphCount > 0) {
            const mdl::MorphRecord* const morphs = mdl::Morphs(model);
            // The original compares a 16-bit index against the 32-bit
            // morph count (0x14004D96B movzx edx, r12w; 0x14004D9BE inc dx;
            // 0x14004D9C1 movzx eax, dx; 0x14004D9C4 cmp eax, r8d), so a
            // count above 65535 never terminates; the port deliberately widens
            // the index to 32 bits.
            // Defect B2-09.
            for (std::int32_t m = 0; m < morphCount; ++m) {
                if (memcmp(morphs[m].name, kNameMabataki, 9) == 0) {
                    blinkMorph = m;
                    break;
                }
            }
        }
        if (blinkMorph < 0) {
            app->state.enterKeyState = 1;
            LegacyUiMessageBoxA(
                MainHwnd(app),
                app->EnglishUI() != 0
                    ? "You cannot register blinking because this model has "
                      "not facial motion of 'blink'."
                    : kMsgNoBlinkMorphJp,
                app->EnglishUI() != 0 ? "randomly register blinking"
                                      : kCaptionRegBlinkJp,
                MB_TOPMOST);
            break;
        }
        app->state.enterKeyState = 1;
        const std::intptr_t r = UiDialogBoxParamA(
            static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x290 : 0x269),
            MainHwnd(app), BlinkRegisterDlgProc, 0);
        if (r == 2) {  // IDCANCEL
            break;
        }
        std::int32_t frame = app->BlinkStartFrame();
        std::int32_t count = 0;
        while (frame < app->BlinkEndFrame()) {
            const std::int32_t q = (rand() * 230) / 32768;  // 0xE6 / 2^15
            const std::int8_t phase = static_cast<std::int8_t>(app->state.blinkPhase);
            bool registerKeys = false;
            if (q < 90 && phase <= 0) {
                frame += 7;
                app->state.blinkPhase = 3;
                registerKeys = true;
            } else if (q > 50) {
                frame += q;
                app->state.blinkPhase =
                    static_cast<std::uint8_t>(phase - 1);
                registerKeys = true;
            }
            if (registerKeys) {
                model = ActiveModel(app);
                mdl::Morphs(model)[blinkMorph].value = 0.0f;
                RegisterMorphKeyCurrent(model, blinkMorph, frame);
                model = ActiveModel(app);
                mdl::Morphs(model)[blinkMorph].value = 1.0f;
                RegisterMorphKeyCurrent(model, blinkMorph, frame + 2);
                model = ActiveModel(app);
                mdl::Morphs(model)[blinkMorph].value = 1.0f;
                RegisterMorphKeyCurrent(model, blinkMorph, frame + 3);
                model = ActiveModel(app);
                mdl::Morphs(model)[blinkMorph].value = 0.0f;
                RegisterMorphKeyCurrent(model, blinkMorph, frame + 6);
                ++count;
            }
        }
        model = ActiveModel(app);
        const std::uint32_t frameCount = mdl::Mdl(model)->maxFrame;
        if (app->state.lastRegisteredFrame < frameCount) {
            app->state.lastRegisteredFrame = frameCount;
        }
        app->state.enterKeyState = 1;
        char text[0x100];
        if (app->EnglishUI() != 0) {
            sprintf_s(text, 0x100, "%d blinking is registerd", count);
            LegacyUiMessageBoxA(MainHwnd(app), text, "register blinking", MB_TOPMOST);
        } else {
            sprintf_s(text, 0x100, kFmtBlinksAddedJp, count);
            LegacyUiMessageBoxA(MainHwnd(app), text, kCaptionBlinkCntJp, MB_TOPMOST);
        }
        app->SceneModified() = 1;
        break;
    }

    // ------------------------------------------------------------------
    // 228 (0x004890A7): delete all eyes frames - PurgeMorphFrames(app, 2).
    // ------------------------------------------------------------------
    case 228: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryPurgeBoundMorphCategory(app, 2)) break;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        app->state.enterKeyState = 1;
        const int r = ShowUiMessage(app, MainHwnd(app), UiMessage::DeleteEyeFrames,
                                    MB_OKCANCEL | MB_TOPMOST);
        if (r != IDOK) {
            break;
        }
        PurgeMorphFrames(app, 2);
        FramePurgeTail(app);
        break;
    }

    // ------------------------------------------------------------------
    // 250 (0x00485387): paste to difference flame (0xFA).  Confirmation
    // MessageBox (accessary or bone variant by app+0x2F8), then either
    // the accessary paste (clear the four frame-table selections + the
    // 255 accessory tables, replay app+0x9DA44 records of app+0x370
    // (0x34 stride) through Sub414110, refresh chain) or the bone paste
    // (paste counter model+0x31B4 wrap at 0x1E, 28-byte-stride undo
    // records at model+0x26EC/0x26F8/0x26FC/0x2700, per-bone 0x24 records
    // with pos/quat/frame-flag snapshots, model+0x3904 clear, ResetBoneKeyCursor,
    // replay of app+0x9DA28 records of app+0x354 (0x54 stride) through
    // RegisterBoneKey, undo-available flag).
    // ------------------------------------------------------------------
    case 250: {
        if (app->PlaybackActive() || app->FrameStepPlayback()) break;
        app->state.dialogFlags[15] = 1;
        const std::uint8_t opt = app->state.optflag[0];
        const bool isAcc = opt != 0;
        // Explain empty clipboard data before requesting a paste confirmation.
        const auto& clipboardCounts = app->ClipboardCounts();
        const int morphTarget = ForcePasteMorphTarget(app);
        if (!isAcc && (morphTarget != -1 || (clipboardCounts.morphs && !clipboardCounts.bones))) {
            const UINT topmost = app->state.floatingWindow ? MB_TOPMOST : 0;
            if (!clipboardCounts.morphs || !app->MorphClipboard()) {
                ShowUiMessage(app, hwnd, UiMessage::NoMorphClipboard, MB_OK | topmost);
            } else if (morphTarget < 0) {
                ShowUiMessage(app, hwnd, UiMessage::SelectMorph, MB_OK | topmost);
            } else {
#if !MMD_ORIGINAL_PROFILE
                if (plugins::TryForcePasteTimelineKeys(*app, hwnd, plugins::ForcePasteKind::Morph,
                    morphTarget, MB_OKCANCEL | topmost)) break;
#endif
                if (ShowUiMessage(app, hwnd, UiMessage::PasteMorph, MB_OKCANCEL | topmost) == IDOK &&
                    ForcePasteMorphKeys(app, morphTarget)) {
                    SeekModelFrame(ActiveModel(app), app->CurrentFrame(), app->PlaybackPhysicsMode());
                    curve_host::NotifyModelRegistered(app, true);
                    PanelPaint(app);
                    SelectionReeval(app);
                    PostLanguageSweep(app);
                    PostLanguageSweep2(app);
                }
            }
            break;
        }
        // Target: the selected bone (model mode) / a selected accessory slot
        // (display mode) - the same test the two "please select" boxes use.
        const bool targetSelected =
            isAcc ? (app->AccessorySlot(app->SelectedObjectSlot()) != nullptr)
                  : (ActiveModel(app) != nullptr &&
                     mdl::Mdl(ActiveModel(app))->selectedBone != -1);
        const std::uint32_t copiedFrames =
            isAcc ? clipboardCounts.accessories : clipboardCounts.bones;
        if (PasteFrameGateOf(isAcc, copiedFrames, targetSelected) ==
            PasteFrameGate::NoClipboardData) {
            ShowUiMessage(app, MainHwnd(app),
                          isAcc ? UiMessage::NoAccessoryClipboard : UiMessage::NoBoneClipboard,
                          app->state.floatingWindow != 0 ? MB_TOPMOST : MB_OK);
            break;
        }
        const std::uint32_t flags =
            app->state.floatingWindow != 0 ? (MB_OKCANCEL | MB_TOPMOST) : MB_OKCANCEL;
#if !MMD_ORIGINAL_PROFILE
        if (targetSelected && plugins::TryForcePasteTimelineKeys(*app, MainHwnd(app),
            isAcc ? plugins::ForcePasteKind::Accessory : plugins::ForcePasteKind::Bone,
            isAcc ? -1 : mdl::Mdl(ActiveModel(app))->selectedBone, flags)) break;
#endif
        if (ShowUiMessage(app, MainHwnd(app),
                          isAcc ? UiMessage::PasteAccessory : UiMessage::PasteBone, flags) != IDOK) {
            break;
        }
        if (!isAcc) {
            // ---------------- bone paste (0x485677) ----------------
            unsigned char* model = ActiveModel(app);
            if (!targetSelected) {
                ShowUiMessage(app, MainHwnd(app), UiMessage::SelectBone,
                              app->state.floatingWindow != 0 ? MB_TOPMOST : MB_OK);
                break;
            }
            app->SceneModified() = 1;
            {
                model = ActiveModel(app);
                mdl::BoneKey* f = mdl::BoneKeys(model);
                const std::size_t boneKeyCapacity =
                    mdl::BoneKeyCapacity(*mdl::Mdl(model));
                for (std::size_t i = 0; i < boneKeyCapacity; ++i)
                    f[i].allocated = 0;
            }
            {
                model = ActiveModel(app);
                mdl::MorphKey* f = mdl::MorphKeys(model);
                const auto morphCapacity3 = mdl::MorphKeyCapacity(f);
                for (std::size_t i = 0; i < morphCapacity3; ++i)
                    f[i].allocated = 0;
            }
            {
                model = ActiveModel(app);
                mdl::DisplayKey* f = mdl::DisplayKeys(model);
                for (std::size_t i = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(f)); i < poolCapacity; ++i)
                    f[i].allocated = 0;
            }
            EnableWindow(GetDlgItem(MainHwnd(app), panel::kUndoButton), TRUE);
            EnableWindow(GetDlgItem(MainHwnd(app), panel::kRedoButton), FALSE);
            model = ActiveModel(app);
            mdl::Mdl(model)->undoDirty = 1;
            mdl::Mdl(model)->redoDirty = 0;
            std::int32_t idx =
                static_cast<std::int32_t>(mdl::Mdl(model)->undoState[0]);
            ++idx;
            if (idx >= 0x1E) {
                idx = 0;
            }
            mdl::Mdl(model)->undoState[0] = static_cast<std::uint32_t>(idx);
            mdl::Mdl(model)->undoState[1] = static_cast<std::uint32_t>(idx);
            legacy_undo::MarkPublished(*mdl::Mdl(model));
            bone_scale::CaptureUndo(model);
            mdl::UndoRecord& undo =
                mdl::Mdl(model)->undoRings[0].slots[idx];
            undo.operation = 2;
            undo.frame = app->state.currentFrame;
            if (undo.bonePose != nullptr) {
                undo_storage::Free(undo.bonePose);
                undo.bonePose = nullptr;
            }
            const std::int32_t boneCount =
                static_cast<std::int32_t>(mdl::Mdl(model)->boneCount);
            auto* blob = static_cast<mdl::BonePoseSnapshot*>(
                undo_storage::Allocate(MulOrMax(static_cast<std::uint32_t>(boneCount),
                                        sizeof(mdl::BonePoseSnapshot))));
            if (blob != nullptr) {
                ConstructArrayElements(blob, sizeof(mdl::BonePoseSnapshot),
                                       static_cast<std::uint32_t>(boneCount),
                                       &IdentityCtor);
            }
            undo.bonePose = blob;
            memset(blob, 0, static_cast<std::size_t>(boneCount) *
                                sizeof(mdl::BonePoseSnapshot));
            model = ActiveModel(app);
            const mdl::ModelRecord* const record = mdl::Mdl(model);
            const unsigned char* const physicsState = record->bonePhysicsState;
            const mdl::BoneRecord* const bones = mdl::Bones(model);
            for (std::int32_t i = 0; i < boneCount; ++i) {
                mdl::BonePoseSnapshot& rec = blob[i];
                rec.boneIndex = i;
                memcpy(rec.position, bones[i].trans, sizeof rec.position);
                memcpy(rec.rotation, bones[i].rotQuat, sizeof rec.rotation);
                rec.physicsDisabled = physicsState[i];
            }
            model = ActiveModel(app);
            undo.dirty = 0;
            if (undo.auxiliaryPose != nullptr) {
                undo_storage::Free(undo.auxiliaryPose);
                undo.auxiliaryPose = nullptr;
            }
            const std::int32_t recCount = static_cast<std::int32_t>(
                app->ClipboardCounts().bones);
            unsigned char* blob2 = static_cast<unsigned char*>(
                undo_storage::Allocate(MulOrMax(static_cast<std::uint32_t>(3 * recCount),
                                        0x40u)));
            if (blob2 != nullptr) {
                ConstructArrayElements(blob2, 0x40,
                                       static_cast<std::uint32_t>(3 * recCount),
                                       &IdentityCtor);
            }
            model = ActiveModel(app);
            undo.auxiliaryPose = blob2;
            memset(blob2, 0, static_cast<std::size_t>(3 * recCount) * sizeof(mdl::BoneKeySnapshot));
            mdl::BoneKeyVisitClear(*mdl::Mdl(model));
            ResetBoneKeyCursor(model);
            if (recCount > 0) {
                for (std::int32_t j = 0; j < recCount; ++j) {
                    const mdl::BoneClipboardRecord* src =
                        app->BoneClipboard() + j;
                    unsigned char stackRec[0x54];
                    memcpy(stackRec, src, 0x54);
                    model = ActiveModel(app);
                    bone_scale::Registration scaleRegistration(
                        bone_scale::Clipboard(app, j, false),
                        bone_scale::ClipboardCurve(app, j, false));
                    if (!RegisterBoneKey(model, stackRec,
                                   app->state.currentFrame,
                                   1)) {
                        break;
                    }
                }
            }
            PanelPaint(app);
            SelectionReeval(app);
            model = ActiveModel(app);
            SeekModelFrame(model, app->state.currentFrame,
                      app->PlaybackPhysicsMode());
            app->PhysicsResetPending() = 1;
            break;
        }
        // ---------------- accessary paste (0x4854B5) ----------------
        const std::uint8_t slotIdx = app->SelectedObjectSlot();
        if (!targetSelected) {
            ShowUiMessage(app, MainHwnd(app), UiMessage::SelectAccessory,
                          app->state.floatingWindow != 0 ? MB_TOPMOST : MB_OK);
            break;
        }
        app->SceneModified() = 1;
        ClearGlobalFrameSelection(app);
        const std::int32_t accCount = static_cast<std::int32_t>(
            app->ClipboardCounts().accessories);
        for (std::int32_t i = 0; i < accCount; ++i) {
            const mdl::AccessoryClipboardKey* src =
                app->AccessoryClipboard() + i;
            unsigned char stackRec[0x34];
            memcpy(stackRec, src, 0x34);
            if (!PasteAccessoryKeyRecord(app, stackRec, 1)) {
                break;
            }
        }
        PanelPaint(app);
        SelectionReeval(app);
        ReloadModels(app);
        RefreshLightPanel(app);
        RefreshSelfShadowPanel(app);
        ApplyGravityTrack(app);
        for (std::int32_t i = 0; i < 0xFF; ++i) {
            if (app->AccessorySlot(i) != nullptr) {
                ApplyAccessoryTrack(app, i);
            }
        }
        SyncAccessoryEditPanel(app);
        break;
    }

    // ------------------------------------------------------------------
    // 229 (0x0048B4DF): clear all frames (0xE5).  Gate app+0x2F8; dirty;
    // the used flags of every bone/morph/accessory frame record are
    // cleared (bone +0x38 0x3C-stride over the pool's runtime capacity
    // bytes, morph +0x10 0x14-stride
    // 0x61A80, acc +0x14 0x1C-stride 0x6D60); then, while the morph count
    // (model+0x2D80) is positive, each morph gets a frame-0 keyframe at
    // the current frame (RegisterMorphKeyCurrent, model re-derived per step, 16-bit
    // counter) and the app+0x9E16C frame-count watermark is bumped to
    // model+0x31B0; finally the undo record (SeekModelFrame), PanelPaint,
    // SelectionReeval and dirty again.  (0x48B5A0..0x48B61F; the range
    // beyond belongs to the out-of-scope 282..287 cases.)
    // ------------------------------------------------------------------
    case 229: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryRegisterAllBoundMorphs(app)) break;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        auto* const active = ActiveModel(app);
        if (!active || !mdl::Mdl(active)->morphs ||
            mdl::Mdl(active)->morphCount <= (mdl::Mdl(active)->physicsMode == 2 ? 0u : 1u)) break;
        if (app->CurrentFrame() >= 0 && !BeginModelFramePasteUndo(active, app->CurrentFrame(), 0, true, false)) break;
        app->SceneModified() = 1;
        {
            unsigned char* m = ActiveModel(app);
            mdl::BoneKey* f = mdl::BoneKeys(m);
            const std::size_t boneKeyCapacity = mdl::BoneKeyCapacity(*mdl::Mdl(m));
            for (std::size_t i = 0; i < boneKeyCapacity; ++i)
                f[i].allocated = 0;
        }
        {
            unsigned char* m = ActiveModel(app);
            mdl::MorphKey* f = mdl::MorphKeys(m);
            const auto morphCapacity4 = mdl::MorphKeyCapacity(f);
            for (std::size_t i = 0; i < morphCapacity4; ++i)
                f[i].allocated = 0;
        }
        {
            unsigned char* m = ActiveModel(app);
            mdl::DisplayKey* f = mdl::DisplayKeys(m);
            for (std::size_t i = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(f)); i < poolCapacity; ++i)
                f[i].allocated = 0;
        }
        unsigned char* model = ActiveModel(app);
        const std::int32_t morphCount =
            static_cast<std::int32_t>(mdl::Mdl(model)->morphCount);
        if (morphCount > 0) {
            // The original keeps this counter in 16 bits against the 32-bit
            // morph count (0x14004FF01 inc r12w, 0x14004FF14 movzx eax, r12w,
            // 0x14004FF18 cmp eax, [rcx + 0x310c]), so a count above 65535
            // never satisfies the bound; the port deliberately widens it to
            // 32 bits.
            // Defect B2-09.
            for (std::int32_t m = 0; m < morphCount; ++m) {
                model = ActiveModel(app);
                RegisterMorphKeyCurrent(model, m, app->state.currentFrame);
                model = ActiveModel(app);
                const std::uint32_t frameCount = mdl::Mdl(model)->maxFrame;
                if (app->state.lastRegisteredFrame < frameCount) {
                    app->state.lastRegisteredFrame = frameCount;
                }
            }
        }
        model = ActiveModel(app);
        SeekModelFrame(model, app->state.currentFrame,
                  app->PlaybackPhysicsMode());
        PanelPaint(app);      // 0x414610
        SelectionReeval(app); // 0x430510
        app->SceneModified() = 1;
        break;
    }

    // ------------------------------------------------------------------
    // 230 (0x0048DACB): reset morph weights (0xE6).  Gate app+0x2F8; when
    // the morph table (model+0x26C4) exists and the morph count
    // (model+0x2D80) is positive, every morph's weight float (+0x30,
    // 0x88 stride) is zeroed (model re-derived per step); then the panel
    // morph controls reset: the four weight edits 0x1FA/0x1FF/0x204/0x209
    // get "0.00000" and the four sliders 0x1F9/0x1FE/0x203/0x208 get
    // position 0 (TBM_SETPOS redraw, lParam 0).  No dirty flag, no
    // repaint - the case ends here (0x48DACB..0x48DBFA).
    // ------------------------------------------------------------------
    case 230: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryResetBoundMorphs(app)) return;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        unsigned char* model = ActiveModel(app);
        const std::int32_t morphCount =
            static_cast<std::int32_t>(mdl::Mdl(model)->morphCount);
        if (mdl::Morphs(model) != nullptr && morphCount > 0) {
            for (std::int32_t i = 0; i < morphCount; ++i) {
                model = ActiveModel(app);
                mdl::Morphs(model)[i].value = 0.0f;
            }
        }
        const HWND main = MainHwnd(app);
        SetWindowTextA(GetDlgItem(main, panel::kMorphEdit0), "0.00000");
        SetWindowTextA(GetDlgItem(main, panel::kMorphEdit1), "0.00000");
        SetWindowTextA(GetDlgItem(main, panel::kMorphEdit2), "0.00000");
        SetWindowTextA(GetDlgItem(main, panel::kMorphEdit3), "0.00000");
        SendMessageA(GetDlgItem(main, panel::kMorphSlider0), TBM_SETPOS, 1, 0);
        SendMessageA(GetDlgItem(main, panel::kMorphSlider1), TBM_SETPOS, 1, 0);
        SendMessageA(GetDlgItem(main, panel::kMorphSlider2), TBM_SETPOS, 1, 0);
        SendMessageA(GetDlgItem(main, panel::kMorphSlider3), TBM_SETPOS, 1, 0);
        break;
    }

    // ------------------------------------------------------------------
    // 231 (0x00489279): delete all eyebrow frames -
    // PurgeMorphFrames(app, 1).
    // ------------------------------------------------------------------
    case 231: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryPurgeBoundMorphCategory(app, 1)) break;
#endif
        if (app->state.optflag[0] != 0) {  // 0x2F8
            break;
        }
        app->state.enterKeyState = 1;
        const int r = ShowUiMessage(app, MainHwnd(app), UiMessage::DeleteBrowFrames,
                                    MB_OKCANCEL | MB_TOPMOST);
        if (r != IDOK) {
            break;
        }
        PurgeMorphFrames(app, 1);
        FramePurgeTail(app);
        break;
    }

    // ------------------------------------------------------------------
    // 233 (0x004873DB): accessory-bone display toggle.  app+0x9E428 byte
    // + menu checkmark on 0xE9; enabling is gated on app+0x9E42C != 0.
    // ------------------------------------------------------------------
    // ------------------------------------------------------------------
    // 247 (0x00489E10): camera/light tracking toggle. app+0x9ED98 byte + 0xF7 menu
    // checkmark + the 0x217 checkbox (BM_SETCHECK); on enable the camera
    // floats app+0x308/0x30C are cleared and the reload chain runs
    // (ReloadModels, RefreshLightPanel, RefreshSelfShadowPanel, ApplyGravityTrack, per-accessory
    // ApplyAccessoryTrack, SyncAccessoryEditPanel, then PostModelReload when app+0x2F8 is clear;
    // the off path additionally gates on app+0xA0430 == slot index),
    // finishing with PostViewRefresh + PostLanguageSweep2.
    // ------------------------------------------------------------------
    case 247: {
        app->state.dialogFlags[2] = 1;
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TrySetBoundCameraFollow(app, app->state.followCameraEnabled == 0)) break;
#endif
        // Match the checkbox: enable restores the camera, disable carries its
        // view into the model editor across the pivot change.
        float focusOld[3] = {0.0f, 0.0f, 0.0f};
        ResolveFrameFocus(app, static_cast<int>(app->CameraReferenceMode()),
                          focusOld);
        if (app->state.followCameraEnabled == 0) {
            // ---- enable tracking ----
            app->state.followCameraEnabled = 1;
            CheckMenuItem(GetMenu(MainHwnd(app)), 0xF7, MF_CHECKED);
            SendMessageA(GetDlgItem(MainHwnd(app), panel::kFollowCameraCheckbox), BM_SETCHECK,
                         1, 0);
            ReloadModels(app);                             // 0x42E640
            RefreshLightPanel(app);                                // 0x411070
            RefreshSelfShadowPanel(app);                                // 0x411B90
            ApplyGravityTrack(app);                                // 0x412330
            for (std::int32_t i = 0; i < 0xFF; ++i) {
                if (app->AccessorySlot(i) != nullptr) {
                    ApplyAccessoryTrack(app, i);                     // 0x413120
                }
            }
            SyncAccessoryEditPanel(app);                                // 0x4134E0
            if (app->PlaybackActive() != 0) {
                InitPlaybackGlobalTracks(app, playback_timing::TimelineFrame(app->PlaybackCursorSeconds()));
            }
            ApplyCurrentCameraView(app);
            // 0x489F4F/0x489F56: the shared tail is executed for both branches.
            PostViewRefresh(app);                          // 0x40D130
            PostLanguageSweep2(app);                       // 0x40D070
        } else {
            // ---- disable tracking ----
            app->state.followCameraEnabled = 0;
            CheckMenuItem(GetMenu(MainHwnd(app)), 0xF7, MF_UNCHECKED);
            SendMessageA(GetDlgItem(MainHwnd(app), panel::kFollowCameraCheckbox), BM_SETCHECK,
                         0, 0);
            // This branch does not rewrite the eye below, so keeping it here
            // suffices to keep the picture still.
            {
                float focusNew[3] = {0.0f, 0.0f, 0.0f};
                ResolveFrameFocus(app,
                                  static_cast<int>(app->CameraReferenceMode()),
                                  focusNew);
                CarryEyeForFocusChange(app, focusOld, focusNew);
            }
            if (app->state.optflag[0] != 0) {  // 0x2F8
                PostViewRefresh(app);                      // 0x40D130
                PostLanguageSweep2(app);                   // 0x40D070
                break;
            }
            const std::int32_t cam = app->CameraParentModel();
            if (cam != app->SelectedModelSlot() ||
                cam < 0) {
                PostViewRefresh(app);
                PostLanguageSweep2(app);
                break;
            }
            app->CameraAttachmentTransformSuppressed() = 0;
            PostModelReload(app);                          // 0x41A650
            PostViewRefresh(app);                          // 0x40D130
            PostLanguageSweep2(app);                       // 0x40D070
        }
        break;
    }

    // ------------------------------------------------------------------
    // 232 (0x00487266): load background picture.  GetOpenFileNameW with
    // the multi-part picture filter (EN "All Picture files" / JP "全ての
    // 対応フォーマット", 8 extensions, defext "bmp"), initial dir
    // "UserFile\BackGround" or DirBg when the 0x12D menu gate is checked;
    // dir-copy into DirBg + path-copy into app+0x9E448, then
    // LoadBackgroundPicture (was Sub4337A0) and the dirty flag.
    // ------------------------------------------------------------------
    case 232: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryPickBoundPicture(app)) break;
#endif
        app->state.enterKeyState = 1;
        SetCurrentDirectoryW(app->ExeDir());
        wchar_t path[0x100];
        swprintf_s(path, 0x100, kFmt529688, L"", L"");
        OPENFILENAMEW ofn;
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner =
            app->state.floatingWindow != 0
                ? reinterpret_cast<HWND>(app->state.floatingWindow)
                : MainHwnd(app);
        if (app->EnglishUI() != 0) {
            ofn.lpstrFilter =
                L"All Picture files\0*.bmp;*.jpg;*.png;*.tga;*.dds;*.dib;"
                L"*.pfm;*.hdr\0"
                L"Bmp files(*.bmp)\0*.bmp\0"
                L"Jpeg files(*.jpg)\0*.jpg\0"
                L"Png files(*.png)\0*.png\0"
                L"Tga files(*.tga)\0*.tga\0"
                L"Dds files(*.dds)\0*.dds\0"
                L"DIB files(*.dib)\0*.dib\0"
                L"pfm files(*.pfm)\0*.pfm\0"
                L"HDR files(*.hdr)\0*.hdr\0\0";
        } else {
            ofn.lpstrFilter =
                L"\x5168\x3066\x306E\x5BFE\x5FDC\x30D5\x30A9\x30FC\x30DE"
                L"\x30C3\x30C8\0*.bmp;*.jpg;*.png;*.tga;*.dds;*.dib;*.pfm;"
                L"*.hdr\0"
                L"Bmp files(*.bmp)\0*.bmp\0"
                L"Jpeg files(*.jpg)\0*.jpg\0"
                L"Png files(*.png)\0*.png\0"
                L"Tga files(*.tga)\0*.tga\0"
                L"Dds files(*.dds)\0*.dds\0"
                L"DIB files(*.dib)\0*.dib\0"
                L"pfm files(*.pfm)\0*.pfm\0"
                L"HDR files(*.hdr)\0*.hdr\0\0";
        }
        ofn.lpstrFile = path;
        ofn.nMaxFile = 0x100;
        ofn.Flags = OFN_FILEMUSTEXIST;
        if ((GetMenuState(GetMenu(MainHwnd(app)), 0x12D, 0) & 8) != 0) {
            ofn.lpstrInitialDir = app->DirBg();           // 0xA3C50
        } else {
            ofn.lpstrInitialDir = L"UserFile\\BackGround";
        }
        ofn.lpstrDefExt = L"bmp";
        wchar_t fileTitle[0x100];
        ofn.nMaxFileTitle = 0x100;
        ofn.lpstrFileTitle = fileTitle;
        ofn.lpstrTitle = app->EnglishUI() != 0
                             ? L"load picture data"       // 0x530140
                             : L"\x80CC\x666F\x753B\x50CF"  // 背景画像
                               L"\x30C7\x30FC\x30BF\x8AAD\x8FBC";  // データ読込
        if (!GetUiOpenFileNameW(&ofn)) {
            break;
        }
        if ((GetMenuState(GetMenu(MainHwnd(app)), 0x12D, 0) & 8) != 0) {
            wchar_t* dir = ExtractDirFromPath(
                app->PathWorkspace().projectDirectory, path, kPathFieldCapacity);
            CopyDirPathW(app->DirBg(), dir);                 // 0x42AE20
        }
#if MMD_ORIGINAL_PROFILE
        CopyPathW(app->state.pictureBackgroundPath, path);
        LoadBackgroundPicture(app);
        app->SceneModified() = 1;
#else
        (void)TryReplaceBackgroundPicture(app, path);
#endif
        break;
    }

    case 233: {
#if !MMD_ORIGINAL_PROFILE
        if (plugins::TryToggleBoundPicture(app)) break;
#endif
        app->state.dialogFlags[12] = 1;
        if (app->state.pictureBackgroundEnabled != 0) {
            app->state.pictureBackgroundEnabled = 0;
            CheckMenuItem(GetMenu(MainHwnd(app)), 0xE9, MF_UNCHECKED);
            break;
        }
        if (app->PictureBackgroundTexture() == 0) {
            break;
        }
        app->state.pictureBackgroundEnabled = 1;
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xE9, MF_CHECKED);
        break;
    }

    // ------------------------------------------------------------------
    // 234 / 235 / 236: select a fixed display FPS cap.
    // ------------------------------------------------------------------
    case 234:
    case 235:
    case 236: {
        constexpr float limits[] = {1000.f, 30.f, 60.f};
        app->state.fpsLimit = limits[id - 234];
        app->PlaybackTiming().displayFollowsPlaybackFps = false;
        playback_timing_ui::RefreshMenu(app);
        break;
    }

    // ------------------------------------------------------------------
    // 242 (0x0048811D): camera-frame multiply dialog.  NOTE the gate is
    // inverted: it only opens when app+0x2F8 (kByteOptflag0) is NON-zero.
    // DialogBoxParamA with proc sub_44D2D0, template 0x291 (EN) / 0x26F
    // (JP); the result is discarded.
    // ------------------------------------------------------------------
    case 242: {
        app->state.dialogFlags[7] = 1;
        if (app->state.optflag[0] == 0) {  // 0x2F8
            break;
        }
#if !MMD_ORIGINAL_PROFILE
        if (auto* bound = plugins::BoundNativePoseHistory(app);
            auto* history = bound ? bound : plugins::NativeHistory(app)) {
            static bool dialogActive = false;
            if (dialogActive) break;
            const auto result = plugins::Boundary([&]() -> MmsResult {
                plugins::NativeCameraMultiplyPlan plan;
                if (auto status = plan.Begin(*app)) return status;
                const auto generation = bound ? plugins::BoundNativePoseGeneration(app) : 0;
                struct DialogScope {
                    bool& active;
                    explicit DialogScope(bool& value) : active(value) { active = true; }
                    ~DialogScope() { active = false; }
                } scope(dialogActive);
                CameraMultiplySession session{app, &plan};
                app->state.enterKeyState = 1;
                const auto response = UiDialogBoxParamA(static_cast<HINSTANCE>(app->HInstance()),
                    MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x291 : 0x26F), MainHwnd(app),
                    CameraFrameMultiplyDlgProc, reinterpret_cast<LPARAM>(&session));
                if (response == -1) return MMS_E_FAILED;
                if (response != 1) return MMS_OK;
                const bool sameHistory = bound
                    ? (plugins::BoundNativePoseHistory(app) == history && plugins::BoundNativePoseGeneration(app) == generation)
                    : (!plugins::BoundNativePoseHistory(app) && plugins::NativeHistory(app) == history);
                if (!sameHistory) return MMS_E_STALE;
                std::shared_ptr<plugins::HistoryChange> change;
                if (auto status = plan.Take(change)) return status;
                if (!change) return MMS_OK;
                if (!bound) {
                    if (auto status = plugins::GuardOrdinaryTimelineChange(*app, *history, -1, change)) return status;
                }
                std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
                if (auto status = history->PrepareNative(plugins::kCameraMultiplyHistoryLabel, std::move(change), transaction,
                    plugins::SharedHistory::NativeIntent::ExplicitCommit)) return status;
                if (auto status = history->CommitNative(std::move(transaction))) return status;
                if (!bound) plugins::DiscardOrdinaryTimelineRedo(*app, -1);
                bake::ScopedUiInputGate gate;
                plugins::PublishBoundPoseEdit(*app, *history, false);
                plugins::RefreshBoundGlobalReadout(*app);
                curve_editor::NotifyOwnedChanged(app->Hwnd());
                return MMS_OK;
            });
            if (result != MMS_OK) runtime_log::Write("PLUGIN_ABI camera multiply refused: %d", result);
            break;
        }
#endif
        app->state.enterKeyState = 1;
        UiDialogBoxParamA(
            static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x291 : 0x26F),
            MainHwnd(app), CameraFrameMultiplyDlgProc, 0);
        break;
    }

    // ------------------------------------------------------------------
    // 237 / 238 / 239 / 240 / 241 (0x00483339 / 0x0048338D / 0x004833DA /
    // 0x00483427 / 0x00483474): select every frame of one family. The four
    // global tracks come first: camera (app+0x374), light (app+0x378),
    // self-shadow (app+0x37C), and gravity (app+0x380); case 241 walks the 255
    // accessory tables at app+0x384. Each table covers 10000 records;
    // a frame is selected if its record is in use (frame number dword != 0) or
    // it is the first record of the walk (esi counter == 0: the "frame
    // the "0 always selected" quirk).  Defect B2-10.
    // ------------------------------------------------------------------
    case 237: {  // 0xED: camera frames
        app->state.dialogFlags[2] = 1;
        std::int32_t esi = 0;
        auto* frames = app->CameraKeys();
        for (std::size_t key = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(frames)); key < poolCapacity; ++key) {
            frames[key].selected = 0;
            const bool used = frames[key].frame != 0;
            if (used || esi == 0) {
                frames[key].selected = 1;
            }
            ++esi;
        }
        PanelPaint(app);      // 0x414610
        SelectionReeval(app); // 0x430510
        break;
    }

    case 238: {  // 0xEE: Selects all records in the light track.
        app->state.dialogFlags[17] = 1;
        std::int32_t esi = 0;
        auto* frames = app->LightKeys();
        for (std::size_t key = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(frames)); key < poolCapacity; ++key) {
            frames[key].selected = 0;
            const bool used = frames[key].frame != 0;
            if (used || esi == 0) {
                frames[key].selected = 1;
            }
            ++esi;
        }
        PanelPaint(app);
        break;
    }

    case 239: {  // 0xEF: selects all records in the self-shadow track
        app->state.dialogFlags[8] = 1;
        std::int32_t esi = 0;
        auto* frames = app->ShadowKeys();
        for (std::size_t key = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(frames)); key < poolCapacity; ++key) {
            frames[key].selected = 0;
            const bool used = frames[key].frame != 0;
            if (used || esi == 0) {
                frames[key].selected = 1;
            }
            ++esi;
        }
        PanelPaint(app);
        break;
    }

    case 240: {  // 0xF0: selects all records in the gravity track
        app->state.dialogFlags[3] = 1;
        std::int32_t esi = 0;
        auto* frames = app->GravityKeys();
        for (std::size_t key = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(frames)); key < poolCapacity; ++key) {
            frames[key].selected = 0;
            const bool used = frames[key].frame != 0;
            if (used || esi == 0) {
                frames[key].selected = 1;
            }
            ++esi;
        }
        PanelPaint(app);
        break;
    }

    case 241: {  // 0xF1: all 255 accessory frame tables
        app->state.dialogFlags[5] = 1;
        for (int tbl = 0; tbl < 0xFF; ++tbl) {
            auto* keys = app->AccessoryKeys(tbl);
            if (keys == nullptr)
                continue;
            for (std::size_t i = 0, poolCapacity = static_cast<std::size_t>(mdl::KeyPoolCapacity(keys)); i < poolCapacity; ++i)
                keys[i].selected = (i == 0 || keys[i].frame != 0) ? 1 : 0;
        }
        PanelPaint(app);
        break;
    }

    // ------------------------------------------------------------------
    // 243 / 244 / 245 / 246 (0x00489760 / 0x004897CE / 0x00489835 /
    // 0x0048989C): panel-mode radios.  app+0x9EB84 stores the mode
    // (0..3), the corresponding 0xF3..0xF6 menu item gets the checkmark
    // (8), the other three are cleared (0).
    // ------------------------------------------------------------------
    case 243: {  // 0xF3
        app->state.dialogFlags[3] = 1;
        app->CaptureMode() = ScreenCaptureMode::Disabled;
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF3, MF_CHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF4, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF5, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF6, MF_UNCHECKED);
        break;
    }

    case 244: {  // 0xF4
        app->CaptureMode() = ScreenCaptureMode::FullFrame;
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF3, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF4, MF_CHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF5, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF6, MF_UNCHECKED);
        break;
    }

    case 245: {  // 0xF5
        app->CaptureMode() = ScreenCaptureMode::CropFourByThree;
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF3, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF4, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF5, MF_CHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF6, MF_UNCHECKED);
        break;
    }

    case 246: {  // 0xF6
        app->state.dialogFlags[6] = 1;
        app->CaptureMode() = ScreenCaptureMode::BackgroundRefresh;
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF3, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF4, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF5, MF_UNCHECKED);
        CheckMenuItem(GetMenu(MainHwnd(app)), 0xF6, MF_CHECKED);
        break;
    }

    // ------------------------------------------------------------------
    // 248 (0x00489F5B): open the modeless dialog (proc sub_42DFF0,
    // template 0x292 EN / 0x270 JP), stored into app+0xA0B14, shown with
    // SW_SHOW and updated.  When it is already open the case falls into
    // the (no-op) default handler.
    // ------------------------------------------------------------------
    case 248: {
        app->state.dialogFlags[0] = 1;
        if (app->GroundShadowColorDialog() != 0) {
            break;  // def_47E903 (no-op for this id)
        }
        HWND dlg = CreateUiDialogParamA(
            static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x292 : 0x270),
            MainHwnd(app), GroundShadowColorDlgProc, 0);
        app->GroundShadowColorDialog() = dlg;
        ShowWindow(dlg, SW_SHOW);
        UpdateWindow(dlg);
        break;
    }

    // ------------------------------------------------------------------
    // 249 (0x0048A03B): modal dialog (proc sub_44CA40, template 0x293 EN /
    // 0x273 JP); a cancel result falls through to the no-op default.
    // ------------------------------------------------------------------
    case 249: {
#if !MMD_ORIGINAL_PROFILE
        if(plugins::TryEditBoundAccessorySettings(app))break;
#endif
        app->state.dialogFlags[8] = 1;
        app->state.enterKeyState = 1;
        const std::intptr_t r = UiDialogBoxParamA(
            static_cast<HINSTANCE>(app->HInstance()),
            MAKEINTRESOURCEA(app->EnglishUI() != 0 ? 0x293 : 0x273),
            MainHwnd(app), AccessorySettingsDlgProc, 0);
        if (r == 2) {  // IDCANCEL
            break;
        }
        break;  // def_47E903 (no-op for this id)
    }

    default:
        // 200..211/213..218/220 handled by command_dispatch.cpp
        break;
    }
}

}  // namespace mikumikustudio
