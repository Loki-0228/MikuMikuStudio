# 冻结网格导出

在宿主 UI 线程查询 `queryService("mms.mesh.export", 1, 0, ...)`，取得 Windows x64 上 32 字节的 [`MmsMeshExportApiV1`](include/mms/mesh_export.h)。`getCapabilities` 返回 Alembic、帧提供者、样本数和工作区上限。插件可以在工作线程调用 `writeAlembic`，宿主从冻结来源读取数据并写出 Ogawa ABC 文件。

## 来源与采样

1. 通过 `mms.scene.evaluate` 1.5 捕获网格场景来源，或通过 1.20 捕获可覆盖负帧的网格场景来源。先在 UI 线程完成捕获，再将句柄交给导出线程。来源与导出须属于同一个插件实例。 [冻结网格与有符号求值](evaluation.md)
2. 填写 `MmsAlembicExportV1`，传入绝对 UTF-8 `.abc` 路径和要导出的模型索引。`modelIndices` 使用 `uint32_t`、四字节步长和 `recordVersion = 1`。有类型的空跨度选取全部模型，重复或越界索引会被拒绝。模型索引与 `sceneModelAt` 对齐。
3. `firstFrame` 按原生 30 fps 时间轴指定起点，`samplesPerSecond` 范围为 1–120，`sampleCount` 包含起点。第 `i` 个样本的时间是 `firstFrame / 30 + i / samplesPerSecond` 秒。宿主使用精确的有理时间，允许负帧、跨零和分数帧。工作区超限会拒绝写入；`maxWorkspaceBytes = 0` 使用能力表中公布的上限。

每个有三角形的模型输出一个 `model_<索引>` PolyMesh。对象属性包含冻结的对象 ID 和代次，材质分段对应 `material_<索引>` 面集。每个样本保存顶点位置、法线、主 UV 和可见性。坐标与菜单的 ABC 导出一致，使用右手系、Y 向上，并翻转 MMD 的 Z 和 UV 的 V。导出范围是场景求值服务提供的模型网格。

## 插件提供物理帧

默认由宿主按指定时间求值。也可提供 `MmsMeshExportCallbacksV1.frame`，用同一冻结来源求值后把帧句柄交给宿主。宿主校验来源、时间和网格数据。回调返回 `MMS_OK` 后该句柄归宿主释放，后续校验失败也会释放。回调失败时句柄由插件处理。

回调在调用 `writeAlembic` 的线程运行。当前 `mms.physics.simulation` 的刚体域操作要求 UI 线程。回调直接推进刚体域时，从 UI 线程调用导出，或由插件调度生成帧并将句柄交给导出线程。 [物理后的骨架与网格帧](physics-simulation.md#14-求值物理后的骨架和蒙皮网格)

## 取消与发布

进度回调在第一个样本前收到 `completed = 0`，之后每完成一个样本调用一次。最后一次回调仍可返回 `MMS_E_CANCELLED`，临时文件会被清理。回调和请求内容只在同步调用期间借用。每个插件实例同一时间可执行一次导出。

宿主完成采样及归档后发布目的文件，成功才写入 `MmsMeshExportResultV1`。覆盖已有 ABC 时使用 `MMS_MESH_EXPORT_REPLACE`。宿主验证导出开始时记录的目标状态，其他进程在发布前创建或修改目标时返回 `MMS_E_CONFLICT`。取消、数据校验失败或预算不足时，已存在的目标和结果结构保留原值。导出写入独立文件，工程状态、播放位置和撤销历史保留。

## 1.1 宿主网格导出作业

在 UI 线程查询 `queryService("mms.mesh.export", 1, 1, ...)`，取得 64 字节的 `MmsMeshExportApiV1_1`。前 32 字节保留 `base` 入口，可继续调用同步导出。启用 ABC 的 1.1 宿主在能力表中报告 `MMS_MESH_EXPORT_JOBS`。作业的四个入口都可从插件工作线程调用，句柄只属于提交它的插件实例。

- `submitAlembic` 验证请求，复制路径和模型选区，保存目的文件状态并保留冻结来源。提交成功后即可释放原来源句柄和请求内存。宿主在一个后台线程按入队顺序执行，直接读取冻结的模型网格。需要插件提供物理帧时，使用同步的 `base.writeAlembic`。
- `queryJob` 写入 32 字节的 `MmsMeshExportJobInfoV1`。`state` 依次报告排队、运行、发布和终态，终态为成功、取消或失败。`completed` 和 `total` 是已完成及请求的样本数，`meshes` 是成功发布时写出的模型网格数。终态前 `result` 为 `MMS_E_BUSY`，终态时为 `MMS_OK` 或具体错误，例如目标冲突或工作区预算不足。
- `cancelJob` 立即取消排队的作业。运行中的作业在进度检查处响应，状态的 `flags` 包含 `MMS_MESH_EXPORT_CANCEL_REQUESTED`。进入发布阶段后取消返回 `MMS_E_BUSY`。重复取消已取消的作业返回 `MMS_OK`，取消已成功或失败的作业返回 `MMS_E_CONFLICT`。
- `releaseJob` 释放终态句柄，其他状态返回 `MMS_E_BUSY`。宿主在插件停止前取消并回收其作业。已进入发布的作业先结束发布，再执行停止回调。

每个实例可同时持有一项未结束的作业，或执行一次同步导出。每实例最多保留 `MMS_MESH_EXPORT_MAX_CLIENT_JOBS` 项记录，当前宿主全局上限为 64 项，计入尚未释放的终态记录。宿主开始写入时核对提交时的目的文件状态，发布时再次核对，并按同步导出相同的规则处理冲突。队列导出仅使用冻结来源和宿主代码，插件停用期间无需运行插件提供的采样函数。

## 1.2 宿主后台仿真网格导出

在 UI 线程查询 `queryService("mms.mesh.export", 1, 2, ...)`，取得 72 字节的 `MmsMeshExportApiV1_2`。前 64 字节保留 1.1 的入口，能力表增加 `MMS_MESH_EXPORT_PHYSICS_JOBS`。`submitPhysicsAlembic` 也须在 UI 线程调用。提交使用 104 字节的 `MmsSimulatedAlembicExportV1`，包含原 ABC 请求及插件持有的工程刚体域、起始状态和预滚帧数。域和冻结网格来源必须来自同一场景代次及修订。提交后可销毁原域并释放原来源句柄。[工程刚体域](physics-simulation.md#11-从工程捕获刚体和关节)

域状态对应 `firstFrame - preRollFrames`。求解频率须能被 30 和 `samplesPerSecond` 整除，保证每个输出点落在固定子步边界。求解器在每个子步的结束时刻读取冻结的运动学骨骼和 PMX 冲量，按输出时刻回写私有骨骼场景并蒙皮。预滚为零时直接采样起始状态。起点小于零时需要有符号网格来源。一个作业使用的子步数为 `preRollFrames × ticksPerSecond / 30 + (sampleCount - 1) × ticksPerSecond / samplesPerSecond`，受独立物理烘焙的 `maxTicks` 限制。[固定子步和预算](physics-simulation.md#16-宿主后台刚体烘焙)

查询、取消和释放复用 1.1 的作业句柄。`completed` 计入已经写入暂存文件的输出样本，预滚阶段为零。宿主在预滚和输出间的每个物理子步检查取消，并在文件发布前清理取消的作业。配对错误、预算或目标冲突按各自错误码返回。ABC 仍包含冻结模型的三角网格，姿态来自独立刚体域。工程数据、播放头和撤销历史保留。

## 1.3 工程网格缓存候选与发布

在 UI 线程协商 `mms.mesh.export` 1.3。88 字节的 `MmsMeshExportApiV1_3` 保留 1.2 前缀，能力位为 `MMS_MESH_EXPORT_PROJECT_CACHE`。`submitProjectCache` 接受 80 字节的 `MmsProjectMeshCacheRequestV1`。`firstFrame` 和 `lastFrame` 是包含端点的非负整数帧，采样率可选 30、60、90 或 120。`domain = 0` 时从冻结网格采样，预滚及初始状态字段须为零。提供独立刚体域时，沿用 1.2 的同源校验、时钟对齐和预滚规则。模型编号沿用冻结来源，按原工程槽位绑定缓存。

作业在宿主私有目录生成候选。`queryJob` 的成功状态表示候选已就绪，`releaseJob` 可丢弃未发布的候选。每个候选文件的上限为 64 MiB，全局最多同时持有八个候选，含运行中和已就绪的候选。工作区、作业句柄额度、取消和停用回收沿用 1.1。

在 UI 线程调用 `publishProjectCache`，宿主校验场景代次、修订、模型身份、顶点数量及提交时的缓存版本。过期候选返回 `MMS_E_STALE`。发布把所选模型作为一条本体历史记录写入，成功后保留作业状态供查询，重复发布返回 `MMS_E_CONFLICT`。保存 PMM 时沿用相对路径的 `.mdsmesh.abc` 旁文件。缓存区间从首帧起，到末帧后的下一帧前结束。

1.3 发布原生模型源层的顶点位置及法线，运行时按源顶点号覆盖。材质、拓扑、可见性和现有 FX 分配继续由工程控制。DX9 和原生 DX12 都能回放带区间的模型源顶点缓存。原生 DX12 视口回调和已选入原生导出的插件会收到同一份回放后的网格。区间外恢复实时求值。原生附件缓存、导入的 Alembic 和实时 FBX 也进入 DX12 回调。完整模型网格替换和旧效果层缓存继续使用 DX9 回放。

## 1.4 工程附件网格缓存候选

在 UI 线程查询 `mms.mesh.export` 1.4 和 `MMS_MESH_EXPORT_ACCESSORY_CACHE`。96 字节的 `MmsMeshExportApiV1_4` 保留 1.3 前缀。`submitAccessoryProjectCache` 接受 64 字节的 `MmsAccessoryProjectMeshCacheRequestV1`。用 `accessorySources` 提交 1 到 32 个插件持有的 [1.35 附件网格源句柄](evaluation.md#135-冻结附件网格帧)，一项对应一个附件。同批提供一个同工程代次、修订及历史版本的冻结场景源。提交后插件可释放输入句柄。

范围使用包含端点的非负整数帧，采样率可选 30、60、90 或 120。后台依照冻结的外亲骨架和附件几何生成局部空间缓存。原有附件放置、可见性与材质分配仍由工程控制。范围外继续使用原始网格、导入的 Alembic 或实时 FBX。再次发布替换同一附件先前生成的区间缓存，原始几何来源继续可用。

作业校验工作区、候选文件大小和句柄额度。`queryJob` 的 `meshes` 对附件作业报告已写入的材质网格段数。沿用 `cancelJob`、`releaseJob` 和 `publishProjectCache`。发布一次安装同批全部附件，进入一条本体历史记录。发布前校验工程、目标身份及缓存修订。期间另存为新工程名可能使候选过期，可重新捕获并提交。PMM 保存原始缓存映射及独立的附件区间缓存映射。

## 1.5 工程播放物理网格缓存候选

在 UI 线程查询 `mms.mesh.export` 1.5。104 字节的 `MmsMeshExportApiV1_5` 保留 1.4 前缀并报告 `MMS_MESH_EXPORT_PLAYBACK_CACHE`。`preparePlaybackProjectCache` 接受 64 字节的 `MmsPlaybackProjectMeshCacheRequestV1`。`source` 是当前工程修订的冻结网格来源，`modelIndices` 沿用 1.3 的索引和跨度。所选模型共享一次场景物理求值，其他模型也参与碰撞和关节求解。

宿主从工程零帧重建私有播放世界，用内置 CPU 求解器根据工程的重力、动画和求解频率推进。关闭预览物理时按播放物理模式 2 求解。输出使用 native 蒙皮、PMX 顶点形变和软体当前位置及法线。采样阶段无需图形设备回读，也无需插件回调。依据当前工程生成缓存，现场世界、播放头和工程历史保持原值，直到显式发布。

区间包含非负首尾帧，采样率可选 30、60、90 或 120。首尾帧及每个输出时间都须落在工程物理子步边界，未对齐时返回 `MMS_E_UNSUPPORTED`。`maxSimulationTicks` 必须介于 1 和 `getCapabilities.maxSamples`，计入从零帧开始的预滚和整个输出区间。超过调用方指定的子步数返回 `MMS_E_ARGUMENT`。工作区额度同时覆盖场景复制、滚动物理姿态、蒙皮及归档，候选文件沿用 64 MiB 上限。

此入口同步生成候选。返回 `MMS_OK` 后，`queryJob` 立即报告 `SUCCEEDED` 和样本数。调用方可释放网格来源，随后通过 `publishProjectCache` 把同批模型缓存作为一笔工程历史提交，或用 `releaseJob` 丢弃候选。发布会重新校验工程修订、对象身份及缓存修订，沿用 1.3 的撤销、保存和区间回放。
