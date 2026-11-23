# native_ui

MMS 仓库内的原创 C++17 布局模块。`native_ui::layout` 不包含 MMS、Win32 或图形设备类型，可以独立配置和构建。

当前实现 `Wrap` 和 `Arrange` 节点树：行、列、换行、自动列数网格、伸缩权重、最小和最大尺寸、间距、对齐及隐藏占位。输入为 DIP，不修改原始偏好。嵌套换行先测量实际高度再放置后续兄弟，防止重叠。一次排版内缓存自然高度并限制工作量。

MMS 工具栏已接入，工作区面板由原生容器管理。`native_ui::update` 按截止时间选取待处理的请求，同一截止时间的窗口轮流使用有限的刷新预算。它还支持请求合并、重入保护、代次过滤、失败和隐藏恢复。`native_ui::win32` 提供子窗口批量移动、实际坐标复核和回滚。绘制固定尺寸背景可用 `PanelBuffer::Begin`，需要连续缩放的面板可用 `BeginResizable` 复用位图容量，并在每次绘制时覆盖损伤区域。

两个独立示例项目位于 `examples/native_form` 和 `examples/viewport_host`。前者是原生参数表单，后者增加不依赖图形设备的模拟视口。它们在独立构建目录编译和隐藏自检通过；真实输入法、多 DPI 和视觉检查另行进行。

```powershell
cmake -S third_party/native_ui/examples/native_form -B build/native-form -A x64 -DCMAKE_SYSTEM_VERSION=10.0.19041.0 -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
cmake --build build/native-form --config Release
build/native-form/Release/native_form.exe --self-test
```

本库为 MMS 项目原创，适用[自适应 UI 模板许可](LICENSE)。允许免费再发布原版及修改版，并允许销售集成本库的产品。模板源码本身的分发和访问须免费。
