# 开发入口

[架构与需求查询](../SKILL.md) · [功能进度](../abi/README.md) · [正式 SDK](../../sdk/mms/README.md)

| 工作 | 文档 |
| --- | --- |
| 查看管线缺陷、分平台 UI 与渲染设计、Windows 合入条件 | [管线审查与分平台构建设计](pipeline-and-platforms.md) |
| 在 Linux 运行 CPU、Vulkan 计算、离屏渲染与 Qt 编辑器 | [Linux 构建](linux-build.md) · [Vulkan 复用与性能验收](vulkan-reuse.md) |
| 设计可替换的脚本引擎或界面语言包 | [脚本桥与运行时](script-providers.md) · [小屏界面语言包](ui-language-packs.md) |
| 验证三端分区、快速预览和浮窗避让 | [小屏规范](../ui/compact-editor.md) · [离线原型](../ui/compact-editor.html) |
| 配置依赖并构建程序 | [仓库构建说明](../../README.md#从源码构建)、[最小构建档](../reference/minimal-build.md#构建) |
| 按固定 Win7 x64 基础配置构建 | [Win7 构建与验收边界](win7-build.md) · [运行库部署](../reference/win7-deployment.md) |
| 准备独立的 Windows ABI 候选 | [锁定依赖与构建前检查](windows-abi-build-readiness.md)、[组件与产品验收](windows-abi-candidate-checks.md) |
| 找到源码、产物与本地证据 | [工作区布局](workspace.md) |
| 选择适用的回归测试 | [测试与验收](testing.md) |
| 检查提交并生成完整、最小预发布包 | [整理预发布包](prerelease.md) |
| 测量顶点阶段或整帧耗时 | [帧基准](benchmarks.md) |
| 注册原生插件菜单 | [插件菜单接口](plugin-menus.md) |
| 开发 ABI 插件，注册工具栏或属性扩展行 | [插件 SDK](../../sdk/mms/README.md)、[C++17 界面注册](../../sdk/mms/cpp-ui.md)、[属性输入](../../sdk/mms/input.md) |
| 查物理步进、烧录和软体支持 | [执行顺序与并行边界](physics-execution.md) · [PMX 2.1](pmx21.md) · [求解器 SDK](../../sdk/mms/physics-backend.md) |
| 处理窗口缩放、面板输入与手势 | [视口保帧](viewport-resize-preview.md) · [Windows 手势](../abi/windows-gestures.md) · [自适应模板](../guides/cpp-adaptive-ui-template.md) |
| 找显示资源和界面参考 | [资源目录](../../res/README.md) · [MMV 曲线按钮](../ui/mmv-curve-launcher/README.md) · [按钮预览](../ui/mmv-curve-launcher/index.html) |
| 复查工作树、加载与缓存 | [构建隔离记录](abi-source-isolation.md) · [普通工程加载](../../tools/main_load_cache_regression.md) · [检查点中断证据](../../tools/cache_checkpoint_evidence.md) |
| 修改工程文件格式 | [PMM 扩展参考](../reference/pmm-extensions.md) |
| 更新文档 | [文档组织规则](documentation.md) |
| 查看代码与文档优化待办 | [代码与文档优化 Todolist](optimization-todolist.md) |

历史设计和验证按专题保存在[记录索引](../records/README.md)，包括原版核验、跨模块集成、缺陷审查与可选扩展接口。历史方案不自动表示当前已实现或已发布。
