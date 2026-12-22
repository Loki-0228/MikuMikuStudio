# 多屏虚拟屏幕坐标与 L2 原生区域隐藏/空间释放租约验收

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 ABI-05。接续[L2 工作区时间轴三件套语义部件 ID 验收](abi-workspace-timeline-parts-2026-12-18.md)。本页记录的 `MMS_UI_GEOMETRY_SCREEN_PX` 与 `mms.ui.workspace` 1.0 区域租约属于 MMS 扩展，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 契约与实现摘要

- **虚拟屏幕物理像素空间（`mms.ui.geometry` 1.0，零布局变更）**：[ui_geometry.h](../../sdk/mms/include/mms/ui_geometry.h) 新增 `MMS_UI_GEOMETRY_SCREEN_PX`（`4u`），支持包含负坐标的多显示器虚拟桌面物理像素。[ui_paint.hpp](../../src/plugins/ui_paint.hpp)/[ui_paint.cpp](../../src/plugins/ui_paint.cpp) 暴露 `UiPaintLayers::Window()`；[ui_catalog.cpp](../../src/plugins/ui_catalog.cpp) 的 `MapPoints` 通过主窗口 `ClientToScreen` 在 `LOCAL_DIP` / `CLIENT_DIP` / `CLIENT_PX` / `SCREEN_PX` 四空间间双向批量转换（未绑定窗口返回 `MMS_E_NOT_READY`，保持原地批量原子性）。
- **L2 原生区域隐藏与空间释放租约（`mms.ui.workspace` 1.0）**：[ui_workspace.h](../../sdk/mms/include/mms/ui_workspace.h) 新增 `MMS_UI_WORKSPACE_REGION_SIDEBAR`（`1u`，预留待后续轮次开放）与 `MMS_UI_WORKSPACE_REGION_BOTTOM`（`2u`），并将 `MmsUiWorkspaceApiV1` 由 56 字节拍扁扩展至 80 字节（偏移 56 `queryRegions`、偏移 64 `acquireRegion`、偏移 72 `releaseRegion`）。
  - 需 `ui.workspace.replace` 且未处于 `--safe-ui` / 禁用原生替换模式（否则返回 `MMS_E_UNSUPPORTED`）。
  - `acquireRegion` 仅接受单个已知位，对未支持的 `SIDEBAR` 返回 `MMS_E_UNSUPPORTED`，跨自身/同行插件独占互斥（`MMS_E_CONFLICT`）；隐藏 `BOTTOM` 时自动淘汰已挂载的插值画布（槽 0，`MMS_UI_CANCEL_STALE`）；宿主回调失败时回滚租约。
  - `releaseRegion`、`Retire(client)` 与 `SetWorkspaceEnabled(false)` 均自动释放并无损恢复底部面板控件显隐、焦点与布局空间。
- **宿主布局与绘制联动**：[mmd_app.hpp](../../include/mikumikustudio/mmd_app.hpp) 新增 `hiddenWorkspaceRegions`；[main_panel_layout.hpp](../../include/mikumikustudio/main_panel_layout.hpp) 在隐藏底部时置 `bottomHeight = 0`、`bottomTop = clientBottom`、`bottomExtra = -kBottomPanelHeight`；[viewport_bounds.hpp](../../include/mikumikustudio/viewport_bounds.hpp) 的 `CalculateFrameViewport` 改为 `std::max(0, 160 + bottomExtension)` 使视口自动回收全部底部高度；[wm_paint.cpp](../../src/window/wm_paint.cpp) 跳过底部面板背景、文字标签与曲线绘制；[integration.cpp](../../src/plugins/integration.cpp) 绑定 `SetWorkspaceRegionHandler` 负责底部原生子控件的隐藏/恢复与 `HandleWindowSize`/`PostViewRefresh`/`InvalidateRect`。

## 验证证据

产物 SHA-256（前 12 位）：`ui_catalog_host_tests.exe` `3c8435e2f701`、`ui_catalog_probe.dll` `8d28156fd64f`、`MMDFacade.dll` `d7106453ef3a`、`MikuMikuStudio.exe` `08227ac68705`。

| 检查项 | 结果 |
| --- | --- |
| C 布局断言 | `ui_catalog_c_layout` 通过（`MmsUiWorkspaceApiV1` 80 字节，偏移 56/64/72）。 |
| C++ SDK 契约 | `ui_catalog_sdk_tests` 通过 281 项检查。 |
| UI 目录与工作区契约 | `ui_catalog_tests` 通过 46 组、26,563 项检查（较上轮 +1 组/+36 项），覆盖 `queryRegions`、`acquireRegion`/`releaseRegion`、`SIDEBAR` 拒绝、非法/多位参数、宿主失败回滚、跨插件独占、禁用与 `Retire` 自动恢复及 `SCREEN_PX` 往返精度。 |
| 视口边界回归 | `small_viewport_bounds_tests` 通过 1,789,781 项检查。 |
| 隔离非输入桌面真实窗口 DLL（8 用例） | `build/modern/workspace-regions-01a26bf5/ui-verified/summary.json` 8/8 通过（`members` 18,135、`reference` 17,885、`settings` 277、`handles` 328、`noinput` 487、`nocommand` 308、`safe-ui`、`workspace-disabled` 233,979；含 `--safe-ui`/禁用态拒绝底部租约）。 |
| 隔离非输入桌面真实窗口 DLL（2 用例） | `build/modern/workspace-regions-01a26bf5/ui-models/summary.json` 2/2 通过（`pmx`、`pmd` 235,792；含 `acquireRegion(BOTTOM)` 释放底部高度、`releaseRegion` 恢复及 `SCREEN_PX` 实窗往返校验；调整了测试中 `CheckTimelineScrollCommands` 与 `geometryAcquire` 的调用顺序以匹配布局变更递增 `geometryRevision` 的契约）。 |
| 声明覆盖审计 | `tools/audit_mmd_plugin_contract.py` 与 `mmd-plugin-status.json` 完全一致（2,114 项：`已验证: 39`、`部分实现: 623`、`仅布局核对: 69`、`待核查: 1383`）。 |

## 外部插件核对

工作区内零个外部插件引用 `mms/ui_workspace.h` 或 `MMS_UI_WORKSPACE_SERVICE`。
