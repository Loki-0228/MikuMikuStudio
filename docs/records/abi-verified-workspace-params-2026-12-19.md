# Round 16J：MMDMainData 21 项工作区/输出尺寸/选区/欧拉角/AVI 采样参数受控写回验收

- **日期**：2026-12-19
- **范围**：`mmp::MMDMainData` 中 21 个独立工作区/输出尺寸/物理选区/欧拉角/AVI 采样参数字段：
  - 5 项状态标志：`camera_watch_mode`、`english_mode`、`avi_is_30fps`、`menu_10f_flag`、`camera_bone_trace_mode`
  - 5 项浮点参数：`camera_eye_x`、`camera_eye_y`、`euler_x`、`euler_y`、`euler_z`
  - 11 项整数参数：`output_width`、`output_height`、`view_width`、`view_width_backup`、`selected_rigid_body`、`selected_joint`、`avi_playing`、`avi_sample_first`、`avi_sample_last`、`avi_out_frame`、`physics_mode_backup`

## 改动摘要

1. **`src/plugins/legacy_global_key_history.inc`**：
   - 新增 `WorkspaceParamScalars`、`WorkspaceParamFieldRanges`、`WorkspaceParamByte`、`ReadWorkspaceParamScalars`、`LoadWorkspaceParamScalars`、`SameWorkspaceParamMasked`、`ValidWorkspaceParamScalars`、`WriteWorkspaceParamScalars`。
   - 仅校验本次掩码涉及的变更字段：`camera_watch_mode ∈ [0, 2]`、其余标志 `0..1`、浮点有限性、`output_width/height ∈ [1, 16384]`、`view_width/view_width_backup ∈ [0, 4096]`、`selected_rigid_body/selected_joint >= -1`、`avi_playing ∈ [0, 1]`、`avi_sample_first/last/out_frame >= 0`、`physics_mode_backup ∈ [0, 3]`。
   - 新增 `LegacyWorkspaceParamChange`（`RequiresPhysicsReset() == false`）与 `PlanWorkspaceParamBlock`，实现原子准备、发布、精确撤销/重做及非法值/过期基线拒绝。
2. **`src/plugins/legacy_scene_history.cpp`**：
   - 在 `PlanCameraBlock(..., allowLight = true)`、`PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit` 中接入 `WorkspaceParamByte` / `PlanWorkspaceParamBlock`。
3. **`tests/legacy_scene_history_tests.cpp`**：
   - 新增 `WorkspaceParamHistory()` 测试，覆盖全部 21 项的受控写回、无物理重置校验、撤销/重做，以及非法 `output_width` / `selected_rigid_body` / `physics_mode_backup` / NaN `euler_x` 与过期基线拒绝。

## 验证命令与结果

- **增量构建与定向测试**：
  ```powershell
  cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests
  ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure
  ```
  - 结果：`1/1 Test #357: legacy_scene_history ............. Passed (2.75 sec)`
  - 关键输出：`PASS Round 16J MMDMainData 21 workspace/output/selection params controlled write-back, undo/redo & rejection`
- **契约覆盖率审计**：
  - 21 项 `MMDMainData` 字段从 `部分实现` 晋升至 `已验证`（`已验证: 401 -> 422`，`部分实现: 852 -> 831`，`仅布局核对: 861`，`待核查: 0`）。
