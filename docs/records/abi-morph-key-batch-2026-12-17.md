# 按槽提交已登记的表情键

2026-12-17 · MMS 扩展与旧插件兼容

## 从插件发出一次命令

范围编辑适用于按业务轨道改写动作，不能指定旧槽、复用位置和原始选择字节。新的[单一 1.0 契约](../../sdk/mms/pose.md)保留原有范围编辑入口。用 `readMorphKeys` 获取模型、工程代次、场景修订、帧、容量、池代次和每个可达槽。普通 DLL 在授权的 UI 命令中调用 `applyMorphKeys`，精确给出同一槽修改前后的全部公开字段。按模型和槽递增排列。只改选择不重置物理。失败、无变化或回调未处理均保留重做。

[Manager](../../src/plugins/manager_local_pose.inc)先验证权限并复制所有输入。[宿主](../../src/plugins/bone_key_batch_host.inc)复查读数头和来源，[每模型计划](../../src/plugins/morph_key_payload.inc)核对原始字节、前后链接和轨道归属。插入和删除均须显式申报。根槽不可移动，PMD 基底只读。计划仅沿可达链和改动槽读取，不复制整个空闲池。纯移帧沿用原生曲线重定时，重排和插删重新求值，保留偏离原求值的局部权重。发布前和重放时均检查[共享存储及链归属](../../src/plugins/morph_key_guard.inc)。不依赖插件在撤销重做时仍加载。

## 隔离视图

[普通旧插件菜单](../../src/plugins/legacy_scene_session.cpp)把冻结的原始模型归属和回调前后两条链送入[类型化转换](../../src/plugins/legacy_bone_key_projection.hpp)，再经 [Facade 隐藏命令](../../src/legacy_adapter/native_scene.cpp)和调用凭证转发。跨线程快照与临时拖动没有写权限。混合局部权重、骨骼或其他未知字段的写入整批拒绝。

原版头中 `MorphKeyFrame` 最后一个命名字段是单字节 `is_selected`。编译器可在整行赋值时复制余下三个填充字节。[第一次插入被拒](../../build/modern/morph-write-01a26bf5/dispatch-diagnose.log)时，槽 3 的变化包含隐式填充。现在只传递五个命名字段，单独修改填充的行仍拒绝。原生 ABI 的显式保留字段仍须清零。

## 定向证据

- [主要增量构建](../../build/modern/morph-write-01a26bf5/build-write02.log)、[面板增量构建](../../build/modern/morph-write-01a26bf5/build-selectors.log)和[最终构建](../../build/modern/morph-write-01a26bf5/build-padding2.log)覆盖宿主、Facade、公开服务和直接使用者。工作区其他插件未发现本表的直接依赖。未全量构建。
- [13 个契约测试](../../build/modern/morph-write-01a26bf5/ctest-verified.log)含 C 布局、截短表、来源及权限、[共享池、游标、原始选择与负帧历史](../../tests/legacy_morph_history_checks.inc)。[移动](../../build/modern/morph-write-01a26bf5/morph-key-move.log) 888 项、[删除和范围编辑](../../build/modern/morph-write-01a26bf5/morph-key-delete.log) 1096 项。
- [普通 DLL](../../build/modern/morph-write-01a26bf5/ui-final/summary.json)覆盖十组进程，包括 PMD 基底保护、两个模型同时改选、过期请求、保存重开和四种受限权限。[测试代码](../../tests/ui_morph_key_batch_checks.inc)直接比较公开读数。[原版姿态对照](../../build/modern/morph-write-01a26bf5/comparison-final.json)覆盖 33 个观测点，另核验 38 次每次 9 条已登记表情行。[选择对照](../../build/modern/morph-write-01a26bf5/member-comparison.json)覆盖 13 次操作。
- [25 组免清单分发](../../build/legacy-scene-dispatch-thh5rhkm/summary.json)包含[普通模型回调](../../build/legacy-scene-dispatch-thh5rhkm/ordinary-pose/result.log)。插入、改值、改选、跨邻键重排、删除、换轨复用空槽各一次。另有 11 种拒绝或未处理的回调，验证原值、历史和修订不变。每次重新取得私有视图，仅核对同模型同容量的地址。重播覆盖卸载后场景。
- [五个工程的归档对照](../../build/modern/morph-write-01a26bf5/classic-8-14.json)复用 MMD 9.32 原版数据及原版 MMDLua。MMS 在非输入桌面重放 127 次，和上一构建相比 21 个字段全部不变。与原版槽 7 的前驱、后继和权重全部相同。21 个字段全部相同的有 70 次，24 次选择差异中 4 次同时存在预览帧差异。[复核脚本](../../build/modern/morph-write-01a26bf5/verify.py)另以七种错误输入验证对照检查。

以上原版证据仅覆盖文件和只读操作。未向原版发送相同的写入命令。原版等效写入、混合姿态与登记键、旧坐标下折叠及滚动的选区、游标读回、跨扩容存续和换模均待继续核验。七条声明保留部分实现。另见[面板滚轮回归](abi-slider-pairs-2026-12-16.md)。
