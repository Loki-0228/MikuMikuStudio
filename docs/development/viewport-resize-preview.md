# 拖动布局时保留视口上一帧

需求编号 `UI-01 / UI-VIEWPORT-RESIZE-PREVIEW-01`。在现代版 MMS 中拖动时间轴侧栏、底部面板分隔条或窗口边缘时，编辑器把上一帧已显示的完整画面等比放进新的视口矩形。模型、原有黑边和 HUD 一起缩放，新增空白填黑。此次修改属于宿主内部的布局与呈现。SDK ABI 维持现有契约。公开壳的视口矩形申报、同设备纹理和栅栏交付仍由呈现规范另行验收。见[界面与呈现规范第 6 节](../PLUGIN_UI_PRESENTATION.md)。

## 画面的取得与恢复

1. 编辑器在真实成功呈现后记录窗口、场景代次和源矩形。纯移动窗口且客户区几何未变时继续正常调度。首次改变视口几何才尝试冻结，有效源须属于当前编辑器窗口和场景。
2. 拖动时始终从原始尺寸计算居中等比缩放。客户区太小或分隔条令视口为空时，图层隐藏，时间轴和其他面板继续占用各自区域。在同一次拖动中重新拉开，继续使用原始画面。纯绘制消息只重放保留画面，场景绘制、物理步进及 MME 效果帧由正常渲染调度负责。
3. 提交拖动采用最终布局。Esc、失去鼠标捕获及取消消息分别沿相应手势的取消路径还原布局。视口可渲染时才将子窗口临时放回正常位置，保留原始几何直至首个新帧成功呈现。重试期间仍可再次进入拖动。测试比较拖动前后的当前帧、模型、工程修改标记及撤销和重做计数，检查布局操作是否意外修改了工程。
4. 窗口或场景代次失效、场景替换和关闭时清理旧引用。DX9 设备重置前释放设备相关表面与交换链。对子窗口的租约同时检查父窗口和窗口属性，对 DirectComposition 检查发布代次，防止把失效的矩形套在新内容上。缺少有效源时保留正常渲染、重试和设备恢复路径。

## 三种后端的图像搬运

以下为此功能给编辑器新增的图像操作。正常渲染原有的 AA、后处理或插件采集应单独计量。

| 后端 | 正常编辑器呈现 | 拖动与重绘 |
| --- | --- | --- |
| 原生 DX12 | 使用已显示的交换链子窗口。新增图像复制为 0。 | 调整既有场景和黑底子窗口的位置及大小。图层操作使用 `SWP_NOACTIVATE`。 |
| D3D9On12 | 复用当前已发布的呈现面。新增图像复制为 0。 | 保留子窗口或 DirectComposition 内容，变更矩形或视觉变换。空布局可暂时摘下视觉根。后续正常发布恢复原变换和裁剪。 |
| 经典 DX9 | 每次准备有效的编辑器候选帧做 1 次 GPU 裁剪复制。源 backbuffer 为 MSAA 时，还需 1 次全尺寸 GPU resolve。只有真正呈现成功，候选才成为新的上一帧。被遮挡或重试时也可能已经支付候选复制的成本。 | 首次冻结做 1 次额外 GPU 复制，把上一帧放入保留内容的 COPY 交换链。后续尺寸改变直接按目标矩形呈现。GDI 只填黑边。正常呈现、冻结与重绘的 GPU→CPU 读回均为 0。 |

实现入口见[冻结与恢复](../../src/window/viewport_resize_preview.cpp)、[呈现图层](../../src/window/ui_viewport_refresh.cpp)和[经典 DX9 交换链](../../src/render/viewport_resize_snapshot.cpp)。

## 回归入口

测试目标为 `viewport_resize_preview_probe`。本工作树的绝对入口如下。

```text
D:\MMD-Next\MMS-ABI-integration\tests\plugins\viewport_resize_preview_probe.cpp
D:\MMD-Next\MMS-ABI-integration\tests\plugins\run_viewport_resize_preview_probe.py
```

从仓库根目录运行脚本，第一参数传已构建的探针，第二参数传证据目录。以下命令在默认的私有桌面测试 DX12。

```powershell
python -B tests/plugins/run_viewport_resize_preview_probe.py build/viewport-resize-preview-20261130/frozen-build/tests/Release/viewport_resize_preview_probe.exe build/viewport-resize-preview-20261130/pixel-runs --backend dx12
```

`--backend dx9` 测经典 DX9。`--backend on12` 还需通过 `--on12-plugin`、`--facade`、`--mme` 分别传入真实的 dx12mmepatch、合并后的 MMDFacade 和原版 MMEffect DLL。私有桌面是默认测试方式。用户桌面的 `background-noactivate` 方式允许在任务栏显示测试窗口，要求全程保留用户前台窗口。该方式的 DX9 和 On12 结果见下文“最终后台验收”。

探针载入蓝色三角形 PMX，先交替显示白底、黑底和白底校准合成截图。7 个手势覆盖侧栏提交、Esc 和失去捕获，底栏与顶层窗口各覆盖提交和取消。每个手势改变几何 3 次，在每次重绘和调度后分别采样，共 42 个拖动中间帧。验收检查模型轮廓与中心、黑白边缘、右下绿蓝 HUD 图标、场景及呈现帧计数、搬运计数、释放后的第一张新画面以及正常退出。25% 单轴拉伸的负对照须被拒绝。截图工具读取显示结果的成本与产品的读回计数分开。

## 已获得的证据

证据目录为 `build/viewport-resize-preview-20261130/pixel-runs/`，每次运行分别保存 `report.json`、`samples.tsv`、PPM 图和 `host.log`。

| 后端和运行 | 观察结果 |
| --- | --- |
| DX12 早期私有桌面，`viewport-resize-dx12-2v8ozc91` | 完成 7 个手势。早期像素判断把红色地面轴计入 HUD，在步长为 2 的采样中得到 0.687。另有退出断言失败，原进程退出码为 1。保留此失败记录。 |
| DX12 私有桌面复跑，`viewport-resize-dx12-wkvjsb41` | 校正 HUD 掩模和退出消息检查后，59 张捕获、7 个手势、42 个中间帧通过。模型 IoU 最低 0.9342，横向亮带及黑边一致率最低分别为 0.9924、0.9949，绿色和蓝色 HUD 召回率均为 1.00。25% 水平拉伸对照的模型 IoU 为 0.790，被拒绝。销毁编辑器后收到 `WM_QUIT(0)`，测试退出码为 0，监测到的用户前台进程始终是其他进程。 |
| 经典 DX9 私有桌面，`viewport-resize-dx9-9risenvd` | 3,156 次编辑器呈现调用均返回 `S_PRESENT_OCCLUDED`（`0x08760878`），可见帧计数为 0。尚未进入白底校准及后续像素验收。 |
| D3D9On12 私有桌面，`viewport-resize-on12-_k_4keb4` | 记录到真实 `DXGI_STATUS_OCCLUDED`（`0x087A0001`），3,138 次编辑器呈现调用中有 3,136 次为正状态，`D3D_OK` 为 0。尚未进入白底校准及后续像素验收。 |

后两项说明私有桌面上的窗口被图形系统判为遮挡。两个 HRESULT 均为正值，`SUCCEEDED(hr)` 单独成立不足以证明图像已显示。后续需在能真实呈现且不会抢占用户焦点的环境，复验初始可见帧、拖动像素、搬运计数和退出。

## 最终后台验收（2026-12-01）

| 后端 | 实际窗口模式与证据 | 结果 |
| --- | --- | --- |
| 原生 DX12 | 非输入私有桌面；`pixel-runs/viewport-resize-dx12-wkvjsb41/report.json` | 7 组手势、42 个过程画面、59 次捕获及有序退出通过。模型 IoU 最低 0.934；此功能 GPU 复制与 CPU 读回均为 0。 |
| 经典 DX9 | `background-noactivate`；`background-runs/viewport-resize-dx9-jdnpunkl/report.json` | 同样 7 组、42 个过程画面、59 次捕获通过，模型 IoU 最低 0.904。24 次 GPU 复制包含 17 次实时候选和 7 次拖入缓存；CPU 读回为 0。 |
| 真实 MME + D3D9On12 | `background-noactivate`；`background-runs/viewport-resize-on12-a81ufaus/report.json` | 同样 7 组、42 个过程画面、59 次捕获通过，模型 IoU 最低 0.919。21 个拖动位置全部使用保留的 DComp 画面；此功能 GPU 复制与 CPU 读回均为 0。 |

后台模式在初始化前安装防激活钩子，保持初始化隐藏，主窗口通过 `SWP_NOACTIVATE` 在 `HWND_BOTTOM` 显示。父进程每 10ms 监测前台，三个已通过的运行均未记录测试进程取得前台，子进程均正常退出 0。初始白／黑／白场景校准先于几何验收，故不会把空截图当成缓存画面；有意注入单轴拉伸的负对照也被拒绝。

普通 `MikuMikuStudio.exe` 启动并加载原版 MME 0.37 与本批 dx12mmepatch 后，模型删除、存活模型的效果修改、撤销、重做、保存及重开保留了材质效果映射；见 `ordinary-mme/mme-model-ymv41sz6/result.json`。这是独立于拖动探针的真实宿主运行。Facade 内部的编辑器／离屏导出呈现分流专项亦通过。

默认 `sidebar_resize_tests` 在继承私有桌面后已能创建真实设备，但随后停止于“强制粘贴表情”按钮断言，退出 1。本轮没有将该整套回归标记为通过，亦未用修改该断言的方法放行。原始日志保留于 `sidebar-regression-20261201/recheck/report.json`。本批没有证明该失败的引入版本或根因。

全部相对证据路径均以 `D:\MMD-Next\MMS-ABI-integration\build\viewport-resize-preview-20261130` 为根。总报告和构建校验和见 [verification.json](../../build/viewport-resize-preview-20261130/verification.json)。本批只关闭上述有界 P0 子项，UI-01、原生公开呈现服务及旧插件通用兼容总目标保持原状态。
