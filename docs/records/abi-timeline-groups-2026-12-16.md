# 折叠组移键、附件跨零和原版混合行对照

## 本轮结果

[滚轮分流](abi-slider-pairs-2026-12-16.md)补齐工作区、侧栏和 MMV 形变参数。主窗口使用独立非输入桌面的 PMX 与 PMD 宿主，[复测](../../build/modern/timeline-groups-01a26bf5/wheel-host-final.log)记录 56 组共 224 次检查，其中 28 组在捕获中。未通过实体鼠标、触控板或多屏环境验收。

[普通插件](../../tests/plugins/ui_catalog_probe.cpp)可以在绑定的折叠行使用显式选区移动整格键，也可以把可无损转换的原生附件键同时移过零帧。沿用公开的 1.0 契约，未变更 SDK 结构或函数表。负帧与可重排自定义混合组属于 MMS 的编辑能力。兼容层的原版混合行映射仍有差异，尚未接通旧坐标写入。

## 实现与约束

1. [按下事件](../../src/plugins/ui_input.cpp)使用当前网格实际命中。普通插件读取选区和单格范围后请求显式移动。[提供端](../../src/plugins/timeline_selection_host.inc)按操作结果检查该格全部成员，捕获后复核行修订、成员与选中状态。可含其他轨道，缺少一个成员则整组拒绝。展开头、空格、固定零帧和陈旧来源分别拒绝。[行索引](../../src/plugins/timeline_selection_rows.hpp)只在按下与捕获时解析，指针移动不重复枚举。单键查询和隐式起草仍拒绝组头。取消只按保存的业务键恢复。
2. [按下快照](../../src/animation/negative_bound_drag.inc)按附件槽收集两侧完整轨道，与相机和环境轨共用邻键边界和禁止落在零帧的偏移。滚出网格的附件也参与约束。[共同历史](../../src/plugins/native_signed_key_delete.inc)对不跨零的附件保留直接移键路径，保留原槽。[跨零准备](../../src/animation/negative_frames.cpp)在释放时生成两侧的候选键，保留位姿、比例、透明度、显示、阴影和父级字段，按同一事务提交。无法精确表示的线性或自定义曲线、附加数据仍走同侧路径。
3. [正帧轨道](../../src/plugins/native_global_key_delete.cpp)重建按有效前缀核算，末尾仅跳过全零记录，内部空洞和高位槽仍计入。重放时复核尾部，不能忽略后来写入的备用字节。先前按全部容量计费导致 [27 轨预览失败](../../build/modern/timeline-groups-01a26bf5/history-key-move-source-01.log)。[修复后](../../build/modern/timeline-groups-01a26bf5/history-key-move-source-03.log)按下快照计入 19,442,888 字节，覆盖稀疏槽 9、9999、同侧移动和跨零往返。此数仅为按下快照计费。

## 原版与 MMS

[自制夹具](../../build/modern/timeline-groups-01a26bf5/mixed_fixture.py)在两个显示组内以相反顺序重复同一骨骼和表情，均有第 12 帧的键。用同一参考头、原版 MMDLua 和[只读观察插件](../../build/modern/timeline-groups-01a26bf5/reader.cpp)比较原版 9.32 与 MMS Release。观察通过插件正常加载与公开 getter 完成。三个 PMM 依次从展开、第二组折叠、顶部滚动三行开始。每组比较完整的骨骼和表情命中表、滚动值、模式以及中间键与链端。竖向行号均从零开始。

[首次对照](../../build/modern/timeline-groups-01a26bf5/group-comparison-4-4.json)最后一次折叠操作分别点击两端对应组头。[新构建复测](../../build/modern/timeline-groups-01a26bf5/group-comparison-4-6.json)重用原版样本，改为在相同行号操作，覆盖旧坐标直接套用的风险。两次比较共用原版数据。原版隐藏启动时一次自行显示，已停下该轮。私有桌面一次未产生 MMDLua 事件。正式采样在等待及发消息时保持自有原版窗口隐藏，MMS 使用独立非输入桌面。未做视觉验收。

| 新构建同位置操作 | 步骤对数 | 两个中间键一致 | 全部六个核心字段一致 |
| --- | ---: | ---: | ---: |
| 展开 | 42 | 30 | 0 |
| 折叠 | 32 | 14 | 0 |
| 滚动 | 29 | 23 | 2 |
| 合计 | 103 | 67 | 2 |

全部一致的两对为 `scroll-plus4` 和 `scroll-plus5`。均已滚出表情轨道。

- 展开时原版表情在第 4 行、骨骼在第 8 行。MMS 保留自定义表情成员，兼容网格的表情在第 7 行、骨骼在第 8 行。折叠第二组后，原版第 7 行只移动骨骼，MMS 第 6 行同时移动两者。双折叠操作中相同的按下点也会影响不同键。禁止按同一行号或最近位置猜测。
- 两端 `list_scroll` 取值一致，覆盖 0、1 以及 3 到 8。[布局测试](../../tests/legacy_memory_layout_tests.cpp)用独立结构核对类型与偏移，[快照测试](../../tests/legacy_timeline_projection_checks.inc)核对先后读取 3、8 时副本互不改变。仅验收参考头第 1645 行的编译期断言。字段只读来源为 `mms.timeline.readView.listScroll`，写回、跨线程生命周期和逻辑行映射仍需验证。
- 原版同一键槽和原帧在不同组布局中，拖动记录中间两个整数仍会变化。保留观测值，不据此生成常量或按插件区分。

## 定向验证

- [Release 增量构建](../../build/modern/timeline-groups-01a26bf5/build-final.log)与 [8 项 CTest](../../build/modern/timeline-groups-01a26bf5/accept.log)通过，含两种布局、兼容快照、滑块刷新、两类面板、组件目录及混合组。原有宏重复、共享中间目录与类型转换警告保留。
- [普通 DLL](../../build/modern/timeline-groups-01a26bf5/ui-idle/summary.json)覆盖 PMX、PMD 和三种权限。双附件从 (2,4) 移至 (−4,−2) 再返回，验证隐藏邻键、重放、取消、通知与单次提交。折叠行以 −10、12 帧触发显式组移动，复核 −8、14 帧和恢复。各采 128 次交替移动，PMX、PMD 同步分发均值分别为 514.44 和 1169.01 微秒，含测试窗口开销，不用于推断渲染帧率。
- [前一次 PMX 运行](../../build/modern/timeline-groups-01a26bf5/ui-final/mms-ui-catalog-host-pmx/host.log)在工程重置前的保留层像素检查失败，实际值 3a0066，期望 985012。未改测试或二进制，单独复测五组均通过。一次性像素差异原因未定位。
- [稀疏源](../../build/modern/timeline-groups-01a26bf5/history-key-move-source-03.log) 3588 项、[带符号移键](../../build/modern/timeline-groups-01a26bf5/history-signed-key-move-03.log) 13540 项、[手势](../../build/modern/timeline-groups-01a26bf5/history-signed-gesture-03.log) 48472 项通过。原生小型用例覆盖混合骨骼与表情格的漏选、重复成员、空格、零帧、过期和展开后取消。普通 DLL 的折叠移动覆盖单骨骼的两个帧点，未以真实混合格替代该项验收。

下一步先验证原版组头与重复成员对应关系，再建立兼容行到业务轨道的映射。附件在真实父骨骼变更、异侧作者曲线、保存重开和跨屏布局下仍待验收。
