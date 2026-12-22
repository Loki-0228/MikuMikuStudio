# Round 15A：`Light` / `Shadow` / `Gravity` / `MMDMaterialData` 运行期读回与源隔离测试（29 项升级至 `部分实现`）

## 变更概要

1. **新增运行期隔离快照读回契约测试**（[legacy_scene_geometry_tests.cpp](../../tests/legacy_scene_geometry_tests.cpp)）：
   - 新增 `CheckGlobalKeyAndMaterialReadback()`，经 `mmp::MMDMainData` 与 `mmp::MMDModelData` 参考头视图逐字段实测验证：
     - `LightKeyFrameData`（`prev_id`、`next_id`、`dir_x/y/z`、`color_r/g/b`）
     - `ShadowKeyFrameData`（`prev_id`、`next_id`、`shadow_mode` 含宿主 `reserved0` 脏字节 `0xAA/0xBB/0xCC` 自动清零验证、`shadow_param`）
     - `GravityKeyFrameData`（`prev_id`、`next_id`、`gravity`、`dir_x/y/z`、`noise_value`、`noise_enable`）
     - `MMDMaterialData`（`sphere_path`、`toon_index`、`edge_color`、`edge_size`、`toon_path`、`sphere_mode`）
   - 验证 `LegacySceneMemory::Descriptor().ranges` 仅发布精确的可达链表前缀长度（`3 * sizeof(LightKey)`、`2 * sizeof(SelfShadowKey)`、`2 * sizeof(GravityKey)`，自动排除尾端未用槽）及材质表区间，并在清零/释放宿主源后再次核验快照数据完全独立不失效。
2. **诚实台账与审计同步**：
   - 将上述 **29 项**由 `仅布局核对` 升级为 `部分实现`（明确记录只读快照与源隔离已验证，受控写回留待后续），重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。

## 定向验证结果

- 增量构建与 CTest：`cmake --build MMS-ABI/build/modern --config Release --target legacy_scene_geometry_tests && ctest --test-dir MMS-ABI/build/modern -C Release -R "^legacy_scene_geometry$" -V --output-on-failure` → **1/1 PASS**：
  - `PASS global key (Light/Shadow/Gravity) and MMDMaterialData runtime readback & isolation`
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 685`、`仅布局核对: 1225`、`待核查: 0`）。
