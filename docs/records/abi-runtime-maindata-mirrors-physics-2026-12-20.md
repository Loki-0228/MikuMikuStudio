# Round 15I：`MMDMainData` 剩余可读状态 / x64 镜像投影与 `MMDPhysicsKey` 运行态验收

- **日期**：2026-12-20
- **范围**：64 项 `仅布局核对` → `部分实现`（全部由真实宿主状态实时投影，零公开 ABI 改动，兼容 MMD 9.26 与 9.32 偏移）：
  1. **20 项 `MMDMainData` 标量**（`src/plugins/legacy_root_fields.inc`）：`audio_init_ok`、`view_handle_state`、`frame_time_override`、`screenshot_mode`、`recording_active`、`draw_mode`、`rebuild_request`、`play_request`、`screenshot_request`、`foreground_ok`、`mouse_moved`、`menu_125_flag`、`menu_126_flag`、`menu_127_flag`、`kinect_driving`、`kinect_saved_value`、`openni_tracking_prev`、`audio_resync_done`、`pre_acs_num`、`allow_paint_update`。
  2. **11 项 `MMDMainData` 直接数组/结构体**（`src/plugins/legacy_scene_memory.cpp`）：`record_time_base_ms`、`ui_enabled_cache`、`ansi_buf_0`、`ansi_buf_1`、`ansi_buf_2`、`custom_colors`、`ansi_filename_buffer`、`message_text`、`scrollinfo_list`、`scrollinfo_frames`、`ui_material`。
  3. **3 项公开 Win32 窗口句柄**（`src/plugins/legacy_scene_memory.cpp`）：`hwnd_main`、`rec_window_hwnd`、`separate_window_hwnd`。
  4. **21 项 `MMDApp` x64 实时镜像**（`LegacyMemoryCapacities::RootMirrors` 经 `legacy_memory_bridge.cpp`、`legacy_scene_session.cpp`、`legacy_scene_memory.cpp` 投影）：`avi_output_path`、`image_output_path`、`root_dir`、`work_dir`、`last_output_path`、`avi_bg_filename`、`mat_light_view_proj`、`mat_world_view_proj`、`saved_placement`、`marquee_rect`、`op_dirty`、`mat_rotate`、`motion_range_start`、`blink_dialog_value`、`blink_start_frame`、`blink_end_frame`、`dialog_value_cache`、`bone_combo_index`、`morph_combo_index`、`category_combo_index`、`codec_combo_sel`。
  5. **9 项 `MMDPhysicsKey`**（`mmp::MMDPhysicsKey` 结构体与全部 8 个字段 `frame`、`next`、`prev`、`gravity_accel`、`gravity`、`gravity_noise`、`physics_enabled`、`key_valid`）：经 `root_->gravityKeyTrack` 实时投影，并在 `tests/legacy_scene_geometry_tests.cpp` 补充全字段 `static_assert` 与运行态读回验证。

## 验证结果
- 增量构建并运行 3 项定向契约测试（`3/3 Passed`, 3.28s）：
  - `legacy_scene_geometry` PASS（0.18s，含 `MMDPhysicsKey` 8 字段布局与运行态读回）
  - `legacy_root_memory` PASS（0.16s，含 190 项标量映射、直接数组/句柄、21 项 x64 镜像及 V926 `-8` 偏移校验）
  - `legacy_scene_history` PASS（2.56s）
- 重跑 `tools/audit_mmd_plugin_contract.py`：`仅布局核对` 从 861 降至 **797（< 800）**，`待核查` 为 0。
