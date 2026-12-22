# 已注册骨骼键的批量写回与轨道归属

2026-12-17，Release x64。范围为模型模式下独立插件和普通旧菜单显式提交的非负帧骨骼键。对应 ABI-05、UI-04、EDIT-02 和 HIS-02。原版声明和 MMS 扩展分开验收。

## 为什么单独提供键池命令

[组合命令](abi-pose-batch-2026-12-17.md)能联动当前局部姿态和同帧已有键。它不表达插入、删除、跨邻键移动、单独修改插值和选中位。动作区间替换也不能承诺保留指定槽号。旧实现还会用模型地址反查占用表归属。

[公开契约](../../sdk/mms/include/mms/pose.h)在唯一的 `mms.pose` 1.0 表内加入第六个入口 `applyBoneKeys`，表长 64 字节。独立插件从 `readBoneKeys` 取得采样头及可达行，在直接命令中提交按模型、槽号排序的变化。详见[输入、授权和删除示例](../../sdk/mms/pose.md)。[管理器](../../src/plugins/manager_local_pose.inc)检查线程、权限、输入状态、工程代次和数组边界，在可能引发回调前复制嵌套输入。普通插件的来源字段必须为零，不能借用宿主命令。

[旧菜单适配](../../src/plugins/legacy_bone_key_projection.hpp)以冻结的分配编号绑定模型块及键块，分别遍历改动前后的链。每个改动槽只生成一行。槽 0 可以是有效前驱，链尾由后继 0 表示。占用声明必须匹配同批次可达性的变化，不能写宿主临时表。孤立改动、拖动预览、指针替换、混入未支持字段均整批拒绝。[Facade](../../src/legacy_adapter/native_scene.cpp)经隐藏命令、当前来源及提交回执调用同一公开服务。源码中已删除普通菜单的 `PlanLegacyOrdinaryBoneKeys` 旁路。

[提供端](../../src/plugins/bone_key_batch_host.inc)逐项转换原始分量，保留宿主私有字节，检查采样头、模型代次、存储隔离及池代次。[规划器](../../src/plugins/native_bone_registration.cpp)校验修改前后的轨道，要求插入和删除显式声明。原链 0 → 2 → 3 改挂到 1 → 2 → 3 后，槽 3 的全部数据可能未变。现在规划、提交和重播都会验证相关槽的实际归属。自主改选和删除核对旧选择，未要求改选的载荷写入保留当前标记。成功后释放命令来源，历史只保留宿主拥有的变化及校验数据。

原生收尾阶段复用已经验证的最终归属表，减少一次完整建表。重播按轨道及帧序检查受影响链的前缀。[普通 DLL 日志](../../build/modern/key-delta-01a26bf5/ui-keys03.log)中，七键小样本连续读取 4096 次，单次平均 91.5 ns。这是读数的单轮测量，未测大工程写入延时。

## 增量验证

- [增量编译](../../build/modern/key-delta-01a26bf5/build-key02.log)覆盖宿主、管理器、MMDFacade、直接消费该表的 UI 探针与相关测试。另有[菜单宿主](../../build/modern/key-delta-01a26bf5/build-menu03.log)和[侧栏宿主](../../build/modern/key-delta-01a26bf5/build-slider04.log)的最后链接。工作区检索未发现其他直接消费此函数表的插件。未执行全量构建。
- [15 项契约](../../build/modern/key-delta-01a26bf5/contracts-keys03.log)通过。包含 C 与 C++ 布局、Facade 生命周期、空来源、重入、撤销来源、切帧、同字节换轨、占用冲突和未声明的旧槽接入。[原生动作](../../build/modern/key-delta-01a26bf5/motion-keys03.log)通过 5063 项。
- [普通 DLL 九组](../../build/modern/key-delta-01a26bf5/ui-keys03/summary.json)通过。[PMM 用例](../../build/modern/key-delta-01a26bf5/ui-keys03/mms-ui-catalog-host-edits/host.log)对第 1 根骨骼的槽 4 和 5 批量修改位移、旋转、插值、选择及物理停用位，将槽 4 从第 9 帧移至第 14 帧并越过第 12 帧的槽 5，另测删除槽 5 再插回。每步精确读回并检查撤销重做。双模型用例核对同槽改选和错误身份导致整批拒绝。
- [旧插件 25 组](../../build/legacy-scene-dispatch-0e9j99ze/summary.json)通过。[无清单菜单](../../build/legacy-scene-dispatch-0e9j99ze/ordinary-pose/result.log)在一个模型上依次插入两个正帧键、改载荷、改选、移过邻键、删除、复用。两种占用冲突不得写入或清空重做。卸载后逐步重播。
- [滚轮回归](../../build/modern/key-delta-01a26bf5/slider-keys04/report.json)覆盖两个隔离进程。[日志](../../build/modern/key-delta-01a26bf5/slider-keys04.log)中 14 个控件共 56 组、224 次滚轮检查和 10 次拖动释放值检查通过。消息在非输入桌面合成，硬件滚轮和跨屏 DPI 未测。

## 原版依据和未收口项

复用 [MMD 9.32 观测](../../build/modern/bone-marks-01a26bf5/stock/comparison.json)、[输入 PMM](../../build/modern/bone-marks-01a26bf5/stock/hidden02/sample.pmm) 和[原版保存文件](../../build/modern/bone-marks-01a26bf5/stock/hidden03/sample.pmm)。本轮未重新采集原版进程。用同一输入在本轮二进制上重跑 [MMS 对照](../../build/modern/key-delta-01a26bf5/comparison-keys03.json)。输入、保存时、两个保存文件、重开四组各七键和六个权重均吻合。核对 38 次采样共 266 行键，改动一个键或一个权重的负对照均能检出。[成员选择](../../build/modern/key-delta-01a26bf5/member-comparison.json)为 13/13。

实时观测 28/33，比较器整体返回 1。396 个位置分量一致。首次的 `redo-register`、`reset-repeat` 和重开的 `redo-register`、`settled`、`reset-repeat` 中，原版保留第 1 根骨骼的编辑位，MMS 清零。这是当前姿态的编辑位，与键的选中位独立。后续[标记编辑验证](abi-bone-edit-flags-2026-12-17.md)使用同一比较器复核了这五处差异。原版实时键链和非零物理停用位、负帧、跨线程生命周期、交互预览及不同版本仍需单独验证。

本次向 `BoneKeyFrameData`、八个字段、键池和占用表共 11 项追加证据，保持部分实现。审计共 2114 项，已验证 39、部分实现 610、仅布局核对 79、待核查 1386。
