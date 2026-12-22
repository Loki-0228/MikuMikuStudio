# 已注册骨骼键读回与旧菜单的过期写入保护

2026-12-17，Windows x64 Release。对应 ABI-05、UI-04、EDIT-02 和 HIS-02。替换面板需要区分当前未注册姿态与已经写入动作的键。旧插件还可能在菜单回调中读完数据，等另一个操作修改目标后才返回。

## 公开读取与隔离视图

- [唯一 1.0 表](../../sdk/mms/include/mms/pose.h)新增 `readBoneKeys`。使用 `pose.read` 或 `pose.edit`，调用方式与错误码见 [SDK](../../sdk/mms/pose.md)。x64 函数表 40 字节、集合头 80 字节、每键 68 字节。[入口](../../src/plugins/manager_local_pose.inc)校验线程、授权、重入、头与输出范围，失败不交付半份数据。
- [提供端](../../src/plugins/local_pose_host.inc)按骨骼和链遍历。先检查范围、相邻帧顺序与反向链接，再写调用方数组。查头遍历一次，复制遍历两次。无需扫描空槽或分配已访问集合。槽 0 可以是根，也可以是有效前驱。键池扩容可以保留池代次，槽号只在本次读取中有效。
- [Facade](../../src/legacy_adapter/native_scene.cpp)经正式服务读取。[兼容视图](../../src/plugins/legacy_scene_memory.cpp)检查头与明细的对象、代次、修订和帧，把位移、旋转、插值、标记与链接逐项写入自有副本。按可达性重建 `bone_keyframe_slot_flags`，未选中的键同样占用槽。后台不调用 UI 线程服务。没有导出宿主池地址。
- [普通插件测试](../../tests/ui_local_pose_checks.inc)使用 6 个键、8 个槽的可达范围和 11 个槽的容量，核查槽 0、原始标记、非法链接、短缓冲、扩容回滚和跨次副本。[视图测试](../../tests/legacy_scene_view_checks.inc)验证不完整结果、读数过期和独立副本。[Release 构建](../../build/modern/bone-key-guard-01a26bf5/build-key03.log)及[契约测试](../../build/modern/bone-key-guard-01a26bf5/contracts-key04.log)覆盖 C、C++ 布局、服务、Facade 与旧结构。此次使用姿态表的 Facade 和目录测试插件均已重编。工作区其他插件未发现对该表的直接引用。

## 回调结束时仍须核对编辑目标

[普通菜单的规划与历史](../../src/plugins/legacy_scene_history.cpp)原先从回调后的活动键取原值。同一槽的位移被改变后仍能写入，[修复前用例](../../build/modern/bone-key-guard-01a26bf5/stale-red.log)失败。现在按隔离块的归属和回调前的不可变副本找键。核对模型、骨骼、帧、槽号、相邻链接、位移、四元数、插值和物理禁用字节。原本没有键时拒绝该路径，后来新插入或换槽的键不能自动成为目标。选择变化与其他轨道独立。

模型在准备和提交之间移除又恢复时，原 ID 和存储仍可能相同。[第二个修复前用例](../../build/modern/bone-key-guard-01a26bf5/generation-red.log)证实旧请求仍能提交。现在首次发布复核捕获的对象代次。成功发布后撤销重做只核对实际修改的通道，保留随后独立修改的轴。[测试](../../tests/legacy_morph_history_checks.inc)和[修复后构建](../../build/modern/bone-key-guard-01a26bf5/build-generation04.log)对应的 15 项定向契约均通过。

[无清单旧 DLL](../../tests/plugins/legacy_scene_dispatch_tests.cpp)使用正常 getter 和菜单消息，没有绑定迁移测试历史。第 0 帧的姿态和键从 X = -0.25 一起改为 1.25，旋转 Y = 0.6、W = 0.8，插值首字节保持 37。非法或未处理的回调没有修改修订或历史。插件加载时和卸载后分别完成一次撤销重做。[独立日志](../../build/legacy-scene-dispatch-sd_4_van/ordinary-pose/result.log)和[25 个派发用例](../../build/legacy-scene-dispatch-sd_4_van/summary.json)均为隔离非输入桌面。

## 原版文件与运行采样

[普通 DLL 的 9 个用例](../../build/modern/bone-key-guard-01a26bf5/ui-key03/summary.json)通过。编辑用例共 20150 项，记录 38 次读取、266 行。[一次计时](../../build/modern/bone-key-guard-01a26bf5/ui-key03.log)中 4 根骨骼、7 个键连续调用 4096 次，平均 99.1 ns。小样本不能推算大型模型帧率。

[比较器](../../tests/plugins/compare_bone_edits.py)用 `--local-poses --registered-keys --stock-saved-pmm` 解码指定的四骨骼 PMM v2 样本。校验原版保存文件摘要，按通道把文件插值转为内存顺序，独立重建根与稀疏链。[原版观察记录](../../build/modern/bone-marks-01a26bf5/stock/comparison.json)与[MMS 比较结果](../../build/modern/bone-key-guard-01a26bf5/comparison-key03.json)应分两部分判读。

| 对照 | 结果 |
| --- | --- |
| 原版输入文件与 MMS 打开后的读数 | 7 键一致 |
| 原版保存文件与 MMS 保存时的读数 | 7 键一致 |
| 原版和 MMS 保存文件的相应字段 | 7 键一致 |
| 原版保存文件与 MMS 重开的读数 | 7 键一致 |
| 原版实时姿态与编辑标记 | 33 组中 28 组全部一致，396 个位置分量均一致 |

第 1 根骨骼链为 1 → 4 → 5 → 6，对应 0、9、12、16 帧。根键 X 从 0 变为 7.5，选中从 0 变为 1。单独改动日志副本中首个键的 X 后，仅输入组的键对照失败。原版实时样本没有逐键数据，文件对照也没有覆盖非零物理禁用值。

实时差异只出现在编辑标记。首次编辑的 `redo-register`、`reset-repeat` 和重开后的 `redo-register`、`settled`、`reset-repeat`，原版保留第 1 根骨骼的编辑位，MMS 清零。比较器因此整体返回失败。独立[成员选择 13 组](../../build/modern/bone-key-guard-01a26bf5/member-comparison.json)、[数值姿态 450 项](../../build/modern/bone-key-guard-01a26bf5/pose-numeric-retry.log)和[骨骼动作 5063 项](../../build/modern/bone-key-guard-01a26bf5/bone-motion-retry.log)通过。

## 保留项

`BoneKeyFrameData` 从仅布局核对调整为部分实现。八个字段、池、占用标记和当前姿态字段继续部分实现。原版实时键、旧插件单独写姿态是否联动改键以及不同版本的行为还需验证。

`applyLocalBones` 只改未注册姿态。本次验收之后，[姿态组合命令](abi-pose-batch-2026-12-17.md)已迁移普通菜单联动写回，当前 1.0 表在 x64 下为 56 字节。独立键池编辑仍需单独迁移。
