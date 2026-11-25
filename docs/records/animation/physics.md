# 物理状态与关节验证记录

本页按功能归并实现、诊断与验收资料。各记录中的「当前」「已完成」只适用于其注明的源码、构建和测试条件；当前使用入口见[文档导航](../../README.md)。

## 记录索引

- [骨骼缩放开发与验收](#骨骼缩放开发与验收)
- [PMX joint 校验与物理姿态安全（2026-09-25）](#record-physics-joint-pose-safety)
- [重复父骨骼缩放造成刚体形变](#record-repeated-rigid-scale-fix)
- [PMM 初始帧关闭物理的加载修复](#record-pmm-initial-physics)
- [物理全部回到 CPU、移除 GPU 软体求解（2026-11-24）](#record-physics-cpu-only)
- [物理引擎专属设置（2026-11-25）](#record-physics-engine-settings)
- [物理后端网格派生凸包：宿主侧（2026-11-25）](#record-physics-mesh-hulls)
- [PPF 完整求解器迁移可行性（2026-11-25）](#record-physics-ppf-solver-migration)

<a id="record-physics-joint-pose-safety"></a>
## PMX joint 校验与物理姿态安全（2026-09-25）

原始记录：`PHYSICS_JOINT_POSE_SAFETY_2026-09-25.md`。其中的版本、日期和验证范围沿用原记录。

修复分支 `fix/physics-load-safety`，基线提交 `7523928`，对照工作树 `.local/worktrees/physics-load-before`（同一基线的未修改检出）。用户提出两项需求：原版 PMX 读取遇到未连接刚体 A 或刚体 B 的 joint 会闪退，改为提示用户后继续加载，并把错误 joint 无效化；手动把刚体注册到科学计数法显示范围的位置后，刚体状态算错，改为保持可计算。

<a id="record-physics-joint-pose-safety-最终行为"></a>
### 最终行为

**joint 端点缺失。** joint 记录里的刚体 A 或刚体 B 不可用（索引越界、刚体表为空、刚体未创建或刚体对象为空）时，模型继续加载，只把该 joint 无效化：`JointRecord::constraint` 置为 `-1`，求解器的关节超伸钳制与物理编辑器都跳过它。无效化前该字段留 `0`，而 0 是合法约束号、可能属于其他已加载模型，关闭模型时会误删别人的首个约束，所以统一改用 `-1` 标记禁用。joint 槽位在文本读取失败前就全部初始化为禁用态，避免半张表留下可被误认的记录。PMX 在刚体表为空时仍会写 joint 计数，因此 joint 表在 `rigidCount == 0` 时也照读。

加载完成后弹一次警告框，按界面语言分中文、日文、英文三种文案，标题分别为「模型物理警告」「モデルの物理警告」「Model physics warning」，正文逐条列出 joint 原始编号、名称与缺失的刚体 A / 刚体 B。编号从 0 开始，取文件里的原始下标，不随重命名或排序变化；英文界面用英文名，其余界面用原名。无属主窗口的导入方不弹框，可调用同一函数取得文本。原始测试文件 `tests/UserFile/测试刚体.pmm` 未改动。

**超大坐标与无效姿态。** 骨骼位置或旋转出现 NaN / Inf 时，后续帧会把污染扩散到整副骨架与刚体。修复分三层：PMM v1 / v2 读取与 `RegisterBonePoseAtFrame` 登记骨骼姿态时，把非有限的位置与旋转修复为可用值（位置取当前骨骼值或零，旋转取当前旋转或单位四元数），正常的非单位四元数原样保留、不自动归一化；物理回写后若刚体的变换或速度出现非有限值，用跟随矩阵把该刚体复位并清零速度，只修受损的刚体，正常模拟的写入集合不变；关节超伸钳制里两刚体间距的平方在单精度下会溢出为无穷，改用双精度算回距离再夹到半径界，半径界本身非法时跳过该 joint。

<a id="record-physics-joint-pose-safety-改动清单"></a>
### 改动清单

| 文件 | 改动 |
| --- | --- |
| `include/mikudancestudio/pmx_joint_validation.hpp` | 新增。端点缺失判定、三语警告文本与标题。 |
| `include/mikudancestudio/bone_pose_safety.hpp` | 新增。姿态修复入口，供 PMM 读取、登记与物理回写共用。 |
| `src/model/pmx_load.cpp` | joint 表预置禁用态；joint 创建条件改为端点完整；`rigidCount == 0` 时仍读 joint 表；加载完成后弹三语警告；刚体变换前检查物理场景与世界对象。 |
| `src/window/physics_model_dialog.cpp` | 物理编辑器跳过无效 joint，列表序号与原始下标分离，首项取第一个有效 joint。 |
| `src/physics/physics_frame.cpp` | 非有限刚体复位；同步与重置前检查跟随矩阵；关节距离溢出时按双精度钳制；回写姿态前修复；无效 joint 不进钳制。 |
| `src/model/model_keyframe_edit.cpp` | 登记骨骼姿态前修复非有限值，记录与骨骼当前姿态取同一份修复结果。 |
| `src/io/pmm_io_common.hpp`、`src/io/pmm_load_v1.cpp`、`src/io/pmm_load_v2.cpp` | 读取骨骼关键帧与模型状态时修复非有限姿态。 |
| `tests/pmx_joint_tests.cpp` | 新增回归：端点缺失、越界、零刚体、无效刚体、三语提示框、关闭模型保留其他模型约束。 |
| `tests/physics_pose_tests.cpp` | 新增回归：样例 PMM 的无效关键帧、非单位四元数保留、登记防护、超大关节距离、刚体复位。 |
| `tests/physics_scene_tests.cpp` | 新增手动对照：传入真实 PMM / PMD 推进物理并逐帧断言姿态有限。 |
| `tests/README.md` | 登记上面三个测试。 |
| `CMakeLists.txt` | 注册 `physics_pose_tests`、`pmx_joint_tests` 到 CTest，`physics_scene_tests` 作为手动目标。 |

<a id="record-physics-joint-pose-safety-修复前后对照"></a>
### 修复前后对照

两侧同条件、同一场景 `tests/UserFile/测试刚体.pmm`（引用 `tests/UserFile/Model/Miku_Hatsune_Ver2.pmd`，140 骨骼、45 刚体、27 joint），原始输出在 `.local/artifacts/physics-load-safety/`。

| 检查 | 修复前（`physics-load-before`） | 修复后 |
| --- | --- | --- |
| 姿态回归（`before-pose.log` / `after-pose.log`） | 20 项检查失败；样例 184 条关键帧中 23 条含非有限数值 | 0 项失败；184 条关键帧全部有限 |
| 完整场景（`before-scene.log` / `after-scene.log`） | 第 10 帧 32 个骨骼、26 个刚体异常 | 第 0、10、14、15、16、24、25、26 帧与反复跳转全部 0 异常 |
| joint 回归（`before-joints.log` / `after-joints.log`） | `pmx_joint_failures=27` | `pmx_joint_failures=0`，`warning_dialogs=3`（中日英各一次） |

joint 回归的对照做法是把同一份测试源码编进修复前的工作树再跑一遍，失败项逐条对应约束号、关闭模型回收与零刚体读取。三语提示框回归核对了中文、日文、英文的实际标题与正文，并在显示前自动关闭。

<a id="record-physics-joint-pose-safety-性能对照"></a>
### 性能对照

同一场景、CPU 蒙皮、1280×720、预热 30 帧、采样 120 帧，两侧交替采样（`perf-0-before.json`、`perf-1-after.json`、`perf-2-after.json`、`perf-3-before.json`，清单 `performance-manifest.json`）。GPU 排空批量耗时修复前 0.560 与 0.597 毫秒/帧，修复后 0.575 与 0.651 毫秒/帧；两侧区间重叠，波动幅度大于前后差，未观察到稳定回归。这些是排空批量吞吐率，不是窗口 FPS。两侧画面校验各 150 帧全部一致（`frames_mismatched=0`）。

<a id="record-physics-joint-pose-safety-回归命令"></a>
### 回归命令

```text
cmake --build build --config Release --target pmx_joint_tests physics_pose_tests pmx_text_tests bone_registration_tests
ctest --test-dir build -C Release -R "physics_pose_tests|pmx_joint_tests|pmx_text_regressions|bone_registration_tests"
```

修复后的结果是 4 项全部通过。`physics_scene_tests` 不注册进 CTest，手动运行时传入 PMM 或 PMD 路径。

<a id="record-physics-joint-pose-safety-整合记录"></a>
### 整合记录

基线提交 `7523928` 的 `CMakeLists.txt` 引用了当时未提交的 `src/io/pmm_extension.cpp` 与 `src/io/pmm_project_settings.cpp`，`src/window/skinning_menu.cpp` 调用了 `pmm_settings::ProcessorChanged`；这三个符号属于 PMM 便携设置功能，到 `58f4ea1` 才正式入库。独立检出的 `physics-load-safety` 工作树没有这些文件，本地用一个 `chore` 提交 `adaa949` 去掉了这两处引用才得以配置构建。

分支已合入 `main`，合并提交 `4409790`。`tests/README.md` 有一处合并冲突，保留 `main` 的 GPU 蒙皮两行并追加 `physics_scene_tests` 行。合并结果相对 `58f4ea1` 只含本次物理修复的 15 个文件（+730/−25），用 `git diff --stat 58f4ea1 main` 可复核：`src/window/skinning_menu.cpp` 回到 `main` 版本，`pmm_settings::ProcessorChanged(*app);` 保留；`mikudancestudio_core` 源清单里的 `src/io/pmm_extension.cpp` 与 `src/io/pmm_project_settings.cpp` 保留。合并时若不手工还原这两处，Git 会按分支侧自动删掉它们，属于必须逐项检查的静默回归。

合并后在 `main` 全量构建并运行 `ctest --test-dir build -C Release`：29 项注册测试通过 28 项，`model_alpha_occlusion_regressions` 失败。该失败是验收基线的既有状态，与本次改动无关：失败的 17 个像素全部来自 `dbf189f` 新增的大材质与阴影 alpha 遮罩夹具，[全局排序实验记录](../rendering/transparency.md#record-transparency-global-sort) 已写明基线提交同样失败 17 个像素，只有因性能被否决的全量排序实验 `7c92ca3` 通过这些样本。本次修复不触及渲染代码，改动集中在 PMX 读取、PMM 姿态读写、骨骼登记与物理回写，提交前的定向回归（`physics_pose_tests`、`pmx_joint_tests`、`pmx_text_regressions`、`bone_registration_tests`）全部通过。

<a id="record-repeated-rigid-scale-fix"></a>
## 重复父骨骼缩放造成刚体形变

原始记录：`REPEATED_RIGID_SCALE_FIX.md`。其中的版本、日期和验证范围沿用原记录。

<a id="record-repeated-rigid-scale-fix-修复"></a>
### 修复

物理读回产生的局部补偿矩阵曾再次参与碰撞形状计算。父骨骼缩放与刚体旋转交替发生时，补偿逐次进入尺寸计算，造成刚体尺寸漂移。

碰撞形状现在使用创建物理状态时记录的骨骼基准，以及用户修改的缩放值。物理读回补偿继续用于姿态显示，但不进入下一次碰撞形状计算。

<a id="record-repeated-rigid-scale-fix-验证与产物"></a>
### 验证与产物

- 基线提交：`87c996c`。
- 同一回归用例交替设置父骨骼 Y 缩放为 1.2 和 1，穿插刚体旋转、物理读回与同步，共 120 次。修复前尺寸检查失败 2 项，修复后失败 0 项。
- 原有刚体缩放、碰撞检查通过；物理烘焙测试 `--scene-physics` 通过。
- 原始日志：`.local/artifacts/repeated-rigid-scale/20261003/`。
- 独立 Release：`.local/releases/rigid-scale-fix/`，包括程序、MMV.dll、Data 和 licenses。
- EXE SHA256：`1701063F6838E3E2AF0AB993500086D2C62BBD14A2C88E67CA73FEAF43A8EABE`。

尚未使用用户截图中的实际模型进行界面验证；完整场景的 CPU/GPU 性能对照未验收。当前运行程序未替换或重启。

<a id="record-pmm-initial-physics"></a>
## PMM 初始帧关闭物理的加载修复

原始记录：`PMM_INITIAL_PHYSICS_20261009.md`。其中的版本、日期和验证范围沿用原记录。

打开 `D:/MMD-Next/tests/ToonGlass_Ray/UserFile/Stage.pmm` 时，MMS 已读到
160 根骨骼的关闭物理标记，但对应的 160 个刚体仍处于动态模式。
MMD 9.26 在同一工程、同一第 0 帧下的动态刚体数为 0。

<a id="record-pmm-initial-physics-原因和修改"></a>
### 原因和修改

PMM v2 加载器和物理菜单的四个入口，把原版 `0x4B2210` 的模式应用调用误接成了
`ModelKinematicSync`（`0x4B22F0`）。后者只同步已有运动学刚体的位置，不会切换
刚体模式或 Bullet 的 `CF_KINEMATIC_OBJECT` 标记。

恢复的 `bone.physicsDisabled` 已经等于初始关键帧值，后续跳帧也不会触发标记变化通知。
因此仅恢复骨骼标记不能弥补首次加载遗漏的刚体更新。

修复复用已有 `ModelBonePhysicsModeApply`，在读完工程全局物理模式后应用骨骼标记，
并接回物理菜单的四个入口。保留原有语义：全局关闭时切到运动学模式；始终计算时
启用动态模式；其余模式遵守骨骼关闭标记。帧循环中的位置同步保持原状。

<a id="record-pmm-initial-physics-验证"></a>
### 验证

使用独立、隐藏的进程副本，原始 PMM 和 EMM 未改动。前后正式程序均为
VS 2022 x64 Release，`MIKUDANCESTUDIO_PERF=OFF`、`MIKUDANCESTUDIO_DIAG=OFF`。
相同 D3D9/MME 运行文件和配置，不加载可选 MMV4MMS；视口均为 800 × 450。

| 情况 | 修复前动态刚体数 | 修复后动态刚体数 |
| --- | ---: | ---: |
| 初次加载，第 0 帧 | 160 | 0 |
| 切到始终计算 | 160 | 160 |
| 切回遵守骨骼开关 | 160 | 0 |
| 切到播放模式 | 160 | 0 |
| 全局关闭 | 160 | 0 |
| 从始终计算状态重新加载 PMM | 160 | 0 |

`physics_scene_tests <Stage.pmm> --physics-modes` 同时检查刚体模式和 Bullet 标记。
修复前上述流程有 6 处失败，修复后为 0。补充的内存关键帧测试在一根骨骼的
第 15 帧开启、第 30 帧关闭物理，跳转 0 → 15 → 30 → 0 时动态刚体数为
0 → 1 → 0 → 0；测试不保存工程。

正式 EXE 的 CPU 和自动蒙皮配置均实测初始动态刚体数为 0，与 9.26 一致。
角色全部骨骼的初始位移、旋转及世界位置与修复前及 9.26 的差值均为 0。
`physics_pose_tests`、`physics_scale_tests` 均通过，`git diff --check` 通过。

另外保留每秒一次、共 6 次的静止预览原生 FPS 读数：修复前 CPU 为
33/33/31/31/32/34，修复后 CPU 为 31/38/33/33/35/39，修复后自动为
33/40/44/45/43/43，原版 9.26 为 39/38/39/37/39/39。
这是后台短时预览检查，不是动作播放、GPU 耗时或长期稳定性能验收，不能据此承诺性能提升。

<a id="record-pmm-initial-physics-版本与保留记录"></a>
### 版本与保留记录

- 修复前源码：`162250d4f23242bdc7a107a5661c67baab1609fa`；生产源码干净，回归测试单独加入。
- 修复后源码：本提交；测试时基于上述提交，修改声明、PMM 加载入口、物理菜单入口和回归测试。
- 修复前 EXE SHA-256：`a8ac6e94aae8731d08e71985ccf3cf2f4af07620e8e83e85a75b35f82abc13eb`。
- 修复后 EXE SHA-256：`79227e91cfabbc3fa6669d576869a0f41ba71822608bc80dbbd9d75ddeeaab1d`。
- 原版 9.26 EXE SHA-256：`72c34b7ab607aef7b18974742ae18ce62f115f6a614bbedc1a4310e4a5406f72`。
- PMM SHA-256：`44041f9a1b88d2d2f10202e089a3b036a83cd0872e0cf1c83221d112de2986ba`。
- EMM SHA-256：`a8231a3651aa6f0ac592ce1ae7a157bc32a120c239a1671ce55fc7d061ee0f67`。
- 发布程序：`D:/MMD-Next/MMS/build/Release/MikuMikuDance.exe`。
- 旧 EXE、MAP、PDB：`.local/archives/pmm-physics-initial/`，保留用于复查。
- 构建日志、原始内存状态、DLL 哈希、私有运行目录、前后测试结果：
  `.local/artifacts/pmm-physics-initial/`。
- 隐藏进程读取脚本：`.local/probe_pmm_physics_initial.py`；集成测试运行脚本：
  `.local/run_pmm_physics_test.py`。这些本地诊断文件不纳入发布包。

构建命令：`cmake --build build --config Release --target MikuDanceStudio physics_scene_tests physics_pose_tests physics_scale_tests --parallel 4 -- /nodeReuse:false`。

## 骨骼缩放开发与验收

VMD 尾部负载依次包含 `MDSXMDSX`、版本号（1 或 2）、保留字段、标准前缀长度与 CRC32、记录数量、缩放记录和负载 CRC32。version 1 的每条记录为 15 字节骨骼名、32 位帧号和 9 个 float32 矩阵分量，共 55 字节；version 2 的记录在其后追加 4 字节缩放插值曲线，共 59 字节。最后 16 字节为 64 位负载长度和 `MDSXVMDX`，整数采用小端序。读取时同时核对标准解析结束位置、长度、版本、校验值和矩阵有效性；扩展异常不阻止标准动作读取。

### 缩放模式与视口手柄的回归（2026-09-27，已写未构建）

`tests/bone_scale_gizmo_tests.cpp` 是纯 CPU 测试，不建窗口、不创建 D3D 设备，覆盖以下断言：

- 手柄命中测试：白框内部与原点角落归视图平面方框，三个轴色方块在中心与边缘命中，杆只在白框对角线之外命中，刚出白框角落为空，空白区域不命中，被标记不可用的轴既无方块也无杆且原点归白框，几何不可用或尺寸为零时不命中任何手柄。
- 禁用门：选择、框选、旋转等编辑模式，相机/配件面板，播放中，无有效骨骼选择，以及本帧未发布几何，都使 `bone_scale::gizmo::Active` 为假且命中测试返回空。
- 拖动路径：单轴手柄按轴端方块的投影方向计算位移，水平拖动 X 杆放大 X，向上拖动 Y 杆放大 Y，光标垂直于手柄移动时不产生改动；相机转向后手柄朝右上时，沿该方向的位移给出对应增量，而垂直方向的位移为零；白色方框的水平与竖直拖动给出同一增量并同时缩放视图平面两轴、不改变深度方向、不产生剪切；被标记不可用的轴与未发布几何的帧不产生改动；视口右下角 HUD 排仍然是纵向拖动，横向移动不产生改动。
- 模式循环：非选择→选择→框选→非选择，其余模式一律进入「选择」；PMM 编辑模式字节 0 到 4 的取值保持不变。
- 面板网格：`kBoneModeGrid` 的 12 个格子互不重叠，列坐标 366/430/494，行距 35 像素；物理演算保留原来的 48×28 单元格。
- 三语文案：合并按钮在日语下是「選　択」与「BOX選択」，英语是 `select` 与 `BOX-sel`，中文是「选择」与「框选」；缩放按钮的三语文案；再用 `DrawControlText` 实际使用的字体测量每个格子的文案宽度，本轮新写或改写的文案不超过同语言中未改动的 60 像素单元格文案的最大宽度，且在单元格两侧各留出至少 2 像素。

本轮只写了源码、测试与文档，没有构建，也没有运行任何测试、渲染回读或 GPU 验收。上面的断言需要主构建方构建后运行 `bone_scale_gizmo_tests` 才成立。手柄的实际外观（轴色、朝向、白框与视图平面的贴合）本轮未做渲染回读验收。

### 缩放功能的历史验收（2026-09-26）

工作区为 `.local/worktrees/bone-scaling`，基线提交为 `dbe5c6b`。构建、原始采样、渲染目标回读和哈希记录保存在 `.local/artifacts/bone-scaling`。已通过缩放求值、关键帧登记和编辑、撤销重做、实际 VMD 往返与普通 VMD 覆盖、实际 PMM 保存重开、损坏扩展拒绝及原有布局回归。HUD 在三种 DPI、两种背景下完成 18 组渲染目标回读检查，覆盖模型、相机和配件模式。

最终结果清单为工作树下的 `.local/artifacts/bone-scaling/validation-final.json`，共 14 组通过。其中蒙皮后端包含 120 组 CPU/GPU 对照；真实 PMX（39,758 顶点、513 骨骼）与合成 PMD（12,000 顶点、2 骨骼）各验证五种姿态，覆盖非均匀缩放、斜切、描边、UV 和原有 D3D9 缓冲身份。PMX 最大绝对差为 `1.91e-6`，PMD 为 `1.79e-7`。缺失骨骼索引也进入回归，防止 HLSL 不短路求值造成越界读取。

测试窗口均隐藏运行，不通过桌面截图验收。早期失败日志保留：VMD 测试的合成骨骼槽索引已修正，PMD 着色器缺失骨骼读取已修正；最终清单指向对应复测日志。

### 同条件性能对照（2026-09-26）

前侧生产源码为 `dbe5c6b`，后侧为 `ad032d9`。两侧使用 MSVC x64 Release、`/O2 /Ob2 /MD`，关闭诊断与阶段计时；基准由各自生产库链接。主目录 `.local/artifacts/bone-scaling/before` 和 `after` 保存 EXE、库、CMake 参数、编译命令、Git 状态及哈希。

生产 EXE SHA-256：

- 前：`F93867523CCC996DE9619446895679CCE8ED6C76609720A8F4F812A59849F53B`
- 后：`46C1D37E75D949A81F15E961BA595119C0EC355A16BA79B6C5A91879BF4212F3`

RTX 4070 Laptop GPU、1280×720、固定素材及相机，各场景和处理器运行两轮 ABBA，共 32 次。每次预热 30 帧、采样 120 帧。模型与贴图哈希、渲染设置、投影和实际模型绘制视口均检查一致，无回退样本。自动模式在这些场景均选择 CPU；GPU 正确性由上面的独立对照覆盖。

下面为**等待 GPU 完成后的批次每帧耗时中位数**，不是播放 FPS 或单独的 GPU 执行时间。波动指同侧四次样本的极差除以中位数。

| 场景 / 处理器 | 前（ms） | 后（ms） | 耗时变化 | 前 / 后波动 |
| --- | ---: | ---: | ---: | ---: |
| Grass / CPU | 12.543 | 12.977 | +3.46% | 23.43% / 47.98% |
| Grass / 自动 | 13.361 | 13.067 | -2.20% | 28.59% / 29.66% |
| 遐蝶 / CPU | 5.980 | 6.417 | +7.30% | 23.45% / 16.18% |
| 遐蝶 / 自动 | 5.703 | 6.135 | +7.58% | 13.73% / 8.00% |

角色场景首轮差异需要进一步核查，因此另作两轮 ABBA，每次预热 60 帧、采样 600 帧，共 16 次。相同条件下：

| 角色场景处理器 | 前（ms） | 后（ms） | 耗时变化 | 前 / 后波动 |
| --- | ---: | ---: | ---: | ---: |
| CPU | 5.720 | 5.950 | +4.03% | 8.45% / 14.43% |
| 自动 | 5.889 | 5.822 | -1.14% | 16.65% / 13.57% |

此次结果存在系统波动，不能据此承诺性能提升或零开销。原始样本全部保留，没有因数值偏高排除样本。测试使用单位缩放的既有场景，衡量常规动作路径的回归开销，不代表大量缩放关键帧或复杂斜切场景的性能。新增 HUD 之外的模型区域像素比较，Grass 最大通道差为 2、角色为 7，仅少量像素变化；基线自身重复采样也有像素差异。

原始清单、JSON、日志和渲染目标图像在主目录 `.local/artifacts/bone-scaling/comparison-01` 与 `comparison-character-02`；最终结果未替换或删除首轮数据。

### 与物理烧录合并后的验证

完成上述独立对照后，主分支新增了 `51e2f64` 的物理烧录实现。集成时保留该功能，并补齐新增关键帧的缩放采样。合并后的生产构建、缩放完整回归、面板关键帧、骨骼登记、烧录事务和三语隐藏对话框、真实 PMM 烧录及项目设置往返均通过。真实烧录场景为「测试刚体.pmm」，包含 140 根骨骼、45 个刚体、27 个关节；新增缩放状态参与取消隔离、提交、撤销和重做检查。

集成日志在工作树 `.local/artifacts/bone-scaling/integration-baking-01`。上方性能表对应缩放功能的独立前后版本，不冒充后续合并版本重新采样的结果。


### 刚体与 joint 缩放验收

本轮在 `3eedd88` 上增加所有绑定骨骼刚体的缩放，源码提交为 `d214cd4`。后台回归共十组通过：仿射碰撞形状、物理缩放、物理姿态修复、PMX joint、骨骼缩放完整流程、缩放文件编解码、骨骼登记、面板关键帧、烧录事务与隐藏对话框、真实 PMM 烧录。joint 缓存调整后，物理缩放与真实 PMM 烧录再次通过。

物理缩放测试覆盖三种模式、父级继承、未绑定刚体不变、相对偏移、两端 joint 连接点、平移限位、角度保留、连续修改和复位、真实 GJK 接触。非均匀缩放与斜切下，模拟结果经 `ModelPhysicsReadback` 和 `SetPhysicsMode` 后的骨骼矩阵与碰撞形状的完整变换一致。模式 2 的骨骼方向保留缩放，继续按原有规则对齐位置。

真实 PMM 为「测试刚体.pmm」，包含 140 根骨骼、45 个刚体和 27 个 joint。验收先让现场模型、刚体和骨骼显示进入已缩放状态，再验证烧录和中途取消。模型记录、骨骼、关键帧保持逐字节一致，现场缩放表、碰撞形状指针和刚体姿态保持不变。重复烧录的关键帧和缩放值相同。提交、撤销、重做和 PMM/VMD 往返通过。

原始记录保存在工作树 `.local/artifacts/bone-scale-physics/validation-final/results.json`。这是相关回归集合，未宣称全仓测试或第三方 MME 特效均已验收。


### 刚体联动的前后性能对照

对照源码为 `3eedd88` 和 `d214cd4`，构建时工作树均无源码修改。两侧分别使用 MSVC x64 Release 生产库构建基准，关闭诊断与阶段计时。完整生产 EXE、库、CMake 缓存、编译项目和哈希保存在正式目录 `.local/artifacts/bone-scale-physics/before` 与 `after`。

生产 EXE SHA-256：

- 前：`6f8b2c55001d44ab1c16a10a22a6acce5fc504f53457f89b76414b7e3aa3f4c5`。
- 后：`9514e8130f800df70b3348b2bbe8909c6a82c81a9404223029310cbba719067d`。

RTX 4070 Laptop GPU、1280×720，每次预热 60 帧、采样 300 帧。两场景各运行 CPU 与自动模式，每组两轮 ABBA，共 32 次有效运行。两侧素材哈希、相机、模型绘制视口、描边、透明排序和自阴影设置一致，实际展开的 Data 资源哈希也一致。自动模式均选择 CPU，无 CPU 回退样本。

以下为等待 GPU 完成后的批次每帧耗时中位数，不是播放 FPS，也不是独立 GPU 耗时。波动是同侧四次样本的极差除以中位数。

| 场景 / 处理器 | 前（ms） | 后（ms） | 耗时变化 | 前 / 后波动 |
| --- | ---: | ---: | ---: | ---: |
| 物理 PMM / CPU | 0.9438 | 0.9447 | +0.10% | 21.59% / 9.04% |
| 物理 PMM / 自动 | 0.8744 | 0.8668 | -0.88% | 10.39% / 23.83% |
| 遐蝶 / CPU | 7.6098 | 7.4038 | -2.71% | 5.77% / 6.92% |
| 遐蝶 / 自动 | 7.8154 | 7.6617 | -1.97% | 33.43% / 3.19% |

这些差异小于本轮样本波动，不能据此承诺提速或零开销。场景使用单位缩放，结果衡量普通动作的回归开销，不代表大量动态缩放和斜切碰撞的成本。物理 PMM 有 12,354 个顶点、45 个刚体、27 个 joint；角色有 39,758 个顶点、376 个刚体、532 个 joint。

CPU 渲染目标回读中，物理 PMM 的前后图像逐像素相同。角色的最大通道差为 31，但各通道平均差均小于 0.00036；基线自身重复图像的最大差同为 31，平均差更大。原始图像和差异数据均保留。

首个样本在含生产 MME 代理 DLL 的目录中初始化崩溃，未进入加载场景，保留于 `comparison-01` 并排除。正式基准按原有非 MME 测试模式，在双方独立的 `benchmark-runtime` 中运行；未以该测试宣称第三方 MME 的性能。32 次有效采样全部保留，没有按耗时排除异常高值。原始清单、JSON、日志与回读图像位于 `comparison-02`，图像差异为 `image-differences.json`。


<a id="record-physics-cpu-only"></a>
## 物理全部回到 CPU、移除 GPU 软体求解（2026-11-24）

需求：Bullet 物理走 GPU 的收益过低，刚体与 PMX 2.1 软体统一在 CPU 求解；同时 A 卡用户报告的物理表现与本机不一致，需要消除设备相关的物理差异。

**结论。** 刚体、关节与 PMX 2.1 软体全部在宿主进程内由 Bullet 2.75／Bullet 3 CPU 求解，工程中不再有 GPU 物理路径。顶点蒙皮、MMV 与渲染计算的设备选择不受影响；物理结果不再随显卡型号或驱动变化。

**移除内容。**

| 文件 | 改动 |
| --- | --- |
| `src/render/d3d12_cloth.cpp`、`include/mikumikustudio/d3d12_cloth.hpp`、`src/render/d3d12_cloth_shader.inc` | 删除 D3D12 软体簇求解器及其计算着色器。 |
| `src/physics/soft_body_compute.cpp`、`include/mikumikustudio/soft_body_compute.hpp` | 删除软体 GPU 适配、设备测速、运行时选择与回退状态。 |
| `include/mikumikustudio/dynamics_world.hpp` | 删除 `solveSoftBody`／`solveClusters` 求解钩子；`beforeStep`（冲量 morph）保留。 |
| `src/physics/physics_backend.cpp` | 软体固定调用 `btSoftBody::solveClusters` 与各软体的 `solveConstraints`；外部求解器插件路径不变。 |
| `src/physics/pmx21.cpp` | 不再创建软体计算状态、不安装求解钩子；软体仍由 Bullet 软刚体世界求解。 |
| `include/mikumikustudio/processor_settings.hpp`、`src/render/processor_settings.cpp` | 删除 `processor::Role::Cloth`、`Configuration::cloth` 与 `ResolvedCloth()`；旧设置的 `cloth` 键在读取时忽略。 |
| `include/mikumikustudio/skinning_menu.hpp`、`src/window/skinning_menu.cpp` | 删除“软体计算设备”子菜单、相关状态行与 33200 段命令号。运算器菜单只保留主渲染设备与顶点计算设备。 |
| `src/render/d3d12_native.cpp` | 删除设备丢失时对软体计算设备的退休调用。 |
| `CMakeLists.txt` | `mikumikustudio_d3d12` 不再编译 `d3d12_cloth.cpp`，core 不再编译 `soft_body_compute.cpp`；删除 `cloth_compute_tests` 目标。 |
| `tests/pmx21_tests.cpp` | 删除 `--gpu`／`--auto` 选项与 GPU 求解钩子；`--model` 只跑 CPU 物理。 |
| `tests/processor_settings_tests.cpp`、`tests/skinning_backend_tests.cpp` | 改为两项运算器角色与新的菜单项数。 |
| `tests/README.md`、`docs/development/pmx21.md` | 删除 GPU 软体设备、`cloth_compute_tests` 及 GPU 性能说明。 |

**兼容性。** 旧 `data/settings.json` 的 `cloth` 条目被忽略，下一次保存不再写出；`processor::Configuration` 字段减少，宿主与 SDK 的其余物理 ABI（刚体、关节、软体求解器插件）未变。

**验证。**

- 构建：core、`pmx21_tests`、`processor_settings_tests`、`skinning_backend_tests`、`physics_backend_tests` Release 构建通过，无编译错误。
- `pmx21_tests`：退出码 0，`soft_topology_failures=0`、`pmx21_failures=0`；软体夹具的初始化、三步物理、固定点、锚点、删除与恢复全部走 CPU。
- `processor_settings_tests`：退出码 0，100 项检查通过（默认值、角色约束、保存重载、冻结生效、分辨率回退、陈旧 LUID 重绑）。
- `physics_backend_tests`：两种 CTest 模式均退出码 0，覆盖 Bullet 3／2.75 CPU 选择、外部求解器协商与回退、软体世界隔离与批量拒绝。
- `skinning_backend_tests --menu-only`：退出码 0，运算器菜单只剩主渲染设备与顶点计算设备，命令号与语言切换通过。
- `skinning_backend_tests` 的硬件 GPU 蒙皮用例在本机仍报一条与本次改动无关的既有失败（`missing explicit adapter fails`：本机 D3D12 枚举把 `UINT64_MAX` 当作 WARP 标记，初始化未按预期失败）；GPU 蒙皮代码未在本次改动范围内，物理已不经过该路径。
- 代码检索：`soft_compute`、`soft_body_compute`、`d3d12_cloth`、`ResolvedCloth`、`Role::Cloth`、`cloth_compute_tests` 在 `src`、`include`、`tests`、`CMakeLists.txt` 中均无残留引用。

**边界。** `mms.physics.backend` 的外部求解器插件仍由第三方提供并自行选择后端；宿主只校验写回结果，不把插件实现变成内置 GPU 物理。`skinning_backend_tests` 的硬件失败、第三方插件与实机 A 卡对比不在本次验证范围内。

<a id="record-physics-step-timing"></a>
## 外部物理后端的步进时序与播放帧率一致性（2026-11-25）

需求：PPF-Bone 作为 MMS 外部物理后端时，播放帧率设置变化后物理行为和开销不一致，重场景下播放时间轴还会明显慢于设定；希望补齐导致帧率不同步的接口缺口，并为播放帧率变化后的行为一致性增加可选属性。

**原因。** 两件事需要分开处理。

1. 外部求解器拿不到播放时间基准。宿主计时器把 30 FPS 时间轴作为作者时间：播放帧率改变时，每播放秒派发的物理步数不变，但每步的 `seconds` 从 1/60 变成 1/30、2/30。内置 Bullet 路径按 `parameterReferenceRateHz` 换算 ERP、CFM 与软体逐步阻尼，外部求解器只收到单步的 `seconds`、ERP、CFM 和迭代数，无法区分"用户提高物理帧率"与"用户提高播放速度"，也不能按参考率归一速率相关参数。PPF 的内部子步按作者步长自适应，播放帧率改变时子步数与每墙钟秒的开销一起变化。
2. 求解器吞吐与宿主每帧追赶预算的交互。真实 Release 宿主加旧 PPF DLL 的隐藏窗口探针显示：46 刚体场景两种引擎都按设定速率播放；181 刚体、301 刚体场景求解变慢后，宿主 `playback_catchup.cpp` 的每帧 8 ms 追赶预算跑不完应走的固定步，游标被钳到已完成的物理时刻，时间轴随之减速。301 刚体、播放 30 FPS 时 PPF 呈现 26.0 帧/秒、游标 0.42–0.47 倍实时、5 秒结束滞后 2.51 秒，内置引擎为 32.5 帧/秒、0.43–0.50 倍、滞后 1.87 秒。把物理帧率从 60 降到 30（步数减半）后 PPF 滞后降到 0.49 秒、游标回到 0.85 倍，确认时间轴减速来自每帧步进量而非时间轴算术。

**接口改动。** `mms.physics.backend` 增加次版本 1.3 与可选能力位。

- `MMS_PHYSICS_BACKEND_TIMING_MINOR`（3）：宿主在服务表 `h.minor` 中回显 1.3。
- `MMS_PHYSICS_CAP_STEP_TIMING`：求解器注册时声明后，`step` 收到扩展记录 `MmsPhysicsStepV1_1`（64 字节，头部 `{sizeof, 1, 1}`）；未声明的求解器继续收到原 1.0 记录（48 字节，`minor` 0）。
- 扩展字段：`timelineSpeed`（每播放秒对应的作者秒数，30 FPS 播放为 1、60 FPS 为 2）、`stepRateHz`（每播放秒派发的步数，只在修改物理帧率时变化）、`referenceRateHz`（宿主校准速率相关参数所用的参考率，默认 60）、`frameBudgetSeconds`（宿主单个 FrameDriver 追赶段允许物理使用的墙钟秒数，当前 0.008，离线为 0）。墙钟步长为 `seconds / timelineSpeed`，作者步率为 `stepRateHz / timelineSpeed`。

**宿主实现。** `physics_backend::StepTiming` 由 `DynamicsWorld` 保存并在内部子步传给 `physics_backend::Step`；`physics_frame.cpp` 在设置求解器参数的位置按播放/定帧、空闲预览两条路径填入时间轴速度、步率、参考率与追赶预算，`physics_bake.cpp` 的离线世界副本使用作者速度 1、自身步率与 0 预算。播放追赶预算与 `playback_catchup.cpp` 的截止时间共用 `playback_timing::kPhysicsCatchUpBudgetSeconds`，避免两处数值漂移。注册表记录求解器能力，只有声明时序能力的求解器才构造扩展记录，其余求解器在 `physics_solver::World::Step` 中被降级为精确的 1.0 记录。物理求解器服务允许请求到 1.3，旧版本请求继续返回原有表。

**PPF-Bone 接入。** 插件先请求 1.3，失败回退 1.0；只有宿主支持 1.3 时才声明能力位。`rigid_world.cpp` 校验扩展记录（`minor >= 1`、`size >= 64`、速度为正、两个频率在 1–1000），非法记录退回旧路径。子步先按 `referenceRateHz` 归一，使默认设置下内部 `dt` 恒为 1/60 作者秒；再用最近步的墙钟耗时 EMA 计算实时预算：单步可用墙钟取 `min(1 / stepRateHz, frameBudgetSeconds)`，`nPace = clamp(floor(0.85 * 单步预算 / 每子步成本), 1, 8)`，最终子步取归一值与预算上限的较小值。取较小值的原因：60 FPS 播放时一步覆盖 1/30 作者秒，天然比 30 FPS 播放的一步贵，而宿主每个追赶段只给 8 ms，仅按 `1 / stepRateHz`（16.6 ms）设预算不足。`stepRateHz` 与播放帧率无关，因此求解器饱和时每墙钟秒的开销不再随播放帧率变化；预算下限为 1 子步，单个子步本身超预算时仍会滞后。

**验证（2026-11-25 实机）。** 新宿主 exe `E489D05B…`（PPF DLL `7469997D…`）隐藏窗口启动后，用命令 `32925` 打开“物理运算设置”，引擎下拉含 `Bullet 3`、`Bullet 2.75`、`PPF-Bone`；选中 `PPF-Bone` 后出现 `计算设备` 下拉（id 4000，CPU 可选、CUDA 灰显不可选）与 `最大内部子步 (1–8)` 输入框（id 4001，默认 8）。持久化值 `{"maxSubsteps":4}` 使对话框显示 4，改为 2 并确定后 `data/settings.json` 的 `physicsEngineSettings.PPF-Bone` 为 `{"computeDevice":"cpu","maxSubsteps":2}` 且其余节保留；写入 `{"computeDevice":"cuda","maxSubsteps":99}` 时读出即修复为 CPU/8，确定后归一化。46 体 PPF 场景 30 FPS 播放呈现 58.77 帧/秒、游标 1.00、结束滞后 +0.000 秒、派生 59.9 步/墙钟秒，in_sync。宿主单测 `physics_engine_settings_tests`、`physics_backend_tests`（含插件 fixture 模式）、`playback_timing_tests` 均 exit 0；PPF `mms_ppf_smoke` exit 0。证据：`build/physics-engine-settings-20261125/`（report.json、SUMMARY.md、对话框截图与探针数据；本地运行证据，未随本文发布）。

**改动清单。**

| 文件 | 改动 |
| --- | --- |
| `sdk/mms/include/mms/physics_backend.h` | 新增 1.3 服务次版本、可选能力位与 `MmsPhysicsStepV1_1`，静态断言 64 字节与字段偏移。 |
| `sdk/mms/physics-backend.md`、`sdk/mms/README.md`、`docs/abi/compute.md` | 记录协商方式、字段语义、换算公式、向后兼容与离线路径取值。 |
| `src/plugins/manager.cpp` | 物理后端服务接受 `minor <= 3`。 |
| `src/plugins/physics_solver_registry.*` | 注册时保存能力位；`WantsStepTiming()`；扩展记录的派发与非声明求解器的 1.0 降级。 |
| `include/mikumikustudio/physics_backend.hpp`、`include/mikumikustudio/dynamics_world.hpp` | `StepTiming` 类型、三参 `Step`、`DynamicsWorld` 成员与传递；两参 `Step` 保留默认值。 |
| `src/physics/physics_backend.cpp` | 外部求解器调用按能力选择 1.0/1.1 记录，实际步进仍是宿主固定子步。 |
| `src/physics/physics_frame.cpp`、`src/physics/physics_bake.cpp` | 各步进路径填入时间轴速度、步率、参考率与帧预算（离线为 0）。 |
| `tests/physics_backend_tests.cpp`、`tests/playback_timing_tests.cpp` | 旧求解器仍收 1.0 记录；时序求解器逐字段收到 24/30/60/120 FPS 的时间基准；校验 `seconds / timelineSpeed == 1 / stepRateHz`、参考率与帧预算透传、空闲预览取值。 |
| `include/mikumikustudio/playback_timing.hpp`、`src/app/playback_catchup.cpp` | 追赶预算提取为 `kPhysicsCatchUpBudgetSeconds`，截止时间与 ABI 字段共用同一数值。 |
| `tests/plugins/physics_solver_fixture.cpp` | 协商预期更新到 1.3（1.4 与 2.0 仍拒绝）。 |
| `MMS-ABI-integration/CMakeLists.txt` | `physics_backend_tests` 补链 `winmm dsound`，与同目录其它宿主测试一致。 |
| `PPF-Bone/mms/plugin.cpp`、`rigid_world.cpp`、`rigid_world.hpp`、`smoke_test.cpp`、`README.md` | 1.3 协商、扩展记录校验、参考率归一、实时子步预算与对应的 fixture/文档。 |

**验证。**

- 宿主 `physics_backend_tests` 两种模式、`playback_timing_tests` 均退出码 0。新增断言覆盖：无能力位求解器收到 `h.size == 48`、`minor == 0`；声明能力的求解器收到 `h.size == 64`、`minor == 1` 且四个字段逐值相等；24/30/60/120 FPS 的时间轴速度与 60/120 Hz 步率满足墙钟不变式；参考率 48 与 8 ms 帧预算透传；空闲预览使用时间轴速度 1、自适应步率与 8 ms 预算。
- PPF `mms_ppf_smoke` 退出码 0：同一作者时长在 `timelineSpeed = 1`（60 × 1/60）与 `timelineSpeed = 2`（30 × 1/30）下终点偏差 0，未声明能力的旧步进对照偏差 1.962；单步预算取 `min(1 / stepRateHz, frameBudgetSeconds)`、0.85 系数、EMA、下限与上限由纯函数边界断言覆盖；帧预算越界的扩展记录会整条回退旧路径；旧 1.0 宿主协商与能力断言保留。
- 真实 Release 宿主（隐藏窗口、DX9 离屏、`mms.render` Present 探针 + 宿主导出的播放游标）对比新旧构建的重场景数据见下方实测小节。
- 构建方式限制：本会话沙箱中 ninja 构建模式会在执行子命令后挂起，PPF 插件改用 `ninja -f build-Release.ninja -n -v` 取出待执行边并在 VsDevCmd x64 环境中按相同 flags 执行；宿主仍用 MSBuild/CMake 构建。标准 `cmake --build` 需在正常环境复跑确认。

**边界。** 8 ms 每帧追赶预算本身没有改动：预算耗尽时宿主仍会把播放游标钳到已完成的物理时刻，所以单个 host step 仍超预算的重场景会慢于设定帧率，降低物理帧率、减少刚体或换用更高性能求解器仍是当前替代做法；本次只是把该预算作为可选字段告知求解器，让求解器有机会把单步压到预算内。真实宿主验收只覆盖 DX9 离屏窗口、5 秒短播和本机三种场景；DX12、MME、多秒长播、音画同步与真实 GPU 负载未测。PPF 的重场景数据来自宿主叠加生成的重模型，不是用户的原始场景。时序功能是可选协议，旧宿主与未声明能力的求解器行为不变。

**实测。** 真实 Release 宿主，隐藏窗口 DX9 离屏，5 秒播放，探针经 `mms.render` Present 回调和宿主导出的播放游标逐帧取值；物理帧率取默认 60，播放帧率 30/60。表里"PPF 旧"指未接入 1.3 时序的 PPF DLL，"干净基线"指已接入参考率归一与实时子步预算、但还没有 `frameBudgetSeconds` 的中间构建，"PPF 新"指当前构建。跨轮机器负载有变化，因此以干净窗口重跑和对照组为准。

| 场景（刚体/关节） | 引擎与版本 | 播放 FPS | presented 帧/秒 | 游标速率（末段） | 5 秒结束滞后 |
| --- | --- | ---: | ---: | ---: | ---: |
| 46 / 27 | 内置 Bullet3 | 30 | 58.8 | 1.000 | -0.02 s |
| 46 / 27 | PPF 旧 / 新 | 30 | 58.8 / 58.8 | 1.001 / 1.000 | -0.01 / -0.03 s |
| 181 / 108 | 内置 Bullet3 | 30 | 58.4–58.9 | 1.000 | -0.12 s |
| 181 / 108 | PPF 旧 | 30 | 46.3 | 瞬时 1.5 后回落 | +0.13 s |
| 181 / 108 | PPF 新 | 30 | 57.9–58.2 | 1.001 | -0.05 s |
| 181 / 108 | PPF 新 | 60 | 53.7（干净基线，无帧预算）/ 57.8–58.4（有帧预算） | 1.99 | -0.15 至 -0.17 s |
| 301 / 196 | 内置 Bullet3 | 30 | 50.3（干净窗口；负载下曾 41.7–45.4） | 1.00 | -0.12 s |
| 301 / 196 | PPF 旧 | 30 | 26.0 | 0.42–0.47 | +2.51 s |
| 301 / 196 | PPF 新 | 30 | 49.6–50.3（干净窗口重跑 49.6） | 1.00（分段 0.83–1.15） | -0.04 至 -0.10 s |
| 301 / 196 | PPF 新 | 60 | 49.0（干净窗口；无帧预算的干净基线 48.4–50.4） | 1.59–1.65（要求 2.0） | +1.63 s（干净基线 +1.44–1.62 s） |

解释：

- 181 刚体场景，参考率归一与实时预算把 PPF 从 46.3 帧/秒、瞬时滞后 0.63 秒提升到 58 帧/秒、跟随墙钟；60 FPS 播放的干净窗口重跑为 58.4 帧/秒，比无帧预算的干净基线 53.7 帧/秒高 8.8%，与 30 FPS 播放的 58.2 帧/秒基本持平，说明每墙钟秒的开销不再随播放帧率明显变化。
- 301 刚体场景，旧构建在播放 30 FPS 时时间轴只有约 0.42–0.47 倍实时；加入参考率归一与实时子步预算后，干净窗口重跑为 49.6 帧/秒、游标速率 1.00、结束滞后 -0.04 秒，与干净基线持平。播放 60 FPS 时仍然滞后：干净窗口重跑 49.0 帧/秒、游标 1.59–1.65 倍、结束滞后 +1.63 秒，与无帧预算的干净基线（48.4–50.4 帧/秒、+1.44–1.62 秒）量级相同，说明 `frameBudgetSeconds` 对这一极端场景没有治愈效果：PPF 单个 host step 仍超过 8 ms，宿主每追赶段只能完成约 1 个固定步，而 60 FPS 播放需要约 1.24 步/帧。
- 46 刚体场景两版本一致，回归通过。
- 机器负载会显著改变 301 刚体场景的呈现帧率和滞后。外部工作流曾在 `build/modern` 编译 `system_settings_ui_tests`（04:30–04:54），期间内置引擎对照也出现 A 判定和更大滞后；等其退出并确认空闲后重跑，内置引擎与 PPF 30 FPS 都回到同步，之前看到的 PPF 30 FPS 回退与内置退化均为负载噪声，不再作为结论。

证据：`build/physics-step-timing-20261125/`（report.json、SUMMARY.md、CLEAN-SUMMARY.md、evidence/clean_rerun.json、逐 run 的 probe.csv/host.log 与探针源码；本地运行证据，未随本文发布）。探针与复现脚本不依赖仓库构建产物。结论以外部构建退出、进程扫描确认空闲后的干净窗口重跑为准。

<a id="record-physics-realtime-drop"></a>
## 实时播放按计算速度丢步与完整计算路径（2026-11-25）

需求：实时播放时物理计算跟不上就按计算速度减帧、以较低呈现帧率继续播放，行为对所有物理后端共同生效；物理烘焙、视频录制与图片序列导出仍完整计算。接口需要时写入 ABI。

**上游检查。** 已 fetch PPF-Bone 仓库，`origin/main` 更新到 `9748036`（含 1.0.68、solver 2026.11.24 与 CUDA/Blender 修复）。上游没有 MMS 物理后端或实时播放相关修改（`mms/` 只在本地 `mms-abi-cpp` 分支），因此按宿主策略实现。

**实时播放丢步。** 之前的实时播放（未定帧、无跟踪输入选择）在 8 ms 追赶预算耗尽后把呈现游标钳到已完成的物理时刻，外部求解器慢时整个时间轴减速。现在同一情况下：

- 丢弃本帧未算的固定步：物理时钟直接推进到墙钟目标（`ceil((target - completed) * rate - eps)` 步），显示采样在新时刻重新初始化；
- 播放游标按墙钟目标推进，物理结果停在最后完成的步，呈现帧率降到求解器能承受的值；
- 下一帧从新时钟继续，不重放被丢区间。

策略在宿主层实现，内置 Bullet 3／2.75 与所有外部求解器共同生效。实时预览与播放共用这一预算；定帧录制、图片序列导出和物理烘焙不走该路径。

**完整计算路径写进 ABI 语义。** `MmsPhysicsStepV1_1.frameBudgetSeconds` 取 0 表示完整计算、无逐帧预算：离线模拟、定帧录制、图片序列导出都传 0；只有实时播放与实时预览传 0.008。宿主此前在定帧录制时也传 8 ms，外部求解器会按实时预算降低内部子步；现在 `physics_frame.cpp` 只在非定帧的时间轴路径填 8 ms，录制与导出填 0，烘焙本来就是 0。PPF 把 0 解释为无实时预算，保持参考率归一后的完整子步；实时路径继续用实测耗时限制子步。

**改动清单。**

| 文件 | 改动 |
| --- | --- |
| `src/app/playback_catchup.cpp` | 实时播放超预算丢步并推进到墙钟目标；定帧录制前导返回已完成时刻，由 FrameDriver 下一趟继续，不跳过固定步。 |
| `src/physics/physics_frame.cpp` | 定帧录制与导出路径填 `frameBudgetSeconds = 0`，实时播放/预览填 0.008。 |
| `sdk/mms/include/mms/physics_backend.h`、`sdk/mms/physics-backend.md` | 明确 0 表示完整计算、非 0 表示实时预算。 |
| `tests/playback_timing_tests.cpp` | 实时播放丢步、不重放、录制前导跨趟完整计算、定帧播放完整计算、外置求解器探针断言录制路径收到 0 预算。 |
| `docs/guides/physics-baking.md` | 用户可见行为：实时播放可能降帧，播放/音频不被拖慢；录制、图片序列与烘焙完整计算。 |
| `PPF-Bone/mms/rigid_world.hpp`、`rigid_world.cpp`、`smoke_test.cpp`、`README.md` | `frameBudgetSeconds = 0` 时不做实时降步、完整计算；`+inf` 预算先夹紧为子步上限再转整数。 |

**验证。**

- 单元：`playback_timing_tests` 退出码 0。慢步进实时播放一帧内丢 5 步推进到 0.1 s、下一帧不重放；定帧录制前导分 3 趟算完 3 个固定步；`AviRecordFps = 30` 的定帧播放用慢步进仍算完 4 个固定步；外置求解器探针断言实时播放收到 8 ms、定帧录制收到 0。
- PPF `mms_ppf_smoke` 退出码 0：零预算时`StepWallBudget` 返回 `+inf`、`PacedSubsteps` 夹到 8，timed 路径与旧记录逐步 bit-exact，归一轨迹与 30 FPS 参考一致；实时 8 ms 预算与越界回退断言保留。
- 真实宿主（空闲窗口，5 秒，物理帧率 60）：301 刚体 PPF 播放 60 FPS 的 presented 为 50.0 / 46.5 帧/秒，游标速率 2.014 / 1.992，结束滞后 -0.016 / -0.013 秒，判定 in_sync（丢步前为 1.59–1.65 倍、+1.63 秒）；301 PPF 播放 30 FPS 为 49.6 帧/秒、游标 1.0、-0.005 秒；301 内置 60 FPS 为 54.0 帧/秒、游标 2.0、in_sync（同一策略对内置生效）；181 体 PPF 60/30 FPS 与 46 体均 in_sync，无回退。
- 丢步时 `clock.step` 记入被丢弃的步，游标派生的步数会饱和在要求值；执行步数按呈现帧率推断为 50.0 / 46.5 步/墙钟秒，比要求 60 少 16.7%–22.4%，据此判断确实降帧。录制/导出路径的完整计算由上述单元与求解器契约覆盖，未做逐子步的运行期计数。
- 最终构建（含 `frameBudgetSeconds = 0` 完整计算语义，host `B3D8C8F3` / PPF `2A8CFC5C`）复测：301 刚体 PPF 60 FPS 为 52.2 帧/秒、游标 2.0、-0.004 秒；181 体 60 FPS 为 57.8 帧/秒、2.0、-0.018 秒；46 体 30 FPS 为 58.9 帧/秒、1.0、-0.017 秒，均 in_sync，实时路径与上一轮一致、无回退。
- 证据：`build/physics-step-timing-20261125/drop/`、`build/physics-step-timing-20261125/budgetzero/`（report.json、SUMMARY.md、逐 run 数据、复现脚本；本地运行证据，未随本文发布）。

**边界。** 丢步不补算，过载时物理轨迹与完整计算不同，动态刚体相对动画会逐渐落后；只在实时播放发生，录制、导出与烘焙按 ABI 的 0 预算完整计算。丢步量由每帧预算与求解器速度决定，降低物理帧率或减少刚体可降低触发频率。单子步仍超预算时实时呈现帧率继续下降但时间轴保持。宿主与 PPF 都不暴露实际执行步数计数，验收以呈现帧率和游标为准。

<a id="record-physics-engine-settings"></a>
## 物理引擎专属设置（2026-11-25）

需求：外部物理求解器常有自己的参数（计算设备、内部子步数、精度或后端开关等），此前只能由插件自己保存和编辑。要把这些参数放进宿主“物理运算设置”对话框，与内置引擎的帧率设置同处一个面板，按引擎分别记住，并在下一次启动后、求解器第一次创建世界之前恢复。

**接口（1.4）。** `sdk/mms/include/mms/physics_backend.h` 已由 SDK 负责人先行提交：新增 `MMS_PHYSICS_CAP_ENGINE_SETTINGS`（1<<8）、`MMS_PHYSICS_BACKEND_SETTINGS_MINOR`（4）与 `MmsPhysicsSolverWithSettingsV1`（`MmsPhysicsSolverV1 base` + `settingsSchema` + `applySettings`，64 字节，表头 `{sizeof, 1, 4}`）。能力位与两个回调必须同时出现；该表只追加设置回调，不能与软体表混用。schema 为 UTF-8 JSON（`schemaVersion` 1 与 `items` 列表），值对象只含 schema 里的 `id`。`applySettings` 在第一次创建世界之前和用户确认设置对话框时调用，NULL/空字符串表示恢复默认；非 `MMS_OK` 时宿主保留上一次设置并拒绝关闭对话框。

**宿主实现。** `src/plugins/manager.cpp` 的物理后端服务接受请求到 1.4。注册表识别 `h.minor == 4` 的求解器表并保存两个设置回调，新增 `HasEngineSettings`、`EngineSettingsSchemaJson`（带 64 KiB 上限复制）、`EngineNameUtf8` 与 `ApplyEngineSettings`（busy/异常边界与其它插件回调一致）；能力位与回调齐全性不符时注册返回 `MMS_E_ARGUMENT`，未知表版本返回 `MMS_E_VERSION`（1.3 没有自己的求解器表）。新增 `src/physics/physics_engine_settings.*` 负责 schema 解析与校验、值对象归一化（未知 id 丢弃、缺项补默认、非法或不可用值回退默认）、JSON 序列化、按引擎持久化，以及创建世界前的下发入口。

**对话框。** `src/window/playback_timing_ui.cpp` 在“物理运算设置”的物理帧率行下方按 schema 顺序创建控件：`enum` 为下拉框，不可用选项用灰字绘制并在确认时拒绝；`int`/`float` 为单行输入框，按 `min`/`max` 与有限性校验；`bool` 为复选框。显示控件时按行数加高并下移“恢复默认/确定/取消”，切回内置引擎时销毁控件并恢复原高度；标签按界面语言取 `zh`/`en`/`ja`，缺失语言回退英文。打开对话框时用持久化值（没有则默认值）填充；确认时先 `applySettings`，成功后写设置文件，失败弹框并保持对话框打开；取消不应用也不保存。

**持久化。** 沿用宿主普通设置位置程序目录旁的 `data/settings.json`（`system_settings::Store` 的原子保存与进程锁）：节名 `physicsEngineSettings`，每个引擎显示名称一个对象成员，值对象上限 64 KiB。`src/physics/physics_backend.cpp` 在会话第一次为某求解器创建外部世界之前读取并归一化该引擎的持久化值，通过 `applySettings` 下发，成功后不再重复；没有记录时下发 schema 默认值。求解器未声明能力、schema 为空或非法时宿主不显示控件、不写持久化，仍按原路径步进。

**改动清单。**

| 文件 | 改动 |
| --- | --- |
| `sdk/mms/physics-backend.md`、`sdk/mms/README.md`、`docs/abi/compute.md` | 1.4 服务与能力位、设置文档格式、宿主渲染/应用/持久化与回退说明。 |
| `src/plugins/manager.cpp` | 物理后端服务接受 `minor <= 4`。 |
| `src/plugins/physics_solver_registry.hpp`、`.cpp` | 接受 `h.minor == 4` 求解器表，保存设置回调；能力位/回调校验；`HasEngineSettings`、`EngineNameUtf8`、`EngineSettingsSchemaJson`、`ApplyEngineSettings`。 |
| `src/physics/physics_engine_settings.hpp`、`.cpp` | 新增。schema 解析与严格校验、值归一化与序列化、按引擎持久化（含显式存储路径的测试入口）、`ApplyPersisted`。 |
| `src/physics/physics_backend.cpp` | 为某引擎第一次创建外部世界前应用持久化设置（每个会话一次）。 |
| `src/window/playback_timing_ui.hpp`、`.cpp` | 引擎设置控件的创建/绘制/校验/加高与恢复、确认时应用与持久化、引擎切换重建。 |
| `tests/physics_engine_settings_tests.cpp` | 新增。schema 正反例、默认值/归一化/序列化、按引擎持久化往返与损坏保护、1.4 注册表版本与能力校验、回调 busy 保护、创建前下发。 |
| `tests/physics_backend_tests.cpp` | 内存探针验证持久化值在第一次 `create` 之前送达；插件路径验证加载的求解器暴露 schema 且可应用设置。 |
| `tests/playback_timing_tests.cpp` | 对话框回归：引擎设置控件出现、不可用选项、初始值来自持久化、加高与恢复、确认后应用并持久化。 |
| `tests/plugins/physics_solver_fixture.cpp` | 协商预期推进到 1.4；注册设置表并在 `Stop` 里要求 `applySettings` 先于 `create`。 |
| `tests/README.md`、`CMakeLists.txt` | 新测试登记与构建目标。 |

**验证。**

- `physics_engine_settings_tests` 退出码 0：覆盖 4 类控件的 schema、未知 kind/重复 id/非法默认值/超限文档拒绝、默认值与非法值归一化、临时设置文件的按引擎往返与损坏文件不回写、1.4 表头/能力位/回调校验、`applySettings` 收到逐字节相同的文本、空文本以 NULL 恢复默认、回调内重入返回 `MMS_E_BUSY`、创建前下发持久化值。
- `physics_backend_tests` 两种模式退出码 0：新增 `PASS engine-specific settings applied before the first world creation`；插件模式加载 1.4 fixture 后 `PASS native solver plugin service, normal step and unload` 仍通过。
- `playback_timing_tests` 退出码 0：新增对话框用例在隐藏窗口内驱动真实控件完成切换、校验与确认，现有物理设置对话框三语回归不变。
- 未做真实外部引擎（PPF-Bone）联调：本记录只覆盖宿主侧与内存/免清单 fixture；插件侧的 schema 实现与真实参数效果由插件仓库另行验收。

**边界。** schema 只描述宿主可渲染的四类标量控件，不含分组、文件路径、依赖其它控件的可见性等更复杂的表单；未知字段被忽略而不是报错，插件升级 schema 新增字段时旧宿主按缺省处理。持久化以显示名称为键，显示名称改变后旧值不再匹配并按默认值处理。设置文件损坏时宿主不回写也不显示旧值，按默认值继续。对话框把插件控件放在帧率行下方，插件控件超过约十项时对话框会明显增高，未做滚动区域。

<a id="record-physics-mesh-hulls"></a>
## 物理后端网格派生凸包：宿主侧（2026-11-25）

需求：外部物理求解器目前只拿到解析形状（球/盒/Y 轴胶囊/平面）。模型的实际轮廓由蒙皮网格决定，解析形状与可见网格的偏差让接触和堆叠不自然。迁移分两步：先由宿主采集每个刚体对应的网格点云并通过 ABI 下发，插件侧再据此构造凸包。本记录只覆盖宿主的 phase 1；PPF 插件仍使用解析形状，尚未接入。

**接口（1.5）。** `def5c83` 已提交到 SDK：`MMS_PHYSICS_CAP_MESH_HULLS`（1<<9）、`MMS_PHYSICS_BACKEND_MESH_MINOR`（5）、`MmsPhysicsBodyHullV1`（bodyIndex/pointCount/points，16 字节）与 `MmsPhysicsSceneV1_1`（基场景 + hullCount/hulls，56 字节，表头 `{56,1,1}`）。能力位不是场景需求，不参与创建前检查；1.5 没有新的求解器表，插件继续注册 1.0/1.1/1.2/1.4 的既有表。点云是身体在基场景初始状态下的体坐标空间坐标：宿主拿模型静止顶点、按骨骼权重归属刚体，再用该身体 `initialStates[].world` 的逆变换到体坐标；数组只在 `create` 期间借用。

**宿主实现。** 新增 `src/physics/mesh_hull.*` 纯提取函数：按 rigid 候选筛选顶点（PMX 权重 `>= 0.5` 的槽命中骨骼；PMD `weightPercent >= 50` 归 `bone[0]`，否则归 `bone[1]`；骨骼索引须在模型骨骼表内），只取有限位置，按 2048 点/身体与 262144 点/整体做确定性等距采样，剔除少于 4 点、全部重合/共线或初始矩阵不可逆的身体。新增 `src/physics/mesh_hull_source.*` 保存当前发布的一帧模型描述：`RunPhysicsFrame` 在世界有效后若选中求解器声明了网格凸包能力，就把 `app.ModelSlot` 的模型记录（顶点数组、rigid 与 Bullet 刚体指针）发布为作用域数据，帧返回时恢复前一份；发布只保存借用指针，不复制网格。`physics_backend.cpp` 在 `Session::StepExternal` 构造 create 场景时，按 Bullet 刚体指针把发布的 rigid 匹配到 `Session::native` 的捕获下标，从本次 `Gather` 的 `input[].world` 取初始矩阵，调用提取函数生成 `MmsPhysicsBodyHullV1` 数组；只有声明能力的注册才构造 `MmsPhysicsSceneV1_1`，其余保持原 1.0 场景。注册表新增 `WantsMeshHulls` 与扩展 create 重载，`manager.cpp` 接受服务请求到 1.5。

**回退决定（精确行为）。**

1. 未声明 `MMS_PHYSICS_CAP_MESH_HULLS` 的求解器始终收到 `MmsPhysicsSceneV1`（40 字节，minor 0），测试探针里的回归断言保留。
2. 声明能力但构造时没有发布模型（直接调用 `physics_backend::Step` 的测试路径、帧外重建、或刚体未绑定到活动模型）→ 发送 `hullCount = 0` 的 1.5 场景，求解器按解析形状处理。
3. 平面刚体永不生成凸包，保持解析平面；球/盒/Y 轴胶囊在点云可用时由插件决定是否替换。
4. 每个身体最多 2048 点、整体最多 262144 点；超出时按固定步长等距采样，剩余预算不足 4 点的身体直接省略（保持解析形状）。采样只依赖输入顺序，同样输入得到同样点云。
5. 少于 4 个有限点、所有点重合、共线、初始世界矩阵奇异或含非有限值的身体省略；任意顶点位置非有限时该顶点不参与。
6. 凸包使用模型静止姿态顶点（PMX 顶点/PMD 原始顶点位置），不做蒙皮变形；只使用当前帧 `app.ModelSlot` 里、且 rigid 的 Bullet 刚体指针出现在该世界捕获数组中的模型。多模型或同一身体被多个 rigid 引用时每个身体最多一条记录。
7. 离线烘焙的批量世界副本直接循环 `stepSimulation`、不经过 `RunPhysicsFrame`，因此该路径得到 `hullCount = 0`；播放烘焙的私有世界通过 `RunPhysicsFrame` 步进，`app.ModelSlot` 临时指向副本模型，凸包使用这些副本的网格与刚体。
8. 凸包数组与点云只在 `create` 调用期间有效，世界重建时按当前帧重新采集；求解器不得保存指针。

**改动清单。**

| 文件 | 改动 |
| --- | --- |
| `sdk/mms/physics-backend.md`、`sdk/mms/README.md`、`docs/abi/compute.md` | 1.5 能力位、扩展场景、点云空间、构造与回退规则。 |
| `src/plugins/manager.cpp` | 物理后端服务接受 `minor <= 5`。 |
| `src/plugins/physics_solver_registry.hpp`、`.cpp` | `WantsMeshHulls`；接受 `MmsPhysicsSceneV1_1` 的 `Create` 重载。 |
| `src/physics/mesh_hull.hpp`、`.cpp` | 新增。顶点归属规则、仿射逆变换、采样上限、退化剔除与体坐标点云提取。 |
| `src/physics/mesh_hull_source.hpp`、`.cpp` | 新增。一帧内的模型/刚体绑定发布与作用域恢复、模型记录到描述符的收集。 |
| `src/physics/physics_frame.cpp` | 声明能力的求解器激活时发布当前帧模型。 |
| `src/physics/physics_backend.cpp` | 扩展 create 场景：刚体匹配、初始矩阵逆变换、凸包条目与 1.0/1.5 分支。 |
| `tests/mesh_hull_tests.cpp` | 新增。PMX/PMD 权重阈值、体坐标映射、平面/退化/非有限/奇异剔除、两级上限、重复身体、模型描述符构建与矩阵求逆。 |
| `tests/physics_backend_tests.cpp` | 1.5 探针断言扩展场景与体坐标点云；无网格时的空凸包回退；无能力求解器仍收 1.0 场景；插件 fixture 路径附带合成网格并断言 1.5 场景。 |
| `tests/plugins/physics_solver_fixture.cpp` | 协商 1.5、能力位，`create` 校验 1.5 场景与点云，`Stop` 要求收到网格凸包。 |
| `CMakeLists.txt`、`tests/README.md` | 新源文件与 `mesh_hull_tests` 目标、测试登记。 |

**验证。**

- `mesh_hull_tests` 退出码 0：`mesh hull failures=0`。
- `physics_backend_tests` 普通模式与插件 fixture 模式退出码 0：新增 `PASS mesh-hull create scene, body-local points and legacy fallback` 与 `PASS native solver plugin service, mesh-hull create and unload`；既有物理后端断言全部保留。
- `physics_engine_settings_tests`、`playback_timing_tests` 退出码 0，1.3/1.4 回归不受影响。
- `ctest -R "mesh_hull_extraction|physics_backend_selection|physics_backend_plugin|physics_engine_settings"` 全部通过。
- 未做真实模型与真实外部求解器的运行期验收：本记录只有合成 PMX/PMD 顶点与免清单 fixture；PPF 插件尚未消费凸包，实际接触/稳定效果留待迁移 phase 2。

**边界。** 凸包按静止姿态顶点构建，对大幅蒙皮变形（裙摆、长发）可能偏保守或偏大；宿主不做凸包简化（凸包由插件构造），只给点云，因此点数上限直接决定插件侧构造成本。离线批量烘焙目前回退解析形状。多帧之间模型和刚体指针变化时，世界重建会重新采集；若插件在帧外重建世界，会得到空凸包。跨进程/线程没有新增同步：发布数据是 UI 线程上的线程局部状态，只在宿主步进路径内可见。


<a id="record-physics-ppf-solver-migration"></a>
## PPF 完整求解器迁移可行性（2026-11-25）

用户要求把 MMS 的 PPF 物理后端改为「网格派生凸包 + 完整 PPF 求解器」。网格凸包部分已落地并验收：ABI 1.5（`MMS_PHYSICS_CAP_MESH_HULLS`、`MmsPhysicsSceneV1_1`）由宿主从真实模型顶点生成 body-local 点云（PMX 权重 >= 0.5、PMD weightPercent >= 50），插件用 `btConvexHullShape` 构建接触形状；点云超过 32 点时经 `btShapeHull` 简化到 <= 64 顶点，`feature`/`radius` 仍取原始点云。宿主提交 `759246a`、插件提交 `d3ff050`/`260c0de`/`5a96f34`（诊断钩子默认关闭）。插件内 A/B 计时显示简化把每子步接触耗时降低 3.4-4.2 倍，301 体 presented 约 +3~4 fps，46 体无回归。

完整求解器迁移的结论来自官方 Windows CPU/CUDA 运行时（solver-2026.11.24，421 MB 运行包）的无头驱动实测：

- **吞吐**：真实 40 体刚性凸包场景，PDRD 面路线 CPU 80.9 ms/帧、CUDA 46.3 ms/帧；tet 实体路线 659/157 ms/帧。toy 场景 9.3/12.6 ms/帧。MMS 实时预算 8 ms/step，需靠掉步保时间线。
- **逐步输入**：free-run 可产出 latest frame 但没有逐步输入注入 API；held 模式单步往返 94-107 ms/step，12 体 update->下一帧 41 ms。要 60 Hz 级交互，solver 侧需新增共享内存 step IPC；估算 Rust 1,200-1,800 行、单人 2-4 周（file sidecar 过渡 300-500 行、3-5 天，无真正握手）。
- **硬关节**：D6 v7 weld/hinge 与 V5 hard hinge 在 CPU/CUDA 均 `G2_HARD_INVERSE_FAILED`。根因在 `driver/step.rs` 把 hard-active 路径的 PCG 容差钳到 `min(cg_tol, 1e-8)`，实际残差停滞在 1.0e-7~2.0e-8；geometry transport 误差 2.98e-9，payload/root 均被接受。上游已移除硬关节新建入口，修复需 solver 侧预条件/容差改造，非小改动。
- **6DOF 弹簧**：soft ball anchor 只有各向同性线刚度 + 单角度刚度/阻尼/max_angle；V4 有 per-axis compliant 角通道但没有 per-axis 线刚度/equilibrium；MMS 的 6DOF 弹簧只能近似。
- **运行时**：421 MB 双后端包，含便携 Python/服务；且 CPU/CUDA 需按后端设置 `CARGO_TARGET_DIR`/`PPF_BACKEND` 或分进程启动。

**结论。** 现有发布版完整 PPF 求解器不能作为 MMS 实时物理后端的等价替换：硬关节不可用、无逐 step 输入通道、6DOF 语义缺口、真实多体吞吐远高于实时预算。可接受的降级方案是「软关节 + streaming/掉步」或先做离线烘焙桥接，但两者都不满足完整语义。要达成原目标，需先在上游 solver 完成 step IPC 与硬关节/6DOF 改造；这是按周计的上游工程，必须由用户决定是否投入。当前实时后端继续使用本地 CPU 插件（网格凸包 + 简化）；证据在 `.tmp-ppf-solver-spike/` 与 `.tmp-ppf-playback-repro/`，本记录不随发布包分发。
