# L2 工作区时间轴三件套语义部件 ID 验收

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 ABI-05。接续[时间轴三件套工作区画布接管](abi-workspace-timeline-trio-2026-12-18.md)。本页记录的语义部件 ID 属于 MMS 扩展，零 ABI 结构体/虚表布局变更，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 契约与实现摘要

- **按槽语义部件 ID（[ui_workspace.h](../../sdk/mms/include/mms/ui_workspace.h)）**：所有结构体尺寸与偏移保持不变（`MmsUiCanvasStateV1` 32B、`MmsUiCanvasPartV1` 56B、`MmsUiCanvasFrameV1` 96B、`MmsUiCanvasMapV1` 72B、`MmsUiCanvasGeometryApiV1` 40B、`MmsUiWorkspaceApiV1` 56B）。新增：
  - `ruler`（槽 2，最多 3 项）：`MMS_UI_TIMELINE_PART_PLAYHEAD`（`0x101u`）、`MMS_UI_TIMELINE_PART_PLAYHEAD_LINE`（`0x102u`）、`MMS_UI_TIMELINE_PART_RULER_TRACK`（`0x103u`）。
  - `grid`（槽 1，最多 4 项）：`MMS_UI_TIMELINE_PART_GRID_PLAYHEAD`（`0x201u`）、`MMS_UI_TIMELINE_PART_SELECTION_BOX`（`0x202u`）、`MMS_UI_TIMELINE_PART_ANCHOR_KEY`（`0x203u`）、`MMS_UI_TIMELINE_PART_DRAG_PREVIEW`（`0x204u`）。
  - `tracks`（槽 3，最多 2 项）：`MMS_UI_TIMELINE_PART_ACTIVE_TRACK`（`0x301u`）、`MMS_UI_TIMELINE_PART_TRACK_HEADER`（`0x302u`）。
- **宿主实现（零堆分配）**：
  - [ui_paint.hpp](../../src/plugins/ui_paint.hpp) 新增共享 `UiPaintLayers::ValidCanvasPartId(slot, id)`。
  - [ui_paint.cpp](../../src/plugins/ui_paint.cpp) 将 `CanvasParts::parts` 扩展为固定 `std::array<MmsUiCanvasPartV1, 4>`，按槽校验 ID 合法性与跨全表去重，保留原有全画布边界校验、裁剪中心过滤与右下边界裁剪逻辑。
  - [ui_workspace_canvas.inc](../../src/plugins/ui_workspace_canvas.inc) 在 `CanvasPart`（`locate`）中复用 `ValidCanvasPartId(slot, id)`；跨槽 ID 返回 `MMS_E_ARGUMENT`，本帧未发布的合法 ID 返回 `MMS_E_NOT_FOUND`，`hitTest` 重叠返回 `MMS_E_CONFLICT`。

## 验证证据

产物 SHA-256（前 12 位）：`ui_catalog_host_tests.exe` `da523b080107`、`ui_catalog_probe.dll` `aba0ee71c7f6`、`MMDFacade.dll` `d4839f69a1cf`、`MikuMikuStudio.exe` `37217bf39587`。

| 检查项 | 结果 |
| --- | --- |
| C 布局断言 | `ui_catalog_c_layout` 通过（全部结构体与函数表尺寸/偏移不变）。 |
| C++ SDK 契约 | `ui_catalog_sdk_tests` 通过 281 项检查。 |
| UI 目录与工作区契约 | `ui_catalog_tests` 通过 45 组、26,527 项检查，覆盖三部件同时发布语义部件、跨槽 ID 拒绝、重复 ID 拒绝、`locate`（命中/缺失/跨槽）、`hitTest`（命中/未命中/重叠冲突）、`partCount == 0` 清空与滚动淘汰。 |
| 隔离非输入桌面真实窗口 DLL（8 用例） | `build/modern/workspace-parts-01a26bf5/ui-verified/summary.json` 8/8 通过（`members` 18,130、`reference` 17,866、`settings` 274、`handles` 325、`noinput` 492、`nocommand` 305、`safe-ui`、`workspace-disabled` 233,965）。 |
| 隔离非输入桌面真实窗口 DLL（2 用例） | `build/modern/workspace-parts-01a26bf5/ui-models/summary.json` 2/2 通过（`pmx`、`pmd` 235,533）。（注：首次与 8 用例并行时 `pmx` 在 `input-after-scale` 出现一次像素读取争抢未命中，单独串行复跑 2/2 稳定通过。） |
| 声明覆盖审计 | `tools/audit_mmd_plugin_contract.py` 与 `mmd-plugin-status.json` 完全一致（2,114 项：`已验证: 39`、`部分实现: 623`、`仅布局核对: 69`、`待核查: 1383`）。 |
