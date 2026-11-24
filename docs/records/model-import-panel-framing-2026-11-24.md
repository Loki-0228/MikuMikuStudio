# 模型导入取景、面板列表与增删模型黑屏

2026-11-24。对应用户报告：

1. 模型导入后取景与原版 MMD 本体不一致；
2. 明明导入了模型、模型处于选中状态，时间轴列表仍显示相机行；
3. 在该状态下点「选择」键（控件 490）闪退；
4. 添加和删除模型时视口短暂黑屏。

## 取景：导入时的相机枢轴交接

原版 MMD 9.32 x64 上实测确认，从相机面板导入模型（进入模型面板）会保持画面取景不变。测量方法：用 `PrintWindow(hwnd, dc, 2)` 分别截取「空场景相机面板」与「拖入 PMD 后的模型面板」，裁剪同一视口区域逐像素比较。两图的背景（白地面、网格、坐标轴）完全一致，仅模型本体与地面阴影区域不同：变化像素 2383 / 304980（0.78%），变化框 x 456..841、y 170..304，正是模型所占区域。

移植侧原先在导入分支提前返回，漏掉了面板切换本来会做的眼点补偿：相机面板绕 `cameraPos` 旋转，模型面板的自由视角绕原点，枢轴改变而眼点不动，取景整体平移 `cameraPos`（默认 (0,10,0)）。

- [`ui_model_reload.cpp`](../../src/window/ui_model_reload.cpp) 的 `EnterModelModePanel` 不再在 `importingModel` 时提前返回，改为与普通面板切换共用尾段：先把记录下来的眼点还原，再用 `CarryEyeForFocusChange` 把眼点移动 `R(focus_old - focus_new)`。追踪开启时仍走 `ApplyCurrentCameraView`（保持原有的追踪重锚行为）。
- 插件历史导入（`plugins::TryImport`）在发布列表时已经改写了 `CameraMode()`，无法再从状态反解导入前的枢轴。[`native_object_commands.cpp`](../../src/plugins/native_object_commands.cpp) 的 `RefreshUi` 在 `RefreshObjectLists` 之前用 `ResolveFrameFocus` 捕获相机枢轴，随 `RebuildModelModePanelForImport` 的第二个参数传入（[`ported_funcs.hpp`](../../include/mikumikustudio/ported_funcs.hpp)）。

## 列表仍显示相机 / 点「选择」闪退

普通编辑器的「读取」按钮走 `LoadModelFileFromEditor → plugins::TryImportModelWithHistory`。该路径只发布对象列表并调用 `PostModelReload2`/`HandleWindowSize`，模型模式下从不调用 `PostLanguageSweep`（旧代码只在相机模式调用）；而 legacy `LoadModelFile` 在面板切换后明确执行 `RebuildModelModePanelForImport → PostLanguageSweep → PostModelReload2 → HandleWindowSize`。于是 `optflag[0] == 0`、模型已选中、控件已是模型布局，但时间轴左侧列表位图仍停在相机行。

同一路径此前也不重建主窗口面板，因此导入后控件仍是相机布局。修改后两条导入路径发布同一状态：

- [`native_object_commands.cpp`](../../src/plugins/native_object_commands.cpp)：普通编辑器模型导入进入模型面板时调用 `RebuildModelModePanelForImport`、补 `PostLanguageSweep`（模型模式），并让 control 440 阴影勾选与 legacy 路径一致；列表发布后若出现「模型模式但没有选中模型」的配对，先把面板修回相机模式。
- [`command_control_450.cpp`](../../src/window/command_control_450.cpp)：490..493 四个模式按钮入口增加陈旧状态守卫——模型模式且 `SelectedModel()` 为空时先恢复相机面板状态，不再让后续刷新/重绘路径解引用空模型。paint/frame 侧存在若干未判空的 `mdl::Mdl(SelectedModel())`（如 [`wm_paint.cpp`](../../src/window/wm_paint.cpp) 的骨骼列表滚动条刷新），这是该陈旧状态唯一可达的崩溃类；具体 faulting 栈未取得用户 crash log，属推断。

## 增删模型黑屏

编辑器场景矩形由 D3D12 原生预览的子窗口持有，GDI 从不绘制这块矩形（`HandleWindowPaint` 排除 `FramePresentationRect`）。两处机制会让矩形在一段时间内没有任何图像：

- **删除**：删除模型把操作提升为 Full scene mutation，构造 `ScopedSceneMutation(resetNativeViewport=true)` 时调用 `ShutdownD3D12Native()`，销毁两个预览子窗口；同步命令期间不呈现帧，矩形保持未绘制的黑色，直到替换预览建好设备与管线并呈现首帧。
- **导入**：`Native::Render` 原先在异步就绪门槛之前无条件调用 `Resize`；相机→模型面板切换改变呈现矩形，导入后第一帧重建 flip-model 交换链并清空呈现子窗口，随后因骨骼/索引/顶点准备未完成返回 Deferred，既无呈现也无 GDI 绘制，直到下一个就绪帧才恢复。

修改（[`d3d12_native.cpp`](../../src/render/d3d12_native.cpp)、[`ui_viewport_refresh.cpp`](../../src/window/ui_viewport_refresh.cpp)）：

- `ShutdownD3D12Native()` 在 scene mutation 进行中改为延迟拆除，保留最后呈现的预览帧；下一帧交互帧先完成拆除，并把该帧让给 D3D9 编辑路径补上矩形图像（仅交互帧，直接 `RenderD3D12Native` 调用方/测试不受影响）。
- `Native::Render` 的 `Resize` 移到 `if (!ready) return false;` 之后：Deferred 帧不再触碰交换链，resize 与呈现发生在同一帧；窗口/侧栏尺寸变化的同类空窗一并消除。
- `EditorRefreshCompletion` 在 scene mutation 期间不隐藏预览子窗口（此时没有帧能替换它们的图像）。

## 验证

- 原版 MMD 取景对照：见上，背景像素差 0.78% 且集中在模型区域。测量脚本与截图保存在 `build/tmp-original-framing/`（本地证据，未随文档发布）。
- `MMS_EDITOR_MODEL_LOAD_VIEW_TEST`（插件历史导入）：`PASS ordinary editor model import checks=26`。首帧导入后眼点 `(3.25,-4.5,-61.25) → (3.25,5.5,-61.25)`（恰为相机枢轴 (0,10,0) 的补偿），导入前后 world×view 合成矩阵一致。
- `MMS_MODEL_LOAD_VIEW_TEST`（legacy `LoadModelFile`）：exit 0。眼点 `(0,0,-45) → (0,10,-45)`，之后 `FrameDriver`/面板刷新/切帧/面板往返的合成矩阵全部保持不变。
- `MMS_IMPORT_PANEL_TEST`（新增，[`import_panel_checks.inc`](../../tests/import_panel_checks.inc)）：`PASS import panel mode switch checks=93`。相机面板起点的插件导入进入模型布局，combo 436/433、EditMode、490 勾选/caption、列表 `boneListRows` 正确；随后用真实 `WM_COMMAND` 点击 490/491/492/493 并驱动 `FrameDriver`+`HandleWindowPaint`，无 fault、状态自洽；与 legacy `LoadModelFile` 路径逐控件（enabled 图/optflag/EditMode/按钮态/caption/combo/列表行/阴影勾选）一致；另构造「模型模式无选中模型」的陈旧状态，点 490 自修复且重绘不 fault。
- 黑屏探针（新增，[`blackout_model_mutation_probe.py`](../../tests/blackout_model_mutation_probe.py)，230 Hz 桌面取样、250 ms 上限）：
  - 默认 DX12 预览：`PASS viewport blackout: delete=51ms import=0ms`（修复前 delete 950–1700 ms、import 391 ms）。
  - `--dx9` 对照：删除/导入均 0 ms，证明黑屏只属于 DX12 预览路径。
- `scene_lifecycle_tests.exe "<tests/QSPEED菠萝能量仓库 Ray用一键渲染/UserFile/Stage.pmm>" 1 --startup-view`：三条 `PASS`（启动视点、切帧不变、相机求值保留眼点）。
- `coordinate_axis_tests`：失败于 `the selector strip answers a press`。该断言在测试第 556 行，先于任何导入/面板切换用例（第 1142 行起）执行，且本次改动不触及相关文件；判断为既有失败，未在本次修复范围内。

## 未覆盖与风险

- 用户闪退没有 crash log，无法 100% 归因；回归探针构造同一陈旧状态并点击/重绘，旧代码在该状态必崩，修复后通过。
- 「添加模型黑屏」在修复前的本机测量中于探针里复现为 391 ms（`Resize` 提前重建交换链），修复后 0 ms；其它 GPU/驱动下仍以探针复测为准。
- 延迟拆除会在 scene mutation 期间保留 D3D12 预览设备；PMM 载入、设备重置在没有 mutation 时仍立即拆除。若未来出现长时 mutation，预览会停在最后一帧（不是黑屏）。
- 真实鼠标手感、面板切换观感需要用户复测。

## 还原方法

```
git checkout -- src/window/ui_model_reload.cpp src/model/add_model.cpp src/plugins/native_object_commands.cpp \
    src/window/command_control_450.cpp include/mikumikustudio/ported_funcs.hpp \
    src/render/d3d12_native.cpp src/window/ui_viewport_refresh.cpp \
    tests/model_load_view_checks.hpp tests/project_save_export_tests.cpp \
    docs/records/model-import-panel-framing-2026-11-24.md
del tests\import_panel_checks.inc tests\blackout_model_mutation_probe.py
```
