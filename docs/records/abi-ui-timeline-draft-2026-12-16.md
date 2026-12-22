# 普通插件移动已选时间轴键

普通原生 DLL 通过[时间轴坐标](../../sdk/mms/ui-timeline.md)识别当前网格与实际按下的键，通过[时间轴编辑](../../sdk/mms/ui-timeline-edit.md)选择吸附策略并请求移动。宿主保留键池、选区、预览和共同历史的所有权。本轮只验收原生主窗口，旧插件坐标转发仍待实现。

## 接口和约束

- [`mms.ui.timeline.edit` 1.0](../../sdk/mms/include/mms/ui_timeline_edit.h) 为独立的 72 字节 x64 表，七个入口偏移从 16 到 64。已有服务表布局不变。工作区直接查询该表的插件为 [ui_catalog_probe](../../tests/plugins/ui_catalog_probe.cpp)。[服务查询](../../src/plugins/manager.cpp)和[输入路由](../../src/plugins/ui_input.cpp)检查 `ui.timeline.edit`，调用还受 UI 线程、直接回调、当前注册区域、捕获申请和视图绑定限制。
- [正帧查询](../../src/plugins/timeline_view_host.inc)沿指定轨道核对容量、链接及帧顺序。[负帧查询](../../src/animation/negative_timeline_draft.inc)使用当前已发布的轨道身份，允许重复显示的表情，拒绝混合标记导致歧义的显示单元。读回已提交键与读取有效草稿帧是两个操作。固定零帧、未选键、空格和汇总单元不能作为移动锚点。
- 激活前再次核对按下键。在焦点转移前冻结选区，转移后重查来源。菜单和快捷命令进入宿主前终止手势。读回及移动会检查原始键和选区，避免几何未变时报告过期位置。回调可提交绝对目标帧，目标及相对原帧的差均按有符号范围检查。越界请求不会覆盖前一次有效落点。
- [原生移动规划](../../src/animation/negative_bound_drag.inc)统一处理选区两端的正负帧、未选邻键、固定零帧与隐藏曲线约束。可提前求出公共区间时，拖动只更新显示位移，释放时生成事务。无法证明安全的轨道仍按精确规划器处理。[零帧避让](../../src/animation/timeline_move_offset.hpp)利用排序去重后 `offsets[i] - i` 在连续区间中恒定的性质，二分跳过整段。测试穷举零点两侧各五个偏移的 1,024 种组合和 13 个请求点，另测有符号边界。
- `UP` 回调须重新给出最终位置并请求提交。捕获释放后再次验证来源和历史，实际移动写一条记录。取消或回到原位不写历史。插件只持有不可复用的授权句柄，可以查询本服务最近一次结果。

## 实际宿主和原版记录

本地证据目录为 `build/modern/ui-timeline-draft-01a26bf5/`。`models-07` 和 `models-08` 均在经核对的非输入桌面用真实 Release 专用宿主和普通 DLL 分别完成 PMX、PMD 两例。[宿主夹具](../../tests/ui_timeline_move_checks.inc)独立检查实际键、标记、共同历史、捕获和目标像素。插件只经公开服务接收局部坐标和授权，不持有窗口或宿主数据地址。

| 操作 | 验收结果 |
| --- | --- |
| 固定根键 | 相机、灯光、阴影、重力和附件均可查询。模型实测掩码 `0xe0`，覆盖骨骼、表情和显示。根键验证不能推断八类键的完整编辑行为。 |
| 相机拖动 | 按下 33，移动至 35 时预览 36，松手 37 时提交 38。另测 33 → −2 → 4，正负两侧请求零帧分别停在 1 和 −1。验证原负载、标记、撤销和重做。 |
| 同一模型选区 | 选中 −10 和 12，未选的 −6 保持固定。指针移到 −7 时预览 −8，松手 −5 时共同位移受限于 +3，得到 −7 和 15。取消保留原键，成功只加一条模型历史。 |
| 失效与取消 | Esc、滚动往返、实际窗口高度变化、未提交、遗漏最后位置、回调报错及选中标记被撤下。选区变化后读回拒绝，下一次移动释放捕获。窗口重排保留已有重做。 |
| 插值回归 | PMX、PMD 仍可编辑骨骼和相机的速率及数值手柄。`comparison-07-*.json`、`comparison-08-*.json` 对照原有原版 VMD 的 SHA-256 与六通道控制点。 |

复用原版 MMD 9.32 的 `build/modern/legacy-hit-observer-01a26bf5/origbatch/readout.txt` 第 3、4、5 步，本轮没有重启原版。原版视图首帧为 0，槽 0 有效，槽 1 的图标与临时帧沿 4 → 6 → 4 移动。各 MMS 夹具在默认布局两次检查客户区点 (106,167)、(158,167)、(184,167)、(158,167)，均得到相机行 0 的 0、4、6、4。另在横向滚动的网格中用实际手势复现 4 → 6 → 4，检查图标和临时标记出现与撤除，`readKey` 仍指向第 4 帧。`comparison-07.json` 与 `comparison-08.json` 记录来源散列和读数。两侧工程与存储不同，对照仅涵盖相机锚点轨迹和网格命中。

## 开销

每个数为 128 次交替移动的平均微秒数，包含窗口消息、普通 DLL、原生校验和局部绘制。按下、松手、完整渲染帧和进程启动不计入。测试在共享机器上运行，07 轮与构建重叠，08 轮在本次构建结束后重复。

| 日志 | 相机 | 混合骨骼 |
| --- | ---: | ---: |
| `models-03.log` PMX，每次重新准备事务 | 16631.69 | 795.65 |
| `models-07.log` PMX | 2367.18 | 830.46 |
| `models-07.log` PMD | 617.01 | 1530.07 |
| `models-08.log` PMX | 3851.82 | 1607.26 |
| `models-08.log` PMD | 1689.14 | 2052.03 |

相机样本下降，骨骼样本没有证明提速。保留选区和键内容复核。后续应拆分校验、绘制和调度耗时，并在稳定负载下对照密集选区。原生 `history-bulk-timeline-7.log` 的 30 万选中键用例单独通过，不能当作 DLL 的性能数据。

## 增量复核

`draft-build-07.log` 中 Release 主程序、受影响的运行时、DLL 和定向测试均增量构建成功。保留共享中间目录 `MSB8028` 及既有编译告警。`timeline-contract7.log`、`timeline-reg7.log`、`timeline-input7.log` 共 9 项通过。`history-signed-gesture-7.log` 为 48,472 项检查，批量编辑为 27 项。SDK 示例以 MSVC C++17 `/Zs` 通过语法检查。

`ordinary-timeline-drag-7.log`、`ordinary-model-timeline-drag-7.log` 和 `camera-interpolation-7.log` 各有 PMX、PMD 两例。原生正负帧拖动、取消、历史、PMM 保存重开及六通道插值回归通过。`legacy.log` 中普通、嵌套、时间轴、带符号时间轴和停用五种旧插件分发场景均退出 0。

```powershell
cmake --build build/modern --config Release --parallel 3 --target ui_catalog_tests ui_catalog_sdk_tests ui_catalog_c_layout ui_catalog_host_tests native_edit_history_tests negative_frame_tests pmx_display_group_tests panel_key_tests window_interaction_tests ui_message_tests sidebar_resize_tests mms_plugin_edit_probe legacy_scene_dispatch_tests native_auto_dependency plugin_abi_tests MikuMikuStudio
ctest --test-dir build/modern -C Release -R '^(ui_catalog_(contracts|c_layout_contract|sdk_contracts)|negative_frames|pmx_display_group_regressions|ui_message_tests|panel_key_tests|window_interaction_tests|ui_input_state_runtime)$'
& build/modern/tests/Release/native_edit_history_tests.exe --signed-gesture-only
& build/modern/tests/Release/native_edit_history_tests.exe --bulk-timeline-only
python -B tests/plugins/run_ui_curve_edit_probe.py --build build/modern --output build/modern/ui-timeline-draft-repeat
```

`tools/audit_mmd_plugin_contract.py` 重建清单与仓库 SHA-256 相同。2,114 项仍为待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。下一步验证可重排、可替换编辑区的几何发布和绑定恢复，继续检查其他轨道、跨屏 DPI、完整换壳、旧插件真实写入、八类命中表和跨线程快照。尚未进行人工视觉验收。
