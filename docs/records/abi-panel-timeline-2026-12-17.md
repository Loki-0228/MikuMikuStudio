# 插件自有时间轴面板的选择和整组移动

2026 年 12 月 17 日，Windows x64 Release。对应 UI-04、UI-07、EDIT-02、HIS-02 和 ABI-05。

## 插件能完成的操作

普通 DLL 可以在自己的工作区面板中选中并移动视区外的键。插件用求值服务读取相机、环境和骨骼轨道，用选区快照校验当前工程与场景，以同一份局部几何绘制和命中。原生网格的 `readView` 拒绝面板目标。没有绑定原生网格的 `beginTimelineMove` 返回 `MMS_E_NOT_READY`。

| 1.0 服务 | x64 大小 | 新入口及其偏移 | 使用条件 |
| --- | --- | --- | --- |
| [mms.selection](../../sdk/mms/include/mms/selection.h) | 128 字节 | `beginPanelMove` 位于 120 | 本插件的工作区面板、区域与几何有效，直接按下回调已请求捕获，有输入、修改选区及移动权限 |
| [mms.ui.timeline.edit](../../sdk/mms/include/mms/ui_timeline_edit.h) | 80 字节 | `readCommittedFrame` 位于 72 | 最近一次移动的句柄属于当前插件，`readResult` 调用成功且输出为成功 |

这两个入口直接并入现行表。旧尺寸表不降级使用。详见[选区用法](../../sdk/mms/selection.md#插件面板中的整组移动)和[落点查询](../../sdk/mms/ui-timeline-edit.md)。[路由](../../src/plugins/ui_input.cpp)将按下时的业务键与请求数组分别复制。面板负责局部命中，宿主按业务身份检查完整成员和修订。取得捕获后发布临时选区。放行、失效和取消均不能提交，复原前先确认来源仍有效。

`readDraft` 在手势结束后失效。移动回调的最后一次预览与松手位置可以不同，之后的选区也能改变。宿主在提交成功时保存这一手势的有效锚点，允许在 UI 线程直接取回。无需重新枚举选区。无位移时返回原帧，取消和拒绝时保留调用方输出。后端终态也可能是 `MMS_E_BUSY`，应先用 `readResult` 判断是否结束。

## 原版采样与实际 DLL

复用 MMD 9.32、原版 MMDLua 和进程内只读观察插件的[留存记录](../../build/modern/legacy-hit-observer-01a26bf5/origbatch/result.json)。本轮没有重新启动原版。校验观察文件摘要、相同 VMD 摘要和播放头 2，逐步比较存储槽帧、命中表列号及 DLL 面板绘制点。MMS 端在隔离桌面向真实 Win32 窗口发送合成消息，用 `WM_PRINTCLIENT` 核对新旧位置的像素。未使用物理鼠标。

| 阶段 | 原版相机槽 1、2 | 原版灯光、阴影槽 1 | MMS 面板中的四枚键 | MMS 已提交帧 |
| --- | --- | --- | --- | --- |
| 按下 | 4、6 | 4、4 | 4、6、4、4 | 4、6、4、4 |
| 向右移动 | 6、8 | 6、6 | 6、8、6、6 | 4、6、4、4 |
| 返回 | 4、6 | 4、4 | 4、6、4、4 | 4、6、4、4 |
| 松手 | 4、6 | 4、4 | 4、6、4、4 | 4、6、4、4 |

原版在拖动中临时改变槽内帧。MMS 用私有草稿预览，松手前维持已提交数据。留存样本在原点释放，可对照上述位置。另测的移动提交与撤销属于 MMS 验收。

- [普通 DLL](../../tests/plugins/ui_panel_move_probe.inc)按自有面板坐标命中相机键。原生时间轴已滚至第 1000 帧。移除锚点会被拒绝，保留锚点再增加另外三键成功。[四键用例](../../tests/ui_panel_timeline_checks.inc)最后一次预览回到 4，松手落在 6。随后单选 8，仍能画出本次提交的正确位置。
- [骨骼用例](../../tests/ui_panel_bone_move_checks.inc)覆盖 PMX 与 PMD。从空选区选择 −10、12，未选邻键 −6 使请求 −5 被限制到 −7，另一键到 15。Esc 恢复原选区及历史。成功提交后检查选区通知，销毁面板再撤销、重做和撤销。
- [授权用例](../../tests/plugins/panel_timeline_surface_checks.inc)验证第二个成员作锚点、跨插件、嵌套、放行、失去捕获、撤权、过期、缺最终样本及提交失败。12 次准备中 11 次发布临时选区，10 次还原，仅 1 次写入。12 次均核对最终帧或错误输出。
- [显示面板回归](../../build/modern/panel-timeline-01a26bf5/ui-final/mms-ui-catalog-host-edits/host.log)发现未绑定网格时提前报告草稿冲突。路由已先检查原生网格前置条件，保留原来的错误语义。[再次运行](../../build/modern/panel-timeline-01a26bf5/ui-guard/mms-ui-catalog-host-edits/host.log)通过。

## 保留移动键的来源槽

[失败记录](../../build/modern/panel-timeline-01a26bf5/ui-diag.log)显示目标帧 6、8 正确，链首却从槽 1 变成槽 2。原有区间替换按目标帧复用槽。整组移动时第一枚键正好落到第二枚键的原帧，造成交换。

[移动规划](../../src/plugins/native_global_key_delete.cpp)对完整正帧轨道保留内部来源槽。先预留仍在正侧的槽，再让跨零移入的键使用空槽，按已排序的目标帧重建链。移动路径不用再构造目标帧映射，保留链与相邻区间校验。普通区间替换继续按帧复用。来源槽不进入插件契约。

[跨零回归](../../tests/native_signed_gesture_checks.inc)以槽 2、1 存储帧 12、31，五类轨道一起移到 −7、12 并返回。相机、灯光、阴影、重力和附件均验证链、原槽、历史和往返。直接登记的负帧样本没有完整的原生插值信息，首次尝试未取得预期的跨零位移。保留转换限制，往返测试从完整原生正帧键开始。普通 DLL 的重力与附件移动还需独立验证。

[相机插值与曲线宿主回归](../../build/modern/panel-timeline-01a26bf5/private-replacement.log)验证 2506 项相机插值检查和曲线宿主的区间替换、精确细分及导出。

## 增量验证

- [宿主和 DLL](../../build/modern/panel-timeline-01a26bf5/build-guard.log)、[受影响的契约和读取方](../../build/modern/panel-timeline-01a26bf5/build-guard-contracts.log)完成增量构建。包含 MMDFacade、UI 目录探针、骨骼动作探针与 C/C++ 布局检查。工作区内其余插件未找到这两张表的直接使用。构建仍有共享中间目录等警告。
- [10 组定向测试](../../build/modern/panel-timeline-01a26bf5/private-guard.log)包含面板 964 项、目录 25,686 项和有符号手势 48,512 项。[11 项契约测试](../../build/modern/panel-timeline-01a26bf5/ctest-guard.log)通过。
- [12 个 DLL 进程](../../build/modern/panel-timeline-01a26bf5/ui-guard/summary.json)和独立骨骼动作插件的 [PMX](../../build/modern/panel-timeline-01a26bf5/bone-guard-pmx.log)、[PMD](../../build/modern/panel-timeline-01a26bf5/bone-guard-pmd.log)通过。既有[原版数据对照](../../build/modern/panel-timeline-01a26bf5/comparison-guard.json)匹配 33 个观测点。
- 同一次执行中，每组连续发送 128 次移动，四键组、PMX 和 PMD 平均每次分别为 495.98、361.35 和 617.21 微秒。计时含同步消息分派及业务处理，异步绘制与松手提交另测。同期有其他构建与测试，不据此判断帧率或性能提升。
- [核验脚本](../../build/modern/panel-timeline-01a26bf5/verify.py)校验摘要、进程桌面、原版位置、MMS 像素、正帧槽和结果。[数据](../../build/modern/panel-timeline-01a26bf5/evidence.json)与[日志](../../build/modern/panel-timeline-01a26bf5/verify.log)保留在本机构建目录。原版声明审计仍为已验证 39、部分实现 623、仅布局核对 69、待核查 1383。

自有面板移动属于 MMS 扩展。下一项核查自绘行与候选键的框选来源。完整替换面板、跨屏 DPI、真实硬件输入和旧插件坐标写入仍需独立验收。
