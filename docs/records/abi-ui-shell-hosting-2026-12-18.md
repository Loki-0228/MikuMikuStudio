# L3 `mms.ui.shell` 1.0 跨插件面板发现、托管与回退恢复验收记录

- **日期**：2026-12-18
- **关联需求**：`UI-04`、`UI-07`、`ABI-05`（Phase 3 L3 跨插件面板托管）
- **ABI 变更**：将 `MmsUiShellApiV1` 直接拍扁扩展至唯一 1.0（64B → 96B），新增：
  - `MmsUiShellPanelInfoV1`（216B：`char id[128]`、`char ownerPlugin[64]`、`idBytes`、`ownerBytes`、`flags`、`reserved`）
  - 标志位：`MMS_UI_SHELL_PANEL_HOSTED` (1u)、`MMS_UI_SHELL_PANEL_FLOATING` (2u)、`MMS_UI_SHELL_PANEL_VISIBLE` (4u)
  - 虚表槽位：`@64 listPanels`、`@72 mountPanel`、`@80 unmountPanel`、`@88 focusPanel`

## 实现摘要

1. **跨插件面板仲裁与生命周期**（`src/plugins/ui_workspace_canvas.inc`、`src/plugins/ui_input.hpp`/`.cpp`）：
   - 仅当前激活壳的所有者可调用 `listPanels`/`mountPanel`/`unmountPanel`/`focusPanel`（跨客户端返回 `MMS_E_ARGUMENT`，未激活返回 `MMS_E_NOT_READY`）。
   - `listPanels` 遍历全部非 `nativeObserved` 的 `MMS_UI_PANEL`（含第三方插件面板），支持 `(nullptr, 0, &count)` 容量查询与 `MMS_E_MEMORY` 保护。
   - 对正在以 L2 独立浮窗显示的面板返回 `MMS_E_CONFLICT`；壳停用、`--safe-ui` 或卸载（`Retire`）时，`DeactivateActiveShell` 自动调用 `unmountAll()` 回收全部跨插件托管面板。
2. **宿主 `NativeUi` 集成**（`src/plugins/native_ui_floating.inc`、`src/plugins/native_ui.cpp`）：
   - 维护 `shellHostedPanels` 并统一以 `IsPanelDetached(id)` 令原生停靠页签跳过壳托管与浮动面板。
   - `MountShellPanelHost` 在目标容器 `WindowDpiScope` 内调用 `registry.ShowSurface` 完成跨父窗口重建、尺寸与 DPI 同步和显隐；`UnmountShellPanelHost` / `UnmountAllShellPanelsHost` 销毁壳托管子视图并触发 `DeferPresentation()` 使面板自动回归原生停靠页签。

## 验证证据

- **C 布局与 C++ SDK**：
  - `ui_catalog_c_layout.exe`：PASS（`MmsUiShellApiV1` 96B、`MmsUiShellPanelInfoV1` 216B 全偏移断言）。
  - `ui_catalog_sdk_tests.exe`：PASS（281 checks）。
- **契约单元测试**：
  - `ui_catalog_tests.exe`：PASS（50 cases, 26,725 checks，含新增 `WorkspaceShellPanelHostingContracts`，双独立插件客户端验证跨插件发现、挂载、DPI 同步、聚焦、卸载及 `SetWorkspaceEnabled(false)` 自动 `unmountAll` 回退）。
- **隔离非输入桌面实窗 DLL 探针**（顺序执行 8 + 2 组）：
  - `build/modern/workspace-shell-hosting-v2-01a26bf5/ui-verified/summary.json`：8/8 PASS（`host=57026aad7687`, `plugin=44acfa1de405`, `facade=d7106453ef3a`）。
  - `build/modern/workspace-shell-hosting-v2-01a26bf5/ui-models/summary.json`：2/2 PASS（`pmx`、`pmd`）。
  - 实窗验证覆盖：`listPanels` 发现实时面板、挂载进真实子容器 HWND（144 DPI）并验证 `GetParent == shellBox && panelDpi == 144`、停用壳时自动离开壳容器回归原生停靠并恢复原视口矩形。
- **契约审计**：
  - `tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 汇总完全一致（2,114 项：`已验证: 39`, `部分实现: 623`, `仅布局核对: 69`, `待核查: 1383`）。
