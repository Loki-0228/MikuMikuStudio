# 按模型读取编辑标记与切换表情面板

2026-12-16，Windows x64 Release。承接[模型成员选择](abi-model-member-selection-2026-12-16.md)。这次验证四个旧字段的读取、普通插件的命令以及后台副本。四个字段均记为部分实现。旧消息坐标、原版写入和其他模型字段不计入本轮结论。

## 原版行为

[MMD 9.32 采样](../../build/modern/member-read-01a26bf5/stock/comparison.json)使用原版 MMDLua 和经常规插件入口加载的[只读观察插件](../../build/modern/member-read-01a26bf5/stock/observer.cpp)。两次独立非输入桌面的启动均在采样前以 `0xC000041D` 退出。有效采样在 Default 桌面以隐藏方式启动，窗口曾自行显示一次并再次隐藏。[运行记录](../../build/modern/member-read-01a26bf5/stock/hidden01/result.json)的 779 个前台样本中，采样进程占 0 个。不能据此断言整个过程没有闪窗。原件校验保持一致。

原版从 PMM 打开，MMS 测试宿主直接载入同一份 PMX。两端 PMX 的 SHA-256 均为 `00d47f9d280017d0c686e5a3a6623210b488ad097358f307cef483ee64e66235`。原版打开、重复采样和布局准备共 3 步，MMS 用普通命令将初始焦点对齐到骨骼 1。初值单独核对。之后 7 个列表操作和 6 个对照操作逐步核对以下五组数据，[13/13 一致](../../build/modern/member-read-01a26bf5/compare-instances01.json)。骨骼字节按索引 0 至 3 排列，表情字节按两条源引用排列。面板前三项一直是 −1。

| 操作 | 保留焦点 | 骨骼字节 | 显示标记 | 第四面板 | 表情字节 |
| --- | ---: | --- | ---: | ---: | --- |
| 点表情 1 | 1 | 0000 | 0 | 1 | 10 |
| 点表情 2 | 1 | 0000 | 0 | 2 | 01 |
| 点骨骼 1 | 1 | 0100 | 0 | 2 | 00 |
| 回到表情 1 | 1 | 0000 | 0 | 1 | 10 |
| 再点骨骼 1 的另一处引用 | 1 | 0100 | 0 | 1 | 00 |
| 点表情组 | 1 | 0000 | 0 | 1 | 11 |
| 重复点表情组 | 1 | 0000 | 0 | 1 | 11 |
| 点显示轨 | 1 | 0000 | 1 | 1 | 00 |
| 点根骨 | 0 | 1000 | 0 | 1 | 00 |
| 再点显示轨 | 0 | 0000 | 1 | 1 | 00 |
| 点骨骼 2 | 2 | 0010 | 0 | 1 | 00 |
| 点表情 2 | 2 | 0000 | 0 | 2 | 01 |
| 回到显示轨 | 2 | 0000 | 1 | 2 | 00 |

`selected_bone` 可在勾选清空后保留。`config_track_visible` 在这些操作中仅在选中显示轨时为 1。不能由这组数据推出它在前后关键帧导航或显示隐藏操作中的全部含义。`list_selected_bone` 和 `config_track_row` 没有作为选择标志使用。

## MMS 正式服务和旧视图

- [唯一的 1.0 函数表](../../sdk/mms/include/mms/selection.h)在本轮记录时为 112 字节，后续[骨骼编辑标记](abi-bone-edits-2026-12-16.md)已将 x64 表扩为 120 字节。`readModelMarks` 位于偏移 104，头 `MmsModelMarksV1` 为 88 字节。按对象 ID、代次和可选槽位查询，已知槽位及容量时只需一次调用。相机模式下也能查指定模型。返回工程和场景修订、两类数量、活动骨骼、保留焦点、逐骨勾选原字节、显示标记和四个表情目标。空指针和零容量仅取头。短缓冲只返回所需骨骼数。工作线程不得直接调用。
- [宿主提供端](../../src/plugins/timeline_selection_host.inc)读取已发布身份。活动骨骼要求对应勾选仍在，保留焦点不能授权编辑。焦点随对象代次失效。[面板刷新](../../src/window/ui_panel_sweep.cpp)同时处理原生清空和先清当前骨再重绘的路径。
- [Facade 客户端](../../src/legacy_adapter/native_scene.cpp)显式申请成员读取权限。默认内置客户端没有该授权。旧视图在[构造期](../../src/plugins/legacy_scene_memory.cpp)逐槽核对服务结果、对象、工程、修订和数量，使用独立分配的位图。服务不可用或返回不一致时拒绝新视图。宿主指针不跨服务表。旧视图中 `selected_bone` 取保留焦点，`bone_selected`、`config_track_visible`、`morph_panel_index` 保留读取字节。后台只访问已冻结的副本。
- [命令](../../src/plugins/model_selection_host.inc)沿用成员编辑权限和直接 UI 命令。`MMS_SELECTION_ACTIVATE_MORPH` 对应单击，替换集合并切换面板。`MMS_SELECTION_SET_MORPH_PANEL` 只改面板，支持不在显示组中的表情，保留其他标记和选择起点，不重绘整张列表。选择整个表情组继续使用常规集合替换。旧目标存在未提交输入时拒绝改向。受控命令只在回调成功返回并复核来源后生效。
- 活动模型切换表情面板或活动骨骼也触发[显式事件 19](../../sdk/mms/selection-events.md#模型成员变化)。相同目标不重发。原生前后按钮在下次重绘前使后台快照失效，随后相同行重绘不重复复制。几何修订保持不变。
- [共同历史的范围检查](../../src/plugins/legacy_scene_history.cpp)拒绝本模型编辑标记与任何勾选数组或其他模型编辑标记的局部交叠。计划、准备后发布、撤销和重做均检查当前范围。相邻范围允许，失败不能部分写入同笔相机操作。`bone_edited` 的正式读取和普通写回仍待处理。

## 验收

当次日志位于 `build/modern/member-read-01a26bf5`。按[SDK 接入方法](../../sdk/mms/selection.md)复测。依据工作区源文件和依赖记录，直接使用该函数表的插件为 MMDFacade、UI 目录探针和骨骼动作探针。没有发现 path_tracing、PhysX-MMS、PPF-Bone、MMV4MMS、MME-RE-Native 等插件直接消费这张表。按受影响范围增量构建，未做全量回归。

| 证据 | 验收范围 |
| --- | --- |
| [宿主和插件](../../build/modern/member-read-01a26bf5/build-host03.log)、[测试模块](../../build/modern/member-read-01a26bf5/build-contracts02.log)、[双实例测试宿主](../../build/modern/member-read-01a26bf5/build-ui03.log) | Release 增量构建。MSBuild 仍报告共享中间目录警告 MSB8028 |
| [定向 CTest](../../build/modern/member-read-01a26bf5/contracts02.log) | 15/15。C/C++ 布局、模型分组、服务权限和失效、Facade 生命周期、隔离内存、跨模型范围及历史 |
| [普通 DLL](../../build/modern/member-read-01a26bf5/ui-final01/summary.json) | 8/8。PMX、PMD、混合组、原版对照及四种权限。覆盖取消、过期、未提交输入、负帧、事件、退订和卸载 |
| [双实例及对照复测](../../build/modern/member-read-01a26bf5/ui-instances01/summary.json) | 2/2。加载同一 PMX 两次并分别选中不同的骨骼和表情，切换模型、相机、再切回。未列出的表情 0 只改变指定实例。另验证 0.37 → 0.84 → 0.37 切换时命令返回前下拉目标、文本及滑块位置一致，未额外求值或增加历史 |
| [主窗滑块复测](../../build/modern/member-read-01a26bf5/wheel/report.json)及[控件记录](../../build/modern/member-read-01a26bf5/wheel.log) | [增量构建](../../build/modern/member-read-01a26bf5/build-slider.log)保留既有 C4805 测试警告。PMX、PMD 共 224 次滑块滚轮检查和 12 次底栏边界及数值框检查。28 组捕获中检查包含主窗 26 组和地面阴影对话框 2 组。10 次拖动中滚轮未改变松手值 |
| [旧 DLL 派发](../../build/legacy-scene-dispatch-w_9iwakk/summary.json) | 13/13，均核对非输入桌面。`effect-rows` 与 `effect-members` 验证 0x41、0x81 原字节、前后按钮、单独面板变化、折叠和重复重绘 |
| [PMX](../../build/modern/member-read-01a26bf5/bone-final-pmx.log)、[PMD](../../build/modern/member-read-01a26bf5/bone-final-pmd.log) | 每种 4096 次预览、取消、提交、两次撤销与重做、保存重开和停止释放 |

[普通插件探针](../../tests/plugins/ui_member_probe.inc)通过公开表读写。宿主夹具独立核对原生控件，表情引用字节由夹具据原生记录采集并与公开成员集合比较。最后一次对照运行中各连续读取 1024 次，4 骨标记平均 0.034 微秒，57 条轨道中 2 项成员的集合平均 0.214 微秒。仅为该模型的稳定读取耗时，不包括整场景快照、重排或渲染。

已有采样可以用[对照脚本](../../tests/plugins/compare_model_marks.py)重算。原版检查还依赖本机保留的前次采样和原件。

```powershell
$dir = "build/modern/member-read-01a26bf5"
python -B "$dir/stock/compare.py"
python -B tests/plugins/compare_model_marks.py --stock "$dir/stock/comparison.json" --mms "$dir/ui-instances01/summary.json" --output "$dir/compare-instances01.json"
```

## 仍需核实

- 原版多模型、保留焦点在工程重开和重建后的行为，显示轨标记与导航的关系，以及旧插件实际写入的合法范围。
- 完整旧坐标目标解析、重排和替换面板、跨屏 DPI、视觉验收与高密度负载。上表的普通命令没有走旧坐标转发。
- 迁移 `bone_edited` 和剩余模型字段的来源，分开验证未注册姿态、关键帧注册、切帧、历史、无标记数组及失效回滚。
