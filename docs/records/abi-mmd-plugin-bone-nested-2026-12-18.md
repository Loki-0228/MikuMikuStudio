# Round 13G：清零 `BoneCurrentData` 全部 21 项剩余字段与 `MMDModelData` 嵌套结构体（35 项）

## 变更概要

1. **清零 `mmp::BoneCurrentData` 全部剩余 `待核查` 字段（21 项 → 0）**：
   - 在 [legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp) 中补齐 `BoneCurrentData` 剩余 21 个字段对照 `mdl::BoneRecord` 的 `FIELD(...)` 交叉断言，全部 1:1 精确同偏移。
2. **清零 `mmp::MMDModelData` 嵌套结构体（14 项 → 0）**：
   - 补齐 `mmp::MMDModelData::UnknownBankRecord`（40B，7 字段）对照 `mdl::UndoRecord` 的总大小与逐字段交叉断言。
   - 补齐 `mmp::MMDModelData::ExternalParentBone`（20B，5 字段）对照 `mdl::BoneOrderEntry` 的总大小与逐字段交叉断言。
3. **诚实台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 35 项为 `仅布局核对`，重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。

## 定向验证结果

- 增量构建与 CTest：`legacy_memory_layout`（27 checks）、`legacy_memory_layout_d3dx`（107 checks）、`legacy_memory_layout_nod3dx`（27 checks）→ **3/3 PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 656`、`仅布局核对: 815`、`待核查: 439`）。
