# MMS 自由界面、呈现与可扩展壳（UI Shell）接口规范

本文规定 Windows 宿主的界面、工作区、呈现与可替换 UI 壳。原生默认界面继续使用 Win32，保留真实窗口、消息、焦点、菜单和旧插件操作。可选外壳不改变发行依赖。

**平台边界。** 所有 Windows 目标都不得引入 Qt、Vulkan 或其他系统的界面与渲染库。Linux 桌面拟用 Qt 6 Widgets，macOS 拟用 AppKit，移动端按平台构建视图。跨平台共享命令、属性、编辑事务、布局约束及命中语义。窗口、输入法、设备、绘制与视口嵌入由目标平台实现。合入条件见[分平台构建设计](development/pipeline-and-platforms.md)。

**小屏适配范围仅含 iOS、Android 和低分辨率 Linux。** [小屏规范](ui/compact-editor.md)列出[触控手势](ui/compact-editor.md#触控手势操作)和误触处理。[原型](ui/compact-editor.html)演示分区拖动、浮窗让位和快速预览。[界面语言包](development/ui-language-packs.md)以纯数据替换文案，与[脚本执行](development/script-providers.md)分开。以下 Win32 交互和宿主 ABI 范围保持不变。

界面和数据的共同约定见[统一扩展架构](PLUGIN_EXTENSION_ARCHITECTURE.md)。多视口和渲染器提供者见[场景与视口渲染](PLUGIN_VIEWPORT_RENDERING.md)。已可调用的接口以 [SDK](../sdk/mms/README.md) 及 1.0 头文件为准。完整配置可查询 [mms.edit](../sdk/mms/edit.md)。界面过渡和临时布局不记入场景撤销历史。

---

## 1. 总体定位与三级自由度模型

MMS 宿主不应把界面写死在传统 MMD 的固定 Win32 布局里。界面能力按**同一套无头业务语义 + 一套 C ABI** 分三级逐层开放，简单插件不必理解复杂渲染，复杂 UI 壳也能完全摆脱原生控件束缚：

| 级别 | 模式 | 适用场景 | 宿主职责与控制权 |
| :--- | :--- | :--- | :--- |
| **L1 扩展挂载** | 宿主默认壳 + 插件扩展 | 工具栏按钮、属性行、侧栏、页签面板、局部样式/绘制层与过渡动效 | 宿主管理主窗体与默认面板；插件向开放挂载点注册语义控件、面板或装饰层。 |
| **L2 模块级自由替换与隐藏** | 宿主壳 + 自由接管原生功能区 | 替换时间轴、骨骼操作、表情面板、模型/附件列表、相机/灯光区或菜单栏 | 允许插件声明接管或隐藏指定原生模块；宿主停用被接管原生控件的绘制与消息，并将空间全部释放给新布局与视口。 |
| **L3 完整 UI 壳提供者（`mms.ui.shell`）** | 用户选择一个外部壳接管主界面 | 自绘 Win32、Direct2D 或单独安装的其他兼容实现 | 插件管理客户区与工作区，宿主保留业务、原生视口、旧插件消息和故障回退。第三方界面库由插件自行提供，不能成为 Windows 发行包依赖。 |

### 强制安全回退协议（针对 L2 / L3）
- 任何时候最多只有一个激活的 `L3` UI 壳提供者；第二个壳注册返回 `CONFLICT`。
- 启动参数 `--safe-ui`、用户设置禁用、壳初始化失败、壳在关键阶段异常退出或未在超时前完成首帧挂载时，宿主必须**自动无损回退到原生默认 Win32 界面**，保留当前工程数据与已有布局配置，绝不阻塞启动或丢失工程。
- 界面动画、换肤、桌宠、临时布局和壳切换均不设置工程 `dirty`、不占场景撤销节点、不进入最终视频/图片导出（显式注册导出叠加层除外）。

---

## 2. ABI 共通约定与工程约束

1. **ABI 1.0 拍扁与版本重置规范**：严格遵守宿主 ABI 规范。新增或调整 `sdk/mms/include/mms/` 下的宿主 UI 服务时，**直接拍扁合并进当前唯一的 `1.0` 结构体与函数表**，不叠加 `V1_1`/`V1_2` 或 `*_MINOR` 历史兼容结构，不保留旧版前缀降级分支；每次结构调整必须同步更新 `static_assert` 布局断言，并编译验证工作区内全部受影响插件与契约测试。
2. **跨 DLL 内存与类型边界**：沿用 `MmsHeader`、`MmsResult`、`MmsHandle`、`MmsString`（带字节数 UTF-8）、`MmsSpan`、`MMS_CALL` 和 8 字节对齐。跨 DLL 不传 STL、异常、分配器、`MMDApp*` 或长期有效的 `HDC`。描述、字符串和绘制指令由宿主校验后复制。
3. **线程与生命周期**：除 `enqueueUi`、明确允许跨线程的刷新入队及不可变租约读取外，UI 对象修改均限定在 UI 线程。所有成功注册返回归属调用插件的句柄；插件停止时统一撤销，未释放租约或正在执行的回调返回 `BUSY` 并阻止 DLL 卸载。
4. **Win7 / CPU 兼容基线与现代 GPU 双轨**：
   - 基础功能与默认 Win32 界面保留 Windows 7 SP1 x64、CPU 绘制与 AMD 显卡兼容，不以 CUDA、NVAPI、AVX2 或 DirectComposition 作为启动硬依赖。
   - 现代系统上的自由 GPU UI（如 DX12 零拷贝视口嵌入、硬件加速合成、Per-Monitor V2 DPI）作为按运行时能力协商的增强轨，能力缺失时明确返回 `UNSUPPORTED` 或回退 CPU 轨。
5. **身份与权限分离**：
   - 持久语义身份（稳定字符串 ID / `MmsObjectRef`）与运行期实例代次（`MmsUiTargetRefV1 = { h, element, instanceGeneration, projectEpoch }`）分离。普通移动只递增 `geometryRevision`，重建或注销递增 `instanceGeneration`，工程切换递增 `projectEpoch`。
   - 跨目标读取不授予写权限；其他插件未开放的视图或面板不得被私自换肤、截屏、移动或覆盖。

---

## 3. 当前已实现基线

以下能力已在当前仓库实现并验证（具体契约以对应 SDK 文档为准），后续自由 UI 能力直接建立在同一套注册表、身份、句柄和刷新队列之上，不另建平行 UI 系统：

| 已实现服务 / 模块 | 当前实际范围与代码依据 | 当前边界（尚未覆盖） |
| :--- | :--- | :--- |
| `mms.ui` 1.0 | [ui.h](../sdk/mms/include/mms/ui.h) 提供命令、元素、属性注册与布局事务。[C++17 SDK](../sdk/mms/cpp-ui.md) 提供 `CommandUi` 和 `RegistrationBundle`。 | [声明式输入](../sdk/mms/input.md)的写入取决于暂存能力、来源和编辑状态，缺少编辑宿主时只读。 |
| `mms.ui.surface` 1.0 | [surface.h](../sdk/mms/include/mms/surface.h)：插件原生子窗口工厂（创建、尺寸、显隐、焦点、销毁）与锚点查询。 | `surface` 负责 `WS_CHILD` 挂载，完整外壳接管由 `mms.ui.shell` 单独管理。完整停靠树与浮窗待验收。 |
| `mms.ui.layout` / `layout.session` 1.0 | 保留树布局提示、工具栏命令溢出、布局历史、工作区面板和[临时布局换组](../sdk/mms/layout-session.md)。自有控件可在工具栏、属性扩展行和左右侧栏之间换组。 | 已验收工具栏到属性区的按钮及输入框。DOCK 偏好可保存，完整停靠树、分屏、浮窗仍待验收。 |
| `mms.ui.catalog` 1.0 | [ui_catalog.h](../sdk/mms/include/mms/ui_catalog.h)：只读枚举注册树、已物化主菜单与已登记主控件，返回稳定句柄、状态与 DIP 边界。 | 明确标有 `MMS_UI_CATALOG_INCOMPLETE_NATIVE`，未覆盖全部原生业务命令与隐藏状态。 |
| `mms.ui.geometry` 1.0 | [组件几何与坐标转换](../sdk/mms/ui-geometry.md)复用原生目录与刷新目标，校验实例、工程和几何修订，支持局部 DIP、主客户区 DIP、客户区像素与虚拟屏幕物理像素（`MMS_UI_GEOMETRY_SCREEN_PX`，含负坐标）。 | 尚未提供桌面工作区坐标、浮窗局部 HUD 到主窗口的转换或 UI 写入权限。 |
| `mms.ui.input` 1.0 | [组件输入和指针捕获](../sdk/mms/ui-input.md)按目标与几何修订注册局部区域，支持放行、主窗口焦点、左键捕获和失效取消。 | 当前开放时间轴三处区域、可用的插值曲线和[插件自己的工作区面板](records/abi-panel-input-2026-12-17.md)。面板内部滚动和重排前可[作废旧映射](records/abi-panel-remount-2026-12-17.md)。已验证[两个工作区面板交接捕获与焦点](records/abi-panel-handoff-2026-12-17.md)。浮窗及替换组件待验收。 |
| `mms.ui.paint` 1.0 | [组件绘制层与拖动预览](../sdk/mms/ui-paint.md)复用目标和几何修订，支持裁剪、透明合成、分层回放、局部刷新和随捕获取消的临时图形。 | 当前仅开放主窗口时间轴和插值区。字体、位图与路径资源、其他面板及整壳回放待实现。 |
| `mms.ui.workspace` 1.0 | [原生画布接管](../sdk/mms/ui-workspace.md)支持独立并发接管可编辑插值画布与原生时间轴三件套（`grid`/`ruler`/`tracks`，4 槽）、原生区域隐藏与空间释放（`SIDEBAR`/`BOTTOM`）、L2 独立浮窗（`FloatingWindow`，含负虚拟屏幕坐标与动态 Per-Monitor V2 DPI）、L2 自由空间停靠树（`Split`/`TabGroup`/`Dock`、分隔条比例、页签切换与无损 Tombstone 休眠/唤醒），以及工作区预设联动（完整表 200 字节）。 | 已验收[插值画布](records/abi-curve-takeover-2026-12-17.md)、[时间轴网格](records/abi-workspace-timeline-grid-2026-12-18.md)、[时间轴三件套](records/abi-workspace-timeline-trio-2026-12-18.md)、[语义部件](records/abi-workspace-timeline-parts-2026-12-18.md)、[底部区域租约](records/abi-workspace-regions-2026-12-18.md)、[左侧栏租约](records/abi-workspace-sidebar-2026-12-18.md)、[独立浮窗及 PMv2 DPI](records/abi-workspace-floating-2026-12-18.md)、[工作区预设及 Tombstone](records/abi-workspace-presets-2026-12-18.md)与[L2 自由空间停靠树](records/abi-ui-workspace-dock-tree-2026-12-20.md)。真实桌面拖拽停靠视觉预览仍待验收。 |
| `mms.ui.shell` 1.0 | [ui_shell.h](../sdk/mms/include/mms/ui_shell.h)（120 字节）：L3 完整 UI 壳唯一注册/激活/停用、原生 Chrome 隐藏联动、无边框自定义 `WM_NCHITTEST` 与视口输入穿透仲裁、主客户区嵌入式 3D 视口矩形与显隐声明、DX12 共享纹理零拷贝视口表面协商与租约（Win7/DX9 自动返回 `UNSUPPORTED`）、跨插件 `MMS_UI_PANEL` 发现与容器托管（含 DPI 同步与停用自动回归停靠页签），以及 `--safe-ui` / 激活失败 / 卸载强制安全回退。 | 已验收[L3 壳基础与嵌入视口](records/abi-ui-shell-2026-12-18.md)、[L3 跨插件面板托管](records/abi-ui-shell-hosting-2026-12-18.md)与[L3 DX12 零拷贝视口直通](records/abi-ui-shell-dx12-surface-2026-12-20.md)。真实 DX12 显卡真机直通采样与独立示范壳待验收。 |
| `mms.ui.canvas.geometry` 1.0 | [只读手柄映射](../sdk/mms/ui-workspace.md)与画面同步发布，支持跨插件定位、反查和预览失效。 | [两份独立 DLL](records/abi-canvas-parts-2026-12-17.md)验证插值手柄。旧坐标转发、完整替代面板与跨屏待验收。 |
| `mms.ui.timeline` 1.0 | [时间轴坐标与轨道身份](../sdk/mms/ui-timeline.md)支持标尺、网格和名称列的双向查询，偏移 48 的[受控视口滚动](../sdk/mms/ui-timeline.md#受控视口滚动与播放头跳转)（`ui.timeline.scroll` + `ui.command`，[验收](records/abi-timeline-scroll-2026-12-18.md)）及偏移 56 的 `seekFrame`（`ui.timeline.seek` + `ui.command`，[验收](records/abi-timeline-seek-2026-12-18.md)）、偏移 64 的 `setEditMode` 与偏移 72 的 `selectActiveModel`（`ui.timeline.mode` + `ui.command`，[验收](records/abi-editor-mode-2026-12-18.md)）。捕获可绑定可视行和滚动修订，过期时撤掉预览并取消。 | 当前仅覆盖原生主窗口的坐标映射、视口滚动与播放头跳转。替换面板的语义发布与旧坐标转发待实现。 |
| `mms.ui.timeline.edit` 1.0 | [时间轴选区移动](../sdk/mms/ui-timeline-edit.md)支持以选中键为锚点，约束、预览、取消、单次提交和落点读回。[自有面板](records/abi-panel-timeline-2026-12-17.md)可用 `mms.selection.beginPanelMove` 发起手势。 | 真实 DLL 已验证原生网格的八种固定根键、相机跨零和骨骼混合选区，以及自有面板的相机、灯光、阴影与骨骼。其他轨道和完整替换待验收。 |
| `mms.ui.display.edit` 1.0 | [显示键手势](../sdk/mms/ui-display-edit.md)支持可见性、IK 和外亲列的实时预览、取消与一次提交。 | [真实 DLL](records/abi-display-draft-2026-12-17.md)验证显示根键捕获和共同历史。[主窗验收](records/abi-display-lifetime-2026-12-17.md)覆盖 DX9 可见性、捕获转移、重载和停用。[自有面板](records/abi-panel-input-2026-12-17.md)已验证可见性，其他后端、跨屏及实时物理待补。 |
| `mms.selection` 1.0 | [时间轴选区](../sdk/mms/selection.md)提供完整读回、受控替换、增减、清空、同次按下选择并移动、全局/附件行名联合选择、模型显示分组批量折叠/展开，以及[原生网格与自绘面板的矩形查询和框选](../sdk/mms/timeline-marquee.md)。 | [选择和移动](records/abi-timeline-selection-2026-12-16.md)、[框选](records/abi-timeline-marquee-2026-12-16.md)、[选区通知](records/abi-timeline-selection-events-2026-12-16.md)、[行名联合选择](records/abi-row-selection-2026-12-17.md)和[模型分组折叠](records/abi-model-groups-2026-12-17.md)覆盖视区外选择、正负帧、折叠组、临时预览与稳定结果投递。[独立面板](records/abi-panel-marquee-2026-12-17.md)支持自定义行序、空行、重复成员和汇总行。完整替换待验收。 |
| `mms.ui.curve` 1.0 | [插值曲线坐标与控制点](../sdk/mms/ui-curve.md)支持速率和数值曲线的双向查询、手柄命中、捕获绑定及原生预览读回。[速率快照](records/abi-curve-rate-state-2026-12-17.md)另提供无活动画布时的保留缓存和复制状态。 | 读取接口不授予写权限。替换面板和旧坐标写入待实现。 |
| `mms.ui.curve.edit` 1.0 | [指针草稿](../sdk/mms/ui-curve-edit.md)、[独立数值编辑](../sdk/mms/ui-curve-parameters.md)和[编辑器设置](../sdk/mms/ui-curve-settings.md)共享一张表。可在空选区切换模式、通道、轴与共享联动。数值操作由插件预览，命令成功后复核选区并提交一次。 | 已验证[无原画布读写](records/abi-ui-curve-source-2026-12-16.md)、[独立设置授权](records/abi-ui-curve-settings-2026-12-16.md)、[自有面板上的相机与骨骼手柄](records/abi-panel-curve-2026-12-17.md)、缩放多选和相邻联动。替换面板和 3D 视口随动仍需验收。 |
| `mms.ui.refresh*` 1.0 | [refresh.h](../sdk/mms/include/mms/refresh.h)、[refresh_binding.h](../sdk/mms/include/mms/refresh_binding.h) 等：跨线程票据、SELF/SUBTREE/DEPENDENTS 的 `DATA`/`STATE`/`LAYOUT`/`REPAINT`、来源绑定、状态内容与范围自动订阅。 | 通用事件自动传播、通用菜单/面板完整 STATE 与插件量测提供者待接入。 |
| `ImagePanel` & `mms.render.image` 1.0 | [render_image.h](../sdk/mms/include/mms/render_image.h)、[ImagePanel SDK](../sdk/mms/image-panel.md)：不可变 CPU 图像租约与面板显示。 | 仅 CPU 图像拷贝，无 GPU 共享纹理零拷直通。 |
| 宿主侧栏/底栏实时拖动与高 DPI 缩放 | 侧栏与底栏分隔线已支持实时拖动与 Esc 恢复；应用内 100%–200% 缩放模板已覆盖底栏、时间轴、视口 HUD 与部分弹窗。 | 仍属宿主内置 Win32 模板，未对外开放自由工作区与整壳替换。 |

---

## 4. 无头业务语义层（自由 UI 的数据与操作底座）

自由 UI 能否彻底脱离原生 Win32 控件，关键在于**宿主一切业务状态与操作必须全部语义化，不依赖任何 HWND、控件 ID 或 `WM_COMMAND` 私有编号**：

### 4.1 全量原生命令与动作目录
- 将宿主全部用户操作统一纳入 `mms.ui` 命令体系并由 `mms.ui.catalog` 完整枚举，包括但不限于：
  - 工程与文件（新建、打开、保存、另存、备份、恢复、导出视频/图片序列/单图/VMD/VPD/PMD/ABC/FBX）；
  - 模型与附件管理（导入、删除、顺序调整、可见性、外亲绑定、渲染分割点）；
  - 动作与关键帧（骨骼/表情/相机/灯光/自阴影/重力登记、删除、复制粘贴、镜像反转、选择、插值曲线编辑）；
  - 播放与时间轴（播放/暂停、跳帧、循环区间、帧率、音频与背景媒体开关）；
  - 视图与渲染开关（线框、网格、坐标轴、地面阴影、自阴影模式、抗锯齿、透明排序、渲染后端切换、撤销/重做）。
- 每项原生命令具备稳定字符串 ID、三语（中/英/日）标签与说明、实时 `enabled`/`checked`/`visible`/`disabledReason` 状态查询，以及明确的参数 Schema（无参数命令标 `INVOKE_ONLY`）。

### 4.2 统一编辑器实时状态与选区服务（`mms.editor.state` / `mms.selection`）

当前已提供活动时间轴的有符号关键帧选区。读取头会复核可达键和活动对象。框选在按下时建立可见键索引，指针移动只查询草稿，松手后再次核对可见成员。面板可用[选区通知](../sdk/mms/selection-events.md)在结果稳定后同步。显式读取仍需扫描可达键，骨骼本体、表情本体等其他选择集合仍属下列规划。

[选区与插值区联动](records/abi-timeline-selection-curve-2026-12-16.md)已验证普通插件在回调里取参数，并在独立命令里编辑相机和骨骼手柄。布局变化会取消依赖旧几何的捕获。业务来源未变时，数值编辑可继续。[负帧速率手柄](records/abi-signed-rate-2026-12-16.md)支持完整原生控制点和正负帧混选。面板应按视图标志分别提示受限的联动方向，并在读取不支持的选区时禁用提交。

[负帧数值编辑](records/abi-signed-value-2026-12-16.md)使用绝对帧与单轴值。原生控制点和旧线性区间都能保留未编辑的通道。输入框须接受负数及小数，先核对当前选区和轴，再显示 `previewParameter` 返回的有效坐标。

面板批量展示负帧骨骼平移时，按骨骼身份和目标帧读取[冻结数值轴](records/abi-bone-value-query-2026-12-16.md)。同一键的 X 轴手柄可能已经休眠，Y 轴手柄仍在生效。按轴区分，绘制当前轨迹时只应用生效的手柄。切换工程后重新捕获来源。

展示[正帧独立轴](records/abi-positive-bone-curves-2026-12-16.md)时，保留每条轴自己的键序列和两侧权重。旋转模式取冻结来源的标志，四元数插值只按三个旋转轴的帧并集切分。切换目标后重新核对骨骼 ID，不能复用其他快照的页序号。

面板用[指定骨骼手柄服务](../sdk/mms/bone-curve-edit.md)预览和提交单轴编辑。输入框随布局临时跨区后回退时保留草稿，正式换区时重取呈现实例和刷新目标。业务提交须另行核对来源及修订，不由控件挂载或像素位置决定。[验收记录](records/abi-target-bone-handle-2026-12-16.md)

对于[完整相机曲线](records/abi-authored-camera-2026-12-16.md)，同一对登记键之间的各轴可以有不同的中间点。替换面板以当前数值快照的 `xMin`、`xMax` 绘制一个实际子段。修改距离时应先预览，宿主会检查包括隐藏投影切换在内的所有相关正交区间。

- 以只读快照 + **细粒度脏版本**（`modeRevision`、`selectionRevision`、`playbackRevision`、`viewportRevision`、`projectRevision`）暴露编辑器全部实时上下文：
  - 当前编辑模式（模型模式 / 相机模式）、活动模型与活动附件 `MmsObjectRef`；
  - 当前骨骼选区集合（含主选骨骼）、表情选区、时间轴选中关键帧范围与当前帧/播放光标/播放状态；
  - 当前操作模式（选择 / 移动 / 旋转 / 缩放 / 局部坐标 / 全局坐标 / 骨骼显示过滤）。
- 自由 UI 通过 O(1) 版本比对或主题事件订阅增量刷新，严禁每帧轮询遍历整个原生控件树反推状态。

### 4.3 业务属性交互草稿事务（Interactive Scrub / Drag Draft）
- 区别于最终提交的 `mms.edit` 事务，自由 UI 拖动表情滑条、骨骼数值、灯光色盘、相机参数、时间轴擦洗或 3D Gizmo 时，需要标准的三段式交互协议：
  1. `beginDraft(scope, target)`：开启交互草稿，记录基线，锁定冲突编辑；
  2. `updateDraft(draft, values)`：高频低开销实时预览更新（仅更新运行期求值与视口，**不写工程 dirty、不产生撤销记录**）；
  3. `commitDraft(draft, label)` / `cancelDraft(draft)`：松手时将整段拖动**合并为单个撤销步骤**提交进宿主共同历史；按 `Esc`、失去捕获或插件停止时原子回滚到基线。

---

## 5. 自由空间拓扑、工作区预设与跨插件互嵌

### 5.1 自由空间布局模型（`mms.ui.workspace` / `mms.ui.layout` 扩展）
打破当前仅支持单容器流式/网格布局的限制，完整定义可自由重组的空间拓扑：
- **容器节点类型**：
  - `Split`：水平/垂直任意比例分割，支持实时拖动分隔条与最小可操作尺寸硬约束；
  - `TabGroup`：多面板合并为页签组、拖拽重排、点击关闭或固定；
  - `Dock`：四边、中心与嵌套停靠吸附，带停靠预览指示；
  - `FloatingWindow`：任意面板或页签组可撕出为独立顶层窗口，支持**多显示器独立 Per-Monitor V2 DPI**，并由宿主统一管理窗口归属（Owner）、最小化联动与关闭清理。
- **多工作区预设（Workspace Presets）**：
  - 布局树与工程文件（`.pmm`）解耦，支持保存、切换、重命名、导入/导出多套预设（如「K 帧动画」「材质与灯光」「极简全屏预览」「桌宠模式」）。
  - 布局序列化对缺失或临时禁用的插件面板保留**无损占位节点（Tombstone）**，插件重新启用后自动恢复到原停靠位置与尺寸。

### 5.2 跨插件面板互嵌契约
- 任何自由 UI 壳（L3）或 Dock 管理器必须能够发现并统一托管**其他所有插件**通过 `mms.ui` / `mms.ui.surface` 注册的面板、声明式控件组与菜单：
  - 声明式面板（命令/属性/INPUT）由当前激活的 UI 壳按统一主题原生渲染；
  - 自绘 `surface` 面板（如 MMV 效果编辑器、曲线面板、第三方预览窗）由宿主按壳分配的父句柄与矩形完成挂载、裁剪、DPI 同步与焦点管理，跨容器移动按既有契约重建视图并保留业务状态。

---

## 6. 视口嵌入与 GPU 零拷贝合成

自由 UI 决不能为了美化界面而把 3D 渲染画面每帧读回 CPU 再用 GDI 画出来。宿主的视口嵌入采用**双轨呈现契约**：

### 6.1 现代 GPU 零拷贝轨（DX12 / 共享纹理）
- **同设备直通合成**：当宿主启用原生 DX12 视口且 UI 壳支持 DX12（如 ImGui/Skia/自绘 DX12 壳）时，宿主直接提供已完成渲染与 AA/后期的视口颜色与深度资源（`ID3D12Resource*` 只读 SRV、尺寸、格式、色彩空间、设备代次与显式同步栅栏），UI 壳将其作为纹理零拷贝画进自己的任意圆角、叠层、分屏或半透明合成管线，**严禁每帧 GPU→CPU 读回**。
- **宿主贴合呈现模式**：对不自建 3D 合成器的自由 UI 壳（如自绘 Win32/D2D/WebView 壳），由壳申报一个或多个视口逻辑/物理矩形、可见性与裁剪区域，宿主直接将原生 DX12/DX9 视口 SwapChain 或呈现表面贴合到对应区域，仅在像素尺寸真正变化时重建目标，绝不因普通 UI 刷新触发整帧重算或 MME 重载。

### 6.2 Win7 / 纯 CPU 兼容回退轨
- 保留现有的子窗口矩形裁剪 + GDI/DIB 局部缓冲路径。三维画面仍留在图形设备中呈现，纯 GUI 重绘走脏区域局部缓冲，与场景帧调度完全解耦（`WM_PAINT` 禁止同步驱动 `FrameDriver` 或重跑 MME 效果帧）。

### 6.3 视口输入穿透仲裁与自定义 3D 叠加
- **命中仲裁**：UI 壳与宿主共享明确的指针/键盘路由协议——覆盖在视口上方的悬浮工具栏、圆角菜单或半透明面板按透明/实心区域返回 `HANDLED` 或 `PASS`，空白透明处自动穿透给 3D 视口（相机旋转平移、骨骼/物体拾取、原生 Gizmo）；用户拖动 UI 面板期间自动锁定视口输入，防止误操作场景。
- **自定义 Gizmo / HUD 叠加**。主视口的 [`mms.ui.hud` 1.0](../sdk/mms/ui-hud.md) 复用 Alt 拾取的只读几何检测，插件可取模型身份、命中三角形和顶点投影，不触发骨骼吸附。已知目标的正向投影和引擎绘制见[模型定位箭头与实时 HUD](abi/viewport-hud.md)。原生 DX12 可用图层实现，跨后端 `mms.render.hud` 和独立渲染图像的 [`mms.render.pick`](PLUGIN_VIEWPORT_RENDERING.md#建议服务与函数) 仍为提案。

---

## 7. 全局主题 Token、自定义 Chrome、分层快捷键与自绘 IME

### 7.1 全局语义主题 Token（`mms.ui.theme`）
- 超越单控件样式覆写，提供一套全局语义 Token 及主题变更事件，包含：
  - 色彩层级（窗口底色、面板表面、浮层表面、强调色、主/次/禁用文字、边框、分隔线、成功/警告/错误状态色）；
  - 几何与排版（主/等宽字体族、字阶、圆角阶梯、控件高度与紧凑/标准/宽松间距密度）；
  - 可访问性标志（暗色/亮色模式、系统高对比度、减少动态效果偏好）。
- 优先级固定为：**系统高对比度/可用性约束 > 用户选定主题 > 激活 UI 壳声明 > 插件局部覆写 > 宿主默认值**。系统可用性约束不可被装饰覆盖。

### 7.2 自定义窗口 Chrome（无边框标题栏）
- 允许 L2/L3 自由 UI 隐藏传统 Win32 菜单栏与系统非客户区标题栏，将菜单、工作区页签、搜索框与快捷工具融入自定义标题栏。
- 自由 UI 只需通过标题栏命中回调申报 `CAPTION` / `MINBUTTON` / `MAXBUTTON` / `CLOSE` / `CLIENT` 区域，由宿主原生承接 Windows 拖拽、贴边分屏（Snap Layouts）、窗口阴影、最大化工作区边界修正与跨屏 DPI 缩放。

### 7.3 上下文分层快捷键（`mms.ui.keymap`）与命令面板
- 将现有零散的快捷键提示升级为按**焦点作用域（Context Scope）**分层的统一映射表：
  - 作用域示例：`global`、`viewport.3d`、`viewport.camera`、`viewport.bone`、`timeline`、`curve_editor`、`text_input` 及插件自定义作用域。
  - 支持多键修饰、冲突检测与诊断、用户持久化改键与导入/导出；处于 `text_input` 作用域时，普通字母/编辑键优先归文本输入与 IME，不得被视图快捷键误吞。
  - 结合全量命令目录天然支持自由 UI 构建**全局命令面板（Command Palette）**与模糊搜索执行。

#### 视口表面吸取与冲突提示

在「设置 → 快捷键 → 设置快捷键 → 视口表面吸取」中选择按法。默认按住 Alt 并右键单击。可以改用 Ctrl、Shift、Alt 的非空组合加左键或右键，也可以按住 F1～F24 中的一个功能键再单击左键。宿主给菜单保留 F10。选择「未设置」可关闭吸取。保存后主窗和浮窗立即生效。

选中骨骼后，在另一模型的表面单击才会吸附。按下鼠标时确定组合，释放鼠标时提交。按 Esc 取消，移动超过 4 像素后不再吸附。右拖保留视图操作。在骨骼选择模式下，Shift 或 Ctrl 加左拖仍能框选，绑定到同一组合的单击优先吸取。模型下拉框的「视口吸取」独立于表面吸取。

插件在 `mms.ui.keymap` 1.0 中使用鼠标虚拟键和 `MMS_UI_KEYMOD_*` 修饰位。以 F8 加左键为例，设置 `virtualKey = VK_LBUTTON` 和 `modifiers = MMS_UI_KEYMOD_FUNCTION(8)`。功能键编号为 1～24，只与左键配合，不能再叠加修饰位。插件应使用 SDK 常量，宿主设置文件采用单独的 Win32 编码。

同一作用域内，不同命令占用相同组合时，`MMS_UI_KEYMAP_FLAG_CONFLICT` 标记精确冲突。`conflictCount` 表示获胜作用域内其他可触发命令的数量，同一命令的多个绑定只计一次。裸 F8 与 F8 加左键会在按下 F8 时重叠，单独以 `MMS_UI_KEYMAP_FLAG_PREFIX_CONFLICT` 标记。Ctrl 加 F8 可以与 F8 加左键共存。`queryBindings` 提供各作用域的潜在冲突，`resolveKey` 按焦点顺序和文本输入权限筛选，优先采用用户覆盖，其次比较优先级。

### 7.4 自绘控件的 IME、字体与三语本地化
- 自由 UI 自绘文本框必须通过宿主输入桥（或标准 IMM32/TSF 适配）上报光标矩形与字体度量，确保中/日文输入法（IME）候选窗与组合串精确锚定在光标处，支持剪贴板、全选、撤销及 Tab 焦点导航。
- 宿主向所有 UI 插件公开统一的三语（中/英/日）本地化查询与语言切换事件，保证原生命令、属性名称与错误提示在自由 UI 中自动同步语言。

---

## 8. 统一刷新、绘制层、事件、临时呈现、动画帧与桌宠模式

本节保留并统一原有底层服务模型，所有服务共用同一套句柄、owner、预算与生命周期校验：

| 服务 ID | 职责与核心入口（1.0 拍扁演进） |
| :--- | :--- |
| `mms.ui.shell` | **L3 完整 UI 壳提供者**：注册/激活唯一壳、接管主客户区与 Chrome、托管插件面板、声明视口矩形/GPU 合成模式、安全回退。 |
| `mms.ui.workspace` | **自由空间拓扑**：Split/TabGroup/Dock/FloatingWindow 管理、工作区预设读写、未知插件占位、L2 原生模块接管与隐藏。 |
| `mms.editor.state` / `mms.selection` | **无头编辑器状态与选区**：模式、活动对象、骨骼/帧选区、播放头与分通道脏版本，以及业务属性交互草稿（Scrub/Drag）。 |
| `mms.ui.theme` / `mms.ui.keymap` | **全局语义主题与分层快捷键**：主题 Token 查询/覆写/通知（已落地于 `mms.ui.style` 1.0，[验收](records/abi-ui-style-theme-2026-12-20.md)），按作用域分层的快捷键绑定、IME/`text_input` 保护、冲突诊断与用户改键覆盖（已落地于 [ui_keymap.h](../sdk/mms/include/mms/ui_keymap.h) 1.0，[验收](records/abi-ui-keymap-2026-12-20.md)）。 |
| `mms.events` | **解耦事件总线**：`subscribe(filter, callback, ctx, outToken)`、`unsubscribe`、`publish`；按主题与对象过滤，支持后台任务、场景、属性、主题、DPI 等非控件触发。 |
| `mms.ui.refresh` / `.bind` / `.subscribe` | **统一刷新与数据绑定（已实现核心）**：跨线程票据、SELF/SUBTREE/DEPENDENTS 的 `DATA`/`STATE`/`LAYOUT`/`REPAINT` 合并执行与因果防循环。 |
| `mms.ui.geometry` | **不可变几何与坐标映射**：`resolve`、`acquire`、`releaseSnapshot`、`mapPoints`（局部 DIP / 宿主客户区 DIP / 窗口物理像素 / 可选桌面工作区）。 |
| `mms.ui.paint` / `mms.ui.style` | **受控绘制层与局部样式**：创建显示列表层、不透明资源句柄（字体/位图/路径）、损伤合并提交至 `mms.ui.refresh`，`WM_PAINT` 仅回放已校验列表。 |
| `mms.ui.presentation` | **临时视觉呈现与按需帧**：`acquireTargets`（单属性互斥，冲突返回 `CONFLICT`）、`submit`（整批校验替换）、`requestFrame`（按单调时钟推进，隐藏/最小化自动暂停）、`end`。 |
| `mms.ui.input` | **显式输入区域路由**。使用 `registerRegion`、`updateRegion`、`unregisterRegion`、`capturePointer`、`releasePointer`、`requestFocus`。绘制层默认穿透，捕获随隐藏、销毁或停止自动释放。 |
| `mms.ui.gesture` 1.0（现代 Windows x64 完整档） | [UI-TOUCH-01](abi/windows-gestures.md) 在插件自有根面板的输入区域绑定触屏、笔和精确触控板手势。主视口、时间轴和[原生曲线编辑器](guides/animation-curves.md#移动和缩放视野)的双指平移与捏合由宿主处理。独占画布的插件手势接管待接入。 |
| [`mms.ui.hud` 1.0](../sdk/mms/ui-hud.md)（现代 Windows x64 完整档） | 主视口或自有独立透明窗、桌宠窗可按优先级接收鼠标和手势，按下时放行或接管。与面板手势一同由 `MMS_ENABLE_UI_GESTURES` 默认开启，Win7 和精简档关闭。 |
| [`mms.ui.overlay` 1.0](../sdk/mms/include/mms/ui_overlay.h) | 区分客户区覆盖层、独立窗口与桌宠，桌宠必须提供恢复编辑器的回调。[接口验收](records/abi-ui-overlay-2026-12-20.md)覆盖状态与帧提交。独立透明窗和桌宠窗的实际呈现及交互限启用手势的现代完整档，插件提交预乘 BGRA 帧，透明像素穿透。 |
| `mms.ui.layout.session` | **可撤回临时布局会话（已实现核心）**：临时移动或换组并支持一键回退；用户主动拖拽立即抢占并撤回冲突临时布局。 |

### 关键调度与安全不变量
1. **统一刷新因果与防重入**：
   - 完整更新按 `DATA → STATE → 测量与 LAYOUT → 损伤合并与 REPAINT` 执行，仅在值或度量真正变化时向后传播；`REPAINT` 绝不触发场景求值、物理步进或 MME 效果帧。
   - 宿主为每次处理建立不可伪造的因果批次；同一批次重复触发相同 `(binding, revision)` 丢弃并诊断，检测到跨 binding 环路直接终止该批次并使对应 ticket 失败。
   - 安全点按固定配额消费（当前每插件 256 票据 / 256 KiB 队列 / 单请求 32 矩形 / 单安全点 64 贡献），超限返回 `BUSY`，不用无限延迟掩盖积压。
2. **呈现与直接交互优先级**：
   - 用户直接拖拽真实布局时，宿主优先取消冲突的临时几何呈现并交还真实布局控制权，拖拽期间拒绝动画把控件拉回旧位。
   - `submit` 整批校验失败保留上一份有效显示列表或呈现状态，不允许半新半旧状态落屏。
3. **统一错误码契约**：
   - `NOT_FOUND`（服务/主题/目标未注册）、`UNSUPPORTED`（能力或后端不支持，走回退轨）、`NOT_READY`（未就绪或正在停止）、`STALE`（实例代次/几何修订/工程代次过期）、`BUSY`/`CONFLICT`（回调重入、用户占用或壳/属性争用）、`ARGUMENT`/`VERSION`/`THREAD`（参数或线程非法）、`MEMORY`/`FAILED`（超预算或绘制失败，保持上一有效帧）。

---

## 9. 与 `MMDFacade.dll` 旧插件的兼容桥接

Windows 自由 UI 壳须继续支持 [MMDFacade](MMDFACADE.md) 托管的原版 MME 和 MMDPlugin。每进程只使用 9.32 或 9.26 一种布局，按对应目录分别复测菜单、输入、视口和状态恢复。

1. **旧插件菜单自动镜像**：旧 MME 或旧 MMDPlugin 通过 Win32 API 动态插入主菜单栏的条目，由 `MMDFacade.dll` 捕获并自动镜像为统一命令/菜单节点（标明来源与 `INVOKE_ONLY` 语义），交由当前自由 UI 壳的自定义标题栏或菜单组件渲染；用户点击后经桥回派发原始命令。
2. **主视口矩形与坐标映射**：旧插件调用 `getHWND()`、读取视口尺寸或通过 `WndProc`/`MouseProc` 处理视口鼠标坐标时，宿主与 `MMDFacade.dll` 负责将其映射到自由 UI 当前主视口的实际显示矩形与坐标空间，避免 MME 离屏、Effekseer 粒子或相机插件错位。
3. **焦点与消息隔离**：自由 UI 壳的自定义文本框、命令面板或模态弹窗获得焦点时，拦截发往旧插件的键盘快捷键回调，避免输入文字时触发旧插件热键；旧插件销毁或异常不破坏自由 UI 壳的布局状态。
4. **旧坐标写入对应组件**。先按[全量映射目标](abi/mmd-plugin-goal.md)验证通用 UI ABI 和框架，再转发旧版操作。原版布局用于识别组件与局部位置，当前布局决定实际落点。模块替换、停靠或换壳后仍须命中同一业务目标。布局写入、命令、属性和自绘操作分别校验权限，无法唯一解析时不得改动其他组件。

---

## 10. 分阶段落地路径与验收门槛

[ABI-05 的 UI-01 至 UI-07](abi/remaining.md)分四阶段独立验收。[Windows 触控手势子项](abi/windows-gestures.md#执行顺序与验收门槛)随各阶段验证输入契约、面板和编辑草稿、视口接管以及 Win7 与两种 Facade 布局的兼容性。

| 阶段 | 核心交付 | 必须通过的验收门槛 |
| :--- | :--- | :--- |
| **Phase 1：无头语义闭环（L1 补全）** | 补全 `mms.ui.catalog` 全部原生命令覆盖；落地 `mms.editor.state`/`mms.selection`（带脏版本）与业务属性交互草稿（Scrub/Drag）；补齐 `mms.events` 与 `mms.ui.theme` Token。 | 纯插件可完全不靠 Win32 控件读取并驱动核心编辑流程（模型/骨骼/表情/时间轴/视图开关）；滑条拖动高频预览 0 撤销膨胀、松手单步撤销、Esc 原子回滚；纯 UI 刷新场景帧增量为 0。 |
| **Phase 2：自由工作区与模块替换（L2）** | 落地 `mms.ui.workspace`（Split/TabGroup/Dock/FloatingWindow 多屏 DPI、预设与未知插件占位）及原生面板隐藏/接管协议；升级分层 `mms.ui.keymap`。 | 原生时间轴/底部参数区可被独立插件面板完整替换并释放空间；拖拽停靠、撕出独立多屏浮窗、Esc 取消、关闭/重载插件占位恢复全部通过真实桌面视觉验收（无残影、无错位）。 |
| **Phase 3：GPU 零拷贝视口嵌入与完整壳（L3）** | 落地 `mms.ui.shell`、无边框自定义 Chrome（含 Windows Snap）、DX12 视口共享纹理零拷直通、视口输入穿透仲裁、自绘 IME 锚定与 `--safe-ui` 自动回退。 | 独立免清单自由 UI 壳插件（如 DX12/ImGui 或自绘 Win32 壳）完整接管主界面，3D 视口零 GPU→CPU 读回且帧率无退化；同时托管另一个第三方插件的面板；故意令壳初始化失败可无损回退原生界面。 |
| **旧插件与 Windows 系统验收** | 两套 Facade 布局分别验证菜单镜像、坐标映射、DPI、Win7 和 AMD 设备。 | 分开验收原版 MME、Effekseer 和相机插件支持的操作。导出无 UI 污染，DX9 无需 DX12，默认界面与可选壳均满足性能和体积约束。 |
