---
name: mms-plugin-sdk
description: 使用 MikuMikuStudio（MMS）原生插件 SDK（C ABI 1.0 与 C++17 封装）开发、调试与构建插件的查询入口。按插件需求定位入口导出、清单嵌入、服务表、头文件、参考文档与可编译示例。只沿相关链接读取。
---

# MMS 插件开发 SDK 查询入口

**从这里开始。** 根据插件要实现的功能选下面一行。先读「先查」的专题参考或总览，再核对「头文件与示例」中的精确结构体、签名与错误码。本文件面向独立分发的 SDK 包，所有链接相对 SDK 根目录解析；已读过的头文件和专题无需重复加载。

## 开发插件的四个基本原则

1. **只用 C ABI 1.0。** 宿主通过 `MMSPluginGetApi` 与插件握手，向 `create` 传入 `MmsHostV1`。查询所有服务统一传 `major=1, minor=0` 及完整结构体大小，不链接宿主 EXE，不使用历史次版本或前缀回退。清单中的 `abi.minMinor` 和 `requiresServices[*].minMinor` 固定为 `0`。
2. **先查能力再调用。** 服务是否可用取决于宿主构建档（Windows x64 完整档开放原生 ABI；`mmd932` 精简档不启用）、当前渲染后端（DX9/DX12）、设备状态和编辑门禁。查询或调用返回 `MMS_E_UNSUPPORTED`、`MMS_E_NOT_FOUND`、`MMS_E_NOT_READY` 或函数指针为 `NULL` 时，必须走降级路径，不得假定成功。
3. **严守线程、内存与生命周期边界。** `create`、`start`、`onEvent`、`stop`、`destroy` 与绝大多数服务均在宿主 UI 线程调用；工作线程通过 `MmsHostV1::enqueueUi` 回到 UI 线程。禁止在 `DllMain` 请求宿主服务；禁止跨 DLL 释放内存、传递 STL 对象或抛出 C++ 异常；所有租约、快照、刷新票据和订阅句柄必须在 `stop` 成功前释放，未排空后台任务时 `stop` 应返回 `MMS_E_BUSY`。
4. **C11 布局与 `/MT` 独立构建。** Windows x64 插件使用 MSVC（C++17 / C11）和 CMake 3.21+，默认 `/MT` 运行库，结构体按 `#pragma pack(8)` 对齐。所有带 `MmsHeader h` 的输入/输出结构体必须先初始化 `h = {sizeof(T), 1, 0}`。

## 按插件开发需求选择入口

| 开发需求与检索词 | 先查 | 头文件与示例 |
| --- | --- | --- |
| 入门、入口导出、生命周期、清单嵌入、CMake 构建、许可 | [SDK 总览与编译示例](README.md#编译示例) · [入口和生命周期](README.md#入口和生命周期) · [许可](LICENSE) | [plugin.h](include/mms/plugin.h) · [embed_manifest.cmake](cmake/embed_manifest.cmake) · [hello_menu](examples/hello_menu/CMakeLists.txt) · [plugin.def](examples/hello_menu/plugin.def) · [plugin.json](examples/hello_menu/plugin.json) |
| 菜单、命令、工具栏、属性扩展行、左右侧栏、INPUT 控件 | [C++17 界面注册](cpp-ui.md) · [声明式 INPUT](input.md) · [左右侧栏](side-mounts.md) · [属性暂存](property-stage.md) | [ui.h](include/mms/ui.h) · [cpp/ui.hpp](include/mms/cpp/ui.hpp) · [surface.h](include/mms/surface.h) · [hello_menu/plugin.cpp](examples/hello_menu/plugin.cpp) |
| 布局提示、溢出菜单、布局快照、临时会话、撤销、偏好保存 | [布局会话](layout-session.md) · [布局撤销历史](layout-history.md) · [界面布局保存](ui-preferences.md) · [UI 只读目录](ui-catalog.md) | [layout.h](include/mms/layout.h) · [layout_session.h](include/mms/layout_session.h) · [ui_catalog.h](include/mms/ui_catalog.h) · [cpp/layout.hpp](include/mms/cpp/layout.hpp) · [cpp/layout_session.hpp](include/mms/cpp/layout_session.hpp) |
| 异步刷新、DATA 绑定、依赖图、范围订阅、状态文案、属性刷新 | [刷新参考](refresh.md) · [C++17 刷新](cpp-refresh.md) · [数据刷新](data-refresh.md) · [状态文案](state-content.md) · [依赖图](refresh-dependencies.md) · [自动订阅](refresh-subscriptions.md) · [范围订阅](scoped-refresh-subscriptions.md) · [属性刷新](property-refresh.md) · [范围属性刷新](scoped-property-refresh.md) | [refresh.h](include/mms/refresh.h) · [refresh_binding.h](include/mms/refresh_binding.h) · [refresh_state.h](include/mms/refresh_state.h) · [refresh_dependency.h](include/mms/refresh_dependency.h) · [refresh_subscription.h](include/mms/refresh_subscription.h) · [property_refresh.h](include/mms/property_refresh.h) · [auto_refresh](examples/auto_refresh/plugin.cpp) |
| 自绘面板、几何坐标、指针捕获、触控/笔/触控板手势、视口 HUD 拾取 | [组件几何](ui-geometry.md) · [输入与手势](ui-input.md) · [HUD 交互与拾取](ui-hud.md) · [绘制层](ui-paint.md) · [工作区画布接管](ui-workspace.md) · [图像面板](image-panel.md) | [ui_geometry.h](include/mms/ui_geometry.h) · [ui_input.h](include/mms/ui_input.h) · [ui_pointer.h](include/mms/ui_pointer.h) · [ui_gesture.h](include/mms/ui_gesture.h) · [ui_hud.h](include/mms/ui_hud.h) · [ui_paint.h](include/mms/ui_paint.h) · [ui_canvas.h](include/mms/ui_canvas.h) · [ui_workspace.h](include/mms/ui_workspace.h) · [gesture_panel](examples/gesture_panel/README.md) · [image_panel](examples/image_panel/plugin.cpp) |
| 主题样式、快捷键、透明浮层/桌宠、进度条、壳层托管、Win32 滑块滚轮保护、本地化 | [SDK 服务总表](README.md#当前服务) · [Win32 滚轮保护](README.md) | [ui_style.h](include/mms/ui_style.h) · [ui_keymap.h](include/mms/ui_keymap.h) · [ui_overlay.h](include/mms/ui_overlay.h) · [ui_progress.h](include/mms/ui_progress.h) · [ui_shell.h](include/mms/ui_shell.h) · [localization.h](include/mms/localization.h) · [cpp/localization.hpp](include/mms/cpp/localization.hpp) · [win32_trackbar.hpp](include/mms/win32_trackbar.hpp) |
| 场景快照、修订探测、实时对象枚举、附件父绑定、名称与来源路径、拓扑映射 | [场景读取](README.md#场景读取) · [稳定名称](scene-names.md) · [原始来源路径](source-paths.md) · [求值与 C++ 封装](evaluation.md) | [scene.h](include/mms/scene.h) · [display_names.h](include/mms/display_names.h) · [evaluation.h](include/mms/evaluation.h) · [topology.h](include/mms/topology.h) · [cpp/scene.hpp](include/mms/cpp/scene.hpp) · [cpp/evaluation.hpp](include/mms/cpp/evaluation.hpp) |
| 场景编辑、编辑事务与共同撤销、导入/删除模型与附件 | [编辑事务与场景对象编辑](edit.md) | [edit.h](include/mms/edit.h) · [scene.h](include/mms/scene.h) · [cpp/edit.hpp](include/mms/cpp/edit.hpp) |
| 时间轴、选区、姿态、关键帧、插值曲线、动画层与帧时间换算 | [选区](selection.md) · [选区事件](selection-events.md) · [框选](timeline-marquee.md) · [姿态与关键帧](pose.md) · [时间轴坐标](ui-timeline.md) · [拖动选区](ui-timeline-edit.md) · [显示键拖动](ui-display-edit.md) · [曲线查询](ui-curve.md) · [曲线指针编辑](ui-curve-edit.md) · [曲线参数编辑](ui-curve-parameters.md) · [曲线设置](ui-curve-settings.md) · [骨骼曲线手柄](bone-curve-edit.md) | [timeline.h](include/mms/timeline.h) · [selection.h](include/mms/selection.h) · [pose.h](include/mms/pose.h) · [animation_time.h](include/mms/animation_time.h) · [animation_layers.h](include/mms/animation_layers.h) · [bone_curve_edit.h](include/mms/bone_curve_edit.h) · [bone_motion_curve.h](include/mms/bone_motion_curve.h) · [cpp/bone_motion_curve.hpp](include/mms/cpp/bone_motion_curve.hpp) |
| 渲染回调、后端查询、CPU 图像租约、DX12 视口/图层/后期/材质/深度/采样器/读回 | [渲染回调](render.md) · [CPU 图像租约](render-image.md) · [DX12 视口与后期](dx12-viewport.md) · [DX12 材质](dx12-material.md) · [深度交接](dx12-depth-transfer.md) · [默认采样器](dx12-sampler-defaults.md) · [静帧导出历史](dx12-export-history.md) · [缓冲区读回](dx12-readback.md) | [render.h](include/mms/render.h) · [viewport_backend.h](include/mms/viewport_backend.h) · [render_image.h](include/mms/render_image.h) · [dx12_viewport.h](include/mms/dx12_viewport.h) · [dx12_postprocess.h](include/mms/dx12_postprocess.h) · [dx12_material.h](include/mms/dx12_material.h) · [dx12_depth_transfer.h](include/mms/dx12_depth_transfer.h) · [dx12_sampler_defaults.h](include/mms/dx12_sampler_defaults.h) · [dx12_export_history.h](include/mms/dx12_export_history.h) · [dx12_readback.h](include/mms/dx12_readback.h) · [cpp/render.hpp](include/mms/cpp/render.hpp) · [cpp/dx12_viewport.hpp](include/mms/cpp/dx12_viewport.hpp) |
| DX9 材质/场景回调、导出上下文、D3D9 验证上下文、工程特效协作 | [D3D9 验证上下文](dx9-validation-context.md) · [SDK 服务总表](README.md#当前服务) | [dx9_material.h](include/mms/dx9_material.h) · [dx9_export_context.h](include/mms/dx9_export_context.h) · [dx9_validation_context.h](include/mms/dx9_validation_context.h) · [project_effects.h](include/mms/project_effects.h) |
| GPU/CPU 变形器、蒙皮输入与材质区间、参数轨道 | [DX12 变形器说明](README.md#dx12-变形器能力与执行) · [蒙皮输入](README.md#dx12-变形器蒙皮输入) · [材质区间](README.md#dx12-变形器材质区间) | [compute_deformer.h](include/mms/compute_deformer.h) · [dx12_deformer.h](include/mms/dx12_deformer.h) · [parameter_tracks.h](include/mms/parameter_tracks.h) |
| 物理求解器、软体步进、独立刚体仿真与烘焙、Alembic 网格导出与工程缓存 | [物理求解器](physics-backend.md) · [独立刚体仿真](physics-simulation.md) · [网格导出](mesh-export.md) | [physics_backend.h](include/mms/physics_backend.h) · [physics_simulation.h](include/mms/physics_simulation.h) · [mesh_export.h](include/mms/mesh_export.h) |
| 工程序列化、崩溃恢复、全局设置、宿主缓存目录、事件、任务、数据块与格式提供者 | [工程数据与恢复](storage.md) · [全局设置](settings.md) · [工程数据概述](README.md#工程数据) | [storage.h](include/mms/storage.h) · [recovery.h](include/mms/recovery.h) · [settings.h](include/mms/settings.h) · [cache.h](include/mms/cache.h) · [events.h](include/mms/events.h) · [tasks.h](include/mms/tasks.h) · [schema_data.h](include/mms/schema_data.h) · [format_provider.h](include/mms/format_provider.h) · [cpp/storage.hpp](include/mms/cpp/storage.hpp) · [cpp/settings.hpp](include/mms/cpp/settings.hpp) |
| 旧版 MMD 插件兼容、MMDFacade、MMEffect、9.26 / 9.32 共存与迁移 | [MMDFacade 兼容性说明](legacy-facade.md) | [SDK 总览](README.md) · [viewport_backend.h](include/mms/viewport_backend.h) · [dx9_material.h](include/mms/dx9_material.h) |

## 容易混淆的边界与常见坑

- **ID 命名规则**：插件 ID 和注册 ID 只允许小写 ASCII 字母、数字、`.`、`_`、`-`（长度 1–128）；注册元素/命令 ID 必须以 `pluginId + "."` 开头，`ownerPlugin` 必须等于 `create` 收到的 `MmsCreateInfoV1.pluginId`（免外部清单安装时由宿主分配 `auto.native.*`，不要硬编码）。
- **免外部清单 vs 嵌入清单**：宿主静态检查 DLL 导出 `MMSPluginGetApi`，扫描时不执行 `DllMain`。需要固定 ID、声明 `capabilities`（如 `settings.global`）或 `requiresServices` 时，使用 [embed_manifest.cmake](cmake/embed_manifest.cmake) 将 `plugin.json` 作为 `MMS_PLUGIN_MANIFEST_V1`（RCDATA）编入 DLL；外部同目录 `plugin.json` 优先于内嵌资源。
- **对象身份与代次**：场景对象由完整 `MmsObjectRef`（128 位稳定 `id` + 非零运行时代次 `generation`）标识，不能把槽位下标或内存地址当成身份。跨帧或重开工程后必须重新校验 `MmsObjectRef` 与修订号。
- **DX12 变形器坐标与资源借用**：`MmsDx12DeformerFrameV1` 的索引缓冲使用整帧顶点编号，不要再次叠加 `vertexOffset`。通过 `queryData` 借用的常量上传区、蒙皮输入或材质区间指针仅在当前回调内有效，禁止缓存、释放或切换资源状态。
- **DX12 视口与导出**：仅注册命名图层生产者或变形器无法独立启动原生导出；`deviceGeneration` 变化时必须重建与旧设备绑定的 GPU 资源。
- **C++17 租约转移**：`SceneSnapshot`、`LayoutSnapshotLease` 等句柄包装器在已持有句柄时再次获取返回 `MMS_E_BUSY`，句柄转移使用 `TransferFrom` 并检查返回值；析构函数不会自动回调宿主，显式释放须在 UI 线程完成（`mms.scene` 快照的 `release` 允许任意线程）。
- **DPI 与 Win32 控件**：面板尺寸以 DIP 声明，当前宿主保留 Windows 位图缩放（96 DPI），插件不要自行再乘系统显示器缩放比例。自建 Win32 滑块/下拉框请使用 [win32_trackbar.hpp](include/mms/win32_trackbar.hpp) 防止滚轮误切选项。
- **宿主缓存目录**：插件需要落盘缓存（如着色器/预计算缓存）时，优先查询 `mms.cache` 1.0（[cache.h](include/mms/cache.h)），尊重用户的磁盘开关与纯内存模式，不要把缓存硬编码写到安装目录或系统临时目录。
- **MMDFacade 旧插件共存**：旧版 `MMDPlugin` 按 `PLUGINS/legacy932/` 与 `PLUGINS/legacy926/` 分别绑定隔离的 9.32 / 9.26 投影视图与版本/哈希转发（支持同进程并行，但旧版 `MMEffect.dll` 仍为每进程单套）；启用旧版 MME 时渲染会切回 D3D9 路径，原生插件应通过 `mms.render.viewport-backend` 与 `queryService` 检测能力而非假定 DX12 始终可用，详见 [MMDFacade 兼容性说明](legacy-facade.md)。

## 最小插件骨架与构建

1. 复制 [examples/hello_menu](examples/hello_menu/CMakeLists.txt) 作为起点，包含 `plugin.cpp`、`plugin.def`（导出 `MMSPluginGetApi`）与 `plugin.json`。
2. 在 `CMakeLists.txt` 中指向 SDK 的 `include` 目录并引入 [cmake/embed_manifest.cmake](cmake/embed_manifest.cmake)：

```cmake
add_library(my_plugin SHARED plugin.cpp plugin.def)
include("<SDK目录>/cmake/embed_manifest.cmake")
mms_embed_plugin_manifest(my_plugin "${CMAKE_CURRENT_SOURCE_DIR}/plugin.json")
target_include_directories(my_plugin PRIVATE "<SDK目录>/include")
target_compile_features(my_plugin PRIVATE cxx_std_17)
```

3. 使用 MSVC x64 构建（在 SDK 根目录编译自带示例）：

```powershell
cmake -S examples/hello_menu -B build/hello-menu -A x64 -DCMAKE_TRY_COMPILE_CONFIGURATION=Release
cmake --build build/hello-menu --config Release
```

4. 将生成的 DLL 放入 `<MMS目录>/PLUGINS/<插件目录>/`（默认扫描深度 `maxDepth = 2`），重启 MikuMikuStudio 加载。

## 验证与自检

- **ABI 检查**：确认所有 `Mms*` 请求/输出结构体均初始化 `h = {sizeof(T), 1, 0}`，所有 `queryService` 均传 `major = 1, minor = 0`。
- **生命周期检查**：模拟 `create -> start -> stop -> destroy` 以及 `start` 失败后仍进入 `stop` 的清理路径，确保无泄漏租约/句柄/工作线程。
- **独立部署检查**：确认 DLL 使用 `/MT` 且不依赖开发机私有路径；若附带第三方运行库，将其与对应开源许可放在同一插件目录中。

## 可直接交给 agent 的指令

- 读本 SDK 的 `SKILL.md`，仿照 `examples/hello_menu` 生成一个带菜单按钮、属性扩展行 INPUT 和 `mms.settings` 持久化设置的最小 C++17 插件工程。
- 读本 SDK 的 `SKILL.md`，查清 `mms.compute.deformer` 在 DX12 `POST_SKIN` 阶段如何读取蒙皮输入与材质区间，给出只读查询与资源生命周期检查清单。
- 读本 SDK 的 `SKILL.md`，使用 `mms.scene` 和 `mms.scene.evaluate` 编写只读导出插件，并通过 `mms.cache` 遵循宿主缓存策略。
- 读本 SDK 的 `SKILL.md`，为现有面板插件接入 `mms.ui.refresh` 与 `mms.ui.refresh.subscribe`，确保后台线程安全发布数据并在 `stop` 前完整释放票据。
