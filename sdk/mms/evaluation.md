# 冻结动作与骨架场景求值

`mms.scene.evaluate` 提供相机、骨骼和表情登记键快照及有符号区间写回、通道采样、独立骨架场景帧、同源网格和材质读取。插件在 UI 线程通过 `MmsHostV1::queryService` 查询并缓存函数表。[C 接口表](include/mms/evaluation.h)

完整配置的生产插件运行时开放此服务。当前 SDK 只有一张 `MmsEvaluationApiV1` 表，查询 `mms.scene.evaluate` 时传入 `major = 1`、`minor = 0` 和 `sizeof(MmsEvaluationApiV1)`，清单使用 `minMinor: 0`。下文保留的其他次版本号是历史开发阶段标记，不能作为查询参数。旧的函数表前缀和降级查询已移除。

骨骼、表情和显示这三个基本通道合计占低三位。完整工厂还会发布其他能力，插件须按位检查需要的标志。1.26 的能力查询另有 `MMS_EVALUATION_CAP_ACCESSORY_MOTION`，对应专用创建函数 `createAccessoryMotionSource`。1.27 增加 `MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM`，1.28 增加 `MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE`，1.29 增加 `MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE`，1.30 增加 `MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE`，1.31 增加 `MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE`，1.32 增加 `MMS_EVALUATION_CAP_IMPULSE_INPUTS`。`MMD_ORIGINAL_PROFILE` 配置的 `CreateEvaluationStore` 工厂返回空对象，未开放此服务。插件以服务查询和相应能力函数的结果判断功能可用性。

## 求值范围

一次 `createSource` 冻结一个模型的已注册骨骼通道，包括原生关键帧及其插值、MMS 自由曲线、尺度关键帧及其插值。未注册的当前编辑姿态不属于采样内容。创建和采样均不移动播放头，不覆盖编辑姿态，不推进物理，也不写入工程或撤销历史。

`sampleBone` 返回层级变换之前的局部通道，尚未叠加 IK、表情、动作层或物理。1.4 场景帧另行求值模型骨架。相机登记键使用 1.13 的专用快照入口。

1.1 的 `createSourceChannels` 可选择骨骼通道、表情权重，或同时选择两者。表情结果是已注册的直接权重，包括原生关键帧与 MMS 自由曲线。结果保留负数和超过 `1` 的有限权重，不夹取到 `[0, 1]`。该表情权重采样入口不展开 group 或 flip，也不计算顶点、骨骼、UV、材质或其他表情形变；1.4 骨架场景帧会另行合成骨骼表情。当前未注册的表情编辑值不参与采样。本次扩展不改变 VMD 格式、插值协议或标记策略。

快照持有采样所需的数据。源模型后续修改、删除或工程切换都不改变既有快照。获取新动作需要再次调用创建入口。

1.2 的显示通道捕获模型可见状态、各 IK 链的开关及外部父级选择。采样只返回注册数据，不执行 IK，不应用外部父级变换，也不冻结目标模型的动作。

## 查询与创建参数

服务名称为 `mms.scene.evaluate`。Windows x64 下的查询约定如下。

| 查询版本 | 输出表 | 字节数 | 返回头 |
| --- | --- | --- | --- |
| `1, 0` | `MmsEvaluationApiV1` | 848 | `size = 848, major = 1, minor = 0` |

`context` 属于当前插件实例，调用时原样传给表内函数。缓冲区小于整表时返回 `MMS_E_ARGUMENT`。主版本或次版本不符时返回 `MMS_E_VERSION`。失败保留输出，成功写入完整的 1.0 表。按 `getCapabilities`、专用能力函数和 `queryData` 对具体来源的探测结果判断可用操作。

清单声明 `capabilities: ["scene.evaluate"]`。必需服务在 `requiresServices` 中填写 `{"id":"mms.scene.evaluate","major":1,"minMinor":0}`。其他字段见 [SDK 入门](README.md)。可选服务查询失败后关闭对应功能。

## 异步多时间姿态

Windows 完整档在同一张 [1.0 表](include/mms/evaluation.h)中提供 `sampleCapabilities`、`requestSamples`、`querySamples`、`readSample`、`cancelSamples` 和 `releaseSamples`。调用方与宿主一起重新编译。800 字节的旧表会被拒绝。

1. 在主线程创建场景来源。如需过去的负时间，用 `createSignedSceneSource` 和 `MMS_EVALUATION_SIGNED_SCENE_SKELETON`。用 `describeSceneSource` 记录 `captureId` 和 `hostRevision`。用该来源的 `sceneModelAt`、`sceneBoneAt` 解析模型与骨骼身份。槽号不能代替来源内的模型序号。
2. 查询 `sampleCapabilities`。当前请求组合为 `MMS_EVALUATION_SCENE_SKELETON`、`MMS_SAMPLE_STAGE_ANIMATION`、`MMS_SAMPLE_NO_PHYSICS`。工作线程完整求值场景依赖，插件在读取结果时筛选骨骼。缓存、烘焙和独立物理请求返回 `MMS_E_UNSUPPORTED`。
3. 填写 `MmsSampleRequestV1`。将 `expectedSourceRevision` 设为上述 `hostRevision`，`requestId` 设为调用方的非零代次，`flags` 清零。`times` 是非空的 `MmsSampleTimeV1` 数组，`stride` 等于记录大小，`recordVersion` 为 1。每条记录带完整 1.0 头、请求内唯一的非零 `sampleId` 和以秒计的 `MmsTime`。分母为零、编号重复或格式错误会拒绝整个请求。来源修订不符返回 `MMS_E_STALE`。
4. `requestSamples` 在返回前复制全部记录并保留来源，成功后调用方可以释放原始来源句柄。相同的规约有理时间只求值一次。普通来源的负时间和超出求值范围的时间返回逐项 `MMS_E_ARGUMENT`。不改变主播放头、编辑姿态或物理世界。
5. 按需轮询 `querySamples`。只有 `[0, completed)` 内的项已经完成，`succeeded` 是成功项数。状态 `MMS_SAMPLE_COMPLETE` 允许部分失败。按输入序号调用 `readSample`，尚未完成时返回 `MMS_E_NOT_READY`，已取消时返回 `MMS_E_CANCELLED`。调用成功后还须检查 `MmsSampleResultV1.status`。失败项的 `frame` 为零，成功项每次读取获得独立帧句柄。使用 `readBonePose` 取得世界关节位置 `jointPosition`，最后逐个用 `release` 释放帧。
6. 播放头、选择或配置改变时递增调用方代次。显示前同时核对当前来源、`requestId` 和目标身份。旧作业可以直接 `releaseSamples`，也可先 `cancelSamples` 后查询取消状态，最后仍需 `releaseSamples`。释放作业后，其句柄立即失效。已读出的帧仍由调用方独立持有。插件停止时，宿主拒绝新读写并取消未完成的作业，已交付的帧和原始来源仍需释放。

| 限制 | 处理 |
| --- | --- |
| 每个请求最多 64 个时间，每客户 4 个作业，每个求值存储 32 个作业 | 超样本数返回 `MMS_E_MEMORY`，满队列返回 `MMS_E_BUSY`。已完成但未释放的作业计入名额。工作线程按请求入队顺序串行求值，在每个样本边界检查取消。 |
| `maximumBytes` | 零使用 128 MiB 上限。按唯一帧累计实际保留量，单帧仍受 64 MiB 限额。重复时间共享帧内容，保留独立的样本编号。 |
| `maxWorkspaceBytes` | 零使用 128 MiB 的单次求值工作区上限。超出能力上限的输入被拒绝。实际工作区或保留量不足返回逐项错误，继续处理其余时间。 |
| 来源、作业元数据、帧与公共租约 | 共享原有客户与宿主预算。已发布的帧可多次读取，公共句柄不足时 `readSample` 返回 `MMS_E_BUSY`，释放其他句柄后可重试。 |

### C++17 示例

将 `EvaluationSampleJob` 保存在插件的预览状态里。以下示例假设 `source` 已冻结，`generation` 为当前非零请求代次。提交成功后，调用方可立即复用时间数组。

```cpp
using namespace mms::sdk;
MmsResult SubmitPreview(const EvaluationSceneSource& source, std::uint64_t generation,
                        EvaluationSampleJob& job) {
    const MmsSampleTimeV1 times[] = {
        {{sizeof(MmsSampleTimeV1), 1, 0}, 101, {1, 30}},
        {{sizeof(MmsSampleTimeV1), 1, 0}, 102, {1, 60}}
    };
    return source.RequestSamples(times, 2, generation, job);
}
```

在后续更新中读取已完成的项。不要在界面线程等待。下面仅示范读取一项，调用方应保存已消费的位置，每次成功读取后递增。若当前代次或捕获身份不再匹配，释放旧作业。

```cpp
MmsResult ReadPreview(const EvaluationSampleJob& job, std::uint64_t generation,
                      std::uint64_t captureId, std::uint32_t index,
                      EvaluationSampleResult& row) {
    MmsSampleJobInfoV1 info{};
    const auto status = job.Query(info);
    if (status != MMS_OK) return status;
    if (info.requestId != generation || info.captureId != captureId) return MMS_E_STALE;
    if (info.state == MMS_SAMPLE_CANCELLED) return MMS_E_CANCELLED;
    if (index >= info.count) return MMS_E_ARGUMENT;
    if (index >= info.completed) return MMS_E_NOT_READY;
    return job.Read(index, row);
}
```

每次读取使用空的 `EvaluationSampleResult`。函数返回 `MMS_OK` 后仍需检查 `row.status`，只有成功项才持有 `row.frame`。作业和帧均可移动，析构时各自释放。`job.Cancel()` 之后仍需释放作业。

## 非负帧骨骼自由曲线

面板可以按骨骼查询实际参与求值的九条独立曲线，无需选中该骨骼或切换曲线编辑器。使用[查询结构](include/mms/bone_motion_curve.h)和现有的 `mms.scene.evaluate` 1.0 表。

编辑已有独立轴上的单个手柄时，保留同一份来源交给[骨骼曲线编辑服务](bone-curve-edit.md)。重新捕获后，旧页的序号和预览结果不能直接套用到新来源。

| 要读的内容 | 来源与索引 |
| --- | --- |
| 非负帧独立曲线和旋转模式 | `createSource` 或包含 `MMS_EVALUATION_CAP_BONE_CHANNELS` 的 `createSourceChannels`。使用 `boneAt` 的骨骼序号 |
| 原生登记键、物理标志和负帧数值覆盖 | `createBoneMotionSource`。按 `boneMotionTrackAt` 获取轨道，再按登记键索引读取 |

在 UI 线程用模型的 `MmsObjectRef` 创建采样来源。引用可从 BIND 场景或 `describeBoneMotion` 获取。把查询与 `sampleBone` 放在同一采样来源上，两者共用冻结时已重整的曲线。不同来源用模型身份、代次和骨骼 ID 对照。切换工程后重新捕获。原生登记键的摘要并不包含独立曲线或旋转模式。

| `queryData` 数据名 | 1.0 缓冲区和读取规则 |
| --- | --- |
| `MMS_EVALUATION_DATA_BONE_CURVES` | `MmsBoneCurveInfoV1`，64 字节。返回骨骼 ID、标志及每条轴的键数。原生轨道成功返回零标志及零计数。存在独立曲线时设置 `MMS_BONE_CURVE_AUTHORED`，每条轴从帧零开始 |
| `MMS_EVALUATION_DATA_BONE_CURVE_KEYS` | `MmsBoneCurvePageV1`，1832 字节。预填 `bone`、`axis` 和轴内 `firstKey`。返回 `totalKeys` 和本次 `keyCount`，至多 32 个 56 字节的 `MmsBoneCurveKeyV1`。末尾允许读空页，越过末尾返回 `MMS_E_ARGUMENT` |

数据名长度不含结尾零字节。两者都要求 `h = {sizeof(result), 1, 0}`。`NULL, 0` 探测当前骨骼是否支持该查询。无独立曲线时键页探测和读取返回 `MMS_E_UNSUPPORTED`。空骨骼 ID 或轴越界返回 `MMS_E_ARGUMENT`，骨骼 ID 与序号不符返回 `MMS_E_STALE`。错误来源类型返回 `MMS_E_UNSUPPORTED`，无效句柄或骨骼序号返回 `MMS_E_NOT_FOUND`。失败时保留输出。

[C++17 封装](include/mms/cpp/bone_motion_curve.hpp)借用现有来源。后台任务需要独立寿命时先 `retain`，任务结束释放，停用前等待任务结束。下例读取指定轴的第一页，继续读取时以 `page.firstKey + page.keyCount` 作为下一页起点，直到等于 `page.totalKeys`。

```cpp
#include <mms/cpp/bone_motion_curve.hpp>

MmsResult first_bone_curve_page(const MmsEvaluationApiV1& api, MmsHandle source,
                                uint32_t index, uint32_t axis, MmsBoneCurvePageV1& page) {
    MmsBoneCurveInfoV1 info{};
    const auto result = mms::sdk::ReadBoneCurveInfo(api, source, index, info);
    if (result != MMS_OK) return result;
    if (!(info.flags & MMS_BONE_CURVE_AUTHORED)) return MMS_E_UNSUPPORTED;
    return mms::sdk::ReadBoneCurvePage(api, source, index, info.bone, axis, 0, page);
}
```

轴 0 至 2 是平移 XYZ，3 至 5 是欧拉角 XYZ，6 至 8 是缩放矩阵各行的目标长度。欧拉角单位为度，保留超过一圈的数值，按 Y、X、Z 顺序组合。尺度求值沿原生矩阵行方向缩放，不能用三个长度替换整个尺度矩阵。

`MMS_BONE_CURVE_QUATERNION` 表示旋转插值采用四元数。先在三条旋转轴的键帧并集中定位相邻时刻，再在两端分别求欧拉角、转成四元数并沿短弧插值。平移和缩放的独立键不会切分旋转区间。未设置此位时，按时刻分别求三条欧拉曲线。带外亲选择器或派生骨骼的曲线仍可读，局部 `sampleBone` 保持原有限制，需要完整姿态时使用骨架场景帧。

区间模式取目标键的 `interpolation`，沿用求值服务的 Linear=0、Step=1、Bezier=2。`(flags & MMS_BONE_CURVE_DISCRETE_MASK) >> MMS_BONE_CURVE_DISCRETE_SHIFT` 的各位对应九条轴，离散轴在两键之间保持前值。`tangent` 区分自由、对齐、水平、线性及自动。斜率按每帧计，权重为区间比例。读回保留两侧的双精度原值，包括自动切线。绘制时不要重新计算自动切线。

## 负帧骨骼数值覆盖

[查询结构](include/mms/bone_motion_curve.h)复用 `queryData`，只读同一骨骼动作快照。插件可在后台枚举，无需移动播放头、改变选区或激活编辑器。

1. 在 UI 线程调用 `createBoneMotionSource`。用 `describeBoneMotion` 核对模型身份和代次，再用 `boneMotionTrackAt` 核对骨骼 ID。
2. 按轨道范围分批 `readBoneMotionKeys`。对负帧目标键，以 `track.firstKey + 轨道内序号` 作为 `objectIndex`。索引只在该冻结来源内有效。
3. `dataId` 使用 `MMS_EVALUATION_DATA_SIGNED_BONE_VALUES`，长度不含结尾零字节。传 `NULL, 0` 探测该行是否可查询。读值时传 208 字节的 `MmsSignedBoneValuesV1`，预填 `h = {sizeof(result), 1, 0}`。失败不改输出。使用 [C++17 封装](include/mms/cpp/bone_motion_curve.hpp)时调用 `mms::sdk::ReadSignedBoneValues(source, keyIndex, result)`。
4. `bone`、`keyIndex` 和 `frame` 对应当前登记键。`storedAxes` 的第 0、1、2 位分别代表 X、Y、Z，`activeAxes` 标出当前求值实际使用的子集。无覆盖时查询成功且两者为零。只用生效轴绘制实际曲线。休眠轴保留自己的起止帧和端值，不能套用到新的相邻区间。未保存的轴字段全零。
5. 对每条保存的轴，令 `dt = double(lastFrame) - firstFrame`。出柄为 `(firstFrame + dt*outWeight, startValue + dt*outWeight*outSlope)`，入柄为 `(lastFrame - dt*inWeight, endValue - dt*inWeight*inSlope)`。权重为区间比例，斜率为每帧的平移量。只在开放区间应用覆盖，精确端点沿用登记值。
6. 非负键、完整独立曲线、其他来源类型或未知数据名返回 `MMS_E_UNSUPPORTED`。索引越界、外部或已释放的句柄返回 `MMS_E_NOT_FOUND`。输出尺寸不符返回 `MMS_E_ARGUMENT`，头版本不符返回 `MMS_E_VERSION`。停用前结束后台读取并释放来源。

登记键中的原生插值与数值覆盖可以同时存在。`registeredKeyDigest` 不含独立数值轴，摘要相同也要在新来源中重新查询。`MmsSignedBoneValuesV1` 不能作为范围写入记录。修改当前选区的手柄走[数值预览和提交](ui-curve-parameters.md#负帧数值手柄)。

## 1.35 冻结附件网格帧

检查 `MMS_EVALUATION_CAP_ACCESSORY_MESH`。在 UI 线程以 `mms.scene` 返回的附件身份调用 `createAccessoryMeshSource`，捕获原始附件几何、已登记动作、外亲和当前网格缓存绑定。来源也可用于 1.26 的动作读取和 1.27 的变换采样。已取得的来源和帧随句柄生命周期保留，切换工程或移除对象后仍可读取。

`sampleAccessoryMesh` 可在工作线程以有符号有理秒数生成附件网格帧。存在外亲时传入同代、同修订且时间相同的 `sceneFrame`，时间以约分后的分数比较。附带的 `placement` 沿用 1.27 的行向量矩阵和缩放约定。`MMS_ACCESSORY_MESH_VISIBLE` 表示该时刻附件可见且含有三角形。

`describeAccessoryMeshFrame` 返回冻结的顶点、索引和材质段数量。三个批量读取入口每次最多 4096 行。顶点使用左手附件局部坐标，附加 UV 填零，材质段按原附件材质编号排列。支持原始网格、导入的 Alembic、动态 FBX 和有区间的原生附件缓存。世界空间缓存点在采样时用附件矩阵转换回局部空间，要求矩阵可逆。拓扑可随时间变化，区间外恢复原网格。

问询源和网格帧的 `maxRetainedBytes` 分别限制保留量，零使用服务上限。失败保留输出，含有旧效果层的缓存返回 `MMS_E_UNSUPPORTED`。插件通过基础表的 `retain` 和 `release` 管理来源与帧。

## 1.34 跨模型有符号骨骼区间登记

检查 `MMS_EVALUATION_CAP_SIGNED_BONE_MOTION_BATCH`，用 `replaceSignedBoneMotionBatch` 提交 `MmsBoneMotionBatchV1`。快照归属、输入寿命、轨道顺序和整批额度沿用 1.33。每个模型可以独立选择纯负帧、跨零或非负区间。跨零或从零开始的区间要求每条目标轨道提交零帧键。纯负帧区间以已有零帧键作为右端基准。负键支持 [1.10 的原生或线性插值及物理字段](#110-有符号骨骼动作区间写回)。

宿主一次准备负帧作者数据、非负登记键和当前播放位置所需的姿态。提交、撤销和重做同时更新全部目标模型，原生键及负帧作者数据随 PMM 保存。坏键、过期来源和预算不足在发布前拒绝整批。1.33 的 `replaceBoneMotionBatch` 继续接受非负区间。显式事务使用 [`mms.edit` 1.4](edit.md#14-跨模型有符号骨骼事务暂存)。

## 1.33 跨模型骨骼区间登记

`replaceBoneMotionBatch` 使用 `MmsBoneMotionBatchV1` 提交多个模型的登记区间。检查 `MMS_EVALUATION_CAP_BONE_MOTION_BATCH`。`models` 填写 `MmsBoneMotionBatchModelV1` 的布局大小和 `recordVersion = 1`。每行包含调用方所有的骨骼动作快照句柄及该模型的非负区间。模型通过快照的对象身份和代次解析，可以在相机模式调用。当前选中的模型与播放头位置保留。

区间、控制点、帧零及选区规则沿用 1.9。每个模型最多一行，总计最多 128 个模型、65,536 条轨道和 65,536 个键。各行可以使用不同的首尾帧。宿主在写入前检查全部快照及键，并一次发布各模型的关键帧和场景最大登记帧。准备失败时所有模型保持原状。成功写入进入一条宿主撤销记录，并随 PMM 保存。无变化的请求成功返回，保留历史。

输入数组只在调用期间借用。调用必须在宿主 UI 线程的场景空闲点执行。区间可直接使用 [物理烘焙骨骼键](physics-simulation.md#15-读取可登记的刚体烘焙骨骼键)。需要与插件的其他参与者共用显式事务时，查询 [`mms.edit` 1.3](edit.md#13-跨模型骨骼事务暂存)。

## 1.32 冻结冲量表情输入

检查 `MMS_EVALUATION_CAP_IMPULSE_INPUTS`。使用本插件拥有的骨架、网格或材质场景帧句柄，并按 `frameModelAt` 的模型编号调用 `frameImpulseCount` 和 `frameImpulseAt`。这两个入口可在工作线程读取，失败保留输出。无有效指令的模型返回数量零。

每条指令包含 PMX 模型内刚体编号、原始线冲量及角冲量、有效权重和标记。顺序与本体播放的同一模型一致。按表情顺序处理直接输入、应用翻转后的权重，并按组的条目顺序展开一层。零权重和未绑定项跳过，重复刚体的指令保持原顺序。数值保留有限的负权重和超过 1 的权重。

`MMS_EVALUATION_IMPULSE_LOCAL` 要求求解器以应用时的刚体朝向旋转加权冲量。`MMS_EVALUATION_IMPULSE_RESET` 清除刚体线速度、角速度、力和力矩累加项。消费方在同一物理子步中按原顺序处理，按实际参与情况跳过静态、运动学或停用刚体。场景帧仍然返回物理前的骨骼及几何结果。读取这些输入不会推进仿真或改变播放头。指令数据计入场景帧及工作区额度。

## 1.31 最后一个负帧键到零帧的附件曲线

插件检查 `MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE`。`describeAccessoryTail` 返回冻结来源的末负帧号与该区间的有效插值模式。没有负帧登记时，描述返回零帧与旧版模式。工作线程可使用已持有的来源读取此信息。

- 在空闲相机模式的 UI 线程调用 `replaceAccessoryTailCurves`，使用本插件捕获的当前附件来源。模式及端点由宿主校验，已变更的轨道要求重新捕获。成功的曲线替换或清除进入普通撤销重做，并随 PMM 保存。
- 作者模式 `MMS_ACCESSORY_CURVE_AUTHORED` 复用 1.29 的十条标量通道和阶跃外亲序列，各自从末负帧开始并在零帧结束。标量点和外亲点合计最多 65,536 个。外亲使用场景中的模型代次和骨骼 BIND ID。
- 原生模式 `MMS_ACCESSORY_CURVE_NATIVE` 选择附件原生插值。旧版模式 `MMS_ACCESSORY_CURVE_LEGACY` 清除区间覆盖。两种模式使用两个有类型的空跨度。无负帧登记时，原生和作者模式返回 `MMS_E_NOT_FOUND`。
- 区间覆盖仅对两个端点之间生效。精确端点仍沿用各自轨道的登记采样，已有登记键和相邻自由曲线继续独立保存。覆盖跟随提交时的末负帧登记键。插入更晚的负帧键时，原绑定暂时停用。锚点帧号保持原样时，暂时停用的覆盖也随 PMM 保存。重开后撤除更晚的负帧键，原绑定可再次生效。移动锚点不会平移曲线。
- 冻结来源始终返回捕获时的状态。C++17 插件可通过 `EvaluationAccessoryMotionServices::QueryTail` 协商，并调用 `EvaluationAccessoryMotionSource::DescribeTail` 与 `ReplaceTailCurves`。

## 1.30 附件非负帧自由曲线写回

插件从 `mms.scene.evaluate` 1.30 查询 `MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE`，并以当前附件来源调用 `replacePositiveAccessoryMotionCurves`。写回在空闲相机模式的 UI 线程执行。十条标量通道沿用 1.29 的顺序和单位，外亲使用阶跃的模型代次及骨骼 BIND ID。每条标量通道和外亲序列均从零帧开始，可以各自结束于不同帧。合计最多 65,536 个点。所有帧点的并集写入原生登记镜像。

`MMS_ACCESSORY_POSITIVE_CURVE_REMOVE` 使用两段空的有类型跨度，清除自由曲线覆盖并保留当前原生登记镜像。替换和移除共用普通撤销重做及 PMM 保存。已有负帧登记与自由曲线保持原样。末负帧到零帧的原生与旧版插值采用原生零帧数据。该区间的独立覆盖见 1.31。无负帧登记的轨道在负时刻取有效零帧。已捕获来源继续返回编辑前的样本。C++17 插件可用 `QueryPositiveCurveWrite`、`ReplacePositiveCurves` 和 `RemovePositiveCurves`。

## 1.29 负帧附件自由曲线写回

检查 `MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE`，并以当前附件来源调用 `replaceNegativeAccessoryMotionCurves`。每条编辑指定现有负帧登记键，编辑按目的帧严格升序排列。请求最多包含 256 个目的帧和合计 65,536 个标量与外亲点。整批编辑进入一笔共同历史。宿主在空闲相机模式的 UI 线程接受写入，既有冻结快照继续提供原来的样本。

自由曲线模式要求十条标量通道及一条外亲点序列。标量顺序为位置 XYZ、旋转 XYZ、缩放、不透明度、可见、投影。旋转值用弧度，斜率用弧度每帧。可见和投影用 0 或 1 的阶跃。外亲点用模型对象代次及骨骼 BIND ID；无外亲时两个标识均为零。各条通道及外亲序列覆盖前一登记帧到目的帧，首个负帧登记只能使用该帧上的单点。曲线沿用附件编辑器的数值范围，例如缩放为 `[0.000001, 1000000]`。

自由曲线更新目的帧登记值。原生与旧版模式使用空的有类型标量和外亲跨度，保留当前登记值。普通保存把负帧附件作者数据写到独立 PMM 扩展。扩展过期或损坏时恢复原有登记键和选区。普通撤销重做同步恢复登记值、模式及作者数据。C++17 入口为 `EvaluationAccessoryMotionServices::QueryCurveWrite` 与 `EvaluationAccessoryMotionSource::ReplaceNegativeCurves`。

## 1.28 附件登记键区间写回

`replaceAccessoryMotionRange` 接收当前附件来源，替换有符号闭区间内的登记值。请求及每个键与局部姿态均使用 `1, 0` 头。键的类型为 `MmsAccessoryMotionKeyV1`，帧号严格递增，至多 `MMS_MOTION_MAX_KEYS_PER_WRITE` 条。包含零帧的区间必须提供零帧键。排除零帧的区间可用空的有类型 `MmsSpan` 删除登记。现有键选择按帧保留，输入的 `MMS_MOTION_KEY_SELECTED` 作为元数据接受，新键以未选中状态加入。

通过 `mms.scene` 的当前模型代次和骨骼 BIND ID 指定外亲。无外亲时模型和骨骼标识均置零。未解析的外亲不可写入。位置与局部旋转、缩放和不透明度须为有限值，不透明度范围为 `[0, 1]`，可见与投影开关为 `0` 或 `1`。

写回限定在空闲相机模式的 UI 线程。宿主校验附件代次与轨道内容，已修改的同一轨道返回 `MMS_E_STALE`。有正帧自由曲线时，改变其原生登记镜像的请求返回 `MMS_E_UNSUPPORTED`。负帧的自由曲线端点及进入该端点的前驱同样受保护。满足这些条件的整笔修改进入一次共同历史，可通过普通撤销重做以及保存 PMM 后重开验证。既有冻结来源可继续读取；插件需要再次捕获来读取新状态或继续写入。

C++17 插件可通过 `EvaluationAccessoryMotionServices::QueryWrite` 协商并调用 `EvaluationAccessoryMotionSource::ReplaceRange`。

## 1.27 附件世界变换

`sampleAccessoryTransform` 返回 1.26 的局部样本和 4×4 附件世界矩阵。它沿用附件渲染的行主序、行向量和左手坐标约定。计算顺序为缩放（存储倍率 × 10）、Z／X／Y 旋转和局部平移。有外亲时再乘骨骼绑定位置的平移及求值骨骼的刚性变形矩阵。零倍率和负倍率均可求值。

有外亲时将附件源与同一场景代次、场景修订和宿主修订的求值帧配对。帧的有理时间须相同，等价分数可以配对。负帧下使用 1.20 的有符号场景帧。无外亲可传空帧句柄。若传入帧，宿主仍校验来源与时间。无帧的骨骼外亲返回 `MMS_E_NOT_READY`，未解析或帧中缺少的外亲返回 `MMS_E_NOT_FOUND`，混用不同来源修订返回 `MMS_E_STALE`，时间不一致返回 `MMS_E_ARGUMENT`。失败时保留调用方输出。插件可在工作线程对保留的来源和帧继续求值，即使主工程已切换。骨骼继承所给场景帧的求值范围，其独立捕获不推进现场物理仿真。

C++17 插件可用 `EvaluationAccessoryMotionServices::QueryTransform` 协商版本，并调用来源的 `SampleTransform`。

## 1.26 附件局部动作快照

`createAccessoryMotionSource` 在 UI 线程根据 `mms.scene` 提供的附件对象 ID 和代次捕获附件动作。查询头为 `1, 0`，`flags` 与 `reserved` 均置零。捕获使用现有的单源、每插件与全局保留预算。通过同一张表的 `retain` 和 `release` 管理同一来源。`describeAccessoryMotion` 返回冻结时的场景代次、修订、登记键数量、捕获 ID 和保留字节数。

`readAccessoryMotionKeys` 按有符号帧号升序读取严格索引区间，包含零帧及捕获时的登记键选择标记。每次可读取至多 `MMS_MOTION_MAX_KEYS_PER_READ` 条。区间长度为零时输出数组可为空。自由曲线的隐藏点通过采样求值，登记键枚举以时间轴登记为准。

`sampleAccessoryMotion` 接受 30 fps 基准的有符号有理数秒。输出含局部位置、XYZ 欧拉弧度、缩放倍率、存储的不透明度、可见和阴影开关。原生非负帧采用普通 30 fps 的变换阶跃及缩放、不透明度插值。MMS 自由曲线以捕获内容求值。负帧沿用负帧轨的端点与区间模式，末负帧到零帧的采样采用冻结时的区间覆盖或旧版插值。附件没有负帧键时，负时刻采样取有效零帧值。精确有理边界决定可见、阴影和外亲等离散状态的切换。

外亲状态标明无外亲、已解析到骨骼、或未解析。已解析时返回捕获时的模型 ID、代次和骨骼 BIND ID。返回的姿态在该外亲空间内，可用于读取和分析局部动作。世界矩阵通过 1.27 读取，登记键通过 1.28 写回。插件自定义的任意采样回调尚待开放。

描述、枚举与采样可在工作线程执行。插件持有快照后，普通编辑、删除、同槽对象复用及工程更换均不会改变其结果。C++17 插件可通过 `EvaluationAccessoryMotionServices` 和 `EvaluationAccessoryMotionSource` 使用此版本。

## 1.25 最后一个负帧键到零帧的环境曲线

通过 `describeEnvironmentTail` 从冻结来源读取指定轨道的区间起点和插值模式。没有负帧登记键时返回起点 0 与旧版模式。该读取可从工作线程调用。C++17 插件可以用 `QueryTail` 协商、用 `DescribeTail` 读取。

- 在空闲相机模式的 UI 线程调用 `replaceEnvironmentTailCurves` 或 C++17 的 `ReplaceTailCurves`。每次编辑一条轨道，并接入共同历史。其来源代次及目标轨道的内容须与当前工程匹配。同样的写入不新增撤销项。
- 作者模式复用 1.23 的全通道规则。每条通道必须从当前最后一个负帧登记键开始并在零帧结束。曲线只对严格介于两个端点的时间生效。精确的负帧登记点和零帧分别由原轨道求值，允许这段曲线的端点值与原有求值不同。原生模式使用负帧原生插值，旧版模式清除覆盖。两种模式都传入有类型的空通道跨度。
- 作者模式和原生模式要求至少一个负帧登记键。覆盖绑定到提交时的末尾负帧键。插入更晚的负帧键会暂时停用旧绑定，恢复原末键可重新启用。移动末键不会平移曲线。可用旧版模式清除该轨道的绑定。
- 写回不修改原生零键、负帧登记值或其他曲线。宿主将覆盖及其绑定随 PMM 保存。已捕获来源保留捕获时的模式与采样。

## 1.24 非负环境曲线写回

`replacePositiveEnvironmentCurves` 替换灯光、自阴影或重力的一条完整非负曲线轨道。使用本插件捕获的环境来源，在空闲相机模式的 UI 线程提交。C++17 调用入口为 `QueryPositiveCurveWrite`、`ReplacePositiveCurves` 和 `RemovePositiveCurves`。

- 提交 1.23 所定义的全部通道。每条通道从零帧开始，最多提交 65536 个曲线点。不同通道可使用不同帧点。原生登记表使用所有帧点的并集，并在各登记帧保存所有通道的求值。仍存在的登记帧沿用选区和原生附加字段。
- 提交 `MMS_ENVIRONMENT_CURVE_REMOVE` 与计数为零、步长为 `sizeof(MmsEnvironmentCurveLaneV1)`、记录版本为 1 的跨度，清除自由曲线并保留当前原生登记表。当前没有自由曲线时，这项操作不新增撤销记录。
- 已捕获的来源保持可读。写回或移除只校验目标轨道及工程代次。有符号登记及负帧作者数据保持原样。正帧写入更新原生零键时，末负帧到零帧的原生或旧版插值会使用更新后的零键。
- 写入走宿主共同历史，支持撤销、重做和 PMM 保存重开。正轨写入和撤销可以在负帧播放头执行。

## 1.23 负帧环境曲线写回

用 `replaceNegativeEnvironmentCurves` 在空闲相机模式的 UI 线程写入灯光、自阴影或重力曲线。每次请求使用本插件的 1.21 环境来源句柄，提交一条轨道的一组有序负帧登记键。请求内所有修改共同提交或撤销。C++17 插件可用 `EvaluationEnvironmentMotionServices::QueryCurveWrite` 协商，再从捕获来源调用 `ReplaceNegativeCurves`。

- 每个编辑项指定一个已登记的负帧键，曲线覆盖前一登记键到该键的进入区间。该轨的首个负帧键可提交逐通道单点。1.24 和 1.25 分别提供非负曲线及零帧前导区间的独立操作。
- `MMS_ENVIRONMENT_CURVE_AUTHORED` 要求提供完整通道，按灯光方向 XYZ 与 RGB、自阴影模式与距离、重力加速度与方向 XYZ、噪声量和噪声开关的顺序填写。各通道按帧号严格递增，并包含区间首尾。隐藏点可以使用阶跃、线性或贝塞尔插值。自阴影模式、重力噪声量和开关是整数阶跃通道。权重范围为 `[0.0001, 0.9999]`，相邻句柄权重之和至多为 `0.9999`。
- 作者模式将端点同步到登记值，用于后续原生和旧版插值段。`MMS_ENVIRONMENT_CURVE_NATIVE` 与 `MMS_ENVIRONMENT_CURVE_LEGACY` 切换进入区间的插值规则，保留当前登记值。切换时传入计数为零、步长为 `sizeof(MmsEnvironmentCurveLaneV1)`、记录版本为 1 的跨度。
- 每次最多编辑 256 个登记键及 65536 个曲线点。目标轨道的登记值或作者状态变化后需重新捕获。选区变化不使来源失效，其他轨道的变化允许继续使用原来源。旧来源始终可读，写入无变化时不新增撤销项。已提交的曲线和插值模式跟随 PMM 保存。

## 1.22 环境轨道登记键写回

协商 1.22 后，`replaceEnvironmentMotionRange` 可以在一次共同历史事务中替换灯光、自阴影或重力的一段登记键。使用本插件的环境来源句柄，在空闲的相机模式下从 UI 线程提交。C++17 插件可用 `EvaluationEnvironmentMotionServices::QueryWrite` 协商，再从捕获的来源调用 `ReplaceRange`。

- 区间包含首尾，接受负帧和非负帧。输入行按帧号严格递增。区间内省略的键会删除，区间外的键保留。包含零帧时必须提供零帧行。区间完全位于零帧一侧时，空记录可删除该区间。
- 轨道参数确定联合体成员。方向、RGB、距离和加速度必须为有限值，自阴影模式为 0–2，距离为 0–1，重力噪声开关为 0 或 1。新形成的原生区间必须适合宿主插值。记录头为 1.0，跨度记录版本为 1。选中标记作为读取元数据接受，原有登记键沿用原有选中状态，新键默认未选中。曲线覆盖标记由宿主生成。
- 写入检查工程代次以及目标轨道的登记值与作者状态。目标变化返回 `MMS_E_STALE`，可重新捕获后再写。其他轨道的编辑允许复用原来源。旧来源一直可读，写入无实际变化时不新增撤销项。
- 登记键替换会保留独立作者数据。会改变现有作者曲线的提交返回 `MMS_E_UNSUPPORTED`。要改变自由曲线本身，需要对应的曲线写入能力。输入无效或准备失败时，正负两侧都保持原值。

## 1.21 冻结灯光、自阴影和重力轨道

通过 `createEnvironmentMotionSource` 在 UI 线程同时冻结三条登记轨道及可采样的自由曲线。调用 `describeEnvironmentMotion` 查询场景代次、修订、实际占用及各轨登记键数量。调用 `readEnvironmentMotionKeys` 读取指定轨道的有符号顺序登记键，包括零键、选中状态和自由曲线覆盖标记。键记录的联合体成员由轨道参数决定。自由曲线的隐藏点参与求值，登记键枚举只返回登记数据。C++17 提供 `EvaluationEnvironmentMotionServices` 和 `EvaluationEnvironmentMotionSource`。

- `sampleEnvironmentMotion` 在一个 30 fps 有符号有理时刻返回灯光方向和 RGB、自阴影模式和距离、重力方向、加速度、整数噪声及开关。结果是时间轴原始数值。求值不推进物理，不构造灯光矩阵或阴影贴图，也不读取未登记的面板草稿。
- 默认使用冻结轨道的播放规则。非负原生灯光线性插值，重力噪声按整数截断插值，噪声开关和自阴影模式取前键并在登记边界切换。自阴影距离默认保持前键。传入 `MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW` 可在相邻的非负原生键之间插值距离，适用于宿主启用子帧插值的情形。该选项不改写自由曲线或负帧区间。
- 正向作者曲线按各自的连续或阶跃轨道求值。负帧区间沿用宿主负帧插值。没有 1.25 零帧覆盖时，末负帧区间接入原生零键。无负帧登记的轨道在负时间保持有效零帧值。原生重力的模式按播放规则解析，面板逐帧定位时可能显示下一登记键的开关。
- 描述、分页读取、采样及句柄的保留和释放可在工作线程调用。捕获遵循现有每来源、每插件和全局预算。输入失败不写出新句柄，读取和采样失败保持输出原样。PMM 重开或后续编辑不会改变旧来源。

## 1.20 有符号时间的冻结场景求值

在 UI 线程调用 `createSignedSceneSource` 冻结同一场景的正负帧模型数据。24 字节的 `MmsEvaluationSignedSceneQueryV1` 使用 `kind` 选择骨架、网格、材质或材质引用，分别沿用 1.4 至 1.7 对应来源的读取接口。C++17 插件用 `EvaluationSignedSceneServices::Query` 协商并按来源类型调用 `Capture`。

- `evaluateSignedFrame` 接收本插件的有符号场景来源和 `MmsEvaluationFrameQueryV1`，可从工作线程调用。时间使用有符号有理秒，原生时间轴为 30 帧每秒。负帧的离散状态使用精确帧下界，连续通道用有理时间转换求值，紧邻键的分数会保持在正确一侧。冻结来源和结果通过原有 `retain`／`release` 管理。保存、重开、删除模型及历史操作不改变已获取的来源或帧。
- 负帧从冻结的零帧运动开始叠加原生、旧版和作者自由曲线骨骼与表情，使用负帧登记的可见性、IK 开关及外亲身份。骨骼、CPU 蒙皮顶点和材质使用同一份表情权重。绑定到真实模型的外亲必须指向捕获场景中有效骨骼。地面与继承外亲分别保留。求解仍按原有骨架顺序，实时物理不参与。
- 旧 `evaluateFrame` 仍只接受非负时间。若调用 `evaluateSignedFrame` 时传入旧来源，返回 `MMS_E_UNSUPPORTED`。无效查询、超额预算、未拥有的句柄沿用已有错误和输出原样规则。正帧仍按已冻结的原有轨道求值。
- 1.19 的 `sampleCameraTransform` 可使用新接口生成的同一负帧，求值有外亲的负时间相机。相机和骨架仍需同一场景与历史修订，且时间须严格等价。

## 1.19 冻结相机世界与视图变换

在同一场景修订中从 UI 线程捕获相机和骨架场景来源。需要自由曲线时用 `createCameraSamplingSource`。对绑定骨骼的相机，先在同一个有理时刻调用 `evaluateFrame`，再将相机来源和该帧交给 `sampleCameraTransform`。两步可在工作线程完成。C++17 提供 `QueryTransform` 和 `SampleTransform`。

- 结果含本地相机通道及一对互逆的 4×4 双精度矩阵 `worldToView` 和 `viewToWorld`。使用左手坐标系、行优先存储和行向量，世界空间眼点位于 `viewToWorld[12..14]`。相机 XYZ、欧拉角与 FOV 等本地数值仍可直接读取。
- 有外亲时，枢轴取该骨骼经尺度求值后的关节位置。按照实际渲染顺序，将骨骼尺度矩阵的 3×3 转置乘到相机 Y、X、Z 旋转之前，相机 XYZ 是相对于该视图的眼点偏移。无外亲时以相机 XYZ 为枢轴，并沿视图 Z 轴应用登记距离。矩阵仅使用冻结的时间轴输入。视口投影、编辑偏移、临时外亲抑制和实时物理不参与。
- 无外亲可传零帧句柄，并可在负时间采样。传入帧句柄时须来自同一插件，以及相同的场景代次、场景修订、历史修订和有理时间。等价分数可配对。正负帧相机覆盖仍沿用来源各自的采样语义。工程重开后，可继续用旧相机和旧骨架帧配对。
- 有外亲却无帧返回 `MMS_E_NOT_READY`，负时间有外亲而无有符号骨架帧时返回 `MMS_E_UNSUPPORTED`。来源修订不匹配返回 `MMS_E_STALE`，帧时刻不匹配返回 `MMS_E_ARGUMENT`，外亲身份无法解析、缺失或句柄不属于调用插件时返回 `MMS_E_NOT_FOUND`。无法稳定求逆的变换返回 `MMS_E_UNSUPPORTED`。失败保留输出，采样不触碰实时场景、播放头或历史。

## 非负帧相机自由曲线写回

在相机模式下，从 UI 线程调用 `replacePositiveCameraMotionCurves`，使用本插件最新的 `createCameraSamplingSource` 来源。C++17 可用 `QueryPositiveCurveEditing` 和 `ReplacePositiveCurves`。负帧写入使用同一张表的独立入口。

- `MmsPositiveCameraCurvesV1` 为 64 字节，`reserved` 置零。以 `flags=0` 提交全部 9 条数值轨和 1 条 BIND 外亲阶跃轨；角度单位、控点和上限见负帧相机自由曲线写回。各轨独立从零帧开始，末帧可不同；末帧后保持该轨最后的值。正交距离在正交区间内必须保持有效。
- 这是整条非负相机轨的替换。和宿主曲线编辑器一样，各轨保留各自的点和插值，帧号的并集同步成原生登记键。原有登记选择按帧号保留，新帧默认未选中。负帧登记和负帧作者本身不改变；若零帧基准变化，尾负帧到零之间的过渡会相应变化。
- `MMS_CAMERA_CURVE_REMOVE` 和两个空 span 可清除非负曲线覆盖，同时保留目前的原生登记、选区和插值字节。整个操作可普通撤销、重做和随 PMM 保存。失败不可留下部分修改，原样提交不新增历史；旧快照继续可读，实际改动后须重新捕获才能写入。

## 负帧相机自由曲线写回

在相机编辑模式下，从 UI 线程调用 `replaceNegativeCameraMotionCurves`。来源须是当前场景中本插件通过 `createCameraSamplingSource` 创建的自有快照。C++17 可用 `EvaluationCameraMotionServices::QueryAuthoredEditing` 和 `EvaluationCameraMotionSource::ReplaceNegativeCurves`。

- 每条编辑指定一个**已有**的负帧相机登记键；条目按帧号严格递增。该登记键拥有通向它的采样区间。替换作者同时同步登记键的终点姿态，保留原选区，曲线中的中间点不成为额外登记键。曲线不会改写相邻作者。正帧曲线另行处理。
- 提交 9 条数值轨，按 X、Y、Z、RX、RY、RZ、距离、FOV、正交排序，另提交一条外亲阶跃轨。每轨键时间为绝对帧，严格递增且末键必须是指定的负帧登记键。旋转和旋转斜率分别以弧度和弧度/帧表示；FOV 用度。插值属于右键，支持线性、阶跃和带斜率与权重的贝塞尔。正交只接受值 0、1 和阶跃；正交区间的距离必须保持非零，宿主会检查贝塞尔曲线的中间极值。外亲使用当前 BIND 的模型与骨骼身份（或 NONE、全零身份）。
- `MMS_CAMERA_CURVE_REMOVE` 使用空轨道，移除现有自由曲线并保留登记终点、选区及原有原生控制点；没有原生控制点时恢复线性。空 span 也需填写对应记录大小和版本 1。一次最多 256 个目标、合计 65,536 个数值和外亲点。同一批全部成功或全不生效。
- 整批是一个历史记录，普通撤销和重做可恢复作者与终点；PMM 保存隐藏曲线点。原样提交不增加历史。真实修改后，旧快照可继续采样但不可用于写入；只出现在隐藏点上的外亲也受当前身份检查。保存重开后，持久的模型和骨骼 ID 保持不变，但外亲输入须重新获取当前场景的模型代次。此版不把 PMM 私有格式、内部模型槽或骨骼序号暴露给插件。

## 冻结相机自由曲线采样

按 1.0 查询完整函数表后，在 UI 线程调用 `createCameraSamplingSource`，再用 `sampleCameraMotion` 采样。C++17 可用 `EvaluationCameraMotionServices::QueryAuthoredSampling` 后调用 `Capture`。场景查询的 `flags` 和 `reserved` 仍须为零。旧入口 `createCameraMotionSource` 的语义与预算保持不变。

新来源冻结相机自身的自由曲线、原生控制与保形区间。正帧按各通道独立的隐藏点和插值求值；正交模式和外亲以准确的有理时间作阶跃切换。负帧区间沿用宿主的目标键规则，有曲线的目标负键使用自己的曲线。尾负键到零帧仍以原生零帧为线性端点，零帧起则用正向曲线。保留的来源不引用实时编辑器或模型槽，重载后仍可在工作线程取样。

冻结曲线和外亲身份占用调用方的 `maxRetainedBytes` 额度；超额返回 `MMS_E_MEMORY`，不写出句柄。不可冻结的回调返回 `MMS_E_UNSUPPORTED`。采样仍只返回本地通道和外亲身份；不求目标骨骼的世界姿态，也不提供自由曲线写回。

PMM 可保存已存在的负帧相机自由曲线。宿主重新打开工程后，新来源仍可采样这些曲线；旧读取器可继续读取原格式的负帧登记键。若附加曲线记录损坏或不再匹配登记键，宿主忽略整份附加记录并继续加载登记键。

## 冻结相机登记轨道采样

UI 线程用 `createCameraMotionSource` 捕获轨道；`sampleCameraMotion` 可在工作线程调用。C++17 插件可用 `EvaluationCameraMotionServices::QuerySampling` 和 `EvaluationCameraMotionSource::Sample`。采样只依赖该插件自己的快照；工程切换或后续编辑不会改变已捕获的结果，宿主播放头、场景和历史也不会改变。

- `MmsTime` 是有符号有理秒，以每秒 30 帧转换。分母必须非零，输入须落在 `[-2147483646, 2147483646]` 帧。轨道区间外保持最近端点。等价分数得到同一结果，正交标记和 BIND 外亲身份准确到键的有理边界。
- 同一开放区间内使用左键的正交标记和外亲身份。连续值按右键的原生控制点插值，欧拉旋转三轴共用一路。相邻原生键在右键准确命中前保持左键，跟随普通时间轴的切换规则。旧负键无原生控制时使用线性插值；尾负键到零帧也使用线性插值。值以宿主的浮点精度计算，再以 `double` 返回。
- `MmsCameraMotionSampleV1` 为 120 字节，只返回本地相机通道（欧拉弧度、FOV 度）、投影模式和冻结的外亲身份，不应用外亲姿态、视口变换或交互预览设置。包含实际生效的相机自由曲线的来源返回 `MMS_E_UNSUPPORTED`；原有登记键读取仍可用。失败保留调用方输出。

## 有符号相机登记键区间写回

[负帧数值手柄](ui-curve-parameters.md#负帧数值手柄)支持相机位置、欧拉旋转、距离和视角。在完整作者中只改变目标轴的一个子段。单轴覆盖只在所编辑的开放区间生效。单轴手柄不编码进原生登记字节。读取相机时，带作者数据的冻结来源会叠加生效的覆盖。若前驱、左右帧或对应端点值已经改变，该轴的覆盖暂不生效。切换到正交模式后，穿过零点的独立距离覆盖会暂停，重新切回透视后恢复。视角在求值时限制为 1 至 179 度。仅剩失效覆盖时，普通来源仍可采样，登记键和轨道保留曲线标志。骨骼冻结求值也保留独立的轴覆盖。只携带登记数据的骨骼区间写回允许原值重提，修改含覆盖的负帧轨道返回 `MMS_E_UNSUPPORTED`。

在相机编辑模式下，从 UI 线程调用 `replaceSignedCameraMotionRange`，提交同一插件实例的相机动作快照和 `MmsCameraMotionReplaceV1`。C++17 插件可用 `EvaluationCameraMotionServices::QueryWritable` 和 `EvaluationCameraMotionSource::ReplaceRange`。

- 区间包含首尾。提交的键必须位于区间内，并按有符号帧号严格递增。宿主删除区间内省略的登记键。区间包含零时必须提供零帧。清空非零区间时将 `keys.count` 置零，`stride` 和 `recordVersion` 仍填写 `sizeof(MmsCameraMotionKeyV1)` 和 `1`。每次最多提交 `MMS_MOTION_MAX_KEYS_PER_WRITE` 条。
- 同帧替换沿用宿主的选中标记，新键初始未选中。快照的 `SELECTED` 和 `CAMERA_MOTION_KEY_CURVE_OVERRIDE` 标志不参与写入。视野角度范围为 `1` 到 `179` 度，非负帧要求整数。正交键距离换算成宿主精度后须非零，并能得到有限的投影比例。原生控制点每项为 `0` 到 `127`，非负帧必须提供。负帧可清除 `NATIVE_CONTROLS` 标志并将控制点置零，使用线性插值。外亲使用当前场景的 BIND 身份，或传入无外亲和全零身份。写入不接受 `UNRESOLVED`；若宿主无法保留历史中的原外亲身份，替换返回 `MMS_E_ARGUMENT`，请先在编辑器中修复失效绑定再捕获。
- 变更以一个历史记录提交，可整体撤销、重做及保存到 PMM。负帧原生控制点随 PMM 扩展保存。快照保持只读，登记数据变化或工程切换后须重新捕获再提交。相同的键原样写回不新增历史，也不使快照失效。涉及自由曲线的登记键写入可返回 `MMS_E_UNSUPPORTED`，宿主保留现有曲线。

`MmsCameraMotionReplaceV1` 为 40 字节。

## 已登记相机键快照

用 `createCameraMotionSource` 在 UI 线程捕获工程唯一的相机轨道。`MmsEvaluationSceneQueryV1` 的标志和保留字段置零。模型编辑模式也可捕获。`describeCameraMotion` 提供场景代次、修订、播放帧、相机编辑模式和登记键数。窗口和播放帧保持原位。

- `readCameraMotionKeys` 按有符号帧号升序返回登记键，包括负帧和零帧基准。每批最多 `MMS_MOTION_MAX_KEYS_PER_READ` 条，范围无效时保留调用方缓冲区。使用 `retain`、`release` 管理自有句柄。读和引用计数可在工作线程调用，工程切换后原快照仍保留捕获时的键和身份。
- 相机位置、弧度制欧拉旋转、距离、角度制 FOV、正交和选中状态按捕获时的登记值返回。`MMS_MOTION_KEY_NATIVE_CONTROLS` 标记随键保存的四行六列控制点。没有原生控制点的旧负帧将该字段置零。相机曲线覆盖由快照或负键的 `CURVE_OVERRIDE` 标志报告，后续曲线接口可为这类轨道补充逐通道曲线。
- 已解析的外亲使用 BIND 的模型和骨骼身份。`MMS_CAMERA_MOTION_PARENT_NONE` 表示没有外亲。`MMS_CAMERA_MOTION_PARENT_UNRESOLVED` 表示源键有外亲引用，但捕获时无法解析，输出身份置零。

`MmsCameraMotionInfoV1` 为 56 字节，`MmsCameraMotionKeyV1` 为 152 字节。C++17 插件可使用 `EvaluationCameraMotionServices` 和 `EvaluationCameraMotionSource` 管理版本协商、分批读取和句柄所有权。[C++ 封装](include/mms/cpp/evaluation.hpp)

## 1.12 有符号表情动作区间写回

普通启动下通过 `replaceSignedMorphMotionRange` 将编辑模型的已登记表情关键帧写入宿主历史。请从 UI 线程提交自有表情动作快照和 `MmsMorphMotionReplaceV1`。依赖该能力的清单可声明 `minMinor: 0`。

- 区间包含首尾，支持负帧及跨零。每个表情 ID 只提交一条轨道，键按有符号帧号严格递增。区间内省略的键会删除。区间包含零时，每条轨道均须提交零帧基准。PMD 基础表情只供读取。
- 权重接受浮点数的有限值。保留帧沿用宿主现有选中标记，新键初始未选中。输入标记仅允许 `MMS_MOTION_KEY_SELECTED` 并由宿主忽略。轨道数及所有输入键总数分别受 `MMS_MOTION_MAX_KEYS_PER_WRITE` 限制。
- 宿主原子提交整个批次，成功后使用同一次撤销、重做和 PMM 保存。宿主保留原有表情自由曲线。触及含负帧自定义曲线的表情轨道且会改变其负帧登记数据时，返回 `MMS_E_UNSUPPORTED`。空操作保留重做分支。
- 快照可继续读取。登记键已有变化，或工程重载导致对象代次失效时，重新写入须先捕获新快照。普通编辑器优先撤销在插件提交之后进入原生撤销环的操作。

## 1.11 已登记表情动作快照

普通启动下查询 `MmsEvaluationApiV1`，并在 UI 线程调用 `createMorphMotionSource`。请求可指定模型在 BIND 中的对象身份，也可将对象置零，捕获当前处于编辑模式的模型。依赖该能力的清单可声明 `minMinor: 0`。快照使用原有额度、`retain` 和 `release`，后台可描述和读取。工程重载后，已持有的快照保留原身份、播放头和数据。

- `describeMorphMotion` 提供有符号播放帧、当前编辑模型标记，以及眉、眼、口、其他四个选择器的 BIND 表情 ID。未设置的选择器返回零 ID。
- `morphMotionTrackAt` 按模型源顺序返回轨道。轨道 ID 可与 `mms.scene` 的 `MMS_CHANNEL_MORPHS` 关联显示名。一个表情在任意显示组中被选中时，轨道设置 `MMS_MOTION_MORPH_SELECTED`。PMD 基础表情轨道带 `MMS_MOTION_MORPH_BASE`，键数为零。
- `readMorphMotionKeys` 从轨道的 `firstKey` 读取 `keyCount` 个按有符号帧号升序排列的记录。记录包含零帧基准、登记权重及 `MMS_MOTION_KEY_SELECTED` 标记。批量调用上限为 `MMS_MOTION_MAX_KEYS_PER_READ`，无效范围保留输出。需要自由曲线上的权重时，继续使用 1.1 的 `sampleMorph`。

Windows x64 的信息、轨道、关键帧结构分别为 128、40、24 字节。跨工程持有旧代次时可以读取原数据，使用该代次重新捕获会返回 `MMS_E_STALE`。

## 1.10 有符号骨骼动作区间写回

需要写入负帧、跨零区间或在负播放帧提交时，调用 `replaceSignedBoneMotionRange`。沿用 1.9 的请求结构、快照身份校验、轨道及键顺序和批量额度。写入区间包含首尾，越过宿主支持范围时报错。区间包含零帧时，每条目标轨道都必须提交零帧。播放头可以位于区间内外，提交、撤销及重做保留当前播放位置。

非负键依照 1.9 提交原生插值和物理标记。负键可以提交旧式线性记录，或通过 `MMS_MOTION_KEY_NATIVE_CONTROLS` 提交原生插值及尺度控制点。需要写入已知物理状态时同时设置 `MMS_MOTION_KEY_PHYSICS_KNOWN`，用 `MMS_MOTION_KEY_PHYSICS_DISABLED` 表示禁用物理。负键的原生字段由 PMM 扩展保存，旧负帧的基本数据仍由既有 PMM 扩展读取。自由曲线作者身份参与写回冲突检查，公开记录可写入的插值种类限于本节定义的两种。

跨零编辑验证并准备两侧的候选后一次发布，使用同一个宿主撤销节点。范围内外的选择及非目标轨道遵循 1.9 的规则。`replaceBoneMotionRange` 继续使用 1.9 的非负区间和非负播放头合同。

需要让骨骼区间和插件私有状态共用一次事务时，在支持 `mms.edit` 1.0 的宿主使用 [`stageBoneMotionRange`](edit.md#11-骨骼动作事务暂存)。

## 1.9 骨骼动作区间写回

在模型编辑模式且播放头位于非负帧时，插件可用当前模型的 `createBoneMotionSource` 句柄调用 `replaceBoneMotionRange`。UI 线程同步完成整笔调用。宿主检查对象 ID、运行时代次、场景修订、登记键内容和自由曲线作者状态。播放位置及选区本身不参与登记键的内容比较。模型切换、保存或播放等事务占用编辑入口时，宿主拒绝提交。

`MmsBoneMotionReplaceV1` 指定包含首尾的非负帧范围。`tracks` 按骨骼 ID 指定目标，每个目标只出现一次。`keys` 按帧号递增，必须提供原生插值及物理标记。两个 span 均填写结构的实际步幅和 `recordVersion = 1`。空 `keys` 删除目标范围的原生登记键。范围包含帧零时，每条目标轨道都必须提交帧零记录。每次批量提交最多 `MMS_MOTION_MAX_KEYS_PER_WRITE` 条键，借入数组仅在本次调用中使用。

同帧仍存在的键沿用现有选中标记，新键初始未选中。保留范围外的原生键和自由曲线控制点以及其他轨道。宿主准备完整候选后再发布整批结果，无变化的请求不新增撤销节点。一次成功发布可经模型编辑的撤销或重做一次遍历。

当非负播放位置的骨骼姿态可由登记键求值时，区间写回会一并更新受影响骨骼的实时刚体状态。物理模式 2 应用当前帧的开关，模式 3 使用当前物理备份建立由开启转为停用的插值起点。已有未登记姿态继续保留。使用 1.10 提交非负区间且播放头也位于非负帧时，沿用这一行为。

## 1.8 已登记骨骼动作快照

在 UI 线程调用 `createBoneMotionSource`。传入 BIND 场景提供的模型身份和代次可描述指定模型，零身份和零代次选择当前模型编辑模式下的模型。没有当前编辑模型时返回 `MMS_E_NOT_FOUND`，已失效的已知模型身份返回 `MMS_E_STALE`。沿用现有来源的句柄、停止及内存额度规则。必须依赖此入口的插件在 `requiresServices` 中请求 1.0。

`describeBoneMotion` 返回有符号播放帧、模型身份、当前骨骼、场景修订及数据范围。`boneMotionTrackAt` 返回与 BIND 相同的骨骼 ID、骨骼选中标志，以及该轨道在键数组中的连续范围。范围包含原生零帧和实际登记的有符号关键帧，轨道内以帧号升序排列。`boneMotionIkAt` 读取捕获时的实时 IK 开关及控制骨骼 ID。模型切换或后续编辑后，已保留的句柄继续读取原始内容。

`readBoneMotionKeys` 每次最多复制 `MMS_MOTION_MAX_KEYS_PER_READ` 条记录。允许在范围末尾以空指针读取零条，失败时保留调用方输出。记录给出平移、`x,y,z,w` 四元数和行主序 3×3 尺度矩阵。原生插值保留原字节顺序，尺度插值按 `x1,y1,x2,y2` 排列。旧负帧记录可能没有原生控制点或物理标记，调用方应检查对应的 `MMS_MOTION_KEY_*` 标志。选中标志来自时间轴。批量读取可在后台线程执行，停止插件前应完成读取并释放句柄。

`registeredKeyDigest` 是按骨骼身份、轨道长度与登记键内容计算的 SHA-256。播放帧、各类选区、实时 IK 开关及[独立数值覆盖](#负帧骨骼数值覆盖)不参与哈希。`sceneRevision` 是捕获时的场景修订。历史 IK 与外亲使用对应的采样入口。

[C++17 封装](include/mms/cpp/evaluation.hpp)提供 `EvaluationBoneMotionServices::Query`、`Capture` 和 `EvaluationBoneMotionSource`。来源支持 `Info`、`TrackAt`、`ReadKeys`、`IkAt`、`Retain` 与显式 `Release`。旧采样来源和动作快照共用保留及释放入口，各自使用对应的读取函数。

## 1.5 同源网格

需要网格的插件用 `getMeshCapabilities` 确认 `MMS_EVALUATION_MESH_TOPOLOGY` 和 `MMS_EVALUATION_MESH_CPU_VERTICES`。`createMeshSceneSource` 使用与骨架来源相同的查询结构，须在 UI 线程安全点调用；已有的 `createSceneSource` 仍只创建骨架来源。网格来源同时可用于原有的场景身份、骨骼和 `evaluateFrame` 函数。

对来源调用 `describeMesh` 获取模型身份、顶点数、索引数、材质段数及启用的附加 UV 数。`readMeshIndices`、`readMeshMaterials` 和 `readMeshBindVertices` 读取同一次捕获的绑定网格；索引每三个构成一个三角形，材质段描述连续的索引范围。对来源求值后，用 `readMeshVertices` 从帧读取变形位置、法线、UV 和附加 UV。模型顺序与同来源的 `sceneModelAt`、帧的 `frameModelAt` 相同，顶点索引只在该模型和 `captureId` 下有效。

每次读取的 `count` 不得超过能力返回的 `maxItemsPerRead`（当前 4096），也不得越过范围。零长度读取允许空输出指针和 `first` 等于元素数量；它仍校验句柄、模型和范围。读取完整成功才写入调用方数组，失败保留全部输出；宿主不返回内部数组指针。未启用的附加 UV 通道填零。后台线程可读取或求值；插件停止前应等待工作结束并释放句柄。

**拓扑属于来源，变形顶点属于帧。** 帧能在来源释放或原模型删除后独立读取，但不能用帧句柄读取拓扑；插件需要拓扑时应保留同一个来源句柄，或先复制数据。旧 1.4 骨架来源和帧的网格读取返回 `MMS_E_UNSUPPORTED`。CPU 网格求值支持 BDEF1／2／4、SDEF 和 QDEF，未知权重类型明确拒绝捕获。

普通网格帧返回物理前的形变几何。需要结合独立刚体域时，可用 [`evaluatePoseFrame`](physics-simulation.md#14-求值物理后的骨架和蒙皮网格) 生成物理后的网格帧。材质和纹理引用由材质接口读取，相机由相机接口读取。额度限制保留数据和受控工作区，进程峰值内存可能更高。

C++17 插件可通过 `mms/cpp/evaluation.hpp` 使用同一组 C 句柄：`EvaluationMeshServices::Query` 查询统一表，`Capture` 创建 `EvaluationMeshSource`，再调用 `MeshInfo`、`ReadIndices`、`ReadMaterials`、`ReadBindVertices` 或 `Evaluate`。`EvaluationMeshFrame::ReadVertices` 读取帧顶点。批量方法使用 `std::vector`，失败保留原有内容；来源和帧支持 `Retain`、显式 `Release` 和移动构造。不要让服务上下文先于仍存活的包装对象销毁，也不要让同一包装对象的释放与读取并发。

## 1.6 同源材质数值

需要材质结果时，通过 `getMaterialCapabilities` 确认 CPU 数值及 PMD、PMX 能力。使用 `createMaterialSceneSource` 在 UI 安全点显式捕获；该来源也支持 1.5 网格接口及原有骨架求值。1.5 的 `createMeshSceneSource` 仍不会启用材质结果。材质来源、网格和帧共用同一捕获身份、模型顺序、句柄和额度规则。

`materialAt` 取得来源内某个材质的稳定 ID，与 `mms.scene` 的 BIND 材质 ID 对应。对来源使用 `evaluateFrame` 后，`readFrameMaterials` 批量读取该帧的材质 ID 和数值。读取范围及零长度规则与网格批量读取相同；单次不得超过能力返回的 `maxItemsPerRead`。失败保持整个输出数组，释放来源或删除原模型后，帧仍可读取其材质。

`nativeDiffuse` 是原生材质记录的原始 diffuse RGB；`diffuseMirrorAndAlpha` 的 RGB 是材质表情合成后的 diffuseMirror，第四项是 diffuse alpha。镜面、环境、边缘、纹理、球面及 Toon 字段也保留原生数值；纹理、球面和 Toon 的加法与乘法分别返回。PMD 为静态材质，三个 tint 的加法为零、乘法为一。结果不包含采样纹理、灯光、Toon 解析、物理或最终像素。非有限材质数据读取失败，不写入调用方数组。

C++17 的 `EvaluationMaterialServices`、`EvaluationMaterialSource` 和 `EvaluationMaterialFrame` 使用同一套 C 句柄。调用 `Query` 和 `Capture` 创建来源，`MaterialAt` 查询 ID，`Evaluate` 后用 `ReadMaterials` 读取结果；来源或帧的 `Mesh()` 返回该对象拥有的 1.5 网格包装的借用视图，不创建新句柄。可选能力应在查询失败时降级。

`MmsEvaluationSourceQueryV1` 的字段约定如下。

| 字段 | 约定 |
| --- | --- |
| `h` | `size >= sizeof(MmsEvaluationSourceQueryV1)`，`major = 1`，`minor = 0`。宿主不读取多出的尾部字段 |
| `object` | 从 `mms.scene` 获取的当前模型引用。`id` 非空且 `generation` 非零，引用须已在当前场景发布 |
| `maxRetainedBytes` | 此次捕获的保留字节上限。`0` 选择宿主默认值，非零值不得超过 `getCapabilities` 返回的 `maxSourceBytes` |
| `flags`、`reserved` | 均为 `0` |

旧的两个通道创建入口均使用上述 V1 查询结构，`flags` 和 `reserved` 仍为 `0`，通道掩码通过 `createSourceChannels` 的独立参数传入。创建只能在 UI 线程调用。场景变更、待完成编辑事务或宿主尚未就绪时，创建会被拒绝。已创建的快照可交给后台线程采样。

## 1.0 保留的七个函数

所有输出结构都无需预填 `h`。成功时宿主填写结构头及字段，失败时保留调用方原有输出。

| 函数 | 行为 | 调用线程 |
| --- | --- | --- |
| `getCapabilities(context, out)` | 返回宿主当前支持的通道标志和额度。用 `flags & 所需掩码` 检查是否包含所有必需位，保留其他能力位 | 任意线程 |
| `createSource(context, query, outSource)` | 只捕获骨骼通道，返回新句柄。后续版本表中的此入口也保持该行为 | UI 线程 |
| `describeSource(context, source, out)` | 返回源模型引用、捕获标识、宿主修订信息、保留字节数、骨骼数量和能力标志 | 任意线程 |
| `boneAt(context, source, index, out)` | 按快照内的零起始序号返回骨骼 ID 和支持标志。有效范围为 `[0, boneCount)` | 任意线程 |
| `sampleBone(context, source, bone, time, out)` | 按骨骼 ID 和有理数秒采样，结果复制到调用方缓冲区 | 任意线程 |
| `retain(context, source, outSource)` | 返回另一个独立句柄，与原句柄共享同一份冻结数据 | 任意线程 |
| `release(context, source)` | 释放一个句柄。调用成功后，该句柄不能继续使用 | 任意线程 |

`createSource`、`createSourceChannels` 和 `createSceneSource` 必须在 UI 线程调用，其他入口允许并发调用。调用方须保证不同写操作不共用同一输出缓冲区。创建是同步操作，较大的动作数据会占用 UI 线程时间。

`MmsEvaluationSourceInfoV1` 的 `object` 保留捕获时的引用。源模型删除后，该字段仍可读取，但不再代表可用于新捕获的当前对象。`flags` 表示该源实际冻结的通道，是能力掩码的非零子集。通过旧 `createSource` 创建的源始终为 `1`。三个描述函数均返回 80 字节的 1.0 结构。

`captureId` 在同一个服务实例的每次成功捕获中唯一。`retain` 得到的句柄共享 `captureId`。即使动作未变化，再次捕获也会得到不同的 `captureId`。

`hostRevision` 是捕获时的宿主修订元数据，可能为 `0`。它不是动作内容哈希，不能用于判断两份快照的动作是否相同。`captureId` 和句柄都不用于跨进程或跨运行持久化。

## 1.1 追加的四个函数

| 函数 | 行为 | 调用线程 |
| --- | --- | --- |
| `createSourceChannels(context, query, channels, outSource)` | 原子捕获所选通道，返回一个共享源句柄 | UI 线程 |
| `describeSourceChannels(context, source, out)` | 返回 `MmsEvaluationSourceInfoV1`，包含 `morphCount` 和零值 `reserved` | 任意线程 |
| `morphAt(context, source, index, out)` | 返回 `MmsEvaluationMorphV1`，有效序号范围为 `[0, morphCount)` | 任意线程 |
| `sampleMorph(context, source, morph, time, out)` | 按表情 ID 和有理数秒返回 `MmsMorphWeightV1` | 任意线程 |

`channels` 可取以下值。显示位从服务 1.2 起支持，调用前须核对宿主能力。

| 值 | 标志 | 捕获内容 |
| --- | --- | --- |
| `1` | `MMS_EVALUATION_CAP_BONE_CHANNELS` | 骨骼通道 |
| `2` | `MMS_EVALUATION_CAP_MORPH_WEIGHTS` | 表情直接权重 |
| `3` | 两个标志按位或 | 同一模型的骨骼通道和表情直接权重 |
| `4` | `MMS_EVALUATION_CAP_DISPLAY` | 模型可见状态、IK 开关及外部父级选择 |
| `5` | 骨骼与显示标志按位或 | 骨骼通道和显示通道 |
| `6` | 表情与显示标志按位或 | 表情直接权重和显示通道 |
| `7` | 三个标志按位或 | 骨骼、表情和显示通道 |

`0` 或包含未知位的掩码返回 `MMS_E_ARGUMENT`。请求宿主未提供的已知通道返回 `MMS_E_UNSUPPORTED`。宿主内部旧骨骼捕获器只提供 `1`，通道捕获器的默认能力为 `3`。需要显示通道时检查 `MMS_EVALUATION_CAP_DISPLAY`。

只捕获骨骼时不读取表情或显示动作，未选择轨道损坏不会导致旧创建入口失败。只捕获表情时不依赖骨骼或显示动作。组合捕获中任一所选通道失败，整个创建失败，不发布部分源。

所有所选通道共用同一个 `captureId`、计费和租约。未选择通道的数量为零，读取该通道返回 `MMS_E_UNSUPPORTED`。描述入口返回源实际包含的通道，不随宿主能力变化。

新增输出结构的约定如下。

| 结构 | 字节数 | 返回头 | 关键字段 |
| --- | --- | --- | --- |
| `MmsEvaluationSourceInfoV1` | 80 | `size = 80, major = 1, minor = 0` | `boneCount`、`morphCount`、实际通道 `flags`，以及共享的 `captureId` 和 `retainedBytes` |
| `MmsEvaluationMorphV1` | 32 | `size = 32, major = 1, minor = 0` | `id`、`kind`、`flags` |
| `MmsMorphWeightV1` | 16 | `size = 16, major = 1, minor = 0` | 有限浮点 `value` 和零值 `reserved` |

表情 `id` 与 `mms.scene` 的 `MMS_CHANNEL_MORPHS` 身份一致。`kind` 沿用 `MMS_MORPH_*` 类型。`flags` 中的 `MMS_MORPH_BASE` 与 `MMS_MORPH_PANEL_MASK` 沿用场景定义，面板值由 `(flags & MMS_MORPH_PANEL_MASK) >> MMS_MORPH_PANEL_SHIFT` 取得。描述中的类型和面板不改变直接权重的采样语义，表情序号也不能代替跨源身份。

PMX 2.1 的 `MMS_MORPH_FLIP` 和 `MMS_MORPH_IMPULSE` 也可调用 `morphAt`、`sampleMorph`。返回的是动作轨道的直接权重。翻转目标、替换权重和未加权冲量从[绑定表情定义](README.md)读取。求值源与绑定快照独立持有，释放绑定快照后只能使用已复制的 ID 和数据。

## 1.2 追加的六个函数

| 函数 | 行为 | 调用线程 |
| --- | --- | --- |
| `describeSourceDisplay(context, source, out)` | 返回 `MmsEvaluationSourceInfoV1`，包含 `ikCount` 和 `selectorCount` | 任意线程 |
| `ikAt(context, source, index, out)` | 按 `[0, ikCount)` 的序号枚举 IK 链对应的场景骨骼 ID | 任意线程 |
| `selectorAt(context, source, index, out)` | 按 `[0, selectorCount)` 的序号枚举外部父级选择器 | 任意线程 |
| `sampleVisibility(context, source, time, out)` | 返回指定时间的注册可见状态 | 任意线程 |
| `sampleIk(context, source, index, time, out)` | 返回指定 IK 链序号的注册开关 | 任意线程 |
| `sampleParent(context, source, index, time, out)` | 返回指定选择器序号的注册目标身份及连续选择窗口 | 任意线程 |

这六个函数允许并发读取。`createSourceChannels` 仍在 UI 线程执行，显示捕获没有新增创建入口。IK 和选择器序号仅在该源内有效。`sampleIk` 和 `sampleParent` 使用枚举序号，不能将骨骼 ID 当作序号传入。

| 结构 | 字节数 | 返回头 | 字段含义 |
| --- | --- | --- | --- |
| `MmsEvaluationSourceInfoV1` | 80 | `size = 80, major = 1, minor = 0` | 包含 `ikCount`、`selectorCount`。`reserved` 为零 |
| `MmsEvaluationIkV1` | 24 | `size = 24, major = 1, minor = 0` | `bone` 是该 IK 链所属骨骼的稳定 ID |
| `MmsEvaluationSelectorV1` | 32 | `size = 32, major = 1, minor = 0` | `bone` 为源模型内受此选择器影响的骨骼 ID。`MMS_EVALUATION_SELECTOR_GLOBAL` 表示作用于整个源模型，此时 `bone` 为空。`reserved` 为零 |
| `MmsDisplayStateV1` | 16 | `size = 16, major = 1, minor = 0` | `visible` 为原生字节扩展后的 `uint32_t`，`reserved` 为零 |
| `MmsIkStateV1` | 16 | `size = 16, major = 1, minor = 0` | `enabled` 为原生字节扩展后的 `uint32_t`，`reserved` 为零 |
| `MmsParentSelectionV1` | 64 | `size = 64, major = 1, minor = 0` | `target`、`bone`、`windowStart`、`windowEnd`、`flags` 和零值 `reserved` |

`visible` 和 `enabled` 保留 `0` 到 `255` 的原字节，不归一化为布尔值。显示通道按前一个注册关键帧阶跃采样，分数帧不插值。采样不会修改本体当前可见状态或 IK 开关。

### 父级身份与窗口

`MmsParentSelectionV1::flags` 只允许 `MMS_EVALUATION_PARENT_ACTIVE`。启用时，`target.id` 和 `bone` 必须非空，`target.generation` 必须非零。未启用时，`target.id`、`target.generation` 和 `bone` 均为零。

旧 `sampleParent` 无法表达地面。采样地面状态时返回 `MMS_E_UNSUPPORTED`，保留调用方输出；不会将其转换为未启用父级。普通继承与模型目标仍按旧规则返回。

`windowStart` 和 `windowEnd` 是注册帧边界，范围为 `0` 到 `2147483646`。窗口包含起点，不包含非零终点。`windowEnd = 0` 表示没有后续变化。非零终点必须大于起点，采样帧必须位于窗口内。未启用父级时仍保留原连续选择窗口，不将窗口归零或合并。

显示捕获在同一次 UI 安全点解析所有可达显示关键帧引用的目标模型和骨骼，包括未来关键帧。有效模型引用必须对应当前场景已发布的模型身份及有效目标骨骼。继承和地面不需要目标身份，未来关键帧中的地面也可以正常捕获。只要其中一个模型引用失效，整个捕获返回 `MMS_E_STALE`，不发布源。未选择显示通道的捕获不检查这些引用。

旧源中的目标身份是捕获时的不可变元数据。目标模型后续删除、重新加载或槽位复用后，旧源仍返回旧目标 ID、旧 `generation` 和旧骨骼 ID，不改为槽位中的新对象。返回 `ACTIVE` 不代表目标目前仍存活，也不代表目标动作已经冻结。插件若需操作当前目标，应通过当前场景另行解析身份。目标动作与依赖可以通过下述 1.4 骨架场景帧另行冻结和求值；1.2 父级采样入口本身不提供该结果。

## 1.3 父级状态

`sampleParentState(context, source, index, time, out)` 使用已有显示源句柄及选择器序号，允许后台并发调用。无需重新捕获，也没有第二套租约。返回的 `MmsParentStateV1` 为 64 字节，头为 `size = 64, major = 1, minor = 0`。

| `kind` | 含义 | 身份字段 |
| --- | --- | --- |
| `MMS_EVALUATION_PARENT_INHERIT`，值 `0` | 原生 `-1`，保留父骨骼或全局外亲的继承规则 | `target` 和 `bone` 全零 |
| `MMS_EVALUATION_PARENT_MODEL`，值 `1` | 引用捕获时的模型骨骼 | `target.id`、`bone` 非空，`target.generation` 非零 |
| `MMS_EVALUATION_PARENT_GROUND`，值 `2` | 原生 `-2`，局部选择器不再继承父骨骼或全局外亲 | `target` 和 `bone` 全零 |

`kind` 是单个类型值，不是位掩码。`reserved` 必须为零。`windowStart` 和 `windowEnd` 沿用 1.2 的连续窗口规则，状态切换不会丢失原窗口。所有状态均使用同一精确有理数时间边界和冻结数据，失败保留整个输出结构。

全局选择器的继承和地面都没有显式模型目标，但原始状态仍分开返回。局部选择器中两者有实际求值差异，因此插件不得仅依据身份为空就将其合并。该接口返回注册状态，不执行外亲变换。

## 1.4 独立骨架场景帧

1.4 的场景来源捕获当前全部模型及其注册骨骼、表情、显示和外亲依赖。插件不指定单个模型，捕获包括不可见模型及仅由未来外亲键引用的模型。来源只保留冻结数据，不借用主场景的模型指针。创建须在 UI 线程调用，查询、求值、读取与释放可以从后台线程调用。

该阶段提供无物理模拟的骨架求值：局部动作、骨骼表情、层级、IK、外亲和尺度。模型按原生顺序执行全场物理前和物理后两轮，并从确定的加载初值开始。刚体历史、网格蒙皮、附件、相机、灯光、渲染器和多视口不属于此帧。不能把它称为完整场景渲染结果，也不能假定它与连续物理播放的历史状态相同。

冻结骨架和网格来源支持 PMX 2.1 翻转表情。与本体播放一致，求值按模型顺序处理表情，组表情可驱动翻转，命中的翻转项替换目标的求值权重。骨骼、顶点、UV 和材质求值使用解析后的权重，`sampleMorph` 继续返回轨道采样值。含冲量表情的模型也可捕获，并通过 1.32 读取它的冻结输入。未知表情类型仍返回 `MMS_E_UNSUPPORTED`。完整配置的本体加载器接受 PMX 2.0 和 2.1。

首先调用 `getSceneCapabilities`。`flags` 中的 `MMS_EVALUATION_SCENE_SKELETON` 表示宿主提供此功能；查询 1.0 表成功不代表该标志一定存在。原始兼容产品不开放生产求值服务。`reserved` 和所有请求的 `flags`、`reserved` 必须为零。

| 函数 | 行为 |
| --- | --- |
| `createSceneSource(context, query, out)` | 在 UI 安全点捕获完整模型集合及本次求值使用的 FK 驱动 IK 极向量设置，成功时返回独立来源句柄 |
| `describeSceneSource(context, source, out)` | 返回捕获 ID、宿主历史元数据、模型数量和计费量 |
| `sceneModelAt(context, source, index, out)` | 按捕获顺序枚举模型身份及骨骼数量 |
| `sceneBoneAt(context, source, modelIndex, boneIndex, out)` | 枚举与 BIND 快照一致的骨骼 ID |
| `evaluateFrame(context, query, out)` | 同步求值并返回独立帧；可由插件后台任务调用 |
| `describeFrame(context, frame, out)` | 返回来源捕获 ID、帧 ID、规范化有理时间及计费量 |
| `frameModelAt(context, frame, index, out)` | 返回冻结模型身份、骨骼数及注册的原始可见字节 |
| `readBonePose(context, frame, modelIndex, boneIndex, out)` | 按帧内序号复制该骨骼的计算结果 |

同一来源内的所有模型使用捕获时的 IK 极向量设置。逐帧导出时可复用该来源调用 `evaluateFrame`。即使用户在两帧之间切换设置，后台任务仍按捕获时的设置求值。需要采用新设置时，在 UI 安全点重新调用 `createSceneSource`。

`MmsEvaluationSceneModelV1::flags` 在来源枚举时为零；帧枚举时包含 `MMS_EVALUATION_SCENE_VISIBILITY_VALID`，`visibility` 是原始注册字节扩展为整数，不是规范化布尔值。标准 PMM 保存会将该字段写成 `0` 或 `1`；重载后的新来源读取标准值，之前的帧仍保留其捕获值。模型和骨骼序号只在对应捕获内有效。若要关联其他服务，使用返回的对象身份与骨骼 ID。

`MmsEvaluationScenePoseV1` 包含刚性变形矩阵 `rigid`、含尺度变形矩阵 `scaled`、物理前和物理后两次扫描的附着矩阵 `attachmentBefore`、`attachmentAfter`，以及 `jointPosition`。矩阵采用原生行向量约定；变形矩阵作用于绑定坐标，不能直接当作骨骼世界矩阵。该结构是调用方持有的副本，不暴露内部指针。

`MmsEvaluationFrameQueryV1::time` 使用非负有理数秒，帧率为 30。上限与前述采样相同。关键帧前的分数即使连续值舍入到整数，也保持前一离散状态；位置、旋转、尺度、表情和自由曲线仍连续计算。`describeFrame` 返回规范化的请求分数。请求与结果均不移动主播放头、不覆盖编辑姿态、不推进主物理世界，也不写工程或共同历史。

来源和帧共用现有 `retain`、`release`。释放来源后，已发布的帧仍可读取；已获准的求值也可在来源最后一个句柄释放后完成。停止开始后，不再发布新帧，并拒绝新的读取和求值；已经接纳的读取可以完成。同步求值当前不支持调用中取消。类型不匹配返回 `MMS_E_UNSUPPORTED`，越界或其他插件的句柄返回 `MMS_E_NOT_FOUND`；所有失败保留输出。

下面的 C 示例读取第一个模型的第一根骨骼。调用此函数前，插件已在 UI 线程查询 1.0 函数表；此示例本身也在 UI 线程调用，因为它创建来源。需要后台求值时，先在 UI 线程创建来源，再将来源句柄传给后台任务。

```c
MmsResult read_first_pose(const MmsEvaluationApiV1* api,
                          MmsEvaluationScenePoseV1* out) {
    if (!api || !out) return MMS_E_ARGUMENT;
    MmsEvaluationSceneCapsV1 caps = {0};
    MmsResult result = api->getSceneCapabilities(api->context, &caps);
    if (result != MMS_OK) return result;
    if (!(caps.flags & MMS_EVALUATION_SCENE_SKELETON)) return MMS_E_UNSUPPORTED;

    MmsEvaluationSceneQueryV1 source_query = {{sizeof(source_query), 1, 0}, 0, 0, 0};
    MmsHandle source = 0, frame = 0;
    result = api->createSceneSource(api->context, &source_query, &source);
    if (result != MMS_OK) return result;

    MmsEvaluationFrameQueryV1 frame_query = {0};
    frame_query.h = (MmsHeader){sizeof(frame_query), 1, 0};
    frame_query.source = source;
    frame_query.time = (MmsTime){1, 2}; /* 0.5 s, frame 15. */
    result = api->evaluateFrame(api->context, &frame_query, &frame);
    if (result == MMS_OK) {
        MmsEvaluationScenePoseV1 pose = {0};
        result = api->readBonePose(api->context, frame, 0, 0, &pose);
        if (result == MMS_OK) *out = pose;
        api->release(api->context, frame);
    }
    api->release(api->context, source);
    return result;
}
```

来源和帧与旧通道共享保留额度：每份上限 64 MiB，每个插件实例总计 128 MiB，服务总计 256 MiB。相同内容的独立来源或帧分别计费；`retain` 不重复计费。请求 `maxRetainedBytes = 0` 使用每份上限。场景求值的工作区上限为单次 128 MiB、单插件同时 256 MiB、服务同时 512 MiB；`maxWorkspaceBytes = 0` 使用单次上限。并发预留不足返回 `MMS_E_MEMORY`。这些额度不包括全部嵌套算法的瞬时堆分配，不能作为进程峰值内存的精确上限。

## C++17 便利封装

`<mms/cpp/evaluation.hpp>` 提供 `mms::sdk::EvaluationServices`、`EvaluationSceneSource` 和 `EvaluationSceneFrame`。它们调用上面的同一张 C 函数表，持有原始句柄与对象身份，不创建另一套缓存或注册表。查询成功后仍须检查 `Capabilities` 中的骨架标志。

下面的函数与前述 C 示例读取同一个结果，并须在 UI 线程调用。`Evaluate` 和帧读取可以移到后台线程；线程独立清理时可使用 `Retain` 获取单独的所有者。

```cpp
#include <mms/cpp/evaluation.hpp>

MmsResult read_first_pose_cpp(const MmsHostV1& host,
                              MmsEvaluationScenePoseV1& out) {
    mms::sdk::EvaluationServices services;
    MmsResult result = mms::sdk::EvaluationServices::Query(host, services);
    if (result != MMS_OK) return result;
    MmsEvaluationSceneCapsV1 caps{};
    result = services.Capabilities(caps);
    if (result != MMS_OK) return result;
    if (!(caps.flags & MMS_EVALUATION_SCENE_SKELETON)) return MMS_E_UNSUPPORTED;

    mms::sdk::EvaluationSceneSource source;
    result = services.Capture(source);
    if (result != MMS_OK) return result;
    mms::sdk::EvaluationSceneFrame frame;
    result = source.Evaluate({1, 2}, frame);
    if (result != MMS_OK) return result;
    result = source.Release();
    if (result != MMS_OK) return result;

    MmsEvaluationScenePoseV1 pose{};
    result = frame.ReadBonePose(0, 0, pose);
    if (result != MMS_OK) return result;
    result = frame.Release();
    if (result != MMS_OK) return result;
    out = pose;
    return MMS_OK;
}
```

来源和帧可以移动构造，但不能复制或移动赋值。向已持有句柄的输出对象创建、求值或保留会返回 `MMS_E_BUSY`。显式 `Release` 失败时保留句柄，调用方可以重试；析构只能尽力释放一次，不能代替插件停止时的显式清理。插件停止前应结束后台线程并释放所有来源和帧。宿主上下文须始终长于封装对象；同一个对象的移动或释放不能与对它的并发调用竞争。

## 骨骼标志与结果

`MmsEvaluationBoneV1::id` 与 `mms.scene` 的骨骼 ID 一致。骨骼序号仅在当前快照内有效，不能作为跨快照身份。

| 骨骼标志 | 1.0 行为 |
| --- | --- |
| `MMS_EVALUATION_BONE_LOCAL` | 可采样已注册局部通道 |
| `MMS_EVALUATION_BONE_EXTERNAL_PARENT` | 骨骼依赖外部父级。保留枚举记录，采样返回 `MMS_E_UNSUPPORTED` |
| `MMS_EVALUATION_BONE_DERIVED` | 骨骼属于当前未支持独立采样的派生类型。保留枚举记录，采样返回 `MMS_E_UNSUPPORTED` |

`LOCAL` 与另两个标志互斥。外部父级标志和派生标志可以同时存在。是否可采样以枚举结果中的 `LOCAL` 为准，不以骨骼名称判断。

`MmsBoneChannelsV1` 返回以下数据。

| 字段 | 内容 |
| --- | --- |
| `position[3]` | 已注册局部位移，顺序为 X、Y、Z。不是骨骼最终世界坐标 |
| `rotation[4]` | 局部四元数，顺序为 X、Y、Z、W |
| `scale[9]` | 完整 3×3 尺度矩阵，按行存放，沿用 MMS 的行向量约定。基准为骨骼未变形时的模型空间基底，不能只取三个对角元素替代整个矩阵 |
| `flags` | `MMS_EVALUATION_PHYSICS_DISABLED` 表示该时刻关键帧通道禁用物理。这是采样数据，不会启动或停止宿主模拟 |
| `reserved` | `0` |

## 有理数秒与帧边界

`MmsTime` 表示 `numerator / denominator` 秒。分母必须非零，分子必须非负。宿主按固定的 30 fps 基准换算为采样帧，不使用视口刷新率或导出帧率。

例如，`{1, 3}` 表示第 `10` 帧，`{1, 4}` 表示第 `7.5` 帧。支持分数帧。合法范围为第 `0` 帧到第 `2147483646` 帧，两个端点均包含在内。

宿主先用整数分数检查上限。骨骼和表情连续通道再约分并转换为浮点采样时间；显示、IK 开关和父级选择则用整数运算精确取得 `floor(30 × numerator / denominator)`。这些离散轨道的键和窗口均位于整数帧，取整不改变前键语义，也不改变调用方的 `MmsTime`。

例如 `{9007199254740993, 27021597764222979}` 与 `{1, 3}` 都落在第 `10` 帧；前者分母增加 `1` 后严格小于第 `10` 帧，离散轨道必须读取第 `9` 帧所在区间，不能因浮点舍入提前切换。略超最大帧的有理数仍返回 `MMS_E_ARGUMENT`，不能先取整再接受。连续通道的分数帧插值不采用上述离散取整。

## C 调用示例

下面的 C11 函数在给定时间采样模型的第一个受支持骨骼。参数 `model` 来自当前 `mms.scene` 模型记录，`host` 来自插件创建回调。整个函数在 UI 线程、编辑事务结束后调用。传入的 `time` 若为 `{1, 3}`，采样点就是第 `10` 帧。

```c
#include <mms/evaluation.h>

MmsResult SampleFirstLocalBone(
	const MmsHostV1* host,
	MmsObjectRef model,
	MmsTime time,
	MmsBoneChannelsV1* out)
{
	static const char serviceName[] = "mms.scene.evaluate";
	MmsString name = {serviceName, sizeof(serviceName) - 1};
	MmsEvaluationApiV1 api = {0};
	MmsEvaluationCapsV1 caps = {0};
	MmsEvaluationSourceQueryV1 query = {0};
	MmsEvaluationSourceInfoV1 info = {0};
	MmsEvaluationBoneV1 bone = {0};
	MmsBoneChannelsV1 sample = {0};
	MmsHandle source = 0;
	MmsResult result, released;
	uint32_t index;

	if (!host || !host->queryService || !out)
		return MMS_E_ARGUMENT;
	result = host->queryService(host->context, name, 1, 0,
		(uint32_t)sizeof(api), &api);
	if (result != MMS_OK)
		return result;
	result = api.getCapabilities(api.context, &caps);
	if (result != MMS_OK)
		return result;
	if (!(caps.flags & MMS_EVALUATION_CAP_BONE_CHANNELS))
		return MMS_E_UNSUPPORTED;

	query.h.size = (uint32_t)sizeof(query);
	query.h.major = 1;
	query.h.minor = 0;
	query.object = model;
	/* maxRetainedBytes = 0 采用宿主默认额度。 */
	result = api.createSource(api.context, &query, &source);
	if (result != MMS_OK)
		return result;

	result = api.describeSource(api.context, source, &info);
	if (result != MMS_OK)
		goto done;
	for (index = 0; index < info.boneCount; ++index) {
		result = api.boneAt(api.context, source, index, &bone);
		if (result != MMS_OK)
			goto done;
		if (bone.flags & MMS_EVALUATION_BONE_LOCAL) {
			result = api.sampleBone(api.context, source, bone.id, time, &sample);
			goto done;
		}
	}
	result = MMS_E_UNSUPPORTED;

done:
	released = api.release(api.context, source);
	if (result != MMS_OK)
		return result;
	if (released != MMS_OK)
		return released;
	*out = sample;
	return MMS_OK;
}
```

持续后台采样可以保存 `source`，或者通过 `retain` 为工作线程取得独立句柄。每个成功创建或保留的句柄都对应一次 `release`。以上示例在返回前释放句柄，不保留后台状态。

### 表情采样示例

以下 C11 函数在 UI 线程查询 1.0 表、捕获两类通道并读取指定表情。`model` 和 `morph` 分别来自当前 `mms.scene` 的模型引用与该模型的表情 ID。只需表情的插件可将 `channels` 改为 `MMS_EVALUATION_CAP_MORPH_WEIGHTS`，避免捕获骨骼动作。

```c
MmsResult SampleFrozenMorph(const MmsHostV1* host, MmsObjectRef model,
	MmsId morph, MmsTime time, MmsMorphWeightV1* out)
{
	static const char service[] = "mms.scene.evaluate";
	MmsString name = {service, sizeof(service) - 1};
	MmsEvaluationApiV1 api = {0};
	MmsEvaluationCapsV1 caps = {0};
	MmsEvaluationSourceQueryV1 query = {{sizeof(query), 1, 0}, model, 0, 0, 0};
	MmsMorphWeightV1 sample = {0};
	MmsHandle source = 0;
	uint32_t channels = MMS_EVALUATION_CAP_BONE_CHANNELS |
		MMS_EVALUATION_CAP_MORPH_WEIGHTS;
	MmsResult result, released;

	if (!host || !host->queryService || !out)
		return MMS_E_ARGUMENT;
	result = host->queryService(host->context, name, 1, 0,
		(uint32_t)sizeof(api), &api);
	if (result != MMS_OK)
		return result;
	result = api.getCapabilities(api.context, &caps);
	if (result != MMS_OK)
		return result;
	if ((caps.flags & channels) != channels)
		return MMS_E_UNSUPPORTED;
	result = api.createSourceChannels(api.context, &query, channels, &source);
	if (result != MMS_OK)
		return result;
	result = api.sampleMorph(api.context, source, morph, time, &sample);
	released = api.release(api.context, source);
	if (result != MMS_OK)
		return result;
	if (released != MMS_OK)
		return released;
	*out = sample;
	return MMS_OK;
}
```

持续采样时，创建仍在 UI 线程完成。后台线程可调用 `describeSourceChannels`、`morphAt`、`sampleMorph`、`retain` 和 `release`。失败时输出保持原值，调用方不得使用失败调用的缓冲区作为新结果。

## 保留内存与句柄额度

`getCapabilities` 返回当前服务的字节额度和单插件句柄额度。1.0 至 1.4 共用以下限制，通道组合不会获得额外额度。

| 范围 | 上限 |
| --- | --- |
| 单份快照的保留字节 | 64 MiB |
| 单插件实例的保留字节 | 128 MiB |
| 同一个服务实例的全部保留字节 | 256 MiB |
| 单插件实例的通道来源、场景来源及帧句柄合计，包含 `retain` | 128，对应 `maxSources` |
| 同一个服务实例的上述三类句柄总数 | 1024，1.0 能力结构没有单独的全局句柄字段 |

`retainedBytes` 是宿主计入额度的保留量，包含所选通道的动作快照、骨骼与表情记录、IK 与选择器记录、父级身份映射、宿主数据及服务索引的计费。索引节点和部分所有权开销按保守额度计入。该值不是进程精确堆占用，也不是捕获期间的峰值内存。

捕获期间的临时容器、插件自身缓冲区和 MMS 的其他数据不受上述保留额度约束。`maxRetainedBytes` 只限制本次快照最终保留的计费量，不能作为进程内存上限。

多个 `retain` 句柄共享快照，不重复计入其保留字节。最后一个句柄释放后，已经获准执行的采样仍持有数据。只有这些采样也结束时才归还该份快照的字节额度。

## 停止与句柄寿命

句柄只属于创建它的服务和插件实例。其他插件不能读取、保留或释放该句柄，传给其他服务也没有意义。输出采样数据是调用方持有的副本，不依赖句柄继续存活。

插件进入停止阶段后，服务保留已有句柄并拒绝新的创建、描述、枚举、采样、保留及能力查询。此时只有 `release` 仍可用于清理。宿主不会代替插件自动释放这些源句柄。

此规则也适用于 1.1 至 1.4 的追加入口。所有通道的执行中采样共同保留源，释放最后一个句柄不会使已接纳的采样失效。显示或父级采样尚未结束时，宿主仍保留服务上下文和插件 DLL。

已经获准执行的采样可以完成并写回结果。停止阶段开始前已启动的捕获也可以结束内部工作，但不会再发布新句柄，创建调用返回 `MMS_E_NOT_READY`。已有句柄和执行中的捕获、采样会阻止相关宿主上下文卸载。

插件停止逻辑负责取消后续工作、等待后台线程结束并释放全部句柄。只有所有使用者都结束后，才能丢弃缓存函数表。宿主保活不代替线程退出，也不允许插件最终卸载后继续调用函数表。

## 错误码

服务函数失败时不修改输出，不发布部分快照。多个条件同时无效时，不保证错误码优先级。

| 结果 | 含义 |
| --- | --- |
| `MMS_E_ARGUMENT` | 空输出、无效输入头、非零查询 `flags` 或 `reserved`、空对象 ID、零 `generation`、零或未知位的通道掩码、超过单份保留或单次工作区上限的预算参数、无效或越界时间、捕获数据无效 |
| `MMS_E_THREAD` | 在非 UI 线程调用 `createSource`、`createSourceChannels` 或 `createSceneSource`。服务查询本身也要求 UI 线程 |
| `MMS_E_NOT_FOUND` | 未知、已释放或属于其他插件的源句柄，骨骼或表情的 ID 或序号不存在，IK 或选择器序号不存在，或创建时未找到对象 |
| `MMS_E_STALE` | 创建时源模型引用已过期，所选显示通道或场景来源的可达关键帧引用无效目标模型或骨骼，或场景骨架定义无效。包括未来关键帧。不会使既有冻结快照失效 |
| `MMS_E_UNSUPPORTED` | 创建时对象类型或所选通道不支持，读取源未捕获的通道，采样骨骼缺少 `MMS_EVALUATION_BONE_LOCAL`、场景捕获器未配置，或句柄载荷类型与入口不匹配 |
| `MMS_E_NOT_READY` | 插件已进入停止阶段，或宿主尚未就绪、正在变更场景 |
| `MMS_E_BUSY` | 创建重入、编辑导航暂不可用、句柄数量或标识序列耗尽 |
| `MMS_E_MEMORY` | 保留字节或并发工作区预留额度不足、计费运算溢出或内存分配失败 |
| `MMS_E_FAILED` | 宿主未提供有效采样实现，采样结果出现非有限值、超出字节范围的显示或 IK 值、无效父级身份、窗口或标志，或发生内部异常 |

服务查询还可能因服务未开放或 ABI 版本不匹配而失败。查询的主版本不同或要求不支持的次版本时，返回 `MMS_E_VERSION`。查询失败时，调用方不能使用未取得的函数表。三个创建入口的查询结构均要求 `1, 0` 头，错误版本返回 `MMS_E_ARGUMENT`，不等同于服务查询的版本错误。

本服务只依赖 CPU 路径，不要求特定显卡厂商或新系统图形接口。Win7 SP1 x64、CPU 基础路径及 AMD 兼容要求不变。
