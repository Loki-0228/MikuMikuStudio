# Round 15E — `MMDMainData` 54 项高价值标量 / 矩形 / UTF-16 路径隔离投影与运行期读回（+54 项升级至部分实现）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（持续主动发现并补齐 ABI 缺口 / 全量收口条件）
- **前置轮次**：Round 15D（`docs/records/abi-runtime-model-render-bone-final-2026-12-18.md`）

## 发现的缺口与实现

1. **`legacy_root_fields.inc` 补齐 45 项零指针标量与矩形序列化**（`src/plugins/legacy_root_fields.inc`）：
   - 按 `MMDAppState` ↔ `MMDMainData` 已核对的 x64 精确偏移，逐项补齐：
     - **录制与输出**：`recorded_frame_count`、`record_start_request`、`avi_record_start_frame`、`record_start_frame`、`record_end_frame`、`record_fps`、`record_audio`、`project_dirty`、`record_fullscreen`、`record_output_mode`
     - **视口 / 窗口 / 全屏**：`fullscreen_active`、`placement_saved`、`saved_backbuffer_width`、`saved_backbuffer_height`、`fs_transition`、`nvapi_stereo_active`、`view_width`、`view_width_backup`、`client_rect`（4 字段）、`window_rect_normal`（4 字段）、`window_maximized`、`view_width_ratio`
     - **音频 / 播放 / 帧步长**：`audio_reinit_pending`、`rec_window_open`、`frame_delta`、`wav_loaded`、`ms_to_sec`、`save_cpu_power`、`master_volume`
     - **物理 / 阴影 / OpenNI / 模型偏移**：`joint_edit_mode`、`openni_ready`、`openni_version_code`、`physics_mode3_redraw_pending`、`physics_mode_backup`、`warp_ignore_y/x/x_rect`、`bone_offset_x/y/z`、`model_ext_dirty`、`selected_rigid_body`、`selected_joint`、`display_bodies`、`shadow_map_preview`
2. **9 项 UTF-16 路径缓冲安全投影**（`src/plugins/legacy_scene_memory.cpp`）：
   - 在 `LegacyMmdVersion::V932` 分支下统一通过 `wcsnlen_s` 拷贝 `work_dir_path`（`exeDir`）、`pmm_path`（`envFileName`）与 7 个用户目录缓冲（`dir_model`、`dir_userfile`、`dir_accessory`、`dir_motion`、`dir_pose`、`dir_wave`、`dir_background`），确保 NUL 之后的残留字节不被复制到快照中。
3. **运行期读回与隔离测试**（`tests/legacy_scene_geometry_tests.cpp`）：
   - 新增 `CheckMainDataExtendedScalarsAndPathsReadback()`，覆盖全部 54 项字段的 `mmp::MMDMainData` 读回、NUL 后尾部脏字节净化及宿主 `MMDAppState` 释放隔离。

## 验证结果

- 增量构建与测试：`cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_geometry_tests && ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_geometry$" -V --output-on-failure` — **PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 输出与 `docs/abi/mmd-plugin-coverage.json` 一致：**2,114 项：`已验证 204` / `部分实现 867`（+54） / `仅布局核对 1,043`（-54） / `待核查 0`**。
