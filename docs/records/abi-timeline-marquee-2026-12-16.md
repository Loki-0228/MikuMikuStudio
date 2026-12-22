# 时间轴矩形查询、框选和原版起点对照

## 复现问题

[上一轮选区测试](abi-timeline-selection-2026-12-16.md)能从空选区选中并移动单键。若从空白处反向拖过折叠组，`readKey` 无法唯一确定子轨道，`readTimeline` 只返回已选键。普通插件不能计算完整候选集合。旧插件在默认相机模式下还能观察到另一个问题。原版框选开始时记录画布起点，MMS 的隔离视图仍为零。

## 普通插件

[`mms.selection` 1.0](../../sdk/mms/include/mms/selection.h) 的 x64 函数表为 88 字节。沿用 40 字节选区头，新增 16 字节闭区间。调用示例和错误约定见[框选 SDK](../../sdk/mms/timeline-marquee.md)。

1. 读取原选区与已发布网格。`readTimelineRange` 返回包含固定根键和未选键的集合。按业务身份去重。用户移动视区后，旧行号不能继续使用。
2. 直接按下时申请捕获并绑定网格，`beginMarquee` 记录来源与可见成员。`readMarquee` 用真实指针格和起点计算闭区间，`locate` 与 `paint.preview` 使用相同几何。方向反转、缩框、负帧、越出可见区和最后一次松手均按实际落点处理。
3. `commitMarquee` 仅申请提交。松手回调成功退出并释放捕获后重新核对活动对象、快照、行和可见成员。即使场景修订和选中标记不变，宿主夹具把未选相机键从 33 改到 34，旧框选也返回 `MMS_E_STALE`。空结果替换会清空选择。纯选择不改变播放头、场景修订、保存状态或历史。取消和未提交手势丢弃草稿。
4. [行映射](../../src/plugins/timeline_selection_rows.hpp)使用当前已发布行、实际附件槽及模型组成员。骨骼组索引和表情组索引分别转换。展开的组标题无候选键，折叠组汇总成员。多处显示的同一键在单行可查，跨行只返回一次。[提供端](../../src/plugins/timeline_selection_host.inc)在按下时分行建立有序索引，移动时按帧定位并复用上一次矩形结果。显式独立矩形查询和最终复核仍要遍历可达键。
5. [输入路由](../../src/plugins/ui_input.cpp)与[服务查询](../../src/plugins/manager.cpp)验证 `ui.input` 和直接回调归属。嵌套回调不能借用外层捕获、焦点或释放权限。读取期间发生同步取消时保留查询对象直到返回，输出前复核令牌和区域。短缓冲只更新所需数量，失效不触碰输出。

## 原版 MMD 9.32 和 MMS Release

本地证据目录为 `build/modern/marquee-01a26bf5`。`reader.cpp` 作为普通只读插件通过参考头的 `getMMDMainData` 读取相机模式、手势、画布起点、矩形、四条全局轨道的帧号和选择标记。原版在默认桌面隐藏启动，MMS 在非输入桌面启动。两者均使用独立目录、同一只读 DLL、MMDLua、测试 PMM 和 VMD。通过主窗口客户区消息操作测试实例，未向用户窗口发送输入。两侧客户区分别为 1467 × 875 和 1463 × 823，采样限于默认布局左上角的固定轨道。

| 按下 | 原版画布起点 | 操作及读回 |
| --- | --- | --- |
| (119, 209) | (113, 64) | 拖到 (106, 167) 选中相机、灯光、阴影、重力四个零帧，缩到 (119, 195) 为空，再扩展并松手保留四键。 |
| (145, 209) | (139, 64) | 横向到 158，纵向依次从 174 到 175、188 到 189、202 到 203，分别失去第 4 帧相机、灯光、阴影。拖到 (184, 167) 又包含第 6 帧相机。 |
| (197, 167) | (191, 22) | 反向逐像素从 166 拖到 145。166 时只选相机第 6 帧，165 时包含第 4 帧。松手和新建后仍保留最后的起点，活动位清零。 |

`stock-batch` 和 `repeat-batch` 各采样 46 次。两轮之间仅步骤 3、8、24、30 的选择标记不同。原版在 `BeginScene` 采样，MMS 由只读插件窗口回调采样。没有证明两种回调的帧内时点一致，暂不据此改变重力或相机的选择规则。

`mms-batch` 在修复前有 43 处起点与原版不符。修复后 `mms-batch-05` 两轴和活动位与两轮原版分别 46/46 相符。全部采集字段与首轮原版 45/46 相符，与第二轮 43/46 相符，两轮原版一致的 42 处均匹配。`marquee_rect` 在所有样本中都为零，保留待核查。原版移动过程中可以改变选中标记，插件框选草稿的私有预览和网格闭区间是 MMS 扩展。

[`mms.timeline` 1.0](../../sdk/mms/include/mms/timeline.h) 的 `MmsTimelineViewV1` 从 40 调整为 48 字节。[宿主](../../src/plugins/timeline_view_host.inc)读取原生时间轴画布模板起点，经 `SceneStore::ReadTimeline`、`MMSFacadeReadTimeline` 到[兼容投影](../../src/plugins/legacy_scene_memory.cpp)。起点和活动位来自同一次元数据读取，不依赖插件名称及宿主地址。隔离副本只能在丢弃私改或完成对账后刷新。未开放旧插件坐标写回。

### 证据复核

- `probe.py`、`steps.py` 和 `compare.py` 保存在上述本地目录。各次 `result.json` 包含实际窗口、桌面、散列、步骤和退出状态，`readout.txt` 为逐步数据。运行 `python build/modern/marquee-01a26bf5/compare.py` 会验证同源输入并生成 `marquee-comparison.json`，单列原版重复运行的差异。
- 原版程序 SHA-256 为 `07516fd3bf1e6b1339836b6773a156f61bdd6f848eeb621fdda012375df313a1`，MMDLua 为 `d38a5da5333f20bc6ffd265032e2e6b4d4cc3aab23e05f6be1088bd2c9e675c3`，本次 VMD 为 `0d5b122421de201b581eaf1f1a9e175c46f155462532d501eb7259ee1941d230`。散列只用于复核实验输入。
- `comparison-05.json` 另行复用既有原版相机槽 1 拖动采样。两种模型各八次网格命中和有效位置 4 → 6 → 4 相符，MMS 提交前保留帧 4。`comparison-05-pmx.json` 和 `comparison-05-pmd.json` 复核另一份相同 VMD 的六个相机通道初始控制点。两项均不验证旧版坐标写入。

## 增量构建与实测

`draft-build-05.log` 记录 Release 增量构建。工作区搜索 `MmsSelectionApiV1`、`MmsTimelineViewV1`、服务标识及头文件依赖，实际插件消费方为 `MMDFacade` 和 `mms_plugin_ui_catalog_probe`。两者随受影响的宿主和测试重编。未发现 path_tracing、PhysX-MMS、PPF-Bone、MMV4MMS 或 MME-RE-Native 使用变更结构。未跑全量构建或回归。

| 证据 | 检查 |
| --- | --- |
| `contracts-05.log`、`draft-build-06.log`、`contracts-06.log`、`contracts-07.log` | 首轮旧根视图夹具私改起点后直接刷新，被未对账保护拒绝。补上拒绝、显式丢弃和再刷新断言。最终 10/10 通过，含 UI 路由、C 布局、SDK、输入状态、消息、面板键、场景读取、模型显示组、旧根视图与旧场景内存。 |
| [普通插件运行器](../../tests/plugins/run_ui_curve_edit_probe.py) 的 `--build build/modern --check-access` | `models-05/summary.json` 和 `models-05.log` 记录 PMX、PMD、仅设置、仅手柄、无输入权限五组通过。无输入权限仍可使用独立选择命令。临时矩形覆盖范围与撤销预览后的像素由窗口夹具核对。 |
| [手势契约](../../tests/ui_marquee_contracts.inc)、[窗口夹具](../../tests/ui_marquee_checks.inc)和[模型显示组](../../tests/pmx_display_group_tests.cpp) | 路由覆盖 144 DPI 几何、停用、短缓冲、同步取消和回调失败。真实 DLL 框选折叠骨骼组，提供端验证重复表情、混合组和固定根键。 |
| `history-*-05.log` | 六组通过。原生选区、正负帧手势、正负帧移键、30 万键时间轴、相机和骨骼插值。 |
| `ordinary-timeline-drag-05.log`、`ordinary-model-timeline-drag-05.log`、`camera-interpolation-05.log` | 真实窗口相机与骨骼拖动、撤销重做、PMM 重开和相机插值命令通过。 |
| `legacy-05.log` | 普通、嵌套、时间轴、负帧时间轴、后台效果、后台刷新和停用七种分发通过。 |
| `sdk-example.log`、`marquee-example.log` | 两份选区 SDK 示例通过 MSVC C++17 语法检查。 |

每次测试在两个范围之间交替发送 128 次移动，包含消息分发、普通 DLL 读草稿、两个角点的定位与临时绘制提交，不含完整屏幕呈现。PMX 全局与骨骼分别为 7.14 和 9.68 微秒每次，PMD 为 6.77 和 8.45 微秒每次。这些是本机单次均值，未测大折叠组、跨屏 DPI 或替换壳的耗时。

## 尚未完成

`tools/audit_mmd_plugin_contract.py` 按相同参考头重建 2,114 项。两项起点由待核查改为部分实现，合计待核查 1,454、部分实现 539、仅布局核对 119、已验证 2。下一项是授权的选区变化通知。需覆盖原生选择、零位移、临时选择回滚、历史发布和工程切换，避免每帧遍历。另保留模型模式起点、混合组真实插件操作、同帧后台刷新、旧坐标双向变换、八类命中表和完整面板替换。
