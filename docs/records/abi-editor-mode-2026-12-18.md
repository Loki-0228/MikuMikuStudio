# 编辑器模式与活动模型受控切换验收

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 ABI-05。接续[时间轴受控播放头跳转](abi-timeline-seek-2026-12-18.md)与[时间轴三件套工作区画布接管](abi-workspace-timeline-trio-2026-12-18.md)。本页记录的 `MMS_EDIT_MODE_*`、`setEditMode` 与 `selectActiveModel` 属于 MMS 扩展，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 契约与实现摘要

- **视口编辑模式常量（`mms.timeline` 1.0）**：[timeline.h](../../sdk/mms/include/mms/timeline.h) 新增 `MMS_EDIT_MODE_SELECT`（0）、`MMS_EDIT_MODE_BOX_SELECT`（1，仅原版配置）、`MMS_EDIT_MODE_NONE`（2）、`MMS_EDIT_MODE_ROTATE`（3）、`MMS_EDIT_MODE_MOVE`（4）、`MMS_EDIT_MODE_TOOL_DRAG`（5，只读瞬态）、`MMS_EDIT_MODE_SCALE`（6，仅现代配置），与 `ViewportEditMode` 及 `MmsTimelineViewV1::editMode` 数值一一对应，无结构体布局变更。
- **受控编辑模式与活动模型切换（`mms.ui.timeline` 1.0）**：[ui_timeline.h](../../sdk/mms/include/mms/ui_timeline.h) 在 `MmsUiTimelineApiV1` 偏移 64 追加 `setEditMode`、偏移 72 追加 `selectActiveModel`（完整函数表由 64 字节拍扁扩展至 80 字节）。需声明 `ui.timeline.mode` + `ui.command`，复用 `TimelineSelectionCommands` 单一直接命令槽位（`WriteKind::Mode`）。
  - `setEditMode`：拒绝未知值与 `MMS_EDIT_MODE_TOOL_DRAG`（`MMS_E_ARGUMENT`）、拒绝当前配置禁用的模式（`MMS_E_UNSUPPORTED`）、相机模式下拒绝非 `MMS_EDIT_MODE_NONE`（`MMS_E_CONFLICT`）、播放期间或活动拖动期间返回 `MMS_E_BUSY`；取消或发布前撤权回滚原模式；提交后调用 `RefreshBoneModePanel` 与 `PostViewRefresh`，不产生撤销历史。
  - `selectActiveModel`：传入 `NULL` 或全零 `MmsObjectRef` 切换至相机模式；部分为零返回 `MMS_E_ARGUMENT`；非空引用经 `FindSceneObjectIdentity` 核对稳定 ID 与代次（代次不匹配返回 `MMS_E_STALE`，未找到返回 `MMS_E_NOT_FOUND`）；经 `model_order::Project` / `Resolve` 解析 `kMainComboModel` 行并在 `Refresh()` 阶段调用原生 `ApplyModelComboSelection`（相机↔模型切换时同步 `NotifyTimelineSelectionChanged`、`InvalidateTimelineSnapshot` 与 `PostViewRefresh`）；重复选择当前活动目标为幂等无操作并保留当前 `editMode`；不产生撤销历史。

## 验证证据

产物 SHA-256（前 12 位）：`ui_catalog_host_tests.exe` `187c6095ac7b`、`ui_catalog_probe.dll` `e9a715589875`、`MMDFacade.dll` `d4839f69a1cf`、`MikuMikuStudio.exe` `efd6fc9f4c69`。

| 检查项 | 结果 |
| --- | --- |
| C 布局断言 | `ui_catalog_c_layout` 通过（`MmsUiTimelineApiV1` 80 字节，偏移 64/72）。 |
| C++ SDK 契约 | `ui_catalog_sdk_tests` 通过 281 项检查。 |
| UI 目录与选择路由契约 | `ui_catalog_tests` 通过 45 组、26,524 项检查（较上轮 +42 项），覆盖 `ui.timeline.mode` + `ui.command` 权限、直接命令门禁、非法/瞬态/部分零参数、过期修订、单槽互斥、取消丢弃、发布前撤权回滚与全零归一化。 |
| 隔离非输入桌面真实窗口 DLL（8 用例） | `build/modern/editor-mode-01a26bf5/ui-verified/summary.json` 8/8 通过（`members` 18,139、`reference` 17,854、`settings` 273、`handles` 324、`noinput` 487、`nocommand` 304、`safe-ui`、`workspace-disabled` 233,946）。 |
| 隔离非输入桌面真实窗口 DLL（2 用例） | `build/modern/editor-mode-01a26bf5/ui-models/summary.json` 2/2 通过（`pmx`、`pmd` 235,667）。 |
| 旧插件场景分发 | `run_legacy_scene_dispatch.py --private-desktop` 62/62 通过（`build/legacy-scene-dispatch-9bh1rzve/summary.json`）。 |
| 声明覆盖审计 | `tools/audit_mmd_plugin_contract.py` 与 `mmd-plugin-status.json` 完全一致（2,114 项：`已验证: 39`、`部分实现: 623`、`仅布局核对: 69`、`待核查: 1383`）。 |

## 外部插件核对

工作区内零个外部插件引用 `mms/ui_timeline.h` 或 `MMS_UI_TIMELINE_SERVICE`。
