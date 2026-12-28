# MMS 管线审查与分平台构建设计

[架构与需求查询](../SKILL.md) · [ABI 功能与进度](../abi/README.md) · [物理执行顺序](physics-execution.md) · [视口与渲染器](../PLUGIN_VIEWPORT_RENDERING.md) · [验收方法](testing.md)

**Windows 保留 Win32 界面、DirectX 和原版 MMD 插件生态。跨平台代码只有在 Windows 性能与体积均不退化时才可进入现有版本。** Linux、macOS、iOS 和 Android 独立编译、测试和发布。所有平台共用工程语义和计算规则，按目标选择界面、渲染器和插件二进制。

本文只维护当前结论、缺陷状态和验收条件。**已实现**指存在代码路径，**已复现**指最小用例观察到问题，**待验证**指尚缺相应运行证据，**设计中**指尚未交付。修复通过定向回归后更新原条目，不追加日期、提交流水或会话记录。

## 一、优先修复的问题

### P1　动画与物理结果

| 状态 | 场景与结果 | 修复与通过条件 |
| --- | --- | --- |
| 已修复，定向通过 | **按模型分配软体。** [混合世界](../../src/physics/physics_backend.cpp)把每批布料交给本步实际执行刚体求解的会话。布料成员变化时重建对应世界，稳定步复用。 | [混合后端测试](../../tests/hybrid_physics_backend_tests.cpp)核对跟随全局、显式同引擎、不同引擎、纯布料、模型归属切换及合批，检查回调、节点、锚点反作用力和销毁次数。[真实 DLL 联测](physics-execution.md#外部求解器联测)已覆盖 Bullet3、PPF 和 NeDO 小型布料，PMX 2.1 球体与布片在 Y=±5 处的位移和反冲一致，屏蔽后均为零。跨域接触通过注入检查内置接管。完整工程耦合仍待验收。 |
| 已修复，定向通过 | **无关关节不再改变其他模型的求解器。** [关节检查](../../src/physics/physics_backend.cpp)先筛选可写端点，再检查约束类型。 | 给内置模型添加点关节或固定端关节，其他外部世界继续步进。跨引擎动态关节的相关模型由 Bullet 一起求解，第三个模型不受影响。双运动学端点在全局和混合路径下结果一致，独立快照仍检查完整关节。 |
| 已修复，定向通过 | **离线半帧。** [采样器](../../src/physics/physics_bake.cpp)用[整数刻度](../../include/mikumikustudio/output_time.hpp)选取固定步，在输出时刻补求普通动画和 Morph，合成物理显示姿态并采样全局轨道。 | [ABC 读回](../../tests/alembic_export_tests.cpp)覆盖 30、60 Hz 物理与 24、60、120 FPS 输出。骨骼、蒙皮矩阵、表情、相机和文件顶点与预期一致。30 Hz 物理按 60 FPS 输出的 X 为 `0, 0.5, 1, 1.5, 2`。另测非零起点和变速预滚。 |
| 已修复，定向通过 | **离线预算。** [私有世界](../../src/physics/physics_bake.cpp)显式标记离线，[物理帧](../../src/physics/physics_frame.cpp)每步传 0，保留实时预览的限时策略。 | 非定帧状态进入采样，每步检查预算。测试求解器每步增加 10 毫秒延迟后，步数与无延迟时相同，导出顶点符合预期。 |
| 已修复，定向通过 | **PMX 2.1 离线关节。** [世界副本](../../src/physics/physics_bake.cpp)从原约束取得两端的局部锚点和坐标系，交给[关节构造函数](../../src/physics/pmx21.cpp)。 | [离线关节测试](../../tests/offline_pmx_joint_checks.inc)改变 B 的位置与旋转，核对点对点、六自由度、锥扭、滑块和铰链的初态及首步。 |

### P1　渲染提交

| 状态 | 场景与结果 | 修复与通过条件 |
| --- | --- | --- |
| 已修复，定向通过 | **失败图层回滚。** [生产者调度](../../src/plugins/manager.cpp)与[原生渲染](../../src/render/d3d12_native.cpp)为每个生产者隔离命令列表、发布记录、资源引用和续采请求。 | [管理器回归](../../tests/plugins/format_compute_tests.cpp)检查 A 失败后只保留 B、同名覆盖撤销、导出中止。[显卡读回](../../tests/d3d12_layer_checks.inc)确认被拒绝列表没有覆盖已接受的标记。先占 1 个副视图名额，再放弃录有 15 个视图的图层，后续生产者仍能使用剩余 15 个名额。 |
| 已修复，定向通过 | **GPU 变形失败。** [调度](../../src/plugins/manager.cpp)遇错停止，[渲染端](../../src/render/d3d12_native.cpp)放弃未完成的命令和相关历史。预览记录错误并交还整帧回退路径，导出返回失败。 | `dx12_deformer_chain` 用真实命令列表验证第二个回调失败后第三个不运行。`dx12_layer_submission` 在写入顶点后注入失败，核实图层、后处理和输出均未接收半成品，后续预览可恢复。 |
| 已修复，定向通过 | **变形后阴影范围。** 有 GPU 变形的模型在 `POST_SKIN` 完成后计算当前几何边界，主视口与额外相机共享结果。 | [显卡测试](../../tests/d3d12_view_shadow_checks.inc)保持骨骼不动，让 GPU 将接收面和投射物平移到原包围盒之外。关闭及开启透明排序时，两台额外相机均保留阴影。当前帧的精确边界需要同步读回，存在跨材质排序时两者共用一次等待。 |
| 已修复，定向通过 | **自阴影贴图的发布时机。** 帧准备可读拟合矩阵，绘制后才可借用当前帧实际比较的纹理。 | [九帧切换测试](../../tests/d3d12_view_shadow_checks.inc)核对 ZPlot 红色通道、关闭时空结果、原生深度三种状态。尝试移动 CPU 准备工作后没有测得稳定的整帧收益，已撤回该试验，见[对照](../abi/dx12-accessory-prefix.md#尝试把-cpu-准备移入读回等待)。 |
| 已修复，定向通过 | **变形时钟按实际提交推进。** 导出帧准备失败后，已执行的变形仍计入求解时钟，放弃的列表不计入。 | [同代导出重试](../../tests/d3d12_layer_checks.inc)核对首次变形、下一帧丢弃、同戳提交和再次重试，时间增量依次为 0、1/30、1/30 和 0 秒。 |
| 已修复，定向通过 | **转动相机时的场景光。** [视口帧](../../sdk/mms/dx12-viewport.md#同帧副相机)提供世界光向量，MME 捕获保留设备光。DXFX12 遇到设备光平行 Z 轴时改用 Y 轴构造可逆的光源视图。 | 同一宿主、工程与诊断 FX，偏航 0°、60°、0°。修复前匹配光源矩阵的像素为 0、85,917、0，修复后为 89,522、85,917、89,522。斜向光、轴向光和场景光三组翻译与原生 HLSL 共 45 对画面逐字节一致。外部 FX 自定义光照需分别验收。 |
| 已修复，定向通过 | **DXFX 重渲染物理滞后、并行物理求解与渲染提交双线程化。** GPU Fence 忙推迟提交不再阻断固定步物理推进；分离渲染卡顿与物理 `budgetDebtSeconds` 丢步记账；挂起样本不阻塞待处理的 `PhysicsResetPending`；`PhysicsSamples` 按 `dynamicBoneIndices` 仅插值动态骨骼；Bullet 2.75 完全无共享刚体（含动态/运动学/静态）的独立物理岛与无软体多模型 `ModelKinematicSyncImpl` 已支持安全并行（`ModelPhysicsReadback` 因全局 `bone_scale::states` 保持串行；`MMS_PARALLEL_PHYSICS_ISLANDS=0`、`MMS_PARALLEL_MODEL_PHYSICS=0` 可切回串行）；DX12 `ExecuteCommandLists`/`Signal`/`Present` 拆至专用提交工作线程（`MMS_ASYNC_RENDER_SUBMIT=0` 可切回同步）。 | 定向验证 `output_time`、`hybrid_physics_backend`、`playback_timing_tests`、`dx12_four_view_step`（最新 `LastTest.log` 记录见下）、`physics_pose_tests`（`failures=0`）与 `physics_bake_tests --scene-physics`（`models=2 steps=10 error=0 failures=0`）。 |

### P2　插件、设备与文档

| 状态 | 当前问题 | 验收条件 |
| --- | --- | --- |
| 已修复，定向通过 | [设备事件分发](../../src/plugins/manager.cpp)按主回调和已接受的订阅逐一派发，记录中断处。 | `events_tasks_service` 和 `plugin_abi_device_events` 覆盖丢失、恢复、重入和重试，检查每个接收方只收到一次。 |
| 已验证故障注入 | [D3D9 恢复](../../tests/device_lost_wait_tests.cpp)覆盖设备与窗口交换链呈现，真实截图写盘之后才在恢复尺寸时注入失败。 | Windows x64 Release 的 108 个 `device_lost_` 用例分两批通过。验证停止渲染、重试、取消录制和恢复后的首帧。使用隐藏窗口与真实窗口化设备，全屏仅执行代码分支。独占模式切换和真实硬件移除仍待实测。 |
| 已修复，定向通过 | [任务重试](../../src/plugins/manager.cpp)检查待执行 UI 任务。 | [嵌套消息循环](../../tests/plugins/events_tasks_service_tests.cpp)消耗唤醒后退出模态回调，执行和取消各完成一次，无需手动排空。 |
| 已修复，定向通过 | [数据块](../../src/plugins/manager.cpp)分别限制有效载荷和封装。按合并后的对象核对 32 MiB 与 4096 块上限，具名插件在各对象间共享 32 MiB 额度。 | [往返测试](../../tests/plugins/topology_schema_tests.cpp)核对满额、多块、未知块、替换、跨插件和跨代次合并。超限时保留原内容与修订。 |
| 已修复，设备移除待实测 | [导出结束](../../src/plugins/manager.cpp)按实际参与者退休图层，预览与导出代次分别保存。仅有图层命令时，关闭插件前也等待 GPU。 | [会话回归](../../tests/plugins/format_compute_tests.cpp)覆盖完成、提前失败、派发前取消、重复结束、重新进入预览。真实设备移除期间的等待和释放顺序待验证。 |
| 已修复，定向通过 | [抗锯齿](../../src/render/d3d12_native_aa.inc)写入候选槽，[呈现成功](../../src/render/d3d12_native.cpp)后才推进历史。早期图层无法读取尚未完成的运动向量。 | [显卡回归](../../tests/d3d12_layer_checks.inc)核对首帧、连续运动、跳帧、缩放和资源可读阶段。中途取消独立导出后，预览仍读取原代次的前一帧矩阵和抖动。[额外相机](../../tests/d3d12_view_present_checks.inc)在真实 GPU 提交后替代两次 `Present` 的返回值，验证忙碌时旧图与历史保留、硬错误后跨设备代次恢复。未强制触发驱动拒绝或硬件移除。 |
| 已实现，部分验收 | [导出选择](../../src/render/d3d12_native.cpp)记录模式、主录制、后处理、图层、蒙皮后 GPU 变形及回退原因。按 [SDK 约定](../../sdk/mms/dx12-viewport.md)，图层或变形器本身不启动原生导出。 | 仅图层与变形器时可查 DX9 回退原因。选中原生导出后，变形失败或图层录制错误阻止当前帧发布。1.0 未提供独立的必需图层或变形器声明，无法在选路前推断这类要求。 |
| 已修复，定向通过 | [变形器能力](../../src/plugins/manager.cpp)按编译配置报告，原生 DX12 自动派发 `POST_SKIN`。实际后端、设备代次及导出参与情况由选路与帧上下文确定。 | `format_compute` 覆盖现代档及关闭 DX12 的 Win7 档。后者不报告 GPU 能力，拒绝纯 GPU 登记和执行，双回调仍可通过 CPU 求值。 |
| 已修订文档 | [DX12 视口文档](../../sdk/mms/dx12-viewport.md)统一按 [1.0 函数表](../../sdk/mms/include/mms/dx12_viewport.h)说明。 | 插件和示例用当前头文件与 `queryService`，不查询历史次版本。 |

**验证范围。** Windows x64 Release 使用宿主管理器、内部测试插件、模拟设备和 RTX 4070 Laptop GPU。ABC 使用合成模型和实际文件读回。`image_sequence_tests --sequence-lifecycle-only` 实测 24、60 FPS 图片序列，解码 62 张，覆盖取消与重试。真实设备移除及 Win7 真机仍待验收。分平台构建证据与 Windows 合入要求见[第三节](#三独立编译与发行矩阵)。

**播放与导出。** [停止播放](../../src/app/playback_state.cpp)和[附件曲线](../../src/app/timeline_advance.cpp)用同一作者帧换算。原先第 123 帧经秒数往返会变成 122.99999999999999，导致停止回退一帧或附件显隐未切换。`alembic_output_sampling`、`alembic_soft_sampling`、`recording-focus` 已核对第 245、123 帧、真实小数帧、附件显隐及编辑姿态恢复。DX9 编译档另通过 `format_compute` 和 `hybrid_physics_backend`。

[成片验证](../../tests/verify_encoded_timeline.py)在 320 × 240 下导出第 15 至 44 帧，DX9 无插件和 DX12 仅登记视频后处理分别输出 24、30、60 FPS 的透明 PNG MOV 和白底 H.264 MP4。12 段视频共解码 456 帧，同一时刻质心最大差 0.331 像素。DX12 共核对 228 个逐帧标记与 6 次退休。场景为合成三角形 PMX 和 VMD，不覆盖音频、第三方特效或多样本编码。另由 `dx12_layer_submission` 验证主录制者在帧准备或预处理失败时丢弃当前帧，明确跳过可选阶段及无主录制者的后处理路径仍可运行。

**性能与体积仍待验收。** [原版相机对照](../abi/facade-original-plugins.md#播放对照与体积)观察到 P95 帧耗时升高，EXE 增加 10,240 字节，Facade 大小不变。构建混有其他源文件变化，不能单独归因。该结果不作为放宽合入要求的依据，需分离变更后复测。

Windows x64 完整发行配置与 R4 逐文件对照。DX9、DX12 共享[两张 SMAA 表](../../src/render/smaa_tables.cpp)，可执行文件内各一份。[预编译效果](../../scripts/gen_resources.py)使用 LZNT1 最大压缩，资源 117、118、120 解压后与编译产物[逐字节相同](../../tests/embedded_effect_bytes.py)。EXE 从 16,259,584 降至 15,958,528 字节，Facade 和 Alembic 内容相同。固定 R4 的文件名、顺序、元数据及 zlib 1.3.2 等级 9，重算清单后，单换宿主三件的 ZIP 估算为 69,292,615 字节。换入配套插件后，展开大小从 98,740,989 降到 98,505,981 字节，ZIP 估算由 69,428,064 降到 69,323,948 字节。16 个 PE 的普通和延迟导入均未变化。尚未生成新发布包，[播放性能与完整回归](../abi/dx12-accessory-prefix.md#同帧副相机接口加入后的对照)仍待验收。

## 二、管线现状与设计

| 模块 | 当前能力 | 设计方向 |
| --- | --- | --- |
| 渲染 | DX12 已有 GPU 蒙皮、蒙皮后变形、透明排序、DXR、抗锯齿、工作线程准备及 Fence 资源保留。[图层调度](../../src/plugins/manager.cpp)和边缘策略按清单声明选择。DX9 保持 MMD 与 MME 行为。 | 将按资源依赖的图层计划扩展到主渲染、材质、后处理和导出。保留原生实现。 |
| 物理 | 内置 Bullet 2.75、外部求解器、按模型分配、增量同步、软体步进和独立仿真候选已存在。 | 分开处理刚体、骨骼链、布料、体积软体和毛发的求解归属。保留各自选择插件的能力。 |
| 时间 | [主帧循环](../../src/app/frame_driver.cpp)驱动实时追赶，逐帧录制和几何导出共用[固定步采样](../../src/app/fixed_output_sample.hpp)。DX12 在进入回调前固定播放或输出时刻。 | 让同一时刻的多个视口、续采与离线任务复用只读场景帧，按视口维护排序和历史。 |
| 界面与插件 | 已有命令、属性、布局、面板、绘制与事务接口。Windows 插件依赖原生窗口及部分 DirectX 类型。 | 共享命令语义和数据模型。各平台独立实现窗口、输入和图形资源。普通控件更新不得额外执行一帧 MME 或物理。 |

### 一帧的求值和提交

**独立预览。** [批量姿态求值](../PLUGIN_VIEWPORT_RENDERING.md#时间与请求结构)在主线程冻结一次已提交工程，后台按显式有理时间列表求值。它没有写回播放头的路径。等价时间共享同一份完整姿态，每次读取取得独立租约。插件用捕获身份、修订和请求代次淘汰晚到结果。当前只支持无物理的动画骨架。历史物理、辅助层合成和多时间图像仍须分别验收。

1. MMD 时间轴保持每秒 30 个作者帧。[输出时钟](../../include/mikumikustudio/output_time.hpp)让几何导出和逐帧录制共用有理数物理步位置。几何导出每秒有 `30 × 输出 FPS` 个刻度，从零预滚，输出从指定帧重新对齐。录制按配置的浮点帧率取精确分数，先算预滚帧差，再加输出序号对应的时间。显示取上端点，CPU 模型访问器取最近步。
2. 每个固定物理步先求值运动学输入，完成求解再保存状态。[几何导出与逐帧录制](../../src/app/fixed_output_sample.hpp)只缓存目标两端，计算全部中间步，重复输出不多算物理。录制预滚仍只推进完整步，到首张输出才补上端点，保留原版 AVI 零帧的 60 Hz 稳定步。`playback_timing_tests` 验证每步耗时 25 ms 的 30 Hz 求解在 120 FPS 录制时的动态骨骼矩阵、重试及跨步。[私有刚体重放](../PLUGIN_VIEWPORT_RENDERING.md#历史物理的支持范围)支持从指定初态按固定步求值乱序、重复及负时间，编辑器任意跳转时的物理恢复尚未接入。
3. [播放端点](../../src/app/playback_physics_samples.hpp)同时保存骨骼与[布料](../../src/physics/pmx21.cpp)，按模型的软体代次、节点数和顶点映射验证。显示插值不写回 Bullet，停播、重置和换世界时释放显示覆盖。`alembic_soft_sampling` 对比 CPU 顶点与 GPU 上传输入，覆盖重试、追帧、跳步、保留上一显示、停播和同数量节点重建。`alembic_output_sampling` 另验证私有求值不删除编辑器[模型联动](../../src/plugins/model_playback_links.hpp)，零偏移跟随分数帧，非零偏移保持原有整帧查找，取消或失败后恢复原工程。
4. [DX12 场景帧](../../src/render/viewport_object_frame.hpp)按需保存显示骨骼、表情、模型与附件路径、材质名和灯光，记录工程代次、修订、物理步和重置代次。重力和地影设置在插件回调前取样。`dx12_object_frame` 验证四个读取者在换帧、重置和源对象释放后仍能读取旧姿态。`dx12_layer_submission` 验证同一回调内修改源数据不改变查询结果，六帧播放中图层、主视口和变形器时间一致，帧内倒退会重置变形时间差。
   [几何租约](../../src/render/viewport_geometry_frame.hpp)在蒙皮后变形全部成功后绑定顶点流、作者索引、模型和纹理修订。提交前检查工程、设备、帧槽和蒙皮票据。宿主[额外相机](../../src/render/d3d12_native_views.inc)复用同一份几何，独立计算描边、排序、深度和颜色。主视口加三台相机已验证各自的像素和历史、重排、缩放、回退、取消及线程限制。相反视向的半透明材质已验证各自的混合次序。跨材质排序仍需读回深度键。[宿主图像租约](../PLUGIN_VIEWPORT_RENDERING.md#同帧相机的实现与限制)允许在同一队列跨提交读取已完成的颜色图，按需复制到 CPU。额外相机独立开关原生自阴影、地影和 MSAA，已实测 1×、2×、4×、8×、重叠地影、近裁面外遮挡物、取消后旧画面及宿主关闭后读取。[插件副相机](../../sdk/mms/dx12-viewport.md#同帧副相机)通过同一 1.0 帧表返回独立的原生场景颜色，已用独立 DLL 连续六帧验证副视图、排除和跨回调采样。时域抗锯齿、嵌套效果、跨设备与跨提交的几何租约仍待实现。
5. 由目标后端安排蒙皮、变形、阴影、透明排序、可选加速结构、主绘制、图层、抗锯齿及后处理。背景层先于几何，其他阶段按声明的输入输出确定顺序。只在提交成功后发布历史和导出帧。

**首批图层依赖。** [编排器](../../src/plugins/layer_plan.hpp)只在登记、启停、预请求或回放所有者变化时重新排列。[原生清单](../../sdk/mms/dx12-viewport.md#图层依赖声明)可区分必需输入、可选输入和按需回放。缺少写入者、重复写入、自读及环在录制前报告冲突。每帧核对成功发布者，同名覆盖回滚时恢复旧身份，预览允许独立分支继续，导出遇到缺失的必需输入即失败。

Windows x64 Release 下 `dx12_layer_plan`、`format_compute`、`dx12_deformer_chain` 与 RTX 4070 Laptop GPU 的 `dx12_layer_submission` 通过。前两项分别验证[图结构](../../tests/plugins/layer_plan_tests.cpp)和[管理器回调](../../tests/plugins/format_compute_tests.cpp)，包括改名插件、无提示预请求、回放权限、重入、丢弃和导出。后两项验证变形与实际提交路径。联编的 DXFX12 和路径追踪 DLL 已核对嵌入清单，新宿主在原生及两种旧插件布局均可启动。[AllStar 对照](../abi/dx12-accessory-prefix.md#同帧副相机接口加入后的对照)固定同一套 DXFX12 和 MMV，关闭物理后 14 个时间点的 310 对同序图像逐像素一致。带实际布料变形、旧插件和路径追踪的逐帧画面对照仍待验收。

**渲染器插件设计。** 每个视口选择一个主渲染器，允许多个有序变形、材质、图层及后处理插件。渲染图还需描述格式、颜色空间、深度、采样数和生命周期。只在图结构、能力或目标变更时编排，稳定帧复用计划。Windows 默认保留原生 DX12 和原版 DX9/MME 路径，用户按需选择第三方主渲染器。完整可替换渲染器仍在[设计中](../PLUGIN_VIEWPORT_RENDERING.md)。

**物理插件设计。** 保留 [`mms.physics.backend`](../../sdk/mms/include/mms/physics_backend.h) 的刚体世界与 `stepSoftWorld`，以及 [`mms.physics.simulation`](../../sdk/mms/include/mms/physics_simulation.h) 的独立候选。按[模型支持范围](pmx21.md)、[求解器回调](../../sdk/mms/physics-backend.md)和[独立仿真](../../sdk/mms/physics-simulation.md)分别判断能力。工作区中的 Bullet3-MMS、PhysX-MMS、PPF-Bone 当前均未登记软体回调。多仓工作区的 `Nedo-MMS` 在 `src/plugin_entry.cpp` 登记了 `SolverStepSoftWorld`，已验证小型布料、锚点、合批重建和[同一世界内的球体反冲](physics-execution.md#外部求解器联测)，任意拓扑与跨域双向耦合仍待验收。布料与体积软体分别声明拓扑、静止数据、锚点、碰撞、输出位置和速度。每个动态对象或顶点通道有唯一写入者。跨域只读碰撞体与双向反作用分开声明，双向耦合须有共同的同步和冲量交换协议。协议缺失时选择可覆盖整个耦合组的求解器或报告冲突。GPU 布料优先同设备交接，CPU 烘焙需明确可读回能力。

**两类可插拔接口分别设计。** [脚本语言提供者](script-providers.md)由可选的桥接插件管理。运行时读取授权快照并返回候选操作，宿主校验后提交一次事务。Windows 默认包不安装解释器，移动端按构建静态登记。[小屏界面语言包](ui-language-packs.md)只提供数据，更新词典不执行工程脚本。两项设计均未新增宿主 SDK 服务。

## 三、独立编译与发行矩阵

| 目标 | 完成状态 | 界面与输入 | 渲染和计算 | 发行边界 |
| --- | --- | --- | --- | --- |
| Windows 10/11 x64，[`modern-x64` 和 `modern-x64-dist`](../abi/windows-gestures.md#如何运行正式版) | 完整档默认启用手势，主视口双指平移已实测 | Win32 原生布局和缓冲绘制。主视口、时间轴和[原生曲线编辑器](../guides/animation-curves.md#移动和缩放视野)支持双指平移与捏合。插件可绑定自有面板及[主视口和透明窗 HUD](../../sdk/mms/ui-hud.md)。 | D3D12 原生视口，保留 D3D9、MME 和 CPU 路径 | 配套一个 MMDFacade。曲线导航内置，SDK 示例 DLL 仅用于测试。无 Qt、Vulkan、Metal、其他系统二进制及 Win7 副本。 |
| Windows 7 SP1 x64，`win7-x64` | 关闭 DX12 的完整档在开发机通过 `hybrid_physics_backend`、`camera_projection`、`output_time`、`model_edge_regressions`。窗口合成动态加载，真机及依赖闭包待验收。 | Win32，保留原生菜单、输入和面板 | D3D9、CPU 蒙皮、Bullet 基线，关闭 DX12 | 保留配套 Facade 和适用的旧插件。无 DX12 专用插件或着色器、Qt、Vulkan、Metal。 |
| Windows 最小功能档，`mmd932` | 已构建核心库，`camera_projection`、`output_time` 通过。裁剪音频偏移时按零帧起播。 | 保留最小档原生编辑界面 | D3D9、CPU，按[最小档范围](../reference/minimal-build.md)裁剪 | 单独生成。不得用最小档替代完整档的插件验收。`mmd932` 与 Facade 布局选择无关。 |
| Linux 无界面 CPU | x86-64 已有 [Make 和 CMake 入口](linux-build.md) | 命令行，无显示服务 | 曲线、变速、格式检查、PMX/VMD 动作采样、刚体、布料、绳索与 OBJ 批量导出。 | 不要求窗口库、Vulkan 或显卡。原生求解器加载器独立选编。 |
| Linux 无界面 GPU 计算 | [部分实现](linux-build.md#vulkan-计算与离屏) | `mms_compute` | Vulkan 计算队列执行五种蒙皮，动画和物理在 CPU 求值，输出 OBJ | 无窗口、呈现或光栅要求。GPU 布料及软体待接入。 |
| Linux 无界面离屏渲染 | [部分实现](linux-build.md#vulkan-计算与离屏) | `mms_render` | Vulkan 图形与计算管线，透明排序与 RGBAZ 图像序列 | 无交换链、Qt、桌面会话或虚拟显示器要求。 |
| Linux 桌面和低分辨率设备 | [部分实现](linux-build.md#qt-桌面) | Qt 6 Widgets，基本骨骼编辑、时间轴、播放和另存 VMD，完整[紧凑布局](../ui/compact-editor.md)待接入 | Vulkan 共用计算与绘制，Qt 单独管理交换链 | 已在 WSLg 验证 X11 与 Wayland。尚未制作独立桌面发行包。 |
| macOS arm64 桌面 | [核心与 Metal 离屏源码待实机编译](vulkan-reuse.md#苹果芯片上的构建入口) | AppKit 桌面待实现 | 原生 Metal 为基线。Apple Silicon 且 macOS 26 及以上优先对测 KosmicKrisp。 | 候选独立构建，按支持的系统范围选一种发行。 |
| iOS | 设计中，有交互原型 | UIKit 承载视口、分区与浮窗 | 真机比较 Metal 与 MoltenVK，检查温升、带宽及恢复 | 只带选定后端和随包登记的模块。 |
| Android | 设计中，有交互原型 | 平台原生控件和独立视口表面 | Vulkan，按设备能力接入，处理表面重建 | 每种架构只带所需资源和随包模块。 |

Windows 预设见 [CMakePresets.json](../../CMakePresets.json)。`-dist` 是对应目标的发布优化配置。系统、功能档、发行优化和旧插件内存布局是不同维度。Linux GPU 与非 Windows 图形目标均未提供可用预设。

[后端复用与验收](vulkan-reuse.md)列出无界面任务的设备准入、离屏交接和同画质对照方法。macOS 和 iOS 独立决策，验证不足或性能、内存、能耗不达标时保留原生 Metal。只发布所选实现。Windows 的体积和性能限制保持不变。

### 界面与渲染器怎样分开编译

下表给出目标依赖关系。Windows 用预设，Linux 用 `MMS_LINUX_TARGET` 选作业。每次构建选择一个目标，安装时只取该目标依赖。

| 构建目标 | 界面实现 | 视口与插件交接 |
| --- | --- | --- |
| Windows 现代档 | 复用原生窗口、菜单、消息循环、DPI 和输入法。旧插件看到与现有实现一致的焦点、客户区坐标和窗口生命周期。 | 继续直接使用 DX12 命令列表和原有 GPU 资源。旧 MME 由 DX9 绘制。两个路径按场景选用，禁止为了共用界面额外合成、读回或复制。 |
| Windows 7 档 | 原生子窗口和 GDI 局部缓冲，保留键盘导航、插件菜单与设备恢复。 | CPU 求值和蒙皮，DX9 呈现。禁用需要新系统接口的功能，导入表和启动流程均不能要求 DX12。 |
| Linux 桌面 | Widgets 承载面板、属性和快捷键。时间轴与曲线复用布局和命中规则。用独立原生窗口承载 Vulkan 表面。 | 处理窗口缩放、交换链重建及显示比例。插件通过本机扩展借用设备资源。先验收同拓扑变形、透明及描边，再按设备能力开放高级通道。 |
| macOS 桌面 | AppKit 承载桌面操作。视口按实际像素尺寸更新。 | 基线直接使用 Metal。对照包在同一场景验证 Vulkan 到 Metal 的路径，单独核对深度、颜色、采样与透明。 |
| iOS、Android、低分辨率 Linux | [小屏规范](../ui/compact-editor.md)统一编辑语义和三语词条。竖屏上下、横屏左右，可调整两个层次的分区。浮动小视口停靠后其他区域主动重排。 | 在同一场景帧上切换编辑视口和干净预览。重排不推进求解，不改变导出尺寸。[离线交互原型](../ui/compact-editor.html)只演示工作区。 |
| Linux 无界面 GPU | 任务输入取代窗口和消息循环。 | 计算与离屏任务分别按队列能力选择设备，共用与目标有关的核心阶段。无呈现循环。 |

**共用部分。** 编辑命令、属性标识、撤销粒度、布局尺寸约束与工程序列化遵循同一语义。不可复用的窗口句柄、输入捕获、剪贴板、拖放、媒体编解码与 GPU 命令放在平台目标内。缺少插件时显示占位，保留原有数据。原生子窗口插件须提供对应平台视图或声明不支持。

**编译和打包。** 共用核心的接口不传递 HWND、Qt 或 Metal 对象。先选择目标，再解析依赖和生成着色器。无界面目标均不查找 UI 库。无界面 CPU 档排除全部 GPU 依赖，计算与离屏目标只解析所需的设备接口。桌面目标只链接自己的窗口、渲染和加载器。各档单独生成清单，检查目标架构、文件来源、可选插件及动态依赖。禁止从其他目标的发布目录补文件。

### Windows 原版插件兼容

- 完整档的 `MikuMikuStudio.exe` 与同一构建的单个 `MMDFacade.dll` 配套。保留既有 Win32 消息、菜单、D3D9 设备、模型与绘制回调。只支持 Facade 9.32 和 9.26 两种 x64 布局。它们共用同一兼容组件，每进程仅一种布局。
- 默认采用 9.32。只有 `plugins/legacy926/` 发现旧包、`plugins/legacy932/` 未发现旧包时才采用 9.26。两处都有旧包时宿主记录警告并统一使用 9.32。需要不同布局时采用独立安装目录和进程。原版 MMD 插件按版本和具体操作验收，详见 [Facade 安装与边界](../MMDFACADE.md)。
- 旧 MME 启用效果时保留 D3D9 视口及效果调用顺序，D3D9On12 也遵循该规则。原生 DX12 插件按[宿主选择条件](../../src/render/d3d12_native.cpp#L6276)工作。禁止为跨平台引入 Windows Vulkan 替代层，或为减少体积移除原有插件所需的 D3D9 能力。
- 新插件使用当前单一的 MMS C ABI 1.0。旧 MMD 布局与 MMS ABI 分离。跨平台目标复用插件源码与工程数据，各桌面平台分别编译 DLL、SO 或本机插件包，移动端先在构建时登记实现。Windows 专用 DLL 由 Windows 版加载。其他系统保留缺失插件的工程数据并提示，禁止静默覆盖。

### 平台隔离的实现次序

| 状态 | 边界 | 完成条件 |
| --- | --- | --- |
| 已验证子集 | Linux x86-64（WSL，GCC 13.3 和 Clang 18.1）已分别通过[曲线、重定时、输出时钟、相机投影、资源计量](linux-build.md)五项定向 CTest，两套编译器均可构建格式检查工具。 | 保持原 Make 入口。已有 GCC 格式识别 7 项、PMM 目录 13 项、PMX 元数据 10 项。模拟 Windows 宏的测试不作为原生插件证据。 |
| 部分实现 | [相机数学](../../include/mikumikustudio/camera_projection.hpp)独立计算 WORLD、固定 VIEW、透视、正交与观察手势。[主视口入口](../../src/render/frame_scene.cpp)将相机矩阵随帧传入，导出会话在首样本固定矩阵及尺寸。 | v143、v145 与 D3DX 对照 12 组旋转和 WORLD、4 组 VIEW、28 组透视与手势。续采时改变设备矩阵也保留原相机。Win7 配置和精简档通过相机回归。v145 仅测独立目标。旧入口仍需从设备捕获状态。 |
| 部分实现 | [无窗口核心](../../include/mikumikustudio/core_scene.hpp)在 Linux 构建，复用关键帧插值、表情与五种蒙皮，独立 Bullet 3.26 世界提供固定步和端点插值。 | [GCC 和 Clang 定向回归](linux-build.md#模型动作物理与网格)覆盖负帧、编码、骨骼、IK、刚体、软体和 OBJ。两套实物模型分别重演刚体和布料，重复帧的 OBJ 逐字节相等。与 Windows Bullet 2.75 的运动、骨骼和网格误差仍待逐帧对照。 |
| 已修复，定向通过 | [资源清单](../../src/plugins/scene_resource_budget.hpp)按键值、四个指针宽度的节点开销、哨兵及调试迭代器开销保守计量，移除对私有 STL 节点和版本的依赖。 | [分配回归](../../tests/plugins/resource_budget_portable_tests.cpp)和[输出时钟](../../tests/output_time_tests.cpp)通过 MSVC v143、v145、GCC 13.3 与 Clang 18.1。Windows 现代档另通过 `native_edit_history_tests` 的 `--delete-budget-only` 和 `--scene-resource-history-only`。v145 只验独立目标，Win7 继续按[固定工具链](win7-build.md)构建。 |
| 部分实现 | [公共入口](../../sdk/mms/include/mms/plugin.h)和 CPU 服务使用本机 64 位 ABI 1.0，[DX12 资源](../../sdk/mms/include/mms/dx12_deformer.h)独立声明。[独立加载器](../../src/core/solver_module.cpp)只加载显式路径。 | 同一 Bullet3 源码在 Windows 和 Linux 生成 DLL、SO。两端通过加载、查询、步进、重置、卸载和缺失后重开。Linux 已联通[刚体场景](linux-build.md#原生求解器模块)，三套模型重复帧一致。桌面插件管理器、外部软体与多求解器、工程路径和其他原生扩展仍待移植。 |
| 部分实现 | [计算与离屏作业](linux-build.md#vulkan-计算与离屏)复用 PMX/VMD 求值、固定步、场景相机与 Vulkan 设备。 | WSL 无显示会话，llvmpipe 下通过逐顶点比较、透明排序、深度、预乘颜色、经典描边、EXR 回读及失败保护。尚缺真实 GPU、贴图、矢量轮廓、阴影与同工程 DX12 对照。 |
| 部分实现 | [Qt 原生视口](../../src/qt/viewport.cpp)复用场景姿态和绘制。交换链逐槽保留提交资源，布局变化不触发动画求值。 | X11 和 Wayland 已通过窗口尺寸、三语切换、关键帧登记、撤销、保存与播放等定向检查。插件、工程、物理播放和真机验收仍待完成。 |
| 待实机 | macOS arm64 与 Linux 共享[原生核心](../../cmake/NativeCore.cmake)和[绘制输入](../../src/core/draw_list.cpp)。 | C ABI 断言已交叉编译成 arm64 Mach-O 目标文件。完整程序、原生插件和 Metal 着色器未在 Apple SDK 编译运行，不能据此判定通过。 |

### Windows 合入与打包条件

1. **编译隔离。** CMake 只给目标添加本平台源文件、着色器和库。Conan 依赖、生成目录、安装目录及包清单分别维护。所有 Windows 配置均不得查找、链接、延迟加载或分发 Qt、Vulkan、MoltenVK、Metal。无关平台代码在配置阶段排除，不能编进程序后用开关隐藏。
2. **性能不得退化。** 用同一工具链、配置和硬件交替运行基线与候选，固定模型、动作、效果、视口、采样与物理步数。分测空场景启动、UI 拖动、DX9 加 MME、DX12 播放、布料及导出。比较帧时间中位数与 P95、输入延迟、CPU/GPU 时间、同步等待、峰值内存和显存。区分首次编译与稳定播放。确认退化即拒绝，测量波动未排除时保持待验收。
3. **体积不得增加。** 同档、同优化、同资源和压缩参数比较 EXE、Facade、必需 DLL、安装总字节和压缩包大小。检查链接映射、普通与延迟导入、运行时模块及逐文件清单。跨平台改造导致任一项真实增大即拒绝，禁止靠删功能、降低画质、减少子步或转嫁必需下载来抵消。
4. **兼容性不得退化。** 两种布局分开复测实际插件及典型工程，检查启停、菜单、键鼠、设备重置、FX 输出、保存和重开。无插件时不构建旧插件专用的逐帧副本。新增抽象若无法满足要求，保留 Windows 直接路径，将实现限定在新目标。
5. **只交付所选组合。** [Windows 发布清单](../../tools/package-abi-release.py)按文件选取产物。后续平台沿用独立允许清单，不复制整个构建树、用户插件、其他版本或测试依赖。日常只做受影响模块的定向验证，正式打包时执行对应版本的完整回归。
