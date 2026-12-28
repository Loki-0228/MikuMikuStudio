# Facade 对象身份与 32 位别名

需求：`FACADE-OBJECT-IDENTITY-GUARD-01`。

## 2026-12-03 · 卡 C 的编号契约

现代 MMS 的 `MMDFacade.dll` 通过 `ExpGetPmdID`（序号 27）和 `ExpGetAcsID`（序号 3）发行别名。宿主私有入口 `MMSLegacyObjectRefAt` 按旧接口的密集下标取得编辑器源对象的 `MmsObjectRef`，与渲染所用的临时代理分开。别名表以对象种类、128 位稳定 ID 和生命周期代次为键，模型与附件共用一个非零 32 位计数器。同一存活对象的槽位或绘制顺序改变时保号，删除后恢复、同槽重建或重开 PMM 产生新代次时换号。

内置 MMHack 的帧登记、当前对象查询及 Facade 的名称、来源路径、附件父对象读取共用这两个 getter。反查只认当前存活集合。已发行记录随 Facade 实例保留，空间随不同对象生命周期数增长；计数器耗尽时，新对象取号返回 0，帧入口拒绝发布无效集合。绘制顺序、密集下标、骨骼序号及旧 EMM 的 `Pmd1`／`Acs1` 文件编号仍沿用原协议。别名仅在进程内使用。

原版 MMD 的 classic 转发保留。显式安装外部原版 MMHack 时，宿主在加载该 DLL 前选择地址低位协议，满足其 `restore(id)` 约定；这个组合仍受原有低位碰撞限制。通过内置桥运行原版 MME 0.37 使用现代别名。宿主 EXE 的两个同名原始导出保留旧值，原生 SDK 继续只传稳定身份。

本轮发布输入为完整配置 x64 Release。宿主 SHA-256 为 `b872d25d4aa0019d878fa241cf446e71daf35d01c9ef070bd92e266c7642f4e0`，Facade SHA-256 为 `122e84f69a78e50a2f908671cd8576427c98219b00e6063b07922f160d8c09ff`。75 份 SDK 头文件与上一版逐份相同，DXFX12 的 27 头文件／15 服务聚合哈希为 `9f2ef8d221e3fb76066046f1d4256b0eaa45088d58b5203ace4d2c0b94ccc7fe`。发行文件清单（本地证据 `build/facade-alias-card-c-20261203/release.json`，未随本文发布） · SDK 逐文件收据（本地证据 `build/facade-alias-card-c-20261203/sdk.json`，未随本文发布）

普通 DX9 宿主与内置桥承载的原版 MME 0.37 分别经历空场景、载入 A、载入 B、删除 A、保存及独立进程重开。普通宿主载入 A 后有 24,165 个像素发生变化；MME 删除 A 后，EMM 的 `Pmd1` 指向 `second.pmx` 并绑定 `blue.fx`。两组保存前与重开后的 480×270 RGBA 均零像素差。四个正式窗口位于非输入桌面，系统进程句柄退出码全部为 0。首次 MME 驱动错误地要求 Facade 映射在 EXE 邻接目录，退出码为 0；复测核对了隔离安装中实际的同缓存映射路径和完整哈希。普通宿主（本地证据 `build/facade-alias-card-c-20261203/runtime/plain-01/receipt.json`，未随本文发布） · 原版 MME（本地证据 `build/facade-alias-card-c-20261203/runtime/stock-02/receipt.json`，未随本文发布） · 首次驱动记录（本地证据 `build/facade-alias-card-c-20261203/runtime/stock-01/receipt.json`，未随本文发布）

8 项 CPU 契约全部通过。真实加载 Facade 的测试宿主先让两个模型和一个附件的旧 ID 均为 `0xfedc0010`，再核验三个不同的新别名、同槽换代和外部 MMHack 原号。Router 实际验证跨帧的创建、绘制、删除和重建；附件投影验证模型重排、父模型与骨骼切换、旧附件号失效。classic 的 37 个导出按名称和序号核对。首次沙箱执行在已有 EMM 路径夹具失败；相同二进制在 Windows 用户临时目录完成含 OS 8.3 路径的完整回归。CPU 收据（本地证据 `build/facade-alias-card-c-20261203/cpu.xml`，未随本文发布） · 首次沙箱日志（本地证据 `build/facade-alias-card-c-20261203/collision-tests.log`，未随本文发布）

受控父绑定写回通过正例 19 步与 8 个拒绝用例。实际执行父模型删除、两次恢复及旧批次 Undo／Redo，父模型保持同一稳定 ID，代次依次为 8、12、14，子对象引用与骨骼身份保留。9 个父写回宿主加上前述 4 个渲染宿主，共 13 个正式验收进程从系统句柄读到自然退出码 0。首次选用的旧夹具生成器退出 2，尚未启动正式宿主。正式夹具按本轮源码和生产库构建，复用了 SHA-256 匹配的 x64 内嵌资源，随后完整资源生成也确认逐字节相同。父写回九例（本地证据 `build/facade-alias-card-c-20261203/runtime/parent-02/result/report.json`，未随本文发布） · 首轮夹具记录（本地证据 `build/facade-alias-card-c-20261203/runtime/parent-01/result/report.json`，未随本文发布） · 构建与全部验收汇总（本地证据 `build/facade-alias-card-c-20261203/verification.json`，未随本文发布）

## 2026-12-01 · 身份守卫历史记录

以下各节描述 12 月 1 日的实现及当时未完成项。

本轮为后续统一的 Facade-owned opaque ID 建立必要的安全边界：现代 MMS 不再通过 hook 猜测低 32 位 backing，也不把未知 ID 当作地址；SceneRouter 在进入场景前拒绝不合法或有歧义的 ID 集合。本轮没有替换现有 Exp ID 的发行方式，也没有完成唯一 ID 映射。现有 ID 若发生截断碰撞，当前处理是拒绝该轮场景，尚不能让两个碰撞对象同时正常工作。

源码冻结清单（本地证据 `build/facade-identity-guard-20261201/source-manifest.json`，未随本文发布）记录实际叠加文件；本轮汇总验证记录（本地证据 `build/facade-identity-guard-20261201/verification.json`，未随本文发布）列出构建、CPU 契约、真实运行及未完成项。

## State 的现代与 classic 边界

`dll_entry.cpp` 成功绑定宿主 API 后，按 `native_scene_host` 同步 State 模式。模式转换时清理上一身份域的 backing；重复同步同一模式保留当前宿主提供的映射。

现代模式下：

- `record_host_output` 不再围绕 COM 输出槽扫描偏移并按指针低 32 位插入候选。
- 仅接受有效的非零 32 位 ID；`object_backing` 查不到已登记映射时返回空结果，不再把 ID 转换成指针。
- SceneRouter 继续使用宿主显式提供的完整 backing、资源和名称通路；这次只禁止猜测和缺失回退，没有完成这些私有宿主依赖的迁移。

classic 模式保留原版 MMD 的输出槽恢复及地址回退。测试中的原 classic fixture 继续验证该行为，没有把原版 MMD 的恢复入口统一关闭。

## SceneRouter 的预检与副作用边界

现代宿主完成模式绑定后，每次普通 `begin_scene` 先建立本轮 ID 快照，检查负数计数、模型与附件合计超过 65536 的计数、零 ID、模型内重复、附件内重复、模型与附件跨类重复，以及采集前后计数漂移。非空集合还要求显式 backing 回调。

计数或 ID 不合法返回 `E_INVALIDARG`，缺失必要通路返回 `E_UNEXPECTED`；分配失败转换为 `E_OUTOFMEMORY`，其他预检异常转换为 `E_FAIL`。现代 begin 的重入返回 `D3DERR_INVALIDCALL`，不进入第二轮处理。

预检失败时，不能先调用 GPU `BeginScene`、初始化或 create/delete/begin 等插件回调，也不能读取并更新帧时间、播放状态或清屏状态。现有 draw state、models、backing map、当前对象、场景完成标记及 COM 引用计数保持不变。模式转换自身的身份域清理发生在绑定边界，不属于预检失败后发布的新场景状态。

预检允许调整 Router 私有快照缓冲区，不承诺内部容量完全不变。实现持有两份可复用 vector：一份保留模型／附件顺序，一份作为复制后排序及查重的 scratch。该轮场景登记对每个对象的 ID getter 调用一次，后续登记和绘制使用这一快照，避免再次取得另一组 ID。计数 getter 仍会复读以检查漂移。

65536 是快照对象总数的预算保护，不是宿主实际槽位数量或新的 SDK 上限。排序预检有相应时间成本，缓冲区首次准备或扩容仍可能分配；models、backing 和资源维护也有自己的工作量。本轮不宣称整体零分配、整体 `O(1)` 或已有帧耗提升。

## 已执行的 CPU 契约

contracts.log（本地证据 `build/facade-identity-guard-20261201/contracts.log`，未随本文发布）记录以下四项实际 CTest，全部通过：

| CTest 名称 | 覆盖边界 |
|---|---|
| `legacy_adapter_renamed_host` | Facade 原有导出转发 |
| `legacy_adapter_missing_host_exports` | 宿主缺少必要导出时拒绝加载 |
| `legacy_mmhack_scene_router` | 原 fixture、State 模式和现代身份预检 |
| `facade_native_attachment` | 原生附件只读及 modern 不回退边界 |

State 没有独立的专测 executable；其用例位于 `legacy_mmhack_scene_router_tests`。本轮新增或保留的检查包括：

- 两个相隔 4 GiB、低 32 位相同的 fake 64 位地址，只作为键使用，不解引用，不真实分配巨量内存。
- 与 backing 地址低位不同的合法高位 unsigned opaque ID，可以独立登记；这不代表发行器已经改成 opaque ID。
- 冷启动和已有暖缓存状态下的零值、同类／跨类重复、非法计数、计数漂移、OOM、异常及重入拒绝。
- 拒绝时已有场景、backing 和 COM 引用不被部分更新；合法模型及附件可以共存，create、current ID 和 delete 保留正确对象身份。
- 原 classic 输出槽恢复、资源替换、路径、生命周期等已有 fixture 继续通过。

随后补验两个 vector 准备分配点各自失败，并在独立实例中恢复成功；暖容量测试在禁止新增分配时到达 ID getter，证明 scratch 容量被复用。最终 Router 构建（本地证据 `build/facade-identity-guard-20261201/router-final-build.log`，未随本文发布）与最终测试（本地证据 `build/facade-identity-guard-20261201/router-final-test.log`，未随本文发布）通过；该追加只改测试，没有改变已完成真实运行的新 Facade 映像。

这些 CPU 夹具不代替原版 MME 的真实运行，也不扩展为所有第三方插件兼容结论。

## 构建输入与普通运行验收

本轮基于 `build/facade-native-attachment-20261201/source` 冻结源码，仅叠加 State、SceneRouter、合并入口及对应 Router 测试；公开 SDK 没有变化，没有重新编译宿主或六项下游插件。实际重编范围是 `MMDFacade`、`mms_legacy_mmhack_core` 和上述 CPU 契约目标，参见构建日志（本地证据 `build/facade-identity-guard-20261201/build.log`，未随本文发布）。

沿用的宿主为上一轮已验收 `MikuMikuStudio.exe`。上一轮汇总验证（本地证据 `build/facade-native-attachment-20261201/verification.json`，未随本文发布）所引用的普通只读运行报告（本地证据 `build/facade-native-attachment-20261201/run-b7801e087fb145f295d96c8c4d8ddb90/report.json`，未随本文发布）记录其 SHA-256 为 `cb2ea778083436e2c84c0e7971b9218a8c3ab9f26c07d00045da8e45bf46bfb6`。本轮没有把并行物理实现或新增物理能力带入该宿主。

新 Facade 与复用宿主的真实 MME 冷、热运行已经通过。开关读回（本地证据 `build/facade-native-flags-20261201/run-3be93a9fbbab4a869247961a48399005/report.json`，未随本文发布）覆盖两次初值及 44 次切换；附件只读读回（本地证据 `build/facade-native-attachment-20261201/run-d525501791ae40e28de0fe844aa7843f/report.json`，未随本文发布）覆盖 16 次同帧对照和两次同进程重开。两套报告验证实际映射的新 Facade 哈希、原版 MME 的合法导入重写和同缓存、免清单加载、正常销毁及输入文件未变，均在非输入私有桌面运行。附件报告继续明确 `ordinaryHistoryComplete=false`，并未跳过该缺口后声称完整历史通过。

## 后续身份迁移仍需保留的约束

已有外部原版 MMHack 路径依赖 `restore(id)` 恢复地址并读取私有 `+0x240` 附件字段。直接改变 Exp ID 数值而没有完整替代该路径，会破坏已有消费者。本轮的 fail-closed 检查不能替代这些消费者的迁移。

后续应继续建设 Facade 自有 ID 映射、完整虚拟投影及资源／名称解析通路。原生 SDK 不应为此加入 `legacyAlias` 或 `hostPointer`。`MMSLegacyObjectBacking` 与 `MMSGetModelNameW` 私有宿主依赖仍然存在，不能因本轮禁止猜测就记为已退休。

普通启动的父对象绑定仍走旧写回路径，普通父绑定 Undo／Redo 历史验收未完成，参见[上一轮边界说明](facade-native-attachments.md)。唯一 ID 发行、完整旧路径兼容及上述历史闭环均继续保留为后续工作；本轮不提升兼容覆盖状态。

本轮候选为 MMS-ABI-20261201-identity-guard-win64.zip（本地证据 `build/packages/MMS-ABI-20261201-identity-guard-win64.zip`，未随本文发布），SHA-256 为 `00940555af2678d864669bcdd13647d7a2a93f76db44cc4a99b7d3c20fdba64b`。宿主、内置插件及 SDK 沿用上一轮已验收版本，仅替换新 Facade 并更新验收清单；无外部稳定部署改动。
