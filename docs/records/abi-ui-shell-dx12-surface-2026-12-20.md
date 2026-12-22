# Round 17E：`mms.ui.shell` 1.0 L3 DX12 共享纹理零拷贝视口直通验收

- **日期**：2026-12-20
- **ABI 拍扁变更**（遵循 `AGENTS.md` 单一 1.0 规范，无 `V1_1` 或 `*_MINOR`，外部 5 个工作区插件确认 0 引用）：
  1. **`sdk/mms/include/mms/ui_shell.h`**：
     - 新增 `MMS_UI_SHELL_DX12_VIEWPORT_SURFACE = 16u` 壳能力位与 `MMS_UI_SHELL_SURFACE_SAME_DEVICE / SHARED_NT_HANDLE / HAS_DEPTH / SRGB / HDR10 / PREMULTIPLIED` 表面标志。
     - 新增 `MmsUiShellViewportSurfaceV1`（112 字节：租约句柄、设备代次、帧号、Fence 值、同设备 `ID3D12Device/Resource/Fence` 借用指针、NT 共享句柄、像素尺寸与 DXGI 格式）。
     - `MmsUiShellApiV1` 由 96 字节拍扁扩展至 **120 字节**，新增 3 项接口：`@96 queryViewportSurfaceCaps`、`@104 acquireViewportSurface`、`@112 releaseViewportSurface`。
  2. **`src/plugins/ui_input.hpp`、`src/plugins/ui_workspace_canvas.inc`、`src/plugins/ui_input.cpp`、`include/mikumikustudio/plugin_runtime.hpp`、`src/plugins/integration.cpp`**：
     - 实现 `WorkspaceShellSurfaceHost` / `SetShellViewportSurfaceProvider` 桥接与单活动租约校验；无 DX12 提供端时 `queryViewportSurfaceCaps` 返回 `capsMask = 0`、`acquireViewportSurface` 返回 `MMS_E_UNSUPPORTED`（保留 Win7/DX9 兼容）；壳停用或插件卸载自动归还悬空租约。

## 验证结果
- **`mms_abi_c_check`（`tests/plugins/abi_c.c` C11 `_Static_assert`）** 与 **`ui_catalog_c_layout_contract`**：编译通过并 PASS。
- **真实隐藏宿主 + 独立 DLL 隔离桌面验证（`ui_catalog_host_tests.exe` + `ui_catalog_probe.dll`）**：**`PASS actual UI catalog host: 208072 checks`**，覆盖 DX9 回退（`capsMask == 0` / `MMS_E_UNSUPPORTED`）、DX12 表面能力协商、零拷贝租约获取、单租约并发 `MMS_E_BUSY` 拒收、显式释放与双重释放 `MMS_E_NOT_FOUND`，以及 `deactivateShell` 自动回收悬空租约。
