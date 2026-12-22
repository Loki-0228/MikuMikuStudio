# Round 15D — `BoneCurrentData` 全字段读回收口（0 项剩余）与 `MMDModelData` 22 项描画/状态标量投影（+27 项升级至部分实现）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（持续主动发现并补齐 ABI 缺口 / 全量收口条件）
- **前置轮次**：Round 15C（`docs/records/abi-runtime-physics-metadata-2026-12-18.md`）

## 发现的缺口与实现

1. **补齐 `LegacySceneMemory::Model` 模型描画与状态标量投影**（`src/plugins/legacy_scene_memory.cpp`）：
   - 此前 `LegacySceneMemory::Model` 仅投影了 `loadComplete`/`displayState`/`frameRegistrationSelection`，遗漏了 `comboSelIndex`（`render_order`）、`comboSelIndex2`（`update_order`）、`undoState`（`bank_index`/`snapshot_head_index`）、`undoDirty`/`redoDirty`、`postLoadFlag2`（`additive_blend`）、`edgeScale`（`render_alpha`）、`physicsFlags`（`english_mode_cached`）、`toonFlag`（`self_shadow_enabled`）、`toonShared`（`current_material`）、`standardBonePositions`（`foot_ik_vectors`）、`lightDir`（`foot_ik_leg_length`/`foot_ik_scale`/`foot_ik_offset_y`）、`legIkXOffset`（`foot_ik_offset_x`）、`matMisc`（`initial_pose_count`）、`openniVersion`（`openni_version_code`）与 `physicsMode`（`model_format`）。
   - 上述 22 项均为零指针标量字段，已在 `LegacySceneMemory::Model` 逐项显式复制，不暴露任何宿主指针或未审计填充字节。
2. **`BoneCurrentData` 最后 5 项运行期读回收口与隔离测试**（`tests/legacy_scene_geometry_tests.cpp`）：
   - 新增 `CheckModelRenderStateAndFinalBoneFields()`，覆盖 `BoneCurrentData` 剩余 5 项（`key_frame`、`prev_origin`、`prev_rotation`、`world_recalc_flags`、`eval_frame`）与 `MMDModelData` 22 项描画/状态标量，以及宿主源清空/释放后的隔离读回。
   - 至此 `BoneCurrentData` 全部字段已清空 `仅布局核对`（0 项剩余）。

## 验证结果

- 增量构建与测试：`cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_geometry_tests && ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_geometry$" -V --output-on-failure` — **PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 输出与 `docs/abi/mmd-plugin-coverage.json` 一致：**2,114 项：`已验证 204` / `部分实现 813`（+27） / `仅布局核对 1,097`（-27） / `待核查 0`**。
