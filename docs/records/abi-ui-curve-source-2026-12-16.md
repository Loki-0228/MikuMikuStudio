# 曲线业务选区与原生面板分离

本轮承接[曲线独立数值输入](abi-ui-curve-parameters-2026-12-16.md)。验收对象为普通插件操作当前相机或骨骼插值时的业务来源。公开 `mms.ui.curve.edit` 仍为单一 1.0，表长 88 字节、参数快照 160 字节，沿用已有权限。本轮只改内部提供端、原生编辑器和测试。

## 业务状态与视图

- [编辑会话](../../src/window/interpolation_settings.hpp)保存模式、通道、轴、联动和修订。宿主启动时接收已有选择，[原生适配器](../../src/window/animation_curve_host_ui.cpp)同步选择通知、程序化设置及复选框变化。在子控件重建时恢复有效值，主窗口退出时清理会话。模型与相机切换按语义重建通道，不能把距离和视角索引解释成缩放和全部。重置工程与读取 PMM 走同一通道重置逻辑。
- [速率选区](../../src/window/misc_dialogs.cpp)单次遍历标记键，对照槽号、帧号和全部目标通道。只有原生绘制才去重并输出曲线、修改旧画布控制点缓存及按钮。数值模式按当前轴读取相机或骨骼的独立副本，保留端点、区间、精确权重和选中帧。只读流程不需要字体、设备上下文、几何租约和控件消息。
- [发布与失效](../../src/window/curve_publication.cpp)分别检查业务修订和画面。新选区使旧位图失去命中资格，下一次安全刷新补画。未改变的数值读回不使已画出的曲线失效。速率联动切换再切回也会淘汰旧快照。无画布期间取消原生数值拖动后，恢复的图形不能继续命中已撤销的预览。
- [参数调度](../../src/plugins/ui_curve_parameters.hpp)在显式读取、申请写入和真正写入时重新解析选区。高频预览只验证已发布快照，原生代码静默更改标记后，插件需重新读回才能看到新选择。用户确认时即使未重读也会复核。直接命令退出后复用刚读取的数值通道来写回，实际指针手势跨回调时仍完整比较活动轨道、历史、代次和作者数据。
- [数值边界](../../src/animation/bone_curve_limits.hpp)由骨骼写入和插件预览共用。缩放手柄按写入器的乘法顺序验证控制点，允许显示范围外仍合法的值。四元数采样的三个旋转轴共享只读轨道，避免为每个采样函数和副本重复复制九条轨道。

## 复现与定向验证

日志保存在 `build/modern/ui-curve-source-01a26bf5/`。以下是本地构建证据。复跑使用新的输出目录。

1. `models-03.log` 中两组 DLL 都在静默等量换选后得到 `MMS_E_FAILED`。旧命令入队成功，插件再次读取时才发现内容不同。改为入队前核对实际槽和帧，原断言保持 `MMS_E_STALE`。`models-04.log` 与 `models-06.log` 通过。`models-05pre/mms-ui-catalog-host-pmx/host.log` 另行复现了负缩放 `-0.25` 被预览接受。新测试同时检查首尾柄的越界、合法超调、输出不变和历史不变。
2. [通用 DLL 试验](../../tests/ui_curve_parameter_checks.inc)临时撤下原生画布，隐藏通道与联动控件，监听两个控件的查询消息，不泵消息。相机、骨骼分别测试速率和数值编辑。`models-06/summary.json` 的 PMX 与 PMD 结果均为通过，分别执行 137,533 与 137,482 项宿主断言。四种场景的读、预览、提交期间相应控件查询均为 0，提交后立刻读回，恢复后一次撤销。[模型试验](../../tests/ui_curve_model_checks.inc)另测同数换选、清空、恢复、旧快照拒绝、相邻联动、多选、缩放及斜率范围。
3. 每个模型的每种曲线各 1,024 次 DLL 预览，速率均值为 0.228 至 0.254 微秒，数值均值为 0.121 至 0.226 微秒。共享机器样本仅描述预览调用，不包括扫描、提交、重排或渲染。另有[契约测试](../../tests/ui_curve_parameter_contracts.inc)验证一次选区读取后的 64 次预览没有再次请求扫描。
4. [独立窗口测试](../../tests/animation_curve_host_tests.cpp)真正销毁和重建通道与联动控件，关闭几何就绪标志且撤下画布后切换插值区间。检查旧画面不可命中、补画后恢复、模式切换、控件再建、取消拖动及主窗口销毁。该测试与普通 DLL 隐藏控件的试验分别计证。
5. [原生按钮](../../src/window/command_control_400.cpp)统一核验 430、431、432 的通道及目标，防止缺失、空选或越界时误读写。`history-*-06.log` 中相机插值、骨骼插值、骨骼曲线同步、骨骼写入、全局曲线写入、骨骼 VMD、混合粘贴七组均通过。`legacy-06.log` 中普通、嵌套、时间轴、带符号时间轴和停用五例在独立桌面通过。

## 增量构建及工程重开

`draft-build-06.log` 记录 Release 主程序、真实 DLL、组件目录宿主、旧分发和相关测试目标的增量构建。前两次遇到共享目录的 MSB6003 和 C1083，核实另一进程正在构建同一核心库后，等待其退出再构建。未删除共享中间文件。构建保留既有 MSB8028 等告警。

`ordinary-timeline-drag-06.log` 和 `ordinary-model-timeline-drag-06.log` 的相机、骨骼正负帧移动、历史与 PMM 重开均在 PMX 和 PMD 夹具通过。`camera-interpolation-06.log` 覆盖真实 430 复制、431 粘贴、432 重置和无效通道保护。

工程重置和两个 PMM 版本的加载都会重设通道，故另测工程身份与恢复。`ctest-07.log` 初次出现两项失败。

- [工程身份夹具](../../tests/project_open_identity_tests.cpp)的模拟加载只调用无候选路径的接受函数。拆分组合断言后，`identity-08.log` 明确指出保存路径不符。改为与 V1、V2 实际加载器相同，传入 `input.CandidatePath()`。保留工程代次、保存身份、窗口标题、脏状态和用户目录的逐项检查。
- [PMM 恢复夹具](../../tests/pmm_input_host_tests.cpp)完整测试以隐藏窗口启动，调用绘制前更新区域就为空。现代配置无参数启动改用项目的独立桌面启动器。`pmm-09.log` 记录实际非输入桌面、绘制前的 `(0,0,4,32)` 更新区域、绘制后区域消失和原六字段断言通过。两个修复均限测试。

`draft-build-07.log`、`draft-build-08.log` 和 `draft-build-09.log` 记录工程重开相关增量构建。最终 `ctest-10.log` 中以下 15 项定向测试全部通过，共 39.28 秒。未执行全量回归。

```powershell
cmake --build build/modern --config Release --parallel 2 --target MikuMikuStudio ui_catalog_host_tests ui_catalog_tests ui_catalog_c_layout ui_catalog_sdk_tests animation_curve_host_tests animation_curve_tests bone_curve_tests bone_scale_curve_tests bone_scale_io_tests bone_scale_tests native_edit_history_tests ui_message_tests ui_language_tests sidebar_resize_tests legacy_scene_dispatch_tests plugin_abi_tests pmm_reload_tests pmm_input_host_tests project_open_identity_tests mms_plugin_edit_probe native_auto_dependency
ctest --test-dir build/modern -C Release -R '^(ui_catalog_(contracts|sdk_contracts|c_layout_contract)|bone_scale_(curve_tests|io_tests|tests)|animation_curve_tests|animation_curve_host_tests|bone_curve_tests|ui_input_state_runtime|ui_message_tests|ui_language_tests|pmm_reload_tests|project_open_identity|pmm_input_host)$'
python -B tests/plugins/run_ui_curve_edit_probe.py --build build/modern --output build/modern/ui-curve-source-repeat
```

## 原版对照与未完成范围

复用 MMD 9.32 的 `legacy-curve-01a270bd/comparison.json` 和 `legacy-hit-observer-01a26bf5/origbatch/readout.txt`，本轮未重新运行原版。`comparison-06-pmx.json` 和 `comparison-06-pmd.json` 核对相同 VMD 的 SHA-256 及六个相机通道的初始画布控制点。`comparison-06.json` 核对相机键第 4 → 6 → 4 列的三个位置和每例八次网格命中。`tools/audit_mmd_plugin_contract.py` 再生成的清单与仓库散列一致。2,114 项中待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。以上新能力属于 MMS，未提升旧头声明状态。

[原生目录](../../src/plugins/native_ui_catalog.cpp)已标注通道、联动属性和模式命令。现有[属性读写与命令分发](../../src/plugins/ui_registry.cpp)查询实际注册的提供者，属性暂存还要求发起方拥有该属性。本轮未发现这些宿主条目的通用授权写入路径。下一步需验证原生插件在空选区或没有原面板时自行发现并设置模式、通道、轴与联动。要保持属性所有权隔离，区分 UI 状态和产生共同历史的曲线内容。

尚未验收完整替换面板的实际键盘输入、几何接管、跨屏 DPI、浮窗与整壳、视口随动或旧插件坐标写入。插件当前只能编辑已有业务选区，时间轴选区建立与整组移动仍需连通。
