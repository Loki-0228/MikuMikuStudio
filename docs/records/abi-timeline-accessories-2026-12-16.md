# 附件轨道、移动草稿与播放游标

对应 ABI-05、UI-04、UI-07、EDIT-02、HIS-02。接续[非根链和命中有效期](abi-timeline-boundary-2026-12-16.md)。本机日志均在[本轮目录](../../build/modern/timeline-accessories-01a26bf5/)。

## 普通插件如何找到目标

1. [`mms.timeline` 1.0](../../sdk/mms/include/mms/timeline.h) 的 `readView` 只返回可见键和拖动时隐藏的选中键。`mms.scene` 的绑定快照能给出绘制顺序与槽，但缺少时间轴选中行、列表首行和原生播放游标。对照发现，即使整列无键，原版仍发布完整的附件行表。
2. [`readAccessoryTracks`](../../sdk/mms/timeline-marquee.md) 直接并入当前 1.0，函数表大小为 32 字节。列表元数据 24 字节，每条记录 40 字节。按显示顺序给出每个对象的 ID 与代次、附件槽、顺序、行标志、播放游标和活动位。跨次使用对象身份。列表变化后重新取样。选中行、当前附件和单键选择是三种独立状态。
3. [控件 471](../../src/plugins/native_ui_catalog.cpp) 已声明 `mms.property.accessory.selected`，此前缺少属性提供端，见 `ui-selector-red.log`。现在通过 [`mms.ui.readProperty`](../../src/plugins/integration.cpp) 读零基下拉框行。无目标返回 `MMS_E_NOT_READY`，对象事务尚未刷新时返回 `MMS_E_BUSY`。测试在删去首项后读到行 0、对象槽 1。此属性不提供写入权限。
4. [真实普通 DLL](../../tests/plugins/ui_catalog_probe.cpp) 读取列表和空键视区，在[宿主测试](../../tests/ui_marquee_checks.inc)中从附件 0 第 2 帧框选至附件 1 第 4 帧，滚动隐藏第一条后，旧区域失效而业务身份保留。向第 8 帧拖动第二条时，隐藏轨的第 5 帧邻键将整组限制为移动两帧。验证预览与原键分离、Esc、释放、通知、单次提交、撤销和重做。PMX、PMD 和三种权限模式见 [ui-selector08](../../build/modern/timeline-accessories-01a26bf5/ui-selector08/summary.json)。

## 宿主与兼容层

- [行发布](../../src/window/ui_panel_sweep.cpp)把按顺序逐次扫描 255 个槽的双循环改为[有界计数排序](../../src/window/timeline_rows.hpp)，保留同序号按槽递增。删除后先夹紧滚动位置，空列表保持 0。原生点击、框选和公开视图拒绝过期排序。Shift 起点按原对象及池身份重新定位，横向滚动保留原帧。重排前的旧格不得误选换来的附件。[修复前](../../build/modern/timeline-accessories-01a26bf5/order-red.log) 741 项中 13 项失败，补充槽 254、身份和选区检查后 752 项通过。
- [播放状态](../../include/mikumikustudio/app_layout.hpp)的两个数组都覆盖 255 槽。旧游标声明 55 槽，另 200 槽落入填充，x64 活动位的独立数组也只有 55 项。[宿主访问器](../../include/mikumikustudio/mmd_app.hpp)现使用完整数组。x64 的控件缓存、半透明和眨眼字段顺延 1 字节，后续纹理和根结构总长不变。[布局与运行测试](../../tests/legacy_root_memory_tests.cpp)覆盖最后一槽、相邻开关和空闲游标拒绝。
- [Facade](../../src/legacy_adapter/native_scene.cpp)查询正式函数表。[私有视图](../../src/plugins/legacy_timeline_projection.inc)从同一所有者线程的两次无消息分发读取中核对列表、对象集合、显示行和键归属。滚动、计数、200 行反查、当前槽、顺序、行选中和附件游标经 ABI 转换。未向插件暴露宿主指针。无服务的单元夹具另测旧布局。附件几何、完整轨道数据及其他旧投影仍有宿主内部取数路径待迁移。
- [后台读取](../../tests/plugins/legacy_scene_dispatch_tests.cpp)原用空列表强制滚动到 1，夹紧后该条件不成立。现在使用槽 2 和 254 并保持对象到插件卸载。修复前 `dispatch-05.log` 复现只改行标记时遗漏发布。现在同帧滚动、排序和改选各发布一次，空操作不重复发布，改选保留行修订。播放初始化与推进在游标或活动位改变时标记快照失效。后台回调仍只持有隔离副本。
- [移动历史](../../src/plugins/native_global_key_delete.cpp)原先为每条轨保存多份整池副本。四条全局轨加 27 条附件的 10000 槽池，按四份估算为 72160000 字节，超过 64 MiB 限额。现只对移键省略末尾连续零记录，保留所有非零记录、内部孔洞和原槽号。验证时仍检查省略区域。独立[压力夹具](../../tests/native_key_move_source_checks.inc)覆盖槽 9999、备用字节变化、冲突撤销和恢复，按下时计费 [19441194 字节](../../build/modern/timeline-accessories-01a26bf5/history-key-move-source-08.log)。未提高限额，密集非零池仍可能超出预算。计费值不代表进程内存峰值。

## 原版对照

[工程生成器](../../build/modern/timeline-accessories-01a26bf5/accessory_fixture.py)生成标准 PMM 0002 和自制三角形 X。27 个附件按三项一组轮转，前六行对应 2、0、1、5、3、4 号槽。每轨的三个键位于 0、4、7 加槽号各帧。两个宿主使用同一输入、参考头、原版 MMDLua 和[只读观察插件](../../build/modern/timeline-accessories-01a26bf5/reader.cpp)。原版 MMD 9.32 使用隐藏窗口，MMS 在非输入桌面运行。各目录保留摘要、退出状态与原始记录。

| 对照 | 结论 |
| --- | --- |
| [stock-rows 与 mms-rows5](../../build/modern/timeline-accessories-01a26bf5/comparison.json) | 40 对中 5 对所有原始字段一致。初始宽度或位置不同的步骤 0 至 2 单列。步骤 3 至 39 共 37 对业务字段一致，含活动拖动 15 对。比较完整命中表、200 个反查槽、所有附件的 81 个键及有效拖动记录。27 个附件的原版列表计数为 28。修复前 mms-rows 的五次预览停在 4 帧，修复后均到 6 帧并返回，包含滚出视区的成员 |
| [stock-swaps2 与 mms-swaps5](../../build/modern/timeline-accessories-01a26bf5/extra.json) | 步骤 3 至 25 的附件行、键、网格及活动列表一致。原版 7 次释放或名称点击记录到桌面指针，保留位置差异。按原帧比较的 CRT 排序复现 2、4、7、10 条同帧记录的实测顺序。名称点击依次选择槽 2、0、5。首次 stock-swaps 步骤 9 的系统指针及预览偏离，另行记录 |
| stock-late3 与 mms-late3 | 支持列表和播放更新的构建 `3dcafd13c3b7`，在最后补充只读下拉框属性之前。各 108 次异步采样。检查全部 27 条游标和活动标记，按相邻结束帧逐轨停止。原版出现 30 种组合，MMS 采到的 16 种均在原版集合中。无法据此判定同步时刻等价 |

用 `python compare.py mms-rows5` 从原始文件复算。首轮验收的宿主摘要前缀为 `57127c4f8712`。随后工作区的 Release 主程序更新为 `75e98818066f`，已按同一输入重跑两组，业务字段结论一致。两次的 Facade 均为 `e9b3887d0f26`。拖动列表仅在有效时读取，附件记录比较键槽、所有者槽和原帧。原版的未用字与释放后旧计数未复制。声明 `marquee_rect`、跨零、真实排序对话框、9.26、跨屏和替换面板的旧坐标写入仍待核对。

## 契约与验收范围

- 受影响目标的增量构建见 `build-core02.log`、`build-contracts03.log`、`build-final06.log`、`build-selector08.log` 和 `build-layout08.log`。覆盖宿主、MMDFacade、目录与骨骼动作探针、C 与 C++ 契约。工作区按服务名、类型及头文件依赖检查，未发现内置路径追踪、PhysX-MMS、PPF-Bone、MMV、MME-RE、DXFX12 对这张表的依赖。未发现独立同名的 MMV4MMS、MME-RE-Native 目录。未做全量构建。
- [定向 CTest](../../build/modern/timeline-accessories-01a26bf5/accept06.log) 16/16，[补充夹具](../../build/modern/timeline-accessories-01a26bf5/layout08.log) 2/2。旧 DLL 分发 [56/56](../../build/modern/timeline-accessories-01a26bf5/dispatch-07.log)，最后的选择器变更后[再测 12/12](../../build/modern/timeline-accessories-01a26bf5/dispatch-08.log)。七个历史专项见 `history-*-08.log`。
- 参考头第 1060、1786 至 1805、2763 行是 22 个独立的编译期断言。外部头直接参与编译。[布局夹具](../../tests/legacy_memory_layout_tests.cpp)验证键步长和标量，[附件夹具](../../tests/legacy_accessory_memory_checks.inc)核对本机成员和参考声明的每个相应操作数，并在两种隔离快照中验证值、路径末端、引用关系、源释放与写入隔离。仅这些断言本身按契约验收。附件键类型及 15 个字段、两个游标数组仍为部分实现，未用布局断言代替读写验收。
