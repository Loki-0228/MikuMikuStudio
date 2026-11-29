# 获取宿主采样器默认值

在 DX12 帧准备或预处理回调中，可以读取当前设备初始化时对每个采样槽生效的过滤设置。效果文件省略某一项时，可以采用该项的宿主默认值。插件通过 `queryService` 请求 `MMS_DX12_SAMPLER_DEFAULTS_SERVICE` 的 1.0 版和完整的 `MmsDx12SamplerDefaultsApiV1` 表。此前的宿主返回 `MMS_E_NOT_FOUND`。[接口定义](include/mms/dx12_sampler_defaults.h)

调用 `readDefaults(api.context, frame, stage, slot, &out)`，传入本插件收到的帧指针。将 `out.h` 初始化为 `{sizeof(out), 1, 0}`。像素阶段用 `MMS_DX12_SAMPLER_STAGE_PIXEL`，槽号为 0 到 15。顶点阶段用 `MMS_DX12_SAMPLER_STAGE_VERTEX`，槽号为 0 到 3。

`minFilter`、`magFilter`、`mipFilter` 分别报告原生设备读取到的缩小、放大与 mip 层过滤值。NONE、POINT、LINEAR、ANISOTROPIC 的数值与同名 D3D9 过滤方式对应。`maxAnisotropy` 表示最大各向异性。设备创建与重置后，宿主读取全部 20 个槽。更改各向异性设置时，宿主更新它写入的像素槽 0 到 2，插件应在下一帧重新读取。查询本身只访问快照。

成功返回 `MMS_OK`。槽号或阶段无效、缺少参数或输出过短时返回 `MMS_E_ARGUMENT`。结构版本不受支持时返回 `MMS_E_VERSION`。跨线程调用返回 `MMS_E_THREAD`。其他插件的帧、帧结束后调用、设备未能读取该槽或宿主即将关闭时返回 `MMS_E_NOT_READY`。失败时输出缓冲区保留原值。
