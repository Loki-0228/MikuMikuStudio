# 骨骼编辑标记、登记重做和零位置重置

2026-12-17，Windows x64 Release。对照同一 PMM 工程，原版 MMD 9.32 的 33 组观测全部匹配。[上次构建](abi-bone-key-batch-2026-12-17.md)有五组不符。比较器和原版记录保持不变。

## 编辑器行为

- 在原版记录中，普通登记清除标记，撤销恢复。重做恢复关键帧后仍能看到先前的标记。MMS 对当前帧最后一笔普通登记的重做，若非刚体骨骼确实修改了键且姿态只涉及编辑标记，保留当前字节。不会硬设为 1。登记只清标记、物理接管、修复姿态、换帧及后续历史依赖这笔登记时仍精确重播。[原生登记用例](../../tests/native_bone_registration_checks.inc)分别检查这几条路径。
- 普通编辑器对已归零的非刚体骨骼明确执行位置重置时，若标记为零则记为已编辑，可撤销。标记已为 1 时重复执行保留重做。数值框同值输入和物理接管各自使用原有语义。
- 对齐的观测点为首次的 `redo-register`、`reset-repeat`，以及重开后的 `redo-register`、`settled`、`reset-repeat`。原版的历史内部结构、其他帧、刚体和多骨骼重做并未由这些记录证明。上面的历史保护策略由 MMS 自身的回放测试覆盖。

## 独立插件与旧菜单

[契约](../../sdk/mms/pose.md)和[头文件](../../sdk/mms/include/mms/pose.h)在唯一的 1.0 中增加 `MmsBoneEditFlagV1` 和批次物理模式，更新 C/C++ 布局检查。获取表的六个操作保持不变，使用旧批次布局的插件需要重编。普通插件按模型身份读取完整局部姿态与键池代次，以 `ui.command` 和 `pose.flags.edit` 从自己的命令回调提交。任意采样值过期都会拒绝本次标记修改。标记和姿态各自按索引递增，宿主线性合并。标记可在两键之间独立写入，目标为 0 或 1，撤销可恢复原始非布尔字节。

- [免清单菜单](../../build/legacy-scene-dispatch-aky7rg0g/ordinary-pose/result.log)在兼容层自有的 `bone_current_data` 和 `bone_edited` 数组操作。适配层经冻结的分配记录、采样行、项目与模型代次和当次命令来源送交 `applyPoseBatch`。已测单改标记、与位置和表情组合、非法字节整批拒绝及卸载后撤销重做。无宿主指针传给旧插件。
- [契约日志](../../build/modern/bone-edit-flags-01a26bf5/contracts-flags03.log)覆盖 15 项。准备与发布时验证原模式和备份，回放检查标记所保护的姿态。验证后来修改另一分量后拒绝清除、原标记 0x41 的恢复，以及表情、骨骼键和表情键与编辑标记重叠时整批拒绝。覆盖没有骨骼的模型、已注册池尾部和相邻的借用数组。
- [普通 DLL](../../build/modern/bone-edit-flags-01a26bf5/ui-flags03/summary.json)共 9 组，含 PMX、PMD、PMM、双实例、权限和卸载。[旧插件分发](../../build/legacy-scene-dispatch-aky7rg0g/summary.json)25 组。各自在隔离桌面运行。[模型成员对照](../../build/modern/bone-edit-flags-01a26bf5/member-comparison.json)13/13。
- [本次 PMM 进程](../../build/modern/bone-edit-flags-01a26bf5/ui-flags03/mms-ui-catalog-host-edits/host.log)的编辑标记读取 24.7 ns/次，局部姿态读取不带 ID 为 64.0 ns/次，带 ID 为 78.4 ns/次，每种 4096 次。[后台回调](../../build/legacy-scene-dispatch-aky7rg0g/effect-rows/result.log)1024 次空闲消息未触发额外捕获。数值只描述本轮样本，不推断整机帧率或性能增益。

## 对照与复核

- 使用[三次原版记录](../../build/modern/bone-marks-01a26bf5/stock/comparison.json)、[原版保存的 PMM](../../build/modern/bone-marks-01a26bf5/stock/hidden03/sample.pmm)和本次重新执行的 MMS 操作，本轮没有重新启动原版。使用[比较器](../../tests/plugins/compare_bone_edits.py)启用 `--local-poses --registered-keys --local-morphs`。[严格结果](../../build/modern/bone-edit-flags-01a26bf5/comparison-flags03.json)逐项比较帧、焦点、选择、编辑位及 396 个位置分量。输入、保存、文件和重开四组比较均无差异。七个已登记键和六个表情权重的文件结果不等于原版实时键池采样。
- 另核对 MMS 侧含五个数值操作在内的 38 次读回、266 条键行，以及组合写入另存的 PMM。只在比较器的输入副本改一个重做标记后变成 32/33，唯一差异是 `steps/redo-register/bone_edited`。单改一个键或一个表情权重也只定位到预期组。检查脚本与摘要见[复核脚本](../../build/modern/bone-edit-flags-01a26bf5/verify.py)和[复核记录](../../build/modern/bone-edit-flags-01a26bf5/verify.log)。
- [初次增量编译](../../build/modern/bone-edit-flags-01a26bf5/build-flags02.log)后，[骨骼动作](../../build/modern/bone-edit-flags-01a26bf5/motion-flags02.log)5095 项、[姿态数值](../../build/modern/bone-edit-flags-01a26bf5/numeric-flags02.log)450 项、[姿态轴与接管](../../build/modern/bone-edit-flags-01a26bf5/pose-axis-retry.log)8351 项、[姿态命令](../../build/modern/bone-edit-flags-01a26bf5/pose-command-retry.log)7928 项通过。增加跨存储校验后[重新增量编译](../../build/modern/bone-edit-flags-01a26bf5/build-flags03.log)并复跑上述普通 DLL、旧插件分发和契约。滑块回归见[滚轮记录](abi-slider-pairs-2026-12-16.md)。

`bone_current_data` 从仅布局核对调整为部分实现。另给 `bone_edited`、局部位置和键位置追加证据。共 2114 项，已验证 39、部分实现 611、仅布局核对 78、待核查 1386。独立标记授权属于 MMS 扩展。原版插件直接写位、跨线程通知、负帧、交互预览及表情定义和注册表情键仍需继续核对。

## 下一项的静态核查

[场景通道](../../sdk/mms/include/mms/scene.h)已有分组、顶点、骨骼、UV 和材质元素。[绑定定义提供端](../../src/plugins/scene_definitions.cpp)遇到这些种类以外的值会返回 `MMS_E_UNSUPPORTED`。[求值场景捕获的前置检查](../../src/plugins/scene_host.cpp)已允许合法的 PMX 2.1 类型 9 和 10，[现有表情投影](../../src/plugins/legacy_scene_memory.cpp)还要为翻转分组及冲量载荷单独取数。先用这两类表情验证正式的定义读取，分别检查有无载荷、引用、对象代次和快照释放。另查[求值动作键](../../sdk/mms/include/mms/evaluation.h)中帧、标志和权重之外的旧槽号及前后链接。这些是代码核查发现的缺口，未计为运行验收。
