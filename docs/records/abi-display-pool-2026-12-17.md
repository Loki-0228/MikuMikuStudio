# 模型显示键、IK、外部父绑定和登记槽游标

2026-12-17。对应参考头中模型的 `keyframe_slot_cursor`、`configuration_keyframe`、`ConfigurationKeyFrame` 及其中的 `RelationSetting`。共 13 项，都保留为部分实现。此次检查的是普通插件能否只靠正式服务读出某一显示键的完整配置，兼容层能否在池更换时安全地保留旧回调的视图。

## 登记时的根键保护

模型内骨骼、表情和显示登记共用搜索提示。四根骨骼的模型中，其他池留下的 1 是合法的提示值。原来的两条直接登记路径都可能把第 1 槽的零帧当作空槽。[修复前](../../build/modern/display-pool-01a26bf5/bone-red.log)剪贴板和姿态登记都将另一根骨骼的零帧改成了 10。

[分配函数](../../src/model/bone_key_slot.hpp)从骨骼头区之后扫描。负提示、落在根区或超过容量的提示从第一个普通槽重新搜索。等于容量的提示触发扩容，重新取得池地址。读取接口继续返回原始有符号提示。[修复后](../../build/modern/display-pool-01a26bf5/bone-green.log)两条路径都写入第 4 槽，原第 1 槽仍为零帧。[回归测试](../../tests/bone_registration_tests.cpp)覆盖扩容和撤销重做。[混合登记](../../build/modern/display-pool-01a26bf5/bone-auxiliary.log)与[负游标](../../build/modern/display-pool-01a26bf5/negative.log)另行验证。

## 正式契约与私有视图

- [单一 1.0 契约](../../sdk/mms/include/mms/pose.h)和 [C 布局检查](../../tests/ui_catalog_c_layout.c)约束 x64 结构。函数表 96 字节，`readDisplayKeys` 位于 88。轨道头 112 字节，含显示池代次和登记提示。显示键头 88 字节，行 20 字节，有符号父索引对 8 字节。[调用规则](../../sdk/mms/pose.md)说明权限、主线程、缓冲和失败语义。
- [提供端](../../src/plugins/local_pose_host.inc)核对模型身份与池代次，按链序导出可达键行、IK 字节和外部父项。先校验链、容量、对齐和重叠，再写出整批结果。保留槽号、前后继、选中和显示字节，用标志区分缺失的列。空池可查询，非空但代次无法确认时拒绝。[接口检查](../../tests/ui_display_key_checks.inc)覆盖稀疏链 0 → 6 → 2、两条 IK 通道、三对父项、缺列和错误输入。
- [适配入口](../../src/legacy_adapter/native_scene.cpp)从正式服务取值。[兼容层](../../src/plugins/legacy_scene_memory.cpp)核对模型、工程、修订、帧和池代次，按原槽索引重建私有键和子数组。替换、缩容、同地址换池与被回调持有的旧副本见[隔离测试](../../tests/legacy_display_state_checks.inc)。直接改写显示池或搜索提示会被拒绝。
- [后台测试](../../tests/plugins/legacy_worker_rows_checks.inc)对两类回调各检查两次提示变化和两次相同状态，只有前者发布新快照。活动模型的提示变化不要求几何变化。未单独证明非活动模型只有提示变化时的发布行为。

## 验证与边界

| 范围 | 结果 |
| --- | --- |
| 增量构建 | [检索的 479 个编译依赖文件](../../build/modern/display-pool-01a26bf5/pose-tlog-scan.json)中有 [20 个直接使用者](../../build/modern/display-pool-01a26bf5/pose-tlogs.txt)，配合[源代码检索](../../build/modern/display-pool-01a26bf5/pose-users.txt)核对。对应 Release 目标均已编译。保留项目既有 MSB8028 等警告 |
| 定向测试 | [键与 ABI](../../build/modern/display-pool-01a26bf5/ctest-keys.log) 16 项、[显示组与网格](../../build/modern/display-pool-01a26bf5/ctest-mesh.log) 2 项通过。含 25 个拒绝显示样本、26 个拒绝轨道样本、877 项显示组检查、2796 项 D3DX 检查。最初一次隔离测试复用了上一次发布前的基线，现已改为逐次取基线 |
| 独立插件 | [11 个宿主用例](../../build/modern/display-pool-01a26bf5/ui-repeat/summary.json)和[62 个兼容回调用例的结果路径](../../build/modern/display-pool-01a26bf5/dispatch-display-final.log)均通过。[复用缓冲读数](../../build/modern/display-pool-01a26bf5/ui-repeat.log)每种权限各 4096 次，三键、六个 IK 字节、九对父项，编辑权限和纯读权限本次分别为 112.6 和 120.7 纳秒每次。只代表这个小样本 |
| 文件与采样 | [比较结果](../../build/modern/display-pool-01a26bf5/comparison-repeat.json)中原始输入、原版保存和 MMS 保存的 PMM 根键均为第 0 槽，第 0 帧，显示且未选中，两个父项均为 `(-1, 0)`。MMS 的 33 步加 5 次数值编辑读取与文件一致。原版 33 步归档有播放游标数据，未直接观测 38 次显示池。该文件没有 IK 通道。另以夹具核对 `(-1, -1)` 和已绑定索引对 |
| 原版键链 | [原版 9.32 归档与本次 MMS 运行](../../build/modern/display-pool-01a26bf5/chain-current.json)使用相同输入和读取插件。第 3 至 32 步有 30 对语义一致，其中拖动中 12 对。隐藏的第 2 槽前后继为 1、3，原帧 14，预览可至 12 和 16。33 次采样中 15 次原始字段全同，初始宽度和释放后选区残值仍有差异 |
| 时间轴 | [五种布局](../../build/modern/display-pool-01a26bf5/classic-8-20.json)共 127 对。与上一轮 MMS 的 21 字段逐项相同。与原版比较，表情键前后继与权重 127 对相同，全字段 70 对相同。选中差异 24 对，其中 4 对还有预览帧差异。两项时间轴实验使用本次滚轮调整前留存的独立 Release 副本，已核对各自散列 |

[复核脚本](../../build/modern/display-pool-01a26bf5/verify.py)校验输入散列、输出、失败样本、证据链接和审计一致性。[复核结果](../../build/modern/display-pool-01a26bf5/verify.log)与[审计快照](../../build/modern/display-pool-01a26bf5/coverage.json)保存在构建目录。2114 项中待核查 1383，已验证 39，部分实现 623，仅布局 69。

原版非空 IK 和已绑定父项、负帧、播放和跨池生命周期还需采样。下一步核对可见性、IK 和外部父绑定的授权、提交前读回、取消和共同历史。尚未开放通过旧结构写入这些字段。
