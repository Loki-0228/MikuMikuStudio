# 组件绘制与指针预览验收

2026-12-16，Windows x64 Release。接续[几何](abi-ui-geometry-2026-12-16.md)与[输入](abi-ui-input-2026-12-16.md)，本轮让普通 DLL 在主窗口时间轴和插值区绘制可撤回的图形。覆盖 UI-01、UI-04 的部分验收条件。旧坐标写入尚未接线。

## 公开契约与宿主

- [`mms.ui.paint` 1.0](../../sdk/mms/include/mms/ui_paint.h) 提供 `createLayer`、`submit`、`destroyLayer` 和指针回调专用的 `preview`。[SDK 用法和预算](../../sdk/mms/ui-paint.md)包括局部坐标、颜色格式、裁剪、无效句柄与过期处理。命令、列表、函数表分别为 40、64、48 字节。未改变已有服务的表布局。工作区直接调用方是普通目录探针和契约测试，外部插件没有引用新增契约。
- [原生目录](../../src/plugins/native_ui_catalog.cpp)明确授予标尺、网格、轨道名称列和插值区绘制权限。读取几何、绘制与指针授权独立。目标实例、工程代次、精确客户区像素边界和几何修订复用[同一目录](../../src/plugins/ui_catalog.cpp)。旧目标失效后不能把图层转给其他组件。
- [绘制实现](../../src/plugins/ui_paint.cpp)先校验整批指令和工作量，再在独立缓冲上生成可回放的预乘 BGRA 图像。只覆盖裁剪后的有效包围盒。长线按主轴的可见区间迭代。小图像可复用同尺寸的暂存位图。失败保留原内容，空列表清除。持久层按创建顺序合成，临时图形在最上方。
- [输入路由](../../src/plugins/ui_input.cpp)只允许当前插件在自己区域的直接按下或移动回调中暂存预览。按下须成功取得捕获后才发布。放行、失败、捕获丢失、取消、松手、过期及卸载时撤掉临时图形。手势授权不包含持久层写入或业务编辑。
- [刷新队列](../../src/plugins/ui_refresh.cpp)只对旧、新损伤范围异步失效，沿同一轴连续移动时合并相接的矩形。主窗口热点保持原生观察项身份，不伪装成可写的插件注册控件。[窗口绘制](../../src/window/wm_paint.cpp)在原生时间轴和插值位图后回放，保留子窗口与视口剪裁。分数缩放下补齐原位图漏画的右侧和底侧边缘。判断视口曝光时使用实际更新区域，避免两个相距较远的矩形之间夹着的视口被误刷。

## 运行结果

本机证据位于 `build/modern/ui-paint-01a26bf5/`，桌面测试在独立的非输入桌面执行。

| 范围 | 可复核结果 |
| --- | --- |
| 定向契约 | `ctest.log` 三项通过。目录 21 组 22,267 项，C++ SDK 281 项，独立 C 结构与打包检查通过。包括 144 DPI 和负原点的合成目录、错客户端、错误线程、拒绝只读回调修改、首次分配失败、超量覆盖、超长线段、过期、重排、隐藏、回收。`sdk-example.log` 为公开示例的 C++17 语法检查。 |
| 真实 DLL 和主窗口 | [DLL 探针](../../tests/plugins/ui_catalog_probe.cpp)通过公开服务提交图形。[宿主夹具](../../tests/ui_catalog_host_tests.cpp)负责发送窗口消息与读回可见客户区像素。`mms-ui-catalog-host-04/host.log` 通过 99,097 项检查。验证创建顺序、半透明叠加、线条及矩形裁剪、提交后修改原数组、尾部非法指令拒收、清空与销毁恢复，以及工程切换清除旧层。 |
| 手势与重排 | 主窗口实际 96 DPI。应用缩放 100%、125%、137%、150%、175%、200% 及恢复后 100%。四个目标均有实际输入回读，网格和相机 X 通道插值区额外检查按下显示与松手恢复的像素。网格另查未被子控件遮挡的边缘。放行后另一区域捕获、Esc、已暂存后回调报错、几何失效和停用前的活动预览均有覆盖。 |
| 场景隔离 | 正对照使一个真实视口像素失效，曝光计数增加一次。随后把时间轴损伤和底栏损伤合并，外接框跨过视口，曝光计数保持不变。10 次同步绘制期间 `FrameDriver`、场景、效果、物理、呈现、设备重置均无增量。场景修订、工程代次、当前帧、脏标记和历史步数未变。计数范围限同步窗口路径，本夹具未启用完整应用的异步帧循环。 |
| 高频采样 | 1,024 次 DLL 捕获移动并提交临时图形，平均 9.729 微秒每条，计时截止于异步重绘之前。单独 8,192 次无绘制的捕获移动平均 5.437 微秒。窗口增高 64 像素和消息泵共 177.841 毫秒。两组手势轨迹不同，单次样本无法分离绘制净成本或推算实际帧率。 |
| 编辑回归 | `ordinary-timeline-drag-1`、`ordinary-model-timeline-drag-1`、`camera-interpolation-1` 的 `report.json` 各含 PMX、PMD 两例，均退出 0。覆盖已有相机与模型时间轴拖动、取消、历史、PMM 回读及相机插值。此处业务变更由原有编辑路径完成。 |
| 旧头文件分发 | `build/legacy-scene-dispatch-733_lmmq/summary.json` 的 `normal`、`nested`、`timeline-ui`、`timeline-signed-ui`、`stop` 五例均确认非输入桌面并通过。使用 MMS 和参考头文件 DLL，未在原版 MMD 9.32 做插件 UI 写入对照。 |

第一轮链接时共享构建目录的 `ui_registry.obj` 暂时不可用，后续增量构建成功。`mms-ui-catalog-host-02/host.log` 曾记录曝光计数增加，定位为测试把跨视口的外接框用于下一次强制重绘。分开保存真实损伤和外接框后，保留正对照与分离区域断言，第三、四轮均通过。构建日志包含已有的 MSB8028 共享中间目录警告和数字键盘测试 C4805 警告。

`paint-final.log` 已生成 Release 主程序、目录插件、目录宿主、编辑夹具和契约目标。随后构建旧消息夹具的依赖时，渲染源码引用了缺失的 `outline_visible_dx9.hpp` 和 `outline_visible_shader.hpp`。`paint-legacy-link.log` 记录复用本轮已产出的宿主库、关闭依赖重建并单独编译链接旧头文件分发夹具的结果。没有修改其他任务的渲染实现。

随后共享渲染源码移除了两处引用。恢复正常依赖构建时先后遇到 `native_mesh.obj` 和 `sidebar_resize_tests.exe` 占用。待共享目录的链接结束后，`paint-relink.log` 中所有相关目标按正常依赖增量生成。重新执行 `mms-ui-catalog-host-05/host.log`、三份 `*-2/report.json` 和 `build/legacy-scene-dispatch-7hb1qzk9/summary.json` 均通过。另见[跨区布局修复后的回归](abi-ui-layout-mounts-2026-12-16.md)。

## 复现与边界

在 MMS-ABI 根目录使用 Release 增量目标。以下命令用于依赖完整的工作区。每次使用全新的宿主副本，避免测试包和用户安装相互影响。

```powershell
$b = 'build/modern'
$case = Join-Path $b ('mms-ui-catalog-host-' + [guid]::NewGuid().ToString('N'))
cmake --build $b --config Release --parallel 3 --target ui_catalog_tests ui_catalog_c_layout ui_catalog_sdk_tests ui_catalog_host_tests MikuMikuStudio sidebar_resize_tests mms_plugin_edit_probe legacy_scene_dispatch_tests native_auto_dependency
ctest --test-dir $b -C Release -V -R '^ui_catalog_(contracts|sdk_contracts|c_layout_contract)$'
New-Item -ItemType Directory -Path $case | Out-Null
Copy-Item -LiteralPath "$b/tests/ui-catalog-host/Release/ui_catalog_host_tests.exe" -Destination $case
Copy-Item -LiteralPath "$b/Release/MMDFacade.dll" -Destination $case
& "$case/ui_catalog_host_tests.exe" (Resolve-Path "$b/tests/plugins/ui_catalog/Release/ui_catalog_probe.dll").Path
```

六例编辑与五例旧消息分发沿用[输入验收的复现命令](abi-ui-input-2026-12-16.md#复现)。本轮重跑 `tools/audit_mmd_plugin_contract.py` 生成的 `coverage.json` 与仓库清单 SHA-256 均为 `713279FB0E25C7010F1B43E5B8D6C60DE87CAA72A018E56DDC497F33C2E2D89B`。旧版声明 2,114 项中已验证 2、仅布局 119、部分实现 537、待核查 1,456。

下一项需处理[时间轴视图](../../sdk/mms/include/mms/timeline.h)与组件几何的关联。当前 `readView` 可以读起始帧、列数、滚动位置和稀疏键，但缺少与一次命中操作关联的视图修订。滚动或切换选区时组件外框可能完全不变。要在受控编辑前校验帧、轨道、通道、控制点与业务版本，再对照预览、取消、提交及单步撤销。八类旧命中表、旧坐标双向实测、异步帧调度、跨屏 DPI、资源绘制、浮窗、模块替换、整壳和视觉对照仍待验收。
