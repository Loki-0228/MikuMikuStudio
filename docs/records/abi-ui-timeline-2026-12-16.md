# 时间轴坐标与轨道身份验收

2026-12-16，Windows x64 Release。对应 UI-01、UI-04 中主窗口原生编辑器的命中、绘制和输入失效部分。旧插件写入仍须等待相应业务草稿和历史验收。

## 接口与数据来源

- [C 契约](../../sdk/mms/include/mms/ui_timeline.h)只新增 `mms.ui.timeline` 1.0。视图、单元、函数表为 88、72、48 字节。`readView`、`hitTest`、`locate`、`bindPointer` 均只允许 UI 线程使用。既有 `mms.timeline` 键数据表及其他 ABI 布局保持不变。直接调用方是[普通 DLL](../../tests/plugins/ui_catalog_probe.cpp)和契约测试。工作区检索未发现其他插件引用新头文件或服务。新增 [SDK 示例](../../sdk/mms/ui-timeline.md)通过 MSVC C++17 语法检查。
- [布局提供端](../../src/plugins/integration.cpp)按 `MainPanelLayout` 逐个转换内部分隔线。[主窗口目录](../../src/plugins/native_ui_catalog.cpp)在发布时裁掉客户区外的列和行，保留组件原点。几何修订包括分隔线和可视终点，外框不变时也能发现内部重排。[查询实现](../../src/plugins/ui_catalog.cpp)用局部 DIP 二分定位，反查使用同一端点。每次命中不分配堆内存，不遍历键池或重建轨道表。
- [横向滚动](../../include/mikumikustudio/timeline_scroll.hpp)在原生首帧实际改变时递增，覆盖滚动条、步进、播放、双击、帧率修正、重置、VSQ、PMM 两版读取和有符号时间轴恢复。时钟属于当前 UI 线程，服务另核对目标、实例、工程和实际首帧。一个线程上若有多个编辑器，任一横滚会保守地使该线程的旧视图失效。
- [可视轨道](../../src/window/ui_panel_sweep.cpp)随原生标签构建，在 `PanelPaint` 之前发布。包含固定四行、附件、模型根骨、显示行、骨、表情、折叠或展开的组和空行。相同重绘不更新版本。纵滚、换模型、归属变化或同槽替换会更新版本。已提交对象修改但尚未重建列表时拒绝读取。模型或附件槽和行索引仅在该视图中有效。
- [捕获](../../src/plugins/ui_input.cpp)允许直接按下回调绑定一次，不能靠第二次绑定改变手势目标。重绘时[临时图层](../../src/plugins/ui_paint.cpp)跳过过期视图，不在 `WM_PAINT` 中调用插件。后续输入或验证发送一次过期取消。持久层仍由插件根据新视图更新。
- 原生时间轴仅在点击和框选的明确范围操作中处理聚合选择。刷新不再清掉 Ctrl 切换以外的帧。表情点击、可见键和负帧投影共用[有效行范围与类型判断](../../include/mikumikustudio/morph_display_rows.hpp)，分清同样编码为 `-999` 的表情 998、组头和空行。

## 定向验收

本机日志以 `build/modern/ui-editor-01a26bf5/` 为根。主窗口探针使用新建的专用宿主目录和非输入桌面。其他测试各自使用独立夹具。

| 记录 | 结果 |
| --- | --- |
| `editor-verified.log` | 9 项 CTest 通过。目录后端 22 组 22,308 项、C++ SDK 281 项、C 结构打包、窗口交互、面板关键帧、PMX 展示组、负帧、帧率修正、窗口消息。合成目录覆盖 144 DPI、负原点、相邻浮点值、裁剪、最大合法帧、列数收缩、无堆分配反查、忙时输出保留与项目失效。 |
| `mms-ui-catalog-host-05/host.log` | 真实宿主和普通 DLL 通过 122,628 项检查。客户区 DPI 96，应用缩放 100%、125%、137%、150%、175%、200% 后回到 100%。各轴逐像素对照原生命中和逆向矩形。窄窗网格原宽 136 DIP，仅 104 DIP 可见，公开 8 列。真实附件行 4 随垂直滚动对应槽 0、1、0。验证工作线程拒绝、解绑、重绘先于移动、无场景和历史增量。 |
| 同一宿主计时 | 每档经 DLL 调用 `hitTest` 16,384 次，7 组平均耗时为 210.7、381.8、244.2、159.9、156.4、169.6、191.7 纳秒/次。一次窗口调整及消息泵共 183.446 毫秒。仅为本机样本，包含宿主其他工作，未做前后对照。 |
| `editor-pmx3.log` 和 `editor-verified.log` | 真实模型的原生行表和选择路径 98 项通过。根骨、显示、混合组、重复表情、收起展开、重绘和纵滚往返。现代版 Shift 选范围、Ctrl 切换。表情 998 另用结构夹具验证。 |
| 三份 `*-2/report.json` | `ordinary-timeline-drag`、`ordinary-model-timeline-drag`、`camera-interpolation` 各 PMX、PMD 两例通过。覆盖有符号跨零拖动、取消、历史、PMM 重开、相机曲线与插件混合撤销重做。`editor-messages-curve.log` 另测内置速率控制点、邻帧联动和边界。 |
| `legacy.log` | 旧头文件消息夹具 normal、nested、timeline-ui、timeline-signed-ui、stop 五例通过，报告 `build/legacy-scene-dispatch-l2hgh7lz/summary.json`。 |

### 原版坐标对照

复用 `build/modern/legacy-hit-observer-01a26bf5/` 中原版 9.32 的 `steps.py`、`origbatch/result.json` 和 `origbatch/readout.txt`。原始采样由 MMDLua 与进程内只读观察插件取得，当前轮未重启原版。原版 `view_left_frame` 为 0。以同一组客户区像素通过真实 DLL 的 `geometry.mapPoints`、`timeline.hitTest` 做两次 100% 布局对照，`comparison.json` 的 8 次读数均吻合。

| 原版步骤 | 客户区像素 | 原版槽 | 原版帧 | MMS 帧及行 |
| --- | --- | --- | --- | --- |
| 零帧锚点 | 106, 167 | 0 | 0 | 0，行 0 |
| 按下 | 158, 167 | 1 | 4 | 4，行 0 |
| 移动 | 184, 167 | 1 | 6 | 6，行 0 |
| 返回 | 158, 167 | 1 | 4 | 4，行 0 |

只比较点所在的轨道和帧。原版槽 1 在拖动期间临时改变帧号，MMS 坐标测试没有复制该键池。原版的空列、零号槽、冲突优先顺序和其他轨道尚需按键数据独立验收。

### 失败与修复

- `mms-ui-catalog-host-02/host.log` 复现删除附件后消息泵尚未处理时仍命中旧槽 0。增加对象操作和待刷新检查后，旧查询先返回 `BUSY`，刷新后返回 `STALE`，输出均不变。
- 初版 PMX 夹具仍以 Shift 切换。按现代版实际修饰键纠正后，`editor-pmx2.log` 暴露 Ctrl 切换时纯重绘清空其他帧。将范围操作与重绘分开后，折叠单元增减、重复行和其他帧保留均通过。
- 帧率测试独立链接缺失文本解码实现，改为链接生产解码源。现代版附件删除消息测试缺少历史和依赖控件，补齐绑定并验证取消后历史为空。共享目录首次链接遇到 `LNK1104`，正常依赖的增量重试 `editor-final-retry.log` 成功。保留现有 `MSB8028` 中间目录警告。

## 复核与未完项

```powershell
cmake --build build/modern --config Release --parallel 3 --target ui_catalog_tests ui_catalog_c_layout ui_catalog_sdk_tests ui_catalog_host_tests pmx_display_group_tests frame_rate_correction_tests negative_frame_tests window_interaction_tests panel_key_tests ui_message_tests MikuMikuStudio sidebar_resize_tests mms_plugin_edit_probe legacy_scene_dispatch_tests native_auto_dependency
ctest --test-dir build/modern -C Release -V -R '^(window_interaction_tests|panel_key_tests|ui_message_tests|negative_frames|frame_rate_correction_tests|pmx_display_group_regressions|ui_catalog_(contracts|sdk_contracts|c_layout_contract))$'
& build/modern/tests/Release/ui_message_tests.exe auto-curve
```

实际 DLL 使用[组件绘制验收](abi-ui-paint-2026-12-16.md)所列的隔离副本命令。`tools/audit_mmd_plugin_contract.py` 重建的清单与仓库 SHA-256 一致，2,114 项中待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。

仍缺普通插件驱动的业务草稿与单步撤销、插值速率和数值曲线统一命中、真实跨屏 DPI、替换面板和整壳、视觉对照、旧插件坐标双向写入及八类命中表和跨线程快照。视图修订仅描述坐标和轨道，业务内容与选区必须独立验证。
