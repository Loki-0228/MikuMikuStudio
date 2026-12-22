# 普通插件选择插值模式、通道和轴

本轮复核 UI-04、UI-07、ANI-01 和 EDIT-02。场景是用自己的面板选择相机或骨骼的旋转 Y 轴，随后在业务选区上修改曲线。设置应在空选区、暂停绘制和原生控件重建时可用。[上轮业务选区验收](abi-ui-curve-source-2026-12-16.md)解决了读取手柄的问题，本轮补齐选择编辑器参数所缺的操作。

## 能力与边界

[原生目录](../../src/plugins/native_ui_catalog.cpp)给出了 `mms.property.bottom.interpolation_channel`、`mms.command.bottom.interpolation_mode` 和 `mms.property.model.physics_frame_link`。目录描述不授予写入能力。[通用属性暂存](../../src/plugins/ui_registry.cpp)要求属性归属，无法把模式、通道、轴与偏好作为一组编辑器设置提交。本轮保留原属性的所有权检查。

- [唯一 1.0 契约](../../sdk/mms/include/mms/ui_curve_edit.h)在 `mms.ui.curve.edit` 中提供 `readSettings` 和 `applySettings`。x64 函数表 104 字节，设置快照 64 字节，选项 16 字节，手柄参数快照仍为 160 字节。C 和 C++ 校验布局，旧 64、88 字节表及 1.1 查询均被拒绝。[SDK 示例](../../sdk/mms/ui-curve-settings.md)已用 MSVC C++17 做语法检查。
- [服务查询](../../src/plugins/manager.cpp)允许单独申请 `ui.curve.settings`。仅有手柄权限的客户端不能操作设置，仅有设置权限的客户端不能操作手柄。修改还需要 `ui.command` 和本插件的直接命令。一次命令只能提交设置或手柄其中一项。以 `mms.ui.invoke` 的最终结果为准。
- [请求校验](../../src/plugins/ui_curve_parameters.hpp)在入队和命令成功退出后分别复核。[宿主读取](../../src/window/curve_publication.cpp)包含工程代次、场景修订、编辑器设置修订、类型、槽位、骨骼和通道轴掩码。内部池身份留在宿主。切换联动后再切回仍使旧设置快照失效。读取不遍历选区或查询原生控件。
- [通道域](../../src/plugins/ui_curve_options.hpp)同时供菜单、绘图和命令使用。模式切换时相机距离及视角不能按相同数字解释为骨骼缩放或全部通道。[编辑器](../../src/window/animation_curve_host_ui.cpp)先发布整组选择，再同步必要的原生显示。纯设置不改变键、场景修订、脏标记、几何修订或撤销重做栈。设置与键选区的生命周期各自独立，提交参数前应另取快照。
- `MMS_UI_CURVE_LINKED` 对应原生控件 530，影响相邻速率手柄、自动骨骼插值、相机重新登记与帧操作。模型侧和宿主侧都使用[共享偏好](../../src/window/interpolation_link_state.hpp)。启动恢复和退出保存使用同一来源。本轮未做完整退出再启动的持久化验收。

## 复现与修复

证据目录为 `build/modern/ui-curve-settings-01a26bf5/`。下列文件名均相对此目录。

1. `retire-03pre.log` 在第 3,999 次检查失败。提供端第一次读回期间发生停用，待入队请求还在栈上，原先只撤销已入队请求。[契约测试](../../tests/ui_curve_settings_contracts.inc)增加停用、重入、失败、过期、互斥和跨权限检查。当前校验中的所有者随停用一并失效，覆盖设置和参数。
2. `rebuild-pre-08.log` 复现删掉通道列表末项后选择旋转 Y 导致轴丢失。宿主重填列表时的空选择曾回写业务状态。[列表修复](../../src/window/localize_ui.cpp)隔离了内部清空消息并按当前编辑器恢复选择。跨域刷新会在查找控件前协调模式。[宿主测试](../../tests/animation_curve_host_tests.cpp)覆盖缺失的目标项、同域强制重建、显式无效选择和有无控件的模式恢复。这里模拟历史恢复调用的刷新路径，未自动操作真实删除模型及撤销。
3. `contracts-04.log` 复现缺少第二个同名骨骼时完整粘贴预检仍成功。[严格预检](../../src/window/command_control_400.cpp)在没有缺项报告接收者时拒绝缺失轨道，交互路径仍向用户报告缺项并接受确认。[回归](../../tests/bone_registration_tests.cpp)补测同名表情，区分现代 Ctrl 与原版 Shift 取消选择，并分别验证普通骨骼轮选和现代 IK 优先。
4. `history-global-registration-04.log` 复现附件登记测试未绑定历史。按实际宿主约束修正[测试夹具](../../tests/native_accessory_registration_checks.inc)，保留无绑定拒绝检查。预算上限放在构造函数的字节参数，覆盖元数据可容纳但实际附件载荷超限的情况。生产端的历史保护保持原样。

## 增量验证

`draft-build-10.log` 为 Release 增量构建。构建保留既有 MSB8028 等告警。用 `MmsUiCurveEditApiV1`、服务名、宏名和头文件在工作区检索，直接使用修改表的插件为[目录探针 DLL](../../tests/plugins/ui_catalog_probe.cpp)，已与提供端及契约一起重编。未在 path_tracing、PhysX-MMS、PPF-Bone、MMV4MMS 或 MME-RE-Native 中发现该表的依赖。未执行整包构建或全量测试。

```powershell
cmake --build build/modern --config Release --parallel 2 --target ui_catalog_tests ui_catalog_host_tests ui_catalog_c_layout ui_catalog_sdk_tests MikuMikuStudio native_edit_history_tests sidebar_resize_tests mms_plugin_edit_probe native_auto_dependency plugin_abi_tests legacy_scene_dispatch_tests legacy_bone_curve_history_tests animation_curve_host_tests bone_curve_tests ui_message_tests panel_key_tests bone_registration_tests ui_language_tests pmx_display_group_tests pmm_reload_tests project_open_identity_tests -- /p:PreferredToolArchitecture=x64
ctest --test-dir build/modern -C Release -R '^(ui_catalog_(contracts|sdk_contracts|c_layout_contract)|animation_curve_host_tests|bone_curve_tests|ui_input_state_runtime|ui_message_tests|panel_key_tests|bone_registration_tests|legacy_bone_curve_history_tests|ui_language_tests|pmx_display_group_regressions|pmm_reload_tests|project_open_identity)$'
python -B tests/plugins/run_ui_curve_edit_probe.py --build build/modern --check-access --output build/modern/ui-curve-settings-repeat
```

- `contracts-10.log` 的 14 项定向 CTest 全部通过。`history-*-10.log` 的相机与骨骼插值、曲线同步与读写、VMD、混合粘贴、登记、整帧与删除共 11 组全部通过。
- `models-10.log` 和 `models-10/summary.json` 记录普通 DLL 在独立非输入桌面上的结果。PMX 139,446 项，PMD 139,452 项，仅设置权限 117 项，仅手柄权限 116 项。覆盖空选区、无绘图面、原生回显、失败丢弃、过期选择、参数读回、捕获和单步撤销重做。[宿主夹具](../../tests/ui_curve_settings_checks.inc)在切换设置时核对场景、历史和几何。
- 四组无画布读取每组连续 1,024 次，PMX 相机和骨骼分别为 58.496、55.762 纳秒每次，PMD 分别为 55.469、57.129 纳秒每次。读取期间控件查询为零。数值来自单次局部测量，未换算为整帧收益。
- `legacy-10.log` 的普通、嵌套、时间轴、带负帧时间轴及停用五组旧版分发通过。`ordinary-timeline-drag-10.log` 和 `ordinary-model-timeline-drag-10.log` 覆盖相机和骨骼正负帧拖动、取消、撤销与 PMM 重开。
- `camera-interpolation-10.log` 的相机复制、粘贴、复位、六个通道与全部通道、冲突拒绝和插件混合历史通过。`native-registration-10.log` 与 `global-registration-10.log` 覆盖模型、相机、灯光、附件、阴影的原生登记和实际插件共享历史。

## 原版证据及后续

复用原版 MMD 9.32 的 `build/modern/legacy-curve-01a270bd/comparison.json` 和 `build/modern/legacy-hit-observer-01a26bf5/origbatch/readout.txt`，本轮未重新运行原版。`comparison-10-pmx.json` 和 `comparison-10-pmd.json` 核对同一 VMD 的 SHA-256 和六个相机通道的初始画布控制点。`comparison-10.json` 核对每例八次网格命中与第 4 → 6 → 4 列的有效位置。MMS 在预览时仍保留第 4 列的已提交值。

[审计工具](../../tools/audit_mmd_plugin_contract.py)重新生成的 `coverage.json` 与仓库清单 SHA-256 一致。2,114 项中待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。本轮编辑器能力属于 MMS 扩展。原版坐标写入、替换面板的真实键盘输入、跨屏 DPI、整壳、视口随动及八类命中表仍需独立取证。

## 下一项的实测基线

按[选区需求](../PLUGIN_UI_PRESENTATION.md)第 4.2 节检查普通插件能否从空选区开始移动。[真实 DLL](../../tests/plugins/ui_catalog_probe.cpp)通过公开接口申请捕获，读取网格，命中并绑定按下点，读取键标志，再调用 `beginDraft`。[宿主测试](../../tests/ui_timeline_move_checks.inc)分别准备相机空选区和已有两个骨骼选中键的时间轴，独立观察按下和释放后的状态。`draft-build-11.log` 记录增量重编测试宿主及探针，`models-11.log` 的 PMX 与 PMD 均得到以下结果。

| 按下对象 | 键标志 | 开始移动 | 释放后 |
| --- | --- | --- | --- |
| 相机第 0 行第 33 帧 | 0 | `MMS_E_CONFLICT` | 保持空选区 |
| 骨骼第 5 行第 −6 帧 | 0 | `MMS_E_CONFLICT` | 第 −10 和 12 帧仍选中 |

两种情形下捕获成功，失败不改草稿输出，释放后无捕获残留，场景与历史不变。`queryService("mms.selection", 1, 0)` 在这两份工程中均返回 `MMS_E_NOT_FOUND`。通过的是拒绝路径测试，插件自主建立选区仍未实现。

[时间轴视图](../../src/plugins/timeline_view_host.inc)只在拖动时额外返回视区外的已选键，槽号只在一次采集内有效。[手势入口](../../src/plugins/ui_input.cpp)校验按下的键已经选中。[动作批量写入](../../sdk/mms/evaluation.md)也不能用表情或附件键的输入标记替代选区操作。下一步先补齐与可见行无关的有符号键身份、完整选区读回和选区修订，再验证受控替换、增减、清空与同一次按下中的移动。保留直接拖动未选键的拒绝检查。
