# Round 16I：MMDMainData 27 项播放区间/录屏/面板/背景与音量参数受控写回验收

- **日期**：2026-12-19
- **范围**：`mmp::MMDMainData` 中 27 个独立会话/播放/录屏/面板/背景参数字段：
  - 6 项面板展开标志：`camera_panel_open`、`light_panel_open`、`accessory_panel_open`、`bone_panel_open`、`facial_panel_open`、`self_shadow_panel_open`
  - 4 项开关：`record_audio`、`record_fullscreen`、`save_cpu_power`、`bmp_enabled`
  - 9 项浮点参数：`play_start_time`、`play_stop_time`、`bone_offset_x/y/z`、`record_fps`、`view_width_ratio`、`avi_scale`、`bmp_scale`
  - 8 项整数参数：`record_start_frame`、`record_end_frame`、`record_output_mode`、`master_volume`、`avi_offset_x/y`、`bmp_offset_x/y`

## 改动摘要

1. **`src/plugins/legacy_global_key_history.inc`**：
   - 新增 `SessionParamScalars`、`SessionParamFieldRanges`、`SessionParamByte`、`ReadSessionParamScalars`、`LoadSessionParamScalars`、`SameSessionParamMasked`、`ValidSessionParamScalars`、`WriteSessionParamScalars`。
   - 仅校验本次掩码涉及的变更字段：布尔域 `0..1`、`play_start/stop_time >= 0`、`record_fps ∈ (0, 1000]`、`view_width_ratio ∈ [0, 1]`、`avi_scale / bmp_scale ∈ (0, 100]`、`record_start/end_frame >= 0`、`record_output_mode ∈ [0, 4]`、`master_volume ∈ [0, 100]`。
   - 新增 `LegacySessionParamChange`（`RequiresPhysicsReset() == false`）与 `PlanSessionParamBlock`，实现原子准备、发布、精确撤销/重做及非法值/过期基线拒绝。
2. **`src/plugins/legacy_scene_history.cpp`**：
   - 在 `PlanCameraBlock(..., allowLight = true)`、`PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit` 中接入 `SessionParamByte` / `PlanSessionParamBlock`。
3. **`tests/legacy_scene_history_tests.cpp`**：
   - 新增 `SessionParamHistory()` 测试，覆盖全部 27 项的受控写回、无物理重置校验、撤销/重做，以及非法 `record_fps` / `master_volume` / `view_width_ratio` / `record_start_frame` 与过期基线拒绝。

## 验证命令与结果

- **增量构建与定向测试**：
  ```powershell
  cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests
  ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure
  ```
  - 结果：`1/1 Test #357: legacy_scene_history ............. Passed (3.80 sec)`
  - 关键输出：`PASS Round 16I MMDMainData 27 session/record/panel/media params controlled write-back, undo/redo & rejection`
- **契约覆盖率审计**：
  - 27 项 `MMDMainData` 字段从 `部分实现` 晋升至 `已验证`（`已验证: 374 -> 401`，`部分实现: 821 -> 794`，`仅布局核对: 919`，`待核查: 0`）。
