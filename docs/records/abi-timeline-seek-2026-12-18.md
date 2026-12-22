# 播放头与编辑模式只读暴露及受控跳转

2026 年 12 月 18 日，Windows x64 Release。对应 UI-04、UI-07 和 ABI-05。接续[时间轴受控视口滚动](abi-timeline-scroll-2026-12-18.md)。本页记录的 `currentFrame` / `editMode` 与 `seekFrame` 属于 MMS 扩展，不改变原版 `mmd_plugin.h` 声明覆盖统计。

## 公开入口与提供端实现

全工作区源码检索确认外部插件未直接消费 `mms/timeline.h`、`MMS_TIMELINE_SERVICE`、`mms/ui_timeline.h` 或 `MMS_UI_TIMELINE_SERVICE`；全部变更直接拍扁合入唯一 1.0 契约：

- **只读暴露与旧快照迁移（`mms.timeline` 1.0）**：[timeline.h](../../sdk/mms/include/mms/timeline.h) 在 `MmsTimelineViewV1` 末尾追加 `int32_t currentFrame`（偏移 48）与 `int32_t editMode`（偏移 52），结构体由 48 字节扩展至 56 字节；内嵌它的 `MmsModelTracksV1` 由 104 字节扩展至 112 字节（`count` 偏移 96）。[timeline_view_host.inc](../../src/plugins/timeline_view_host.inc) 在 `CaptureTimelineView` 中填充 `app->CurrentFrame()` 与 `static_cast<int32_t>(app->EditMode())`；[legacy_effect_worker_scene.hpp](../../src/plugins/legacy_effect_worker_scene.hpp) 在 `SameTimeline` 中纳入两字段比较。[legacy_scene_memory.cpp](../../src/plugins/legacy_scene_memory.cpp) 将 `root_->editMode = source.editMode` 限制在无 `timeline.readView` 分支，[legacy_timeline_projection.inc](../../src/plugins/legacy_timeline_projection.inc) 在 `ProjectTimeline` 中投影 `editMode` 并校验 `view.currentFrame == root_->currentFrame`。
- **受控播放头跳转（`mms.ui.timeline` 1.0）**：[ui_timeline.h](../../sdk/mms/include/mms/ui_timeline.h) 新增 `MMS_UI_TIMELINE_SEEK_REVEAL`（`1u`），并在 `MmsUiTimelineApiV1` 偏移 56 追加 `seekFrame`（完整函数表由 56 字节扩展至 64 字节）。`mms.ui.timeline` 只读查询保持无需额外能力；`seekFrame` 同时要求独立能力 `ui.timeline.seek` 与 `ui.command`，经 [ui_selection_commands.hpp](../../src/plugins/ui_selection_commands.hpp)（`WriteKind::Seek` / `StageSeek`）与选择、滚动和曲线命令共用单一待提交槽位及发布前撤权复核。
- **提供端门禁与刷新**：[timeline_selection_host.inc](../../src/plugins/timeline_selection_host.inc) 实现 `SeekChange` 与 `PrepareSeek`。自动播放期间（`AutomaticFrameAdvanceEnabled() != 0`）返回 `MMS_E_BUSY`。目标帧按 `[frame_limits::minimum, frame_limits::maximum]` 钳制；幂等无变化时跳过求值、重绘与快照失效；回调失败或 `Accept()` 前退役时析构恢复原 `CurrentFrame()`。提交成功后调用 `InvalidateTimelineSnapshot`，在 `Refresh()` 内经 `ScopedUiInputGate` 调用 `RefreshAfterFrameApply`（未指定 `MMS_UI_TIMELINE_SEEK_REVEAL` 时通过 `timeline_scroll::Restore` 保持原 `firstFrame` 与 `scrollRevision` 并重绘面板）、`PostViewRefresh` 及同步更新 `kCurrentFrameEdit` 文本，不产生撤销/重做历史。

## 定向验收

所有 10 组隔离非输入桌面真实窗口 DLL 用例均使用同一构建产物（`ui_catalog_host_tests` `9293637013bc`、`ui_catalog_probe.dll` `427a3b283a12`、`MMDFacade.dll` `c0ef355929ba`；同步增量构建 `MikuMikuStudio.exe` `58b9ab13fe6f`）。

| 检查 | 结果与覆盖范围 |
| --- | --- |
| C/C++ 布局与 SDK 契约 | `ui_catalog_c_layout`、`ui_catalog_sdk_tests`（281 项）、`facade_native_scene_tests`（702 项）全部通过，校验 `MmsTimelineViewV1`（56 字节）、`MmsModelTracksV1`（112 字节）与 `MmsUiTimelineApiV1`（64 字节，偏移 56）。 |
| UI 目录与选择路由契约 | `ui_catalog_tests` 通过 44 组、26,444 项检查（较上轮 +26 项），覆盖 `seekFrame` 权限、直接命令门禁、非法标志、过期修订、跨客户端隔离、嵌套只读回调、单槽互斥、取消丢弃、发布前撤权回滚与单次提交刷新。 |
| 旧快照与历史测试 | `legacy_scene_memory_tests` 与 `legacy_scene_history_tests`（`ctest`）全部通过。 |
| 隔离桌面真实 DLL（[8 组权限与混合模型](../../build/modern/timeline-seek-01a26bf5/ui-verified/summary.json)） | `members`（13,918 项）、`reference`（13,878 项）、`settings`（268 项）、`handles`（319 项）、`noinput`（480 项）、`nocommand`（299 项）、`safe-ui`（227,952 项）与 `workspace-disabled`（227,919 项）全部通过。覆盖相机与模型模式、工作线程拒绝、自动播放 `MMS_E_BUSY`、幂等无变化零求值、取消回滚、负帧无 `SEEK_REVEAL` 保持 `firstFrame`/`scrollRevision`、同步 `kCurrentFrameEdit`、`MmsTimelineViewV1::currentFrame`/`editMode` 回读、`SEEK_REVEAL` 远帧揭示及零历史副作用。 |
| 隔离桌面真实 DLL（[PMX / PMD](../../build/modern/timeline-seek-01a26bf5/ui-models/summary.json)） | `pmx`（228,605 项）与 `pmd`（228,540 项）均通过 `Timeline DLL timeline seek PASS`（`camera` 与 `model`）。 |
| 后台隔离快照分发 | `run_legacy_scene_dispatch.py --private-desktop` 的 `effect-rows` 与 `effect-selection` 两项通过（[汇总](../../build/legacy-scene-dispatch-fm7x2cg8/summary.json)）。 |
| 参考头声明审计 | `tools/audit_mmd_plugin_contract.py` 输出（[coverage-check.json](../../build/modern/timeline-seek-01a26bf5/coverage-check.json)）与 `docs/abi/mmd-plugin-coverage.json` 逐字节一致。 |

## 剩余范围

L2 面板整块替换与布局空间释放（时间轴/参数面板）、跨屏 DPI 与浮窗、剩余原版带修饰键行名操作、以及旧坐标写入转发仍待后续推进。
