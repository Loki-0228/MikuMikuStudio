# Round 16K：`MMDMainData` 22 项编辑态标量与 12 项目录/媒体路径受控写回验收

- **日期**：2026-12-20
- **范围**：34 项 `部分实现` → `已验证`（全部走 `LegacySceneHistory` 受控写回与撤销/重做，兼容 MMD 9.26/9.32 偏移，`RequiresPhysicsReset() == false`）：
  1. **22 项编辑态/模式标量**（`LegacyEditorStateChange` / `PlanEditorStateBlock`，`src/plugins/legacy_editor_state_history.inc`）：
     - `rebuild_request`、`play_request`、`screenshot_request`、`menu_125_flag`、`menu_126_flag`、`menu_127_flag`、`kinect_driving`、`audio_resync_done`、`camera_rebuild_request`、`suppress_cell_select`、`wav_loaded`、`project_dirty`、`model_ext_dirty`、`menu124_timer_flag`、`allow_paint_update`、`kinect_saved_value`、`screenshot_mode`、`draw_mode`、`render_repeat_count`、`avi_sample_offset`、`pre_acs_num`、`ui_update_age`。
     - 实测排除宿主准入门控 `recording_active`（`frameStepPlayback`）与 `op_dialog_open`（`accessoryEditDialogOpen`），防止插件写回卡死宿主事务准入。
  2. **12 项 UTF-16 路径缓冲**（`LegacyPathBlockChange` / `PlanPathBlock`，`src/plugins/legacy_editor_state_history.inc`）：
     - `wav_file_path`、`avi_path`、`bmp_path`、`work_dir_path`、`pmm_path`、`dir_model`、`dir_userfile`、`dir_accessory`、`dir_motion`、`dir_pose`、`dir_wave`、`dir_background`。
     - 强制校验 NUL 终止（未终止缓冲返回 `MMS_E_ARGUMENT`）与并发修改（返回 `MMS_E_STALE`）。

## 验证结果
- `legacy_scene_history` CTest **1/1 PASS (2.69s)**：
  - `EditorStateHistory()`：22 项受控写回、单步撤销/重做、`RequiresPhysicsReset() == false`、越界/非有限浮点/过期状态拒收；
  - `PathBlockHistory()`：12 项宽字符路径受控写回、单步撤销/重做、`RequiresPhysicsReset() == false`、未 NUL 终止/过期状态拒收。
- 重跑 `tools/audit_mmd_plugin_contract.py`：`已验证` 由 **422 → 456（+34，突破 450）**，`部分实现 861`，`仅布局核对 797`，`待核查 0`。
