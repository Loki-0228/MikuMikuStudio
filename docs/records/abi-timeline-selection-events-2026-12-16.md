# 时间轴选区通知和全选命令验收

## 复现和修复

按[插件界面规范](../PLUGIN_UI_PRESENTATION.md)复核替换时间轴。此前普通插件能[框选和移动](abi-timeline-marquee-2026-12-16.md)，却只能通过反复读回发现原生改选。`SelectionReeval` 在数值手柄移动时也会执行，零位移选择和部分菜单命令又可跳过它。仅监听历史同样会漏掉纯选择。

- [`selection.h`](../../sdk/mms/include/mms/selection.h)声明事件 18。沿用唯一的 [`mms.events` 1.0](../../sdk/mms/include/mms/events.h) 和 40 字节选区头。事件只发送给显式订阅且持有 `selection.timeline.read` 或 `selection.timeline.edit` 的客户端。一般广播入口不能伪造或转发该事件。[SDK 示例](../../sdk/mms/selection-events.md)展示回调、生命周期和退订。
- [管理器](../../src/plugins/manager.cpp)接收原生选择、选择提交、共同历史和工程切换的变化信号。没有订阅者时直接返回。历史信号只记状态并投递唤醒。[分发器](../../src/plugins/timeline_selection_events.inc)在 UI 线程安全边界统一读回，遇到正在执行的回调、受控编辑或未释放的选择手势时延后处理。冲突或损坏的键池需要新的编辑器信号才重试。
- [提供端](../../src/plugins/timeline_selection_host.inc)保留独立于读写修订的选区基线。比较工程代次、活动模型和已选附件身份、业务键及部分选中标记。相同集合内的池搬迁、回滚和无关场景修改不会按同数改选处理。只有场景修订变化时仍会更新写入令牌，保留已有导出结果。明细查询始终检查当前源。
- 首次订阅异步发当前选择。后续按批次合并。回调可以退订自身或相邻订阅，回调中创建的订阅延至下一次投递。停用在可能提前返回的清理路径之前移除订阅。没有新增插件专用判断。

## 主动发现的副作用

[原生组选择](../../src/window/frame_line_edit.cpp)曾把骨骼键的 `physicsDisabled` 与保留字节一起清零，显示、表情也清理了相邻字节。纯选择不产生撤销，用户可能无从恢复原有物理标记。`contracts-red.log` 记录 [PMX 夹具](../../tests/pmx_display_group_tests.cpp)的 4 项失败。修复后只改选择标记，`contracts-green.log` 中同一夹具 149 项通过。

模型的 217、218、220 与[全局轨道的 237 至 241](../../src/window/command_file_menu.cpp)现在一起选择[同类负帧](../../src/animation/negative_timeline_draft.inc)，不依赖显示行和展开状态。负帧属于 MMS 扩展。相机模式下的 Enter 和重力对话框登记复用 `ClearGlobalFrameSelection`，原生框选期间在松手后统一处理。

## 原版 MMD 9.32 对照

本次本地证据目录为 `build/modern/selection-events-01a26bf5`。沿用上一轮的普通只读观察插件和测试工程，通过原版 MMDLua 加载同一 VMD，点击空白处，依次两次执行每个全选命令，然后新建。原版在默认桌面隐藏启动，MMS 在非输入桌面启动。未对用户窗口发送操作。`probe.py`、`steps.py` 与 `compare_commands.py` 保留操作和检查方式。`commands-comparison.json` 记录实际散列、窗口尺寸与差异。

| 步骤 | 同一空选区起步的原版与 MMS |
| --- | --- |
| 237 | 选中相机 0、4、6 帧 |
| 238 | 保留相机，加入灯光 0、4 帧 |
| 239 | 保留上述键，加入阴影 0、4 帧 |
| 240 | 加入重力第 0 帧 |
| 241 | 工程没有附件，四条全局轨道未变 |

`stock-batch` 与 `mms-batch` 各 15 个点的读回完全相同，SHA-256 为 `eef3a1f65e9d48d7d8669833f32e4baf26fa1d9ae92b2395fc7c79e6043779a5`。另两次原版 `repeat-batch` 和 `confirm-batch` 在清选步骤未观察到有效起点，仍保留导入时的选择，步骤 3 至 7 的选中标记与首轮不同。分别从各自起始状态检查，三次原版和 MMS 均符合每次只增加目标家族、重复选择保持结果的行为。此项没有验证带附件的选择、模型物理键筛选或原版事件机制。

首次取证后，工作区的播放追帧相关源文件和 Release 宿主发生更新。`mms-batch` 保存了首个宿主快照，`mms-batch-late` 使用更新后的宿主独立复测，15 个采样点与首轮原版再次一致。各自的 `result.json` 记录实际二进制散列。下列专项测试数据来自对应的测试程序，未将播放改动计为本轮工作。

## 增量构建和定向验证

已检索工作区的 `mms.events`、`MmsSelectionApiV1`、选区头文件、事件种类和掩码使用方。新常量放在 `selection.h`，未改公共事件结构和函数表布局。直接使用新事件的普通插件为 `mms_plugin_ui_catalog_probe`。未发现内置 path_tracing、PhysX-MMS、PPF-Bone、MMV4MMS 或 MME-RE-Native 消费该事件。`draft-build-03.log` 包含正式宿主、直接插件和关联测试的 Release 增量构建。`draft-build-04.log` 至 `draft-build-07.log` 补编后续夹具变更。

| 本地日志 | 范围与结果 |
| --- | --- |
| `contracts-03.log` | 11 项 CTest 全部通过。含 [事件与权限](../../tests/plugins/events_tasks_service_tests.cpp) 179 项检查、C 布局、SDK、组件输入、模型显示组、骨骼登记、场景读取和面板命令。 |
| `models-07/summary.json`、`models-07.log` | [普通 DLL](../../tests/plugins/ui_catalog_probe.cpp) 和[宿主运行器](../../tests/plugins/run_ui_curve_edit_probe.py) 在 PMX、PMD、仅设置、仅手柄及无输入权限五种配置通过。覆盖回调内完整读回、同数换选、往返合并、重入退订再订、原生点击、四条全局轨道的全选和重选、框选、零位移、预览取消、移动及撤销重做。模型和相机来回切换、纯重绘静默、空选区换工程和停用拒绝重新订阅均有独立断言。 |
| `history-*-03.log` | 共同历史信号、时间轴选择、正负帧手势、移键、30 万键、相机及骨骼插值七组通过。场景单独变化后，重新读回使旧令牌过期，观察阶段在禁止分配下保持静默。 |
| `environment-03.log` | PMX、PMD 经过原生窗口跨零移动和 PMM 重开，执行 239 同时选中负帧与固定阴影根键，保留其他轨道、有效负载、场景与历史。 |
| `ordinary-timeline-drag-03.log`、`ordinary-model-timeline-drag-03.log`、`camera-interpolation-03.log` | 真实窗口下相机和骨骼拖动、取消、PMM 重载和插值命令通过。 |
| `negative-03.log`、`negative-05.log`、`negative-06.log` | 旧夹具在默认只记显式提交时要求撤销一次调整，首次失败。仅在[隐藏测试进程](../../tests/negative_frame_host_tests.cpp)中打开调整记录，保留原断言，核对新增一步及撤销后的两个分支，30 项通过。未修改用户设置。 |
| `legacy-03.log` | 普通、嵌套、时间轴、带符号时间轴、后台效果、后台刷新和停用七组旧插件分发通过。 |
| `selection-watch-example.log` | SDK 订阅示例经 MSVC C++17 语法检查。 |

`dense.json` 保存[30 万键压力夹具](../../tests/native_bulk_timeline_checks.inc)的五次样本。提供端建立首次观察基线的中位数为 3.430 毫秒，复核相同选择为 2.113 毫秒，回滚后复核为 3.262 毫秒。该测量不含 DLL 传输与窗口绘制。实际 DLL 交替框选每组 128 次，PMX 全局与模型分别为 7.75 和 7.41 微秒每次，PMD 为 8.78 和 7.53 微秒每次。没有把这些值用于推断完整渲染帧率。

`comparison-07.json` 及同批次 PMX、PMD 记录复核既有原版相机锚点 4 → 6 → 4、网格命中和六个插值通道初值。`tools/audit_mmd_plugin_contract.py` 重建结果与仓库文件散列一致。通知和有符号全选为 MMS 能力，逐声明分类未变化。

## 仍需验证

下一步由普通插件在收到框选通知后解析当前插值参数，核对同数换选、陈旧手柄、组件重排与替换后的编辑和撤销。还要验证同模式模型换槽、带附件的槽位复用、独立曲线窗口与旧撤销路径。事件不逐项报告复合显示键内部成员的改选，显式读回仍需复核可达键。旧坐标写回和八类命中表保持独立待办。
