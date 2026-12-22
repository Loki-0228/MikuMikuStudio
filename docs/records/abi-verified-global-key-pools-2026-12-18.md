# Round 16C — Light / Self-Shadow / Gravity 三大全局关键帧池受控写回与共同历史闭环（+32 项晋升 `已验证`）

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（持续主动发现并补齐 ABI 缺口 / 全量收口条件）
- **前置轮次**：Round 16B（`docs/records/abi-verified-light-types-abi4-array-2026-12-18.md`）

## 发现的缺口与实现

1. **补齐三大全局关键帧池受控写回（`src/plugins/legacy_global_key_history.inc`、`src/plugins/legacy_scene_history.cpp`）**：
   - 此前 `PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit` 仅支持 `CameraKey` 池写回，旧插件修改 `light_keyframe_list`（`mdl::LightKey`）、`shadow_keyframe_list`（`mdl::SelfShadowKey`）或 `gravity_keyframe_list`（`mdl::GravityKey`）均返回 `MMS_E_UNSUPPORTED`。
   - 新增泛型 `PlanOrdinaryGlobalKeys<Key>` 与 `LegacyGlobalKeyChange<Key>`：
     - 校验池身份（`mdl::KeyPoolIdentity`）、容量与逐槽 `before == live[slot]`（防过时代次篡改）。
     - 校验负载合法性（帧上限、`selected <= 1`、浮点有限性、`SelfShadowKey::mode <= 2` 与 `reserved0 == 0`、`GravityKey::noiseEnabled <= 1`、保留字节不可改）。
     - 校验修改后完整双向链表拓扑（槽 0 为帧 0 哨兵、无环、帧号严格递增、双向指针互逆、无孤儿槽）。
     - `Publish()` 零分配原子提交，并按当前帧同步更新实时标量（灯光方向/颜色 + `ApplyTimelineLightState()`、自阴影模式/距离、重力加速度/方向/噪声），其中重力池自动标记 `RequiresPhysicsReset() == true`。
   - 同时接入 `PlanLegacyOrdinaryCameraModeEdit` 与 `PlanLegacySceneEdit`（并在 `PlanBoneBlocks` 中放行这三类全局键池块）。
2. **闭环测试（`tests/legacy_scene_history_tests.cpp`）**：
   - 新增 `GlobalKeyPoolHistory()`，覆盖 `LightKeyFrameData`、`ShadowKeyFrameData`、`GravityKeyFrameData` 插入、实时同步、重力物理重置标记、撤销/重做，以及 NaN 负载、非法自阴影模式、循环链表与介入式宿主修改（`MMS_E_STALE`）拒绝。

## 验证结果

- 增量构建与测试：`cmake --build D:\MMD-Next\MMS-ABI\build\modern --config Release --target legacy_scene_history_tests && ctest --test-dir D:\MMD-Next\MMS-ABI\build\modern -C Release -R "^legacy_scene_history$" -V --output-on-failure` — **PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 完全一致：**2,114 项：`已验证 307`（+32，首次突破 300！） / `部分实现 815`（-32） / `仅布局核对 992` / `待核查 0`**。
