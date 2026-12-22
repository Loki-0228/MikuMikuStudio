# Round 16G：MMDModelData 7 项实时渲染/可见性/选择标量受控写回与撤销验收

- **日期**：2026-12-19
- **范围**：`mmp::MMDModelData` 中 7 个实时可编辑标量字段（与 `mdl::ModelRecord` x64 偏移 1:1 对应）：
  - `character_transparency`（`displayState`, `0x3118`）
  - `is_visible`（`loadComplete`, `0x3119`）
  - `selected_bone`（`selectedBone`, `0x311C`）
  - `morph_panel_index`（`selectedMorphs[4]`, `0x3130`）
  - `additive_blend`（`postLoadFlag2`, `0x355A`）
  - `render_alpha`（`edgeScale`, `0x355C`）
  - `self_shadow_enabled`（`toonFlag`, `0x3B68`）

## 改动摘要

1. **`src/plugins/legacy_global_key_history.inc`**：
   - 新增 `ModelLiveScalars`、`ReadModelScalars`、`SameModelScalars`、`ValidModelScalars`、`WriteModelScalars`、`ModelEditableByte`。
   - 严格校验布尔域（`0/1`）、`render_alpha`（有限浮点且 `0.0..10.0`）、`selected_bone`（`-1..boneCount-1`）及 `morph_panel_index[4]`（`-1..morphCount-1`）；任何非允许字段（如 `name_jp`、指针、计数或元数据）修改均返回 `MMS_E_UNSUPPORTED`。
   - 新增 `LegacyModelRecordChange` 与 `PlanOrdinaryModelRecord`，按 `sourceIdentity` 匹配模型槽位并验证 `SceneGeneration`、`boneCount`、`morphCount` 与基线快照一致性，实现原子发布与精确撤销/重做。
2. **`src/plugins/legacy_scene_history.cpp`**：
   - 在 `PlanBoneBlocks` 白名单跳过 `mdl::ModelRecord`；
   - 在 `PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit` 中接入 `PlanOrdinaryModelRecord`。
3. **`tests/legacy_scene_history_tests.cpp`**：
   - 新增 `ModelRecordHistory()` 测试，覆盖全部 7 项标量的受控写回、撤销/重做，以及不可变元数据（`name_jp`）、越界 `selected_bone`/`morph_panel_index`、负值 `render_alpha` 和过期基线拒绝。

## 验证命令与结果

- **增量构建与定向测试**：
  ```powershell
  cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests
  ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure
  ```
  - 结果：`1/1 Test #357: legacy_scene_history ............. Passed (2.64 sec)`
  - 关键输出：`PASS Round 16G MMDModelData 7 live scalars controlled write-back, undo/redo & rejection`
- **契约覆盖率审计**：
  - 7 项 `MMDModelData` 字段从 `部分实现` 晋升至 `已验证`（`已验证: 346 -> 353`，`部分实现: 776 -> 769`，`仅布局核对: 992`，`待核查: 0`）。
