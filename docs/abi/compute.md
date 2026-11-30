# 计算、物理、绑定与烘焙

[返回功能总览](README.md)

## 独立刚体仿真域

`mms.physics.simulation` 1.0 让插件以复制后的刚体、关节和初始状态创建 CPU 域。域内每次试算从已提交状态运行一个固定步长，接受每步运动学与外力输入、按顺序应用冲量，并在暂存区返回状态。提交、丢弃和重置与播放世界分开。生命周期以插件为边界，停止前回收域。[SDK 契约](../../sdk/mms/physics-simulation.md)

普通启动的测试插件从真实 PMM 的冻结场景帧读取冲量，映射到独立刚体，检查局部线冲量、惯性张量、清速、拒绝后不推进和丢弃后逐字节复算。另一个免清单插件验证句柄归属。构造的多刚体场景验证 100 个固定子步的地面碰撞和运动学关节。[运行验收](../../build/physics-simulation-20261121/verification.json)

1.1 通过 `CapturePhysicsProject` 复用实时后端的形状及关节提取，冻结当前工程的刚体初态与模型绑定。宿主验证帧句柄归属及工程代次、修订，再由 `Store::TickFromFrame` 按模型身份和刚体编号映射有序冲量。普通 DX9 与原生 DX12 使用两份 PMX 保存的 PMM 验证四个刚体和一条关节、同编号的不同模型、与手动映射逐字节一致、1.0 二进制插件归属校验及重开工程后的新旧配对。[SDK 契约](../../sdk/mms/physics-simulation.md#11-从工程捕获刚体和关节) · [运行验收](../../build/physics-project-capture-20261121/verification.json)

1.2 通过 `tickFromPoseFrame` 同时消费冻结冲量和绑定骨骼姿态。工程捕获与实时物理共用 `BuildRigidFollowBase` 计算刚体绑定变换，`EvaluationStore::UsePhysicsFrame` 校验来源及生命周期后再读取姿态。普通 DX9 和原生 DX12 的 PMM 验证非零骨骼枢轴、刚体和 VMD 旋转合成、按固定子步得到的运动学速度、显式驱动覆盖及丢弃后逐字节复算。定向测试验证会改变碰撞形状的缩放被拒绝，单纯枢轴位移可继续驱动。[SDK 契约](../../sdk/mms/physics-simulation.md#12-用冻结骨骼驱动运动学刚体) · [运行验收](../../build/physics-frozen-kinematics-20261121/verification.json)

1.3 通过 `readBoneSeed` 读取暂存或已提交状态的骨骼读回矩阵。工程捕获保存原生刚体模式和逆绑定矩阵，读回按模型刚体顺序选择最后一个绑定的动态刚体，返回骨骼 ID 和冻结关键帧的物理禁用标记。普通 DX9 与原生 DX12 验证真实 PMM 的模式 1 和 2、同一骨骼多个刚体、暂存与提交读回、重开后旧帧存续及跨代拒绝。定向测试核对冻结禁用标记与原生登记键。[SDK 契约](../../sdk/mms/physics-simulation.md#13-读取刚体驱动的骨骼矩阵) · [运行验收](../../build/physics-bone-seeds-20261121/verification.json)

1.4 通过 `evaluatePoseFrame` 将同源工程域的动态读回插入 `BoneSceneSource::EvaluateAt` 的两段求值之间。`BonePhysicsReadbackPrivate` 使用与本体相同的局部重组，网格来源继续走冻结 CPU 蒙皮。免清单测试 DLL 经 DX9 与原生 DX12 普通启动打开双模型 PMM，对照模式 1 原始矩阵、模式 2 枢轴和旋转、物理后子骨骼的变换及绑定顶点。验证有符号时间、暂存与提交一致、预算拒绝、丢弃、释放来源及重开后的帧存续。旧版对照拒绝 1.4，旧 1.3 DLL 用相同二进制继续运行。[SDK 契约](../../sdk/mms/physics-simulation.md#14-求值物理后的骨架和蒙皮网格) · [运行验收](../../build/physics-pose-frame-20261122/verification.json)

1.5 的 `readBakedBoneKey` 从骨架或网格结果读取动态刚体的本地关键帧通道和冻结尺度。`EvaluationStore` 校验帧的归属和精确整数时刻，再返回可提交给既有骨骼登记事务的原生键。免清单插件预滚 9 帧后计算三个整数帧，将两条轨共六个键一次登记。普通撤销恢复原登记摘要，重做与普通保存重开逐键比对，重新求值后的两条驱动骨骼及子骨骼与采样姿态吻合。原 1.4 DLL 无需重编译。[SDK 契约](../../sdk/mms/physics-simulation.md#15-读取可登记的刚体烘焙骨骼键) · [运行验收](../../build/physics-bake-keys-20261122/verification.json)

跨模型烘焙键通过场景求值 1.33 或 1.34 一次登记，启用 `mms.edit` 的宿主也可暂存。双模型 PMM 验证跨零、纯负和正负区间分列，覆盖负帧播放头、零帧插值、原生物理标志、陈旧来源与坏键整批拒绝、撤销重做及保存重开。重新求值与两条驱动骨骼的独立物理结果对照。独立软体和复杂约束继续跟踪。[写入契约](../../sdk/mms/evaluation.md#134-跨模型有符号骨骼区间登记) · [非负回归](../../build/multi-model-bake-20261122/verification.json) · [有符号回归](../../build/signed-multi-model-bake-20261122/verification.json)

1.6 的 `Store::SubmitBake` 复制独立域状态并保留同源骨骼场景，由宿主工作线程跑固定子步，通过 `readBakeTracks` 和 `readBakeKeys` 返回可登记的骨骼键。普通 DX9 和原生 DX12 分别验证已提交与暂存状态起步、60 Hz 子步、跨零四帧、双模型八键与同步结果逐字节一致。运行中取消无可读结果，正常退出在插件停止前回收作业。产出按既有 1.34 事务写入，撤销、重做及 PMM 重开通过。[SDK 契约](../../sdk/mms/physics-simulation.md#16-宿主后台刚体烘焙) · [运行与二进制回归](../../build/physics-bake-jobs-20261122/verification.json)

### 关键帧烧录中的骨骼 FBX 导出

编辑模型时，「烘焙 → 关键帧烧录」提供「导出 FBX（保留原曲线）」和「导出 FBX（逐帧烘焙）」。两种模式均包含所选骨骼及其祖先，导出起始帧对应文件第 0 帧。原曲线模式按轴保留关键帧时间、阶梯、线性和加权贝塞尔插值，原生 VMD 的合法交叉或相接时间手柄也直接转换。截取曲线中段时，导出器按 de Casteljau 在边界拆分曲线。文件内的切线权重精度为万分之一。

多轴四元数插值、外亲、IK、派生祖先或父级非均匀缩放造成的剪切可能需要按帧求值；不可编码的垂直切线和中点退化的非线性时间控制也逐帧回退。完成窗口显示使用逐帧烘焙的通道数。IK 后变化的父骨与普通旁支通过求值世界矩阵恢复局部变换，整模型外亲只按导出范围内生效的状态判断。FBX 骨骼导出使用宿主的动画场景求值器；要包含动态物理模拟的结果，可以先将模拟烘焙为关键帧。[源曲线转换](../../src/animation/bake_fbx_source.cpp) · [FBX 读回测试](../../tests/model_motion_fbx_curve_checks.inc) · [取消与文件替换回归](../../tests/model_motion_fbx_publication_checks.inc) · [验收记录](../../build/fbx-source-curves-20261130/verification.json)

### 冻结模型网格的 ABC 导出

`mms.mesh.export` 1.0 通过 `EvaluationStore::ExportAlembic` 消费同一冻结网格来源的场景帧，逐样本写入 Ogawa。调用方可以让宿主采样，也可提供独立刚体域求值产生的帧。发布前支持取消和目的文件校验。DX9 与原生 DX12 普通启动的免清单插件验证单模型及双模型、跨零 60 fps 七个样本，重新读取 ABC 对照顶点、法线、UV、三角拓扑、材质面集、身份与物理位移。菜单原生导出、工程网格缓存及 PMM 重开也通过回归。[SDK 契约](../../sdk/mms/mesh-export.md) · [运行证据](../../build/mesh-export-abi-20261122/verification.json)

1.1 通过 `EvaluationStore::SubmitMeshJob` 保留冻结来源和目的文件状态，由宿主线程直接求值并写入 ABC。DX9 和原生 DX12 普通启动重读两个模型的七个样本，并验证运行中取消后保留原文件。两个免清单插件先后提交，在第二项排队期间创建或改写目标，第二项在采样前返回冲突，保留外部文件。停止回调前回收正在运行的作业，1.0 插件二进制继续完成原同步导出。定向夹具覆盖排队取消、插件归属、发布边界和句柄回收。[SDK 契约](../../sdk/mms/mesh-export.md#11-宿主网格导出作业) · [运行与夹具证据](../../build/mesh-export-jobs-20261122/verification.json)

1.2 的 `submitPhysicsAlembic` 让网格队列复制工程仿真域的起始状态，在同源冻结网格上预滚并输出独立物理后的每个样本。DX9 和原生 DX12 分别从已提交及暂存状态起步，以 120 Hz 子步导出跨零的 60 fps ABC。插件释放原域和来源后，重读两个模型的七个样本，对照同步求解的顶点、法线、主 UV、拓扑与可见性。预滚取消保留原文件，关闭时回收活跃作业。[SDK 契约](../../sdk/mms/mesh-export.md#12-宿主后台仿真网格导出) · [运行与 ABI 回归](../../build/physics-mesh-export-20261122/verification.json)

1.3 的 `submitProjectCache` 通过同一后台队列生成原生网格源层或独立刚体仿真后的顶点缓存候选。`publishProjectCache` 校验场景和缓存版本，`CacheHistory` 一次发布全部模型并持有撤销前后的归档。普通启动重读两种 PMM 旁文件，核对双模型源顶点映射、五个 60 fps 样本、物理位移、同一历史记录恢复整个旧缓存、重做及 PMM 重开。[SDK 契约](../../sdk/mms/mesh-export.md#13-工程网格缓存候选与发布) · [运行与 ABI 回归](../../build/project-mesh-cache-20261122/verification.json)

原生 DX12 按源顶点号回放带区间的模型缓存。视口和有序导出共用网格输入。普通启动的免清单插件回读两个模型的 GPU 顶点，对照 Alembic 位置与法线，验证区间前后与实时网格一致，且 60 fps 透明 MOV 的两个采样使用同一份当前帧几何。定向测试覆盖重开、重定时与完整网格替换的 DX9 路径。附件、软体、渲染效果输出层的缓存生成来源继续跟踪。[DX12 回放验收](../../build/dx12-project-cache-20261122/verification.json)

原生 DX12 视口和有序导出也回放导入的 Alembic、实时 FBX 及原生附件烘焙旁文件。导入几何跟随附件的局部变换及外亲。工程世界空间缓存按其原始坐标回放，离开区间后恢复原附件网格。通过免清单插件回读 GPU 位置、UV、索引和材质段，验证多材质、变化拓扑、导入撤销重做、PMM 重开和透明 MOV 双采样。发布的网格导出 1.3 仍提供模型缓存候选。[附件回放验收](../../build/dx12-accessory-cache-20261122/verification.json)

附件缓存生成复用 `mms.scene.evaluate` 1.35 冻结的源顶点、索引、材质段及外亲放置。DX9 和原生 DX12 的免清单插件验证后台采样、局部与世界缓存坐标、拓扑切换、跨工程拒绝及源句柄存续。[SDK 契约](../../sdk/mms/evaluation.md#135-冻结附件网格帧) · [运行与布局验收](../../build/accessory-mesh-abi-20261122/verification.json)

`mms.mesh.export` 1.4 通过同一队列从冻结附件网格生成局部区间缓存。两种渲染器的普通启动验证了取消、候选过期、批量发布、一次撤销重做和 PMM 重开。原生 DX12 以 120 fps 导出并回读 GPU 几何，验证了缓存内的采样保持、区间外实时 FBX、Alembic 拓扑切换及同一输出帧的两次采样。[SDK 契约](../../sdk/mms/mesh-export.md#14-工程附件网格缓存候选) · [运行与布局验收](../../build/accessory-cache-authoring-20261122/verification.json)

`mms.mesh.export` 1.5 的 `preparePlaybackProjectCache` 复用私有播放世界和 CPU 蒙皮，按工程子步从零帧推进刚体、骨骼与 PMX 软体。候选使用源顶点索引，经 1.3 的共同历史发布并保存 PMM。免清单 DLL 在 DX9 和原生 DX12 普通启动验证了 49 个 60 fps 样本、固定点和自由顶点、丢弃候选、过期拒绝、撤销重做和保存重开。导出回归还覆盖了原生范围缓存因 ABC 时间舍入而晚取一个样本的问题。独立域的外部软体步进及渲染效果输出层缓存仍分别跟踪。[SDK 契约](../../sdk/mms/mesh-export.md#15-工程播放物理网格缓存候选) · [运行与布局验收](../../build/playback-mesh-cache-20261122/verification.json)

四项定向 CTest 通过。全量 `plugin_abi_contract` 两次运行均在溢出菜单关闭检查超时，完整契约回归仍待验证。[定向 CTest](../../build/mesh-export-jobs-20261122/ctest.log) · [全量复测日志](../../build/mesh-export-jobs-20261122/ctest-contract-repeat-detail.log)

布料 GPU 回退夹具改为使用实际未枚举的 LUID。旧夹具传入的 `UINT64_MAX` 是 WARP 选择标记，软件设备可用时仍会执行求解。新夹具独立检查 `Unavailable`、回退前顶点未修改，以及随后使用有效 GPU 恢复求解。[原失败](../../build/playback-mesh-cache-20261122/ctest-extended.log) · [定向复测](../../build/regression-gates-20261122/ctest-verified.log)

## 当前推进范围

### 外部物理后端的结果写回

外部求解器返回位姿时，静态和运动学刚体继续使用宿主输入。若求解器移动这些刚体，宿主拒绝整批外部结果，退休该世界，并由内置求解器完成当前子步。专项验证包含真实 Bullet 2.75 回退，以及免清单物理插件的查询、步进和卸载。[物理后端 SDK](../../sdk/mms/physics-backend.md) · [专项记录](../../build/physics-solver-host-pose-20261119/test-green.log)

免清单外部求解器在普通 DX9 和默认原生 DX12 启动下通过 PMM 播放验收。动态球的位姿和速度由插件写回，后续子步读回这些结果。文件菜单重开同一 PMM 后退休旧世界并创建新世界，物理设置切回 Bullet 3 后外部步进停止。使用自由落体和静态地面验证，碰撞、关节、软体和异常退出继续验收。[普通启动验收](../../build/physics-solver-playback-20261119/verification.json)

1.3 起外部求解器可以声明 `MMS_PHYSICS_CAP_STEP_TIMING`，在每次子步收到时间轴速度、每播放秒步率与参数参考率。宿主和原生 Bullet 路径共用同一换算，求解器可按参考率归一化速率相关参数，使更改播放帧率时的行为一致；未声明的求解器继续收到 1.0 记录。[SDK 契约](../../sdk/mms/physics-backend.md#13-可选的步进时序属性)

1.4 起求解器可以声明 `MMS_PHYSICS_CAP_ENGINE_SETTINGS` 并提供 `MmsPhysicsSolverWithSettingsV1`：宿主在物理运算设置对话框的帧率行下方渲染引擎自己的 enum/int/float/bool 控件（三语标签、不可用选项灰显），确认时先调用 `applySettings` 再成功才写文件；每个引擎的值按显示名称保存在 `data/settings.json` 的 `physicsEngineSettings` 节，并在该求解器第一次创建世界之前下发，因此上一会话选过的引擎无需打开对话框。schema 非法时不显示控件、按默认设置继续；未声明能力的求解器行为不变。[SDK 契约](../../sdk/mms/physics-backend.md#14-引擎专属物理设置)

1.5 起求解器可以声明 `MMS_PHYSICS_CAP_MESH_HULLS`，`create` 收到 `MmsPhysicsSceneV1_1`：每个绑定刚体的身体附带由模型静止网格按主导骨骼权重归集的体坐标凸包点云，平面刚体与退化点云保持解析形状。宿主按 2048 点/身体、262144 点/整体确定性采样，凸包只在宿主帧内创建世界时附带；未声明能力的求解器、离线独立世界和帧外重建仍收到 1.0 场景或 `hullCount = 0` 的扩展场景。[SDK 契约](../../sdk/mms/physics-backend.md#15-可选的网格派生凸包)

### 软体求解器世界生命周期

`mms.physics.backend` 1.2 提供 `stepSoftWorld`，在相同的不透明句柄下派发混合场景的刚体和软体子步。仅有软体时可创建零刚体的世界。无效软体输出整批回退，失败的世界销毁并在下一子步按需重建。旧版 1.0 刚体与 1.1 无句柄软体回调已回归。[SDK 契约](../../sdk/mms/physics-backend.md#12-按世界隔离的软体步进)

独立编译的免清单 DLL 在普通 DX9 和原生 DX12 播放 PMX 布料，验证固定点、三条连接和一个面，且下一子步读回前一步的位置。原先重开同一 PMM 时，宿主重用地面与世界，未触发按刚体变化的退休逻辑。现在 PMM 1／2 共用的替换入口与新建场景入口均退休旧会话。两种渲染配置分别完成两次加载、切回 Bullet 3 及正常退出。专项覆盖混合世界与仅软体世界交错、整批拒绝和世界重建。独立域的软体步进、实际工程离线烘焙与复杂接触继续验收。[验证记录](../../build/physics-soft-world-20261121/verification.json)

`pmx21_tests` 的重力与离线采样夹具将球形刚体放在布料顶点处，碰撞把顶点从 Y=5 推高到 5.11679。只在重力夹具排除这组刚体接触后，顶点降到 4.97152，离线采样亦随时间下降。正式夹具已保留该碰撞组设置，原有锚点与碰撞用例使用原设置。[位置与接触对照](../../build/pmx21-gravity-20261121/baseline.log) · [隔离重力](../../build/pmx21-gravity-20261121/mask.log) · [专项回归](../../build/pmx21-gravity-20261121/final-ctest.log)

### 计算、绑定、烘焙与MMV等价服务

正式SDK搜索未见compute/binding/bake/animation领域完整头；先对照内部能力，不能只补空函数表。

验收要求：先形成版本/依赖设计；CPU变形器、骨骼绑定写回、刚体关节、跨对象域、参数轨道、层缓存、取消烘焙、几何导出逐项有真实示例与拒绝原子性。

依赖：ABI-03、ABI-06。任务标识：ABI-07。

#### 减负与零搬运 ABI 完善方案（对照旧 `MMV4MMS` 卡顿瓶颈）

**问题根因（旧 `MMV4MMS` 桥接与当前 ABI 缺口）**：

1. **每帧 GPU → CPU → CPU → GPU 全链路搬运**：旧桥在 [renderer.inl](../../src/mmv4mms/renderer.inl) 每帧执行两次全量快照（`queryInputDemand` 与正式帧各扫一遍），在 [host.cpp](../../src/mmv4mms/host.cpp) 锁宿主 DX9 `vertexBuffer` 拷回 CPU 并重建索引，同时每材质 `LockRect` 读回共享 Toon 转成浮点数组；插件侧因缺少细粒度版本号每帧执行两次全量 `memcmp` 与深拷贝，再打包上传回插件自建 DX9 缓冲；启用 DX12 Compute 形变时还需在独立 `ID3D12Device` 上 `UploadScene`/`UploadMesh` 后同步 `ReadMesh` 回读 CPU。
2. **DX12 同设备变形只能只读、不能回喂**：[d3d12_native.cpp](../../src/render/d3d12_native.cpp) 已在 `skin.Submit` 产出 GPU 蒙皮缓冲，但 `framePrepare` 未传递几何与命令列表，`preprocess` 位于 `SortTransparent` 与 `PrepareShadow` 之后；[dx12_viewport.h](../../sdk/mms/include/mms/dx12_viewport.h) 只给扁平拼接后的全局 `vertices`/`indices`，无逐对象切片、无蒙皮前 Bind Pose/权重/骨骼矩阵 GPU 缓冲、无 GPU 输出覆盖口，且视口录制者单插槽独占，形变器无法与 MME-DX12 或路径追踪零拷共存。
3. **`mms.scene` 修订号未真正分对象/分通道**：[scene_host.cpp](../../src/plugins/scene_host.cpp) 当前仅支持 `MMS_STAGE_BIND`，且每次 `acquire()` 均全量遍历转码并重算 fingerprint/digest，最后把所有对象的 `structureRevision`/`meshRevision`/`materialRevision` 统一赋为同一全局 `revision`、`poseRevision` 写死为 `1`，插件无法 O(1) 判定脏数据。
4. **纹理与 DX9 原生缓冲缺少句柄直供**：[render_image.h](../../sdk/mms/include/mms/render_image.h) 仅支持 CPU 拷贝；[dx9_material.h](../../sdk/mms/include/mms/dx9_material.h) 仅给 stage 槽位未直接借出 `IDirect3DTexture9*`（含共享 Toon）与缓存 `revision`，也未向自定义多层渲染暴露宿主原生 VB/IB 借用及免二次拷贝几何注入。
5. **外部形变器与工程网格缓存未闭环**：[mesh_export.h](../../sdk/mms/include/mms/mesh_export.h) 尚不能接收外部形变器帧源，插件也无法查询对象在当前帧是否被工程缓存覆盖以跳过实时计算。

**按收益排序的 ABI 完善清单（全部按仓库规范直接拍扁合入当前 `1.0` 服务表与结构体，不叠加 `V1_1`/`V1_2`，同步更新 `static_assert` 与全工作区插件，并保留 Win7/CPU 兼容边界）**：

| 优先级 | 完善项 | 目标服务（1.0 拍扁） | 关键接口与行为要求 | 消除的搬运开销 | 关联需求 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **P0** | **DX12 同设备有序 GPU 变形与输出覆盖** | 新增 `mms.render.dx12.deform` 1.0（或拍扁入 `mms.render.dx12.viewport` 1.0） | 1. 在 `skin.Submit` 之后、`SortTransparent` 与 `PrepareShadow` 之前插入**多插件有序链式** Compute 阶段，共享宿主 `ID3D12Device` 与命令队列；<br>2. 下发逐对象 `MmsObjectRef` 切片（`vertexOffset/Count`、`indexOffset/Count`、`firstMaterial/materialCount`）以及只读 GPU 蒙皮前缓冲（Bind Pose、权重、本帧骨骼矩阵）与当前帧 `skin.OutputResource`；<br>3. 支持同拓扑 GPU 顶点覆盖（直接写 UAV 或提交 `ID3D12Resource*`）及可选变拓扑顶点/索引/材质段覆盖，走 `retain()` 生命周期保活，直接喂回阴影、透明排序、主渲染与路径追踪。 | 彻底消灭“宿主 DX12 → CPU → 插件独立 DX12 → `ReadMesh` 回读 → 重传”的跨设备往返，并解除与 MME-DX12/路径追踪互斥。 | CMP-01、REN-01、REN-02 |
| **P0** | **`mms.scene` 真分对象脏版本与 O(1) 探测** | `mms.scene` 1.0 | 1. 宿主在真实修改点按对象独立递增 `structureRevision`、`topologyRevision`、`vertexRevision`、`materialRevision`、`textureRevision`、`poseRevision`；<br>2. 新增无分配、无转码的 `queryRevisions` 轻量探测，未变更对象直接跳过 `acquire()`；<br>3. 逐步开放 `MMS_STAGE_ANIMATED` / `MMS_STAGE_PHYSICS` 按通道只读视图，只拷贝请求且版本号变化的通道。 | 消灭每帧全场景扫描、UTF-8 重复转码、全量 fingerprint 计算及插件侧双重 `memcmp`。 | CMP-01、EVAL-02 |
| **P1** | **GPU 纹理句柄与缓存修订号直供** | `mms.render.dx9.material` / `mms.render.dx9.scene` / `mms.render.dx12.viewport` / `mms.render.image` 1.0 | 1. DX9 材质/场景回调直接借出 `IDirect3DTexture9*`（diffuse/sphere/共享 Toon）及稳定 `textureId + revision`；<br>2. DX12 视口材质贴图补充 `revision` / 资源代次 ID，避免每帧重建 SRV 或比对内容；<br>3. 为跨插件离屏/计算贴图预留同设备 GPU 纹理借用句柄（保留现有 CPU 图像租约供 Win7/CPU 路径）。 | 消灭每帧共享 Toon `LockRect` 读回、CPU mipmap 生成与重建上传，以及跨插件传图回落 CPU。 | REN-01、DATA-02 |
| **P1** | **DX9 原生几何借用与免二次拷贝注入** | `mms.render.dx9.scene` 1.0 / 新增 `mms.mesh.override` 1.0 | 1. `dx9.scene` 暴露未变形对象的宿主 `IDirect3DVertexBuffer9*` / `IDirect3DIndexBuffer9*`、stride、材质段及 `vertexRevision` 只读借用；<br>2. 将内部 `native_mesh` 代理替换能力 ABI 化，允许 CPU/DX9 形变器直接写入宿主动态缓冲映射指针或提交自持 DX9 VB/IB。 | 消灭 DX9/D3D9On12 传统 FX 路径下的 `vb->Lock` 读回与二次 VB 上传；CPU 形变路径缩减为单次写入。 | CMP-01、CMP-02、REN-01 |
| **P2** | **外部形变器接入烘焙与缓存区间抑制** | `mms.mesh.export` 1.0 / `mms.scene` 1.0 | 1. 对象状态暴露当前帧是否命中工程网格缓存（及覆盖区间），形变插件在已烘焙区间自动跳过实时计算与显存读写；<br>2. 允许外部形变器作为自定义帧源接入 `submitProjectCache` / `writeAlembic`，替代旧 `mmv_layer_bake.h` 私有采样桥。 | 已烘焙区间零实时计算与零额外读写，统一回放宿主原生 DX12/DX9 工程缓存。 | BAKE-01、CFG-01 |

**实施验收门槛**：
- 任意新增或改造项须以真实多模型动画 PMM 做前后帧耗与拷贝次数对照（统计 `Lock`/`LockRect`/GPU 回读/上传字节数与帧时间），并验证设备丢失退休、拒绝非法输入原子性及未启用 DX12 时的 Win7/CPU 降级路径。

## 相关专题

- [已保留物理对象的混合成员交换](../records/abi-physics-exchange-2026-10-21.md)
- [模型物理资源与菜单 262 共同历史](../records/abi-model-physics-history-2026-10-21.md)
- [物理回放准备不再修改当前数组](../records/abi-physics-transition-storage-2026-10-21.md)
- [物理模型编辑的事务迁移](../records/abi-physics-editor-plan-2026-10-20.md)
- [物理骨骼的显式重置接管](../records/abi-physics-takeover-2026-10-23.md)
- [物理骨骼编辑读数同步](../records/abi-pose-physics-readout-2026-10-23.md)
- [独立骨骼局部姿态输入](../records/abi-bone-kinematic-input-2026-10-27.md)
- [私有物理资源的首次替换](../records/abi-physics-first-replacement-2026-10-21.md)

## 实现与验收依据

以下保留原总览中的实现、失败和限制记录；其中日期、版本和“当前”均属于原记录上下文，不能替代上方的当前推进范围。旧执行方式与任务指令不适用于本轮工作。

[2026-10-27 独立骨骼局部姿态输入](../records/abi-bone-kinematic-input-2026-10-27.md)：内部 `PrepareKinematicChannels` 处理 selector 窗口、类型 7／9 的新工作区默认姿态、完整尺度及自由曲线覆盖，旧公开采样限制不变。专项 10,204 项、既有三组回归及真实 PMX/PMD 到 PMM 生命周期通过，两产品构建通过。尚未装配完整姿态或新增公共 ABI；main 阴影继续暂缓，正式 release 未覆盖。

[物理骨骼显式重置接管](../records/abi-physics-takeover-2026-10-23.md)已将零作者值下的 dirty-only 变化纳入绑定轴、302 和两类 495 原有历史。轴 8,200 项、绑定命令 7,741 项、普通入口 6,231 项及相邻数值 310 项通过，三次旧实现反例及恢复复验完成；两产品构建和导入表核对通过。普通未绑定旋转草稿已由上述后续批次完成；其余 ABI 缺项继续待实施，真实物理、Win7 和 AMD 未计为通过。

[模型物理资源及菜单 262](../records/abi-model-physics-history-2026-10-21.md)已在完整配置接入借用后发布接管的资源版本、私有窗口及骨骼预览。两种历史模式一次确定形成一次显式提交，无变化保留 redo，删除恢复使用动态当前资源。准备专项 7,481 项，实际窗口在原 4,534 项基础上增加 PreviewRequests，最新通过 6,404 项；追加资源历史 864 项、名称 9,556 项、Toon 11,104 项通过。打开、已接受编辑、选择、实际轴变化及关闭只提交绘制请求，不从被动消息或 IME 组合反复排队，不写历史、跳帧或求值正式场景。请求转发到实际更新队列的检查不证明 GPU 或 SafePoint 呈现。

[物理骨骼编辑读数](../records/abi-pose-physics-readout-2026-10-23.md)已同步 main 并修正 ABI 轴重置文本回填。随后完成[绑定旋转草稿与派生角同步](../records/abi-rotation-drafts-2026-10-23.md)：两配置产品构建通过，完整配置轴、菜单重置及数值专项分别通过 4,185、826、310 项，旧轴及菜单实现均有实际失败反例。[绑定整体重置 495](../records/abi-pose-reset-2026-10-23.md)随后完成局部零位、九框草稿和局部发布，整体命令专项 6,235 项及相邻回归通过，保留旧目标和旧草稿两个失败反例。[普通未绑定 495](../records/abi-legacy-pose-reset-2026-10-23.md)现已使用原撤销环完成相同目标及草稿行为，专项 5,197 项通过，含实际普通初始化、真实失焦、旧双缓冲释放、首次状态创建和准备失败保持。[普通旋转重置草稿](../records/abi-unbound-rotation-2026-10-23.md)及[物理骨骼接管](../records/abi-physics-takeover-2026-10-23.md)也已在后续批次实现并完成本机专项。普通原撤销环不等于共同历史全面迁移，公共编辑服务继续关闭。
