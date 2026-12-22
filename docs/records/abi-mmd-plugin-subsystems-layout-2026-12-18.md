# Round 13J：清零最后 5 项子系统结构体及其 104 项字段（109 项，10/11 声明类别待核查归零）

## 变更概要

1. **最后 5 项待核查 `类型` 及其全部字段交叉断言**（[legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp)）：
   - `mmp::MMDDirectSoundData`（`0x290` B，21 字段）↔ 宿主 `mikumikustudio::WaveAudioContext`：总大小与全部 20 个有效成员 1:1 精确同偏移通过。
   - `mmp::MMDPhysicsManager`（`0x90` B，18 字段）↔ 宿主 `mikumikustudio::PhysicsScene`：总大小与全部 18 个成员 1:1 精确同偏移通过。
   - `mmp::MMDTextureCacheEntry`（`0x18` B，3 字段）、`mmp::MMDDirect3DData`（`0x3AA88` B，35 字段）与 `mmp::MMDAviComHelper`（`0xD0` B，27 字段）：补齐总大小与关键成员断言，并在台账中明确记录宿主内部渲染/音频/物理/录制子系统对象不通过裸指针直接暴露给旧插件。
2. **诚实台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 109 项为 `仅布局核对`，重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。
   - 全部 11 个声明类别中已有 **10 个类别实现 `待核查 = 0`**，剩余 `待核查` 仅剩 `MMDMainData` 后半段 213 项字段。

## 定向验证结果

- 增量构建与 CTest：`legacy_memory_layout`（27 checks）、`legacy_memory_layout_d3dx`（107 checks）、`legacy_memory_layout_nod3dx`（27 checks）→ **3/3 PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 656`、`仅布局核对: 1041`、`待核查: 213`）。
