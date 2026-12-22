# 时间轴选区与插值手柄联动验收

后续[负帧原生速率编辑验收](abi-signed-rate-2026-12-16.md)已经覆盖具备原生控制点的负帧和正负混选。下文记录加入此能力前的基线，包括当时拒绝所有相关负帧的行为。

## 复现

本轮从普通替换面板的操作检查 UI-04、UI-07、ANI-01、EDIT-02 和 HIS-02。以下文件名相对本机 `build/modern/selection-curve-01a26bf5/`。复现阶段保留原始输出，最终夹具会强制检查错误码和目标值。

| 操作 | 修改前的观察 | 当前行为 |
| --- | --- | --- |
| 相机第 33 帧有选中标记。读速率参数，原生单击第 0 帧，原地松手，切回第 33 帧 | `models-02/mms-ui-catalog-host-pmx/host.log` 中旧预览和切回后的原值提交均返回 0 | 两次都返回 `MMS_E_STALE`。预览不改输出 |
| 隐藏原生选择器并移除曲线绘图表面，骨骼第 12 帧切到命令 274 的空集合再切回 | 同一日志中的旧预览和提交也都返回 0 | 空集合预览返回 `MMS_E_NOT_READY`，恢复后原提交返回 `MMS_E_STALE` |
| 骨骼同时选中 −10 与 12 帧，随后仅选 −6 帧 | `models-01/mms-ui-catalog-host-pmx/host.log` 记录速率只识别 1 个键，数值模式对单个负帧返回选中数 0 和区间 0 至 12 | 相关负帧不再隐式丢失。可编辑通道的读取、预览与提交拒绝部分写入 |
| 相机正帧拖到负帧，在任何订阅和显式参数读取前查看原生预设 | `models-06.log` 和 `camera-06b.log` 分别复现插件及原生松手后按钮仍可用 | 两条路径松手立即禁用，反向拖回后恢复。`camera-06.log` 为参数不受支持的启动记录，该次未进入窗口测试 |

前两项复现用原值请求检查是否接受旧手柄，未把通过校验描述成实际写坏场景。它们刻意不在中途重读参数，以免重新发布曲线掩盖问题。

## 提供端与插件调用

1. [普通 DLL](../../tests/plugins/ui_catalog_probe.cpp) 用 `mms.events` 订阅时间轴选择变化，在回调里分别调用 `mms.selection.readTimeline` 和 `mms.ui.curve.edit.readParameters`。保存成功快照或失败结果。回调借出的头仅用于当次核对。退订期间不再返回旧快照。设置权限单独授权时不能读取手柄。
2. 在回调外调用 `previewParameter`。确认时用 `mms.ui.invoke` 执行插件自己的命令并申请一次 `applyParameter`。直接命令失败丢弃请求，成功后检查外层结果并重读。场景修改本身不会重发相同的选区事件。沿用 1.0 表和 160 字节快照，没有新增 SDK 字段或导出服务。
3. 原生[松手](../../src/window/ui_ctlcolor.cpp)清理拖动状态后，和[物理键筛选](../../src/window/command_view_menu.cpp)一样刷新曲线选择。插件接管松手时，[移动草稿](../../src/animation/negative_timeline_draft.inc)在成功移动后复核窗口和工程，再同步曲线。刷新失败不改变已经提交的历史结果。相同来源重绘保留修订，切换到其他来源再切回不复用旧修订。
4. [速率](../../src/window/misc_dialogs.cpp)检查相机或本模型所有骨骼。[数值](../../src/window/animation_curve_host_ui.cpp)只检查当前相机或活动骨骼。另一根骨骼的负帧标记不会阻止当前骨骼的单轴数值编辑。[发布状态](../../src/window/curve_publication.cpp)区分不可支持的选择和空选区。缺少可编辑轴、组预览等情况仍可返回未就绪。
5. 预设按钮禁用后，[复制、粘贴和重置命令](../../src/window/command_control_400.cpp)也复核标记。[相机](../../src/plugins/native_camera_interpolation.cpp)和[骨骼](../../src/plugins/native_bone_registration.cpp)的历史计划在产生补丁前再次检查，避免只写非负池。负帧筛选使用当前工程内的键和所属对象，遇到首个匹配即返回。高频数值预览复用已发布状态，不逐次扫描负帧。

## 验收

Release 增量构建见 `draft-build-07.log`、`draft-build-08.log`、`draft-build-09.log`，包括宿主、目录与编辑探针、窗口夹具和受影响的契约测试。保留原有共享中间目录和其他测试源码警告。

| 记录 | 结果 |
| --- | --- |
| `models-09/summary.json` | [实际 DLL 测试](../../tests/plugins/run_ui_curve_edit_probe.py)通过。PMX 144181 项、PMD 144146 项。设置、手柄、无输入权限配置分别 153、151、305 项 |
| `models-09/mms-ui-catalog-host-*/host.log` | [相机框选](../../tests/ui_timeline_move_checks.inc)选中第 33 帧，通知中复制参数。调整窗口令原拖动取消，业务来源保持不变。请求第一手柄 (27, 61)，命令失败保留历史，成功只修改对应两个字节。撤销、重做、再撤销逐次比较完整键 |
| 相同日志 | [骨骼框选](../../tests/ui_marquee_checks.inc)从正负混选收窄到单个正帧，再框选折叠组负键。相关负帧拒绝部分编辑，另一根骨骼的负帧只阻止速率编辑。相机和骨骼的速率、数值四组[精确编辑](../../tests/ui_curve_parameter_checks.inc)均从订阅首个快照开始，覆盖取消、失败、单次提交和历史 |
| `camera-07.log`、`ordinary-*-08.log`、`camera-interpolation-08.log` | [原生窗口](../../tests/plugins/ordinary_timeline_host_checks.inc)验证相机和灯光同组跨零、父级、控制点、按钮、共同历史、PMM 重开，另验正负相机与骨骼组拖动和原生 431、432 |
| `contracts-08.log`、`history-*-08.log`、`negative-08.log` | 定向 CTest 12 项通过。共同历史信号、选区、手势、移键、30 万键、相机及骨骼插值共 7 组通过。负帧窗口 30 项通过 |
| `legacy-08.log` | 普通、嵌套、时间轴、有符号时间轴、效果工作线程、刷新和停用共 7 个旧插件分发场景通过 |

每组 1024 次数值预览，单位为微秒每次。数据包含普通 DLL 调用，不包含重新获取参数、绘制和场景求值。仅用于核对高频预览路径。

| 夹具 | 相机速率 | 相机数值 | 骨骼速率 | 骨骼数值 |
| --- | ---: | ---: | ---: | ---: |
| PMX | 0.145 | 0.187 | 0.126 | 0.153 |
| PMD | 0.161 | 0.151 | 0.126 | 0.151 |

## 原版边界与下一步

本轮复用 MMD 9.32 已存采样，未重新启动原版。`comparison-09-pmx.json` 和 `comparison-09-pmd.json` 与 `legacy-curve-01a270bd/comparison.json` 的同一 VMD 六通道画布控制点一致。`comparison-09.json` 对照 `legacy-hit-observer-01a26bf5/origbatch/readout.txt`，每个夹具 8 个格点与相机第 4、6、4 列的有效轨迹相符。MMS 预览时提交键仍在第 4 帧。对照限于这些读数，未证明原版骨骼写入、旧坐标转换或完整视觉行为。

选区通知和负帧属于 MMS 扩展。`tools/audit_mmd_plugin_contract.py` 生成的 `coverage.json` 与仓库文件 SHA-256 一致。2114 项中待核查 1454、部分实现 539、仅布局核对 119、已验证 2。

当前只解决负帧选区误写。后续应先验证已有原生控制点的负帧区间，再处理旧线性键和自由曲线。[区间替换](../../src/animation/negative_frames.cpp)涉及整段键和作者数据，不能拆成两次独立提交。还需核对[采样](../../src/animation/negative_key_sampling.hpp)中的旋转、零帧边界、相邻联动和未编辑侧精度，并实际验证替换面板、跨屏 DPI 和旧插件坐标双向转发。
