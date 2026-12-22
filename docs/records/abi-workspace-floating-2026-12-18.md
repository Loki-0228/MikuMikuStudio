# L2 `mms.ui.workspace` 1.0 独立浮窗（`FloatingWindow`）与跨屏 Per-Monitor V2 DPI 验收记录

- **日期**：2026-12-18
- **关联需求**：`UI-04`、`UI-07`、`ABI-05`
- **ABI 变更**：将 `MmsUiWorkspaceApiV1` 直接拍扁扩展至唯一 1.0（80B → 112B），新增：
  - `MmsUiFloatingWindowDescV1`（64B）与 `MmsUiFloatingWindowStateV1`（40B）
  - 标志位：`MMS_UI_FLOATING_{RESIZABLE,TOOL_WINDOW,PER_MONITOR_DPI,HIDDEN,DEFAULT_POS}`、`MMS_UI_FLOATING_STATE_{VISIBLE,PER_MONITOR_V2}`、`MMS_UI_FLOATING_BOUNDS_{POS,SIZE}`
  - 虚表槽位：`@80 openFloatingWindow`、`@88 closeFloatingWindow`、`@96 setFloatingBounds`、`@104 queryFloatingWindow`（需 `ui.input` + `ui.workspace.replace`）
- **外部插件核查**：当前工作区无外部插件引用 `ui_workspace.h`。

## 实现摘要

1. **租约与权限仲裁**（`src/plugins/ui_input.hpp` / `.cpp`、`src/plugins/ui_workspace_canvas.inc`）：
   - 仅允许调用方拆离自身注册的 `MMS_UI_PANEL`，同一 `elementId` 互斥（冲突返回 `MMS_E_CONFLICT`），单客户端上限 16 个浮窗（超限返回 `MMS_E_MEMORY`）。
   - `SetWorkspaceEnabled(false)`（含 `--safe-ui` / `--workspace-disabled`）与 `Retire(client)` 自动关闭对应浮窗并回收租约；宿主拒绝创建时原子回滚。
2. **宿主浮窗托管与 PMv2 DPI**（`src/plugins/native_ui_floating.inc`、`src/plugins/native_ui.cpp`、`src/plugins/ui_registry.hpp`）：
   - 通过动态解析 `SetThreadDpiAwarenessContext((DPI_AWARENESS_CONTEXT)-4)`、`GetWindowDpiAwarenessContext`、`AreDpiAwarenessContextsEqual` 与 `AdjustWindowRectExForDpi`，在不改动 DPI-unaware 主窗口清单的前提下以 Per-Monitor V2 DPI 创建由主窗拥有（Owner）的独立顶层窗口（Win7 自动回退）。
   - 支持负虚拟屏幕坐标、客户区尺寸换算、`WM_SIZE` / `WM_MOVE` / `WM_DPICHANGED`（更新 `dpi` 与 `geometryRevision` 并同步通知 `surface.resizeView`）以及 `WM_CLOSE` 安全回退至停靠页签（回调/布局栈内延后）。
   - 停靠页签 `SyncPanelTabs()`、`LayoutPanels()` 与 `Presentations()` 跳过浮动中的面板，并在面板注销或 `NativeUi` 析构时自动清理。

## 验证证据

- **C 布局与 C++ SDK**：
  - `ui_catalog_c_layout.exe`：PASS（`MmsUiWorkspaceApiV1` 112B、`MmsUiFloatingWindowDescV1` 64B、`MmsUiFloatingWindowStateV1` 40B 全偏移断言）。
  - `ui_catalog_sdk_tests.exe`：PASS（281 checks）。
- **契约单元测试**：
  - `ui_catalog_tests.exe`：PASS（47 cases, 26,607 checks，含新增 `WorkspaceFloatingWindowContracts`）。
- **隔离非输入桌面实窗 DLL 探针**（顺序执行 8 + 2 组）：
  - `build/modern/workspace-floating-01a26bf5/ui-verified/summary.json`：8/8 PASS（`host=1d22fdb271b2`, `plugin=2e3a598028d6`, `facade=d7106453ef3a`）。
  - `build/modern/workspace-floating-01a26bf5/ui-models/summary.json`：2/2 PASS（`pmx`、`pmd`）。
  - 实窗验证覆盖：`--workspace-disabled` 拒绝、负屏幕坐标 `(-320, -180)` 打开、`GW_OWNER == main`、同面板重复打开冲突、`setFloatingBounds` 移动/缩放与 `geometryRevision` 递增、模拟 `WM_DPICHANGED` (144 DPI) 同步传播至插件 `resizeView`、关闭销毁与 DLL 干净卸载。
- **契约审计**：
  - `tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 汇总完全一致（2,114 项：`已验证: 39`, `部分实现: 623`, `仅布局核对: 69`, `待核查: 1383`）。
