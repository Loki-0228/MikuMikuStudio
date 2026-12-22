# Round 16H：MMDMainData 21 项视图/渲染/播放开关与描边色受控写回验收

- **日期**：2026-12-19
- **范围**：`mmp::MMDMainData` 中 21 个独立视图/渲染/播放开关与标量字段：
  - 17 项布尔/开关：`show_axis`、`show_info`、`repeat_playback`、`stop_at_stop_frame`、`ground_shadow_enabled`、`character_transparency`、`camera_light_tracking`、`play_from_current_frame`、`ground_shadow_transparency`、`self_shadow_enabled`、`black_background`、`character_hidden`、`menu_11c_flag`、`menu_11d_flag`、`show_wireframe`、`display_bodies`、`shadow_map_preview`
  - 4 项标量：`fps`、`color_dialog_r`、`color_dialog_g`、`color_dialog_b`

## 改动摘要

1. **`src/plugins/legacy_global_key_history.inc`**：
   - 新增 `ViewToggleScalars`、`ViewToggleFieldRanges`、`ViewToggleByte`、`ReadViewToggleScalars`、`LoadViewToggleScalars`、`SameViewToggleMasked`、`ValidViewToggleScalars`、`WriteViewToggleScalars`。
   - 仅校验本次掩码涉及的变更字段：布尔/开关限制 `0..1`，`fps` 限制有限正数且 `<= 1000.0f`，`color_dialog_r/g/b` 限制 `0..255`。
   - 新增 `LegacyViewToggleChange`（`RequiresPhysicsReset() == false`，不触发物理重置）与 `PlanViewToggleBlock`，实现原子准备、发布、精确撤销/重做及过期基线/非法值整批拒绝。
2. **`src/plugins/legacy_scene_history.cpp`**：
   - 保留 `PlanLegacyCameraEdit`（`allowLight = false`）对混改编辑标志的拒绝语义；
   - 在 `PlanCameraBlock(..., allowLight = true)`、`PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit` 中接入 `ViewToggleByte` / `PlanViewToggleBlock`。
3. **`tests/legacy_scene_history_tests.cpp`**：
   - 新增 `ViewToggleHistory()` 测试，覆盖全部 21 项的受控写回、无物理重置校验、撤销/重做，以及非正 `fps`、越界 `color_dialog_r`、非布尔 `repeat_playback` 与过期基线拒绝；既有 `Rejection()` 回归全通过。

## 验证命令与结果

- **增量构建与定向测试**：
  ```powershell
  cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests
  ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure
  ```
  - 结果：`1/1 Test #357: legacy_scene_history ............. Passed (2.66 sec)`
  - 关键输出：`PASS Round 16H MMDMainData 21 view/playback toggles controlled write-back, undo/redo & rejection`
- **契约覆盖率审计**：
  - 21 项 `MMDMainData` 字段从 `部分实现` 晋升至 `已验证`（`已验证: 353 -> 374`，`部分实现: 769 -> 748`，`仅布局核对: 992`，`待核查: 0`）。
