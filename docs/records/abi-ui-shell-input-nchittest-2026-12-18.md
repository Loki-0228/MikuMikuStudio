# Round 17A — L3 `mms.ui.shell` 1.0 拍扁扩展：自定义 `WM_NCHITTEST` 与嵌入视口输入透传仲裁验收记录

- **日期**：2026-12-18
- **关联目标**：`docs/abi/mmd-plugin-goal.md`（先补通用 UI 能力，再做旧坐标转发：L3 完整换壳、嵌入视口与安全回退）
- **ABI 变更**（遵循 `d:\MMD-Next\AGENTS.md`，直接拍扁进唯一 `1.0` 契约，不增加次版本）：
  - `sdk/mms/include/mms/ui_shell.h`：
    - `MmsUiShellDescV1.flags` 新增 `MMS_UI_SHELL_CUSTOM_NCHITTEST` (`4u`) 与 `MMS_UI_SHELL_VIEWPORT_INPUT_POLICY` (`8u`)。
    - `MmsUiShellViewportV1.flags` 新增声明式屏蔽位 `MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED` (`4u`)。
    - 新增非客户区命中白名单常量（`MMS_UI_NCHIT_DEFAULT` / `CLIENT` / `CAPTION` / `LEFT..BOTTOMRIGHT`）与输入仲裁常量（`MMS_UI_SHELL_INPUT_PASS_THROUGH = 0u`、`MMS_UI_SHELL_INPUT_CONSUME = 1u`）。
    - `MmsUiShellDescV1` 拍扁扩展（56B → 72B）：`@56 onNcHitTest`、`@64 onViewportInput`，同步更新 C++ 与 C11 布局断言。

## 实现摘要

1. **宿主提供端仲裁与故障隔离**（`src/plugins/ui_workspace_canvas.inc`、`src/plugins/ui_input.hpp`/`.cpp`）：
   - `RegisterShell` 校验声明 `MMS_UI_SHELL_CUSTOM_NCHITTEST` / `MMS_UI_SHELL_VIEWPORT_INPUT_POLICY` 时必须提供对应非空回调。
   - `ShellNcHitTest` 受 `shellBusy` 重入保护、异常捕获与 `HT*` 白名单校验，非法返回值、异常、未激活或 `--safe-ui` 均安全回退至宿主默认处理，不锁死窗口拖拽/缩放。
   - `ShellViewportInputConsumed` 支持 `MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED` 声明式屏蔽、隐藏视口自动屏蔽以及 `onViewportInput` 动态仲裁（异常安全回退为 `PASS_THROUGH`）。
2. **主窗口 `WndProc` 接线**（`include/mikumikustudio/plugin_runtime.hpp`、`src/plugins/integration.cpp`、`src/window/wndproc.cpp`）：
   - `WM_NCHITTEST` 在 `shellActive` 时委托 `plugins::HandleShellNcHitTest`，命中白名单则直接返回。
   - 鼠标/滚轮消息进入 `HandleBoundViewportMessage` 前经 `plugins::ShellBlocksViewportInput` 仲裁（滚轮自动 `ScreenToClient` 转换，仅对可见视口矩形内或隐藏/屏蔽视口生效）。

## 验证证据

1. **C11 布局、C++ SDK 与契约单元测试（3/3 + `legacy_ui_coord_forward` PASS）**：
   - `ui_catalog_c_layout_contract`：PASS（`MmsUiShellDescV1` 72B 全字段偏移断言）。
   - `ui_catalog_sdk_contracts`：PASS（281 checks）。
   - `ui_catalog_contracts`：PASS（50 cases, **26,734 checks**，含 `WM_NCHITTEST` 白名单/非法值/抛异常/停用回退与 `onViewportInput` / `MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED` 契约验证）。
   - `legacy_ui_coord_forward`：PASS（84 checks）。
2. **隔离非输入桌面实窗 DLL 探针（8/8 PASS）**：
   - `build/modern/shell-nchit-live-20261218/summary.json`（`host=9623fcec406f`, `plugin=e67dbde8794f`, `facade=d0ad7a2f2ec6`；最高 **235,053 checks**）：
     - 实窗 `SendMessageW(mainWindow, WM_NCHITTEST, ...)` 验证 `HTCAPTION`、`HTBOTTOMRIGHT` 与非法值 `999` 安全回退。
     - 实窗 `ShellBlocksViewportInput` 验证覆盖层区域拦截、3D 区域透传、视口外不拦截及 `MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED` 声明式屏蔽。
     - `--safe-ui` 与 `--workspace-disabled` 策略全绿通过。
3. **契约审计**：
   - `tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 保持完全一致（2,114 项：`已验证 275` / `部分实现 847` / `仅布局核对 992` / `待核查 0`）。
