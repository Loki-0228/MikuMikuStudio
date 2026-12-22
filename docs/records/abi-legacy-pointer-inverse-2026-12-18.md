# Round 14C：生产兼容层 `ReadFacadePointerState` 与 `ObserveMouse` 接入旧坐标逆变换回传

## 变更概要

1. **新增 `TranslateLivePointerStateToClassic` 并统一归入 `mms_plugin_runtime`**：
   - 在 [legacy_ui_coord_forward.hpp](../../src/plugins/legacy_ui_coord_forward.hpp) 与 [legacy_ui_coord_forward.cpp](../../src/plugins/legacy_ui_coord_forward.cpp) 中实现 `TranslateLivePointerStateToClassic`，对 `MmsUiPointerStateV1` 的 `(xPx, yPx)` 与 `(previousXPx, previousYPx)` 执行 `ResolveLegacyCoordInverse`，命中已知区域时回写经典 9.32 客户区整数坐标，区域外保持原值不变。
   - 在 [plugin_abi.cmake](../../cmake/plugin_abi.cmake) 中将 `src/plugins/legacy_ui_coord_forward.cpp` 加入 `mms_plugin_runtime`，并移除 [CMakeLists.txt](../../CMakeLists.txt) 中 `ui_catalog_host_tests` 的重复源文件条目。
2. **生产兼容层两条指针路径接线**：
   - [integration.cpp](../../src/plugins/integration.cpp)（`ReadFacadePointerState`）：默认布局下零额外开销；当 `owner->shellActive || owner->hiddenWorkspaceRegions != 0` 时，基于主窗口实时 `ViewportRect()` 与 `GetClientRect()` 自动将 `MMDMainData::mouse_x / mouse_y / pre_mouse_x / pre_mouse_y` 逆变换回原版 9.32 视口语义空间。
   - [legacy_mmd_plugin.cpp](../../src/plugins/legacy_mmd_plugin.cpp)（`ObserveMouse`）：当 `mouse.hwnd == host->window && (host->app->shellActive || host->app->hiddenWorkspaceRegions != 0)` 时，在本地 `MOUSEHOOKSTRUCT` 副本上经 `ScreenToClient` → `ResolveLegacyCoordInverse` → `ClientToScreen` 完成逆变换后再派发给旧插件 `MouseProc`，绝不修改系统钩子原始结构。
3. **测试补充**（[legacy_ui_coord_forward_tests.cpp](../../tests/legacy_ui_coord_forward_tests.cpp)）：
   - 新增 `TestTranslateLivePointerStateToClassic`，验证 L3 壳嵌入视口 `(80, 60, 560, 380)` 指针逆变换及区域外原值保留。

## 定向验证结果

- 增量构建：`cmake --build MMS-ABI/build/modern --config Release --target legacy_ui_coord_forward_tests MikuMikuStudio` → PASS（0 error）。
- 定向 CTest：`ctest --test-dir MMS-ABI/build/modern -C Release -R "^legacy_ui_coord_forward$" -V --output-on-failure` → **1/1 PASS**（81 checks；`PERF: 20000 forward+inverse pairs in 10041 us (0.50205 us/pair)`）。
- 隔离桌面兼容层回调回归：`python MMS-ABI/tests/plugins/run_mmdfacade_callbacks.py --build MMS-ABI/build/modern --modes duplicate-zh --private-desktop` → **9/9 PASS**（`build/mmdfacade-callbacks-ae3g8wb3/summary.json`）。
