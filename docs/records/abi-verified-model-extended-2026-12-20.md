# Round 16L：`MMDModelData` 24 项运行态标量受控写回验收

- **日期**：2026-12-20
- **范围**：24 项 `mmp::MMDModelData` 运行态标量由 `部分实现` 升级为 `已验证`（扩展 `LegacyModelRecordChange` / `PlanOrdinaryModelRecord`，`src/plugins/legacy_global_key_history.inc`），同时保留不可变模型元数据（`name_jp` 等）保护：
  - `display_keyframe_cursor`、`config_kf_scan_pending`、`keyframe_slot_cursor`、`render_order`、`update_order`、`config_track_row`、`list_row_count`、`list_scroll`、`max_keyframe_frame`、`bank_index`、`snapshot_head_index`、`undo_enabled`、`redo_enabled`、`english_mode_cached`、`current_material`、`foot_ik_leg_length`、`foot_ik_scale`、`foot_ik_offset_y`、`foot_ik_offset_x`、`initial_pose_count`、`openni_version_code`、`list_selected_bone`、`center_bone_index`、`display_frame_combo_index`。
- **同步修复**：在 `src/plugins/legacy_scene_memory.cpp`（`LegacySceneMemory::Model`）补齐 `displayKeyCursor`、`displayTrackActive`、`searchCursor`、`displayRootBone` 4 项实时投影，并实测排除由编辑器标记服务独占投影的 `config_track_visible`（`displayKeyframesPresent`）。

## 验证结果
- `legacy_scene_history` CTest **1/1 PASS (2.77s)**：覆盖全部 24 项标量受控写回、撤销/重做及越界（`bank_index >= 30`、`initial_pose_count > 12599`）/ 非有限浮点（`NaN foot_ik_scale`）拒收。
- 重跑 `tools/audit_mmd_plugin_contract.py`：`已验证` 由 **456 → 480（+24）**，`部分实现 837`，`仅布局核对 797`，`待核查 0`。
