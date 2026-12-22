# 插件扩展统一架构方案

本文规定 UI、交互、视口、数据格式与编辑工具的共同边界。已发布的 ABI 以[正式头文件](../sdk/mms/include/mms/)和[服务查询](../src/plugins/manager.cpp)为准。Windows 完整档提供共同编辑历史。声明式输入是否可写由属性、编辑来源和当前操作决定。

Windows 直接使用 Win32、D3D9 和按目标编译的 D3D12，保留一个配套的 [MMDFacade](MMDFACADE.md)。不在 Windows 引入 Qt 或 Vulkan。Linux、macOS 分别编译原生插件和后端，移动端优先在构建时登记提供者，详见[分平台构建与管线验收](development/pipeline-and-platforms.md)。

**设计中的扩展。** [脚本桥](development/script-providers.md)向不同的运行时提供同一套授权、快照和候选操作。[小屏语言包](development/ui-language-packs.md)只交换词条与参数。[后端设计](development/vulkan-reuse.md)分开协商计算、离屏绘制及窗口呈现。三项均不改变当前 SDK 服务清单。

基础 UI 的类型化及声明式包装见 [C++17 界面注册 SDK](../sdk/mms/cpp-ui.md)。`UiServices`、`RegistrationBundle`、`CommandUi` 及 [INPUT 包装](../sdk/mms/input.md)均组合已有 C 服务。原元素 handle 可直接用于[界面重绘服务](../sdk/mms/refresh.md)，按钮及 INPUT 共用[状态内容服务](../sdk/mms/state-content.md)。显式 DATA binding 已支持[SELF 来源自动订阅](../sdk/mms/refresh-subscriptions.md)及[子树、依赖图自动传播](../sdk/mms/scoped-refresh-subscriptions.md)；触发与目标可以分开，底层使用同一订阅句柄和复合票据。[原属性自动刷新](../sdk/mms/property-refresh.md)使用原 INPUT 和属性引用，可跟随真实共同历史发布。绘制与输入能力见[界面规范](PLUGIN_UI_PRESENTATION.md)。

[C++17 重绘 SDK](../sdk/mms/cpp-refresh.md)继续包装相同目标和票据，提供整目标、局部矩形、移动所有权与失败重试清理。后台请求与低层 C 使用同一服务 context，不创建独立队列。

## 一套 C ABI，多层 SDK

分层封装是本方案的主要约束。简单插件和完整编辑器操作同一批宿主对象。SDK 不建立另一套控件树、事件队列、场景身份或撤销系统。

| 层级 | 开发者处理的内容 | 对底层的关系 |
| --- | --- | --- |
| 稳定 C ABI | 服务查询、函数表、句柄、快照、事务、任务与能力 | 唯一的运行时协议；宿主维护对象与规则。 |
| 类型化 SDK | C 辅助函数、C++ 类型检查和 RAII 租约、错误处理 | 调用 C ABI；每个引用可取得同一底层句柄，借用与所有权移交分开。 |
| 声明式 SDK | 命令、菜单、按钮、属性、面板、视口及格式声明 | 组合类型化包装；默认排版、刷新和清理由同一宿主服务完成。 |
| 工具 SDK | 洋葱皮、权重笔刷、UV 工作区、重定向向导等可选组件 | 组合前述对象；可替换默认行为，不能调用未公开的宿主指针。 |

这些是开发便利程度，不是四个 ABI 版本。不同语言的 SDK 可有独立发布版本，但须声明所需服务和版本。不能通过更换 SDK 绕过宿主能力检查。

当前 `RegistrationBundle` 保存命令、元素、属性和 surface 工厂的原始注册引用，`CommandUi` 组合菜单、按钮、工具栏分组及默认布局提示。底层没有 `RegistrationBundle` 专属对象类型；该包装只记录本次创建的句柄和所有权。
插件可保留元素句柄，按当前能力为同一元素注册刷新订阅、输入区域或自定义绘制层。变更订阅和显示方式时尽量复用现有元素身份。
`detach` 明确移交某个引用的所有权。普通 `get` 只借用引用，调用者不能重复销毁。SDK 析构和宿主插件停止清理均须支持重复释放的检测，不能假定析构一定先执行。

以下为流程说明，不是当前可编译接口：

```cpp
auto tool = sdk.registerCommandAndButton(spec);
auto button = tool.element();          // 借用同一个底层元素
auto command = tool.command();
tool.defaultRefresh().stop();          // 只移除便利层建立的默认行为
auto layer = paint.createLayer(button, layerSpec);
auto event = events.subscribe(topic, [=] { updateLayer(layer); });
```

`registerCommandAndButton` 组合 `mms.ui.registerCommand`、`registerElement`、布局提示及刷新绑定。复杂用法仍通过该 `command` 执行业务，不建立第二个按钮状态。
局部注册失败时逆序注销已经创建的项目。若需要保证多个新元素从未短暂显示，须由底层增加原子注册批次能力；现有逐项注册加清理不能承诺这个效果。

## 服务职责

服务按职责划分，均使用单一 1.0 表。所有服务共用插件身份、句柄校验、租约计量和停止过程。

| 服务组 | 职责与状态 | 详细方案 |
| --- | --- | --- |
| `mms.ui`、`mms.ui.surface`、`mms.ui.layout`、`mms.ui.catalog` | 已有注册、挂载、属性、目录和布局会话。工具栏、属性扩展行与侧栏按各自能力使用元素。 | [界面规范](PLUGIN_UI_PRESENTATION.md)、[侧栏](../sdk/mms/side-mounts.md)、[属性输入](../sdk/mms/input.md) |
| `mms.ui.refresh`、`mms.ui.refresh.bind`、`mms.ui.refresh.state`、`mms.ui.refresh.dependencies`、`mms.ui.refresh.subscribe` | 已有 SELF、注册 SUBTREE 及显式 DEPENDENTS，复用同一对象、队列和票据。依成员实际能力执行 DATA、STATE、一次 LAYOUT、REPAINT。显式 DATA binding 可按发布版本自动刷新自身、子树或依赖图；通用事件自动传播仍待实现。 | [刷新接口参考](../sdk/mms/refresh.md)、[显式依赖图](../sdk/mms/refresh-dependencies.md)、[范围订阅](../sdk/mms/scoped-refresh-subscriptions.md)、[状态内容](../sdk/mms/state-content.md) |
| `mms.ui.refresh.property` | 原属性通知和明确选择的共同历史跟随可刷新 SELF、注册子树或显式依赖图。触发属性与种子分开，成员读取各自当前属性，显式 DATA binding 按成员优先。 | [原属性刷新](../sdk/mms/property-refresh.md)、[属性范围刷新](../sdk/mms/scoped-property-refresh.md) |
| `mms.events`、`mms.tasks` | 已有按掩码订阅与工作任务。时间轴选择变更仅投递给授权订阅。完整主题与对象过滤仍在规划。 | [选区事件 SDK](../sdk/mms/selection-events.md)及[自由 UI 与壳规范](PLUGIN_UI_PRESENTATION.md) |
| `mms.ui.shell`、`workspace`、`keymap`、`geometry`、`style`、`paint`、`input`、`overlay`、`layout.session` | 已有外壳、画布、输入、几何、绘制及布局服务。完整停靠树、浮窗和跨目标呈现逐项验收。 | [界面规范](PLUGIN_UI_PRESENTATION.md) |
| `mms.scene`、`mms.storage` | 已有绑定快照和插件工程序列化；不提供任意时间求值或模型拓扑写入。 | SDK 参考 |
| `mms.scene.evaluate` | 提供冻结的骨骼、表情、显示和外亲采样，以及独立来源、骨架、网格与材质读取。 | [求值表](../sdk/mms/include/mms/evaluation.h) |
| `mms.render`、`mms.render.image` | 已有设备状态、资源租约、帧回调和 CPU 图像租约。ImagePanel 包装原 surface 与 CPU 图像，不创建另一套图像身份或生命周期。 | [设备与资源租约](../sdk/mms/render.md)、[CPU 图像](../sdk/mms/render-image.md)、[图像面板](../sdk/mms/image-panel.md) |
| 完整场景源与求值帧、`mms.scene.clock`、多视口及渲染器提供者 | 提案：完整场景求值、独立播放时钟、相机、渲染器和视口图像输出。现有通道采样及 CPU 图像显示不等于这些能力已实现。 | [视口与洋葱皮](PLUGIN_VIEWPORT_RENDERING.md) |
| `mms.data.schema`、`mms.data.read`、`mms.data.edit`、`mms.resources` | 已提供 [schema 数据块](../sdk/mms/include/mms/schema_data.h)。通用资源与任意数据编辑按实际开放范围查询。 | [数据扩展](PLUGIN_DATA_EXTENSIONS.md) |
| `mms.selection` 1.0 | 当前时间轴的具版本选择、选择命令、真实按下移动、矩形查询和框选。其他文档的选择集合仍在规划。 | [选区 SDK](../sdk/mms/selection.md)、[框选 SDK](../sdk/mms/timeline-marquee.md) |
| `mms.formats` | 已有格式提供者登记和探测服务。完整的专用工具仍需独立验收。 | [格式注册表](../sdk/mms/include/mms/format_provider.h) |
| `mms.edit` | 完整配置可用。写入受当前 UI 上下文和事务约束。 | [编辑事务](../sdk/mms/edit.md) |
| `mms.physics.backend`、`mms.physics.simulation`、`mms.compute.deformer` | 外部求解器、独立仿真和变形器分别登记。布料与软体通过 `stepSoftWorld` 扩展，混合分派待修。 | [求解器](../sdk/mms/physics-backend.md)、[管线已知问题](development/pipeline-and-platforms.md) |
| `mms.render.dx12.viewport`、`mms.render.dx12.postprocess` | 原生视口录制、图层及有序后处理。完整渲染器替换仍在设计中。 | [DX12 视口](../sdk/mms/dx12-viewport.md) |

表中的简称 `style`、`paint` 等均保留 `mms.ui.` 前缀，不是另一组服务。`mms.render.*` 的具体服务名见视口文档。
`registerProvider` 只接入 `mms.serializer`。格式、物理、变形和视口回调通过相应服务表的专门入口登记。

工具栏溢出复用布局树、元素句柄、按钮和命令。空间恢复后原按钮返回工具栏。该行为覆盖 `mms.toolbar.main.extensions` 及其 GROUP。

属性扩展行复用同一注册树。刷新按目标能力提交 DATA、STATE、LAYOUT、REPAINT。无内容时高度为 0，有内容时视口和覆盖区同步避让。跨根移动保留元素与属性身份，重建原生视图并取消草稿。

## 对象身份与权限

持久身份与运行时句柄分开。工程对象以工程 ID、对象 ID、子元素 ID 寻址，运行时引用另带 generation。UI 使用稳定注册字符串和宿主不透明 ID，具体实例另带 generation。
后续通用对象服务应区分描述更新与实例重建。当前刷新目标直接使用原元素 handle，并分别携带 `instanceGeneration`、`projectEpoch` 和实际 `geometryRevision`。注销、视图重建或显式失效后重新发布改变实例代次；普通移动保持实例代次。工程替换或重置使旧 epoch 失效。旧快照继续可读，旧写引用返回 `STALE`。
各服务不自行发明跨服务可互换的整数句柄。宿主统一校验类型、owner、代次和能力，图像句柄不能被当作数据对象或 UI 元素。

插件只能修改自己的对象和宿主明确开放的目标。跨插件访问须有目标提供者公开的读取或修改能力。知道 ID 不授予覆盖控件、修改工程或操作其他应用的权限。
能力分为宿主是否实现、目标是否支持、当前上下文是否允许三项。SDK 必须全部检查；静态清单不是运行期授权凭证。
原生 DLL 在宿主进程内运行。接口检查防止错误调用，不构成恶意插件沙箱，也不能隔离插件崩溃。

## 版本、内存和错误

按宿主 ABI 规范，`sdk/mms/include/mms/` 下的所有宿主服务均保持单一的 `1.0` 函数表与结构体（`major = 1, minor = 0`）。新增或调整字段与入口时直接拍扁合入 `1.0`，禁止叠加 `V1_1`/`V1_2` 或 `*_MINOR` 历史兼容结构，不保留旧版前缀降级分支，并同步更新 C11/C++17 `static_assert` 布局断言及工作区内全部受影响插件的编译验证。
结构沿用 `MmsHeader`、固定宽度整数、`MMS_CALL`、8 字节对齐和明确的 reserved 字段；未知必需能力返回 `UNSUPPORTED`，未知 flags 和非法输入返回 `ARGUMENT`。
除已链接 SDK 头文件中的接口外，本文及关联方案中新增的结构和函数名均为设计提案，文档中的伪声明不能充当已发布头文件。

字符串为带字节数的 UTF-8，不隐含结尾零。可变数组声明数量、stride 和记录版本，校验加法与乘法溢出。浮点数据显式检查有限值和单位。
描述在成功调用时复制，回调输入仅在调用期间借用。长期读取使用租约；释放方与分配方一致，不跨 DLL 传 STL、异常或 CRT 所有权。
异步作业保留不可变输入、资源和回调所属 DLL。宿主复制出来的纯数据租约可不再依赖 DLL；仍需执行提供者释放函数的租约必须保留提供者。
失败不修改已有可见内容和普通输出参数。需要在失败后查询诊断时，诊断对象须在提交前创建，或通过明确的作业状态入口读取，不能暗中把错误码与部分成功混用。

| 错误 | 处理语义 |
| --- | --- |
| `NOT_FOUND` | 服务、注册对象或格式未提供。 |
| `UNSUPPORTED` | 已知服务缺少所请求能力；不能假装完成。 |
| `NOT_READY` | 数据或阶段尚未完成，或者服务正在停止。 |
| `STALE` | 工程、对象、资源或依赖修订不再匹配；重新读取后决定是否重算。 |
| `CONFLICT` | 事务基线变化、对象被占用或要求互相冲突。 |
| `BUSY` | 当前回调阶段、队列容量或操作状态不接受此调用。 |
| `THREAD` | 在未允许的线程调用。 |
| `MEMORY` | 输入或保留资源超过可用预算；正式状态不变。 |
| `CANCELLED`、`FAILED` | 作业取消或执行失败；完整诊断由作业记录提供。 |

## 线程、任务与刷新

注册、UI 对象修改和工程提交在 UI 安全点执行。冻结快照和宿主资源租约允许后台只读访问。图形设备操作服从后端线程约束，不因任务位于工作线程而自动获得设备访问权。
提案 `mms.tasks` 提供 `submit(desc, outJob)`、`query(job, outState)`、`cancel(job)` 和 `release(job)`。描述包含插件任务函数、context、输入租约、任务类别、取消检查点和资源上限。
回调 `run(context, cancellationToken)` 仅计算私有候选；其 UI 完成通知经已有安全队列交付。完成、取消、失败恰好有一个终态，晚到结果不得写入重建后的目标。
队列满时返回 `BUSY`，不无限保存任务和 context。CPU 时间预算用于公平调度及合作式分片，不能强行打断任意进程内插件代码。停止期间拒绝新任务，未结束的回调使插件保持 `BUSY`。

插件自建线程也必须使用宿主规定的停止和租约规则。SDK 不为一个普通菜单注册偷偷启动线程。
后台结果带工程身份、来源修订、任务代次及目标代次。结果只能在匹配的上下文发布。当前工程变化时可以丢弃或重新计算，不能将旧结果应用到同名新对象。

`mms.ui.refresh` 支持本插件目标的 REPAINT、按钮部分 STATE、绑定目标的 DATA 和保留布局的 SELF LAYOUT。UI 线程查询能力和目标，工作线程提交和管理同一票据。STATE 只读查询目标命令及可选内容提供者；纯 LAYOUT 使用缓存状态和已发布文案。单独显隐需要有效的 PRESERVE_HIDDEN_SLOT 正尺寸槽位；STATE 与 LAYOUT 组合支持收缩空位及同引用恢复。局部 DIP 矩形须带几何修订，布局失败保持未就绪，实际几何不变时保留修订。
票据的取消与释放分开，未释放引用阻止卸载。具体配额及错误见[刷新接口参考](../sdk/mms/refresh.md)。SUBTREE、[显式 DEPENDENTS](../sdk/mms/refresh-dependencies.md)及显式 DATA binding 的[自动订阅](../sdk/mms/refresh-subscriptions.md)已接入；原属性通知及共同历史跟随另由[属性刷新服务](../sdk/mms/property-refresh.md)提供；更多控件的完整 STATE 和插件量测提供者仍待实现。
持续动画使用单次帧请求按时间推进。数据变化通过刷新请求传播，不能在 paint 回调中反复发事件、重新读取文件或提交事务。

## 同一套接口支持不同工具

| 插件 | 声明层处理 | 扩展到复杂行为时继续操作的对象 |
| --- | --- | --- |
| 分析按钮 | 命令、标签、启用条件、菜单及工具栏位置 | 同一命令和元素的状态、刷新绑定、结果面板。 |
| 属性面板 | 属性类型、范围、分组和布局偏好 | 同一属性 ID、编辑事务和 UI 元素；增加自绘操纵器。 |
| 洋葱皮 | 多时间预览配置和辅助层挂载 | 相同求值实例、帧租约、视口和选择集合；插件决定采样规则。 |
| 格式导入器 | 格式声明及读取、写入回调 | 同一候选文档、资源租约和格式 ID；增加 UV、权重或专用编辑器。 |
| 多机位工作区 | 视口声明和默认相机操作 | 同一相机、帧、图像及 UI 目标；改为自有合成和输入逻辑。 |

MMS 默认只提供即时响应的界面。复杂动画、皮肤、桌宠、无限画布和多窗口工作区由插件启用。插件关闭后，临时外观和临时布局撤回，工程数据只受已提交编辑事务影响。
界面装饰、编辑预览辅助层和最终导出内容分别声明。工具手柄、洋葱皮和桌宠默认不进入成片；导出参与须单独注册并明确支持的场景与格式。

## 实施依赖与验收

各阶段按能力开放，未完成的服务或目标继续返回明确错误。不能通过便利 SDK 提前暴露未就绪的底层能力。

| 阶段 | 前置条件和交付范围 | 必须验证的行为 |
| --- | --- | --- |
| 公共契约 | 实例身份、修订、预算和停止过程；保留现有 ABI | 旧插件加载、EXE 改名、错误代次与类型拒绝、未释放租约阻止 DLL 卸载。 |
| UI 刷新与声明封装 | 已有声明式注册及 REPAINT + SELF；后续为原生实时拖拽和依赖刷新 | 当前验证目标为跨线程票据、几何及实例过期、取消与释放、局部重绘不求值场景或写历史；依赖循环在后续扩展中验证。 |
| 样式与交互 | 目标几何、输入、CPU 绘制、临时呈现 | 后台触发另一控件；拖拽抢占；关闭插件撤回临时布局；无残影。 |
| 公共数据编辑 | 原生写入完整接入共同历史，候选和资源保留 | 混合导入、改网格、删材质及私有数据一并撤销；任一准备失败零发布。 |
| 格式与专用工具 | schema、格式诊断、选择和操纵器 | 缺失插件保存后仍保留未知数据；拓扑变化产生有效 remap；导出按具体损失方案执行。 |
| 多视口与多时间 | 冻结求值结果、渲染器状态隔离、独立求值 | 同帧多相机不重复推进物理；过去与未来采样不动主状态；取消和设备丢失安全。 |

格式读取可先发布为只读候选查看。没有公共写入和完整历史时，不能宣称已提供可编辑模型导入。
静态接口、进程内契约、真实宿主行为和硬件验收分开记录。Win7 SP1 x64、CPU 基础路径及 AMD 继续作为发布约束；缺少真机时明确保留未验收项。
基础能力不要求 DX12、CUDA、NVAPI、AVX2 或新系统接口。CPU 基础路径包括数据处理、动画求值、二维绘制与可互通的图像读取，不等于承诺所有三维渲染器都支持 CPU 软件光栅化。
