# Round 13I：`MMDMainData` L2020–L2164（44 字段）与 `MMDCopyBonePose`（4 项）交叉核验

## 变更概要

1. **交叉断言与 x64 偏移差显式锁定**（[legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp)）：
   - 完成 `mmp::MMDCopyBonePose`（`0x30` B：`name` @ 0、`foot_ik_offset` @ 20、`local_rotation` @ 32）布局断言。
   - 完成 `mmp::MMDMainData` L2020–L2164 全部 44 项剩余待核查字段对照 `MMDAppState` 的交叉核验（音频/GDI 面板句柄、视口网格缓冲、热区与拖拽锚点、`SCROLLINFO`、9 项剪贴板指针槽位、`array_counts` = `copiedBoneCount + ClipboardSelectionCounts`）。
   - 显式锁定 `MMDMainData`（`0x364..0x3C8`）与宿主 `MMDAppState` 之间由 `pad32`/`pad35`/`pad38`/`pad43` 及 `MMDApp` 剪贴板镜像造成的 `+4/+5/+12/+16` 字节偏移差，避免后续按偏移盲目拷贝。
2. **诚实台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 48 项为 `仅布局核对`，重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。

## 定向验证结果

- 增量构建与 CTest：`legacy_memory_layout`（27 checks）、`legacy_memory_layout_d3dx`（107 checks）、`legacy_memory_layout_nod3dx`（27 checks）→ **3/3 PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 656`、`仅布局核对: 932`、`待核查: 322`；剩余待核查类型仅 5 项）。
