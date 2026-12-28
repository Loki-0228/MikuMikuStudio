# mms.render.dx12.viewport

Windows 现代完整档按 [DX12 头文件](include/mms/dx12_viewport.h)查询 `mms.render.dx12.viewport`，传入 `1, 0, sizeof(MmsDx12ViewportApiV1)`。预览与导出共用 `MmsDx12ViewportFrameV1`。后处理使用独立的 1.0 表。宿主只接受当前 1.0，不协商历史次版本。Win7 档关闭 DX12。所有 Windows 档均不需要 Vulkan 或 Qt。

现代档默认优先尝试 DX12，`--dx9` 锁定 DX9。旧 MME 效果启用时保留 D3D9 视口，包括 D3D9On12。旧效果已关闭且具备合适原生回调时，宿主再按[当前条件](../../src/render/d3d12_native.cpp#L6276)选择原生路径。DX12 关闭排序时保持源索引顺序，启用时按蒙皮后相机空间深度稳定排序。DX9 保留自身排序和跨对象设置。

插件在 UI 线程通过 `queryService` 取得 `MmsDx12ViewportApiV1`，再以 `setCallbacks` 同时登记录制和设备代次退休回调。每个宿主可登记一个录制者，第二个插件收到 `MMS_E_BUSY`。宿主在停止插件之前撤销其登记。客户端库应在 API 查询失败时拒绝启动。

播放预览时，主视口与图层的 `timelineSeconds` 取同一播放光标，`timelineFrame` 取对应的 30 FPS 作者帧，接近整数时先吸附再向下取整。暂停时按编辑帧取值。蒙皮后变形使用同一时刻，回退到同一作者帧内更早的位置也会清零时间差。独立后处理表的导出专用字段在预览中保持为零。

导出时，宿主在每个输出帧的首次采样固定世界、视图和投影矩阵。后续续采沿用这组三个矩阵。工程修订、时间或输出尺寸中途变化会中止当前输出。

## 编辑预览有序后期

通过 `queryService` 协商 [`mms.render.dx12.postprocess` 1.0](include/mms/dx12_postprocess.h)。未构建 DX12 的宿主返回 `MMS_E_UNSUPPORTED`。每个插件可用 `setPass` 登记一个后期回调及对应的退休回调。宿主按 `order` 从小到大调用，同值保持加载顺序。传两个空回调撤销登记。回调与退休期间修改登记返回 `MMS_E_BUSY`，其他线程调用 `setPass` 返回 `MMS_E_THREAD`。

原生 DX12 编辑视口完成场景、已有视口录制和宿主抗锯齿后，调用有序后期，再绘制编辑 HUD 并呈现。每个回调收到独立的 DIRECT 命令列表，以及同一个单采样 B8G8R8A8_UNORM 颜色目标。宿主预先绑定 RTV、视口和裁剪区域。插件需保持颜色资源的 `RENDER_TARGET` 入场与返回状态，不得关闭、重置或提交列表，也不得嵌套渲染或等待 GPU。只有返回 `MMS_OK` 且成功关闭的列表才会按顺序提交。设备仍可用时，回调失败后将继续调用本帧剩余的插件。检测到设备移除时，宿主停止派发和提交本帧，退休失效的设备代次，并可用新代次恢复预览。导出中的设备移除终止当次导出并进入原有失败处理。

`deviceGeneration` 标识设备代次，`frameSerial` 在该代次递增。每帧以实际宽高和当次借入的颜色目标为准。回调返回后不可再读取借用的结构、命令列表或 CPU 描述符。通过 `retain` 为提交使用的原生 D3D12 对象保留引用，宿主在该帧的 GPU fence 后释放。撤销或替换登记时同步退休旧登记已用的代次，已保留的 GPU 引用仍由宿主持有。窗口退出或设备退休时，宿主在清理设备前派发已用代次的退休，未收到帧的登记无需退休。

`setPass` 只登记预览。视频、图片序列和单张导出通过 `setPassModes` 显式选入。

### 导出最后一次采样后的有序后期

查询 `mms.render.dx12.postprocess` 1.0 并通过 `getModes` 读取宿主支持的导出位与本插件已选入的模式。`setPassModes` 分别接受预览标志 `MMS_DX12_POSTPROCESS_PREVIEW` 和导出模式位，支持不透明视频、透明 MOV、透明或不透明图片序列与单张图片。未知位及空回调携带非零位返回 `MMS_E_ARGUMENT`。预览与导出共用完整的 1.0 帧结构。

符合原生导出条件时，单独选入的后期插件即可启用 DX12 导出。宿主绘制场景并完成一次采样。存在选入的主视口录制者时，主录制者可续采，后期阶段只在最后一次采样结束后调用一次。宿主在首帧锁定该导出模式的主录制者、后期插件及其顺序。会改变所选模式成员或顺序的修改返回 `MMS_E_BUSY`。

原生导出中，实际参与的主视口帧准备与预处理回调返回 `MMS_OK` 表示完成，`MMS_E_NOT_FOUND` 表示明确跳过可选阶段。其他错误（包括参与者返回 `MMS_E_NOT_READY`）终止当前导出，未完成的帧不进入后处理或编码器。未登记主录制者时仍可单独使用有序后处理。预览及独立图层的错误策略各自保持不变。

回调接收 `MmsDx12PostprocessFrameV1`。导出携带模式、零基输出帧、最后一帧已累计的样本数以及有符号时间轴位置和秒数。`sampleCount` 含最后一次采样，预览中导出模式为零。透明目标沿用预乘 BGRA，宿主在输出支持 Alpha 的格式时转换为直通 Alpha。有序后处理录制失败或列表关闭失败会终止本次导出，当前帧不交给编码器或文件发布，已用的设备代次退休。原生设备或场景在导出开始时无法使用时，沿用原录制入口。

## 主场景背景层

命名层生产者可以通过 `publishLayer` 发布 `scene.background`。使用单采样二维 `B8G8R8A8_UNORM` 或 `R8G8B8A8_UNORM` 颜色纹理，提供已完成曝光和色调映射的显示颜色，Alpha 写 1。将资源置于可供像素着色器读取的状态，混合方式设为 `MMS_DX12_LAYER_BLEND_NONE`，不启用自动合成。

宿主在场景预处理结束后将背景铺满当前主颜色目标，随后绘制图片或视频背景、网格和几何体。该步骤不写深度、运动矢量或其他颜色目标。透明导出跳过此层。没有生产者发布背景时沿用原清屏和媒体背景设置。

## 录制阶段

宿主在模型绘制之后、捕获和 Present 之前让插件录制一条独立的 DIRECT 命令列表。回调返回 `MMS_OK` 并且列表成功关闭后，宿主按场景、插件、呈现顺序把列表提交到同一队列。预览中其他返回值丢弃插件列表并继续呈现。宿主独占命令列表的关闭、重置、队列提交、fence 和 Present。插件的回调运行在 UI 线程，禁止嵌套消息循环、同步等待 GPU 或重新进入渲染。允许宿主日志与帧的 `retain`。

| 借用项 | 回调入口与返回状态 |
| --- | --- |
| `color` | `RENDER_TARGET`，B8G8R8A8_UNORM，可用 `colorRtv` |
| `depth` | `DEPTH_WRITE`，单采样 R32_TYPELESS，按 R32_FLOAT / TEXTURE2D 创建 SRV |
| `vertices` | `NON_PIXEL_SHADER_RESOURCE`，更新后的模型顶点，位置为记录开头的三个 float |
| `indices` | `INDEX_BUFFER \| NON_PIXEL_SHADER_RESOURCE`，R32_UINT 三角形索引 |
| `materials[i].diffuseTexture` | `PIXEL_SHADER_RESOURCE \| NON_PIXEL_SHADER_RESOURCE`，普通二维纹理，可用资源格式创建 SRV。没有基础贴图时为空。 |

有几何时顶点缓冲来自同一帧绘制使用的 GPU 蒙皮结果。矩阵为行主序，使用行向量，D3D 深度范围为 0–1。光向量指向光传播方向。无几何时顶点和索引缓冲为空。项目路径为回调期有效的 NUL 结尾 UTF-16 字符串。

读取 `MmsDx12ViewportFrameV1` 前检查 `h.size` 和版本。材质按索引起点排序，`firstIndex` 和 `indexCount` 以索引为单位，指向同一帧的 `indices`，包括宿主在材质内部进行的透明排序。`diffuse` 为漫反射 RGBA 系数，`MMS_DX12_VIEWPORT_MATERIAL_ALPHA` 表示基础贴图可能使用 Alpha。蒙皮法线为三个 float，UV 为两个 float，其字节偏移分别由 `normalOffset` 和 `uvOffset` 提供。材质数组的有效期为回调期间，借入的纹理资源由宿主保留到对应的 GPU fence 完成。

`lightColor` 对应当前帧灯光颜色面板的 RGB 系数，和原生视口使用同一数据。

`unjitteredWorldViewProjection` 提供无宿主抗锯齿抖动的投影矩阵。设备代次内，当镜头、视口尺寸、时间轴位置、几何、材质或灯光变化时，非零的 `sceneRevision` 随之变化。播放、捕获和软体模拟场景传入零。静止帧的录制者可在回调内将 `*requestNextFrame` 设为 1，通知宿主重绘同一个时间轴位置。此指针有效期为回调期间。命令列表录制或关闭失败，以及姿态连续变化时，宿主忽略此请求。

`MmsDx12ViewportFrameV1::materialIdentities` 与材质数组逐项对应。数组和 UTF-16 字符串在录制回调内有效。`modelSlot` 是 PMM 保存的模型槽位，`materialIndex` 是该模型中的材质序号。`modelPath` 可用于避免槽位重用后误匹配其他模型。材质名缺失时为空字符串。用 `MmsDx12ViewportApiV1::projectChanged` 在 UI 线程标记插件工程数据已改动并排队刷新视口。插件通过 `mms.serializer` 提供实际存储数据，并负责重置自己的渲染累积。这一调用用于设置提交，不应从录制回调调用。

`requestRedraw` 从 UI 线程排队刷新视口，不标记工程已修改。`setEditorWindow` 登记当前 UI 线程的非模态设置对话框，宿主将该窗口及子控件的消息交给 Win32 对话框导航。关窗应传空句柄注销。

`setPreviewCallbacks` 登记一个优先预览录制者。它启用期间由它录制视口，常规录制者的登记仍然有效。清除优先预览后下一帧恢复常规录制。设备退休时通知两个已登记的录制者。

插件可在录制回调中调用 `recordOffscreen`，将宿主已蒙皮的模型重新绘制到插件提供的单采样颜色目标和 D32_FLOAT 深度缓冲。插件负责视图、清除和资源状态转换。宿主重放使用当前帧的摄像机、材质贴图和索引范围，分不透明及透明两轮。每个材质的选择回调收到可复制的宿主 PSO 描述，返回兼容 PSO 的一个引用，或用 `MMS_E_NOT_FOUND` 跳过该材质。宿主将选中的 PSO 保留到 fence 完成。插件在重放后重新绑定自己的命令列表状态。

`setCarrierFilter` 可在 UI 线程登记附件过滤器。宿主只向当前视口录制者查询，过滤器确认由该录制者处理的可见附件后，才允许跳过这些附件的普通几何绘制。过滤回调只读取插件已准备的工程状态。重放回调和过滤回调均不能触发新一帧或重新进入渲染。

`objects` 提供只读场景快照。检查帧头版本和大小后，可读取模型和附件的槽位、源文件、绘制顺序、显示状态和附件父模型与父骨骼。`readObject` 在当前回调内读取命名骨骼、表情或附件参数。传空名称读取对象矩阵，指定非负骨骼序号可直接读取模型骨骼。矩阵值使用行主序，标量和向量从 `values[12]` 开始。帧同时提供原生视口的世界、相机和投影矩阵。

`readObject` 的空名称查询使用 `MmsDx12ObjectValueV1`。结果设置 `MMS_DX12_OBJECT_MME_COLORS` 时，`mmeColors` 提供场景效果载体首个绘制回合的 `EgColor`、`SpcColor` 和 `DifColor`。

用 `readObject` 查询 `MMS_DX12_OBJECT_SCENE_FIXED_STATE` 时，传入载体在帧对象数组中的索引、空名称、骨骼索引 -1 和 `MmsDx12SceneFixedStateV1`。结果提供载体首个可绘制回合的世界矩阵、环境光和固定管线材质。材质分量按漫反射、环境、镜面和自发光 RGBA 排列。

`MmsDx12ObjectValueV1` 还包含同一绘制回合的材质布尔值。结果设置 `MMS_DX12_OBJECT_MME_FLAGS` 时，按 `mms/mme_material.h` 中的位定义读取 `mmeFlags`。

启用 MSAA 时，宿主先解析颜色，并将每个像素的最近深度写入单采样纹理，再调用插件；插件无需切换到多采样 SRV。FXAA、TAA、SMAA 后处理在插件录制之后、捕获和呈现之前执行。时间抗锯齿的运动历史覆盖宿主绘制的模型，插件自行产生或移动的几何不提供运动历史。

借入的接口、描述符和指针只在当前回调有效。宿主保留录制命令所引用的宿主资源至 fence 完成。插件用 `retain` 为命令引用的每个插件 DX12 对象登记一个强引用，包括资源、描述符堆、根签名和 PSO。宿主按帧保留登记对象，到对应 slot 的 fence 完成后释放。禁止登记由插件 DLL 自行实现的 COM 对象。命令引用的插件内存与描述符内容在 fence 完成前保持有效且不可覆写。宿主开始同一 slot 的下一次回调前等待其 fence，窗口缩放与设备退休也先等待旧帧。任何借用项的状态转换由录制者在返回成功前恢复。

`deviceGeneration` 标识一次渲染器／视口会话代次，在新渲染器实例创建时递增（包括在**同一健康 `ID3D12Device`** 上为静帧或视频导出创建的独立渲染器）。退休回调用于丢弃绑定到该代次和交换链的资源及缓存，宿主在能够安全进入插件代码时交付。插件应在收到新代次时重建与该代次／目标绑定的渲染资源，但**无需在 `GetDeviceRemovedReason()` 未报告设备移除时清空按适配器或设备作用域缓存的已编译着色器字节码**。卸载时插件释放自身引用，已录制列表的引用由宿主管理。

设备移除也会触发退休。插件应在退休回调中释放该代次持有的设备、队列及设备对象，并将失败的 GPU 读回结果丢弃。宿主可以在同一进程重建设备，后续预览及导出使用新代次。导出收到设备移除错误时，当前采样失败，宿主执行该输出格式的失败处理。

## 同帧副相机

原生 DX12 的图层录制、预处理和主录制回调可用 [`recordSceneView`](include/mms/dx12_viewport.h) 绘制当前采样时刻的场景。只在录制线程、当前回调内调用。阴影前准备和图层预请求不提供此入口。普通图层的 `recordOffscreen` 为空，仍可使用 `offscreen` 调用 `recordSceneView`。后处理需要由前面的生产者发布图层再读取。

例如，监视器可用已算好的副相机矩阵，排除承载画面的模型。以下 C++ 片段假设 `frame` 是当前帧指针，`slot` 来自当前对象表，两个矩阵均为 16 个 float。

```cpp
if (!frame->recordSceneView) return MMS_E_UNSUPPORTED;
MmsDx12SceneViewExcludeV1 screen{MMS_DX12_OBJECT_MODEL, slot};
MmsDx12SceneViewV1 request{{sizeof(request), 1, 0}};
request.width = 960;
request.height = 540;
request.samples = 1;
request.clearColor[3] = 1.f;
std::copy_n(view, 16, request.view);
std::copy_n(projection, 16, request.projection);
request.exclude = &screen;
request.excludeCount = 1;
MmsDx12FrameLayerV1 image{{sizeof(image), 1, 0}};
const auto result = frame->recordSceneView(frame->offscreen, &request, &image);
if (result != MMS_OK) return result;
```

- 行向量按 `frame.world * request.view * request.projection` 变换。若副相机矩阵已将场景坐标直接转换到相机坐标，则用 `inverse(frame.world) * cameraView` 填入 `request.view`，消去主相机轨道变换。镜面可提供反射视图和斜近裁剪投影。
- `frame.lightDirection` 是当前时间线的世界空间光向量，未按主相机旋转。世界空间着色时直接使用。视空间着色时让光向量和法线处于同一坐标系。高光和基于视线的反射仍会随观察方向变化。
- 复用蒙皮和变形结果，按原生材质绘制，不推进物理或调用嵌套效果。支持材质内透明排序。未返回深度，不执行跨材质排序、描边、地影、自阴影或完整效果栈。
- 每帧最多 16 个请求。宽高各为 1 至 16384，采样数为设备支持的 1、2、4 或 8。矩阵及清屏色须有限，`flags` 和 `reserved` 均为零。可按模型或附件的类型和槽位排除最多 512 项。
- 宿主丢弃独立命令列表时归还该列表占用的全部副相机名额。之前成功的列表及其输出仍然有效。宿主等待对应的 `frame.slot` 上一次提交完成后，才可按请求顺序复用尺寸和采样数相同的目标。复用不延长插件的借用期限。
- 成功后重新绑定调用方的渲染目标、描述符堆、管线与视口。返回的 `image.color` 是未命名的单采样 BGRA8 UNORM，状态为 `PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE`。在本次录制中采样，或填入唯一的 `image.name` 再调用 `publishLayer` 供同帧后续回调查询。不得缓存借用指针到下一帧。
- 参数、版本、设备能力、线程、重入或预算检查失败时不改输出。调用方应检查返回值，避免使用旧图。独立 DLL 示例见 [scene_view_probe.cpp](../../tests/plugins/scene_view_probe.cpp)。
- 开始录制后发生资源创建等异常，即使插件忽略错误并返回成功，宿主仍会丢弃受影响的列表。预览时图层和主录制各用独立列表，可以保留已完成的场景。预处理共用场景列表，异常会使本次整帧失败。导出时任一录制异常均中止当前采样。

## 命名图层和导出边界

在摄像机视图定位指定模型时，可在同一次图层回调里读取显示骨骼、按无抖动矩阵投影、发布透明箭头图层。图层还会经过后处理。参见[原生 DX12 定位步骤](../../docs/abi/viewport-hud.md#现有原生-dx12-路径)及尚未实现的跨后端 HUD 设计。

`setLayerProducer` 登记图层生产者及对应的设备代次释放回调。`publishLayer` 在当前帧中发布具名颜色与可选深度。单独登记图层或 GPU 变形器不能启动原生 DX12 导出。主录制者或有序后处理至少有一方选入相应模式，且场景满足原生导出条件时才会进入该路径。

每次图层录制使用独立命令列表。宿主仅接受成功录制并关闭的列表，失败时撤销本次发布、替换、资源保留和续采请求。预览继续尝试后续生产者。导出遇到录制错误时中止当前帧。没有发布或续采请求时，`MMS_E_NOT_FOUND` 或 `MMS_E_NOT_READY` 可表示该生产者跳过本次采样。预览与导出分别跟踪参与录制的设备代次，结束时只通知实际参与的生产者。

原生导出启动时，运行日志记录设备代次、模式及主录制、后处理、图层和蒙皮后 GPU 变形的登记情况。因场景限制或缺少选入而使用 DX9 时，已登记阶段的跳过原因可在原生状态和日志中查看。当前 1.0 没有单独声明图层或变形器必须参与导出的字段。详见[管线验收](../../docs/development/pipeline-and-platforms.md)。

## 视频导出

C++17 插件可从源码 SDK 的 [`mms/cpp/dx12_viewport.hpp`](include/mms/cpp/dx12_viewport.hpp) 使用 `Dx12ViewportVideoServices`。封装提供服务查询、两个回调登记槽、导出选入、当前采样元数据和续采请求。插件负责保留回调上下文，直到成功清除登记或宿主移除插件。

插件用 1.0 查询 `MmsDx12ViewportApiV1`。在 UI 线程调用 `setVideoExportEnabled(context, 1)` 选入不透明导出，传 0 撤销。其他值返回 `MMS_E_ARGUMENT`，非 UI 线程调用返回 `MMS_E_THREAD`。首帧锁定活动录制者，优先预览录制者优先于常规录制者。未选入主录制者的场景仍可由选入的有序后处理启动原生导出。

导出期间，修改任一录制回调登记会返回 `MMS_E_BUSY`。活动录制者调用选入开关或修改载体过滤器也会返回 `MMS_E_BUSY`。这使录制函数、用户上下文和退休函数在整个导出设备代次内保持有效。

视频回调的 `h.minor` 为 0，`h.size` 覆盖 `MmsDx12ViewportFrameV1`。借用目标按编码器选定的 **输出分辨率** 分配。在同一设备代次内，`outputFrame` 和 `sampleIndex` 分别从零开始。宿主在同一输出帧的采样之间保持 `timelineFrame`、`timelineSeconds` 及非零 `sceneRevision`。60 FPS 等输出可以让相邻输出帧落在同一个整数帧，插件应以输出帧或 `sceneRevision` 区分累积。

在帧准备、预处理或录制回调中调用 `readVideoSampleInfo` 获取当前采样信息。输出是可复制的 `MmsDx12VideoSampleInfoV1`，在同一次采样的各阶段中一致。必须传入本插件当前回调收到的帧指针。预览返回 `MMS_E_NOT_FOUND`，无效回调上下文返回 `MMS_E_NOT_READY`，非 UI 线程调用返回 `MMS_E_THREAD`。失败保留输出原值。续采仍由录制回调通过 `requestNextFrame` 决定。

每次进入回调时 `*requestNextFrame` 初值为 0。成功的回调将其设为 1 时，宿主安排下一次采样并保持当前输出时刻。保持 0 表示该帧可编码，其他值使导出失败。宿主等待 GPU 完成，读回最终颜色并送给现有编码器，再推进输出帧。导出使用独立设备代次，每帧回调次数上限为 `MMS_DX12_VIEWPORT_VIDEO_EXPORT_MAX_SAMPLES`。超过上限、回调出错、读回失败或场景发生变化时，宿主停止导出，当前未完成帧不会编码。

录制者在该代次收到过任一视频渲染回调时，会在完成、取消、失败或退出时收到一次对应代次的退休通知。宿主先等待已提交的 GPU 命令，再发送退休通知，随后释放录制者登记限制。编辑 HUD 和编辑视口的时间抗锯齿历史不进入输出。

`setVideoExportModes` 可为当前录制者选择 `MMS_DX12_VIDEO_EXPORT_OPAQUE`、`MMS_DX12_VIDEO_EXPORT_ALPHA` 或两者。传 0 关闭全部模式，未知位返回 `MMS_E_ARGUMENT`。`setVideoExportEnabled` 继续只控制不透明模式。导出期间活动录制者修改模式返回 `MMS_E_BUSY`。

在帧准备、预处理或录制中调用 `readVideoExportMode` 可读取宿主为当前导出设备代次锁定的模式，访问约束与 `readVideoSampleInfo` 相同。透明模式适用于单视图 PNG 编码 MOV。宿主用透明黑清除颜色目标，录制者向 B8G8R8A8_UNORM 目标写入预乘 Alpha，现有编码器在写入 PNG 时还原为直通 Alpha。

`getVideoExportModes` 返回宿主支持和本插件已选入的两组位掩码。`setVideoExportModes` 可另外选择 `MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_ALPHA` 或 `MMS_DX12_VIDEO_EXPORT_IMAGE_SEQUENCE_OPAQUE`，两者分别用于 PNG、DDS 序列及 BMP、JPG、DIB、PFM、HDR 序列。每张图片沿用视频帧结构、续采和退休规则。宿主完成采样后才发布该帧，转换 PNG 和 DDS 的预乘 Alpha，保留编号规则及已发布的图片。PFM 和 HDR 沿用 B8G8R8A8 渲染输入。

支持 `MMS_DX12_VIDEO_EXPORT_STILL_ALPHA` 和 `MMS_DX12_VIDEO_EXPORT_STILL_OPAQUE` 的宿主通过 `getVideoExportModes` 公布对应位。插件可分别选入 PNG、DDS 单张导出及其他格式的单张导出。单张图片的 `outputFrame` 恒为 0，`timelineFrame` 保留当前的有符号编辑帧，采样期间维持该帧和当前编辑姿态。宿主等最后一次采样成功后才写入图片，沿用单张导出的覆盖确认和文件发布规则。取消或回调失败会退休当前导出代次。

宿主在锁定录制者前检查导出选项与场景来源。未选入的模式、立体和其他不受原生录制支持的设置使用原录制流程。

## 材质 Toon 与球面贴图

`readMaterialStyles` 在视口录制回调或视频帧录制回调内读取只读材质数组。返回的 `MmsSpan` 逐项对应帧的 `materials`，`recordVersion` 为 1，`stride` 为 `sizeof(MmsDx12ViewportMaterialStyleV1)`。数组在当前回调期有效，纹理由宿主保留到对应的 GPU fence 完成。

`toonRamp` 提供材质选择的 Toon 渐变贴图。`sphereMap` 提供球面或副贴图。`sphereMode` 为 0 时关闭，1 为乘法，2 为加法，3 为以 `uv2Offset` 读取顶点 UV2 前两个 float 的副贴图。纹理为空时该材质缺少相应资源。

原生几何程序的 `materialFlags` 提供基础纹理、球面贴图、Toon 及子纹理状态。球面贴图乘法、加法和子纹理模式可通过 `MMS_DX12_GEOMETRY_SPHERE_MAP_ADD` 与 `MMS_DX12_GEOMETRY_USE_SUBTEXTURE` 区分。位掩码还提供绘制的加算混合状态、角色透明显示和自阴影范围，用于绑定旧式 FX 的逐材质参数。已有插件可继续只检查其使用的位。

## 场景输出与后处理

`setSceneTargets` 在预处理回调中为主几何绘制指定最多四个颜色附件和一个深度附件。辅助槽可留空。`recordOffscreen` 使用 `MmsDx12OffscreenPassV1`，通过 `flags` 中的 `MMS_DX12_OFFSCREEN_PASS_HAS_TARGETS` 指定独立附件，`MMS_DX12_OFFSCREEN_PASS_EDGE` 请求轮廓，`MMS_DX12_OFFSCREEN_PASS_SHADOW` 请求地面投影。离屏重放沿用当前视图和蒙皮结果。插件按契约负责资源状态。材质选择器从 `MmsDx12OffscreenDrawV1` 读取投影、模板和绘制标志。

`readSceneOutputs` 在后处理回调中返回宿主实际采用的主场景附件。槽 0 和深度已解析为实际资源，包括宿主默认附件和 MSAA 解析后的附件。返回的颜色槽索引与着色器输出索引对应，空槽保持原位。主颜色资源若与 `frame.color` 相同，进入回调时为 `RENDER_TARGET`。其余颜色附件可直接作为着色器资源读取，深度附件为 `DEPTH_WRITE`。录制者在返回前恢复自行转换的状态，并将最终画面绘制到 `frame.color`。一次或多次离屏重放的输出由插件自己的目标集管理。各次重放可使用不同尺寸和格式。后处理可在一个着色器中同时读取这些离屏结果和主场景附件。

通过 `setPostprocessImages` 和 `readPostprocessImages` 传递额外图像。当前录制者在预处理中提交一批已经录制或同步至当前队列的 DX12 二维图像。每个图像提供单采样资源和与资源兼容的 SRV 格式，分辨率与格式可独立设置。颜色、深度等主场景附件仍通过 `readSceneOutputs` 获取。额外图像必须在预处理返回前处于 `PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE`，资源须属于当前设备，其他队列的写入须在使用前完成同步。

宿主按提交顺序复制记录并保留引用到当前帧 GPU fence。一次成功提交替换该帧先前的提交，空提交清除批次。预处理失败或没有提交时，后处理收到空批次。后处理读取的 `MmsSpan` 只在当前回调内有效，`recordVersion` 为 1，`stride` 为 `sizeof(MmsDx12PostprocessImageV1)`。后处理录制者可以在一次着色器调用中采样整个批次及主场景，并将结果写入视口或导出帧。此服务复用原生 DX12 资源与队列。

同一资源不能同时作为额外图像和主场景附件。`setPostprocessImages` 与 `setSceneTargets` 都会拒绝造成重叠的请求，并保留此前已接受的批次和附件。

预览中，若后处理回调失败或命令列表无法关闭，宿主丢弃后处理命令。主场景槽 0 指向插件目标时，宿主将槽 0 恢复到视口。相同格式与尺寸使用 GPU 拷贝，可采样的其他格式与尺寸使用全屏绘制。导出仍把回调失败报告为导出失败。


## 光源投影与首个绘制

视口服务可通过 `readObject` 查询 `MMS_DX12_OBJECT_LIGHT`。使用槽位 0、骨骼索引 −1 和名称 `ShadowViewProjection` 可读取当前原生 DX12 阴影贴图的行主序投影，阴影关闭时返回零矩阵。名称 `Direction` 返回绘制时安装的灯光方向。

查询 `MMS_DX12_FRAME_DATA_SHADOW` 时，按 `MmsDx12FrameShadowDataV1.flags` 分别判断矩阵与贴图能否使用。每个帧槽开始录制时清除两项。地面投影的 `MMS_DX12_FRAME_SHADOW_GROUND` 独立判断。

| 主场景阶段 | `MMS_DX12_FRAME_SHADOW_MATRIX` | `MMS_DX12_FRAME_SHADOW_SELF_MAP` |
| --- | --- | --- |
| `POST_SKIN` 正在写入顶点 | 无 | 无 |
| 帧准备回调 | 本帧拟合完成后可读 | 无 |
| 阴影绘制后的预处理 | 本帧拟合完成后可读 | 与场景 `t5` 相同的比较资源 |

关闭自阴影或没有投射几何时，这两位均为零。缺少贴图标志时，指针、宽高和资源状态均清零，格式为 `DXGI_FORMAT_UNKNOWN`。宿主内部的白色占位纹理不对外发布。回调中借用的资源遵循当前帧的生命周期。

视口服务另提供 `MMS_DX12_OBJECT_MME_LIGHT_CAPTURE`。传入槽位 0、空名称、骨骼索引 −1 和 `MmsDx12MmeLightCaptureV1`。首次跟踪到索引绘制后，`base.flags` 含 `MMS_DX12_OBJECT_MATRIX`，`base.values` 为该绘制的光源视图投影。其余字段保存该次捕获的世界矩阵、相机视图和设备灯光方向。普通配件绘制包含配件放置变换，配件 ZPlot 绘制按原版的矩阵运算次序撤销该变换。整帧没有新的索引绘制时保留最近一次捕获，首次捕获之前标志为零。

在帧准备回调 `Prepare` 中可读取上一帧留下的捕获。本帧若有受跟踪绘制，场景预处理回调 `Preprocess` 已可读取本帧的首笔捕获。

## 场景效果载体

`setObjectCarrierFilter` 在 UI 线程登记批量载体过滤器。宿主在准备几何前向当前视口录制者提供完整对象列表，包含不可见对象、对象类型、槽位与绘制顺序。插件可以为同路径的多个实例分别决定是否接管校验通过的场景效果。插件将要接管的可见对象对应字节设为 1 并返回 `MMS_OK`，宿主省略该实例的普通几何、轮廓和阴影。场景快照仍可读取其姿态和控制参数。

回调中的对象列表与结果缓冲仅在调用期间有效。失败会放弃该次过滤结果。批量过滤器启用时取代同一插件登记的按路径过滤器。插件使用空回调注销，视频导出期间遵守相同的录制者锁定规则。

批量过滤器为需要执行 `Draw=Geometry` 的载体同时设置 `MMS_DX12_CARRIER_CONSUME` 和 `MMS_DX12_CARRIER_KEEP_GEOMETRY`。插件在 `MmsDx12OffscreenPassV1.flags` 中设置 `MMS_DX12_OFFSCREEN_PASS_CARRIER`，带上类型及槽位调用 `recordOffscreen`，宿主将该载体的首个有效几何范围交给材质选择器，可通过几何脚本提交着色器和绑定。回放沿用已蒙皮的数据，显式绑定本次请求的颜色和深度附件。常规场景和普通离屏请求继续省略载体。无有效几何时回放为空操作。

`readAssetCommands` 可在预处理回调内借出同队列的资源准备命令列表。此列表在主画面和所有离屏绘制之前执行，宿主负责关闭和提交。插件用返回的 `retain` 保留命令使用的资源与管线，并在回调结束前恢复借入资源的状态。几何选择器可提交原生 DX12 GPU 常量。

`readAssignmentMaterialCounts` 在预处理回调内提供对象的材质数量。返回的 `MmsSpan` 按帧 `objects` 数组的顺序排列，每个对象占一个 `uint32_t`，`recordVersion` 为 1。模型的数量包含本帧没有提交绘制的材质，配件返回零，仍可分配整体效果。插件可以据此独立遍历对象和子材质的效果分配。数据只在当前回调内有效。

`readDrawMaterialCounts` 在帧准备和预处理回调中按同一布局提供模型与配件的绘制子集数量。隐藏对象和无图元的子集仍计入槽数。`readAssignmentMaterialCounts` 报告可单独分配的材质数量。绘制子集数量可用于提前验证整个对象的绘制技术，包括本帧未提交的子集。

`MmsDx12OffscreenDrawV1::edgeColor` 提供轮廓回合的 `EDGECOLOR`，`groundShadowColor` 提供地面投影回合的颜色。检查绘制头的版本和大小后按当前回合读取。

`setFramePrepare` 登记帧准备回调。宿主在每个实际渲染样本的 ZPlot 阴影记录前通知当前视口录制者，回调使用场景对象快照及无抗锯齿抖动的相机矩阵。插件可读取对象、材质数、帧时钟及视频样本信息，也可借用资源准备命令列表。该列表在阴影、离屏和主几何绘制前执行。

`readCarrierTextureModulations` 在帧准备与预处理中返回按场景对象排列的纹理调制快照。每项是一个 `MmsDx12TextureModulationV1`，包含首个可绘制主体材质的基础纹理与球面纹理加算、乘算 RGBA 值。附件和无可用材质的模型提供中性值。回合版本 10 和 11 分别给场景几何重放、载体几何重放的选择器提供逐材质调制值。

主视口阴影前准备回调中的 `commands` 和 `recordOffscreen` 为空。图层预请求复用同一个回调入口，使用独立的 `commands`，其 `recordOffscreen` 仍为空。回调和借入数据仅在调用期间有效，视频导出期间遵守当前录制者的锁定规则。

## 图层依赖声明

原生清单的 `capabilities` 可以声明下表中的能力。资源名部分遵循清单的小写标识符规则，最长 63 字节。与本帧实际发布的名称比较时忽略 ASCII 大小写。图层依赖只控制帧内录制，清单的 `dependencies` 仍只控制插件装载与停机。

| 声明 | 宿主行为 |
| --- | --- |
| `render.layer.write.<name>` | 声明可能发布的资源。一个名称只能有一个声明写入者，实际可按帧省略发布。 |
| `render.layer.read.<name>` | 必需读取。当前帧必须有对应写入者成功录制并发布该名称。其他节点的同名覆盖不能满足这个条件。 |
| `render.layer.optional.<name>` | 存在写入者时排在它之后。资源缺失或录制失败时，消费者仍可执行并查询实际可用的输入。 |
| `render.layer.request` 和 `render.layer.prepare-write.<name>` | 当前视口录制者提供回放且存在几何与回放接口时，先调用消费者的 `setFramePrepare` 回调。预请求可以发布提示资源，成功且无提示时仍可触发回放。 |
| `render.layer.replay` | 仅当前视口或导出锁定的主录制者可参与回放。至少一次预请求成功后才调用，使用辐射修订和 `recordOffscreen`，每个样本至多一次。不能同时声明为请求方。 |
| `render.preview.host-edges`、`render.material.empty-edges` | 前者为接管预览保留宿主轮廓，后者允许材质选择器的空扩展边缘脚本使用宿主轮廓。普通 `Submit(..., 0)` 保持隐藏语义。 |

注册、启停、预请求入口或回放录制者变化时重新编排。无依赖的节点按 `order` 和宿主实例顺序稳定执行。缺少必需写入者、重复声明写入者、自读或成环时，录制返回 `MMS_E_CONFLICT`，打开命令列表前即失败。必需输入在本帧缺失时，预览跳过受影响的分支，导出中止。可选生产者没有发布或请求续采时，可返回 `MMS_E_NOT_FOUND` 或 `MMS_E_NOT_READY`。其他录制失败继续沿用导出中止规则。

这些声明沿用 1.0 的图层结构和生命周期。格式、色彩、深度与资源状态仍由实际发布及使用端检查，未提供通用资源状态转换或跨帧持有权。

## 主场景多重采样

`readSceneSamples` 在帧准备和预处理回调中返回 `DXGI_SAMPLE_DESC`。它取自主场景几何绘制实际分配的深度附件，反映设备支持的采样数和质量等级。插件可据此为声明抗锯齿的离屏效果选择兼容的多采样格式。单采样场景返回 `Count = 1`、`Quality = 0`。预处理使用的解析附件有自己的采样描述，可通过 `readSceneState` 读取。

回调须传入当前帧指针。在其他阶段调用返回 `MMS_E_NOT_READY`，跨线程调用返回 `MMS_E_THREAD`。预览和导出共用这一查询。

帧内的 `rasterFlags` 沿用原 `reserved2` 的四个字节。旧宿主将该字段置零。宿主标记 `MMS_DX12_RASTER_MULTISAMPLE_TARGETS` 时，插件可向 `setSceneTargets` 或带显式附件的 `recordOffscreen` 提交多重采样表面。所有已绑定的颜色附件须有相同的宽和高，深度附件须覆盖整个颜色附件。颜色与深度附件须使用相同的采样数及质量等级。选择器收到的 PSO 描述采用这组附件的实际采样描述。插件在读取多重采样颜色前负责解析。宿主标记 `MMS_DX12_RASTER_SRGB_RESOLVE` 时，其兼容模式在解析支持 sRGB 视图的八位颜色时使用 sRGB 传递函数。

宿主设置 `MMS_DX12_RASTER_GPU_DEPTH_CLEAR` 时，几何脚本可提交 `MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH_VALUE`。把同设备的缓冲放在 `inputs[0]`，格式设为 `DXGI_FORMAT_R32_FLOAT`，其余输入和 PSO 留空。宿主从字节偏移 0 读取一个浮点深度值。录制前缓冲须处于 `D3D12_RESOURCE_STATE_COPY_SOURCE`，执行后恢复到此状态。清除区域和模板处理沿用 `MMS_DX12_GEOMETRY_SCRIPT_CLEAR_DEPTH` 的规则。

深度和模板在不同采样数之间的转换规则由独立可选服务提供。参见[深度与模板采样转换](dx12-depth-transfer.md)。

帧准备和预处理回调也可读取每个像素或顶点采样槽的过滤默认值。参见[获取宿主采样器默认值](dx12-sampler-defaults.md)。

## 材质自阴影

`readMaterialShadows` 在视口录制回调或视频帧录制回调内读取只读的自阴影参与数组。返回的 `MmsSpan` 逐项对应帧的 `materials`，`recordVersion` 为 1，`stride` 为 `sizeof(MmsDx12ViewportMaterialShadowV1)`。每项 `flags` 由 `MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW` 与 `MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW` 组成，取值来自原版 DX12 自阴影贴图使用的同一组 MMD 材质标志：启用了投射标志的材质进入阴影贴图，启用了接收标志的材质才会被该贴图压暗。PMD 模型与配件两个位都置位。

路径追踪类渲染器可按这些位决定光线阴影的接收与投射：不接收自阴影的材质（动漫模型的脸和眼通常这样设置）不会被头发或睫毛投下的主光阴影压暗，保持模型作者在 MMD 中设计的外观；不投射自阴影的材质（例如透明叠加层）也不会挡住直射光。读取失败时插件应保留原有阴影行为。
