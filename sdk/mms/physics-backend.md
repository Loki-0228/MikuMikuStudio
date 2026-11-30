# mms.physics.backend

完整配置的 MMS 通过 [`physics_backend.h`](include/mms/physics_backend.h) 提供原生插件物理求解器接口。插件使用 `MmsHostV1::queryService` 请求 1.0，传入表的字节大小。未知版本返回 `MMS_E_VERSION`。宿主与求解器各自声明结构大小、主版本和次版本，V1 的 POD 记录使用固定宽度整数和 8 字节封包。接口面向 Windows x64。

## 生命周期

1. 插件调用 `registerSolver` 提交 `MmsPhysicsSolverV1`。宿主复制函数表和能力位，返回仅供该插件使用的注册句柄。注册时求解器处于未启用状态。
2. 「物理运算设置」按插件清单的名称列出已注册的求解器。用户可以在这里选择外部求解器或内置引擎。插件也可以使用 `querySolver` 查询已注册的能力和启用状态，再调用 `selectSolver` 选择自己的求解器。每个宿主 UI 线程同一时刻使用一个外部求解器。零句柄撤销调用者当前的选择，宿主切换到内置求解器时也会撤销外部选择。
3. 在场景首次步进或刚体、关节拓扑变化时，宿主按需调用 `create`，每个世界分别创建一个 `MmsPhysicsWorld`。输入数组只在回调期间借用。退出场景、切换求解器或取消注册时，宿主调用 `destroy`。
4. 插件可调用 `unregisterSolver` 立即撤销注册并销毁该求解器的所有活动世界。宿主在调用插件的 `stop` 前回收同一插件的注册和世界。插件负责保持上下文、函数指针和动态库有效，直到回收结束。

宿主在某个求解器回调期间释放其他世界时，会在当前回调返回后按释放顺序调用这些世界的 `destroy`。

以上操作及求解器回调都在宿主 UI 线程执行。回调期间禁止重入物理步进、场景编辑或派发窗口消息。回调需同步完成，异常不得跨越 ABI。正在回调时更改求解器注册或选择会返回 `MMS_E_BUSY`。

## 场景和时间步

- `MmsPhysicsSceneV1` 提供刚体描述、初始状态和关节。刚体 ID 是当前世界中的非零编号，关节使用从零开始的刚体数组下标。状态数组与刚体描述保持相同顺序。
- `MmsPhysicsBodyV1` 的球使用半径 `size[0]`，盒使用三个半尺寸，Y 轴胶囊使用半径和圆柱部分长度，平面使用单位法向和常数，满足 `dot(normal, p) = constant`。组和掩码为宿主碰撞过滤值。线性和角阻尼沿用宿主值，求解器可按其支持的范围处理。
- `MmsPhysicsStateV1::world` 和关节的两个局部矩阵使用列主序，平移在元素 12–14。位置和速度使用宿主模拟空间单位，角度及角速度使用弧度。动态刚体的输入力已含重力作用。宿主提供惯性、运动状态、外力和力矩，求解器按原生子步输入同步状态。
- `step` 以秒接收单次子步，包含求解迭代次数、ERP 和 CFM。求解器向调用者提供的输出数组写回相同次序和 ID 的世界矩阵、线速度和角速度。输出力和力矩保留给输入用途。
- 静态与运动学刚体沿用宿主给出的位姿。求解器可直接复制对应输入的世界矩阵。宿主要求平移分量相同，允许旋转基的每个元素有 `1e-4` 的浮点误差。验收通过后，宿主以本子步的原始输入矩阵更新这些刚体。
- 宿主验证整批结果的数量和 ID 对应、有限值以及刚性变换，再一起写回。返回错误、创建失败、能力不足或出现无效结果时，宿主继续走已配置的内置路径。
- 1.3 起，声明可选时序能力的求解器在单次子步记录上额外收到播放时间基准，用于在播放帧率变化时保持行为一致；字段与换算见[1.3 可选的步进时序属性](#13-可选的步进时序属性)。

## 功能探测

通过 `MmsPhysicsSolverV1::capabilities` 声明支持的球、盒、Y 轴胶囊、平面、运动学刚体和六自由度弹簧关节。创建前宿主检查当前场景需要的能力。1.0 求解器处理刚体和表中定义的约束，软体由宿主处理。`MMS_PHYSICS_CAP_STEP_TIMING` 是可选步进时序能力，不属于场景需求，不参与创建检查。

## 1.1 软体步进

请求 1.1 时仍使用 `MmsPhysicsBackendApiV1` 服务表。注册时传入 `MmsPhysicsSolverV1_1::base`，将其头部设为 `{sizeof(MmsPhysicsSolverV1_1), 1, 1}`，声明 `MMS_PHYSICS_CAP_SOFT_BODY` 并提供 `stepSoft`。支持旧宿主的插件可在收到 `MMS_E_VERSION` 后请求 1.0，再注册原有刚体表。

每个物理子步调用一次 `stepSoft`，同一世界的软体共用一批输入。输入包含施加重力及外力后的预测位置、预测前的位置、逆质量、弹性连接和静止长度，以及面、锚定目标和接触。固定点的逆质量为零，输出须保留原预测位置。刚体接触按一个软体顶点与刚体接触平面表示，软体接触按顶点和三角形的四个带权节点表示。带权位置在法向上的投影加上 `offset` 是接触间隙。接触法向为单位向量。

求解器按输入节点顺序写出世界空间位置。可选的反作用输出按锚点和刚体接触顺序写入冲量。宿主验证全部位置和冲量后才写回网格与刚体，并按物理步长和 PMX 阻尼更新软体速度。失败时本步使用宿主软体约束。实时播放、物理烧录和网格烘焙使用同一个选择，离线过程在独立的世界中模拟。

## 1.2 按世界隔离的软体步进

请求 1.2 时继续使用 `MmsPhysicsBackendApiV1`。软体求解器注册 `MmsPhysicsSolverV1_2::base`，头部设为 `{sizeof(MmsPhysicsSolverV1_2), 1, 2}`，声明 `MMS_PHYSICS_CAP_SOFT_BODY` 并提供 `stepSoftWorld`。需要兼容旧宿主时，可以分别请求 1.1 或 1.0，并为对应版本填写函数表。

- `stepSoftWorld` 接收 `create` 产生的不透明句柄。混合世界共用同一套生命周期。每个成功的刚体子步之后调用该世界的软体步进，仅软体的场景使用零刚体和零关节的场景描述创建，直接进入软体步进。
- 软体回调沿用 `MmsPhysicsSoftStepV1` 的数据与验收规则。节点下标仅对当次输入有效，拓扑随子步传入。求解器可以在世界句柄中保留私有数据。刚体拓扑变化、工程重载、切换求解器以及插件卸载会销毁旧世界。
- 刚体创建失败、能力不足或刚体结果被拒绝时，宿主使用内置路径处理该子步的软体。软体结果被拒绝时，宿主使用内置软体约束并销毁该世界。已接受的刚体子步继续生效，下一子步按需新建世界。

## 1.3 可选的步进时序属性

请求 1.3 时继续使用 `MmsPhysicsBackendApiV1`，返回表的 `h.minor` 为 1.3。只有求解器在 `MmsPhysicsSolverV1::capabilities` 中设置 `MMS_PHYSICS_CAP_STEP_TIMING` 时，`step` 才收到扩展记录 `MmsPhysicsStepV1_1`：头部为 `{sizeof(MmsPhysicsStepV1_1), 1, 1}`，基字段与 1.0 相同。未声明该位的求解器继续收到 `MmsPhysicsStepV1`（`h.size` 48，`h.minor` 0）。该能力不是场景能力，不参与创建前的形状与关节检查，旧宿主会忽略该位。

扩展记录在单次子步的基础上补充播放时间基准。`seconds` 的既有约定不变，仍是 30 FPS 时间轴秒。三个属性如下。

| 字段 | 含义 |
| --- | --- |
| `timelineSpeed` | 每播放或输出秒对应的作者时间轴秒数。30 FPS 播放为 1，60 FPS 为 2。墙钟步长等于 `seconds / timelineSpeed`。 |
| `stepRateHz` | 宿主每播放或输出秒派发的步数，即物理运算帧率设置。只有用户修改物理帧率时才改变，播放帧率变化不改变它。作者时间轴步率等于 `stepRateHz / timelineSpeed`。 |
| `referenceRateHz` | 宿主校准 ERP、CFM 与软体逐步阻尼所用的参考率，取自物理设置的参数参考率，默认 60，按作者秒计。 |
| `frameBudgetSeconds` | 宿主单个 FrameDriver 追赶段允许物理使用的墙钟秒数，实时播放与实时预览为 0.008。求解器应让单次 `step` 的实际耗时不超过该值；播放帧率越高，同样一次追赶需要覆盖的作者时间越多。0 表示完整计算路径：离线模拟、定帧录制、图片序列导出等不按实时预算限制内部子步。 |

宿主的原生路径按该参考率归一化速率相关参数，使更改播放帧率时的轨迹尽量一致。外部求解器可以做同样处理：以 `referenceRateHz` 为目标换算阻尼、接触刚度、恢复判定阈值和内部子步，或把每个子步细分为 `1 / referenceRateHz` 作者秒的固定子步。只改变播放帧率时 `seconds` 变化而 `stepRateHz` 不变，求解器据此可以区分"用户提高物理帧率"与"用户提高播放速度"。

`frameBudgetSeconds` 给出另一条约束：外部求解器通常比内置 Bullet 慢，单步耗时超过该预算时实时播放会按计算速度丢步。求解器可以用最近几步的实测耗时估计内部子步的可负担数量，把单步限制在 `frameBudgetSeconds` 附近；预算内优先保留参考率归一后的精度，超出时先减少子步（不低于 1），不要以无界增大步长换取覆盖。该字段为 0 时表示宿主走完整计算路径（离线模拟、定帧录制、图片序列导出），求解器不应再按实时预算降步。

换算只使用有限且为正的值。宿主保证 `timelineSpeed > 0`，`stepRateHz` 与 `referenceRateHz` 为非零正整数；数值上界来自用户设置，正常界面范围不超过 1000。求解器应按自身可处理的范围校验，遇到不合理记录退回自身默认行为。离线模拟（物理烧录、网格导出的独立域）使用 `timelineSpeed = 1`，`stepRateHz` 等于该路径的作者时间轴步率。

兼容性：需要兼容旧宿主的求解器可以在收到 `MMS_E_VERSION` 后请求 1.2、1.1 或 1.0，并按对应版本注册。宿主不会向未声明时序能力的求解器传扩展记录，也不需要求解器在 `plugin.json` 中提高最低次版本。

## 1.4 引擎专属物理设置

请求 1.4 时继续使用 `MmsPhysicsBackendApiV1`，返回表的 `h.minor` 为 1.4。求解器可注册 `MmsPhysicsSolverWithSettingsV1` 表并在 `base.capabilities` 声明 `MMS_PHYSICS_CAP_ENGINE_SETTINGS`，把自己的引擎参数交给宿主的物理运算设置对话框渲染和保存。

```c
typedef struct MmsPhysicsSolverWithSettingsV1 {
    MmsPhysicsSolverV1 base;
    const char* (MMS_CALL *settingsSchema)(void* user);
    MmsResult (MMS_CALL *applySettings)(void* user, const char* json);
} MmsPhysicsSolverWithSettingsV1;
```

注册时把 `base.h` 设为 `{sizeof(MmsPhysicsSolverWithSettingsV1), 1, 4}`。该表只追加设置回调，不替代软体表：1.4 注册表不能同时携带 `stepSoft`/`stepSoftWorld`；声明能力位与提供两个回调必须同时成立，否则宿主返回 `MMS_E_ARGUMENT`。该能力不是场景能力，不参与创建前的形状与关节检查，旧宿主会忽略这一位。

`settingsSchema` 返回一份 UTF-8 JSON 文档，指针在整个注册生命期内保持有效；返回 NULL 表示该引擎没有自己的设置。宿主在每次打开设置对话框前复制该文档（上限 64 KiB）。`applySettings` 接收 UTF-8 JSON 对象文本；NULL 或空字符串表示恢复引擎默认值。宿主在求解器第一次创建世界之前和用户确认设置对话框时调用它；返回非 `MMS_OK` 时宿主保留之前生效的设置并拒绝关闭对话框。

### 设置文档格式

```json
{
  "schemaVersion": 1,
  "items": [
    {
      "id": "computeDevice",
      "kind": "enum",
      "label": {"zh": "计算设备", "en": "Compute device", "ja": "計算デバイス"},
      "default": "cpu",
      "options": [
        {"value": "cpu", "label": {"zh": "CPU", "en": "CPU", "ja": "CPU"}},
        {"value": "cuda", "label": {"zh": "CUDA", "en": "CUDA", "ja": "CUDA"}, "available": false}
      ]
    },
    {"id": "maxSubsteps", "kind": "int",
     "label": {"zh": "最大子步", "en": "Maximum substeps", "ja": "最大サブステップ"},
     "default": 8, "min": 1, "max": 8}
  ]
}
```

| 字段 | 含义 |
| --- | --- |
| `schemaVersion` | 固定为 1。 |
| `items` | 控件列表，最多 64 项，按给定顺序显示。 |
| `items[].id` | 设置键名，1–64 字节，可用字符为字母、数字、`.`、`_`、`-`，全局唯一；值对象只使用这些键。 |
| `items[].kind` | `enum`、`int`、`float` 或 `bool`。 |
| `items[].label` | 三语标签对象，至少一个语言非空；宿主按界面语言选取，缺失的语言回退到 `en`。 |
| `items[].default` | 默认值。`enum` 为可用选项的 `value`，`int`/`float` 为数字，`bool` 为布尔值。 |
| `items[].min`/`max` | 仅 `int`/`float` 使用，可省略；整数的边界必须是整数。 |
| `items[].options` | 仅 `enum` 使用，1–128 项。`value` 是值对象里的字符串；`label` 与 `items[].label` 同格式，可省略并用 `value` 代替；`available: false` 的选项在宿主对话框中显示为不可选，默认值不能是这类选项；可选 `note` 为三语说明。 |

宿主忽略未知字段以便向前兼容，但拒绝未知 `kind`、重复 `id`、非法默认值和超过上限的文档；被拒绝的 schema 不会显示控件，物理引擎仍可正常使用。

### 宿主行为与持久化

- 宿主在“物理运算设置”对话框的物理帧率行下方渲染这些控件：`enum` 为下拉框（不可用选项灰显）、`int`/`float` 为单行输入框（按 `min`/`max` 校验，浮点须为有限数）、`bool` 为复选框；显示时对话框随控件数量增高，切回内置引擎时恢复原高度。取消对话框不应用也不保存。
- 确认对话框时宿主先调用 `applySettings`，成功后再把值对象写入宿主设置文件；任一步失败都会弹出提示并保持对话框打开。
- 值对象示例：`{"computeDevice":"cpu","maxSubsteps":8}`。宿主只发送 schema 中的 `id`，并先在自身侧归一化：缺项补默认值，类型或范围非法的值、以及选了不可用选项的值都回退到默认值。每个引擎的值上限 64 KiB。
- 持久化位置为程序目录旁的 `data/settings.json`，节名为 `physicsEngineSettings`，键为求解器的显示名称；宿主在启动后第一次为该求解器创建世界之前读取并归一化这些值，再通过 `applySettings` 下发，所以上一会话选过的引擎不需要打开对话框就能恢复参数。没有记录时下发 schema 默认值；求解器显示名称改变后旧记录不再匹配，按默认值处理。
- 设置文件不可读或损坏时宿主不回写，按默认值继续；该文件与其它宿主设置共用原子保存和进程锁。

兼容性：需要兼容旧宿主的求解器可以在收到 `MMS_E_VERSION` 后请求 1.3、1.2、1.1 或 1.0，并按对应版本注册 1.0/1.1/1.2 求解器表。宿主不会向未声明能力的求解器调用 `settingsSchema`/`applySettings`。

## 1.5 可选的网格派生凸包

请求 1.5 时继续使用 `MmsPhysicsBackendApiV1`，返回表的 `h.minor` 为 1.5。求解器在 `MmsPhysicsSolverV1::capabilities` 中设置 `MMS_PHYSICS_CAP_MESH_HULLS` 后，`create` 收到扩展场景 `MmsPhysicsSceneV1_1`：头部为 `{sizeof(MmsPhysicsSceneV1_1), 1, 1}`（56 字节），基字段与 1.0 相同。未声明该位的求解器继续收到 `MmsPhysicsSceneV1`（40 字节，`h.minor` 0）。该能力不是场景能力，不参与创建前的形状与关节检查；它不新增求解器表，注册表仍使用 1.0/1.1/1.2/1.4 的既有表。

```c
typedef struct MmsPhysicsBodyHullV1 {
    uint32_t bodyIndex;
    uint32_t pointCount;
    const float* points; /* pointCount * 3 floats. */
} MmsPhysicsBodyHullV1;

typedef struct MmsPhysicsSceneV1_1 {
    MmsPhysicsSceneV1 base;
    uint32_t hullCount;
    const MmsPhysicsBodyHullV1* hulls;
} MmsPhysicsSceneV1_1;
```

- `bodyIndex` 是基场景 `bodies`/`initialStates` 数组的下标。每个身体最多出现一次。
- `points` 是该身体在**基场景初始状态的体坐标空间**中的顶点：宿主取模型静止网格顶点（PMX/PMD 的未蒙皮位置），按骨骼权重归属到刚体，再用该身体 `initialStates[].world` 的逆变换到体坐标。插件收到的初始世界矩阵与这些点使用同一份状态，可直接用其逆变换回世界空间。
- `pointCount` 为 0 的条目不会发送。未出现在 `hulls` 中的身体保持基场景的解析形状（球/盒/Y 轴胶囊/平面）；平面刚体不会获得凸包，继续使用解析平面。
- 指针只在 `create` 调用期间有效，插件必须复制需要的点。扩展场景与 1.0 场景的回写、ID 校验和生命周期规则相同。

**宿主的点云构造。** 只使用当前帧仍在宿主场景中的模型网格：每个绑定到 Bullet 刚体的 rigid 记录按主导骨骼规则筛选顶点——PMX 顶点在四个权重中有 `>= 0.5` 的槽指向该骨骼时归入，PMD 顶点在 `weightPercent >= 50` 时归入 `bone[0]`、否则归入 `bone[1]`；骨骼索引必须落在模型骨骼表内。只统计有限位置。宿主按 2048 点/身体、262144 点/整体为上限做确定性等距采样；少于 4 个有限点、所有点重合或共线、或初始世界矩阵不可逆的身体不生成凸包，保持解析形状。凸包使用模型的静止姿态顶点，不包含蒙皮变形后的当前姿态。

**回退。** 未声明能力的求解器永远收到 1.0 场景。声明能力但本次创建没有可用的活动模型网格（例如离线烘焙的独立世界副本、没有绑定刚体的模型，或世界在同一帧之外重建）时，宿主发送 `hullCount = 0` 的 1.5 场景，身体保持解析形状。求解器应检查 `h.size` 后使用基字段，并在 `hullCount` 为 0 时退回自身的原始形状路径；旧宿主不声明该能力，也不会发送扩展场景。

兼容性：需要兼容旧宿主的求解器可以在收到 `MMS_E_VERSION` 后请求 1.4、1.3、1.2、1.1 或 1.0，并按对应版本注册。声明网格凸包能力不会提高 `plugin.json` 的最低次版本要求。

## 离线物理烘焙能力（`MMS_PHYSICS_CAP_OFFLINE_BAKE`）

求解器在 `MmsPhysicsSolverV1::capabilities` 中设置 `MMS_PHYSICS_CAP_OFFLINE_BAKE`（`1 << 10`）后，宿主会在「烘焙 → 烧录物理…」对话框的物理引擎列表中注册该求解器，允许用户在离线烘焙时独立选用该引擎（不销毁实时视口物理世界）。离线烘焙步进始终以 `frameBudgetSeconds = 0` 派发完整计算步；若同时声明了 `MMS_PHYSICS_CAP_MESH_HULLS`，宿主也会向离线世界附带模型静止网格派生凸包。该能力位不参与场景几何/约束创建检查，不改变 `MmsPhysicsSolverV1`（1.0）结构体布局。
