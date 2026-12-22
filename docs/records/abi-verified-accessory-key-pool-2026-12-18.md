# Round 16D — `AccessoryKeyFrameData` 配件关键帧池受控写回与共同历史闭环（+18 项晋升 `已验证`，全 8 类关键帧池收口）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（持续主动发现并补齐 ABI 缺口 / 全量收口条件）
- **前置轮次**：Round 16C（`docs/records/abi-verified-global-key-pools-2026-12-18.md`）

## 发现的缺口与实现

1. **补齐 255 槽配件关键帧池受控写回（`src/plugins/legacy_global_key_history.inc`、`src/plugins/legacy_scene_history.cpp`）**：
   - 新增 `PlanOrdinaryAccessoryKeys` 与 `LegacyAccessoryKeyChange`，按 `sourceIdentity` 解析 `MMDApp::AccessoryKeys(0..254)` 归属槽位，接入 `PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit`（并在 `PlanBoneBlocks` 放行 `mdl::AccessoryKey`）。
   - 校验池身份/容量/逐槽过期、负载合法性（`visible/shadowEnabled/selected <= 1`、`parentModel >= -1`、有限浮点、`0 <= opacity <= 1`、保留字节不可改）与完整双向链表拓扑（无环、帧号递增、互逆指针、无孤儿槽）。
   - `Publish()` 零分配原子提交，并经 `SyncAccessoryLiveKey` 将当前帧生效关键帧同步至 `AccessoryRecord`（`position`/`rotation`/`scale`/`opacity`/`visible`/`shadowEnabled`/`parentModel`/`parentBone`）。
2. **闭环测试（`tests/legacy_scene_history_tests.cpp`）**：
   - 新增 `AccessoryKeyPoolHistory()`，覆盖全 16 字段插入、实时配件状态同步、撤销/重做，以及越界透明度（`1.5f`）、循环链表与介入式宿主修改（`MMS_E_STALE`）拒绝。
   - 至此 `mmd_plugin.h` 全部 **8 类关键帧池**（Camera / Light / SelfShadow / Gravity / Accessory / Bone / Morph / Configuration）均已实现受控写回与共同历史闭环。

## 验证结果

- 增量构建与测试：`cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests && ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure` — **PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 完全一致：**2,114 项：`已验证 325`（+18） / `部分实现 797`（-18） / `仅布局核对 992` / `待核查 0`**。
