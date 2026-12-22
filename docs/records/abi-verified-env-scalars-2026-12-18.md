# Round 16F：MMDMainData 重力与自阴影实时标量（8 项）受控写回与撤销验收

- **日期**：2026-12-19
- **范围**：`mmp::MMDMainData` 中 8 个重力与自阴影实时标量字段：
  - `gravity_x`、`gravity_y`、`gravity_z`、`gravity_accel`、`gravity_noise`、`gravity_keyframe_flag`
  - `self_shadow_param`、`self_shadow_mode`

## 改动摘要

1. **`src/plugins/legacy_global_key_history.inc`**：
   - 新增 `EnvLiveScalars` 快照结构、`EnvScalarByte` 字节掩码识别器以及 `ReadEnvScalars` / `LoadEnvScalars` / `SameEnvScalars` / `ValidEnvScalars` / `WriteEnvScalars` 读写校验函数（校验浮点有限性、`gravity_keyframe_flag` 布尔域、`self_shadow_mode` 枚举范围 `0..2`）。
   - 新增 `LegacyEnvScalarChange`（继承 `HistoryChange`），仅当任一重力位（`0x3Fu`）发生变化时 `RequiresPhysicsReset()` 返回 `true`；仅改自阴影标量时不触发物理重置。
   - 新增 `PlanEnvScalarBlock`，支持全量原子准备、发布、撤销/重做及过期基线/非法值整批拒绝。
2. **`src/plugins/legacy_scene_history.cpp`**：
   - 在 `PlanCameraBlock` 中当 `allowLight == true` 时放行 `EnvScalarByte` 偏移区；
   - 在 `PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit` 中接入 `envScalar` 路由与 `PlanEnvScalarBlock`。
3. **`tests/legacy_scene_history_tests.cpp`**：
   - 新增 `EnvScalarHistory()` 测试，覆盖全部 8 项标量的受控写回、物理重置判定、撤销/重做精确恢复、仅自阴影变更不触发物理重置，以及非法 `self_shadow_mode` / NaN / 过期快照拒绝。

## 验证命令与结果

- **增量构建与定向测试**：
  ```powershell
  cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests
  ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure
  ```
  - 结果：`1/1 Test #357: legacy_scene_history ............. Passed (2.56 sec)`
  - 关键输出：`PASS Round 16F MMDMainData 8 gravity/shadow scalars controlled write-back, undo/redo & rejection`
- **契约覆盖率审计**：
  - 8 项 `MMDMainData` 字段从 `部分实现` 晋升至 `已验证`（`已验证: 338 -> 346`，`部分实现: 784 -> 776`，`仅布局核对: 992`，`待核查: 0`）。
