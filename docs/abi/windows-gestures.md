# Windows 触控手势 ABI 设计与实施计划

**ABI-05 / UI-04 / UI-TOUCH-01 · P2 · Windows 10/11 x64 完整档默认启用手势。** 主窗口、曲线编辑器、插件 HUD、独立透明窗和自有面板按各自能力处理触屏、笔和精确触控板输入，确保同一次接触只触发一次业务操作。现有 Win32 界面、DirectX 后端、鼠标操作和 Facade 9.32／9.26 继续保留。Windows 的布局和语言资源独立于[三端小屏设计](../ui/compact-editor.md#触控手势操作)。

[界面功能进度](ui.md) · [剩余需求](remaining.md) · [执行顺序](execution-priorities.md) · [UI 总规范](../PLUGIN_UI_PRESENTATION.md) · [现有输入 SDK](../../sdk/mms/ui-input.md)

## 现有接口和新增范围

| 状态 | 接口或实现 | 约束 |
| --- | --- | --- |
| 已有 | [`mms.ui.input` 1.0](../../sdk/mms/include/mms/ui_input.h) | 主指针区域、按下、移动、抬起、取消、焦点和捕获。当前[路由](../../src/plugins/ui_input.cpp)处理左键、双击和移动。事件、区域、函数表在 x64 下分别为 104、96、72 字节。 |
| 已有 | [`mms.ui.pointer` 1.0](../../sdk/mms/include/mms/ui_pointer.h) | 保留坐标样本和视口锁租约。状态 24 字节，函数表 40 字节。视口锁限制视口交互，不授予触点捕获或编辑权限。 |
| 已有 | [几何](../../sdk/mms/include/mms/ui_geometry.h)、[工作区](../../sdk/mms/include/mms/ui_workspace.h)、[界面壳](../../sdk/mms/include/mms/ui_shell.h) | 复用目标身份和修订。已挂载画布具有独占输入区域。壳的 `onViewportInput` 只接收消息、坐标及修饰键。 |
| 现代完整档 | [`mms.ui.gesture` 1.0](../../sdk/mms/include/mms/ui_gesture.h) | 自有工作区根面板在已注册的区域上绑定手势。 |
| 现代完整档 | [`mms.ui.hud` 1.0](../../sdk/mms/ui-hud.md) | 为渲染器绘制的视口内容、插件自己的独立透明窗和桌宠提供鼠标、笔、触摸和触控板回调。主视口另有只读模型与投影顶点查询。 |
| 现代完整档 | [主窗口](../../src/window/wndproc.cpp)、[视口](../../src/app/viewport_gestures.cpp)、[时间轴](../../src/app/timeline_gestures.hpp) | 复用同一套触点采样、识别、归属与取消逻辑。没有插件绑定时仍可使用原生手势。 |
| 现代完整档 | [原生曲线编辑器](../../src/window/animation_curve_editor.cpp) | 绘图区直接处理触屏与精确触控板的双指平移和捏合，支持触屏单指平移和「平移」工具下的笔拖动。键鼠操作不变，无需安装面板插件。 |

按[宿主 ABI 演进规则](goal.md)只提供完整的 `major=1, minor=0`。面板手势声明 `ui.input` 和 `ui.gesture`。HUD 声明 `ui.input` 和 `ui.hud`，订阅触屏、笔或触控板时再加 `ui.gesture`。未编入时查询返回 `MMS_E_NOT_FOUND`，已编入但缺声明返回 `MMS_E_UNSUPPORTED`。插件须在 UI 线程查询完整表，按区域检查来源和手势能力。可选手势缺失时继续使用现有键鼠入口，必需能力缺失时明确报告。不能用旧表前缀或次版本试探。

## 如何运行正式版

按[现代档 Bullet 构建说明](../../recipes/bullet275-softbody/README.md)使用 `profiles/modern-x64.lock` 和 `build/conan-modern` 准备依赖。现代档预设使用 Windows SDK 10.0.26100.0。在 MMS-ABI 目录执行以下命令。

```powershell
cmake --preset modern-x64
cmake --build --preset modern-x64-release --target MikuMikuStudio
```

打开正式版 `build/modern/Release/MikuMikuStudio.exe`，可直接在主视口和时间轴上使用手势。点击附件操作区或模型表情区的曲线按钮，打开[原生曲线编辑器](../guides/animation-curves.md#移动和缩放视野)。双指导航作用于浮窗的主绘图区，主窗口中的插值小图保持原有操作。

**触屏**　把两指放在同一绘图区内，同向滑动可平移，张开或捏合可围绕两指中点缩放。

**Windows 11 精确触控板**　把光标停在主视口、时间轴网格或曲线编辑器绘图区内，无需按下触控板。两指同向滑动可平移，张开或捏合可缩放。操作中按 Esc 恢复开始前的视图。单指移动、点按和物理按键沿用鼠标行为。

- `modern-x64` 和 `modern-x64-dist` 默认开启 `MMS_ENABLE_UI_GESTURES`。Win7 和 `mmd932` 档不启用。
- [SDK 曲线示例](../../sdk/mms/examples/gesture_panel/README.md)仅用于面板手势回归，随测试目标单独构建。正式版直接提供曲线导航，不部署示例 DLL。
- [Windows 采样](../../src/plugins/ui_gesture_windows.hpp)按设备能力开放单笔或单、双指触摸。笔支持有效压力、成对倾角、侧键和橡皮端。触摸压力按样本有效位读取。未提供接触尺寸或双击。
- 触控板单独检测设备最大接触数、启用状态、平移和缩放设置，按窗口注册。即使触屏只支持单点或只有笔，也可使用触控板双指操作。Windows 10、缺少入口的 Windows 11 和只发滚轮的驱动继续走原有鼠标路径。
- [识别器](../../src/plugins/ui_gesture_recognizer.hpp)对触屏和笔以 6 DIP 为初始移动阈值，长按在抬起时按 500 毫秒判定。触屏双指可组合平移、缩放和扭转。示例只订阅拖动、平移和缩放。触点回放走真实窗口子类，设备采样由测试源提供。
- [路由](../../src/plugins/ui_gesture_input.inc)每个 UI 线程最多受理一条手势。绑定后，自有根窗口接管对应来源的接触流，即使某处没有命中或所有候选都放行，也不把中途消息转回系统合成鼠标。需系统默认行为的区域应使用原生子控件。没有相应来源绑定的初次接触继续交给系统。真实鼠标、滚轮及开始绑定前已经按下的指针不进入手势回调。主视口命中检查跳过 DX12 的场景与背景呈现窗口，仍避开同一位置的按钮等实际控件。触控板按整帧记录两个触点，重复消息只处理一次，丢失捕获时清除这对触点。

**实机验收。** 正式版已在本机 Windows 11 精确触控板上验证主视口与 SDK 示例面板无需按下即可双指平移。原生曲线编辑器的绘图区是独立的输入目标，平移、捏合和 Esc 取消仍待实机复核。

捏合和时间轴导航已有自动回放，实机手感待验收。实体触屏和笔、跨屏 DPI、Win7 触控、两种 Facade 与 MME 同场输入以及发行档的性能和体积仍待验证。

## 已接入的原生操作

| 区域 | 操作 | 结果 |
| --- | --- | --- |
| 视口 | 轻点模型，单指从空白处拖动 | 选择最近的可拾取模型或旋转观察视角。从模型表面开始拖动不会吸附骨骼。 |
| 视口 | 双指同向等距移动 | 只平移画面。手指距离不变时缩放保持 1 倍增量，世界旋转不变。松手保留观察结果，操作中 Esc 回到本次开始前，空闲时 Esc 复位。 |
| 视口 | 双指捏合，可同时移动 | 以两指中心为锚点缩放并跟随平移。观察变换只用于编辑画面，跟随相机期间不应用，不写入相机、关键帧、历史或导出。 |
| 时间轴 | 标尺轻点或拖动，轨道名列竖滑，网格横滑 | 拖动标尺只预览游标，松手定位一次。第二指进入时放弃待定位动作。轨道名列滚动行，网格横移帧范围。 |
| 时间轴 | 双指平移、捏合 | 横向移动可见帧，纵向滚动轨道，捏合围绕中心帧调整列宽。列宽默认 13，范围 11 至 52 个设计像素。标尺、负帧、关键帧、波形和鼠标命中复用同一个列宽。取消恢复仍由当前手势控制的视图。 |
| 曲线编辑器主绘图区 | 触屏单指拖动、触控笔平移、触屏或精确触控板双指平移与捏合 | 横向移动时间范围，纵向移动数值或速度范围。第二指落下时保留当前视野，缩放中心为两指中点或触控板起始光标。笔仅在「平移」工具下接管导航。松手保留视野，按 Esc 恢复整次操作前的视野。导航不写入播放头、关键帧、手柄或撤销历史。 |

[视口 HUD 分发](../../src/plugins/ui_hud_input.inc)先尝试匹配的插件绑定。按下或 BEGIN 放行后再走下一绑定及原生操作。独立透明窗以实际提交帧的 Alpha 筛选起始命中，桌宠恢复走 [overlay 接口](../../sdk/mms/include/mms/ui_overlay.h)。插件只读 [Alt 的同一条射线与网格求交路径](../../src/plugins/model_duplicate.cpp)，可取模型身份、命中三角形、三个顶点索引、重心权重、场景点与法线、距离及各顶点投影。原生吸附另行执行，查询本身不会移动骨骼。GPU 特效独有的变形和贴图透明孔洞由绘制插件判断。

## 手势与编辑的分工

下表为各区域的目标交互。已开放的操作以上面的原生操作表和各服务能力查询为准。长按移键、触控调整曲线手柄及属性、轴柄操作仍待接入。

| Windows 区域 | 默认行为 | 写入边界 |
| --- | --- | --- |
| 编辑视口 | 轻点拾取，空白单指拖动旋转观察视角，双指平移与捏合缩放。 | 默认关闭双指扭转。只有明确进入变换工具并命中轴柄时才预览姿态。观察导航不改工程相机或关键帧。 |
| 播放条、标尺和轨道 | 标尺横拖定位，轨道竖滑滚动，网格横滑平移，双指缩放时间范围。 | 只有定位操作可以改变播放头。长按已选键打开移动命令，下一次按下可移动键才开始编辑。 |
| 曲线和属性 | 触控笔或手指拖命中的控制点，空白拖动和双指缩放改变图表视野。滑条沿轴预览。 | 显示受约束落点。数值输入与步进提供同等操作。笔压与倾角默认不改变任何模型参数。 |
| 分隔条、浮窗、工作区面板 | 分隔条沿法线拖动，窗口由标题栏移动。插件只在自有内容区或明确接管的画布识别手势。 | 原生窗口边框、标题栏、系统菜单、文本输入和原生子控件优先。布局调整不写场景历史。 |
| 精确触控板 | 光标决定目标和缩放锚点，双指平移和捏合可组合。 | 按系统设置识别方向和可用动作。触控板不产生触屏式扭转、拖动、点按或长按手势。 |
| 鼠标和兼容滚轮 | 保留按键、滚轮、横滚及快捷键。 | 不按滚轮步长、频率、Ctrl 键或时间间隔猜测设备。 |

所有触控操作都应提供可点击命令、步进或数值入口。三指和系统边缘手势不分配给工程编辑。Windows 不引入小屏界面库、字体包或其他平台的窗口组件。

## C 函数表

面板及共用的触点事件见 [ui_gesture.h](../../sdk/mms/include/mms/ui_gesture.h)。HUD 的鼠标事件、手势引用与模型查询见 [ui_hud.h](../../sdk/mms/include/mms/ui_hud.h)。沿用 [`MMS_CALL`、`MmsHeader` 和 `MmsSpan`](../../sdk/mms/include/mms/plugin.h) 与 8 字节打包。每个 `h` 填入完整大小、1 和 0，保留字段置零。[SDK 接入说明](../../sdk/mms/ui-input.md#触屏笔和触控板)给出调用顺序。

| 类型 | x64 字节数 | 关键偏移 |
| --- | --- | --- |
| `MmsUiGestureCapsV1` | 32 | `sources` 8，`maxBindings` 24 |
| `MmsUiContactV1` | 80 | `localDip` 24，`pressure` 56 |
| `MmsUiGestureEventV1` | 168 | `geometryRevision` 48，`contacts` 96，`scale` 152 |
| `MmsUiGestureBindingV1` | 40 | `onGesture` 32 |
| `MmsUiGestureApiV1` | 48 | `queryCaps` 16，`cancel` 40 |
| `MmsUiHudHitV1` | 152 | `vertex` 48，`projectedPx` 104 |
| `MmsUiHudEventV1` | 128 | `model` 40，`localDip` 64，`gesture` 120 |
| `MmsUiHudBindingV1` | 56 | `onInput` 48 |
| `MmsUiHudApiV1` | 56 | `bind` 24，`cancel` 40，`pick` 48 |

**已验证。** [C11 布局契约](../../tests/ui_catalog_c_layout.c)和头文件的 C++17 断言覆盖大小与关键偏移。[DLL 查询测试](../../tests/plugins/ui_gesture_service_tests.cpp)覆盖清单预检、缺权限、错版、短表、线程和关闭开关。[面板回放](../../tests/plugins/panel_gesture_checks.inc)覆盖区域所有权、取消、重入、双指重排、混合设备、失焦、销毁和真实示例 DLL。

### 自有面板的绑定与所有权

- `queryCaps` 接受本插件的有效区域句柄和带报头的输出结构。返回该区域实际支持的来源、手势、可选字段、单序列触点上限及本插件绑定上限。硬件、窗口或工作区变化后重新查询。此调用不创建捕获。
- `bind` 复用 `registerRegion` 返回的自有面板区域，`mountCanvas` 区域待开放，校验插件所有者、几何和非空回调。来源和手势必须是可用集合的非空子集。每区域一个绑定，返回非零句柄。要改描述先解绑，不能在回调中替换。失败不改输出或抢占现有绑定。
- `cancel` 只作用于当前插件的绑定和匹配序列。可从本序列的非终态直接回调请求，退出回调后执行。旧序列号不得取消新操作。`unbind` 在回调外执行，先取消活动序列，再释放引用。区域更新、注销、画布释放或插件停用自动撤销附属绑定。重新取得区域后需重新绑定。
- 表调用和通知都在宿主 UI 线程串行执行。禁止递归派发、等待工作线程或回调中修改区域。宿主复制绑定描述，插件保留 `user` 和回调至解绑完成。事件、触点数组及处置指针只在回调期间借用，禁止保留系统输入句柄或跨 DLL 分配内存。
- 缺权限或来源未开放返回 `MMS_E_UNSUPPORTED`，版本不符返回 `MMS_E_VERSION`，短表、非法掩码或空指针返回 `MMS_E_ARGUMENT`。线程错误、重复绑定、过期、重入、暂停及超额分别使用 `MMS_E_THREAD`、`MMS_E_CONFLICT`、`MMS_E_STALE`、`MMS_E_BUSY`、`MMS_E_NOT_READY`、`MMS_E_MEMORY`。跨插件句柄返回 `MMS_E_NOT_FOUND`。

### 触点帧和识别语义

| 字段 | 取值与规则 |
| --- | --- |
| `sources`、`source` | 触屏位 1，触控笔位 2，精确触控板位 4（`MMS_UI_GESTURE_SOURCE_TOUCHPAD`）。事件只有一个来源。真实鼠标、兼容鼠标和滚轮不进这张表。 |
| `gestures`、`gesture` | 轻点 1、双击 2、长按 4、单指拖动 8、双指平移 16、缩放 32、扭转 64。未判定为 0。双指的后三项可以按绑定组合。旋转仅在明确支持的工具启用。 |
| 事件 `phase` | `BEGIN=1`、`UPDATE=2`、`END=3`、`CANCEL=4`。按下时先发待判定的 BEGIN。离散动作只在 END 生效。连续动作在 UPDATE 预览，END 给出最后结果。取消原因沿用 `MMS_UI_CANCEL_*`，其余阶段为零。 |
| `sequenceId`、`frameIndex`、`timeUs` | 序列号在进程内唯一且非零。事件序号从 0 严格递增，时间为宿主单调时钟微秒，允许同刻。与播放帧和操作系统指针编号无关。 |
| `contacts` | `recordVersion=1`，步长为 `sizeof(MmsUiContactV1)`。每批列出同区域仍接触和本批抬起的触点，按接触顺序排列。同一帧不重复投递。同序列的 `contactId` 非零且不复用。触点阶段为按下 1、移动 2、抬起 3、取消 4、静止 5。CANCEL 使用最后有效位置。 |
| `localDip`、`clientPx` | 分别为目标局部 DIP 和承载窗口客户区有符号像素。沿用[几何映射](../../sdk/mms/ui-geometry.md)，按下用左闭右开矩形，捕获后保留界外坐标。不得再次乘应用缩放。HUD 独立窗的客户区坐标不能直接用于主视口查询。 |
| `fields`、`flags` | 字段位 1 为归一化压力 0 至 1，位 2 为成对的 X/Y 倾角，单位度，位 4 为接触宽高，单位 DIP。无效字段清零，以掩码区分缺失和真实零值。标记位 1 表示主触点，2 为笔侧键，4 为橡皮端。确认的掌触不入列。 |
| 变换值 | `centerDip` 为参与识别的触点中心。`translationDip` 相对本阶段起点，`scale` 为距离比，`rotationRad` 为顺时针弧度。静止基准为零位移、比例 1、角度 0。触屏初距不足时先保持单位变换。变换量均须有限，缩放须大于零。 |
| 触控板变换 | 两个触点的 `clientPx`、`localDip` 及 `centerDip` 都定位到初始光标。宿主在开始时通过 `GetCursorPos` 和 `ScreenToClient` 取得目标窗口客户区坐标，整段手势共用此锚点。无法读取光标时回退到指针包坐标。触屏和笔仍按各自的物理触点换算。使用 `translationDip` 和 `scale` 相对于手势起点的累计值。首个双指样本即可有非零位移，宿主按目标窗口 DPI 将其还原为客户区位移。只平移时倍率为 1，不能从两触点的屏幕间距计算缩放。 |

每个输入根窗口同时最多一条受理的手势序列，宿主同时只允许一个编辑草稿。额外接触不能在另一组件启动操作。设备混用、超出上限或无法完整取样时取消受影响的序列，禁止截断触点继续写入。真实鼠标仍按原路处理，并遵守现有编辑互斥。

## 从按下到提交

1. **确定路径。** 系统保留区域、已存在的捕获和宿主分隔条优先。再检查壳遮挡、[视口锁](../../src/plugins/ui_catalog.cpp#L1548)、独占画布和普通区域。普通区域按注册顺序尝试。只允许同一窗口、设备和目标的触点组成手势。接管前执行[宿主输入检查](../../src/plugins/integration.cpp#L2185)，录制、保存、恢复、烘焙或模态状态不得借手势绕过编辑限制。
2. **接受或放行。** BEGIN 的处置初值为 `MMS_UI_INPUT_PASS`。只有直接回调返回 `MMS_OK` 和 `MMS_UI_INPUT_HANDLED` 才取得整段逻辑捕获。PASS 撤销临时请求并试下一普通区域。[独占画布](../../sdk/mms/include/mms/ui_workspace.h#L178)的 PASS 仍消费输入。全部放行时由宿主选定的单一路径处理。手势表和同区域的 `onPointer` 不能对同一次输入各执行一遍。
3. **锁定目标。** 接受后只通知绑定的所有者。按 `region`、目标、实例代次、工程代次、几何修订及业务修订复核。UPDATE 返回 PASS、错误或非法处置时撤销临时状态，不能将半段输入交给下层。触摸轻点等抬起才成立。双击待实现。将来若同时声明双击，第一击抬起后仅在识别器内保留候选并释放系统捕获。超时则结束为轻点，同一目标在系统双击范围内第二次按下则继续同一序列，第二击成立只结束为双击。其他目标按下前先结束或取消旧候选。长按命中后抑制轻点。
4. **切换双指导航。** 第二指加入同一允许导航的区域时，放弃待判定的轻点，以当前画面和两指位置重新建立基准。若已有编辑草稿，先取消本次草稿和手势，等全部抬起后再开始导航。分隔条、浮窗等独占单指操作不吸收其他手指。双指导航在第一指抬起时结束，余指释放只做清理，不生成点击。精确触控板允许保留一根手指再落下另一根。只有新触点加入才可开始下一轮，按整帧重新命中，允许先收到余指更新。旧手势的迟到释放不能取消新手势。
5. **终止。** 已受理的序列只产生一个 END 或 CANCEL。未达到所声明手势的识别条件时以 CANCEL 结束。END 请求的动作在回调成功、释放捕获并复核后才生效。终态回调失败就丢弃请求，不再追加另一个终态。Esc、失焦、捕获转移、隐藏、目标过期、插件停用和系统中断都要清除临时预览，拦截原序列的迟到释放。重入时先标记取消，退出最外层回调后排空，卸载前不得遗留回调。

### 现有编辑服务怎样接入

- **移动键和拖曲线使用单独的编辑路径。** 手势回调可请求打开菜单或切换工具，不直接调用要求真实 DOWN 的编辑 API。选择移键工具后，下一次真实按下由宿主在识别前按工具和命中分流到现有区域的 `onPointer`。一个接触序列只走这一条编辑路径，不能从长按定时器、后台任务或 BEGIN 伪造 DOWN。插件自绘面板若需自行命中手柄，须提前划分不重叠的导航区和编辑区，或在手势结束后的 UI 命令中暂时解绑手势并进入单指编辑模式。退出工具后再绑定。含独占画布的区域禁止叠加编辑区。已选可移动键、可编辑曲线手柄分别复用[时间轴](../../sdk/mms/ui-timeline-edit.md)和[曲线](../../sdk/mms/ui-curve-edit.md)的直接回调权限。
- **主指针编辑适配待实现。** 把受支持的单触点或笔直接转换成内部主指针事件。仅在直接 DOWN 中申请 `capturePointer`、绑定和建草稿。将现有[鼠标捕获检查](../../src/plugins/ui_input.cpp#L933)按来源分开，触控按触点归属及系统取消判断，不能要求 `MK_LBUTTON` 或只靠 `GetCapture()`。不向窗口、Facade 或插件补发鼠标消息。
- **提交与取消。** MOVE 只更新预览。UP 用最终位置重新更新并申请提交。宿主复核成功且实际改变时只记一条共同历史，再通过 `readResult` 确认，移键另读 `readCommittedFrame`。约束后的预览位置不能替代原始曲线请求。第二指打断、固定根键、过期、无变化和失败均不得新增历史。清理时保留手势开始前尚有效的输入草稿。
- **自绘面板。** 滚动或缩放中只用临时绘制变换，冻结业务命中映射。捕获终止后先调用 [`invalidatePanelMapping`](../../src/plugins/ui_panel_input.inc#L76)，再改变行序或比例、重取几何、更新区域和重新绑定。若必须中途发布新几何，先取消旧手势。只读查询、手势捕获和视口锁均不授予编辑权。

插件自有面板与 HUD 的绑定相互独立。主窗口[时间轴标尺、网格、轨道名](../../src/plugins/native_ui_catalog.cpp)由宿主处理手势，插值区、独占画布与完整壳的插件手势接管待实现。独占画布须使用挂载返回的区域绑定，不能重叠注册绕过所有者。

## Windows 消息和旧插件

| 构建 | 消息入口与降级 |
| --- | --- |
| Windows 10/11 x64 完整档 | 触控窗口以 [`WM_POINTERDOWN`](https://learn.microsoft.com/en-us/windows/win32/inputmsg/wm-pointerdown)、UPDATE、UP 和[捕获转移](https://learn.microsoft.com/en-us/windows/win32/inputmsg/wm-pointercapturechanged)为主。通过 [`GetPointerFrameTouchInfo`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getpointerframetouchinfo) 和 [`GetPointerFramePenInfo`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getpointerframepeninfo) 取同一窗口的完整帧，按来源、窗口和帧身份合并。笔的附加信息按 [`POINTER_PEN_INFO`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/ns-winuser-pointer_pen_info) 有效位提供。 |
| 支持精确触控板接口的 Windows 11 | 对主窗、独立 HUD 窗和自有面板逐窗调用 [`RegisterTouchpadCapableWindow`](https://learn.microsoft.com/en-us/windows/win32/input-precisiontouchpad/registertouchpadcapable)，不改变线程内其他窗口。动态解析 [`GetPointerFrameTouchpadInfo`](https://learn.microsoft.com/en-us/windows/win32/input-precisiontouchpad/getpointertouchpadinfo)。按帧去重后，对合并的更新优先通过 `GetPointerFrameTouchpadInfoHistory` 读取最近至多 128 帧，按系统返回的由新到旧顺序一次性交给识别器。接口不可用或读取失败时保留当前帧。将设备坐标交给 [Windows 交互上下文](../../src/plugins/ui_touchpad_context.hpp)。[系统识别器](https://learn.microsoft.com/en-us/windows/win32/input-precisiontouchpad/processpointerframesinteractioncontext2)处理初始跳变、方向和缩放。屏幕位移先按窗口 DPI 虚拟化映射到客户区，再换算为 DIP。 |
| Windows 7 SP1 x64 完整档，触控待实现 | 保持[现有系统宏和 DX9 配置](../../CMakeLists.txt#L47)。独立编译触控适配器，按窗口 [`RegisterTouchWindow`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-registertouchwindow)，用 [`GetTouchInputInfo`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-gettouchinputinfo) 读取批次。[`TOUCHINPUT`](https://learn.microsoft.com/en-us/windows/win32/api/winuser/ns-winuser-touchinput) 坐标先由百分之一物理屏幕像素换算，再映射到目标。屏蔽无法验证的笔字段。不得静态导入 Windows 8 起的指针 API。 |
| 无触控、未启用、能力不可靠或最小档未编入 | 保留系统和现有键鼠路径，不报告可用手势能力，不创建轮询线程或每帧触点缓存。 |

**一条输入只走一个入口。** 在无活动接触时为每个窗口选定指针、触摸或系统默认路径。微软说明[选择性消费部分指针消息会导致未定义行为](https://learn.microsoft.com/en-us/windows/win32/inputmsg/wm-pointerdown)。插件 PASS 只表示放弃宿主内部的处理权。已由应用接管的指针流不能中途转交 `DefWindowProc`。不并行解析同组 `WM_GESTURE`。对 [`WM_TOUCH`](https://learn.microsoft.com/en-us/windows/win32/wintouch/wm-touchdown)，自行处理时即使读取失败也要[关闭句柄](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-closetouchinputhandle)一次，交给默认过程时由其关闭。

**Facade 先于部分主窗逻辑观察输入。** [主窗子类](../../src/plugins/legacy_mmd_plugin.cpp#L899)与[线程消息和鼠标观察](../../src/plugins/legacy_mmd_plugin.cpp#L1194)须和[主窗口](../../src/window/wndproc.cpp#L279)共享同一序列的归属记录。特别检查 [Windows 为触摸生成的兼容鼠标消息](https://learn.microsoft.com/en-us/windows/win32/wintouch/troubleshooting-applications)。只抑制能确认属于已接管触点的重复消息，不按相邻时间或相同位置吞掉真实鼠标。无法可靠区分时，该窗口预先保留系统兼容路径。旧插件已经接手的序列不转交新手势，旧插件拦截终止消息时撤销宿主草稿。9.32 与 9.26 各用独立进程验收，不增加旧版导出、内存布局或随包 DLL。

## 执行顺序与验收门槛

主视口和示例面板双指平移、原生曲线编辑器导航、时间轴导航、HUD 拾取与取消已通过定向回归。现代档依赖的 PMX 2.1 软体回归已通过。

现代档和 Win7 基线关闭手势时，DLL 查询均验证服务缺席。Win7 基线配置拒绝启用新版指针入口，服务测试程序的导入表未出现新版帧读取及每显示器 DPI 转换函数。这些检查运行在开发机上，Win7 机器尚未验收。

面板与应用启动测试使用 Python、pywin32 和[私有桌面文字服务](../../tests/private_text_service.py)，需要创建私有桌面的权限，运行时不切换输入桌面。自动回放使用可控帧，实体设备验收另行记录。

- [应用启动测试 `ui_gesture_host`](../../tests/plugins/run_gesture_candidate.py)在不安装示例插件的临时目录启动正式版，打开原生曲线编辑器，检查绘图区可见、主窗响应和正常关闭。本机支持精确触控板时，还在首次点击前检查主窗和曲线绘图区的注册结果。
- [面板回放 `ui_gesture_panel`](../../tests/run_gesture_panel.py)在独立目录加载示例 DLL，验证工作区面板的手势绑定、显示、重排与卸载。
- [原生曲线编辑器回放 `ui_gesture_editor`](../../tests/ui_gesture_editor_tests.cpp)与主窗回放使用同一测试目标。检查单指转双指、笔工具切换、双指平移、捏合、播放头刷新、Esc 取消、捕获中断和关闭窗口。验证数值与速度曲线导航只改变视野。
- [主窗回放](../../tests/ui_gesture_editor_tests.cpp)在私有桌面启动真实编辑器，加载插件 DLL。用两个前后重叠的姿态网格检查按下身份、查询身份、顶点投影及骨骼位移。HUD 接管 Alt 加右键、滚轮和双指操作，解绑后相同触点交回原生视口。时间轴双指平移两帧时列宽和播放头不动，随后测试捏合取消与标尺定位。测试优先用 WARP 驱动 DX12，验证呈现窗口下的平移会改变投影，捕获中断后仍能重新开始，按钮遮挡时不平移。若 DX12 不可用，改用同类名的窗口检查命中并在日志中注明。
- [触控板识别回放](../../tests/ui_touchpad_context_tests.cpp)使用本机精确触控板设备句柄和内存模拟帧，测试双指同时或错时接触、平移、捏合及抬起。设备或系统接口不可用时报告跳过。主窗口回放先查询实际设备能力，再用固定光标和累计位移检查 HUD、原生视口与时间轴。还将模拟的原始触点送入 Windows 交互上下文，比较单条、同帧双消息和十帧合并时的平移量，检查留指再落下，以及指针包与起始光标命中区域不同的情况。另有 24 次连续短滑检查首帧位移、错时落指和旧触点释放。曲线示例在焦点留在主窗口时检查首次显示和重新显示后的直接滑动。前一笔尚未发布时也可开始下一笔，取消时保留上一笔。
- [视口回放](../../tests/ui_gesture_viewport_tests.cpp)覆盖模型与相机模式各自的透视和正交投影，比较双指平移前后矩阵、顶点投影及导出路径。[时间轴回放](../../tests/ui_gesture_timeline_tests.cpp)验证定位、滚动、缩放、取消与布局失效。
- [HUD 服务回放](../../tests/plugins/editor_hud_checks.inc)检查重叠绑定只采样一次、权限隔离和捕获终止。[透明窗回放](../../tests/plugins/overlay_hud_checks.inc)检查真实分层窗口的透明像素、整体穿透、鼠标、触屏、笔与触控板输入及隐藏和销毁。
- [原生拾取回归](../../tests/plugins/viewport_model_combo_checks.inc)验证主窗口与浮动视口的默认吸附、取消和撤销重做。自定义组合键另用临时目录中的程序副本执行 `--surface-shortcuts`，覆盖 Ctrl 加右键、Shift 加左键和 F8 加左键。该用例会写入副本目录的设置，运行环境必须能回放功能键。

排查实体设备时，可在启动进程前单独指定 `MIKUMIKUSTUDIO_GESTURE_TRACE_FILE`，并保持通用 `MIKUMIKUSTUDIO_TRACE_FILE` 未设置。`GESTURE queue` 记录本线程导航消息的类型、窗口类及来源，不写入坐标、按键内容或窗口标题。`GESTURE hit` 检查光标和命中区域是否一致。`GESTURE pad` 记录首帧接收、窗口拒绝、识别失败和终态，`cancel` 对应 `MMS_UI_CANCEL_*`，0 表示正常结束。默认不开启诊断。

在[正式版构建](#如何运行正式版)完成后，按修改范围选用下列定向测试。另在启用 `MIKUMIKUSTUDIO_BUILD_UI_TESTS` 的开发配置中构建 `camera_follow_tests`，执行 `camera_export_modes` 与 `camera_follow_regressions`。

```powershell
cmake --build build/modern --config Release --target ui_gesture_editor_tests ui_gesture_viewport_tests ui_gesture_timeline_tests ui_gesture_service_tests ui_gesture_recognizer_tests ui_gesture_windows_tests ui_touchpad_context_tests ui_style_canvas_time_tests layout_session_surface_tests ui_catalog_c_layout ui_catalog_sdk_tests ui_catalog_tests mms_plugin_ui_catalog_probe plugin_abi_tests audio_offset_model_duplicate_tests negative_frame_tests
ctest --test-dir build/modern -C Release --output-on-failure -R '^(ui_gesture_.*|audio_offset_model_duplicate|negative_frames|ui_style_canvas_time|ui_catalog_contracts|ui_catalog_c_layout_contract|ui_catalog_sdk_contracts|layout_session_surface|ui_input_state_runtime|plugin_abi_contract)$'
```

| 顺序与状态 | 交付范围 | 放行条件 |
| --- | --- | --- |
| 1 · 已完成接口契约 | ABI-01、UI-04。独立 1.0 表、能力清单、宿主查询、绑定与注销。 | C/C++ 布局一致，真实插件验证短表、错版、无权限、错误线程、错误所有者、重复绑定、过期和重入。按仓库要求同步适配并编译所有受影响插件及契约测试。 |
| 2 · 现代档主窗、面板、HUD 与独立窗已接入 | UI-01、UI-02、UI-04。现代档已支持几何、路由及捕获。Win7 输入适配器待实现。 | 回放单指、双指、先后抬起、同批多点、手掌、笔鼠混用、失焦与迟到释放。每条序列一个所有者和一个终态，空闲不追加工作。 |
| 3 · 原生导航已接入，触控编辑待实现 | EDIT-02、UI-07。验证原生及插件时间轴、曲线、属性、视口与画布接管。 | 真实插件和原生操作结果一致。测试长按后滚动、固定键、拖回原点、受限落点、二指打断、DPI 重排、卸载和壳切换。成功至多一条历史，取消零提交。 |
| 4 · 主视口与示例面板双指平移已实测 | PLAT-01、PLAT-02。补测原生曲线编辑器与时间轴的双指导航。现代 Windows 和 Win7 分开验证触屏、笔、鼠标、触控板及两种 Facade 布局。 | 检查跨屏负坐标、缩放、关闭触控后的键鼠回退、MME 与相机插件、系统导入和资源回收。按[既有性能与体积要求](../development/pipeline-and-platforms.md#windows-合入与打包条件)比较同档基线。 |

正式构建默认启用手势。发布前仍须按同档基线验收，确认存在性能退化或体积增加时暂停发布并修复。手势支持不依赖新渲染后端或通用 UI 库。常规开发只跑受影响模块的定向回归，发布打包按对应版本做完整验收。已开放功能出现误写、重复提交、崩溃或明显性能退步时，按执行计划拆出 P0 修复。
