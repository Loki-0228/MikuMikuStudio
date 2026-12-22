# Round 15B：`BoneCurrentData`（21 项）与 `MMDModelData`（13 项）运行期隔离快照读回实测（34 项升级至 `部分实现`）

## 变更概要

1. **新增运行期隔离快照读回契约测试**（[legacy_scene_geometry_tests.cpp](../../tests/legacy_scene_geometry_tests.cpp)）：
   - 新增 `CheckBoneAndModelMetadataReadback()`，经 `mmp::MMDModelData` 与 `mmp::BoneCurrentData` 参考头视图逐字段实测验证：
     - `BoneCurrentData`（21 项：`name`、`name_en`、`name_utf16`、`name_en_utf16`、`parent_index`、`matrix_world`、`matrix_local`、`matrix_parent`、`matrix_publish`、`position`、`ik_rotation_accum`、`translate`、`rotation`、`screen_x`、`screen_y`、`tail_bone_index`、`bone_type`、`pmx_flags`、`ik_link_array`、`extern_parent` 及类型本身）。
     - `MMDModelData`（13 项：`bone_default_pose`、`foot_ik_history`、`bone_layer_max`、`name_jp`、`name_en`、`pmx_name_en_utf16`、`pmx_comment_jp_utf16`、`pmx_comment_en_utf16`、`ik_count`、`external_parent_bones`、`external_parent_bone_count`、`center_bone_index` 及类型本身）。
   - 验证 `CheckRange` 发布的 `bone_current_data`、`external_parent_bones`、`ik_link_array` 精确可读区段，并在清零/释放全部宿主源及 `owned_text` 文本后再次核验快照数据完全独立不失效。
2. **诚实台账与审计同步**：
   - 将上述 **34 项**由 `仅布局核对` 升级为 `部分实现`（明确记录只读隔离快照与源隔离已验证，受控写回留待后续），重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。

## 定向验证结果

- 增量构建与 CTest：`cmake --build MMS-ABI/build/modern --config Release --target legacy_scene_geometry_tests && ctest --test-dir MMS-ABI/build/modern -C Release -R "^legacy_scene_geometry$" -V --output-on-failure` → **1/1 PASS**：
  - `PASS BoneCurrentData (21) and MMDModelData (13) runtime readback & isolation`
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 719`、`仅布局核对: 1191`、`待核查: 0`）。
