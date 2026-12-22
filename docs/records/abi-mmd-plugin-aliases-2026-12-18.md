# Round 13C：清零 `虚函数回调`、`类型前置声明` 与 `别名` 全部 `待核查`（+83 `已验证`）

## 变更概要

1. **三分支编译期 + 运行期契约测试补充**（[legacy_memory_layout_tests.cpp](../../tests/legacy_memory_layout_tests.cpp)）：
   - `MMDPluginDLL1::~MMDPluginDLL1`（L76，最后 1 项 `待核查` 虚函数回调）：补充 `std::has_virtual_destructor_v<MMDPluginDLL1>` 与派生类多态 `delete` 析构计数实测。
   - `ID3DXEffect`（L37）、`btDiscreteDynamicsWorld`（L948）、`mmp::MMDPhysicsManager`（L1345）（全部 3 项 `待核查` 类型前置声明）：补充 `sizeof(T*) == 8` 与三分支（含 `nod3dx` 退化分支）不透明指针往返实测。
   - 全部 79 项 `mmp::HookEffect*PF`（L666–L824，`#ifdef MMDPLUGIN_D3DX9_HOOK` 分支下的函数指针 `using` 别名）：在 `legacy_memory_layout_d3dx_tests` 中逐项编译期断言 `std::is_pointer_v<T> && std::is_function_v<std::remove_pointer_t<T>>` 并执行运行期函数指针地址往返检查（仅验收别名本身，对应 `HookEffect*` 挂钩函数状态独立维护）。
2. **台账与审计同步**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 83 项为 `已验证` 并重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)。
   - `refs/mmd_plugin.h` 全部 11 个声明类别中已有 **8 个类别实现 `待核查 = 0`**（`枚举值`、`预处理契约`、`常量或变量`、`函数`、`局部导入声明`、`虚函数回调`、`类型前置声明`、`别名`）。

## 定向验证结果

- 增量构建：`cmake --build MMS-ABI/build/modern --config Release --target legacy_memory_layout_tests legacy_memory_layout_d3dx_tests legacy_memory_layout_nod3dx_tests` → PASS（0 error）。
- 定向 CTest：`ctest --test-dir MMS-ABI/build/modern -C Release -R "^legacy_memory_layout" -V --output-on-failure` → **3/3 PASS**：
  - `legacy_memory_layout`: `MMD reference layouts and 25 helper/enum/preprocessor checks passed`
  - `legacy_memory_layout_d3dx`: `MMD reference layouts and 105 helper/enum/preprocessor checks passed`
  - `legacy_memory_layout_nod3dx`: `MMD reference layouts and 25 helper/enum/preprocessor checks passed`
- 契约审计：`python tools/audit_mmd_plugin_contract.py D:\MMD-Next\refs\mmd_plugin.h --deps build/modern/fixed-budget-01a26bf5/audit-deps --status docs/abi/mmd-plugin-status.json --output docs/abi/mmd-plugin-coverage.json` → **2,114 项完全一致**（`已验证: 163`、`部分实现: 649`、`仅布局核对: 65`、`待核查: 1237`）。
