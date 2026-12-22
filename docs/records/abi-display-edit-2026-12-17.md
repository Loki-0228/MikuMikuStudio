# 按登记槽修改模型显示、IK 和外部父绑定

2026-12-17。对应参考头第 1433 至 1447 行的 12 个声明。延续[显示键与登记游标读取](abi-display-pool-2026-12-17.md)。插件需要修改已有键中的一列，同时保留相邻键、实时草稿、其他列和选择。直接登记当前配置会改变其他状态。

## 正式服务与兼容边界

[公开契约](../../sdk/mms/include/mms/pose.h)在唯一的 1.0 表末增加 `applyDisplayKeys`。x64 函数表 104 字节，新入口偏移 96。每个修改项 128 字节，包含整行样本、列号、字节前后值或两侧的父索引、对象身份和骨骼 ID。模型请求 104 字节，批头 32 字节。布局由 C++ 和 [C 契约](../../tests/ui_catalog_c_layout.c)共同检查。按[插件调用说明](../../sdk/mms/pose.md)从 `readDisplayKeys` 获取稠密行及列数据，按原槽号排序，使用 `readLocalBones` 提供的稳定骨 ID。

- [插件管理器](../../src/plugins/manager_local_pose.inc)在 UI 线程检查所属命令、输入状态、权限、来源、工程代次和 64 MiB 累计修改上限。普通插件持有 `ui.command` 与 `pose.keys.edit`，来源为零。所有修改项按值复制。
- [场景历史](../../src/plugins/bone_key_batch_host.inc)为同一批的全部模型核对冻结头、修订、槽位与帧。先准备所有参与者，再提交一笔共同历史。相同值不会消耗重做分支。
- [载荷规划](../../src/plugins/native_display_payload.inc)验证槽位可达、列序、原始字节和两侧父绑定身份。未绑定与地面分别保留 -1 与 -2。完整值校验涵盖既有的非布尔字节。变化的可见性和 IK 字节只接受 0、1。
- [显示历史](../../src/plugins/native_display_keys.cpp)以当前播放帧重新计算连续的父绑定时间区间。单独保留偏离原登记状态的实时草稿。负帧只更新登记数据。受影响父模型在历史期间保留身份，回放时不依赖调用方内存。提交前还要确认列次序和其他模型的存储互不重叠。
- [受信桥](../../src/legacy_adapter/native_scene.cpp)通过 `MMSFacadeApplyDisplayKeys` 发送类型化命令，检查当前可写来源。这里只验证受信命令桥。旧插件修改隔离结构的字节还没有自动转换为此请求，直接修改仍受拒绝。

## 定向验证

| 检查 | 证据与结果 |
| --- | --- |
| Release 依赖 | [检索结果](../../build/modern/display-edit-01a26bf5/pose-tlog-scan.json)覆盖 484 个编译依赖文件，并与[源文件检索](../../build/modern/display-edit-01a26bf5/pose-users.txt)交叉核对，20 个直接使用目标已增量编译。包括 SDK 测试、主模块、插件管理器、独立 UI 探针和兼容桥。另已生成 [MMS Release](../../build/modern/display-edit-01a26bf5/build-display-guard.log)。保留既有 MSB8028 等警告 |
| 提交时的跨模型重叠 | 在另一模型上把父列替换为已准备修改的同一数组，[修改前复现](../../build/modern/display-edit-01a26bf5/payload-red.log)。提交候选保留已排序的存储区间，最终无分配核对跨模型重叠，并拒绝 IK 和父列换序。[修复后](../../build/modern/display-edit-01a26bf5/payload-guard.log)新增历史组 156 项通过，其中拒绝样本 36 项。[原有显示历史](../../build/modern/display-edit-01a26bf5/motion-guard.log) 4718 项通过 |
| 授权及释放 | [16 个定向 CTest](../../build/modern/display-edit-01a26bf5/ctest-guard.log)通过，包括模拟服务的 612 项、真实插件管理器加测试提供者的 425 项。覆盖短表、空函数、来源失效、撤权、跨线程、重入、深拷贝和卸载。[既有场景分发](../../build/modern/display-edit-01a26bf5/dispatch-guard.log) 62 个非输入桌面用例通过，包含后台快照及越权写入拒绝 |
| 独立 DLL | [11 个配置](../../build/modern/display-edit-01a26bf5/ui-final/summary.json)全部通过。启动器逐例创建非输入桌面，记录主窗口实际所属桌面。宿主验证主线程和工作线程。四组权限不足配置及单独的 `pose.read` 均拒绝写入 |
| 单模型命令 | [窗口和 DLL 结果](../../build/modern/display-edit-01a26bf5/ui-final/mms-ui-catalog-host-edits/host.log)在 PMM 对照结束后，由测试宿主登记第 60 帧。先修改可见性和父项，再临时增加一列 IK，测试三项一起提交。每组验证过期、无效末项、提交、再次使用旧样本、一次撤销、无变化提交保留重做、重做与恢复。所用 PMM 自身没有 IK 列 |
| 双模型命令 | [同一 DLL 的两个模型](../../build/modern/display-edit-01a26bf5/ui-final/mms-ui-catalog-host-members/host.log)通过正式服务取得第二模型骨 ID。首模型绑定该骨，第二模型改可见性。过期对象、错误骨 ID 或第二模型旧值不符时两侧都不写，合法修改一次撤销、重做再撤销，活动模型不变。见[测试实现](../../tests/ui_display_command_checks.inc) |
| 原版对照 | [文件与采样](../../build/modern/display-edit-01a26bf5/comparison-final.json)核对原版 9.32 的 33 个归档观察点和三份 PMM。MMS 共 38 次根键读取与文件相符。此对照发生在新增修改命令之前。[显示与表情链](../../build/modern/display-edit-01a26bf5/chain-current.json)来自原版归档与本次 Release 的只读重放，第 3 至 32 步语义一致，其中 12 步处于拖动中。原始字段全同 15/33，初始宽度和释放残值仍有差异 |
| 高频读取 | [同次运行](../../build/modern/display-edit-01a26bf5/ui-final.log)复用缓冲读取三条显示键、六个 IK 字节和九对父项。两组各 4096 次，分别为 110.9 和 107.3 纳秒每次。未据此推算写入成本 |

[复核脚本](../../build/modern/display-edit-01a26bf5/verify.py)检查构建依赖、二进制散列、原版归档、失败对照、插件验证、证据链接及两次审计输出。[复核输出](../../build/modern/display-edit-01a26bf5/verify.log)和[审计副本](../../build/modern/display-edit-01a26bf5/coverage.json)保存在构建目录。

## 尚待验证

正式命令是 MMS 扩展，现阶段支持已有键的最终提交。原版插件对显示结构的直接写入、非空 IK 和模型父绑定、连续业务预览与取消、负帧及换池生命周期仍待核查。下一步要从普通兼容回调的冻结基线恢复每一列的槽号、分配身份和前值，拒绝混合越权修改，避免将旧父索引解析为已经替换的模型。移动、改选、插删及重排另行验证。12 个声明保留为部分实现。
