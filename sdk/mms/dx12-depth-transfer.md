# 深度与模板采样转换

`mms.render.dx12.depth-transfer` 1.0 提供宿主在当前设备上使用的深度与模板传输策略。插件可用同一策略在原生 DX12 命令中还原效果。服务表与策略结构定义在 [dx12_depth_transfer.h](include/mms/dx12_depth_transfer.h)。

通过 `queryService` 请求 `MMS_DX12_DEPTH_TRANSFER_SERVICE` 的 1.0 版及完整的 `MmsDx12DepthTransferApiV1`。旧宿主返回 `MMS_E_NOT_FOUND`。需要兼容旧宿主的插件应在启动时选择性地查询该服务。

在本插件的帧准备或预处理回调内调用 `readPolicy(api.context, frame, format, samples, &policy)`，传入回调收到的帧指针。将 `policy.h` 初始化为 `{sizeof(policy), 1, 0}`。`format` 是类型化的 DSV 格式，支持 D16_UNORM、D24_UNORM_S8_UINT、D32_FLOAT、D32_FLOAT_S8X24_UINT。`samples` 表示多采样一侧的完整 Count 和 Quality。Count 的有效范围是 2 到 32。策略可因设备、格式与采样描述而异。

`depthExpand` 与 `stencilExpand` 分别描述单采样到多采样的深度与模板行为。`depthResolve` 与 `stencilResolve` 描述反向转换。`depthSample` 和 `stencilSample` 仅在对应的解析策略为 COPY_SAMPLE 时表示从零开始的源样本索引。

| 策略 | 含义 |
| --- | --- |
| UNKNOWN (0) | 宿主尚未确定该平面的行为 |
| COPY_SAMPLE (1) | 扩展时复制单个输入样本，解析时使用指定样本 |
| KEEP (2) | 保留目标平面的原值 |
| UNSUPPORTED (3) | 该转换没有可用的操作 |
| AVERAGE (4) | 取样本平均值 |
| MIN (5) | 取样本最小值 |
| MAX (6) | 取样本最大值 |

返回 `MMS_OK` 时读取各个平面的结果。跨线程调用返回 `MMS_E_THREAD`。帧指针过期、使用其他插件的回调，或当前阶段未提供查询时返回 `MMS_E_NOT_READY`。无效指针、格式、采样数或过短的输出结构返回 `MMS_E_ARGUMENT`，不支持的输出结构版本返回 `MMS_E_VERSION`。调用失败时输出缓冲区保留原值。
