# Round 13F：`MMDModelData` 全部 43 项剩余待核查字段与 `MMDMainData` 45 项键盘状态表交叉核验

## 变更概要

1. **清零 `mmp::MMDModelData` 直接字段 `待核查`（43 项 → 0）**：
   - 在 [legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp) 中补齐 `MMDModelData` 剩余全部 43 个字段对照 `mdl::ModelRecord` 的 `FIELD(...)` / `static_assert` 交叉断言（覆盖 `main_window`、D3D9 顶点/索引缓冲、`physics_manager`、初始姿势快照、`comment_jp/en`、`snapshot_banks_a/b`、渲染/透明度/可见性/撤销标志、`rigid_bodies/joints` 与计数、`foot_ik_*`、`openni_version_code`、`model_format`、`display_frame_combo_index` 等）。
2. **显式锁定 `mmp::MMDMainData` 45 项键盘状态表 `+4B` x64 偏移差**：
   - 对 `key_up`..`key_alt` 全部 45 项字段对照 `MMDAppState::upKeyState`..`menuKeyState` 补齐 `KEY_FIELD_SHIFT4` 显式断言（因参考头 `hMainModule` 为 8B 而宿主 `pad0inst` 为 4B），明确记录后续投影键盘状态表必须按字段显式映射、严禁按偏移直接拷贝。
3. **诚实台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 88 项为 `仅布局核对`（绝不虚标运行期 `已验证`），并重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。

## 定向验证结果

- 增量构建与 CTest：`legacy_memory_layout`（27 checks）、`legacy_memory_layout_d3dx`（107 checks）、`legacy_memory_layout_nod3dx`（27 checks）→ **3/3 PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 656`、`仅布局核对: 780`、`待核查: 474`）。
