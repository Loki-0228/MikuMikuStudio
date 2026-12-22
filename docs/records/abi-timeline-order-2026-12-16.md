# 时间轴采样顺序、附件身份与原版模型行

2026-12-16，在 [MMS Release 与 MMD 9.32 对照目录](../../build/modern/ordered-marquee-01a26bf5/)中保留脚本、样本和增量验证结果。此前的[重复行记录](abi-timeline-rows-2026-12-16.md)说明原生界面的多行语义。以下实测单独约束旧版可见的结果。

## 滑块及框选输入

[滚轮分流](abi-slider-pairs-2026-12-16.md)补测了滚轮直达父窗口时的捕获。没有改变轨道条的键盘操作，也没有注册插件私有窗口。

同一次框选中，指针停在相同坐标而 Ctrl 状态改变，以前没有重新计算。现在在收到移动样本时比较上次应用的 Ctrl 和 Shift，每次按下重置状态。没有增加定时轮询。见[输入处理](../../src/window/ui_mousemove.cpp)及[后台夹具](../../tests/plugins/legacy_worker_marquee_checks.inc)。`dispatch-baseline.log` 复现，`dispatch-04.log` 通过。64 次同格移动的捕获总数仍为 1，同点清除与恢复后分别为 2 和 3。小场景含重绘每次约 1.54 ms，没有推算复杂工程帧率。

### 先后顺序

- [排队测试](../../tests/plugins/legacy_queued_marquee_checks.inc)在真实窗口过程和 DLL 回调中分步执行，不靠等待固定时长判断。选中、清除、待取、已取未派发、派发后和松开六个状态，时间轴与兼容视图的标志分别为 15/63、0/48、0/48、0/48、15/63、15/47。见[原始输出](../../build/legacy-scene-dispatch-i3e6hx5y/timeline-ui/result.log)。
- [两轮交错实验](../../build/modern/ordered-marquee-01a26bf5/check-race.json)对每次移动分别在消息队列前后投递读取，并从外部同步读取。92 次同步读取均早于移动处理，其中 83 次早于两条队列读取，9 次在两条读取之间。92 次队列读取均得到正确的前后状态。
- [按队列顺序回读](../../build/modern/ordered-marquee-01a26bf5/posted-runs.json)一轮取消固定移动等待，一轮保留 150 ms。每轮 46 步，原版两轮互相一致的 42 步均匹配。步骤 3、8、24、30 在原版自身不稳定。早期步骤 6 缺分发时刻，无法事后确认它一定由同步读取抢先造成。

## 附件身份与显示行

[发布行](../../src/window/timeline_rows.hpp)同时保存附件和键池身份。原生点击、框选、公开时间轴读取和选区查询验证当前槽及所属实例，命中缓存还要检查容量与帧。选区整体校验先于清空，按 `AccessoryKey::selected` 更新。清空包含仍有效但不可见的附件，跳过未绑定的预分配池。

[PMX 夹具](../../tests/pmx_display_group_tests.cpp)先复现同槽换对象、同对象换键池后仍可读取和点击误选，共 3 处失败，见 `red-accessory2.log`。修复后 264 项通过。未把兼容视图中的对象指针当成授权身份。

## 原版与 MMS 实测

[对照报告](../../build/modern/ordered-marquee-01a26bf5/timeline-results.json)由[比较脚本](../../build/modern/ordered-marquee-01a26bf5/compare_timeline.py)生成。原版使用隐藏测试进程，MMS 使用非输入桌面。两端加载同一标准 PMM 副本、模型、原版 MMDLua 与同一只读观察 DLL，核对输入摘要、参考头、步骤、退出状态和输入未变。每次读四个 200 列数组及四个 200 × 200 网格。原始差异全部保留在 raw。对齐后核对整表、手势和活动记录的有效字段。未对未定义字或释放后的残留计数强求字节相同。

| 样本 | 已核对范围 | 观察结果 |
| --- | --- | --- |
| stock-center 与 mms-center2 | 调整左栏宽度以露出相同关键帧后 26 步 | 五轨同时 15→17→15，单独重力 15→17→15，附件 15→17→15 和 31→29→31。命中、手势及活动记录有效字段一致。下标 4 为附件，记录使用第 2、3、4 个整数表示键槽、附件槽、原帧 |
| stock-single2 与 mms-single2，stock-twice 与 mms-twice2 | 露出第 16 帧后各 5 步 | PMX 单次引用在行 3，重复引用只在行 4。骨骼槽 4 从 16 移至 18 并返回，拖动记录保持原帧 16。骨骼根在行 0，显示根在行 1，槽 0 均写作 -10 |
| stock-face 与 mms-face，stock-faces 与 mms-faces | 各 3 步 | 单次表情引用的根键在行 3，重复后只在行 4。两个文件均未测非根表情拖动 |

[兼容投影](../../src/plugins/legacy_timeline_projection.inc)复用已校验的槽位标记，从最后一个显示位置反向投影，随后聚合折叠组。MMS 原生界面和 `mms.timeline` 保留全部行以及 `MMS_TIMELINE_REPEAT`。重复键只应用一次预览、只建一条拖动记录。折叠和隐藏重复行仍需原版对照。

### 模型选择器

[原生属性](../../src/plugins/integration.cpp)在现有 `mms.ui` 1.0 中注册两个无对象、只读、无符号整数属性。普通插件以空对象调用 `readProperty`，使用完毕调用 `releaseValue`。当前行 `mms.property.model.selected` 在相机模式为 0。最近的模型行 `mms.property.model.remembered_row` 用于返回模型。行号不作为跨重排的对象身份。读操作不创建历史，不发起求值。

原版同一个双模型 PMM 中，控件 436 依次选择 2、1、0、2、0、1，参考头名为 `model_count` 的值依次为 2、1、1、2、2、1，模型总数始终是 2。[Facade](../../src/legacy_adapter/native_scene.cpp)从正式 UI 服务取得最近模型行，检查线程、阶段、类型、范围和租约，只更新自有快照。切换序列两轮均一致。需要已加载总数的插件可读 `mms.scene.describeLiveObjects` 的 `models`。

- stock-combo 和 stock-combo2 在相机模式打开该工程时默认行 2。MMS 两轮均为 1。控件 536 首次返回模型也分别落到 2 和 1。MMS 保留保存目标的[工程恢复约定](../../tests/pmm_project_settings_tests.cpp)，未用常数或模型总数覆盖。不同模型排序和工程重建时的原版规则仍需核对。
- stock-five2 与 mms-five3 在靠近右侧的重力第 31 帧操作时，步骤 9 至 11 的活动记录不同，步骤 10 的临时帧和四条全局命中也不同。未把这组计入通过。[后续同边界对照](abi-timeline-boundary-2026-12-16.md)分离了已选键往返移动和首次按下未选键后拖出的路径。
- 原版在部分释放步骤仍保留计数或旧列表状态。附件记录第一个整数出现不同值。MMS 清空释放后的列表和未定义字。还缺多附件滚动、跨零拖动、实际替换面板、跨屏 DPI 与旧坐标受控写入验证。没有增加允许旧插件直接写入的范围。

## 定向验收

增量构建见 `build-04.log` 和 `build-05.log`。场景、历史、负帧、PMX 和快照 6/6，布局、D3DX、Facade 原生场景与宿主 4/4，实际 DLL 分发 12/12。见 `cases-04.log`、`contracts-05.log` 和 `dispatch-04.log`。选区、批量时间轴、带符号手势、移动和聚合删除五个历史入口分别通过。普通 DLL 的 PMX、PMD 和三种访问模式见 [UI 汇总](../../build/modern/ordered-marquee-01a26bf5/ui-05/summary.json)，两种模型的 host.log 均记录 UI model selector DLL PASS。未做全量回归。
