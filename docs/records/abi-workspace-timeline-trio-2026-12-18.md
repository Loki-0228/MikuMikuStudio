# L2 工作区画布接管扩展至时间轴三件套（4 槽）

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 L2 面板替换目标。接续[时间轴网格工作区画布接管](abi-workspace-timeline-grid-2026-12-18.md)。本页记录的扩展属于 MMS 内部四槽化，**零 ABI 结构体或虚表尺寸变更**，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 公开契约与提供端实现

- **零 ABI 破坏**：[ui_workspace.h](../../sdk/mms/include/mms/ui_workspace.h) 中 `MmsUiWorkspaceApiV1`（56 字节）与 `MmsUiCanvasGeometryApiV1`（40 字节）保持原布局不变，更新注释说明 `mms.ui.workspace` 1.0 支持独立或同时接管 4 个原生画布：插值曲线图（槽位 0）、时间轴关键帧网格（槽位 1）、时间轴标尺（槽位 2）与时间轴轨道名称列（槽位 3）。三个时间轴部件共用 `queryCanvas` 返回的非零 `contentRevision`（基于 `scrollRevision` 与 `rowsRevision` 混合），当前均要求 `partCount == 0`。
- **目录裁剪与四槽存储**：[ui_catalog.cpp](../../src/plugins/ui_catalog.cpp) 的 `PresentationGeometry` 为 `MMS_UI_TIMELINE_GRID` / `RULER` / `TRACKS` 返回客户端裁剪后的 `HostCurveClip{rightPx, bottomPx}`。[ui_paint.hpp](../../src/plugins/ui_paint.hpp) 新增 `kCanvasTimelineRuler = 2`、`kCanvasTimelineTracks = 3` 并将 `kCanvasSlots` 设为 `4`（`ui_paint.cpp` 复用既有 `std::array` 循环，零改动）。
- **四槽输入路由与主窗绘制**：[ui_workspace_canvas.inc](../../src/plugins/ui_workspace_canvas.inc) 在 `CanvasSource` 中映射三个时间轴部件，并将 `CanvasCurrent` 中的槽位比对泛化为 `current->slot == slot`。滚动/行变化同步淘汰三个时间轴槽位而不影响插值画布。[wm_paint.cpp](../../src/window/wm_paint.cpp) 在 `PanelDC()` 与边缘恢复之后依次绘制 `hits.grid`（槽位 1）、`hits.ruler`（槽位 2）与 `hits.tracks`（槽位 3）的裁剪矩形，失效或失败时即时无闪烁回退原生绘制。

## 定向验收

所有 10 组隔离非输入桌面真实窗口 DLL 用例均使用同一构建产物（`ui_catalog_host_tests` `a51d96366c0b`、`ui_catalog_probe.dll` `001f8032601e`、`MMDFacade.dll` `c0ef355929ba`；同步增量构建 `MikuMikuStudio.exe` `d4421887eafd`）。

| 检查 | 结果与覆盖范围 |
| --- | --- |
| C/C++ 布局与 SDK 契约 | `ui_catalog_c_layout` 与 `ui_catalog_sdk_tests`（281 项）全部通过。 |
| UI 目录与工作区路由契约 | `ui_catalog_tests` 通过 **45 组、26,482 项**检查，验证 4 槽并发挂载（跨两客户端）、三部件 `partCount > 0` 拒绝、`OWNED`/`OCCUPIED`、只读观察者零部件映射读取、以及滚动仅淘汰三个时间轴槽位而保留插值画布。 |
| 隔离桌面真实 DLL（[8 组权限与混合模型](../../build/modern/workspace-trio-01a26bf5/ui-verified/summary.json)） | `members`（13,966 项）、`reference`（13,913 项）、`settings`（268 项）、`handles`（319 项）、`noinput`（480 项）、`nocommand`（299 项）、`safe-ui`（229,208 项）与 `workspace-disabled`（229,230 项，验证禁用策略下三部件均返回 `MMS_UI_CANVAS_DISABLED` 且 `mountCanvas` 返回 `MMS_E_UNSUPPORTED`）全部通过。 |
| 隔离桌面真实 DLL（[PMX / PMD](../../build/modern/workspace-trio-01a26bf5/ui-models/summary.json)） | `pmx`（230,823 项）与 `pmd`（230,880 项）均通过 `Timeline DLL workspace grid PASS: mounted trio`（覆盖三件套同时挂载、`OWNED`、跨插件 `ui_canvas_reader.dll` 读取零部件映射、`presentCanvas`、`applyScroll` 滚动淘汰与 `contentRevision` 推进、重新挂载与释放）。 |
| 参考头声明审计 | `tools/audit_mmd_plugin_contract.py` 输出（[coverage-check.json](../../build/modern/workspace-trio-01a26bf5/coverage-check.json)）与 `docs/abi/mmd-plugin-coverage.json` 逐字节一致。 |

## 剩余范围

时间轴替换画布的语义部件 ID 映射（`partCount > 0`）、面板整块替换与布局空间释放、停靠树/跨屏 DPI 浮窗、活动模型/模式切换 ABI 以及旧坐标写入转发仍待后续推进。
