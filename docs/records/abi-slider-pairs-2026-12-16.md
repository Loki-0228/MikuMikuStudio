# 主窗口数值框与滑块双向同步

12 月 17 日补测非模态窗口。原用例只在滑块属于主窗口时发送主窗口直达消息。[新增复现](../../build/modern/display-pool-01a26bf5/slider-red.log)把地面阴影滑块放到视口上方。没有鼠标捕获时，发给下层主窗口的滚轮通过了原有判断。

[共用命中判断](../../sdk/mms/include/mms/win32_trackbar.hpp)检查同一界面线程中指针实际命中的轨道条，处理子窗口树之外的浮窗。保持原有的子控件、分组框和滚动页查询。使用[非输入桌面](../../build/modern/display-pool-01a26bf5/slider-viewport/report.json)和[原生控件消息](../../build/modern/display-pool-01a26bf5/slider-viewport.log)分别验证 PMX 与 PMD。浮窗中的滑块能阻止下层视口缩放，横纵滚轮都不会切换已聚焦的插值选择框。分离视口使用独立窗口和正式窗口过程，显示和隐藏滑块前后检查同一无遮挡点。初次测试把分离视口的测试点放在底栏高度，隐藏弹窗后仍然被拦截，随后改为在视口空白区先确认能滚动，再显示浮窗。

[复核](../../build/modern/display-pool-01a26bf5/verify.log)包含 224 次滚轮状态检查、28 组捕获中检查、48 次拖动实时读数和 10 次松手位置检查。另有[主窗选择框、物理、烘焙、光追](../../build/modern/display-pool-01a26bf5/settings-popup.log)和 [MMV 形变参数](../../build/modern/display-pool-01a26bf5/mmv-wheel.log)通过。仍需在实体滚轮、跨屏 DPI 和第三方替换面板上验证。

12 月 17 日合入[模型成员数量和 PMX 2.1 表情](abi-morph21-2026-12-17.md)后，在[两个非输入桌面](../../build/modern/morph21-01a26bf5/slider-final/report.json)复测同一 Release 构建。[窗口日志](../../build/modern/morph21-01a26bf5/slider-final.log)和[独立计数](../../build/modern/morph21-01a26bf5/verify.log)验证 PMX、PMD 各 14 个滑块。224 次滚轮均未改值、缩放、添加历史或改变捕获。拖动中 48 次读数检查和 10 次松手位置检查通过。硬件滚轮、跨屏 DPI 和第三方替换面板仍待验证。

## 复现与修复

普通 Release 窗口只挂接运行时共同历史。在视角框中输入 63 后按回车，修改前的[窗口测试](../../tests/plugins/ordinary_slider_pair_checks.inc)观测到输入框为 63，实时视角和滑块仍为 30，历史没有变化。直接调用提交函数会跳过失焦处理，因此旧的单项测试没有覆盖该路径。

- [输入框](../../src/window/ui_edit_commit.cpp)原先在失焦时只识别显式绑定的历史，普通模式会先清除 `EM_GETMODIFY`。数值提交函数检测到没有修改后提前返回。现在失焦和实际提交共用同一历史判断，提交消费标志。[刷新](../../src/window/ui_frame_refresh.cpp)保留正在输入的草稿，避免其他参数更新把文字覆盖。相同入口也用于相机姿态、表情和附件。
- [刻度换算](../../src/window/parameter_readout.hpp)供刷新与[拖动起点](../../src/plugins/native_global_commands.cpp)共用。灯光方向保留能精确往返的百分位，其余沿用截断。自阴影按实际距离四舍五入。修复正负 53 拖至正负 52、阴影 4321 拖至 4320 在松手时误判回到原位的问题。表情拖回原刻度时显示恢复的原值。
- 负帧跳转会先计算零帧，再叠加负帧。视角、灯光、阴影按最后一次求值回显。未改变录制偏好、登记键、原版插件布局或公开 ABI。

## 拖动过程中即时显示

在隔离非输入桌面上显示真实窗口，使用原生轨道条的鼠标按下、连续移动和松开。修复前，视角从 63 变为 42、21 和 1 时，三个位置均已写入新文字，窗口却各有一次待绘区域。灯光方向在 -0.12 时显示 -0.1。见[原始日志](../../build/modern/timeline-hits-01a26bf5/ordinary-slider-pairs-red.log)。

- [公共绘制入口](../../include/mikumikustudio/ui_control_readout.hpp)只处理可见数值控件的待绘区域。视角、自阴影和灯光预览不再遍历整个全局面板。保留投影和灯光设备更新，松手提交历史。数值相同时不重复写入，编辑中的草稿不受影响。
- MMS 灯光方向从一位小数调整为两位，启动、新建、PMM 读取、切帧、悬浮面板和撤销共用格式。PMM 的程序回填清除修改标志。原版配置保留一位小数。地面阴影和重力三轴恢复能够精确往返的百分位刻度。重力回填不再将显示值反写到求值结果。
- 物理帧率、迭代次数、ERP 与 CFM 的滑动更新不再触发输入框反向定位。整数参数仍可由多个刻度显示同一整数。手动输入保留原始精度及允许的范围外值。

本轮验证文件在 `build/modern/timeline-hits-01a26bf5/`。

| 测试 | 验证范围 |
| --- | --- |
| [窗口拖动](../../build/modern/timeline-hits-01a26bf5/ordinary-slider-pairs-live-10.log) | PMX 和 PMD 各测八组主窗口控件。共 128 次双向状态检查、16 次轨道条拖动、48 个中间采样。每个采样写一次、绘一次、无待绘区。每次拖动首个采样预置待绘区，其余靠控件自身失效。另向四个表情滑块和地面阴影发送 30 次拖动通知，全部及时绘制且未回写来源滑块 |
| 其他滑块 | `gravity-07.log` 验证重力三轴、零向量修正、切帧精度。界面缩放 `scale-10.log` 测试预览、中断恢复和确认。操作轴辅助线透明度 `--check-guide-dialog` 验证输入、滑动、取消及保存。光追设置 `path-tests-09.log` 在隐藏窗口核对图层透明度连续三个位置 |
| 增量验证 | `history-*-08.log` 含 14 个数值和历史专项，覆盖模型轮廓线等。`cases-08.log` 中 11 项通过，包含视口渲染比例、物理设置、播放时序、负帧、PMM 重载和兼容场景。另见 `history-protect-09.log` |

数值框可见性、文字、窗口绘制消息与待绘区用于判断即时刷新。未测试用户桌面的合成延迟、物理鼠标、跨屏 DPI 或第三方替换面板。

## 滚轮与滑块分离

MMS 的参数滑块保留点击、拖动与键盘调节。滚轮不能改变参数、抢走捕获或新增历史。原版配置保持既有处理方式。这里记录 MMS 的输入规则，没有把它列作原版插件行为。

- [主窗口轨道条](../../src/window/ui_notify.cpp)在系统处理纵向或横向滚轮前拦截消息。若只是焦点留在滑块上，指针已回到主窗口的时间轴或视口区域，纵向滚轮按原屏幕坐标交给主窗口一次。捕获中不转交。[主窗口](../../src/window/wndproc.cpp)和焦点滑块共用当前客户区与底栏边界判断。滑块、数值框、底栏间隙和客户区外的有坐标滚轮均不能触发视口或时间轴。保留无坐标合成消息的原有路由。
- [对话框轨道条](../../include/mikumikustudio/trackbar_wheel.hpp)按控件安装，销毁时解除。物理参数的父窗口有垂直滚动条且当前没有捕获时才转交纵向滚轮。其他设置面板不转交。描边手势控制器不再从滚轮开始编辑。内置路径追踪插件在自己的[设置窗口](../../src/plugins/path_tracing/settings_dialog.hpp)处理滚轮。
- [表情选择](../../src/window/command_dispatch.cpp)、前后切换、行点击、模型切换、跳帧、面板和历史回填共用百分位规则。0.53 保留第 53 格，0.539 显示四位小数且保留第 53 格。拖动时记录模型槽、键池身份、表情、场景代次、帧和最后一次预览值。目标变化时只撤回仍属于本手势的预览，保留其他操作的新值，忽略旧拖动的结束通知。
- 通过 `mms.ui.catalog` 复核名称、操作和绑定属性。眉、眼、口和其他表情按逻辑通道区分。前后按钮切换表情目标，六对面板按钮折叠或展开面板。20 处错误的观察命令名已改正。原生控件 ID、登记属性、关键帧导航 532 和 533、公开函数表保持不变。目录描述本身不授予操作权限。

本轮日志位于 [timeline-rows-01a26bf5](../../build/modern/timeline-rows-01a26bf5/)。

| 范围 | 验证 |
| --- | --- |
| 修复前 | `ordinary-slider-pairs-red-wheel.log` 在视角输入 63 后第一轮滚轮失败，`history-model-outline-ui-red-wheel.log` 复现描边误调。`red-morph.log` 有三处 0.53 刻度失败，`history-morph-slider-red-drag.log` 复现换目标后提交到另一表情 |
| 普通主窗口 | [实际控件测试](../../tests/plugins/ordinary_slider_pair_checks.inc)和 [最终日志](../../build/modern/timeline-rows-01a26bf5/ordinary-slider-pairs-10.log)覆盖 PMX 和 PMD 两个非输入桌面。13 个主窗口滑块加地面阴影，54 组滚轮检查含 26 组捕获中检查。每组含正负整格、连续两个半格和横向滚轮。两次焦点保留用例分别拦截并计数发往时间轴和视口的消息。48 次原生滑动中间读数、30 次附加拖动通知、10 次表情或地面阴影原生拖动中的绘制与松手检查通过 |
| 对话框 | `dialogs-09.log` 中重力、描边、辅助线、界面缩放与物理设置通过。物理设置包含父滚动条动态出现、消失与捕获。视口渲染比例在非输入桌面创建 D3D 设备失败，在项目配置的隐藏窗口 CTest 中 519 项通过，见 `cases-09.log`。内置插件和设置测试增量构建通过，见 `build-path-wheel.log`、`path-wheel.log` |
| 表情、历史与目录 | `pmx-09.log` 中 244 项通过。`history-*-09.log` 中表情滑块 15072 项、表情输入 804 项、通用回显 20820 项、描边 4847 项通过。换目标时覆盖同槽、换槽、无选择、再次移动、外部更新与换帧，之后重新拖动可正常撤销。普通 DLL 的目录与权限测试见 `ui-09/summary.json` |

## 拖动时滚轮直达父窗口

[物理面板用例](../../tests/physics_tuning_tests.cpp)先复现滑块捕获中滚轮直达父窗仍移动整块面板，见[修复前日志](../../build/modern/ordered-marquee-01a26bf5/dialogs-red.log)。[主窗口](../../src/window/ui_notify.cpp)与[物理设置](../../src/window/physics_dialog_layout.hpp)按直接子轨道条的捕获状态过滤滚轮。主窗口修复前的视口缩放检查就已通过，新增覆盖时间轴路由和音量捕获。其他控件的捕获不受此父窗口过滤影响。

- [PMX、PMD 主窗口和地面阴影](../../build/modern/ordered-marquee-01a26bf5/sliders-05.log)共 56 组、224 次滚轮断言，包含 28 组捕获。主窗 13 个滑块分别在捕获中移出到时间轴与视口，均保持读数、刻度、视距、列表位置、历史和捕获。仅保留焦点时仍按指针位置转交一次。
- [对话框](../../build/modern/ordered-marquee-01a26bf5/dialogs-06.log)包含重力、描边、辅助线、界面缩放与物理面板。物理设置 1239 项通过，四类参数都验证了滚轮直达、释放捕获和滚动条消失。[视口渲染比例](../../build/modern/ordered-marquee-01a26bf5/render-06.log)通过 519 项。表情滑块与通用读数历史分别通过 15039、20787 项。

### 指针移出物理面板

焦点滑块可能在鼠标离开后继续收到纵向滚轮。[新增用例](../../tests/physics_tuning_tests.cpp)把指针设在对话框右边界，先发给滑块，再直接发给父窗。修复前[第一条断言失败](../../build/modern/timeline-boundary-01a26bf5/wheel-red.log)。播放设置和物理烘焙共用的[滚动处理](../../src/window/physics_dialog_layout.hpp)现在按消息中的有符号屏幕坐标检查窗口范围，包括原生滚动条。窗外不滚动，捕获中轨道保持不动，释放后窗内仍按原步长滚动。原版配置不变。

增量构建 Release 后，[物理设置 1259 项](../../build/modern/timeline-boundary-01a26bf5/wheel-fixed.log)通过。[PMX、PMD 实际控件复测](../../build/modern/timeline-boundary-01a26bf5/ordinary-wheel-final.log)共 56 组、224 次滚轮检查通过，含 28 组捕获中检查。[重力、描边、辅助线、界面缩放及物理面板](../../build/modern/timeline-boundary-01a26bf5/wheel-dialogs-final.log)复测通过。[视口渲染比例](../../build/modern/timeline-boundary-01a26bf5/wheel-render-final.log)在项目配置的隐藏窗口中 519 项通过。以上为窗口消息测试，未验证实体鼠标及多显示器环境。

使用 Win32 控件消息和真实窗口捕获验证，未测物理触控板驱动、跨屏 DPI 和第三方自有窗口。

## 扩展面板和 MMV 形变参数

- [工作区和挂载点](../../src/plugins/native_ui.cpp)按消息携带的有符号屏幕点判断滚轮是否在本容器内。指针移出或子控件正处于捕获时保持滚动位置。没有产生位移的滚轮跳过布局和目录刷新。原生滚动条命令仍可用。
- [侧栏](../../tests/plugins/side_mount_checks.inc)与[工作区](../../tests/plugins/panel_state_refresh_checks.inc)先用滚动条下移，依次测试右边界、子控件捕获、释放后在窗内滚动。[改动前](../../build/modern/timeline-groups-01a26bf5/wheel-red.log)两例都在第一条边界检查失败，[改动后](../../build/modern/timeline-groups-01a26bf5/wheel.log)两例通过。
- [MMV 的六个形变参数滑块](../../../MMV/src/mmv/deformer_window.cpp)各自拦截纵横滚轮，销毁时解除子类。插件自有控件由插件负责。未在宿主遍历或接管其他插件的窗口。[实际控件用例](../../../MMV/tests/deformer_window_tests.cpp)在非输入桌面测试焦点和拖动中两种状态，纵横双向及连续半格共 96 次消息。改动前首次滚轮改变数值，改动后位置、值、变更回调数和捕获均保持，方向键和指针拖动可用。见[复现](../../../MMV/build/wheel-test-red.log)和[复测](../../../MMV/build/wheel-test-fixed.log)。

## 更新模型轨道后的回归

使用[增量重编的主窗口测试](../../build/modern/timeline-classic-01a26bf5/build-wheel-current.log)在两个独立非输入桌面运行 [PMX、PMD 用例](../../build/modern/timeline-classic-01a26bf5/slider-pairs-current/report.json)。[控件日志](../../build/modern/timeline-classic-01a26bf5/wheel-current.log)中，13 个主窗口滑块及地面阴影共 56 组、224 次滚轮检查通过，含 28 组捕获中检查。仅保留焦点时，移至时间轴与视口的滚轮分别转交一次。10 次拖动中插入滚轮后，松手仍采用最后一次指针读数。

## 首轮双向同步验证（改动显示精度前）

本次日志位于 `build/modern/target-bone-handle-01a26bf5/`。窗口用例使用两个独立桌面的普通 PMX 和 PMD 宿主，未启用测试用历史绑定。可用 `tests/plugins/run_edit_history_probe.py` 传入 `sidebar_resize_tests.exe`、`manager_edit_probe.dll`、新输出目录、`--ordinary-slider-pairs-only --private-desktop` 复测。

| 检查 | 结果 |
| --- | --- |
| 修复前 | `ordinary-slider-pairs-baseline.log` 记录视角 30、30、63 不一致。初次链接因 D 盘空间不足而失败，复现程序单次关闭测试调试符号。后续正式构建和测试已恢复常规 Release 配置 |
| 真实控件 | `ordinary-slider-pairs-03.log` 两模型共 128 次数值、位置和历史核对。八组控件各自测试输入、回车或切焦、拖动、松手、撤销、重做、重新输入、拒绝空值和刷新时保留未完成的输入。另以原生鼠标消息触发 16 次真实轨道控件捕获与拖动，预览不计历史，松手各一笔 |
| 跳帧与历史 | 同一测试跳至 -6 帧，检查视角 63、红色 137、灯光方向 -0.7、阴影 4321。切到仅记录显式命令的模式后，输入视角 74，两端更新且不增加撤销 |
| 原生数值 | `history-slider-readout-01.log` 20590 项通过。`history-*-01.log`、`history-*-02.log` 含各项滑动及数值测试。修复前独立表情和附件夹具依赖用户开启调整记录，现在显式设置测试模式。旧读回测试将移动等同于提交，现在分别检查单次定位、拖动预览、松手及回原位 |
| 构建及刷新 | `slider-01.log`、`slider-02.log`、`slider-03.log` 及 `slider-extra.log` 为增量构建。`slider-refresh-02.log` 的刷新链、去重、负帧与相机跟随 4/4 通过。保留既有共享中间目录和测试类型转换警告 |

补充回归中，主窗直接收到视角参数区上边界的滚轮时，[修复前](../../build/modern/member-selection-01a26bf5/wheel-red.log)的首项断言失败。[修复后](../../build/modern/member-selection-01a26bf5/wheel-05.log) PMX 与 PMD 共 224 次滑块检查和 12 次底栏边界及数值框检查通过。直接发送给父窗口与发送给焦点滑块两条路径都检查了场景值、历史、焦点或捕获以及滚动位置。

## 浮动视口与主窗口同时存在时

焦点留在浮窗时，纵向滚轮可能直接发往浮窗。原先浮窗先进入视口手势与后备缩放，未核对消息里的屏幕坐标。[浮窗过程](../../src/window/mic_window.cpp)现在先与主窗共用[滚轮过滤](../../src/window/ui_notify.cpp)。两个窗口都检查主窗口滑块捕获。浮窗按自身客户区处理有坐标的消息，不套用主窗口底栏布局。保留原版编译配置和无位置合成消息。窗口右侧和底部边界不属于客户区。

[普通进程测试](../../tests/plugins/ordinary_slider_pair_checks.inc)在非输入桌面创建隐藏测试窗，挂接正式 `MicWndProc`，向其发送滚轮。主窗口滑块中心、浮窗右边界和主窗捕获期间均未改动相机、历史和捕获。释放捕获后，浮窗最后一个客户区像素和无坐标消息分别缩放一次，各用一步撤销恢复。PMX 和 PMD 均通过。全程还核对了 224 次滑块滚轮、12 次底栏边界或数值框、128 次输入与拖动读回。见[结果](../../build/modern/bone-marks-01a26bf5/wheel-float01/report.json)、[断言日志](../../build/modern/bone-marks-01a26bf5/wheel-float01.log)和[原生历史检查](../../build/modern/bone-marks-01a26bf5/native-01.log)。尚未验证真实双屏遮挡、跨屏 DPI 和硬件滚轮路由。

这里验证控件消息、场景数值、位置和历史。没有人工检查前台物理鼠标、输入法和跨屏显示。

## 同一 Release 核心复测

合入[局部骨骼姿态](abi-local-pose-2026-12-16.md)后，[重新链接窗口夹具](../../build/modern/local-pose-01a26bf5/build-wheel-final03.log)。[PMX 与 PMD 两个非输入桌面进程](../../build/modern/local-pose-01a26bf5/slider-pairs-final03/report.json)均返回 0。[断言日志](../../build/modern/local-pose-01a26bf5/slider-pairs-final03.log)包含 224 次滑块滚轮、12 次底栏边界或数值框、10 次拖动中滚轮及 2 次焦点仍在滑块而指针回到时间轴的检查。浮动视口没有因主窗口滑块上方的滚轮误缩放。[原生滑块读数与数值兼容检查](../../build/modern/local-pose-01a26bf5/slider-readout-retry.log)通过 20787 项。

## 嵌套滑块与拖动中的表情选择

[窗口测试](../../tests/plugins/ordinary_slider_pair_checks.inc)在视口上方增加一层容器和一个可见的原生轨道条。修复前，[滚轮检查失败](../../build/modern/pose-takeover-01a26bf5/slider-wheel-red.log)。[主窗与浮窗](../../src/window/ui_notify.cpp)现在只沿当前命中的可见子窗口逐层检查。[捕获判断](../../include/mikumikustudio/trackbar_wheel.hpp)覆盖后代控件。未改动插件自有窗口过程，也不遍历整个控件目录。

[表情测试](../../tests/morph_curve_host_ui_tests.cpp)在四行分别捕获滑块。原先按钮和主窗口把输入转给表情选择框，[8 次检查失败](../../build/modern/pose-takeover-01a26bf5/wheel-red-retry.log)。仅拦截转发时，[直接送达选择框的 4 次检查仍失败](../../build/modern/pose-takeover-01a26bf5/direct-red-retry.log)。现在[四个原生选择框](../../src/window/animation_curve_host_ui.cpp)在滑块捕获期间忽略滚轮，重建后恢复绑定，销毁时解除。松开后原有滚轮切换保留。

- [Release 增量构建](../../build/modern/pose-takeover-01a26bf5/build-wheel02.log)完成。[表情滚轮单项](../../build/modern/pose-takeover-01a26bf5/wheel02-retry.log)通过 73 项，覆盖直达、两条转发路径、重建、通知次数和焦点。
- [PMX 与 PMD](../../build/modern/pose-takeover-01a26bf5/slider-wheel02/report.json)在隔离非输入桌面均通过。[日志](../../build/modern/pose-takeover-01a26bf5/slider-wheel02.log)含 224 次滚轮、12 次底栏边界与数值框、10 次拖动中滚轮和 2 次焦点滑块转发检查。两次运行均核对嵌套命中、相邻空白、捕获时两个视口、隐藏后恢复。
- 共用捕获条件的[物理设置](../../build/modern/pose-takeover-01a26bf5/physics-wheel01-retry.log)通过 1259 项。尚未验证硬件滚轮、跨屏 DPI 和真实第三方替换面板。

## 12 月 17 日增量复核

[重新链接滑块与面板相关测试](../../build/modern/bone-key-guard-01a26bf5/build-slider-key03.log)后，[PMX、PMD 两个隔离进程](../../build/modern/bone-key-guard-01a26bf5/slider-key03/report.json)均通过。[窗口日志](../../build/modern/bone-key-guard-01a26bf5/slider-key03.log)记录 56 组共 224 次滑块滚轮断言，其中 10 次真实滑块拖动序列在松手时核对最后一次指针输入。消息在非输入桌面合成。另有[表情滚轮 73 项](../../build/modern/bone-key-guard-01a26bf5/wheel-retry.log)、[物理设置 1259 项](../../build/modern/bone-key-guard-01a26bf5/physics-wheel-retry.log)和[滑块数值 20787 项](../../build/modern/bone-key-guard-01a26bf5/slider-readout-retry.log)通过。硬件滚轮与跨屏 DPI 仍待人工核验。

2026-12-17 变更键池命令后，再次[增量链接侧栏宿主](../../build/modern/key-delta-01a26bf5/build-slider04.log)。[两个隔离进程](../../build/modern/key-delta-01a26bf5/slider-keys04/report.json)退出码均为 0。[运行记录](../../build/modern/key-delta-01a26bf5/slider-keys04.log)含 14 个控件的 56 组、224 次滚轮检查，以及 10 次拖动释放值检查。

## 保持选择框焦点与拖动设置弹窗

- 指针在轨道条中间，滚轮却直达表情选择框时，原生选择框会切换目标，再把另一表情的权重填回滑块。[修复前](../../build/modern/bone-edit-flags-01a26bf5/wheel-before-retry.log)四个通道含一个重建控件均可复现，计入后续选择和通知断言共 20 项失败。选择框和视口现共用按可见子窗逐层命中的逻辑。只在命中轨道条或滑块正捕获输入时拦截这类转发，仍可在曲线按钮和选择框上滚动。[修复后](../../build/modern/bone-edit-flags-01a26bf5/wheel-flags03-retry.log)81 项通过。
- 非模态设置弹窗归主窗所有，但不在其子窗口树内。实际拖动地面阴影滑块时，[修复前](../../build/modern/bone-edit-flags-01a26bf5/slider-popup-before.log)发往视口或时间轴的主窗滚轮保护失败。现在按当前线程的捕获目标核对轨道条类及其根所有者。另用所属弹窗测试浮动视口，松开后原有缩放仍可撤销。
- [增量构建](../../build/modern/bone-edit-flags-01a26bf5/build-wheel-flags03.log)后，[PMX、PMD 两个进程](../../build/modern/bone-edit-flags-01a26bf5/slider-flags03/report.json)各测 14 个滑块。[实际窗口记录](../../build/modern/bone-edit-flags-01a26bf5/slider-flags03.log)包括 56 组、224 次滚轮断言、28 组捕获时的主窗检查和 10 次拖动最终值检查。[物理面板](../../build/modern/bone-edit-flags-01a26bf5/physics-flags03-retry.log)通过 1259 项。均为非输入桌面的合成消息，真实硬件和跨屏 DPI 未测。

### 2026-12-17 主模型选择框获得焦点

[原先的 89 项检查中有 4 项失败](../../build/modern/morph-write-01a26bf5/wheel-baseline.log)。焦点在模型选择框时，把滚轮消息直接送达该框，屏幕坐标落在表情滑块上或滑块正被捕获，都会切换模型。初建与重建后均复现。单独拦截滑块自身收到的消息无法覆盖此路径。

[主窗面板](../../src/window/animation_curve_host_ui.cpp)在创建和重建时为原生模型、插值、登记、IK、附件及四个表情选择框绑定相同检查，控件销毁时解除。仅在指针命中滑块或滑块正在捕获时拦截。主模型及表情选择框均保留正常滚轮切换。[定向复测](../../build/modern/morph-write-01a26bf5/wheel-final.log)通过 89 项，含选择项、通知、焦点、捕获和释放后的正向检查。

[扩展用例](../../tests/morph_curve_host_ui_tests.cpp)逐个将焦点放在 9 个面板选择框上，覆盖模型、插值、登记范围、IK、登记模型和骨骼、附件及其父模型和骨骼。每项都测初建与重建、悬停时横纵滚轮、拖动捕获时的滚轮和松开后一次有效切换。重建的插值框复用真实通道列表。连同四行表情选择框和启动按钮，[最终结果为 189 项通过](../../build/modern/morph-write-01a26bf5/wheel-selectors-all.log)。

[PMX 和 PMD 隔离进程](../../build/modern/morph-write-01a26bf5/slider-final/report.json)均返回 0。[两份窗口日志的汇总](../../build/modern/morph-write-01a26bf5/slider-final.log)覆盖 14 个控件的 224 次滚轮防误触、10 次拖动松手以及数值输入。以上为实际 Win32 控件上的合成消息，未测实体设备、跨屏或替换面板。

### 2026-12-17 设置窗口与混合参数行

焦点停留在选择框时，系统可将滚轮直接交给选择框，即使指针已移至滑块或滑块正在捕获。单独拦截轨道条会漏掉这种输入。[物理设置](../../build/modern/key-pool-lifetime-01a26bf5/engine-before-retry.log)在四次对话框中共出现 16 处失败。[路径追踪](../../build/modern/key-pool-lifetime-01a26bf5/pt-before-retry.log)错误地排入图层预览，[MMV 形变器](../../build/modern/key-pool-lifetime-01a26bf5/mmv-before.log)的枚举参数也发生变化。

[Win32 控件辅助头](../../sdk/mms/include/mms/win32_trackbar.hpp)用于调用方自己的控件，不改宿主 ABI 表。主窗、物理设置和高级烘焙、路径追踪、MMV 形变器共用相同规则。选择框收到滚轮时先查滑块捕获，再检查屏幕坐标对应的可见子窗口。只有分组框和页签作为装饰框时才向后检查同级命中，隐藏页的滑块不参与。普通控件会遮挡其后的滑块。捕获期间禁止滚动滑轨。无捕获时，显式启用父窗转交且父窗有垂直滚动条的面板可以接收一次纵向消息。其余位置沿用选择框原有行为。销毁控件时解除绑定。

[仅检查首个子窗口时的物理结果](../../build/modern/key-pool-lifetime-01a26bf5/engine-guard2-retry.log)显示拖动中已拦截，悬停仍有 8 处失败。识别装饰框后，[物理引擎与重建后的动态枚举](../../build/modern/key-pool-lifetime-01a26bf5/engine-final-retry.log)全部通过。[物理参数](../../build/modern/key-pool-lifetime-01a26bf5/tuning-final-retry.log)通过 1263 项，含持有焦点的选择框在释放捕获后只向可滚动页面传一次纵向滚轮。[烘焙对话框](../../build/modern/key-pool-lifetime-01a26bf5/bake-checked-retry.log)原有事务和本地化测试通过，尚未单独复现高级页第三方引擎枚举混排。

[图层混合模式和不透明度](../../build/modern/key-pool-lifetime-01a26bf5/pt-final-retry.log)、[MMV 枚举及六个参数滑块](../../build/modern/key-pool-lifetime-01a26bf5/mmv-final.log)分别覆盖悬停与捕获、横纵两个方向及正负滚轮，松手后在选择框上仍能正常调整。[主窗选择框](../../build/modern/key-pool-lifetime-01a26bf5/main-final-retry.log)通过 189 项。[PMX 和 PMD 两个进程](../../build/modern/key-pool-lifetime-01a26bf5/slider-checked/report.json)各测 14 个控件，[窗口日志](../../build/modern/key-pool-lifetime-01a26bf5/slider-checked.log)共计 224 次防误触和 10 次拖动释放检查。均为非输入桌面上的真实控件和合成消息。实体滚轮、跨屏 DPI 和替换面板仍待验证。

## 2026 年 12 月 17 日重新链接后复测

[PMX 与 PMD 的普通窗口测试](../../build/modern/legacy-display-01a26bf5/slider-final/report.json)各覆盖 14 个控件。[两组日志](../../build/modern/legacy-display-01a26bf5/slider-final.log)含 224 次防误触、10 次拖动松手和 12 次底栏边界检查。焦点留在滑块时，回到时间轴和视口的滚轮分别只转发一次。浮窗滑块挡住视口时禁止误缩放，隐藏后恢复。主窗[选择框和启动按钮的 189 项复测](../../build/modern/legacy-display-01a26bf5/main-final-retry.log)通过。测试使用非输入桌面上的真实控件和合成消息，未使用实体滚轮或跨屏设备。

## 2026 年 12 月 17 日跨面板滚轮与滑块通知

在同一宿主的两个面板间拖动滑块，鼠标离开滑块后，滚轮仍可能被系统交给保有键盘焦点的选择框。原检查仅识别焦点面板自己的子控件及直属弹窗。[物理参数页](../../build/modern/slider-routing-01a26bf5/tuning-before-retry.log)和 [MMV 形变器](../../build/modern/slider-routing-01a26bf5/mmv-red2.log)均复现了选项误切。[PhysX 管理窗口](../../build/modern/slider-routing-01a26bf5/physx-before.log)还会在指针悬停于另一个窗口的滑块时误改当前布料选项。

[共用 Win32 辅助头](../../sdk/mms/include/mms/win32_trackbar.hpp)沿窗口所有权链确认滑块和面板是否属于同一宿主，覆盖带标题栏的独立工具窗口。捕获期间已绑定的选择框不切换。没有捕获时，先按屏幕坐标检查当前线程的实际命中。面板可接收本页参数滑块转交的纵向滚轮，其他面板的可见滑块盖住该点时，下层面板保持原位。独立宿主之间不共享捕获保护。插件只需绑定自己创建的控件，详见 [SDK 说明](../../sdk/mms/README.md)。

另一个误触来自轨道条与窗口滚动条共用的通知码。[左右侧栏](../../build/modern/slider-routing-01a26bf5/side-before-retry.log)和[工作区](../../build/modern/slider-routing-01a26bf5/panel-before-retry.log)最先在收到子控件的竖向通知时失败。区分非空控件句柄后，又复现了浮窗滑块遮挡时[下方侧栏](../../build/modern/slider-routing-01a26bf5/side-obscured-retry.log)与[工作区](../../build/modern/slider-routing-01a26bf5/panel-obscured-retry.log)滚动。现已同时检查消息来源和遮挡。隐藏浮窗后同一位置恢复一次正常滚动。

| 验收范围 | 结果 |
| --- | --- |
| [左右侧栏](../../build/modern/slider-routing-01a26bf5/side-final-retry.log)与[工作区](../../build/modern/slider-routing-01a26bf5/panel-final-retry.log) | 3201 与 626 项通过，含浮窗遮挡和隐藏恢复、子控件通知、窄窗横向滚动 |
| [物理参数](../../build/modern/slider-routing-01a26bf5/tuning-final-retry.log)、[引擎设置](../../build/modern/slider-routing-01a26bf5/engine-guard-retry.log)和[烘焙](../../build/modern/slider-routing-01a26bf5/bake-guard-retry.log) | 参数页 1275 项通过，含跨窗捕获、释放恢复和独立宿主隔离。引擎设置与烘焙既有用例通过 |
| [主窗](../../build/modern/slider-routing-01a26bf5/slider-guard/report.json)与[选择框](../../build/modern/slider-routing-01a26bf5/main-guard-retry.log) | PMX、PMD 各 14 个控件，合计 224 次滚轮与 10 次松手断言通过，选择框和启动按钮 189 项通过 |
| [MMV](../../build/modern/slider-routing-01a26bf5/mmv-guard.log)、[路径追踪](../../build/modern/slider-routing-01a26bf5/pt-guard-retry.log) | 6 个滑块、12 次选择框滚轮检查及图层预览检查通过 |
| [PhysX 管理器](../../build/modern/slider-routing-01a26bf5/physx-fixed.log)与[卸载](../../build/modern/slider-routing-01a26bf5/physx-fixed-unload.log) | 布料形态和固定方式各 8 次悬停与捕获检查，释放后选项与配置各变化一档。CPU 构建的插件卸载 250 次，前后句柄数均为 64 |

[验收汇总](../../build/modern/slider-routing-01a26bf5/verify.log)按原始日志和两个宿主夹具的摘要复核。均为非输入桌面上的 Win32 控件与合成消息。实体设备、跨屏 DPI、第三方引擎在高级烘焙页混排仍待验证。此次调整属于 MMS 窗口行为，未改动 1.0 函数表，也未增加原版声明的验证计数。

## 自绘范围条和插件面板捕获

2026 年 12 月 17 日，Windows x64 Release。[独立曲线编辑器](../../src/window/animation_curve_editor.cpp)的时间和数值范围条由画布绘制。焦点留在画布时，滚轮在范围条上会[平移视图](../../build/modern/panel-input-01a26bf5/range-range-red-retry.log)。先修正画布后，焦点留在插值或切线按钮上时又触发了[关键帧模式检查失败](../../build/modern/panel-input-01a26bf5/range-range-canvas-retry.log)。这些分段按钮底层使用选择框。

画布现在根据消息的屏幕坐标核对实际窗口，排除两根范围条和捕获中的手势。收起的选择框只在指针命中自身时处理滚轮。指针移回画布后，主窗口过程可将滚轮转给画布。[专项 48 项](../../build/modern/panel-input-01a26bf5/range-range-green-retry.log)验证两根范围条、拖动中移入绘图区、画布外边界、插值与切线保持不变、松手后恢复平移，全程未写键。包含该专项的[曲线编辑 486 项](../../build/modern/panel-input-01a26bf5/curvekeys-range-green-retry.log)和[通道树滚动条](../../build/modern/panel-input-01a26bf5/curveside-range-green-retry.log)通过。

插件面板请求宿主捕获后，焦点仍可能在面板根窗口或选择框。复现了两条路径。

- 自绘区域直接收到横纵滚轮，[416 项中 2 项失败](../../build/modern/panel-input-01a26bf5/surface-wheel-red-retry.log)。按面板根窗口和实例代次核对当前手势，仅拦截该实例在手势内收到的滚轮。[416 项通过](../../build/modern/panel-input-01a26bf5/surface-guard-retry.log)，其中 12 条正反向消息覆盖按下前、捕获中和取消后。
- 主窗为面板捕获鼠标时，滚轮仍能通过启动按钮或选择框切换目标。[主窗 219 项中 38 项失败](../../build/modern/panel-input-01a26bf5/morphwheel-host-red-retry.log)，含后续状态断言。[真实 DLL](../../build/modern/panel-input-01a26bf5/ui-wheel-host-red.log)在模型选择框处无法保持同一目标与草稿。[Win32 辅助函数](../../sdk/mms/include/mms/win32_trackbar.hpp)现将直接父窗口捕获纳入选择框保护。[219 项通过](../../build/modern/panel-input-01a26bf5/morphwheel-guard-retry.log)。[真实 DLL 复测](../../build/modern/panel-input-01a26bf5/ui-wheel-final/mms-ui-catalog-host-edits/host.log)中目标和草稿保持不变，随后 128 次预览、Esc 取消、提交和面板卸载后的撤销重做通过。

[宿主增量构建](../../build/modern/panel-input-01a26bf5/build-wheel-host.log)后，[PMX 与 PMD](../../build/modern/panel-input-01a26bf5/slider-wheel/report.json)共 224 次滚轮、10 次松手断言通过。[窗口检查](../../build/modern/panel-input-01a26bf5/private-wheel-guard.log)覆盖左右侧栏、工作区、属性输入、物理参数、引擎设置、烘焙及路径追踪。[MMV](../../build/modern/panel-input-01a26bf5/mmv-wheel.log)、[PhysX 布料](../../build/modern/panel-input-01a26bf5/physx-wheel.log)及[插件卸载 250 次](../../build/modern/panel-input-01a26bf5/physx-wheel-unload.log)通过。[普通 DLL 11 组](../../build/modern/panel-input-01a26bf5/ui-wheel-final/summary.json)通过，[33 个原版留存观测点](../../build/modern/panel-input-01a26bf5/comparison-wheel-final.json)一致。原版对照只复核原有数据行为，滚轮路由属于 MMS 界面扩展。测试使用隔离桌面上的 Win32 窗口和合成消息，实体滚轮、触控板与跨屏 DPI 仍待验证。

## 时间轴面板改动后的滚轮复核

2026 年 12 月 17 日，Windows x64 Release。更新面板手势后，用[主窗 PMX、PMD 两个隔离进程](../../build/modern/panel-timeline-01a26bf5/slider-guard/report.json)重跑 224 次滚轮和 10 次松手断言。[选择框与设置页](../../build/modern/panel-timeline-01a26bf5/private-wheels.log)验证 219 项主窗选择框、48 项曲线范围条、1281 项物理参数，以及普通烘焙对话框、引擎和路径追踪设置。滚动页第二次滚动后到达 96 像素，焦点选项保持 0。[高级烘焙](../../build/modern/panel-timeline-01a26bf5/advanced-advanced-retry.log)单独用 `--scene-physics` 运行，四根滑块共拦截 32 次，释放后 4 次直接切换成功。[复核汇总](../../build/modern/panel-timeline-01a26bf5/verify.log)使用隔离桌面合成消息，仍待实际触控板、鼠标和跨屏 DPI 验证。

## 连续滚动和高级烘焙的引擎选项

2026 年 12 月 17 日，Windows x64 Release。在[可滚动物理页](../../tests/physics_tuning_tests.cpp)让选择框保持焦点，指针停在最后一根滑块中心。第一格纵向滚轮令滑块离开指针，第二格发往同一屏幕点。[修复前](../../build/modern/bake-wheel-01a26bf5/tuning-focus-retry.log)滚动位置停在 48，选中项从 0 变成 1。[修复后](../../build/modern/bake-wheel-01a26bf5/tuning-final-retry.log)位置到达预期的 96，选中项仍为 0。反向滚动、横向滚轮和窗口右边界同时检查，物理参数共 1281 项通过。

[共用 Win32 辅助头](../../sdk/mms/include/mms/win32_trackbar.hpp)只对显式委托父页滚动且父页启用纵向滚动条的选择框启用这项规则。选择框收起时，指针直接命中它才能调整选项。在页面其他位置，纵向滚轮继续滚动页面。拖动保护仍优先。没有新增计时器或保留上一次命中。

[烘焙夹具](../../tests/physics_bake_tests.cpp)通过求解器注册入口提供带枚举的离线引擎，同时保持实时引擎不变。原夹具在打开烘焙页前注销了求解器，且禁止激活隐藏对话框。现在在注销前打开高级页，允许测试中的隐藏子对话框获得焦点。[两种设置页共用的检查](../../tests/physics_selector_wheel_checks.inc)先断言选择框确实持有焦点，再按当前屏幕矩形发送滚轮。[高级页](../../build/modern/bake-wheel-01a26bf5/bake-final-retry.log)覆盖帧率、ERP、CFM、迭代次数，正反向横纵滚轮在悬停和捕获期间共 32 次保持数值、滑块和引擎选项不变，释放后 4 次直接命中选择框正常切换。取消后未应用引擎参数，实时求解器不变。

[宿主增量构建](../../build/modern/bake-wheel-01a26bf5/build-host.log)后，[主窗](../../build/modern/bake-wheel-01a26bf5/slider-final/report.json)在 PMX 和 PMD 上复核 224 次滚轮和 10 次松手。[六组窗口检查](../../build/modern/bake-wheel-01a26bf5/private-final.log)包括主窗选择框 219 项、路径追踪设置和两种物理设置页。[MMV 形变](../../build/modern/bake-wheel-01a26bf5/mmv.log)、[PhysX 布料](../../build/modern/bake-wheel-01a26bf5/physx.log)与[插件卸载 250 次](../../build/modern/bake-wheel-01a26bf5/physx-unload.log)通过。[复核汇总](../../build/modern/bake-wheel-01a26bf5/verify.log)区分 MMS 滚轮行为、插件面板手势和原版留存样本。未修改 ABI 表。混排使用测试求解器，连续滚动在独立物理页复现。实际第三方引擎的长列表、硬件滚轮、触控板与跨屏 DPI 尚未实测。

## 曲线通道树滚动条

2026 年 12 月 17 日，在 Windows x64 Release 隔离桌面重现了[按住滚动条时树仍响应滚轮](../../build/modern/panel-handoff-01a26bf5/curveside-wheelred-retry.log)。[树和滚动条](../../src/window/curve_editor_channel_scroll.hpp)的焦点、捕获可能分属两个窗口。现在两个入口都只在本滚动条持有捕获时拦截横纵滚轮。松手或取消后，纵向滚轮继续滚动通道列表。

[侧栏测试](../../tests/animation_curve_sidebar_tests.cpp)在按住箭头、按下滑块、拖到中途三个阶段，向两个窗口分别发送横纵正反向滚轮，共 24 次。逐次核对位置、选择和捕获，验证取消与松手后恢复滚动、拖至末页且没有业务写入。[长按测试](../../tests/curve_native_control_lifetime_tests.cpp)在隔离桌面提供可控的光标坐标，保留真实窗口、捕获和定时器。[取点失败](../../build/modern/panel-handoff-01a26bf5/lifetime-cursorred-retry.log)时原先可能把屏幕原点算作命中。修复后跳过该次滚动，下次有效命中继续原有重复节奏。

[增量构建](../../build/modern/panel-handoff-01a26bf5/build-wheelverified.log)后，[侧栏、长按生命周期 1711 项与范围条 48 项](../../build/modern/panel-handoff-01a26bf5/private-wheelverified.log)通过。[主窗 PMX 和 PMD](../../build/modern/panel-handoff-01a26bf5/sliders-verified/report.json)复测 14 个控件、224 次滚轮和 10 次松手。消息由测试发送，未覆盖实体滚轮、触控板或跨屏 DPI。

## 时间轴滚动条与焦点遗留

2026 年 12 月 17 日，Windows x64 Release。新增[主窗选择框回归](../../tests/morph_curve_host_ui_tests.cpp)。让横向或纵向原生滚动条持有捕获，向表情按钮、父窗和选择框发送滚轮，再检查释放后鼠标悬停在滚动条时的行为。原先的保护只识别参数轨道条，[239 项中有 24 项失败](../../build/modern/canvas-parts-01a26bf5/morphwheel-barred-retry.log)，包括误改选项后的连带失败。[共用判断](../../sdk/mms/include/mms/win32_trackbar.hpp)现在识别横纵滚动条，排除尺寸调节框，保留原生拖动和键盘行为。[239 项通过](../../build/modern/canvas-parts-01a26bf5/morphwheel-bargreen-retry.log)。

[两个真实宿主](../../build/modern/canvas-parts-01a26bf5/sliders-verified/report.json)分别加载 PMX 和 PMD。分别对两根时间轴滚动条发送横纵正反向滚轮，在悬停和捕获中共 32 次，逐次核对滑块、时间轴起点、当前帧、列表、相机、捕获与历史。另有 24 次捕获期检查覆盖列表、主视口和分离视口，松手后恢复路由。[逐项日志](../../build/modern/canvas-parts-01a26bf5/sliders-verified.log)另含 14 个参数控件、224 次滚轮、48 次松手前即时读数与 10 次松手断言。[数值兼容与高级烘焙](../../build/modern/canvas-parts-01a26bf5/private-verified.log)通过 20787 项读数检查，以及 4 根滑块的 32 次拦截和 4 次恢复。

[曲线通道树](../../src/window/curve_editor_channel_scroll.hpp)先检查当前捕获和屏幕命中。焦点留在树上时，滚轮离开侧栏交给父窗口路由。新增 32 次检查覆盖时间范围条、数值范围条和画布持有捕获。保留原有 24 次拖动拦截。物理设置页在页面自身持有捕获时也停止响应滚轮。[定向窗口测试](../../build/modern/canvas-parts-01a26bf5/private-bargreen.log)覆盖物理参数 1289 项、长按生命周期 1711 项、范围条 48 项和侧栏零业务写入。

[三个消费方](../../build/modern/canvas-parts-01a26bf5/consumers/verify.log)增量编译后通过 MMV 形变窗口、PhysX 布料与 250 次卸载、路径追踪设置。滚轮规则属于 Win32 辅助实现，未更改其服务表。独立的[画布服务更新](abi-canvas-parts-2026-12-17.md)按单一 1.0 规则验证。[复核汇总](../../build/modern/canvas-parts-01a26bf5/verify.log)使用隔离非输入桌面的真实窗口和合成消息。硬件滚轮、触控板与跨屏 DPI 仍待实测。

## 屏幕原点、浮窗遮挡和导出设置页

2026 年 12 月 17 日补测。主窗与分离视口直收滚轮时均需检查屏幕原点和浮窗自绘区域。H.264 编码、Alembic 导出和网格烘焙还需要区分原生滚动条捕获与列表焦点。[复现和验证记录](abi-pointer-state-2026-12-17.md#滚轮分流)包含修复前的误触、松手后的恢复以及受影响插件的增量回归。

## 屏幕原点的时间轴与滑块焦点

2026 年 12 月 17 日补测。屏幕坐标 (0,0) 对应的消息参数与无坐标消息相同。当主窗口跨过屏幕原点、旧鼠标位置仍在视口时，直接发给主窗的滚轮会误改相机。键盘焦点在滑块时，同一消息又会丢失。[修复前](../../build/modern/global-rows-01a26bf5/slider-originred.log)记录了 `ORIGIN timeline=0 forwarded=0`。

[坐标解析](../../include/mikumikustudio/main_panel_layout.hpp)和[主窗滑块](../../src/window/ui_notify.cpp)先判断屏幕原点是否落在可见客户区。命中时间轴时按实际位置路由一次。命中参数滑块、滚动条、遮挡浮窗或仍在捕获中时继续拦截。原点不在客户区时，主窗保留旧坐标回退，聚焦的滑块不会将无位置消息转给视口。

[隔离桌面测试](../../tests/plugins/ordinary_slider_pair_checks.inc)把主窗移动到负坐标，让时间轴内容正好覆盖屏幕原点，再恢复原窗口。PMX 和 PMD [两次均为](../../build/modern/global-rows-01a26bf5/slider-origin.log) `ORIGIN timeline=1 forwarded=1`。每组覆盖 14 个控件，合计 224 次滑块滚轮、32 次时间轴滚动条直收、24 次滚动条捕获中分流、4 次滚动恢复、48 次拖动中数值刷新和 10 次松手。使用合成窗口消息，未测硬件滚轮、触控板和跨屏 DPI。

[分离视口](../../tests/native_viewport_history_checks.inc)用有效窗口和客户区命中核对单、双精度的原有滚轮计算。原先给分离视口的测试传入空句柄，无法通过窗口命中校验。[相机视口专项](../../build/modern/global-rows-01a26bf5/cameraview-final-retry.log)通过 2446 项，[模型视口专项](../../build/modern/global-rows-01a26bf5/modelview-final-retry.log)通过 3393 项。[表情选择框](../../build/modern/global-rows-01a26bf5/morphwheel-origin-retry.log)通过 255 项。[滚轮相关构建](../../build/modern/global-rows-01a26bf5/build-origin.log)和[复核汇总](../../build/modern/global-rows-01a26bf5/verify.log)记录本轮选择的增量目标。
