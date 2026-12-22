# 时间轴与插值区的 UI 几何验收

本轮覆盖 ABI-05 的 UI-01、UI-04、UI-06、UI-07 中与界面几何相关的部分。[映射目标](../abi/mmd-plugin-goal.md)要求的旧插件写入仍待通用输入、绘制与编辑事务接入。

## 接口和实现

- [mms.ui.geometry 1.0](../../sdk/mms/include/mms/ui_geometry.h) 独立提供四个入口。公开点、快照和函数表分别为 16、96 和 48 字节。既有服务表布局未调整。本轮新增服务的直接消费者为 [UI 目录测试 DLL](../../tests/plugins/ui_catalog_probe.cpp)。
- [宿主注册](../../src/plugins/manager.cpp)与[组件目录](../../src/plugins/ui_catalog.cpp)复用原注册句柄、实例代次、工程代次和租约预算。[刷新队列](../../src/plugins/ui_refresh.cpp)在同一次加锁中返回插件控件的坐标、双 DPI 和几何修订号。原生控件按目标比较几何，标题变化不使未移动的控件过期。
- [原生组件发布](../../src/plugins/native_ui_catalog.cpp)通过生产布局取整像素矩形。时间轴区域与[点击处理](../../src/window/ui_editor_click.cpp)共用同一组半开边界，插值区沿用绘制矩形。查询和转换不枚举窗口或调用插件提供者。

## 定向结果

| 检查 | 本次证据 |
| --- | --- |
| [组件目录契约](../../tests/ui_catalog_tests.cpp) | 18 组、22,039 项。包括移动后移回、120/144/192 DPI 构造输入、负坐标、无分配单点、4096 点整批原地转换、溢出和非法重叠不改输出、同名不同实例、线程及停用释放。 |
| [C 布局](../../tests/ui_catalog_c_layout.c)和既有目录 C++ 封装 | C 调用方 pack(1) 恢复通过，C++ 目录回归 281 项通过。[CTest 日志](../../build/modern/ui-geometry-01a26bf5/ctest-final.log) |
| [普通 DLL 与真实宿主](../../tests/ui_catalog_host_tests.cpp) | 非输入桌面，82,219 项检查通过。查询 1.1 被拒绝，1.0 成功。确认时间轴第 2 列第 0 行、曲线 0 和 127 端点、负位置、重排、隐藏和过期释放。应用缩放覆盖 100%、125%、137%、150%、175%、200%，窗口实际为 96 DPI。读取期间未改场景修订、焦点、捕获或历史。[宿主日志](../../build/modern/ui-geometry-01a26bf5/mms-ui-catalog-host-03/host.log) |
| 交互回归 | PMX、PMD 各运行[相机时间轴](../../build/modern/ui-geometry-01a26bf5/ordinary-timeline-drag-1/report.json)、[模型骨骼时间轴](../../build/modern/ui-geometry-01a26bf5/ordinary-model-timeline-drag-1/report.json)和[相机插值](../../build/modern/ui-geometry-01a26bf5/camera-interpolation-1/report.json)。六例自然退出 0。拖动验证正负帧预览、取消、丢失捕获、松手单条历史、撤销重做和 PMM 重开。插值验证六通道及全选、无变化和拒绝路径。 |

每种布局下交替对网格和曲线执行 32,768 次 DLL 单点映射。八组均值为每次 140.2 至 231.4 纳秒。同次宿主窗口增高 64 像素并处理消息耗时 144.530 毫秒，包含完整窗口调整与消息泵，不能据此断言布局算法耗时或帧率变化。尚未做多机器性能对照。

## 复测

在 MMS-ABI 目录运行以下定向构建和测试。真实宿主测试只允许使用新建的 `mms-ui-catalog-host-*` 目录，测试进程自行校验非输入桌面。

```powershell
$b = 'build/modern'
$out = Join-Path $b ('ui-geometry-' + [guid]::NewGuid().ToString('N'))
$case = Join-Path $out 'mms-ui-catalog-host-check'
cmake --build $b --config Release --target ui_catalog_tests ui_catalog_sdk_tests ui_catalog_c_layout ui_catalog_host_tests mms_plugin_edit_probe sidebar_resize_tests MikuMikuStudio --parallel 3
ctest --test-dir $b -C Release --output-on-failure -R '^ui_catalog_(contracts|sdk_contracts|c_layout_contract)$'
New-Item -ItemType Directory -Path $case | Out-Null
Copy-Item -LiteralPath "$b/tests/ui-catalog-host/Release/ui_catalog_host_tests.exe" -Destination $case
Copy-Item -LiteralPath "$b/Release/MMDFacade.dll" -Destination $case
& "$case/ui_catalog_host_tests.exe" (Resolve-Path "$b/tests/plugins/ui_catalog/Release/ui_catalog_probe.dll").Path
$exe = "$b/tests/sidebar/Release/sidebar_resize_tests.exe"
$probe = "$b/tests/plugins/edit/Release/manager_edit_probe.dll"
python.exe -B tests/plugins/run_edit_history_probe.py $exe $probe "$out/camera" --ordinary-timeline-drag-only --private-desktop
python.exe -B tests/plugins/run_edit_history_probe.py $exe $probe "$out/model" --ordinary-model-timeline-drag-only --private-desktop
python.exe -B tests/plugins/run_camera_interpolation_probe.py $exe $probe "$out/curve" --private-desktop
```

最初的时间轴夹具没有启用非输入桌面设备回退，停在 Direct3D 初始化。已让两个拖动入口接受既有隔离参数，验证宿主和工作线程所在桌面后复测通过。并发构建曾遇到 `antialias.obj` 暂时不可用，后续增量构建成功。

## 保留项

本轮单独验证了 DLL 的几何路径与宿主既有的手势、编辑路径。仍需验证普通插件从公开 ABI 取得帧与轨道语义后，如何在同一几何版本下绘制、捕获、预览、取消和提交。还缺实际跨显示器 DPI、浮窗局部坐标、遮挡裁剪、模块替换、完整换壳和原版插件写入对照。旧版八张命中表及拖动中的兼容池投影亦未验收。重新运行 `tools/audit_mmd_plugin_contract.py` 后清单与原文件的 SHA-256 一致，2,114 项逐声明状态未变。
