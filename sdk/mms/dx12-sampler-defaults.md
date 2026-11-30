# 获取宿主采样器默认值

在 DX12 帧准备或预处理回调中，可以读取当前设备初始化时对每个采样槽生效的过滤设置。效果文件省略某一项时，可以采用该项的宿主默认值。插件通过 `queryService` 请求 `MMS_DX12_SAMPLER_DEFAULTS_SERVICE` 的 1.0 版和完整的 `MmsDx12SamplerDefaultsApiV1` 表。此前的宿主返回 `MMS_E_NOT_FOUND`。[接口定义](include/mms/dx12_sampler_defaults.h)

调用 `readDefaults(api.context, frame, stage, slot, &out)`，传入本插件收到的帧指针。将 `out.h` 初始化为 `{sizeof(out), 1, 0}`。像素阶段用 `MMS_DX12_SAMPLER_STAGE_PIXEL`，槽号为 0 到 15。顶点阶段用 `MMS_DX12_SAMPLER_STAGE_VERTEX`，槽号为 0 到 3。

`minFilter`、`magFilter`、`mipFilter` 分别报告原生设备读取到的缩小、放大与 mip 层过滤值。NONE、POINT、LINEAR、ANISOTROPIC 的数值与同名 D3D9 过滤方式对应。`maxAnisotropy` 表示最大各向异性。设备创建与重置后，宿主读取全部 20 个槽。更改各向异性设置时，宿主更新它写入的像素槽 0 到 2，插件应在下一帧重新读取。查询本身只访问快照。

成功返回 `MMS_OK`。槽号或阶段无效、缺少参数或输出过短时返回 `MMS_E_ARGUMENT`。结构版本不受支持时返回 `MMS_E_VERSION`。跨线程调用返回 `MMS_E_THREAD`。其他插件的帧、帧结束后调用、设备未能读取该槽或宿主即将关闭时返回 `MMS_E_NOT_READY`。失败时输出缓冲区保留原值。

## 在首帧前读取

插件在启动、编译效果或打开分配窗口时，可以查询独立的 1.0 服务 `MMS_DX12_SAMPLER_SNAPSHOT_SERVICE`，取得完整的 `MmsDx12SamplerSnapshotApiV1` 表。用宿主主线程调用 `readCurrent(api.context, stage, slot, &out)` 即可读取当前生效的宿主默认值。这个接口也可在渲染回调外使用。调用只读取宿主缓存在内存中的值；其他效果在绘制期间设置的设备状态不会覆盖这份快照。

设备创建、重置或修改过滤选项时，宿主更新相应槽位。设备重置期间没有有效快照时返回 `MMS_E_NOT_READY`。需要复现效果引擎创建时语义的插件可在创建时保存读数。例如，MME 预处理使用像素槽 1 的 `mipFilter != MMS_DX12_SAMPLER_FILTER_NONE`。输出结构、槽号、线程、错误码与上面的读取接口一致。仅提供帧内读取的宿主对这项服务返回 `MMS_E_NOT_FOUND`。

## 读取当前对象的完整基态

效果执行器需要复现宿主进入某次绘制时的状态时，应使用帧的 `readObject`，输出独立的 `MmsDx12SamplerStateSnapshotV1`。将 `out.base.h` 初始化为 `{sizeof(out), 1, 0}`，传入 `item=NULL`、`bone=-1`。服务仍是当前 `mms.render.dx12.viewport` 1.0，现有帧、函数表与对象返回结构的尺寸不变。

`MMS_DX12_OBJECT_MATERIAL_SAMPLER_STATE` 的 `slot` 必须为 0，只能在当前材质选择回调的同步调用范围内读取。离开此回调后返回 `MMS_E_NOT_READY`，跨线程读取返回 `MMS_E_THREAD`。嵌套的材质选择返回后，外层回调重新读取时仍对应外层对象。

`MMS_DX12_OBJECT_SCENE_SAMPLER_STATE` 的 `slot` 是帧对象索引。宿主返回该场景载体实际绘制入口的状态；没有可用载体记录时使用第一个普通绘制入口，没有这两种记录时返回 `MMS_E_NOT_FOUND`。PMX 与配件的状态由宿主绘制路径确定，不能按效果属于场景或对象来猜测寻址方式。

`pixelMask` 的低 16 位及 `vertexMask` 的低 4 位分别标记有效槽。每个有效槽包含过滤、各向异性、独立 U/V/W 寻址、ARGB 边界色、浮点 LOD 偏置、最大 mip 级与 sRGB 开关，数值沿用 D3D9 状态定义。只继承效果未显式设置的字段，显式 0 或 FALSE 仍覆盖基态。每个 SAS pass 都从这份基态开始；一个 pass 的写入不能成为下一 pass 或另一个效果的默认值。DX12 使用匹配的真实 SRV 视图实施 sRGB 取样，sRGB 边界色需先转成 DX12 描述符采用的线性值。
