# 未注册的骨骼编辑标记与原版工程对照

2026-12-16，Windows x64 Release。`MMDModelData::bone_edited` 仍为部分实现。编辑器产生的逐骨骼标记已经可以由普通插件和 Facade 读取。原版与 MMS 的 33 次观测中有 5 次标记不同，旧插件的普通写回也没有完成。

## 普通插件的调用路径

替换面板先从场景或成员服务取得模型的 `MmsObjectRef`，用 [`readBoneEdits`](../../sdk/mms/selection.md#读取未注册的骨骼编辑) 取得当前帧的逐骨骼编辑标记。它和 `readModelMarks` 的勾选、焦点独立。使用 `selection.members.read` 或 `selection.members.edit`，在所属 UI 线程调用。已知槽位和骨骼数量时直接传入自有缓冲，避免检索所有模型或再取一次长度。对象代次、工程代次、帧和来源可用性须一起核对。仅标记改变时不发送事件 19。

- [唯一的 1.0 契约](../../sdk/mms/include/mms/selection.h)在 x64 的函数表为 120 字节，新入口偏移 112，输出头 64 字节。无旧表回退。覆盖 [C 布局](../../tests/ui_catalog_c_layout.c)、[权限、重入、重叠、短缓冲、错误与退役](../../tests/ui_selection_contracts.inc)和[非活动模型](../../tests/ui_member_selection_checks.inc)。
- [提供端](../../src/plugins/timeline_selection_host.inc)按已发布的对象身份读取。读数不触发场景求值或历史。四根骨骼的 [DLL 样本](../../build/modern/bone-marks-01a26bf5/ui-edits02.log)中，已知槽位及缓冲的 4096 次调用含返回值检查平均 30.4 纳秒。只是这次本机测量，不含视图构造和跨线程发布。
- [适配端](../../src/legacy_adapter/native_scene.cpp)只申请读取。[场景副本](../../src/plugins/legacy_scene_memory.cpp)核对槽位、身份、工程、场景、帧、长度与可用性。每模型一次调用填入私有存储，来源缺失保留空指针，拒绝异常结果。[替代数据测试](../../tests/legacy_scene_memory_tests.cpp)特意让正式服务返回的字节与宿主存储不同。
- [后台更新](../../src/window/ui_panel_sweep.cpp)只在跟踪后台快照时比较当前模型的编辑标记。单独变动使下一次安全发布失效，不改变行几何修订。相同数据复用不可变数组。[折叠与展开用例](../../tests/plugins/legacy_worker_rows_checks.inc)验证只发布一次、非布尔字节 0x81 和副本隔离。非活动模型未触发面板更新且不产生场景修订的情形仍需验证。
- [既有迁移事务](../../src/plugins/legacy_scene_history.cpp)根据不可变分配索引与对象身份校验归属，不从插件可改指针推断目标。仅允许将显式修改的标记设为 0 或 1。保留其他原始字节，拒绝身份复用、交叠和异常值。[历史测试](../../tests/legacy_scene_history_tests.cpp)覆盖撤销恢复 0x41。普通旧插件没有据此获得任意写入标记的权限。

## 原版行为

[原版采样和 PMM 解码](../../build/modern/bone-marks-01a26bf5/stock/comparison.json)以 MMD 9.32、原版 MMDLua 和只读观察 DLL 取得 14、7、12 组记录。原版输入 PMM 的 SHA-256 为 `32963b09caef63dd6f550ed47175ae3568c0d07a0eb768484756638e9becee5d`。[MMS 测试](../../tests/ui_bone_edit_checks.inc)使用同一 PMM、PMX 和纹理，启用记录全部操作的历史模式，主窗执行命令，普通插件读取选择和编辑标记。姿态 X 和根关键帧 X 由测试宿主独立读取。另存副本使用 MMS 的 `SaveSceneCopy`，没有测试保存对话框。

| 过程 | 两边的观测 |
| --- | --- |
| 初始与注册 | 第 1 号骨骼 X 为 7.5，原根键为 0，编辑标记为 1。注册后标记清除 |
| 归零、撤销、重做 | X 从 7.5 变为 0，编辑标记置 1。撤销恢复 7.5 和 0，重做恢复 0 和 1 |
| 保存与重开 | 原版 PMM 独立解析得到已注册的根键 X 为 7.5，当前姿态 X 为 0，编辑标记为 1。MMS 重开自己的保存副本也恢复这三项。旧对象读取返回过期 |
| 切帧 | 未注册的归零会丢弃。第 1 帧 X 约 7.369923，回到 0 帧为 7.5。注册归零后第 1 帧 X 约 0.004485，回到 0 帧为 0 |
| 仍有差异 | 两轮重做注册及重开组的后续静置共 3 次，重复归零 2 次。原版标记均为 1，MMS 为 0 |

[严格对照结果](../../build/modern/bone-marks-01a26bf5/comparison02.json)为 28/33，`passed=false`。帧、焦点、四个勾选字节及第 1 号骨骼 X 全部一致，X 使用绝对误差 0.00001。MMS 重做恢复注册后的标记，普通非物理骨骼已经为零时[轴归零](../../src/plugins/native_pose_axis.cpp)按无变化处理。未用兼容层伪造标记，保留两项语义差异待复核。MMS 另测数值编辑 1.25、单笔撤销、重做和切帧丢弃，未计入原版对照。

原版第一次非输入桌面启动在插件就绪前报 `0xC000041D`，另一次未提交的输入尝试也未计入。隐藏启动的原版保存测试有 221/369 个采样点取得前台焦点，其余两次为 0/446 和 0/413。相关原版进程已退出。后续只离线读取原版日志，MMS 窗口回放使用非输入桌面。

## 定向复核

在仓库根目录以 PowerShell 执行下列命令，使用本地留存的原版记录和测试输出。严格对照只在逐项相同时返回 0，本次返回 1。

```powershell
$d = 'build/modern/bone-marks-01a26bf5'
python -B "$d/stock/compare.py"
python -B tests/plugins/compare_bone_edits.py --stock "$d/stock/comparison.json" --mms "$d/ui-edits02/summary.json" --output "$d/comparison02.json"
```

[增量构建](../../build/modern/bone-marks-01a26bf5/build-final01.log)包括宿主、MMDFacade、目录和骨骼动作探针。扫描工作区源文件，未发现 path_tracing、PhysX-MMS、PPF-Bone、MMV4MMS 或 MME-RE-Native 直接消费此函数表。[契约与布局](../../build/modern/bone-marks-01a26bf5/contracts-01.log)通过 15 项，[后台和旧插件分发](../../build/legacy-scene-dispatch-qa_srt7i/summary.json)通过 16 项，[原生历史](../../build/modern/bone-marks-01a26bf5/native-01.log)通过姿态数值 450 项、骨骼动作 5063 项和滑块读数 20787 项。构建保留既有共享中间目录和布尔类型比较警告。未做全量回归或视觉验收。

另以相同宿主和目录插件运行 [8 组普通与受限权限用例](../../build/modern/bone-marks-01a26bf5/ui-final01/summary.json)，[模型标记原版对照](../../build/modern/bone-marks-01a26bf5/member-comparison.json)仍为 13/13。[PMX](../../build/modern/bone-marks-01a26bf5/bone-pmx.log) 与 [PMD](../../build/modern/bone-marks-01a26bf5/bone-pmd.log) 骨骼动作插件各完成 4096 次预览，撤销重做、保存重开和旧来源拒绝通过。

[场景骨骼](../../sdk/mms/include/mms/scene.h)提供矩阵，[求值姿态](../../sdk/mms/include/mms/evaluation.h)提供求值后的矩阵与关节位置，[动作事务](../../sdk/mms/include/mms/edit.h)写入关键帧范围。这三类数据都不能单独证明普通插件能够无损编辑当前未注册的局部位移和四元数。本轮的数值调整由测试宿主驱动，正式插件只读取标记。

后续[当前局部骨骼姿态服务](abi-local-pose-2026-12-16.md)已补入按身份读取和授权提交。旧写回、物理接管及原版差异仍分开验收。

12 月 17 日以同一组原版观测复核[登记重做、重复重置与受控标记写回](abi-bone-edit-flags-2026-12-17.md)。上文的旧结果按当时构建保留。
