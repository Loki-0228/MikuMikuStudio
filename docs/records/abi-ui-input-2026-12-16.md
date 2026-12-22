# 原生插件的组件输入与几何修订

2026-12-16，Windows x64 Release。继[组件几何](abi-ui-geometry-2026-12-16.md)后，按[界面前置目标](../abi/mmd-plugin-goal.md)验证普通插件能否只用公开 ABI 在重排后的时间轴和插值区接收指针。

## 输入契约

- 新增 [`mms.ui.input` 1.0](../../sdk/mms/include/mms/ui_input.h) 和[示例](../../sdk/mms/ui-input.md)。事件、区域、函数表大小分别为 104、96、64 字节。复用既有目标与几何描述，未改变已有服务的布局。当前直接消费者为目录测试插件和相关契约、宿主测试。其余插件无需改用新服务。
- [目录](../../src/plugins/ui_catalog.cpp)校验主客户区、显式输入授权、可见与启用状态、实例代次、工程代次和目标几何修订。未发布或失败时暂停输入，过期区域需主动更新。原生分隔线的几何可读，注册输入会被拒绝。
- [输入路由](../../src/plugins/ui_input.cpp)在按下时按注册顺序命中有限区域。捕获后按句柄查找当前所有者与目标，复用注册时校验过的原点和 DPI，不为每次移动枚举目录、创建租约或重建布局。插件只收到值，不能借用宿主窗口或对象地址。
- [主窗口](../../src/window/wndproc.cpp)保留模态操作、原生分隔线和编辑保护。回调只读，捕获和焦点请求在成功消费按下后生效。回调失败、失焦、隐藏、Esc、旧插件截断手势或宿主停用时清理捕获。回调内发生的取消延后至安全边界。此处没有旧格式坐标写入。

## 定向验收

本地证据目录为 `build/modern/ui-input-01a26bf5/`。构建只涉及受影响的 Release 目标，已有 MSB8028 共享中间目录警告。窗口测试使用独立的非输入桌面。

| 范围 | 结果与证据 |
| --- | --- |
| C 布局、C++ SDK 和目录单元测试 | `ctest.log` 三项通过。目录 19 组 22,154 项，C++ SDK 281 项。覆盖配额、所有者隔离、越界参数、发布失败、代次失效和线程限制。示例通过 MSVC C++17 `/Zs`，见 `sdk-example.log`。 |
| 普通 DLL 和宿主 | [探针](../../tests/plugins/ui_catalog_probe.cpp)仅通过公开表注册和接收事件。[宿主夹具](../../tests/ui_catalog_host_tests.cpp)从外部发送真实窗口消息，校验重叠顺序、放行后原生接管、双击和修饰键、捕获移出、错误取消、其他子窗口接管、重排、注销、隐藏、工程切换及卸载顺序。 |
| PMX 和 PMD 编辑回归 | `ordinary-timeline-drag-2`、`ordinary-model-timeline-drag-2`、`camera-interpolation-2` 各自的 `report.json` 均有两个退出码 0。相机和模型的跨零帧拖动、撤销重做、取消、PMM 回读及相机插值仍由宿主已有编辑路径执行。 |
| 旧头文件窗口分发 | `build/legacy-scene-dispatch-8zbyrf2x/summary.json` 中 `normal`、`nested`、`timeline-ui`、`timeline-signed-ui`、`stop` 均通过，五例均核对非输入桌面并自然退出 0。使用 MMS 和基于参考头文件编译的无清单 DLL。 |
| 声明清单 | 使用 `tools/audit_mmd_plugin_contract.py` 重新生成 `coverage.json`，与 `docs/abi/mmd-plugin-coverage.json` 的 SHA-256 同为 `713279FB0E25C7010F1B43E5B8D6C60DE87CAA72A018E56DDC497F33C2E2D89B`。2,114 项中待核查 1,456、部分实现 537、仅布局 119、已验证 2。 |

## 选择、重排和回读

在 `mms-ui-catalog-host-04/host.log` 的初始状态下，时间轴三个目标均能捕获，插值区未启用。`mms-ui-catalog-host-05/host.log` 记录了单击首个相机键后仍未进入可编辑状态的情况。选中键本身不足以断定插值控件启用。夹具随后通过原生通道下拉框选择 X 通道并重新读取目录。全程未改写选择位、控件状态或关键帧池。

`mms-ui-catalog-host-06/host.log` 的 98,650 项检查通过。随后将每档缩放下四个目标都启用加入强制断言，`mms-ui-catalog-host-07/host.log` 最终通过 98,678 项检查。主窗口 96 DPI，界面缩放依次为 100%、125%、137%、150%、175%、200% 和恢复后的 100%。每次都在标尺、网格、轨道名称列及插值区收到按下、捕获移动和松手。插件用同一版几何将局部 DIP 反算到客户区像素，逐点与窗口消息比较。插值区当前验证的是可编辑区域的坐标和路由，控制点业务编辑仍须单独验收。

最终一次向已捕获目标同步发送 8,192 条 `WM_MOUSEMOVE`，DLL 收齐，平均 3.676 微秒每条，包含主窗口分发和插件回调。窗口高度增加 64 像素并处理消息共耗时 155.072 毫秒。后者包括整个宿主的布局和消息泵，尚未分离各阶段成本。这些是本机单次样本，不能据此推断实际帧率或跨屏开销。

## 复现

从 MMS-ABI 根目录执行。测试入口会校验专用目录或非输入桌面。使用新的空目录，避免复用之前测试的插件状态。

```powershell
$b = 'build/modern'
$out = Join-Path $b ('ui-input-' + [guid]::NewGuid().ToString('N'))
$case = Join-Path $out 'mms-ui-catalog-host-check'
cmake --build $b --config Release --parallel 3 --target ui_catalog_tests ui_catalog_sdk_tests ui_catalog_c_layout ui_catalog_host_tests sidebar_resize_tests mms_plugin_edit_probe MikuMikuStudio legacy_scene_dispatch_tests native_auto_dependency
ctest --test-dir $b -C Release -V -R '^ui_catalog_(contracts|sdk_contracts|c_layout_contract)$'
New-Item -ItemType Directory -Path $case | Out-Null
Copy-Item -LiteralPath "$b/tests/ui-catalog-host/Release/ui_catalog_host_tests.exe" -Destination $case
Copy-Item -LiteralPath "$b/Release/MMDFacade.dll" -Destination $case
& "$case/ui_catalog_host_tests.exe" (Resolve-Path "$b/tests/plugins/ui_catalog/Release/ui_catalog_probe.dll").Path
$exe = "$b/tests/sidebar/Release/sidebar_resize_tests.exe"
$probe = "$b/tests/plugins/edit/Release/manager_edit_probe.dll"
$env:MMS_TEST_DISABLE_IME='1'
python.exe -B tests/plugins/run_edit_history_probe.py $exe $probe "$out/camera" --ordinary-timeline-drag-only --private-desktop
python.exe -B tests/plugins/run_edit_history_probe.py $exe $probe "$out/model" --ordinary-model-timeline-drag-only --private-desktop
python.exe -B tests/plugins/run_camera_interpolation_probe.py $exe $probe "$out/curve" --private-desktop
python.exe -B tests/plugins/run_legacy_scene_dispatch.py --build $b --private-desktop --mode normal --mode nested --mode timeline-ui --mode timeline-signed-ui --mode stop
```

## 尚未验收

现有测试能说明纯指针路由没有改变当前帧、场景修订、脏标记或历史步数。尚未计数场景求值和额外渲染帧。仍需验证同步重排重入、焦点在子控件时的 Esc、旧插件与原生插件同时截断手势、真实跨屏 DPI、浮窗、替换组件和整壳。

下一项是把受控绘制、裁剪和交互草稿接到同一几何修订，让普通插件完成预览、取消、提交和单步撤销。尚未在原版 MMD 9.32 和 MMS 上做旧插件 UI 写入与回读对照，未把本轮结果计入旧版逐声明验证。八类命中表及拖动中兼容池预览仍待完成。
