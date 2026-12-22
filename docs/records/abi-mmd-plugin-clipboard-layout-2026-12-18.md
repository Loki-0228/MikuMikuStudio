# Round 13H：全部 10 项关键帧剪贴板结构体与 `MMDPhysicsKey` 交叉核验（69 项）

## 变更概要

1. **全部 10 项关键帧剪贴板结构体 + `MMDPhysicsKey` 交叉断言**（[legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp)）：
   - 引入 `mikumikustudio/clipboard_layout.hpp`，对照宿主 `BoneClipboardRecord`（84B）、`MorphClipboardRecord`（40B）、`IkClipboardState`（21B）、`SelectorClipboardState`（28B）、`DisplayClipboardRecord`（40B）、`CameraClipboardRecord`（72B）、`LightClipboardRecord`（28B）、`ShadowClipboardRecord`（12B）、`GravityClipboardRecord`（28B）、`AccessoryClipboardKey`（52B）与 `GravityKey`（36B），完成总大小与全部 58 个字段的 `SIZE` / `FIELD` / `static_assert` 交叉核对。
2. **显式锁定两项 ABI 细节**：
   - `MMDCopyObjectKey::object_slot`（4B `int`）对照宿主 `AccessoryClipboardKey::slot`（1B `uint8_t` + 3B `reserved0[3]`）：序列化至旧插件快照时须清零 `reserved0[3]`。
   - `MMDPhysicsKey` `+4/+8` 命名 `next/prev` 对照宿主 `GravityKey::previous/next`：已通过显式 `FIELD` 断言锁定。
3. **诚实台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 69 项为 `仅布局核对`，重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。

## 定向验证结果

- 增量构建与 CTest：`legacy_memory_layout`（27 checks）、`legacy_memory_layout_d3dx`（107 checks）、`legacy_memory_layout_nod3dx`（27 checks）→ **3/3 PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 656`、`仅布局核对: 884`、`待核查: 370`；剩余待核查类型仅 6 项）。
