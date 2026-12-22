# Round 17C：`mms.ui.workspace` 1.0 L2 自由空间拓扑（Split / TabGroup / Dock 树与无损 Tombstone）验收

- **日期**：2026-12-20
- **ABI 拍扁变更**（遵循 `AGENTS.md` 单一 1.0 规范，无 `V1_1` 或 `*_MINOR`）：
  1. **`sdk/mms/include/mms/ui_workspace.h`**：
     - 新增 L2 停靠树常量（`MMS_UI_DOCK_NODE_SPLIT/TAB_GROUP/PANEL`、`MMS_UI_DOCK_SPLIT_HORIZONTAL/VERTICAL`、`MMS_UI_DOCK_ZONE_LEFT/RIGHT/TOP/BOTTOM/CENTER`、`MMS_UI_DOCK_NODE_FLAG_PINNED/TOMBSTONE/CLOSABLE`、`MMS_UI_DOCK_MAX_NODES = 128`、`MMS_UI_DOCK_ID_MAX = 64`）。
     - 新增 `MmsUiDockNodeV1`（104B）与 `MmsUiDockTreeInfoV1`（24B）。
     - `MmsUiWorkspaceApiV1` 由 160 字节拍扁扩展至 **200 字节**，新增 5 项函数指针：`@160 queryDockTree`、`@168 setDockTree`、`@176 dockPanel`、`@184 setSplitRatio`、`@192 setActiveTab`。
  2. **`src/plugins/ui_workspace_canvas.inc` & `src/plugins/ui_input.cpp`**：
     - 实现完整停靠树 DAG/单根/无环/Split 双子/TabGroup 叶子与比例范围校验、`expectedRevision` 乐观并发检查（`MMS_E_STALE`）、四边分割与中心合并入页签组、`setSplitRatio` / `setActiveTab` 纯 UI 更新（不触发场景求值或撤销栈）。
     - 实现无损 Tombstone 生命周期：未加载或插件卸载（`RetireDockNodes`）的面板自动保留 `MMS_UI_DOCK_NODE_FLAG_TOMBSTONE` 占位节点，重新注册时原位唤醒。
     - `savePreset` / `applyPreset` 同步保存与恢复停靠树拓扑。
  3. **外部插件核查**：全仓检索确认 `path_tracing`、`PhysX-MMS`、`PPF-Bone`、`MMV4MMS`、`MME-RE-Native` 均未引用 `ui_workspace.h`。

## 验证结果
- **`mms_abi_c_check`（`tests/plugins/abi_c.c` C11 `_Static_assert`）**：编译通过；`ui_catalog_c_layout_contract` CTest **1/1 PASS (0.05s)**。
- **真实隐藏宿主 + 独立 DLL 隔离桌面验证（`ui_catalog_host_tests.exe` + `ui_catalog_probe.dll`）**：**`PASS actual UI catalog host: 208064 checks` (33s)**，覆盖空树探测、`dockPanel` 四边分屏与中心页签组、未注册面板自动 Tombstone 标记、容量探测与 `MMS_E_MEMORY` 输出保护、`setSplitRatio`/`setActiveTab` 边界校验、`expectedRevision` 过期拒收、畸形单子 Split 拒收及 `DockPreset` 完整保存/恢复往返。
