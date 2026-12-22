# L2 `mms.ui.workspace` 1.0 工作区预设（Workspace Presets）与无损占位（Tombstone）验收记录

- **日期**：2026-12-18
- **关联需求**：`UI-04`、`UI-07`、`ABI-05`
- **ABI 变更**：将 `MmsUiWorkspaceApiV1` 直接拍扁扩展至唯一 1.0（112B → 160B），新增：
  - `MmsUiWorkspacePresetInfoV1`（96B，`char name[64]`、`nameBytes`、`hiddenRegions`、`flags`、`reserved`、`revision`）
  - 常量：`MMS_UI_WORKSPACE_PRESET_NAME_MAX 64u`、`MMS_UI_WORKSPACE_PRESET_MAX_COUNT 32u`、`MMS_UI_WORKSPACE_PRESET_MAX_JSON 262144u`
  - 虚表槽位：`@112 savePreset`、`@120 applyPreset`、`@128 deletePreset`、`@136 listPresets`、`@144 exportPresetJson`、`@152 importPresetJson`（需 `ui.input` + `ui.workspace.replace`）
- **外部插件核查**：当前工作区无外部插件引用 `ui_workspace.h`。

## 实现摘要

1. **无损占位（Tombstone）校验复用**（`src/plugins/ui_registry.hpp` / `.cpp`）：
   - 在 `UiRegistry` 公开 `ValidatePreferences(std::string_view)`（复用 `ImportPreferencesImpl(..., dryRun=true)`），对 JSON schema、字段白名单、shortcut 冲突、dock 范围与 `PreferenceGraph` 休眠父图进行完整预检而不修改当前状态。
   - `applyPreset` 调用 `UiRegistry::ImportPreferences`，保留未加载或临时禁用插件面板的休眠 Tombstone；当插件后续重新注册该面板时，`MergePreferences` 自动无损恢复其 `dockEdge`/`dockOrder`/`dockWeight`、`width`/`height`、`parent`、`visible`、`order` 与 `hints`。
2. **命名预设管理器**（`src/plugins/ui_workspace_canvas.inc`、`src/plugins/ui_input.cpp`）：
   - 预设与工程文件（`.pmm`）解耦，上限 32 个预设、单预设 JSON ≤ 256 KiB、名称 1..63 字节 UTF-8（无控制字符）。
   - `listPresets` 与 `exportPresetJson` 支持 `(nullptr, 0, &count/written)` 容量查询；容量不足时写入所需长度并返回 `MMS_E_MEMORY`（零部分损坏）；`--safe-ui` / `SetWorkspaceEnabled(false)` 时拒绝所有预设修改。

## 验证证据

- **C 布局与 C++ SDK**：
  - `ui_catalog_c_layout.exe`：PASS（`MmsUiWorkspaceApiV1` 160B、`MmsUiWorkspacePresetInfoV1` 96B 全偏移断言）。
  - `ui_catalog_sdk_tests.exe`：PASS（281 checks）。
- **契约单元测试**：
  - `ui_catalog_tests.exe`：PASS（48 cases, 26,653 checks，含新增 `WorkspacePresetContracts`，覆盖 `dock[MMS_DOCK_RIGHT, 2, 0.35]` + 尺寸保存/恢复、面板注销模拟卸载 → `exportPresetJson`/`importPresetJson` → `applyPreset` → 重新注册后 Tombstone 无损恢复、非法 schema/JSON 拒绝、`MMS_E_MEMORY` 容量查询与禁用态拒绝）。
- **隔离非输入桌面实窗 DLL 探针**（顺序执行 8 + 2 组）：
  - `build/modern/workspace-presets-01a26bf5/ui-verified/summary.json`：8/8 PASS（`host=b5cb112aad8e`, `plugin=ae9b97f18415`, `facade=d7106453ef3a`）。
  - `build/modern/workspace-presets-01a26bf5/ui-models/summary.json`：2/2 PASS（`pmx`、`pmd`）。
- **契约审计**：
  - `tools/audit_mmd_plugin_contract.py` 与 `docs/abi/mmd-plugin-coverage.json` 汇总完全一致（2,114 项：`已验证: 39`, `部分实现: 623`, `仅布局核对: 69`, `待核查: 1383`）。
