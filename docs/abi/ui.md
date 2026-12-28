# 界面、布局、属性与刷新

[返回功能总览](README.md)

## 当前推进范围

### UI生产迁移、刷新及布局能力缺口

当前只使用 1.0 服务。布局提示与停靠参数、临时换组、目录、刷新、样式、CPU 画布和组件几何均有正式入口。原生模块替换、完整工作区拓扑、跨屏浮窗、通用输入与呈现仍按[自由界面规范](../PLUGIN_UI_PRESENTATION.md)逐项验收。

### Windows 触控手势

**UI-04 / UI-TOUCH-01 部分实现。** [现代 Windows x64 完整档](windows-gestures.md#如何运行正式版)默认开启 `MMS_ENABLE_UI_GESTURES`，Win7 和 `mmd932` 档关闭。主视口支持点选模型、空白处单指旋转、双指平移与捏合。时间轴支持标尺定位、网格横移、轨道纵移、双指平移与捏合。[曲线编辑器](../guides/animation-curves.md#移动和缩放视野)的主绘图区支持双指平移与捏合，操作中按 Esc 恢复原视野。

自有工作区面板用 `mms.ui.gesture` 1.0 绑定触屏、笔和精确触控板。[示例面板 DLL](../../sdk/mms/examples/gesture_panel/README.md)只用于插件回归，正式版不部署。主视口和自有独立透明窗、桌宠窗用 [`mms.ui.hud` 1.0](../../sdk/mms/ui-hud.md) 绑定鼠标与手势。主视口拾取复用 Alt 的几何检测，可只读查询模型身份、三角形和顶点投影。触控移动关键帧和调整曲线手柄待接入。

正式版已在精确触控板上验证主视口和示例面板无需按下即可双指平移。原生曲线编辑器和时间轴的手势、捏合缩放与两种 Facade 同场输入仍待实机验收。

### 临时布局的跨区移动

[布局会话 1.0](../../sdk/mms/layout-session.md) 的完整表统一提供工作区面板和父组字段。用户拖动分隔线时，宿主核对已保存、当前生效和本批申请的挂载根，先判断父子关系，再一起撤回冲突字段。工具栏和属性区之间移动的原生按钮、输入框保留原窗口。详见[跨区验收](../records/abi-ui-layout-mounts-2026-12-16.md)。下方历史记录中的旧次版本只反映当时的接口。

### 时间轴和插值区的组件几何

普通插件可通过 [`mms.ui.geometry`](../../sdk/mms/ui-geometry.md) 读取组件身份并批量转换局部 DIP、主客户区 DIP 和客户区像素。原生时间轴的标尺、名称列、网格使用 [TimelineHits](../../include/mikumikustudio/main_panel_layout.hpp) 与点击路径共用的边界。插值区采用 [BottomCurveRect](../../include/mikumikustudio/bottom_panel_resize.hpp) 的方形区域。插件控件沿用刷新服务发布的几何修订号。仅有浮窗局部坐标的 HUD 暂不开放主窗口映射。

[几何验收](../records/abi-ui-geometry-2026-12-16.md)覆盖普通 DLL 的只读几何查询、缩放、重排、过期和隐藏，以及独立的宿主交互回归。

### 按组件注册输入区域

[`mms.ui.input` 1.0](../../sdk/mms/ui-input.md) 使用与几何查询相同的目标、实例代次、工程代次和几何修订。宿主开放时间轴三处区域、启用的插值曲线及插件自己挂载的工作区面板。面板从根窗口按下，子控件保留原有输入。插件按局部 DIP 注册，按下可放行或请求焦点和捕获。捕获失效时撤下预览、释放捕获并通知仍可接收事件的所有者。[输入验收](../records/abi-ui-input-2026-12-16.md)区分原生 DLL 手势、内置编辑和旧头文件消息回归。

[`mms.ui.pointer` 1.0](../../sdk/mms/ui-input.md#编辑器鼠标采样)允许普通插件在 UI 线程同时读回编辑器的有符号像素位置与拖动基准。保留位置可滞后于移动事件，缺少组件身份和几何修订。手势命中依赖 `mms.ui.input` 的事件，滚轮分流依赖消息点、当前遮挡与捕获。[定向验收](../records/abi-pointer-state-2026-12-17.md)覆盖只读 DLL、旧插件后台读回和跨窗滚轮。

面板内部行序、缩放或滚动改变前，所有者调用 `invalidatePanelMapping`，以原目标和几何修订一次性撤销旧输入区域与坐标转换。原窗口和实例保持不变。见[重排、重新挂载与释放期间的撤销](../records/abi-panel-remount-2026-12-17.md)。

[切换工作区面板](../records/abi-panel-handoff-2026-12-17.md)会取消原页手势并拦截原挂载区迟到的释放。注册项、临时布局、几何与后台刷新均校验实例。隐藏、显示或聚焦失败时，只恢复仍有效的原页。

[`mms.ui.workspace` 1.0](../../sdk/mms/ui-workspace.md)允许有 `ui.workspace.replace` 与 `ui.input` 权限的插件在原生插值画布中同时接管绘制和输入。接管令牌绑定插件实例、工程、几何和曲线内容修订。首帧不完整时保留原生界面。详见[手柄、取消和回退测试](../records/abi-curve-takeover-2026-12-17.md)。

[`mms.ui.canvas.geometry` 1.0](../../sdk/mms/ui-workspace.md) 提供接管画布当前帧的只读手柄矩形与双向查询。只有发布者主动提交的手柄可用。独立插件通过几何、内容和呈现三项修订排除过期位置。见[插件间定位验收](../records/abi-canvas-parts-2026-12-17.md)。

### 组件绘制与临时预览

[`mms.ui.paint` 1.0](../../sdk/mms/ui-paint.md) 使用独立的绘制授权，提供持久显示列表和捕获期间的临时图形。主窗口只回放已校验并缓存的结果。区域裁剪使用组件几何，重绘通过 `UiRefreshQueue` 的主客户区局部损伤入口提交。窗口不会在绘制时向插件索取命令。详见[绘制验收](../records/abi-ui-paint-2026-12-16.md)。

### 时间轴单元与滚动

[`mms.timeline.readView`](../../sdk/mms/timeline-marquee.md#全局行名选择) 的 `globalRowMask` 给出四个全局行名的高亮。它和附件行、活动附件、模型成员、关键帧选区各有独立含义。行名的组件几何由 `mms.ui.timeline` 的 `TRACKS` 视图提供。[实测记录](../records/abi-global-rows-2026-12-17.md)包含普通 DLL 的组合选择、同帧后台发布与原版读回。

[`mms.timeline.readModelTracks`](../../sdk/mms/timeline-marquee.md#模型的完整行和业务键) 提供活动模型、行修订、源分组和同批有符号键。没有可见键也能解析空组、重复成员和被折叠或滚出的轨道。普通插件按 `kind` 与业务索引关联键，结合当前网格做命中。兼容视图独立恢复原版分组。

[`mms.ui.timeline` 1.0](../../sdk/mms/ui-timeline.md) 在标尺、网格和轨道名称列中双向查询局部点、帧号、可视行与单元矩形。与几何服务共用实例和工程代次。内部分隔线、窄窗裁剪随几何发布，横向首帧和可视轨道各有独立修订号。可选的 `bindPointer` 把视图绑定到当前按下事件，滚动后停止回放旧预览并在安全的输入边界取消捕获。偏移 48 的 [`applyScroll`](../../sdk/mms/ui-timeline.md#受控视口滚动与播放头跳转)、偏移 56 的 `seekFrame`、偏移 64 的 `setEditMode` 与偏移 72 的 `selectActiveModel`（完整表 80 字节）分别允许具备 `ui.timeline.scroll` / `ui.timeline.seek` / `ui.timeline.mode` 与 `ui.command` 的插件在直接命令中滚动原生视口、跳转有符号播放头、切换视口编辑模式或切换活动模型/相机模式（均不产生撤销历史，详见[编辑器模式与活动模型切换验收](../records/abi-editor-mode-2026-12-18.md)）；`mms.timeline` 的 `MmsTimelineViewV1`（56 字节）同步暴露只读 `currentFrame` 与 `editMode`。详见[时间轴验收](../records/abi-ui-timeline-2026-12-16.md)、[受控视口滚动验收](../records/abi-timeline-scroll-2026-12-18.md)与[播放头跳转验收](../records/abi-timeline-seek-2026-12-18.md)。`mms.catalog.main.hotspot.timeline.{grid,ruler,tracks}` 同时支持通过 `mms.ui.workspace` 1.0 独立并发接管（与插值画布共 4 槽隔离，时间轴三部件支持按槽 `MMS_UI_TIMELINE_PART_*` 语义部件 ID，详见[时间轴三件套接管验收](../records/abi-workspace-timeline-trio-2026-12-18.md)与[语义部件验收](../records/abi-workspace-timeline-parts-2026-12-18.md)）。`mms.ui.workspace` 1.0（160 字节）另提供 `queryRegions`/`acquireRegion`/`releaseRegion`（开放 `MMS_UI_WORKSPACE_REGION_SIDEBAR` 与 `MMS_UI_WORKSPACE_REGION_BOTTOM` 隐藏与视口空间释放）、`openFloatingWindow`/`closeFloatingWindow`/`setFloatingBounds`/`queryFloatingWindow`（支持自有 `MMS_UI_PANEL` 拆离为宿主拥有的独立顶层浮窗、负虚拟屏幕坐标与动态 Per-Monitor V2 `WM_DPICHANGED` 同步），以及 `savePreset`/`applyPreset`/`deletePreset`/`listPresets`/`exportPresetJson`/`importPresetJson`（工作区预设与未加载插件无损 Tombstone 恢复，详见[区域租约验收](../records/abi-workspace-regions-2026-12-18.md)、[独立浮窗验收](../records/abi-workspace-floating-2026-12-18.md)与[工作区预设验收](../records/abi-workspace-presets-2026-12-18.md)），`mms.ui.geometry` 1.0 支持 `MMS_UI_GEOMETRY_SCREEN_PX` 虚拟屏幕物理像素转换。L3 完整 UI 壳服务 [`mms.ui.shell` 1.0](../../sdk/mms/include/mms/ui_shell.h)（96 字节，`MmsUiShellDescV1` 72 字节，需 `ui.input` + `ui.workspace.replace` + `ui.shell`）提供唯一壳注册/激活/停用、原生 Chrome 隐藏联动、嵌入视口矩形与显隐声明、自定义非客户区命中回调（`MMS_UI_SHELL_CUSTOM_NCHITTEST` + `onNcHitTest`，白名单校验并安全回退）、嵌入视口输入透传仲裁（`MMS_UI_SHELL_VIEWPORT_INPUT_POLICY` + `onViewportInput` / 声明式 `MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED`）、跨插件 `MMS_UI_PANEL` 发现与容器托管（`listPanels`/`mountPanel`/`unmountPanel`/`focusPanel`），以及 `--safe-ui`/故障/卸载强制回退（详见[L3 壳基础验收](../records/abi-ui-shell-2026-12-18.md)、[L3 跨插件面板托管验收](../records/abi-ui-shell-hosting-2026-12-18.md)与[L3 壳非客户区命中与视口输入仲裁验收](../records/abi-ui-shell-input-nchittest-2026-12-18.md)）。

[`mms.ui.timeline.edit` 1.0](../../sdk/mms/ui-timeline-edit.md) 要求 `ui.timeline.edit`，在已绑定的网格按下事件中发起选中键的移动。`readKey` 读取已提交状态，`readDraft` 读取受邻键与根键约束的实际预览位置。宿主复核选区、来源、工程及历史，释放捕获后以同一位移提交一次。空格、汇总行和固定根键无法通过单键入口发起移动。折叠组允许通过 `mms.selection.beginTimelineMove` 显式指定全部命中成员，按下时和捕获后各核对一次。详见[时间轴草稿验收](../records/abi-ui-timeline-draft-2026-12-16.md)。

[`mms.selection` 1.0](../../sdk/mms/selection.md) 读取当前时间轴完整选区，按轨道、所有者、索引和有符号帧号寻址。`selection.timeline.read` 只读，`selection.timeline.edit` 与 `ui.command` 可在本插件直接命令中替换、增减或清空。`beginTimelineMove` 允许在同一次按下中选择并移动，需另有时间轴编辑权限，成功捕获后才发布临时选择。失败和取消时复核来源并还原。详见[选区验收](../records/abi-timeline-selection-2026-12-16.md)。

[模型列表选择](../../sdk/mms/selection.md#模型列表选择)按模型代次和行修订区分重复引用。`selection.members.read` 和 `selection.members.edit` 独立授权，写入还需 `ui.command`。成员、活动骨骼和面板目标变化使用显式事件 19，关键帧变化继续使用事件 18。单击表情使用 `MMS_SELECTION_ACTIVATE_MORPH`，联动数值面板。只换面板目标时使用 `MMS_SELECTION_SET_MORPH_PANEL`，保留原多选。查询非活动模型和保留焦点见[按模型读取编辑标记](../../sdk/mms/selection.md#按模型读取编辑标记)。

[自有面板整组移动](../records/abi-panel-timeline-2026-12-17.md)由 `mms.selection.beginPanelMove` 接收面板自己的捕获请求和业务锚点，沿用同一选区与移动权限。局部命中由插件处理。两类手势均可在 `readResult` 确认成功后，用 `mms.ui.timeline.edit.readCommittedFrame` 取得最终有符号帧。该表在 x64 下为 80 字节。

[全局与附件行名](../../sdk/mms/selection.md#全局行与附件行选择)用 `readRows` 和 `applyRows` 联合读写。以附件对象代次和完整选择头校验目标，支持单选、切换、增减和跨行范围。事件 20 显式订阅，权限与模型成员相同。见[行名事务验收](../records/abi-row-selection-2026-12-17.md)。[模型显示分组折叠与展开](../../sdk/mms/selection.md#模型显示分组折叠与展开)用 `applyModelGroups`（偏移 168）按来源组头序号批量切换展开位，包含屏外分组，不改动成员勾选、关键帧选区或共同历史。见[分组事务与混合组对照](../records/abi-model-groups-2026-12-17.md)。

[矩形查询和框选](../../sdk/mms/timeline-marquee.md)使用同一张 176 字节的 `mms.selection` 函数表。`readTimelineRange` 在已发布的网格中枚举唯一键。`beginMarquee` 绑定本插件捕获的真实起点，`readMarquee` 用于预览。`commitMarquee` 在松手回调中申请提交，最终结果从 `readMarqueeResult` 读取。`ui.input` 在查询服务时校验，嵌套回调不能借用外层的捕获权限。详见[框选验收](../records/abi-timeline-marquee-2026-12-16.md)。

[自有面板框选](../records/abi-panel-marquee-2026-12-17.md)使用 `readPanelRange` 和 `beginPanelMarquee`，允许不同于原生网格的帧区间、稀疏行和多重引用。插件按面板局部几何命中，在移动和松手时调用 `updatePanelMarquee`。原生网格与插件面板分别验证输入来源，共用候选查询、取消、提交和终态。

普通插件可用 [`readBoneEdits`](../../sdk/mms/selection.md#读取未注册的骨骼编辑) 分别读取各模型当前帧的未注册编辑标记。参见[原版 PMM、撤销及后台读取对照](../records/abi-bone-edits-2026-12-16.md)。

替换面板可通过 [`mms.pose` 1.0](../../sdk/mms/pose.md) 读取非活动模型的局部骨骼姿态，并通过授权的插件命令提交一批位移与旋转。详见[局部姿态读写与旧插件转发验收](../records/abi-local-pose-2026-12-16.md)。

独立参数面板可用 [`previewDisplayKeys`](../records/abi-display-preview-2026-12-17.md) 连续计算修改后的可见性、IK 和外亲区间。候选值由插件呈现。丢弃本地输入即可取消，最终命令经写权限检查后提交一次。此接口不接管视口或捕获。

[显示键手势服务](../../sdk/mms/ui-display-edit.md)要求 `ui.input`、`ui.command` 和 `pose.keys.edit`。插件从自己的输入区域发起，锁定一个模型的登记槽和指定列。只在成功处理移动消息后显示候选，松开时重采样并显式提交。捕获期仍能读取原始键。覆盖情况见[显示键草稿验收](../records/abi-display-draft-2026-12-17.md)。

[捕获失效和视口对照](../records/abi-display-lifetime-2026-12-17.md)覆盖同步释放、其他控件接管、调整尺寸、PMM 重载和 DLL 停用。[自有面板验收](../records/abi-panel-input-2026-12-17.md)进一步覆盖面板授权、裁剪、根窗口销毁与重新挂载。普通 DLL 在自有面板预览模型可见性，取消保留重做，成功提交只写一次共同历史。

同一服务的 `readBoneKeys` 可按模型复制已注册的稀疏骨骼键。对照当前局部姿态时，应按帧和骨骼索引定位，复核两次采样的对象与修订。见[关键帧读回与提交校验](../records/abi-registered-bone-keys-2026-12-17.md)。

替换面板可申请 `pose.batch.edit` 与 `ui.command`，按模型调用 `readLocalMorphs` 并用 `applyPoseBatch` 一次同步当前姿态、对应的已有骨骼键和未注册表情权重。共同历史、旧菜单来源及拒绝行为见[姿态组合命令](../records/abi-pose-batch-2026-12-17.md)。

同一动作同时修改已登记表情键和当前权重时，另申请 `pose.keys.edit`，在模型行设置 `morphKeys`。当前权重可以与登记值不同。参见[跨模型提交及保存重开](../records/abi-mixed-morph-pose-2026-12-17.md)。

面板只改编辑标记时申请 `pose.flags.edit` 和 `ui.command`，用 `readLocalBones` 取得完整原值，`readBoneKeys` 取得骨骼池代次。通过 `applyPoseBatch` 提交，无需当前帧有注册键。两类操作合并时须同时取得两种写权限。见[操作边界和原版对照](../records/abi-bone-edit-flags-2026-12-17.md)。

独立关键帧面板可申请 `pose.keys.edit` 与 `ui.command`，先以 `readBoneKeys` 取得模型和完整键行，再以 `applyBoneKeys` 同步提交选择、载荷、插删或同轨重排。槽只在本次采样内有效。此命令不提供持续拖动的预览会话。参见[键池命令及校验](../records/abi-bone-key-batch-2026-12-17.md)。

物理接管由插件显式请求。位置和欧拉角可按来源标志显示备份，四元数输入仍显示原始局部量。普通同值输入保留重做。详见[物理读数与同值接管](../records/abi-pose-physics-readout-2026-12-16.md)。

[时间轴选择变更](../../sdk/mms/selection-events.md)使用 `mms.events` 1.0 显式订阅。宿主按 `selection.timeline.read` 或 `selection.timeline.edit` 授权，稳定后先发一次当前结果，再合并同批次变更。`MMS_EVENT_TIMELINE_SELECTION_CHANGED` 只携带回调期间有效的选区头，明细由 `readTimeline` 读取。拖动过程中使用各自的草稿。详见[通知和原生命令验收](../records/abi-timeline-selection-events-2026-12-16.md)。

插值区可在选区回调里读取[精确参数](../../sdk/mms/ui-curve-parameters.md)。原生换选后返回原集合也会淘汰已失效的手柄。见[选区联动验收](../records/abi-timeline-selection-curve-2026-12-16.md)。

[负帧速率手柄](../records/abi-signed-rate-2026-12-16.md)支持使用原生控制点的相机和骨骼键。正负帧混选和邻键联动只提交一次。视图和参数中的 `MMS_UI_CURVE_FIRST_BLOCKED`、`MMS_UI_CURVE_SECOND_BLOCKED` 分别标识不能联动的方向，手柄仍可命中。没有完整原生控制点的旧线性键、由自由曲线求值的负帧键和负帧数值区间仍有限制。一次请求不能跳过不支持的键，也不能改写播放头附近的其他区间。

[负帧数值手柄](../records/abi-signed-value-2026-12-16.md)复用 1.0 服务。在相邻负帧之间，原生插件可以精确修改相机和骨骼位移或相机旋转，未编辑的轴沿用既有求值方式。支持范围和拒绝条件见[参数契约](../../sdk/mms/ui-curve-parameters.md)。

[完整相机曲线](../records/abi-authored-camera-2026-12-16.md)进一步支持隐藏点两侧的精确手柄、距离及视角。插件应在切换通道或播放头越过隐藏点后重取参数。正交距离的预览和提交共用区间极值检查。

[骨骼数值覆盖查询](../records/abi-bone-value-query-2026-12-16.md)让面板独立读取未选中的负帧平移手柄。区分已保存和生效的轴，修改当前手柄时仍须重新获取 UI 参数。

[非负帧骨骼曲线](../records/abi-positive-bone-curves-2026-12-16.md)按采样来源和骨骼 ID 读取独立轴。插件在带外亲选择器的骨骼上也可核对提交和撤销后的手柄。键页不授予修改权。

[指定骨骼手柄和跨区输入框](../records/abi-target-bone-handle-2026-12-16.md)分别核对业务身份与呈现实例。面板可以在活动轴不同、目标键未选中时提交一次修改。跨区临时移动保留输入草稿，持久移动使原呈现实例及票据失效。

[`mms.ui.curve` 1.0](../../sdk/mms/ui-curve.md) 发布主窗口插值组件的速率或数值曲线视图。命中与绘制共用设计坐标，控件重排使用几何修订，通道、区间和选区另有曲线修订。插件能绑定捕获和绘制预览，放行时由宿主处理原生拖动。原生草稿使用共同历史，公开查询接口不授予业务写权限。详见[插值区验收](../records/abi-ui-curve-2026-12-16.md)。

[速率状态只读快照](../records/abi-curve-rate-state-2026-12-17.md)允许普通插件和 Facade 从同一服务读取缓存、原生速率拖动点及复制缓冲。无可见画布时也可以读取。旧版 Y 方向和数据行列仅在隔离视图转换。

[`mms.ui.curve.edit` 1.0](../../sdk/mms/ui-curve-edit.md) 为声明 `ui.curve.edit` 的普通插件提供指针编辑草稿。起点必须是已绑定捕获的真实手柄。每次回调结束后在隔离副本中更新曲线预览，期间保留原视图并阻止冲突的共同历史写入。释放捕获后复核目标、选区、通道和历史修订，通过受控命令合并为一次提交。取消和停用丢弃草稿。详见[曲线草稿验收](../records/abi-ui-curve-draft-2026-12-16.md)。

相机或骨骼的[自有面板手势](../records/abi-panel-curve-2026-12-17.md)可以在按下时用 `readParameters` 绑定当前业务选区。面板以同一局部几何绘制和命中，宿主冻结来源、手柄及历史，接受连续预览并在释放捕获后重新核对。原生插值区仍须绑定原生曲线并通过实际命中检查。

同一张表的[数值编辑入口](../../sdk/mms/ui-curve-parameters.md)另需 `ui.curve.parameters`。读取时从业务选区解析两个精确手柄、原始权重、端点和联动状态，允许原画布暂停绘制。插件自行显示受约束的预览，确认时仅能在自己的直接命令回调里请求一次修改。宿主入队前和命令成功退出后分别复核。重新绘制前，过期画面不提供指针命中。详见[独立参数验收](../records/abi-ui-curve-parameters-2026-12-16.md)和[业务选区验收](../records/abi-ui-curve-source-2026-12-16.md)。

[模式与通道设置](../../sdk/mms/ui-curve-settings.md)独立要求 `ui.curve.settings`。普通插件可以在空选区选择相机或骨骼编辑器的模式、通道、轴及共享联动偏好。命令按工程、场景、活动对象和设置修订校验。设置、选区与手柄修改不能在同一命令内混用。切换设置不增加撤销记录，联动偏好也影响后续原生登记与帧操作。详见[设置验收](../records/abi-ui-curve-settings-2026-12-16.md)。完整替换面板、改选后的插值区联动与通用属性事务仍待验收。

下一步将同样的输入、预览和提交边界用于时间轴键移动，验证选区、滚动、冲突、取消和单步撤销。旧坐标写入仍需经过对应组件的能力验证。

验收要求：单一布局所有者；同几何版本绘制/命中；不重建元素身份；DATA/STATE/LAYOUT/REPAINT原票据一致；纯UI零场景增量；第二宿主与视觉验证分开记录。

依赖：ABI-01。任务标识：ABI-05。

中文 IK 下拉框使用较低的字体单元高度。当前 Win32 布局夹具中，收起高度从 25 降到 22 像素，与「开」单选框之间增加 3 像素间距。实际主面板的 Unicode 名称回归通过。其他缩放倍率和产品前台待复核。 几何测量（本地证据，未随本文发布） 主面板回归（本地证据，未随本文发布）

### 主窗口分隔线

完整 ABI 配置可在左侧步进按钮与时间轴刻度之间上下拖动，调整帧操作区高度。底部整排面板可从上边缘上下拖动，面板标题随边缘移动，操作控件保持在底部，视口与侧栏底部同步调整。左侧单独的「帧操作」标题居中。松手采用最终位置，按 Esc 或丢失捕获恢复拖动前的尺寸。重复布局保留侧栏的精确像素宽度。

隐藏宿主已验证两处拖动、取消恢复、三语标题实绘及既有左右拖动，产品前台和不同缩放倍率待验收。 回归证据（本地证据，未随本文发布）

底部拉高后，固定颜色的原生控件底色会在渐变面板上形成色块。面板与按钮、滑杆和复选框共用当前几何与渐变绘制，高度变化时也刷新位置未变的控件。控件由主窗口代码创建，现有样式和布局模板适用。隐藏宿主的实时拖动、Esc 恢复和原生控件边缘像素对照通过。 背景回归（本地证据，未随本文发布）

底栏使用同一套模板坐标安排原生控件、绘制标签、面板分界和插值预览。插值框以可用宽高的较小值为边长，始终保持 1∶1，控点的命中、拖动和局部重绘共用这个区域。音量滑杆随底栏高度增长，输入框和下拉框保留原生控件高度。滑块的渐变、滑轨与滑钮先合成后呈现，分界栏松手或取消时重新安排完整重绘。隐藏宿主验证了底栏拉高再拖回原高度、照明分界栏在单列与双列之间往返，以及右列 X/Y/Z 值改变后的像素。100%、125%、200% 首绘通过，前台连续拖动的视觉效果待验收。 分界栏回归（本地证据，未随本文发布）

新增底栏滑块时，在面板控件表中声明原生 trackbar，给出布局位置，并按功能需要设置范围和绑定值。主面板会自动接入模板。手动创建时，可在主窗口的 UI 线程调用 `ui::AttachBottomTrackbar(app, child)`，返回 `true` 表示已接入，重复调用保留原有子类。主窗口初始化完成后，接口只接受它直接拥有的原生滑块。

模板统一处理首绘、焦点、底色和分隔线拖动期间的绘制。新增滑块无需维护另一份控件编号表。首绘几何未就绪或绘制资源不足时，使用原生绘制。按钮和复选框可用 `PaintBottomControlBackground` 绘制同一面板背景。 [底栏绘制接口](../../src/window/bottom_panel_control_paint.hpp) 接入回归（本地证据，未随本文发布）

### 高 DPI 界面缩放

现行需求是在「帮助 → 界面缩放」选择 MMS 自己的百分比，当前窗口立即应用，并在下次打开时恢复同一档。100% 对应原模板尺寸。重启切换 Windows DPI 上下文的旧实现已被这一需求取代，原测试仅作为历史证据。 旧版本验收记录（本地证据，未随本文发布）

点击「帮助 → 界面缩放…」打开弹出窗口。滑块按 1% 在 100% 至 200% 间调整，拖动时即时预览界面和当前视口。确定后保存百分比，取消或关闭窗口会还原打开时的比例。预览期间弹窗保持原尺寸，主窗口的底栏模板、原生控件字体和面板绘制随比例更新。窄窗口下底栏横向缩放受可用宽度限制。拖动拉高底栏时，滑杆轨道和滑块与模板背景绘制到同一个控件表面，滑杆值和消息仍由原生控件管理。 缩放弹窗验收（本地证据，未随本文发布）

在 920 像素宽的主窗口中，全部展开的底栏会按可用宽度自动压缩。界面从 100% 调到 125% 再回 100% 时，音量滑块和底栏右边缘均留在窗口内。实绘确认滑轨、滑钮及渐变边缘可见，照明滑块更新场景数值，长名称下拉框仍会展开，插值方框保持 1∶1。 完整 x64 Release 隐藏 Win32/D3D9 宿主。缩放弹窗以受控消息操作，长名称为合成文本。设置可选范围为 100%–200%，底栏横向自适应下限选为 70%。更窄窗口、产品前台和跨屏待验。原始兼容配置保留原布局，仅核心构建通过。 窄窗口底栏模板验收（本地证据，未随本文发布）

缩放滑块拖动时失去鼠标捕获或收到取消消息，滑块、百分比读数和主窗口预览会回到这次按下前的值。按 Esc 或关窗会恢复打开弹窗时的比例和布局，已保存的设置保持原值。正常松手后点击确定仍可保存新比例。隐藏宿主以真实 Win32 轨道控件验证了这些操作。 缩放中断与恢复回归（本地证据，未随本文发布）

已通过隐藏宿主的即时切档、分隔线拖动和恢复、拖动中及松手后的滑杆像素检查。独立曲线编辑器已验证 100% → 125% → 200% → 100% 的即时字体和行高更新，窗口尺寸、关键帧和当前帧文本保留。 底栏与曲线编辑器验收（本地证据，未随本文发布）

左侧时间轴的波形、帧号、网格和关键帧绘制使用统一的模板坐标。帧输入与操作按钮、滚动条和鼠标命中同步缩放。窗口较矮时，时间轴自动降低实际倍率，为关键帧编辑保留空间。125% 和短窗口下的 200% 已验证横向翻页后选择第 1044 帧、框选、双击跳帧和滚轮分流。时间轴验收（本地证据，未随本文发布）

主窗口及浮动视口的上下工具条随百分比即时重排。空间不足时，工具条会优先利用现有留白换行，并根据可用空间限制实际倍率。125% 和短窗口 200% 已验证缩放与平移图标的绘制及命中，125% 下有测试插件时已验证停靠、浮动、全屏和还原。视口工具条验收（本地证据，未随本文发布）

底栏拉高时保持相关控件靠近，插值画布及音量滑杆利用额外高度。相机跟随与配件外亲的名称可分别占整行；相机宽度够时，两个名称框与登记同排；照明宽度够时 RGB 和 XYZ 各占一列。名称下拉列表按候选文本宽度展开。字体按横向实际空间限制，200% 已检查中文自阴影按钮及复选框的字宽、行高和实际绘制。 实际 200% 下按住照明分界栏，双列拖成单列再拖回双列。右列 X/Y/Z 在拖动时按已提交的位置和尺寸绘制滑轨、滑钮及渐变边缘，松手正常。100% 和 125% 同样通过。 测试窗口完全透明且不激活。200% 使用 1844 像素的真实客户区和 D3D9 后缓冲区，通过生产重置流程扩充测试窗口容量。使用实际 Win32 鼠标消息和滑块 EndPaint 目标 DC 读回，不人工补造拖动更新区域。前台物理鼠标、窗口合成与肉眼闪动仍待验收。 连续拖动实绘证据（本地证据，未随本文发布）

在输入桌面启动的隔离 Release 窗口已显示照明控件，Windows 拒绝前台激活。两次尝试均未进入拖动或合成采样。 前台尝试记录（本地证据，未随本文发布）

视口 HUD 随界面百分比更新，并按可用空间调整。100%、125%、200% 的四角绘制和命中通过；125% 的相机手柄拖动及松手通过。骨骼拾取、其他子窗口、导出及产品前台仍待验收。 底栏与 HUD 验收（本地证据，未随本文发布）

照明栏的「重置」和「登记」同宽同行。普通布局居中，双列布局分别对齐 RGB 和 XYZ。 按钮布局验收（本地证据，未随本文发布）

自动备份设置、备份命名和增量命名在打开时采用当前应用内缩放。子控件和字体同步放大，窗口尺寸受显示器工作区限制。三语言的 100%、125%、200% 和返回 100% 已在私有桌面验证，命名标记、预览、保存与取消均可操作。备份窗口缩放证据（本地证据，未随本文发布） 缓存管理也在打开时采用当前比例，列表栏宽、表头、行字体和用量摘要随窗口一起缩放。日英中 100%、125%、200% 的控件、表格及实际清理重试通过。 缓存管理缩放证据（本地证据，未随本文发布） 请求 200% 时，867×561 和 646×425 的受限工作区分别自动降至 135% 和 100%。列表与底部操作均可见，清空确认框必要时移入缓存窗口所在工作区，默认仍是「否」。三语言实际清理、跳过使用中的缓存并重试通过。工作区由私有桌面夹具提供，其他子窗口及产品前台仍待验。 小工作区验收（本地证据，未随本文发布） 工作区只能容纳模板的 85% 时，缓存管理会连同列表栏宽、字体和底部按钮一起缩小，并移入工作区。552×368 的受限工作区内，日英中均可选工程、固定、应用设置、清理、跳过占用后重试，并点击关闭。清空确认默认仍为「否」。 共用原生弹窗模板支持按窗口设置最低适配比例。缓存管理采用 85%。 低于原尺寸的工作区验收（本地证据，未随本文发布）

### 设置中心与快捷键清单

「帮助 → 设置…」打开设置中心，采用双栏结构：左侧为 5 个一级分类（常规与界面、视口与编辑、渲染与设备、快捷键、备份与配置），右侧以页面标题、说明和分组卡片（`BS_GROUPBOX`）展示对应选项；布尔开关使用原生复选框，子菜单按钮带 `▾` 提示，快捷键页底部横向并排编辑与导入/导出按钮。对话框 9280 为 468×260 对话框单位，按当前 DPI 缩放。关闭设置中心后再次打开会自动恢复上次停留的页面；复选开关、语言/停靠角循环及子菜单命令在窗口内原地刷新，不关闭重建对话框。

帮助菜单显示期间，宿主自己的设置项会暂时收起，只保留「设置…」「关于」和 MMD 原有条目；在帮助内展开二级菜单（例如「模型扩展编辑」）不会重新展开这些条目。菜单关闭后收起的条目按原位置和状态恢复，供旧集成按命令查询。见[帮助菜单展开二级菜单时变长](../records/abi-help-menu-submenu-2026-11-25.md)。

「快捷键 → 快捷键一览」顶部直接列出完整键盘映射：30 项可改动作（视图、时间轴、关键帧、骨骼，全部对应真实主窗口按钮）与 48 行固定快捷键（字母、编辑键、小键盘、插件和曲线编辑器说明）。固定项只读，因为对应按键由 `src/app/frame_modes.cpp` 的轮询消费，吞掉 `WM_KEYDOWN` 无效；可改动作只接受 F1–F24（可组合 Ctrl/Shift），保存写入 `data/settings.json` 的 `shortcuts` 段，导入导出继续使用 `mms-shortcuts` v1 JSON。

设置中心和各子窗口的模板都在 `res/templates/dialog/dialogs.rc`。构建需要生成资源包；Python 3 不可用时 CMake 回退链接提交的 `res/gen_resources*.res` 并输出警告。模板缺失时 `UiDialogBoxParam*` 会报告缺少的资源号，不再静默无动作。 详见[设置窗口资源缺失与快捷键完整清单](../records/abi-settings-dialogs-shortcuts-2026-11-24.md)。

## 曲线编辑手势

框选、值曲线控制柄和编辑器内的原生插值小窗按松手位置更新。只单击或拖回按下点不写入历史，实际控制柄编辑仍可一次撤销和重做。完整曲线回归及重开实绘在私有桌面通过，重开首帧仍弯曲，拖动只重绘所属区域。历史 full5 访问异常未归因，产品前台待验收。 完整回归（本地证据，未随本文发布） 实绘专项（本地证据，未随本文发布） 另验完整配置的表情曲线保存与跨进程重开：实际拖动贝塞尔柄后写入 PMM，重开先恢复保存帧的表情值。曲线画布和编辑器内插值小窗的首次绘制均显示弯曲，实际跳帧采样与保存前一致。 保存重开与首绘证据（本地证据，未随本文发布） 实际保存重开 PMM 后，主界面底栏插值窗在打开独立编辑器之前就画出所选表情关键帧对应的曲线，纵轴为 0–1。第 5、10、14 帧对应的绘制位置和跳帧表情值均符合保存前的曲线。表情预览只读，混选骨骼时原有骨骼插值控件仍可用。 底栏首绘与重开证据（本地证据，未随本文发布）

独立曲线编辑器在拖动关键帧或贝塞尔控制柄时改变窗口尺寸，会结束当前拖动并释放鼠标捕获。值曲线与原生插值小窗收到取消消息时也会恢复拖动前的控制值。随后松手不会提交或新增撤销记录，重新拖动可按当前画布落帧并撤销。重开首绘与正常拖动的局部重绘继续通过。 曲线拖动中断回归（本地证据，未随本文发布）

独立编辑器的曲线画布在左键拖动时忽略中键和右键的按放。左键松开才提交关键帧或贝塞尔柄编辑。失去鼠标捕获会取消预览，重新拖动后可提交并撤销。中键平移期间也忽略左键编辑。完整与原版兼容配置均通过私有桌面的重叠按键、捕获取消、重开首绘和局部重绘回归。 重叠按键与捕获回归（本地证据，未随本文发布）

## 备份与缓存子窗口的实际操作边界

缓存管理已与备份/命名共用 [ABI父背景适配](../../src/window/native_dialog_backdrop.hpp)，保留main布局、原生子控件、输入和异步业务。三语言的开关、固定保留、清理所选/可回收/全部、正常关闭及设置复读通过。30幅图无未初始化像素，布局与字体记录一致；与接入前相比，像素差异仅在日期和隔离测试路径。完整与原始配置构建通过，原始配置未新增UI运行。共享接入证据（本地证据，未随本文发布） 修复缓存清理被占用跳过后按钮禁用、解除占用也无法同窗重试的问题：按仍有独占缓存候选启用，实际删除继续由缓存服务检查。三语言真实窗口均完成占用拒绝、保留原字节、解除占用后同窗重试；共享和其他工程缓存不变。清理忙时请求关闭后界面仍响应，操作结束自动关闭，重开再正常关闭通过。 清理重试与关闭证据（本地证据，未随本文发布） 修复共享父背景在缓冲复制和直接填充同时失败时，原生擦除回退仍覆盖可见子控件的问题：回退期间保存DC并限定原伤区及父背景，转发后恢复DC。缓存三语言在相同测试下由真实内层裁剪16/17失败变为17/17通过；实际背景像素恢复、下一次缓冲刷新、清理拒绝后重试及忙时关闭均通过。备份/命名共享回归及完整/原始配置构建通过。 局部绘制及原生回退验收（本地证据，未随本文发布） 缓存清理中点击关闭后，删除被拒绝或有文件跳过时不再自动关窗吞掉结果；保留本地化提示与原文件，恢复操作并取消旧关闭请求。同窗显式重试成功后仍可查看结果，再手动关闭；重开后保存设置正常。成功清理仍按原请求自动关闭。 失败后关闭与重试证据（本地证据，未随本文发布）

备份设置及两种命名的三语言保存、取消、预览通过；共享代码抽取后，真实WM_PAINT局部裁剪、子控件排除、缓冲复用、分配/复制失败后备、双失败原区域重放与恢复均保持通过，WM_PRINTCLIENT完整背景及调用者DC状态不变。120份布局/字体记录一致，四幅固定内容图完整一致。局部重绘证据（本地证据，未随本文发布） 共享接入回归（本地证据，未随本文发布） 实际175%采用同显示器native168与product96的7/4物理坐标，旧Shell140差异已有manifest A-B-A归因；几何越界/重叠反例仍保留。DPI证据（本地证据，未随本文发布） 共享适配器的三种同步重入销毁与GDI释放已在组件夹具通过，提前释放/遗漏释放反例均拒绝；真实模态业务的异步或强制销毁仍待。组件寿命证据（本地证据，未随本文发布） 统一布局/调度及真实产品桌面未完成。原始配置本轮仅构建，未运行UI；缓存历史维护失败和性能门继续开放。 实现缺口（本地证据，未随本文发布） 本轮重试/关闭仅验完整配置隔离桌面，删除拒绝后的关闭已按上述证据验收；其余业务失败与强制销毁仍待。

### 工程恢复子窗口

模型缺失、模型结构不符、附件缺失和效果恢复窗口已接入共用缩放与背景模板。请求 200% 时，空间足够按 200% 打开，受限工作区按 135% 或 100% 布局并移入可用范围。日英中提示及按钮均适合控件尺寸，效果列表保留长路径的横向滚动范围，取消按钮和关闭窗口均返回原有结果。两种配置的 V1/V2 附件重选、跳过、取消后恢复及另存重开通过。 前台、跨显示器及更小工作区待验。 工程恢复窗口验收（本地证据，未随本文发布）

工程恢复窗口中的超长模型和附件名称可换行、滚动到末尾并返回顶部。仅在原提示区域放不下文字时改用只读滚动框，按钮保留原位置。日英中均通过，完整配置覆盖 200% 及受限工作区内的 135% 和 100%，原始兼容配置覆盖 100%。取消按钮和窗口关闭返回原有结果。 长名称滚动回归（本地证据，未随本文发布）

## 相关专题

- [DATA 绑定的自动刷新订阅](../records/abi-refresh-subscription-2026-10-22.md)
- [IME、缩放与真实鼠标验收](../records/abi-ui-manual-acceptance-2026-10-17.md)
- [INPUT 默认属性 DATA 刷新](../records/abi-property-data-2026-10-20.md)
- [P1 业务事件通知：UI 注册表与布局变更](../records/abi-business-events-2026-10-24.md)
- [SELF DATA 刷新与同一 ABI 的 SDK](../records/abi-data-refresh-2026-10-19.md)
- [UI 局部重绘验证](../records/abi-ui-refresh-2026-10-17.md)
- [业务事件：命令状态变化](../records/abi-command-state-events-2026-10-24.md)
- [临时布局交互与面板失败恢复](../records/abi-layout-session-interaction-2026-10-28.md)
- [临时布局公共服务与 SDK](../records/abi-layout-session-public-2026-10-28.md)
- [临时布局内部接线](../records/abi-layout-preview-2026-10-28.md)
- [临时换组公共接口 1.2](../records/abi-layout-parent-public-2026-10-29.md)
- [保留布局、附件 HUD、同模型跟随与滑杆覆盖](../records/abi-layout-follow-slider-2026-10-19.md)
- [主窗口与设置滑块的实时回显、跨面板滚轮分流和表情目标切换](../records/abi-slider-pairs-2026-12-16.md)
- [时间轴重复显示行、混合折叠组与同帧后台读取](../records/abi-timeline-rows-2026-12-16.md)
- [模型选择器只读属性、框选消息顺序、附件身份与重复行的原版对照](../records/abi-timeline-order-2026-12-16.md)
- [在已有键上框选、验证旧命中有效期和对照非根表情与显示链](../records/abi-timeline-boundary-2026-12-16.md)
- [多附件列表、滚动后整组移动和后台快照](../records/abi-timeline-accessories-2026-12-16.md)
- [折叠组显式移键、多附件跨零与原版行序差异](../records/abi-timeline-groups-2026-12-16.md)
- [完整模型轨道、原版混合组和反向索引](../records/abi-timeline-classic-2026-12-16.md)
- [时间轴分组名称、原版成员记录和缺失英文名](../records/abi-timeline-labels-2026-12-16.md)
- [模型列表选择、跨组表情及独立通知](../records/abi-model-member-selection-2026-12-16.md)
- [按模型读取标记、保留焦点及表情面板切换](../records/abi-model-marks-2026-12-16.md)
- [共用布局重绘、命令溢出和原生历史迁移](../records/abi-ui-framework-2026-10-19.md)
- [分层 UI SDK 验证](../records/abi-cpp-sdk-2026-10-17.md)
- [分隔线实时拖动与测试面板修复](../records/abi-live-divider-fix-2026-10-17.md)
- [原属性与共同历史的范围自动刷新](../records/abi-scoped-property-2026-10-22.md)
- [原属性自动刷新与共同历史通知](../records/abi-property-refresh-2026-10-22.md)
- [原生拖拽接管临时布局](../records/abi-layout-takeover-2026-10-28.md)
- [原生菜单的 STATE 刷新](../records/abi-menu-state-2026-10-21.md)
- [原生菜单自动选择的间歇超时](../records/abi-menu-selection-investigation-2026-10-21.md)
- [参数滑杆重复刷新](../records/abi-slider-refresh-2026-10-19.md)
- [同区域临时重新分组](../records/abi-layout-parent-preview-2026-10-29.md)
- [后台 UI 任务恢复调度](../records/abi-task-dispatch-2026-10-18.md)
- [声明式 INPUT 实现与验收](../records/abi-declarative-input-2026-10-20.md)
- [声明式 INPUT 的状态刷新](../records/abi-input-state-2026-10-21.md)
- [子树局部重绘实现记录](../records/abi-subtree-local-rect-2026-10-20.md)
- [属性区插件扩展行](../records/abi-property-mount-2026-10-21.md)
- [属性变更事件](../records/abi-property-changed-2026-10-24.md)
- [属性暂存与准确事务授权](../records/abi-property-stage-2026-10-20.md)
- [工作区面板临时布局会话](../records/abi-layout-workspace-session-2026-10-28.md)
- [左右侧栏挂载与布局失败恢复](../records/abi-side-mounts-2026-10-22.md)
- [已挂载插件面板的 STATE 刷新](../records/abi-panel-state-2026-10-21.md)
- [布局 1.0 C++17 封装](../records/abi-layout-sdk-2026-10-24.md)
- [布局拖动时的参数滑杆闪动诊断](../records/abi-light-slider-flicker-2026-10-19.md)
- [拖动闪烁与插件区域布局](../records/abi-drag-flicker-plugin-layout-2026-10-17.md)
- [按钮内容、模型 HUD 与参数回显](../records/abi-state-model-hud-readout-2026-10-19.md)
- [按钮状态刷新验证](../records/abi-button-state-2026-10-17.md)
- [按钮禁用后的焦点与状态回调](../records/abi-refresh-next-2026-10-18.md)
- [既有测试问题修复（runtime_layout 与 sidebar）](../records/abi-preexisting-test-fixes-2026-10-24.md)
- [显式 UI 依赖刷新](../records/abi-ui-dependencies-2026-10-21.md)
- [本体 UI 只读目录接入方案](../records/abi-ui-catalog-plan-2026-10-22.md)
- [本体 UI 只读目录接入记录](../records/abi-ui-catalog-2026-10-22.md)
- [注册子树刷新实现与验证](../records/abi-subtree-refresh-2026-10-20.md)
- [灯光文本共同历史验证](../records/abi-light-text-input-2026-10-17.md)
- [绑定观察与已尝试工作的恢复](../records/abi-binding-observation-2026-10-22.md)
- [范围自动订阅与兼容回归](../records/abi-scoped-subscription-2026-10-22.md)
- [范围订阅的观察失败恢复](../records/abi-scoped-observation-2026-10-22.md)
- [菜单首次绘制与回调清理](../records/abi-menu-initial-paint-2026-10-23.md)
- [视角文本共同历史验证](../records/abi-fov-text-input-2026-10-17.md)
- [视角滑杆共同历史迁移](../records/abi-fov-slider-2026-10-17.md)
- [重绘 SDK 验证](../records/abi-refresh-sdk-2026-10-17.md)

## 实现与验收依据

以下保留原总览中的实现、失败和限制记录；其中日期、版本和“当前”均属于原记录上下文，不能替代上方的当前推进范围。旧执行方式与任务指令不适用于本轮工作。

2026-10-29 更新：`mms.ui.layout.session` 1.2 已开放同挂载根内临时换组，追加 C 表与 C++17 便利重载共用原控件、会话和布局历史；旧表兼容、两配置 22 组回归及真实 DLL／宿主几何验证通过，见[本批记录](../records/abi-layout-parent-public-2026-10-29.md)和[开发接口](../../sdk/mms/layout-session.md)。跨根、DOCK、其他插件／本体目标及完整视觉交互仍未实现，真机验收保持独立。

[菜单首次绘制](../records/abi-menu-initial-paint-2026-10-23.md)已接入增强版主窗口和效果编辑器，保留原始配置。增强版核心 1,861 项、接入 116 项，原始配置核心 27 项、接入 116 项通过；三个旧行为反例成立，恢复后复验通过。关闭、销毁及重开回调按代次清理；真实弹出菜单像素和平台验收仍待完成。

[UI 只读目录首批生产接入](../records/abi-ui-catalog-2026-10-22.md)已提供 `mms.ui.catalog` 1.0 和同一 C 表的 C++17 包装。原注册树、已物化主菜单及明确登记控件沿用原句柄，不改变旧 UI 布局及刷新权限。两配置后端各 20,747 项、真实隐藏 MMS 宿主 28,195 项及相邻 ABI／刷新回归通过。完整目录、全部业务命令、时间轴及状态栏挂载仍未完成。

[显式依赖刷新](../records/abi-ui-dependencies-2026-10-21.md)已接入原 UI 句柄、队列和票据，支持同客户端 DAG、拓扑阶段、后台请求、混合菜单延后及生命周期失效。显式 DATA binding 随后接入[SELF 自动订阅](../records/abi-refresh-subscription-2026-10-22.md)及[范围订阅 1.1](../records/abi-scoped-subscription-2026-10-22.md)，原属性与共同历史也已通过[属性范围 1.1](../records/abi-scoped-property-2026-10-22.md)接入相同子树或显式图；通用事件自动传播仍待实现。[插帧几何与写入边界](../records/abi-curve-insertion-geometry-2026-10-22.md)已补齐，两套最新曲线全集各 36,281 项通过；此前堆故障及未解释超时仍未归因，不能标记整体稳定。

此前 INPUT、刷新服务、属性事务及轮廓颜色专项通过，对应 ABI 程序的原名和中文改名产品检查通过。随后完整与原始兼容配置的完整 ABI 契约各通过 15,399 项，未修改菜单代码或干预测试输入；早期菜单自动选择超时仍可间歇复现，尚未归因，不能标记为已修复。两类证据见[菜单调查](../records/abi-menu-selection-investigation-2026-10-21.md)。

[属性事务暂存](../records/abi-property-stage-2026-10-20.md)已接入受控编辑宿主，使用原 `mms.ui.stageProperty`、插件 owner 和属性记录。连续暂存可以共用一个 participant；失败精确取消事务，替换注册、序列化器及工程修订变化会使候选失效。五类参与者回调具有统一只读 UI 边界。随后接入[声明式 INPUT](../records/abi-declarative-input-2026-10-20.md)及[默认属性 DATA](../records/abi-property-data-2026-10-20.md)，普通生产编辑服务仍未开放。

[INPUT STATE](../records/abi-input-state-2026-10-21.md)复用原内容提供者、队列及票据，可更新标签、说明和原因，或收紧启用、只读和可见状态。旧 64 字节前缀保持，完整 80 字节扩展结构按能力协商。该阶段真实原生控件、提示回滚和保护页边界专项在两套配置各通过 1,559 项，完整 ABI 契约各通过 16,869 项。随后接入[左右侧栏](../records/abi-side-mounts-2026-10-22.md)，沿用原 INPUT 和属性身份。普通启动仍只读；自动依赖、时间线内部和状态栏挂载未开放。历史菜单自动选择超时仍按原记录保留，未声称修复。

[属性扩展行](../records/abi-property-mount-2026-10-21.md) `mms.properties.main.extensions` 已接入原 BUTTON、GROUP、SEPARATOR 和 INPUT。它与工具栏共用原身份、布局及 DATA、STATE、LAYOUT、REPAINT 队列；空区域不占高度，停靠视口与覆盖区同时避让。跨根移动保留元素 handle，取消草稿并重建视图。双配置挂载专项各 681 项、INPUT STATE 各 1,559 项、SUBTREE 各 1,268 项、完整 ABI 契约各 17,565 项通过。本批未执行产品启动、正式产物及真实 IME、多屏 DPI 验收，普通 `mms.edit` 不因此开放。

[注册子树刷新](../records/abi-subtree-refresh-2026-10-20.md)已加入原刷新 C ABI 和同对象 SDK。支持后台捕获同插件注册子树、整树 DATA→STATE→一次 LAYOUT→REPAINT、完整来源版本集合、阶段结果及拓扑失效。随后补齐[子树局部矩形](../records/abi-subtree-local-rect-2026-10-20.md)，按实际原点和 DPI 裁剪成员区域，几何失效不扩大为全控件刷新。DEPENDENTS 随后按[显式依赖图](../records/abi-ui-dependencies-2026-10-21.md)接入；跨插件树未开放。

工具栏命令溢出已接入现有布局与 NativeUi：`MMS_UI_OVERFLOW_MENU=3` 适用于工具栏扩展区的 BUTTON、GROUP、SEPARATOR，支持 keepTogether 整组折叠。原 HWND、handle 和命令身份保留，菜单状态更新及卸载使用原生命周期规则。**状态：本机已验证。** 完整配置 21／21、原始兼容配置 18／18 组通过，`plugin_abi_contract` 重复 6／6 通过；最终轮证据见 [UI 框架记录](../records/abi-ui-framework-2026-10-19.md)。SDK 范围见[工具栏命令溢出](../../sdk/mms/cpp-ui.md#工具栏命令溢出)。INPUT 及属性扩展行不支持此溢出策略；DOCK 和普通 `mms.edit` 仍未开放。

布局框架的最终构建为完整配置 21／21、原始兼容配置 18／18 组通过；布局拖动稳定边界普通和共同历史绑定模式各 86 次比较，0 失败、0 不完整。用户在 2026-10-20 的 175% 复验中确认窄侧栏“当前”行和滚动条交界已修复；连续滑杆白闪的屏幕表现仍以[UI 框架记录](../records/abi-ui-framework-2026-10-19.md#窄侧栏时间线布局修正2026-10-20)为准。早期局部滑杆缓冲和失败证据保留在[布局候选记录](../records/abi-light-slider-flicker-2026-10-19.md#布局拖动候选与本轮验证)。

最新范围见[布局拖动时的滑杆闪动诊断](../records/abi-light-slider-flicker-2026-10-19.md)。此前完整配置对直接拖动中、隐藏焦点提示且尺寸匹配的六个照明滑杆接入完整原生绘制与单次复制；普通与共同历史绑定宿主的该项缓冲、焦点和故障专项通过。该轮完整配置 21／21 组、原始兼容配置 18／18 组通过，共同历史 345,223 项、ABI 2,552 项、DATA 897 项、LAYOUT 647 项及完整配置产品原名和中文改名启动通过。这些结果不能代替当前布局拖动修复的验收；普通 `mms.edit` 继续关闭。

[按钮内容、模型 HUD 与参数回显](../records/abi-state-model-hud-readout-2026-10-19.md)接入同一 STATE 阶段的文案、说明与禁用原因，新增同对象 C++17 包装；模型骨骼及缩放的 20 类 HUD 操作已迁移。完整配置 19 组、原始兼容配置 17 组通过，共同历史 335,614 项、ABI 2,552 项；实际 PMX／中文改名 PMD 和正式构建启动通过。4,000 骨骼的稳定附件列表回显已消除重复分配；表情文本提交的相邻刻度回跳已修复；灯光／视角滑杆残余肉眼闪动仍单独待确认，普通 `mms.edit` 仍关闭。

[SELF DATA 刷新](../records/abi-data-refresh-2026-10-19.md)接入原刷新队列、不可变来源、完整显示候选和租约；C++17 SDK 包装同一对象。模块 666 项、真实 DLL 与 SDK 897 项及既有刷新 8,403 项通过。保留布局的 SELF LAYOUT 已在[后续批次](../records/abi-layout-follow-slider-2026-10-19.md)接入；普通编辑 ABI、依赖订阅及更广范围仍未开放。

[保留布局、附件 HUD、同模型跟随及滑杆覆盖](../records/abi-layout-follow-slider-2026-10-19.md)补齐本批范围：实际 NativeUi、双真实 DLL 及普通／共同历史真实 MMS 的 LAYOUT 入口通过。附件 HUD 8,144 项、同模型跟随 2,376 项、相机 HUD 7,001 项通过，包含同步取消与旧释放消息保护。最终完整配置 19 组、原始兼容配置 17 组通过，共同历史 293,813 项；真实 PMX 原名／PMD 中文改名宿主及完整程序原名／改名启动通过。方向滑杆交叉覆盖已修复，两模式真实拖动的相邻覆盖均为 0；RGB 和视角残余肉眼闪动未声明验收。模型 HUD 已后续接入，普通 `mms.edit` 仍关闭。

[参数滑杆重复刷新](../records/abi-slider-refresh-2026-10-19.md)已减少灯光、方向、视角和 Morph 的同值位置及文本回写。最终专项 7,318 项、ABI 1,804 项、真实 PMX/PMD 宿主和两种配置构建通过；原生数值与历史语义保持。连续拖动的视觉闪动仍待用户复验，不能以消息计数代替。

[按钮 STATE 焦点](../records/abi-refresh-next-2026-10-18.md)补齐禁用与原生回调的安全转移，独立桌面刷新 7,961 项通过；SELF DATA 和保留布局的 SELF LAYOUT 已由后续批次实现。当前范围以[本批记录](../records/abi-layout-follow-slider-2026-10-19.md)为准，旧记录保留当时结果。

[已挂载 PANEL 的 STATE](../records/abi-panel-state-2026-10-21.md)已复用原内容提供者、刷新票据和 surface 实例，支持页签标签、说明、禁用原因及原命令可用性。显隐与 LAYOUT 组合重排，原窗口及输入值保留；未实例化页签仍返回 NOT_READY。两套配置面板专项各 530 项、完整 ABI 契约各 18,095 项通过。测试继承 Default，显示由夹具控制，不能代替隔离或真实输入验收；自动依赖仍待实现。

[MENU 和 MENU_ITEM 的 STATE](../records/abi-menu-state-2026-10-21.md)随后接入同一队列、内容提供者及 SDK，更新原生菜单标签和原命令可用性。保留菜单身份，跟踪循环期间延后菜单票据；工具栏和 INPUT 仍可刷新。菜单仅支持无几何的 STATE、同插件 SELF/SUBTREE 和 LABEL 内容字段，尚未挂载返回 NOT_READY，菜单提示及自动依赖未开放。专项在两套配置各通过 1,088 项，完整 ABI 契约各通过 19,195 项；正式 release 未更新。

[既有测试问题修复](../records/abi-preexisting-test-fixes-2026-10-24.md)：原始兼容配置的 `runtime_layout_tests` 不再因曲线读数用例崩溃（原始配置跳过该完整配置能力），`sidebar_resize_tests` 目标限定完整配置；原始 runtime_layout exit 0、完整 runtime_layout exit 0、完整 sidebar 隔离运行 40.3 秒通过。

需求复核修复了[后台 UI 任务丢失调度](../records/abi-task-dispatch-2026-10-18.md)：工程准备或只读回调消费唤醒消息后，任务现在延后自动恢复。真实 DLL 的执行、取消、停止和共同历史恢复通过；契约累计 1,775 项，刷新专项 7,761 次断言及两种配置回归通过。独立作业服务仍未实现。
UI-01 模型导入后的底栏布局：普通 Release 从相机切换到模型编辑时同步移动表情、视图和播放控件。通过载入按钮和拖放分别验证 PMX 导入、调整窗口大小、撤销及重做后 14 个子控件的实际横坐标。拖放（本地证据 `build/model-panel-layout-20261124/verified-drop/positions.json`，未随本文发布） · 载入按钮（本地证据 `build/model-panel-layout-20261124/verified-window/positions.json`，未随本文发布）
UI-01 原生模型导入：免清单插件经公共接口排队导入 PMX 后，旧宿主的表情滑块仍在相机面板坐标。修复构建在异步导入完成时同步更新 14 个控件，撤销回到相机布局，重做恢复模型布局。旧版坐标（本地证据 `build/model-panel-layout-20261124/plugin-old/positions.json`，未随本文发布） · 新版坐标（本地证据 `build/model-panel-layout-20261124/plugin-new/positions.json`，未随本文发布）

2026-12-05 更新（ABI-C1，UI-01 / UI-06）：不改动 `sdk/mms/include/mms/` 公共头文件，在 `mms.ui.catalog` 1.0 内部补齐原生观察项的 `commandId`/`propertyId` 语义传递与校验；在 `NativeUiCatalog` 补齐缺失的插值模式按钮（`32940`）及时间轴、底栏、模型、相机、灯光、附件、视口工具条 7 大核心主窗口区域的缺失语义标签与命令/属性关联（全量 170+ 已声明主窗口控件均具非空标签及语义 ID）。同步补齐 `NativeUi::Layout`、`Relayout`、`SelectPanel` 与滚动布局完成后的 `ObserveCatalog()`，确保单一布局所有者在纯 UI 布局后同步更新目录几何版本，不重建元素身份且产生零 `SceneRevision`/`SceneGeneration` 增量。本批实测通过：`ui_catalog_tests`（13 用例 / 20,890 项）、`ui_catalog_sdk_tests`（281 项）、`ui_catalog_c_layout`、非输入私有桌面 `ui_catalog_host_tests`（48,599 项）及 `sidebar_resize_tests --layout-integration-only`（`ordinary` + `bound`，均经系统进程句柄自然退出 `0`），总收据见 verification.json（本地证据 `build/ui01-06-card-c1-20261205/verification.json`，未随本文发布）。剩余项：对话框/浮动窗口/时间轴与 HUD 自绘热点目录、DOCK/跨根换组、通用事件自动传播及前台真机视觉/多倍率 DPI 验收仍待后续批次推进。

2026-12-06 更新（ABI-C2-a，UI-02 / UI-03 零 SDK 改动批次）：严格限定线 C 独占写入域且保持 `sdk/mms/include/mms/` 零改动。`NativeUiCatalog` 补齐原生复选框/单选框 `MMS_UI_CATALOG_CHECKED` 与 `MMS_UI_CATALOG_STATE_CHECKED` 只读观测，并为主窗口已物化菜单（文件/编辑/视图/背景/表情/物理/动捕/帮助）补齐 90+ 项核心 `mms.command.menu.*` 语义关联；`NativeUi` 修复 `DetectCommandStateChanges()` 退役元素残留并在 `ApplyStateContent`/`ApplyMenuState` 成功后直接传播 `MMS_EVENT_COMMAND_STATE_CHANGED`。实测通过：`ui_catalog_tests`（14 用例 / 21,150 项，含 `MMS_LAYOUT_MOVE` 工具栏↔左侧栏↔属性行跨挂载根迁移与命令状态变更传播）、`ui_catalog_sdk_tests`（281 项）、`ui_catalog_c_layout`、非输入私有桌面 `ui_catalog_host_tests`（51,350 项）及 `sidebar_resize_tests --layout-integration-only`（`ordinary` + `bound`，均经系统进程句柄自然退出 `0`），总收据见 verification.json（本地证据 `build/ui02-03-card-c2a-20261206/verification.json`，未随本文发布）。待单线合并窗口推进项（ABI-C2-b）：`MMS_UI_DOCK`/`MMS_LAYOUT_DOCK` 正式开放、`mms.ui.layout.session` 临时跨挂载根换组、通用事件订阅与受预算任务调度公开服务（涉及 `ui_registry.cpp`/`ui_layout_preview.cpp`/`manager.cpp` 及/或 `sdk/mms/include/mms/` 公共头文件并同步全插件编译）。

2026-12-06 更新（ABI-C2-ext，UI-06 / UI-01 零 SDK 改动续批）：在 `NativeUiCatalog` 新增逻辑根 `mms.catalog.windows` 与 `mms.catalog.main.hotspots`（零 SDK 改动、零 `SendMessage`）：通过 `EnumThreadWindows` + `GetDlgItem` 只读识别并枚举已物化浮动视口（`MicWindow`）、录制窗（`RecWindow`）、曲线编辑器（`MikuMikuStudioCurveEditorWindow`）及核心 `#32770` 对话框（设置中心/缓存管理/自动备份设置/备份命名/地面阴影/边缘线/重力等），独立 `Observer` 子类在 `WM_NCDESTROY` 即时退役旧实例、重开分配新 `instanceGeneration`；补齐时间轴 4 项自绘热点（刻度/关键帧网格/轨道列表/侧栏分隔线）与复用 `viewport_tool_layout.hpp` 的视口 HUD 11 项自绘热点（坐标条/旋转 XYZ/位移 XYZ/缩放 等比+XYZ），支持停靠↔浮动视口自动迁移与主窗口缩放同几何版本同步，全程零 `SceneRevision`/`SceneGeneration` 与共同历史增量。实测通过：`ui_catalog_tests`（15 用例 / 21,704 项）、`ui_catalog_sdk_tests`（281 项）、`ui_catalog_c_layout`、非输入私有桌面 `ui_catalog_host_tests`（72,859 项）及 `sidebar_resize_tests --layout-integration-only`（`ordinary` + `bound`，全部自然退出 `0`），总收据见 verification.json（本地证据 `build/ui06-card-c2ext-20261206/verification.json`，未随本文发布）。
