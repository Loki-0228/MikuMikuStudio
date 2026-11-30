# 原生 DX12 静帧导出的预览历史

插件可用 `<mms/dx12_export_history.h>` 查询服务 `mms.render.dx12.export-history` 1.0。在不透明或带透明通道的原生静帧导出期间，视口插件可在 prepare、preprocess 和 record 回调中调用 `readPreview`。传入本次回调收到的 frame 指针，将输出头初始化为 `{sizeof(MmsDx12ExportHistoryV1), 1, 0}`。

返回 `MMS_OK` 时，`previewGeneration` 是当前工程最后一次成功呈现并接受视口效果的预览 generation。MMS 已核实预览和导出使用同一 D3D12 设备，且预览提交已在 GPU 上完成。收据限于此次静帧导出。重新打开相同路径的工程会获得新的工程标识。

插件应检查自己保留的预览资源是否属于该 generation，内容是否有效，以及尺寸、格式和状态是否适用于当前输出。在首个采样中，将所需内容复制到导出专用资源，恢复源资源状态，并保持引用直至提交完成。如果缺少此服务或适用的历史资源，可以从空历史开始。

旧宿主查询该服务返回 `MMS_E_NOT_FOUND`。在预览、视频或序列导出中调用，传入其他回调的 frame，或缺少有效预览收据时返回 `MMS_E_NOT_READY`。调用线程必须是宿主回调线程。输出尺寸不足返回 `MMS_E_ARGUMENT`，不支持的版本返回 `MMS_E_VERSION`。
