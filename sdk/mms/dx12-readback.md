# DX12 有界缓冲区读回

插件通过 `queryService` 查询独立的 `mms.render.dx12.readback` 1.0 服务。在当前 DX12 录制回调内排入缓冲区复制，在同一插件随后发起的调用中取得完整的 CPU 字节。宿主在实际执行的命令列表和同队列 fence 上跟踪每张票据。[C 接口](include/mms/dx12_readback.h)

## 作用域与录制

所有调用都必须在宿主 UI 线程、当前插件实例仍存活期间进行。`currentRecording(context, commands, out)` 只在宿主正在调用该实例的 DX12 录制回调时成功，并且 `commands` 必须等于宿主为该回调登记的实际生产命令列表。宿主为一次实际 list 录制事务分配不复用的 nonce，返回 DX12 设备代际和全局帧序号。它不从任意插件指针、Frame 指针、`lifetime` 或其他插件的 scope 推断录制权限。nonce 在回调结束时失效；设备代际不同、同一槽的新帧、同一帧另一 list、另一插件或实例重启都不能复用它。

插件先完成生产，把源缓冲区转换为 `D3D12_RESOURCE_STATE_COPY_SOURCE`，随后在同一回调内调用 `enqueueBuffer`。宿主在同一实际生产 list 的当前位置记录 `CopyBufferRegion`，之后插件按自己的后续用途恢复源状态。服务不猜测资源状态，不把 copy 挪到帧前端的 asset list，也不因 `Finish` 返回成功而宣布 GPU 完成。

`source` 必须是真实 D3D12 缓冲区，设备 COM 身份与该事务一致。请求必须完整落在资源 Width 内，`byteCount` 非零，所有加法和配额计算检查溢出，`sourceState` 必须恰为 COPY_SOURCE，`reserved` 为零。宿主先创建 READBACK 资源并预留所有额度，再录制 copy；录制失败不能留下半个已返回票据。源资源与可选 `backingHeap` 都只接受同设备真实 D3D12 对象。服务不保存插件自定义 IUnknown 或插件完成回调。

宿主只接受 GetHeapProperties 成功的 DEFAULT、ROW_MAJOR 缓冲区；reserved/tiled、UPLOAD/READBACK、自定义堆、无法识别的外部来源明确拒绝。committed 来源要求 backingHeap=null；placed 来源必须提供其实际所属 heap，并保证该 heap 的设备与资源一致。D3D12 没有由资源反查 placed 所属 heap 的接口，因此所属关系与子分配未重用是调用方必须保证的条件，不能声称服务已独立证明。不能作出保证的 placed/aliased 来源不得提交；服务不提供跨 allocator 的安全承诺。

backingHeap 保活不能证明放置资源的子分配所有权。插件仍须保证范围不会在 GPU 安全之前被释放、别名重用或重新写入；仅释放公共票据、取消、卸载插件或切换渲染器都不能缩短这项义务。受控保活只保护 COM 对象，不接管插件分配器。宿主检查真实资源/heap COM 设备身份和可检查的属性；不能凭 AddRef 阻止 alias 重用。

## 完成协议

`enqueueBuffer` 返回 RECORDED。提交器随后必须按具体 list 决定它是否实际进入本次 Execute 的列表：

| 事件 | 可观察结果 |
| --- | --- |
| 生产 list 未采用、Close 失败或在 Execute 前整帧放弃 | NOT_SUBMITTED；同帧其他 list 的 fence 不构成本请求完成 |
| Execute 已调用且同队列 Signal 成功 | SUBMITTED；记录实际 fence/value |
| 设备健康且该 fence 的实际 completed value 达到目标 | 允许 Map；尚未 READY |
| 完整区间 Map 与复制成功，发布前再次确认设备健康 | READY，拥有不可变 CPU 字节 |
| Map、完整复制或健康检查失败 | FAILED 或真实 DEVICE_LOST，不能发布部分数据 |
| Execute 后 Signal 失败 | FAILED 且 QUARANTINED，继续保活并计额 |

`UINT64_MAX` 的 completed value 不代表成功。只有实际 GetDeviceRemovedReason 失败才能作为物理 DEVICE_LOST；逻辑代际退休或 UI 请求切换不是 GPU 静止证明。纯协议类的健康参数仅表达可测转换条件；真实宿主必须在 CPU 复制前后调用设备健康检查并核对实际 fence，不能传固定 bool 充当硬件证据。

Execute 后 Signal 失败时，隔离作业与 Frame、NativeRenderer 的寿命分开，保留源、READBACK、实际队列和必要 fence。宿主可以对**同一保留队列**发起一次有界 drain signal；该 signal 成功、设备健康且其 fence 实际完成后才允许回收。该失败票据永远不会变为 READY。drain 仍失败而设备健康时，保留隔离资源和额度并报告 FAILED/QUARANTINED，不反复创建 fence，不把析构或逻辑退休当作安全，也不宣称无泄漏。真实设备移除后可以按设备终止语义回收。

`query` 必须可在暂停、停止继续绘帧时推动已提交作业的 fence 查询与完整 CPU 拷贝，不要求 Present、新帧、Retain 析构或插件回调。它不等待未来渲染事务。`copyReady` 只复制已拥有的 CPU 字节，不触发新的 GPU 操作。

## 票据与额度

票据绑定不复用的插件实例身份，另一插件不能查询、取消或释放。owner 结束后立即失效；旧 context/handle 不会因同 ID 插件重载而复活。READY 字节可以跨生产设备代际保留，但只能在原 owner 仍存活期间访问。

`cancel` 使 RECORDED、SUBMITTED 或 READY 的公共状态变为 CANCELLED，丢弃可见 CPU 结果；不能取消已经发出的 GPU 指令。`release` 同时取消并使公共 handle 失效。内部作业在未确定 list 是否采用、GPU 待完成或隔离期间仍持有资源并计入票据数和字节数，owner 卸载后也一样；只有安全证明成立才能释放 GPU 负担。终态失败不能由取消覆盖，随后 drain 也不能让失败结果复活。

`getCapabilities` 返回每客户端和全宿主的票据上限、单次 copy/源保活上限与总字节上限。计费至少预留 READBACK 实际分配、完整源资源分配、可选 backingHeap 完整大小及最终 CPU byteCount；重复请求保守逐次计费，所有 pending、取消后未完成和隔离作业都包含在内。整个源资源的保活不能只按 copy 的小片段计费。READY 只保留 CPU 费用；返回的 `chargedBytes` 是该票据当时的实际保留额度。当前上限为每客户端 32 张票据、全局 256 张、单次复制 16 MiB、单次源保活 256 MiB、每客户端共 128 MiB、全局共 512 MiB。插件通过 capabilities 获取实际值。宿主在记录 GPU 命令前预留票据数和字节数，超限返回 BUSY。

## 调用返回与布局

queryService 的 bytes 表示输出缓冲区容量：至少 72 字节即可，4096 字节的宿主 required-services preflight 同样有效，只写入当前 72 字节服务表。服务版本仍只接受 major=1、minor=0。七个 API 的输入/输出结构 header 则使用精确当前 size、major=1、minor=0；旧前缀和旧 minor 不回退。未知 handle 返回 NOT_FOUND，过期录制 scope 返回 STALE，错误线程返回 THREAD，退役 owner 返回 NOT_READY，错误指针、非缓冲区、错误设备或越界返回 ARGUMENT。没有该 owner 的实际录制事务时 `currentRecording` 返回 NOT_READY。

`query` 成功取得票据信息即返回 OK；请求自身结果由 `Info.state/result/gpuResult` 表示。`copyReady` 的输出 written 在有效调用开始时清零；未 READY 返回 NOT_READY，容量不足返回 ARGUMENT，不写部分字节；成功完整复制 byteCount 并写出 written。所有 C ABI 入口捕获内部异常并转换为 MEMORY 或 FAILED，输出不能留下部分新句柄。`cancel/release` 不执行插件代码。服务不提供完成回调。

Win64、pack(8) 布局为 Caps=48、Scope=32、BufferReadback=48、Info=64、Api=72 字节；API 共七个函数。状态和 GPU_PENDING/QUARANTINED/CPU_BYTES 标记分开：取消的票据仍可能有 GPU_PENDING，FAILED 也可能 QUARANTINED。单纯 Frame.End 或资源释放不代表 READY。
