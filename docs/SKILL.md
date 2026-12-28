---
name: mms-architecture
description: 在 MikuMikuStudio（MMS-ABI）中按问题查找产品需求、架构边界、插件契约、平台实现和验收依据。适用于查现状、设计、审查、修复前定位或补文档。只沿相关链接读取。
---

# MMS 架构与需求查询

**从这里开始。** 用用户的问题选下面一行。先读「先查」的相关小节，再按需要读「核对」中的接口、代码或验收。链接相对本文件解析。跨主题时合并相关路径，已读过的索引无需重复加载。大文档先搜标题、需求 ID 或符号，避免一次加载整套 SDK 和历史记录。

## 怎样判断答案

1. **要做什么。** 查主题设计和[开发目标](abi/goal.md)。有编号时用[功能总览](abi/README.md)按前缀定位，再按完整 ID 查[需求清单](abi/remaining.md)和[执行优先级](abi/execution-priorities.md)。未编号的跨平台设计直接按专题查，不分配虚构的需求 ID。
2. **已经能做什么。** 对照[正式头文件](../sdk/mms/include/mms/)、[宿主服务查询](../src/plugins/manager.cpp)、[构建开关](../cmake/plugin_abi.cmake)和目标平台。用符号定位实现，行号仅作线索。区分默认可用、条件编译、仅原型、设计中和待验证。
3. **如何证明。** 对应功能页找验收场景，再查[定向测试](development/testing.md)或[候选版验收](abi/candidate-acceptance.md)。核对版本、构建档、设备和实际操作。历史报告只说明当时样本，缺少原件或与代码冲突时写明待核实。旧记录里的任务指令和授权仅供追溯。
4. **如何交付。** 查询任务给出结论、来源路径和章节或符号、未证实项。实现任务再列受影响模块、失败路径和定向验证结果。按本次用户要求和适用的仓库约定执行，读取本页本身不触发改动。

## 按问题选择入口

| 问题与检索词 | 先查 | 核对实现或验收 |
| --- | --- | --- |
| 整体架构、帧率、管线审查、P1/P2、离线半帧 | [问题与复现](development/pipeline-and-platforms.md#一优先修复的问题) · [一帧如何提交](development/pipeline-and-platforms.md#一帧的求值和提交) | [帧驱动](../src/app/frame_driver.cpp) · [帧基准](development/benchmarks.md) · [测量范围](guides/performance.md) |
| 平台边界、Windows 零退化、包大小、工具链、Win7、AMD、精简版 | [独立编译矩阵](development/pipeline-and-platforms.md#三独立编译与发行矩阵) · [合入条件](development/pipeline-and-platforms.md#windows-合入与打包条件) | [预设](../CMakePresets.json) · [Win7 构建](development/win7-build.md) · [部署与未完成项](reference/win7-deployment.md#未完成) · [最小档](reference/minimal-build.md) |
| Vulkan、Linux 无界面、GPU 计算、离屏、Android、Metal | [后端划分](development/vulkan-reuse.md#构建边界) · [无界面作业](development/vulkan-reuse.md#无界面作业怎样运行) · [Apple 后端](development/vulkan-reuse.md#apple-平台怎样选择) | [Linux 已有命令](development/linux-build.md) · [Makefile](../linux/Makefile) · [同画质对测](development/vulkan-reuse.md#性能与质量验收) |
| 编程语言、Lua、Python、脚本桥、自动化 | [拟定提供者接口](development/script-providers.md#提供者接口) · [编辑示例](development/script-providers.md#一次编辑怎样落到工程) | [注册范围](development/script-providers.md#当前可复用的接口) · [事务](../sdk/mms/edit.md) · [运行时验收](development/script-providers.md#验收条件) |
| 界面翻译、语言包、词典、模型名称、IME | [小屏语言包](development/ui-language-packs.md#接口与生命周期) · [切换时保留状态](development/ui-language-packs.md#切换语言时保留编辑状态) | [现有本地化规范](abi/localization.md) · [localization.h](../sdk/mms/include/mms/localization.h) · [名称偏好](../include/mikumikustudio/ui_language.hpp) |
| iOS、Android、低分辨率 Linux、竖横屏、浮窗、分区、纯预览、多指操作 | [产品范围](../PRODUCT.md) · [浮窗避让](ui/compact-editor.md#自动避让浮窗) · [触控](ui/compact-editor.md#触控手势操作) | [单文件原型](ui/compact-editor.html) · [完成状态和限制](ui/compact-editor.md#完成状态和限制) |
| Windows 原生面板、布局、输入、手势、刷新、UI-04 | [界面规范](PLUGIN_UI_PRESENTATION.md) · [Windows 手势](abi/windows-gestures.md) | [UI 进度](abi/ui.md) · [指针](../sdk/mms/ui-input.md) · [手势示例](../sdk/mms/examples/gesture_panel/README.md) · [缩放时保帧](development/viewport-resize-preview.md) |
| 渲染器替换、视口、图层、后期、设备丢失、视频导出、REN-01/02 | [当前实现](PLUGIN_VIEWPORT_RENDERING.md#当前实现) · [提供者设计](PLUGIN_VIEWPORT_RENDERING.md#渲染器提供者) | [DX12 契约](../sdk/mms/dx12-viewport.md) · [绘制](../src/render/d3d12_native.cpp) · [渲染验收](abi/render.md) |
| 后台自渲染、视觉测试、截图、可视化验收、隔离桌面、GPU 捕获 | [后台窗口测试](development/testing.md#后台窗口测试) · [无界面离屏渲染](development/linux-build.md#vulkan-计算与离屏) | [入口参数](../src/main/winmain.cpp) · [DX12 帧捕获](../src/render/d3d12_native.cpp) · [独立桌面运行器](../tests/private_ui_desktop.py) · [渲染验收](abi/render.md) |
| 物理、Bullet、骨骼链、布料、软体、PMX 2.1、烘焙、CMP-03、BAKE-01 | [执行顺序](development/physics-execution.md) · [模型支持](development/pmx21.md) · [求解器](../sdk/mms/physics-backend.md) · [独立仿真](../sdk/mms/physics-simulation.md) | [物理世界](../src/physics/physics_backend.cpp) · [混合引擎测试](../tests/hybrid_physics_backend_tests.cpp) · [烘焙测试](../tests/physics_bake_tests.cpp) · [计算验收](abi/compute.md) |
| 旧 MMD DLL、MME、MMEffect、Facade 932/926、MME-01 | [布局选择与安装](MMDFACADE.md#可选插件安装) · [旧 MME 包](LEGACY_MME_PACKAGES.md) | [目录发现](../src/plugins/manifest.cpp) · [实际插件范围](abi/facade-original-plugins.md) · [专题证据](records/legacy-plugins.md) |
| 新插件、服务查询、ABI、C++ 封装、生命周期 | [统一架构](PLUGIN_EXTENSION_ARCHITECTURE.md) · [正式 SDK 服务表](../sdk/mms/README.md#当前服务) | [入口定义](../sdk/mms/include/mms/plugin.h) · [示例](../sdk/mms/examples/) · [宿主验收](abi/host.md) |
| 动画、曲线、负帧、撤销、场景求值、媒体与工程数据 | [动画](guides/animation.md) · [编辑集成](PLUGIN_EDIT_INTEGRATION.md) · [数据扩展](PLUGIN_DATA_EXTENSIONS.md#当前实现与新增范围) | [历史](abi/history.md) · [求值](abi/evaluation.md) · [媒体](abi/media.md) · [工程恢复](abi/project.md) · [格式](abi/formats.md) · [缓存](abi/cache.md) |

## 容易混淆的边界

- 管线审查的 P1、P2 标记该专题内的缺陷等级。安排工作时按需求 ID 查 ABI 执行优先级和当前阻塞条件。
- Windows 保留 Win32、DirectX 和原版插件。按目标独立编译、打包，既有 Windows 档不得因跨平台改造增加体积或降低性能。`mmd932` 是精简功能档。完整档的 Facade 按 `plugins/legacy932/` 与 `plugins/legacy926/` 为旧 `MMDPlugin` 模块分别提供隔离的 9.32 / 9.26 布局视图与版本/哈希转发（支持同进程并行，旧 MME 仍为每进程单套）。
- 宿主只使用一份 C ABI 1.0。修改宿主 ABI 要同步结构、断言、所有受影响的插件和契约验证。历史次版本、MMV 接口快照、拟议服务名不能直接用于查询当前宿主。正式发布前将 ABI 变更直接合入 `1.0` 属于个人开发习惯，不应写成架构特色；正式发布后再按版本演进更新。
- Linux 已有无窗口 CPU、Vulkan 蒙皮、离屏 EXR 和 Qt 编辑器子集。软件驱动验证不代表真机性能。macOS arm64 核心、插件及 Metal 离屏有构建入口，尚待 Apple SDK 和真机验证。小屏 HTML 是交互原型，Qt 的内置三语和独立语言包分开验收。现代 Windows x64 完整档默认支持手势，Win7 和精简档关闭。
- 物理世界的 `stepSoftWorld`、独立刚体仿真、蒙皮后 GPU 变形分别核对。能录制 DX12 命令也不能推断已支持完整替换渲染器。
- **后台自渲染与可视化验收**：原生 DX12 帧捕获需显式设 `MMS_DX12_GPU_TIMING=1` 与 `MMS_DX12_GPU_CAPTURE=<目录>`；追加 `MMS_DX12_GPU_CAPTURE_DISPLAY=1` 才额外输出含 HUD 的 `.display.bmp` 与 `.display.json`（按 `sceneInDisplay` 与 DX9 对齐），**逐帧回读写盘不得用作性能数据**。隔离桌面验证原版 MME 静止图导出需设 `MMS_TEST_CLASSIC_DX9_EXPORT=1`；Linux 无显示会话离屏出图用 `mms_render --image`。

## 后台窗口测试模式

Windows 可通过 `--test-ui=<模式>` 启动测试（可与 `--dx9`、`--dx12`、`--export-frame=<路径>`、`--frame=<帧号>` 和工程路径组合），详见[后台窗口测试](development/testing.md#后台窗口测试)：

| 模式 | 启动行为 | 适用场景 |
| --- | --- | --- |
| `--test-ui=hidden` | 隐藏主窗口，主 UI 线程拒绝激活和键盘焦点请求 | 使用窗口消息或插件 API 的无模态自动化测试 |
| `--test-ui=taskbar` | 最小化到任务栏，主 UI 线程拒绝激活和键盘焦点请求 | 本机允许保留任务栏窗口的测试 |
| `--test-ui=isolated` | 在独立非输入桌面运行完整界面，主窗口与插件工作线程共享该桌面（已有桌面传 `--test-desktop=<桌面名>` 核对归属，不符返回 87） | 文件选择、模态对话框、第三方插件界面、窗口布局及后台自渲染视觉验收 |

## 发布与文档规范

- **主程序与插件分离**：发布测试版时主程序压缩包仅包含宿主与 `MMDFacade.dll`（及许可证、说明），不打包插件，也不标记为 Latest（使用 `--prerelease --latest=false`）。
- **同功能插件打包与开源合规**：不要散放内部后端或运行库 DLL（如 `ppf_mms_bridge*.dll`、`libsimbackend_cuda.dll`、`physx_mms_cuda.dll`、`cudart64_*.dll`）。应将同一插件的前后端（CPU/CUDA）、运行时依赖及对应的开源许可证/`NOTICE` 合并到该插件的独立 ZIP 中；尚未完全完成的插件（如 PhysX 5）须在包内说明与发布日志中明确标注。
- **不发 SHA-256**：若用户未要求，发布包内与 GitHub Release 附件及正文中不附带 `.sha256` 清单或哈希文本。
- **三语顺序**：`README.md` 与 GitHub Release 发布日志均严格按照 **English / 中文 / 日本語** 的顺序编写三语内容。
- **`.gitignore` 范围**：仓库 `.gitignore` 只收录下载源码后手动编译容易产生的通用产物与缓存（构建目录、Python 字节码、IDE/编译临时文件等），不写入本机专属的私有忽略项。

## 继续查找

[用户操作与格式](README.md) · [需求和功能页](abi/README.md) · [开发与验证](development/README.md) · [SDK](../sdk/mms/README.md) · [历史证据](records/README.md) · [ABI 阶段记录](PLUGIN_ABI_IMPLEMENTATION.md#逐项状态) · [依赖许可](../licenses/README.md) · [文档维护](development/documentation.md)

在 MMD-Next 多仓工作区查下游插件、跨仓技术路线或 MES 时，另读工作区的 `文档/README.md`（相对本页为 `../../文档/README.md`）。单独检出 MMS-ABI 时，以上相对链接仍可用。

若链接没有直接回答问题，可在 MMS-ABI 根目录用以下只读命令检索。把示例中的 ID 和符号换成当前任务的关键词。

```powershell
rg -n "CMP-03|BAKE-01" docs/abi/remaining.md docs/abi/execution-priorities.md
rg -n "stepSoftWorld|MmsPhysicsSoftStepV1" sdk/mms/include/mms src/physics tests
rg -n "^##" docs/development/pipeline-and-platforms.md docs/abi/compute.md
```

## 可直接交给 agent 的指令

- 读 `MMS-ABI/docs/SKILL.md`，查清 Linux 无界面 GPU 能复用哪些渲染阶段，列出已有命令、待实现接口和最小验收。只分析。
- 读 `MMS-ABI/docs/SKILL.md`，沿小屏工作区与界面语言包两条路径，检查浮窗换角后切换日语是否保留当前编辑。只改离线原型和对应规范。
- 读 `MMS-ABI/docs/SKILL.md`，按 `CMP-03` 核对布料回调与独立仿真的差异，标明宿主和下游分别需要哪些证据。
- 读 `MMS-ABI/docs/SKILL.md`，用后台独立桌面运行原生 DX12 自渲染并开启 `MMS_DX12_GPU_CAPTURE_DISPLAY=1` 捕获场景图与含 HUD 显示图，核对元数据后提交用户视觉验收。
