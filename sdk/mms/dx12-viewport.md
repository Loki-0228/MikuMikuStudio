# mms.render.dx12.viewport 1.4

完整配置的 DX12 构建提供 `mms.render.dx12.viewport`。宿主通过 `mms.render` 提供的原有观察接口维持原契约。此服务仅在宿主已选择 DX12 并成功进入主视口分支时回调。

完整宿主默认优先尝试 DX12 主视口，可用 `--dx9` 启动普通 DX9 渲染。DX12 保留关闭排序时的源索引顺序，开启排序时按当帧蒙皮后顶点在相机空间的深度，在每个透明材质内稳定排序。DX9 原有排序档位和跨对象设置继续由 DX9 路径处理。

插件在 UI 线程通过 `queryService` 取得 `MmsDx12ViewportApiV1`，再以 `setCallbacks` 同时登记录制和设备代次退休回调。每个宿主可登记一个录制者，第二个插件收到 `MMS_E_BUSY`。宿主在停止插件之前撤销其登记。客户端库应在 API 查询失败时拒绝启动。

## 录制阶段

宿主在模型绘制之后、捕获和 Present 之前让插件录制一条独立的 DIRECT 命令列表。回调返回 `MMS_OK` 并且列表成功关闭后，宿主按场景、插件、呈现顺序把列表提交到同一队列。其他返回值丢弃插件列表，呈现继续。宿主独占命令列表的关闭、重置、队列提交、fence 和 Present。插件的回调运行在 UI 线程，禁止嵌套消息循环、同步等待 GPU 或重新进入渲染。允许宿主日志与帧的 `retain`。

| 借用项 | 回调入口与返回状态 |
| --- | --- |
| `color` | `RENDER_TARGET`，B8G8R8A8_UNORM，可用 `colorRtv` |
| `depth` | `DEPTH_WRITE`，单采样 R32_TYPELESS，按 R32_FLOAT / TEXTURE2D 创建 SRV |
| `vertices` | `NON_PIXEL_SHADER_RESOURCE`，更新后的模型顶点，位置为记录开头的三个 float |
| `indices` | `INDEX_BUFFER \| NON_PIXEL_SHADER_RESOURCE`，R32_UINT 三角形索引 |
| `materials[i].diffuseTexture`（1.1） | `PIXEL_SHADER_RESOURCE \| NON_PIXEL_SHADER_RESOURCE`，普通二维纹理，可用资源格式创建 SRV。没有基础贴图时为空。 |

有几何时顶点缓冲来自同一帧绘制使用的 GPU 蒙皮结果。矩阵为行主序，使用行向量，D3D 深度范围为 0–1。光向量指向光传播方向。无几何时顶点和索引缓冲为空。项目路径为回调期有效的 NUL 结尾 UTF-16 字符串。

1.1 继续使用 `MmsDx12ViewportApiV1` 回调表，并扩展帧的尾部。读取 `MmsDx12ViewportFrameV1_1` 前检查 `base.h.size` 和 `base.h.minor`。材质按索引起点排序，`firstIndex` 和 `indexCount` 以索引为单位，指向同一帧的 `indices`，包括宿主在材质内部进行的透明排序。`diffuse` 为漫反射 RGBA 系数，`MMS_DX12_VIEWPORT_MATERIAL_ALPHA` 表示基础贴图可能使用 Alpha。蒙皮法线为三个 float，UV 为两个 float，其字节偏移分别由 `normalOffset` 和 `uvOffset` 提供。材质数组的有效期为回调期间，借入的纹理资源由宿主保留到对应的 GPU fence 完成。

1.2 在 `MmsDx12ViewportFrameV1_2` 的尾部添加 `lightColor`，对应当前帧 MMS 灯光颜色面板的 RGB 系数，和原生视口使用同一数据。查询服务时要求 minor 2，读取前同时检查帧头版本和大小。

1.3 继续扩展为 `MmsDx12ViewportFrameV1_3`，提供无宿主抗锯齿抖动的投影矩阵。设备代次内，当镜头、视口尺寸、时间轴位置、几何、材质或灯光变化时，非零的 `sceneRevision` 随之变化。播放、捕获和软体模拟场景传入零。静止帧的录制者可在回调内将 `*requestNextFrame` 设为 1，通知宿主重绘同一个时间轴位置。此指针有效期为回调期间。命令列表录制或关闭失败，以及姿态连续变化时，宿主忽略此请求。

1.4 的 `MmsDx12ViewportFrameV1_4::materialIdentities` 与 1.1 材质数组逐项对应。数组和 UTF-16 字符串在录制回调内有效。`modelSlot` 是 PMM 保存的模型槽位，`materialIndex` 是该模型中的材质序号。`modelPath` 可用于避免槽位重用后误匹配其他模型。材质名缺失时为空字符串。用 `MmsDx12ViewportApiV1_4::projectChanged` 在 UI 线程标记插件工程数据已改动并排队刷新视口。插件通过 `mms.serializer` 提供实际存储数据，并负责重置自己的渲染累积。这一调用用于设置提交，不应从录制回调调用。

启用 MSAA 时，宿主先解析颜色，并将每个像素的最近深度写入单采样纹理，再调用插件；插件无需切换到多采样 SRV。FXAA、TAA、SMAA 后处理在插件录制之后、捕获和呈现之前执行。时间抗锯齿的运动历史覆盖宿主绘制的模型，插件自行产生或移动的几何不提供运动历史。

借入的接口、描述符和指针只在当前回调有效。宿主保留录制命令所引用的宿主资源至 fence 完成。插件用 `retain` 为命令引用的每个插件 DX12 对象登记一个强引用，包括资源、描述符堆、根签名和 PSO。宿主每帧最多接收 48 个对象，到对应 slot 的 fence 完成后释放。禁止登记由插件 DLL 自行实现的 COM 对象。命令引用的插件内存与描述符内容在 fence 完成前保持有效且不可覆写。宿主开始同一 slot 的下一次回调前等待其 fence，窗口缩放与设备退休也先等待旧帧。任何借用项的状态转换由录制者在返回成功前恢复。

`deviceGeneration` 在新设备创建时递增。退休回调只用于丢弃对应代次的缓存，宿主在能够安全进入插件代码时交付。插件必须在收到新代次时重新创建所有设备资源。卸载时插件释放自身引用，已录制列表的引用由宿主管理。
