# 物理姿态显示、接管和兼容快照

## 数值面板的同值输入

原生[位置和欧拉角回显](../../src/window/ui_view_refresh.cpp)在播放物理模式 3、有关联刚体、骨骼未编辑时取备份。四元数输入继续取原始局部旋转。即使局部 X 已为 0，用户也可能希望把显示的物理结果切回局部姿态。[原生轴编辑](../../src/plugins/native_pose_axis.cpp)有这种语义。单看局部数值是否变化，会漏掉这次接管。

- [公开契约](../../sdk/mms/pose.md)将模式、未转换的备份位移与四元数、读数来源及显式接管并入唯一的 `mms.pose` 1.0。x64 函数表、采样头、骨骼行、编辑行依次为 32、72、64、120 字节。`physicsDisabled` 不单独决定读数来源。模式来自当前播放设置，勿与模型加载模式或物理后端混用。
- [调用入口](../../src/plugins/manager_local_pose.inc)可在没有模型时读模式。授权和线程规则不变。[提供端](../../src/plugins/local_pose_host.inc)校验整批身份、帧、模式、备份及原始值。`MMS_POSE_TAKEOVER` 须带位移轴或旋转，失去接管条件会拒绝整批。只接管的记录仅改编辑标记，撤销不重写数值。普通同值输入保留重做。混合批次共用一步历史，不写关键帧。
- [兼容视图](../../src/plugins/legacy_scene_memory.cpp)通过只读 ABI 获取备份和模式，核对模型之间的模式、读数标志及来源代次。9.32 视图的 `physics_mode` 取播放设置，9.26 不借用相邻字节。`origin` 和 `rotation_world` 的隔离行取备份的前三个和后四个分量。[布局断言](../../tests/legacy_memory_layout_tests.cpp)只证明位置和宽度。[物理解算](../../src/physics/physics_frame.cpp)含局部枢轴变换。原版运行时的世界坐标语义仍待验证。
- [后台发布](../../src/plugins/legacy_effect_worker_scene.hpp)在已有状态检查未发现变化时追加一次只读头查询。模式单独改变也重发一次快照。查询失败不继续分发过期数据。工作线程只读已发布的副本。

## 定向验证

| 项目 | 结果 |
| --- | --- |
| [Release 增量构建](../../build/modern/pose-takeover-01a26bf5/build-physics03.log)与[契约](../../build/modern/pose-takeover-01a26bf5/contracts-physics03.log) | 宿主、Facade、实际引用本表的探针与测试宿主已构建，15/15 通过。当前工作区其他插件未引用本表。保留既有 MSBuild 共享中间目录警告 |
| [普通 DLL](../../build/modern/pose-takeover-01a26bf5/ui-physics03/summary.json)及[检查日志](../../build/modern/pose-takeover-01a26bf5/ui-physics03.log) | 9 个用例通过。[接管用例](../../tests/ui_local_pose_checks.inc)在 edits 场景内，用受控刚体标志及非恒等备份检验接管、同值、混合失败、撤销与重做。该场景共 19946 次检查。原生[数值和动作](../../build/modern/pose-takeover-01a26bf5/native-physics03.log)分别通过 450、5063 项 |
| [后台回归前](../../build/modern/pose-takeover-01a26bf5/dispatch-worker-red.log)与[回归后](../../build/legacy-scene-dispatch-5p053m2_/summary.json) | 原先仅改变播放模式时未更新快照。修复后隔离派发 20/20 通过，两个后台用例分别转发 1024 条空消息，均未新增快照。未验证模式与修订均不变时独立变动的物理备份 |
| [原版成员操作](../../build/modern/pose-takeover-01a26bf5/member-comparison.json)与[姿态对照](../../build/modern/pose-takeover-01a26bf5/comparison-physics03.json) | 成员 13/13 一致。原版只读记录 28/33 一致，仍未通过。帧、焦点、勾选和 396 个位移分量相符。登记重做两次、重开重做后静置一次、重复归零两次，第二根骨骼的编辑标记在原版为 1，在 MMS 为 0 |

一次 Release 采样中，普通 DLL 每组 4096 次，模式头约 17.5 ns/次，四骨骼不带和带 ID 约 72.7 与 94.5 ns/次。经 Facade 的头查询在[行](../../build/legacy-scene-dispatch-5p053m2_/effect-rows/result.log)和[成员](../../build/legacy-scene-dispatch-5p053m2_/effect-members/result.log)用例约为 2.40 与 2.63 µs/次。两条完整派发路径分别约为 1.64 和 1.41 ms/条，包含其他插件及消息处理。仅记录此配置的耗时。

## 原版文件与运行记录的边界

[比较脚本](../../tests/plugins/compare_bone_edits.py)核对来源哈希，独立解析该单模型 PMM v2 夹具。原版输入与 MMS 打开、原版保存与 MMS 保存时的读数、两边保存文件的目标字段、原版保存与 MMS 重开四组均无差异。比较字段包括模式、四根骨骼的局部位移、四元数、物理禁用、编辑和选择字节。样本为模式 2、恒等四元数、物理禁用均为零。传入原始输入冒充保存文件会被拒绝。没有据此推断原版物理运行中或非恒等旋转下的行为。

```powershell
$stock = 'build/modern/bone-marks-01a26bf5/stock'
$out = 'build/modern/pose-takeover-01a26bf5'
python -B tests/plugins/compare_bone_edits.py --local-poses --stock "$stock/comparison.json" --stock-saved-pmm "$stock/hidden03/sample.pmm" --mms "$out/ui-physics03/summary.json" --output "$out/comparison-physics03.json"
```

由于五处标记差异，该严格比较返回 1。三个新记录字段均列为部分实现。接管为 MMS 扩展。尚未验证交互预览、中断、卸载和独立通知。

## 旧插件写回

[旧菜单路径](../../src/plugins/legacy_scene_history.cpp)要求当前帧已有键，会同步改写该键的位移或旋转，未找到键时拒绝。它不创建新键。[普通插件测试](../../tests/plugins/run_ordinary_light_history.py)约束了这条路径。显式迁移绑定另有保留非单位四元数与编辑标记的要求。现有原版样本仅作读取，无法判定旧插件独立写姿态是否应连带改键。本次没有放宽旧插件写权限。仍须验证命令来源、现有键身份、授权结束时的重验与可逆写回。

后续 [已注册骨骼键读回与提交校验](abi-registered-bone-keys-2026-12-17.md) 增加了 `readBoneKeys` 和已有键的原值保护，随后[组合命令](abi-pose-batch-2026-12-17.md)把 1.0 表在 x64 下扩展至 56 字节。
