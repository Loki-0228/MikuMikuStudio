# ABI 功能总览

[架构与需求查询](../SKILL.md) · [平台矩阵](../development/pipeline-and-platforms.md#三独立编译与发行矩阵) · [候选版验收](candidate-acceptance.md)

查范围先读[开发与验收目标](goal.md)。[需求清单](remaining.md)按 13 个父目标组织 44 项基础要求和补充项。用下表按父目标或子项编号定位功能页，再按完整 ID 查[执行顺序与优先级](execution-priorities.md)中的依赖和阻塞条件。

[日常可替代 main](main-parity.md#近期里程碑日常可替代-main)按完整操作验收。已开放功能的已知错误必须修复，试用条件查[候选版验收表](candidate-acceptance.md)。全部 ABI 需求继续保留，独立功能可并行推进。负帧登记、保存和跨零粘贴作为较低优先级扩展，每个阶段结束后重新评估全局优先级。

| 功能 | 父目标 | 子项前缀或编号 |
| --- | --- | --- |
| [main 功能同步与曲线问题](main-parity.md) | 补充项 | SYNC-01、UI-07 |
| [工程加载、保存与失败恢复](project.md) | ABI-00 | REC、SAVE |
| [编辑事务、共同历史与负帧](history.md) | ABI-02、ABI-03 | HIS、EDIT、ANI、SCN |
| [界面、布局、属性与刷新](ui.md) | ABI-05 | UI-01 至 UI-06 |
| [场景求值、骨骼、网格与材质](evaluation.md) | ABI-06 | EVAL |
| [背景图片、视频与音频](media.md) | ABI-04 | VID |
| [缓存、预算与来源恢复](cache.md) | ABI-11 | CACHE |
| [渲染、设备与图像资源](render.md) | ABI-08 | REN |
| [计算、物理、绑定与烘焙](compute.md) | ABI-07 | CMP、BAKE |
| [格式导入导出与数据扩展](formats.md) | ABI-09 | FMT、DATA、CFG |
| [旧 MME 与特效兼容](legacy.md) | ABI-10 | MME |
| [宿主、SDK、生命周期与验收](host.md) | ABI-01、ABI-12 | PLAT、DOC、VAL |

## 跨功能查询

| 问题 | 先查范围，再查对应证据 |
| --- | --- |
| 宿主服务是否已开放 | [SDK 服务表](../../sdk/mms/README.md#当前服务) · [宿主实现](../../src/plugins/manager.cpp) · [构建开关](../../cmake/plugin_abi.cmake) |
| Windows 手势与小屏操作 | [Windows 主窗口、曲线编辑器、面板与 HUD](windows-gestures.md) · [三端小屏手势](../ui/compact-editor.md#触控手势操作) |
| 翻译和脚本 | [当前本地化服务](localization.md) · [三端语言包设计](../development/ui-language-packs.md) · [脚本桥设计](../development/script-providers.md) |
| 原版 DLL、兼容投影和写回 | [映射目标](mmd-plugin-goal.md) · [真实插件](facade-original-plugins.md) · [分类证据](../records/legacy-plugins.md) |
| 原生来源、附件和绘制 | [来源路径](native-source-paths.md) · [父绑定编辑](accessory-attachment-edit.md) · [DX12 附件](dx12-accessory-prefix.md) |

## 接口与设计入口

- [正式 SDK 与示例](../../sdk/mms/README.md)
- [插件扩展架构](../PLUGIN_EXTENSION_ARCHITECTURE.md)
- [UI 呈现与刷新](../PLUGIN_UI_PRESENTATION.md)
- [场景与视口渲染](../PLUGIN_VIEWPORT_RENDERING.md)
- [数据格式扩展](../PLUGIN_DATA_EXTENSIONS.md)
- [原阶段状态表、验证记录与重现方法](../PLUGIN_ABI_IMPLEMENTATION.md#逐项状态)

## 阅读方式

先看功能页的「当前推进范围」，再查「相关专题」中的具体问题。「实现与验收依据」保留历史上下文，旧记录的通过结果不自动代表当前分支通过。既有 ABI 专题按主要功能归类，跨功能的综合审计与同步记录集中在宿主页。

## 维护方式

新结果更新所属功能页的当前范围与验收证据，不在总览顶部追加日期流水。跨功能问题在主要所属页完整说明，其他页链接引用。既有日期命名文件保留作原始证据，功能索引按专题名称组织；后续内容优先归并到功能页。
