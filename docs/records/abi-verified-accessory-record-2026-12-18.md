# Round 16E — `MMDAccessoryData` 13 项实时标量受控写回与共同历史闭环（+13 项晋升 `已验证`）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（持续主动发现并补齐 ABI 缺口 / 全量收口条件）
- **前置轮次**：Round 16D（`docs/records/abi-verified-accessory-key-pool-2026-12-18.md`）

## 发现的缺口与实现

1. **补齐 255 槽配件实时记录受控写回（`src/plugins/legacy_global_key_history.inc`、`src/plugins/legacy_scene_history.cpp`）**：
   - 新增 `PlanOrdinaryAccessoryRecord` 与 `LegacyAccessoryRecordChange`，按 `sourceIdentity` 解析 `MMDApp::AccessorySlot(0..254)` 归属槽位，接入 `PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit`（并在 `PlanBoneBlocks` 放行 `mdl::AccessoryRecord`）。
   - 严格限定仅放行 13 项实时标量字段（`display`、`pos_x/y/z`、`rot_x/y/z`、`scale`、`follow_model`、`follow_bone`、`shadow`、`additive`、`transparency`），任何对不可变元数据/指针/路径（如 `filename`/`file_path`/`mesh`/`materials`）的修改均返回 `MMS_E_UNSUPPORTED`。
   - 校验有限浮点、`visible/shadowEnabled/additiveBlend <= 1`、`parentModel >= -1`、`0 <= opacity <= 1`，`Publish()` 零分配原子提交并支持完整撤销/重做与过时代次拒绝（`MMS_E_STALE`）。
2. **闭环测试（`tests/legacy_scene_history_tests.cpp`）**：
   - 新增 `AccessoryRecordHistory()`，覆盖 13 项标量写回、撤销/重做，以及不可变 `filename` 改写、负透明度与介入式宿主修改拒绝。

## 验证结果

- 增量构建与测试：`cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests && ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure` — **PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 完全一致：**2,114 项：`已验证 338`（+13） / `部分实现 784`（-13） / `仅布局核对 992` / `待核查 0`**。
