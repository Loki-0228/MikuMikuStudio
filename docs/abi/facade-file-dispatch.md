# 原始 MMD 文件回调与当前绘制对象

2026-12-14，Windows x64 Release，原版 MMD 9.32 布局。使用[上轮原包与样本](facade-original-plugins.md)，保留直接导入作为对照。v0.25 来自工作区已有的原版副本，v0.21 来自作者发布的 ZIP。测试均复核原件摘要。

模型的骨骼勾选、保留焦点、显示轨标记和四个表情面板目标通过 `mms.selection.readModelMarks` 取得。Facade 按模型身份和槽位读取，后台回调持有隔离副本。详见[模型标记和原版列表行为对照](../records/abi-model-marks-2026-12-16.md)。旧字段写回和旧坐标输入仍需独立验收。

`MMDModelData::bone_edited` 通过 `mms.selection.readBoneEdits` 读取独立字节数组。不可用时保留空视图，核对对象、槽位、工程、帧和数量后才发布。参见[原版工程重开与标记差异](../records/abi-bone-edits-2026-12-16.md)。

普通模型菜单可单独修改隔离副本中的编辑标记，或与局部位姿、对应已有键及表情权重合并提交。适配层从冻结的分配记录确定模型、索引及修改前的物理和姿态读数，按 `MmsBoneEditFlagV1` 送交 `mms.pose.applyPoseBatch`。跨线程快照不授予写权限。重做登记和重复位置重置的原版差异已在[同一工程的 33 个观测点](../records/abi-bone-edit-flags-2026-12-17.md)复核。

`BoneCurrentData::keyframe_position` 和 `keyframe_rotation` 通过 `mms.pose.readLocalBones` 批量读取，编辑字节由两处独立读数交叉校验。Facade 无通用姿态写权限，普通菜单另经宿主来源凭证提交。普通插件可另行申请 `pose.edit` 和 `ui.command`，显式提交一笔未注册姿态。参见[调用、隔离和原版对照](../records/abi-local-pose-2026-12-16.md)。

`bone_keyframe_pool` 通过 `mms.pose.readBoneKeys` 取得稀疏行，在隔离视图逐项转换，按可达链重建 `bone_keyframe_slot_flags`。已有键的普通菜单编辑从回调前的只读副本取原值，提交前再查槽、链接与载荷。见[已注册骨骼键与过期写入](../records/abi-registered-bone-keys-2026-12-17.md)。

普通模型菜单单独修改键池时，隔离层按冻结分配记录绑定键池和模型，分别遍历回调前后的链。占用表只能声明同批插删的结果。经 `MMSFacadeApplyBoneKeys` 提交到 `mms.pose.applyBoneKeys`，在共同历史发布前复核凭证、模型代次、轨道归属和原值。混入其他字段整批拒绝。详见[键池写回和卸载后重播](../records/abi-bone-key-batch-2026-12-17.md)。

模型模式下，普通菜单回调同时修改局部骨骼和表情权重时，通过 `mms.pose.readLocalMorphs` 与已有读数建立基线，按隔离块所属的模型和索引提取变化。`MMSFacadeApplyPoseBatch` 通过隐藏命令验证当前可写来源，并调用 `mms.pose.applyPoseBatch`。同一回调中掺入未知字段时整批拒绝。表情定义及部分元数据仍需迁移。详见[组合命令的边界和证据](../records/abi-pose-batch-2026-12-17.md)。

旧视图的 `bone_count` 和 `morph_count` 取自 `mms.selection.readModelMarks` 同次采样。模型身份、代次、工程、修订或数量不一致时，构造器在复制该模型的轨道表前拒绝请求。正式 `mms.scene` 已能读取 PMX 2.1 的翻转和冲量定义。旧视图的名称和定义子数组仍有宿主内部投影。见[已测范围和剩余迁移](../records/abi-morph21-2026-12-17.md)。

`morph_keyframe` 由 `MMSFacadeReadMorphKeys` 调用 `mms.pose.readMorphKeys` 取得，普通回调和后台快照共用同一构造逻辑。按模型身份校验前后两次采样，按原始槽号重建可达链，空洞清零。包含本地权重的视图还核对两种读数的键池代次。旧行映射、游标读回与跨扩容生命周期仍待验收。见[表情键与原版对照](../records/abi-registered-morph-keys-2026-12-17.md)。

模型模式下的普通菜单可以单独修改表情键池。适配层按冻结的模型和两侧链推导改动，按声明字段转换，忽略随有效载荷变化的编译器尾部填充。原生宿主不接收旧布局。经 `MMSFacadeApplyMorphKeys` 和本次回调的来源凭证交给 `mms.pose.applyMorphKeys`，一次提交所有模型。预览、跨线程写入、仅填充变化的槽和未声明字段的写入仍拒绝。见[表情键命令与旧插件回调](../records/abi-morph-key-batch-2026-12-17.md)。

旧菜单在同一次回调中组合修改表情键、局部权重、对应当前骨骼键的局部姿态和编辑标记时，按模型合并到 `MMSFacadeApplyPoseBatch`。每个表情键池仍按冻结的前后链独立解析，经 `mms.pose.applyPoseBatch` 一次发布。权重由显式行决定，登记键不覆盖它。任一模型的校验失败会拒绝全部更改。任意骨骼键池的结构编辑仍走单独命令。详见[组合命令证据](../records/abi-mixed-morph-pose-2026-12-17.md)。

[模型键池刷新和分离副本](../records/abi-key-pool-lifetime-2026-12-17.md)按工程、模型、模型槽和对应键池代次决定私有分配能否复用。预留内增长保留地址，读写范围限制到服务给出的当前容量。缩容、超出预留或换代后，旧回调需要重新取得相应指针。重取失败时不允许使用上次的视图发起新写入。

[播放游标和活动字节](../records/abi-track-states-2026-12-17.md)由 `mms.pose` 的 `readTrackStates` 提供。显示与 IK 配置状态随头返回，骨骼和表情分别投影到独立的私有列。槽 0 可以有效，非活动轨道也可能保留旧值。播放与物理插值恢复可以在同一编辑帧内改变这些字段，已进入的后台回调保留旧副本，下次回调取得新值。六项只读，原版播放期对照仍待补充。

[显示键、IK 开关、外部父绑定和登记槽](../records/abi-display-pool-2026-12-17.md)来自 `mms.pose.readDisplayKeys` 与 `readTrackStates`。两次取数必须对应同一模型、工程、修订、帧和显示池代次。宿主按链序返回值，兼容层按原槽号重建私有键池。子数组也按原槽号区分，避免稀疏插入后把旧指针转给其他键。共用登记槽只给出搜索提示，修改它会被拒绝。

[显示键逐列提交](../records/abi-display-edit-2026-12-17.md)已接入 `mms.pose.applyDisplayKeys` 和受信桥的 `MMSFacadeApplyDisplayKeys`。在模型模式已处理的普通可写命令中，[旧副本的变化](../records/abi-legacy-display-2026-12-17.md)按冻结的显示池、可达槽和列归属解析。可见性、IK 开关、父绑定可同批提交，跨模型绑定以同次 `readLocalBones` 的骨 ID 和前后对象身份校验。修改指针、帧号、链、选择、未登记槽或混入其他编辑时整批拒绝。时间轴移动预览期间三列均不可写。

[显示配置预览](../records/abi-display-preview-2026-12-17.md)供普通插件的参数面板使用。受信桥检查完整 1.0 服务表，旧命令写回仍须使用冻结来源和正式提交。预览结果不改变旧 getter 的登记样本，也不能作为写权限凭据。

[显示键交互草稿](../records/abi-display-draft-2026-12-17.md)属于 MMS 扩展。输入服务持有经过授权的候选，交互视口在绘制期间读取临时数据。兼容视图中的登记键、外亲索引和选择位仍来自正式 ABI。旧插件写入必须另行解析组件与业务身份，不能把显示草稿令牌当成命令来源。

[显示键捕获期验收](../records/abi-display-lifetime-2026-12-17.md)核对了主窗的实际绘制、捕获转移、重载与关闭。[插件自有面板](../records/abi-panel-input-2026-12-17.md)已通过公开服务发起显示键编辑。该授权只属于面板所有者。旧版指针消息仍需独立解析目标、坐标和业务权限，不能通过向主窗口注入坐标获得授权。原版 9.32 的只读对照与 MMS 交互扩展分别记录。

[自有曲线面板](../records/abi-panel-curve-2026-12-17.md)现可按当前选区绑定相机和骨骼手柄，以本面板几何预览并提交。此入口要求本插件拥有面板、直接按下事件和对应业务权限。旧消息坐标没有这些凭据，旧字节和局部像素之间的转发仍待单独验收。

[自有时间轴面板](../records/abi-panel-timeline-2026-12-17.md)可按业务键建立临时选择，用共同位移预览，再读取松手后的实际帧。原版四键拖动记录用于核对有效位置。MMS 在提交前保留已提交键，移动后保留仍处于正帧的来源槽。旧网格的行列与替代面板的业务键仍需显式解析，不能把旧消息当作插件面板的直接按下。

[面板框选](../records/abi-panel-marquee-2026-12-17.md)以本地行映射冻结业务键，用两轮原版记录对照稳定步骤的候选集合和释放结果。原版拖动中临时改变标记，MMS 的面板预览保持私有。面板输入不写入原生画布起点，也不赋予旧版 `marquee_rect` 未证实的含义。

[面板重排与捕获失效](../records/abi-panel-remount-2026-12-17.md)覆盖宿主裁剪、面板内部映射、迟到的左键释放与提交前回滚。这是 MMS 自有面板的输入约束。原版 UI 坐标写入仍需按业务目标映射，本轮未开放转发。

[跨插件页签交接](../records/abi-panel-handoff-2026-12-17.md)已验证取消捕获、撤回预览、切换后重新命中和同名实例的刷新隔离。这里使用 MMS 工作区挂载的两个面板。原生面板替换、旧坐标解析和写入仍待验证。

[插值画布接管](../records/abi-curve-takeover-2026-12-17.md)已验证普通插件可以替换同一原生区域的底图与命中。仍以当前业务快照和可写权限为准。新画布的手柄可以与原生位置不同，不能直接重放旧像素坐标。旧插件仍需先识别业务手柄，再解析目标插件的映射。[只读手柄服务](../records/abi-canvas-parts-2026-12-17.md)可按业务 ID 查询替换组件主动发布的手柄。缺项、重叠、不可见或修订失效时禁止猜测。原版坐标空间及往返语义仍待验证，旧坐标写入保持关闭。

9.32 隔离视图的 `physics_mode`、`origin` 和 `rotation_world` 通过同一姿态服务取得当前播放模式和独立的物理备份，模式切换后重新发布后台快照。原版世界空间语义仍待验证。参见[物理读数、接管和兼容快照](../records/abi-pose-physics-readout-2026-12-16.md)。

## 已复现的区别

本页记录首次接入时的结果。后续[Win32 与 SDK 模型流实测](facade-model-streams.md)已补齐 v0.21 拖放、工程重开与 MME 共存，直接打开仍单独记录。

| 入口 | EffekseerForMMD v0.21 | EffekseerForMMD v0.25 |
| --- | --- | --- |
| 直接调用模型加载器 | 格式错误，无模型 | 模型已建立，绘制阶段读取效果失败 |
| 向真实主窗口发送 WM_DROPFILES | 文件打开失败，无模型 | 导入、绘制、失败的 Reset 后恢复、重载插件和删除模型均通过 |

v0.25 在工厂阶段提交了六个请求，宿主接受三个 CRT 文件接口和两个 Shell 拖放接口，拒绝 `SetFilePointer`。重载后结果相同。v0.21 的两条路径都未记录到有归属的请求，仍需定位它在原版宿主中使用的入口。没有按插件文件名、版本、摘要、资源名称或粒子格式增加产品分支。

[上游文件处理源码](https://github.com/oigami/EffekseerForMMD/blob/c55b2f4e0e26cee473931624f0180eec84c297e2/EffekseerForMMD/hook_api.h)显示，插件会调整拖放返回的路径，并为模型读取提供数据。[上游绘制代码](https://github.com/oigami/EffekseerForMMD/blob/c55b2f4e0e26cee473931624f0180eec84c297e2/EffekseerForMMD/effekseer_dll.cpp)在枚举绘制顺序之前查询当前对象。公开源码帮助设计对照，具体版本行为以实际 DLL 为准。

1. 原测试只调用 `LoadModelFile`，绕过路径改写。恢复原版拖放顺序后，将未改名的样本交给窗口，插件生成了可载入的逻辑模型路径。测试只接受本次编辑器导入期间由主窗口拥有的标准模型说明确认框。
2. 首次成功拖放时，启用和停用插件的图像完全相同。原因在于宿主对原版设备回调也要求先登记 MME 绘制键，插件提前查询得到零。现在当前设备回调的直接调用者可读取原始对象顺序。每个客户端在加载时记录模块范围。嵌套调用会恢复前一个上下文，直接查询既不登记 MME 对象也不能复用另一类查询的缓存。
3. 修复后，DX9 第 20 帧开启效果、设备重置后和插件重启后的三张 RGB 图像逐字节相同，各与停用对照相差 1,010 个像素。五项正向原包验证通过，包括混合安装冷暖启动、默认布局键盘、9.26 布局键鼠及 MMEffect 图像历史。混合安装测试仍要求拒绝两份没有销毁入口的 DLL。独立粒子测试未加载 MME。

## 兼容范围

- `refs/mmd_plugin.h` 的 `WinAPIHooker` 在登记后调用 `addPrev`，显式重置和析构都可能请求恢复。其 `hook()` 返回值不能证明宿主已给出原函数。宿主按原始模块与接口名称核对签名，直接在自己的文件调用点分发，不改写进程内其他模块。未接入的请求返回空。
- 已接入模型路径探测和读取用的 `_wsopen_s`、`_read`、`_close`，以及 `DragQueryFileA`、`DragQueryFileW`、`DragFinish`。原始模型选择器通过宽字符打开对话框进入编辑器加载路径。拖放用 A 接口取数量，每项只用 W 接口读取一次。缓冲区多一格以识别截断，仍拒绝 256 个及以上 UTF-16 单元。参考实现见工作区 `refs/MikuDanceStudio-main/src/window/ui_dropfiles.cpp`。
- 只有可核对所属会话的宿主线程可登记。一次输入操作持有读取和收尾函数的执行租约。撤销立即阻止新操作，已进入的调用先完成收尾。异常或停止会中止余下路径，关闭和释放已转移所有权的资源时不重复调用。跨会话代码的任一所有者退出都撤回入口。
- PMD 与 PMX 共享同一次打开得到的描述符和回调。PMX 仍使用 64 KiB 缓冲。回调读取的必需字段失败时不发布模型，合法的可选文件尾仍可读取。内容由回调提供时停用按物理文件识别的几何缓存，避免将变换后的数据当作原件。
- 原版模型的文件名、目录和十个 Toon 名称按固定数组复制，支持私有视图修改后丢弃。两种布局、两种几何模式均已测试。未开放这些路径的写回。

### 多插件串联与工程保存

同一文件入口可由多个会话登记，每个会话保留一个活动实现。回调按登记的逆序进入，通过宿主返回的同签名函数调用前一个实现。一次操作开始时固定所有参与者，单独重置只影响后续操作。共享依赖 DLL 可以随多个入口一起加载。Effect 的调用方或实现地址无法唯一归属时，宿主拒绝该次安装。

手动保存和另存通过 `_wsopen_s`、`_write`、`_close` 转发标准 PMM 数据。插件看到最终路径，转发到该路径的写入使用私有临时文件。仅在关闭成功、长度和位置都匹配后，宿主才追加 MMS 扩展并走原发布流程。插件接管虚拟描述符或重定向到另一份文件时，宿主保留当前工程和未保存状态，不触发保存完成通知，也不会自动继续关闭。复制和自动备份沿用宿主路径。文件回调在会话线程运行，登记保存入口时，标准数据的写入也占用该线程。没有相关回调时，后台保存的写盘仍留在工作线程。

`tests/plugins/run_legacy_scene_dispatch.py` 的 `save-*` 用例使用参考头编译的测试 DLL，覆盖双客户端中途撤销、只观察打开和关闭、重定向、虚拟流接管与错误回退、短写、停止、写入和关闭异常。测试读回标准段长度及扩展，校验原工程、修改标志和临时文件清理。这些结果只证明上述调用路径。

另用 EffekseerForMMD v0.25 原包运行 `ef25-project` 和 `ef25-project-mme`。单独运行和与 MME 共存时，PMM 保存及跨进程重开均通过，共存用例另校验 EMM 引用。该原包登记了 `_wsopen_s`、`_read`、`_close`，未登记 `_write`。写入接管的原包验证见下文。

### 原包虚拟保存与动作导入

本轮使用 [MMDPeeker beta](https://github.com/Juubmnh/MMDPeeker/releases/tag/beta) 的发布 DLL，以及 [MMDLua 作者仓库](https://github.com/Juubmnh/MMDLua/tree/75fe812b2fcbd5effc67b9fc6b9946f90bf1c17e/MikuMikuDance) 中的预编译插件和配套程序。先核对发布包 SHA-256 或仓库文件的 Git 对象摘要，再在独立目录使用副本。未将外部程序加入仓库。

| 测试 | 结果 |
| --- | --- |
| 两款插件各自运行 | 均收到保存完成事件，空工程导出 1,271 字节的标准 PMM |
| 两款插件共存 | 修复前第二个保存请求留下 0 字节文件。修复后两种请求顺序均通过，四份 PMM 与单独导出逐字节一致，输入工程及插件原件未改变 |
| 各自投递相机 VMD 再导出 | 两份 1,353 字节的 PMM 均包含测试相机坐标 |
| MMDLua 菜单和场景管道 | 菜单能启动配套进程。后台快照修复前，MMS 仅返回 4 字节消息头。修复后两种工程共 6 次请求都返回完整数据，见下方对照 |

两个客户端都可能消费描述符 `-1`。宿主现在记录在主打开请求中最先返回该虚拟描述符的会话，仅向该会话分派对应的写入和关闭。物理描述符仍经过完整回调链。回归用例为 `save-owners`。未为任意后台线程开放可写场景指针。

### 后台监听线程与原版 MMD 对照

[场景读取器](../../src/plugins/legacy_event_scene.hpp)仅接管已绑定 SDK 主数据入口的插件主模块中可验证的普通多对象等待导入。首次后台 getter 和该模块的非零超时多对象等待成功返回时，向 UI 请求冻结的 CPU 场景。已授权的 Effect 回调仍使用原有作用域。实现不查询插件名、版本、散列、事件名或管道格式。

[快照队列](../../src/plugins/legacy_effect_worker_scene.hpp)合并同时到达的请求，等待场景可读后再捕获。没有请求时，监听器不要求逐帧复制。每个读取线程自行刷新私有投影，主数据根地址在换场景时保持稳定，旧场景的子指针须重新取得。私有写入不回写宿主。初次获取最多等待 2 秒，后续最多 500 毫秒。超时或捕获失败时新 getter 返回空，已缓存根保留上一次投影。未覆盖仅轮询、动态查询等待入口和任意时刻的实时读取。

停止前撤销新请求并唤醒等待中的线程。调用插件的 stop 后检查实际线程句柄。有线程仍在运行时，保留对象及代码至进程退出，禁止同一已驻留模块再次创建实例。线程已退出时正常销毁和卸载。未按名称识别线程。[监听专项](../../tests/plugins/legacy_scene_dispatch_tests.cpp)的 listener 和 listener-stop 覆盖恢复期间的首次读取、两个并发读取者、私有改写、场景替换、未完成请求的撤销和两种卸载路径。

原版 MMD 9.32 与 MMS Release 均使用上述作者发布的 MMDLua DLL。通过插件的事件和命名管道逐次确认提供数据的进程，核对活动相机关键帧、工程路径和模型计数。两个宿主使用独立的临时目录，路径分别与各自样本核对。

| 操作 | 两边每次返回的字节数 | 两边核对一致的内容 |
| --- | ---: | --- |
| 打开无模型 PMM，读取两次 | 840,860 | 当前第 12 帧、工程路径、初始相机位置 |
| 通过原插件投递相机 VMD | 840,860 | 相对第 33 帧落在工程第 45 帧，两个有效关键帧共 168 字节一致。下节另核对当前相机数据 |
| 新建场景 | 840,860 | 当前帧归零，原关键帧解除链接，相机位置重置 |
| 打开单 PMD 工程，读取两次 | 842,393 | 当前第 20 帧、模型路径、3 根骨骼、13 个表情、0 条 IK |

[后台读取初测记录](../../build/modern/legacy-worker-01a270bd/comparison.json)保留两侧摘要和核对字段。初测时 MMS 导入后的第 12 帧仍显示 PMM 保存的相机位置，修复与复测见下节。新建时原版路径缓冲区残留旧字符，MMS 清零。未用槽、模型记录和部分状态字节也有差异。两次 MMS 退出都检测到存活的读取线程，走驻留保护路径，退出码为 0。未验证全量字段等价、完整 Lua 脚本工作流或大型工程捕获成本。

#### VMD 导入后的当前帧求值

PMM 保存的当前姿态可能与轨道采样不同。普通粘贴保留未登记的独立编辑。[全局 VMD 导入](../../src/plugins/native_vmd_import.cpp)提交时对文件提供的相机、光照、自阴影轨道[按当前帧重新求值](../../src/plugins/native_global_registration.cpp)，同步刷新投影和面板，不移动时间轴。准备后若当前帧或相关姿态改变，拒绝过期提交。后台读取沿用同一个快照入口。

[本次逐包对照](../../build/modern/legacy-vmd-01a270bd/comparison.json)使用同一份 PMM、同一作者发布的 MMDLua DLL，每组两端使用相同 VMD。导入前位置为 (2.25, -4.5, 8.75)。旧版 MMS 已写入第 45 帧，但仍显示这一位置。修复前后的 MMDFacade.dll 散列相同。

| 相机曲线 | 原版 MMD 9.32 和 MMS 导入后第 12 帧位置（约） | 逐字节相同的范围 |
| --- | --- | --- |
| 线性 | (3.325000, 9.116667, 15.275001) | 当前相机数据 24 字节，两个有效关键帧 168 字节 |
| 各通道独立的三次贝塞尔曲线 | (5.725324, 9.403543, 28.104879) | 同上 |

MMS 两组撤销均恢复原姿态并解除新键链接，重做均恢复导入后的相机数据和关键帧。对原版发送相同的窗口命令 400 和 401 未改变相机与键链接，撤销和重做仅作 MMS 自测。新建后两侧均回到第 0 帧和位置 (0, 10, 0)，线性组新建后的相机块其余字节仍有差异。实机对照只覆盖相机，[定向测试](../../tests/native_vmd_global_checks.inc)另以宿主原有的跳帧求值核对光照和自阴影。

#### 插值编辑与时间轴行

普通插件可以用 [`mms.selection.readRows` 和 `applyRows`](../../sdk/mms/selection.md#全局行与附件行选择) 在一次命令中选择全局行和附件，并通过事件 20 更新面板。该命令使用当前工程、行修订和附件对象代次。原版行名锚点、修饰键及旧坐标解析尚待对照，Facade 仍只投影可读标志。[联合选择与验证](../records/abi-row-selection-2026-12-17.md)

[参考头](../../../refs/mmd_plugin.h)把相机、照明、自阴影和重力行的选中状态分别存为布尔值。旧头的相机选择字节对应首行，后面的空间还包含其他状态和选择记录指针。[隔离视图](../../src/plugins/legacy_timeline_projection.inc)从 `mms.timeline` 同批 `globalRowMask` 拆出四个布尔值。模型模式仍可保留相机行，选择附件时也允许四行全空。[111 组对照](../records/abi-global-rows-2026-12-17.md)只验证这些标志的读回。`mouse_x`、`mouse_y`、`pre_mouse_x`、`pre_mouse_y` 已由 [mms.ui.pointer.readState](../records/abi-pointer-state-2026-12-17.md) 一次读出。保留坐标与实际消息位置可不同，未授权坐标写入。插值四字段改由 [mms.ui.curve.readRateState](../records/abi-curve-rate-state-2026-12-17.md) 提供。[场景快照](../../src/plugins/legacy_scene_memory.cpp)将当前手柄的 Y 转为向下的旧画布坐标，并把六条复制曲线还原为四行六列。混合选区可能保留上次画布读数。选择记录使用下节的私有数组，未开放写回。

[四组逐包对照](../../build/modern/legacy-curve-01a270bd/comparison.json)使用同一 PMM 和作者发布的 MMDLua，按组核对 VMD 散列和管道进程。MMS Release 在非输入桌面运行。原版 9.32 在该桌面启动失败，改用图形会话中隐藏启动的独立副本。非线性基线沿用上节原版包。33 对数据中的控制点和四行标志共 8 字节逐次相同。

| 操作 | 对照次数 | 原版 9.32 与 MMS 读数 |
| --- | ---: | --- |
| 线性与非线性导入，各自含打开、复读、两次窗口命令和新建 | 6 + 6 | 导入后旋转通道控制点分别为 (20, 107, 107, 20) 和 (14, 92, 97, 11) |
| 逐一切换六个相机通道，选全部，再回到 X 通道并新建 | 12 | 六组画布值均与相应关键帧通道换算结果一致。选全部时保留上次值，新建后保留最后的 X 通道缓存 |
| 依次选照明、自阴影、重力、相机、自阴影，再新建 | 9 | 5 次切换的当前和前次客户区坐标均一致，新建后只选中相机行 |

连续同步发送鼠标消息时原版只更新坐标，未切换行。表中采用两侧相同的排队消息，移动后等 60 毫秒，按下后等 100 毫秒再松开。未模拟物理鼠标。此次四组新建后的 24 字节相机块相同，上节线性组差异未复现。原版仍保留部分旧路径字符。两个窗口命令仅比较编辑器字段，不证明撤销行为一致。

[参考头读回测试](../../tests/legacy_root_memory_tests.cpp)另检查负坐标、多行选择、布尔规范化、缓存独立性、换场景刷新和私有写入隔离。原插件管道没有传输可编辑标志、拖动点和四行六列缓冲，三项已有 MMS 实际旧插件回调读数，缺原版对应回调样本。未验证原版 9.26 或完整 Lua 工作流。

#### 插值坐标的原生前置验证

[插值区验收](../records/abi-ui-curve-2026-12-16.md)用同一份相机 VMD 对照原版 9.32 已记录的六个通道。`edit_interpolation_curve` 使用旧画布的向下 Y，`mms.ui.curve` 速率视图使用向上 Y。先在原版坐标空间解析手柄，再以实际组件的局部 DIP 和最新曲线修订命中。数值模式使用帧和值，不能直接套用速率坐标。原生服务已经支持读取和手势失效。旧字段写回、旧消息操作和替换面板仍未接线，旧头声明状态保持不变。

[普通插件曲线编辑](../records/abi-ui-curve-draft-2026-12-16.md)进一步验证了真实 DLL 接管手势，自行对相机或骨骼的手柄数值吸附，并在宿主校验后提交。`mms.ui.curve.edit` 的指针草稿只接受已授权区域的一次真实指针手势。旧版字段或消息不能伪造此授权。

[数值编辑](../records/abi-ui-curve-parameters-2026-12-16.md)通过单独授权的命令操作同一选区，支持插件在本地预览。旧坐标的写入仍需识别原版操作、目标组件和旧画布的 Y 方向，核对实际角色、控制点、原生联动和选区修订。不得直接把隔离视图中的字节变化视作用户确认提交。MMS 扩展不改变旧声明的验证状态。

[曲线业务选区](../records/abi-ui-curve-source-2026-12-16.md)和[活动编辑器设置](../records/abi-ui-curve-settings-2026-12-16.md)都可在原画布未绘制时读取。设置请求按相机或骨骼、通道与具体轴解析。相机距离、视角与骨骼缩放、全部通道存在相同索引，不能跨模式直接复用。联动选项会改变后续原生登记行为，只有明确的设置操作才可修改。命令成功后重新读取目标，涉及坐标的写入还须验证已绘制组件及几何版本。旧插件坐标尚未接入这些入口，未新增旧声明的运行证据。

[普通插件时间轴编辑](../records/abi-ui-timeline-draft-2026-12-16.md)验证了在网格局部坐标中移动已选键、回读有效帧、临时标记和失效取消。原版相机槽 1 的 4 → 6 → 4 预览在两组 MMS 夹具中吻合。MMS 的已提交帧保持为 4，临时帧仅在兼容层自有视图中显示。

#### 时间轴坐标的原生前置验证

在原版 9.32 已有[只读观察记录](../../build/modern/legacy-hit-observer-01a26bf5/origbatch/result.json)中，首帧为 0。相机行的按下、移动和返回操作使槽 1 所处的帧列依次为 4、6、4。原生 DLL 通过 [`mms.ui.timeline`](../../sdk/mms/ui-timeline.md) 复核相同客户区采样点，连同零帧锚点在两次 100% 布局中均匹配。详见[坐标验收与边界](../records/abi-ui-timeline-2026-12-16.md)。

坐标查询只给出帧和轨道身份。兼容层从 `mms.timeline` 1.0 的稀疏键记录独立投影[八类命中表和临时帧](../records/abi-timeline-hits-2026-12-16.md)。原版 9.32 的十次全局模式采样中，相机、照明和自阴影的命中列、预览帧及非空拖动记录一致。后台读取在滚动、拖动、单独换选和等行数换组时合并更新独立快照。[重复行和后台验证](../records/abi-timeline-rows-2026-12-16.md)包含混合组按下、同格移动和原版对照。[后续原版对照](../records/abi-timeline-order-2026-12-16.md)验证了单个附件、非根重力、骨骼拖动和重复表情根。原版模型网格只投影最后一行，公开服务保留全部行。[非根链与边缘对照](../records/abi-timeline-boundary-2026-12-16.md)覆盖表情、显示、折叠和已选重力。首次按下未选键再向左上拖动时，原版框选，MMS 原生直接移键。普通插件可显式启动框选。尚未开放旧 UI 写回。

[重复表情与骨骼混合组的 103 对操作](../records/abi-timeline-groups-2026-12-16.md)中，模型的 `list_scroll` 读数一致，但原版把重复表情集中在表情组，MMS 可在自定义组内显示表情。两端折叠后的同一行可能命中不同业务键。不能将原版行号直接传给 MMS 的显式组选区。旧坐标写入仍未开放。

后续[完整轨道和原版行投影](../records/abi-timeline-classic-2026-12-16.md)通过 `mms.timeline.readModelTracks` 获得模型对象、组与成员顺序、完整业务键和预览。在兼容副本中固定根骨、汇集表情并按最后一个可见成员设置反向链接。宿主保留 PMX 自定义组。只能由同一几何版本和明确成员关系解析写入，当前没有将原版点击直接转交给宿主。

[分组与显示记录](../records/abi-timeline-labels-2026-12-16.md)通过 `mms.timeline.readModelTrackLabels` 校验活动模型、行修订和逐条引用身份。三张表独立分配，只在兼容副本中按原版约定转换缺失英文名。组名变更或表情引用标记变化会更新后台副本，几何修订保持不变。未开放旧数组的直接写回。

[模型成员选择](../records/abi-model-member-selection-2026-12-16.md)已由普通 DLL 通过 `mms.selection` 显式选择全部表情引用，复现原版组头效果。此项验证不包含旧消息坐标转发。[模型显示分组折叠](../records/abi-model-groups-2026-12-17.md)进一步接入 `applyModelGroups`（176 字节表），并对照原版 9.32 的 42 步混合组回放：按身份映射后行布局差异由 12 处降为 0，但折叠混合组的末 6 步键值集合仍有差异，禁止盲目转发旧点击坐标。[时间轴受控视口滚动](../records/abi-timeline-scroll-2026-12-18.md)在 `mms.ui.timeline` 1.0（56 字节表，偏移 48）新增 `applyScroll`（需 `ui.timeline.scroll` + `ui.command`），普通插件可在直接命令中按部件原子滚动原生视口，同时修复原生鼠标滚动在 `boneListRows < 2` 时的下界钳制缺陷。[播放头与编辑模式及受控跳转](../records/abi-timeline-seek-2026-12-18.md)在 `mms.timeline` 1.0（`MmsTimelineViewV1` 56 字节）暴露 `currentFrame` 与 `editMode` 并迁移 `legacy_scene_memory.cpp` 的 `editMode` 直接读取，同时在 `mms.ui.timeline` 1.0（80 字节表）新增偏移 56 `seekFrame`（`ui.timeline.seek` + `ui.command`）、偏移 64 `setEditMode` 与偏移 72 `selectActiveModel`（`ui.timeline.mode` + `ui.command`）。旧视图的骨骼位图和保留焦点已改用[按模型读取](../../sdk/mms/selection.md#按模型读取编辑标记)。

#### 关键帧拖动选择记录

原生插件可通过[`mms.selection`](../records/abi-timeline-selection-2026-12-16.md)获取当前时间轴的已提交选区，或从空选区发起受控移动。它返回业务身份和选中状态，不包含旧版拖动记录、临时池槽号或命中表。旧版首次按下、按住拖动与释放仍须分别按实测语义转换，不能把 `keyCount` 直接填作 `kf_selection` 的计数。当前未接通旧坐标写入。

[框选实测](../records/abi-timeline-marquee-2026-12-16.md)补充了空白处按下的行为。普通插件用 `mms.selection` 的矩形查询和草稿进行选择。原生编辑器最后一次选择手势的画布起点单独由 [`mms.timeline` 1.0](../../sdk/mms/include/mms/timeline.h) 的 48 字节视图提供。`ProjectTimeline` 在同一次元数据读取中把 `marqueeAnchorX` 和 `marqueeAnchorY` 写入兼容层自有副本。释放后保留起点，以 `marquee_active` 判断是否仍在拖动。

原版 9.32 两轮各 46 个采样点，三处按下的模板起点分别为 (113, 64)、(139, 64)、(191, 22)。修复前 MMS 在 43 处仍返回零，修复后起点全部吻合。两轮原版的选择标记在步骤 3、8、24、30 不同，前次稳定的 42 处采样与 MMS 一致。本轮异步复测有一次在步骤 6 的标记不一致，下一轮及两次同步投递没有重现，当时未记录消息分发时刻。后续按序读取两轮都匹配 42 步，92 次同步读取均先于排队中的移动。采样中 `marquee_rect` 一直为零，无法据此推断有效区间。网格草稿使用按单元计入两端的闭区间，旧版边缘命中和未提交选择另行核验。

[全选命令和选区通知](../records/abi-timeline-selection-events-2026-12-16.md)另测了 237 至 241 号命令。相同空选区起步时，原版 9.32 和 MMS 的 15 个采样点相符。另两次原版复测在发命令前仍有导入键被选中，按各自起始集合检查。观察插件只读取四条全局轨道，附件命令没有真实附件可选。`mms.events` 的选区通知是 MMS 扩展，不能替代旧版逐消息的选择标记、拖动列表和命中表。

[选区与插值区联动](../records/abi-timeline-selection-curve-2026-12-16.md)复用了原版相机六通道画布及拖动采样。旧插件手势仍须取得有效组件和几何，不能用失效前保存的手柄写入新选区。[负帧原生速率编辑](../records/abi-signed-rate-2026-12-16.md)属于 MMS 扩展。它保留两个存储区的边界，既不为负帧分配虚构的旧池槽号，也不开放旧坐标写回。

[负帧数值手柄](../records/abi-signed-value-2026-12-16.md)的绝对帧、权重及单轴覆盖由 MMS 保存。原版画布的控制字节无法无损表达这些数据。旧插件坐标转发仍待验证组件替换和几何失效，不把负帧扩展计入原版声明覆盖。

[完整相机曲线](../records/abi-authored-camera-2026-12-16.md)将登记键和隐藏点分别处理。隐藏点不产生旧版键槽，外亲和投影阶跃也不映射成数值手柄。原生 DLL 走公开的曲线与求值服务。原版比对仍限既有画布和命中样本。

[负帧骨骼数值覆盖](../records/abi-bone-value-query-2026-12-16.md)属于 MMS 扩展。旧键插值字节与独立平移轴分开保留，单独编辑手柄不改变登记摘要。原版布局和命中表覆盖数不变。兼容层不得将休眠手柄绑定到新前驱，也不能用旧格式写入丢弃独立数值轴。旧插件坐标转发仍待验证。

[正帧独立轴](../records/abi-positive-bone-curves-2026-12-16.md)从同一骨骼采样来源读取。一个登记帧可以只对应部分轴上的键，原生插值字节也不能表示四元数模式。旧版布局与原版命中语义保持不变。独立轴查询属于 MMS 扩展，不计入旧版写入验收。

[按身份编辑单柄](../records/abi-target-bone-handle-2026-12-16.md)已接入正式采样及编辑事务。该入口使用轴内相邻帧和绝对数值。旧版画布坐标仍须先区分速率、数值及实际目标。跨根正式重建后不得沿用旧实例或旧命中。原版坐标写入尚未接线。

[按下状态](../../src/window/timeline_press.hpp)区分首次选中和按下已选关键帧。两者都允许 MMS 直接移动。兼容视图在两种按下状态下均置位 `marquee_active`，仅在按下已选关键帧时置位 `keyframe_drag_mode`，并重建 `kf_selection[8]`。松开后清空计数和指针。

[场景快照](../../src/plugins/legacy_scene_memory.cpp)只遍历已经校验的关键帧链。每组表头和每条记录各占 16 字节，表头的保留位为零。数组由快照持有，后台副本重新定位指针。插件不能依赖刷新或换场景后的旧指针。跟踪中的 [Effect 后台视图](../../src/plugins/legacy_effect_worker_scene.hpp)在按下状态变化时刷新，持续按住且其余状态不变时复用已有快照。

[三组逐步对照](../../build/modern/legacy-selection-01a270bd/comparison.json)使用原版 9.32 隐藏副本和非输入桌面上的 MMS Release。每组使用相同的 PMM、VMD 和原版 MMDLua。每次核对管道服务进程、包长、类型、拖动模式、八组计数与保留位及前七组指针是否为空。管道没有传送完整记录，两侧都用同一个进程内只读插件通过参考头读取列表。

| 场景 | 对照采样 | 结果 |
| --- | ---: | --- |
| 相机移动、移回、松开、首次按下零帧 | 10 | 拖动记录始终保留按下时的第 4 帧。移动时原版相机池临时变为第 6 帧，MMS 在提交前仍为第 4 帧。 |
| 两个相机键、照明和自阴影混选 | 10 | 三次按下各得到四条相同记录，相机键依次为第 4、6 帧。 |
| 第 0、4 帧交替按下 | 14 | 首次选中不发布列表。再次按下时包含正确的槽号和原始帧，包含槽号 0。 |

34 对采样中，9 对活动拖动的列表和记录一致，3 次首次选中均未发布列表。16 对非活动采样中原版在指针为空时仍有旧计数，包含新建场景后。MMS 保持空列表的计数为零。

[参考头夹具](../../tests/legacy_root_memory_tests.cpp)另覆盖八组布局、空闲槽、列表增减、指针重定位、写入隔离和换场景。下标 4 按宿主时间轴的附件记录处理，参考头对此组的注释与宿主分组不同。原版已实测下标 3 的重力、4 的附件及 5 的骨骼。组 6 的表情槽 7 和组 7 的显示槽 2 联动时均保留原槽与原帧。已选重力第 31 帧可双向移动，首次拖出未选键的差异见上文。未合成负帧池索引，未开放写回，未验证原版 9.26。

[多附件原版对照](../records/abi-timeline-accessories-2026-12-16.md)中，27 个附件的 `object_list_count` 为 28。正式插件使用 [`mms.timeline.readAccessoryTracks`](../../sdk/mms/timeline-marquee.md) 获得 27 条业务轨道，不含兼容计数的额外一项。兼容层由同一线程取得当前槽、显示顺序、首行、选中行与播放游标，并检查稀疏键和列表的槽归属。即使视区全无键，仍能重建 `object_pool_index`。原生编辑器改变选中行会使后台副本失效，行几何修订保持不变。附件拖动列表按原帧排序，未用的整数不从原进程取值。

原版双模型工程中，`model_count` 跟随最近选中的模型行。Facade 经 `mms.ui.readProperty` 取 `mms.property.model.remembered_row`。相机模式下 `mms.property.model.selected` 为 0。首次打开时默认目标与 MMS 工程恢复策略有差异，详见[模型选择器及剩余项](../records/abi-timeline-order-2026-12-16.md)。

### 启动文件参数

MMS 在切换工作目录前按 UTF-16 解析参数。首个文件为 PMM 时使用工程加载器，其他文件按原顺序组成一次 `WM_DROPFILES`，在插件启动和窗口初始化后交给已有的窗口及文件回调。相对路径以启动目录为准，重复路径保留。以 `-` 开头的选项不作为文件，单独的 `--` 之后按文件解析。绝对路径最多 255 个 UTF-16 单元，超长返回 `ERROR_FILENAME_EXCED_RANGE`。不改写进程命令行，也不向插件虚构新的 SDK 回调。

[原版入口对照](facade-model-streams.md#原版-932-模型入口复核)中，原版直接传入原始样本未导入模型。MMS 在这里扩展了文件分派。实际启动宿主后，Effekseer v0.21 和 v0.25 各导入一个原始样本，无插件对照为零。v0.25 两个文件按顺序进入两个模型槽，首个参数为带空格的相对 PMM 时保留了工程路径并导入后续文件。单个实体 PMD 与无插件单 PMM 也通过。参数回归可运行 `python -B tests/plugins/run_legacy_startup_files.py --build build/modern`，需先构建 Release 宿主和 `legacy_scene_dispatch_tests`。

#### 首个工程依赖逻辑模型

2026-12-14。旧启动顺序在插件登记模型读取回调之前打开首个 PMM。使用上轮两版原包各自保存的 V1 相对路径工程启动产品，[两组都出现模型定位器](../../build/modern/clock-path-01a26bf5/cli-before/report.json)。普通 PMM 后面跟文件的测试未覆盖工程本身依赖逻辑模型的情况。

[窗口初始化](../../src/window/window_init.cpp)先把项目候选路径存入局部缓冲区并清空活动项目名。窗口、播放映射和旧插件就绪后，使用同一 `LoadSceneFile` 入口加载。只有成功才更新工程目录。[启动分派](../../src/main/winmain.cpp)对后续文件保留原有规则。首个工程打开失败时，在可选跟踪日志中记录跳过导入。产品逻辑不查询插件身份，不拼接模型别名，也不将 PMM 转成拖放。

[真实命令行专项](../../tests/plugins/run_legacy_startup_project.py)启动 Release 产品的 D3D9Ex 后端。启动目录、安装目录和工程目录不同。每项使用独立非输入桌面，复制原始插件和配套文件，核对工程及来源摘要。参数 `--fixtures` 指向上次原包专项生成的 `eff-v1` 和 `ef25-v1` 两个目录，保留它们上一级的 `report.json`。另传 `--release`、`--packages`、`--effekseer25` 和 `--out`。

| 启动参数 | 预期结果 | 两版原包 |
| --- | --- | --- |
| 相对路径 V1 工程 | 第 20 帧，仅有工程模型 | 2/2 |
| 工程后追加文件 | 第 20 帧，工程模型在前、追加模型在后 | 2/2 |
| 缺失工程后追加文件 | 拒绝工程，记录跳过追加，模型列表为空 | 2/2 |

[六组记录](../../build/modern/clock-path-01a26bf5/cli-ready/report.json)都核对了插件启动和销毁、输入不变及未在磁盘创建逻辑别名。[参数列表专项](../../build/modern/clock-path-01a26bf5/cli-files.log)也通过。本次调整只改变首个工程的加载时机。原版 MMD 9.32 对单个非工程参数的[观察结果](facade-model-streams.md#原版-932-模型入口复核)仍然有效。MMS 对其他文件参数的批量分派属于既有扩展。没有把原版命令行处理、SDK 入口或整个 Facade 标为完备。

#### 适配映像的缓存路径

在上述命令行测试中加入原版 MMEffect 0.37 及配套 EMM 后，[最初 12 组](../../build/modern/clock-path-01a26bf5/cli-coexist/report.json)有 1 组未能追加第二个模型。v0.21 可以重开首个工程，但没出现后续导入确认。产品测试中两版插件都保持原始内容。用于测量的安装副本与原始样本分开。

- [目录交叉测试](../../build/modern/clock-path-01a26bf5/combo1/report.json)分别改变宿主目录和后续文件的长度。长安装目录配短文件名仍失败，短安装目录配长文件名通过。去掉 EMM 也能复现。
- [临时观测程序](../../build/modern/clock-path-01a26bf5/combo2/report.json)记录原生拖放查询的结果。缓存 DLL 全路径长度从 251 变为 252 个 UTF-16 单元时，同一 110 单元的输入分别返回 118 和 110，后者未到达模型入口。两次都收到 1 个文件。
- [改名对照](../../build/modern/clock-path-01a26bf5/combo3/report.json)只改临时副本，入口文件名缩短时等量加长包目录，保持来源 DLL 的完整路径长度不变。结果跟随缓存 DLL 长度变化。缩短 EXE 名以及移除 MME 均未恢复追加。测试只定位到了路径边界，尚未确定客户端内部的具体原因。

[缓存实现](../../src/plugins/legacy_runtime.cpp)把包 ID 和入口文件名作为独立的带长度字段加入 SHA-256 输入，仍包含入口映像、Facade 和需适配的依赖名称及内容。本轮调整前适配 DLL 位于 `cache/plugins/legacy_mmdplugin/<完整摘要>/<文件名>`。保留原文件名、原始路径映射、目录验证及内容比对。无需按插件、路径长度或文件后缀切换实现。自动发现包省去 29 个 UTF-16 单元，首次启动会重建新位置的缓存，旧缓存原样保留。用 12 个安装副本中的映像、Facade、包 ID 和入口名称独立重算摘要，均与实际加载路径一致。MME 自身的缓存和配置路径没有改变。

[首帧时序修正前的 12 组](../../build/modern/clock-path-01a26bf5/cli-checked/report.json)覆盖 v0.21 和 v0.25，各自独立或与 MME 共存，每种组合分别测单个工程、追加模型、缺失工程拒绝追加。全部通过，重开成功时核对第 20 帧、模型名称和顺序，拒绝时确认没有追加，所有进程正常退出并保留源文件。原失败项的缓存 DLL 从 254 缩至 225 个单元。使用 `--fixtures` 传入 `eff-v1`、`ef25-v1`、`eff-v1-mme`、`ef25-v1-mme` 四个既有样本目录即可复跑。MME 组合使用原有 EMM，未对材质效果进行视觉验收。

[复测](../../build/modern/clock-path-01a26bf5/combo4/report.json)显示，v0.21 可在安装根长度 135、缓存路径 251 时追加模型，安装根再长 1 个单元仍失败。安装根 110 的一轮虽完成追加，关闭时出现未识别的 MME 对话框。[单独重测](../../build/modern/clock-path-01a26bf5/combo5/report.json)正常关闭，缓存路径 252 的失败仍可复现。[普通 SDK 客户端](../../build/modern/clock-path-01a26bf5/flags-285/verification.json)和 [v0.25 原包](../../build/modern/clock-path-01a26bf5/eff-285/verification.json)在 285 个单元下都通过冷启动和热启动，后者另用同一缓存的功能宿主验证粒子，启用、设备重置和重启后各有 1,010 个像素区别于停用状态。两个结果都不能推广到所有旧客户端。

#### 首帧场景与追加导入

2026-12-14。[原版头文件](../../../refs/mmd_plugin.h#L2866)的 `mmp::getDLLPath` 使用固定长度缓冲区向 Windows 直接查询模块路径。加载时已经可见这个路径。只在加载后映射源包路径无法覆盖初始化阶段。头文件本身不能解释某个客户端在 252 单元处的具体行为。

[缓存生成](../../src/plugins/legacy_runtime.cpp)把普通插件及适配依赖放在 `cache/m/<摘要>/`，把效果模块和内置桥放在 `cache/e/<摘要>/`。使用小写、无填充的 52 个 Base32 字符表示 SHA-256 的全部 256 位，文件名、哈希输入、映像内容检查和目录句柄保护不变。两条模块路径分别缩短 35 和 29 个 UTF-16 单元。MME 的启动日志随模块移入 `cache/e`。发现索引和 `data/plugins/legacy_mme/settings` 中的设置保持原位，旧缓存不自动删除。缺少稳定设置时，继续检查旧缓存中的无归属 INI，避免静默选错配置。

- 固定输入路径为 110 单元。[只缩短普通插件](../../build/modern/native-color-01a26bf5/shortdir/report.json)时，根长 145 成功，157 与 169 失败。[只缩短 MME](../../build/modern/native-color-01a26bf5/trial-only-e/report.json)时，145 与 169 仍失败。[两侧同时缩短](../../build/modern/native-color-01a26bf5/trial-both/report.json)后，157、169 和 170 都能追加模型。169 用例关窗时还遇到映射警告。
- [保留旧分派顺序的对照](../../build/modern/native-color-01a26bf5/old-frame.log)等到首帧后，原版 MME 明确报告无法为追加对象 `block_peer.efk.pmd.efk` 读取映射。原工程仅有一个对象。早先的测试可在首帧前看到两个模型并立即退出，漏掉了这个错误。
- [启动流程](../../src/main/winmain.cpp)在项目打开后通过已有消息循环处理场景更新。[完整场景](../../src/render/frame_scene.cpp)绘制完成后才交付后续文件。编译预览和延迟帧不计入。窗口被遮挡时，场景可完成而呈递计数不增长，[只等呈递的对照](../../build/modern/native-color-01a26bf5/frame-first.log)因此无法追加。窗口完全不能绘制时保留待办并继续处理消息，工程被替换时放弃原列表。单独传入文件仍直接分派，失败的工程不追加。没有按插件名称或客户端版本分支。

[原版回归](../../build/modern/native-color-01a26bf5/cli-scene/report.json)用 `--install-length 169` 固定安装根目录长度，工程和启动目录独立。v0.21、v0.25 分别单独及配合 MMEffect 0.37，单工程、追加、拒绝共 12 组全部通过。脚本核对首帧时序、帧号 20、模型顺序、完整摘要、正常退出和输入不变。[独立参数列表](../../build/modern/native-color-01a26bf5/files-scene.log)和[三种宿主文件名的 MME 测试](../../build/modern/native-color-01a26bf5/mme-final/summary.json)通过，覆盖缓存重建、设置留存、文件锁、硬链接和两代缓存的无归属配置拒绝。错误原因按当次追加的启动日志核对，兼容本地化窗口。

引入短名称前，v0.21 与 MME 共存时，安装根长 [170](../../build/modern/native-color-01a26bf5/edge-170/report.json) 可用，[171](../../build/modern/native-color-01a26bf5/edge-171/report.json) 仍只加载首个模型，对应 DLL 路径 251 和 252。之前相同边界位于根长 135 和 136。最终宿主已验证 [SDK 样本](../../build/modern/native-color-01a26bf5/flags-final/verification.json)和 [v0.25](../../build/modern/native-color-01a26bf5/real-final/verification.json) 的 285 单元冷、热启动。后者启用、重置和重启后的有效像素均为 1,010。后续短名称和后台预览验证见下节。

#### 同一缓存目录的短名称与后台效果预览

2026-12-14。原始 [mmd_plugin.h](../../../refs/mmd_plugin.h#L2866) 中的 `getDLLPath` 会直接请求模块路径。前述 252 单元边界出现在加载器已完成插件启动的场景，不能由声明本身推断第三方内部失败位置。[保留完整路径加载的对照](../../build/modern/legacy-path-01a26bf5/before-285/report.json)采用 204 个 UTF-16 单元的安装根和 285 单元的适配 DLL 路径，v0.21 与 MME 共存时只导入首个模型。

普通插件与 MME 共用[加载目录选择](../../src/plugins/loader_win32.cpp)。生成目录仍用原始 SHA-256 全摘要。加载前仅对已经核验并保留句柄的缓存父目录查询 8.3 短名称，分别展开两种拼写，核对目录相同、短名称更短且文件系统判定为同一目录，随后拼回未改名的 DLL。日志、内容校验和源包映射仍使用完整缓存身份。未适配的原包依赖和系统库沿原路径加载。没有为具体插件、版本或固定长度设例外。短名不可用或核验失败时保持原路径，无法保证不支持 8.3 的卷也能跨过旧客户端上限。

- [原版启动矩阵](../../build/modern/legacy-path-01a26bf5/cli-fixed/report.json)在 204 单元安装根下通过 12 组。v0.21、v0.25 的适配入口、MMEffect 和 MMDFacade 实际路径分别为 112、105、106 单元，完整缓存路径分别为 285、278、279 单元。测试按文件身份逐项核对，并独立重算摘要。早先失败的 [252 单元样本](../../build/modern/legacy-path-01a26bf5/short-171/report.json)在引入短名后的对照宿主中已成功追加。
- [普通 SDK 与 MME](../../build/modern/legacy-path-01a26bf5/sdk-mme-fixed/verification.json)冷、热启动均通过，未改写的相邻依赖仍从原来 243 单元的路径加载。[v0.25 原包](../../build/modern/legacy-path-01a26bf5/real-fixed/verification.json)重复启动和功能宿主回读通过，启用、设备重置和重启后均有 1,010 个有效像素。
- [最初的 MME 失败](../../build/modern/legacy-path-01a26bf5/mme-before/summary.json)暴露出仅登记加载目录时，完整缓存路径展开的相对 FX 找不到文件。[工程效果路径](../../src/exports/effect_paths.cpp)现同时接受这两个已核验的目录。[修正后的三种宿主名](../../build/modern/legacy-path-01a26bf5/mme-fixed/summary.json)均能从两种目录读取同一份工程 FX，写入和重新读取同一份稳定设置。另通过 [ACP 936 的 1,177 项](../../build/modern/legacy-path-01a26bf5/effect-native.log)和 [ACP 932 的 143 项](../../build/modern/legacy-path-01a26bf5/jp/ja-JP.log)。
- [后台效果测试](../../tests/plugins/run_legacy_startup_project.py)给原版工程的临时 EMM 副本绑定含 64 个变体的测试 FX。用 `--mode append --background-fx --install-length 204` 运行两版共存样本。[两个样本](../../build/modern/legacy-path-01a26bf5/fx-fixed/report.json)都先完成预览，后台分别再用 3.166、2.940 秒完成编译，复用字节码并完成正式场景后才开始追加。帧号保持 20，源文件不变。[关闭后台编译的负对照](../../build/modern/fx-preview-01a26bf5/negative/report.json)即便模型与帧号正确也未通过时序检查。

后续优先核对最小化再恢复期间的待导入列表和无短名卷的行为，保留完整目录和原始模型名。

任意签名、后台登记、模块初始化期请求和全进程替换仍未覆盖。更新后的[逐声明清单](mmd-plugin-coverage.json)有 1,454 项待核查、539 项部分实现、119 项仅布局核对和 2 项已验证。两处 `RewriteFunction` 和两个框选起点字段已列为部分实现。该分类不能换算成插件兼容率。

## 播放与体积

在同一个非输入桌面测试环境，用两份 Release 快照按旧、新、新、旧的次序运行 AllStar 工程。四轮都核实了原版相机及 v0.25 实际加载，项目中没有加入粒子模型。11 个模型、1,097 根骨骼、60 Hz 上限、CPU 掩码 `0xff0`、动画帧 [30, 510)，MMV 与 DXFX12 摘要相同，共享投影深度关闭。间隔取相邻提交的 QPC 差值。

| 快照 | 间隔数 | 中位数 ms | P95 ms | P99 ms | 最大 ms | 超过 25 ms | GPU 均值 ms | 蒙皮均值 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 旧 | 1,918 | 16.632 | 19.345 | 21.739 | 24.079 | 0 | 4.4023 | 0.4748 |
| 新 | 1,916 | 16.665 | 18.993 | 21.154 | 33.544 | 3 | 4.3664 | 0.4727 |

两组物理丢步均为零，姿态有限，采样覆盖完整。按图形和显存频率的 30 个共同组合加权，每组权重合计 1,528，平均间隔由 16.6652 变成 16.6732 ms，GPU 由 4.5274 变成 4.5458 ms，蒙皮由 0.4882 变成 0.4898 ms。时钟约每 100 ms 采样，未锁频。Present 返回遮挡状态，无法确认可见帧率收益。

新宿主的三次长间隔分别伴随 12.24 ms 的 Present、14.54 ms 的图形命令阶段、16.09 ms 的实际消息等待。三帧的旧插件消息分发分别为 7.7、6.2、6.5 微秒。样本不足以判断长尾变化是否由本次代码引起。后续需反向复测并跟踪提交前后的 GPU 时间戳。

宿主从 14,905,344 增至 14,917,120 字节，增加 11,776 字节。MMDFacade.dll 为 617,472 字节，摘要相同。该比较只描述本地快照。没有更改公开 MMS ABI，也没有执行全量构建或全量回归。

保存上述播放快照后，工作区并行更新了 PMD、PMX 的描边缓冲区和渲染代码。[再次增量构建的宿主](../../build/modern/facade-file-01a26bf5/integration.json)为 14,931,456 字节。重跑 PMX 文本、宿主几何缓存、v0.25 拖放和 MMEffect 验证均通过。四张粒子对照图的 SHA-256 与播放快照对应的构建全部相同。未将这个后续构建混入上表。

## 验证方法

专项覆盖 10 个 CTest、两个几何缓存程序、6 个独立桌面 SDK 场景和 6 个清单工具用例。几何缓存大模型夹具原来随并行阈值变小，只生成 5 批，断言仍要求 17 批。现在固定使用 131,073 个顶点，保留原来的两个工作线程和 17 批断言。CPU 和实际宿主缓存专项分别通过 10,381 和 828 个检查。

```powershell
$r = 'build/modern/facade-original-01a26bf5'
python.exe -B tests/plugins/run_original_legacy_plugins.py --packages "$r/packages" --host build/modern/Release/MikuMikuStudio.exe --facade build/modern/Release/MMDFacade.dll --functional build/modern/tests/mme/Release/MikuMikuDance.exe --sample "$r/sample" --effekseer25 ../tests/EffekseerForMMD_v0.25_x64/plugin/EffekseerForMMD --out "$r/file-probe" --cases ef25-drop keyboard camera-926 product mme
python.exe -B tests/plugins/run_legacy_scene_dispatch.py --build build/modern --private-desktop --mode file-sdk --mode file-throw --mode file-stop --mode drop --mode normal --mode device
```

当前负向对照单独指定 `--cases ef25 eff-drop eff`，报告保留失败退出码。下一项对照原始宿主的 v0.21 文件请求及模型对话框路径，同时复核 v0.25 的工程保存重开与效果引擎共存。

本地证据包括[构建与验证摘要](../../build/modern/facade-file-01a26bf5/review.json)、[原版插件验证](../../build/modern/facade-file-01a26bf5/evidence/final-real/report.json)、[失败对照](../../build/modern/facade-file-01a26bf5/evidence/controls/report.json)、[播放计量](../../build/modern/facade-file-01a26bf5/measurement.json)及[SDK 场景](../../build/modern/facade-file-01a26bf5/sdk/summary.json)。
