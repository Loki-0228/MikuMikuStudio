# 模型完整轨道与原版混合组投影

## 要解决的操作

普通插件替换时间轴时，必须能区分折叠组里同一帧的不同业务键，也要能识别空组、没有键的成员和重复引用。只读取屏幕上的非空格会漏掉这些信息。原版和 MMS 还可能把同一表情显示在不同的组中。

- [时间轴 1.0](../../sdk/mms/include/mms/timeline.h)增加 `readModelTracks`。x64 函数表为 40 字节，新入口在 32，输出头为 104 字节，轨道和键分别为 20 字节。只接受当前完整契约。见[读取及命中步骤](../../sdk/mms/timeline-marquee.md#模型的完整行和业务键)。
- [布局](../../src/window/model_timeline_layout.hpp)和[服务](../../src/plugins/timeline_view_host.inc)共用模型身份、代次和行修订。组的成员即使折叠也参与变化判断。网格尚未发布时修订为零，不能据此写入。调用方持有数组，只读轨道可跳过键扫描。短缓冲只返回两个计数，增容后重新整批采样。负帧无原生槽号，多个显示子项的选中状态不同时保留部分选中标记。
- [普通插件](../../tests/plugins/ui_catalog_probe.cpp)在 `FoldedMembers` 中按类型、索引和帧去重，与 `readTimelineRange` 交叉核对。命中后经 `mms.selection.beginTimelineMove` 和 `readDraft` 核对负帧和正帧的移动预览、取消、一次提交、撤销及重做。读取成功不授予写入权限。
- [Facade 适配](../../src/legacy_adapter/native_scene.cpp)通过正式服务读取活动模型轨道。[兼容副本](../../src/plugins/legacy_model_timeline.inc)在本地组织行、反向索引与[命中表](../../src/plugins/legacy_timeline_projection.inc)。生产路径不再照抄宿主用于绘制的行数组。模型键池、名称等其他字段仍须分别审查来源。

## 原版行为与对照方法

在[本地采样目录](../../build/modern/timeline-classic-01a26bf5/)中，用 `classic_inputs.py` 构造 PMX 和 PMM。MMD 9.32 与 MMS Release 使用同一份原版 MMDLua 和只读观察插件。`classic_reader.cpp` 经公开入口读取有类型的字段，对两类不透明的名称和成员指针只记录是否存在。测试没有把原版地址传入 MMS。MMS 使用非输入桌面。这里未进行跨屏或画面验收。

1. 原版五组输入的[行记录](../../build/modern/timeline-classic-01a26bf5/stock-rows-8-mixed-folded-scrolled-distinct-facial.json)和[命中记录](../../build/modern/timeline-classic-01a26bf5/stock-hits-8.json)为基线。非零表情索引 1、2 在混合组和固定表情组之间调换后，原版的 12 对记录全部相同。展开时表情链接为 `[0,3,4,0,0,0]`，折叠后为 `[0,-2,-2,0,0,0]`。
2. 原版固定第 0 行根骨。显示与 IK 行随列表滚动。有专用表情组时，按来源顺序把各组的表情引用归入该组，骨骼保留原组。折叠成员链接为负组头行号。滚出第 1 至 199 行的成员不覆盖仍可见的链接，重复引用取显示位置最后的可见项。直接槽 0 的命中值为 −10，折叠组已选为 −1，未选为 −2。MMS 原生编辑器继续使用模型作者的分组。
3. 在采样目录执行 `python -B classic_compare.py 8 11 mixed folded scrolled distinct facial` 和 `python -B check_rows.py 11` 可复查归档。五组使用相同的 MMS 和 Facade 二进制，SHA-256 前缀分别为 `15689aa0c063` 和 `860ed643c505`。两侧的模型、工程、观察插件和加载器逐对核对。第 10 批中途发生重新链接，最终统计仅使用第 11 批。

| 场景 | 步数 | 按当前状态推算的 10 项相符 | 同位置输入的 8 项行字段相符 | 同位置输入的核心行为相符 |
| --- | ---: | ---: | ---: | ---: |
| 混合组重复引用表情 0 | 42 | 42 | 30 | 22 |
| 初始折叠 | 32 | 32 | 32 | 12 |
| 初始滚动 3 行 | 29 | 29 | 29 | 21 |
| 两个非零表情在混合组中 | 12 | 12 | 7 | 5 |
| 两个非零表情在专用组中 | 12 | 12 | 12 | 10 |
| 合计 | 127 | 127 | 110 | 70 |

[按当前状态独立推算](../../build/modern/timeline-classic-01a26bf5/projection-11.json)包含骨骼数、表情数与 8 个行字段。按模型文件、折叠和滚动动作推算行，再按实际键及选中状态推算三张完整命中表。布局稳定后 117 步的 351 张表全部相符。每组初始两步的侧栏列范围较窄，外侧键有差异，共 10 步，保留在[同位置对照](../../build/modern/timeline-classic-01a26bf5/classic-8-11-mixed-folded-scrolled-distinct-facial.json)中。

核心行为同时要求滚动位置、拖动模式、键链端点、模型键及骨骼、表情、显示三张表相符。前三组由此前的 2/103 提高至 55/103。原版混合组第 7 行第 12 帧为空时，MMS 同位置仍可能选中表情。**相同位置的输入尚不能直接转发。** 应先按旧组头和成员解析业务身份，核对实际组件和几何修订，无法区分时拒绝写入。

## 定向验收

- [受影响模块](../../build/modern/timeline-classic-01a26bf5/consumers.json)按源引用和现有 Release 编译依赖核查。重编了 [MMDFacade、mms_plugin_ui_catalog_probe 和 bone_motion_host_probe](../../build/modern/timeline-classic-01a26bf5/build-interfaces.log)、[宿主](../../build/modern/timeline-classic-01a26bf5/build-host.log)及相关契约测试。未发现其他依赖此函数表的插件。工作区无名为 MMV4MMS、MME-RE-Native 的独立目录，另查了 MMV、MME-RE。保留既有的共享中间目录、宏重定义和类型转换警告。
- [16 项 CTest](../../build/modern/timeline-classic-01a26bf5/accept-final.log)通过。[投影测试](../../tests/legacy_timeline_projection_checks.inc)含非法成员、重复逻辑键、短缓冲重试、非零根骨、超过 200 行时的裁剪、快照隔离和预览。非零根骨仅有契约用例。新增的 [7 项布局断言](../../tests/legacy_memory_layout_tests.cpp)仅证明静态布局。
- [普通插件五组](../../build/modern/timeline-classic-01a26bf5/ui-model02/summary.json)含 PMX、PMD 和三种权限。按[运行日志](../../build/modern/timeline-classic-01a26bf5/ui-model02.log)中每组 512 次读，6 条轨道分别为 0.185 和 0.170 微秒，连同 14 个和 8 个键分别为 0.652 和 0.491 微秒。128 次折叠组预览含窗口分发，平均每次 546.85 和 587.35 微秒。这些小模型计时不能推算大型工程帧率。
- [后台与生命周期 13 组](../../build/legacy-scene-dispatch-j8dt5lmb/summary.json)通过。首次测试复用了已因修改兼容副本而退出的插件，拆分为独立进程后复测。仅替换一个折叠成员且标题和行数不变时，[后台观察](../../tests/plugins/legacy_worker_rows_checks.inc)仍收到一次新快照。

## 未完成项

原版有值而 MMS 全部 127 步仍为空的字段为 `display_frame_rows`、`bone_list_row_names`、`keyframe_editor_toplevel_rows`、`morph_display_rows` 和 `bone_display_rows`。应先明确公开组名、成员记录和有效期，再在兼容副本中同时建立数组及计数。活动模型外的读取、旧写入、选择切换与卸载仍需验证。以上均不以布局断言或投影通过代替运行验收。
