# Round 13E：物理刚体/关节、`play[4]`、`D3DXQUATERNION`、顶点与材质字段交叉核验（53 项）

## 主动审查发现（x64 布局差异锁定）

在交叉核对 `refs/mmd_plugin.h` 与 `include/mikumikustudio/subrecord_layout.hpp` 时定位并锁定了一项真实的 x64 布局差异：
- `mmp::MMDJointData`（`0x98` B，15 字段）与宿主 `mdl::JointRecord` **100% 逐字段同偏移**。
- `mmp::MMDRigidBodyData`（`0xC0` B，21 字段）与宿主 `mdl::RigidRecord` 在总大小、前 15 个字段、`body`（`0x78`）及 `world_matrix_inv`（`0x80`）完全一致，但因宿主 `RigidRecord::keyData` 为 8 字节 `void*`（`0x60..0x67`）而参考头 `MMDRigidBodyData::body_serial` 为 4 字节 `int`（`0x60..0x63`），导致 **`linear_damping / angular_damping / restitution / friction` 存在 4 字节偏移差**（参考头 `0x64/0x68/0x6C/0x70` vs 宿主 `0x68/0x6C/0x70/0x74`）。已在 [legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp) 中用 4 条显式 `static_assert` 锁定该差异并在台账中标注：**后续刚体表投影严禁整块 `memcpy`，必须按字段显式转换**。

## 变更概要

1. **交叉断言补充**（[legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp)）：
   - 新增 `MMDJointData` ↔ `mdl::JointRecord`（总大小 + 15 字段）、`MMDRigidBodyData` ↔ `mdl::RigidRecord`（总大小 + 17 同偏移字段 + 4 条 4B 差异锁定断言）以及 `MMDMainData::play[0..3].{index,active}` ↔ `App::{camera,light,shadow,gravity}Track{Cursor,Active}` 交叉断言。
2. **台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 53 项并重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)：
     - `D3DXQUATERNION::x/y/z/w`（4 项）→ `已验证`。
     - `mmp::MMDMainData::(anonymous@2205)` 及其 `index`/`active`（3 项）→ `部分实现`。
     - `MMDJointData`（16 项）、`MMDRigidBodyData`（22 项）、`MMDMaterialData` 剩余 3 字段、`MMDVertexBase` 3 字段、`MMDEdgeVertex` 2 字段（共 46 项）→ `仅布局核对`。

## 定向验证结果

- 增量构建与 CTest：`legacy_memory_layout`（27 checks）、`legacy_memory_layout_d3dx`（107 checks）、`legacy_memory_layout_nod3dx`（27 checks）→ **3/3 PASS**。
- 契约审计：`tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` **2,114 项完全一致**（`已验证: 204`、`部分实现: 656`、`仅布局核对: 692`、`待核查: 562`）。
