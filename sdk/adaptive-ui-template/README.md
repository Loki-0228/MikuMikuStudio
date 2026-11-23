# C++ 原生自适应 UI 模板

本包提取 MMS 仓库的原创 `native_ui` 源码，并提供可独立编译的 Win32 示例。模板不依赖 MMS 主程序、插件运行时或图形设备。

## 编译示例

开发环境为 Windows、Visual Studio 2022 的「使用 C++ 的桌面开发」、MSVC v143、Windows SDK 10.0.19041.0 和 CMake 3.21 或更新版本。配置时选择 x64。示例按 C++17 编译，Release 静态链接 MSVC 运行库。

在解压后的根目录运行：

```powershell
cmake -S . -B out -G "Visual Studio 17 2022" -A x64 "-DCMAKE_SYSTEM_VERSION=10.0.19041.0" "-DCMAKE_TRY_COMPILE_CONFIGURATION=Release"
cmake --build out --config Release --parallel 4
```

默认构建的应用是 `adaptive_workspace.exe`。需要两个原始示例时配置 `-DMMS_UI_BUILD_EXAMPLES=ON`。开发或验收时执行以下命令，构建全部示例并运行四项测试。

```powershell
cmake -S . -B out -DBUILD_TESTING=ON
cmake --build out --config Release --parallel 4
ctest --test-dir out -C Release --output-on-failure
```

`layout_checks` 检查布局和刷新调度。三个窗口自检覆盖视口避让、字段提交及校验、隐藏控件的焦点、纵向滚动、局部绘制和复制失败时的直接绘制。

启动 `out/Release/adaptive_workspace.exe`。缩小窗口宽度后，命令按钮换行，参数区域从两列变为一列，预览区域跟随剩余空间变化。Tab 切换原生控件焦点，编辑框保留系统输入法行为。该示例使用系统 DPI，在启动时把 DIP 转换为像素；没有实现跨不同 DPI 屏幕时的动态字体与窗口缩放。

`native_form.exe` 和 `viewport_host.exe` 保留仓库已有独立示例。也可以分别把 `third_party/native_ui/examples/native_form` 或 `third_party/native_ui/examples/viewport_host` 作为 CMake 源目录构建；这两个原始示例沿用自身的编译选项。

## 修改模板

编辑 `examples/workspace.cpp`：

1. 在 `Workspace::Create` 中用 `RegisterCommand` 添加命令 ID、标签和回调。
2. 用 `Control` 创建原生控件。控件的字符串 ID 与布局叶节点 ID 保持一致。
3. 在 `Workspace::LayoutTree` 中添加节点，声明最小尺寸、首选尺寸、分组与换行方式。设置 `visible` 决定控件显隐，设置 `preserveHidden` 决定隐藏时是否保留空间。
4. 在回调中更新业务数据，再请求需要的区域重绘。

`RegisterCommand` 是本示例的进程内 C++ 注册表，按钮通过 `WM_COMMAND` 调用同一回调。它不表示宿主已经开放 MMS 插件 ABI 中的全部 UI 服务。把模板改为 MMS 插件时，仍须查询实际服务与挂载能力，遵循宿主线程和生命周期规则。

`Workspace::Layout` 响应 `WM_SIZE`，将剩余高度分配给预览区。内容高于窗口时按滚动条占用后的宽度重新排版。用户可以滚动到末尾，Tab 切换到的控件也会滚入可见区。窗口位置使用父窗口客户区像素，布局树使用 DIP。

要接入实际渲染器，在预览位置创建自己的子窗口，使用同一布局结果更新它。当前深色区域只是 GDI 占位；原始 `viewport_host` 也只是模拟视口，不包含场景、物理、相机或 GPU 渲染服务。

## API 参考

完整声明位于 `third_party/native_ui/include/native_ui`。

| API | 当前能力 |
| --- | --- |
| `Wrap(items, width, gap, padding)` | 根据宽度换行；隐藏项不占位。 |
| `Node`、`Hints`、`Arrange(root, available)` | 行、列、换行、自动列网格、最小与首选尺寸、最大尺寸、伸缩、间距、对齐及隐藏占位。尺寸单位为 DIP，原始偏好不修改。 |
| `ApplyWindows(moves)` | UI 线程按父窗口批量移动原生子窗口，复核实际矩形；失败后尝试恢复。调用方须检查返回值。 |
| `PanelBuffer::Begin`、`BeginResizable`、`Copy` | `Begin` 提供精确尺寸位图。`BeginResizable` 复用预留容量，适合连续调整大小。每次绘制覆盖损伤区域，`Copy` 失败时直接向目标 DC 绘制同一区域。 |
| `UpdateCoordinator` | 单 UI 线程请求合并、截止时间、代次检查、隐藏恢复与递归执行保护；不提供跨线程安全。 |

`UpdateCoordinator` 的脏标记只表达调用方要处理的工作。示例里的 `RenderDirty` 计数不代表库内有渲染器。持续动画、异步任务、主题、布局持久化、菜单溢出与自动快捷键注册没有在此模板中实现。

## 运行基线

根工程设置 `_WIN32_WINNT=0x0601`、`WINVER=0x0601` 和 PE 子系统 6.01。模板只用 CPU、Win32 和 GDI，不依赖 CUDA、NVAPI、AVX2、DirectComposition 或某个显卡厂商。系统 DPI 调用 `SetProcessDPIAware` 在 Win7 上可用，没有静态导入新系统 DPI 接口。

运行目标为 Win7 SP1 x64，并保留 CPU 和 AMD 兼容要求。设置目标宏、静态运行库或检查导入表不能替代目标系统验收。此包未完成 Win7 SP1 x64 和 AMD 真机验收，也没有把构建机上的检查写成这些硬件的通过结论。

## 来源与许可

源码快照、文件哈希和打包脚本 SHA256 见 `MANIFEST.json`。模板及其原创布局库允许免费修改和再发布，允许销售用模板制作的应用和插件，禁止直接用模板源码本身盈利。完整条款随源码包保存在 `LICENSE`，在 MMS 仓库中见 `third_party/native_ui/LICENSE`。
