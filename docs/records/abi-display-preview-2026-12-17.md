# 显示配置在参数面板中的预览

2026 年 12 月 17 日。普通插件现可用 [mms.pose 1.0](../../sdk/mms/pose.md) 在提交前连续读取当前帧的可见性、IK 字节、外亲目标和生效区间。此能力为 MMS 扩展。旧版声明的运行覆盖仍以原版实测和已核实的兼容行为为准。

## 操作与边界

[已登记显示键](abi-display-edit-2026-12-17.md)能按槽读写，但原有查询无法直接给出受未登记草稿影响的候选值。编辑未来的外亲可以只改变当前区间的终点。同一项操作可能改变登记值而不改变播放头处的值。

- 读取 `readDisplayKeys` 获取身份、工程、帧、修订、池代次、原始行和列宽。用 `readLocalBones` 获取父骨 ID。普通面板用同一份原始样本和完整候选列调用 `previewDisplayKeys`。空修改读取实时基线。返回两个独立的标志，分别表示登记值与播放头状态是否改变。
- [服务表](../../sdk/mms/include/mms/pose.h)为单一 1.0。表长度 112 字节，尾项偏移 104。[C 布局](../../tests/ui_catalog_c_layout.c)与 C++ 断言同步更新。[服务入口](../../src/plugins/manager_local_pose.inc)检查线程、读权限、工程代次、输入上限、输出容量和别名。旧表长和缺失的函数均遭拒绝。没有为 Facade 新增绕过授权的写入口。
- [提供端](../../src/plugins/native_display_payload.inc)复用提交时的差异校验和[播放求值](../../src/plugins/native_display_keys.cpp)。求值只在同步调用内借用宿主或候选的列，不把地址交给插件。只为修改槽构造前后值，读回只复制生效列。历史发布仍单独冻结依赖。负帧保留全部实时列，返回无活动槽。
- 参数面板丢弃本地输入即可取消。预览不持有历史锁、修改工程、触发命令或操作视口。最终提交仍须在插件自己的直接命令中执行 `applyDisplayKeys`，复查来源、身份、原值和可写存储。只读候选不授予写权限。

## 验收

| 场景 | 实测 |
| --- | --- |
| [原生显示键](../../tests/native_display_payload_checks.inc) | [243 项通过](../../build/modern/display-preview-01a26bf5/payload-final-retry.log)。稀疏槽、非规范旧字节、外亲窗口延长、局部与完整草稿遮蔽、负帧、失败时保持输出、撤销后保留重做和最终提交逐列一致 |
| 共用求值 | [显示操作 4322 项](../../build/modern/display-preview-01a26bf5/motion-final-retry.log)、[移动 2021 项](../../build/modern/display-preview-01a26bf5/move-final-retry.log)、[删除内存预算 139574 项](../../build/modern/display-preview-01a26bf5/budget-final-retry.log)通过 |
| [普通 DLL](../../tests/plugins/ui_pose_probe.inc)与[窗口用例](../../tests/ui_display_command_checks.inc) | [11 个隔离进程](../../build/modern/display-preview-01a26bf5/ui-final/summary.json)通过。连续采样后丢弃输入，确认场景、历史、标脏状态与原值一致。两列和三列最终提交各一步撤销。只读调用可预览且写入被拒绝。无权限、工作线程、过期和重叠缓冲区均拒绝 |
| 定向回归 | [15 项 CTest](../../build/modern/display-preview-01a26bf5/ctest-final.log)，含场景桥 619 项、实际管理器 427 项检查。[62 个旧接口场景](../../build/legacy-scene-dispatch-a29uxk8w/summary.json)通过，含跨模型绑定和卸载后历史 |
| 原版读取对照 | 原版 MMD 9.32 只读存档与本轮 MMS [33 个采样点](../../build/modern/display-preview-01a26bf5/comparison-final.json)一致。[键链对照](../../build/modern/display-preview-01a26bf5/chain-current.json)中第 3 至 32 步的有效值一致，含 12 个拖动采样。33 份原始记录中 15 份完全一致，初始化和无效选区的原始差异仍保留 |

[最终插件日志](../../build/modern/display-preview-01a26bf5/ui-final.log)中三组各 512 次预览，逐次交替根键可见性，包含插件调用开销与结果检查。两列用例、加 IK 的三列用例和只读用例分别平均 477.0、674.2、558.4 纳秒。数据来自两键小样本，每次循环只修改一个可见性值，不代表多模型成本或视口帧率。

[Release 依赖扫描](../../build/modern/display-preview-01a26bf5/pose-tlog-scan.json)命中 21 个直接目标，[相关目标](../../build/modern/display-preview-01a26bf5/build-dependents.log)和[宿主及测试](../../build/modern/display-preview-01a26bf5/build-final.log)已增量编译。[外部插件与内置路径追踪源码检查](../../build/modern/display-preview-01a26bf5/external-users.log)未发现引用该表的代码。额外的地面网格测试原先依赖本机的历史设置，在只记录显式提交时[失败](../../build/modern/display-preview-01a26bf5/grid-check-retry.log)。[测试](../../tests/native_grid_display_checks.inc)改为显式覆盖两种模式，[575 项通过](../../build/modern/display-preview-01a26bf5/grid-final-retry.log)，宿主偏好未改。

## 剩余验证

[交互草稿要求](../PLUGIN_UI_PRESENTATION.md)还包括真实捕获期间的视口随动、冲突编辑限制、失焦或卸载时恢复以及松手合并。此轮验证参数读取、插件本地取消与显式提交。没有在原版运行写入测试，也没有把合成 IK 列算作原版非空列证据。保留原版非空 IK、外亲、选区、负帧和跨池重排的待核项。
