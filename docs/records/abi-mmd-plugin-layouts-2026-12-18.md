# Round 13D：核心接口/材质/顶点/灯光类型核验与全部 614 项 `布局断言` 诚实分级收口

## 变更概要

1. **核心类型编译期 + 运行期契约补充**（[legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp)）：
   - `MMDPluginDLL1` / `MMDPluginDLL2` / `MMDPluginDLL3`：验证继承链 `DLL3 -> DLL2 -> DLL1` 与多态虚析构，关联 `run_mmdfacade_callbacks.py`（27/27）与 `legacy_scene_dispatch`（62/62）运行期证据 → `部分实现`。
   - `mmp::MMDMaterialData::::`（匿名标志枚举）与 `mmp::MMDLight9`（对照 `D3DLIGHT9` 逐字节 `memcpy` 往返实测）→ `已验证`。
   - `mmp::MMDMaterialData`（11 个字段与大小交叉断言 + `legacy_scene_memory` 只读投影）→ `部分实现`。
   - `mmp::MMDVertexBase`（32B）与 `mmp::MMDEdgeVertex`（16B）→ `仅布局核对`。
   - 补充 `D3DMATERIAL9`、`D3DPRESENT_PARAMETERS`、`RECT`、`SCROLLINFO`、`LOGFONTA`、`WINDOWPLACEMENT` 运行期大小校验。
2. **全部 614 项 `待核查` `布局断言` 诚实分级收口（`布局断言` `待核查: 614 → 0`）**：
   - 纯 Win32 / D3D9 / `Float3` / `MMDLight9` 静态断言（35 项）经 MSVC x64 三分支编译 + 运行期大小/往返校验 → `已验证`。
   - 其余 579 项宿主结构体静态断言经三分支编译通过，严格标记为 `仅布局核对`（绝不将编译期偏移断言虚标为运行期 `已验证`）。
   - `refs/mmd_plugin.h` 全部 11 个声明类别中已有 **9 个类别实现 `待核查 = 0`**，剩余 `待核查` 仅剩 `字段`（593 项）与辅助 `类型`（22 项），合计 615 项。

## 定向验证结果

- 增量构建：`cmake --build MMS-ABI/build/modern --config Release --target legacy_memory_layout_tests legacy_memory_layout_d3dx_tests legacy_memory_layout_nod3dx_tests` → PASS（0 error）。
- 定向 CTest：`ctest --test-dir MMS-ABI/build/modern -C Release -R "^legacy_memory_layout" -V --output-on-failure` → **3/3 PASS**：
  - `legacy_memory_layout`: `MMD reference layouts and 27 helper/enum/preprocessor checks passed`
  - `legacy_memory_layout_d3dx`: `MMD reference layouts and 107 helper/enum/preprocessor checks passed`
  - `legacy_memory_layout_nod3dx`: `MMD reference layouts and 27 helper/enum/preprocessor checks passed`
- 契约审计：`python tools/audit_mmd_plugin_contract.py D:\MMD-Next\refs\mmd_plugin.h --deps build/modern/fixed-budget-01a26bf5/audit-deps --status docs/abi/mmd-plugin-status.json --output docs/abi/mmd-plugin-coverage.json` → **2,114 项完全一致**（`已验证: 200`、`部分实现: 653`、`仅布局核对: 646`、`待核查: 615`）。
