# 模型显示分组批量折叠与展开及原版混合组行对照

2026 年 12 月 17 日，Windows x64 Release。对应 UI-04、UI-07 和 ABI-05。接续[行名联合选择验收](abi-row-selection-2026-12-17.md)。本页记录的 `applyModelGroups` 属于 MMS 扩展，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 公开入口与提供端实现

[选择服务 1.0](../../sdk/mms/selection.md#模型显示分组折叠与展开)在同一张表末尾拍扁合入 `applyModelGroups`（x64 偏移 168，完整函数表 176 字节），新增 8 字节 `MmsModelGroupStateV1`。全工作区源码检索确认 `path_tracing`、`PhysX-MMS`、`PPF-Bone`、`MMV`、`MME-RE`、`DXFX12`、`Nedo-MMS` 与 `Bullet3-MMS` 未直接消费 `mms/selection.h`；[C 布局断言](../../tests/ui_catalog_c_layout.c)、[Facade 客户端](../../src/legacy_adapter/native_scene.cpp)、[Facade 单测](../../tests/plugins/facade_native_scene_tests.cpp)、[骨骼曲线探针](../../tests/plugins/bone_curve_edit_probe.inc)与[目录契约](../../tests/ui_selection_contracts.inc)均已同步为 176 字节完整表，拒绝短表与缺失函数指针。

- **路由暂存与权限门禁**：[命令路由](../../src/plugins/ui_selection_commands.hpp)要求 `selection.members.edit` 与 `ui.command`，且仅允许在当前插件的直接命令回调中调用（工作线程返回 `MMS_E_THREAD`，非直接命令返回 `MMS_E_NOT_READY`，缺权立即返回 `MMS_E_UNSUPPORTED`）。暂存时复制并按 `group` 排序，拒绝空数组、固定头（`group < 2`）、非布尔值（`expanded > 1`）及重复组号，与 `applyTimeline`、`applyModelMembers`、`applyRows` 和曲线命令共用单一待提交槽位。
- **提供端校验与原子发布**：[模型成员提供端](../../src/plugins/model_selection_host.inc)（经[时间轴选择提供端](../../src/plugins/timeline_selection_host.inc)转发）核对 `MmsModelSelectionV1` 来源头的工程代次、场景修订、对象代次、模型槽、非零 `rowsRevision`、成员选择与 `ModelTrackLayout`。越界组号返回 `MMS_E_NOT_FOUND`。`Publish()` 在回调成功退出后重新核对上述身份、成员标记及所有目标组的原始 `DisplayGroup::flags`，整批写入；若 `Accept()` 前发生权限撤销或退役，析构自动回滚原始展开位。
- **幂等与局部刷新**：无实际状态变化时不推进 `rowsRevision` / `selectionRevision`，也不淘汰现有时间轴网格视图。实际变化时调用 `InvalidateTimelineSnapshot`，并在 `Refresh()` 内通过 `ScopedUiInputGate` 执行 `PostLanguageSweep` 与 `PostLanguageSweep2`（自动重映射可见 Shift 锚点、发布新 `rowsRevision` 并通知后台）。操作不改动成员勾选、活动骨骼、表情面板目标、关键帧选区、`SceneRevision`、工程修改标志或共同撤销历史。

## 原版 MMD 9.32 混合组行对应对照

使用[混合模型对照脚本](../../tests/plugins/compare_model_row_correspondence.py)对同一份 29 组混合 PMX/PMM（含两个将 `morph 0` 与 `bone 1` 反向混排的自定义组）执行两组隔离非输入桌面回放，与原版 MMD 9.32 归档（`stock-mixed8`）逐项核对 42 个步骤。

- 当前构建摘要：`MikuMikuStudio.exe` SHA-256 前缀 `b88a0a72b81a`，`MMDFacade.dll` SHA-256 前缀 `4dc6ed30fad5`。
- **结果**（见[对照报告](../../build/modern/model-groups-01a26bf5/correspondence.json)）：
  - **原始同坐标回放**：12 处行布局差异、12 处关键帧效果差异（原版将自定义组内的表情归入固定表情组，MMS 原生保留作者分组）。
  - **按稳定身份映射回放**：**0 处行布局差异**，6 组组头折叠/恢复动作全部一一匹配；仅末 6 步（`both-closed-*`）在折叠混合组上点击第 12 帧时键值集合仍有差异（原版仅命中骨骼键，MMS 折叠混合组同时包含 `morph 0`）。因此兼容层禁止将折叠混合组的旧点击坐标盲目转发到 MMS。

## 定向验收

所有 10 组隔离非输入桌面真实窗口 DLL 用例均使用同一构建产物（`ui_catalog_host_tests.exe` `56d843bc563e`、`ui_catalog_probe.dll` `6757a1fb5ed1`、`MMDFacade.dll` `4dc6ed30fad5`）。

| 检查 | 结果与覆盖范围 |
| --- | --- |
| C/C++ 布局与 Facade 契约 | `ui_catalog_c_layout`、`ui_catalog_sdk_tests`（281 项）、`facade_native_scene_tests`（702 项）、`legacy_root_memory_tests`、`legacy_scene_memory_tests`、`legacy_memory_layout_tests`、`legacy_memory_layout_d3dx_tests`、`events_tasks_service_tests`（222 项）全部通过。 |
| UI 目录与选择路由契约 | `ui_catalog_tests` 通过 44 组、26,361 项检查，含新增 `ModelGroupCommandAuthority`（权限、直接命令门禁、跨客户端借权、嵌套只读回调、参数校验、排序复制、命令槽互斥、失败丢弃与发布前撤权回滚）。 |
| 原生显示组测试 | `pmx_display_group_tests` 通过 970 项检查，0 失败。 |
| 隔离桌面真实 DLL（[8 组权限与混合模型](../../build/modern/model-groups-01a26bf5/ui-verified/summary.json)） | `members`（4,923 项）、`reference`（4,912 项，含 29 组长列表滚动后跨屏批量折叠/展开）、`settings`（255 项）、`handles`（306 项）、`noinput`（465 项）、`nocommand`（286 项）、`safe-ui` 与 `workspace-disabled`（208,856 项）全部通过。 |
| 隔离桌面真实 DLL（[PMX / PMD](../../build/modern/model-groups-01a26bf5/ui-models/summary.json)） | `pmx`（209,449 项）与 `pmd`（209,380 项）均通过 `Timeline DLL model groups PASS`；[折叠组移键夹具](../../tests/ui_marquee_checks.inc)已改用公开 `applyModelGroups` 完成折叠与恢复。 |
| 后台隔离快照分发 | `run_legacy_scene_dispatch.py --private-desktop` 的 `effect-rows`、`effect-members`、`effect-selection`、`effect-marquee` 四项全部通过（[汇总](../../build/legacy-scene-dispatch-dl16uhdp/summary.json)）。 |
| 参考头声明审计 | `tools/audit_mmd_plugin_contract.py` 使用 `tree_sitter` 0.26.1 / `tree_sitter_cpp` 0.23.4 校验 2,114 项声明，与 `mmd-plugin-coverage.json` 逐字节一致（`已验证 39`、`部分实现 623`、`仅布局核对 69`、`待核查 1,383`）。 |

## 剩余范围

`applyModelGroups` 仅操作当前活动模型的组头展开位；非活动模型折叠、组内滚出视野后 `boneListPos` 是否需要按总行数自动夹紧（保留原版滚动边界），以及替换面板与原版带修饰键行名操作的旧坐标转发仍待后续验收。
