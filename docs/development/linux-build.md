# Linux 无界面作业与 Qt 桌面

**CMake 默认构建 CPU 工具。** `MMS_LINUX_TARGET=compute` 选择 Vulkan 蒙皮，`offscreen` 增加图形队列与 EXR 输出。以上三档均不需要桌面会话或窗口。`desktop` 单独构建 Qt 6 编辑器。各档使用独立目录。当前 Vulkan 运行证据来自软件驱动，尚未测得硬件加速成绩。

[架构与需求查询](../SKILL.md) · [无界面 GPU 设计](vulkan-reuse.md#无界面作业怎样运行) · [平台矩阵](pipeline-and-platforms.md#三独立编译与发行矩阵)

## 已有 CPU 构建

Linux 原生目标包括曲线与变速静态库、模型与动作求值、批量物理、网格导出、只读格式工具和独立求解器加载器。均无需 Wine、Windows SDK、Conan、显示服务器或显卡。基础 Make 入口需要 GNU Make、C++17 编译器和 `ar`，格式回归另需 Python 3。核心使用 CMake 3.21 以上、支持 CP932 的 iconv 和仓库内 Bullet 3.26。

### GNU Make

在源码根目录运行

```sh
make -C linux -j2
make -C linux check
```

构建产物在 `linux/build/`：`libmms_animation_curve.a` 、`mms_format_inspect` 和 `tests/` 中的原生可执行文件。可用 `BUILD_DIR=/tmp/mms-linux-build` 指定独立目录；构建和测试命令都传入同一个值。切换编译器或编译选项时建议使用新的构建目录。

- `check` 运行冒烟测试：曲线、背景手势、保存完成状态、离屏资源所有权、状态通知和旧插件菜单命令隔离和 PMD 几何缓存摘要的原始字节，以及网格烘焙的骨骼权重及编号范围筛选等。离屏测试使用模拟后端；保存完成状态测试不写真实的 PMM 或 EMM；菜单测试不安装 Win32 消息钩子或加载 DLL。PMD 字节测试不代替 Windows 上的缓存读量或 D3D9 加载测试。
- `make -C linux format-inspect` 单独构建[只读格式检查工具](../PLUGIN_DATA_EXTENSIONS.md#fmt-01-第一阶段只读格式检查工具)。`make -C linux check-format-inspect` 运行头部、可选 PMM3END 目录和载荷 CRC32，以及 PMX 模型文本预览回归，包含真实编解码器生成的夹具、读取故障注入和预算边界。
- `make -C linux check-retime` 单独运行变速完整回归，失败时仍返回非零退出码。此前 GCC 14/Linux 在 30 → 29.97 FPS 时将第 500 帧误合并到第 499 帧。现在先用 `long double` 计算位置并检查范围，再以帧率输入的 `double` 精度四舍五入。回归验证两个键均保留、略低的相邻帧率仍可向下取整、且超过最大帧不会改写输出。整数帧率的合并采样直接按约分后的分数反算位置，测试保持零容差。这里仅验证 CPU 核心，不代替 Windows 原生宿主测试或 [ANI-01](../abi/remaining.md) 的服务验收。

`check` 也用真实临时文件验证保存恢复的清理顺序：删除暂存后终止子进程，随后重试清理。此项只运行与 Win32 恢复共用的清理顺序，不验证 NTFS 共享、恢复日志解码或归档改名。

`check` 还通过假宿主验证 C++ SDK 的布局与场景快照租约：布局描述、修订和只读几何由同一租约持有。该测试只使用原生 C++ 函数回调，不验证 Windows 调用约定，也不加载插件 DLL。

插件全局设置的 C++17 封装也通过假宿主测试：区分未保存和空对象、限制测量后的缓冲区重试，并原样转发写入基线及冲突。该测试不验证 Windows 宿主、回调阶段或设置文件。

单独检查项目资源计量可运行 `make -C linux check-resource-budget`。回归将资源清单的保守上界与实际分配量对照，并检查重复引用、容量增长、溢出和发布前校验。

### 顶层 CMake

[顶层配置](../../CMakeLists.txt)识别 Linux 后直接进入[原生核心](../../cmake/NativeCore.cmake)。默认 CPU 档不解析 Windows 插件、界面库、图形后端或 Conan 依赖。CMake 最低版本为 3.21。独立目录示例为

```sh
cmake -S . -B build/linux-cpu -DCMAKE_BUILD_TYPE=Release
cmake --build build/linux-cpu --target mms_format_inspect animation_curve_tests animation_retime_tests output_time_tests camera_projection_tests resource_budget_portable_tests -j 2
ctest --test-dir build/linux-cpu -R '^(animation_curve|animation_retime|output_time|camera_projection|resource_budget_portable)$' --output-on-failure
```

`output_time` 检查作者帧、几何输出与录制时钟，包括负帧预滚、29.97 FPS、跨帧率取整和长时间轴。几何输出采样器仍只接受非负起始帧。`camera_projection` 检查左手透视与正交投影、近远裁剪、距离符号及退化输入。两项均不需要 D3D。WSL x86-64 的 GCC 13.3 和 Clang 18.1 已分批通过上述五项。检查 GCC 构建的 `mms_format_inspect` 动态依赖，未发现窗口或图形库。设置 `-DBUILD_TESTING=OFF` 可只生成库和工具目标。

### 模型、动作、物理与网格

在源码根目录执行 `make -C linux check-core`，或在上面的 CMake 目录中按需构建。

```sh
b=build/linux-cpu
cmake --build "$b" --target mms_core core_scene_tests core_camera_tests core_skeleton_tests core_physics_tests core_soft_tests core_edge_tests core_motion_edit_tests core_motion_export_tests -j 4
ctest --test-dir "$b" -R '^core_' --output-on-failure
"$b/mms_core" model.pmx --motion motion.vmd --frame 0 --frame 3.25 --frame 0 \
    --physics 60 --obj 'pose-{index}.obj'
```

[命令行](../../tools/mms_core.cpp)默认取第 0 帧。每个输入须为不超过 512 MiB 的常规文件。省略 `--physics` 时只计算动画，省略 `--motion` 使用静止姿态。作者帧率为 30 Hz。负时间只用于动画预览，标准 VMD 取第 0 帧。物理时间从零开始。按参数顺序输出，序号从 0 开始。OBJ 保留 PMX 左手坐标、法线、原始绕序和基础 UV。每个成品单独替换，前一帧成功后，后续失败不会删除已完成的帧。

- [PMX 读取](../../src/core/pmx.cpp)解码 2.0/2.1、UTF-8 与 UTF-16LE、三种索引宽度，校验截断、非有限值和引用。[VMD 读取](../../src/core/vmd.cpp)使用标准 CP932 名、骨骼、表情与 IK 开关。同帧后写键覆盖前键。错误不替换上一次的输出。
- [姿态求值](../../src/core/evaluate.cpp)复用贝塞尔曲线、四元数、单层组表情、翻转权重和 BDEF1/2/4、SDEF、QDEF。按父骨与追加变换的依赖更新骨骼，应用 CCD 与限位。[固定步世界](../../src/core/physics.cpp)处理三种刚体形状、六种关节、物理开关、碰撞分组及 [PMX 布料和绳索](../../src/core/soft.cpp)。顺播复用物理端点，回退重演。插值输出不写回物理世界。
- PMX 2.1 类型 10 冲量表情在实际物理步求值，按刚体当前朝向转换局部冲量和角冲量。单独插值或重复输出同一时间不会再次施加冲量。`core_scene` 检查编码、索引宽度和引用，`core_physics` 检查 30、60、120 Hz 的步末权重、组和翻转、局部与世界空间、清速、回退和非有限值失败。WSL 下 GCC 13.3 与 Clang 18.1 均通过。
- WSL x86-64 下 GCC 13.3 和 Clang 18.1 的 Release 构建各通过 12 项定向测试，含下文指定原生求解器时的 3 项。覆盖 12 种模型组合、乱序动作、15/24/30/60/120 Hz 刚体、断开网格、锚点、固定点、取消、失败、相机、变形后描边、透明排序、骨骼编辑和保存。关闭 `DISPLAY` 和 `WAYLAND_DISPLAY` 后，以 60 Hz 分别求值 37,922 顶点的 187 刚体模型和 75 刚体加一片布料的模型。两次导出第 0 帧及两次导出第 0.25 帧分别逐字节相同。`ldd` 未发现窗口、DirectX 或 Vulkan 依赖。
- 当前模型读取比 Windows 兼容导入严格，拒绝坏关节引用、缺少关节计数及非约定尾部数据。已保留静态材质、描边和纹理索引。扩展名称字典、材质和 UV 动画、外部亲骨、工程读写、与 Windows Bullet 2.75 的逐帧误差仍待验证或实现。标量和刚体测试不能证明所有 IK 限位及第三方模型一致。

### 原生求解器模块

与当前工作树并列放置 Bullet3-MMS 源码，以 CMake 3.24 以上和 C++20 编译插件。宿主加载器本身使用 C++17。没有插件源码时，基础 CPU 构建不需要外部插件目录。

```sh
p=build/linux-bullet-plugin
cmake -S ../Bullet3-MMS -B "$p" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build "$p" --target bullet3_mms_smoke -j 4
ctest --test-dir "$p" -R '^bullet3_mms_smoke$' --output-on-failure
cmake -S tests/core_solver -B build/linux-loader -DCMAKE_BUILD_TYPE=Release \
  -DMMS_TEST_SOLVER_PLUGIN="$PWD/$p/Release/Bullet3/MmsBullet3.so"
cmake --build build/linux-loader --target core_solver_module_tests -j 4
ctest --test-dir build/linux-loader -R '^native_solver_module$' --output-on-failure
```

[独立宿主](../../src/core/solver_module.hpp)按绝对路径加载本机模块，服务限定为 `mms.physics.backend` 1.0。Windows 使用同一测试目录和本机 DLL 的绝对路径，在构建和 CTest 命令中分别加 `--config Release` 与 `-C Release`。Windows x64 与 WSL x86-64 均已用真实 Bullet3 通过加载、注册、步进、重建世界、卸载、缺失后重开和跨线程拒绝。[故障夹具](../../tests/plugins/core_solver_fixture.cpp)另测失败、漏写与忙时重试。

Linux 三种作业共用[原生步进适配器](../../src/core/module_step.cpp)。只传 `--physics` 使用内置世界。显式指定插件后，限定频率 1 至 1000 Hz，支持球、箱、Y 轴胶囊及 PMX 类型 0、1 关节。空刚体场景、软体、其他关节类型、缺失能力或提供者标识不符都会报错退出。工程插件恢复、外部软体与多个求解器的混合调度待接入。

```sh
so="$PWD/build/linux-bullet-plugin/Release/Bullet3/MmsBullet3.so"
b=build/linux-cpu
cmake -S . -B "$b" -DMMS_TEST_SOLVER_PLUGIN="$so" -DCMAKE_BUILD_TYPE=Release
cmake --build "$b" --target mms_core core_scene_tests core_solver_module_tests core_solver_scene_tests -j 4
ctest --test-dir "$b" -R '^(native_solver_module|core_solver_scene|core_solver_cli)$' --output-on-failure
"$b/mms_core" model.pmx --motion motion.vmd --frame 1.25 --physics 60 \
    --solver "$so" --solver-id io.github.mmd-next.bullet3-mms --obj pose.obj
```

### Vulkan 计算与离屏

准备 Vulkan 开发头文件、加载器、设备驱动与 `glslangValidator`。着色器在构建期编译到程序中。无可用硬件时，明确添加 `--allow-software` 才可用 llvmpipe 执行。可用 `--device` 指定设备全名。测试允许软件驱动。下面的作业命令默认要求硬件。

```sh
unset DISPLAY WAYLAND_DISPLAY
c=build/linux-compute
r=build/linux-offscreen
cmake -S . -B "$c" -DMMS_LINUX_TARGET=compute -DCMAKE_BUILD_TYPE=Release
cmake --build "$c" --target mms_compute vulkan_skinning_tests vulkan_compute_tests -j 4
ctest --test-dir "$c" -R '^vulkan_' --output-on-failure
"$c/mms_compute" model.pmx --motion motion.vmd --frame 1.25 --obj sample.obj
cmake -S . -B "$r" -DMMS_LINUX_TARGET=offscreen -DCMAKE_BUILD_TYPE=Release
cmake --build "$r" --target mms_render_checks -j 4
ctest --test-dir "$r" -R '^(vulkan_.*|core_cli|core_camera|core_edge)$' --output-on-failure
cmake --install "$r" --prefix "$PWD/$r/run"
"$r/run/bin/mms_render" model.pmx --motion motion.vmd --physics 60 --frame 0 --frame 1.25 \
    --size 1280x720 --image 'shot-{index}.exr'
```

- [计算档](../../cmake/LinuxCompute.cmake)在顶点表情之后执行 BDEF1、BDEF2、BDEF4、SDEF 和 QDEF。固定步、骨骼和软体仍由 CPU 计算，最后覆盖软体顶点。需要计算队列，不需要图形或呈现能力。
- [离屏档](../../cmake/LinuxOffscreen.cmake)在同一队列计算和绘制，不创建表面和交换链。可传单独的 `--camera camera.vmd`，[按同一作者帧采样](../../src/core/camera.cpp)。静态相机默认注视 (0,10,0)，距离 45，视角 30°。手动角度以度为单位，正交用 `--orthographic`。每次只选 `--obj` 或 `--image`。
- [绘制](../../src/vulkan/render_job.cpp)按 PMX 单双面标志使用无光照漫反射色。先写不透明深度，再混合[经典描边](../../src/core/edge.cpp)背面与按相机空间 Z 从远到近排序的透明面，同深度保留原序。描边使用最终法线与顶点所属材质，透视按每个点到相机的距离缩放，正交使用固定距离。此顺序避免描边覆盖玻璃正面，与 DX12 的末尾描边顺序存在差异。
- [EXR](../../src/core/image_exr.cpp) 的 RGBA 由预乘的线性 RGBA8 转为浮点，Z 是设备深度，透明面和描边不写深度，背景为透明黑和 1。默认 640 × 480，最多 33,554,432 像素，还受实际设备与可用内存限制。
- WSL x86-64、GCC 13.3 Release、llvmpipe LLVM 20.1.2 下，合成蒙皮最大绝对误差约为 1.91 × 10⁻⁶。[逐顶点对照](../../tests/compare_vulkan_samples.py)使用三套外部刚体和一套内置布料模型、同一 VMD 与 60 Hz 步进，所测 OBJ 的位置与法线误差均为零。四套模型各输出四帧 480 × 361 EXR，两对回退重复帧逐字节一致。回读验证五通道，非零覆盖为 14,318 至 21,328 像素，有效深度为 13,822 至 21,043 像素。透明层次另用重叠三角形验证。实物相机切镜样本第 77 和 77.5 帧均未框住模型，第 78 帧入画。
- 离屏档上述 10 项 CTest 通过。[命令行测试](../../tests/vulkan_render_cli.cmake)检查无效设备、输入保护、坏参数和中途失败。计算和绘制测试注入非一致内存、映射失败、提交和等待阶段设备丢失。EXR 测试另用 `/dev/full`。真实 GPU、硬件移除、与 DX12 同画质离屏对照、贴图、矢量轮廓、阴影及稳态性能仍待验收。

## Qt 桌面

需要 Qt 6 Widgets、Vulkan、着色器编译器和桌面会话。测试另用 Qt Test。将 `CMAKE_PREFIX_PATH` 设为本机 Qt 安装目录。软件驱动仍需显式指定 `--allow-software`。不要沿用离屏示例中取消了显示变量的终端。

```sh
d=build/linux-desktop
cmake -S . -B "$d" -DMMS_LINUX_TARGET=desktop -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/opt/qt6-linux
cmake --build "$d" --target mms_editor qt_editor_tests -j 4
QT_QPA_PLATFORM=xcb ctest --test-dir "$d" -R '^qt_editor$' --output-on-failure
QT_QPA_PLATFORM=wayland QT_SCALE_FACTOR=1.5 ctest --test-dir "$d" -R '^qt_editor$' --output-on-failure
"$d/mms_editor" model.pmx motion.vmd
```

[编辑器](../../src/qt/editor.cpp)支持打开或拖入单个 PMX、载入模型动作、选择骨骼和作者帧、修改位置和旋转、登记、撤销与重做。Esc 取消数值草稿，空格切换播放，F11 切换预览。时间轴左右逐帧，上下跳键。左键拖动视口旋转，滚轮改变距离。播放按单调时钟定位到整数作者帧，重排与相机操作复用已求值姿态。

**另存骨骼动作仅导出 VMD 骨骼段。** [编码器](../../src/core/motion_export.cpp)检查 CP932 可逆性和字段宽度。不会导出表情、IK、相机及其他章节，界面拒绝覆盖当前输入模型或动作。它不提供 PMM 工程保存。运动求值、编辑历史和骨骼导出已通过 GCC 13.3、Clang 18.1 定向测试。

[窗口测试](../../tests/qt_editor_tests.cpp)在 WSLg、Qt 6.8.3 和 llvmpipe 下通过 X11 100% 与 Wayland 150% 两种配置。覆盖 800 × 480、1024 × 600、三语切换、草稿、时间轴、登记、撤销重做、另存回读、坏文件保留、播放暂停和退出。设置 `MMS_QT_TEST_MODEL` 和 `MMS_QT_TEST_MOTION` 为绝对路径可增加实物替换测试。已验证 344 骨骼模型切换及往返定位。启用 Khronos 同步验证后未见交换链或深度复用错误。窗口尺寸是 Qt 逻辑尺寸，大字体、输入法、触控笔、真实硬件和完整紧凑布局仍需验证。

## 无界面与桌面目标的剩余验收

| 独立构建 | 设备和任务 | 依赖与验收 |
| --- | --- | --- |
| 无界面 CPU | 继续拆分动画求值、PMM 读写、路径编码、保存恢复及烘焙 | 没有显卡和 Vulkan 加载器时仍能运行。 |
| 无界面 GPU 计算 | 选择计算队列，执行蒙皮、变形、布料或软体任务，输出缓存 | 不要求图形或呈现队列。检查缓冲区布局、精度、同步与 CPU 对照。 |
| 无界面 GPU 渲染 | 选择图形能力，离屏输出帧或编码 | 不创建窗口与交换链。验证无 X11、Wayland 和桌面会话的运行、帧完整性及设备丢失。 |
| 有界面 | 继续接入[紧凑布局](../ui/compact-editor.md)、物理播放、工程、插件与导出 | 窗口表面、呈现和交互仅链接到有界面的目标。 |

各档按[分平台设计](pipeline-and-platforms.md)独立安装。GPU 两档复用桌面使用的 Vulkan 资源和相应管线。遇到必需能力缺失，启动前报告实际设备和原因。仅在作业明确允许且输出等价时改用其他路径。详见[无界面 GPU 任务及性能对照](vulkan-reuse.md)和[脚本桥](script-providers.md)。原版 Windows DLL、MME 和 Facade 留在 Windows 构建，其他平台保留未知插件的工程数据。
