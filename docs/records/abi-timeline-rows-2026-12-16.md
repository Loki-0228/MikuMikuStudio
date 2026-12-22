# 同帧选区、重复显示行和后台快照

## 公开入口与适配

普通插件用 `mms.ui.timeline.readView` 读取行身份和 `rowsRevision`，用 `mms.timeline.readView` 取稀疏键和当前手势。同一键重复显示时，后续行带 `MMS_TIMELINE_REPEAT`。需要完整业务选区时用 `mms.selection.readTimeline`，显式订阅 `mms.events` 事件 18 取得稳定选区通知。临时框选和最终通知的用途不同，不能按事件次数推算拖动轨迹。权限和同形换选另见[选区事件](abi-timeline-selection-events-2026-12-16.md)。

[行映射](../../src/window/timeline_rows.hpp)只为重复的可见骨骼保留先前的行号。单次出现的骨骼沿用已有索引，隐藏骨骼直接跳过。显示组重排在发布时整理索引。绘制、负帧命中和正式时间轴服务复用它。多处出现的同一键只改变一次选中状态。折叠混合组先读取表情、骨骼各自的标记，再处理一次按下。任一成员选中时使用已选图标，两张命中表仍可区分。点击组名也只切换每个目标一次。

[兼容投影](../../src/plugins/legacy_timeline_projection.inc)对正式服务结果校验槽、重复标记、帧与选中状态，重复行不再重复移动槽或增添拖动记录。旧视图只在兼容层内构造。未开放旧坐标写入或增加 SDK 版本。

## 后台读取

- [所有者线程](../../src/plugins/legacy_mmd_plugin.cpp)只在有读取需求时标记变化。[后台场景](../../src/plugins/legacy_effect_worker_scene.hpp)在安全边界合并请求，重新通过 ABI 取数。已进入的读取作用域继续持有旧副本。没有公共事件订阅者时，后台读取仍能独立更新。
- 分组或所有者改变、原生选择、临时换选与回滚均能使快照失效。框选按首帧、列、轨道、附件范围、固定行和修饰键合并同一单元格内的重复移动。公开事件维持稳定选区通知规则。
- 本轮没有向插件提供宿主内部对象或绘制缓存。尚未证明所有输入法、工作区换壳、离屏行和后台时序下的完整行为。

## 定向证据

[本轮日志](../../build/modern/timeline-rows-01a26bf5/)与[实际 DLL 分发](../../build/legacy-scene-dispatch-f6lzrmo3/summary.json)均来自 Release 增量构建。使用同一参考头，保留逐项状态为部分实现。

| 场景 | 复现和结果 |
| --- | --- |
| 只变标记和等高分组换位 | `dispatch-red.log`、`dispatch-red-rows.log` 复现未捕获。修复后 `effect-selection` 的两次变化分别捕获一次，读作用域内灯光标记保持一致。`effect-rows` 等行数替换仅发布一次，重复扫描没有新发布 |
| 拖动中框选 | `dispatch-red-marquee.log` 未捕获。修复后 `effect-marquee` 的首次、同格移动 64 次、按住 Ctrl 和释放 Ctrl 累计捕获 1、1、2、3 次。[本次夹具](../../build/legacy-scene-dispatch-f6lzrmo3/effect-marquee/result.log)同格单次约 2.49 毫秒，含输入和重绘。此前一次约 1.30 毫秒，不能据此推算独立快照耗时或帧率 |
| 重复行和混合单元 | `dispatch-red-repeat.log`、`red-repeat-view.log` 复现前一行缺失。`red-mixed.log` 有五处选择断言及三处表情刻度失败。[PMX 夹具](../../tests/pmx_display_group_tests.cpp)修复后 244 项通过，包括固定根、同一组内两次引用、负帧、混合组选中部分成员及空选区首次按下。根投影用 147 行触发容量重试，覆盖孤立重复行拒绝和多行单次移动 |
| 场景和手势 | `cases-09.log` 六项通过，`scene-09.log` 场景读取契约 482 项通过。`dispatch-09.log` 12 项通过。另见 `history-*-09.log` 选区、负帧手势、键移动和批量操作。普通 DLL 经 `run_ui_curve_edit_probe.py --check-access` 验证 PMX、PMD 和三种权限，见 `ui-09/summary.json` |

## 原版行为对照与保留项

复用原版 MMD 9.32 已有只读观测，原版 MMDLua 与同一观察插件加载在本轮 MMS 的非输入桌面。比较脚本校验 PMM、VMD、参考头、插件、采样步骤和退出记录。没有重跑原版。原版启动条件和已知差异见[框选记录](abi-timeline-marquee-2026-12-16.md)。

- [选择命令](../../build/modern/timeline-rows-01a26bf5/commands-comparison.json)中，初始清空成功的原版样本和本次 `mms-batch-late` 的 15 步相同。另两轮原版清空后保留不同初值，不能合并为相同前提。
- [异步消息两轮](../../build/modern/timeline-rows-01a26bf5/marquee-runs.json)的 46 个锚点各自均一致。原版两轮在 3、8、24、30 的标记不一致。MMS 第一轮与原版首轮的差异为 6、8，其中步骤 6 回拖至根键时标记仍为空，释放时已恢复。第二轮仅步骤 8 有差异。保留脚本对稳定步骤 6 的失败结果。
- [同步发送两轮](../../build/modern/timeline-rows-01a26bf5/sync-runs.json)只改变鼠标消息的投递方式，两轮与原版首轮均仅在步骤 8 有差异，42 个稳定步骤都一致。该对照没有证明异步差异的根因。后续需区分采样早于处理、临时选择更新和投影发布时间。
- [后续实测](abi-timeline-order-2026-12-16.md)补充原版活动模型、重复行、非空附件和非根重力，修正兼容投影为每个骨骼或表情仅保留最后显示行。跨零行为仍缺直接观测。原版释放后空指针旧计数、跨屏与替换面板、坐标授权写回仍待验收。[滑块与表情读数](abi-slider-pairs-2026-12-16.md)属于 MMS 编辑器行为，单独记录。
