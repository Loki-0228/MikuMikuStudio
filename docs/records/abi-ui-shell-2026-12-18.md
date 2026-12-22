# L3 `mms.ui.shell` 1.0 完整 UI 壳基础、嵌入式视口声明与强制安全回退验收记录

- **日期**：2026-12-18
- **关联需求**：`UI-04`、`UI-07`、`ABI-05`（Phase 3 L3 基础）
- **新增公开 ABI**：`sdk/mms/include/mms/ui_shell.h`（唯一 1.0 服务 `MMS_UI_SHELL_SERVICE = "mms.ui.shell"`，需清单能力 `ui.input` + `ui.workspace.replace` + `ui.shell`）：
  - `MmsUiShellViewportV1`（32B）：主客户区像素嵌入视口矩形与 `VISIBLE` / `EXACT` 标志
  - `MmsUiShellDescV1`（56B）：壳 ID、上下文、`HIDE_NATIVE_CHROME` / `CUSTOM_VIEWPORT` 标志、`onActivate` / `onDeactivate` 回调
  - `MmsUiShellStateV1`（48B）：激活状态、启用状态、当前标志、仅对所有者可见的 `activeShell` 句柄、`shellRevision` / `viewportRevision`
  - `MmsUiShellApiV1`（64B）：`@16 registerShell`、`@24 unregisterShell`、`@32 activateShell`、`@40 deactivateShell`、`@48 setViewport`、`@56 queryState`

## 实现摘要

1. **壳注册表与强制回退**（`src/plugins/ui_workspace_canvas.inc`、`src/plugins/ui_input.hpp`/`.cpp`、`src/plugins/manager.cpp`）：
   - 全局唯一激活（冲突返回 `MMS_E_CONFLICT`），激活期间禁止直接注销（返回 `MMS_E_BUSY`），跨客户端隔离句柄归属。
   - `onActivate` 返回非零错误或抛异常时，宿主原子回退至原生界面与默认视口几何。
   - `SetWorkspaceEnabled(false)`（含 `--safe-ui` / `--workspace-disabled`）拒绝激活并自动停用已激活壳（回调 `MMS_UI_SHELL_DEACTIVATE_SAFE_UI`）；`Retire(client)` 自动停用并清理注册项（回调 `MMS_UI_SHELL_DEACTIVATE_STOPPING`）。
2. **宿主视口与原生 Chrome 联动**（`include/mikumikustudio/mmd_app.hpp`、`include/mikumikustudio/main_panel_layout.hpp`、`src/render/frame_presentation.cpp`、`src/window/ui_viewport_refresh.cpp`、`src/plugins/integration.cpp`）：
   - `ApplyShellViewportOverride` 将 `shellViewportRect` 裁剪至主客户区并按 `EXACT` 或等比居中输出 `FrameViewportGeometry`，在 Docked 模式下接管 `ReadFrameGeometry` 与 `RefreshMainWindowViewport`。
   - `integration.cpp` 通过统一掩码 `hiddenWorkspaceRegions = leasedWorkspaceRegions | shellHiddenRegions` 联动隐藏/恢复原生侧栏与底栏控件，不破坏用户侧栏宽度或 L2 独立区域租约。

## 验证证据

- **C 布局与 C++ SDK**：
  - `ui_catalog_c_layout.exe`：PASS（`ui_shell.h` 全部结构体尺寸、偏移及 `#pragma pack(1)` 恢复断言）。
  - `ui_catalog_sdk_tests.exe`：PASS（281 checks）。
- **契约单元测试**：
  - `ui_catalog_tests.exe`：PASS（49 cases, 26,690 checks，含新增 `WorkspaceShellContracts`，覆盖注册/注销、命名空间校验、唯一激活互斥、`onActivate` 失败与异常原子回退、`setViewport` 参数与隐藏零矩形、`SetWorkspaceEnabled(false)` `SAFE_UI` 停用及 `Retire` `STOPPING` 停用）。
- **隔离非输入桌面实窗 DLL 探针**（顺序执行 8 + 2 组）：
  - `build/modern/workspace-shell-01a26bf5/ui-verified/summary.json`：8/8 PASS（`host=8db7e596c572`, `plugin=963212207d9d`, `facade=d7106453ef3a`）。
  - `build/modern/workspace-shell-01a26bf5/ui-models/summary.json`：2/2 PASS（`pmx`、`pmd`）。
  - 实窗验证覆盖：`--workspace-disabled` 拒绝激活、故意 `onActivate` 失败自动回退原生界面、激活 `HIDE_NATIVE_CHROME | CUSTOM_VIEWPORT` 释放侧栏/底栏、精确嵌入视口矩形 `{80, 60, 560, 380}` 实时生效、隐藏视口清空矩形、停用后完整恢复原视口与原生面板。
- **契约审计**：
  - `tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 汇总完全一致（2,114 项：`已验证: 39`, `部分实现: 623`, `仅布局核对: 69`, `待核查: 1383`）。
