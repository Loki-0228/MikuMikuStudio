# 插件通过数值输入编辑曲线

本轮按[主动审查 ABI 能力](../abi/mmd-plugin-goal.md)验证一个操作。插件用自己的数值框修改当前插值手柄，预览有效值，确认一次或放弃，不能要求用户先在原生画布按下手柄。需求关联 UI-04、UI-07、ANI-01 和 EDIT-02。

## 缺口与修复

[指针草稿](../../src/plugins/ui_input.cpp)需要真实的 `DOWN`、已绑定区域和捕获。[求值服务](../../sdk/mms/include/mms/evaluation.h)能替换骨骼运动范围与相机曲线，[编辑服务](../../sdk/mms/include/mms/edit.h)能暂存运动批次。两者没有提供当前插值选区、手柄及联动状态的统一参数操作。原版 `edit_interpolation_curve` 表达翻转 Y 的四个画布字节，无法表示绝对帧上的小数落点和权重。本轮新增的是 MMS 能力。

- [公开表](../../sdk/mms/include/mms/ui_curve_edit.h)在唯一 1.0 中扩展为 88 字节。新增 `readParameters`、`previewParameter`、`applyParameter`。完整的 160 字节参数快照包含工程代次、场景及曲线修订、轨道与通道、选区计数、端点、精确手柄和原始权重。旧尺寸及其他版本均被拒绝。现有指针调用仍需捕获。工作区直接查询此表的插件是 [ui_catalog_probe](../../tests/plugins/ui_catalog_probe.cpp)。
- [路由](../../src/plugins/ui_curve_parameters.hpp)检查 `ui.curve.edit` 和 `ui.curve.parameters`、活动客户端、UI 线程、当前选区以及完整快照。预览只返回有效落点。高频预览无需分配事务，显示和取消由插件处理。与指针共用 [FitHandle](../../src/animation/animation_curve.cpp) 计算时间权重与邻柄限制，避免通过像素或大帧号反算原始权重。
- [直接命令](../../src/plugins/ui_registry.cpp)每次只接受一份请求。只读重入、属性暂存和其他客户端不继承命令权限。[宿主](../../src/plugins/manager.cpp)在请求和提交边界拒绝渲染、存储、已有编辑和嵌套任务的冲突。回调失败丢弃请求。成功退出后再查业务来源并以 [Rate 或 Value 后端](../../src/window/curve_publication.cpp)写入。`mms.ui.invoke` 返回最终结果。相同值不增加历史。完整示例见[数值框接入](../../sdk/mms/ui-curve-parameters.md)。

## 编辑与文件往返

| 修复前的独立复现 | 修复及复核 |
| --- | --- |
| `scale-03pre.log` 的三个缩放目标均失败。手柄 (40,40) 与 (107,107) 同在对角线上，读回却变成 (20,20) 与 (107,107)。单位缩放矩阵会进一步导致整个曲线记录被省略。 | [稀疏表](../../src/model/bone_scale.cpp)和 [PMM/VMD 编解码](../../src/io/bone_scale_io.cpp)只省略精确的默认控制点，时间映射仍为直线。原生读回、剪贴板、PMM/VMD 记录和实际 VMD 写出检查通过，见 `param-ctr-04.log`。 |
| `mirror-05pre.log` 的相机与骨骼检查都失败。自由曲线以线性插值保存时，向原生键投影会直接采用默认控制点。 | [共用转换](../../src/animation/linear_curve_controls.hpp)在权重精确对应原生字节时保留对角线上的控制点，普通三分之一权重继续使用原生默认值。`mirror-06.log` 的两项回归通过。 |
| `history-bone-vmd-curves-10.log` 回归失败。偏移 7 帧导入后已有 7、17、27 三个选中键，附带的骨骼曲线又把补出的零帧选中。 | [导入规划](../../src/plugins/native_bone_registration.cpp)在帧集合不变时沿用标准导入给出的标记。加入零帧、每个导入帧和链尾断言，保留完整键池对照。`history-bone-vmd-curves-12.log` 共 27,129 项检查通过，含单骨、多骨、偏移、分配失败和历史往返。 |

## 普通 DLL 和原版对照

本地证据位于 `build/modern/ui-curve-parameters-01a26bf5/`。`models-09` 的 PMX 和 PMD 均在已验证的非输入桌面用专用 Release 宿主运行。每个用例交替请求两个位置 1,024 次。表中耗时为本机每次预览平均微秒数，含 DLL、选区读取和约束计算，不含插件绘制、提交和整帧渲染。

| 编辑目标 | 请求并读回的手柄 | PMX | PMD |
| --- | --- | ---: | ---: |
| 相机速率出柄 | (31, 83) | 1.730 | 1.278 |
| 相机数值入柄 | (21.543212890625, 10.288818359375) | 0.212 | 0.131 |
| 骨骼速率出柄 | (31, 83) | 1.692 | 1.876 |
| 骨骼数值入柄 | (8.648193359375, 2.373046875) | 0.180 | 0.193 |

[宿主核对](../../tests/ui_curve_parameter_checks.inc)使用独立的原生键、作者轨道与既有画布视图检查精度、另一侧控制点和权重、取消、回调失败、过期及一次撤销重做。[缩放用例](../../tests/ui_curve_model_checks.inc)验证同样数量的选区被调换时拒绝提交、两键同时写入自定义共线手柄、联动选项变更使快照失效、镜像邻柄与共同历史。插件通过公开表执行操作。场景装载、通道切换及初始选择由夹具准备。

复用原版 9.32 的 `legacy-curve-01a270bd/comparison.json` 及 `legacy-hit-observer-01a26bf5/origbatch/readout.txt`，本轮没有重新启动原版。`comparison-09-pmx.json` 和 `comparison-09-pmd.json` 分别核对同一输入 VMD 的 SHA-256 及六通道初始画布控制点。`comparison-09.json` 对照相机行 4 → 6 → 4 的轨迹与网格命中。没有把 MMS 独立数值命令、小数精度和缩放扩展计入原版声明覆盖。

## 最终复测与边界

`draft-build-13.log` 记录正式 Release 主程序、普通 DLL、专用宿主和受影响的相关目标增量构建通过。较早的构建遇到 LNK1201、LNK1318，单独改变符号输出路径仍失败。改为让本次构建进程使用独立的 PDB 服务端点并使用 x64 工具，正常生成符号。共享工作区还分别遇到 D3D12 对象占用及另一处图层调用签名暂未同步。工作区调用方和声明一致后重试通过，本轮未修改渲染路径。保留已有的共享中间目录 MSB8028 等告警。

- `param-ctr-13.log` 中 11 项通过，含曲线、骨骼缩放、目录 C/C++ 契约、UI 消息和输入状态。`sdk-example.log` 为数值输入示例的 MSVC C++17 语法检查。
- `history-*-13.log` 中相机插值、骨骼插值、骨骼曲线同步、骨骼写入、全局曲线写入、骨骼 VMD 和混合粘贴七组通过。混合粘贴的旧测试要求固定警告标题，当前主程序使用列出缺失轨道并允许取消的确认框。更新夹具以检查实际标题、缺失名称、确认文字和两个按钮，显式选择取消，继续断言数据、选区和历史不变。没有改动粘贴交互。
- `models-13/summary.json` 的两例均通过。PMX 和 PMD 分别执行 137,248 和 137,251 项宿主断言。两例相机与骨骼的速率预览平均为 1.783 至 2.804 微秒，数值预览为 0.113 至 0.194 微秒。`comparison-13*.json` 保持前述相机与时间轴对照结果。共享机器上的样本不作为性能上限。
- `ordinary-timeline-drag-13.log`、`ordinary-model-timeline-drag-13.log`、`camera-interpolation-13.log` 的 PMX 和 PMD 原生操作通过。`legacy-13.log` 中普通、嵌套、时间轴、带符号时间轴及停用均通过。`tools/audit_mmd_plugin_contract.py` 重建清单与仓库散列相同，2,114 项仍是待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。

```powershell
cmake --build build/modern --config Release --parallel 3 --target MikuMikuStudio ui_catalog_host_tests native_edit_history_tests animation_curve_host_tests bone_curve_tests sidebar_resize_tests legacy_scene_dispatch_tests plugin_abi_tests ui_message_tests ui_catalog_tests ui_catalog_c_layout ui_catalog_sdk_tests animation_curve_tests bone_scale_curve_tests bone_scale_io_tests bone_scale_tests mms_plugin_edit_probe native_auto_dependency
ctest --test-dir build/modern -C Release -R '^(ui_catalog_(contracts|sdk_contracts|c_layout_contract)|bone_scale_(curve_tests|io_tests|tests)|animation_curve_tests|animation_curve_host_tests|bone_curve_tests|ui_input_state_runtime|ui_message_tests)$'
python -B tests/plugins/run_ui_curve_edit_probe.py --build build/modern --output build/modern/ui-curve-parameters-repeat
```

本轮普通 DLL 的参数调用无需鼠标和几何，当时选区发布仍依赖原生插值区重绘及控件。后续[曲线业务选区验收](abi-ui-curve-source-2026-12-16.md)记录分离后的读写与失效行为。独立数值框的实际键盘输入、属性事务、替换面板、整壳、三维联动、跨屏 DPI、旧插件坐标写入及视觉验收均未完成。
