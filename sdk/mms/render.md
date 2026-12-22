# mms.render 1.0 参考

`mms.render` 提供渲染设备代次、丢失状态与设备资源租约。宿主在完整配置的生产插件运行时中提供该服务；原始兼容配置不初始化生产插件运行时。

不可变 CPU 像素使用独立的 [`mms.render.image` 1.0](render-image.md)。该服务的图像和映射租约独立于设备；本页的设备资源登记与回调规则保持不变。

DX12 主视口命令录制使用独立的 [`mms.render.dx12.viewport`](dx12-viewport.md)，可读材质、顶点属性和实时灯光 RGB，支持静止场景的逐帧累积。

**在摄像机视图画定位箭头**。`mms.render` 的帧通知没有绘图上下文。原生 DX12 可通过视口图层实现，操作步骤和跨后端 `mms.render.hud` 提案见[主视口实时 HUD 与模型定位](../../docs/abi/viewport-hud.md)。提案尚未实现。

DX12 模型材质在实际绘制前通过 [`mms.render.dx12.material` 1.0](dx12-material.md) 选择替换管线。

## 查询

成功呈现后 `frameIndex` 递增，`width`／`height` 与 `backBufferFormat` 来自真实 0 号后缓冲。初始查询在这些字段为 0。

```c
MmsRenderApiV1 render = {0};
MmsResult result = host->queryService(host->context, (MmsString){"mms.render", 10}, 1, 0, sizeof(render), &render);
if (result != MMS_OK) return result;

MmsRenderInfoV1 info = {0};
info.h = (MmsHeader){sizeof(info), 1, 0};
if (render.query(render.context, &info) == MMS_OK) {
    // info.deviceGeneration, info.lost
}
```

`lost` 为 1 表示设备处于丢失状态；恢复后设备代次递增。尺寸和格式更新要求宿主成功读取后缓冲信息。

## 设备租约

```c
static void MMS_CALL ReleaseDevice(void* context) {
    // 只释放设备相关对象；回调在 UI 线程的安全边界执行。
}
MmsRenderLeaseDescV1 desc = {0};
desc.h = (MmsHeader){sizeof(desc), 1, 0};
desc.name = (MmsString){"example.device", 14};
desc.release = ReleaseDevice;
desc.flags = MMS_RENDER_LEASE_DEVICE;
MmsHandle lease = 0;
render.acquireLease(render.context, &desc, &lease);
```

设备丢失时宿主调用释放回调并清空租约；设备恢复后插件应重新获取。插件停止时租约被静默丢弃，释放回调不会在停止流程中调用。显式 `releaseLease` 只移除租约，不调用释放回调（插件已经释放了自己的资源）。

释放回调开始前，该租约已从登记表移除，因此在回调内取消自身返回 `MMS_E_NOT_FOUND`。回调可以取消同一插件尚未执行的其他租约；成功取消后宿主不会再调用该租约的释放函数。取消不属于当前插件的租约仍被拒绝。回调抛出异常不会阻止其余租约清理。

设备丢失或释放进行中不能登记新租约。释放回调中的重复丢失、恢复通知不会递归派发或提前恢复设备；本轮释放完成后仍需正常的恢复通知。插件应在设备恢复事件后重新申请租约。

普通插件回调内检测到设备丢失时，宿主立即标记设备不可用，但延迟释放到回调返回后的安全边界。事件投递、帧入口及 Reset 准备入口检查待释放状态。设备通知状态与释放义务分别维护。

DX9 Reset 在任何本体资源清理前先完成插件租约释放。回调内请求 Reset 会返回失败并保留待恢复状态，后续帧重试；不会在回调内释放资源或调用设备 Reset。Reset 失败不恢复设备代次；后续成功恢复只递增一次。短暂丢失后，若设备直接恢复为 D3D_OK，也会通知恢复并重新允许申请租约，无需额外 Reset。

## 设备通知

设备 LOST 和 RESTORED 通知保存为最新状态及每插件投递游标，不分配临时事件节点。消息投递失败时，定时器和帧安全边界重试。消息和定时器均失败时，状态保留至后续安全帧入口，不同步进入插件回调。

多次连续丢失和恢复可合并。宿主先向所有有效插件投递最新 LOST，再投递当前 RESTORED。LOST 的代次表示失效的资源代次；投递时设备可能已恢复，不能据此假定查询结果的 `lost` 必为 1。RESTORED 在每次回调开始前必须仍对应当前可用代次。一个插件的回调再次改变设备状态时，宿主中断旧批次，其他插件不会继续收到过期的恢复通知。

同一插件已经尝试处理的通知不会因宿主重试而重复调用。插件回调抛出异常也按已尝试处理，宿主继续通知其他插件；插件负责处理自身资源重建失败，申请租约时仍须检查返回值。停止的插件不再接收通知，新建运行时不继承旧投递状态。

设备恢复通知可能在帧入口补发。如果该回调产生新的待 Reset 请求，宿主在本帧绘制和后续场景处理前退出，等待恢复完成。

## 错误

- 停止期通过 `queryService` 获取服务返回 `MMS_E_NOT_READY`；
- 已退休插件登记回调或申请租约返回 `MMS_E_NOT_READY`；
- 设备丢失或释放进行中申请租约返回 `MMS_E_NOT_READY`，输出句柄不变；
- 空描述、缺少释放回调、未知标志或超长名称返回 `MMS_E_ARGUMENT`；
- 释放不属于当前插件的租约返回 `MMS_E_NOT_FOUND`。

## 每帧回调

取得完整的 [`MmsRenderApiV1`](include/mms/render.h) 后，检查回调入口并注册观察者。

```c
if (!render.setFrameCallback || !render.clearFrameCallback) return MMS_E_UNSUPPORTED;
result = render.setFrameCallback(render.context, OnFrame, user);
if (result != MMS_OK) return result;
// OnFrame(void* user, const MmsRenderInfoV1* info) 在成功 Present 后同步运行。
// ... 结束观察时再清除回调。
render.clearFrameCallback(render.context);
```

回调在 UI 线程、其他插件回调之外运行，必须轻量、只读，不得调用宿主服务或阻塞。

## 帧阶段回调

同一张 1.0 表提供 `setPhaseCallback`／`clearPhaseCallback`。DX9 FrameDriver 通过设备恢复与场景修改检查后调用 BEGIN，在成功 Present 后调用 END。局部重绘共用该通知入口。BEGIN 表示一次绘制尝试，不保证有对应 END。没有呈现或呈现失败时不发送 END。回调收到当前帧信息与阶段值，运行在 UI 线程，必须轻量只读。其他插件回调内再次进入帧通知入口会跳过该次通知。

## C++17 封装

[`RenderServices::RequireFrame()` 和 `RequirePhase()`](include/mms/cpp/render.hpp) 检查同一张 1.0 表中的对应函数指针。检查成功后，插件可用 `SetFrameCallback`／`ClearFrameCallback` 和 `SetPhaseCallback`／`ClearPhaseCallback` 注册或清除回调。

`RenderLease::Release()` 失败时保留句柄，插件可处理错误后重试或显式 `Detach()`。向已有句柄的对象调用 `Acquire()` 返回 `MMS_E_BUSY`，不申请新租约。`TransferFrom(source)` 接受具名源对象，先释放目标句柄；失败时返回错误并保留两个句柄。移动赋值已删除，原先使用移动赋值的插件源码需要改用 `TransferFrom` 并检查结果。设备丢失后宿主可能已移除租约，此时显式释放可能返回 `MMS_E_NOT_FOUND`。

```cpp
#include <mms/cpp/render.hpp>
mms::sdk::RenderServices services;
if (mms::sdk::RenderServices::Query(host, services) == MMS_OK) {
    MmsRenderInfoV1 info{};
    services.Info(info);
    mms::sdk::RenderLease lease;
    services.Acquire("example.device", ReleaseDevice, context, lease);
    // 停止前显式释放；析构不回调宿主。
    lease.Release();
}
```

## 当前边界

已提供 DX9 FrameDriver 的帧通知、后缓冲信息、Reset 前安全释放与 C++17 包装。post 处理、租约分类、完整多视图渲染、DX12 原生与 BakePreview 独立呈现路径尚未统一。当前验证使用真实 DX9 设备、实际资源与注入的丢失或失败结果；驱动真实掉线、Win7、AMD 真机及长时间运行仍待验收。

## DX9 预览与导出帧身份

在插件启动时以 1.0 查询 `MMS_DX9_EXPORT_CONTEXT_SERVICE`，保留返回的 `MmsDx9ExportContextApiV1`。在本实例的 DX9 场景录制回调中，把输出头初始化为 `{sizeof(MmsDx9ExportContextV1), 1, 0}` 后调用 `readCurrent(api.context, &out)`。同一帧各阶段返回相同的值，`deviceGeneration` 和 `frameSerial` 与本次回调的场景帧一致。[C 接口](include/mms/dx9_export_context.h)

| 帧用途 | `isExport` | `exportMode` | `exportSessionId` |
| --- | ---: | --- | --- |
| 预览 | 0 | `PREVIEW`（0） | 0 |
| 静帧 | 1 | `STILL`（1） | 本次导出的 ID |
| 图片序列 | 1 | `IMAGE_SEQUENCE`（2） | 本次导出的 ID |
| 视频 | 1 | `VIDEO`（3） | 本次导出的 ID |

导出会话 ID 在宿主进程内单调递增，取消或失败后重开会分配新 ID。插件可按会话 ID 保存导出专用状态，回到预览时恢复自己的预览状态。序列和视频的 `outputFrame` 是会话内从零开始的输出序号；静帧为零。一次输出帧的多次渲染采样以 `sampleIndex` 从零计数。预览的两个索引均为零。

在宿主回调线程上、有效的场景录制回调之外读取会返回 `MMS_E_NOT_READY`。其他线程调用返回 `MMS_E_THREAD`。失败时保留调用者输出区原值。

## DX9 模型轮廓提交

模型轮廓回合设置 `MMS_DX9_HOST_OUTLINE_VERTEX` 时，材质提供者可以在绑定本回合状态后调用 `draw->submit(draw->context)` 提交原索引区间。宿主据此为默认顶点路径应用 Silhouette Hull，并保留材质自定义的着色器。该标志使用 `MmsDx9MaterialDrawV1::mmeFlags` 中的预留位。回调参数及提交上下文仅在本次录制回调期间有效。

## DX9 场景材质名称

`mms.render.dx9.scene` 1.5 增加 `setMaterialNames`。启用帧生命周期、效果输入和材质名称后，场景回调收到 `MmsDx9SceneFrameV1_6`。`readMaterialName` 按帧的对象索引和模型材质索引读取 UTF-16 名称，`english` 为 `0` 或 `1`。调方需要在下一次读取或当前帧结束前复制返回文本。附件和越界索引返回 `MMS_E_NOT_FOUND`。已注册的 1.4 和更早客户端仍收到原先协商的帧记录。

`mms.render.dx9.material` 1.6 增加 `setClearRecorder`。当前材质提供者在宿主主画面与阴影目标清除之前收到 `MmsDx9ClearV1`。主画面含颜色标志的清除在 `BeginScene` 之前派发，`mainTarget` 为 `1`。矩形列表和设备为回调期间借用，当前附件仍绑定在设备上。回调返回 `MMS_OK` 消费该清除，其他返回值由宿主使用原始参数清除。消费主画面清除的提供者需要接受该帧并初始化自己的绘制目标。如果提供者拒绝本帧，宿主在后续绘制前补做原始清除。提供者自己调用的 `Clear` 不经过此回调。
