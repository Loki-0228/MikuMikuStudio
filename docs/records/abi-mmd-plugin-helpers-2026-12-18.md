# Round 13A：`mmd_plugin.h` 枚举、自包含辅助工具、三分支预处理契约与 4 个 `MMDMainData` 字段收口

## 变更概要

1. **三分支预处理与 POD 退化编译验证**：
   - 在 [plugin_abi.cmake](../../cmake/plugin_abi.cmake) 中新增 `legacy_memory_layout_nod3dx_tests`（不引入 `third_party/dxsdk-d3dx/include`，定义 `MMS_TEST_EXPECT_NO_D3DX`），与既有的 `legacy_memory_layout_tests`（`__has_include(<d3dx9math.h>)`）及 `legacy_memory_layout_d3dx_tests`（`MMDPLUGIN_D3DX9_HOOK`）组成完整三分支覆盖。
   - 三个目标均引入 `sdk/mms/include`，用于在编译期直接交叉校验 `mmp::SelectBoneType` 与 `sdk/mms/include/mms/timeline.h` 的 `MMS_EDIT_MODE_*` 枚举值。
2. **编译期 + 运行期契约测试**：
   - 在 [legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp) 中补齐 23 项运行期断言及对应 `static_assert`，覆盖：
     - 7 项 `预处理契约`：`MMDPLUGIN_HAVE_D3DX_TYPES`（L19 / L23 / L27 / L35 `#undef`）、`MMD_PLUGIN_API`（L39）、`MMD_DLL_FUNC_API`（L41 `dllexport`；L43 `dllimport` 由 `legacy_hook_binder` 实测覆盖）。
     - 3 项无 D3DX 退化 POD 声明：`D3DXMATRIX`、`D3DXVECTOR3`、`D3DXQUATERNION`（由 `legacy_memory_layout_nod3dx` 实测）。
     - 10 项 `枚举值` + `mmp::SelectBoneType`：`mmp::MMDMaterialData::kFlagDoubleSided..kFlagEdge`（`0x01..0x10`，`unsigned char`）与 `mmp::SelectBoneType::Select..Move`（`0..4`，`int`，与 `MMS_EDIT_MODE_SELECT..MOVE` 对齐）。
     - 数学与路径工具：`mmp::eps`、`mmp::compare`、`mmp::Float3`（及 `x`/`y`/`z`/`operator==`/`operator!=`）、`mmp::a`（`12592`）、`mmp::filesystem`、`mmp::getDLLPath`。
3. **诚实台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 并重新运行 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)：
     - 32 项自包含声明由 `待核查` 升至 `已验证`（`已验证: 39 -> 71`，`待核查: 1383 -> 1351`）。
     - 4 项已有 Rounds 2/3/6 公开 ABI 实测的 `MMDMainData` 字段（`select_model`、`select_bone_type`、`now_frame`、`view_left_frame`）由 `仅布局核对` 升至 `部分实现`（`仅布局核对: 69 -> 65`，`部分实现: 623 -> 627`）；旧插件直接内存写回仍留待后续收口。

## 定向验证结果

- 增量构建：`cmake --build MMS-ABI/build/modern --config Release --target legacy_memory_layout_tests legacy_memory_layout_d3dx_tests legacy_memory_layout_nod3dx_tests legacy_hook_binder_tests` → PASS（0 error）。
- 定向 CTest：`ctest --test-dir MMS-ABI/build/modern -C Release -R "^(legacy_memory_layout|legacy_memory_layout_d3dx|legacy_memory_layout_nod3dx|legacy_hook_binder)$" -V --output-on-failure` → **4/4 PASS**：
  - `legacy_hook_binder`: `PASS 38 reference-header binder checks; 2000 parallel chains`
  - `legacy_memory_layout`: `MMD reference layouts and 23 helper/enum/preprocessor checks passed`
  - `legacy_memory_layout_d3dx`: `MMD reference layouts and 23 helper/enum/preprocessor checks passed`
  - `legacy_memory_layout_nod3dx`: `MMD reference layouts and 23 helper/enum/preprocessor checks passed`
- 契约审计：`python tools/audit_mmd_plugin_contract.py D:\MMD-Next\refs\mmd_plugin.h --deps build/modern/fixed-budget-01a26bf5/audit-deps --status docs/abi/mmd-plugin-status.json --output docs/abi/mmd-plugin-coverage.json` → **2,114 项完全一致**（`已验证: 71`、`部分实现: 627`、`仅布局核对: 65`、`待核查: 1351`）。
