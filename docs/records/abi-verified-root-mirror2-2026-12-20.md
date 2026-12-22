# Round 16S: MMDMainData 16 项镜像路径/滚动条/时钟/最近文件缓冲受控写回与验收

- 日期：2026-12-20
- 变更文件：
  - `src/plugins/legacy_scene_memory.cpp`（修复 `custom_colors` 64B 投影：拆分拷贝 `customColorTable` 48B + `pad209` 16B）
  - `src/plugins/legacy_editor_state_history.inc`（`RootMirror2Values` / `RootMirror2Ranges` / `RootMirror2Byte` / `LoadRootMirror2` / `ReadRootMirror2` / `WriteRootMirror2` / `SameRootMirror2Masked` / `ValidRootMirror2` / `LegacyRootMirror2Change` / `PlanRootMirror2Block`）
  - `src/plugins/legacy_scene_history.cpp`（接入 `PlanCameraBlock` 字节白名单、`PlanLegacyOrdinaryCameraModeEdit`、`PlanLegacySceneEdit`）
  - `tests/legacy_scene_history_tests.cpp`（新增 `RootMirror2History()`）

## 覆盖范围（16 项）
- `time_ms`, `record_time_base_ms`, `ui_enabled_cache`, `ansi_buf_0`, `ansi_buf_1`, `ansi_buf_2`, `custom_colors`, `scrollinfo_list`, `scrollinfo_frames`, `avi_output_path`, `image_output_path`, `root_dir`, `work_dir`, `last_output_path`, `avi_bg_filename`, `array_counts`
- **关键修复**：`mmp::MMDMainData::custom_colors` 为 `COLORREF[16]`（64B），宿主布局拆为 `customColorTable[48]` + `RawPad<16> pad209`；已参照 `native_model_outline_color.cpp` 与 `command_view_menu.cpp` 改为分段拷贝，消除对 `customColorTable[48]` 的越界读写及 `pad209` 假 `MMS_E_STALE`。
- 校验：未 NUL 结尾 ANSI/UTF-16 缓冲、负 `array_counts`、非法布尔字节（`>1`）与过期快照（`MMS_E_STALE`）均被拒绝；`RequiresPhysicsReset() == false`。

## 验证结果
- `ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" --output-on-failure`：**1/1 PASS (2.45 sec)**
- `tools/audit_mmd_plugin_contract.py`：`已验证` 603 → 619 (+16)。
