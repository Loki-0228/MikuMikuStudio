# 表情键的登记值、槽位和旧插件视图

2026-12-17，Windows x64 Release。一个独立参数面板要同时显示表情的本地权重和已登记键，还要找出当前键在原始链中的前后位置。[动作求值接口](../../sdk/mms/include/mms/evaluation.h)以轨道和有符号帧组织键，导出时省略 PMD 基底并将选择转成标志。[局部权重](../../sdk/mms/pose.md)只描述当前值。这两个来源都没有稀疏槽号和原始选择字节。

## 读取和发布

- [mms.pose 1.0](../../sdk/mms/include/mms/pose.h) 在表尾增加 `readMorphKeys`。函数表 72 字节，新函数偏移 64，采样头 80 字节，行 28 字节。C 与 C++ 均有断言。旧长度或非零次版本失败。模型通过对象身份和代次确定，同名模型分别采样。复用已有姿态读取权限、主线程与重入检查。
- [宿主](../../src/plugins/local_pose_host.inc)对每个根沿链校验，再将所有可达行按表情和链顺序复制。每条边只访问对应后继，逐项确认前驱和帧序，不扫描空槽或按池容量分配临时位图。权重保留原始有限值，选择保留原始字节。失败不留下部分输出，[管理器](../../src/plugins/manager_local_pose.inc)只在成功后发布头。枚举后直接复用足量缓冲可以省去单独的数量请求。
- [普通回调](../../src/plugins/legacy_scene_session.cpp)与[外部快照](../../src/plugins/legacy_memory_bridge.cpp)都通过 [Facade](../../src/legacy_adapter/native_scene.cpp) 转发。两者均已移除对宿主表情键池容量的查询。[隔离视图](../../src/plugins/legacy_scene_memory.cpp)用同一套逻辑转换骨骼和表情键，核对两次读取的对象、模型槽、工程、场景修订、帧、池代次、容量和数量，再按槽号复原可达行。有本地权重时，核对两种读数的池代次。时间轴预览在隔离副本中单独处理。
- [测试夹具](../../tests/legacy_scene_memory_tests.cpp)让宿主模型不持有表情键数组，全部行由服务返回，检查未达槽、负零和后台私有副本在服务退出后的行为。[30 项拒绝检查](../../tests/legacy_registered_morph_checks.inc)包括成功但漏填行、错误代次、空洞越界、共享尾部、非有限值和回到同一非零根槽。最后一种在总数和最大槽位都正确时仍可能发生，现已禁止任一非零后继指向根槽。
- [提供端用例](../../tests/legacy_morph_history_checks.inc)从容量 4 扩至至少 17，将末键从槽 3 移到槽 16。扩容保留池代次，先前副本仍指向槽 3。槽 3 中的无效浮点数不影响后续读取，可达槽中同样的值被拒绝。另测空模型、前驱错误、帧序错误和越界。该用例使用合成测试模型。

## 旧版文件与运行对照

[独立 DLL](../../tests/plugins/ui_pose_probe.inc)通过公开服务取数。[宿主夹具](../../tests/ui_registered_morph_checks.inc)提供交叉检查。[十个隔离进程](../../build/modern/morph-keys-01a26bf5/ui-keys01/summary.json)包括 PMX、PMD、PMX 2.1、原版 PMM、重复模型、参考组和四种授权配置。覆盖短表、缺权限、短缓冲、缓冲重叠、跨线程调用、同模型双实例、模型代次和工程重开。

[文件比较器](../../tests/plugins/compare_bone_edits.py)加上 `--morph-keys` 后，按 PMM v2 的实际存储顺序解析根记录和带槽号的追加记录，再按链比较。原版 [输入](../../build/modern/bone-marks-01a26bf5/stock/hidden02/sample.pmm)及[另存工程](../../build/modern/bone-marks-01a26bf5/stock/hidden03/sample.pmm)中都含 6 个表情、9 行键。首条链如下。

| 槽 | 帧 | 前驱 | 后继 | 权重 |
| --- | --- | --- | --- | --- |
| 0 | 0 | 0 | 6 | 0 |
| 6 | 7 | 0 | 7 | 0.125 |
| 7 | 12 | 6 | 8 | 0.625 |
| 8 | 17 | 7 | 0 | 0.75 |

[日志](../../build/modern/morph-keys-01a26bf5/ui-keys01/mms-ui-catalog-host-edits/host.log)中 38 组共 342 行均与文件记录相符，覆盖进入、编辑、撤销、重做、另存与重开。逐次读取与原版的文件内容对照，原版没有相同数量的实时表情观察。分别改动测试日志副本的一项索引、槽号、帧、前驱、后继、权重或选择字节都触发失败。权重反例只改一位。复用缓冲连续读取 4096 次，每次 9 行，本次平均 88.9 纳秒。此数包含已缓存的普通插件调用链，只用于该模型。[骨骼实时观察和四处文件对照](../../build/modern/morph-keys-01a26bf5/comparison-keys01.json)仍为 33/33 且四处文件差异为空，[成员选择](../../build/modern/morph-keys-01a26bf5/member-comparison.json)为 13/13。

## 相同位置点击的边界

[本次对照脚本](../../build/modern/morph-keys-01a26bf5/compare_archived.py)按[上一轮来源核对方法](abi-morph21-2026-12-17.md)从原包校验 9.32 程序摘要，对比历史的只读观察和本轮五次 MMS Release 加载 MMDLua。没有重跑原版窗口。原始 PMM、PMX、纹理、观察 DLL、MMDLua 和参考头按摘要匹配。

[127 对记录](../../build/modern/morph-keys-01a26bf5/classic-8-13.json)与迁移前 MMS 的 21 个字段全部一致。与原版相比，表情槽 7 前驱、后继及权重 127 次一致，选中位 103 次一致，帧号 123 次一致，全部 21 项同时一致的为 70 次。4 次帧差异包含在 24 次选择差异中。

| 操作 | 原版位置与 MMS 当前布局 | 选中差异 |
| --- | --- | --- |
| mixed 第 7 行 | 原版组头 4，MMS 为表情 0 | 6 |
| scrolled 第 4 行 | 滚动 3 行后仍是上述位置 | 6 |
| folded 第 6 行 | 原版为骨骼 1 的重复行，MMS 为折叠组 4 | 6 |
| mixed 两组折叠 | 旧组 4 仅含骨骼 1，新组还包含表情 0 | 6 |

[输入脚本](../../build/modern/timeline-classic-01a26bf5/classic_steps.py)在相同位置按下和移动。[旧视图](../../src/plugins/legacy_model_timeline.inc)把表情归入面板专用组，[当前布局](../../src/window/model_timeline_layout.hpp)按 PMX 原始引用分组。行身份不一致时，不可通过改写键的选中字节伪造相符。后续先核对 `readModelTracks` 的引用序号、模型和行修订，结合几何快照与 `readTimelineRange` 确认实际成员。成员不一致的折叠组不能直接发起整组移动。

## 定向验收与剩余问题

- [增量构建](../../build/modern/morph-keys-01a26bf5/build-keys03.log)核对 19 个点名目标及其依赖的核心库，覆盖 C 布局、管理器、宿主、Facade、独立 DLL 和相关夹具。[补编后台用例](../../build/modern/morph-keys-01a26bf5/build-dispatch.log)和[提供端用例](../../build/modern/morph-keys-01a26bf5/build-source.log)后各自重跑。按当前源码和编译依赖核查，内置路径追踪、MMV、DXFX12、PhysX、PPF-Bone 与 Bullet3 未引用 pose.h。工作区无独立的 MME-RE-Native 检出。保留共享中间目录、宏重定义和测试文件的类型、异常及编译选项警告。沙箱内并行工作节点反复启动，终止本次异常节点后单节点出现 MSPDB140 链接错误。最终构建使用正常的 Windows 环境。
- [13 项 CTest](../../build/modern/morph-keys-01a26bf5/ctest-source.log)通过。[移动](../../build/modern/morph-keys-01a26bf5/morph-key-move.log)检查 888 项，[删除与范围编辑](../../build/modern/morph-keys-01a26bf5/morph-key-delete.log)检查 1096 项。这些是既有原生命令的回归测试。
- [25 组旧插件分发](../../build/legacy-scene-dispatch-d9mcp2r7/summary.json)全部通过。[展开](../../build/legacy-scene-dispatch-d9mcp2r7/effect-rows/result.log)和[折叠](../../build/legacy-scene-dispatch-d9mcp2r7/effect-members/result.log)的真实后台回调均读到前驱 2、槽 3、第 12 帧、权重 0.625、选择字节 0x81。各 1024 条空闲消息均无额外快照。该测试只证明发布次数和读数，未进行帧率对照。
- [独立复核脚本](../../build/modern/morph-keys-01a26bf5/verify.py)与[结果](../../build/modern/morph-keys-01a26bf5/verify.log)依赖本机保留的输入和构建产物。在 MMS-ABI 根目录运行 `python -B build/modern/morph-keys-01a26bf5/verify.py`。

当前读数覆盖旧键池和五个字段。尚未验证旧插件按槽写回、跨回调持有和扩容后的指针生命周期。已有动作范围替换可以修改权重，但无法用它表达精确保留旧链接、选择字节以及与未登记姿态一次提交。下一步核对受控差量写回的历史、撤销重做、权限与失效。游标、负帧投影、表情定义子数组和旧坐标写入分别保留。
