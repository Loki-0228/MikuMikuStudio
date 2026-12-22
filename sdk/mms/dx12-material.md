# mms.render.dx12.material

完整 DX12 宿主提供 [逐材质绘制接口](include/mms/dx12_material.h)。在 UI 线程查询服务 1.0，用 `setSelector` 注册选择回调。注册多个插件时，宿主按加载顺序查询，采用第一个成功返回且属于当前设备的管线。插件拒绝、更换失败或回调抛出异常时，宿主继续查询，最后使用内置管线。传入空回调撤销注册。宿主在停止插件时禁止进一步调用。

宿主在原生 DX12 模型主视口的每个可见模型材质绘制前选择管线。回调收到模型路径、槽位、材质名、材质序号、基础颜色和纹理、索引区间、设备代次及当前管线描述。透明通道通过 `MMS_DX12_MATERIAL_TRANSPARENT_PASS` 标记。宿主使用当帧按原规则排序的索引、现有绑定和相同的绘制次数，随后绘制轮廓。后续接口版本也可接收轮廓、附件和地面投影的请求。

## 几何通道序列

查询 1.1 并用 `setProgramSelector` 注册后，宿主提供 `MmsDx12MaterialDrawV1_1`。扩展参数给出对象绘制类型、基础贴图、球面贴图和 Toon 贴图状态。主视口支持普通对象、自阴影对象和轮廓调用，1.0 注册只收到原来的对象调用。

`MMS_DX12_GEOMETRY_OBJECT_SS` 对应 MME 在宿主着色器材质绘制回合收到的 `object_ss`。PMX 的「接收自阴影」标志仍作用于本体光照。开启宿主着色器材质绘制时，清除这项材质标志也会收到 `object_ss`。离屏回放沿用同一套选择规则。

`program.submit` 可提交至多 64 个当前设备的 PSO，宿主为同一份几何按序绘制。零个 PSO 表示这个效果有意省略该次绘制。回调最多提交一次，成功后返回 `MMS_OK` 并将旧版输出指针留空。PSO 与旧接口共享宿主根布局、几何和输出目标。离屏调用者将通道描述头的 minor 置为 1 后，新宿主通过 `MmsDx12OffscreenDrawV1_1` 提供同一提交机制。

材质服务 1.14 支持在几何脚本的 `DRAW_BUFFER` 和 `DRAW_BUFFER_BLEND_FACTOR` 命令上附加 `MMS_DX12_GEOMETRY_SCRIPT_LEGACY_PIXEL_CENTER`。宿主将该次绘制的视口原点向右、向下各移半个像素，裁剪矩形继续使用附件的尺寸。插件可用此标志重现 Direct3D 9 的整数像素中心。

材质服务 1.19 沿用 1.18 的服务表，也支持将此标志附加到 `DRAW` 和 `DRAW_BLEND_FACTOR` 索引几何绘制。主画面和离屏回放均使用当前附件的尺寸。几何脚本结束时，宿主恢复原视口。

## GPU 常量

1.6 的 `setGpuUniformSelector` 接收 `MmsDx12MaterialDrawV1_6`。扩展保留普通绘制、投影和 ZPLOT 的请求类型，可并用 1.3 的 CPU 常量块。按 1.6 注册时，通过 `gpu.submit` 提交脚本和 GPU 常量区间。每个顶点或像素常量区间的偏移和长度按 16 字节对齐，同一阶段的目标区间须互不重叠。宿主在当前设备上从处于 `COPY_SOURCE` 的缓冲区合成最终常量，并保留该资源直至帧 fence。

`gpu.assetCommands` 在选择回调内借出同队列的资源准备命令列表。该列表先于当前帧的主画面和离屏几何执行，回调通过提供的 `retain` 登记它使用的对象。设备代次内的 `frameSerial` 区分每次渲染采样。常规绘制的 `materialTextures` 提供基础、球面和 Toon 贴图。离屏请求 minor 8 与载体请求 minor 9 使用 `MmsDx12OffscreenDrawV1_6` 提供相同能力。

## 创建材质管线

复制 `*draw->pipeline`，替换 `PS` 为已编译的像素着色器。沿用宿主的顶点着色器、根签名、图元类型、光栅、混合、深度、RTV、DSV 及采样状态。直接在 `draw->device` 创建管线，回调以 `MMS_OK` 转移一个 COM 引用。缓存键须包括设备代次、着色器内容及管线变体。每个变体的样本数、RTV 布局、混合、填充和剔除状态可能不同。返回 `MMS_E_NOT_FOUND` 表示该材质使用其他插件或宿主的管线。

借用的参数只在当前回调有效。宿主保留被采用的 PSO 至对应帧的 GPU fence 完成。插件可以释放自己的缓存引用，或在下一次收到新设备代次时重新创建缓存。回调在 UI 线程执行，可创建 D3D12 管线和记录诊断日志。不得同步等待 GPU、派发窗口消息或重入渲染。

内置顶点着色器向像素着色器提供 `SV_Position`、视图空间法线 `NORMAL`、UV `TEXCOORD0`、附加 UV `TEXCOORD1` 和视图空间朝向 `TEXCOORD2`。像素着色器可使用 `t1` 基础贴图、`t2` 球贴图、`t3` Toon 贴图及 `s0` 线性循环、`s1` 线性钳制采样器。启用宿主着色器抗锯齿时，保留 `SV_Target0` 的颜色、`SV_Target1` 的运动和线性深度输出及 `SV_Target2` 的轮廓覆盖输出。具体插值和常量布局以 [宿主 HLSL](../../src/render/d3d12_native.hlsl) 为准。

材质服务 1.15 的内置顶点着色器增加视图空间反射向量 `TEXCOORD7` 和球面纹理坐标 `TEXCOORD8`。两个值均在每个顶点计算，供兼容固定功能纹理级的像素着色器插值使用。

从 1.16 起，`TEXCOORD1` 提供 PMX 第一组附加 UV 的四个分量，`TEXCOORD9` 到 `TEXCOORD11` 分别提供第二至第四组。旧版着色器仍可读取 `TEXCOORD1.xy`。

材质服务 1.17 的绘制常量 `b0.c48.xyz` 提供视空间平行光方向，供兼容固定功能逐顶点照明的着色器使用。SDK 中的 [顶点投影 HLSL](include/mms/cpp/dx12_geometry_vertex.inl) 与宿主共用，保留几何、运动矢量和轮廓的输出语义。

几何绘制常量 `b0.c13.xy` 是半视口尺寸，`.z` 为轮廓模式（0 为经典，1 为 Silhouette Hull），`.w` 是沿视线后推的有符号比例。界面的 −50% 和 200% 分别对应 `-0.5` 和 `2.0`。负值使轮廓线靠近相机，前移量随正面挤出的收回而衰减。材质顶点着色器将完整的 `float4` 传给 `MmsDx12ProjectGeometryVertex`，即可跟随宿主轮廓设置，请勿对 `.w` 使用 `saturate`。原有的 `float2` 调用继续生成经典轮廓。

材质服务 1.18 沿用 1.17 的服务表。固定功能绘制矩阵在 `b0.c49`、`b0.c53`、`b0.c57` 分别提供行主序的世界、视图和投影矩阵。`b0.c61.xyz` 提供世界空间平行光方向，`b0.c61.w` 为 1 时表示默认启用法线归一化。`b0.c48.w` 为 1 时，配件顶点的 `t0` 已包含配件放置。此时顶点着色器可以使用同一顶点索引从 `t62` 读取配件局部位置和法线，结构为 `MmsDx12GeometrySourceVertex`。模型继续从 `t0` 读取变形后的顶点。这组绑定适用于主画面、离屏几何和阴影深度回合。

在改变映射、重载着色器或撤销选择后，从回调外调用 `requestRedraw` 可刷新当前画面并使已有视口累积失效。该调用只处理预览，映射的保存由插件负责。[场景后处理](dx12-viewport.md) 继续在默认场景通道之后执行，可同时注册。

## 地面投影

查询 1.4 并用 `setDrawStateSelector` 注册，可在主视口收到 `MMS_DX12_GEOMETRY_SHADOW` 回调。该回合由工程的地面投影开关、灯光方向和对象投射设置控制。`MmsDx12MaterialDrawV1_4` 附带对象投影矩阵和模板参考值。`worldSuffix` 右乘在对象世界矩阵上，随后应用原相机矩阵。模板缓冲可用时参考值为 2。

沿用普通通道的方式提交管线或对象脚本。提交零个绘制命令可以抑制当前材质的地面投影。早期支持的绘制类型保留各自的请求结构。离屏重放可通过 `MMS_DX12_OFFSCREEN_PASS_SHADOW_MINOR` 请求同样的地面投影回合，回调使用 `MmsDx12OffscreenDrawV1_4`。

## 自阴影贴图

查询 [`mms.render.dx12.material` 1.0](include/mms/dx12_material.h) 并用 `setSelector` 注册，可接收主场景的 `MMS_DX12_GEOMETRY_ZPLOT` 回调。宿主在场景预处理前绘制这个回合。使用 `MmsDx12MaterialDrawV1` 读取当前对象并提交管线或对象脚本。目标槽 0 为单采样 `R32_FLOAT`，其红色通道是自阴影比较值。独立的 `D32_FLOAT` 缓冲进行硬件遮挡。目标和深度缓冲均以 1 清除。

绘制后，`MMS_DX12_FRAME_DATA_SHADOW` 的 `selfShadowMap` 指向实际比较资源。ZPlot 使用上述红色通道，原生深度路径使用深度资源。调用方应根据 [帧阶段与标志](dx12-viewport.md) 判断可用性。

插件可以返回 `MMS_E_NOT_FOUND` 让宿主绘制默认深度，或提交空回合抑制当前材质的投射。公开的 `t5` 在后续主场景和离屏对象通道中可读取确定后的阴影贴图。离屏重放继续省略 ZPlot 回合。

## 纹理调制

查询 1.7 并用 `setTextureModulationSelector` 注册。`MmsDx12MaterialDrawV1_7` 在 1.6 的绘制结构后附带当前材质的基础纹理和球面纹理加算、乘算 RGBA 值。宿主读取求值后的 PMX 材质变形数据。没有相应数据时，加算为零，乘算为一。1.6 及更早版本的选择器继续接收原有请求布局。

查询 1.8 并用 `setEdgeColorSelector` 注册。在 `MMS_DX12_GEOMETRY_EDGE` 回合中，`MmsDx12MaterialDrawV1_8::edgeColor` 提供按 MME 规则读取的当前轮廓颜色。着色器路径提供浮点颜色，固定管线路径提供首个索引顶点的打包漫反射分量。1.7 的选择器继续接收 1.7 布局。

查询 1.9 并用 `setGroundShadowColorSelector` 注册。地面投影回合使用 `MmsDx12MaterialDrawV1_9`，其 `groundShadowColor` 提供 `GROUNDSHADOWCOLOR` 需要的环境色乘积和模型或配件 Alpha。1.8 的选择器继续使用 1.8 布局。

对象的 `b0` 常量在 `c42.y` 为 `1` 时通过 `c43` 提供兼容 MME 的 `TOONCOLOR` RGBA，用于主画面和离屏对象回合。宿主自身的光照仍读取 `c35`，既有入口和寄存器位置沿用原布局。

`c42.z` 为 `1` 时，`c44` 至 `c47` 依次提供当前回合的 `DIFFUSE`、`AMBIENT`、`SPECULAR` 和 `EMISSIVE` RGBA。主画面和离屏回放采用相同布局，常量步长保持为 768 字节。
