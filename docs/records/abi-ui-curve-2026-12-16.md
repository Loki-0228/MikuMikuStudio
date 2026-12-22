# 主窗口插值区的坐标与手势

这轮验证普通插件读回曲线、绑定捕获和临时绘制，以及插件放行后宿主的原生编辑。旧插件写入与普通插件主动提交曲线仍待接入。

## 契约与提供端

- [独立 C 服务](../../sdk/mms/include/mms/ui_curve.h)使用 `mms.ui.curve` 1.0。四个入口分别读取视图、命中、反查和绑定手势。x64 控制点 32 字节，视图 184，命中 32，函数表 48。未改动既有服务布局。工作区内直接查询新服务的插件为 [ui_catalog_probe](../../tests/plugins/ui_catalog_probe.cpp)。[SDK 示例](../../sdk/mms/ui-curve.md)提取后通过 MSVC C++17 语法检查。
- [组件目录](../../src/plugins/ui_catalog.cpp)显式发布曲线区域。几何、实例、工程和曲线修订都须有效。[查询](../../src/plugins/ui_curve.cpp)复核整个快照，使用实际像素边界、裁剪和宿主绘制中心。无可用区间、混合速率曲线、过期视图、外部线程、停止期间均拒绝越权使用，失败保持输出。
- [曲线发布](../../src/window/curve_publication.cpp)复用绘制遍历，保留精确的选中槽和帧序列。相同手柄切换选区后再切回，旧视图仍过期。插件命中不重新遍历键池。数值模式按当前区间刷新，手柄保留小数帧和曲线值。捕获期间的纵轴范围冻结。
- [输入](../../src/plugins/ui_input.cpp)只允许直接按下回调为同一个区域绑定一次。时间轴和插值绑定互斥。失效时先停止回放过期预览，再在输入边界取消。主窗口把首次按下先交给已授权的输入区域，放行后才由原生编辑器取得焦点和捕获。旧插件若吞掉终止消息，宿主主动丢弃仍持有的曲线手势。
- [原生数值草稿](../../src/window/animation_curve_host_ui.cpp)与速率草稿都校验场景和共同历史。速率移动只画离屏曲线，释放后重新核对选中槽和帧、通道、几何和联动状态。相机、骨骼分别用[相机规划](../../src/plugins/native_camera_interpolation.cpp)和[骨骼规划](../../src/plugins/native_bone_registration.cpp)合并同槽主柄与邻键镜像。最后一个移动点可以与松手点不同。主窗口无有效历史时拒绝编辑。无宿主运行时的独立控件夹具仍保留原有路径。

## 实测

本轮日志位于 `build/modern/ui-curve-01a26bf5/`。原版数据取自既有 `build/modern/legacy-curve-01a270bd/comparison.json` 中的 `cases.channels.controlsByStep[3..8]`，由 MMD 9.32、原版 MMDLua 和观察插件采得。本轮未重新启动原版。测试生成的 `curve-channels.vmd` 与原版输入的 SHA-256 同为 `8d5f4ce067220e9339409f43590ad7c2034e19a2e2e29577109798bf700f1aae`。逐通道对照写入本轮 `comparison.json`。

| 相机通道 | 原版与 DLL 读回的画布坐标，依次为两柄的 X、Y |
| --- | --- |
| X | 13, 71, 84, 18 |
| Y | 27, 113, 71, 27 |
| Z | 25, 51, 88, 8 |
| 旋转 | 14, 92, 97, 11 |
| 距离 | 33, 81, 83, 27 |
| 视角 | 9, 120, 88, 11 |

隔离桌面的 Release 测试宿主与普通 DLL 使用系统 96 DPI，应用缩放 100%、125%、137%、150%、175%、200% 下回归几何和输入。100% 时速率和数值各重复 16,384 次 DLL 命中。以下计数包含其他组件，耗时包含服务和插件调用开销。两次计时有波动，不能据此推断帧率变化。

| 主窗口 DLL 日志 | 通过检查 | 速率均值 | 数值均值 | 原版相机对照 |
| --- | ---: | ---: | ---: | --- |
| `mms-ui-catalog-host-08/host.log` | 131,799 | 238.3 纳秒 | 243.2 纳秒 | `comparison.json` 六通道一致 |
| 重新链接后的 `mms-ui-catalog-host-09/host.log` | 131,859 | 496.8 纳秒 | 294.8 纳秒 | `comparison-09.json` 六通道一致 |

- 数值模式从子控件焦点开始，按 Esc 取消。再次拖动越过原纵轴范围，最终手柄值从 5.346457 变为 -2.168491，撤销及重做各一次。
- 速率模式覆盖原地松手、Esc、失焦、其他窗口接管捕获、切换通道、无左键移动。两次预览后在 `(47, 58)` 松手。预览期间检查红色手柄像素、DLL 命中、原生键、作者层、历史计数、场景修订和求值标志。松手后只增加一条历史，撤销和重做校验完整键数据与作者层。
- `history-curve-write-6.log` 复现过时的重做断言。相机数值能由原生键完整表示时，重做返回成功，字节一致且没有冗余作者层。改为和独立非绑定写入对照，真正要求作者层的夹具显式创建编辑器元数据。通道可见性单独变化不再创建撤销记录。

## 定向回归

| Release 验证 | 结果 |
| --- | --- |
| `curve-reg8.log` 中 9 项 CTest | 全部通过。含 24 组组件目录共 22,423 次检查、281 次 C++ SDK 检查、独立 C 布局、原生曲线、窗口、消息、面板键、负帧与 PMX 展示组 |
| `curve-auto-8.log` | 通过骨骼手柄命中、越界钳制、释放回读和相机与骨骼联动 |
| `history-camera-interpolation-8.log` 和 `history-bone-interpolation-8.log` | 分别通过 2,079 和 2,556 次检查 |
| `history-bone-curve-sync-8.log`、`history-bone-curve-write-8.log` 和 `history-curve-write-8.log` | 分别通过 1,280、4,290 和 3,834 次检查 |
| `ordinary-timeline-drag-8.log`、`ordinary-model-timeline-drag-8.log` 和 `camera-interpolation-8.log` | PMX 与 PMD 各通过相机时间轴、骨骼时间轴和相机插值用例。覆盖正负帧拖动、PMM 重开、实际编辑插件混合撤销重做和被拒绝请求 |
| `legacy.log` | 原头文件夹具的普通分发、嵌套、时间轴、有符号帧时间轴、停用五种模式均通过。未单独复现旧插件拦截插值鼠标释放 |

构建日志保留共享目录警告 `MSB8028`。并发构建一度占用中间文件，增量重试后成功。最后一次主程序链接时默认 Release 文件仍在运行，仍保留该实例和原路径。测试目标见 `curve-build-08d.log`，主程序使用同一批 Release 库，MSBuild 只重设 `OutDir` 并关闭项目引用的重复构建，结果见 `standalone.log` 和 `standalone/MikuMikuStudio.exe`。独立链接仅用于验证产物，不包含发布包依赖。

## 复核

```powershell
cmake --build build/modern --config Release --parallel 3 --target MikuMikuStudio ui_catalog_host_tests ui_catalog_tests ui_catalog_sdk_tests ui_catalog_c_layout native_edit_history_tests animation_curve_host_tests ui_message_tests sidebar_resize_tests mms_plugin_edit_probe legacy_scene_dispatch_tests native_auto_dependency pmx_display_group_tests panel_key_tests window_interaction_tests negative_frame_tests
ctest --test-dir build/modern -C Release -V -R '^(animation_curve_host_tests|ui_catalog_(contracts|c_layout_contract|sdk_contracts)|ui_message_tests|panel_key_tests|window_interaction_tests|pmx_display_group_regressions|negative_frames)$'
& build/modern/tests/Release/ui_message_tests.exe auto-curve
foreach ($case in 'camera-interpolation','bone-interpolation','bone-curve-sync','bone-curve-write','curve-write') {
    & build/modern/tests/Release/native_edit_history_tests.exe "--$case-only"
}
```

使用[绘制验收](abi-ui-paint-2026-12-16.md)中的隔离副本运行普通 DLL。`tools/audit_mmd_plugin_contract.py` 重建结果与仓库清单 SHA-256 一致，2,114 项中待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。

## 剩余工作

下一步让获授权的普通插件用公开服务发起和提交业务草稿。还需覆盖替换面板、完整换壳、实际多显示器 DPI、原版骨骼采样、旧版写入与回读、八类命中表、跨线程快照和视觉验收。骨骼缩放共线手柄的归一化和自由曲线未编辑侧的精度需单独验证。
