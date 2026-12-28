# 测试与验收

[开发入口](README.md) · [架构与需求查询](../SKILL.md)

## 管线定向回归

按[问题和验收条件](pipeline-and-platforms.md#一优先修复的问题)选择改动涉及的行。现代档使用 `cmake --build build/modern --config Release --target <目标>` 和 `ctest --test-dir build/modern -C Release -R '^<用例>$' --output-on-failure`。多个用例可用括号和竖线组合。直接运行的测试程序位于 `build/modern/tests/Release`。

| 验证内容 | 构建目标 | CTest 用例或直接运行的参数 |
| --- | --- | --- |
| Windows 界面语言 | `menu_language_tests`、`localization_tests`、`system_settings_ui_tests` | `menu_language_regressions` 打开两套真实帮助菜单，检查下一语种的本族语名称、插件语种增删、单击轮换、关闭后恢复。另跑 `plugin_abi_localization`。将 `system_settings_ui_tests.exe` 单独复制到全新目录，传 `--isolated <该目录绝对路径>`，验证跨语种直选、插件显示名、重复选择与通知次数。 |
| 求解器分组、软体归属和关节过滤 | `hybrid_physics_backend_tests`、`physics_backend_tests` | `hybrid_physics_backend`、`physics_backend_selection` |
| 私有工程刚体重放 | `physics_backend_tests` | `--replay-only` 单测有理时间、重复样本、取消与拒绝、暂存和已提交初态、烘焙一致性及现场隔离。也随 `physics_backend_selection` 运行。 |
| 成品物理 DLL | `production_solver_tests` | 依次传入 Bullet3、PPFBone 和 NeDO 的 DLL 绝对路径。按环境分别设置 `MMS_PPF_DEVICE=cpu` 和 `cuda`。含 [PMX 2.1 布片与球体](../../tests/production_solver_pmx.inc)的正负平移、反冲和屏蔽。需要单独构建 NeDO，常规包不包含它。 |
| 预编译效果存储 | `model_alpha_occlusion_tests` | 完整档开启预编译后运行 `embedded_effect_bytes`，解压资源 117、118、120 并逐字节核对原编译产物。 |
| PMX 2.1 与离线关节局部坐标 | `pmx21_tests`、`physics_bake_tests` | 直接运行 `pmx21_tests.exe` 和 `physics_bake_tests.exe --scene-physics` |
| 输出时间与播放时钟 | `output_time_tests`、`playback_timing_tests` | `output_time`、`playback_timing_tests` |
| 相机投影、播放与导出 | `camera_projection_tests`、`native_camera_sampling_tests`、`camera_follow_tests` | `camera_projection`、`native_camera_sampling`、`camera_export_modes` |
| [无窗口模型与动作](linux-build.md#模型动作物理与网格) | `mms_core`、`core_scene_tests`、`core_skeleton_tests`、`core_physics_tests`、`core_soft_tests` | `core_scene`、`core_skeleton`、`core_physics`、`core_soft`、`core_cli` |
| [本机求解器模块](linux-build.md#原生求解器模块) | 真实 Bullet3 插件、`core_solver_module_tests`、`core_solver_scene_tests`、`core_scene_tests`、对应 CLI | `native_solver_module` 分别加载本机 DLL 和 SO。Linux 另用 `core_solver_scene`、`core_solver_cli` 检查固定步、冲量、复位、回滚和拒绝不支持的场景。 |
| [Linux 相机与 Vulkan](linux-build.md#vulkan-计算与离屏) | `mms_render_checks` | `core_camera`、`core_edge`、`core_cli`、`vulkan_skinning`、`vulkan_compute`、`vulkan_sort`、`vulkan_offscreen`、`vulkan_render_job`、`vulkan_exr`、`vulkan_render_cli`。关闭显示会话并记录具体驱动。 |
| [Qt 桌面与动作编辑](linux-build.md#qt-桌面) | `qt_editor_tests`、`core_motion_edit_tests`、`core_motion_export_tests` | `qt_editor`、`core_motion_edit`、`core_motion_export`。在 X11 和 Wayland 上分别验证窗口，启用同步验证时校验层报错也判失败。 |
| [macOS arm64](vulkan-reuse.md#苹果芯片上的构建入口) | 本机 Bullet3、`mms_core` 与 `mms_render_checks` 分目录 | 先测 CPU 与原生插件，再运行 `metal_render_job`、`metal_exr` 和 `metal_render_cli`。Apple SDK 与硬件验收待执行。 |
| 模型联动与录制退出 | `audio_offset_model_duplicate_tests`、`recording_state_tests`、`recording_teardown_tests` | `audio_offset_model_duplicate`、`recording_state_regressions`、`recording_teardown_regressions` |
| 图片序列输出、取消与重试 | `image_sequence_tests` | 将程序复制到独立目录，创建同级 `Data`，将 `LOCALAPPDATA` 指向独立空目录、`MMS_MENU_SEQUENCE_MODEL` 指向可加载的 PMX，运行 `image_sequence_tests.exe <输出目录> --sequence-lifecycle-only` |
| 场景帧、播放倒退与只读姿态 | `d3d12_sort_policy_tests` | `dx12_object_frame` 验证宿主 CPU 租约，`dx12_layer_submission` 验证实际 DX12 回调 |
| 同帧四视口、调序与取消 | `d3d12_sort_policy_tests` | `dx12_layer_submission` 读回三台额外相机的颜色和历史，含相反视向跨材质排序。另运行 `--projection-hardware <新建目录的绝对路径>` 和 `--hull-hardware <新建目录的绝对路径>`，父目录须已存在。 |
| 副相机与变形后阴影 | `d3d12_sort_policy_tests` | `dx12_layer_submission` 核对副相机名额回滚、帧槽复用、采样数改变时重建、分配失败及重试。预览在同代设备恢复，导出即使插件忽略错误也中止。固定骨骼，令 `POST_SKIN` 平移几何，检查两种排序下的主光裁剪范围和两台额外相机的阴影像素。 |
| 阴影发布与导出重试 | `d3d12_sort_policy_tests` | `dx12_layer_submission` 在 ZPlot、关闭和原生深度间切换，检查变形、帧准备和预处理的矩阵、格式、资源和标志。令导出帧准备失败，区分已提交与丢弃的变形列表，重试同一时间戳时核对 `deltaSeconds`。 |
| 几何分段计时 | `d3d12_fence_wait_tests`、`d3d12_sort_policy_tests` | `d3d12_fence_wait_checks` 检查读回区间与乱序标记。设置 `MMS_DX12_GPU_TIMING=4` 再运行 `dx12_layer_submission` 检查显卡端。用 `python -B tests/test_native_stages.py` 检查新旧 CSV 的提交间隔换算。见[几何读回](../abi/compute.md)。 |
| 真实物理步与重复绘制 | `playback_timing_tests` | `dx12_four_view_step` 驱动 Bullet 球体和 PMD 根骨。60 Hz 下两个连续端点分别绘制两次，每次包含主视口和三台附加相机。必须恰好步进两次，缺少显卡时跳过。 |
| 相机描边距离与变形后描边 | `model_edge_tests`、`d3d12_skinning_tests` | `model_edge_regressions` 对照 PMD、PMX、正交和缩放，`dx12_view_edges` 核对 GPU 顶点、附件透传及失效票据。 |
| 骨骼、表情、相机、ABC 顶点和布料端点 | `alembic_export_tests` | `alembic_output_sampling`、`alembic_soft_sampling`，需要隐藏渲染窗口 |
| 停止落帧与附件切键 | `alembic_export_tests` | `alembic_output_sampling` 覆盖 245→123、122.5、122.999999 及附件显隐。另在测试宿主目录运行 `MikuMikuDance.exe <新输出目录> recording-focus` 核对真实编辑框（该测试目标的 `OUTPUT_NAME` 保留为 `MikuMikuDance`）。 |
| DX12 视口画面跨帧读取、阴影和 MSAA | `d3d12_sort_policy_tests` | `dx12_layer_submission` 比较多帧、缩放、取消、模型重置和宿主关闭后的像素，覆盖 1×、2×、4×、8×、近裁面外的自阴影投射物和重叠地影。另在 GPU 提交后注入呈现忙碌与硬错误，核对历史、租约、设备代次与恢复。调用约束见[同帧相机](../PLUGIN_VIEWPORT_RENDERING.md#同帧相机的实现与限制)。 |
| 视频成片逐帧解码 | `media_render_tests`、`encoded_timeline_probe` | 按[复验脚本](../../tests/verify_encoded_timeline.py)开头的命令，传测试宿主、新目录及 `--probe` 指定的测试 DLL。需要 NumPy、FFmpeg 和 ffprobe。检查 24、30、60 FPS 的 MOV 和 MP4 时间戳、透明度、轨迹、逐帧标记及插件退休。 |
| Alembic 组件位置和自动发现 | `mesh_bake_cache_tests`、`native_auto_tests` | `mesh_bake_cache` 检查仅根目录有旧副本时拒绝加载，移到 `plugins/MmsAlembicIO.dll` 后读回网格。`native_manifestless_plugins` 检查仅保留该顶层路径，第三方包内同名入口仍可发现。 |
| 带 MMV 的完整插件包 | `alembic_export_tests` | 将 `build/modern/tests/alembic/Release/MikuMikuDance.exe`、待测包的 `MMDFacade.dll` 和整个 `plugins` 目录复制到空目录。在此目录分别执行 `./MikuMikuDance.exe <独立输出目录> package-sampling` 和 `./MikuMikuDance.exe <另一输出目录> package-soft-sampling`，确认 MMV 已启动、导出按需加载组件、单独预览布料不加载该组件。 |
| 设备事件与 UI 重试 | `device_event_tests`、`events_tasks_service_tests` | `plugin_abi_device_events`、`events_tasks_service` |
| D3D9 设备丢失与重试 | `device_lost_wait_tests` | `ctest --test-dir build/modern -C Release -R '^device_lost_' --output-on-failure`。使用自建三角网格、隐藏窗口和真实设备，注入呈现与重置失败。检查窗口交换链、录制回读、Esc、截图写盘和恢复尾部。全屏分支仍用窗口化设备。 |
| 阴影、视口与表情曲线 | `native_shadow_wiring_host_tests`、`sidebar_resize_tests`、`morph_curve_host_ui_tests` | `native_shadow_wiring_host` 分别检查零上限和 512 像素上限，`viewport_cursor_runtime` 覆盖相机和背景拖动。安装 Python 后 `morph_curve_host_ui_tests` 使用独立桌面进行真实窗口命中测试。 |
| DX12 图层读写依赖 | `layer_plan_tests`、`format_compute_tests` | `dx12_layer_plan` 检查稳定排序、缺少写入者、重复写入、自读和环。`format_compute` 使用实际管理器验收发布身份、撤销覆盖、预请求、回放、重入及导出中止。 |
| 数据块、变形能力与图层代次 | `topology_schema_tests`、`format_compute_tests` | `topology_schema`、`format_compute` |
| DX12 命令隔离、变形中止和历史 | `d3d12_sort_policy_tests`、`format_compute_tests` | `dx12_layer_submission`、`dx12_deformer_chain`，需要真实 DX12 设备。跳过不计通过。 |
| 资源清单、删除与历史额度 | `resource_budget_portable_tests`、`native_edit_history_tests` | `resource_budget_portable`，另直接运行 `native_edit_history_tests.exe`，分别带 `--delete-budget-only` 和 `--scene-resource-history-only` |

关闭 DX12 的完整档复测 `format_compute`，核对能力位、纯 GPU 登记和双回调降级。Windows 现代档另用 `ctest --test-dir build/modern -C Release -R '^native_edit_history_regressions$' --timeout 1800` 检查整组历史操作。已通过一次父进程 1,296,260 项检查，键盘子进程单列。Linux 入口见[独立构建](linux-build.md#顶层-cmake)。以上检查不包含发行体积或性能对照。

## 异步多时间姿态

从仓库根目录执行。为每个真实场景测试指定新的输出目录。

```powershell
cmake --build build/modern --config Release --target evaluation_scene_tests evaluation_lifecycle_tests evaluation_cpp_sdk_tests evaluation_reference_cpp_tests plugin_abi_tests mms_evaluation_host_probe sidebar_resize_tests
ctest --test-dir build/modern -C Release --no-tests=error -R '^(plugin_abi_evaluation_(scene|lifecycle|cpp_sdk|reference_cpp)|plugin_abi_contract)$' --output-on-failure
python -B tests/plugins/run_bone_scene_evaluation_probe.py build/modern/tests/sidebar/Release/sidebar_resize_tests.exe build/pipeline-check/samples-bone-scene
python -B tests/plugins/run_scene_evaluation_abi_probe.py build/modern/tests/sidebar/Release/sidebar_resize_tests.exe build/modern/tests/Release/mms_evaluation_host_probe.dll build/pipeline-check/samples-abi
```

- [求值存储](../../tests/plugins/evaluation_samples_checks.inc)检查乱序、重复和负时间、逐项失败、冻结来源、帧复读、预算、排队、取消与释放。阻塞一个在途样本并释放全部公共句柄，确认该任务能独立延迟卸载。放行后检查保留内存和租约归零。
- [插件生命周期](../../tests/plugins/evaluation_lifecycle_tests.cpp)用独立 DLL 进入求值，阻塞期间调用停用。第一次停用应及时返回并保留 DLL，放行后能安全完成卸载。
- [三模型场景](../../tests/plugins/bone_scene_samples_host_checks.inc)逐骨核对身份、刚体变换、缩放、两个阶段的附着矩阵和关节位置。上游 IK 变化可能只改变旋转。将整组姿态与原生和同步求值对照，并核对主工程修订、编辑姿态、历史、播放头和物理时钟未改变。

2026-12-22 的 Windows x64 定向验证通过 10 项场景及 ABI 测试。场景测试含 1,170 项检查，另有真实三模型、独立 DLL 的场景、父级、网格材质与不支持通道检查。Win7/DX9 配置的场景、生命周期、C++ SDK、引用四项在当前 Windows 通过，Win7 真机待验。尚未验收物理历史和洋葱皮合成。

## 插件副相机、抗锯齿与外部物理

- 构建现代档 `media_render_tests` 时会联编独立的 `scene_view_probe` 和 `encoded_timeline_probe`。运行 `ctest --test-dir build/modern -C Release -R '^dx12_plugin_scene_view$' -V`，核对六轮三张独立颜色图、对象排除、命名图层及后处理回读。测试还检查跨线程和无效参数不改输出。
- 完整档的 `embedded_aa_source` 核对内嵌着色器、许可及行号，配合 `smaa_shader_checks` 和 `fxaa_shader_checks` 验证两种后端的实际编译。对照原文件时应固定编译器、宏、入口和优化参数。
- `production_solver_tests` 需要真实外部插件及其运行库，按需单独构建。以下 PowerShell 命令从本仓库根目录执行。只在具备匹配的 CUDA 设备和运行库时选用 `cuda`。验收内容见[物理执行](physics-execution.md#外部求解器联测)。

```powershell
cmake --build build/modern --config Release --target production_solver_tests
$env:MMS_PPF_DEVICE = 'cpu'
& ./build/modern/tests/Release/production_solver_tests.exe `
    (Resolve-Path ../Bullet3-MMS/build/Release/Bullet3/MmsBullet3.dll).Path `
    (Resolve-Path ../PPF-Bone/build-gpu/Release/PPFBone/MmsPPFBone.dll).Path `
    (Resolve-Path ../Nedo-MMS/build/Release/MmsNedoPhysics.dll).Path
```

## 后台窗口测试

普通 MMS 可通过命令行参数选择测试窗口模式。可与 `--dx9`、`--dx12` 和工程路径一起使用。

| 模式 | 启动行为 | 适用场景 |
| --- | --- | --- |
| `--test-ui=hidden` | 隐藏主窗口，主 UI 线程拒绝激活和键盘焦点请求 | 使用窗口消息或插件 API 的自动化测试 |
| `--test-ui=taskbar` | 最小化到任务栏，主 UI 线程拒绝激活和键盘焦点请求 | 本机允许保留任务栏窗口的测试 |
| `--test-ui=isolated` | 在独立的非输入桌面运行完整界面，主窗口与插件工作线程共享该桌面 | 文件选择、模态对话框、第三方插件界面和窗口布局 |

### 命令行静帧导出

完整档支持通过以下参数复用现有静帧导出管道，**推荐与 `--test-ui=isolated`（独立非输入桌面）组合使用**（`--test-ui=hidden` 下视口不会主动触发绘制），也可配合 `--dx9` 和工程路径：

| 参数 | 说明 |
| --- | --- |
| `--export-frame=<路径>` | 载入工程并完成首帧后，直接将当前视口渲染导出为指定图片（支持 `.png` / `.bmp` / `.jpg` / `.dds` / `.dib` / `.pfm` / `.hdr`），导出完毕自动发送 `WM_CLOSE` 正常退出 |
| `--frame=<帧号>` | 可选，指定导出目标帧号（非负整数，默认当前帧 `0`） |

```powershell
MikuMikuStudio.exe --test-ui=isolated --export-frame=D:\out\preview.png --frame=0 path\to\scene.pmm
```

导出成功返回退出码 `0`；参数无效返回 `87`（`ERROR_INVALID_PARAMETER`）；启动或写出失败返回非零退出码（超时为 `1460`）。

直接运行 `MikuMikuStudio.exe --test-ui=isolated` 即可。启动进程创建独立桌面，等待实际 MMS 子进程并传回退出码。终止启动进程时，Windows 作业对象会回收其子进程。已有独立桌面的自动化运行器可通过 `tests/private_ui_desktop.py` 取得实际窗口的进程 ID、主线程 ID 和桌面名，并传入 `--test-desktop=<桌面名>` 核对归属。宿主在创建界面前同时核对主线程和新线程；桌面不符时返回 87。测试始终通过指定桌面上的窗口句柄发送消息。

测试只涉及插件启动、窗口或退出时，可在启动宿主的环境中设置 `MMS_TEST_DISABLE_IME=1`。宿主核实 `--test-ui=isolated` 的桌面后，在创建首个窗口前关闭当前 UI 线程的输入法。Windows 文本服务仍可能在销毁窗口或释放 COM 时等待。验证正常退出时，需等到实际宿主进程返回退出码 0。若已超时，请保留 trace 和等待栈。验证输入法组合文本时请使用默认环境。

在 Windows 10 及以上，使用 `tests/private_ui_desktop.py` 的 Python 测试可在运行器环境中将 `MMS_TEST_TEXT_SERVICE_DIR` 设为本次取证目录（需安装 `pywin32`）。每个非输入桌面会先启动专用文本服务助手，核对其进程、线程、桌面及初始化回执，再启动被测程序。原有用例仍需通过 `WM_CLOSE` 关闭 MMS 并核实其实际退出码。

每次会话的 `session.json` 记录助手退出方式 `graceful` 或 `job_termination`。助手收到停止请求后若仍在等待系统文本服务，运行器通过助手专属的 Windows 作业对象回收它，并检查作业活动进程归零、独立桌面已释放。`helper_exit` 是助手退出码，MMS 的退出回执见各用例报告。

在独立桌面验证原版 MME 的静止图像导出时，可在该次测试的环境中设置 `MMS_TEST_CLASSIC_DX9_EXPORT=1`，以 `--test-ui=isolated --dx9` 启动。宿主优先走常规设备创建。WDDM 拒绝创建且原版 MME 已加载时，MMDFacade 才启用经典 D3D9 备用设备。效果回调和窗口均在私有桌面，设备创建线程在输入桌面上禁止创建和激活窗口。渲染与读回使用私有桌面的隐藏交换链。查看 trace 中的 `lastPresent`、`presents` 及资源释放计数；驱动报告遮挡时，静止图像只验证 GPU 渲染和导出。

构建 `isolated_classic_device_probe` 后，运行 `python tests/plugins/run_isolated_classic_device_probe.py <探针.exe> <输出目录>` 可验证两次经典设备创建与释放、Reset 前后的 MANAGED 纹理和像素，并核查输入桌面窗口。

即使调用进程已经在非输入桌面，单独传入 `--test-ui=isolated` 也会创建新的私有桌面和受作业对象管理的子进程。要在运行器创建的桌面上直接执行 MMS，须显式传入 `--test-desktop=<桌面名>`。嵌套启动的旧版对照与新版回归（本地证据 `build/background-fatal-20261124/nested-main-final-{old,new}/verification.json`，未随本文发布）按 EXE 路径核对主窗口的进程与桌面。

自建桌面的运行器通过 `GetUserObjectInformationW(UOI_IO)` 确认桌面未接收输入后，启动隔离宿主时应省略 `STARTF_USESHOWWINDOW`。传入 `SW_HIDE` 会使先于主窗口创建的插件对话框也被隐藏。

在隔离桌面验证 `dx12mmepatch` 时，常规 D3D9On12 创建失败后，宿主会尝试系统的 `Direct3DCreate9On12Ex`。测试应检查启动日志中的 `MME_BACKEND D3D12 active via D3D9On12`，该记录表示宿主已从实际设备取得底层 D3D12 设备。[设备创建](../../src/render/d3d_init.cpp) · 真实 MMEffect 双模型回归（本地证据 `build/model-mme-history-20261128/release-on12/mme-model-dcjipqvv/result.json`，未随本文发布）

在 `hidden` 和 `taskbar` 模式下，宿主将启动错误及致命错误写入诊断日志。窗口控件或 D3D 创建设备失败返回 1，进入 `runtime_log::Fatal` 的启动失败返回 `0xE0000004`。日志默认位于程序旁的 `cache/logs/error-*.log`，也支持设置中的诊断目录。需要观察错误框、文件选择器或第三方插件界面时使用 `isolated`。

`tests/plugins/run_background_fatal_probe.py` 在非输入桌面启动这两种本地模式，检查错误框、进程退出码及实际写出的报告。缺回调的测试 DLL 走真实的 MME 引导失败路径。普通 D3D9 设备能否在非输入桌面创建取决于设备和驱动。错误早于窗口创建时，报告的 `observedDesktop` 为 `null`，`requestedDesktop` 记录已核验并传给进程的私有桌面。

`tests/plugins/run_project_sync_probe.py` 默认在独立桌面验证插件同步保存。指定 `--background-project <工程.pmm>` 后，运行器在当前桌面用工程副本执行无模态测试，全程隐藏主窗口。允许显示任务栏按钮的机器可为本次运行额外指定 `--local-window taskbar`。测试记录包含实际桌面和运行模式。使用 `--host-checks` 时需传入隐藏测试宿主 `sidebar_resize_tests.exe`，可验证复制、捕获失败和崩溃备份入口。

`tests/plugins/run_isolated_ui_probe.py` 验证从当前输入桌面直接启动、插件新线程的模态窗口、子进程退出码、取消回收和桌面名不匹配。可用 `--exe <Release/MikuMikuStudio.exe> --data <Release/data> --plugin <lifecycle 测试 DLL> --output <新目录>` 运行。

运行器在输出目录生成 `verification.json`。`completed` 表示整次验收通过，`passed` 列出已通过的步骤。正常关闭必须取得启动器和窗口子进程各自的退出码 0；取消用例记录两个进程各自的实际退出码。运行期间发生超时或错误时，`current` 保留失败步骤、所处阶段和已知进程 ID，进程以非零状态结束。

独立桌面上的传统 D3D9 设备创建失败时，宿主会尝试同一适配器的 D3D9Ex，并在 trace 中记录结果。使用内置 MMDFacade 加载原版 MME 时，回退设备也通过 Facade 创建，以便 MME 获取场景和设备回调。外置旧桥需要提供对应工厂入口才能使用这条回退路径。

给 `run_isolated_ui_probe.py` 追加 `--mme <原版 MMEffect.dll>` 可验证加载真实 MME 时的主窗口、插件工作线程对话框、取消回收及错误桌面退出码。运行器从 `--exe` 同目录复制 `MMDFacade.dll`。`tests/plugins/run_pmd_material_names_probe.py` 可在私有桌面导入 PMD，查看原版 MMEffect 效果分配窗口的材质行，并在新进程重开 PMM 后复核。

`tests/plugins/run_geometry_probe.py <sidebar_resize_tests.exe> <新目录>` 为每个模型及附件用例创建私有桌面。夹具在创建窗口和设备前核对桌面名与输入状态，报告记录实际窗口所属的桌面。`tests/plugins/run_texture_metadata_probe.py` 通过普通 MMS 入口验证纹理重载和快照租约。追加 `--texture-images` 可检验 1.1 读取的每个像素及映射生命周期，追加 `--native-dx12` 可同时核对原生 DX12 的首帧呈现。

按改动涉及的功能选择测试目标。完整清单、构建选项和运行器用法以 [tests/README.md](../../tests/README.md) 为准。

纹理运行器的 `--project-fixture <texture.pmm>` 使用本探针之前保存的单模型 PMM 副本，重定位其中的模型路径，通过启动参数打开并通过文件拖放消息重开。`--local-window hidden` 只接受这条路径与 `--texture-images` 组合，检查各阶段本进程的可见窗口、激活窗口和焦点。含第三方界面或模态框的用例使用默认的独立桌面。报告分别记录内容断言和正常退出耗时，`--shutdown-timeout <秒>` 默认为 120，超过限时会使整次运行失败。

1. 确认构建档、编译配置与所需测试开关。
2. 显式构建相关测试目标。部分测试使用 `EXCLUDE_FROM_ALL`，普通构建不会生成它们。
3. 使用测试说明中的运行器或 CTest 名称执行检查。
4. 保存命令、退出码、日志和实际测试程序的哈希。

可先列出当前构建配置已登记的测试：

```powershell
ctest --test-dir build/modern -C Release -N
```

`full` 与 `mmd932` 的功能范围不同。共同实现的改动分别验证两档；最小包不包含的功能不能直接套用完整包测试结论。MME 检查还须确认实际载入的 DLL、效果分配和输出画面。

性能测量与正确性测试分别记录。后台或隐藏窗口运行仍需完成正常渲染工作，不能把最小化节流算作提速。方法见[帧基准](benchmarks.md)，结果查阅[专题记录](../records/README.md)。

原版行为的静态核验见[原版二进制核验记录](../records/development/reference-audit.md)。其中的地址、哈希和临时探针只适用于注明的版本，不作为通用运行命令。

原生 DX12 的 GPU 诊断可在启动进程前显式设置 `MMS_DX12_GPU_TIMING=1` 和 `MMS_DX12_GPU_CAPTURE=<本轮输出目录>`，读取完成栅栏后的场景颜色。需要核对含 HUD 的最终显示时，再设置 `MMS_DX12_GPU_CAPTURE_DISPLAY=1`。原场景文件保持原样，额外输出同一序号的 `.display.bmp` 与 `.display.json`。未设置该开关时不额外复制或保存最终显示。

显示元数据的 `windowFrame`、`windowScene`、`sceneInDisplay` 与复制尺寸均保存自对应帧，不能用调整窗口后的当前矩形解释旧帧。与 DX9 的当前目标比较时，应按 `sceneInDisplay` 取同范围视口并保留完整原图。场景颜色与含 HUD 的最终目标分别验收；启用逐帧回读和写盘的结果不能用作正常渲染性能数据。此入口仍配合非输入独立桌面运行。
