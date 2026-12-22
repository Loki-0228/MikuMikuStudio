# Round 16P: MMDMainData 23 数组/矩阵/结构/镜像字段 + MMDPhysicsKey 9 项受控写回与验收

- 日期：2026-12-20
- 变更文件：
  - `src/plugins/legacy_editor_state_history.inc`（`RootArrayMirrorValues` / `RootArrayMirrorRanges` / `CodecComboOffset` / `RootArrayMirrorByte` / `LoadRootArrayMirror` / `ReadRootArrayMirror` / `WriteRootArrayMirror` / `SameRootArrayMirrorMasked` / `ValidRootArrayMirror` / `LegacyRootArrayMirrorChange` / `PlanRootArrayMirrorBlock`）
  - `src/plugins/legacy_scene_history.cpp`（接入 `PlanCameraBlock` 字节白名单、`PlanLegacyOrdinaryCameraModeEdit`、`PlanLegacySceneEdit`）
  - `tests/legacy_scene_history_tests.cpp`（`Scene::Refresh()` 补齐 `caps.mirrors`；新增 `RootArrayMirrorHistory()`）

## 覆盖范围（32 项）
1. `MMDMainData` 23 个数组/矩阵/结构/x64 镜像字段：
   - `toon_color`, `camera_base_matrix`, `caption_font`, `row_highlight`, `ui_color_table`, `ui_material`, `message_text`, `ansi_filename_buffer`, `mat_light_view_proj`, `mat_world_view_proj`, `mat_rotate`, `saved_placement`, `marquee_rect`, `op_dirty`, `motion_range_start`, `blink_dialog_value`, `blink_start_frame`, `blink_end_frame`, `dialog_value_cache`, `bone_combo_index`, `morph_combo_index`, `category_combo_index`, `codec_combo_sel`
   - 校验：`NaN` 浮点数组、`message_text`/`ansi_filename_buffer` 未 NUL 结尾、负帧号/非法下拉索引、`op_dirty > 1` 与过期快照（`MMS_E_STALE`）均被拒绝；`RequiresPhysicsReset() == false`。
2. `mmp::MMDPhysicsKey`（9 项：`MMDPhysicsKey` 类型 + 8 个字段）：
   - 经 `gravity_keyframe_list`（`mdl::GravityKey`, 36B）完成写回、撤销、重做与 `LastPublicationRequiresPhysicsReset() == true` 验证。
   - **布局备注**：`refs/mmd_plugin.h` 中 `mmp::MMDPhysicsKey` 的 `next`（+0x04）与 `prev`（+0x08）命名与 `mdl::GravityKey` / `mmp::GravityKeyFrameData`（`previous` +0x04, `next` +0x08）互换；测试通过 `static_assert` 核对 `sizeof` 及 `frame`/`gravity_accel`/`gravity`/`gravity_noise`/`physics_enabled`/`key_valid` 偏移一致，并按真实 `gravity_keyframe_list` 链表偏移写入验证。

## 验证结果
- `ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" --output-on-failure`：**1/1 PASS (2.90 sec)**
- `audit_mmd_plugin_contract.py`：`已验证` 546 → 578 (+32)。
