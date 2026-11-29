# 删除模型后的相机视角与视图一致性排查

2026-11-25。对应用户报告：删除模型后相机留在原地，没有转为相机角度。另按要求排查 MMS 普通构建在视口、相机、模型面板与对象增删范围内，除 MMS 有意新增视图功能外，与 MMD 本体不一致的行为。

## 现象与根因

普通构建删除被编辑模型时，命令 437 进入 `plugins::TryDeleteModelWithHistory` → `TryDelete` → `CommitObjectRemoval` → `RefreshPublishedUi` → [`RefreshUi`](../../src/plugins/native_object_commands.cpp:273)。

顺序上有两处已经把面板改成相机模式：

1. [`SafeSelection`](../../src/plugins/native_object_commands.cpp:239) 在刷新前把 `CameraMode` 置 1 并清空编辑模式；
2. [`scene_history_ui::RefreshObjectLists`](../../src/window/scene_history_ui.cpp:131) 按删除后的列表再发布一次相机模式与 combo 选中行。

但视口状态没有人重算。legacy 437 在删除末尾调用 `ApplyModelComboSelection`（[`command_control_400.cpp:3201`](../../src/window/command_control_400.cpp:3201)），其选中行 0 分支执行 [`RebuildCameraModePanel`](../../src/window/ui_model_reload.cpp:363)：`ReloadModels` 重新采样当前帧的相机键，刷新灯光、自阴影、重力与附件跟踪，最后 [`ApplyCurrentCameraView`](../../src/window/ui_model_reload.cpp:148) 清空视点偏移与附件基。历史路径从不执行这一分支，于是面板状态是相机，视口却仍是刚删模型的自由视图：`CameraYaw/Pitch/Roll`、`CameraDistance`、`ViewOffsetX/Y` 和附件基都留在模型编辑视图的值上。

## 修复

新增 [`EnterCameraModePanelFromTopology`](../../src/window/ui_model_reload.cpp:402)，由 [`RefreshUi`](../../src/plugins/native_object_commands.cpp:319) 在「操作前是模型模式、刷新后是相机模式」时调用。它重放 legacy 选中行 0 分支中与视图/面板相关的步骤：清空 IK 链选择器（443）、取消模型显示与阴影/加算勾选（439/440/441），调用 `RebuildCameraModePanel`，最后关闭模型扩展菜单。interpolation 通道列表（433）随后由既有的 `EnsureInterpChannelCombo` 收口为相机布局。

判断依据用操作前捕获的选中 token，而不是刷新时的 `CameraMode`：`SafeSelection` 在 `RefreshUi` 之前已经改了状态，只看刷新时的值不会触发。

声明在 [`ported_funcs.hpp:247`](../../include/mikumikustudio/ported_funcs.hpp:247)。原版兼容档不使用该入口，legacy 行为不变。

## 原版对照（MMD 9.32 x64 实测）

在 `refs/MikuMikuDance_v932x64` 上实测：空场景记录相机读数与截图 → 拖入模型（弱音ルン.pmd）进入模型模式 → 用 404 顶视图按钮制造自由视角 → `WM_COMMAND 437` 删除当前模型并确认。

| 观测项 | 结果 |
| --- | --- |
| 删除后面板 | 536 从 "To camera" 回 "To model"，407 从 "camer" 回 "btm"，437 禁用，combo 436 回 count=1 / sel=0 |
| 删除后相机读数 544..550 | 逐项回到空场景值 `0.00 / 10.00 / 0.00 / 0.0 / 0.0 / 0.0 / 45.00` |
| 空场景 A 与删除后 D 的视口像素 | 502x270 区域 **mean=0.00000，0/135,540 像素有差异** |
| 自由顶视图 T 与 D | mean=11.14746，frac>30=14.36% |
| 撤销按钮 400 | 启动、加载、删除后全程禁用；`WM_COMMAND 400` 与 `BM_CLICK` 都不恢复模型 |
| 两模型删除当前模型 | 面板回相机模式、读数回空场景值，combo count=3→2 且 sel=0，不自动选中剩余模型 |

即原版删除被编辑模型后丢弃自由视角，视口回到相机键角度；原版不能撤销模型删除。产物与逐项读数见 `build/original-probes-20261125/report.md`、`probe-final.json`、`fin-A-empty.png`、`fin-D-deleted.png`（本地证据，未随本文发布）。

环境限制：refs 目录是 MMDModern 代理渲染环境（d3d9 代理 + `ChildWindow=1`），面板、读数与按钮文本来自原版 EXE，3D 像素来自代理渲染子窗口；鼠标拖拽注入未生效，自由视角用视图按钮达成。该结果足以证明视图矩阵恢复为相机视图，不代表代理渲染与原版 D3D9 输出逐像素等价。

## 回归测试

新增 `MMS_DELETE_MODEL_VIEW_TEST`（[`model_load_view_checks.hpp:173`](../../tests/model_load_view_checks.hpp:173)、[`project_save_export_tests.cpp:1335`](../../tests/project_save_export_tests.cpp:1335)），在隐藏的真实宿主上走真实历史删除入口：

1. 空相机面板记录 world×view 基准；2. 导入模型；3. 按右键/中键拖拽的写入方式改自由视图（yaw/pitch/roll、`ViewOffsetX/Y`、`CameraDistance`）；4. 历史路径删除；5. 断言相机模式、`EditMode=None`、删除后 world×view 与删除前相机面板一致（`SameFraming`）、视点偏移归零、距离/旋转/位置等于帧 0 相机键、433=7 项、436 count=1/sel=0、434 四个全局行、443 空、439/440/441 未勾选；6. 再导入两个模型、删除当前编辑的那个，断言只删当前模型、相机取景一致、436 count=2/sel=0。

结果：`PASS deleted model view checks=44`，退出码 0。关键行：删除前相机面板与删除后 `worldY` 均为 `-9.64813`，自由视图为 `0.00000`；两模型场景 `DELETED_VIEW kept=0 removed=1 count=1 camera=1`。被测 EXE：`build/modern/tests/Release/project_save_export_tests.exe`，SHA-256 `FBF6F82A082103C249C42B921BAB984A61CF6EBEDBC4F67F7DD2BC72B1F9A680`。

同批回归：`MMS_EDITOR_MODEL_LOAD_VIEW_TEST` → `PASS ordinary editor model import checks=45`；`MMS_IMPORT_PANEL_TEST` → `PASS import panel mode switch checks=93`；`MMS_MODEL_LOAD_VIEW_TEST`（legacy `LoadModelFile`）退出码 0。

构建注记：本机 DSH 文件沙箱下，MSBuild 多节点与文件跟踪会失败（`/m>1` 或默认 `TrackFileAccess` 报 `TRK0002`），本次用 `/p:TrackFileAccess=false /m:1` 单节点构建。该限制属于本机环境，不影响源码与产物内容。

## 一致性排查（视口 / 相机 / 模型面板 / 对象增删）

排除项（MMS 有意新增，不计入不一致）：视点复选框 580 与 `CenterOrbitOnPannedView`、trackball/arcball 骨骼旋转、433 的骨骼缩放第五通道、设置中心与视口渲染比例、DX12 原生预览与新视口 ABI、超预算删除不记撤销、共享历史保护层、插件绑定 pose history 时的视口预览与小键盘接管。

| 编号 | 发现 | 状态 |
| --- | --- | --- |
| P1 | 删除附件 473 的历史路径没有重放 legacy 尾段（`command_control_450.cpp:1015-1124`）：缺 `RebuildCameraModePanel`（重采样相机键、刷新灯光/自阴影/重力/附件跟踪）、`PostModelReload2`、`GlobalTrackSelected(Camera)=0`、`RefreshRequest(-1)`、`PostLanguageSweep2` 与 combo 471 的 `CBN_SELCHANGE` 重同步。用户可见：时间轴轨道高亮与相机面板状态不跟随；legacy 会丢弃未注册的相机编辑，是否要复刻需要决定 | 未修，待决策 |
| P2 | MMS 撤销删除当前编辑模型时需要恢复删除前的自由视角。重做模型导入时的面板切换，以及灯光、自阴影、重力和附件轨道的刷新需另行验证。原版 MMD 的删除操作不可撤销。 | 2026-11-28 已修复撤销删除时的自由视角。每次实际移除正在编辑的模型时记录旋转、平移、距离、视野和投影模式，重新选中该模型后恢复。普通 DX12 启动验证两轮撤销均还原删前画面，D3D9 后缓冲中两轮模型轮廓也完全重合。[DX12 实测](../../build/model-view-history-20261128/after/delete-view-qofgixjc/summary.json) · [D3D9 实测](../../build/model-view-history-20261128/device-dx9/delete-confirm-yf5aih2l/model/probe.log) · [相机键与重做前视角](../../build/model-view-history-20261128/matrix.log) |
| P3 | 删除模型路径仍缺 legacy `ApplyModelComboSelection` 末尾的 `PostLanguageSweep2`（只影响上下面板带失效，不改变取景）；相机模式下 `mainModelComboSelection` 恒写 0（`scene_history_ui.cpp`），legacy `ResolveModelComboSelection` 会保留记住行，影响之后从相机切回模型的默认选中行，影响低 | 已修主体，余项未修 |
| P4 | 普通导入路径未启用菜单 0x120/0x121（模型描画順/計算順），legacy `add_model.cpp` 有；需实机确认菜单是否保持灰色 | 未修，待确认 |

已检查一致：combo 436 行 0/行 n、Tab 循环、按钮 536、numpad0 仍走 `ApplyModelComboSelection`；433 由 `EnsureInterpChannelCombo` 统一；436/474/449/434/450/475 由 `scene_history_ui` 覆盖；删除的数据固定（模型 rank、父引用、相机键父级、附件 order 与渲染分割）由 `scene_history.cpp` 的 patch 覆盖；撤销/重做按钮状态、无绑定态下的视图输入语义与 legacy 一致。审计笔记见 `build/parity-audit-20261125/findings.md`（本地证据）。

## 未覆盖与风险

- 只覆盖普通构建的历史路径；原版兼容档未改，legacy 行为保持原样。
- P1 中「删除附件后是否把视点归位」属于原版怪癖还是有意保留，需要产品决策后再实现。
- 未做真实桌面鼠标手感复测；本次以隐藏宿主的真实历史入口与 world×view 合成矩阵作为取景断言。
- 原版对照受 MMDModern 代理渲染环境限制，见上文。

## 还原方法

```
git checkout -- include/mikumikustudio/ported_funcs.hpp src/plugins/native_object_commands.cpp \
    src/window/ui_model_reload.cpp tests/model_load_view_checks.hpp tests/project_save_export_tests.cpp
del docs\records\model-delete-camera-view-2026-11-25.md
```
