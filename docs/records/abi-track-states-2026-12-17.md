# 模型播放轨道与后台快照，2026-12-17

## 插件能读到什么

普通面板可以用模型身份读取当前播放状态，在显示游标时区别“第 0 槽”“列缺失”和“已到链尾”。这对挂起后继续运行的分析插件也有用。单独读取已注册键、当前姿态或可见性，无法还原播放器此刻指向的键。尤其是到达链尾前后，槽号可以完全相同。

通过 [`mms.selection`](../../sdk/mms/selection.md) 取得模型对象和槽。申请 `pose.read`，由 UI 线程调用 [`mms.pose` 1.0 的 readTrackStates](../../sdk/mms/pose.md)，返回调用方自己的头和行。只需显示与 IK 配置状态时传空数组即可。工作线程只能使用复制后的数据。读取不会推进播放、请求重绘、产生历史或开启事务。当前没有直接改写播放缓存的命令。业务键编辑沿用既有键命令和撤销链。

[SDK](../../sdk/mms/include/mms/pose.h) 的函数表为 88 字节，入口在第 80 字节。头为 96 字节，其中 `display` 占末尾 8 字节。每行 8 字节，骨骼在前，表情在后。标志分别表示四列是否存在。游标保留原始 32 位，活动标记保留原始 8 位。没有把游标当作索引解引用。判断骨骼或表情键归属还要核对模型、工程、帧、修订、对应池代次和可达键。显示游标本身不提供显示键的访问能力。

| 参考头中的模型字段 | 服务输出 | 本轮证据范围 |
| --- | --- | --- |
| `bone_kf_node_indices` | 骨骼行的 `cursor` | 原版 33 次静止读取，MMS 另测有效 0 和非活动旧槽 |
| `bone_kf_valid` | 骨骼行的 `active` | MMS 原始字节、单列缺失、换池和后台回调 |
| `morph_keyframe_cursor` | 表情行的 `cursor` | MMS 播放到后键、在末键停留、池换代 |
| `morph_chain_active_flags` | 表情行的 `active` | MMS 同槽越尾与物理端点切换 |
| `display_keyframe_cursor` | `display.cursor` | MMS 零行、键间、末键及越尾 |
| `config_kf_scan_pending` | `display.active` | MMS 精确命中、视觉预览、实际推进和同帧刷新 |

[布局夹具](../../tests/legacy_memory_layout_tests.cpp) 第 154–159 行分别检查这六个字段。[普通插件](../../tests/plugins/ui_pose_probe.inc) 检查只读授权、容量、输出重叠、过期对象、线程和失败保持原值。[宿主夹具](../../tests/ui_track_state_checks.inc) 单独核对全部行、原始位、池代次、精确命中末键和越尾。测试末尾通过原生操作准备显示键，独立插件只通过公开服务观察。没有把夹具的状态准备当作公开写入能力。

## 兼容层与生命周期

[读取提供端](../../src/plugins/local_pose_host.inc) 直接读取当前列，无须重新遍历键链。[Facade 客户端](../../src/legacy_adapter/native_scene.cpp) 按唯一 1.0 契约取服务。旧视图通过 [ProjectTrackStates](../../src/plugins/legacy_scene_memory.cpp) 核对模型、采样头、四列、保留字节和两组池代次，复制到自有区域。单个池换代仅淘汰对应的私有列。[隔离测试](../../tests/legacy_track_state_checks.inc) 包括与宿主来源不一致的诱饵值、缺列、缩放容量、零行显示轨道、混合写入拒绝和 24 份不可接受的样本。

[模型推进](../../src/model/model_keyframe_advance.cpp) 在原有遍历中记录变化。[时间轴](../../src/app/timeline_advance.cpp) 合并各模型结果，宿主重新初始化时也会[标记快照失效](../../src/app/playback_state.cpp)。纯视觉预览恢复活动状态时，重复求值不会反复通知。

[物理缓存](../../src/app/playback_physics_samples.hpp) 恢复时可能完全跳过游标推进。修复前，复用同一槽号，从物理上端点切到插值状态时，[回调测试](../../build/legacy-scene-dispatch-09ir8iry/effect-rows/result.log) 发现后台没有取得新的活动字节。修复后只在后台跟踪开启时比较即将恢复的数据，变化后标记失效，仍由已有安全边界发布。[同帧复测](../../tests/plugins/legacy_worker_rows_checks.inc) 覆盖插值、保留上一画面和恢复模拟。两种行布局各有 6 次变化和 3 次不变，分别发布 6 次和 0 次。显示轨道单独越尾再发布 1 次。进入中的回调始终读到旧副本，下次访问缓存根已能读到新值。插件对副本的改写未进入宿主。两组各 1024 条空闲消息都没有捕获新快照。

## 构建与复核

- [直接依赖记录](../../build/modern/track-state-01a26bf5/pose-tlogs.txt) 的 20 个 Release 目标和[源码引用](../../build/modern/track-state-01a26bf5/pose-users.txt)核对通过。增量构建覆盖[宿主与普通插件](../../build/modern/track-state-01a26bf5/build-display-abi.log)、[受影响的读取方与契约测试](../../build/modern/track-state-01a26bf5/build-display-users.log)和[最终采样与转发夹具](../../build/modern/track-state-01a26bf5/build-display-sample.log)。此次未发现工作区其他插件包含该头或消费此表。保留构建中已有的共享中间目录及旧测试告警。
- [16 项定向测试](../../build/modern/track-state-01a26bf5/ctest-display.log)、[一项网格测试含 2796 次检查](../../build/modern/track-state-01a26bf5/ctest-display-mesh.log)和[负帧检查 287 次](../../build/modern/track-state-01a26bf5/negative-display.log)通过。另有[普通插件 11 组](../../build/modern/track-state-01a26bf5/ui-display/summary.json)及[旧插件回调 62 组](../../build/legacy-scene-dispatch-0s4eo1q2/summary.json)通过。回调实测见[展开布局](../../build/legacy-scene-dispatch-0s4eo1q2/effect-rows/result.log)和[折叠布局](../../build/legacy-scene-dispatch-0s4eo1q2/effect-members/result.log)。
- [普通 DLL 采样](../../build/modern/track-state-01a26bf5/ui-display.log)每次读 10 行，复用缓冲区，各做 4096 次。编辑授权组平均 251.2 纳秒，只读组平均 109.4 纳秒。测试与其他验证并行，数据只反映这两次运行，不能推断授权开销或整体帧率。
- [原版 9.32 存档](../../build/modern/bone-marks-01a26bf5/stock/comparison.json)只记录了骨骼游标。按相同 PMM、模型和纹理复核，[编辑、保存、重开](../../build/modern/track-state-01a26bf5/comparison-display.json)合计 33 个点的四个游标都为零。原版[新观察插件](../../build/modern/stock-tracks-01a26bf5/observer.cpp)仅使用常规入口读取六项。[本次独立非输入桌面试跑](../../build/modern/stock-tracks-01a26bf5/private01/result.json)在首条采样前以 `0xC000041D` 退出，输入校验值未变。没有取得新原版样本。
- [旧布局回放](../../build/modern/track-state-01a26bf5/classic-8-19.json)覆盖五种布局，127 个点的 21 个比较字段都与上一版 MMS 相同。与原版的首条表情键链接及权重 127 点相同，全部 21 个字段完全相同的有 70 点。首条表情键的选中状态有 24 处差异，其中 4 处拖动时帧号也不同。该组数据没有测量本页六个播放字段。

[核验脚本](../../build/modern/track-state-01a26bf5/verify.py)从仓库根执行，读取本机测试产物、文件摘要、原始读数、审计输出及链接。[反向检查](../../build/modern/track-state-01a26bf5/verify.log)只改动内存中的测试日志副本。把首次骨骼游标改为 7 时，比较器定位到该次 `kf` 差异，匹配数降为 32。缺列、行不完整、数值越界及顺序不符共 7 个样本均被拒绝。

原版播放、其余五个字段的静止读数、写入边界、旧指针生命周期仍待实测，六项均保留部分实现。下一步分开检查显示键池与 `keyframe_slot_cursor`。登记时的空槽搜索和播放推进有不同用途。
