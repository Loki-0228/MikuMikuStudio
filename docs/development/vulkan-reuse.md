# Vulkan 复用与无界面 GPU 设计

**Linux 已有 CPU、Vulkan 计算和离屏渲染三种无界面构建。** [构建与复测](linux-build.md#vulkan-计算与离屏)列出已接通的功能。Linux 桌面和 Android 按用途复用 Vulkan 设备与任务实现。macOS 和 iOS 以原生 Metal 为对照，分别验证适合本平台的 Vulkan 实现。每个发行目标只交付选定的后端。

[架构与需求查询](../SKILL.md) · [管线与平台矩阵](pipeline-and-platforms.md) · [Linux 已有构建](linux-build.md) · [渲染器插件设计](../PLUGIN_VIEWPORT_RENDERING.md) · [物理求解器契约](../../sdk/mms/physics-backend.md) · [小屏视口](../ui/compact-editor.md)

## 完成状态

| 范围 | 状态与依据 |
| --- | --- |
| Linux 原生工具 | [Makefile](../../linux/Makefile) 有曲线、重定时、格式检查和 CPU 测试。[顶层 CMake](../../CMakeLists.txt) 先按平台和作业类型选择目标，再查找相应依赖。 |
| Windows 宿主 | [相机数学](../../include/mikumikustudio/camera_projection.hpp)和[场景帧](../../src/render/frame_scene.cpp)提供独立矩阵。旧入口仍需捕获 D3D9 设备状态。Windows 沿用原生后端。 |
| Linux Vulkan | [蒙皮](../../src/vulkan/skinning.cpp)和[排序](../../src/vulkan/triangle_sort.cpp)分别用 GLSL 与共享的 DX12 HLSL 编译到 SPIR-V。图形作业借用同一个设备和队列，按姿态和相机生成[离屏图像](../../src/vulkan/offscreen.cpp)。WSL 的 llvmpipe 验证覆盖实际提交、回读、透明混合及 EXR。尚无硬件或 Metal 对照。 |

## 构建边界

以下名称描述产物用途，未新增 CMake 预设。构建系统先选目标，再解析依赖、编译着色器和生成安装清单。

| 独立目标 | 可复用的实现 | 只在该目标处理的事项 |
| --- | --- | --- |
| Linux 无界面 CPU | 文件、曲线、动画与 CPU 求值 | 保留无显卡、无 Vulkan 加载器的运行能力。完整求值与烘焙待接入。 |
| Linux 无界面 GPU 计算 | Vulkan 设备、缓冲区、计算管线、同步 | 按任务启用蒙皮、网格变形、布料或软体求解。只要求相应计算能力，排除光栅、窗口、交换链和界面库。 |
| Linux 无界面 GPU 渲染 | 同一套计算及图形管线 | 渲染到应用自行分配的图像，交给图像序列或编码器。无需 Qt、X11、Wayland 会话或虚拟显示器。 |
| Linux 桌面与低分辨率设备 | 同一套计算及图形管线 | 按实际窗口系统建立表面和交换链。界面布局和视口像素尺寸分别计算，低屏幕分辨率不限制导出分辨率。 |
| Android | Vulkan 计算与绘制阶段、材质和着色器源 | [原生窗口表面](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_android_surface.html) 随窗口重建。暂停呈现时保留工程状态，恢复后核对尺寸、方向和设备代次。按[驱动能力](https://developer.android.com/games/develop/vulkan/native-engine-support)准入，不能只检查系统版本。 |
| macOS、iOS | 场景帧、资源依赖、材质及数值测试。Vulkan 候选进一步复用计算与绘制代码。 | 各平台独立编译 Metal 和 Vulkan 对照包，使用同一场景与视口。通过下文验收后选定一种。 |

**所有 Windows 档沿用原生路径。** Windows 继续使用 Win32 和 DirectX，完整档保留原版 MMD 插件及 [Facade 9.32／9.26](../MMDFACADE.md)。配置、编译、加载和打包均排除 Vulkan、Qt、Metal 及转译层。共用源码不能增加 Windows 逐帧分派、同步、拷贝或发行体积。现有[验收条件](pipeline-and-platforms.md#windows-合入与打包条件)独立生效。

## 无界面作业怎样运行

现有作业每次同步完成一帧，蒙皮、透明排序以及最终图像都经主机回读。输出使用同目录临时文件，写完才替换目标。提交、等待、映射或写出失败即终止，不切换后端。日志中的 `heap_bytes` 是设备堆大小，不能当作当前可用预算。下列要求还包括待实现的跨阶段设备资源传递、异步轮换、阴影和后期。

1. **按请求选设备。** 作业声明操作、所需插件、目标精度、输出格式、设备偏好及允许的替代路径。列出实际设备、驱动、[队列能力](https://docs.vulkan.org/guide/latest/queues.html)、内存预算和格式支持。计算任务检查计算队列，光栅任务另查图形队列及附件格式。软件实现单独标识，不计入硬件加速成绩。
2. **省去呈现。** [Vulkan 的窗口系统集成](https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html)是可选能力。普通离屏任务不申请表面、交换链及呈现队列，不调用 `vkQueuePresentKHR`。[VK_EXT_headless_surface](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_headless_surface.html) 只用于专门验证交换链的测试，它本身不输出图像文件。
3. **按时间求值。** 物理按固定步推进，每个时间点只求解一次。目标输出帧单独求值动画，引用已完成的物理状态。纯计算作业可直接输出顶点和缓存。渲染作业把几何送入阴影、描边、透明与后期阶段。离线任务的物理时间预算为零，不按预览帧率缩减迭代。
4. **移交结果。** 设备、格式和同步协议都兼容时，直接把离屏图像交给下一阶段。否则按需将最终图像或计算结果复制到有限个轮换缓冲区。建立设备写入到主机读取的依赖，等待对应提交完成，再按[映射内存规则](https://docs.vulkan.org/spec/latest/chapters/memory.html)处理非一致内存。消费者完成后复用缓冲区，编码拥塞时暂停提交，禁止静默丢帧。
5. **明确失败边界。** 无驱动、无设备访问权限、插件缺失或格式不支持时，在开工前列出缺项。只在作业允许且另有同语义实现时改派 CPU 或其他设备，并记录实际路径。要求 GPU 或指定求解器时返回失败。设备丢失时作废未提交输出，从可验证的检查点重建或明确终止，禁止中途换求解器续算。

**最小验收**分三台环境或独立作业运行。无 Vulkan 的 CPU 环境验证格式与重定时。有计算能力且无显示会话的环境验证顶点和软体缓存。有图形能力且无显示会话的环境输出同一工程的颜色、深度与透明通道。另测无权限、无合适内存类型、取消、磁盘写满和设备丢失，核对退出状态、已完成帧号和临时文件。

## Apple 平台怎样选择

### 苹果芯片上的构建入口

macOS arm64 可在[顶层配置](../../CMakeLists.txt)选择 `MMS_MACOS_TARGET=cpu` 或 `offscreen`。两者共用[原生核心](../../cmake/NativeCore.cmake)、CP932 转换和[显式模块加载](../../src/core/solver_module.cpp)。前者只生成 CPU 作业。后者通过[独立 Metal 配置](../../cmake/MacMetal.cmake)编译 Objective-C++ 和 [MSL](../../src/metal/scene.metal)，从可执行文件所在目录载入 `scene.metallib`，不查找 Qt 和 Vulkan。不要把 Linux ELF 和 macOS Mach-O 的同名 `MmsBullet3.so` 混用。

[绘制清单](../../src/core/draw_list.cpp)将相机、材质、单双面、经典描边和不透明分界传给两种离屏实现。Metal 首版使用 CPU 蒙皮和稳定三角形排序，按同一相机空间深度规则准备输入。[绘制与回读](../../src/metal/offscreen.mm)使用私有 RGBA8、D32 附件与共享读回缓冲区，单次提交完成后再打包为同一 EXR。设备限制或命令失败会终止本帧。

在 Apple Silicon 的本机终端运行 `sh tools/check-macos.sh`。需要并列的 Bullet3-MMS 源码、CMake 3.24 以上、支持 C++20 的编译器、macOS SDK、Metal 编译器和 CP932 转换。[脚本](../../tools/check-macos.sh)依次构建本机模块、无窗口核心、Metal 作业，检查架构与动态依赖，在各自构建目录写出 CTest 结果。两种后端共用[绘制夹具](../../tests/vulkan_render_job_tests.cpp)和[图像命令行验收](../../tests/vulkan_render_cli.cmake)。通过后仍需同一输入、画质和设备的性能对测。

**已有证据仅限交叉编译及共享逻辑。** Clang 18.1 在 WSL 以 `-target arm64-apple-macos11 -ffreestanding` 将 [C 布局断言](../../tests/plugins/core_solver_c.c)编译为 Mach-O arm64 目标文件。Metal 分支的纯 C++ 命令行和夹具经过 Linux 语法检查。真实 Apple SDK 的完整编译、模块加载、NEON 仿真、MSL、设备像素、AppKit 界面和性能均未验收。该目标三元组不作为最低部署版本承诺。

### 候选后端与设备范围

| 运行范围 | Vulkan 候选 | 交付判断 |
| --- | --- | --- |
| Apple Silicon，macOS 26 及以上 | 优先验证 Mesa [KosmicKrisp](https://docs.mesa3d.org/drivers/kosmickrisp.html)。它基于 Metal 4，需另测 M1、M2 和较新芯片。 | 与同机原生 Metal 比较。若一个发行包还需覆盖 macOS 26 之前的系统，优先统一使用覆盖该范围的 Metal 实现。 |
| 较早的 Apple Silicon macOS | 如需复用 Vulkan，可单独试验 [MoltenVK](https://github.com/KhronosGroup/MoltenVK)，先核对所选版本的系统下限。 | 基线为原生 Metal。当前目标为 arm64，不附带 Intel 版本和第二套驱动。 |
| iOS | KosmicKrisp 当前未支持 iOS。Vulkan 候选使用随应用构建的 MoltenVK，按其[运行指南](https://github.com/KhronosGroup/MoltenVK/blob/main/Docs/MoltenVK_Runtime_UserGuide.md)核对设备与部署版本。 | 以真机 Metal 为基线。重点比较持续功耗、热降频、内存峰值、首帧及前后台恢复。模拟器仅用于功能检查。 |

[Khronos 已弃用 MoltenVK 并说明适用范围](https://www.khronos.org/blog/from-portability-to-conformance-a-new-chapter-for-layered-vulkan-on-apple)。社区仍维护这条路径，采用前需评估更新与回归成本。Vulkan 候选通过 [Metal 表面扩展](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_metal_surface.html)连接 `CAMetalLayer`。两套候选都要检查附件存取与[渲染阶段带宽](https://developer.apple.com/documentation/Metal/customizing-render-pass-setup)，仅保留后续任务实际读取的内容。

**锁定构建依赖。** [Vulkan SDK 1.4.370.0](https://www.lunarg.com/lunarg-releases-vulkan-sdk-1-4-370-0/) 已移除临时扩展 `VK_KHR_portability_subset`，MoltenVK 转为可选组件。共用 Vulkan 代码和 KosmicKrisp 目标不引用旧扩展。若验证旧适配器时必须使用该扩展，可在单独目录选用 [1.4.363.0](https://www.lunarg.com/lunarg-releases-vulkan-sdk-1-4-363-0/) 作为候选，固定头文件、加载器、MoltenVK、编译器及部署目标，编译探测并经真机验收后再锁定组合。使用新头文件时移除旧扩展引用，逐项验证所需功能。经加载器发现 MoltenVK 时还需启用 [portability enumeration](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_portability_enumeration.html) 并设置 `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`。直接链接和经加载器发现分别验证。关键功能缺失时选原生 Metal。

## 着色器、渲染与物理插件

- **共用算法。** 先移植[蒙皮](../../src/render/d3d12_skinning.hlsl)和[透明排序](../../src/render/d3d12_sort.hlsl)。抽出数学函数与输入输出定义，按 [HLSL 到 SPIR-V 的映射](https://docs.vulkan.org/guide/latest/hlsl.html)离线编译。显式分配 `t0`、`u0` 和 `b0` 的绑定，检查矩阵方向、结构步长、整数标志和同深度排序。每个设备能力档只编译所需变体。原生 Metal 使用独立着色器产物。既有 MME 效果及 DX12 插件不自动获得跨平台支持。
- **按接口选择实现。** 当前[插件入口](../../sdk/mms/include/mms/plugin.h)和 CPU 服务使用本机 64 位 ABI 1.0。[变形](../../sdk/mms/include/mms/dx12_deformer.h)和[视口](../../sdk/mms/include/mms/dx12_viewport.h)的 DX12 资源仍为后端专用。目标接口把帧号、时间、资源范围、格式、读写意图和设备代次放在公共描述中。设备资源由同后端的扩展借用。按视口或作业选一个主渲染器，变形、材质、图层和后处理分开声明。提交成功后发布输出，GPU 完成后释放租约。若修改宿主 ABI，直接合入唯一 1.0，更新布局断言并验证所有受影响插件。
- **求解独立于绘制。** 刚体、骨骼链、布料与体积软体分别声明读写通道、拓扑代次、碰撞和锚点耦合。当前 [`stepSoftWorld`](../../sdk/mms/include/mms/physics_backend.h#L156) 用主机数组交换节点、位置与反作用冲量，[宿主也按此构造输入](../../src/physics/physics_backend.cpp#L1097)。GPU 常驻数据交接和体积单元描述仍待设计。计划为同设备缓冲区传递完成信号及资源所有权，跨队列明确同步，跨设备或 CPU 烘焙显式读回。双向耦合必须在下一步前交付约定的冲量。缺少耦合协议时由同一提供者接管整组，或报告不支持。

## 性能与质量验收

**先确认结果一致。** 固定工程、相机、帧区间、视口像素、颜色空间、采样、特效、求解器和子步。对照 BDEF、SDEF、QDEF、同深度透明、描边、阴影、多角色布料、跳帧和连续导出。按素材预先约定顶点、冲量与图像误差，核对帧数、时刻和插件参与情况。缺帧、必需效果缺失或越界误差直接淘汰，禁止靠降低画质或求解精度达标。

**再比较同机成本。** Apple 以 Metal 为基线。Linux 和 Android 以同设备、同功能的专用实现为基线。无等价实现时只报告绝对预算和瓶颈。使用发行优化，分开记录冷启动、着色器准备和稳定运行。建议至少两轮 A–B–B–A 交替，每次稳定采样至少 300 帧，移动端另做持续负载和热状态对照。保持输入、供电和起始温度可比，分开统计不同设备及场景。

| 场景 | 主指标 | 退化时优先核查 |
| --- | --- | --- |
| 交互 | 帧耗时中位数与 P95、输入至显示延迟、超帧比例 | CPU 录制、GPU 分阶段时间、同步、交换链和重复提交 |
| 无界面计算及离屏输出 | 每秒求解步数、完成编码并写出的帧数、总墙钟时间 | 上传、回读、队列等待、编码和磁盘。GPU 排空吞吐不能充当播放帧率。 |
| 移动及小型设备 | 首个可编辑帧、峰值内存、持续帧耗时、单位工作能耗及降频 | 附件带宽、临时图像、管线编译和内存压力 |

**建议的调查阈值，仅用于新平台候选。** 同机同场景复测排除波动后，若 P95 帧耗时相对基线增加至少 15%，或离线吞吐下降至少 15%，按严重退化处理。即使未达到该比例，超出目标帧预算、内存上限或持续热预算也暂停选用。先定位同步、转换或反复编译成本，再复测。仍不达标时，Apple 交付原生 Metal，Linux 和 Android 优先替换受影响的计算或绘制阶段，替代实现单独构建和验证。证据不足时保留基线，不把调查阈值当作允许退化的额度。
