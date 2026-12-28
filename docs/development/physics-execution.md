# 物理执行顺序与并行边界

## 烧录与回写

- `physics_bake.cpp` 保留场景槽位顺序，另建稳定的姿态执行顺序。相同显示顺序按槽位先后处理，前后两次骨骼求值复用该顺序。动态骨骼表表示哪些骨骼具备物理能力，不代替逐帧的禁用标记。
- 烧录帧用整数计算步号和余数。需要插值时先保存下端点，再推进至上端点。低于 30 Hz 时多个输出帧可以共享同一对端点；只向关键帧写入插值结果，不回灌物理世界。
- `physics_frame.cpp` 在转换刚体矩阵前先恢复异常状态。关节修正会改写刚体和矩阵缓存，必须保证后续关节读到修正结果。先完成所有世界矩阵回写，再求局部骨骼姿态。

## Windows 私有刚体重放

[`ReplayPoseFrames`](../../src/plugins/physics_simulation.cpp)和异步烘焙在独立副本上逐步求解。调用方须指定同一工程的冻结来源与初态时间。先约分再换算整数步，拒绝不落在步边界上的样本。按时间排序后推进，重复时间各自持有引用，全部成功才按原顺序交付。提前失败或取消时释放中间姿态。见[范围与限制](../PLUGIN_VIEWPORT_RENDERING.md#历史物理的支持范围)。

[`physics_backend_tests --replay-only`](../../tests/physics_backend_tests.cpp)从现场 Bullet 捕获一个动态球，配合合成骨骼和半帧冲量，从 −1/30 秒开始按 60 Hz 推进六步。六次请求只求值五个不同姿态。重算与异步烘焙相符，现场刚体、已提交状态及暂存状态保持不变。

## Linux 无窗口物理步进

[`mms_core`](../../tools/mms_core.cpp) 单用 `--physics` 时走内置 Bullet。配合 `--solver` 和 `--solver-id` 时，由[外部模块](../../sdk/mms/physics-backend.md#linux-命令行刚体求解)完成刚体积分。两条路径共用[固定步采样](../../src/core/physics.cpp)。

1. 第 0 帧只同步初始姿态并建世界。每个实际物理步按步末时间求值骨骼、VMD 物理开关和表情。外部路径在刚体运动类型改变时重建世界，保留其余刚体的当前姿态和速度。
2. 先累积重力，再按顺序应用 [PMX 2.1 冲量](pmx21.md#实现范围)。内置路径在 Bullet 积分前的回调处理冲量。外部路径把处理后的力、力矩和速度交给插件，宿主不再额外积分。持续清零时，无接触、无约束的测试刚体保持原高度，解除清零的第一个物理步恢复下落。
3. 用 `步号 × 30 / 步率` 得到实际求值时间，校正浮点取整得到的上端点。请求恰好命中端点时直接取该步，落在两步之间才插值。重复输出同一时间不追加步进，向前跳过显示帧仍逐步求解，时间回退时从第 0 帧重放。

## 并行可行性

| 候选 | 现有依赖 | 允许并行的前提 |
|---|---|---|
| Bullet 物理岛 | 同一世界的 `TunedConstraintSolver` 复用约束行、摩擦、临时刚体池；混合后端还会在内置步进期间临时切换刚体质量和标志 | 由接触与关节生成独立岛，隔离求解器及临时池，禁止多个任务写同一刚体或共享接触点，按确定顺序合并。混合后端、外部求解器和软体仍先串行 |
| 不同模型的骨骼 | `bone_transform.cpp` 会读取外亲模型，IK 和继承会回写先前骨骼；`physics_scale.cpp` 使用共享模型状态表 | 逐帧解析外亲关系，冻结输入及缩放状态，只调度无依赖的模型组。循环依赖、重叠写集或动态切换时保留原顺序 |
| 单模型回写 | 刚体可能共享骨骼，关节链共享端点；局部姿态依赖父骨骼世界矩阵 | 先以独立只读快照验证可并行的矩阵转换，关节修正保持有序，世界矩阵完成后再进入局部阶段 |

**已接入的默认安全并行子集**：
- [物理岛求解器](../../src/physics/physics_backend.cpp)对 `TunedConstraintSolver` 且**完全无共享刚体（含动态、运动学与静态刚体）**的独立岛启用每线程私有求解器与 `btStackAlloc(2 MiB)` 并行求解，并使用 RAII `JoinGuard` 保证异常安全（`island < 0`、存在 `debugDrawer`、单岛或检测到任何共享刚体时自动回退串行；`MMS_PARALLEL_PHYSICS_ISLANDS=0` 可关闭）。
- [物理帧](../../src/physics/physics_frame.cpp)在多模型（`activeModelCount >= 2`）、无软体、非混合求解且 `preSyncedScale` 条件下并行执行 `ModelKinematicSyncImpl`（`MMS_PARALLEL_MODEL_PHYSICS=0` 可关闭），并使用 RAII `JoinGuard`。`ModelPhysicsReadback` 因 `bone_scale::ResolvePhysics` 写入模块级 `states` 映射，当前保持串行。
- 验证并行原型或对比性能时仍应分别记录骨骼求值、运动学同步、求解、回写耗时，在相同构建、输入和固定步数下做 ABBA 对照。

## 外部求解器联测

Windows x64 Release 的 [production_solver_tests](../../tests/production_solver_tests.cpp) 直接加载 Bullet3、PPF-Bone 和 NeDO 的工作区 DLL，分别以 PPF CPU、CUDA 配置运行。两轮各有 Bullet3 刚体 3 步、PPF 离线刚体 17 步、NeDO 刚体 11 步和软体 12 步。三个插件分别创建和释放 1、2、10 个世界。复验命令见[定向测试](testing.md#插件副相机抗锯齿与外部物理)。

PPF 的私有桥接按步传入宿主重力。零重力下初始高度 10 保持不变，切到 -9.81 后两步高度为 9.991855，恢复零重力后停止额外加速。运动学根链连续 12 步未触发回退。PPF 和 Bullet3 未登记布料回调。NeDO 的小型布料夹具覆盖节点回写、锚点冲量、合批重建、纯布料与分离。跨求解器接触由测试注入并检查内置接管。

[PMX 2.1 联测](../../tests/production_solver_pmx.inc)生成并加载带一个球体、三角布片和固定点的文件，让宿主生成接触、调用 NeDO、回写顶点和刚体。接触间隙按 [SDK](../../sdk/mms/physics-backend.md) 计算为法向投影加 `offset`。原实现把偏移量的符号取反，整体平移到 Y=5 和 Y=−5 时同一布片分别移动 0 和 3.782226。修复后两处均移动 0.072392，球体获得一次 −1.448130 的反作用冲量，速度为 −0.724065。屏蔽碰撞后两处均无接触、位移和冲量。

NeDO 独立测试对照 4 和 1025 个节点，核对质量 0.5 的节点在 60 Hz 下修正 0.25 时，迭代 1 次或 8 次的反作用均为 −7.5。四节点顶点与面接触按带符号的重心权重分配校正量，固定点不动且不产生刚体冲量。该项直接使用求解器接口，复杂工程的跨域接触及体积软体仍待验收。

## 定向验证

在 `build/modern/tests/Release` 运行 `physics_pose_tests.exe`、`physics_scale_tests.exe`、`pmx_joint_tests.exe`、`mesh_hull_tests.exe` 以及 `physics_bake_tests.exe --scene-physics`。烧录测试使用已知位移的求解器核对上下端点插值，并检查取消、风力复现和临时缓存释放。

WSL x86-64 的 Release 构建指定 `MMS_TEST_SOLVER_PLUGIN` 为本机 `MmsBullet3.so`。GCC 13.3 通过 8 项 CTest，Clang 18.1 加入相机后通过 9 项，均覆盖冲量清零和小数帧端点。日志位于本地 `build/pipeline-check/` 下的 `cpu-step-order.log`、`cpu-materials-final.log`、`clang-step-camera.log`。

- [`core_physics`](../../tests/core_physics_tests.cpp) 和 [`core_solver_scene`](../../tests/core_solver_scene_tests.cpp) 分别核对内置与外部路径清零及恢复重力。后者另用步数计数器核对 150 Hz 下的 8.8 帧，恰好命中及重复请求都停在第 44 步，比它大一个可表示浮点间隔才推进到第 45 步。真实插件用例还覆盖 VMD 切换、运动学碰撞、六自由度限位和弹簧。
- [`core_solver_cli`](../../tests/core_solver_cli.cmake) 检查 PMX 与 VMD 导出、加载失败、取消后保留已完成输出和拒绝覆盖插件。实际模型记录位于 `build/pipeline-check/core-impulse/solver-real/`。三个模型分别含 187、1445、415 个刚体，60 Hz 下按 0、1.25、0、1.25 帧导出，同一时间的 OBJ 哈希分别一致。含一个软体的模型按预期被外部路径拒绝。
- `build/pipeline-check/vk-real-models.log` 中，上述三个刚体模型均使用同一 CPU 插件，切换 CPU 与 Vulkan 软件驱动 llvmpipe 蒙皮后，所测 OBJ 的位置和法线最大误差均为 0。软体样本使用内置物理。该对照仅覆盖所测网格，外部软体回调、硬件加速和跨系统轨迹一致性仍待验证。
