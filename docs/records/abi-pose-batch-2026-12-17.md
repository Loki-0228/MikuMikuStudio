# 姿态、已有骨骼键与表情权重的组合命令

2026-12-17，Windows x64 Release。对应 ABI-05、UI-04、EDIT-02、HIS-02。替换面板需要同步改变当前姿态与指定的已有键，同时改变另一模型的当前表情。旧菜单一次回调也能同时改变这三处数据。

## 选择接口的依据

[局部姿态命令](../../sdk/mms/pose.md)处理单模型未注册编辑，要求单位四元数并设置编辑位。[动作批次](../../sdk/mms/include/mms/edit.h)提交的是一段注册动作。连续调用两者无法给未注册表情和原始姿态提供共同的成功或失败结果，也无法保留精确的原始分量。

[唯一的 mms.pose 1.0](../../sdk/mms/include/mms/pose.h)现在有五个入口。函数表在 x64 下为 56 字节。新增 `readLocalMorphs` 和 `applyPoseBatch`。从 [readBoneKeys](abi-registered-bone-keys-2026-12-17.md) 获取可达键，再用 `readLocalBones` 取当前局部数据。表情权重独立采样。各头的模型身份、工程、修订、帧和各自的池代次决定能否组合。键的选择和编辑标志不随写入改变。

- [管理器](../../src/plugins/manager_local_pose.inc)限定 UI 线程、自有直接命令、捕获和重入状态。普通插件必须同时有 `pose.batch.edit` 与 `ui.command`，不得填宿主来源。宿主桥没有通用写权限，必须提交当前来源。入口在执行命令前取得模型数组和两种行的完整副本。声明多个模型时按槽号和各自的索引排序，拒绝重复目标。
- [兼容投影](../../src/plugins/legacy_pose_projection.hpp)只解释自有隔离视图的改动。按[采样时记录的分配索引和模型对象](../../src/plugins/legacy_scene_memory.cpp)提取目标，每条变化行只转换一次。未授权的数据块、指针、派生字段和预览键不进入组合写入。表情表里的当前值由 ABI 提供，名称和定义按字段投影。来源校验复用已有的分配索引来核对指针归属，避免对每个指针遍历全体分配。
- [场景会话](../../src/plugins/legacy_scene_session.cpp)仅在普通显式命令被处理且回调已返回时允许写入。[Facade](../../src/legacy_adapter/native_scene.cpp)通过隐藏命令领取一次请求，复核来源并调用正式服务。缺来源时拒绝。附件和姿态共用授权过程，各自的数据请求独立。已发布的结果只刷新一次。
- [宿主提供端](../../src/plugins/pose_batch_host.inc)校验现场与原值，复用[骨骼](../../src/plugins/legacy_scene_history.cpp)和[表情](../../src/plugins/legacy_morph_history.inc)的共同历史。首次发布前重新检查授权、对象代次、键槽、链接、载荷和权重。任一失败均不提交。成功后释放来源。相同输入保留重做分支。直接改键池的操作仍有单独的历史路径。

## 验收

| 检查 | 证据与结果 |
| --- | --- |
| 受影响的插件和契约 | [Facade 和 C 布局](../../build/modern/pose-batch-01a26bf5/build-typed02.log)、[目录探针 DLL 和下游](../../build/modern/pose-batch-01a26bf5/build-final03.log)、[窗口测试宿主](../../build/modern/pose-batch-01a26bf5/build-reopen07.log)、[宿主程序和回归目标](../../build/modern/pose-batch-01a26bf5/build-release08.log)增量编译。工作区按头文件、服务名和表类型检索，其他插件未发现直接使用该表。 |
| 定向契约 | [15 项通过](../../build/modern/pose-batch-01a26bf5/contracts-batch08.log)。[来源试验](../../tests/legacy_morph_history_checks.inc)在准备后更换或撤销令牌，提交返回过期。也覆盖同槽载荷变化、同 ID 的模型重新出现、表情表重叠及模拟读数失效。 |
| 普通 DLL | [9 个进程](../../build/modern/pose-batch-01a26bf5/ui-batch08/summary.json)覆盖 PMX、PMD、已有工程、双模型、参考模型与四种权限。独立插件调用[组合命令](../../tests/ui_local_pose_checks.inc)，错误行不改变场景修订、原值或重做分支。 |
| 双模型 | [相同网格的两个实例](../../tests/ui_member_selection_checks.inc)分别修改非活动实例的骨骼 Y 和活动实例的表情。第二模型身份错误、槽位顺序颠倒、表情原值过期时全部拒绝。正确命令一步撤销和重做，编辑目标不切换。早期测试误用了刻意改坏的输入作为预期值，[诊断日志](../../build/modern/pose-batch-01a26bf5/ui-pair04/mms-ui-catalog-host-members/host.log)显示宿主保留了 0，现改为对照独立读取的原始数组。 |
| 无清单旧插件 | [25 个隔离派发用例](../../build/legacy-scene-dispatch-3uvb64n0/summary.json)通过。[普通菜单](../../build/legacy-scene-dispatch-3uvb64n0/ordinary-pose/result.log)由真实 DLL 经窗口命令触发，在未绑定迁移测试历史时提交两笔可区分的记录。第二笔一次联动姿态、键与表情，表情注册键保留。混入非法权重、派生位置或未处理回调时重做不变。卸载前后分别撤销和重做。 |

## 文件与实时观察分开判读

[同一原版样本](../../build/modern/bone-marks-01a26bf5/stock/comparison.json)的[四组文件对照](../../build/modern/pose-batch-01a26bf5/comparison-batch08.json)包含输入与打开、原版保存与 MMS 保存时读数、两个保存文件、MMS 重开。每组七个骨骼键和六个当前表情权重均一致。比较器使用 `--local-poses --registered-keys --local-morphs --stock-saved-pmm`。[日志](../../build/modern/pose-batch-01a26bf5/ui-batch08/mms-ui-catalog-host-edits/host.log)含 38 次权重采样。原版 PMM 的表情权重全零，不能证明原版对非零写入的行为。

[MMS 单独写入的工程](../../build/modern/pose-batch-01a26bf5/ui-batch08/mms-ui-catalog-host-edits/pose-batch.pmm)使用非零值。独立 PMM 解码与重开后的 DLL 读数一致。局部和第 1 根骨骼的第 0 帧键均为 X = 3.625，旋转为 (0.125, −0.25, 0.5, −1.25)。表情索引 1 和 2 分别为 −0.375 和 1.625。重开前的对象身份失效。该组验证 MMS 扩展。

原版 33 个运行采样中的 396 个位置分量一致，28 组全部匹配。另 5 组仍有 `bone_edited` 差异，比较器整体返回失败。独立[成员操作对照](../../build/modern/pose-batch-01a26bf5/member-comparison.json)13 组一致。没有新增原版运行采样或视觉验收。

## 剩余工作

十个相关原版字段增加证据，状态保留部分实现。需继续对照原版独立写姿态、同帧联动、非零权重和编辑标志。直接键池载荷、占用、选择与插删重排，以及表情定义、子载荷和注册表情键仍需迁到正式服务。此次不提供跨调用预览或专用权重变更事件。后台只可读已复制数据，整条跨线程通知和卸载链仍需逐项验收。

后续[键池批量命令](./abi-bone-key-batch-2026-12-17.md)已接管普通模型菜单的单独键池写入。表情定义和注册表情键仍需单独推进。
