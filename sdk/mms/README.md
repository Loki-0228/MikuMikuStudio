# MMS 插件 SDK

可以使用本 SDK 制作、发布和销售 MMS-ABI 插件。随插件分发 SDK 接口或封装，以及使用其他插件或素材时的商用条件，见[本体许可](../../LICENSE)。

本 SDK 为 Windows x64 C ABI 1.0。宿主将 `MmsHostV1` 传给插件，插件只通过函数表访问服务。主 EXE 改名不影响入口解析。插件无需链接宿主、MMSAdapter 或 MMHack 的导入库。

[`mms.scene.evaluate`](evaluation.md) 提供通道采样和独立场景帧，包含骨架、CPU 蒙皮网格与同源材质数值。[1.7 的 C 接口](include/mms/evaluation.h)追加冻结的运行时材质路径与 Toon 引用，不提供纹理像素。场景帧使用与 BIND 一致的身份及共同的句柄、额度和停止规则。[独立刚体仿真](physics-simulation.md) 可使用 1.32 的冻结冲量输入，并由物理服务 1.4 生成包含刚体反馈的骨架和网格帧。公共动作层与最终渲染画面继续补齐。

骨架场景的 C++17 便利封装见[求值参考](evaluation.md#c17-便利封装)。它包装相同的 C 表与句柄，并提供来源、帧的显式释放与保留操作。

`SceneSnapshot` 和 `LayoutSnapshotLease` 已持有句柄时，再次获取返回 `MMS_E_BUSY`，原快照及借用数据保持有效。转移句柄时调用 `target.TransferFrom(source)` 并检查返回值；失败时两侧句柄保持不变。接口只接受具名源对象。原先使用移动赋值的插件需要改为调用 `TransferFrom`；移动构造仍可用。

`LayoutServices::AcquireSnapshot` 成功后，`LayoutSnapshotLease::value()` 提供同一宿主快照的 `uiRevision`、`geometryRevision` 和只读 `items`。按 `items.stride` 读取每条 `MmsUiLayoutItemV1`；其中元素 ID 也由该租约保活。移动和转移会把描述一起交给新持有者；释放或分离后，原包装对象不再提供几何；任何复制出的视图也只在原宿主句柄释放前有效。手动接管裸句柄时只有句柄可用。获取和显式释放仍须在宿主 UI 线程上执行，析构不会调用宿主。

基础 UI 的类型化与声明式封装已提供，见 [C++17 界面注册 SDK](cpp-ui.md)。`UiServices`、`RegistrationBundle` 和 `CommandUi` 包装同一套 C ABI，复杂插件继续操作原始句柄。

[自动刷新订阅](refresh-subscriptions.md)为已有 DATA binding 安排来源发布后的刷新，复用原对象、队列和阶段。C++17 `RefreshSubscriptionServices` 包装同一 C 服务。[原创计数示例](examples/auto_refresh/plugin.cpp)展示延迟绑定、数据发布与按钮状态更新。

[范围自动订阅](scoped-refresh-subscriptions.md)通过服务 1.1 将触发 binding 与原种子分开，驱动注册子树或显式依赖图。C++17 `ScopedRefreshSubscriptionServices` 仍操作同一订阅句柄；1.0 表及 SELF 能力保持。

[原属性自动刷新](property-refresh.md)为原生 INPUT 监听原属性通知，也可按实际能力跟随共同历史。C++17 `PropertyRefreshServices` 组合原目标与属性引用；显式 DATA binding 仍优先。

[原属性范围刷新](scoped-property-refresh.md)通过同一服务 1.1，将原属性通知和明确选择的共同历史发布传播到注册子树或显式依赖图。`ScopedPropertyRefreshServices` 操作同一属性、种子及订阅句柄，成员 INPUT 读取各自当前属性，显式 DATA binding 按成员优先。

[C++17 刷新 SDK](cpp-refresh.md)提供 `RefreshServices` 和可移动的 `RefreshTicket`，封装目标查询、整目标或局部矩形重绘及取消、释放。`RelayoutCurrent` 和 `RefreshStateLayout` 组合原 C 请求，实现保留布局的重排及按钮收缩恢复；`RefreshSubtree` 及便利方法使用同一注册树提交子树请求。票据仍为原 C 句柄，可以移交给低层代码。

[控件状态内容 SDK](state-content.md)在原按钮及 INPUT 的 STATE 阶段包装标签、说明与禁用原因提供者。INPUT 的 `WriteInput` 继续包装同一 C 表、builder 和票据，并可收紧启用、只读和可见状态。简单插件注册提供者后提交 STATE 与 LAYOUT 组合，需要低层控制时继续使用同一对象。

[INPUT 默认 DATA](input.md#布局刷新和卸载)直接重读已注册属性，无需另建来源绑定。活动草稿、最新规范值与草稿起点分别保留，临时失败不丢输入。`RefreshPropertyCurrent` 和 `RefreshPropertyElementCurrent` 仍调用原刷新 C 表。

[属性扩展行](../../docs/records/abi-property-mount-2026-10-21.md) `mms.properties.main.extensions` 已支持 BUTTON、GROUP、SEPARATOR 和 INPUT。它位于主视口下方、本体底部参数区上方，与原工具栏共用对象身份、布局及刷新队列。C 接口填写 `parentId`，C++ 声明填写对应 `parent`；先通过 `acquireAnchors` 查询实际位置。空区域不占高度，命令溢出菜单仍只支持原工具栏。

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

将生成的 `hello_menu.dll` 放入 `<MMS目录>/PLUGINS/examples/hello/` 即可。示例已将插件描述编入 DLL；旁边的 `plugin.json` 只用于兼容旧宿主，可以不随新版安装包分发。该路径深度为 2，默认可以发现。`PLUGINS/config.json` 中的 `maxDepth` 以根目录为 0，配置 0 只扫描根目录的 DLL 和 `*.plugin.json`。修改已经加载的 DLL 后重启 MMS。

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

导出未修饰名称 `MMSPluginGetApi`，使用示例的 `.def`。入口检查版本与输出容量，失败不修改输出，成功只写完整的 V1.0 前缀。不要在 DllMain 中请求宿主服务。

宿主在 UI 线程调用 `create`、`start`、`onEvent`、`stop`、`destroy`。`create` 的路径和字符串为调用期间借用数据，需要长期保留时自行复制。`start` 失败仍会调用 `stop`，清理已经注册的项目。`create` 失败必须清理未发布的实例，并将输出设为 NULL。

`enqueueUi` 可以从工作线程调用。返回成功后，run 与 cancelled 恰好调用一个，均在 UI 线程执行。取消执行中的任务返回 BUSY，完成后的句柄返回 NOT_FOUND。停止时拒绝新任务和对停止中插件的新命令调用。`stop` 不可阻塞 UI 等待工作线程；尚未排空时返回 BUSY。宿主保留实例、服务上下文和 DLL，不强制卸载。

工程数据准备或只读回调期间，任务留在队列，退出后通过延后调度自动恢复。回调不得等待同一 UI 队列中的任务完成。恢复时仍须检查对象身份及工程修订，入队不锁定场景。每次分发最多处理 64 个任务；取消和停止不会使同一任务重复调用。

## 当前服务

此表描述本分支完整增强配置已经接入的能力。原始 `mmd932` 兼容 profile 继续禁用产品内 ABI 运行时，独立契约测试通过不表示该 profile 加载插件。完整工作包及未验收项见[实现记录](../../docs/PLUGIN_ABI_IMPLEMENTATION.md)。

| 服务 | 当前范围 |
| --- | --- |
| `mms.ui` 1.0 | 命令、菜单项、工具栏及属性扩展行的 BUTTON、GROUP、SEPARATOR、INPUT；元数据更新；只读属性；快照租约；命令参数、范围与选项校验；布局修订检查、指定顺序移动、创建与删除空组、显示、首选尺寸、快捷键及恢复。 |
| `mms.ui.catalog` 1.0 | [UI 只读目录](ui-catalog.md)：原注册树、主窗口已物化菜单及已登记控件；原元素句柄、角色、已知字段、范围、实例和工程代次；不可变快照与单项解析。C++17 包装调用同一底层服务。完整本体目录及原生命令写入仍未开放。 |
| `mms.ui.surface` 1.0 | 菜单、工具栏、工作区页签和属性扩展行的 anchor 查询；各位置通过 allowedKinds 声明范围。原生子窗口工厂、多个视图、尺寸、隐藏、焦点与销毁仍遵守原挂载限制。 |
| `mms.ui.layout` 1.0 | 默认布局提示、事务内用户覆盖、实际几何快照；行、列、换行和网格；伸缩、上下限、隐藏占位；工具栏 BUTTON、GROUP 和 SEPARATOR 可通过 `MMS_UI_OVERFLOW_MENU=3` 选择命令溢出菜单；`mms::sdk::LayoutServices`／`LayoutSnapshotLease` C++17 封装。 |
| `mms.ui.layout` 1.1 | 在 1.0 之上追加[布局撤销历史](layout-history.md)：查询撤销/重做能力与深度，撤销或重做保存的布局偏好快照；仅进程内、上限 32；`mms::sdk::LayoutHistoryServices` C++17 封装。旧宿主的版本报头兼容说明见该页。 |
| `mms.ui.layout.session` 1.0–1.2 | [C 布局会话表](include/mms/layout_session.h)和[同一对象的 C++17 封装](include/mms/cpp/layout_session.hpp)。1.0/1.1 使用 88 字节表，1.2 使用 128 字节表；会话只在现有能力、身份、挂载和权限范围内工作，不打开 DOCK、跨挂载根或本体控件写入。 |
| `mms.ui.refresh` 1.0 | 同插件注册对象的 SELF、SUBTREE、显式 DEPENDENTS 异步刷新。GROUP 无 SELF 绘制区；各成员按 DATA、STATE、一次 LAYOUT、REPAINT 执行，使用原 handle、票据和队列。SUBTREE 支持局部坐标映射；DEPENDENTS 排除种子、按拓扑顺序处理可达目标，使用整目标损伤。两种集合 DATA 原子捕获来源版本，sourceRevision=0 表示集合。 |
| `mms.ui.refresh.dependencies` 1.0 | 同客户端原目标间的显式 DAG。循环检测、配额、图版本及生命周期失效共用原刷新队列；[C ABI 与 C++17 封装](refresh-dependencies.md)使用同一边句柄。显式 DATA 来源可通过订阅服务 1.1 自动传播。 |
| `mms.ui.refresh.subscribe` 1.0、1.1 | 1.0 为原 binding 提供 SELF 自动刷新。1.1 追加范围登记及扩展状态，使用原 GROUP 或其他目标作种子，按 SUBTREE 或 DEPENDENTS 执行单张复合票据；已接受来源集合不受后续发布改写。见[范围参考](scoped-refresh-subscriptions.md)。 |
| `mms.ui.refresh.property` 1.0、1.1 | 1.0 提供原 INPUT 的 SELF 通知和共同历史跟随。1.1 追加独立种子的 SUBTREE、DEPENDENTS 及工作代次查询；成员显式 binding 优先。见[原属性范围刷新](scoped-property-refresh.md)。 |
| `mms.ui.refresh.bind` 1.0 | 本插件不可变来源、来源版本、目标绑定、只读显示准备及显示租约；工作线程发布，原刷新队列消费。 |
| `mms.ui.refresh.state` 1.0 | 本插件已有宿主按钮及 INPUT 的文案、说明及禁用原因；INPUT 可进一步限制启用、只读与可见状态。短命 builder 单次复制，在原 STATE 阶段应用，原 LAYOUT 使用已发布文案量测。附加服务表不改变旧刷新 ABI。 |
| `mms.scene` 1.0 | 当前唯一 104 字节表提供阶段 0 的不可变对象及通道快照、PMM 身份、具名纹理的[独立 CPU 图像](render-image.md#读取场景纹理)、当前编辑器开关、[实时对象枚举和附件父绑定](#实时对象枚举与附件父绑定)，以及按稳定引用复制 UTF-8 的[名称服务 `readName`](scene-names.md)和[原始来源路径 `readSourcePath`](source-paths.md)。阶段 1–4 返回 UNSUPPORTED。 |
| `mms.scene.edit` 1.0 | [当前唯一的完整 72 字节函数表](edit.md#场景对象编辑-10)提供[删除附件](edit.md#附件删除)、[导入附件](edit.md#附件导入)、[删除模型并解除相关外亲](edit.md#模型删除)、[按 UTF-8 路径导入模型](edit.md#模型导入)、[单项父绑定](edit.md#附件父绑定编辑)及[整批父绑定原子编辑](edit.md#附件父绑定批量编辑)。`setAccessoryAttachments:56`、`readEditSource:64`；后者只供宿主内部桥读取借用来源，不授予 UI 写权限。批量／来源路径已在[受控旧命令父字段范围](../../docs/abi/facade-parent-write.md)完成 CPU 与普通宿主验证，不代表任意旧字段写入或完整插件兼容。 |
| `mms.scene.evaluate` 1.0–1.35 | [冻结动作与骨架场景求值](evaluation.md)提供通道采样、独立骨架帧、CPU 蒙皮网格、材质数值与引用，以及相机、骨骼和表情的登记键快照与有符号区间写回。1.16–1.20 提供相机自由曲线、相机变换和负帧场景帧。1.21–1.25 提供灯光、自阴影和重力的冻结采样及写回。1.26–1.31 提供附件冻结登记键、同源变换和自由曲线读写。1.32 开放冻结场景帧的 PMX 2.1 冲量输入，1.33 和 1.34 分别开放跨模型非负及有符号骨骼区间登记。1.35 开放冻结附件网格和放置变换。 |
| `mms.render` 1.0–1.2 | [设备代次与资源租约](render.md)。设备代次、丢失状态和设备租约，附 C++17 `mms::sdk::RenderServices`／`RenderLease`。1.1 提供成功呈现后的每帧回调，1.2 提供帧开始和结束阶段回调。 |
| `mms.render.dx12.postprocess` 1.0–1.1 | [原生 DX12 有序后期](dx12-viewport.md#编辑预览有序后期)。多个插件按优先级录制独立命令列表。1.1 可选入[视频、图片序列和单张导出](dx12-viewport.md#导出最后一次采样后的有序后期)，每帧在最后一次采样后运行。 |
| `mms.render.dx12.readback` 1.0 | 在当前命令列表上排入缓冲区读回，随后按票据查询或复制完整的 CPU 字节。[调用契约与额度](dx12-readback.md) |
| `mms.render.image` 1.0 | [CPU 图像租约](render-image.md)提供不可变像素复制及映射/释放；不是 GPU 互操作或最终渲染器。 |
| `mms.physics.backend` 1.0–1.5 | [物理求解器注册](physics-backend.md)、功能探测、场景与子步输入、结果回写、软体世界隔离及销毁；1.3 追加可选的步进时序属性（时间轴速度、步率、参数参考率），1.4 追加引擎专属设置 schema 的渲染、应用与按引擎持久化，1.5 追加可选的 create 场景网格派生凸包点云。 |
| `mms.physics.simulation` 1.0–1.6 | [独立刚体仿真](physics-simulation.md)提供固定步长、冲量和运动学输入、暂存结果、提交、丢弃与重置。1.1–1.5 逐步开放工程捕获、骨骼驱动、物理后场景求值和可登记的烘焙键。1.6 增加可查询、取消和读取结果的宿主后台刚体烘焙。 |
| `mms.mesh.export` 1.0–1.5 | [冻结网格导出与工程缓存](mesh-export.md)支持同步和后台 ABC、取消、独立刚体预滚及物理网格输出。1.3 和 1.4 提供模型及附件的工程网格缓存候选与可撤销发布。1.5 增加私有播放世界的刚体和软体模型缓存。 |
| `mms.settings` 1.0 | [插件全局设置](settings.md)：可选能力 `settings.global`，按清单 ID 隔离，在安装目录的 MMS 设置中进行只读复制和带基线的增量合并。C++17 `mms::sdk::SettingsServices` 调用同一服务。 |
| `mms.storage` 1.0–1.1 | 任意插件通过 `mms.serializer` 与工程同步保存和恢复数据。1.1 增加最终保存路径、保存类型及本次请求的提交结果。[插件工程数据](storage.md) |
| 其他服务 | 尚未接入，`queryService` 返回 NOT_FOUND。 |

可写属性的[暂存及事务桥](property-stage.md)已在受控编辑宿主中实现，仍使用原 `mms.ui` 表及属性身份。[声明式 INPUT](input.md)及同对象 C++ 包装已接入工具栏、属性扩展行、左右侧栏及各根下的 GROUP，包含草稿、取消、重绑和共同历史。普通宿主查询 `mms.edit` 返回 NOT_FOUND，属性暂存返回 NOT_READY，INPUT 显示为只读。DOCK 返回 UNSUPPORTED。时间线内部和状态栏挂载点尚未开放，全部本体控件及命令也尚未登记。[布局撤销历史](layout-history.md)已提供进程内保存偏好的撤销/重做，不包含用户热键、拓扑变更或持久化历史。未支持的操作不会返回成功。

布局事务的用户覆盖由宿主保存，重启或 EXE 改名后按稳定 ID 恢复。缺失插件的配置继续保留。保存位置、默认值合并和失败行为见[界面布局保存](ui-preferences.md)。

需要布局提示时，元素声明 `MMS_UI_LAYOUT`，使用 `layout.setDefaultHints`。用户通过 `stageHints` 设置的覆盖值不会被后续默认值覆盖。布局快照仅枚举有 LAYOUT 能力的元素；新 UI 修订的 HWND 几何尚未完成或布局失败暂停时返回 NOT_READY。旧快照租约不会被后续布局修改，失败不承诺回滚已移动的 HWND。

工具栏溢出使用 `MmsUiLayoutHintsV1.overflow=MMS_UI_OVERFLOW_MENU`，不增加服务表或注册对象。当前只接受 `mms.toolbar.main.extensions` 下的 BUTTON、GROUP、SEPARATOR，祖先只能是该工具栏及 GROUP。空间不足时，后序命令进入「更多」菜单；空间恢复时，原按钮 HWND 和元素 handle 继续使用。菜单项引用原命令，沿用状态、权限和卸载规则。分组、`MMS_HINT_KEEP_TOGETHER`、旧宿主回退及完整边界见 [C++17 布局参考](cpp-ui.md#工具栏命令溢出)。状态：**本机已验证**（完整配置 21／21、原始兼容配置 18／18、ABI 契约重复 6／6）；验收证据见 [UI 框架记录](../../docs/records/abi-ui-framework-2026-10-19.md)。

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

完整 `MmsSceneApiV1` 当前大小为 104；这三个函数指针的偏移仍依次为 64、72、80，独立可选的 [`readName`](scene-names.md) 位于 88，[`readSourcePath`](source-paths.md) 位于 96。查询完整的唯一 1.0 表，拒绝旧 96 字节及更小前缀，不按历史 minor 回退。`MmsObjectRef` 包含稳定的 128 位 `id` 和非零的运行时 `generation`，不暴露宿主指针或槽位。单记录输出的 `h` 必须先初始化为 `{sizeof(记录类型), 1, 0}`；批量输出数组不需要预先初始化每项的头。成功复制完整记录，任意失败均保持整个调用者输出不变，包括整个批量数组。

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

[`readSourcePath`](source-paths.md) 在当前 104 字节表的偏移 96，按当前 `MmsObjectRef` 复制宿主保留的原始来源路径。`MmsSceneSourcePathInfoV1` 为 16 字节（`h:0`、`utf8Bytes:8`），文本由调用者动态分配，载荷上限 1 MiB。仅在 UI 线程读取，不获取场景或几何快照、不查文件存在性，也不规范化路径。名称和路径读取各自可选，并共享重入保护；失败不改描述或文本输出。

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

具名文件纹理的 `revision` 随宿主纹理缓存失效而变化。同尺寸重载也能被观察到，其他纹理的重载也可能使它改变。旧快照在租约有效期内保留捕获时的描述。宿主对已查询的网格、绑定、材质和纹理通道分别检测变化，更新结构修订号。单纯切换查询通道不会增加修订号。工程编辑事务尚未发布，后续写入必须统一提交修订和撤销记录。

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

flags 中 `MMS_MORPH_PANEL_MASK` 对应原生面板分类，右移 `MMS_MORPH_PANEL_SHIFT` 后得到 0–4。翻转和冲量 Morph 尚未发布，遇到这些种类返回 UNSUPPORTED。附件的骨骼、Morph 和物理数组为空，这是已实现通道没有对应元素。

## 工程数据

编辑事务和插件可选择的单次/多次撤销规则见[编辑事务参考](edit.md)。该服务尚未向宿主插件开放；工程序列化服务已可使用。

完整接口见 [storage.h](include/mms/storage.h)，注册和回调约束见[工程序列化参考](storage.md)。插件通过 `registerProvider("mms.serializer", pluginId, &table, sizeof table, &handle)` 注册自己的 `MmsSerializerV1`，不直接写 PMM 或配套文件。每个插件 ID 只允许一个序列化器。

`prepareLoad` 只准备候选数据，`commitLoad` 才替换当前状态。新建工程及没有该插件记录的工程传入 schema=0 和空数据，插件必须将其解释为默认状态。正常保存返回非零 schema 和原始字节；宿主复制后恰好调用一次 `releaseBytes`。所有回调和 storage 操作均在 UI 线程执行。

`PROJECT_OPENED`、`PROJECT_SAVED` 在原生加载或保存成功后排队发送，payloadVersion=1，payload 指向 `MmsProjectEventV1`。路径为 UTF-8，projectId 为不透明 ID，revision=0 表示本事件尚不提供统一编辑修订号。插件需要保留路径时自行复制。自动备份不改变当前工程路径、保存状态或 dirty 标记，也不发送 `PROJECT_SAVED`。

## 验证

```powershell
cmake --build build --config Release --target plugin_abi_tests
ctest --test-dir build -C Release -R '^plugin_abi_contract$' --output-on-failure
```

契约测试覆盖清单、路径、依赖排序、版本协商、参数拒绝、只读快照、线程边界、UI 队列和停止过程。`tests/plugins/host_smoke.py` 在独立目录隐藏启动实际 MMS，验证原文件名及中文文件名下的菜单和工具栏调用。测试通过不代表完整 P0–P6 或 Win7、AMD 真机验收完成。

刷新专项与普通 CTest 契约分开运行。[run_refresh_checks.py](../../tests/plugins/run_refresh_checks.py) 依赖 Windows 和 pywin32，参数依次为 `plugin_abi_tests.exe` 路径、`lifecycle.dll` 路径与尚不存在的输出目录。运行器在不激活的私有桌面执行 `--refresh-only`，验证队列与真实 Manager，写入 `result.log`、`plugin.log` 和 `report.json`。隐藏目标只验收失效操作完成及没有同步绘制，不要求 Windows 为隐藏窗口保留可查询区域。
