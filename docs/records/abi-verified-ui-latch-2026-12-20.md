# Round 16U: MMDMainData 5 项 UI/全屏/光标防跳标志位受控写回与验收

- 日期：2026-12-20
- 变更文件：
  - `src/plugins/legacy_editor_state_history.inc`（`UiLatchValues` / `UiLatchOffsets` / `UiLatchByte` / `ReadUiLatch` / `LoadUiLatch` / `SameUiLatchMasked` / `ValidUiLatchMasked` / `WriteUiLatchMasked` / `LegacyUiLatchChange` / `PlanUiLatchBlock`）
  - `src/plugins/legacy_scene_history.cpp`（接入 `PlanCameraBlock` 字节白名单、`PlanLegacyOrdinaryCameraModeEdit`、`PlanLegacySceneEdit`）
  - `tests/legacy_scene_history_tests.cpp`（新增 `UiLatchHistory()`）

## 覆盖范围（5 项）
- `view_splitter_drag`（`sidebarResizeDragging`, `0x000CC`）
- `fullscreen_active`（`fullscreenMode`, `0xA11E4`）
- `warp_ignore_y`（`a06B4`, `0xA16C0`）
- `warp_ignore_x`（`a06B5`, `0xA16C1`）
- `warp_ignore_x_rect`（`a06B6`, `0xA16C2`）
- **排除项**：`record_start_request`（`recordPlaybackStartPending`, `0x9FCE8`）为 `Ready()` 宿主准入门禁，保持只读。

## 验证结果
- `ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" --output-on-failure`：**1/1 PASS (3.85 sec)**
- `tools/audit_mmd_plugin_contract.py`：`已验证` 664 → 669 (+5)。
