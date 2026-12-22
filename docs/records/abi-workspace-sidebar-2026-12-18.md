# L2 左侧时间轴栏隐藏与空间释放租约验收

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 ABI-05。接续[多屏虚拟屏幕坐标与 L2 原生区域隐藏/空间释放租约验收](abi-workspace-regions-2026-12-18.md)。本页记录的 `MMS_UI_WORKSPACE_REGION_SIDEBAR`（`1u`）开放属于 MMS 扩展，零 ABI 结构体/虚表布局变更，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 契约与实现摘要

- **零 ABI 布局变更**：`MmsUiWorkspaceApiV1` 保持 80 字节；[ui_workspace_canvas.inc](../../src/plugins/ui_workspace_canvas.inc) 将 `kSupportedRegions` 扩展为 `MMS_UI_WORKSPACE_REGION_SIDEBAR | MMS_UI_WORKSPACE_REGION_BOTTOM`（`3u`）。获取 `SIDEBAR` 租约时自动淘汰已挂载的时间轴三件套画布（`grid`/`ruler`/`tracks`，`MMS_UI_CANCEL_STALE`）。
- **保持 `SidebarWidth()` 不变**：[main_panel_layout.hpp](../../include/mikumikustudio/main_panel_layout.hpp) 新增 `IsSidebarHidden`、`IsBottomHidden`、`ViewportLeftInset`（隐藏时返回 `0`，否则 `SidebarWidth() + 9`）与 `EffectiveSidebarForViewport`（隐藏时返回 `-9` 使 `CalculateFrameViewport` 左侧边距归零），不修改用户保存的 `SidebarWidth()` / `SidebarRatio()`。
- **视口、插件挂载、绘制与分隔线联动**：
  - [frame_presentation.cpp](../../src/render/frame_presentation.cpp) 与 [ui_viewport_refresh.cpp](../../src/window/ui_viewport_refresh.cpp) 传入 `EffectiveSidebarForViewport(app)`。
  - [ui_viewport_layout.cpp](../../src/window/ui_viewport_layout.cpp) 与 [integration.cpp](../../src/plugins/integration.cpp) 使用 `ViewportLeftInset(app)`，并在 `SetWorkspaceRegionHandler` 中隐藏/恢复左侧原生子控件（`400..429`、`532`、`533`、`558`、`559`，失焦移回主窗）。
  - [native_viewport_history.cpp](../../src/plugins/native_viewport_history.cpp) 允许在隐藏侧栏后回收的左侧区域内接收滚轮事件。
  - [wm_paint.cpp](../../src/window/wm_paint.cpp) 以 `if (!hideSidebar)` 保护侧栏边框、标题、分隔线、`HistoryPanelTitle` 及 `timelineBitmap`/`restoreFringe`/`paintSlot`（同步修复 `HPEN black` 与 `HBRUSH gray` 在隐藏底部时的作用域与释放），黑边矩形改用 `ViewportLeftInset(app)`。
  - [ui_editor_click.cpp](../../src/window/ui_editor_click.cpp) 与 [ui_mousemove.cpp](../../src/window/ui_mousemove.cpp) 在隐藏侧栏时跳过分隔线悬停与拖动。

## 验证证据

产物 SHA-256（前 12 位）：`ui_catalog_host_tests.exe` `78f21214412f`、`ui_catalog_probe.dll` `8d28156fd64f`、`MMDFacade.dll` `d7106453ef3a`、`MikuMikuStudio.exe` `3a0e54d10578`。

| 检查项 | 结果 |
| --- | --- |
| C 布局断言 | `ui_catalog_c_layout` 通过（全部结构体与函数表尺寸/偏移不变）。 |
| C++ SDK 契约 | `ui_catalog_sdk_tests` 通过 281 项检查。 |
| UI 目录与工作区契约 | `ui_catalog_tests` 通过 46 组、26,565 项检查，覆盖 `SIDEBAR | BOTTOM` 并发跨客户端租约与单客户端 `Retire` 仅释放自身租约。 |
| 隔离非输入桌面真实窗口 DLL（8 用例） | `build/modern/workspace-sidebar-01a26bf5/ui-verified/summary.json` 8/8 通过（`members` 18,129、`reference` 17,869、`settings` 277、`handles` 328、`noinput` 489、`nocommand` 308、`safe-ui`、`workspace-disabled` 234,028）。 |
| 隔离非输入桌面真实窗口 DLL（2 用例） | `build/modern/workspace-sidebar-01a26bf5/ui-models/summary.json` 2/2 通过（`pmx`、`pmd` 235,874；含 `BOTTOM` + `SIDEBAR` 组合隐藏与释放、`ViewportLeftInset == 0` 且 `SidebarWidth()` 保持不变）。 |
| 声明覆盖审计 | `tools/audit_mmd_plugin_contract.py` 与 `mmd-plugin-status.json` 完全一致（2,114 项：`已验证: 39`、`部分实现: 623`、`仅布局核对: 69`、`待核查: 1383`）。 |
