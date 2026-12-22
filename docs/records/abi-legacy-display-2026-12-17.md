# 旧接口显示键的受控写回

2026 年 12 月 17 日。范围为参考头第 1433 至 1447 行的 12 条声明。登记键三类值已接入模型模式的普通可写命令。原版写入对照、连续预览和跨池生命周期仍有未测项。

## 复现与修复

[旧接口测试 DLL](../../tests/plugins/legacy_scene_dispatch_fixture.cpp) 不带清单，通过 getter 只把第一个显示键的可见性从 1 改为 0。接线前[第一次命令后仍有 23 条历史](../../build/legacy-scene-dispatch-curxxi_o/ordinary-pose/result.log)，没有新增记录。[原生插件](abi-display-edit-2026-12-17.md)已可使用 `mms.pose.applyDisplayKeys`，本轮复用公开 1.0 服务。

1. [采样](../../src/plugins/legacy_scene_memory.cpp)保存 `readDisplayKeys` 返回的对象、工程、修订、帧、池代次和分配范围。普通可写命令首次采样时，通过[私有桥](../../src/legacy_adapter/native_scene.cpp)的 `MMSFacadeReadLocalBoneSamples` 在原有 `readLocalBones` 调用中一并取骨 ID。只读采样不分配这组 ID，后台分离副本不携带写入凭据。目标模型可以没有显示键。
2. [差异转换](../../src/plugins/legacy_display_key_projection.hpp)检查回调身份和发布代次。只对隔离副本自有的分配记录解析槽和列，不跟随插件改写的地址。即使键头未变也能单独提交 IK 或外亲，跨列变化按元素拆分，一个索引对分成数段变化时只提交一次。外亲前后两端分别使用冻结的模型与骨身份。地面、继承保留有符号索引。
3. [回调结束](../../src/plugins/legacy_scene_session.cpp)时要求已处理、获得写入权限且原始样本仍有效。完整差异按模型、槽、字段和列排序，调用 `MMSFacadeApplyDisplayKeys`。由[提供端](../../src/plugins/native_display_payload.inc)复核并提交到共同历史。帧、链、选中标记、指针、空槽、其他类型的混写及拖动预览期间的键修改均被拒绝。

## 定向验收

- [兼容层测试](../../tests/legacy_display_state_checks.inc)一次转换七项差异，拒绝 17 组混写。另测错误视图、丢弃后重放、同址重发、缺失骨 ID 和越界。时间轴预览中的可见性、IK、外亲均返回 `MMS_E_BUSY`。[12 项定向测试](../../build/modern/legacy-display-01a26bf5/ctest-final.log)通过，包括受信桥的 615 项场景和 427 项宿主检查。[原生载荷检查](../../build/modern/legacy-display-01a26bf5/display-payload.log)通过 156 项。
- [非输入桌面上的 62 个分发场景](../../build/legacy-scene-dispatch-kw504rp6/summary.json)通过。[普通命令](../../tests/plugins/legacy_ordinary_display_checks.inc)依次修改可见性、关闭 IK、设为地面、绑定第二模型的骨 1、联合修改并解除绑定。每次提交一步历史，选择字节保持 0xfe，重新取数核对三列。13 次拒绝或未处理操作保留重做，卸载后可反复重放。[实际进程日志](../../build/legacy-scene-dispatch-kw504rp6/ordinary-pose/result.log)。
- [增量构建依赖记录](../../build/modern/legacy-display-01a26bf5/legacy-tlog-scan.json)覆盖 15 个直接使用内部头的 Release 目标。公开 SDK 未改动，私有读桥和调用端一起重新链接。
- [键链复核](../../build/modern/legacy-display-01a26bf5/chain-current.json)以原版 MMD 9.32 的只读存档和本次 MMS Release 对照，核对输入、探针、参考头和宿主摘要。第 3 至 32 步 30 个有效采样一致，含 12 个拖动中采样。33 次原始记录只有 15 次完全一致。比较有效选区时只取活动列表和定义字段，原版释放后保留的旧计数、初始化阶段等原始差异见[逐步比较脚本](../../build/modern/legacy-display-01a26bf5/chain_comparison.py)。

## 验证边界

本次没有重新运行原版写入。原版存档只用于读回和时间轴对照。非空 IK、跨模型外亲写入和卸载后撤销来自 MMS 上的旧接口测试 DLL。尚需核对原版非空子列、负帧、选区、重排以及连续业务草稿的读回、取消和提交。保持 12 条声明为部分实现。
