# Round 16R: MMDMainData 22 项交互/叠加层/运行期标量受控写回与验收

- 日期：2026-12-20
- 变更文件：
  - `src/plugins/legacy_editor_state_history.inc`（`RuntimeMiscValues` / `RuntimeMiscRanges` / `RuntimeMiscByte` / `LoadRuntimeMisc` / `ReadRuntimeMisc` / `WriteRuntimeMisc` / `SameRuntimeMiscMasked` / `ValidRuntimeMisc` / `LegacyRuntimeMiscChange` / `PlanRuntimeMiscBlock`）
  - `src/plugins/legacy_scene_history.cpp`（接入 `PlanCameraBlock` 字节白名单、`PlanLegacyOrdinaryCameraModeEdit`、`PlanLegacySceneEdit`）
  - `tests/legacy_scene_history_tests.cpp`（新增 `RuntimeMiscHistory()`）

## 覆盖范围（22 项）
- `audio_init_ok`, `view_handle_state`, `mouse_over_ui`, `prev_gizmo_hover`, `mouse_region`, `selected_bone_screen_x`, `selected_bone_screen_y`, `camera_distance_abs`, `gizmo_hover_id`, `bone_drag_anchor_x`, `bone_drag_anchor_y`, `select_rect_x`, `select_rect_y`, `dragging`, `sprite_vertex_count`, `hud_vertex_count`, `line_vertex_count`, `foreground_ok`, `mouse_moved`, `openni_tracking_prev`, `camera_bone_trace_clicked`, `mouse_warp_guard`
- **排除项**：`frame_time_override`（`playbackActive`, `0x00368`）为 `Ready()` 宿主准入门禁，保持只读，不开放受控写回。
- 校验：`NaN` 浮点、负顶点计数、非法布尔字节（`>1`）与过期快照（`MMS_E_STALE`）均被拒绝；`RequiresPhysicsReset() == false`。

## 验证结果
- `ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" --output-on-failure`：**1/1 PASS (2.66 sec)**
- `tools/audit_mmd_plugin_contract.py`：`已验证` 581 → 603 (+22)。
