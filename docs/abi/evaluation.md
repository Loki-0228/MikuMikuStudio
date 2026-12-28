# 场景求值、骨骼、网格与材质

模型骨骼数的对照：旧插件快照从 `mms.selection.readModelMarks` 取得 `bone_count` 和 `morph_count`，在遍历成员表之前核对。DX9 材质服务 `readObject` 返回模型记录中的骨骼数。原生求值服务 describeSource 返回此次捕获的骨骼数，仅捕获表情时为 0。Release 测试 plugin_abi_evaluation_channels 覆盖骨骼、表情和双通道三种组合，并校验旧版描述结构的写入边界。DX9 路径在此项仅核对宿主源码。

2026-12-17，普通插件可同时从绑定快照和权重源发现翻转及冲量表情。两个服务的身份、类型和面板一致。参见[PMX 2.1 实际文件、VMD 读数和生命周期](../records/abi-morph21-2026-12-17.md)。

Release 回归：plugin_abi_evaluation_store 与 plugin_abi_evaluation_parent_state 通过。evaluation_lifecycle_tests 在私有桌面加载原生测试 DLL，通过 700 项断言，覆盖读取进行中延迟卸载、释放最后句柄后的内存计费及最终销毁。普通 CTest 本轮以 0xc0000142 退出。私有桌面运行日志位于 build/modern/tests/evaluation-lifecycle-private/result.log。

[返回功能总览](README.md)

## 当前推进范围

当前宿主对 `mms.scene.evaluate` 仅接受单一 1.0 表。下列分阶段验证记录中的次版本和旧前缀只描述当时的行为。[完整相机曲线验收](../records/abi-authored-camera-2026-12-16.md)已按当前契约更新独立 DLL，覆盖负帧单柄、整条曲线、冻结求值与真实外亲。

Windows x64 的 `MmsEvaluationApiV1` 为 848 字节。使用该表的 DLL 须与宿主一起更新。[异步多时间姿态](../../sdk/mms/evaluation.md#异步多时间姿态)从同一个已提交的冻结场景发布无物理的动画骨架。作业与已读出的帧分别释放。停用先拒绝新调用并取消作业，最后一个在途样本和公开租约退出后才可卸载。调用约定、预算和逐项错误见 SDK，验证入口见[管线定向回归](../development/testing.md#管线定向回归)。

[负帧骨骼数值覆盖](../../sdk/mms/evaluation.md#负帧骨骼数值覆盖)通过 `queryData` 读取同一动作来源内的平移曲线。相邻登记帧与两个端值决定每一轴是否生效。独立 DLL 验证了登记摘要相同而实际手柄不同的两份工程，见[后台快照及重开验收](../records/abi-bone-value-query-2026-12-16.md)。

[非负帧骨骼自由曲线](../../sdk/mms/evaluation.md#非负帧骨骼自由曲线)在同一采样来源上读取九轴标量键、控制点和四元数模式。与登记快照的负帧查询共用 1.0 函数表，索引各自独立。[独立轴与生命周期验收](../records/abi-positive-bone-curves-2026-12-16.md)包含普通 DLL、编辑器、PMM 及后台在途读取。

同一来源可以交给 [`mms.animation.bone_curve` 1.0](../../sdk/mms/bone-curve-edit.md)。预览返回拟合后的完整双键。正式暂存按身份、修订、相邻键、九轴和旋转模式复核，通过 `mms.edit` 发布。见[指定目标验收](../records/abi-target-bone-handle-2026-12-16.md)。

### 独立场景求值剩余能力

1.32 在冻结骨架和网格帧中提供 PMX 2.1 冲量输入。普通 DX9 与原生 DX12 启动均由免清单插件打开 PMM，在工作线程核对直接输入、组负权重、翻转权重、局部冲量和清速的先后顺序，并继续读取同帧的骨骼及顶点。该 PMM 由真实 PMX 和 VMD 普通保存生成。定向测试覆盖冲量有效数据和额度，C11 与 C++17 验证 1.31 的表前缀。原 1.5 翻转 DLL 在该构建通过回归。独立刚体域已验证冲量引起的状态变化，物理服务 1.4 可将结果用于骨架和网格帧。离线烘焙登记和导出继续跟踪。[SDK 契约](../../sdk/mms/evaluation.md#132-冻结冲量表情输入) · 冻结输入（本地证据 `build/impulse-inputs-20261121/verification.json`，未随本文发布） · 独立步进（本地证据 `build/physics-simulation-20261121/verification.json`，未随本文发布） · 物理结果帧（本地证据 `build/physics-pose-frame-20261122/verification.json`，未随本文发布）

冻结网格支持 PMX 2.1 QDEF，冻结骨架及网格支持翻转表情，沿用原 ABI。普通 DX9 启动的免清单插件打开由 PMX 2.1 与 VMD 保存的 PMM，分别读回双四元数蒙皮、翻转阈值前的普通权重、直接替换后的顶点和骨骼姿态，以及由组表情触发的翻转。定向测试对照本体权重求值，覆盖材质结果和工作区额度。QDEF（本地证据 `build/pmx21-gravity-20261121/native-qdef/summary.json`，未随本文发布） · 翻转（本地证据 `build/frozen-flip-20261121/verification.json`，未随本文发布）

SDK 1.8 对公开来源新增有符号的登记骨骼关键帧、选区和当前 IK 快照。1.11 提供 PMX／PMD 的有符号登记表情权重、选择器及 BIND 身份，免清单插件在普通启动和工程重载中验证了精确键值、后台读取与旧快照存续。1.7 及之前提供骨架、CPU 蒙皮网格、材质及引用。[编辑阶段记录](history.md#原生动作插件的读取与写回) · 1.11 验证（本地证据 `build/morph-motion-abi-20261119/verification.json`，未随本文发布）

1.13 公开相机登记键快照，对应参考头的 `camera_key_frame` 和 MMS 的负帧登记数据。宿主在 `CaptureCameraMotion` 捕获精确镜头字段、原生插值、选中标记和 BIND 外亲身份。免清单原生插件从普通启动加载跨零工程，再打开带外亲的 ToonGrass 工程。测试验证旧快照保留原场景代次和键值，工作线程可读取和释放引用，退出时释放保留句柄。独立登记轨道采样见下方 1.15，逐通道自由曲线接口仍待接线。[SDK 契约](../../sdk/mms/evaluation.md#已登记相机键快照) · 运行验收（本地证据 `build/camera-motion-abi-20261120/verification.json`，未随本文发布）

1.14 允许原生插件通过一个事务替换有符号相机登记键区间。写请求使用最新的自有快照；同帧替换保留选中状态，区间内省略的非零帧删除。独立 C ABI 插件通过普通启动验证了免清单发现、1.13 前缀协商、跨零增删改、无效批次不改变场景、原样写回不改变修订、撤销重做和 PMM 重开后的负帧原生控制点。相机自由曲线写回、与 `mms.edit` 混合提交及真实外亲写回用例仍待验收。[SDK 契约](../../sdk/mms/evaluation.md#有符号相机登记键区间写回) · 运行验收（本地证据 `build/camera-motion-write-abi-20261120/verification.json`，未随本文发布）

1.15 对参考头 `CameraKeyFrameData` 的登记通道提供冻结后的有符号有理时间采样。独立原生插件在普通启动验证后台采样、原生非线性曲线、负帧到零的线性衔接、极靠近硬切点时的精确边界和 PMM 重载后新旧快照结果。[SDK 契约](../../sdk/mms/evaluation.md#冻结相机登记轨道采样) · 运行验收（本地证据 `build/camera-motion-sample-abi-20261120/verification.json`，未随本文发布）

1.16 新增显式捕获，用相同采样入口求值冻结的相机自由曲线。免清单独立插件在普通启动验证隐藏键、阶跃、负帧到零的衔接、预算拒绝和后台采样；重开仅修改隐藏点的 PMM 后，新旧快照分别取回各自的结果。负帧作者离散边界另有独立内核测试。外亲世界变换仍待开放。[SDK 契约](../../sdk/mms/evaluation.md#冻结相机自由曲线采样) · 运行验收（本地证据 `build/camera-authored-sample-abi-20261120/verification.json`，未随本文发布） · 负帧内核验收（本地证据 `build/camera-authored-sample-abi-20261120/signed-curve-unit.log`，未随本文发布）

负帧相机自由曲线随 PMM 的可选记录 `org.mikudancestudio.timeline.negative_camera_authored.v1` 保存。原有负帧登记键和选择记录的格式不变。曲线记录按基础负帧行的 CRC32 和行序号绑定，保存完整 11 通道、作者原生控制点及保形区间；任一条损坏或记录过期时，整份曲线层回退到登记键。模型替换后的外亲骨骼按模型和骨骼阶跃轨的时间点并集重映射。独立插件继续使用 1.16，在普通保存与重开后验证新旧来源均能精确采样负帧隐藏点及阶跃。运行验收（本地证据 `build/camera-negative-author-pmm-20261120/verification.json`，未随本文发布）

1.17 可在一次共享历史事务中替换多个负帧登记键的自由曲线，或清除自由曲线并保留登记端点。独立插件普通启动验证了坏尾项、区间内正交距离奇点、工作线程拒绝、原样重放、普通撤销重做、移除和 PMM 保存重开。旧来源保留采样结果，实际编辑后不能继续写回。外亲世界变换仍待开放。[SDK 契约](../../sdk/mms/evaluation.md#负帧相机自由曲线写回) · 运行验收（本地证据 `build/camera-negative-curve-edit-abi-20261120/verification.json`，未随本文发布）

1.18 通过编辑器的镜像规则替换整条非负相机自由曲线。普通启动的独立插件从负播放头写回、检查独立稀疏插值和登记代理、用菜单撤销重做，并验证清除作者后原生登记和插值保留。PMM 重开后新来源保留写入的曲线，旧来源仍可采样但不能写入。用已有负帧自由曲线的工程重复验收后，PMM 中负帧登记和自由曲线记录均逐字节一致。[SDK 契约](../../sdk/mms/evaluation.md#非负帧相机自由曲线写回) · 运行验收（本地证据 `build/camera-positive-curve-edit-abi-20261120/verification.json`，未随本文发布） · 负帧记录比对（本地证据 `build/camera-positive-curve-edit-abi-20261120/mixed-negative-records.json`，未随本文发布）

同一份 1.18 Release 使用原有 1.17 探针 DLL 通过了负帧写回、撤销重做、清除覆盖和 PMM 重开。二进制兼容验收（本地证据 `build/camera-positive-curve-edit-abi-20261120/compatibility-1.17.json`，未随本文发布）

1.19 用同一个有理时刻的冻结骨架帧求值相机世界与视图变换。普通启动的免清单插件用真实双骨 PMX 验证了外亲随骨骼平移、旋转和非均匀尺度移动，及矩阵可逆、后台调用和等价分数。外亲关键帧的结果与 DX9 视口实际收到的世界矩阵乘视图矩阵一致。PMM 重开后，原有相机和骨架帧仍可配对，混用工程代次会被拒绝。同一构建也通过了原 1.18 探针的相机写回回归。[SDK 契约](../../sdk/mms/evaluation.md#119-冻结相机世界与视图变换) · 运行验收（本地证据 `build/camera-world-transform-abi-20261120/verification.json`，未随本文发布） · 1.18 兼容验收（本地证据 `build/camera-world-transform-abi-20261120/compatibility-1.18.json`，未随本文发布）

1.20 冻结有符号时间的骨架、网格、材质和材质引用。普通启动的独立插件对真实 PMX 登记负帧动作，验证骨骼、顶点与材质表情共享权重、可见性精确阶跃、负帧相机外亲及后台求值。PMM 保存重开后，新旧来源各自保持完整结果。定向回归验证负帧 IK 开关、继承及地面外亲和替换模型后的目标骨骼映射。原 1.19 DLL 也在同一构建通过了实际 DX9 矩阵对照。[SDK 契约](../../sdk/mms/evaluation.md#120-有符号时间的冻结场景求值) · 运行验收（本地证据 `build/signed-scene-evaluation-abi-20261120/verification.json`，未随本文发布） · 1.19 兼容验收（本地证据 `build/signed-scene-evaluation-abi-20261120/compatibility-1.19.json`，未随本文发布） · 自动测试（本地证据 `build/signed-scene-evaluation-abi-20261120/ctest.log`，未随本文发布）

双 PMX 工程用普通编辑控件登记跨模型外亲及真实 IK 链。独立插件验证了负帧切换点前后、后台求值和 PMM 重开。原生 DX12 视口在 −12 和 −6 帧使用的骨骼姿态均与独立求值一致。旧构建删除外亲目标后捕获场景返回 `MMS_E_STALE`。修复后，新来源在目标删除及模型槽复用后都能正常求值，IK 保留，旧来源可继续重算原姿态。保存的 PMM 核实同一模型槽已被复用而外亲记录仍为继承态。共同历史的定向测试覆盖原子恢复，直接删除的定向测试覆盖清理私有撤销、重做快照中的失效外亲。旧版复现（本地证据 `build/signed-dependency-abi-20261120/baseline-deletion.json`，未随本文发布） · DX9 运行验收（本地证据 `build/signed-dependency-abi-20261120/verification.json`，未随本文发布） · DX12 姿态对照（本地证据 `build/signed-dependency-abi-20261120/dx12-view-verification.json`，未随本文发布） · PMM 比对（本地证据 `build/signed-dependency-abi-20261120/pmm-slot-reuse.json`，未随本文发布） · 定向回归（本地证据 `build/signed-dependency-abi-20261120/negative-parent-removal.log`，未随本文发布）

1.21 在同一个冻结来源中公开灯光、自阴影和重力的正负帧登记键，以及三条轨道在同一时刻的求值。普通启动的免清单插件分别验证了原生曲线和隐藏自由曲线、精确阶跃、相邻键的阴影距离插值、后台读取、预算拒绝及 PMM 保存重开。旧来源在打开不同工程后继续返回原值。[SDK 契约](../../sdk/mms/evaluation.md#121-冻结灯光自阴影和重力轨道) · 运行验收（本地证据 `build/environment-motion-abi-20261120/verification.json`，未随本文发布）

1.22 接通三条环境轨道的登记键区间替换。普通启动的免清单插件在 DX9 和原生 DX12 下验证了跨零帧写回、空区间删除、错误输入的原子拒绝、普通撤销重做、自阴影控件同步，以及原生登记键和作者曲线一同保存与重开。接口对各环境轨道分别检查失效，保留其他轨道及同轨道的独立作者通道。同一构建重新运行原 1.21 二进制。[SDK 契约](../../sdk/mms/evaluation.md#122-环境轨道登记键写回) · DX9 验收（本地证据 `build/environment-motion-write-abi-20261120/verification.json`，未随本文发布） · DX12 验收（本地证据 `build/environment-motion-write-abi-20261120/verification-dx12.json`，未随本文发布） · 1.21 兼容验收（本地证据 `build/environment-motion-write-abi-20261120/compatibility-1.21.json`，未随本文发布）

负帧环境曲线的 PMM 扩展沿用现有公开接口。普通启动的免清单插件在 DX9 和原生 DX12 下验证了三轨原生和自由插值、精确隐藏阶跃，以及登记键行序变化后保存重开。两种渲染路径的另存结果均重新绑定行号和 CRC，保持曲线载荷字节一致。过期扩展会回退到登记键，正帧自由曲线与选区仍保留。旧 1.22 插件通过写回回归。[PMM 格式](../reference/pmm-extensions.md#负数关键帧扩展记录) · DX9 验收（本地证据 `build/environment-author-pmm-20261120/verification.json`，未随本文发布） · DX12 验收（本地证据 `build/environment-author-pmm-20261120/verification-dx12.json`，未随本文发布） · 1.22 兼容验收（本地证据 `build/environment-author-pmm-20261120/compatibility-1.22.json`，未随本文发布）

1.23 通过公开 C ABI 写入负帧环境曲线。普通启动的免清单插件在三条环境轨道上验证了作者与原生模式、隐藏贝塞尔和精确阶跃、端点写回、原子拒绝、轨道级失效和普通撤销重做。普通保存重开恢复了插件生成的六条曲线与原生模式记录，并保留正帧曲线。PMM 恢复有符号游标时同步当前帧输入框，写入、撤销和重开保留负帧播放头。同一构建通过旧 1.17 相机曲线与 1.22 环境登记写回回归。[SDK 契约](../../sdk/mms/evaluation.md#123-负帧环境曲线写回) · DX9 验收（本地证据 `build/environment-curve-write-abi-20261120/verification.json`，未随本文发布） · DX12 验收（本地证据 `build/environment-curve-write-abi-20261120/verification-dx12.json`，未随本文发布） · 1.17 兼容验收（本地证据 `build/environment-curve-write-abi-20261120/compatibility-1.17.json`，未随本文发布） · 1.22 兼容验收（本地证据 `build/environment-curve-write-abi-20261120/compatibility-1.22.json`，未随本文发布）

1.24 开放灯光、自阴影、重力的非负自由曲线替换和移除。独立插件在负帧播放头上编辑三条轨道，并验证各通道帧点并集、原生零帧变化对负帧末段的影响、精确阶跃、普通撤销重做和 PMM 保存重开。两种渲染路径保存的负帧登记和作者载荷均逐字节保留。清空灯光负帧登记后，负帧采样在自由曲线替换、移除和重开后保持各自的有效零帧值。定向测试覆盖混合通道帧点的采样越界与原生保留字段。[SDK 契约](../../sdk/mms/evaluation.md#124-非负环境曲线写回) · DX9 验收（本地证据 `build/environment-positive-curve-abi-20261120/verification.json`，未随本文发布） · DX12 验收（本地证据 `build/environment-positive-curve-abi-20261120/verification-dx12.json`，未随本文发布） · 1.18 相机兼容（本地证据 `build/environment-positive-curve-abi-20261120/compatibility-1.18.json`，未随本文发布） · 1.23 环境兼容（本地证据 `build/environment-positive-curve-abi-20261120/compatibility-1.23.json`，未随本文发布）

1.25 开放最后一个负帧键到零帧区间的冻结状态读取与写回。独立插件验证了曲线、原生与旧版模式、靠近零帧的阶跃、插入末键后的停用与撤销恢复、普通保存重开和损坏扩展回退。普通时间轴定位到 −2 帧时，自阴影按钮随曲线和原生模式正确更新。零帧覆盖独立保存，其他曲线的 PMM 载荷逐字节保持。[SDK 契约](../../sdk/mms/evaluation.md#125-最后一个负帧键到零帧的环境曲线) · DX9 验收（本地证据 `build/environment-zero-tail-abi-20261120/verification.json`，未随本文发布） · DX12 验收（本地证据 `build/environment-zero-tail-abi-20261120/verification-dx12.json`，未随本文发布） · 1.24 兼容（本地证据 `build/environment-zero-tail-abi-20261120/compatibility-1.24.json`，未随本文发布）

1.26 开放附件冻结登记键和局部有符号采样。同一来源返回局部姿态、缩放、不透明度、可见、投影及附件外亲的模型和骨骼身份。普通启动的免清单插件以真实 .x 和 PMX 验证原生与自由曲线、隐藏阶跃和有理边界、工作线程、预算、保存重开、同槽复用以及卸载前释放来源。DX12 日志确认原生视口呈现。旧版 1.25 的二进制探针在同一 Release 上通过 31 个流程步骤。[SDK 契约](../../sdk/mms/evaluation.md#126-附件局部动作快照) · DX9（本地证据 `build/accessory-motion-abi-20261120/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/accessory-motion-abi-20261120/verification-dx12.json`，未随本文发布） · 1.25 兼容（本地证据 `build/accessory-motion-abi-20261120/compatibility-1.25.json`，未随本文发布）

1.27 允许用同一场景修订的骨架帧计算冻结附件世界矩阵。免清单插件通过真实 .x 和带位移、旋转、非均匀缩放的双骨 PMX 验证骨骼绑定原点、刚性矩阵和隐藏外亲切换。DX9 和原生 DX12 普通定位正负帧，均与实时附件变换一致。两种渲染的验证还覆盖后台调用、错时与跨代拒绝、保存重开、对象移除后保留快照。旧附件 1.26 和相机 1.19 二进制继续通过普通启动回归。[SDK 契约](../../sdk/mms/evaluation.md#127-附件世界变换) · DX9（本地证据 `build/accessory-world-abi-20261120/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/accessory-world-abi-20261120/verification-dx12.json`，未随本文发布） · 旧附件（本地证据 `build/accessory-world-abi-20261120/compatibility-1.26.json`，未随本文发布） · 旧相机（本地证据 `build/accessory-world-abi-20261120/compatibility-camera-1.19.json`，未随本文发布）

1.28 开放附件正负帧登记键区间写回。真实 .x 与 PMX 工程的免清单插件覆盖跨零替换、正负帧插入、区间删除、选区保持、稳定外亲、错误原子性、普通撤销重做、保存重开和旧快照继续读取。已有正帧自由曲线在负帧写回与保存重开后继续生效。旧 1.27 DLL 在同一 Release 上通过附件世界矩阵回归。[SDK 契约](../../sdk/mms/evaluation.md#128-附件登记键区间写回) · DX9（本地证据 `build/accessory-range-abi-20261120/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/accessory-range-abi-20261120/verification-dx12.json`，未随本文发布） · 1.27 兼容（本地证据 `build/accessory-range-abi-20261120/compatibility-1.27.json`，未随本文发布）

定向 CTest、附件外亲历史和有符号删除事务回归通过。全量共同历史套件停在 Bullet 实际步进断言。独立运行同一物理模式测试时，已有基线二进制和本轮重链二进制均复现该断言。定向 CTest（本地证据 `build/accessory-range-abi-20261120/ctest.log`，未随本文发布） · 附件外亲（本地证据 `build/accessory-range-abi-20261120/history-regressions/accessory-parent.log`，未随本文发布） · 有符号删除（本地证据 `build/accessory-range-abi-20261120/history-regressions/signed-delete-admission.log`，未随本文发布） · 物理基线（本地证据 `build/accessory-range-abi-20261120/history-regressions/physics-baseline.log`，未随本文发布） · 当前物理测试（本地证据 `build/accessory-range-abi-20261120/history-regressions/physics-current.log`，未随本文发布）

1.29 开放进入负帧附件登记键的自由曲线、原生及旧版模式。普通启动的独立插件验证隐藏贝塞尔点与阶跃外亲、批量提交、撤销重做、保存重开、旧快照存续及损坏可选记录回退。定向测试覆盖替换骨骼后的 BIND 重映射、缺席附件后继续加载、模型移除和同槽复用。现有 1.28、1.23 与 1.25 插件通过新构建上的普通启动回归。[SDK 契约](../../sdk/mms/evaluation.md#129-负帧附件自由曲线写回) · DX9（本地证据 `build/accessory-curve-abi-20261120/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/accessory-curve-abi-20261120/verification-dx12.json`，未随本文发布） · 1.28 回归（本地证据 `build/accessory-curve-abi-20261120/compatibility-1.28.json`，未随本文发布） · 1.23 回归（本地证据 `build/accessory-curve-abi-20261120/compatibility-environment-1.23.json`，未随本文发布） · 1.25 回归（本地证据 `build/accessory-curve-abi-20261120/compatibility-environment-1.25.json`，未随本文发布）

1.30 开放附件非负自由曲线替换和移除。免清单插件通过普通启动加载真实 .x 和双骨 PMX，在负播放头写入十条可稀疏的通道及阶跃外亲。两种渲染模式各通过 14 步，覆盖隐藏点、无效 BIND 和后台写入拒绝、撤销重做、PMM 保存重开及旧来源存续。写回和移除均保留既有负帧记录的字节内容。无负帧登记时，负播放头上的附件保持有效零帧的姿态。PMM 原生登记镜像的不透明度沿用百分位截断编码。保存自由曲线时保留曲线中的原始精度。[SDK 契约](../../sdk/mms/evaluation.md#130-附件非负帧自由曲线写回) · DX9（本地证据 `build/accessory-positive-curve-abi-20261120/verified-dx9/accessory-positive-qpermrys/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/accessory-positive-curve-abi-20261120/verified-dx12/accessory-positive-68cff7mp/verification.json`，未随本文发布） · 定向 CTest（本地证据 `build/accessory-positive-curve-abi-20261120/ctest.log`，未随本文发布）

同一 Release 运行了旧 1.29 附件和 1.24 环境 DLL，分别通过 11 和 31 步。附件外亲历史的定向测试通过 6,516 项检查，覆盖负帧求值切换父级后遍历既有撤销重做。C11 与 C++17 构建核对了公开结构和 1.29 的二进制前缀，C++17 封装测试通过 1,048 项。1.29 附件回归（本地证据 `build/accessory-positive-curve-abi-20261120/verified-1.29/accessory-author-_tbkzytc/verification.json`，未随本文发布） · 1.24 环境回归（本地证据 `build/accessory-positive-curve-abi-20261120/verified-environment-1.24/positive-environment-curve-write-_paipri6/verification.json`，未随本文发布） · 外亲历史回归（本地证据 `build/positive-accessory-transaction-20261120/accessory-parent-regression.log`，未随本文发布） · C11／C++17 构建（本地证据 `build/accessory-positive-curve-sdk-20261120/build.log`，未随本文发布） · C++17 封装检查（本地证据 `build/accessory-positive-curve-sdk-20261120/verification.log`，未随本文发布）

1.31 开放附件末负帧到零帧区间的冻结描述及写回。作者、原生和旧版三种模式只影响两个登记端点之间。末键被后插的负帧键遮盖时，覆盖暂停并按原锚点保存。删除后来键后可恢复原区间。在原锚点重新登记附件也保留该覆盖。免清单插件通过真实 .x 与双骨 PMX，在 DX9 和原生 DX12 中各验收 23 步，覆盖隐藏贝塞尔、精确阶跃、普通时间轴、原生模式、撤销重做、休眠保存及损坏回退。两种渲染路径保存的五份 PMM 逐一一致。[SDK 契约](../../sdk/mms/evaluation.md#131-最后一个负帧键到零帧的附件曲线) · [PMM 格式](../reference/pmm-extensions.md#负数关键帧扩展记录) · DX9（本地证据 `build/accessory-tail-abi-20261120/verified-dx9/accessory-tail-672xts91/verification.json`，未随本文发布） · 原生 DX12（本地证据 `build/accessory-tail-abi-20261120/verified-dx12/accessory-tail-0abmu6hd/verification.json`，未随本文发布） · 定向 CTest（本地证据 `build/accessory-tail-abi-20261120/ctest.log`，未随本文发布）

PMM 定向测试覆盖休眠锚点的保存和恢复、同锚点重新登记、骨骼重映射、缺席附件和五类损坏回退。外亲历史测试覆盖隐藏目标删除、同槽复用和撤销重做。C11 和 C++17 核对 1.30 的 672 字节前缀及 1.31 追加的两个入口。同一 Release 用原 1.30 附件和 1.25 环境 DLL 分别通过 14 和 31 步。PMM 定向回归（本地证据 `build/accessory-tail-pmm-20261120/verification.log`，未随本文发布） · 外亲历史回归（本地证据 `build/accessory-tail-history-20261120/accessory-tail-parent-regression.log`，未随本文发布） · C11／C++17 布局（本地证据 `build/accessory-tail-sdk-20261120/build.log`，未随本文发布） · C++17 封装检查（本地证据 `build/accessory-tail-sdk-20261120/verification.log`，未随本文发布） · 1.30 附件回归（本地证据 `build/accessory-tail-abi-20261120/compatibility-1.30/accessory-positive-cv4kyjzx/verification.json`，未随本文发布） · 1.25 环境回归（本地证据 `build/accessory-tail-abi-20261120/compatibility-environment-1.25/environment-tail-curve-write-poa3p49z/verification.json`，未随本文发布）

真实双骨 PMX 通过普通启动验证了 1.17 外亲写回、隐藏阶跃、拒绝未知骨骼与过期模型代次、撤销重做和 PMM 重开。重开后模型和骨骼持久 ID 保留，对象代次更新，旧快照仍读到原代次。普通删除该模型后，负帧登记键和作者中的对应外亲均被解除，局部曲线和旧快照保持不变。定向回归另外验证同槽复用、保留其他外亲，以及共同历史的绑定参与者恢复原作者时字节相同。真实外亲验收（本地证据 `build/camera-curve-bind-abi-20261120/verification.json`，未随本文发布） · 移除与恢复回归（本地证据 `build/camera-curve-bind-abi-20261120/negative-camera-binding.log`，未随本文发布）

验收要求：按能力版本分拆；冻结输入与独立帧；不改变主播放头/历史；源删除后稳定；未实现明确UNSUPPORTED，不能把枚举当支持。

依赖：ABI-01。任务标识：ABI-06。

## 相关专题

- [SDEF 独立 CPU 数学上下文](../records/abi-sdef-private-context-2026-10-27.md)
- [公开同源材质数值 1.6](../records/abi-public-material-2026-10-27.md)
- [公开父级状态求值](../records/abi-parent-state-2026-10-27.md)
- [公开网格场景 1.5](../records/abi-public-mesh-2026-10-27.md)
- [公开骨架场景帧](../records/abi-public-scene-frame-2026-10-27.md)
- [公开骨架场景帧接入方案](../records/abi-public-scene-frame-plan-2026-10-27.md)
- [冻结显示与外部父级选择轨道](../records/abi-frozen-display-motion-2026-10-27.md)
- [冻结骨骼通道的公开求值服务](../records/abi-evaluation-service-2026-10-27.md)
- [同源拓扑与跨模型网格验证](../records/abi-mesh-scene-topology-2026-10-27.md)
- [场景 C++17 封装](../records/abi-scene-sdk-2026-10-24.md)
- [显示通道的公开求值服务](../records/abi-display-evaluation-service-2026-10-27.md)
- [独立 CPU 网格求值](../records/abi-mesh-evaluation-2026-10-27.md)
- [独立 CPU 表情求值](../records/abi-morph-evaluation-2026-10-27.md)
- [独立持有表情求值载荷](../records/abi-morph-definition-snapshot-2026-10-27.md)
- [独立持有骨架定义](../records/abi-bone-definition-snapshot-2026-10-27.md)
- [独立材质场景结果](../records/abi-material-scene-2026-10-27.md)
- [独立网格场景来源](../records/abi-mesh-scene-2026-10-27.md)
- [独立网格定义快照](../records/abi-mesh-definition-snapshot-2026-10-27.md)
- [独立骨架尺度计算](../records/abi-private-bone-scale-2026-10-27.md)
- [独立骨架工作区装配方案](../records/abi-owned-bone-workspace-plan-2026-10-27.md)
- [独立骨架帧求值](../records/abi-owned-bone-evaluation-2026-10-27.md)
- [独立骨架求解上下文](../records/abi-bone-transform-context-2026-10-27.md)
- [离散采样的精确帧边界与真实 IK 轨道验收](../records/abi-display-rational-boundaries-2026-10-27.md)
- [网格场景时间与真实文件验证](../records/abi-mesh-scene-host-2026-10-27.md)
- [表情通道的公开求值服务](../records/abi-morph-evaluation-service-2026-10-27.md)
- [跨模型骨架场景求值](../records/abi-bone-scene-evaluation-2026-10-27.md)
- [骨架场景 SDK 与能力边界](../records/abi-scene-sdk-2026-10-27.md)
- [骨架场景精确时间](../records/abi-scene-exact-time-2026-10-27.md)

## 实现与验收依据

以下保留原总览中的实现、失败和限制记录；其中日期、版本和“当前”均属于原记录上下文，不能替代上方的当前推进范围。旧执行方式与任务指令不适用于本轮工作。

2026-10-27 更新：`mms.scene.evaluate` 1.6 增加同源材质数值及稳定身份，提供 C 与 C++ 接口；真实 PMX/PMD 插件及双配置验证见[材质记录](../records/abi-public-material-2026-10-27.md)。纹理采样、最终渲染及物理仍未实现。

2026-10-27 更新：`mms.scene.evaluate` 1.5 已公开同源网格和 CPU 变形顶点，并提供 C++ 封装；拓扑需保留来源句柄。真实三模型插件、双配置契约与生命周期验证见[本批记录](../records/abi-public-mesh-2026-10-27.md)。它尚不提供独立物理、最终材质、纹理或多视口渲染。

[2026-10-27 独立网格定义](../records/abi-mesh-definition-snapshot-2026-10-27.md)：内部快照冻结 PMX/PMD 绑定顶点、活动权重、UV 和材质分段，源删除后可并发读取。专项 805 项、骨架和表情回归及真实 PMX/PMD 宿主通过；QDEF/未知权重明确拒绝。独立蒙皮与公开几何帧仍待实现，后续阴影同步暂缓，正式 release 未覆盖。

[2026-10-27 公开骨架场景帧](../records/abi-public-scene-frame-2026-10-27.md)：`mms.scene.evaluate` 1.4 可冻结全部模型及 BIND 身份，并在后台发布独立骨架帧；与旧通道共享句柄、额度和停止保护。双配置场景专项各 617 项、DLL 生命周期各 602 项及 ABI 回归通过，真实三模型身份、目标动作、精确时间、并发和 PMM 生命周期通过。蒙皮、历史物理、独立视口及便利封装仍待实现；正式 release 未覆盖，后续阴影同步暂缓。

[2026-10-27 骨架场景精确时间](../records/abi-scene-exact-time-2026-10-27.md)：独立骨架求值区分连续插值与精确离散键，修复分数时间舍入导致外亲、IK 等状态提前切换。两配置时间专项各 410,948 项通过；骨架场景、运动及真实 PMX/PMD/三模型回归通过。公开场景帧仍待实现，接入和验收要求见[方案](../records/abi-public-scene-frame-plan-2026-10-27.md)。正式 release 未覆盖，后续阴影同步暂缓。

[2026-10-27 公开父级状态](../records/abi-parent-state-2026-10-27.md)：`mms.scene.evaluate` 1.3 追加继承、地面和模型目标三种状态，修复地面及未来地面键捕获失败。新旧接口共用来源、额度和生命周期；旧入口遇地面明确拒绝且保留输出。双配置专项各 300 项、DLL 生命周期各 585 项、旧通道和 ABI 回归通过，真实 PMX/PMM 的状态、身份及跨删除读取通过。公开帧、蒙皮、物理和多视口仍待实现；main 无新提交，后续阴影暂缓，正式 release 未覆盖。

[2026-10-27 跨模型骨架场景](../records/abi-bone-scene-evaluation-2026-10-27.md)：`BoneSceneSource` 捕获完整目标动作与宿主对象身份，按原计算顺序完成全场两轮求值，支持真实工作区之间的传递、循环和自引用。专项 10,377 项、单模型回归 10,043 项、真实三模型及 PMX/PMD 生命周期验证通过，两产品构建通过。公开帧、蒙皮、物理和多视口仍待实现；审查发现公开 1.2 通道的地面父级表达缺口，已单列待修。main 无新提交，后续阴影同步暂缓，正式 release 未覆盖。

[2026-10-27 独立骨架帧](../records/abi-owned-bone-evaluation-2026-10-27.md)：`BoneEvaluationSource` 同次捕获五类数据，在自有工作区执行局部动作、表情、两轮层级与 IK、完整尺度，返回拥有独立寿命的内部帧。专项 10,043 项、采样 10,204 项、表情 873 项和姿态准备 385 项通过，真实 PMX/PMD 的原生对照、PMM 重载、删除及槽位复用通过，两产品构建通过。跨模型场景调度、公开帧、蒙皮、物理和多视口仍待实现。main 阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 独立骨架尺度计算](../records/abi-private-bone-scale-2026-10-27.md)：内部 `BuildTransformsPrivate` 与原入口共用完整矩阵和父链算法，只消费显式输入，不读取宿主注册表或当前矩阵。专项 198 项、原生尺度与 PMM/VMD、物理尺度及 10,204 项采样回归通过，两产品构建通过。补充工作区装配和分阶段外部依赖方案；完整场景帧仍待实现。main 阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 独立骨架求解上下文](../records/abi-bone-transform-context-2026-10-27.md)：内部 `BoneTransformContext` 独立持有 CPU 数学函数，私有工作区复用原五阶段，隔离全局数学表、尺度缓存和诊断。双配置专项及重构前源码对照各 2,777 项通过；寿命、故障、并发、诊断与既有回归通过，两产品构建通过。尚未装配完整场景帧或新增公共 ABI；main 阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 独立 CPU 表情求值](../records/abi-morph-evaluation-2026-10-27.md)：内部 `MorphEvaluationFrame` 将冻结定义与直接权重计算为稀疏位置、五族 UV、骨骼偏移和材质结果，保留原生组贡献、四元数和加乘顺序。专项 873 项含真实原生逐位对照；定义 1,466 项、权重 922 项、原生运行及真实 PMX/PMD 关键帧到结果的后台生命周期验证通过，两产品构建通过。尚未接入公开场景帧，不包含 IK、蒙皮或最终渲染；main 阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 独立表情求值载荷](../records/abi-morph-definition-snapshot-2026-10-27.md)：内部 `MorphDefinitionSnapshot` 持有 PMD 顶点和 PMX 0–8 类表情载荷，以及顶点、UV、材质恢复基准。专项 1,466 项、表情权重 922 项、骨架 372 项及真实 PMX/PMD 删除重载验证通过，两产品构建通过。未生成最终形变或新增公共 ABI；翻转、冲量表情仍缺加载和求值实现，捕获明确拒绝。main 阴影同步暂缓，正式 release 未覆盖。

[2026-10-27 独立骨架定义](../records/abi-bone-definition-snapshot-2026-10-27.md)：内部 `BoneDefinitionSnapshot` 深拷贝骨架、PMX 原链与运行 IK 链、selector 映射，保留顺序及类型语义，源销毁后并发读取。专项 372 项、骨骼动作 973 项、显示轨道 4,426 项、真实 PMX/PMD 及 PMM 生命周期通过，两产品构建通过。审查发现的 PMD 未启用字段过严校验已用失败反例修复。尚未生成或公开完整姿态，main 阴影同步暂缓，正式 release 未覆盖。

[2026-10-27 公开显示通道求值](../records/abi-display-evaluation-service-2026-10-27.md)：`mms.scene.evaluate` 1.2 追加显示状态、IK 开关及外部父级选择采样，保留旧函数前缀，共用原身份、额度和停止保护。父级身份在捕获时固定，目标删除及槽位复用不改变旧源。双配置显示专项各 1,860 项、DLL 生命周期各 496 项及既有回归通过，两产品构建通过。真实 PMX/PMM 宿主验证可见状态及父级寿命；真实含 IK 链模型验收、完整 IK/世界姿态和物理仍待完成。main 无新提交，阴影同步暂缓，正式 release 未覆盖。

[2026-10-27 公开表情通道求值](../records/abi-morph-evaluation-service-2026-10-27.md)：`mms.scene.evaluate` 1.1 支持骨骼、表情或组合捕获，共用原身份、额度及源租约；1.0 布局与骨骼创建语义保持不变。双配置存储各 4,036 项、通道各 1,706 项、真实 DLL 生命周期各 289 项和 ABI 44,806／44,818 项通过，两产品构建通过。真实 PMX/PMM 宿主验证通道隔离、后台权重读取、删除及重载寿命；不改变播放头及编辑状态。表情形变、显示、层级/IK/物理及完整多视口仍待实现。main 无新提交，阴影同步暂缓，正式 release 未覆盖。

[2026-10-27 公开冻结通道求值](../records/abi-evaluation-service-2026-10-27.md)：`mms.scene.evaluate` 1.0 接入生产插件运行时，提供稳定身份、独立源租约、CPU 后台采样及额度和卸载保护。双配置存储各 4,034 项、真实 DLL 生命周期各 160 项，ABI 回归 44,818／44,806 项和两产品构建通过；真实 PMX 宿主验证旧源跨编辑、删除及工程重载仍保持数据。仅局部已注册骨骼通道，完整场景帧、层级/IK/物理和多视口仍待实现；原始兼容产品未开放该服务。main 新阴影继续暂缓，正式 release 未覆盖。

[2026-10-27 骨架场景 SDK](../records/abi-scene-sdk-2026-10-27.md)：新增 C++17 来源与帧封装，沿用原 C ABI、身份、额度与句柄；显式释放失败可重试。未实现的翻转及冲量表情现在明确拒绝。双配置 SDK 各 463 项、场景契约各 617 项、真实 PMX/PMD 拒绝与三模型 SDK 宿主通过。PMX 2.1/QDEF、蒙皮和视口仍待实现；正式 release 未覆盖，后续阴影同步暂缓。

[2026-10-27 离散帧边界及真实 IK 轨道验收](../records/abi-display-rational-boundaries-2026-10-27.md)：修复有理时间浮点舍入导致显示、IK 开关及外亲提前换键的问题，连续骨骼和表情采样不变。先在旧实现复现失败，修复后双配置显示各 2,042 项及存储、通道、DLL 生命周期回归通过。真实含 IK 链 PMX 的身份、字节、局部父级及跨删除读取通过，两产品构建通过。完整 IK/世界姿态仍待实现，main 阴影同步暂缓，正式 release 未覆盖。

[2026-10-27 冻结显示及外部父级选择](../records/abi-frozen-display-motion-2026-10-27.md)：内部 `DisplayMotionSnapshot` 深拷贝显示字节、IK 开关、骨骼映射和外部父级连续窗口，源销毁后可并发无分配采样。专项 4,426 项、显示编辑回归 4,825 项、骨骼 973 项、表情 922 项及真实 PMX/PMM 生命周期验证通过，两产品构建通过。该内部快照批次尚未公开显示 C ABI；后续 1.2 服务见上条。IK/世界姿态仍待实现；main 无新提交，阴影同步暂缓，正式 release 未覆盖。
### FK 旋转驱动 IK 极向量

完整配置的宿主和独立骨骼求值共用此选项。通过“帮助 → 设置 → 视口与编辑 → 用 FK 旋转控制 IK 极向量”显式启用。没有设置时使用原 CCD。启用后，未命名的多节链可由根部或中间 FK 骨旋转驱动弯曲方向。单段直连链没有中间弯点。物理接管、关节限位及退化姿势的处理沿用求解器的约束。数值回归和设置窗口回归分别见 `build/modern/ik-pole-16d88c03b64641698c6a63ae00c9bba7/numeric.log` 与 `build/modern/ik-opt-in-3ohm82np/result.log`。
