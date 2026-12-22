# 时间轴选区与同一次按下移动

本轮核对 UI-04、HIS-02、EDIT-02 及[自由 UI 规范第 4.2 节](../PLUGIN_UI_PRESENTATION.md)。目标是在空选区中按下一枚键，按业务身份选中一组正负帧，连续预览，取消还原或松手提交一次。覆盖当前时间轴的选择集合。其他编辑器的选择集合仍在[数据扩展规划](../PLUGIN_DATA_EXTENSIONS.md)中。

## 依据和实现

[上一轮真实插件基线](abi-ui-curve-settings-2026-12-16.md)中查询 `mms.selection` 返回 `MMS_E_NOT_FOUND`，已捕获并绑定网格的 `beginDraft` 也拒绝未选键。原有 [`mms.timeline`](../../sdk/mms/include/mms/timeline.h) 在拖动外不能枚举完整选区，原生池槽号只在一次快照内有效。动作替换保留已有键的选中标记，不能作为选区命令。

- [`mms.selection` 1.0](../../sdk/mms/include/mms/selection.h) 使用一张 40 字节函数表、40 字节选区头和 20 字节业务键。`readTimeline` 以调用方缓冲区返回当前时间轴上的全部选中键。`applyTimeline` 支持替换、增选、减选、清空。`beginTimelineMove` 将临时选区与真实网格按下绑定，后续沿用 [`mms.ui.timeline.edit`](../../sdk/mms/ui-timeline-edit.md) 的草稿和结果。具体权限和调用顺序见 [SDK 示例](../../sdk/mms/selection.md)。
- [管理器](../../src/plugins/manager.cpp)区分 `selection.timeline.read` 和 `selection.timeline.edit`。[命令分发](../../src/plugins/ui_selection_commands.hpp)复制请求，拒绝重复身份、错误模式和非法标记。只允许本插件直接命令申请一次修改，与曲线设置和参数写入互斥。停用、回调失败、越权、工程切换或过期都会阻止待发布请求。
- [宿主提供端](../../src/plugins/timeline_selection_host.inc)从可达键链和[负帧业务记录](../../src/animation/negative_timeline_draft.inc)读取，按种类、所属槽、轨道索引和有符号帧号解析。内部校验工程、场景、对象代次、托管池身份及原有选中标记。重复行和折叠行共用底层键。负帧的可见性、IK、外部父级在同一帧合为一个显示键，混合选中时返回 `MMS_SELECTION_PARTIAL`。命令改变该逻辑键时处理所有成员。未修改的原始标记保持原值。
- 发布前重新解析，只有完整来源一致时才一次写入。写入用的类型化引用只存在于该次宿主校验及发布阶段，刷新前清除。插件看不到存储地址。选择不改播放头、工程脏状态或撤销栈。[输入路由](../../src/plugins/ui_input.cpp)在按下回调成功且取得捕获后发布临时选择，再建立移动草稿。失败或取消先释放移动草稿，若来源仍匹配则恢复原始标记。外部改选或更换对象后不会用旧快照覆盖新选择。
- 同一次移动的选区和键位分别处理。Esc 恢复按下前的选择。成功移动后，撤销将选中的键移回移动起始帧，便于继续调整。旧 `beginDraft` 仍然拒绝未选锚点，固定零帧可以选中，不能作为移动锚点。

## 定向验收

本地证据位于 `build/modern/selection-01a26bf5/`。以下文件名相对此目录。只做 Release 增量构建及相关回归。工作区按服务名、头文件、类型和宏检索，新增独立表的直接插件使用者为[目录探针 DLL](../../tests/plugins/ui_catalog_probe.cpp)，已随测试宿主重编。未发现 path_tracing、PhysX-MMS、PPF-Bone、MMV4MMS 或 MME-RE-Native 依赖新表。`draft-build-08.log` 保留 MSB8028 等既有告警，未清理共享中间文件。

```powershell
cmake --build build/modern --config Release --parallel 2 --target native_edit_history_tests MikuMikuStudio ui_catalog_host_tests ui_catalog_tests ui_catalog_sdk_tests ui_catalog_c_layout plugin_abi_tests sidebar_resize_tests mms_plugin_edit_probe native_auto_dependency legacy_scene_dispatch_tests pmx_display_group_tests ui_message_tests panel_key_tests -- /p:PreferredToolArchitecture=x64
ctest --test-dir build/modern -C Release -R '^(ui_catalog_(contracts|sdk_contracts|c_layout_contract)|scene_read_contract|ui_input_state_runtime|ui_message_tests|panel_key_tests|pmx_display_group_regressions)$'
python -B tests/plugins/run_ui_curve_edit_probe.py --build build/modern --check-access --output build/modern/selection-repeat
```

| 证据 | 覆盖及结果 |
| --- | --- |
| `contracts-08.log`、`sdk-example.log` | 8 项 CTest 通过。含 C 布局、SDK、UI 目录、场景读取、输入、消息、键盘和 PMX 显示组。SDK 示例通过 MSVC C++17 语法检查。 |
| [选区契约](../../tests/ui_selection_contracts.inc) | 只读与修改权限、线程、短缓冲只报所需计数、输入复制、无效请求、错误输出保护、停用、重入、命令冲突和回调失败。 |
| `models-08.log`、`models-08/summary.json` | 在私有非输入桌面运行普通 DLL。PMX 140,464 项、PMD 140,466 项，两组仅有选区读取权限的变体分别 127 和 126 项，全部通过。计数包含完整探针中的其他 UI 检查。 |
| [命令及手势夹具](../../tests/ui_timeline_move_checks.inc) | 四种全局根键、隐藏附件、模型三种根键、视区外键和对象删除待刷新。相机从空选区按下第 33 帧，Esc 和释放回调错误均恢复空选区，成功移至 38 帧，撤销重做各一步。骨骼 −10 和 12 同次按下成组选择，取消恢复 −6，提交移至 −7 和 15，−6 不动。 |
| `history-timeline-selection-07.log` | [宿主的 80 项检查](../../tests/native_selection_checks.inc)通过。PMM 中三个负帧显示成员选择不同，等量改选使快照失效。显式补齐、取消还原、外部改选保护、无分配复读和内存分配失败下回滚均通过。 |
| `draft-build-09.log`、`groups-09.log` | [额外的 PMX 窗口验收](../../tests/pmx_display_group_tests.cpp)通过 110 项。表情同时出现在两组时，−4 和 8 帧各返回一次。两组都折叠后原选区修订仍有效，可以按身份移除两键并还原。该项直接测提供端，尚未验证替换面板框选。 |
| `history-*-07.log` | 6 组通过，分别为时间轴选区、有符号手势、有符号键移动、密集时间轴、相机插值和骨骼插值。 |
| `ordinary-timeline-drag-08.log`、`ordinary-model-timeline-drag-08.log`、`camera-interpolation-08.log` | 普通窗口的相机及骨骼混合符号拖动、取消、历史、PMM 重开和相机插值命令通过。 |
| `legacy-08.log` | 普通、嵌套、时间轴、负帧时间轴和停用五种旧插件分发均在非输入桌面通过。 |

## 大选区开销

`history-bulk-timeline-before-*.log` 和 `history-bulk-timeline-after-*.log` 使用[同一夹具](../../tests/native_bulk_timeline_checks.inc)的 300,000 个选中键，各运行 5 次。`bulk.json` 保存原始毫秒值和中位数。正帧按轨道和帧号有序合并，负帧保留存储顺序。对已排序的请求跳过再次排序，按选区规模预留临时内存。变更前后均使用同一来源复核条件。

| 宿主提供端操作 | 优化前中位数 | 优化后中位数 |
| --- | ---: | ---: |
| 首次读取 | 8.446 ms | 5.833 ms |
| 已预热的复读 | 2.317 ms | 2.144 ms |
| 准备并清空 | 23.826 ms | 10.863 ms |
| 取消并还原 | 18.424 ms | 4.101 ms |

这是本机局部对照，先跑优化前再跑优化后，未计入插件传输与完整窗口渲染。实际 DLL 对 2 个模型键和 5 个全局键分别连续读 1,024 次，头和全量调用记录见 `models-08.log`。仅查计数不会向插件复制键。为发现原生路径未增加场景修订的改选，每次显式读仍核对当前键，尚未达到常数时间的选择变更查询。指针 MOVE 不重复调用完整选区服务。

## 原版边界与下一项

本轮复用原版 MMD 9.32 的既有只读采样，未重新运行原版。`comparison-08.json` 对照 `build/modern/legacy-hit-observer-01a26bf5/origbatch/readout.txt`，两种模型各八次网格命中和相机槽 1 第 4 → 6 → 4 列的有效位置吻合。MMS 保持已提交帧为 4，原版会临时挪动池记录。`comparison-08-pmx.json` 和 `comparison-08-pmd.json` 核对相同 VMD 的 SHA-256 与六个相机通道初始控制点。

`build/modern/legacy-selection-01a270bd/comparison.json` 中的 34 对旧插件采样有 9 对拖动、3 对首次按下。首次按下时原版可以保留旧计数，MMS 清零。选区头的 `keyCount` 不能代替旧版拖动列表计数。`tools/audit_mmd_plugin_contract.py` 再生成的 `coverage.json` 与仓库散列一致，2,114 项中待核查 1,456、部分实现 537、仅布局核对 119、已验证 2。新服务属于 MMS 扩展。

下一项用普通插件验证从网格矩形枚举有符号键并框选。现有 `readKey` 不能从折叠组确定唯一子轨道，`readTimeline` 只列出已选键。还需核对其余六类轨道的实际移动、原生选区通知、主窗口组件重排和完整替换。八类旧命中表、旧坐标写入、跨线程预览和真实原版插件操作仍各自保留。
