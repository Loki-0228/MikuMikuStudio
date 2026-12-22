# 模型分组名称、成员记录和选择标记

## 可以完成的操作

普通插件可用 [`mms.timeline` 1.0](../../sdk/mms/timeline-marquee.md#分组标题与逐行标记)绘制当前模型的完整分组，逐条区分重复成员并读取选中状态。此前[行投影](abi-timeline-classic-2026-12-16.md)还缺名称表、两张成员表和配套计数。

1. [普通 DLL](../../tests/plugins/ui_catalog_probe.cpp)先用 `readModelTracks` 获取模型 ID、代次、行修订和成员顺序，再调用 `readModelTrackLabels`。与 `mms.scene.readName` 的单个对象名不同，记录与轨道逐条配对，含两个独立语言槽和引用标记。头部为 56 字节，标签记录为 32 字节，当前 x64 函数表为 48 字节。没有旧表降级路径。
2. [提供端](../../src/plugins/timeline_model_labels.inc)支持 Unicode 和窄字节。输入身份失效或实际布局与发布版不一致时拒绝读取。[服务包装](../../src/plugins/scene_store.cpp)检查线程、重入、缓冲重叠、长度和 UTF-8 边界。两侧短缓冲只发布所需记录数和字节数。普通二维数组和文本均由调用者提供。
3. [兼容层](../../src/plugins/legacy_model_timeline.inc)通过 [Facade](../../src/legacy_adapter/native_scene.cpp)读取存储槽，在隔离视图分别分配 101 字节的组名记录、46 字节的骨骼和表情记录。骨骼引用位于 `display_frame_rows[0]`，表情位于 `[1]`。同一目标的重复引用保留。专用表情组内的原版组号为 1。引用标记与业务选择分别传递。三项计数仅在全部记录通过检查后发布。宿主地址和成员指针均不作为查询结果。
4. [面板刷新](../../src/window/ui_panel_sweep.cpp)识别同帧改名和标记变化，布局不动时保持行修订。后台在下一安全时机取得新副本。[私有视图](../../src/plugins/legacy_scene_memory.cpp)独立处理三张表的扩缩容、重定位和丢弃。没有增加直接写回权限。

## 缺失英文名

原版 9.32 的固定显示行名称为 `表示･IK･外親`，两个分隔字节都是 `A5`。[PMX 加载器](../../src/model/pmx_load.cpp)改用与登记逻辑一致的日文标签。备用名空缺与显式同名必须在导入时区分。缺名编号沿用文件顺序，空日文说明不消耗原版序号。MMS 原生名称、项目保存和 Unicode 回退方式保留。缺名来源随[显示表](../../include/mikumikustudio/display_capacity.hpp)释放，并纳入资源预算。

- 第一轮读取非零表情索引的[原版](../../build/modern/timeline-labels-01a26bf5/stock-distinct15/readout.txt)与[修复前 MMS](../../build/modern/timeline-labels-01a26bf5/mms-distinct15/readout.txt)时，表情备用名分别为 `Null_01`、`Null_02` 和 `uv`、`uv1`。
- 另造两份 PMX 对照。英文名留空时，根骨、两个骨骼、两个可见表情和 MixA 分别为 `Null_00`、`Null_01`、`Null_02`、`Null_04`、`Null_05`、`Null_09`。明确写入同名时，原版原样保留。两种情况均用同一条转换路径。编号来自 `fallbackOrdinal`，只有兼容层格式化为原版字符串。

## 原版与 MMS 实测

[采样目录](../../build/modern/timeline-labels-01a26bf5/)内用自制 PMX 和 PMM、原版 MMDLua 与 [只读插件](../../build/modern/timeline-labels-01a26bf5/classic_reader.cpp)获取声明所指向的记录。插件核对样本计数后，按仓库的组名和成员类型读取两列有界文字、组号、目标和标记，不读取未定义尾部或导出地址。对照覆盖 MMD 9.32 隐藏启动与 MMS 非输入桌面，不含屏幕视觉验收。

在采样目录执行 `python -B compare_labels.py 25` 可复查[原始结果](../../build/modern/timeline-labels-01a26bf5/labels-25.json)。先核对同组双方的模型、工程、观察插件、加载器及参考头摘要，再逐步比对记录。MMS 样本共用宿主 `b3ee397b756b`、Facade `3579575dfc72` 和观察插件 `c000c2364278`，均为 SHA-256 前缀。运行副本位于 C 盘临时目录，采样输出另存于工作区。若临时副本不再保留，需要重新采集才可复核可执行文件摘要。

| 场景 | 步数 | 名称、成员、计数相同 | 连同展开位相同 | 同位置操作的核心行为相同 |
| --- | ---: | ---: | ---: | ---: |
| 重复表情、混合组及框选 | 61 | 61 | 49 | 41 |
| 初始折叠 | 32 | 32 | 32 | 12 |
| 初始滚动 | 29 | 29 | 29 | 21 |
| 自定义组内两个非零表情 | 12 | 12 | 7 | 5 |
| 同一对表情在专用组内 | 12 | 12 | 12 | 10 |
| 英文槽为空 | 12 | 12 | 7 | 5 |
| 备用名明确与主名相同 | 12 | 12 | 7 | 5 |
| 合计 | 170 | 170 | 143 | 99 |

每步包含 29 个组名、26 个骨骼引用和 2 个表情引用。按 MMS 实际折叠动作独立推算的组标记和行索引 170 步均相符。27 步直接对照的展开位不同，原因是自定义组的表情在原版集中显示。同位置核心行为要求拖动模式、模型键、键链端点和三张完整命中表均相符。

另做了 [10 步语义选择](../../build/modern/timeline-labels-01a26bf5/marks-18-28.json)。依次选择表情 1、表情 2、骨骼、表情 1 和重复骨骼时，表情标记均为 `10 → 01 → 00 → 10 → 00`，骨骼记录的标记没有随业务选择变化。两次点击专用表情组头时原版均为 `11`，MMS 均为 `00`。MMS 两个表情属于自定义组，原生表情组为空。不能把原版组头点击直接交给同位置的 MMS 控件。

## 定向验收与剩余工作

- [增量构建](../../build/modern/timeline-labels-01a26bf5/build-source-final.log)覆盖宿主、MMDFacade、mms_plugin_ui_catalog_probe、bone_motion_host_probe 和 C 布局。源引用与[编译依赖清单](../../build/modern/timeline-classic-01a26bf5/consumers.json)未发现其他依赖时间轴函数表的插件。保留共享中间目录、宏重定义与既有测试析构警告。
- 首次链接后台测试时 D 盘空间不足。无损压缩本任务的中间文件和历史样本后[重新构建](../../build/modern/timeline-labels-01a26bf5/build-verify01.log)。首轮历史测试中的相机模拟表缺少新入口，补齐模拟服务后[复测 19 项](../../build/modern/timeline-labels-01a26bf5/accept02.log)通过，另有 [插件 ABI 契约](../../build/modern/timeline-labels-01a26bf5/plugin-contract.log) 46701 项检查通过。
- [普通插件五组](../../build/modern/timeline-labels-01a26bf5/ui-results/summary.json)含 PMX、PMD 和三种权限。6 条轨道各 512 次采样，[PMX](../../build/modern/timeline-labels-01a26bf5/ui-results/mms-ui-catalog-host-pmx/host.log) 的 UTF-8 和存储槽平均分别为 2.194、0.776 微秒，[PMD](../../build/modern/timeline-labels-01a26bf5/ui-results/mms-ui-catalog-host-pmd/host.log) 为 1.181、0.501 微秒。这是小模型的调用成本。
- [后台及生命周期 13 组](../../build/legacy-scene-dispatch-sbc30w76/summary.json)通过。仅改名、仅改标记、只换折叠成员均触发一次新副本。重复刷新不额外发布。[隔离测试](../../tests/legacy_timeline_projection_checks.inc)覆盖错代、非法长度、私有修改丢弃和同代次扩缩容。
- 五字段仅记部分实现。非活动模型、Root 骨骼引用引起的尾行、空表、超出原版计数范围、改名撤销和保存重开、受控写回还需验证。下一项是核查普通插件能否按明确的表情引用和骨骼集合修改列表选择。`mms.selection.applyTimeline` 修改的是关键帧选区。旧坐标写入继续等待组件与选择能力验证。
