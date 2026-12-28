# MMS 插件 SDK

[架构与需求查询](../../docs/SKILL.md) · [当前服务](#当前服务) · [编译示例](#编译示例) · [验证](#验证)

| 专题 | 按接口查找 |
| --- | --- |
| 渲染与图像 | [渲染回调](render.md) · [图像面板](image-panel.md) · [D3D9 验证上下文](dx9-validation-context.md) · [DX12 视口](dx12-viewport.md) · [模型定位箭头与实时 HUD（DX12 路径及通用接口提案）](../../docs/abi/viewport-hud.md) |
| DX12 资源与导出 | [材质](dx12-material.md) · [默认采样器](dx12-sampler-defaults.md) · [深度交接](dx12-depth-transfer.md) · [静帧导出历史](dx12-export-history.md) · [网格导出](mesh-export.md) |
| 输入与手势 | [指针输入](ui-input.md) · [HUD 交互与模型拾取](ui-hud.md) · [Windows 手势](../../docs/abi/windows-gestures.md) · [示例面板](examples/gesture_panel/README.md) |
| 计算与仿真 | [求解器与软体步进](physics-backend.md) · [独立刚体仿真](physics-simulation.md) · [MMV4MMS 旧接口快照](../mmv4mms/README.md) |
| 旧版兼容 | [MMDFacade 与旧版 MMD 插件兼容性说明](legacy-facade.md)（9.26 / 9.32 双布局目录隔离、写回仲裁与共存注意） |

可以使用本 SDK 制作、发布和销售 MMS-ABI 插件。随插件分发 SDK 接口或封装，以及使用其他插件或素材时的商用条件，见[本体许可](../../LICENSE)。

本 SDK 只使用 C ABI 1.0。宿主向插件传递 `MmsHostV1`。原生插件不链接宿主 EXE 或旧插件桥。所有服务只查询当前完整表，传入 `major=1` 和 `minor=0`，清单中的 `minMinor` 固定为 0。其他专题页的历史编号不能用作查询参数。

Windows 完整宿主面向 x64。公共入口、CPU 变形表和物理表可在 64 位 Linux 原生编译，调用约定随目标确定。[独立加载器](../../docs/development/linux-build.md#原生求解器模块)已实测同源码编译的 DLL 与 SO。桌面与设备服务各自依赖对应平台。只使用 CPU 变形时包含 `<mms/compute_deformer.h>`。访问 DX12 帧和资源时使用 `<mms/dx12_deformer.h>`，它同时包含公共表。

Windows 档保持 Win32 与 DirectX，旧 MMD 插件通过 [MMDFacade（支持 9.32 / 9.26 按目录隔离并行）](legacy-facade.md) 运行；旧 MME 仍为每进程单套。Linux 与 macOS 原生桌面插件仍在[分平台设计](../../docs/development/pipeline-and-platforms.md)阶段。

[脚本桥](../../docs/development/script-providers.md)和[小屏界面语言包](../../docs/development/ui-language-packs.md)是独立设计。前者由可选插件承载，后者参考现有 [mms.localization](include/mms/localization.h) 语义。拟定接口不在当前宿主服务表中。

[组件几何与坐标转换](ui-geometry.md)说明如何通过 `mms.ui.geometry` 获取当前组件的客户区位置，在局部 DIP、客户区 DIP 和客户区像素间转换，处理重排、隐藏和工程切换。

[组件输入和指针捕获](ui-input.md)给出 `mms.ui.input` 的区域注册、事件放行、捕获、局部坐标和失效取消示例。

[触屏、笔和触控板](ui-input.md#触屏笔和触控板)介绍现代 Windows x64 完整档自有面板的 `mms.ui.gesture` 1.0，配有[面板手势回归示例](examples/gesture_panel/README.md)。[原生曲线编辑器](../../docs/guides/animation-curves.md#移动和缩放视野)直接处理双指导航，正式版不部署示例 DLL。主视口与自有透明窗口使用 [`mms.ui.hud` 1.0](ui-hud.md) 接收鼠标和手势。主视口的 `pick` 可只读查询模型身份、命中三角形和顶点投影。

[编辑器鼠标采样](ui-input.md#编辑器鼠标采样)说明如何通过 `mms.ui.pointer` 同时读取保留位置和拖动基准。

使用自建 Win32 控件的插件可包含 [win32_trackbar.hpp](include/mms/win32_trackbar.hpp)，在控件所属线程对参数滑块调用 `mms::win32::GuardTrackbarWheel(slider)`，对可能保留焦点的选择框调用 `mms::win32::GuardTrackbarSelector(combo)`。独立工具窗口里的选择框也需要绑定。两者返回是否绑定成功。控件销毁时会移除子类过程，插件卸载前须销毁自己的控件。

同一宿主的原生滑块正在拖动，或选择框的直接父窗口正在捕获鼠标时，已绑定的选择框不会跟着滚轮切换。后者包括主窗口为[插件自绘面板](ui-input.md)捕获的手势。释放捕获后恢复选择框的普通滚轮操作。 同线程的工具浮窗覆盖底层控件或在窗外继续捕获时，底层已绑定的收起选择框保持原选项。展开的列表仍由自身处理。

可滚动面板若自己处理纵向滚轮，两处都传第二个参数 `true`。面板收到 `WM_MOUSEWHEEL` 时，可用 `mms::win32::HasTrackbarCapture(panel)` 和 `mms::win32::WheelTargetsPanel(panel, lParam)` 检查是否正在拖动原生滑块、指针是否落在本面板范围内，以及是否有同线程的其他面板滑块遮挡。处理面板自身的 `WM_HSCROLL` 和 `WM_VSCROLL` 时，只接受 `lParam == 0` 的消息。带控件句柄的通知交给对应子控件的处理逻辑。

当面板启用 `WS_VSCROLL` 时，绑定了第二个参数 `true` 的收起选择框只有在指针位于自身范围内时才通过滚轮切换选项。滑块随滚动移出指针后，留在页面上的纵向滚轮仍交给面板。横向滚轮及面板范围外的滚轮不会改动这个选择框。

[组件绘制层与拖动预览](ui-paint.md)说明 `mms.ui.paint` 如何按同一目标和几何修订绘制、裁剪、覆盖和清除图形，以及如何在指针回调中显示临时预览。

[工作区画布接管](ui-workspace.md)介绍 `mms.ui.workspace` 1.0。普通插件可用自己的曲线布局独占画布绘制与命中，沿用宿主参数草稿、取消与撤销。其他插件可用 `mms.ui.canvas.geometry` 1.0 只读定位当前帧发布的手柄。

[时间轴坐标与轨道身份](ui-timeline.md)说明 `mms.ui.timeline` 如何在局部点和帧、可视行之间双向转换，并在滚动或重排时取消过期预览。

[时间轴选区](selection.md)介绍 `mms.selection` 1.0 的[按模型读取编辑标记](selection.md#按模型读取编辑标记)、[未注册的骨骼编辑](selection.md#读取未注册的骨骼编辑)、[模型列表选择](selection.md#模型列表选择)、完整关键帧选区读回、替换、增减、清空，以及在同一次按下中选中并移动。

[局部姿态、播放状态与关键帧](pose.md)介绍如何用 `mms.pose` 读取骨骼、表情、显示与 IK 配置的登记键及播放状态。显示键带有 IK 开关和外部父绑定索引对。插件可以精确读取未注册位移和原始四元数，也可以通过一条命令组合修改多模型的局部姿态、已有骨骼键、编辑标记、表情权重及登记表情键并撤销。独立的骨骼键命令和表情键命令还支持跨模型改选、修改载荷、插删和同轨重排。使用 `applyDisplayKeys` 可以在一次共同历史中按模型和登记槽修改可见性、IK 开关和外部父绑定。 `previewDisplayKeys` 可在提交前读取当前播放帧的候选值和父绑定生效区间。

[选区变化通知](selection-events.md)介绍如何在 `mms.events` 1.0 中显式订阅当前时间轴，按批次刷新面板并在停用前退订。

[矩形查询和框选](timeline-marquee.md)演示如何枚举网格内的已选和未选键、展开折叠组的成员，用实际拖动范围预览并提交选择。

[通过指针移动时间轴选区](ui-timeline-edit.md)演示 `mms.ui.timeline.edit` 1.0 的键查询、帧吸附、共同位移、取消、单次提交与结果查询。

[拖动编辑显示键](ui-display-edit.md)介绍 `mms.ui.display.edit` 1.0 的列身份、捕获、当前帧预览、取消和单次提交。

[插值曲线坐标与控制点](ui-curve.md)说明 `mms.ui.curve` 如何查询速率和数值曲线，区分指针位置、绘制中心与精确值，并在捕获期间校验曲线修订。`readRateState` 另提供原生速率手柄、拖动和六列复制缓冲的只读快照。

[通过指针编辑插值曲线](ui-curve-edit.md)给出 `mms.ui.curve.edit` 1.0 的能力声明、草稿预览、取消、单次提交和结果查询示例。

[通过数值框编辑插值手柄](ui-curve-parameters.md)演示如何读取不含像素的曲线快照，预览精确落点并在本插件的命令回调退出后提交。

[按骨骼和轴编辑手柄](bone-curve-edit.md)使用 `mms.animation.bone_curve` 1.0 和共同编辑事务，不要求用户先选中该键。

[选择插值模式和通道](ui-curve-settings.md)介绍如何在空选区或原画布未绘制时选择通道、数值轴与共享联动偏好，及设置权限和编辑权限的区别。

[`mms.scene.evaluate`](include/mms/evaluation.h) 提供通道采样、骨架、CPU 蒙皮、同源材质、运行时材质路径和 Toon 引用。帧与绑定快照共用对象身份。纹理像素另取图像租约。[独立刚体仿真](physics-simulation.md)可读取冻结冲量，生成包含刚体反馈的骨架和网格帧。

骨架场景的 C++17 便利封装见[求值参考](evaluation.md#c17-便利封装)。它包装相同的 C 表与句柄，并提供来源、帧的显式释放与保留操作。

`SceneSnapshot` 和 `LayoutSnapshotLease` 已持有句柄时，再次获取返回 `MMS_E_BUSY`，原快照及借用数据保持有效。转移句柄时调用 `target.TransferFrom(source)` 并检查返回值；失败时两侧句柄保持不变。接口只接受具名源对象。原先使用移动赋值的插件需要改为调用 `TransferFrom`；移动构造仍可用。

`LayoutServices::AcquireSnapshot` 成功后，`LayoutSnapshotLease::value()` 提供同一宿主快照的 `uiRevision`、`geometryRevision` 和只读 `items`。按 `items.stride` 读取每条 `MmsUiLayoutItemV1`；其中元素 ID 也由该租约保活。移动和转移会把描述一起交给新持有者；释放或分离后，原包装对象不再提供几何；任何复制出的视图也只在原宿主句柄释放前有效。手动接管裸句柄时只有句柄可用。获取和显式释放仍须在宿主 UI 线程上执行，析构不会调用宿主。

基础 UI 的类型化与声明式封装已提供，见 [C++17 界面注册 SDK](cpp-ui.md)。`UiServices`、`RegistrationBundle` 和 `CommandUi` 包装同一套 C ABI，复杂插件继续操作原始句柄。

[自动刷新订阅](refresh-subscriptions.md)为已有 DATA binding 安排来源发布后的刷新，复用原对象、队列和阶段。C++17 `RefreshSubscriptionServices` 包装同一 C 服务。[原创计数示例](examples/auto_refresh/plugin.cpp)展示延迟绑定、数据发布与按钮状态更新。

[范围自动订阅](scoped-refresh-subscriptions.md)通过订阅服务将触发 binding 与原种子分开，驱动注册子树或显式依赖图。C++17 `ScopedRefreshSubscriptionServices` 仍操作同一订阅句柄；1.0 表及 SELF 能力保持。

[原属性自动刷新](property-refresh.md)为原生 INPUT 监听原属性通知，也可按实际能力跟随共同历史。C++17 `PropertyRefreshServices` 组合原目标与属性引用；显式 DATA binding 仍优先。

[原属性范围刷新](scoped-property-refresh.md)通过同一服务将原属性通知和明确选择的共同历史发布传播到注册子树或显式依赖图。`ScopedPropertyRefreshServices` 操作同一属性、种子及订阅句柄，成员 INPUT 读取各自当前属性，显式 DATA binding 按成员优先。

[C++17 刷新 SDK](cpp-refresh.md)提供 `RefreshServices` 和可移动的 `RefreshTicket`，封装目标查询、整目标或局部矩形重绘及取消、释放。`RelayoutCurrent` 和 `RefreshStateLayout` 组合原 C 请求，实现保留布局的重排及按钮收缩恢复；`RefreshSubtree` 及便利方法使用同一注册树提交子树请求。票据仍为原 C 句柄，可以移交给低层代码。

[控件状态内容 SDK](state-content.md)在原按钮及 INPUT 的 STATE 阶段包装标签、说明与禁用原因提供者。INPUT 的 `WriteInput` 继续包装同一 C 表、builder 和票据，并可收紧启用、只读和可见状态。简单插件注册提供者后提交 STATE 与 LAYOUT 组合，需要低层控制时继续使用同一对象。

[INPUT 默认 DATA](input.md#布局刷新和卸载)直接重读已注册属性，无需另建来源绑定。活动草稿、最新规范值与草稿起点分别保留，临时失败不丢输入。`RefreshPropertyCurrent` 和 `RefreshPropertyElementCurrent` 仍调用原刷新 C 表。

[属性扩展行](input.md#注册与位置) `mms.properties.main.extensions` 已支持 BUTTON、GROUP、SEPARATOR 和 INPUT。它位于主视口下方、本体底部参数区上方，与原工具栏共用对象身份、布局及刷新队列。C 接口填写 `parentId`，C++ 声明填写对应 `parent`；先通过 `acquireAnchors` 查询实际位置。空区域不占高度，命令溢出菜单仍只支持原工具栏。

[左右侧栏](side-mounts.md)提供 `mms.sidebar.left.extensions` 和 `mms.sidebar.right.extensions`，承载同一批原生控件。宿主测量列宽并为中央区域和视口避让；空列不占宽度，普通缩放保留 INPUT 草稿和原实例。

界面异步刷新已提供 [mms.ui.refresh 参考](refresh.md)，支持 SELF 和 SUBTREE 的 REPAINT、按钮及 INPUT STATE、保留布局 LAYOUT，以及[绑定 DATA 和分层 SDK](data-refresh.md)，复用同一刷新票据。GROUP 使用原 handle 开放 SUBTREE。后续设计以[统一插件扩展架构](../../docs/PLUGIN_EXTENSION_ARCHITECTURE.md)为准，另见 [UI 呈现与刷新扩展](../../docs/PLUGIN_UI_PRESENTATION.md)、[多视口与洋葱皮](../../docs/PLUGIN_VIEWPORT_RENDERING.md)及[数据格式与编辑工具](../../docs/PLUGIN_DATA_EXTENSIONS.md)。各页标明已实现范围，其余服务及工具封装仍为提案。

## 开发环境

使用 Visual Studio 2022 的 C++ 桌面开发工具、Windows SDK 和 CMake 3.21 以上版本。当前验证工具为 MSVC 19.44.35229、CMake 4.4.3。兼容构建固定 Windows SDK 10.0.19041.0，不使用 AVX2、CUDA 或 NVAPI 作为基础要求。C11 和 C++17 均有结构布局编译检查。

宿主侧静态库跟随 MMS 的运行库配置。示例插件独立使用 `/MT`。分配方释放内存，不能跨 DLL 释放 STL、字符串、异常或分配器对象。

## 编译示例

在仓库根目录执行：

```powershell
cmake -S sdk/mms/examples/hello_menu -B build/hello-menu -A x64 -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
cmake --build build/hello-menu --config Release
```

将生成的 `hello_menu.dll` 放入 `<MMS目录>/PLUGINS/examples/hello/` 即可。示例已将插件描述编入 DLL；同目录的 `plugin.json` 是可选的显式清单，使用嵌入描述时可省略。该路径深度为 2，默认可以发现。`PLUGINS/config.json` 中的 `maxDepth` 以根目录为 0，配置 0 只扫描根目录的 DLL 和 `*.plugin.json`。修改已经加载的 DLL 后重启 MMS。

### 不带外部清单安装

宿主静态检查 DLL 的直接导出 `MMSPluginGetApi`，不在扫描时运行 `DllMain`。没有任何描述信息的第三方原生 DLL 也可发现：默认使用 ABI 1.0、版本 0.0.0，以及由不区分大小写的 DLL 文件名生成的 `auto.native.*` ID。插件应复制 `create` 收到的 `MmsCreateInfoV1.pluginId`，用于命令所有者、设置及序列化注册。移动目录或更新内容不改变该 ID，改名会改变；同名 DLL 会因重复 ID 被拒绝。宿主从 PE 导入表递归收集同目录的非系统 DLL 依赖，不授予额外权限。

需要固定 ID、版本、服务要求、插件间依赖或权限声明时，把描述作为名为 `MMS_PLUGIN_MANIFEST_V1` 的 RCDATA 资源编入 DLL。CMake 项目启用 `RC` 语言后可使用：

```cmake
include("<SDK目录>/cmake/embed_manifest.cmake")
mms_embed_plugin_manifest(my_plugin "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json")
```

这里的 JSON 是构建输入，安装时只需 DLL 及实际依赖文件。资源使用现有清单格式，`kind` 必须为 `native`；宿主根据承载资源的 DLL 确定入口，因此改名后固定 ID 仍然有效。显式外部清单优先；清单或资源有误时拒绝加载，不会绕过错误使用默认身份。

已编译插件若在代码中硬编码所有者 ID，却既无内嵌描述也无外部清单，宿主无法可靠推断这个 ID；需要开发者内嵌描述或改为使用传入的 ID。旧 MMD 插件继续通过独立兼容层发现和运行，免外部清单不代表任意旧 ABI 或固定内存地址访问已经兼容。

## 入口和生命周期

导出未修饰名称 `MMSPluginGetApi`，使用示例的 `.def`。入口检查版本与输出容量，失败不修改输出，成功只写当前完整的 1.0 函数表。不要在 DllMain 中请求宿主服务。

宿主在 UI 线程调用 `create`、`start`、`onEvent`、`stop`、`destroy`。`create` 的路径和字符串为调用期间借用数据，需要长期保留时自行复制。`start` 失败仍会调用 `stop`，清理已经注册的项目。`create` 失败必须清理未发布的实例，并将输出设为 NULL。

`enqueueUi` 可以从工作线程调用。返回成功后，run 与 cancelled 恰好调用一个，均在 UI 线程执行。取消执行中的任务返回 BUSY，完成后的句柄返回 NOT_FOUND。停止时拒绝新任务和对停止中插件的新命令调用。`stop` 不可阻塞 UI 等待工作线程；尚未排空时返回 BUSY。宿主保留实例、服务上下文和 DLL，不强制卸载。

工程数据准备或只读回调期间，任务留在队列，退出后通过延后调度自动恢复。回调不得等待同一 UI 队列中的任务完成。恢复时仍须检查对象身份及工程修订，入队不锁定场景。每次分发最多处理 64 个任务；取消和停止不会使同一任务重复调用。

## 当前服务

以下是 Windows 完整档的主要服务。`mmd932` 最小功能档禁用产品内原生 ABI 运行时。服务是否可用还取决于目标、当前后端、编辑上下文和设备状态。可调用部分以[正式头文件](include/mms/)和[宿主注册](../../src/plugins/manager.cpp)为准。

| 服务 | 当前范围 |
| --- | --- |
| `mms.ui` 1.0 | 命令、菜单项、工具栏及属性扩展行的 BUTTON、GROUP、SEPARATOR、INPUT；元数据更新、属性读取与受控暂存、快照租约；命令参数、范围与选项校验；布局修订检查、指定顺序移动、创建与删除空组、显示、首选尺寸、快捷键及恢复。 |
| `mms.ui.catalog` 1.0 | [UI 只读目录](ui-catalog.md)：原注册树、主窗口已物化菜单及已登记控件；原元素句柄、角色、已知字段、范围、实例和工程代次；不可变快照与单项解析。C++17 包装调用同一底层服务。完整本体目录及原生命令写入仍未开放。 |
| `mms.ui.surface` 1.0 | 菜单、工具栏、工作区页签和属性扩展行的 anchor 查询；各位置通过 allowedKinds 声明范围。原生子窗口工厂、多个视图、尺寸、隐藏、焦点与销毁仍遵守原挂载限制。 |
| `mms.ui.layout` 1.0 | [布局表](include/mms/layout.h)提供默认提示、覆盖、几何快照、换行、网格、工具栏菜单溢出与布局撤销历史。`LayoutServices`、`LayoutSnapshotLease`、`LayoutHistoryServices` 共用现有注册身份。 |
| `mms.ui.layout.session` 1.0 | [C 布局会话表](include/mms/layout_session.h)和[C++17 封装](include/mms/cpp/layout_session.hpp)共用 128 字节完整表。[临时布局会话](layout-session.md)覆盖工作区面板、四个控件挂载区内的换组及用户接管。 |
| `mms.ui.refresh` 1.0 | 同插件注册对象的 SELF、SUBTREE、显式 DEPENDENTS 异步刷新。GROUP 无 SELF 绘制区；各成员按 DATA、STATE、一次 LAYOUT、REPAINT 执行，使用原 handle、票据和队列。SUBTREE 支持局部坐标映射；DEPENDENTS 排除种子、按拓扑顺序处理可达目标，使用整目标损伤。两种集合 DATA 原子捕获来源版本，sourceRevision=0 表示集合。 |
| `mms.ui.refresh.dependencies` 1.0 | 同客户端原目标间的显式 DAG。循环检测、配额、图版本及生命周期失效共用原刷新队列；[C ABI 与 C++17 封装](refresh-dependencies.md)使用同一边句柄。显式 DATA 来源可通过订阅服务自动传播。 |
| `mms.ui.refresh.subscribe` 1.0 | [范围订阅](include/mms/refresh_subscription.h)支持 SELF、SUBTREE、DEPENDENTS，使用同一刷新队列与复合票据。 |
| `mms.ui.refresh.property` 1.0 | [属性刷新](include/mms/property_refresh.h)支持 INPUT、共同历史跟随和独立种子范围，成员显式绑定优先。 |
| `mms.ui.refresh.bind` 1.0 | 本插件不可变来源、来源版本、目标绑定、只读显示准备及显示租约；工作线程发布，原刷新队列消费。 |
| `mms.ui.refresh.state` 1.0 | 本插件已有宿主按钮及 INPUT 的文案、说明及禁用原因；INPUT 可进一步限制启用、只读与可见状态。短命 builder 单次复制，在原 STATE 阶段应用，原 LAYOUT 使用已发布文案量测。附加服务表不改变旧刷新 ABI。 |
| `mms.ui.geometry`、`mms.ui.input`、`mms.ui.pointer`、`mms.ui.gesture`、`mms.ui.hud` 1.0 | [组件几何](ui-geometry.md)、[指针捕获与触控/笔/触控板手势](ui-input.md)及[主视口 HUD 交互与拾取](ui-hud.md)（[ui_geometry.h](include/mms/ui_geometry.h)、[ui_input.h](include/mms/ui_input.h)、[ui_pointer.h](include/mms/ui_pointer.h)、[ui_gesture.h](include/mms/ui_gesture.h)、[ui_hud.h](include/mms/ui_hud.h)）。 |
| `mms.ui.paint`、`mms.ui.canvas`、`mms.ui.workspace`、`mms.ui.canvas.geometry` 1.0 | [绘制层与拖动预览](ui-paint.md)、[离屏画布](include/mms/ui_canvas.h)、[工作区画布接管与手柄只读几何](ui-workspace.md)。 |
| `mms.ui.style`、`mms.ui.keymap`、`mms.ui.overlay`、`mms.ui.progress`、`mms.ui.shell` 1.0 | [样式与主题令牌](include/mms/ui_style.h)、[快捷键映射](include/mms/ui_keymap.h)、[透明浮层/桌宠](include/mms/ui_overlay.h)、[进度反馈](include/mms/ui_progress.h)及[壳层与视口托管](include/mms/ui_shell.h)。 |
| `mms.localization` 1.0 | [界面本地化、语言注册与文本翻译](include/mms/localization.h)（支持语言切换订阅、词条表注册与可见文本采集）。 |
| `mms.ui.timeline`、`mms.ui.timeline.edit`、`mms.ui.display.edit`、`mms.ui.curve`、`mms.ui.curve.edit` 1.0 | [时间轴坐标](ui-timeline.md)、[选区拖动](ui-timeline-edit.md)、[显示键拖动](ui-display-edit.md)、[插值曲线查询](ui-curve.md)与[曲线指针编辑](ui-curve-edit.md)。 |
| `mms.timeline`、`mms.selection`、`mms.pose` 1.0 | [时间轴视图与轨道读取](include/mms/timeline.h)、[时间轴选区](selection.md)与[局部姿态/播放状态/关键帧命令](pose.md)。 |
| `mms.animation.time`、`mms.animation.layers`、`mms.animation.bone_curve` 1.0 | [帧与时间换算](include/mms/animation_time.h)、[动画层与片段权重](include/mms/animation_layers.h)及[按骨骼与轴编辑曲线手柄](bone-curve-edit.md)。 |
| `mms.scene` 1.0 | 当前唯一 112 字节表提供阶段 0 的不可变对象及通道快照、[按对象探测修订号](#绑定快照的修订号)、PMM 身份、具名纹理的[独立 CPU 图像](render-image.md#读取场景纹理)、当前编辑器开关、[实时对象枚举和附件父绑定](#实时对象枚举与附件父绑定)，以及按稳定引用复制 UTF-8 的[名称服务 `readName`](scene-names.md)和[原始来源路径 `readSourcePath`](source-paths.md)。阶段 1–4 返回 UNSUPPORTED。 |
| `mms.scene.edit` 1.0 | [当前唯一的完整 72 字节函数表](edit.md#场景对象编辑-10)提供[删除附件](edit.md#附件删除)、[导入附件](edit.md#附件导入)、[删除模型并解除相关外亲](edit.md#模型删除)、[按 UTF-8 路径导入模型](edit.md#模型导入)、[单项父绑定](edit.md#附件父绑定编辑)及[整批父绑定原子编辑](edit.md#附件父绑定批量编辑)。`setAccessoryAttachments:56`、`readEditSource:64`；后者只供宿主内部桥读取借用来源，不授予 UI 写权限。批量／来源路径已在[受控旧命令父字段范围](../../docs/abi/facade-parent-write.md)完成 CPU 与普通宿主验证，不代表任意旧字段写入或完整插件兼容。 |
| `mms.scene.evaluate`、`mms.scene.topology` 1.0 | [冻结动作与场景帧](include/mms/evaluation.h)（骨骼、表情、相机、灯光、自阴影、重力、附件、帧冲量及范围编辑）与[拓扑映射与派生 ID](include/mms/topology.h)。 |
| `mms.render`、`mms.render.viewport-backend` 1.0 | [设备代次、租约和帧回调](include/mms/render.h)（区分 DX9 通知和原生 DX12 视口）及[视口后端查询与偏好切换](include/mms/viewport_backend.h)。 |
| `mms.render.dx12.viewport` 1.0 | [视口、命名图层和导出](dx12-viewport.md)。仅图层生产者无法独立启动原生导出。 |
| `mms.render.dx12.postprocess` 1.0 | [有序后期](dx12-viewport.md#编辑预览有序后期)在预览和选入的导出路径使用独立命令列表，导出只在最后一次采样后运行。 |
| `mms.render.dx12.material`、`mms.render.dx12.depth-transfer`、`mms.render.dx12.sampler-defaults`、`mms.render.dx12.sampler-snapshot`、`mms.render.dx12.export-history` 1.0 | [DX12 材质选择](dx12-material.md)、[深度交接策略](dx12-depth-transfer.md)、[默认采样器与快照](dx12-sampler-defaults.md)及[静帧导出历史](dx12-export-history.md)。 |
| `mms.render.dx9.material`、`mms.render.dx9.scene`、`mms.render.dx9.validation-context`、`mms.render.dx9.export-context` 1.0 | [DX9 材质与场景回调](include/mms/dx9_material.h)、[D3D9 验证上下文](dx9-validation-context.md)及[DX9 导出上下文](include/mms/dx9_export_context.h)。 |
| `mms.compute.deformer`、`mms.compute.parameters` 1.0 | [公共变形表](include/mms/compute_deformer.h)、[DX12 变形器](include/mms/dx12_deformer.h)与[参数轨道求值](include/mms/parameter_tracks.h)。原生 DX12 的 `POST_SKIN` 回调按原始索引改写同拓扑顶点，透明排序使用变形后的深度。`range.object` 与 `mms.scene` 共用完整 ID 和代次，`modelSlot` 只表示当前槽位。复用顶点掩码前应校验对象引用和顶点数。索引缓冲使用整帧顶点编号，不能再次叠加 `vertexOffset`。可按需[借用蒙皮输入](#dx12-变形器蒙皮输入)和[原始索引与材质区间](#dx12-变形器材质区间)。[执行顺序与范围](../../docs/abi/compute.md#同拓扑变形与透明排序) |
| `mms.render.dx12.readback` 1.0 | 在当前命令列表上排入缓冲区读回，随后按票据查询或复制完整的 CPU 字节。[调用契约与额度](dx12-readback.md) |
| `mms.render.image` 1.0 | [CPU 图像租约](render-image.md)提供不可变像素复制及映射/释放；不是 GPU 互操作或最终渲染器。 |
| `mms.physics.backend` 1.0 | [求解器](physics-backend.md)按能力登记刚体、软体、时序、引擎设置、凸包及增量同步。混合分派限制见[管线审查](../../docs/development/pipeline-and-platforms.md)。 |
| `mms.physics.simulation` 1.0 | [独立刚体仿真](physics-simulation.md)支持固定步长、冲量、运动学驱动、候选提交或丢弃、物理后求值及后台刚体烘焙。 |
| `mms.mesh.export` 1.0 | [冻结网格导出与工程缓存](include/mms/mesh_export.h)覆盖同步与后台 ABC、取消、模型与附件的缓存候选和可撤销发布。 |
| `mms.settings` 1.0 | [插件全局设置](settings.md)：可选能力 `settings.global`，按清单 ID 隔离，在安装目录的 MMS 设置中进行只读复制和带基线的增量合并。C++17 `mms::sdk::SettingsServices` 调用同一服务。 |
| `mms.cache` 1.0 | [宿主缓存策略与命名空间目录](include/mms/cache.h)：读取磁盘/纯内存缓存策略、按命名空间获取宿主托管的插件缓存目录并上报访问时间。 |
| `mms.storage`、`mms.project-effects` 1.0 | 任意插件通过 `mms.serializer` 与工程同步保存和恢复数据（[插件工程数据](storage.md)），可选事务回调提供保存路径、保存类型和提交结果；[工程特效提供者](include/mms/project_effects.h)用于工程级特效分配协作。 |
| `mms.recovery` 1.0 | 插件状态尚不稳定时，可请求稍后再刷新崩溃恢复快照。[恢复快照](storage.md#崩溃恢复快照) |
| `mms.edit` 1.0 | [编辑事务与撤销](edit.md)，写入须处于获准的命令或任务中。 |
| `mms.events`、`mms.tasks` 1.0 | [事件](include/mms/events.h)和[任务](include/mms/tasks.h)。设备通知及 UI 嵌套消息的待修项见[管线审查](../../docs/development/pipeline-and-platforms.md)。 |
| `mms.data.schema`、`mms.formats` 1.0 | [数据块](include/mms/schema_data.h)及[格式提供者](include/mms/format_provider.h)。 |
| 其他服务 | 逐项检查查询结果和能力位。未提供的能力不能按成功继续执行。 |

可写属性的[暂存及事务桥](property-stage.md)接入宿主事务，仍使用原 `mms.ui` 表及属性身份。[声明式 INPUT](input.md)及同对象 C++ 包装已接入工具栏、属性扩展行、左右侧栏及各根下的 GROUP，包含草稿、取消、重绑和共同历史。完整配置普通宿主提供 `mms.edit` 1.0，INPUT 沿用属性权限、事务来源与就绪门禁。DOCK 返回 UNSUPPORTED。时间线内部和状态栏挂载点尚未开放，全部本体控件及命令也尚未登记。[布局撤销历史](layout-history.md)已提供进程内保存偏好的撤销/重做，不包含用户热键、拓扑变更或持久化历史。未支持的操作不会返回成功。

布局事务的用户覆盖由宿主保存，重启或 EXE 改名后按稳定 ID 恢复。缺失插件的配置继续保留。保存位置、默认值合并和失败行为见[界面布局保存](ui-preferences.md)。

需要布局提示时，元素声明 `MMS_UI_LAYOUT`，使用 `layout.setDefaultHints`。用户通过 `stageHints` 设置的覆盖值不会被后续默认值覆盖。布局快照仅枚举有 LAYOUT 能力的元素；新 UI 修订的 HWND 几何尚未完成或布局失败暂停时返回 NOT_READY。旧快照租约不会被后续布局修改，失败不承诺回滚已移动的 HWND。

工具栏溢出使用 `MmsUiLayoutHintsV1.overflow=MMS_UI_OVERFLOW_MENU`，不增加服务表或注册对象。当前只接受 `mms.toolbar.main.extensions` 下的 BUTTON、GROUP、SEPARATOR，祖先只能是该工具栏及 GROUP。空间不足时，后序命令进入「更多」菜单；空间恢复时，原按钮 HWND 和元素 handle 继续使用。菜单项引用原命令，沿用状态、权限和卸载规则。分组、`MMS_HINT_KEEP_TOGETHER` 与完整边界见 [C++17 布局参考](cpp-ui.md#工具栏命令溢出)。状态：**本机已验证**（完整配置 21／21、原始兼容配置 18／18、ABI 契约重复 6／6）；验收证据见 [UI 框架记录](../../docs/records/abi-ui-framework-2026-10-19.md)。

刷新目标直接使用原元素 handle，按钮不要求 `MMS_UI_LAYOUT` 注册能力；具体刷新种类仍须检查目标的 supportedKinds。纯 LAYOUT 使用缓存状态，不重新查询所有命令。`getCapabilities`、`getTarget` 允许在 UI 线程的命令回调内纯读；只有 `request`、`query`、`cancel`、`release` 允许后台调用。局部矩形使用目标客户区 DIP，并带实际几何修订；同次布局改变几何后，旧矩形返回 STALE，保留已完成阶段。`release` 不取消已接受的请求，未释放票据会阻止插件卸载。完整错误和停止规则见[界面刷新接口参考](refresh.md)。

面板在 `mms.workspace.tabs.extensions` 注册 PANEL，并引用自己注册的 `surfaceId`。尺寸以 DIP 声明；回调使用父窗口坐标空间中的像素和 DPI。当前 MMS 保留 Windows 位图缩放，因此窗口 DPI 为 96；插件不要再乘显示器缩放比例。现代系统动态查询窗口 DPI，Win7 使用窗口 DC。跨原生父窗口移动先销毁后创建，业务数据应保留在插件实例中。

插件 ID 和注册 ID 使用小写 ASCII 字母、数字、点、下划线和连字符，长度为 1–128。注册 ID 必须以 `pluginId + "."` 开头，`ownerPlugin` 必须等于调用者 ID。更新描述不能更换 ID、所有者、原参数类型或回调 context。注销后再注册会获得新句柄。

注册描述中的文本、选项和参数数组会复制。快照只暴露信息记录，不包含回调或 context。读取属性后，宿主复制提供者数据并立即释放提供者租约；消费者负责释放自己的租约。快照和属性租约不得遗留到 `stop` 成功之后。

## 场景读取

需要在插件界面反映宿主设置时，可协商 `mms.scene` 1.0，在 UI 线程调用 `readEditorFlags`。把输出结构的 `h` 初始化为 `{sizeof(MmsSceneEditorFlagsV1), 1, 0}`。调用成功后先检查 `known` 中的目标位，再从 `enabled` 读取开关状态。每次调用读取当时的值，无需持有场景快照。失败保留调用者原有输出。宿主支持的 11 项涵盖地面阴影及其半透明、自阴影、角色半透明和隐藏、黑色背景、地板、线框、相机与照明跟随、从当前帧播放及切帧播放 WAV。[位定义与函数签名](include/mms/scene.h)

### 实时对象枚举与附件父绑定

`describeLiveObjects`、`readLiveObjects` 和 `readAccessoryAttachment` 直接属于当前统一的 `MmsSceneApiV1` 1.0；查询时使用 `major=1`、`minor=0` 和完整表大小，不按历史次版本或旧表前缀回退。这三个函数同时可用或同时为 null，使用前检查函数指针。它们只读当前宿主状态，不创建编辑历史，不提供冻结来源或快照租约。

Windows x64 下采用 `#pragma pack(8)`，下表的偏移和大小以字节计；所有记录头的版本均为 `1, 0`。[完整 C 定义和布局断言](include/mms/scene.h)

| 记录 | 大小 | 字段及偏移 |
| --- | --- | --- |
| `MmsSceneObjectListV1` | 24 | `h:0`，`revision:8`（`uint64_t`），`models:16`、`accessories:20`（`uint32_t`） |
| `MmsSceneLiveObjectV1` | 40 | `h:0`，`object:8`（`MmsObjectRef`），`kind:32`、`boneCount:36`（`uint32_t`） |
| `MmsSceneAttachmentV1` | 56 | `h:0`，`parentObject:8`（`MmsObjectRef`），`parentBone:32`（`MmsId`），`parentBoneIndex:48`、`reserved:52`（`uint32_t`） |

完整 `MmsSceneApiV1` 当前大小为 112 字节。这三个函数指针的偏移仍依次为 64、72、80，独立可选的 [`readName`](scene-names.md) 位于 88，[`readSourcePath`](source-paths.md) 位于 96，`queryRevisions` 位于 104。查询完整的唯一 1.0 表，拒绝旧 104 字节及更小前缀，不按历史 minor 回退。`MmsObjectRef` 包含稳定的 128 位 `id` 和非零的运行时 `generation`，不暴露宿主指针或槽位。单记录输出的 `h` 必须先初始化为 `{sizeof(记录类型), 1, 0}`；批量输出数组不需要预先初始化每项的头。成功复制完整记录，任意失败均保持整个调用者输出不变，包括整个批量数组。

首先在 UI 线程调用 `describeLiveObjects(context, &list)`。它准备并返回非零的列表 `revision` 和两类对象数量。随后调用 `readLiveObjects(context, list.revision, kind, first, count, out)`，其中 `kind` 只接受 `MMS_OBJECT_MODEL` 或 `MMS_OBJECT_ACCESSORY`。`first/count` 使用该类型的密集顺序，与场景对象枚举中同类型对象的顺序一致；它们不是原生槽位，也不能跨 revision 作为对象身份。模型的 `boneCount` 为当前骨骼数量，附件为零。范围必须完全落在该类型已准备的列表内；`count=0` 允许 `out=nullptr` 和 `first=该类型数量`，但仍检查 revision、类型和范围。读取会先验证本次范围内的全部条目，再一起复制，不返回部分成功结果。

列表 `revision` 仅标识这份已准备的对象枚举结构。成功发布不同的对象身份、排列、骨骼表或骨骼数量时递增；结构未变的再次描述保持原 revision。修改姿态、几何、材质、纹理、当前帧或附件父绑定草稿，并不必然改变它。它不是 `MmsSnapshotV1` 的场景修订，也不是对象或任一通道的内容版本，不能用于跳过这些通道的更新。该数值仅在当前服务实例内有效，不持久化，也不能跨服务实例比较。`readLiveObjects` 不重新发现其他位置的新增对象；需要观察完整当前列表时应再次调用 `describeLiveObjects`，不能将一次旧 revision 的局部读取成功当成全场景未变。

`readAccessoryAttachment(context, object, &attachment)` 接受当前附件的稳定引用，读取调用当时的父模型和父骨骼，包括普通 UI 尚未登记的修改及播放过程已求得的状态。它不采样登记动作轨道，也不接收时间参数。成功的父关系同时返回稳定 `parentObject`、稳定 `parentBone` 以及当前 `MMS_CHANNEL_BONES` 顺序中的 `parentBoneIndex`；索引零是合法骨骼。索引不能代替稳定身份，也不能直接用于其他时刻的旧快照。无父绑定时两个 ID、父对象 generation 和 `reserved` 均为零，`parentBoneIndex=UINT32_MAX`。父槽位无效、模型缺失、骨骼编号为负或越界等损坏关系会被拒绝，不会伪装成无父绑定，也不会夹取到骨骼零。

三个函数都只能在服务所属 UI 线程、宿主窗口布局就绪、无场景修改作用域且无待恢复场景时调用。第一次成功描述之前，读取返回 `MMS_E_NOT_READY`。读取会校验已准备对象的当前身份及骨骼结构；删除、代次变化、同槽复用或骨骼表变化可使原引用或已准备映射失效。新父对象尚未进入已准备映射时应重新描述后再读。工程重开或场景 generation 变化后，必须等待宿主完成身份恢复并重新描述；同一内存地址不会使旧运行时代次重新有效。结果由调用者按值持有，不需要 `release`，但稳定引用不会保活原对象；服务上下文也不能在插件停止、卸载后继续使用。

| 结果 | 含义 |
| --- | --- |
| `MMS_E_ARGUMENT` | 输出头或必需指针无效、对象 ID 为空或 generation 为零、类型不支持该枚举、revision 为零，或范围无效/溢出。 |
| `MMS_E_THREAD` | 在服务所属 UI 线程之外调用。 |
| `MMS_E_NOT_READY` | 客户端正在停止或服务已解绑、布局/场景修改/恢复门禁关闭、尚未准备列表，或父模型/骨骼关系当前不可解析。 |
| `MMS_E_STALE` | 请求的列表 revision 已过期；缓存引用的代次、当前对象或骨骼结构不匹配；场景已替换，或所需父对象未进入当前准备映射。 |
| `MMS_E_NOT_FOUND` | 附件查询的对象 ID 不在当前准备表内，包括新表已不再保留的旧 ID；不会为查询注册或复活该 ID。 |
| `MMS_E_UNSUPPORTED` | 把有效的模型引用传给附件父绑定查询。 |
| `MMS_E_BUSY` | 在描述准备尚未结束时重入实时元数据服务。 |
| `MMS_E_MEMORY` | 描述准备的内存分配失败或超出骨骼身份缓存预算。 |
| `MMS_E_FAILED` | 描述发现重复或无效的身份等内部一致性错误。 |

`describeLiveObjects` 允许扫描宿主模型及附件槽位，检查对象身份、骨骼表和数量。它不转码名称、不读取几何或姿态、不捕获全场景快照；发现新对象或结构变化时可分配候选列表、反向索引和骨骼身份数组，只在全部准备成功后发布。失败保留旧列表及其 revision；准备期间生成但未发布的辅助身份可以保留，不能据此修改场景或历史。当前宿主对骨骼身份向量的合计容量设有 64 MiB 上限；索引、准备临时数据以及旧/新候选同时存在时还需要额外内存。结构未变的描述复用已准备身份，不分配新数组。

准备成功后，`readLiveObjects` 只验证并复制请求范围，`readAccessoryAttachment` 通过已准备索引读取单个当前关系；二者都不分配、不注册身份、不捕获快照，也不遍历全场景。内部仍调用现有 `std::map` 身份查找，其复杂度为 `O(log N)`，批量读取还需逐项验证和复制。因此本接口不能宣称完整 `O(1)` 查询，更不能作为所有对象/通道 `O(1)` revision 底座已经完成的依据。

编辑当前附件父关系使用独立的 [`mms.scene.edit` 1.0](edit.md#场景对象编辑-10)：完整 `MmsSceneEditApiV1` 当前为 72 字节，单项 `setAccessoryAttachment` 位于偏移 48，批量 `setAccessoryAttachments` 位于 56，来源读取 `readEditSource` 位于 64；拒绝旧前缀及非零 minor。单行请求也是 72 字节，`child:8`、`parentObject:32` 和 `parentBone:56` 均使用稳定身份，不能把它与编辑函数表混淆。解绑必须将整个父对象引用和骨骼 ID 清零。

[批头](edit.md#附件父绑定批量编辑) `MmsAccessoryAttachmentBatchEditV1` 为 32 字节（`count:8`、`reserved:12`、`edits:16`、`source:24`），输入行数组上限 1 MiB。宿主先复制全部行，再验证与原子发布；重复 child 拒绝整批。空批和有效全 NoOp 保留 dirty／redo，实际变化只产生一条共同历史 `ExplicitCommit`，不受 `recordAdjustments=false` 影响，不创建关键帧或改写局部姿态。准备预算按行保守叠加，共享父模型／资源域可能重复计量，不承诺整批去重或零拷贝。

普通原生 UI command／task 使用 `source=0`。[非零来源](edit.md#借用命令来源)只供可信宿主内部桥借用当前受控命令；`MmsSceneEditSourceV1` 为 24 字节（`source:8`、`kind:16`、`flags:20`）。READABLE 不代表 WRITABLE，也不能替代桥自身真实 UI command 的授权。来源会在最终发布前重新核验，作用域结束即失效；已提交原生历史的撤销／重做不依赖旧插件来源继续存在。各操作可独立为 null，调用前应检查；这些入口不要求普通启动开放 `mms.edit`。此前批量与来源路径的[普通初始化来源链及真实旧插件验证](../../docs/abi/facade-parent-write.md)已通过，包含双附件单节点、普通撤销／重做、删除恢复及保存重开。证据限定受控父字段；跨保存重开的完整键载荷比较和真实最终 admission 失效注入仍未计为通过。

### 稳定身份名称

[`readName`](scene-names.md) 使用当前 `MmsObjectRef` 和可选的预期元素 ID，复制对象、骨骼、表情、源材质或当前渲染顺序材质名称。请求 64 字节，输出描述 32 字节；调用者管理动态 UTF-8 缓冲区。名称读取可按需准备身份元数据，无须先调用 `describeLiveObjects`，不获取场景快照或几何。它允许字符串分配，不提供整个查询 O(1) 或零分配保证。[名称批次的实现与验收边界](../../docs/abi/facade-native-names.md)保留当时 scene96 构建的 CPU、模拟服务及普通名称／删除恢复／重开和真实烘焙额外材质证据；该历史表大小不是当前 SDK 大小。该批没有解决的旧 MME 非 ACP 模型文件路径问题由下述来源路径接线继续处理，不能据此前名称验收推定路径已通过；普通导入 Undo、自动翻译字典和完整插件兼容也不在该批通过范围。

### 稳定引用原始来源路径

[`readSourcePath`](source-paths.md) 在当前 112 字节表的偏移 96，按当前 `MmsObjectRef` 复制宿主保留的原始来源路径。`MmsSceneSourcePathInfoV1` 为 16 字节（`h:0`、`utf8Bytes:8`），文本由调用者动态分配，载荷上限 1 MiB。仅在 UI 线程读取，不获取场景或几何快照、不查文件存在性，也不规范化路径。名称和路径读取各自可选，并共享重入保护；失败不改描述或文本输出。

本批 MME 对象注册通过该公开服务取得规范来源，再由 Facade 持有宽路径及 ACP／带 BOM 的 UTF-8 兼容编码，不借用 raw backing 的路径指针。原有 37 项导出表中的 Filename 入口及 Effekseer 路由保持原样；原 EXE Filename getter 对不可编码路径仍可能返回空文本，因此这不是全部 Filename 消费者迁移。路径行为的普通运行终态另行记录，不能以本页契约或名称批次结果代替。

### 不可变场景快照

`scene.h` 定义通道记录和 `MmsSceneApiV1`。在 UI 线程调用 `acquire`，当前阶段填 `MMS_STAGE_BIND`，`layerId` 填零。`channels` 可为 0，或组合九个 `MMS_CHANNEL_*` 位。`flags=MMS_SCENE_CURRENT_TIME` 表示读取当前已提交数据，此时忽略 time；插件无需预先知道当前帧。flags=0 时 time 必须等于已提交编辑帧数除以 30；请求其他时间返回 NOT_READY，不移动播放头。全对象查询的 objects.count 为 0；筛选数组使用 `MmsObjectRef`、recordVersion=1 和实际 stride。

`objects` 与 `readChannel` 返回快照持有的只读数组，可在工作线程读取。`release` 允许任意线程；调用者必须保证释放某句柄时，所有读取该句柄所得指针的作业都已结束。readChannel 的 channel 是单个通道位，不是位序号。未申请的通道返回 NOT_READY，未实现的通道返回 UNSUPPORTED。

对象 ID 不使用内存地址。保存为包含 MMS 扩展的 PMM 后重开，已发布的对象及场景元素 ID 保留，运行时代次变化。已删除对象和旧代次引用返回 STALE；尚未释放的旧快照及其嵌套数组仍可读取。插件持有快照时，宿主保留其服务上下文和 DLL，直到租约释放。绑定骨骼矩阵来自源骨骼原点，不能作为物理后姿态使用。

附件对象的 `MmsObjectV1.name` 是当前显示名称，`sourcePath` 保留来源路径。改名后的新快照读取新名称，已有租约保持原名称。旧附件名称为空时，以来源文件名作为兼容回退；未终止的名称使快照获取返回 NOT_READY。

网格通道返回一个 `MmsMeshV1`。模型顶点来自 CPU 原始记录，位置、普通 UV、附加 UV 和材质参数在副本中恢复 Morph 基准值；附件读取加载器保留的原始 D3DX 网格，锁定结束前复制数据。快照不暴露 GPU 指针。三角形用稳定材质 ID，权重用同一对象的骨骼 ID。额外 UV 按 float4 连续排列，未声明的 UV、未使用的权重和 SDEF 字段为零。

绑定通道返回一个 `MmsBindingV1`。`vertexBindings` 是 `uint32_t` 数组，逐个显示顶点指向 `bindVertices` 的索引。阶段 0 的 `morphVertices` 与 `bindVertices` 相同。SDEF 的 `sdefR0`、`sdefR1` 是相对于加权中心的偏移。QDEF 使用 `MMS_WEIGHT_QDEF`，携带四个骨骼 ID 及权重。附件的权重类型为 `MMS_WEIGHT_NONE`，骨骼 ID 和权重均为零。

模型的 `MmsMaterialV1.flags` 使用 `MMS_SCENE_MATERIAL_*` 位。PMX 保留材质的原始标志字节，包括双面绘制（`0x01`）和描边（`0x10`）。PMD 只提供材质描边开关，开启时返回 `0x10`，关闭时返回零。需要判断双面的插件应单独测试 `MMS_SCENE_MATERIAL_DOUBLE_SIDED`。具体绘制回合还会根据透明度及渲染模式设置剔除状态。[材质标志定义](include/mms/scene.h)

材质的纹理 ID 指向同一对象在 `MMS_CHANNEL_TEXTURES` 中的记录，空 ID 表示没有关联。记录保留加载器使用的路径。宿主在捕获时从具名纹理缓存复制第 0 级的宽、高和数值型 `D3DFORMAT`。未取得资源描述时这三个值均为零。附件的屏幕取样没有文件资源描述。色彩空间取决于采样状态，当前 `colorSpace` 为零（未知）。

PMD 和 PMX 的索引 Toon 按当前文件名表解析。自定义文件使用模型目录和 CP932 文件名，PMX 私有 Toon 使用材质自身的路径。共享 Toon 没有对应的文件纹理记录。切换同尺寸的自定义文件时，即使缓存代次相同，重采纹理也会推进该对象的 `textureRevision`。

具名文件纹理的 `revision` 随宿主纹理缓存失效而变化。同尺寸重载也能被观察到，其他纹理的重载也可能使它改变。旧快照在租约有效期内保留捕获时的描述。

#### DX12 变形器能力与执行

`getCapabilities` 返回的 `MMS_DEFORMER_CAP_GPU_DX12` 表示宿主编译了 DX12 路径。关闭 DX12 时，纯 GPU 登记和 GPU 求值返回 `MMS_E_UNSUPPORTED`，提供 CPU 回调的变形器仍可在 CPU 上运行。实际执行还取决于当前视口后端、设备及模型范围。原生视口自动执行 `POST_SKIN`，其他阶段需要显式求值。仅登记变形器无法启动[原生导出](dx12-viewport.md#命名图层和导出边界)。

GPU 回调失败会终止本次变形链。宿主放弃未完成的几何和受影响的历史，预览记录错误并允许整帧回退。已进入原生导出的帧遇到失败时不会送交编码器。

#### DX12 变形器常量上传

原生 DX12 的 `POST_SKIN` 回调通过 `frame.queryData` 和 `MMS_DX12_DEFORMER_DATA_CONSTANTS` 向当前帧槽申请常量空间。传空指针和零长度可探测支持，不分配空间。申请时传入 [MmsDx12DeformerConstantsV1](include/mms/dx12_deformer.h)，初始化头为本结构大小和版本 1.0，`bytes` 为 1 至 65,536，`reserved` 为零。失败时结构保持原值。

成功时 `cpu` 和 `gpu` 都按 256 字节对齐。只在当前回调中写入申请的字节并用返回的 GPU 地址录制根 CBV。分批绑定时每条常量的起始地址也要按 256 字节对齐。禁止读回、缓存或释放这两个地址。宿主保证各次申请互不重叠，直到该槽的 GPU 工作结束才会复用，插件无需为该空间调用 `retainResource`。插件自行创建的资源仍需在录制前保活。

#### DX12 变形器蒙皮输入

原生 DX12 的 `POST_SKIN` 变形器可在当前命令列表上读取宿主用于本帧蒙皮的输入，并写入同拓扑的 `frame.vertexBuffer`。调用时间仍在宿主蒙皮之后。[C 结构与布局断言](include/mms/dx12_deformer.h)使用唯一的 1.0 契约，帧表及范围大小保持 144 和 48 字节。

```cpp
// i indexes frame.ranges. Set flags to zero to skip the optional bind stream.
constexpr char key[] = MMS_DX12_DEFORMER_DATA_SKINNING;
MmsDx12DeformerSkinningV1 view{{sizeof(view), 1, 0}, i, MMS_DX12_SKIN_BIND_VERTICES};
const auto status = frame.queryData
    ? frame.queryData(frame.dataContext, {key, sizeof(key) - 1}, &view, sizeof(view))
    : MMS_E_UNSUPPORTED;
```

`i` 是范围下标，可能与 `modelSlot` 不同。用空指针和大小 0 探测查询支持情况。实际读取时提供完整的 80 字节结构。失败时输出保持原值，只有 `MMS_OK` 后才可借用资源。对各缓冲按下表计算元素下标，使用 `ByteAddressBuffer` 时还需乘以对应字节步长。

| 字段 | 元素及步长 | 寻址与状态 |
|---|---|---|
| `vertices` | `MmsDx12SkinVertexV1`，192 字节 | `frame.ranges[i].vertexOffset + localVertex`。已应用顶点和 UV 变形、模拟或网格缓存补丁。`NON_PIXEL_SHADER_RESOURCE` |
| `bones` | `MmsDx12SkinBoneV1`，208 字节 | 当前顶点中的有效骨骼编号已包含 `boneOffset`，检查其落在本模型的 `boneCount` 范围内。`GENERIC_READ` |
| `bindVertices` | 同顶点布局，192 字节 | 仅设置 `MMS_DX12_SKIN_BIND_VERTICES` 时提供。以 `localVertex` 读取原始位置和 UV。有效骨骼及材质编号是模型局部值，访问整帧数据时分别加 `boneOffset` 和 `materialOffset`。`GENERIC_READ` |

`type & 255` 依次为 BDEF1、BDEF2、BDEF4、SDEF、QDEF 和模拟顶点。忽略未使用的分量和 -1 骨骼编号。BDEF2、SDEF 使用 `weights.x` 与 `1 - weights.x`。模拟顶点已替换位置和法线。若设置 `MMS_DX12_SKIN_POSITION_OVERRIDE`，最终位置取 `center.w`、`r0.w`、`r1.w`。骨骼矩阵使用行向量，平移位于第四行，表示蒙皮变换。PMD 的顶点材质值表示模型材质基址，三角形归属应通过[材质区间](#dx12-变形器材质区间)查询。

所有指针仅供当前回调录制只读 SRV。禁止映射、切换资源状态、释放、跨队列使用或缓存地址。宿主保活至 GPU 执行完毕。仅需当前帧时将 `flags` 置零，避免创建绑定姿势副本。

#### DX12 变形器材质区间

[`mms.compute.deformer` 1.0](include/mms/dx12_deformer.h) 的 `POST_SKIN` 回调通过 `MmsDx12DeformerFrameV1.queryData` 提供 `MMS_DX12_DEFORMER_DATA_MATERIALS`。已有帧表仍为 144 字节，模型范围仍为 48 字节。只有变形器可以查询该标识。视口、图层和后处理入口不提供这份排序前的视图。

```cpp
// frame is the current MmsDx12DeformerFrameV1, i indexes frame.ranges.
constexpr char key[] = MMS_DX12_DEFORMER_DATA_MATERIALS;
MmsDx12DeformerMaterialsV1 view{{sizeof(view), 1, 0}, i};
const auto status = frame.queryData
    ? frame.queryData(frame.dataContext, {key, sizeof(key) - 1}, &view, sizeof(view))
    : MMS_E_UNSUPPORTED;
```

- `rangeIndex` 是 `frame.ranges` 的数组下标。成功后 `materials[0..materialCount)` 对应同一模型的原始材质序号。空段保留序号，所有区间按顺序连续覆盖该模型的索引范围。
- `indexOffset` 和 `indexCount` 都以整个索引缓冲中的 `uint32_t` 元素计。仅在目标模型范围内读 `view.indices[part.indexOffset + j]`。这些值已经包含顶点基址。转为模型局部顶点编号时，先校验顶点属于该范围，再减 `vertexOffset`。
- 只有 `MMS_OK` 且传入了输出结构时才能读取这两个数组。它们都是只读借用，当前回调结束后不得继续使用。跨帧复用派生数据时应同时校验设备代次、完整对象引用、模型槽位、顶点及索引范围和 `topologyRevision`。该值覆盖索引内容和材质分界，独立于 `mms.scene` 绑定快照的同名字段。按材质名称匹配时还须检查场景的材质修订和待刷新通道。
- 空输出与大小零用于探测支持。输出结构大小参数错误或范围越界返回 `MMS_E_ARGUMENT`，结构头不符返回 `MMS_E_VERSION`。未知标识返回 `MMS_E_UNSUPPORTED`。失败保持调用者输出不变。没有查询入口或不支持该标识时可用绑定快照恢复材质归属。其他失败应跳过无法验证的局部选区。

#### 绑定快照的修订号

先用完整 `MmsObjectRef`（ID 和代次）匹配对象，再比较同一字段的修订号。不要假定修订号连续。`MmsObjectV1` 在 `MMS_STAGE_BIND` 提供以下信息。

| 字段 | 反映的变化 |
| --- | --- |
| `structureRevision` | 名称、来源路径、可见性、槽位、绘制顺序、绑定骨骼及已捕获的物理和 Morph 定义 |
| `meshRevision` | 顶点、三角形及绑定权重 |
| `materialRevision` | 材质及纹理描述，包括已观察到的缓存失效 |
| `poseRevision` | 绑定姿势固定为 `1`，不能用于判断播放姿势是否变化 |

`MmsSnapshotV1.structureRevision` 汇总场景对象集合和上述绑定数据的变化。宿主接入共享编辑历史时，快照的 `sceneRevision` 取编辑历史修订号。直接修改绑定数据不保证改变编辑历史。

几何、骨骼与定义通道在实际捕获时检测。首次观察建立基线，单纯增加查询通道不推进修订号。未读取的通道保留上次观察结果，获取失败不提交本次观察。传入 `query.objects` 时，宿主仍扫描槽位并检查身份、可见性和绘制排名。只有选中对象需要转码名称和路径、按需构造骨骼或计算通道摘要。快照按场景顺序返回，旧租约保持原内容。

在 UI 线程上调用 `queryRevisions(context, object, kind, slot, &out)`，按固定槽位读取一个对象的绑定修订号。`slot` 来自该对象的 `MMS_CHANNEL_DRAW_ORDER`，范围为 0 到 254。每次校验完整对象 ID 和代次。查询不注册身份、不创建租约、不遍历模型或转码，单对象成本为 O(1)。调用前检查函数指针并初始化 `out.h = {sizeof(out), 1, 0}`。C++ 可使用 `SceneServices::QueryRevisions`。

`MmsSceneRevisionsV1` 在 x64、pack(8) 下为 88 字节，除上述四项外还提供以下字段。

| 字段 | 用法 |
| --- | --- |
| `observedChannels` | 已建立基线的通道。首次被过滤掉的对象仅观察绘制顺序。读取绑定也观察骨骼和网格，读取纹理也观察材质。单读绘制顺序不访问骨骼表。 |
| `dirtyChannels` | 已观察通道中需要重采的部分。写入后可先置位，成功重采后再根据实际内容更新修订号。 |
| `topologyRevision` | 顶点数、三角形索引或三角形的材质归属变化。 |
| `vertexRevision` | 绑定顶点数据变化。 |
| `bindingRevision` | 骨骼引用、权重类型或权重数据变化。 |
| `textureRevision` | 纹理标识、路径、资源描述或缓存修订变化。判断材质关联还需比较 `materialRevision`。 |

复用缓存前先确认身份、槽位与缓存一致，再检查 `(observedChannels & required) == required` 且 `(dirtyChannels & required) == 0`，最后比较依赖的修订号。未观察的细分修订为零。首次获取或任一条件不满足时重新获取所需通道，必要时重新枚举槽位。若只重采部分对象，传入 `query.objects` 过滤器。失败不能继续套用旧的局部掩码。

无已发布基线时返回 `MMS_E_NOT_READY`，空槽或已发布引用不匹配返回 `MMS_E_STALE`。非 UI 线程返回 `MMS_E_THREAD`，递归查询或与获取快照相互重入返回 `MMS_E_BUSY`。无效参数和错误的输出头返回 `MMS_E_ARGUMENT`。所有失败保留调用者输出。

宿主在已接入的原生名称、来源路径、Toon 文件名表、物理定义和附件资源提交点标记变化，也检查可见性、绘制顺序、表地址、计数和纹理缓存代次。增删模型或附件可能改变另一类对象的绘制排名。替换共享数据表后，仅读取网格会保留待刷新的权重，仅读取材质会保留待刷新的三角形归属和纹理。绕过宿主通知的同地址原地写入只能在下次实际捕获相应通道时发现。绑定探测不能代替动画、物理求值或外部插件的写入通知。

物理记录是原始绑定配置。刚体 world 为初始世界矩阵，bodyToBone 将刚体世界矩阵还原为绑定骨骼世界矩阵。速度为零；inertia 是刚体局部坐标的 3×3 惯性矩阵，mode=0 的有效惯性为零，mass 保留源配置。mode 的 0、1、2 分别对应跟随骨骼、动态、动态并保留骨骼位置的原生模式。group 是碰撞组编号，collisionMask 保留宿主的碰撞掩码。

形状 kind 的 0、1、2 对应球、盒、Y 轴胶囊。size 分别为半径、三个半尺寸、半径与圆柱段高度。关节当前为六自由度弹簧，frameA/frameB 位于各自刚体局部坐标。限位、弹簧、连接体碰撞策略和阻尼遵循原生配置；当前原生弹簧阻尼参数为 Bullet 2.75 的 1。缺失连接刚体的关节返回 NOT_READY。复合形状、软体、其他关节及实时物理后状态尚未发布。

Morph 的 value 在绑定阶段为零。kind 决定 elements 的类型，所有目标引用均为稳定 ID；不能把 elements 强制解释成同一种数组。

| kind | 元素记录 | 含义 |
| --- | --- | --- |
| 0 | `MmsMorphGroupElementV1` | 子 Morph ID 和权重。 |
| 1 | `MmsMorphVertexElementV1` | 顶点 ID 和位移。PMD 的第一个 base Morph 带 `MMS_MORPH_BASE`，其 offset 是绝对基准坐标。 |
| 2 | `MmsMorphBoneElementV1` | 骨骼 ID、位移和 xyzw 四元数。 |
| 3–7 | `MmsMorphUvElementV1` | 普通 UV 及四组附加 UV，各含目标顶点 ID 和 float4 偏移。 |
| 8 | `MmsMorphMaterialElementV1` | 材质 ID、operation=0 乘法或 1 加法，以及颜色、边缘和纹理系数。空材质 ID 表示全部材质。 |
| 9 | `MmsMorphFlipElementV1` | 与分组条目共用布局。按原始顺序保存目标表情 ID 和替换权重，保留重复目标。 |
| 10 | `MmsMorphImpulseElementV1` | 刚体 ID、局部标记、线速度向量和角冲量向量。刚体 ID 全零对应 PMX 的 -1，条目仍保留。 |

flags 中 `MMS_MORPH_PANEL_MASK` 对应原生面板分类，右移 `MMS_MORPH_PANEL_SHIFT` 后得到 0–4。PMX 2.1 的翻转和冲量分别使用 `MMS_MORPH_FLIP` 和 `MMS_MORPH_IMPULSE`。附件的骨骼、Morph 和物理数组为空，这是已实现通道没有对应元素。

只取 `MMS_CHANNEL_MORPHS` 也可得到目标刚体 ID。需要刚体定义时在同一请求中加入 `MMS_CHANNEL_RIGIDS`。冲量条目在 x64 下为 48 字节，`local` 为 0 表示世界坐标、1 表示刚体局部坐标。三个 `velocity` 和三个 `torque` 分量保留文件原值，尚未乘权重或做坐标变换。两组向量均为零的重置条目仍占原有位置。空数组保留类型和步长。非有限值、无效引用、非法局部标记及缺失的非空数组会导致绑定快照获取失败。无法识别的类型返回 `MMS_E_UNSUPPORTED`。

已采样的模型更换表情表或刚体表时，`queryRevisions` 会将依赖这些表的通道标为待重采。仅重采表情仍保留其他通道的待更新位。轮询只检查表地址和数量等来源信息。原地更改载荷需要宿主通知失效，重新采样时再按内容更新结构修订号。保存 ID 时同时保留模型和代次，嵌套数组只在当前快照有效期内使用。参见[定义、权重与释放验证](../../docs/records/abi-morph21-2026-12-17.md)。

## 工程数据

编辑事务和插件可选择的单次/多次撤销规则见[编辑事务参考](edit.md)。完整配置普通宿主已开放 `mms.edit` 1.0；工程序列化服务已可使用。

完整接口见 [storage.h](include/mms/storage.h)，注册和回调约束见[工程序列化参考](storage.md)。插件通过 `registerProvider("mms.serializer", pluginId, &table, sizeof table, &handle)` 注册自己的 `MmsSerializerV1`，不直接写 PMM 或配套文件。每个插件 ID 只允许一个序列化器。

`prepareLoad` 只准备候选数据，`commitLoad` 才替换当前状态。新建工程及没有该插件记录的工程传入 schema=0 和空数据，插件必须将其解释为默认状态。正常保存返回非零 schema 和原始字节；宿主复制后恰好调用一次 `releaseBytes`。所有回调和 storage 操作均在 UI 线程执行。

`PROJECT_OPENED`、`PROJECT_SAVED` 在原生加载或保存成功后排队发送，payloadVersion=1，payload 指向 `MmsProjectEventV1`。路径为 UTF-8，projectId 为不透明 ID，revision=0 表示本事件尚不提供统一编辑修订号。插件需要保留路径时自行复制。自动备份不改变当前工程路径、保存状态或 dirty 标记，也不发送 `PROJECT_SAVED`。

## 验证

在已配置的 Windows 现代档构建目录运行对应的插件契约测试。Win7 使用其独立构建目录。

```powershell
cmake --build build/modern --config Release --target plugin_abi_tests
ctest --test-dir build/modern -C Release -R '^plugin_abi_contract$' --output-on-failure
```

契约测试覆盖清单、路径、依赖排序、版本协商、参数拒绝、只读快照、线程边界、UI 队列和停止过程。`tests/plugins/host_smoke.py` 在独立目录隐藏启动实际 MMS，验证原文件名及中文文件名下的菜单和工具栏调用。实际设备、Win7 及 AMD 兼容性另行验收。

刷新专项与普通 CTest 契约分开运行。[run_refresh_checks.py](../../tests/plugins/run_refresh_checks.py) 依赖 Windows 和 pywin32，参数依次为 `plugin_abi_tests.exe` 路径、`lifecycle.dll` 路径与尚不存在的输出目录。运行器在不激活的私有桌面执行 `--refresh-only`，验证队列与真实 Manager，写入 `result.log`、`plugin.log` 和 `report.json`。隐藏目标只验收失效操作完成及没有同步绘制，不要求 Windows 为隐藏窗口保留可查询区域。
