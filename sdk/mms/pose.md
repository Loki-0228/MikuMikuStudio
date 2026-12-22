# 当前姿态、骨骼键、表情权重、表情键与显示键

[`mms.pose` 1.0](include/mms/pose.h) 供数值面板读取和修改当前未注册的局部姿态，也能联动已有骨骼关键帧与未注册表情权重。它可以访问非活动模型和未选中的骨骼。读取和提交都在 UI 线程执行。回调结束后，宿主不保留插件的参数指针。

| 操作 | 授权 | 结果 |
| --- | --- | --- |
| `readLocalBones` | `pose.read`、`pose.edit`、`pose.batch.edit`、`pose.keys.edit` 或 `pose.flags.edit` | 当前帧的局部位移、原始四元数、编辑和物理字节、物理备份、读数来源及可选的骨骼 ID |
| `applyLocalBones` | `pose.edit` 及 `ui.command` | 在本插件的直接命令回调内同步提交一个模型的一批编辑 |
| `readBoneKeys` | 同 `readLocalBones` | 单个模型所有可达的已注册骨骼键，保留原始槽号、链接和数据 |
| `readMorphKeys` | 同 `readLocalBones` | 单个模型可达的已注册表情键，保留根键、原始槽号、链接、权重和选择字节 |
| `readLocalMorphs` | 同上 | 当前本地表情权重和采样头 |
| `readTrackStates` | 同 `readLocalBones` | 一次读取显示与 IK 配置、骨骼、表情的播放游标和活动字节，以及骨骼和表情各列是否存在 |
| `readDisplayKeys` | 同 `readLocalBones` | 已登记的显示与 IK 配置键、IK 开关和按外部父绑定顺序排列的索引对 |
| `previewDisplayKeys` | 与 `readLocalBones` 相同 | 计算单个模型在播放头处的可见性、IK 和外亲生效区间，保留未登记的实时草稿 |
| `applyDisplayKeys` | `pose.keys.edit` 及 `ui.command` | 在已有显示键上修改可见性、指定 IK 开关和外部父绑定，跨模型合并为一次撤销 |
| `applyPoseBatch` | `ui.command` 和对应写权限 | `pose.batch.edit` 提交局部姿态、对应骨骼键和局部表情权重，`pose.flags.edit` 修改编辑标记，`pose.keys.edit` 修改登记表情键。按所用通道组合授权 |
| `applyMorphKeys` | `pose.keys.edit` 及 `ui.command` | 按采样槽号提交登记表情键、选择和链接 |
| `applyBoneKeys` | `pose.keys.edit` 及 `ui.command` | 按采样槽号成批修改已注册骨骼键、选择及链接 |

`selection.members.read` 只允许读[成员与编辑标记](selection.md)，不会授予上述权限。需要采样已注册动作或取得求值后的矩阵时，见[求值服务](evaluation.md)。需要替换关键帧时，见[编辑事务](edit.md)。

## 读模型和范围

通过 `mms.scene.describeLiveObjects` 和 `readLiveObjects` 或 [`mms.selection.readModelMembers`](selection.md) 取得 `MmsObjectRef`。先清零结构，再初始化 `MmsLocalPoseViewV1.h`、`object` 和 `modelSlot`。知道槽位时指定它，未知时填 `UINT32_MAX`，宿主会寻找唯一匹配的模型。对象代次或指定槽失效返回 `MMS_E_STALE`，自动查找遇到重复身份返回 `MMS_E_CONFLICT`。

先以 `nullptr, 0, 0, nullptr` 查头。也可传入长度为 `count` 的数组直接请求从 `first` 开始的连续区间。注意参数顺序是 `poses, count, first, ids`。最后一个参数可为空。提供 ID 数组时，返回同一范围内各骨骼的稳定元素 ID。所有输出必须彼此独立、对齐且容量足够。区间越界、空数组搭配非零数量或重叠输出返回 `MMS_E_ARGUMENT`。读取失败保留原输出。工作线程只能使用已经复制的结果。

- 每次读都返回最新的 `projectEpoch`、`sceneRevision`、`frame`、`physicsMode`、`modelSlot`、`boneCount` 和 `flags`。帧号有符号。一次读取中的元素来自同一个采样点。不同调用之间值可能在同一帧内变化。
- 只需当前帧和播放物理模式时，将 `object` 全部置零、`modelSlot` 设为 `UINT32_MAX`，传入 `nullptr, 0, 0, nullptr`。空工程也可查询。返回的骨骼数和头标志均为零，此头不能用于编辑。
- `translation` 是局部位移，未加父子骨骼静止位置之差。`rotation` 为 xyzw 四元数，保留源分量和符号。读取不会执行欧拉转换、归一化、场景求值或刷新。
- 仅当 `flags & MMS_POSE_HAS_EDITS` 时 `edited` 有效。非零表示该骨骼当前有编辑标记。`physicsDisabled` 和 `hasRigidBody` 是宿主骨骼上的原始物理字节。没有编辑数组时仍可读位移和旋转，编辑命令不可用。
- x64 下函数表 64 字节，模型头 72 字节，逐骨骼结果 64 字节，编辑行 120 字节，键集合头 80 字节，逐键结果 68 字节。表情头 72 字节、组合命令 56 字节、模型行 80 字节、骨骼行 128 字节、标记行 72 字节、表情行 12 字节。键池命令 32 字节、模型行 96 字节、差量行 136 字节。获取服务时传 `major=1, minor=0` 和完整表大小。使用旧布局的插件须用现有 1.0 头重新编译。

## 读取已注册的骨骼键

将 `MmsBoneKeySetV1` 清零，设置 `h`、非空的 `object` 和 `modelSlot`，槽位的约定同上。调用 `readBoneKeys(api.context, &set, nullptr, 0)` 得到头。按 `set.keyCount` 分配 `MmsRegisteredBoneKeyV1` 数组，传入数组和行数再次读取。没有骨骼时只读头即可。调用者也可以复用已有的足够大的数组，直接读取一次。

- 每次成功都会返回本次采样的头。只访问返回的 `keyCount` 行。`slotCount` 为最大可达槽号加一，空表为零。`capacity` 是底层池的槽位上限。稀疏池中这三个数可能都不同。数组下标与槽号没有一一对应关系。
- 各骨骼按索引升序排列，每条链从 `slot == boneIndex` 开始，后续帧号严格递增。`next == 0` 表示链尾，根槽和 `previous` 均允许为零。`frame` 在头中是当前编辑帧，在行中是注册帧。位移、xyzw 四元数和内存顺序的 16 个插值字节按原值返回。`selected`、`physicsDisabled` 保留原始字节，保留位清零。槽位占用由可达性确定。
- `poolGeneration` 标识键池的分配代次，扩容可以保持该值，同一槽的内容也可能改变。跨次读取需要检查对象、工程、场景修订、帧和键池代次。依赖某个键的操作还要复核该键的链接与数据。后台只能使用自己持有的副本。
- 缓冲区太小返回 `MMS_E_MEMORY`，重新查询即可。数组和头必须对齐且互不重叠。有骨骼但缺少可验证的键池时返回 `MMS_E_NOT_READY`。越界、反向链接冲突或帧序错误返回 `MMS_E_CONFLICT`。失败时头和行均保持原样。

`applyLocalBones` 只改未注册姿态。读取键的权限不授予改键能力。参见[原版文件对照与旧菜单提交边界](../../docs/records/abi-registered-bone-keys-2026-12-17.md)。

## 读取已注册的表情键

初始化 `MmsMorphKeySetV1` 的 `h`、`object` 和 `modelSlot`。唯一模型可指定 `UINT32_MAX` 请求解析槽位。调用 `readMorphKeys(api.context, &set, nullptr, 0)` 取得数量，再以 `keyCount` 行的 `MmsRegisteredMorphKeyV1` 缓冲读取。缓冲足够大时可直接读一次。每次以返回的头和实际行数为准。

- `morphIndex` 是当前模型中的表情索引。每条链以同号根槽开始，包含 PMD 基底与没有显示行的表情。按表情索引、链内帧序依次返回。槽 0 可作为根槽和前驱，`next == 0` 表示链尾。`keyCount` 只计可达行，`slotCount` 是最大可达槽加一，`capacity` 是池容量。空模型的三个计数和池代次均为零。
- `weight` 是登记的有限浮点值，保留范围外数值。`selected` 保留原始字节。未登记的本地权重另读 `readLocalMorphs`，两组读数应核对模型身份、槽、工程、修订、当前帧和池代次。槽号仅用于同一次采样。需要负帧或按范围编辑时，使用[表情动作服务](evaluation.md)。
- 调用必须在 UI 线程。后台只持有自己的副本。缓冲不足返回 `MMS_E_MEMORY`，缺少可验证的键池返回 `MMS_E_NOT_READY`，链接、帧序或权重无效返回 `MMS_E_CONFLICT`。失败时头和行保持不变。

[文件与回调证据](../../docs/records/abi-registered-morph-keys-2026-12-17.md)区分登记值、预览和按旧行号点击的差异。

## 修改已登记的表情键

普通插件申请 `pose.keys.edit` 和 `ui.command`，在 UI 命令回调中调用 `applyMorphKeys`。普通申请将 `source` 置零。一次提交仅编辑表情键。需要同时修改局部权重、骨骼或编辑标记时，使用下文的 `applyPoseBatch`。

1. 用 `readMorphKeys` 读取每个模型的头和可达链。将每个原头完整复制到 `MmsMorphKeyModelEditV1.expected`。按模型槽严格递增排列，最多 255 个模型。
2. 为每个模型提供非空的 `MmsMorphKeyDeltaV1` 数组。每个槽只列一次，按槽严格递增，所有数组合计不超过 64 MiB。`before` 逐字段匹配本次读数，包括权重位模式及原始选择字节。`after` 保留原始选择或写 0、1。权重必须有限，允许超出 0 至 1。保留字段一律清零。
3. 插入时将 `before.slot` 设为 `UINT32_MAX`，删除时将 `after.slot` 设为该值，缺失端其余字段清零。只能使用容量内未占用的非根槽。完整提交受影响的邻接链接，保持轨道归属、双向链接和严格帧序。根槽固定在帧零并保留原前驱。PMD 基底只读。需要负帧、扩大容量或按范围改写时使用[表情动作服务](evaluation.md)。
4. 填入 `MmsMorphKeyBatchV1` 的标准头、模型数及数组，调用 `applyMorphKeys(api.context, &batch)`。全部模型共同提交一次。旧样本返回 `MMS_E_STALE`，无效链返回 `MMS_E_ARGUMENT`。失败或无变化均保留重做。成功后重新取样。只改选择不重置物理。修改登记值保留用户偏离原求值的局部权重。

## 修改已注册的骨骼键

仅在模型模式下，从插件自己的直接 UI 命令回调调用 `applyBoneKeys`。声明 `pose.keys.edit` 和 `ui.command`。这项写权限包括表内读取，其他姿态写入需分别授权。普通插件把 `source` 填 0。受信桥必须提供本次命令的可写来源凭证。

1. 以最后一次成功读取的完整 `MmsBoneKeySetV1` 设置 `expected`。保留实际槽号、对象和代次。每个模型至少提供一项变化，按模型槽递增排列，最多 255 个模型。所有差量行合计最多 64 MiB。把请求头初始化为当前结构大小和版本 1.0，保留字段清零。
2. 按**槽号**递增排列 `MmsBoneKeyDeltaV1`。修改已有键时，`before` 复制原行，`after` 复制后改动所需字段。同槽须保留骨骼归属。只改选择时也要传完整的两行。载荷更新保留未请求更改的当前选择。删除或主动改选时会核对旧选择。
3. 插入时把 `before` 清零后仅设 `slot = UINT32_MAX`，在 `after` 指定本次容量内的空槽和完整行。删除时反过来。必须同时提交所有受影响的前后链接。根槽不得删除、改时或改写前驱。新帧须严格递增。不能通过接入未声明的空闲行恢复旧数据。
4. 位移、四元数须有限。改变四元数时长度平方在 1e-12 到 1e12 之间，按原值保存。改变的插值字节限 0 到 127，改变的选择和物理停用字节限 0 或 1。写入使用宿主既有的曲线和物理更新规则。
5. 函数同步返回，参数和数组只需在调用期间有效。任意模型或行校验失败时均不发布。过期后重新读取并确认目标。成功的非空操作共用一条历史，空操作保留重做。提交后重新读取，不跨次使用旧槽号。

以第 1 根骨骼的链 `1 → 4 → 5 → 6` 为例，删除槽 5 时提交三行。槽 4 的 `after.next` 为 6，槽 5 的 `after` 为缺失行，槽 6 的 `after.previous` 为 4。见[实测用例](../../docs/records/abi-bone-key-batch-2026-12-17.md)。

## 读取播放游标与活动标记

需要显示每一轨当前指向哪个键时，在宿主 UI 线程调用 `readTrackStates`。只读工具申请 `pose.read` 即可。初始化 `MmsPoseTrackViewV1` 的标准头、模型对象和 `modelSlot`，保留字段置零。传 `UINT32_MAX` 可按对象解析唯一模型槽。模型已知时指定槽可以避免搜索。

1. 传 `nullptr, 0` 取得头。头内的 `display.cursor` 和 `display.active` 是显示与 IK 配置轨道的播放游标和活动字节，即使没有骨骼和表情也会返回。该轨道不占数组行。游标不能用于寻址，也不能用来推断当前模型是否可见。以足够宽的整数计算 `boneCount + morphCount`。也可以复用已知长度的行缓冲，直接请求一次完整读取。
2. 传入调用方的 `MmsPoseTrackStateV1` 数组和行容量。前 `boneCount` 行按骨骼索引排列，后 `morphCount` 行按表情索引排列。成功时以本次复制返回的头为准。容量不足返回 `MMS_E_MEMORY`，头和数组保持原值。输入头、输出行不能重叠。
3. 分别检查 `MMS_POSE_HAS_BONE_CURSORS`、`MMS_POSE_HAS_BONE_ACTIVE`、`MMS_POSE_HAS_MORPH_CURSORS`、`MMS_POSE_HAS_MORPH_ACTIVE`。缺失列返回零，空轨道族的标志和池代次都为零。槽号 0 可以有效，活动标记为 0 时也可能保留先前的槽。活动字节按原值返回。
4. 需要键内容时，核对两次读取的对象、模型槽、工程代次、场景修订、帧和对应的 `bonePoolGeneration` 或 `morphPoolGeneration`，再在 `readBoneKeys` 或 `readMorphKeys` 的可达行中同时匹配轨道索引与槽号。游标本身不能证明该槽仍属于这条轨道。

播放可在同一帧及同一修订内改变这些值。每次需要当前状态时重新采样。读取不会推进播放，不会生成历史。可以把自有副本交给后台线程。后台直接调用返回 `MMS_E_THREAD`。轨道状态只读。

`reserved` 和 `reserved2` 输入均须为零。`displayPoolGeneration` 标识显示键池，可与 `readDisplayKeys` 对照。`keyframeSlotCursor` 是骨骼、表情、显示登记共用的有符号搜索起点。它可能落在另一个池的范围，甚至等于容量。读取时保留原值。不能用它寻址、选择轨道或判断槽是否空闲。

## 读取已登记的显示与 IK 配置键

面板要列出可见性、IK 开关或外部父绑定随帧的变化时，可通过 `readDisplayKeys` 读取一个模型的整条登记链。只需要当前求值结果时，可使用[求值服务](evaluation.md)。

1. 初始化 `MmsDisplayKeySetV1` 的标准头、模型对象和 `modelSlot`，保留字段清零。槽可以为 `UINT32_MAX`。三组输出都传 `nullptr, 0` 查询计数。未建池时容量、键数、槽范围和代次均为零，仍返回模型的两列宽度。非空池没有可验证的代次时返回 `MMS_E_NOT_READY`。
2. 以 64 位计算所需容量。按顺序准备 `keyCount` 个 `MmsRegisteredDisplayKeyV1`、`keyCount * ikCount` 个字节、`keyCount * parentCount` 个 `MmsDisplayParentV1`。各组容量以相应的元素数计，零容量搭配空指针。头及三个区间必须对齐且互不重叠。失败时全部输出保持原样。容量不足返回 `MMS_E_MEMORY`，可重新查询并按最新计数重试。
3. 读取成功后以新头为准。数组按链序排列，从第 0 槽的根键开始。`slotCount` 是最高可达槽加一，`capacity` 是池容量。第 `i` 行的 IK 字节从 `i * ikCount` 开始，父对从 `i * parentCount` 开始。两列都按行号定位，跳过池中空洞。
4. 逐行检查 `MMS_DISPLAY_KEY_HAS_IK` 和 `MMS_DISPLAY_KEY_HAS_PARENTS`。宽度为零或缺少数据的列清除标志。缺失列对应的输出区间填零。显示、选中和 IK 字节按原值返回。`modelIndex` 和 `boneIndex` 保存登记时的有符号索引，包括未绑定值。它们不能替代跨工程、跨调用的对象身份。

读取播放状态与登记键时，核对工程代次、模型身份、模型槽、场景修订、当前帧及相应池代次。只在可达键中查找所需槽。两次读取之间可能发生播放、预览或新的登记，需要当前值时重新读取。此入口只提供读取能力。

## 修改已登记的显示配置

在普通插件自己的直接命令回调中调用 `applyDisplayKeys`。模型编辑模式下，按 `modelSlot` 严格递增地提交 `MmsDisplayKeyModelEditV1`。每个模型的 `expected` 使用最近一次完整读取的头。每项修改的 `expected` 使用同次读取的整行，包括选中原字节、链接和列标志。模型内按 `(expected.slot, field, index)` 严格递增排列，不能重复修改同一列。槽号与行号的区别见上节。

| `field` | `index` | 需要填写的前后值 |
| --- | --- | --- |
| `MMS_DISPLAY_EDIT_VISIBLE` | 0 | `before` 为行内可见性，`after` 为新值 |
| `MMS_DISPLAY_EDIT_IK` | IK 列序号 | `before` 取自该行的 IK 数组，`after` 为新值 |
| `MMS_DISPLAY_EDIT_PARENT` | 外部父列序号 | `beforeParent` 与 `afterParent` 是两侧的有符号索引对。若对应侧是模型骨骼，同侧的 `beforeObject`、`beforeBone` 或 `afterObject`、`afterBone` 必须给出模型身份和骨骼 ID |

所有未用字段及保留位均清零。原始字节保持原样时允许沿用，改变可见性或开关时只接受 0、1。父项模型号为 `-1` 时继承，`-2` 时选择地面，这两类目标的对象和骨骼 ID 全零。新写入的此类骨索引允许 0 或 -1。绑定模型骨骼时用同一工程的模型对象和槽号调用 `readLocalBones`，按骨索引取回稳定 ID。对象代次、骨 ID 和两个索引必须同时吻合。按槽对当前对象重新猜测旧身份可能把修改提交到错误的目标。

普通插件的 `source` 为 0。受信桥提供当前命令的可写来源。模型数不超过 255，所有模型合计的修改数组最多 64 MiB。宿主复制输入，检查完整链、可达性、帧、代次、修订、原值和存储隔离。批中任一项过期或无效时整批不写入。发生 `MMS_E_STALE` 时重新取样并确认目标。界面捕获或输入事务期间不提交。

## 在参数面板预览显示配置

`previewDisplayKeys` 在 UI 线程同步求值。插件保存自己的输入草稿，调用前先通过 `readDisplayKeys` 确认目标和列宽。把同一模型的修改按提交时的顺序放入 `MmsDisplayKeyModelEditV1`。基线查询传 `count = 0` 和空指针。每次预览都相对原始登记值提交完整候选，连续调用不会累加。丢弃草稿即可取消，确认时使用同一组差异走上节的受控命令。

输出头初始化为 `MmsDisplayKeyPreviewV1 result{{sizeof(result), 1, 0}}`。另提供至少 `expected.ikCount` 个字节与 `expected.parentCount` 个 `MmsDisplayParentStateV1`。容量为零时对应指针必须为空。输入结构、修改数组和三个输出区间均不得重叠。输出容量不足返回 `MMS_E_MEMORY`。工程、对象、场景修订、帧、键池或修改前值过期时返回 `MMS_E_STALE`。任何失败都保留所有输出。

| 输出 | 面板如何使用 |
| --- | --- |
| `activeSlot` | 当前帧或之前最近的登记槽号。负帧返回 `UINT32_MAX`，实时值保持不变 |
| `visible` 和 IK 字节 | 直接使用原始字节。与登记值不同的实时草稿会保留 |
| `parent`、`windowStart` 和 `windowEnd` | 有符号模型与骨索引对，连续生效区间左闭右开，结束值 0 表示没有后续切换 |
| `MMS_DISPLAY_PREVIEW_CHANGED` | 至少一个登记值会变化。相同值不会新增历史 |
| `MMS_DISPLAY_PREVIEW_LIVE_CHANGED` | 当前可见性、IK 或父项及其生效区间会变化。只改未来键也可能改变当前区间的终点 |

调用不发布现场修改，不持有历史事务，不标脏或驱动视口。面板自行呈现返回值。只读插件也可以调用，结果不代表已获得提交许可。提交时仍需复核目标、权限、场景状态和存储隔离。播放状态可以在同一修订下改变，显示实时结果前应重新采样。

提交保持已有选择、帧号、链接、其他列和登记游标。非负播放帧会重新计算受影响的显示状态和父绑定连续时间区间，保留偏离原登记状态的实时草稿。负播放帧只改变登记数据。生效后重新读取，不沿用旧修订。实际修改只产生一笔共同历史，相同值保留重做分支。新增、移除、移动及改选显示键仍需独立的操作。

## 读取未注册表情权重

`readLocalMorphs` 按模型表情索引返回当前权重。用非空 `object`、`modelSlot` 和初始化过的 `h` 请求 `MmsLocalMorphViewV1`，其他字段清零。传 `nullptr, 0` 查询头，有表情时传入至少 `morphCount` 个 `float`。可复用容量更大的数组，未使用的尾部保持不变。数组过短返回 `MMS_E_MEMORY`，与头重叠返回 `MMS_E_ARGUMENT`。有表情却没有可验证的键池时返回 `MMS_E_NOT_READY`。失败保留全部输出。按返回头检查实例、槽位、工程、修订和帧。工作线程只能使用复制的值。

## 组合提交当前姿态、已有键、编辑标记和表情

独立插件在清单声明 `ui.command` 和本次需要的写权限，从自己的直接命令回调调用 `applyPoseBatch`。`pose.batch.edit` 允许修改姿态、原键和表情权重。`pose.flags.edit` 单独授权修改标记。`pose.keys.edit` 授权修改登记表情键。使用多个通道时须有各自的权限，三种写权限均允许读本表。宿主桥需要当前命令的可写来源凭证，普通插件的 `source` 固定填 0。仅在模型编辑模式允许提交。输入捕获、事务占用、回调重入或正在播放时不提交。

1. 以 `readLocalBones`、`readBoneKeys` 、`readLocalMorphs` 和 `readMorphKeys` 取得本次要改的通道。核对各头的 `projectEpoch`、`sceneRevision`、`frame` 一致，并为每个模型保留对象代次与槽位。
2. 构造 `MmsPoseModelEditV1`。模型按 `modelSlot` 严格递增，行按各自索引严格递增。数组非空时附上同次读取的相应 `poolGeneration`。标记和骨骼行共用 `readBoneKeys` 返回的 `bonePoolGeneration`，两者都为空才把它清零。局部权重和登记表情键共用 `morphPoolGeneration`，两者都为空才把它清零。空数组的指针和数量置零。每个模型至少编辑一个通道，最多 255 个模型，四种行的输入总量最多 64 MiB。
3. `MmsKeyedBoneEditV1` 带上当前帧的完整原键、局部位移和 xyzw 四元数原值。`components` 选择 X、Y、Z 或整个旋转。选择位可以独立改变。缺键不创建，曲线独立拥有的轨道不允许这样修改。提交时选中分量同步写入局部姿态与原键。保留有限的原始四元数精度和符号，不要求单位长度。`edited`、插值、物理开关与未选分量不变。此操作不能使用 `MMS_POSE_TAKEOVER`。
4. `MmsMorphWeightEditV1` 指定表情索引、原权重和新权重。按有限浮点数原值提交，允许负数和大于 1 的权重。仅给出权重时登记键保持不变。
5. 需要显式设置编辑标记时，把 `readLocalBones` 返回的完整 `MmsLocalBonePoseV1` 复制到 `MmsBoneEditFlagV1.before`。须有 `MMS_POSE_HAS_EDITS`。填写骨骼索引 `index` 和目标字节 `after`（0 或 1），保留字节清零。按索引填写 `flags` 和 `flagEditCount`。同一骨骼可同时出现在姿态行和标记行，两行均以提交前的读数为准。仅修改标记无需当前帧有键，不会注册键，也不复制物理备份到局部姿态。
6. 任一模型有标记行时，`MmsPoseBatchV1.physicsMode` 填采样头的播放物理模式，其他情况填 0。修改标记可能改变物理读数来源。宿主逐字节核对旧标记、局部姿态、备份及物理状态。清除前须确认确实允许放弃未注册状态。参见[标记修改和原版操作对照](../../docs/records/abi-bone-edit-flags-2026-12-17.md)。
7. 同一批次修改登记表情键时，在相应模型的 `morphKeys` 中提供一个 `MmsMorphKeyModelEditV1`，沿用上文的原始槽和双向链接规则。嵌套 `expected` 与外层模型、池、工程、修订和帧必须一致。`MmsPoseBatchV1.morphKeyCount` 填各模型 `morphKeys->count` 之和，不含权重和骨骼行。未提交表情键时该指针为空且合计为 0。请按当前 1.0 头重新编译并以 `sizeof(MmsPoseBatchV1)` 填写头尺寸。
8. 同一轨道同时给出局部权重与登记键时，权重行决定当前显示值，键行决定动画数据。两者可以不同。显式保持原权重也可阻止当前值被重新采样覆盖。无权重行的轨道沿用原生求值与未登记值保护规则。任一通道失败均不发布，全部成功仅产生一次共同历史。
7. `MmsPoseBatchV1` 携带第 1 步的工程、修订、帧及模型数组。任何目标失效或原值变化都会整批拒绝。收到 `MMS_E_STALE` 后重新读取并核对用户草稿。未改变任何值时保留重做记录。有效修改只生成一笔显式历史，撤销与重做共用宿主命令。含骨骼的历史需在原帧、模型模式回放。插件返回后，宿主不保留调用方指针。

成功返回即可重新读取各通道。需要取消尚未提交的输入时丢弃插件本地草稿。此接口没有跨调用预览，也不派发单独的表情权重事件。参见[命令来源、原子性与回放验证](../../docs/records/abi-pose-batch-2026-12-17.md)。

## 物理读数与显式接管

当播放物理模式为 3、骨骼关联刚体且没有编辑标记时，行内 `flags & MMS_POSE_READOUT_PHYSICS` 有效。此时位置框使用 `backupTranslation`，欧拉角显示从 `backupRotation` 计算。四元数输入仍读 `rotation`。备份为单独采样的原始数值，未启用该标志时可能是旧值。不得将它解释成求值后的世界矩阵。`physicsDisabled` 不参与此显示条件。没有编辑数组时可显示备份，不能提交接管。

例如，面板显示的 X 来自物理备份，而局部 X 已是零。用户主动重置 X 时，将 `components` 设为 `MMS_POSE_TRANSLATION_X | MMS_POSE_TAKEOVER` 并将 `translation[0]` 设为零。宿主保留其余局部分量和全部备份，仅置编辑标记，使读数回到局部姿态。此次操作可撤销。若未请求接管，相同值提交仍保留重做分支。

接管位须与至少一个位移轴或旋转合用。单独使用返回 `MMS_E_ARGUMENT`。来源仍然匹配但当前行不符合接管条件时返回 `MMS_E_CONFLICT`。模式、备份或完整前值在采样后变化时返回 `MMS_E_STALE`。接管和其他骨骼的修改可一次提交，任何一行失败均不生效。

## 同步命令

读取时一次取回 ID 和姿态。编辑行携带同一次采样的 `bone`、绝对 `index` 和完整 `before`。只设置要改的分量掩码和对应目标值。以下代码展示插件在启动后读取一个关节并在稍后的直接命令中提交 X 位移。

```cpp
#include <mms/pose.h>

struct BoneField {
    MmsLocalPoseViewV1 view{};
    MmsLocalBoneEditV1 row{};

    MmsResult Read(const MmsPoseApiV1& api, MmsObjectRef model, uint32_t index) {
        view = {{sizeof(view), 1, 0}, model};
        view.modelSlot = UINT32_MAX;
        row = {};
        row.index = index;
        return api.readLocalBones(api.context, &view, &row.before, 1, index, &row.bone);
    }
    MmsResult CommitX(const MmsPoseApiV1& api, float x) {
        row.components = MMS_POSE_TRANSLATION_X;
        row.translation[0] = x;
        return api.applyLocalBones(api.context, &view, &row, 1);
    }
};
```

只在读取成功后提交。可将同一模型的 1 至 65535 行按索引严格递增排列。X、Y、Z 分别选择，旋转一次替换全部四个分量。请求写入的数值须有限。旋转的长度平方与 1 的绝对差最多为 0.00001，宿主不代为归一化。未选分量保持原值。保留位必须清零。每个真正改变的骨骼自动置编辑标记为 1，不提供单独改标记的操作。

命令执行时复查工程、对象、槽位、帧、场景修订、骨骼 ID、索引和来源字节。过期返回 `MMS_E_STALE`。先重新读取，让用户决定是否保留原草稿。任一行错误或无法预留历史时整批拒绝。即使启用了仅记录显式操作，成功修改也产生一笔共同历史。未请求物理接管且全部值相同时保留重做分支。撤销重做走普通编辑器历史。直接命令完成后应重新读取，单独的姿态变化不属于列表选择事件。

这笔历史绑定提交帧。切帧可以丢弃未注册的姿态，其他帧不能直接回放该笔历史。编辑器单步换帧时还可能另外保存原生姿态快照，撤销会先还原该快照。回到提交帧后，撤销和重做只覆盖这笔命令真正改动的轴或四元数。在仅记录显式操作模式下，用户随后调整的其他轴、旋转或缩放仍需保留编辑标记。对同一分量执行重做则重新应用命令值。

此入口在函数成功时即已提交。插件应在调用前完成自己的校验。取消未提交输入只需丢弃本地草稿。它不提供交互中的实时场景预览，也不能与另一笔 `mms.edit` 事务合并。
