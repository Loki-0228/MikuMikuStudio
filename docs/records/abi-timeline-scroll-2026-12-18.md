# 时间轴受控视口滚动与原生行下界修复

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 ABI-05。接续[模型显示分组批量折叠与展开](abi-model-groups-2026-12-17.md)。本页记录的 `applyScroll` 属于 MMS 扩展，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 公开入口与提供端实现

[时间轴服务 1.0](../../sdk/mms/ui-timeline.md#受控视口滚动)在同一张表末尾拍扁合入 `applyScroll`（x64 偏移 48，完整函数表由 48 字节扩展至 56 字节），新增 24 字节 `MmsUiTimelineScrollV1` 与 `MMS_UI_TIMELINE_SCROLL_FRAME`（`1u`）/ `MMS_UI_TIMELINE_SCROLL_ROW`（`2u`）掩码。全工作区源码检索确认外部插件未直接消费 `mms/ui_timeline.h` 或 `MMS_UI_TIMELINE_SERVICE`；[C 布局断言](../../tests/ui_catalog_c_layout.c)与[目录契约](../../tests/ui_catalog_tests.cpp)已同步校验 56 字节完整表。

- **独立能力与路由暂存**：[UI 注册表](../../src/plugins/ui_registry.hpp)与[插件管理器](../../src/plugins/manager.cpp)新增 `ui.timeline.scroll` 能力标记；`mms.ui.timeline` 只读查询保持无需额外能力，仅 `applyScroll` 同时要求 `ui.timeline.scroll` 与 `ui.command`。[命令路由](../../src/plugins/ui_selection_commands.hpp)将待提交写入类型泛化为 `Selection` / `Members` / `Scroll`，与选择和曲线命令共用单一待提交槽位及发布前撤权复核。`StageScroll` 要求工作在 UI 线程直接命令回调中（工作线程返回 `MMS_E_THREAD`，缺权返回 `MMS_E_UNSUPPORTED`，非直接命令返回 `MMS_E_NOT_READY`），拒绝空/零掩码、未知位、非零 `reserved` 及过期 `projectEpoch` / 视图修订；按部件限制轴向：`RULER` 仅允许 `FRAME`、`TRACKS` 仅允许 `ROW`（跨轴返回 `MMS_E_UNSUPPORTED`），`GRID` 支持单轴或双轴原子提交。
- **提供端钳制、回滚与局部刷新**：[时间轴选择提供端](../../src/plugins/timeline_selection_host.inc)实现 `ScrollChange` 与 `PrepareScroll`。横向首帧按 `[frame_limits::minimum, frame_limits::maximum - max(1, timelineScrollNPage)]` 钳制；纵向行偏移在相机模式使用 `AccessoryOrder::Clamp`（`[0, max(0, count - 1)]`），在模型模式使用 `[0, max(0, boneListRows - 2)]`。同时顺带修复[原生鼠标滚动处理](../../src/window/ui_scroll_mouse.cpp)第 107–110 行在 `boneListRows < 2` 时可将 `boneListPos` 钳制为负值的缺陷。
- **幂等与无副作用**：钳制后与当前偏移一致时判定为无变化，保留 `scrollRevision` / `rowsRevision` 且跳过重绘。回调失败或 `Accept()` 前退役时通过 `timeline_scroll::Restore`（[时间轴滚动工具](../../include/mikumikustudio/timeline_scroll.hpp)）恢复原帧号与原 `scrollRevision`（不产生幽灵修订号递增）及原行偏移。提交成功后仅调用 `InvalidateTimelineSnapshot` 并在 `Refresh()` 内经 `ScopedUiInputGate` 执行局部重绘（行变化走 `PostLanguageSweep` / `PostLanguageSweep2`，纯帧变化走 `PanelPaint` 并在 `waveEnabled != 0` 时刷新波形标尺条），不触发场景求值、`SceneRevision`、工程脏标记、播放头或共同撤销历史变化。

## 定向验收

所有 10 组隔离非输入桌面真实窗口 DLL 用例均使用同一构建产物（`ui_catalog_host_tests` `5504ccdbd604`、`ui_catalog_probe.dll` `c497d57f02dd`、`MMDFacade.dll` `917384156d6c`；同步增量构建 `MikuMikuStudio.exe` `187e3ead7b9a`）。

| 检查 | 结果与覆盖范围 |
| --- | --- |
| C/C++ 布局与 SDK 契约 | `ui_catalog_c_layout` 与 `ui_catalog_sdk_tests`（281 项）全部通过，校验 `MmsUiTimelineScrollV1`（24 字节）与 `MmsUiTimelineApiV1`（56 字节，偏移 48）。 |
| UI 目录与选择路由契约 | `ui_catalog_tests` 通过 44 组、26,418 项检查（较上轮 +57 项），含新增 `TimelineScrollCommandAuthority`（权限、直接命令门禁、部件轴向限制、参数与过期修订校验、跨客户端隔离、嵌套只读回调、单槽互斥、取消丢弃、发布前撤权回滚与单次提交刷新）。 |
| 隔离桌面真实 DLL（[8 组权限与混合模型](../../build/modern/timeline-scroll-01a26bf5/ui-verified/summary.json)） | `members`（11,279 项，`maxRow=3`）、`reference`（11,203 项，`maxRow=27`）、`settings`（262 项）、`handles`（313 项）、`noinput`（472 项）、`nocommand`（293 项）、`safe-ui`（222,527 项）与 `workspace-disabled`（222,586 项）全部通过。覆盖相机与模型模式、`RULER`/`TRACKS`/`GRID` 轴向限制、负帧与上下界钳制、幂等无变化、双轴原子滚动、取消回滚、旧视图淘汰与零求值/零历史副作用。 |
| 隔离桌面真实 DLL（[PMX / PMD](../../build/modern/timeline-scroll-01a26bf5/ui-models/summary.json)） | `pmx`（223,116 项）与 `pmd`（223,061 项）均通过 `Timeline DLL timeline scroll PASS`（`mode=camera maxRow=1` 与 `mode=model maxRow=4`）。 |
| 后台隔离快照分发 | `run_legacy_scene_dispatch.py --private-desktop` 的 `effect-rows` 与 `effect-selection` 两项通过（[汇总](../../build/legacy-scene-dispatch-o0dwcc32/summary.json)）。 |
| 参考头声明审计 | `tools/audit_mmd_plugin_contract.py` 输出（[coverage-check.json](../../build/modern/timeline-scroll-01a26bf5/coverage-check.json)）与 `docs/abi/mmd-plugin-coverage.json` 逐字节一致。 |

## 剩余范围

`applyScroll` 仅控制当前活动模式下的原生时间轴视口偏移；播放头与编辑器状态（`now_frame`、`select_model`、`select_bone_type`、`view_left_frame`）的公开读写、L2 面板整块替换与空间释放、跨屏 DPI / 浮窗以及旧坐标写入转发仍待后续推进。
