# Round 15F — `MMDMainData` 50 项媒体背景 / 视口拖拽 / 剪贴板计数 / 相机基准矩阵 / 字体隔离投影（+50 项升级至部分实现）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（持续主动发现并补齐 ABI 缺口 / 全量收口条件）
- **前置轮次**：Round 15E（`docs/records/abi-runtime-maindata-scalars-paths-2026-12-18.md`）

## 发现的缺口与实现

1. **`legacy_root_fields.inc` 补齐 44 项标量与剪贴板计数序列化**（`src/plugins/legacy_root_fields.inc`）：
   - **视口交互 / Gizmo / 框选**：`view_splitter_drag`、`stop_at_stop_frame`、`mouse_over_ui`、`prev_gizmo_hover`、`mouse_region`、`avi_playing`、`selected_bone_screen_x/y`、`camera_distance_abs`、`gizmo_hover_id`、`bone_drag_anchor_x/y`、`select_rect_x/y`、`dragging`。
   - **剪贴板计数**：`array_counts[0..8]`（映射自 `copiedBoneCount` + `mdl::ClipboardSelectionCounts` 8 项，精确对应 `0x9E4F4..0x9E514`）。
   - **AVI / BMP 背景参数**：`avi_sample_first/last`、`avi_is_30fps`、`avi_offset_x/y`、`avi_scale`、`avi_width/height`、`avi_out_frame`、`avi_sample_offset`、`bmp_enabled`、`bmp_offset_x/y`、`bmp_scale`、`bmp_width/height`。
   - **叠加计数 / 颜色 / 渲染轮次 / 计时器**：`ui_refresh_timer`、`blink_interval_guard`、`sprite_vertex_count`、`hud_vertex_count`、`line_vertex_count`、`color_dialog_r/g/b`、`render_repeat_count`（精确核对 `0xA11E0`，避免与 `0xA11DC current_technic` 混淆）、`camera_matrix_dirty`、`menu124_timer_flag`、`ui_update_age`。
2. **UTF-16 媒体路径与固定数组安全拷贝**（`src/plugins/legacy_scene_memory.cpp`）：
   - 通过 `wcsnlen_s` 安全投影 `wav_file_path`（`0x000D8`）、`avi_path`（`0x9F0B8`）、`bmp_path`（`pictureBackgroundPath`），并复制零指针固定数组 `toon_color[30]`、`camera_base_matrix`（`0xA140C`）与 `caption_font`（`LOGFONTA`）。
3. **运行期读回与隔离测试**（`tests/legacy_scene_geometry_tests.cpp`）：
   - 新增 `CheckMainDataMatrixMediaAndUiReadback()`，全部 5 组断言及宿主释放隔离通过。

## 验证结果

- 增量构建与测试：`cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_geometry_tests && ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_geometry$" -V --output-on-failure` — **PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 输出与 `docs/abi/mmd-plugin-coverage.json` 一致：**2,114 项：`已验证 204` / `部分实现 917`（+50） / `仅布局核对 993`（-50，首次跌破 1,000！） / `待核查 0`**。
