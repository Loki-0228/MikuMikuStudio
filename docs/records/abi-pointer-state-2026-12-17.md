# 滚轮误触与编辑器鼠标坐标

2026 年 12 月 17 日，Windows x64 Release。涉及 UI-04、UI-07、ABI-05。窗口测试使用非输入桌面上的 Win32 控件和合成消息。没有移动用户的系统光标。

## 滚轮分流

[主窗与分离视口](../../src/window/ui_notify.cpp)原先将屏幕原点直接视为无坐标消息。[选择框辅助函数](../../sdk/mms/include/mms/win32_trackbar.hpp)也只识别原生轨道条和独立滚动条。浮窗使用自绘范围条时，焦点可能留在底下的选择框或视口。修复后按消息的有符号屏幕点检查命中，检查同线程工具浮窗的遮挡与捕获。屏幕原点在客户区外且没有遮挡时仍接受旧的无坐标消息。滚动条按下、拖动和释放保留原生处理。

| 场景 | 复现与修复 | 定向验证 |
| --- | --- | --- |
| 主窗与分离视口 | [修复前](../../build/modern/pointer-state-01a26bf5/slider-red.log)坐标 (0,0) 的真实滑块和 (318,223) 的自绘浮窗均未拦截。 | [修复后](../../build/modern/pointer-state-01a26bf5/slider-green.log)两个窗口均拦截，浮窗拖出边界也不影响底下视口。PMX、PMD 各 14 个控件、112 次滚轮和 5 次拖动释放，检查数值、重绘、捕获、撤销和恢复。 |
| 焦点在表情选择框 | [复现](../../build/modern/pointer-state-01a26bf5/morphwheel-red-retry.log)覆盖启动按钮、直接送到选择框、拖出浮窗。 | [255 项通过](../../build/modern/pointer-state-01a26bf5/morphwheel-main-retry.log)，移开遮挡后正常操作仍只切换一次。 |
| H.264 编码设置 | [修复前](../../build/modern/pointer-state-01a26bf5/encoder-red-retry.log)拖动滚动条时，选项从 1 变为 2，页位置从 0 变为 1。[设置页](../../src/app/mf_h264_recorder.cpp)还把行号当成像素。 | [13 项通过](../../build/modern/pointer-state-01a26bf5/encoder-main-retry.log)。焦点停留在选择框时，指针在滚动条上只滚页面，行位置与拇指同步。按下时两者都不变，释放后按行移动 32 或 64 像素。 |
| Alembic 导出与网格烘焙 | [对象列表与父窗](../../src/window/alembic_export_dialog.cpp)按可见区域、捕获和滚轮方向分流，防止裁切后的列表抢走页面滚动。 | [两种实际对话框](../../build/modern/pointer-state-01a26bf5/alembic-export-retry.log)均检查捕获、越界、释放、反向滚动和原生行滚动。 |

[物理、侧栏、工作区与曲线](../../build/modern/pointer-state-01a26bf5/private-related.log)覆盖物理参数 1289 项、高级烘焙页 32 次拦截和 4 次正常切换、侧栏 3201 项、面板状态 626 项、自绘面板 2265 项、范围条 48 项和通道树。受共用 Win32 头影响的[路径追踪](../../build/modern/pointer-state-01a26bf5/pt-green-retry.log)、[MMV](../../build/modern/pointer-state-01a26bf5/mmv-wheel.log)、[PhysX](../../build/modern/pointer-state-01a26bf5/physx-wheel.log)均已增量重编并验证。[PhysX 卸载](../../build/modern/pointer-state-01a26bf5/physx-unload.log)250 轮前后句柄数均为 71。实体滚轮、触控板、跨屏 DPI 和第三方替换壳仍待实测。

## 只读编辑器采样

原生插件的区域回调有事件位置、组件身份和几何修订。原版插件还能在回调之外读取编辑器保留的位置与位移基准。两者可在拖动中分离。此前这四个值由兼容层直接从宿主字段表取出。

新增 [`mms.ui.pointer` 1.0](../../sdk/mms/include/mms/ui_pointer.h) 的 `readState`。函数表和快照各 24 字节，未改动其他服务的布局。[提供端](../../src/plugins/integration.cpp)只取编辑器样本，[目录](../../src/plugins/ui_catalog.cpp)校验所属客户端和 UI 线程。普通插件可按 [SDK 示例](../../sdk/mms/ui-input.md#编辑器鼠标采样)读回四个有符号像素值，不获得事件订阅、焦点、捕获或写入权。

[Facade 原生客户端](../../src/legacy_adapter/native_scene.cpp)仅缓存当前实例的合法函数表。场景会话和只读桥通过同一服务构造[兼容侧私有快照](../../src/plugins/legacy_scene_memory.cpp)。依次转换为 `mouse_x`、`mouse_y`、`pre_mouse_x`、`pre_mouse_y`，服务不可用或返回不合法时拒绝候选。后台读者不调用宿主服务，保留此前发布的快照。没有对旧坐标开放写入。

- [八个隔离与布局测试](../../build/modern/pointer-state-01a26bf5/ctest-pointer.log)和[两个 SDK 契约测试](../../build/modern/pointer-state-01a26bf5/ctest-services.log)通过。校验负数、超出 16 位、前后值不同、重入、停用、错误输出和刷新隔离。直接字段表减少四项。[目录测试](../../build/modern/pointer-state-01a26bf5/catalog-green-retry.log)通过 44 例、26279 项检查，含读取路径零分配断言。
- [14 组 DLL 夹具](../../build/modern/pointer-state-01a26bf5/ui-final/summary.json)通过。PMX、PMD、安全 UI 和关闭工作区四组各读取 16384 次，含跨 DLL 返回与结果比较，分别为 21.9、16.3、12.8、14.2 ns/次。单机样本不设性能阈值。
- [原版与本次构建逐包对照](../../build/modern/pointer-state-01a26bf5/pointer.json)使用 MMD 9.32 留存的原版 MMDLua 管道包，与本次 [Release](../../build/modern/pointer-state-01a26bf5/build-release.log) 上同一插件的后台包比较。五次换行、六次按下或拖动与释放、六次批量操作和十次反复选中，共 27 组四项均一致。协议先发类型再发四个整数。未比对不受控的启动位置和工程重置。另用只读参考头插件核对五个换行位置、五个含负数和原点的移动，以及默认和缩窗下四次曲线拖动。手柄预览已移动时，两组编辑器位置均停在按下点。
- 对照命令在 MMS-ABI 根目录运行。需要保留归档报告指向的原始管道包和本次输出目录。

```powershell
python -B tests/plugins/compare_pointer_state.py --rows build/modern/legacy-curve-01a270bd/stock-rowposted.json --selection build/modern/legacy-selection-01a270bd --run build/modern/pointer-state-01a26bf5 --reference ../refs/mmd_plugin.h --output build/modern/pointer-state-01a26bf5/pointer.json
```

原版在隔离桌面上创建 Direct3D 设备的[已知限制](abi-curve-rate-state-2026-12-17.md)仍在。本次原版数据来自既有记录。四个字段维持部分实现，原版窗口切换、瞬时更新顺序、原生手柄拖动及旧坐标双向映射仍待验证。后续优先检查四个全局行标志与时间轴选择服务的关系。
