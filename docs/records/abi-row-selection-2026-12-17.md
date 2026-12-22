# 时间轴全局行与附件行联合选择

2026 年 12 月 17 日。替换面板原先能从 `mms.timeline` 读四个标志和附件轨道，但不能用一次普通插件命令切换附件、保留另一行的选择和范围锚点。关键帧的选区与行名选择可以独立变化。这个场景属于 UI-04、UI-07 和 ABI-05。

## 公开入口

[选择服务 1.0](../../sdk/mms/selection.md#全局行与附件行选择)在同一张表末尾增加 `readRows` 和 `applyRows`。x64 表长 168 字节，保留其余入口偏移。[C 布局断言](../../tests/ui_catalog_c_layout.c)、[C++ 断言](../../sdk/mms/include/mms/selection.h)及 [Facade 客户端](../../src/legacy_adapter/native_scene.cpp)使用完整表，拒绝短表与缺函数的服务。查询和通知使用成员读取或编辑权限，写入还要有直接命令权限。

- 用 `readAccessoryTracks` 发现附件及完整顺序。用 `readRows` 获取工程代次、场景修订、行修订、选择修订、模式、全局标志、锚点、活动附件、已选附件身份。活动附件可以没有选中标记。业务身份不依赖槽号。
- [命令入口](../../src/plugins/ui_selection_commands.hpp)验证结构、输入输出区间、类型和重复目标。一次只暂存一个选择命令，提交前的重读仍返回旧值。插件可在调用返回后立即覆盖其输入。命令错误、权限撤销或项目失效时不发布。
- [提供端](../../src/plugins/row_selection_host.inc)在准备和提交时核对轨道拥有者、顺序、对象代次、原始标记、锚点和活动项。先处理可能分派消息的编辑框查询，再校验，最后才更新。范围使用完整顺序，视口滚动后不把旧锚套到另一附件。选择不改变关键帧、场景修订与撤销。面板更新使用输入保护和行标签重绘。
- [原生行名入口](../../src/window/ui_editor_click.cpp)先验证整段目标再改变选择。空行、过期映射及无效锚点不会清掉旧选区。模式变化时不复用另一模式的锚点。组合框独选附件时撤销旧行名锚点。原生滚动和重排按同一拥有者重新定位。
- [事件 20](../../sdk/mms/selection-events.md#全局行与附件行变化)首次给出稳定结果，之后按选择语义合并。没有监听时不为事件构建选择明细。不因滚动导致的修订变化单独通知。滚动使锚点消失时会通知。行名与关键帧、模型成员有独立监听和投递状态。后台使用已发布的隔离副本。

## 定向验收

首轮 MMDLua 对照将主程序固定为 SHA-256 前缀 `5e78a328a863`。共享 Release 在验收期间重新链接。对新构建 `57b7f7190598` 使用相同的 Facade 和原版归档[另跑六组操作](../../build/modern/row-selection-01a26bf5-release/rows.json)，四个行标志仍为 111/111。同一批参考样本只计一次。

普通 DLL 的[14 个场景](../../build/modern/row-selection-01a26bf5/ui-confirm/summary.json)分别记录进程退出码、桌面身份、宿主和插件哈希。覆盖两种工作区策略与四个权限组合。独立的[骨骼和表情读回](../../build/modern/row-selection-01a26bf5/comparison-confirm.json)匹配 33 项，[框选](../../build/modern/row-selection-01a26bf5/marquee-confirm.json)匹配 15 项。原版重复观察中第 3、8、24、30 步不稳定，未算入匹配项。

[增量构建](../../build/modern/row-selection-01a26bf5/build-host.log)覆盖宿主、[Facade 和 SDK](../../build/modern/row-selection-01a26bf5/build-sdk.log)、骨骼与普通 UI 探针、事件和原生显示组。[后续构建](../../build/modern/row-selection-01a26bf5/build-edges-retry.log)使用目标名 `mms_plugin_edit_probe`。早期构建在提供端文件尚未生成时找不到它，后续以已成功重编的 core 和链接结果为准。[引用扫描](../../build/modern/row-selection-01a26bf5/consumers.json)只在工作区 Facade 和测试插件中找到该 SDK 头或服务名的直接消费方。当前工作区无独立的 MME-RE-Native 目录。

| 检查 | 结果与限制 |
| --- | --- |
| [14 项 CTest](../../build/modern/row-selection-01a26bf5/ctest-final.log) | SDK、布局、显示组、事件权限与生命周期、场景读取、Facade 与隔离视图通过。另见 [UI 目录](../../build/modern/row-selection-01a26bf5/private-authority.log)的 44 例、26,311 项检查，含读取中撤权、错误身份、发布时撤权和取消。 |
| [普通 DLL](../../tests/plugins/ui_rows_probe.inc)和[宿主断言](../../tests/ui_row_selection_checks.inc) | [直接命令、对象身份及权限](../../build/modern/row-selection-01a26bf5/ui-confirm.log)覆盖单选、翻转、替换和追加范围、失效、短缓冲区、取消、模型模式、事件隔离与停用。首次用例的附件输入框禁用，改走编辑器导入并在每次导入后完成 UI 发布。真实编辑框用 `EM_REPLACESEL` 形成草稿，切换被拒绝，焦点和文本不变。未单独归因于导入入口或发布时间。 |
| [后台读回](../../build/modern/row-selection-01a26bf5/worker-green.log) | 四个非输入桌面用例覆盖后台读取、选区、仅改行和框选。 |
| [滚轮专项](../../build/modern/row-selection-01a26bf5/slider-current.log) | PMX、PMD 各 14 个参数控件，共 224 次参数滚轮、32 次滚动条直收滚轮和 4 次松手恢复。原点转发每个宿主一次。保留拖动和键盘操作。使用合成消息，实体滚轮、触控板和跨屏 DPI 待验。 |
| [原版对照](../../build/modern/row-selection-01a26bf5/rows.json) | 固定本轮 Release 和 Facade，重新执行 MMDLua、附件和模型操作。与 MMD 9.32 归档比对，四个全局布尔值 111/111 一致。样本边界见[全局行记录](abi-global-rows-2026-12-17.md)。 |

[汇总校验](../../build/modern/row-selection-01a26bf5/verify.log)按构建哈希和断言复核。原版 Ctrl、Shift、混合模型的 12 处行布局差异及旧坐标解析尚未收口。普通插件的联合命令属于 MMS 扩展。本轮不开放旧插件写回，不上调参考头条目的完成度。
