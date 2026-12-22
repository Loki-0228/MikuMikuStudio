# Round 16M：`MMDMainData` 27 项窗口/显示/时序/媒体尺寸受控写回验收（突破 500+ 里程碑）

- **日期**：2026-12-20
- **范围**：27 项 `mmp::MMDMainData` 运行态字段由 `部分实现` 升级为 `已验证`（`LegacyWindowUiStateChange` / `PlanWindowUiStateBlock`，`src/plugins/legacy_editor_state_history.inc`，兼容 V926/V932 偏移，`RequiresPhysicsReset() == false`）：
  - **12 项标志/版本**：`joint_edit_mode`、`placement_saved`、`fs_transition`、`nvapi_stereo_active`、`audio_reinit_pending`、`rec_window_open`、`openni_ready`、`openni_version_code`、`camera_matrix_dirty`、`physics_mode3_redraw_pending`、`window_maximized`、`blink_interval_guard`。
  - **5 项时序浮点**：`frame_time_sec`、`ui_refresh_timer`、`gravity_jitter_timer`、`frame_delta`、`ms_to_sec`。
  - **8 项帧数/尺寸整型**：`recorded_frame_count`、`avi_record_start_frame`、`saved_backbuffer_width`、`saved_backbuffer_height`、`avi_width`、`avi_height`、`bmp_width`、`bmp_height`。
  - **2 项窗口矩形**：`client_rect`、`window_rect_normal`。

## 验证结果
- `legacy_scene_history` CTest **1/1 PASS (2.47s)**：`WindowUiStateHistory()` 覆盖全部 27 项字段受控写回、单步撤销/重做、`RequiresPhysicsReset() == false` 及非法/过期状态拒收。
- 重跑 `tools/audit_mmd_plugin_contract.py`：`已验证` 由 **480 → 507（+27，正式突破 500+）**，`部分实现 810`，`仅布局核对 797`，`待核查 0`。
