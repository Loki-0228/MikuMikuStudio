# 当前局部骨骼姿态与旧插件读回

## 替换面板能否改动一个未注册关节

普通 DLL 需要读取当前画面中还没登记的骨骼，输入位移或旋转，撤销后回到编辑前的姿态。旧的[选择服务](../../sdk/mms/selection.md)只提供勾选、焦点和编辑标记。轨道求值、已注册动作和世界矩阵都不足以还原原始四元数、局部位移与编辑位。原版 PMM 即有根键 X 为 7.5、当前局部 X 为 0 的样本。背景见[标记与重开对照](abi-bone-edits-2026-12-16.md)。

本轮初次补入 MMS 扩展 [`mms.pose` 1.0](../../sdk/mms/pose.md)。[C 契约](../../sdk/mms/include/mms/pose.h)中函数表、采样头、逐骨骼结果和编辑行在 x64 已随[物理读数与接管](abi-pose-physics-readout-2026-12-16.md)更新为 32、72、64、120 字节。本文测试与性能数据记录补充前的实现。旧插件也不会因能够读到这些字段而取得新增的提交权限。

1. [普通插件](../../tests/plugins/ui_pose_probe.inc)用授权模型引用读取局部姿态。可一次读取连续行，省略 ID 或请求同一批稳定骨骼 ID。保留四元数符号、分量和原始物理字节。没有标记数组时头中可用位为零。
2. [服务入口](../../src/plugins/manager_local_pose.inc)检查线程、权限、调用者、输入生命周期、数组范围和重叠。写入限定 `pose.edit` 加 `ui.command` 的本插件直接命令回调。先复制参数，常见单行走栈。宿主不保存插件数组指针。
3. [宿主](../../src/plugins/local_pose_host.inc)复查工程、模型、帧、修订、骨骼、完整前值和可写存储隔离。先校验全部行，拒绝重复或逆序索引、非法掩码、非有限值和非单位旋转。播放、保存等不允许场景编辑的状态走普通编辑门禁。只将实际改变的骨骼置为已编辑，不动注册键、当前勾选和活动模型。
4. 同步操作经[共同历史](../../src/plugins/shared_history.cpp)预留并提交。仅记录发生变化的行、轴或整个四元数。提交前重验当前副本与缩放，拒绝过期和超预算，普通同值输入不计历史且保留重做。现在也能显式申请物理接管，只改编辑标记时产生一步历史。初版借用原生姿态捕获会按全模型预留两组历史容量，并把当前帧带入回放。现由同一历史中的独立记录处理插件批次，原生面板的跨帧政策未改动。
5. [回放路由](../../src/plugins/native_history_commands.cpp)核对所有活动模型的旧历史游标，并通过记录核对提交帧。直接回放其他帧返回冲突且游标不变。单步换帧会为有编辑标记的模型另存[原生快照](../../src/window/ui_frame_step.cpp)。此时主窗口的首次撤销恢复原帧快照，再次撤销才轮到插件。回原帧后仅覆盖命令实际改变的分量，保留后续调整的其他轴、旋转或缩放所需的编辑标记。仅记录显式操作时，同一轴的临时输入保留原重做分支，重做重新应用原命令值。

## Facade 边界

[宿主装配](../../src/plugins/integration.cpp)显式授予适配层只读能力，经[适配层](../../src/legacy_adapter/native_scene.cpp)与[快照](../../src/plugins/legacy_scene_memory.cpp)将服务输出复制到自持有行。核对模型、帧、工程代次、修订、行数与 `readBoneEdits` 原始字节。没有可用头或任一项冲突时整批拒绝。旧行指针限于隔离副本。工作线程沿用冻结快照，不调用仅限 UI 线程的服务。

| 参考字段 | 证据与限制 |
| --- | --- |
| `keyframe_position` | 同一原版工程的全部局部位移对照。未注册编辑按轴提交 |
| `keyframe_rotation` | 逐分量读回、非恒等旋转、非法值拒绝和历史。缺少同序列原版旋转样本 |
| `kf_flag` | `physicsDisabled` 直接读回。[隔离夹具](../../tests/legacy_scene_memory_tests.cpp)故意提供与内部行不同的值。该字段未授权独立写入 |
| `bone_edited` | 两个正式服务交叉检查，撤销 X 时保留手工 Y 的标记。原版仍有五处差异 |
| `world_recalc_flags` | `hasRigidBody` 字节不足以解释该位域，保留待核查 |

仍需迁移的部分包括其他旧骨骼元数据与旧命令。现有[普通旧插件菜单事务](../../src/plugins/legacy_scene_history.cpp)的 `PlanBoneBlocks` 仍要求当前帧已有骨骼键，并联动该键。无键或已有作者曲线时会拒绝。其含义不同于此次新增的未注册编辑。未扩大写权限，也没有按插件名选择分支。下一步须将不同写入意图区分清楚，改由正式服务完成授权、组合提交和回放。

## 定向验证

- [增量构建](../../build/modern/local-pose-01a26bf5/build-final01.log)、[回放调整后的宿主](../../build/modern/local-pose-01a26bf5/build-replay02.log)、[程序与原生测试](../../build/modern/local-pose-01a26bf5/build-final02.log)和[相关契约目标](../../build/modern/local-pose-01a26bf5/build-contracts-final02.log)使用 Release。新增头的直接消费者为 MMDFacade、目录探针、宿主和相关测试。工作区源代码检索未发现 path_tracing、PhysX-MMS、PPF-Bone、MMV4MMS 或 MME-RE-Native 消费此表。保留既有共享中间目录等编译警告。
- [15 项定向契约与布局检查](../../build/modern/local-pose-01a26bf5/contracts-final02.log)通过。[20 组旧插件分发](../../build/legacy-scene-dispatch-cj_prhkh/summary.json)通过，覆盖后台读取、模型标记、负帧、旧命令、缓存和重载。
- [9 组普通 DLL 与权限用例](../../build/modern/local-pose-01a26bf5/ui-final02/summary.json)通过，含 PMX、PMD、原版 PMM、双模型和受限授权。[姿态测试](../../tests/ui_local_pose_checks.inc)覆盖未选择骨骼、批次整体失败、过期、无变化、内存预算、历史、换帧和混合输入。独立[成员标记对照](../../build/modern/local-pose-01a26bf5/member-comparison.json)为 13/13。
- [读取计时](../../build/modern/local-pose-01a26bf5/ui-final02.log)使用四根骨骼、已知模型槽，每种路径各 4096 次。热读不取 ID 为 56.0 ns/次，带 ID 为 84.4 ns/次。该单次样本不代表帧率、首次建表、大模型性能或写入成本。
- [姿态轴](../../build/modern/local-pose-01a26bf5/native-axis03.log)通过 8351 项。[姿态命令、数值、骨骼动作和滑块读数](../../build/modern/local-pose-01a26bf5/native-rest03.log)依次通过 7928、450、5063、20787 项。首次轴测试在 100 秒超时，后续用[隔离桌面启动脚本](../../build/modern/local-pose-01a26bf5/private_pose.py)把每组上限放宽到 600 秒。原生重置测试包含物理接管，不代替插件端的原版对照。

[普通窗口撤销顺序](../../build/modern/local-pose-01a26bf5/plugin-undo-order-final03/report.json)用 PMX、PMD 两种模型复核。初次[断言失败](../../build/modern/local-pose-01a26bf5/plugin-undo-order-final02.log)来自旧测试将空目标选区视为禁止镜像粘贴。[编辑契约](../PLUGIN_EDIT_INTEGRATION.md)与[命令实现](../../src/window/command_control_450.cpp)均按骨骼名称匹配，命中且提交后更新选区。[修订后的测试](../../tests/plugins/force_paste_host_checks.inc)验证无勾选时普通粘贴和镜像粘贴均命中并选中目标，同时独立验证空选区重置、空剪贴板和相同值粘贴不改姿态与重做分支。没有改变产品粘贴逻辑。

可用以下参数复核普通 DLL 的记录。先在 Release 增量构建对应的宿主与插件，输出目录须未使用。第二条严格对照命令在当前五处差异存在时返回 1。

```powershell
$stock = 'build/modern/bone-marks-01a26bf5/stock'
$out = 'build/modern/local-pose-01a26bf5/recheck'
python -B tests/plugins/run_ui_curve_edit_probe.py --build build/modern --output $out --model pmx --model pmd --check-access --bone-project "$stock/hidden02/sample.pmm"
python -B tests/plugins/compare_bone_edits.py --local-poses --stock "$stock/comparison.json" --mms "$out/summary.json" --output "$out/comparison.json"
```

## 原版证据边界

本轮复用[原版 MMD 9.32 只读采样](../../build/modern/bone-marks-01a26bf5/stock/comparison.json)，没有重启原版。原版 PMM 的 SHA-256 为 `32963b09caef63dd6f550ed47175ae3568c0d07a0eb768484756638e9becee5d`。MMS 侧用同一工程重新执行，按[严格比较器](../../tests/plugins/compare_bone_edits.py)的 `--local-poses` 模式检查。

[严格对照结果](../../build/modern/local-pose-01a26bf5/comparison-final02.json)为 **28/33，未通过**。33 次的帧、焦点、勾选和四骨骼共 396 个位移分量一致，绝对容差为 0.00001。两次重做注册、重开后重做再静置一次、两次重复归零时，仅第二根骨骼的标记不同，原版为 1，MMS 为 0。原版观察器另记的节点索引不充当四元数或物理标志。

[旧注册与回放](../../src/model/model_keyframe_edit.cpp)和[当前注册](../../src/plugins/native_bone_registration.cpp)对登记后的标记处理不同。[轴重置](../../src/plugins/native_pose_axis.cpp)在已为零且无需物理接管时不新增编辑。标记还影响[骨骼求值](../../src/plugins/native_bone_evaluation.cpp)、批量注册和保存。没有为提高对照数字而强制改写标记。

原版旋转、刚体接管、多模型、旧插件通用写入、交互预览、取消、通知、卸载与实际视觉效果仍需单独验收。四项原版字段继续列为部分实现。

后续 [已注册骨骼键读回](abi-registered-bone-keys-2026-12-17.md) 在同一 1.0 表中增加了 `readBoneKeys`。该阶段 x64 表为 40 字节，随后[组合命令](abi-pose-batch-2026-12-17.md)扩展至 56 字节。
