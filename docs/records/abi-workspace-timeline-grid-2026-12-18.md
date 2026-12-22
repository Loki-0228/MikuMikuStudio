# L2 工作区画布接管扩展至原生时间轴网格

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 L2 面板替换目标。接续[播放头与编辑模式及受控跳转](abi-timeline-seek-2026-12-18.md)。本页记录的扩展属于 MMS 内部双槽化，**零 ABI 结构体或虚表尺寸变更**，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 公开契约与提供端实现

- **零 ABI 破坏**：[ui_workspace.h](../../sdk/mms/include/mms/ui_workspace.h) 中 `MmsUiWorkspaceApiV1`（56 字节）与 `MmsUiCanvasGeometryApiV1`（40 字节）保持原布局不变，仅更新注释说明 `mms.ui.workspace` 1.0 支持独立或同时接管两个原生画布：插值曲线图（槽位 0）与原生时间轴关键帧网格（`mms.catalog.main.hotspot.timeline.grid`，槽位 1）。时间轴网格的 `contentRevision` 由 `queryCanvas` 返回（基于 `scrollRevision` 与 `rowsRevision` 混合且保证非零），当前要求 `partCount == 0`；标尺（`ruler`）与轨道名称列（`tracks`）返回 `MMS_E_UNSUPPORTED`。
- **目录裁剪与双槽绘制存储**：[ui_catalog.cpp](../../src/plugins/ui_catalog.cpp) 的 `PresentationGeometry` 为 `MMS_UI_TIMELINE_GRID` 返回客户端裁剪后的 `HostCurveClip{rightPx, bottomPx}`。[ui_paint.hpp](../../src/plugins/ui_paint.hpp) 与 [ui_paint.cpp](../../src/plugins/ui_paint.cpp) 将画布存储、语义部件表与 `presentationRevision` 从单槽扩展为 2 个独立槽位（`kCanvasCurve = 0`、`kCanvasTimelineGrid = 1`），`Replay` 跳过任意被接管画布上的普通覆盖层，`Retire` / `Validate` 仅清理对应客户端或失效槽位，既有像素预算（单画布 4M、单插件 16M、全局 32M）不变。
- **双槽输入路由与主窗绘制**：[ui_workspace_canvas.inc](../../src/plugins/ui_workspace_canvas.inc) 与 [ui_input.cpp](../../src/plugins/ui_input.cpp) 将独占画布路由扩展为 2 槽，两画布互不阻塞，且滚动/行变化仅淘汰时间轴网格槽位而不影响插值画布。[plugin_runtime.hpp](../../include/mikumikustudio/plugin_runtime.hpp)、[integration.cpp](../../src/plugins/integration.cpp) 与 [wm_paint.cpp](../../src/window/wm_paint.cpp) 为 `PaintWorkspaceCanvas` 增加显式 `slot` 参数（保证待发布布局 1px 偏移时精确淘汰对应槽位），在 `PanelDC()` 与边缘恢复之后绘制 `layout.TimelineHits(side).grid` 裁剪矩形（槽位 1），失效或失败时即时无闪烁回退至原生 `PanelDC()` 网格。

## 定向验收

所有 10 组隔离非输入桌面真实窗口 DLL 用例共用相同的生产插件与宿主依赖（`ui_catalog_probe.dll` `50cd3a5f2f4e`、`MMDFacade.dll` `c0ef355929ba`、`MikuMikuStudio.exe` `71b1980d6017`；`ui-models` 仅因 `ui_timeline_scroll_checks.inc` 改用独立只读 `ui_canvas_reader.dll` 调用 `canvasReadMap` 而重编 `ui_catalog_host_tests.exe`：`a2a17ab0308a`，`ui-verified` 为 `9e73df6cf7b4`，两者之间零生产代码改动）。

| 检查 | 结果与覆盖范围 |
| --- | --- |
| C/C++ 布局与 SDK 契约 | `ui_catalog_c_layout` 与 `ui_catalog_sdk_tests`（281 项）全部通过。 |
| UI 目录与工作区路由契约 | `ui_catalog_tests` 通过 **45 组、26,479 项**检查（+1 组、+35 项），含新增 `WorkspaceTimelineGridContracts`（`ruler`/`tracks` 拒绝、非零 `partCount` 拒绝、两客户端同时接管插值画布与时间轴网格、`OWNED`/`OCCUPIED`、只读观察者零部件映射读取、滚动仅淘汰网格槽位而保留插值画布）。 |
| 隔离桌面真实 DLL（[8 组权限与混合模型](../../build/modern/workspace-grid-01a26bf5/ui-verified/summary.json)） | `members`（13,962 项）、`reference`（13,891 项）、`settings`（268 项）、`handles`（319 项）、`noinput`（478 项）、`nocommand`（299 项）、`safe-ui`（228,761 项）与 `workspace-disabled`（228,745 项，验证禁用策略下 `MMS_UI_CANVAS_DISABLED` 与 `mountCanvas` 返回 `MMS_E_UNSUPPORTED`）全部通过。 |
| 隔离桌面真实 DLL（[PMX / PMD](../../build/modern/workspace-grid-01a26bf5/ui-models/summary.json)） | `pmx`（230,427 项）与 `pmd`（230,311 项）均通过 `Timeline DLL workspace grid PASS: mounted`（覆盖 `ruler` 拒绝、过期 `contentRevision` 拒绝、挂载、`OWNED`、跨插件 `ui_canvas_reader.dll` 读取零部件映射、`presentCanvas`、`applyScroll` 滚动淘汰与 `contentRevision` 推进、重新挂载与 `releaseCanvas`）。 |
| 参考头声明审计 | `tools/audit_mmd_plugin_contract.py` 输出（[coverage-check.json](../../build/modern/workspace-grid-01a26bf5/coverage-check.json)）与 `docs/abi/mmd-plugin-coverage.json` 逐字节一致。 |

## 剩余范围

时间轴网格替换画布的语义部件 ID 映射（`partCount > 0`）、`ruler` / `tracks` 整块替换与布局空间释放、跨屏 DPI / 浮窗与旧坐标写入转发仍待后续推进。
