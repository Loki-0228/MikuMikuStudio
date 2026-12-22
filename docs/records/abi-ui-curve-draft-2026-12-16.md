# 普通插件接管插值手柄

本文记录指针草稿初次验收时的布局。当前唯一的 1.0 表已整合[曲线参数编辑](abi-ui-curve-parameters-2026-12-16.md)，完整表为 88 字节，插件按现行 SDK 重新编译。

本轮面向主窗口的相机和骨骼插值组件。普通原生 DLL 从 [`mms.ui.curve`](../../sdk/mms/ui-curve.md) 获取手柄，通过 [`mms.ui.curve.edit` 1.0](../../sdk/mms/ui-curve-edit.md) 在自己的指针回调中决定落点，宿主在回调结束后处理预览和最终提交。[上一轮](abi-ui-curve-2026-12-16.md)的原生编辑器放行路径继续独立回归。

## 行为边界

- [新服务](../../sdk/mms/include/mms/ui_curve_edit.h)为独立的 1.0 表，x64 大小 64 字节，六个入口从偏移 16 到 56。已有 UI 表布局保持不变。[服务查询](../../src/plugins/manager.cpp)检查清单中的 `ui.curve.edit` 能力声明。声明只用于选择所需功能，不能代替指针事件授权。工作区内直接查询新表的插件为 [ui_catalog_probe](../../tests/plugins/ui_catalog_probe.cpp)。
- [路由](../../src/plugins/ui_input.cpp)核对 UI 线程、调用者、直接回调、所属输入区域、捕获请求、绑定视图和真实手柄。草稿只能在成功接管手势后生效。每个客户仅保留最近一次操作的结果。不能用同名客户、其他区域、过期句柄、工作线程或回调外调用提交。
- [业务来源](../../src/window/curve_publication.cpp)冻结工程、键池、选区修订、几何和共同历史。活动草稿拒绝冲突的共同历史写入。每次移动在回调退出后取最后一次有效请求。速率预览只更新控制点和离屏画布，[数值预览](../../src/window/animation_curve_host_ui.cpp)只重算当前区间的两个端点，使用冻结的纵轴。`readView` 继续反映已提交的曲线，`readDraft` 反映应用约束后的位置。
- `UP` 回调要再次给出最终位置和提交请求。回调错误、丢失捕获、切换通道、漏交最终位置、漏提交、失效或取消都会放弃写入。释放捕获同步进入 `WM_CANCELMODE` 时仍可撤销已排队的请求。宿主重读真实选区和源对象后才提交共同历史，原地松手不增加历史。`readResult` 区分排队、取消和实际提交结果。

## 真实 DLL 与模型

测试产物位于 `build/modern/ui-curve-draft-01a26bf5/`。用 [隔离桌面运行器](../../tests/plugins/run_ui_curve_edit_probe.py) 生成含可移动骨骼的 PMX 和 PMD。两种格式分别在独立目录运行相机与[骨骼用例](../../tests/ui_curve_model_checks.inc)。宿主负责输入测试和读取结果，插件只接收正式 ABI 值和不透明句柄。

| 用例 | 插件实际提交的速率出柄 | 插件实际提交的数值入柄 |
| --- | --- | --- |
| 相机 X | (40, 72) | 第 20.5 帧，值 9.25 |
| PMX 和 PMD 骨骼 X | (40, 72) | 第 7.5 帧，值 2.5 |

原始指针刻意偏离吸附网格。测试 DLL 把速率吸附到 4 格，数值吸附到 1/4 单位。主程序按独立计算核对有效坐标、画布手柄、场景标志、作者数据和原生键。每次实际修改只产生一个对应的历史节点。模型夹具结束时保留一次未提交的骨骼拖动，插件在关闭事件中检查停用取消和终态。

### 发现和修复

`models-05.log` 中两种模型的数值编辑均将选中键数量从 1 改成 2。原有自由曲线镜像写入把每一帧都标为选中。现在[共同历史写入](../../src/plugins/native_bone_curve_write.cpp)和[独立写入](../../src/animation/bone_curve.cpp)在帧集合不变时逐帧保留原标记。帧集合变化的整轨替换仍沿用原有选中行为。`models-06.log` 开始两种模型均通过。

### 计时与检查

每个进程对相机两种模式各发送 1,024 次交替位置的移动，测量同步指针分发、插件命中与吸附、草稿更新及离屏画布绘制。检查末次生效值、红色手柄像素、场景求值标志和历史计数。表中为单次移动均值，包含测量夹具的开销，不含屏幕呈现。不同进程计时有波动，不用于推断模型格式差异或帧率。

| `summary.json` 所在目录 | 夹具 | 速率微秒 | 数值微秒 | 整个宿主用例的检查次数 |
| --- | --- | ---: | ---: | ---: |
| `models-07` | PMX | 35.97 | 56.80 | 133,840 |
| `models-07` | PMD | 42.56 | 41.65 | 133,843 |
| `models-09` | PMX | 33.22 | 40.63 | 133,827 |
| `models-09` | PMD | 61.70 | 34.65 | 133,855 |

## 构建与复核

```powershell
cmake --build build/modern --config Release --parallel 3 --target ui_catalog_c_layout ui_catalog_sdk_tests ui_catalog_tests ui_catalog_host_tests animation_curve_host_tests ui_message_tests native_edit_history_tests bone_curve_tests bone_curve_copy_tests bone_curve_sampling_tests legacy_bone_curve_history_tests legacy_scene_dispatch_tests native_auto_dependency MikuMikuStudio
ctest --test-dir build/modern -C Release -V -R '^(animation_curve_host_tests|ui_message_tests|ui_catalog_(contracts|sdk_contracts|c_layout_contract)|bone_curve_tests|bone_curve_copy_tests|bone_curve_sampling_tests|legacy_bone_curve_history_tests)$'
& build/modern/tests/Release/ui_message_tests.exe auto-curve
foreach ($case in 'camera-interpolation','bone-interpolation','bone-curve-sync','bone-curve-write','curve-write') {
    & build/modern/tests/Release/native_edit_history_tests.exe "--$case-only"
}
python -B tests/plugins/run_ui_curve_edit_probe.py --build build/modern --output build/modern/ui-curve-draft-01a26bf5/models-recheck
python -B tests/plugins/run_legacy_scene_dispatch.py --build build/modern --private-desktop --mode normal --mode nested --mode timeline-ui --mode timeline-signed-ui --mode stop
```

重新运行模型夹具时使用新目录。`draft-build-02.log` 记录中间文件被占用。`draft-build-07.log` 记录了同时修改中的渲染模块签名不匹配。保留其他工作区修改后，`draft-build-08.log` 和 `draft-build-09.log` 的增量构建通过，包括默认 Release 主程序。仍有共享中间目录的 `MSB8028` 警告。

- `draft-reg8.log` 的九项定向测试通过，含 25 组组件目录共 22,721 次检查、281 次 C++ SDK 检查和独立 C 布局。SDK 示例另用 MSVC C++17 语法检查。`curve-auto-09.log` 通过原生手柄与相邻键联动。`legacy.log` 的五种旧头文件插件分发模式均在非输入桌面通过。
- `history-*-08.log` 的相机插值、骨骼插值、骨骼曲线同步、骨骼曲线写入和全局曲线写入分别通过 2,079、2,556、1,280、4,309 和 3,834 次检查。骨骼曲线写入新增非布尔选中标记在共同历史与独立写入中的保留检查。
- `comparison-07-pmx.json`、`comparison-07-pmd.json`、`comparison-09-pmx.json`、`comparison-09-pmd.json` 均确认输入 VMD 的 SHA-256 和六通道初始画布坐标与原版 9.32 存档一致。原版依据为 `legacy-curve-01a270bd/comparison.json` 中的 `cases.channels`，本轮未重新运行原版或验证旧写入。
- `tools/audit_mmd_plugin_contract.py` 重建结果与仓库清单一致。2,114 项中待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。

## 尚未覆盖

当前实时预览只覆盖插值画布。仍需独立验证三维视口跟随、时间轴业务草稿、重排中的编辑、跨屏 DPI、替换组件、完整换壳及视觉效果。旧坐标写入、原版骨骼操作、八类命中表和后台快照继续保留。

下一项时间轴拖动已有[原生规划](../../src/animation/negative_bound_drag.inc)，会冻结全局或模型键池、负帧集合和历史版本，并处理零帧和相邻键冲突。`BeginBoundDrag` 和移动规划都检查共同历史，必须在只读回调结束后调用。对外还需区分空单元、可见键和实际被选中的键，并保证插件更新预览时不提前提交。
