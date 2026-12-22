# Round 13B：`WinAPIHooker` / `FuncBinderImpl` / `IFuncBinderImpl` / `get_call_type` 契约验证与台账收口

## 变更概要

1. **补齐模板/调用约定与空闲实例契约测试**：
   - 在 [legacy_winapi_hook_tests.cpp](../../tests/plugins/legacy_winapi_hook_tests.cpp) 中新增编译期与运行期检查：
     - `mmp::detail::get_call_type::args` 与 `getArgTypeList` 对 `__cdecl`、`__stdcall`、`__thiscall`、`__vectorcall` 四种调用约定函数指针类型的参数萃取验证。
     - `mmp::WinAPIHooker<T>` 别名同型、`WinAPIHookerImpl::Result`（含 `__cdecl` 与 `__vectorcall`）、默认可构造、禁用拷贝构造（`= delete`）、未挂钩空闲实例 `reset()` / 析构零改写请求验证。
     - `mmp::detail::IFuncBinderImpl` 抽象基类与虚析构契约、`mmp::detail::FuncBinderImpl` 继承 `IFuncBinderImpl` 与 `std::enable_shared_from_this` 契约。
2. **诚实分级更新台账与重新审计**：
   - 更新 [mmd-plugin-status.json](../abi/mmd-plugin-status.json) 并重跑 `tools/audit_mmd_plugin_contract.py` 生成 [mmd-plugin-coverage.json](../abi/mmd-plugin-coverage.json)：
     - **9 项纯头文件类型/元编程声明**由 `待核查` 升至 `已验证`（`get_call_type::args` 4 个重载、`getArgTypeList`、`WinAPIHookerImpl` 前置声明、`WinAPIHookerImpl::Result`、`WinAPIHookerImpl` 删除拷贝构造、`mmp::WinAPIHooker` 别名）。
     - **22 项运行期绑定/挂钩封装声明**由 `待核查` 升至 `部分实现`（`IFuncBinderImpl`、`FuncBinderImpl` 与 `WinAPIHookerImpl<Func, void(*)(Args...)>` 及其成员函数/字段），与既有 `RewriteFunction`、`IFuncBinderImpl::addPrev`、`deleteFunc` 保持一致口径（隔离合规宿主实测通过，生产端仍受文件分发白名单与主线程归属约束）。

## 定向验证结果

- 增量构建：`cmake --build MMS-ABI/build/modern --config Release --target legacy_winapi_hook_tests legacy_hook_binder_tests` → PASS（0 error）。
- 定向 CTest：`ctest --test-dir MMS-ABI/build/modern -C Release -R "^(legacy_winapi_hook|legacy_hook_binder|legacy_rewrite_owner|legacy_rewrite_execution)$" -V --output-on-failure` → **4/4 PASS**：
  - `legacy_rewrite_owner`: `PASS 32 rewrite ownership checks; 25 accepted and 11 rejected reference requests`
  - `legacy_rewrite_execution`: `PASS 43 replacement execution checks`
  - `legacy_winapi_hook`: `PASS 384 process snapshot / reference WinAPIHooker checks; 75 public provider rewrites`
  - `legacy_hook_binder`: `PASS 38 reference-header binder checks; 2000 parallel chains`
- 契约审计：`python tools/audit_mmd_plugin_contract.py D:\MMD-Next\refs\mmd_plugin.h --deps build/modern/fixed-budget-01a26bf5/audit-deps --status docs/abi/mmd-plugin-status.json --output docs/abi/mmd-plugin-coverage.json` → **2,114 项完全一致**（`已验证: 80`、`部分实现: 649`、`仅布局核对: 65`、`待核查: 1320`）。
