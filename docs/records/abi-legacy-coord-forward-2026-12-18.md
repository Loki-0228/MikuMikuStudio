# Round 14A：基于通用 UI 框架的受控旧坐标双向映射与写入转发

## 变更概要

1. **纯公开 ABI 兼容层旧坐标双向解析与转发器**：
   - 新增 [legacy_ui_coord_forward.hpp](../../src/plugins/legacy_ui_coord_forward.hpp) 与 [legacy_ui_coord_forward.cpp](../../src/plugins/legacy_ui_coord_forward.cpp)，不依赖全窗等比缩放、固定偏移或宿主私有内存，全部经公开 MMS ABI（`mms.ui.geometry`、`mms.ui.timeline`、`mms.ui.curve`、`mms.ui.canvas.geometry` 及实际视口矩形）解析：
     - **原版 9.32 参考空间解析（`ParseClassicMmdClientPoint`）**：按原版 9.32 参考布局区分 `TimelineRuler`、`TimelineTracks`、`TimelineGrid`、`CurvePlot`、`Viewport` 五类已知区域，时间轴按 `(frame, row)`、插值区按 `[0, 127]` 速率坐标与控制点、视口按实际内容矩形归一化 UV 表达；分隔线（`x == 20`、`y == 160`）与区域外严格返回 `OutsideRegion`。
     - **正向语义解析（`ResolveLegacyCoordForward`）**：通过稳定元素身份、`instanceGeneration` / `projectEpoch` 与 `geometryRevision` / `scrollRevision` / `rowsRevision` / `curveRevision` 定位当前 MMS 组件；支持 L2 替代画布接管（`mms.ui.canvas.geometry`）与 L3 嵌入视口；对折叠组头返回 `AmbiguousTarget`，对隐藏/未发布/替代画布未发布部件返回 `TargetHiddenOrUnpublished`，对锁定手柄返回 `TargetBlocked`，对过期修订返回 `StaleRevision`。
     - **受控类型化写入转发（`ForwardLegacyTimelineRulerSeek` / `ForwardLegacyTimelineScroll`）**：严格经公开 `mms.ui.timeline.seekFrame` / `applyScroll` 执行类型化命令，不伪造原始 `WM_LBUTTONDOWN`；权限不足返回 `PermissionDenied` 且不产生误写。
     - **逆向坐标回传（`ResolveLegacyCoordInverse`）**：从当前 MMS 客户区像素（含 100%–200% DPI、负屏幕坐标、滚动、L2 替代画布、L3 嵌入视口）命中实时语义目标后精确反算回原版 9.32 参考客户区坐标。
     - **拖动捕获生命周期（`LegacyCoordDragSession`）**：`Begin` 锁定目标身份与修订，`Move` 越出区域时保持捕获目标不误切，在 `StaleRevision` / `TargetHiddenOrDestroyed` / `EscapeKey` / `FocusLost` / `PluginUnload` 时按契约取消并释放。
2. **定向全场景契约与性能测试**：
   - 新增 [legacy_ui_coord_forward_tests.cpp](../../tests/legacy_ui_coord_forward_tests.cpp) 并在 [plugin_abi.cmake](../../cmake/plugin_abi.cmake) 注册 `legacy_ui_coord_forward_tests`（CTest `legacy_ui_coord_forward`）。

## 定向验证结果

- 增量构建：`cmake --build MMS-ABI/build/modern --config Release --target legacy_ui_coord_forward_tests` → PASS（0 error）。
- 定向 CTest：`ctest --test-dir MMS-ABI/build/modern -C Release -R "^legacy_ui_coord_forward$" -V --output-on-failure` → **1/1 PASS**：
  - `PASS 75 legacy_ui_coord_forward checks`（覆盖默认 100%、150%/200% DPI、负屏幕坐标 `(-1920, -1080)`、滚动偏移、隐藏区域、L2 替代画布接管与冲突/缺件拒绝、L3 嵌入视口与隐藏拒绝、折叠组歧义拒绝、过期修订/锁定手柄/越权拒绝、类型化 seek/scroll 转发及拖动捕获取消）。
  - 性能实测：`PERF: 20000 forward+inverse pairs in 14859 us (0.74295 us/pair)`，且 `activeSnapshots == 0`（零快照句柄泄漏）。
- 契约审计：原版声明覆盖率与 MMS 扩展验收分开统计，维持 `2,114` 项完全一致（`已验证: 80`、`部分实现: 649`、`仅布局核对: 65`、`待核查: 1320`）。
